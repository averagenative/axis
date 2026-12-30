/*
 * test-plugin-thread.c - deadlines, faults and the probe
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <dlfcn.h>
#include <signal.h>
#include <string.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

#include <glib-unix.h>

#include "plugin/axis-plugin-thread.h"

#define PLAIN __attribute__((noinline, no_sanitize_address, no_sanitize_undefined))

#if defined(__SANITIZE_ADDRESS__)
extern const char *__asan_default_options(void);

const char *
__asan_default_options(void)
{
	return "handle_segv=0:handle_abort=0:handle_sigbus=0:handle_sigfpe=0:handle_sigill=0:handle_sigtrap=0";
}
#endif

typedef struct
{
	gint value;
	gint release; /* what body_wait() waits for */
	gpointer value_function; /* invoke_object(): the object's function */
} Data;

static gint * volatile null_pointer;
static gint freed;
static gint entered;
static gint probe_go;
static gint died;
static GMutex never;
static gconstpointer code;
static gsize code_length;

static void
data_free(gpointer d)
{
	g_atomic_int_inc(&freed);
	g_free(d);
}

static Data *
data_new(void)
{
	return g_new0(Data, 1);
}

static void body_ok(gpointer d) { ((Data *)d)->value = axis_plugin_thread_is_current() ? 7 : 8; }
static GThread *faulted_thread;
static GThread *last_thread;

static void PLAIN
body_fault(gpointer d)
{
	faulted_thread = g_thread_self();
	*null_pointer = 1;
}

static void body_self(gpointer d) { last_thread = g_thread_self(); }
static void body_steal(gpointer d) { signal(SIGSEGV, SIG_DFL); }

/* The context that GIO's asynchronous calls of a plugin attach to: the
 * thread's own, and nothing of an earlier call beneath it. */
static GMainContext *first_context;

static gint context_found;

static void
body_context(gpointer d)
{
	GMainContext *now = g_main_context_get_thread_default();

	last_thread = g_thread_self();
	context_found = now != NULL && now != g_main_context_default() ? 1 : 0;
	if (first_context == NULL) {
		first_context = now;
		return;
	}
	context_found += now == first_context ? 10 : 0;
	g_main_context_pop_thread_default(now);
	context_found += g_main_context_get_thread_default() == NULL ? 100 : 0;
	g_main_context_push_thread_default(now);
}

static gint let_go;

static void
body_wait(gpointer d)
{
	g_atomic_int_inc(&entered);
	while (!g_atomic_int_get(&let_go))
		g_usleep(1000);
	((Data *)d)->value = 9;
}

static void
body_spin(gpointer d)
{
	g_atomic_int_inc(&entered);
	while (!g_atomic_int_get(&let_go))
		;
}

static void
body_lock(gpointer d)
{
	g_atomic_int_inc(&entered);
	g_mutex_lock(&never);
	g_mutex_unlock(&never);
}

static void
body_nested(gpointer d)
{
	((Data *)d)->value = axis_plugin_thread_call("inner", body_ok, data_new(), data_free, NULL, 0, 1000, NULL, NULL);
}

static AxisPluginCallStatus
call(AxisFaultGuardFunc func, guint ms, gint *value)
{
	gpointer keep = NULL;
	AxisPluginCallStatus status;

	status = axis_plugin_thread_call("example", func, data_new(), data_free, code, code_length, ms, &keep, NULL);
	if (value != NULL)
		*value = keep != NULL ? ((Data *)keep)->value : -1;
	g_assert_cmpint(keep != NULL, ==, status == AXIS_PLUGIN_CALL_OK || status == AXIS_PLUGIN_CALL_HANDLERS);
	g_free(keep);
	return status;
}

/* As call(), and back once the call's thread is idle again, so that the next
 * call is given it.  A call's end is told before its thread is idle again:
 * the next call may otherwise be given another.  Its data is freed by the
 * last of the two that hold the call, and the thread lets go of it only once
 * it is idle.  Only in a process of its own is the next call given that
 * thread for certain: elsewhere another may be made idle after it. */
static AxisPluginCallStatus
call_until_idle(AxisFaultGuardFunc func)
{
	gint before = g_atomic_int_get(&freed);
	AxisPluginCallStatus status;

	status = axis_plugin_thread_call("example", func, data_new(), data_free, code, code_length, 10000, NULL, NULL);
	while (g_atomic_int_get(&freed) == before)
		g_usleep(1000);
	return status;
}

static void
wait_lost(guint want)
{
	guint i;

	for (i = 0; i < 20000 && axis_plugin_thread_get_lost(NULL) != want; i++)
		g_usleep(1000);
	g_assert_cmpuint(axis_plugin_thread_get_lost(NULL), ==, want);
}

static void
test_ok(void)
{
	gint value = 0;
	guint i;

	for (i = 0; i < 2000; i++) {
		g_assert_cmpint(call(body_ok, 10000, &value), ==, AXIS_PLUGIN_CALL_OK);
		g_assert_cmpint(value, ==, 7);
	}
	g_assert_cmpuint(axis_plugin_thread_get_lost(NULL), ==, 0);
}

