/*
 * test-region.c - Region and language (add-region-rule): the choice, its
 * codes, the settings that follow it, and the migration that leaves an
 * installation from before as it was
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include <glib.h>
#include <string.h>

#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-jobs.h"
#include "core/axis-error.h"
#include "core/axis-region.h"
#include "core/axis-settings.h"
#include "discover/axis-discover.h"
#include "modules/movies/axis-movies.h"
#include "modules/tv/axis-tv.h"

/* A store with the choice and the movies', the TV module's and Discover's
 * settings, as the daemon declares them, on @pool (nullable). */
static AxisSettings *
store_new(AxisDbPool *pool)
{
	g_autoptr(GError) error = NULL;
	AxisSettings *settings = axis_settings_new();

	g_assert_true(axis_settings_add_table(settings, AXIS_REGION_MODULE_ID, axis_region_setting_table(), &error));
	g_assert_true(axis_settings_add_table(settings, AXIS_MOVIES_MODULE_ID, axis_movies_get_module()->settings,
		&error));
	g_assert_true(axis_settings_add_table(settings, AXIS_TV_MODULE_ID, axis_tv_get_module()->settings, &error));
	g_assert_true(axis_settings_add_table(settings, "discover", axis_discover_get_setting_table(), &error));
	g_assert_no_error(error);
	g_assert_true(axis_settings_load(settings, pool, &error));
	g_assert_no_error(error);
	return settings;
}

static gchar *
joined(
	AxisSettings *settings,
	const gchar  *key
){
	g_auto(GStrv) items = axis_settings_get_string_list(settings, key);

	return g_strjoinv(",", items);
}

static void
assert_list(
	AxisSettings *settings,
	const gchar  *key,
	const gchar  *want
){
	g_autofree gchar *got = joined(settings, key);

	if (g_strcmp0(got, want) != 0)
		g_error("%s is \"%s\", not \"%s\"", key, got, want);
}

/* Spec (region): one region and one list of languages; English and the
 * United States by default; a code that is not a language is refused. */
static void
test_defaults(void)
{
	g_autoptr(AxisSettings) settings = store_new(NULL);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *country = axis_region_country(settings);
	g_auto(GStrv) languages = axis_region_languages(settings);
	AxisSettingProblem *problem = NULL;

	g_assert_cmpstr(country, ==, "US");
	g_assert_cmpstr(axis_region_country_name(country), ==, "United States");
	g_assert_cmpuint(g_strv_length(languages), ==, 1);
	g_assert_cmpstr(languages[0], ==, "en");
	g_assert_true(axis_region_audio_check(settings));

	/* Refused, with the reason; capitals and repeats are read once. */
	g_assert_false(axis_settings_check(settings, AXIS_REGION_SETTING_LANGUAGES, "en\nxq", &problem));
	g_assert_cmpstr(problem->reason, ==, "must be a two-letter language code on each line, such as en, de or fr");
	axis_setting_problem_free(problem);
	g_assert_false(axis_settings_check(settings, AXIS_REGION_SETTING_LANGUAGES, "eng", NULL));
	g_assert_false(axis_settings_check(settings, AXIS_REGION_SETTING_COUNTRY, "XX", NULL));
	g_assert_true(axis_settings_set(settings, AXIS_REGION_SETTING_LANGUAGES, "DE\nen\nde", &error));
	g_assert_no_error(error);
	g_clear_pointer(&languages, g_strfreev);
	languages = axis_region_languages(settings);
	g_assert_cmpuint(g_strv_length(languages), ==, 2);
	g_assert_cmpstr(languages[0], ==, "de");
	g_assert_cmpstr(languages[1], ==, "en");

	/* Without the choice declared: no language, the United States, no check. */
	{
		g_autoptr(AxisSettings) bare = axis_settings_new();
		g_auto(GStrv) none = NULL;
		g_autofree gchar *us = NULL;

		g_assert_true(axis_settings_load(bare, NULL, &error));
		none = axis_region_languages(bare);
		us = axis_region_country(bare);
		g_assert_cmpuint(g_strv_length(none), ==, 0);
		g_assert_cmpstr(us, ==, "US");
		g_assert_false(axis_region_audio_check(bare));
		g_assert_null(axis_region_follow_languages(bare));
		g_assert_null(axis_region_follow_tmdb_language(bare));
	}
}

/* The codes: either ISO 639-2 form is its ISO 639-1 code; what states no
 * language is none; TMDb's and TheTVDB's forms. */
