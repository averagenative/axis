/*
 * test-fault-guard.c - faults unwound, and those that must not be
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * These tests fault on purpose.  The half that must still end the process
 * runs in children (g_test_trap_subprocess).
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <dirent.h>
#include <dlfcn.h>
#include <fenv.h>
#include <link.h>
#include <glib-object.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include "core/axis-crash.h"
#include "plugin/axis-fault-guard.h"

static volatile gint sink;
static gconstpointer code;
static gsize code_length;

/* As a plugin's: this program's own code. */
static gboolean
guarded_call(AxisFaultGuardFunc func, gpointer data, AxisFault *fault)
{
	axis_fault_guard_set_code(code, code_length);
	return axis_fault_guard_call(func, data, fault);
}
static gint * volatile null_pointer;
static volatile gint endless = G_MAXINT;

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define SANITIZED 1
#else
#define SANITIZED 0
#endif

/* The sanitizer's own handlers would be there before the guard's, and it
 * would not let them be replaced. */
#if defined(__SANITIZE_ADDRESS__)
extern const char *__asan_default_options(void);

const char *
__asan_default_options(void)
{
	return "handle_segv=0:handle_abort=0:handle_sigbus=0:handle_sigfpe=0:handle_sigill=0:handle_sigtrap=0";
}
#endif

/* ── Bodies ─────────────────────────────────────────────────────── */

#define PLAIN __attribute__((noinline, no_sanitize_address, no_sanitize_undefined))

static void PLAIN body_ok(gpointer d) { (*(gint *)d)++; }
static void PLAIN body_write(gpointer d) { *null_pointer = 1; }
static void PLAIN body_read(gpointer d) { sink = *null_pointer; }
static void PLAIN body_abort(gpointer d) { abort(); }
static void PLAIN body_ill(gpointer d) { raise(SIGILL); }
static void PLAIN body_fpe(gpointer d) { raise(SIGFPE); }
static void PLAIN body_sys(gpointer d) { raise(SIGSYS); }
static void PLAIN body_trap(gpointer d) { G_BREAKPOINT(); }
static void PLAIN body_error(gpointer d) { g_error("on purpose"); }
static void PLAIN body_assert(gpointer d) { g_assert_not_reached(); }

static void PLAIN
body_leaf(gpointer d)
{
	/* Called by its address: a sanitizer would put its own in the way. */
	gsize (*real_strlen)(const gchar *);
	void *symbol = dlsym(dlopen("libc.so.6", RTLD_LAZY | RTLD_NOLOAD), "strlen");

	memcpy(&real_strlen, &symbol, sizeof(symbol));
	sink = (gint)real_strlen((const gchar *)0x10);
	sink++;
}

static void PLAIN body_callee(gpointer d) { body_write(d); sink++; }

/* Faults below a frame of a library, which may hold its lock. */
static void PLAIN body_quark(gpointer d) { sink = g_intern_string((const gchar *)0x10) != NULL; }

static void PLAIN
body_localtime(gpointer d)
{
	time_t t = 1;
	struct tm * volatile tm = NULL;

	sink = localtime_r(&t, tm) != NULL;
}

static gint PLAIN compare(const void *a, const void *b) { *null_pointer = 1; return 0; }

static void PLAIN
body_callback(gpointer d)
{
	gint list[2] = { 2, 1 };

	qsort(list, 2, sizeof(list[0]), compare);
	sink = list[0];
}

static void PLAIN
class_init(gpointer klass, gpointer data)
{
	*null_pointer = 1;
}

static void PLAIN
body_class(gpointer d)
{
	GType type = g_type_register_static_simple(G_TYPE_OBJECT, "AxisTestFault", sizeof(GObjectClass),
		(GClassInitFunc)class_init, sizeof(GObject), NULL, 0);

	g_type_class_ref(type);
}

/* A return address that is overwritten: the crash report itself may fault. */
static void PLAIN
body_smash_n(gpointer d)
{
	volatile gchar frame[16];
	volatile gchar * volatile p = frame;

	memset((gchar *)p, 'A', GPOINTER_TO_UINT(d));
	sink = frame[0];
}

static void PLAIN
body_thread_end(gpointer d)
{
	static GPrivate at_end = G_PRIVATE_INIT(body_write);

	g_private_set(&at_end, (gpointer)&code_length);
	pthread_exit(NULL);
}

