/*
 * test-plugin-builtins.c - Axis's own plugins, and the scripts one of them runs
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <link.h>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <libsoup/soup.h>

#include "axis-test-sandbox.h"
#include "axis-test-case.h"
#include "axis-test-plugin.h"
#include "core/axis-outbound.h"
#include "plugin/axis-plugin-loadsum.h"
#include "plugin/axis-plugin-thread.h"
#include "probe/axis-probe-run.h"

AXIS_TEST_PLUGIN_MAIN;

typedef AxisTestPlugins Fixture;

/* Whether this run has the sandbox enforced. */
static gboolean sandbox_enforced;

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	fx->own = TRUE;
	if (axis_test_plugins_setup(fx))
		axis_test_log_allow(G_LOG_LEVEL_WARNING, "plugin *");
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	axis_test_plugins_teardown(fx);
}

AXIS_TEST_DB_CASES(Fixture, fx->db != NULL)

static void
script(Fixture *fx, const gchar *name, const gchar *text)
{
	g_autofree gchar *path = g_build_filename("scripts", name, NULL);

	axis_test_plugins_write(fx, path, text, 0644);
}

static void
on(Fixture *fx, const gchar *id)
{
	if (fx->manager == NULL)
		axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_enable(fx, id), ==, AXIS_PLUGIN_ACTIVE);
	/* The test's scripts write what they saw into its folders: a confined
	 * script writes nothing else. */
	if (strcmp(id, "run-scripts") == 0) {
		g_autofree gchar *folders = g_strconcat(fx->dir, "\n", fx->data, NULL);

		axis_test_plugins_set(fx, id, "folders", folders);
	}
}

static gboolean
try_set(Fixture *fx, const gchar *id, const gchar *key, const gchar *value)
{
	const gchar *names[2] = { NULL, NULL };
	const gchar *values[2] = { NULL, NULL };

	names[0] = key;
	values[0] = value;
	return axis_plugin_manager_set_settings(fx->manager, id, names, values, NULL);
}

static void
test_off(Fixture *fx, gconstpointer data)
{
	static const gchar *const ids[] = { "keep-list", "quiet-hours", "release-rules", "run-scripts", "webhook" };
	gchar *said[G_N_ELEMENTS(ids)];
	gchar *about[G_N_ELEMENTS(ids)];
	guint i;

	axis_test_plugins_start(fx);
	for (i = 0; i < G_N_ELEMENTS(ids); i++) {
		g_autoptr(AxisPluginView) view = axis_plugin_manager_get(fx->manager, ids[i]);

		g_assert_nonnull(view);
		g_assert_true(view->built_in);
		g_assert_false(view->enabled);
		g_assert_false(view->loaded);
		g_assert_cmpint(view->state, ==, AXIS_PLUGIN_OFF);
		/* And says what it is all the same. */
		said[i] = g_strdup(view->name);
		about[i] = g_strdup(view->description);
		g_assert_cmpstr(said[i], !=, ids[i]);
	}
	for (i = 0; i < G_N_ELEMENTS(ids); i++) {
		g_autoptr(AxisPluginView) view = NULL;

		on(fx, ids[i]);
		view = axis_plugin_manager_get(fx->manager, ids[i]);
		g_assert_cmpstr(view->licence, ==, "AGPL-3.0-or-later");
		g_assert_cmpuint(strlen(view->description), >, 20);
		g_assert_cmpstr(view->name, ==, said[i]);
		g_assert_cmpstr(view->description, ==, about[i]);
		g_free(said[i]);
		g_free(about[i]);
	}
	/* Switched on and not set up, none of them does anything. */
	{
		const AxisPluginHookInfo *hooks;
		guint n;

		hooks = axis_plugin_catalogue_hooks(&n);
		for (i = 0; i < n; i++) {
			g_auto(AxisPluginDecision) decision = { 0 };

			axis_plugin_ask(hooks[i].name, &decision, "release", "The.Lantern.Keepers.2031", "file_path", "/a/b", NULL);
			g_assert_cmpint(decision.verdict, ==, AXIS_PLUGIN_ALLOW);
			g_assert_null(decision.set);
		}
	}
}

/* ── Scripts ────────────────────────────────────────────────────── */

static void
rule(Fixture *fx, const gchar *events, const gchar *name)
{
	axis_test_plugins_set(fx, "run-scripts", "rule1-events", events);
	axis_test_plugins_set(fx, "run-scripts", "rule1-script", name);
}

static void
emit(Fixture *fx, const gchar *event, const gchar *entity, const gchar *fields)
{
	g_autoptr(GError) error = NULL;
	const gchar *params[3];

	params[0] = event;
	params[1] = entity;
	params[2] = fields;
	g_assert_true(axis_db_pool_exec(fx->pool, "SELECT plugin_emit($1, $2, NULL, $3::jsonb)", 3, params, NULL, &error));
}

static gchar *
one(Fixture *fx, const gchar *sql)
{
	gchar *text = axis_test_db_query(fx->db, sql);

	return text != NULL ? text : g_strdup("");
}

#define LAST(column) "SELECT " column " FROM plugin_run ORDER BY id DESC LIMIT 1"

static void
last_is(Fixture *fx, const gchar *result, const gchar *output)
{
	g_autofree gchar *r = one(fx, LAST("result"));
	g_autofree gchar *o = one(fx, LAST("output"));

	if (strstr(r, result) == NULL)
		g_error("expected the result \"%s\", it is \"%s\" (%s)", result, r, o);
	if (output != NULL && strcmp(o, output) != 0)
		g_error("expected the output \"%s\", it is \"%s\"", output, o);
}

static void
run_one(Fixture *fx, const gchar *text, const gchar *fields)
{
	script(fx, "s.sh", text);
	emit(fx, "download.finished", "download:1", fields != NULL ? fields : "{}");
	g_assert_cmpuint(axis_test_plugins_deliver(fx), ==, 1);
}

static void
scripts_on(Fixture *fx)
{
	script(fx, "s.sh", "exit 0\n");
	on(fx, "run-scripts");
	rule(fx, "download.finished\n", "s.sh");
	axis_test_plugins_set(fx, "run-scripts", "rule1-timeout", "3");
}

/* The environment is what the document says, and nothing else. */
static void
test_environment(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = g_build_filename(fx->dir, "seen", NULL);
	g_autofree gchar *text = g_strdup_printf("env > '%s'\n", path);
	g_autofree gchar *seen = NULL;
	g_autofree gchar *sane = NULL;
	g_auto(GStrv) lines = NULL;
	g_autoptr(GHashTable) have = g_hash_table_new(g_str_hash, g_str_equal);
	const gchar *const *fields = axis_plugin_catalogue_fields();
	guint i;

	static const gchar *const extra[] = { "EVENT", "EVENT_ID", "EVENT_TIME", "ATTEMPT", "IS_TEST", "JSON" };

	g_setenv("AXIS_DATABASE_URL", "postgresql://axis:hunter2@db.example.com/axis", TRUE);
	g_setenv("AXIS_ADMIN_PASSWORD", "hunter3", TRUE);
	scripts_on(fx);
	run_one(fx, text, "{\"title\": \"The Lantern Keepers\", \"size_bytes\": 5, \"client\": \"Client one\"}");
	g_unsetenv("AXIS_DATABASE_URL");
	g_unsetenv("AXIS_ADMIN_PASSWORD");
	last_is(fx, "Exit status 0", NULL);
	g_assert_true(g_file_get_contents(path, &seen, NULL, NULL));
	g_assert_null(strstr(seen, "hunter"));
	lines = g_strsplit(seen, "\n", -1);
	for (i = 0; lines[i] != NULL; i++) {
		gchar *equals = strchr(lines[i], '=');

		if (equals == NULL)
			continue;
		*equals = '\0';
		g_hash_table_insert(have, lines[i], equals + 1);
	}
	for (i = 0; fields[i] != NULL; i++) {
		g_autofree gchar *upper = g_ascii_strup(fields[i], -1);
		g_autofree gchar *name = g_strconcat("AXIS_", upper, NULL);

		if (!g_hash_table_contains(have, name))
			g_error("%s is not set", name);
		if (strcmp(name, "AXIS_TITLE") == 0)
			g_assert_cmpstr(g_hash_table_lookup(have, name), ==, "The Lantern Keepers");
		else if (strcmp(name, "AXIS_SIZE_BYTES") == 0)
			g_assert_cmpstr(g_hash_table_lookup(have, name), ==, "5");
		else if (strcmp(name, "AXIS_CLIENT") == 0)
			g_assert_cmpstr(g_hash_table_lookup(have, name), ==, "Client one");
		else
			g_assert_cmpstr(g_hash_table_lookup(have, name), ==, "");
		g_hash_table_remove(have, name);
	}
	g_assert_cmpstr(g_hash_table_lookup(have, "AXIS_EVENT"), ==, "download.finished");
	g_assert_cmpstr(g_hash_table_lookup(have, "AXIS_ATTEMPT"), ==, "1");
	g_assert_cmpstr(g_hash_table_lookup(have, "AXIS_IS_TEST"), ==, "0");
	for (i = 0; i < G_N_ELEMENTS(extra); i++) {
		g_autofree gchar *name = g_strconcat("AXIS_", extra[i], NULL);

		g_assert_true(g_hash_table_contains(have, name));
		g_hash_table_remove(have, name);
	}
	g_assert_cmpstr(g_hash_table_lookup(have, "PATH"), ==, "/usr/local/bin:/usr/bin:/bin");
	g_hash_table_remove(have, "PATH");
	/* (Bash's own.) */
	g_hash_table_remove(have, "SHLVL");
	g_hash_table_remove(have, "PWD");
	g_hash_table_remove(have, "OLDPWD");
	g_hash_table_remove(have, "_");
	g_hash_table_remove(have, "HOME");
	g_hash_table_remove(have, "TMPDIR");
	g_hash_table_remove(have, "PYTHONSAFEPATH");
	g_hash_table_remove(have, "PYTHONNOUSERSITE");
	g_hash_table_remove(have, "LC_ALL");
	g_hash_table_remove(have, "AV_LOG_FORCE_NOCOLOR");
	{
		g_autofree const gchar **left = (const gchar **)g_hash_table_get_keys_as_array(have, NULL);

		if (left[0] != NULL)
			g_error("%s is set, and no document says so", left[0]);
	}
}

/* Text from outside is text: no shell ever reads it. */
static void
test_hostile(Fixture *fx, gconstpointer data)
{
	static const gchar *const titles[] = {
		"it's", "a \"b\" c", "$(touch /tmp/axis-owned)", "`touch /tmp/axis-owned`", "; touch /tmp/axis-owned ;",
		"-rf /", "--help", "a\nb", "a\tb", "*", "~", "\\", "\\n", "%s%s%n", "${PATH}", "$AXIS_EVENT", "&& touch /tmp/axis-owned",
		"\xe2\x80\xae reversed", "=", "AXIS_EVENT=x", "\xf0\x9f\x8e\xac", ""
	};
	guint i;

	scripts_on(fx);
	(void)g_unlink("/tmp/axis-owned");
	script(fx, "s.sh", "printf '%s' \"$AXIS_TITLE\" | od -An -v -tx1 | tr -d ' \\n'\n");
	for (i = 0; i < G_N_ELEMENTS(titles); i++) {
		g_autoptr(JsonNode) node = json_node_new(JSON_NODE_OBJECT);
		JsonObject *object = json_object_new();
		g_autofree gchar *json = NULL;
		GString *hex = g_string_new(NULL);
		const gchar *p;

		json_object_set_string_member(object, "title", titles[i]);
		json_node_take_object(node, object);
		json = json_to_string(node, FALSE);
		for (p = titles[i]; *p != '\0'; p++)
			g_string_append_printf(hex, "%02x", (guint)(guchar)*p);
		emit(fx, "download.finished", "download:1", json);
		g_assert_cmpuint(axis_test_plugins_deliver(fx), ==, 1);
		last_is(fx, "Exit status 0", hex->str);
		g_string_free(hex, TRUE);
	}
	g_assert_false(g_file_test("/tmp/axis-owned", G_FILE_TEST_EXISTS));
}

static void
test_long(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *title = g_strnfill(4096, 'x');
	g_autofree gchar *json = g_strdup_printf("{\"title\": \"%s\"}", title);

	scripts_on(fx);
	run_one(fx, "echo ${#AXIS_TITLE}\n", json);
	last_is(fx, "Exit status 0", "4096\n");
}

static void
test_json(Fixture *fx, gconstpointer data)
{
	scripts_on(fx);
	run_one(fx, "cat \"$AXIS_JSON\"; echo; cat \"$AXIS_JSON\" | wc -c\n", "{\"title\": \"a \\\"b\\\"\"}");
	last_is(fx, "Exit status 0", NULL);
	{
		g_autofree gchar *output = one(fx, LAST("output"));
		g_auto(GStrv) lines = g_strsplit(output, "\n", -1);
		g_autoptr(JsonNode) node = json_from_string(lines[0], NULL);

		g_assert_nonnull(node);
		g_assert_cmpstr(json_object_get_string_member(json_node_get_object(node), "event"), ==, "download.finished");
		g_assert_cmpstr(json_object_get_string_member(json_object_get_object_member(json_node_get_object(node), "fields"),
			"title"), ==, "a \"b\"");
	}
}

typedef struct
{
	const gchar *text;
	const gchar *result;
	const gchar *output; /* nullable */
} Run;

static const Run runs[] = {
	{ "exit 0\n", "Exit status 0", "" },
	{ "exit 1\n", "Exit status 1", "" },
	{ "exit 10\n", "Exit status 10", "" },
	{ "exit 126\n", "Exit status 126", "" },
	{ "no-such-command-here 2>/dev/null\n", "Exit status 127", "" },
	{ "kill -TERM $$\nsleep 5\n", "SIGTERM", "" },
	{ "kill -KILL $$\nsleep 5\n", "SIGKILL", "" },
	{ "echo out; echo err >&2\n", "Exit status 0", "out\nerr\n" },
	{ "printf 'no newline'\n", "Exit status 0", "no newline" },
	{ "printf 'a\\000b'\n", "Exit status 0", "a" },
	{ "printf '\\377\\376'\n", "Exit status 0", "\xef\xbf\xbd\xef\xbf\xbd" },
	{ "printf '\\033[31mred\\033[0m'\n", "Exit status 0", "[31mred[0m" },
	{ "", "Exit status 0", "" },
	{ "#!/no/such/interpreter\necho ran\n", "Exit status 0", "ran\n" },
	{ "echo one\r\n", "Exit status 0", NULL },
	{ "if then fi (\n", "Exit status 2", NULL },
	{ "read -r x; echo \"[$x]\"\n", "Exit status 0", "[]\n" },
	{ "echo \"$#\"\n", "Exit status 0", "0\n" },
	{ "[ \"$(pwd)\" = \"$HOME\" ] && [ \"$PWD\" = \"$TMPDIR\" ] && stat -c %a . && ls -A | wc -l\n", "Exit status 0", "700\n0\n" },
	{ "sleep 60\n", "stopped", "" },
	{ "while :; do :; done\n", "stopped", "" },
	{ "trap '' TERM INT; sleep 60\n", "stopped", NULL },
	{ "yes\n", "stopped", NULL },
	{ "yes >&2\n", "stopped", NULL },
	/* What it leaves behind is killed with it, and does not hold it up. */
	{ "sleep 60 & echo left; exit 0\n", "Exit status 0", "left\n" },
	{ "(sleep 60; echo never) & exit 3\n", "Exit status 3", "" },
	{ "setsid sleep 4 >/dev/null 2>&1 & echo away\n", "Exit status 0", "away\n" }
};

static void
test_run(Fixture *fx, gconstpointer data)
{
	const Run *r = data;
	gint64 start;

	scripts_on(fx);
	start = g_get_monotonic_time();
	run_one(fx, r->text, NULL);
	g_assert_cmpint(g_get_monotonic_time() - start, <, 30 * G_USEC_PER_SEC);
	last_is(fx, r->result, r->output);
	/* Whatever a script does, the plugin that runs it goes on. */
	g_assert_cmpint(axis_test_plugins_state(fx, "run-scripts"), ==, AXIS_PLUGIN_ACTIVE);
	run_one(fx, "echo fine\n", NULL);
	last_is(fx, "Exit status 0", "fine\n");
}

static void
test_output_cap(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *length = NULL;

	scripts_on(fx);
	run_one(fx, "head -c 30000 /dev/zero | tr '\\0' x\n", NULL);
	length = one(fx, LAST("length(output)"));
	g_assert_cmpint(atoi(length), >, 1000);
	g_assert_cmpint(atoi(length), <=, 15000);
}

static void
test_file_trust(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = g_build_filename(fx->dir, "scripts", "s.sh", NULL);
	g_autofree gchar *dir = g_build_filename(fx->dir, "scripts", NULL);
	g_autofree gchar *other = g_build_filename(fx->dir, "other.sh", NULL);

	scripts_on(fx);
	emit(fx, "download.finished", "download:1", "{}");
	g_assert_cmpint(g_chmod(path, 0666), ==, 0);
	(void)axis_test_plugins_deliver(fx);
	last_is(fx, "written by other users", "");
	g_assert_cmpint(g_unlink(path), ==, 0);
	emit(fx, "download.finished", "download:1", "{}");
	(void)axis_test_plugins_deliver(fx);
	last_is(fx, "is not there", "");
	script(fx, "../other.sh", "echo other\n");
	g_assert_cmpint(symlink(other, path), ==, 0);
	emit(fx, "download.finished", "download:1", "{}");
	(void)axis_test_plugins_deliver(fx);
	last_is(fx, "is a link", "");
	g_assert_cmpint(g_unlink(path), ==, 0);
	script(fx, "s.sh", "echo mine\n");
	g_assert_cmpint(g_chmod(dir, 0777), ==, 0);
	emit(fx, "download.finished", "download:1", "{}");
	(void)axis_test_plugins_deliver(fx);
	last_is(fx, "written by other users", "");
	g_assert_cmpint(g_chmod(dir, 0755), ==, 0);
	/* Not executable, and changed since: both are the folder's owner's. */
	g_assert_cmpint(g_chmod(path, 0400), ==, 0);
	emit(fx, "download.finished", "download:1", "{}");
	(void)axis_test_plugins_deliver(fx);
	last_is(fx, "Exit status 0", "mine\n");
}

static void
test_arguments(Fixture *fx, gconstpointer data)
{
	scripts_on(fx);
	script(fx, "s.sh", "printf '[%s]' \"$@\"\n");
	axis_test_plugins_set(fx, "run-scripts", "rule1-arguments", "one 'two words' \"$(id)\" $AXIS_TITLE ; -x");
	run_one(fx, "printf '[%s]' \"$@\"\n", NULL);
	last_is(fx, "Exit status 0", "[one][two words][$(id)][$AXIS_TITLE][;][-x]");
	axis_test_plugins_set(fx, "run-scripts", "rule1-arguments", "'open");
	g_assert_cmpint(axis_test_plugins_state(fx, "run-scripts"), ==, AXIS_PLUGIN_NOT_STARTED);
	axis_test_plugins_set(fx, "run-scripts", "rule1-arguments", "");
	g_assert_cmpint(axis_test_plugins_state(fx, "run-scripts"), ==, AXIS_PLUGIN_ACTIVE);
}

static guint
runs_now(Fixture *fx)
{
	g_autofree gchar *n = one(fx, "SELECT count(*) FROM plugin_run");

	return (guint)atoi(n);
}

static void
test_filters(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *key;
		const gchar *value;
		const gchar *fields;
		gboolean     runs;
	} filters[] = {
		{ "rule1-library", "Movies\nShows", "{\"library\": \"Shows\"}", TRUE },
		{ "rule1-library", "Movies\nShows", "{\"library\": \"shows\"}", TRUE },
		{ "rule1-library", "Movies\nShows", "{\"library\": \"Show\"}", FALSE },
		{ "rule1-library", "Movies", "{}", FALSE },
		{ "rule1-library", "\n \n", "{}", TRUE },
		{ "rule1-title", "lantern", "{\"title\": \"The Lantern Keepers\"}", TRUE },
		{ "rule1-title", "lantern", "{\"title\": \"Harbour Lights\"}", FALSE },
		{ "rule1-title", "\xc3\x89TOILE", "{\"title\": \"L'\xc3\xa9toile\"}", TRUE },
		{ "rule1-quality", "web_1080p", "{\"quality\": \"web_1080p\"}", TRUE },
		{ "rule1-quality", "web_1080p", "{\"quality\": \"web_2160p\"}", FALSE },
		{ "rule1-client", "Client one", "{\"client\": \"Client one\"}", TRUE },
		{ "rule1-client", "Client one", "{\"client\": \"Client two\"}", FALSE }
	};
	guint i;

	scripts_on(fx);
	for (i = 0; i < G_N_ELEMENTS(filters); i++) {
		guint before = runs_now(fx);

		axis_test_plugins_set(fx, "run-scripts", filters[i].key, filters[i].value);
		emit(fx, "download.finished", "download:1", filters[i].fields);
		(void)axis_test_plugins_deliver(fx);
		if ((runs_now(fx) - before == 1) != filters[i].runs)
			g_error("%s = %s with %s", filters[i].key, filters[i].value, filters[i].fields);
		axis_test_plugins_set(fx, "run-scripts", filters[i].key, "");
	}
	/* An event no rule is for. */
	emit(fx, "download.failed", "download:1", "{}");
	i = runs_now(fx);
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(runs_now(fx), ==, i);
}

