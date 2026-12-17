/*
 * test-web-preview.c - playing a file, or a trial's converted file: the
 * file handler with byte ranges, who may use it, the links for a media
 * player, what is never served, the cap on answers at once, and the Play
 * cards
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The real shell and the storage, library, probe, workers and conversions
 * modules on an ephemeral loopback port, with sessions opened in an auth
 * without a database, and the preview with small pieces (so that a file is
 * sent in many) and a small cap.  A trial is written into the records by
 * hand, with its file in the disk's work area; no worker runs.  The cards'
 * notes need ffmpeg's clips (tests/axis-test-media.h) and skip without them.
 *
 * Spec scenarios of file-preview: every scenario of "A file played with
 * byte ranges", "Only what the database names, beneath its volume", "Who
 * may play a file", "A link for a media player", "Answers at once are
 * capped" and "The Play cards".
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <glib.h>
#include <glib/gstdio.h>
#include <htmx-glib.h>
#include <libsoup/soup.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-jobs.h"
#include "axis-test-library.h"
#include "axis-test-media.h"
#include "axis-test-storage.h"
#include "axis-test-web.h"
#include "api/axis-worker-tokens.h"
#include "core/axis-module.h"
#include "core/axis-module-state.h"
#include "jobs/axis-job-registry.h"
#include "library/axis-library.h"
#include "probe/axis-probe.h"
#include "transcode/axis-conversion.h"
#include "transcode/axis-estimator.h"
#include "transcode/axis-profile-store.h"
#include "web/axis-session-store.h"
#include "web/axis-web.h"
#include "web/axis-web-auth.h"
#include "web/axis-web-auth-portal.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-conversions.h"
#include "web/axis-web-headers.h"
#include "web/axis-web-hub.h"
#include "web/axis-web-library.h"
#include "web/axis-web-preview.h"
#include "web/axis-web-probe.h"
#include "web/axis-web-settings.h"
#include "web/axis-web-storage.h"
#include "web/axis-web-workers.h"

/* The fixture's data: a client that stops reading is cut off quickly. */
#define STALL_SHORT GINT_TO_POINTER(1)

#define MAX_STREAMS   3
#define CHUNK_BYTES   4096
#define FILE_BYTES    100000
#define FILM          "Lantern Orchard (2019).mkv"

typedef struct
{
	AxisTestDb         *db;
	AxisDbPool         *pool;
	AxisSettings       *settings;
	AxisWebSettings    *web_settings;
	AxisStorage        *storage;
	AxisLibrary        *library;
	AxisProbe          *probe;
	AxisEstimator      *estimator;
	AxisConversions    *conv;
	AxisWorkerTokens   *tokens;
	AxisJobRegistry    *kinds;
	AxisWebStorage     *storage_ui;
	AxisWebLibrary     *library_ui;
	AxisWebProbe       *probe_ui;
	AxisWebWorkers     *workers_ui;
	AxisWebConversions *conversions_ui;
	AxisWebPreview     *preview;
	AxisModuleRegistry *registry;
	HtmxServer         *server;
	AxisWebAuth        *auth;
	AxisWeb            *web;
	AxisWebHub         *hub;
	SoupSession        *session;
	guint16             port;
	gchar              *admin;
	gchar              *viewer;
	gchar              *dir;
	AxisTestLibrary     view;
	gchar              *disk;
	gchar              *movies_dir;
	gint64              volume;
	gint64              movies;
	gchar              *content;	/* the film's bytes */
	gint64              film;
} Fixture;

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisLibraryTuning tuning;
	AxisWebPreviewOptions options;
	g_autofree gchar *path = NULL;
	guint i;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*is offline at*");
	axis_session_store_set_idle_seconds(30 * 24 * 3600);

	fx->dir = axis_test_storage_dir_new();
	fx->db = axis_test_db_new();
	if (fx->db == NULL)
		return;
	fx->pool = axis_test_jobs_pool(fx->db, 12);
	fx->settings = axis_settings_new();
	fx->web_settings = axis_web_settings_new(fx->settings, fx->pool);
	fx->hub = axis_web_hub_new(NULL);
	fx->storage = axis_storage_new(fx->pool, fx->settings);
	fx->library = axis_library_new(fx->pool, fx->storage);
	memset(&tuning, 0, sizeof(tuning));
	tuning.racy_window_ns = 0;
	tuning.guard_interval_ms = 1;
	axis_library_set_tuning(fx->library, &tuning);
	fx->probe = axis_probe_new(fx->pool, fx->storage, fx->settings);
	fx->estimator = axis_estimator_new(fx->pool, fx->storage, fx->settings);
	fx->conv = axis_conversions_new(fx->pool, fx->settings, fx->storage, fx->probe, fx->estimator);
	fx->tokens = axis_worker_tokens_new();
	fx->kinds = axis_job_registry_new();
	fx->storage_ui = axis_web_storage_new(fx->storage, fx->hub);
	fx->library_ui = axis_web_library_new(fx->library, fx->storage);
	fx->probe_ui = axis_web_probe_new(fx->probe, fx->storage);
	fx->workers_ui = axis_web_workers_new(fx->pool, fx->tokens, fx->estimator, 500);
	axis_web_workers_set_kinds(fx->workers_ui, fx->kinds);
	fx->conversions_ui = axis_web_conversions_new(fx->conv);
	axis_web_probe_add_file_card(fx->probe_ui, axis_web_conversions_file_collect, axis_web_conversions_file_render,
		axis_web_conversions_file_free, fx->conversions_ui);
	memset(&options, 0, sizeof(options));
	options.max_streams = MAX_STREAMS;
	options.chunk_bytes = CHUNK_BYTES;
	options.stall_ms = data == STALL_SHORT ? 500 : 60000;
	options.tick_ms = 100;
	fx->preview = axis_web_preview_new(fx->storage, fx->probe, fx->conv, &options);
	axis_web_probe_set_preview(fx->probe_ui, fx->preview);
	axis_web_conversions_set_preview(fx->conversions_ui, fx->preview);

	fx->registry = axis_module_registry_new();
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_settings_get_module(), fx->web_settings,
		&error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_storage_get_module(), fx->storage_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_library_get_module(), fx->library_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_probe_get_module(), fx->probe_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_workers_get_module(), fx->workers_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_conversions_get_module(), fx->conversions_ui,
		&error));
	g_assert_no_error(error);
	g_assert_true(axis_settings_add_modules(fx->settings, fx->registry, &error));
	g_assert_true(axis_settings_load(fx->settings, fx->pool, &error));
	g_assert_true(axis_module_state_load(fx->registry, fx->pool, &error));
	g_assert_true(axis_storage_load(fx->storage, &error));
	g_assert_no_error(error);
	axis_web_settings_sync(fx->web_settings);
	g_assert_true(axis_profile_store_sync_builtins(fx->pool, NULL, &error));
	g_assert_no_error(error);

	fx->server = htmx_server_new();
	g_assert_true(htmx_server_listen_on(fx->server, "127.0.0.1", 0, &error));
	fx->auth = axis_web_auth_new(NULL, "", AXIS_SECURE_COOKIES_AUTO, &error);
	g_assert_no_error(error);
	fx->web = axis_web_new(fx->server, fx->registry, fx->auth);
	axis_web_hub_install(fx->hub, fx->web, fx->auth);
	g_assert_true(htmx_server_start(fx->server, &error));
	g_assert_true(axis_module_registry_start_all(fx->registry, &error));
	g_assert_no_error(error);
	fx->admin = axis_web_auth_open_test_session(fx->auth, "root", AXIS_USER_ROLE_ADMIN);
	fx->viewer = axis_web_auth_open_test_session(fx->auth, "viewer", AXIS_USER_ROLE_USER);
	fx->port = axis_test_web_port(fx->server);
	fx->session = soup_session_new_with_options("timeout", 30, "idle-timeout", 30, NULL);

	fx->view.db = fx->db;
	fx->view.pool = fx->pool;
	fx->view.settings = fx->settings;
	fx->view.storage = fx->storage;
	fx->view.library = fx->library;
	fx->view.dir = fx->dir;
	fx->view.media = g_build_filename(fx->dir, "media", NULL);
	fx->view.stash = g_build_filename(fx->dir, "stash", NULL);
	axis_test_storage_mkdir(fx->view.media);
	axis_test_storage_mkdir(fx->view.stash);
	fx->disk = axis_test_library_disk(&fx->view, "disk1");
	fx->volume = axis_test_library_add_volume(&fx->view, fx->disk, "Disk");
	fx->movies = axis_test_library_add_root(&fx->view, fx->volume, fx->disk, "Movies", AXIS_MEDIA_MOVIES);
	fx->movies_dir = g_build_filename(fx->disk, "Movies", NULL);

	/* The film: bytes that differ from place to place, none of them zero. */
	fx->content = g_malloc(FILE_BYTES + 1);
	for (i = 0; i < FILE_BYTES; i++)
		fx->content[i] = (gchar)('A' + (i * 7 + i / 26) % 26);
	fx->content[FILE_BYTES] = '\0';
	path = g_build_filename(fx->movies_dir, FILM, NULL);
	g_assert_true(g_file_set_contents(path, fx->content, FILE_BYTES, NULL));
	axis_scan_result_free(axis_test_library_scan_expect(&fx->view, fx->movies, AXIS_SCAN_COMPLETE,
		AXIS_SCAN_REASON_NONE));
	fx->film = axis_test_library_n(&fx->view, "SELECT id FROM library_file WHERE rel_path = '%s'", FILM);
	g_assert_cmpint(fx->film, >, 0);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	axis_session_store_set_idle_seconds(30 * 24 * 3600);
	if (fx->db == NULL) {
		axis_test_storage_dir_free(fx->dir);
		axis_test_log_reset();
		return;
	}
	g_object_unref(fx->session);
	htmx_server_stop(fx->server);
	axis_web_preview_stop(fx->preview);
	axis_web_conversions_stop(fx->conversions_ui);
	axis_module_registry_stop_all(fx->registry);
	axis_web_workers_stop(fx->workers_ui);
	axis_web_probe_stop(fx->probe_ui);
	axis_web_library_stop(fx->library_ui);
	axis_web_storage_stop(fx->storage_ui);
	axis_web_settings_stop(fx->web_settings);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_web_free(fx->web);
	axis_web_hub_free(fx->hub);
	axis_web_conversions_free(fx->conversions_ui);
	axis_web_workers_free(fx->workers_ui);
	axis_web_probe_free(fx->probe_ui);
	axis_web_preview_unref(fx->preview);
	axis_web_library_free(fx->library_ui);
	axis_web_storage_free(fx->storage_ui);
	axis_web_settings_free(fx->web_settings);
	axis_web_auth_free(fx->auth);
	g_object_unref(fx->server);
	axis_module_registry_free(fx->registry);
	axis_job_registry_unref(fx->kinds);
	axis_worker_tokens_free(fx->tokens);
	axis_conversions_unref(fx->conv);
	axis_estimator_unref(fx->estimator);
	axis_probe_unref(fx->probe);
	axis_library_unref(fx->library);
	axis_storage_stop(fx->storage);
	axis_storage_unref(fx->storage);
	axis_settings_unref(fx->settings);
	axis_db_pool_free(fx->pool);
	axis_test_db_free(fx->db);
	axis_test_storage_dir_free(fx->dir);
	g_free(fx->view.media);
	g_free(fx->view.stash);
	g_free(fx->admin);
	g_free(fx->viewer);
	g_free(fx->disk);
	g_free(fx->movies_dir);
	g_free(fx->content);
	axis_test_log_reset();
}

