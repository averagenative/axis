/*
 * test-plugin-quarantine.c - a daemon that died in a plugin's call, started again
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The process that dies is a child made by a fork of this one, so this one
 * never makes a plugin thread itself before: each case runs in a program of
 * its own (g_test_trap_subprocess), which forks first.
 */

#include <signal.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "axis-test-case.h"
#include "axis-test-plugin.h"
#include "plugin/axis-plugin-journal.h"

AXIS_TEST_PLUGIN_MAIN;

#define ID "test-plain"

typedef AxisTestPlugins Fixture;

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	if (axis_test_plugins_setup(fx))
		axis_test_log_allow(G_LOG_LEVEL_WARNING, "plugin *");
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	axis_test_plugins_teardown(fx);
}

AXIS_TEST_DB_CASES(Fixture, fx->db != NULL)

/* A daemon, in a child: enables the plugin if it is not, asks it to do @what,
 * and reports its state by its exit status when it lives. */
static gint
daemon_run(Fixture *fx, const gchar *what, gboolean retry, gboolean kill_it)
{
	gint status = 0;
	pid_t pid;
	guint i;

	/* (What it was asked is the first thing a call of it writes.) */
	axis_test_db_exec(fx->db, "DELETE FROM plugin_data WHERE plugin_id = '" ID "' AND key = 'asked'");
	axis_test_db_disconnect(fx->db);
	pid = fork();
	if (pid == 0) {
		g_auto(AxisPluginDecision) decision = { 0 };
		AxisPluginState state;

		alarm(60);
		(void)g_log_set_always_fatal(G_LOG_LEVEL_ERROR);
		fx->pool = axis_db_pool_new(axis_test_db_get_url(fx->db), 4, NULL);
		axis_test_plugins_start(fx);
		state = axis_test_plugins_state(fx, ID);
		if (state == AXIS_PLUGIN_OFF)
			state = axis_test_plugins_enable(fx, ID);
		if (retry) {
			axis_test_plugins_set(fx, ID, "do", "");
			(void)axis_plugin_manager_retry(fx->manager, ID, FALSE, NULL);
			state = axis_test_plugins_state(fx, ID);
		}
		if (what != NULL && strcmp(what, "host-crash") == 0) {
			/* As Axis's own code faulting in a call of the plugin: the
			 * journal says so, and the process dies. */
			gint slot = axis_plugin_journal_enter(ID);

			g_assert_cmpint(slot, >=, 0);
			*axis_plugin_journal_note(slot) = 2;
			kill(getpid(), SIGKILL);
		}
		if (what != NULL && state == AXIS_PLUGIN_ACTIVE) {
			axis_test_plugins_set(fx, ID, "do", what);
			axis_plugin_ask("grab.before", &decision, NULL);
		}
		axis_test_plugins_stop(fx);
		_exit(100 + (gint)state);
	}
	/* Killed once its call has begun, not after a fixed time: on a busy
	 * machine the child may not have come to the call by then. */
	for (i = 0; kill_it && i < 3000; i++) {
		g_autofree gchar *asked = axis_test_db_query(fx->db, "SELECT count(*) FROM plugin_data WHERE plugin_id = '" ID "'"
			" AND key = 'asked'");

		if (g_strcmp0(asked, "1") == 0)
			break;
		g_usleep(20000);
	}
	if (kill_it)
		kill(pid, SIGKILL);
	g_assert_cmpint(waitpid(pid, &status, 0), ==, pid);
	return WIFEXITED(status) ? WEXITSTATUS(status) - 100 : -WTERMSIG(status);
}

static void
test_fatal(Fixture *fx, gconstpointer data)
{
#if defined(__SANITIZE_ADDRESS__)
	g_test_skip("the sanitizer's heap reports a double free its own way");
#else
	axis_test_plugins_put(fx, ID);
	g_assert_cmpint(daemon_run(fx, "double-free", FALSE, FALSE), ==, -SIGABRT);
	g_assert_cmpint(daemon_run(fx, NULL, FALSE, FALSE), ==, AXIS_PLUGIN_QUARANTINED);
	g_assert_cmpint(daemon_run(fx, NULL, FALSE, FALSE), ==, AXIS_PLUGIN_QUARANTINED);
	/* A person tries it again. */
	g_assert_cmpint(daemon_run(fx, NULL, TRUE, FALSE), ==, AXIS_PLUGIN_ACTIVE);
	g_assert_cmpint(daemon_run(fx, NULL, FALSE, FALSE), ==, AXIS_PLUGIN_ACTIVE);
#endif
}

/* What cannot be unwound safely ends the process, at once and by a signal,
 * and what caused it is not loaded again: below a frame of GLib or the C
 * library a lock may be held for ever, and a daemon that goes on is worse than
 * one that is started again. */