/* A rule that failed is run again; one that was done is not. */
static void
test_retry(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *ids = NULL;
	g_autofree gchar *state = NULL;

	scripts_on(fx);
	script(fx, "two.sh", "echo two\n");
	axis_test_plugins_set(fx, "run-scripts", "rule1-retry", "true");
	axis_test_plugins_set(fx, "run-scripts", "rule2-events", "download.finished");
	axis_test_plugins_set(fx, "run-scripts", "rule2-script", "two.sh");
	script(fx, "s.sh", "echo \"$AXIS_EVENT_ID $AXIS_ATTEMPT\"; exit 1\n");
	emit(fx, "download.finished", "download:1", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(runs_now(fx), ==, 2);
	axis_test_db_exec(fx->db, "UPDATE plugin_delivery SET run_at = now()");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(runs_now(fx), ==, 3);
	ids = one(fx, "SELECT string_agg(output, '' ORDER BY id) FROM plugin_run WHERE what = 's.sh'");
	{
		g_auto(GStrv) lines = g_strsplit(ids, "\n", -1);
		g_auto(GStrv) first = g_strsplit(lines[0], " ", 2);
		g_auto(GStrv) second = g_strsplit(lines[1], " ", 2);

		/* The same event, the second time. */
		g_assert_cmpstr(first[0], ==, second[0]);
		g_assert_cmpstr(first[1], ==, "1");
		g_assert_cmpstr(second[1], ==, "2");
	}
	script(fx, "s.sh", "exit 0\n");
	axis_test_db_exec(fx->db, "UPDATE plugin_delivery SET run_at = now()");
	(void)axis_test_plugins_deliver(fx);
	state = one(fx, "SELECT state FROM plugin_delivery");
	g_assert_cmpstr(state, ==, "done");
}

static void
test_no_retry(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *state = NULL;

	scripts_on(fx);
	run_one(fx, "exit 1\n", NULL);
	state = one(fx, "SELECT state FROM plugin_delivery");
	g_assert_cmpstr(state, ==, "done");
}

static void
test_test_button(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = NULL;

	scripts_on(fx);
	axis_test_plugins_set(fx, "run-scripts", "rule1-library", "Nowhere");
	script(fx, "s.sh", "echo \"$AXIS_IS_TEST $AXIS_FILE_PATH $AXIS_DOWNLOAD_PATH\"\n");
	g_assert_true(axis_plugin_manager_test(fx->manager, "run-scripts", "download.finished", &text, NULL));
	g_assert_nonnull(strstr(text, "exit status 0"));
	/* What it names is not there. */
	{
		g_autofree gchar *output = one(fx, LAST("output"));

		g_assert_true(g_str_has_prefix(output, "1 "));
		g_assert_null(strstr(output, " /media"));
		g_assert_nonnull(strstr(output, "/nonexistent/"));
	}
	g_free(text);
	g_assert_true(axis_plugin_manager_test(fx->manager, "run-scripts", "download.failed", &text, NULL));
	g_assert_nonnull(strstr(text, "No rule"));
}

typedef struct
{
	const gchar       *text;
	AxisPluginVerdict  verdict;
	const gchar       *reason;
	AxisPluginGuard    guard;
} Gate;

static const Gate gates[] = {
	{ "exit 0\n", AXIS_PLUGIN_ALLOW, NULL, AXIS_PLUGIN_GUARD_PASS },
	{ "echo \"not $AXIS_TITLE\"; echo more; exit 10\n", AXIS_PLUGIN_DENY, "not The Lantern Keepers", AXIS_PLUGIN_GUARD_DENIED },
	{ "exit 10\n", AXIS_PLUGIN_DENY, "It gave no reason.", AXIS_PLUGIN_GUARD_DENIED },
	{ "exit 1\n", AXIS_PLUGIN_ALLOW, NULL, AXIS_PLUGIN_GUARD_HELD },
	{ "exit 127\n", AXIS_PLUGIN_ALLOW, NULL, AXIS_PLUGIN_GUARD_HELD },
	{ "kill -9 $$; sleep 1\n", AXIS_PLUGIN_ALLOW, NULL, AXIS_PLUGIN_GUARD_HELD },
	{ "sleep 30\n", AXIS_PLUGIN_ALLOW, NULL, AXIS_PLUGIN_GUARD_HELD },
	/* Later: a purge cannot be delayed, so that is no answer to it. */
	{ "echo 120; exit 11\n", AXIS_PLUGIN_DELAY, NULL, AXIS_PLUGIN_GUARD_HELD },
	/* A number beyond 255, or below 0, is what the system makes of it, its
	 * last 8 bits (bash's exit takes the rest of the division by 256), as
	 * Axis reads it: 110767407115 is 11, later, as above; -246 is 10, no. */
	{ "echo 120; exit 110767407115\n", AXIS_PLUGIN_DELAY, NULL, AXIS_PLUGIN_GUARD_HELD },
	{ "exit -246\n", AXIS_PLUGIN_DENY, "It gave no reason.", AXIS_PLUGIN_GUARD_DENIED },
	/* Beyond 64 bits bash says it is no number and exits 2: no answer. */
	{ "exit 99999999999999999999\n", AXIS_PLUGIN_ALLOW, NULL, AXIS_PLUGIN_GUARD_HELD }
};

static void
test_gate(Fixture *fx, gconstpointer data)
{
	const Gate *gate = data;
	g_auto(AxisPluginDecision) decision = { 0 };
	g_autofree gchar *reason = NULL;

	scripts_on(fx);
	script(fx, "gate.sh", gate->text);
	axis_test_plugins_set(fx, "run-scripts", "gate-hooks", "purge.before\ngrab.before");
	axis_test_plugins_set(fx, "run-scripts", "gate-script", "gate.sh");
	axis_test_plugins_set(fx, "run-scripts", "gate-timeout", "2");
	axis_plugin_ask("grab.before", &decision, "title", "The Lantern Keepers", NULL);
	g_assert_cmpint(decision.verdict, ==, gate->verdict);
	if (gate->reason != NULL)
		g_assert_cmpstr(decision.reason, ==, gate->reason);
	if (gate->verdict == AXIS_PLUGIN_DELAY)
		g_assert_cmpuint(decision.delay_s, ==, 120);
	g_assert_cmpint(axis_plugin_guard("purge.before", "recycle:1", "a file", &reason, "title", "The Lantern Keepers", NULL), ==,
		gate->guard);
	/* Not chosen: not asked. */
	g_assert_cmpint(axis_plugin_guard("replace.before", "file:1", "a file", NULL, NULL), ==, AXIS_PLUGIN_GUARD_PASS);
	g_assert_cmpint(axis_test_plugins_state(fx, "run-scripts"), ==, AXIS_PLUGIN_ACTIVE);
}

typedef struct
{
	AxisPluginGuard  guard;
	gchar           *reason;
} GuardCall;

static gpointer
guard_thread(gpointer data)
{
	GuardCall *call = data;

	call->guard = axis_plugin_guard("purge.before", "recycle:1", "a file", &call->reason, "title", "The Lantern Keepers",
		NULL);
	return NULL;
}

/* Axis is told to end from outside (a stop of the service signals all its
 * processes) while a decision script runs that does not listen to SIGTERM,
 * and its supervisor gives up before it sees the script end (stuck on a hung
 * mount, which the hook stands in for): the script gave no answer, so what it
 * guards is held, and the history says how it ended. */
static void
test_gate_stopped(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = g_build_filename(fx->data, "supervisor", NULL);
	g_autofree gchar *text = g_strdup_printf("trap '' TERM\necho $PPID > '%s'\nexec sleep 60\n", path);
	g_autofree gchar *pid_text = NULL;
	GuardCall call = { AXIS_PLUGIN_GUARD_PASS, NULL };
	GThread *thread;
	pid_t supervisor;
	guint i;

	scripts_on(fx);
	script(fx, "gate.sh", text);
	axis_test_plugins_set(fx, "run-scripts", "gate-hooks", "purge.before");
	axis_test_plugins_set(fx, "run-scripts", "gate-script", "gate.sh");
	axis_test_plugins_set(fx, "run-scripts", "gate-timeout", "20");
	axis_probe_run_supervisor_gives_up_for_test(TRUE);
	thread = g_thread_new("guard", guard_thread, &call);
	/* Its supervisor's pid, which is also its process group's, once the
	 * line is whole. */
	for (i = 0; i < 750; i++) {
		g_clear_pointer(&pid_text, g_free);
		if (g_file_get_contents(path, &pid_text, NULL, NULL) && strchr(pid_text, '\n') != NULL)
			break;
		g_usleep(20000);
	}
	g_assert_nonnull(pid_text);
	supervisor = (pid_t)g_ascii_strtoll(pid_text, NULL, 10);
	g_assert_cmpint(supervisor, >, 1);
	g_assert_cmpint(kill(-supervisor, SIGTERM), ==, 0);
	g_thread_join(thread);
	axis_probe_run_supervisor_gives_up_for_test(FALSE);
	g_assert_cmpint(call.guard, ==, AXIS_PLUGIN_GUARD_HELD);
	last_is(fx, "SIGKILL", NULL);
	g_free(call.reason);
}

/* What Run scripts holds when it cannot answer is the decisions it is set
 * to ask a script for, not all that it could: on for a notification alone,
 * a rule it cannot start with holds nothing. */
static void
test_gate_narrow(Fixture *fx, gconstpointer data)
{
	scripts_on(fx);
	script(fx, "gate.sh", "exit 0\n");
	axis_test_plugins_set(fx, "run-scripts", "rule1-arguments", "\"open");
	g_assert_cmpint(axis_test_plugins_state(fx, "run-scripts"), !=, AXIS_PLUGIN_ACTIVE);
	g_assert_cmpint(axis_plugin_guard("purge.before", "recycle:1", "a file", NULL, NULL), ==, AXIS_PLUGIN_GUARD_PASS);
	g_assert_cmpint(axis_plugin_guard("replace.before", "file:1", "a file", NULL, NULL), ==, AXIS_PLUGIN_GUARD_PASS);
	/* Set to gate purges: those alone are held. */
	axis_test_plugins_set(fx, "run-scripts", "gate-script", "gate.sh");
	axis_test_plugins_set(fx, "run-scripts", "gate-hooks", "purge.before");
	g_assert_cmpint(axis_test_plugins_state(fx, "run-scripts"), !=, AXIS_PLUGIN_ACTIVE);
	g_assert_cmpint(axis_plugin_guard("purge.before", "recycle:1", "a file", NULL, NULL), ==, AXIS_PLUGIN_GUARD_HELD);
	g_assert_cmpint(axis_plugin_guard("replace.before", "file:1", "a file", NULL, NULL), ==, AXIS_PLUGIN_GUARD_PASS);
	/* Decisions named and no script: refused, and said why. */
	axis_test_plugins_set(fx, "run-scripts", "rule1-arguments", "");
	axis_test_plugins_set(fx, "run-scripts", "gate-script", "");
	g_assert_cmpint(axis_test_plugins_state(fx, "run-scripts"), !=, AXIS_PLUGIN_ACTIVE);
	axis_test_plugins_set(fx, "run-scripts", "gate-hooks", "");
	g_assert_cmpint(axis_test_plugins_state(fx, "run-scripts"), ==, AXIS_PLUGIN_ACTIVE);
	/* A decision there is not is refused as a value. */
	{
		const gchar *names[] = { "gate-hooks", NULL };
		const gchar *values[] = { "purge.before\nno.such-hook", NULL };

		g_assert_false(axis_plugin_manager_set_settings(fx->manager, "run-scripts", names, values, NULL));
	}
}

/* Events of different things at once, of one thing in order.  Four at a
 * time: each script waits until the scripts of the three other downloads for
 * its release have begun, and fails after a minute without them.  (Not a
 * bound on the whole time, which a busy machine passed.) */
static void
test_parallel(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = NULL;
	guint i;

	scripts_on(fx);
	axis_test_plugins_set(fx, "run-scripts", "rule1-timeout", "120");
	text = g_strdup_printf("d='%s'\n"
		": > \"$d/$AXIS_RELEASE$AXIS_DOWNLOAD_ID\"\n"
		"n=0\n"
		"until [ -e \"$d/${AXIS_RELEASE}0\" ] && [ -e \"$d/${AXIS_RELEASE}1\" ] && [ -e \"$d/${AXIS_RELEASE}2\" ] &&"
		" [ -e \"$d/${AXIS_RELEASE}3\" ]; do\n"
		"\tn=$((n + 1)); [ $n -le 1200 ] || exit 9; sleep 0.05\n"
		"done\n"
		"echo \"$AXIS_DOWNLOAD_ID $AXIS_RELEASE\"\n", fx->data);
	script(fx, "s.sh", text);
	for (i = 0; i < 4; i++) {
		g_autofree gchar *entity = g_strdup_printf("download:%u \"odd\\name\"", i);
		g_autofree gchar *first = g_strdup_printf("{\"download_id\": %u, \"release\": \"a\"}", i);
		g_autofree gchar *second = g_strdup_printf("{\"download_id\": %u, \"release\": \"b\"}", i);

		emit(fx, "download.finished", entity, first);
		emit(fx, "download.finished", entity, second);
	}
	axis_plugin_manager_start(fx->manager);
	for (i = 0; i < 3000 && runs_now(fx) < 8; i++)
		g_usleep(50000);
	g_assert_cmpuint(runs_now(fx), ==, 8);
	for (i = 0; i < 4; i++) {
		g_autofree gchar *sql = g_strdup_printf("SELECT string_agg(split_part(btrim(output, E' \n'), ' ', 2), '' ORDER BY id) FROM"
			" plugin_run WHERE output LIKE '%u %%'", i);
		g_autofree gchar *order = one(fx, sql);

		g_assert_cmpstr(order, ==, "ab");
	}
}

/* A long script of one plugin holds up no other plugin, nor the stop. */
static void
test_slow_is_alone(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *state = NULL;
	gint64 start;
	guint i;

	axis_test_plugins_put(fx, "test-plain");
	scripts_on(fx);
	g_assert_cmpint(axis_test_plugins_enable(fx, "test-plain"), ==, AXIS_PLUGIN_ACTIVE);
	axis_test_plugins_set(fx, "run-scripts", "rule1-timeout", "3600");
	script(fx, "s.sh", "sleep 600\n");
	axis_plugin_manager_start(fx->manager);
	emit(fx, "download.finished", "download:1", "{}");
	for (i = 0; i < 200; i++) {
		g_autofree gchar *told = one(fx, "SELECT count(*) FROM plugin_delivery d JOIN plugin_event e ON e.id = event_id"
			" WHERE plugin_id = 'test-plain' AND event = 'download.finished' AND state = 'done'");

		if (strcmp(told, "1") == 0)
			break;
		g_usleep(50000);
	}
	g_assert_cmpuint(i, <, 200);
	g_usleep(500000);
	start = g_get_monotonic_time();
	axis_test_plugins_stop(fx);
	g_assert_cmpint(g_get_monotonic_time() - start, <, 12 * G_USEC_PER_SEC);
	/* Cut short by the stop, it did not fail: it is run again as if it had
	 * not begun. */
	state = one(fx, "SELECT state || attempts FROM plugin_delivery d JOIN plugin_event e ON e.id = event_id WHERE"
		" plugin_id = 'run-scripts' AND event = 'download.finished'");
	g_assert_cmpstr(state, ==, "waiting0");
	/* And only once was it begun: not again in the moment before the end. */
	{
		g_autofree gchar *begun = one(fx, "SELECT count(*) FROM plugin_run WHERE event = 'download.finished'");

		g_assert_cmpstr(begun, ==, "1");
	}
}

static gboolean
appears(const gchar *path, guint ms)
{
	guint i;

	for (i = 0; i < ms / 20; i++) {
		if (g_file_test(path, G_FILE_TEST_EXISTS))
			return TRUE;
		g_usleep(20000);
	}
	return g_file_test(path, G_FILE_TEST_EXISTS);
}

/* Whatever a script begins ends with it: also what is in a session of its
 * own, what was orphaned, and what does not listen to SIGTERM. */
static void
test_descendants(Fixture *fx, gconstpointer data)
{
	static const gchar *const escapes[] = {
		"setsid sh -c 'sleep 4; touch %s' &", "(setsid sh -c '(sleep 4; touch %s) & exit 0' &) ",
		"sh -c 'trap \"\" TERM HUP INT; sleep 4; touch %s' &", "env -i setsid sh -c 'sleep 4; touch %s' >/dev/null 2>&1 &"
	};
	guint k;

	scripts_on(fx);
	for (k = 0; k < G_N_ELEMENTS(escapes); k++) {
		g_autofree gchar *path = g_strdup_printf("%s/escaped-%u", fx->data, k);
		g_autofree gchar *line = NULL;
		g_autofree gchar *text = NULL;
		g_autofree gchar *said = NULL;

		G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
		line = g_strdup_printf(escapes[k], path);
#pragma GCC diagnostic pop
		G_GNUC_END_IGNORE_DEPRECATIONS
		/* The script is past its time, or it is done: either way. */
		text = g_strdup_printf("%s\n%s\n", line, k % 2 == 0 ? "sleep 60" : "exit 0");
		axis_test_plugins_set(fx, "run-scripts", "rule1-timeout", "1");
		script(fx, "s.sh", text);
		g_assert_true(axis_plugin_manager_test(fx->manager, "run-scripts", "download.finished", &said, NULL));
		g_assert_false(appears(path, 5000));
	}
}

static gpointer
test_thread(gpointer data)
{
	g_autofree gchar *said = NULL;

	(void)axis_plugin_manager_test(data, "run-scripts", "download.finished", &said, NULL);
	return NULL;
}

/* Unconfined is the administrator's choice, not a plugin's: where the
 * deployment does not allow it, a script that a plugin asks to run so is not
 * run, and the history says why. */
static void
test_unconfined_refused(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *marker = g_build_filename(fx->data, "ran", NULL);
	g_autofree gchar *text = g_strdup_printf(": >> '%s'\n", marker);
	g_autofree gchar *said = NULL;
	g_autofree gchar *run = NULL;

	fx->confined_only = TRUE;
	scripts_on(fx);
	script(fx, "s.sh", text);
	axis_test_plugins_set(fx, "run-scripts", "sandbox", "unconfined");
	(void)axis_plugin_manager_test(fx->manager, "run-scripts", "download.finished", &said, NULL);
	run = axis_test_db_query(fx->db, "SELECT result FROM plugin_run ORDER BY id DESC LIMIT 1");
	g_assert_nonnull(strstr(run, "AXIS_PLUGINS_SCRIPTS_UNCONFINED"));
	g_assert_false(g_file_test(marker, G_FILE_TEST_EXISTS));
	/* Confined, it runs. */
	axis_test_plugins_set(fx, "run-scripts", "sandbox", "confined");
	g_clear_pointer(&said, g_free);
	g_assert_true(axis_plugin_manager_test(fx->manager, "run-scripts", "download.finished", &said, NULL));
	g_assert_true(g_file_test(marker, G_FILE_TEST_EXISTS));
}

/* Switched off, its script ends: a person who sees it do harm can stop it. */
static void
test_off_ends_script(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *begun = g_build_filename(fx->data, "begun", NULL);
	g_autofree gchar *went_on = g_build_filename(fx->data, "went-on", NULL);
	g_autofree gchar *text = g_strdup_printf("touch %s; sleep 4; touch %s\n", begun, went_on);
	gint64 start;
	GThread *thread;

	scripts_on(fx);
	axis_test_plugins_set(fx, "run-scripts", "rule1-timeout", "300");
	script(fx, "s.sh", text);
	thread = g_thread_new("test", test_thread, fx->manager);
	g_assert_true(appears(begun, 5000));
	start = g_get_monotonic_time();
	g_assert_true(axis_plugin_manager_disable(fx->manager, "run-scripts", NULL));
	g_assert_cmpint(g_get_monotonic_time() - start, <, 4 * G_USEC_PER_SEC);
	g_thread_join(thread);
	g_assert_false(appears(went_on, 5000));
}

/* All rules of an event together have the time that one may have: a plugin that
 * takes longer than it may is taken for one that hangs.  (Built with four
 * seconds for an hour.) */
static void
test_rules_share(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *bytes = NULL;
	g_autofree gchar *to = NULL;
	g_autofree gchar *said = NULL;
	gsize length = 0;
	gint64 start;

	fx->own = FALSE;
	script(fx, "s.sh", "sleep 30\n");
	g_assert_true(g_file_get_contents(AXIS_TEST_PLUGINS "/short/run-scripts.so", &bytes, &length, NULL));
	to = g_build_filename(fx->dir, "run-scripts.so", NULL);
	g_assert_true(g_file_set_contents(to, bytes, (gssize)length, NULL));
	g_assert_cmpint(g_chmod(to, 0644), ==, 0);
	on(fx, "run-scripts");
	rule(fx, "download.finished\n", "s.sh");
	axis_test_plugins_set(fx, "run-scripts", "rule1-timeout", "3");
	axis_test_plugins_set(fx, "run-scripts", "rule2-events", "download.finished\n");
	axis_test_plugins_set(fx, "run-scripts", "rule2-script", "s.sh");
	axis_test_plugins_set(fx, "run-scripts", "rule3-events", "download.finished\n");
	axis_test_plugins_set(fx, "run-scripts", "rule3-script", "s.sh");
	start = g_get_monotonic_time();
	g_assert_true(axis_plugin_manager_test(fx->manager, "run-scripts", "download.finished", &said, NULL));
	g_assert_cmpint(g_get_monotonic_time() - start, <, 9 * G_USEC_PER_SEC);
	g_assert_nonnull(strstr(said, "no time was left"));
	g_assert_cmpint(axis_test_plugins_state(fx, "run-scripts"), ==, AXIS_PLUGIN_ACTIVE);
}

/* At a second try only what failed is run again, also when events of other
 * things were told meanwhile; and nothing of it is kept afterwards. */
static void
test_done_rules(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *log = g_build_filename(fx->data, "log", NULL);
	g_autofree gchar *good = g_strdup_printf("echo good-$AXIS_EVENT_ID >> %s\n", log);
	g_autofree gchar *bad = g_strdup_printf("echo bad-$AXIS_EVENT_ID >> %s\n[ -e %s/well ]\n", log, fx->data);
	g_autofree gchar *well = g_build_filename(fx->data, "well", NULL);
	g_autofree gchar *text = NULL;
	g_auto(GStrv) lines = NULL;
	guint goods = 0;
	guint bads = 0;
	guint i;

	scripts_on(fx);
	script(fx, "s.sh", good);
	script(fx, "bad.sh", bad);
	axis_test_plugins_set(fx, "run-scripts", "rule1-retry", "true");
	axis_test_plugins_set(fx, "run-scripts", "rule2-events", "download.finished\n");
	axis_test_plugins_set(fx, "run-scripts", "rule2-script", "bad.sh");
	axis_test_plugins_set(fx, "run-scripts", "rule2-retry", "true");
	for (i = 1; i <= 4; i++) {
		g_autofree gchar *entity = g_strdup_printf("download:%u", i);

		emit(fx, "download.finished", entity, "{}");
	}
	(void)axis_test_plugins_deliver(fx);
	g_assert_true(g_file_set_contents(well, "", 0, NULL));
	axis_test_db_exec(fx->db, "UPDATE plugin_delivery SET run_at = now()");
	(void)axis_test_plugins_deliver(fx);
	g_assert_true(g_file_get_contents(log, &text, NULL, NULL));
	lines = g_strsplit(text, "\n", -1);
	for (i = 0; lines[i] != NULL; i++) {
		goods += g_str_has_prefix(lines[i], "good-");
		bads += g_str_has_prefix(lines[i], "bad-");
	}
	g_assert_cmpuint(goods, ==, 4);
	g_assert_cmpuint(bads, ==, 8);
	{
		g_autofree gchar *kept = one(fx, "SELECT count(*) FROM plugin_data WHERE key LIKE 'done-%'");

		g_assert_cmpstr(kept, ==, "0");
	}
}

/* Files that others put where a script begins, or at its home, are not found
 * there. */
static void
test_private_folder(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = NULL;

	if (!g_file_test("/usr/bin/python3", G_FILE_TEST_IS_EXECUTABLE)) {
		g_test_skip("python3 is not installed");
		return;
	}
	g_assert_true(g_file_set_contents("/tmp/axisrevmod.py", "print('OF SOMEBODY ELSE')\n", -1, NULL));
	scripts_on(fx);
	script(fx, "s.sh", "python3 -c 'import axisrevmod' 2>/dev/null && echo found; echo end\n");
	g_assert_true(axis_plugin_manager_test(fx->manager, "run-scripts", "download.finished", &said, NULL));
	(void)g_unlink("/tmp/axisrevmod.py");
	g_assert_null(strstr(said, "OF SOMEBODY"));
	g_assert_null(strstr(said, "found"));
	g_assert_nonnull(strstr(said, "end"));
}

/* Who talks too much is heard less, and not killed half way. */
static void
test_too_much(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *done = g_build_filename(fx->data, "to-the-end", NULL);
	g_autofree gchar *text = g_strdup_printf("head -c 400000 /dev/zero | tr '\\0' x; : > %s\n", done);
	g_autofree gchar *said = NULL;

	scripts_on(fx);
	script(fx, "s.sh", text);
	g_assert_true(axis_plugin_manager_test(fx->manager, "run-scripts", "download.finished", &said, NULL));
	g_assert_nonnull(strstr(said, "exit status 0"));
	g_assert_true(g_file_test(done, G_FILE_TEST_EXISTS));
}

/* Confined, a script reads the system's files and writes its home and the
 * folders it is given, and nothing else; it reaches the network; it cannot
 * change a file's times.  Unconfined, it reads what Axis's user may. */
static void
test_sandbox(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *secret_dir = g_dir_make_tmp("axis-secret-XXXXXX", NULL);
	g_autofree gchar *secret = g_build_filename(secret_dir, "key", NULL);
	g_autofree gchar *written = g_build_filename(fx->data, "written", NULL);
	g_autoptr(GSocket) listener = NULL;
	g_autoptr(GSocketAddress) bound = NULL;
	g_autoptr(GInetAddress) loopback = g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);
	g_autoptr(GSocketAddress) any = g_inet_socket_address_new(loopback, 0);
	g_autofree gchar *text = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *run = NULL;
	guint16 port;

	if (!sandbox_enforced) {
		g_test_skip("the sandbox is not enforced on this machine");
		return;
	}
	g_assert_true(g_file_set_contents(secret, "hunter2", -1, NULL));
	listener = g_socket_new(G_SOCKET_FAMILY_IPV4, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_TCP, NULL);
	g_assert_true(g_socket_bind(listener, any, TRUE, NULL));
	g_assert_true(g_socket_listen(listener, NULL));
	bound = g_socket_get_local_address(listener, NULL);
	port = g_inet_socket_address_get_port(G_INET_SOCKET_ADDRESS(bound));
	text = g_strdup_printf(
		"cat '%s' && echo READ-SECRET\n"
		"echo home > \"$HOME/x\" && echo WROTE-HOME\n"
		"echo given > '%s' && echo WROTE-GIVEN\n"
		"echo other > '%s/other' && echo WROTE-OTHER\n"
		"touch '%s' && echo TOUCHED\n"
		"exec 5<>/dev/tcp/127.0.0.1/%u && echo CONNECTED\n"
		"exit 0\n", secret, written, secret_dir, written, port);
	scripts_on(fx);
	script(fx, "s.sh", text);
	g_assert_true(axis_plugin_manager_test(fx->manager, "run-scripts", "download.finished", &said, NULL));
	run = axis_test_db_query(fx->db, "SELECT result || ' ' || output FROM plugin_run ORDER BY id DESC LIMIT 1");
	g_assert_nonnull(strstr(run, "WROTE-HOME"));
	g_assert_nonnull(strstr(run, "WROTE-GIVEN"));
	g_assert_nonnull(strstr(run, "CONNECTED"));
	g_assert_null(strstr(run, "READ-SECRET"));
	g_assert_null(strstr(run, "hunter2"));
	g_assert_null(strstr(run, "WROTE-OTHER"));
	g_assert_null(strstr(run, "TOUCHED"));
	g_assert_null(strstr(run, "(unconfined)"));

	/* Unconfined: what Axis's user may, and the history says so. */
	axis_test_plugins_set(fx, "run-scripts", "sandbox", "unconfined");
	g_clear_pointer(&said, g_free);
	g_clear_pointer(&run, g_free);
	g_assert_true(axis_plugin_manager_test(fx->manager, "run-scripts", "download.finished", &said, NULL));
	run = axis_test_db_query(fx->db, "SELECT result || ' ' || output FROM plugin_run ORDER BY id DESC LIMIT 1");
	g_assert_nonnull(strstr(run, "READ-SECRET"));
	g_assert_nonnull(strstr(run, "WROTE-OTHER"));
	g_assert_nonnull(strstr(run, "TOUCHED"));
	g_assert_nonnull(strstr(run, "(unconfined)"));

	/* A folder that is not there is refused, and the script is not run. */
	axis_test_plugins_set(fx, "run-scripts", "sandbox", "confined");
	axis_test_plugins_set(fx, "run-scripts", "folders", "/nowhere/at/all");
	g_clear_pointer(&said, g_free);
	g_clear_pointer(&run, g_free);
	(void)axis_plugin_manager_test(fx->manager, "run-scripts", "download.finished", &said, NULL);
	run = axis_test_db_query(fx->db, "SELECT result FROM plugin_run ORDER BY id DESC LIMIT 1");
	g_assert_nonnull(strstr(run, "is not an absolute path of a folder that exists"));
	(void)g_unlink(secret);
	(void)g_unlink(written);
	{
		g_autofree gchar *other = g_build_filename(secret_dir, "other", NULL);

		(void)g_unlink(other);
	}
	(void)g_rmdir(secret_dir);
}

