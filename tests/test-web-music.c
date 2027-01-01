/*
 * test-web-music.c - the Music module (add-music-module, stage 1a) with the
 * real shell on an ephemeral loopback port, a stand-in MusicBrainz on
 * loopback (tests/axis-test-musicbrainz.h), the Movies, TV and Books modules
 * beside, a real database and a real volume
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios: (music) A fresh installation; Switched off with albums;
 * The choices; Added from a search; Twice; A chosen release; The list; No
 * later albums by themselves; Added whole; Switched off; Not out yet;
 * (metadata) An album's page; Without a contact; (web-shell) Four media
 * types; A checklist item; An album's actions.  And the pages as a viewer
 * sees them, removing an album from its confirmation page, and the notice
 * of answers that cannot be read; (stage 1b) the Format profiles page
 * changing a profile's wait and words.  Every album, artist and id is made
 * up.
 *
 * With AXIS_TEST_MUSIC_PAGES set to a directory, the pages are also saved
 * there, for looking at in a browser.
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
#include <unistd.h>
#include <utime.h>

#include "axis-test-browse.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-jobs.h"
#include "axis-test-library.h"
#include "axis-test-musicbrainz.h"
#include "axis-test-slskd.h"
#include "axis-test-storage.h"
#include "axis-test-web.h"
#include "compat/axis-compat.h"
#include "core/axis-data-dir.h"
#include "core/axis-error.h"
#include "core/axis-module-state.h"
#include "download/axis-download.h"
#include "download/axis-download-slskd.h"
#include "indexer/axis-indexer.h"
#include "jobs/axis-job-queue.h"
#include "jobs/axis-job-registry.h"
#include "meta/axis-meta.h"
#include "import/axis-import.h"
#include "modules/books/axis-books.h"
#include "modules/movies/axis-movies.h"
#include "modules/music/axis-music.h"
#include "modules/music/axis-music-move.h"
#include "modules/music/axis-music-soulseek.h"
#include "modules/tv/axis-tv.h"
#include "quality/axis-quality-store.h"
#include "web/axis-session-store.h"
#include "web/axis-web.h"
#include "web/axis-web-attention-reason.h"
#include "web/axis-web-auth.h"
#include "web/axis-web-downloads.h"
#include "web/axis-web-imports.h"
#include "web/axis-web-indexers.h"
#include "web/axis-web-library.h"
#include "web/axis-web-meta.h"
#include "web/axis-web-preview.h"
#include "web/axis-web-probe.h"
#include "probe/axis-probe.h"
#include "web/axis-web-quality.h"
#include "web/axis-web-ready.h"
#include "web/axis-web-settings.h"
#include "web/axis-web-storage.h"

/* The data of a case that has the player's parts: the probe, the file
 * handler (web/axis-web-preview.h) and the module that serves a file. */
#define WITH_PLAYER GINT_TO_POINTER(1)

/* The data of a case that has the import layer and its pages (the
 * Duplicates page among them), the music module's import set. */
#define WITH_IMPORTS GINT_TO_POINTER(2)

/* The data of a case that has the library folders' pages (a folder's page
 * and its Kind of folder card). */
#define WITH_LIBRARY GINT_TO_POINTER(3)

/* The data of a case that has the settings of the media servers. */
#define WITH_NAVIDROME GINT_TO_POINTER(4)

typedef struct
{
	AxisTestLibrary     *t;
	AxisProbe           *probe;
	AxisWebPreview      *preview;
	AxisWebProbe        *probe_ui;
	AxisWebLibrary      *library_ui;
	AxisImport          *import;
	AxisWebImports      *imports_ui;
	gchar               *disk;
	gint64               volume_id;
	AxisDataDir         *data;
	AxisSettings        *settings;
	AxisWebSettings     *web_settings;
	AxisTestMusicBrainz *mb;
	AxisMeta            *meta;
	AxisWebMeta         *meta_ui;
	AxisIndexers        *indexers;
	AxisWebIndexers     *indexers_ui;
	AxisDownloads       *downloads;
	AxisWebDownloads    *downloads_ui;
	AxisQualityStore    *quality;
	AxisWebQuality      *quality_ui;
	AxisMovies          *movies;
	AxisTv              *tv;
	AxisBooks           *books;
	AxisMusic           *music;
	AxisWebReady        *ready_ui;
	AxisWebStorage      *storage_ui;
	AxisModuleRegistry  *registry;
	AxisJobQueue        *jobs;	/* (nullable) the module's job, once started */
	HtmxServer          *server;
	AxisWebAuth         *auth;
	AxisWeb             *web;
	SoupSession         *session;
	guint16              port;
	gchar               *admin;
	gchar               *viewer;
} Fixture;

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	AxisMetaTuning meta_tuning;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	axis_session_store_set_idle_seconds(30 * 24 * 3600);
	fx->t = axis_test_library_new(16);
	if (fx->t == NULL)
		return;
	fx->disk = axis_test_library_disk(fx->t, "disk1");
	fx->volume_id = axis_test_library_add_volume(fx->t, fx->disk, "Disk one");
	(void)axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "films", AXIS_MEDIA_MOVIES);
	(void)axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "series", AXIS_MEDIA_TV);
	path = g_build_filename(fx->t->dir, "data", NULL);
	fx->data = axis_data_dir_open(path, &error);
	g_assert_no_error(error);

	fx->settings = axis_settings_new();
	fx->web_settings = axis_web_settings_new(fx->settings, fx->t->pool);
	fx->meta = axis_meta_new(fx->t->pool, fx->settings, fx->data, &error);
	g_assert_no_error(error);
	fx->mb = axis_test_musicbrainz_new();
	g_assert_true(axis_meta_add_provider(fx->meta, &fx->mb->info, &error));
	memset(&meta_tuning, 0, sizeof(meta_tuning));
	meta_tuning.request_timeout_ms = 3000;
	meta_tuning.background_ms = 8000;
	axis_meta_set_tuning(fx->meta, &meta_tuning);
	fx->meta_ui = axis_web_meta_new(fx->meta);
	fx->indexers = axis_indexers_new(fx->t->pool, fx->settings);
	fx->indexers_ui = axis_web_indexers_new(fx->indexers);
	fx->downloads = axis_downloads_new(fx->t->pool, fx->t->storage, fx->settings);
	fx->downloads_ui = axis_web_downloads_new(fx->downloads, fx->t->storage, NULL);
	fx->quality = axis_quality_store_new(fx->t->pool, fx->settings);
	fx->quality_ui = axis_web_quality_new(fx->quality);
	fx->movies = axis_movies_new(fx->t->pool, fx->settings, fx->meta, fx->indexers, fx->downloads, fx->t->storage,
		fx->quality);
	fx->tv = axis_tv_new(fx->t->pool, fx->settings, fx->meta, fx->indexers, fx->downloads, fx->t->storage,
		fx->quality);
	fx->books = axis_books_new(fx->t->pool, fx->settings, fx->meta, NULL, NULL, fx->t->storage);
	fx->music = axis_music_new(fx->t->pool, fx->settings, fx->meta, fx->indexers, fx->downloads, fx->t->storage);
	fx->ready_ui = axis_web_ready_new(fx->meta, fx->indexers, fx->downloads, fx->t->storage);
	fx->storage_ui = axis_web_storage_new(fx->t->storage, NULL);
	if (data == WITH_PLAYER) {
		AxisWebPreviewOptions options;

		fx->probe = axis_probe_new(fx->t->pool, fx->t->storage, NULL);
		memset(&options, 0, sizeof(options));
		options.chunk_bytes = 16 * 1024;
		fx->preview = axis_web_preview_new(fx->t->storage, fx->probe, NULL, &options);
		fx->library_ui = axis_web_library_new(fx->t->library, fx->t->storage);
		fx->probe_ui = axis_web_probe_new(fx->probe, fx->t->storage);
		axis_web_probe_set_preview(fx->probe_ui, fx->preview);
		axis_music_set_preview(fx->music, fx->preview);
	}
	if (data == WITH_LIBRARY)
		fx->library_ui = axis_web_library_new(fx->t->library, fx->t->storage);
	if (data == WITH_IMPORTS) {
		fx->probe = axis_probe_new(fx->t->pool, fx->t->storage, NULL);
		fx->import = axis_import_new(fx->t->pool, fx->settings, fx->t->storage, fx->downloads, fx->probe);
		axis_music_set_import(fx->music, fx->import);
		fx->imports_ui = axis_web_imports_new(fx->import, fx->settings);
	}

	fx->registry = axis_module_registry_new();
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_settings_get_module(), fx->web_settings,
		&error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_meta_get_module(fx->meta_ui), fx->meta_ui,
		&error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_downloads_get_module(), fx->downloads_ui,
		&error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_indexers_get_module(), fx->indexers_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_quality_get_module(), fx->quality_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_movies_get_module(), fx->movies, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_tv_get_module(), fx->tv, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_books_get_module(), fx->books, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_music_get_module(), fx->music, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_ready_get_module(), fx->ready_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_storage_get_module(), fx->storage_ui, &error));
	if (fx->library_ui != NULL)
		g_assert_true(axis_module_registry_register(fx->registry, axis_web_library_get_module(), fx->library_ui,
			&error));
	if (fx->probe_ui != NULL)
		g_assert_true(axis_module_registry_register(fx->registry, axis_web_probe_get_module(), fx->probe_ui, &error));
	if (fx->imports_ui != NULL)
		g_assert_true(axis_module_registry_register(fx->registry, axis_web_imports_get_module(), fx->imports_ui,
			&error));
	g_assert_no_error(error);
	g_assert_true(axis_settings_add_modules(fx->settings, fx->registry, &error));
	if (data == WITH_NAVIDROME)
		g_assert_true(axis_settings_add_table(fx->settings, "compat", axis_compat_get_setting_table(), &error));
	g_assert_true(axis_settings_load(fx->settings, fx->t->pool, &error));
	g_assert_true(axis_module_state_load(fx->registry, fx->t->pool, &error));
	g_assert_no_error(error);
	axis_web_settings_sync(fx->web_settings);

	fx->server = htmx_server_new();
	g_assert_true(htmx_server_listen_on(fx->server, "127.0.0.1", 0, &error));
	fx->auth = axis_web_auth_new(NULL, "", AXIS_SECURE_COOKIES_AUTO, &error);
	g_assert_no_error(error);
	fx->web = axis_web_new(fx->server, fx->registry, fx->auth);
	g_assert_true(htmx_server_start(fx->server, &error));
	g_assert_true(axis_module_registry_start_all(fx->registry, &error));
	g_assert_no_error(error);
	fx->admin = axis_web_auth_open_test_session(fx->auth, "root", AXIS_USER_ROLE_ADMIN);
	fx->viewer = axis_web_auth_open_test_session(fx->auth, "viewer", AXIS_USER_ROLE_USER);
	fx->port = axis_test_web_port(fx->server);
	fx->session = soup_session_new_with_options("timeout", 30, "idle-timeout", 30, NULL);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	if (fx->t == NULL) {
		axis_test_log_reset();
		return;
	}
	g_object_unref(fx->session);
	htmx_server_stop(fx->server);
	if (fx->preview != NULL)
		axis_web_preview_stop(fx->preview);
	axis_web_stop(fx->web);
	if (fx->probe_ui != NULL)
		axis_web_probe_stop(fx->probe_ui);
	if (fx->library_ui != NULL)
		axis_web_library_stop(fx->library_ui);
	axis_web_storage_stop(fx->storage_ui);
	if (fx->imports_ui != NULL)
		axis_web_imports_stop(fx->imports_ui);
	axis_music_stop(fx->music);
	if (fx->jobs != NULL) {
		axis_job_queue_stop(fx->jobs, 10000);
		g_assert_true(axis_job_queue_wait_threads(fx->jobs, AXIS_TEST_WAIT_MS));
		g_clear_object(&fx->jobs);
	}
	axis_books_stop(fx->books);
	axis_tv_stop(fx->tv);
	axis_movies_stop(fx->movies);
	axis_web_meta_stop(fx->meta_ui);
	axis_web_downloads_stop(fx->downloads_ui);
	axis_web_indexers_stop(fx->indexers_ui);
	axis_web_quality_stop(fx->quality_ui);
	axis_module_registry_stop_all(fx->registry);
	axis_web_settings_stop(fx->web_settings);
	axis_downloads_stop(fx->downloads);
	axis_indexers_stop(fx->indexers);
	axis_meta_stop(fx->meta);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_web_free(fx->web);
	axis_web_storage_free(fx->storage_ui);
	axis_web_auth_free(fx->auth);
	g_object_unref(fx->server);
	axis_module_registry_free(fx->registry);
	axis_web_ready_free(fx->ready_ui);
	axis_music_unref(fx->music);
	if (fx->imports_ui != NULL)
		axis_web_imports_free(fx->imports_ui);
	g_clear_pointer(&fx->import, axis_import_unref);
	if (fx->probe_ui != NULL)
		axis_web_probe_free(fx->probe_ui);
	if (fx->library_ui != NULL)
		axis_web_library_free(fx->library_ui);
	g_clear_pointer(&fx->preview, axis_web_preview_unref);
	g_clear_pointer(&fx->probe, axis_probe_unref);
	axis_books_unref(fx->books);
	axis_tv_unref(fx->tv);
	axis_movies_unref(fx->movies);
	axis_web_quality_free(fx->quality_ui);
	axis_quality_store_unref(fx->quality);
	axis_web_downloads_free(fx->downloads_ui);
	axis_downloads_unref(fx->downloads);
	axis_web_indexers_free(fx->indexers_ui);
	axis_indexers_unref(fx->indexers);
	axis_web_meta_free(fx->meta_ui);
	axis_meta_unref(fx->meta);
	axis_web_settings_free(fx->web_settings);
	axis_test_musicbrainz_free(fx->mb);
	axis_settings_unref(fx->settings);
	axis_data_dir_unref(fx->data);
	g_free(fx->disk);
	g_free(fx->admin);
	g_free(fx->viewer);
	axis_test_library_free(fx->t);
	axis_test_log_reset();
}

AXIS_TEST_DB_CASES(Fixture, fx->t != NULL)

/* ── Helpers ────────────────────────────────────────────────────── */

static AxisTestReply
get_as(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *path
){
	return axis_test_web_request(fx->session, fx->port, "GET", path, cookie, NULL, NULL);
}

/* A form posted from a page the user has open: its CSRF token from there. */
static AxisTestReply
post_as(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *token_from,
	const gchar *path,
	const gchar *form
){
	g_autofree gchar *token = NULL;
	g_autofree gchar *escaped = NULL;
	g_autofree gchar *body = NULL;

	if (token_from != NULL) {
		AxisTestReply opened = get_as(fx, cookie, token_from);

		token = axis_test_web_csrf_token(opened.body);
		axis_test_reply_clear(&opened);
	}
	escaped = token != NULL ? g_uri_escape_string(token, NULL, TRUE) : g_strdup("");
	body = g_strdup_printf("_csrf=%s%s%s", escaped, form != NULL && form[0] != '\0' ? "&" : "",
		form != NULL ? form : "");
	return axis_test_web_request(fx->session, fx->port, "POST", path, cookie, NULL, body);
}

static void
assert_contains(
	const gchar *haystack,
	const gchar *needle
){
	g_autofree gchar *plain = haystack != NULL ? axis_test_web_unbroken(haystack) : NULL;

	if (plain == NULL || strstr(plain, needle) == NULL)
		g_error("expected to find '%s' in:\n%s\n(expected to find '%s')", needle, haystack != NULL ? haystack : "(null)",
			needle);
}

static void
assert_lacks(
	const gchar *haystack,
	const gchar *needle
){
	if (haystack != NULL && strstr(haystack, needle) != NULL)
		g_error("did not expect '%s' in:\n%s\n(did not expect '%s')", needle, haystack, needle);
}

static void
assert_csp_clean(const gchar *body)
{
	g_autoptr(GRegex) inline_script = g_regex_new("<script(?![^>]*\\ssrc=)", 0, 0, NULL);
	g_autoptr(GRegex) handler = g_regex_new("<[a-zA-Z][^>]*\\son[a-z]+=", 0, 0, NULL);

	assert_lacks(body, "style=\"");
	assert_lacks(body, "<style");
	g_assert_false(g_regex_match(inline_script, body, 0, NULL));
	g_assert_false(g_regex_match(handler, body, 0, NULL));
	assert_lacks(body, "javascript:");
}

/* No form of the page posts to Music. */
static void
assert_no_action(const gchar *body)
{
	g_autoptr(GRegex) post = g_regex_new("<form[^>]*action=\"/music", 0, 0, NULL);

	g_assert_false(g_regex_match(post, body, 0, NULL));
}

static void
save_page(
	const gchar *name,
	const gchar *body
){
	const gchar *dir = g_getenv("AXIS_TEST_MUSIC_PAGES");
	g_autofree gchar *path = NULL;

	if (dir == NULL || dir[0] == '\0')
		return;
	path = g_build_filename(dir, name, NULL);
	g_assert_true(g_file_set_contents(path, body, -1, NULL));
}

static gint64
query_int(
	Fixture     *fx,
	const gchar *sql
){
	g_autofree gchar *text = axis_test_db_query(fx->t->db, sql);

	return text != NULL ? g_ascii_strtoll(text, NULL, 10) : -1;
}

static void
switch_music(
	Fixture  *fx,
	gboolean  on
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_MUSIC_MODULE_ID, on, &error));
	g_assert_no_error(error);
}

/* The stored album of the release group @mbid: its title id, 0 for none. */
static gint64
title_of(
	Fixture     *fx,
	const gchar *mbid
){
	g_autofree gchar *sql = g_strdup_printf("SELECT coalesce((SELECT id FROM meta_title WHERE kind = 'album'"
		" AND provider_id = '%s'), 0)", mbid);

	return query_int(fx, sql);
}

/* The store id of the release @mbid. */
static gint64
release_of(
	Fixture     *fx,
	const gchar *mbid
){
	g_autofree gchar *sql = g_strdup_printf("SELECT coalesce((SELECT id FROM meta_music_release WHERE mbid = '%s'), 0)",
		mbid);

	return query_int(fx, sql);
}

/* The module's job (an album's releases) run from now on: a queue of
 * Music's kinds alone. */
static void
start_jobs(Fixture *fx)
{
	g_autoptr(AxisJobRegistry) jobs = NULL;
	g_autoptr(GError) error = NULL;
	const AxisJobHandlerInfo *handlers = axis_music_get_module()->job_handlers;
	guint i;

	if (fx->jobs != NULL)
		return;
	jobs = axis_job_registry_new();
	for (i = 0; handlers[i].kind != NULL; i++)
		g_assert_true(axis_job_registry_add(jobs, &handlers[i], fx->music, &error));
	g_assert_no_error(error);
	fx->jobs = axis_job_queue_new(fx->t->pool, jobs);
	axis_job_queue_set_poll_interval(fx->jobs, 50);
	axis_job_queue_set_backoff(fx->jobs, 20, 60);
	g_assert_true(axis_job_queue_start(fx->jobs, &error));
	g_assert_no_error(error);
}

#define RELEASES_PENDING "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_RELEASES_KIND "'" \
	" AND state IN ('queued', 'running')"

/* The albums' releases fetched: the job run until none is queued. */
static void
settle_releases(Fixture *fx)
{
	start_jobs(fx);
	g_assert_true(axis_test_wait_query(fx->t->db, RELEASES_PENDING, "0", AXIS_TEST_WAIT_MS));
}

/* An htmx request for the part that is polled. */
static AxisTestReply
get_part(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *path
){
	static const gchar *const htmx[] = { "HX-Request", "true", NULL };

	return axis_test_web_request(fx->session, fx->port, "GET", path, cookie, htmx, NULL);
}

/* As htmx sends a request of the header's search, for @target, that
 * @trigger (an element's id; nullable: a link) started. */
static AxisTestReply
get_search(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *path,
	const gchar *target,
	const gchar *trigger
){
	const gchar *extra[7];

	extra[0] = "HX-Request";
	extra[1] = "true";
	extra[2] = "HX-Target";
	extra[3] = target;
	extra[4] = trigger != NULL ? "HX-Trigger" : NULL;
	extra[5] = trigger;
	extra[6] = NULL;
	return axis_test_web_request(fx->session, fx->port, "GET", path, cookie, extra, NULL);
}

/* Copperfen Nights found on the Add page, with an Add button: its title id. */
static gint64
find_copperfen(Fixture *fx)
{
	AxisTestReply reply = get_as(fx, fx->admin, "/music/add?wait=1&q=Copperfen+Nights");
	gint64 title;

	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Copperfen Nights");
	assert_contains(reply.body, "<form id=\"music-add\"");
	assert_contains(reply.body, "aria-label=\"Add Copperfen Nights\"");
	assert_csp_clean(reply.body);
	save_page("add.html", reply.body);
	axis_test_reply_clear(&reply);
	title = title_of(fx, AXIS_TEST_MB_B1);
	g_assert_cmpint(title, >, 0);
	return title;
}

/* A page of the collection, for its viewer or its administrator. */
static AxisTestReply
browse_get(
	gpointer     data,
	gboolean     admin,
	const gchar *path
){
	Fixture *fx = data;

	return get_as(fx, admin ? fx->admin : fx->viewer, path);
}

/*
 * Spec (web-shell): The collection pages have the same orders; Letters of a
 * list.  The albums; an artist with a sort name is where that puts it, as on
 * the Artists page.
 */
static void
test_browse(Fixture *fx, gconstpointer data)
{
	switch_music(fx, TRUE);
	axis_test_browse_make(fx->t->db, "album", "audio", query_int(fx, "SELECT min(id) FROM library_root"));
	axis_test_db_exec(fx->t->db, "INSERT INTO music_album (title_id, profile_id, get_missing, added_at) SELECT title_id,"
		" (SELECT min(id) FROM music_profile), n <> 4, now() - make_interval(days => CASE WHEN n = 4 THEN 0 ELSE 1000 - n END)"
		" FROM browse");
	axis_test_db_exec(fx->t->db, "INSERT INTO music_file (album_id, file_id, format, filed_at) SELECT a.id, b.file_id,"
		" 'FLAC', now() - make_interval(days => b.days) FROM browse b JOIN music_album a ON a.title_id = b.title_id"
		" WHERE b.file_id IS NOT NULL");
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_music_artist (mbid, name, sort_name) SELECT"
		" 'a8000000-0000-4000-8000-' || lpad(row_number() OVER (ORDER BY made_by)::text, 12, '0'), CASE made_by"
		" WHEN 'Zora Example' THEN 'The Zora Example' ELSE made_by END, CASE made_by WHEN 'Zora Example'"
		" THEN 'Zora Example, The' END FROM (SELECT DISTINCT made_by FROM browse) x");
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_music_credit (title_id, position, artist_id) SELECT b.title_id, 0, m.id"
		" FROM browse b JOIN meta_music_artist m ON m.mbid LIKE 'a8000000-%' AND (m.name = b.made_by"
		" OR m.name = 'The ' || b.made_by)");
	axis_test_browse_check(browse_get, fx, fx->t->db, "/music", "wanted", "artist");
	axis_test_browse_filter_check(browse_get, fx, "/music", "wanted", FALSE, "artist");
}

/* Adds @title as an administrator from the Add page: the album's id. */
static gint64
add_album(
	Fixture *fx,
	gint64   title
){
	g_autofree gchar *form = g_strdup_printf("profile=0&root=0&title=%" G_GINT64_FORMAT, title);
	AxisTestReply reply = post_as(fx, fx->admin, "/music/add", "/music/albums", form);
	const gchar *location;
	gint64 album;

	g_assert_cmpuint(reply.status, ==, 303);
	location = axis_test_reply_header(&reply, "Location");
	g_assert_nonnull(location);
	g_assert_true(g_str_has_prefix(location, "/music/albums/"));
	assert_contains(location, "done=added");
	album = g_ascii_strtoll(location + strlen("/music/albums/"), NULL, 10);
	g_assert_cmpint(album, >, 0);
	axis_test_reply_clear(&reply);
	return album;
}

/* Copperfen Nights found and added, and its releases fetched after: the
 * album's id. */
static gint64
add_copperfen(Fixture *fx)
{
	gint64 album = add_album(fx, find_copperfen(fx));

	settle_releases(fx);
	return album;
}

static AxisTestReply
album_page(
	Fixture     *fx,
	const gchar *cookie,
	gint64       album
){
	g_autofree gchar *path = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT, album);

	return get_as(fx, cookie, path);
}

/* The <input ...> tag whose name is @name in @html, or NULL. */
static gchar *
input_named(
	const gchar *html,
	const gchar *name
){
	g_autofree gchar *needle = g_strdup_printf("name=\"%s\"", name);
	const gchar *at = strstr(html, needle);
	const gchar *start;
	const gchar *end;

	if (at == NULL)
		return NULL;
	for (start = at; start > html && strncmp(start, "<input", 6) != 0; start--)
		;
	end = strchr(at, '>');
	g_assert_nonnull(end);
	return g_strndup(start, (gsize)(end - start + 1));
}

/* A type's heading on an artist's page. */
#define TYPE_HEADING(label, n) "<h2><span>" label "</span><span class=\"tab-count\">" n "</span></h2>"

/* ── Tests ──────────────────────────────────────────────────────── */

/*
 * Spec (music): A fresh installation.  The Modules page lists Music as off,
 * Media's second row does not name Music, its pages are not there, and no
 * request is made to MusicBrainz.
 */
static void
test_off_by_default(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	AxisMetaSearchAnswer answer;
	g_autoptr(GError) error = NULL;

	g_assert_false(axis_module_registry_is_enabled(fx->registry, AXIS_MUSIC_MODULE_ID));
	reply = get_as(fx, fx->admin, "/admin/modules");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Music");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/films");
	g_assert_cmpuint(reply.status, ==, 200);
	{
		const gchar *types = strstr(reply.body, "aria-label=\"Media sections\"");

		g_assert_nonnull(types);
		assert_lacks(types, ">Music</a>");
	}
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/add?wait=1&q=Copperfen+Nights");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	/* Nothing asks MusicBrainz while the kind is off. */
	memset(&answer, 0, sizeof(answer));
	g_assert_false(axis_meta_search_page(fx->meta, AXIS_META_MUSICBRAINZ_NAME, AXIS_META_KIND_ALBUM, "Copperfen", 0,
		1, 2000, &answer, &error));
	g_assert_nonnull(error);
	axis_meta_search_answer_clear(&answer);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, 0);
}

/*
 * Spec (music): Switched off with albums.  The albums and their history
 * stay, and are there again when it is switched on.
 */
static void
test_switched_off_keeps(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	gint64 album;

	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	switch_music(fx, FALSE);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'added'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_release"), ==, 3);
	reply = album_page(fx, fx->admin, album);
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	switch_music(fx, TRUE);
	reply = album_page(fx, fx->admin, album);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Copperfen Nights");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): The choices.  Music settings lists the four naming choices,
 * each with an example, the first selected; a choice is saved.
 * Spec (metadata): Without a contact.  Music settings recommends a contact
 * and links to MusicBrainz's rules.
 */
static void
test_naming_choices(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *first = NULL;
	g_autofree gchar *third = NULL;

	switch_music(fx, TRUE);
	reply = get_as(fx, fx->admin, "/music");
	assert_contains(reply.body, "Choose how Axis names albums in your Music folders before it files any");
	assert_contains(reply.body, "href=\"/music/settings#naming\"");
	axis_test_reply_clear(&reply);

	reply = get_as(fx, fx->admin, "/music/settings");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Artist/Album (Year)/NN - Title");
	assert_contains(reply.body, "Artist/Artist -Year- Album/NN - Title");
	assert_contains(reply.body, "Artist/Year - Album/NN - Title");
	assert_contains(reply.body, "Artist/Album/NN - Title");
	assert_contains(reply.body, "Bo Sample/Copperfen Nights (2019)/03 - Example Light.flac");
	assert_contains(reply.body, "Bo Sample/Bo Sample -2019- Copperfen Nights/03 - Example Light.flac");
	assert_contains(reply.body, "Bo Sample/2019 - Copperfen Nights/03 - Example Light.flac");
	assert_contains(reply.body, "Bo Sample/Copperfen Nights/03 - Example Light.flac");
	/* The naming comes first on the page. */
	g_assert_true(strstr(reply.body, "id=\"naming\"") < strstr(reply.body, "id=\"musicbrainz\""));
	first = input_named(reply.body, "naming");
	g_assert_nonnull(first);
	assert_contains(first, "value=\"album-year\"");
	assert_contains(first, "checked");
	/* Without a contact: one is recommended, with MusicBrainz's rules. */
	assert_contains(reply.body, "No contact is set, so Axis names the Axis project&#39;s address.");
	assert_contains(reply.body, "href=\"" AXIS_META_MUSICBRAINZ_RULES_URL "\"");
	assert_csp_clean(reply.body);
	save_page("settings.html", reply.body);
	axis_test_reply_clear(&reply);

	/* A choice saved; renamed nothing (nothing is filed in stage 1a). */
	reply = post_as(fx, fx->admin, "/music/settings", "/music/settings", "naming=year-album");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(axis_music_naming_get(fx->music), ==, AXIS_MUSIC_NAMING_YEAR_ALBUM);
	reply = get_as(fx, fx->admin, "/music/settings");
	third = strstr(reply.body, "value=\"year-album\"") != NULL ? g_strdup(reply.body) : NULL;
	g_assert_nonnull(third);
	{
		g_autoptr(GRegex) checked = g_regex_new("<input[^>]*value=\"year-album\"[^>]*>", 0, 0, NULL);
		g_autoptr(GMatchInfo) match = NULL;
		g_autofree gchar *tag = NULL;

		g_assert_true(g_regex_match(checked, reply.body, 0, &match));
		tag = g_match_info_fetch(match, 0);
		assert_contains(tag, "checked");
	}
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music");
	assert_lacks(reply.body, "Choose how Axis names albums");
	axis_test_reply_clear(&reply);

	/* A contact that is neither an address nor a web page is refused; one
	 * that is, is kept. */
	reply = post_as(fx, fx->admin, "/music/settings", "/music/settings", "contact=not+a+contact");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Not saved:");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/settings", "/music/settings", "contact=music%40example.org");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/settings");
	assert_lacks(reply.body, "No contact is set");
	assert_contains(reply.body, "music@example.org");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): Added from a search.  The release group is managed, its
 * releases are stored, its page lists the reference release's 12 tracks,
 * and its state is Wanted.
 */
static void
test_add_from_search(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	gint64 album;

	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_release"), ==, 3);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE get_missing AND added_how = 'by_hand'"
		" AND added_by = 'root'"), ==, 1);
	/* Its artist has albums in Axis now. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_artist m JOIN meta_music_artist a"
		" ON a.id = m.artist_id WHERE a.mbid = '" AXIS_TEST_MB_A1 "'"), ==, 1);
	{
		g_autofree gchar *path = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "?done=added", album);

		reply = get_as(fx, fx->admin, path);
	}
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<h1><bdi>Copperfen Nights</bdi></h1>");
	assert_contains(reply.body, "Wanted");
	assert_contains(reply.body, "Axis is to get its 12 songs.");
	assert_contains(reply.body, "12 tracks, the reference release");
	assert_contains(reply.body, "Added to Music.");
	assert_contains(reply.body, ", by hand, by root");
	/* The reference release's 12 tracks. */
	assert_contains(reply.body, "<td class=\"col-wide\" data-label=\"Song\">Last Ferry</td>");
	assert_csp_clean(reply.body);
	save_page("album.html", reply.body);
	axis_test_reply_clear(&reply);
	{
		g_autoptr(AxisAlbumFacts) facts = NULL;
		g_autoptr(GError) error = NULL;

		g_assert_true(axis_music_get(fx->music, album, &facts, &error));
		g_assert_no_error(error);
		g_assert_nonnull(facts);
		g_assert_cmpint(facts->tracks, ==, 12);
		g_assert_true(facts->get_missing);
		g_assert_cmpint(axis_album_derive(facts, NULL), ==, AXIS_ALBUM_WANTED);
		g_assert_cmpint(axis_album_counted_release(facts), ==, release_of(fx, AXIS_TEST_MB_C1));
	}

	/* The lists and the history name it. */
	reply = get_as(fx, fx->admin, "/music");
	assert_contains(reply.body, "Copperfen Nights");
	assert_contains(reply.body, "Axis searches for the albums it is to get, downloads them and imports them.");
	assert_lacks(reply.body, "come in a later version");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/wanted");
	assert_contains(reply.body, "Copperfen Nights");
	assert_contains(reply.body, "Axis searches for an album once it is out and has a Music folder,");
	assert_lacks(reply.body, "come in a later version");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/history");
	assert_contains(reply.body, "Copperfen Nights by Bo Sample");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/artists");
	assert_contains(reply.body, "Bo Sample");
	assert_contains(reply.body, "folk singer from Example Bay");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/profiles");
	g_assert_cmpuint(reply.status, ==, 200);
	/* New albums take MP3 first (the owner, 2026-12-25); Lossless stays a
	 * choice. */
	assert_contains(reply.body, "MP3 first (new albums take it)");
	assert_contains(reply.body, "MP3 V0, MP3 320");
	assert_contains(reply.body, "FLAC, FLAC 24-bit, MP3 V2");
	assert_contains(reply.body, "MP3 first prefers MP3 V0 and MP3 320");
	assert_lacks(reply.body, "Lossless (new albums take it)");
	assert_contains(reply.body, "FLAC, FLAC 24-bit, ALAC, ALAC 24-bit");
	assert_contains(reply.body, "MP3 for players");
	axis_test_reply_clear(&reply);
}

/* Spec (music): Twice.  Refused, with a link to the album's page. */
static void
test_add_twice(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *form = NULL;
	g_autofree gchar *link = NULL;
	gint64 title;
	gint64 album;

	switch_music(fx, TRUE);
	title = find_copperfen(fx);
	album = add_album(fx, title);
	form = g_strdup_printf("profile=0&root=0&title=%" G_GINT64_FORMAT, title);
	reply = post_as(fx, fx->admin, "/music/add", "/music/albums", form);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Axis manages that album already.");
	link = g_strdup_printf("href=\"/music/albums/%" G_GINT64_FORMAT "\"", album);
	assert_contains(reply.body, link);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 1);
	/* The Add page shows its state, not a second Add, and its card leads
	 * to its page. */
	reply = get_as(fx, fx->admin, "/music/add?wait=1&q=Copperfen+Nights");
	assert_contains(reply.body, "aria-label=\"Copperfen Nights in Music, Wanted: open it\"");
	assert_lacks(reply.body, "aria-label=\"Add Copperfen Nights\"");
	g_clear_pointer(&link, g_free);
	link = g_strdup_printf("<a href=\"/music/albums/%" G_GINT64_FORMAT "\">", album);
	assert_contains(reply.body, link);
	axis_test_reply_clear(&reply);
	/* An album that is not managed opens the title page, as an album. */
	{
		g_autofree gchar *path = g_strdup_printf("/title/%" G_GINT64_FORMAT, query_int(fx, "SELECT id FROM meta_title"
			" WHERE kind = 'album' AND id NOT IN (SELECT title_id FROM music_album) ORDER BY id LIMIT 1"));

		reply = get_as(fx, fx->admin, path);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "Details of this album");
		assert_lacks(reply.body, "Details of this movie");
		axis_test_reply_clear(&reply);
	}
}

/*
 * Spec (music): A chosen release.  The deluxe release of 15 tracks chosen
 * on the album's page: its songs are counted against it.
 */
static void
test_chosen_release(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *path = NULL;
	g_autofree gchar *form = NULL;
	g_autoptr(AxisAlbumFacts) facts = NULL;
	g_autoptr(GError) error = NULL;
	gint64 album;
	gint64 deluxe;

	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	deluxe = release_of(fx, AXIS_TEST_MB_C2);
	g_assert_cmpint(deluxe, >, 0);
	path = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT, album);
	reply = get_as(fx, fx->admin, path);
	assert_contains(reply.body, "Choose the release of");
	axis_test_reply_clear(&reply);
	g_free(path);
	path = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/release", album);
	form = g_strdup_printf("release=%" G_GINT64_FORMAT, deluxe);
	reply = post_as(fx, fx->admin, "/music", path, form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_true(axis_music_get(fx->music, album, &facts, &error));
	g_assert_no_error(error);
	g_assert_cmpint(facts->chosen_release_id, ==, deluxe);
	g_assert_cmpint(axis_album_counted_release(facts), ==, deluxe);
	g_assert_cmpint(facts->tracks, ==, 15);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'release_chosen'"), ==, 1);
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "15 tracks, chosen by hand");
	assert_contains(reply.body, ">Chosen</span>");
	assert_contains(reply.body, "Use the reference release");
	axis_test_reply_clear(&reply);

	/* A release of another album is refused. */
	g_free(form);
	form = g_strdup("release=999999");
	reply = post_as(fx, fx->admin, "/music", path, form);
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);

	/* None: the reference release again. */
	reply = post_as(fx, fx->admin, "/music", path, "release=0");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_clear_pointer(&facts, axis_album_facts_free);
	g_assert_true(axis_music_get(fx->music, album, &facts, &error));
	g_assert_cmpint(facts->chosen_release_id, ==, 0);
	g_assert_cmpint(facts->tracks, ==, 12);

	/* A chosen release that MusicBrainz no longer lists: Needs attention. */
	reply = post_as(fx, fx->admin, "/music", path, form = (g_free(form), g_strdup_printf("release=%" G_GINT64_FORMAT,
		deluxe)));
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_release SET gone = true WHERE mbid = '" AXIS_TEST_MB_C2 "'");
	g_clear_pointer(&facts, axis_album_facts_free);
	g_assert_true(axis_music_get(fx->music, album, &facts, &error));
	g_assert_cmpint(axis_album_derive(facts, NULL), ==, AXIS_ALBUM_ATTENTION);
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "Needs attention");
	assert_contains(reply.body, "MusicBrainz no longer lists the release chosen for it");
	axis_test_reply_clear(&reply);
	/* (The owner's decision of 2026-12-25.)  "Needs attention" has one
	 * notice of it, which names it and links to its page. */
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The album </span><bdi>Copperfen Nights by Bo Sample</bdi><span> needs attention: "
		"MusicBrainz no longer lists the release chosen for it. Choose another release, or count its songs against "
		"the reference release.");
	{
		g_autofree gchar *href = g_strdup_printf("href=\"/music/albums/%" G_GINT64_FORMAT "\"", album);

		assert_contains(reply.body, href);
	}
	assert_contains(reply.body, "Open the album");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): The list.  Bo Sample's page lists its release groups by
 * type, the albums and the EP ticked, the single, the live album and the
 * compilation listed and not ticked; Add these albums adds the ticked ones.
 */
static void
test_artist_reviewed_list(Fixture *fx, gconstpointer data)
{
	static const gchar *const ticked[] = { AXIS_TEST_MB_B1, AXIS_TEST_MB_B2, AXIS_TEST_MB_B3, AXIS_TEST_MB_B7, NULL };
	static const gchar *const unticked[] = { AXIS_TEST_MB_B4, AXIS_TEST_MB_B5, AXIS_TEST_MB_B6, NULL };
	AxisTestReply reply;
	g_autofree gchar *path = NULL;
	g_autofree gchar *action = NULL;
	g_autoptr(GString) form = g_string_new("profile=0&root=0");
	gint64 artist;
	guint i;

	switch_music(fx, TRUE);
	/* The artists of the name, from the Add page, each with what tells it
	 * from the other. */
	reply = get_as(fx, fx->admin, "/music/add?wait=1&q=Bo+Sample");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "folk singer from Example Bay");
	assert_contains(reply.body, "made-up synth duo");
	axis_test_reply_clear(&reply);
	artist = query_int(fx, "SELECT id FROM meta_music_artist WHERE mbid = '" AXIS_TEST_MB_A1 "'");
	g_assert_cmpint(artist, >, 0);

	path = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT, artist);
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	/* Each type once, with how many it holds and what starts ticked; and
	 * nothing of it said again on every row. */
	assert_contains(reply.body, TYPE_HEADING("Albums", "3"));
	assert_contains(reply.body, TYPE_HEADING("EPs", "1"));
	assert_contains(reply.body, TYPE_HEADING("Singles", "1"));
	assert_contains(reply.body, TYPE_HEADING("Live", "1"));
	assert_contains(reply.body, TYPE_HEADING("Compilations", "1"));
	assert_contains(reply.body, "3 of 3 ticked to start with.");
	assert_contains(reply.body, "1 of 1 ticked to start with.");
	assert_contains(reply.body, "Singles are not ticked to start with.");
	assert_contains(reply.body, "Live albums are not ticked to start with.");
	assert_lacks(reply.body, "not ticked, as a");
	assert_contains(reply.body, "Add these albums");
	g_assert_true(strstr(reply.body, "<span>Albums</span>") < strstr(reply.body, "<span>EPs</span>"));
	for (i = 0; ticked[i] != NULL; i++) {
		g_autofree gchar *name = g_strdup_printf("album-%" G_GINT64_FORMAT, title_of(fx, ticked[i]));
		g_autofree gchar *tag = input_named(reply.body, name);

		g_assert_nonnull(tag);
		assert_contains(tag, "checked");
		g_string_append_printf(form, "&%s=yes", name);
	}
	for (i = 0; unticked[i] != NULL; i++) {
		g_autofree gchar *name = g_strdup_printf("album-%" G_GINT64_FORMAT, title_of(fx, unticked[i]));
		g_autofree gchar *tag = input_named(reply.body, name);

		g_assert_nonnull(tag);
		assert_lacks(tag, "checked");
	}
	assert_contains(reply.body, "href=\"https://musicbrainz.org/artist/" AXIS_TEST_MB_A1 "\"");
	assert_csp_clean(reply.body);
	save_page("artist.html", reply.body);
	axis_test_reply_clear(&reply);

	action = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/add", artist);
	reply = post_as(fx, fx->admin, path, action, form->str);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=added-many");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE added_how = 'artist_list' AND get_missing"),
		==, 4);
	settle_releases(fx);
	for (i = 0; unticked[i] != NULL; i++) {
		g_autofree gchar *sql = g_strdup_printf("SELECT count(*) FROM music_album WHERE title_id = %" G_GINT64_FORMAT,
			title_of(fx, unticked[i]));

		g_assert_cmpint(query_int(fx, sql), ==, 0);
	}
	/* The page now shows their states, with nothing to tick for them. */
	reply = get_as(fx, fx->admin, path);
	{
		g_autofree gchar *name = g_strdup_printf("album-%" G_GINT64_FORMAT, title_of(fx, AXIS_TEST_MB_B1));

		assert_lacks(reply.body, name);
	}
	assert_contains(reply.body, "Wanted");
	assert_contains(reply.body, "Every one is in Music already.");
	save_page("artist-after.html", reply.body);
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): No later albums by themselves.  Bo Sample's albums added
 * from the list, then MusicBrainz's list read again with an album that was
 * not there before (Orchard Lanterns, taken out of the store): Axis does
 * not add it, and the module has no job that would.
 */
static void
test_no_later_albums(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *path = NULL;
	g_autofree gchar *action = NULL;
	g_autofree gchar *form = NULL;
	g_autoptr(GArray) ids = NULL;
	g_autoptr(GError) error = NULL;
	AxisMetaMusicRead read;
	gint64 artist;

	switch_music(fx, TRUE);
	reply = get_as(fx, fx->admin, "/music/add?wait=1&q=Bo+Sample");
	axis_test_reply_clear(&reply);
	artist = query_int(fx, "SELECT id FROM meta_music_artist WHERE mbid = '" AXIS_TEST_MB_A1 "'");
	path = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT, artist);
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	/* The two albums of then, added. */
	form = g_strdup_printf("profile=0&root=0&album-%" G_GINT64_FORMAT "=yes&album-%" G_GINT64_FORMAT "=yes",
		title_of(fx, AXIS_TEST_MB_B1), title_of(fx, AXIS_TEST_MB_B2));
	action = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/add", artist);
	reply = post_as(fx, fx->admin, path, action, form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 2);
	/* Orchard Lanterns as though MusicBrainz listed it only later. */
	axis_test_db_exec(fx->t->db, "DELETE FROM meta_title WHERE provider_id = '" AXIS_TEST_MB_B7 "'");
	g_assert_cmpint(title_of(fx, AXIS_TEST_MB_B7), ==, 0);
	memset(&read, 0, sizeof(read));
	g_assert_true(axis_meta_music_fetch_artist_albums(fx->meta, artist, FALSE, NULL, &ids, &read, &error));
	g_assert_no_error(error);
	axis_meta_music_read_clear(&read);
	g_assert_cmpuint(ids->len, ==, 7);
	g_assert_cmpint(title_of(fx, AXIS_TEST_MB_B7), >, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 2);
	/* Its jobs fetch an album's releases, search for an album, follow the
	 * downloads and choose the albums to search for (stage 1b), and read the
	 * followed artists (stage 5); none adds an album of an artist that is not
	 * followed, and the schedule queues searches only.  Recognition (stage 4)
	 * adds only the albums whose files are in a Music folder already, with
	 * their switch off (tests/test-music-identify.c), and the import folder
	 * only the albums of the folders a person put into it, with their switch
	 * off (tests/test-music-import-folder.c).  The comparison and the run of
	 * Fix tags (stage 6) and the plan and the run of new names (stage 8) add no album, and
	 * have no schedule; the release of the originals that a run kept has one, and adds none either.
	 * The searches of Soulseek (stage 8) are of albums that are there, and their sweep has a
	 * schedule and adds none. */
	g_assert_nonnull(axis_music_get_module()->job_handlers);
	g_assert_cmpstr(axis_music_get_module()->job_handlers[0].kind, ==, AXIS_MUSIC_RELEASES_KIND);
	g_assert_cmpstr(axis_music_get_module()->job_handlers[1].kind, ==, AXIS_MUSIC_SEARCH_KIND);
	g_assert_cmpstr(axis_music_get_module()->job_handlers[2].kind, ==, AXIS_MUSIC_FOLLOW_KIND);
	g_assert_cmpstr(axis_music_get_module()->job_handlers[3].kind, ==, AXIS_MUSIC_SCHEDULE_KIND);
	g_assert_cmpstr(axis_music_get_module()->job_handlers[4].kind, ==, AXIS_MUSIC_IDENTIFY_KIND);
	g_assert_cmpstr(axis_music_get_module()->job_handlers[5].kind, ==, AXIS_MUSIC_REFRESH_FOLLOWS_KIND);
	g_assert_cmpstr(axis_music_get_module()->job_handlers[6].kind, ==, AXIS_MUSIC_IMPORT_FOLDER_KIND);
	g_assert_cmpstr(axis_music_get_module()->job_handlers[7].kind, ==, AXIS_MUSIC_FIX_COMPARE_KIND);
	g_assert_cmpstr(axis_music_get_module()->job_handlers[8].kind, ==, AXIS_MUSIC_FIX_TAGS_KIND);
	g_assert_cmpstr(axis_music_get_module()->job_handlers[9].kind, ==, AXIS_MUSIC_MOVE_PLAN_KIND);
	g_assert_cmpstr(axis_music_get_module()->job_handlers[10].kind, ==, AXIS_MUSIC_MOVE_RUN_KIND);
	g_assert_cmpstr(axis_music_get_module()->job_handlers[11].kind, ==, AXIS_MUSIC_FIX_RELEASE_KIND);
	g_assert_cmpstr(axis_music_get_module()->job_handlers[12].kind, ==, AXIS_MUSIC_SOULSEEK_KIND);
	g_assert_cmpstr(axis_music_get_module()->job_handlers[13].kind, ==, AXIS_MUSIC_SOULSEEK_SWEEP_KIND);
	g_assert_null(axis_music_get_module()->job_handlers[14].kind);
	g_assert_nonnull(axis_music_get_module()->job_schedules);
	g_assert_cmpstr(axis_music_get_module()->job_schedules[0].kind, ==, AXIS_MUSIC_FOLLOW_KIND);
	g_assert_cmpstr(axis_music_get_module()->job_schedules[1].kind, ==, AXIS_MUSIC_SCHEDULE_KIND);
	g_assert_cmpstr(axis_music_get_module()->job_schedules[2].kind, ==, AXIS_MUSIC_IDENTIFY_KIND);
	g_assert_cmpstr(axis_music_get_module()->job_schedules[3].kind, ==, AXIS_MUSIC_REFRESH_FOLLOWS_KIND);
	g_assert_cmpstr(axis_music_get_module()->job_schedules[4].kind, ==, AXIS_MUSIC_IMPORT_FOLDER_KIND);
	g_assert_cmpstr(axis_music_get_module()->job_schedules[5].kind, ==, AXIS_MUSIC_FIX_RELEASE_KIND);
	g_assert_cmpstr(axis_music_get_module()->job_schedules[6].kind, ==, AXIS_MUSIC_SOULSEEK_SWEEP_KIND);
	g_assert_null(axis_music_get_module()->job_schedules[7].kind);
	{
		AxisMusicScheduleReport schedule;

		g_assert_true(axis_music_run_schedule(fx->music, &schedule, &error));
		g_assert_no_error(error);
	}
	settle_releases(fx);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 2);
	/* Its page shows the new one, not ticked by anything but the list's
	 * rule, and not added. */
	reply = get_as(fx, fx->admin, path);
	assert_contains(reply.body, "Orchard Lanterns");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 2);
}

/*
 * Spec (music): Added whole.  An album added by hand, and one from an
 * artist's list, start with the switch on, and are Wanted.
 */
static void
test_added_whole(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	gint64 album;

	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE get_missing"), ==, 1);
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "<dt>Get this album</dt><dd>On</dd>");
	assert_contains(reply.body, ">Stop looking</button>");
	assert_contains(reply.body, ">Wanted</span>");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): Switched off.  Stop looking: its state is Not wanted, and
 * the button says Get this album; pressed, it is Wanted again.
 */
static void
test_switch_off(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *path = NULL;
	gint64 album;

	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	path = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/switch", album);
	reply = post_as(fx, fx->admin, "/music", path, "on=no");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE NOT get_missing"), ==, 1);
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "Not wanted");
	assert_contains(reply.body, ">Get this album</button>");
	assert_lacks(reply.body, ">Stop looking</button>");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/wanted");
	assert_lacks(reply.body, "Copperfen Nights");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music", path, "on=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, ">Stop looking</button>");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'changed'"), ==, 2);
}

/* Spec (music): Not out yet, with its date. */
static void
test_not_out_yet(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autoptr(AxisAlbumFacts) facts = NULL;
	g_autoptr(GError) error = NULL;
	gint64 album;

	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	axis_test_db_exec(fx->t->db, "UPDATE meta_title SET release_date = DATE '2099-05-14', date_precision = 'day'"
		" WHERE provider_id = '" AXIS_TEST_MB_B1 "'");
	g_assert_true(axis_music_get(fx->music, album, &facts, &error));
	g_assert_no_error(error);
	g_assert_cmpint(axis_album_derive(facts, NULL), ==, AXIS_ALBUM_NOT_OUT_YET);
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "Not out yet");
	assert_contains(reply.body, "It comes out on May 14, 2099: Axis looks for it from then.");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (metadata): An album's page says that the details come from
 * MusicBrainz, with a link to the release group, and that the cover comes
 * from the Cover Art Archive.
 */
static void
test_attribution(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	gint64 album;

	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_title WHERE poster_ref IS NOT NULL"
		" AND provider_id = '" AXIS_TEST_MB_B1 "'"), ==, 1);
	reply = album_page(fx, fx->viewer, album);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Details from ");
	assert_contains(reply.body, "href=\"https://musicbrainz.org/release-group/" AXIS_TEST_MB_B1 "\"");
	assert_contains(reply.body, "Cover Art Archive</a>");
	assert_contains(reply.body, "href=\"https://coverartarchive.org\"");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (web-shell): Four media types.  With Movies, TV, Books and Music on
 * and an album's page open, Media's second row reads Movies, TV, Books,
 * Music with Music marked, and the third row lists Music's pages.
 */
static void
test_four_media_types(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;
	gint64 album;

	/* (Music's job queue first: it would fail the jobs Books queues when it
	 * is switched on, whose kinds it does not run.) */
	start_jobs(fx);
	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_BOOKS_MODULE_ID, TRUE, &error));
	g_assert_no_error(error);
	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	reply = album_page(fx, fx->admin, album);
	g_assert_cmpuint(reply.status, ==, 200);
	{
		const gchar *types = strstr(reply.body, "aria-label=\"Media sections\"");
		const gchar *pages = strstr(reply.body, "aria-label=\"Music pages\"");
		const gchar *movies = types != NULL ? strstr(types, ">Movies</a>") : NULL;
		const gchar *tv = types != NULL ? strstr(types, ">TV</a>") : NULL;
		const gchar *books = types != NULL ? strstr(types, ">Books</a>") : NULL;
		const gchar *music = types != NULL ? strstr(types, ">Music</a>") : NULL;
		g_autoptr(GRegex) marked = g_regex_new("aria-current=\"[a-z]+\"[^>]*>Music</a>", 0, 0, NULL);

		g_assert_nonnull(types);
		g_assert_nonnull(pages);
		g_assert_nonnull(movies);
		g_assert_nonnull(tv);
		g_assert_nonnull(books);
		g_assert_nonnull(music);
		g_assert_true(movies < tv && tv < books && books < music && music < pages);
		g_assert_true(g_regex_match(marked, types, 0, NULL));
		assert_contains(pages, "href=\"/music\"");
		assert_contains(pages, "href=\"/music/artists\"");
		assert_contains(pages, "href=\"/music/wanted\"");
		assert_contains(pages, "href=\"/music/history\"");
		assert_contains(pages, "href=\"/music/settings\"");
	}
	save_page("album-nav.html", reply.body);
	axis_test_reply_clear(&reply);
}

/* The card "Still needed before Axis can download", or NULL. */
static gchar *
setup_card(Fixture *fx)
{
	AxisTestReply board = get_as(fx, fx->admin, "/");
	const gchar *start;
	const gchar *end;
	gchar *card = NULL;

	g_assert_cmpuint(board.status, ==, 200);
	start = strstr(board.body, "<section id=\"dash-setup\"");
	if (start != NULL) {
		end = strstr(start, "</section>");
		g_assert_nonnull(end);
		card = g_strndup(start, (gsize)(end - start));
	}
	save_page("dashboard.html", board.body);
	axis_test_reply_clear(&board);
	return card;
}

/*
 * Spec (web-shell): A checklist item.  With an album added and no library
 * folder for Music, the card asks for one, linking to where one is added;
 * with one, it does not; with the module off, music is not mentioned.
 */
static void
test_checklist_item(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *card = NULL;

	card = setup_card(fx);
	g_assert_nonnull(card);
	assert_lacks(card, "A library folder for Music");
	assert_lacks(card, "music");
	g_clear_pointer(&card, g_free);

	switch_music(fx, TRUE);
	(void)add_copperfen(fx);
	card = setup_card(fx);
	g_assert_nonnull(card);
	assert_contains(card, "Before movies, series and music can be found and downloaded");
	assert_contains(card, "A library folder for Music");
	assert_contains(card, "No library folder for music is set up, so an album has nowhere to go.");
	assert_contains(card, ">Add a library folder for Music</a>");
	assert_contains(card, "href=\"/storage\"");
	g_clear_pointer(&card, g_free);

	/* The dashboard counts the album. */
	{
		AxisTestReply board = get_as(fx, fx->admin, "/");

		assert_contains(board.body, "href=\"/music?state=wanted\"");
		axis_test_reply_clear(&board);
	}

	(void)axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "music", AXIS_MEDIA_MUSIC);
	card = setup_card(fx);
	if (card != NULL) {
		assert_lacks(card, "No library folder for music");
		assert_contains(card, "takes new music.");
	}
}

/*
 * Spec (web-shell): An album's actions.  The row holds Album settings first,
 * the switch, and Remove last, of the danger look, which opens a page that
 * says what removing does (Search now and Search by hand are there once the
 * album has a Music folder: /web/music/album-search).  And Album settings
 * saved, and Remove confirmed.
 */
static void
test_album_actions(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *remove = NULL;
	g_autofree gchar *href = NULL;
	const gchar *row;
	const gchar *settings;
	const gchar *stop;
	const gchar *danger;
	gint64 album;

	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	reply = album_page(fx, fx->admin, album);
	row = strstr(reply.body, "class=\"actions");
	g_assert_nonnull(row);
	settings = strstr(row, ">Album settings</a>");
	stop = strstr(row, ">Stop looking</button>");
	danger = strstr(row, ">Remove</a>");
	g_assert_nonnull(settings);
	g_assert_nonnull(stop);
	g_assert_nonnull(danger);
	g_assert_true(settings < stop && stop < danger);
	assert_contains(row, "button-danger");
	href = g_strdup_printf("href=\"/music/albums/%" G_GINT64_FORMAT "/remove\"", album);
	assert_contains(row, href);
	axis_test_reply_clear(&reply);

	/* Album settings: another profile, saved and recorded. */
	{
		g_autofree gchar *edit = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/edit", album);
		g_autofree gchar *page = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT, album);
		g_autofree gchar *form = g_strdup_printf("profile=%" G_GINT64_FORMAT "&root=0", query_int(fx,
			"SELECT id FROM music_profile WHERE name = 'MP3 for players'"));

		reply = post_as(fx, fx->admin, page, edit, form);
		g_assert_cmpuint(reply.status, ==, 303);
		assert_contains(axis_test_reply_header(&reply, "Location"), "done=saved");
		axis_test_reply_clear(&reply);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album a JOIN music_profile p ON p.id = a.profile_id"
			" WHERE p.name = 'MP3 for players'"), ==, 1);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'changed' AND by_user = 'root'"),
			==, 1);
		/* A profile that is not there is refused. */
		reply = post_as(fx, fx->admin, page, edit, "profile=999999&root=0");
		g_assert_cmpuint(reply.status, >=, 400);
		axis_test_reply_clear(&reply);
		reply = album_page(fx, fx->admin, album);
		assert_contains(reply.body, "<dt>Format profile</dt><dd>MP3 for players</dd>");
		axis_test_reply_clear(&reply);
	}

	/* Remove: the page says what it does first. */
	remove = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/remove", album);
	reply = get_as(fx, fx->admin, remove);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Copperfen Nights is removed from Music: Axis stops looking after it. It has no files "
		"in a library, so nothing is deleted.");
	assert_contains(reply.body, "You can add it again later; no follow of an artist adds it again.");
	assert_lacks(reply.body, "Its download,");
	assert_contains(reply.body, "button-danger");
	/* (No file: nothing to recycle, so no second button.) */
	assert_lacks(reply.body, "/remove-files");
	save_page("remove.html", reply.body);
	axis_test_reply_clear(&reply);
	/* Without the page's confirmation, nothing is removed. */
	reply = post_as(fx, fx->admin, remove, remove, "");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, remove, remove, "confirm=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=removed");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'removed'"
		" AND title_label = 'Copperfen Nights by Bo Sample'"), ==, 1);
	/* Its details stay known. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_release"), ==, 3);
	reply = album_page(fx, fx->admin, album);
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
}

/*
 * A viewer sees the albums, the artists and an album's page, with no action
 * and no form; the pages that add or change are not theirs, a post is
 * refused, and their visit to an artist's page asks MusicBrainz nothing.
 */
static void
test_viewer(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *path = NULL;
	g_autofree gchar *form = NULL;
	gint64 album;
	gint64 other;
	guint asked;

	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	reply = get_as(fx, fx->viewer, "/music");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Copperfen Nights");
	assert_lacks(reply.body, "href=\"/music/add\"");
	axis_test_reply_clear(&reply);
	reply = album_page(fx, fx->viewer, album);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_no_action(reply.body);
	assert_lacks(reply.body, "Album settings");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/music/add?wait=1&q=Copperfen");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/music/settings");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	form = g_strdup_printf("title=%" G_GINT64_FORMAT, title_of(fx, AXIS_TEST_MB_B1));
	reply = post_as(fx, fx->viewer, "/music", "/music/albums", form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);

	/* The other Bo Sample, stored by the administrator's search: a viewer's
	 * visit shows what is stored, and asks nothing. */
	reply = get_as(fx, fx->admin, "/music/add?wait=1&q=Bo+Sample");
	axis_test_reply_clear(&reply);
	other = query_int(fx, "SELECT id FROM meta_music_artist WHERE mbid = '" AXIS_TEST_MB_A2 "'");
	g_assert_cmpint(other, >, 0);
	asked = axis_test_musicbrainz_requests(fx->mb);
	path = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT, other);
	reply = get_as(fx, fx->viewer, path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "made-up synth duo");
	assert_no_action(reply.body);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked);
}

/*
 * Three answers of MusicBrainz in a row that cannot be read: one notice,
 * which names MusicBrainz and links to Music settings, where it is said
 * too.  Two are no notice.
 */
static void
test_unreadable_notice(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	switch_music(fx, TRUE);
	/* Each search of the Add page asks twice: for the artists and for the
	 * albums.  Two that cannot be read: no notice. */
	axis_test_musicbrainz_unreadable(fx->mb, 2);
	reply = get_as(fx, fx->admin, "/music/add?wait=1&q=Copperfen");
	assert_contains(reply.body, "MusicBrainz did not answer:");
	axis_test_reply_clear(&reply);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "MusicBrainz&#39;s answers cannot be read");
	axis_test_reply_clear(&reply);
	/* One that can be read starts the count again. */
	reply = get_as(fx, fx->admin, "/music/add?wait=1&q=Tidewater");
	axis_test_reply_clear(&reply);
	axis_test_musicbrainz_unreadable(fx->mb, 4);
	reply = get_as(fx, fx->admin, "/music/add?wait=1&q=Saltmere");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/add?wait=1&q=Orchard");
	axis_test_reply_clear(&reply);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "MusicBrainz&#39;s answers cannot be read");
	assert_contains(reply.body, "href=\"/music/settings#musicbrainz\"");
	save_page("attention.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/settings");
	assert_contains(reply.body, "answers could not be read");
	axis_test_reply_clear(&reply);
}

/* The stored artist of @mbid: its id. */
static gint64
artist_of(
	Fixture     *fx,
	const gchar *mbid
){
	g_autofree gchar *sql = g_strdup_printf("SELECT coalesce((SELECT id FROM meta_music_artist WHERE mbid = '%s'), 0)",
		mbid);

	return query_int(fx, sql);
}

/* The album in Music of the release group @mbid: its id, 0 for none. */
static gint64
album_of(
	Fixture     *fx,
	const gchar *mbid
){
	g_autofree gchar *sql = g_strdup_printf("SELECT coalesce((SELECT a.id FROM music_album a JOIN meta_title t"
		" ON t.id = a.title_id WHERE t.provider_id = '%s'), 0)", mbid);

	return query_int(fx, sql);
}

/* Bo Sample's page opened by an administrator (its list read): the folk
 * singer's stored id. */
static gint64
open_bo_sample(Fixture *fx)
{
	AxisTestReply reply = get_as(fx, fx->admin, "/music/add?wait=1&q=Bo+Sample");
	g_autofree gchar *path = NULL;
	gint64 artist;

	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	artist = artist_of(fx, AXIS_TEST_MB_A1);
	g_assert_cmpint(artist, >, 0);
	path = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT, artist);
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Add these albums");
	axis_test_reply_clear(&reply);
	return artist;
}

/* The boxes of @mbids (%NULL-terminated) on the page @body are all ticked,
 * or all not. */
static void
assert_ticks(
	Fixture            *fx,
	const gchar        *body,
	const gchar *const *mbids,
	gboolean            ticked
){
	guint i;

	for (i = 0; mbids[i] != NULL; i++) {
		g_autofree gchar *name = g_strdup_printf("album-%" G_GINT64_FORMAT, title_of(fx, mbids[i]));
		g_autofree gchar *tag = input_named(body, name);

		g_assert_nonnull(tag);
		if (ticked)
			assert_contains(tag, "checked=");
		else
			assert_lacks(tag, "checked=");
	}
}

/*
 * Tick all and Untick all of a type on an artist's page: that type's boxes
 * change, and every other box, and the profile and the folder, stay as the
 * person left them; an album in Music gets no box, and nothing is stored.
 * Then Add these albums adds exactly the ticked ones.
 */
static void
test_artist_ticks(Fixture *fx, gconstpointer data)
{
	static const gchar *const own[] = { AXIS_TEST_MB_B1, NULL };
	static const gchar *const albums[] = { AXIS_TEST_MB_B2, AXIS_TEST_MB_B7, NULL };
	static const gchar *const ep[] = { AXIS_TEST_MB_B3, NULL };
	static const gchar *const single[] = { AXIS_TEST_MB_B6, NULL };
	static const gchar *const live[] = { AXIS_TEST_MB_B4, NULL };
	AxisTestReply reply;
	g_autofree gchar *page = NULL;
	g_autofree gchar *ticks = NULL;
	g_autofree gchar *add = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *all = NULL;
	g_autofree gchar *none = NULL;
	g_autofree gchar *adds = NULL;
	g_autofree gchar *managed = NULL;
	g_autofree gchar *link = NULL;
	gint64 artist;
	gint64 album;
	gint64 profile;

	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	artist = open_bo_sample(fx);
	profile = query_int(fx, "SELECT max(id) FROM music_profile");
	page = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT, artist);
	ticks = g_strdup_printf("%s/ticks", page);
	add = g_strdup_printf("%s/add", page);
	managed = g_strdup_printf("name=\"album-%" G_GINT64_FORMAT "\"", title_of(fx, own[0]));
	link = g_strdup_printf("href=\"/music/albums/%" G_GINT64_FORMAT "\"", album);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "2 of 3 ticked to start with.");
	assert_lacks(reply.body, managed);
	assert_contains(reply.body, link);
	assert_contains(reply.body, "aria-label=\"Tick all singles\"");
	assert_contains(reply.body, "aria-label=\"Untick all albums\"");
	{
		/* The buttons work with script and without. */
		g_autofree gchar *plain = g_strdup_printf("formaction=\"%s\"", ticks);
		g_autofree gchar *htmx = g_strdup_printf("hx-post=\"%s\"", ticks);

		assert_contains(reply.body, plain);
		assert_contains(reply.body, htmx);
	}
	axis_test_reply_clear(&reply);

	/* By hand: one album and the live one; then all the singles. */
	form = g_strdup_printf("profile=%" G_GINT64_FORMAT "&root=0&album-%" G_GINT64_FORMAT "=yes&album-%" G_GINT64_FORMAT
		"=yes", profile, title_of(fx, AXIS_TEST_MB_B7), title_of(fx, AXIS_TEST_MB_B4));
	all = g_strdup_printf("%s&tick=%d-all", form, AXIS_MUSIC_GROUP_SINGLES);
	reply = post_as(fx, fx->admin, page, ticks, all);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_ticks(fx, reply.body, single, TRUE);
	assert_ticks(fx, reply.body, live, TRUE);
	assert_ticks(fx, reply.body, albums + 1, TRUE);
	assert_ticks(fx, reply.body, ep, FALSE);
	{
		const gchar *const other[] = { AXIS_TEST_MB_B2, NULL };
		g_autofree gchar *chosen = g_strdup_printf("<option selected=\"selected\" value=\"%" G_GINT64_FORMAT "\"", profile);

		assert_ticks(fx, reply.body, other, FALSE);
		assert_contains(reply.body, chosen);
	}
	assert_lacks(reply.body, managed);
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);

	/* And none of the albums. */
	none = g_strdup_printf("%s&tick=%d-none", form, AXIS_MUSIC_GROUP_ALBUMS);
	reply = post_as(fx, fx->admin, page, ticks, none);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_ticks(fx, reply.body, albums, FALSE);
	assert_ticks(fx, reply.body, live, TRUE);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 1);

	/* What is not a type's button is refused. */
	reply = post_as(fx, fx->admin, page, ticks, "tick=9-all");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);

	adds = g_strdup_printf("profile=0&root=0&album-%" G_GINT64_FORMAT "=yes&album-%" G_GINT64_FORMAT "=yes",
		title_of(fx, AXIS_TEST_MB_B4), title_of(fx, AXIS_TEST_MB_B5));
	reply = post_as(fx, fx->admin, page, add, adds);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 3);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B4), >, 0);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B5), >, 0);
}

/*
 * Review of pull request 190, finding 1: "Add these albums" with four
 * albums ticked answers at once, asking MusicBrainz nothing; their pages
 * say that their releases are being got, in a part that htmx asks for
 * every 3 seconds; the job fetches them afterwards, in the background, and
 * the part then has the page drawn again, with them.
 */
static void
test_releases_in_background(Fixture *fx, gconstpointer data)
{
	static const gchar *const picks[] = { AXIS_TEST_MB_B1, AXIS_TEST_MB_B2, AXIS_TEST_MB_B3, AXIS_TEST_MB_B7, NULL };
	g_autoptr(GString) form = g_string_new("profile=0&root=0");
	g_autofree gchar *page = NULL;
	g_autofree gchar *action = NULL;
	g_autofree gchar *part = NULL;
	g_autofree gchar *poll = NULL;
	AxisTestReply reply;
	gint64 artist;
	gint64 album;
	guint asked;
	guint i;

	switch_music(fx, TRUE);
	artist = open_bo_sample(fx);
	for (i = 0; picks[i] != NULL; i++)
		g_string_append_printf(form, "&album-%" G_GINT64_FORMAT "=yes", title_of(fx, picks[i]));
	page = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT, artist);
	action = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/add", artist);
	asked = axis_test_musicbrainz_requests(fx->mb);
	reply = post_as(fx, fx->admin, page, action, form->str);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	/* Added at once; MusicBrainz asked nothing (the page the token came
	 * from is the list, read before). */
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 4);
	g_assert_cmpint(query_int(fx, RELEASES_PENDING), ==, 4);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_RELEASES_KIND "'"
		" AND queue = 'metadata' AND max_attempts = 3"), ==, 4);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_release"), ==, 0);

	/* Its page answers at once, getting its releases, and asks nothing. */
	album = album_of(fx, AXIS_TEST_MB_B1);
	reply = album_page(fx, fx->admin, album);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Getting its releases from MusicBrainz.");
	part = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/fetching", album);
	poll = g_strdup_printf("hx-get=\"%s\"", part);
	assert_contains(reply.body, poll);
	assert_contains(reply.body, "hx-trigger=\"every 3s\"");
	assert_csp_clean(reply.body);
	save_page("album-fetching.html", reply.body);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked);
	g_assert_cmpint(query_int(fx, RELEASES_PENDING), ==, 4);
	/* The part, while they are got: itself, and no refresh. */
	reply = get_part(fx, fx->viewer, part);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "id=\"album-fetching\"");
	g_assert_null(axis_test_reply_header(&reply, "HX-Refresh"));
	axis_test_reply_clear(&reply);

	/* The job fetches them, in the background, one request each. */
	settle_releases(fx);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_RELEASES_KIND "'"
		" AND state = 'succeeded'"), ==, 4);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), >=, asked + 4);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_group g JOIN music_album a"
		" ON a.title_id = g.title_id WHERE g.releases_fetched_at IS NOT NULL"), ==, 4);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_release r JOIN meta_title t ON t.id = r.title_id"
		" WHERE t.provider_id = '" AXIS_TEST_MB_B1 "'"), ==, 3);
	/* The part has the page drawn again, which has them. */
	reply = get_part(fx, fx->viewer, part);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpstr(axis_test_reply_header(&reply, "HX-Refresh"), ==, "true");
	axis_test_reply_clear(&reply);
	asked = axis_test_musicbrainz_requests(fx->mb);
	reply = album_page(fx, fx->admin, album);
	assert_lacks(reply.body, "Getting its releases");
	assert_contains(reply.body, "12 tracks, the reference release");
	assert_contains(reply.body, "Choose the release of");
	axis_test_reply_clear(&reply);
	/* An album that MusicBrainz lists no release of is not asked again on
	 * each visit. */
	reply = album_page(fx, fx->admin, album_of(fx, AXIS_TEST_MB_B3));
	assert_contains(reply.body, "MusicBrainz lists no release of it yet.");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked);
	g_assert_cmpint(query_int(fx, RELEASES_PENDING), ==, 0);

	/* One added from the Add page takes the same way. */
	axis_test_db_exec(fx->t->db, "DELETE FROM music_album");
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_group SET releases_fetched_at = NULL");
	asked = axis_test_musicbrainz_requests(fx->mb);
	{
		g_autofree gchar *one = g_strdup_printf("profile=0&root=0&title=%" G_GINT64_FORMAT, title_of(fx,
			AXIS_TEST_MB_B1));

		reply = post_as(fx, fx->admin, "/music", "/music/albums", one);
	}
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked);
	settle_releases(fx);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), >, asked);
}

/*
 * Review of pull request 190, finding 1: the stop of the module ends what a
 * page waits for of MusicBrainz at once, not when the request's time runs
 * out.
 */
typedef struct
{
	gboolean  done;
	guint     status;
} Sent;

static void
sent_done(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	Sent *sent = user_data;
	g_autoptr(GBytes) body = soup_session_send_and_read_finish(SOUP_SESSION(source), result, NULL);

	sent->done = TRUE;
}

static void
test_stop_prompt(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *url = NULL;
	g_autoptr(SoupMessage) message = NULL;
	AxisMetaTuning tuning;
	Sent sent;
	gint64 artist;
	gint64 deadline;
	gint64 stopped_us;
	guint asked;

	switch_music(fx, TRUE);
	/* A request's time is long: the stop must not wait for it. */
	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 60000;
	tuning.background_ms = 60000;
	axis_meta_set_tuning(fx->meta, &tuning);
	{
		AxisTestReply reply = get_as(fx, fx->admin, "/music/add?wait=1&q=Bo+Sample");

		axis_test_reply_clear(&reply);
	}
	artist = artist_of(fx, AXIS_TEST_MB_A1);
	g_assert_cmpint(artist, >, 0);
	asked = axis_test_musicbrainz_requests(fx->mb);
	axis_test_musicbrainz_hanging(fx->mb, 1);
	url = g_strdup_printf("http://127.0.0.1:%u/music/artists/%" G_GINT64_FORMAT, fx->port, artist);
	message = soup_message_new("GET", url);
	soup_message_headers_append(soup_message_get_request_headers(message), "Cookie", fx->admin);
	memset(&sent, 0, sizeof(sent));
	soup_session_send_and_read_async(fx->session, message, G_PRIORITY_DEFAULT, NULL, sent_done, &sent);
	/* The page's ask is with the stand-in, which does not answer. */
	deadline = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
	while (axis_test_musicbrainz_requests(fx->mb) == asked && g_get_monotonic_time() < deadline)
		g_main_context_iteration(NULL, FALSE);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked + 1);
	stopped_us = g_get_monotonic_time();
	axis_music_stop(fx->music);
	stopped_us = g_get_monotonic_time() - stopped_us;
	g_assert_cmpint(stopped_us, <, 5 * G_USEC_PER_SEC);
	deadline = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
	while (!sent.done && g_get_monotonic_time() < deadline)
		g_main_context_iteration(NULL, FALSE);
	g_assert_true(sent.done);
	/* A stop is not a failure to remember. */
	g_assert_false(axis_music_recent_failure(fx->music, AXIS_MUSIC_FAILED_ARTIST, artist, NULL, NULL, NULL));
}

/*
 * Review of pull request 190, finding 2: a viewer's visit to the title page
 * of an album asks MusicBrainz nothing, and shows what is stored; an
 * administrator's does ask.
 */
static void
test_viewer_title_stored(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;
	AxisTestReply reply;
	gint64 title;
	guint asked;

	switch_music(fx, TRUE);
	(void)find_copperfen(fx);
	/* The duo's remixes, stored by the search without their details. */
	title = title_of(fx, AXIS_TEST_MB_B8);
	g_assert_cmpint(title, >, 0);
	path = g_strdup_printf("/title/%" G_GINT64_FORMAT, title);
	asked = axis_test_musicbrainz_requests(fx->mb);
	reply = get_as(fx, fx->viewer, path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Copperfen Nights (Remixes)");
	assert_contains(reply.body, "Details of this album");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked);
	/* Not counted as viewed: the refresh does not ask about it either. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_title WHERE provider_id = '" AXIS_TEST_MB_B8 "'"
		" AND viewed_at IS NOT NULL"), ==, 0);
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), >, asked);
}

/*
 * Review of pull request 190, finding 3: the release chosen for an album
 * that MusicBrainz moved to another album (its row stored under that one
 * now) is as gone: the album needs attention, and its songs are counted
 * against its reference release, not that one.  And a release of another
 * album in Music cannot be chosen.
 */
static void
test_chosen_moved(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisAlbumFacts) facts = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *sql = NULL;
	AxisTestReply reply;
	gint64 album;
	gint64 other;
	gint64 deluxe;

	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	other = add_album(fx, title_of(fx, AXIS_TEST_MB_B8));
	settle_releases(fx);
	deluxe = release_of(fx, AXIS_TEST_MB_C2);
	path = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/release", album);
	form = g_strdup_printf("release=%" G_GINT64_FORMAT, deluxe);
	reply = post_as(fx, fx->admin, "/music", path, form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	/* Moved, as a refresh's upsert of it would. */
	sql = g_strdup_printf("UPDATE meta_music_release SET title_id = %" G_GINT64_FORMAT " WHERE mbid = '"
		AXIS_TEST_MB_C2 "'", title_of(fx, AXIS_TEST_MB_B8));
	axis_test_db_exec(fx->t->db, sql);
	g_assert_true(axis_music_get(fx->music, album, &facts, &error));
	g_assert_no_error(error);
	g_assert_cmpint(facts->chosen_release_id, ==, deluxe);
	g_assert_true(facts->chosen_gone);
	g_assert_true(facts->chosen_elsewhere);
	g_assert_cmpint(axis_album_derive(facts, NULL), ==, AXIS_ALBUM_ATTENTION);
	g_assert_cmpint(axis_album_counted_release(facts), ==, release_of(fx, AXIS_TEST_MB_C1));
	g_assert_cmpint(facts->tracks, ==, 12);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "The album </span><bdi>Copperfen Nights by Bo Sample</bdi><span> needs attention: "
		"MusicBrainz lists the release chosen for it under another album now.");
	axis_test_reply_clear(&reply);
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "Needs attention");
	assert_contains(reply.body, "MusicBrainz lists the release chosen for it under another album now");
	assert_contains(reply.body, "Use the reference release");
	/* (Its history still says that it was chosen.) */
	assert_contains(reply.body, "12 tracks, the reference release");
	assert_lacks(reply.body, "15 tracks, chosen by hand");
	axis_test_reply_clear(&reply);
	/* The other album does not count it as chosen either. */
	g_clear_pointer(&facts, axis_album_facts_free);
	g_assert_true(axis_music_get(fx->music, other, &facts, &error));
	g_assert_cmpint(facts->chosen_release_id, ==, 0);

	/* A release of another album in Music is refused, and nothing changes. */
	g_free(path);
	g_free(form);
	path = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/release", other);
	form = g_strdup_printf("release=%" G_GINT64_FORMAT, release_of(fx, AXIS_TEST_MB_C1));
	reply = post_as(fx, fx->admin, "/music", path, form);
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "That is not a release of this album.");
	axis_test_reply_clear(&reply);
	g_clear_pointer(&facts, axis_album_facts_free);
	g_assert_true(axis_music_get(fx->music, other, &facts, &error));
	g_assert_cmpint(facts->chosen_release_id, ==, 0);
}

/*
 * Review of pull request 190, finding 5: a failed ask of MusicBrainz is
 * remembered, and an administrator's next visits do not ask again before a
 * while; Try again asks now.  Of an artist's list on its page, and of an
 * album's releases by the job.
 */
static void
test_retry_later(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = NULL;
	g_autofree gchar *again = NULL;
	AxisTestReply reply;
	gint64 artist;
	gint64 album;
	guint asked;

	switch_music(fx, TRUE);
	reply = get_as(fx, fx->admin, "/music/add?wait=1&q=Bo+Sample");
	axis_test_reply_clear(&reply);
	artist = artist_of(fx, AXIS_TEST_MB_A1);
	page = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT, artist);
	again = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/fetch", artist);

	/* The artist's list: MusicBrainz fails. */
	axis_test_musicbrainz_failing(fx->mb, 1);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "MusicBrainz did not answer:");
	assert_contains(reply.body, ">Try again</button>");
	assert_contains(reply.body, "Try again asks now.");
	save_page("artist-failed.html", reply.body);
	axis_test_reply_clear(&reply);
	asked = axis_test_musicbrainz_requests(fx->mb);
	/* Opened again: not asked again; the failure and Try again shown. */
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "MusicBrainz did not answer:");
	assert_contains(reply.body, ">Try again</button>");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked);
	/* Try again: back to the page, which asks. */
	reply = post_as(fx, fx->admin, page, again, "");
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), page);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, page);
	assert_lacks(reply.body, "MusicBrainz did not answer:");
	assert_lacks(reply.body, ">Try again</button>");
	assert_contains(reply.body, "Add these albums");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), >, asked);

	/* An album's releases: the job fails each of its tries (answers that
	 * cannot be read: three 500s in a row would have the metadata layer
	 * hold MusicBrainz back for a while, Try again too). */
	start_jobs(fx);
	axis_test_musicbrainz_unreadable(fx->mb, 3);
	album = add_album(fx, title_of(fx, AXIS_TEST_MB_B1));
	g_assert_true(axis_test_wait_query(fx->t->db, "SELECT state::text FROM job WHERE kind = '"
		AXIS_MUSIC_RELEASES_KIND "'", "failed", AXIS_TEST_WAIT_MS));
	asked = axis_test_musicbrainz_requests(fx->mb);
	reply = album_page(fx, fx->admin, album);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "MusicBrainz did not answer when Axis asked for its releases:");
	assert_contains(reply.body, ">Try again</button>");
	assert_lacks(reply.body, "Getting its releases");
	save_page("album-failed.html", reply.body);
	axis_test_reply_clear(&reply);
	/* Not queued again by the visit, nor by the next. */
	g_assert_cmpint(query_int(fx, RELEASES_PENDING), ==, 0);
	reply = album_page(fx, fx->admin, album);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, RELEASES_PENDING), ==, 0);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked);
	/* A viewer sees the failure, without Try again. */
	reply = album_page(fx, fx->viewer, album);
	assert_contains(reply.body, "MusicBrainz did not answer when Axis asked for its releases:");
	assert_lacks(reply.body, "Try again");
	assert_no_action(reply.body);
	axis_test_reply_clear(&reply);
	/* Try again: queued, and fetched. */
	{
		g_autofree gchar *fetch = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/fetch", album);
		g_autofree gchar *back = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT, album);

		reply = post_as(fx, fx->admin, back, fetch, "");
		g_assert_cmpuint(reply.status, ==, 303);
		assert_contains(axis_test_reply_header(&reply, "Location"), "done=asking");
		axis_test_reply_clear(&reply);
	}
	settle_releases(fx);
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "12 tracks, the reference release");
	axis_test_reply_clear(&reply);

	/* After the wait, an administrator's visit asks again by itself. */
	axis_music_set_retry_wait_ms(fx->music, 200);
	axis_test_musicbrainz_failing(fx->mb, 1);
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_artist SET groups_fetched_at = NULL");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "MusicBrainz did not answer:");
	axis_test_reply_clear(&reply);
	g_usleep(300 * 1000);
	asked = axis_test_musicbrainz_requests(fx->mb);
	reply = get_as(fx, fx->admin, page);
	assert_lacks(reply.body, "MusicBrainz did not answer:");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), >, asked);
}

/* The two parts of Add music for "Copperfen Nights", as the page looks for
 * them. */
#define PART_PATH(what, words) "/music/add/results?part=" what "&q=" words
#define ARTISTS_PART PART_PATH("artists", "Copperfen%20Nights")
#define ALBUMS_PART  PART_PATH("albums", "Copperfen%20Nights")

#define BUSY_WORDS   "MusicBrainz is busy. Axis is asking again."
#define ENDED_WORDS  "MusicBrainz is still busy. Axis asked again for about a minute, and has stopped."

/* Looks for @path as a page does, every so often, until its answer no longer
 * says that it is to be looked for again. */
static AxisTestReply
poll_part(
	Fixture     *fx,
	const gchar *path
){
	const gint64 until = g_get_monotonic_time() + (gint64)AXIS_TEST_WAIT_MS * 1000;

	for (;;) {
		AxisTestReply reply = get_part(fx, fx->admin, path);

		g_assert_cmpuint(reply.status, ==, 200);
		if (strstr(reply.body, "hx-trigger=\"load") == NULL)
			return reply;
		axis_test_reply_clear(&reply);
		g_assert_cmpint(g_get_monotonic_time(), <, until);
		g_usleep(50 * 1000);
	}
}

/* How often @needle is in @text. */
static guint
occurrences(
	const gchar *text,
	const gchar *needle
){
	guint n = 0;

	for (text = strstr(text, needle); text != NULL; text = strstr(text + 1, needle))
		n++;
	return n;
}

/* A busy ask's pause and bound, shortened. */
static void
set_ask_times(
	Fixture *fx,
	guint    pause_ms,
	guint    bound_ms
){
	AxisMetaTuning tuning;

	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 3000;
	tuning.background_ms = 8000;
	tuning.music_ask_pause_ms = pause_ms;
	tuning.music_ask_bound_ms = bound_ms;
	axis_meta_set_tuning(fx->meta, &tuning);
}

/* Every request to MusicBrainz is turned away as busy, or those of @path
 * ("*": all; %NULL: none any more). */
static void
set_busy(
	Fixture     *fx,
	const gchar *path
){
	axis_test_musicbrainz_busy_zone(fx->mb, "global");
	g_atomic_pointer_set(&fx->mb->busy_path, (gpointer)path);
}

/* Until MusicBrainz was not asked for a while: how often it was in all. */
static guint
settled_requests(Fixture *fx)
{
	const gint64 until = g_get_monotonic_time() + (gint64)AXIS_TEST_WAIT_MS * 1000;
	guint before = 0;

	for (;;) {
		const guint now = axis_test_musicbrainz_requests(fx->mb);

		if (now > 0 && now == before)
			return now;
		before = now;
		g_assert_cmpint(g_get_monotonic_time(), <, until);
		g_usleep(700 * 1000);
	}
}

/*
 * Add music answers at once, whatever MusicBrainz does: with the artists and
 * the albums that Axis has stored, those in Music marked, and a line in each
 * part that looks for MusicBrainz's answer.  A second person's search joins
 * the first's: MusicBrainz is asked once for the artists and once for the
 * albums.  The answers then take the stored ones' place, with the profile
 * and the folder chosen meanwhile.
 */
static void
test_search_still_asking(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *second = NULL;
	g_autofree gchar *chosen = NULL;
	g_autofree gchar *with_choice = NULL;
	AxisTestReply reply;
	gint64 profile;
	guint asked;
	guint i;

	switch_music(fx, TRUE);
	(void)add_copperfen(fx);
	second = axis_web_auth_open_test_session(fx->auth, "second", AXIS_USER_ROLE_ADMIN);
	asked = axis_test_musicbrainz_requests(fx->mb);
	/* (Words that were not asked about yet.) */
	axis_test_musicbrainz_slow(fx->mb, 2, 1500);
	for (i = 0; i < 2; i++) {
		reply = get_as(fx, i == 0 ? fx->admin : second, "/music/add?q=Copperfen");
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "Asking MusicBrainz for artists.");
		assert_contains(reply.body, "Asking MusicBrainz for albums.");
		assert_contains(reply.body, "hx-get=\"/music/add/results?seen=asking&amp;q=Copperfen&amp;part=artists\"");
		assert_contains(reply.body, "hx-get=\"/music/add/results?seen=asking&amp;q=Copperfen&amp;part=albums\"");
		assert_contains(reply.body, "hx-swap=\"outerHTML\"");
		assert_contains(reply.body, "Axis has stored these albums already:");
		assert_contains(reply.body, "Copperfen Nights");
		assert_contains(reply.body, ">Wanted</");
		assert_contains(reply.body, "<noscript><input type=\"hidden\" name=\"wait\" value=\"1\"");
		assert_lacks(reply.body, "did not answer");
		assert_lacks(reply.body, "No album matches");
		assert_lacks(reply.body, "No artist of that name");
		assert_csp_clean(reply.body);
		save_page("add-asking.html", reply.body);
		axis_test_reply_clear(&reply);
	}
	/* While the line would say the same, nothing is sent. */
	reply = get_part(fx, fx->admin, PART_PATH("albums", "Copperfen") "&seen=asking");
	g_assert_cmpuint(reply.status, ==, 204);
	axis_test_reply_clear(&reply);

	reply = poll_part(fx, PART_PATH("artists", "Copperfen"));
	assert_contains(reply.body, "id=\"music-add-artists-ask\"");
	assert_contains(reply.body, "id=\"music-add-artists-found\"");
	assert_contains(reply.body, "hx-swap-oob=\"true\"");
	assert_contains(reply.body, "1 album in Music");
	assert_lacks(reply.body, "id=\"music-add-albums");
	assert_lacks(reply.body, "<h1");
	axis_test_reply_clear(&reply);
	profile = query_int(fx, "SELECT max(id) FROM music_profile");
	with_choice = g_strdup_printf(PART_PATH("albums", "Copperfen") "&profile=%" G_GINT64_FORMAT "&root=0", profile);
	chosen = g_strdup_printf("<option selected=\"selected\" value=\"%" G_GINT64_FORMAT "\"", profile);
	reply = poll_part(fx, with_choice);
	assert_contains(reply.body, "id=\"music-add-albums-found\"");
	assert_contains(reply.body, "hx-swap-oob=\"true\"");
	assert_contains(reply.body, "aria-label=\"Add Copperfen Nights (Remixes)\"");
	assert_contains(reply.body, chosen);
	assert_lacks(reply.body, "Axis has stored these");
	assert_lacks(reply.body, "<h1");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked + 2);
	/* The second person's page gets the same outcome, and a search for the
	 * same words soon after is given it. */
	reply = get_part(fx, second, PART_PATH("albums", "Copperfen"));
	assert_contains(reply.body, "aria-label=\"Add Copperfen Nights (Remixes)\"");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/add?q=Copperfen");
	assert_contains(reply.body, "aria-label=\"Add Copperfen Nights (Remixes)\"");
	assert_lacks(reply.body, "Asking MusicBrainz");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked + 2);

	/* An administrator's alone, and only for words. */
	reply = get_part(fx, fx->viewer, ARTISTS_PART);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = get_part(fx, fx->admin, "/music/add/results");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	/* A part that Axis was never asked for begins nothing by itself. */
	reply = get_part(fx, fx->admin, PART_PATH("albums", "Orchard"));
	assert_contains(reply.body, "Axis no longer has MusicBrainz&#39;s answer to this search.");
	assert_contains(reply.body, ">Try again</button>");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked + 2);
}

/*
 * MusicBrainz is busy past the tries of one look-up: the part says so
 * calmly, the page needs no second Find, and the results come when
 * MusicBrainz has time.  Read without script the same search ends in the
 * page itself.
 */
static void
test_search_busy(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	const gint64 until = g_get_monotonic_time() + (gint64)AXIS_TEST_WAIT_MS * 1000;
	gboolean said = FALSE;
	guint asked;

	switch_music(fx, TRUE);
	set_ask_times(fx, 100, 60000);
	set_busy(fx, "*");
	reply = get_as(fx, fx->admin, "/music/add?q=Copperfen+Nights");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "Try again");
	axis_test_reply_clear(&reply);
	while (!said) {
		g_assert_cmpint(g_get_monotonic_time(), <, until);
		g_usleep(50 * 1000);
		reply = get_part(fx, fx->admin, ALBUMS_PART "&seen=asking");
		said = reply.status == 200;
		if (said) {
			assert_contains(reply.body, BUSY_WORDS);
			assert_contains(reply.body, "seen=busy");
			assert_contains(reply.body, "hx-trigger=\"load");
			assert_lacks(reply.body, "Try again");
			assert_lacks(reply.body, "No album matches");
			/* (Its line alone: what is on the page stays.) */
			assert_lacks(reply.body, "hx-swap-oob");
		}
		axis_test_reply_clear(&reply);
	}
	reply = get_part(fx, fx->admin, ALBUMS_PART "&seen=busy");
	g_assert_cmpuint(reply.status, ==, 204);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/add?q=Copperfen+Nights");
	assert_contains(reply.body, BUSY_WORDS);
	save_page("add-busy.html", reply.body);
	axis_test_reply_clear(&reply);
	set_busy(fx, NULL);
	reply = poll_part(fx, ALBUMS_PART);
	assert_contains(reply.body, "aria-label=\"Add Copperfen Nights\"");
	assert_lacks(reply.body, "busy");
	axis_test_reply_clear(&reply);

	/* Without script: busy within the tries of one look-up, and the results
	 * in the page. */
	reply = poll_part(fx, ARTISTS_PART);
	axis_test_reply_clear(&reply);
	asked = settled_requests(fx);
	axis_test_musicbrainz_busy_pattern(fx->mb, "xx.xx.");
	reply = get_as(fx, fx->admin, "/music/add?wait=1&q=Tidewater");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<form id=\"music-add\"");
	assert_lacks(reply.body, "busy");
	assert_lacks(reply.body, "Asking MusicBrainz");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked + 6);
}

/*
 * MusicBrainz stays busy: Axis stops at the bound, says so with the button
 * Try again, and asks nothing more until it is pressed, by a page's looks or
 * otherwise; Try again asks anew, and finds.
 */
static void
test_search_busy_bound(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	guint asked;

	switch_music(fx, TRUE);
	set_ask_times(fx, 50, 1500);
	set_busy(fx, "*");
	reply = get_as(fx, fx->admin, "/music/add?q=Copperfen+Nights");
	axis_test_reply_clear(&reply);
	reply = poll_part(fx, ARTISTS_PART);
	assert_contains(reply.body, ENDED_WORDS);
	axis_test_reply_clear(&reply);
	reply = poll_part(fx, ALBUMS_PART);
	assert_contains(reply.body, ENDED_WORDS);
	assert_contains(reply.body, ">Try again</button>");
	assert_contains(reply.body, "name=\"again\" value=\"1\"");
	assert_contains(reply.body, "hx-get=\"/music/add/results\"");
	assert_contains(reply.body, "action=\"/music/add\"");
	assert_lacks(reply.body, "No album matches");
	axis_test_reply_clear(&reply);
	asked = settled_requests(fx);
	/* (More than one look-up each, of at most 6 tries.) */
	g_assert_cmpuint(asked, >, 12);
	reply = get_part(fx, fx->admin, ALBUMS_PART);
	assert_contains(reply.body, ENDED_WORDS);
	axis_test_reply_clear(&reply);
	g_usleep(300 * 1000);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked);

	set_busy(fx, NULL);
	reply = get_part(fx, fx->admin, ALBUMS_PART "&again=1");
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	reply = poll_part(fx, ALBUMS_PART);
	assert_contains(reply.body, "aria-label=\"Add Copperfen Nights\"");
	axis_test_reply_clear(&reply);
	/* The albums' button asked for the albums alone. */
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked + 1);
}

/* Neither part waits for the other: with MusicBrainz busy for the artists
 * alone, the albums come, and the artists' part still says that it is
 * asking again. */
static void
test_search_parts_apart(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	switch_music(fx, TRUE);
	set_ask_times(fx, 100, 60000);
	set_busy(fx, "/ws/2/artist");
	reply = get_as(fx, fx->admin, "/music/add?q=Copperfen+Nights");
	axis_test_reply_clear(&reply);
	reply = poll_part(fx, ALBUMS_PART);
	assert_contains(reply.body, "aria-label=\"Add Copperfen Nights\"");
	axis_test_reply_clear(&reply);
	reply = get_part(fx, fx->admin, ARTISTS_PART);
	assert_contains(reply.body, "hx-trigger=\"load");
	assert_lacks(reply.body, "Try again");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/add?q=Copperfen+Nights");
	assert_contains(reply.body, "aria-label=\"Add Copperfen Nights\"");
	assert_contains(reply.body, "part=artists\"");
	assert_lacks(reply.body, "part=albums\"");
	axis_test_reply_clear(&reply);
}

/* A page that was closed asks nothing more: the next look-up begins only
 * when a page looks for the outcome. */
static void
test_search_page_closed(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	guint asked;

	switch_music(fx, TRUE);
	set_ask_times(fx, 50, 60000);
	set_busy(fx, "*");
	reply = get_as(fx, fx->admin, "/music/add?q=Copperfen+Nights");
	axis_test_reply_clear(&reply);
	asked = settled_requests(fx);
	g_assert_cmpuint(asked, <=, 12);
	g_usleep(500 * 1000);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked);
	reply = get_part(fx, fx->admin, ALBUMS_PART);
	assert_contains(reply.body, BUSY_WORDS);
	axis_test_reply_clear(&reply);
	asked = settled_requests(fx);
	g_assert_cmpuint(asked, >, 12);

	/* A page that looks again only after the bound (a hidden tab) is told
	 * that Axis has stopped, and begins nothing. */
	set_ask_times(fx, 50, 100);
	reply = get_part(fx, fx->admin, ALBUMS_PART);
	assert_contains(reply.body, ENDED_WORDS);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(settled_requests(fx), ==, asked);

	/* And one that looks before the pause is over begins nothing yet. */
	set_ask_times(fx, 60000, 600000);
	reply = get_as(fx, fx->admin, "/music/add?q=Saltmere");
	axis_test_reply_clear(&reply);
	asked = settled_requests(fx);
	reply = get_part(fx, fx->admin, PART_PATH("albums", "Saltmere"));
	assert_contains(reply.body, BUSY_WORDS);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(settled_requests(fx), ==, asked);
}

/* The pauses between the look-ups grow: 200 ms, then twice as long each
 * time, make 4 or 5 look-ups in 3 seconds, not 7. */
static void
test_search_pauses_grow(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	switch_music(fx, TRUE);
	set_ask_times(fx, 200, 3000);
	set_busy(fx, "*");
	reply = get_search(fx, fx->admin, "/search?q=Copperfen&kind=music", "search-results", NULL);
	axis_test_reply_clear(&reply);
	reply = poll_part(fx, "/search/music?kind=music&q=Copperfen");
	assert_contains(reply.body, ENDED_WORDS);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), >=, 12);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), <=, 30);
}

/* What Axis has stored of "Artist - Album": the artists by the artist's
 * name, the albums by the title, of that artist alone; and what MusicBrainz
 * names too is shown once. */
static void
test_search_stored(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *link = NULL;

	switch_music(fx, TRUE);
	(void)add_copperfen(fx);
	link = g_strdup_printf("href=\"/music/artists/%" G_GINT64_FORMAT "\"", artist_of(fx, AXIS_TEST_MB_A1));
	set_busy(fx, "*");
	reply = get_as(fx, fx->admin, "/music/add?q=Bo+Sample+-+Copperfen");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Axis has stored these artists already:");
	assert_contains(reply.body, link);
	assert_contains(reply.body, "aria-label=\"Add Copperfen Nights (Remixes)\"");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/add?q=Nobody+Example+-+Copperfen");
	assert_lacks(reply.body, link);
	assert_lacks(reply.body, "aria-label=\"Add Copperfen Nights (Remixes)\"");
	assert_lacks(reply.body, "Axis has stored these");
	axis_test_reply_clear(&reply);
	set_busy(fx, NULL);
	reply = get_as(fx, fx->admin, "/music/add?wait=1&q=Bo+Sample");
	g_assert_cmpuint(occurrences(reply.body, link), ==, 1);
	g_assert_cmpuint(occurrences(reply.body, "aria-label=\"Add Copperfen Nights (Remixes)\""), ==, 1);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/search?wait=1&kind=music&q=Bo+Sample");
	assert_lacks(reply.body, "Asking MusicBrainz");
	g_assert_cmpuint(occurrences(reply.body, link), ==, 1);
	axis_test_reply_clear(&reply);
}

/* A failure that no page had yet is shown to the first that comes, with
 * nothing asked: a reload after the look-up ended.  The page after that asks
 * again. */
static void
test_search_failed_unseen(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	guint asked;

	switch_music(fx, TRUE);
	set_ask_times(fx, 1000, 100);
	set_busy(fx, "*");
	reply = get_as(fx, fx->admin, "/music/add?q=Saltmere");
	axis_test_reply_clear(&reply);
	asked = settled_requests(fx);
	set_busy(fx, NULL);
	reply = get_as(fx, fx->admin, "/music/add?q=Saltmere");
	assert_contains(reply.body, ENDED_WORDS);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked);
	reply = get_as(fx, fx->admin, "/music/add?wait=1&q=Saltmere");
	assert_lacks(reply.body, ENDED_WORDS);
	assert_contains(reply.body, "<form id=\"music-add\"");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked + 2);
}

/* MusicBrainz asks this address to wait: said as that, at once, with what to
 * do, and nothing is asked in vain. */
static void
test_search_asked_to_wait(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	switch_music(fx, TRUE);
	axis_test_musicbrainz_busy_zone(fx->mb, "a made-up address");
	axis_test_musicbrainz_busy(fx->mb, 0, 1, 30);
	reply = get_as(fx, fx->admin, "/music/add?wait=1&q=Copperfen+Nights");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "MusicBrainz did not answer: MusicBrainz");
	assert_contains(reply.body, "asked Axis to wait");
	assert_contains(reply.body, "Try again in a minute.");
	assert_contains(reply.body, ">Try again</button>");
	assert_lacks(reply.body, BUSY_WORDS);
	assert_lacks(reply.body, "within 4 s");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, 1);
}

/* No connection to MusicBrainz: said as that. */
static void
test_search_no_connection(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	switch_music(fx, TRUE);
	/* (Another stand-in, at another port: nobody listens at the first's.) */
	axis_test_plex_free(fx->mb->api);
	fx->mb->api = axis_test_plex_new();
	reply = get_as(fx, fx->admin, "/music/add?wait=1&q=Copperfen+Nights");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Axis could not open a connection to MusicBrainz. Check the server");
	assert_lacks(reply.body, "No album matches");
	axis_test_reply_clear(&reply);
}

/*
 * An artist's list that takes longer than the page waits: the page says that
 * MusicBrainz is still being asked, in a part that asks for nothing itself
 * and has the page drawn again once the list is there; the list was asked
 * for once.
 */
static void
test_artist_still_asking(Fixture *fx, gconstpointer data)
{
	const gint64 until = g_get_monotonic_time() + (gint64)AXIS_TEST_WAIT_MS * 1000;
	g_autofree gchar *page = NULL;
	g_autofree gchar *part = NULL;
	g_autofree gchar *get = NULL;
	AxisTestReply reply;
	gint64 artist;
	guint pages;
	gboolean again = TRUE;

	switch_music(fx, TRUE);
	reply = get_as(fx, fx->admin, "/music/add?wait=1&q=Bo+Sample");
	axis_test_reply_clear(&reply);
	artist = artist_of(fx, AXIS_TEST_MB_A1);
	page = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT, artist);
	part = g_strdup_printf("%s/fetching", page);
	get = g_strdup_printf("hx-get=\"%s\"", part);
	pages = axis_test_plex_count(fx->mb->api, "/ws/2/release-group");

	axis_music_set_page_wait_ms(fx->music, 100);
	axis_test_musicbrainz_slow(fx->mb, 1, 1000);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Still asking MusicBrainz for the artist");
	assert_contains(reply.body, get);
	assert_contains(reply.body, "hx-trigger=\"every 2s\"");
	assert_lacks(reply.body, "MusicBrainz lists no album");
	assert_lacks(reply.body, "did not answer");
	assert_csp_clean(reply.body);
	save_page("artist-asking.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_part(fx, fx->admin, part);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, get);
	g_assert_null(axis_test_reply_header(&reply, "HX-Refresh"));
	axis_test_reply_clear(&reply);
	while (again) {
		g_assert_cmpint(g_get_monotonic_time(), <, until);
		g_usleep(50 * 1000);
		reply = get_part(fx, fx->admin, part);
		again = axis_test_reply_header(&reply, "HX-Refresh") == NULL;
		axis_test_reply_clear(&reply);
	}
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "Add these albums");
	assert_lacks(reply.body, "Still asking");
	axis_test_reply_clear(&reply);
	/* (The fixtures' list has three pages.) */
	g_assert_cmpuint(axis_test_plex_count(fx->mb->api, "/ws/2/release-group"), ==, pages + 3);
	reply = get_part(fx, fx->viewer, part);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
}

/* Axis stops while a search waits for an answer that does not come: the
 * look-up ends with it, and not when its time runs out. */
static void
test_search_stopped(Fixture *fx, gconstpointer data)
{
	AxisMetaTuning tuning;
	AxisTestReply reply;
	gint64 before;

	switch_music(fx, TRUE);
	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 30000;
	axis_meta_set_tuning(fx->meta, &tuning);
	axis_test_musicbrainz_hanging(fx->mb, 2);
	reply = get_as(fx, fx->admin, "/music/add?q=Copperfen+Nights");
	assert_contains(reply.body, "Asking MusicBrainz for albums.");
	axis_test_reply_clear(&reply);
	before = g_get_monotonic_time();
	axis_meta_stop(fx->meta);
	g_assert_cmpint(g_get_monotonic_time() - before, <, 10 * G_USEC_PER_SEC);
}

/*
 * Review of pull request 190, finding 6: Artists lists the artists of the
 * albums in Music as their credits are now.  The last album of an artist
 * removed: it is not listed, and has no row.  A refresh that moves an
 * album's credit to another artist: the new one is listed, the old one not,
 * and the next change gives the new one a row.
 */
static void
test_artists_settled(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *remove = NULL;
	g_autofree gchar *sql = NULL;
	AxisTestReply reply;
	gint64 album;
	gint64 duo;

	switch_music(fx, TRUE);
	reply = get_as(fx, fx->admin, "/music/add?wait=1&q=Bo+Sample");
	axis_test_reply_clear(&reply);
	duo = artist_of(fx, AXIS_TEST_MB_A2);
	g_assert_cmpint(duo, >, 0);
	album = add_copperfen(fx);
	reply = get_as(fx, fx->admin, "/music/artists");
	assert_contains(reply.body, "folk singer from Example Bay");
	axis_test_reply_clear(&reply);

	remove = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/remove", album);
	reply = post_as(fx, fx->admin, remove, remove, "confirm=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_artist"), ==, 0);
	/* (Its page's part, if it was open: the page is drawn again.) */
	{
		g_autofree gchar *part = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/fetching", album);

		reply = get_part(fx, fx->admin, part);
		g_assert_cmpuint(reply.status, ==, 200);
		g_assert_cmpstr(axis_test_reply_header(&reply, "HX-Refresh"), ==, "true");
		axis_test_reply_clear(&reply);
	}
	reply = get_as(fx, fx->admin, "/music/artists");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "folk singer from Example Bay");
	save_page("artists-none.html", reply.body);
	axis_test_reply_clear(&reply);

	/* Added again; then a refresh credits the album to the duo (it stores
	 * the credits again: a delete and an insert). */
	album = add_album(fx, title_of(fx, AXIS_TEST_MB_B1));
	settle_releases(fx);
	g_free(sql);
	sql = g_strdup_printf("DELETE FROM meta_music_credit WHERE title_id = %" G_GINT64_FORMAT, title_of(fx,
		AXIS_TEST_MB_B1));
	axis_test_db_exec(fx->t->db, sql);
	g_free(sql);
	sql = g_strdup_printf("INSERT INTO meta_music_credit (title_id, position, artist_id) VALUES (%" G_GINT64_FORMAT
		", 0, %" G_GINT64_FORMAT ")", title_of(fx, AXIS_TEST_MB_B1), duo);
	axis_test_db_exec(fx->t->db, sql);
	reply = get_as(fx, fx->admin, "/music/artists");
	assert_contains(reply.body, "made-up synth duo");
	assert_lacks(reply.body, "folk singer from Example Bay");
	save_page("artists.html", reply.body);
	axis_test_reply_clear(&reply);
	/* The next change settles the rows: the duo has one, the singer none. */
	(void)add_album(fx, title_of(fx, AXIS_TEST_MB_B8));
	g_free(sql);
	sql = g_strdup_printf("SELECT count(*) FROM music_artist WHERE artist_id = %" G_GINT64_FORMAT, duo);
	g_assert_cmpint(query_int(fx, sql), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_artist m JOIN meta_music_artist a ON a.id = m.artist_id"
		" WHERE a.mbid = '" AXIS_TEST_MB_A1 "'"), ==, 0);
}

/*
 * Review of pull request 190, finding 9: an artist's "Add these albums"
 * adds only that artist's albums: an album of another artist among the
 * ticked ones is refused, and none is added.
 */
static void
test_artist_add_own_only(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = NULL;
	g_autofree gchar *action = NULL;
	g_autofree gchar *form = NULL;
	AxisTestReply reply;
	gint64 artist;

	switch_music(fx, TRUE);
	(void)find_copperfen(fx);
	artist = open_bo_sample(fx);
	g_assert_cmpint(title_of(fx, AXIS_TEST_MB_B8), >, 0);
	page = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT, artist);
	action = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/add", artist);
	/* The duo's album alone, and with one of the singer's. */
	form = g_strdup_printf("profile=0&root=0&album-%" G_GINT64_FORMAT "=yes", title_of(fx, AXIS_TEST_MB_B8));
	reply = post_as(fx, fx->admin, page, action, form);
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "An album ticked is not one of this artist");
	axis_test_reply_clear(&reply);
	g_free(form);
	form = g_strdup_printf("profile=0&root=0&album-%" G_GINT64_FORMAT "=yes&album-%" G_GINT64_FORMAT "=yes",
		title_of(fx, AXIS_TEST_MB_B1), title_of(fx, AXIS_TEST_MB_B8));
	reply = post_as(fx, fx->admin, page, action, form);
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_RELEASES_KIND "'"), ==, 0);
	/* A title that is no album of anyone's, too. */
	reply = post_as(fx, fx->admin, page, action, "profile=0&root=0&album-999999=yes");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	/* The singer's own: added. */
	g_free(form);
	form = g_strdup_printf("profile=0&root=0&album-%" G_GINT64_FORMAT "=yes", title_of(fx, AXIS_TEST_MB_B1));
	reply = post_as(fx, fx->admin, page, action, form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 1);
}

/* Copperfen Nights added with a Music folder, and its releases fetched: the
 * album's id. */
static gint64
add_copperfen_with_folder(Fixture *fx)
{
	gint64 root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "music", AXIS_MEDIA_MUSIC);
	g_autofree gchar *form = NULL;
	AxisTestReply reply;
	const gchar *location;
	gint64 title = find_copperfen(fx);
	gint64 album;

	form = g_strdup_printf("profile=0&root=%" G_GINT64_FORMAT "&title=%" G_GINT64_FORMAT, root, title);
	reply = post_as(fx, fx->admin, "/music/add", "/music/albums", form);
	g_assert_cmpuint(reply.status, ==, 303);
	location = axis_test_reply_header(&reply, "Location");
	album = g_ascii_strtoll(location + strlen("/music/albums/"), NULL, 10);
	g_assert_cmpint(album, >, 0);
	axis_test_reply_clear(&reply);
	settle_releases(fx);
	/* The jobs stop here: a search asked for stays queued, to be seen. */
	axis_job_queue_stop(fx->jobs, 10000);
	g_assert_true(axis_job_queue_wait_threads(fx->jobs, AXIS_TEST_WAIT_MS));
	g_clear_object(&fx->jobs);
	return album;
}

/*
 * Task 2.4 (stage 1b): an album's search on its page.  The row of actions
 * holds Album settings, then Search now (the card's one filled button) and
 * Search by hand, the switch, and Remove last; the Search card says it was
 * not searched yet, and the Blocklist card is empty.  Search now queues one
 * search at a person's priority and says so; again, it says one is in hand.
 * Search by hand opens its page.  What a search found is listed with its
 * verdicts, an indexer's words escaped; a release on the blocklist is taken
 * off it, and the history says so.  A viewer sees the Search card, no
 * action and no blocklist.
 */
static void
test_album_search(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *page = NULL;
	g_autofree gchar *search = NULL;
	g_autofree gchar *manual = NULL;
	g_autofree gchar *key = NULL;
	const gchar *row;
	const gchar *settings;
	const gchar *now;
	const gchar *hand;
	const gchar *stop;
	const gchar *danger;
	gint64 album;
	gint64 entry;

	(void)data;
	switch_music(fx, TRUE);
	album = add_copperfen_with_folder(fx);
	/* Nothing is searched at the add. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "'"), ==, 0);
	page = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT, album);
	search = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/search", album);
	manual = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/manual", album);
	reply = album_page(fx, fx->admin, album);
	g_assert_cmpuint(reply.status, ==, 200);
	row = strstr(reply.body, "class=\"actions");
	g_assert_nonnull(row);
	settings = strstr(row, ">Album settings</a>");
	now = strstr(row, ">Search now</button>");
	hand = strstr(row, ">Search by hand</button>");
	stop = strstr(row, ">Stop looking</button>");
	danger = strstr(row, ">Remove</a>");
	g_assert_nonnull(settings);
	g_assert_nonnull(now);
	g_assert_nonnull(hand);
	g_assert_nonnull(stop);
	g_assert_nonnull(danger);
	g_assert_true(settings < now && now < hand && hand < stop && stop < danger);
	{
		g_autofree gchar *action = g_strdup_printf("action=\"%s\"", search);
		g_autofree gchar *by_hand = g_strdup_printf("action=\"%s\"", manual);

		assert_contains(row, action);
		assert_contains(row, by_hand);
	}
	/* One filled button in the row: Search now. */
	{
		g_autofree gchar *part = g_strndup(row, (gsize)(danger - row));
		const gchar *first = strstr(part, "button-primary");

		g_assert_nonnull(first);
		g_assert_true(first < part + (now - row));
		g_assert_null(strstr(first + 1, "button-primary"));
	}
	assert_contains(reply.body, "id=\"search\"");
	assert_contains(reply.body, "Not searched yet.");
	assert_contains(reply.body, "id=\"blocklist\"");
	assert_contains(reply.body, "No release of this album is on the blocklist.");
	assert_csp_clean(reply.body);
	save_page("album-search.html", reply.body);
	axis_test_reply_clear(&reply);

	/* Search now: queued at a person's priority, and said. */
	reply = post_as(fx, fx->admin, page, search, "");
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=search-queued");
	assert_contains(axis_test_reply_header(&reply, "Location"), "#search");
	axis_test_reply_clear(&reply);
	key = g_strdup_printf("SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "' AND dedupe_key ="
		" '" AXIS_MUSIC_SEARCH_KEY_PREFIX "%" G_GINT64_FORMAT "' AND priority = 10 AND state = 'queued'", album);
	g_assert_cmpint(query_int(fx, key), ==, 1);
	{
		g_autofree gchar *done = g_strdup_printf("%s?done=search-queued", page);

		reply = get_as(fx, fx->admin, done);
		assert_contains(reply.body, "Axis is searching the indexers for this album.");
		assert_contains(reply.body, ">Searching</span>");
		save_page("album-searching.html", reply.body);
		axis_test_reply_clear(&reply);
	}
	/* Again: one is in hand, nothing new. */
	reply = post_as(fx, fx->admin, page, search, "");
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=search-in-hand");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "'"), ==, 1);
	{
		g_autofree gchar *done = g_strdup_printf("%s?done=search-in-hand", page);

		reply = get_as(fx, fx->admin, done);
		assert_contains(reply.body, "A search of this album is queued or running already");
		axis_test_reply_clear(&reply);
	}
	axis_test_db_exec(fx->t->db, "DELETE FROM job WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "'");

	/* Search by hand: its page. */
	reply = post_as(fx, fx->admin, page, manual, "level=album&item=0");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "'"
		" AND dedupe_key LIKE '%:list'"), ==, 1);
	{
		g_autofree gchar *path = g_strdup_printf("%s?level=album&item=0", manual);

		reply = get_as(fx, fx->admin, path);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "Copperfen Nights by Bo Sample");
		assert_csp_clean(reply.body);
		save_page("album-manual.html", reply.body);
		axis_test_reply_clear(&reply);
	}

	/* What a search found, with an indexer's hostile words. */
	{
		g_autofree gchar *sql = g_strdup_printf("WITH s AS (INSERT INTO music_search (album_id, cause, finished_at,"
			" outcome, outcome_text, n_sources, n_found) VALUES (%" G_GINT64_FORMAT ", 'scheduled', now(),"
			" 'none_acceptable', 'Nothing acceptable was found.', 1, 1) RETURNING id)"
			" INSERT INTO music_candidate (search_id, position, release_id, source_id, name, protocol, size_bytes,"
			" indexer, name_key, quality, match, match_text, accepted, safety) SELECT s.id, 0, 1, 1,"
			" '<b>Bo Sample</b> - Copperfen Nights (2019) [FLAC]', 'usenet', 300000000, 'NewsOwl',"
			" 'bo sample copperfen nights 2019 flac', 'FLAC', 'none', 'it is not this album <i>made up</i>', false,"
			" true FROM s", album);

		axis_test_db_exec(fx->t->db, sql);
	}
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "Nothing acceptable was found.");
	assert_contains(reply.body, "&lt;b&gt;Bo Sample&lt;/b&gt; - Copperfen Nights (2019) [FLAC]");
	assert_contains(reply.body, "it is not this album &lt;i&gt;made up&lt;/i&gt;");
	assert_lacks(reply.body, "<b>Bo Sample</b>");
	assert_lacks(reply.body, "<i>made up</i>");
	assert_contains(reply.body, ">FLAC</td>");
	save_page("album-found.html", reply.body);
	axis_test_reply_clear(&reply);

	/* A release on the blocklist, taken off it. */
	{
		g_autofree gchar *sql = g_strdup_printf("INSERT INTO music_blocklist (album_id, key, name_key, release_name,"
			" reason, created_by) VALUES (%" G_GINT64_FORMAT ", 'name:bo sample copperfen nights 2019 mp3 v0',"
			" 'bo sample copperfen nights 2019 mp3 v0', 'Bo Sample - Copperfen Nights (2019) [MP3 V0]', 'blocked',"
			" 'root')", album);

		axis_test_db_exec(fx->t->db, sql);
	}
	entry = query_int(fx, "SELECT id FROM music_blocklist");
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "Bo Sample - Copperfen Nights (2019) [MP3 V0]");
	assert_contains(reply.body, ">Take it off the blocklist</button>");
	{
		g_autofree gchar *action = g_strdup_printf("action=\"/music/albums/%" G_GINT64_FORMAT "/blocklist/%"
			G_GINT64_FORMAT "/remove\"", album, entry);

		assert_contains(reply.body, action);
	}
	save_page("album-blocklist.html", reply.body);
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *action = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/blocklist/%" G_GINT64_FORMAT
			"/remove", album, entry);
		g_autofree gchar *again = NULL;

		reply = post_as(fx, fx->admin, page, action, "");
		g_assert_cmpuint(reply.status, ==, 303);
		assert_contains(axis_test_reply_header(&reply, "Location"), "done=unblocked");
		axis_test_reply_clear(&reply);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_blocklist"), ==, 0);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'unblocked' AND by_user = 'root'"),
			==, 1);
		again = g_strdup_printf("%s?done=unblocked", page);
		reply = get_as(fx, fx->admin, again);
		assert_contains(reply.body, "Taken off the blocklist: a search may take that release again.");
		axis_test_reply_clear(&reply);
		/* Twice: not on it any more. */
		reply = post_as(fx, fx->admin, page, action, "");
		g_assert_cmpuint(reply.status, ==, 404);
		axis_test_reply_clear(&reply);
	}

	/* A viewer: the Search card, no action, no blocklist. */
	reply = album_page(fx, fx->viewer, album);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "id=\"search\"");
	assert_lacks(reply.body, "id=\"blocklist\"");
	assert_lacks(reply.body, "Search now");
	assert_no_action(reply.body);
	axis_test_reply_clear(&reply);
}

/* @pattern with its "{id}" replaced by @id. */
static gchar *
with_id(
	const gchar *pattern,
	const gchar *id
){
	g_auto(GStrv) parts = g_strsplit(pattern, "{id}", 2);

	return g_strjoin(id, parts[0], parts[1], NULL);
}

/* Each POST of Music's, with what its form holds. */
static const struct
{
	const gchar *path;	/* {id}: the album's or the artist's id */
	const gchar *form;
	gboolean     artist;
} posts[] = {
	{ "/music/albums/{id}/edit", "profile=1&root=0", FALSE },
	{ "/music/albums/{id}/switch", "on=no", FALSE },
	{ "/music/albums/{id}/release", "release=0", FALSE },
	{ "/music/albums/{id}/remove", "confirm=yes", FALSE },
	/* Task 3.12: Remove and recycle its files. */
	{ "/music/albums/{id}/remove-files", "confirm=yes&digest=0123456789abcdef0123456789abcdef"
	  "0123456789abcdef0123456789abcdef", FALSE },
	{ "/music/albums/{id}/fetch", "", FALSE },
	{ "/music/artists/{id}/add", "profile=0&root=0&album-1=yes", TRUE },
	{ "/music/artists/{id}/ticks", "profile=0&root=0&tick=0-all", TRUE },
	{ "/music/artists/{id}/fetch", "", TRUE },
	/* Stage 1b: Search now, the blocklist, and Search by hand with its grab
	 * by hand, by force and its Block this release. */
	{ "/music/albums/{id}/search", "", FALSE },
	{ "/music/albums/{id}/blocklist/1/remove", "", FALSE },
	{ "/music/albums/{id}/manual", "level=album&item=0", FALSE },
	{ "/music/albums/{id}/manual/grab", "level=album&item=0&candidate=1", FALSE },
	{ "/music/albums/{id}/manual/force", "level=album&item=0&candidate=1", FALSE },
	{ "/music/albums/{id}/manual/block", "level=album&item=0&candidate=1", FALSE },
	/* Stage 1c: File these songs, a held download's answer. */
	{ "/music/albums/{id}/file-held", "confirm=yes&import=1&question=0123456789abcdef0123456789abcdef", FALSE },
	/* Retry the import, of a held download filing does not answer. */
	{ "/music/albums/{id}/retry-held", "import=1", FALSE },
};

/*
 * Review of pull request 190, finding 10: the refusals.  A viewer's post to
 * each of Music's forms is refused, and changes nothing; an
 * administrator's without the page's token is refused, and changes
 * nothing; an address whose id is not one is not found; and a viewer's
 * visit to an album whose releases were never fetched asks nothing and
 * queues nothing.
 */
static void
test_refusals(Fixture *fx, gconstpointer data)
{
	static const gchar *const bad[] = { "abc", "0", "-1", "12345678901234567890", NULL };
	g_autofree gchar *album_text = NULL;
	g_autofree gchar *artist_text = NULL;
	AxisTestReply reply;
	gint64 album;
	gint64 artist;
	guint asked;
	guint i;
	guint j;

	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	artist = artist_of(fx, AXIS_TEST_MB_A1);
	album_text = g_strdup_printf("%" G_GINT64_FORMAT, album);
	artist_text = g_strdup_printf("%" G_GINT64_FORMAT, artist);

	for (i = 0; i < G_N_ELEMENTS(posts); i++) {
		g_autofree gchar *path = with_id(posts[i].path, posts[i].artist ? artist_text : album_text);

		/* A viewer's, with a token of their own. */
		reply = post_as(fx, fx->viewer, "/music", path, posts[i].form);
		if (reply.status != 403)
			g_error("a viewer's POST %s: %u", path, reply.status);
		axis_test_reply_clear(&reply);
		/* An administrator's without the page's token. */
		reply = post_as(fx, fx->admin, NULL, path, posts[i].form);
		if (reply.status != 403)
			g_error("an administrator's POST %s without the token: %u", path, reply.status);
		axis_test_reply_clear(&reply);
		/* An id that is not one. */
		for (j = 0; bad[j] != NULL; j++) {
			g_autofree gchar *wrong = with_id(posts[i].path, bad[j]);

			reply = post_as(fx, fx->admin, "/music", wrong, posts[i].form);
			if (reply.status != 404)
				g_error("POST %s: %u", wrong, reply.status);
			axis_test_reply_clear(&reply);
		}
	}
	{
		g_autofree gchar *add = g_strdup_printf("profile=0&root=0&title=%" G_GINT64_FORMAT, title_of(fx,
			AXIS_TEST_MB_B8));

		reply = post_as(fx, fx->viewer, "/music", "/music/settings", "naming=year-album");
		g_assert_cmpuint(reply.status, ==, 403);
		axis_test_reply_clear(&reply);
		reply = post_as(fx, fx->admin, NULL, "/music/settings", "naming=year-album");
		g_assert_cmpuint(reply.status, ==, 403);
		axis_test_reply_clear(&reply);
		reply = post_as(fx, fx->admin, NULL, "/music/albums", add);
		g_assert_cmpuint(reply.status, ==, 403);
		axis_test_reply_clear(&reply);
	}
	/* Nothing changed. */
	g_assert_cmpint(axis_music_naming_get(fx->music), ==, AXIS_MUSIC_NAMING_ALBUM_YEAR);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE get_missing AND chosen_release_id IS NULL"
		" AND profile_id = (SELECT id FROM music_profile WHERE name = 'MP3 first')"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event"), ==, 1);
	g_assert_cmpint(query_int(fx, RELEASES_PENDING), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "'"), ==, 0);
	/* The pages, with an id that is not one. */
	for (j = 0; bad[j] != NULL; j++) {
		static const gchar *const pages[] = { "/music/albums/{id}", "/music/albums/{id}/remove",
			"/music/albums/{id}/remove-files",
			"/music/albums/{id}/fetching", "/music/artists/{id}", NULL };

		for (i = 0; pages[i] != NULL; i++) {
			g_autofree gchar *wrong = with_id(pages[i], bad[j]);

			reply = get_as(fx, fx->admin, wrong);
			if (reply.status != 404)
				g_error("GET %s: %u", wrong, reply.status);
			axis_test_reply_clear(&reply);
		}
	}

	/* An album whose releases were never fetched, and no job for them: a
	 * viewer's visit asks nothing and queues nothing. */
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_group SET releases_fetched_at = NULL");
	axis_test_db_exec(fx->t->db, "DELETE FROM job");
	asked = axis_test_musicbrainz_requests(fx->mb);
	reply = album_page(fx, fx->viewer, album);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Its releases have not been asked of MusicBrainz yet");
	assert_no_action(reply.body);
	save_page("album-never.html", reply.body);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job"), ==, 0);
	/* Nor does the part that is polled, whoever asks for it. */
	{
		g_autofree gchar *part = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/fetching", album);

		reply = get_part(fx, fx->admin, part);
		g_assert_cmpuint(reply.status, ==, 200);
		axis_test_reply_clear(&reply);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job"), ==, 0);
	}
	/* An administrator's queues the job, which the queue (running since
	 * the album was added) runs after the answer. */
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "Getting its releases from MusicBrainz.");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_RELEASES_KIND "'"), ==, 1);
	settle_releases(fx);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), >, asked);
}

static gchar *
artist_link(
	Fixture     *fx,
	const gchar *mbid
){
	gint64 artist = artist_of(fx, mbid);

	g_assert_cmpint(artist, >, 0);
	return g_strdup_printf("href=\"/music/artists/%" G_GINT64_FORMAT "\"", artist);
}

/*
 * Spec (metadata): Two artists of one name (task 1.57).  An administrator's
 * search of the header for "Bo Sample", sent from the box: MusicBrainz is
 * asked once, for the artists, and the Music tab lists both, each with its
 * disambiguation and a link to its page in Music; MusicBrainz is named.
 * "All" shows them under Music, with one request again.
 */
static void
test_header_two_artists(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *one = NULL;
	g_autofree gchar *two = NULL;
	guint asked;

	switch_music(fx, TRUE);
	/* The box offers Music while the module is on. */
	reply = get_as(fx, fx->admin, "/");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<option value=\"music\"");
	assert_contains(reply.body, "and music</label>");
	axis_test_reply_clear(&reply);

	asked = axis_test_musicbrainz_requests(fx->mb);
	reply = get_as(fx, fx->admin, "/search?q=Bo+Sample&kind=music&wait=1");
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked + 1);
	one = artist_link(fx, AXIS_TEST_MB_A1);
	two = artist_link(fx, AXIS_TEST_MB_A2);
	assert_contains(reply.body, "id=\"search-music\"");
	assert_contains(reply.body, "<h3>Artists</h3>");
	assert_contains(reply.body, one);
	assert_contains(reply.body, two);
	assert_contains(reply.body, "(folk singer from Example Bay)");
	assert_contains(reply.body, "(made-up synth duo)");
	/* Its tab is the one shown, and the select shows it. */
	assert_contains(reply.body, "href=\"/search?q=Bo%20Sample&amp;kind=music&amp;wait=1\"");
	assert_contains(reply.body, "aria-current=\"page\"");
	assert_contains(reply.body, "Music details from");
	assert_lacks(reply.body, "Press Enter");
	assert_contains(reply.body, "href=\"/music/add?q=Bo%20Sample\"");
	assert_csp_clean(reply.body);
	save_page("search-music.html", reply.body);
	axis_test_reply_clear(&reply);

	/* "All", soon after: the same two under Music, for no request more. */
	reply = get_as(fx, fx->admin, "/search?q=Bo+Sample");
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked + 1);
	assert_contains(reply.body, "<span>Music</span>");
	assert_contains(reply.body, one);
	assert_contains(reply.body, two);
	assert_contains(reply.body, "(made-up synth duo)");
	axis_test_reply_clear(&reply);
}

/*
 * The header's search asks MusicBrainz at most once a search, and only for
 * an administrator who sent it: what htmx sends while the box is typed in
 * asks nothing and shows what is stored, with the words that Enter looks
 * further; a viewer's search asks nothing and shows what is stored, with no
 * way to Add music; a tab or a kind chosen asks once; MusicBrainz down is
 * said, with the stored artists; and with the module off there is no Music
 * at all, and nothing is asked.
 */
static void
test_header_search_asks_once(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *one = NULL;
	g_autofree gchar *card = NULL;
	gint64 title;
	guint asked;

	switch_music(fx, TRUE);
	(void)add_copperfen(fx);
	title = title_of(fx, AXIS_TEST_MB_B1);
	card = g_strdup_printf("id=\"title-%" G_GINT64_FORMAT "\"", title);
	one = artist_link(fx, AXIS_TEST_MB_A1);
	asked = axis_test_musicbrainz_requests(fx->mb);

	/* Typed: the store's, by title and by artist, and nothing asked. */
	reply = get_search(fx, fx->admin, "/search?kind=all&q=Copperfen", "content", "search-q");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, card);
	assert_contains(reply.body, "Copperfen Nights");
	assert_contains(reply.body, "Album, 2019");
	assert_contains(reply.body, "by Bo Sample");
	assert_contains(reply.body, "Press Enter to look for artists on MusicBrainz too.");
	axis_test_reply_clear(&reply);
	reply = get_search(fx, fx->admin, "/search?kind=music&q=Bo+Sample", "content", "search-q");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, one);
	assert_contains(reply.body, card);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked);

	/* A viewer: what is stored, sent or typed, and nothing asked. */
	reply = get_as(fx, fx->viewer, "/search?q=Copperfen");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, card);
	assert_contains(reply.body, "id=\"search-music\"");
	assert_lacks(reply.body, "Press Enter");
	assert_lacks(reply.body, "/music/add");
	save_page("search-music-viewer.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/search?q=Bo+Sample&kind=music");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, one);
	assert_contains(reply.body, "(folk singer from Example Bay)");
	axis_test_reply_clear(&reply);
	reply = get_search(fx, fx->viewer, "/search?kind=music&q=Bo+Sample", "content", "search-q");
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked);

	/* Nothing stored of the words: said on Music's own tab, once; "All"
	 * leaves Music out. */
	reply = get_search(fx, fx->admin, "/search?kind=music&q=Nowhere+Example", "content", "search-q");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "No artist or album of that name.");
	assert_lacks(reply.body, "Nothing matches");
	axis_test_reply_clear(&reply);
	reply = get_search(fx, fx->admin, "/search?kind=all&q=Nowhere+Example", "content", "search-q");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Nothing matches");
	assert_lacks(reply.body, "id=\"search-music\"");
	axis_test_reply_clear(&reply);

	/* Sent, by the box, a tab or the kind: one request for the words. */
	reply = get_as(fx, fx->admin, "/search?q=Copperfen");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, card);
	axis_test_reply_clear(&reply);
	reply = poll_part(fx, "/search/music?kind=all&q=Copperfen");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked + 1);
	reply = get_search(fx, fx->admin, "/search?q=Copperfen&kind=music", "search-results", NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "id=\"search-results\"");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked + 1);
	reply = get_search(fx, fx->admin, "/search?kind=music&q=Sample", "content", "search-kind");
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	reply = poll_part(fx, "/search/music?kind=music&q=Sample");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked + 2);
	/* Another kind's tab: music is not asked behind it. */
	reply = get_search(fx, fx->admin, "/search?q=Lanterns&kind=film", "search-results", NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "id=\"search-music");
	axis_test_reply_clear(&reply);
	g_usleep(200 * 1000);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked + 2);

	/* MusicBrainz down: said, and the artists it told of before. */
	axis_test_musicbrainz_failing(fx->mb, 1);
	reply = get_as(fx, fx->admin, "/search?q=Bo+Sample&kind=music&wait=1");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "MusicBrainz did not answer:");
	assert_contains(reply.body, ">Try again</button>");
	assert_contains(reply.body, "Axis has stored these artists already:");
	assert_contains(reply.body, one);
	axis_test_reply_clear(&reply);
	asked = axis_test_musicbrainz_requests(fx->mb);

	/* The module off: no Music, and nothing asked. */
	switch_music(fx, FALSE);
	reply = get_as(fx, fx->admin, "/search?q=Bo+Sample&kind=music");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "value=\"music\"");
	assert_lacks(reply.body, "kind=music");
	assert_lacks(reply.body, "id=\"search-music\"");
	assert_lacks(reply.body, "made-up synth duo");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked);
}

/*
 * The Music tab while MusicBrainz is busy: it answers at once, with what
 * Axis has stored and the line that says so; the artists come when
 * MusicBrainz has time; and at the bound it ends with Try again, as Add
 * music does.  "All" does not say that nothing matches meanwhile.
 */
static void
test_header_search_busy(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *one = NULL;
	g_autofree gchar *two = NULL;
	guint asked;

	switch_music(fx, TRUE);
	(void)add_copperfen(fx);
	set_ask_times(fx, 100, 60000);
	set_busy(fx, "*");
	/* (The folk singer is stored, by the album added.) */
	one = artist_link(fx, AXIS_TEST_MB_A1);
	reply = get_as(fx, fx->admin, "/search?q=Bo+Sample&kind=music");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "id=\"search-music-ask\"");
	assert_contains(reply.body, "hx-get=\"/search/music?seen=asking&amp;q=Bo%20Sample&amp;kind=music\"");
	assert_contains(reply.body, "Copperfen Nights");
	assert_contains(reply.body, one);
	assert_lacks(reply.body, "No artist or album of that name.");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	(void)settled_requests(fx);
	reply = get_as(fx, fx->admin, "/search?q=Bo+Sample&kind=music");
	assert_contains(reply.body, BUSY_WORDS);
	/* (How many there are is not known yet.) */
	assert_contains(reply.body, "<span>Music</span></a>");
	assert_lacks(reply.body, "<span>Music</span><span class=\"tab-count\">");
	save_page("search-music-busy.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/search?q=Nowhere+Example");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "id=\"search-music-ask\"");
	assert_lacks(reply.body, "Nothing matches");
	assert_lacks(reply.body, "No artist or album of that name.");
	axis_test_reply_clear(&reply);
	set_busy(fx, NULL);
	reply = poll_part(fx, "/search/music?kind=music&q=Bo+Sample");
	two = artist_link(fx, AXIS_TEST_MB_A2);
	assert_contains(reply.body, "id=\"search-music-artists\"");
	assert_contains(reply.body, "hx-swap-oob=\"true\"");
	assert_contains(reply.body, one);
	assert_contains(reply.body, two);
	axis_test_reply_clear(&reply);

	set_ask_times(fx, 1000, 100);
	set_busy(fx, "*");
	reply = get_as(fx, fx->admin, "/search?q=Sample&kind=music&wait=1");
	assert_contains(reply.body, ENDED_WORDS);
	assert_contains(reply.body, ">Try again</button>");
	assert_contains(reply.body, "action=\"/search\"");
	assert_contains(reply.body, one);
	axis_test_reply_clear(&reply);
	asked = settled_requests(fx);
	set_busy(fx, NULL);
	reply = get_part(fx, fx->admin, "/search/music?kind=music&q=Sample&again=1");
	axis_test_reply_clear(&reply);
	reply = poll_part(fx, "/search/music?kind=music&q=Sample");
	assert_contains(reply.body, two);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked + 1);
	/* htmx sends the box's field for a browser without script too, once it
	 * put the box in the page itself: nothing is held for that. */
	set_busy(fx, "*");
	reply = get_search(fx, fx->admin, "/search?q=Saltmere&kind=music&wait=1", "search-results", NULL);
	assert_contains(reply.body, "Asking MusicBrainz for artists.");
	axis_test_reply_clear(&reply);
	/* Try again counts as a search, of which one person has only so many. */
	{
		guint status = 0;
		guint i;

		for (i = 0; i < 100 && status != 429; i++) {
			reply = get_part(fx, fx->admin, "/search/music?kind=music&q=Saltmere&again=1");
			status = reply.status;
			axis_test_reply_clear(&reply);
		}
		g_assert_cmpuint(status, ==, 429);
	}
	/* A viewer has no such part. */
	reply = get_part(fx, fx->viewer, "/search/music?kind=music&q=Sample");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
}

/*
 * Task 2.5 (stage 1b): the Format profiles page changes a built-in
 * profile's wait and the words it never accepts, and refuses what is not
 * a wait or a list of words, saying why and keeping what was typed; a
 * profile whose formats are all preferred has no wait to change; a viewer's
 * post, an administrator's without the page's token and a profile that is
 * not one change nothing.  The formats and their order stay.
 */
static void
test_profiles_change(Fixture *fx, gconstpointer data)
{
	static const gchar *const bad[] = { "abc", "0", "-1", "999999", NULL };
	gint64 lossless;
	gint64 players;
	g_autofree gchar *lossless_path = NULL;
	g_autofree gchar *players_path = NULL;
	g_autofree gchar *wait_id = NULL;
	g_autofree gchar *players_wait = NULL;
	g_autoptr(GString) many = g_string_new("words=");
	AxisTestReply reply;
	const gchar *location;
	guint i;

	switch_music(fx, TRUE);
	lossless = query_int(fx, "SELECT id FROM music_profile WHERE name = 'Lossless'");
	players = query_int(fx, "SELECT id FROM music_profile WHERE name = 'MP3 for players'");
	lossless_path = g_strdup_printf("/music/profiles/%" G_GINT64_FORMAT, lossless);
	players_path = g_strdup_printf("/music/profiles/%" G_GINT64_FORMAT, players);
	wait_id = g_strdup_printf("id=\"music-profile-%" G_GINT64_FORMAT "-wait\"", lossless);
	players_wait = g_strdup_printf("id=\"music-profile-%" G_GINT64_FORMAT "-wait\"", players);

	/* The page: each profile's facts and its form. */
	reply = get_as(fx, fx->admin, "/music/profiles");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Kept as");
	assert_contains(reply.body, "As fetched");
	assert_contains(reply.body, "Words never accepted");
	assert_contains(reply.body, wait_id);
	/* MP3 first's wait, 1 day (the owner, 2026-12-25), in its facts and in
	 * the page's words. */
	assert_contains(reply.body, "within its wait, 1 day unless you change it.");
	assert_contains(reply.body, ">1 day<");
	/* Every format of "MP3 for players" is preferred: no wait to set. */
	assert_lacks(reply.body, players_wait);
	{
		g_autofree gchar *action = g_strdup_printf("action=\"%s\"", lossless_path);

		assert_contains(reply.body, action);
	}
	assert_csp_clean(reply.body);
	save_page("profiles.html", reply.body);
	axis_test_reply_clear(&reply);

	/* Saved: the wait, and the words without repeats or empty lines. */
	reply = post_as(fx, fx->admin, "/music/profiles", lossless_path,
		"wait=3&words=karaoke%0D%0Atribute%0D%0A%0D%0AKaraoke%0D%0A++live+at+the+example+hall++");
	g_assert_cmpuint(reply.status, ==, 303);
	location = axis_test_reply_header(&reply, "Location");
	g_assert_nonnull(location);
	g_assert_true(g_str_has_prefix(location, "/music/profiles?done=saved"));
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT wait_days FROM music_profile WHERE name = 'Lossless'"), ==, 3);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_profile WHERE name = 'Lossless'"
		" AND refused_words = ARRAY['karaoke', 'tribute', 'live at the example hall']"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_profile WHERE name = 'Lossless' AND formats ="
		" ARRAY['FLAC', 'FLAC 24-bit', 'ALAC', 'ALAC 24-bit', 'MP3 320', 'MP3 V0'] AND preferred = 4"), ==, 1);
	reply = get_as(fx, fx->admin, "/music/profiles?done=saved");
	assert_contains(reply.body, "Saved.");
	assert_contains(reply.body, "karaoke, tribute, live at the example hall");
	assert_contains(reply.body, "3 days");
	axis_test_reply_clear(&reply);

	/* Refused: a wait out of range, with the words typed kept. */
	reply = post_as(fx, fx->admin, "/music/profiles", lossless_path, "wait=400&words=example+word");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Not saved: the wait is a whole number of days from 0 to 365.");
	assert_contains(reply.body, "example word");
	assert_contains(reply.body, "value=\"400\"");
	axis_test_reply_clear(&reply);
	/* A character that is not text, and too many words. */
	reply = post_as(fx, fx->admin, "/music/profiles", lossless_path, "wait=3&words=a%09b");
	assert_contains(reply.body, "Not saved: the words hold a character that is not text, such as a tab.");
	axis_test_reply_clear(&reply);
	for (i = 0; i < 51; i++)
		g_string_append_printf(many, "word%u%%0A", i);
	g_string_append(many, "&wait=3");
	reply = post_as(fx, fx->admin, "/music/profiles", lossless_path, many->str);
	assert_contains(reply.body, "Not saved: there are more than 50 words.");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_profile WHERE name = 'Lossless' AND wait_days = 3"
		" AND cardinality(refused_words) = 3"), ==, 1);

	/* A profile without a wait to set keeps its wait. */
	reply = post_as(fx, fx->admin, "/music/profiles", players_path, "words=tribute");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_profile WHERE name = 'MP3 for players' AND wait_days = 0"
		" AND refused_words = ARRAY['tribute']"), ==, 1);
	/* No words: none refused. */
	reply = post_as(fx, fx->admin, "/music/profiles", players_path, "words=");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT cardinality(refused_words) FROM music_profile WHERE name ="
		" 'MP3 for players'"), ==, 0);

	/* What changes nothing. */
	reply = post_as(fx, fx->viewer, "/music", lossless_path, "wait=9&words=");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, NULL, lossless_path, "wait=9&words=");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	for (i = 0; bad[i] != NULL; i++) {
		g_autofree gchar *path = g_strdup_printf("/music/profiles/%s", bad[i]);

		reply = post_as(fx, fx->admin, "/music/profiles", path, "wait=9&words=");
		if (reply.status != 404)
			g_error("POST %s: %u", path, reply.status);
		axis_test_reply_clear(&reply);
	}
	reply = get_as(fx, fx->viewer, "/music/profiles");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT wait_days FROM music_profile WHERE name = 'Lossless'"), ==, 3);
}

/*
 * Review of pull request 195, M1: removing an album whose download was sent
 * or has finished.  The confirmation names the download, says that it stays
 * at its download client and that Axis no longer follows it, and that adding
 * the album again searches and downloads it again; the removal is still
 * allowed.
 */
static void
test_remove_with_download(Fixture *fx, gconstpointer data)
{
	static const gchar release[] = "Bo Sample - Copperfen Nights (2019) [FLAC]";
	g_autofree gchar *remove = NULL;
	g_autofree gchar *sql = NULL;
	AxisTestReply reply;
	gint64 album;

	(void)data;
	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	sql = g_strdup_printf("INSERT INTO music_grab (album_id, release_name, protocol, name_key) VALUES (%"
		G_GINT64_FORMAT ", '%s', 'usenet', 'bo sample copperfen nights 2019 flac')", album, release);
	axis_test_db_exec(fx->t->db, sql);
	remove = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/remove", album);

	/* In flight. */
	reply = get_as(fx, fx->admin, remove);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Copperfen Nights is removed from Music: Axis stops looking after it. Its download, "
		"Bo Sample - Copperfen Nights (2019) [FLAC], was sent already and stays at its download client, and Axis no "
		"longer follows it or imports anything of it. If you add the album again later, Axis searches for it and "
		"downloads it again.");
	assert_lacks(reply.body, "You can add it again later");
	assert_contains(reply.body, "button-danger");
	axis_test_reply_clear(&reply);

	/* Finished, To import. */
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET completed_at = now()");
	reply = get_as(fx, fx->admin, remove);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Its download, Bo Sample - Copperfen Nights (2019) [FLAC], has finished and stays "
		"where its download client put it, and Axis no longer follows it or imports anything of it. If you add the "
		"album again later, Axis searches for it and downloads it again.");
	save_page("remove-to-import.html", reply.body);
	axis_test_reply_clear(&reply);

	/* Still allowed. */
	reply = post_as(fx, fx->admin, remove, remove, "confirm=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 0);
}

/*
 * The owner's decision of 2026-12-25 (D2): an album searched 20 times in a
 * row without an acceptable release has one notice on "Needs attention",
 * which names it and links to its page; its weekly search, queued, leaves
 * the notice standing (so that it is told once, not at each search); a
 * grab ends it, and a grab is no notice of its own.
 */
static void
test_unfound_notice(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *href = NULL;
	g_autofree gchar *search = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *sql = NULL;
	AxisTestReply reply;
	gint64 album;

	(void)data;
	switch_music(fx, TRUE);
	album = add_copperfen_with_folder(fx);
	href = g_strdup_printf("href=\"/music/albums/%" G_GINT64_FORMAT "\"", album);
	page = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT, album);
	search = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/search", album);
	/* Nineteen: no notice. */
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET searches_unfound = 19");
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "<bdi>Copperfen Nights by Bo Sample</bdi>");
	axis_test_reply_clear(&reply);

	/* Twenty: one notice, with its reason and the album's page. */
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET searches_unfound = 20");
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The album </span><bdi>Copperfen Nights by Bo Sample</bdi><span> needs attention: it "
		"was searched 20 times in a row without an acceptable release. Search by hand lists what the indexers have, "
		"with why each was refused; another format profile may take one. Axis searches for it once a week "
		"meanwhile.");
	assert_contains(reply.body, href);
	assert_contains(reply.body, "Open the album");
	save_page("attention-album.html", reply.body);
	axis_test_reply_clear(&reply);

	/* Its weekly search, queued: the album is Searching, and the notice
	 * stands. */
	reply = post_as(fx, fx->admin, page, search, "");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "'"
		" AND state = 'queued'"), ==, 1);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "<bdi>Copperfen Nights by Bo Sample</bdi><span> needs attention: it was searched 20 "
		"times in a row");
	axis_test_reply_clear(&reply);

	/* The module off: its page answers 404, and no notice links there. */
	switch_music(fx, FALSE);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "<bdi>Copperfen Nights by Bo Sample</bdi>");
	axis_test_reply_clear(&reply);
	switch_music(fx, TRUE);

	/* A grab of it ends the notice, and is none of its own. */
	sql = g_strdup_printf("INSERT INTO music_grab (album_id, release_name, protocol, name_key) VALUES (%"
		G_GINT64_FORMAT ", 'Bo Sample - Copperfen Nights (2019) [FLAC]', 'usenet', 'bo sample copperfen nights')",
		album);
	axis_test_db_exec(fx->t->db, sql);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_lacks(reply.body, "<bdi>Copperfen Nights by Bo Sample</bdi>");
	axis_test_reply_clear(&reply);
}

#define HELD_TEXT "The download brings 9 of the 12 songs Copperfen Nights lacks. File these songs, and Axis keeps " \
	"looking for the other 3; or refuse this download."
#define HELD_TEXT_LATER "The download brings 8 of the 12 songs Copperfen Nights lacks. File these songs, and Axis " \
	"keeps looking for the other 4; or refuse this download."
#define FOLDER_TEXT "Your library already has songs of this album that Axis did not file, in 1 folder: Bo Sample/" \
	"Copperfen Nights (2019) (2 of its songs). Axis has not touched them. Of this download, Axis skips the 2 songs " \
	"you have already (The Saltmere Road and Low Fen Light) and files the 10 songs the album lacks (Copperfen " \
	"Nights and 9 more). File these songs beside them puts those songs into your folder Bo Sample/Copperfen Nights " \
	"(2019), at the names the naming setting gives them."
#define EITHER_TEXT "Your library already has songs of this album that Axis did not file, in 1 folder: Rock/Bo " \
	"Sample/Copperfen Nights (2 of its songs). Axis has not touched them. Of this download, Axis skips the 2 songs " \
	"you have already (The Saltmere Road and Low Fen Light) and files the 10 songs the album lacks (Copperfen " \
	"Nights and 9 more). File these songs beside them puts those songs into your folder Rock/Bo Sample/Copperfen " \
	"Nights, at the names the naming setting gives them. File the album in its own folder puts those songs into " \
	"the album's own folder, Bo Sample/Copperfen Nights (2019), which Axis makes when it is not there, and leaves " \
	"your folders as they are."
#define OWN_TEXT "Your library already has songs of this album that Axis did not file, in 1 folder: Copperfen " \
	"Nights (2 of its songs). Axis has not touched them. Of this download, Axis skips the 2 songs you have already " \
	"(The Saltmere Road and Low Fen Light) and files the 10 songs the album lacks (Copperfen Nights and 9 more). " \
	"File the album in its own folder puts those songs into the album's own folder, Bo Sample/Copperfen Nights " \
	"(2019), which Axis makes when it is not there, and leaves your folders as they are."

/* The import held with @code and @text (no double quotes in it), which a
 * person may answer. */
static void
set_hold(
	Fixture     *fx,
	const gchar *code,
	const gchar *text
){
	g_autoptr(GString) quoted = g_string_new(NULL);
	g_autofree gchar *sql = NULL;
	const gchar *p;

	for (p = text; *p != '\0'; p++) {
		if (*p == '\'')
			g_string_append_c(quoted, '\'');
		g_string_append_c(quoted, *p);
	}
	sql = g_strdup_printf("UPDATE import SET reason = '%s', reason_text = '%s', blockers = '[{\"c\": \"%s\", \"t\":"
		" \"%s\", \"o\": true}]'", code, quoted->str, code, quoted->str);
	axis_test_db_exec(fx->t->db, sql);
}

/*
 * Spec (music): A held download (task 3.47), and the question's page (3.9).
 * The album's download waits for a person: the album is Waiting for you,
 * its page says what the import asks in a card of its own (#hold), with
 * File these songs (the card's one filled button) and Refuse this download
 * (the warning kind, last); a viewer reads the question without the
 * buttons.  File these songs opens a page that says what it does; its post
 * names the import the page showed, and one that is not the album's
 * question any more is refused, as is one whose question changed since the
 * page was shown (the page is shown again, with the question as it is).
 * "Needs attention" has one notice for the album, which names it and links
 * to its question, and the notice of blocked imports leaves it out.  The
 * album's folder with songs Axis did not file asks "File these songs
 * beside them".  A download that filed songs is not offered for refusal.
 * A question Axis cannot answer so has no File these songs: Retry the
 * import instead.
 */
static void
test_hold(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *download = NULL;
	g_autofree gchar *import = NULL;
	g_autofree gchar *sql = NULL;
	g_autofree gchar *file_held = NULL;
	g_autofree gchar *refuse = NULL;
	g_autofree gchar *hold_link = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *retry = NULL;
	g_autofree gchar *retry_action = NULL;
	g_autofree gchar *question = axis_import_question_token("music_part", HELD_TEXT);
	AxisTestReply reply;
	const gchar *card;
	const gchar *file_button;
	const gchar *refuse_button;
	gint64 album;

	(void)data;
	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	page = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT, album);
	retry = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/retry-held", album);
	retry_action = g_strdup_printf("action=\"%s\"", retry);
	sql = g_strdup_printf("INSERT INTO download (client_name, client_ref, protocol, source, release_name, module,"
		" state, size_bytes, done_bytes, client_path, volume_id, rel_path, sent_at, completed_at) VALUES ('Usenet',"
		" 'ref-held', 'usenet', 'file', 'Bo Sample - Copperfen Nights (2019) [FLAC]', 'music', 'completed', 1000,"
		" 1000, '/data/downloads/held', %" G_GINT64_FORMAT ", 'downloads/held', now(), now()) RETURNING id",
		fx->volume_id);
	download = axis_test_db_query(fx->t->db, sql);
	g_assert_nonnull(download);
	g_free(sql);
	sql = g_strdup_printf("INSERT INTO music_grab (album_id, release_name, protocol, name_key, download_id, sent_at,"
		" completed_at) VALUES (%" G_GINT64_FORMAT ", 'Bo Sample - Copperfen Nights (2019) [FLAC]', 'usenet',"
		" 'bo sample copperfen nights', %s, now(), now()) RETURNING id", album, download);
	g_free(axis_test_db_query(fx->t->db, sql));
	g_free(sql);
	sql = g_strdup_printf("INSERT INTO import (module, owner_id, title_id, title_label, source_path, state, reason,"
		" reason_text, blockers, download_id, release_name) SELECT 'music', a.id, a.title_id, 'Copperfen Nights',"
		" 'downloads/held', 'blocked', 'music_part', '%s', '[{\"c\": \"music_part\", \"t\": \"%s\", \"o\": true}]',"
		" %s, 'Bo Sample - Copperfen Nights (2019) [FLAC]' FROM music_album a WHERE a.id = %" G_GINT64_FORMAT
		" RETURNING id", HELD_TEXT, HELD_TEXT, download, album);
	import = axis_test_db_query(fx->t->db, sql);
	g_assert_nonnull(import);
	file_held = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/file-held", album);
	refuse = g_strdup_printf("href=\"/imports/%s/delete-download?block=yes\"", import);
	hold_link = g_strdup_printf("href=\"/music/albums/%" G_GINT64_FORMAT "#hold\"", album);

	/* The album's page. */
	reply = album_page(fx, fx->admin, album);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Waiting for you");
	card = strstr(reply.body, "id=\"hold\"");
	g_assert_nonnull(card);
	assert_contains(card, HELD_TEXT);
	file_button = strstr(card, ">File these songs</a>");
	refuse_button = strstr(card, ">Refuse this download</a>");
	g_assert_nonnull(file_button);
	g_assert_nonnull(refuse_button);
	g_assert_true(file_button < refuse_button);
	assert_contains(card, refuse);
	{
		g_autofree gchar *href = g_strdup_printf("href=\"%s\"", file_held);

		assert_contains(card, href);
	}
	assert_csp_clean(reply.body);
	save_page("album-held.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = album_page(fx, fx->viewer, album);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, HELD_TEXT);
	assert_lacks(reply.body, "File these songs</a>");
	assert_lacks(reply.body, "Refuse this download</a>");
	axis_test_reply_clear(&reply);

	/* File these songs: its page, then its post. */
	reply = get_as(fx, fx->admin, file_held);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "File these songs?");
	assert_contains(reply.body, "It replaces no file, and the release is not put on the blocklist.");
	assert_contains(reply.body, "Keep it waiting, and go back to the album");
	{
		g_autofree gchar *field = input_named(reply.body, "import");
		g_autofree gchar *value = g_strdup_printf("value=\"%s\"", import);
		g_autofree gchar *asked = input_named(reply.body, "question");
		g_autofree gchar *token = g_strdup_printf("value=\"%s\"", question);

		g_assert_nonnull(field);
		assert_contains(field, value);
		g_assert_nonnull(asked);
		assert_contains(asked, token);
	}
	assert_csp_clean(reply.body);
	save_page("album-file-held.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, file_held);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, file_held, file_held, "import=1");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	/* (Without the question it answers: refused, as a post not from the
	 * page.) */
	form = g_strdup_printf("confirm=yes&import=%s", import);
	reply = post_as(fx, fx->admin, file_held, file_held, form);
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	g_free(form);
	form = g_strdup_printf("confirm=yes&import=%" G_GINT64_FORMAT "&question=%s", g_ascii_strtoll(import, NULL, 10) + 1,
		question);
	reply = post_as(fx, fx->admin, file_held, file_held, form);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "That download of the album does not wait for you any more.");
	axis_test_reply_clear(&reply);
	/* The question changed since the page was shown (the import ran again
	 * and asks of another part): nothing is filed, and the page is shown
	 * again with the question as it is now. */
	axis_test_db_exec(fx->t->db, "UPDATE import SET reason_text = '" HELD_TEXT_LATER "'");
	g_free(form);
	form = g_strdup_printf("confirm=yes&import=%s&question=%s", import, question);
	reply = post_as(fx, fx->admin, file_held, file_held, form);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "The download&#39;s question changed since the page was shown. Nothing was filed: read "
		"it again below.");
	assert_contains(reply.body, HELD_TEXT_LATER);
	{
		g_autofree gchar *later = axis_import_question_token("music_part", HELD_TEXT_LATER);
		g_autofree gchar *asked = input_named(reply.body, "question");
		g_autofree gchar *token = g_strdup_printf("value=\"%s\"", later);

		g_assert_nonnull(asked);
		assert_contains(asked, token);
		g_free(question);
		question = g_steal_pointer(&later);
	}
	assert_csp_clean(reply.body);
	save_page("album-file-held-changed.html", reply.body);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import WHERE state = 'blocked'"
		" AND coalesce(cardinality(override_codes), 0) = 0"), ==, 1);
	/* (This server runs no imports: the one it showed is not filed here.) */
	g_free(form);
	form = g_strdup_printf("confirm=yes&import=%s&question=%s", import, question);
	reply = post_as(fx, fx->admin, file_held, file_held, form);
	g_assert_cmpuint(reply.status, ==, 503);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import WHERE state = 'blocked'"), ==, 1);
	axis_test_db_exec(fx->t->db, "UPDATE import SET reason_text = '" HELD_TEXT "'");

	/* One notice, naming the album and linking to its question. */
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The album </span><bdi>Copperfen Nights by Bo Sample</bdi><span> waits for you: its "
		"download brings part of what it lacks, or fits it only in part.");
	assert_contains(reply.body, hold_link);
	assert_lacks(reply.body, "import is blocked");
	save_page("attention-held.html", reply.body);
	axis_test_reply_clear(&reply);

	/* (Stage 4.)  The album's folder has songs Axis did not file: the
	 * question is the folder's, and its one answer, its button and its page
	 * say "beside them", built from the question's case. */
	axis_test_db_exec(fx->t->db, "UPDATE import SET reason = 'music_folder_songs', reason_text = '" FOLDER_TEXT "',"
		" blockers = '[{\"c\": \"music_folder_songs\", \"t\": \"" FOLDER_TEXT "\", \"o\": true}]'");
	reply = album_page(fx, fx->admin, album);
	card = strstr(reply.body, "id=\"hold\"");
	g_assert_nonnull(card);
	assert_contains(card, FOLDER_TEXT);
	assert_contains(card, ">File these songs beside them</a>");
	assert_contains(card, "/file-held?how=beside\"");
	assert_lacks(card, "File the album in its own folder</a>");
	assert_contains(card, "File these songs beside them puts the songs named above into your folder, files none that "
		"your folders named above have, and replaces no file.");
	assert_contains(card, ">Refuse this download</a>");
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *beside = g_strdup_printf("%s?how=beside", file_held);
		g_autofree gchar *own = g_strdup_printf("%s?how=own", file_held);

		reply = get_as(fx, fx->admin, beside);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "File these songs beside them?");
		assert_contains(reply.body, "into the folder of yours that it names for File these songs beside them, at the "
			"names the naming setting gives them");
		assert_contains(reply.body, "so it files no second copy of a song in those folders, and it replaces no file: "
			"a name that is taken stays as it is, and that song is not filed.");
		assert_lacks(reply.body, "which it makes when it is not there");
		{
			g_autofree gchar *field = input_named(reply.body, "how");

			g_assert_nonnull(field);
			assert_contains(field, "value=\"beside\"");
		}
		assert_csp_clean(reply.body);
		save_page("album-file-held-folder.html", reply.body);
		axis_test_reply_clear(&reply);
		/* (An answer the question does not offer: no page.) */
		reply = get_as(fx, fx->admin, own);
		g_assert_cmpuint(reply.status, ==, 404);
		axis_test_reply_clear(&reply);
	}
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "<bdi>Copperfen Nights by Bo Sample</bdi><span> waits for you: your library already "
		"has songs of it that Axis did not file. Say where to file the download&#39;s songs, or refuse the download.");
	axis_test_reply_clear(&reply);

	/* Both answers: the first filled, the second outlined, each to its own
	 * page, which says where. */
	set_hold(fx, "music_folder_either", EITHER_TEXT);
	reply = album_page(fx, fx->admin, album);
	card = strstr(reply.body, "id=\"hold\"");
	g_assert_nonnull(card);
	{
		const gchar *one = strstr(card, ">File these songs beside them</a>");
		const gchar *two = strstr(card, ">File the album in its own folder</a>");
		const gchar *last = strstr(card, ">Refuse this download</a>");

		g_assert_nonnull(one);
		g_assert_nonnull(two);
		g_assert_nonnull(last);
		g_assert_true(one < two && two < last);
	}
	assert_contains(card, "/file-held?how=beside\"");
	assert_contains(card, "/file-held?how=own\"");
	assert_contains(card, "File these songs beside them puts the songs named above into your folder, and File the "
		"album in its own folder puts them into the album&#39;s own folder; neither files a song that your folders named "
		"above have, and neither replaces a file.");
	/* (One filled button: the first answer's.) */
	{
		const gchar *last = strstr(card, ">Refuse this download</a>");
		g_autofree gchar *part = g_strndup(card, (gsize)(last - card));
		const gchar *first = strstr(part, "button-primary");

		g_assert_nonnull(first);
		g_assert_true(first < strstr(part, ">File these songs beside them</a>"));
		g_assert_null(strstr(first + 1, "button-primary"));
	}
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *own = g_strdup_printf("%s?how=own", file_held);
		g_autofree gchar *token = axis_import_question_token("music_folder_either", EITHER_TEXT);

		reply = get_as(fx, fx->admin, own);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "File the album in its own folder?");
		assert_contains(reply.body, "into the album&#39;s own folder that it names for File the album in its own "
			"folder, which it makes when it is not there");
		assert_contains(reply.body, "Your folders stay as they are.");
		assert_lacks(reply.body, "into the folder of yours");
		{
			g_autofree gchar *field = input_named(reply.body, "how");
			g_autofree gchar *asked = input_named(reply.body, "question");
			g_autofree gchar *value = g_strdup_printf("value=\"%s\"", token);

			g_assert_nonnull(field);
			assert_contains(field, "value=\"own\"");
			g_assert_nonnull(asked);
			assert_contains(asked, value);
		}
		assert_csp_clean(reply.body);
		save_page("album-file-held-own.html", reply.body);
		axis_test_reply_clear(&reply);
		/* (A post of an answer the question does not offer: refused.) */
		g_free(form);
		form = g_strdup_printf("confirm=yes&import=%s&question=%s&how=sideways", import, token);
		reply = post_as(fx, fx->admin, file_held, file_held, form);
		g_assert_cmpuint(reply.status, ==, 409);
		assert_contains(reply.body, "not one of the answers");
		axis_test_reply_clear(&reply);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import WHERE state = 'blocked'"
			" AND coalesce(cardinality(override_codes), 0) = 0"), ==, 1);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_beside"), ==, 0);
	}

	/* Its own folder only: the one answer says the album's own folder. */
	set_hold(fx, "music_folder_own", OWN_TEXT);
	reply = album_page(fx, fx->admin, album);
	card = strstr(reply.body, "id=\"hold\"");
	g_assert_nonnull(card);
	assert_contains(card, ">File the album in its own folder</a>");
	assert_lacks(card, "File these songs beside them</a>");
	assert_contains(card, "File the album in its own folder puts the songs named above into the album&#39;s own "
		"folder, files none that your folders named above have, and replaces no file.");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, file_held);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "File the album in its own folder?");
	assert_lacks(reply.body, "into the folder of yours");
	axis_test_reply_clear(&reply);

	/* Not answerable: every song had, and a folder not as it was. */
	axis_test_db_exec(fx->t->db, "UPDATE import SET reason = 'music_folder_has', reason_text = 'Your library already"
		" has songs of this album that Axis did not file, in 1 folder: Bo Sample/Copperfen Nights (2019) (12 of its"
		" songs). Axis has not touched them. Of this download, Axis skips the 12 songs you have already (Copperfen"
		" Nights and 11 more): it files nothing.', blockers = '[]'");
	reply = album_page(fx, fx->admin, album);
	card = strstr(reply.body, "id=\"hold\"");
	g_assert_nonnull(card);
	assert_lacks(card, "File these songs");
	assert_lacks(card, "File the album");
	assert_contains(card, ">Retry the import</button>");
	axis_test_reply_clear(&reply);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "<bdi>Copperfen Nights by Bo Sample</bdi><span> waits for you: your folders have, or "
		"may have, every song its download brings that it lacks. Open the album to see which, or refuse the "
		"download.");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE import SET reason = 'music_folder_unread', reason_text = 'Your folder Bo"
		" Sample/Copperfen Nights (2019), which holds songs of this album, is not there as Axis last saw it.',"
		" blockers = '[]'");
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "<bdi>Copperfen Nights by Bo Sample</bdi><span> waits for you: a folder of yours for it"
		" holds songs Axis has not read, cannot be read, or is not as Axis last saw it. Open the album to see which,"
		" and retry its import once that is put right.");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE import SET reason = 'music_folder_songs', reason_text = '" FOLDER_TEXT "',"
		" blockers = '[{\"c\": \"music_folder_songs\", \"t\": \"" FOLDER_TEXT "\", \"o\": true}]'");

	/* Files of the download are in the library already: the card offers no
	 * refusal, which would put a release that filed songs on the
	 * blocklist and delete its download. */
	g_free(sql);
	sql = g_strdup_printf("INSERT INTO library_file (root_id, volume_id, rel_path, kind, size, mtime_sec, mtime_nsec,"
		" ctime_sec, ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads, state, first_seen_generation,"
		" last_seen_generation, changed_generation, changed) SELECT r.id, r.volume_id, 'Made Up/01 - Made Up.flac',"
		" 'audio', 1, 1, 0, 1, 0, 987650, 1, false, false, false, 'present', 1, 1, 1, false FROM library_root r"
		" ORDER BY r.id LIMIT 1 RETURNING id");
	{
		g_autofree gchar *file = axis_test_db_query(fx->t->db, sql);

		g_assert_nonnull(file);
		g_free(sql);
		sql = g_strdup_printf("INSERT INTO import_file (import_id, position, path, kind, library_file_id) VALUES"
			" (%s, 0, '01 - Made Up.flac', 'audio', %s) RETURNING id", import, file);
		g_free(axis_test_db_query(fx->t->db, sql));
	}
	reply = album_page(fx, fx->admin, album);
	card = strstr(reply.body, "id=\"hold\"");
	g_assert_nonnull(card);
	assert_contains(card, ">File these songs beside them</a>");
	assert_lacks(card, "Refuse this download");
	assert_contains(card, "Files of this download are in the library already, so Axis does not offer to refuse it.");
	assert_csp_clean(reply.body);
	save_page("album-held-filed.html", reply.body);
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "DELETE FROM import_file");

	/* A question Axis cannot answer so: Retry the import, and Refuse this
	 * download; no File these songs, whose page says there is nothing to
	 * file. */
	axis_test_db_exec(fx->t->db, "UPDATE import SET reason = 'music_too_many', reason_text = 'The download holds 90"
		" audio files: too many for Axis to match by itself.', blockers = '[]'");
	reply = album_page(fx, fx->admin, album);
	card = strstr(reply.body, "id=\"hold\"");
	g_assert_nonnull(card);
	assert_lacks(card, "File these songs");
	assert_contains(card, ">Retry the import</button>");
	assert_contains(card, retry_action);
	assert_contains(card, ">Refuse this download</a>");
	g_assert_true(strstr(card, ">Retry the import</button>") < strstr(card, ">Refuse this download</a>"));
	assert_contains(card, "Axis cannot file this download as it is. Put right what it says, then retry the import.");
	assert_csp_clean(reply.body);
	save_page("album-held-retry.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, file_held);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Nothing to file");
	axis_test_reply_clear(&reply);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "<bdi>Copperfen Nights by Bo Sample</bdi><span> waits for you: its download cannot be "
		"filed as it is. Open the album to see why, and retry its import once that is put right.");
	assert_lacks(reply.body, "Refuse it, and Axis searches again.");
	axis_test_reply_clear(&reply);
	/* Its post: an administrator's, naming the import the card showed. */
	g_free(form);
	form = g_strdup_printf("import=%s", import);
	reply = post_as(fx, fx->viewer, page, retry, form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, page, retry, "");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, page, retry, form);
	g_assert_cmpuint(reply.status, ==, 503);
	axis_test_reply_clear(&reply);
	/* (Where imports run, it goes back to the album, which says so.) */
	{
		g_autofree gchar *done = g_strdup_printf("%s?done=retrying&at=history", page);

		reply = get_as(fx, fx->admin, done);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "Axis is trying that download&#39;s import again. The History card below says how "
			"it ends.");
		axis_test_reply_clear(&reply);
	}
}


/* The <input> of id @id in @body, or NULL. */
static gchar *
input_tag(
	const gchar *body,
	const gchar *id
){
	g_autofree gchar *pattern = g_strdup_printf("<input[^>]*id=\"%s\"[^>]*>", id);
	g_autoptr(GRegex) regex = g_regex_new(pattern, 0, 0, NULL);
	g_autoptr(GMatchInfo) match = NULL;

	if (!g_regex_match(regex, body, 0, &match))
		return NULL;
	return g_match_info_fetch(match, 0);
}

/* Why a song's written file was not filed (one of the tag writer's proof,
 * without an apostrophe, which the page writes as an entity), and why a
 * song of a format Axis does not write tags into was not written. */
#define NOT_PROVEN "the written file is of 20767 bytes, not the 20772 predicted"
#define NOT_WRITTEN AXIS_MUSIC_TAG_NOT_WRITTEN

/* What the probe of an ended music.untagged notice reads of @album: its
 * state. */
static gchar *
untagged_state(
	Fixture *fx,
	gint64   album
){
	const AxisAttentionKind *kind = axis_attention_kind_find("music.untagged");
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, album);
	const gchar *params[1];

	g_assert_nonnull(kind);
	g_assert_nonnull(kind->probe);
	params[0] = id;
	g_assert_true(axis_db_pool_exec(fx->t->pool, kind->probe, 1, params, &result, &error));
	g_assert_no_error(error);
	g_assert_cmpint(axis_db_result_get_n_rows(result), ==, 1);
	g_assert_cmpstr(axis_db_result_get_text(result, 0, 0), ==, "Copperfen Nights by Bo Sample");
	return g_strdup(axis_db_result_get_text(result, 0, 1));
}

/*
 * Spec (music): The audio changed; An Ogg, Opus or M4A album; The setting
 * off (tasks 3.44 to 3.46, 3.78).  The Tags card of Music settings, on by
 * default, turned off and on again, saying which songs Axis writes and
 * that it keeps every other byte.  An album whose last import filed its
 * songs without tags (every one, its written file not proven): its page
 * says "Filed without tags:" with how many and why, and "Needs attention"
 * has one notice for it, "Worth a look", naming it and linking to its page;
 * once one of them has Axis's tags, the line counts the others and the
 * notice ends.  Songs of a format Axis does not write tags into are the
 * line alone: nothing can be done about them, so no notice.
 */
static void
test_tags(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *sql = NULL;
	g_autofree gchar *import = NULL;
	g_autofree gchar *href = NULL;
	g_autofree gchar *tag = NULL;
	g_autofree gchar *state = NULL;
	AxisTestReply reply;
	gint64 album;
	guint i;

	(void)data;
	switch_music(fx, TRUE);

	/* The setting. */
	reply = get_as(fx, fx->admin, "/music/settings");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "id=\"tags\"");
	assert_contains(reply.body, "Write tags at import");
	assert_contains(reply.body, "each MP3 or FLAC song an import files gets its tags");
	assert_contains(reply.body, "keeps every other byte of the download&#39;s");
	assert_contains(reply.body, "checks the new file byte for byte");
	assert_contains(reply.body, "Ogg Vorbis, Opus and M4A songs are filed as they came.");
	assert_contains(reply.body, "An import never writes into a file that is already in your library.");
	assert_lacks(reply.body, "ffmpeg");
	assert_contains(reply.body, ">Save the tags setting</button>");
	tag = input_tag(reply.body, "music-tags");
	g_assert_nonnull(tag);
	assert_contains(tag, "checked");
	g_clear_pointer(&tag, g_free);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/settings", "/music/settings", "tags_form=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_false(axis_music_tags_at_import(fx->music));
	reply = get_as(fx, fx->admin, "/music/settings?done=saved");
	tag = input_tag(reply.body, "music-tags");
	g_assert_nonnull(tag);
	assert_lacks(tag, "checked");
	g_clear_pointer(&tag, g_free);
	assert_contains(reply.body, "Saved.");
	save_page("settings-tags-off.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/settings", "/music/settings", "tags_form=yes&tags=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_true(axis_music_tags_at_import(fx->music));
	reply = get_as(fx, fx->viewer, "/music/settings");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);

	/* Two songs of the album filed without tags by its import. */
	album = add_copperfen(fx);
	href = g_strdup_printf("href=\"/music/albums/%" G_GINT64_FORMAT "\"", album);
	sql = g_strdup_printf("INSERT INTO import (module, owner_id, title_id, title_label, source_path, state,"
		" release_name, finished_at) SELECT 'music', a.id, a.title_id, 'Copperfen Nights', 'downloads/untagged',"
		" 'imported', 'Bo Sample - Copperfen Nights (2019) [FLAC]', now() FROM music_album a WHERE a.id = %"
		G_GINT64_FORMAT " RETURNING id", album);
	import = axis_test_db_query(fx->t->db, sql);
	g_assert_nonnull(import);
	for (i = 1; i <= 2; i++) {
		g_autofree gchar *file = NULL;

		g_free(sql);
		sql = g_strdup_printf("INSERT INTO library_file (root_id, volume_id, rel_path, kind, size, mtime_sec,"
			" mtime_nsec, ctime_sec, ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads, state,"
			" first_seen_generation, last_seen_generation, changed_generation, changed) SELECT r.id, r.volume_id,"
			" 'Bo Sample/Copperfen Nights (2019)/0%u - Song.flac', 'audio', 1, 1, 0, 1, 0, %u, 1, false, false,"
			" false, 'present', 1, 1, 1, false FROM library_root r ORDER BY r.id LIMIT 1 RETURNING id", i,
			987660 + i);
		file = axis_test_db_query(fx->t->db, sql);
		g_assert_nonnull(file);
		g_free(sql);
		sql = g_strdup_printf("INSERT INTO music_file (album_id, file_id, format, tags, tags_note, import_id) VALUES"
			" (%" G_GINT64_FORMAT ", %s, 'FLAC', 'own', '" NOT_PROVEN "', %s)", album, file, import);
		axis_test_db_exec(fx->t->db, sql);
	}
	reply = album_page(fx, fx->admin, album);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Filed without tags: 2 songs, filed as they came. Why: " NOT_PROVEN ".");
	assert_csp_clean(reply.body);
	save_page("album-untagged.html", reply.body);
	axis_test_reply_clear(&reply);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The album </span><bdi>Copperfen Nights by Bo Sample</bdi><span> was filed without "
		"tags: its songs are in the library as they came, because " NOT_PROVEN ".");
	assert_contains(reply.body, href);
	assert_contains(reply.body, "Open the album");
	save_page("attention-untagged.html", reply.body);
	axis_test_reply_clear(&reply);
	/* (What the notice's ending is told by, read as the notice stands.) */
	state = untagged_state(fx, album);
	g_assert_cmpstr(state, ==, "untagged");
	g_clear_pointer(&state, g_free);

	/* One of them with Axis's tags: the line counts the other; no notice. */
	axis_test_db_exec(fx->t->db, "UPDATE music_file SET tags = 'axis', tags_note = NULL WHERE id = (SELECT min(id)"
		" FROM music_file)");
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "Filed without tags: 1 song, filed as it came. Why: " NOT_PROVEN ".");
	axis_test_reply_clear(&reply);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_lacks(reply.body, "was filed without tags");
	axis_test_reply_clear(&reply);
	/* Ended so: a song of the latest import has Axis's tags. */
	state = untagged_state(fx, album);
	g_assert_cmpstr(state, ==, "tagged");
	g_clear_pointer(&state, g_free);

	/* Every song with its tags: no line. */
	axis_test_db_exec(fx->t->db, "UPDATE music_file SET tags = 'axis', tags_note = NULL");
	reply = album_page(fx, fx->admin, album);
	assert_lacks(reply.body, "Filed without tags");
	axis_test_reply_clear(&reply);

	/* Of a format Axis does not write: the line says why, no notice. */
	axis_test_db_exec(fx->t->db, "UPDATE music_file SET tags = 'own', tags_note = '" NOT_WRITTEN "'");
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "Filed without tags: 2 songs, filed as they came. Why: " NOT_WRITTEN ".");
	axis_test_reply_clear(&reply);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_lacks(reply.body, "was filed without tags");
	axis_test_reply_clear(&reply);
	/* And one of them not proven among them: still no notice (not every
	 * song failed). */
	axis_test_db_exec(fx->t->db, "UPDATE music_file SET tags_note = '" NOT_PROVEN "' WHERE id = (SELECT min(id)"
		" FROM music_file)");
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_lacks(reply.body, "was filed without tags");
	axis_test_reply_clear(&reply);

	/* Filed as they came with the setting off: no notice either, and the
	 * probe says why; no song recorded of an import, it says that. */
	axis_test_db_exec(fx->t->db, "UPDATE music_file SET tags = 'own', tags_note = NULL");
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_lacks(reply.body, "was filed without tags");
	axis_test_reply_clear(&reply);
	state = untagged_state(fx, album);
	g_assert_cmpstr(state, ==, "own");
	g_clear_pointer(&state, g_free);
	axis_test_db_exec(fx->t->db, "UPDATE music_file SET import_id = NULL");
	state = untagged_state(fx, album);
	g_assert_cmpstr(state, ==, "none");
	g_clear_pointer(&state, g_free);
}

/*
 * Spec (music): Switching it on (task 8.3).  Music settings says that Fix
 * tags is off, and its button leads to a page that says what switching it on
 * permits and that nothing is written yet; only that page's button switches
 * it on, neither the Settings page nor the form of Music settings.  Off
 * again is one press.  What Fix tags keeps is ticked and saved apart from
 * the switch, and a share out of its bounds is refused with everything else
 * of its form.  All of it is an administrator's.
 */
static void
test_fix_tags_switch(Fixture *fx, gconstpointer data)
{
	static const gchar page[] = "/music/settings/fix-tags";
	g_autoptr(GError) error = NULL;
	g_autofree gchar *tag = NULL;
	AxisTestReply reply;

	(void)data;
	switch_music(fx, TRUE);
	reply = get_as(fx, fx->admin, "/music/settings");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "id=\"fix-tags\"");
	assert_contains(reply.body, "Fix tags is off.");
	assert_contains(reply.body, "While it is off, Axis starts no new write of their tags. While Fix tags is off, "
		"Axis still finishes or puts back a write that it began.");
	assert_contains(reply.body, "Fix tags does not rename a file or a folder.");
	assert_contains(reply.body, "href=\"/music/settings/fix-tags\"");
	assert_contains(reply.body, ">Switch Fix tags on</a>");
	assert_lacks(reply.body, "Switch Fix tags off");
	assert_csp_clean(reply.body);
	save_page("settings-fix-tags.html", reply.body);
	axis_test_reply_clear(&reply);

	/* What it permits, before it is on. */
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Switch Fix tags on?");
	assert_contains(reply.body, "Axis may then write the tags of albums in your Music folders, only through a plan that a person reviewed and confirmed.");
	assert_contains(reply.body, "Each original goes to the recycle folder of its disk.");
	assert_contains(reply.body, "Axis still finishes or puts back a write that it began");
	assert_contains(reply.body, "nothing is written until a person confirms there.");
	assert_contains(reply.body, "It does not rename a file or a folder.");
	assert_contains(reply.body, ">Leave it off</a>");
	assert_csp_clean(reply.body);
	save_page("fix-tags-switch.html", reply.body);
	axis_test_reply_clear(&reply);
	g_assert_false(axis_music_fix_tags(fx->music));

	/* No other page switches it on, nor shows it. */
	reply = get_as(fx, fx->admin, "/admin/settings");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "name=\"music.fix_tags_room_share\"");
	assert_lacks(reply.body, "\"music.fix_tags\"");
	assert_lacks(reply.body, "music.fix_tags_tried");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/admin/settings", "/admin/settings/music",
		"music.fix_tags=true&music.fix_tags_tried=1+1+ann");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/settings", "/music/settings", "tags_form=yes&tags=yes&switch=on");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, page, page, "switch=yes");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	g_assert_false(axis_music_fix_tags(fx->music));
	g_assert_false(axis_settings_is_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS_TRIED));

	/* An administrator's only, the page and the press alike, and never
	 * without the form's token. */
	reply = get_as(fx, fx->viewer, page);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, "/music", page, "switch=on");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, NULL, page, "switch=on");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_false(axis_music_fix_tags(fx->music));
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: Fix tags switched *"), ==, 0);

	/* On, and off. */
	reply = post_as(fx, fx->admin, page, page, "switch=on");
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "/music/settings");
	axis_test_reply_clear(&reply);
	g_assert_true(axis_music_fix_tags(fx->music));
	reply = get_as(fx, fx->admin, "/music/settings");
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: Fix tags switched on by=root *"), ==, 1);
	assert_contains(reply.body, "Fix tags is on.");
	assert_contains(reply.body, ">Switch Fix tags off</button>");
	assert_lacks(reply.body, "Switch Fix tags on");
	save_page("settings-fix-tags-on.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	/* (A run that waits, for days maybe, is over with the switch.) */
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_plan (scope, label, state, made_by, compared_at) VALUES ('all',"
		" 'All albums', 'ready', 'alice', now());"
		"INSERT INTO music_tag_run (plan_id, state, field_groups, room_share, confirmed_by, waits_for, waits_until) SELECT id,"
		" 'waiting', '{release}', 50, 'alice', 'room', now() + interval '2 days' FROM music_tag_plan");
	reply = post_as(fx, fx->admin, "/music/settings", page, "switch=off");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_run WHERE stop_asked"), ==, 1);
	axis_test_db_exec(fx->t->db, "DELETE FROM music_tag_run; DELETE FROM music_tag_plan");
	g_assert_false(axis_music_fix_tags(fx->music));
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: Fix tags switched off by=root *"), ==, 1);

	/* What it keeps. */
	reply = post_as(fx, fx->admin, "/music/settings", "/music/settings",
		"keep_form=yes&keep_title=yes&keep_original_date=yes&room_share=30");
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "fix-tags-keep");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_music_fix_tags_keep(fx->music), ==, 1u << AXIS_MUSIC_FIX_GROUP_TITLE |
		1u << AXIS_MUSIC_FIX_GROUP_ORIGINAL_DATE);
	g_assert_cmpuint(axis_music_fix_tags_room_share(fx->music), ==, 30);
	g_assert_false(axis_music_fix_tags(fx->music));
	reply = get_as(fx, fx->admin, "/music/settings");
	tag = input_tag(reply.body, "fix-keep-title");
	g_assert_nonnull(tag);
	assert_contains(tag, "checked");
	g_free(tag);
	tag = input_tag(reply.body, "fix-keep-artist");
	g_assert_nonnull(tag);
	assert_lacks(tag, "checked");
	axis_test_reply_clear(&reply);
	/* Refused: nothing is stored, and the form keeps what was sent. */
	reply = post_as(fx, fx->admin, "/music/settings", "/music/settings", "keep_form=yes&keep_artist=yes&room_share=95");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Not saved: ");
	g_free(tag);
	tag = input_tag(reply.body, "fix-keep-artist");
	g_assert_nonnull(tag);
	assert_contains(tag, "checked");
	g_free(tag);
	tag = input_tag(reply.body, "fix-keep-title");
	g_assert_nonnull(tag);
	assert_lacks(tag, "checked");
	g_free(tag);
	tag = input_tag(reply.body, "fix-room-share");
	g_assert_nonnull(tag);
	assert_contains(tag, "value=\"95\"");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_music_fix_tags_room_share(fx->music), ==, 30);
	g_assert_cmpuint(axis_music_fix_tags_keep(fx->music), !=, 0);
	reply = post_as(fx, fx->admin, "/music/settings", "/music/settings", "keep_form=yes&room_share=30");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_music_fix_tags_keep(fx->music), ==, 0);
}

/*
 * (Task 8.3.)  Where replaced files are kept for less than a day, the page
 * that switches Fix tags on says that it writes nothing meanwhile, and links
 * to the setting under the name that the Settings page has for it.
 */
static void
test_fix_tags_kept_too_short(Fixture *fx, gconstpointer data)
{
	static const gchar link[] = "href=\"/admin/settings#setting-import-recycle_retention\"";
	g_autoptr(GError) error = NULL;
	g_autofree gchar *field = NULL;
	AxisTestReply reply;

	(void)data;
	switch_music(fx, TRUE);
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_RETENTION, "86400", &error));
	g_assert_no_error(error);
	reply = get_as(fx, fx->admin, "/music/settings/fix-tags");
	assert_contains(reply.body, "Each original goes to the recycle folder of its disk.");
	assert_lacks(reply.body, link);
	axis_test_reply_clear(&reply);

	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_RETENTION, "43200", &error));
	g_assert_no_error(error);
	reply = get_as(fx, fx->admin, "/music/settings/fix-tags");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Each original goes to the recycle folder of its disk. The setting ");
	assert_contains(reply.body, link);
	assert_contains(reply.body, ">Keep files replaced by an upgrade for</a>");
	assert_contains(reply.body, " is 12 hours now, and Fix tags writes nothing while it is less than a day.");
	assert_lacks(reply.body, "as set now");
	assert_csp_clean(reply.body);
	save_page("fix-tags-switch-kept-too-short.html", reply.body);
	axis_test_reply_clear(&reply);

	/* The link leads to the setting's own field. */
	reply = get_as(fx, fx->admin, "/admin/settings");
	field = input_tag(reply.body, "setting-import-recycle_retention");
	g_assert_nonnull(field);
	axis_test_reply_clear(&reply);
}

/* (Stage 4.)  Files of @album in its Music folder for its counted release's
 * tracks 1 to @songs, as recognition links them: rows of the index and the
 * album's songs, no file on disk. */
static void
own_songs(
	Fixture *fx,
	gint64   album,
	guint    songs
){
	g_autofree gchar *sql = g_strdup_printf(
		"WITH t AS (SELECT tr.id, tr.recording_id, row_number() OVER (ORDER BY tr.medium, tr.position) AS n"
		"  FROM music_album a JOIN meta_music_group g ON g.title_id = a.title_id"
		"  JOIN meta_music_track tr ON tr.release_id = g.reference_release_id WHERE a.id = %" G_GINT64_FORMAT "),"
		" f AS (INSERT INTO library_file (root_id, volume_id, rel_path, kind, size, mtime_sec, mtime_nsec, ctime_sec,"
		"  ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads, state, first_seen_generation,"
		"  last_seen_generation, changed_generation, changed)"
		"  SELECT a.root_id, %" G_GINT64_FORMAT ", 'Bo Sample/Copperfen Nights/' || lpad(t.n::text, 2, '0') || '.flac',"
		"  'audio', 1000, 1600000000, 0, 1600000000, 0, 900000 + t.n, 1, false, false, false, 'present', 1, 1, 1, false"
		"  FROM t JOIN music_album a ON a.id = %" G_GINT64_FORMAT " WHERE t.n <= %u RETURNING id, rel_path)"
		" INSERT INTO music_file (album_id, track_id, recording_id, file_id, format, tags, came)"
		" SELECT %" G_GINT64_FORMAT ", t.id, t.recording_id, f.id, 'FLAC', 'own', 'identify' FROM t JOIN f"
		" ON f.rel_path = 'Bo Sample/Copperfen Nights/' || lpad(t.n::text, 2, '0') || '.flac'",
		album, fx->volume_id, album, songs, album);

	axis_test_db_exec(fx->t->db, sql);
}

/*
 * Spec (web-shell): What a person has comes first; An owned album.  An album
 * with some of its songs is first in Music's results, its card opens its
 * page in Music, and its title page has one button to it.
 */
static void
test_search_in_library(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *own = NULL;
	g_autofree gchar *button = NULL;
	g_autofree gchar *path = NULL;
	AxisTestReply reply;
	const gchar *had;
	const gchar *card;
	const gchar *rest;
	gint64 title;
	gint64 album;

	switch_music(fx, TRUE);
	album = add_copperfen_with_folder(fx);
	title = title_of(fx, AXIS_TEST_MB_B1);
	own = g_strdup_printf("href=\"/music/albums/%" G_GINT64_FORMAT "?from=%%2Fsearch%%3F", album);
	button = g_strdup_printf("<a class=\"button button-primary\" href=\"/music/albums/%" G_GINT64_FORMAT "\">", album);
	path = g_strdup_printf("/title/%" G_GINT64_FORMAT, title);

	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, button);
	assert_contains(reply.body, "Open in Music</a>");
	axis_test_reply_clear(&reply);

	own_songs(fx, album, 12);
	reply = get_as(fx, fx->admin, "/search?q=Copperfen+Nights&kind=music");
	g_assert_cmpuint(reply.status, ==, 200);
	had = strstr(reply.body, ">In your library</h3>");
	card = strstr(reply.body, own);
	rest = strstr(reply.body, ">Other albums</h3>");
	g_assert_nonnull(had);
	g_assert_nonnull(card);
	g_assert_nonnull(rest);
	g_assert_true(had < card && card < rest);
	assert_csp_clean(reply.body);
	save_page("search-in-library.html", reply.body);
	axis_test_reply_clear(&reply);

	/* Its artist's page says so too. */
	{
		g_autofree gchar *page = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT, artist_of(fx, AXIS_TEST_MB_A1));

		reply = get_as(fx, fx->admin, page);
		assert_contains(reply.body, ">In your library</span>");
		axis_test_reply_clear(&reply);
	}

	/* Spec (title-search): Only the library.  The album and its artist, by
	 * the artist's name too; an administrator's search that was sent asks
	 * MusicBrainz nothing with the switch on. */
	{
		guint asked = axis_test_plex_n_requests(fx->mb->api) + axis_test_plex_n_requests(fx->mb->images);

		reply = get_as(fx, fx->admin, "/search?q=Copperfen+Nights&kind=music&library=1");
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, own);
		assert_lacks(reply.body, "Other albums");
		assert_lacks(reply.body, "Press Enter to look for artists");
		assert_lacks(reply.body, "search-music-ask");
		assert_lacks(reply.body, "on Add music");
		assert_csp_clean(reply.body);
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->admin, "/search?q=Bo+Sample&library=1");
		assert_contains(reply.body, own);
		assert_contains(reply.body, "href=\"/music/artists/");
		axis_test_reply_clear(&reply);
		/* A stored album that the library does not have. */
		reply = get_as(fx, fx->admin, "/search?q=Nowhere+Example&kind=music&library=1");
		assert_contains(reply.body, "No albums in your library match");
		axis_test_reply_clear(&reply);
		g_assert_cmpuint(axis_test_plex_n_requests(fx->mb->api) + axis_test_plex_n_requests(fx->mb->images), ==,
			asked);
	}

	reply = get_as(fx, fx->admin, path);
	assert_contains(reply.body, button);
	assert_contains(reply.body, "Open in your library</a>");
	assert_lacks(reply.body, "<a class=\"film-mark");
	axis_test_reply_clear(&reply);
}

/* The token of album @album's folders on a confirmation of Get the missing
 * songs. */
static gchar *
folders_token(
	const gchar *body,
	gint64       album
){
	g_autofree gchar *name = g_strdup_printf("folders-%" G_GINT64_FORMAT, album);
	g_autofree gchar *field = input_named(body, name);
	const gchar *value;

	g_assert_nonnull(field);
	value = strstr(field, "value=\"");
	g_assert_nonnull(value);
	value += strlen("value=\"");
	g_assert_true(strlen(value) >= 32);
	return g_strndup(value, 32);
}

/*
 * Spec (music): The list; Get the missing songs.  An album with 10 of its
 * 12 songs and its switch off is listed by default and not with "at most
 * 1"; a viewer sees it without boxes or forms; "Get the missing songs" of
 * the ticked album goes to a confirmation that says what it does and
 * changes nothing, and only the confirmed post turns its switch on.
 */
static void
test_missing_songs(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *token = NULL;
	g_autofree gchar *box = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *switched = NULL;
	AxisTestReply reply;
	gint64 album;

	(void)data;
	switch_music(fx, TRUE);
	album = add_copperfen_with_folder(fx);
	g_assert_true(axis_music_set_switch(fx->music, album, FALSE, "root", &error));
	g_assert_no_error(error);
	own_songs(fx, album, 10);
	box = g_strdup_printf("name=\"album-%" G_GINT64_FORMAT "\"", album);
	switched = g_strdup_printf("SELECT get_missing::int FROM music_album WHERE id = %" G_GINT64_FORMAT, album);

	reply = get_as(fx, fx->admin, "/music/missing");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Copperfen Nights");
	assert_contains(reply.body, "10 of 12");
	assert_contains(reply.body, box);
	assert_contains(reply.body, "action=\"/music/missing/get\"");
	assert_contains(reply.body, "Get the missing songs");
	assert_csp_clean(reply.body);
	save_page("missing.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/missing?most=1");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "No album lacks that few songs.");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/music/missing?most=any");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "10 of 12");
	assert_lacks(reply.body, box);
	assert_no_action(reply.body);
	axis_test_reply_clear(&reply);

	/* The confirmation: what it does, and nothing changed. */
	form = g_strdup_printf("album-%" G_GINT64_FORMAT "=yes", album);
	reply = post_as(fx, fx->admin, "/music/missing", "/music/missing/get", form);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Axis looks for the 2 missing songs of this album. Nothing that is there now "
		"changes.");
	/* (Stage 4: where the songs go, and which it skips.) */
	assert_contains(reply.body, "Axis files the 2 it lacks (Marrowfield and Last Ferry) into the album&#39;s own folder,"
		" as the naming setting names it, and skips the 10 it has (Copperfen Nights, Lantern Weather,");
	assert_contains(reply.body, "name=\"confirm\"");
	token = folders_token(reply.body, album);
	assert_csp_clean(reply.body);
	save_page("missing-confirm.html", reply.body);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, switched), ==, 0);
	/* Nothing ticked, or a viewer: refused. */
	reply = post_as(fx, fx->admin, "/music/missing", "/music/missing/get", "confirm=yes");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	g_free(form);
	form = g_strdup_printf("confirm=yes&album-%" G_GINT64_FORMAT "=yes", album);
	reply = post_as(fx, fx->viewer, "/music/missing", "/music/missing/get", form);
	g_assert_cmpuint(reply.status, !=, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, switched), ==, 0);

	/* Confirmed without the folders the page named: shown again, nothing
	 * changed. */
	reply = post_as(fx, fx->admin, "/music/missing", "/music/missing/get", form);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The folders of an album changed since the page was shown. Nothing was changed: read it"
		" again below.");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, switched), ==, 0);

	/* Confirmed: the switch on, and no folder of the person's recorded
	 * (the album has none). */
	g_free(form);
	form = g_strdup_printf("confirm=yes&album-%" G_GINT64_FORMAT "=yes&folders-%" G_GINT64_FORMAT "=%s", album, album,
		token);
	reply = post_as(fx, fx->admin, "/music/missing", "/music/missing/get", form);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=getting");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, switched), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE missing_folders IS NOT NULL"), ==, 0);

	/* (Stage 4.)  The album's folder holds the person's songs, as
	 * recognition linked them: the page says the songs go beside them, and
	 * the confirmation records the folders it named for the import. */
	g_assert_true(axis_music_set_switch(fx->music, album, FALSE, "root", &error));
	g_assert_no_error(error);
	{
		g_autofree gchar *sql = g_strdup_printf("INSERT INTO music_disk_unit (root_id, kind, path, shown, files, file_ids,"
			" stamp, files_read, state, album_id, name_album) SELECT a.root_id, 'album', 'Bo Sample/Copperfen Nights',"
			" 'Bo Sample/Copperfen Nights', count(*), array_agg(f.file_id), repeat('0', 64), true, 'sure', a.id,"
			" 'Copperfen Nights' FROM music_album a JOIN music_file f ON f.album_id = a.id WHERE a.id = %" G_GINT64_FORMAT
			" GROUP BY a.id, a.root_id RETURNING id", album);

		g_free(axis_test_db_query(fx->t->db, sql));
		g_free(sql);
		sql = g_strdup_printf("UPDATE music_album SET folder = 'Bo Sample/Copperfen Nights' WHERE id = %" G_GINT64_FORMAT
			" RETURNING id", album);
		g_free(axis_test_db_query(fx->t->db, sql));
	}
	g_free(form);
	form = g_strdup_printf("album-%" G_GINT64_FORMAT "=yes", album);
	reply = post_as(fx, fx->admin, "/music/missing", "/music/missing/get", form);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Axis files the 2 it lacks (Marrowfield and Last Ferry) into your folder Bo Sample/"
		"Copperfen Nights, beside your songs there, and skips the 10 it has");
	g_free(token);
	token = folders_token(reply.body, album);
	axis_test_reply_clear(&reply);
	g_free(form);
	form = g_strdup_printf("confirm=yes&album-%" G_GINT64_FORMAT "=yes&folders-%" G_GINT64_FORMAT "=%s", album, album,
		token);
	reply = post_as(fx, fx->admin, "/music/missing", "/music/missing/get", form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, switched), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE missing_folders = ARRAY['Bo Sample/Copperfen"
		" Nights'] AND missing_by = 'root' AND missing_at IS NOT NULL"), ==, 1);
}

/*
 * Spec (music): Albums on disk that wait; An answer; None of these.  Music
 * on disk shows the progress and a folder that waits with its answers,
 * for administrators only; its notice names the folder and links to its
 * row; six folders make one notice that counts them; an answer is written
 * for the job, and the page asks MusicBrainz nothing.
 */
static void
test_on_disk(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *sql = NULL;
	g_autofree gchar *unit = NULL;
	g_autofree gchar *row = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *answer = NULL;
	g_autofree gchar *form = NULL;
	AxisTestReply reply;
	gint64 root;
	gint64 title;
	guint before;
	guint i;

	(void)data;
	switch_music(fx, TRUE);
	root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "music", AXIS_MEDIA_MUSIC);
	title = find_copperfen(fx);
	sql = g_strdup_printf("INSERT INTO music_disk_unit (root_id, kind, path, shown, files, stamp, files_read, state,"
		" code, reason, candidates, read_artist, read_album) VALUES (%" G_GINT64_FORMAT ", 'album',"
		" 'Bo Sample/Copperfen', 'Bo Sample/Copperfen', 12, '%064d', true, 'asked', 'two_groups',"
		" 'The files fit 2 albums of that title. Choose the one it is.', '{%" G_GINT64_FORMAT "}', 'Bo Sample',"
		" 'Copperfen Nights')"
		" RETURNING id", root, 0, title);
	unit = axis_test_db_query(fx->t->db, sql);
	g_assert_nonnull(unit);
	row = g_strdup_printf("href=\"/music/on-disk?unit=%s\"", unit);
	page = g_strdup_printf("/music/on-disk?unit=%s", unit);
	answer = g_strdup_printf("/music/on-disk/%s/answer", unit);
	before = axis_test_musicbrainz_requests(fx->mb);

	reply = get_as(fx, fx->admin, "/music/on-disk");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Music on disk");
	assert_contains(reply.body, ">Progress<");
	assert_contains(reply.body, "Axis has checked 1 of 1 album folder: 0 recognized, 1 waits for you, 0 not "
		"recognized.");
	assert_contains(reply.body, "Axis only reads tags and folder names here. It changes nothing on disk. When it is "
		"sure of an album, it adds the album to Music with Get this album off, so nothing is searched for or downloaded "
		"until you turn that on. It looks albums up at MusicBrainz&#39;s pace, so a large collection takes hours or days.");
	assert_contains(reply.body, ">Waiting for you<");
	assert_contains(reply.body, ">Not checked yet<");
	assert_contains(reply.body, ">Loose songs<");
	assert_contains(reply.body, "Bo Sample/Copperfen");
	assert_contains(reply.body, "12 audio files in the library folder ");
	assert_contains(reply.body, "The files fit 2 albums of that title. Choose the one it is.");
	/* One album asked about: yes or no, and it is not listed again. */
	assert_contains(reply.body, ">Yes, it is this album</button>");
	assert_contains(reply.body, ">No, it is another album</button>");
	assert_lacks(reply.body, "It is Copperfen Nights (2019) by Bo Sample");
	assert_lacks(reply.body, "None of these");
	assert_contains(reply.body, ">Search for the album</a>");
	assert_contains(reply.body, "Axis applies your answer on its next pass, usually within a minute: it adds the "
		"album to Music with the folder&#39;s files as its songs. Nothing on disk changes either way.");
	assert_contains(reply.body, answer);
	assert_csp_clean(reply.body);
	save_page("on-disk.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/on-disk?show=pending");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Axis has checked every folder.");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/on-disk?show=songs");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "No loose songs were found.");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/music/on-disk");
	g_assert_cmpuint(reply.status, !=, 200);
	axis_test_reply_clear(&reply);

	/* Its notice names it and links to its row. */
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<bdi>Bo Sample/Copperfen</bdi><span> in Music waits for you. Axis is not sure which "
		"album it is.");
	assert_contains(reply.body, row);
	axis_test_reply_clear(&reply);

	/* Six: one notice that counts them. */
	for (i = 1; i <= 5; i++) {
		g_free(sql);
		sql = g_strdup_printf("INSERT INTO music_disk_unit (root_id, kind, path, shown, files, stamp, files_read,"
			" state, code, candidates) VALUES (%" G_GINT64_FORMAT ", 'album', 'Other/Folder %u', 'Other/Folder %u',"
			" 3, '%064u', true, 'asked', 'near', '{%" G_GINT64_FORMAT "}') RETURNING id", root, i, i, i, title);
		g_free(axis_test_db_query(fx->t->db, sql));
	}
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "6 album folders in Music wait for you. Axis is not sure which album each one is.");
	assert_contains(reply.body, "href=\"/music/on-disk?show=asked\"");
	assert_lacks(reply.body, row);
	axis_test_reply_clear(&reply);

	/* Two albums asked about: each listed, a button for each, and None of
	 * these. */
	{
		gint64 remixes = title_of(fx, AXIS_TEST_MB_B8);
		g_autofree gchar *two = NULL;
		g_autofree gchar *two_page = NULL;

		g_assert_cmpint(remixes, >, 0);
		g_free(sql);
		sql = g_strdup_printf("INSERT INTO music_disk_unit (root_id, kind, path, shown, files, stamp, files_read,"
			" state, code, reason, candidates) VALUES (%" G_GINT64_FORMAT ", 'album', 'Bo Sample/Two', 'Bo Sample/Two',"
			" 4, '%064d', true, 'asked', 'two_groups', 'The files fit 2 albums of that title. Choose the one it is.',"
			" '{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}') RETURNING id", root, 9, title, remixes);
		two = axis_test_db_query(fx->t->db, sql);
		g_assert_nonnull(two);
		two_page = g_strdup_printf("/music/on-disk?unit=%s", two);
		reply = get_as(fx, fx->admin, two_page);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "<li>Copperfen Nights (2019) by Bo Sample");
		assert_contains(reply.body, ">It is Copperfen Nights (2019) by Bo Sample</button>");
		assert_contains(reply.body, ">It is Copperfen Nights (Remixes) (2020) by Bo Sample</button>");
		assert_contains(reply.body, ">None of these</button>");
		assert_lacks(reply.body, "Yes, it is this album");
		assert_contains(reply.body, ">Every folder that waits for you</a>");
		assert_csp_clean(reply.body);
		axis_test_reply_clear(&reply);
		g_free(sql);
		sql = g_strdup_printf("UPDATE music_disk_unit SET state = 'not_recognized', code = 'none_of_these' WHERE id ="
			" %s RETURNING id", two);
		g_free(axis_test_db_query(fx->t->db, sql));
	}

	/* An answer that is not one of its own, then "It is" it: written, and
	 * the job queued. */
	reply = post_as(fx, fx->admin, page, answer, "title=999999");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	g_free(form);
	form = g_strdup_printf("title=%" G_GINT64_FORMAT, title);
	reply = post_as(fx, fx->viewer, page, answer, form);
	g_assert_cmpuint(reply.status, !=, 303);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, page, answer, form);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=answered");
	axis_test_reply_clear(&reply);
	g_free(sql);
	sql = g_strdup_printf("SELECT state || ' ' || answer_title_id || ' ' || decided_by FROM music_disk_unit"
		" WHERE id = %s", unit);
	{
		g_autofree gchar *state = axis_test_db_query(fx->t->db, sql);
		g_autofree gchar *want = g_strdup_printf("pending %" G_GINT64_FORMAT " root", title);

		g_assert_cmpstr(state, ==, want);
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = 'music.identify'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 0);
	/* Answered: a second answer is refused. */
	reply = post_as(fx, fx->admin, page, answer, "title=0");
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "You said this is Copperfen Nights (2019) by Bo Sample. Axis links the files that fit on its next "
		"pass, usually within a minute.");
	axis_test_reply_clear(&reply);

	/* (Review of pull request 207, finding 6.)  A folder that waits shows
	 * why; one the scan missed is not listed, and the counts leave it
	 * out. */
	g_free(sql);
	sql = g_strdup_printf("INSERT INTO music_disk_unit (root_id, kind, path, shown, files, stamp, files_read, state,"
		" attempts, problem, retry_after) VALUES (%" G_GINT64_FORMAT ", 'album', 'Bo Sample/Waits', 'Bo Sample/Waits',"
		" 2, '%064d', true, 'pending', 1, 'MusicBrainz did not answer for this folder (a made-up failure). Axis asks"
		" again later.', now() + interval '1 hour') RETURNING id", root, 7);
	g_free(axis_test_db_query(fx->t->db, sql));
	g_free(sql);
	sql = g_strdup_printf("INSERT INTO music_disk_unit (root_id, kind, path, shown, files, stamp, files_read, state,"
		" code, decided_by, gone_at) VALUES (%" G_GINT64_FORMAT ", 'album', 'Bo Sample/Missed', 'Bo Sample/Missed', 2,"
		" '%064d', true, 'not_recognized', 'none_of_these', 'root', now()) RETURNING id", root, 8);
	g_free(axis_test_db_query(fx->t->db, sql));
	reply = get_as(fx, fx->admin, "/music/on-disk?show=pending");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Bo Sample/Waits");
	assert_contains(reply.body, "MusicBrainz did not answer for this folder (a made-up failure). Axis asks again "
		"later.");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/on-disk?show=not_recognized");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "Bo Sample/Missed");
	axis_test_reply_clear(&reply);
	/* (The page asked MusicBrainz nothing.) */
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, before);
}

/* ── Many folders of Music on disk at once ──────────────────────── */

/* Copperfen Nights with its releases stored, and Tidewater Almanac; *@root
 * the Music folder. */
static gint64
disk_albums(
	Fixture *fx,
	gint64  *root,
	gint64  *other
){
	switch_music(fx, TRUE);
	(void)add_copperfen_with_folder(fx);
	*root = query_int(fx, "SELECT id FROM library_root WHERE media_type = 'music'");
	(void)open_bo_sample(fx);
	*other = title_of(fx, AXIS_TEST_MB_B2);
	g_assert_cmpint(*other, >, 0);
	return title_of(fx, AXIS_TEST_MB_B1);
}

/* @n folders "@name/001" and so on that wait with the album @title proposed:
 * each with a file for every track of its reference release, of which the last
 * @off are songs of nothing, as recognition reads them.  Folders of one test
 * are each of a @name of its own. */
static void
add_folders(
	Fixture     *fx,
	gint64       root,
	gint64       title,
	const gchar *name,
	guint        n,
	guint        off,
	const gchar *code,
	const gchar *reason
){
	g_autofree gchar *files = NULL;
	g_autofree gchar *read = NULL;
	g_autofree gchar *units = NULL;

	files = g_strdup_printf("INSERT INTO library_file (root_id, volume_id, rel_path, kind, size, mtime_sec, mtime_nsec,"
		" ctime_sec, ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads, state, first_seen_generation,"
		" last_seen_generation, changed_generation, changed) SELECT %" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", '%s/' ||"
		" lpad(k::text, 3, '0') || '/' || lpad(t.position::text, 2, '0') || '.flac', 'audio', 1000, 1600000000, 0,"
		" 1600000000, 0, (SELECT coalesce(max(inode), 0) FROM library_file) + row_number() OVER (), 1, false, false, false,"
		" 'present', 1, 1, 1, false FROM generate_series(1, %u) k, meta_music_track t JOIN meta_music_group g ON"
		" g.reference_release_id = t.release_id WHERE g.title_id = %" G_GINT64_FORMAT, root, fx->volume_id, name, n, title);
	axis_test_db_exec(fx->t->db, files);
	read = g_strdup_printf("INSERT INTO music_disk_file (file_id, size, inode, mtime_sec, mtime_nsec, ok, codec,"
		" duration_ms, track, track_total, title, artist, album_artist, album) SELECT f.id, f.size, f.inode, f.mtime_sec,"
		" f.mtime_nsec, true, 'flac', CASE WHEN t.position > r.track_count - %u THEN 1000 ELSE t.length_ms END,"
		" CASE WHEN t.position > r.track_count - %u THEN 90 + t.position ELSE t.position END, r.track_count,"
		" CASE WHEN t.position > r.track_count - %u THEN 'Unheard Of ' || t.position ELSE t.title END, 'Bo Sample',"
		" 'Bo Sample', 'Copperfen Nights' FROM library_file f JOIN meta_music_group g ON g.title_id = %" G_GINT64_FORMAT
		" JOIN (SELECT release_id, count(*) AS track_count FROM meta_music_track GROUP BY release_id) r"
		" ON r.release_id = g.reference_release_id JOIN meta_music_track t ON t.release_id = r.release_id"
		" WHERE f.rel_path LIKE '%s/%%' AND f.rel_path LIKE '%%/' || lpad(t.position::text, 2, '0') || '.flac'", off, off,
		off, title, name);
	axis_test_db_exec(fx->t->db, read);
	units = g_strdup_printf("INSERT INTO music_disk_unit (root_id, kind, path, shown, files, file_ids, stamp, files_read,"
		" state, code, reason, candidates, title_id, read_artist, read_album) SELECT %" G_GINT64_FORMAT ", 'album',"
		" regexp_replace(rel_path, '/[^/]*$', ''), regexp_replace(rel_path, '/[^/]*$', ''), count(*), array_agg(id),"
		" repeat('0', 64), true, 'asked', '%s', '%s', '{%" G_GINT64_FORMAT "}', %" G_GINT64_FORMAT ", 'Bo Sample',"
		" 'Copperfen Nights' FROM library_file WHERE rel_path LIKE '%s/%%' GROUP BY 2, 3, 4", root, code, reason, title,
		title, name);
	axis_test_db_exec(fx->t->db, units);
}

static gint64
unit_named(
	Fixture     *fx,
	const gchar *path
){
	g_autofree gchar *sql = g_strdup_printf("SELECT id FROM music_disk_unit WHERE path = '%s'", path);
	const gint64 id = query_int(fx, sql);

	g_assert_cmpint(id, >, 0);
	return id;
}

/* Whether the box of folder @unit in @body, which it has, is ticked. */
static gboolean
box_ticked(
	const gchar *body,
	gint64       unit
){
	g_autofree gchar *name = g_strdup_printf("folder-%" G_GINT64_FORMAT, unit);
	g_autofree gchar *box = input_named(body, name);

	g_assert_nonnull(box);
	return strstr(box, "checked") != NULL;
}

static guint
boxes_ticked(const gchar *body)
{
	g_autoptr(GRegex) box = g_regex_new("<input[^>]*name=\"folder-[0-9]+\"[^>]*>", 0, 0, NULL);
	g_autoptr(GMatchInfo) match = NULL;
	guint n = 0;

	g_regex_match(box, body, 0, &match);
	while (g_match_info_matches(match)) {
		g_autofree gchar *tag = g_match_info_fetch(match, 0);

		n += strstr(tag, "checked") != NULL ? 1 : 0;
		g_match_info_next(match, NULL);
	}
	return n;
}

/* "folder-<id>=<title>" of every box in @body, or of the ticked ones. */
static gchar *
boxes_form(
	const gchar *body,
	gboolean     ticked
){
	g_autoptr(GRegex) box = g_regex_new("<input[^>]*name=\"folder-[0-9]+\"[^>]*>", 0, 0, NULL);
	g_autoptr(GRegex) name = g_regex_new("name=\"(folder-[0-9]+)\"", 0, 0, NULL);
	g_autoptr(GRegex) value = g_regex_new("value=\"([0-9]+)\"", 0, 0, NULL);
	g_autoptr(GMatchInfo) match = NULL;
	GString *form = g_string_new(NULL);

	g_regex_match(box, body, 0, &match);
	while (g_match_info_matches(match)) {
		g_autofree gchar *tag = g_match_info_fetch(match, 0);
		g_autoptr(GMatchInfo) a = NULL;
		g_autoptr(GMatchInfo) b = NULL;

		if (!ticked || strstr(tag, "checked") != NULL) {
			g_autofree gchar *field = NULL;
			g_autofree gchar *title = NULL;

			g_assert_true(g_regex_match(name, tag, 0, &a));
			g_assert_true(g_regex_match(value, tag, 0, &b));
			field = g_match_info_fetch(a, 1);
			title = g_match_info_fetch(b, 1);
			g_string_append_printf(form, "&%s=%s", field, title);
		}
		g_match_info_next(match, NULL);
	}
	return g_string_free(form, FALSE);
}

/* A form posted as htmx posts it. */
static AxisTestReply
post_part(
	Fixture     *fx,
	const gchar *path,
	const gchar *form
){
	static const gchar *const htmx[] = { "HX-Request", "true", NULL };
	AxisTestReply opened = get_as(fx, fx->admin, "/music/on-disk");
	g_autofree gchar *token = axis_test_web_csrf_token(opened.body);
	g_autofree gchar *escaped = g_uri_escape_string(token, NULL, TRUE);
	g_autofree gchar *body = g_strdup_printf("_csrf=%s&%s", escaped, form);

	axis_test_reply_clear(&opened);
	return axis_test_web_request(fx->session, fx->port, "POST", path, fx->admin, htmx, body);
}

#define DISK_LIST "/music/on-disk?show=asked"
#define ASKED_COUNT "SELECT count(*) FROM music_disk_unit WHERE state = 'asked'"

/*
 * Tick all on the page, Untick all, and Tick all over the pages, without
 * script: the server sends the list back with the boxes changed, nothing is
 * stored, a folder with two albums asked about has no box, and a box unticked
 * by hand after Tick all over the pages is left out of the confirmation.
 */
static void
test_disk_ticks(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *form = NULL;
	g_autofree gchar *here = NULL;
	g_autofree gchar *box = NULL;
	gint64 root;
	gint64 other;
	gint64 title = disk_albums(fx, &root, &other);
	gint64 two;
	gint64 first;

	(void)data;
	add_folders(fx, root, title, "Many", 45, 0, "near", "This may be Copperfen Nights.");
	two = unit_named(fx, "Many/002");
	first = unit_named(fx, "Many/001");
	form = g_strdup_printf("UPDATE music_disk_unit SET candidates = '{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}' WHERE id"
		" = %" G_GINT64_FORMAT, title, other, two);
	axis_test_db_exec(fx->t->db, form);

	reply = get_as(fx, fx->admin, DISK_LIST);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpuint(boxes_ticked(reply.body), ==, 0);
	g_assert_cmpuint(occurrences(reply.body, "name=\"folder-"), ==, 39);
	assert_lacks(reply.body, "notice-ok");
	box = g_strdup_printf("name=\"folder-%" G_GINT64_FORMAT "\"", two);
	assert_lacks(reply.body, box);
	/* Above the list and below it, and each works without script. */
	g_assert_cmpuint(occurrences(reply.body, ">Tick all on this page</button>"), ==, 2);
	g_assert_cmpuint(occurrences(reply.body, ">Untick all</button>"), ==, 2);
	g_assert_cmpuint(occurrences(reply.body, ">Tick all 44</button>"), ==, 2);
	g_assert_cmpuint(occurrences(reply.body, ">Confirm the ticked albums</button>"), ==, 2);
	g_assert_cmpuint(occurrences(reply.body, "formaction=\"/music/on-disk/ticks\""), ==, 6);
	assert_contains(reply.body, "Proposed album: </span><bdi>Copperfen Nights (2019) by Bo Sample</bdi>");
	assert_csp_clean(reply.body);
	save_page("disk-list.html", reply.body);
	g_clear_pointer(&form, g_free);
	{
		g_autofree gchar *field = input_named(reply.body, "here");
		const gchar *value = strstr(field, "value=\"") + strlen("value=\"");

		here = g_strndup(value, strcspn(value, "\""));
	}
	axis_test_reply_clear(&reply);

	reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/ticks", "tick=page&page=1");
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpuint(boxes_ticked(reply.body), ==, 39);
	g_assert_null(input_named(reply.body, "every"));
	axis_test_reply_clear(&reply);
	/* The second page's own. */
	reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/ticks", "tick=page&page=2");
	g_assert_cmpuint(boxes_ticked(reply.body), ==, 5);
	axis_test_reply_clear(&reply);

	reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/ticks", "tick=every&page=1");
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpuint(boxes_ticked(reply.body), ==, 39);
	assert_contains(reply.body, "All 44 folders with a proposed album are ticked, on every page.");
	assert_contains(reply.body, "name=\"every\"");
	form = boxes_form(reply.body, TRUE);
	axis_test_reply_clear(&reply);
	/* Tick all on this page after it keeps the other pages'. */
	reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/ticks", "tick=page&every=yes&page=1");
	assert_contains(reply.body, "name=\"every\"");
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *none = g_strdup_printf("tick=none&every=yes&page=1%s", form);

		reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/ticks", none);
		g_assert_cmpuint(boxes_ticked(reply.body), ==, 0);
		assert_lacks(reply.body, "name=\"every\"");
		axis_test_reply_clear(&reply);
	}
	/* Over the pages, without the one unticked by hand. */
	{
		g_autofree gchar *field = g_strdup_printf("&folder-%" G_GINT64_FORMAT "=%" G_GINT64_FORMAT, first, title);
		gchar *at = strstr(form, field);
		g_autofree gchar *confirm = NULL;

		g_assert_nonnull(at);
		memmove(at, at + strlen(field), strlen(at + strlen(field)) + 1);
		confirm = g_strdup_printf("every=yes&page=1&here=%s%s", here, form);
		reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/confirm", confirm);
		g_assert_cmpuint(reply.status, ==, 200);
		g_assert_cmpuint(occurrences(reply.body, "name=\"folder-"), ==, 43);
		assert_lacks(reply.body, ">Many/001<");
		assert_contains(reply.body, "Many/045");
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpint(query_int(fx, ASKED_COUNT), ==, 45);
	reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/ticks", "tick=some&page=1");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	/* A page past the end is the last one, as after many answers. */
	reply = get_as(fx, fx->admin, "/music/on-disk?show=asked&page=9");
	assert_contains(reply.body, "Many/045");
	axis_test_reply_clear(&reply);
	/* No folder with one album: nothing to tick or confirm. */
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET candidates = (SELECT candidates FROM music_disk_unit WHERE"
		" cardinality(candidates) = 2)");
	reply = get_as(fx, fx->admin, DISK_LIST);
	assert_contains(reply.body, "Many/001");
	assert_lacks(reply.body, "Confirm the ticked albums");
	axis_test_reply_clear(&reply);
}

/*
 * The confirmation: the folders whose files all fit are ticked, and those that
 * Axis is not sure of are apart, not ticked, each with its question; it changes
 * nothing.  Confirming answers exactly the ticked ones as a single yes does, and
 * the list says how many.
 */
static void
test_disk_confirm(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *all = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *confirm = NULL;
	const gchar *location;
	const gchar *weak;
	gint64 root;
	gint64 other;
	gint64 title = disk_albums(fx, &root, &other);
	gint64 left;

	(void)data;
	add_folders(fx, root, title, "Fits", 3, 0, "near", "This may be it: not all of the tags name it.");
	add_folders(fx, root, title, "Extra", 1, 2, "extra", "This may be it, but 2 files are not tracks of it.");
	add_folders(fx, root, title, "Edition", 1, 0, "release_other", "The tags name another edition.");
	add_folders(fx, root, title, "Tags", 1, 0, "tags_other", "The tags name another album.");
	add_folders(fx, root, title, "Nothing", 1, 12, "searched", "Your search found it.");
	/* (Its files fit that album, whose name their tags do not say.) */
	{
		AxisMetaMusicRead read;
		g_autoptr(GError) error = NULL;

		memset(&read, 0, sizeof(read));
		g_assert_true(axis_meta_music_fetch_releases(fx->meta, other, TRUE, NULL, &read, &error));
		g_assert_no_error(error);
		axis_meta_music_read_clear(&read);
	}
	add_folders(fx, root, other, "Unnamed", 1, 0, "near", "Not all of the tags name it.");
	left = unit_named(fx, "Fits/003");

	reply = get_as(fx, fx->admin, DISK_LIST);
	all = boxes_form(reply.body, FALSE);
	/* (One page: the page's own button is enough.) */
	assert_lacks(reply.body, "Tick all 8");
	axis_test_reply_clear(&reply);
	form = g_strdup_printf("page=1%s", all);
	reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/confirm", form);
	g_assert_cmpuint(reply.status, ==, 200);
	save_page("disk-confirm.html", reply.body);
	assert_csp_clean(reply.body);
	(void)axis_test_web_assert_tables(reply.body);
	assert_contains(reply.body, "3 folders are ticked below, and become 1 album in Music.");
	assert_contains(reply.body, "Nothing on disk changes. An album that is new to Music is added with Get this album off");
	assert_contains(reply.body, "A file that does not fit its album is left alone, and the folder&#39;s card names it. When "
		"no file fits, Axis lists the folder as not recognized.");
	assert_contains(reply.body, "3 where every file fits");
	assert_contains(reply.body, "5 to look at first");
	g_assert_cmpuint(boxes_ticked(reply.body), ==, 3);
	g_assert_true(box_ticked(reply.body, left));
	g_assert_false(box_ticked(reply.body, unit_named(fx, "Extra/001")));
	g_assert_false(box_ticked(reply.body, unit_named(fx, "Edition/001")));
	g_assert_false(box_ticked(reply.body, unit_named(fx, "Tags/001")));
	g_assert_false(box_ticked(reply.body, unit_named(fx, "Nothing/001")));
	weak = strstr(reply.body, "id=\"confirm-unsure\"");
	g_assert_nonnull(weak);
	assert_contains(weak, "Edition/001");
	assert_contains(weak, "The tags name another edition.");
	assert_contains(weak, "This may be it, but 2 files are not tracks of it.");
	assert_contains(weak, "10 of 12");
	assert_contains(weak, "0 of 12");
	assert_contains(weak, "Unnamed/001");
	assert_contains(weak, "2 of 2");
	assert_contains(weak, "None of the files is a song of this album, so after a yes Axis lists the folder as not "
		"recognized.");
	assert_lacks(weak, "Fits/001");
	g_assert_cmpint(query_int(fx, ASKED_COUNT), ==, 8);
	/* (Not even the names that the job reads from a folder's path.) */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_disk_unit WHERE name_album IS NOT NULL"), ==, 0);
	g_free(all);
	all = boxes_form(reply.body, TRUE);
	axis_test_reply_clear(&reply);

	/* Confirmed: two of the three, and one of those Axis is not sure of. */
	{
		g_autofree gchar *field = g_strdup_printf("&folder-%" G_GINT64_FORMAT "=%" G_GINT64_FORMAT, left, title);
		gchar *at = strstr(all, field);

		g_assert_nonnull(at);
		memmove(at, at + strlen(field), strlen(at + strlen(field)) + 1);
	}
	confirm = g_strdup_printf("confirm=yes&page=1%s&folder-%" G_GINT64_FORMAT "=%" G_GINT64_FORMAT, all, unit_named(fx,
		"Extra/001"), title);
	reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/confirm", confirm);
	g_assert_cmpuint(reply.status, ==, 303);
	location = axis_test_reply_header(&reply, "Location");
	g_assert_cmpstr(location, ==, "/music/on-disk?show=asked&page=1&confirmed=3");
	axis_test_reply_clear(&reply);
	/* As one yes writes it: the answer, by whom, and the job. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_disk_unit u WHERE state = 'pending' AND decided_by = 'root'"
		" AND answer_title_id = candidates[1] AND code IS NULL AND path IN ('Fits/001', 'Fits/002', 'Extra/001')"), ==, 3);
	g_assert_cmpint(query_int(fx, ASKED_COUNT), ==, 5);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = 'music.identify'"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: music folder *: answered *"), ==, 3);
	reply = get_as(fx, fx->admin, "/music/on-disk?show=asked&page=1&confirmed=3");
	assert_contains(reply.body, "Axis confirmed 3 folders, and links the files that fit on its next passes.");
	assert_contains(reply.body, "Fits/003");
	save_page("disk-confirmed.html", reply.body);
	axis_test_reply_clear(&reply);

	/* Nothing ticked: said, and nothing done. */
	reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/confirm", "confirm=yes&page=1");
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=none-ticked");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/on-disk?show=asked&done=none-ticked");
	assert_contains(reply.body, "No folder was ticked, so nothing was confirmed.");
	axis_test_reply_clear(&reply);

	/* What is confirmed is what the confirmation sends, never "every". */
	g_free(confirm);
	confirm = g_strdup_printf("confirm=yes&every=yes&page=1&folder-%" G_GINT64_FORMAT "=%" G_GINT64_FORMAT, left, title);
	reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/confirm", confirm);
	assert_contains(axis_test_reply_header(&reply, "Location"), "&confirmed=1");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, ASKED_COUNT), ==, 4);
}

/* The value of the hidden field @name in @body. */
static gchar *
hidden_value(
	const gchar *body,
	const gchar *name
){
	g_autofree gchar *field = input_named(body, name);
	const gchar *value;

	g_assert_nonnull(field);
	value = strstr(field, "value=\"");
	g_assert_nonnull(value);
	value += strlen("value=\"");
	return g_strndup(value, strcspn(value, "\""));
}

/*
 * Tick all and Untick all of the folders that Axis is not sure of, on the
 * confirmation: exactly their boxes change, the others stay as the person left
 * them, and nothing is stored.  Confirmed with all of them ticked, each gets
 * its own answer as one yes gives it.  The page says what becomes of a folder
 * left unticked, and that is what does.
 */
static void
test_disk_confirm_ticks(Fixture *fx, gconstpointer data)
{
	static const gchar *const path = "/music/on-disk/confirm/ticks";
	AxisTestReply reply;
	g_autofree gchar *all = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *listed = NULL;
	g_autofree gchar *kept = NULL;
	const gchar *weak;
	gint64 root;
	gint64 other;
	gint64 title = disk_albums(fx, &root, &other);
	gint64 files;
	gint64 songs;
	gint64 albums;
	gint64 changed;

	(void)data;
	add_folders(fx, root, title, "Fits", 3, 0, "near", "This may be it: not all of the tags name it.");
	add_folders(fx, root, title, "Extra", 38, 2, "extra", "This may be Copperfen Nights (2019) by Bo Sample, but 2 files "
		"are not tracks of it: 11 Unheard Of 11.flac and 12 Unheard Of 12.flac.");
	add_folders(fx, root, title, "Edition", 2, 0, "release_other", "The tags name another edition.");
	files = query_int(fx, "SELECT count(*) FROM library_file WHERE state = 'present'");
	songs = query_int(fx, "SELECT count(*) FROM music_file");
	albums = query_int(fx, "SELECT count(*) FROM music_album");

	reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/confirm", "every=yes&page=2");
	g_assert_cmpuint(reply.status, ==, 200);
	save_page("disk-unsure.html", reply.body);
	assert_contains(reply.body, "3 folders are ticked below, and become 1 album in Music.");
	weak = strstr(reply.body, "id=\"confirm-unsure\"");
	g_assert_nonnull(weak);
	assert_contains(weak, "40 to look at first");
	assert_contains(weak, "A folder that you leave unticked stays in the list as a question: its files stay on disk and "
		"nothing is removed, but its songs that are not in Music yet do not show there until you confirm the album.");
	/* The two buttons are that group's, and work with script and without. */
	assert_contains(weak, ">Tick all 40</button>");
	assert_contains(weak, ">Untick all</button>");
	g_assert_cmpuint(occurrences(reply.body, "formaction=\"/music/on-disk/confirm/ticks\""), ==, 2);
	g_assert_cmpuint(occurrences(reply.body, "hx-post=\"/music/on-disk/confirm/ticks\""), ==, 2);
	/* Confirm is above the folders and below them. */
	g_assert_cmpuint(occurrences(reply.body, ">Confirm</button>"), ==, 2);
	assert_contains(weak, ">Confirm</button>");
	g_assert_cmpuint(boxes_ticked(reply.body), ==, 3);
	listed = hidden_value(reply.body, "listed");
	axis_test_reply_clear(&reply);

	/* One that fits was unticked by hand: it stays so. */
	form = g_strdup_printf("confirm=yes&page=2&listed=%s&folder-%" G_GINT64_FORMAT "=%" G_GINT64_FORMAT "&folder-%"
		G_GINT64_FORMAT "=%" G_GINT64_FORMAT "&tick=all", listed, unit_named(fx, "Fits/001"), title, unit_named(fx,
		"Fits/002"), title);
	reply = post_as(fx, fx->admin, DISK_LIST, path, form);
	g_assert_cmpuint(reply.status, ==, 200);
	save_page("disk-unsure-ticked.html", reply.body);
	assert_csp_clean(reply.body);
	(void)axis_test_web_assert_tables(reply.body);
	g_assert_cmpuint(occurrences(reply.body, "name=\"folder-"), ==, 43);
	g_assert_cmpuint(boxes_ticked(reply.body), ==, 42);
	g_assert_true(box_ticked(reply.body, unit_named(fx, "Fits/001")));
	g_assert_false(box_ticked(reply.body, unit_named(fx, "Fits/003")));
	g_assert_true(box_ticked(reply.body, unit_named(fx, "Edition/002")));
	assert_contains(reply.body, "42 folders are ticked below, and Axis is not sure of 40 of them.");
	kept = hidden_value(reply.body, "page");
	g_assert_cmpstr(kept, ==, "2");
	g_assert_cmpint(query_int(fx, ASKED_COUNT), ==, 43);
	all = boxes_form(reply.body, TRUE);
	axis_test_reply_clear(&reply);

	/* Untick all: those that fit stay as they were. */
	g_free(form);
	form = g_strdup_printf("page=2&more=7&listed=%s&tick=none%s", listed, all);
	reply = post_as(fx, fx->admin, DISK_LIST, path, form);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpuint(boxes_ticked(reply.body), ==, 2);
	assert_contains(reply.body, "2 folders are ticked below, and become 1 album in Music.");
	/* (What a longer list has beyond the page is still said.) */
	assert_contains(reply.body, "The other 7 stay in the list");
	axis_test_reply_clear(&reply);

	/* A folder that changed meanwhile is named, each time. */
	changed = unit_named(fx, "Extra/038");
	{
		g_autofree gchar *sql = g_strdup_printf("UPDATE music_disk_unit SET state = 'not_recognized' WHERE id = %"
			G_GINT64_FORMAT, changed);
		g_autofree gchar *again = NULL;
		guint i;

		axis_test_db_exec(fx->t->db, sql);
		for (i = 0; i < 2; i++) {
			g_free(again);
			again = g_strdup_printf("page=2&listed=%s&tick=all", listed);
			reply = post_as(fx, fx->admin, DISK_LIST, path, again);
			g_assert_cmpuint(reply.status, ==, 200);
			assert_contains(reply.body, "Extra/038: it no longer waits for an answer.");
			assert_contains(reply.body, "39 folders are ticked below, and Axis is not sure of any of them.");
			g_free(listed);
			listed = hidden_value(reply.body, "listed");
			axis_test_reply_clear(&reply);
		}
		g_free(sql);
		sql = g_strdup_printf("UPDATE music_disk_unit SET state = 'asked' WHERE id = %" G_GINT64_FORMAT, changed);
		axis_test_db_exec(fx->t->db, sql);
	}

	/* What is not the page's button, or not its folders; and a viewer. */
	{
		static const gchar *const bad[] = { "tick=some&listed=1-2", "tick=all", "tick=all&listed=1", "tick=all&listed=1-x",
			"tick=all&listed=1-2&folder-x=1" };
		g_autoptr(GString) many = g_string_new("tick=all&listed=1-2");
		guint i;

		for (i = 0; i < G_N_ELEMENTS(bad); i++) {
			reply = post_as(fx, fx->admin, DISK_LIST, path, bad[i]);
			g_assert_cmpuint(reply.status, ==, 400);
			axis_test_reply_clear(&reply);
		}
		for (i = 0; i < 600; i++)
			g_string_append_printf(many, ",%u-2", 1000 + i);
		reply = post_as(fx, fx->admin, DISK_LIST, path, many->str);
		g_assert_cmpuint(reply.status, ==, 400);
		axis_test_reply_clear(&reply);
		reply = post_as(fx, fx->viewer, "/music", path, "tick=all&listed=1-2");
		g_assert_cmpuint(reply.status, ==, 403);
		axis_test_reply_clear(&reply);
	}

	/* Confirmed: one answer for each, by the path of a single yes. */
	g_free(form);
	form = g_strdup_printf("confirm=yes&page=2&listed=%s%s", listed, all);
	reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/confirm", form);
	g_assert_cmpuint(reply.status, ==, 303);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/music/on-disk?show=asked&page=2&confirmed=42");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'pending' AND decided_by = 'root'"
		" AND answer_title_id = candidates[1] AND path ~ '^(Extra|Edition)/'"), ==, 40);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: music folder *: answered *"), ==, 42);

	/* The one left unticked: still a question, its files there, and neither
	 * a song nor an album made of it. */
	g_assert_cmpint(query_int(fx, ASKED_COUNT), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_file WHERE state = 'present'"), ==, files);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, songs);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, albums);
	reply = get_as(fx, fx->admin, DISK_LIST);
	assert_contains(reply.body, "Fits/003");
	axis_test_reply_clear(&reply);
}

/*
 * A folder that changed since the page was shown is left out and named, with
 * the way to it, and never answered blind: one answered, one that Axis
 * proposes another album for, one with two albums now, and one that is gone.
 */
static void
test_disk_confirm_changed(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *all = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *back = NULL;
	g_autofree gchar *sql = NULL;
	guint i;
	gint64 root;
	gint64 other;
	gint64 title = disk_albums(fx, &root, &other);

	(void)data;
	add_folders(fx, root, title, "Shown", 6, 0, "near", "This may be Copperfen Nights.");
	reply = get_as(fx, fx->admin, DISK_LIST);
	all = boxes_form(reply.body, FALSE);
	axis_test_reply_clear(&reply);
	sql = g_strdup_printf("UPDATE music_disk_unit SET state = CASE path WHEN 'Shown/001' THEN 'not_recognized' ELSE state"
		" END, candidates = CASE path WHEN 'Shown/002' THEN '{%" G_GINT64_FORMAT "}'::bigint[] WHEN 'Shown/003' THEN '{%"
		G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}'::bigint[] ELSE candidates END, gone_at = CASE path WHEN 'Shown/004' THEN"
		" now() END", other, title, other);
	axis_test_db_exec(fx->t->db, sql);

	/* On the way to the confirmation, and on the confirmation itself. */
	form = g_strdup_printf("page=1%s", all);
	reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/confirm", form);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "4 of the folders that you ticked changed since, and are left out:");
	assert_contains(reply.body, "Shown/001: it no longer waits for an answer.");
	assert_contains(reply.body, "Shown/002: Axis no longer proposes the album that you confirmed.");
	g_assert_cmpuint(occurrences(reply.body, "name=\"folder-"), ==, 2);
	axis_test_reply_clear(&reply);

	g_free(form);
	form = g_strdup_printf("confirm=yes&page=1%s", all);
	reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/confirm", form);
	g_assert_cmpuint(reply.status, ==, 303);
	back = g_strdup(axis_test_reply_header(&reply, "Location"));
	assert_contains(back, "&confirmed=2&left=");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, back);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Axis confirmed 2 folders, and links the files that fit on its next passes. 4 folders were "
		"not confirmed:");
	for (i = 1; i <= 4; i++) {
		static const gchar *const why[] = { "it no longer waits for an answer", "Axis no longer proposes the album that you "
			"confirmed", "Axis no longer proposes the album that you confirmed", "the folder is gone" };
		g_autofree gchar *path = g_strdup_printf("Shown/%03u", i);
		g_autofree gchar *line = g_strdup_printf("<a href=\"/music/on-disk?unit=%" G_GINT64_FORMAT "\">%s</a><span>: %s.",
			unit_named(fx, path), path, why[i - 1]);

		assert_contains(reply.body, line);
	}
	save_page("disk-left-out.html", reply.body);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_disk_unit WHERE answer_title_id IS NOT NULL"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_disk_unit WHERE answer_title_id IS NOT NULL AND path IN"
		" ('Shown/005', 'Shown/006')"), ==, 2);
	/* A made-up word in the address says nothing. */
	reply = get_as(fx, fx->admin, "/music/on-disk?show=asked&left=1-madeup.x-gone");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "not confirmed");
	axis_test_reply_clear(&reply);

	/* None that was ticked is left. */
	g_free(form);
	form = g_strdup_printf("page=1&folder-%" G_GINT64_FORMAT "=%" G_GINT64_FORMAT, unit_named(fx, "Shown/001"), title);
	reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/confirm", form);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "No folder is left to confirm.");
	assert_lacks(reply.body, ">Confirm</button>");
	axis_test_reply_clear(&reply);

	/* Of many left out, the first are named and the rest counted. */
	add_folders(fx, root, title, "Later", 45, 0, "near", "This may be Copperfen Nights.");
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET state = 'not_recognized' WHERE path LIKE 'Later/%'");
	{
		g_autoptr(GString) many = g_string_new("confirm=yes&page=1");
		const gint64 first = unit_named(fx, "Later/001");

		g_assert_cmpint(query_int(fx, "SELECT max(id) - min(id) FROM music_disk_unit WHERE path LIKE 'Later/%'"), ==, 44);
		for (i = 0; i < 45; i++)
			g_string_append_printf(many, "&folder-%" G_GINT64_FORMAT "=%" G_GINT64_FORMAT, first + i, title);
		reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/confirm", many->str);
	}
	g_free(back);
	back = g_strdup(axis_test_reply_header(&reply, "Location"));
	assert_contains(back, "&confirmed=0&left=");
	assert_contains(back, "&more=5");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, back);
	assert_contains(reply.body, "45 folders were not confirmed:");
	assert_contains(reply.body, "And 5 more.");
	axis_test_reply_clear(&reply);
}

/*
 * Who may, and how many: a viewer and a form without the page's token are
 * refused, a field that is no folder and album is, and so are more folders
 * than one confirmation takes.  Of a longer list, Tick all takes as many as
 * that and says how many are left.
 */
static void
test_disk_confirm_refused(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autoptr(GString) form = g_string_new("confirm=yes&page=1");
	g_autofree gchar *one = NULL;
	gint64 root;
	gint64 other;
	gint64 title = disk_albums(fx, &root, &other);
	guint i;

	(void)data;
	add_folders(fx, root, title, "Kept", 1, 0, "near", "This may be Copperfen Nights.");
	one = g_strdup_printf("confirm=yes&page=1&folder-%" G_GINT64_FORMAT "=%" G_GINT64_FORMAT, unit_named(fx, "Kept/001"),
		title);
	reply = post_as(fx, fx->viewer, "/music", "/music/on-disk/confirm", one);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, "/music", "/music/on-disk/ticks", "tick=page");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, NULL, "/music/on-disk/confirm", one);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/confirm", "confirm=yes&folder-x=1");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	/* The page's own folders: ids, and no more than a page has. */
	reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/confirm", "every=yes&page=1&here=1,x");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	{
		g_autoptr(GString) here = g_string_new("every=yes&page=1&here=1000");

		for (i = 1; i <= 100; i++)
			g_string_append_printf(here, ",%u", 1000 + i);
		reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/confirm", here->str);
		g_assert_cmpuint(reply.status, ==, 400);
		axis_test_reply_clear(&reply);
	}
	for (i = 0; i <= 500; i++)
		g_string_append_printf(form, "&folder-%u=%" G_GINT64_FORMAT, 100000 + i, title);
	reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/confirm", form->str);
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "Axis confirms at most 500 folders at once");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, ASKED_COUNT), ==, 1);

	{
		g_autofree gchar *many = g_strdup_printf("INSERT INTO music_disk_unit (root_id, kind, path, shown, files, stamp,"
			" files_read, state, code, candidates) SELECT %" G_GINT64_FORMAT ", 'album', 'Long/' || k, 'Long/' || k, 1,"
			" repeat('0', 64), true, 'asked', 'near', '{%" G_GINT64_FORMAT "}' FROM generate_series(1, 502) k", root, title);

		axis_test_db_exec(fx->t->db, many);
	}
	reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/confirm", "every=yes&page=1");
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpuint(occurrences(reply.body, "name=\"folder-"), ==, 500);
	assert_contains(reply.body, "Axis confirms at most 500 folders at once. The other 3 stay in the list: tick and confirm "
		"them after these.");
	axis_test_reply_clear(&reply);
	/* A ticked folder that is only further on has not changed. */
	g_free(one);
	one = g_strdup_printf("every=yes&page=13&folder-%" G_GINT64_FORMAT "=%" G_GINT64_FORMAT, unit_named(fx, "Long/99"),
		title);
	reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/confirm", one);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, ">Long/99<");
	assert_lacks(reply.body, "changed since");
	axis_test_reply_clear(&reply);
}

/*
 * 300 folders of 12 files, compared and then confirmed, each in one request.
 * How long each took is said; the test holds only that all of them are done.
 */
static void
test_disk_many(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *all = NULL;
	g_autofree gchar *form = NULL;
	gint64 root;
	gint64 other;
	gint64 title = disk_albums(fx, &root, &other);
	gint64 from;

	(void)data;
	add_folders(fx, root, title, "Row", 300, 0, "near", "This may be Copperfen Nights.");
	from = g_get_monotonic_time();
	reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/confirm", "every=yes&page=1");
	g_test_message("300 folders compared in %" G_GINT64_FORMAT " ms", (g_get_monotonic_time() - from) / 1000);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpuint(boxes_ticked(reply.body), ==, 300);
	all = boxes_form(reply.body, TRUE);
	axis_test_reply_clear(&reply);
	form = g_strdup_printf("confirm=yes&page=8%s", all);
	from = g_get_monotonic_time();
	reply = post_as(fx, fx->admin, DISK_LIST, "/music/on-disk/confirm", form);
	g_test_message("300 folders confirmed in %" G_GINT64_FORMAT " ms", (g_get_monotonic_time() - from) / 1000);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "&confirmed=300");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_disk_unit WHERE answer_title_id IS NOT NULL"), ==, 300);
}

/*
 * One answer on the list: with htmx the folder's card alone comes back, saying
 * what it became; without, the person is back on the same page of the list, at
 * the folder, which stands in its place with the same words.  An answer that is
 * refused says so in the card.
 */
static void
test_disk_answer_in_place(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *form = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *want = NULL;
	g_autofree gchar *card = NULL;
	gint64 root;
	gint64 other;
	gint64 title = disk_albums(fx, &root, &other);
	gint64 unit;

	(void)data;
	add_folders(fx, root, title, "Row", 42, 0, "near", "This may be Copperfen Nights.");
	unit = unit_named(fx, "Row/041");
	path = g_strdup_printf("/music/on-disk/%" G_GINT64_FORMAT "/answer", unit);
	card = g_strdup_printf("id=\"unit-%" G_GINT64_FORMAT "\"", unit);
	form = g_strdup_printf("title=%" G_GINT64_FORMAT "&show=asked&page=2", title);
	reply = post_as(fx, fx->admin, DISK_LIST, path, form);
	g_assert_cmpuint(reply.status, ==, 303);
	want = g_strdup_printf("/music/on-disk?show=asked&page=2&done=answered&at=unit-%" G_GINT64_FORMAT "#unit-%"
		G_GINT64_FORMAT, unit, unit);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, want);
	axis_test_reply_clear(&reply);
	*strchr(want, '#') = '\0';
	reply = get_as(fx, fx->admin, want);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, card);
	assert_contains(reply.body, "<p class=\"notice notice-ok\">You said this is Copperfen Nights (2019) by Bo Sample. Axis "
		"links the files that fit on its next pass, usually within a minute.</p>");
	assert_contains(reply.body, "Row/042");
	assert_lacks(reply.body, "Row/040");
	/* (Said in the card, not above the list too.) */
	g_assert_cmpuint(occurrences(reply.body, "notice-ok"), ==, 1);
	axis_test_reply_clear(&reply);

	/* With htmx: the card alone. */
	unit = unit_named(fx, "Row/042");
	g_free(path);
	g_free(card);
	path = g_strdup_printf("/music/on-disk/%" G_GINT64_FORMAT "/answer", unit);
	card = g_strdup_printf("<section class=\"card\" id=\"unit-%" G_GINT64_FORMAT "\"", unit);
	reply = post_part(fx, path, form);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_true(g_str_has_prefix(reply.body, "<section"));
	assert_contains(reply.body, "You said this is Copperfen Nights");
	assert_lacks(reply.body, "<h1");
	assert_lacks(reply.body, "Row/041");
	assert_lacks(reply.body, "Yes, it is this album");
	axis_test_reply_clear(&reply);
	/* Again: refused, in the card. */
	reply = post_part(fx, path, form);
	g_assert_cmpuint(reply.status, ==, 409);
	g_assert_true(g_str_has_prefix(reply.body, "<section"));
	assert_contains(reply.body, "This folder no longer waits for an answer.");
	axis_test_reply_clear(&reply);

	/* No: what it became, and the search as what may come next. */
	unit = unit_named(fx, "Row/001");
	g_free(path);
	path = g_strdup_printf("/music/on-disk/%" G_GINT64_FORMAT "/answer", unit);
	reply = post_part(fx, path, "title=0&show=asked&page=1");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Saved. Axis lists this folder as not recognized and leaves it alone.");
	assert_contains(reply.body, ">Search for the album</a>");
	axis_test_reply_clear(&reply);

	/* From the folder's own page: back to that page. */
	unit = unit_named(fx, "Row/002");
	g_free(path);
	path = g_strdup_printf("/music/on-disk/%" G_GINT64_FORMAT "/answer", unit);
	{
		g_autofree gchar *own = g_strdup_printf("/music/on-disk?unit=%" G_GINT64_FORMAT "&done=none", unit);

		reply = post_as(fx, fx->admin, DISK_LIST, path, "title=0&one=yes");
		g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, own);
		axis_test_reply_clear(&reply);
	}

	/* The last one answered: its card stands there, with nothing to tick. */
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET state = 'not_recognized' WHERE state = 'asked'");
	reply = get_as(fx, fx->admin, want);
	assert_contains(reply.body, "You said this is Copperfen Nights");
	assert_lacks(reply.body, "Confirm the ticked albums");
	axis_test_reply_clear(&reply);
}

/* The line's own look at @path (seen=asking) as the page repeats it, until
 * its answer no longer says that it is to be looked for again: 204 while there
 * is nothing new to say. */
static AxisTestReply
poll_look(
	Fixture     *fx,
	const gchar *path
){
	const gint64 until = g_get_monotonic_time() + (gint64)AXIS_TEST_WAIT_MS * 1000;

	for (;;) {
		AxisTestReply reply = get_part(fx, fx->admin, path);

		g_assert_true(reply.status == 200 || reply.status == 204);
		if (reply.status == 200 && strstr(reply.body, "hx-trigger=\"load") == NULL)
			return reply;
		axis_test_reply_clear(&reply);
		g_assert_cmpint(g_get_monotonic_time(), <, until);
		g_usleep(50 * 1000);
	}
}

/*
 * The search in a folder's card: the field, then what Axis has stored while
 * MusicBrainz is busy, in words that say so and ask again, then what it found,
 * each with Use this album.  The album used becomes the folder's answer by the
 * same function as a yes, though Axis had not proposed it, and Close leaves the
 * card as it was.  Without script the search is left to the job, and comes back
 * to the folder.
 */
static void
test_disk_search_in_place(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *base = NULL;
	g_autofree gchar *open = NULL;
	g_autofree gchar *shut = NULL;
	g_autofree gchar *results = NULL;
	g_autofree gchar *look = NULL;
	g_autofree gchar *use = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *sql = NULL;
	const gint64 until = g_get_monotonic_time() + (gint64)AXIS_TEST_WAIT_MS * 1000;
	gboolean said = FALSE;
	gint64 root;
	gint64 other;
	gint64 title = disk_albums(fx, &root, &other);
	gint64 unit;

	(void)data;
	add_folders(fx, root, title, "Row", 2, 0, "near", "This may be Copperfen Nights.");
	unit = unit_named(fx, "Row/001");
	base = g_strdup_printf("/music/on-disk/%" G_GINT64_FORMAT, unit);
	open = g_strdup_printf("%s/search?show=asked&page=1", base);
	shut = g_strdup_printf("%s/search?close=1", base);
	results = g_strdup_printf("%s/results?artist=Bo+Sample&album=Tidewater&show=asked&page=1", base);
	look = g_strdup_printf("%s&seen=asking", results);

	reply = get_part(fx, fx->admin, open);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_true(g_str_has_prefix(reply.body, "<div"));
	assert_contains(reply.body, "name=\"album\"");
	assert_contains(reply.body, "hx-params=\"artist,album,show,page,one\"");
	assert_contains(reply.body, ">Close</a>");
	assert_lacks(reply.body, "<h1");
	axis_test_reply_clear(&reply);
	reply = get_part(fx, fx->admin, shut);
	assert_lacks(reply.body, "name=\"album\"");
	axis_test_reply_clear(&reply);
	/* (Close is for the card: without script it is the page.) */
	reply = get_as(fx, fx->admin, shut);
	assert_contains(reply.body, "<h1>Search for the album</h1>");
	axis_test_reply_clear(&reply);

	/* Busy: at once, and the page is not held. */
	set_ask_times(fx, 100, 60000);
	set_busy(fx, "*");
	reply = get_part(fx, fx->admin, results);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Asking MusicBrainz for albums.");
	assert_contains(reply.body, "Axis has stored these albums already:");
	assert_contains(reply.body, ">Use this album</button>");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	while (!said) {
		g_assert_cmpint(g_get_monotonic_time(), <, until);
		g_usleep(50 * 1000);
		reply = get_part(fx, fx->admin, look);
		said = reply.status == 200;
		if (said)
			assert_contains(reply.body, BUSY_WORDS);
		axis_test_reply_clear(&reply);
	}
	/* Nothing new to say: nothing is sent. */
	{
		g_autofree gchar *again = g_strdup_printf("%s&seen=busy", results);

		reply = get_part(fx, fx->admin, again);
		g_assert_cmpuint(reply.status, ==, 204);
		axis_test_reply_clear(&reply);
	}
	set_busy(fx, NULL);
	reply = poll_look(fx, look);
	assert_contains(reply.body, "hx-swap-oob=\"true\"");
	assert_contains(reply.body, "Copperfen Nights (Remixes)");
	assert_lacks(reply.body, "Axis has stored these");
	other = title_of(fx, AXIS_TEST_MB_B8);
	use = g_strdup_printf("name=\"title\" value=\"%" G_GINT64_FORMAT "\"", other);
	assert_contains(reply.body, use);
	axis_test_reply_clear(&reply);
	reply = get_part(fx, fx->admin, "/music/on-disk/1/results?album=");
	assert_contains(reply.body, "Enter the title of the album");
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *none = g_strdup_printf("%s/results?album=Nowheresville", base);

		reply = get_as(fx, fx->viewer, none);
		g_assert_cmpuint(reply.status, ==, 403);
		axis_test_reply_clear(&reply);
		axis_test_musicbrainz_answer(fx->mb, "/ws/2/release-group", "Nowheresville", 200, "{\"count\": 0, \"offset\": 0,"
			" \"release-groups\": []}");
		reply = get_part(fx, fx->admin, none);
		axis_test_reply_clear(&reply);
		{
			g_autofree gchar *later = g_strdup_printf("%s&seen=asking", none);

			reply = poll_look(fx, later);
			assert_contains(reply.body, "MusicBrainz has no album of that name.");
			axis_test_reply_clear(&reply);
		}
	}
	{
		g_autofree gchar *words = g_strnfill(201, 'a');
		g_autofree gchar *longer = g_strdup_printf("%s/results?album=%s", base, words);

		reply = get_part(fx, fx->admin, longer);
		assert_contains(reply.body, "Enter the title of the album");
		axis_test_reply_clear(&reply);
	}

	/* A folder that Axis had asked about with several: the one used comes first
	 * and once, and there are never more than five. */
	{
		g_autofree gchar *many = g_strdup_printf("UPDATE music_disk_unit SET candidates = '{%" G_GINT64_FORMAT ",%"
			G_GINT64_FORMAT "}' WHERE id = %" G_GINT64_FORMAT, title, other, unit);
		g_autofree gchar *full = g_strdup_printf("UPDATE music_disk_unit SET candidates = '{%" G_GINT64_FORMAT
			",900001,900002,900003,900004}' WHERE id = %" G_GINT64_FORMAT, title, unit);
		g_autofree gchar *first = g_strdup_printf("SELECT count(*) FROM music_disk_unit WHERE id = %" G_GINT64_FORMAT
			" AND candidates = '{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}'", unit, other, title);
		g_autofree gchar *five = g_strdup_printf("SELECT count(*) FROM music_disk_unit WHERE id = %" G_GINT64_FORMAT
			" AND candidates = '{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",900001,900002,900003}'", unit, other, title);
		g_autofree gchar *back = g_strdup_printf("UPDATE music_disk_unit SET candidates = '{%" G_GINT64_FORMAT "}', code ="
			" 'near', state = 'asked', gone_at = NULL WHERE id = %" G_GINT64_FORMAT, title, unit);
		static const gchar *const not[] = { "code = 'too_many', state = 'not_recognized'", "gone_at = now()" };
		g_autoptr(GError) error = NULL;
		guint i;

		axis_test_db_exec(fx->t->db, many);
		g_assert_true(axis_music_disk_offer(fx->music, unit, other, &error));
		g_assert_no_error(error);
		g_assert_cmpint(query_int(fx, first), ==, 1);
		axis_test_db_exec(fx->t->db, full);
		g_assert_true(axis_music_disk_offer(fx->music, unit, other, &error));
		g_assert_no_error(error);
		g_assert_cmpint(query_int(fx, five), ==, 1);
		/* A folder of too many files is searched for no album, and one that is
		 * gone takes none. */
		for (i = 0; i < G_N_ELEMENTS(not); i++) {
			g_autofree gchar *made = g_strdup_printf("UPDATE music_disk_unit SET %s WHERE id = %" G_GINT64_FORMAT, not[i],
				unit);

			axis_test_db_exec(fx->t->db, back);
			axis_test_db_exec(fx->t->db, made);
			g_assert_false(axis_music_disk_offer(fx->music, unit, other, &error));
			g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED);
			g_clear_error(&error);
		}
		axis_test_db_exec(fx->t->db, back);
	}

	/* An album that was not proposed is refused as a plain answer. */
	{
		g_autofree gchar *answer = g_strdup_printf("%s/answer", base);

		form = g_strdup_printf("title=%" G_GINT64_FORMAT "&show=asked&page=1", other);
		reply = post_part(fx, answer, form);
		g_assert_cmpuint(reply.status, ==, 400);
		axis_test_reply_clear(&reply);
		g_free(form);
		form = g_strdup_printf("title=%" G_GINT64_FORMAT "&found=yes&show=asked&page=1", other);
		reply = post_part(fx, answer, form);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "You said this is Copperfen Nights (Remixes)");
		axis_test_reply_clear(&reply);
		sql = g_strdup_printf("SELECT count(*) FROM music_disk_unit WHERE id = %" G_GINT64_FORMAT " AND state = 'pending'"
			" AND answer_title_id = %" G_GINT64_FORMAT " AND decided_by = 'root'", unit, other);
		g_assert_cmpint(query_int(fx, sql), ==, 1);
		/* An album that Axis does not have, and a folder that no longer waits. */
		reply = post_part(fx, answer, form);
		g_assert_cmpuint(reply.status, ==, 409);
		axis_test_reply_clear(&reply);
		g_free(answer);
		answer = g_strdup_printf("/music/on-disk/%" G_GINT64_FORMAT "/answer", unit_named(fx, "Row/002"));
		reply = post_part(fx, answer, "title=99999999&found=yes");
		g_assert_cmpuint(reply.status, ==, 409);
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpint(query_int(fx, ASKED_COUNT), ==, 1);

	/* Without script: a page of its own, whose search is left to the job. */
	unit = unit_named(fx, "Row/002");
	g_free(base);
	g_free(open);
	base = g_strdup_printf("/music/on-disk/%" G_GINT64_FORMAT "/search", unit);
	open = g_strdup_printf("%s?show=asked&page=1", base);
	reply = get_as(fx, fx->admin, open);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<h1>Search for the album</h1>");
	assert_contains(reply.body, ">Go back to the folder</a>");
	assert_lacks(reply.body, "/results");
	save_page("disk-search.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, open, base, "artist=Bo+Sample&album=Tidewater&show=asked&page=1");
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "/music/on-disk?show=asked&page=1&done=searching&at=unit-");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, open);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
}

/* ── Following an artist (stage 5) ──────────────────────────────── */

/* Made-up artists and release groups of the follows' tests alone, answered
 * by the stand-in as each test says (axis_test_musicbrainz_answer()). */
#define MB_REFUSED   "a1000000-0000-4000-8000-000000000009"	/* answered 400 */
#define MB_GONE      "a1000000-0000-4000-8000-000000000010"	/* answered 404 */
#define MB_BROKEN    "a1000000-0000-4000-8000-000000000011"	/* answered 500 */
#define MB_LAMPS     "a1000000-0000-4000-8000-000000000012"	/* Quill Lamps, a list of the test's own */
#define MB_MERGED_1  "a1000000-0000-4000-8000-000000000013"	/* merged into the first Bo Sample */
#define MB_MERGED_2  "a1000000-0000-4000-8000-000000000014"	/* another, later */
#define MB_LAMP_1    "b1000000-0000-4000-8000-0000000000e1"	/* Lamp Harbour */
#define MB_LAMP_2    "b1000000-0000-4000-8000-0000000000e2"	/* Lamp Harbour entered twice */
#define MB_UNDATED   "b1000000-0000-4000-8000-0000000000e3"	/* Undated Songs, no date */
#define MB_ODDMENT   "b1000000-0000-4000-8000-0000000000e4"	/* Oddment, of a type Axis does not know */
#define MB_FORMER    "b1000000-0000-4000-8000-0000000000f7"	/* an id Orchard Lanterns had */
#define MB_RENAMED   "b1000000-0000-4000-8000-0000000000f6"	/* the stored record, named anew */

/* Orchard Lanterns first out in two months, as its full record says (a
 * browse does not overwrite it). */
#define B7_FUTURE "UPDATE meta_title SET release_date = current_date + 60, year = extract(year FROM current_date + 60)," \
	" detail_fetched_at = now() WHERE kind = 'album' AND provider_id = '" AXIS_TEST_MB_B7 "'"

/* The follow form posted from the artist's page: the answer. */
static AxisTestReply
post_follow(
	Fixture     *fx,
	gint64       artist,
	const gchar *fields
){
	g_autofree gchar *page = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/follow", artist);

	return post_as(fx, fx->admin, page, page, fields);
}

/* "Only new albums" of @types, posted. */
static void
follow_new(
	Fixture     *fx,
	gint64       artist,
	const gchar *types
){
	AxisTestReply reply = post_follow(fx, artist, types);

	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=followed");
	axis_test_reply_clear(&reply);
}

#define TYPES_DEFAULT "mode=new&profile=0&root=0&type-0=yes&type-1=yes"

/* The follows due now, whatever their day: one read was read two days ago,
 * one whose read failed failed seven hours ago, and nothing was sent in the
 * last hour. */
static void
make_due(Fixture *fx)
{
	axis_test_db_exec(fx->t->db, "UPDATE music_follow SET read_at = CASE WHEN read_at IS NOT NULL"
		" THEN now() - interval '2 days' END, failed_at = CASE WHEN failed_at IS NOT NULL"
		" THEN now() - interval '7 hours' END, tried_at = NULL, tried_requests = 0");
}

static void
run_refresh(
	Fixture                *fx,
	AxisMusicRefreshReport *report
){
	g_autoptr(GError) error = NULL;
	gboolean ok = axis_music_run_refresh_follows(fx->music, NULL, report, &error);

	g_assert_no_error(error);
	g_assert_true(ok);
}

/* A made-up artist stored as a credit stores one: its id. */
static gint64
made_up_artist(
	Fixture     *fx,
	const gchar *mbid,
	const gchar *name
){
	g_autofree gchar *sql = g_strdup_printf("INSERT INTO meta_music_artist (mbid, name) VALUES ('%s', '%s')"
		" RETURNING id", mbid, name);
	gint64 id = query_int(fx, sql);

	g_assert_cmpint(id, >, 0);
	return id;
}

/* One release group as a browse of an artist's lists it. */
static gchar *
group_json(
	const gchar *id,
	const gchar *title,
	const gchar *primary,
	const gchar *secondary,
	const gchar *date,
	const gchar *artist_mbid,
	const gchar *artist_name
){
	return g_strdup_printf("{\"id\": \"%s\", \"title\": \"%s\", \"primary-type\": \"%s\", \"secondary-types\": %s,"
		" \"first-release-date\": \"%s\", \"disambiguation\": \"\", \"artist-credit\": [{\"name\": \"%s\","
		" \"joinphrase\": \"\", \"artist\": {\"id\": \"%s\", \"name\": \"%s\", \"sort-name\": \"%s\","
		" \"disambiguation\": \"\"}}]}", id, title, primary, secondary, date, artist_name, artist_mbid, artist_name,
		artist_name);
}

/* The stand-in answers the browse of @artist_mbid's release groups with
 * @groups (NULL-terminated), one page. */
static void
answer_groups(
	Fixture             *fx,
	const gchar         *artist_mbid,
	const gchar *const  *groups
){
	g_autoptr(GString) body = g_string_new(NULL);
	g_autofree gchar *query = g_strdup_printf("artist=%s", artist_mbid);
	guint n = 0;

	while (groups[n] != NULL)
		n++;
	g_string_append_printf(body, "{\"release-group-count\": %u, \"release-group-offset\": 0, \"release-groups\": [", n);
	for (n = 0; groups[n] != NULL; n++)
		g_string_append_printf(body, "%s%s", n > 0 ? ", " : "", groups[n]);
	g_string_append(body, "]}");
	axis_test_musicbrainz_answer(fx->mb, "/ws/2/release-group", query, 200, body->str);
}

/* The stand-in answers the browse of @artist_mbid's release groups with
 * @status. */
static void
answer_status(
	Fixture     *fx,
	const gchar *artist_mbid,
	guint        status
){
	g_autofree gchar *query = g_strdup_printf("artist=%s", artist_mbid);

	axis_test_musicbrainz_answer(fx->mb, "/ws/2/release-group", query, status, "{\"error\": \"a made-up answer\"}");
}

/* The stand-in answers the browse of The Placeholders' release groups with
 * Orchard Lanterns, which they share with the first Bo Sample. */
static void
answer_placeholders(Fixture *fx)
{
	axis_test_musicbrainz_answer(fx->mb, "/ws/2/release-group", "artist=a1000000-0000-4000-8000-000000000003", 200,
		"{\"release-group-count\": 1, \"release-group-offset\": 0, \"release-groups\": [{\"id\": \""
		AXIS_TEST_MB_B7 "\", \"title\": \"Orchard Lanterns\", \"primary-type\": \"Album\", \"secondary-types\": [],"
		" \"first-release-date\": \"2024-09-13\", \"disambiguation\": \"\", \"artist-credit\": [{\"name\": \"Bo Sample\","
		" \"joinphrase\": \" & \", \"artist\": {\"id\": \"" AXIS_TEST_MB_A1 "\", \"name\": \"Bo Sample\","
		" \"sort-name\": \"Sample, Bo\", \"disambiguation\": \"folk singer from Example Bay\"}}, {\"name\":"
		" \"The Placeholders\", \"joinphrase\": \"\", \"artist\": {\"id\": \"a1000000-0000-4000-8000-000000000003\","
		" \"name\": \"The Placeholders\", \"sort-name\": \"Placeholders, The\", \"disambiguation\": \"\"}}]}]}");
}

/* The album removed from its confirmation page, as a person removes it. */
static void
remove_album(
	Fixture *fx,
	gint64   album
){
	g_autofree gchar *path = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/remove", album);
	AxisTestReply reply = post_as(fx, fx->admin, path, path, "confirm=yes");

	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
}

/* Stop following, the first way, confirmed. */
static void
stop_following(
	Fixture *fx,
	gint64   artist
){
	g_autofree gchar *stop = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/stop", artist);
	AxisTestReply reply = post_as(fx, fx->admin, stop, stop, "confirm=yes&remove=no");

	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=unfollowed");
	axis_test_reply_clear(&reply);
}

/* The value of the input named @name, or NULL. */
static gchar *
value_named(
	const gchar *html,
	const gchar *name
){
	g_autofree gchar *tag = input_named(html, name);
	const gchar *at = tag != NULL ? strstr(tag, "value=\"") : NULL;
	const gchar *end;

	if (at == NULL)
		return NULL;
	at += strlen("value=\"");
	end = strchr(at, '"');
	g_assert_nonnull(end);
	return g_strndup(at, (gsize)(end - at));
}

/* The form of the notice of the follow @follow on the Attention page, up to
 * its end; NULL when the page has none.  An active notice's form holds what
 * it dismisses (its "newest"); a dismissed one's does not. */
static gchar *
follow_notice_form(
	Fixture *fx,
	gint64   follow
){
	g_autofree gchar *subject = g_strdup_printf("name=\"subject\" value=\"%" G_GINT64_FORMAT "\"", follow);
	AxisTestReply reply;
	const gchar *at;
	gchar *found = NULL;

	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	for (at = strstr(reply.body, "value=\"music.follow\""); at != NULL && found == NULL;
	     at = strstr(at + 1, "value=\"music.follow\"")) {
		const gchar *end = strstr(at, "</form>");

		g_assert_nonnull(end);
		if (g_strstr_len(at, end - at, subject) != NULL)
			found = g_strndup(at, (gsize)(end - at));
	}
	axis_test_reply_clear(&reply);
	return found;
}

/* The "newest" an active notice's form holds, -1 when it holds none. */
static gint64
newest_of(const gchar *form)
{
	const gchar *at = form != NULL ? strstr(form, "name=\"newest\" value=\"") : NULL;

	return at != NULL ? g_ascii_strtoll(at + strlen("name=\"newest\" value=\""), NULL, 10) : -1;
}

static gint64
follow_of(
	Fixture *fx,
	gint64   artist
){
	g_autofree gchar *sql = g_strdup_printf("SELECT coalesce((SELECT id FROM music_follow WHERE artist_id = %"
		G_GINT64_FORMAT "), 0)", artist);

	return query_int(fx, sql);
}

/*
 * Spec (music): All albums, from the list the person reviews; A page viewed
 * asks nothing; Left unticked.  The form, the review and the follow itself
 * cause no request to MusicBrainz; the albums left ticked are added as the
 * list adds them, and the ones left unticked are refused, for each artist
 * credited on them: Orchard Lanterns, dated after the follow's day, is not
 * added by the next read either, nor by a follow made again, whose list
 * shows it unticked and says why.
 */
static void
test_follow_all_from_list(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *form_page = NULL;
	g_autofree gchar *offered = NULL;
	g_autoptr(GString) fields = g_string_new("mode=all&profile=0&root=0&type-0=yes&type-1=yes");
	g_autoptr(GString) reviewed = g_string_new(NULL);
	AxisMusicRefreshReport report;
	guint before;
	gint64 artist;

	switch_music(fx, TRUE);
	artist = open_bo_sample(fx);
	form_page = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/follow", artist);

	/* The artist's page offers Follow; the form is of stored things. */
	{
		g_autofree gchar *page = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT, artist);

		reply = get_as(fx, fx->admin, page);
		assert_contains(reply.body, "<h2>Follow this artist</h2>");
		assert_contains(reply.body, ">Follow</a>");
		axis_test_reply_clear(&reply);
	}
	before = axis_test_musicbrainz_requests(fx->mb);
	reply = get_as(fx, fx->admin, form_page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Only new albums");
	assert_contains(reply.body, "All albums, from a list I review");
	assert_contains(reply.body, "Album types to take");
	assert_contains(reply.body, "a first release after today (the date in UTC)");
	{
		g_autofree gchar *albums = input_named(reply.body, "type-0");
		g_autofree gchar *eps = input_named(reply.body, "type-1");
		g_autofree gchar *singles = input_named(reply.body, "type-2");

		assert_contains(albums, "checked");
		assert_contains(eps, "checked");
		assert_lacks(singles, "checked");
	}
	assert_lacks(reply.body, "Monitor");
	assert_lacks(reply.body, "monitor");
	assert_csp_clean(reply.body);
	save_page("follow-form.html", reply.body);
	axis_test_reply_clear(&reply);

	/* "All albums" answers the list first: nothing is followed yet. */
	reply = post_follow(fx, artist, fields->str);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "review its albums");
	assert_contains(reply.body, "An album you leave unticked is never added by a follow, whatever its date.");
	assert_contains(reply.body, "Follow and add these albums");
	{
		static const gchar *const ticked[] = { AXIS_TEST_MB_B1, AXIS_TEST_MB_B2, AXIS_TEST_MB_B3, AXIS_TEST_MB_B7,
			NULL };
		static const gchar *const unticked[] = { AXIS_TEST_MB_B4, AXIS_TEST_MB_B5, AXIS_TEST_MB_B6, NULL };
		guint i;

		for (i = 0; ticked[i] != NULL; i++) {
			g_autofree gchar *name = g_strdup_printf("album-%" G_GINT64_FORMAT, title_of(fx, ticked[i]));
			g_autofree gchar *tag = input_named(reply.body, name);

			g_assert_nonnull(tag);
			assert_contains(tag, "checked");
		}
		for (i = 0; unticked[i] != NULL; i++) {
			g_autofree gchar *name = g_strdup_printf("album-%" G_GINT64_FORMAT, title_of(fx, unticked[i]));
			g_autofree gchar *tag = input_named(reply.body, name);

			g_assert_nonnull(tag);
			assert_lacks(tag, "checked");
		}
	}
	/* What the list offered goes back with it. */
	offered = value_named(reply.body, "offered");
	g_assert_nonnull(offered);
	{
		g_auto(GStrv) ids = g_strsplit(offered, ",", -1);

		g_assert_cmpuint(g_strv_length(ids), ==, 7);
	}
	assert_csp_clean(reply.body);
	save_page("follow-review.html", reply.body);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 0);

	/* The list sent back with Orchard Lanterns left unticked. */
	g_string_append_printf(reviewed, "mode=all&reviewed=yes&profile=0&root=0&type-0=yes&type-1=yes&album-%"
		G_GINT64_FORMAT "=yes&album-%" G_GINT64_FORMAT "=yes&album-%" G_GINT64_FORMAT "=yes&offered=%s",
		title_of(fx, AXIS_TEST_MB_B1), title_of(fx, AXIS_TEST_MB_B2), title_of(fx, AXIS_TEST_MB_B3), offered);
	reply = post_follow(fx, artist, reviewed->str);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=followed");
	axis_test_reply_clear(&reply);
	/* Nothing of this asked MusicBrainz: not the form, the review, nor the
	 * follow (the albums' releases come by a job, after). */
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, before);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow WHERE mode = 'all' AND types = 3"
		" AND since = (now() AT TIME ZONE 'UTC')::date"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE added_how = 'follow' AND get_missing"
		" AND follow_id = (SELECT id FROM music_follow)"), ==, 3);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B7), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'followed' AND album_id IS NULL"),
		==, 1);
	/* Each left unticked is refused, Orchard Lanterns for both its artists. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow_skip WHERE how = 'unticked'"
		" AND mbid = '" AXIS_TEST_MB_B7 "'"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(DISTINCT mbid) FROM music_follow_skip WHERE how = 'unticked'"), ==, 4);
	settle_releases(fx);

	/* The artist's page says it is followed, and from when. */
	{
		g_autofree gchar *page = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT, artist);

		reply = get_as(fx, fx->admin, page);
		assert_contains(reply.body, "<h2>Followed</h2>");
		assert_contains(reply.body, "started from a list that you reviewed");
		assert_contains(reply.body, "with a first release after that day, a date in UTC");
		assert_contains(reply.body, "It has added 3 albums so far.");
		assert_contains(reply.body, ">Stop following</a>");
		assert_contains(reply.body, ">Stop following and remove its albums without files</a>");
		g_assert_true(strstr(reply.body, ">Stop following</a>") <
			strstr(reply.body, ">Stop following and remove its albums without files</a>"));
		assert_csp_clean(reply.body);
		save_page("artist-followed.html", reply.body);
		axis_test_reply_clear(&reply);
	}
	/* Orchard Lanterns turns out to come after the day of the follow: the
	 * next read does not add it, as it was left unticked. */
	axis_test_db_exec(fx->t->db, B7_FUTURE);
	make_due(fx);
	run_refresh(fx, &report);
	g_assert_cmpuint(report.read, ==, 1);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B7), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 3);

	/* Nor does a follow made again, whose list says why it is unticked. */
	stop_following(fx, artist);
	reply = post_follow(fx, artist, fields->str);
	g_assert_cmpuint(reply.status, ==, 200);
	{
		g_autofree gchar *name = g_strdup_printf("album-%" G_GINT64_FORMAT, title_of(fx, AXIS_TEST_MB_B7));
		g_autofree gchar *tag = input_named(reply.body, name);

		g_assert_nonnull(tag);
		assert_lacks(tag, "checked");
		assert_contains(reply.body, "You left it unticked before");
	}
	axis_test_reply_clear(&reply);
	follow_new(fx, artist, TYPES_DEFAULT);
	run_refresh(fx, &report);
	g_assert_cmpuint(report.read, ==, 1);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B7), ==, 0);
	/* Nor a follow of the other artist credited on it, whose list holds
	 * it. */
	{
		gint64 other = artist_of(fx, "a1000000-0000-4000-8000-000000000003");
		guint before_other;

		g_assert_cmpint(other, >, 0);
		answer_placeholders(fx);
		follow_new(fx, other, TYPES_DEFAULT);
		axis_test_db_exec(fx->t->db, "UPDATE music_follow SET since = '2000-01-01'");
		make_due(fx);
		before_other = axis_test_musicbrainz_requests(fx->mb);
		run_refresh(fx, &report);
		g_assert_cmpuint(report.read, ==, 1);
		g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb) - before_other, ==, 1);
		g_assert_cmpint(follow_of(fx, other), >, 0);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow WHERE read_at > now() - interval '1 minute'"
			" AND artist_id = (SELECT id FROM meta_music_artist WHERE mbid = 'a1000000-0000-4000-8000-000000000003')"),
			==, 1);
		g_assert_cmpuint(report.added, ==, 0);
		g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B7), ==, 0);
		axis_test_musicbrainz_answers_clear(fx->mb);
	}
}

/*
 * Spec (music): Only new albums; A new album of a chosen type; An older
 * album; A date of a year or a month.  Following adds nothing at once, and
 * the follow's day is today.  A date given only to the year or the month
 * counts from its first day, which must be after the follow's day: Tidewater
 * Almanac ("2021") is not new to a follow of 2021-06-01 or of 2021-01-01,
 * and Saltmere EP ("2018-06") is not new to one of 2018-06-15, but is to one
 * of 2018-05-31.  What is added has the switch on, the follow's profile and
 * folder, and is in History.
 */
static void
test_follow_only_new(Fixture *fx, gconstpointer data)
{
	AxisMusicRefreshReport report;
	gint64 artist;

	switch_music(fx, TRUE);
	artist = open_bo_sample(fx);
	follow_new(fx, artist, TYPES_DEFAULT);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow WHERE mode = 'new'"
		" AND since = (now() AT TIME ZONE 'UTC')::date AND read_at IS NULL"), ==, 1);
	/* Today is after every album of the list: nothing is added. */
	run_refresh(fx, &report);
	g_assert_cmpuint(report.read, ==, 1);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 0);

	/* A day inside Tidewater Almanac's year: only Orchard Lanterns. */
	axis_test_db_exec(fx->t->db, "UPDATE music_follow SET since = '2021-06-01'");
	make_due(fx);
	run_refresh(fx, &report);
	g_assert_cmpuint(report.read, ==, 1);
	g_assert_cmpuint(report.added, ==, 1);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B7), >, 0);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B2), ==, 0);
	/* Its first day itself is not after it. */
	axis_test_db_exec(fx->t->db, "UPDATE music_follow SET since = '2021-01-01'");
	make_due(fx);
	run_refresh(fx, &report);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B2), ==, 0);
	/* A day inside the EP's month: the albums after it, not the EP. */
	axis_test_db_exec(fx->t->db, "UPDATE music_follow SET since = '2018-06-15'");
	make_due(fx);
	run_refresh(fx, &report);
	g_assert_cmpuint(report.added, ==, 2);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B1), >, 0);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B2), >, 0);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B3), ==, 0);
	axis_test_db_exec(fx->t->db, "UPDATE music_follow SET since = '2018-05-31'");
	make_due(fx);
	run_refresh(fx, &report);
	g_assert_cmpuint(report.added, ==, 1);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B3), >, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE added_how = 'follow' AND get_missing"
		" AND follow_id = (SELECT id FROM music_follow) AND profile_id = (SELECT profile_id FROM music_follow)"), ==, 4);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'added'"
		" AND text = 'Added by the follow of its artist, to get the whole album.'"), ==, 4);
	/* Read again, they are managed: nothing more. */
	make_due(fx);
	run_refresh(fx, &report);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 4);
	settle_releases(fx);
	/* The artist is in the Artists list, followed. */
	{
		AxisTestReply reply = get_as(fx, fx->admin, "/music/artists");

		assert_contains(reply.body, "Bo Sample");
		assert_contains(reply.body, " - followed");
		axis_test_reply_clear(&reply);
	}
}

/*
 * Spec (music): An album of another type.  A follow of the live albums and
 * the singles adds those listed after its day and not the compilation or the
 * studio albums, whatever their dates; the default types are the studio
 * albums and the EPs.
 */
static void
test_follow_types(Fixture *fx, gconstpointer data)
{
	AxisMusicRefreshReport report;
	gint64 artist;

	switch_music(fx, TRUE);
	artist = open_bo_sample(fx);
	g_assert_cmpuint(axis_music_follow_default_types(), ==, 3);
	follow_new(fx, artist, "mode=new&profile=0&root=0&type-2=yes&type-3=yes");
	g_assert_cmpint(query_int(fx, "SELECT types FROM music_follow"), ==, 12);
	axis_test_db_exec(fx->t->db, "UPDATE music_follow SET since = '2000-01-01'");
	run_refresh(fx, &report);
	g_assert_cmpuint(report.added, ==, 2);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B4), >, 0);	/* live */
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B6), >, 0);	/* single */
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B5), ==, 0);	/* compilation */
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B1), ==, 0);	/* studio */
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B2), ==, 0);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B3), ==, 0);	/* EP */
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B7), ==, 0);
	/* No type ticked is refused, and so is a mode that is not one. */
	{
		AxisTestReply reply = post_follow(fx, artist, "mode=new&profile=0&root=0");

		g_assert_cmpuint(reply.status, ==, 400);
		axis_test_reply_clear(&reply);
		reply = post_follow(fx, artist, "mode=most&profile=0&root=0&type-0=yes");
		g_assert_cmpuint(reply.status, ==, 400);
		axis_test_reply_clear(&reply);
		reply = post_follow(fx, artist, TYPES_DEFAULT);
		g_assert_cmpuint(reply.status, ==, 409);
		assert_contains(reply.body, "Axis follows that artist already.");
		axis_test_reply_clear(&reply);
	}
	settle_releases(fx);
}

/*
 * Spec (music): Removed, then listed again; Followed again.  An album a
 * person removed that a follow added, first released after the follow's
 * day, is not added again by the next read, which lists it again; its
 * refusal outlives Stop following, so a follow made again does not add it
 * either; and one removed that the person had added by hand is refused
 * too, with no follow there.
 */
static void
test_follow_removed_not_again(Fixture *fx, gconstpointer data)
{
	AxisMusicRefreshReport report;
	guint before;
	gint64 artist;
	gint64 album;

	switch_music(fx, TRUE);
	artist = open_bo_sample(fx);
	axis_test_db_exec(fx->t->db, B7_FUTURE);
	follow_new(fx, artist, TYPES_DEFAULT);
	run_refresh(fx, &report);
	g_assert_cmpuint(report.added, ==, 1);
	settle_releases(fx);
	album = album_of(fx, AXIS_TEST_MB_B7);
	g_assert_cmpint(album, >, 0);
	remove_album(fx, album);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B7), ==, 0);
	/* For both artists credited on it. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow_skip WHERE how = 'removed'"
		" AND mbid = '" AXIS_TEST_MB_B7 "'"), ==, 2);

	make_due(fx);
	before = axis_test_musicbrainz_requests(fx->mb);
	run_refresh(fx, &report);
	/* It read the list (MusicBrainz lists the album still), and added
	 * nothing. */
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), >, before);
	g_assert_cmpuint(report.read, ==, 1);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B7), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 0);

	/* Stop following keeps the refusal, and a follow made again keeps to
	 * it, though the album is still after its day. */
	stop_following(fx, artist);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow_skip"), ==, 2);
	follow_new(fx, artist, TYPES_DEFAULT);
	run_refresh(fx, &report);
	g_assert_cmpuint(report.read, ==, 1);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B7), ==, 0);

	/* An album of the artist's that is not a follow's, removed. */
	{
		AxisMusicAdd add;
		gint64 added = 0;
		g_autoptr(GError) error = NULL;

		memset(&add, 0, sizeof(add));
		add.title_id = title_of(fx, AXIS_TEST_MB_B3);
		g_assert_true(axis_music_add(fx->music, &add, "root", &added, &error));
		g_assert_no_error(error);
		g_assert_true(axis_music_remove(fx->music, added, "root", &error));
		g_assert_no_error(error);
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow_skip WHERE how = 'removed'"
		" AND mbid = '" AXIS_TEST_MB_B3 "' AND by_user = 'root'"), ==, 1);
	axis_test_db_exec(fx->t->db, "UPDATE music_follow SET since = '2000-01-01'");
	make_due(fx);
	run_refresh(fx, &report);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B3), ==, 0);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B7), ==, 0);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B1), >, 0);
	settle_releases(fx);
}

/*
 * Spec (music): One album under two ids.  A refusal holds for every
 * MusicBrainz id the album's record has, and an album Axis has under one id
 * is not added again under another: Orchard Lanterns removed, then its
 * stored record named by another id (as a merge of two records leaves it),
 * is not added when the list names it by its own; two release groups of one
 * album (the same title as compared, type and year) in one list are added
 * once, and once that one is removed neither comes back.  An album with no
 * date is not added, nor one of a type Axis does not know, which is not a
 * studio album.
 */
static void
test_follow_one_album_two_ids(Fixture *fx, gconstpointer data)
{
	AxisMusicRefreshReport report;
	g_autofree gchar *lamp_1 = NULL;
	g_autofree gchar *lamp_2 = NULL;
	g_autofree gchar *undated = NULL;
	g_autofree gchar *oddment = NULL;
	gint64 artist;
	gint64 lamps;
	gint64 album;

	switch_music(fx, TRUE);
	artist = open_bo_sample(fx);
	axis_test_db_exec(fx->t->db, B7_FUTURE);
	follow_new(fx, artist, TYPES_DEFAULT);
	run_refresh(fx, &report);
	g_assert_cmpuint(report.added, ==, 1);
	settle_releases(fx);
	album = album_of(fx, AXIS_TEST_MB_B7);
	g_assert_cmpint(album, >, 0);
	/* The record holds an id it had before, as a merge of two leaves it:
	 * the refusal is by each. */
	{
		g_autofree gchar *sql = g_strdup_printf("INSERT INTO meta_external_id (title_id, kind, scheme, value)"
			" VALUES (%" G_GINT64_FORMAT ", 'album', 'musicbrainz', '" MB_FORMER "')",
			title_of(fx, AXIS_TEST_MB_B7));

		axis_test_db_exec(fx->t->db, sql);
	}
	remove_album(fx, album);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow_skip WHERE mbid IN ('" AXIS_TEST_MB_B7 "', '"
		MB_FORMER "')"), ==, 4);
	/* The stored record named anew: the list's id is a new record's, which
	 * the refusal still holds back. */
	axis_test_db_exec(fx->t->db, "UPDATE meta_external_id SET value = '" MB_RENAMED "'"
		" WHERE value = '" AXIS_TEST_MB_B7 "'");
	axis_test_db_exec(fx->t->db, "UPDATE meta_title SET provider_id = '" MB_RENAMED "'"
		" WHERE provider_id = '" AXIS_TEST_MB_B7 "'");
	/* Only Orchard Lanterns, of 2024 in the list, is after this day. */
	axis_test_db_exec(fx->t->db, "UPDATE music_follow SET since = '2021-06-01'");
	make_due(fx);
	run_refresh(fx, &report);
	g_assert_cmpuint(report.read, ==, 1);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpint(title_of(fx, AXIS_TEST_MB_B7), >, 0);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B7), ==, 0);

	/* A list of its own: one album entered twice, one with no date, one of
	 * a type Axis does not know.  (Bo Sample no longer followed, so that
	 * each run reads it.) */
	stop_following(fx, artist);
	lamps = made_up_artist(fx, MB_LAMPS, "Quill Lamps");
	lamp_1 = group_json(MB_LAMP_1, "Lamp Harbour", "Album", "[]", "2031-03-01", MB_LAMPS, "Quill Lamps");
	lamp_2 = group_json(MB_LAMP_2, "Lamp Harbour", "Album", "[]", "2031-03-01", MB_LAMPS, "Quill Lamps");
	undated = group_json(MB_UNDATED, "Undated Songs", "Album", "[]", "", MB_LAMPS, "Quill Lamps");
	oddment = group_json(MB_ODDMENT, "Oddment", "Album", "[\"Made-up Type\"]", "2031-05-01", MB_LAMPS,
		"Quill Lamps");
	{
		const gchar *const groups[] = { lamp_1, lamp_2, undated, oddment, NULL };

		answer_groups(fx, MB_LAMPS, groups);
	}
	follow_new(fx, lamps, TYPES_DEFAULT);
	axis_test_db_exec(fx->t->db, "UPDATE music_follow SET since = '2000-01-01'");
	make_due(fx);
	run_refresh(fx, &report);
	g_assert_cmpuint(report.failed, ==, 0);
	g_assert_cmpuint(report.read, ==, 1);
	g_assert_cmpuint(report.added, ==, 1);
	g_assert_cmpint(title_of(fx, MB_LAMP_1), >, 0);
	g_assert_cmpint(title_of(fx, MB_LAMP_2), >, 0);
	g_assert_cmpint(title_of(fx, MB_UNDATED), >, 0);
	g_assert_cmpint(title_of(fx, MB_ODDMENT), >, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album a JOIN meta_title t ON t.id = a.title_id"
		" WHERE t.provider_id IN ('" MB_LAMP_1 "', '" MB_LAMP_2 "')"), ==, 1);
	g_assert_cmpint(album_of(fx, MB_UNDATED), ==, 0);
	g_assert_cmpint(album_of(fx, MB_ODDMENT), ==, 0);
	/* The unknown type is kept as one, and the album is among the others. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_group g JOIN meta_title t ON t.id = g.title_id"
		" WHERE t.provider_id = '" MB_ODDMENT "' AND g.secondary_types = ARRAY['unknown']"), ==, 1);
	/* Read again: still one. */
	make_due(fx);
	run_refresh(fx, &report);
	g_assert_cmpuint(report.read, ==, 1);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album a JOIN meta_title t ON t.id = a.title_id"
		" WHERE t.provider_id IN ('" MB_LAMP_1 "', '" MB_LAMP_2 "')"), ==, 1);
	/* The one added removed: neither comes back. */
	album = album_of(fx, MB_LAMP_1) != 0 ? album_of(fx, MB_LAMP_1) : album_of(fx, MB_LAMP_2);
	remove_album(fx, album);
	make_due(fx);
	run_refresh(fx, &report);
	g_assert_cmpuint(report.read, ==, 1);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpint(album_of(fx, MB_LAMP_1), ==, 0);
	g_assert_cmpint(album_of(fx, MB_LAMP_2), ==, 0);
	axis_test_musicbrainz_answers_clear(fx->mb);
	settle_releases(fx);
}

/*
 * Spec (music): The share is used up; A restart.  The job asks for at most
 * the share of an hour's requests that music.provider_share says, counting
 * what the last hour's runs asked, and a read that the share cuts short
 * stores nothing and is no failure.  A run that starts with part of the
 * hour used sends only what is left of it.  The count is in the database: a
 * run of a module that began after the first (a restart) asks nothing more
 * in the hour, and when the hour has passed the follow that was not read
 * has its turn.  A day's share of the follows is read in each run.
 */
static void
test_follow_share_of_budget(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisMusicRefreshReport report;
	AxisMusic *restarted;
	guint before;
	gint64 artist;
	gint64 other;

	switch_music(fx, TRUE);
	artist = open_bo_sample(fx);
	other = artist_of(fx, AXIS_TEST_MB_A2);
	g_assert_cmpint(other, >, 0);
	follow_new(fx, artist, TYPES_DEFAULT);
	follow_new(fx, other, TYPES_DEFAULT);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow"), ==, 2);
	axis_test_db_exec(fx->t->db, "UPDATE music_follow SET since = '2020-01-01'");
	/* 8 requests an hour, half of them the share: 4, of which a run in this
	 * hour has sent 2 already.  Bo Sample's list takes three. */
	axis_music_set_provider_hour(fx->music, 8);
	{
		g_autofree gchar *sql = g_strdup_printf("UPDATE music_follow SET tried_at = now(), tried_requests = 2"
			" WHERE artist_id = %" G_GINT64_FORMAT, other);

		axis_test_db_exec(fx->t->db, sql);
	}
	before = axis_test_musicbrainz_requests(fx->mb);
	run_refresh(fx, &report);
	/* A day's share of two follows is one; it sent what was left, 2. */
	g_assert_cmpuint(report.following, ==, 2);
	g_assert_cmpuint(report.due, ==, 1);
	g_assert_cmpuint(report.read, ==, 0);
	g_assert_cmpuint(report.failed, ==, 0);
	g_assert_cmpuint(report.cut, ==, 1);
	g_assert_cmpuint(report.requests, ==, 2);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb) - before, ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow WHERE failures = 0 AND read_at IS NULL"
		" AND failed_at IS NULL"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT coalesce(sum(tried_requests), 0) FROM music_follow"
		" WHERE tried_at > now() - interval '1 hour'"), ==, 4);
	/* The same hour: nothing is asked. */
	before = axis_test_musicbrainz_requests(fx->mb);
	run_refresh(fx, &report);
	g_assert_cmpuint(report.read, ==, 0);
	g_assert_cmpuint(report.cut, ==, 1);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, before);
	/* After a restart: a module made anew over the same database. */
	restarted = axis_music_new(fx->t->pool, fx->settings, fx->meta, fx->indexers, fx->downloads, fx->t->storage);
	axis_meta_set_kind_enabled(fx->meta, AXIS_META_KIND_ALBUM, TRUE);
	axis_music_set_provider_hour(restarted, 8);
	g_assert_true(axis_music_run_refresh_follows(restarted, NULL, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.read, ==, 0);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, before);
	axis_music_unref(restarted);
	/* An hour later, with room for it: the follow that was first in line is
	 * read, then the other. */
	axis_test_db_exec(fx->t->db, "UPDATE music_follow SET tried_at = now() - interval '2 hours'");
	axis_music_set_provider_hour(fx->music, 20);
	before = axis_test_musicbrainz_requests(fx->mb);
	run_refresh(fx, &report);
	g_assert_cmpuint(report.read, ==, 1);
	g_assert_cmpuint(report.added, ==, 2);
	g_assert_cmpuint(report.requests, ==, 3);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb) - before, ==, 3);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow WHERE read_at IS NOT NULL"
		" AND artist_id = " "(SELECT id FROM meta_music_artist WHERE mbid = '" AXIS_TEST_MB_A1 "')"), ==, 1);
	run_refresh(fx, &report);
	g_assert_cmpuint(report.read, ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow WHERE read_at IS NULL"), ==, 0);
	settle_releases(fx);
}

/*
 * Spec (music): Three failures; A notice dismissed.  A follow whose list
 * MusicBrainz answers 404 three times in a row is one notice, naming the
 * artist and linking to its page; dismissed, it stays dismissed while the
 * failures go on (its "newest" is when they began); a read that works ends
 * it, and three failures after that are a notice again.
 */
static void
test_follow_three_failures(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *link = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *dismiss = NULL;
	AxisMusicRefreshReport report;
	AxisTestReply reply;
	gint64 artist;
	gint64 follow;
	gint64 newest;
	guint i;

	switch_music(fx, TRUE);
	artist = open_bo_sample(fx);
	follow_new(fx, artist, TYPES_DEFAULT);
	follow = follow_of(fx, artist);
	link = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "#follow", artist);
	answer_status(fx, AXIS_TEST_MB_A1, 404);
	for (i = 1; i <= 3; i++) {
		g_autofree gchar *notice = NULL;

		make_due(fx);
		run_refresh(fx, &report);
		g_assert_cmpuint(report.failed, ==, 1);
		g_assert_cmpuint(report.read, ==, 0);
		g_assert_false(report.stopped);
		g_assert_cmpint(query_int(fx, "SELECT failures FROM music_follow"), ==, (gint64)i);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow WHERE failed_at IS NOT NULL"
			" AND failing_since IS NOT NULL"), ==, 1);
		notice = follow_notice_form(fx, follow);
		if (i < 3)
			g_assert_null(notice);
	}
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "<bdi>Bo Sample</bdi>");
	assert_contains(reply.body, "could not be read at MusicBrainz 3 times in a row, so Axis adds no new album of it");
	assert_contains(reply.body, link);
	{
		const gchar *first = strstr(reply.body, "followed artist");

		g_assert_nonnull(first);
		g_assert_null(strstr(first + 1, "followed artist"));
	}
	axis_test_reply_clear(&reply);
	/* The artist's page says what failed. */
	{
		g_autofree gchar *page = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT, artist);

		reply = get_as(fx, fx->admin, page);
		assert_contains(reply.body, "The last 3 reads of its albums failed");
		axis_test_reply_clear(&reply);
	}
	/* Its "newest" is the first failure's time, in seconds. */
	form = follow_notice_form(fx, follow);
	newest = newest_of(form);
	g_assert_cmpint(newest, ==, query_int(fx, "SELECT floor(extract(epoch FROM failing_since))::bigint"
		" FROM music_follow"));
	dismiss = g_strdup_printf("kind=music.follow&subject=%" G_GINT64_FORMAT "&severity=1&count=1&newest=%"
		G_GINT64_FORMAT, follow, newest);
	reply = post_as(fx, fx->admin, "/attention", "/attention/dismiss", dismiss);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_free(form);
	form = follow_notice_form(fx, follow);
	g_assert_nonnull(form);
	g_assert_cmpint(newest_of(form), ==, -1);
	/* A fourth failure, six hours later: still dismissed. */
	make_due(fx);
	run_refresh(fx, &report);
	g_assert_cmpuint(report.failed, ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT failures FROM music_follow"), ==, 4);
	g_free(form);
	form = follow_notice_form(fx, follow);
	g_assert_nonnull(form);
	g_assert_cmpint(newest_of(form), ==, -1);
	/* A read that works ends the notice. */
	axis_test_musicbrainz_answers_clear(fx->mb);
	make_due(fx);
	axis_test_db_exec(fx->t->db, "UPDATE music_follow SET since = current_date");
	run_refresh(fx, &report);
	g_assert_cmpuint(report.read, ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow WHERE failures = 0 AND failed_at IS NULL"
		" AND failing_since IS NULL AND failed_why IS NULL"), ==, 1);
	g_free(form);
	form = follow_notice_form(fx, follow);
	g_assert_null(form);
	/* Three failures after that are a notice again, not dismissed. */
	answer_status(fx, AXIS_TEST_MB_A1, 404);
	axis_test_db_exec(fx->t->db, "UPDATE music_follow SET failures = 2, failing_since = now() + interval '5 seconds',"
		" failed_at = now() - interval '7 hours', failed_why = 'MusicBrainz has no such title.'");
	make_due(fx);
	run_refresh(fx, &report);
	g_assert_cmpint(query_int(fx, "SELECT failures FROM music_follow"), ==, 3);
	form = follow_notice_form(fx, follow);
	g_assert_nonnull(form);
	g_assert_cmpint(newest_of(form), >, newest);
	axis_test_musicbrainz_answers_clear(fx->mb);
}

/*
 * Spec (music): One artist's read fails; MusicBrainz fails.  A read that
 * MusicBrainz refuses for its artist (a 400) counts against that follow
 * alone, which goes to the back of the line, and the run goes on; a 500 for
 * one artist counts against it once the next follow is read (which the run
 * reads to tell); MusicBrainz failing for several follows in a row, or
 * asking to be left alone, stops the run and counts against none of them.
 */
static void
test_follow_one_artist_fails(Fixture *fx, gconstpointer data)
{
	AxisMusicRefreshReport report;
	gint64 artist;
	gint64 refused;
	gint64 broken;

	switch_music(fx, TRUE);
	artist = open_bo_sample(fx);
	broken = made_up_artist(fx, MB_BROKEN, "Made-Up Broken Artist");
	refused = made_up_artist(fx, MB_REFUSED, "Made-Up Refused Artist");
	answer_status(fx, MB_BROKEN, 500);
	answer_status(fx, MB_REFUSED, 400);
	/* The broken one first in line, Bo Sample after it. */
	follow_new(fx, broken, TYPES_DEFAULT);
	follow_new(fx, artist, TYPES_DEFAULT);
	axis_test_db_exec(fx->t->db, "UPDATE music_follow SET since = '2020-01-01'");
	/* A day's share of two is one: the 500 is told from MusicBrainz's
	 * failure by reading the next, which works. */
	run_refresh(fx, &report);
	g_assert_false(report.stopped);
	g_assert_cmpuint(report.due, ==, 1);
	g_assert_cmpuint(report.failed, ==, 1);
	g_assert_cmpuint(report.read, ==, 1);
	g_assert_cmpuint(report.added, ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT failures FROM music_follow WHERE artist_id = (SELECT id FROM"
		" meta_music_artist WHERE mbid = '" MB_BROKEN "')"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow WHERE failed_at IS NOT NULL"), ==, 1);
	/* A 400 counts at once, and the run reads no more than its share. */
	follow_new(fx, refused, TYPES_DEFAULT);
	make_due(fx);
	run_refresh(fx, &report);
	g_assert_false(report.stopped);
	g_assert_cmpuint(report.failed, ==, 1);
	g_assert_cmpuint(report.read, ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT failures FROM music_follow WHERE artist_id = (SELECT id FROM"
		" meta_music_artist WHERE mbid = '" MB_REFUSED "')"), ==, 1);
	/* The two that failed are at the back of the line: Bo Sample next. */
	axis_test_db_exec(fx->t->db, "UPDATE music_follow SET read_at = now() - interval '2 days',"
		" failed_at = now() - interval '7 hours' WHERE failed_at IS NOT NULL");
	run_refresh(fx, &report);
	g_assert_cmpuint(report.read, ==, 1);
	g_assert_cmpuint(report.failed, ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow WHERE read_at > now() - interval '1 minute'"
		" AND artist_id = (SELECT id FROM meta_music_artist WHERE mbid = '" AXIS_TEST_MB_A1 "')"), ==, 1);

	/* MusicBrainz failing for every request: two follows in a row, and the
	 * run stops; nothing counts. */
	axis_test_musicbrainz_answers_clear(fx->mb);
	make_due(fx);
	axis_test_musicbrainz_failing(fx->mb, 50);
	run_refresh(fx, &report);
	axis_test_musicbrainz_failing(fx->mb, 0);
	g_assert_true(report.stopped);
	g_assert_cmpuint(report.failed, ==, 0);
	g_assert_cmpuint(report.read, ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT sum(failures) FROM music_follow"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow WHERE failures = 0 AND artist_id = (SELECT id"
		" FROM meta_music_artist WHERE mbid = '" AXIS_TEST_MB_A1 "')"), ==, 1);
}

/*
 * Spec (music): MusicBrainz asks to be left alone.  A 429 stops the run, and
 * the failure before it that MusicBrainz did not answer (a 500) counts
 * against no follow; while it pauses, a run sends nothing.
 */
static void
test_follow_left_alone(Fixture *fx, gconstpointer data)
{
	AxisMusicRefreshReport report;
	guint before;
	gint64 artist;
	gint64 broken;

	switch_music(fx, TRUE);
	artist = open_bo_sample(fx);
	broken = made_up_artist(fx, MB_BROKEN, "Made-Up Broken Artist");
	follow_new(fx, broken, TYPES_DEFAULT);
	follow_new(fx, artist, TYPES_DEFAULT);
	answer_status(fx, MB_BROKEN, 500);
	axis_test_musicbrainz_answer(fx->mb, "/ws/2/release-group", NULL, 429, "{\"error\": \"a made-up limit\"}");
	before = axis_test_musicbrainz_requests(fx->mb);
	run_refresh(fx, &report);
	g_assert_true(report.stopped);
	g_assert_cmpuint(report.failed, ==, 0);
	g_assert_cmpuint(report.read, ==, 0);
	g_assert_cmpuint(report.requests, ==, 2);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb) - before, ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT sum(failures) FROM music_follow"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow WHERE failing_since IS NOT NULL"), ==, 0);
	/* Paused: the next run sends nothing, and counts nothing. */
	make_due(fx);
	before = axis_test_musicbrainz_requests(fx->mb);
	run_refresh(fx, &report);
	g_assert_true(report.stopped);
	g_assert_cmpuint(report.failed, ==, 0);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, before);
	g_assert_cmpint(query_int(fx, "SELECT sum(failures) FROM music_follow"), ==, 0);
	axis_test_musicbrainz_answers_clear(fx->mb);
}

/* Albums the follow added: Copperfen Nights, Tidewater Almanac, Saltmere EP
 * and Orchard Lanterns, as they came.  Returns the follow's artist. */
static gint64
follow_with_albums(Fixture *fx)
{
	AxisMusicRefreshReport report;
	gint64 artist;

	switch_music(fx, TRUE);
	artist = open_bo_sample(fx);

	follow_new(fx, artist, TYPES_DEFAULT);
	axis_test_db_exec(fx->t->db, "UPDATE music_follow SET since = '2000-01-01'");
	run_refresh(fx, &report);
	g_assert_cmpuint(report.added, ==, 4);
	settle_releases(fx);
	return artist;
}

/*
 * Spec (music): Stop following.  Its confirmation says that the albums the
 * follow added stay and that no file is touched; confirming ends the follow,
 * keeps the albums, and is in History.  Posting without the confirmation is
 * refused.
 */
static void
test_follow_stop_keeps(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = NULL;
	g_autofree gchar *stop = NULL;
	AxisTestReply reply;
	gint64 artist;

	artist = follow_with_albums(fx);
	page = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT, artist);
	stop = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/stop", artist);
	reply = get_as(fx, fx->admin, stop);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Stop following Bo Sample?");
	assert_contains(reply.body, "The 4 albums the follow added stay in Music, with their files and downloads: "
		"nothing is removed, and no file is touched.");
	assert_contains(reply.body, ">Stop following</button>");
	assert_lacks(reply.body, "name=\"albums\"");
	assert_csp_clean(reply.body);
	save_page("follow-stop.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, stop, stop, "remove=no");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow"), ==, 1);
	stop_following(fx, artist);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 4);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE follow_id IS NOT NULL"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'unfollowed'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow_skip"), ==, 0);
	reply = get_as(fx, fx->admin, stop);
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "<h2>Follow this artist</h2>");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): Stop following and remove; The list changed.  The
 * confirmation lists by name the albums the follow added that have no file
 * and no download under way, and carries exactly those.  While it is open,
 * one of them gets a download and the follow adds another, so their number
 * is the same and the set is not: the post removes the listed ones that can
 * still go, as a person removes an album (each refused), keeps the one with
 * a download and the one not listed, says on its answer which stayed and
 * why, ends the follow, and touches no file.  A post that carries no list
 * is refused.
 */
static void
test_follow_stop_removes(Fixture *fx, gconstpointer data)
{
	AxisMusicRefreshReport report;
	g_autofree gchar *stop = NULL;
	g_autofree gchar *post = NULL;
	g_autofree gchar *listed = NULL;
	g_autofree gchar *sql = NULL;
	g_autofree gchar *form = NULL;
	AxisTestReply reply;
	gint64 artist;
	gint64 filed;
	gint64 copperfen;

	switch_music(fx, TRUE);
	artist = open_bo_sample(fx);
	/* Orchard Lanterns not after the follow's day yet. */
	axis_test_db_exec(fx->t->db, "UPDATE meta_title SET release_date = '1999-01-01', year = 1999,"
		" detail_fetched_at = now() WHERE kind = 'album' AND provider_id = '" AXIS_TEST_MB_B7 "'");
	follow_new(fx, artist, "mode=new&profile=0&root=0&type-0=yes&type-1=yes&type-3=yes");
	axis_test_db_exec(fx->t->db, "UPDATE music_follow SET since = '2000-01-01'");
	run_refresh(fx, &report);
	/* Copperfen Nights, Tidewater Almanac, Saltmere EP, and the live album. */
	g_assert_cmpuint(report.added, ==, 4);
	settle_releases(fx);
	filed = album_of(fx, AXIS_TEST_MB_B4);
	copperfen = album_of(fx, AXIS_TEST_MB_B1);
	g_free(sql);
	sql = g_strdup_printf("INSERT INTO library_file (root_id, volume_id, rel_path, kind, size, mtime_sec, mtime_nsec,"
		" ctime_sec, ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads, state, first_seen_generation,"
		" last_seen_generation, changed_generation, changed) VALUES ((SELECT id FROM library_root ORDER BY id LIMIT 1),"
		" %" G_GINT64_FORMAT ", 'Made Up/01 - Made Up.flac', 'audio', 1, 1, 0, 1, 0, 987651, 1, false, false, false,"
		" 'present', 1, 1, 1, false) RETURNING id", fx->volume_id);
	{
		g_autofree gchar *file = axis_test_db_query(fx->t->db, sql);
		g_autofree gchar *insert = g_strdup_printf("INSERT INTO music_file (album_id, file_id, format) VALUES (%"
			G_GINT64_FORMAT ", %s, 'FLAC')", filed, file);

		g_assert_nonnull(file);
		axis_test_db_exec(fx->t->db, insert);
	}

	stop = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/stop-and-remove", artist);
	post = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/stop", artist);
	/* Fix tags keeps an original of one that it removes: it is no page that
	 * says that no file is touched. */
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_plan (scope, label, state, made_by, compared_at) VALUES ('all',"
		" 'All albums', 'ready', 'alice', now());"
		"INSERT INTO music_tag_album (plan_id, album_id, place, state, compared_at) SELECT p.id, a.id, 1, 'written', now() FROM"
		" music_tag_plan p, music_album a JOIN meta_title t ON t.id = a.title_id WHERE t.title = 'Copperfen Nights';"
		"INSERT INTO import_recycle (volume_id, original_path, recycle_path, size, inode, how, state, owner_module, owner_id,"
		" owner_items) SELECT (SELECT min(id) FROM volume), 'music/made-up', '.axis-recycle/made-up', 1048576, 9000, 'linked', 'kept',"
		" 'music', album_id, '{}' FROM music_tag_album;"
		"INSERT INTO music_tag_file (tag_album_id, rel_path, verdict, reason, step, direction, step_boot, temp_name, recycle_id) SELECT a.id,"
		" 'Bo Sample/01.mp3', 'left', 'no_track', 'settled', 'forward', 'x', '.axis-partial-2000000000000000001', c.id FROM music_tag_album a, import_recycle c");
	reply = get_as(fx, fx->admin, stop);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "No file is touched.");
	assert_contains(reply.body, "You cannot undo what Fix tags wrote to the album after this.");
	assert_contains(reply.body, "Fix tags also keeps 1 original file (1\302\240MiB)");
	assert_contains(reply.body, "Axis keeps it without an end.");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "DELETE FROM music_tag_plan; DELETE FROM import_recycle");
	reply = get_as(fx, fx->admin, stop);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Stop following Bo Sample and remove its albums without files?");
	assert_contains(reply.body, "removes the 3 albums that the follow added and that have no file");
	assert_contains(reply.body, "No follow adds them again.");
	assert_contains(reply.body, "No file is touched.");
	assert_contains(reply.body, "<bdi>Copperfen Nights by Bo Sample</bdi>");
	assert_contains(reply.body, "<bdi>Tidewater Almanac by Bo Sample</bdi>");
	assert_contains(reply.body, "<bdi>Saltmere EP by Bo Sample</bdi>");
	assert_lacks(reply.body, "<bdi>Live at the Example Hall by Bo Sample</bdi>");
	assert_contains(reply.body, "1 albums stay because they have files (1) or a download that was sent or waits to "
		"be imported (0).");
	assert_contains(reply.body, "Axis removes these albums and no other.");
	assert_contains(reply.body, ">Stop following and remove albums</button>");
	listed = value_named(reply.body, "albums");
	g_assert_nonnull(listed);
	{
		/* In the order the follow added them: by their first release. */
		g_autofree gchar *expected = g_strdup_printf("%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT,
			album_of(fx, AXIS_TEST_MB_B3), copperfen, album_of(fx, AXIS_TEST_MB_B2));

		g_assert_cmpstr(listed, ==, expected);
	}
	assert_csp_clean(reply.body);
	save_page("follow-stop-remove.html", reply.body);
	axis_test_reply_clear(&reply);
	/* A post without the list is refused. */
	reply = post_as(fx, fx->admin, stop, post, "confirm=yes&remove=yes");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, stop, post, "confirm=yes&remove=yes&albums=1,x");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow"), ==, 1);

	/* While the page is open: Copperfen Nights gets a download, and the
	 * next read adds Orchard Lanterns, which MusicBrainz now lists with
	 * its date.  Three could go now, as three could then; not the same
	 * three. */
	g_free(sql);
	sql = g_strdup_printf("INSERT INTO music_grab (album_id, release_name, protocol, name_key) VALUES (%"
		G_GINT64_FORMAT ", 'Bo Sample - Copperfen Nights [FLAC]', 'usenet', 'bo sample copperfen nights flac')",
		copperfen);
	axis_test_db_exec(fx->t->db, sql);
	axis_test_db_exec(fx->t->db, "UPDATE meta_title SET release_date = '2024-09-13', year = 2024"
		" WHERE kind = 'album' AND provider_id = '" AXIS_TEST_MB_B7 "'");
	make_due(fx);
	run_refresh(fx, &report);
	g_assert_cmpuint(report.added, ==, 1);
	settle_releases(fx);

	form = g_strdup_printf("confirm=yes&remove=yes&albums=%s", listed);
	reply = post_as(fx, fx->admin, stop, post, form);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<h1>No longer followed</h1>");
	assert_contains(reply.body, "It removed 2 of the albums the confirmation listed. The 1 below were not removed, "
		"and stay in Music. No file was touched.");
	assert_contains(reply.body, "<bdi>Copperfen Nights by Bo Sample</bdi>");
	assert_contains(reply.body, ": a download of it is under way now, so it stays.");
	assert_lacks(reply.body, "Orchard Lanterns");
	assert_csp_clean(reply.body);
	save_page("follow-stopped-kept.html", reply.body);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow"), ==, 0);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B1), ==, copperfen);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B4), ==, filed);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B7), >, 0);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B2), ==, 0);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B3), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_file WHERE state = 'present'"), >=, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'removed' AND text LIKE"
		" 'Removed when the follow of Bo Sample ended%'"), ==, 2);
	/* Removed as a person removes them: refused. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow_skip WHERE how = 'removed' AND mbid IN ('"
		AXIS_TEST_MB_B2 "', '" AXIS_TEST_MB_B3 "')"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'unfollowed'"), ==, 1);
}

/*
 * Spec (music): Stop following and remove; Credited to two.  The albums
 * removed with the follow are refused for every artist credited on them:
 * Orchard Lanterns, removed with the follow of Bo Sample, is not added by
 * the follow of The Placeholders.  With nothing kept back the answer goes
 * back to the artist's page.
 */
static void
test_follow_stop_removes_refuses(Fixture *fx, gconstpointer data)
{
	AxisMusicRefreshReport report;
	g_autofree gchar *page = NULL;
	g_autofree gchar *post = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *listed = NULL;
	AxisTestReply reply;
	gint64 artist;
	gint64 other;

	switch_music(fx, TRUE);
	artist = open_bo_sample(fx);
	other = artist_of(fx, "a1000000-0000-4000-8000-000000000003");
	g_assert_cmpint(other, >, 0);
	follow_new(fx, artist, TYPES_DEFAULT);
	axis_test_db_exec(fx->t->db, "UPDATE music_follow SET since = '2020-01-01'");
	run_refresh(fx, &report);
	g_assert_cmpuint(report.added, ==, 2);
	settle_releases(fx);
	answer_placeholders(fx);
	follow_new(fx, other, TYPES_DEFAULT);
	axis_test_db_exec(fx->t->db, "UPDATE music_follow SET since = '2020-01-01'");
	page = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/stop-and-remove", artist);
	post = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/stop", artist);
	reply = get_as(fx, fx->admin, page);
	listed = value_named(reply.body, "albums");
	axis_test_reply_clear(&reply);
	g_assert_nonnull(listed);
	form = g_strdup_printf("confirm=yes&remove=yes&albums=%s", listed);
	reply = post_as(fx, fx->admin, page, post, form);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=unfollowed-removed");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B7), ==, 0);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B2), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow_skip WHERE how = 'removed'"
		" AND mbid = '" AXIS_TEST_MB_B7 "'"), ==, 2);
	make_due(fx);
	run_refresh(fx, &report);
	g_assert_cmpuint(report.read, ==, 1);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpint(album_of(fx, AXIS_TEST_MB_B7), ==, 0);
	axis_test_musicbrainz_answers_clear(fx->mb);
}

typedef struct
{
	gint64   artist;
	gboolean called;
} StopDuring;

/* Stop following while the follow's list is read. */
static void
stop_during_read(
	AxisMusic *music,
	gint64     follow_id,
	gpointer   data
){
	StopDuring *during = data;
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) kept = NULL;
	guint removed = 0;

	(void)follow_id;
	during->called = TRUE;
	g_assert_true(axis_music_follow_stop(music, during->artist, FALSE, NULL, "root", &removed, &kept, &error));
	g_assert_no_error(error);
}

/*
 * Spec (music): Stopped during a read.  A follow ended while its list is
 * being read adds nothing from it, and that read is not counted as one.
 */
static void
test_follow_stop_during_read(Fixture *fx, gconstpointer data)
{
	AxisMusicRefreshReport report;
	StopDuring during;
	gint64 artist;

	switch_music(fx, TRUE);
	artist = open_bo_sample(fx);
	follow_new(fx, artist, TYPES_DEFAULT);
	axis_test_db_exec(fx->t->db, "UPDATE music_follow SET since = '2000-01-01'");
	memset(&during, 0, sizeof(during));
	during.artist = artist;
	axis_music_set_follow_hook(fx->music, stop_during_read, &during);
	run_refresh(fx, &report);
	axis_music_set_follow_hook(fx->music, NULL, NULL);
	g_assert_true(during.called);
	g_assert_cmpuint(report.read, ==, 0);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpuint(report.failed, ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'unfollowed'"), ==, 1);
}

/* The stand-in answers the look-up of @mbid with the first Bo Sample: an
 * artist MusicBrainz merged into it. */
static void
answer_merged(
	Fixture     *fx,
	const gchar *mbid
){
	g_autofree gchar *text = NULL;
	g_autofree gchar *path = g_strdup_printf("/ws/2/artist/%s", mbid);

	g_assert_true(g_file_get_contents("tests/fixtures/musicbrainz/artist-a1.json", &text, NULL, NULL));
	axis_test_musicbrainz_answer(fx->mb, path, NULL, 200, text);
}

/*
 * Spec (music): Two artists that are one.  When MusicBrainz merged a stored
 * artist into another stored one, the row that goes takes its follow and
 * its refusals to the one kept, whether or not any credit names it: kept
 * not followed, the follow moves; kept followed, its follow stays and takes
 * the albums the other's added.
 */
static void
test_follow_artist_merge(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *sql = NULL;
	gint64 kept;
	gint64 first;
	gint64 second;
	gint64 found = 0;
	gint64 album;
	gint64 kept_follow;

	switch_music(fx, TRUE);
	kept = open_bo_sample(fx);
	first = made_up_artist(fx, MB_MERGED_1, "Bo Sample");
	follow_new(fx, first, TYPES_DEFAULT);
	sql = g_strdup_printf("INSERT INTO music_follow_skip (artist_id, mbid, name_key, album_group, first_year, how)"
		" VALUES (%" G_GINT64_FORMAT ", '" MB_LAMP_1 "', 'lamp harbour', 0, 2031, 'removed')", first);
	axis_test_db_exec(fx->t->db, sql);
	answer_merged(fx, MB_MERGED_1);
	g_assert_true(axis_meta_music_fetch_artist(fx->meta, MB_MERGED_1, TRUE, NULL, &found, &error));
	g_assert_no_error(error);
	g_assert_cmpint(found, ==, kept);
	g_assert_cmpint(artist_of(fx, MB_MERGED_1), ==, 0);
	/* The follow is the kept artist's now, and so is the refusal. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow"), ==, 1);
	kept_follow = follow_of(fx, kept);
	g_assert_cmpint(kept_follow, >, 0);
	g_free(sql);
	sql = g_strdup_printf("SELECT count(*) FROM music_follow_skip WHERE artist_id = %" G_GINT64_FORMAT
		" AND mbid = '" MB_LAMP_1 "'", kept);
	g_assert_cmpint(query_int(fx, sql), ==, 1);

	/* Another merged into it, also followed, with an album its follow
	 * added: the kept follow stays and takes the album. */
	second = made_up_artist(fx, MB_MERGED_2, "Bo Sample");
	follow_new(fx, second, TYPES_DEFAULT);
	{
		AxisMusicAdd add;

		memset(&add, 0, sizeof(add));
		add.title_id = title_of(fx, AXIS_TEST_MB_B1);
		g_assert_true(axis_music_add(fx->music, &add, "root", &album, &error));
		g_assert_no_error(error);
	}
	g_free(sql);
	sql = g_strdup_printf("UPDATE music_album SET added_how = 'follow', follow_id = %" G_GINT64_FORMAT
		" WHERE id = %" G_GINT64_FORMAT, follow_of(fx, second), album);
	axis_test_db_exec(fx->t->db, sql);
	answer_merged(fx, MB_MERGED_2);
	g_assert_true(axis_meta_music_fetch_artist(fx->meta, MB_MERGED_2, TRUE, NULL, &found, &error));
	g_assert_no_error(error);
	g_assert_cmpint(found, ==, kept);
	g_assert_cmpint(artist_of(fx, MB_MERGED_2), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow"), ==, 1);
	g_assert_cmpint(follow_of(fx, kept), ==, kept_follow);
	g_free(sql);
	sql = g_strdup_printf("SELECT follow_id FROM music_album WHERE id = %" G_GINT64_FORMAT, album);
	g_assert_cmpint(query_int(fx, sql), ==, kept_follow);
	g_free(sql);
	sql = g_strdup_printf("SELECT array_to_string(former_mbids, ',') FROM meta_music_artist WHERE id = %"
		G_GINT64_FORMAT, kept);
	{
		g_autofree gchar *formers = axis_test_db_query(fx->t->db, sql);

		assert_contains(formers, MB_MERGED_1);
		assert_contains(formers, MB_MERGED_2);
	}
	axis_test_musicbrainz_answers_clear(fx->mb);
	settle_releases(fx);
}

/* Following is an administrator's: a viewer's page has neither Follow nor
 * the forms, and the forms refuse the viewer. */
static void
test_follow_viewer(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *form = NULL;
	g_autofree gchar *page = NULL;
	AxisTestReply reply;
	gint64 artist;

	switch_music(fx, TRUE);
	artist = open_bo_sample(fx);
	page = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT, artist);
	form = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/follow", artist);
	reply = get_as(fx, fx->viewer, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "Follow this artist");
	assert_no_action(reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, page, form, TYPES_DEFAULT);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_follow"), ==, 0);
}

/* ── The player (stage 2, tasks 4.10 to 4.13) ──────────────────── */

/* The ids of the tracks of the reference release of the album of @title,
 * in order. */
static GArray *
tracks_of(
	Fixture *fx,
	gint64   title
){
	g_autofree gchar *sql = g_strdup_printf("SELECT t.id FROM meta_music_track t JOIN meta_music_group mg"
		" ON mg.reference_release_id = t.release_id AND mg.title_id = %" G_GINT64_FORMAT
		" ORDER BY t.medium, t.position", title);
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisDbResult) result = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(fx->t->pool, &error);
	GArray *ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	guint i;

	g_assert_nonnull(conn);
	g_assert_true(axis_db_conn_exec(conn, sql, 0, NULL, &result, &error));
	axis_db_pool_release(fx->t->pool, conn);
	for (i = 0; i < (guint)axis_db_result_get_n_rows(result); i++) {
		gint64 id = 0;

		axis_db_result_get_int64(result, i, 0, &id);
		g_array_append_val(ids, id);
	}
	return ids;
}

/* A song of the album: the file @name (with @bytes in it) in the album's
 * folder of a Music folder, scanned, and filed under @track as @format
 * with @codec.  The library file's id. */
static gint64
file_song(
	Fixture     *fx,
	gint64       root,
	gint64       album,
	gint64       track,
	const gchar *name,
	const gchar *bytes,
	const gchar *format,
	const gchar *codec
){
	g_autofree gchar *path = g_build_filename(fx->disk, "music", name, NULL);
	g_autofree gchar *sql = NULL;
	gint64 file;

	g_assert_true(g_file_set_contents(path, bytes, -1, NULL));
	axis_scan_result_free(axis_test_library_scan_expect(fx->t, root, AXIS_SCAN_COMPLETE, AXIS_SCAN_REASON_NONE));
	file = axis_test_library_n(fx->t, "SELECT id FROM library_file WHERE root_id = %" G_GINT64_FORMAT
		" AND rel_path = '%s'", root, name);
	g_assert_cmpint(file, >, 0);
	sql = g_strdup_printf("INSERT INTO music_file (album_id, file_id, track_id, format, codec) VALUES (%"
		G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", '%s', '%s')", album, file, track, format, codec);
	axis_test_db_exec(fx->t->db, sql);
	return file;
}

#define SONG_BYTES "fLaC made-up bytes of a song that no player has to decode, long enough to ask a range of"

/* The number of times @needle is in @haystack. */
static guint
count_of(
	const gchar *haystack,
	const gchar *needle
){
	guint n = 0;
	const gchar *at = haystack;

	while ((at = strstr(at, needle)) != NULL) {
		n++;
		at += strlen(needle);
	}
	return n;
}

/*
 * Spec (music): Play an album.  The page of an album that has three of its
 * songs gives each its own player: preload none, one source of the file's
 * play address and its type; a song without a file says it is not in the
 * library.  A player asks for the next song's player when it ends, which
 * the route answers with autoplay; the address plays with byte ranges.
 */
static void
test_player_play(Fixture *fx, gconstpointer data)
{
	g_autoptr(GArray) tracks = NULL;
	g_autofree gchar *first_src = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *next = NULL;
	AxisTestReply reply;
	gint64 album;
	gint64 root;
	gint64 one;
	gint64 two;
	gint64 three;

	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	tracks = tracks_of(fx, title_of(fx, AXIS_TEST_MB_B1));
	g_assert_cmpuint(tracks->len, >=, 6);
	root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "music", AXIS_MEDIA_MUSIC);
	one = file_song(fx, root, album, g_array_index(tracks, gint64, 0), "01 - One.flac", SONG_BYTES, "FLAC", "flac");
	two = file_song(fx, root, album, g_array_index(tracks, gint64, 1), "02 - Two.mp3", SONG_BYTES, "MP3", "mp3");
	three = file_song(fx, root, album, g_array_index(tracks, gint64, 4), "05 - Three.ogg", SONG_BYTES, "Vorbis",
		"vorbis");

	reply = album_page(fx, fx->admin, album);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpuint(count_of(reply.body, "<audio "), ==, 3);
	g_assert_cmpuint(count_of(reply.body, "preload=\"none\""), ==, 3);
	g_assert_cmpuint(count_of(reply.body, "controls"), >=, 3);
	assert_lacks(reply.body, "autoplay");
	first_src = g_strdup_printf("<source src=\"/library/file/%" G_GINT64_FORMAT "/play\" type=\"audio/flac\" />", one);
	assert_contains(reply.body, first_src);
	{
		g_autofree gchar *mp3 = g_strdup_printf("<source src=\"/library/file/%" G_GINT64_FORMAT
			"/play\" type=\"audio/mpeg\" />", two);
		g_autofree gchar *ogg = g_strdup_printf("<source src=\"/library/file/%" G_GINT64_FORMAT
			"/play\" type=\"audio/ogg; codecs=vorbis\" />", three);

		assert_contains(reply.body, mp3);
		assert_contains(reply.body, ogg);
	}
	assert_contains(reply.body, "Not in the library");
	/* Each player but the last asks for the next one's player. */
	next = g_strdup_printf("hx-get=\"/music/albums/%" G_GINT64_FORMAT "/songs/%" G_GINT64_FORMAT "/player\"", album,
		g_array_index(tracks, gint64, 1));
	assert_contains(reply.body, next);
	g_assert_cmpuint(count_of(reply.body, "hx-trigger=\"ended\""), ==, 2);
	/* Play in another player: a button that posts, with the token. */
	assert_contains(reply.body, "Play in another player");
	assert_contains(reply.body, "/play-list\"");
	assert_csp_clean(reply.body);
	save_page("album-player.html", reply.body);
	axis_test_reply_clear(&reply);

	/* The next player: a part, with autoplay and the way to the next. */
	path = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/songs/%" G_GINT64_FORMAT "/player", album,
		g_array_index(tracks, gint64, 1));
	reply = get_part(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<audio ");
	assert_contains(reply.body, "autoplay");
	assert_contains(reply.body, "preload=\"none\"");
	{
		g_autofree gchar *id = g_strdup_printf("id=\"player-%" G_GINT64_FORMAT "\"", g_array_index(tracks, gint64, 1));
		g_autofree gchar *after = g_strdup_printf("hx-get=\"/music/albums/%" G_GINT64_FORMAT "/songs/%" G_GINT64_FORMAT
			"/player\"", album, g_array_index(tracks, gint64, 4));

		assert_contains(reply.body, id);
		assert_contains(reply.body, after);
	}
	assert_lacks(reply.body, "<html");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	/* The last one has none after it; one without a file, or another
	 * album's, is not found. */
	g_free(path);
	path = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/songs/%" G_GINT64_FORMAT "/player", album,
		g_array_index(tracks, gint64, 4));
	reply = get_part(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "hx-get");
	axis_test_reply_clear(&reply);
	g_free(path);
	path = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/songs/%" G_GINT64_FORMAT "/player", album,
		g_array_index(tracks, gint64, 2));
	reply = get_part(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);

	/* What the player points at is the preview's file handler: the bytes,
	 * and a range of them. */
	{
		g_autofree gchar *play = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/play", one);
		static const gchar *const range[] = { "Range", "bytes=5-9", NULL };

		reply = get_as(fx, fx->admin, play);
		g_assert_cmpuint(reply.status, ==, 200);
		g_assert_cmpstr(reply.body, ==, SONG_BYTES);
		g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Type"), ==, "audio/flac");
		g_assert_cmpstr(axis_test_reply_header(&reply, "Accept-Ranges"), ==, "bytes");
		axis_test_reply_clear(&reply);
		reply = axis_test_web_request(fx->session, fx->port, "GET", play, fx->admin, range, NULL);
		g_assert_cmpuint(reply.status, ==, 206);
		g_assert_cmpuint(reply.length, ==, 5);
		axis_test_reply_clear(&reply);
		/* A21: several ranges get the whole file with 200, as the handler
		 * says; no browser is believed to ask for them. */
		{
			static const gchar *const several[] = { "Range", "bytes=0-1,4-5", NULL };

			reply = axis_test_web_request(fx->session, fx->port, "GET", play, fx->admin, several, NULL);
			g_assert_cmpuint(reply.status, ==, 200);
			g_assert_cmpstr(reply.body, ==, SONG_BYTES);
			axis_test_reply_clear(&reply);
		}
	}
}

/*
 * Spec (music): A format most browsers cannot play.  A song of APE or
 * WavPack says so on its row and offers its play link, with no player; an
 * ALAC song says that only Safari plays it, and has its player.
 */
static void
test_player_unplayable(Fixture *fx, gconstpointer data)
{
	g_autoptr(GArray) tracks = NULL;
	g_autofree gchar *link = NULL;
	AxisTestReply reply;
	gint64 album;
	gint64 root;
	gint64 ape;
	gint64 wavpack;
	gint64 alac;
	gint64 flac;

	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	tracks = tracks_of(fx, title_of(fx, AXIS_TEST_MB_B1));
	g_assert_cmpuint(tracks->len, >=, 4);
	root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "music", AXIS_MEDIA_MUSIC);
	ape = file_song(fx, root, album, g_array_index(tracks, gint64, 0), "01 - One.ape", SONG_BYTES, "other", "ape");
	wavpack = file_song(fx, root, album, g_array_index(tracks, gint64, 1), "02 - Two.wv", SONG_BYTES, "other",
		"wavpack");
	alac = file_song(fx, root, album, g_array_index(tracks, gint64, 2), "03 - Three.m4a", SONG_BYTES, "lossless",
		"alac");
	flac = file_song(fx, root, album, g_array_index(tracks, gint64, 3), "04 - Four.flac", SONG_BYTES, "FLAC", "flac");

	reply = album_page(fx, fx->admin, album);
	g_assert_cmpuint(reply.status, ==, 200);
	/* The ALAC and FLAC songs have players; the APE and WavPack ones do not. */
	g_assert_cmpuint(count_of(reply.body, "<audio "), ==, 2);
	assert_contains(reply.body, "Browsers cannot play this kind of sound (APE).");
	assert_contains(reply.body, "Browsers cannot play this kind of sound (WAVPACK).");
	assert_contains(reply.body, "Safari can");
	link = g_strdup_printf("action=\"/library/file/%" G_GINT64_FORMAT "/play-link\"", ape);
	assert_contains(reply.body, link);
	g_clear_pointer(&link, g_free);
	link = g_strdup_printf("action=\"/library/file/%" G_GINT64_FORMAT "/play-link\"", wavpack);
	assert_contains(reply.body, link);
	g_clear_pointer(&link, g_free);
	link = g_strdup_printf("action=\"/library/file/%" G_GINT64_FORMAT "/play-link\"", alac);
	assert_contains(reply.body, link);
	g_clear_pointer(&link, g_free);
	link = g_strdup_printf("src=\"/library/file/%" G_GINT64_FORMAT "/play\"", ape);
	assert_lacks(reply.body, link);
	g_clear_pointer(&link, g_free);
	link = g_strdup_printf("src=\"/library/file/%" G_GINT64_FORMAT "/play\"", flac);
	assert_contains(reply.body, link);
	g_clear_pointer(&link, g_free);
	assert_contains(reply.body, "Make a link for a media player");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);

	/* The song that follows an unplayable one is the one the previous
	 * player asks for: a song that plays, never the APE file. */
	{
		g_autofree gchar *path = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/songs/%" G_GINT64_FORMAT "/player",
			album, g_array_index(tracks, gint64, 0));

		reply = get_part(fx, fx->admin, path);
		g_assert_cmpuint(reply.status, ==, 404);
		axis_test_reply_clear(&reply);
	}
}

/*
 * Spec (music): Play in another player.  A form's POST answers an .m3u
 * list of the album's songs that have a file, in the order of the album,
 * each address a link that plays without a session and ends after 4 hours;
 * the list is not kept by a cache.
 */
static void
test_player_m3u(Fixture *fx, gconstpointer data)
{
	g_autoptr(GArray) tracks = NULL;
	g_autoptr(GRegex) address = NULL;
	g_autoptr(GMatchInfo) found = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *page = NULL;
	AxisTestReply reply;
	gint64 album;
	gint64 root;
	const gchar *disposition;
	gchar *link;

	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	tracks = tracks_of(fx, title_of(fx, AXIS_TEST_MB_B1));
	root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "music", AXIS_MEDIA_MUSIC);
	(void)file_song(fx, root, album, g_array_index(tracks, gint64, 3), "04 - Four.flac", SONG_BYTES, "FLAC", "flac");
	(void)file_song(fx, root, album, g_array_index(tracks, gint64, 1), "02 - Two.mp3", SONG_BYTES, "MP3", "mp3");
	(void)file_song(fx, root, album, g_array_index(tracks, gint64, 2), "03 - Three.ape", SONG_BYTES, "other", "ape");
	page = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT, album);
	path = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/play-list", album);

	reply = post_as(fx, fx->admin, page, path, "");
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_true(g_str_has_prefix(axis_test_reply_header(&reply, "Content-Type"), "audio/x-mpegurl"));
	disposition = axis_test_reply_header(&reply, "Content-Disposition");
	g_assert_nonnull(disposition);
	assert_contains(disposition, "attachment");
	assert_contains(disposition, ".m3u");
	assert_contains(axis_test_reply_header(&reply, "Cache-Control"), "no-store");
	g_assert_true(g_str_has_prefix(reply.body, "#EXTM3U\n"));
	/* Three songs, in the album's order (two, three, four), each with a line
	 * of its own and an address that is a link. */
	g_assert_cmpuint(count_of(reply.body, "#EXTINF:"), ==, 3);
	g_assert_cmpuint(count_of(reply.body, "http://127.0.0.1:"), ==, 3);
	address = g_regex_new("^(http://127\\.0\\.0\\.1:\\d+/play/file/[^\\s]+)$", G_REGEX_MULTILINE, 0, NULL);
	g_assert_true(g_regex_match(address, reply.body, 0, &found));
	link = g_match_info_fetch(found, 1);
	g_assert_nonnull(link);
	assert_lacks(reply.body, "\r");
	axis_test_reply_clear(&reply);

	/* The link plays with no session, and ends as a file's link does. */
	{
		const gchar *local = strstr(link, "/play/file/");

		reply = get_as(fx, NULL, local);
		g_assert_cmpuint(reply.status, ==, 200);
		g_assert_cmpstr(reply.body, ==, SONG_BYTES);
		axis_test_reply_clear(&reply);
		axis_web_preview_set_time_offset(fx->preview, AXIS_WEB_PREVIEW_LINK_S + 60);
		reply = get_as(fx, NULL, local);
		g_assert_cmpuint(reply.status, ==, 410);
		axis_test_reply_clear(&reply);
		axis_web_preview_set_time_offset(fx->preview, 0);
	}
	g_clear_pointer(&link, g_free);

	/* An album with no song in the library has no list. */
	{
		g_autofree gchar *empty = g_strdup_printf("DELETE FROM music_file WHERE album_id = %" G_GINT64_FORMAT, album);

		axis_test_db_exec(fx->t->db, empty);
	}
	reply = post_as(fx, fx->admin, page, path, "");
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): Not an administrator.  A viewer's page of the album says
 * which songs are in the library and has no player, no list and no link;
 * the routes of the players refuse the viewer.
 */
static void
test_player_not_admin(Fixture *fx, gconstpointer data)
{
	g_autoptr(GArray) tracks = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *list = NULL;
	AxisTestReply reply;
	gint64 album;
	gint64 root;

	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	tracks = tracks_of(fx, title_of(fx, AXIS_TEST_MB_B1));
	root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "music", AXIS_MEDIA_MUSIC);
	(void)file_song(fx, root, album, g_array_index(tracks, gint64, 0), "01 - One.flac", SONG_BYTES, "FLAC", "flac");

	reply = album_page(fx, fx->viewer, album);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "In the library");
	assert_contains(reply.body, "Not in the library");
	assert_lacks(reply.body, "<audio");
	assert_lacks(reply.body, "Play in another player");
	assert_lacks(reply.body, "/play-link");
	assert_lacks(reply.body, "/library/file/");
	axis_test_reply_clear(&reply);

	path = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/songs/%" G_GINT64_FORMAT "/player", album,
		g_array_index(tracks, gint64, 0));
	reply = get_part(fx, fx->viewer, path);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	list = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/play-list", album);
	reply = post_as(fx, fx->viewer, "/music", list, "");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	/* Without a session at all, nothing is played. */
	reply = get_as(fx, NULL, path);
	g_assert_cmpuint(reply.status, !=, 200);
	axis_test_reply_clear(&reply);
}


/* The first value of @format's query, or %NULL. */
static gchar *
q_text(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static gchar *
q_text(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	va_list args;

	va_start(args, format);
	sql = g_strdup_vprintf(format, args);
	va_end(args);
	return axis_test_db_query(fx->t->db, sql);
}

/*
 * Stage 4's second part, task 6.7: the Import folder page under Music.
 * Without an import folder it says how to make one.  With one, its
 * choices (the Music folder an album it adds is filed into, the profile,
 * whether it adds albums, whether it cleans up) are saved by an
 * administrator only; what waits shows its question and the answers it
 * offers, all buttons, Leave it there last; one notice for each name that
 * waits, naming it and linking to its row, and one that counts them above
 * five.  A viewer sees no page.
 */
static void
test_import_folder_page(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *inbox = g_build_filename(fx->disk, "inbox", NULL);
	g_autofree gchar *asked = NULL;
	g_autofree gchar *loose = NULL;
	g_autofree gchar *two = NULL;
	g_autofree gchar *anchor = NULL;
	g_autofree gchar *action = NULL;
	g_autofree gchar *choices = NULL;
	g_autofree gchar *form = NULL;
	AxisTestReply reply;
	gint64 music;
	gint64 root = 0;
	gint64 title;
	guint i;

	(void)data;
	switch_music(fx, TRUE);
	reply = get_as(fx, fx->admin, "/music/import-folder");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Music has no import folder yet.");
	assert_contains(reply.body, "href=\"/storage/roots\"");
	axis_test_reply_clear(&reply);

	music = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "music", AXIS_MEDIA_MUSIC);
	g_assert_cmpint(g_mkdir_with_parents(inbox, 0755), ==, 0);
	g_assert_true(axis_storage_add_root_mode(fx->t->storage, fx->volume_id, "inbox", AXIS_MEDIA_MUSIC, "Music inbox",
		AXIS_ROOT_MODE_IMPORT, &root, &error));
	g_assert_no_error(error);
	title = find_copperfen(fx);
	asked = q_text(fx, "INSERT INTO music_drop (root_id, name, is_folder, signature, state, code, reason, files, songs,"
		" size, candidates, waiting_since) VALUES (%" G_GINT64_FORMAT ", 'Bo Sample - Copperfen', true, '%064d',"
		" 'waiting', 'asked', 'Axis is not sure which album this is. The files fit 2 albums.', 12, 12, 1000, '{%"
		G_GINT64_FORMAT "}', now()) RETURNING id", root, 0, title);
	loose = q_text(fx, "INSERT INTO music_drop (root_id, name, is_folder, signature, state, code, reason, files, songs,"
		" size, waiting_since) VALUES (%" G_GINT64_FORMAT ", 'readme.txt', false, '%064d', 'waiting', 'not_music',"
		" 'This file is not an audio file that Axis files.', 1, 0, 10, now()) RETURNING id", root, 1);
	g_free(q_text(fx, "INSERT INTO music_drop (root_id, name, is_folder, signature, files, songs, size) VALUES (%"
		G_GINT64_FORMAT ", 'Still coming', true, '%064d', 3, 3, 30) RETURNING id", root, 2));
	g_assert_nonnull(asked);
	g_assert_nonnull(loose);
	/* (Of two albums Axis cannot tell apart, neither is drawn as the
	 * answer; and one whose import waits for its turn.) */
	two = q_text(fx, "INSERT INTO music_drop (root_id, name, is_folder, signature, state, code, reason, files, songs,"
		" size, candidates, waiting_since) VALUES (%" G_GINT64_FORMAT ", 'Bo Sample - Two', true, '%064d',"
		" 'waiting', 'asked', 'Axis is not sure which album this is. The files fit 2 albums of that title.', 12, 12,"
		" 1000, '{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}', now()) RETURNING id", root, 3, title,
		title_of(fx, AXIS_TEST_MB_B8));
	g_assert_nonnull(two);
	{
		g_autofree gchar *import = q_text(fx, "INSERT INTO import (module, owner_id, title_label, source_path, state,"
			" kind) VALUES ('music', 1, 'Copperfen Nights', 'Queued', 'waiting', 'folder') RETURNING id");

		g_assert_nonnull(import);
		g_free(q_text(fx, "INSERT INTO music_drop (root_id, name, is_folder, signature, state, import_id, files, songs,"
			" size) VALUES (%" G_GINT64_FORMAT ", 'Queued', true, '%064d', 'importing', %s, 2, 2, 20) RETURNING id",
			root, 4, import));
	}

	reply = get_as(fx, fx->admin, "/music/import-folder");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Music inbox");
	assert_contains(reply.body, "Choose a Music folder for new albums.");
	assert_contains(reply.body, ">Music folder for new albums<");
	assert_contains(reply.body, ">Format profile for new albums<");
	assert_contains(reply.body, "When this is off, an album that Axis recognizes but does not have waits here until "
		"you select Add the album and file it. When it is on, Axis adds the album to Music with Get this album off");
	assert_contains(reply.body, "Add albums that are not in Axis yet");
	assert_contains(reply.body, "Clean up after filing");
	/* Task 6.7: the tagging switch, with what it does, off by default. */
	{
		g_autofree gchar *box = g_strdup_printf("id=\"folder-%" G_GINT64_FORMAT "-tags\"", root);
		const gchar *at = strstr(reply.body, box);
		const gchar *end = at != NULL ? strchr(at, '>') : NULL;
		g_autofree gchar *input = end != NULL ? g_strndup(at, (gsize)(end - at)) : NULL;

		assert_contains(reply.body, ">Tag what this folder brings in<");
		assert_contains(reply.body, "Axis writes the album&#39;s facts from MusicBrainz into the tags of each file it "
			"files from this folder. Off: the files&#39; tags stay as they are.");
		g_assert_nonnull(input);
		assert_contains(input, "name=\"tags\"");
		assert_lacks(input, "checked");
	}
	assert_contains(reply.body, "Save the choices");
	assert_contains(reply.body, "Bo Sample - Copperfen");
	assert_contains(reply.body, "It is Copperfen Nights");
	assert_contains(reply.body, "Leave it there");
	assert_contains(reply.body, "Look again");
	assert_contains(reply.body, "Settling. Axis takes this folder once it stops changing.");
	assert_contains(reply.body, "This folder holds 3 files, 3 of them audio, ");
	assert_contains(reply.body, "Waits to be filed. Its import waits for its turn, or for the disk, and then Axis "
		"files these files.");
	assert_contains(reply.body, ">What is in this import folder<");
	anchor = g_strdup_printf("id=\"drop-%s\"", asked);
	assert_contains(reply.body, anchor);
	/* One candidate: its button filled; two: both outlined. */
	{
		g_autofree gchar *two_anchor = g_strdup_printf("id=\"drop-%s\"", two);
		const gchar *one_card = strstr(reply.body, anchor);
		const gchar *two_card = strstr(reply.body, two_anchor);
		const gchar *one_end;
		const gchar *two_end;
		g_autofree gchar *one_part = NULL;
		g_autofree gchar *two_part = NULL;

		g_assert_nonnull(one_card);
		g_assert_nonnull(two_card);
		one_end = strstr(one_card + 1, "id=\"drop-");
		two_end = strstr(two_card + 1, "id=\"drop-");
		one_part = one_end != NULL ? g_strndup(one_card, (gsize)(one_end - one_card)) : g_strdup(one_card);
		two_part = two_end != NULL ? g_strndup(two_card, (gsize)(two_end - two_card)) : g_strdup(two_card);
		assert_contains(one_part, "It is Copperfen Nights");
		assert_contains(one_part, "button-primary");
		assert_contains(two_part, "It is Copperfen Nights (Remixes)");
		assert_lacks(two_part, "button-primary");
	}
	assert_lacks(reply.body, "onitor");
	assert_csp_clean(reply.body);
	save_page("import-folder.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/music/import-folder");
	g_assert_cmpuint(reply.status, !=, 200);
	axis_test_reply_clear(&reply);

	/* Its notices: one for each name that waits, linking to its row. */
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<bdi>Bo Sample - Copperfen</bdi><span> in the import folder Music inbox waits for "
		"you. Axis has not filed it.");
	assert_contains(reply.body, "<bdi>readme.txt</bdi><span> in the import folder Music inbox waits for you");
	g_free(anchor);
	anchor = g_strdup_printf("href=\"/music/import-folder#drop-%s\"", asked);
	assert_contains(reply.body, anchor);
	assert_lacks(reply.body, "Still coming");
	axis_test_reply_clear(&reply);

	/* Six: one notice that counts them. */
	for (i = 1; i <= 3; i++)
		g_free(q_text(fx, "INSERT INTO music_drop (root_id, name, is_folder, signature, state, code, reason,"
			" waiting_since) VALUES (%" G_GINT64_FORMAT ", 'Other %u', true, '%064u', 'waiting', 'not_music', 'No"
			" audio file.', now()) RETURNING id", root, i, i + 10));
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "6 folders and files put into an import folder of Music wait for you. Axis has not "
		"filed them, and the Import folder page says why for each.");
	assert_contains(reply.body, "href=\"/music/import-folder\"");
	assert_lacks(reply.body, anchor);
	axis_test_reply_clear(&reply);

	/* The choices: an administrator's, and only a Music folder Axis keeps
	 * as the destination. */
	choices = g_strdup_printf("/music/import-folder/%" G_GINT64_FORMAT "/choices", root);
	form = g_strdup_printf("dest=%" G_GINT64_FORMAT "&profile=0&add_albums=on", root);
	reply = post_as(fx, fx->admin, "/music/import-folder", choices, form);
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	g_free(form);
	form = g_strdup_printf("dest=%" G_GINT64_FORMAT "&profile=0&add_albums=on", music);
	reply = post_as(fx, fx->viewer, "/music/import-folder", choices, form);
	g_assert_cmpuint(reply.status, !=, 303);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/import-folder", choices, form);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=saved");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_import_folder WHERE add_albums AND NOT cleanup"
		" AND NOT tags AND dest_root_id IS NOT NULL"), ==, 1);
	/* The tagging switch ticked: stored, and shown ticked. */
	g_free(form);
	form = g_strdup_printf("dest=%" G_GINT64_FORMAT "&profile=0&add_albums=on&tags=on", music);
	reply = post_as(fx, fx->admin, "/music/import-folder", choices, form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_import_folder WHERE tags AND NOT cleanup"), ==, 1);
	reply = get_as(fx, fx->admin, "/music/import-folder");
	g_assert_cmpuint(reply.status, ==, 200);
	{
		g_autofree gchar *box = g_strdup_printf("id=\"folder-%" G_GINT64_FORMAT "-tags\"", root);
		const gchar *at = strstr(reply.body, box);
		const gchar *end = at != NULL ? strchr(at, '>') : NULL;
		g_autofree gchar *input = end != NULL ? g_strndup(at, (gsize)(end - at)) : NULL;

		g_assert_nonnull(input);
		assert_contains(input, "checked");
	}
	axis_test_reply_clear(&reply);
	/* Off again: a form without it clears it. */
	g_free(form);
	form = g_strdup_printf("dest=%" G_GINT64_FORMAT "&profile=0&add_albums=on", music);
	reply = post_as(fx, fx->admin, "/music/import-folder", choices, form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_import_folder WHERE tags"), ==, 0);

	/* The Kind of folder card of each Music folder's page: what the folder
	 * is, the way to the Import folder page, and the form for an
	 * administrator only; the Music folder an import folder files into
	 * cannot become an import folder. */
	{
		g_autofree gchar *page = g_strdup_printf("/storage/roots/%" G_GINT64_FORMAT, root);
		g_autofree gchar *href = g_strdup_printf("href=\"/music/import-folder#folder-%" G_GINT64_FORMAT "\"", root);
		g_autofree gchar *music_page = g_strdup_printf("/storage/roots/%" G_GINT64_FORMAT, music);
		g_autofree gchar *music_kind = g_strdup_printf("%s/kind", music_page);
		g_autofree gchar *mode = NULL;

		reply = get_as(fx, fx->admin, page);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, ">Kind of folder<");
		assert_contains(reply.body, "This is an import folder: Axis takes each album folder put here once it stops "
			"changing, checks its songs as it checks a download, recognizes its album, and moves the songs into the "
			"album&#39;s Music folder.");
		assert_contains(reply.body, href);
		assert_contains(reply.body, "Save the kind of folder");
		assert_csp_clean(reply.body);
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->viewer, page);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "This is an import folder: Axis takes each album folder put here");
		assert_lacks(reply.body, "Save the kind of folder");
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->admin, music_page);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "Axis keeps the music it imports in this folder, and recognizes the albums you put "
			"into it.");
		assert_contains(reply.body, "Save the kind of folder");
		axis_test_reply_clear(&reply);
		reply = post_as(fx, fx->admin, music_page, music_kind, "mode=import");
		g_assert_cmpuint(reply.status, ==, 400);
		assert_contains(reply.body, "1 import folder files its music into this folder, and an import folder files into "
			"a folder Axis keeps itself.");
		axis_test_reply_clear(&reply);
		mode = q_text(fx, "SELECT mode FROM library_root WHERE id = %" G_GINT64_FORMAT, music);
		g_assert_cmpstr(mode, ==, "keep");
	}

	/* An answer that is not one of its own is refused; Leave it there. */
	action = g_strdup_printf("/music/import-folder/drops/%s", asked);
	reply = post_as(fx, fx->admin, "/music/import-folder", action, "act=answer&title=999999");
	g_assert_cmpuint(reply.status, !=, 303);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/import-folder", action, "act=nothing");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	g_free(action);
	action = g_strdup_printf("/music/import-folder/drops/%s", loose);
	reply = post_as(fx, fx->admin, "/music/import-folder", action, "act=leave");
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=left");
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *state = q_text(fx, "SELECT state FROM music_drop WHERE id = %s", loose);

		g_assert_cmpstr(state, ==, "left");
	}
}

/* What the import's hook does at the record of the @at'th file moved into
 * the recycle folder (on the page's worker), and what it saw. */
typedef struct
{
	Fixture *fx;
	gint     seen;		/* (atomic) the records tried */
	gint     at;
	gchar   *replace;	/* (nullable) a path whose file becomes another one */
	gboolean lose;		/* the connection of the action's transaction is ended */
	gint     on;		/* (atomic) the albums whose switch is on, as committed when the first file had moved */
} MoveHook;

static AxisImportHookVerdict
move_hook(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	MoveHook *hook = data;
	gint seen;

	(void)import_id;
	(void)file_id;
	if (g_strcmp0(step, "duplicate_moved") != 0)
		return AXIS_IMPORT_HOOK_GO;
	seen = g_atomic_int_add(&hook->seen, 1) + 1;
	if (seen == 1) {
		g_autoptr(AxisDbResult) row = NULL;
		gint64 on = -1;

		g_assert_true(axis_db_pool_exec(hook->fx->t->pool, "SELECT count(*) FROM music_album WHERE get_missing", 0,
			NULL, &row, NULL));
		axis_db_result_get_int64(row, 0, 0, &on);
		g_atomic_int_set(&hook->on, (gint)on);
	}
	if (seen != hook->at)
		return AXIS_IMPORT_HOOK_GO;
	if (hook->replace != NULL)
		g_assert_true(g_file_set_contents(hook->replace, "another flac", -1, NULL));
	if (hook->lose)
		g_assert_true(axis_db_pool_exec(hook->fx->t->pool, "SELECT pg_terminate_backend(pid) FROM pg_stat_activity"
			" WHERE datname = current_database() AND state = 'idle in transaction'", 0, NULL, NULL, NULL));
	return AXIS_IMPORT_HOOK_GO;
}

/* Copperfen Nights with two copies in the library, as recognition records
 * them: its own in "A Folder" (songs 1 to 3 linked, and a fourth file of no
 * track; the unit *@own), and a second one in "B Folder" (songs 1 and 2, and
 * a third file of no track; the unit *@second).  Only its own holds the song
 * *@third. */
static gint64
album_with_copies(
	Fixture  *fx,
	gchar   **own,
	gchar   **second,
	gchar   **third
){
	g_autoptr(GError) error = NULL;
	g_autoptr(GArray) tracks = NULL;
	AxisScanResult *scan;
	gint64 album;
	gint64 root;
	guint i;

	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	tracks = tracks_of(fx, title_of(fx, AXIS_TEST_MB_B1));
	g_assert_cmpuint(tracks->len, >=, 3);
	root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "music", AXIS_MEDIA_MUSIC);
	for (i = 1; i <= 4; i++) {
		g_autofree gchar *a = g_strdup_printf("%s/music/A Folder/Copperfen Nights/%02u - Song.flac", fx->disk, i);
		g_autofree gchar *b = g_strdup_printf("%s/music/B Folder/Copperfen Nights/%02u - Song.flac", fx->disk, i);
		g_autofree gchar *dir = g_path_get_dirname(a);
		g_autofree gchar *dir_b = g_path_get_dirname(b);

		g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
		g_assert_cmpint(g_mkdir_with_parents(dir_b, 0755), ==, 0);
		g_assert_true(g_file_set_contents(a, "flac", -1, &error));
		if (i <= 3)
			g_assert_true(g_file_set_contents(b, "flac flac", -1, &error));
	}
	scan = axis_test_library_scan(fx->t, root);
	axis_scan_result_free(scan);
	g_free(q_text(fx, "UPDATE music_album SET root_id = %" G_GINT64_FORMAT ", folder = 'A Folder/Copperfen Nights'"
		" WHERE id = %" G_GINT64_FORMAT " RETURNING id", root, album));
	/* The own copy: songs 1 to 3 linked, and a fourth file matched to no
	 * track. */
	for (i = 1; i <= 3; i++)
		g_free(q_text(fx, "INSERT INTO music_file (album_id, track_id, recording_id, file_id, format, codec) SELECT %"
			G_GINT64_FORMAT ", t.id, t.recording_id, lf.id, 'FLAC', 'flac' FROM meta_music_track t, library_file lf"
			" WHERE t.id = %" G_GINT64_FORMAT " AND lf.rel_path = 'A Folder/Copperfen Nights/%02u - Song.flac'"
			" RETURNING id", album, g_array_index(tracks, gint64, i - 1), i));
	*own = q_text(fx, "INSERT INTO music_disk_unit (root_id, kind, path, shown, files, file_ids, stamp, files_read, state,"
		" title_id, album_id) SELECT %" G_GINT64_FORMAT ", 'album', 'A Folder/Copperfen Nights', 'A Folder/Copperfen"
		" Nights', 4, array_agg(lf.id ORDER BY lf.id), '%064d', true, 'sure', a.title_id, a.id FROM library_file lf,"
		" music_album a WHERE lf.rel_path LIKE 'A Folder/%%' AND a.id = %" G_GINT64_FORMAT " GROUP BY a.id RETURNING id",
		root, 0, album);
	/* The second copy: songs 1 and 2, as recognition records them, and a
	 * third file that is no track of the album. */
	*second = q_text(fx, "INSERT INTO music_disk_unit (root_id, kind, path, shown, files, file_ids, stamp, files_read,"
		" state, code, reason, title_id, album_id, second_files, second_recordings) SELECT %" G_GINT64_FORMAT ", 'album',"
		" 'B Folder/Copperfen Nights', 'B Folder/Copperfen Nights', 3, array_agg(lf.id ORDER BY lf.id), '%064d', true,"
		" 'sure', 'second_copy', 'It is a second copy of the album.', a.title_id, a.id, (SELECT array_agg(f.id ORDER BY"
		" f.rel_path) FROM library_file f WHERE f.rel_path IN ('B Folder/Copperfen Nights/01 - Song.flac',"
		" 'B Folder/Copperfen Nights/02 - Song.flac')), (SELECT array_agg(t.recording_id ORDER BY t.medium, t.position)"
		" FROM meta_music_track t WHERE t.id IN (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ")) FROM library_file lf,"
		" music_album a WHERE lf.rel_path LIKE 'B Folder/%%' AND a.id = %" G_GINT64_FORMAT " GROUP BY a.id"
		" RETURNING id", root, 1, g_array_index(tracks, gint64, 0), g_array_index(tracks, gint64, 1), album);
	g_assert_nonnull(*own);
	g_assert_nonnull(*second);
	*third = q_text(fx, "SELECT title FROM meta_music_track WHERE id = %" G_GINT64_FORMAT,
		g_array_index(tracks, gint64, 2));
	g_assert_nonnull(*third);
	return album;
}

/*
 * Stage 4's second part, task 6.6: two copies of an album on the Duplicates
 * page, each with its folder, format, songs and size, and neither said to
 * be better; Delete this copy, a button, opens a page that says exactly
 * what goes and where, the songs only that copy holds, the files of a
 * second copy that stay, and that the other copy stays; a page whose copy
 * changed is shown again, nothing deleted; Keep both takes the album off
 * the list.  A viewer has no button.  A deletion that stops part-way says
 * what went and what stays, and while the album's search waits for the
 * other copy, its page says so, linking to that copy on Music on disk.
 * (Reviews of pull request 215: findings 1 and 10; second, 9, 10 and 11.)
 */
static void
test_duplicates_page(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *own = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *confirm = NULL;
	g_autofree gchar *keep = NULL;
	g_autofree gchar *signature = NULL;
	g_autofree gchar *third = NULL;
	g_autofree gchar *lost = NULL;
	AxisTestReply reply;
	gint64 album;
	guint i;

	(void)data;
	album = album_with_copies(fx, &own, &second, &third);

	reply = get_as(fx, fx->admin, "/duplicates");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Albums that the library holds more than one copy of");
	assert_contains(reply.body, "The library holds 2 copies of this album. Axis does not choose between them, and "
		"each stays until you delete it.");
	assert_contains(reply.body, "A Folder/Copperfen Nights");
	assert_contains(reply.body, "B Folder/Copperfen Nights");
	assert_contains(reply.body, "own copy. Its songs are linked here.");
	assert_contains(reply.body, "A second copy, recognized on disk.");
	assert_contains(reply.body, "Keep both");
	assert_contains(reply.body, "button-danger");
	confirm = g_strdup_printf("/music/duplicates/%" G_GINT64_FORMAT "/delete?copy=u%s", album, second);
	{
		g_autofree gchar *href = g_strdup_printf("href=\"/music/duplicates/%" G_GINT64_FORMAT "/delete?copy=u%s\"",
			album, second);

		assert_contains(reply.body, href);
	}
	assert_lacks(reply.body, "better");
	assert_csp_clean(reply.body);
	save_page("duplicates.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/duplicates");
	if (reply.status == 200)
		assert_lacks(reply.body, "href=\"/music/duplicates/");
	axis_test_reply_clear(&reply);

	/* Its page: exactly what goes, where, for how long, and what stays. */
	reply = get_as(fx, fx->admin, confirm);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Axis moves the 2 audio files that are tracks of the album, from B Folder/Copperfen "
		"Nights in music, to the recycle folder of the disk (.axis-recycle at its top). It keeps them there");
	assert_contains(reply.body, "for 2 days");
	assert_contains(reply.body, "1 other audio file of this folder is not a track of the album, so it stays: ");
	assert_contains(reply.body, ". Once Axis sees that the folder changed, Music on disk may ask you about it.");
	assert_contains(reply.body, "03 - Song.flac");
	assert_lacks(reply.body, "in this copy only");
	assert_contains(reply.body, "A Folder/Copperfen Nights, in music stays as it is. The folder itself stays too, "
		"with every other file in it, such as a cover or a log.");
	assert_contains(reply.body, "Another copy holds each song of the album that this copy holds, so Axis downloads "
		"nothing in place of these files, and Get this album stays as it is.");
	assert_contains(reply.body, "If a file cannot be moved, Axis stops there: the files it moved are in the recycle "
		"folder, the others stay, and the album&#39;s history says so.");
	assert_contains(reply.body, "Before the first file moves, Axis looks for each of these files, and for each song of a "
		"copy that stays, on the disk. If a file that goes is not the one that the last scan recorded, or a song that "
		"stays is missing, empty, changed since or cannot be read, for example because its disk is not mounted, nothing "
		"is moved.");
	assert_contains(reply.body, "This is a second copy. Axis linked none of its files");
	assert_contains(reply.body, "Keep this copy");
	assert_contains(reply.body, "Delete this copy");
	assert_csp_clean(reply.body);
	save_page("duplicates-delete.html", reply.body);
	axis_test_reply_clear(&reply);
	/* The own copy's page: the song only it holds, named, and the file
	 * that no track matched, which goes too. */
	{
		g_autofree gchar *mine = g_strdup_printf("/music/duplicates/%" G_GINT64_FORMAT "/delete?copy=u%s", album, own);

		lost = g_strdup_printf("1 song of the album is in this copy only: %s. No other copy holds it, so the album "
			"will no longer have it. It goes to the recycle folder with the other files, and is deleted for good after "
			"that time.", third);
		reply = get_as(fx, fx->admin, mine);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "Axis moves the 4 audio files of A Folder/Copperfen Nights, in music");
		assert_contains(reply.body, lost);
		assert_contains(reply.body, "1 of them is a file Axis has not matched to a track of the album: ");
		assert_contains(reply.body, "04 - Song.flac. It goes too.");
		assert_contains(reply.body, "Axis then recognizes the other copy again, before the other folders it has to "
			"look at, and links to the album the songs it holds. Until then, the album&#39;s search waits, so that "
			"Get this album does not look for them.");
		assert_contains(reply.body, "Axis does not download that song again: before the first file moves, it switches "
			"Get this album off. To have it again, put the files back from Recycled duplicates, or switch Get this album "
			"on, on the album&#39;s page.");
		assert_lacks(reply.body, "Another copy holds each song");
		save_page("duplicates-delete-own.html", reply.body);
		axis_test_reply_clear(&reply);
	}
	/* A page whose copy changed since: shown again as it is now, and
	 * nothing deleted. */
	{
		g_autofree gchar *action = g_strdup_printf("/music/duplicates/%" G_GINT64_FORMAT "/delete", album);
		g_autofree gchar *form = g_strdup_printf("copy=u%s&digest=%064d", own, 0);

		reply = post_as(fx, fx->admin, "/duplicates", action, form);
		g_assert_cmpuint(reply.status, ==, 409);
		assert_contains(reply.body, "Nothing was deleted: what deleting this copy does changed after this page was shown.");
		assert_contains(reply.body, lost);
		axis_test_reply_clear(&reply);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_file WHERE state = 'present'"), ==, 7);
	}
	reply = get_as(fx, fx->admin, "/music/duplicates/999999/delete?copy=u1");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);

	/* Keep both: off the list, nothing deleted. */
	{
		g_autoptr(GPtrArray) albums = NULL;
		const AxisMusicCopies *copies;

		g_assert_true(axis_music_copies_list(fx->music, 0, &albums, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(albums->len, ==, 1);
		copies = g_ptr_array_index(albums, 0);
		signature = g_strdup(copies->signature);
		g_assert_cmpuint(copies->copies->len, ==, 2);
		for (i = 0; i < copies->copies->len; i++) {
			const AxisMusicCopy *copy = g_ptr_array_index(copies->copies, i);

			g_assert_cmpuint(copy->matched, ==, copy->own ? 3 : 2);
			g_assert_cmpuint(copy->unmatched, ==, 1);
			g_assert_cmpuint(copy->lost->len, ==, copy->own ? 1 : 0);
		}
	}
	keep = g_strdup_printf("/music/duplicates/%" G_GINT64_FORMAT "/keep", album);
	reply = post_as(fx, fx->admin, "/duplicates", keep, "copies=0000");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *form = g_strdup_printf("copies=%s", signature);

		reply = post_as(fx, fx->admin, "/duplicates", keep, form);
	}
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/duplicates");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "B Folder/Copperfen Nights");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_file WHERE state = 'present'"), ==, 7);

	/* The own copy deleted, and a file of it replaced on disk once the
	 * first has moved: Axis stops there, and the reply says what went and
	 * what stays.  "Get this album" was off, and that committed, before the
	 * first file moved, since only this copy holds a song.  (The jobs stop first: the recognition it queues stays
	 * queued, to be seen.) */
	if (fx->jobs != NULL) {
		axis_job_queue_stop(fx->jobs, 10000);
		g_assert_true(axis_job_queue_wait_threads(fx->jobs, AXIS_TEST_WAIT_MS));
		g_clear_object(&fx->jobs);
	}
	g_free(q_text(fx, "UPDATE music_album SET get_missing = true WHERE id = %" G_GINT64_FORMAT " RETURNING id", album));
	{
		g_autoptr(GPtrArray) albums = NULL;
		g_autofree gchar *action = g_strdup_printf("/music/duplicates/%" G_GINT64_FORMAT "/delete", album);
		g_autofree gchar *form = NULL;
		g_autofree gchar *replaced = g_strdup_printf("%s/music/A Folder/Copperfen Nights/02 - Song.flac", fx->disk);
		const AxisMusicCopies *copies;
		MoveHook hook;

		g_assert_true(axis_music_copies_list(fx->music, album, &albums, &error));
		g_assert_no_error(error);
		copies = g_ptr_array_index(albums, 0);
		for (i = 0; i < copies->copies->len; i++) {
			const AxisMusicCopy *copy = g_ptr_array_index(copies->copies, i);

			if (copy->own)
				form = g_strdup_printf("copy=%s&digest=%s", copy->key, copy->digest);
		}
		g_assert_nonnull(form);
		g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
		g_assert_no_error(error);
		memset(&hook, 0, sizeof(hook));
		hook.fx = fx;
		hook.at = 1;
		hook.on = -1;
		hook.replace = replaced;
		axis_import_set_hook(fx->import, move_hook, &hook);
		reply = post_as(fx, fx->admin, "/duplicates", action, form);
		axis_import_set_hook(fx->import, NULL, NULL);
		g_assert_cmpuint(reply.status, ==, 409);
		g_assert_cmpint(g_atomic_int_get(&hook.on), ==, 0);
		assert_contains(reply.body, "Partly deleted");
		assert_contains(reply.body, "1 of the 4 audio files of this copy went to the recycle folder of the disk, and "
			"the other 3 stay where they are. Get this album is off, so that Axis does not download again the songs that "
			"only this copy held. Axis stopped there: the file on disk is not the one the library records");
		assert_lacks(reply.body, "Not deleted");
		assert_lacks(reply.body, "look again..");
		axis_test_reply_clear(&reply);
	}
	/* Switched on again by a person meanwhile, the album's search waits for
	 * the other copy, and its page says so. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE get_missing"), ==, 0);
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET get_missing = true");
	{
		g_autofree gchar *page = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT, album);
		g_autofree gchar *href = g_strdup_printf("href=\"/music/on-disk?unit=%s\"", second);

		reply = get_as(fx, fx->admin, page);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "The search waits until Axis has recognized the copy of this album in ");
		assert_contains(reply.body, href);
		assert_contains(reply.body, ", in music, so that Get this album does not look for songs that copy holds.");
		axis_test_reply_clear(&reply);
	}
}

/* ── Delete this copy, after the review of pull request 226 ──────── */

/* The jobs stopped: the recognition that deleting the own copy queues stays
 * queued, to be seen; and the storage may be written. */
static gint64
copies_to_delete(
	Fixture  *fx,
	gchar   **own,
	gchar   **second
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *third = NULL;
	gint64 album = album_with_copies(fx, own, second, &third);

	if (fx->jobs != NULL) {
		axis_job_queue_stop(fx->jobs, 10000);
		g_assert_true(axis_job_queue_wait_threads(fx->jobs, AXIS_TEST_WAIT_MS));
		g_clear_object(&fx->jobs);
	}
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET get_missing = true");
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	return album;
}

/* Delete this copy of the unit @unit, confirmed with the digest of its page
 * as it is now, or with @digest. */
static AxisTestReply
copy_post(
	Fixture     *fx,
	gint64       album,
	const gchar *unit,
	const gchar *digest
){
	g_autofree gchar *path = g_strdup_printf("/music/duplicates/%" G_GINT64_FORMAT "/delete", album);
	g_autofree gchar *page = g_strdup_printf("%s?copy=u%s", path, unit);
	g_autofree gchar *now = NULL;
	g_autofree gchar *form = NULL;

	if (digest == NULL) {
		AxisTestReply reply = get_as(fx, fx->admin, page);

		g_assert_cmpuint(reply.status, ==, 200);
		now = value_named(reply.body, "digest");
		g_assert_nonnull(now);
		axis_test_reply_clear(&reply);
	}
	form = g_strdup_printf("copy=u%s&digest=%s", unit, digest != NULL ? digest : now);
	return post_as(fx, fx->admin, page, path, form);
}

/* No file of either copy moved, and the album is as it was. */
static void
assert_copies_whole(Fixture *fx)
{
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE get_missing AND folder IS NOT NULL"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_file WHERE state = 'present'"), ==, 7);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_disk_unit WHERE code = 'second_copy'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'copy_deleted'"), ==, 0);
}

/* What follows once the own copy, or part of it, went: the album has no
 * folder, its second copy is recognized again first, the history says once
 * what went, and no search downloads the song again. */
static void
assert_own_copy_settled(Fixture *fx)
{
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE folder IS NULL AND NOT get_missing"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'pending' AND asked_at IS NOT NULL"
		" AND path = 'B Folder/Copperfen Nights'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_IDENTIFY_KIND "'"), >=, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'copy_deleted'"), ==, 1);
}

/*
 * (Review of pull request 226, finding 2, for Delete this copy.)  The
 * action's database connection is lost once the second of four files has
 * moved.  Each file's record is made again, what follows for the other copy
 * and the history are written, and the person reads what went and what
 * stays.
 */
static void
test_duplicates_database_lost(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *own = NULL;
	g_autofree gchar *second = NULL;
	AxisTestReply reply;
	MoveHook hook;
	gint64 album;

	(void)data;
	album = copies_to_delete(fx, &own, &second);
	memset(&hook, 0, sizeof(hook));
	hook.fx = fx;
	hook.at = 2;
	hook.lose = TRUE;
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*duplicates: a file was moved into the recycle folder*");
	axis_import_set_hook(fx->import, move_hook, &hook);
	reply = copy_post(fx, album, own, NULL);
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Partly deleted");
	assert_contains(reply.body, "2 of the 4 audio files of this copy went to the recycle folder of the disk, and the "
		"other 2 stay where they are.");
	assert_contains(reply.body, "The database failed before Axis had finished (");
	assert_lacks(reply.body, "the cleanup job puts that right");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND remove_after IS NOT"
		" NULL"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_file WHERE state = 'present'"), ==, 5);
	assert_own_copy_settled(fx);
}

/* The own copy deleted, all its files gone to the recycle folder, and the
 * commit that records it fails, once or (@always) each time the history is
 * written. */
static AxisTestReply
commit_failing(
	Fixture  *fx,
	gboolean  always
){
	g_autofree gchar *own = NULL;
	g_autofree gchar *second = NULL;
	gint64 album = copies_to_delete(fx, &own, &second);

	/* (A sequence keeps its count when a transaction is rolled back.) */
	axis_test_db_exec(fx->t->db, "CREATE SEQUENCE test_commits");
	axis_test_db_exec(fx->t->db, always ? "CREATE FUNCTION test_no_commit() RETURNS trigger LANGUAGE plpgsql AS"
		" $$ BEGIN RAISE EXCEPTION 'the test fails this commit'; END $$" :
		"CREATE FUNCTION test_no_commit() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN IF nextval('test_commits') = 1"
		" THEN RAISE EXCEPTION 'the test fails this commit'; END IF; RETURN NULL; END $$");
	axis_test_db_exec(fx->t->db, "CREATE CONSTRAINT TRIGGER test_no_commit AFTER INSERT ON music_event DEFERRABLE"
		" INITIALLY DEFERRED FOR EACH ROW WHEN (NEW.kind = 'copy_deleted') EXECUTE FUNCTION test_no_commit()");
	return copy_post(fx, album, own, NULL);
}

/*
 * (Review of pull request 226, finding 2, for Delete this copy.)  Every file
 * went and the commit fails: all of it is recorded again, so the copy is
 * deleted as the person asked, and the reply says so.
 */
static void
test_duplicates_commit_fails(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	(void)data;
	reply = commit_failing(fx, FALSE);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND remove_after IS NOT"
		" NULL"), ==, 4);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle"), ==, 4);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_file WHERE state = 'present'"), ==, 3);
	assert_own_copy_settled(fx);
}

/* The same when the history cannot be written the second time either: the
 * files' records are made, and the reply says what went and what could not
 * be done. */
static void
test_duplicates_commit_fails_twice(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	(void)data;
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "music: the history of album*");
	reply = commit_failing(fx, TRUE);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Partly deleted");
	assert_contains(reply.body, "All the audio files of this copy went to the recycle folder of the disk. 1 song was in "
		"this copy only");
	assert_contains(reply.body, "The database failed before Axis had finished (");
	assert_contains(reply.body, "The album&#39;s history could not be told of this.");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept'"), ==, 4);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_file WHERE state = 'present'"), ==, 3);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE NOT get_missing"), ==, 1);
}

/*
 * (Review of pull request 226, finding 5, for Delete this copy.)  The time
 * the recycle folder keeps a file is part of what was confirmed: set to
 * nothing between the page and the press, nothing is moved, and the page is
 * shown again with what happens now.  Keep both does not depend on it.
 */
static void
test_duplicates_kept_time(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) albums = NULL;
	g_autofree gchar *own = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *digest = NULL;
	AxisTestReply reply;
	gint64 album;

	(void)data;
	album = copies_to_delete(fx, &own, &second);
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_RETENTION, "5d", &error));
	g_assert_no_error(error);
	page = g_strdup_printf("/music/duplicates/%" G_GINT64_FORMAT "/delete?copy=u%s", album, second);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "It keeps them there for 5 days");
	digest = value_named(reply.body, "digest");
	g_assert_nonnull(digest);
	axis_test_reply_clear(&reply);
	/* Kept both at 5 days. */
	g_assert_true(axis_music_copies_list(fx->music, 0, &albums, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(albums->len, ==, 1);
	g_assert_true(axis_music_copies_keep(fx->music, album, ((AxisMusicCopies *)g_ptr_array_index(albums, 0))->signature,
		"root", &error));
	g_assert_no_error(error);
	g_clear_pointer(&albums, g_ptr_array_unref);

	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_RETENTION, "0", &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_copies_list(fx->music, 0, &albums, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(albums->len, ==, 0);
	reply = copy_post(fx, album, second, digest);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Nothing was deleted: what deleting this copy does changed after this page was shown.");
	assert_contains(reply.body, "which keeps nothing (import.recycle_retention is 0), so they are deleted for good at the "
		"next cleanup.");
	assert_contains(reply.body, ">Delete this copy for good</button>");
	axis_test_reply_clear(&reply);
	assert_copies_whole(fx);

	/* The own copy's page offers no way back that there is not. */
	g_free(page);
	page = g_strdup_printf("/music/duplicates/%" G_GINT64_FORMAT "/delete?copy=u%s", album, own);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "To have it again, switch Get this album on, on the album&#39;s page.");
	assert_lacks(reply.body, "Recycled duplicates");
	axis_test_reply_clear(&reply);

	/* Confirmed as it is now.  (No song is lost: the switch stays on.) */
	reply = copy_post(fx, album, second, NULL);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept'"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE get_missing"), ==, 1);
}

/*
 * (Review of pull request 226, finding 3, for Delete this copy.)  The folder
 * of the copy that stays was renamed since the last scan, so nothing shows
 * that it still holds the songs: the own copy is not deleted.  Nor is it
 * when a file of its own is not where Axis recorded it.  Nothing moves, and
 * the switch stays as it was.
 */
static void
test_duplicates_not_found(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *own = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *folder = NULL;
	g_autofree gchar *renamed = NULL;
	g_autofree gchar *song = NULL;
	g_autofree gchar *song_renamed = NULL;
	AxisTestReply reply;
	gint64 album;

	(void)data;
	album = copies_to_delete(fx, &own, &second);
	folder = g_strdup_printf("%s/music/B Folder", fx->disk);
	renamed = g_strdup_printf("%s/music/C Folder", fx->disk);
	g_assert_cmpint(g_rename(folder, renamed), ==, 0);
	reply = copy_post(fx, album, own, NULL);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Not deleted");
	assert_contains(reply.body, "2 of the 2 audio files of the copy that stays (B Folder/Copperfen Nights, in music) were "
		"not found where Axis recorded them: 01 - Song.flac and 02 - Song.flac.");
	assert_contains(reply.body, "Nothing was moved, and the album&#39;s copies stay as they are. Let Axis look at the disk "
		"again first: scan the library, then open this page again.");
	axis_test_reply_clear(&reply);
	assert_copies_whole(fx);
	g_assert_cmpint(g_rename(renamed, folder), ==, 0);

	song = g_strdup_printf("%s/music/A Folder/Copperfen Nights/03 - Song.flac", fx->disk);
	song_renamed = g_strdup_printf("%s/music/A Folder/Copperfen Nights/03 Song.flac", fx->disk);
	g_assert_cmpint(g_rename(song, song_renamed), ==, 0);
	reply = copy_post(fx, album, own, NULL);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "1 of the 4 audio files of this copy was not found where Axis recorded it: 03 - "
		"Song.flac.");
	axis_test_reply_clear(&reply);
	assert_copies_whole(fx);
}

/*
 * (Review of pull request 226, finding 1, for Delete this copy.)  A download
 * of the album is taken up just as the switch goes off, before the first
 * file moves: the deletion is refused, nothing moved, and "Get this album"
 * is on again.
 */
static void
test_duplicates_switch_back(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *own = NULL;
	g_autofree gchar *second = NULL;
	AxisTestReply reply;
	gint64 album;

	(void)data;
	album = copies_to_delete(fx, &own, &second);
	axis_test_db_exec(fx->t->db, "CREATE FUNCTION test_grab() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN INSERT INTO"
		" music_grab (album_id, release_name, protocol, name_key) VALUES (NEW.id, 'Bo.Sample-Copperfen.Nights-FLAC',"
		" 'usenet', 'bo sample copperfen nights'); RETURN NULL; END $$");
	axis_test_db_exec(fx->t->db, "CREATE TRIGGER test_grab AFTER UPDATE ON music_album FOR EACH ROW WHEN (OLD.get_missing"
		" AND NOT NEW.get_missing) EXECUTE FUNCTION test_grab()");
	reply = copy_post(fx, album, own, NULL);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Not deleted");
	assert_contains(reply.body, "An import or a download of this album is open");
	assert_lacks(reply.body, "Get this album is off now");
	axis_test_reply_clear(&reply);
	assert_copies_whole(fx);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'changed' AND text ="
		" 'Get this album is on again: Delete this copy moved nothing.'"), ==, 1);
}

/* ── Delete this copy, after the review of pull request 239 ──────── */

/* The library folder "music" looked at again. */
static void
scan_music(Fixture *fx)
{
	AxisScanResult *scan = axis_test_library_scan(fx->t, query_int(fx, "SELECT id FROM library_root WHERE rel_path ="
		" 'music'"));

	axis_scan_result_free(scan);
}

/* The song @n of "@folder/Copperfen Nights", on the disk. */
static gchar *
song_path(
	Fixture     *fx,
	const gchar *folder,
	guint        n
){
	return g_strdup_printf("%s/music/%s/Copperfen Nights/%02u - Song.flac", fx->disk, folder, n);
}

/* @path as it is (its inode, size and bytes), but modified at @when. */
static void
touch_at(
	const gchar *path,
	gint64       when
){
	struct utimbuf times;

	times.actime = (time_t)when;
	times.modtime = (time_t)when;
	g_assert_cmpint(g_utime(path, &times), ==, 0);
}

/*
 * (Review of pull request 239, finding 1.)  The copy that stays must be on
 * its disk now, whole and readable, as the last scan recorded it.  Its songs
 * emptied, written again, not readable, or on a disk that is not mounted:
 * the own copy is not deleted, and the reply says which copy could not be
 * confirmed, and to check the disk and scan the library.
 */
static void
test_duplicates_stays_unconfirmed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *own = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *song = NULL;
	g_autofree gchar *disk2 = NULL;
	g_autofree gchar *away = NULL;
	AxisScanResult *scan;
	AxisTestReply reply;
	struct stat st;
	gint64 volume;
	gint64 album;
	gint64 root;
	guint i;

	(void)data;
	album = copies_to_delete(fx, &own, &second);
	song = song_path(fx, "B Folder", 1);
	g_assert_cmpint(g_stat(song, &st), ==, 0);
	/* Written again at the same size: another time. */
	touch_at(song, 1000000000);
	reply = copy_post(fx, album, own, NULL);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Not deleted");
	assert_contains(reply.body, "Axis could not confirm the copy that stays (B Folder/Copperfen Nights, in music): 1 of its "
		"2 audio files is not on the disk now as the last scan recorded it: 01 - Song.flac. The file changed since the "
		"last scan. Nothing was moved, and the album&#39;s copies stay as they are. Check that the disk is mounted and "
		"can be read, and scan the library, then open this page again.");
	axis_test_reply_clear(&reply);
	assert_copies_whole(fx);
	/* Not readable.  (A test run as root reads it all the same.) */
	scan_music(fx);
	if (geteuid() != 0) {
		g_assert_cmpint(g_chmod(song, 0), ==, 0);
		reply = copy_post(fx, album, own, NULL);
		g_assert_cmpint(g_chmod(song, 0644), ==, 0);
		g_assert_cmpuint(reply.status, ==, 409);
		assert_contains(reply.body, "Axis could not confirm the copy that stays");
		assert_contains(reply.body, "The file cannot be opened (");
		axis_test_reply_clear(&reply);
		assert_copies_whole(fx);
	}
	/* Empty, even when the scan has seen that. */
	g_assert_cmpint(truncate(song, 0), ==, 0);
	for (i = 0; i < 2; i++) {
		reply = copy_post(fx, album, own, NULL);
		g_assert_cmpuint(reply.status, ==, 409);
		assert_contains(reply.body, "Axis could not confirm the copy that stays");
		assert_contains(reply.body, "The file is empty.");
		axis_test_reply_clear(&reply);
		assert_copies_whole(fx);
		scan_music(fx);
	}

	/* The other copy on a second disk, which is not mounted now. */
	disk2 = axis_test_library_disk(fx->t, "disk2");
	volume = axis_test_library_add_volume_beside(fx->t, disk2, "Disk two");
	root = axis_test_library_add_root(fx->t, volume, disk2, "music", AXIS_MEDIA_MUSIC);
	for (i = 1; i <= 2; i++) {
		g_autofree gchar *path = g_strdup_printf("%s/music/D Folder/Copperfen Nights/%02u - Song.flac", disk2, i);
		g_autofree gchar *dir = g_path_get_dirname(path);

		g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
		g_assert_true(g_file_set_contents(path, "flac flac", -1, NULL));
	}
	scan = axis_test_library_scan(fx->t, root);
	axis_scan_result_free(scan);
	g_free(q_text(fx, "UPDATE music_disk_unit u SET root_id = %" G_GINT64_FORMAT ", path = 'D Folder/Copperfen Nights',"
		" file_ids = l.ids, second_files = l.ids FROM (SELECT array_agg(id ORDER BY rel_path) AS ids FROM library_file"
		" WHERE root_id = %" G_GINT64_FORMAT ") l WHERE u.id = %s RETURNING u.id", root, root, second));
	away = g_strdup_printf("%s-away", disk2);
	g_assert_cmpint(g_rename(disk2, away), ==, 0);
	g_assert_cmpint(g_mkdir(disk2, 0755), ==, 0);
	reply = copy_post(fx, album, own, NULL);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Not deleted");
	assert_contains(reply.body, "Axis could not confirm the copy that stays (D Folder/Copperfen Nights, in ");
	assert_contains(reply.body, "Check that the disk is mounted and can be read, and scan the library");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE get_missing"), ==, 1);
}

/* The digest of the page of Delete this copy for the unit @unit. */
static gchar *
copy_digest(
	Fixture     *fx,
	gint64       album,
	const gchar *unit
){
	g_autofree gchar *page = g_strdup_printf("/music/duplicates/%" G_GINT64_FORMAT "/delete?copy=u%s", album, unit);
	AxisTestReply reply = get_as(fx, fx->admin, page);
	gchar *digest;

	g_assert_cmpuint(reply.status, ==, 200);
	digest = value_named(reply.body, "digest");
	g_assert_nonnull(digest);
	axis_test_reply_clear(&reply);
	return digest;
}

/* Delete this copy confirmed with @digest is refused, and the page shown
 * again as it is now, saying @now (if any); nothing moved. */
static void
assert_shown_again(
	Fixture     *fx,
	gint64       album,
	const gchar *unit,
	const gchar *digest,
	const gchar *now
){
	AxisTestReply reply = copy_post(fx, album, unit, digest);

	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Nothing was deleted: what deleting this copy does changed after this page was shown.");
	if (now != NULL)
		assert_contains(reply.body, now);
	axis_test_reply_clear(&reply);
	assert_copies_whole(fx);
}

/*
 * (Review of pull request 239, finding 2.)  The confirmation is of the files
 * the page showed, where they were and as they were: a song changed since
 * and scanned, or moved out of the folder to keep it and scanned, does not
 * go.  Nor does the moved one by a page drawn before recognition looked at
 * the folder again.
 */
static void
test_duplicates_file_moved(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *own = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *from = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *to = NULL;
	AxisTestReply reply;
	gint64 album;

	(void)data;
	album = copies_to_delete(fx, &own, &second);
	from = song_path(fx, "A Folder", 3);
	dir = g_strdup_printf("%s/music/Keep These", fx->disk);
	to = g_strdup_printf("%s/Last Ferry.flac", dir);
	/* Changed in place: the same inode and size. */
	digest = copy_digest(fx, album, own);
	touch_at(from, 1000000000);
	scan_music(fx);
	assert_shown_again(fx, album, own, digest, NULL);
	/* Moved, as it is: the same row of the index, at another path. */
	g_free(digest);
	digest = copy_digest(fx, album, own);
	g_assert_cmpint(g_mkdir(dir, 0755), ==, 0);
	g_assert_cmpint(g_rename(from, to), ==, 0);
	scan_music(fx);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_file lf JOIN music_file f ON f.file_id = lf.id WHERE"
		" lf.rel_path = 'Keep These/Last Ferry.flac'"), ==, 1);
	assert_shown_again(fx, album, own, digest, "Keep These/Last Ferry.flac (no longer in this folder)");
	reply = copy_post(fx, album, own, NULL);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "A file of this copy was moved out of its folder, to Keep These/Last Ferry.flac, so "
		"nothing was deleted.");
	axis_test_reply_clear(&reply);
	assert_copies_whole(fx);
	g_assert_true(g_file_test(to, G_FILE_TEST_EXISTS));
}

/*
 * (Review of pull request 239, findings 2 and 6.)  The copy that stays is
 * part of what was confirmed, with each of its files: its folder renamed, or
 * a file of it changed, and scanned, the page is shown again.
 */
static void
test_duplicates_stays_changed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *own = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *song = NULL;
	AxisTestReply reply;
	gint64 album;

	(void)data;
	album = copies_to_delete(fx, &own, &second);
	digest = copy_digest(fx, album, own);
	song = song_path(fx, "B Folder", 2);
	touch_at(song, 1000000000);
	scan_music(fx);
	assert_shown_again(fx, album, own, digest, NULL);
	/* (Its folder, as recognition records it.) */
	g_free(digest);
	digest = copy_digest(fx, album, own);
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET path = 'C Folder/Copperfen Nights' WHERE code ="
		" 'second_copy'");
	assert_shown_again(fx, album, own, digest, "C Folder/Copperfen Nights, in music stays as it is.");
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET path = 'B Folder/Copperfen Nights' WHERE code ="
		" 'second_copy'");
	reply = copy_post(fx, album, own, digest);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
}

/* One press, on a thread of its own: Delete this copy (@key), or Remove and
 * recycle its files (@key %NULL). */
typedef struct
{
	Fixture     *fx;
	gint64       album;
	const gchar *key;
	const gchar *digest;
	guint        moved;
	gint         done;		/* (atomic) */
	gboolean     early;		/* it was done while the other press was at work */
	GThread     *thread;
	GError      *error;
} Press;

static gpointer
press_run(gpointer data)
{
	Press *p = data;

	if (p->key != NULL) {
		(void)axis_music_copy_delete(p->fx->music, p->album, p->key, p->digest, "root", &p->moved, &p->error);
	} else {
		AxisMusicRecycled done;

		(void)axis_music_remove_and_recycle(p->fx->music, p->album, p->digest, "root", &done, &p->error);
		p->moved = done.moved;
	}
	g_atomic_int_set(&p->done, 1);
	return NULL;
}

/* Between the first press's two transactions: the second press, given a
 * second to end. */
static void
press_meanwhile(AxisMusic *music, gint64 album_id, gpointer data)
{
	Press *second = data;
	guint i;

	(void)album_id;
	axis_music_set_moving_hook(music, NULL, NULL);
	second->thread = g_thread_new("press", press_run, second);
	for (i = 0; i < 100 && g_atomic_int_get(&second->done) == 0; i++)
		g_usleep(10000);
	second->early = g_atomic_int_get(&second->done) != 0;
}

/* Two presses of one page: the second waits for the first, moves nothing,
 * and the switch is off at the end, with the songs gone. */
static void
two_presses(
	Fixture     *fx,
	gint64       album,
	const gchar *key,
	const gchar *digest,
	guint        files
){
	Press one;
	Press two;

	memset(&one, 0, sizeof(one));
	one.fx = fx;
	one.album = album;
	one.key = key;
	one.digest = digest;
	two = one;
	axis_music_set_moving_hook(fx->music, press_meanwhile, &two);
	press_run(&one);
	g_assert_nonnull(two.thread);
	g_thread_join(two.thread);
	g_assert_no_error(one.error);
	g_assert_false(two.early);
	g_assert_cmpuint(one.moved, ==, files);
	g_assert_cmpuint(two.moved, ==, 0);
	g_assert_error(two.error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND);
	g_clear_error(&two.error);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept'"), ==, (gint64)files);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE get_missing"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE text LIKE 'Get this album is on again%'"), ==,
		0);
}

/* (Review of pull request 239, finding 3.)  One at a time. */
static void
test_duplicates_two_presses(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *own = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *key = NULL;
	gint64 album;

	(void)data;
	album = copies_to_delete(fx, &own, &second);
	digest = copy_digest(fx, album, own);
	key = g_strdup_printf("u%s", own);
	two_presses(fx, album, key, digest, 4);
}

/* Between the action's two transactions, a song of the album goes to the
 * recycle folder by another action, as its rows say. */
static void
recycled_meanwhile(AxisMusic *music, gint64 album_id, gpointer data)
{
	Fixture *fx = data;

	(void)album_id;
	axis_music_set_moving_hook(music, NULL, NULL);
	g_assert_true(axis_db_pool_exec(fx->t->pool, "INSERT INTO import_recycle (volume_id, original_path, recycle_path,"
		" inode, size, how, state) SELECT lf.volume_id, 'music/' || lf.rel_path, '.axis-recycle/music/' || lf.rel_path,"
		" lf.inode, lf.size, 'moved', 'kept' FROM library_file lf JOIN music_file f ON f.file_id = lf.id ORDER BY lf.id"
		" LIMIT 1", 0, NULL, NULL, NULL));
	g_assert_true(axis_db_pool_exec(fx->t->pool, "DELETE FROM library_file WHERE id = (SELECT min(file_id) FROM"
		" music_file)", 0, NULL, NULL, NULL));
}

/* (Review of pull request 239, finding 3.)  Whether the switch goes on again
 * is decided by what the database says then, not by what this press
 * remembers: a song went meanwhile, so it stays off. */
static void
test_duplicates_gone_meanwhile(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *own = NULL;
	g_autofree gchar *second = NULL;
	AxisTestReply reply;
	gint64 album;

	(void)data;
	album = copies_to_delete(fx, &own, &second);
	axis_music_set_moving_hook(fx->music, recycled_meanwhile, fx);
	reply = copy_post(fx, album, own, NULL);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Nothing was deleted: what deleting this copy does changed after this page was shown.");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE get_missing"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE text LIKE 'Get this album is on again%'"), ==,
		0);
}

/*
 * (Review of pull request 239, finding 4.)  The other copy holds each song,
 * but it is recognized again once the own copy is gone, and that may end in
 * a question: the page says that Axis is not sure, the switch goes off, and
 * no search downloads the album again.  The same when a second copy goes and
 * the folder that the album's songs are linked in is asked about.
 */
static void
test_duplicates_not_sure(Fixture *fx, gconstpointer data)
{
	static const gchar unsure[] = "Axis is not sure yet that another copy holds each song of the album that this copy "
		"holds. So that it does not download these songs again, it switches Get this album off before the first file "
		"moves. To let Axis look for the songs that the album lacks, switch Get this album on, on the album&#39;s page, "
		"once Axis has recognized the other copy.";
	g_autoptr(GError) error = NULL;
	g_autofree gchar *own = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *page = NULL;
	AxisMusicScheduleReport due;
	AxisTestReply reply;
	gint64 album;

	(void)data;
	album = copies_to_delete(fx, &own, &second);
	/* (The third song is matched to no track: no song is lost.) */
	axis_test_db_exec(fx->t->db, "DELETE FROM music_file WHERE file_id = (SELECT id FROM library_file WHERE rel_path ="
		" 'A Folder/Copperfen Nights/03 - Song.flac')");
	page = g_strdup_printf("/music/duplicates/%" G_GINT64_FORMAT "/delete?copy=u%s", album, second);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Another copy holds each song of the album that this copy holds");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET state = 'asked' WHERE path LIKE 'A Folder/%'");
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, unsure);
	assert_lacks(reply.body, "Another copy holds each song");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET state = 'sure' WHERE path LIKE 'A Folder/%'");

	g_free(page);
	page = g_strdup_printf("/music/duplicates/%" G_GINT64_FORMAT "/delete?copy=u%s", album, own);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "in this copy only");
	assert_contains(reply.body, unsure);
	assert_lacks(reply.body, "Another copy holds each song");
	axis_test_reply_clear(&reply);
	reply = copy_post(fx, album, own, NULL);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	assert_own_copy_settled(fx);
	/* Recognized again, it is asked about (as recognition records that). */
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET state = 'asked', asked_at = NULL WHERE path LIKE"
		" 'B Folder/%'");
	memset(&due, 0, sizeof(due));
	g_assert_true(axis_music_run_schedule(fx->music, &due, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(due.queued, ==, 0);
}

/* From here on the switch cannot be put back, and once it is off the
 * database fails the plan that is read again. */
static void
break_after_switch(Fixture *fx)
{
	axis_test_db_exec(fx->t->db, "CREATE FUNCTION test_break() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN ALTER TABLE"
		" music_grab RENAME TO music_grab_away; RETURN NULL; END $$");
	axis_test_db_exec(fx->t->db, "CREATE TRIGGER test_break AFTER UPDATE ON music_album FOR EACH ROW WHEN"
		" (OLD.get_missing AND NOT NEW.get_missing) EXECUTE FUNCTION test_break()");
	axis_test_db_exec(fx->t->db, "CREATE FUNCTION test_no_switch() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN RAISE"
		" EXCEPTION 'the test keeps the switch off'; END $$");
	axis_test_db_exec(fx->t->db, "CREATE TRIGGER test_no_switch BEFORE UPDATE ON music_album FOR EACH ROW WHEN"
		" (NEW.get_missing AND NOT OLD.get_missing) EXECUTE FUNCTION test_no_switch()");
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "music: Get this album of album*");
}

/* The switch is off with nothing moved: the reply said so, and the album's
 * page says that it is off and, in its history, by what and what to do, from
 * the step that turned it off. */
static void
assert_off_and_said(
	Fixture       *fx,
	gint64         album,
	AxisTestReply *reply,
	const gchar   *by
){
	g_autofree gchar *line = g_strdup_printf("Get this album was switched off by %s, before it moves the first file", by);

	g_assert_cmpuint(reply->status, ==, 409);
	assert_contains(reply->body, "Nothing was moved. Get this album may be off now, because Axis could not switch it on "
		"again: look on the album&#39;s page, and switch it on there.");
	axis_test_reply_clear(reply);
	axis_test_db_exec(fx->t->db, "ALTER TABLE music_grab_away RENAME TO music_grab");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE NOT get_missing"), ==, 1);
	*reply = album_page(fx, fx->admin, album);
	g_assert_cmpuint(reply->status, ==, 200);
	assert_contains(reply->body, "Off: Axis does not look for it");
	assert_contains(reply->body, line);
	assert_contains(reply->body, "If no later entry says what became of the files, Axis was stopped before it finished: "
		"look at the album&#39;s songs, and switch Get this album on again if you want it.");
	axis_test_reply_clear(reply);
}

/* (Review of pull request 239, finding 5.) */
static void
test_duplicates_stays_off(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *own = NULL;
	g_autofree gchar *second = NULL;
	AxisTestReply reply;
	gint64 album;

	(void)data;
	album = copies_to_delete(fx, &own, &second);
	break_after_switch(fx);
	reply = copy_post(fx, album, own, NULL);
	assert_off_and_said(fx, album, &reply, "Delete this copy");
}

/* The commit that switches "Get this album" off is made, and its answer is
 * lost: nothing moves, and the switch is on again.  (@key as in Press.) */
static void
answer_lost(
	Fixture     *fx,
	gint64       album,
	const gchar *key,
	const gchar *digest
){
	Press one;

	memset(&one, 0, sizeof(one));
	one.fx = fx;
	one.album = album;
	one.key = key;
	one.digest = digest;
	axis_db_test_fault("COMMIT", 0, 1, AXIS_DB_TEST_FAULT_LOST_AFTER, NULL);
	press_run(&one);
	g_assert_cmpuint(axis_db_test_fault_count(), ==, 1);
	axis_db_test_fault(NULL, 0, 0, AXIS_DB_TEST_FAULT_REFUSE, NULL);
	g_assert_nonnull(one.error);
	g_clear_error(&one.error);
	g_assert_cmpuint(one.moved, ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE text LIKE 'Get this album was switched off%'"),
		==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE text LIKE 'Get this album is on again%'"), ==,
		1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE get_missing"), ==, 1);
}

/* (Review of pull request 239, finding 5.) */
static void
test_duplicates_answer_lost(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *own = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *key = NULL;
	gint64 album;

	(void)data;
	album = copies_to_delete(fx, &own, &second);
	digest = copy_digest(fx, album, own);
	key = g_strdup_printf("u%s", own);
	answer_lost(fx, album, key, digest);
	assert_copies_whole(fx);
}

/* ── A refused download makes no notice (task 3.48) ───────────── */

#define REFUSED_TEXT "Refused: The download has its songs inside an archive (Copperfen Nights.zip), and Axis does " \
	"not unpack archives."

/*
 * Task 3.48, spec (music): A refused download.  The import of a download
 * for Copperfen Nights ended refused, as the import of an album ends one
 * whose files are inside an archive; Music's follow-up hands it on: the
 * release goes on the album's blocklist with the import's words and the
 * grab closes.  No notice is made for it, and the album's page says why.
 */
static void
test_refused_none(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *download = NULL;
	g_autofree gchar *blocked = NULL;
	AxisAcquireFollowReport report;
	AxisTestReply reply;
	gint64 album;

	(void)data;
	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	download = q_text(fx, "INSERT INTO download (client_name, client_ref, protocol, source, release_name, module,"
		" state, size_bytes, done_bytes, client_path, volume_id, rel_path, sent_at, completed_at) VALUES ('Usenet',"
		" 'ref-refused', 'usenet', 'file', 'Bo Sample - Copperfen Nights (2019) [FLAC]', 'music', 'completed', 1000,"
		" 1000, '/data/downloads/refused', %" G_GINT64_FORMAT ", 'downloads/refused', now(), now()) RETURNING id",
		fx->volume_id);
	g_assert_nonnull(download);
	g_free(q_text(fx, "INSERT INTO music_grab (album_id, release_name, protocol, name_key, download_id, sent_at,"
		" completed_at) VALUES (%" G_GINT64_FORMAT ", 'Bo Sample - Copperfen Nights (2019) [FLAC]', 'usenet',"
		" 'bo sample copperfen nights', %s, now(), now()) RETURNING id", album, download));
	g_free(q_text(fx, "INSERT INTO import (module, owner_id, title_id, title_label, source_path, state, reason,"
		" reason_text, download_id, release_name, finished_at) SELECT 'music', a.id, a.title_id, 'Copperfen Nights',"
		" 'downloads/refused', 'dismissed', 'refused', '%s', %s, 'Bo Sample - Copperfen Nights (2019) [FLAC]', now()"
		" FROM music_album a WHERE a.id = %" G_GINT64_FORMAT " RETURNING id", REFUSED_TEXT, download, album));

	/* The follow-up hands it on: on the blocklist, the grab closed. */
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_music_run_follow(fx->music, &report, &error));
	g_assert_no_error(error);
	blocked = q_text(fx, "SELECT reason || ': ' || coalesce(reason_text, '') FROM music_blocklist WHERE album_id = %"
		G_GINT64_FORMAT, album);
	g_assert_nonnull(blocked);
	g_assert_true(g_str_has_prefix(blocked, "refused: "));
	assert_contains(blocked, "inside an archive (Copperfen Nights.zip)");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE close_reason = 'not_imported'"), ==, 1);

	/* No notice: nothing waits for a person. */
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "Copperfen Nights");
	assert_lacks(reply.body, "music.");
	axis_test_reply_clear(&reply);

	/* The album's page says why. */
	reply = album_page(fx, fx->admin, album);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "inside an archive (Copperfen Nights.zip)");
	assert_lacks(reply.body, "Waiting for you");
	save_page("album-refused.html", reply.body);
	axis_test_reply_clear(&reply);
}

/* ── Remove, and Remove and recycle its files (task 3.12) ──────── */

#define BO_FOLDER "Bo Sample/Copperfen Nights (2019)"

/*
 * Copperfen Nights with files in the Music folder "music": three songs
 * that Axis linked to its first three tracks, and in the same folder a song
 * it matched to no track (04 - Other.flac) and a cover, which are not the
 * album's.  Returns the album; *@root, the Music folder.
 */
static gint64
album_with_files(
	Fixture *fx,
	gint64  *root
){
	static const gchar *const names[] = { "01 - Song.flac", "02 - Song.flac", "03 - Song.flac", "04 - Other.flac",
		"cover.jpg" };
	g_autoptr(GError) error = NULL;
	g_autoptr(GArray) tracks = NULL;
	g_autofree gchar *dir = NULL;
	AxisScanResult *scan;
	gint64 album;
	guint i;

	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	tracks = tracks_of(fx, title_of(fx, AXIS_TEST_MB_B1));
	g_assert_cmpuint(tracks->len, >=, 3);
	*root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "music", AXIS_MEDIA_MUSIC);
	dir = g_strdup_printf("%s/music/" BO_FOLDER, fx->disk);
	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	for (i = 0; i < G_N_ELEMENTS(names); i++) {
		g_autofree gchar *path = g_build_filename(dir, names[i], NULL);

		g_assert_true(g_file_set_contents(path, "flac", -1, &error));
		g_assert_no_error(error);
	}
	scan = axis_test_library_scan(fx->t, *root);
	axis_scan_result_free(scan);
	g_free(q_text(fx, "UPDATE music_album SET root_id = %" G_GINT64_FORMAT ", folder = '" BO_FOLDER "' WHERE id = %"
		G_GINT64_FORMAT " RETURNING id", *root, album));
	for (i = 1; i <= 3; i++)
		g_free(q_text(fx, "INSERT INTO music_file (album_id, track_id, recording_id, file_id, format, codec) SELECT %"
			G_GINT64_FORMAT ", t.id, t.recording_id, lf.id, 'FLAC', 'flac' FROM meta_music_track t, library_file lf"
			" WHERE t.id = %" G_GINT64_FORMAT " AND lf.rel_path = '" BO_FOLDER "/%02u - Song.flac' RETURNING id", album,
			g_array_index(tracks, gint64, i - 1), i));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 3);
	/* (The files are moved, so the storage is not read-only.) */
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	return album;
}

/* Whether @name is in the album's folder on the disk. */
static gboolean
in_album_folder(
	Fixture     *fx,
	const gchar *name
){
	g_autofree gchar *path = g_strdup_printf("%s/music/" BO_FOLDER "/%s", fx->disk, name);

	return g_file_test(path, G_FILE_TEST_EXISTS);
}

/* Whether @name is in the recycle folder of the disk, where the write layer
 * puts a file of the album's folder. */
static gboolean
in_recycle(
	Fixture     *fx,
	const gchar *name
){
	g_autofree gchar *path = g_strdup_printf("%s/.axis-recycle/music/" BO_FOLDER "/%s", fx->disk, name);

	return g_file_test(path, G_FILE_TEST_EXISTS);
}

/* The page of Remove and recycle its files, as an administrator sees it. */
static AxisTestReply
recycle_page(
	Fixture *fx,
	gint64   album
){
	g_autofree gchar *path = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/remove-files", album);

	return get_as(fx, fx->admin, path);
}

/* Remove and recycle its files posted with @digest, from its page. */
static AxisTestReply
recycle_post(
	Fixture     *fx,
	gint64       album,
	const gchar *digest
){
	g_autofree gchar *path = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/remove-files", album);
	g_autofree gchar *form = g_strdup_printf("confirm=yes&digest=%s", digest);

	return post_as(fx, fx->admin, path, path, form);
}

/* The digest that the page of Remove and recycle its files carries now. */
static gchar *
recycle_digest(
	Fixture *fx,
	gint64   album
){
	AxisTestReply reply = recycle_page(fx, album);
	gchar *digest;

	g_assert_cmpuint(reply.status, ==, 200);
	digest = value_named(reply.body, "digest");
	axis_test_reply_clear(&reply);
	g_assert_nonnull(digest);
	g_assert_cmpuint(strlen(digest), ==, 64);
	return digest;
}

/*
 * Task 3.41, spec (music): Removing an album with files.  Remove's page
 * says that the album's files stay where they are, in its folder, and has
 * two buttons of the danger kind: Remove, and Remove and recycle its files,
 * which opens its own page.  Remove removes the album from Music and
 * leaves every file where it is, the album's songs and the files beside
 * them.  (An album without files has no second button:
 * /web/music/album-actions.)
 */
static void
test_remove_keeps_files(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *remove = NULL;
	g_autofree gchar *href = NULL;
	AxisTestReply reply;
	gint64 album;
	gint64 root;

	(void)data;
	album = album_with_files(fx, &root);
	remove = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/remove", album);
	href = g_strdup_printf("href=\"/music/albums/%" G_GINT64_FORMAT "/remove-files\"", album);
	reply = get_as(fx, fx->admin, remove);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Copperfen Nights is removed from Music: Axis stops looking after it. Its 3 audio files "
		"stay where they are, in " BO_FOLDER " in music: nothing is deleted.");
	assert_contains(reply.body, "To remove it and move those files to the recycle folder of their disk as well, "
		"select Remove and recycle its files.");
	assert_contains(reply.body, ">Remove</button>");
	assert_contains(reply.body, href);
	assert_contains(reply.body, ">Remove and recycle its files<");
	assert_contains(reply.body, "Keep it, and go back to the album");
	assert_csp_clean(reply.body);
	save_page("remove-with-files.html", reply.body);
	axis_test_reply_clear(&reply);

	reply = post_as(fx, fx->admin, remove, remove, "confirm=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=removed");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 0);
	/* Every file stays, and so does its row in the index. */
	g_assert_true(in_album_folder(fx, "01 - Song.flac"));
	g_assert_true(in_album_folder(fx, "02 - Song.flac"));
	g_assert_true(in_album_folder(fx, "03 - Song.flac"));
	g_assert_true(in_album_folder(fx, "04 - Other.flac"));
	g_assert_true(in_album_folder(fx, "cover.jpg"));
	g_assert_false(in_recycle(fx, "01 - Song.flac"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_file WHERE state = 'present'"), ==, 5);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	/* Its page of Remove and recycle its files is gone with it. */
	reply = recycle_page(fx, album);
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
}

/* Nothing went anywhere: the album is in Music with "Get this album" on,
 * its 3 songs are linked and in their folder, the recycle folder is empty
 * and the history tells of no file. */
static void
assert_nothing_moved(Fixture *fx)
{
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE get_missing"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 3);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind IN ('removed', 'copy_deleted')"), ==, 0);
	g_assert_false(in_recycle(fx, "01 - Song.flac"));
	g_assert_false(in_recycle(fx, "02 - Song.flac"));
	g_assert_false(in_recycle(fx, "03 - Song.flac"));
}

/*
 * Tasks 3.12 and 3.42, spec (music): Removing an album and its files.  The
 * page says before anything moves how many files of which album go, that
 * they go to the recycle folder of their disk and for how long it keeps
 * them (as set), the files of the folder that Axis did not match to the
 * album's songs, which stay, and that the album is removed from Music.  A
 * file with another name on its disk is never moved, and the page says so
 * with no button.  A page whose files changed since it was drawn is shown
 * again, nothing moved.  Confirmed, only the album's songs go to the
 * recycle folder, with their recycle rows; the song Axis did not match and
 * the cover stay, and so does the folder; the album is removed, with one
 * event in its history.  A second press finds no album and moves nothing.
 */
static void
test_remove_and_files(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *fresh = NULL;
	g_autofree gchar *event = NULL;
	AxisTestReply reply;
	gint64 album;
	gint64 root;

	(void)data;
	album = album_with_files(fx, &root);
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_RETENTION, "5d", &error));
	g_assert_no_error(error);

	/* The page: what goes, where, for how long (the setting), what stays. */
	reply = recycle_page(fx, album);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Remove this album and recycle its files?");
	assert_contains(reply.body, "Axis moves the 3 audio files of Copperfen Nights by Bo Sample (");
	assert_contains(reply.body, "), from " BO_FOLDER " in music, to the recycle folder of their disk (.axis-recycle at "
		"its top). It keeps them there for 5 days, then deletes them for good. Until then, an administrator can put "
		"them back from Recycled duplicates, as files of no album.");
	assert_contains(reply.body, "The files: 01 - Song.flac, 02 - Song.flac and 03 - Song.flac.");
	assert_contains(reply.body, "2 other files in that folder stay where they are, because Axis did not link them to "
		"this album&#39;s songs: ");
	assert_contains(reply.body, "04 - Other.flac");
	assert_contains(reply.body, "cover.jpg");
	assert_contains(reply.body, "Axis moves only the files it linked to this album&#39;s songs, and the folder stays.");
	assert_contains(reply.body, "Copperfen Nights is removed from Music, as Remove removes it");
	assert_contains(reply.body, "and no follow of an artist adds it again.");
	/* When recognition adds it again: of the two that stay, one is audio. */
	assert_contains(reply.body, "1 of the files that stay is an audio file. At the next scan Axis looks at its folder "
		"again, and if it recognizes it as this album, it adds the album to Music again.");
	assert_contains(reply.body, "When a file is put back from Recycled duplicates, Axis looks at its folder again, and "
		"may add the album to Music again. An album added in one of these ways has Get this album off, so Axis "
		"downloads nothing for it.");
	assert_lacks(reply.body, "second copy");
	assert_contains(reply.body, "Before the first file moves, Axis switches Get this album off, so that it never "
		"downloads these songs again if it has to stop part-way.");
	assert_contains(reply.body, "If a file is not where Axis recorded it, nothing is moved.");
	assert_contains(reply.body, ">Remove and recycle its files</button>");
	assert_contains(reply.body, "Keep the album and its files");
	assert_contains(reply.body, "button-danger");
	assert_csp_clean(reply.body);
	save_page("remove-files.html", reply.body);
	digest = value_named(reply.body, "digest");
	axis_test_reply_clear(&reply);
	g_assert_nonnull(digest);
	/* The digest is what the action reads again: the same now. */
	fresh = recycle_digest(fx, album);
	g_assert_cmpstr(fresh, ==, digest);

	/* A file with another name on its disk: never moved, no button. */
	axis_test_db_exec(fx->t->db, "UPDATE library_file SET nlink = 2 WHERE rel_path = '" BO_FOLDER "/02 - Song.flac'");
	reply = recycle_page(fx, album);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Axis cannot do this now: 1 of these files has another name on its disk");
	assert_lacks(reply.body, ">Remove and recycle its files</button>");
	axis_test_reply_clear(&reply);
	/* Posted all the same, with the digest of now: refused, nothing moved. */
	{
		g_autoptr(AxisMusicRemoval) now = NULL;

		g_assert_true(axis_music_removal_read(fx->music, album, &now, &error));
		g_assert_no_error(error);
		reply = recycle_post(fx, album, now->digest);
		g_assert_cmpuint(reply.status, ==, 409);
		assert_contains(reply.body, "A file of this album has another name on its disk (a hard link");
		axis_test_reply_clear(&reply);
		assert_nothing_moved(fx);
	}
	axis_test_db_exec(fx->t->db, "UPDATE library_file SET nlink = 1 WHERE rel_path = '" BO_FOLDER "/02 - Song.flac'");

	/* A second name made since the last scan: found on the disk, and
	 * nothing is moved, the files before it neither. */
	{
		g_autofree gchar *path = g_strdup_printf("%s/music/" BO_FOLDER "/03 - Song.flac", fx->disk);
		g_autofree gchar *other = g_strdup_printf("%s/seeding.flac", fx->disk);

		g_assert_cmpint(link(path, other), ==, 0);
		reply = recycle_post(fx, album, digest);
		g_assert_cmpuint(reply.status, ==, 409);
		assert_contains(reply.body, "Nothing went to the recycle folder, and the album stays in Music: the file has "
			"another name on its disk (a hard link");
		axis_test_reply_clear(&reply);
		assert_nothing_moved(fx);
		g_assert_cmpint(g_unlink(other), ==, 0);
	}

	/* The set changed between the page and the press: a song filed into
	 * the folder since.  The page is shown again as it is now, and nothing
	 * moves. */
	{
		g_autoptr(GArray) tracks = tracks_of(fx, title_of(fx, AXIS_TEST_MB_B1));
		g_autofree gchar *path = g_strdup_printf("%s/music/" BO_FOLDER "/05 - Song.flac", fx->disk);
		AxisScanResult *scan;

		g_assert_cmpuint(tracks->len, >=, 4);
		g_assert_true(g_file_set_contents(path, "flac", -1, &error));
		g_assert_no_error(error);
		scan = axis_test_library_scan(fx->t, root);
		axis_scan_result_free(scan);
		g_free(q_text(fx, "INSERT INTO music_file (album_id, track_id, recording_id, file_id, format, codec) SELECT %"
			G_GINT64_FORMAT ", t.id, t.recording_id, lf.id, 'FLAC', 'flac' FROM meta_music_track t, library_file lf"
			" WHERE t.id = %" G_GINT64_FORMAT " AND lf.rel_path = '" BO_FOLDER "/05 - Song.flac' RETURNING id", album,
			g_array_index(tracks, gint64, 3)));
	}
	reply = recycle_post(fx, album, digest);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "What removing this album with its files does changed since this page was drawn, so "
		"nothing was moved");
	assert_contains(reply.body, "Axis moves the 4 audio files of Copperfen Nights by Bo Sample");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 1);
	g_assert_true(in_album_folder(fx, "01 - Song.flac"));
	g_assert_true(in_album_folder(fx, "05 - Song.flac"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	/* A digest that is not one is not a confirmation. */
	{
		g_autofree gchar *path = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/remove-files", album);

		reply = post_as(fx, fx->admin, path, path, "confirm=yes&digest=short");
		g_assert_cmpuint(reply.status, ==, 400);
		axis_test_reply_clear(&reply);
		reply = post_as(fx, fx->admin, path, path, "digest=0123456789abcdef0123456789abcdef"
			"0123456789abcdef0123456789abcdef");
		g_assert_cmpuint(reply.status, ==, 400);
		axis_test_reply_clear(&reply);
	}

	/* Confirmed, as the page is now: the album's 4 songs go, and nothing
	 * else. */
	g_free(digest);
	digest = recycle_digest(fx, album);
	reply = recycle_post(fx, album, digest);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=removed-recycled");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 0);
	g_assert_false(in_album_folder(fx, "01 - Song.flac"));
	g_assert_false(in_album_folder(fx, "05 - Song.flac"));
	g_assert_true(in_recycle(fx, "01 - Song.flac"));
	g_assert_true(in_recycle(fx, "02 - Song.flac"));
	g_assert_true(in_recycle(fx, "03 - Song.flac"));
	g_assert_true(in_recycle(fx, "05 - Song.flac"));
	/* The song Axis did not match, and the cover, stay; so does the folder. */
	g_assert_true(in_album_folder(fx, "04 - Other.flac"));
	g_assert_true(in_album_folder(fx, "cover.jpg"));
	g_assert_false(in_recycle(fx, "04 - Other.flac"));
	g_assert_false(in_recycle(fx, "cover.jpg"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_file WHERE state = 'present'"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle WHERE remove_after IS NOT NULL"), ==, 4);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 0);
	/* One event in its history, which keeps its name; no notice. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'removed'"
		" AND title_label = 'Copperfen Nights by Bo Sample'"), ==, 1);
	event = q_text(fx, "SELECT text FROM music_event WHERE kind = 'removed'");
	g_assert_cmpstr(event, ==, "Removed from Music with its files: 4 audio files went to the recycle folder of their "
		"disk. Its details stay known.");
	reply = get_as(fx, fx->admin, "/music?done=removed-recycled");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Removed with its files: Axis does not manage that album any more");
	axis_test_reply_clear(&reply);

	/* A second press: no album, nothing moved. */
	reply = recycle_post(fx, album, digest);
	g_assert_cmpuint(reply.status, ==, 404);
	assert_contains(reply.body, "Axis no longer manages this album.");
	axis_test_reply_clear(&reply);
	g_assert_true(in_album_folder(fx, "04 - Other.flac"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle"), ==, 4);
}

/* The name of the album's @n'th song (from 0) in the order they go. */
static gchar *
song_going(
	Fixture *fx,
	guint    n
){
	gchar *name = q_text(fx, "SELECT substr(lf.rel_path, %u) FROM music_file f JOIN library_file lf ON lf.id = f.file_id"
		" ORDER BY lf.id OFFSET %u LIMIT 1", (guint)strlen(BO_FOLDER) + 2, n);

	g_assert_nonnull(name);
	return name;
}

/*
 * Task 3.12: a file that cannot be moved.  Axis moves the album's songs one
 * at a time, in the order of its page.  The last song becomes another file
 * once the second has moved (the look before the first move saw it whole):
 * the run stops there, what went stays in the recycle folder, the album
 * stays in Music with the rest, and the reply ("Partly recycled") and its
 * history say what went, what stays and why.  "Get this album" was off, and
 * that committed, before the first file moved, so that nothing downloads
 * the songs again however the run ends (review of pull request 226, finding
 * 1): the schedule searches for nothing.
 */
static void
test_remove_and_files_stops(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *first = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *third = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *event = NULL;
	AxisMusicScheduleReport due;
	AxisTestReply reply;
	MoveHook hook;
	gint64 album;
	gint64 root;

	(void)data;
	album = album_with_files(fx, &root);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE get_missing"), ==, 1);
	digest = recycle_digest(fx, album);
	first = song_going(fx, 0);
	second = song_going(fx, 1);
	third = song_going(fx, 2);
	memset(&hook, 0, sizeof(hook));
	hook.fx = fx;
	hook.at = 2;
	hook.on = -1;
	hook.replace = g_strdup_printf("%s/music/" BO_FOLDER "/%s", fx->disk, third);
	axis_import_set_hook(fx->import, move_hook, &hook);
	reply = recycle_post(fx, album, digest);
	axis_import_set_hook(fx->import, NULL, NULL);
	g_free(hook.replace);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Partly recycled");
	assert_contains(reply.body, "2 of the 3 audio files of Copperfen Nights went to the recycle folder of their disk, and "
		"the other 1 stays where it is. The album stays in Music, with Get this album off, so that Axis does not "
		"download the songs that went again. Axis stopped there: the file on disk is not the one the library records");
	assert_lacks(reply.body, "Not removed");
	assert_lacks(reply.body, "look again..");
	axis_test_reply_clear(&reply);
	/* Off already when the first file had moved, whatever came after. */
	g_assert_cmpint(g_atomic_int_get(&hook.on), ==, 0);
	g_assert_true(in_recycle(fx, first));
	g_assert_true(in_recycle(fx, second));
	g_assert_false(in_album_folder(fx, second));
	g_assert_true(in_album_folder(fx, third));
	g_assert_false(in_recycle(fx, third));
	g_assert_true(in_album_folder(fx, "04 - Other.flac"));
	/* The album stays, with the rest of its songs, and its history says
	 * what happened. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE NOT get_missing"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept'"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'removed'"), ==, 0);
	event = q_text(fx, "SELECT text FROM music_event WHERE kind = 'copy_deleted'");
	g_assert_nonnull(event);
	g_assert_true(g_str_has_prefix(event, "Remove and recycle its files stopped part-way: 2 of the 3 audio files of "
		"this album went to the recycle folder of their disk, and the other 1 stays where it is. The album stays in "
		"Music, with Get this album off, so that Axis does not download the songs that went again. Axis stopped "
		"there: "));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'changed' AND text LIKE 'Get this album"
		" was switched off by Remove and recycle its files%'"), ==, 1);
	memset(&due, 0, sizeof(due));
	g_assert_true(axis_music_run_schedule(fx->music, &due, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(due.due, ==, 0);
}

/*
 * (Review of pull request 226, finding 2.)  The action's database connection
 * is lost once the second file has moved: its transaction, with the first
 * file's record, is gone.  Each file's record is made again on a connection
 * of its own, the history is written, and the person reads what went and
 * what did not, not only that something went wrong.
 */
static void
test_remove_and_files_database_lost(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *first = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *third = NULL;
	g_autofree gchar *digest = NULL;
	AxisTestReply reply;
	MoveHook hook;
	gint64 album;
	gint64 root;

	(void)data;
	album = album_with_files(fx, &root);
	digest = recycle_digest(fx, album);
	first = song_going(fx, 0);
	second = song_going(fx, 1);
	third = song_going(fx, 2);
	memset(&hook, 0, sizeof(hook));
	hook.fx = fx;
	hook.at = 2;
	hook.lose = TRUE;
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*duplicates: a file was moved into the recycle folder*");
	axis_import_set_hook(fx->import, move_hook, &hook);
	reply = recycle_post(fx, album, digest);
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Partly recycled");
	assert_contains(reply.body, "2 of the 3 audio files of Copperfen Nights went to the recycle folder of their disk, and "
		"the other 1 stays where it is. The album stays in Music, with Get this album off");
	assert_contains(reply.body, "The database failed before the album was removed (");
	assert_contains(reply.body, "To remove it, select Remove on its page.");
	axis_test_reply_clear(&reply);
	g_assert_true(in_recycle(fx, first));
	g_assert_true(in_recycle(fx, second));
	g_assert_true(in_album_folder(fx, third));
	/* Both files' records are whole, and the history is told. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND remove_after IS NOT"
		" NULL"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_file WHERE state = 'present'"), ==, 3);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE NOT get_missing"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'copy_deleted' AND text LIKE 'Remove and"
		" recycle its files could not be finished: 2 of the 3 audio files of this album went to the recycle folder%'"),
		==, 1);
}

/*
 * (Review of pull request 226, finding 2.)  Every file went, and the commit
 * that removes the album fails: the files' records and the history are
 * written all the same, the reply says that all of them went and that the
 * album is still in Music, and Remove then removes it.
 */
static void
test_remove_and_files_commit_fails(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *digest = NULL;
	g_autofree gchar *remove = NULL;
	AxisTestReply reply;
	gint64 album;
	gint64 root;

	(void)data;
	album = album_with_files(fx, &root);
	digest = recycle_digest(fx, album);
	axis_test_db_exec(fx->t->db, "CREATE FUNCTION test_no_removal() RETURNS trigger LANGUAGE plpgsql AS"
		" $$ BEGIN RAISE EXCEPTION 'the test fails this commit'; END $$");
	axis_test_db_exec(fx->t->db, "CREATE CONSTRAINT TRIGGER test_no_removal AFTER DELETE ON music_album"
		" DEFERRABLE INITIALLY DEFERRED FOR EACH ROW EXECUTE FUNCTION test_no_removal()");
	reply = recycle_post(fx, album, digest);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Partly recycled");
	assert_contains(reply.body, "All 3 audio files of Copperfen Nights went to the recycle folder of their disk. The album "
		"stays in Music, with Get this album off, so that Axis does not download the songs that went again. The "
		"database failed before the album was removed (");
	axis_test_reply_clear(&reply);
	g_assert_true(in_recycle(fx, "01 - Song.flac"));
	g_assert_true(in_recycle(fx, "02 - Song.flac"));
	g_assert_true(in_recycle(fx, "03 - Song.flac"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND remove_after IS NOT"
		" NULL"), ==, 3);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle"), ==, 3);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_file WHERE state = 'present'"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE NOT get_missing"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'removed'"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'copy_deleted' AND text LIKE 'Remove and"
		" recycle its files could not be finished: All 3 audio files of this album went%'"), ==, 1);

	axis_test_db_exec(fx->t->db, "DROP TRIGGER test_no_removal ON music_album");
	remove = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/remove", album);
	reply = post_as(fx, fx->admin, remove, remove, "confirm=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 0);
}

/*
 * (Review of pull request 226, finding 3.)  The album's folder was renamed
 * since the last scan, and then only one song: the files are not found
 * where Axis recorded them, which is not that they are gone.  Nothing is
 * moved, the album stays with its switch as it was, nothing is said to be
 * in the recycle folder, and the reply says to scan the library first.
 */
static void
test_remove_and_files_not_found(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *digest = NULL;
	g_autofree gchar *folder = NULL;
	g_autofree gchar *renamed = NULL;
	g_autofree gchar *song = NULL;
	g_autofree gchar *song_renamed = NULL;
	AxisTestReply reply;
	gint64 album;
	gint64 root;

	(void)data;
	album = album_with_files(fx, &root);
	digest = recycle_digest(fx, album);
	folder = g_strdup_printf("%s/music/" BO_FOLDER, fx->disk);
	renamed = g_strdup_printf("%s/music/Bo Sample/Copperfen Nights", fx->disk);
	g_assert_cmpint(g_rename(folder, renamed), ==, 0);
	reply = recycle_post(fx, album, digest);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Not removed");
	assert_contains(reply.body, "3 of the 3 audio files of Copperfen Nights were not found where Axis recorded them: "
		"01 - Song.flac, 02 - Song.flac and 03 - Song.flac. A file or its folder may have been renamed, moved or deleted "
		"since the last scan. Nothing was moved, and the album stays in Music. Let Axis look at the disk again first: "
		"scan the library, then open this page again.");
	assert_lacks(reply.body, "Partly recycled");
	assert_lacks(reply.body, "in the recycle folder");
	axis_test_reply_clear(&reply);
	assert_nothing_moved(fx);
	g_assert_cmpint(g_rename(renamed, folder), ==, 0);

	/* One song renamed: the others do not go either. */
	song = g_strdup_printf("%s/02 - Song.flac", folder);
	song_renamed = g_strdup_printf("%s/02 Song.flac", folder);
	g_assert_cmpint(g_rename(song, song_renamed), ==, 0);
	reply = recycle_post(fx, album, digest);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "1 of the 3 audio files of Copperfen Nights was not found where Axis recorded it: 02 - "
		"Song.flac.");
	axis_test_reply_clear(&reply);
	assert_nothing_moved(fx);
	g_assert_true(in_album_folder(fx, "01 - Song.flac"));
	g_assert_true(in_album_folder(fx, "03 - Song.flac"));
}

/*
 * (Review of pull request 226, findings 4 and 6.)  The page counts the
 * files of the folders below the album's, tells the audio files among those
 * that stay and names a second copy, both of which can bring the album
 * back; and says that there is no other file only when the index has none.
 */
static void
test_remove_and_files_page(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *scans = NULL;
	g_autofree gchar *picture = NULL;
	g_autofree gchar *near = NULL;
	AxisScanResult *scan;
	AxisTestReply reply;
	gint64 album;
	gint64 root;

	(void)data;
	album = album_with_files(fx, &root);
	/* Only a picture in a folder below it, and a folder whose name begins
	 * as the album's. */
	axis_test_db_exec(fx->t->db, "DELETE FROM library_file WHERE rel_path IN ('" BO_FOLDER "/04 - Other.flac',"
		" '" BO_FOLDER "/cover.jpg')");
	reply = recycle_page(fx, album);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "As of its last scan, Axis knows of no other file in that folder, and the folder stays, "
		"even when it is left empty.");
	assert_lacks(reply.body, "Nothing else is in");
	assert_lacks(reply.body, "of the files that stay");
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *other = g_strdup_printf("%s/music/" BO_FOLDER "/04 - Other.flac", fx->disk);
		g_autofree gchar *cover = g_strdup_printf("%s/music/" BO_FOLDER "/cover.jpg", fx->disk);

		g_assert_cmpint(g_unlink(other), ==, 0);
		g_assert_cmpint(g_unlink(cover), ==, 0);
	}
	scans = g_strdup_printf("%s/music/" BO_FOLDER "/Scans", fx->disk);
	near = g_strdup_printf("%s/music/" BO_FOLDER " live", fx->disk);
	g_assert_cmpint(g_mkdir_with_parents(scans, 0755), ==, 0);
	g_assert_cmpint(g_mkdir_with_parents(near, 0755), ==, 0);
	picture = g_build_filename(scans, "page 1.jpg", NULL);
	g_assert_true(g_file_set_contents(picture, "jpg", -1, &error));
	g_free(picture);
	picture = g_build_filename(near, "not in it.jpg", NULL);
	g_assert_true(g_file_set_contents(picture, "jpg", -1, &error));
	scan = axis_test_library_scan(fx->t, root);
	axis_scan_result_free(scan);
	g_free(q_text(fx, "INSERT INTO music_disk_unit (root_id, kind, path, shown, files, stamp, state, code, album_id)"
		" VALUES (%" G_GINT64_FORMAT ", 'album', 'Bo Sample/Copperfen Nights MP3', 'Bo Sample/Copperfen Nights MP3', 3,"
		" repeat('0', 64), 'sure', 'second_copy', %" G_GINT64_FORMAT ") RETURNING id", root, album));
	reply = recycle_page(fx, album);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "1 other file in that folder stays where it is, because Axis did not link it to this "
		"album&#39;s songs: Scans/page 1.jpg.");
	assert_lacks(reply.body, "not in it.jpg");
	assert_lacks(reply.body, "Axis knows of no other file");
	assert_lacks(reply.body, "of the files that stay");
	assert_contains(reply.body, "A second copy of this album stays, in Bo Sample/Copperfen Nights MP3 in music. When Axis "
		"recognizes that folder again, for example after a file there changes, it adds the album to Music again.");
	assert_contains(reply.body, "has Get this album off, so Axis downloads nothing for it.");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);

	/* Songs at the top of the Music folder: the rest of the library is
	 * below it, and is neither listed nor denied. */
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET folder = NULL");
	axis_test_db_exec(fx->t->db, "UPDATE library_file SET rel_path = regexp_replace(rel_path, '^.*/', '')"
		" WHERE id IN (SELECT file_id FROM music_file)");
	reply = recycle_page(fx, album);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "from the top of music, to the recycle folder");
	assert_contains(reply.body, "Axis knows of no other file right in that folder");
	assert_lacks(reply.body, "page 1.jpg");
	axis_test_reply_clear(&reply);
}

/*
 * (Review of pull request 226, "The tests".)  While an import or a download
 * of the album is open, its page has no button, and a post is refused with
 * nothing moved.
 */
static void
test_remove_and_files_open(Fixture *fx, gconstpointer data)
{
	static const gchar *const opened[] = {
		"INSERT INTO music_grab (album_id, release_name, protocol, name_key, sent_at) SELECT id, 'Bo Sample - Copperfen"
		" Nights (2019) [FLAC]', 'usenet', 'bo sample copperfen nights', now() FROM music_album",
		"INSERT INTO import (module, owner_id, title_id, title_label, source_path, state) SELECT 'music', id, title_id,"
		" 'Copperfen Nights', 'downloads/made-up', 'waiting' FROM music_album"
	};
	static const gchar *const closed[] = { "DELETE FROM music_grab", "DELETE FROM import" };
	g_autofree gchar *digest = NULL;
	AxisTestReply reply;
	gint64 album;
	gint64 root;
	guint i;

	(void)data;
	album = album_with_files(fx, &root);
	digest = recycle_digest(fx, album);
	for (i = 0; i < G_N_ELEMENTS(opened); i++) {
		axis_test_db_exec(fx->t->db, opened[i]);
		reply = recycle_page(fx, album);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "Axis cannot do this now: an import or a download of this album is open");
		assert_lacks(reply.body, ">Remove and recycle its files</button>");
		axis_test_reply_clear(&reply);
		reply = recycle_post(fx, album, digest);
		g_assert_cmpuint(reply.status, ==, 409);
		assert_contains(reply.body, "Not removed");
		assert_contains(reply.body, "An import or a download of this album is open");
		axis_test_reply_clear(&reply);
		assert_nothing_moved(fx);
		axis_test_db_exec(fx->t->db, closed[i]);
	}
}

/*
 * (Review of pull request 226, findings 5 and 8.)  The time the recycle
 * folder keeps a file is part of what was confirmed: set to nothing between
 * the page and the press, nothing is moved, and the page is shown again
 * with what happens now.  Then Remove's page, the page and the answer all
 * say that the files are deleted for good.
 */
static void
test_remove_and_files_kept_time(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *remove = NULL;
	AxisTestReply reply;
	gint64 album;
	gint64 root;

	(void)data;
	album = album_with_files(fx, &root);
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_RETENTION, "5d", &error));
	g_assert_no_error(error);
	digest = recycle_digest(fx, album);
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_RETENTION, "0", &error));
	g_assert_no_error(error);
	reply = recycle_post(fx, album, digest);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "What removing this album with its files does changed since this page was drawn");
	assert_contains(reply.body, "which keeps nothing now (import.recycle_retention is 0), so they are deleted for good at "
		"its next cleanup.");
	assert_contains(reply.body, ">Remove and delete its files for good</button>");
	assert_lacks(reply.body, "put back from Recycled duplicates");
	axis_test_reply_clear(&reply);
	assert_nothing_moved(fx);

	remove = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/remove", album);
	reply = get_as(fx, fx->admin, remove);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "To remove it and delete those files for good as well, select Remove and delete its files "
		"for good: the recycle folder keeps nothing now");
	assert_contains(reply.body, ">Remove and delete its files for good<");
	assert_lacks(reply.body, "Remove and recycle its files");
	axis_test_reply_clear(&reply);

	g_free(digest);
	digest = recycle_digest(fx, album);
	reply = recycle_post(fx, album, digest);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=removed-deleted");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 0);
	reply = get_as(fx, fx->admin, "/music?done=removed-deleted");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "are deleted for good at its next cleanup.");
	axis_test_reply_clear(&reply);
}

/*
 * (Review of pull request 226, finding 7.)  The migration
 * 20261227080000_music_import_folder_tags repairs a row of
 * music_artist_folder that an import wrote with the catalogue's id of its
 * artist where the column names the artist's row in Music: it is told by
 * its folder's name, moved to the artist it is named after, and no other
 * row is touched.
 */
static void
test_artist_folders_repaired(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *migration = NULL;
	g_autofree gchar *rows = NULL;
	g_autoptr(GError) error = NULL;
	const gchar *repair;
	gint64 root;

	(void)data;
	root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "music", AXIS_MEDIA_MUSIC);
	/* The catalogue's artists 1001 to 1004, and their rows in Music in
	 * another order, so that 1001 is Ada Example's row there. */
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_music_artist (id, mbid, name) OVERRIDING SYSTEM VALUE VALUES"
		" (1001, 'a9000000-0000-4000-8000-000000000001', 'Bo Sample Two'),"
		" (1002, 'a9000000-0000-4000-8000-000000000002', 'Ada Example Two'),"
		" (1003, 'a9000000-0000-4000-8000-000000000003', 'Made/Up'),"
		" (1004, 'a9000000-0000-4000-8000-000000000004', 'Mira Placeholder Two')");
	axis_test_db_exec(fx->t->db, "INSERT INTO music_artist (id, artist_id, profile_id) OVERRIDING SYSTEM VALUE"
		" SELECT x.id, x.artist_id, (SELECT min(id) FROM music_profile) FROM (VALUES (1001, 1002), (1002, 1001),"
		" (1003, 1003), (1004, 1004)) AS x (id, artist_id)");
	/* 1001: written by the old import for Bo.  1003: named otherwise than
	 * the artist, as a safe name is.  1004: right. */
	g_free(q_text(fx, "INSERT INTO music_artist_folder (artist_id, root_id, folder) VALUES (1001, %" G_GINT64_FORMAT
		", 'Rock/Bo Sample Two'), (1003, %" G_GINT64_FORMAT ", 'Made-Up'), (1004, %" G_GINT64_FORMAT
		", 'mira placeholder two') RETURNING id", root, root, root));
	g_assert_true(g_file_get_contents("data/migrations/20261227080000_music_import_folder_tags.sql", &migration, NULL,
		&error));
	g_assert_no_error(error);
	repair = strstr(migration, "\nINSERT INTO music_artist_folder ");
	g_assert_nonnull(repair);
	axis_test_db_exec(fx->t->db, repair);
	rows = q_text(fx, "SELECT string_agg(artist_id || ' ' || folder, ', ' ORDER BY artist_id) FROM music_artist_folder");
	g_assert_cmpstr(rows, ==, "1002 Rock/Bo Sample Two, 1003 Made-Up, 1004 mira placeholder two");
}

/*
 * (Review of pull request 239, finding 2, for Remove and recycle its files.)
 * A song that goes, or a file of a second copy that the page says stays,
 * changed after the page was drawn, and scanned: nothing is moved, and the
 * page is shown again.
 */
static void
test_remove_and_files_changed(Fixture *fx, gconstpointer data)
{
	static const gchar *const changed[] = { "A Folder", "B Folder" };
	g_autofree gchar *own = NULL;
	g_autofree gchar *second = NULL;
	gint64 album;
	guint i;

	(void)data;
	album = copies_to_delete(fx, &own, &second);
	for (i = 0; i < G_N_ELEMENTS(changed); i++) {
		g_autofree gchar *digest = recycle_digest(fx, album);
		g_autofree gchar *song = song_path(fx, changed[i], 1);
		AxisTestReply reply;

		touch_at(song, 1000000000);
		scan_music(fx);
		reply = recycle_post(fx, album, digest);
		g_assert_cmpuint(reply.status, ==, 409);
		assert_contains(reply.body, "What removing this album with its files does changed since this page was drawn, so "
			"nothing was moved");
		axis_test_reply_clear(&reply);
		assert_copies_whole(fx);
	}
}

/* (Review of pull request 239, finding 3, for Remove and recycle its
 * files.)  One at a time; and a song that went meanwhile keeps the switch
 * off. */
static void
test_remove_and_files_two_presses(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *digest = NULL;
	gint64 album;
	gint64 root;

	(void)data;
	album = album_with_files(fx, &root);
	digest = recycle_digest(fx, album);
	two_presses(fx, album, NULL, digest, 3);
}

static void
test_remove_and_files_gone_meanwhile(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *digest = NULL;
	AxisTestReply reply;
	gint64 album;
	gint64 root;

	(void)data;
	album = album_with_files(fx, &root);
	digest = recycle_digest(fx, album);
	axis_music_set_moving_hook(fx->music, recycled_meanwhile, fx);
	reply = recycle_post(fx, album, digest);
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE get_missing"), ==, 0);
}

/* (Review of pull request 239, finding 5, for Remove and recycle its
 * files.)  The answer to the switch's commit lost, and then a switch that
 * cannot be put back. */
static void
test_remove_and_files_stays_off(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *digest = NULL;
	AxisTestReply reply;
	gint64 album;
	gint64 root;

	(void)data;
	album = album_with_files(fx, &root);
	digest = recycle_digest(fx, album);
	answer_lost(fx, album, NULL, digest);
	break_after_switch(fx);
	reply = recycle_post(fx, album, digest);
	assert_off_and_said(fx, album, &reply, "Remove and recycle its files");
}

/* ── Tag plans (stage 6, task 8.5) ──────────────────────────────── */

#define TAG_PLANS "SELECT count(*) FROM music_tag_plan"
#define TAG_JOBS  "SELECT count(*) FROM job WHERE kind = 'music.tags_compare'"

static void
set_read_only(
	Fixture  *fx,
	gboolean  on
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, on ? "true" : "false", &error));
	g_assert_no_error(error);
}

/* @n albums by Bo Sample, "Paper Album 1" and on, of two songs each in a Music
 * folder: rows alone, no file on disk.  Nothing runs the jobs.  Read-only
 * storage is off. */
static void
paper_albums(
	Fixture *fx,
	guint    n
){
	const gint64 root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "music", AXIS_MEDIA_MUSIC);
	g_autofree gchar *sql = g_strdup_printf(
		"INSERT INTO meta_music_artist (mbid, name) VALUES ('33333333-0000-4000-8000-000000000001', 'Bo Sample');"
		"INSERT INTO meta_title (kind, provider, provider_id, title, year) SELECT 'album', 'musicbrainz',"
		" '66666666-0000-4000-8000-' || lpad(n::text, 12, '0'), 'Paper Album ' || n, 2018 FROM generate_series(1, %u) n;"
		"INSERT INTO meta_music_group (title_id, primary_type, releases_fetched_at, releases_whole) SELECT id, 'album',"
		" now(), true FROM meta_title WHERE provider_id LIKE '66666666-%%';"
		"INSERT INTO meta_music_credit (title_id, artist_id, position) SELECT t.id, a.id, 0 FROM meta_title t,"
		" meta_music_artist a WHERE t.provider_id LIKE '66666666-%%';"
		"INSERT INTO music_album (title_id, profile_id) SELECT id, (SELECT min(id) FROM music_profile) FROM meta_title"
		" WHERE provider_id LIKE '66666666-%%' ORDER BY id;"
		"INSERT INTO library_file (root_id, volume_id, rel_path, kind, size, mtime_sec, mtime_nsec, ctime_sec, ctime_nsec,"
		" inode, nlink, pinned, pinned_links, pinned_downloads, state, first_seen_generation, last_seen_generation,"
		" changed_generation, changed) SELECT %" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", 'Bo Sample/' || t.title || '/0' ||"
		" s || '.mp3', 'audio', 1000, 1600000000, 0, 1600000000, 0, 800000 + 10 * t.id + s, 1, false, false, false,"
		" 'present', 1, 1, 1, false FROM meta_title t, generate_series(1, 2) s WHERE t.provider_id LIKE '66666666-%%';"
		"INSERT INTO music_file (album_id, file_id, format, came) SELECT a.id, f.id, 'mp3', 'identify' FROM music_album a"
		" JOIN meta_title t ON t.id = a.title_id JOIN library_file f ON f.rel_path LIKE 'Bo Sample/' || t.title || '/%%'",
		n, root, fx->volume_id);

	switch_music(fx, TRUE);
	set_read_only(fx, FALSE);
	axis_test_db_exec(fx->t->db, sql);
}

static gint64
paper_album(
	Fixture *fx,
	guint    n
){
	g_autofree gchar *sql = g_strdup_printf("SELECT a.id FROM music_album a JOIN meta_title t ON t.id = a.title_id"
		" WHERE t.title = 'Paper Album %u'", n);

	return query_int(fx, sql);
}

/* A comparison as a press makes one: its number. */
static gint64
tag_plan(
	Fixture           *fx,
	AxisMusicFixScope  scope,
	gint64             id
){
	g_autoptr(GError) error = NULL;
	gint64 plan = 0;

	g_assert_true(axis_music_fix_plan(fx->music, scope, id, "alice", &plan, &error));
	g_assert_no_error(error);
	return plan;
}

/* What the comparison stores of every album of the last plan: song 1 changes
 * in five values, keeps one value and has one that is the same; song 2 has an
 * ID3v2.2 tag.  Its release is not certain, and 2 releases fit. */
static void
tags_compared(Fixture *fx)
{
	axis_test_db_exec(fx->t->db,
		"UPDATE music_tag_album SET state = 'planned', compared_at = now(), candidates = '{1,2}', candidates_whole = true;"
		"INSERT INTO music_tag_file (tag_album_id, music_file_id, library_file_id, root_id, rel_path, verdict, reason, inode,"
		" size, mtime_sec, mtime_nsec, ctime_sec, ctime_nsec, nlink, mode, uid, gid, region_sum, audio, id3_version, id3v1,"
		" apev2, apev2_keys, length_ms, track_length_ms, outlier, fields, track_writes)"
		" SELECT a.id, m.id, l.id, l.root_id, l.rel_path, CASE WHEN l.rel_path LIKE '%/01.mp3' THEN 'changes' ELSE 'left' END,"
		" CASE WHEN l.rel_path LIKE '%/02.mp3' THEN 'id3v22' END, 1, 1, 1, 0, 1, 0, 1, 420, 1000, 1000, repeat('a', 64),"
		" 'mp3', '2.3', true, true, '{Title}', 185000, 250000, true, '{}', CASE WHEN l.rel_path LIKE '%/01.mp3' THEN false END"
		" FROM music_tag_album a JOIN music_file m"
		" ON m.album_id = a.album_id JOIN library_file l ON l.id = m.file_id;"
		"INSERT INTO music_tag_change (tag_file_id, field, field_group, key, place, action, why, before, before_bytes, after)"
		" SELECT f.id, x.* FROM music_tag_file f, (VALUES"
		" ('album', 'album', 'TALB', 0, 'changed', NULL, '<script>alert(1)</script>', '\\x00'::bytea, 'Paper & \"Album\"'),"
		" ('album_artist', 'album_artist', 'TPE2', 0, 'style', NULL, 'bo sample', '\\x00', 'Bo Sample'),"
		" ('group_id', 'release', 'TXXX:MusicBrainz Release Group Id', 0, 'added', NULL, NULL, NULL,"
		"  '66666666-0000-4000-8000-000000000001'),"
		" ('barcode', 'release', 'TXXX:BARCODE', 0, 'added', NULL, NULL, NULL, '0123456789012'),"
		" ('label', 'release', 'TXXX:<b>LABEL</b>', 0, 'removed', 'other_release', NULL, '\\xff', NULL),"
		" ('title', 'title', 'TIT2', 0, 'kept', 'outlier', repeat('x', 400), NULL, 'Lantern Song'),"
		" ('date', 'date', 'TYER', 0, 'kept', 'not_sure', '2018', NULL, '2019'),"
		" ('track', 'track', 'TRCK', 0, 'same', NULL, '1', NULL, '1')) x WHERE f.verdict = 'changes';"
		"UPDATE music_tag_plan SET state = 'ready', compared_at = now()");
	axis_test_db_exec(fx->t->db, "UPDATE job SET state = 'succeeded', finished_at = now() WHERE kind ="
		" 'music.tags_compare'");
}

static void
assert_status(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *path,
	guint        status
){
	AxisTestReply reply = get_as(fx, cookie, path);

	if (reply.status != status)
		g_test_message("GET %s", path);
	g_assert_cmpuint(reply.status, ==, status);
	axis_test_reply_clear(&reply);
}

/* A post of @form to @path, which leads to an address with @where in it. */
static void
press_as_admin(
	Fixture     *fx,
	const gchar *path,
	const gchar *form,
	const gchar *where
){
	AxisTestReply reply = post_as(fx, fx->admin, "/music/tags", path, form);

	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), where);
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): Only an administrator, and only by a press.  A viewer sees no
 * page of a comparison and starts, stops and goes on with none; a post
 * without the session's token does nothing; and opening every page starts
 * nothing.
 */
static void
test_tag_plans_who(Fixture *fx, gconstpointer data)
{
	static const gchar *const presses[][2] = {
		{ "/music/tags/compare", "scope=all&confirm=yes" },
		{ "/music/tags/compare", "scope=album&id=1" },
		{ "/music/tags/plans/1/stop", "" },
		{ "/music/tags/plans/1/go-on", "" }
	};
	static const gchar *const pages[] = { "/music/tags", "/music/tags/compare", "/music/tags/compare?artist=1",
		"/music/tags/compare?scope=all&confirm=yes", "/music/tags/plans/1", "/music/tags/plans/1/status",
		"/music/tags/albums/1", "/music/albums/1", "/music/artists/1" };
	g_autofree gchar *folder = NULL;
	AxisTestReply reply;
	guint i;

	(void)data;
	paper_albums(fx, 1);
	g_assert_cmpint(paper_album(fx, 1), ==, 1);
	folder = g_strdup_printf("/music/tags/compare?folder=%" G_GINT64_FORMAT, query_int(fx, "SELECT max(id) FROM"
		" library_root"));
	/* Nothing is there, and opening the pages starts nothing. */
	for (i = 0; i < G_N_ELEMENTS(pages); i++)
		assert_status(fx, fx->admin, pages[i], strstr(pages[i], "/plans/") != NULL ? (strstr(pages[i], "status") != NULL ?
			200 : 404) : 200);
	assert_status(fx, fx->admin, "/music/tags/plans/1/found", 200);
	assert_status(fx, fx->admin, folder, 200);
	for (i = 0; i < 2; i++) {
		assert_status(fx, fx->admin, presses[0][0], 200);
		g_assert_cmpint(query_int(fx, TAG_PLANS), ==, 0);
	}
	/* No token, no start; a viewer, neither. */
	for (i = 0; i < 2; i++) {
		reply = axis_test_web_request(fx->session, fx->port, "POST", presses[i][0], fx->admin, NULL, presses[i][1]);
		g_assert_cmpuint(reply.status, ==, 403);
		axis_test_reply_clear(&reply);
		reply = post_as(fx, fx->viewer, "/music", presses[i][0], presses[i][1]);
		g_assert_cmpuint(reply.status, ==, 403);
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpint(query_int(fx, TAG_PLANS), ==, 0);
	g_assert_cmpint(query_int(fx, TAG_JOBS), ==, 0);
	/* The same for one that runs, and one that was cancelled. */
	g_assert_cmpint(tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0), ==, 1);
	for (i = 0; i < 7; i++)
		assert_status(fx, fx->viewer, pages[i], 403);
	assert_status(fx, fx->viewer, "/music/tags/plans/1/left?reason=id3v22", 403);
	assert_status(fx, fx->viewer, "/music/tags/plans/1/found", 403);
	reply = axis_test_web_request(fx->session, fx->port, "POST", presses[2][0], fx->admin, NULL, "");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, "/music", presses[2][0], NULL);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, TAG_JOBS " AND state = 'queued' AND NOT cancel_requested"), ==, 1);
	axis_test_db_exec(fx->t->db, "UPDATE job SET state = 'cancelled', cancel_requested = true, finished_at = now()"
		" WHERE kind = 'music.tags_compare'");
	for (i = 0; i < G_N_ELEMENTS(pages); i++)
		assert_status(fx, fx->admin, pages[i], 200);
	reply = axis_test_web_request(fx->session, fx->port, "POST", presses[3][0], fx->admin, NULL, "");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, "/music", presses[3][0], NULL);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, TAG_JOBS), ==, 1);
	/* A viewer's album and artist show nothing of it. */
	reply = album_page(fx, fx->viewer, 1);
	assert_lacks(reply.body, "/music/tags");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/music/artists/1");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "/music/tags");
	axis_test_reply_clear(&reply);
}

#define NAME_PLANS "SELECT count(*) FROM music_move_plan"

/*
 * Spec (music): A rename plan brings albums to the naming choice, at a person's
 * word.  Only an administrator's press with the session's token makes a plan,
 * and opening a page makes none; the plan's page has every folder and file with
 * both names, what stays, what is left and why, and says that nothing is
 * renamed.  A name with markup in it is text.
 */
static void
test_album_names(Fixture *fx, gconstpointer data)
{
	static const gchar *const pages[] = { "/music/names", "/music/names/plans/1" };
	AxisTestReply reply;
	guint i;

	(void)data;
	paper_albums(fx, 3);
	g_assert_cmpint(paper_album(fx, 1), ==, 1);
	reply = get_as(fx, fx->admin, pages[0]);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, ">Show every album&#39;s new names</button>");
	assert_contains(reply.body, "Bo Sample/Copperfen Nights (2019)");
	assert_contains(reply.body, "A plan renames nothing until you confirm it.");
	assert_contains(reply.body, "There is no plan here.");
	assert_csp_clean(reply.body);
	save_page("names-empty.html", reply.body);
	axis_test_reply_clear(&reply);
	assert_status(fx, fx->admin, pages[1], 404);
	reply = axis_test_web_request(fx->session, fx->port, "POST", "/music/names/plans", fx->admin, NULL, "scope=all&id=0");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, "/music", "/music/names/plans", "scope=all&id=0");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/names", "/music/names/plans", "scope=everything&id=1");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/names", "/music/names/plans", "scope=album&id=987654");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, NAME_PLANS), ==, 0);

	/* The album's page leads to it, an administrator's only. */
	reply = album_page(fx, fx->admin, 1);
	assert_contains(reply.body, "action=\"/music/names/plans\"");
	assert_contains(reply.body, ">Show the new names</button>");
	axis_test_reply_clear(&reply);
	reply = album_page(fx, fx->viewer, 1);
	assert_lacks(reply.body, "/music/names");
	axis_test_reply_clear(&reply);

	reply = post_as(fx, fx->admin, "/music/names", "/music/names/plans", "scope=all&id=0");
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "/music/names/plans/");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_move_plan SET naming = 'album-year'");
	g_assert_cmpint(query_int(fx, NAME_PLANS " WHERE id = 1 AND made_by = 'root'"), ==, 1);
	for (i = 0; i < G_N_ELEMENTS(pages); i++)
		assert_status(fx, fx->viewer, pages[i], 403);
	reply = get_as(fx, fx->admin, pages[1]);
	assert_contains(reply.body, "Axis reads the folders in the background: 0 of 3 albums so far.");
	assert_contains(reply.body, ">Look again</a>");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE job SET state = 'failed', finished_at = now() WHERE kind = 'music.move_plan'");
	reply = get_as(fx, fx->admin, pages[1]);
	assert_contains(reply.body, "This plan ended before it was ready: 0 of 3 albums were read.");
	axis_test_reply_clear(&reply);

	/* Two albums to rename, and one that is left. */
	axis_test_db_exec(fx->t->db, "UPDATE music_move_album SET state = 'left', reason = 'folder_taken',"
		" said = 'Bo Sample/<i>Other</i>', follows = 'year-album' WHERE place = 2;"
		"UPDATE music_move_album SET state = 'planned', follows = 'year-album', folder_from = 'Bo Sample/2019 - Paper',"
		" folder_to = 'Bo Sample/Paper (2019)' WHERE place < 2;"
		"UPDATE music_move_album SET folder_stays = 'other_songs' WHERE place = 1;"
		"INSERT INTO music_move_file (move_album_id, kind, place, name_from, name_to, inode, made, at_name)"
		" SELECT id, 'artist', 0, 'Bo Sample', 'Bo Sample', 1, false, 'from' FROM music_move_album WHERE place < 2;"
		"INSERT INTO music_move_file (move_album_id, kind, place, in_from, in_to, name_from, name_to, inode, size, note)"
		" SELECT f.move_album_id, x.kind, x.place, f.id, f.id, x.a, x.b, 2, 3, x.note FROM music_move_file f, (VALUES"
		" ('song', 1, '01<script>.mp3', '01 - Lantern Song.mp3', NULL),"
		" ('beside', 2, 'cover.jpg', 'cover.jpg', NULL), ('beside', 3, 'album.cue', 'album.cue', 'names_songs'))"
		" x (kind, place, a, b, note) WHERE f.kind = 'artist';"
		"UPDATE music_move_plan SET state = 'ready', ready_at = now()");
	reply = get_as(fx, fx->admin, pages[1]);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The plan covers 3 albums. To be renamed: 2, for which Axis moves 2 album folders. Named so "
		"already: 0. Left as they are: 1.");
	assert_contains(reply.body, "Most of these folders are named like Artist/Year - Album/NN - Title, so this plan would "
		"rename 2 of 3 folders.");
	assert_contains(reply.body, "Another folder has the album&#39;s new name");
	assert_contains(reply.body, "&lt;i&gt;Other");
	assert_contains(reply.body, "01&lt;script&gt;.");
	assert_lacks(reply.body, "01<script>");
	assert_contains(reply.body, "Stays as it is");
	assert_contains(reply.body, "This file names the songs by their old names, and Axis does not change what is in it.");
	assert_contains(reply.body, "so the folder is not moved.");
	/* (Rename albums is off, as it is at first.) */
	assert_contains(reply.body, "Rename albums is off in Music settings, so you cannot confirm this now.");
	assert_lacks(reply.body, "Rename these files");
	assert_csp_clean(reply.body);
	save_page("names-plan.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/names/plans/1?from=1");
	assert_contains(reply.body, ">Show the first albums</a>");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, pages[0]);
	assert_contains(reply.body, "2 of 3");
	save_page("names.html", reply.body);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, NAME_PLANS), ==, 1);
}

/* The value of the hidden field @name in @body. */
static gchar *
hidden_of(
	const gchar *body,
	const gchar *name
){
	g_autofree gchar *pattern = g_strdup_printf("name=\"%s\"[^>]*value=\"([^\"]*)\"|value=\"([^\"]*)\"[^>]*name=\"%s\"",
		name, name);
	g_autoptr(GRegex) regex = g_regex_new(pattern, 0, 0, NULL);
	g_autoptr(GMatchInfo) match = NULL;
	gchar *one;

	g_assert_true(g_regex_match(regex, body, 0, &match));
	one = g_match_info_fetch(match, 1);
	if (one != NULL && one[0] != '\0')
		return one;
	g_free(one);
	return g_match_info_fetch(match, 2);
}

#define NAME_RUNS "SELECT count(*) FROM music_move_run"

/*
 * Spec (music): Albums are renamed only at an administrator's yes to a plan.
 * Rename albums is off at first, and its switch has a page of its own.  The
 * plan's page says what the yes does; the post needs the session's token, an
 * administrator, and the digest of what the page showed, and a second press
 * starts no second run.  The run's page says what came of each album, and leads
 * to the undo, which is a question too.
 */
static void
test_album_rename(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *digest = NULL;
	g_autofree gchar *form = NULL;
	AxisTestReply reply;

	(void)data;
	paper_albums(fx, 2);
	reply = post_as(fx, fx->admin, "/music/names", "/music/names/plans", "scope=all&id=0");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_move_album SET state = 'planned', folder_from = 'Bo Sample/Paper ' || place,"
		" folder_to = 'Bo Sample/Paper ' || place || ' (2019)';"
		"INSERT INTO music_move_file (move_album_id, kind, place, name_from, name_to, inode) SELECT id, 'album', 0, 'Paper',"
		" 'Paper (2019)', 1 FROM music_move_album;"
		"INSERT INTO music_move_file (move_album_id, kind, place, in_from, in_to, name_from, name_to, inode, size, mtime_ns)"
		" SELECT move_album_id, 'song', 1, id, id, '01.mp3', '01 - Lantern Song.mp3', 2, 3, 4 FROM music_move_file;"
		/* (A song is a file that the index has where the run left it: without one,
		 * nothing goes back.) */
		"UPDATE music_move_file f SET library_file_id = (SELECT min(m.file_id) FROM music_move_album a JOIN music_file m"
		" ON m.album_id = a.album_id WHERE a.id = f.move_album_id) WHERE f.kind = 'song';"
		"UPDATE music_move_plan SET state = 'ready', ready_at = now()");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_move_file WHERE library_file_id IS NOT NULL"), ==, 2);
	reply = get_as(fx, fx->admin, "/music/names/plans/1");
	assert_contains(reply.body, "Axis renames 2 files and moves or renames 2 folders of 2 albums, each within its disk.");
	assert_contains(reply.body, "Players that keep playlists by file path lose these songs from them.");
	assert_contains(reply.body, "href=\"/music/settings/rename-albums\"");
	assert_lacks(reply.body, "Rename these files");
	axis_test_reply_clear(&reply);

	/* The switch: a question, and a post of its own words with the token. */
	reply = get_as(fx, fx->admin, "/music/settings");
	assert_contains(reply.body, "Rename albums is off.");
	axis_test_reply_clear(&reply);
	assert_status(fx, fx->viewer, "/music/settings/rename-albums", 403);
	reply = get_as(fx, fx->admin, "/music/settings/rename-albums");
	assert_contains(reply.body, "Switch Rename albums on?");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	reply = axis_test_web_request(fx->session, fx->port, "POST", "/music/settings/rename-albums", fx->admin, NULL,
		"switch=on");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, "/music", "/music/settings/rename-albums", "switch=on");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/names", "/music/settings/rename-albums", "switch=yes");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	/* (No other page switches it on, nor shows it, nor does the environment.) */
	reply = get_as(fx, fx->admin, "/admin/settings");
	assert_lacks(reply.body, "music.rename_albums");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/admin/settings", "/admin/settings/music", "music.rename_albums=true");
	axis_test_reply_clear(&reply);
	{
		g_autoptr(GError) error = NULL;

		g_assert_false(axis_settings_give(fx->settings, AXIS_MUSIC_SETTING_RENAME_ALBUMS, "true", "AXIS_EXAMPLE", &error));
		g_assert_error(error, AXIS_ERROR, AXIS_ERROR_SETTING);
	}
	g_assert_false(axis_settings_get_boolean(fx->settings, AXIS_MUSIC_SETTING_RENAME_ALBUMS));
	reply = get_as(fx, fx->admin, "/music/names");
	assert_contains(reply.body, "write them first and then make the plan.");
	axis_test_reply_clear(&reply);
	/* (Off, a post with the right digest is refused too.) */
	reply = post_as(fx, fx->admin, "/music/names", "/music/names/plans/1/run", "digest=x&from=0");
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/names", "/music/settings/rename-albums", "switch=on");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);

	reply = get_as(fx, fx->admin, "/music/names/plans/1");
	assert_contains(reply.body, ">Rename these files</button>");
	assert_csp_clean(reply.body);
	save_page("names-confirm.html", reply.body);
	digest = hidden_of(reply.body, "digest");
	axis_test_reply_clear(&reply);
	form = g_strdup_printf("digest=%s&from=0", digest);
	reply = axis_test_web_request(fx->session, fx->port, "POST", "/music/names/plans/1/run", fx->admin, NULL, form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, "/music", "/music/names/plans/1/run", form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/names", "/music/names/plans/1/run", "from=0");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	/* (One name is another by now.) */
	axis_test_db_exec(fx->t->db, "UPDATE music_move_file SET name_to = '01 - Lantern.mp3' WHERE id = 3");
	reply = post_as(fx, fx->admin, "/music/names", "/music/names/plans/1/run", form);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "/music/names/plans/1?done=rename-changed");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, NAME_RUNS), ==, 0);
	axis_test_db_exec(fx->t->db, "UPDATE music_move_file SET name_to = '01 - Lantern Song.mp3' WHERE id = 3");
	reply = post_as(fx, fx->admin, "/music/names", "/music/names/plans/1/run", form);
	assert_contains(axis_test_reply_header(&reply, "Location"), "/music/names/runs/1?done=rename-started");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/names", "/music/names/plans/1/run", form);
	assert_contains(axis_test_reply_header(&reply, "Location"), "/music/names/runs/1?done=rename-goes-on");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, NAME_RUNS " WHERE confirmed_by = 'root'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = 'music.move_run'"), ==, 1);

	reply = get_as(fx, fx->admin, "/music/names/runs/1?done=rename-started");
	assert_contains(reply.body, "Axis is renaming the albums.");
	assert_contains(reply.body, ">Stop the run</button>");
	assert_lacks(reply.body, "Undo this run");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	assert_status(fx, fx->viewer, "/music/names/runs/1", 403);
	assert_status(fx, fx->viewer, "/music/names/runs/1/undo", 403);
	reply = post_as(fx, fx->viewer, "/music", "/music/names/runs/1/stop", "");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/names", "/music/names/runs/1/stop", "");
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=rename-stopping");
	axis_test_reply_clear(&reply);

	/* What came of it: one is renamed, and one only in part. */
	axis_test_db_exec(fx->t->db, "UPDATE job SET state = 'cancelled', finished_at = now() WHERE kind = 'music.move_run';"
		"UPDATE music_move_run SET state = 'stopped', ended_at = now();"
		"UPDATE music_move_album SET state = 'moved', ended_at = now() WHERE place = 0;"
		"UPDATE music_move_file SET at_name = 'to' WHERE kind = 'album';"
		/* (Its song is where the run left it.) */
		"UPDATE music_move_file f SET at_name = 'to' FROM music_move_album a WHERE a.id = f.move_album_id AND a.place = 0"
		" AND f.kind = 'song';"
		"UPDATE library_file l SET rel_path = 'Paper (2019)/01 - Lantern Song.mp3' FROM music_move_file f JOIN"
		" music_move_album a ON a.id = f.move_album_id WHERE a.place = 0 AND f.library_file_id = l.id;"
		"UPDATE music_move_album SET state = 'part_moved', reason = 'file_lost', said = 'Bo Sample/<b>x</b>',"
		" ended_at = now() WHERE place = 1");
	reply = get_as(fx, fx->admin, "/music/names/runs/1");
	assert_contains(reply.body, "1 are renamed in part");
	assert_contains(reply.body, "&lt;b&gt;x");
	assert_contains(reply.body, "href=\"/music/names/runs/1/undo\"");
	assert_csp_clean(reply.body);
	save_page("names-run.html", reply.body);
	axis_test_reply_clear(&reply);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "href=\"/music/names/runs/1#rename-2\"");
	assert_contains(reply.body, " only in part: in the folder Paper (2019)");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/names/runs/1/undo");
	assert_contains(reply.body, "Undo this run?");
	assert_contains(reply.body, "Keep the new names");
	/* (Each file with both its names.) */
	assert_contains(reply.body, "01 - Lantern Song.");
	assert_contains(reply.body, " becomes ");
	assert_csp_clean(reply.body);
	save_page("names-undo.html", reply.body);
	g_free(digest);
	digest = hidden_of(reply.body, "digest");
	axis_test_reply_clear(&reply);
	g_free(form);
	form = g_strdup_printf("digest=%s", digest);
	reply = axis_test_web_request(fx->session, fx->port, "POST", "/music/names/runs/1/undo", fx->admin, NULL, form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, "/music", "/music/names/runs/1/undo", form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/names", "/music/names/runs/1/undo", "digest=another");
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=undo-changed");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, NAME_RUNS), ==, 1);
	reply = post_as(fx, fx->admin, "/music/names", "/music/names/runs/1/undo", form);
	assert_contains(axis_test_reply_header(&reply, "Location"), "/music/names/runs/2?done=undo-started");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, NAME_RUNS " WHERE undo AND of_run = 1"), ==, 1);
	assert_status(fx, fx->admin, "/music/names/runs/9", 404);
	assert_status(fx, fx->admin, "/music/names/runs/9/undo", 404);
	reply = get_as(fx, fx->admin, "/music/names");
	assert_contains(reply.body, "href=\"/music/names/runs/2\"");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): No song is left under a temporary name without a page that says
 * where it is.  An album is renamed in part: the run's page has each of its
 * files with both names, one notice names the album, its folder and the names,
 * and neither the library folder, nor its disk, nor the album, nor Music itself
 * goes without a page that says what stays where.
 */
static void
test_renamed_in_part(Fixture *fx, gconstpointer data)
{
	const gint64 films = query_int(fx, "SELECT min(id) FROM library_root");
	g_autofree gchar *root_page = NULL;
	g_autofree gchar *disk_page = NULL;
	g_autofree gchar *album_page = NULL;
	AxisTestReply reply;
	guint i;

	(void)data;
	paper_albums(fx, 1);
	axis_test_db_exec(fx->t->db, "INSERT INTO music_move_plan (scope, label, naming, made_by, state, ready_at)"
		" VALUES ('all', 'x', 'album', 'root', 'ready', now());"
		"INSERT INTO music_move_run (plan_id, confirmed_by, state, ended_at) SELECT id, 'root', 'done', now()"
		" FROM music_move_plan;"
		"INSERT INTO music_move_album (plan_id, run_id, album_id, place, state, reason, said, root_id, folder_from, folder_to,"
		" ended_at, try_at) SELECT r.plan_id, r.id, a.id, 0, 'part_moved', 'name_taken', 'Bo Sample/Paper/01.mp3',"
		" (SELECT max(id) FROM library_root), 'Bo Sample/Paper', 'Bo Sample/Paper 1', now(), now()"
		" FROM music_move_run r, music_album a;"
		"INSERT INTO music_move_file (move_album_id, kind, place, name_from, name_to, inode) SELECT id, 'artist', 0,"
		" 'Bo Sample', 'Bo Sample', 1 FROM music_move_album;"
		"INSERT INTO music_move_file (move_album_id, kind, place, in_from, in_to, name_from, name_to, inode) SELECT"
		" move_album_id, 'album', 1, id, id, 'Paper', 'Paper 1', 1 FROM music_move_file;"
		"INSERT INTO music_move_file (move_album_id, kind, place, in_from, in_to, name_from, name_to, inode, at_name)"
		" SELECT f.move_album_id, 'song', 1 + n, f.id, f.id, '0' || n || '<b>.mp3', '0' || n || ' - Lantern.mp3', 2,"
		" CASE n WHEN 5 THEN 'to' ELSE 'temp' END FROM music_move_file f, generate_series(1, 5) n WHERE f.kind = 'album'");
	reply = get_as(fx, fx->admin, "/music/names/runs/1");
	assert_contains(reply.body, "id=\"rename-1\"");
	assert_contains(reply.body, "In the folder ");
	for (i = 1; i <= 5; i++) {
		g_autofree gchar *name = g_strdup_printf("0%u&lt;b&gt;.", i);

		assert_contains(reply.body, name);
	}
	assert_contains(reply.body, ".axis-");
	assert_contains(reply.body, "05 - Lantern.");
	assert_contains(reply.body, "Make one of a file&#39;s two names free");
	assert_csp_clean(reply.body);
	save_page("names-run-part.html", reply.body);
	axis_test_reply_clear(&reply);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "Paper Album 1");
	assert_contains(reply.body, "/music/Bo Sample/Paper, 01&lt;b&gt;.mp3 is at .axis-partial-");
	assert_contains(reply.body, ", and 2 more.");
	assert_contains(reply.body, "href=\"/music/names/runs/1#rename-1\"");
	axis_test_reply_clear(&reply);

	/* Not the folder, not its disk, not the album. */
	root_page = g_strdup_printf("/storage/roots/%" G_GINT64_FORMAT "/remove", query_int(fx, "SELECT max(id) FROM library_root"));
	disk_page = g_strdup_printf("/storage/volumes/%" G_GINT64_FORMAT "/remove", fx->volume_id);
	album_page = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/remove", paper_album(fx, 1));
	reply = get_as(fx, fx->admin, root_page);
	assert_contains(reply.body, "You cannot remove this library folder yet.");
	assert_contains(reply.body, "Let Axis finish, or make one of a file&#39;s two names free.");
	assert_contains(reply.body, "01&lt;b&gt;.");
	assert_lacks(reply.body, "Remove this library folder from Axis");
	assert_csp_clean(reply.body);
	save_page("names-part-root.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/storage/roots", root_page, "confirm=yes&renames_told=yes");
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, disk_page);
	assert_contains(reply.body, "You cannot remove this disk yet.");
	assert_lacks(reply.body, "Remove this disk from Axis");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/storage", disk_page, "confirm=yes&renames_told=yes");
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "01&lt;b&gt;.");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, album_page);
	assert_contains(reply.body, "You cannot remove this album yet.");
	axis_test_reply_clear(&reply);
	/* (Another library folder says nothing of it.) */
	{
		g_autofree gchar *other = g_strdup_printf("/storage/roots/%" G_GINT64_FORMAT "/remove", films);

		reply = get_as(fx, fx->admin, other);
		assert_contains(reply.body, "Remove this library folder from Axis");
		assert_lacks(reply.body, "only in part");
		axis_test_reply_clear(&reply);
	}

	/* Music is switched off only from the page that says so. */
	reply = post_as(fx, fx->admin, "/admin/modules", "/admin/modules/music/disable", "");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Switch Music off?");
	assert_contains(reply.body, "01&lt;b&gt;.");
	assert_contains(reply.body, ">Leave Music on</a>");
	assert_csp_clean(reply.body);
	save_page("names-part-music-off.html", reply.body);
	axis_test_reply_clear(&reply);
	g_assert_true(axis_module_registry_is_enabled(fx->registry, AXIS_MUSIC_MODULE_ID));
	reply = post_as(fx, fx->admin, "/admin/modules", "/admin/modules/music/disable", "renames_told=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_false(axis_module_registry_is_enabled(fx->registry, AXIS_MUSIC_MODULE_ID));
	/* (Nothing finishes while it is off, and the pages and the refusals say
	 * that.) */
	for (i = 0; i < 2; i++) {
		const gchar *page = i == 0 ? root_page : disk_page;

		reply = get_as(fx, fx->admin, page);
		assert_contains(reply.body, "Music is switched off, so Axis does not finish this now.");
		assert_lacks(reply.body, "Let Axis finish, or make");
		axis_test_reply_clear(&reply);
		reply = post_as(fx, fx->admin, "/storage", page, "confirm=yes&renames_told=yes");
		g_assert_cmpuint(reply.status, ==, 409);
		assert_contains(reply.body, "Music is switched off, so Axis does not finish this now.");
		axis_test_reply_clear(&reply);
	}
	switch_music(fx, TRUE);

	/* The disk is there and refuses the album's folder, look after look: each
	 * can go, from the page that says what stays. */
	axis_test_db_exec(fx->t->db, "UPDATE music_move_album SET waits_for = 'Axis cannot look at it.', tries = 2");
	reply = get_as(fx, fx->admin, root_page);
	assert_contains(reply.body, "You cannot remove this library folder yet.");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_move_album SET tries = 3");
	reply = get_as(fx, fx->admin, "/music/names/runs/1");
	assert_contains(reply.body, "It waits: Axis cannot look at it.");
	assert_contains(reply.body, "If the disk never gives the folder back, you can remove the album");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, root_page);
	assert_contains(reply.body, "If you remove this library folder, these files stay as they are");
	assert_contains(reply.body, "01&lt;b&gt;.");
	assert_contains(reply.body, "Remove this library folder from Axis");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, disk_page);
	assert_contains(reply.body, "If you remove this disk, these files stay as they are");
	assert_contains(reply.body, "Remove this disk from Axis");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, album_page);
	assert_contains(reply.body, "If you remove this album, these files stay as they are");
	assert_contains(reply.body, ">Remove</button>");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_move_album SET waits_for = NULL, tries = 0");

	/* The album's folder is gone: each goes from the page that says so. */
	axis_test_db_exec(fx->t->db, "UPDATE music_move_album SET reason = 'folder_lost';"
		"UPDATE music_move_file SET at_name = 'lost' WHERE kind = 'album'");
	reply = get_as(fx, fx->admin, "/music/names/runs/1");
	assert_contains(reply.body, "was not there at the last look");
	assert_contains(reply.body, "Put the folder back at that path, or make a folder there and move the same files into it.");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, album_page);
	assert_contains(reply.body, "If you remove this album, these files stay as they are");
	assert_contains(reply.body, ">Remove</button>");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/storage/roots", root_page, "confirm=yes");
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, root_page);
	assert_contains(reply.body, "If you remove this library folder, these files stay as they are");
	assert_contains(reply.body, "Remove this library folder from Axis");
	assert_contains(reply.body, "name=\"renames_told\"");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/storage/roots", root_page, "confirm=yes&renames_told=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_move_album WHERE reason = 'root_removed'"), ==, 1);

	/* Nothing in part: Music goes off at the one press. */
	reply = post_as(fx, fx->admin, "/admin/modules", "/admin/modules/music/disable", "");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_false(axis_module_registry_is_enabled(fx->registry, AXIS_MUSIC_MODULE_ID));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM module_state WHERE NOT enabled"), ==, 1);
}

/*
 * Spec (music): Every album only after the question.  The question says how
 * many albums and files are read, that nothing is written, that it takes
 * hours and how it is stopped; a post without its answer leads to it and
 * starts nothing.  A second press shows the comparison that runs.
 */
static void
test_tag_plans_confirm(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *folder_form = NULL;
	g_autofree gchar *folder_page = NULL;
	AxisTestReply reply;

	(void)data;
	paper_albums(fx, 3);
	folder_form = g_strdup_printf("scope=folder&id=%" G_GINT64_FORMAT, query_int(fx, "SELECT max(id) FROM library_root"));
	folder_page = g_strdup_printf("/music/tags/compare?folder=%" G_GINT64_FORMAT, query_int(fx, "SELECT max(id) FROM"
		" library_root"));
	g_assert_false(axis_music_fix_tags(fx->music));
	reply = get_as(fx, fx->admin, "/music/tags");
	assert_contains(reply.body, ">Compare every album&#39;s tags</a>");
	assert_contains(reply.body, "Nothing was compared yet.");
	assert_contains(reply.body, "Opening this page writes, moves and renames no file.");
	assert_csp_clean(reply.body);
	save_page("tag-plans-empty.html", reply.body);
	axis_test_reply_clear(&reply);

	press_as_admin(fx, "/music/tags/compare", "scope=all", "/music/tags/compare");
	press_as_admin(fx, "/music/tags/compare", "scope=all&confirm=no", "/music/tags/compare");
	press_as_admin(fx, "/music/tags/compare", "scope=artist&id=1", "/music/tags/compare?artist=1");
	press_as_admin(fx, "/music/tags/compare", folder_form, folder_page);
	g_assert_cmpint(query_int(fx, TAG_PLANS), ==, 0);
	reply = post_as(fx, fx->admin, "/music/tags", "/music/tags/compare", "scope=everything&confirm=yes");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/tags", "/music/tags/compare", "scope=album&id=987654");
	g_assert_cmpuint(reply.status, ==, 404);
	assert_contains(reply.body, "There is no such album.");
	axis_test_reply_clear(&reply);

	reply = get_as(fx, fx->admin, "/music/tags/compare");
	assert_contains(reply.body, "Compare every album&#39;s tags?</h1>");
	assert_contains(reply.body, "Axis reads the tags of 6 files in 3 albums, one album after another, and lists what it "
		"would change. It only reads: no file is written, moved or renamed.");
	assert_contains(reply.body, "a large collection takes hours");
	assert_contains(reply.body, "To stop it, open it from Tag plans and select Stop comparing.");
	assert_contains(reply.body, ">Leave them</a>");
	assert_csp_clean(reply.body);
	save_page("tag-plans-question.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, folder_page);
	assert_contains(reply.body, "Compare the tags in the library folder ");
	assert_contains(reply.body, ">Compare these albums&#39; tags</button>");
	axis_test_reply_clear(&reply);
	assert_status(fx, fx->admin, "/music/tags/compare?folder=987654", 404);
	assert_status(fx, fx->admin, "/music/tags/compare?artist=x", 404);

	press_as_admin(fx, "/music/tags/compare", "scope=all&confirm=yes", "/music/tags/plans/1?done=started");
	g_assert_cmpint(query_int(fx, TAG_PLANS " WHERE scope = 'all' AND made_by = 'root'"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: comparison of tags 1 started (all 0) by=root *"), ==, 1);
	/* Pressed again, from a page that was open: the one that runs. */
	press_as_admin(fx, "/music/tags/compare", "scope=all&confirm=yes", "/music/tags/plans/1?done=running");
	g_assert_cmpint(query_int(fx, TAG_PLANS), ==, 1);
	g_assert_cmpint(query_int(fx, TAG_JOBS), ==, 1);
	reply = get_as(fx, fx->admin, "/music/tags/plans/1?done=running");
	assert_contains(reply.body, "This comparison runs already, so nothing new was started.");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/compare");
	assert_contains(reply.body, "These albums are being compared now: Every album, 0 of 3 albums done.");
	assert_contains(reply.body, "href=\"/music/tags/plans/1\"");
	assert_lacks(reply.body, "name=\"confirm\"");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): A comparison is stopped and gone on with.  Its page says how
 * far it is and has Stop comparing; after it, and after a job that failed for
 * good, it says so, with why, and Go on comparing queues one job for what is
 * left.  Without that press nothing goes on.
 */
static void
test_tag_plans_stop(Fixture *fx, gconstpointer data)
{
	static const gchar page[] = "/music/tags/plans/1";
	AxisTestReply reply;

	(void)data;
	paper_albums(fx, 3);
	g_assert_cmpint(tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0), ==, 1);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET state = 'planned', compared_at = now() WHERE place = 0");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "Tags compared: Every album</h1>");
	assert_contains(reply.body, "1 of 3 albums done.");
	assert_contains(reply.body, "It waits for its turn");
	assert_contains(reply.body, "Asked for by alice at ");
	assert_contains(reply.body, "hx-get=\"/music/tags/plans/1/status\"");
	assert_contains(reply.body, ">Stop comparing</button>");
	assert_lacks(reply.body, "Go on comparing</button>");
	assert_csp_clean(reply.body);
	save_page("tag-plan-running.html", reply.body);
	axis_test_reply_clear(&reply);
	/* The part that is polled: what the job says, and no more while it runs. */
	axis_test_db_exec(fx->t->db, "UPDATE job SET state = 'running', attempts = 1, lease_token = gen_random_uuid(),"
		" lease_expires_at = now() + interval '1 hour', started_at = now(), progress_message ="
		" 'Comparing tags: 1 of 3 albums; waiting for an import' WHERE kind = 'music.tags_compare'");
	reply = get_part(fx, fx->admin, "/music/tags/plans/1/status");
	assert_contains(reply.body, "Comparing tags: 1 of 3 albums; waiting for an import");
	assert_lacks(reply.body, "<h1");
	g_assert_null(axis_test_reply_header(&reply, "HX-Refresh"));
	axis_test_reply_clear(&reply);

	/* Stopped while it runs: it says so until the job has heard of it. */
	press_as_admin(fx, "/music/tags/plans/1/stop", NULL, "/music/tags/plans/1?done=stopping");
	g_assert_cmpint(query_int(fx, TAG_JOBS " AND state = 'running' AND cancel_requested"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: comparison of tags 1 stopped by=root *"), ==, 1);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "It is stopping, after the file in hand.");
	assert_lacks(reply.body, "Stop comparing</button>");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE job SET state = 'cancelled', finished_at = now(), lease_token = NULL,"
		" lease_expires_at = NULL WHERE kind = 'music.tags_compare'");
	reply = get_part(fx, fx->admin, "/music/tags/plans/1/status");
	g_assert_cmpstr(axis_test_reply_header(&reply, "HX-Refresh"), ==, "true");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, ">Cancelled</span>");
	assert_contains(reply.body, "The comparison was cancelled.");
	assert_contains(reply.body, ">Go on comparing</button>");
	assert_lacks(reply.body, "hx-get=\"/music/tags");
	save_page("tag-plan-cancelled.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/compare");
	assert_contains(reply.body, "An earlier comparison of these albums ended before it was done.");
	axis_test_reply_clear(&reply);
	press_as_admin(fx, "/music/tags/plans/1/stop", NULL, "done=nothing-to-stop");
	g_assert_cmpint(query_int(fx, TAG_JOBS), ==, 1);

	/* Gone on with: one job, also of two presses, and the same plan. */
	press_as_admin(fx, "/music/tags/plans/1/go-on", NULL, "/music/tags/plans/1?done=going-on");
	press_as_admin(fx, "/music/tags/plans/1/go-on", NULL, "/music/tags/plans/1?done=nothing-left");
	g_assert_cmpint(query_int(fx, TAG_JOBS " AND state = 'queued'"), ==, 1);
	g_assert_cmpint(query_int(fx, TAG_PLANS), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_album WHERE state = 'planned'"), ==, 1);

	/* Its job failed for good: why, on the page and in the list. */
	axis_test_db_exec(fx->t->db, "UPDATE job SET state = 'failed', finished_at = now() + interval '1 minute', last_error ="
		" 'the database is <away>' WHERE kind = 'music.tags_compare' AND state = 'queued'");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "The comparison stopped: the database is &lt;away&gt;");
	assert_contains(reply.body, ">Go on comparing</button>");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags");
	assert_contains(reply.body, ">Stopped</span>");
	assert_contains(reply.body, "1 of 3");
	assert_lacks(reply.body, ">Comparing</span>");
	assert_csp_clean(reply.body);
	save_page("tag-plans.html", reply.body);
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): Off by default; The album's Tags card.  An album with songs
 * has the card for an administrator: Compare tags starts at once, a second
 * press starts nothing, and the last comparison is in one line with the way
 * to its plan.
 */
static void
test_tags_card(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *form = NULL;
	g_autofree gchar *link = NULL;
	AxisTestReply reply;
	gint64 album;

	(void)data;
	paper_albums(fx, 2);
	album = paper_album(fx, 2);
	form = g_strdup_printf("scope=album&id=%" G_GINT64_FORMAT, album);
	link = g_strdup_printf("href=\"/music/tags/albums/%" G_GINT64_FORMAT "\"", album);
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "id=\"tags\"");
	assert_contains(reply.body, ">Compare tags</button>");
	assert_contains(reply.body, "Fix tags is off in ");
	assert_contains(reply.body, "href=\"/music/settings#fix-tags\"");
	assert_lacks(reply.body, link);
	save_page("album-tags-none.html", reply.body);
	axis_test_reply_clear(&reply);

	press_as_admin(fx, "/music/tags/compare", form, "/music/tags/plans/1?done=started");
	press_as_admin(fx, "/music/tags/compare", form, "/music/tags/plans/1?done=running");
	g_assert_cmpint(query_int(fx, TAG_JOBS), ==, 1);
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "This album waits for its turn: Axis makes one comparison at a time.");
	assert_contains(reply.body, "href=\"/music/tags/plans/1\"");
	assert_lacks(reply.body, ">Compare tags</button>");
	axis_test_reply_clear(&reply);
	/* Its files are read. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET begun_at = now()");
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "This album is being compared now.");
	assert_lacks(reply.body, ">Compare tags</button>");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET begun_at = NULL");
	/* It does not read: why, and when it is tried again. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET tries = 1, error = 'The disk gave an error at 01.mp3.',"
		" try_at = now() + interval '1 minute'");
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "This album could not be read: The disk gave an error at 01.mp3. The next try is at ");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET tries = 0, error = NULL, try_at = NULL");

	tags_compared(fx);
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "2 files: 5 values would change in 1 of them. 1 is left as it is.");
	assert_contains(reply.body, "Last compared at ");
	assert_contains(reply.body, link);
	assert_contains(reply.body, ">Open the plan</a>");
	assert_contains(reply.body, ">Compare again</button>");
	assert_csp_clean(reply.body);
	save_page("album-tags.html", reply.body);
	axis_test_reply_clear(&reply);
	/* Left out: why, and what to do. */
	axis_test_db_exec(fx->t->db, "DELETE FROM music_tag_file; UPDATE music_tag_album SET state = 'left',"
		" reason = 'changed_since_scan', candidates = '{}', candidates_whole = false");
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "Axis leaves this album out. A file of it changed since the last scan. Scan its library "
		"folder, and then compare the album again.");
	assert_lacks(reply.body, ">Open the plan</a>");
	assert_contains(reply.body, ">Compare again</button>");
	axis_test_reply_clear(&reply);
	/* An album with no song has no card. */
	axis_test_db_exec(fx->t->db, "DELETE FROM music_file");
	reply = album_page(fx, fx->admin, album);
	assert_lacks(reply.body, "id=\"tags\"");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): The preview.  Every value that a write changes or removes is
 * listed by its key, with what it is now, after and why; an outlier's row has
 * both lengths; a value out of a file is text, whatever it holds.
 */
static void
test_tag_plan_album(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;
	g_autoptr(GString) long_value = g_string_new(NULL);
	AxisTestReply reply;
	guint i;

	(void)data;
	paper_albums(fx, 1);
	path = g_strdup_printf("/music/tags/albums/%" G_GINT64_FORMAT, paper_album(fx, 1));
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, ">Compare tags</button>");
	axis_test_reply_clear(&reply);
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	tags_compared(fx);

	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Axis is not sure which edition these files are: they may be any of 2.");
	assert_contains(reply.body, "choose the release on the album&#39;s page</a>");
	assert_contains(reply.body, "Axis would change 1 of 2 files. Values: 1 changed, 1 in style only, 2 added, 1 removed.");
	assert_contains(reply.body, "It has an ID3v2.2 tag: 1 file<");
	assert_lacks(reply.body, ">Open the plan</a>");
	assert_contains(reply.body, "After the audio, 2 files have an old ID3v1 tag, and 2 files have an APEv2 tag. Axis "
		"would leave those as they are;");
	assert_contains(reply.body, "2 APEv2 tags hold titles, artists or other values that Axis writes.");
	assert_contains(reply.body, "Bo Sample/Paper Album 1/01.mp3");
	assert_contains(reply.body, "Left as it is: It has an ID3v2.2 tag.");
	/* The hostile album title, and a frame's name out of the file. */
	assert_contains(reply.body, "<bdi>&lt;script&gt;alert(1)&lt;/script&gt;</bdi>");
	assert_contains(reply.body, "<bdi>Paper &amp; &quot;Album&quot;</bdi>");
	assert_contains(reply.body, "<code>TXXX:&lt;b&gt;LABEL&lt;/b&gt;</code>");
	assert_lacks(reply.body, "<script>alert");
	assert_lacks(reply.body, "<b>LABEL");
	assert_contains(reply.body, "<code>TXXX:MusicBrainz Release Group Id</code>");
	assert_contains(reply.body, "Not readable as text");
	assert_contains(reply.body, "it is another release&#39;s");
	assert_contains(reply.body, "its length is 3:05, its track&#39;s 4:10; it may be another version");
	assert_contains(reply.body, "Axis is not sure of the edition");
	assert_contains(reply.body, "1 more value is the same already.");
	/* What is kept stays: Axis's own value is not shown as its future, and is
	 * named where a person may have it written. */
	assert_contains(reply.body, "it may be another version</span><span>. MusicBrainz has </span><bdi>Lantern Song</bdi>");
	assert_lacks(reply.body, ">2019<");
	assert_lacks(reply.body, "TRCK");
	/* 300 characters of the 400. */
	for (i = 0; i < 300; i++)
		g_string_append_c(long_value, 'x');
	g_string_append(long_value, " ...");
	assert_contains(reply.body, long_value->str);
	assert_csp_clean(reply.body);
	save_page("tag-plan-album.html", reply.body);
	axis_test_reply_clear(&reply);
	/* The buttons there compare it again, skip it, or choose about a row: one
	 * for each of the five changes, and one for the outlier's value. */
	reply = get_as(fx, fx->admin, path);
	{
		static const struct
		{
			const gchar *what;
			guint        times;
		} forms[] = { { "action=\"/music", 8 }, { "action=\"/music/tags/compare\"", 1 }, { "/skip\"", 1 }, { "/keep\"", 5 },
			{ "/let\"", 1 } };

		for (i = 0; i < G_N_ELEMENTS(forms); i++) {
			g_auto(GStrv) parts = g_strsplit(reply.body, forms[i].what, -1);

			g_assert_cmpuint(g_strv_length(parts) - 1, ==, forms[i].times);
		}
	}
	/* A file that Axis cannot write: none of the album's would be written. */
	assert_contains(reply.body, "A run would write none of this album&#39;s files, so that a player does not show the album as "
		"two: Axis cannot write 1 file of it. With Fix tags on, Write the files Axis can writes "
		"the others.");
	assert_lacks(reply.body, ">Write the files Axis can</button>");
	assert_lacks(reply.body, "ID3v2.4");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_file SET id3_version = '2.4' WHERE verdict = 'changes'");
	reply = get_as(fx, fx->admin, path);
	assert_contains(reply.body, "1 file has an ID3v2.4 tag. Axis would write such a file as ID3v2.4 again: it keeps every entry "
		"of yours as it is, and does not turn the tag into ID3v2.3.");
	axis_test_reply_clear(&reply);

	/* A release that is certain, by each way. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET certain_by = 'person'");
	reply = get_as(fx, fx->admin, path);
	assert_contains(reply.body, "Axis is sure which release this is: a person chose it.");
	assert_lacks(reply.body, "not sure which edition");
	axis_test_reply_clear(&reply);
	/* The matched release alone. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET certain_by = NULL, candidates = '{1}'");
	reply = get_as(fx, fx->admin, path);
	assert_contains(reply.body, "It would write only the album&#39;s MusicBrainz id and the original date");
	axis_test_reply_clear(&reply);
	assert_status(fx, fx->admin, "/music/tags/albums/987654", 404);
	assert_status(fx, fx->admin, "/music/tags/albums/x", 404);
}

/*
 * Spec (music): The plan of many albums, and the files left as they are.  The
 * changes by group, each file once; the albums by what was found; those left
 * out and those that failed, in words; the files of one reason; and pages.
 */
static void
test_tag_plan_many(Fixture *fx, gconstpointer data)
{
	static const gchar page[] = "/music/tags/plans/1";
	AxisTestReply reply;
	guint i;

	(void)data;
	paper_albums(fx, 60);
	g_assert_cmpint(tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ARTIST, query_int(fx, "SELECT min(id) FROM meta_music_artist")), ==,
		1);
	tags_compared(fx);
	/* The first is left out, the second failed, the third has nothing. */
	axis_test_db_exec(fx->t->db, "DELETE FROM music_tag_file WHERE tag_album_id IN (SELECT id FROM music_tag_album WHERE"
		" place < 2);"
		"UPDATE music_tag_album SET state = 'left', reason = 'folder_not_sure' WHERE place = 0;"
		"UPDATE music_tag_album SET state = 'failed', compared_at = NULL, tries = 5, error = 'It <does> not read.'"
		" WHERE place = 1;"
		"DELETE FROM music_tag_change c USING music_tag_file f, music_tag_album a WHERE f.id = c.tag_file_id AND a.id ="
		" f.tag_album_id AND a.place = 2;"
		"UPDATE music_tag_file f SET verdict = 'matches' FROM music_tag_album a WHERE a.id = f.tag_album_id AND a.place = 2"
		" AND f.verdict = 'changes'");
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Tags compared: The albums of Bo Sample</h1>");
	assert_contains(reply.body, ">Done</span>");
	assert_contains(reply.body, "1 album could not be read after 5 tries.");
	assert_contains(reply.body, "116 files were compared. Axis would change the tags of 57, 1 already matches, and 58 would be "
		"left as they are.");
	{
		/* (The release: two values added and one removed in each file.) */
		g_autoptr(GRegex) release = g_regex_new("<td[^>]*>The release</td><td[^>]*>57</td><td[^>]*>0</td><td[^>]*>0</td>"
			"<td[^>]*>57</td>", 0, 0, NULL);
		g_autoptr(GRegex) rows = g_regex_new(">\\s+<", 0, 0, NULL);
		g_autofree gchar *flat = g_regex_replace_literal(rows, reply.body, -1, 0, "><", 0, NULL);

		g_assert_true(g_regex_match(release, flat, 0, NULL));
	}
	assert_contains(reply.body, "Music on disk asks you which album it is. (1 album)<");
	assert_contains(reply.body, "href=\"/music/tags/plans/1/left?reason=id3v22\"");
	assert_contains(reply.body, ">58 files</a>");
	assert_contains(reply.body, "Would change 1 of 2 files. 1 left as it is, so a run would not write "
		"this album. Axis is not sure which edition it is.");
	assert_contains(reply.body, "href=\"/music/tags/plans/1?show=all&amp;page=2\"");
	assert_lacks(reply.body, "Stop comparing</button>");
	assert_lacks(reply.body, "Go on comparing</button>");
	assert_csp_clean(reply.body);
	save_page("tag-plan-many.html", reply.body);
	{
		g_auto(GStrv) rows = g_strsplit(reply.body, "href=\"/music/tags/albums/", -1);

		/* (50 on a page, one of them the album that failed.) */
		g_assert_cmpuint(g_strv_length(rows) - 1, ==, 49);
	}
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/plans/1?show=failed");
	assert_contains(reply.body, "Could not be read after 5 tries: It &lt;does&gt; not read.");
	assert_lacks(reply.body, "Would change 1 of 2 files.");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/plans/1?show=left");
	assert_contains(reply.body, "Left out: Axis is not sure that its folder holds this album.");
	assert_lacks(reply.body, "Would change 1 of 2 files.");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/plans/1?show=same");
	assert_contains(reply.body, "Nothing to change. 1 left as it is.");
	assert_lacks(reply.body, "Would change 1 of 2 files.");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/plans/1?show=waiting");
	assert_contains(reply.body, "No album here.");
	axis_test_reply_clear(&reply);

	/* The files of one reason, and no reason that Axis has no words for. */
	reply = get_as(fx, fx->admin, "/music/tags/plans/1/left?reason=id3v22");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "It has an ID3v2.2 tag: 58 files.");
	assert_contains(reply.body, "Bo Sample/Paper Album 60/02.mp3");
	assert_csp_clean(reply.body);
	save_page("tag-plan-left.html", reply.body);
	axis_test_reply_clear(&reply);
	/* (A reason of a later version, which this one has no words for.) */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_file SET reason = 'made_up' WHERE id = (SELECT max(id) FROM"
		" music_tag_file WHERE verdict = 'left')");
	reply = get_as(fx, fx->admin, "/music/tags/plans/1/left?reason=made_up");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "For another reason: 1 file.");
	axis_test_reply_clear(&reply);
	assert_status(fx, fx->admin, "/music/tags/plans/1/left?reason=read_only", 404);
	assert_status(fx, fx->admin, "/music/tags/plans/1/left?reason=%3Cb%3E", 404);
	assert_status(fx, fx->admin, "/music/tags/plans/1/left?reason=%FF", 404);
	assert_status(fx, fx->admin, "/music/tags/plans/1/left?reason=", 404);
	assert_status(fx, fx->admin, "/music/tags/plans/1/left?reason=id3v22&page=%FF", 200);
	/* No other parameter reaches the database as it came. */
	assert_status(fx, fx->admin, "/music/tags/plans/1?show=%FF&page=%FF&done=%FF", 200);
	assert_status(fx, fx->admin, "/music/tags/plans/%FF", 404);
	assert_status(fx, fx->admin, "/music/tags/plans/%FF/status", 404);
	assert_status(fx, fx->admin, "/music/tags/plans/%FF/found", 404);
	assert_status(fx, fx->admin, "/music/tags/albums/%FF", 404);
	assert_status(fx, fx->admin, "/music/tags/albums/1?page=%FF&done=%FF", 200);
	assert_status(fx, fx->admin, "/music/tags/compare?artist=%FF", 404);
	assert_status(fx, fx->admin, "/music/tags/compare?folder=%FF", 404);
	assert_status(fx, fx->admin, "/music/tags?page=%FF", 200);
	reply = post_as(fx, fx->admin, "/music/tags", "/music/tags/compare", "scope=%FF&id=%FF&confirm=%FF");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/tags", "/music/tags/compare", "scope=artist&id=%FF&confirm=yes");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	assert_status(fx, fx->admin, "/music/tags/plans/1/left", 404);

	/* An album of 30 files: 25 on a page. */
	for (i = 1; i <= 28; i++) {
		g_autofree gchar *sql = g_strdup_printf("INSERT INTO music_tag_file (tag_album_id, rel_path, verdict, reason) SELECT"
			" id, 'Bo Sample/Paper Album 9/more-%02u.mp3', 'left', 'read_only' FROM music_tag_album WHERE place = 59", i);

		axis_test_db_exec(fx->t->db, sql);
	}
	{
		g_autofree gchar *path = g_strdup_printf("/music/tags/albums/%" G_GINT64_FORMAT, query_int(fx, "SELECT album_id"
			" FROM music_tag_album WHERE place = 59"));
		g_auto(GStrv) files = NULL;

		reply = get_as(fx, fx->admin, path);
		files = g_strsplit(reply.body, "<h3", -1);
		g_assert_cmpuint(g_strv_length(files) - 1, ==, 25);
		assert_contains(reply.body, "?page=2\"");
		axis_test_reply_clear(&reply);
	}
}

/*
 * A press on Compare tags with the module's jobs running: the comparison is
 * made and its page says what came of it.  (Nothing recognized the album's
 * folder in this test, so it is left out, and has no plan to open.)
 */
static void
test_tag_plan_runs(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	(void)data;
	paper_albums(fx, 1);
	start_jobs(fx);
	press_as_admin(fx, "/music/tags/compare", "scope=album&id=1", "/music/tags/plans/1?done=started");
	g_assert_true(axis_test_wait_query(fx->t->db, "SELECT state FROM music_tag_plan", "ready", AXIS_TEST_WAIT_MS));
	reply = get_as(fx, fx->admin, "/music/tags/plans/1");
	assert_contains(reply.body, "Tags compared: Paper Album 1</h1>");
	assert_contains(reply.body, ">Done</span>");
	assert_contains(reply.body, "Left out: Axis is not sure that its folder holds this album.");
	assert_lacks(reply.body, ">Open the album&#39;s plan</a>");
	axis_test_reply_clear(&reply);
}

/* The comparison's jobs run, or ended by a cancel. */
#define TAG_JOB_RUNS "UPDATE job SET state = 'running', attempts = 1, lease_token = gen_random_uuid(), lease_expires_at =" \
	" now() + interval '1 hour', started_at = now() WHERE kind = 'music.tags_compare' AND state = 'queued'"
#define TAG_JOB_CANCELLED "UPDATE job SET state = 'cancelled', cancel_requested = true, finished_at = now()," \
	" lease_token = NULL, lease_expires_at = NULL WHERE kind = 'music.tags_compare' AND state IN ('queued', 'running')"

/*
 * Spec (music): A comparison that has some of the albums.  While every album
 * is compared, no press starts one of an artist, a folder or an album: the
 * page names the running one, says how far it is and leads to it.  It
 * keeps its albums and stays in Tag plans.  Once it is stopped, the other one
 * starts, and the stopped one goes on only after that.
 */
static void
test_tag_plans_overlap(Fixture *fx, gconstpointer data)
{
	static const gchar other[] = "A running comparison has at least one of these albums: Every album, 1 of 3 albums "
		"done. To start this one, open that comparison and stop it first, or wait until it ends.";
	g_autofree gchar *ask_folder = NULL;
	g_autofree gchar *form_folder = NULL;
	const gchar *asks[2] = { "/music/tags/compare?artist=1", NULL };
	const gchar *forms[2] = { "scope=artist&id=1&confirm=yes", NULL };
	AxisTestReply reply;
	gint64 compared;
	guint i;

	(void)data;
	paper_albums(fx, 3);
	g_assert_cmpint(tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0), ==, 1);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET state = 'planned', compared_at = now() WHERE place = 0;"
		TAG_JOB_RUNS);
	compared = query_int(fx, "SELECT album_id FROM music_tag_album WHERE place = 0");
	asks[1] = ask_folder = g_strdup_printf("/music/tags/compare?folder=%" G_GINT64_FORMAT, query_int(fx, "SELECT max(id) FROM"
		" library_root"));
	forms[1] = form_folder = g_strdup_printf("scope=folder&confirm=yes&id=%" G_GINT64_FORMAT, query_int(fx, "SELECT max(id) FROM"
		" library_root"));
	for (i = 0; i < 2; i++) {
		reply = get_as(fx, fx->admin, asks[i]);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, other);
		assert_contains(reply.body, "href=\"/music/tags/plans/1\"");
		assert_contains(reply.body, ">Open the comparison</a>");
		assert_lacks(reply.body, "name=\"confirm\"");
		assert_csp_clean(reply.body);
		save_page("tag-plans-question-held.html", reply.body);
		axis_test_reply_clear(&reply);
		press_as_admin(fx, "/music/tags/compare", forms[i], asks[i]);
	}
	/* An album that is compared there, and one that still waits. */
	for (i = 1; i <= 3; i++) {
		const gint64 album = paper_album(fx, i);
		g_autofree gchar *form = g_strdup_printf("scope=album&id=%" G_GINT64_FORMAT, album);
		g_autofree gchar *page = g_strdup_printf("/music/tags/albums/%" G_GINT64_FORMAT "?done=held", album);

		press_as_admin(fx, "/music/tags/compare", form, page);
		reply = get_as(fx, fx->admin, page);
		assert_contains(reply.body, "Nothing was started: a running comparison has this album.");
		assert_contains(reply.body, album == compared ? "A running comparison is done with this album already: Every "
			"album, 1 of 3 albums done. To compare the album again, open that comparison and stop it first, or wait until it "
			"ends." : "This album waits for its turn in a running comparison: Every album, 1 of 3 albums done. To compare "
			"it by itself, open that comparison and stop it first.");
		assert_contains(reply.body, "href=\"/music/tags/plans/1\"");
		assert_lacks(reply.body, "action=\"/music/tags/compare\"");
		save_page(album == compared ? "tag-plan-album-held-done.html" : "tag-plan-album-held.html", reply.body);
		axis_test_reply_clear(&reply);
		reply = album_page(fx, fx->admin, album);
		assert_lacks(reply.body, "action=\"/music/tags/compare\"");
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpint(query_int(fx, TAG_PLANS), ==, 1);
	g_assert_cmpint(query_int(fx, TAG_JOBS), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_album WHERE plan_id = 1"), ==, 3);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: comparison of tags * started *"), ==, 0);

	/* Told to stop: the other starts, and takes nothing from it. */
	press_as_admin(fx, "/music/tags/plans/1/stop", NULL, "done=stopping");
	reply = get_as(fx, fx->admin, "/music/tags/compare");
	assert_contains(reply.body, "An earlier comparison of these albums is being stopped.");
	axis_test_reply_clear(&reply);
	press_as_admin(fx, "/music/tags/compare", forms[0], "/music/tags/plans/2?done=started");
	axis_test_db_exec(fx->t->db, "UPDATE job SET state = 'cancelled', finished_at = now(), lease_token = NULL,"
		" lease_expires_at = NULL WHERE state = 'running'");
	reply = get_as(fx, fx->admin, "/music/tags");
	assert_contains(reply.body, ">Cancelled</span>");
	assert_contains(reply.body, "1 of 3");
	assert_contains(reply.body, "The albums of Bo Sample</a>");
	assert_lacks(reply.body, ">Done</span>");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/plans/1");
	assert_contains(reply.body, "1 of 3 albums done.");
	assert_contains(reply.body, "A running comparison has at least one of the albums that are left here: The albums of Bo "
		"Sample, 0 of 3 albums done. To go on with this one, open that comparison and stop it first, or wait until it ends.");
	assert_contains(reply.body, "href=\"/music/tags/plans/2\"");
	assert_lacks(reply.body, "Go on comparing");
	save_page("tag-plan-cancelled-held.html", reply.body);
	axis_test_reply_clear(&reply);
	press_as_admin(fx, "/music/tags/plans/1/go-on", NULL, "/music/tags/plans/1?done=held");
	reply = get_as(fx, fx->admin, "/music/tags/plans/1?done=held");
	assert_contains(reply.body, "Nothing was started: another running comparison has at least one of the albums that are "
		"left here.");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, TAG_JOBS " AND state = 'queued'"), ==, 1);
	axis_test_db_exec(fx->t->db, TAG_JOB_CANCELLED);
	press_as_admin(fx, "/music/tags/plans/1/go-on", NULL, "/music/tags/plans/1?done=going-on");
}

/*
 * Spec (music): Read-only storage.  A comparison only reads, so it starts and
 * goes on (question 41); every page of it says that nothing can be written
 * then, and leads to the setting.
 */
static void
test_tag_plans_read_only(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *page;
		const gchar *has;
	} pages[] = {
		{ "/music/tags", "href=\"/music/tags/compare\"" },
		{ "/music/tags/compare", "action=\"/music/tags/compare\"" },
		{ "/music/tags/compare?artist=1", "action=\"/music/tags/compare\"" },
		{ "/music/albums/1", "action=\"/music/tags/compare\"" },
		{ "/music/tags/albums/1", "action=\"/music/tags/compare\"" },
		{ "/music/tags/plans/1", "action=\"/music/tags/plans/1/go-on\"" }
	};
	AxisTestReply reply;
	guint i;

	(void)data;
	paper_albums(fx, 2);
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	axis_test_db_exec(fx->t->db, TAG_JOB_CANCELLED);
	for (i = 0; i < 2 * G_N_ELEMENTS(pages); i++) {
		const gboolean on = i >= G_N_ELEMENTS(pages);

		if (i == G_N_ELEMENTS(pages))
			set_read_only(fx, TRUE);
		reply = get_as(fx, fx->admin, pages[i % G_N_ELEMENTS(pages)].page);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, pages[i % G_N_ELEMENTS(pages)].has);
		if (on) {
			assert_contains(reply.body, AXIS_MUSIC_FIX_READ_ONLY_WORDS);
			assert_contains(reply.body, "disk that is mounted read-only");
			assert_contains(reply.body, "href=\"/admin/settings#setting-storage-read_only\"");
		} else {
			assert_lacks(reply.body, "Read-only storage is on");
		}
		axis_test_reply_clear(&reply);
	}
	press_as_admin(fx, "/music/tags/plans/1/go-on", NULL, "/music/tags/plans/1?done=going-on");
	axis_test_db_exec(fx->t->db, TAG_JOB_CANCELLED);
	press_as_admin(fx, "/music/tags/compare", "scope=album&id=1", "/music/tags/plans/2?done=started");
	axis_test_db_exec(fx->t->db, TAG_JOB_CANCELLED);
	press_as_admin(fx, "/music/tags/compare", "scope=all&confirm=yes", "/music/tags/plans/3?done=started");
	/* The place that the link names is there. */
	reply = get_as(fx, fx->admin, "/admin/settings");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "id=\"setting-storage-read_only\"");
	axis_test_reply_clear(&reply);
}

/*
 * What a comparison's page says fits how it stands: the page that is loaded
 * again when it ends does not say that it goes on, and one that was cancelled
 * promises no other try.
 */
static void
test_tag_plan_says(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *done;
		const gchar *says;
		gboolean     goes_on;	/* it is said while the comparison goes on, or else only when it does not */
	} notices[] = {
		{ "started", "Started. You can leave this page: the comparison goes on", TRUE },
		{ "running", "This comparison runs already, so nothing new was started.", TRUE },
		{ "going-on", "Axis goes on with the albums that are left.", TRUE },
		{ "stopping", "Axis was told to stop comparing.", FALSE },
		{ "nothing-to-stop", "There was nothing to stop", FALSE }
	};
	AxisTestReply reply;
	guint state;
	guint i;

	(void)data;
	paper_albums(fx, 3);
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET tries = 1, error = 'The disk gave an error at 01.mp3.',"
		" try_at = now() + interval '1 minute' WHERE place = 0");
	/* It goes on, is being stopped, was cancelled, and is done. */
	for (state = 0; state < 4; state++) {
		if (state == 1)
			axis_test_db_exec(fx->t->db, TAG_JOB_RUNS "; UPDATE job SET cancel_requested = true");
		else if (state == 2)
			axis_test_db_exec(fx->t->db, TAG_JOB_CANCELLED);
		else if (state == 3)
			axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET state = 'planned', compared_at = now(), try_at = NULL,"
				" error = NULL; UPDATE music_tag_plan SET state = 'ready', compared_at = now()");
		for (i = 0; i < G_N_ELEMENTS(notices); i++) {
			g_autofree gchar *path = g_strdup_printf("/music/tags/plans/1?done=%s", notices[i].done);

			reply = get_as(fx, fx->admin, path);
			if (notices[i].goes_on == (state == 0))
				assert_contains(reply.body, notices[i].says);
			else
				assert_lacks(reply.body, notices[i].says);
			axis_test_reply_clear(&reply);
		}
		reply = get_as(fx, fx->admin, "/music/tags/plans/1");
		if (state == 0) {
			assert_contains(reply.body, "1 album could not be read and is tried again later.");
			assert_contains(reply.body, "Tried 1 of 5 times; the next try is at ");
		} else if (state < 3) {
			assert_contains(reply.body, "1 album could not be read yet.");
			assert_contains(reply.body, "Could not be read: The disk gave an error at 01.mp3. Tried 1 of 5 times.");
		}
		if (state == 2)
			assert_contains(reply.body, "1 album could not be read yet. Go on comparing tries it again.");
		if (state > 0) {
			assert_lacks(reply.body, "tried again later");
			assert_lacks(reply.body, "next try");
		}
		if (state == 3)
			assert_contains(reply.body, "with 3 albums. An album that a newer comparison compared is in that one, and not "
				"counted here.");
		axis_test_reply_clear(&reply);
	}
}

/* The numbers of a running comparison are asked for again, apart from how far
 * it is and more seldom, and say when they were counted. */
static void
test_tag_plan_found(Fixture *fx, gconstpointer data)
{
	static const gchar part[] = "/music/tags/plans/1/found";
	AxisTestReply reply;

	(void)data;
	paper_albums(fx, 2);
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	reply = get_as(fx, fx->admin, "/music/tags/plans/1");
	assert_contains(reply.body, "No file was compared yet.");
	assert_contains(reply.body, "hx-get=\"/music/tags/plans/1/found\"");
	assert_contains(reply.body, "hx-trigger=\"every 60s\"");
	assert_contains(reply.body, "and again every minute while the comparison goes on.");
	assert_contains(reply.body, "This list is as it was when you opened the page.");
	axis_test_reply_clear(&reply);
	tags_compared(fx);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_plan SET state = 'comparing', compared_at = NULL; UPDATE job SET state ="
		" 'queued', finished_at = NULL");
	reply = get_part(fx, fx->admin, part);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "4 files were compared. Axis would change the tags of 2");
	assert_contains(reply.body, "left?reason=id3v22\"");
	assert_contains(reply.body, "Counted at ");
	assert_contains(reply.body, "hx-get=\"/music/tags/plans/1/found\"");
	assert_lacks(reply.body, "<h1");
	assert_lacks(reply.body, "Paper Album 1");
	axis_test_reply_clear(&reply);
	/* (How far it is comes without them, each 3 seconds.) */
	reply = get_part(fx, fx->admin, "/music/tags/plans/1/status");
	assert_lacks(reply.body, "files were compared");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_plan SET state = 'ready', compared_at = now()");
	reply = get_part(fx, fx->admin, part);
	assert_contains(reply.body, "4 files were compared.");
	assert_lacks(reply.body, "hx-get");
	assert_lacks(reply.body, "Counted at ");
	axis_test_reply_clear(&reply);
}

/* What the questions count and offer is of the artist or the folder alone:
 * the third album is Cato Example's, in a folder of its own. */
static void
test_tag_plans_counts(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *move = NULL;
	g_autofree gchar *movies = NULL;
	AxisTestReply reply;
	gint64 first;
	gint64 second;
	guint i;

	(void)data;
	paper_albums(fx, 3);
	first = query_int(fx, "SELECT max(id) FROM library_root");
	reply = get_as(fx, fx->admin, "/music/tags");
	assert_lacks(reply.body, "Compare the tags in ");
	axis_test_reply_clear(&reply);
	second = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "tapes", AXIS_MEDIA_MUSIC);
	move = g_strdup_printf("UPDATE library_file SET root_id = %" G_GINT64_FORMAT " WHERE rel_path LIKE"
		" 'Bo Sample/Paper Album 3/%%';"
		"INSERT INTO meta_music_artist (mbid, name) VALUES ('33333333-0000-4000-8000-000000000002', 'Cato Example');"
		"UPDATE meta_music_credit SET artist_id = 2 WHERE title_id = (SELECT id FROM meta_title WHERE title ="
		" 'Paper Album 3')", second);
	axis_test_db_exec(fx->t->db, move);
	for (i = 0; i < 4; i++) {
		g_autofree gchar *ask = g_strdup_printf("/music/tags/compare?%s=%" G_GINT64_FORMAT, i < 2 ? "artist" : "folder",
			i == 0 ? 1 : i == 1 ? 2 : i == 2 ? first : second);

		reply = get_as(fx, fx->admin, ask);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, i % 2 == 0 ? "Axis reads the tags of 4 files in 2 albums, one album after another" :
			"Axis reads the tags of 2 files in 1 album, one album after another");
		axis_test_reply_clear(&reply);
	}
	/* A button for each Music folder; and a Movies folder is none. */
	reply = get_as(fx, fx->admin, "/music/tags");
	for (i = 0; i < 2; i++) {
		g_autofree gchar *href = g_strdup_printf("href=\"/music/tags/compare?folder=%" G_GINT64_FORMAT "\"", i == 0 ? first :
			second);

		assert_contains(reply.body, href);
	}
	axis_test_reply_clear(&reply);
	movies = g_strdup_printf("/music/tags/compare?folder=%" G_GINT64_FORMAT, query_int(fx, "SELECT id FROM library_root WHERE"
		" media_type = 'movies'"));
	assert_status(fx, fx->admin, movies, 404);
	/* An artist with no song on disk has no Tags card. */
	reply = get_as(fx, fx->admin, "/music/artists/2");
	assert_contains(reply.body, "href=\"/music/tags/compare?artist=2\"");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "DELETE FROM music_file WHERE album_id = (SELECT max(id) FROM music_album)");
	reply = get_as(fx, fx->admin, "/music/artists/2");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "/music/tags/compare");
	axis_test_reply_clear(&reply);
	/* Another artist's comparison is not in the way of this one's. */
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ARTIST, 1);
	axis_test_db_exec(fx->t->db, "INSERT INTO music_file (album_id, file_id, format, came) SELECT (SELECT max(id) FROM"
		" music_album), id, 'mp3', 'identify' FROM library_file WHERE rel_path LIKE 'Bo Sample/Paper Album 3/%'");
	press_as_admin(fx, "/music/tags/compare", "scope=artist&id=2&confirm=yes", "/music/tags/plans/2?done=started");
}

/* Two comparisons beside each other: the files left as they are, the album's
 * card and the list are each of the right one. */
static void
test_tag_plans_apart(Fixture *fx, gconstpointer data)
{
	const gint64 album = (paper_albums(fx, 2), paper_album(fx, 1));
	AxisTestReply reply;

	(void)data;
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, album);
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, paper_album(fx, 2));
	/* The second waits for its next try. */
	axis_test_db_exec(fx->t->db, "UPDATE job SET run_at = now() + interval '1 hour' WHERE payload->>'plan' = '2'");
	reply = get_part(fx, fx->admin, "/music/tags/plans/2/status");
	assert_contains(reply.body, "It goes on at ");
	assert_lacks(reply.body, "It waits for its turn");
	axis_test_reply_clear(&reply);
	/* Cancelled: the card says so, and offers a new one. */
	axis_test_db_exec(fx->t->db, TAG_JOB_CANCELLED);
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "The comparison was cancelled. This album was not compared by then.");
	assert_contains(reply.body, ">Compare tags</button>");
	assert_lacks(reply.body, "is being compared now");
	assert_lacks(reply.body, "waits for its turn");
	axis_test_reply_clear(&reply);
	/* It failed: why. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET state = 'failed', tries = 5, error = 'It <does> not read.'");
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "The last comparison could not read this album: It &lt;does&gt; not read.");
	assert_contains(reply.body, ">Compare tags</button>");
	axis_test_reply_clear(&reply);

	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET state = 'to_compare', error = NULL");
	tags_compared(fx);
	reply = get_as(fx, fx->admin, "/music/tags/plans/1/left?reason=id3v22");
	assert_contains(reply.body, "It has an ID3v2.2 tag: 1 file.");
	assert_contains(reply.body, "Bo Sample/Paper Album 1/02.mp3");
	assert_lacks(reply.body, "Paper Album 2");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/plans/2/left?reason=id3v22");
	assert_contains(reply.body, "Bo Sample/Paper Album 2/02.mp3");
	assert_lacks(reply.body, "Paper Album 1");
	axis_test_reply_clear(&reply);
	/* One that newer ones took whole is not listed, and its page says so. */
	axis_test_db_exec(fx->t->db, "DELETE FROM music_tag_album WHERE plan_id = 1; UPDATE music_tag_plan SET state ="
		" 'superseded' WHERE id = 1");
	reply = get_as(fx, fx->admin, "/music/tags");
	assert_lacks(reply.body, "href=\"/music/tags/plans/1\"");
	assert_contains(reply.body, "href=\"/music/tags/plans/2\"");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/plans/1");
	assert_contains(reply.body, ">Replaced</span>");
	assert_contains(reply.body, "Newer comparisons took each of its albums");
	assert_lacks(reply.body, "albums done.");
	axis_test_reply_clear(&reply);
}

/* The count of "@what" in the page @body. */
static guint
times(
	const gchar *body,
	const gchar *what
){
	g_auto(GStrv) parts = g_strsplit(body, what, -1);

	return g_strv_length(parts) - 1;
}

/* A table's row, without what is around its cells: "Title|0|1". */
static gchar *
cells_of(
	const gchar *body,
	const gchar *id
){
	g_autoptr(GRegex) tags = g_regex_new("(<[^>]*>|\\s)+", 0, 0, NULL);
	g_autofree gchar *mark = g_strdup_printf("id=\"%s\"", id);
	const gchar *at = strstr(body, mark);
	const gchar *end = at != NULL ? strstr(at, "</tr>") : NULL;
	g_autofree gchar *row = end != NULL ? g_strndup(at, (gsize)(end - at)) : NULL;
	const gchar *text = row != NULL ? strchr(row, '>') : NULL;

	return text != NULL ? g_regex_replace_literal(tags, text + 1, -1, 0, "|", 0, NULL) : NULL;
}

/* The albums of the last plan as tags_compared() has them, but each of their
 * files can be written: song 2 matches already.  A run could write them. */
static void
tags_writable(Fixture *fx)
{
	tags_compared(fx);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_file SET verdict = 'matches', reason = NULL WHERE verdict = 'left'");
}

static void
fix_tags_on(
	Fixture  *fx,
	gboolean  on
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS, on ? "true" : "false", &error));
	g_assert_no_error(error);
}

/*
 * Spec (music): What a person chooses about an album's plan.  Keep as it is
 * and Skip this album are stored with who and when, are taken back, and write
 * nothing; a choice about a field compares the album again.  A viewer's post,
 * one without the token and one of made-up words change nothing.
 */
static void
test_tag_plan_choices(Fixture *fx, gconstpointer data)
{
	static const gchar *const bad[][2] = {
		{ "keep", "group=made_up&keep=yes" }, { "keep", "keep=yes" }, { "keep", "group=title" },
		{ "keep", "group=title&keep=%FF" }, { "skip", NULL }, { "skip", "skip=maybe" }, { "let", "file=1&field=title" },
		{ "let", "field=title&let=yes" }, { "let", "file=1&field=album&let=yes" }, { "let", "file=%FF&field=%FF&let=yes" }
	};
	static const gchar *const good[][2] = { { "keep", "group=title&keep=yes" }, { "skip", "skip=yes" },
		{ "let", "file=1&field=title&let=yes" } };
	static const gchar chosen[] = "SELECT (SELECT count(*) FROM music_album WHERE tags_keep <> '{}' OR tags_skipped)"
		" + (SELECT count(*) FROM music_tag_let) + (SELECT count(*) FROM music_event)";
	g_autofree gchar *page = NULL;
	g_autofree gchar *keep = NULL;
	g_autofree gchar *skip = NULL;
	AxisTestReply reply;
	gint64 album;
	gint64 events;
	guint i;

	(void)data;
	paper_albums(fx, 2);
	album = paper_album(fx, 1);
	page = g_strdup_printf("/music/tags/albums/%" G_GINT64_FORMAT, album);
	keep = g_strconcat(page, "/keep", NULL);
	skip = g_strconcat(page, "/skip", NULL);
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	tags_writable(fx);
	events = query_int(fx, chosen);
	for (i = 0; i < G_N_ELEMENTS(good); i++) {
		g_autofree gchar *path = g_strdup_printf("%s/%s", page, good[i][0]);
		g_autofree gchar *none = g_strdup_printf("/music/tags/albums/987654/%s", good[i][0]);

		reply = post_as(fx, fx->viewer, "/music", path, good[i][1]);
		g_assert_cmpuint(reply.status, ==, 403);
		axis_test_reply_clear(&reply);
		reply = post_as(fx, fx->admin, NULL, path, good[i][1]);
		g_assert_cmpuint(reply.status, ==, 403);
		axis_test_reply_clear(&reply);
		reply = post_as(fx, fx->admin, "/music/tags", none, good[i][1]);
		g_assert_cmpuint(reply.status, ==, 404);
		axis_test_reply_clear(&reply);
	}
	for (i = 0; i < G_N_ELEMENTS(bad); i++) {
		g_autofree gchar *path = g_strdup_printf("%s/%s", page, bad[i][0]);

		reply = post_as(fx, fx->admin, "/music/tags", path, bad[i][1]);
		g_assert_cmpuint(reply.status, ==, 400);
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpint(query_int(fx, chosen), ==, events);
	g_assert_cmpint(query_int(fx, TAG_PLANS), ==, 1);

	/* Kept: by whom, and compared again.  A second press changes nothing. */
	press_as_admin(fx, keep, "group=album&keep=yes&row=0&page=1", "?done=chosen&at=file-0#file-0");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE tags_keep = '{album}'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'changed' AND by_user = 'root' AND"
		" text LIKE '%keeps this field of the album%' AND created_at > now() - interval '1 minute'"), ==, 1);
	g_assert_cmpint(query_int(fx, TAG_PLANS " WHERE scope = 'album' AND state = 'comparing'"), ==, 1);
	press_as_admin(fx, keep, "group=album&keep=yes", "?done=chosen-already");
	g_assert_cmpint(query_int(fx, TAG_PLANS), ==, 2);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "What you chose for this album, or for every album, is not in the plan below");
	assert_contains(reply.body, "The comparison is not done yet.");
	assert_contains(reply.body, ">Stop keeping Album</button>");
	/* (Its row has no button now; the four others have.) */
	g_assert_cmpuint(times(reply.body, ">Keep as it is</button>"), ==, 4);
	assert_csp_clean(reply.body);
	save_page("tag-plan-album-kept.html", reply.body);
	axis_test_reply_clear(&reply);
	/* A running comparison has the album: the choice is stored, and nothing is
	 * started beside it. */
	press_as_admin(fx, keep, "group=date&keep=yes", "?done=chosen-later");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE tags_keep = '{album,date}'"), ==, 1);
	g_assert_cmpint(query_int(fx, TAG_PLANS), ==, 2);
	axis_test_db_exec(fx->t->db, TAG_JOB_CANCELLED);
	/* (With none running, a press that changes nothing starts none either.) */
	press_as_admin(fx, keep, "group=album&keep=yes", "?done=chosen-already");
	g_assert_cmpint(query_int(fx, TAG_PLANS), ==, 2);
	/* Taken back. */
	press_as_admin(fx, keep, "group=album&keep=no", "?done=chosen");
	axis_test_db_exec(fx->t->db, TAG_JOB_CANCELLED);
	press_as_admin(fx, keep, "group=date&keep=no", "?done=chosen");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE tags_keep <> '{}'"), ==, 0);
	axis_test_db_exec(fx->t->db, TAG_JOB_CANCELLED);
	reply = get_as(fx, fx->admin, page);
	assert_lacks(reply.body, "is not in the plan below");
	assert_lacks(reply.body, "Stop keeping");
	axis_test_reply_clear(&reply);

	/* Skipped: by whom, on both pages; no comparison, and the plan stays. */
	i = (guint)query_int(fx, TAG_PLANS);
	press_as_admin(fx, skip, "skip=yes", "?done=skipped");
	press_as_admin(fx, skip, "skip=yes", "?done=chosen-already");
	g_assert_cmpint(query_int(fx, TAG_PLANS), ==, i);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE tags_skipped AND tags_skipped_by = 'root' AND"
		" tags_skipped_at > now() - interval '1 minute'"), ==, 1);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "This album is skipped. root skipped it at ");
	assert_contains(reply.body, ">Stop skipping this album</button>");
	assert_contains(reply.body, "Bo Sample/Paper Album 1/01.mp3");
	assert_lacks(reply.body, ">Skip this album</button>");
	assert_lacks(reply.body, ">Keep as it is</button>");
	assert_lacks(reply.body, ">Compare again</button>");
	assert_csp_clean(reply.body);
	save_page("tag-plan-album-skipped.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "This album is skipped. root skipped it at ");
	assert_contains(reply.body, ">Stop skipping this album</button>");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/tags", keep, "group=title&keep=yes");
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	press_as_admin(fx, skip, "skip=no", "?done=not-skipped");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE tags_skipped OR tags_skipped_by IS NOT NULL"),
		==, 0);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, ">Skip this album</button>");
	assert_contains(reply.body, ">Compare again</button>");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): A song whose length is not its track's.  Its own title is
 * kept, and a person may let Axis write it, value by value, and take that
 * back; another file's number, or an album that is not the file's, is refused.
 */
static void
test_tag_plan_outlier(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = NULL;
	g_autofree gchar *let = NULL;
	g_autofree gchar *other = NULL;
	g_autofree gchar *yes = NULL;
	g_autofree gchar *no = NULL;
	AxisTestReply reply;

	(void)data;
	paper_albums(fx, 2);
	page = g_strdup_printf("/music/tags/albums/%" G_GINT64_FORMAT, paper_album(fx, 1));
	let = g_strconcat(page, "/let", NULL);
	other = g_strdup_printf("/music/tags/albums/%" G_GINT64_FORMAT "/let", paper_album(fx, 2));
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, paper_album(fx, 1));
	tags_writable(fx);
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_music_release (title_id, mbid, title, status, media_count, track_count)"
		" SELECT min(id), '77777777-0000-4000-8000-000000000001', 'Paper Album 1', 'official', 1, 1 FROM meta_title WHERE"
		" title = 'Paper Album 1'; INSERT INTO meta_music_medium (release_id, position, format, track_count) SELECT id, 1,"
		" 'CD', 1 FROM meta_music_release; INSERT INTO meta_music_recording (mbid, title, length_ms) VALUES"
		" ('44444444-0000-4000-8000-000000000001', 'Lantern Song', 250000); INSERT INTO meta_music_track (release_id,"
		" medium, position, mbid, title, length_ms, recording_id) SELECT r.id, 1, 1,"
		" '55555555-0000-4000-8000-000000000001', 'Lantern Song', 250000, c.id FROM meta_music_release r,"
		" meta_music_recording c; UPDATE music_tag_file SET track_id = (SELECT max(id) FROM meta_music_track)");
	yes = g_strdup_printf("file=%" G_GINT64_FORMAT "&field=title&let=yes&row=0", query_int(fx, "SELECT id FROM"
		" music_tag_file WHERE verdict = 'changes'"));
	no = g_strdup_printf("file=%" G_GINT64_FORMAT "&field=title&let=no&row=0", query_int(fx, "SELECT id FROM"
		" music_tag_file WHERE verdict = 'changes'"));
	reply = post_as(fx, fx->admin, "/music/tags", other, yes);
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, ">Write it too</button>");
	assert_contains(reply.body, "MusicBrainz has </span><bdi>Lantern Song</bdi>");
	axis_test_reply_clear(&reply);
	/* Not for a file whose length is not known, nor for a song that is of
	 * another album now: nothing is stored, and the page does not say that it
	 * was so already. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_file SET length_ms = NULL");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "its length or its track&#39;s is not known");
	assert_lacks(reply.body, ">Write it too</button>");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_file SET length_ms = 185000; UPDATE music_file SET album_id = (SELECT"
		" max(id) FROM music_album) WHERE id = (SELECT music_file_id FROM music_tag_file WHERE verdict = 'changes')");
	reply = post_as(fx, fx->admin, "/music/tags", let, yes);
	g_assert_cmpuint(reply.status, ==, 404);
	assert_contains(reply.body, "This plan changed since you opened the page.");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_let"), ==, 0);
	axis_test_db_exec(fx->t->db, "UPDATE music_file SET album_id = (SELECT min(id) FROM music_album) WHERE id = (SELECT"
		" music_file_id FROM music_tag_file WHERE verdict = 'changes')");
	press_as_admin(fx, let, yes, "?done=chosen&at=file-0#file-0");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_let WHERE field = 'title' AND length_ms = 185000 AND"
		" by_user = 'root'"), ==, 1);
	axis_test_db_exec(fx->t->db, TAG_JOB_CANCELLED);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "What you chose for this album, or for every album, is not in the plan below");
	assert_lacks(reply.body, ">Write it too</button>");
	axis_test_reply_clear(&reply);
	/* The yes was for that length alone. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_file SET length_ms = 186000");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, ">Write it too</button>");
	assert_lacks(reply.body, "is not in the plan below");
	axis_test_reply_clear(&reply);
	/* Kept for another reason since, the choice can still be taken back; and
	 * without one, there is none to make. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_file SET length_ms = 185000; UPDATE music_tag_change SET why ="
		" 'not_sure' WHERE field = 'title'");
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(times(reply.body, "/let\""), ==, 1);
	assert_contains(reply.body, "name=\"let\" value=\"no\"");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_let SET length_ms = 1");
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(times(reply.body, "/let\""), ==, 0);
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_let SET length_ms = 185000");
	/* As it is once the album was compared again with it. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_change SET action = 'changed', why = NULL, before_bytes = 'x' WHERE"
		" field = 'title'");
	reply = get_as(fx, fx->admin, page);
	assert_lacks(reply.body, "is not in the plan below");
	assert_contains(reply.body, "value=\"no\"");
	save_page("tag-plan-outlier.html", reply.body);
	axis_test_reply_clear(&reply);
	press_as_admin(fx, let, no, "?done=chosen&at=file-0#file-0");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_let"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE by_user = 'root' AND text LIKE"
		" '%a song whose length is not its track%'"), ==, 2);
}

/*
 * Spec (music): The ticks.  A group is ticked by default only when it adds
 * values or changes MusicBrainz ids; the numbers are of the ticked groups; a
 * person's ticks are in the address alone.  A group that nothing changes has
 * no tick.
 */
static void
test_tag_plan_groups(Fixture *fx, gconstpointer data)
{
	static const gchar page[] = "/music/tags/plans/1";
	static const gchar *const ids[] = { "release_id", "recording_id", "release_track_id", "artist_id", "album_artist_id" };
	g_autofree gchar *row = NULL;
	AxisTestReply reply;
	guint i;

	(void)data;
	paper_albums(fx, 2);
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	tags_writable(fx);
	/* The first album's release removes a label: The release is unticked. */
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "A run could write 2 albums, in one batch.");
	assert_contains(reply.body, "With these ticks, a run would write nothing.");
	g_assert_cmpuint(times(reply.body, "checked=\"checked\""), ==, 0);
	g_assert_cmpuint(times(reply.body, "type=\"checkbox\""), ==, 3);
	assert_lacks(reply.body, "id=\"tick-title\"");
	assert_lacks(reply.body, "id=\"tick-date\"");
	row = cells_of(reply.body, "tick-release");
	g_assert_cmpstr(row, ==, "|The|release|2|0|0|2|Show|10|changes|");
	assert_lacks(reply.body, ">Use Axis&#39;s ticks</a>");
	axis_test_reply_clear(&reply);
	/* Without it, it adds values alone; and an id that changes is no typed
	 * value, while a barcode that changes is. */
	axis_test_db_exec(fx->t->db, "DELETE FROM music_tag_change WHERE action = 'removed';"
		"UPDATE music_tag_change SET action = 'changed', before = 'old', before_bytes = 'old' WHERE field = 'group_id'");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "With these ticks, a run would write 2 files of 2 albums, ");
	assert_contains(reply.body, "Kept as they are, without a tick: Album artist (it would change in 2 files), Album (it would "
		"change in 2 files).");
	g_assert_cmpuint(times(reply.body, "checked=\"checked\""), ==, 1);
	assert_csp_clean(reply.body);
	save_page("tag-plan-ticks.html", reply.body);
	axis_test_reply_clear(&reply);
	for (i = 0; i < G_N_ELEMENTS(ids); i++) {
		g_autofree gchar *id = g_strdup_printf("UPDATE music_tag_change SET field = '%s' WHERE key LIKE '%%Group Id'",
			ids[i]);

		axis_test_db_exec(fx->t->db, id);
		reply = get_as(fx, fx->admin, page);
		g_assert_cmpuint(times(reply.body, "checked=\"checked\""), ==, 1);
		axis_test_reply_clear(&reply);
	}
	/* A person takes Axis's own tick away. */
	reply = get_as(fx, fx->admin, "/music/tags/plans/1?ticks=yes");
	g_assert_cmpuint(times(reply.body, "checked=\"checked\""), ==, 0);
	assert_contains(reply.body, "With these ticks, a run would write nothing.");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_change SET action = 'changed', before = 'old', before_bytes = 'old' WHERE field ="
		" 'barcode'");
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(times(reply.body, "checked=\"checked\""), ==, 0);
	axis_test_reply_clear(&reply);
	/* A person's ticks: one album has no change of Album. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_file SET size = 5000000 WHERE rel_path LIKE '%Album 2/01.mp3';"
		"DELETE FROM music_tag_change c USING music_tag_file f WHERE f.id = c.tag_file_id AND c.field = 'album' AND"
		" f.rel_path LIKE '%Album 1/%'");
	reply = get_as(fx, fx->admin, "/music/tags/plans/1?ticks=yes&tick_album=yes&show=changes");
	assert_contains(reply.body, "With these ticks, a run would write 1 file of 1 album, ");
	assert_contains(reply.body, "less than a minute at 40 MB a second.");
	g_assert_cmpuint(times(reply.body, "checked=\"checked\""), ==, 1);
	assert_contains(reply.body, ">Use Axis&#39;s ticks</a>");
	assert_contains(reply.body, "?show=all&amp;ticks=yes&amp;tick_album=yes\"");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/plans/1?ticks=yes&tick_album=yes&tick_release=yes");
	assert_contains(reply.body, "With these ticks, a run would write 2 files of 2 albums, ");
	axis_test_reply_clear(&reply);
	/* None of them, and made-up ones. */
	reply = get_as(fx, fx->admin, "/music/tags/plans/1?ticks=yes&tick_made_up=yes&tick_title=%FF");
	assert_contains(reply.body, "With these ticks, a run would write nothing.");
	axis_test_reply_clear(&reply);
	/* Nothing of it is stored, and the page has no post but Compare. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE tags_keep <> '{}'"), ==, 0);
	/* While the albums are compared the card is not there. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_plan SET state = 'comparing', compared_at = NULL; UPDATE job SET state ="
		" 'queued', finished_at = NULL");
	reply = get_as(fx, fx->admin, page);
	assert_lacks(reply.body, "What a run would write");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): Why an album is left out.  A skipped album, one with a file
 * that Axis cannot write, and one whose kept fields changed since are not of a
 * run; the counts follow, and say why.
 */
static void
test_tag_plan_left_out(Fixture *fx, gconstpointer data)
{
	static const gchar page[] = "/music/tags/plans/1";
	g_autofree gchar *row = NULL;
	const gchar *at;
	AxisTestReply reply;

	(void)data;
	paper_albums(fx, 5);
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	tags_writable(fx);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "A run could write 5 albums, in one batch.");
	assert_contains(reply.body, "10 files were compared. Axis would change the tags of 5, 5 already match");
	assert_lacks(reply.body, "Albums that a run would not write, and why:");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET tags_skipped = true WHERE id = (SELECT album_id FROM"
		" music_tag_album WHERE place = 0);"
		"UPDATE music_tag_file SET verdict = 'left', reason = 'hard_link' WHERE verdict = 'matches' AND tag_album_id ="
		" (SELECT id FROM music_tag_album WHERE place = 1);"
		"UPDATE music_album SET tags_keep = '{title}' WHERE id = (SELECT album_id FROM music_tag_album WHERE place = 2)");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "A run could write 2 albums, in one batch.");
	assert_contains(reply.body, "8 files were compared. Axis would change the tags of 4, 3 already match, and 1 would be left as "
		"it is.");
	assert_contains(reply.body, "Albums that a run would not write, and why:");
	assert_contains(reply.body, "A person skips it. (1 album)<");
	assert_contains(reply.body, "It has a file that Axis cannot write. A run writes a whole album or none of it, so that a "
		"player does not show the album as two. (1 album)<");
	assert_contains(reply.body, "What a person keeps in it changed since it was compared. Compare it again. (1 album)<");
	assert_contains(reply.body, "Left out: A person skips it.");
	assert_contains(reply.body, "Would change 1 of 2 files. What a person keeps in it changed since it was compared, so a run "
		"would not write this album.");
	/* (The skipped album's changes are not among the plan's.) */
	at = strstr(reply.body, "kind-music-tag-groups");
	at = at != NULL ? strstr(at, ">Album</td>") : NULL;
	g_assert_nonnull(at);
	row = g_strndup(at, (gsize)(strstr(at, "</tr>") - at));
	assert_contains(row, ">4<");
	assert_lacks(row, ">5<");
	save_page("tag-plan-left-out.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/plans/1?show=left");
	assert_contains(reply.body, "Left out: A person skips it.");
	assert_lacks(reply.body, "Would change 1 of 2 files.");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/plans/1?show=changes");
	assert_lacks(reply.body, "Left out: A person skips it.");
	g_assert_cmpuint(times(reply.body, "Would change 1 of 2 files."), ==, 4);
	axis_test_reply_clear(&reply);
	/* The skipped album's files are not among those left. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_file SET verdict = 'left', reason = 'hard_link' WHERE tag_album_id ="
		" (SELECT id FROM music_tag_album WHERE place = 0)");
	reply = get_as(fx, fx->admin, "/music/tags/plans/1/left?reason=hard_link");
	assert_contains(reply.body, ": 1 file.");
	axis_test_reply_clear(&reply);
	/* Taken back, it counts again. */
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET tags_skipped = false, tags_keep = '{}';"
		"UPDATE music_tag_file SET verdict = 'matches', reason = NULL WHERE verdict = 'left'");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "A run could write 4 albums, in one batch.");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): Fields kept in every album.  A plan that was compared before
 * they changed in Music settings is not current: a run could write none of
 * its albums, and the plan of each album says that it is from before.
 */
static void
test_tag_plan_keep_every(Fixture *fx, gconstpointer data)
{
	static const gchar page[] = "/music/tags/plans/1?ticks=yes&tick_album=yes";
	static const gchar behind[] = "is not in the plan below";
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;
	guint i;

	(void)data;
	paper_albums(fx, 2);
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS_KEEP, "date", &error));
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	tags_writable(fx);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET keep = '{date}'");
	/* As compared; with one more; with one less; and as compared again. */
	for (i = 0; i < 4; i++) {
		static const gchar *const keeps[] = { "date", "date\nalbum", "", "date" };
		const gboolean current = i % 3 == 0;

		g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS_KEEP, keeps[i], &error));
		g_assert_no_error(error);
		reply = get_as(fx, fx->admin, page);
		assert_contains(reply.body, current ? "With these ticks, a run would write 2 files of 2 albums, " :
			"Nothing: no album here has a change that a run could write.");
		if (current)
			assert_lacks(reply.body, "What a person keeps in it changed");
		else
			assert_contains(reply.body, "What a person keeps in it changed since it was compared. Compare it again. "
				"(2 albums)<");
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->admin, "/music/tags/plans/1/changes?group=album");
		g_assert_cmpuint(times(reply.body, "Album: "), ==, current ? 2 : 0);
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->admin, "/music/tags/albums/1");
		if (current)
			assert_lacks(reply.body, behind);
		else
			assert_contains(reply.body, behind);
		if (i == 1)
			assert_contains(reply.body, "Kept in every album: Album, Date. You choose these in ");
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpint(query_int(fx, TAG_PLANS), ==, 1);
}

/*
 * Spec (music): Show 10 changes.  Ten of a group at a time, one of each album
 * before the second of any, by what a write does; a value is text.
 */
static void
test_tag_plan_examples(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	(void)data;
	paper_albums(fx, 12);
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	tags_writable(fx);
	reply = get_as(fx, fx->admin, "/music/tags/plans/1/changes?group=release");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Changes of The release</h1>");
	g_assert_cmpuint(times(reply.body, "Album: "), ==, 10);
	/* (One of each of ten albums, though each has three.) */
	g_assert_cmpuint(times(reply.body, "MusicBrainz Release Group Id"), ==, 10);
	assert_contains(reply.body, "page=2\"");
	assert_csp_clean(reply.body);
	assert_no_action(reply.body);
	save_page("tag-plan-examples.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/plans/1/changes?group=release&show=removed&page=2");
	g_assert_cmpuint(times(reply.body, "Album: "), ==, 2);
	assert_contains(reply.body, "<code>TXXX:&lt;b&gt;LABEL&lt;/b&gt;</code>");
	assert_contains(reply.body, "it is another release&#39;s");
	assert_lacks(reply.body, "BARCODE");
	axis_test_reply_clear(&reply);
	/* What is kept is no change; and a skipped album has none here. */
	reply = get_as(fx, fx->admin, "/music/tags/plans/1/changes?group=title");
	assert_contains(reply.body, "No change here.");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET tags_skipped = true WHERE id = (SELECT album_id FROM"
		" music_tag_album WHERE place = 0)");
	reply = get_as(fx, fx->admin, "/music/tags/plans/1/changes?group=release&show=removed&page=2");
	g_assert_cmpuint(times(reply.body, "Album: "), ==, 1);
	axis_test_reply_clear(&reply);
	assert_status(fx, fx->viewer, "/music/tags/plans/1/changes?group=release", 403);
	assert_status(fx, fx->admin, "/music/tags/plans/1/changes", 404);
	assert_status(fx, fx->admin, "/music/tags/plans/1/changes?group=%FF", 404);
	assert_status(fx, fx->admin, "/music/tags/plans/%FF/changes?group=release", 404);
	assert_status(fx, fx->admin, "/music/tags/plans/1/changes?group=release&show=%FF&page=%FF", 200);
}

/*
 * Spec (music): At most 100 albums for one yes.  The numbers are of the first
 * 100 albums of the plan's order that a run could write.  The disk's room and
 * share, and how long the run takes.
 */
static void
test_tag_plan_batches(Fixture *fx, gconstpointer data)
{
	static const gchar page[] = "/music/tags/plans/1?ticks=yes&tick_release=yes";
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;

	(void)data;
	paper_albums(fx, 102);
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	tags_writable(fx);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "A run could write 102 albums. You confirm at most 100 albums at a time, in the order of "
		"the list below, so that makes 2 batches. This is the first.");
	assert_contains(reply.body, "With these ticks, a run would write 100 files of 100 albums, ");
	assert_contains(reply.body, "Disk one: ");
	assert_contains(reply.body, " there (50% of the room beyond what imports leave free).");
	save_page("tag-plan-batches.html", reply.body);
	axis_test_reply_clear(&reply);
	/* The batch is the first 100 of the plan's order, and the examples are of
	 * it: a change that only the first album has is there, and one that only
	 * the last has is not, until the first two are out of it. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_change SET field = x.name, field_group = x.name FROM (SELECT f.id,"
		" CASE a.place WHEN 0 THEN 'disc' ELSE 'compilation' END AS name FROM music_tag_file f JOIN music_tag_album a"
		" ON a.id = f.tag_album_id WHERE a.place IN (0, 101)) x WHERE x.id = tag_file_id AND field = 'album'");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "id=\"tick-disc\"");
	assert_lacks(reply.body, "id=\"tick-compilation\"");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/plans/1/changes?group=disc");
	g_assert_cmpuint(times(reply.body, "Album: "), ==, 1);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/plans/1/changes?group=compilation");
	assert_contains(reply.body, "No change here.");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET tags_skipped = true WHERE id IN (SELECT album_id FROM"
		" music_tag_album WHERE place < 2)");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "A run could write 100 albums, in one batch.");
	assert_contains(reply.body, "With these ticks, a run would write 100 files of 100 albums, ");
	assert_contains(reply.body, "id=\"tick-compilation\"");
	axis_test_reply_clear(&reply);
	/* 24 TB a file, read or written 5 times at 40 MB a second: none has room,
	 * and nothing is offered. */
	fix_tags_on(fx, TRUE);
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS_TRIED, "1 1798500000 alice", &error));
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, ">Write these tags</a>");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_file SET size = 24000000000000");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "about 83333 hours at 40 MB a second.");
	assert_contains(reply.body, "None of these albums fits, and Axis would write none of them.");
	assert_contains(reply.body, "There is not room on the disk for the new files");
	assert_lacks(reply.body, "Write these tags");
	axis_test_reply_clear(&reply);
	/* What imports leave free is no room of a run's. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_file SET size = 1000");
	axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_FREE_FLOOR, "1000000GiB", &error);
	g_assert_no_error(error);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "Fix tags may keep originals of at most 0 ");
	assert_contains(reply.body, "None of these albums fits, and Axis would write none of them.");
	axis_test_reply_clear(&reply);
	/* Without ticks there is no disk to name. */
	reply = get_as(fx, fx->admin, "/music/tags/plans/1?ticks=yes");
	assert_lacks(reply.body, "Disk one: ");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): One album first.  Until a person looked at a first album, the
 * plan of many says so; an album's own plan has no such card.
 */
static void
test_tag_plan_first(Fixture *fx, gconstpointer data)
{
	static const gchar first[] = "Write one album first, from its own plan, and look at it in your player.";
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;

	(void)data;
	paper_albums(fx, 2);
	fix_tags_on(fx, TRUE);
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	tags_writable(fx);
	reply = get_as(fx, fx->admin, "/music/tags/plans/1");
	assert_lacks(reply.body, "Write these tags");
	assert_contains(reply.body, first);
	axis_test_reply_clear(&reply);
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS_TRIED, "1 1798500000 alice", &error));
	g_assert_no_error(error);
	reply = get_as(fx, fx->admin, "/music/tags/plans/1?ticks=yes&tick_release=yes");
	assert_contains(reply.body, "Write these tags");
	assert_lacks(reply.body, first);
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "DELETE FROM music_tag_file");
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, paper_album(fx, 1));
	tags_writable(fx);
	reply = get_as(fx, fx->admin, "/music/tags/plans/2");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "What a run would write");
	axis_test_reply_clear(&reply);
}

/* ── A person confirms a run of Fix tags (task 8.7) ─────────────── */

#define TAG_RUNS     "SELECT count(*) FROM music_tag_run"
#define TAG_RUN_JOBS "SELECT count(*) FROM job WHERE kind = 'music.tags_run'"

/* The digest that the page at @path would post. */
static gchar *
write_digest(
	Fixture     *fx,
	const gchar *path
){
	static const gchar name[] = "name=\"digest\" value=\"";
	AxisTestReply reply = get_as(fx, fx->admin, path);
	const gchar *at;
	gchar *digest;

	g_assert_cmpuint(reply.status, ==, 200);
	at = strstr(reply.body, name);
	g_assert_nonnull(at);
	at += strlen(name);
	digest = g_strndup(at, 32);
	g_assert_cmpuint(strspn(digest, "0123456789abcdef"), ==, 32);
	axis_test_reply_clear(&reply);
	return digest;
}

/* A post of @form with @digest that nothing comes of: @status and @text. */
static void
assert_not_started(
	Fixture     *fx,
	const gchar *path,
	const gchar *digest,
	const gchar *form,
	guint        status,
	const gchar *text
){
	g_autofree gchar *body = g_strdup_printf("digest=%s&%s", digest, form);
	AxisTestReply reply = post_as(fx, fx->admin, "/music/tags", path, body);

	g_assert_cmpuint(reply.status, ==, status);
	if (status == 303)
		assert_contains(axis_test_reply_header(&reply, "Location"), text);
	else
		assert_contains(reply.body, text);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, TAG_RUNS), ==, 0);
	g_assert_cmpint(query_int(fx, TAG_RUN_JOBS), ==, 0);
}

#define EVERY_TICK "tick_title=yes&tick_artist=yes&tick_album_artist=yes&tick_album=yes&tick_track=yes&tick_disc=yes" \
	"&tick_date=yes&tick_original_date=yes&tick_release=yes&tick_compilation=yes"

/*
 * Spec (music): A run starts by a person's yes alone.  While Fix tags is off,
 * storage is read-only or originals are not kept, no page has a button that
 * writes and a post starts nothing.  With it on, the album's plan leads to a
 * page that says what happens; opening it starts nothing; its post makes one
 * run of what it showed, and one job.  The run can be stopped.
 */
static void
test_tag_plan_write(Fixture *fx, gconstpointer data)
{
	static const gchar path[] = "/music/tags/plans/1/write";
	static const gchar form[] = EVERY_TICK "&keep_date=yes&window_from=01:00&window_to=07:30";
	g_autoptr(GError) error = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *body = NULL;
	g_autofree gchar *goes_on = NULL;
	AxisTestReply reply;
	gint64 album;
	guint i;

	(void)data;
	paper_albums(fx, 2);
	album = paper_album(fx, 1);
	page = g_strdup_printf("/music/tags/albums/%" G_GINT64_FORMAT, album);
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, album);
	tags_writable(fx);
	fix_tags_on(fx, TRUE);
	digest = write_digest(fx, path);
	for (i = 0; i < 3; i++) {
		static const gchar *const why[] = { "Fix tags is off.", "Read-only storage is on, so Axis writes no file.",
			"Keep replaced files is set to less than a day." };

		if (i == 0)
			fix_tags_on(fx, FALSE);
		else if (i == 1)
			set_read_only(fx, TRUE);
		else
			g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_RETENTION, "43200", &error));
		reply = get_as(fx, fx->admin, page);
		assert_contains(reply.body, "Axis does not write this album now.");
		assert_contains(reply.body, why[i]);
		assert_lacks(reply.body, "Write these tags");
		assert_lacks(reply.body, path);
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->admin, path);
		g_assert_cmpuint(reply.status, ==, 409);
		assert_contains(reply.body, why[i]);
		assert_lacks(reply.body, "name=\"digest\"");
		axis_test_reply_clear(&reply);
		assert_not_started(fx, path, digest, form, 409, why[i]);
		if (i == 0)
			fix_tags_on(fx, TRUE);
		else if (i == 1)
			set_read_only(fx, FALSE);
	}
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_RETENTION, "172800", &error));
	g_assert_no_error(error);

	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "href=\"/music/tags/plans/1/write\"");
	assert_contains(reply.body, ">Write these tags</a>");
	assert_lacks(reply.body, "Write the files Axis can");
	assert_csp_clean(reply.body);
	save_page("tag-plan-write-offer.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Write these tags?");
	assert_contains(reply.body, "Paper Album 1");
	assert_contains(reply.body, "Axis writes the tags of 1 file of 1 album, ");
	assert_contains(reply.body, "The release in 1 file (1 added, 1 removed)");
	assert_contains(reply.body, "Album artist in 1 file (1 in style only)");
	assert_contains(reply.body, "The original goes to the recycle folder of its disk.");
	assert_lacks(reply.body, "This version of Axis has no button");
	assert_contains(reply.body, "The originals stay in the recycle folder for 2 days after their album is written, and those "
		"of this first album until you say that it looks right, and take up room there. Until Axis removes them then, Undo this album puts each file back "
		"byte for byte.");
	assert_contains(reply.body, "Keep each file&#39;s date");
	assert_contains(reply.body, ">Write these tags</button>");
	/* "Leave both empty for any time": neither hour is required. */
	{
		static const gchar *const hours[] = { "id=\"write-from\"", "id=\"write-to\"" };
		guint h;

		for (h = 0; h < G_N_ELEMENTS(hours); h++) {
			const gchar *box = strstr(reply.body, hours[h]);
			g_autofree gchar *tag = NULL;

			g_assert_nonnull(box);
			while (box > reply.body && *box != '<')
				box--;
			tag = g_strndup(box, (gsize)(strchr(box, '>') - box));
			assert_lacks(tag, "required");
		}
	}
	assert_contains(reply.body, ">Leave the files as they are</a>");
	/* (Whether the button is the filled one, now that Undo exists, is the
	 * owner's to say: design.md section 13.) */
	assert_lacks(reply.body, "button-primary");
	/* What can go wrong, before the press: also that then no other album is
	 * written, since this is the first. */
	assert_contains(reply.body, "If a file fails a check, Axis puts the album&#39;s originals back. A file that another program "
		"holds or changes by then can stay with the new tags");
	assert_contains(reply.body, "This is the first album that Fix tags writes. If it ends with new tags in some files and "
		"originals in the others, Axis writes no other album until this one is undone.");
	/* The files by their names. */
	assert_contains(reply.body, "Show the files");
	assert_contains(reply.body, "Bo Sample/Paper Album 1/01.mp3");
	assert_lacks(reply.body, "Bo Sample/Paper Album 1/02.mp3");
	assert_csp_clean(reply.body);
	save_page("tag-plan-write.html", reply.body);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, TAG_RUNS), ==, 0);

	/* Not a viewer's, not without the token, not of made-up words. */
	body = g_strdup_printf("digest=%s&%s", digest, form);
	assert_status(fx, fx->viewer, path, 403);
	reply = post_as(fx, fx->viewer, "/music", path, body);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, NULL, path, body);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, TAG_RUNS), ==, 0);
	assert_not_started(fx, path, "", form, 400, "Open the plan again");
	assert_not_started(fx, path, digest, EVERY_TICK "&window_from=01:00", 400, "Give both hours");
	assert_not_started(fx, path, digest, EVERY_TICK "&window_from=25:00&window_to=07:00", 400, "Give both hours");
	assert_not_started(fx, path, digest, "keep_date=yes", 409, "No field is ticked");
	assert_not_started(fx, "/music/tags/plans/99/write", digest, form, 404, "There is no such comparison");

	press_as_admin(fx, path, body, "done=write-started");
	g_assert_cmpint(query_int(fx, TAG_RUN_JOBS " AND state = 'queued'"), ==, 1);
	g_assert_cmpint(query_int(fx, TAG_RUNS " WHERE plan_id = 1 AND state = 'waiting' AND cardinality(field_groups) = 10"
		" AND keep_date AND NOT partial AND window_start = 60 AND window_end = 450 AND confirmed_by <> ''"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_album WHERE run_id = 1"), ==, 1);
	/* The second post of a double click starts nothing more, and leads to the
	 * run that the first one started: nobody is told that nothing is written. */
	press_as_admin(fx, path, body, "?done=write-goes-on");
	g_assert_cmpint(query_int(fx, TAG_RUNS), ==, 1);
	g_assert_cmpint(query_int(fx, TAG_RUN_JOBS), ==, 1);
	goes_on = g_strconcat(page, "?done=write-goes-on", NULL);
	reply = get_as(fx, fx->admin, goes_on);
	assert_contains(reply.body, "Fix tags is writing already. This press started nothing more.");
	assert_lacks(reply.body, "Nothing is written");
	assert_contains(reply.body, "Fix tags will write this album in the run that goes on now.");
	assert_contains(reply.body, ">Stop writing</button>");
	assert_lacks(reply.body, "Write these tags");
	assert_lacks(reply.body, "They look right");
	assert_csp_clean(reply.body);
	save_page("tag-plan-run-waits.html", reply.body);
	axis_test_reply_clear(&reply);

	reply = post_as(fx, fx->viewer, "/music", "/music/tags/runs/1/stop", "");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, TAG_RUNS " WHERE stop_asked"), ==, 0);
	press_as_admin(fx, "/music/tags/runs/1/stop", "", "done=write-stopping");
	g_assert_cmpint(query_int(fx, TAG_RUNS " WHERE stop_asked"), ==, 1);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "It was told to stop");
	assert_lacks(reply.body, "Stop writing");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_run SET state = 'stopped', ended_at = now()");
	press_as_admin(fx, "/music/tags/runs/1/stop", "", "done=write-ended");
	/* The old page is no yes to another run, though the plan is as it was. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET run_id = NULL");
	press_as_admin(fx, path, body, "done=write-changed");
	g_assert_cmpint(query_int(fx, TAG_RUNS), ==, 1);
	g_free(digest);
	digest = write_digest(fx, path);
	g_free(body);
	body = g_strdup_printf("digest=%s&%s", digest, form);
	press_as_admin(fx, path, body, "done=write-started");
	g_assert_cmpint(query_int(fx, TAG_RUNS), ==, 2);
	reply = post_as(fx, fx->admin, "/music/tags", "/music/tags/runs/99/stop", "");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): A yes to a page that is not the plan any more writes nothing.
 * Each of these comes between the page and the post, which starts nothing and
 * shows the plan again.
 */
static void
test_tag_plan_stale_form(Fixture *fx, gconstpointer data)
{
	static const gchar path[] = "/music/tags/plans/1/write";
	static const gchar *const changes[][2] = {
		/* The file is another. */
		{ "UPDATE music_tag_file SET size = 1001 WHERE verdict = 'changes'", "UPDATE music_tag_file SET size = 1" },
		/* A person skips the album, or keeps another field. */
		{ "UPDATE music_album SET tags_skipped = true", "UPDATE music_album SET tags_skipped = false" },
		{ "UPDATE music_album SET tags_keep = '{title}'", "UPDATE music_album SET tags_keep = '{}'" },
		/* A file can no longer be written. */
		{ "UPDATE music_tag_file SET verdict = 'left', reason = 'id3v22' WHERE verdict = 'matches'",
		  "UPDATE music_tag_file SET verdict = 'matches', reason = NULL WHERE verdict = 'left'" },
		/* A song is no longer surely on its track. */
		{ "UPDATE music_tag_file SET track_writes = true WHERE verdict = 'changes'",
		  "UPDATE music_tag_file SET track_writes = false WHERE verdict = 'changes'" },
		/* A newer comparison took the album. */
		{ "UPDATE music_tag_plan SET state = 'superseded'", "UPDATE music_tag_plan SET state = 'ready'" }
	};
	g_autofree gchar *digest = NULL;
	g_autofree gchar *body = NULL;
	g_autofree gchar *where = NULL;
	AxisTestReply reply;
	guint i;

	(void)data;
	paper_albums(fx, 1);
	where = g_strdup_printf("/music/tags/albums/%" G_GINT64_FORMAT "?done=write-changed", paper_album(fx, 1));
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, paper_album(fx, 1));
	tags_writable(fx);
	fix_tags_on(fx, TRUE);
	digest = write_digest(fx, path);
	for (i = 0; i < G_N_ELEMENTS(changes); i++) {
		g_test_message("%s", changes[i][0]);
		axis_test_db_exec(fx->t->db, changes[i][0]);
		assert_not_started(fx, path, digest, EVERY_TICK, 303, where);
		axis_test_db_exec(fx->t->db, changes[i][1]);
	}
	/* Nor other fields than the page had, or part of an album unasked. */
	assert_not_started(fx, path, digest, "tick_release=yes", 303, where);
	assert_not_started(fx, path, digest, EVERY_TICK "&partial=yes", 303, where);
	reply = get_as(fx, fx->admin, where);
	assert_contains(reply.body, "Nothing was confirmed and nothing is written: the plan changed since the page was shown.");
	axis_test_reply_clear(&reply);
	/* And as it was, it is. */
	body = g_strdup_printf("digest=%s&%s", digest, EVERY_TICK);
	press_as_admin(fx, path, body, "done=write-started");
	g_assert_cmpint(query_int(fx, TAG_RUNS), ==, 1);
}

/*
 * Spec (music): One album first, and They look right.  Once a first album is
 * written, its page asks; no other album and no plan of many is offered or
 * started until a person answered.  The answer is asked of an album that was
 * written whole.  Then the plan of many leads to the confirmation with its
 * ticks, which the run carries.
 */
static void
test_tag_plan_right(Fixture *fx, gconstpointer data)
{
	static const gchar many[] = "/music/tags/plans/2/write?ticks=yes&tick_release=yes";
	g_autofree gchar *page = NULL;
	g_autofree gchar *right = NULL;
	g_autofree gchar *body = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *tried = NULL;
	g_autofree gchar *other = NULL;
	g_autofree gchar *wrong = NULL;
	AxisTestReply reply;
	gint64 first;

	(void)data;
	paper_albums(fx, 3);
	first = paper_album(fx, 1);
	page = g_strdup_printf("/music/tags/albums/%" G_GINT64_FORMAT, first);
	right = g_strconcat(page, "/right", NULL);
	fix_tags_on(fx, TRUE);
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, first);
	tags_writable(fx);
	/* Before anything is written there is nothing to answer. */
	reply = post_as(fx, fx->admin, "/music/tags", right, "");
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_run (plan_id, state, field_groups, room_share, confirmed_by, ended_at)"
		" VALUES (1, 'done', '{release}', 50, 'alice', now());"
		"UPDATE music_tag_album SET state = 'written', run_id = 1, ended_at = now()");
	/* The others, compared since. */
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_plan (scope, label, made_by, state, compared_at) VALUES ('all', 'every album',"
		" 'alice', 'ready', now());"
		"INSERT INTO music_tag_album (plan_id, album_id, place, state, compared_at) SELECT 2, id, row_number() OVER (ORDER BY"
		" id) - 1, 'planned', now() FROM music_album WHERE id NOT IN (SELECT album_id FROM music_tag_album);"
		"INSERT INTO music_tag_file (tag_album_id, music_file_id, library_file_id, root_id, rel_path, verdict, inode, size,"
		" mtime_sec, mtime_nsec, ctime_sec, ctime_nsec, nlink, mode, uid, gid, region_sum, audio, outlier, fields,"
		" track_writes) SELECT a.id, m.id, l.id, l.root_id, l.rel_path, 'changes', 1, 1000, 1, 0, 1, 0, 1, 420, 1000, 1000,"
		" repeat('a', 64), 'mp3', false, '{}', false FROM music_tag_album a JOIN music_file m ON m.album_id = a.album_id"
		" JOIN library_file l ON l.id = m.file_id WHERE a.plan_id = 2;"
		"INSERT INTO music_tag_change (tag_file_id, field, field_group, key, place, action, before, before_bytes, after)"
		" SELECT f.id, x.* FROM music_tag_file f JOIN music_tag_album a ON a.id = f.tag_album_id, (VALUES"
		" ('group_id', 'release', 'TXXX:MusicBrainz Release Group Id', 0, 'added', NULL, NULL::bytea,"
		"  '66666666-0000-4000-8000-000000000001'),"
		" ('album', 'album', 'TALB', 0, 'changed', 'Old', '\\x00'::bytea, 'New')) x WHERE a.plan_id = 2");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "Fix tags wrote this album.");
	assert_contains(reply.body, "Play a few of these songs, and look at the album in your player.");
	assert_contains(reply.body, ">They look right</button>");
	assert_csp_clean(reply.body);
	save_page("tag-plan-look-right.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/plans/2");
	assert_contains(reply.body, "Write one album first, from its own plan, and look at it in your player.");
	assert_lacks(reply.body, "Write these tags");
	axis_test_reply_clear(&reply);
	assert_status(fx, fx->admin, many, 409);
	/* Nor is another album offered, from a plan of its own: only its page says
	 * why, and no answer is taken of an album that nobody wrote. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_plan SET scope = 'album', album_id = (SELECT min(album_id) FROM"
		" music_tag_album WHERE plan_id = 2) WHERE id = 2");
	other = g_strdup_printf("/music/tags/albums/%" G_GINT64_FORMAT, paper_album(fx, 2));
	reply = get_as(fx, fx->admin, other);
	assert_contains(reply.body, "Fix tags wrote a first album. Look at it in your player");
	assert_lacks(reply.body, "Write these tags");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_plan SET scope = 'all', album_id = NULL WHERE id = 2");
	wrong = g_strconcat(other, "/right", NULL);
	reply = post_as(fx, fx->admin, "/music/tags", wrong, "");
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	g_assert_false(axis_music_fix_tags_tried(fx->music));
	/* Nor while another album is in hand, or part written. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET state = 'part_written', reason = 'read_back', ended_at = now(),"
		" run_id = 1 WHERE plan_id = 2 AND place = 0");
	reply = post_as(fx, fx->admin, "/music/tags", right, "");
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	g_assert_false(axis_music_fix_tags_tried(fx->music));
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET state = 'planned', reason = NULL, ended_at = NULL, run_id = NULL"
		" WHERE plan_id = 2 AND place = 0");
	/* One that is not whole has no such question, and the page says what comes
	 * of that: no other album is written. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET state = 'part_written', reason = 'changed_since_plan'"
		" WHERE id = 1");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "Some have the new tags, and some are the originals.");
	assert_contains(reply.body, "Axis writes no other album until its undo put every file back.");
	assert_lacks(reply.body, "They look right");
	save_page("tag-plan-first-in-part.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/plans/2");
	assert_contains(reply.body, "The first album that Fix tags wrote is written in part");
	assert_lacks(reply.body, "Write one album first");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/tags", right, "");
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET state = 'written', reason = NULL WHERE id = 1");
	reply = post_as(fx, fx->viewer, "/music", right, "");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_false(axis_music_fix_tags_tried(fx->music));

	press_as_admin(fx, right, "", "done=right");
	g_assert_true(axis_music_fix_tags_tried(fx->music));
	tried = axis_settings_get_string(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS_TRIED);
	body = g_strdup_printf("%" G_GINT64_FORMAT " ", first);
	g_assert_true(g_str_has_prefix(tried, body));
	press_as_admin(fx, right, "", "done=right-already");
	reply = get_as(fx, fx->admin, page);
	assert_lacks(reply.body, "They look right");
	axis_test_reply_clear(&reply);

	reply = get_as(fx, fx->admin, "/music/tags/plans/2?ticks=yes&tick_release=yes");
	assert_contains(reply.body, "href=\"/music/tags/plans/2/write?ticks=yes&amp;tick_release=yes\"");
	assert_contains(reply.body, ">Write these tags</a>");
	save_page("tag-plan-many-write.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, many);
	assert_contains(reply.body, "Axis writes the tags of 4 files of 2 albums, ");
	assert_contains(reply.body, "The release in 4 files (4 added)");
	assert_contains(reply.body, "Kept as they are, without a tick: Album (it would change in 4 files).");
	assert_contains(reply.body, "Show the albums");
	assert_contains(reply.body, ">Paper Album 2</a><span>: 2 files</span>");
	assert_contains(reply.body, ">Paper Album 3</a><span>: 2 files</span>");
	assert_lacks(reply.body, "another confirmation");
	assert_lacks(reply.body, "This is the first album that Fix tags writes.");
	assert_lacks(reply.body, "button-primary");
	assert_contains(reply.body, "name=\"tick_release\"");
	assert_lacks(reply.body, "name=\"tick_album\"");
	assert_csp_clean(reply.body);
	save_page("tag-plan-many-confirm.html", reply.body);
	axis_test_reply_clear(&reply);
	/* (A yes there would be to both albums.) */
	reply = get_as(fx, fx->admin, other);
	assert_contains(reply.body, "This plan is from a comparison of more than one album.");
	assert_lacks(reply.body, "Write these tags");
	axis_test_reply_clear(&reply);
	digest = write_digest(fx, many);
	g_free(body);
	body = g_strdup_printf("digest=%s&tick_release=yes", digest);
	press_as_admin(fx, "/music/tags/plans/2/write", body, "/music/tags/plans/2?done=write-started");
	g_assert_cmpint(query_int(fx, TAG_RUNS " WHERE plan_id = 2 AND field_groups = '{release}' AND window_start IS NULL"), ==,
		1);
	reply = get_as(fx, fx->admin, many);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Fix tags is writing already.");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET state = 'put_back', reason = 'read_back', said = '01.mp3: made up',"
		" ended_at = now() WHERE plan_id = 2 AND place = 0");
	reply = get_as(fx, fx->admin, "/music/tags/plans/2");
	assert_contains(reply.body, "A run of this comparison waits.");
	assert_contains(reply.body, "Put back: 1 album");
	assert_contains(reply.body, "Still to write: 1 album");
	assert_contains(reply.body, "put back; each file is the original again.");
	assert_contains(reply.body, "01.mp3: made up");
	assert_contains(reply.body, ">Stop writing</button>");
	assert_csp_clean(reply.body);
	save_page("tag-plan-many-run.html", reply.body);
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): Write the files Axis can.  An album with a file that Axis
 * cannot write is written only by a press of its own, whose page says that a
 * player may show the album as two; and one with a song that nothing puts on
 * its track, or that an earlier version compared, has no button.
 */
static void
test_tag_plan_write_part(Fixture *fx, gconstpointer data)
{
	static const gchar path[] = "/music/tags/plans/1/write";
	static const gchar part[] = "/music/tags/plans/1/write?partial=yes";
	g_autofree gchar *page = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *body = NULL;
	AxisTestReply reply;

	(void)data;
	paper_albums(fx, 1);
	page = g_strdup_printf("/music/tags/albums/%" G_GINT64_FORMAT, paper_album(fx, 1));
	fix_tags_on(fx, TRUE);
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, paper_album(fx, 1));
	tags_compared(fx);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "href=\"/music/tags/plans/1/write?partial=yes\"");
	assert_contains(reply.body, ">Write the files Axis can</a>");
	assert_lacks(reply.body, "Write these tags");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, part);
	assert_contains(reply.body, "Write the files Axis can?");
	assert_contains(reply.body, "1 file stays as it is, because Axis cannot write it. A player may then show this album as two");
	assert_contains(reply.body, "Bo Sample/Paper Album 1/02.mp3: It has an ID3v2.2 tag.");
	/* (What the button sends beside the digest: without it the yes is to
	 * another batch.) */
	assert_contains(reply.body, "name=\"partial\" value=\"yes\"");
	assert_csp_clean(reply.body);
	save_page("tag-plan-write-part.html", reply.body);
	axis_test_reply_clear(&reply);
	digest = write_digest(fx, part);
	assert_not_started(fx, path, digest, EVERY_TICK, 303, "done=write-changed");
	/* Not a song that nothing in its file puts on its track. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_file SET track_writes = true WHERE verdict = 'changes'");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "Nothing in one of its files says by itself that the file is the track");
	assert_lacks(reply.body, path);
	axis_test_reply_clear(&reply);
	assert_not_started(fx, path, digest, EVERY_TICK "&partial=yes", 303, "done=write-changed");
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_file SET track_writes = NULL WHERE verdict = 'changes'");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "An earlier version of Axis compared it");
	assert_lacks(reply.body, path);
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_file SET track_writes = true, track_by = 'title' WHERE verdict = 'changes'");
	body = g_strdup_printf("digest=%s&partial=yes&%s", digest, EVERY_TICK);
	press_as_admin(fx, path, body, "done=write-started");
	g_assert_cmpint(query_int(fx, TAG_RUNS " WHERE partial"), ==, 1);
}

#define TICK_RELEASE "/music/tags/plans/1/write?ticks=yes&tick_release=yes"

/* A plan of @n albums that Fix tags may write. */
static void
many_ready(
	Fixture *fx,
	guint    n
){
	g_autoptr(GError) error = NULL;

	paper_albums(fx, n);
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	tags_writable(fx);
	fix_tags_on(fx, TRUE);
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS_TRIED, "1 1798500000 alice", &error));
	g_assert_no_error(error);
}

/*
 * Spec (music): A yes covers at most 100 albums, and those that the page
 * showed.  The page names them, and says how many are left for another; the
 * post takes the first 100 of the plan's order, whatever else the form says.
 * With "slide", a person skips one of them between the count and the choice of
 * the albums: nothing is confirmed, rather than the 101st in its place.
 */
static void
test_tag_plan_hundred(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *digest = NULL;
	g_autofree gchar *body = NULL;
	AxisTestReply reply;
	guint i;

	many_ready(fx, 102);
	reply = get_as(fx, fx->admin, TICK_RELEASE);
	assert_contains(reply.body, "Axis writes the tags of 100 files of 100 albums, ");
	g_assert_cmpuint(times(reply.body, "</a><span>: 1 file</span>"), ==, 100);
	for (i = 99; i < 102; i++) {
		g_autofree gchar *sql = g_strdup_printf("SELECT '>' || t.title || '</a><span>: 1 file</span>' FROM music_tag_album a"
			" JOIN music_album m ON m.id = a.album_id JOIN meta_title t ON t.id = m.title_id WHERE a.place = %u", i);
		g_autofree gchar *item = axis_test_db_query(fx->t->db, sql);

		if (i == 99)
			assert_contains(reply.body, item);
		else
			assert_lacks(reply.body, item);
	}
	assert_contains(reply.body, "2 more albums need another confirmation: one covers at most 100.");
	assert_csp_clean(reply.body);
	save_page("tag-plan-hundred.html", reply.body);
	axis_test_reply_clear(&reply);
	digest = write_digest(fx, TICK_RELEASE);
	body = g_strdup_printf("digest=%s&tick_release=yes&album=101&album=102&albums=102&limit=1000&scope=all", digest);
	if (data != NULL) {
		axis_test_db_exec(fx->t->db, "CREATE FUNCTION skip_first() RETURNS trigger LANGUAGE plpgsql AS 'BEGIN UPDATE"
			" music_album SET tags_skipped = true WHERE id = (SELECT album_id FROM music_tag_album WHERE place = 0);"
			" RETURN NEW; END';"
			"CREATE TRIGGER skip_first AFTER INSERT ON music_tag_run FOR EACH ROW EXECUTE FUNCTION skip_first()");
		press_as_admin(fx, "/music/tags/plans/1/write", body, "done=write-changed");
		g_assert_cmpint(query_int(fx, TAG_RUNS), ==, 0);
		g_assert_cmpint(query_int(fx, TAG_RUN_JOBS), ==, 0);
		return;
	}
	press_as_admin(fx, "/music/tags/plans/1/write", body, "done=write-started");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_album WHERE run_id = 1"), ==, 100);
	g_assert_cmpint(query_int(fx, "SELECT min(place) FROM music_tag_album WHERE run_id = 1"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT max(place) FROM music_tag_album WHERE run_id = 1"), ==, 99);
}

/*
 * Spec (music): The files left as they are, counted first.  The page that
 * confirms a run of many albums counts by reason the files that Axis cannot
 * write in all of the comparison, and what the old tags of the files that it
 * writes mean: of those alone.
 */
static void
test_tag_plan_confirm_counts(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	(void)data;
	many_ready(fx, 5);
	/* Song 1 of album 1 is written, with a tag of version 2.4, an ID3v1 tag and
	 * no APEv2 tag; song 2 would change by its title alone, which has no tick.
	 * 2 and 3 have a file that Axis cannot write; a person skips 4, which
	 * has one too; 5 matches. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_file SET id3_version = '2.4', apev2 = false, apev2_keys = '{}'"
		" WHERE rel_path LIKE '%Album 1/%';"
		"UPDATE music_tag_file SET verdict = 'changes', track_writes = false WHERE rel_path LIKE '%Album 1/02.mp3';"
		"INSERT INTO music_tag_change (tag_file_id, field, field_group, key, place, action, before, before_bytes, after)"
		" SELECT id, 'title', 'title', 'TIT2', 0, 'changed', 'x', '\\x00', 'Paper Harbour' FROM music_tag_file WHERE rel_path LIKE"
		" '%Album 1/02.mp3';"
		"UPDATE music_tag_file SET verdict = 'left', reason = 'hard_link' WHERE rel_path LIKE '%Album 2/02.mp3';"
		"UPDATE music_tag_file SET verdict = 'left', reason = 'unsynchronised' WHERE rel_path LIKE '%Album 3/%';"
		"UPDATE music_tag_file SET verdict = 'left', reason = 'extended_header' WHERE rel_path LIKE '%Album 4/%';"
		"UPDATE music_tag_file SET verdict = 'matches' WHERE rel_path LIKE '%Album 5/%';"
		"UPDATE music_album SET tags_skipped = true WHERE id = (SELECT a.id FROM music_album a JOIN meta_title t"
		" ON t.id = a.title_id WHERE t.title = 'Paper Album 4')");
	reply = get_as(fx, fx->admin, TICK_RELEASE);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Axis writes the tags of 1 file of 1 album, ");
	assert_contains(reply.body, "Axis cannot write 3 files of this comparison. This run leaves each album with such a file as "
		"it is, whole:");
	assert_contains(reply.body, "Its tag is unsynchronised: </span><a href=\"/music/tags/plans/1/left?reason=unsynchronised\">"
		"2 files</a>");
	assert_contains(reply.body, "It has another hard link: </span><a href=\"/music/tags/plans/1/left?reason=hard_link\">"
		"1 file</a>");
	assert_lacks(reply.body, "extended header");
	assert_contains(reply.body, "1 file has an ID3v2.4 tag.");
	assert_contains(reply.body, "After the audio, 1 file has an old ID3v1 tag, and 0 files have an APEv2 tag.");
	assert_lacks(reply.body, "holds a title");
	assert_csp_clean(reply.body);
	save_page("tag-plan-confirm-counts.html", reply.body);
	axis_test_reply_clear(&reply);
	/* With none, the page has no such list. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_file SET verdict = 'matches', reason = NULL WHERE verdict = 'left';"
		"UPDATE music_tag_file SET id3v1 = false, apev2 = false, apev2_keys = '{}', id3_version = '2.3'");
	reply = get_as(fx, fx->admin, TICK_RELEASE);
	assert_contains(reply.body, "Axis writes the tags of ");
	assert_lacks(reply.body, "Axis cannot write");
	assert_lacks(reply.body, "After the audio");
	assert_lacks(reply.body, "ID3v2.4");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): The room is what the run goes by.  An album that does not fit
 * has no button, and a post for it starts nothing; of albums that fit in part,
 * the page says how many; and what Fix tags holds already counts.
 */
static void
tag_plan_room(
	Fixture  *fx,
	gboolean  part
){
	static const gchar path[] = "/music/tags/plans/1/write";
	g_autoptr(AxisVolumeInfo) info = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *body = NULL;
	g_autofree gchar *sql = NULL;
	AxisTestReply reply;

	info = axis_storage_get_volume(fx->t->storage, fx->volume_id);
	g_assert_nonnull(info);
	g_assert_true(info->has_space);
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_FREE_FLOOR, "0", &error));
	g_assert_no_error(error);
	if (part) {
		many_ready(fx, 4);
		/* (A fifth of the free room each, of which half is the share.) */
		/* (The last is small: it waits behind the third, and does not pass it.) */
		sql = g_strdup_printf("UPDATE music_tag_file SET size = CASE WHEN id = (SELECT max(id) FROM music_tag_file WHERE verdict = 'changes') THEN 1"
			" ELSE %" G_GUINT64_FORMAT " END", info->available_bytes / 5);
		axis_test_db_exec(fx->t->db, sql);
		reply = get_as(fx, fx->admin, TICK_RELEASE);
		assert_contains(reply.body, "There is room for 2 of them now. The run waits with the others until Axis removes "
			"originals that it kept, which can take days, and no other run can start in that time.");
		assert_contains(reply.body, "That is room for 2 of the 4 albums now, ");
		assert_contains(reply.body, " 2 wait until Axis removes originals that it kept.");
		assert_lacks(reply.body, "There is room for only");
		assert_contains(reply.body, ">Write these tags</button>");
		save_page("tag-plan-room-part.html", reply.body);
		axis_test_reply_clear(&reply);
		/* What earlier runs hold there: twice what the disk has free, so that
		 * the share is more than taken, also when another program frees some of
		 * the disk meanwhile.  (With as much as is free, a little more room let
		 * the small album in.) */
		g_free(sql);
		sql = g_strdup_printf("INSERT INTO import_recycle (volume_id, original_path, recycle_path, size, inode, how, state,"
			" owner_module, owner_id, owner_items) SELECT f.volume_id, f.rel_path, '.axis-recycle/made-up.mp3', %" G_GUINT64_FORMAT ","
			" f.inode, 'linked', 'kept', 'music', 1, '{}' FROM library_file f WHERE f.id = (SELECT max(library_file_id) FROM"
			" music_tag_file);"
			"UPDATE music_tag_file SET recycle_id = (SELECT max(id) FROM import_recycle) WHERE library_file_id ="
			" (SELECT max(library_file_id) FROM music_tag_file)", info->available_bytes * 2);
		axis_test_db_exec(fx->t->db, sql);
		reply = get_as(fx, fx->admin, "/music/tags/plans/1?ticks=yes&tick_release=yes");
		assert_contains(reply.body, " of earlier runs. None of these albums fits, and Axis would write none of them.");
		assert_lacks(reply.body, "Write these tags");
		axis_test_reply_clear(&reply);
		assert_status(fx, fx->admin, TICK_RELEASE, 409);
		/* Once they have an end, the albums wait for it. */
		axis_test_db_exec(fx->t->db, "UPDATE import_recycle SET remove_after = now() + interval '1 day'");
		reply = get_as(fx, fx->admin, TICK_RELEASE);
		assert_contains(reply.body, "There is room for 0 of them now. The run waits with the others until");
		assert_contains(reply.body, " 4 wait until Axis removes originals that it kept.");
		axis_test_reply_clear(&reply);
		/* And one that is larger than the share is left. */
		g_free(sql);
		sql = g_strdup_printf("UPDATE music_tag_file SET size = %" G_GUINT64_FORMAT " WHERE id = (SELECT max(id) FROM"
			" music_tag_file WHERE verdict = 'changes')", info->available_bytes * 2);
		axis_test_db_exec(fx->t->db, sql);
		reply = get_as(fx, fx->admin, TICK_RELEASE);
		assert_contains(reply.body, "There is room for only 3 of these albums: ");
		assert_contains(reply.body, " 3 wait until Axis removes originals that it kept. 1 does not fit, and Axis leaves it as "
			"it is.");
		axis_test_reply_clear(&reply);
		return;
	}
	paper_albums(fx, 1);
	page = g_strdup_printf("/music/tags/albums/%" G_GINT64_FORMAT, paper_album(fx, 1));
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, paper_album(fx, 1));
	tags_writable(fx);
	fix_tags_on(fx, TRUE);
	digest = write_digest(fx, path);
	/* The room goes between the page and the press. */
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_FREE_FLOOR, "1000000GiB", &error));
	assert_not_started(fx, path, digest, EVERY_TICK, 409, "There is not room on the disk for the new files");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "Axis does not write this album now. There is not room on the disk for the new files");
	assert_lacks(reply.body, "Write these tags");
	save_page("tag-plan-room.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "so Axis would write nothing");
	axis_test_reply_clear(&reply);
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_FREE_FLOOR, "0", &error));
	body = g_strdup_printf("digest=%s&%s", digest, EVERY_TICK);
	press_as_admin(fx, path, body, "done=write-started");
}

static void
test_tag_plan_room(Fixture *fx, gconstpointer data)
{
	(void)data;
	tag_plan_room(fx, FALSE);
}

static void
test_tag_plan_room_part(Fixture *fx, gconstpointer data)
{
	(void)data;
	tag_plan_room(fx, TRUE);
}

/* Names that are markup, and long ones without a space, on every page of a
 * run, in each state of its album: shown as text, in a box that wraps. */
static void
test_tag_plan_hostile(Fixture *fx, gconstpointer data)
{
	static const gchar *const states[] = { "planned", "writing", "written", "put_back", "not_written", "part_written" };
	g_autofree gchar *page = NULL;
	AxisTestReply reply;
	guint i;
	guint k;

	(void)data;
	paper_albums(fx, 2);
	page = g_strdup_printf("/music/tags/albums/%" G_GINT64_FORMAT, paper_album(fx, 1));
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALBUM, paper_album(fx, 1));
	tags_compared(fx);
	fix_tags_on(fx, TRUE);
	axis_test_db_exec(fx->t->db, "UPDATE meta_title SET title = '<script>alert(\"x\")</script>'' onmouseover=\"alert(1)' ||"
		" repeat('W', 420) WHERE title = 'Paper Album 1';"
		"UPDATE music_tag_file SET rel_path = 'Bo Sample/<script>alert(4)</script>\" onmouseover=\"/' || id || '.mp3'");
	reply = get_as(fx, fx->admin, "/music/tags/plans/1/write?partial=yes");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "&lt;script&gt;alert");
	assert_contains(reply.body, "&lt;script&gt;alert(4)");
	assert_contains(reply.body, "<p class=\"tag-run\">&lt;script");
	assert_contains(reply.body, "class=\"card tag-run\"");
	assert_lacks(reply.body, "<script>alert");
	assert_lacks(reply.body, "onmouseover=\"");
	assert_csp_clean(reply.body);
	save_page("tag-plan-hostile.html", reply.body);
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_run (plan_id, state, field_groups, room_share, confirmed_by, waits_for,"
		" waits_until) VALUES (1, 'waiting', '{release}', 50, '<script>alert(2)</script>', 'album', now());"
		"UPDATE music_tag_album SET run_id = 1, said = '<script>alert(3)</script>\" onmouseover=\"' || repeat('V', 900)");
	for (i = 0; i < G_N_ELEMENTS(states); i++) {
		g_autofree gchar *sql = g_strdup_printf("UPDATE music_tag_album SET state = '%s', reason = %s, ended_at = %s", states[i],
			i > 2 ? "'read_back'" : "NULL", i > 1 ? "now()" : "NULL");

		axis_test_db_exec(fx->t->db, sql);
		for (k = 0; k < 2; k++) {
			axis_test_db_exec(fx->t->db, k == 0 ? "UPDATE music_tag_plan SET scope = 'album', album_id = (SELECT min(album_id)"
				" FROM music_tag_album)" : "UPDATE music_tag_plan SET scope = 'all', album_id = NULL");
			reply = get_as(fx, fx->admin, k == 0 ? page : "/music/tags/plans/1");
			g_assert_cmpuint(reply.status, ==, 200);
			assert_contains(reply.body, "class=\"card tag-run\"");
			assert_contains(reply.body, "&lt;script&gt;alert(2)");
			assert_lacks(reply.body, "<script>alert");
			assert_lacks(reply.body, "onmouseover=\"");
			assert_csp_clean(reply.body);
			/* What the album says is there once, not again as what the run
			 * waits for. */
			if (i == 0)
				g_assert_cmpuint(times(reply.body, "alert(3)"), ==, 1);
			axis_test_reply_clear(&reply);
			reply = get_as(fx, fx->admin, k == 0 ? "/music/tags/runs/1" : "/music/tags");
			g_assert_cmpuint(reply.status, ==, 200);
			assert_contains(reply.body, "class=\"card tag-run\"");
			assert_lacks(reply.body, "<script>alert");
			assert_lacks(reply.body, "onmouseover=\"");
			assert_csp_clean(reply.body);
			axis_test_reply_clear(&reply);
		}
	}
}

/* The page that lists the notices, as Axis has them now: @has, and not
 * @lacks (nullable). */
static void
assert_notice(
	Fixture     *fx,
	const gchar *has,
	const gchar *lacks
){
	AxisTestReply reply;

	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	if (has != NULL)
		assert_contains(reply.body, has);
	if (lacks != NULL)
		assert_lacks(reply.body, lacks);
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): A run's page says how far it is: the albums and files done, the
 * album in hand, what the run waits for and until when, what it keeps on each
 * disk, and which albums it did not write whole and why.  It asks for its
 * progress again while the run goes on, and has Stop then alone.
 */
static void
test_tag_run_progress(Fixture *fx, gconstpointer data)
{
	static const gchar page[] = "/music/tags/runs/1";
	AxisTestReply reply;

	(void)data;
	many_ready(fx, 4);
	assert_status(fx, fx->admin, page, 404);
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_run (plan_id, state, field_groups, room_share, confirmed_by,"
		" window_start, window_end) VALUES (1, 'running', '{release}', 50, 'alice', 60, 420);"
		"UPDATE music_tag_album SET run_id = 1;"
		"UPDATE music_tag_file SET size = 1048576;"
		"UPDATE music_tag_album SET state = 'written', ended_at = now() WHERE place = (SELECT min(place) FROM music_tag_album);"
		"UPDATE music_tag_album SET state = 'put_back', reason = 'changed_during', said = '08.mp3: changed.', ended_at = now()"
		" WHERE place = (SELECT min(place) + 1 FROM music_tag_album);"
		"UPDATE music_tag_album SET state = 'writing' WHERE place = (SELECT min(place) + 2 FROM music_tag_album);"
		"UPDATE music_tag_file SET step = 'linked', direction = 'forward', step_boot = 'x', temp_name ="
		" '.axis-partial-2000000000000000001' WHERE tag_album_id = (SELECT id FROM music_tag_album WHERE state = 'writing');"
		"INSERT INTO music_tag_run_disk (run_id, volume_id, room) SELECT 1, min(id), 209715200 FROM volume");
	assert_status(fx, fx->viewer, page, 403);
	assert_status(fx, fx->viewer, "/music/tags/runs/1/status", 403);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Fix tags is writing.");
	assert_contains(reply.body, "2 of 4 files looked at, 2\302\240MiB of 4\302\240MiB.");
	assert_contains(reply.body, "Written: 1 album");
	assert_contains(reply.body, "Still to write: 1 album");
	assert_contains(reply.body, "Now: writing ");
	assert_contains(reply.body, ".mp3.");
	assert_contains(reply.body, "Fix tags keeps 0 bytes of originals there, and may keep 100\302\240MiB.");
	assert_contains(reply.body, "put back; each file is the original again.");
	assert_contains(reply.body, "08.mp3: changed.");
	assert_contains(reply.body, "It writes only from 01:00 to 07:00.");
	assert_contains(reply.body, "The rest takes about 1 minute of writing at 40 MB a second.");
	assert_contains(reply.body, "hx-get=\"/music/tags/runs/1/status\"");
	assert_contains(reply.body, "every 3s");
	assert_contains(reply.body, ">Stop writing</button>");
	assert_lacks(reply.body, "button-primary");
	assert_csp_clean(reply.body);
	save_page("tag-run-progress.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags");
	assert_contains(reply.body, "href=\"/music/tags/runs/1\"");
	assert_contains(reply.body, ": writing now, 1 of 4 albums written.");
	axis_test_reply_clear(&reply);

	/* It waits for room: its own originals are no notice, the disk is. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET state = 'planned' WHERE state = 'writing';"
		"UPDATE music_tag_album SET said = 'The next album there waits.' WHERE state = 'planned';"
		"UPDATE music_tag_run SET state = 'waiting', waits_for = 'room', waits_until = now() + interval '5 hours'");
	reply = get_as(fx, fx->admin, "/music/tags/runs/1/status");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "This run waits.");
	assert_contains(reply.body, "It waits for room on a disk. The next album there waits. It looks again at ");
	assert_contains(reply.body, "every 60s");
	assert_lacks(reply.body, "<h1");
	g_assert_null(axis_test_reply_header(&reply, "HX-Refresh"));
	axis_test_reply_clear(&reply);
	assert_notice(fx, NULL, "Fix tags");
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_run_disk SET paused = true");
	assert_notice(fx, "Fix tags paused: </span><bdi>Disk one</bdi><span> needs its room for imports.", "Fix tags is done");
	assert_notice(fx, "href=\"/music/tags/runs/1\"", NULL);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "It writes nothing there now: this disk needs its room for imports. If other files are to stay "
		"there, stop this run, and then select Go on: Axis measures the room anew.");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_run_disk SET paused = false; UPDATE music_tag_run SET waits_for ="
		" 'retention'");
	assert_notice(fx, "Fix tags paused: Keep replaced files is set to less than a day", NULL);
	assert_notice(fx, "href=\"/admin/settings#setting-import-recycle_retention\"", NULL);

	/* Stop, from this page, leads back to it. */
	press_as_admin(fx, "/music/tags/runs/1/stop", "from=run", "/music/tags/runs/1?done=write-stopping");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "It was told to stop, and ends once the album in hand is written whole or put back.");
	assert_lacks(reply.body, ">Stop writing</button>");
	axis_test_reply_clear(&reply);

	/* It ends: the page is loaded again, whole, and asks no more. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_run SET state = 'stopped', ended_at = now(), waits_for = NULL,"
		" waits_until = NULL");
	reply = get_as(fx, fx->admin, "/music/tags/runs/1/status");
	g_assert_cmpstr(axis_test_reply_header(&reply, "HX-Refresh"), ==, "true");
	assert_lacks(reply.body, "hx-get");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_run_disk SET paused = true");
	assert_notice(fx, "Fix tags was stopped: 1 album written, 1 put back.", "Fix tags paused");
}

/* An original of each file of the plan, in the recycle folder. */
#define ORIGINALS "INSERT INTO import_recycle (volume_id, original_path, recycle_path, size, inode, how, state, owner_module," \
	" owner_id, owner_items) SELECT (SELECT min(id) FROM volume), 'music/made-up-' || f.id, '.axis-recycle/made-up-' || f.id, 1048576," \
	" 9000 + f.id, 'linked', 'kept', 'music', a.album_id, '{}' FROM music_tag_file f JOIN music_tag_album a ON a.id =" \
	" f.tag_album_id WHERE f.verdict = 'changes' ORDER BY f.id;" \
	"UPDATE music_tag_file f SET recycle_id = c.id, step = 'settled', direction = 'forward', step_boot = 'x'," \
	" original_until = now() - interval '1 hour', inode =" \
	" c.inode, temp_name = '.axis-partial-2000000000000000001' FROM import_recycle c WHERE c.original_path = 'music/made-up-'" \
	" || f.id;"

/* A run of three of four albums of a plan, stopped after the first: two are left,
 * and the fourth was skipped since. */
#define STOPPED_RUN "INSERT INTO music_tag_run (plan_id, state, field_groups, room_share, confirmed_by, window_start, window_end," \
	" ended_at, left_albums) VALUES (1, 'stopped', '{album,release}', 50, 'alice', 60, 420, now(), 3);" \
	"UPDATE music_tag_file SET size = 1048576;" \
	"UPDATE music_tag_album SET run_id = 1, state = 'written', ended_at = now() WHERE place = (SELECT min(place) FROM" \
	" music_tag_album);" \
	"UPDATE music_tag_album SET left_by = 1 WHERE state = 'planned';" \
	"UPDATE music_album SET tags_skipped = true WHERE id = (SELECT album_id FROM music_tag_album ORDER BY place DESC LIMIT 1)"

/*
 * Spec (music): A stopped run goes on.  Its page offers Go on, which leads to a
 * page that says what is left, the room it needs, what was written already and
 * what stays out; an administrator's press there has the same run go on, once.
 */
static void
test_tags_go_on(Fixture *fx, gconstpointer data)
{
	static const gchar page[] = "/music/tags/runs/1";
	static const gchar path[] = "/music/tags/runs/1/go-on";
	g_autofree gchar *digest = NULL;
	g_autofree gchar *body = NULL;
	AxisTestReply reply;

	(void)data;
	many_ready(fx, 4);
	assert_status(fx, fx->admin, path, 404);
	axis_test_db_exec(fx->t->db, STOPPED_RUN);
	assert_notice(fx, "Fix tags was stopped: ", NULL);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "This run was stopped.");
	assert_contains(reply.body, "It has 2 albums with 2 files left that it can go on with.");
	assert_contains(reply.body, "href=\"/music/tags/runs/1/go-on\"");
	assert_contains(reply.body, ">Go on</a>");
	g_assert_cmpuint(times(reply.body, "button-primary"), ==, 1);
	assert_csp_clean(reply.body);
	save_page("tag-run-stopped.html", reply.body);
	axis_test_reply_clear(&reply);

	assert_status(fx, fx->viewer, path, 403);
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Go on with this run?");
	assert_contains(reply.body, "2 files of 2 albums are left to write, 2\302\240MiB: about 1 minute at 40 MB a second.");
	assert_contains(reply.body, "The fields and the limits stay as they were confirmed. The fields: ");
	assert_contains(reply.body, "Axis writes only from 01:00 to 07:00.");
	assert_contains(reply.body, "An album that changed since its plan is left as it is");
	assert_contains(reply.body, "Axis measures the room of each disk again:");
	assert_contains(reply.body, "Disk one: 2\302\240MiB to write. Fix tags may keep originals of at most ");
	assert_contains(reply.body, "1 album that the run did not come to stays out of it.");
	assert_contains(reply.body, "A person skips it.");
	assert_contains(reply.body, "This run wrote ");
	assert_contains(reply.body, " of 1 album. Axis does not write them again.");
	assert_contains(reply.body, "Undo this run takes back what it wrote before and what it writes now");
	assert_contains(reply.body, ">Leave the run as it is</a>");
	g_assert_cmpuint(times(reply.body, "button-primary"), ==, 1);
	assert_csp_clean(reply.body);
	save_page("tag-go-on.html", reply.body);
	axis_test_reply_clear(&reply);

	/* A viewer, no token, no digest, another digest: nothing. */
	digest = write_digest(fx, path);
	body = g_strdup_printf("digest=%s", digest);
	reply = axis_test_web_request(fx->session, fx->port, "POST", path, fx->admin, NULL, body);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, "/music", path, body);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/tags", path, "digest=");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	press_as_admin(fx, path, "digest=another", "/music/tags/runs/1?done=go-on-changed");
	g_assert_cmpint(query_int(fx, "SELECT gone_on FROM music_tag_run"), ==, 0);

	press_as_admin(fx, path, body, "/music/tags/runs/1?done=go-on-started");
	g_assert_cmpint(query_int(fx, "SELECT gone_on FROM music_tag_run WHERE state = 'waiting' AND left_out = 1"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_album WHERE run_id = 1 AND state = 'planned'"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = 'music.tags_run'"), ==, 1);
	press_as_admin(fx, path, body, "/music/tags/runs/1?done=undo-goes-on");
	g_assert_cmpint(query_int(fx, "SELECT gone_on FROM music_tag_run"), ==, 1);
	reply = get_as(fx, fx->admin, "/music/tags/runs/1?done=go-on-started");
	assert_contains(reply.body, "Confirmed. The run goes on in the background");
	assert_contains(reply.body, "This run waits.");
	assert_contains(reply.body, "It ended early, and ");
	assert_contains(reply.body, " had it go on at ");
	assert_contains(reply.body, "1 album stayed out of it");
	assert_lacks(reply.body, ">Go on</a>");
	assert_csp_clean(reply.body);
	save_page("tag-run-gone-on.html", reply.body);
	axis_test_reply_clear(&reply);
	/* Its page leads back to the run while it goes on. */
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
}

/* Fix tags is off, storage is read-only, or there is no room: the run's page and
 * the page of Go on say why, with no button, and a post does nothing.  With
 * nothing left there is no button either. */
static void
tags_go_on_refused(
	Fixture     *fx,
	const gchar *setting,
	const gchar *value,
	const gchar *why
){
	static const gchar page[] = "/music/tags/runs/1";
	static const gchar path[] = "/music/tags/runs/1/go-on";
	g_autofree gchar *digest = NULL;
	g_autofree gchar *body = NULL;
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;

	many_ready(fx, 4);
	axis_test_db_exec(fx->t->db, STOPPED_RUN);
	digest = write_digest(fx, path);
	body = g_strdup_printf("digest=%s", digest);
	g_assert_true(axis_settings_set(fx->settings, setting, value, &error));
	g_assert_no_error(error);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "It has 2 albums with 2 files left that it can go on with. Not now: ");
	assert_contains(reply.body, why);
	assert_lacks(reply.body, ">Go on</a>");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "This run cannot go on now. ");
	assert_contains(reply.body, why);
	assert_lacks(reply.body, "name=\"digest\"");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/tags", path, body);
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT gone_on FROM music_tag_run"), ==, 0);
	/* Nothing left. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET left_by = NULL; UPDATE music_tag_run SET left_albums = 0");
	reply = get_as(fx, fx->admin, page);
	assert_lacks(reply.body, "go on with");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, path);
	assert_contains(reply.body, "Nothing: this run has no album left that Axis can write as it was confirmed.");
	assert_lacks(reply.body, "name=\"digest\"");
	axis_test_reply_clear(&reply);
}

static void
test_tags_go_on_off(Fixture *fx, gconstpointer data)
{
	(void)data;
	tags_go_on_refused(fx, AXIS_MUSIC_SETTING_FIX_TAGS, "false", "Fix tags is off. An administrator switches it on in Music "
		"settings.");
}

static void
test_tags_go_on_room(Fixture *fx, gconstpointer data)
{
	(void)data;
	tags_go_on_refused(fx, AXIS_IMPORT_SETTING_FREE_FLOOR, "1000000GiB", "There is not room on the disk for the new files");
}

/*
 * Spec (music): A run that was undone does not go on.  Its page and the page of
 * Go on say so, with no button, and a post does nothing.  When one album of it
 * was undone, the page names it, and the rest can go on.
 */
static void
test_tags_go_on_undone(Fixture *fx, gconstpointer data)
{
	static const gchar page[] = "/music/tags/runs/1";
	static const gchar path[] = "/music/tags/runs/1/go-on";
	static const gchar why[] = "This run was undone, so it does not go on.";
	g_autofree gchar *digest = NULL;
	g_autofree gchar *body = NULL;
	AxisTestReply reply;

	(void)data;
	many_ready(fx, 4);
	axis_test_db_exec(fx->t->db, STOPPED_RUN);
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_undo (run_id, tag_album_id, confirmed_by, albums, state, ended_at) SELECT 1,"
		" id, 'bob', 1, 'done', now() FROM music_tag_album WHERE state = 'written'; UPDATE music_tag_album SET state = 'undone'"
		" WHERE state = 'written'");
	reply = get_as(fx, fx->admin, path);
	assert_lacks(reply.body, why);
	assert_contains(reply.body, "No album that this run wrote whole stands any more.");
	assert_contains(reply.body, "1 album that this run wrote was undone, whole or in part. Axis leaves it out, and changes nothing "
		"in it.");
	assert_csp_clean(reply.body);
	save_page("tag-go-on-album-undone.html", reply.body);
	axis_test_reply_clear(&reply);
	digest = write_digest(fx, path);
	body = g_strdup_printf("digest=%s", digest);
	/* One that was undone in part is named too, and why. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_file SET step = 'undone', direction = 'back', step_boot = 'x',"
		" temp_name = '.axis-partial-2' || lpad(id::text, 18, '0') WHERE tag_album_id IN (SELECT id FROM music_tag_album WHERE state = 'undone'); UPDATE music_tag_album SET state = 'part_written', reason ="
		" 'undo_in_part', undo_id = 1, undo_over = now() WHERE state = 'undone'");
	reply = get_as(fx, fx->admin, path);
	assert_contains(reply.body, "1 album that this run wrote was undone, whole or in part.");
	assert_contains(reply.body, ": Its undo came to a file that could not go back.");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_undo SET tag_album_id = NULL");
	/* An undo of the whole run that put nothing back is no undo. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET state = 'written', reason = NULL WHERE state = 'part_written'");
	reply = get_as(fx, fx->admin, page);
	assert_lacks(reply.body, why);
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET state = 'undone' WHERE state = 'written'");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, why);
	assert_lacks(reply.body, "that it can go on with");
	assert_lacks(reply.body, ">Go on</a>");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, path);
	assert_contains(reply.body, why);
	assert_lacks(reply.body, "It stays one run");
	assert_lacks(reply.body, "name=\"digest\"");
	assert_csp_clean(reply.body);
	save_page("tag-go-on-undone.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/tags", path, body);
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT gone_on FROM music_tag_run"), ==, 0);
}

/*
 * Spec (music): A library folder with an album in hand stays.  The pages that
 * remove a library folder and its disk say which album Fix tags has in hand and
 * where its files are, with no button; and later, which originals it holds, with
 * one.  Once the folder is gone, the run's page keeps where they are.
 */
static void
test_tags_root(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *root_page = NULL;
	g_autofree gchar *disk_page = NULL;
	g_autofree gchar *listed = NULL;
	g_autofree gchar *body = NULL;
	AxisTestReply reply;
	guint i;

	(void)data;
	many_ready(fx, 2);
	root_page = g_strdup_printf("/storage/roots/%" G_GINT64_FORMAT "/remove", query_int(fx, "SELECT max(root_id) FROM music_tag_file"));
	disk_page = g_strdup_printf("/storage/volumes/%" G_GINT64_FORMAT "/remove", fx->volume_id);
	reply = get_as(fx, fx->admin, root_page);
	assert_lacks(reply.body, "Fix tags");
	assert_lacks(reply.body, "renames_told");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_run (plan_id, state, field_groups, room_share, confirmed_by)"
		" VALUES (1, 'running', '{release}', 50, 'alice');"
		"UPDATE music_tag_album SET run_id = 1, state = 'written', ended_at = now(); " ORIGINALS
		"UPDATE music_tag_file SET recycle_path = '.axis-recycle/music/Bo Sample/' || id || '<b>.mp3';"
		"UPDATE import_recycle c SET recycle_path = f.recycle_path FROM music_tag_file f WHERE f.recycle_id = c.id;"
		"UPDATE music_tag_album SET state = 'writing', ended_at = NULL WHERE place = (SELECT min(place) FROM music_tag_album);"
		"UPDATE music_tag_file SET step = 'exchanged' WHERE step = 'settled' AND tag_album_id = (SELECT id FROM music_tag_album WHERE state ="
		" 'writing')");
	for (i = 0; i < 2; i++) {
		const gchar *page = i == 0 ? root_page : disk_page;

		reply = get_as(fx, fx->admin, page);
		assert_contains(reply.body, i == 0 ? "You cannot remove this library folder yet. Fix tags has the files below in hand" :
			"You cannot remove this disk yet. Fix tags has the files below in hand");
		assert_contains(reply.body, "Let Axis finish the album.");
		assert_contains(reply.body, ".axis-partial-2");
		assert_contains(reply.body, "&lt;b&gt;");
		assert_lacks(reply.body, "<b>");
		assert_contains(reply.body, "Originals that Fix tags holds");
		assert_contains(reply.body, "1 original file in ");
		assert_lacks(reply.body, i == 0 ? ">Remove this library folder from Axis<" : ">Remove this disk from Axis<");
		assert_csp_clean(reply.body);
		save_page(i == 0 ? "tags-root-in-hand.html" : "tags-disk-in-hand.html", reply.body);
		axis_test_reply_clear(&reply);
		reply = post_as(fx, fx->admin, "/storage", page, "confirm=yes&renames_told=yes");
		g_assert_cmpuint(reply.status, ==, 409);
		assert_contains(reply.body, "in hand");
		axis_test_reply_clear(&reply);
	}

	/* The album is over: the page says what it holds, and a post from a page that
	 * did not is refused. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET state = 'written', ended_at = now(); UPDATE music_tag_file SET step ="
		" 'settled' WHERE step = 'exchanged'; UPDATE music_tag_run SET state = 'done', ended_at = now()");
	reply = get_as(fx, fx->admin, disk_page);
	assert_contains(reply.body, "If you remove this disk, the songs keep the tags that they have now");
	assert_contains(reply.body, ">Remove this disk from Axis<");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, root_page);
	assert_contains(reply.body, "If you remove this library folder, the songs keep the tags that they have now");
	assert_contains(reply.body, "undo the run first, under Music, Tag plans.");
	assert_contains(reply.body, ">Remove this library folder from Axis<");
	assert_contains(reply.body, "name=\"renames_told\"");
	listed = hidden_value(reply.body, "tags_listed");
	assert_csp_clean(reply.body);
	save_page("tags-root-originals.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/storage/roots", root_page, "confirm=yes");
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Fix tags holds the original files of albums in it");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/runs/1");
	assert_lacks(reply.body, "removed from Axis");
	axis_test_reply_clear(&reply);
	/* What the page listed has to be what there is. */
	reply = post_as(fx, fx->admin, "/storage/roots", root_page, "confirm=yes&renames_told=yes");
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	body = g_strdup_printf("confirm=yes&renames_told=yes&tags_listed=%s", listed);
	axis_test_db_exec(fx->t->db, "UPDATE import_recycle SET remove_after = now() + interval '1 day' WHERE id = (SELECT max(id)"
		" FROM import_recycle)");
	reply = post_as(fx, fx->admin, "/storage/roots", root_page, body);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "This changed since the page was shown, so nothing was removed.");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE import_recycle SET remove_after = NULL");
	reply = post_as(fx, fx->admin, "/storage/roots", root_page, body);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	/* The run's undo names the albums that stay, and does not fail. */
	reply = get_as(fx, fx->admin, "/music/tags/runs/1/undo");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "What stays as it is");
	assert_contains(reply.body, "Its library folder was removed from Axis.");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/runs/1");
	assert_contains(reply.body, "Files in a library folder that was removed from Axis");
	assert_contains(reply.body, "The library folder was ");
	assert_contains(reply.body, "/.axis-recycle/music/Bo Sample/");
	assert_lacks(reply.body, "<b>");
	/* (No look comes to these, and their time is not over.) */
	assert_lacks(reply.body, "The time of these originals is over.");
	assert_csp_clean(reply.body);
	save_page("tag-run-root-gone.html", reply.body);
	axis_test_reply_clear(&reply);
	assert_notice(fx, NULL, "as Fix tags left");
	reply = get_as(fx, fx->admin, "/music/tags");
	assert_contains(reply.body, "Axis keeps originals of 2 albums: 2 original files, ");
	assert_lacks(reply.body, "a song is not as it should be");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/kept");
	assert_contains(reply.body, "Its library folder was removed from Axis.");
	assert_contains(reply.body, "Axis does not delete these originals by itself.");
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *album = g_strdup_printf("/music/tags/albums/%" G_GINT64_FORMAT, query_int(fx, "SELECT min(album_id) FROM"
			" music_tag_album"));

		reply = get_as(fx, fx->admin, album);
		assert_contains(reply.body, "Axis keeps them without an end, because their library folder was removed from Axis.");
		assert_lacks(reply.body, "Their time is over");
		axis_test_reply_clear(&reply);
	}
	/* Were its album no longer in Axis, only the disk's record would say where an
	 * original is: a disk that is there stays. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_file SET recycle_id = NULL");
	reply = get_as(fx, fx->admin, disk_page);
	assert_contains(reply.body, "Some of these originals are of albums that are no longer in Axis");
	assert_contains(reply.body, "Open Originals that Axis keeps, under Music, Tag plans, and let them go there");
	assert_contains(reply.body, "disconnect the disk, open the page that removes it again, and remove the disk as gone for good.");
	assert_lacks(reply.body, ">Remove this disk from Axis<");
	assert_csp_clean(reply.body);
	save_page("tags-disk-originals-alone.html", reply.body);
	axis_test_reply_clear(&reply);
	/* The page that it names has them, and where each file is.  Once a person let
	 * them go there, the disk can go. */
	axis_test_db_exec(fx->t->db, "DELETE FROM music_tag_original");
	reply = get_as(fx, fx->admin, "/music/tags/kept");
	assert_contains(reply.body, "Show where the files are");
	assert_contains(reply.body, "/.axis-recycle/music/Bo Sample/");
	assert_contains(reply.body, "Let these originals go");
	assert_csp_clean(reply.body);
	save_page("tag-kept-alone.html", reply.body);
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE import_recycle SET remove_after = now() + interval '1 day'");
	reply = get_as(fx, fx->admin, disk_page);
	assert_contains(reply.body, "Axis deletes nothing on a disk that was removed.");
	assert_contains(reply.body, ">Remove this disk from Axis<");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE import_recycle SET remove_after = NULL");
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_file f SET recycle_id = c.id FROM import_recycle c WHERE c.recycle_path ="
		" f.recycle_path");
	/* And its disk: the row of the recycle folder is gone, not the place. */
	reply = get_as(fx, fx->admin, disk_page);
	g_free(listed);
	listed = hidden_value(reply.body, "tags_listed");
	axis_test_reply_clear(&reply);
	g_free(body);
	body = g_strdup_printf("confirm=yes&renames_told=yes&tags_listed=%s", listed);
	reply = post_as(fx, fx->admin, "/storage", disk_page, body);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/runs/1");
	assert_contains(reply.body, "its original is at .axis-recycle/music/Bo Sample/");
	axis_test_reply_clear(&reply);
}

/* The run that went on is the last one, also after a newer one, and its end is
 * said again. */
static void
test_tags_go_on_notice(Fixture *fx, gconstpointer data)
{
	(void)data;
	many_ready(fx, 4);
	axis_test_db_exec(fx->t->db, STOPPED_RUN ";"
		"INSERT INTO music_tag_run (plan_id, state, field_groups, room_share, confirmed_by, ended_at) VALUES"
		" (1, 'stopped', '{release}', 50, 'alice', now())");
	assert_notice(fx, NULL, "Fix tags was stopped");
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_run SET state = 'done', gone_on = 1, gone_on_by = 'bob', gone_on_at = now()"
		" WHERE id = 1; UPDATE music_tag_album SET run_id = 1, left_by = NULL, state = 'written', ended_at = now()");
	assert_notice(fx, "Fix tags is done: 4 albums written.", NULL);
}

#define UNDOS "SELECT count(*) FROM music_tag_undo"

/*
 * Spec (music): Undo within the period, its pages.  A run that wrote albums
 * offers its undo, and an album its own; not while a run or an undo goes on,
 * and nothing of it to a viewer.  An undo with nothing to put back has no
 * button, one that goes on says how far it is and can be stopped, and one that
 * left a file names the album.
 */
static void
test_tag_undo(Fixture *fx, gconstpointer data)
{
	static const gchar run[] = "/music/tags/runs/1";
	static const gchar undo[] = "/music/tags/runs/1/undo";
	g_autofree gchar *page = NULL;
	g_autofree gchar *of_album = NULL;
	AxisTestReply reply;

	(void)data;
	many_ready(fx, 2);
	page = g_strdup_printf("/music/tags/albums/%" G_GINT64_FORMAT, paper_album(fx, 1));
	assert_status(fx, fx->admin, undo, 404);
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_run (plan_id, state, field_groups, room_share, confirmed_by, ended_at)"
		" VALUES (1, 'done', '{release}', 50, 'alice', now());"
		"UPDATE music_tag_album SET run_id = 1, state = 'written', ended_at = now()");
	of_album = g_strdup_printf("%s?album=%" G_GINT64_FORMAT, undo, query_int(fx, "SELECT min(id) FROM music_tag_album"));
	assert_status(fx, fx->viewer, undo, 403);
	assert_status(fx, fx->admin, "/music/tags/runs/2/undo", 404);
	assert_status(fx, fx->admin, "/music/tags/runs/1/undo?album=999", 404);
	assert_status(fx, fx->admin, "/music/tags/runs/1/undo?album=x", 404);
	reply = get_as(fx, fx->admin, run);
	assert_contains(reply.body, ">Undo this run</a>");
	assert_lacks(reply.body, "button-primary");
	assert_csp_clean(reply.body);
	save_page("tag-run-undo.html", reply.body);
	axis_test_reply_clear(&reply);

	/* Nothing is held of it (the rows of these albums have no originals). */
	reply = get_as(fx, fx->admin, undo);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Undo this run?");
	assert_contains(reply.body, "Fix tags holds nothing of it any more that can be put back.");
	assert_contains(reply.body, "Axis cannot write the old values of the tags back now. The run has no album left that it could do "
		"that for.");
	assert_lacks(reply.body, "Compare the old values");
	assert_contains(reply.body, ">Keep the new tags</a>");
	assert_lacks(reply.body, "name=\"digest\"");
	assert_csp_clean(reply.body);
	save_page("tag-undo-nothing.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, of_album);
	assert_contains(reply.body, "Undo this album?");
	axis_test_reply_clear(&reply);
	/* A post for something else than the page showed, and one with no digest. */
	press_as_admin(fx, undo, "digest=0123", "done=undo-changed");
	reply = post_as(fx, fx->admin, "/music/tags", undo, "partial=yes");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	/* (With a token of the viewer's own.) */
	reply = post_as(fx, fx->viewer, "/music", undo, "digest=0123");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, UNDOS), ==, 0);
	/* An album that has no original left offers no undo. */
	reply = get_as(fx, fx->admin, page);
	assert_lacks(reply.body, "Undo this album");
	axis_test_reply_clear(&reply);

	/* One goes on: how far, why it waits, and Stop. */
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_undo (albums, run_id, confirmed_by, state, waits_for, waits_until) VALUES"
		" (2, 1, '<script>alert(1)</script>', 'waiting', 'album', now() + interval '1 minute');"
		"UPDATE music_tag_album SET undo_id = 1;"
		"UPDATE music_tag_album SET state = 'undone', undo_over = now() WHERE place = (SELECT min(place) FROM"
		" music_tag_album)");
	reply = get_as(fx, fx->admin, run);
	assert_contains(reply.body, "The undo waits.");
	assert_contains(reply.body, "1 of 2 albums looked after. &lt;script&gt;alert(1)");
	assert_contains(reply.body, "Undone: 1 album");
	assert_contains(reply.body, "every 60s");
	assert_contains(reply.body, ">Stop the undo</button>");
	assert_lacks(reply.body, "Undo this run");
	assert_lacks(reply.body, "<script>alert");
	assert_csp_clean(reply.body);
	save_page("tag-undo-progress.html", reply.body);
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_undo SET state = 'running'");
	reply = get_as(fx, fx->admin, "/music/tags/runs/1/status");
	assert_contains(reply.body, "Axis is putting the original files back.");
	assert_contains(reply.body, "every 3s");
	g_assert_null(axis_test_reply_header(&reply, "HX-Refresh"));
	axis_test_reply_clear(&reply);
	assert_status(fx, fx->viewer, run, 403);
	reply = post_as(fx, fx->viewer, "/music", "/music/tags/undos/1/stop", "");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, UNDOS " WHERE stop_asked"), ==, 0);
	press_as_admin(fx, "/music/tags/undos/1/stop", "", "/music/tags/runs/1?done=undo-stopping");
	g_assert_cmpint(query_int(fx, UNDOS " WHERE stop_asked"), ==, 1);
	reply = get_as(fx, fx->admin, run);
	assert_contains(reply.body, "It was told to stop, and ends once the album in hand is over.");
	assert_lacks(reply.body, "Stop the undo");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/tags", "/music/tags/undos/7/stop", "");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);

	/* It ended with a file left: the page is loaded again, whole, and names
	 * the album with what became of it. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_undo SET state = 'stopped', ended_at = now(), waits_for = NULL,"
		" waits_until = NULL;"
		"UPDATE music_tag_album SET undo_over = now(), undo_left = 'original_gone', said = '<script>alert(2)</script>'"
		" WHERE state = 'written'");
	reply = get_as(fx, fx->admin, "/music/tags/runs/1/status");
	g_assert_cmpstr(axis_test_reply_header(&reply, "HX-Refresh"), ==, "true");
	assert_contains(reply.body, "The undo was stopped.");
	assert_contains(reply.body, "Albums with a file that did not go back:");
	assert_contains(reply.body, "&lt;script&gt;alert(2)");
	assert_lacks(reply.body, "<script>alert");
	assert_lacks(reply.body, "hx-get");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	press_as_admin(fx, "/music/tags/undos/1/stop", "", "done=undo-ended");
	/* An album that a stopped undo did not come to is not one that it looked
	 * after; and another undo of the run, of one album, does not hide what the
	 * first one left. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET undo_id = NULL WHERE state = 'written'");
	reply = get_as(fx, fx->admin, run);
	assert_contains(reply.body, "1 of 2 albums looked after.");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_undo (albums, run_id, confirmed_by, state, ended_at) VALUES"
		" (1, 1, 'alice', 'done', now()); UPDATE music_tag_album SET undo_id = 2 WHERE state = 'undone'");
	reply = get_as(fx, fx->admin, run);
	assert_contains(reply.body, "1 of 1 album looked after.");
	assert_contains(reply.body, "Albums with a file that did not go back:");
	axis_test_reply_clear(&reply);
	/* The album that is still written can be undone again. */
	reply = get_as(fx, fx->admin, run);
	assert_contains(reply.body, ">Undo this run</a>");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET state = 'undone', undo_left = NULL");
	reply = get_as(fx, fx->admin, run);
	assert_lacks(reply.body, "Undo this run");
	axis_test_reply_clear(&reply);
}

/* A run of the plan 1 that wrote every album of it, whose originals are gone. */
#define LONG_AGO "INSERT INTO music_tag_run (plan_id, state, field_groups, room_share, confirmed_by, ended_at) VALUES" \
	" (1, 'done', '{album,album_artist,release}', 50, 'alice', now());" \
	"UPDATE music_tag_album SET run_id = 1, state = 'written', ended_at = now();" ORIGINALS

#define ORIGINALS_GONE "UPDATE import_recycle SET state = 'removed', removed_at = now() WHERE state = 'kept'"

/* What the comparison of an undo by the values stores of every album: song 1
 * gets a value back that cannot be shown as text, loses one that the run
 * added, and keeps two that changed since. */
static void
values_compared(Fixture *fx)
{
	axis_test_db_exec(fx->t->db,
		"UPDATE music_tag_album SET state = 'planned', compared_at = now() WHERE state = 'to_compare';"
		"INSERT INTO music_tag_file (tag_album_id, music_file_id, library_file_id, root_id, rel_path, verdict, inode,"
		" size, mtime_sec, mtime_nsec, ctime_sec, ctime_nsec, nlink, mode, uid, gid, region_sum, audio, id3_version, id3v1,"
		" apev2, apev2_keys, length_ms, outlier, fields, track_writes)"
		" SELECT a.id, m.id, l.id, l.root_id, l.rel_path, 'changes', 1, 1, 1, 0, 1, 0, 1, 420, 1000, 1000, repeat('a', 64),"
		" 'mp3', '2.3', false, false, '{}', 185000, false, '{}', false"
		" FROM music_tag_album a JOIN music_file m ON m.album_id = a.album_id JOIN library_file l ON l.id = m.file_id"
		" WHERE a.undoes IS NOT NULL AND l.rel_path LIKE '%/01.mp3' AND NOT EXISTS (SELECT 1 FROM music_tag_file f WHERE"
		" f.tag_album_id = a.id);"
		"INSERT INTO music_tag_change (tag_file_id, field, field_group, key, place, action, why, before, before_bytes, after,"
		" after_bytes) SELECT f.id, x.* FROM music_tag_file f JOIN music_tag_album a ON a.id = f.tag_album_id, (VALUES"
		" ('album', 'album', 'TALB', 0, 'changed', NULL, 'Paper Album', '\\x00'::bytea, NULL, '\\xff'::bytea),"
		" ('barcode', 'release', 'TXXX:BARCODE', 0, 'removed', 'not_before', '0123456789012', '\\x01', NULL, NULL),"
		" ('album_artist', 'album_artist', 'TPE2', 0, 'kept', 'changed_since', 'Bo Sample and others', '\\x02',"
		"  '<script>alert(3)</script>', '\\x03'),"
		" ('label', 'release', 'TPUB', 0, 'kept', 'changed_since', 'Example Records', '\\x04', NULL, NULL)) x"
		" WHERE a.undoes IS NOT NULL AND NOT EXISTS (SELECT 1 FROM music_tag_change c WHERE c.tag_file_id = f.id);"
		"UPDATE music_tag_plan SET state = 'ready', compared_at = now() WHERE state = 'comparing'");
	axis_test_db_exec(fx->t->db, "UPDATE job SET state = 'succeeded', finished_at = now() WHERE kind = 'music.tags_compare'");
}

#define VALUE_PLANS "SELECT count(*) FROM music_tag_plan WHERE undoes = 1"

/*
 * Spec (music): Undo once the originals are gone, its pages.  While an original
 * is kept, the page of the undo offers that one alone.  After that it says that
 * the old files are gone, what an undo by the values brings back and what it
 * does not, and its button only starts a comparison.  The plan shows each value
 * that changed since as kept, with its old value and a button; and the page
 * that confirms says which of the two undos it is, and what it costs.
 */
static void
test_tags_undo_values(Fixture *fx, gconstpointer data)
{
	static const gchar post[] = "/music/tags/runs/1/undo-values";
	g_autofree gchar *undo = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *back = NULL;
	g_autofree gchar *choice = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *body = NULL;
	AxisTestReply reply;
	gint64 row;
	gint64 file;

	(void)data;
	many_ready(fx, 2);
	axis_test_db_exec(fx->t->db, LONG_AGO);
	row = query_int(fx, "SELECT a.id FROM music_tag_album a JOIN music_album m ON m.id = a.album_id JOIN meta_title t ON t.id ="
		" m.title_id WHERE t.title = 'Paper Album 1'");
	undo = g_strdup_printf("/music/tags/runs/1/undo?album=%" G_GINT64_FORMAT, row);
	form = g_strdup_printf("album=%" G_GINT64_FORMAT, row);
	page = g_strdup_printf("/music/tags/albums/%" G_GINT64_FORMAT, paper_album(fx, 1));
	back = g_strconcat(page, "/back", NULL);

	/* An original is kept. */
	reply = get_as(fx, fx->admin, undo);
	assert_lacks(reply.body, "Compare the old values");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/tags", post, form);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Axis still keeps an original of it");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, ">Undo this album</a>");
	assert_lacks(reply.body, "by the values");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, VALUE_PLANS), ==, 0);

	/* None is. */
	axis_test_db_exec(fx->t->db, ORIGINALS_GONE);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "Axis keeps no original of this album any more.");
	assert_contains(reply.body, ">Undo this album by the values</a>");
	assert_lacks(reply.body, ">Undo this album</a>");
	axis_test_reply_clear(&reply);
	fix_tags_on(fx, FALSE);
	reply = get_as(fx, fx->admin, undo);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "so it cannot bring the old files back. It can still undo 1 file by the values.");
	assert_contains(reply.body, "It does not bring the old files back, as an undo byte for byte does.");
	assert_contains(reply.body, "its pictures, its old ID3v1 and APEv2 tags");
	assert_contains(reply.body, "Fix tags is off. You can compare now.");
	assert_contains(reply.body, ">Compare the old values</button>");
	assert_lacks(reply.body, "name=\"digest\"");
	assert_csp_clean(reply.body);
	save_page("tags-undo-values-offer.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, "/music", post, form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = axis_test_web_request(fx->session, fx->port, "POST", post, fx->admin, NULL, form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/tags", "/music/tags/runs/7/undo-values", "");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/tags", post, "album=x");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, VALUE_PLANS), ==, 0);
	press_as_admin(fx, post, form, "/music/tags/plans/2?done=started");
	press_as_admin(fx, post, form, "/music/tags/plans/2?done=running");
	g_assert_cmpint(query_int(fx, VALUE_PLANS), ==, 1);
	values_compared(fx);
	fix_tags_on(fx, TRUE);

	/* The plan. */
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "This plan undoes a run of Fix tags.");
	assert_contains(reply.body, "It does not bring the old files back, as an undo byte for byte does.");
	assert_contains(reply.body, "Not readable as text");
	assert_contains(reply.body, "the song did not have it before the run");
	assert_contains(reply.body, "it changed after the run wrote it");
	assert_lacks(reply.body, "What you chose for this album is not in the plan below");
	assert_contains(reply.body, "The old value is ");
	assert_contains(reply.body, "&lt;script&gt;alert(3)");
	assert_lacks(reply.body, "<script>alert");
	assert_contains(reply.body, ">Undo it too</button>");
	assert_contains(reply.body, ">Compare the old values again</button>");
	assert_contains(reply.body, ">Write the old values back</a>");
	/* (It is no plan of MusicBrainz's values.) */
	assert_lacks(reply.body, "Axis is not sure which edition");
	assert_lacks(reply.body, ">Keep as it is</button>");
	assert_csp_clean(reply.body);
	save_page("tags-undo-values-plan.html", reply.body);
	axis_test_reply_clear(&reply);

	/* A choice: stored for the song as the run wrote it, and compared anew. */
	file = query_int(fx, "SELECT max(id) FROM music_tag_file");
	choice = g_strdup_printf("file=%" G_GINT64_FORMAT "&field=album_artist&back=yes&page=1&row=0", file);
	reply = post_as(fx, fx->viewer, "/music", back, choice);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/music/tags", back, "file=1&field=nonsense&back=yes");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_back"), ==, 0);
	press_as_admin(fx, back, choice, "done=chosen");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_back b JOIN music_tag_file f ON f.id = b.tag_file_id JOIN"
		" music_tag_album a ON a.id = f.tag_album_id WHERE a.run_id = 1 AND b.field = 'album_artist'"), ==, 1);
	g_assert_cmpint(query_int(fx, VALUE_PLANS), ==, 2);
	values_compared(fx);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_change SET action = 'changed', why = NULL WHERE why = 'changed_since' AND"
		" field = 'album_artist'");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, ">Keep as it is now</button>");
	assert_lacks(reply.body, "What you chose for this album is not in the plan below");
	axis_test_reply_clear(&reply);

	/* The choice taken back: until the comparison is done, the plan is from
	 * before, and the page says so. */
	g_clear_pointer(&choice, g_free);
	choice = g_strdup_printf("file=%" G_GINT64_FORMAT "&field=album_artist&back=no&page=1&row=0", query_int(fx,
		"SELECT max(id) FROM music_tag_file"));
	press_as_admin(fx, back, choice, "done=chosen");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "What you chose for this album is not in the plan below");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, VALUE_PLANS), ==, 3);
	values_compared(fx);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, ">Undo it too</button>");
	assert_lacks(reply.body, "What you chose for this album is not in the plan below");
	axis_test_reply_clear(&reply);

	/* What confirms it. */
	{
		g_autofree gchar *write = g_strdup_printf("/music/tags/plans/%" G_GINT64_FORMAT "/write", query_int(fx, "SELECT max(id)"
			" FROM music_tag_plan"));

		reply = get_as(fx, fx->admin, write);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "Write the old values back?");
		assert_contains(reply.body, "This is an undo by the values.");
		assert_contains(reply.body, "Axis writes the tags of 1 file of 1 album, ");
		assert_contains(reply.body, "Disk one: ");
		assert_contains(reply.body, "The originals stay in the recycle folder for ");
		assert_contains(reply.body, ">Write the old values back</button>");
		assert_csp_clean(reply.body);
		save_page("tags-undo-values-confirm.html", reply.body);
		axis_test_reply_clear(&reply);
		digest = write_digest(fx, write);
		body = g_strdup_printf("digest=%s&%s", digest, EVERY_TICK);
		fix_tags_on(fx, FALSE);
		reply = post_as(fx, fx->admin, "/music/tags", write, body);
		g_assert_cmpuint(reply.status, ==, 409);
		axis_test_reply_clear(&reply);
		g_assert_cmpint(query_int(fx, TAG_RUNS), ==, 1);
		fix_tags_on(fx, TRUE);
		press_as_admin(fx, write, body, "done=write-started");
		g_assert_cmpint(query_int(fx, TAG_RUNS), ==, 2);
	}
	reply = get_as(fx, fx->admin, "/music/tags/runs/2");
	assert_contains(reply.body, "It is an undo by the values.");
	assert_contains(reply.body, "href=\"/music/tags/runs/1\"");
	assert_csp_clean(reply.body);
	save_page("tags-undo-values-run.html", reply.body);
	axis_test_reply_clear(&reply);
}

/* The undo of a whole run: the albums whose originals are kept are not part of
 * it, every field that it writes has a tick, and the examples show both values. */
static void
test_tags_undo_values_run(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	(void)data;
	many_ready(fx, 3);
	axis_test_db_exec(fx->t->db, LONG_AGO);
	reply = get_as(fx, fx->admin, "/music/tags/runs/1/undo");
	assert_lacks(reply.body, "Compare the old values");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, ORIGINALS_GONE " AND id > (SELECT min(id) FROM import_recycle)");
	reply = get_as(fx, fx->admin, "/music/tags/runs/1/undo");
	assert_contains(reply.body, "Axis keeps no original of 2 albums of this run any more");
	assert_contains(reply.body, "1 album is not part of this, because Axis still keeps an original of it.");
	assert_csp_clean(reply.body);
	save_page("tags-undo-values-offer-run.html", reply.body);
	axis_test_reply_clear(&reply);
	press_as_admin(fx, "/music/tags/runs/1/undo-values", "", "/music/tags/plans/2?done=started");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_album WHERE plan_id = 2 AND undoes IS NOT NULL"), ==, 2);
	values_compared(fx);
	reply = get_as(fx, fx->admin, "/music/tags/plans/2");
	assert_contains(reply.body, "This comparison undoes a run of Fix tags.");
	assert_contains(reply.body, "Every album (undo by the values)");
	assert_contains(reply.body, "Axis ticks every field for you, since an undo is of all that the run wrote.");
	assert_contains(reply.body, "id=\"tick-album\" checked=\"checked\"");
	assert_contains(reply.body, ">Write the old values back</a>");
	assert_csp_clean(reply.body);
	save_page("tags-undo-values-plan-run.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/plans/2/changes?group=album");
	assert_contains(reply.body, "Not readable as text");
	axis_test_reply_clear(&reply);
	/* Nobody makes such a plan by the form of a comparison. */
	reply = post_as(fx, fx->admin, "/music/tags", "/music/tags/compare", "scope=run&id=1&confirm=yes");
	g_assert_cmpuint(reply.status, >=, 400);
	axis_test_reply_clear(&reply);
}

/*
 * No run is offered while an undo goes on, and the page says why.
 */
static void
test_tag_undo_blocks(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	(void)data;
	many_ready(fx, 2);
	reply = get_as(fx, fx->admin, "/music/tags/plans/1?ticks=yes&tick_release=yes");
	assert_contains(reply.body, "Write these tags");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_plan (scope, label, made_by, state) VALUES"
		" ('all', 'every album', 'alice', 'superseded');"
		"INSERT INTO music_tag_run (plan_id, state, field_groups, room_share, confirmed_by, ended_at) VALUES"
		" ((SELECT max(id) FROM music_tag_plan), 'done', '{release}', 50, 'alice', now());"
		"INSERT INTO music_tag_undo (albums, run_id, confirmed_by) VALUES (1, 1, 'alice')");
	reply = get_as(fx, fx->admin, "/music/tags/plans/1?ticks=yes&tick_release=yes");
	assert_contains(reply.body, "An undo of Fix tags goes on. Once it is done, you can confirm a run.");
	assert_lacks(reply.body, "Write these tags");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): One notice for a run, not one for an album.  It is there when
 * the run ended, for a week or until the next one, and names the albums that
 * are written in part, once for them all, until none is.
 */
static void
test_tag_run_notices(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	(void)data;
	many_ready(fx, 4);
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_run (plan_id, state, field_groups, room_share, confirmed_by, ended_at)"
		" VALUES (1, 'stopped', '{release}', 50, 'alice', now());"
		"UPDATE music_tag_album SET run_id = 1");
	/* Stopped before it wrote anything, by the person who knows it. */
	assert_notice(fx, NULL, "Fix tags");
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_run SET state = 'done';"
		"UPDATE music_tag_album SET state = 'written', ended_at = now()");
	assert_notice(fx, "Fix tags is done: 4 albums written.", "in part");
	assert_notice(fx, "href=\"/music/tags/runs/1\"", NULL);
	/* One left in part: it is named, with its page. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET state = 'part_written', reason = 'new_file_opened' WHERE id ="
		" (SELECT min(id) FROM music_tag_album);"
		"UPDATE music_tag_album SET state = 'put_back', reason = 'changed_during' WHERE id = (SELECT max(id) FROM"
		" music_tag_album)");
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "Fix tags is done: 2 albums written, 1 put back, 1 written in part.");
	assert_contains(reply.body, "Fix tags wrote </span><bdi>Paper Album ");
	assert_contains(reply.body, " only in part. Some of its files have the new tags, and some are the originals.");
	assert_contains(reply.body, "href=\"/music/tags/albums/");
	axis_test_reply_clear(&reply);
	/* Three: one notice, and it leads to the run. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET state = 'part_written', reason = 'new_file_opened' WHERE state ="
		" 'written'");
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, " and 2 other albums only in part. Some of their files have the new tags, and some are the "
		"originals.");
	g_assert_cmpuint(times(reply.body, "only in part"), ==, 1);
	assert_lacks(reply.body, "href=\"/music/tags/albums/");
	axis_test_reply_clear(&reply);
	/* All of them: the end of the run says nothing beside it. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET state = 'part_written' WHERE state = 'put_back'");
	assert_notice(fx, " and 3 other albums only in part.", "Fix tags is done");
	/* A week later the end of the run is no news, and what waits is. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_run SET ended_at = now() - interval '8 days'");
	assert_notice(fx, "only in part", "Fix tags is done");
	/* A later run that wrote them whole ends it. */
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_run (plan_id, state, field_groups, room_share, confirmed_by) VALUES"
		" (1, 'running', '{release}', 50, 'alice');"
		"INSERT INTO music_tag_plan (scope, label, state, made_by, compared_at) SELECT scope, label, state, made_by, now() FROM music_tag_plan;"
		"INSERT INTO music_tag_album (plan_id, album_id, place, state, compared_at, run_id) SELECT (SELECT max(id) FROM"
		" music_tag_plan), album_id, place, 'written', now(), 2 FROM music_tag_album");
	assert_notice(fx, NULL, "Fix tags");
	/* Off, no page of it is there, so nothing leads to one. */
	axis_test_db_exec(fx->t->db, "DELETE FROM music_tag_album WHERE run_id = 2");
	assert_notice(fx, "only in part", NULL);
	switch_music(fx, FALSE);
	assert_notice(fx, NULL, "href=\"/music/tags");
}

/*
 * Spec (music): An original that Axis keeps when its time is over, and an album
 * that got its originals back because a song was damaged, are said once, with the
 * page that says why; an album's page gives no date that has passed.
 */
static void
test_tag_run_kept(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = NULL;
	AxisTestReply reply;

	(void)data;
	many_ready(fx, 2);
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_run (plan_id, state, field_groups, room_share, confirmed_by, ended_at)"
		" VALUES (1, 'done', '{release}', 50, 'alice', now());"
		"UPDATE music_tag_album SET run_id = 1, state = 'written', ended_at = now(); " ORIGINALS);
	page = g_strdup_printf("/music/tags/albums/%" G_GINT64_FORMAT, query_int(fx, "SELECT min(album_id) FROM music_tag_album"));
	assert_notice(fx, "Fix tags is done: 2 albums written.", "as Fix tags left it");
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_original (recycle_id, reason, looked_at) SELECT recycle_id, 'song_gone',"
		" now() FROM music_tag_file WHERE recycle_id IS NOT NULL ORDER BY tag_album_id LIMIT 1");
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "A song of </span><bdi>Paper Album ");
	assert_contains(reply.body, " is not as Fix tags left it. Its page says what Axis found and did.");
	assert_contains(reply.body, page);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Their time is over, and Axis keeps them, without an end, because of the file ");
	assert_contains(reply.body, ": The song is gone from its place. Axis looks at the album again each day.");
	assert_lacks(reply.body, "every song is whole, after ");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/music/tags/runs/1");
	assert_contains(reply.body, "Originals that Axis keeps");
	assert_contains(reply.body, ": The song is gone from its place.");
	assert_csp_clean(reply.body);
	save_page("tag-run-kept.html", reply.body);
	axis_test_reply_clear(&reply);
	/* Two albums: one notice, with the run. */
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_original (recycle_id, reason, looked_at) SELECT DISTINCT ON"
		" (tag_album_id) recycle_id, 'song_gone', now() FROM music_tag_file WHERE recycle_id IS NOT NULL ORDER BY tag_album_id DESC, id ON CONFLICT DO"
		" NOTHING");
	assert_notice(fx, " and 1 other album are not as Fix tags left them.", "A song of");
	/* For a week. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_original SET since = now() - interval '8 days'");
	assert_notice(fx, NULL, "Fix tags left them");
	/* A look that put a damaged song's original back: its own words, and not
	 * those of a write that ended in part. */
	axis_test_db_exec(fx->t->db, "DELETE FROM music_tag_original; UPDATE music_tag_album SET state = 'part_written', reason ="
		" 'damaged', turned_at = now() WHERE id = (SELECT min(id) FROM music_tag_album)");
	assert_notice(fx, " is not as Fix tags left it.", "only in part");
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET state = 'put_back' WHERE state = 'part_written'");
	assert_notice(fx, " is not as Fix tags left it.", "only in part");
	/* What the cleanup removes next has no date either. */
	axis_test_db_exec(fx->t->db, "UPDATE import_recycle SET remove_after = now()");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "Axis removes them at the next cleanup of the recycle folders.");
	axis_test_reply_clear(&reply);
	/* A run of one album names it, and one whose albums are gone says nothing. */
	axis_test_db_exec(fx->t->db, "DELETE FROM music_tag_album WHERE id = (SELECT min(id) FROM music_tag_album)");
	assert_notice(fx, "Fix tags is done: </span><bdi>Paper Album ", "albums written");
	axis_test_db_exec(fx->t->db, "DELETE FROM music_tag_album");
	assert_notice(fx, NULL, "Fix tags is done");
}

#define KEPT "/music/tags/kept"

/*
 * Spec (music): A person can end a hold.  The page of the originals that Axis
 * keeps says of which albums they are and why; one press, on a page that says
 * what goes and when, ends the hold of what that page showed, and of nothing
 * else.  Nobody but an administrator can, and nothing without the press.
 */
static void
test_tag_kept_let_go(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *first = NULL;
	g_autofree gchar *ask = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *all = NULL;
	AxisTestReply reply;
	guint i;

	(void)data;
	many_ready(fx, 3);
	/* Nothing is kept: no card, and a page that says so. */
	reply = get_as(fx, fx->admin, "/music/tags");
	assert_lacks(reply.body, "id=\"kept\"");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, KEPT);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Axis keeps no original without an end now.");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_run (plan_id, state, field_groups, room_share, confirmed_by, ended_at)"
		" VALUES (1, 'done', '{release}', 50, 'alice', now());"
		"UPDATE music_tag_album SET run_id = 1, state = 'written', ended_at = now(); " ORIGINALS
		"INSERT INTO music_tag_original (recycle_id, reason, since, looked_at) SELECT recycle_id, 'song_gone', '2026-12-28"
		" 10:00:00+00', now() FROM music_tag_file WHERE recycle_id IS NOT NULL AND tag_album_id < (SELECT max(id) FROM"
		" music_tag_album);"
		/* The second one's album is gone from Axis. */
		"UPDATE music_tag_original SET album_id = 990001, until = now(), rel_path = 'x', inode = 1, temp_name = 'x', label = 'Copperfen <Nights> by Bo Sample' WHERE"
		" recycle_id = (SELECT max(recycle_id) FROM music_tag_original);"
		"UPDATE import_recycle SET owner_id = 990001 WHERE id = (SELECT max(recycle_id) FROM music_tag_original);"
		"UPDATE music_tag_file SET recycle_id = NULL WHERE recycle_id = (SELECT max(recycle_id) FROM music_tag_original)");
	reply = get_as(fx, fx->admin, "/music/tags");
	assert_contains(reply.body, "Axis keeps originals of 2 albums: 2 original files, ");
	assert_contains(reply.body, "href=\"" KEPT "\"");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, KEPT);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Paper Album ");
	assert_contains(reply.body, "Copperfen &lt;Nights&gt; by Bo Sample");
	assert_contains(reply.body, "The album was removed from Axis.");
	assert_contains(reply.body, "since 2026-12-28");
	assert_contains(reply.body, "The song is gone from its place.");
	assert_contains(reply.body, "Axis reads the songs again each day, and deletes these originals when every song is as it should be.");
	assert_contains(reply.body, "Let all of these originals go");
	assert_csp_clean(reply.body);
	save_page("tag-kept.html", reply.body);
	axis_test_reply_clear(&reply);
	/* The card on the album's own page leads to its own question. */
	first = g_strdup_printf("%" G_GINT64_FORMAT, query_int(fx, "SELECT album_id FROM music_tag_album ORDER BY id LIMIT 1"));
	ask = g_strdup_printf(KEPT "/let-go?album=%s", first);
	{
		g_autofree gchar *page = g_strdup_printf("/music/tags/albums/%s", first);

		reply = get_as(fx, fx->admin, page);
		assert_contains(reply.body, ask);
		axis_test_reply_clear(&reply);
	}
	reply = get_as(fx, fx->admin, ask);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Axis stops keeping the originals of 1 album: 1 original file, ");
	assert_contains(reply.body, " more. Then the next hourly cleanup deletes them for good.");
	assert_contains(reply.body, "After it, this cannot be taken back.");
	assert_contains(reply.body, "After the period, Axis cannot put the old tags back.");
	assert_contains(reply.body, "Paper Album ");
	assert_lacks(reply.body, "Copperfen");
	assert_csp_clean(reply.body);
	save_page("tag-kept-let-go.html", reply.body);
	digest = value_named(reply.body, "digest");
	axis_test_reply_clear(&reply);
	form = g_strdup_printf("digest=%s&album=%s", digest, first);
	/* A viewer, a press without the page's token, one without what was shown,
	 * and one of another set: nothing. */
	for (i = 0; i < 4; i++) {
		g_autofree gchar *other = g_strdup_printf("digest=%s", digest);

		reply = i == 0 ? get_as(fx, fx->viewer, KEPT) : post_as(fx, fx->admin, i == 1 ? NULL : "/music/tags", KEPT "/let-go",
			i == 2 ? "album=0" : i == 3 ? other : form);
		g_assert_cmpuint(reply.status, ==, i == 2 ? 400 : i == 3 ? 303 : 403);
		if (i == 3)
			assert_contains(axis_test_reply_header(&reply, "Location"), "kept-changed");
		axis_test_reply_clear(&reply);
		g_assert_cmpint(query_int(fx, "SELECT count(remove_after) FROM import_recycle"), ==, 0);
	}
	/* What was shown is not so any more. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_original SET reason = 'song_changed'");
	press_as_admin(fx, KEPT "/let-go", form, "kept-changed");
	g_assert_cmpint(query_int(fx, "SELECT count(remove_after) FROM import_recycle"), ==, 0);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_original SET reason = 'song_gone'");
	press_as_admin(fx, KEPT "/let-go", form, "let-go");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle WHERE remove_after > now() + interval '23 hours'"), ==, 1);
	press_as_admin(fx, KEPT "/let-go", form, "kept-changed");
	reply = get_as(fx, fx->admin, KEPT "?done=let-go");
	assert_contains(reply.body, "Saved. The recycle folders keep these originals for the time that the page said");
	assert_lacks(reply.body, "Paper Album ");
	assert_contains(reply.body, "Copperfen");
	axis_test_reply_clear(&reply);
	/* The album's page and the page that removes it say when they go. */
	{
		g_autofree gchar *page = g_strdup_printf("/music/tags/albums/%s", first);
		g_autofree gchar *remove = g_strdup_printf("/music/albums/%s/remove", first);

		reply = get_as(fx, fx->admin, page);
		assert_contains(reply.body, "A person let them go. Axis removes them at the first cleanup of the recycle folders after ");
		assert_lacks(reply.body, "let-go?album=");
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->admin, remove);
		assert_contains(reply.body, "of Fix tags, which a person let go, is deleted for good after ");
		axis_test_reply_clear(&reply);
	}
	/* All that is left, at once: the one of the album that is gone. */
	g_clear_pointer(&digest, g_free);
	reply = get_as(fx, fx->admin, KEPT "/let-go");
	digest = value_named(reply.body, "digest");
	axis_test_reply_clear(&reply);
	all = g_strdup_printf("digest=%s&album=0", digest);
	press_as_admin(fx, KEPT "/let-go", all, "let-go");
	/* The third album's, which nothing holds, never had an end. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle WHERE remove_after IS NULL"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE text LIKE 'Let 1 original file of Fix tags go%'"), ==,
		2);
}

/*
 * Spec (music): The removal of an album says what becomes of the originals that
 * Fix tags keeps of it: how many, how large, when they go, and which are kept.
 * It says that nothing is deleted only where that is so.
 */
static void
test_tag_remove_says(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *remove = NULL;
	g_autofree gchar *recycle = NULL;
	AxisTestReply reply;

	(void)data;
	many_ready(fx, 1);
	axis_test_db_exec(fx->t->db, ORIGINALS);
	remove = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/remove", query_int(fx, "SELECT album_id FROM music_tag_album"));
	recycle = g_strconcat(remove, "-files", NULL);
	reply = get_as(fx, fx->admin, remove);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "nothing is deleted");
	assert_contains(reply.body, "Fix tags also keeps 1 original file (1\302\240MiB) in the recycle folder, from before it wrote "
		"new tags. After ");
	assert_contains(reply.body, "Axis reads the songs. When each of them is there and whole, Axis deletes the original for good. "
		"When one is missing or damaged, Axis keeps the original, without an end.");
	assert_csp_clean(reply.body);
	save_page("remove-with-originals.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, recycle);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "With no song in the library to compare it with, Axis keeps it without an end.");
	axis_test_reply_clear(&reply);
	/* Let go already: the cleanup deletes it, whatever becomes of the album. */
	axis_test_db_exec(fx->t->db, "UPDATE import_recycle SET remove_after = now()");
	reply = get_as(fx, fx->admin, remove);
	assert_lacks(reply.body, "nothing is deleted");
	assert_contains(reply.body, "1 original file (1\302\240MiB) of Fix tags, whose time is over already, is deleted for good at "
		"the next cleanup of the recycle folders.");
	axis_test_reply_clear(&reply);
	/* Without files, and with an original. */
	axis_test_db_exec(fx->t->db, "UPDATE import_recycle SET remove_after = NULL; DELETE FROM music_file");
	reply = get_as(fx, fx->admin, remove);
	assert_contains(reply.body, "It has no files in a library.");
	assert_lacks(reply.body, "nothing is deleted");
	assert_contains(reply.body, "Axis keeps it without an end.");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): Navidrome's new ids.  An album's plan says what a new album id
 * means there only when a Navidrome is set up, serves the album's folder, and
 * the plan writes that id.
 */
static void
test_tag_plan_navidrome(Fixture *fx, gconstpointer data)
{
	static const gchar says[] = "Navidrome would give this album a new id at its next scan. Its star, rating and play counts "
		"move to the new id.";
	g_autoptr(GError) error = NULL;
	g_autofree gchar *page = NULL;
	AxisTestReply reply;
	guint i;

	(void)data;
	paper_albums(fx, 1);
	page = g_strdup_printf("/music/tags/albums/%" G_GINT64_FORMAT, paper_album(fx, 1));
	tag_plan(fx, AXIS_MUSIC_FIX_SCOPE_ALL, 0);
	tags_writable(fx);
	/* Each condition by itself is not enough, and all three are. */
	for (i = 0; i < 4; i++) {
		axis_test_db_exec(fx->t->db, i == 0 ? "UPDATE music_tag_change SET field = 'release_id' WHERE field = 'group_id'" :
			i == 1 ? "INSERT INTO navidrome_root (root_id, library_id) SELECT max(id), '1' FROM library_root" :
			"SELECT 1");
		if (i == 2) {
			g_assert_true(axis_settings_set(fx->settings, AXIS_COMPAT_NAVIDROME_ADDRESS, "http://navidrome.example:4533",
				&error));
			g_assert_no_error(error);
		}
		if (i == 3)
			axis_test_db_exec(fx->t->db, "UPDATE music_tag_change SET action = 'same', before = after, before_bytes = 'x'"
				" WHERE field = 'release_id'");
		reply = get_as(fx, fx->admin, page);
		g_assert_cmpuint(reply.status, ==, 200);
		if (i == 2)
			assert_contains(reply.body, says);
		else
			assert_lacks(reply.body, says);
		axis_test_reply_clear(&reply);
	}
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_change SET action = 'changed' WHERE field = 'release_id';"
		"DELETE FROM navidrome_root");
	reply = get_as(fx, fx->admin, page);
	assert_lacks(reply.body, says);
	axis_test_reply_clear(&reply);
}

/*
 * Spec (music): A song that is no track of the chosen release.  The album's
 * page names it, from the choice on, and an administrator can have the songs
 * matched again, also when every one is on the release; without a choice it
 * says nothing of it.  After the press the page says what came of it.
 */
static void
test_choose_unmatched(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *done = NULL;
	g_autofree gchar *yes = NULL;
	AxisTestReply reply;
	gint64 album;
	gint64 copy;
	gint64 deluxe;
	gint64 root;

	(void)data;
	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	deluxe = release_of(fx, AXIS_TEST_MB_C2);
	root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "music", AXIS_MEDIA_MUSIC);
	(void)file_song(fx, root, album, query_int(fx, "SELECT t.id FROM meta_music_track t JOIN meta_music_release r"
		" ON r.id = t.release_id WHERE r.mbid = '" AXIS_TEST_MB_C1 "' AND t.position = 1"),
		"01 - Copperfen Nights.flac", SONG_BYTES, "FLAC", "flac");
	(void)file_song(fx, root, album, query_int(fx, "SELECT t.id FROM meta_music_track t JOIN meta_music_release r"
		" ON r.id = t.release_id WHERE r.mbid = '" AXIS_TEST_MB_C1 "' AND t.position = 2"),
		"40 - Unlisted Hum.flac", SONG_BYTES, "FLAC", "flac");
	reply = album_page(fx, fx->admin, album);
	assert_lacks(reply.body, "on no track of the chosen release");
	axis_test_reply_clear(&reply);

	/* (Track 2 of the deluxe edition is another take.) */
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_track t SET recording_id = o.recording_id FROM meta_music_track o,"
		" meta_music_release r WHERE r.id = t.release_id AND r.mbid = '" AXIS_TEST_MB_C2 "' AND t.position = 2"
		" AND o.release_id = r.id AND o.position = 14");
	path = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/release", album);
	form = g_strdup_printf("release=%" G_GINT64_FORMAT, deluxe);
	axis_test_db_exec(fx->t->db, "UPDATE music_file f SET recording_id = t.recording_id FROM meta_music_track t"
		" WHERE t.id = f.track_id");
	/* It would leave the album with fewer of its songs: the page says what
	 * would be, and nothing changes before the yes. */
	reply = post_as(fx, fx->admin, "/music", path, form);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<h1>Choose this release?</h1>");
	assert_contains(reply.body, "1 of the album&#39;s 2 songs in the library would be on the tracks of ");
	assert_contains(reply.body, "The album would have songs for 1 of its 15 tracks; of the release that counts now it has "
		"them for 2 of 12. Nothing says which track this one is: 40 - Unlisted Hum.flac.");
	assert_contains(reply.body, "Nothing has changed yet.");
	assert_contains(reply.body, "Keep the release that counts now");
	assert_contains(reply.body, "name=\"confirm\"");
	assert_contains(reply.body, "name=\"songs\"");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE chosen_release_id IS NOT NULL"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'release_chosen'"), ==, 0);
	/* (A yes to any other number of songs than there would be, or to none that
	 * can be read, is asked again.) */
	{
		static const gchar *const other[] = {
			"&songs=2", "&songs=0", "&songs=x", "&songs=", "", "&songs=-1", "&songs=1x", "&songs=%201", "&songs=1.0",
			"&songs=99999999999999999999", NULL
		};
		guint i;

		for (i = 0; other[i] != NULL; i++) {
			yes = g_strdup_printf("%s&confirm=yes%s", form, other[i]);
			reply = post_as(fx, fx->admin, "/music", path, yes);
			if (reply.status != 200 || strstr(reply.body, "<h1>Choose this release?</h1>") == NULL)
				g_error("\"%s\" was taken for a yes (%u)", other[i], reply.status);
			axis_test_reply_clear(&reply);
			g_clear_pointer(&yes, g_free);
		}
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE chosen_release_id IS NOT NULL"), ==, 0);
	yes = g_strdup_printf("%s&confirm=yes&songs=1", form);
	reply = post_as(fx, fx->admin, "/music", path, yes);
	g_assert_cmpuint(reply.status, ==, 303);
	g_assert_nonnull(strstr(axis_test_reply_header(&reply, "Location"), "done=release"));
	axis_test_reply_clear(&reply);
	done = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "?done=release", album);
	reply = get_as(fx, fx->admin, done);
	/* (The notice itself, and not the history, which has the same words.) */
	{
		const gchar *notice = strstr(reply.body, "notice notice-ok");
		const gchar *end = notice != NULL ? strstr(notice, "</p>") : NULL;
		g_autofree gchar *text = end != NULL ? g_strndup(notice, (gsize)(end - notice)) : NULL;

		g_assert_nonnull(text);
		assert_contains(text, " 1 of its 2 songs in the library is matched to that release&#39;s tracks. Nothing says "
			"which track this one is: 40 - Unlisted Hum.flac.");
	}
	axis_test_reply_clear(&reply);
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "1 of the album&#39;s 2 songs in the library is on no track of the chosen release: "
		"40 - Unlisted Hum.flac.");
	assert_contains(reply.body, "Match the songs again");
	/* (The other is in the list of the chosen release's songs.) */
	g_assert_cmpuint(count_of(reply.body, ">In the library</span>"), ==, 1);
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	reply = album_page(fx, fx->viewer, album);
	assert_contains(reply.body, "40 - Unlisted Hum.flac");
	assert_lacks(reply.body, "Match the songs again");
	axis_test_reply_clear(&reply);

	/* Its file has the name and the length of a track now: the button's post
	 * matches it, and is offered still. */
	{
		g_autofree gchar *from = g_build_filename(fx->disk, "music", "40 - Unlisted Hum.flac", NULL);
		g_autofree gchar *to = g_build_filename(fx->disk, "music", "13 - Copperfen Morning.flac", NULL);

		g_assert_cmpint(g_rename(from, to), ==, 0);
	}
	axis_test_db_exec(fx->t->db, "UPDATE library_file SET rel_path = '13 - Copperfen Morning.flac'"
		" WHERE rel_path LIKE '40 - %'; UPDATE music_file f SET length_ms = t.length_ms FROM library_file lf,"
		" meta_music_track t WHERE lf.id = f.file_id AND lf.rel_path LIKE '13 - %' AND t.position = 13");
	reply = post_as(fx, fx->admin, "/music", path, form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	reply = album_page(fx, fx->admin, album);
	assert_lacks(reply.body, "on no track of the chosen release");
	assert_contains(reply.body, "Match the songs again");
	g_assert_cmpuint(count_of(reply.body, ">In the library</span>"), ==, 2);
	axis_test_reply_clear(&reply);

	/* A second file of a song that the release has, and one that is away: the
	 * first is named as a copy, the second as missing and not as on no track. */
	copy = file_song(fx, root, album, query_int(fx, "SELECT t.id FROM meta_music_track t JOIN meta_music_release r"
		" ON r.id = t.release_id WHERE r.mbid = '" AXIS_TEST_MB_C1 "' AND t.position = 1"),
		"Copy of 01.flac", SONG_BYTES, "FLAC", "flac");
	g_assert_cmpint(copy, >, 0);
	axis_test_db_exec(fx->t->db, "UPDATE library_file SET state = 'missing', missing_at = now(), suspected_at = now(),"
		" suspected_scan_id = 1, suspected_boot_id = 'x', suspected_boottime_us = 1 WHERE rel_path LIKE '13 - %'");
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "1 of the album&#39;s 2 songs in the library is on no track of the chosen release: "
		"Copy of 01.flac.");
	assert_contains(reply.body, "Another file is on the track that this one names: Copy of 01.flac (01 - Copperfen "
		"Nights.flac is on the track). If it is a second copy, move or delete the files that you don&#39;t want, scan the "
		"library folder, and then select Match the songs again. If not, correct the title in the tags, scan the library "
		"folder, and then select Match the songs again.");
	assert_lacks(reply.body, "earlier match only");
	assert_contains(reply.body, "The file of 1 more of its songs is missing, so it is not matched to the chosen release: "
		"13 - Copperfen Morning.flac.");
	axis_test_reply_clear(&reply);

	/* One that only its earlier match puts on a track, its title another. */
	(void)file_song(fx, root, album, query_int(fx, "SELECT t.id FROM meta_music_track t JOIN meta_music_release r"
		" ON r.id = t.release_id WHERE r.mbid = '" AXIS_TEST_MB_C2 "' AND t.position = 3"),
		"Qwx Jkv.flac", SONG_BYTES, "FLAC", "flac");
	axis_test_db_exec(fx->t->db, "UPDATE music_file f SET recording_id = t.recording_id FROM library_file lf,"
		" meta_music_track t WHERE lf.id = f.file_id AND lf.rel_path LIKE 'Qwx Jkv%' AND t.id = f.track_id");
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "1 of the songs is on a track of the chosen release by its earlier match only, since Axis "
		"has read no title in its tags: Qwx Jkv.flac. Check that it is that song.");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);

	/* The same with a title in its tags, still on the other edition's track of
	 * that recording: on none, and both titles are said. */
	axis_test_db_exec(fx->t->db, "UPDATE music_file f SET track_id = t.id, recording_id = t.recording_id FROM library_file"
		" lf, meta_music_track t JOIN meta_music_release r ON r.id = t.release_id WHERE lf.id = f.file_id"
		" AND lf.rel_path LIKE 'Qwx Jkv%' AND r.mbid = '" AXIS_TEST_MB_C1 "' AND t.position = 3;"
		"INSERT INTO music_disk_file (file_id, size, mtime_sec, mtime_nsec, inode, ok, codec, duration_ms, title)"
		" SELECT id, size, coalesce(mtime_sec, 0), coalesce(mtime_nsec, 0), inode, true, 'flac', 183000, 'Paper Moths'"
		" FROM library_file WHERE rel_path LIKE 'Qwx Jkv%'");
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "Qwx Jkv.flac (its title is &quot;Paper Moths&quot;, and its earlier match is "
		"&quot;The Saltmere Road&quot;)");
	assert_lacks(reply.body, "earlier match only");
	axis_test_reply_clear(&reply);

	/* The same, whose file names the recording of the track that it is on: it
	 * stays, and both titles are said. */
	axis_test_db_exec(fx->t->db, "UPDATE music_file f SET track_id = t.id, recording_id = t.recording_id FROM library_file"
		" lf, meta_music_track t JOIN meta_music_release r ON r.id = t.release_id WHERE lf.id = f.file_id"
		" AND lf.rel_path LIKE 'Qwx Jkv%' AND r.mbid = '" AXIS_TEST_MB_C2 "' AND t.position = 3;"
		"UPDATE music_disk_file m SET recording_id = c.mbid FROM music_file f JOIN meta_music_recording c"
		" ON c.id = f.recording_id WHERE f.file_id = m.file_id");
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "1 of the songs is on a track of the chosen release only by the recording id in its file, "
		"which has the title of another song: Qwx Jkv.flac (its title is &quot;Paper Moths&quot;, and the track&#39;s is "
		"&quot;The Saltmere Road&quot;). Check that it is that song.");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
}

/*
 * What the Songs card says of many: 10 names at most; with a chosen release
 * that is no longer listed no button, which could only be refused; and of a
 * release of more tracks than Axis matches, that it is one.
 */
static void
test_choose_many_unmatched(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;
	g_autofree gchar *form = NULL;
	AxisTestReply reply;
	gint64 album;
	gint64 deluxe;
	gint64 root;
	guint i;

	(void)data;
	switch_music(fx, TRUE);
	album = add_copperfen(fx);
	deluxe = release_of(fx, AXIS_TEST_MB_C2);
	root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "music", AXIS_MEDIA_MUSIC);
	/* (Every track of the deluxe edition is another take.) */
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_music_recording (mbid, title)"
		" VALUES ('dddddddd-0000-4000-8000-000000000001', 'Made Up');"
		"UPDATE meta_music_track t SET recording_id = c.id FROM meta_music_release r, meta_music_recording c"
		" WHERE r.id = t.release_id AND r.mbid = '" AXIS_TEST_MB_C2 "' AND c.title = 'Made Up'");
	for (i = 1; i <= 12; i++) {
		g_autofree gchar *name = g_strdup_printf("%u - Unlisted Hum.flac", 50 + i);

		g_autofree gchar *track = g_strdup_printf("SELECT t.id FROM meta_music_track t JOIN meta_music_release r"
			" ON r.id = t.release_id WHERE r.mbid = '" AXIS_TEST_MB_C1 "' AND t.position = %u", i);

		(void)file_song(fx, root, album, query_int(fx, track), name, SONG_BYTES, "FLAC", "flac");
	}
	path = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/release", album);
	form = g_strdup_printf("release=%" G_GINT64_FORMAT, deluxe);
	/* A choice that none is a track of is refused, and says why. */
	reply = post_as(fx, fx->admin, "/music", path, form);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "None of the album&#39;s songs in the library is a track of that release, by its recording "
		"or by its title and length. Nothing was changed.");
	axis_test_reply_clear(&reply);
	/* (Chosen before Axis matched the songs to a choice.) */
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET chosen_release_id = (SELECT id FROM meta_music_release"
		" WHERE mbid = '" AXIS_TEST_MB_C2 "')");
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "12 of the album&#39;s 12 songs in the library are on no track of the chosen release: "
		"51 - Unlisted Hum.flac, ");
	assert_contains(reply.body, "60 - Unlisted Hum.flac and 2 more.");
	assert_lacks(reply.body, "61 - Unlisted Hum.flac");
	assert_contains(reply.body, "Match the songs again");
	axis_test_reply_clear(&reply);

	axis_test_db_exec(fx->t->db, "UPDATE meta_music_release SET gone = true WHERE mbid = '" AXIS_TEST_MB_C2 "'");
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "on no track of the chosen release");
	assert_lacks(reply.body, "Match the songs again");
	axis_test_reply_clear(&reply);

	axis_test_db_exec(fx->t->db, "UPDATE meta_music_release SET gone = false;"
		"INSERT INTO meta_music_track (mbid, release_id, medium, position, title, length_ms,"
		" recording_id) SELECT 'abababab-0000-4000-8000-' || lpad(g::text, 12, '0'), r.id, 1, g, 'Filler ' || g, 60000,"
		" (SELECT id FROM meta_music_recording WHERE title = 'Made Up')"
		" FROM meta_music_release r, generate_series(16, 201) g WHERE r.mbid = '" AXIS_TEST_MB_C2 "'");
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "Axis doesn&#39;t match the songs of this album to the chosen release: it matches at most "
		"200 songs to a release of at most 200 tracks.");
	assert_lacks(reply.body, "Match the songs again");
	axis_test_reply_clear(&reply);
}

/* ── Replace this album's files with these (8.15, 8.18) ─────────── */

/* The 12 songs of Copperfen Nights, made with ffmpeg in @dir with their names
 * and lengths and no tag but MusicBrainz's recording. */
static void
make_songs(
	Fixture     *fx,
	const gchar *dir,
	const gchar *format
){
	g_autofree gchar *list = q_text(fx, "SELECT string_agg(t.position || ':' || round(t.length_ms / 1000.0) || ':' ||"
		" t.title, E'\n' ORDER BY t.position) FROM meta_music_track t JOIN meta_music_group mg ON mg.reference_release_id ="
		" t.release_id AND mg.title_id = %" G_GINT64_FORMAT, title_of(fx, AXIS_TEST_MB_B1));
	g_auto(GStrv) songs = g_strsplit(list, "\n", -1);
	g_autoptr(GPtrArray) argv = g_ptr_array_new();
	g_autoptr(GError) error = NULL;
	g_autofree gchar *err = NULL;
	gint status = 0;
	guint i;

	g_assert_cmpuint(g_strv_length(songs), ==, 12);
	g_ptr_array_add(argv, (gpointer)"sh");
	g_ptr_array_add(argv, (gpointer)"tests/tools/make-music-album.sh");
	g_ptr_array_add(argv, (gpointer)"-f");
	g_ptr_array_add(argv, (gpointer)format);
	g_ptr_array_add(argv, (gpointer)"-a");
	g_ptr_array_add(argv, (gpointer)"Bo Sample");
	g_ptr_array_add(argv, (gpointer)"-A");
	g_ptr_array_add(argv, (gpointer)"Copperfen Nights");
	g_ptr_array_add(argv, (gpointer)dir);
	for (i = 0; songs[i] != NULL; i++)
		g_ptr_array_add(argv, songs[i]);
	g_ptr_array_add(argv, NULL);
	g_assert_true(g_spawn_sync(NULL, (gchar **)argv->pdata, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &err, &status,
		&error));
	g_assert_no_error(error);
	if (!g_spawn_check_wait_status(status, NULL))
		g_error("make-music-album.sh failed: %s", err);
}

/* The album with its 12 songs as MP3s, and a download of it in FLAC that a
 * person grabbed, whose import ended for the album has every song: the
 * import's id, 0 when the tools are not here (the test is skipped). */
static gint64
replace_offer_ready(
	Fixture *fx,
	gint64  *album
){
	g_autofree gchar *ffmpeg = g_find_program_in_path("ffmpeg");
	g_autofree gchar *ffprobe = g_find_program_in_path("ffprobe");
	g_autofree gchar *dir = g_strdup_printf("%s/music/" BO_FOLDER, fx->disk);
	g_autofree gchar *got = g_strdup_printf("%s/downloads/Bo Sample - Copperfen Nights (2019) [FLAC]", fx->disk);
	g_autofree gchar *download = NULL;
	g_autofree gchar *said = NULL;
	g_autoptr(GError) error = NULL;
	AxisImportReport report;
	AxisDbConn *conn;
	gint64 import_id = 0;
	gint64 root;

	if (ffmpeg == NULL || ffprobe == NULL) {
		g_test_skip("ffmpeg and ffprobe are needed to make and read audio files");
		return 0;
	}
	switch_music(fx, TRUE);
	*album = add_copperfen(fx);
	root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "music", AXIS_MEDIA_MUSIC);
	(void)axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "downloads", AXIS_MEDIA_DOWNLOADS);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	make_songs(fx, dir, "mp3");
	make_songs(fx, got, "flac");
	axis_scan_result_free(axis_test_library_scan(fx->t, root));
	g_free(q_text(fx, "UPDATE music_album SET root_id = %" G_GINT64_FORMAT ", folder = '" BO_FOLDER "' WHERE id = %"
		G_GINT64_FORMAT " RETURNING id", root, *album));
	axis_test_db_exec(fx->t->db, "INSERT INTO music_file (album_id, track_id, recording_id, file_id, format, codec) SELECT"
		" a.id, t.id, t.recording_id, lf.id, 'MP3 V0', 'mp3' FROM music_album a JOIN meta_music_group mg ON mg.title_id ="
		" a.title_id JOIN meta_music_track t ON t.release_id = mg.reference_release_id JOIN library_file lf ON"
		" lf.rel_path LIKE '%/' || lpad(t.position::text, 2, '0') || ' - %.mp3'");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 12);
	download = q_text(fx, "INSERT INTO download (client_name, client_ref, protocol, source, release_name, module, state,"
		" size_bytes, done_bytes, client_path, volume_id, rel_path, sent_at, completed_at) VALUES ('Usenet',"
		" 'ref-replace', 'usenet', 'file', 'Bo Sample - Copperfen Nights (2019) [FLAC]', 'music', 'completed', 1000, 1000,"
		" '/data/downloads/x', %" G_GINT64_FORMAT ", 'downloads/Bo Sample - Copperfen Nights (2019) [FLAC]', now(), now())"
		" RETURNING id", fx->volume_id);
	g_free(q_text(fx, "INSERT INTO music_grab (album_id, release_name, protocol, name_key, download_id, sent_at,"
		" completed_at, manual, grabbed_by) VALUES (%" G_GINT64_FORMAT ", 'Bo Sample - Copperfen Nights (2019) [FLAC]',"
		" 'usenet', 'bo sample copperfen nights', %s, now(), now(), true, 'root') RETURNING id", *album, download));
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_nonnull(conn);
	g_assert_true(axis_import_request(fx->import, conn, "music", g_ascii_strtoll(download, NULL, 10), &import_id, NULL,
		&error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->t->pool, conn);
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_import_run(fx->import, import_id, NULL, &report, &error));
	g_assert_no_error(error);
	said = q_text(fx, "SELECT state || ' ' || coalesce(reason, '-') || ': ' || coalesce(reason_text, '') FROM import");
	if (!g_str_has_prefix(said, "dismissed nothing_wanted"))
		g_error("the import did not end as expected: %s", said);
	return import_id;
}

/*
 * Task 8.15.  The import's page of a grab by hand of an album that has every
 * song has the button, apart, for an administrator only; the page it leads to
 * names each file that goes and each that comes with its format and size, says
 * where they go, for how long and how they come back, what is done to tags and
 * names, and writes nothing; it says why when it cannot be done now.  A press
 * replaces the files; one with another digest, one of a viewer and one of a
 * page that has changed since replace nothing.
 */
static void
test_replace_files_page(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *import_page = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *input = NULL;
	AxisTestReply reply;
	gint64 album = 0;
	gint64 import_id;

	(void)data;
	import_id = replace_offer_ready(fx, &album);
	if (import_id == 0)
		return;
	import_page = g_strdup_printf("/imports/%" G_GINT64_FORMAT, import_id);
	page = g_strdup_printf("/music/replace/%" G_GINT64_FORMAT, import_id);
	reply = get_as(fx, fx->admin, import_page);
	g_assert_cmpuint(reply.status, ==, 200);
	save_page("replace-import.html", reply.body);
	assert_contains(reply.body, "Use these files for the album");
	assert_contains(reply.body, "Replace this album&#39;s files with these</a>");
	assert_contains(reply.body, page);
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, import_page);
	assert_lacks(reply.body, "Use these files for the album");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, page);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);

	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	save_page("replace-confirm.html", reply.body);
	assert_contains(reply.body, "<h1>Replace this album&#39;s files with these?</h1>");
	assert_contains(reply.body, "The 12 files of ");
	assert_contains(reply.body, "take their place, song by song, in " BO_FOLDER " of the library folder music.");
	assert_contains(reply.body, "to the recycle folder of the disk (.axis-recycle at its top), keeps them there for 2 days, "
		"and then deletes them for good.");
	assert_contains(reply.body, "Axis has no button that puts them back.");
	assert_contains(reply.body, "Tags: ");
	assert_contains(reply.body, "The download: Axis takes its files as in every import.");
	assert_contains(reply.body, "Names: each new file gets the name that the table shows.");
	assert_contains(reply.body, "All or nothing: ");
	assert_contains(reply.body, BO_FOLDER "/01 - Copperfen Nights.mp3");
	assert_contains(reply.body, BO_FOLDER "/12 - Last Ferry.flac");
	assert_contains(reply.body, "MP3 V0, ");
	assert_contains(reply.body, "FLAC, ");
	assert_contains(reply.body, "Keep the album&#39;s files</a>");
	assert_contains(reply.body, ">Replace the album&#39;s files</button>");
	assert_csp_clean(reply.body);
	input = input_named(reply.body, "digest");
	g_assert_nonnull(input);
	{
		const gchar *at = strstr(input, "value=\"");

		g_assert_nonnull(at);
		digest = g_strndup(at + strlen("value=\""), 64);
	}
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_replace"), ==, 0);

	/* Not confirmed, another page's, and a viewer's. */
	reply = post_as(fx, fx->admin, page, page, "confirm=yes");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	form = g_strdup_printf("confirm=yes&digest=%064d", 0);
	reply = post_as(fx, fx->admin, page, page, form);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "What replacing does changed since this page was drawn, so nothing was replaced.");
	axis_test_reply_clear(&reply);
	g_free(form);
	form = g_strdup_printf("confirm=yes&digest=%s", digest);
	reply = post_as(fx, fx->viewer, "/music", page, form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);

	/* Read-only storage: said, and no button. */
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	while (g_main_context_iteration(NULL, FALSE))
		;
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "Axis cannot do this now, and nothing is replaced. Read-only storage is on");
	assert_lacks(reply.body, "Replace the album&#39;s files</button>");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, import_page);
	assert_contains(reply.body, "Read-only storage is on");
	assert_lacks(reply.body, "Replace this album&#39;s files with these</a>");
	axis_test_reply_clear(&reply);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	while (g_main_context_iteration(NULL, FALSE))
		;
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_replace"), ==, 0);
	g_assert_true(in_album_folder(fx, "01 - Copperfen Nights.mp3"));
	g_assert_false(in_album_folder(fx, "01 - Copperfen Nights.flac"));

	/* The press; and the second of a double click, which finds it taken. */
	reply = post_as(fx, fx->admin, page, page, form);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=replace_files");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_replace_file"), ==, 12);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import WHERE state = 'waiting'"), ==, 1);
	reply = post_as(fx, fx->admin, import_page, page, form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_replace"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_action WHERE action = 'retry'"), ==, 1);

	/* Had Axis grabbed it, the page would say nothing. */
	axis_test_db_exec(fx->t->db, "UPDATE import SET state = 'dismissed', reason = 'nothing_wanted', finished_at = now();"
		"UPDATE music_grab SET manual = false, grabbed_by = NULL, closed_at = now(), close_reason = 'not_imported'");
	reply = get_as(fx, fx->admin, import_page);
	assert_lacks(reply.body, "Use these files for the album");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
}

/*
 * Task 8.18 at page level: after the files are replaced from the page, the
 * songs' rows are the same rows, each with its new file, and the album's page
 * shows the 12 songs with the new format.
 */
static void
test_replace_files_keeps_song_rows(Fixture *fx, gconstpointer data)
{
	static const gchar rows[] = "SELECT string_agg(id::text || ':' || track_id::text, ',' ORDER BY id) FROM music_file";
	g_autoptr(GError) error = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *import_page = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *input = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *state = NULL;
	AxisImportReport report;
	AxisTestReply reply;
	gint64 album = 0;
	gint64 import_id;

	(void)data;
	import_id = replace_offer_ready(fx, &album);
	if (import_id == 0)
		return;
	before = q_text(fx, "%s", rows);
	import_page = g_strdup_printf("/imports/%" G_GINT64_FORMAT, import_id);
	page = g_strdup_printf("/music/replace/%" G_GINT64_FORMAT, import_id);
	reply = get_as(fx, fx->admin, page);
	input = input_named(reply.body, "digest");
	axis_test_reply_clear(&reply);
	g_assert_nonnull(input);
	form = g_strdup_printf("confirm=yes&digest=%.64s", strstr(input, "value=\"") + strlen("value=\""));
	reply = post_as(fx, fx->admin, page, page, form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_import_run(fx->import, import_id, NULL, &report, &error));
	g_assert_no_error(error);
	state = q_text(fx, "SELECT state || ' ' || coalesce(reason_text, '') FROM import");
	g_test_message("%s", state);
	g_assert_true(g_str_has_prefix(state, "imported"));
	after = q_text(fx, "%s", rows);
	g_assert_cmpstr(after, ==, before);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file m JOIN library_file f ON f.id = m.file_id WHERE"
		" m.format = 'FLAC' AND f.state = 'present' AND f.rel_path LIKE '%.flac'"), ==, 12);
	g_assert_true(in_album_folder(fx, "01 - Copperfen Nights.flac"));
	g_assert_false(in_album_folder(fx, "01 - Copperfen Nights.mp3"));
	g_assert_true(in_recycle(fx, "01 - Copperfen Nights.mp3"));
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "Every song of its release is in the library.");
	assert_lacks(reply.body, "MP3 V0");
	axis_test_reply_clear(&reply);
	/* The import's page lists where each old file is, and offers no more. */
	reply = get_as(fx, fx->admin, import_page);
	assert_contains(reply.body, "Replaced files in the recycle folder");
	assert_contains(reply.body, "01 - Copperfen Nights.mp3");
	assert_lacks(reply.body, "Use these files for the album");
	axis_test_reply_clear(&reply);
}

/* ── Soulseek (stage 8, task 10.15 to 10.17) ────────────────────── */

#define SOULSEEK_KEY  "made-up-slskd-key-2f6b8c31d0"
#define SOULSEEK_CARD "/music/settings"
#define SOULSEEK_BASE "/music/settings/soulseek"
/* (A name cannot hold a slash: the database refuses it.) */
#define HOSTILE_USER  "<b onclick=alert(1)>\"'&mock \xe2\x80\xaepeer"
#define HOSTILE_WORDS "</bdi><script>alert(2)</script>\"'&"

typedef struct
{
	AxisTestSlskd *slskd;
	gchar         *folder;
	gint64         client_id;
} Soulseek;

/* The stand-in slskd as a client, and Music on; nothing of Soulseek is
 * switched on.  @client: FALSE for no client at all. */
static Soulseek *
soulseek_begin(
	Fixture  *fx,
	gboolean  client
){
	Soulseek *s = g_new0(Soulseek, 1);
	AxisDownloadTuning tuning;
	AxisDownloadClientSpec spec;
	g_autoptr(GError) error = NULL;

	axis_download_slskd_forget();
	g_assert_true(axis_downloads_add_kind(fx->downloads, axis_download_slskd_kind(), &error));
	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 1500;
	tuning.peer_waits_percent = 1;
	axis_downloads_set_tuning(fx->downloads, &tuning);
	axis_music_soulseek_set_waits(fx->music, 1);
	s->folder = g_build_filename(fx->disk, "slskd", NULL);
	axis_test_storage_mkdir(s->folder);
	s->slskd = axis_test_slskd_new(SOULSEEK_KEY, s->folder);
	s->slskd->logged_in = TRUE;
	switch_music(fx, TRUE);
	if (client) {
		memset(&spec, 0, sizeof(spec));
		spec.name = "Made up slskd";
		spec.kind = AXIS_DOWNLOAD_SLSKD_NAME;
		spec.address = s->slskd->base;
		spec.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
		spec.enabled = TRUE;
		spec.secret = SOULSEEK_KEY;
		spec.downloads_folder = "/app/downloads";
		g_assert_true(axis_downloads_save_client(fx->downloads, 0, &spec, &s->client_id, &error));
		g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
		g_assert_true(axis_downloads_add_path_map(fx->downloads, s->client_id, "/app/downloads", fx->volume_id, "slskd",
			&error));
	}
	g_assert_no_error(error);
	return s;
}

static void
soulseek_end(Soulseek *s)
{
	axis_test_slskd_free(s->slskd);
	axis_download_slskd_forget();
	g_free(s->folder);
	g_free(s);
}

/* A person's yes to the account of the slskd that is chosen now, as the page gives
 * it: read first, then confirmed as it was read. */
static gboolean
confirm_account(
	AxisMusic  *music,
	GError    **error
){
	g_autoptr(AxisMusicSoulseek) shown = NULL;
	gboolean confirmed = FALSE;

	return axis_music_soulseek_get(music, &shown, error) &&
		axis_music_soulseek_confirm_account(music, shown, "root", &confirmed, error) && confirmed;
}

/* The form of the account's page as it is now: the account @account of the slskd
 * that the page names. */
static gchar *
account_form(
	Fixture     *fx,
	const gchar *account
){
	AxisTestReply reply = get_as(fx, fx->admin, SOULSEEK_BASE "/account");
	g_auto(GStrv) parts = g_strsplit(reply.body, "name=\"slskd\"", 2);
	const gchar *value = g_strv_length(parts) == 2 ? strstr(parts[1], "value=\"") : NULL;
	g_autofree gchar *digest = NULL;

	g_assert_nonnull(value);
	digest = g_strndup(value + strlen("value=\""), 64);
	g_assert_cmpuint(strspn(digest, "0123456789abcdef"), ==, 64);
	axis_test_reply_clear(&reply);
	return g_strdup_printf("account=%s&slskd=%s", account, digest);
}

/* Switched on, chosen and confirmed, as the pages do it. */
static void
soulseek_ready(
	Fixture  *fx,
	Soulseek *s
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_music_soulseek_choose_client(fx->music, s->client_id, &error));
	g_assert_true(confirm_account(fx->music, &error));
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_SOULSEEK, "true", &error));
	g_assert_no_error(error);
}

static gboolean
soulseek_on(Fixture *fx)
{
	return axis_settings_get_boolean(fx->settings, AXIS_MUSIC_SETTING_SOULSEEK);
}

static guint
soulseek_calls(Soulseek *s)
{
	guint n;

	axis_test_slskd_lock(s->slskd);
	n = s->slskd->calls->len;
	axis_test_slskd_unlock(s->slskd);
	return n;
}

/* Nothing that reaches the network: searches, listings and batches. */
static void
assert_nothing_asked(Soulseek *s)
{
	guint i;

	axis_test_slskd_lock(s->slskd);
	for (i = 0; i < s->slskd->calls->len; i++) {
		const gchar *call = g_ptr_array_index(s->slskd->calls, i);

		g_assert_false(g_str_has_prefix(call, "POST "));
		g_assert_false(g_str_has_prefix(call, "PUT "));
	}
	axis_test_slskd_unlock(s->slskd);
}

static void
post_goes(
	Fixture     *fx,
	const gchar *token_from,
	const gchar *path,
	const gchar *form,
	const gchar *location
){
	AxisTestReply reply = post_as(fx, fx->admin, token_from, path, form);

	if (reply.status != 303)
		g_error("expected a redirect of %s, got %u:\n%s", path, reply.status, reply.body);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, location);
	axis_test_reply_clear(&reply);
}

static AxisTestReply
page_of(
	Fixture     *fx,
	const gchar *path,
	guint        status
){
	AxisTestReply reply = get_as(fx, fx->admin, path);

	if (reply.status != status)
		g_error("expected %u of %s, got %u:\n%s", status, path, reply.status, reply.body);
	assert_csp_clean(reply.body);
	assert_lacks(reply.body, SOULSEEK_KEY);
	return reply;
}

/*
 * The card on Music settings: both switches ship off, a GET asks slskd for
 * nothing and changes nothing, the facts before the schedule's switch are
 * there, limits are kept, and switching on leads to the account's page first.
 */
static void
test_soulseek_card(Fixture *fx, gconstpointer data)
{
	Soulseek *s = soulseek_begin(fx, FALSE);
	g_autofree gchar *form = NULL;
	AxisTestReply reply = page_of(fx, SOULSEEK_CARD, 200);

	(void)data;
	assert_contains(reply.body, "id=\"soulseek\"");
	assert_contains(reply.body, "No slskd has been added yet.");
	assert_contains(reply.body, "Nothing is sent to slskd or to Soulseek.");
	assert_lacks(reply.body, "action=\"" SOULSEEK_BASE "/test\"");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, SOULSEEK_CARD, SOULSEEK_BASE, "on=yes&client=0");
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "Not saved: choose the slskd that Axis asks before you switch Search Soulseek on.");
	axis_test_reply_clear(&reply);
	soulseek_end(s);

	{
		AxisDownloadClientSpec spec;
		g_autoptr(GError) error = NULL;

		s = g_new0(Soulseek, 1);
		s->folder = g_build_filename(fx->disk, "slskd", NULL);
		s->slskd = axis_test_slskd_new(SOULSEEK_KEY, s->folder);
		s->slskd->logged_in = TRUE;
		memset(&spec, 0, sizeof(spec));
		spec.name = "Made up <i>slskd</i>";
		spec.kind = AXIS_DOWNLOAD_SLSKD_NAME;
		spec.address = s->slskd->base;
		spec.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
		spec.enabled = TRUE;
		spec.secret = SOULSEEK_KEY;
		spec.downloads_folder = "/app/downloads";
		g_assert_true(axis_downloads_save_client(fx->downloads, 0, &spec, &s->client_id, &error));
		g_assert_no_error(error);
	}
	reply = page_of(fx, SOULSEEK_CARD, 200);
	save_page("soulseek-card-off.html", reply.body);
	assert_contains(reply.body, "Made up &lt;i&gt;slskd&lt;/i&gt;");
	assert_contains(reply.body, "Spammers, automated clients (robot/bot), combinations of such, or scripts otherwise failing to "
		"implement the full range of Soulseek features are not allowed to connect to the Soulseek service.");
	assert_contains(reply.body, "href=\"https://www.slsknet.org/news/node/681\"");
	assert_contains(reply.body, "slskd sends no wishlist search");
	assert_contains(reply.body, "at most one every 12 minutes");
	assert_contains(reply.body, "0 of 100 searches today, 0 of 10 in the last hour, 0 of 10 folders; of which the schedule");
	{
		g_autofree gchar *on = input_named(reply.body, "on");
		g_autofree gchar *schedule = input_named(reply.body, "schedule");

		g_assert_null(strstr(on, "checked"));
		g_assert_null(strstr(schedule, "checked"));
	}
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(soulseek_calls(s), ==, 0);

	/* A viewer, and a form without its token. */
	form = g_strdup_printf("on=yes&schedule=yes&client=%" G_GINT64_FORMAT "&hour=8&day=90&fetches=6&queue=60&retry=14",
		s->client_id);
	reply = post_as(fx, fx->viewer, NULL, SOULSEEK_BASE, form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, NULL, SOULSEEK_BASE, form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT coalesce(client_id, 0) FROM music_soulseek_source"), ==, 0);

	/* Above a ceiling: nothing is saved, and what was typed stays. */
	reply = post_as(fx, fx->admin, SOULSEEK_CARD, SOULSEEK_BASE, "hour=21&day=90&client=0");
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "Not saved:");
	assert_contains(reply.body, "value=\"21\"");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(axis_settings_get_integer(fx->settings, AXIS_MUSIC_SETTING_SOULSEEK_DAY), ==, 100);

	/* Everything but the switch is saved; the account comes first. */
	post_goes(fx, SOULSEEK_CARD, SOULSEEK_BASE, form, SOULSEEK_BASE "/account");
	g_assert_false(soulseek_on(fx));
	g_assert_true(axis_settings_get_boolean(fx->settings, AXIS_MUSIC_SETTING_SOULSEEK_SCHEDULE));
	g_assert_cmpint(axis_settings_get_integer(fx->settings, AXIS_MUSIC_SETTING_SOULSEEK_HOUR), ==, 8);
	g_assert_cmpint(axis_settings_get_integer(fx->settings, AXIS_MUSIC_SETTING_SOULSEEK_RETRY), ==, 14);
	g_assert_cmpint(query_int(fx, "SELECT client_id FROM music_soulseek_source"), ==, s->client_id);
	g_assert_cmpuint(soulseek_calls(s), ==, 0);

	/* Trying the connection is allowed while it is off, and starts no clock. */
	s->slskd->logged_in = FALSE;
	post_goes(fx, SOULSEEK_CARD, SOULSEEK_BASE "/test", "from=card", SOULSEEK_CARD "?done=soulseek-tested&at=soulseek#soulseek");
	g_assert_cmpuint(soulseek_calls(s), >, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_soulseek_source WHERE login_lost_at IS NULL"), ==, 1);
	assert_nothing_asked(s);
	soulseek_end(s);
}

/*
 * The account's page names the account, and only its POST, with the name that
 * it showed, confirms it and switches the source on.
 */
static void
test_soulseek_account_page(Fixture *fx, gconstpointer data)
{
	Soulseek *s = soulseek_begin(fx, TRUE);
	g_autofree gchar *form = NULL;
	g_autofree gchar *other = NULL;
	g_autofree gchar *elsewhere = NULL;
	g_autoptr(GError) error = NULL;
	AxisTestReply reply = page_of(fx, SOULSEEK_BASE "/account", 200);

	(void)data;
	assert_contains(reply.body, "No slskd is chosen.");
	assert_lacks(reply.body, "Use this account");
	axis_test_reply_clear(&reply);
	g_assert_true(axis_music_soulseek_choose_client(fx->music, s->client_id, &error));

	/* Not logged in: no account to confirm, and no way to. */
	s->slskd->logged_in = FALSE;
	reply = page_of(fx, SOULSEEK_BASE "/account", 200);
	assert_contains(reply.body, "slskd is not logged in to Soulseek, so there is no account to confirm.");
	assert_contains(reply.body, "Try the connection");
	assert_lacks(reply.body, ">Use this account<");
	axis_test_reply_clear(&reply);
	s->slskd->logged_in = TRUE;
	reply = page_of(fx, SOULSEEK_BASE "/account", 200);
	save_page("soulseek-account.html", reply.body);
	form = account_form(fx, AXIS_TEST_SLSKD_ACCOUNT);
	other = account_form(fx, "another-account");
	elsewhere = g_strdup(form);
	elsewhere[strlen(elsewhere) - 1] = g_str_has_suffix(form, "0") ? '1' : '0';
	assert_contains(reply.body, AXIS_TEST_SLSKD_ACCOUNT "</bdi><span>, the account that your slskd is logged in with. Other people "
		"see this name.");
	assert_contains(reply.body, "you lose it for your own use too, with any privileges you bought.");
	assert_contains(reply.body, "A person who bans it stops your own downloads from them too.");
	assert_contains(reply.body, ">Use this account<");
	assert_lacks(reply.body, AXIS_TEST_SLSKD_VPN);
	axis_test_reply_clear(&reply);
	g_assert_false(soulseek_on(fx));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_soulseek_source WHERE account_confirmed_at IS NULL"), ==, 1);

	/* Another name, or another slskd, than the page showed; no token; a viewer. */
	reply = post_as(fx, fx->admin, SOULSEEK_BASE "/account", SOULSEEK_BASE "/account", other);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "changed since this page was drawn, so nothing was confirmed. This is the account now.");
	assert_contains(reply.body, ">Use this account<");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, SOULSEEK_BASE "/account", SOULSEEK_BASE "/account", elsewhere);
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, SOULSEEK_BASE "/account", SOULSEEK_BASE "/account", NULL);
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, SOULSEEK_BASE "/account", SOULSEEK_BASE "/account", "account=" AXIS_TEST_SLSKD_ACCOUNT
		"&slskd=%FF");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, NULL, SOULSEEK_BASE "/account", form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, SOULSEEK_BASE "/account");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_false(soulseek_on(fx));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_soulseek_source WHERE account_confirmed_at IS NULL"), ==, 1);

	post_goes(fx, SOULSEEK_BASE "/account", SOULSEEK_BASE "/account", form,
		SOULSEEK_CARD "?done=soulseek-on&at=soulseek#soulseek");
	g_assert_true(soulseek_on(fx));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_soulseek_source WHERE account_confirmed_by = 'root'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SOULSEEK_KIND "' AND state = 'queued'"), ==,
		1);
	/* The name is on that page alone. */
	reply = page_of(fx, SOULSEEK_CARD, 200);
	assert_lacks(reply.body, AXIS_TEST_SLSKD_ACCOUNT);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_soulseek_source x WHERE x::text LIKE '%" AXIS_TEST_SLSKD_ACCOUNT
		"%'"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM download_client x WHERE x::text LIKE '%" AXIS_TEST_SLSKD_ACCOUNT "%'"), ==,
		0);

	/* Another key at the client: on, unconfirmed, and nothing sent. */
	g_assert_cmpint(query_int(fx, "WITH u AS (UPDATE music_soulseek_source SET account_confirmed_path = '/elsewhere'"
		" RETURNING 1) SELECT count(*) FROM u"), ==, 1);
	reply = page_of(fx, SOULSEEK_CARD, 200);
	assert_contains(reply.body, "no one has confirmed the Soulseek account that it uses.");
	assert_contains(reply.body, "href=\"" SOULSEEK_BASE "/account\"");
	axis_test_reply_clear(&reply);
	assert_nothing_asked(s);
	soulseek_end(s);
}

/* slskd's login is lost for longer than an hour, as the job sees it. */
static void
soulseek_lost(
	Fixture  *fx,
	Soulseek *s
){
	g_autoptr(GError) error = NULL;
	guint i;

	g_assert_true(axis_music_soulseek_look(fx->music, NULL, &error));
	s->slskd->logged_in = FALSE;
	for (i = 1; i <= 64; i++) {
		axis_music_soulseek_set_clock(fx->music, i * 60);
		g_assert_true(axis_music_soulseek_look(fx->music, NULL, &error));
	}
	g_assert_no_error(error);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_soulseek_source WHERE stop_kind = 'lost'"), ==, 1);
}

/* The stop's page: what happened, what Axis did before it, and the one way
 * back, which slskd's login must allow. */
static void
test_soulseek_stop_page(Fixture *fx, gconstpointer data)
{
	Soulseek *s = soulseek_begin(fx, TRUE);
	gint64 album = add_copperfen(fx);
	g_autofree gchar *uses = NULL;
	AxisTestReply reply = page_of(fx, SOULSEEK_BASE "/stop", 200);

	(void)data;
	assert_contains(reply.body, "Soulseek is not stopped");
	axis_test_reply_clear(&reply);
	soulseek_ready(fx, s);
	uses = g_strdup_printf("WITH u AS (INSERT INTO music_soulseek_use (kind, album_id, person, at, made) VALUES"
		" ('search', %" G_GINT64_FORMAT ", true, now() - interval '5 minutes', true),"
		" ('fetch', %" G_GINT64_FORMAT ", false, now() - interval '4 minutes', true),"
		" ('search', NULL, false, now() - interval '3 minutes', true),"
		" ('search', %" G_GINT64_FORMAT ", false, now() - interval '2 days', true) RETURNING 1) SELECT count(*) FROM u", album,
		album, album);
	g_assert_cmpint(query_int(fx, uses), ==, 4);
	soulseek_lost(fx, s);

	reply = page_of(fx, SOULSEEK_BASE "/stop", 200);
	save_page("soulseek-stop.html", reply.body);
	assert_contains(reply.body, "Axis stopped Soulseek at ");
	assert_contains(reply.body, "slskd lost its login to Soulseek at ");
	assert_contains(reply.body, "Axis cannot tell a ban from an outage");
	assert_contains(reply.body, "Disconnected from the Soulseek server");
	assert_contains(reply.body, "A search for Copperfen Nights by Bo Sample");
	assert_contains(reply.body, "The songs of a folder asked of a person who shares it for Copperfen Nights by Bo Sample");
	assert_contains(reply.body, "A search for an album that was removed since");
	g_assert_cmpint(query_int(fx, "SELECT 1"), ==, 1);
	{
		g_auto(GStrv) searches = g_strsplit(reply.body, "A search for ", -1);

		/* (Not the one of two days ago.) */
		g_assert_cmpuint(g_strv_length(searches), ==, 3);
	}
	assert_lacks(reply.body, ">Switch Soulseek on again<");
	assert_contains(reply.body, "Keep it stopped");
	axis_test_reply_clear(&reply);

	/* Without slskd's login it stays stopped, whoever posts what. */
	reply = post_as(fx, fx->admin, SOULSEEK_BASE "/stop", SOULSEEK_BASE "/stop", NULL);
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, NULL, SOULSEEK_BASE "/stop", NULL);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_soulseek_source WHERE stopped_at IS NOT NULL"), ==, 1);

	s->slskd->logged_in = TRUE;
	/* Nor while Axis could not file what it fetches: the test says so. */
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", NULL));
	reply = post_as(fx, fx->admin, SOULSEEK_BASE "/stop", SOULSEEK_BASE "/stop", NULL);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Axis cannot use slskd as it is now, so Soulseek stays stopped.");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_soulseek_source WHERE stopped_at IS NOT NULL"), ==, 1);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", NULL));
	post_goes(fx, SOULSEEK_BASE "/stop", SOULSEEK_BASE "/test", "from=stop", SOULSEEK_BASE "/stop?done=tested");
	reply = page_of(fx, SOULSEEK_BASE "/stop?done=tested", 200);
	assert_contains(reply.body, "The connection works, and slskd is logged in to Soulseek.");
	assert_contains(reply.body, ">Switch Soulseek on again<");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_soulseek_source WHERE stopped_at IS NOT NULL"), ==, 1);
	post_goes(fx, SOULSEEK_BASE "/stop", SOULSEEK_BASE "/stop", NULL,
		SOULSEEK_CARD "?done=soulseek-resumed&at=soulseek#soulseek");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_soulseek_source WHERE stopped_at IS NULL AND resumed_by = 'root'"),
		==, 1);
	g_assert_true(soulseek_on(fx));
	reply = page_of(fx, SOULSEEK_CARD, 200);
	assert_contains(reply.body, "Half the day&#39;s budget is all there is until ");
	axis_test_reply_clear(&reply);
	assert_nothing_asked(s);
	soulseek_end(s);
}

/* One notice while it is stopped, with its way to the stop; switched off, it
 * ends, and switching on again goes through the stop's page. */
static void
test_soulseek_one_notice(Fixture *fx, gconstpointer data)
{
	Soulseek *s = soulseek_begin(fx, TRUE);
	g_autofree gchar *on = g_strdup_printf("on=yes&client=%" G_GINT64_FORMAT, s->client_id);
	g_autofree gchar *off = g_strdup_printf("client=%" G_GINT64_FORMAT, s->client_id);
	g_auto(GStrv) parts = NULL;
	AxisTestReply reply;

	(void)data;
	soulseek_ready(fx, s);
	axis_test_web_read_attention(fx->web);
	reply = page_of(fx, "/attention", 200);
	assert_lacks(reply.body, "Soulseek is stopped");
	axis_test_reply_clear(&reply);
	soulseek_lost(fx, s);
	axis_test_web_read_attention(fx->web);
	reply = page_of(fx, "/attention", 200);
	assert_contains(reply.body, "Soulseek is stopped: slskd lost its login from ");
	assert_contains(reply.body, "href=\"" SOULSEEK_BASE "/stop\"");
	assert_contains(reply.body, "Review the stop");
	parts = g_strsplit(reply.body, "Soulseek is stopped", -1);
	g_assert_cmpuint(g_strv_length(parts), ==, 2);
	axis_test_reply_clear(&reply);

	/* The card says so, and can switch it off. */
	reply = page_of(fx, SOULSEEK_CARD, 200);
	save_page("soulseek-card-stopped.html", reply.body);
	assert_contains(reply.body, "Stopped since ");
	assert_contains(reply.body, "href=\"" SOULSEEK_BASE "/stop\"");
	axis_test_reply_clear(&reply);
	post_goes(fx, SOULSEEK_CARD, SOULSEEK_BASE, off, SOULSEEK_CARD "?done=soulseek-saved&at=soulseek#soulseek");
	g_assert_false(soulseek_on(fx));
	axis_test_web_read_attention(fx->web);
	reply = page_of(fx, "/attention", 200);
	assert_lacks(reply.body, "Soulseek is stopped");
	axis_test_reply_clear(&reply);

	/* On again: not by the card, whose Save leads to the stop. */
	post_goes(fx, SOULSEEK_CARD, SOULSEEK_BASE, on, SOULSEEK_BASE "/stop");
	g_assert_false(soulseek_on(fx));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_soulseek_source WHERE stopped_at IS NOT NULL"), ==, 1);
	s->slskd->logged_in = TRUE;
	/* Nor does confirming the account end a stop, or switch anything on. */
	{
		g_autofree gchar *account = account_form(fx, AXIS_TEST_SLSKD_ACCOUNT);

		post_goes(fx, SOULSEEK_BASE "/account", SOULSEEK_BASE "/account", account, SOULSEEK_BASE "/stop");
		g_assert_false(soulseek_on(fx));
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_soulseek_source WHERE stopped_at IS NOT NULL"), ==, 1);
	}
	post_goes(fx, SOULSEEK_BASE "/stop", SOULSEEK_BASE "/stop", NULL,
		SOULSEEK_CARD "?done=soulseek-resumed&at=soulseek#soulseek");
	g_assert_true(soulseek_on(fx));

	/* slskd that does not answer is its client's notice: this one is not
	 * known then, neither told nor ended. */
	{
		static const gchar *const seen[] = { "no_answer", "logged_out", "no_answer" };
		guint i;

		for (i = 0; i < G_N_ELEMENTS(seen); i++) {
			g_autofree gchar *sql = g_strdup_printf("WITH u AS (UPDATE music_soulseek_source SET stopped_at = now(), stop_kind ="
				" 'lost', stop_since = now() - interval '61 minutes', stop_seen = 'no_answer', state_seen = '%s' RETURNING 1)"
				" SELECT count(*) FROM u", seen[i]);

			g_assert_cmpint(query_int(fx, sql), ==, 1);
			axis_test_web_read_attention(fx->web);
			reply = page_of(fx, "/attention", 200);
			if (i == 0)
				assert_lacks(reply.body, "Soulseek is stopped");
			else
				assert_contains(reply.body, "Soulseek is stopped: slskd did not answer from ");
			axis_test_reply_clear(&reply);
		}
	}
	assert_nothing_asked(s);
	soulseek_end(s);
}

/* Who banned the account is listed with their words, and is allowed again only
 * from a page that says what that means. */
static void
test_soulseek_allow_again(Fixture *fx, gconstpointer data)
{
	Soulseek *s = soulseek_begin(fx, TRUE);
	g_autofree gchar *key = g_compute_checksum_for_string(G_CHECKSUM_SHA256, HOSTILE_USER, -1);
	g_autofree gchar *page = g_strdup_printf(SOULSEEK_BASE "/allow?peer=%s", key);
	g_autofree gchar *form = g_strdup_printf("peer=%s", key);
	AxisTestReply reply;

	(void)data;
	soulseek_ready(fx, s);
	g_assert_cmpint(query_int(fx, "WITH u AS (INSERT INTO music_soulseek_peer (username, banned_at, why, words) VALUES"
		" (E'<b onclick=alert(1)>\"''&mock \\u202Epeer', now() - interval '3 days', 'it banned the account',"
		"  '</bdi><script>alert(2)</script>\"''&'), (repeat('w', 100), now(), 'it banned the account', repeat('x', 200))"
		" RETURNING 1) SELECT count(*) FROM u"), ==, 2);
	reply = page_of(fx, SOULSEEK_CARD, 200);
	save_page("soulseek-card-bans.html", reply.body);
	assert_contains(reply.body, "People who banned your account");
	assert_contains(reply.body, "&lt;b onclick=alert(1)&gt;");
	assert_contains(reply.body, "&lt;script&gt;alert(2)&lt;");
	assert_lacks(reply.body, "<b onclick");
	assert_lacks(reply.body, "<script>alert");
	assert_contains(reply.body, page);
	axis_test_reply_clear(&reply);

	reply = page_of(fx, page, 200);
	save_page("soulseek-allow.html", reply.body);
	assert_contains(reply.body, "banned your account on ");
	assert_contains(reply.body, "and may ban it again.");
	assert_contains(reply.body, "&amp;mock peer</bdi><span>&quot;</span><span> again?");
	assert_lacks(reply.body, "\342\200\256");
	assert_lacks(reply.body, "<b onclick");
	assert_lacks(reply.body, "<script>alert");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_soulseek_peer WHERE allowed_at IS NOT NULL"), ==, 0);
	reply = post_as(fx, fx->admin, NULL, SOULSEEK_BASE "/allow", form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_soulseek_peer WHERE allowed_at IS NOT NULL"), ==, 0);

	post_goes(fx, page, SOULSEEK_BASE "/allow", form, SOULSEEK_CARD "?done=soulseek-allowed&at=soulseek#soulseek");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_soulseek_peer WHERE allowed_by = 'root' AND username LIKE '<b%'"),
		==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_soulseek_peer WHERE allowed_at IS NOT NULL"), ==, 1);
	reply = page_of(fx, page, 404);
	axis_test_reply_clear(&reply);
	reply = page_of(fx, SOULSEEK_BASE "/allow?peer=x", 404);
	axis_test_reply_clear(&reply);
	soulseek_end(s);
}

/* Who is no administrator changes nothing of it and sees none of its pages. */
static void
test_soulseek_admins_only(Fixture *fx, gconstpointer data)
{
	Soulseek *s = soulseek_begin(fx, TRUE);
	g_autofree gchar *client = g_strdup_printf("on=yes&account=" AXIS_TEST_SLSKD_ACCOUNT "&client=%" G_GINT64_FORMAT
		"&peer=", s->client_id);
	g_autofree gchar *key = g_compute_checksum_for_string(G_CHECKSUM_SHA256, HOSTILE_USER, -1);
	g_autofree gchar *form = g_strconcat(client, key, NULL);
	static const gchar *const paths[] = { "", "/test", "/account", "/stop", "/allow" };
	guint i;

	(void)data;
	soulseek_ready(fx, s);
	soulseek_lost(fx, s);
	s->slskd->logged_in = TRUE;
	for (i = 0; i < G_N_ELEMENTS(paths); i++) {
		g_autofree gchar *path = g_strconcat(SOULSEEK_BASE, paths[i], NULL);
		AxisTestReply reply = post_as(fx, fx->viewer, "/music", path, form);

		if (reply.status != 403)
			g_error("a viewer's post to %s: %u", path, reply.status);
		axis_test_reply_clear(&reply);
		/* (And an administrator's without the token.) */
		reply = post_as(fx, fx->admin, NULL, path, form);
		if (reply.status != 403)
			g_error("a post without a token to %s: %u", path, reply.status);
		axis_test_reply_clear(&reply);
		if (i < 2)
			continue;
		reply = get_as(fx, fx->viewer, path);
		if (reply.status != 403)
			g_error("a viewer's look at %s: %u", path, reply.status);
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_soulseek_source WHERE stopped_at IS NOT NULL"), ==, 1);
	soulseek_end(s);
}

/* The Search card of an album says how Soulseek's part stands. */
static void
test_soulseek_search_card(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *set;
		const gchar *line;
	} cases[] = {
		{ "state = 'queued', waits = 'schedule_gap'",
		  "Soulseek: waiting for its turn: the schedule asks Soulseek at most once every 12 minutes." },
		{ "state = 'queued', waits = 'schedule_off'",
		  "Soulseek: not asked: only a person&#39;s search asks Soulseek, and the schedule&#39;s switch is off." },
		{ "state = 'queued', waits = 'budget_hour', next_at = '2027-01-02 14:05Z'",
		  "its budget for the hour is used; it can be asked again at 2027-01-02 14:05:00 UTC." },
		{ "state = 'queued', waits = 'budget_day', next_at = '2027-01-03 00:00Z', drop_at = '2027-01-02 20:00Z'",
		  "this search is dropped at 2027-01-02 20:00:00 UTC, so press Search now again after 2027-01-03 00:00:00 UTC." },
		{ "state = 'queued', waits = 'resting', next_at = '2027-01-03 00:00Z'",
		  "Soulseek: not asked: resting until 2027-01-03 00:00:00 UTC after five searches with no answer." },
		{ "state = 'queued', waits = 'logged_out'", "Soulseek: waiting: slskd is not logged in to Soulseek since " },
		{ "state = 'queued', waits = 'stopped'", "Soulseek: not asked: stopped until an administrator switches it on again." },
		{ "state = 'queued', waits = NULL", "Soulseek: waiting for its turn: Axis asks Soulseek for one thing at a time." },
		{ "state = 'open', slskd_id = gen_random_uuid(), posted_at = now()",
		  "Soulseek: asked; the answer comes within about a minute." },
		{ "state = 'read', ended_at = now(), responses = 0, kept_until = now() + interval '1 day'", "Soulseek: nobody answered on " },
		{ "state = 'read', responses = 4", "Soulseek: 0 folders of the album, from 4 people who answered on " },
		{ "state = 'dropped', kept_until = NULL, problem = 'it could not be sent within 6 hours'",
		  "Soulseek: not asked: it could not be sent within 6 hours; press Search now to ask." },
		{ "state = 'unreadable'", "Soulseek: its answer was too large, or could not be read." }
	};
	Soulseek *s = soulseek_begin(fx, TRUE);
	gint64 album = add_copperfen(fx);
	g_autofree gchar *insert = g_strdup_printf("WITH u AS (INSERT INTO music_soulseek_search (album_id, query, cause, person)"
		" VALUES (%" G_GINT64_FORMAT ", 'bo sample copperfen nights', 'manual', true) RETURNING 1) SELECT count(*) FROM u", album);
	AxisTestReply reply = album_page(fx, fx->admin, album);
	guint i;

	(void)data;
	/* Who never set it up reads nothing of it. */
	assert_lacks(reply.body, "id=\"search-soulseek\"");
	axis_test_reply_clear(&reply);
	/* (The job would answer: this is of the words.) */
	if (fx->jobs != NULL) {
		axis_job_queue_stop(fx->jobs, 10000);
		g_assert_true(axis_job_queue_wait_threads(fx->jobs, AXIS_TEST_WAIT_MS));
		g_clear_object(&fx->jobs);
	}
	soulseek_ready(fx, s);
	g_assert_cmpint(query_int(fx, insert), ==, 1);
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *sql = g_strdup_printf("WITH u AS (UPDATE music_soulseek_search SET %s RETURNING 1) SELECT count(*)"
			" FROM u", cases[i].set);

		g_assert_cmpint(query_int(fx, sql), ==, 1);
		reply = album_page(fx, fx->admin, album);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "id=\"search-soulseek\"");
		assert_contains(reply.body, cases[i].line);
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SOULSEEK_KIND "' AND state = 'queued'"), ==,
		0);
	soulseek_end(s);
}

/* Until the album's Soulseek search is in @state. */
static void
soulseek_wait(
	Fixture     *fx,
	const gchar *state
){
	g_autofree gchar *sql = g_strdup_printf("SELECT count(*) FROM music_soulseek_search WHERE state = '%s' AND NOT for_list"
		" AND NOT EXISTS (SELECT 1 FROM job WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "' AND state IN ('queued', 'running'))", state);
	gint64 until = g_get_monotonic_time() + (gint64)AXIS_TEST_WAIT_MS * 1000;

	while (query_int(fx, sql) != 1) {
		if (g_get_monotonic_time() >= until) {
			g_autofree gchar *rows = axis_test_db_query(fx->t->db, "SELECT coalesce((SELECT string_agg(s::text, E'\\n') FROM"
				" music_soulseek_search s), 'none') || E'\\n' || coalesce((SELECT string_agg(m::text, E'\\n') FROM music_search m),"
				" 'none') || E'\\n' || coalesce((SELECT string_agg(j::text, E'\\n') FROM job j WHERE kind LIKE 'music%'), 'none')");

			g_error("the album's search of Soulseek is not %s:\n%s", state, rows);
		}
		g_main_context_iteration(NULL, FALSE);
		g_usleep(20000);
	}
}

/*
 * Search by hand with a stranger's folder: on its way, then in the list with
 * the person, the folder and their claims, each a text and nothing else; the
 * folders left out as counts; and the album's history says what was asked.
 */
static void
test_soulseek_hand_search(Fixture *fx, gconstpointer data)
{
	static const gchar *const songs[] = {
		"Copperfen Nights", "Lantern Weather", "The Saltmere Road", "A Quiet Orchard", "Harbour Clerk", "Tidewater",
		"Low Fen Light", "Example Bay", "Paper Boats", "The Ledger", "Marrowfield", "Last Ferry"
	};
	Soulseek *s = soulseek_begin(fx, TRUE);
	g_autoptr(GString) answers = g_string_new("[{\"username\":\"<b>\\\"'&mock\",\"hasFreeUploadSlot\":false,"
		"\"queueLength\":7,\"uploadSpeed\":250000,\"files\":[");
	g_autofree gchar *manual = NULL;
	g_autofree gchar *look = NULL;
	gint64 album;
	AxisTestReply reply;
	guint i;

	(void)data;
	(void)axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "music", AXIS_MEDIA_MUSIC);
	album = add_copperfen(fx);
	g_assert_cmpint(query_int(fx, "WITH u AS (UPDATE music_album SET root_id = (SELECT id FROM library_root WHERE media_type ="
		" 'music') RETURNING 1) SELECT count(*) FROM u"), ==, 1);
	for (i = 0; i < G_N_ELEMENTS(songs); i++)
		g_string_append_printf(answers, "%s{\"filename\":\"Music\\\\<img src=x>\\\\Bo Sample - Copperfen Nights\\\\%02u - %s.flac\","
			"\"size\":%u,\"length\":%u,\"bitRate\":900}", i > 0 ? "," : "", i + 1, songs[i], (181000 + 1000 * i) * 850 / 8,
			181 + i);
	g_string_append(answers, "]},{\"username\":\"another made-up peer\",\"hasFreeUploadSlot\":true,\"queueLength\":0,"
		"\"uploadSpeed\":1,\"files\":[{\"filename\":\"Other\\\\notes.txt\",\"size\":5}]}]");
	axis_test_slskd_set(&s->slskd->search_answers, answers->str);
	s->slskd->search_responses = 2;
	s->slskd->search_polls = -1;
	soulseek_ready(fx, s);

	manual = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/manual?level=album", album);
	look = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/soulseek", album);
	{
		g_autofree gchar *post = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/manual", album);

		reply = post_as(fx, fx->admin, manual, post, "level=album&item=0");
		g_assert_cmpuint(reply.status, ==, 303);
		axis_test_reply_clear(&reply);
	}
	/* (slskd holds its answer until it is cancelled at its time.) */
	soulseek_wait(fx, "read");
	reply = page_of(fx, manual, 200);
	save_page("soulseek-hand.html", reply.body);
	assert_contains(reply.body, "id=\"soulseek-part\"");
	assert_contains(reply.body, "Soulseek: 1 folder of the album, from 2 people who answered on ");
	assert_contains(reply.body, "&lt;b&gt;");
	assert_contains(reply.body, "&lt;img src=x&gt;");
	/* (The whole name, in a quoted attribute: the one place with a bare "<".) */
	{
		g_auto(GStrv) bold = g_strsplit(reply.body, "<b>", -1);
		g_auto(GStrv) image = g_strsplit(reply.body, "<img src=x", -1);

		g_assert_cmpuint(g_strv_length(bold), ==, 2);
		g_assert_cmpuint(g_strv_length(image), ==, 2);
		g_assert_true(g_str_has_suffix(bold[0], "<bdi title=\""));
		g_assert_true(g_str_has_prefix(bold[1], "&quot;"));
	}
	assert_contains(reply.body, "12 files, about 8");
	assert_contains(reply.body, "The peer says: 900 kbit/s, no slot is free, 7 files wait in its queue, ");
	axis_test_reply_clear(&reply);

	/* The part: what the page does not show yet is fetched once. */
	reply = page_of(fx, look, 200);
	assert_contains(reply.body, "hx-target=\"#manual-results\"");
	assert_lacks(reply.body, "every 5s");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "WITH u AS (UPDATE music_soulseek_search SET for_list = true, refused ="
		" '{\"locked\": 2, \"no_fit\": 1}' RETURNING 1) SELECT count(*) FROM u"), ==, 1);
	reply = page_of(fx, manual, 200);
	assert_contains(reply.body, "every 5s");
	assert_contains(reply.body, "Left out of its answer: 3 folders: 2 locked by the person who shares them; 1 whose songs fit no "
		"release of the album.");
	axis_test_reply_clear(&reply);
	/* (What an address brings goes into the next one as a word of ours only.) */
	{
		g_autofree gchar *strange = g_strdup_printf("%s?seen=%%22zz%%26x", look);

		reply = page_of(fx, strange, 200);
		assert_contains(reply.body, "/soulseek?seen=none");
		assert_lacks(reply.body, "zz");
		axis_test_reply_clear(&reply);
	}

	/* The album's history, and Music's. */
	reply = album_page(fx, fx->admin, album);
	assert_contains(reply.body, "Soulseek was searched for ");
	assert_contains(reply.body, "2 people answered");
	assert_lacks(reply.body, "<b>");
	axis_test_reply_clear(&reply);
	reply = page_of(fx, "/music/history", 200);
	assert_contains(reply.body, "Soulseek was searched for ");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_slskd_count(s->slskd, "POST /api/v0/transfers*"), ==, 0);
	soulseek_end(s);
}

/* The guide's words are the pages' words. */
static void
test_soulseek_guide_words(Fixture *fx, gconstpointer data)
{
	static const gchar *const words[] = {
		"Search Soulseek", "Search Soulseek on the schedule", "Use this account", "Try the connection", "Review the stop",
		"Switch Soulseek on again", "Keep it stopped", "slskd that Axis asks", "Searches in an hour", "Searches in a day",
		"Folders asked for in a day", "Downloads folder, as slskd sees it", "Allow again"
	};
	g_autofree gchar *guide = NULL;
	g_autofree gchar *pages = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *all = NULL;
	g_autoptr(GError) error = NULL;
	guint i;

	(void)data;
	(void)fx;
	g_assert_true(g_file_get_contents("docs/45-get-music-from-soulseek.md", &guide, NULL, &error));
	g_assert_true(g_file_get_contents("src/modules/music/axis-music-web-soulseek.c", &pages, NULL, &error));
	g_assert_true(g_file_get_contents("src/web/axis-web-downloads-clients.c", &form, NULL, &error));
	g_assert_no_error(error);
	all = g_strconcat(pages, form, NULL);
	for (i = 0; i < G_N_ELEMENTS(words); i++) {
		g_autofree gchar *bold = g_strdup_printf("**%s", words[i]);

		/* (The form puts the kind's own label into the field's.) */
		if (strstr(all, g_str_has_prefix(words[i], "Downloads folder") ? "Downloads folder, as %s sees it (%s only)" :
			words[i]) == NULL)
			g_error("no page says '%s'", words[i]);
		if (strstr(guide, bold) == NULL)
			g_error("the guide does not name '%s'", words[i]);
	}
}

/* ── Tritone's review of pull request 290 ───────────────────────── */

typedef struct
{
	Fixture  *fx;
	Soulseek *s;
	gint64    second;
	gint      held;
	const gchar *change;	/* (nullable) instead */
} SoulseekRace;

/* Holds slskd's answers, and chooses another slskd meanwhile, as a second
 * administrator does on the card, or changes this one's address, path or key. */
static gpointer
choose_other(gpointer data)
{
	SoulseekRace *race = data;
	g_autoptr(GError) error = NULL;

	axis_test_slskd_lock(race->s->slskd);
	g_atomic_int_set(&race->held, 1);
	g_usleep(G_USEC_PER_SEC * 7 / 10);
	if (race->change != NULL)
		g_assert_cmpint(query_int(race->fx, race->change), ==, 1);
	else
		g_assert_true(axis_music_soulseek_choose_client(race->fx->music, race->second, &error));
	g_assert_no_error(error);
	axis_test_slskd_unlock(race->s->slskd);
	return NULL;
}

/* Another slskd is chosen while the account of the first is being confirmed: the
 * second's account was never shown to anyone.  @data: a statement that changes
 * the first instead. */
static void
test_soulseek_confirm_other(Fixture *fx, gconstpointer data)
{
	Soulseek *s = soulseek_begin(fx, TRUE);
	g_autofree gchar *folder = g_build_filename(fx->disk, "slskd2", NULL);
	AxisTestSlskd *other;
	AxisDownloadClientSpec spec;
	SoulseekRace race = { fx, s, 0, 0, data };
	g_autofree gchar *form = NULL;
	g_autofree gchar *shown = NULL;
	g_autofree gchar *token = NULL;
	g_autofree gchar *escaped = NULL;
	g_autofree gchar *row = NULL;
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;
	GThread *thread;

	axis_test_storage_mkdir(folder);
	other = axis_test_slskd_new(SOULSEEK_KEY, folder);
	other->logged_in = TRUE;
	memset(&spec, 0, sizeof(spec));
	spec.name = "Another slskd";
	spec.kind = AXIS_DOWNLOAD_SLSKD_NAME;
	spec.address = other->base;
	spec.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
	spec.enabled = TRUE;
	spec.secret = SOULSEEK_KEY;
	spec.downloads_folder = "/app/downloads";
	g_assert_true(axis_downloads_save_client(fx->downloads, 0, &spec, &race.second, &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_soulseek_choose_client(fx->music, s->client_id, &error));
	reply = page_of(fx, SOULSEEK_BASE "/account", 200);
	token = axis_test_web_csrf_token(reply.body);
	axis_test_reply_clear(&reply);
	escaped = g_uri_escape_string(token, NULL, TRUE);
	shown = account_form(fx, AXIS_TEST_SLSKD_ACCOUNT);
	form = g_strdup_printf("_csrf=%s&%s", escaped, shown);
	thread = g_thread_new("choose", choose_other, &race);
	while (!g_atomic_int_get(&race.held))
		g_usleep(1000);
	reply = axis_test_web_request(fx->session, fx->port, "POST", SOULSEEK_BASE "/account", fx->admin, NULL, form);
	g_thread_join(thread);
	row = axis_test_db_query(fx->t->db, "SELECT concat_ws(' ', 'client', client_id, 'confirmed', account_confirmed_client) FROM"
		" music_soulseek_source");
	g_test_message("the page showed the account of client %" G_GINT64_FORMAT "; now %s; answer %u; switched on: %d; calls to the"
		" second slskd: %u", s->client_id, row, reply.status, soulseek_on(fx), other->calls->len);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "changed since this page was drawn, so nothing was confirmed.");
	g_assert_false(soulseek_on(fx));
	axis_test_reply_clear(&reply);
	assert_nothing_asked(s);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_soulseek_source WHERE account_confirmed_at IS NULL"), ==, 1);
	axis_test_slskd_free(other);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_soulseek_source WHERE account_confirmed_client = client_id"), ==, 0);
	soulseek_end(s);
}

/* What is no digest at all. */
static void
test_soulseek_allow_strange(Fixture *fx, gconstpointer data)
{
	static const gchar *const bytes[] = { "%FF", "%00", "%27", "A" };
	Soulseek *s = soulseek_begin(fx, TRUE);
	guint worst = 0;
	guint i;

	(void)data;
	g_log_set_always_fatal(G_LOG_FATAL_MASK);
	soulseek_ready(fx, s);
	for (i = 0; i < G_N_ELEMENTS(bytes); i++) {
		GString *path = g_string_new(SOULSEEK_BASE "/allow?peer=");
		AxisTestReply reply;
		guint k;

		for (k = 0; k < 64; k++)
			g_string_append(path, bytes[i]);
		reply = get_as(fx, fx->admin, path->str);
		g_test_message("64 times %s: %u", bytes[i], reply.status);
		worst = MAX(worst, reply.status);
		axis_test_reply_clear(&reply);
		g_string_free(path, TRUE);
	}
	g_assert_cmpuint(worst, ==, 404);
	soulseek_end(s);
}

/* Limits that are none are refused, and nothing of the form is stored. */
static void
test_soulseek_limits(Fixture *fx, gconstpointer data)
{
	static const gchar *const bad[] = { "hour=0", "hour=-1", "hour=21", "day=201", "fetches=99999999999999999999", "queue=abc",
		"retry=", "hour=1e1", "day=%FF", "hour=%22%3E%3Cb%3E" };
	Soulseek *s = soulseek_begin(fx, TRUE);
	g_autofree gchar *before = NULL;
	g_autofree gchar *now = NULL;
	guint i;

	(void)data;
	soulseek_ready(fx, s);
	before = axis_test_db_query(fx->t->db, "SELECT coalesce(string_agg(key || value::text, ' ' ORDER BY key), '') FROM setting");
	for (i = 0; i < G_N_ELEMENTS(bad); i++) {
		g_autofree gchar *form = g_strdup_printf("schedule=yes&client=%" G_GINT64_FORMAT "&%s", s->client_id, bad[i]);
		AxisTestReply reply = post_as(fx, fx->admin, SOULSEEK_CARD, SOULSEEK_BASE, form);

		g_test_message("%s: %u", bad[i], reply.status);
		if (reply.status != 400)
			g_test_fail();
		assert_lacks(reply.body, "\"><b>");
		axis_test_reply_clear(&reply);
	}
	g_assert_true(soulseek_on(fx));
	now = axis_test_db_query(fx->t->db, "SELECT coalesce(string_agg(key || value::text, ' ' ORDER BY key), '') FROM setting");
	g_assert_cmpstr(before, ==, now);
	assert_nothing_asked(s);
	soulseek_end(s);
}

/* A change of the client by its own form: the address, the base path, the key;
 * an edit that leaves the key field empty is none. */
static void
test_soulseek_client_changed(Fixture *fx, gconstpointer data)
{
	Soulseek *s = soulseek_begin(fx, TRUE);
	g_autofree gchar *page = g_strdup_printf("/downloads/clients/%" G_GINT64_FORMAT, s->client_id);
	g_autofree gchar *address = g_uri_escape_string(s->slskd->base, NULL, TRUE);
	static const gchar *const changed[] = { "secret=", "secret=" SOULSEEK_KEY, "secret=&base_path=%2Felse",
		"secret=another-made-up-key-77" };
	static const gboolean keeps[] = { TRUE, FALSE, FALSE, FALSE };
	guint i;

	(void)data;
	soulseek_ready(fx, s);
	for (i = 0; i < G_N_ELEMENTS(changed); i++) {
		g_autofree gchar *form = g_strdup_printf("name=Made+up+slskd&address=%s&category=&downloads_folder=%%2Fapp%%2Fdownloads"
			"&priority=normal&enabled=yes&%s", address, changed[i]);
		g_autoptr(AxisMusicSoulseek) source = NULL;
		AxisTestReply reply = post_as(fx, fx->admin, page, page, form);

		g_assert_cmpuint(reply.status, ==, 303);
		axis_test_reply_clear(&reply);
		g_assert_true(axis_music_soulseek_get(fx->music, &source, NULL));
		g_test_message("%u: confirmed %d", i, source->confirmed);
		g_assert_cmpint(source->confirmed, ==, keeps[i]);
		g_assert_true(confirm_account(fx->music, NULL));
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM download_client_secret WHERE secret = 'another-made-up-key-77'"), ==, 1);
	soulseek_end(s);
}

/* A folder that was grabbed waits for slskd: what the album's page says. */
static void
test_soulseek_waiting_folder(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *set;
		const gchar *said;
	} cases[] = {
		{ "waits = NULL", "Axis asks Soulseek for one thing at a time." },
		{ "waits = 'gap'", "Axis asks Soulseek for one thing at a time." },
		{ "waits = 'busy', next_at = '2037-01-02 14:05Z'",
		  "slskd is busy with other requests. Axis tries again at 2037-01-02 14:05:00 UTC." },
		{ "waits = 'setup'", "slskd refused its API key or cannot take a download as it is set up; see its row in Download "
		  "clients." },
		{ "waits = 'failing'", "slskd failed the folders before it. Axis tries again at 2037-01-03 00:00:00 UTC." },
		{ "waits = 'quiet'", "Axis waits 10 minutes after slskd&#39;s login came back or a stop was ended." },
		{ "waits = 'logged_out'", "slskd is not logged in to Soulseek." },
		{ "waits = 'no_answer'", "slskd does not answer." },
		{ "waits = 'two_running'", "two other folders are downloading, which is the most at once." },
		{ "waits = 'peer_busy'", "another folder of the same person is downloading." }
	};
	Soulseek *s = soulseek_begin(fx, TRUE);
	gint64 album = add_copperfen(fx);
	g_autofree gchar *sql = g_strdup_printf("WITH g AS (INSERT INTO music_grab (album_id, release_name, protocol, name_key,"
		" manual, grabbed_by) VALUES (%" G_GINT64_FORMAT ", E'<b>\"''&mock:Music\\\\<img src=x>', 'soulseek', 'soulseek:' ||"
		" repeat('a', 64), true, 'root') RETURNING id, album_id), x AS (INSERT INTO music_soulseek_fetch (album_id, grab_id,"
		" username, folder_key, person, state, format, waits, next_at) SELECT album_id, id, '<b>\"''&mock', 'soulseek:' ||"
		" repeat('a', 64), true, 'queued', 'flac', 'busy', now() + interval '15 minutes' FROM g RETURNING 1) SELECT count(*)"
		" FROM x", album);
	g_autofree gchar *remove = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/remove", album);
	g_autoptr(AxisAlbumFacts) facts = NULL;
	AxisTestReply reply;
	guint i;

	(void)data;
	soulseek_ready(fx, s);
	g_assert_cmpint(query_int(fx, sql), ==, 1);
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *set = g_strdup_printf("WITH u AS (UPDATE music_soulseek_fetch SET %s RETURNING 1), s AS (UPDATE"
			" music_soulseek_source SET fetch_failures = 3, fetch_fault = CASE WHEN %u = 4 THEN 'failing' END, fetch_failing_until"
			" = CASE WHEN %u = 4 THEN '2037-01-03 00:00Z'::timestamptz END) SELECT count(*) FROM u", cases[i].set, i, i);
		g_autofree gchar *said = g_strdup_printf("is not downloading yet: %s", cases[i].said);
		g_autofree gchar *name = g_strdup_printf("soulseek-waiting-%u.html", i);
		g_auto(GStrv) card = NULL;

		g_assert_cmpint(query_int(fx, set), ==, 1);
		reply = album_page(fx, fx->admin, album);
		save_page(name, reply.body);
		assert_lacks(reply.body, "<b>");
		assert_lacks(reply.body, "<img src=x");
		card = g_strsplit(reply.body, "id=\"search\"", 2);
		g_assert_cmpuint(g_strv_length(card), ==, 2);
		/* Its state, and its Search card. */
		assert_contains(card[0], "<span class=\"badge badge-note\">Waiting to download</span>");
		assert_contains(card[0], said);
		assert_contains(card[1], said);
		assert_lacks(reply.body, ">Downloading<");
		axis_test_reply_clear(&reply);
	}
	g_assert_true(axis_music_get(fx->music, album, &facts, NULL));
	g_assert_cmpint(axis_album_derive(facts, NULL), ==, AXIS_ALBUM_QUEUED);
	axis_test_browse_album_listed(fx->music, album, AXIS_ALBUM_QUEUED);
	reply = page_of(fx, remove, 200);
	assert_contains(reply.body, "is not downloading yet, and Axis does not ask for it any more.");
	assert_lacks(reply.body, "was sent already");
	axis_test_reply_clear(&reply);
	reply = page_of(fx, "/music?state=queued", 200);
	assert_contains(reply.body, ">Waiting to download<");
	assert_contains(reply.body, "Copperfen Nights");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM download"), ==, 0);

	/* Once slskd is asked for it, and for a release of any other source, it is
	 * downloading. */
	g_assert_cmpint(query_int(fx, "WITH u AS (UPDATE music_soulseek_fetch SET state = 'sending', waits = NULL RETURNING 1)"
		" SELECT count(*) FROM u"), ==, 1);
	g_clear_pointer(&facts, axis_album_facts_free);
	g_assert_true(axis_music_get(fx->music, album, &facts, NULL));
	g_assert_cmpint(axis_album_derive(facts, NULL), ==, AXIS_ALBUM_DOWNLOADING);
	axis_test_browse_album_listed(fx->music, album, AXIS_ALBUM_DOWNLOADING);
	reply = album_page(fx, fx->admin, album);
	assert_lacks(reply.body, "Waiting to download");
	assert_lacks(reply.body, "search-soulseek-folder");
	axis_test_reply_clear(&reply);
	soulseek_end(s);
}

/* The account's page when Search Soulseek is on, and slskd is not logged in. */
static void
test_soulseek_account_while_on(Fixture *fx, gconstpointer data)
{
	Soulseek *s = soulseek_begin(fx, TRUE);
	AxisTestReply reply;

	(void)data;
	soulseek_ready(fx, s);
	s->slskd->logged_in = FALSE;
	reply = page_of(fx, SOULSEEK_BASE "/account", 200);
	g_assert_true(soulseek_on(fx));
	assert_lacks(reply.body, "Search Soulseek stays off");
	assert_contains(reply.body, "Search Soulseek is on, and the account that was confirmed before still counts.");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "WITH u AS (UPDATE music_soulseek_source SET account_confirmed_path = '/elsewhere'"
		" RETURNING 1) SELECT count(*) FROM u"), ==, 1);
	reply = page_of(fx, SOULSEEK_BASE "/account", 200);
	assert_contains(reply.body, "Search Soulseek is on, and nothing is sent to Soulseek until an account is confirmed.");
	axis_test_reply_clear(&reply);
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_SOULSEEK, "false", NULL));
	reply = page_of(fx, SOULSEEK_BASE "/account", 200);
	assert_contains(reply.body, "Search Soulseek stays off, and nothing is sent to Soulseek.");
	axis_test_reply_clear(&reply);
	soulseek_end(s);
}

/* A stranger named as a word of Axis's. */
static void
test_soulseek_named_everyone(Fixture *fx, gconstpointer data)
{
	Soulseek *s = soulseek_begin(fx, TRUE);
	g_autofree gchar *key = g_compute_checksum_for_string(G_CHECKSUM_SHA256, "everyone", -1);
	g_autofree gchar *page = g_strdup_printf(SOULSEEK_BASE "/allow?peer=%s", key);
	g_autofree gchar *sql = g_strdup_printf("WITH u AS (INSERT INTO music_soulseek_use (kind, album_id, person, at, made)"
		" VALUES ('fetch', %" G_GINT64_FORMAT ", true, now() - interval '5 minutes', true) RETURNING id, album_id), x AS"
		" (INSERT INTO music_soulseek_fetch (album_id, use_id, username, folder_key, person, state, format, ended_at) SELECT"
		" album_id, id, 'everyone', 'soulseek:' || repeat('a', 64), true, 'sent', 'flac', now() FROM u RETURNING 1), o AS"
		" (UPDATE music_soulseek_source SET stopped_at = now(), stop_kind = 'bans') SELECT count(*) FROM x",
		add_copperfen(fx));
	AxisTestReply reply;

	(void)data;
	soulseek_ready(fx, s);
	g_assert_cmpint(query_int(fx, "WITH u AS (INSERT INTO music_soulseek_peer (username, banned_at, why, words) VALUES"
		" ('everyone', now(), 'it banned the account', 'bye') RETURNING 1) SELECT count(*) FROM u"), ==, 1);
	reply = page_of(fx, page, 200);
	save_page("soulseek-everyone.html", reply.body);
	assert_lacks(reply.body, ">Allow everyone again?<");
	assert_contains(reply.body, "<span>&quot;</span><bdi>everyone</bdi><span>&quot;</span><span> again?</span>");
	assert_contains(reply.body, ">Allow this person again<");
	assert_lacks(reply.body, "ask everyone for files");
	axis_test_reply_clear(&reply);
	/* And on the stop's page, in the list of who banned the account and of what
	 * Axis did. */
	g_assert_cmpint(query_int(fx, sql), ==, 1);
	reply = page_of(fx, SOULSEEK_BASE "/stop", 200);
	save_page("soulseek-stop-everyone.html", reply.body);
	assert_contains(reply.body, "<span>&quot;</span><bdi>everyone</bdi><span>&quot;</span><span>, on ");
	assert_contains(reply.body, "The songs of a folder asked of &quot;everyone&quot; for Copperfen Nights");
	axis_test_reply_clear(&reply);
	soulseek_end(s);
}

/* Strangers' names and words on the stop's page, the Downloads page and
 * Music's history. */
static void
test_soulseek_strangers(Fixture *fx, gconstpointer data)
{
	Soulseek *s = soulseek_begin(fx, TRUE);
	gint64 album = add_copperfen(fx);
	g_autofree gchar *sql = g_strdup_printf("WITH q AS (INSERT INTO music_soulseek_search (album_id, query, cause, person)"
		" VALUES (%" G_GINT64_FORMAT ", 'made up', 'manual', true) RETURNING id, album_id), f AS (INSERT INTO"
		" music_soulseek_folder (search_id, username, folder, key, files, format, kept_until) SELECT id, '<b>\"''&mock',"
		" E'Music\\\\<img src=x>\\\\<script>alert(3)<script>', 'soulseek:' || repeat('a', 64), '[1]', 'flac', now() FROM q RETURNING id),"
		" u AS (INSERT INTO music_soulseek_use (kind, album_id, person, at, made) SELECT 'fetch', album_id, true, now() -"
		" interval '5 minutes', true FROM q RETURNING id), x AS (INSERT INTO music_soulseek_fetch (album_id, folder_id, use_id,"
		" username, folder_key, person, state, format, ended_at) SELECT q.album_id, f.id, u.id, '<b>\"''&mock', 'soulseek:' ||"
		" repeat('a', 64), true, 'sent', 'flac', now() FROM q, f, u RETURNING 1), p AS (INSERT INTO music_soulseek_peer"
		" (username, banned_at, why, words) SELECT '<b>\"''&mock' || n, now(), 'it banned the account',"
		" '</bdi><script>alert(2)</script>\"''&' FROM generate_series(1, 3) n RETURNING 1), d AS (INSERT INTO download"
		" (client_id, client_name, client_ref, state, source, protocol, module, release_name, title_label, problem) VALUES (%" G_GINT64_FORMAT
		", 'Made up slskd', 'made-up', 'downloading', 'file', 'soulseek', 'music', E'<b>\"''&mock:Music\\\\<img src=x>', 'Copperfen Nights', '<script>alert(4)</script>')"
		" RETURNING 1), o AS (UPDATE music_soulseek_source SET stopped_at = now(), stop_kind = 'bans' RETURNING 1)"
		" SELECT (SELECT count(*) FROM x) + (SELECT count(*) FROM p) + (SELECT count(*) FROM d) + (SELECT count(*) FROM o)", album,
		s->client_id);
	static const gchar *const pages[] = { SOULSEEK_BASE "/stop", SOULSEEK_CARD, "/downloads", "/music/history", "/attention" };
	guint i;

	(void)data;
	soulseek_ready(fx, s);
	g_assert_cmpint(query_int(fx, sql), ==, 6);
	axis_test_web_read_attention(fx->web);
	for (i = 0; i < G_N_ELEMENTS(pages); i++) {
		g_autofree gchar *name = g_strdup_printf("soulseek-strangers-%u.html", i);
		AxisTestReply reply = page_of(fx, pages[i], 200);

		save_page(name, reply.body);
		g_test_message("%s names the peer: %d", pages[i], strstr(reply.body, "&lt;b&gt;") != NULL);
		assert_lacks(reply.body, "><b>");
		assert_lacks(reply.body, "<script>alert");
		assert_lacks(reply.body, "><img src=x");
		axis_test_reply_clear(&reply);
	}
	soulseek_end(s);
}

/* A viewer at the part that refreshes itself, and what it asks of slskd. */
static void
test_soulseek_look(Fixture *fx, gconstpointer data)
{
	Soulseek *s = soulseek_begin(fx, TRUE);
	gint64 album = add_copperfen(fx);
	g_autofree gchar *look = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/soulseek", album);
	g_autofree gchar *jobs = NULL;
	g_autofree gchar *after = NULL;
	AxisTestReply reply;
	guint calls;
	guint i;

	(void)data;
	g_assert_true(axis_music_soulseek_choose_client(fx->music, s->client_id, NULL));
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_SOULSEEK, "true", NULL));
	calls = soulseek_calls(s);
	jobs = axis_test_db_query(fx->t->db, "SELECT count(*) FROM job");
	for (i = 0; i < 20; i++) {
		reply = get_as(fx, i % 2 == 0 ? fx->viewer : fx->admin, look);
		g_assert_cmpuint(reply.status, ==, 200);
		if (i == 0)
			g_test_message("a viewer reads: %s", reply.body);
		axis_test_reply_clear(&reply);
	}
	after = axis_test_db_query(fx->t->db, "SELECT count(*) FROM job");
	g_assert_cmpstr(jobs, ==, after);
	g_assert_cmpuint(soulseek_calls(s), ==, calls);
	reply = get_as(fx, NULL, look);
	g_test_message("nobody: %u", reply.status);
	g_assert_cmpuint(reply.status, !=, 200);
	axis_test_reply_clear(&reply);
	soulseek_end(s);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	AXIS_TEST_ADD_DB_CASE("/music/module/off-by-default", Fixture, NULL, test_off_by_default);
	AXIS_TEST_ADD_DB_CASE("/music/module/switched-off-keeps", Fixture, NULL, test_switched_off_keeps);
	AXIS_TEST_ADD_DB_CASE("/web/music/browse", Fixture, NULL, test_browse);
	AXIS_TEST_ADD_DB_CASE("/web/music/naming-choices", Fixture, NULL, test_naming_choices);
	AXIS_TEST_ADD_DB_CASE("/music/add/from-search", Fixture, NULL, test_add_from_search);
	AXIS_TEST_ADD_DB_CASE("/music/add/twice", Fixture, NULL, test_add_twice);
	AXIS_TEST_ADD_DB_CASE("/music/add/chosen-release", Fixture, NULL, test_chosen_release);
	AXIS_TEST_ADD_DB_CASE("/web/music/choose-release-unmatched", Fixture, NULL, test_choose_unmatched);
	AXIS_TEST_ADD_DB_CASE("/web/music/choose-release-many-unmatched", Fixture, NULL, test_choose_many_unmatched);
	AXIS_TEST_ADD_DB_CASE("/web/music/artist-reviewed-list", Fixture, NULL, test_artist_reviewed_list);
	AXIS_TEST_ADD_DB_CASE("/web/music/artist-ticks", Fixture, NULL, test_artist_ticks);
	AXIS_TEST_ADD_DB_CASE("/music/artist/no-later-albums", Fixture, NULL, test_no_later_albums);
	AXIS_TEST_ADD_DB_CASE("/music/switch/added-whole", Fixture, NULL, test_added_whole);
	AXIS_TEST_ADD_DB_CASE("/music/switch/off", Fixture, NULL, test_switch_off);
	AXIS_TEST_ADD_DB_CASE("/music/state/not-out-yet", Fixture, NULL, test_not_out_yet);
	AXIS_TEST_ADD_DB_CASE("/web/music/attribution", Fixture, NULL, test_attribution);
	AXIS_TEST_ADD_DB_CASE("/web/music/four-media-types", Fixture, NULL, test_four_media_types);
	AXIS_TEST_ADD_DB_CASE("/web/music/checklist-item", Fixture, NULL, test_checklist_item);
	AXIS_TEST_ADD_DB_CASE("/web/music/album-actions", Fixture, NULL, test_album_actions);
	AXIS_TEST_ADD_DB_CASE("/web/music/replace-files", Fixture, WITH_IMPORTS, test_replace_files_page);
	AXIS_TEST_ADD_DB_CASE("/web/music/replace-files-keeps-song-rows", Fixture, WITH_IMPORTS,
		test_replace_files_keeps_song_rows);
	AXIS_TEST_ADD_DB_CASE("/web/music/remove-keeps-files", Fixture, WITH_IMPORTS, test_remove_keeps_files);
	AXIS_TEST_ADD_DB_CASE("/music/notices/refused-none", Fixture, NULL, test_refused_none);
	AXIS_TEST_ADD_DB_CASE("/web/music/remove-and-files", Fixture, WITH_IMPORTS, test_remove_and_files);
	AXIS_TEST_ADD_DB_CASE("/web/music/remove-and-files-stops", Fixture, WITH_IMPORTS, test_remove_and_files_stops);
	AXIS_TEST_ADD_DB_CASE("/web/music/remove-and-files-database-lost", Fixture, WITH_IMPORTS,
		test_remove_and_files_database_lost);
	AXIS_TEST_ADD_DB_CASE("/web/music/remove-and-files-commit-fails", Fixture, WITH_IMPORTS,
		test_remove_and_files_commit_fails);
	AXIS_TEST_ADD_DB_CASE("/web/music/remove-and-files-not-found", Fixture, WITH_IMPORTS,
		test_remove_and_files_not_found);
	AXIS_TEST_ADD_DB_CASE("/web/music/remove-and-files-page", Fixture, WITH_IMPORTS, test_remove_and_files_page);
	AXIS_TEST_ADD_DB_CASE("/web/music/remove-and-files-open", Fixture, WITH_IMPORTS, test_remove_and_files_open);
	AXIS_TEST_ADD_DB_CASE("/web/music/remove-and-files-kept-time", Fixture, WITH_IMPORTS,
		test_remove_and_files_kept_time);
	AXIS_TEST_ADD_DB_CASE("/music/setup/artist-folders-repaired", Fixture, NULL, test_artist_folders_repaired);
	AXIS_TEST_ADD_DB_CASE("/web/music/viewer", Fixture, NULL, test_viewer);
	AXIS_TEST_ADD_DB_CASE("/web/music/unreadable-notice", Fixture, NULL, test_unreadable_notice);
	AXIS_TEST_ADD_DB_CASE("/web/music/missing-songs", Fixture, NULL, test_missing_songs);
	AXIS_TEST_ADD_DB_CASE("/web/music/search-in-library", Fixture, WITH_LIBRARY, test_search_in_library);
	AXIS_TEST_ADD_DB_CASE("/web/music/on-disk", Fixture, NULL, test_on_disk);
	AXIS_TEST_ADD_DB_CASE("/web/music/on-disk-ticks", Fixture, NULL, test_disk_ticks);
	AXIS_TEST_ADD_DB_CASE("/web/music/on-disk-confirm", Fixture, NULL, test_disk_confirm);
	AXIS_TEST_ADD_DB_CASE("/web/music/on-disk-confirm-ticks", Fixture, NULL, test_disk_confirm_ticks);
	AXIS_TEST_ADD_DB_CASE("/web/music/on-disk-confirm-changed", Fixture, NULL, test_disk_confirm_changed);
	AXIS_TEST_ADD_DB_CASE("/web/music/on-disk-confirm-refused", Fixture, NULL, test_disk_confirm_refused);
	AXIS_TEST_ADD_DB_CASE("/web/music/on-disk-many", Fixture, NULL, test_disk_many);
	AXIS_TEST_ADD_DB_CASE("/web/music/on-disk-answer-in-place", Fixture, NULL, test_disk_answer_in_place);
	AXIS_TEST_ADD_DB_CASE("/web/music/on-disk-search-in-place", Fixture, NULL, test_disk_search_in_place);
	AXIS_TEST_ADD_DB_CASE("/web/music/import-folder", Fixture, WITH_LIBRARY, test_import_folder_page);
	AXIS_TEST_ADD_DB_CASE("/web/music/duplicates", Fixture, WITH_IMPORTS, test_duplicates_page);
	AXIS_TEST_ADD_DB_CASE("/web/music/duplicates-database-lost", Fixture, WITH_IMPORTS, test_duplicates_database_lost);
	AXIS_TEST_ADD_DB_CASE("/web/music/duplicates-commit-fails", Fixture, WITH_IMPORTS, test_duplicates_commit_fails);
	AXIS_TEST_ADD_DB_CASE("/web/music/duplicates-commit-fails-twice", Fixture, WITH_IMPORTS,
		test_duplicates_commit_fails_twice);
	AXIS_TEST_ADD_DB_CASE("/web/music/duplicates-kept-time", Fixture, WITH_IMPORTS, test_duplicates_kept_time);
	AXIS_TEST_ADD_DB_CASE("/web/music/duplicates-not-found", Fixture, WITH_IMPORTS, test_duplicates_not_found);
	AXIS_TEST_ADD_DB_CASE("/web/music/duplicates-switch-back", Fixture, WITH_IMPORTS, test_duplicates_switch_back);
	AXIS_TEST_ADD_DB_CASE("/web/music/duplicates-stays-unconfirmed", Fixture, WITH_IMPORTS,
		test_duplicates_stays_unconfirmed);
	AXIS_TEST_ADD_DB_CASE("/web/music/duplicates-file-moved", Fixture, WITH_IMPORTS,
		test_duplicates_file_moved);
	AXIS_TEST_ADD_DB_CASE("/web/music/duplicates-stays-changed", Fixture, WITH_IMPORTS,
		test_duplicates_stays_changed);
	AXIS_TEST_ADD_DB_CASE("/web/music/duplicates-two-presses", Fixture, WITH_IMPORTS,
		test_duplicates_two_presses);
	AXIS_TEST_ADD_DB_CASE("/web/music/duplicates-gone-meanwhile", Fixture, WITH_IMPORTS,
		test_duplicates_gone_meanwhile);
	AXIS_TEST_ADD_DB_CASE("/web/music/duplicates-not-sure", Fixture, WITH_IMPORTS,
		test_duplicates_not_sure);
	AXIS_TEST_ADD_DB_CASE("/web/music/duplicates-stays-off", Fixture, WITH_IMPORTS,
		test_duplicates_stays_off);
	AXIS_TEST_ADD_DB_CASE("/web/music/duplicates-answer-lost", Fixture, WITH_IMPORTS,
		test_duplicates_answer_lost);
	AXIS_TEST_ADD_DB_CASE("/web/music/remove-and-files-changed", Fixture, WITH_IMPORTS,
		test_remove_and_files_changed);
	AXIS_TEST_ADD_DB_CASE("/web/music/remove-and-files-two-presses", Fixture, WITH_IMPORTS,
		test_remove_and_files_two_presses);
	AXIS_TEST_ADD_DB_CASE("/web/music/remove-and-files-gone-meanwhile", Fixture, WITH_IMPORTS,
		test_remove_and_files_gone_meanwhile);
	AXIS_TEST_ADD_DB_CASE("/web/music/remove-and-files-stays-off", Fixture, WITH_IMPORTS,
		test_remove_and_files_stays_off);
	AXIS_TEST_ADD_DB_CASE("/music/add/releases-in-background", Fixture, NULL, test_releases_in_background);
	AXIS_TEST_ADD_DB_CASE("/music/stop/prompt", Fixture, NULL, test_stop_prompt);
	AXIS_TEST_ADD_DB_CASE("/web/music/viewer-title-stored", Fixture, NULL, test_viewer_title_stored);
	AXIS_TEST_ADD_DB_CASE("/music/release/chosen-moved", Fixture, NULL, test_chosen_moved);
	AXIS_TEST_ADD_DB_CASE("/web/music/retry-later", Fixture, NULL, test_retry_later);
	AXIS_TEST_ADD_DB_CASE("/web/music/search-still-asking", Fixture, NULL, test_search_still_asking);
	AXIS_TEST_ADD_DB_CASE("/web/music/search-busy", Fixture, NULL, test_search_busy);
	AXIS_TEST_ADD_DB_CASE("/web/music/search-busy-bound", Fixture, NULL, test_search_busy_bound);
	AXIS_TEST_ADD_DB_CASE("/web/music/search-parts-apart", Fixture, NULL, test_search_parts_apart);
	AXIS_TEST_ADD_DB_CASE("/web/music/search-page-closed", Fixture, NULL, test_search_page_closed);
	AXIS_TEST_ADD_DB_CASE("/web/music/search-pauses-grow", Fixture, NULL, test_search_pauses_grow);
	AXIS_TEST_ADD_DB_CASE("/web/music/search-stored", Fixture, NULL, test_search_stored);
	AXIS_TEST_ADD_DB_CASE("/web/music/search-failed-unseen", Fixture, NULL, test_search_failed_unseen);
	AXIS_TEST_ADD_DB_CASE("/web/music/search-asked-to-wait", Fixture, NULL, test_search_asked_to_wait);
	AXIS_TEST_ADD_DB_CASE("/web/music/search-no-connection", Fixture, NULL, test_search_no_connection);
	AXIS_TEST_ADD_DB_CASE("/web/music/search-stopped", Fixture, NULL, test_search_stopped);
	AXIS_TEST_ADD_DB_CASE("/web/music/artist-still-asking", Fixture, NULL, test_artist_still_asking);
	AXIS_TEST_ADD_DB_CASE("/web/music/artists-settled", Fixture, NULL, test_artists_settled);
	AXIS_TEST_ADD_DB_CASE("/web/music/artist-add-own-only", Fixture, NULL, test_artist_add_own_only);
	AXIS_TEST_ADD_DB_CASE("/web/music/refusals", Fixture, NULL, test_refusals);
	AXIS_TEST_ADD_DB_CASE("/web/music/album-search", Fixture, NULL, test_album_search);
	AXIS_TEST_ADD_DB_CASE("/web/music/header-two-artists", Fixture, NULL, test_header_two_artists);
	AXIS_TEST_ADD_DB_CASE("/web/music/header-search-asks-once", Fixture, NULL, test_header_search_asks_once);
	AXIS_TEST_ADD_DB_CASE("/web/music/header-search-busy", Fixture, NULL, test_header_search_busy);
	AXIS_TEST_ADD_DB_CASE("/web/music/profiles-change", Fixture, NULL, test_profiles_change);
	AXIS_TEST_ADD_DB_CASE("/web/music/remove-with-download", Fixture, NULL, test_remove_with_download);
	AXIS_TEST_ADD_DB_CASE("/web/music/unfound-notice", Fixture, NULL, test_unfound_notice);
	AXIS_TEST_ADD_DB_CASE("/music/notices/held", Fixture, NULL, test_hold);
	AXIS_TEST_ADD_DB_CASE("/web/music/tags", Fixture, NULL, test_tags);
	AXIS_TEST_ADD_DB_CASE("/web/music/fix-tags-switch", Fixture, NULL, test_fix_tags_switch);
	AXIS_TEST_ADD_DB_CASE("/web/music/fix-tags-kept-too-short", Fixture, WITH_IMPORTS, test_fix_tags_kept_too_short);
	AXIS_TEST_ADD_DB_CASE("/web/music/tags-card", Fixture, NULL, test_tags_card);
	AXIS_TEST_ADD_DB_CASE("/web/music/album-names", Fixture, NULL, test_album_names);
	AXIS_TEST_ADD_DB_CASE("/web/music/album-rename", Fixture, NULL, test_album_rename);
	AXIS_TEST_ADD_DB_CASE("/web/music/album-renamed-in-part", Fixture, NULL, test_renamed_in_part);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plans-who", Fixture, NULL, test_tag_plans_who);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plans-confirm", Fixture, NULL, test_tag_plans_confirm);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plans-stop", Fixture, NULL, test_tag_plans_stop);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-preview", Fixture, NULL, test_tag_plan_album);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-many", Fixture, NULL, test_tag_plan_many);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-runs", Fixture, NULL, test_tag_plan_runs);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plans-overlap", Fixture, NULL, test_tag_plans_overlap);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plans-read-only", Fixture, NULL, test_tag_plans_read_only);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-says", Fixture, NULL, test_tag_plan_says);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-found", Fixture, NULL, test_tag_plan_found);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plans-counts", Fixture, NULL, test_tag_plans_counts);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plans-apart", Fixture, NULL, test_tag_plans_apart);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-choices", Fixture, NULL, test_tag_plan_choices);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-outlier", Fixture, NULL, test_tag_plan_outlier);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-groups", Fixture, NULL, test_tag_plan_groups);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-left-out", Fixture, NULL, test_tag_plan_left_out);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-keep-every-album", Fixture, NULL, test_tag_plan_keep_every);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-examples", Fixture, NULL, test_tag_plan_examples);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-batches", Fixture, WITH_IMPORTS, test_tag_plan_batches);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-one-album-first", Fixture, NULL, test_tag_plan_first);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-write", Fixture, WITH_IMPORTS, test_tag_plan_write);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-stale-form", Fixture, NULL, test_tag_plan_stale_form);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-look-right", Fixture, NULL, test_tag_plan_right);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-write-part", Fixture, NULL, test_tag_plan_write_part);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-hundred", Fixture, NULL, test_tag_plan_hundred);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-confirm-counts", Fixture, NULL, test_tag_plan_confirm_counts);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-hundred-slide", Fixture, "slide", test_tag_plan_hundred);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-room", Fixture, WITH_IMPORTS, test_tag_plan_room);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-room-part", Fixture, WITH_IMPORTS, test_tag_plan_room_part);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-run-progress", Fixture, WITH_IMPORTS, test_tag_run_progress);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-undo", Fixture, WITH_IMPORTS, test_tag_undo);
	AXIS_TEST_ADD_DB_CASE("/web/music/tags-undo-values", Fixture, WITH_IMPORTS, test_tags_undo_values);
	AXIS_TEST_ADD_DB_CASE("/web/music/tags-undo-values-run", Fixture, WITH_IMPORTS, test_tags_undo_values_run);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-undo-blocks", Fixture, WITH_IMPORTS, test_tag_undo_blocks);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-run-notices", Fixture, WITH_IMPORTS, test_tag_run_notices);
	AXIS_TEST_ADD_DB_CASE("/web/music/tags-go-on", Fixture, WITH_IMPORTS, test_tags_go_on);
	AXIS_TEST_ADD_DB_CASE("/web/music/tags-go-on-off", Fixture, WITH_IMPORTS, test_tags_go_on_off);
	AXIS_TEST_ADD_DB_CASE("/web/music/tags-go-on-room", Fixture, WITH_IMPORTS, test_tags_go_on_room);
	AXIS_TEST_ADD_DB_CASE("/web/music/tags-go-on-undone", Fixture, WITH_IMPORTS, test_tags_go_on_undone);
	AXIS_TEST_ADD_DB_CASE("/web/music/tags-go-on-notice", Fixture, WITH_IMPORTS, test_tags_go_on_notice);
	AXIS_TEST_ADD_DB_CASE("/web/music/tags-root", Fixture, WITH_IMPORTS, test_tags_root);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-run-kept", Fixture, WITH_IMPORTS, test_tag_run_kept);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-kept-let-go", Fixture, WITH_IMPORTS, test_tag_kept_let_go);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-remove-says", Fixture, WITH_IMPORTS, test_tag_remove_says);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-hostile", Fixture, NULL, test_tag_plan_hostile);
	AXIS_TEST_ADD_DB_CASE("/web/music/tag-plan-navidrome-ids", Fixture, WITH_NAVIDROME, test_tag_plan_navidrome);
	AXIS_TEST_ADD_DB_CASE("/music/follow/all-from-list", Fixture, NULL, test_follow_all_from_list);
	AXIS_TEST_ADD_DB_CASE("/music/follow/only-new", Fixture, NULL, test_follow_only_new);
	AXIS_TEST_ADD_DB_CASE("/music/follow/types", Fixture, NULL, test_follow_types);
	AXIS_TEST_ADD_DB_CASE("/music/follow/removed-not-again", Fixture, NULL, test_follow_removed_not_again);
	AXIS_TEST_ADD_DB_CASE("/music/follow/one-album-two-ids", Fixture, NULL, test_follow_one_album_two_ids);
	AXIS_TEST_ADD_DB_CASE("/music/follow/share-of-budget", Fixture, NULL, test_follow_share_of_budget);
	AXIS_TEST_ADD_DB_CASE("/music/follow/three-failures", Fixture, NULL, test_follow_three_failures);
	AXIS_TEST_ADD_DB_CASE("/music/follow/one-artist-fails", Fixture, NULL, test_follow_one_artist_fails);
	AXIS_TEST_ADD_DB_CASE("/music/follow/left-alone", Fixture, NULL, test_follow_left_alone);
	AXIS_TEST_ADD_DB_CASE("/music/follow/stop-keeps", Fixture, NULL, test_follow_stop_keeps);
	AXIS_TEST_ADD_DB_CASE("/music/follow/stop-removes", Fixture, NULL, test_follow_stop_removes);
	AXIS_TEST_ADD_DB_CASE("/music/follow/stop-removes-refuses", Fixture, NULL, test_follow_stop_removes_refuses);
	AXIS_TEST_ADD_DB_CASE("/music/follow/stop-during-read", Fixture, NULL, test_follow_stop_during_read);
	AXIS_TEST_ADD_DB_CASE("/music/follow/artist-merge", Fixture, NULL, test_follow_artist_merge);
	AXIS_TEST_ADD_DB_CASE("/web/music/follow-viewer", Fixture, NULL, test_follow_viewer);
	AXIS_TEST_ADD_DB_CASE("/web/music/player/play", Fixture, WITH_PLAYER, test_player_play);
	AXIS_TEST_ADD_DB_CASE("/web/music/player/unplayable", Fixture, WITH_PLAYER, test_player_unplayable);
	AXIS_TEST_ADD_DB_CASE("/web/music/player/m3u", Fixture, WITH_PLAYER, test_player_m3u);
	AXIS_TEST_ADD_DB_CASE("/web/music/player/not-admin", Fixture, WITH_PLAYER, test_player_not_admin);
	AXIS_TEST_ADD_DB_CASE("/web/music/soulseek/confirm-other-client", Fixture, NULL, test_soulseek_confirm_other);
	AXIS_TEST_ADD_DB_CASE("/web/music/soulseek/confirm-other-address", Fixture, "WITH u AS (UPDATE download_client SET address ="
		" 'http://127.0.0.1:1' RETURNING 1) SELECT 1", test_soulseek_confirm_other);
	AXIS_TEST_ADD_DB_CASE("/web/music/soulseek/confirm-other-key", Fixture, "WITH u AS (UPDATE download_client_secret SET set_at ="
		" clock_timestamp() RETURNING 1) SELECT 1", test_soulseek_confirm_other);
	AXIS_TEST_ADD_DB_CASE("/web/music/soulseek/allow-strange", Fixture, NULL, test_soulseek_allow_strange);
	AXIS_TEST_ADD_DB_CASE("/web/music/soulseek/limits", Fixture, NULL, test_soulseek_limits);
	AXIS_TEST_ADD_DB_CASE("/web/music/soulseek/client-form-changed", Fixture, NULL, test_soulseek_client_changed);
	AXIS_TEST_ADD_DB_CASE("/web/music/soulseek/waiting-folder", Fixture, NULL, test_soulseek_waiting_folder);
	AXIS_TEST_ADD_DB_CASE("/web/music/soulseek/account-while-on", Fixture, NULL, test_soulseek_account_while_on);
	AXIS_TEST_ADD_DB_CASE("/web/music/soulseek/named-everyone", Fixture, NULL, test_soulseek_named_everyone);
	AXIS_TEST_ADD_DB_CASE("/web/music/soulseek/strangers", Fixture, NULL, test_soulseek_strangers);
	AXIS_TEST_ADD_DB_CASE("/web/music/soulseek/look", Fixture, NULL, test_soulseek_look);
	AXIS_TEST_ADD_DB_CASE("/web/music/soulseek-card", Fixture, NULL, test_soulseek_card);
	AXIS_TEST_ADD_DB_CASE("/web/music/soulseek-account-page", Fixture, NULL, test_soulseek_account_page);
	AXIS_TEST_ADD_DB_CASE("/web/music/soulseek-stop-page", Fixture, NULL, test_soulseek_stop_page);
	AXIS_TEST_ADD_DB_CASE("/web/music/soulseek-one-notice", Fixture, NULL, test_soulseek_one_notice);
	AXIS_TEST_ADD_DB_CASE("/web/music/soulseek-allow-again", Fixture, NULL, test_soulseek_allow_again);
	AXIS_TEST_ADD_DB_CASE("/web/music/soulseek-admins-only", Fixture, NULL, test_soulseek_admins_only);
	AXIS_TEST_ADD_DB_CASE("/web/music/soulseek-search-card", Fixture, NULL, test_soulseek_search_card);
	AXIS_TEST_ADD_DB_CASE("/web/music/soulseek-hand-search", Fixture, NULL, test_soulseek_hand_search);
	AXIS_TEST_ADD_DB_CASE("/web/music/soulseek-guide-words", Fixture, NULL, test_soulseek_guide_words);
	return g_test_run();
}
