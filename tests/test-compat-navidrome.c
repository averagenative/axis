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
 *
 * And what the review of pull request 205 found, against what a real
 * Navidrome (0.66.0, 0.58.0) was measured to do (design.md, section 10):
 *
 *   /compat/navidrome/burst, many, busy, busy-long   a scan sent while one
 *       runs is dropped by Navidrome: the folders go in one request, after
 *       no scan runs (finding 1)
 *   /compat/navidrome/not-admin*    a user who may not scan fails the test,
 *       and the job's refusal is the server's failure (finding 2)
 *   /compat/navidrome/failing-since the outage is measured from its first
 *       failure (finding 3)
 *   /compat/navidrome/get-key, no-api-keys   the key never goes in an
 *       address, in the test or the job (finding 4)
 *   /compat/navidrome/choose-atomic a refused choice changes nothing (5)
 *   /compat/navidrome/no-libraries  an answer without libraries forgets
 *       nothing (finding 6)
 *   /compat/navidrome/refused-folder, failed-folder, refused-in-a-row
 *       a folder refused counts against itself (finding 7)
 *   /compat/navidrome/budget        a slow Navidrome has a time budget (8)
 *   /compat/navidrome/old-version, not-navidrome   no target is sent to a
 *       server that would scan everything for it (finding 9)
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
#define F_SLOWSCAN 16	/* a scan runs 300 ms, as a real one takes a moment */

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
	/* Without formPost from here on: the libraries were read while it had it
	 * (a key is never sent without it). */
	fx->nd->form_post = (fx->flags & F_GET) == 0;
	if ((fx->flags & F_SLOWSCAN) != 0)
		fx->nd->scan_ms = 300;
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

/* The tokens Axis made of the password for the stand-in: the MD5 of the
 * password and each salt it saw. */
static GPtrArray *
derived_tokens(Fixture *fx)
{
	GPtrArray *tokens = g_ptr_array_new_with_free_func(g_free);
	guint i;

	g_mutex_lock(&fx->nd->lock);
	for (i = 0; i < fx->nd->salts->len; i++) {
		g_autofree gchar *joined = g_strconcat(AXIS_TEST_NAVIDROME_PASSWORD, g_ptr_array_index(fx->nd->salts, i), NULL);

		g_ptr_array_add(tokens, g_compute_checksum_for_string(G_CHECKSUM_MD5, joined, -1));
	}
	g_mutex_unlock(&fx->nd->lock);
	return tokens;
}

/* @secret is in no row of any table of the database and no log line of any
 * level (the audit lines are log lines).  The one row that holds the
 * credential, the setting given for it, is the only one left out. */
static void
assert_kept_nowhere(
	Fixture     *fx,
	const gchar *secret
){
	g_autofree gchar *names = axis_test_db_query(fx->t->lib->db, "SELECT string_agg(quote_ident(tablename), ',' "
		"ORDER BY tablename) FROM pg_tables WHERE schemaname = current_schema()");
	g_auto(GStrv) tables = g_strsplit(names != NULL ? names : "", ",", -1);
	g_autofree gchar *pattern = g_strconcat("*", secret, "*", NULL);
	g_autofree gchar *like = g_strdup_printf("to_jsonb(x)::text LIKE '%%%s%%'", secret);
	guint i;

	g_assert_cmpuint(g_strv_length(tables), >, 10);
	for (i = 0; tables[i] != NULL; i++) {
		g_autofree gchar *table = g_strconcat(tables[i], " x", NULL);
		g_autofree gchar *where = g_strcmp0(tables[i], "setting") == 0
			? g_strdup_printf("%s AND x.key <> '" AXIS_COMPAT_NAVIDROME_TOKEN "'", like) : g_strdup(like);

		if (axis_test_compat_count(fx->t, table, where) != 0)
			g_error("a secret is in the table %s", tables[i]);
	}
	if (axis_test_log_count((GLogLevelFlags)G_LOG_LEVEL_MASK, pattern) != 0)
		g_error("a secret is in a log line");
}

/* Neither the key nor the password nor a token made of the password is kept
 * anywhere (assert_kept_nowhere()), and neither the key nor the password is
 * in any request line the stand-in received: the key never goes in an
 * address, and the password never at all.  A token is in a request line
 * only where the requests are GETs signed in with the token (@token_in_lines). */
static void
assert_credential_stays(
	Fixture  *fx,
	gboolean  token_in_lines
){
	g_autoptr(GPtrArray) tokens = derived_tokens(fx);
	g_autofree gchar *lines = axis_test_navidrome_request_lines(fx->nd);
	g_autofree gchar *transcript = axis_test_plex_transcript(fx->nd->server);
	guint i;

	assert_kept_nowhere(fx, AXIS_TEST_NAVIDROME_KEY);
	assert_kept_nowhere(fx, AXIS_TEST_NAVIDROME_PASSWORD);
	g_assert_null(strstr(lines, AXIS_TEST_NAVIDROME_KEY));
	g_assert_null(strstr(lines, "apiKey"));
	g_assert_null(strstr(transcript, AXIS_TEST_NAVIDROME_PASSWORD));
	for (i = 0; i < tokens->len; i++) {
		const gchar *token = g_ptr_array_index(tokens, i);

		assert_kept_nowhere(fx, token);
		if (!token_in_lines)
			g_assert_null(strstr(lines, token));
	}
}

/* ── Parsers ────────────────────────────────────────────────────── */