/* After an update of Axis, its own plugin's new file is approved as the one
 * before was: only when it is the file this build brought. */
static void
test_own_updated(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *sha = NULL;
	g_autofree gchar *by = NULL;
	const gchar *own[2] = { NULL, NULL };

	on(fx, "keep-list");
	/* What this build says of it: the sum of what the loader loads. */
	{
		g_autofree gchar *bytes = NULL;
		gsize length = 0;

		g_assert_true(g_file_get_contents(AXIS_BUILT_PLUGINS "/keep-list.so", &bytes, &length, NULL));
		sha = axis_plugin_load_sha256((const guint8 *)bytes, length);
		g_assert_nonnull(sha);
	}
	/* As an earlier version left it: approved, in a file of other bytes. */
	axis_test_plugins_stop(fx);
	axis_test_db_exec(fx->db, "UPDATE plugin SET sha256 = repeat('a', 64), approved_by = 'root' WHERE id = 'keep-list'");
	axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_state(fx, "keep-list"), ==, AXIS_PLUGIN_CHANGED);
	/* This build's file. */
	axis_test_plugins_stop(fx);
	own[0] = sha;
	fx->own_sha256 = own;
	axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_state(fx, "keep-list"), ==, AXIS_PLUGIN_ACTIVE);
	by = axis_test_db_query(fx->db, "SELECT approved_by FROM plugin WHERE id = 'keep-list'");
	g_assert_nonnull(strstr(by, "its own plugin"));
	fx->own_sha256 = NULL;
}

/* What strip(1) takes away is not what the sum is of: a package that strips
 * Axis's own plugins keeps their approval.  What is loaded changes it. */
static void
test_own_stripped(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *copy = g_build_filename(fx->data, "keep-list.so", NULL);
	g_autofree gchar *bytes = NULL;
	g_autofree gchar *stripped = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *command = NULL;
	gsize length = 0;
	gsize stripped_length = 0;
	gint status = -1;

	if (!g_file_test("/usr/bin/strip", G_FILE_TEST_IS_EXECUTABLE)) {
		g_test_skip("/usr/bin/strip is not installed");
		return;
	}
	g_assert_true(g_file_get_contents(AXIS_BUILT_PLUGINS "/keep-list.so", &bytes, &length, NULL));
	g_assert_true(g_file_set_contents(copy, bytes, (gssize)length, NULL));
	command = g_strdup_printf("/usr/bin/strip --strip-all '%s'", copy);
	g_assert_true(g_spawn_command_line_sync(command, NULL, NULL, &status, NULL));
	g_assert_cmpint(status, ==, 0);
	g_assert_true(g_file_get_contents(copy, &stripped, &stripped_length, NULL));
	g_assert_cmpuint(stripped_length, <, length);
	before = axis_plugin_load_sha256((const guint8 *)bytes, length);
	after = axis_plugin_load_sha256((const guint8 *)stripped, stripped_length);
	g_assert_nonnull(before);
	g_assert_cmpstr(before, ==, after);
	/* A byte of what is run, changed. */
	{
		const ElfW(Ehdr) *header = (const ElfW(Ehdr) *)bytes;
		guint i;

		for (i = 0; i < header->e_phnum; i++) {
			const ElfW(Phdr) *part = (const ElfW(Phdr) *)(bytes + header->e_phoff + i * sizeof(ElfW(Phdr)));

			if (part->p_type == PT_LOAD && (part->p_flags & PF_X) != 0) {
				g_autofree gchar *changed = NULL;

				bytes[part->p_offset + part->p_filesz / 2] ^= 0x01;
				changed = axis_plugin_load_sha256((const guint8 *)bytes, length);
				g_assert_cmpstr(changed, !=, before);
				break;
			}
		}
		g_assert_cmpuint(i, <, header->e_phnum);
	}
	(void)g_unlink(copy);
}

/* A reason given with host->reason() is what the page shows. */
static void
test_reason_shown(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = NULL;

	on(fx, "quiet-hours");
	axis_test_plugins_set(fx, "quiet-hours", "from", "25:99");
	g_assert_cmpint(axis_test_plugins_state(fx, "quiet-hours"), ==, AXIS_PLUGIN_NOT_STARTED);
	text = axis_test_plugins_text(fx, "quiet-hours");
	g_assert_nonnull(strstr(text, "A time is written as 22:30."));
}

/* ── Webhook ────────────────────────────────────────────────────── */

/* What a plugin is told is what its settings choose, and not every event that
 * "*" would give it: every watched table would write an event for each row. */
static void
test_subscribed_as_chosen(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *some = NULL;

	on(fx, "webhook");
	some = axis_test_db_query(fx->db, "SELECT count(*) FROM plugin_subscription WHERE plugin_id = 'webhook'");
	g_assert_cmpstr(some, ==, "0");
	g_free(some);
	axis_test_plugins_set(fx, "webhook", "events", "download.finished\nimport.finished");
	some = axis_test_db_query(fx->db, "SELECT string_agg(event, ' ' ORDER BY event) FROM plugin_subscription"
		" WHERE plugin_id = 'webhook'");
	g_assert_cmpstr(some, ==, "download.finished import.finished");
	g_free(some);
	/* Run scripts: what its rules are for. */
	on(fx, "run-scripts");
	axis_test_plugins_set(fx, "run-scripts", "rule2-events", "title.added");
	some = axis_test_db_query(fx->db, "SELECT string_agg(event, ' ' ORDER BY event) FROM plugin_subscription"
		" WHERE plugin_id = 'run-scripts'");
	g_assert_cmpstr(some, ==, "title.added");
}


typedef struct
{
	SoupServer   *server;
	GMainContext *context;
	GMainLoop    *loop;
	GThread      *thread;
	guint         port;
	gint          status;
	gint          once_status; /* if set, the status of the next PUT alone */
	gint          join_status; /* if set, the status of a join */
	const gchar  *location;
	gint          delay_ms;
	gsize         reply_bytes;
	GMutex        lock;
	gchar        *body;
	gchar        *auth;
	gchar        *type;
	gchar        *method;
	gchar        *path; /* as it came, percent-encoding and all */
	guint         requests;
	gint          answered; /* requests whose handler returned */
} Server;

static void
on_request(SoupServer *server, SoupServerMessage *message, const char *path, GHashTable *query, gpointer data)
{
	Server *s = data;
	SoupMessageBody *body = soup_server_message_get_request_body(message);
	SoupMessageHeaders *headers = soup_server_message_get_request_headers(message);
	g_autoptr(GBytes) bytes = soup_message_body_flatten(body);

	g_mutex_lock(&s->lock);
	g_free(s->body);
	s->body = g_strndup(g_bytes_get_data(bytes, NULL), g_bytes_get_size(bytes));
	g_free(s->auth);
	s->auth = g_strdup(soup_message_headers_get_one(headers, "Authorization"));
	g_free(s->type);
	s->type = g_strdup(soup_message_headers_get_content_type(headers, NULL));
	g_free(s->method);
	s->method = g_strdup(soup_server_message_get_method(message));
	g_free(s->path);
	s->path = g_strdup(g_uri_get_path(soup_server_message_get_uri(message)));
	s->requests++;
	g_mutex_unlock(&s->lock);
	if (s->delay_ms > 0)
		g_usleep((gulong)s->delay_ms * 1000);
	if (s->location != NULL)
		soup_message_headers_append(soup_server_message_get_response_headers(message), "Location", s->location);
	if (s->reply_bytes > 0) {
		gchar *text = g_strnfill(s->reply_bytes, 'x');

		soup_server_message_set_response(message, "text/plain", SOUP_MEMORY_TAKE, text, s->reply_bytes);
	}
	{
		gint status = s->status;

		if (s->join_status != 0 && strstr(path, "/join/") != NULL)
			status = s->join_status;
		else if (s->once_status != 0 && strcmp(soup_server_message_get_method(message), "PUT") == 0) {
			status = s->once_status;
			s->once_status = 0;
		}
		soup_server_message_set_status(message, (guint)status, NULL);
	}
	g_atomic_int_inc(&s->answered);
}

static gpointer
server_thread(gpointer data)
{
	Server *s = data;

	g_main_context_push_thread_default(s->context);
	s->server = soup_server_new(NULL, NULL);
	soup_server_add_handler(s->server, NULL, on_request, s, NULL);
	g_assert_true(soup_server_listen_local(s->server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, NULL));
	{
		GSList *uris = soup_server_get_uris(s->server);

		g_atomic_int_set(&s->port, g_uri_get_port(uris->data));
		g_slist_free_full(uris, (GDestroyNotify)g_uri_unref);
	}
	g_main_loop_run(s->loop);
	soup_server_disconnect(s->server);
	g_object_unref(s->server);
	while (g_main_context_iteration(s->context, FALSE))
		;
	g_main_context_pop_thread_default(s->context);
	return NULL;
}

static Server *
server_new(void)
{
	Server *s = g_new0(Server, 1);

	s->status = 204;
	g_mutex_init(&s->lock);
	s->context = g_main_context_new();
	s->loop = g_main_loop_new(s->context, FALSE);
	s->thread = g_thread_new("server", server_thread, s);
	while (g_atomic_int_get(&s->port) == 0)
		g_usleep(1000);
	return s;
}

static void
server_free(Server *s)
{
	g_main_loop_quit(s->loop);
	g_thread_join(s->thread);
	g_main_loop_unref(s->loop);
	g_main_context_unref(s->context);
	g_mutex_clear(&s->lock);
	g_free(s->body);
	g_free(s->auth);
	g_free(s->type);
	g_free(s->method);
	g_free(s->path);
	g_free(s);
}

static Server *
webhook_on(Fixture *fx, const gchar *kind)
{
	Server *s = server_new();
	g_autofree gchar *url = g_strdup_printf("http://127.0.0.1:%u/hook/hunter2?k=v", s->port);

	on(fx, "webhook");
	axis_test_plugins_set(fx, "webhook", "url", url);
	axis_test_plugins_set(fx, "webhook", "kind", kind);
	axis_test_plugins_set(fx, "webhook", "timeout", "2");
	axis_test_plugins_set(fx, "webhook", "events", "download.finished");
	return s;
}

static void
test_webhook_kinds(Fixture *fx, gconstpointer data)
{
	Server *s = webhook_on(fx, data);
	g_autoptr(JsonNode) node = NULL;

	emit(fx, "download.finished", "download:1", "{\"title\": \"@everyone \\\"q\\\" \\\\ \\u0007\\n\", \"year\": 2031}");
	emit(fx, "download.failed", "download:2", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(s->requests, ==, 1);
	if (strcmp(data, "ntfy") == 0) {
		g_assert_cmpstr(s->type, ==, "text/plain");
		g_assert_true(g_str_has_prefix(s->body, "Download finished: @everyone \"q\" \\"));
	} else {
		JsonObject *object;

		g_assert_cmpstr(s->type, ==, "application/json");
		node = json_from_string(s->body, NULL);
		g_assert_nonnull(node);
		object = json_node_get_object(node);
		if (strcmp(data, "Discord") == 0) {
			g_assert_nonnull(strstr(json_object_get_string_member(object, "content"), "(2031)"));
			g_assert_cmpuint(json_array_get_length(json_object_get_array_member(json_object_get_object_member(object,
				"allowed_mentions"), "parse")), ==, 0);
		} else if (strcmp(data, "Gotify") == 0) {
			g_assert_cmpstr(json_object_get_string_member(object, "title"), ==, "Axis");
		} else {
			g_assert_cmpstr(json_object_get_string_member(object, "event"), ==, "download.finished");
		}
	}
	server_free(s);
}

typedef struct
{
	gint         status;
	const gchar *state;
} Answer;

static const Answer answers[] = {
	{ 200, "done" }, { 204, "done" },
	/* Not worth trying again. */
	{ 400, "done" }, { 401, "done" }, { 403, "done" }, { 404, "done" }, { 410, "done" },
	{ 429, "waiting" }, { 500, "waiting" }, { 502, "waiting" }, { 503, "waiting" }
};

static void
test_webhook_answers(Fixture *fx, gconstpointer data)
{
	Server *s = webhook_on(fx, "JSON");
	guint i;

	for (i = 0; i < G_N_ELEMENTS(answers); i++) {
		g_autofree gchar *entity = g_strdup_printf("download:%u", i);
		g_autofree gchar *state = NULL;

		s->status = answers[i].status;
		emit(fx, "download.finished", entity, "{}");
		(void)axis_test_plugins_deliver(fx);
		state = one(fx, "SELECT state FROM plugin_delivery ORDER BY id DESC LIMIT 1");
		if (strcmp(state, answers[i].state) != 0)
			g_error("%d: expected %s, it is %s", answers[i].status, answers[i].state, state);
	}
	server_free(s);
}

/* Not followed elsewhere, not waited for for ever, not read without end. */
static void
test_webhook_bad_server(Fixture *fx, gconstpointer data)
{
	Server *s = webhook_on(fx, "JSON");
	g_autofree gchar *state = NULL;
	gint64 start = g_get_monotonic_time();

	s->status = 302;
	s->location = "http://other.example.com/";
	emit(fx, "download.finished", "download:1", "{}");
	(void)axis_test_plugins_deliver(fx);
	s->status = 200;
	s->location = NULL;
	s->reply_bytes = 4 * 1024 * 1024;
	emit(fx, "download.finished", "download:2", "{}");
	(void)axis_test_plugins_deliver(fx);
	s->reply_bytes = 0;
	s->delay_ms = 4000;
	emit(fx, "download.finished", "download:3", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpint(g_get_monotonic_time() - start, <, 30 * G_USEC_PER_SEC);
	state = one(fx, "SELECT string_agg(DISTINCT state, ',') FROM plugin_delivery");
	g_assert_cmpstr(state, ==, "waiting");
	g_assert_cmpint(axis_test_plugins_state(fx, "webhook"), ==, AXIS_PLUGIN_ACTIVE);
	server_free(s);
}

static void
test_webhook_secret(Fixture *fx, gconstpointer data)
{
	Server *s = webhook_on(fx, "ntfy");
	g_autofree gchar *text = NULL;
	g_autofree gchar *all = NULL;
	g_autofree gchar *auth = NULL;

	axis_test_plugins_set(fx, "webhook", "token", "Bearer hunter3");
	g_assert_true(axis_plugin_manager_test(fx->manager, "webhook", "download.finished", &text, NULL));
	g_mutex_lock(&s->lock);
	auth = g_strdup(s->auth);
	g_mutex_unlock(&s->lock);
	g_assert_cmpstr(auth, ==, "Bearer hunter3");
	s->status = 500;
	emit(fx, "download.finished", "download:1", "{}");
	(void)axis_test_plugins_deliver(fx);
	server_free(s);
	/* And when nobody is there any more. */
	emit(fx, "download.finished", "download:2", "{}");
	(void)axis_test_plugins_deliver(fx);
	all = one(fx, "SELECT string_agg(result_text, ' ') FROM plugin_delivery");
	g_assert_null(strstr(all, "hunter"));
	g_assert_cmpuint(strlen(all), >, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "*hunter*"), ==, 0);
}

/* What http() hands out belongs to the plugin: whichever of the two it asks
 * for, it has it whole, and once. */
static void
test_http_hands_out(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *what;
		const gchar *good;
		const gchar *bad;
	} cases[] = {
		{ "http", "200|xxxxxxxx|-", "0|-|The address" },
		{ "http-reply", "200|xxxxxxxx|-", "0|-|-" },
		{ "http-problem", "200|-|-", "0|-|The address" },
		{ "http-none", "200|-|-", "0|-|-" }
	};
	Server *s = server_new();
	g_autofree gchar *url = g_strdup_printf("http://127.0.0.1:%u/", s->port);
	guint i;

	s->status = 200;
	s->reply_bytes = 8;
	axis_test_plugins_put(fx, "test-plain");
	axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_enable(fx, "test-plain"), ==, AXIS_PLUGIN_ACTIVE);
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *good = NULL;
		g_autofree gchar *bad = NULL;

		axis_test_plugins_set(fx, "test-plain", "do", cases[i].what);
		axis_test_plugins_set(fx, "test-plain", "argument", url);
		g_assert_true(axis_plugin_manager_test(fx->manager, "test-plain", "download.finished", &good, NULL));
		g_assert_cmpstr(good, ==, cases[i].good);
		axis_test_plugins_set(fx, "test-plain", "argument", "ftp://example.com/");
		g_assert_true(axis_plugin_manager_test(fx->manager, "test-plain", "download.finished", &bad, NULL));
		g_assert_true(g_str_has_prefix(bad, cases[i].bad));
	}
	server_free(s);
}

