/*
 * test-plugin-journal.c - what the journal says after each way to die
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The deaths are of forked children, so this program itself never makes a
 * plugin thread: a child would inherit a pool whose threads it does not have.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <glib/gstdio.h>

#include "plugin/axis-plugin-journal.h"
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

static gint * volatile null_pointer;

static void PLAIN body_fault(gpointer d) { *null_pointer = 1; }
static void body_ok(gpointer d) { *(gint *)d = 1; }

static void
call(AxisFaultGuardFunc func)
{
	gconstpointer code = NULL;
	gsize length = 0;

	(void)axis_fault_guard_find_code((gconstpointer)&null_pointer, &code, &length);
	(void)axis_plugin_thread_call("example", func, g_new0(gint, 1), g_free, code, length, 10000, NULL, NULL);
}

static void
stuck_probe(void)
{
	for (;;)
		pause();
}

static gint
run_child(void (*func)(gint dir), gint dir)
{
	gint status = 0;
	pid_t pid = fork();

	if (pid == 0) {
		alarm(60);
		func(dir);
		_exit(99);
	}
	g_assert_cmpint(waitpid(pid, &status, 0), ==, pid);
	return status;
}

static void
open_journal(gint dir)
{
	GArray *left = NULL;

	if (!axis_plugin_journal_open(dir, "journal", &left, NULL))
		_exit(98);
	axis_plugin_journal_begin();
	g_array_free(left, TRUE);
}

static void
child_stuck(gint dir)
{
	open_journal(dir);
	axis_plugin_journal_begin();
	axis_plugin_thread_set_hooks(stuck_probe, 100, NULL);
	call(body_fault);
}

static void PLAIN
body_host_fault(gpointer d)
{
	axis_fault_guard_host_enter();
	*null_pointer = 1;
}

static void
child_host(gint dir)
{
	open_journal(dir);
	call(body_host_fault);
}

static void
body_kill(gpointer d)
{
	kill(getpid(), SIGKILL);
	pause();
}

static void
child_killed(gint dir)
{
	open_journal(dir);
	call(body_kill);
}

static void PLAIN
body_sleep(gpointer d)
{
	g_usleep(10 * G_USEC_PER_SEC);
}

static void
child_abandoned(gint dir)
{
	gconstpointer code = NULL;
	gsize length = 0;

	open_journal(dir);
	(void)axis_fault_guard_find_code((gconstpointer)&null_pointer, &code, &length);
	g_assert_cmpint(axis_plugin_thread_call("example", body_sleep, g_new0(gint, 1), g_free, code, length, 100, NULL, NULL),
		==, AXIS_PLUGIN_CALL_TIMEOUT);
	kill(getpid(), SIGKILL);
}

static void
child_fine(gint dir)
{
	open_journal(dir);
	call(body_ok);
	call(body_fault);
	_exit(0);
}

static void PLAIN
body_fork(gpointer d)
{
	pid_t pid = fork();

	if (pid == 0) {
		*null_pointer = 1;
		_exit(0);
	}
	waitpid(pid, NULL, 0);
	kill(getpid(), SIGKILL);
	pause();
}

static void
child_fork(gint dir)
{
	open_journal(dir);
	call(body_fork);
}

static void
check_left_as(gint dir, gint n, gboolean fatal, gboolean host, gboolean abandoned)
{
	GError *error = NULL;
	GArray *left = NULL;

	g_assert_true(axis_plugin_journal_open(dir, "journal", &left, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(left->len, ==, n);
	if (n > 0) {
		g_assert_cmpstr(g_array_index(left, AxisPluginJournalEntry, 0).id, ==, "example");
		g_assert_cmpint(g_array_index(left, AxisPluginJournalEntry, 0).fatal, ==, fatal);
		g_assert_cmpint(g_array_index(left, AxisPluginJournalEntry, 0).host, ==, host);
		g_assert_cmpint(g_array_index(left, AxisPluginJournalEntry, 0).abandoned, ==, abandoned);
	}
	g_array_free(left, TRUE);
	axis_plugin_journal_begin();
	axis_plugin_journal_clean();
}

static void
check_left(gint dir, gint n, gboolean fatal)
{
	check_left_as(dir, n, fatal, FALSE, FALSE);
}

static void
with_dir(void (*func)(const gchar *path, gint dir))
{
	g_autofree gchar *path = g_dir_make_tmp("axis-journal-XXXXXX", NULL);
	g_autofree gchar *file = g_build_filename(path, "journal", NULL);
	gint dir = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);

	func(file, dir);
	close(dir);
	(void)g_remove(file);
	(void)g_rmdir(path);
}

static void G_GNUC_UNUSED
journal_deaths(const gchar *file, gint dir)
{
	g_assert_cmpint(WTERMSIG(run_child(child_stuck, dir)), ==, SIGABRT);
	check_left(dir, 1, TRUE);
	check_left(dir, 0, FALSE);
	/* Axis's own code faulted, in a host function: named as Axis's. */
	g_assert_cmpint(WTERMSIG(run_child(child_host, dir)), ==, SIGSEGV);
	check_left_as(dir, 1, FALSE, TRUE, FALSE);
	/* A call that was given up, and then the process was killed: it says
	 * nothing against the plugin. */
	g_assert_cmpint(WTERMSIG(run_child(child_abandoned, dir)), ==, SIGKILL);
	check_left_as(dir, 1, FALSE, FALSE, TRUE);
	/* Killed from outside: named, not accused. */
	g_assert_cmpint(WTERMSIG(run_child(child_killed, dir)), ==, SIGKILL);
	check_left(dir, 1, FALSE);
	/* A forked child's fault is not the daemon's. */
	g_assert_cmpint(WTERMSIG(run_child(child_fork, dir)), ==, SIGKILL);
	check_left(dir, 1, FALSE);
	g_assert_cmpint(run_child(child_fine, dir), ==, 0);
	check_left(dir, 0, FALSE);
}