static void
test_the_answers_are_read(void)
{
	static const gchar ok[] = "{\"subsonic-response\":{\"status\":\"ok\",\"version\":\"1.16.1\",\"type\":\"navidrome\","
		"\"serverVersion\":\"0.66.0 (759695ae)\",\"openSubsonic\":true}}";
	static const gchar failed[] = "{\"subsonic-response\":{\"status\":\"failed\",\"error\":{\"code\":44,\"message\":\"x\"}}}";
	static const gchar ok_and_error[] = "{\"subsonic-response\":{\"status\":\"ok\",\"error\":{\"code\":0,\"message\":\"x\"}}}";
	static const gchar folders[] = "{\"subsonic-response\":{\"status\":\"ok\",\"musicFolders\":{\"musicFolder\":["
		"{\"id\":1,\"name\":\"Music\"},{\"id\":\"b-2\",\"name\":\"Sample\"},{\"id\":\"a b\",\"name\":\"bad\"},"
		"{\"name\":\"no id\"}]}}}";
	/* What Navidrome never sends, and what is not a list of libraries. */
	static const gchar *const no_folders[] = {
		"{\"subsonic-response\":{\"status\":\"ok\"}}",
		"{\"subsonic-response\":{\"status\":\"ok\",\"musicFolders\":{}}}",
		"{\"subsonic-response\":{\"status\":\"ok\",\"musicFolders\":{\"musicFolder\":{\"id\":1,\"name\":\"Music\"}}}}",
		"{\"subsonic-response\":{\"status\":\"ok\",\"musicFolders\":{\"musicFolder\":[]}}}",
		"{\"subsonic-response\":{\"status\":\"ok\",\"musicFolders\":{\"musicFolder\":[{\"id\":\"a b\"}]}}}",
		NULL
	};
	static const gchar extensions[] = "{\"subsonic-response\":{\"status\":\"ok\",\"openSubsonicExtensions\":["
		"{\"name\":\"formPost\",\"versions\":[1]},{\"name\":\"other\",\"versions\":[1]}]}}";
	static const gchar status[] = "{\"subsonic-response\":{\"status\":\"ok\",\"scanStatus\":{\"scanning\":true,"
		"\"count\":2}}}";
	static const gchar user[] = "{\"subsonic-response\":{\"status\":\"ok\",\"user\":{\"username\":\"axis-sample\","
		"\"adminRole\":false}}}";
	static const gchar token_info[] = "{\"subsonic-response\":{\"status\":\"ok\",\"tokenInfo\":{\"username\":"
		"\"axis-sample\"}}}";
	AxisCompatNavidromeReply reply;
	AxisCompatNavidromeExtensions ext;
	g_autoptr(GPtrArray) list = NULL;
	g_autofree gchar *problem = NULL;
	g_autofree gchar *name = NULL;
	gboolean flag = FALSE;
	guint numbers[3];
	guint i;

	g_assert_true(axis_compat_navidrome_parse_reply(ok, strlen(ok), &reply, NULL));
	g_assert_true(reply.ok);
	g_assert_cmpstr(reply.server_version, ==, "0.66.0 (759695ae)");
	g_assert_true(reply.open_subsonic);
	axis_compat_navidrome_reply_clear(&reply);

	g_assert_true(axis_compat_navidrome_parse_reply(failed, strlen(failed), &reply, NULL));
	g_assert_false(reply.ok);
	g_assert_cmpint(reply.error_code, ==, 44);
	g_assert_true(axis_compat_navidrome_error_is_credential(reply.error_code));
	axis_compat_navidrome_reply_clear(&reply);
	/* "ok" with an error beside it is not ok. */
	g_assert_true(axis_compat_navidrome_parse_reply(ok_and_error, strlen(ok_and_error), &reply, NULL));
	g_assert_false(reply.ok);
	axis_compat_navidrome_reply_clear(&reply);

	g_assert_false(axis_compat_navidrome_parse_reply("<html>", 6, &reply, &problem));
	g_assert_nonnull(problem);
	g_clear_pointer(&problem, g_free);
	g_assert_false(axis_compat_navidrome_parse_reply("{\"other\":1}", 11, &reply, &problem));
	g_clear_pointer(&problem, g_free);

	list = axis_compat_navidrome_parse_folders(folders, strlen(folders), NULL);
	g_assert_nonnull(list);
	g_assert_cmpuint(list->len, ==, 2);
	g_assert_cmpstr(((AxisCompatNavidromeFolder *)g_ptr_array_index(list, 0))->id, ==, "1");
	g_assert_cmpstr(((AxisCompatNavidromeFolder *)g_ptr_array_index(list, 1))->id, ==, "b-2");
	for (i = 0; no_folders[i] != NULL; i++) {
		g_autoptr(GPtrArray) none = axis_compat_navidrome_parse_folders(no_folders[i], strlen(no_folders[i]), &problem);

		g_assert_null(none);
		g_assert_cmpstr(problem, ==, "Navidrome answered without its libraries");
		g_clear_pointer(&problem, g_free);
	}

	g_assert_true(axis_compat_navidrome_parse_extensions(extensions, strlen(extensions), &ext, NULL));
	g_assert_true(ext.form_post);
	g_assert_false(ext.api_key);

	g_assert_true(axis_compat_navidrome_parse_scan_status(status, strlen(status), &flag, NULL));
	g_assert_true(flag);
	g_assert_false(axis_compat_navidrome_parse_scan_status(ok, strlen(ok), &flag, &problem));
	g_clear_pointer(&problem, g_free);
	flag = TRUE;
	g_assert_true(axis_compat_navidrome_parse_user(user, strlen(user), &flag, NULL));
	g_assert_false(flag);
	g_assert_false(axis_compat_navidrome_parse_user(ok, strlen(ok), &flag, &problem));
	g_clear_pointer(&problem, g_free);
	g_assert_true(axis_compat_navidrome_parse_token_info(token_info, strlen(token_info), &name, NULL));
	g_assert_cmpstr(name, ==, "axis-sample");

	/* The versions: 0.59.0 is the first whose startScan takes a target. */
	g_assert_true(axis_compat_navidrome_version_parse("0.66.0 (759695ae)", numbers));
	g_assert_cmpuint(numbers[0], ==, 0);
	g_assert_cmpuint(numbers[1], ==, 66);
	g_assert_cmpuint(numbers[2], ==, 0);
	g_assert_true(axis_compat_navidrome_version_parse("1.2", numbers));
	g_assert_cmpuint(numbers[2], ==, 0);
	g_assert_false(axis_compat_navidrome_version_parse("dev", numbers));
	g_assert_false(axis_compat_navidrome_version_parse(NULL, numbers));
	g_assert_true(axis_compat_navidrome_version_ok("navidrome", "0.59.0"));
	g_assert_true(axis_compat_navidrome_version_ok("navidrome", "0.66.0 (759695ae)"));
	g_assert_true(axis_compat_navidrome_version_ok("navidrome", "1.0.0"));
	g_assert_false(axis_compat_navidrome_version_ok("navidrome", "0.58.0 (9dbe0c18)"));
	g_assert_false(axis_compat_navidrome_version_ok("navidrome", "0.6.0"));
	g_assert_false(axis_compat_navidrome_version_ok("gonic", "0.66.0"));
	g_assert_false(axis_compat_navidrome_version_ok("navidrome", NULL));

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
	 * is in any address Navidrome saw.  It asked first whether a scan ran. */
	lines = axis_test_navidrome_request_lines(fx->nd);
	g_assert_nonnull(strstr(lines, "POST /rest/getScanStatus\nPOST /rest/startScan\n"));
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
	assert_one(fx, "0|true", "SELECT failures || '|' || (failing_since IS NULL) FROM compat_state WHERE server_kind = 'navidrome'");
	assert_credential_stays(fx, FALSE);
}

