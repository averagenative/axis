/*
 * test-compat-navidrome.c - telling Navidrome which folder of music changed
 * (add-music-module, stage 3): what is recorded and merged, what Navidrome is
 * sent and how, a server that is down, slow or wrong, and where the
 * credential goes
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The server is the stand-in of axis-test-navidrome.h, which answers as the
 * Subsonic API does and checks the credential as it does.  The library is the
 * savings library, whose Music root is what the albums are filed into.
 *
 * Spec scenarios of client-compatibility (music) covered here, with the
 * tasks' numbers:
 *
 *   /compat/navidrome/album-filed   5.10  An album filed
 *   /compat/navidrome/merged        5.11  Several changes to one folder
 *   /compat/navidrome/down          5.12  Navidrome down (and slow, and wrong)
 *   /compat/navidrome/secret        5.13  The credential is never shown
 */

#include <glib.h>
#include <string.h>

#include "axis-test-case.h"
#include "axis-test-compat.h"
#include "axis-test-navidrome.h"
#include "compat/axis-compat-navidrome.h"
#include "compat/axis-compat-navidrome-map.h"
#include "compat/axis-compat-notify.h"
#include "core/axis-http.h"

/* How the stand-in is set up. */
#define F_GET     1	/* it does not offer formPost: requests are GETs */
#define F_USER    2	/* the credential is a user name and a password */
#define F_NOCHOOSE 4	/* no Navidrome library is chosen for the Music folder */
#define F_PLEX    8	/* a Plex is connected too */

typedef struct
{
	AxisTestCompat    *t;
	AxisTestNavidrome *nd;
	gint               flags;
} Fixture;

static void
set_setting(
	Fixture     *fx,
	const gchar *key,
	const gchar *value
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->t->settings, key, value, &error));
	g_assert_no_error(error);
}

static void
connect_navidrome(Fixture *fx)
{
	g_autofree gchar *base = axis_test_navidrome_base(fx->nd);

	set_setting(fx, AXIS_COMPAT_NAVIDROME_ADDRESS, base);
	if ((fx->flags & F_USER) != 0) {
		set_setting(fx, AXIS_COMPAT_NAVIDROME_USER, AXIS_TEST_NAVIDROME_USER);
		set_setting(fx, AXIS_COMPAT_NAVIDROME_TOKEN, AXIS_TEST_NAVIDROME_PASSWORD);
	} else {
		set_setting(fx, AXIS_COMPAT_NAVIDROME_TOKEN, AXIS_TEST_NAVIDROME_KEY);
	}
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *problem = NULL;
	AxisCompatTestResult result;

	fx->flags = GPOINTER_TO_INT(data);
	axis_test_log_init();
	axis_test_log_reset();
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*is offline at*");
	fx->t = axis_test_compat_new(TRUE);
	if (fx->t == NULL)
		return;
	fx->nd = axis_test_navidrome_new();
	fx->nd->form_post = (fx->flags & F_GET) == 0;
	connect_navidrome(fx);
	if ((fx->flags & F_PLEX) != 0)
		axis_test_compat_connect(fx->t);
	/* Navidrome sees /music where Axis has its Music folder. */
	/* The libraries are read by a test of the connection, as the page does it. */
	memset(&result, 0, sizeof(result));
	axis_compat_test_connection_kind(fx->t->compat, AXIS_COMPAT_KIND_NAVIDROME, NULL, &result);
	g_assert_true(result.ok);
	axis_compat_test_result_clear(&result);
	if ((fx->flags & F_NOCHOOSE) == 0) {
		g_assert_true(axis_compat_navidrome_choose(fx->t->compat, fx->t->s.music_a, "1", "/music", &problem,
			&error));
		g_assert_no_error(error);
	}
	axis_test_plex_reset_requests(fx->nd->server);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	axis_test_navidrome_free(fx->nd);
	axis_test_compat_free(fx->t);
	axis_test_log_reset();
}

AXIS_TEST_DB_CASES(Fixture, fx->t != NULL)

/* ── Helpers ────────────────────────────────────────────────────── */

static gchar *
album_in(
	Fixture     *fx,
	const gchar *artist,
	const gchar *album
){
	return g_build_filename(fx->t->s.disk_a, "Music", artist, album, NULL);
}