/* What a name from outside makes of Axis's own message: one line, and neither a
 * link nor a heading. */
static void
test_webhook_one_line(Fixture *fx, gconstpointer data)
{
	Server *s = webhook_on(fx, data);
	g_autofree gchar *body = NULL;
	g_autofree gchar *text = NULL;

	emit(fx, "download.finished", "download:1", "{\"title\": \"[Click](https://evil.example) **b**\\n# big\\u202e\\u2028x\"}");
	(void)axis_test_plugins_deliver(fx);
	g_mutex_lock(&s->lock);
	body = g_strdup(s->body);
	g_mutex_unlock(&s->lock);
	if (strcmp(data, "Discord") == 0) {
		g_autoptr(JsonNode) node = json_from_string(body, NULL);

		text = g_strdup(json_object_get_string_member(json_node_get_object(node), "content"));
		g_assert_nonnull(strstr(text, "\\[Click\\]"));
		g_assert_nonnull(strstr(text, "\\*\\*b"));
	} else {
		text = g_strdup(body);
	}
	g_assert_nonnull(strstr(text, "Click"));
	g_assert_null(strchr(text, '\n'));
	g_assert_null(strstr(text, "\xe2\x80\xae"));
	g_assert_null(strstr(text, "\xe2\x80\xa8"));
	server_free(s);
}

/* The host of the address is a part of the secret; a header that cannot be one
 * is told, and nothing is sent without it. */
static void
test_webhook_host_and_header(Fixture *fx, gconstpointer data)
{
	static const gchar *const bad[] = { "X Key", "X:Key", "X\tKey" };
	Server *s = webhook_on(fx, "ntfy");
	g_autofree gchar *all = NULL;
	guint i;

	axis_test_plugins_set(fx, "webhook", "token", "secret");
	for (i = 0; i < 2; i++) {
		g_autofree gchar *said = NULL;

		axis_test_plugins_set(fx, "webhook", "header", bad[i]);
		g_assert_true(axis_plugin_manager_test(fx->manager, "webhook", "download.finished", &said, NULL));
		g_assert_nonnull(strstr(said, "header"));
	}
	axis_test_plugins_set(fx, "webhook", "header", "");
	axis_test_plugins_set(fx, "webhook", "token", "caf\xc3\xa9");
	{
		g_autofree gchar *said = NULL;

		g_assert_true(axis_plugin_manager_test(fx->manager, "webhook", "download.finished", &said, NULL));
		g_assert_nonnull(strstr(said, "value"));
	}
	g_assert_cmpuint(s->requests, ==, 0);
	server_free(s);
	axis_test_plugins_set(fx, "webhook", "token", "x");
	axis_test_plugins_set(fx, "webhook", "url", "http://hunter9secret.invalid/a/b");
	emit(fx, "download.finished", "download:1", "{}");
	(void)axis_test_plugins_deliver(fx);
	all = one(fx, "SELECT string_agg(result_text, ' ') FROM plugin_delivery");
	g_assert_cmpuint(strlen(all), >, 0);
	g_assert_null(strstr(all, "hunter9secret"));
}

static void
test_webhook_addresses(Fixture *fx, gconstpointer data)
{
	static const gchar *const bad[] = { "ftp://example.com/", "file:///etc/passwd", "javascript:x", "example.com" };
	static const gchar *const refused[] = { "http://user:password@127.0.0.1:1/", "http://", "http://127.0.0.1:99999/" };
	guint i;

	on(fx, "webhook");
	for (i = 0; i < G_N_ELEMENTS(bad); i++) {
		axis_test_plugins_set(fx, "webhook", "url", bad[i]);
		g_assert_cmpint(axis_test_plugins_state(fx, "webhook"), ==, AXIS_PLUGIN_NOT_STARTED);
	}
	for (i = 0; i < G_N_ELEMENTS(refused); i++) {
		g_autofree gchar *text = NULL;

		axis_test_plugins_set(fx, "webhook", "url", refused[i]);
		g_assert_cmpint(axis_test_plugins_state(fx, "webhook"), ==, AXIS_PLUGIN_ACTIVE);
		g_assert_true(axis_plugin_manager_test(fx->manager, "webhook", "download.finished", &text, NULL));
		g_assert_null(strstr(text, "password@"));
	}
}

/* The outbound binding holds for what a plugin sends. */
static void
test_webhook_bound(Fixture *fx, gconstpointer data)
{
	AxisOutboundTarget target;
	g_autofree gchar *text = NULL;

	on(fx, "webhook");
	axis_test_plugins_set(fx, "webhook", "url", "http://198.51.100.1/");
	axis_test_plugins_set(fx, "webhook", "timeout", "5");
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "outbound*");
	g_assert_true(axis_outbound_target_parse("axis-none0", &target, NULL));
	axis_outbound_configure(&target, AXIS_OUTBOUND_SCOPE_ALL);
	g_assert_true(axis_plugin_manager_test(fx->manager, "webhook", "download.finished", &text, NULL));
	if (strstr(text, "axis-none0") == NULL)
		g_error("expected the binding to refuse it: %s", text);
	g_assert_true(axis_outbound_target_parse("", &target, NULL));
	axis_outbound_configure(&target, AXIS_OUTBOUND_SCOPE_INTERNET);
}

/* ── Webhook: five destinations ─────────────────────────────────── */

static guint
requests_of(Server *s)
{
	guint n;

	g_mutex_lock(&s->lock);
	n = s->requests;
	g_mutex_unlock(&s->lock);
	return n;
}

static gchar *
body_of(Server *s)
{
	gchar *body;

	g_mutex_lock(&s->lock);
	body = g_strdup(s->body);
	g_mutex_unlock(&s->lock);
	return body;
}

/* Destination @n's setting @base. */
static void
set_of(Fixture *fx, guint n, const gchar *base, const gchar *value)
{
	g_autofree gchar *key = n == 1 ? g_strdup(base) : g_strdup_printf("%s_%u", base, n);

	axis_test_plugins_set(fx, "webhook", key, value);
}

/* Destination @n sends @chosen to @s, as @kind. */
static void
destination(Fixture *fx, guint n, Server *s, const gchar *kind, const gchar *chosen)
{
	g_autofree gchar *url = g_strdup_printf("http://127.0.0.1:%u/hook/hunter2?k=v", s->port);

	set_of(fx, n, "url", url);
	set_of(fx, n, "kind", kind);
	set_of(fx, n, "events", chosen);
}

static void
webhook_ready(Fixture *fx)
{
	on(fx, "webhook");
	axis_test_plugins_set(fx, "webhook", "timeout", "2");
}

static gchar *
last_reason(Fixture *fx)
{
	return one(fx, "SELECT result_text FROM plugin_delivery ORDER BY id DESC LIMIT 1");
}

static gchar *
last_state(Fixture *fx)
{
	return one(fx, "SELECT state FROM plugin_delivery ORDER BY id DESC LIMIT 1");
}

static gchar *
settled_of_last(Fixture *fx)
{
	return one(fx, "SELECT coalesce((SELECT value FROM plugin_data WHERE plugin_id = 'webhook' AND key = 'tmp:settled:'"
		" || (SELECT max(id) FROM plugin_event)), '')");
}

/* Every delivery that waits is due now: the back-off is not waited out. */
static void
due_now(Fixture *fx)
{
	axis_test_db_exec(fx->db, "UPDATE plugin_delivery SET run_at = now() WHERE state = 'waiting'");
}

static void
assert_has(const gchar *text, const gchar *part)
{
	if (strstr(text, part) == NULL)
		g_error("expected \"%s\" in \"%s\"", part, text);
}

/* Today's keys alone, as an installation of before has them: its one address,
 * its token and its three events, and nothing else. */
static void
test_webhook_settings_of_before(Fixture *fx, gconstpointer data)
{
	Server *s = webhook_on(fx, "ntfy");
	g_autofree gchar *subscribed = NULL;
	g_autofree gchar *states = NULL;
	g_autofree gchar *kept = NULL;
	g_autofree gchar *answer = NULL;
	g_autofree gchar *auth = NULL;
	g_autofree gchar *reason = NULL;

	axis_test_plugins_set(fx, "webhook", "token", "Bearer hunter4");
	axis_test_plugins_set(fx, "webhook", "events", "download.finished\ndownload.failed\nimport.finished");
	subscribed = one(fx, "SELECT string_agg(event, ' ' ORDER BY event) FROM plugin_subscription WHERE plugin_id = 'webhook'");
	g_assert_cmpstr(subscribed, ==, "download.failed download.finished import.finished");
	emit(fx, "download.finished", "download:1", "{\"title\": \"The Lantern Keepers\"}");
	emit(fx, "download.failed", "download:2", "{}");
	emit(fx, "import.finished", "import:3", "{}");
	emit(fx, "title.added", "title:4", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(s), ==, 3);
	g_mutex_lock(&s->lock);
	auth = g_strdup(s->auth);
	g_mutex_unlock(&s->lock);
	g_assert_cmpstr(auth, ==, "Bearer hunter4");
	states =one(fx, "SELECT string_agg(state, ',') FROM plugin_delivery");
	g_assert_cmpstr(states, ==, "done,done,done");
	/* No list is kept for one destination, and what it answered is. */
	kept = one(fx, "SELECT count(*) FROM plugin_data WHERE plugin_id = 'webhook' AND key LIKE 'tmp:%'");
	g_assert_cmpstr(kept, ==, "0");
	answer = axis_test_plugins_data(fx, "webhook", "answer:1");
	assert_has(answer, "\"text\": \"The server answered 204.\"");
	reason = last_reason(fx);
	g_assert_cmpstr(reason, ==, "Destination 1: The server answered 204.");
	/* A test goes to it, as before. */
	g_free(reason);
	g_assert_true(axis_plugin_manager_test(fx->manager, "webhook", "download.finished", &reason, NULL));
	g_assert_cmpuint(requests_of(s), ==, 4);
	server_free(s);
}

/* The first takes it, the second does not answer: only the second is sent it
 * again. */
static void
test_webhook_one_of_two_down(Fixture *fx, gconstpointer data)
{
	Server *a = server_new();
	Server *b = server_new();
	g_autofree gchar *list = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *state = NULL;

	/* Two seconds each, and the second's server slower than that: the first
	 * has room on a loaded machine too. */
	webhook_ready(fx);
	destination(fx, 1, a, "JSON", "download.failed");
	destination(fx, 2, b, "ntfy", "download.failed");
	set_of(fx, 2, "name", "Phone");
	a->status = 200;
	b->delay_ms = 3000;
	emit(fx, "download.failed", "download:1", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(a), ==, 1);
	g_assert_cmpuint(requests_of(b), ==, 1);
	state = last_state(fx);
	g_assert_cmpstr(state, ==, "waiting");
	list = settled_of_last(fx);
	g_assert_cmpstr(list, ==, "1");
	reason = last_reason(fx);
	assert_has(reason, "Destination 1: The server answered 200.");
	assert_has(reason, "Phone: ");
	b->delay_ms = 0;
	b->status = 200;
	/* Its server is done with the first request before the second comes. */
	while (g_atomic_int_get(&b->answered) < 1)
		g_usleep(10000);
	due_now(fx);
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(a), ==, 1);
	g_assert_cmpuint(requests_of(b), ==, 2);
	g_free(state);
	state = last_state(fx);
	g_assert_cmpstr(state, ==, "done");
	g_free(reason);
	reason = last_reason(fx);
	g_assert_cmpstr(reason, ==, "Destination 1: Done at an earlier attempt. Phone: The server answered 200.");
	/* Removed once every destination is done with it. */
	g_free(list);
	list = one(fx, "SELECT count(*) FROM plugin_data WHERE plugin_id = 'webhook' AND key LIKE 'tmp:%'");
	g_assert_cmpstr(list, ==, "0");
	server_free(a);
	server_free(b);
}

/* 404 from the first is final: the event is not tried again, and the reason
 * says the first gave it up. */
static void
test_webhook_will_not_change(Fixture *fx, gconstpointer data)
{
	Server *a = server_new();
	Server *b = server_new();
	g_autofree gchar *reason = NULL;
	g_autofree gchar *state = NULL;
	g_autofree gchar *kept = NULL;

	webhook_ready(fx);
	destination(fx, 1, a, "Discord", "import.finished");
	destination(fx, 2, b, "Gotify", "import.finished");
	set_of(fx, 1, "name", "Chat");
	a->status = 404;
	b->status = 200;
	emit(fx, "import.finished", "import:1", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(a), ==, 1);
	g_assert_cmpuint(requests_of(b), ==, 1);
	state = last_state(fx);
	g_assert_cmpstr(state, ==, "done");
	reason = last_reason(fx);
	g_assert_cmpstr(reason, ==, "Chat: The server answered 404, given up. Destination 2: The server answered 200.");
	kept = one(fx, "SELECT count(*) FROM plugin_data WHERE plugin_id = 'webhook' AND key LIKE 'tmp:%'");
	g_assert_cmpstr(kept, ==, "0");
	server_free(a);
	server_free(b);
}

/* A destination is sent the events it names alone; the plugin is told the
 * events of all of them. */
static void
test_webhook_own_events(Fixture *fx, gconstpointer data)
{
	Server *a = server_new();
	Server *b = server_new();
	g_autofree gchar *subscribed = NULL;

	webhook_ready(fx);
	destination(fx, 1, a, "JSON", "download.failed");
	destination(fx, 3, b, "JSON", "import.finished");
	subscribed = one(fx, "SELECT string_agg(event, ' ' ORDER BY event) FROM plugin_subscription WHERE plugin_id = 'webhook'");
	g_assert_cmpstr(subscribed, ==, "download.failed import.finished");
	emit(fx, "download.failed", "download:1", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(a), ==, 1);
	g_assert_cmpuint(requests_of(b), ==, 0);
	emit(fx, "import.finished", "import:2", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(a), ==, 1);
	g_assert_cmpuint(requests_of(b), ==, 1);
	/* One that is not in use is sent nothing, whatever it names. */
	set_of(fx, 2, "events", "download.failed");
	emit(fx, "download.failed", "download:3", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(a), ==, 2);
	g_assert_cmpuint(requests_of(b), ==, 1);
	server_free(a);
	server_free(b);
}

/* A test to the second goes to the second alone, and is kept as what it last
 * answered. */
static void
test_webhook_test_to_one(Fixture *fx, gconstpointer data)
{
	Server *a = server_new();
	Server *b = server_new();
	g_autofree gchar *text = NULL;
	g_autofree gchar *answer = NULL;
	g_autofree gchar *first = NULL;
	g_autofree gchar *kept = NULL;
	g_autofree gchar *body = NULL;
	g_autoptr(JsonNode) node = NULL;
	JsonObject *object;
	gint64 before = g_get_real_time() / G_USEC_PER_SEC;
	const AxisPluginEventInfo *all;
	guint n;
	guint i;

	/* The field comes from Axis's own page alone: no event has it. */
	all = axis_plugin_catalogue_events(&n);
	for (i = 0; i < n; i++) {
		g_auto(GStrv) fields = g_strsplit(all[i].fields, " ", -1);

		g_assert_false(g_strv_contains((const gchar *const *)fields, "destination"));
	}
	webhook_ready(fx);
	destination(fx, 1, a, "ntfy", "");
	destination(fx, 2, b, "ntfy", "");
	g_assert_true(axis_plugin_manager_test_to(fx->manager, "webhook", "attention.raised", "2", NULL, &text, NULL));
	g_assert_cmpuint(requests_of(a), ==, 0);
	g_assert_cmpuint(requests_of(b), ==, 1);
	g_assert_cmpstr(text, ==, "Destination 2: The server answered 204.");
	body = body_of(b);
	g_assert_cmpstr(body, ==, "Test: Not working: The disk Example disk has been offline for 10 minutes. The directory is"
		" no longer a mount point: the disk is not mounted.");
	answer = axis_test_plugins_data(fx, "webhook", "answer:2");
	node = json_from_string(answer, NULL);
	g_assert_nonnull(node);
	object = json_node_get_object(node);
	g_assert_cmpint(json_object_get_int_member(object, "time"), >=, before);
	g_assert_cmpint(json_object_get_int_member(object, "time"), <=, g_get_real_time() / G_USEC_PER_SEC);
	g_assert_cmpstr(json_object_get_string_member(object, "event"), ==, "attention.raised");
	g_assert_true(json_object_get_boolean_member(object, "test"));
	g_assert_cmpstr(json_object_get_string_member(object, "text"), ==, "The server answered 204.");
	first = axis_test_plugins_data(fx, "webhook", "answer:1");
	g_assert_cmpstr(first, ==, "");
	/* A test keeps no list. */
	kept = one(fx, "SELECT count(*) FROM plugin_data WHERE plugin_id = 'webhook' AND key LIKE 'tmp:%'");
	g_assert_cmpstr(kept, ==, "0");
	/* One that is not in use, or not there, is sent nothing. */
	g_free(text);
	g_assert_true(axis_plugin_manager_test_to(fx->manager, "webhook", "attention.raised", "3", NULL, &text, NULL));
	g_assert_cmpstr(text, ==, "Destination 3 has no address.");
	g_free(text);
	g_assert_true(axis_plugin_manager_test_to(fx->manager, "webhook", "attention.raised", "6", NULL, &text, NULL));
	g_assert_cmpstr(text, ==, "There is no destination 6.");
	g_assert_cmpuint(requests_of(a) + requests_of(b), ==, 1);
	/* The plugin's own Test button: every one in use. */
	g_free(text);
	b->status = 401;
	g_assert_true(axis_plugin_manager_test(fx->manager, "webhook", "download.finished", &text, NULL));
	g_assert_cmpstr(text, ==, "Destination 1: The server answered 204. Destination 2: The server answered 401: the token"
		" was refused.");
	g_assert_cmpuint(requests_of(a), ==, 1);
	g_assert_cmpuint(requests_of(b), ==, 2);
	server_free(a);
	server_free(b);
}

/* The page's off:N, written as the page writes it. */
static void
switch_off(Fixture *fx, guint n)
{
	g_autofree gchar *sql = g_strdup_printf("INSERT INTO plugin_data (plugin_id, key, value) VALUES ('webhook', 'off:%u',"
		" '{\"time\": 1964995200, \"by\": \"root\"}') ON CONFLICT (plugin_id, key) DO NOTHING", n);

	axis_test_db_exec(fx->db, sql);
}

static void
switch_on(Fixture *fx, guint n)
{
	g_autofree gchar *sql = g_strdup_printf("DELETE FROM plugin_data WHERE plugin_id = 'webhook' AND key = 'off:%u'", n);

	axis_test_db_exec(fx->db, sql);
}

/* Spec (plugins): A destination that is switched off is sent nothing and has
 * nothing held for it, and the others are sent as ever; switched on, it gets
 * what happens from then on and not what happened in between. */
static void
test_webhook_switched_off(Fixture *fx, gconstpointer data)
{
	Server *a = server_new();
	Server *b = server_new();
	g_autofree gchar *state = NULL;
	g_autofree gchar *kept = NULL;

	webhook_ready(fx);
	destination(fx, 1, a, "JSON", "download.failed");
	destination(fx, 2, b, "JSON", "download.failed");
	switch_off(fx, 1);
	emit(fx, "download.failed", "download:1", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(a), ==, 0);
	g_assert_cmpuint(requests_of(b), ==, 1);
	/* Done with it, as with a destination that is not there. */
	state = last_state(fx);
	g_assert_cmpstr(state, ==, "done");
	kept = one(fx, "SELECT count(*) FROM plugin_data WHERE plugin_id = 'webhook' AND key LIKE 'tmp:%'");
	g_assert_cmpstr(kept, ==, "0");
	/* Switched on: from then on. */
	switch_on(fx, 1);
	g_assert_cmpuint(requests_of(a), ==, 0);
	emit(fx, "download.failed", "download:2", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(a), ==, 1);
	g_assert_cmpuint(requests_of(b), ==, 2);
	/* Off again: the next is not sent, and the one before stays sent. */
	switch_off(fx, 1);
	emit(fx, "download.failed", "download:3", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(a), ==, 1);
	g_assert_cmpuint(requests_of(b), ==, 3);
	server_free(a);
	server_free(b);
}

/* Spec (plugins): A test that names a destination that is off is sent, and
 * says that it is off; a test to every destination leaves it out and says so. */
static void
test_webhook_switched_off_test(Fixture *fx, gconstpointer data)
{
	Server *a = server_new();
	Server *b = server_new();
	g_autofree gchar *text = NULL;
	g_autofree gchar *all = NULL;
	g_autofree gchar *none = NULL;

	webhook_ready(fx);
	destination(fx, 1, a, "JSON", "download.failed");
	destination(fx, 2, b, "JSON", "download.failed");
	set_of(fx, 1, "name", "Chat");
	switch_off(fx, 1);
	g_assert_true(axis_plugin_manager_test_to(fx->manager, "webhook", "attention.raised", "1", NULL, &text, NULL));
	g_assert_cmpuint(requests_of(a), ==, 1);
	assert_has(text, "Chat: The server answered 204. This destination is off, so only this test was sent.");
	g_assert_true(axis_plugin_manager_test(fx->manager, "webhook", "download.finished", &all, NULL));
	g_assert_cmpuint(requests_of(a), ==, 1);
	g_assert_cmpuint(requests_of(b), ==, 1);
	g_assert_cmpstr(all, ==, "Chat: Off, so no test was sent. Destination 2: The server answered 204.");
	switch_off(fx, 2);
	g_assert_true(axis_plugin_manager_test(fx->manager, "webhook", "download.finished", &none, NULL));
	g_assert_cmpuint(requests_of(a) + requests_of(b), ==, 2);
	g_assert_cmpstr(none, ==, "Chat: Off, so no test was sent. Destination 2: Off, so no test was sent.");
	server_free(a);
	server_free(b);
}