static void PLAIN
body_exec(gpointer d)
{
	void *page = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	void (*jump)(void);

	memcpy(&jump, &page, sizeof(jump));
	jump();
	/* A call, not a jump: its return address is on the stack. */
	sink++;
}

static void PLAIN
body_bus(gpointer d)
{
	FILE *f = tmpfile();
	volatile gchar *map = mmap(NULL, 4096, PROT_READ, MAP_SHARED, fileno(f), 0);

	fclose(f);
	sink = map[0];
}

static gint PLAIN
overflow(gint depth)
{
	volatile gchar frame[2048];

	frame[0] = (gchar)depth;
	if (depth >= endless)
		return 0;
	return overflow(depth + 1) + frame[0];
}

static void PLAIN body_overflow(gpointer d) { sink = overflow(0); }

static void PLAIN
body_double_free(gpointer d)
{
	gchar * volatile p = malloc(4000);
	gchar * volatile q = p;

	free(p);
	free(q);
}

static void PLAIN
body_smash(gpointer d)
{
	extern void __stack_chk_fail(void);

	__stack_chk_fail();
}

static void
body_nested(gpointer d)
{
	AxisFault inner;

	/* Refused, and what it was asked to run did not run. */
	*(gint *)d = guarded_call(body_write, NULL, &inner) ? 1 : 2;
	g_assert_cmpint(inner.signo, ==, 0);
}

static void PLAIN
destroy_faults(gpointer d)
{
	*null_pointer = 1;
}

static void
body_destroy(gpointer d)
{
	GPtrArray *a = g_ptr_array_new_with_free_func(destroy_faults);

	g_ptr_array_add(a, d);
	g_ptr_array_free(a, TRUE);
}

static void PLAIN
body_mask(gpointer d)
{
	sigset_t set;

	sigemptyset(&set);
	sigaddset(&set, SIGUSR1);
	pthread_sigmask(SIG_BLOCK, &set, NULL);
	*null_pointer = 1;
}

static void PLAIN
body_host(gpointer d)
{
	axis_fault_guard_host_enter();
	*null_pointer = 1;
}

static void
body_host_balanced(gpointer d)
{
	axis_fault_guard_host_enter();
	axis_fault_guard_host_enter();
	axis_fault_guard_host_leave();
	axis_fault_guard_host_leave();
	axis_fault_guard_host_leave();
	body_write(NULL);
	sink++;
}

/* ── Unwound ────────────────────────────────────────────────────── */

typedef struct
{
	const gchar        *name;
	AxisFaultGuardFunc  func;
	gint                signo;
} Case;

static const Case cases[] = {
	{ "read", body_read, SIGSEGV },
	{ "write", body_write, SIGSEGV },
	{ "bus", body_bus, SIGBUS },
	{ "trap", body_trap, SIGTRAP },
	{ "leaf", body_leaf, SIGSEGV },
	{ "callee", body_callee, SIGSEGV },
	{ "overflow", body_overflow, SIGSEGV },
	/* A call into memory that cannot be run: as a wild function pointer,
	 * taken at the return address in the code that called it. */
	{ "exec", body_exec, SIGSEGV },
	{ "host-balanced", body_host_balanced, SIGSEGV }
};

static GLogWriterOutput
quiet(GLogLevelFlags level, const GLogField *fields, gsize n, gpointer data)
{
	return G_LOG_WRITER_HANDLED;
}

static void
check_case(const Case *c)
{
	AxisFault fault;
	gint ran = 0;

	g_assert_false(guarded_call(c->func, &ran, &fault));
	if (c->signo != 0)
		g_assert_cmpint(fault.signo, ==, c->signo);
	else
		g_assert_true(fault.signo == SIGTRAP || fault.signo == SIGABRT);
	axis_fault_guard_probe();
	g_assert_false(axis_fault_guard_is_armed());
	g_assert_true(guarded_call(body_ok, &ran, &fault));
	g_assert_cmpint(ran, ==, 1);
	g_assert_cmpint(fault.signo, ==, 0);
}

static gpointer
check_thread(gpointer data)
{
	check_case(data);
	return NULL;
}

/* Each in a process of its own: some leave the heap as they found it only by
 * luck.  A plain fork(), because GLib ends a g_test_subprocess() at a failed
 * assertion or g_error() without raising the signal. */
