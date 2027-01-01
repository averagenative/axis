/*
 * test-download.c - the downloads layer against the fixture kind's fake
 * client, a real database and a real volume in a scratch directory
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (downloaders):
 *   Test (a wrong secret: authentication refused, the secret not shown)
 *   Someone else's download; Removal of an unknown download
 *   Crash while sending (both windows, by injected faults, and a lost
 *     answer): never a second send
 *   Completed; Failed; Client unreachable
 *   Unmapped path; Outside every volume
 *   Redirect (nothing sent to the other address), and secrets and session
 *     cookies in no log line and no table but their own
 * and tasks 5.1 to 5.6 of add-downloader-core.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-download.h"
#include "axis-test-jobs.h"
#include "axis-test-library.h"
#include "axis-test-storage.h"
#include "download/axis-download.h"
#include "download/axis-download-bencode.h"
#include "download/axis-download-deluge.h"
#include "download/axis-download-private.h"
#include "download/axis-download-qbittorrent.h"
#include "download/axis-download-sabnzbd.h"
#include "modules/books/axis-books-source-private.h"
#include "youtube/axis-youtube.h"

#define PASSWORD AXIS_TEST_DOWNLOAD_PASSWORD
#define MAGNET_HASH "0123456789abcdef0123456789abcdef01234567"
#define MAGNET "magnet:?xt=urn:btih:" MAGNET_HASH "&dn=Some.Film.2020.1080p"

typedef struct
{
	AxisTestLibrary      *t;
	AxisTestDownloadFake *fake;
	AxisDownloads        *downloads;
	gchar                *disk;
	gint64                volume_id;
	gint64                client_id;
} Fixture;

static AxisDownloads *
layer_new(Fixture *fx)
{
	AxisDownloads *downloads = axis_downloads_new(fx->t->pool, fx->t->storage, NULL);
	AxisDownloadTuning tuning;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_downloads_add_kind(downloads, axis_test_download_kind(AXIS_DOWNLOAD_TORRENT), &error));
	g_assert_true(axis_downloads_add_kind(downloads, axis_test_download_kind(AXIS_DOWNLOAD_USENET), &error));
	g_assert_no_error(error);
	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 1500;
	axis_downloads_set_tuning(downloads, &tuning);
	return downloads;
}

static gint64
add_client(
	Fixture     *fx,
	const gchar *name,
	const gchar *kind,
	const gchar *address,
	const gchar *secret
){
	AxisDownloadClientSpec spec;
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	memset(&spec, 0, sizeof(spec));
	spec.name = name;
	spec.kind = kind;
	spec.address = address;
	spec.priority = AXIS_DOWNLOAD_PRIORITY_HIGH;
	spec.enabled = TRUE;
	spec.secret = secret;
	/* (A kind whose client deletes no files needs its folder.) */
	spec.downloads_folder = g_strcmp0(kind, "testpeers") == 0 ? "/peers" : NULL;
	(void)axis_downloads_save_client(fx->downloads, 0, &spec, &id, &error);
	g_assert_no_error(error);
	g_assert_cmpint(id, >, 0);
	return id;
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *base = NULL;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	fx->t = axis_test_library_new(4);
	if (fx->t == NULL)
		return;
	fx->disk = axis_test_library_disk(fx->t, "disk1");
	fx->volume_id = axis_test_library_add_volume(fx->t, fx->disk, "Disk one");
	fx->fake = axis_test_download_fake_new(PASSWORD);
	fx->downloads = layer_new(fx);
	base = axis_test_download_fake_base(fx->fake);
	fx->client_id = add_client(fx, "Torrents", "fixture", base, PASSWORD);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	if (fx->t == NULL)
		return;
	axis_downloads_unref(fx->downloads);
	axis_test_download_fake_free(fx->fake);
	g_free(fx->disk);
	axis_test_library_free(fx->t);
	axis_test_log_reset();
}

AXIS_TEST_DB_CASES(Fixture, fx->t != NULL)

static gchar *
q(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static gchar *
q(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	va_list ap;

	va_start(ap, format);
	sql = g_strdup_vprintf(format, ap);
	va_end(ap);
	return axis_test_db_query(fx->t->db, sql);
}

static void
assert_q(
	Fixture     *fx,
	const gchar *expected,
	const gchar *sql
){
	g_autofree gchar *value = axis_test_db_query(fx->t->db, sql);

	if (g_strcmp0(value, expected) != 0)
		g_error("%s: expected %s, got %s", sql, expected != NULL ? expected : "NULL", value != NULL ? value : "NULL");
}

static gint64
add_magnet(
	Fixture     *fx,
	const gchar *magnet,
	const gchar *name
){
	AxisDownloadRequest request;
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	memset(&request, 0, sizeof(request));
	request.protocol = AXIS_DOWNLOAD_TORRENT;
	request.magnet = magnet;
	request.release_name = name;
	request.title_label = "Some Film (2020)";
	request.module = "movies";
	g_assert_true(axis_downloads_add(fx->downloads, &request, &id, &error));
	g_assert_no_error(error);
	g_assert_cmpint(id, >, 0);
	return id;
}

static AxisDownloadPollReport
poll(Fixture *fx)
{
	AxisDownloadPollReport report;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_downloads_poll_client(fx->downloads, fx->client_id, NULL, &report, &error));
	g_assert_no_error(error);
	return report;
}

static gchar *
state_of(
	Fixture *fx,
	gint64   id
){
	return q(fx, "SELECT state FROM download WHERE id = %" G_GINT64_FORMAT, id);
}

static void
assert_state(
	Fixture     *fx,
	gint64       id,
	const gchar *state
){
	g_autofree gchar *now = state_of(fx, id);

	g_assert_cmpstr(now, ==, state);
}

/* Messages logged at any level that match @pattern. */
static guint
logged(const gchar *pattern)
{
	static const GLogLevelFlags levels[] = {
		G_LOG_LEVEL_ERROR, G_LOG_LEVEL_CRITICAL, G_LOG_LEVEL_WARNING, G_LOG_LEVEL_MESSAGE, G_LOG_LEVEL_INFO,
		G_LOG_LEVEL_DEBUG
	};
	guint n = 0;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(levels); i++)
		n += axis_test_log_count(levels[i], pattern);
	return n;
}

/* The restarted daemon: a new layer on the same database.  A record left
 * 'sending' by the old one is made older than the reconciliation wait. */
static void
restart(Fixture *fx)
{
	axis_downloads_unref(fx->downloads);
	fx->downloads = layer_new(fx);
	axis_test_db_exec(fx->t->db, "UPDATE download SET created_at = now() - interval '1 hour' WHERE state = 'sending'");
}

/* ── Clients ────────────────────────────────────────────────────── */

static void
test_client_secret_is_kept_apart(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDownloadClientInfo) client = NULL;
	g_autoptr(GError) error = NULL;
	AxisDownloadClientSpec spec;
	g_autofree gchar *base = axis_test_download_fake_base(fx->fake);

	g_assert_true(axis_downloads_get_client(fx->downloads, fx->client_id, &client, &error));
	g_assert_true(client->secret_set);
	g_assert_cmpstr(client->category, ==, "axis");
	g_assert_cmpstr(client->kind, ==, "fixture");
	g_assert_true(client->plain_http);
	g_assert_cmpint(client->priority, ==, AXIS_DOWNLOAD_PRIORITY_HIGH);
	/* Only in its own table. */
	assert_q(fx, "0", "SELECT count(*) FROM download_client c WHERE to_jsonb(c)::text LIKE '%" PASSWORD "%'");
	assert_q(fx, "1", "SELECT count(*) FROM download_client_secret WHERE secret = '" PASSWORD "'");

	/* An edit without a secret keeps it. */
	memset(&spec, 0, sizeof(spec));
	spec.name = "Torrents renamed";
	spec.address = base;
	spec.category = "axis-films";
	spec.priority = AXIS_DOWNLOAD_PRIORITY_LOW;
	spec.enabled = TRUE;
	spec.secret = "";
	g_assert_true(axis_downloads_save_client(fx->downloads, fx->client_id, &spec, NULL, &error));
	g_assert_no_error(error);
	assert_q(fx, "1", "SELECT count(*) FROM download_client_secret WHERE secret = '" PASSWORD "'");
	assert_q(fx, "axis-films", "SELECT category FROM download_client");

	/* Refusals say which field, never what was typed. */
	spec.address = "ftp://secret-host-name/";
	g_assert_false(axis_downloads_save_client(fx->downloads, fx->client_id, &spec, NULL, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID);
	g_assert_null(strstr(error->message, "secret-host-name"));
	g_clear_error(&error);
	spec.address = base;
	spec.category = "has space";
	g_assert_false(axis_downloads_save_client(fx->downloads, fx->client_id, &spec, NULL, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID);
	g_clear_error(&error);
	spec.category = NULL;
	spec.secret = "with\na line break";
	g_assert_false(axis_downloads_save_client(fx->downloads, fx->client_id, &spec, NULL, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID);
	g_assert_null(strstr(error->message, "line break"));
	g_clear_error(&error);
	spec.secret = NULL;
	spec.kind = "fixture";
	spec.name = "Torrents renamed";
	g_assert_false(axis_downloads_save_client(fx->downloads, 0, &spec, NULL, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_EXISTS);
	g_clear_error(&error);
	spec.kind = "nosuchkind";
	spec.name = "Another";
	g_assert_false(axis_downloads_save_client(fx->downloads, 0, &spec, NULL, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID);
}

static void
test_client_test(Fixture *fx, gconstpointer data)
{
	AxisDownloadTestResult result;
	g_autoptr(AxisDownloadClientInfo) client = NULL;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_downloads_test_client(fx->downloads, fx->client_id, &result, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(result.version, ==, "Fixture 1.0");
	g_assert_cmpint(result.category_exists, ==, 1);
	axis_download_test_result_clear(&result);
	g_assert_true(axis_downloads_get_client(fx->downloads, fx->client_id, &client, &error));
	g_assert_cmpint(client->state, ==, AXIS_DOWNLOAD_CLIENT_OK);
	g_assert_cmpstr(client->version, ==, "Fixture 1.0");
	g_assert_cmpint(client->category_exists, ==, 1);
	g_assert_cmpint(client->last_contact_us, >, 0);
}

/* Spec: Test (a wrong secret) */
static void
test_client_test_with_a_wrong_secret(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *base = axis_test_download_fake_base(fx->fake);
	gint64 id = add_client(fx, "Wrong", "fixture", base, "not-the-password-6a7e");
	g_autoptr(AxisDownloadClientInfo) client = NULL;
	g_autoptr(GError) error = NULL;
	AxisDownloadTestResult result;

	g_assert_true(axis_downloads_test_client(fx->downloads, id, &result, &error));
	g_assert_no_error(error);
	g_assert_nonnull(strstr(result.note, "The API key or password was refused"));
	g_assert_null(strstr(result.note, "not-the-password-6a7e"));
	axis_download_test_result_clear(&result);
	g_assert_true(axis_downloads_get_client(fx->downloads, id, &client, &error));
	g_assert_cmpint(client->state, ==, AXIS_DOWNLOAD_CLIENT_REFUSED);
	g_assert_nonnull(strstr(client->state_message, "The API key or password was refused"));
	g_assert_null(strstr(client->state_message, "not-the-password-6a7e"));
	g_assert_cmpuint(logged("*not-the-password-6a7e*"), ==, 0);
}

/* ── Adding ─────────────────────────────────────────────────────── */

static void
test_add_a_magnet(Fixture *fx, gconstpointer data)
{
	gint64 id = add_magnet(fx, MAGNET, "Some.Film.2020.1080p");
	g_autofree gchar *fake_id = axis_test_download_fake_last_id(fx->fake);
	g_autofree gchar *category = axis_test_download_fake_last_add_field(fx->fake, "category");
	g_autofree gchar *priority = axis_test_download_fake_last_add_field(fx->fake, "priority");
	g_autofree gchar *ref = q(fx, "SELECT client_ref FROM download WHERE id = %" G_GINT64_FORMAT, id);
	g_autoptr(AxisDownloadInfo) info = NULL;
	g_autoptr(GError) error = NULL;

	assert_state(fx, id, "queued");
	g_assert_cmpstr(ref, ==, fake_id);
	g_assert_cmpstr(category, ==, "axis");
	g_assert_cmpstr(priority, ==, "high");
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "add", NULL), ==, 1);
	g_assert_true(axis_downloads_get(fx->downloads, id, &info, &error));
	g_assert_cmpstr(info->info_hash, ==, MAGNET_HASH);
	g_assert_cmpstr(info->title_label, ==, "Some Film (2020)");
	g_assert_cmpstr(info->module, ==, "movies");
	g_assert_cmpstr(info->client_name, ==, "Torrents");

	/* The same torrent at the same client again is refused here. */
	{
		AxisDownloadRequest request;
		g_autoptr(GError) again = NULL;

		memset(&request, 0, sizeof(request));
		request.protocol = AXIS_DOWNLOAD_TORRENT;
		request.magnet = "magnet:?xt=urn:btih:" MAGNET_HASH;
		request.release_name = "Some.Film.2020.1080p";
		g_assert_false(axis_downloads_add(fx->downloads, &request, NULL, &again));
		g_assert_error(again, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_EXISTS);
		g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "add", NULL), ==, 1);
	}
}

static void
test_add_a_torrent_file(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *hash = NULL;
	g_autoptr(GBytes) torrent = axis_test_download_torrent("Another.Film.2019", &hash);
	g_autofree gchar *stored = NULL;
	g_autofree gchar *file_name = NULL;
	g_autoptr(GError) error = NULL;
	AxisDownloadRequest request;
	gint64 id = 0;

	memset(&request, 0, sizeof(request));
	request.protocol = AXIS_DOWNLOAD_TORRENT;
	request.file = torrent;
	/* No name: the torrent's own. */
	g_assert_true(axis_downloads_add(fx->downloads, &request, &id, &error));
	g_assert_no_error(error);
	stored = q(fx, "SELECT info_hash || ' ' || release_name || ' ' || source FROM download WHERE id = %" G_GINT64_FORMAT,
		id);
	g_assert_true(g_str_has_prefix(stored, hash));
	g_assert_true(g_str_has_suffix(stored, " Another.Film.2019 file"));
	file_name = axis_test_download_fake_last_add_field(fx->fake, "file_name");
	g_assert_cmpstr(file_name, ==, "Another.Film.2019.torrent");
}

/* Task 5.6: magnet validation; an oversized upload; not a torrent. */
static void
test_add_refuses_what_cannot_be_sent(Fixture *fx, gconstpointer data)
{
	static const gchar *const bad[] = {
		"magnet:?xt=urn:sha1:0123456789abcdef0123456789abcdef01234567",
		"magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef0123456",	/* 39 */
		"magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef012345678",	/* 41 */
		"magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef0123456g",
		"magnet:?xt=urn:btih:" MAGNET_HASH "&dn=has space",
		"magnet:?xt=urn:btih:" MAGNET_HASH "&dn=<script>",
		"http://example.test/a.torrent",
		"",
		NULL
	};
	AxisDownloadRequest request;
	g_autoptr(GError) error = NULL;
	gsize big = AXIS_DOWNLOAD_MAX_RELEASE_BYTES + 1;
	g_autoptr(GBytes) oversized = g_bytes_new_take(g_malloc0(big), big);
	g_autoptr(GBytes) not_torrent = g_bytes_new_static("<nzb></nzb>", 11);
	guint i;

	memset(&request, 0, sizeof(request));
	request.protocol = AXIS_DOWNLOAD_TORRENT;
	request.release_name = "Name";
	for (i = 0; bad[i] != NULL; i++) {
		request.magnet = bad[i];
		g_assert_false(axis_downloads_add(fx->downloads, &request, NULL, &error));
		g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID);
		g_clear_error(&error);
	}
	{
		gchar *long_magnet = g_strdup_printf("magnet:?xt=urn:btih:%s&tr=%s", MAGNET_HASH, "");
		GString *grown = g_string_new(long_magnet);

		while (grown->len <= AXIS_DOWNLOAD_MAGNET_MAX)
			g_string_append(grown, "x");
		request.magnet = grown->str;
		g_assert_false(axis_downloads_add(fx->downloads, &request, NULL, &error));
		g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID);
		g_clear_error(&error);
		g_string_free(grown, TRUE);
		g_free(long_magnet);
	}
	request.magnet = NULL;
	request.file = oversized;
	g_assert_false(axis_downloads_add(fx->downloads, &request, NULL, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID);
	g_clear_error(&error);
	request.file = not_torrent;
	g_assert_false(axis_downloads_add(fx->downloads, &request, NULL, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID);
	g_clear_error(&error);
	/* A Usenet release: no client takes it. */
	request.protocol = AXIS_DOWNLOAD_USENET;
	g_assert_false(axis_downloads_add(fx->downloads, &request, NULL, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_NO_CLIENT);
	g_clear_error(&error);
	/* For the torrent client, by its id: the other kind of release. */
	request.client_id = fx->client_id;
	g_assert_false(axis_downloads_add(fx->downloads, &request, NULL, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID);
	g_clear_error(&error);
	/* Nothing was recorded and nothing reached the client. */
	assert_q(fx, "0", "SELECT count(*) FROM download");
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "add", NULL), ==, 0);
	g_assert_cmpuint(axis_test_plex_n_requests(axis_test_download_fake_server(fx->fake)), ==, 0);

	/* Valid forms: a base32 hash, and further parameters. */
	g_assert_true(axis_download_magnet_parse("magnet:?xt=urn:btih:MFRGGZDFMFRGGZDFMFRGGZDFMFRGGZDF", NULL, NULL));
	g_assert_true(axis_download_magnet_parse("MAGNET:?xt=urn:btih:" MAGNET_HASH "&dn=A.B&tr=udp%3A%2F%2Ft:80", NULL,
		NULL));
}

/* ── Axis touches only its own (5.1) ────────────────────────────── */

/* Spec: Someone else's download; Removal of an unknown download */
static void
test_only_axis_downloads_are_touched(Fixture *fx, gconstpointer data)
{
	AxisDownloadPollReport report;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *ref = NULL;
	gint64 id;

	/* Added by a person, in another category; and by another program in
	 * Axis's own category. */
	axis_test_download_fake_put(fx->fake, "manual-1", "Holiday.Videos", "manual", NULL, "downloading", 1000, 10,
		NULL, NULL);
	axis_test_download_fake_put(fx->fake, "radarr-1", "Other.Film.2018", "axis", NULL, "downloading", 1000, 10,
		NULL, NULL);
	id = add_magnet(fx, MAGNET, "Some.Film.2020.1080p");
	ref = q(fx, "SELECT client_ref FROM download WHERE id = %" G_GINT64_FORMAT, id);
	axis_test_download_fake_set(fx->fake, ref, "downloading", 1000000000, NULL, NULL);

	report = poll(fx);
	g_assert_true(report.reached);
	g_assert_cmpuint(report.listed, ==, 2);	/* Axis's category only */
	g_assert_cmpuint(report.ignored, ==, 1);	/* the other program's, unrecorded */
	assert_state(fx, id, "downloading");
	assert_q(fx, "1", "SELECT count(*) FROM download");
	assert_q(fx, "0", "SELECT count(*) FROM download WHERE client_ref IN ('manual-1', 'radarr-1') OR "
		"release_name IN ('Holiday.Videos', 'Other.Film.2018')");

	/* Removal by an identifier Axis did not add: refused, nothing sent. */
	g_assert_false(axis_downloads_remove_ref(fx->downloads, fx->client_id, "manual-1", TRUE, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_NOT_FOUND);
	g_clear_error(&error);
	g_assert_false(axis_downloads_remove_ref(fx->downloads, fx->client_id, "radarr-1", TRUE, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_NOT_FOUND);
	g_clear_error(&error);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", NULL), ==, 0);

	/* Its own: removed. */
	g_assert_true(axis_downloads_remove_ref(fx->downloads, fx->client_id, ref, TRUE, &error));
	g_assert_no_error(error);
	assert_state(fx, id, "removed");
	g_assert_false(axis_test_download_fake_has(fx->fake, ref));
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", ref), ==, 1);

	/* The others, untouched throughout. */
	poll(fx);
	poll(fx);
	poll(fx);
	poll(fx);
	g_assert_true(axis_test_download_fake_has(fx->fake, "manual-1"));
	g_assert_true(axis_test_download_fake_has(fx->fake, "radarr-1"));
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", NULL), ==, 1);
	assert_q(fx, "1", "SELECT count(*) FROM download");
	assert_state(fx, id, "removed");
}

/* ── Sent once (5.2) ────────────────────────────────────────────── */

/* Spec: Crash while sending (stopped after recording, before sending) */
static void
test_crash_before_sending_is_never_sent(Fixture *fx, gconstpointer data)
{
	AxisDownloadRequest request;
	AxisDownloadPollReport report;
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	axis_downloads_set_fault(fx->downloads, AXIS_DOWNLOAD_FAULT_AFTER_RECORD);
	memset(&request, 0, sizeof(request));
	request.protocol = AXIS_DOWNLOAD_TORRENT;
	request.magnet = MAGNET;
	request.release_name = "Some.Film.2020.1080p";
	g_assert_false(axis_downloads_add(fx->downloads, &request, &id, &error));
	g_assert_cmpint(id, >, 0);
	assert_state(fx, id, "sending");
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "add", NULL), ==, 0);

	/* A young 'sending' record is left alone by the old daemon... */
	axis_downloads_set_fault(fx->downloads, AXIS_DOWNLOAD_FAULT_NONE);
	report = poll(fx);
	g_assert_cmpuint(report.not_found, ==, 0);
	assert_state(fx, id, "sending");

	/* ...and reconciled by the restarted one: the client never had it. */
	restart(fx);
	report = poll(fx);
	g_assert_cmpuint(report.not_found, ==, 1);
	assert_state(fx, id, "failed");
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "add", NULL), ==, 0);
	g_assert_cmpuint(axis_test_download_fake_n_items(fx->fake), ==, 0);
	poll(fx);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "add", NULL), ==, 0);
}