static void
record(
	Fixture          *fx,
	const gchar      *folder,
	AxisCompatChange  change
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_compat_notify_record(fx->t->lib->pool, fx->t->settings, folder, change, &error));
	g_assert_no_error(error);
}

static AxisCompatNotifySummary
run(
	Fixture  *fx,
	gboolean  force
){
	AxisCompatNotifySummary summary;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_compat_notify_run(fx->t->compat, force, NULL, &summary, &error));
	g_assert_no_error(error);
	return summary;
}

static void
due_now(Fixture *fx)
{
	axis_test_db_exec(fx->t->lib->db,
		"UPDATE compat_notify SET due_at = now() - interval '1 second' WHERE state = 'pending'");
}

static gchar *
one(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static gchar *
one(
	Fixture     *fx,
	const gchar *format,
	...
){
	va_list ap;
	g_autofree gchar *sql = NULL;

	va_start(ap, format);
	sql = g_strdup_vprintf(format, ap);
	va_end(ap);
	return axis_test_db_query(fx->t->lib->db, sql);
}

#define assert_one(fx, expected, ...) \
	G_STMT_START { \
		g_autofree gchar *got_ = one((fx), __VA_ARGS__); \
		g_assert_cmpstr(got_, ==, (expected)); \
	} G_STMT_END

/* Neither the key nor the password nor a token made of it is in a table the
 * daemon keeps, a log line, or a text that was returned. */
static void
assert_credential_stays(
	Fixture     *fx,
	const gchar *secret
){
	static const GLogLevelFlags levels[] = {
		G_LOG_LEVEL_DEBUG, G_LOG_LEVEL_INFO, G_LOG_LEVEL_MESSAGE, G_LOG_LEVEL_WARNING, G_LOG_LEVEL_CRITICAL
	};
	static const gchar *const tables[] = { "compat_notify", "compat_state", "job", "navidrome_library", "navidrome_root",
		"compat_path_map", NULL };
	g_autofree gchar *pattern = g_strconcat("*", secret, "*", NULL);
	g_autofree gchar *like = g_strdup_printf("to_jsonb(x)::text LIKE '%%%s%%'", secret);
	guint i;

	for (i = 0; tables[i] != NULL; i++) {
		g_autofree gchar *table = g_strconcat(tables[i], " x", NULL);

		g_assert_cmpint(axis_test_compat_count(fx->t, table, like), ==, 0);
	}
	for (i = 0; i < G_N_ELEMENTS(levels); i++)
		g_assert_cmpuint(axis_test_log_count(levels[i], pattern), ==, 0);
}

/* ── Parsers ────────────────────────────────────────────────────── */

static void
test_the_answers_are_read(void)
{
	static const gchar ok[] = "{\"subsonic-response\":{\"status\":\"ok\",\"version\":\"1.16.1\",\"type\":\"navidrome\","
		"\"serverVersion\":\"0.99.0-test\",\"openSubsonic\":true}}";
	static const gchar failed[] = "{\"subsonic-response\":{\"status\":\"failed\",\"error\":{\"code\":44,\"message\":\"x\"}}}";
	static const gchar folders[] = "{\"subsonic-response\":{\"status\":\"ok\",\"musicFolders\":{\"musicFolder\":["
		"{\"id\":1,\"name\":\"Music\"},{\"id\":\"b-2\",\"name\":\"Sample\"},{\"id\":\"a b\",\"name\":\"bad\"},"
		"{\"name\":\"no id\"}]}}}";
	static const gchar extensions[] = "{\"subsonic-response\":{\"status\":\"ok\",\"openSubsonicExtensions\":["
		"{\"name\":\"formPost\",\"versions\":[1]},{\"name\":\"other\",\"versions\":[1]}]}}";
	AxisCompatNavidromeReply reply;
	AxisCompatNavidromeExtensions ext;
	g_autoptr(GPtrArray) list = NULL;
	g_autofree gchar *problem = NULL;

	g_assert_true(axis_compat_navidrome_parse_reply(ok, strlen(ok), &reply, NULL));
	g_assert_true(reply.ok);
	g_assert_cmpstr(reply.server_version, ==, "0.99.0-test");
	g_assert_true(reply.open_subsonic);
	axis_compat_navidrome_reply_clear(&reply);

	g_assert_true(axis_compat_navidrome_parse_reply(failed, strlen(failed), &reply, NULL));
	g_assert_false(reply.ok);
	g_assert_cmpint(reply.error_code, ==, 44);
	g_assert_true(axis_compat_navidrome_error_is_credential(reply.error_code));
	axis_compat_navidrome_reply_clear(&reply);

	g_assert_false(axis_compat_navidrome_parse_reply("<html>", 6, &reply, &problem));
	g_assert_nonnull(problem);
	g_clear_pointer(&problem, g_free);
	g_assert_false(axis_compat_navidrome_parse_reply("{\"other\":1}", 11, &reply, &problem));

	list = axis_compat_navidrome_parse_folders(folders, strlen(folders), NULL);
	g_assert_nonnull(list);
	g_assert_cmpuint(list->len, ==, 2);
	g_assert_cmpstr(((AxisCompatNavidromeFolder *)g_ptr_array_index(list, 0))->id, ==, "1");
	g_assert_cmpstr(((AxisCompatNavidromeFolder *)g_ptr_array_index(list, 1))->id, ==, "b-2");

	g_assert_true(axis_compat_navidrome_parse_extensions(extensions, strlen(extensions), &ext, NULL));
	g_assert_true(ext.form_post);
	g_assert_false(ext.api_key);

	/* What a person is told is fixed text: the server's own words never. */
	{
		g_autofree gchar *text = axis_compat_navidrome_error_text(40);

		g_assert_cmpstr(text, ==, "Navidrome refused the credential.");
	}
}

/* ── 5.10 An album filed ────────────────────────────────────────── */

/* Once the album's folder is quiet, Navidrome is asked once to scan it, as it
 * sees it, in a form body with no credential in the address. */
static void
test_an_album_filed_is_told_once_it_is_quiet(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *album = album_in(fx, "Ann Example", "First Light (2001)");
	g_autofree gchar *film = g_build_filename(fx->t->s.disk_a, "Films", "Hearth (1995)", NULL);
	g_autofree gchar *lines = NULL;
	g_autofree gchar *scan = NULL;
	AxisCompatNotifySummary summary;

	record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	record(fx, film, AXIS_COMPAT_CHANGE_CREATED);
	/* A film is not music: Navidrome has no row for it. */
	g_assert_cmpint(axis_test_compat_count(fx->t, "compat_notify", "server_kind = 'navidrome'"), ==, 1);
	assert_one(fx, "0", "SELECT count(*) FROM compat_notify WHERE server_kind = 'navidrome' AND folder LIKE '%%/Films/%%'");

	/* Quiet first: nothing is due, nothing is asked. */
	summary = run(fx, FALSE);
	g_assert_cmpuint(summary.sent, ==, 0);
	g_assert_cmpuint(axis_test_navidrome_n_scans(fx->nd), ==, 0);

	due_now(fx);
	summary = run(fx, FALSE);
	g_assert_cmpuint(summary.sent, ==, 1);
	g_assert_cmpuint(axis_test_navidrome_n_scans(fx->nd), ==, 1);
	scan = axis_test_navidrome_scan(fx->nd, 0);
	g_assert_cmpstr(scan, ==, "1:/music/Ann Example/First Light (2001)");
	/* The scan is a POST of a form to an address with no query: no credential
	 * is in any address Navidrome saw. */
	lines = axis_test_navidrome_request_lines(fx->nd);
	g_assert_nonnull(strstr(lines, "POST /rest/startScan\n"));
	g_assert_null(strstr(lines, "apiKey"));
	g_assert_null(strstr(lines, AXIS_TEST_NAVIDROME_KEY));
	g_assert_cmpuint(fx->nd->credential_in_address, ==, 0);
	assert_one(fx, "sent|1|/music/Ann Example/First Light (2001)",
		"SELECT state || '|' || attempts || '|' || sent_folder FROM compat_notify WHERE server_kind = 'navidrome'");
	/* Nothing asked a second time. */
	axis_test_plex_reset_requests(fx->nd->server);
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.sent, ==, 0);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->nd->server), ==, 0);
	/* The state row the notice reads says that Navidrome answered. */
	assert_one(fx, "0", "SELECT failures FROM compat_state WHERE server_kind = 'navidrome'");
	assert_credential_stays(fx, AXIS_TEST_NAVIDROME_KEY);
}

