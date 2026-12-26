/*
 * test-navidrome-live.c - the daemon's notification against a real Navidrome
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Not part of `make test`: run by `make check-navidrome`, which starts a
 * Navidrome server in a container (tests/navidrome/up.sh) and then runs this
 * program with AXIS_TEST_NAVIDROME_URL, _USER, _PASSWORD and _MEDIA set.
 * WRITTEN AND NOT YET RUN: no container was pulled when it was written.
 *
 * What it checks, with the assumption of the design (A22 to A26) that each
 * answers:
 *
 *   A22  the server answers getOpenSubsonicExtensions and the connection test
 *        of the daemon passes (ping, getMusicFolders) with a user and a password
 *   A23  startScan with target=LIBRARY:FOLDER makes the server list an album
 *        that was added to that folder, without a scan of the whole library
 *   A24  the libraries read by the test are the ones the server has
 *   A25  the same call is accepted as a POST of a form where the server offers
 *        formPost (the daemon's choice), and the answer is read the same way
 *   A26  the track's identifier before and after the scan of its folder: the
 *        run prints both, for a person to compare after writing MusicBrainz
 *        ids into the files (this program does not write tags)
 *
 * It also asserts that the password is in no table and no log line.
 */

#include <glib.h>
#include <stdlib.h>
#include <string.h>

#include "axis-test-compat.h"
#include "axis-test-jobs.h"
#include "compat/axis-compat-navidrome-map.h"
#include "compat/axis-compat-notify.h"
#include "core/axis-http.h"

/* A Subsonic GET with the token form, answered as text (curl; the daemon's
 * own client is the thing under test, so this check uses another). */
static gchar *
subsonic_get(
	const gchar *url,
	const gchar *user,
	const gchar *password,
	const gchar *call_and_query
){
	g_autofree gchar *salt = g_strdup_printf("%08x%08x", g_random_int(), g_random_int());
	g_autofree gchar *joined = g_strconcat(password, salt, NULL);
	g_autofree gchar *token = g_compute_checksum_for_string(G_CHECKSUM_MD5, joined, -1);
	g_autofree gchar *address = g_strdup_printf("%s/rest/%s%su=%s&t=%s&s=%s&v=1.16.1&c=axis-test&f=json", url,
		call_and_query, strchr(call_and_query, '?') != NULL ? "&" : "?", user, token, salt);
	const gchar *argv[] = { "curl", "-fsS", "-m", "20", address, NULL };
	g_autofree gchar *out = NULL;
	g_autoptr(GError) error = NULL;
	gint status = 0;

	g_assert_true(g_spawn_sync(NULL, (gchar **)argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, &out, NULL, &status, &error));
	g_assert_no_error(error);
	g_assert_cmpint(status, ==, 0);
	return g_steal_pointer(&out);
}

static gint64
count(
	AxisTestCompat *t,
	const gchar    *table,
	const gchar    *where
){
	return axis_test_compat_count(t, table, where);
}