/* A destination in use that cannot be used keeps the plugin from starting, and
 * the reason names it. */
static void
test_webhook_wrong_destination(Fixture *fx, gconstpointer data)
{
	Server *a = server_new();
	g_autofree gchar *text = NULL;

	webhook_ready(fx);
	destination(fx, 1, a, "ntfy", "download.failed");
	set_of(fx, 3, "url", "ntfy.example.com/axis");
	g_assert_cmpint(axis_test_plugins_state(fx, "webhook"), ==, AXIS_PLUGIN_NOT_STARTED);
	text = axis_test_plugins_text(fx, "webhook");
	assert_has(text, "Destination 3: The address must begin with https:// or http://.");
	set_of(fx, 3, "name", "Phone");
	g_free(text);
	text = axis_test_plugins_text(fx, "webhook");
	assert_has(text, "Phone: ");
	set_of(fx, 3, "url", "https://ntfy.example.com/axis");
	g_assert_cmpint(axis_test_plugins_state(fx, "webhook"), ==, AXIS_PLUGIN_ACTIVE);
	/* The address for links: empty, or a web address. */
	axis_test_plugins_set(fx, "webhook", "axis_address", "axis.example.com");
	g_assert_cmpint(axis_test_plugins_state(fx, "webhook"), ==, AXIS_PLUGIN_NOT_STARTED);
	g_free(text);
	text = axis_test_plugins_text(fx, "webhook");
	assert_has(text, "address of this Axis");
	axis_test_plugins_set(fx, "webhook", "axis_address", "https://axis.example.com/");
	g_assert_cmpint(axis_test_plugins_state(fx, "webhook"), ==, AXIS_PLUGIN_ACTIVE);
	g_assert_cmpuint(requests_of(a), ==, 0);
	server_free(a);
}

#define NOTICE "{\"notice\": \"volume.offline\", \"subject\": \"3\", \"text\": \"The disk Attic_2 has been offline for 10" \
	" minutes.\", \"link\": \"/storage/volumes/3\", \"count\": \"1\", \"since\": \"1964994600\", \"state\": \"%s\"," \
	" \"old_state\": \"%s\"}"

static gchar *
content_of(Server *s)
{
	g_autofree gchar *body = body_of(s);
	g_autoptr(JsonNode) node = json_from_string(body, NULL);

	g_assert_nonnull(node);
	return g_strdup(json_object_get_string_member(json_node_get_object(node), "content"));
}

/* A notice on Discord: the level, the sentence and the link; and its end. */
static void
test_webhook_notice_on_discord(Fixture *fx, gconstpointer data)
{
	Server *s = server_new();
	g_autofree gchar *raised = g_strdup_printf(NOTICE, "not-working", "");
	g_autofree gchar *ended = g_strdup_printf(NOTICE, "ended", "not-working");
	g_autofree gchar *content = NULL;

	webhook_ready(fx);
	destination(fx, 1, s, "Discord", "attention.raised\nattention.ended");
	axis_test_plugins_set(fx, "webhook", "axis_address", "https://axis.example.com");
	emit(fx, "attention.raised", "attention:volume.offline/3", raised);
	(void)axis_test_plugins_deliver(fx);
	content = content_of(s);
	/* The sentence's Markdown is escaped, and the link is not. */
	g_assert_cmpstr(content, ==, "Not working: The disk Attic\\_2 has been offline for 10 minutes."
		" https://axis.example.com/storage/volumes/3");
	g_free(content);
	emit(fx, "attention.ended", "attention:volume.offline/3", ended);
	(void)axis_test_plugins_deliver(fx);
	content = content_of(s);
	g_assert_cmpstr(content, ==, "No longer needs attention: The disk Attic\\_2 has been offline for 10 minutes."
		" https://axis.example.com/storage/volumes/3");
	/* An address that ends with a slash; and none, no link. */
	axis_test_plugins_set(fx, "webhook", "axis_address", "https://axis.example.com/");
	emit(fx, "attention.raised", "attention:volume.offline/3", raised);
	(void)axis_test_plugins_deliver(fx);
	g_free(content);
	content = content_of(s);
	assert_has(content, " https://axis.example.com/storage/volumes/3");
	axis_test_plugins_set(fx, "webhook", "axis_address", "");
	emit(fx, "attention.raised", "attention:volume.offline/3", raised);
	(void)axis_test_plugins_deliver(fx);
	g_free(content);
	content = content_of(s);
	g_assert_cmpstr(content, ==, "Not working: The disk Attic\\_2 has been offline for 10 minutes.");
	/* ntfy and Gotify: the same line, the link after it. */
	axis_test_plugins_set(fx, "webhook", "axis_address", "http://axis.example.com:8080");
	set_of(fx, 1, "kind", "ntfy");
	emit(fx, "attention.ended", "attention:volume.offline/3", ended);
	(void)axis_test_plugins_deliver(fx);
	g_free(content);
	content = body_of(s);
	g_assert_cmpstr(content, ==, "No longer needs attention: The disk Attic_2 has been offline for 10 minutes."
		" http://axis.example.com:8080/storage/volumes/3");
	/* Each level in its words. */
	{
		static const gchar *const levels[][2] = {
			{ "waiting-for-you", "Waiting for you: " }, { "worth-a-look", "Worth a look: " },
			{ "", "Needs attention: " }
		};
		guint i;

		for (i = 0; i < G_N_ELEMENTS(levels); i++) {
			g_autofree gchar *fields = g_strdup_printf(NOTICE, levels[i][0], "");

			emit(fx, "attention.raised", "attention:volume.offline/3", fields);
			(void)axis_test_plugins_deliver(fx);
			g_free(content);
			content = body_of(s);
			g_assert_true(g_str_has_prefix(content, levels[i][1]));
		}
	}
	g_assert_cmpuint(requests_of(s), ==, 8);
	server_free(s);
}

/* An event given up keeps its list, and "Deliver again" sends it to the
 * destinations that are not done with it alone. */
static void
test_webhook_given_up_keeps_list(Fixture *fx, gconstpointer data)
{
	Server *a = server_new();
	Server *b = server_new();
	g_autofree gchar *list = NULL;
	g_autofree gchar *state = NULL;
	guint i;

	webhook_ready(fx);
	destination(fx, 1, a, "JSON", "download.failed");
	destination(fx, 2, b, "JSON", "download.failed");
	a->status = 200;
	b->status = 503;
	emit(fx, "download.failed", "download:1", "{}");
	for (i = 0; i < AXIS_PLUGIN_ATTEMPTS; i++) {
		due_now(fx);
		(void)axis_test_plugins_deliver(fx);
	}
	state = last_state(fx);
	g_assert_cmpstr(state, ==, "parked");
	g_assert_cmpuint(requests_of(a), ==, 1);
	g_assert_cmpuint(requests_of(b), ==, AXIS_PLUGIN_ATTEMPTS);
	list = settled_of_last(fx);
	g_assert_cmpstr(list, ==, "1");
	/* What the plugin's page does for "Deliver again". */
	axis_test_db_exec(fx->db, "UPDATE plugin_delivery SET state = 'waiting', attempts = 0, finished_at = NULL,"
		" run_at = now() WHERE state = 'parked'");
	b->status = 200;
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(a), ==, 1);
	g_assert_cmpuint(requests_of(b), ==, AXIS_PLUGIN_ATTEMPTS + 1);
	g_free(state);
	state = last_state(fx);
	g_assert_cmpstr(state, ==, "done");
	g_free(list);
	list = settled_of_last(fx);
	g_assert_cmpstr(list, ==, "");
	server_free(a);
	server_free(b);
}

/* The first gives an event up (404), the second does not answer.  Axis's own
 * retries do not send it to the first again, and say so; Deliver again, after
 * its address was corrected, does, and never to one that took it. */
static void
test_webhook_given_up_then_again(Fixture *fx, gconstpointer data)
{
	Server *a = server_new();
	Server *b = server_new();
	g_autofree gchar *list = NULL;
	g_autofree gchar *state = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *id = NULL;
	g_autofree gchar *sql = NULL;
	guint i;

	webhook_ready(fx);
	destination(fx, 1, a, "ntfy", "download.failed");
	destination(fx, 2, b, "JSON", "download.failed");
	set_of(fx, 1, "name", "Phone");
	a->status = 404;
	b->status = 503;
	emit(fx, "download.failed", "download:1", "{}");
	(void)axis_test_plugins_deliver(fx);
	reason = last_reason(fx);
	g_assert_cmpstr(reason, ==, "Phone: The server answered 404, given up. Destination 2: The server answered 503.");
	list = settled_of_last(fx);
	g_assert_cmpstr(list, ==, "1:404");
	for (i = 1; i < AXIS_PLUGIN_ATTEMPTS; i++) {
		due_now(fx);
		(void)axis_test_plugins_deliver(fx);
	}
	state = last_state(fx);
	g_assert_cmpstr(state, ==, "parked");
	g_assert_cmpuint(requests_of(a), ==, 1);
	g_assert_cmpuint(requests_of(b), ==, AXIS_PLUGIN_ATTEMPTS);
	g_free(reason);
	reason = last_reason(fx);
	g_assert_cmpstr(reason, ==, "Phone: Given up at an earlier attempt, when the server answered 404. Destination 2: The"
		" server answered 503.");
	/* The address corrected, and Deliver again: the first is sent it, and
	 * takes it; the second still does not. */
	a->status = 200;
	axis_test_db_exec(fx->db, "UPDATE plugin_delivery SET state = 'waiting', attempts = 0, finished_at = NULL,"
		" run_at = now() WHERE state = 'parked'");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(a), ==, 2);
	g_assert_cmpuint(requests_of(b), ==, AXIS_PLUGIN_ATTEMPTS + 1);
	g_free(reason);
	reason = last_reason(fx);
	g_assert_cmpstr(reason, ==, "Phone: The server answered 200. Destination 2: The server answered 503.");
	g_free(list);
	list = settled_of_last(fx);
	g_assert_cmpstr(list, ==, "1");
	b->status = 200;
	due_now(fx);
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(a), ==, 2);
	g_assert_cmpuint(requests_of(b), ==, AXIS_PLUGIN_ATTEMPTS + 2);
	g_free(state);
	state = last_state(fx);
	g_assert_cmpstr(state, ==, "done");
	g_free(reason);
	reason = last_reason(fx);
	g_assert_cmpstr(reason, ==, "Phone: Done at an earlier attempt. Destination 2: The server answered 200.");
	/* A list is read strictly: of this one, only " 2 " (a number alone, as
	 * the first version wrote, is one that took it) is read; the first is
	 * sent the event again. */
	a->status = 503;
	b->status = 503;
	emit(fx, "download.failed", "download:2", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(a), ==, 3);
	g_assert_cmpuint(requests_of(b), ==, AXIS_PLUGIN_ATTEMPTS + 3);
	id = one(fx, "SELECT max(id) FROM plugin_event");
	sql = g_strdup_printf("INSERT INTO plugin_data (plugin_id, key, value) VALUES ('webhook', 'tmp:settled:%s',"
		" '1:404x, 2 ,1:4o4,6,:404,1:,1:99') ON CONFLICT (plugin_id, key) DO UPDATE SET value = excluded.value", id);
	axis_test_db_exec(fx->db, sql);
	due_now(fx);
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(a), ==, 4);
	g_assert_cmpuint(requests_of(b), ==, AXIS_PLUGIN_ATTEMPTS + 3);
	g_free(reason);
	reason = last_reason(fx);
	g_assert_cmpstr(reason, ==, "Phone: The server answered 503. Destination 2: Done at an earlier attempt.");
	server_free(a);
	server_free(b);
}

/* "Address of this Axis, for links": a link that every reader of a notice sees
 * holds no user name or password, and breaks on nothing. */
static void
test_webhook_address_for_links(Fixture *fx, gconstpointer data)
{
	static const gchar *const refused[][2] = {
		{ "https://admin:hunter7@axis.example.com", "must not hold a user name or a password" },
		{ "https://x@evil.example", "must not hold a user name or a password" },
		{ "https://axis.example.com?x=", "must not have a ? or a #" },
		{ "https://axis.example.com/#", "must not have a ? or a #" },
		{ "https://axis.example.com/[x](https://evil.example)", "may have only letters, digits, -, ., _, ~ and /" },
		{ "https://axis.example.com/a%20b", "may have only letters, digits, -, ., _, ~ and /" },
		{ "https://axis.example.com/||spoiler||", "may have only letters, digits, -, ., _, ~ and /" },
		{ "https://axis.example.com/`x`", "may have only letters, digits, -, ., _, ~ and /" },
		/* A ".." step does not take what it steps over out of the check. */
		{ "https://axis.example.com/[x](evil)/../axis", "may have only letters, digits, -, ., _, ~ and /" },
		{ "https://axis.example.com/@room/..", "may have only letters, digits, -, ., _, ~ and /" },
		{ "https://ax%41is.example.com", "must name a host" },
		{ "http://----%3A/", "must name a host" },
		{ "http://", "must name a host" },
		{ "https://axis.example.com:0/", "must have a port from 1 to 65535" },
		{ "https://axis.example.com:99999", "must begin with https:// or http://" },
		{ "ftp://axis.example.com", "must begin with https:// or http://" },
		{ "axis.example.com", "must begin with https:// or http://" },
	};
	static const gchar *const taken[] = {
		"https://axis.example.com", "http://axis.example.com:8080/", "https://example.com/media-server/axis_2~",
		"http://[2001:db8::5]:8080", "http://192.0.2.10:8080"
	};
	Server *s = server_new();
	guint i;

	webhook_ready(fx);
	destination(fx, 1, s, "ntfy", "attention.raised");
	for (i = 0; i < G_N_ELEMENTS(refused); i++) {
		g_autofree gchar *text = NULL;
		g_autofree gchar *expected = g_strdup_printf("The address of this Axis, for links, %s", refused[i][1]);

		axis_test_plugins_set(fx, "webhook", "axis_address", refused[i][0]);
		if (axis_test_plugins_state(fx, "webhook") != AXIS_PLUGIN_NOT_STARTED)
			g_error("expected %s to keep the plugin from starting", refused[i][0]);
		text = axis_test_plugins_text(fx, "webhook");
		assert_has(text, expected);
		/* What was typed is not repeated. */
		g_assert_null(strstr(text, "hunter7"));
	}
	for (i = 0; i < G_N_ELEMENTS(taken); i++) {
		axis_test_plugins_set(fx, "webhook", "axis_address", taken[i]);
		if (axis_test_plugins_state(fx, "webhook") != AXIS_PLUGIN_ACTIVE)
			g_error("expected %s to be taken", taken[i]);
	}
	g_assert_cmpuint(requests_of(s), ==, 0);
	server_free(s);
}

/* Five destinations: a long part keeps its end when the others are short. */
static void
test_webhook_reason_shares_room(Fixture *fx, gconstpointer data)
{
	/* 60 characters, the most of a name. */
	static const gchar *const name = "The phone in the back room, the one by the window at the end";
	Server *a = server_new();
	Server *b = server_new();
	g_autofree gchar *text = NULL;
	g_autofree gchar *expected = NULL;
	guint n;

	g_assert_cmpuint(strlen(name), ==, 60);
	webhook_ready(fx);
	destination(fx, 1, a, "ntfy", "");
	set_of(fx, 1, "name", name);
	for (n = 2; n <= 5; n++)
		destination(fx, n, b, "ntfy", "");
	a->status = 401;
	g_assert_true(axis_plugin_manager_test(fx->manager, "webhook", "download.finished", &text, NULL));
	expected = g_strdup_printf("%s: The server answered 401: the token was refused. Destination 2: The server answered"
		" 204. Destination 3: The server answered 204. Destination 4: The server answered 204. Destination 5: The server"
		" answered 204.", name);
	g_assert_cmpstr(text, ==, expected);
	server_free(a);
	server_free(b);
}

/* ── Release rules ──────────────────────────────────────────────── */

typedef struct
{
	const gchar *key;
	const gchar *value;
	const gchar *field;
	const gchar *is;
	gboolean     denied;
} RuleCase;

static const RuleCase rule_cases[] = {
	{ "refuse", "cam\nhdts", "release", "A.Film.2031.HDTS.x264", TRUE },
	{ "refuse", "\\bcam\\b", "release", "A.Camera.2031", FALSE },
	{ "refuse", "", "release", "A.Film", FALSE },
	{ "refuse", "\n\n", "release", "A.Film", FALSE },
	{ "require", "2160p\n1080p", "release", "A.Film.720p", TRUE },
	{ "require", "2160p\n1080p", "release", "A.Film.1080P", FALSE },
	{ "require", " \n", "release", "A.Film", FALSE },
	{ "groups", "GRP", "group", "grp", TRUE },
	{ "groups", "GRP", "group", "grp2", FALSE },
	{ "groups", "GRP", "group", "", FALSE },
	{ "indexers", "Indexer one", "indexer", "Indexer one", TRUE },
	{ "indexers", "Indexer one", "indexer", "Indexer two", FALSE },
	{ "max-mb", "10", "size_bytes", "10485760", FALSE },
	{ "max-mb", "10", "size_bytes", "10485761", TRUE },
	{ "max-mb", "0", "size_bytes", "99999999999999", FALSE },
	{ "min-mb", "10", "size_bytes", "10485759", TRUE },
	{ "min-mb", "10", "size_bytes", "", FALSE },
	{ "max-days", "5", "age_days", "6", TRUE },
	{ "max-days", "5", "age_days", "5", FALSE },
	{ "max-days", "5", "age_days", "", FALSE },
	{ "min-seeders", "2", "seeders", "1", TRUE },
	{ "min-seeders", "2", "seeders", "0", TRUE },
	{ "min-seeders", "2", "seeders", "", FALSE }
};

static void
test_rules(Fixture *fx, gconstpointer data)
{
	guint i;

	on(fx, "release-rules");
	for (i = 0; i < G_N_ELEMENTS(rule_cases); i++) {
		const RuleCase *c = &rule_cases[i];
		g_auto(AxisPluginDecision) decision = { 0 };

		axis_test_plugins_set(fx, "release-rules", c->key, c->value);
		axis_plugin_ask("release.judge", &decision, c->field, c->is, NULL);
		if ((decision.verdict == AXIS_PLUGIN_DENY) != c->denied)
			g_error("%s = \"%s\" with %s = \"%s\"", c->key, c->value, c->field, c->is);
		if (c->denied)
			g_assert_cmpuint(strlen(decision.reason), >, 10);
		axis_test_plugins_set(fx, "release-rules", c->key, g_ascii_isdigit(c->value[0]) && strchr(c->key, '-') != NULL ?
			"0" : "");
	}
}

static void
test_rules_prefer(Fixture *fx, gconstpointer data)
{
	g_auto(AxisPluginDecision) decision = { 0 };

	on(fx, "release-rules");
	axis_test_plugins_set(fx, "release-rules", "prefer", "remux");
	axis_plugin_ask("release.judge", &decision, "release", "A.Film.REMUX", NULL);
	g_assert_cmpstr(g_hash_table_lookup(decision.set, "rank"), ==, "1");
	axis_plugin_decision_clear(&decision);
	axis_plugin_ask("release.judge", &decision, "release", "A.Film", NULL);
	g_assert_null(decision.set);
}

static void
test_rules_bad_pattern(Fixture *fx, gconstpointer data)
{
	static const gchar *const bad[] = { "(", "[a", "*", "a{2,1}", "(?<n" };
	g_auto(AxisPluginDecision) decision = { 0 };
	g_autofree gchar *name = g_strnfill(4000, 'a');
	gint64 start;
	guint i;

	on(fx, "release-rules");
	for (i = 0; i < G_N_ELEMENTS(bad); i++) {
		g_autofree gchar *two = g_strdup_printf("fine\n%s", bad[i]);
		g_autofree gchar *text = NULL;

		axis_test_plugins_set(fx, "release-rules", "refuse", two);
		g_assert_cmpint(axis_test_plugins_state(fx, "release-rules"), ==, AXIS_PLUGIN_NOT_STARTED);
		text = axis_test_plugins_text(fx, "release-rules");
		g_assert_nonnull(strstr(text, "line 2"));
	}
	/* One that would take for ever is cut off, and the plugin lives. */
	axis_test_plugins_set(fx, "release-rules", "refuse", "^(a+)+$\n^(a|aa)+$\n(a*)*b");
	start = g_get_monotonic_time();
	axis_plugin_ask("release.judge", &decision, "release", name, NULL);
	g_assert_cmpint(g_get_monotonic_time() - start, <, 2 * G_USEC_PER_SEC);
	g_assert_cmpint(axis_test_plugins_state(fx, "release-rules"), ==, AXIS_PLUGIN_ACTIVE);
	/* Nor can a pattern lift the limit on itself. */
	axis_test_plugins_set(fx, "release-rules", "refuse", "");
	g_assert_true(try_set(fx, "release-rules", "refuse", "(*LIMIT_MATCH=4000000000)(a*)*b"));
	axis_plugin_decision_clear(&decision);
	axis_plugin_ask("release.judge", &decision, "release", name, NULL);
	g_assert_cmpint(axis_test_plugins_state(fx, "release-rules"), ==, AXIS_PLUGIN_ACTIVE);
}

/* ── Quiet hours ────────────────────────────────────────────────── */

typedef struct
{
	const gchar *from;
	const gchar *to;
	const gchar *days;
	const gchar *zone;
	const gchar *now;   /* ISO 8601 with its offset */
	guint        delay; /* 0: not quiet */
} Hours;

