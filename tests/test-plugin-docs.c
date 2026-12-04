/*
 * test-plugin-docs.c - the samples on the guide's pages, taken from the pages
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A sample that is here and not on its page, or on a page and not here, fails
 * the test: what the guide shows is what was run.
 */

#include <string.h>

#include <gio/gio.h>
#include <glib/gstdio.h>

#include "axis-test-sandbox.h"
#include "axis-test-case.h"
#include "axis-test-plugin.h"

AXIS_TEST_PLUGIN_MAIN;

typedef AxisTestPlugins Fixture;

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

static gchar *
page(const gchar *name)
{
	g_autofree gchar *path = g_build_filename(AXIS_SOURCE_DIR, "docs", name, NULL);
	gchar *text = NULL;

	g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
	return text;
}

/* The samples of a page, by name. */
static GHashTable *
samples(const gchar *name, const gchar *pattern)
{
	g_autofree gchar *text = page(name);
	g_autoptr(GRegex) regex = g_regex_new(pattern, G_REGEX_MULTILINE | G_REGEX_DOTALL, 0, NULL);
	g_autoptr(GMatchInfo) match = NULL;
	GHashTable *found = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);

	(void)g_regex_match(regex, text, 0, &match);
	while (g_match_info_matches(match)) {
		g_assert_true(g_hash_table_insert(found, g_match_info_fetch(match, 1), g_match_info_fetch(match, 2)));
		(void)g_match_info_next(match, NULL);
	}
	return found;
}

typedef struct
{
	const gchar *name;
	const gchar *event;
	const gchar *says;
	gboolean     gate;
} Script;

static const Script scripts[] = {
	{ "on-finished.sh", "download.finished", "download.finished: The.Lantern.Keepers.2031.1080p.WEB-DL.x264-TEST (", FALSE },
	{ "with-json.sh", "download.finished", "The.Lantern.Keepers.2031.1080p.WEB-DL.x264-TEST", FALSE },
	{ "once.sh", "download.finished", "telling the neighbours about The Lantern Keepers", FALSE },
	{ "group-read.sh", "import.finished", "", FALSE },
	{ "saved.sh", "conversion.finished", "", FALSE },
	{ "by-event.sh", "conversion.started", "converting: ", FALSE },
	{ "gate.sh", NULL, NULL, TRUE }
};

static void
test_scripts(Fixture *fx, gconstpointer data)
{
	g_autoptr(GHashTable) found = samples("25-run-scripts-on-events.md",
		"^ *```bash\n *# sample: ([a-z-]+\\.sh)\n(.*?)^ *```$");
	guint i;

	g_assert_cmpuint(g_hash_table_size(found), ==, G_N_ELEMENTS(scripts));
	for (i = 0; i < G_N_ELEMENTS(scripts); i++) {
		const gchar *body = g_hash_table_lookup(found, scripts[i].name);
		g_autofree gchar *path = g_build_filename("scripts", scripts[i].name, NULL);
		/* What a sample keeps, it keeps in the test's own folder. */
		g_autofree gchar *here = g_strdup_printf("export STATE_DIR='%s'\n%s", fx->data, body);

		g_assert_nonnull(body);
		axis_test_plugins_write(fx, path, here, 0644);
	}
	axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_enable(fx, "run-scripts"), ==, AXIS_PLUGIN_ACTIVE);
	/* As the page says: the folder the samples keep their state in is one
	 * that scripts may write. */
	axis_test_plugins_set(fx, "run-scripts", "folders", fx->data);
	for (i = 0; i < G_N_ELEMENTS(scripts); i++) {
		g_autofree gchar *text = NULL;
		g_autofree gchar *output = NULL;
		g_autofree gchar *status = NULL;

		if (scripts[i].gate)
			continue;
		axis_test_plugins_set(fx, "run-scripts", "rule1-events", scripts[i].event);
		axis_test_plugins_set(fx, "run-scripts", "rule1-script", scripts[i].name);
		g_assert_true(axis_plugin_manager_test(fx->manager, "run-scripts", scripts[i].event, &text, NULL));
		status = axis_test_db_query(fx->db, "SELECT exit_status FROM plugin_run ORDER BY id DESC LIMIT 1");
		output = axis_test_db_query(fx->db, "SELECT output FROM plugin_run ORDER BY id DESC LIMIT 1");
		if (g_strcmp0(status, "0") != 0 || strstr(output, scripts[i].says) == NULL)
			g_error("%s: exit status %s: %s", scripts[i].name, status, output);
	}
	/* The one that is told twice tells once. */
	{
		g_autofree gchar *state = g_build_filename(fx->data, "done-events", NULL);
		g_autofree gchar *kept = NULL;

		g_assert_true(g_file_get_contents(state, &kept, NULL, NULL));
		g_assert_cmpuint(strlen(kept), >, 1);
	}
	axis_test_plugins_set(fx, "run-scripts", "gate-hooks", "purge.before");
	axis_test_plugins_set(fx, "run-scripts", "gate-script", "gate.sh");
	{
		g_autofree gchar *reason = NULL;

		g_assert_cmpint(axis_plugin_guard("purge.before", "recycle:1", "x", &reason, "size_bytes", "1000", NULL), ==,
			AXIS_PLUGIN_GUARD_PASS);
		g_assert_cmpint(axis_plugin_guard("purge.before", "recycle:2", "x", &reason, "size_bytes", "42949672961", NULL), ==,
			AXIS_PLUGIN_GUARD_DENIED);
		g_assert_nonnull(strstr(reason, "It is bigger than 40 GiB."));
	}
}