AXIS_TEST_DB_CASES(Fixture, fx->db != NULL)

/* ── Helpers ────────────────────────────────────────────────────── */

static AxisTestReply
request(
	Fixture            *fx,
	const gchar        *method,
	const gchar        *path,
	const gchar        *cookie,
	const gchar *const *extra
){
	return axis_test_web_request(fx->session, fx->port, method, path, cookie, extra, NULL);
}

static AxisTestReply
post_as(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *path,
	gboolean     with_token
){
	AxisTestReply page = request(fx, "GET", "/conversions", fx->admin, NULL);
	g_autofree gchar *csrf = axis_test_web_csrf_token(page.body);
	const gchar *extra[3];

	g_assert_nonnull(csrf);
	axis_test_reply_clear(&page);
	extra[0] = "X-CSRF-Token";
	extra[1] = csrf;
	extra[2] = NULL;
	return axis_test_web_request(fx->session, fx->port, "POST", path, cookie, with_token ? extra : NULL, "a=b");
}

static void
assert_contains(
	const gchar *haystack,
	const gchar *needle
){
	g_autofree gchar *plain = haystack != NULL ? axis_test_web_unbroken(haystack) : NULL;

	if (plain == NULL || strstr(plain, needle) == NULL)
		g_error("expected to find '%s' in:\n%s", needle, haystack != NULL ? haystack : "(null)");
}

static void
assert_lacks(
	const gchar *haystack,
	const gchar *needle
){
	g_autofree gchar *plain = haystack != NULL ? axis_test_web_unbroken(haystack) : NULL;

	if (plain != NULL && strstr(plain, needle) != NULL)
		g_error("did not expect '%s' in:\n%s", needle, haystack);
}

static void
assert_status(
	AxisTestReply *reply,
	guint          status,
	const gchar   *what
){
	if (reply->status != status)
		g_error("%s: expected %u, got %u\n%s", what, status, reply->status, reply->body != NULL ? reply->body : "");
}

static gchar *
film_path(
	Fixture     *fx,
	const gchar *what
){
	return g_strdup_printf("/library/file/%" G_GINT64_FORMAT "%s", fx->film, what);
}

/* The bytes @first to @last of the film, as the body. */
static void
assert_body(
	Fixture       *fx,
	AxisTestReply *reply,
	gsize          first,
	gsize          last
){
	if (reply->length != last - first + 1)
		g_error("expected %" G_GSIZE_FORMAT " bytes, got %" G_GSIZE_FORMAT, last - first + 1, reply->length);
	g_assert_true(memcmp(reply->body, fx->content + first, reply->length) == 0);
}

static gboolean
nothing_busy(gpointer data)
{
	return axis_web_preview_get_n_busy(data) == 0;
}

/* Every answer was written and its place under the cap given back. */
static void
assert_idle(Fixture *fx)
{
	if (!axis_test_pump_until(nothing_busy, fx->preview, 5000))
		g_error("%u answers are still being sent", axis_web_preview_get_n_busy(fx->preview));
}

/* The path of the link a page of a new link shows. */
static gchar *
link_from(
	const gchar *page,
	const gchar *kind
){
	g_autofree gchar *needle = g_strdup_printf("/play/%s/", kind);
	const gchar *start = strstr(page, needle);
	const gchar *end;

	g_assert_nonnull(start);
	end = start + strcspn(start, "\"<&");
	return g_strndup(start, (gsize)(end - start));
}

/* ── A file played with byte ranges ─────────────────────────────── */

/* Scenarios: The whole file; One range; A suffix; Beyond the end; Several
 * ranges; HEAD; If-Range; the head of an answer. */