/* A folder whose name has characters that a form must escape arrives whole,
 * "+" and ":" too (Navidrome splits a target at its first colon). */
static void
test_a_name_with_odd_characters_arrives_whole(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *album = album_in(fx, "Bo Sample & Sons: Ex", "Caf\xc3\xa9 = Ol\xc3\xa9; 100% + 1 (2002)");
	g_autofree gchar *scan = NULL;

	record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	run(fx, TRUE);
	scan = axis_test_navidrome_scan(fx->nd, 0);
	g_assert_cmpstr(scan, ==, "1:/music/Bo Sample & Sons: Ex/Caf\xc3\xa9 = Ol\xc3\xa9; 100% + 1 (2002)");
}

/* Where Navidrome does not offer formPost, a user name and a password go as
 * GETs with Subsonic's token: the token and the salt are in the address (as
 * the protocol defines), the password never, and the token is in nothing Axis
 * keeps. */
static void
test_without_form_post_the_token_goes_as_a_get(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *album = album_in(fx, "Ann Example", "First Light (2001)");
	g_autofree gchar *lines = NULL;
	AxisCompatNotifySummary summary;

	record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.sent, ==, 1);
	lines = axis_test_navidrome_request_lines(fx->nd);
	g_assert_nonnull(strstr(lines, "GET /rest/startScan?u=" AXIS_TEST_NAVIDROME_USER "&t="));
	g_assert_false(axis_test_plex_saw_non_get(fx->nd->server));
	g_assert_cmpuint(axis_test_navidrome_n_scans(fx->nd), ==, 1);
	assert_credential_stays(fx, TRUE);
}

/* Finding 4.  An API key and no formPost: the key would have to go in an
 * address, so nothing with it is sent, by the test or by the job, and the row
 * and the state say why. */
static void
test_a_key_never_goes_in_an_address(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *album = album_in(fx, "Ann Example", "First Light (2001)");
	g_autofree gchar *lines = NULL;
	AxisCompatTestResult result;
	AxisCompatNotifySummary summary;

	memset(&result, 0, sizeof(result));
	axis_compat_test_connection_kind(fx->t->compat, AXIS_COMPAT_KIND_NAVIDROME, NULL, &result);
	g_assert_false(result.ok);
	g_assert_nonnull(strstr(result.message, "does not take requests as a form"));
	axis_compat_test_result_clear(&result);
	record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.sent, ==, 0);
	g_assert_cmpuint(summary.failed, ==, 1);
	g_assert_cmpuint(axis_test_navidrome_n_scans(fx->nd), ==, 0);
	/* Only the question that takes no credential was asked. */
	lines = axis_test_navidrome_request_lines(fx->nd);
	g_assert_null(strstr(lines, "/rest/startScan"));
	g_assert_null(strstr(lines, "/rest/ping"));
	g_assert_cmpuint(fx->nd->credential_in_address, ==, 0);
	assert_one(fx, "t", "SELECT note LIKE 'This Navidrome does not take requests as a form%%' FROM compat_notify "
		"WHERE server_kind = 'navidrome'");
	assert_one(fx, "t", "SELECT failures >= 1 AND last_error IS NOT NULL FROM compat_state WHERE server_kind = 'navidrome'");
	assert_credential_stays(fx, FALSE);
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
	assert_credential_stays(fx, FALSE);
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

/* ── Finding 1: a scan sent while one runs is dropped ───────────── */

/* Navidrome answers "ok" to a startScan while a scan runs, and drops it (as
 * a real one does, 0.66.0).  Three albums filed at once: one request names
 * all three, so that none is dropped, and each is Sent. */