static const gchar *const plugins[] = { "hello", "title-words", "small-only" };

static gboolean
have_compiler(void)
{
	if (g_file_test("/usr/bin/gcc", G_FILE_TEST_IS_EXECUTABLE) && g_file_test("/usr/bin/pkg-config", G_FILE_TEST_IS_EXECUTABLE))
		return TRUE;
	if (g_getenv("AXIS_REQUIRE_COMPILER") != NULL)
		g_error("make check needs /usr/bin/gcc and /usr/bin/pkg-config for these tests");
	g_test_skip("/usr/bin/gcc or /usr/bin/pkg-config is not installed");
	return FALSE;
}

/* As Axis does it: the source in the folder, approved and switched on. */
static void
test_plugins(Fixture *fx, gconstpointer data)
{
	g_autoptr(GHashTable) found = samples("28-write-a-plugin.md", "^```c\n/\\* sample: ([a-z-]+)\\.c \\*/\n(.*?)^```$");
	guint i;

	if (!have_compiler())
		return;
	g_assert_cmpuint(g_hash_table_size(found), ==, G_N_ELEMENTS(plugins));
	for (i = 0; i < G_N_ELEMENTS(plugins); i++) {
		g_autofree gchar *file = g_strconcat(plugins[i], ".c", NULL);

		g_assert_nonnull(g_hash_table_lookup(found, plugins[i]));
		axis_test_plugins_write(fx, file, g_hash_table_lookup(found, plugins[i]), 0644);
	}
	axis_test_plugins_start(fx);
	for (i = 0; i < G_N_ELEMENTS(plugins); i++) {
		g_autoptr(AxisPluginView) view = NULL;

		if (axis_test_plugins_enable(fx, plugins[i]) != AXIS_PLUGIN_ACTIVE) {
			view = axis_plugin_manager_get(fx->manager, plugins[i]);
			g_error("%s: %s", plugins[i], view->text);
		}
	}
	{
		g_autofree gchar *text = NULL;

		g_test_expect_message("axis", G_LOG_LEVEL_MESSAGE, "*Hello: *");
		g_assert_true(axis_plugin_manager_test(fx->manager, "hello", "download.finished", &text, NULL));
		g_test_assert_expected_messages();
	}
	{
		g_autofree gchar *text = NULL;

		g_assert_true(axis_plugin_manager_test(fx->manager, "title-words", "import.finished", &text, NULL));
	}
	{
		g_auto(AxisPluginDecision) big = { 0 };
		g_auto(AxisPluginDecision) small = { 0 };

		axis_plugin_ask("release.judge", &big, "release", "x", "size_bytes", "10737418241", NULL);
		g_assert_cmpint(big.verdict, ==, AXIS_PLUGIN_DENY);
		g_assert_cmpstr(big.reason, ==, "It is too large.");
		axis_plugin_ask("release.judge", &small, "release", "x", "size_bytes", "10737418240", NULL);
		g_assert_cmpint(small.verdict, ==, AXIS_PLUGIN_ALLOW);
	}
}