static void
test_ends(Fixture *fx, gconstpointer data)
{
#if defined(__SANITIZE_ADDRESS__)
	if (strcmp(data, "bad-host-argument") == 0) {
		g_test_skip("the sanitizer's strlen() is in the way");
		return;
	}
#endif
	axis_test_plugins_put(fx, ID);
	g_assert_cmpint(daemon_run(fx, data, FALSE, FALSE), <, 0);
	g_assert_cmpint(daemon_run(fx, NULL, FALSE, FALSE), ==, AXIS_PLUGIN_QUARANTINED);
	g_assert_cmpint(daemon_run(fx, NULL, TRUE, FALSE), ==, AXIS_PLUGIN_ACTIVE);
}

/* Killed from outside while its code ran: not its fault, until it is so every
 * time. */
static void
test_killed(Fixture *fx, gconstpointer data)
{
	guint i;

	axis_test_plugins_put(fx, ID);
	for (i = 1; i <= AXIS_PLUGIN_MAX_UNCLEAN; i++)
		g_assert_cmpint(daemon_run(fx, "hang", FALSE, TRUE), ==, -SIGKILL);
	g_assert_cmpint(daemon_run(fx, NULL, FALSE, FALSE), ==, AXIS_PLUGIN_QUARANTINED);
}

static void
test_killed_once(Fixture *fx, gconstpointer data)
{
	axis_test_plugins_put(fx, ID);
	g_assert_cmpint(daemon_run(fx, "hang", FALSE, TRUE), ==, -SIGKILL);
	g_assert_cmpint(daemon_run(fx, NULL, FALSE, FALSE), ==, AXIS_PLUGIN_ACTIVE);
	/* A clean run forgets it. */
	g_assert_cmpint(daemon_run(fx, NULL, FALSE, FALSE), ==, AXIS_PLUGIN_ACTIVE);
	{
		g_autofree gchar *unclean = axis_test_db_query(fx->db, "SELECT unclean FROM plugin");

		g_assert_cmpstr(unclean, ==, "0");
	}
}

/* Axis's own code faulted during the plugin's call: not the plugin's fault at
 * first, but again and again it is put in quarantine, so that a daemon whose
 * crash the plugin causes is not started into it for ever.  A clean run in
 * between forgets it. */
static void
test_host_crash(Fixture *fx, gconstpointer data)
{
	guint i;

	axis_test_plugins_put(fx, ID);
	g_assert_cmpint(daemon_run(fx, "host-crash", FALSE, FALSE), ==, -SIGKILL);
	g_assert_cmpint(daemon_run(fx, NULL, FALSE, FALSE), ==, AXIS_PLUGIN_ACTIVE);
	g_assert_cmpint(daemon_run(fx, NULL, FALSE, FALSE), ==, AXIS_PLUGIN_ACTIVE);
	for (i = 1; i <= AXIS_PLUGIN_MAX_UNCLEAN; i++)
		g_assert_cmpint(daemon_run(fx, "host-crash", FALSE, FALSE), ==, -SIGKILL);
	g_assert_cmpint(daemon_run(fx, NULL, FALSE, FALSE), ==, AXIS_PLUGIN_QUARANTINED);
	{
		g_autofree gchar *fault = axis_test_db_query(fx->db, "SELECT fault_text FROM plugin");

		g_assert_nonnull(strstr(fault, "Axis's own code faulted"));
	}
}

/* A start that dies while it loads a plugin does not die at each start. */
static void
test_no_loop(Fixture *fx, gconstpointer data)
{
	guint i;

	axis_test_plugins_put(fx, "test-ctor-crash");
	axis_test_plugins_put(fx, ID);
	for (i = 0; i < 2; i++)
		g_assert_cmpint(daemon_run(fx, NULL, FALSE, FALSE), ==, AXIS_PLUGIN_ACTIVE);
}

int
main(
	int    argc,
	char **argv
){
	umask(022);
	g_test_init(&argc, &argv, NULL);
	AXIS_TEST_ADD_DB_CASE("/plugin-quarantine/fatal", Fixture, NULL, test_fatal);
	AXIS_TEST_ADD_DB_CASE("/plugin-quarantine/ends/abort", Fixture, "abort", test_ends);
	AXIS_TEST_ADD_DB_CASE("/plugin-quarantine/ends/error", Fixture, "error", test_ends);
	AXIS_TEST_ADD_DB_CASE("/plugin-quarantine/ends/quark", Fixture, "quark", test_ends);
	AXIS_TEST_ADD_DB_CASE("/plugin-quarantine/ends/bad-host-argument", Fixture, "bad-host-argument", test_ends);
	AXIS_TEST_ADD_DB_CASE("/plugin-quarantine/killed", Fixture, NULL, test_killed);
	AXIS_TEST_ADD_DB_CASE("/plugin-quarantine/killed-once", Fixture, NULL, test_killed_once);
	AXIS_TEST_ADD_DB_CASE("/plugin-quarantine/host-crash", Fixture, NULL, test_host_crash);
	AXIS_TEST_ADD_DB_CASE("/plugin-quarantine/no-loop", Fixture, NULL, test_no_loop);
	return g_test_run();
}