static const Hours hours[] = {
	{ "09:00", "17:00", "Every day", "UTC", "2031-03-03T08:59:59Z", 0 },
	{ "09:00", "17:00", "Every day", "UTC", "2031-03-03T09:00:00Z", 28800 },
	{ "09:00", "17:00", "Every day", "UTC", "2031-03-03T16:59:00Z", 60 },
	{ "09:00", "17:00", "Every day", "UTC", "2031-03-03T17:00:00Z", 0 },
	{ "22:00", "06:00", "Every day", "UTC", "2031-03-03T23:00:00Z", 25200 },
	{ "22:00", "06:00", "Every day", "UTC", "2031-03-03T00:00:00Z", 21600 },
	{ "22:00", "06:00", "Every day", "UTC", "2031-03-03T05:59:00Z", 60 },
	{ "22:00", "06:00", "Every day", "UTC", "2031-03-03T06:00:00Z", 0 },
	{ "00:00", "00:00", "Every day", "UTC", "2031-03-03T00:00:00Z", 0 },
	{ "00:00", "23:59", "Every day", "UTC", "2031-03-03T00:00:00Z", 86340 },
	/* 2031-03-03 is a Monday: at 02:00 the hours began on Sunday. */
	{ "22:00", "06:00", "Monday to Friday", "UTC", "2031-03-03T02:00:00Z", 0 },
	{ "22:00", "06:00", "Saturday and Sunday", "UTC", "2031-03-03T02:00:00Z", 14400 },
	{ "22:00", "06:00", "Monday to Friday", "UTC", "2031-03-08T02:00:00Z", 14400 },
	{ "22:00", "06:00", "Monday to Friday", "UTC", "2031-03-08T23:00:00Z", 0 },
	/* Another zone's wall clock. */
	{ "09:00", "17:00", "Every day", "America/New_York", "2031-01-15T14:30:00Z", 27000 },
	{ "09:00", "17:00", "Every day", "America/New_York", "2031-07-15T13:30:00Z", 27000 },
	{ "09:00", "17:00", "Every day", "Asia/Kathmandu", "2031-01-15T03:20:00Z", 28500 },
	/* The clock goes forward in New York on 2031-03-09 at 02:00, and back on
	 * 2031-11-02 at 02:00: the hours stay the wall clock's. */
	{ "01:00", "04:00", "Every day", "America/New_York", "2031-03-09T06:30:00Z", 9000 },
	{ "01:00", "04:00", "Every day", "America/New_York", "2031-03-09T07:30:00Z", 1800 },
	{ "01:00", "04:00", "Every day", "America/New_York", "2031-03-09T08:00:00Z", 0 },
	{ "01:00", "04:00", "Every day", "America/New_York", "2031-11-02T05:30:00Z", 9000 },
	{ "01:00", "04:00", "Every day", "America/New_York", "2031-11-02T06:30:00Z", 9000 },
	{ "01:00", "04:00", "Every day", "America/New_York", "2031-11-02T09:00:00Z", 0 }
};

static void
test_hours(Fixture *fx, gconstpointer data)
{
	guint i;

	on(fx, "quiet-hours");
	for (i = 0; i < G_N_ELEMENTS(hours); i++) {
		const Hours *h = &hours[i];
		g_autoptr(GDateTime) when = g_date_time_new_from_iso8601(h->now, NULL);
		g_autofree gchar *now = g_strdup_printf("%" G_GINT64_FORMAT, g_date_time_to_unix(when));
		const gchar *names[] = { "from", "to", "days", "zone", "now", NULL };
		const gchar *values[] = { h->from, h->to, h->days, h->zone, now, NULL };
		g_auto(AxisPluginDecision) decision = { 0 };

		g_assert_true(axis_plugin_manager_set_settings(fx->manager, "quiet-hours", names, values, NULL));
		g_assert_cmpint(axis_test_plugins_state(fx, "quiet-hours"), ==, AXIS_PLUGIN_ACTIVE);
		axis_plugin_ask("convert.before", &decision, NULL);
		if ((decision.verdict == AXIS_PLUGIN_DELAY) != (h->delay > 0) || (h->delay > 0 && decision.delay_s != h->delay))
			g_error("%s to %s (%s, %s) at %s: %s for %u s, expected %u s", h->from, h->to, h->days, h->zone, h->now,
				decision.verdict == AXIS_PLUGIN_DELAY ? "quiet" : "not quiet", decision.delay_s, h->delay);
	}
}

static void
test_hours_bad(Fixture *fx, gconstpointer data)
{
	static const gchar *const bad[] = { "", "9", "24:00", "12:60", "12:5x", "-1:00", "12:00:00", "noon", " 9:00" };
	guint i;

	on(fx, "quiet-hours");
	for (i = 0; i < G_N_ELEMENTS(bad); i++) {
		axis_test_plugins_set(fx, "quiet-hours", "from", bad[i]);
		if (axis_test_plugins_state(fx, "quiet-hours") != AXIS_PLUGIN_NOT_STARTED && strcmp(bad[i], " 9:00") != 0)
			g_error("\"%s\" was taken for a time", bad[i]);
	}
	axis_test_plugins_set(fx, "quiet-hours", "from", "09:00");
	axis_test_plugins_set(fx, "quiet-hours", "zone", "Nowhere/Town");
	g_assert_cmpint(axis_test_plugins_state(fx, "quiet-hours"), ==, AXIS_PLUGIN_NOT_STARTED);
}

static void
test_hours_what(Fixture *fx, gconstpointer data)
{
	const gchar *names[] = { "from", "to", "zone", "now", NULL };
	const gchar *values[] = { "00:00", "23:59", "UTC", "1930000000", NULL };
	g_auto(AxisPluginDecision) decision = { 0 };

	on(fx, "quiet-hours");
	g_assert_true(axis_plugin_manager_set_settings(fx->manager, "quiet-hours", names, values, NULL));
	axis_plugin_ask("grab.before", &decision, "manual", "false", NULL);
	g_assert_cmpint(decision.verdict, ==, AXIS_PLUGIN_DELAY);
	axis_plugin_decision_clear(&decision);
	axis_plugin_ask("grab.before", &decision, "manual", "true", NULL);
	g_assert_cmpint(decision.verdict, ==, AXIS_PLUGIN_ALLOW);
	axis_plugin_decision_clear(&decision);
	axis_test_plugins_set(fx, "quiet-hours", "grabs", "false");
	axis_plugin_ask("grab.before", &decision, "manual", "false", NULL);
	g_assert_cmpint(decision.verdict, ==, AXIS_PLUGIN_ALLOW);
	axis_plugin_decision_clear(&decision);
	axis_test_plugins_set(fx, "quiet-hours", "conversions", "false");
	axis_plugin_ask("convert.before", &decision, NULL);
	g_assert_cmpint(decision.verdict, ==, AXIS_PLUGIN_ALLOW);
}

/* ── Keep list ──────────────────────────────────────────────────── */

typedef struct
{
	const gchar *key;
	const gchar *value;
	const gchar *path;
	const gchar *title;
	gboolean     kept;
} Keep;

static const Keep keeps[] = {
	{ "paths", "/media/films", "/media/films/a.mkv", "", TRUE },
	{ "paths", "/media/films/", "/media/films/a.mkv", "", TRUE },
	{ "paths", "/media/films", "/media/films", "", TRUE },
	{ "paths", "/media/films", "/media/films-old/a.mkv", "", FALSE },
	{ "paths", "/media/film", "/media/films/a.mkv", "", FALSE },
	{ "paths", "/media/Films", "/media/films/a.mkv", "", FALSE },
	{ "paths", "/", "/media/films/a.mkv", "", TRUE },
	{ "paths", "/other\n/media/films/a.mkv", "/media/films/a.mkv", "", TRUE },
	{ "paths", "/media/films/a.mkv", "/media/films/a.mkv.part", "", FALSE },
	{ "paths", "", "/media/films/a.mkv", "", FALSE },
	{ "paths", "\n\n", "/media/films/a.mkv", "", FALSE },
	{ "paths", "/media/a b", "/media/a b/c.mkv", "", TRUE },
	{ "titles", "lantern keepers", "", "The Lantern Keepers", TRUE },
	{ "titles", "lantern keepers", "/media/The Lantern Keepers (2031)/a.mkv", "", TRUE },
	{ "titles", "lantern keepers", "/media/Harbour Lights/a.mkv", "Harbour Lights", FALSE },
	{ "titles", "\xc3\x89toile", "", "L'\xc3\xa9toile", TRUE },
	{ "titles", "\n", "/a", "b", FALSE }
};

static void
test_keep(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *hook;
		const gchar *key;
	} hooks[] = { { "purge.before", "purge" }, { "replace.before", "replace" }, { "convert.before", "convert" } };
	guint i;
	guint k;

	on(fx, "keep-list");
	for (i = 0; i < G_N_ELEMENTS(keeps); i++) {
		axis_test_plugins_set(fx, "keep-list", keeps[i].key, keeps[i].value);
		for (k = 0; k < G_N_ELEMENTS(hooks); k++) {
			AxisPluginGuard guard = axis_plugin_guard(hooks[k].hook, "x:1", "x", NULL, "file_path", keeps[i].path, "title",
				keeps[i].title, NULL);

			if ((guard == AXIS_PLUGIN_GUARD_DENIED) != keeps[i].kept)
				g_error("%s: %s = \"%s\" with %s, %s", hooks[k].hook, keeps[i].key, keeps[i].value, keeps[i].path,
					keeps[i].title);
		}
		axis_test_plugins_set(fx, "keep-list", keeps[i].key, "");
	}
	axis_test_plugins_set(fx, "keep-list", "paths", "/media");
	for (k = 0; k < G_N_ELEMENTS(hooks); k++) {
		axis_test_plugins_set(fx, "keep-list", hooks[k].key, "false");
		g_assert_cmpint(axis_plugin_guard(hooks[k].hook, "x:1", "x", NULL, "file_path", "/media/a", NULL), ==,
			AXIS_PLUGIN_GUARD_PASS);
	}
	axis_test_plugins_set(fx, "keep-list", "paths", "relative/path");
	g_assert_cmpint(axis_test_plugins_state(fx, "keep-list"), ==, AXIS_PLUGIN_NOT_STARTED);
	/* Not started, it is still to be asked: what it guards is held. */
	g_assert_cmpint(axis_plugin_guard("purge.before", "x:1", "x", NULL, "file_path", "/media/a", NULL), ==,
		AXIS_PLUGIN_GUARD_HELD);
}

/* ── The examples ───────────────────────────────────────────────── */

static void
example(Fixture *fx, const gchar *id)
{
	g_autofree gchar *file = g_strconcat(id, ".so", NULL);
	g_autofree gchar *from = g_build_filename(AXIS_EXAMPLE_PLUGINS, file, NULL);
	g_autofree gchar *to = g_build_filename(fx->dir, file, NULL);
	g_autofree gchar *contents = NULL;
	gsize length = 0;

	g_assert_true(g_file_get_contents(from, &contents, &length, NULL));
	g_assert_true(g_file_set_contents(to, contents, (gssize)length, NULL));
	g_assert_cmpint(g_chmod(to, 0644), ==, 0);
	on(fx, id);
}

static void
test_example_hello(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = NULL;

	example(fx, "hello");
	axis_test_plugins_set(fx, "hello", "greeting", "Good evening");
	g_test_expect_message("axis", G_LOG_LEVEL_MESSAGE, "*Good evening: *");
	g_assert_true(axis_plugin_manager_test(fx->manager, "hello", "download.finished", &text, NULL));
	g_assert_cmpint(axis_test_plugins_state(fx, "hello"), ==, AXIS_PLUGIN_ACTIVE);
}

static void
test_example_count(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = NULL;
	g_autoptr(GPtrArray) blocks = NULL;

	example(fx, "grab-count");
	/* One that was only tried is not counted. */
	g_assert_true(axis_plugin_manager_test(fx->manager, "grab-count", "grab.sent", &text, NULL));
	blocks = axis_plugin_blocks("dashboard", NULL, "root");
	g_assert_cmpuint(blocks->len, ==, 2);
	g_assert_cmpstr(((AxisPluginBlock *)g_ptr_array_index(blocks, 0))->b, ==, "0");
}

static void
test_example_indexer(Fixture *fx, gconstpointer data)
{
	static const gchar *const ask[] = { "query", "lantern KEEPERS", NULL };
	static const gchar *const other[] = { "query", "harbour", NULL };
	g_autoptr(GPtrArray) rows = NULL;

	example(fx, "list-indexer");
	axis_test_plugins_set(fx, "list-indexer", "releases",
		"The.Lantern.Keepers.2031 magnet:?xt=urn:btih:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\nno-link\n\n");
	g_assert_true(axis_plugin_provide("list-indexer", "search", ask, 5000, &rows, NULL));
	g_assert_cmpuint(rows->len, ==, 2);
	g_clear_pointer(&rows, g_ptr_array_unref);
	g_assert_true(axis_plugin_provide("list-indexer", "search", other, 5000, &rows, NULL));
	g_assert_cmpuint(rows->len, ==, 1);
	g_clear_pointer(&rows, g_ptr_array_unref);
	g_assert_false(axis_plugin_provide("list-indexer", "fetch", ask, 5000, &rows, NULL));
}

static void
test_example_crash(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = NULL;

	example(fx, "crash");
	axis_test_plugins_set(fx, "crash", "how", data);
	(void)axis_plugin_manager_test(fx->manager, "crash", "download.finished", &text, NULL);
	g_assert_cmpint(axis_test_plugins_state(fx, "crash"), ==, strcmp(data, "Fail") == 0 ? AXIS_PLUGIN_ACTIVE :
		AXIS_PLUGIN_FAULTED);
}

/* ── Matrix ─────────────────────────────────────────────────────── */

#define MATRIX_ROOM  "!lantern:example.com"
#define MATRIX_TOKEN "syt_hunter5_made_up"

static void
assert_state(Fixture *fx, const gchar *want)
{
	g_autofree gchar *state = last_state(fx);

	g_assert_cmpstr(state, ==, want);
}

static gchar *
last_path(Server *s)
{
	gchar *path;

	g_mutex_lock(&s->lock);
	path = g_strdup(s->path);
	g_mutex_unlock(&s->lock);
	return path;
}

/* Destination @n is a Matrix one on @s, with a trailing slash after its
 * address, and sends @chosen. */
static void
matrix_destination(Fixture *fx, guint n, Server *s, const gchar *chosen)
{
	g_autofree gchar *url = g_strdup_printf("http://127.0.0.1:%u/", s->port);

	set_of(fx, n, "url", url);
	set_of(fx, n, "kind", "Matrix");
	set_of(fx, n, "room", MATRIX_ROOM);
	set_of(fx, n, "token", MATRIX_TOKEN);
	set_of(fx, n, "events", chosen);
}

/* The request: the call, its method, the room id percent-encoded, the token
 * after Bearer, and the body; then the secrets in no reason, answer or log
 * line, also when nobody answers. */
static void
test_webhook_matrix_request(Fixture *fx, gconstpointer data)
{
	Server *s = server_new();
	g_autofree gchar *id = NULL;
	g_autofree gchar *want = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *body = NULL;
	g_autofree gchar *auth = NULL;
	g_autofree gchar *all = NULL;
	g_autoptr(JsonNode) node = NULL;
	JsonObject *object;

	webhook_ready(fx);
	matrix_destination(fx, 2, s, "download.finished");
	s->status = 200;
	emit(fx, "download.finished", "download:1", "{\"title\": \"The Lantern Keepers\", \"year\": 2031}");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(s), ==, 1);
	id = one(fx, "SELECT max(id) FROM plugin_event");
	/* The server's own path is the decoded one: a room id that is put in
	 * whole, as a segment, is what reads back. */
	want = g_strdup_printf("/_matrix/client/v3/rooms/!lantern:example.com/send/m.room.message/axis-%s-2", id);
	path = last_path(s);
	g_assert_cmpstr(path, ==, want);
	g_mutex_lock(&s->lock);
	g_assert_cmpstr(s->method, ==, "PUT");
	g_assert_cmpstr(s->type, ==, "application/json");
	auth = g_strdup(s->auth);
	g_mutex_unlock(&s->lock);
	g_assert_cmpstr(auth, ==, "Bearer " MATRIX_TOKEN);
	body = body_of(s);
	node = json_from_string(body, NULL);
	g_assert_nonnull(node);
	object = json_node_get_object(node);
	g_assert_cmpstr(json_object_get_string_member(object, "msgtype"), ==, "m.text");
	g_assert_cmpstr(json_object_get_string_member(object, "body"), ==, "Download finished: The Lantern Keepers (2031)");
	g_assert_true(json_object_has_member(object, "m.mentions"));
	g_assert_cmpuint(json_object_get_size(json_object_get_object_member(object, "m.mentions")), ==, 0);
	g_assert_cmpuint(json_object_get_size(object), ==, 3);
	assert_state(fx, "done");
	/* A room id with what would end or split a path in it is one segment still:
	 * encoded, not cut at the ?, the # or a %. */
	set_of(fx, 2, "room", "!a?b#c%41d:example.com");
	emit(fx, "download.finished", "download:4", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_free(path);
	path = last_path(s);
	assert_has(path, "/rooms/!a?b#c%41d:example.com/send/m.room.message/axis-");
	set_of(fx, 2, "room", MATRIX_ROOM);
	/* A Matrix destination ignores the header setting. */
	set_of(fx, 2, "header", "X-Other");
	emit(fx, "download.finished", "download:2", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_free(auth);
	g_mutex_lock(&s->lock);
	auth = g_strdup(s->auth);
	g_mutex_unlock(&s->lock);
	g_assert_cmpstr(auth, ==, "Bearer " MATRIX_TOKEN);
	/* Nobody there: the error says neither the token nor the room. */
	server_free(s);
	emit(fx, "download.finished", "download:3", "{}");
	(void)axis_test_plugins_deliver(fx);
	all = one(fx, "SELECT string_agg(result_text, ' ') FROM plugin_delivery");
	g_assert_cmpuint(strlen(all), >, 0);
	g_assert_null(strstr(all, "hunter5"));
	g_assert_null(strstr(all, "lantern"));
	g_assert_null(strstr(all, "_matrix"));
	g_free(all);
	all = one(fx, "SELECT string_agg(value, ' ') FROM plugin_data WHERE plugin_id = 'webhook' AND key LIKE 'answer:%'");
	g_assert_cmpuint(strlen(all), >, 0);
	g_assert_null(strstr(all, "hunter5"));
	g_assert_null(strstr(all, "lantern"));
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "*hunter5*"), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "*lantern*"), ==, 0);
}

/* Tried again: a homeserver that did not answer is sent the same transaction
 * id, so one that kept the first sends nothing more.  A test is its own. */
static void
test_webhook_matrix_again(Fixture *fx, gconstpointer data)
{
	Server *s = server_new();
	g_autofree gchar *first = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *test_a = NULL;
	g_autofree gchar *test_b = NULL;
	g_autofree gchar *text = NULL;

	webhook_ready(fx);
	matrix_destination(fx, 1, s, "download.failed");
	s->status = 503;
	emit(fx, "download.failed", "download:1", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(s), ==, 1);
	assert_state(fx, "waiting");
	first = last_path(s);
	s->status = 200;
	due_now(fx);
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(s), ==, 2);
	second = last_path(s);
	g_assert_cmpstr(first, ==, second);
	assert_state(fx, "done");
	/* 403: the account is not in the room, and it is not tried again (the
	 * join it tries once is answered 403 too). */
	s->status = 403;
	emit(fx, "download.failed", "download:2", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(s), ==, 4);
	assert_state(fx, "done");
	/* 429: tried again on Axis's own back-off. */
	s->status = 429;
	emit(fx, "download.failed", "download:3", "{}");
	(void)axis_test_plugins_deliver(fx);
	assert_state(fx, "waiting");
	/* Two tests have two transaction ids, so a second is not taken for the
	 * first's repeat. */
	s->status = 200;
	g_assert_true(axis_plugin_manager_test(fx->manager, "webhook", "download.failed", &text, NULL));
	test_a = last_path(s);
	g_usleep(5000);
	g_free(text);
	g_assert_true(axis_plugin_manager_test(fx->manager, "webhook", "download.failed", &text, NULL));
	test_b = last_path(s);
	assert_has(test_a, "/send/m.room.message/axis-test-");
	g_assert_cmpstr(test_a, !=, test_b);
	server_free(s);
}

/* The answer text kept for destination @n. */
static gchar *
answer_text(Fixture *fx, guint n)
{
	g_autofree gchar *sql = g_strdup_printf(
		"SELECT value FROM plugin_data WHERE plugin_id = 'webhook' AND key = 'answer:%u'", n);

	return one(fx, sql);
}

/* A send answered 403 joins the room once and sends again; a join that is
 * refused leaves a 403 whose text does not blame the token; a 401 is
 * the token's. */
static void
test_webhook_matrix_join(Fixture *fx, gconstpointer data)
{
	Server *s = server_new();
	g_autofree gchar *answer = NULL;
	webhook_ready(fx);
	matrix_destination(fx, 1, s, "download.failed");
	/* 403, then the join, then the send. */
	s->once_status = 403;
	s->join_status = 200;
	s->status = 200;
	emit(fx, "download.failed", "download:1", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(s), ==, 3);
	assert_state(fx, "done");
	answer = answer_text(fx, 1);
	assert_has(answer, "The account joined the room. The server answered 200.");
	g_mutex_lock(&s->lock);
	g_assert_cmpstr(s->method, ==, "PUT");
	g_assert_cmpstr(s->auth, ==, "Bearer " MATRIX_TOKEN);
	g_mutex_unlock(&s->lock);
	/* Again, from a new event. */
	s->once_status = 403;
	emit(fx, "download.failed", "download:2", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(s), ==, 6);
	/* The join is refused. */
	g_free(answer);
	s->status = 403;
	s->once_status = 0;
	s->join_status = 403;
	emit(fx, "download.failed", "download:3", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(s), ==, 8);
	answer = answer_text(fx, 1);
	assert_has(answer, "the account is not in the room and could not join it");
	g_assert_null(strstr(answer, "refused"));
	g_assert_null(strstr(answer, "hunter5"));
	/* The join works but the send is 403 again. */
	g_free(answer);
	s->join_status = 200;
	emit(fx, "download.failed", "download:4", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(s), ==, 11);
	answer = answer_text(fx, 1);
	assert_has(answer, "could not join it");
	/* 401 is the token's, with no join. */
	g_free(answer);
	s->status = 401;
	s->join_status = 0;
	emit(fx, "download.failed", "download:5", "{}");
	(void)axis_test_plugins_deliver(fx);
	g_assert_cmpuint(requests_of(s), ==, 12);
	answer = answer_text(fx, 1);
	assert_has(answer, "401");
	server_free(s);
}

