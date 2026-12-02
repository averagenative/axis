/*
 * axis-fault-guard.c - a fault in a plugin's code unwound to where it was called
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Adapted from gowl's gowl-fault-guard (Copyright (C) 2026 Zach Podbielniak,
 * AGPL-3.0-or-later).
 *
 * The handlers are the process's; everything else is the thread's, so that no
 * thread can unwind into another's frames.  The handler reads thread-local
 * variables, and jumps or passes the signal on: it allocates nothing, logs
 * nothing and takes no lock.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "plugin/axis-fault-guard.h"

#include <dlfcn.h>
#include <link.h>
#include <pthread.h>
#include <malloc.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>
#include <unwind.h>

static const gint guarded[] = { SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT, SIGTRAP, SIGSYS };

/* The handler's own stack: for a thread whose stack overflowed. */
#define ALT_STACK_SIZE (128 * 1024)

typedef struct
{
	guint8 *base;
	gsize   size;
} AltStack;

static struct sigaction previous[G_N_ELEMENTS(guarded)];
static gint installed;
static gint fault_count;

static __thread sigjmp_buf landing;
static __thread volatile sig_atomic_t armed;
static __thread volatile sig_atomic_t host_depth;
static __thread volatile pid_t armed_pid;
static __thread volatile gint fault_signo;
static __thread volatile guintptr fault_address;
static __thread volatile guintptr fault_pc;
static __thread volatile guint8 *fatal_note;

/* What may be unwound: the plugin's own code, the function of Axis that calls
 * it, and nothing else.  A frame of any other library may hold one of its
 * locks, and no list of locks to look at afterwards would be whole. */
static __thread guintptr code_start;
static __thread guintptr code_end;
static __thread guintptr call_func;
static __thread gboolean call_is_code; /* (a test's: the function is a part of the code) */
static __thread volatile sig_atomic_t walking;

/* Where a plugin's NULL or wild string is usually read: functions of the C
 * library that take no lock and call nothing.  By their first address, which
 * the unwinder knows of a frame. */
static guintptr leaves[24];

static void alt_stack_free(gpointer data);
static GPrivate alt_stack_key = G_PRIVATE_INIT(alt_stack_free);

/* ── The handler ────────────────────────────────────────────────── */

static guintptr
context_pc(void *context)
{
#if defined(__x86_64__)
	return context != NULL ? (guintptr)((ucontext_t *)context)->uc_mcontext.gregs[REG_RIP] : 0;
#elif defined(__aarch64__)
	return context != NULL ? (guintptr)((ucontext_t *)context)->uc_mcontext.pc : 0;
#else
	return 0;
#endif
}

static void
pass_on(
	gint       signo,
	siginfo_t *info,
	void      *context
){
	struct sigaction dfl;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(guarded); i++) {
		if (guarded[i] != signo)
			continue;
		if ((previous[i].sa_flags & SA_SIGINFO) != 0 && previous[i].sa_sigaction != NULL) {
			previous[i].sa_sigaction(signo, info, context);
			return;
		}
		if (previous[i].sa_handler != SIG_DFL && previous[i].sa_handler != SIG_IGN) {
			previous[i].sa_handler(signo);
			return;
		}
		/* Ignored, and sent by someone: still ignored.  The kernel does
		 * not let a fault be ignored, so neither does this. */
		if (previous[i].sa_handler == SIG_IGN && (info == NULL || info->si_code <= 0))
			return;
	}
	memset(&dfl, 0, sizeof(dfl));
	dfl.sa_handler = SIG_DFL;
	sigemptyset(&dfl.sa_mask);
	(void)sigaction(signo, &dfl, NULL);
	(void)raise(signo);
	/* A PID 1 drops a signal it has no handler for. */
	_exit(128 + signo);
}

typedef struct
{
	guintptr pc;
	gboolean begun;
	gboolean first;
	gboolean plugin; /* a frame of the plugin's was seen */
	gboolean out;    /* and then one of Axis's caller: only it may follow */
	gboolean safe;
	guint    n;
} Walk;

static gboolean
is_leaf(guintptr start)
{
	guint i;

	for (i = 0; i < G_N_ELEMENTS(leaves) && leaves[i] != 0; i++) {
		if (leaves[i] == start)
			return TRUE;
	}
	return FALSE;
}