static void
test_codes(void)
{
	const gchar *const en_us[] = { "en", NULL };
	const gchar *const de_en[] = { "de", "en", NULL };
	const gchar *const pt[] = { "pt", NULL };
	const gchar *const zh[] = { "zh", NULL };
	const gchar *const none[] = { NULL };
	gchar *text;

	g_assert_cmpstr(axis_region_language_two("ger"), ==, "de");
	g_assert_cmpstr(axis_region_language_two("deu"), ==, "de");
	g_assert_cmpstr(axis_region_language_two("GER"), ==, "de");
	g_assert_cmpstr(axis_region_language_two("en"), ==, "en");
	g_assert_cmpstr(axis_region_language_two("fra"), ==, "fr");
	g_assert_null(axis_region_language_two("und"));
	g_assert_null(axis_region_language_two("zxx"));
	g_assert_null(axis_region_language_two("mul"));
	g_assert_null(axis_region_language_two(""));
	g_assert_null(axis_region_language_two(NULL));
	g_assert_null(axis_region_language_two("qaa"));
	g_assert_null(axis_region_language_two("english"));
	g_assert_true(axis_region_language_none("UND"));
	g_assert_false(axis_region_language_none("eng"));
	g_assert_cmpstr(axis_region_language_name("jpn"), ==, "Japanese");

	text = axis_region_tmdb_language(en_us, "US");
	g_assert_cmpstr(text, ==, "en-US");
	g_free(text);
	text = axis_region_tmdb_language(de_en, "DE");
	g_assert_cmpstr(text, ==, "de-DE");
	g_free(text);
	/* A region that is not the language's own: the language alone. */
	text = axis_region_tmdb_language(en_us, "DE");
	g_assert_cmpstr(text, ==, "en");
	g_free(text);
	text = axis_region_tmdb_language(pt, "BR");
	g_assert_cmpstr(text, ==, "pt-BR");
	g_free(text);
	text = axis_region_tmdb_language(en_us, "CA");
	g_assert_cmpstr(text, ==, "en-CA");
	g_free(text);
	g_assert_null(axis_region_tmdb_language(none, "US"));

	g_assert_cmpstr(axis_region_tvdb_language(en_us), ==, "eng");
	g_assert_cmpstr(axis_region_tvdb_language(de_en), ==, "deu");
	g_assert_cmpstr(axis_region_tvdb_language(zh), ==, "zho");
	g_assert_null(axis_region_tvdb_language(none));

	text = axis_region_languages_words(de_en, "or");
	g_assert_cmpstr(text, ==, "German or English");
	g_free(text);
	{
		const gchar *const three[] = { "de", "fr", "qaa", NULL };

		text = axis_region_languages_words(three, "and");
		g_assert_cmpstr(text, ==, "German, French, and qaa");
		g_free(text);
	}
}

/* Spec (region): the settings that follow the choice, and a value set by
 * hand that wins. */