static void
test_case(gconstpointer data)
{
	const Case *c = data;
	gint status = 0;
	pid_t pid;

	pid = fork();
	g_assert_cmpint(pid, >=, 0);
	if (pid == 0) {
		pid_t grandchild;

		alarm(60);
		g_log_set_writer_func(quiet, NULL, NULL);
		check_case(c);
		g_thread_join(g_thread_new("guarded", check_thread, (gpointer)c));
		/* The C library still forks (its abort lock is not left held). */
		grandchild = fork();
		if (grandchild == 0)
			_exit(0);
		if (waitpid(grandchild, &status, 0) != grandchild || status != 0)
			_exit(2);
		_exit(0);
	}
	g_assert_cmpint(waitpid(pid, &status, 0), ==, pid);
	g_assert_cmpint(status, ==, 0);
}

static void
test_address(void)
{
	AxisFault fault;

	null_pointer = (gint *)0x18;
	g_assert_false(guarded_call(body_write, NULL, &fault));
	null_pointer = NULL;
	g_assert_cmpuint(fault.address, ==, 0x18);
#if defined(__x86_64__) || defined(__aarch64__)
	g_assert_cmpuint(fault.pc - (guintptr)body_write, <, 256);
#endif
}

static void
test_nested(void)
{
	AxisFault fault;
	gint what = 0;

	g_assert_true(guarded_call(body_nested, &what, &fault));
	g_assert_cmpint(what, ==, 2);
}

static void
test_mask(void)
{
	sigset_t now;

	g_assert_false(guarded_call(body_mask, NULL, NULL));
	pthread_sigmask(SIG_BLOCK, NULL, &now);
	g_assert_false(sigismember(&now, SIGUSR1));
	g_assert_false(sigismember(&now, SIGSEGV));
}

static void
test_depth(void)
{
	AxisFault fault;

	/* A depth from outside the call neither hides its fault nor is lost. */
	axis_fault_guard_host_enter();
	g_assert_false(guarded_call(body_write, NULL, &fault));
	g_assert_cmpint(fault.signo, ==, SIGSEGV);
	axis_fault_guard_host_leave();
	g_assert_false(guarded_call(body_write, NULL, &fault));
	g_assert_cmpint(fault.signo, ==, SIGSEGV);
}

static guint
count_entries(const gchar *dir)
{
	DIR *d = opendir(dir);
	guint n = 0;

	while (readdir(d) != NULL)
		n++;
	closedir(d);
	return n;
}

static guint
count_maps(void)
{
	g_autofree gchar *text = NULL;
	const gchar *p;
	guint n = 0;

	g_assert_true(g_file_get_contents("/proc/self/maps", &text, NULL, NULL));
	for (p = text; *p != '\0'; p++)
		n += *p == '\n';
	return n;
}

static gpointer
one_fault(gpointer data)
{
	g_assert_false(guarded_call(body_write, NULL, NULL));
	return NULL;
}

static void
test_many(void)
{
	guint before = axis_fault_guard_get_count();
	guint fds;
	guint maps;
	guint i;

	for (i = 0; i < 100; i++)
		g_thread_join(g_thread_new("guarded", one_fault, NULL));
	fds = count_entries("/proc/self/fd");
	maps = count_maps();
	for (i = 0; i < 10000; i++)
		one_fault(NULL);
	for (i = 0; i < 1000; i++)
		g_thread_join(g_thread_new("guarded", one_fault, NULL));
	g_assert_cmpuint(axis_fault_guard_get_count() - before, ==, 11100);
	g_assert_cmpuint(count_entries("/proc/self/fd"), <=, fds + 2);
	g_assert_cmpuint(count_maps(), <=, maps + 20);
}

static gint go;

static gpointer
many_faults(gpointer data)
{
	guint i;

	while (!g_atomic_int_get(&go))
		g_thread_yield();
	for (i = 0; i < 500; i++) {
		AxisFault fault;

		g_assert_false(guarded_call(GPOINTER_TO_INT(data) % 2 ? body_write : body_trap, NULL, &fault));
		g_assert_cmpint(fault.signo, ==, GPOINTER_TO_INT(data) % 2 ? SIGSEGV : SIGTRAP);
	}
	return NULL;
}

static gpointer
healthy(gpointer data)
{
	guint64 *rounds = data;

	while (g_atomic_int_get(&go) < 2) {
		g_free(g_strdup_printf("%d", sink));
		(*rounds)++;
	}
	return NULL;
}