static void
test_ranges(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *play = film_path(fx, "/play");
	g_autofree gchar *etag = NULL;
	g_autofree gchar *modified = NULL;
	g_autofree gchar *expected_range = NULL;
	AxisTestReply reply;

	/* The whole file, in many pieces. */
	reply = request(fx, "GET", play, fx->admin, NULL);
	assert_status(&reply, 200, "the whole file");
	assert_body(fx, &reply, 0, FILE_BYTES - 1);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Accept-Ranges"), ==, "bytes");
	g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Type"), ==, "video/x-matroska");
	g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Length"), ==, "100000");
	g_assert_null(axis_test_reply_header(&reply, "Content-Range"));
	g_assert_cmpstr(axis_test_reply_header(&reply, "Cache-Control"), ==, "no-store");
	g_assert_cmpstr(axis_test_reply_header(&reply, "X-Content-Type-Options"), ==, "nosniff");
	g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Security-Policy"), ==, AXIS_WEB_CSP);
	assert_contains(AXIS_WEB_CSP, "media-src 'self'");
	etag = g_strdup(axis_test_reply_header(&reply, "ETag"));
	modified = g_strdup(axis_test_reply_header(&reply, "Last-Modified"));
	g_assert_nonnull(etag);
	g_assert_true(etag[0] == '"');
	g_assert_nonnull(modified);
	g_assert_true(g_str_has_suffix(modified, " GMT"));
	axis_test_reply_clear(&reply);

	/* One range. */
	{
		const gchar *const range[] = { "Range", "bytes=10-19", NULL };

		reply = request(fx, "GET", play, fx->admin, range);
		assert_status(&reply, 206, "one range");
		assert_body(fx, &reply, 10, 19);
		g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Range"), ==, "bytes 10-19/100000");
		g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Length"), ==, "10");
		g_assert_cmpstr(axis_test_reply_header(&reply, "Accept-Ranges"), ==, "bytes");
		axis_test_reply_clear(&reply);
	}
	/* From a byte to the end, across many pieces. */
	{
		const gchar *const range[] = { "Range", "bytes=5000-", NULL };

		reply = request(fx, "GET", play, fx->admin, range);
		assert_status(&reply, 206, "to the end");
		assert_body(fx, &reply, 5000, FILE_BYTES - 1);
		g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Range"), ==, "bytes 5000-99999/100000");
		axis_test_reply_clear(&reply);
	}
	/* A suffix: the last bytes (where a player looks for an index). */
	{
		const gchar *const range[] = { "Range", "bytes=-100", NULL };

		reply = request(fx, "GET", play, fx->admin, range);
		assert_status(&reply, 206, "a suffix");
		assert_body(fx, &reply, FILE_BYTES - 100, FILE_BYTES - 1);
		g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Range"), ==, "bytes 99900-99999/100000");
		axis_test_reply_clear(&reply);
	}
	/* A last position beyond the end reaches the end. */
	{
		const gchar *const range[] = { "Range", "bytes=99990-200000", NULL };

		reply = request(fx, "GET", play, fx->admin, range);
		assert_status(&reply, 206, "beyond the end");
		assert_body(fx, &reply, 99990, FILE_BYTES - 1);
		axis_test_reply_clear(&reply);
	}
	/* No byte of it in the file. */
	{
		const gchar *const range[] = { "Range", "bytes=100000-", NULL };

		reply = request(fx, "GET", play, fx->admin, range);
		assert_status(&reply, 416, "unsatisfiable");
		g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Range"), ==, "bytes */100000");
		g_assert_cmpuint(reply.length, ==, 0);
		axis_test_reply_clear(&reply);
	}
	/* Several ranges: the whole file. */
	{
		const gchar *const range[] = { "Range", "bytes=0-9,20-29", NULL };

		reply = request(fx, "GET", play, fx->admin, range);
		assert_status(&reply, 200, "several ranges");
		assert_body(fx, &reply, 0, FILE_BYTES - 1);
		axis_test_reply_clear(&reply);
	}
	/* A Range header that is not one is ignored. */
	{
		const gchar *const range[] = { "Range", "bytes=20-10", NULL };

		reply = request(fx, "GET", play, fx->admin, range);
		assert_status(&reply, 200, "not a range");
		assert_body(fx, &reply, 0, FILE_BYTES - 1);
		axis_test_reply_clear(&reply);
	}
	/* HEAD: the head and no body. */
	reply = request(fx, "HEAD", play, fx->admin, NULL);
	assert_status(&reply, 200, "HEAD");
	g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Length"), ==, "100000");
	g_assert_cmpstr(axis_test_reply_header(&reply, "Accept-Ranges"), ==, "bytes");
	g_assert_cmpuint(reply.length, ==, 0);
	axis_test_reply_clear(&reply);
	{
		const gchar *const range[] = { "Range", "bytes=-10", NULL };

		reply = request(fx, "HEAD", play, fx->admin, range);
		assert_status(&reply, 206, "HEAD of a range");
		g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Length"), ==, "10");
		g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Range"), ==, "bytes 99990-99999/100000");
		g_assert_cmpuint(reply.length, ==, 0);
		axis_test_reply_clear(&reply);
	}
	/* If-Range: the file as it was is the range; a changed one the whole. */
	{
		const gchar *const same[] = { "Range", "bytes=0-4", "If-Range", etag, NULL };
		const gchar *const dated[] = { "Range", "bytes=0-4", "If-Range", modified, NULL };
		const gchar *const other[] = { "Range", "bytes=0-4", "If-Range", "\"0-0-0-0\"", NULL };

		reply = request(fx, "GET", play, fx->admin, same);
		assert_status(&reply, 206, "If-Range, the same tag");
		assert_body(fx, &reply, 0, 4);
		axis_test_reply_clear(&reply);
		reply = request(fx, "GET", play, fx->admin, dated);
		/* A date never holds: a replacement has the original's time. */
		assert_status(&reply, 200, "If-Range, the same date");
		assert_body(fx, &reply, 0, FILE_BYTES - 1);
		axis_test_reply_clear(&reply);
		reply = request(fx, "GET", play, fx->admin, other);
		assert_status(&reply, 200, "If-Range, another tag");
		assert_body(fx, &reply, 0, FILE_BYTES - 1);
		axis_test_reply_clear(&reply);
	}
	assert_idle(fx);
}

/* Scenario: An empty file. */
static void
test_empty_file(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = g_build_filename(fx->movies_dir, "Saltmarsh Ledger (2015).mkv", NULL);
	g_autofree gchar *play = NULL;
	const gchar *const range[] = { "Range", "bytes=0-", NULL };
	AxisTestReply reply;
	gint64 id;

	g_assert_true(g_file_set_contents(path, "", 0, NULL));
	axis_scan_result_free(axis_test_library_scan_expect(&fx->view, fx->movies, AXIS_SCAN_COMPLETE,
		AXIS_SCAN_REASON_NONE));
	id = axis_test_library_n(&fx->view, "SELECT id FROM library_file WHERE rel_path = 'Saltmarsh Ledger (2015).mkv'");
	play = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/play", id);

	reply = request(fx, "GET", play, fx->admin, NULL);
	assert_status(&reply, 200, "an empty file");
	g_assert_cmpuint(reply.length, ==, 0);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Length"), ==, "0");
	axis_test_reply_clear(&reply);
	reply = request(fx, "GET", play, fx->admin, range);
	assert_status(&reply, 416, "a range of an empty file");
	g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Range"), ==, "bytes */0");
	axis_test_reply_clear(&reply);
	assert_idle(fx);
}

/* ── Only what the database names, beneath its volume ───────────── */

/* Scenarios: Gone; Not a media file; No such file. */
static void
test_gone(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = g_build_filename(fx->movies_dir, FILM, NULL);
	g_autofree gchar *play = film_path(fx, "/play");
	g_autofree gchar *notes = g_build_filename(fx->movies_dir, "notes.txt", NULL);
	g_autofree gchar *notes_play = NULL;
	AxisTestReply reply;
	gint64 id;

	g_assert_cmpint(g_unlink(path), ==, 0);
	reply = request(fx, "GET", play, fx->admin, NULL);
	assert_status(&reply, 404, "a file that is gone");
	assert_contains(reply.body, "The file is gone");
	assert_contains(reply.body, "The file is not on the disk any more.");
	axis_test_reply_clear(&reply);

	/* Only video and audio files are played. */
	g_assert_true(g_file_set_contents(notes, "Lines\n", -1, NULL));
	axis_scan_result_free(axis_test_library_scan_expect(&fx->view, fx->movies, AXIS_SCAN_COMPLETE,
		AXIS_SCAN_REASON_NONE));
	id = axis_test_library_n(&fx->view, "SELECT id FROM library_file WHERE rel_path = 'notes.txt'");
	notes_play = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/play", id);
	reply = request(fx, "GET", notes_play, fx->admin, NULL);
	assert_status(&reply, 404, "a text file");
	assert_contains(reply.body, "Axis plays video and audio files only.");
	axis_test_reply_clear(&reply);

	reply = request(fx, "GET", "/library/file/999999/play", fx->admin, NULL);
	assert_status(&reply, 404, "no such file");
	axis_test_reply_clear(&reply);
	reply = request(fx, "GET", "/library/file/x/play", fx->admin, NULL);
	assert_status(&reply, 404, "not a number");
	axis_test_reply_clear(&reply);
	assert_idle(fx);
}

/* Scenarios: A link in the file's place; A link on the way; Something that
 * is not a regular file; A recorded path that leaves its folder; A folder
 * that is not on the file's volume. */