/* Spec: Crash while sending (stopped after sending, before recording) */
static void
test_crash_after_sending_is_adopted(Fixture *fx, gconstpointer data)
{
	AxisDownloadRequest request;
	AxisDownloadPollReport report;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *fake_id = NULL;
	g_autofree gchar *ref = NULL;
	gint64 id = 0;

	axis_downloads_set_fault(fx->downloads, AXIS_DOWNLOAD_FAULT_AFTER_SEND);
	memset(&request, 0, sizeof(request));
	request.protocol = AXIS_DOWNLOAD_TORRENT;
	request.magnet = MAGNET;
	request.release_name = "Some.Film.2020.1080p";
	g_assert_false(axis_downloads_add(fx->downloads, &request, &id, &error));
	assert_state(fx, id, "sending");
	assert_q(fx, NULL, "SELECT client_ref FROM download");
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "add", NULL), ==, 1);
	fake_id = axis_test_download_fake_last_id(fx->fake);

	restart(fx);
	report = poll(fx);
	g_assert_cmpuint(report.adopted, ==, 1);
	g_assert_cmpuint(report.not_found, ==, 0);
	assert_state(fx, id, "queued");
	ref = q(fx, "SELECT client_ref FROM download WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_cmpstr(ref, ==, fake_id);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "add", NULL), ==, 1);
	g_assert_cmpuint(axis_test_download_fake_n_items(fx->fake), ==, 1);
}

/* A Usenet release has no hash: it is matched by its name. */
static void
test_lost_answer_is_matched_by_name(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *base = axis_test_download_fake_base(fx->fake);
	gint64 nzb_client = add_client(fx, "Usenet", "fixturenzb", base, PASSWORD);
	g_autoptr(GBytes) nzb = g_bytes_new_static("<?xml version=\"1.0\"?><nzb/>", 27);
	AxisDownloadRequest request;
	AxisDownloadPollReport report;
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	/* The client takes it and the answer never comes. */
	axis_test_download_fake_set_mode(fx->fake, AXIS_TEST_DOWNLOAD_ADD_HANGS);
	memset(&request, 0, sizeof(request));
	request.protocol = AXIS_DOWNLOAD_USENET;
	request.file = nzb;
	request.release_name = "Some.Series.S01E01.720p";
	g_assert_false(axis_downloads_add(fx->downloads, &request, &id, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNCERTAIN);
	assert_state(fx, id, "sending");
	axis_test_download_fake_set_mode(fx->fake, AXIS_TEST_DOWNLOAD_NORMAL);

	axis_test_db_exec(fx->t->db, "UPDATE download SET created_at = now() - interval '1 hour'");
	g_assert_true(axis_downloads_poll_client(fx->downloads, nzb_client, NULL, &report, &error));
	g_assert_cmpuint(report.adopted, ==, 1);
	assert_state(fx, id, "queued");
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "add", NULL), ==, 1);
}