static void
test_threads(void)
{
	GThread *threads[16];
	GThread *other;
	guint64 rounds = 0;
	guint i;

	g_atomic_int_set(&go, 0);
	other = g_thread_new("healthy", healthy, &rounds);
	for (i = 0; i < G_N_ELEMENTS(threads); i++)
		threads[i] = g_thread_new("guarded", many_faults, GINT_TO_POINTER(i));
	g_atomic_int_set(&go, 1);
	for (i = 0; i < G_N_ELEMENTS(threads); i++)
		g_thread_join(threads[i]);
	g_atomic_int_set(&go, 2);
	g_thread_join(other);
	g_assert_cmpuint(rounds, >, 0);
}

/* Sent by a process (kill -SEGV), and it only happened to arrive here. */
static void
body_sent(gpointer d)
{
	kill(getpid(), SIGSEGV);
}

static void PLAIN
body_steals(gpointer d)
{
	signal(SIGSEGV, SIG_DFL);
	signal(SIGTRAP, SIG_IGN);
}

static void
test_restore(void)
{
	g_assert_cmpuint(axis_fault_guard_restore(), ==, 0);
	g_assert_true(guarded_call(body_steals, NULL, NULL));
	g_assert_cmpuint(axis_fault_guard_restore(), ==, 2);
	g_assert_cmpuint(axis_fault_guard_restore(), ==, 0);
	g_assert_false(guarded_call(body_write, NULL, NULL));
}

/* ── Not unwound ────────────────────────────────────────────────── */

static void PLAIN
body_fork(gpointer d)
{
	gint status = 0;
	pid_t pid = fork();

	if (pid == 0) {
		*null_pointer = 1;
		_exit(0);
	}
	waitpid(pid, &status, 0);
	*(gint *)d = WIFSIGNALED(status) ? WTERMSIG(status) : -1;
}

static void
test_fork(void)
{
	gint signo = 0;

#if defined(__SANITIZE_THREAD__)
	g_test_skip("ThreadSanitizer does not deliver signals in a child of a program with threads");
	return;
#endif
	g_assert_true(guarded_call(body_fork, &signo, NULL));
	g_assert_cmpint(signo, ==, SIGSEGV);
}

typedef struct
{
	const gchar        *name;
	AxisFaultGuardFunc  func;
} Fatal;

/* Each was "contained" once, with a lock held for ever. */
static const Fatal fatals[] = {
	{ "quark", body_quark }, { "localtime", body_localtime }, { "callback", body_callback }, { "class", body_class },
	{ "destroy", body_destroy }, { "ill", body_ill }, { "fpe", body_fpe }, { "sys", body_sys },
	{ "abort", body_abort }, { "g assert", body_assert }, { "g error", body_error }
};

static const gchar *const others[] = { "no code", "smash 40", "smash 48", "smash 56", "smash 64", "smash 100",
	"smash 200", "smash 1000", "thread end" };

static AxisFaultGuardFunc
find_body(const gchar *name)
{
	guint i;

	for (i = 0; i < G_N_ELEMENTS(fatals); i++) {
		if (strcmp(fatals[i].name, name) == 0)
			return fatals[i].func;
	}
	return NULL;
}

static void *
thread_end(void *data)
{
	(void)guarded_call(body_thread_end, NULL, NULL);
	return NULL;
}

static void
pthread_join_guarded(void)
{
	pthread_t thread;

	g_assert_cmpint(pthread_create(&thread, NULL, thread_end, NULL), ==, 0);
	pthread_join(thread, NULL);
}

static void run_fatal(const gchar *what);

/* The process ends, by a signal, and at once: it neither goes on nor hangs. */
static void
test_ends(gconstpointer data)
{
	gint status = 0;
	guint i;
	pid_t pid;

	for (i = 0; i < 2; i++) {
		pid = fork();
		g_assert_cmpint(pid, >=, 0);
		if (pid == 0) {
			if (freopen("/dev/null", "w", stderr) == NULL)
				_exit(0);
			alarm(20);
			run_fatal(data);
		}
		g_assert_cmpint(waitpid(pid, &status, 0), ==, pid);
		g_assert_true(WIFSIGNALED(status));
		g_assert_cmpint(WTERMSIG(status), !=, SIGALRM);
	}
}