static void
test_fault(void)
{
	AxisFault fault;
	guint lost = axis_plugin_thread_get_lost(NULL);
	gint before = freed;

	g_assert_cmpint(axis_plugin_thread_call("example", body_fault, data_new(), data_free, code, code_length, 10000, NULL, &fault), ==,
		AXIS_PLUGIN_CALL_FAULT);
	g_assert_cmpint(fault.signo, ==, SIGSEGV);
	wait_lost(lost + 1);
	while (g_atomic_int_get(&freed) != before + 1)
		g_usleep(1000);
	/* The thread that faulted is never used again. */
	g_usleep(50000);
	g_assert_cmpint(call(body_self, 10000, NULL), ==, AXIS_PLUGIN_CALL_OK);
	g_assert_true(last_thread != faulted_thread);
}

static void
test_handlers(void)
{
	g_assert_cmpint(call(body_steal, 10000, NULL), ==, AXIS_PLUGIN_CALL_HANDLERS);
	g_assert_cmpint(call(body_fault, 10000, NULL), ==, AXIS_PLUGIN_CALL_FAULT);
}

/* Each call runs with the thread's own context as its default, pushed for
 * the call and taken off after it: the second call on the thread finds the
 * same one, and only one.  (In a process of its own: see call_until_idle().) */
static void
test_own_context(void)
{
	GThread *first;

	if (!g_test_subprocess()) {
		g_test_trap_subprocess(NULL, 60 * G_USEC_PER_SEC, G_TEST_SUBPROCESS_DEFAULT);
		g_test_trap_assert_passed();
		return;
	}
	first_context = NULL;
	g_assert_cmpint(call_until_idle(body_context), ==, AXIS_PLUGIN_CALL_OK);
	g_assert_cmpint(context_found, ==, 1);
	first = last_thread;
	g_assert_cmpint(call_until_idle(body_context), ==, AXIS_PLUGIN_CALL_OK);
	g_assert_true(last_thread == first);
	g_assert_cmpint(context_found, ==, 111);
	g_assert_true(g_main_context_get_thread_default() == NULL);
}

static void
test_nested(void)
{
	gint value = 0;

	g_assert_cmpint(call(body_nested, 10000, &value), ==, AXIS_PLUGIN_CALL_OK);
	g_assert_cmpint(value, ==, AXIS_PLUGIN_CALL_REFUSED);
}

/* The frees of the abandoned call's data alone.  Not freed: a faulted thread
 * of an earlier test may free its call's data only now, since the last of the
 * two that hold a call frees it. */
static gint abandoned_freed;

static void
abandoned_free(gpointer d)
{
	g_atomic_int_inc(&abandoned_freed);
	g_free(d);
}

/* Abandoned: the caller is let go at the deadline, what the call owns stays
 * until it returns, and the thread is used again afterwards. */
static void
abandon(AxisFaultGuardFunc func)
{
	guint lost = axis_plugin_thread_get_lost(NULL);
	guint running = 0;
	gint64 start = g_get_monotonic_time();

	g_atomic_int_set(&let_go, 0);
	g_atomic_int_set(&entered, 0);
	g_mutex_lock(&never);
	g_atomic_int_set(&abandoned_freed, 0);
	g_assert_cmpint(axis_plugin_thread_call("example", func, data_new(), abandoned_free, code, code_length, 100, NULL, NULL),
		==, AXIS_PLUGIN_CALL_TIMEOUT);
	g_assert_cmpint(g_get_monotonic_time() - start, >=, 100000);
	g_assert_cmpuint(axis_plugin_thread_get_lost(&running), ==, lost + 1);
	g_assert_cmpuint(running, ==, 1);
	g_usleep(50000);
	g_assert_cmpint(g_atomic_int_get(&abandoned_freed), ==, 0);
	g_assert_cmpint(call(body_ok, 10000, NULL), ==, AXIS_PLUGIN_CALL_OK);
	g_atomic_int_set(&let_go, 1);
	g_mutex_unlock(&never);
	wait_lost(lost);
	while (g_atomic_int_get(&abandoned_freed) != 1)
		g_usleep(1000);
}

static void test_sleep(void) { abandon(body_wait); }
static void test_spin(void) { abandon(body_spin); }
static void test_lock(void) { abandon(body_lock); }

static void
body_wait_fault(gpointer d)
{
	body_wait(d);
	body_fault(d);
	g_atomic_int_inc(&entered);
}

/* A call that was abandoned and faults later is one lost thread, not two. */
static void
test_late_fault(void)
{
	guint lost = axis_plugin_thread_get_lost(NULL);
	guint running = 0;

	g_atomic_int_set(&let_go, 0);
	g_assert_cmpint(call(body_wait_fault, 50, NULL), ==, AXIS_PLUGIN_CALL_TIMEOUT);
	g_atomic_int_set(&let_go, 1);
	do {
		g_usleep(1000);
		(void)axis_plugin_thread_get_lost(&running);
	} while (running != 0);
	g_assert_cmpuint(axis_plugin_thread_get_lost(NULL), ==, lost + 1);
}

/* The deadline and the return race: whichever wins, nothing is leaked or
 * freed twice (the sanitizer says so) and the counts come back. */
static void
body_race(gpointer d)
{
	g_usleep(1000);
}

static gpointer
racer(gpointer data)
{
	guint i;

	for (i = 0; i < 300; i++) {
		AxisPluginCallStatus status = call(body_race, 1, NULL);

		g_assert_true(status == AXIS_PLUGIN_CALL_OK || status == AXIS_PLUGIN_CALL_TIMEOUT ||
			status == AXIS_PLUGIN_CALL_REFUSED);
	}
	return NULL;
}