static void
journal_files(const gchar *file, gint dir)
{
	static const gchar junk[] = "axis-plugins-1\n";
	g_autofree gchar *big = g_malloc(20000);
	GArray *left = NULL;
	GError *error = NULL;

	g_assert_true(g_file_set_contents(file, "", 0, NULL));
	check_left(dir, 0, FALSE);
	g_assert_true(g_file_set_contents(file, junk, -1, NULL));
	check_left(dir, 0, FALSE);
	/* The right size and all of it nonsense. */
	{
		struct stat st;

		g_assert_cmpint(stat(file, &st), ==, 0);
		g_assert_cmpint(st.st_size, <, 20000);
		memset(big, 0xff, 20000);
		g_assert_true(g_file_set_contents(file, big, st.st_size, NULL));
		check_left(dir, 0, FALSE);
		memset(big, 0xff, 20000);
		memcpy(big, junk, sizeof(junk));
		g_assert_true(g_file_set_contents(file, big, st.st_size, NULL));
		check_left(dir, 0, FALSE);
	}
	(void)g_remove(file);
	/* A link to a file that would do by itself. */
	{
		g_autofree gchar *target = g_strconcat(file, "-target", NULL);

		g_assert_true(g_file_set_contents(target, "", 0, NULL));
		g_assert_cmpint(symlink(target, file), ==, 0);
		g_assert_false(axis_plugin_journal_open(dir, "journal", &left, &error));
		g_clear_error(&error);
		(void)g_remove(file);
		(void)g_remove(target);
	}
	/* Of another version: what it names is not believed. */
	{
		g_autofree gchar *text = NULL;
		gsize length = 0;

		open_journal(dir);
		(void)axis_plugin_journal_enter("example");
		g_assert_true(g_file_get_contents(file, &text, &length, NULL));
		text[13] = '9';
		g_assert_true(g_file_set_contents(file, text, length, NULL));
		check_left(dir, 0, FALSE);
		(void)g_remove(file);
	}
	g_assert_cmpint(symlink("/dev/null", file), ==, 0);
	g_assert_false(axis_plugin_journal_open(dir, "journal", &left, &error));
	g_clear_error(&error);
	(void)g_remove(file);
	g_assert_cmpint(mkfifo(file, 0600), ==, 0);
	g_assert_false(axis_plugin_journal_open(dir, "journal", &left, &error));
	g_clear_error(&error);
	(void)g_remove(file);
	{
		g_autofree gchar *other = g_strconcat(file, "-2", NULL);

		g_assert_true(g_file_set_contents(file, "", 0, NULL));
		g_assert_cmpint(link(file, other), ==, 0);
		g_assert_false(axis_plugin_journal_open(dir, "journal", &left, &error));
		g_clear_error(&error);
		(void)g_remove(other);
	}
}

static void
journal_full(const gchar *file, gint dir)
{
	gint slots[AXIS_PLUGIN_JOURNAL_SLOTS];
	g_autofree gchar *longest = g_strnfill(200, 'a');
	guint i;

	open_journal(dir);
	for (i = 0; i < G_N_ELEMENTS(slots); i++) {
		slots[i] = axis_plugin_journal_enter(i == 0 ? longest : "example");
		g_assert_cmpint(slots[i], >=, 0);
	}
	g_assert_cmpint(axis_plugin_journal_enter("example"), ==, -1);
	g_assert_null(axis_plugin_journal_note(-1));
	axis_plugin_journal_leave(-1);
	axis_plugin_journal_leave(slots[5]);
	g_assert_cmpint(axis_plugin_journal_enter("example"), ==, slots[5]);
	axis_plugin_journal_clean();
}

/* Where the fault guard cannot be set up, a call is refused before it is
 * entered: the journal names nothing. */
static void
child_refused(gint dir)
{
	gconstpointer code = NULL;
	gsize length = 0;

	open_journal(dir);
	(void)axis_fault_guard_find_code((gconstpointer)&null_pointer, &code, &length);
	if (axis_plugin_thread_call("example", body_fault, g_new0(gint, 1), g_free, code, length, 10000, NULL, NULL) !=
	    AXIS_PLUGIN_CALL_REFUSED)
		_exit(97);
	_exit(0);
}

static void
journal_refused(const gchar *file, gint dir)
{
	g_assert_cmpint(run_child(child_refused, dir), ==, 0);
	check_left(dir, 0, FALSE);
}

static void
test_journal_deaths(void)
{
#if defined(__SANITIZE_THREAD__)
	g_test_skip("ThreadSanitizer does not deliver signals in a child as the kernel does");
#else
	/* Refused on aarch64 for now, and where the C library has no
	 * _dl_find_object(): known from the guard itself, never from the
	 * processor, so that x86-64 runs every death.  (Setting it up makes no
	 * plugin thread.) */
	if (!axis_fault_guard_init()) {
		g_assert_nonnull(axis_fault_guard_get_problem());
		with_dir(journal_refused);
		g_test_skip_printf("the fault guard cannot be set up on this machine: %s", axis_fault_guard_get_problem());
		return;
	}
	with_dir(journal_deaths);
#endif
}

static void test_journal_files(void) { with_dir(journal_files); }
static void test_journal_full(void) { with_dir(journal_full); }

int
main(
	int    argc,
	char **argv
){
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/plugin-journal/deaths", test_journal_deaths);
	g_test_add_func("/plugin-journal/files", test_journal_files);
	g_test_add_func("/plugin-journal/full", test_journal_full);
	return g_test_run();
}