static void
test_path_safety(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = g_build_filename(fx->movies_dir, FILM, NULL);
	g_autofree gchar *outside_dir = g_build_filename(fx->dir, "outside", NULL);
	g_autofree gchar *outside = g_build_filename(outside_dir, FILM, NULL);
	g_autofree gchar *moved = g_build_filename(fx->disk, "Movies.real", NULL);
	g_autofree gchar *play = film_path(fx, "/play");
	g_autofree gchar *secret = g_strnfill(FILE_BYTES, 'S');
	AxisTestReply reply;

	axis_test_storage_mkdir(outside_dir);
	g_assert_true(g_file_set_contents(outside, secret, FILE_BYTES, NULL));

	/* The file replaced by a link to a file outside the volume. */
	g_assert_cmpint(g_unlink(path), ==, 0);
	g_assert_cmpint(symlink(outside, path), ==, 0);
	reply = request(fx, "GET", play, fx->admin, NULL);
	assert_status(&reply, 403, "a link in the file's place");
	assert_contains(reply.body, "Axis does not play this file");
	assert_lacks(reply.body, "SSSSSSSS");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(g_unlink(path), ==, 0);

	/* The library folder replaced by a link to a folder outside. */
	g_assert_true(g_file_set_contents(path, fx->content, FILE_BYTES, NULL));
	g_assert_cmpint(g_rename(fx->movies_dir, moved), ==, 0);
	g_assert_cmpint(symlink(outside_dir, fx->movies_dir), ==, 0);
	reply = request(fx, "GET", play, fx->admin, NULL);
	assert_status(&reply, 403, "a link on the way");
	assert_lacks(reply.body, "SSSSSSSS");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(g_unlink(fx->movies_dir), ==, 0);
	g_assert_cmpint(g_rename(moved, fx->movies_dir), ==, 0);

	/* A FIFO where the file was: not opened for reading as a file (and
	 * never waited on). */
	g_assert_cmpint(g_unlink(path), ==, 0);
	g_assert_cmpint(mkfifo(path, 0600), ==, 0);
	reply = request(fx, "GET", play, fx->admin, NULL);
	assert_status(&reply, 403, "a FIFO");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(g_unlink(path), ==, 0);
	g_assert_true(g_file_set_contents(path, fx->content, FILE_BYTES, NULL));

	/* The record changed to a path that, read as the stored form names
	 * it, leaves the library folder ("\x2E\x2E" is ".."): refused before
	 * anything is opened.  The database refuses a plain "..". */
	axis_test_library_n(&fx->view, "UPDATE library_file SET rel_path = E'\\\\x2E\\\\x2E/outside/%s'"
		" WHERE id = %" G_GINT64_FORMAT " RETURNING 1", FILM, fx->film);
	reply = request(fx, "GET", play, fx->admin, NULL);
	assert_status(&reply, 403, "a recorded path that leaves its folder");
	assert_lacks(reply.body, "SSSSSSSS");
	axis_test_reply_clear(&reply);

	/* The record put in a library folder of another volume. */
	{
		g_autofree gchar *disk2 = axis_test_library_disk(&fx->view, "disk2");
		gint64 volume2 = axis_test_library_add_volume_beside(&fx->view, disk2, "Second disk");
		gint64 root2 = axis_test_library_add_root(&fx->view, volume2, disk2, "Movies", AXIS_MEDIA_MOVIES);

		axis_test_library_n(&fx->view, "UPDATE library_file SET rel_path = '%s', root_id = %" G_GINT64_FORMAT
			" WHERE id = %" G_GINT64_FORMAT " RETURNING 1", FILM, root2, fx->film);
		reply = request(fx, "GET", play, fx->admin, NULL);
		assert_status(&reply, 403, "a folder of another volume");
		assert_contains(reply.body, "it is not in a library folder Axis knows");
		axis_test_reply_clear(&reply);
	}
	assert_idle(fx);
}

/* ── Who may play a file ────────────────────────────────────────── */

/* Scenarios: Without a session; Not an administrator; A worker's token; The
 * portal's API (tests/test-portal-api.c holds the portal listener's half);
 * Making a link needs the CSRF token. */
static void
test_who(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *play = film_path(fx, "/play");
	g_autofree gchar *make = film_path(fx, "/play-link");
	g_autofree gchar *bearer = g_strdup("Bearer AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");
	const gchar *const worker[] = { "Authorization", bearer, NULL };
	const gchar *const htmx[] = { "HX-Request", "true", NULL };
	AxisTestReply reply;

	reply = request(fx, "GET", play, NULL, NULL);
	assert_status(&reply, 303, "no session");
	g_assert_true(g_str_has_prefix(axis_test_reply_header(&reply, "Location"), "/login"));
	assert_lacks(reply.body, "ABCD");
	axis_test_reply_clear(&reply);
	reply = request(fx, "HEAD", play, NULL, NULL);
	assert_status(&reply, 303, "HEAD without a session");
	axis_test_reply_clear(&reply);
	reply = request(fx, "GET", play, NULL, htmx);
	assert_status(&reply, 401, "an htmx request without a session");
	axis_test_reply_clear(&reply);

	reply = request(fx, "GET", play, fx->viewer, NULL);
	assert_status(&reply, 403, "not an administrator");
	g_assert_null(axis_test_reply_header(&reply, "Content-Range"));
	axis_test_reply_clear(&reply);
	{
		const gchar *const range[] = { "Range", "bytes=0-9", NULL };

		reply = request(fx, "GET", play, fx->viewer, range);
		assert_status(&reply, 403, "a range, not an administrator");
		axis_test_reply_clear(&reply);
	}

	/* A worker's token is no credential here. */
	reply = request(fx, "GET", play, NULL, worker);
	assert_status(&reply, 303, "a worker's token");
	axis_test_reply_clear(&reply);

	/* Making a link: an administrator's, with the CSRF token. */
	reply = post_as(fx, fx->admin, make, FALSE);
	assert_status(&reply, 403, "a link without the CSRF token");
	assert_lacks(reply.body, "/play/file/");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, make, TRUE);
	assert_status(&reply, 403, "a link, not an administrator");
	assert_lacks(reply.body, "/play/file/");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, NULL, make, TRUE);
	g_assert_cmpuint(reply.status, !=, 200);
	axis_test_reply_clear(&reply);

	/* The paths of the links are public; nothing else under them answers. */
	g_assert_true(axis_web_auth_is_public_path("/play/file/1.2.x"));
	g_assert_false(axis_web_auth_is_public_path("/play"));
	g_assert_false(axis_web_auth_is_public_path("/playx/file/1"));
	g_assert_false(axis_web_auth_is_public_path("/library/file/1/play"));
	g_assert_true(axis_web_auth_is_public_pattern("/play/file/:token"));
	g_assert_true(axis_web_auth_is_public_pattern("/play/trial/:token"));
	g_assert_false(axis_web_auth_is_public_pattern("/play/*"));
	g_assert_false(axis_web_auth_is_public_pattern("/play/:kind/:token"));
	/* The exemption is for exactly one segment after the kind. */
	g_assert_true(axis_web_auth_is_public_path("/play/trial/1.2.x"));
	g_assert_false(axis_web_auth_is_public_path("/play/file/"));
	g_assert_false(axis_web_auth_is_public_path("/play/trial/"));
	g_assert_false(axis_web_auth_is_public_path("/play/other/x"));
	g_assert_false(axis_web_auth_is_public_path("/play/file/a/b"));
	g_assert_false(axis_web_auth_is_public_path("/play/trial/a/"));
	{
		/* Other paths under the prefix get what any unknown path gets
		 * without a session: the login. */
		const gchar *const others[] = { "/play/other/x", "/play/file/a/b", "/play/file/", "/play/events", NULL };
		AxisTestReply unknown = request(fx, "GET", "/no/such/path", NULL, NULL);
		guint i;

		g_assert_cmpuint(unknown.status, ==, 303);
		for (i = 0; others[i] != NULL; i++) {
			reply = request(fx, "GET", others[i], NULL, NULL);
			assert_status(&reply, unknown.status, others[i]);
			g_assert_true(g_str_has_prefix(axis_test_reply_header(&reply, "Location"), "/login?next="));
			axis_test_reply_clear(&reply);
		}
		axis_test_reply_clear(&unknown);
	}
	assert_idle(fx);
}

/* ── A link for a media player ──────────────────────────────────── */

/* Scenarios: Making a link; Played without a cookie; Ended; Another file; A
 * changed signature; Another kind; Not made by this rule. */