static void
test_refused_and_unsent_are_failed(Fixture *fx, gconstpointer data)
{
	AxisDownloadRequest request;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *problem = NULL;
	AxisTestPlex *closed = axis_test_plex_new();
	g_autofree gchar *closed_base = axis_test_plex_base(closed);
	gint64 down_client;
	gint64 id = 0;

	axis_test_download_fake_set_mode(fx->fake, AXIS_TEST_DOWNLOAD_ADD_REFUSED);
	memset(&request, 0, sizeof(request));
	request.protocol = AXIS_DOWNLOAD_TORRENT;
	request.magnet = MAGNET;
	request.release_name = "Some.Film.2020.1080p";
	g_assert_false(axis_downloads_add(fx->downloads, &request, &id, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_REFUSED);
	g_clear_error(&error);
	assert_state(fx, id, "failed");
	problem = q(fx, "SELECT problem FROM download WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_true(g_str_has_prefix(problem, "Not sent: "));

	/* A client that cannot be reached at all: nothing went out. */
	axis_test_plex_free(closed);
	down_client = add_client(fx, "Down", "fixture", closed_base, PASSWORD);
	request.client_id = down_client;
	request.magnet = "magnet:?xt=urn:btih:" "1111111111111111111111111111111111111111";
	g_assert_false(axis_downloads_add(fx->downloads, &request, &id, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNREACHABLE);
	assert_state(fx, id, "failed");
}

/* ── Tracking (5.3, 5.4) ────────────────────────────────────────── */

static gint64
active_download(
	Fixture  *fx,
	gchar   **ref
){
	gint64 id = add_magnet(fx, MAGNET, "Some.Film.2020.1080p");

	*ref = q(fx, "SELECT client_ref FROM download WHERE id = %" G_GINT64_FORMAT, id);
	axis_test_download_fake_set(fx->fake, *ref, "downloading", 1600000000, NULL, NULL);
	poll(fx);
	assert_state(fx, id, "downloading");
	return id;
}

static void
add_map(
	Fixture     *fx,
	const gchar *prefix,
	const gchar *rel
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_downloads_add_path_map(fx->downloads, fx->client_id, prefix, fx->volume_id, rel, &error));
	g_assert_no_error(error);
}

/* Spec: Completed */
static void
test_completed_with_its_location(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *ref = NULL;
	g_autofree gchar *place = g_build_filename(fx->disk, "downloads", "complete", "Some.Film.2020.1080p", NULL);
	g_autofree gchar *file = g_build_filename(place, "film.mkv", NULL);
	g_autoptr(AxisDownloadInfo) info = NULL;
	g_autoptr(GError) error = NULL;
	AxisDownloadPollReport report;
	gint64 id = active_download(fx, &ref);

	axis_test_storage_mkdir(place);
	axis_test_storage_write(file, "film");
	add_map(fx, "/data/downloads", "downloads");
	axis_test_download_fake_set(fx->fake, ref, "completed", 4000000000, "/data/downloads/complete/Some.Film.2020.1080p",
		NULL);
	report = poll(fx);
	g_assert_cmpuint(report.completed, ==, 1);
	assert_state(fx, id, "completed");
	g_assert_true(axis_downloads_get(fx->downloads, id, &info, &error));
	g_assert_cmpint(info->volume_id, ==, fx->volume_id);
	g_assert_cmpstr(info->rel_path, ==, "downloads/complete/Some.Film.2020.1080p");
	g_assert_cmpstr(info->volume_name, ==, "Disk one");
	g_assert_cmpfloat(axis_download_info_progress(info), ==, 1.0);
	g_assert_cmpint(info->completed_us, >, 0);
	g_assert_null(info->problem);
	/* What was at the place when it completed, for its leftover later. */
	{
		GStatBuf st;
		g_autofree gchar *expected = NULL;
		g_autofree gchar *recorded = q(fx, "SELECT location_inode FROM download WHERE id = %" G_GINT64_FORMAT, id);

		g_assert_cmpint(g_lstat(place, &st), ==, 0);
		expected = g_strdup_printf("%" G_GUINT64_FORMAT, (guint64)st.st_ino);
		g_assert_cmpstr(recorded, ==, expected);
	}
}

/* Spec: Failed */
static void
test_failed_with_the_clients_reason(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *ref = NULL;
	g_autofree gchar *message = NULL;
	gint64 id = active_download(fx, &ref);
	AxisDownloadPollReport report;

	axis_test_download_fake_set(fx->fake, ref, "failed", 1600000000, NULL, "Out of disk space\n(at the client)");
	report = poll(fx);
	g_assert_cmpuint(report.failed, ==, 1);
	assert_state(fx, id, "failed");
	message = q(fx, "SELECT message FROM download WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_cmpstr(message, ==, "Out of disk space (at the client)");
}

/* Task 5.3 / Spec: Client unreachable */
static void
test_client_down_fails_nothing(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *ref = NULL;
	g_autofree gchar *seen_before = NULL;
	g_autofree gchar *seen_after = NULL;
	g_autoptr(AxisDownloadInfo) info = NULL;
	g_autoptr(AxisDownloadClientInfo) client = NULL;
	g_autoptr(GError) error = NULL;
	AxisDownloadPollReport report;
	gint64 id = active_download(fx, &ref);
	guint i;

	seen_before = q(fx, "SELECT seen_at FROM download WHERE id = %" G_GINT64_FORMAT, id);
	axis_test_download_fake_set_mode(fx->fake, AXIS_TEST_DOWNLOAD_DOWN);
	for (i = 0; i < 4; i++) {
		report = poll(fx);
		g_assert_false(report.reached);
	}
	assert_state(fx, id, "downloading");
	assert_q(fx, "1600000000", "SELECT done_bytes FROM download");
	assert_q(fx, "0", "SELECT missing_polls FROM download");
	seen_after = q(fx, "SELECT seen_at FROM download WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_cmpstr(seen_before, ==, seen_after);
	g_assert_true(axis_downloads_get_client(fx->downloads, fx->client_id, &client, &error));
	g_assert_cmpint(client->state, ==, AXIS_DOWNLOAD_CLIENT_UNREACHABLE);
	g_assert_true(g_str_has_prefix(client->state_message, "Not answering: "));
	/* Its age is what the page shows: the client's last contact and the
	 * record's last sighting stay where they were. */
	g_assert_true(axis_downloads_get(fx->downloads, id, &info, &error));
	g_assert_cmpint(info->client_state, ==, AXIS_DOWNLOAD_CLIENT_UNREACHABLE);
	g_assert_cmpint(info->seen_us, >, 0);
	g_assert_cmpint(info->client_contact_us, >, 0);
	g_clear_pointer(&info, axis_download_info_free);
	g_clear_pointer(&client, axis_download_client_info_free);

	/* Back: tracking goes on from where it was. */
	axis_test_download_fake_set_mode(fx->fake, AXIS_TEST_DOWNLOAD_NORMAL);
	axis_test_download_fake_set(fx->fake, ref, "downloading", 2000000000, NULL, NULL);
	report = poll(fx);
	g_assert_true(report.reached);
	assert_q(fx, "2000000000", "SELECT done_bytes FROM download");
	g_assert_true(axis_downloads_get_client(fx->downloads, fx->client_id, &client, &error));
	g_assert_cmpint(client->state, ==, AXIS_DOWNLOAD_CLIENT_OK);
	g_assert_null(client->state_message);
}

static void
test_gone_after_several_polls(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *ref = NULL;
	gint64 id = active_download(fx, &ref);
	AxisDownloadPollReport report;

	axis_test_download_fake_drop(fx->fake, ref);
	poll(fx);
	assert_state(fx, id, "downloading");
	poll(fx);
	assert_state(fx, id, "downloading");
	report = poll(fx);
	g_assert_cmpuint(report.gone, ==, 1);
	assert_state(fx, id, "gone");
	/* A record that is gone cannot be removed. */
	{
		g_autoptr(GError) error = NULL;

		g_assert_false(axis_downloads_remove(fx->downloads, id, FALSE, &error));
		g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID);
	}
}

/* Stalled: a flag on a torrent that has not grown for stall_after, not a
 * state; growing again clears it. */
static void
test_stalled_is_a_flag(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *ref = NULL;
	gint64 id = active_download(fx, &ref);

	poll(fx);
	assert_q(fx, "f", "SELECT stalled FROM download");
	/* No growth for longer than the default hour. */
	axis_test_db_exec(fx->t->db, "UPDATE download SET progress_at = now() - interval '2 hours'");
	poll(fx);
	assert_q(fx, "t", "SELECT stalled FROM download");
	assert_state(fx, id, "downloading");
	axis_test_download_fake_set(fx->fake, ref, "downloading", 1700000000, NULL, NULL);
	poll(fx);
	assert_q(fx, "f", "SELECT stalled FROM download");
	assert_state(fx, id, "downloading");
}

/* Task 5.4 / Spec: Unmapped path; Outside every volume */
static void
test_path_mapping(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *ref = NULL;
	g_autofree gchar *outside = axis_test_storage_dir_new();
	g_autofree gchar *links = g_build_filename(fx->disk, "links", NULL);
	g_autofree gchar *link = g_build_filename(links, "Some.Film.2020.1080p", NULL);
	g_autofree gchar *real = g_build_filename(fx->disk, "downloads", "Some.Film.2020.1080p", NULL);
	g_autoptr(AxisDownloadClientInfo) client = NULL;
	g_autoptr(AxisDownloadInfo) info = NULL;
	g_autoptr(GError) error = NULL;
	AxisDownloadPollReport report;
	gint64 id = active_download(fx, &ref);

	/* Unmapped: it waits, and the client shows the problem. */
	axis_test_download_fake_set(fx->fake, ref, "completed", 4000000000, "/data/downloads/Some.Film.2020.1080p", NULL);
	report = poll(fx);
	g_assert_cmpuint(report.waiting, ==, 1);
	g_assert_cmpuint(report.completed, ==, 0);
	assert_state(fx, id, "downloading");
	assert_q(fx, NULL, "SELECT rel_path FROM download");
	g_assert_true(axis_downloads_get(fx->downloads, id, &info, &error));
	g_assert_nonnull(strstr(info->problem, "no path mapping"));
	g_assert_cmpstr(info->client_path, ==, "/data/downloads/Some.Film.2020.1080p");
	g_clear_pointer(&info, axis_download_info_free);
	g_assert_true(axis_downloads_get_client(fx->downloads, fx->client_id, &client, &error));
	g_assert_nonnull(client->problem);
	g_assert_nonnull(strstr(client->problem, "1 finished download cannot be imported yet"));
	g_assert_cmpuint(client->n_waiting, ==, 1);
	g_clear_pointer(&client, axis_download_client_info_free);

	/* '..' is refused, never resolved. */
	axis_test_download_fake_set(fx->fake, ref, "completed", 4000000000, "/data/downloads/../../etc", NULL);
	add_map(fx, "/data", "");
	poll(fx);
	assert_state(fx, id, "downloading");
	g_assert_true(axis_downloads_get(fx->downloads, id, &info, &error));
	g_assert_nonnull(strstr(info->problem, "'..'"));
	g_clear_pointer(&info, axis_download_info_free);

	/* Through a symbolic link out of the volume: refused. */
	axis_test_storage_mkdir(links);
	g_assert_cmpint(symlink(outside, link), ==, 0);
	axis_test_download_fake_set(fx->fake, ref, "completed", 4000000000, "/data/links/Some.Film.2020.1080p", NULL);
	poll(fx);
	assert_state(fx, id, "downloading");
	g_assert_true(axis_downloads_get(fx->downloads, id, &info, &error));
	g_assert_nonnull(strstr(info->problem, "symbolic link"));
	g_clear_pointer(&info, axis_download_info_free);

	/* Mapped to a place where nothing is: waits. */
	axis_test_download_fake_set(fx->fake, ref, "completed", 4000000000, "/data/downloads/Some.Film.2020.1080p", NULL);
	poll(fx);
	assert_state(fx, id, "downloading");
	g_assert_true(axis_downloads_get(fx->downloads, id, &info, &error));
	g_assert_nonnull(strstr(info->problem, "nothing is at the mapped place"));
	g_clear_pointer(&info, axis_download_info_free);

	/* Beneath the volume, and there: accepted. */
	axis_test_storage_mkdir(real);
	report = poll(fx);
	g_assert_cmpuint(report.completed, ==, 1);
	assert_state(fx, id, "completed");
	assert_q(fx, "downloads/Some.Film.2020.1080p", "SELECT rel_path FROM download");
	g_assert_true(axis_downloads_get_client(fx->downloads, fx->client_id, &client, &error));
	g_assert_null(client->problem);
	g_assert_cmpuint(client->n_waiting, ==, 0);

	/* A test checks the latest finished path against the mappings. */
	{
		AxisDownloadTestResult result;

		g_assert_true(axis_downloads_test_client(fx->downloads, fx->client_id, &result, &error));
		g_assert_nonnull(strstr(result.note, "maps to a volume"));
		axis_download_test_result_clear(&result);
		g_assert_true(axis_downloads_remove_path_map(fx->downloads, fx->client_id, "/data", &error));
		g_assert_true(axis_downloads_test_client(fx->downloads, fx->client_id, &result, &error));
		g_assert_nonnull(strstr(result.note, "does not map"));
		axis_download_test_result_clear(&result);
	}
	axis_test_storage_dir_free(g_steal_pointer(&outside));
}

/* A volume that is not there: the path maps, but the download waits. */
static void
test_mapped_to_a_volume_that_is_offline(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *ref = NULL;
	g_autofree gchar *real = g_build_filename(fx->disk, "downloads", "Some.Film.2020.1080p", NULL);
	g_autoptr(AxisDownloadInfo) info = NULL;
	g_autoptr(GError) error = NULL;
	gint64 id = active_download(fx, &ref);

	axis_test_storage_mkdir(real);
	add_map(fx, "/data", "");
	axis_test_library_unplug(fx->t, fx->disk, "disk1");
	axis_test_download_fake_set(fx->fake, ref, "completed", 4000000000, "/data/downloads/Some.Film.2020.1080p", NULL);
	poll(fx);
	assert_state(fx, id, "downloading");
	g_assert_true(axis_downloads_get(fx->downloads, id, &info, &error));
	g_assert_nonnull(strstr(info->problem, "is not online"));
	axis_test_library_plug(fx->t, fx->disk, "disk1");
	poll(fx);
	assert_state(fx, id, "completed");
}

/* Spec (downloaders): a path a client gives is never trimmed or changed into
 * another; one Axis cannot take exactly as it is is refused (finding 5 of
 * the stage 2 bug hunt: "<folder> " was recorded at "<folder>", another
 * folder beside it, which the import would have taken its files from).  The
 * download waits, saying why; so does the client's folder for Axis. */
static void
test_client_path_never_trimmed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *ref = NULL;
	g_autofree gchar *theirs = g_build_filename(fx->disk, "downloads", "Some.Film.2020.1080p ", NULL);
	g_autofree gchar *other = g_build_filename(fx->disk, "downloads", "Some.Film.2020.1080p", NULL);
	g_autofree gchar *rel = NULL;
	g_autofree gchar *folder = NULL;
	g_autoptr(AxisDownloadInfo) info = NULL;
	g_autoptr(GError) error = NULL;
	gint64 id;

	id = active_download(fx, &ref);
	/* The download's own folder ends in a space; beside it, another folder of
	 * the same name without it. */
	axis_test_storage_mkdir(theirs);
	axis_test_storage_mkdir(other);
	add_map(fx, "/data", "");
	axis_test_download_fake_set(fx->fake, ref, "completed", 4000000000, "/data/downloads/Some.Film.2020.1080p ", NULL);
	poll(fx);
	rel = q(fx, "SELECT coalesce(rel_path, '(none)') FROM download WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_cmpstr(rel, ==, "(none)");
	assert_state(fx, id, "downloading");
	g_assert_true(axis_downloads_get(fx->downloads, id, &info, &error));
	g_assert_nonnull(strstr(info->problem, "white space"));
	g_clear_pointer(&info, axis_download_info_free);
	/* Nor at its start. */
	axis_test_download_fake_set(fx->fake, ref, "completed", 4000000000, " /data/downloads/Some.Film.2020.1080p", NULL);
	poll(fx);
	assert_state(fx, id, "downloading");
	/* Several slashes, or one at the end, are the one path they mean. */
	axis_test_download_fake_set(fx->fake, ref, "completed", 4000000000, "/data//downloads/Some.Film.2020.1080p/", NULL);
	poll(fx);
	assert_state(fx, id, "completed");
	g_clear_pointer(&rel, g_free);
	rel = q(fx, "SELECT rel_path FROM download WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_cmpstr(rel, ==, "downloads/Some.Film.2020.1080p");
	/* The client's folder for Axis: the same. */
	axis_test_download_fake_set_category_dir(fx->fake, "/data/downloads ");
	g_assert_false(axis_downloads_category_folder(fx->downloads, fx->client_id, &folder, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_REFUSED);
	g_assert_null(folder);
}

/* Spec (downloaders): an item's name is shown cleaned, and kept exactly as
 * the client gave it for what is compared with names on disk (finding 5 of
 * the stage 2 bug hunt: the cleaned name, white space collapsed, was what the
 * Leftovers page and a folder's removal compared). */
static void
test_item_own_name(void)
{
	AxisDownloadItem *item = axis_download_item_new();

	item->client_ref = g_strdup("ref1");
	item->category = g_strdup("axis");
	item->name = g_strdup("Some  Film 2020 ");
	g_assert_true(axis_download_item_check(item));
	g_assert_cmpstr(item->name, ==, "Some Film 2020");
	g_assert_cmpstr(item->own_name, ==, "Some  Film 2020 ");
	axis_download_item_free(item);
	/* One that cannot be kept exactly has none. */
	item = axis_download_item_new();
	item->client_ref = g_strdup("ref1");
	item->category = g_strdup("axis");
	item->name = g_strdup("Some\tFilm");
	g_assert_true(axis_download_item_check(item));
	g_assert_null(item->own_name);
	axis_download_item_free(item);
	/* A kind's raw text is what is kept, not the name it cleaned already
	 * (review of the fixes, item 2: every kind cleaned the name it read, so
	 * the name kept was never the client's). */
	item = axis_download_item_new();
	item->client_ref = g_strdup("ref1");
	item->category = g_strdup("axis");
	item->name = g_strdup("Some Film 2020");
	item->own_name = g_strdup("Some  Film 2020 ");
	g_assert_true(axis_download_item_check(item));
	g_assert_cmpstr(item->name, ==, "Some Film 2020");
	g_assert_cmpstr(item->own_name, ==, "Some  Film 2020 ");
	axis_download_item_free(item);
	/* And a raw text that cannot be kept exactly is dropped, not cleaned. */
	item = axis_download_item_new();
	item->client_ref = g_strdup("ref1");
	item->category = g_strdup("axis");
	item->name = g_strdup("Some Film");
	item->own_name = g_strdup("Some\nFilm");
	g_assert_true(axis_download_item_check(item));
	g_assert_null(item->own_name);
	axis_download_item_free(item);
	/* An entry read by its identifier only is never used. */
	item = axis_download_item_new();
	item->client_ref = g_strdup("ref1");
	item->category = g_strdup("axis");
	item->name = g_strdup("Some Film");
	item->unreadable = g_strdup("it has no name Axis can read");
	g_assert_false(axis_download_item_check(item));
	axis_download_item_free(item);
}

static void
test_path_rules(void)
{
	g_autoptr(GPtrArray) maps = g_ptr_array_new_with_free_func((GDestroyNotify)axis_download_path_map_free);
	g_autofree gchar *rel = NULL;
	gint64 volume = 0;
	const gchar *problem = NULL;

	g_ptr_array_add(maps, axis_download_path_map_new("/downloads", 1, "dl"));
	g_ptr_array_add(maps, axis_download_path_map_new("/downloads/tv", 2, ""));
	g_assert_cmpint(axis_download_path_apply(maps, "/downloads/films/A", &volume, &rel, &problem), ==,
		AXIS_DOWNLOAD_PATH_MAPPED);
	g_assert_cmpint(volume, ==, 1);
	g_assert_cmpstr(rel, ==, "dl/films/A");
	g_clear_pointer(&rel, g_free);
	/* The longest prefix wins, by whole segments. */
	g_assert_cmpint(axis_download_path_apply(maps, "/downloads/tv/B//", &volume, &rel, &problem), ==,
		AXIS_DOWNLOAD_PATH_MAPPED);
	g_assert_cmpint(volume, ==, 2);
	g_assert_cmpstr(rel, ==, "B");
	g_clear_pointer(&rel, g_free);
	g_assert_cmpint(axis_download_path_apply(maps, "/downloadsX/A", &volume, &rel, &problem), ==,
		AXIS_DOWNLOAD_PATH_UNMAPPED);
	g_assert_cmpint(axis_download_path_apply(maps, "/downloads/tv", &volume, &rel, &problem), ==,
		AXIS_DOWNLOAD_PATH_INVALID);
	g_assert_cmpint(axis_download_path_apply(maps, "/downloads/./A", &volume, &rel, &problem), ==,
		AXIS_DOWNLOAD_PATH_INVALID);
	g_assert_cmpint(axis_download_path_apply(maps, "downloads/A", &volume, &rel, &problem), ==,
		AXIS_DOWNLOAD_PATH_INVALID);
	g_assert_cmpint(axis_download_path_apply(maps, "/downloads/a\nb", &volume, &rel, &problem), ==,
		AXIS_DOWNLOAD_PATH_INVALID);
	/* White space at either end is never trimmed away: refused. */
	g_assert_cmpint(axis_download_path_apply(maps, "/downloads/films/A ", &volume, &rel, &problem), ==,
		AXIS_DOWNLOAD_PATH_INVALID);
	g_assert_cmpint(axis_download_path_apply(maps, "/downloads/films/A\t", &volume, &rel, &problem), ==,
		AXIS_DOWNLOAD_PATH_INVALID);
	g_assert_cmpint(axis_download_path_apply(maps, " /downloads/films/A", &volume, &rel, &problem), ==,
		AXIS_DOWNLOAD_PATH_INVALID);
	g_assert_null(rel);
	g_assert_cmpint(axis_download_path_apply(maps, NULL, &volume, &rel, &problem), ==, AXIS_DOWNLOAD_PATH_INVALID);
	g_assert_null(rel);
	g_assert_false(axis_download_path_map_normalize("relative", "", NULL, NULL, &problem));
	g_assert_false(axis_download_path_map_normalize("/ok", "/absolute", NULL, NULL, &problem));
	g_assert_false(axis_download_path_map_normalize("/ok", "a/../b", NULL, NULL, &problem));
	g_assert_true(axis_download_path_map_normalize("/ok//", "a/b/", NULL, NULL, &problem));
}

/* ── Secrets and redirects (5.5) ────────────────────────────────── */

/* Spec: Redirect; secrets and the session reach only the client */
static void
test_secrets_stay_with_their_client(Fixture *fx, gconstpointer data)
{
	AxisTestDownloadFake *other = axis_test_download_fake_new("other-password");
	g_autofree gchar *other_base = axis_test_download_fake_base(other);
	g_autofree gchar *elsewhere = g_strconcat(other_base, "/api/list", NULL);
	g_autofree gchar *session = NULL;
	g_autofree gchar *transcript = NULL;
	g_autofree gchar *other_transcript = NULL;
	g_autoptr(GPtrArray) requests = NULL;
	g_autoptr(AxisDownloadClientInfo) client = NULL;
	g_autoptr(GError) error = NULL;
	AxisDownloadPollReport report;
	guint logins = 0;
	guint i;

	add_magnet(fx, MAGNET, "Some.Film.2020.1080p");
	poll(fx);
	session = axis_test_download_fake_session(fx->fake);
	g_assert_nonnull(session);

	/* The password only in login bodies, to the client's own address; the
	 * session only in Cookie headers there. */
	requests = axis_test_plex_requests(axis_test_download_fake_server(fx->fake));
	for (i = 0; i < requests->len; i++) {
		const gchar *one = g_ptr_array_index(requests, i);

		if (g_str_has_prefix(one, "POST /api/login\n")) {
			logins++;
			g_assert_nonnull(strstr(one, PASSWORD));
		} else {
			g_assert_null(strstr(one, PASSWORD));
		}
		/* No request line carries a query (where a secret could be). */
		g_assert_null(memchr(one, '?', strcspn(one, "\n")));
	}
	g_assert_cmpuint(logins, ==, 1);
	transcript = axis_test_plex_transcript(axis_test_download_fake_server(fx->fake));
	g_assert_nonnull(strstr(transcript, "Cookie: fx_session=" ));

	/* A redirect elsewhere: nothing is sent there, not even the session. */
	axis_test_download_fake_set_redirect(fx->fake, elsewhere);
	axis_test_download_fake_set_mode(fx->fake, AXIS_TEST_DOWNLOAD_REDIRECT);
	report = poll(fx);
	g_assert_false(report.reached);
	g_assert_cmpuint(axis_test_plex_n_requests(axis_test_download_fake_server(other)), ==, 0);
	other_transcript = axis_test_plex_transcript(axis_test_download_fake_server(other));
	g_assert_null(strstr(other_transcript, PASSWORD));
	g_assert_null(strstr(other_transcript, session));
	g_assert_true(axis_downloads_get_client(fx->downloads, fx->client_id, &client, &error));
	g_assert_cmpint(client->state, ==, AXIS_DOWNLOAD_CLIENT_FAILING);
	g_assert_nonnull(strstr(client->state_message, "redirect"));
	g_assert_null(strstr(client->state_message, session));

	/* Neither is in any table but the secret's own, nor in the log. */
	assert_q(fx, "0", "SELECT count(*) FROM download d WHERE to_jsonb(d)::text LIKE '%" PASSWORD "%'");
	assert_q(fx, "0", "SELECT count(*) FROM download_client c WHERE to_jsonb(c)::text LIKE '%" PASSWORD "%'");
	assert_q(fx, "0", "SELECT count(*) FROM job j WHERE to_jsonb(j)::text LIKE '%" PASSWORD "%'");
	{
		g_autofree gchar *sql = g_strdup_printf("SELECT count(*) FROM download_client c, download d"
			" WHERE to_jsonb(c)::text LIKE '%%%s%%' OR to_jsonb(d)::text LIKE '%%%s%%'", session, session);

		assert_q(fx, "0", sql);
	}
	{
		g_autofree gchar *pattern = g_strdup_printf("*%s*", session);

		g_assert_cmpuint(logged(pattern), ==, 0);
		g_assert_cmpuint(logged("*" PASSWORD "*"), ==, 0);
	}
	axis_test_download_fake_free(other);
}

/* An expired session: the kind logs in again, once. */
static void
test_expired_session_logs_in_again(Fixture *fx, gconstpointer data)
{
	AxisDownloadPollReport report;

	poll(fx);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "login", NULL), ==, 1);
	poll(fx);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "login", NULL), ==, 1);
	axis_test_download_fake_expire_session(fx->fake);
	report = poll(fx);
	g_assert_true(report.reached);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "login", NULL), ==, 2);
}