/* A folder whose name has characters that a form must escape arrives whole. */
static void
test_a_name_with_odd_characters_arrives_whole(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *album = album_in(fx, "Bo Sample & Sons", "Caf\xc3\xa9 = Ol\xc3\xa9; 100% (2002)");
	g_autofree gchar *scan = NULL;

	record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	run(fx, TRUE);
	scan = axis_test_navidrome_scan(fx->nd, 0);
	g_assert_cmpstr(scan, ==, "1:/music/Bo Sample & Sons/Caf\xc3\xa9 = Ol\xc3\xa9; 100% (2002)");
}

/* Where Navidrome does not offer formPost the request is a GET, and the
 * credential, which is in its address then, is in nothing Axis keeps. */
static void
test_without_form_post_the_request_is_a_get(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *album = album_in(fx, "Ann Example", "First Light (2001)");
	g_autofree gchar *lines = NULL;
	AxisCompatNotifySummary summary;

	record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.sent, ==, 1);
	lines = axis_test_navidrome_request_lines(fx->nd);
	g_assert_nonnull(strstr(lines, "GET /rest/startScan?"));
	g_assert_false(axis_test_plex_saw_non_get(fx->nd->server));
	g_assert_cmpuint(axis_test_navidrome_n_scans(fx->nd), ==, 1);
	assert_credential_stays(fx, AXIS_TEST_NAVIDROME_KEY);
}