static void
test_link(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *make = film_path(fx, "/play-link");
	g_autofree gchar *link = NULL;
	g_autofree gchar *flipped = NULL;
	g_autofree gchar *other_file = NULL;
	g_autofree gchar *as_trial = NULL;
	g_autofree gchar *far = NULL;
	g_autofree gchar *expected_prefix = NULL;
	gint64 now = g_get_real_time() / G_USEC_PER_SEC;
	AxisTestReply reply;
	gsize at;

	reply = post_as(fx, fx->admin, make, TRUE);
	assert_status(&reply, 200, "making a link");
	assert_contains(reply.body, "A link for a media player");
	assert_contains(reply.body, "(4 hours from now)");
	assert_contains(reply.body, "VLC");
	assert_contains(reply.body, "Restarting Axis ends every link made before.");
	expected_prefix = g_strdup_printf("http://127.0.0.1:%u/play/file/%" G_GINT64_FORMAT ".", fx->port, fx->film);
	assert_contains(reply.body, expected_prefix);
	link = link_from(reply.body, "file");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "audit: made a link for a media player to file*by=root*"),
		==, 1);

	/* Played without a cookie, with ranges and HEAD. */
	reply = request(fx, "GET", link, NULL, NULL);
	assert_status(&reply, 200, "the link");
	assert_body(fx, &reply, 0, FILE_BYTES - 1);
	g_assert_null(axis_test_reply_header(&reply, "Set-Cookie"));
	axis_test_reply_clear(&reply);
	{
		const gchar *const range[] = { "Range", "bytes=50-59", NULL };

		reply = request(fx, "GET", link, NULL, range);
		assert_status(&reply, 206, "a range through the link");
		assert_body(fx, &reply, 50, 59);
		axis_test_reply_clear(&reply);
	}
	reply = request(fx, "HEAD", link, NULL, NULL);
	assert_status(&reply, 200, "HEAD through the link");
	g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Length"), ==, "100000");
	axis_test_reply_clear(&reply);
	/* A session counts for nothing there, a viewer's included. */
	reply = request(fx, "GET", link, fx->viewer, NULL);
	assert_status(&reply, 200, "the link, with a viewer's session");
	axis_test_reply_clear(&reply);
	/* GET and HEAD only. */
	reply = axis_test_web_request(fx->session, fx->port, "POST", link, NULL, NULL, "a=b");
	g_assert_cmpuint(reply.status, !=, 200);
	axis_test_reply_clear(&reply);

	/* A changed byte of the signature. */
	flipped = g_strdup(link);
	at = strlen(flipped) - 5;
	flipped[at] = flipped[at] == 'A' ? 'B' : 'A';
	reply = request(fx, "GET", flipped, NULL, NULL);
	assert_status(&reply, 404, "a changed signature");
	axis_test_reply_clear(&reply);

	/* The same signature for another file. */
	{
		const gchar *rest = strchr(link + strlen("/play/file/"), '.');

		other_file = g_strdup_printf("/play/file/%" G_GINT64_FORMAT "%s", fx->film + 1, rest);
		reply = request(fx, "GET", other_file, NULL, NULL);
		assert_status(&reply, 404, "another file's identifier");
		axis_test_reply_clear(&reply);
	}
	/* The same text as a trial's link. */
	as_trial = g_strconcat("/play/trial/", link + strlen("/play/file/"), NULL);
	reply = request(fx, "GET", as_trial, NULL, NULL);
	assert_status(&reply, 404, "another kind");
	axis_test_reply_clear(&reply);

	/* A link ending further ahead than links are made for, signed rightly,
	 * was not made by this rule. */
	far = axis_web_preview_link_path(fx->preview, FALSE, fx->film, now + AXIS_WEB_PREVIEW_LINK_S + 3600);
	reply = request(fx, "GET", far, NULL, NULL);
	assert_status(&reply, 404, "too far ahead");
	axis_test_reply_clear(&reply);

	/* Ended. */
	axis_web_preview_set_time_offset(fx->preview, AXIS_WEB_PREVIEW_LINK_S + 60);
	reply = request(fx, "GET", link, NULL, NULL);
	assert_status(&reply, 410, "an ended link");
	assert_contains(reply.body, "This link has ended");
	axis_test_reply_clear(&reply);
	axis_web_preview_set_time_offset(fx->preview, 0);
	reply = request(fx, "GET", link, NULL, NULL);
	assert_status(&reply, 200, "the link again");
	axis_test_reply_clear(&reply);
	assert_idle(fx);
}

/* ── Answers at once are capped ─────────────────────────────────── */

static gchar *
big_film(Fixture *fx)
{
	g_autofree gchar *path = g_build_filename(fx->movies_dir, "Tidal Clockwork (2018).mkv", NULL);
	g_autofree gchar *bytes = g_strnfill(32 * 1024 * 1024, 'T');
	gint64 id;

	g_assert_true(g_file_set_contents(path, bytes, 32 * 1024 * 1024, NULL));
	axis_scan_result_free(axis_test_library_scan_expect(&fx->view, fx->movies, AXIS_SCAN_COMPLETE,
		AXIS_SCAN_REASON_NONE));
	id = axis_test_library_n(&fx->view, "SELECT id FROM library_file WHERE rel_path = 'Tidal Clockwork (2018).mkv'");
	return g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/play", id);
}

typedef struct
{
	AxisWebPreview *preview;
	guint           busy;
} BusyWait;

static gboolean
busy_is(gpointer data)
{
	BusyWait *wait = data;

	return axis_web_preview_get_n_busy(wait->preview) == wait->busy;
}

static void
wait_busy(
	Fixture *fx,
	guint    busy
){
	BusyWait wait = { fx->preview, busy };

	if (!axis_test_pump_until(busy_is, &wait, 10000))
		g_error("expected %u answers being sent, there are %u", busy, axis_web_preview_get_n_busy(fx->preview));
}

/* Scenarios: Over the cap; A place given back when a client goes away. */
static void
test_cap(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *big = big_film(fx);
	g_autofree gchar *play = film_path(fx, "/play");
	AxisTestStream *streams[MAX_STREAMS];
	AxisTestReply reply;
	guint i;

	/* Players that take a little and then nothing: each holds its place. */
	for (i = 0; i < MAX_STREAMS; i++) {
		streams[i] = axis_test_stream_open(fx->port, big, fx->admin, 4096);
		g_assert_true(axis_test_stream_wait_for(streams[i], "HTTP/1.1 200", 10000));
		axis_test_stream_set_paused(streams[i], TRUE);
	}
	wait_busy(fx, MAX_STREAMS);

	/* One more: refused, with when to try again. */
	reply = request(fx, "GET", play, fx->admin, NULL);
	assert_status(&reply, 503, "over the cap");
	g_assert_cmpstr(axis_test_reply_header(&reply, "Retry-After"), ==, "5");
	assert_contains(reply.body, "Too many files playing");
	axis_test_reply_clear(&reply);
	/* A link is held to the same cap. */
	{
		gint64 until = g_get_real_time() / G_USEC_PER_SEC + 600;
		g_autofree gchar *link = axis_web_preview_link_path(fx->preview, FALSE, fx->film, until);

		reply = request(fx, "GET", link, NULL, NULL);
		assert_status(&reply, 503, "a link over the cap");
		axis_test_reply_clear(&reply);
	}
	/* Not stalled yet: the places are still held. */
	axis_test_pump_for(300);
	g_assert_cmpuint(axis_web_preview_get_n_busy(fx->preview), ==, MAX_STREAMS);

	/* A player that goes away gives its place back, and nothing more is
	 * read for it. */
	axis_test_stream_free(streams[0]);
	streams[0] = NULL;
	wait_busy(fx, MAX_STREAMS - 1);
	reply = request(fx, "GET", play, fx->admin, NULL);
	assert_status(&reply, 200, "under the cap again");
	assert_body(fx, &reply, 0, FILE_BYTES - 1);
	axis_test_reply_clear(&reply);

	for (i = 1; i < MAX_STREAMS; i++)
		axis_test_stream_free(streams[i]);
	assert_idle(fx);
}

/* Scenario: A client that stops reading is cut off (the short stall). */
static void
test_stall(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *big = big_film(fx);
	g_autoptr(AxisTestStream) stream = axis_test_stream_open(fx->port, big, fx->admin, 4096);

	g_assert_true(axis_test_stream_wait_for(stream, "HTTP/1.1 200", 10000));
	axis_test_stream_set_paused(stream, TRUE);
	wait_busy(fx, 1);
	/* Its place comes back without the client doing anything. */
	wait_busy(fx, 0);
	axis_test_stream_set_paused(stream, FALSE);
	g_assert_true(axis_test_stream_wait_closed(stream, 10000));
}

/* ── A trial's file ─────────────────────────────────────────────── */

/* A trial of the film, done and kept, written into the records by hand,
 * with its file (the film's bytes reversed) in the work area.  Its id. */