static void
test_a_burst_is_one_request_and_none_is_dropped(Fixture *fx, gconstpointer data)
{
	const gchar *albums[] = { "First Light (2001)", "Second Wind (2003)", "Third Day (2005)", NULL };
	AxisCompatNotifySummary summary;
	guint i;

	for (i = 0; albums[i] != NULL; i++) {
		g_autofree gchar *album = album_in(fx, "Ann Example", albums[i]);

		record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	}
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.sent, ==, 3);
	g_assert_cmpuint(axis_test_navidrome_n_dropped(fx->nd), ==, 0);
	g_assert_cmpuint(axis_test_navidrome_n_scans(fx->nd), ==, 3);
	g_assert_cmpuint(fx->nd->scan_requests, ==, 1);
	for (i = 0; albums[i] != NULL; i++) {
		g_autofree gchar *scan = axis_test_navidrome_scan(fx->nd, i);
		g_autofree gchar *want = g_strdup_printf("1:/music/Ann Example/%s", albums[i]);

		g_assert_cmpstr(scan, ==, want);
	}
}

/* More folders than one request names: the second request waits for the
 * scan of the first to end, and none is dropped. */
static void
test_many_folders_wait_for_the_scan_before(Fixture *fx, gconstpointer data)
{
	AxisCompatNotifySummary summary;
	guint i;

	for (i = 0; i < 60; i++) {
		g_autofree gchar *name = g_strdup_printf("Album %02u (2001)", i);
		g_autofree gchar *album = album_in(fx, "Ann Example", name);

		record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	}
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.sent, ==, 60);
	g_assert_cmpuint(axis_test_navidrome_n_dropped(fx->nd), ==, 0);
	g_assert_cmpuint(axis_test_navidrome_n_scans(fx->nd), ==, 60);
	g_assert_cmpuint(fx->nd->scan_requests, ==, 2);
	/* It asked while the first scan ran (300 ms), and waited. */
	g_assert_cmpuint(fx->nd->status_requests, >=, 3);
}

/* A scan that Axis did not start runs when the run begins (Navidrome's own
 * watcher, or a person): Axis waits for it to end, then sends. */
static void
test_a_scan_already_running_is_waited_for(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *album = album_in(fx, "Ann Example", "First Light (2001)");
	AxisCompatNotifySummary summary;

	record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	axis_test_navidrome_scan_for(fx->nd, 400);
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.sent, ==, 1);
	g_assert_cmpuint(axis_test_navidrome_n_dropped(fx->nd), ==, 0);
	g_assert_cmpuint(axis_test_navidrome_n_scans(fx->nd), ==, 1);
}

/* A scan that runs longer than the run waits for one it did not start: the
 * folder is not sent (it would be dropped), keeps its tries, and waits. */
static void
test_a_long_scan_already_running_defers_the_folder(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *album = album_in(fx, "Ann Example", "First Light (2001)");
	AxisCompatTuning tuning;
	AxisCompatNotifySummary summary;
	gint64 started;

	memset(&tuning, 0, sizeof(tuning));
	tuning.navidrome_busy_wait_ms = 300;
	axis_compat_set_tuning(fx->t->compat, &tuning);
	record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	axis_test_navidrome_scan_for(fx->nd, 60000);
	started = g_get_monotonic_time();
	summary = run(fx, TRUE);
	g_assert_cmpint((g_get_monotonic_time() - started) / 1000, <, 3000);
	g_assert_cmpuint(summary.sent, ==, 0);
	g_assert_cmpuint(summary.failed, ==, 0);
	g_assert_cmpuint(summary.deferred, ==, 1);
	g_assert_cmpuint(axis_test_navidrome_n_dropped(fx->nd), ==, 0);
	g_assert_cmpuint(fx->nd->scan_requests, ==, 0);
	assert_one(fx, "pending|0|true|true", "SELECT state || '|' || attempts || '|' || (note LIKE 'Not sent yet:%%') || '|' ||"
		" (due_at > now()) FROM compat_notify WHERE server_kind = 'navidrome'");
	assert_one(fx, "0", "SELECT failures FROM compat_state WHERE server_kind = 'navidrome'");
	/* Once it is over, the folder goes. */
	axis_test_navidrome_scan_for(fx->nd, 0);
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.sent, ==, 1);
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

/* Finding 3.  The notice of a server that fails measures from the first
 * failure of this run of failures, not from the last request that worked,
 * weeks ago: two failed runs a minute apart are two failures that began now. */