static _Unwind_Reason_Code
walk_frame(
	struct _Unwind_Context *context,
	void                   *data
){
	Walk *walk = data;
	int before = 0;
	guintptr ip = (guintptr)_Unwind_GetIPInfo(context, &before);
	guintptr start;

	if (!walk->begun) {
		/* The handler's own frames come first. */
		if (ip != walk->pc)
			return ++walk->n < 16 ? _URC_NO_REASON : _URC_END_OF_STACK;
		walk->begun = TRUE;
		walk->first = TRUE;
	}
	/* The frame before this one was the function that was called: this is
	 * the guard's own, which called it. */
	if (walk->out) {
		walk->safe = ip < code_start || ip >= code_end || call_is_code;
		return _URC_END_OF_STACK;
	}
	if (!before)
		ip--; /* a call that does not return may be a function's last instruction */
	start = (guintptr)_Unwind_GetRegionStart(context);
	if (start == call_func && call_func != 0) {
		walk->out = TRUE;
	} else if (ip >= code_start && ip < code_end) {
		walk->plugin = TRUE;
	} else if (!(walk->first && is_leaf(start))) {
		return _URC_END_OF_STACK;
	}
	/* After a leaf, the plugin: its caller is the one that named it. */
	if (walk->first && is_leaf(start)) {
		walk->first = FALSE;
		return _URC_NO_REASON;
	}
	walk->first = FALSE;
	return ++walk->n < 400000 ? _URC_NO_REASON : _URC_END_OF_STACK;
}

static _Unwind_Reason_Code
walk_nothing(
	struct _Unwind_Context *context,
	void                   *data
){
	(void)_Unwind_GetRegionStart(context);
	return _URC_NO_REASON;
}

/* Whether every frame from the fault to the call is the plugin's own. */
static gboolean
may_unwind(void *context)
{
	Walk walk;

	if (code_end == 0)
		return FALSE;
	memset(&walk, 0, sizeof(walk));
	walk.pc = context_pc(context);
	if (walk.pc == 0)
		return FALSE;
	/* A stack that is damaged may fault the walk: on_signal() then ends
	 * the process. */
	walking = 1;
	(void)_Unwind_Backtrace(walk_frame, &walk);
	walking = 0;
	return walk.begun && walk.safe;
}

static void
on_signal(
	int        signo,
	siginfo_t *info,
	void      *context
){
	/* A signal another process sent is not this call's fault: kill -SEGV
	 * ends the daemon as it always did.  SI_TKILL is raise() and abort(). */
	gboolean own = info != NULL && (info->si_code > 0 || (info->si_code == SI_TKILL && info->si_pid == getpid()));

	/* abort(), assert() and g_error() are the C library's and GLib's frames,
	 * and abort() holds a lock of its own: never unwound. */
	if (armed && !walking && host_depth == 0 && own && info->si_code > 0 && armed_pid == getpid() &&
	    signo != SIGABRT && may_unwind(context)) {
		armed = 0;
		fault_signo = signo;
		fault_address = info->si_code > 0 ? (guintptr)info->si_addr : 0;
		fault_pc = context_pc(context);
		siglongjmp(landing, 1);
	}
	/* Not a forked child's fault: the mapping is shared with it. */
	if (armed && own && fatal_note != NULL && armed_pid == getpid())
		*fatal_note = 1;
	/* The report that follows may fault itself, on a stack that is damaged:
	 * that must not be taken for the call's, and land there. */
	armed = 0;
	fatal_note = NULL;
	pass_on(signo, info, context);
}

/* ── Setting up ─────────────────────────────────────────────────── */

static void
fill_action(struct sigaction *action)
{
	memset(action, 0, sizeof(*action));
	action->sa_sigaction = on_signal;
	action->sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
	sigemptyset(&action->sa_mask);
}

static void
find_leaves(void)
{
	static const gchar *const names[] = { "strlen", "strnlen", "strcmp", "strncmp", "strchr", "strrchr", "strcpy",
		"strncpy", "stpcpy", "strcat", "strstr", "memcpy", "memmove", "memset", "memcmp", "memchr", "rawmemchr",
		"strcasecmp", "strncasecmp", "strchrnul" };
	_Unwind_Reason_Code code = _URC_NO_REASON;
	void *libc = dlopen("libc.so.6", RTLD_LAZY | RTLD_NOLOAD);
	guint n = 0;
	guint i;

	/* Not from the process's scope: a sanitizer's, there, take locks. */
	for (i = 0; libc != NULL && i < G_N_ELEMENTS(names) && n < G_N_ELEMENTS(leaves); i++) {
		void *symbol = dlsym(libc, names[i]);

		if (symbol != NULL)
			leaves[n++] = (guintptr)symbol;
	}
	/* The unwinder's first use loads and allocates: now, not in a handler. */
	(void)_Unwind_Backtrace(walk_nothing, &code);
}