/* ── The tracking loop ──────────────────────────────────────────── */

static void
test_tracking_polls_enabled_clients(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *base = axis_test_download_fake_base(fx->fake);
	g_autoptr(GError) error = NULL;
	AxisDownloadClientSpec spec;
	gint64 off;

	off = add_client(fx, "Off", "fixturenzb", base, PASSWORD);
	memset(&spec, 0, sizeof(spec));
	spec.name = "Off";
	spec.address = base;
	spec.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
	spec.enabled = FALSE;
	g_assert_true(axis_downloads_save_client(fx->downloads, off, &spec, NULL, &error));
	g_assert_true(axis_downloads_run_tracking(fx->downloads, NULL, 0, &error));
	g_assert_no_error(error);
	assert_q(fx, "ok", "SELECT state FROM download_client WHERE name = 'Torrents'");
	assert_q(fx, "unchecked", "SELECT state FROM download_client WHERE name = 'Off'");
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "list", NULL), ==, 1);
}

/* Spec (downloaders): a client switched off is sent no new download, and the
 * downloads it has already are still followed to the end; once none is in
 * progress, it is not polled any more. */
static void
test_tracking_follows_a_switched_off_client(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *base = axis_test_download_fake_base(fx->fake);
	g_autofree gchar *ref = NULL;
	g_autofree gchar *place = g_build_filename(fx->disk, "downloads", "complete", "Lanternfold.Harbour.2016.1080p", NULL);
	g_autofree gchar *file = g_build_filename(place, "film.mkv", NULL);
	g_autoptr(GError) error = NULL;
	AxisDownloadClientSpec spec;
	AxisDownloadRequest request;
	gint64 id = active_download(fx, &ref);
	guint lists;

	memset(&spec, 0, sizeof(spec));
	spec.name = "Torrents";
	spec.kind = "fixture";
	spec.address = base;
	spec.priority = AXIS_DOWNLOAD_PRIORITY_HIGH;
	spec.enabled = FALSE;
	g_assert_true(axis_downloads_save_client(fx->downloads, fx->client_id, &spec, NULL, &error));
	g_assert_no_error(error);

	/* No new download goes to it. */
	memset(&request, 0, sizeof(request));
	request.protocol = AXIS_DOWNLOAD_TORRENT;
	request.magnet = "magnet:?xt=urn:btih:89abcdef0123456789abcdef0123456789abcdef&dn=Quillmere.Station.2012";
	request.release_name = "Quillmere.Station.2012.720p";
	g_assert_false(axis_downloads_add(fx->downloads, &request, NULL, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_NO_CLIENT);
	g_clear_error(&error);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "add", NULL), ==, 1);

	/* The one in progress moves on, and completes, as tracking finds. */
	axis_test_download_fake_set(fx->fake, ref, "downloading", 3200000000, NULL, NULL);
	lists = axis_test_download_fake_count(fx->fake, "list", NULL);
	g_assert_true(axis_downloads_run_tracking(fx->downloads, NULL, 0, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "list", NULL), ==, lists + 1);
	assert_q(fx, "3200000000", "SELECT done_bytes FROM download WHERE client_ref = 'fx-1'");
	axis_test_storage_mkdir(place);
	axis_test_storage_write(file, "film");
	add_map(fx, "/data/downloads", "downloads");
	axis_test_download_fake_set(fx->fake, ref, "completed", 4000000000,
		"/data/downloads/complete/Lanternfold.Harbour.2016.1080p", NULL);
	g_assert_true(axis_downloads_run_tracking(fx->downloads, NULL, 0, &error));
	g_assert_no_error(error);
	assert_state(fx, id, "completed");

	/* Nothing in progress at it now: switched off, it is left alone. */
	lists = axis_test_download_fake_count(fx->fake, "list", NULL);
	g_assert_true(axis_downloads_run_tracking(fx->downloads, NULL, 0, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "list", NULL), ==, lists);
}

/* Spec (downloaders): before an import moves a torrent's files, its client
 * lets go of it: removed WITHOUT its data, then asked again until it says it
 * no longer has it.  A client that never says so, or cannot be reached, has
 * not let go; only a completed torrent is let go of so. */