static void
test_an_outage_is_measured_from_its_first_failure(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *album = album_in(fx, "Ann Example", "First Light (2001)");

	/* The last request that worked, 19 days ago. */
	axis_test_db_exec(fx->t->lib->db, "UPDATE compat_state SET last_poll_ok_at = now() - interval '19 days',"
		" started_at = now() - interval '30 days' WHERE server_kind = 'navidrome'");
	axis_test_navidrome_free(fx->nd);
	fx->nd = NULL;
	record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	run(fx, TRUE);
	assert_one(fx, "1|true", "SELECT failures || '|' || (failing_since > now() - interval '1 minute') FROM compat_state "
		"WHERE server_kind = 'navidrome'");
	axis_test_db_exec(fx->t->lib->db, "UPDATE compat_state SET failing_since = failing_since - interval '1 minute'"
		" WHERE server_kind = 'navidrome'");
	run(fx, TRUE);
	/* The second failure keeps when the first began. */
	assert_one(fx, "2|true", "SELECT failures || '|' || (failing_since < now() - interval '50 seconds' AND"
		" failing_since > now() - interval '5 minutes') FROM compat_state WHERE server_kind = 'navidrome'");
	/* An answer ends the run of failures. */
	fx->nd = axis_test_navidrome_new();
	{
		g_autofree gchar *again = axis_test_navidrome_base(fx->nd);

		set_setting(fx, AXIS_COMPAT_NAVIDROME_ADDRESS, again);
	}
	run(fx, TRUE);
	assert_one(fx, "0|true", "SELECT failures || '|' || (failing_since IS NULL) FROM compat_state WHERE server_kind = 'navidrome'");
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

/* Finding 8.  A server that answers every request slowly, short of the
 * deadline: the run stops at its time budget, and what it did not send waits
 * for a later run, its tries kept. */
static void
test_a_slow_server_has_a_time_budget(Fixture *fx, gconstpointer data)
{
	AxisCompatTuning tuning;
	AxisCompatNotifySummary summary;
	gint64 started;
	gint64 took_ms;
	guint i;

	memset(&tuning, 0, sizeof(tuning));
	tuning.navidrome_budget_ms = 500;
	axis_compat_set_tuning(fx->t->compat, &tuning);
	for (i = 0; i < 60; i++) {
		g_autofree gchar *name = g_strdup_printf("Album %02u (2001)", i);
		g_autofree gchar *album = album_in(fx, "Ann Example", name);

		record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	}
	fx->nd->answer_ms = 250;
	started = g_get_monotonic_time();
	summary = run(fx, TRUE);
	took_ms = (g_get_monotonic_time() - started) / 1000;
	/* The extensions, the status and the first scan: about 750 ms; no more
	 * than one request is begun after the budget is spent. */
	g_assert_cmpint(took_ms, <, 2500);
	g_assert_cmpuint(summary.sent, ==, 50);
	g_assert_cmpuint(summary.deferred, ==, 10);
	g_assert_cmpuint(summary.failed, ==, 0);
	assert_one(fx, "10|0", "SELECT count(*) || '|' || max(attempts) FROM compat_notify WHERE server_kind = 'navidrome'"
		" AND state = 'pending' AND note LIKE 'Not sent in this run:%%'");
	assert_one(fx, "0", "SELECT failures FROM compat_state WHERE server_kind = 'navidrome'");
}

/* A server that answers what is not a Subsonic answer fails the row with
 * fixed words and nothing it said. */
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

/* ── Finding 7: a folder refused counts against itself ──────────── */

/* Navidrome refuses the request that names one folder: the request is sent
 * again a folder at a time, the others are Sent, the refused one fails with
 * its own note, and the server is not failing.  At the next run it goes
 * behind a folder that has not failed. */
static void
test_a_refused_folder_fails_alone(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *good = album_in(fx, "Ann Example", "First Light (2001)");
	g_autofree gchar *bad = album_in(fx, "Ann Example", "Bad Album (2002)");
	g_autofree gchar *later = album_in(fx, "Ann Example", "Second Wind (2003)");
	g_autofree gchar *last = NULL;
	AxisCompatNotifySummary summary;

	/* The good one first: which folder of a refused request it was is not
	 * known, and the first is not to be blamed. */
	fx->nd->refuse_target = g_strdup("Bad Album");
	record(fx, good, AXIS_COMPAT_CHANGE_CREATED);
	record(fx, bad, AXIS_COMPAT_CHANGE_CREATED);
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.sent, ==, 1);
	g_assert_cmpuint(summary.failed, ==, 1);
	assert_one(fx, "pending|1|Navidrome answered with an error.", "SELECT state || '|' || attempts || '|' || note FROM "
		"compat_notify WHERE server_kind = 'navidrome' AND folder LIKE '%%Bad Album%%'");
	assert_one(fx, "sent", "SELECT state FROM compat_notify WHERE server_kind = 'navidrome' AND folder LIKE '%%First Light%%'");
	assert_one(fx, "0|true", "SELECT failures || '|' || (last_error IS NULL) FROM compat_state WHERE server_kind = 'navidrome'");
	/* The folder that failed goes behind one that has not. */
	record(fx, later, AXIS_COMPAT_CHANGE_CREATED);
	axis_test_plex_reset_requests(fx->nd->server);
	g_mutex_lock(&fx->nd->lock);
	g_ptr_array_set_size(fx->nd->scans, 0);
	g_mutex_unlock(&fx->nd->lock);
	fx->nd->refuse_target[0] = 'X';	/* "Xad Album": now it is taken */
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.sent, ==, 2);
	last = axis_test_navidrome_scan(fx->nd, 1);
	g_assert_cmpstr(last, ==, "1:/music/Ann Example/Bad Album (2002)");
}

/* An HTTP error for one folder is that folder's failure, not the server's. */
static void
test_an_http_error_for_one_folder_fails_that_folder(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *good = album_in(fx, "Ann Example", "First Light (2001)");
	g_autofree gchar *bad = album_in(fx, "Ann Example", "Bad Album (2002)");
	g_autofree gchar *after = album_in(fx, "Ann Example", "Third Day (2005)");
	AxisCompatNotifySummary summary;

	fx->nd->fail_target = g_strdup("Bad Album");
	record(fx, good, AXIS_COMPAT_CHANGE_CREATED);
	record(fx, bad, AXIS_COMPAT_CHANGE_CREATED);
	record(fx, after, AXIS_COMPAT_CHANGE_CREATED);
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.sent, ==, 2);
	g_assert_cmpuint(summary.failed, ==, 1);
	assert_one(fx, "0", "SELECT count(*) FROM compat_notify WHERE note LIKE 'Not tried:%%'");
	assert_one(fx, "0", "SELECT failures FROM compat_state WHERE server_kind = 'navidrome'");
}

/* Several folders refused one after another: the server is failing, and the
 * rest are not tried. */