static void
test_race(void)
{
	GThread *threads[16];
	guint lost = axis_plugin_thread_get_lost(NULL);
	guint i;

	for (i = 0; i < G_N_ELEMENTS(threads); i++)
		threads[i] = g_thread_new("racer", racer, NULL);
	for (i = 0; i < G_N_ELEMENTS(threads); i++)
		g_thread_join(threads[i]);
	wait_lost(lost);
}

static void
test_cap(void)
{
	guint lost = axis_plugin_thread_get_lost(NULL);
	guint i;

	g_atomic_int_set(&let_go, 0);
	axis_plugin_thread_set_max_lost_each(G_MAXUINT);
	for (i = lost; i < AXIS_PLUGIN_MAX_LOST; i++)
		g_assert_cmpint(call(body_wait, 5, NULL), ==, AXIS_PLUGIN_CALL_TIMEOUT);
	g_assert_cmpint(call(body_ok, 10000, NULL), ==, AXIS_PLUGIN_CALL_REFUSED);
	g_atomic_int_set(&let_go, 1);
	wait_lost(lost);
	axis_plugin_thread_set_max_lost_each(AXIS_PLUGIN_MAX_LOST_EACH);
	g_assert_cmpint(call(body_ok, 10000, NULL), ==, AXIS_PLUGIN_CALL_OK);
}

/* One plugin that hangs uses up its own share, and not the others'. */
static void
test_cap_each(void)
{
	guint lost = axis_plugin_thread_get_lost(NULL);
	guint i;

	g_atomic_int_set(&let_go, 0);
	for (i = 0; i < AXIS_PLUGIN_MAX_LOST_EACH; i++) {
		Data *data = data_new();

		g_assert_cmpint(axis_plugin_thread_call("greedy", body_wait, data, data_free, code, code_length, 5, NULL, NULL),
			==, AXIS_PLUGIN_CALL_TIMEOUT);
	}
	g_assert_cmpuint(axis_plugin_thread_get_lost_of("greedy"), ==, AXIS_PLUGIN_MAX_LOST_EACH);
	g_assert_cmpint(axis_plugin_thread_call("greedy", body_ok, data_new(), data_free, code, code_length, 10000, NULL,
		NULL), ==, AXIS_PLUGIN_CALL_REFUSED);
	g_assert_cmpint(call(body_ok, 10000, NULL), ==, AXIS_PLUGIN_CALL_OK);
	g_atomic_int_set(&let_go, 1);
	wait_lost(lost);
	g_assert_cmpuint(axis_plugin_thread_get_lost_of("greedy"), ==, 0);
}

static void
stuck_probe(void)
{
	while (!g_atomic_int_get(&probe_go))
		g_usleep(1000);
}

static void
note_death(void)
{
	g_atomic_int_set(&died, 1);
	g_atomic_int_set(&probe_go, 1);
}

static void
test_probe_stuck(void)
{
	axis_plugin_thread_set_hooks(stuck_probe, 100, note_death);
	g_assert_cmpint(call(body_fault, 10000, NULL), ==, AXIS_PLUGIN_CALL_FAULT);
	axis_plugin_thread_set_hooks(NULL, 0, NULL);
	g_assert_cmpint(died, ==, 1);
}

/* The same, of a call that nobody waits for any more. */
static void
test_probe_stuck_late(void)
{
	guint i;

	g_atomic_int_set(&died, 0);
	g_atomic_int_set(&probe_go, 0);
	g_atomic_int_set(&let_go, 0);
	axis_plugin_thread_set_hooks(stuck_probe, 100, note_death);
	g_assert_cmpint(call(body_wait_fault, 50, NULL), ==, AXIS_PLUGIN_CALL_TIMEOUT);
	g_atomic_int_set(&let_go, 1);
	for (i = 0; i < 5000 && g_atomic_int_get(&died) == 0; i++)
		g_usleep(1000);
	g_assert_cmpint(g_atomic_int_get(&died), ==, 1);
	axis_plugin_thread_set_hooks(NULL, 0, NULL);
}

static void
body_block(gpointer d)
{
	sigset_t all;

	last_thread = g_thread_self();
	sigfillset(&all);
	pthread_sigmask(SIG_BLOCK, &all, NULL);
}

/* One plugin blocks the signals and returns; the next one's fault, on the
 * same thread, is still caught.  (In a process of its own: see
 * call_until_idle().  Were the mask not put back, the fault would end it.) */
static void
test_mask(void)
{
	if (!g_test_subprocess()) {
		g_test_trap_subprocess(NULL, 60 * G_USEC_PER_SEC, G_TEST_SUBPROCESS_DEFAULT);
		g_test_trap_assert_passed();
		return;
	}
	g_assert_cmpint(call_until_idle(body_block), ==, AXIS_PLUGIN_CALL_HANDLERS);
	g_assert_cmpint(call(body_fault, 10000, NULL), ==, AXIS_PLUGIN_CALL_FAULT);
	g_assert_true(last_thread == faulted_thread);
}

static gint stolen;

static void
body_steal_and_wait(gpointer d)
{
	signal(SIGSEGV, SIG_DFL);
	g_atomic_int_set(&stolen, 1);
	body_wait(d);
}