/* A user name and a password: the password is in no request, only the token
 * made of it and a salt that is new each time. */
static void
test_the_password_is_never_sent(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *first = album_in(fx, "Ann Example", "First Light (2001)");
	g_autofree gchar *second = album_in(fx, "Ann Example", "Second Wind (2003)");
	g_autofree gchar *transcript = NULL;

	record(fx, first, AXIS_COMPAT_CHANGE_CREATED);
	record(fx, second, AXIS_COMPAT_CHANGE_CREATED);
	run(fx, TRUE);
	g_assert_cmpuint(axis_test_navidrome_n_scans(fx->nd), ==, 2);
	transcript = axis_test_plex_transcript(fx->nd->server);
	g_assert_null(strstr(transcript, AXIS_TEST_NAVIDROME_PASSWORD));
	g_assert_nonnull(strstr(transcript, "u=" AXIS_TEST_NAVIDROME_USER));
	g_mutex_lock(&fx->nd->lock);
	g_assert_cmpuint(fx->nd->salts->len, >=, 2);
	g_assert_cmpstr(g_ptr_array_index(fx->nd->salts, 0), !=, g_ptr_array_index(fx->nd->salts, 1));
	g_mutex_unlock(&fx->nd->lock);
	assert_credential_stays(fx, AXIS_TEST_NAVIDROME_PASSWORD);
}

/* A Music folder with no Navidrome library chosen is not sent, and says so. */
static void
test_a_folder_without_a_library_is_not_sent(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *album = album_in(fx, "Ann Example", "First Light (2001)");
	g_autofree gchar *music = g_build_filename(fx->t->s.disk_a, "Music", NULL);
	g_autofree gchar *problem = NULL;
	g_autoptr(GError) error = NULL;
	AxisCompatNotifySummary summary;

	/* Not even where Navidrome sees the folder is known. */
	record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.unmapped, ==, 1);
	assert_one(fx, "t", "SELECT note LIKE '%%Media servers page%%' FROM compat_notify WHERE server_kind = 'navidrome'");
	/* The path is known and no library is chosen for the folder. */
	g_assert_true(axis_compat_path_map_add_kind(fx->t->compat, AXIS_COMPAT_KIND_NAVIDROME, "/music", music, &problem,
		&error));
	axis_test_db_exec(fx->t->lib->db, "DELETE FROM compat_notify");
	record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.unmapped, ==, 1);
	g_assert_cmpuint(axis_test_navidrome_n_scans(fx->nd), ==, 0);
	assert_one(fx, "unmapped", "SELECT state FROM compat_notify WHERE server_kind = 'navidrome'");
	assert_one(fx, "t", "SELECT note LIKE '%%Choose one on the Media servers page%%' FROM compat_notify "
		"WHERE server_kind = 'navidrome'");
}

/* Plex is told of a music folder too, as before; Navidrome is told of music
 * alone. */