gboolean
axis_fault_guard_init(void)
{
	static GMutex lock;
	struct sigaction action;
	gboolean ok = TRUE;
	guint i;

	if (g_atomic_int_get(&installed))
		return TRUE;
	g_mutex_lock(&lock);
	if (!g_atomic_int_get(&installed)) {
		find_leaves();
		/* All are read before the first is replaced: from then on a fault
		 * in any thread may need them. */
		for (i = 0; i < G_N_ELEMENTS(guarded); i++)
			ok = ok && sigaction(guarded[i], NULL, &previous[i]) == 0;
		fill_action(&action);
		for (i = 0; ok && i < G_N_ELEMENTS(guarded); i++) {
			if (sigaction(guarded[i], &action, NULL) == 0)
				continue;
			ok = FALSE;
			while (i-- > 0)
				(void)sigaction(guarded[i], &previous[i], NULL);
			break;
		}
		g_atomic_int_set(&installed, ok);
	}
	ok = g_atomic_int_get(&installed);
	g_mutex_unlock(&lock);
	return ok;
}

static void
alt_stack_free(gpointer data)
{
	AltStack *alt = data;
	stack_t now;
	stack_t off;

	if (sigaltstack(NULL, &now) == 0 && now.ss_sp == alt->base + getpagesize() &&
	    (now.ss_flags & SS_ONSTACK) == 0) {
		memset(&off, 0, sizeof(off));
		off.ss_flags = SS_DISABLE;
		(void)sigaltstack(&off, NULL);
		(void)munmap(alt->base, alt->size);
	}
	g_free(alt);
}

/* A stack for the handler, if this thread has none, with a page below it
 * that cannot be written. */