static gpointer
steal_thread(gpointer data)
{
	return GINT_TO_POINTER(call(body_steal_and_wait, 20000, NULL));
}

static gint other_go;

static void
body_other(gpointer d)
{
	g_atomic_int_set(&stolen, 2);
	while (!g_atomic_int_get(&other_go))
		g_usleep(1000);
}

static gpointer
other_thread(gpointer data)
{
	return GINT_TO_POINTER(axis_plugin_thread_call("other", body_other, data_new(), data_free, code, code_length, 20000, NULL,
		NULL));
}

/* One that runs while another replaces them, and returns first, is not
 * blamed for it; and from then on faults are caught again. */
static void
test_handlers_other(void)
{
	GThread *other;
	GThread *thread;

	g_atomic_int_set(&let_go, 0);
	g_atomic_int_set(&other_go, 0);
	g_atomic_int_set(&stolen, 0);
	other = g_thread_new("other", other_thread, NULL);
	while (g_atomic_int_get(&stolen) != 2)
		g_usleep(1000);
	thread = g_thread_new("steal", steal_thread, NULL);
	while (g_atomic_int_get(&stolen) != 1)
		g_usleep(1000);
	g_atomic_int_set(&other_go, 1);
	g_assert_cmpint(GPOINTER_TO_INT(g_thread_join(other)), ==, AXIS_PLUGIN_CALL_OK);
	g_assert_cmpint(call(body_fault, 10000, NULL), ==, AXIS_PLUGIN_CALL_FAULT);
	g_atomic_int_set(&let_go, 1);
	(void)g_thread_join(thread);
}

static void
body_ignore(gpointer d)
{
	signal(SIGCHLD, SIG_IGN);
	signal(SIGTERM, SIG_IGN);
}

/* Ignored, Axis could be neither stopped nor told of a child's end. */
static void
test_ignored(void)
{
	struct sigaction now;

	g_assert_cmpint(call(body_ignore, 10000, NULL), ==, AXIS_PLUGIN_CALL_HANDLERS);
	g_assert_cmpint(sigaction(SIGCHLD, NULL, &now), ==, 0);
	g_assert_true(now.sa_handler != SIG_IGN);
	g_assert_cmpint(sigaction(SIGTERM, NULL, &now), ==, 0);
	g_assert_true(now.sa_handler != SIG_IGN);
}

static void
on_term(int signo)
{
}

static void PLAIN
body_own_handlers(gpointer d)
{
	struct sigaction mine;

	memset(&mine, 0, sizeof(mine));
	mine.sa_handler = on_term;
	(void)sigaction(SIGTERM, &mine, NULL);
	(void)signal(SIGPIPE, SIG_DFL);
	(void)signal(SIGHUP, on_term);
}

static gint term_set;
static gint term_go;
static gint second_in;
static gint second_go;

static void PLAIN
body_term_wait(gpointer d)
{
	struct sigaction mine;

	memset(&mine, 0, sizeof(mine));
	mine.sa_handler = on_term;
	(void)sigaction(SIGTERM, &mine, NULL);
	g_atomic_int_set(&term_set, 1);
	while (!g_atomic_int_get(&term_go))
		g_usleep(1000);
}

static void
body_second(gpointer d)
{
	g_atomic_int_set(&second_in, 1);
	while (!g_atomic_int_get(&second_go))
		g_usleep(1000);
}

static gpointer
first_thread(gpointer data)
{
	return GINT_TO_POINTER(axis_plugin_thread_call("first", body_term_wait, data_new(), data_free, code, code_length, 20000,
		NULL, NULL));
}

static gpointer
second_thread(gpointer data)
{
	return GINT_TO_POINTER(axis_plugin_thread_call("second", body_second, data_new(), data_free, code, code_length, 20000,
		NULL, NULL));
}

/* Two calls at once: one replaces SIGTERM's handler, the other begins while it
 * is replaced.  Axis's own is what is put back, never the first one's, and
 * the second is not blamed for what the first did. */
static void
test_handlers_overlap(void)
{
	struct sigaction axis_own;
	struct sigaction now;
	GThread *first;
	GThread *second;

	g_assert_cmpint(sigaction(SIGTERM, NULL, &axis_own), ==, 0);
	g_atomic_int_set(&term_set, 0);
	g_atomic_int_set(&term_go, 0);
	g_atomic_int_set(&second_in, 0);
	g_atomic_int_set(&second_go, 0);
	first = g_thread_new("first", first_thread, NULL);
	while (!g_atomic_int_get(&term_set))
		g_usleep(1000);
	second = g_thread_new("second", second_thread, NULL);
	while (!g_atomic_int_get(&second_in))
		g_usleep(1000);
	g_atomic_int_set(&term_go, 1);
	/* Who did it is not known while another call runs: nobody is blamed. */
	g_assert_cmpint(GPOINTER_TO_INT(g_thread_join(first)), ==, AXIS_PLUGIN_CALL_OK);
	g_assert_cmpint(sigaction(SIGTERM, NULL, &now), ==, 0);
	g_assert_true(now.sa_handler == axis_own.sa_handler);
	g_atomic_int_set(&second_go, 1);
	g_assert_cmpint(GPOINTER_TO_INT(g_thread_join(second)), ==, AXIS_PLUGIN_CALL_OK);
	g_assert_cmpint(sigaction(SIGTERM, NULL, &now), ==, 0);
	g_assert_true(now.sa_handler == axis_own.sa_handler);
}

