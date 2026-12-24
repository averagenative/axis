/*
 * test-compat-folder.c - the acceptance of the unknown playback verdict of a
 * library folder that no media server library maps
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-conversion-api, design.md "A folder no media server maps".)  The
 * verdict is read here through axis_web_conversions_compat_verdict(), the
 * function the replacement's gate calls (G10 of axis-conversion-gates.c),
 * so these tests hold the gate, not only the store.
 */

#include <glib.h>
#include <string.h>

#include "axis-test-compat.h"
#include "axis-test-jobs.h"
#include "compat/axis-compat-report.h"
#include "web/axis-web-conversions.h"

typedef struct
{
	AxisTestCompat *t;
} Fixture;

#define SKIP_WITHOUT_DB(fx) do { if ((fx)->t == NULL) return; } while (0)

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	axis_test_log_init();
	axis_test_log_reset();
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*is offline at*");
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*does not match what is at*");
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*the media server is not the one*");
	fx->t = axis_test_compat_new(TRUE);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	axis_test_compat_free(fx->t);
}

static gint
version_of(
	Fixture     *fx,
	const gchar *slug
){
	g_autofree gchar *sql = g_strdup_printf("SELECT r.number FROM conversion_profile p JOIN conversion_profile_revision r"
		" ON r.id = p.current_revision_id WHERE p.slug = '%s'", slug);
	g_autofree gchar *text = axis_test_db_query(fx->t->lib->db, sql);

	return (gint)g_ascii_strtoll(text, NULL, 10);
}

/* The verdict the gate of a replacement reads, and its acceptance. */
static AxisCompatVerdict
gate_verdict(
	Fixture     *fx,
	gint64       root,
	const gchar *slug,
	gchar      **accepted
){
	return axis_web_conversions_compat_verdict(fx->t->compat, root, slug, accepted);
}

static gchar *
words_today(const gchar *who)
{
	g_autoptr(GDateTime) now = g_date_time_new_now_utc();
	g_autofree gchar *day = g_date_time_format(now, "%Y-%m-%d");

	return g_strdup_printf("%s on %s, for a library folder no media server maps", who, day);
}

static void
new_version(
	Fixture     *fx,
	const gchar *slug
){
	g_autofree gchar *sql = g_strdup_printf(
		"WITH old AS (SELECT r.* FROM conversion_profile_revision r JOIN conversion_profile p"
		"  ON r.id = p.current_revision_id WHERE p.slug = '%s'),"
		" made AS (INSERT INTO conversion_profile_revision (profile_id, number, name, note, definition, hash, origin,"
		"  created_by) SELECT profile_id, number + 1, name, note, definition, hash, origin, created_by FROM old"
		"  RETURNING id, profile_id)"
		" UPDATE conversion_profile p SET current_revision_id = made.id FROM made WHERE p.id = made.profile_id", slug);

	axis_test_db_exec(fx->t->lib->db, sql);
}

/* No media server: unknown with nothing to accept, until the folder itself
 * is accepted; then the gate counts it, for that profile and version only. */