/* As the page says one is built by hand. */
static void
test_command(Fixture *fx, gconstpointer data)
{
	g_autoptr(GHashTable) sources = samples("28-write-a-plugin.md", "^```c\n/\\* sample: ([a-z-]+)\\.c \\*/\n(.*?)^```$");
	g_autofree gchar *text = page("28-write-a-plugin.md");
	g_autofree gchar *command = NULL;
	g_autofree gchar *script = NULL;
	g_autofree gchar *source = g_build_filename(fx->data, "hello.c", NULL);
	g_autofree gchar *built = g_build_filename(fx->data, "hello.so", NULL);
	g_autoptr(GRegex) regex = g_regex_new("^```sh\n(gcc .*?)^```$", G_REGEX_MULTILINE | G_REGEX_DOTALL, 0, NULL);
	g_autoptr(GMatchInfo) match = NULL;
	g_autofree gchar *object = NULL;
	g_autofree gchar *from = NULL;
	gsize length = 0;
	gint status = 0;
	g_autoptr(GError) error = NULL;
	const gchar *argv[] = { "/bin/bash", "-c", NULL, NULL };

	if (!have_compiler())
		return;
	g_assert_true(g_regex_match(regex, text, 0, &match));
	command = g_match_info_fetch(match, 1);
	g_assert_true(g_file_set_contents(source, g_hash_table_lookup(sources, "hello"), -1, NULL));
	from = g_strdup_printf("set -e; cd '%s'; mkdir -p src/plugin; ln -s '%s/src/plugin/include' src/plugin/include; ", fx->data,
		AXIS_SOURCE_DIR);
	script = g_strconcat(from, command, NULL);
	argv[2] = script;
	g_assert_true(g_spawn_sync(NULL, (gchar **)argv, NULL, 0, NULL, NULL, NULL, NULL, &status, &error));
	g_assert_no_error(error);
	g_assert_cmpint(status, ==, 0);
	g_assert_true(g_file_get_contents(built, &object, &length, NULL));
	{
		g_autofree gchar *to = g_build_filename(fx->dir, "hello.so", NULL);

		g_assert_true(g_file_set_contents(to, object, (gssize)length, NULL));
		g_assert_cmpint(g_chmod(to, 0644), ==, 0);
	}
	axis_test_plugins_start(fx);
	g_assert_cmpint(axis_test_plugins_enable(fx, "hello"), ==, AXIS_PLUGIN_ACTIVE);
}