/* Axis changes SIGTERM's handler itself (a signal's source removed, as
 * when it stops) while a call runs: the call is not blamed, Axis's change is
 * not undone, and the new handler is the one put back after a call that does
 * replace it. */
static void
on_axis_term(int signo)
{
}

static void
test_handlers_axis(void)
{
	struct sigaction before;
	struct sigaction axis_new;
	struct sigaction now;
	GThread *second;

	g_assert_cmpint(sigaction(SIGTERM, NULL, &before), ==, 0);
	g_atomic_int_set(&second_in, 0);
	g_atomic_int_set(&second_go, 0);
	second = g_thread_new("second", second_thread, NULL);
	while (!g_atomic_int_get(&second_in))
		g_usleep(1000);
	axis_plugin_thread_signals_changing();
	memset(&axis_new, 0, sizeof(axis_new));
	axis_new.sa_handler = on_axis_term;
	g_assert_cmpint(sigaction(SIGTERM, &axis_new, NULL), ==, 0);
	g_atomic_int_set(&second_go, 1);
	g_assert_cmpint(GPOINTER_TO_INT(g_thread_join(second)), ==, AXIS_PLUGIN_CALL_OK);
	g_assert_cmpint(sigaction(SIGTERM, NULL, &now), ==, 0);
	g_assert_true(now.sa_handler == on_axis_term);
	axis_plugin_thread_signals_changed();

	g_assert_cmpint(call(body_own_handlers, 10000, NULL), ==, AXIS_PLUGIN_CALL_HANDLERS);
	g_assert_cmpint(sigaction(SIGTERM, NULL, &now), ==, 0);
	g_assert_true(now.sa_handler == on_axis_term);

	axis_plugin_thread_signals_changing();
	g_assert_cmpint(sigaction(SIGTERM, &before, NULL), ==, 0);
	axis_plugin_thread_signals_changed();
}

static gpointer
given_up_thread(gpointer data)
{
	return GINT_TO_POINTER(axis_plugin_thread_call("first", (AxisFaultGuardFunc)data, data_new(), data_free, code,
		code_length, 200, NULL, NULL));
}

/* A call that is given up runs on.  One that began beside it and returns
 * while it still runs is not blamed for what it did, and Axis's handler is
 * put back. */
static void
test_handlers_given_up(void)
{
	guint lost = axis_plugin_thread_get_lost(NULL);
	struct sigaction axis_own;
	struct sigaction now;
	GThread *first;
	GThread *second;

	g_assert_cmpint(sigaction(SIGTERM, NULL, &axis_own), ==, 0);
	g_atomic_int_set(&term_set, 0);
	g_atomic_int_set(&term_go, 0);
	g_atomic_int_set(&second_in, 0);
	g_atomic_int_set(&second_go, 0);
	first = g_thread_new("first", given_up_thread, body_term_wait);
	while (!g_atomic_int_get(&term_set))
		g_usleep(1000);
	second = g_thread_new("second", second_thread, NULL);
	while (!g_atomic_int_get(&second_in))
		g_usleep(1000);
	g_assert_cmpint(GPOINTER_TO_INT(g_thread_join(first)), ==, AXIS_PLUGIN_CALL_TIMEOUT);
	g_atomic_int_set(&second_go, 1);
	g_assert_cmpint(GPOINTER_TO_INT(g_thread_join(second)), ==, AXIS_PLUGIN_CALL_OK);
	g_assert_cmpint(sigaction(SIGTERM, NULL, &now), ==, 0);
	g_assert_true(now.sa_handler == axis_own.sa_handler);
	g_atomic_int_set(&term_go, 1);
	wait_lost(lost);
	g_assert_cmpint(sigaction(SIGTERM, NULL, &now), ==, 0);
	g_assert_true(now.sa_handler == axis_own.sa_handler);
}

static gint late_go;

static void PLAIN
body_late_term(gpointer d)
{
	while (!g_atomic_int_get(&late_go))
		g_usleep(1000);
	body_term_wait(d);
}

/* A call that was given up replaces SIGTERM's handler afterwards: the next
 * call does not take that one as Axis's, and Axis's is what is put back,
 * then and when the given-up call ends. */
static void
test_handlers_given_up_later(void)
{
	guint lost = axis_plugin_thread_get_lost(NULL);
	struct sigaction axis_own;
	struct sigaction now;

	g_assert_cmpint(sigaction(SIGTERM, NULL, &axis_own), ==, 0);
	g_atomic_int_set(&late_go, 0);
	g_atomic_int_set(&term_set, 0);
	g_atomic_int_set(&term_go, 0);
	g_assert_cmpint(GPOINTER_TO_INT(given_up_thread(body_late_term)), ==, AXIS_PLUGIN_CALL_TIMEOUT);
	g_atomic_int_set(&late_go, 1);
	while (!g_atomic_int_get(&term_set))
		g_usleep(1000);
	g_assert_cmpint(call(body_ok, 10000, NULL), ==, AXIS_PLUGIN_CALL_OK);
	g_assert_cmpint(sigaction(SIGTERM, NULL, &now), ==, 0);
	g_assert_true(now.sa_handler == axis_own.sa_handler);
	g_atomic_int_set(&term_go, 1);
	wait_lost(lost);
	g_assert_cmpint(sigaction(SIGTERM, NULL, &now), ==, 0);
	g_assert_true(now.sa_handler == axis_own.sa_handler);
}