static gint64
add_trial(
	Fixture  *fx,
	gchar   **trial_path
){
	g_autofree gchar *work = g_build_filename(fx->disk, ".axis-work", NULL);
	g_autofree gchar *name = NULL;
	g_autofree gchar *bytes = g_strdup(fx->content);
	g_autofree gchar *path = NULL;
	gint64 revision = axis_test_library_n(&fx->view, "SELECT current_revision_id FROM conversion_profile"
		" WHERE slug = 'space_saver'");
	struct stat st;
	gint64 id;

	g_assert_cmpint(revision, >, 0);
	g_strreverse(bytes);
	id = axis_test_library_n(&fx->view, "INSERT INTO conversion (file_id, volume_id, root_id, root_path, rel_path,"
		" new_rel_path, container, revision_id, outcome, state, requested_by, verdict, src_size, src_mtime_sec,"
		" src_mtime_nsec, src_ctime_sec, src_ctime_nsec, src_inode, src_nlink, output_size, step, trial_state,"
		" trial_remove_after, finished_at) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", %" G_GINT64_FORMAT
		", 'Movies', '%s', '%s', 'mkv', %" G_GINT64_FORMAT ", 'trial', 'done', 'root', 'safe', %d, 0, 0, 0, 0, 1, 1,"
		" %d, 'recorded', 'kept', now() + interval '14 days', now()) RETURNING id", fx->film, fx->volume, fx->movies,
		FILM, FILM, revision, FILE_BYTES, FILE_BYTES);
	name = g_strdup_printf("trial-%" G_GINT64_FORMAT ".mkv", id);
	if (g_mkdir(work, 0700) != 0)
		g_assert_true(g_file_test(work, G_FILE_TEST_IS_DIR));
	path = g_build_filename(work, name, NULL);
	g_assert_true(g_file_set_contents(path, bytes, FILE_BYTES, NULL));
	g_assert_cmpint(stat(path, &st), ==, 0);
	axis_test_library_n(&fx->view, "UPDATE conversion SET trial_name = '%s', output_inode = %" G_GINT64_FORMAT
		" WHERE id = %" G_GINT64_FORMAT " RETURNING 1", name, (gint64)st.st_ino, id);
	if (trial_path != NULL)
		*trial_path = g_steal_pointer(&path);
	return id;
}

/* Scenarios: A trial's file played; its link; what is never served of a
 * work area; a trial that is not kept. */
static void
test_trial(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;
	gint64 id = add_trial(fx, &path);
	g_autofree gchar *play = g_strdup_printf("/conversions/%" G_GINT64_FORMAT "/play", id);
	g_autofree gchar *make = g_strdup_printf("/conversions/%" G_GINT64_FORMAT "/play-link", id);
	g_autofree gchar *work = g_build_filename(fx->disk, ".axis-work", NULL);
	g_autofree gchar *reversed = g_strreverse(g_strdup(fx->content));
	g_autofree gchar *link = NULL;
	g_autofree gchar *aside = g_strconcat(path, ".aside", NULL);
	const gchar *const range[] = { "Range", "bytes=-10", NULL };
	AxisTestReply reply;

	reply = request(fx, "GET", play, fx->admin, NULL);
	assert_status(&reply, 200, "a trial's file");
	g_assert_cmpuint(reply.length, ==, FILE_BYTES);
	g_assert_true(memcmp(reply.body, reversed, FILE_BYTES) == 0);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Type"), ==, "video/x-matroska");
	axis_test_reply_clear(&reply);
	reply = request(fx, "GET", play, fx->admin, range);
	assert_status(&reply, 206, "a range of a trial's file");
	g_assert_true(memcmp(reply.body, reversed + FILE_BYTES - 10, 10) == 0);
	axis_test_reply_clear(&reply);
	reply = request(fx, "GET", play, fx->viewer, NULL);
	assert_status(&reply, 403, "a trial, not an administrator");
	axis_test_reply_clear(&reply);
	reply = request(fx, "GET", play, NULL, NULL);
	assert_status(&reply, 303, "a trial without a session");
	axis_test_reply_clear(&reply);

	/* Its link for a media player. */
	reply = post_as(fx, fx->admin, make, TRUE);
	assert_status(&reply, 200, "a link to a trial");
	assert_contains(reply.body, "Back to the conversion");
	link = link_from(reply.body, "trial");
	axis_test_reply_clear(&reply);
	reply = request(fx, "GET", link, NULL, NULL);
	assert_status(&reply, 200, "a trial's link");
	g_assert_true(memcmp(reply.body, reversed, FILE_BYTES) == 0);
	axis_test_reply_clear(&reply);
	/* As a file's link it names the film, not the trial: refused. */
	{
		g_autofree gchar *as_file = g_strconcat("/play/file/", link + strlen("/play/trial/"), NULL);

		reply = request(fx, "GET", as_file, NULL, NULL);
		assert_status(&reply, 404, "a trial's link as a file's");
		axis_test_reply_clear(&reply);
	}

	/* Another file under the trial's name: not the one kept. */
	g_assert_cmpint(g_rename(path, aside), ==, 0);
	g_assert_true(g_file_set_contents(path, "Other bytes", -1, NULL));
	reply = request(fx, "GET", play, fx->admin, NULL);
	assert_status(&reply, 404, "another file under the trial's name");
	assert_lacks(reply.body, "Other bytes");
	axis_test_reply_clear(&reply);
	/* A link under the trial's name. */
	g_assert_cmpint(g_unlink(path), ==, 0);
	g_assert_cmpint(symlink(aside, path), ==, 0);
	reply = request(fx, "GET", play, fx->admin, NULL);
	assert_status(&reply, 403, "a link under the trial's name");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(g_unlink(path), ==, 0);
	g_assert_cmpint(g_rename(aside, path), ==, 0);
	/* A work area anyone may write in is not the daemon's own. */
	g_assert_cmpint(g_chmod(work, 0777), ==, 0);
	reply = request(fx, "GET", play, fx->admin, NULL);
	assert_status(&reply, 403, "a work area anyone may write in");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(g_chmod(work, 0700), ==, 0);
	reply = request(fx, "GET", play, fx->admin, NULL);
	assert_status(&reply, 200, "the trial again");
	axis_test_reply_clear(&reply);

	/* Gone from the disk. */
	g_assert_cmpint(g_unlink(path), ==, 0);
	reply = request(fx, "GET", play, fx->admin, NULL);
	assert_status(&reply, 404, "a trial's file that is gone");
	assert_contains(reply.body, "work area any more.");
	axis_test_reply_clear(&reply);

	/* Removed, by the records: nothing is looked for on the disk. */
	axis_test_library_n(&fx->view, "UPDATE conversion SET trial_state = 'removed' WHERE id = %" G_GINT64_FORMAT
		" RETURNING 1", id);
	reply = request(fx, "GET", play, fx->admin, NULL);
	assert_status(&reply, 404, "a trial removed");
	assert_contains(reply.body, "This conversion has no trial file kept aside");
	axis_test_reply_clear(&reply);
	reply = request(fx, "GET", "/conversions/999999/play", fx->admin, NULL);
	assert_status(&reply, 404, "no such conversion");
	axis_test_reply_clear(&reply);
	assert_idle(fx);
}

/* Scenario: Links under the cap.  Answers through links take at most the
 * cap less two places, so that an administrator's player always has one,
 * and a link's answer ends with the link. */