static void
test_release_a_torrent(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *ref = NULL;
	g_autofree gchar *completed = NULL;
	g_autofree gchar *usenet = NULL;
	gboolean was_gone = TRUE;
	gint64 id = add_magnet(fx, MAGNET, "Some.Film.2020.1080p");

	ref = q(fx, "SELECT client_ref FROM download WHERE id = %" G_GINT64_FORMAT, id);
	completed = g_strdup_printf("UPDATE download SET state = 'completed', client_path = '/data/downloads/Some.Film.2020.1080p',"
		" volume_id = (SELECT id FROM volume ORDER BY id LIMIT 1), rel_path = 'downloads/Some.Film.2020.1080p',"
		" completed_at = now() WHERE id = %" G_GINT64_FORMAT, id);
	usenet = g_strdup_printf("UPDATE download SET protocol = 'usenet' WHERE id = %" G_GINT64_FORMAT, id);
	/* Not completed: refused, nothing asked. */
	g_assert_false(axis_downloads_release(fx->downloads, id, &was_gone, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID);
	g_clear_error(&error);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", NULL), ==, 0);
	axis_test_db_exec(fx->t->db, completed);

	/* The client cannot be reached: not let go of. */
	axis_test_download_fake_set_mode(fx->fake, AXIS_TEST_DOWNLOAD_DOWN);
	g_assert_false(axis_downloads_release(fx->downloads, id, &was_gone, &error));
	g_assert_nonnull(error);
	g_assert_false(g_error_matches(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_GONE));
	g_clear_error(&error);
	axis_test_download_fake_set_mode(fx->fake, AXIS_TEST_DOWNLOAD_NORMAL);
	g_assert_true(axis_test_download_fake_has(fx->fake, ref));

	/* Removed without its data, and a client that does not say it no longer
	 * has it: not taken to have let go. */
	g_assert_false(axis_downloads_release(fx->downloads, id, &was_gone, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_REFUSED);
	g_clear_error(&error);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove-data", NULL), ==, 0);

	/* One that says so, as Deluge and qBittorrent do: let go of. */
	axis_test_download_fake_say_gone(fx->fake, TRUE);
	axis_test_download_fake_put(fx->fake, ref, "Some.Film.2020.1080p", "axis", MAGNET_HASH, "completed", 1000, 1000,
		"/data/downloads/Some.Film.2020.1080p", NULL);
	g_assert_true(axis_downloads_release(fx->downloads, id, &was_gone, &error));
	g_assert_no_error(error);
	g_assert_false(was_gone);
	g_assert_false(axis_test_download_fake_has(fx->fake, ref));
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove-data", NULL), ==, 0);
	/* The record is not changed. */
	assert_state(fx, id, "completed");

	/* Already gone (something else removed it): let go of, and said so. */
	g_assert_true(axis_downloads_release(fx->downloads, id, &was_gone, &error));
	g_assert_no_error(error);
	g_assert_true(was_gone);

	/* A Usenet job is not let go of this way. */
	axis_test_db_exec(fx->t->db, usenet);
	g_assert_false(axis_downloads_release(fx->downloads, id, &was_gone, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID);
}

static void
test_delete_client(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *ref = NULL;
	g_autoptr(GError) error = NULL;
	gint64 id = active_download(fx, &ref);

	g_assert_false(axis_downloads_delete_client(fx->downloads, fx->client_id, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_BUSY);
	g_clear_error(&error);
	g_assert_true(axis_downloads_remove(fx->downloads, id, FALSE, &error));
	g_assert_true(axis_downloads_delete_client(fx->downloads, fx->client_id, &error));
	g_assert_no_error(error);
	assert_q(fx, "0", "SELECT count(*) FROM download_client_secret");
	/* The history stays, under the client's name. */
	assert_q(fx, "Torrents removed", "SELECT client_name || ' ' || state FROM download WHERE client_id IS NULL");
}

/* ── The bencode reader ─────────────────────────────────────────── */

static void
test_bencode(void)
{
	static const gchar torrent[] = "d4:infod4:name3:abc6:lengthi5eee";
	static const gchar *const bad[] = {
		"",
		"d4:infod4:name3:abce",		/* cut short */
		"d4:infoi1ee",			/* info is not a dictionary */
		"d4:infodee4:infodee",		/* two infos */
		"d4:infodeex",			/* trailing */
		"di1e4:infodee",			/* a key that is not a string */
		"d4:infod1:ai03eee",		/* leading zero */
		"d4:infod1:ai-0eee",		/* minus zero */
		"d4:infod1:a99999999999:xeee",	/* longer than left */
		"le",				/* not a dictionary */
		"d1:ai1ee",			/* no info */
		NULL
	};
	g_autofree gchar *hash = NULL;
	g_autofree gchar *name = NULL;
	g_autofree gchar *expected = g_compute_checksum_for_string(G_CHECKSUM_SHA1, "d4:name3:abc6:lengthi5ee", -1);
	GString *deep = g_string_new("d4:info");
	guint i;

	g_assert_true(axis_download_torrent_read((const guint8 *)torrent, strlen(torrent), &hash, &name, NULL));
	g_assert_cmpstr(hash, ==, expected);
	g_assert_cmpstr(name, ==, "abc");
	for (i = 0; bad[i] != NULL; i++) {
		const gchar *problem = NULL;

		if (axis_download_torrent_read((const guint8 *)bad[i], strlen(bad[i]), NULL, NULL, &problem))
			g_error("accepted: %s", bad[i]);
		g_assert_nonnull(problem);
	}
	/* Too deep. */
	for (i = 0; i < AXIS_BENCODE_MAX_DEPTH + 4; i++)
		g_string_append(deep, "l");
	for (i = 0; i < AXIS_BENCODE_MAX_DEPTH + 4; i++)
		g_string_append(deep, "e");
	g_string_append(deep, "e");
	g_assert_false(axis_download_torrent_read((const guint8 *)deep->str, deep->len, NULL, NULL, NULL));
	g_string_free(deep, TRUE);
	g_assert_true(axis_bencode_valid((const guint8 *)"i-12e", 5));
	g_assert_false(axis_bencode_valid((const guint8 *)"i12", 3));
}

/* ── A kind that Axis names its downloads for (stage 8 of Music) ── */

/*
 * "testpeers", a kind for these tests alone: a client with GET, PUT and
 * DELETE, whose downloads Axis names itself and which deletes no files, the
 * way slskd's are.  "testplain" is the same client read by a kind that asks
 * for none of it, as every other kind is: what it does is what it always was.
 *
 *   GET    /list          lines "ref|name|category|state"
 *   POST   /batch         "ref|name|category": takes it
 *   PUT    /batch/REF
 *   DELETE /batch/REF     204, or 404 when it has none
 *   GET    /state
 */
#define PEERS_KEY "peers-key-5f0b7c2e91"

typedef struct
{
	AxisTestPlex *server;
	GMutex        lock;
	GPtrArray    *lines;	/* utf8 */
	gboolean      batch_hangs;
	gboolean      keeps_none;	/* with batch_hangs: the release was not taken */
	gboolean      list_hangs;
	guint         batch_ms;	/* how long it takes to answer one, and the list */
	guint         list_ms;
	guint         status;	/* 0, or what it answers everything with */
	const gchar  *words;
	gint64        client_id;
	gint64        plain_id;
} Peers;

/* What the kind saw (one test at a time). */
static guint    seen_limit_ms;
static gchar   *seen_refs;
static gchar   *seen_words;
static gint     seen_code;
static gboolean seen_put;
static gboolean seen_state_after;
static gboolean other_ref;	/* it answers with an identifier of its own */

static void
peers_answer(
	const AxisTestPlexRequest *request,
	AxisTestPlexAnswer        *answer,
	gpointer                   user_data
){
	Peers *p = user_data;
	g_autofree gchar *text = g_strndup(g_bytes_get_data(request->body, NULL), g_bytes_get_size(request->body));
	gboolean batch = strcmp(request->path, "/batch") == 0;
	gboolean list = strcmp(request->path, "/list") == 0;
	guint wait_ms;
	guint i;

	g_mutex_lock(&p->lock);
	wait_ms = batch ? p->batch_ms : list ? p->list_ms : 0;
	answer->status = p->status != 0 ? p->status : 200;
	answer->content_type = g_strdup("text/plain");
	if (p->status != 0) {
		answer->body = g_bytes_new(p->words != NULL ? p->words : "", p->words != NULL ? strlen(p->words) : 0);
	} else if (batch) {
		answer->hang = p->batch_hangs;
		if (!p->keeps_none)
			g_ptr_array_add(p->lines, g_strdup_printf("%s|queued", text));
	} else if (list) {
		g_autoptr(GString) all = g_string_new(NULL);

		answer->hang = p->list_hangs;
		for (i = 0; i < p->lines->len; i++)
			g_string_append_printf(all, "%s\n", (const gchar *)g_ptr_array_index(p->lines, i));
		answer->body = g_bytes_new(all->str, all->len);
	} else if (strcmp(request->method, "DELETE") == 0) {
		const gchar *ref = request->path + strlen("/batch/");

		answer->status = 404;
		for (i = 0; i < p->lines->len; i++) {
			if (g_str_has_prefix(g_ptr_array_index(p->lines, i), ref)) {
				g_ptr_array_remove_index(p->lines, i);
				answer->status = 204;
				break;
			}
		}
	}
	g_mutex_unlock(&p->lock);
	if (wait_ms > 0)
		g_usleep((gulong)wait_ms * 1000);
}

static const gchar *const *
peers_headers(
	AxisDownloadConn  *conn,
	const gchar       *headers[3]
){
	headers[0] = "X-API-Key";
	headers[1] = axis_download_conn_get_secret(conn);
	headers[2] = NULL;
	return headers;
}

static void
peers_note(
	AxisDownloadConn *conn,
	const GError     *failure
){
	seen_code = failure != NULL ? failure->code : -1;
	g_free(seen_words);
	seen_words = g_strdup(axis_download_conn_get_last_words(conn));
}

static gboolean
peers_test(
	const AxisDownloadKindInfo  *self,
	AxisDownloadConn            *conn,
	const gchar                 *category,
	AxisDownloadTestResult      *result,
	GError                     **error
){
	g_autoptr(GBytes) answer = NULL;
	const gchar *headers[3];
	GError *local = NULL;
	gboolean ok = axis_download_conn_get(conn, "/state", peers_headers(conn, headers), &answer, &local);

	peers_note(conn, local);
	if (ok)
		result->version = g_strdup("Test peers 1.0");
	else
		g_propagate_error(error, local);
	return ok;
}

static gchar *
peers_ref_of(
	const AxisDownloadKindInfo  *self,
	const AxisDownloadRelease   *release,
	GError                     **error
){
	g_autofree gchar *sum = g_compute_checksum_for_bytes(G_CHECKSUM_SHA256, release->file);

	return g_strndup(sum, 16);
}

static gboolean
peers_add(
	const AxisDownloadKindInfo  *self,
	AxisDownloadConn            *conn,
	const AxisDownloadRelease   *release,
	const gchar                 *category,
	AxisDownloadPriority         priority,
	gchar                      **client_ref,
	GError                     **error
){
	g_autofree gchar *ref = peers_ref_of(self, release, NULL);
	g_autofree gchar *text = g_strdup_printf("%s|%s|%s", ref, release->name, category);
	g_autoptr(GBytes) body = g_bytes_new(text, strlen(text));
	g_autoptr(GBytes) answer = NULL;
	g_autoptr(GBytes) state = NULL;
	const gchar *headers[3];
	GError *local = NULL;
	gboolean ok;

	peers_headers(conn, headers);
	ok = self->rest_api ? axis_download_conn_post_within(conn, "/batch", "text/plain", body, headers, seen_limit_ms,
		&answer, &local) : axis_download_conn_post(conn, "/batch", "text/plain", body, headers, &answer, &local);
	peers_note(conn, local);
	if (ok)
		*client_ref = other_ref ? g_strdup("its-own") : g_steal_pointer(&ref);
	else
		g_propagate_error(error, local);
	/* The connection is good after a call with a limit of its own. */
	if (self->rest_api)
		seen_state_after = axis_download_conn_get(conn, "/state", headers, &state, NULL);
	return ok;
}

static gboolean
peers_list(
	const AxisDownloadKindInfo  *self,
	AxisDownloadConn            *conn,
	const gchar                 *category,
	GPtrArray                  **items,
	GError                     **error
){
	g_autoptr(GPtrArray) refs = NULL;
	g_autoptr(GString) known = g_string_new(NULL);
	g_autoptr(GBytes) answer = NULL;
	g_autofree gchar *text = NULL;
	g_auto(GStrv) lines = NULL;
	const gchar *headers[3];
	guint i;

	if (self->ref_of != NULL) {
		if (!axis_download_conn_get_refs(conn, &refs, error))
			return FALSE;
		for (i = 0; i < refs->len; i++) {
			const AxisDownloadKnownRef *ref = g_ptr_array_index(refs, i);

			g_string_append_printf(known, "%s:%s ", ref->client_ref, axis_download_state_to_string(ref->state));
		}
		g_free(seen_refs);
		seen_refs = g_strdup(known->str);
	}
	if (!axis_download_conn_get(conn, "/list", peers_headers(conn, headers), &answer, error))
		return FALSE;
	/* (An empty body has no data at all.) */
	text = g_bytes_get_size(answer) > 0 ? g_strndup(g_bytes_get_data(answer, NULL), g_bytes_get_size(answer)) :
		g_strdup("");
	lines = g_strsplit(text, "\n", -1);
	*items = g_ptr_array_new_with_free_func((GDestroyNotify)axis_download_item_free);
	for (i = 0; lines[i] != NULL && lines[i][0] != '\0'; i++) {
		g_auto(GStrv) parts = g_strsplit(lines[i], "|", 4);
		AxisDownloadItem *item = axis_download_item_new();

		g_assert_cmpuint(g_strv_length(parts), ==, 4);
		item->client_ref = g_strdup(parts[0]);
		item->name = g_strdup(parts[1]);
		item->category = g_strdup(parts[2]);
		item->state = strcmp(parts[3], "completed") == 0 ? AXIS_DOWNLOAD_ITEM_COMPLETED : AXIS_DOWNLOAD_ITEM_QUEUED;
		if (item->state == AXIS_DOWNLOAD_ITEM_COMPLETED)
			item->path = g_strdup_printf("/peers/%s/%s", parts[2], parts[0]);
		g_ptr_array_add(*items, item);
	}
	return TRUE;
}

static gboolean
peers_remove(
	const AxisDownloadKindInfo  *self,
	AxisDownloadConn            *conn,
	const gchar                 *client_ref,
	gboolean                     delete_data,
	GError                     **error
){
	g_autofree gchar *path = g_strdup_printf("/batch/%s", client_ref);
	g_autoptr(GBytes) body = g_bytes_new_static("x", 1);
	g_autoptr(GBytes) put = NULL;
	g_autoptr(GBytes) answer = NULL;
	const gchar *headers[3];

	peers_headers(conn, headers);
	seen_put = axis_download_conn_put(conn, path, "text/plain", body, headers, &put, NULL);
	if (axis_download_conn_delete(conn, path, headers, &answer, error))
		return TRUE;
	if (axis_download_conn_get_last_status(conn) == 404) {
		g_clear_error(error);
		g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_GONE, "the client has no such batch");
	}
	return FALSE;
}

static gchar *
peers_folder_name(
	const AxisDownloadKindInfo *self,
	const gchar                *client_ref
){
	return g_strdup(client_ref);
}

static const AxisDownloadKindInfo peers_kind = {
	"testpeers", "Test peers", AXIS_DOWNLOAD_SOULSEEK, "API key", "Folder", NULL,
	peers_test, peers_add, peers_list, peers_remove, NULL, NULL, NULL, NULL, FALSE, NULL, NULL, FALSE,
	TRUE, peers_ref_of, 600, TRUE, peers_folder_name
};

static const AxisDownloadKindInfo plain_kind = {
	"testplain", "Test plain", AXIS_DOWNLOAD_USENET, "API key", "Category", NULL,
	peers_test, peers_add, peers_list, peers_remove, NULL, NULL, NULL, NULL, FALSE, NULL, NULL, FALSE,
	FALSE, NULL, 0, FALSE, NULL
};

/* The layer of the fixture with both kinds, each request limited to @ms. */
static void
peers_layer(
	Fixture *fx,
	guint    ms
){
	AxisDownloadTuning tuning;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_downloads_add_kind(fx->downloads, &peers_kind, &error));
	g_assert_true(axis_downloads_add_kind(fx->downloads, &plain_kind, &error));
	g_assert_no_error(error);
	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = ms;
	axis_downloads_set_tuning(fx->downloads, &tuning);
}

static void
peers_begin(
	Fixture *fx,
	Peers   *p,
	guint    ms
){
	g_autofree gchar *base = NULL;

	memset(p, 0, sizeof(*p));
	g_mutex_init(&p->lock);
	p->lines = g_ptr_array_new_with_free_func(g_free);
	p->server = axis_test_plex_new();
	axis_test_plex_set_handler(p->server, peers_answer, p);
	base = axis_test_plex_base(p->server);
	peers_layer(fx, ms);
	p->client_id = add_client(fx, "Peers", "testpeers", base, PEERS_KEY);
	p->plain_id = add_client(fx, "Plain", "testplain", base, PEERS_KEY);
	seen_limit_ms = 1000;
	g_clear_pointer(&seen_refs, g_free);
	g_clear_pointer(&seen_words, g_free);
	seen_code = -1;
	seen_put = FALSE;
	seen_state_after = FALSE;
	other_ref = FALSE;
}

static void
peers_end(
	Fixture *fx,
	Peers   *p
){
	/* The layer first: it has connections to the server. */
	axis_downloads_unref(fx->downloads);
	fx->downloads = layer_new(fx);
	axis_test_plex_free(p->server);
	g_ptr_array_unref(p->lines);
	g_mutex_clear(&p->lock);
	g_clear_pointer(&seen_refs, g_free);
	g_clear_pointer(&seen_words, g_free);
}

/* Sends the release @name to the client of one of the two kinds; the error's
 * code, or -1. */
static gint
peers_send(
	Fixture     *fx,
	gboolean     plain,
	const gchar *name,
	gint64      *id
){
	g_autoptr(GBytes) file = g_bytes_new(name, strlen(name));
	AxisDownloadRequest request;
	g_autoptr(GError) error = NULL;

	memset(&request, 0, sizeof(request));
	request.protocol = plain ? AXIS_DOWNLOAD_USENET : AXIS_DOWNLOAD_SOULSEEK;
	request.file = file;
	request.release_name = name;
	request.module = plain ? "books" : "music";
	if (axis_downloads_add(fx->downloads, &request, id, &error)) {
		g_assert_no_error(error);
		return -1;
	}
	g_assert_true(error->domain == AXIS_DOWNLOAD_ERROR);
	return error->code;
}

static AxisDownloadPollReport
peers_poll(
	Fixture *fx,
	gint64   client_id
){
	AxisDownloadPollReport report;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_downloads_poll_client(fx->downloads, client_id, NULL, &report, &error));
	g_assert_no_error(error);
	return report;
}

/* Task 10.19: the protocol in every table that holds it, and no other word;
 * the folder of a client and the end of a block. */
static void
test_protocol_soulseek(Fixture *fx, gconstpointer data)
{
	AxisDownloadProtocol protocol = AXIS_DOWNLOAD_USENET;

	g_assert_true(axis_download_protocol_from_string("soulseek", &protocol));
	g_assert_cmpint(protocol, ==, AXIS_DOWNLOAD_SOULSEEK);
	g_assert_cmpstr(axis_download_protocol_to_string(AXIS_DOWNLOAD_SOULSEEK), ==, "soulseek");
	g_assert_cmpstr(axis_download_protocol_label(AXIS_DOWNLOAD_SOULSEEK), ==, "Soulseek");
	g_assert_false(axis_download_protocol_is_builtin(AXIS_DOWNLOAD_SOULSEEK));
	assert_q(fx, "4", "SELECT count(*) FROM pg_constraint WHERE contype = 'c' AND convalidated"
		" AND conname IN ('download_protocol', 'import_protocol', 'music_grab_form', 'music_candidate_form')"
		" AND pg_get_constraintdef(oid) LIKE '%''soulseek''%' AND pg_get_constraintdef(oid) LIKE '%''usenet''%'"
		" AND pg_get_constraintdef(oid) LIKE '%''torrent''%'");
	/* Music's alone: no other module's releases are of it.  (music_event has a
	 * kind of that name, for what Soulseek did for an album.) */
	assert_q(fx, "0", "SELECT count(*) FROM pg_constraint c WHERE contype = 'c'"
		" AND pg_get_constraintdef(oid) LIKE '%''soulseek''%' AND conrelid::regclass::text NOT IN"
		" ('download', 'import', 'music_grab', 'music_candidate', 'music_event')");
	assert_q(fx, "1", "SELECT count(*) FROM pg_constraint WHERE conname = 'music_blocklist_form'"
		" AND pg_get_constraintdef(oid) LIKE '%^soulseek:[0-9a-f]{64}$%'"
		" AND pg_get_constraintdef(oid) LIKE '%^hash:[0-9a-f]{40}$%'");
	assert_q(fx, "YES timestamp with time zone", "SELECT is_nullable || ' ' || data_type FROM"
		" information_schema.columns WHERE table_name = 'music_blocklist' AND column_name = 'expires_at'");
	/* Every client there is keeps none. */
	assert_q(fx, "1", "SELECT count(*) FROM download_client WHERE downloads_folder IS NULL");
}

/* A call with a limit of its own takes longer than the layer's; any other
 * call, and every call of another kind, has the layer's. */
static void
test_conn_own_time_limit(Fixture *fx, gconstpointer data)
{
	AxisDownloadPollReport report;
	gint64 id = 0;
	Peers p;

	peers_begin(fx, &p, 400);
	p.batch_ms = 1200;
	seen_limit_ms = 10000;
	g_assert_cmpint(peers_send(fx, FALSE, "Made.Up.Album.One", &id), ==, -1);
	assert_state(fx, id, "queued");

	/* Its own limit holds too. */
	p.batch_ms = 2000;
	seen_limit_ms = 500;
	g_assert_cmpint(peers_send(fx, FALSE, "Made.Up.Album.Two", &id), ==, AXIS_DOWNLOAD_ERROR_UNCERTAIN);
	assert_state(fx, id, "sending");
	g_usleep(2 * G_USEC_PER_SEC);

	/* The layer's for the list of the same client... */
	p.batch_ms = 0;
	p.list_ms = 1200;
	report = peers_poll(fx, p.client_id);
	g_assert_false(report.reached);
	g_usleep(G_USEC_PER_SEC);
	p.list_ms = 0;
	report = peers_poll(fx, p.client_id);
	g_assert_true(report.reached);

	/* ...and for the other kind's sending. */
	p.batch_ms = 1200;
	seen_limit_ms = 10000;
	g_assert_cmpint(peers_send(fx, TRUE, "Made.Up.Book", &id), ==, AXIS_DOWNLOAD_ERROR_UNCERTAIN);
	peers_end(fx, &p);
}

typedef struct
{
	Fixture     *fx;
	gboolean     plain;
	const gchar *name;
	gint64       id;
	gint         code;
} SendThread;

static gpointer
send_thread(gpointer data)
{
	SendThread *s = data;

	s->code = peers_send(s->fx, s->plain, s->name, &s->id);
	return NULL;
}

static void
wait_for_batch(
	Peers *p,
	guint  n
){
	gint64 until = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;

	while (axis_test_plex_count(p->server, "/batch") < n) {
		g_assert_cmpint(g_get_monotonic_time(), <, until);
		g_usleep(5000);
	}
}

/* While a call with a limit of its own waits, other calls of the client run,
 * and none concludes anything about the record being sent; the client's
 * configuration may change meanwhile.  Another kind's call keeps its turn. */
static void
test_conn_lock_let_go(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *base = NULL;
	AxisTestPlex *other;
	AxisDownloadClientSpec spec;
	AxisDownloadPollReport report;
	g_autoptr(GError) error = NULL;
	SendThread s;
	GThread *thread;
	gint64 began;
	gint64 took;
	Peers p;

	peers_begin(fx, &p, 2500);
	other = axis_test_plex_new();
	axis_test_plex_set_handler(other, peers_answer, &p);
	base = axis_test_plex_base(other);
	p.batch_hangs = TRUE;
	p.keeps_none = TRUE;
	seen_limit_ms = 6000;
	memset(&s, 0, sizeof(s));
	s.fx = fx;
	s.name = "Made.Up.Album";
	thread = g_thread_new("send", send_thread, &s);
	wait_for_batch(&p, 1);
	began = g_get_monotonic_time();
	/* Long ago, and not in the list: a record nobody sent would be failed. */
	axis_test_db_exec(fx->t->db, "UPDATE download SET created_at = now() - interval '1 day'");
	fx->downloads->started_us -= (gint64)86400 * G_USEC_PER_SEC;
	report = peers_poll(fx, p.client_id);
	g_assert_true(report.reached);
	g_assert_cmpuint(report.not_found, ==, 0);
	assert_q(fx, "sending", "SELECT state FROM download");
	/* The client's own settings are saved meanwhile, with another address, and
	 * it is asked anew, there. */
	memset(&spec, 0, sizeof(spec));
	spec.name = "Peers";
	spec.address = base;
	spec.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
	spec.enabled = TRUE;
	spec.secret = "peers-key-another-1b";
	g_assert_true(axis_downloads_save_client(fx->downloads, p.client_id, &spec, NULL, &error));
	g_assert_no_error(error);
	report = peers_poll(fx, p.client_id);
	g_assert_true(report.reached);
	took = g_get_monotonic_time() - began;
	g_assert_cmpint(took, <, 5 * G_USEC_PER_SEC);
	g_thread_join(thread);
	g_assert_cmpint(s.code, ==, AXIS_DOWNLOAD_ERROR_UNCERTAIN);
	/* The call went on with a connection of its own configuration. */
	g_assert_true(seen_state_after);
	g_assert_cmpuint(axis_test_plex_count(other, "/list"), ==, 1);
	g_assert_cmpuint(axis_test_plex_count(other, "/state"), ==, 0);
	{
		g_autofree gchar *key = axis_test_plex_last_header(p.server, "/state", "X-API-Key");

		g_assert_cmpstr(key, ==, PEERS_KEY);
	}
	/* Sent by nobody now: the next poll settles it. */
	report = peers_poll(fx, p.client_id);
	g_assert_cmpuint(report.not_found, ==, 1);

	/* Another kind: a poll waits for its turn until the sending is over. */
	s.plain = TRUE;
	s.name = "Made.Up.Book";
	s.code = -1;
	thread = g_thread_new("send", send_thread, &s);
	wait_for_batch(&p, 2);
	began = g_get_monotonic_time();
	report = peers_poll(fx, p.plain_id);
	took = g_get_monotonic_time() - began;
	g_assert_true(report.reached);
	g_assert_cmpint(took, >, G_USEC_PER_SEC);
	g_thread_join(thread);
	g_assert_cmpint(s.code, ==, AXIS_DOWNLOAD_ERROR_UNCERTAIN);
	peers_end(fx, &p);
	axis_test_plex_free(other);
}

static void
peers_ask(
	Fixture                 *fx,
	gint64                   client_id,
	AxisDownloadClientInfo **client
){
	AxisDownloadTestResult result;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_downloads_test_client(fx->downloads, client_id, &result, &error));
	g_assert_no_error(error);
	axis_download_test_result_clear(&result);
	g_assert_true(axis_downloads_get_client(fx->downloads, client_id, client, &error));
	g_assert_no_error(error);
}