static void
test_followers(void)
{
	g_autoptr(AxisSettings) settings = store_new(NULL);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *tmdb = NULL;
	g_autofree gchar *region = NULL;
	g_autofree gchar *tvdb = NULL;

	/* English by default: the release-name checks and Discover want it. */
	assert_list(settings, AXIS_MOVIES_SETTING_LANGUAGES, "en");
	assert_list(settings, AXIS_TV_SETTING_LANGUAGES, "en");
	assert_list(settings, AXIS_DISCOVER_SETTING_LANGUAGES, "en");
	g_assert_cmpstr(axis_settings_follows(settings, AXIS_MOVIES_SETTING_LANGUAGES), ==, AXIS_REGION_SOURCE);
	g_assert_true(axis_settings_is_following(settings, AXIS_TV_SETTING_LANGUAGES));
	tmdb = axis_region_follow_tmdb_language(settings);
	region = axis_region_follow_tmdb_region(settings);
	tvdb = axis_region_follow_tvdb_language(settings);
	g_assert_cmpstr(tmdb, ==, "en-US");
	g_assert_cmpstr(region, ==, "US");
	g_assert_cmpstr(tvdb, ==, "eng");

	/* German first, in Germany: every follower at once. */
	g_assert_true(axis_settings_set(settings, AXIS_REGION_SETTING_COUNTRY, "DE", &error));
	g_assert_true(axis_settings_set(settings, AXIS_REGION_SETTING_LANGUAGES, "de\nen", &error));
	g_assert_no_error(error);
	assert_list(settings, AXIS_MOVIES_SETTING_LANGUAGES, "de,en");
	assert_list(settings, AXIS_TV_SETTING_LANGUAGES, "de,en");
	assert_list(settings, AXIS_DISCOVER_SETTING_LANGUAGES, "de,en");
	g_clear_pointer(&tmdb, g_free);
	g_clear_pointer(&tvdb, g_free);
	tmdb = axis_region_follow_tmdb_language(settings);
	tvdb = axis_region_follow_tvdb_language(settings);
	g_assert_cmpstr(tmdb, ==, "de-DE");
	g_assert_cmpstr(tvdb, ==, "deu");

	/* Set by hand: it wins, and the choice does not change it. */
	g_assert_true(axis_settings_set(settings, AXIS_TV_SETTING_LANGUAGES, "ja", &error));
	g_assert_true(axis_settings_set(settings, AXIS_REGION_SETTING_LANGUAGES, "fr", &error));
	g_assert_no_error(error);
	assert_list(settings, AXIS_TV_SETTING_LANGUAGES, "ja");
	assert_list(settings, AXIS_MOVIES_SETTING_LANGUAGES, "fr");

	/* No language wanted: the followers want none, as before. */
	g_assert_true(axis_settings_set(settings, AXIS_REGION_SETTING_LANGUAGES, "", &error));
	g_assert_no_error(error);
	assert_list(settings, AXIS_MOVIES_SETTING_LANGUAGES, "");
	assert_list(settings, AXIS_DISCOVER_SETTING_LANGUAGES, "");
	g_assert_null(axis_region_follow_tmdb_language(settings));
	g_assert_null(axis_region_follow_tvdb_language(settings));
}

/* ── The migration ──────────────────────────────────────────────── */

typedef struct
{
	AxisTestDb *db;
	AxisDbPool *pool;
} Fixture;

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	memset(fx, 0, sizeof(*fx));
	fx->db = axis_test_db_new();
	if (fx->db != NULL)
		fx->pool = axis_test_jobs_pool(fx->db, 4);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	if (fx->pool != NULL)
		axis_db_pool_free(fx->pool);
	axis_test_db_free(fx->db);
}

AXIS_TEST_DB_CASES(Fixture, fx->db != NULL)

/* The migration's text, from the tree (its name ends "_region_rule.sql"). */
static gchar *
migration_text(void)
{
	g_autoptr(GDir) dir = g_dir_open("data/migrations", 0, NULL);
	const gchar *name;
	gchar *text = NULL;

	g_assert_nonnull(dir);
	while ((name = g_dir_read_name(dir)) != NULL) {
		if (g_str_has_suffix(name, "_region_rule.sql")) {
			g_autofree gchar *path = g_build_filename("data/migrations", name, NULL);

			g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
		}
	}
	g_assert_nonnull(text);
	return text;
}

static gchar *
stored(
	Fixture     *fx,
	const gchar *key
){
	g_autofree gchar *sql = g_strdup_printf("SELECT value::text FROM setting WHERE key = '%s'", key);

	return axis_test_db_query(fx->db, sql);
}

/* Spec (region): an upgrade changes nothing that behaves.  A database with
 * no account when it is migrated (a new installation: the test template)
 * gets nothing stored; one with an account gets no language wanted and the
 * check off, only where nothing is stored; a value stored before stays. */