static void
run_fatal(const gchar *what)
{
	if (g_str_equal(what, "outside"))
		body_write(NULL);
	else if (g_str_equal(what, "host"))
		(void)guarded_call(body_host, NULL, NULL);
	else if (g_str_equal(what, "after"))
		(void)guarded_call(body_write, NULL, NULL), body_write(NULL);
	else if (g_str_equal(what, "sent in a call"))
		(void)guarded_call(body_sent, NULL, NULL);
	else if (g_str_equal(what, "double-free"))
		(void)guarded_call(body_double_free, NULL, NULL);
	else if (g_str_equal(what, "stack-smash"))
		(void)guarded_call(body_smash, NULL, NULL);
	else if (g_str_equal(what, "no code"))
		axis_fault_guard_set_code(NULL, 0), (void)axis_fault_guard_call(body_write, NULL, NULL);
	else if (g_str_has_prefix(what, "smash "))
		(void)guarded_call(body_smash_n, GUINT_TO_POINTER((guint)atoi(what + 6)), NULL);
	else if (g_str_equal(what, "thread end"))
		pthread_join_guarded();
	else if (find_body(what) != NULL)
		(void)guarded_call(find_body(what), NULL, NULL);
	else
		kill(getpid(), SIGSEGV);
	_exit(0);
}

static void
test_fatal(gconstpointer data)
{
#if defined(__SANITIZE_THREAD__)
	/* It delivers a sent signal later, at a call of its own choosing. */
	if (g_str_equal(data, "sent in a call") || g_str_equal(data, "double-free")) {
		g_test_skip("ThreadSanitizer delays a signal that was sent, and its malloc() lets a double free pass");
		return;
	}
#endif
	if (g_test_subprocess()) {
		run_fatal(data);
		return;
	}
	g_test_trap_subprocess(NULL, 60 * G_USEC_PER_SEC, G_TEST_SUBPROCESS_DEFAULT);
	g_test_trap_assert_failed();
	if (!SANITIZED)
		g_test_trap_assert_stderr(strstr(data, "-") != NULL ? "*crashed: signal 6*" : "*crashed: signal 11*");
}

/* A fault that left an arena locked does not go unnoticed: the probe of
 * another thread waits for it. */
static gpointer
hold_stream(gpointer data)
{
	flockfile(stdout);
	g_atomic_int_set(&go, 10);
	while (g_atomic_int_get(&go) != 11)
		g_usleep(1000);
	funlockfile(stdout);
	return NULL;
}

static gpointer
probe_thread(gpointer data)
{
	axis_fault_guard_probe();
	g_atomic_int_set((gint *)data, 1);
	return NULL;
}

static void
test_probe(void)
{
	GThread *holder;
	GThread *probe;
	gint done = 0;

	fflush(stdout);
	g_atomic_int_set(&go, 0);
	holder = g_thread_new("holder", hold_stream, NULL);
	while (g_atomic_int_get(&go) != 10)
		g_usleep(1000);
	probe = g_thread_new("probe", probe_thread, &done);
	g_usleep(200000);
	g_assert_cmpint(g_atomic_int_get(&done), ==, 0);
	g_atomic_int_set(&go, 11);
	g_thread_join(holder);
	g_thread_join(probe);
	g_assert_cmpint(done, ==, 1);
}

/* ── In an object of its own, as a plugin is ──────────────────────── */

typedef struct
{
	const gchar *name;
	gboolean     recovered;  /* else the process ends */
	gboolean     intercepted; /* a sanitizer puts its own function where the C library's was */
} ObjectCase;

static const ObjectCase object_cases[] = {
	{ "null_write", TRUE, FALSE },
	{ "strlen", TRUE, TRUE },
	{ "null_call", TRUE, FALSE },
	{ "wild_call", TRUE, FALSE },
	{ "strcpy_checked", TRUE, TRUE },
	{ "tiny_recursion", TRUE, FALSE },
	{ "round_then_fault", TRUE, FALSE },
	{ "g_strdup", FALSE, FALSE }
};

/* As Axis's invoke_body(): a function of the daemon that calls the plugin. */
static void __attribute__((noinline))
invoke_object(gpointer data)
{
	((void (*)(void))data)();
	sink++;
}

static gpointer
object_function(const gchar *name)
{
	g_autofree gchar *symbol = g_strconcat("faults_", name, NULL);
	void *object = dlopen(AXIS_TEST_PLUGINS "/test-faults.so", RTLD_NOW | RTLD_LOCAL);
	gpointer function;

	g_assert_nonnull(object);
	function = dlsym(object, symbol);
	g_assert_nonnull(function);
	return function;
}