/* A room that is not a room id keeps the plugin from starting, and the reason
 * names the destination; and so does a token that is not set. */
static void
test_webhook_matrix_room(Fixture *fx, gconstpointer data)
{
	static const gchar *const bad[] = { "#lantern:example.com", "lantern:example.com", "", "!", "!lan tern:example.com",
		"!lan/tern:example.com" };
	Server *s = server_new();
	g_autofree gchar *text = NULL;
	guint i;

	webhook_ready(fx);
	matrix_destination(fx, 2, s, "download.failed");
	set_of(fx, 2, "name", "Team room");
	g_assert_cmpint(axis_test_plugins_state(fx, "webhook"), ==, AXIS_PLUGIN_ACTIVE);
	for (i = 0; i < G_N_ELEMENTS(bad); i++) {
		set_of(fx, 2, "room", bad[i]);
		g_assert_cmpint(axis_test_plugins_state(fx, "webhook"), ==, AXIS_PLUGIN_NOT_STARTED);
		g_free(text);
		text = axis_test_plugins_text(fx, "webhook");
		assert_has(text, "Team room: The room");
		g_assert_null(strstr(text, "hunter5"));
	}
	set_of(fx, 2, "room", "#lantern:example.com");
	g_free(text);
	text = axis_test_plugins_text(fx, "webhook");
	assert_has(text, "begins with !");
	assert_has(text, "alias");
	/* Room version 12 has no server part. */
	set_of(fx, 2, "room", "!7Qk-vW_9aB2cXyZ0pLmN4rT5uV6wE8sD1fG3hJ");
	g_assert_cmpint(axis_test_plugins_state(fx, "webhook"), ==, AXIS_PLUGIN_ACTIVE);
	set_of(fx, 2, "room", MATRIX_ROOM);
	g_assert_cmpint(axis_test_plugins_state(fx, "webhook"), ==, AXIS_PLUGIN_ACTIVE);
	g_assert_true(axis_plugin_manager_clear_secret(fx->manager, "webhook", "token_2", NULL));
	g_assert_cmpint(axis_test_plugins_state(fx, "webhook"), ==, AXIS_PLUGIN_NOT_STARTED);
	g_free(text);
	text = axis_test_plugins_text(fx, "webhook");
	assert_has(text, "Team room: A Matrix destination needs an access token.");
	/* A destination that is not in use is not checked. */
	g_assert_true(axis_plugin_manager_clear_secret(fx->manager, "webhook", "url_2", NULL));
	g_assert_cmpint(axis_test_plugins_state(fx, "webhook"), ==, AXIS_PLUGIN_ACTIVE);
	g_assert_cmpuint(requests_of(s), ==, 0);
	server_free(s);
}

/* What a title says reaches the room as it is, as plain text: "@room" calls
 * nobody, and no markup is added or removed. */
static void
test_webhook_matrix_mentions(Fixture *fx, gconstpointer data)
{
	Server *s = server_new();
	g_autofree gchar *body = NULL;
	g_autofree gchar *raised = g_strdup_printf(NOTICE, "not-working", "");
	g_autoptr(JsonNode) node = NULL;
	JsonObject *object;

	webhook_ready(fx);
	matrix_destination(fx, 1, s, "download.finished\nattention.raised");
	axis_test_plugins_set(fx, "webhook", "axis_address", "https://axis.example.com");
	s->status = 200;
	emit(fx, "download.finished", "download:1",
		"{\"title\": \"@room @alice:example.com *bold* [a](https://example.com) <b>x</b> \\\"q\\\"\", \"year\": 2031}");
	(void)axis_test_plugins_deliver(fx);
	body = body_of(s);
	node = json_from_string(body, NULL);
	g_assert_nonnull(node);
	object = json_node_get_object(node);
	g_assert_cmpstr(json_object_get_string_member(object, "body"), ==,
		"Download finished: @room @alice:example.com *bold* [a](https://example.com) <b>x</b> \"q\" (2031)");
	g_assert_cmpuint(json_object_get_size(json_object_get_object_member(object, "m.mentions")), ==, 0);
	g_assert_false(json_object_has_member(object, "formatted_body"));
	g_assert_false(json_object_has_member(object, "format"));
	/* A notice: the level, the sentence and the link, plain. */
	emit(fx, "attention.raised", "attention:volume.offline/3", raised);
	(void)axis_test_plugins_deliver(fx);
	g_free(body);
	body = body_of(s);
	g_clear_pointer(&node, json_node_unref);
	node = json_from_string(body, NULL);
	object = json_node_get_object(node);
	g_assert_cmpstr(json_object_get_string_member(object, "body"), ==,
		"Not working: The disk Attic_2 has been offline for 10 minutes. https://axis.example.com/storage/volumes/3");
	g_assert_cmpuint(json_object_get_size(json_object_get_object_member(object, "m.mentions")), ==, 0);
	server_free(s);
}

/* ── An ended notice says why (ended-notice-says-why) ───────────── */

/* An ended notice of the disk Attic_2: its reason, and then the rest of
 * its fields, "reason_stands_alone" among them or not (an event written
 * before it was). */
#define ENDED "{\"notice\": \"volume.offline\", \"subject\": \"3\", \"text\": \"The disk Attic_2 has been offline for 25" \
	" minutes.\", \"reason\": \"%s\"%s, \"link\": \"/storage/volumes/3\", \"count\": \"1\", \"since\": \"1964994600\"," \
	" \"state\": \"ended\", \"old_state\": \"not-working\"}"
/* The line a service was sent, as a person reads it. */
static gchar *
line_of(Server *s, const gchar *kind)
{
	g_autofree gchar *body = body_of(s);
	g_autoptr(JsonNode) node = NULL;
	const gchar *member;

	if (strcmp(kind, "ntfy") == 0)
		return g_steal_pointer(&body);
	node = json_from_string(body, NULL);
	g_assert_nonnull(node);
	member = strcmp(kind, "Discord") == 0 ? "content" : strcmp(kind, "Gotify") == 0 ? "message" : "body";
	if (strcmp(kind, "Gotify") == 0)
		g_assert_cmpstr(json_object_get_string_member(json_node_get_object(node), "title"), ==, "Axis");
	return g_strdup(json_object_get_string_member(json_node_get_object(node), member));
}

/* Spec (plugins): An ended notice on a phone or in a room.  On each service
 * a reason that stands alone is the whole line, with its measure when it has
 * one; one that does not is followed by "Earlier:" and what the notice said,
 * as is one of an event that does not say; with no reason, the line is as it
 * was before; and the JSON service carries both fields as they are. */
static void
test_webhook_ended_reason(Fixture *fx, gconstpointer data)
{
	static const gchar *const kinds[] = { "Discord", "ntfy", "Gotify", "JSON", "Matrix" };
	/* @alone: "true", "false", or %NULL for an event without the field. */
	static const struct
	{
		const gchar *reason;
		const gchar *alone;
		const gchar *want;
	} lines[] = {
		{ "The disk Attic_2 is online again, after 25 minutes offline.", "true",
		  "Resolved: The disk Attic_2 is online again, after 25 minutes offline." },
		{ "The disk Attic_2 is online again.", "true", "Resolved: The disk Attic_2 is online again." },
		{ "The disk was removed from Axis.", "false",
		  "Resolved: The disk was removed from Axis. Earlier: The disk Attic_2 has been offline for 25 minutes." },
		{ "The disk was removed from Axis.", NULL,
		  "Resolved: The disk was removed from Axis. Earlier: The disk Attic_2 has been offline for 25 minutes." },
		{ "", "false", "No longer needs attention: The disk Attic_2 has been offline for 25 minutes." },
		{ "", NULL, "No longer needs attention: The disk Attic_2 has been offline for 25 minutes." }
	};
	guint i;

	webhook_ready(fx);
	axis_test_plugins_set(fx, "webhook", "axis_address", "https://axis.example.com");
	for (i = 0; i < G_N_ELEMENTS(kinds); i++) {
		const gchar *kind = kinds[i];
		/* Discord's Markdown is escaped, in the reason as in the rest. */
		const gchar *mark = strcmp(kind, "Discord") == 0 ? "\\_" : "_";
		Server *s = server_new();
		guint k;

		s->status = 200;
		if (strcmp(kind, "Matrix") == 0)
			matrix_destination(fx, 1, s, "attention.ended");
		else
			destination(fx, 1, s, kind, "attention.ended");
		for (k = 0; k < G_N_ELEMENTS(lines); k++) {
			g_autofree gchar *alone = lines[k].alone != NULL ?
				g_strdup_printf(", \"reason_stands_alone\": %s", lines[k].alone) : g_strdup("");
			g_autofree gchar *fields = g_strdup_printf(ENDED, lines[k].reason, alone);
			g_auto(GStrv) parts = NULL;
			g_autofree gchar *want = NULL;
			g_autofree gchar *line = NULL;
			g_autofree gchar *with_link = NULL;

			emit(fx, "attention.ended", "attention:volume.offline/3", fields);
			(void)axis_test_plugins_deliver(fx);
			g_assert_cmpuint(requests_of(s), ==, k + 1);
			if (strcmp(kind, "JSON") == 0) {
				g_autofree gchar *body = body_of(s);
				g_autoptr(JsonNode) node = json_from_string(body, NULL);
				JsonObject *object;

				g_assert_nonnull(node);
				object = json_object_get_object_member(json_node_get_object(node), "fields");
				g_assert_nonnull(object);
				g_assert_cmpstr(json_object_get_string_member(object, "reason"), ==, lines[k].reason);
				g_assert_cmpstr(json_object_get_string_member(object, "text"), ==,
					"The disk Attic_2 has been offline for 25 minutes.");
				if (lines[k].alone != NULL)
					g_assert_cmpstr(json_object_get_string_member(object, "reason_stands_alone"), ==,
						lines[k].alone);
				else
					g_assert_false(json_object_has_member(object, "reason_stands_alone"));
				continue;
			}
			line = line_of(s, kind);
			parts = g_strsplit(lines[k].want, "_", -1);
			want = g_strjoinv(mark, parts);
			with_link = g_strconcat(want, " https://axis.example.com/storage/volumes/3", NULL);
			if (strcmp(line, with_link) != 0)
				g_error("%s, line %u: \"%s\", not \"%s\"", kind, k, line, with_link);
		}
		server_free(s);
	}
}

/* ── Webhook: repeated events, grouped by title ─────────────────── */

/* The tests' clock: an event's time is its created_at, a tick's the time it
 * is given. */
#define AT0 G_GINT64_CONSTANT(2000000000)

#define INCOMPLETE "The posting is incomplete on the Usenet servers: too many of its parts are missing, so it cannot " \
	"be completed."
#define REPAIR "It could not be repaired."

/* A failed download of The Lantern Keepers' episode S05E@episode, of the
 * kind @failure, which Axis grabbed (or a person, @by_hand). */
static gchar *
failed_fields(guint episode, const gchar *failure, gboolean by_hand)
{
	return g_strdup_printf("{\"title\": \"The Lantern Keepers\", \"year\": 2031, \"title_id\": 7, \"title_kind\": "
		"\"series\", \"episodes\": \"S05E%02u\", \"episode_count\": 1, \"season\": 5, \"release\": "
		"\"The.Lantern.Keepers.S05E%02u.1080p.WEB-DL-GRP\", \"error\": \"%s\", \"failure\": \"%s\", \"blocklist\": true, "
		"\"retry\": %s, \"missing\": 9, \"link\": \"/series/3/releases?episode=%u\", \"by_hand\": %s}", episode, episode,
		strcmp(failure, "repair") == 0 ? REPAIR : INCOMPLETE, failure, by_hand ? "false" : "true", 80 + episode,
		by_hand ? "true" : "false");
}

/* @event at @at, delivered. */
static void
emit_at(Fixture *fx, const gchar *event, const gchar *entity, const gchar *fields, gint64 at)
{
	g_autofree gchar *sql = g_strdup_printf("UPDATE plugin_event SET created_at = to_timestamp(%" G_GINT64_FORMAT
		") WHERE id = (SELECT max(id) FROM plugin_event)", at);

	emit(fx, event, entity, fields);
	axis_test_db_exec(fx->db, sql);
	(void)axis_test_plugins_deliver(fx);
}

/* Episode S05E@episode failed at @at. */
static void
failed_at(Fixture *fx, guint episode, const gchar *failure, gboolean by_hand, gint64 at)
{
	g_autofree gchar *fields = failed_fields(episode, failure, by_hand);
	g_autofree gchar *entity = g_strdup_printf("download:%u", episode);

	emit_at(fx, "download.failed", entity, fields, at);
}

/* Destination 1 of service @kind, for @events, with the address of this Axis
 * for links; grouped by title as a new one is. */
static Server *
grouped(Fixture *fx, const gchar *kind, const gchar *events)
{
	Server *s = server_new();

	webhook_ready(fx);
	destination(fx, 1, s, kind, events);
	axis_test_plugins_set(fx, "webhook", "axis_address", "https://axis.example.com");
	return s;
}

static guint
held_windows(Fixture *fx)
{
	g_autofree gchar *count = one(fx, "SELECT count(*) FROM plugin_data WHERE plugin_id = 'webhook' AND key LIKE "
		"'tmp:hold:%'");

	return (guint)g_ascii_strtoull(count, NULL, 10);
}

static void
tick_at(Fixture *fx, gint64 at)
{
	g_assert_cmpuint(axis_plugin_manager_tick(fx->manager, at), ==, 1);
}

#define ALONE_3 "Download failed: The Lantern Keepers (2031) S05E03, The.Lantern.Keepers.S05E03.1080p.WEB-DL-GRP. " \
	INCOMPLETE " Axis puts the release on the blocklist and looks for another one. " \
	"https://axis.example.com/series/3/releases?episode=83"

/* Spec (plugins): A failure notice names what failed and links to it.  One
 * that Axis grabbed says Axis looks for another; one a person chose, that it
 * does not, and where to choose. */
static void
test_webhook_group_words(Fixture *fx, gconstpointer data)
{
	Server *s = grouped(fx, "ntfy", "download.failed");
	g_autofree gchar *first = NULL;
	g_autofree gchar *by_hand = NULL;

	failed_at(fx, 3, "incomplete", FALSE, AT0);
	g_assert_cmpuint(requests_of(s), ==, 1);
	first = body_of(s);
	g_assert_cmpstr(first, ==, ALONE_3);
	failed_at(fx, 4, "repair", TRUE, AT0 + 10);
	g_assert_cmpuint(requests_of(s), ==, 2);
	by_hand = body_of(s);
	g_assert_cmpstr(by_hand, ==, "Download failed: The Lantern Keepers (2031) S05E04, "
		"The.Lantern.Keepers.S05E04.1080p.WEB-DL-GRP. " REPAIR " Axis puts the release on the blocklist. It was chosen "
		"by hand, so Axis does not look for another: choose one in a manual search. "
		"https://axis.example.com/series/3/releases?episode=84");
	server_free(s);
}

/* Spec (plugins): What a person asked for is sent at once, each on its own,
 * and opens no window. */
static void
test_webhook_group_by_hand(Fixture *fx, gconstpointer data)
{
	Server *s = grouped(fx, "ntfy", "download.failed");
	guint i;

	for (i = 1; i <= 4; i++)
		failed_at(fx, i, "incomplete", TRUE, AT0 + 30 * i);
	g_assert_cmpuint(requests_of(s), ==, 4);
	g_assert_cmpuint(held_windows(fx), ==, 0);
	server_free(s);
}

/* Spec (plugins): The first automatic event of a kind for a title is sent at
 * once, the next ones are held, and they are sent as one summary once the
 * title has been quiet for the quiet time; the window then closes, and the
 * next event opens a new one. */
static void
test_webhook_group_quiet(Fixture *fx, gconstpointer data)
{
	Server *s = grouped(fx, "ntfy", "download.failed");
	g_autofree gchar *held = NULL;
	g_autofree gchar *states = NULL;
	g_autofree gchar *summary = NULL;
	g_autofree gchar *after = NULL;

	failed_at(fx, 1, "incomplete", FALSE, AT0);
	failed_at(fx, 2, "incomplete", FALSE, AT0 + 60);
	failed_at(fx, 3, "repair", FALSE, AT0 + 120);
	g_assert_cmpuint(requests_of(s), ==, 1);
	/* Held is done: the event is not delivered again. */
	states = one(fx, "SELECT string_agg(DISTINCT state, ',') FROM plugin_delivery");
	g_assert_cmpstr(states, ==, "done");
	held = last_reason(fx);
	assert_has(held, "Held back, to be sent with the others of its kind for the title.");
	g_assert_cmpuint(held_windows(fx), ==, 1);
	/* Not quiet yet. */
	tick_at(fx, AT0 + 120 + 299);
	g_assert_cmpuint(requests_of(s), ==, 1);
	tick_at(fx, AT0 + 120 + 300);
	g_assert_cmpuint(requests_of(s), ==, 2);
	summary = body_of(s);
	g_assert_cmpstr(summary, ==, "The Lantern Keepers (2031): 2 more downloads failed for 2 episodes in the last 6 minutes (1 "
		"incomplete on Usenet, 1 could not be repaired). Axis put them on the blocklist and is looking for other "
		"releases. Episodes: S05E02 and S05E03. 9 episodes still have no file. "
		"https://axis.example.com/series/3?season=5");
	g_assert_cmpuint(held_windows(fx), ==, 0);
	/* Sent once: a tick after sends nothing. */
	tick_at(fx, AT0 + 2000);
	g_assert_cmpuint(requests_of(s), ==, 2);
	/* A new window, opened by an event that is sent at once. */
	failed_at(fx, 3, "incomplete", FALSE, AT0 + 3000);
	g_assert_cmpuint(requests_of(s), ==, 3);
	after = body_of(s);
	g_assert_cmpstr(after, ==, ALONE_3);
	server_free(s);
}

/* Spec (plugins): A title that is never quiet gets its summary at the longest
 * wait; one more held after it, alone, is sent as the notice it is. */
static void
test_webhook_group_longest(Fixture *fx, gconstpointer data)
{
	Server *s = grouped(fx, "ntfy", "download.failed");
	g_autofree gchar *summary = NULL;
	g_autofree gchar *alone = NULL;
	guint i;

	/* Every 4 minutes, with a quiet time of 5. */
	for (i = 0; i <= 8; i++)
		failed_at(fx, i + 1, "incomplete", FALSE, AT0 + 240 * i);
	g_assert_cmpuint(requests_of(s), ==, 1);
	/* 29 minutes after the first held. */
	tick_at(fx, AT0 + 240 + 1799);
	g_assert_cmpuint(requests_of(s), ==, 1);
	tick_at(fx, AT0 + 240 + 1800);
	g_assert_cmpuint(requests_of(s), ==, 2);
	summary = body_of(s);
	g_assert_cmpstr(summary, ==, "The Lantern Keepers (2031): 8 more downloads failed for 8 episodes in the last 30 minutes (8 "
		"incomplete on Usenet). Axis put them on the blocklist and is looking for other releases. Episodes: S05E02, "
		"S05E03, S05E04, S05E05, S05E06, S05E07, S05E08 and S05E09. 9 episodes still have no file. "
		"https://axis.example.com/series/3?season=5");
	/* The title is not quiet: the next one is held, and sent alone. */
	failed_at(fx, 3, "incomplete", FALSE, AT0 + 2100);
	g_assert_cmpuint(requests_of(s), ==, 2);
	tick_at(fx, AT0 + 2100 + 300);
	g_assert_cmpuint(requests_of(s), ==, 3);
	alone = body_of(s);
	g_assert_cmpstr(alone, ==, ALONE_3);
	g_assert_cmpuint(held_windows(fx), ==, 0);
	server_free(s);
}

/* Spec (plugins): What is held back for a destination that is switched off
 * is dropped, not sent when it is switched on again. */
static void
test_webhook_switched_off_held(Fixture *fx, gconstpointer data)
{
	Server *s = grouped(fx, "ntfy", "download.failed");

	failed_at(fx, 1, "incomplete", FALSE, AT0);
	failed_at(fx, 2, "incomplete", FALSE, AT0 + 10);
	failed_at(fx, 3, "incomplete", FALSE, AT0 + 20);
	g_assert_cmpuint(requests_of(s), ==, 1);
	g_assert_cmpuint(held_windows(fx), ==, 1);
	switch_off(fx, 1);
	tick_at(fx, AT0 + 1000);
	g_assert_cmpuint(requests_of(s), ==, 1);
	g_assert_cmpuint(held_windows(fx), ==, 0);
	switch_on(fx, 1);
	tick_at(fx, AT0 + 2000);
	g_assert_cmpuint(requests_of(s), ==, 1);
	server_free(s);
}

/* Spec (plugins): What is held is in the plugin's store, and a new start
 * sends it. */
static void
test_webhook_group_restart(Fixture *fx, gconstpointer data)
{
	Server *s = grouped(fx, "ntfy", "download.failed");
	g_autofree gchar *summary = NULL;

	failed_at(fx, 1, "incomplete", FALSE, AT0);
	failed_at(fx, 2, "incomplete", FALSE, AT0 + 60);
	failed_at(fx, 3, "incomplete", FALSE, AT0 + 120);
	g_assert_cmpuint(requests_of(s), ==, 1);
	axis_test_plugins_stop(fx);
	axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_state(fx, "webhook"), ==, AXIS_PLUGIN_ACTIVE);
	g_assert_cmpuint(held_windows(fx), ==, 1);
	tick_at(fx, AT0 + 1000);
	g_assert_cmpuint(requests_of(s), ==, 2);
	summary = body_of(s);
	assert_has(summary, "The Lantern Keepers (2031): 2 more downloads failed for 2 episodes in the last 16 minutes");
	server_free(s);
}

/* Spec (plugins): With Off, every event is sent at once; what was held when
 * it was set is sent at the next tick. */