static void
thread_init(void)
{
	AltStack *alt;
	stack_t stack;
	gsize page = (gsize)getpagesize();
	gsize room = (MAX((gsize)ALT_STACK_SIZE, (gsize)SIGSTKSZ) + page - 1) / page * page;
	void *base;

	if (sigaltstack(NULL, &stack) != 0 || (stack.ss_flags & SS_DISABLE) == 0)
		return;
	base = mmap(NULL, room + page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (base == MAP_FAILED)
		return;
	(void)mprotect(base, page, PROT_NONE);
	memset(&stack, 0, sizeof(stack));
	stack.ss_sp = (guint8 *)base + page;
	stack.ss_size = room;
	if (sigaltstack(&stack, NULL) != 0) {
		(void)munmap(base, room + page);
		return;
	}
	alt = g_new(AltStack, 1);
	alt->base = base;
	alt->size = room + page;
	g_private_set(&alt_stack_key, alt);
}

guint
axis_fault_guard_restore(void)
{
	struct sigaction action;
	struct sigaction now;
	guint changed = 0;
	guint i;

	if (!g_atomic_int_get(&installed))
		return 0;
	fill_action(&action);
	for (i = 0; i < G_N_ELEMENTS(guarded); i++) {
		if (sigaction(guarded[i], NULL, &now) != 0)
			continue;
		if ((now.sa_flags & SA_SIGINFO) != 0 && now.sa_sigaction == on_signal &&
		    (now.sa_flags & SA_ONSTACK) != 0)
			continue;
		(void)sigaction(guarded[i], &action, NULL);
		changed++;
	}
	return changed;
}

/* ── A call ─────────────────────────────────────────────────────── */

/* Not inlined, so that no variable of the caller is kept in a register
 * across sigsetjmp(). */
static gboolean __attribute__((noinline))
run(
	AxisFaultGuardFunc func,
	gpointer           user_data
){
	if (sigsetjmp(landing, 1) != 0)
		return FALSE;
	call_is_code = (guintptr)func >= code_start && (guintptr)func < code_end;
	call_func = (guintptr)func;
	armed_pid = getpid();
	armed = 1;
	func(user_data);
	armed = 0;
	/* A forked child came back as if it were the daemon. */
	if (getpid() != armed_pid)
		_exit(0);
	return TRUE;
}

/* A plugin that ends the thread leaves no place to land in. */
static void
on_thread_end(void *data)
{
	armed = 0;
	fatal_note = NULL;
}

static gboolean __attribute__((noinline))
run_to_end(
	AxisFaultGuardFunc func,
	gpointer           user_data
){
	gboolean ok;

	pthread_cleanup_push(on_thread_end, NULL);
	ok = run(func, user_data);
	pthread_cleanup_pop(0);
	return ok;
}

gboolean
axis_fault_guard_call(
	AxisFaultGuardFunc  func,
	gpointer            user_data,
	AxisFault          *fault
){
	gint depth;

	g_return_val_if_fail(func != NULL, FALSE);

	if (fault != NULL)
		memset(fault, 0, sizeof(*fault));
	if (!g_atomic_int_get(&installed) || armed)
		return FALSE;
	thread_init();
	depth = host_depth;
	host_depth = 0;
	if (run_to_end(func, user_data)) {
		host_depth = depth;
		return TRUE;
	}
	host_depth = depth;
	g_atomic_int_inc(&fault_count);
	if (fault != NULL) {
		fault->signo = fault_signo;
		fault->address = fault_address;
		fault->pc = fault_pc;
	}
	return FALSE;
}

void
axis_fault_guard_set_note(volatile guint8 *note)
{
	fatal_note = note;
}

void
axis_fault_guard_set_code(
	gconstpointer start,
	gsize         length
){
	code_start = (guintptr)start;
	code_end = code_start + length;
}

typedef struct
{
	guintptr address;
	guintptr start;
	guintptr end;
} Object;

static int
find_object(
	struct dl_phdr_info *info,
	size_t               size,
	void                *data
){
	Object *object = data;
	guint i;

	for (i = 0; i < info->dlpi_phnum; i++) {
		guintptr start = (guintptr)(info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);

		if (info->dlpi_phdr[i].p_type != PT_LOAD)
			continue;
		if (object->address >= start && object->address < start + info->dlpi_phdr[i].p_memsz)
			break;
	}
	if (i == info->dlpi_phnum)
		return 0;
	for (i = 0; i < info->dlpi_phnum; i++) {
		guintptr start = (guintptr)(info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);

		if (info->dlpi_phdr[i].p_type != PT_LOAD || (info->dlpi_phdr[i].p_flags & PF_X) == 0)
			continue;
		if (object->end == 0 || start < object->start)
			object->start = start;
		object->end = MAX(object->end, start + info->dlpi_phdr[i].p_memsz);
	}
	return 1;
}

gboolean
axis_fault_guard_find_code(
	gconstpointer   inside,
	gconstpointer  *start,
	gsize          *length
){
	Object object;

	memset(&object, 0, sizeof(object));
	object.address = (guintptr)inside;
	(void)dl_iterate_phdr(find_object, &object);
	*start = (gconstpointer)object.start;
	*length = object.end - object.start;
	return object.end != 0;
}

static int
each_object(
	struct dl_phdr_info *info,
	size_t               size,
	void                *data
){
	return 0;
}

void
axis_fault_guard_probe(void)
{
	/* malloc_trim() locks each arena in turn, also those this thread does
	 * not allocate from. */
	(void)malloc_trim(0);
	free(malloc(256 * 1024));
	(void)dl_iterate_phdr(each_object, NULL);
	{
		void *self = dlopen(NULL, RTLD_LAZY | RTLD_NOLOAD);

		if (self != NULL)
			(void)dlclose(self);
	}
	(void)fflush(stdout);
	(void)fflush(stderr);
}

void
axis_fault_guard_host_enter(void)
{
	host_depth++;
}

void
axis_fault_guard_host_leave(void)
{
	if (host_depth > 0)
		host_depth--;
}

gboolean
axis_fault_guard_is_armed(void)
{
	return armed != 0;
}

guint
axis_fault_guard_get_count(void)
{
	return (guint)g_atomic_int_get(&fault_count);
}

const gchar *
axis_fault_signal_name(gint signo)
{
	switch (signo) {
	case SIGSEGV: return "SIGSEGV";
	case SIGBUS:  return "SIGBUS";
	case SIGFPE:  return "SIGFPE";
	case SIGILL:  return "SIGILL";
	case SIGABRT: return "SIGABRT";
	case SIGTRAP: return "SIGTRAP";
	case SIGSYS:  return "SIGSYS";
	default:      return "a signal";
	}
}