/* A 403 is the client's setup for a kind that tells it from a refused key,
 * which a 401 still is; for any other kind both are the key refused. */
static void
test_conn_forbidden_as_setup(Fixture *fx, gconstpointer data)
{
	static const struct {
		guint status;
		gboolean plain;
		gint code;
	} cases[] = {
		{ 403, FALSE, AXIS_DOWNLOAD_ERROR_SETUP },
		{ 401, FALSE, AXIS_DOWNLOAD_ERROR_AUTH },
		{ 403, TRUE, AXIS_DOWNLOAD_ERROR_AUTH },
		{ 401, TRUE, AXIS_DOWNLOAD_ERROR_AUTH },
	};
	Peers p;
	guint i;

	peers_begin(fx, &p, 5000);
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autoptr(AxisDownloadClientInfo) client = NULL;

		p.status = cases[i].status;
		peers_ask(fx, cases[i].plain ? p.plain_id : p.client_id, &client);
		g_assert_cmpint(seen_code, ==, cases[i].code);
		g_assert_cmpint(client->state, ==, AXIS_DOWNLOAD_CLIENT_REFUSED);
		g_assert_nonnull(client->state_message);
		g_assert_true((strstr(client->state_message, "does not let Axis") != NULL) == (cases[i].code == AXIS_DOWNLOAD_ERROR_SETUP));
	}
	peers_end(fx, &p);
}

/* A 400's first bytes, cleaned and with no part of the key, for a kind that
 * asks for them; none for any other kind, or any other answer. */
static void
test_conn_bad_request_words(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *long_words = g_strnfill(20000, 'w');
	Peers p;
	guint i;

	peers_begin(fx, &p, 5000);
	for (i = 0; i < 2; i++) {
		g_autoptr(AxisDownloadClientInfo) client = NULL;
		gint64 id = i == 0 ? p.client_id : p.plain_id;

		p.status = 400;
		p.words = "A file is\nlisted twice; the key was " PEERS_KEY;
		peers_ask(fx, id, &client);
		if (i == 0) {
			g_assert_nonnull(seen_words);
			g_assert_nonnull(strstr(seen_words, "listed twice"));
			g_assert_null(strchr(seen_words, '\n'));
			g_assert_null(strstr(seen_words, PEERS_KEY));
			g_assert_null(strstr(seen_words, "5f0b7c2e91"));
			/* (The first bytes may end inside the key.) */
			g_clear_pointer(&client, axis_download_client_info_free);
			p.words = "listed twice; the key was peers-key-5f0b7c";
			peers_ask(fx, id, &client);
			g_assert_nonnull(strstr(seen_words, "listed twice"));
			g_assert_null(strstr(seen_words, "peers-key-5f"));
			g_assert_null(strstr(seen_words, "5f0b7c"));
		} else {
			g_assert_null(seen_words);
		}
		g_clear_pointer(&client, axis_download_client_info_free);
		p.words = long_words;
		peers_ask(fx, id, &client);
		g_assert_cmpuint(seen_words != NULL ? strlen(seen_words) : 0, <=, 4096);
		g_clear_pointer(&client, axis_download_client_info_free);
		p.status = 500;
		p.words = "listed twice";
		peers_ask(fx, id, &client);
		g_assert_null(seen_words);
		g_clear_pointer(&client, axis_download_client_info_free);
		/* Nor are they kept for the next answer. */
		p.status = 0;
		peers_ask(fx, id, &client);
		g_assert_null(seen_words);
		g_assert_cmpint(client->state, ==, AXIS_DOWNLOAD_CLIENT_OK);
	}
	peers_end(fx, &p);
}

/* The daemon stopped while it was sending: the record is found by the
 * identifier it was made with, and by no name. */