static void
on_child(int signo)
{
}

static void PLAIN
body_child_handler(gpointer d)
{
	struct sigaction mine;

	memset(&mine, 0, sizeof(mine));
	mine.sa_handler = on_child;
	(void)sigaction(SIGCHLD, &mine, NULL);
}

static void
body_child_default(gpointer d)
{
	(void)signal(SIGCHLD, SIG_DFL);
}

/* A plugin's handler of SIGCHLD where Axis had none is never taken as
 * Axis's: a call that takes it away again is not blamed, and it is not put
 * back. */
static void
test_child_not_axis(void)
{
	struct sigaction now;

	g_assert_cmpint(sigaction(SIGCHLD, NULL, &now), ==, 0);
	g_assert_true(now.sa_handler == SIG_DFL);
	g_assert_cmpint(call(body_child_handler, 10000, NULL), ==, AXIS_PLUGIN_CALL_OK);
	g_assert_cmpint(call(body_child_default, 10000, NULL), ==, AXIS_PLUGIN_CALL_OK);
	g_assert_cmpint(sigaction(SIGCHLD, NULL, &now), ==, 0);
	g_assert_true(now.sa_handler == SIG_DFL);
}

/* GLib's handler of every signal it watches, SIGTERM's here. */
static struct sigaction glib_action;

/* As GLib does the first time it watches a child, where it has no pidfd. */
static void
body_glib_child(gpointer d)
{
	(void)sigaction(SIGCHLD, &glib_action, NULL);
}

/* GLib's own handler of SIGCHLD, set during a call, is Axis's from then on: a
 * call that replaces it is blamed, and GLib's is put back. */
static void
test_child_glib(void)
{
	GSource *term_source;
	struct sigaction now;

	axis_plugin_thread_signals_changing();
	term_source = g_unix_signal_source_new(SIGTERM);
	axis_plugin_thread_signals_changed();
	g_assert_cmpint(sigaction(SIGTERM, NULL, &glib_action), ==, 0);
	g_assert_cmpint(call(body_glib_child, 10000, NULL), ==, AXIS_PLUGIN_CALL_OK);
	g_assert_cmpint(sigaction(SIGCHLD, NULL, &now), ==, 0);
	g_assert_true(now.sa_handler == glib_action.sa_handler);
	g_assert_cmpint(call(body_child_handler, 10000, NULL), ==, AXIS_PLUGIN_CALL_HANDLERS);
	g_assert_cmpint(sigaction(SIGCHLD, NULL, &now), ==, 0);
	g_assert_true(now.sa_handler == glib_action.sa_handler);
	axis_plugin_thread_signals_changing();
	(void)signal(SIGCHLD, SIG_DFL);
	g_source_unref(term_source);
	axis_plugin_thread_signals_changed();
}

static void
body_first_socket(gpointer d)
{
	/* (GLib ignores SIGPIPE when the first socket is made; this is how.) */
	(void)signal(SIGPIPE, SIG_IGN);
}

static void
body_pipe_default(gpointer d)
{
	(void)signal(SIGPIPE, SIG_DFL);
}

/* SIGPIPE ignored during a call where Axis had the default is not blamed,
 * and is Axis's from then on: a call that puts the default back is. */
static void
test_pipe_ignored(void)
{
	struct sigaction now;

	axis_plugin_thread_signals_changing();
	(void)signal(SIGPIPE, SIG_DFL);
	axis_plugin_thread_signals_changed();
	g_assert_cmpint(call(body_first_socket, 10000, NULL), ==, AXIS_PLUGIN_CALL_OK);
	g_assert_cmpint(sigaction(SIGPIPE, NULL, &now), ==, 0);
	g_assert_true(now.sa_handler == SIG_IGN);
	g_assert_cmpint(call(body_pipe_default, 10000, NULL), ==, AXIS_PLUGIN_CALL_HANDLERS);
	g_assert_cmpint(sigaction(SIGPIPE, NULL, &now), ==, 0);
	g_assert_true(now.sa_handler == SIG_IGN);
}

/* A call given up while one request to the database has lasted long is the
 * database's stall; one that is in a short request of many is the plugin's
 * loop. */
static AxisPluginCallWatch *long_watch;
static AxisPluginCallWatch *short_watch;
static gint stall_bodies_ended;

static void
body_one_long_request(gpointer d)
{
	axis_plugin_call_watch_enter(long_watch);
	g_usleep(5 * G_USEC_PER_SEC);
	axis_plugin_call_watch_leave(long_watch);
	g_atomic_int_inc(&stall_bodies_ended);
}

static void
body_short_requests(gpointer d)
{
	gint64 until = g_get_monotonic_time() + 6 * G_USEC_PER_SEC;

	while (g_get_monotonic_time() < until) {
		axis_plugin_call_watch_enter(short_watch);
		g_usleep(200000);
		axis_plugin_call_watch_leave(short_watch);
	}
	g_atomic_int_inc(&stall_bodies_ended);
}