static gboolean
object_call(gpointer function, AxisFault *fault)
{
	gconstpointer start = NULL;
	gsize length = 0;

	g_assert_true(axis_fault_guard_find_code(function, &start, &length));
	axis_fault_guard_set_code(start, length);
	return axis_fault_guard_call(invoke_object, function, fault);
}

static void
test_object(gconstpointer data)
{
	const ObjectCase *c = data;

	if (SANITIZED && c->intercepted) {
		g_test_skip("the sanitizer's own string functions are not the C library's leaves");
		return;
	}
	if (g_test_subprocess()) {
		AxisFault fault;
		gpointer function = object_function(c->name);
		gint rounding = fegetround();

		g_assert_false(object_call(function, &fault));
		g_assert_cmpint(fault.signo, ==, SIGSEGV);
		/* What the call changed of this thread is put back. */
		g_assert_cmpint(fegetround(), ==, rounding);
		/* And the next call runs. */
		g_assert_true(object_call(object_function("ok"), NULL));
		return;
	}
	g_test_trap_subprocess(NULL, 60 * G_USEC_PER_SEC, G_TEST_SUBPROCESS_DEFAULT);
	if (c->recovered)
		g_test_trap_assert_passed();
	else
		g_test_trap_assert_failed();
}

static gpointer
object_in_thread(gpointer data)
{
	return GINT_TO_POINTER(object_call(object_function(data), NULL));
}

static void
test_object_thread(void)
{
	GThread *thread = g_thread_new("object", object_in_thread, (gpointer)"null_write");

	g_assert_false(GPOINTER_TO_INT(g_thread_join(thread)));
}

/* The walk takes no lock of the loader: a fault is unwound at once while
 * another thread holds it (the premise of the handler). */
static gint loader_held;

static int
hold_loader(struct dl_phdr_info *info, size_t size, void *data)
{
	if (g_atomic_int_get(&loader_held) == 0) {
		g_atomic_int_set(&loader_held, 1);
		g_usleep(3 * G_USEC_PER_SEC);
	}
	return 1;
}

static gpointer
loader_thread(gpointer data)
{
	(void)dl_iterate_phdr(hold_loader, NULL);
	return NULL;
}

static void
test_loader_held(gconstpointer data)
{
	gpointer function = object_function(data);
	gconstpointer code_of = NULL;
	gsize length = 0;
	GThread *thread;
	gint64 start;

	/* (Finding the code takes the loader's lock: before it is held.) */
	g_assert_true(axis_fault_guard_find_code(function, &code_of, &length));
	axis_fault_guard_set_code(code_of, length);
	g_atomic_int_set(&loader_held, 0);
	thread = g_thread_new("loader", loader_thread, NULL);
	while (g_atomic_int_get(&loader_held) == 0)
		g_usleep(1000);
	start = g_get_monotonic_time();
	g_assert_false(axis_fault_guard_call(invoke_object, function, NULL));
	g_assert_cmpint(g_get_monotonic_time() - start, <, G_USEC_PER_SEC);
	g_thread_join(thread);
}

/* Why axis_fault_guard_init() refused in this process, or NULL: on aarch64
 * for now, with a C library that has no _dl_find_object(), or in a debug
 * build told so (AXIS_DEBUG_GUARD_PROBLEM).  Read from the guard itself, never
 * from the processor or the variable, so that x86-64 runs every case. */
static const gchar *refused;
static struct sigaction segv_before_init;

/* What Axis promises there: it says why, a later init says the same, no
 * handler of the guard's is put in, and a guarded call runs nothing. */
static void
test_refused(void)
{
	struct sigaction now;
	AxisFault fault;
	gint ran = 0;

	g_assert_nonnull(refused);
	g_assert_cmpstr(refused, !=, "");
#if defined(__aarch64__)
	g_assert_nonnull(strstr(refused, "aarch64"));
#elif defined(__x86_64__)
	g_assert_true(strstr(refused, "_dl_find_object()") != NULL || strstr(refused, "AXIS_DEBUG_GUARD_PROBLEM") != NULL);
#endif
	g_assert_false(axis_fault_guard_init());
	g_assert_cmpstr(axis_fault_guard_get_problem(), ==, refused);
	g_assert_cmpint(sigaction(SIGSEGV, NULL, &now), ==, 0);
	g_assert_true(now.sa_sigaction == segv_before_init.sa_sigaction);
	g_assert_cmpint(now.sa_flags, ==, segv_before_init.sa_flags);
	g_assert_cmpuint(axis_fault_guard_restore(), ==, 0);
	memset(&fault, 0xff, sizeof(fault));
	g_assert_false(guarded_call(body_ok, &ran, &fault));
	g_assert_cmpint(ran, ==, 0);
	g_assert_cmpint(fault.signo, ==, 0);
	g_assert_false(axis_fault_guard_is_armed());
	g_assert_cmpuint(axis_fault_guard_get_count(), ==, 0);
}