static void
test_link_places(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *big = big_film(fx);
	gint64 id = g_ascii_strtoll(big + strlen("/library/file/"), NULL, 10);
	gint64 now = g_get_real_time() / G_USEC_PER_SEC;
	g_autofree gchar *link = axis_web_preview_link_path(fx->preview, FALSE, id, now + 60);
	g_autofree gchar *other = axis_web_preview_link_path(fx->preview, FALSE, id, now + 600);
	AxisTestStream *held;
	AxisTestStream *admin[2];
	AxisTestReply reply;

	/* With a cap of 3, a link may take 1 place. */
	held = axis_test_stream_open(fx->port, link, NULL, 4096);
	g_assert_true(axis_test_stream_wait_for(held, "HTTP/1.1 200", 10000));
	axis_test_stream_set_paused(held, TRUE);
	wait_busy(fx, 1);
	reply = request(fx, "GET", other, NULL, NULL);
	assert_status(&reply, 503, "a second answer through a link");
	g_assert_cmpstr(axis_test_reply_header(&reply, "Retry-After"), ==, "5");
	axis_test_reply_clear(&reply);
	/* An administrator's own player still has its places. */
	admin[0] = axis_test_stream_open(fx->port, big, fx->admin, 4096);
	g_assert_true(axis_test_stream_wait_for(admin[0], "HTTP/1.1 200", 10000));
	axis_test_stream_set_paused(admin[0], TRUE);
	admin[1] = axis_test_stream_open(fx->port, big, fx->admin, 4096);
	g_assert_true(axis_test_stream_wait_for(admin[1], "HTTP/1.1 200", 10000));
	axis_test_stream_set_paused(admin[1], TRUE);
	wait_busy(fx, 3);
	axis_test_stream_free(admin[0]);
	axis_test_stream_free(admin[1]);
	wait_busy(fx, 1);

	/* The link ends while its player is still reading: the answer ends. */
	axis_web_preview_set_time_offset(fx->preview, 2 * 3600);
	wait_busy(fx, 0);
	axis_test_stream_set_paused(held, FALSE);
	g_assert_true(axis_test_stream_wait_closed(held, 10000));
	axis_test_stream_free(held);
	axis_web_preview_set_time_offset(fx->preview, 0);

	/* The place is the link's no more: the next link is served. */
	reply = request(fx, "GET", other, NULL, NULL);
	assert_status(&reply, 200, "a link, the place given back");
	axis_test_reply_clear(&reply);
	assert_idle(fx);
}

/* Scenario: A link's address stays out of the log.  The open fails (the
 * file cannot be read), and the answer is a 500 that the log describes
 * without the request's path, which for a link is the link. */
static void
test_link_not_logged(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *link = axis_web_preview_link_path(fx->preview, FALSE, fx->film,
		g_get_real_time() / G_USEC_PER_SEC + 600);
	g_autofree gchar *path = g_build_filename(fx->movies_dir, FILM, NULL);
	g_autofree gchar *pattern = g_strdup_printf("*%s*", strrchr(link, '.') + 1);
	g_autofree gchar *named = g_strdup_printf("*file %" G_GINT64_FORMAT " could not be played*", fx->film);
	AxisTestReply reply;

	if (geteuid() == 0) {
		g_test_skip("root reads any file");
		return;
	}
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*could not be played*");
	g_assert_cmpint(chmod(path, 0), ==, 0);
	reply = request(fx, "GET", link, NULL, NULL);
	g_assert_cmpint(chmod(path, 0644), ==, 0);
	assert_status(&reply, 500, "a file that cannot be opened");
	assert_lacks(reply.body, strrchr(link, '.') + 1);
	axis_test_reply_clear(&reply);
	/* Said once, naming the kind and the number, at a level that shows. */
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, named), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, pattern), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, pattern), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_INFO, pattern), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_DEBUG, pattern), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "*internal error answering*"), ==, 0);
	assert_idle(fx);
}

/* Scenario: Nobody at the request portal's addresses plays through a
 * link. */
static void
test_link_barred(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *link = axis_web_preview_link_path(fx->preview, FALSE, fx->film,
		g_get_real_time() / G_USEC_PER_SEC + 600);
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;

	g_assert_true(axis_web_auth_set_portal_peers(fx->auth, "127.0.0.0/30", &error));
	g_assert_no_error(error);
	reply = request(fx, "GET", link, NULL, NULL);
	assert_status(&reply, 404, "a link, from a portal's address");
	g_assert_cmpuint(reply.length, <, 5000);
	g_assert_true(memcmp(reply.body, fx->content, MIN(reply.length, 64)) != 0);
	axis_test_reply_clear(&reply);
	/* Where the portal's address is only forwarded. */
	{
		const gchar *const forwarded[] = { "X-Forwarded-For", "127.0.0.1", NULL };

		reply = request(fx, "GET", link, NULL, forwarded);
		assert_status(&reply, 404, "a link, forwarded for a portal's address");
		axis_test_reply_clear(&reply);
	}
	g_assert_true(axis_web_auth_set_portal_peers(fx->auth, "", &error));
	g_assert_no_error(error);
	reply = request(fx, "GET", link, NULL, NULL);
	assert_status(&reply, 200, "the link, no portal's address");
	assert_body(fx, &reply, 0, FILE_BYTES - 1);
	axis_test_reply_clear(&reply);
	assert_idle(fx);
}

/* Scenario: A link is made only for a file or a kept trial that is
 * there. */
static void
test_link_for_nothing(Fixture *fx, gconstpointer data)
{
	gint64 trial = add_trial(fx, NULL);
	g_autofree gchar *kept = g_strdup_printf("/conversions/%" G_GINT64_FORMAT "/play-link", trial);
	AxisTestReply reply;

	reply = post_as(fx, fx->admin, "/library/file/987654/play-link", TRUE);
	assert_status(&reply, 404, "a link to a file that does not exist");
	assert_lacks(reply.body, "/play/file/");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/conversions/987654/play-link", TRUE);
	assert_status(&reply, 404, "a link to a conversion that does not exist");
	assert_lacks(reply.body, "/play/trial/");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "audit: made a link for a media player*"), ==, 0);

	/* The kept trial is there; once removed it is not. */
	reply = post_as(fx, fx->admin, kept, TRUE);
	assert_status(&reply, 200, "a link to a kept trial");
	axis_test_reply_clear(&reply);
	axis_test_library_n(&fx->view, "UPDATE conversion SET trial_state = 'removed' WHERE id = %" G_GINT64_FORMAT
		" RETURNING 1", trial);
	reply = post_as(fx, fx->admin, kept, TRUE);
	assert_status(&reply, 404, "a link to a removed trial");
	assert_lacks(reply.body, "/play/trial/");
	axis_test_reply_clear(&reply);
	assert_idle(fx);
}

/* ── The Play cards ─────────────────────────────────────────────── */

/* A clip installed as @name in the movies folder, scanned and probed: its
 * id. */
static gint64
add_clip(
	Fixture     *fx,
	const gchar *clip,
	const gchar *name
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *source = axis_test_media_path(clip);
	g_autofree gchar *path = g_build_filename(fx->movies_dir, name, NULL);
	g_autofree gchar *bytes = NULL;
	AxisProbeOutcome outcome = AXIS_PROBE_OUTCOME_NOTHING;
	gsize length = 0;
	gint64 id;

	g_assert_true(g_file_get_contents(source, &bytes, &length, NULL));
	g_assert_true(g_file_set_contents(path, bytes, (gssize)length, NULL));
	axis_scan_result_free(axis_test_library_scan_expect(&fx->view, fx->movies, AXIS_SCAN_COMPLETE,
		AXIS_SCAN_REASON_NONE));
	id = axis_test_library_n(&fx->view, "SELECT id FROM library_file WHERE rel_path = '%s'", name);
	g_assert_true(axis_probe_file(fx->probe, id, NULL, &outcome, &error));
	g_assert_no_error(error);
	return id;
}

static AxisTestReply
file_page(
	Fixture     *fx,
	const gchar *cookie,
	gint64       id
){
	g_autofree gchar *path = g_strdup_printf("/library/file/%" G_GINT64_FORMAT, id);
	AxisTestReply reply = request(fx, "GET", path, cookie, NULL);

	assert_status(&reply, 200, path);
	return reply;
}

/* Scenarios: The file page's player; What a browser cannot play; An audio
 * file; Not for a viewer. */
static void
test_file_card(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *src = NULL;
	AxisTestReply reply;
	gint64 hevc;
	gint64 h264;
	gint64 song;

	if (!axis_test_media_available()) {
		g_test_skip("ffmpeg and ffprobe are not installed");
		return;
	}
	hevc = add_clip(fx, "hdr10.mkv", "Paper Kiln (2011).mkv");
	h264 = add_clip(fx, "short.mp4", "Tin Compass (2021).mp4");
	song = add_clip(fx, "tone.mp3", "01 Quarry Bells.mp3");

	reply = file_page(fx, fx->admin, hevc);
	src = g_strdup_printf("src=\"/library/file/%" G_GINT64_FORMAT "/play\"", hevc);
	assert_contains(reply.body, "id=\"file-play\"");
	assert_contains(reply.body, "<video");
	assert_contains(reply.body, src);
	assert_contains(reply.body, "controls=\"controls\"");
	assert_contains(reply.body, "preload=\"metadata\"");
	assert_contains(reply.body, "Most browsers cannot play HEVC in Matroska. Use a link for a media player");
	assert_contains(reply.body, "whether it plays depends on this browser");
	assert_contains(reply.body, "Make a link for a media player");
	assert_contains(reply.body, "works for 4 hours");
	assert_lacks(reply.body, "<script>");
	assert_lacks(reply.body, "style=\"");
	g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Security-Policy"), ==, AXIS_WEB_CSP);
	axis_test_reply_clear(&reply);

	/* H.264 in MP4: nothing to warn of. */
	reply = file_page(fx, fx->admin, h264);
	assert_contains(reply.body, "<video");
	assert_lacks(reply.body, "rowsers cannot");
	axis_test_reply_clear(&reply);

	/* Sound only: an audio player. */
	reply = file_page(fx, fx->admin, song);
	assert_contains(reply.body, "<audio");
	assert_lacks(reply.body, "<video");
	axis_test_reply_clear(&reply);

	/* A viewer sees no player. */
	reply = file_page(fx, fx->viewer, hevc);
	assert_lacks(reply.body, "file-play");
	assert_lacks(reply.body, "<video");
	axis_test_reply_clear(&reply);
}