static void
test_folders_refused_in_a_row_make_the_server_failing(Fixture *fx, gconstpointer data)
{
	AxisCompatNotifySummary summary;
	guint i;

	fx->nd->refuse_target = g_strdup("Ann Example");
	for (i = 0; i < 5; i++) {
		g_autofree gchar *name = g_strdup_printf("Album %u (2001)", i);
		g_autofree gchar *album = album_in(fx, "Ann Example", name);

		record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	}
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.sent, ==, 0);
	g_assert_cmpuint(summary.failed, ==, 5);
	assert_one(fx, "2", "SELECT count(*) FROM compat_notify WHERE note LIKE 'Not tried: Navidrome refused 3 folders in a row:%%'");
	assert_one(fx, "t", "SELECT failures = 1 AND last_error LIKE 'Navidrome refused 3 folders in a row:%%' FROM compat_state"
		" WHERE server_kind = 'navidrome'");
}

/* ── Finding 2: a user who may not scan ─────────────────────────── */

/* A user that is not an administrator: the scan is refused, the row says so
 * in the words of this code, and that is the server's failure (the state row
 * the notice reads), not one folder's in silence. */
static void
test_a_user_that_may_not_scan_is_told_so(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *album = album_in(fx, "Ann Example", "First Light (2001)");
	g_autofree gchar *second = album_in(fx, "Ann Example", "Second Wind (2003)");
	AxisCompatNotifySummary summary;

	fx->nd->not_admin = TRUE;
	record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	record(fx, second, AXIS_COMPAT_CHANGE_CREATED);
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.failed, ==, 2);
	/* One request for both, refused once. */
	g_assert_cmpuint(axis_test_plex_count(fx->nd->server, "/rest/startScan"), ==, 1);
	assert_one(fx, "2", "SELECT count(*) FROM compat_notify WHERE server_kind = 'navidrome' AND"
		" note LIKE 'Navidrome says that this user may not do that%%'");
	assert_one(fx, "t", "SELECT failures = 1 AND last_error LIKE 'Navidrome says that this user may not do that%%' AND"
		" failing_since IS NOT NULL FROM compat_state WHERE server_kind = 'navidrome'");
}

/* The test of the connection fails plainly for a user who is not an
 * administrator, says what to change in Navidrome, and changes nothing that
 * an earlier test kept. */
static void
test_the_test_fails_for_a_user_who_is_not_an_administrator(Fixture *fx, gconstpointer data)
{
	AxisCompatTestResult result;

	fx->nd->not_admin = TRUE;
	memset(&result, 0, sizeof(result));
	axis_compat_test_connection_kind(fx->t->compat, AXIS_COMPAT_KIND_NAVIDROME, NULL, &result);
	g_assert_false(result.ok);
	if ((fx->flags & F_USER) != 0)
		g_assert_cmpstr(result.message, ==, "Navidrome's user " AXIS_TEST_NAVIDROME_USER " is not an administrator, so "
			"Navidrome would refuse every scan. In Navidrome, open Users, turn on that user's administrator switch, "
			"then test again.");
	else
		g_assert_cmpstr(result.message, ==, "The user that this API key belongs to is not an administrator in "
			"Navidrome, so Navidrome would refuse every scan. In Navidrome, open Users, turn on that user's "
			"administrator switch, then test again.");
	axis_compat_test_result_clear(&result);
	g_assert_cmpuint(axis_test_plex_count(fx->nd->server, "/rest/getMusicFolders"), ==, 0);
	g_assert_cmpint(axis_test_compat_count(fx->t, "navidrome_root", NULL), ==, 1);
	g_assert_cmpint(axis_test_compat_count(fx->t, "navidrome_library", NULL), ==, 2);
	assert_one(fx, "t", "SELECT failures >= 1 FROM compat_state WHERE server_kind = 'navidrome'");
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

/* ── Finding 9: what would scan every library ───────────────────── */

/* Navidrome before 0.59.0 ignores the target and scans every library: the
 * test says which version is needed, and the job sends nothing with the
 * credential. */
static void
test_an_old_navidrome_is_not_asked(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *album = album_in(fx, "Ann Example", "First Light (2001)");
	AxisCompatTestResult result;
	AxisCompatNotifySummary summary;

	g_free(fx->nd->server_version);
	fx->nd->server_version = g_strdup("0.58.0 (9dbe0c18)");
	memset(&result, 0, sizeof(result));
	axis_compat_test_connection_kind(fx->t->compat, AXIS_COMPAT_KIND_NAVIDROME, NULL, &result);
	g_assert_false(result.ok);
	g_assert_cmpstr(result.message, ==, "This Navidrome is version 0.58.0, which scans every library when it is asked "
		"for one folder. Axis needs Navidrome 0.59.0 or later: update Navidrome, then test again.");
	axis_compat_test_result_clear(&result);
	record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.failed, ==, 1);
	g_assert_cmpuint(axis_test_navidrome_n_scans(fx->nd), ==, 0);
	/* Only the question without a credential, once for the test, once for the job. */
	g_assert_cmpuint(axis_test_plex_n_requests(fx->nd->server), ==, 2);
	g_assert_cmpuint(axis_test_plex_count(fx->nd->server, "/rest/getOpenSubsonicExtensions"), ==, 2);
	assert_one(fx, "t", "SELECT note LIKE 'This Navidrome is version 0.58.0,%%' FROM compat_notify WHERE server_kind = 'navidrome'");
}

/* A server that does not say it is Navidrome is not asked either. */
static void
test_a_server_that_is_not_navidrome_is_not_asked(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *album = album_in(fx, "Ann Example", "First Light (2001)");
	AxisCompatTestResult result;

	g_free(fx->nd->server_type);
	fx->nd->server_type = g_strdup("othersonic");
	memset(&result, 0, sizeof(result));
	axis_compat_test_connection_kind(fx->t->compat, AXIS_COMPAT_KIND_NAVIDROME, NULL, &result);
	g_assert_false(result.ok);
	g_assert_nonnull(strstr(result.message, "does not say that it is Navidrome"));
	axis_compat_test_result_clear(&result);
	record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	run(fx, TRUE);
	g_assert_cmpuint(axis_test_navidrome_n_scans(fx->nd), ==, 0);
	g_assert_cmpuint(axis_test_plex_count(fx->nd->server, "/rest/startScan"), ==, 0);
}