static void
test_track_known_identifier(Fixture *fx, gconstpointer data)
{
	AxisDownloadPollReport report;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *ref = NULL;
	g_autofree gchar *now = NULL;
	gint64 id = 0;
	Peers p;

	peers_begin(fx, &p, 5000);
	/* Recorded before anything is sent. */
	axis_downloads_set_fault(fx->downloads, AXIS_DOWNLOAD_FAULT_AFTER_RECORD);
	peers_send(fx, FALSE, "Made.Up.Album", &id);
	g_assert_cmpuint(axis_test_plex_count(p.server, "/batch"), ==, 0);
	assert_state(fx, id, "sending");
	ref = q(fx, "SELECT client_ref FROM download WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_cmpuint(strlen(ref), ==, 16);
	axis_test_db_exec(fx->t->db, "UPDATE download SET created_at = now() - interval '1 day'");
	fx->downloads->started_us -= (gint64)86400 * G_USEC_PER_SEC;
	/* It has an identifier, and is not removed while it is being sent. */
	g_assert_false(axis_downloads_remove_full(fx->downloads, id, TRUE, NULL, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_BUSY);
	g_clear_error(&error);
	assert_state(fx, id, "sending");
	/* Another item of the same name is not it... */
	g_ptr_array_add(p.lines, g_strdup("somebody-elses|Made.Up.Album|axis|queued"));
	report = peers_poll(fx, p.client_id);
	g_assert_cmpuint(report.adopted, ==, 0);
	g_assert_cmpuint(report.not_found, ==, 1);
	assert_state(fx, id, "failed");

	/* ...and one of its identifier is, whatever its name. */
	axis_downloads_set_fault(fx->downloads, AXIS_DOWNLOAD_FAULT_AFTER_SEND);
	peers_send(fx, FALSE, "Made.Up.Album.Again", &id);
	assert_state(fx, id, "sending");
	g_free(ref);
	ref = q(fx, "SELECT client_ref FROM download WHERE id = %" G_GINT64_FORMAT, id);
	g_ptr_array_set_size(p.lines, 0);
	g_ptr_array_add(p.lines, g_strdup("somebody-elses|Made.Up.Album.Again|axis|queued"));
	g_ptr_array_add(p.lines, g_strdup_printf("%s|another name|axis|queued", ref));
	axis_test_db_exec(fx->t->db, "UPDATE download SET created_at = now() - interval '1 day'");
	report = peers_poll(fx, p.client_id);
	g_assert_cmpuint(report.adopted, ==, 1);
	assert_state(fx, id, "queued");
	now = q(fx, "SELECT client_ref FROM download WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_cmpstr(now, ==, ref);
	g_assert_cmpuint(axis_test_plex_count(p.server, "/batch"), ==, 1);

	/* A client that answers with another identifier is not believed: the
	 * record keeps its own, for the next poll to settle. */
	axis_downloads_set_fault(fx->downloads, AXIS_DOWNLOAD_FAULT_NONE);
	other_ref = TRUE;
	g_assert_cmpint(peers_send(fx, FALSE, "Made.Up.Album.Third", &id), ==, AXIS_DOWNLOAD_ERROR_UNCERTAIN);
	other_ref = FALSE;
	assert_state(fx, id, "sending");
	g_free(ref);
	ref = q(fx, "SELECT client_ref FROM download WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_cmpuint(strlen(ref), ==, 16);

	/* Another kind knows no identifier before, and goes by the name. */
	axis_downloads_set_fault(fx->downloads, AXIS_DOWNLOAD_FAULT_AFTER_RECORD);
	peers_send(fx, TRUE, "Made.Up.Book", &id);
	g_free(now);
	now = q(fx, "SELECT client_ref FROM download WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_null(now);
	g_ptr_array_set_size(p.lines, 0);
	g_ptr_array_add(p.lines, g_strdup("the-book|Made.Up.Book|axis|queued"));
	axis_test_db_exec(fx->t->db, "UPDATE download SET created_at = now() - interval '1 day' WHERE state = 'sending'");
	report = peers_poll(fx, p.plain_id);
	g_assert_cmpuint(report.adopted, ==, 1);
	now = q(fx, "SELECT client_ref FROM download WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_cmpstr(now, ==, "the-book");
	peers_end(fx, &p);
}

/* A kind's own wait counts from the later of the record and Axis's start; the
 * shared one from the record alone. */
static void
test_track_reconcile_after(Fixture *fx, gconstpointer data)
{
	static const struct {
		gint record_s;
		gint start_s;
		const gchar *state;
	} cases[] = {
		{ 86400, 0, "sending" },	/* a day old, and Axis has just started */
		{ 300, 86400, "sending" },
		{ 86400, 540, "sending" },
		{ 86400, 660, "failed" },
		{ 660, 86400, "failed" },
	};
	gint64 started;
	gint64 id = 0;
	Peers p;
	guint i;

	peers_begin(fx, &p, 5000);
	started = g_get_real_time();
	axis_downloads_set_fault(fx->downloads, AXIS_DOWNLOAD_FAULT_AFTER_RECORD);
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *name = g_strdup_printf("Made.Up.Album.%u", i);
		g_autofree gchar *sql = NULL;

		peers_send(fx, FALSE, name, &id);
		sql = g_strdup_printf("UPDATE download SET created_at = now() - interval '%d seconds' WHERE id = %"
			G_GINT64_FORMAT, cases[i].record_s, id);
		axis_test_db_exec(fx->t->db, sql);
		fx->downloads->started_us = started - (gint64)cases[i].start_s * G_USEC_PER_SEC;
		peers_poll(fx, p.client_id);
		assert_state(fx, id, cases[i].state);
		axis_test_db_exec(fx->t->db, "UPDATE download SET state = 'failed', finished_at = now() WHERE state = 'sending'");
	}
	/* Another kind: 30 seconds after the record, whenever Axis started. */
	fx->downloads->started_us = started;
	peers_send(fx, TRUE, "Made.Up.Book", &id);
	peers_poll(fx, p.plain_id);
	assert_state(fx, id, "sending");
	axis_test_db_exec(fx->t->db, "UPDATE download SET created_at = now() - interval '40 seconds' WHERE state = 'sending'");
	peers_poll(fx, p.plain_id);
	assert_state(fx, id, "failed");
	peers_end(fx, &p);
}

/* What a kind whose client lists no category is told to ask for. */
static void
test_track_refs_given(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *sql = NULL;
	Peers p;

	peers_begin(fx, &p, 5000);
	sql = g_strdup_printf("INSERT INTO download (client_id, client_name, protocol, source, release_name, client_ref, state,"
		" created_at, sent_at, finished_at) SELECT c, 'Peers', 'soulseek', 'file', 'Made up', r, s, now() - interval '2 days', se, f"
		" FROM (VALUES (1, %" G_GINT64_FORMAT "::bigint, 'r-sending', 'sending', NULL::timestamptz, NULL::timestamptz),"
		" (2, %" G_GINT64_FORMAT ", 'r-queued', 'queued', now(), NULL),"
		" (3, %" G_GINT64_FORMAT ", 'r-notsent', 'failed', NULL, now() - interval '23 hours'),"
		" (4, %" G_GINT64_FORMAT ", 'r-old', 'failed', NULL, now() - interval '25 hours'),"
		" (5, %" G_GINT64_FORMAT ", 'r-failed', 'failed', now(), now()),"
		" (6, %" G_GINT64_FORMAT ", 'r-removed', 'removed', now(), now()),"
		" (7, %" G_GINT64_FORMAT ", 'r-other', 'queued', now(), NULL)) v(o, c, r, s, se, f) ORDER BY o", p.client_id,
		p.client_id, p.client_id, p.client_id, p.client_id, p.client_id, p.plain_id);
	axis_test_db_exec(fx->t->db, sql);
	peers_poll(fx, p.client_id);
	g_assert_cmpstr(seen_refs, ==, "r-sending:sending r-queued:queued r-notsent:failed ");
	peers_end(fx, &p);
}

/* A kind that asks for it is polled every 2 seconds while its client is
 * silent, for 10 minutes; its silence is told from a client that answers. */
static void
test_track_fast_polls(Fixture *fx, gconstpointer data)
{
	const gint64 usual = 30 * G_USEC_PER_SEC;
	const gint64 quick = 2 * G_USEC_PER_SEC;
	gint64 now = 1000 * G_USEC_PER_SEC;
	gint64 silent_since = 0;
	AxisDownloadPollReport report;
	Peers p;

	/* One that answers, or whose kind does not ask for it: as ever. */
	g_assert_cmpint(axis_download_next_poll(&silent_since, now, FALSE, usual), ==, now + usual);
	g_assert_cmpint(silent_since, ==, 0);
	g_assert_cmpint(axis_download_next_poll(&silent_since, now, TRUE, usual), ==, now + quick);
	g_assert_cmpint(axis_download_next_poll(&silent_since, now + 599 * G_USEC_PER_SEC, TRUE, usual), ==,
		now + 599 * G_USEC_PER_SEC + quick);
	g_assert_cmpint(axis_download_next_poll(&silent_since, now + 600 * G_USEC_PER_SEC, TRUE, usual), ==,
		now + 600 * G_USEC_PER_SEC + usual);
	/* It answered: the next silence has 10 minutes of its own. */
	now += 700 * G_USEC_PER_SEC;
	g_assert_cmpint(axis_download_next_poll(&silent_since, now, FALSE, usual), ==, now + usual);
	g_assert_cmpint(axis_download_next_poll(&silent_since, now, TRUE, usual), ==, now + quick);
	/* Never slower than it would be. */
	g_assert_cmpint(axis_download_next_poll(&silent_since, now, TRUE, G_USEC_PER_SEC), ==, now + G_USEC_PER_SEC);

	peers_begin(fx, &p, 400);
	report = peers_poll(fx, p.client_id);
	g_assert_true(report.reached);
	g_assert_false(report.silent);
	p.status = 500;
	report = peers_poll(fx, p.client_id);
	g_assert_false(report.silent);
	p.status = 0;
	p.list_hangs = TRUE;
	report = peers_poll(fx, p.client_id);
	g_assert_false(report.reached);
	g_assert_true(report.silent);
	report = peers_poll(fx, p.plain_id);
	g_assert_false(report.reached);
	g_assert_false(report.silent);
	peers_end(fx, &p);
}

/* A completed download of @name with its folder, which holds a file, a folder
 * and a link out of it; its identifier. */
static gchar *
peers_finished(
	Fixture     *fx,
	Peers       *p,
	gboolean     plain,
	const gchar *name,
	const gchar *outside,
	gint64      *id,
	gchar      **folder
){
	g_autofree gchar *disc = NULL;
	g_autofree gchar *link = NULL;
	gchar *ref;
	guint i;

	g_assert_cmpint(peers_send(fx, plain, name, id), ==, -1);
	ref = q(fx, "SELECT client_ref FROM download WHERE id = %" G_GINT64_FORMAT, *id);
	*folder = g_build_filename(fx->disk, "peers", "axis", ref, NULL);
	disc = g_build_filename(*folder, "CD1", NULL);
	link = g_build_filename(*folder, "link", NULL);
	axis_test_storage_mkdir(disc);
	axis_test_write_named(disc, "01 - Made up.flac", "made up");
	g_assert_cmpint(symlink(outside, link), ==, 0);
	for (i = 0; i < p->lines->len; i++) {
		if (g_str_has_prefix(g_ptr_array_index(p->lines, i), ref)) {
			g_free(g_ptr_array_index(p->lines, i));
			g_ptr_array_index(p->lines, i) = g_strdup_printf("%s|%s|axis|completed", ref, name);
		}
	}
	peers_poll(fx, plain ? p->plain_id : p->client_id);
	assert_state(fx, *id, "completed");
	return ref;
}

/* What the record says of the folder. */
static void
assert_folder(
	Fixture     *fx,
	gint64       id,
	const gchar *expected
){
	g_autofree gchar *now = q(fx, "SELECT coalesce(folder_removal, '-') || '|' || coalesce(folder_removal_text, '-')"
		" FROM download WHERE id = %" G_GINT64_FORMAT, id);

	if (strstr(now, expected) != now)
		g_error("expected %s, got %s", expected, now);
}

static void
read_only(
	Fixture  *fx,
	gboolean  on
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, on ? "true" : "false", &error));
	g_assert_no_error(error);
}

static guint
retry_folders(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	guint deleted = 99;

	g_assert_true(axis_downloads_retry_folders(fx->downloads, &deleted, &error));
	g_assert_no_error(error);
	return deleted;
}

/* The client deletes no files: Axis removes the download's folder, and that
 * alone, after the client let go of it; another kind's is its client's. */
static void
test_track_folder_removed_by_axis(Fixture *fx, gconstpointer data)
{
	gchar *outside = axis_test_storage_dir_new();
	g_autofree gchar *kept = g_build_filename(outside, "kept.flac", NULL);
	g_autofree gchar *beside = g_build_filename(fx->disk, "peers", "axis", "a-persons-own", NULL);
	g_autofree gchar *category = g_build_filename(fx->disk, "peers", "axis", NULL);
	g_autoptr(GError) error = NULL;
	gint64 clients[2];
	guint i;
	Peers p;

	peers_begin(fx, &p, 5000);
	clients[0] = p.client_id;
	clients[1] = p.plain_id;
	axis_test_write_named(outside, "kept.flac", "made up");
	axis_test_storage_mkdir(beside);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	for (i = 0; i < 2; i++) {
		g_assert_true(axis_downloads_add_path_map(fx->downloads, clients[i], "/peers", fx->volume_id, "peers", &error));
		g_assert_no_error(error);
	}

	/* Removed with its files, then one that the client has no more. */
	for (i = 0; i < 2; i++) {
		g_autofree gchar *name = g_strdup_printf("Made.Up.Album.%u", i);
		g_autofree gchar *folder = NULL;
		g_autofree gchar *ref = NULL;
		g_autofree gchar *left = NULL;
		gint64 id = 0;

		ref = peers_finished(fx, &p, FALSE, name, outside, &id, &folder);
		if (i == 1)
			g_ptr_array_set_size(p.lines, 0);
		axis_downloads_remove_full(fx->downloads, id, TRUE, &left, &error);
		if (i == 1)
			g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_GONE);
		else
			g_assert_no_error(error);
		g_clear_error(&error);
		g_assert_null(left);
		g_assert_true(seen_put);
		assert_state(fx, id, i == 1 ? "gone" : "removed");
		assert_folder(fx, id, "done|Axis deleted it.");
		g_assert_false(g_file_test(folder, G_FILE_TEST_EXISTS));
		g_assert_true(g_file_test(kept, G_FILE_TEST_EXISTS));
		g_assert_true(g_file_test(beside, G_FILE_TEST_IS_DIR));
	}

	/* Without its files: they stay. */
	{
		g_autofree gchar *folder = NULL;
		g_autofree gchar *ref = NULL;
		gint64 id = 0;

		ref = peers_finished(fx, &p, FALSE, "Made.Up.Album.Left", outside, &id, &folder);
		g_assert_true(axis_downloads_remove(fx->downloads, id, FALSE, &error));
		g_assert_no_error(error);
		g_assert_true(g_file_test(folder, G_FILE_TEST_IS_DIR));
	}

	/* After its import, whatever is done with torrents. */
	{
		g_autofree gchar *folder = NULL;
		g_autofree gchar *ref = NULL;
		gint64 id = 0;

		ref = peers_finished(fx, &p, FALSE, "Made.Up.Album.Imported", outside, &id, &folder);
		axis_test_db_exec(fx->t->db, "UPDATE download SET state = 'imported', finished_at = now()"
			" WHERE state = 'completed'");
		g_assert_true(axis_downloads_remove_imported(fx->downloads, id, FALSE, &error));
		g_assert_no_error(error);
		g_assert_false(g_file_test(folder, G_FILE_TEST_EXISTS));
		assert_state(fx, id, "imported");
	}

	/* Another kind: Axis touches nothing, the client was asked. */
	{
		g_autofree gchar *folder = NULL;
		g_autofree gchar *ref = NULL;
		gint64 id = 0;

		seen_put = TRUE;
		ref = peers_finished(fx, &p, TRUE, "Made.Up.Book", outside, &id, &folder);
		g_assert_false(axis_downloads_remove(fx->downloads, id, TRUE, &error));
		g_assert_nonnull(error);
		g_clear_error(&error);
		/* (It may not send a PUT, nor the DELETE its removal is here.) */
		g_assert_false(seen_put);
		g_assert_cmpuint(p.lines->len, >, 0);
		g_assert_true(g_file_test(folder, G_FILE_TEST_IS_DIR));
	}

	/* In a library folder now: left where it is, and said. */
	{
		g_autofree gchar *folder = NULL;
		g_autofree gchar *ref = NULL;
		g_autofree gchar *left = NULL;
		gint64 id = 0;

		ref = peers_finished(fx, &p, FALSE, "Made.Up.Album.In.Library", outside, &id, &folder);
		axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "peers/axis", AXIS_MEDIA_MUSIC);
		g_assert_true(axis_downloads_remove_full(fx->downloads, id, TRUE, &left, &error));
		g_assert_no_error(error);
		g_assert_nonnull(left);
		g_assert_nonnull(strstr(left, "library folder"));
		g_assert_true(g_file_test(folder, G_FILE_TEST_IS_DIR));
	}
	g_assert_true(g_file_test(category, G_FILE_TEST_IS_DIR));
	g_assert_true(g_file_test(kept, G_FILE_TEST_EXISTS));
	peers_end(fx, &p);
	axis_test_storage_dir_free(outside);
}

/* (Review of 285.)  The client let go of the download while nothing on disk may
 * be changed: the folder is still to go, its record says so, polls change
 * nothing of that, and it goes at a later try; by then a client is not asked. */
static void
test_track_folder_not_forgotten(Fixture *fx, gconstpointer data)
{
	static const gchar *const ways[] = { "on its way", "completed", "not at its client", "asked again" };
	gchar *outside = axis_test_storage_dir_new();
	g_autofree gchar *beside = g_build_filename(fx->disk, "peers", "axis", "a-persons-own", NULL);
	g_autoptr(GError) error = NULL;
	guint i;
	Peers p;

	peers_begin(fx, &p, 5000);
	axis_test_storage_mkdir(beside);
	g_assert_true(axis_downloads_add_path_map(fx->downloads, p.client_id, "/peers", fx->volume_id, "peers", &error));
	for (i = 0; i < G_N_ELEMENTS(ways); i++) {
		g_autofree gchar *name = g_strdup_printf("Made.Up.Album.%u", i);
		g_autofree gchar *folder = NULL;
		g_autofree gchar *ref = NULL;
		g_autofree gchar *batch = NULL;
		gint64 id = 0;
		guint asked;
		guint k;

		g_test_message("%s", ways[i]);
		if (i == 0) {
			g_assert_cmpint(peers_send(fx, FALSE, name, &id), ==, -1);
			ref = q(fx, "SELECT client_ref FROM download WHERE id = %" G_GINT64_FORMAT, id);
			folder = g_build_filename(fx->disk, "peers", "axis", ref, NULL);
			axis_test_storage_mkdir(folder);
			axis_test_write_named(folder, "01 - Made up.flac", "made up");
		} else {
			ref = peers_finished(fx, &p, FALSE, name, outside, &id, &folder);
		}
		batch = g_strdup_printf("/batch/%s", ref);
		if (i == 2)
			g_ptr_array_set_size(p.lines, 0);
		read_only(fx, TRUE);
		g_assert_false(axis_downloads_remove_full(fx->downloads, id, TRUE, NULL, &error));
		g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_FAILED);
		g_assert_nonnull(strstr(error->message, "its client let go of it"));
		g_clear_error(&error);
		g_assert_cmpuint(p.lines->len, ==, 0);
		for (k = 0; k < 6; k++)
			peers_poll(fx, p.client_id);
		g_assert_cmpuint(retry_folders(fx), ==, 0);
		assert_state(fx, id, i == 2 ? "gone" : "removed");
		assert_folder(fx, id, "pending|Its client let go of it, but its folder there, /peers/axis/");
		assert_q(fx, "1", "SELECT count(*) FROM download WHERE folder_removal_since IS NOT NULL");
		g_assert_true(g_file_test(folder, G_FILE_TEST_IS_DIR));

		read_only(fx, FALSE);
		asked = axis_test_plex_count(p.server, batch);
		g_assert_cmpuint(asked, >, 0);
		if (i == 3) {
			g_assert_true(axis_downloads_remove_full(fx->downloads, id, TRUE, NULL, &error));
			g_assert_no_error(error);
		} else {
			g_assert_cmpuint(retry_folders(fx), ==, 1);
		}
		g_assert_cmpuint(axis_test_plex_count(p.server, batch), ==, asked);
		assert_folder(fx, id, "done|Axis deleted it.");
		assert_q(fx, "0", "SELECT count(*) FROM download WHERE folder_removal_since IS NOT NULL");
		g_assert_false(g_file_test(folder, G_FILE_TEST_EXISTS));
		g_assert_true(g_file_test(beside, G_FILE_TEST_IS_DIR));
		/* Nothing is left to do. */
		g_assert_cmpuint(retry_folders(fx), ==, 0);
		g_assert_false(axis_downloads_remove_full(fx->downloads, id, TRUE, NULL, &error));
		g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID);
		g_clear_error(&error);
	}
	peers_end(fx, &p);
	axis_test_storage_dir_free(outside);
}

/* A later try leaves the folder, and the record says why, when it has gone on
 * for too long, when the folder is another's by now or in a library folder,
 * and when its client is gone; and it touches no download of another kind, and
 * none that is not recorded as waiting. */
static void
test_track_folder_left_in_the_end(Fixture *fx, gconstpointer data)
{
	static const struct {
		const gchar *sql;
		const gchar *says;	/* NULL: it is not looked at */
		gboolean read_only;
	} cases[] = {
		{ "UPDATE download SET folder_removal_since = now() - interval '31 days'", "for 30 days and does not try again",
		  TRUE },
		{ "UPDATE download SET folder_removal_since = now() - interval '29 days'", NULL, TRUE },
		{ "INSERT INTO library_root (name, volume_id, rel_path, media_type) SELECT 'Made up', id, 'peers', 'music'"
		  " FROM volume", "library folder", FALSE },
		{ "INSERT INTO download (client_id, client_name, client_ref, protocol, source, release_name, state, sent_at)"
		  " SELECT client_id, client_name, client_ref, protocol, source, release_name, 'queued', now() FROM download"
		  " ORDER BY id DESC LIMIT 1", "a later download has the same folder", FALSE },
		{ "UPDATE download SET folder_removal = NULL", NULL, FALSE },
		{ "UPDATE download SET protocol = 'usenet'", NULL, FALSE },
		{ "UPDATE download SET state = 'imported'", NULL, FALSE },
		{ "UPDATE download SET client_id = NULL", "its client is no longer set up", FALSE },
	};
	gchar *outside = axis_test_storage_dir_new();
	g_autoptr(GError) error = NULL;
	guint i;
	Peers p;

	peers_begin(fx, &p, 5000);
	g_assert_true(axis_downloads_add_path_map(fx->downloads, p.client_id, "/peers", fx->volume_id, "peers", &error));
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *name = g_strdup_printf("Made.Up.Album.%u", i);
		g_autofree gchar *folder = NULL;
		g_autofree gchar *ref = NULL;
		g_autofree gchar *says = NULL;
		gint64 id = 0;

		g_test_message("case %u", i);
		ref = peers_finished(fx, &p, FALSE, name, outside, &id, &folder);
		read_only(fx, TRUE);
		g_assert_false(axis_downloads_remove(fx->downloads, id, TRUE, &error));
		g_clear_error(&error);
		axis_test_db_exec(fx->t->db, cases[i].sql);
		read_only(fx, cases[i].read_only);
		g_assert_cmpuint(retry_folders(fx), ==, 0);
		says = q(fx, "SELECT coalesce(folder_removal, '-') || '|' || coalesce(folder_removal_text, '-') FROM download"
			" WHERE id = %" G_GINT64_FORMAT, id);
		g_test_message("  %s", says);
		if (cases[i].says != NULL) {
			g_assert_true(g_str_has_prefix(says, "left|"));
			g_assert_nonnull(strstr(says, cases[i].says));
			read_only(fx, FALSE);
			g_assert_cmpuint(retry_folders(fx), ==, 0);
		} else {
			g_assert_false(g_str_has_prefix(says, "left|") || g_str_has_prefix(says, "done|"));
		}
		g_assert_true(g_file_test(folder, G_FILE_TEST_IS_DIR));
		axis_test_db_exec(fx->t->db, "DELETE FROM library_root WHERE rel_path = 'peers'");
		axis_test_db_exec(fx->t->db, "DELETE FROM download");
		g_ptr_array_set_size(p.lines, 0);
	}
	peers_end(fx, &p);
	axis_test_storage_dir_free(outside);
}

/* After an import: its caller is told what became of the folder, also when the
 * client did not have the download. */