static void
test_webhook_group_off(Fixture *fx, gconstpointer data)
{
	Server *s = grouped(fx, "ntfy", "download.failed");
	g_autofree gchar *summary = NULL;
	guint i;

	failed_at(fx, 1, "incomplete", FALSE, AT0);
	failed_at(fx, 2, "incomplete", FALSE, AT0 + 10);
	failed_at(fx, 3, "incomplete", FALSE, AT0 + 20);
	g_assert_cmpuint(requests_of(s), ==, 1);
	set_of(fx, 1, "group", "Off");
	tick_at(fx, AT0 + 30);
	g_assert_cmpuint(requests_of(s), ==, 2);
	summary = body_of(s);
	assert_has(summary, "The Lantern Keepers (2031): 2 more downloads failed for 2 episodes");
	g_assert_cmpuint(held_windows(fx), ==, 0);
	for (i = 4; i <= 6; i++)
		failed_at(fx, i, "incomplete", FALSE, AT0 + 40 + i);
	g_assert_cmpuint(requests_of(s), ==, 5);
	g_assert_cmpuint(held_windows(fx), ==, 0);
	server_free(s);
}

/* Spec (plugins): Needs attention, its end, an import that needs a person
 * and one that took some of the files only are never held, even of one
 * title. */
static void
test_webhook_group_never_held(Fixture *fx, gconstpointer data)
{
	Server *s = grouped(fx, "ntfy", "attention.raised\nattention.ended\nimport.needs-review\nimport.partial");
	guint i;

	for (i = 0; i < 3; i++) {
		emit_at(fx, "attention.raised", "notice:1", "{\"text\": \"The Lantern Keepers (2031) needs you.\", \"title_id\": 7,"
			" \"state\": \"failing\"}", AT0 + i);
		emit_at(fx, "attention.ended", "notice:1", "{\"text\": \"The Lantern Keepers (2031) needs you.\", \"title_id\": 7}",
			AT0 + 10 + i);
		emit_at(fx, "import.needs-review", "import:4", "{\"title\": \"The Lantern Keepers\", \"year\": 2031, \"title_id\": 7,"
			" \"link\": \"/imports/4\", \"by_hand\": false}", AT0 + 20 + i);
		emit_at(fx, "import.partial", "import:5", "{\"title\": \"The Lantern Keepers\", \"year\": 2031, \"title_id\": 7,"
			" \"link\": \"/series/3?season=5\", \"by_hand\": false}", AT0 + 30 + i);
	}
	g_assert_cmpuint(requests_of(s), ==, 12);
	g_assert_cmpuint(held_windows(fx), ==, 0);
	server_free(s);
}

/* Spec (plugins): A JSON destination gets a summary as one event "summary",
 * whose fields say what it stands for. */
static void
test_webhook_group_json(Fixture *fx, gconstpointer data)
{
	Server *s = grouped(fx, "JSON", "download.failed");
	g_autofree gchar *body = NULL;
	g_autofree gchar *first = NULL;
	g_autoptr(JsonNode) node = NULL;
	g_autoptr(JsonNode) single = NULL;
	JsonObject *object;
	JsonObject *fields;
	gchar *opener;

	failed_at(fx, 1, "incomplete", FALSE, AT0);
	first = body_of(s);
	single = json_from_string(first, NULL);
	g_assert_nonnull(single);
	/* A single event is as it was, with its new fields. */
	g_assert_cmpstr(json_object_get_string_member(json_node_get_object(single), "event"), ==, "download.failed");
	opener = one(fx, "SELECT min(id) FROM plugin_event");
	failed_at(fx, 2, "incomplete", FALSE, AT0 + 60);
	failed_at(fx, 3, "repair", FALSE, AT0 + 120);
	tick_at(fx, AT0 + 600);
	g_assert_cmpuint(requests_of(s), ==, 2);
	body = body_of(s);
	node = json_from_string(body, NULL);
	g_assert_nonnull(node);
	object = json_node_get_object(node);
	g_assert_cmpstr(json_object_get_string_member(object, "event"), ==, "summary");
	g_assert_false(json_object_get_boolean_member(object, "test"));
	g_assert_cmpint(json_object_get_int_member(object, "time"), ==, AT0 + 600);
	g_assert_cmpint(json_object_get_int_member(object, "attempt"), ==, 1);
	{
		g_autofree gchar *second = g_strdup_printf("group-%" G_GINT64_FORMAT, g_ascii_strtoll(opener, NULL, 10) + 1);

		g_assert_cmpstr(json_object_get_string_member(object, "id"), ==, second);
	}
	g_free(opener);
	fields = json_object_get_object_member(object, "fields");
	g_assert_cmpstr(json_object_get_string_member(fields, "summary_of"), ==, "download.failed");
	g_assert_cmpstr(json_object_get_string_member(fields, "title"), ==, "The Lantern Keepers");
	g_assert_cmpstr(json_object_get_string_member(fields, "title_id"), ==, "7");
	g_assert_cmpstr(json_object_get_string_member(fields, "title_kind"), ==, "series");
	g_assert_cmpstr(json_object_get_string_member(fields, "year"), ==, "2031");
	g_assert_cmpstr(json_object_get_string_member(fields, "count"), ==, "2");
	g_assert_cmpstr(json_object_get_string_member(fields, "failures"), ==, "incomplete=1,repair=1");
	g_assert_cmpstr(json_object_get_string_member(fields, "episodes"), ==, "S05E02, S05E03");
	g_assert_cmpstr(json_object_get_string_member(fields, "episode_count"), ==, "2");
	g_assert_cmpstr(json_object_get_string_member(fields, "season"), ==, "5");
	g_assert_cmpstr(json_object_get_string_member(fields, "missing"), ==, "9");
	g_assert_cmpstr(json_object_get_string_member(fields, "link"), ==, "/series/3?season=5");
	g_assert_cmpstr(json_object_get_string_member(fields, "first"), ==, "2000000060");
	g_assert_cmpstr(json_object_get_string_member(fields, "last"), ==, "2000000120");
	assert_has(json_object_get_string_member(fields, "text"), "The Lantern Keepers (2031): 2 more downloads failed for 2 episodes");
	server_free(s);
}

/* Spec (plugins): Imports of a series group the same way, and say how many
 * episodes came. */
static void
test_webhook_group_imports(Fixture *fx, gconstpointer data)
{
	Server *s = grouped(fx, "ntfy", "import.finished");
	g_autofree gchar *summary = NULL;
	guint i;

	for (i = 1; i <= 4; i++) {
		g_autofree gchar *fields = g_strdup_printf("{\"title\": \"The Lantern Keepers\", \"year\": 2031, \"title_id\": 7,"
			" \"title_kind\": \"series\", \"episodes\": \"S02E%02u-E%02u\", \"episode_count\": 2, \"season\": 2,"
			" \"link\": \"/series/3?season=2\", \"by_hand\": false}", 2 * i - 1, 2 * i);
		g_autofree gchar *entity = g_strdup_printf("import:%u", i);

		emit_at(fx, "import.finished", entity, fields, AT0 + 60 * i);
	}
	g_assert_cmpuint(requests_of(s), ==, 1);
	tick_at(fx, AT0 + 1000);
	g_assert_cmpuint(requests_of(s), ==, 2);
	summary = body_of(s);
	g_assert_cmpstr(summary, ==, "The Lantern Keepers (2031): 6 more episodes were imported in the last 15 minutes. "
		"Episodes: S02E03-E04, S02E05-E06 and S02E07-E08. https://axis.example.com/series/3?season=2");
	server_free(s);
}

/* The fields of an import of The Lantern Keepers whose episodes are
 * @label, @count of them. */
static gchar *
imported_fields(
	const gchar *label,
	guint        count
){
	return g_strdup_printf("{\"title\": \"The Lantern Keepers\", \"year\": 2031, \"title_id\": 7, \"title_kind\": "
		"\"series\", \"episodes\": \"%s\", \"episode_count\": %u, \"link\": \"/series/3\", \"by_hand\": false}", label,
		count);
}

/* The "fields" of the last summary @s was sent, a JSON destination's. */
static JsonObject *
summary_fields(
	Server       *s,
	JsonNode    **keep
){
	g_autofree gchar *body = body_of(s);

	*keep = json_from_string(body, NULL);
	g_assert_nonnull(*keep);
	return json_object_get_object_member(json_node_get_object(*keep), "fields");
}

/* Spec (plugins): A summary counts the downloads and the distinct episodes
 * they were for: many failures of a few episodes are not that many episodes. */
static void
test_webhook_group_distinct(Fixture *fx, gconstpointer data)
{
	Server *s = grouped(fx, "JSON", "download.failed");
	g_autoptr(JsonNode) keep = NULL;
	JsonObject *fields;
	guint i;

	/* 24 failures of episodes 1 to 3, the first sent at once. */
	for (i = 0; i < 24; i++)
		failed_at(fx, i % 3 + 1, "incomplete", FALSE, AT0 + 10 * i);
	g_assert_cmpuint(requests_of(s), ==, 1);
	tick_at(fx, AT0 + 1000);
	g_assert_cmpuint(requests_of(s), ==, 2);
	fields = summary_fields(s, &keep);
	g_assert_cmpstr(json_object_get_string_member(fields, "count"), ==, "23");
	g_assert_cmpstr(json_object_get_string_member(fields, "episode_count"), ==, "3");
	g_assert_cmpstr(json_object_get_string_member(fields, "episodes"), ==, "S05E02, S05E03, S05E01");
	assert_has(json_object_get_string_member(fields, "text"), "The Lantern Keepers (2031): 23 more downloads failed "
		"for 3 episodes in the last ");
	assert_has(json_object_get_string_member(fields, "text"), "(23 incomplete on Usenet).");
	server_free(s);
}

/* Spec (plugins): A run of episodes, and a season pack, count as the
 * episodes they stand for, each once. */
static void
test_webhook_group_runs_and_packs(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *label;
		guint        count;
	} events[] = {
		{ "S01E01", 1 }, { "S02E01-E02", 2 }, { "S02E02-E03", 2 }, { "S03", 10 }, { "S03E02", 1 }, { "S04E01", 1 }
	};
	Server *s = grouped(fx, "JSON", "import.finished");
	g_autoptr(JsonNode) keep = NULL;
	JsonObject *fields;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(events); i++) {
		g_autofree gchar *body = imported_fields(events[i].label, events[i].count);
		g_autofree gchar *entity = g_strdup_printf("import:%u", i + 1);

		emit_at(fx, "import.finished", entity, body, AT0 + 60 * i);
	}
	tick_at(fx, AT0 + 1000);
	g_assert_cmpuint(requests_of(s), ==, 2);
	fields = summary_fields(s, &keep);
	/* S02E01, E02 and E03; the pack of S03 (its one named episode is in it);
	 * S04E01. */
	g_assert_cmpstr(json_object_get_string_member(fields, "episode_count"), ==, "14");
	assert_has(json_object_get_string_member(fields, "text"), "The Lantern Keepers (2031): 14 more episodes were "
		"imported in the last ");
	server_free(s);
}

/* Spec (plugins): A label that is not of the forms Axis counts gives no
 * count of episodes, and no wrong one. */
static void
test_webhook_group_unknown_label(Fixture *fx, gconstpointer data)
{
	Server *s = grouped(fx, "JSON", "import.finished");
	g_autoptr(JsonNode) keep = NULL;
	JsonObject *fields;
	guint i;

	for (i = 0; i < 3; i++) {
		g_autofree gchar *body = imported_fields(i == 1 ? "Specials 1 and 2" : "S01E01", 1);
		g_autofree gchar *entity = g_strdup_printf("import:%u", i + 1);

		emit_at(fx, "import.finished", entity, body, AT0 + 60 * i);
	}
	tick_at(fx, AT0 + 1000);
	g_assert_cmpuint(requests_of(s), ==, 2);
	fields = summary_fields(s, &keep);
	g_assert_false(json_object_has_member(fields, "episode_count"));
	assert_has(json_object_get_string_member(fields, "text"), "2 more imports finished in the last ");
	g_assert_null(strstr(json_object_get_string_member(fields, "text"), " for "));
	server_free(s);
}

/* Spec (plugins): When the list of episodes is cut, the summary says how
 * many more there are, and never a wrong number. */
static void
test_webhook_group_more(Fixture *fx, gconstpointer data)
{
	Server *s = grouped(fx, "ntfy", "download.failed");
	g_autofree gchar *summary = NULL;
	guint i;

	for (i = 1; i <= 26; i++)
		failed_at(fx, i, "incomplete", FALSE, AT0 + 10 * i);
	tick_at(fx, AT0 + 1000);
	g_assert_cmpuint(requests_of(s), ==, 2);
	summary = body_of(s);
	assert_has(summary, "25 more downloads failed for 25 episodes in the last ");
	assert_has(summary, " Episodes: S05E02, S05E03, S05E04, S05E05, S05E06, S05E07, S05E08, S05E09, S05E10, S05E11 "
		"and 15 more. 9 episodes still have no file.");
	server_free(s);
}

/* Spec (plugins): More episodes than a window keeps are said as "more than",
 * and the count of episodes is still right while it fits. */
static void
test_webhook_group_overflow(Fixture *fx, gconstpointer data)
{
	Server *s = grouped(fx, "ntfy", "download.failed");
	g_autofree gchar *summary = NULL;
	guint i;

	for (i = 1; i <= 216; i++)
		failed_at(fx, i, "incomplete", FALSE, AT0 + i);
	tick_at(fx, AT0 + 2000);
	g_assert_cmpuint(requests_of(s), ==, 2);
	summary = body_of(s);
	assert_has(summary, "215 more downloads failed for 215 episodes in the last ");
	assert_has(summary, "S05E11 and more than 190 more.");
	server_free(s);
}

/* Spec (plugins): A window that a version before this one wrote has no
 * distinct episodes: it still loads and is sent, without a count of
 * episodes. */
static void
test_webhook_group_old_window(Fixture *fx, gconstpointer data)
{
	Server *s = grouped(fx, "JSON", "download.failed");
	g_autoptr(JsonNode) keep = NULL;
	JsonObject *fields;

	failed_at(fx, 1, "incomplete", FALSE, AT0);
	failed_at(fx, 2, "incomplete", FALSE, AT0 + 60);
	failed_at(fx, 3, "incomplete", FALSE, AT0 + 120);
	g_assert_cmpuint(held_windows(fx), ==, 1);
	/* As the first release wrote it: the sum of the events' counts, "known",
	 * and none of the new keys. */
	axis_test_db_exec(fx->db, "UPDATE plugin_data SET value = regexp_replace(value, '^(counted|cut|eps|packs)=.*$\n?', "
		"'', 'ng') || E'episodes=2\\nknown=true\\n' WHERE plugin_id = 'webhook' AND key LIKE 'tmp:hold:%'");
	failed_at(fx, 4, "incomplete", FALSE, AT0 + 180);
	tick_at(fx, AT0 + 1000);
	g_assert_cmpuint(requests_of(s), ==, 2);
	fields = summary_fields(s, &keep);
	g_assert_cmpstr(json_object_get_string_member(fields, "count"), ==, "3");
	g_assert_false(json_object_has_member(fields, "episode_count"));
	assert_has(json_object_get_string_member(fields, "text"), "The Lantern Keepers (2031): 3 more downloads failed in "
		"the last ");
	g_assert_cmpuint(held_windows(fx), ==, 0);
	server_free(s);
}

int
main(
	int    argc,
	char **argv
){
	static const gchar *const kinds[] = { "JSON", "Discord", "ntfy", "Gotify" };
	static AxisTestDbCase run_cases[G_N_ELEMENTS(runs)];
	static AxisTestDbCase gate_cases[G_N_ELEMENTS(gates)];
	static AxisTestDbCase kind_cases[G_N_ELEMENTS(kinds)];
	guint i;

	umask(022);
	axis_plugin_thread_set_max_lost(10000);
	g_test_init(&argc, &argv, NULL);
	/* Scripts, compiles and trial loads run as in a daemon with the sandbox
	 * enforced, where this machine has it. */
	sandbox_enforced = axis_test_sandbox_enforce();
#define ADD(path, func) AXIS_TEST_ADD_DB_CASE("/plugin-builtins/" path, Fixture, NULL, func)
#define ADD_EACH(cases_, func_, data_, path) \
	for (i = 0; i < G_N_ELEMENTS(cases_); i++) { \
		g_autofree gchar *name = g_strdup_printf("/plugin-builtins/" path "/%02u", i); \
		cases_[i].func = func_; \
		cases_[i].data = data_; \
		g_test_add(name, Fixture, &cases_[i], axis_test_db_case_setup, axis_test_db_case_run, axis_test_db_case_teardown); \
	}
	ADD("off", test_off);
	ADD("scripts/environment", test_environment);
	ADD("scripts/hostile", test_hostile);
	ADD("scripts/long", test_long);
	ADD("scripts/json", test_json);
	ADD_EACH(run_cases, test_run, &runs[i], "scripts/run")
	ADD("scripts/output-cap", test_output_cap);
	ADD("scripts/file-trust", test_file_trust);
	ADD("scripts/arguments", test_arguments);
	ADD("scripts/filters", test_filters);
	ADD("scripts/retry", test_retry);
	ADD("scripts/no-retry", test_no_retry);
	ADD("scripts/test-button", test_test_button);
	ADD_EACH(gate_cases, test_gate, &gates[i], "scripts/gate")
	ADD("scripts/parallel", test_parallel);
	ADD("scripts/slow-is-alone", test_slow_is_alone);
	ADD("scripts/descendants", test_descendants);
	ADD("scripts/off-ends-it", test_off_ends_script);
	ADD("scripts/gate-narrow", test_gate_narrow);
	ADD("scripts/gate-stopped", test_gate_stopped);
	ADD("scripts/unconfined-refused", test_unconfined_refused);
	ADD("scripts/private-folder", test_private_folder);
	ADD("scripts/too-much", test_too_much);
	ADD("scripts/sandbox", test_sandbox);
	ADD("subscribed-as-chosen", test_subscribed_as_chosen);
	ADD("own-updated", test_own_updated);
	ADD("own-stripped", test_own_stripped);
	ADD("reason-shown", test_reason_shown);
	ADD("scripts/rules-share", test_rules_share);
	ADD("scripts/done-rules", test_done_rules);
	ADD("webhook/host-and-header", test_webhook_host_and_header);
	AXIS_TEST_ADD_DB_CASE("/plugin-builtins/webhook/one-line/discord", Fixture, "Discord", test_webhook_one_line);
	AXIS_TEST_ADD_DB_CASE("/plugin-builtins/webhook/one-line/ntfy", Fixture, "ntfy", test_webhook_one_line);
	ADD_EACH(kind_cases, test_webhook_kinds, kinds[i], "webhook/kinds")
	ADD("webhook/answers", test_webhook_answers);
	ADD("webhook/bad-server", test_webhook_bad_server);
	ADD("webhook/secret", test_webhook_secret);
	ADD("webhook/addresses", test_webhook_addresses);
	AXIS_TEST_ADD_DB_CASE("/plugin-builtins/http/hands-out", Fixture, NULL, test_http_hands_out);
	ADD("webhook/bound", test_webhook_bound);
	ADD("webhook/settings-of-before", test_webhook_settings_of_before);
	ADD("webhook/one-of-two-down", test_webhook_one_of_two_down);
	ADD("webhook/will-not-change", test_webhook_will_not_change);
	ADD("webhook/own-events", test_webhook_own_events);
	ADD("webhook/test-to-one", test_webhook_test_to_one);
	ADD("webhook/switched-off", test_webhook_switched_off);
	ADD("webhook/switched-off/test", test_webhook_switched_off_test);
	ADD("webhook/switched-off/held", test_webhook_switched_off_held);
	ADD("webhook/wrong-destination", test_webhook_wrong_destination);
	ADD("webhook/notice-on-discord", test_webhook_notice_on_discord);
	ADD("webhook/ended-reason", test_webhook_ended_reason);
	ADD("webhook/given-up-keeps-list", test_webhook_given_up_keeps_list);
	ADD("webhook/given-up-then-again", test_webhook_given_up_then_again);
	ADD("webhook/address-for-links", test_webhook_address_for_links);
	ADD("webhook/reason-shares-room", test_webhook_reason_shares_room);
	ADD("webhook/matrix/request", test_webhook_matrix_request);
	ADD("webhook/matrix/again", test_webhook_matrix_again);
	ADD("webhook/matrix/join", test_webhook_matrix_join);
	ADD("webhook/matrix/room", test_webhook_matrix_room);
	ADD("webhook/matrix/mentions", test_webhook_matrix_mentions);
	ADD("webhook/group/words", test_webhook_group_words);
	ADD("webhook/group/by-hand", test_webhook_group_by_hand);
	ADD("webhook/group/quiet", test_webhook_group_quiet);
	ADD("webhook/group/longest", test_webhook_group_longest);
	ADD("webhook/group/restart", test_webhook_group_restart);
	ADD("webhook/group/off", test_webhook_group_off);
	ADD("webhook/group/never-held", test_webhook_group_never_held);
	ADD("webhook/group/json", test_webhook_group_json);
	ADD("webhook/group/imports", test_webhook_group_imports);
	ADD("webhook/group/distinct", test_webhook_group_distinct);
	ADD("webhook/group/runs-and-packs", test_webhook_group_runs_and_packs);
	ADD("webhook/group/unknown-label", test_webhook_group_unknown_label);
	ADD("webhook/group/more", test_webhook_group_more);
	ADD("webhook/group/overflow", test_webhook_group_overflow);
	ADD("webhook/group/old-window", test_webhook_group_old_window);
	ADD("rules/all", test_rules);
	ADD("rules/prefer", test_rules_prefer);
	ADD("rules/bad-pattern", test_rules_bad_pattern);
	ADD("hours/all", test_hours);
	ADD("hours/bad", test_hours_bad);
	ADD("hours/what", test_hours_what);
	ADD("keep", test_keep);
	AXIS_TEST_ADD_DB_CASE("/plugin-examples/hello", Fixture, NULL, test_example_hello);
	AXIS_TEST_ADD_DB_CASE("/plugin-examples/grab-count", Fixture, NULL, test_example_count);
	AXIS_TEST_ADD_DB_CASE("/plugin-examples/list-indexer", Fixture, NULL, test_example_indexer);
	AXIS_TEST_ADD_DB_CASE("/plugin-examples/crash/fail", Fixture, "Fail", test_example_crash);
	AXIS_TEST_ADD_DB_CASE("/plugin-examples/crash/address", Fixture, "Address", test_example_crash);
	AXIS_TEST_ADD_DB_CASE("/plugin-examples/crash/endless", Fixture, "Endless", test_example_crash);
	return g_test_run();
}