static void
test_accept_unmapped(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *today = NULL;
	gchar *accepted = NULL;
	guint libraries = 99;
	gint version;

	SKIP_WITHOUT_DB(fx);
	version = version_of(fx, "space_saver");
	g_assert_cmpint(version, >=, 1);
	today = words_today("alice");
	g_assert_true(axis_compat_folder_mapped(fx->t->compat, fx->t->s.films_a, &libraries, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(libraries, ==, 0);
	g_assert_cmpint(gate_verdict(fx, fx->t->s.films_a, "space_saver", &accepted), ==, AXIS_VERDICT_UNKNOWN);
	g_assert_null(accepted);

	/* Refused: no person, another version than shown, a profile that does
	 * not apply (audio on a movie folder), a folder that does not exist. */
	g_assert_false(axis_compat_accept_folder(fx->t->compat, fx->t->s.films_a, "space_saver", version, "", &error));
	g_assert_error(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_INVALID);
	g_clear_error(&error);
	g_assert_false(axis_compat_accept_folder(fx->t->compat, fx->t->s.films_a, "space_saver", version + 1, "alice",
		&error));
	g_assert_error(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_INVALID);
	g_clear_error(&error);
	g_assert_false(axis_compat_accept_folder(fx->t->compat, fx->t->s.films_a, "music_space_saver", version, "alice",
		&error));
	g_assert_error(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_NOT_FOUND);
	g_clear_error(&error);
	g_assert_false(axis_compat_accept_folder(fx->t->compat, 999999, "space_saver", version, "alice", &error));
	g_assert_error(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_NOT_FOUND);
	g_clear_error(&error);
	g_assert_cmpint(axis_test_compat_count(fx->t, "compat_folder_acceptance", NULL), ==, 0);

	/* Accepted: the gate passes unknown with the acceptance's words. */
	g_assert_true(axis_compat_accept_folder(fx->t->compat, fx->t->s.films_a, "space_saver", version, "alice",
		&error));
	g_assert_no_error(error);
	g_assert_cmpint(gate_verdict(fx, fx->t->s.films_a, "space_saver", &accepted), ==, AXIS_VERDICT_UNKNOWN);
	g_assert_cmpstr(accepted, ==, today);
	g_clear_pointer(&accepted, g_free);
	/* Another profile, and another folder, are not accepted. */
	g_assert_cmpint(gate_verdict(fx, fx->t->s.films_a, "max_compat", &accepted), ==, AXIS_VERDICT_UNKNOWN);
	g_assert_null(accepted);
	g_assert_cmpint(gate_verdict(fx, fx->t->s.films_b, "space_saver", &accepted), ==, AXIS_VERDICT_UNKNOWN);
	g_assert_null(accepted);

	/* A new version of the profile becomes current: it does not count. */
	new_version(fx, "space_saver");
	g_assert_cmpint(gate_verdict(fx, fx->t->s.films_a, "space_saver", &accepted), ==, AXIS_VERDICT_UNKNOWN);
	g_assert_null(accepted);
	{
		g_autoptr(GPtrArray) list = NULL;

		g_assert_true(axis_compat_folder_acceptances(fx->t->compat, &list, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(list->len, ==, 1);
		g_assert_false(((AxisCompatFolderAcceptance *)g_ptr_array_index(list, 0))->counts);
	}

	/* Accepted again for the new version; withdrawn; withdrawn again is
	 * not found. */
	g_assert_true(axis_compat_accept_folder(fx->t->compat, fx->t->s.films_a, "space_saver", version + 1, "bob",
		&error));
	g_assert_no_error(error);
	g_assert_cmpint(axis_test_compat_count(fx->t, "compat_folder_acceptance", "accepted_by = 'bob'"), ==, 1);
	g_assert_true(axis_compat_withdraw_folder(fx->t->compat, fx->t->s.films_a, "space_saver", &error));
	g_assert_no_error(error);
	g_assert_cmpint(gate_verdict(fx, fx->t->s.films_a, "space_saver", &accepted), ==, AXIS_VERDICT_UNKNOWN);
	g_assert_null(accepted);
	g_assert_false(axis_compat_withdraw_folder(fx->t->compat, fx->t->s.films_a, "space_saver", &error));
	g_assert_error(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_NOT_FOUND);
}

/* Once a media server library maps the folder, its verdict decides: the
 * folder's own acceptance no longer counts, and a new one is refused. */
static void
test_mapped_folder(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisCompatPollSummary summary;
	gchar *accepted = NULL;
	guint libraries = 0;
	gint version;

	SKIP_WITHOUT_DB(fx);
	version = version_of(fx, "space_saver");
	g_assert_true(axis_compat_accept_folder(fx->t->compat, fx->t->s.films_a, "space_saver", version, "alice",
		&error));
	g_assert_no_error(error);

	/* The module on, as when an administrator connects a media server. */
	axis_compat_set_enabled(fx->t->compat, TRUE);
	axis_test_compat_connect(fx->t);
	axis_test_compat_map_standard(fx->t);
	g_assert_true(axis_compat_poll(fx->t->compat, TRUE, NULL, &summary, &error));
	g_assert_no_error(error);
	g_assert_true(axis_compat_folder_mapped(fx->t->compat, fx->t->s.films_a, &libraries, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(libraries, >, 0);
	/* Unknown (no device seen), and the folder's acceptance does not
	 * count: the library's verdict is not accepted. */
	g_assert_cmpint(gate_verdict(fx, fx->t->s.films_a, "space_saver", &accepted), !=, AXIS_VERDICT_SAFE);
	g_assert_null(accepted);
	g_assert_false(axis_compat_accept_folder(fx->t->compat, fx->t->s.films_a, "space_saver", version, "alice",
		&error));
	g_assert_error(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_INVALID);
}

/* Switching Player compatibility off after a library maps the folder does
 * not make the folder look unmapped: a new acceptance is refused, an
 * acceptance given before does not count, and the gate passes nothing. */
static void
test_mapped_module_off(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisCompatPollSummary summary;
	gchar *accepted = NULL;
	guint libraries = 0;
	gint version;

	SKIP_WITHOUT_DB(fx);
	version = version_of(fx, "space_saver");
	/* An acceptance given while no library mapped the folder. */
	g_assert_true(axis_compat_accept_folder(fx->t->compat, fx->t->s.films_a, "space_saver", version, "alice",
		&error));
	g_assert_no_error(error);
	axis_compat_set_enabled(fx->t->compat, TRUE);
	axis_test_compat_connect(fx->t);
	axis_test_compat_map_standard(fx->t);
	g_assert_true(axis_compat_poll(fx->t->compat, TRUE, NULL, &summary, &error));
	g_assert_no_error(error);

	/* Switched off, as on the Modules page. */
	axis_compat_set_enabled(fx->t->compat, FALSE);
	g_assert_true(axis_compat_folder_mapped(fx->t->compat, fx->t->s.films_a, &libraries, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(libraries, >, 0);
	g_assert_cmpint(gate_verdict(fx, fx->t->s.films_a, "space_saver", &accepted), ==, AXIS_VERDICT_UNKNOWN);
	g_assert_null(accepted);
	g_assert_true(axis_compat_withdraw_folder(fx->t->compat, fx->t->s.films_a, "space_saver", &error));
	g_assert_no_error(error);
	g_assert_false(axis_compat_accept_folder(fx->t->compat, fx->t->s.films_a, "space_saver", version, "alice",
		&error));
	g_assert_error(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_INVALID);
	g_clear_error(&error);
	g_assert_cmpint(axis_test_compat_count(fx->t, "compat_folder_acceptance", NULL), ==, 0);

	/* A folder no library maps is still accepted with the module off. */
	g_assert_true(axis_compat_folder_mapped(fx->t->compat, fx->t->s.films_b, &libraries, &error));
	g_assert_no_error(error);
	if (libraries == 0) {
		g_assert_true(axis_compat_accept_folder(fx->t->compat, fx->t->s.films_b, "space_saver", version, "alice",
			&error));
		g_assert_no_error(error);
		g_assert_cmpint(gate_verdict(fx, fx->t->s.films_b, "space_saver", &accepted), ==, AXIS_VERDICT_UNKNOWN);
		g_assert_nonnull(accepted);
		g_clear_pointer(&accepted, g_free);
	}
}

/* With Player compatibility on, a library that maps the folder only in
 * part (a second folder of it on a disk Axis does not manage) gives no
 * verdict for it; the folder is still mapped, and its own acceptance does
 * not count at the gate. */
static void
test_mapped_in_part(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisCompatReport) report = NULL;
	AxisCompatPollSummary summary;
	gchar *accepted = NULL;
	guint libraries = 0;
	guint verdicts = 99;
	gint version;

	SKIP_WITHOUT_DB(fx);
	version = version_of(fx, "space_saver");
	g_assert_true(axis_compat_accept_folder(fx->t->compat, fx->t->s.films_a, "space_saver", version, "alice",
		&error));
	g_assert_no_error(error);
	axis_compat_set_enabled(fx->t->compat, TRUE);
	axis_test_compat_connect(fx->t);
	axis_test_compat_map_standard(fx->t);
	g_assert_true(axis_compat_poll(fx->t->compat, TRUE, NULL, &summary, &error));
	g_assert_no_error(error);
	/* The movie library gains a folder that no path map reaches. */
	axis_test_db_exec(fx->t->lib->db, "UPDATE compat_library SET folders = folders || '/elsewhere/movies'::text "
		"WHERE kind = 'movie'");

	g_assert_true(axis_compat_compute_report(fx->t->compat, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(axis_compat_report_folder_libraries(report, fx->t->s.films_a), >, 0);
	(void)axis_compat_report_root_verdict_accepted(report, fx->t->s.films_a, "space_saver", &verdicts, NULL);
	g_assert_cmpuint(verdicts, ==, 0);
	g_assert_true(axis_compat_folder_mapped(fx->t->compat, fx->t->s.films_a, &libraries, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(libraries, >, 0);
	g_assert_cmpint(gate_verdict(fx, fx->t->s.films_a, "space_saver", &accepted), ==, AXIS_VERDICT_UNKNOWN);
	g_assert_null(accepted);
	g_assert_true(axis_compat_withdraw_folder(fx->t->compat, fx->t->s.films_a, "space_saver", &error));
	g_assert_no_error(error);
	g_assert_false(axis_compat_accept_folder(fx->t->compat, fx->t->s.films_a, "space_saver", version, "alice",
		&error));
	g_assert_error(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_INVALID);
}

/* A folder that is removed takes its acceptance with it. */
static void
test_folder_removed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *sql = NULL;
	gint version;

	SKIP_WITHOUT_DB(fx);
	version = version_of(fx, "space_saver");
	g_assert_true(axis_compat_accept_folder(fx->t->compat, fx->t->s.films_b, "space_saver", version, "alice",
		&error));
	g_assert_no_error(error);
	sql = g_strdup_printf("DELETE FROM library_root WHERE id = %" G_GINT64_FORMAT, fx->t->s.films_b);
	axis_test_db_exec(fx->t->lib->db, sql);
	g_assert_cmpint(axis_test_compat_count(fx->t, "compat_folder_acceptance", NULL), ==, 0);
}

int
main(
	int   argc,
	char *argv[]
){
	g_test_init(&argc, &argv, NULL);

	g_test_add("/compat/folder/accept-unmapped", Fixture, NULL, fixture_setup, test_accept_unmapped,
		fixture_teardown);
	g_test_add("/compat/folder/mapped", Fixture, NULL, fixture_setup, test_mapped_folder, fixture_teardown);
	g_test_add("/compat/folder/mapped-module-off", Fixture, NULL, fixture_setup, test_mapped_module_off,
		fixture_teardown);
	g_test_add("/compat/folder/mapped-in-part", Fixture, NULL, fixture_setup, test_mapped_in_part,
		fixture_teardown);
	g_test_add("/compat/folder/removed", Fixture, NULL, fixture_setup, test_folder_removed, fixture_teardown);

	return g_test_run();
}