static void
test_music_goes_to_every_server_and_films_not_to_navidrome(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *album = album_in(fx, "Ann Example", "First Light (2001)");
	g_autofree gchar *film = g_build_filename(fx->t->s.disk_a, "Films", "Hearth (1995)", NULL);

	record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	record(fx, film, AXIS_COMPAT_CHANGE_CREATED);
	assert_one(fx, "plex|navidrome", "SELECT string_agg(server_kind, '|' ORDER BY server_kind DESC) FROM compat_notify "
		"WHERE folder LIKE '%%/Music/%%'");
	assert_one(fx, "plex", "SELECT string_agg(server_kind, '|') FROM compat_notify WHERE folder LIKE '%%/Films/%%'");
}

/* ── 5.11 Several changes to one folder ─────────────────────────── */

static void
test_several_changes_to_one_folder_are_one_request(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *album = album_in(fx, "Ann Example", "First Light (2001)");

	record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	record(fx, album, AXIS_COMPAT_CHANGE_MODIFIED);
	record(fx, album, AXIS_COMPAT_CHANGE_MODIFIED);
	assert_one(fx, "1|3|created", "SELECT count(*) || '|' || max(events) || '|' || max(change) FROM compat_notify "
		"WHERE server_kind = 'navidrome' AND state = 'pending'");
	due_now(fx);
	run(fx, FALSE);
	g_assert_cmpuint(axis_test_navidrome_n_scans(fx->nd), ==, 1);
}

/* ── 5.12 Navidrome down, slow or wrong ─────────────────────────── */

/* A server that is gone: nothing about the import changes, each folder is
 * tried again after the waits, one request of the batch is made and not one
 * for every folder, and after the last try the row is dropped and the state
 * row that the notice reads says why. */
static void
test_a_server_that_is_down_costs_retries_and_then_a_drop(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *first = album_in(fx, "Ann Example", "First Light (2001)");
	g_autofree gchar *second = album_in(fx, "Ann Example", "Second Wind (2003)");
	AxisCompatNotifySummary summary;
	guint round;

	axis_test_navidrome_free(fx->nd);
	fx->nd = NULL;
	record(fx, first, AXIS_COMPAT_CHANGE_CREATED);
	record(fx, second, AXIS_COMPAT_CHANGE_CREATED);
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.failed, ==, 2);
	g_assert_cmpuint(summary.sent, ==, 0);
	assert_one(fx, "2|1", "SELECT count(*) || '|' || max(attempts) FROM compat_notify WHERE state = 'pending'");
	/* The second was not tried: the first showed that nothing answers. */
	assert_one(fx, "1", "SELECT count(*) FROM compat_notify WHERE note LIKE 'Not tried:%%'");
	for (round = 1; round < AXIS_COMPAT_NOTIFY_MAX_ATTEMPTS; round++) {
		due_now(fx);
		summary = run(fx, FALSE);
	}
	g_assert_cmpuint(summary.dropped, ==, 2);
	assert_one(fx, "2", "SELECT count(*) FROM compat_notify WHERE state = 'dropped' AND note LIKE 'Given up after 6 tries:%%'");
	/* The state row the notice reads. */
	assert_one(fx, "t", "SELECT failures >= 1 AND last_error IS NOT NULL FROM compat_state WHERE server_kind = 'navidrome'");
	/* The import is not held up: recording is still instant and succeeds. */
	record(fx, first, AXIS_COMPAT_CHANGE_MODIFIED);
	assert_one(fx, "1", "SELECT count(*) FROM compat_notify WHERE state = 'pending'");
}

/* A server that takes the connection and never answers costs one deadline
 * for the whole batch, not one for each folder. */
static void
test_a_server_that_never_answers_costs_one_deadline(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *first = album_in(fx, "Ann Example", "First Light (2001)");
	g_autofree gchar *second = album_in(fx, "Ann Example", "Second Wind (2003)");
	g_autofree gchar *third = album_in(fx, "Ann Example", "Third Day (2005)");
	AxisCompatTuning tuning;
	AxisCompatNotifySummary summary;
	gint64 started;
	gint64 took_ms;

	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 400;
	axis_compat_set_tuning(fx->t->compat, &tuning);
	axis_test_plex_route(fx->nd->server, "/rest/getOpenSubsonicExtensions", -1, AXIS_TEST_PLEX_HANG, 200, NULL, 0);
	record(fx, first, AXIS_COMPAT_CHANGE_CREATED);
	record(fx, second, AXIS_COMPAT_CHANGE_CREATED);
	record(fx, third, AXIS_COMPAT_CHANGE_CREATED);
	started = g_get_monotonic_time();
	summary = run(fx, TRUE);
	took_ms = (g_get_monotonic_time() - started) / 1000;
	g_assert_cmpuint(summary.failed, ==, 3);
	g_assert_cmpuint(axis_test_navidrome_n_scans(fx->nd), ==, 0);
	/* One deadline (400 ms) and some slack; three would be over a second. */
	g_assert_cmpint(took_ms, <, 1100);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->nd->server), ==, 1);
}