static void
test_database_stall(void)
{
	guint lost = axis_plugin_thread_get_lost(NULL);

	/* (Each call's own, kept until both have ended.) */
	long_watch = axis_plugin_call_watch_new();
	short_watch = axis_plugin_call_watch_new();
	g_atomic_int_set(&stall_bodies_ended, 0);
	g_assert_cmpint(axis_plugin_thread_call_watched("example", body_one_long_request, data_new(), data_free, code,
		code_length, 500, long_watch, 2500, NULL, NULL), ==, AXIS_PLUGIN_CALL_STALLED);
	g_assert_cmpint(axis_plugin_thread_call_watched("example", body_short_requests, data_new(), data_free, code,
		code_length, 500, short_watch, 2500, NULL, NULL), ==, AXIS_PLUGIN_CALL_TIMEOUT);
	/* (Both go on until they end: they are counted as lost meanwhile.  Each
	 * uses its watch until then.) */
	while (g_atomic_int_get(&stall_bodies_ended) < 2)
		g_usleep(10000);
	wait_lost(lost);
	g_clear_pointer(&long_watch, axis_plugin_call_watch_unref);
	g_clear_pointer(&short_watch, axis_plugin_call_watch_unref);
}

/* Handlers of its own, or Axis's taken away: put back, and it is told. */
static void
test_own_handlers(void)
{
	struct sigaction term_before;
	struct sigaction pipe_before;
	struct sigaction now;

	/* (Axis's own change, as axisd makes one.) */
	axis_plugin_thread_signals_changing();
	(void)signal(SIGPIPE, SIG_IGN);
	axis_plugin_thread_signals_changed();
	g_assert_cmpint(sigaction(SIGTERM, NULL, &term_before), ==, 0);
	g_assert_cmpint(sigaction(SIGPIPE, NULL, &pipe_before), ==, 0);
	g_assert_cmpint(call(body_own_handlers, 10000, NULL), ==, AXIS_PLUGIN_CALL_HANDLERS);
	g_assert_cmpint(sigaction(SIGTERM, NULL, &now), ==, 0);
	g_assert_true(now.sa_handler == term_before.sa_handler);
	g_assert_cmpint(sigaction(SIGPIPE, NULL, &now), ==, 0);
	g_assert_true(now.sa_handler == SIG_IGN);
	g_assert_cmpint(sigaction(SIGHUP, NULL, &now), ==, 0);
	g_assert_true(now.sa_handler != on_term);
}

static gint forked;

static void
body_fork_returns(gpointer d)
{
	pid_t pid = fork();

	if (pid != 0)
		g_atomic_int_set(&forked, pid);
}

/* The child of a plugin that forgot to end it does not live on as a second
 * daemon. */
static void
test_fork_returns(void)
{
	gint status = -1;
	guint i;

	g_assert_cmpint(call(body_fork_returns, 10000, NULL), ==, AXIS_PLUGIN_CALL_OK);
	for (i = 0; i < 5000 && waitpid(forked, &status, WNOHANG) == 0; i++)
		g_usleep(1000);
	g_assert_true(WIFEXITED(status));
}

/* ── In an object of its own, with the real probe ────────────────── */

/* As Axis's invoke_body(): not a tail call, or its frame would be gone. */
static void __attribute__((noinline))
invoke_object(gpointer data)
{
	((void (*)(void))((Data *)data)->value_function)();
	g_atomic_int_inc(&((Data *)data)->value);
}

static AxisPluginCallStatus
object_run(const gchar *name)
{
	g_autofree gchar *symbol = g_strconcat("faults_", name, NULL);
	void *object = dlopen(AXIS_TEST_PLUGINS "/test-faults.so", RTLD_NOW | RTLD_LOCAL);
	gconstpointer start = NULL;
	gsize length = 0;
	Data *data = data_new();

	g_assert_nonnull(object);
	data->value_function = dlsym(object, symbol);
	g_assert_nonnull(data->value_function);
	g_assert_true(axis_fault_guard_find_code(data->value_function, &start, &length));
	return axis_plugin_thread_call("object", invoke_object, data, data_free, start, length, 10000, NULL, NULL);
}

/* A plugin that faults with a stream locked: the probe finds the lock held by
 * the thread that faulted, and the process ends. */
static void
test_object_stream_held(void)
{
	if (g_test_subprocess()) {
		(void)object_run("flock_then_fault");
		return;
	}
	g_test_trap_subprocess(NULL, 60 * G_USEC_PER_SEC, G_TEST_SUBPROCESS_DEFAULT);
	g_test_trap_assert_failed();
	g_test_trap_assert_stderr("*could not be proved free*");
}

static void
test_object_plain(void)
{
	g_assert_cmpint(object_run("null_write"), ==, AXIS_PLUGIN_CALL_FAULT);
	g_assert_cmpint(object_run("null_call"), ==, AXIS_PLUGIN_CALL_FAULT);
}

/* A healthy thread that holds a stream a long time (one writing to a full
 * pipe) is not the fault's: the call is recovered and the process goes on. */
static gpointer
hold_stdout(gpointer data)
{
	flockfile(stdout);
	g_atomic_int_set((gint *)data, 1);
	g_usleep(8 * G_USEC_PER_SEC);
	funlockfile(stdout);
	return NULL;
}