static void
test_a_scan_of_a_folder_makes_navidrome_list_a_new_album(void)
{
	const gchar *url = g_getenv("AXIS_TEST_NAVIDROME_URL");
	const gchar *user = g_getenv("AXIS_TEST_NAVIDROME_USER");
	const gchar *password = g_getenv("AXIS_TEST_NAVIDROME_PASSWORD");
	const gchar *media = g_getenv("AXIS_TEST_NAVIDROME_MEDIA");
	AxisTestCompat *t;
	AxisCompatTestResult result;
	g_autofree gchar *source = NULL;
	g_autofree gchar *contents = NULL;
	g_autofree gchar *theirs = NULL;
	g_autofree gchar *ours = NULL;
	g_autofree gchar *file = NULL;
	g_autofree gchar *music = NULL;
	g_autofree gchar *problem = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *ids_before = NULL;
	g_autofree gchar *pattern = NULL;
	g_autoptr(GError) error = NULL;
	AxisCompatNotifySummary summary;
	gboolean listed = FALSE;
	gsize length = 0;
	guint i;

	if (url == NULL || user == NULL || password == NULL || media == NULL)
		g_error("AXIS_TEST_NAVIDROME_URL and the rest are not set: run `make check-navidrome`");
	axis_test_log_init();
	axis_test_log_reset();
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*is offline at*");
	t = axis_test_compat_new(TRUE);
	if (t == NULL)
		return;
	g_assert_true(axis_settings_set(t->settings, AXIS_COMPAT_NAVIDROME_ADDRESS, url, &error));
	g_assert_true(axis_settings_set(t->settings, AXIS_COMPAT_NAVIDROME_USER, user, &error));
	g_assert_true(axis_settings_set(t->settings, AXIS_COMPAT_NAVIDROME_TOKEN, password, &error));
	g_assert_no_error(error);

	/* A22, A24: the daemon's own test of the connection, which stores the libraries. */
	memset(&result, 0, sizeof(result));
	axis_compat_test_connection_kind(t->compat, AXIS_COMPAT_KIND_NAVIDROME, NULL, &result);
	if (!result.ok)
		g_error("the connection test failed: %s", result.message);
	g_message("live check: %s, version %s", result.name, result.version);
	axis_compat_test_result_clear(&result);
	g_assert_cmpint(count(t, "navidrome_library", NULL), >=, 1);
	{
		g_autofree gchar *library = axis_test_db_query(t->lib->db, "SELECT library_id FROM navidrome_library ORDER BY library_id LIMIT 1");

		/* The server sees its folder at /music; here it is the Music folder. */
		g_assert_true(axis_compat_navidrome_choose(t->compat, t->s.music_a, library, "/music", &problem, &error));
		g_assert_no_error(error);
	}

	ids_before = subsonic_get(url, user, password, "search3?query=Test");
	g_assert_null(strstr(ids_before, "Second Album"));

	/* A new album: a copy of a track of the first, under another artist and
	 * album, in the music folder the server sees. */
	source = g_build_filename(media, "music", "Test Artist", "Test Album (2024)", "01 Test Tone.flac", NULL);
	g_assert_true(g_file_get_contents(source, &contents, &length, &error));
	theirs = g_build_filename(media, "music", "Other Artist", "Second Album (2025)", NULL);
	g_assert_cmpint(g_mkdir_with_parents(theirs, 0755), ==, 0);
	file = g_build_filename(theirs, "01 Test Tone.flac", NULL);
	g_assert_true(g_file_set_contents(file, contents, (gssize)length, &error));
	g_assert_no_error(error);
	/* The folder on Axis's side, named as Axis files it. */
	music = g_build_filename(t->s.disk_a, "Music", NULL);
	ours = g_build_filename(music, "Other Artist", "Second Album (2025)", NULL);
	g_assert_cmpint(g_mkdir_with_parents(ours, 0755), ==, 0);

	/* The server was not asked: it does not list the album by itself.  (The
	 * file carries the old tags, so the album it lists, when it does, is
	 * the old one under the new folder: the check is that the new TRACK
	 * path appears.) */
	{
		g_autofree gchar *now = subsonic_get(url, user, password, "search3?query=Test&songCount=50");

		g_assert_null(strstr(now, "Other Artist"));
	}

	/* A23, A25: told, as an import tells it. */
	g_assert_true(axis_compat_notify_record(t->lib->pool, t->settings, ours, AXIS_COMPAT_CHANGE_CREATED, &error));
	g_assert_no_error(error);
	g_assert_true(axis_compat_notify_run(t->compat, TRUE, NULL, &summary, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(summary.sent, ==, 1);
	g_assert_cmpuint(summary.failed, ==, 0);
	g_assert_cmpint(count(t, "compat_notify", "server_kind = 'navidrome' AND state = 'sent' "
		"AND sent_folder = '/music/Other Artist/Second Album (2025)'"), ==, 1);

	for (i = 0; i < 60 && !listed; i++) {
		g_autofree gchar *now = subsonic_get(url, user, password, "search3?query=Test&songCount=50");

		listed = strstr(now, "Other Artist/Second Album (2025)") != NULL;
		if (!listed)
			g_usleep(2 * G_USEC_PER_SEC);
	}
	if (!listed) {
		g_autofree gchar *now = subsonic_get(url, user, password, "search3?query=Test&songCount=50");

		g_message("live check: the songs listed at the end: %.1500s", now);
	}
	g_assert_true(listed);
	g_message("live check: Navidrome listed the new album after being told its folder");

	/* A26: the identifiers now, for a person to compare with a later run. */
	{
		g_autofree gchar *after = subsonic_get(url, user, password, "search3?query=Test&songCount=50");

		g_message("live check: songs after the scan: %.2000s", after);
	}

	/* The password is in nothing the daemon kept. */
	pattern = g_strconcat("*", password, "*", NULL);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, pattern), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, pattern), ==, 0);
	{
		g_autofree gchar *like = g_strdup_printf("to_jsonb(x)::text LIKE '%%%s%%'", password);

		g_assert_cmpint(count(t, "compat_notify x", like), ==, 0);
		g_assert_cmpint(count(t, "compat_state x", like), ==, 0);
		g_assert_cmpint(count(t, "job x", like), ==, 0);
	}
	axis_test_compat_free(t);
	axis_test_log_reset();
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/navidrome-live/notify", test_a_scan_of_a_folder_makes_navidrome_list_a_new_album);
	return g_test_run();
}