/* ── 5.13 The credential is never shown ─────────────────────────── */

/* A credential Navidrome refuses (and which it echoes in its own words):
 * the test of the connection, the notify job, the rows, every table, every
 * log line and every request line have none of it, nor the token made of
 * the password, whichever way the request was made. */
static void
test_the_credential_is_never_shown(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *album = album_in(fx, "Ann Example", "First Light (2001)");
	g_autofree gchar *refused = NULL;
	gboolean by_get = (fx->flags & F_GET) != 0;
	gboolean by_key = (fx->flags & F_USER) == 0;
	AxisCompatTestResult result;
	AxisCompatNotifySummary summary;
	g_autoptr(GPtrArray) rows = NULL;
	g_autoptr(GPtrArray) tokens = NULL;
	g_autoptr(GError) error = NULL;
	guint i;

	/* A key without formPost is never sent: the guard says so instead. */
	refused = g_strdup(by_get && by_key ? "This Navidrome does not take requests as a form" : "Navidrome refused the credential.");
	fx->nd->refuse = TRUE;
	memset(&result, 0, sizeof(result));
	axis_compat_test_connection_kind(fx->t->compat, AXIS_COMPAT_KIND_NAVIDROME, NULL, &result);
	g_assert_false(result.ok);
	g_assert_true(g_str_has_prefix(result.message, refused));
	axis_compat_test_result_clear(&result);

	record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.failed, ==, 1);
	assert_one(fx, "t", "SELECT state = 'pending' AND note LIKE '%s%%' FROM compat_notify WHERE server_kind = 'navidrome'",
		refused);
	/* What the pages list is the same text. */
	g_assert_true(axis_compat_notify_list(fx->t->compat, 10, &rows, &error));
	g_assert_no_error(error);
	tokens = derived_tokens(fx);
	if (!by_key)
		g_assert_cmpuint(tokens->len, >=, 2);
	for (i = 0; i < rows->len; i++) {
		const AxisCompatNotifyInfo *info = g_ptr_array_index(rows, i);
		guint t;

		g_assert_true(info->note == NULL || strstr(info->note, AXIS_TEST_NAVIDROME_PASSWORD) == NULL);
		g_assert_true(info->note == NULL || strstr(info->note, AXIS_TEST_NAVIDROME_KEY) == NULL);
		for (t = 0; t < tokens->len; t++)
			g_assert_true(info->note == NULL || strstr(info->note, g_ptr_array_index(tokens, t)) == NULL);
	}
	/* Every table (the job rows among them), every log line (the audit lines
	 * among them), and every request line. */
	assert_credential_stays(fx, by_get && !by_key);
	{
		g_autofree gchar *key_in_jobs = g_strdup_printf("to_jsonb(j)::text LIKE '%%%s%%'", AXIS_TEST_NAVIDROME_KEY);
		g_autofree gchar *password_in_jobs = g_strdup_printf("to_jsonb(j)::text LIKE '%%%s%%'",
			AXIS_TEST_NAVIDROME_PASSWORD);

		g_assert_cmpint(axis_test_compat_count(fx->t, "job j", key_in_jobs), ==, 0);
		g_assert_cmpint(axis_test_compat_count(fx->t, "job j", password_in_jobs), ==, 0);
	}
}

/* The key, when the server offers no API keys: the test says so and sends
 * nothing that would only be refused, and the job applies the same guard and
 * sends the key nowhere. */
static void
test_a_key_is_not_sent_where_keys_are_not_offered(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *album = album_in(fx, "Ann Example", "First Light (2001)");
	g_autofree gchar *transcript = NULL;
	AxisCompatTestResult result;
	AxisCompatNotifySummary summary;

	fx->nd->api_key = FALSE;
	fx->nd->pings = 0;
	axis_test_plex_reset_requests(fx->nd->server);
	memset(&result, 0, sizeof(result));
	axis_compat_test_connection_kind(fx->t->compat, AXIS_COMPAT_KIND_NAVIDROME, NULL, &result);
	g_assert_false(result.ok);
	g_assert_nonnull(strstr(result.message, "does not offer API keys"));
	g_assert_cmpuint(fx->nd->pings, ==, 0);
	axis_compat_test_result_clear(&result);
	record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.failed, ==, 1);
	transcript = axis_test_plex_transcript(fx->nd->server);
	g_assert_null(strstr(transcript, AXIS_TEST_NAVIDROME_KEY));
	g_assert_null(strstr(transcript, "apiKey"));
	assert_one(fx, "t", "SELECT note LIKE 'Navidrome does not offer API keys%%' FROM compat_notify WHERE server_kind = 'navidrome'");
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
	g_assert_cmpstr(result.version, ==, "0.66.0 (test)");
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

/* Finding 5.  A choice that is refused (a library not listed, a path that is
 * not one) leaves the earlier choice as it was: the folder is still told. */