static void
test_object_stream_other(void)
{
	if (g_test_subprocess()) {
		gint held = 0;
		GThread *holder = g_thread_new("holder", hold_stdout, &held);

		while (!g_atomic_int_get(&held))
			g_usleep(1000);
		g_assert_cmpint(object_run("null_write"), ==, AXIS_PLUGIN_CALL_FAULT);
		g_thread_join(holder);
		return;
	}
	g_test_trap_subprocess(NULL, 60 * G_USEC_PER_SEC, G_TEST_SUBPROCESS_DEFAULT);
	g_test_trap_assert_passed();
}

/* Why the fault guard refused in this process (on aarch64 for now, with a C
 * library that has no _dl_find_object(), or in a debug build told so by
 * AXIS_DEBUG_GUARD_PROBLEM), or NULL.  Read from the guard itself, never from
 * the processor or the variable, so that x86-64 runs every case. */
static const gchar *refused;
static gint refused_ran;

static void body_refused(gpointer d) { g_atomic_int_inc(&refused_ran); }

/* What Axis promises there: every call is refused, its body does not run, its
 * data is freed once, nothing is kept, and no thread is lost. */
static void
test_refused(void)
{
	gpointer keep = GINT_TO_POINTER(1);
	AxisFault fault;
	gint before = g_atomic_int_get(&freed);
	guint i;

	g_assert_nonnull(axis_fault_guard_get_problem());
	g_assert_false(axis_fault_guard_init());
	for (i = 0; i < 3; i++) {
		memset(&fault, 0xff, sizeof(fault));
		g_assert_cmpint(axis_plugin_thread_call("example", body_refused, data_new(), data_free, code, code_length, 10000,
			&keep, &fault), ==, AXIS_PLUGIN_CALL_REFUSED);
		g_assert_null(keep);
		g_assert_cmpint(fault.signo, ==, 0);
		g_assert_cmpint(g_atomic_int_get(&freed), ==, before + (gint)i + 1);
	}
	g_assert_cmpint(g_atomic_int_get(&refused_ran), ==, 0);
	g_assert_cmpuint(axis_plugin_thread_get_lost(NULL), ==, 0);
	g_assert_false(axis_plugin_thread_is_current());
}

static void
skip_refused(gconstpointer data)
{
	g_test_skip_printf("the fault guard cannot be set up on this machine: %s", refused);
}

/* Each case below runs calls on a plugin thread: skipped, with the reason,
 * where the guard refused. */
static void
add_guarded(const gchar *path, GTestFunc func)
{
	if (refused != NULL)
		g_test_add_data_func(path, NULL, skip_refused);
	else
		g_test_add_func(path, func);
}

int
main(
	int    argc,
	char **argv
){
	g_test_init(&argc, &argv, NULL);
	g_assert_true(axis_fault_guard_find_code(&freed, &code, &code_length));
	/* (Set up by the first call otherwise; here, to know whether it can be.) */
	if (!axis_fault_guard_init()) {
		refused = axis_fault_guard_get_problem();
		g_assert_nonnull(refused);
		g_test_add_func("/plugin-thread/refused", test_refused);
	}
	add_guarded("/plugin-thread/ok", test_ok);
	add_guarded("/plugin-thread/nested", test_nested);
	add_guarded("/plugin-thread/own-context", test_own_context);
	add_guarded("/plugin-thread/fault", test_fault);
	add_guarded("/plugin-thread/handlers", test_handlers);
	add_guarded("/plugin-thread/timeout/sleep", test_sleep);
	add_guarded("/plugin-thread/timeout/spin", test_spin);
	add_guarded("/plugin-thread/timeout/lock", test_lock);
	add_guarded("/plugin-thread/timeout/late-fault", test_late_fault);
	add_guarded("/plugin-thread/timeout/race", test_race);
	add_guarded("/plugin-thread/probe-stuck", test_probe_stuck);
	add_guarded("/plugin-thread/probe-stuck-late", test_probe_stuck_late);
	add_guarded("/plugin-thread/mask", test_mask);
	add_guarded("/plugin-thread/handlers-other", test_handlers_other);
	add_guarded("/plugin-thread/ignored", test_ignored);
	add_guarded("/plugin-thread/own-handlers", test_own_handlers);
	add_guarded("/plugin-thread/handlers-overlap", test_handlers_overlap);
	add_guarded("/plugin-thread/handlers-axis", test_handlers_axis);
	add_guarded("/plugin-thread/handlers-given-up", test_handlers_given_up);
	add_guarded("/plugin-thread/handlers-given-up-later", test_handlers_given_up_later);
	add_guarded("/plugin-thread/child-not-axis", test_child_not_axis);
	add_guarded("/plugin-thread/child-glib", test_child_glib);
	add_guarded("/plugin-thread/pipe-ignored", test_pipe_ignored);
	add_guarded("/plugin-thread/database-stall", test_database_stall);
	add_guarded("/plugin-thread/fork-returns", test_fork_returns);
	add_guarded("/plugin-thread/cap", test_cap);
	add_guarded("/plugin-thread/cap-each", test_cap_each);
	add_guarded("/plugin-thread/object/stream-held", test_object_stream_held);
	add_guarded("/plugin-thread/object/plain", test_object_plain);
	add_guarded("/plugin-thread/object/stream-other", test_object_stream_other);
	return g_test_run();
}