/* A server that answers what is not a Subsonic answer, or refuses the scan,
 * fails the row with fixed words and nothing it said. */
static void
test_a_wrong_answer_fails_the_row(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *album = album_in(fx, "Ann Example", "First Light (2001)");
	g_autoptr(GBytes) html = g_bytes_new("<html>an error page</html>", 26);
	AxisCompatNotifySummary summary;

	axis_test_plex_route_full(fx->nd->server, "/rest/startScan", 200, "text/html", html, NULL);
	record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.failed, ==, 1);
	assert_one(fx, "pending|Navidrome's answer could not be read as a Subsonic answer.",
		"SELECT state || '|' || note FROM compat_notify WHERE server_kind = 'navidrome'");
}

/* A user that is not an administrator: the scan is refused, and the row says
 * so in the words of this code. */
static void
test_a_user_that_may_not_scan_is_told_so(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *album = album_in(fx, "Ann Example", "First Light (2001)");
	AxisCompatNotifySummary summary;

	fx->nd->not_admin = TRUE;
	record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.failed, ==, 1);
	assert_one(fx, "t", "SELECT note LIKE 'Navidrome says that this user may not do that%%' FROM compat_notify "
		"WHERE server_kind = 'navidrome'");
}

/* The poll never asks Navidrome for sessions, devices or a history. */
static void
test_the_poll_never_asks_navidrome(Fixture *fx, gconstpointer data)
{
	AxisCompatPollSummary summary;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_compat_poll(fx->t->compat, TRUE, NULL, &summary, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->nd->server), ==, 0);
}

/* ── 5.13 The credential is never shown ─────────────────────────── */

/* A credential Navidrome refuses (and which it echoes in its own words):
 * the test of the connection, the notify job, the rows, the state and the
 * log have none of it, whichever way the request was made. */
static void
test_the_credential_is_never_shown(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *album = album_in(fx, "Ann Example", "First Light (2001)");
	const gchar *secret = (fx->flags & F_USER) != 0 ? AXIS_TEST_NAVIDROME_PASSWORD : AXIS_TEST_NAVIDROME_KEY;
	AxisCompatTestResult result;
	AxisCompatNotifySummary summary;
	g_autoptr(GPtrArray) rows = NULL;
	g_autoptr(GError) error = NULL;
	guint i;

	fx->nd->refuse = TRUE;
	memset(&result, 0, sizeof(result));
	axis_compat_test_connection_kind(fx->t->compat, AXIS_COMPAT_KIND_NAVIDROME, NULL, &result);
	g_assert_false(result.ok);
	g_assert_cmpstr(result.message, ==, "Navidrome refused the credential.");
	axis_compat_test_result_clear(&result);

	record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.failed, ==, 1);
	assert_one(fx, "pending|Navidrome refused the credential.",
		"SELECT state || '|' || note FROM compat_notify WHERE server_kind = 'navidrome'");
	/* What the pages list is the same text. */
	g_assert_true(axis_compat_notify_list(fx->t->compat, 10, &rows, &error));
	g_assert_no_error(error);
	for (i = 0; i < rows->len; i++) {
		const AxisCompatNotifyInfo *info = g_ptr_array_index(rows, i);

		g_assert_true(info->note == NULL || strstr(info->note, secret) == NULL);
		g_assert_true(info->note == NULL || strstr(info->note, AXIS_TEST_NAVIDROME_KEY) == NULL);
	}
	assert_credential_stays(fx, secret);
	assert_credential_stays(fx, AXIS_TEST_NAVIDROME_KEY);
	assert_credential_stays(fx, AXIS_TEST_NAVIDROME_PASSWORD);
	/* The stored job holds no argument of it either: the payload of a notify
	 * job is the word force. */
	g_assert_cmpint(axis_test_compat_count(fx->t, "job j", "to_jsonb(j)::text LIKE '%password%'"), ==, 0);
}