static void
skip_refused(gconstpointer data)
{
	g_test_skip_printf("the fault guard cannot be set up on this machine: %s", refused);
}

/* A case that needs the guard: skipped, with the reason, where it refused. */
static void
add_guarded(const gchar *path, GTestFunc func)
{
	if (refused != NULL)
		g_test_add_data_func(path, NULL, skip_refused);
	else
		g_test_add_func(path, func);
}

static void
add_guarded_data(const gchar *path, gconstpointer data, GTestDataFunc func)
{
	g_test_add_data_func(path, data, refused != NULL ? skip_refused : func);
}

int
main(
	int    argc,
	char **argv
){
	guint i;

	if (!SANITIZED)
		axis_crash_report_install("axis", "test");
	g_test_init(&argc, &argv, NULL);
	g_assert_cmpint(guarded_call(body_ok, &argc, NULL), ==, FALSE);
	g_assert_cmpint(sigaction(SIGSEGV, NULL, &segv_before_init), ==, 0);
	if (axis_fault_guard_init()) {
		g_assert_true(axis_fault_guard_init());
	} else {
		refused = axis_fault_guard_get_problem();
		g_assert_nonnull(refused);
	}

	g_assert_true(axis_fault_guard_find_code(&code, &code, &code_length));
	if (refused != NULL)
		g_test_add_func("/fault-guard/refused", test_refused);
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *path = g_strconcat("/fault-guard/unwound/", cases[i].name, NULL);

		add_guarded_data(path, &cases[i], test_case);
	}
	add_guarded("/fault-guard/address", test_address);
	add_guarded("/fault-guard/nested", test_nested);
	add_guarded("/fault-guard/mask", test_mask);
	add_guarded("/fault-guard/depth", test_depth);
	add_guarded("/fault-guard/many", test_many);
	add_guarded("/fault-guard/threads", test_threads);
	add_guarded("/fault-guard/restore", test_restore);
	add_guarded("/fault-guard/fork", test_fork);
	/* A fault outside a call, and a signal sent outside one, end the process
	 * with or without the guard. */
	g_test_add_data_func("/fault-guard/fatal/outside", "outside", test_fatal);
	add_guarded_data("/fault-guard/fatal/host", "host", test_fatal);
	add_guarded_data("/fault-guard/fatal/after", "after", test_fatal);
	g_test_add_data_func("/fault-guard/fatal/sent", "sent", test_fatal);
	add_guarded_data("/fault-guard/fatal/sent-in-call", "sent in a call", test_fatal);
	add_guarded_data("/fault-guard/fatal/double-free", "double-free", test_fatal);
	add_guarded_data("/fault-guard/fatal/stack-smash", "stack-smash", test_fatal);
	for (i = 0; i < G_N_ELEMENTS(fatals); i++) {
		g_autofree gchar *path = g_strdelimit(g_strconcat("/fault-guard/ends/", fatals[i].name, NULL), " ", '-');

		add_guarded_data(path, fatals[i].name, test_ends);
	}
	for (i = 0; i < G_N_ELEMENTS(others); i++) {
		g_autofree gchar *path = g_strdelimit(g_strconcat("/fault-guard/ends/", others[i], NULL), " ", '-');

		add_guarded_data(path, others[i], test_ends);
	}
	/* (The probe of the C library's locks needs no guard.) */
	g_test_add_func("/fault-guard/probe", test_probe);
	for (i = 0; i < G_N_ELEMENTS(object_cases); i++) {
		g_autofree gchar *path = g_strdup_printf("/fault-guard/object/%s", object_cases[i].name);

		add_guarded_data(path, &object_cases[i], test_object);
	}
	add_guarded("/fault-guard/object-thread", test_object_thread);
	add_guarded_data("/fault-guard/loader-held/null-write", "null_write", test_loader_held);
	add_guarded_data("/fault-guard/loader-held/wild-call", "wild_call", test_loader_held);
	return g_test_run();
}
