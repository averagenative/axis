/*
 * axis-test-plugin.c - a plugin manager over a throwaway database and folders
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "axis-test-plugin.h"
#include "plugin/axis-plugin-private.h"

#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <glib/gstdio.h>

#include "axis-test-db.h"
#include "db/axis-db-migrate.h"

static void
remove_tree(const gchar *path)
{
	GDir *dir = g_dir_open(path, 0, NULL);
	const gchar *name;

	while (dir != NULL && (name = g_dir_read_name(dir)) != NULL) {
		g_autofree gchar *child = g_build_filename(path, name, NULL);

		if (g_file_test(child, G_FILE_TEST_IS_DIR) && !g_file_test(child, G_FILE_TEST_IS_SYMLINK))
			remove_tree(child);
		else
			(void)g_unlink(child);
	}
	if (dir != NULL)
		g_dir_close(dir);
	(void)g_rmdir(path);
}

const gchar *axis_test_plugins_prepare;

/* A database that is migrated once, and copied for each case. */
static AxisTestDb *made_once;
static pid_t made_by;

static void
drop_template(void)
{
	/* (Not by a child of a test's that exits.) */
	if (getpid() == made_by)
		axis_test_db_free(g_steal_pointer(&made_once));
}

static void
make_template(void)
{
	g_autoptr(GError) error = NULL;
	AxisDbPool *pool;

	made_once = axis_test_db_new();
	if (made_once == NULL)
		return;
	made_by = getpid();
	pool = axis_db_pool_new(axis_test_db_get_url(made_once), 2, &error);
	g_assert_no_error(error);
	g_assert_true(axis_db_migrate(pool, &error));
	g_assert_no_error(error);
	axis_db_pool_free(pool);
	if (axis_test_plugins_prepare != NULL)
		axis_test_db_exec(made_once, axis_test_plugins_prepare);
	axis_test_db_disconnect(made_once);
	axis_test_db_set_template(axis_test_db_get_name(made_once));
	(void)atexit(drop_template);
}

gboolean
axis_test_plugins_setup(AxisTestPlugins *fx)
{
	g_autoptr(GError) error = NULL;

	axis_test_log_init();
	if (made_once == NULL)
		make_template();
	if (made_once == NULL)
		return FALSE;
	fx->db = axis_test_db_new();
	if (fx->db == NULL)
		return FALSE;
	fx->pool = axis_db_pool_new(axis_test_db_get_url(fx->db), 8, &error);
	g_assert_no_error(error);
	g_assert_true(axis_db_migrate(fx->pool, &error));
	g_assert_no_error(error);
	fx->dir = g_dir_make_tmp("axis-plugins-XXXXXX", NULL);
	fx->data = g_dir_make_tmp("axis-plugdata-XXXXXX", NULL);
	fx->data_fd = open(fx->data, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	return TRUE;
}

void
axis_test_plugins_stop(AxisTestPlugins *fx)
{
	AxisPluginManager *stopped = fx->manager;	/* never freed */
	guint i;

	axis_plugin_manager_stop(fx->manager);
	fx->manager = NULL;
	/* The end of a process, as a rule: what it guarded does not stay held. */
	g_atomic_int_set(&axis_plugin_stopped_bits, 0);
	/* Nothing of it uses the pool any more.  The stop waits some seconds for
	 * the deliveries it cut short and leaves behind those still going (the
	 * daemon then keeps its pool): a busy machine can take longer than that
	 * to end a script and write down what it did. */
	for (i = 0; stopped != NULL && axis_plugin_manager_is_busy(stopped) && i < 6000; i++)
		g_usleep(10000);
	g_assert_true(stopped == NULL || !axis_plugin_manager_is_busy(stopped));
}

void
axis_test_plugins_teardown(AxisTestPlugins *fx)
{
	if (fx->db == NULL)
		return;
	axis_test_plugins_stop(fx);
	axis_db_pool_free(fx->pool);
	axis_test_db_free(fx->db);
	close(fx->data_fd);
	remove_tree(fx->dir);
	remove_tree(fx->data);
	g_free(fx->dir);
	g_free(fx->data);
}

void
axis_test_plugins_do(
	AxisTestPlugins *fx,
	const gchar     *what
){
	if (axis_test_plugins_state(fx, "test-plain") != AXIS_PLUGIN_ACTIVE) {
		axis_test_plugins_set(fx, "test-plain", "do", "");
		g_assert_true(axis_plugin_manager_retry(fx->manager, "test-plain", FALSE, NULL));
	}
	axis_test_plugins_set(fx, "test-plain", "do", what);
	g_assert_cmpint(axis_test_plugins_state(fx, "test-plain"), ==, AXIS_PLUGIN_ACTIVE);
}

void
axis_test_plugins_attach(
	AxisTestPlugins *fx,
	AxisTestDb      *db,
	AxisDbPool      *pool,
	const gchar     *what
){
	memset(fx, 0, sizeof(*fx));
	fx->db = db;
	fx->pool = pool;
	fx->dir = g_dir_make_tmp("axis-plugins-XXXXXX", NULL);
	fx->data = g_dir_make_tmp("axis-plugdata-XXXXXX", NULL);
	fx->data_fd = open(fx->data, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "plugin *");
	axis_test_plugins_put(fx, "test-plain");
	axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_enable(fx, "test-plain"), ==, AXIS_PLUGIN_ACTIVE);
	if (strcmp(what, "missing") == 0) {
		g_autofree gchar *path = g_build_filename(fx->dir, "test-plain.so", NULL);

		g_assert_cmpint(g_unlink(path), ==, 0);
		axis_plugin_manager_rescan(fx->manager);
	} else {
		axis_test_plugins_set(fx, "test-plain", "do", what);
	}
}