static void
test_a_refused_choice_changes_nothing(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *album = album_in(fx, "Ann Example", "First Light (2001)");
	g_autofree gchar *problem = NULL;
	g_autoptr(GError) error = NULL;
	AxisCompatNotifySummary summary;

	assert_one(fx, "1|/music", "SELECT n.library_id || '|' || m.server_path FROM navidrome_root n, compat_path_map m"
		" WHERE m.server_kind = 'navidrome'");
	g_assert_false(axis_compat_navidrome_choose(fx->t->compat, fx->t->s.music_a, "9", "/elsewhere", &problem, &error));
	g_assert_nonnull(problem);
	g_clear_error(&error);
	g_clear_pointer(&problem, g_free);
	g_assert_false(axis_compat_navidrome_choose(fx->t->compat, fx->t->s.music_a, "2", "not/absolute", &problem, &error));
	g_assert_nonnull(problem);
	g_clear_error(&error);
	g_clear_pointer(&problem, g_free);
	assert_one(fx, "1|/music", "SELECT n.library_id || '|' || m.server_path FROM navidrome_root n, compat_path_map m"
		" WHERE m.server_kind = 'navidrome'");
	record(fx, album, AXIS_COMPAT_CHANGE_CREATED);
	summary = run(fx, TRUE);
	g_assert_cmpuint(summary.sent, ==, 1);
	/* A good one replaces it, in one piece. */
	g_assert_true(axis_compat_navidrome_choose(fx->t->compat, fx->t->s.music_a, "2", "/srv/music", &problem, &error));
	g_assert_no_error(error);
	assert_one(fx, "2|/srv/music", "SELECT n.library_id || '|' || m.server_path FROM navidrome_root n, compat_path_map m"
		" WHERE m.server_kind = 'navidrome'");
}

/* Finding 6.  "ok" without a list of libraries (or one that is not a list)
 * fails the test and forgets no library and no choice. */
static void
test_an_answer_without_libraries_forgets_nothing(Fixture *fx, gconstpointer data)
{
	static const gchar *const bodies[] = {
		"{\"subsonic-response\":{\"status\":\"ok\",\"type\":\"navidrome\",\"serverVersion\":\"0.66.0\"}}",
		"{\"subsonic-response\":{\"status\":\"ok\",\"musicFolders\":{\"musicFolder\":{\"id\":1,\"name\":\"Music\"}}}}",
		"{\"subsonic-response\":{\"status\":\"ok\",\"musicFolders\":{\"musicFolder\":[]}}}",
		NULL
	};
	guint i;

	for (i = 0; bodies[i] != NULL; i++) {
		AxisCompatTestResult result;

		g_free(fx->nd->folders_body);
		fx->nd->folders_body = g_strdup(bodies[i]);
		memset(&result, 0, sizeof(result));
		axis_compat_test_connection_kind(fx->t->compat, AXIS_COMPAT_KIND_NAVIDROME, NULL, &result);
		g_assert_false(result.ok);
		g_assert_cmpstr(result.message, ==, "Navidrome answered without its libraries.");
		axis_compat_test_result_clear(&result);
		g_assert_cmpint(axis_test_compat_count(fx->t, "navidrome_library", NULL), ==, 2);
		g_assert_cmpint(axis_test_compat_count(fx->t, "navidrome_root", "library_id = '1'"), ==, 1);
	}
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
	ADD("get-fallback", F_GET | F_USER, test_without_form_post_the_token_goes_as_a_get);
	ADD("get-key", F_GET, test_a_key_never_goes_in_an_address);
	ADD("password", F_USER, test_the_password_is_never_sent);
	ADD("not-chosen", F_NOCHOOSE, test_a_folder_without_a_library_is_not_sent);
	ADD("kinds", F_PLEX, test_music_goes_to_every_server_and_films_not_to_navidrome);
	ADD("merged", 0, test_several_changes_to_one_folder_are_one_request);
	ADD("burst", F_SLOWSCAN, test_a_burst_is_one_request_and_none_is_dropped);
	ADD("many", F_SLOWSCAN, test_many_folders_wait_for_the_scan_before);
	ADD("busy", 0, test_a_scan_already_running_is_waited_for);
	ADD("busy-long", 0, test_a_long_scan_already_running_defers_the_folder);
	ADD("down", 0, test_a_server_that_is_down_costs_retries_and_then_a_drop);
	ADD("failing-since", 0, test_an_outage_is_measured_from_its_first_failure);
	ADD("slow", 0, test_a_server_that_never_answers_costs_one_deadline);
	ADD("budget", 0, test_a_slow_server_has_a_time_budget);
	ADD("wrong-answer", 0, test_a_wrong_answer_fails_the_row);
	ADD("refused-folder", 0, test_a_refused_folder_fails_alone);
	ADD("failed-folder", 0, test_an_http_error_for_one_folder_fails_that_folder);
	ADD("refused-in-a-row", 0, test_folders_refused_in_a_row_make_the_server_failing);
	ADD("not-admin", 0, test_a_user_that_may_not_scan_is_told_so);
	ADD("not-admin-test", 0, test_the_test_fails_for_a_user_who_is_not_an_administrator);
	ADD("not-admin-test-password", F_USER, test_the_test_fails_for_a_user_who_is_not_an_administrator);
	ADD("poll", 0, test_the_poll_never_asks_navidrome);
	ADD("old-version", 0, test_an_old_navidrome_is_not_asked);
	ADD("not-navidrome", 0, test_a_server_that_is_not_navidrome_is_not_asked);
	ADD("secret", 0, test_the_credential_is_never_shown);
	ADD("secret-password", F_USER, test_the_credential_is_never_shown);
	ADD("secret-get", F_GET, test_the_credential_is_never_shown);
	ADD("secret-get-password", F_GET | F_USER, test_the_credential_is_never_shown);
	ADD("no-api-keys", 0, test_a_key_is_not_sent_where_keys_are_not_offered);
	ADD("libraries", 0, test_the_connection_test_reads_the_libraries);
	ADD("choose-atomic", 0, test_a_refused_choice_changes_nothing);
	ADD("no-libraries", 0, test_an_answer_without_libraries_forgets_nothing);
#undef ADD
	return g_test_run();
}