/* Every link between the pages of the plugins leads somewhere. */
static void
test_links(void)
{
	static const gchar *const pages[] = {
		"24-use-plugins.md", "25-run-scripts-on-events.md", "26-send-notifications-to-a-webhook.md",
		"27-filter-delay-and-protect.md", "28-write-a-plugin.md", "PLUGIN-API.md", "PLUGIN-EVENTS.md", "PLUGIN-INTERNALS.md"
	};
	g_autoptr(GRegex) link = g_regex_new("\\]\\(([^)#: ]*)(?:#([^)]*))?\\)", 0, 0, NULL);
	guint i;

	for (i = 0; i < G_N_ELEMENTS(pages); i++) {
		g_autofree gchar *text = page(pages[i]);
		g_autofree gchar *index = page("README.md");
		g_autoptr(GMatchInfo) match = NULL;

		if (strstr(index, pages[i]) == NULL)
			g_error("docs/README.md does not lead to %s", pages[i]);
		(void)g_regex_match(link, text, 0, &match);
		while (g_match_info_matches(match)) {
			g_autofree gchar *file = g_match_info_fetch(match, 1);
			g_autofree gchar *part = g_match_info_fetch(match, 2);
			g_autofree gchar *path = g_build_filename(AXIS_SOURCE_DIR, "docs", *file != '\0' ? file : pages[i], NULL);
			g_autofree gchar *there = NULL;

			if (!g_file_get_contents(path, &there, NULL, NULL))
				g_error("%s leads to %s, which is not there", pages[i], file);
			if (part != NULL && *part != '\0') {
				g_autofree gchar *lower = g_ascii_strdown(there, -1);
				g_auto(GStrv) lines = g_strsplit(lower, "\n", -1);
				gboolean found = FALSE;
				guint k;

				for (k = 0; lines[k] != NULL && !found; k++) {
					GString *slug = g_string_new(NULL);
					const gchar *p = lines[k];

					if (*p == '#') {
						while (*p == '#')
							p++;
						for (p++; *p != '\0'; p++) {
							if (*p == ' ')
								g_string_append_c(slug, '-');
							else if (g_ascii_isalnum(*p) || *p == '-' || *p == '_')
								g_string_append_c(slug, *p);
						}
					}
					found = strcmp(slug->str, part) == 0;
					g_string_free(slug, TRUE);
				}
				if (!found)
					g_error("%s leads to %s#%s, which is not there", pages[i], file, part);
			}
			(void)g_match_info_next(match, NULL);
		}
		{
			const gchar *p;

			for (p = text; *p != '\0'; p++) {
				if ((guchar)*p >= 0x80)
					g_error("%s is not plain ASCII: %.20s", pages[i], p);
			}
		}
	}
}

/* Every label in bold of the settings is one that the plugin has.  The Webhook
 * notifier's destinations have the same labels after "Destination N: ", which
 * the page says once. */
static void
test_labels(Fixture *fx, gconstpointer data)
{
	g_autoptr(GRegex) place = g_regex_new("^Destination [1-5]: ", 0, 0, NULL);
	static const struct
	{
		const gchar *id;
		const gchar *page;
	} of[] = {
		{ "release-rules", "27-filter-delay-and-protect.md" }, { "quiet-hours", "27-filter-delay-and-protect.md" },
		{ "keep-list", "27-filter-delay-and-protect.md" }, { "webhook", "26-send-notifications-to-a-webhook.md" }
	};
	guint i;
	guint k;

	axis_test_plugins_start(fx);
	for (i = 0; i < G_N_ELEMENTS(of); i++) {
		g_autofree gchar *text = page(of[i].page);
		g_autoptr(AxisPluginView) view = NULL;

		g_assert_cmpint(axis_test_plugins_enable(fx, of[i].id), ==, AXIS_PLUGIN_ACTIVE);
		view = axis_plugin_manager_get(fx->manager, of[i].id);
		g_strdelimit(text, "\n", ' ');
		for (k = 0; k < view->n_settings; k++) {
			g_autoptr(GRegex) space = g_regex_new(" +", 0, 0, NULL);
			g_autofree gchar *flat = g_regex_replace_literal(space, text, -1, 0, " ", 0, NULL);
			g_autofree gchar *label = g_regex_replace_literal(place, view->settings[k].label, -1, 0, "", 0, NULL);

			if (strstr(flat, label) == NULL)
				g_error("%s does not say what \"%s\" of %s is", of[i].page, label, of[i].id);
		}
	}
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	/* Scripts, compiles and trial loads run as in a daemon with the sandbox
	 * enforced, where this machine has it. */
	axis_test_sandbox_enforce();
	AXIS_TEST_ADD_DB_CASE("/plugin-docs/scripts", Fixture, NULL, test_scripts);
	AXIS_TEST_ADD_DB_CASE("/plugin-docs/plugins", Fixture, NULL, test_plugins);
	AXIS_TEST_ADD_DB_CASE("/plugin-docs/command", Fixture, NULL, test_command);
	AXIS_TEST_ADD_DB_CASE("/plugin-docs/labels", Fixture, NULL, test_labels);
	g_test_add_func("/plugin-docs/links", test_links);
	return g_test_run();
}