/* Scenarios: A conversion's page compares the two; The list of
 * conversions points at it. */
static void
test_trial_card(Fixture *fx, gconstpointer data)
{
	gint64 id = add_trial(fx, NULL);
	g_autofree gchar *page = g_strdup_printf("/conversions/%" G_GINT64_FORMAT, id);
	g_autofree gchar *original = g_strdup_printf("src=\"/library/file/%" G_GINT64_FORMAT "/play\"", fx->film);
	g_autofree gchar *trial = g_strdup_printf("src=\"/conversions/%" G_GINT64_FORMAT "/play\"", id);
	g_autofree gchar *play_it = g_strdup_printf("/conversions/%" G_GINT64_FORMAT "#conversion-play", id);
	AxisTestReply reply;

	reply = request(fx, "GET", page, fx->admin, NULL);
	assert_status(&reply, 200, "a conversion's page");
	assert_contains(reply.body, "id=\"conversion-play\"");
	assert_contains(reply.body, "Play the original and the trial");
	assert_contains(reply.body, "The original");
	assert_contains(reply.body, "converted file</p>");
	assert_contains(reply.body, original);
	assert_contains(reply.body, trial);
	/* The profile's HEVC in Matroska. */
	assert_contains(reply.body, "Most browsers cannot play HEVC in Matroska");
	axis_test_reply_clear(&reply);

	reply = request(fx, "GET", "/conversions", fx->admin, NULL);
	assert_status(&reply, 200, "the conversions");
	assert_contains(reply.body, play_it);
	assert_contains(reply.body, "play it");
	axis_test_reply_clear(&reply);

	/* Removed: no card, no link. */
	axis_test_library_n(&fx->view, "UPDATE conversion SET trial_state = 'removed' WHERE id = %" G_GINT64_FORMAT
		" RETURNING 1", id);
	reply = request(fx, "GET", page, fx->admin, NULL);
	assert_status(&reply, 200, "a removed trial's page");
	assert_lacks(reply.body, "conversion-play");
	axis_test_reply_clear(&reply);
	reply = request(fx, "GET", "/conversions", fx->admin, NULL);
	assert_lacks(reply.body, play_it);
	axis_test_reply_clear(&reply);
}

/* Every header of @reply but those that change from answer to answer
 * (Date, ETag, Last-Modified), as "name: value" lines in order. */
static gchar *
headers_of(AxisTestReply *reply)
{
	GString *out = g_string_new("");
	SoupMessageHeadersIter iter;
	const gchar *name;
	const gchar *value;

	soup_message_headers_iter_init(&iter, soup_message_get_response_headers(reply->message));
	while (soup_message_headers_iter_next(&iter, &name, &value)) {
		if (g_ascii_strcasecmp(name, "Date") == 0 || g_ascii_strcasecmp(name, "ETag") == 0 ||
		    g_ascii_strcasecmp(name, "Last-Modified") == 0)
			continue;
		g_string_append_printf(out, "%s: %s\n", name, value);
	}
	return g_string_free(out, FALSE);
}

/*
 * /web/preview/unchanged (design.md, section 6d, "Download"): a film's and
 * an episode's preview carry the headers they carried before the books'
 * Download shared the handler: one policy, the page's own, and no
 * Content-Disposition; for a GET, a range and a HEAD.
 */
static void
test_unchanged(Fixture *fx, gconstpointer data)
{
	static const gchar *const range[] = { "Range", "bytes=0-9", NULL };
	g_autofree gchar *path = NULL;
	g_autofree gchar *episode_play = NULL;
	g_autofree gchar *film_play = film_path(fx, "/play");
	gint64 series;
	gint64 episode;
	const gchar *plays[2];
	guint i;

	series = axis_test_library_add_root(&fx->view, fx->volume, fx->disk, "Series", AXIS_MEDIA_TV);
	path = g_build_filename(fx->disk, "Series", "Brass Harbour", "Season 01", NULL);
	axis_test_storage_mkdir(path);
	g_free(path);
	path = g_build_filename(fx->disk, "Series", "Brass Harbour", "Season 01", "Brass Harbour - S01E01.mkv", NULL);
	g_assert_true(g_file_set_contents(path, fx->content, FILE_BYTES, NULL));
	axis_scan_result_free(axis_test_library_scan_expect(&fx->view, series, AXIS_SCAN_COMPLETE, AXIS_SCAN_REASON_NONE));
	episode = axis_test_library_n(&fx->view, "SELECT id FROM library_file WHERE rel_path LIKE '%%S01E01.mkv'");
	episode_play = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/play", episode);
	plays[0] = film_play;
	plays[1] = episode_play;

	for (i = 0; i < G_N_ELEMENTS(plays); i++) {
		static const gchar whole[] = "Content-Security-Policy: " AXIS_WEB_CSP "\nX-Content-Type-Options: nosniff\n"
			"X-Frame-Options: DENY\nReferrer-Policy: same-origin\nCache-Control: no-store\n"
			"Content-Type: video/x-matroska\nAccept-Ranges: bytes\n";
		AxisTestReply reply;
		g_autofree gchar *got = NULL;
		g_autofree gchar *expected = NULL;

		reply = request(fx, "GET", plays[i], fx->admin, NULL);
		assert_status(&reply, 200, "the whole file");
		got = headers_of(&reply);
		expected = g_strconcat(whole, "Content-Length: 100000\n", NULL);
		g_assert_cmpstr(got, ==, expected);
		axis_test_reply_clear(&reply);
		g_clear_pointer(&got, g_free);
		g_clear_pointer(&expected, g_free);

		reply = request(fx, "GET", plays[i], fx->admin, range);
		assert_status(&reply, 206, "a range");
		got = headers_of(&reply);
		expected = g_strconcat("Content-Range: bytes 0-9/100000\n", whole, "Content-Length: 10\n", NULL);
		g_assert_cmpstr(got, ==, expected);
		axis_test_reply_clear(&reply);
		g_clear_pointer(&got, g_free);
		g_clear_pointer(&expected, g_free);

		reply = request(fx, "HEAD", plays[i], fx->admin, NULL);
		assert_status(&reply, 200, "HEAD");
		got = headers_of(&reply);
		expected = g_strconcat(whole, "Content-Length: 100000\n", NULL);
		g_assert_cmpstr(got, ==, expected);
		axis_test_reply_clear(&reply);
	}
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

#define ADD(path, data, func) AXIS_TEST_ADD_DB_CASE(path, Fixture, data, func)
	ADD("/web/preview/ranges", NULL, test_ranges);
	ADD("/web/preview/empty-file", NULL, test_empty_file);
	ADD("/web/preview/gone", NULL, test_gone);
	ADD("/web/preview/path-safety", NULL, test_path_safety);
	ADD("/web/preview/who", NULL, test_who);
	ADD("/web/preview/link", NULL, test_link);
	ADD("/web/preview/cap", NULL, test_cap);
	ADD("/web/preview/stall", STALL_SHORT, test_stall);
	ADD("/web/preview/trial", NULL, test_trial);
	ADD("/web/preview/link-places", NULL, test_link_places);
	ADD("/web/preview/link-not-logged", NULL, test_link_not_logged);
	ADD("/web/preview/link-barred", NULL, test_link_barred);
	ADD("/web/preview/link-for-nothing", NULL, test_link_for_nothing);
	ADD("/web/preview/file-card", NULL, test_file_card);
	ADD("/web/preview/trial-card", NULL, test_trial_card);
	ADD("/web/preview/unchanged", NULL, test_unchanged);
#undef ADD

	return g_test_run();
}