/* The key and a refused credential, when the server offers no API keys: the
 * test says so and sends nothing that would only be refused. */
static void
test_a_key_is_not_sent_where_keys_are_not_offered(Fixture *fx, gconstpointer data)
{
	AxisCompatTestResult result;

	fx->nd->api_key = FALSE;
	fx->nd->pings = 0;
	axis_test_plex_reset_requests(fx->nd->server);
	memset(&result, 0, sizeof(result));
	axis_compat_test_connection_kind(fx->t->compat, AXIS_COMPAT_KIND_NAVIDROME, NULL, &result);
	g_assert_false(result.ok);
	g_assert_nonnull(strstr(result.message, "does not offer API keys"));
	g_assert_cmpuint(fx->nd->pings, ==, 0);
	axis_compat_test_result_clear(&result);
}

/* ── The test of the connection and the form's facts ────────────── */

static void
test_the_connection_test_reads_the_libraries(Fixture *fx, gconstpointer data)
{
	AxisCompatNavidromeForm form;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *problem = NULL;
	AxisCompatTestResult result;

	memset(&result, 0, sizeof(result));
	axis_compat_test_connection_kind(fx->t->compat, AXIS_COMPAT_KIND_NAVIDROME, NULL, &result);
	g_assert_true(result.ok);
	g_assert_cmpstr(result.name, ==, "Navidrome, with 2 music libraries");
	g_assert_cmpstr(result.version, ==, "0.99.0-test");
	axis_compat_test_result_clear(&result);
	g_assert_true(axis_compat_navidrome_load_form(fx->t->compat, &form, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(form.libraries->len, ==, 2);
	g_assert_cmpuint(form.roots->len, >=, 1);
	axis_compat_navidrome_form_clear(&form);
	/* A library Navidrome did not list cannot be chosen. */
	g_assert_false(axis_compat_navidrome_choose(fx->t->compat, fx->t->s.music_a, "9", "/music", &problem, &error));
	g_assert_nonnull(problem);
	g_clear_error(&error);
	/* Nor a Film folder. */
	g_clear_pointer(&problem, g_free);
	g_assert_false(axis_compat_navidrome_choose(fx->t->compat, fx->t->s.films_a, "1", "/films", &problem, &error));
	g_assert_nonnull(problem);
	g_clear_error(&error);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
#define ADD(name, flags, func) \
	AXIS_TEST_ADD_DB_CASE("/compat/navidrome/" name, Fixture, GINT_TO_POINTER(flags), func)
	g_test_add_func("/compat/navidrome/parsers", test_the_answers_are_read);
	ADD("album-filed", 0, test_an_album_filed_is_told_once_it_is_quiet);
	ADD("odd-name", 0, test_a_name_with_odd_characters_arrives_whole);
	ADD("get-fallback", F_GET, test_without_form_post_the_request_is_a_get);
	ADD("password", F_USER, test_the_password_is_never_sent);
	ADD("not-chosen", F_NOCHOOSE, test_a_folder_without_a_library_is_not_sent);
	ADD("kinds", F_PLEX, test_music_goes_to_every_server_and_films_not_to_navidrome);
	ADD("merged", 0, test_several_changes_to_one_folder_are_one_request);
	ADD("down", 0, test_a_server_that_is_down_costs_retries_and_then_a_drop);
	ADD("slow", 0, test_a_server_that_never_answers_costs_one_deadline);
	ADD("wrong-answer", 0, test_a_wrong_answer_fails_the_row);
	ADD("not-admin", 0, test_a_user_that_may_not_scan_is_told_so);
	ADD("poll", 0, test_the_poll_never_asks_navidrome);
	ADD("secret", 0, test_the_credential_is_never_shown);
	ADD("secret-password", F_USER, test_the_credential_is_never_shown);
	ADD("secret-get", F_GET, test_the_credential_is_never_shown);
	ADD("no-api-keys", 0, test_a_key_is_not_sent_where_keys_are_not_offered);
	ADD("libraries", 0, test_the_connection_test_reads_the_libraries);
#undef ADD
	return g_test_run();
}