void
axis_test_plugins_detach(AxisTestPlugins *fx)
{
	axis_test_plugins_stop(fx);
	close(fx->data_fd);
	remove_tree(fx->dir);
	remove_tree(fx->data);
	g_free(fx->dir);
	g_free(fx->data);
	memset(fx, 0, sizeof(*fx));
}

void
axis_test_plugins_put(
	AxisTestPlugins *fx,
	const gchar     *name
){
	g_autofree gchar *from = g_strdup_printf("%s/%s.so", AXIS_TEST_PLUGINS, name);
	g_autofree gchar *file = g_strdup_printf("%s.so", name);
	g_autofree gchar *to = g_build_filename(fx->dir, file, NULL);
	g_autofree gchar *bytes = NULL;
	gsize length = 0;

	g_assert_true(g_file_get_contents(from, &bytes, &length, NULL));
	g_assert_true(g_file_set_contents(to, bytes, (gssize)length, NULL));
	g_assert_cmpint(g_chmod(to, 0644), ==, 0);
}

void
axis_test_plugins_write(
	AxisTestPlugins *fx,
	const gchar     *name,
	const gchar     *text,
	gint             mode
){
	g_autofree gchar *to = g_build_filename(fx->dir, name, NULL);
	g_autofree gchar *parent = g_path_get_dirname(to);

	g_assert_cmpint(g_mkdir_with_parents(parent, 0755), ==, 0);
	g_assert_true(g_file_set_contents(to, text, -1, NULL));
	g_assert_cmpint(g_chmod(to, mode), ==, 0);
}

void
axis_test_plugins_start(AxisTestPlugins *fx)
{
	g_autoptr(GError) error = NULL;
	AxisPluginConfig config;

	/* One test program faults the same plugin many times over: each
	 * plugin's share of lost threads is a test of its own
	 * (test-plugin-thread.c). */
	axis_plugin_thread_set_max_lost_each(G_MAXUINT);
	/* A plugin is tried first in a child, here the sanitized axisd, which
	 * took more than Axis's ten seconds over it on a busy machine: a minute
	 * here, unless the case is about the limit. */
	axis_plugin_manager_set_load_timeout(fx->load_ms != 0 ? fx->load_ms : 60000);
	memset(&config, 0, sizeof(config));
	config.pool = fx->pool;
	config.built_in_dir = fx->own ? AXIS_BUILT_PLUGINS : NULL;
	config.own_sha256 = fx->own_sha256;
	config.plugin_dir = fx->dir;
	config.include_dir = AXIS_SOURCE_DIR "/src/plugin/include";
	config.data_dir = fx->data;
	config.data_dir_fd = fx->data_fd;
	config.safe = fx->safe;
	config.scripts_unconfined = !fx->confined_only;
	config.checker = AXISD_PATH;
	config.stop = &fx->stop;
	fx->manager = axis_plugin_manager_new(&config, &error);
	g_assert_no_error(error);
	g_assert_nonnull(fx->manager);
}

AxisPluginState
axis_test_plugins_state(
	AxisTestPlugins *fx,
	const gchar     *id
){
	g_autoptr(AxisPluginView) view = axis_plugin_manager_get(fx->manager, id);

	g_assert_nonnull(view);
	return view->state;
}

gchar *
axis_test_plugins_text(
	AxisTestPlugins *fx,
	const gchar     *id
){
	g_autoptr(AxisPluginView) view = axis_plugin_manager_get(fx->manager, id);

	return g_strdup(view != NULL && view->text != NULL ? view->text : "");
}

AxisPluginState
axis_test_plugins_enable(
	AxisTestPlugins *fx,
	const gchar     *id
){
	g_autoptr(AxisPluginView) view = NULL;
	g_autoptr(GError) error = NULL;

	axis_plugin_manager_rescan(fx->manager);
	view = axis_plugin_manager_get(fx->manager, id);
	g_assert_nonnull(view);
	g_assert_true(axis_plugin_manager_enable(fx->manager, id, view->sha256, "root", &error));
	g_assert_no_error(error);
	return axis_test_plugins_state(fx, id);
}

void
axis_test_plugins_set(
	AxisTestPlugins *fx,
	const gchar     *id,
	const gchar     *key,
	const gchar     *value
){
	const gchar *names[2] = { NULL, NULL };
	const gchar *values[2] = { NULL, NULL };
	g_autoptr(GError) error = NULL;

	names[0] = key;
	values[0] = value;
	g_assert_true(axis_plugin_manager_set_settings(fx->manager, id, names, values, &error));
	g_assert_no_error(error);
}

gchar *
axis_test_plugins_data(
	AxisTestPlugins *fx,
	const gchar     *id,
	const gchar     *key
){
	g_autoptr(AxisDbResult) rows = NULL;
	const gchar *params[2];

	params[0] = id;
	params[1] = key;
	g_assert_true(axis_db_pool_exec(fx->pool, "SELECT value FROM plugin_data WHERE plugin_id = $1 AND key = $2", 2,
		params, &rows, NULL));
	return g_strdup(axis_db_result_get_n_rows(rows) == 1 ? axis_db_result_get_text(rows, 0, 0) : "");
}

guint
axis_test_plugins_deliver(AxisTestPlugins *fx)
{
	guint n = 0;
	guint now;

	while ((now = axis_plugin_manager_deliver(fx->manager)) > 0)
		n += now;
	return n;
}