static void
test_migration(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *sql = migration_text();
	g_autoptr(AxisSettings) settings = NULL;
	gchar *value;

	/* A new installation: nothing written, English and the check on. */
	value = axis_test_db_query(fx->db, "SELECT count(*) FROM setting WHERE key LIKE 'region.%'");
	g_assert_cmpstr(value, ==, "0");
	g_free(value);
	value = axis_test_db_query(fx->db, "SELECT count(*) FROM app_user");
	g_assert_cmpstr(value, ==, "0");
	g_free(value);

	/* The same migration again on a database in use, which stored the region
	 * and a language of its own for TV already. */
	axis_test_db_exec(fx->db, "INSERT INTO app_user (username, password_hash, role) VALUES ('root', "
		"'$argon2id$v=19$m=65536,t=3,p=4$c2FsdHNhbHQ$aGFzaGhhc2hoYXNo', 'admin')");
	axis_test_db_exec(fx->db, "INSERT INTO setting (key, value) VALUES ('region.country', '\"GB\"'),"
		" ('tv.languages', '[\"fr\"]')");
	axis_test_db_exec(fx->db, sql);
	value = stored(fx, AXIS_REGION_SETTING_LANGUAGES);
	g_assert_cmpstr(value, ==, "[]");
	g_free(value);
	value = stored(fx, AXIS_REGION_SETTING_AUDIO);
	g_assert_cmpstr(value, ==, "false");
	g_free(value);
	value = stored(fx, AXIS_REGION_SETTING_COUNTRY);
	g_assert_cmpstr(value, ==, "\"GB\"");
	g_free(value);
	value = stored(fx, AXIS_TV_SETTING_LANGUAGES);
	g_assert_cmpstr(value, ==, "[\"fr\"]");
	g_free(value);
	value = stored(fx, AXIS_MOVIES_SETTING_LANGUAGES);
	g_assert_null(value);

	/* Read so: no language wanted, the check off, every follower as before
	 * (movies: no check), the one set by hand as it was. */
	settings = store_new(fx->pool);
	assert_list(settings, AXIS_MOVIES_SETTING_LANGUAGES, "");
	assert_list(settings, AXIS_DISCOVER_SETTING_LANGUAGES, "");
	assert_list(settings, AXIS_TV_SETTING_LANGUAGES, "fr");
	g_assert_false(axis_region_audio_check(settings));
	g_assert_null(axis_region_follow_tmdb_language(settings));
	g_clear_pointer(&settings, axis_settings_unref);

	/* Run again (a value an administrator chose since): nothing changes. */
	axis_test_db_exec(fx->db, "UPDATE setting SET value = '[\"en\"]' WHERE key = 'region.languages'");
	axis_test_db_exec(fx->db, sql);
	value = stored(fx, AXIS_REGION_SETTING_LANGUAGES);
	g_assert_cmpstr(value, ==, "[\"en\"]");
	g_free(value);

	/* The setup guide may record the new step. */
	axis_test_db_exec(fx->db, "INSERT INTO setup_step (step, choice, changed_by) VALUES ('region', 'skipped', 'root')");
}

/* The flag of a list of languages, in a table. */
static gboolean
chosen_by_name(
	const AxisSettingInfo *table,
	const gchar           *key
){
	guint i;

	for (i = 0; table != NULL && table[i].key != NULL; i++) {
		if (strcmp(table[i].key, key) == 0)
			return table[i].type == AXIS_SETTING_STRING_LIST && (table[i].flags & AXIS_SETTING_LANGUAGES) != 0;
	}
	return FALSE;
}

/* Spec (region-language-names): what a list of languages offers is every
 * language Axis names, once, in the alphabetical order of the names, with
 * the withdrawn codes left out; the lists that follow Region and language
 * are all chosen by name. */
static void
test_choices(void)
{
	const gchar *const *choices = axis_region_language_choices();
	guint n = g_strv_length((gchar **)choices);
	gboolean english = FALSE;
	guint i;

	g_assert_cmpuint(n, >, 150);
	for (i = 0; i < n; i++) {
		const gchar *name = axis_region_language_name(choices[i]);

		g_assert_nonnull(name);
		g_assert_cmpuint(strlen(choices[i]), ==, 2);
		g_assert_cmpstr(axis_region_language_two(choices[i]), ==, choices[i]);
		if (i > 0)
			g_assert_cmpint(g_ascii_strcasecmp(axis_region_language_name(choices[i - 1]), name), <, 0);
		english = english || strcmp(choices[i], "en") == 0;
	}
	g_assert_true(english);
	g_assert_false(g_strv_contains(choices, "iw"));
	g_assert_false(g_strv_contains(choices, "ji"));
	g_assert_false(g_strv_contains(choices, "in"));
	g_assert_cmpstr(axis_region_language_name(choices[0]), ==, "Abkhazian");

	g_assert_true(chosen_by_name(axis_region_setting_table(), AXIS_REGION_SETTING_LANGUAGES));
	g_assert_true(chosen_by_name(axis_movies_get_module()->settings, AXIS_MOVIES_SETTING_LANGUAGES));
	g_assert_true(chosen_by_name(axis_tv_get_module()->settings, AXIS_TV_SETTING_LANGUAGES));
	g_assert_true(chosen_by_name(axis_discover_get_setting_table(), AXIS_DISCOVER_SETTING_LANGUAGES));
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/region/defaults", test_defaults);
	g_test_add_func("/region/codes", test_codes);
	g_test_add_func("/region/choices", test_choices);
	g_test_add_func("/region/followers", test_followers);
	AXIS_TEST_ADD_DB_CASE("/region/migration", Fixture, NULL, test_migration);
	return g_test_run();
}