static void
test_track_folder_after_import(Fixture *fx, gconstpointer data)
{
	static const struct {
		gboolean lacks;	/* the client does not have it */
		gboolean root;	/* it is in a library folder */
		gboolean waits;	/* first, nothing can be deleted */
		gboolean no_folder;
		AxisDownloadFolderEnd end;
	} cases[] = {
		{ FALSE, FALSE, FALSE, FALSE, AXIS_DOWNLOAD_FOLDER_DELETED },
		{ TRUE, FALSE, FALSE, FALSE, AXIS_DOWNLOAD_FOLDER_DELETED },
		{ FALSE, FALSE, TRUE, FALSE, AXIS_DOWNLOAD_FOLDER_DELETED },
		{ FALSE, FALSE, FALSE, TRUE, AXIS_DOWNLOAD_FOLDER_ABSENT },
		{ FALSE, TRUE, FALSE, FALSE, AXIS_DOWNLOAD_FOLDER_LEFT },
		{ TRUE, TRUE, FALSE, FALSE, AXIS_DOWNLOAD_FOLDER_LEFT },
	};
	gchar *outside = axis_test_storage_dir_new();
	g_autoptr(GError) error = NULL;
	guint i;
	Peers p;

	peers_begin(fx, &p, 5000);
	read_only(fx, FALSE);
	g_assert_true(axis_downloads_add_path_map(fx->downloads, p.client_id, "/peers", fx->volume_id, "peers", &error));
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *name = g_strdup_printf("Made.Up.Album.%u", i);
		g_autofree gchar *folder = NULL;
		g_autofree gchar *ref = NULL;
		g_autofree gchar *left = NULL;
		AxisDownloadFolderEnd end = AXIS_DOWNLOAD_FOLDER_NOT_AXIS;
		gboolean lacks = cases[i].lacks || cases[i].waits;
		gboolean ok;
		gint64 id = 0;

		g_test_message("case %u", i);
		ref = peers_finished(fx, &p, FALSE, name, outside, &id, &folder);
		axis_test_db_exec(fx->t->db, "UPDATE download SET state = 'imported', finished_at = now()"
			" WHERE state = 'completed'");
		if (cases[i].lacks)
			g_ptr_array_set_size(p.lines, 0);
		if (cases[i].root)
			axis_test_db_exec(fx->t->db, "INSERT INTO library_root (name, volume_id, rel_path, media_type) SELECT"
				" 'Made up', id, 'peers', 'music' FROM volume");
		if (cases[i].no_folder) {
			g_autofree gchar *moved = g_strconcat(folder, "-moved", NULL);

			g_assert_cmpint(rename(folder, moved), ==, 0);
		}
		if (cases[i].waits) {
			read_only(fx, TRUE);
			g_assert_false(axis_downloads_remove_imported_full(fx->downloads, id, FALSE, &left, &end, &error));
			g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_FAILED);
			g_clear_error(&error);
			g_assert_cmpint(end, ==, AXIS_DOWNLOAD_FOLDER_WAITS);
			/* Its import tries again, and says it. */
			assert_folder(fx, id, "-|-");
			read_only(fx, FALSE);
			g_assert_cmpuint(retry_folders(fx), ==, 0);
			g_assert_true(g_file_test(folder, G_FILE_TEST_IS_DIR));
		}
		ok = axis_downloads_remove_imported_full(fx->downloads, id, FALSE, &left, &end, &error);
		g_assert_cmpint(ok, ==, !lacks);
		if (lacks)
			g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_GONE);
		g_clear_error(&error);
		g_assert_cmpint(end, ==, cases[i].end);
		g_assert_cmpint(left != NULL, ==, cases[i].root);
		if (left != NULL)
			g_assert_true(g_str_has_prefix(left, lacks ? "Its client no longer had it. Its files were left where they are: " :
				"Removed from its client without its data. Its files were left where they are: "));
		g_assert_cmpint(g_file_test(folder, G_FILE_TEST_EXISTS), ==, cases[i].root);
		assert_state(fx, id, "imported");
		assert_q(fx, "0", "SELECT count(*) FROM download WHERE folder_removal_since IS NOT NULL");
		axis_test_db_exec(fx->t->db, "DELETE FROM library_root WHERE rel_path = 'peers'");
		g_ptr_array_set_size(p.lines, 0);
	}
	peers_end(fx, &p);
	axis_test_storage_dir_free(outside);
}

static const gchar *guard_name;

static gchar *
guard_folder_name(const AxisDownloadKindInfo *self, const gchar *client_ref)
{
	return g_strdup(guard_name != NULL ? guard_name : client_ref);
}

/* (Review of 285.)  What the removal must never reach. */
static void
test_track_folder_guards(Fixture *fx, gconstpointer data)
{
	static AxisDownloadKindInfo kind;
	static const struct {
		const gchar *name;	/* the kind's, NULL for the download's own */
		const gchar *sql;	/* before */
		gboolean own_link;	/* the folder itself is a link out */
		gboolean category_link;	/* the category's folder is */
	} cases[] = {
		{ "..", NULL, FALSE, FALSE },
		{ ".", NULL, FALSE, FALSE },
		{ "", NULL, FALSE, FALSE },
		{ "../../victim", NULL, FALSE, FALSE },
		{ "victim/CD1", NULL, FALSE, FALSE },
		{ "victim ", NULL, FALSE, FALSE },
		{ "victim", "UPDATE download_client SET downloads_folder = NULL", FALSE, FALSE },
		{ "victim", "UPDATE download_client SET downloads_folder = '/peers/../peers'", FALSE, FALSE },
		{ "victim", "UPDATE download_client SET downloads_folder = '/elsewhere'", FALSE, FALSE },
		{ NULL, NULL, TRUE, FALSE },
		{ "victim", NULL, FALSE, TRUE },
		{ "victim", "INSERT INTO library_root (name, volume_id, rel_path, media_type) SELECT 'Made up', id,"
		  " 'peers/axis/victim', 'music' FROM volume", FALSE, FALSE },
		{ "victim", "INSERT INTO library_root (name, volume_id, rel_path, media_type) SELECT 'Made up', id,"
		  " 'peers/axis/victim/CD1', 'music' FROM volume", FALSE, FALSE },
		{ "victim", "INSERT INTO library_root (name, volume_id, rel_path, media_type) SELECT 'Made up', id,"
		  " 'peers', 'music' FROM volume", FALSE, FALSE },
	};
	gchar *outside = axis_test_storage_dir_new();
	g_autofree gchar *axis = g_build_filename(fx->disk, "peers", "axis", NULL);
	g_autofree gchar *aside = g_build_filename(fx->disk, "peers", "axis-aside", NULL);
	g_autofree gchar *victim = g_build_filename(axis, "victim", "CD1", NULL);
	g_autofree gchar *far = g_build_filename(outside, "victim", "CD1", NULL);
	g_autofree gchar *top = g_build_filename(fx->disk, "victim", "CD1", NULL);
	g_autoptr(GError) error = NULL;
	guint i;
	Peers p;

	kind = peers_kind;
	kind.folder_name = guard_folder_name;
	kind.name = "testguard";
	g_assert_true(axis_downloads_add_kind(fx->downloads, &kind, &error));
	peers_begin(fx, &p, 5000);
	axis_test_db_exec(fx->t->db, "UPDATE download_client SET kind = 'testguard' WHERE kind = 'testpeers'");
	axis_test_storage_mkdir(victim);
	axis_test_write_named(victim, "song", "made up");
	axis_test_storage_mkdir(far);
	axis_test_write_named(far, "song", "made up");
	axis_test_storage_mkdir(top);
	axis_test_write_named(top, "song", "made up");
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_true(axis_downloads_add_path_map(fx->downloads, p.client_id, "/peers", fx->volume_id, "peers", &error));
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *name = g_strdup_printf("Made.Up.Album.%u", i);
		g_autofree gchar *folder = NULL;
		g_autofree gchar *moved = NULL;
		g_autofree gchar *ref = NULL;
		g_autofree gchar *left = NULL;
		const gchar *const files[] = { victim, far, top };
		gint64 id = 0;
		guint k;

		g_test_message("case %u", i);
		guard_name = cases[i].name;
		ref = peers_finished(fx, &p, FALSE, name, outside, &id, &folder);
		if (cases[i].sql != NULL)
			axis_test_db_exec(fx->t->db, cases[i].sql);
		if (cases[i].own_link) {
			moved = g_strconcat(folder, "-moved", NULL);
			g_assert_cmpint(rename(folder, moved), ==, 0);
			g_assert_cmpint(symlink(outside, folder), ==, 0);
		}
		if (cases[i].category_link) {
			g_assert_cmpint(rename(axis, aside), ==, 0);
			g_assert_cmpint(symlink(outside, axis), ==, 0);
		}
		g_assert_true(axis_downloads_remove_full(fx->downloads, id, TRUE, &left, &error));
		g_assert_no_error(error);
		g_assert_nonnull(left);
		g_test_message("  %s", left);
		if (cases[i].category_link) {
			g_assert_cmpint(unlink(axis), ==, 0);
			g_assert_cmpint(rename(aside, axis), ==, 0);
		}
		for (k = 0; k < G_N_ELEMENTS(files); k++) {
			g_autofree gchar *song = g_build_filename(files[k], "song", NULL);

			g_assert_true(g_file_test(song, G_FILE_TEST_EXISTS));
		}
		axis_test_db_exec(fx->t->db, "DELETE FROM library_root WHERE rel_path LIKE 'peers%'");
		axis_test_db_exec(fx->t->db, "UPDATE download_client SET downloads_folder = '/peers' WHERE kind = 'testguard'");
	}
	peers_end(fx, &p);
	axis_test_storage_dir_free(outside);
}

/* (Review of 285.)  A record that was never sent has an identifier now.  Its
 * removal, when the same release was sent again, reaches the later download. */
static void
test_track_same_reference(Fixture *fx, gconstpointer data)
{
	gchar *outside = axis_test_storage_dir_new();
	g_autofree gchar *folder = NULL;
	g_autofree gchar *ref = NULL;
	g_autoptr(GError) error = NULL;
	gint64 first = 0;
	gint64 second = 0;
	Peers p;

	peers_begin(fx, &p, 5000);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_true(axis_downloads_add_path_map(fx->downloads, p.client_id, "/peers", fx->volume_id, "peers", &error));
	axis_downloads_set_fault(fx->downloads, AXIS_DOWNLOAD_FAULT_AFTER_RECORD);
	peers_send(fx, FALSE, "Made.Up.Album", &first);
	axis_downloads_set_fault(fx->downloads, AXIS_DOWNLOAD_FAULT_NONE);
	axis_test_db_exec(fx->t->db, "UPDATE download SET created_at = now() - interval '1 day'");
	fx->downloads->started_us -= (gint64)86400 * G_USEC_PER_SEC;
	peers_poll(fx, p.client_id);
	assert_state(fx, first, "failed");
	ref = peers_finished(fx, &p, FALSE, "Made.Up.Album", outside, &second, &folder);
	g_assert_false(axis_downloads_remove_full(fx->downloads, first, TRUE, NULL, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID);
	g_clear_error(&error);
	g_assert_cmpuint(p.lines->len, ==, 1);
	g_assert_true(g_file_test(folder, G_FILE_TEST_IS_DIR));
	assert_state(fx, first, "failed");
	assert_state(fx, second, "completed");
	/* The later one itself goes, and then the first is no other's. */
	g_assert_true(axis_downloads_remove_full(fx->downloads, second, TRUE, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(p.lines->len, ==, 0);
	g_assert_false(g_file_test(folder, G_FILE_TEST_EXISTS));
	g_assert_false(axis_downloads_remove_full(fx->downloads, first, TRUE, NULL, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_GONE);
	g_clear_error(&error);
	assert_state(fx, first, "gone");
	peers_end(fx, &p);
	axis_test_storage_dir_free(outside);
}

static guint n_rest_asked;

/* A test of a client that tries the two methods, and nothing else. */
static gboolean
rest_test(
	const AxisDownloadKindInfo  *self,
	AxisDownloadConn            *conn,
	const gchar                 *category,
	AxisDownloadTestResult      *result,
	GError                     **error
){
	g_autoptr(GBytes) body = g_bytes_new_static("x", 1);
	g_autoptr(GBytes) put = NULL;
	g_autoptr(GBytes) gone = NULL;
	g_autoptr(GError) refused = NULL;

	n_rest_asked++;
	g_assert_false(axis_download_conn_put(conn, "/batch/made-up", "text/plain", body, NULL, &put, &refused));
	g_assert_error(refused, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID);
	g_clear_error(&refused);
	g_assert_false(axis_download_conn_delete(conn, "/batch/made-up", NULL, &gone, &refused));
	g_assert_error(refused, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID);
	result->version = g_strdup("1");
	return TRUE;
}

/* Every kind of client there is, but a plugin's (/plugin-providers/download),
 * asks for none of what slskd's kind needs, and sends no PUT and no DELETE. */
static void
test_kinds_ask_for_nothing_new(Fixture *fx, gconstpointer data)
{
	static AxisDownloadKindInfo direct;
	static AxisDownloadKindInfo copies[3];
	const AxisDownloadKindInfo *kinds[5];
	g_autofree gchar *base = NULL;
	g_autoptr(GError) error = NULL;
	AxisYoutube *youtube;
	guint i;
	Peers p;

	peers_begin(fx, &p, 5000);
	base = axis_test_plex_base(p.server);
	youtube = axis_youtube_new(fx->t->pool, NULL, fx->t->storage, fx->downloads, fx->t->library, fx->disk, &error);
	g_assert_no_error(error);
	axis_books_source_kind_fill(&direct, NULL);
	kinds[0] = axis_download_sabnzbd_kind();
	kinds[1] = axis_download_deluge_kind();
	kinds[2] = axis_download_qbittorrent_kind();
	kinds[3] = axis_downloads_find_kind(fx->downloads, AXIS_YOUTUBE_KIND_NAME);
	kinds[4] = &direct;
	n_rest_asked = 0;
	for (i = 0; i < G_N_ELEMENTS(kinds); i++) {
		AxisDownloadTestResult result;
		g_autofree gchar *name = NULL;
		gint64 client;

		g_assert_nonnull(kinds[i]);
		g_test_message("%s", kinds[i]->name);
		axis_test_download_assert_plain_kind(kinds[i]);
		/* (A built-in kind has no address to send anything to.) */
		g_assert_cmpint(kinds[i]->builtin, ==, i >= 3);
		if (kinds[i]->builtin)
			continue;
		copies[i] = *kinds[i];
		name = g_strdup_printf("try%u", i);
		copies[i].name = g_intern_string(name);
		copies[i].test = rest_test;
		g_assert_true(axis_downloads_add_kind(fx->downloads, &copies[i], &error));
		client = add_client(fx, copies[i].name, copies[i].name, base, PEERS_KEY);
		memset(&result, 0, sizeof(result));
		g_assert_true(axis_downloads_test_client(fx->downloads, client, &result, &error));
		g_assert_no_error(error);
		axis_download_test_result_clear(&result);
	}
	g_assert_cmpuint(n_rest_asked, ==, 3);
	g_assert_cmpuint(axis_test_plex_count(p.server, "/batch/made-up"), ==, 0);
	axis_youtube_free(youtube);
	peers_end(fx, &p);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/download/bencode", test_bencode);
	g_test_add_func("/download/path/rules", test_path_rules);
	g_test_add_func("/download/item/own-name", test_item_own_name);
#define ADD(path, func) AXIS_TEST_ADD_DB_CASE("/download/" path, Fixture, NULL, func)
	ADD("client/secret-kept-apart", test_client_secret_is_kept_apart);
	ADD("client/test", test_client_test);
	ADD("client/test-wrong-secret", test_client_test_with_a_wrong_secret);
	ADD("client/delete", test_delete_client);
	ADD("remove/release", test_release_a_torrent);
	ADD("add/magnet", test_add_a_magnet);
	ADD("add/torrent-file", test_add_a_torrent_file);
	ADD("add/refused-requests", test_add_refuses_what_cannot_be_sent);
	ADD("own/only-axis", test_only_axis_downloads_are_touched);
	ADD("once/crash-before-send", test_crash_before_sending_is_never_sent);
	ADD("once/crash-after-send", test_crash_after_sending_is_adopted);
	ADD("once/lost-answer", test_lost_answer_is_matched_by_name);
	ADD("once/refused-or-unsent", test_refused_and_unsent_are_failed);
	ADD("track/completed", test_completed_with_its_location);
	ADD("track/failed", test_failed_with_the_clients_reason);
	ADD("track/client-down", test_client_down_fails_nothing);
	ADD("track/gone", test_gone_after_several_polls);
	ADD("track/stalled", test_stalled_is_a_flag);
	ADD("track/loop", test_tracking_polls_enabled_clients);
	ADD("track/switched-off", test_tracking_follows_a_switched_off_client);
	ADD("path/mapping", test_path_mapping);
	ADD("path/offline-volume", test_mapped_to_a_volume_that_is_offline);
	ADD("path/never-trimmed", test_client_path_never_trimmed);
	ADD("secret/stays-with-client", test_secrets_stay_with_their_client);
	ADD("secret/session-again", test_expired_session_logs_in_again);
	ADD("protocol-soulseek", test_protocol_soulseek);
	ADD("conn/own-time-limit", test_conn_own_time_limit);
	ADD("conn/lock-let-go", test_conn_lock_let_go);
	ADD("conn/forbidden-as-setup", test_conn_forbidden_as_setup);
	ADD("conn/bad-request-words", test_conn_bad_request_words);
	ADD("track/known-identifier", test_track_known_identifier);
	ADD("track/reconcile-after", test_track_reconcile_after);
	ADD("track/refs-given", test_track_refs_given);
	ADD("track/fast-polls", test_track_fast_polls);
	ADD("track/folder-removed-by-axis", test_track_folder_removed_by_axis);
	ADD("track/folder-not-forgotten", test_track_folder_not_forgotten);
	ADD("track/folder-left-in-the-end", test_track_folder_left_in_the_end);
	ADD("track/folder-after-import", test_track_folder_after_import);
	ADD("track/folder-guards", test_track_folder_guards);
	ADD("track/same-reference", test_track_same_reference);
	ADD("kinds-ask-for-nothing-new", test_kinds_ask_for_nothing_new);
#undef ADD
	return g_test_run();
}
