/*
 * axis-test-plugin.h - a plugin manager over a throwaway database and folders
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_TEST_PLUGIN_H
#define AXIS_TEST_PLUGIN_H

#include <glib.h>

#include "axis-test-db.h"
#include "db/axis-db-pool.h"
#include "plugin/axis-plugin-manager.h"

/* The sanitizer's own handlers would be there before the guard's, and it
 * would not let them be replaced.  Once in a test program. */
#if defined(__SANITIZE_ADDRESS__)
#define AXIS_TEST_PLUGIN_MAIN \
	extern const char *__asan_default_options(void); \
	const char * \
	__asan_default_options(void) \
	{ \
		return "handle_segv=0:handle_abort=0:handle_sigbus=0:handle_sigfpe=0:handle_sigill=0:handle_sigtrap=0" \
			":detect_odr_violation=0:fast_unwind_on_malloc=0"; \
	} \
	/* What a call that faults had allocated is lost: that is what a fault \
	 * costs (axis-plugin-host.c). */ \
	extern const char *__lsan_default_suppressions(void); \
	const char * \
	__lsan_default_suppressions(void) \
	{ \
		return "leak:invoke_body\nleak:read_body\n"; \
	}
#else
#define AXIS_TEST_PLUGIN_MAIN extern int axis_test_plugin_unused
#endif

typedef struct
{
	AxisTestDb        *db;
	AxisDbPool        *pool;
	gchar             *dir;     /* the administrator's plugins */
	gchar             *data;
	gint               data_fd;
	AxisPluginManager *manager;
	gboolean           safe;
	gboolean           own;     /* Axis's own plugins as the built-in folder */
	gboolean           confined_only; /* scripts may not run unconfined */
	const gchar *const *own_sha256; /* as AxisPluginConfig's; nullable */
	guint              load_ms; /* a plugin's load (0: a minute) */
	gint               stop;    /* the daemon was told to stop before the manager was made */
} AxisTestPlugins;

/* Run once over the database that each case gets a copy of; set before the
 * first setup. */
extern const gchar *axis_test_plugins_prepare;

/* %FALSE when the database tests are skipped. */
gboolean
axis_test_plugins_setup(AxisTestPlugins *fx);

void
axis_test_plugins_teardown(AxisTestPlugins *fx);

/* As setup, over another fixture's database: with test-plain on, doing @what
 * ("missing": its file is gone), and detach instead of teardown. */
void
axis_test_plugins_attach(
	AxisTestPlugins *fx,
	AxisTestDb      *db,
	AxisDbPool      *pool,
	const gchar     *what
);

void
axis_test_plugins_detach(AxisTestPlugins *fx);

/* @what from now on. */
void
axis_test_plugins_do(
	AxisTestPlugins *fx,
	const gchar     *what
);

/* Puts build/.../test-plugins/@name.so into the folder. */
void
axis_test_plugins_put(
	AxisTestPlugins *fx,
	const gchar     *name
);

/* Writes a file into the folder, with the mode. */
void
axis_test_plugins_write(
	AxisTestPlugins *fx,
	const gchar     *name,
	const gchar     *text,
	gint             mode
);

void
axis_test_plugins_start(AxisTestPlugins *fx);

void
axis_test_plugins_stop(AxisTestPlugins *fx);

/* Enables it as it is; its state then. */
AxisPluginState
axis_test_plugins_enable(
	AxisTestPlugins *fx,
	const gchar     *id
);

AxisPluginState
axis_test_plugins_state(
	AxisTestPlugins *fx,
	const gchar     *id
);

/* Why it is not active. */
gchar *
axis_test_plugins_text(
	AxisTestPlugins *fx,
	const gchar     *id
);

void
axis_test_plugins_set(
	AxisTestPlugins *fx,
	const gchar     *id,
	const gchar     *key,
	const gchar     *value
);

/* A value of the plugin's own store, or "". */
gchar *
axis_test_plugins_data(
	AxisTestPlugins *fx,
	const gchar     *id,
	const gchar     *key
);

/* Delivers until nothing is left to. */
guint
axis_test_plugins_deliver(AxisTestPlugins *fx);

#endif /* AXIS_TEST_PLUGIN_H */
