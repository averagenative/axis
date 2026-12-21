/*
 * test-web-books.c - the Books pages with the real shell on an ephemeral
 * loopback port, Open Library as a stand-in on loopback, the Movies and TV
 * modules beside, a real database and a real volume
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios: (books) Viewer; (metadata) A book's page, both halves
 * (details and cover from Open Library; details from Hardcover and the
 * cover from Open Library, with a stand-in Hardcover on loopback too);
 * (web-shell) Three media types; A checklist item; (books) A blocked
 * import; (books, stage 2) The volume's top, the two kinds of a Books
 * library folder on its form and its page, and a hand-over not taken on
 * "Needs attention" and the book's page, taken back.  And the module's pages
 * as an administrator uses them: found by ISBN, added, added again,
 * changed and removed, each in the history with its user, and every page
 * free of scripts and inline styles.
 *
 * With AXIS_TEST_BOOKS_PAGES set to a directory, the pages are also saved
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

#include "axis-test-books.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-hardcover.h"
#include "axis-test-jobs.h"
#include "axis-test-library.h"
#include "axis-test-web.h"
#include "core/axis-data-dir.h"
#include "core/axis-module-state.h"
#include "download/axis-download.h"
#include "import/axis-import.h"
#include "indexer/axis-indexer.h"
#include "meta/axis-meta.h"
#include "modules/books/axis-books.h"
#include "modules/books/axis-books-import-folder.h"
#include "modules/movies/axis-movies.h"
#include "modules/tv/axis-tv.h"
#include "probe/axis-probe.h"
#include "quality/axis-quality-store.h"
#include "web/axis-session-store.h"
#include "web/axis-web.h"
#include "web/axis-web-auth.h"
#include "web/axis-web-downloads.h"
#include "web/axis-web-hub.h"
#include "web/axis-web-indexers.h"
#include "web/axis-web-library.h"
#include "web/axis-web-meta.h"
#include "web/axis-web-quality.h"
#include "web/axis-web-ready.h"
#include "web/axis-web-settings.h"
#include "web/axis-web-storage.h"

typedef struct
{
	AxisTestLibrary     *t;
	gchar               *disk;
	gint64               volume_id;
	AxisDataDir         *data;
	AxisSettings        *settings;
	AxisWebSettings     *web_settings;
	AxisTestHardcover   *hc;
	AxisTestOpenLibrary *ol;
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
	AxisWebReady        *ready_ui;
	AxisProbe           *probe;
	AxisImport          *import;
	AxisWebHub          *hub;
	AxisWebStorage      *storage_ui;
	AxisWebLibrary      *library_ui;
	AxisModuleRegistry  *registry;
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
	/* As the daemon: Hardcover first (not signed in until a test signs in),
	 * then Open Library. */
	fx->hc = axis_test_hardcover_new();
	fx->ol = axis_test_openlibrary_new();
	g_assert_true(axis_meta_add_provider(fx->meta, &fx->hc->info, &error));
	g_assert_true(axis_meta_add_provider(fx->meta, &fx->ol->info, &error));
	memset(&meta_tuning, 0, sizeof(meta_tuning));
	meta_tuning.request_timeout_ms = 3000;
	meta_tuning.background_ms = 8000;
	meta_tuning.signin_poll_ms = 20;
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
	fx->ready_ui = axis_web_ready_new(fx->meta, fx->indexers, fx->downloads, fx->t->storage);
	/* The imports (a book's file taken back from an ingest folder), writing
	 * allowed; and the storage pages (a library folder's kind). */
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	fx->probe = axis_probe_new(fx->t->pool, fx->t->storage, NULL);
	fx->import = axis_import_new(fx->t->pool, fx->settings, fx->t->storage, fx->downloads, fx->probe);
	axis_books_set_import(fx->books, fx->import);
	fx->hub = axis_web_hub_new(NULL);
	fx->storage_ui = axis_web_storage_new(fx->t->storage, fx->hub);
	fx->library_ui = axis_web_library_new(fx->t->library, fx->t->storage);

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
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_ready_get_module(), fx->ready_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_storage_get_module(), fx->storage_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_library_get_module(), fx->library_ui, &error));
	g_assert_no_error(error);
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_IMPORT_MODULE_ID, axis_import_get_setting_table(),
		&error));
	g_assert_true(axis_settings_add_modules(fx->settings, fx->registry, &error));
	g_assert_true(axis_settings_load(fx->settings, fx->t->pool, &error));
	g_assert_true(axis_module_state_load(fx->registry, fx->t->pool, &error));
	g_assert_no_error(error);
	axis_web_settings_sync(fx->web_settings);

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
	axis_web_stop(fx->web);
	axis_web_library_stop(fx->library_ui);
	axis_web_storage_stop(fx->storage_ui);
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
	axis_web_hub_free(fx->hub);
	axis_web_library_free(fx->library_ui);
	axis_web_storage_free(fx->storage_ui);
	axis_web_auth_free(fx->auth);
	g_object_unref(fx->server);
	axis_module_registry_free(fx->registry);
	axis_web_ready_free(fx->ready_ui);
	axis_books_unref(fx->books);
	axis_import_unref(fx->import);
	axis_probe_unref(fx->probe);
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
	axis_test_hardcover_free(fx->hc);
	axis_test_openlibrary_free(fx->ol);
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

/* No form of the page posts to Books. */
static void
assert_no_action(const gchar *body)
{
	g_autoptr(GRegex) post = g_regex_new("<form[^>]*action=\"/books[^\"]*\"[^>]*method=\"post\"", 0, 0, NULL);

	g_assert_false(g_regex_match(post, body, 0, NULL));
}

static void
save_page(
	const gchar *name,
	const gchar *body
){
	const gchar *dir = g_getenv("AXIS_TEST_BOOKS_PAGES");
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

static gboolean
cover_kept(gpointer data)
{
	return query_int(data, "SELECT count(*) FROM meta_artwork WHERE source_ref = '/b/id/9000001' AND"
		" sha256 IS NOT NULL AND size = 'poster'") == 1;
}

static void
switch_books(
	Fixture  *fx,
	gboolean  on
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_BOOKS_MODULE_ID, on, &error));
	g_assert_no_error(error);
}

/* The ISBN of the paperback, with hyphens, as a person would type it; the
 * Add page shows the work with an Add button.  Returns the work's id. */
static gint64
find_paperback(Fixture *fx)
{
	AxisTestReply reply = get_as(fx, fx->admin, "/books/add?q=978-0-00-000001-9");
	g_autofree gchar *id = NULL;
	gint64 title;

	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The Saltmere Ledger");
	assert_contains(reply.body, "by Ann Example");
	assert_contains(reply.body, "<form id=\"books-add\" action=\"/books\" method=\"post\">");
	assert_contains(reply.body, "aria-label=\"Add The Saltmere Ledger\"");
	assert_contains(reply.body, "Open Library: Book details and covers from Open Library.");
	/* No library folder for Books: where one is added, as the dashboard's
	 * checklist item links. */
	if (query_int(fx, "SELECT count(*) FROM library_root WHERE media_type = 'books'") == 0) {
		assert_contains(reply.body, "There is no library folder for Books yet. A book can wait without one. Before "
			"Axis searches for books, open </span><a href=\"/storage\">Storage</a><span>, open a disk");
		assert_contains(reply.body, "open a disk, and add a library folder whose &quot;What it holds&quot; is Books.");
	}
	assert_csp_clean(reply.body);
	save_page("add.html", reply.body);
	axis_test_reply_clear(&reply);
	id = axis_test_db_query(fx->t->db, "SELECT id FROM meta_title WHERE provider_id = '" AXIS_TEST_BOOKS_WORK "'");
	g_assert_nonnull(id);
	title = g_ascii_strtoll(id, NULL, 10);
	g_assert_cmpint(title, >, 0);
	return title;
}

/* Added as the Add page's form does it; returns the book's id. */
static gint64
add_as_admin(
	Fixture *fx,
	gint64   title
){
	g_autofree gchar *form = g_strdup_printf("profile=0&root=0&monitored=yes&title=%" G_GINT64_FORMAT, title);
	AxisTestReply reply = post_as(fx, fx->admin, "/books/add", "/books", form);
	const gchar *location;
	gint64 book;

	g_assert_cmpuint(reply.status, ==, 303);
	location = axis_test_reply_header(&reply, "Location");
	g_assert_nonnull(location);
	g_assert_true(g_str_has_prefix(location, "/books/"));
	assert_contains(location, "done=added");
	book = g_ascii_strtoll(location + strlen("/books/"), NULL, 10);
	g_assert_cmpint(book, >, 0);
	axis_test_reply_clear(&reply);
	return book;
}

/* ── Tests ──────────────────────────────────────────────────────── */

/*
 * Spec (books): Viewer.  Someone who is not an administrator sees the books
 * and their states, is offered no action, and a post is refused.  And
 * while the module is off its pages are not there.
 */
static void
test_viewer(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *page = NULL;
	g_autofree gchar *form = NULL;
	gint64 title;
	gint64 book;

	/* Off: no pages, no Books in the menus. */
	reply = get_as(fx, fx->admin, "/books");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/films");
	assert_lacks(reply.body, "href=\"/books\"");
	axis_test_reply_clear(&reply);

	switch_books(fx, TRUE);
	title = find_paperback(fx);
	book = add_as_admin(fx, title);
	page = g_strdup_printf("/books/%" G_GINT64_FORMAT, book);

	reply = get_as(fx, fx->viewer, "/books");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<h1>Books</h1>");
	assert_contains(reply.body, "The Saltmere Ledger");
	assert_contains(reply.body, "Wanted");
	assert_contains(reply.body, "Ann Example");
	assert_lacks(reply.body, "href=\"/books/add\"");
	assert_no_action(reply.body);
	assert_csp_clean(reply.body);
	save_page("books.html", reply.body);
	axis_test_reply_clear(&reply);

	reply = get_as(fx, fx->viewer, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<h1><bdi>The Saltmere Ledger</bdi></h1>");
	assert_contains(reply.body, "by Ann Example");
	assert_contains(reply.body, "Axis has no file of it, and it has no library folder: nothing is searched for it "
		"until it has one.");
	/* This daemon has no indexers or download clients for books: no
	 * search, and no button for one. */
	assert_contains(reply.body, "This Axis does not search for books.");
	assert_lacks(reply.body, "Search now");
	assert_contains(reply.body, "<code>9780000000019</code>");
	/* No library folder: said, with no link a viewer cannot use. */
	assert_contains(reply.body, "<dd>None yet: a book can wait without one, and needs one before Axis searches for it</dd>");
	assert_lacks(reply.body, "</span><a href=\"/storage\">");
	assert_lacks(reply.body, "Add a library folder for Books");
	assert_lacks(reply.body, "/edit\"");
	assert_lacks(reply.body, "/remove\"");
	assert_no_action(reply.body);
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);

	reply = get_as(fx, fx->viewer, "/books/wanted");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The Saltmere Ledger");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/books/history");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The Saltmere Ledger by Ann Example");
	assert_contains(reply.body, "root");
	axis_test_reply_clear(&reply);

	/* The administrators' pages and every post are refused. */
	reply = get_as(fx, fx->viewer, "/books/add?q=saltmere");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/books/details");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	form = g_strdup_printf("title=%" G_GINT64_FORMAT, title);
	reply = post_as(fx, fx->viewer, "/books", "/books", form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *remove = g_strdup_printf("%s/remove", page);

		reply = post_as(fx, fx->viewer, page, remove, "confirm=yes");
		g_assert_cmpuint(reply.status, ==, 403);
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_event"), ==, 1);

	/* Pages of 60: forward and back, and the name filter. */
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_title (kind, title, provider, provider_id) SELECT 'book',"
		" 'Made-up Book ' || lpad(g::text, 2, '0'), 'openlibrary', 'OL' || (9100000 + g) || 'W'"
		" FROM generate_series(1, 61) g");
	axis_test_db_exec(fx->t->db, "INSERT INTO book (title_id, profile_id) SELECT id, (SELECT min(id) FROM"
		" book_profile) FROM meta_title WHERE title LIKE 'Made-up Book %'");
	reply = get_as(fx, fx->viewer, "/books?view=table");
	assert_contains(reply.body, "60 of 62 books on this page");
	assert_contains(reply.body, "page=2");
	assert_contains(reply.body, "Page 1 of 2");
	assert_contains(reply.body, "aria-label=\"Last page\"");
	assert_lacks(reply.body, "aria-label=\"Previous page\"");
	assert_lacks(reply.body, "The Saltmere Ledger");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/books?view=table&page=2");
	assert_contains(reply.body, "2 of 62 books on this page");
	assert_contains(reply.body, "Made-up Book 61");
	assert_contains(reply.body, "The Saltmere Ledger");
	assert_contains(reply.body, "Page 2 of 2");
	assert_contains(reply.body, "pager-current");
	assert_contains(reply.body, "aria-label=\"First page\"");
	assert_lacks(reply.body, "aria-label=\"Next page\"");
	assert_lacks(reply.body, "aria-label=\"Last page\"");
	axis_test_reply_clear(&reply);
	/* A page past the end is empty, and the pager does not link past it. */
	reply = get_as(fx, fx->viewer, "/books?view=table&page=9");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "Made-up Book 61");
	assert_lacks(reply.body, "aria-label=\"Next page\"");
	axis_test_reply_clear(&reply);
	/* The addresses of before pages: an offset that starts a page is that
	 * page; one that does not has the cursor pager. */
	reply = get_as(fx, fx->viewer, "/books?view=table&after=60");
	assert_contains(reply.body, "2 of 62 books on this page");
	assert_contains(reply.body, "Made-up Book 61");
	assert_contains(reply.body, "The Saltmere Ledger");
	assert_contains(reply.body, "Page 2 of 2");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/books?view=table&before=0");
	assert_contains(reply.body, "Made-up Book 01");
	assert_lacks(reply.body, "Made-up Book 61");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/books?view=table&after=30");
	assert_contains(reply.body, "Made-up Book 31");
	assert_lacks(reply.body, "Page 1 of");
	assert_lacks(reply.body, "aria-label=\"Last page\"");
	assert_contains(reply.body, "aria-label=\"Previous page\"");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/books?q=saltmere");
	assert_contains(reply.body, "The Saltmere Ledger");
	assert_lacks(reply.body, "Made-up Book");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/books?q=ann%20example");
	assert_contains(reply.body, "The Saltmere Ledger");
	assert_lacks(reply.body, "Made-up Book");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "DELETE FROM book WHERE title_id IN (SELECT id FROM meta_title WHERE title LIKE"
		" 'Made-up Book %')");

	/* Switched off: the pages go, the book stays. */
	switch_books(fx, FALSE);
	reply = get_as(fx, fx->viewer, page);
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 1);
}

/*
 * Spec (metadata): A book's page.  The page names the provider of its
 * details and cover: Open Library for both, and then Hardcover for the
 * details with Open Library's cover.  And an administrator's way through:
 * added, refused a second time with the way to the book, found again as In
 * Books, changed and removed, each in the history.
 */
static void
test_attribution(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *page = NULL;
	g_autofree gchar *added = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *edit = NULL;
	g_autofree gchar *remove = NULL;
	g_autofree gchar *profile = NULL;
	g_autofree gchar *hardcover = NULL;
	gint64 title;
	gint64 book;

	switch_books(fx, TRUE);
	title = find_paperback(fx);
	book = add_as_admin(fx, title);
	page = g_strdup_printf("/books/%" G_GINT64_FORMAT, book);
	added = g_strdup_printf("%s?done=added", page);

	reply = get_as(fx, fx->admin, added);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Added to Books.");
	assert_contains(reply.body, "Open Library: Book details and covers from Open Library.");
	assert_contains(reply.body, "href=\"https://openlibrary.org\"");
	assert_contains(reply.body, "March 2019");
	assert_contains(reply.body, "Ebook, EPUB first");
	assert_contains(reply.body, "None yet: a book can wait without one");
	/* No library folder for Books: the fact and the Settings card's help
	 * line link where one is added, as the dashboard's checklist item does. */
	assert_contains(reply.body, "<dd><span><span>None yet: a book can wait without one, and needs one before Axis "
		"searches for it. </span><a href=\"/storage\">Add a library folder for Books</a><span>: open a disk under Storage");
	assert_contains(reply.body, "Before Axis searches for books, open </span><a href=\"/storage\">Storage</a>");
	/* The editions, the audio one among them; the paperback by its ISBN. */
	assert_contains(reply.body, "Le Registre de Saltmere");
	assert_contains(reply.body, "<code>9780000000019</code>");
	assert_contains(reply.body, ">Open Library</a>");
	assert_contains(reply.body, "href=\"https://openlibrary.org/works/OL9000001W\"");
	/* The cover, fetched once the page shows it and served from Axis's own
	 * copy. */
	assert_contains(reply.body, "hx-get=\"/search/poster?provider=openlibrary&amp;ref=%2Fb%2Fid%2F9000001&amp;");
	{
		const gchar *start = strstr(reply.body, "hx-get=\"/search/poster?");
		const gchar *end = start != NULL ? strchr(start + 8, '"') : NULL;
		g_autofree gchar *escaped = end != NULL ? g_strndup(start + 8, (gsize)(end - start - 8)) : NULL;
		g_autoptr(GString) href = g_string_new(escaped);
		AxisTestReply poster;

		g_assert_nonnull(escaped);
		g_string_replace(href, "&amp;", "&", 0);
		poster = get_as(fx, fx->admin, href->str);
		g_assert_cmpuint(poster.status, ==, 200);
		axis_test_reply_clear(&poster);
		g_assert_true(axis_test_pump_until(cover_kept, fx, AXIS_TEST_WAIT_MS));
		g_string_replace(href, "try=0", "try=1", 0);
		poster = get_as(fx, fx->admin, href->str);
		g_assert_cmpuint(poster.status, ==, 200);
		assert_contains(poster.body, "src=\"/art/");
		axis_test_reply_clear(&poster);
		g_assert_cmpuint(axis_test_plex_count(fx->ol->images, "/b/id/9000001-M.jpg"), ==, 1);
	}
	assert_csp_clean(reply.body);
	save_page("book.html", reply.body);
	axis_test_reply_clear(&reply);

	/* Twice: refused, with the way to the book. */
	form = g_strdup_printf("title=%" G_GINT64_FORMAT, title);
	reply = post_as(fx, fx->admin, "/books/add", "/books", form);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Axis manages that book already.");
	{
		g_autofree gchar *link = g_strdup_printf("href=\"%s\"", page);

		assert_contains(reply.body, link);
	}
	axis_test_reply_clear(&reply);
	/* Found again: In Books, not a second Add. */
	reply = get_as(fx, fx->admin, "/books/add?q=saltmere");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "In Books: open it");
	assert_lacks(reply.body, "aria-label=\"Add The Saltmere Ledger\"");
	axis_test_reply_clear(&reply);

	/* Changed: not monitored, then the state says so. */
	profile = axis_test_db_query(fx->t->db, "SELECT id FROM book_profile WHERE name = 'Ebook, any format'");
	edit = g_strdup_printf("%s/edit", page);
	g_free(form);
	form = g_strdup_printf("profile=%s&root=0", profile);
	reply = post_as(fx, fx->admin, page, edit, form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "Not monitored");
	assert_contains(reply.body, "Ebook, any format");
	assert_contains(reply.body, "Not monitored any more");
	axis_test_reply_clear(&reply);

	/* Removed: unticked, refused; ticked, gone, its history kept. */
	remove = g_strdup_printf("%s/remove", page);
	reply = post_as(fx, fx->admin, page, remove, NULL);
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, page, remove, "confirm=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 0);
	reply = get_as(fx, fx->admin, "/books/history");
	assert_contains(reply.body, "Removed");
	assert_contains(reply.body, "The Saltmere Ledger by Ann Example");
	save_page("history.html", reply.body);
	axis_test_reply_clear(&reply);

	/* Book details: not signed in to Hardcover, which was never asked;
	 * Open Library is used. */
	reply = get_as(fx, fx->admin, "/books/details");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Axis is not signed in to Hardcover.");
	assert_contains(reply.body, "Open Library gives the details and covers of books.");
	assert_contains(reply.body, "action=\"/books/details/sign-in\"");
	assert_contains(reply.body, "No contact address is set");
	assert_contains(reply.body, "href=\"/admin/settings#module-books\"");
	assert_csp_clean(reply.body);
	save_page("details.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/books/profiles");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "EPUB, AZW3, MOBI");
	assert_contains(reply.body, "Ebook, any format");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->hc->api), ==, 0);

	/* The Hardcover half, on a catalogue that has not met the book: signed
	 * in, Hardcover gives the work of the paperback's ISBN, and the add asks
	 * Open Library for one of its ISBNs, whose work (the same, found twice)
	 * brings its cover.  The page names both. */
	axis_test_db_exec(fx->t->db, "DELETE FROM meta_search");
	axis_test_db_exec(fx->t->db, "DELETE FROM meta_artwork");
	axis_test_db_exec(fx->t->db, "DELETE FROM meta_title WHERE kind = 'book'");
	axis_test_hardcover_sign_in(fx->hc, fx->meta);
	reply = get_as(fx, fx->admin, "/books/add?q=978-0-00-000001-9");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The Saltmere Ledger");
	assert_contains(reply.body, "Hardcover: Book details and covers from Hardcover.");
	axis_test_reply_clear(&reply);
	g_free(form);
	hardcover = axis_test_db_query(fx->t->db, "SELECT id FROM meta_title WHERE provider = 'hardcover' AND"
		" provider_id = '9100001'");
	g_assert_nonnull(hardcover);
	form = g_strdup_printf("profile=0&root=0&monitored=yes&title=%s", hardcover);
	reply = post_as(fx, fx->admin, "/books/add", "/books", form);
	g_assert_cmpuint(reply.status, ==, 303);
	g_free(page);
	page = g_strndup(axis_test_reply_header(&reply, "Location"),
		strcspn(axis_test_reply_header(&reply, "Location"), "?"));
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_title WHERE kind = 'book'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_title WHERE provider = 'hardcover' AND poster_provider ="
		" 'openlibrary' AND poster_ref = '/b/id/9000001'"), ==, 1);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Hardcover: Book details and covers from Hardcover.");
	assert_contains(reply.body, "href=\"https://hardcover.app\"");
	assert_contains(reply.body, "Open Library: Book details and covers from Open Library.");
	assert_contains(reply.body, "href=\"https://openlibrary.org\"");
	assert_contains(reply.body, "Saltmere Cycle, book 1");
	assert_contains(reply.body, "From Hardcover, fetched");
	assert_contains(reply.body, "hx-get=\"/search/poster?provider=openlibrary&amp;ref=%2Fb%2Fid%2F9000001&amp;");
	assert_csp_clean(reply.body);
	save_page("book-hardcover.html", reply.body);
	axis_test_reply_clear(&reply);
}

/*
 * Spec (web-shell): Three media types.  With Movies, TV and Books on and a
 * book's page open, Media's second row reads Movies, TV, Books with Books
 * marked, and the third row lists Books' pages.  The header search has a
 * Books tab.
 */
static void
test_three_media_types(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *page = NULL;
	gint64 book;

	switch_books(fx, TRUE);
	book = add_as_admin(fx, find_paperback(fx));
	page = g_strdup_printf("/books/%" G_GINT64_FORMAT, book);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	{
		const gchar *types = strstr(reply.body, "aria-label=\"Media sections\"");
		const gchar *pages = strstr(reply.body, "aria-label=\"Books pages\"");
		const gchar *movies = types != NULL ? strstr(types, ">Movies</a>") : NULL;
		const gchar *tv = types != NULL ? strstr(types, ">TV</a>") : NULL;
		const gchar *books = types != NULL ? strstr(types, ">Books</a>") : NULL;
		g_autoptr(GRegex) marked = g_regex_new("aria-current=\"[a-z]+\"[^>]*>Books</a>", 0, 0, NULL);

		g_assert_nonnull(types);
		g_assert_nonnull(pages);
		g_assert_nonnull(movies);
		g_assert_nonnull(tv);
		g_assert_nonnull(books);
		g_assert_true(movies < tv && tv < books && books < pages);
		g_assert_true(g_regex_match(marked, types, 0, NULL));
		assert_contains(pages, "href=\"/books\"");
		assert_contains(pages, "href=\"/books/wanted\"");
		assert_contains(pages, "href=\"/books/history\"");
		assert_contains(pages, "href=\"/books/profiles\"");
	}
	save_page("book-nav.html", reply.body);
	axis_test_reply_clear(&reply);

	/* System, Sources: Book details beside Movie and TV details. */
	reply = get_as(fx, fx->admin, "/books/details");
	assert_contains(reply.body, "href=\"/metadata\"");
	assert_contains(reply.body, ">Book details</a>");
	axis_test_reply_clear(&reply);

	/* The header search: a Books tab while the module is on. */
	reply = get_as(fx, fx->admin, "/search?q=saltmere&kind=book");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<option selected=\"selected\" value=\"book\">Books</option>");
	assert_contains(reply.body, "<h1>Search movies, TV and books</h1>");
	assert_contains(reply.body, "The Saltmere Ledger");
	assert_contains(reply.body, "In Books: open it");
	assert_csp_clean(reply.body);
	save_page("search.html", reply.body);
	axis_test_reply_clear(&reply);
	switch_books(fx, FALSE);
	reply = get_as(fx, fx->admin, "/search?q=saltmere&kind=book");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "<option value=\"book\"");
	assert_lacks(reply.body, "The Saltmere Ledger");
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
 * Spec (web-shell): A checklist item.  With a book added and no library
 * folder for Books, the card asks for one; with one, it does not; with the
 * module off, books are not mentioned.
 */
static void
test_checklist_item(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *card = NULL;
	AxisTestReply board;

	card = setup_card(fx);
	g_assert_nonnull(card);
	assert_lacks(card, "A library folder for Books");
	assert_lacks(card, "books");
	g_clear_pointer(&card, g_free);

	switch_books(fx, TRUE);
	(void)add_as_admin(fx, find_paperback(fx));
	card = setup_card(fx);
	g_assert_nonnull(card);
	assert_contains(card, "<h2>Still needed before Axis can download</h2>");
	assert_contains(card, "Before movies, series and books can be found and downloaded");
	assert_contains(card, "A library folder for Books");
	assert_contains(card, "No library folder for books is set up, so a book has nowhere to go.");
	g_clear_pointer(&card, g_free);

	/* The dashboard counts the book. */
	board = get_as(fx, fx->admin, "/");
	assert_contains(board.body, "href=\"/books?state=wanted\"");
	axis_test_reply_clear(&board);

	(void)axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "books", AXIS_MEDIA_BOOKS);
	card = setup_card(fx);
	g_assert_nonnull(card);
	assert_contains(card, "takes new books.");

	/* A folder now exists and the book has none (it took the only folder
	 * when it was added; the person took it away again): its page says
	 * where to choose it, and sends nobody to Storage. */
	axis_test_db_exec(fx->t->db, "UPDATE book SET root_id = NULL");
	{
		g_autofree gchar *id = axis_test_db_query(fx->t->db, "SELECT max(id) FROM book");
		g_autofree gchar *page = g_strdup_printf("/books/%s", id);

		board = get_as(fx, fx->admin, page);
		g_assert_cmpuint(board.status, ==, 200);
		assert_contains(board.body, "needs one before Axis searches for it. </span><a href=\"#settings\">Choose one under "
			"Settings</a>");
		assert_lacks(board.body, "There is no library folder for Books yet.");
		assert_lacks(board.body, ">Add a library folder for Books</a>");
		axis_test_reply_clear(&board);
	}
}

/*
 * Spec (books): A blocked import.  "Needs attention" has a notice that
 * names the book and links to the book's page, not to the Books list; the
 * book's page says why and links to the import.  Dismissed, the notice
 * ends.
 */
static void
test_notice_blocked_import(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *href = NULL;
	g_autofree gchar *import = NULL;
	g_autofree gchar *import_href = NULL;
	g_autofree gchar *sql = NULL;
	AxisTestReply reply;
	gint64 book;

	switch_books(fx, TRUE);
	book = add_as_admin(fx, find_paperback(fx));
	href = g_strdup_printf("/books/%" G_GINT64_FORMAT, book);
	/* Nothing blocked: no notice of the book. */
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "The Saltmere Ledger");
	axis_test_reply_clear(&reply);

	sql = g_strdup_printf("INSERT INTO import (module, owner_id, title_id, title_label, source_path, state, reason,"
		" reason_text, release_name) SELECT 'books', b.id, b.title_id, 'The Saltmere Ledger', 'downloads/made-up',"
		" 'blocked', 'book_other', 'The file says it is \"Copper Lanterns\" by Bo Sample, and the book is \"The"
		" Saltmere Ledger\" by Ann Example.', 'Ann Example - The Saltmere Ledger (2021) (epub)'"
		" FROM book b WHERE b.id = %" G_GINT64_FORMAT " RETURNING id", book);
	import = axis_test_db_query(fx->t->db, sql);
	g_assert_nonnull(import);
	import_href = g_strdup_printf("/imports/%s", import);

	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The book </span><bdi>The Saltmere Ledger by Ann Example</bdi><span>: the import of Ann "
		"Example - The Saltmere Ledger (2021) (epub) is blocked. The file says it is &quot;Copper Lanterns&quot; by Bo "
		"Sample");
	{
		g_autofree gchar *link = g_strdup_printf("href=\"%s\"", href);

		assert_contains(reply.body, link);
	}
	assert_contains(reply.body, "Open the book");
	assert_lacks(reply.body, "href=\"/books\">Open");
	assert_lacks(reply.body, "href=\"/imports\">Open");
	assert_csp_clean(reply.body);
	save_page("notice-blocked-import.html", reply.body);
	axis_test_reply_clear(&reply);

	/* The book's page: why, and the import's link. */
	reply = get_as(fx, fx->admin, href);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<dt>Import</dt><dd><span><span>Blocked: The file says it is &quot;Copper "
		"Lanterns&quot; by Bo Sample");
	{
		g_autofree gchar *link = g_strdup_printf("href=\"%s\"", import_href);

		assert_contains(reply.body, link);
	}
	assert_contains(reply.body, "Open the import");
	assert_csp_clean(reply.body);
	save_page("book-blocked-import.html", reply.body);
	axis_test_reply_clear(&reply);

	/* Dismissed: the notice ends. */
	g_clear_pointer(&sql, g_free);
	sql = g_strdup_printf("UPDATE import SET state = 'dismissed', finished_at = now() WHERE id = %s", import);
	axis_test_db_exec(fx->t->db, sql);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_lacks(reply.body, "<bdi>The Saltmere Ledger by Ann Example</bdi>");
	axis_test_reply_clear(&reply);

	/* Twenty searches without an acceptable release: the same notice of the
	 * book, with the reason. */
	g_clear_pointer(&sql, g_free);
	sql = g_strdup_printf("UPDATE book SET attention = 'Searched 20 times without an acceptable release.' WHERE id = %"
		G_GINT64_FORMAT, book);
	axis_test_db_exec(fx->t->db, sql);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "The book </span><bdi>The Saltmere Ledger by Ann Example</bdi><span> needs attention: "
		"Searched 20 times without an acceptable release.");
	{
		g_autofree gchar *link = g_strdup_printf("href=\"%s\"", href);

		assert_contains(reply.body, link);
	}
	axis_test_reply_clear(&reply);
}

/* ── The hand-over to an ingest folder (stage 2) ────────────────── */

/* The guide's address, without its extension: a page a test names counts as
 * read by the tests (tests/check-documents-only.sh), and this one is only
 * linked to. */
#define HANDOVER_GUIDE "https://github.com/averagenative/axis/blob/main/docs/30-hand-books-to-calibre-web-automated"

/*
 * Spec (books): The volume's top; and the form of a Books library folder
 * (task 4.6).  The form that adds a library folder says plainly which of two
 * kinds a Books folder is and what follows from each, with the guide; the
 * top of a disk is refused as an ingest folder, when it is added and when
 * its kind is changed on its page; a folder's kind is shown on its page,
 * where an administrator changes it, and an ingest folder is not scanned.
 */
static void
test_handover_volume_top(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *form = NULL;
	g_autofree gchar *inbox = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *action = NULL;
	g_autofree gchar *top_action = NULL;
	g_autofree gchar *films_action = NULL;
	g_autofree gchar *disk2 = NULL;
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;
	gint64 root;
	gint64 films;
	gint64 volume2;
	gint64 top = 0;

	/* The kinds, and what follows from each (the import folder's words
	 * are checked with the import folder's cases). */
	reply = get_as(fx, fx->admin, "/storage/roots");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<legend>Kind of folder (Books only)</legend>");
	assert_contains(reply.body, "A library folder for Books is one of four kinds. A folder that holds anything else "
		"is always one Axis keeps.");
	assert_contains(reply.body, "<input id=\"roots-mode-keep\" checked=\"checked\" type=\"radio\" name=\"mode\" "
		"value=\"keep\" />");
	assert_contains(reply.body, "<label for=\"roots-mode-keep\">A folder Axis keeps itself</label>");
	assert_contains(reply.body, "Axis files each book in it as Author/Title/Title - Author.ext and keeps the file "
		"there. A book&#39;s page shows where its file is.");
	assert_contains(reply.body, "<label for=\"roots-mode-handover\">An ingest folder that a library application watches "
		"(such as Calibre-Web-Automated)</label>");
	assert_contains(reply.body, "Axis puts each checked book at the top of it in one step, and the library application "
		"takes it and removes it from there. Axis keeps no copy, so the book is read through that application, not "
		"through Axis: a book&#39;s page says Handed over. The folder must be a folder inside the disk, not the "
		"disk&#39;s top; Axis does not scan it, and the application&#39;s user must be able to delete files in it.");
	assert_contains(reply.body, "href=\"" HANDOVER_GUIDE);
	assert_contains(reply.body, ">Hand books to Calibre-Web-Automated</a>");
	/* (Stage 3: the fourth kind, and where an ingest folder names its
	 * Calibre library.) */
	assert_contains(reply.body, "When the application keeps a Calibre library that Axis reads, name it for this "
		"folder on the Calibre library page under Books.");
	assert_contains(reply.body, "<label for=\"roots-mode-calibre\">A Calibre library that Axis only reads</label>");
	assert_contains(reply.body, "Axis never opens metadata.db, and never writes, moves, renames or deletes anything in "
		"it, so you can add its disk read-only.");
	/* (Where Axis's marker goes, and that the kind stays.) */
	assert_contains(reply.body, "On a disk that Axis can write to, Axis writes one small file, its marker .axis-volume, "
		"at the top of the disk: inside the library when the library is the whole disk.");
	assert_contains(reply.body, "A folder that holds metadata.db at its top can only be a Calibre library, and a "
		"Calibre library stays one: to use its folder as another kind, remove it and add it again.");
	assert_csp_clean(reply.body);
	save_page("roots-add.html", reply.body);
	axis_test_reply_clear(&reply);

	/* The disk's top as an ingest folder: refused. */
	form = g_strdup_printf("volume=%" G_GINT64_FORMAT "&path=&type=books&mode=handover&name=Inbox", fx->volume_id);
	reply = post_as(fx, fx->admin, "/storage/roots", "/storage/roots", form);
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "The ingest folder must be a folder inside the disk, not the top of the disk");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_root WHERE media_type = 'books'"), ==, 0);

	/* A folder inside the disk: added as an ingest folder. */
	inbox = g_build_filename(fx->disk, "inbox", NULL);
	g_assert_cmpint(g_mkdir(inbox, 0755), ==, 0);
	g_free(form);
	form = g_strdup_printf("volume=%" G_GINT64_FORMAT "&path=inbox&type=books&mode=handover&name=Reader+inbox",
		fx->volume_id);
	reply = post_as(fx, fx->admin, "/storage/roots", "/storage/roots", form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	root = query_int(fx, "SELECT id FROM library_root WHERE media_type = 'books' AND mode = 'handover'"
		" AND rel_path = 'inbox' AND name = 'Reader inbox'");
	g_assert_cmpint(root, >, 0);
	/* (The kind of a folder of films is always one Axis keeps.) */
	g_free(form);
	form = g_strdup_printf("volume=%" G_GINT64_FORMAT "&path=shorts&type=movies&mode=handover", fx->volume_id);
	{
		g_autofree gchar *shorts = g_build_filename(fx->disk, "shorts", NULL);

		g_assert_cmpint(g_mkdir(shorts, 0755), ==, 0);
	}
	reply = post_as(fx, fx->admin, "/storage/roots", "/storage/roots", form);
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "Only a library folder for Books can be an ingest folder. Choose Books in What it "
		"holds, or choose A folder Axis keeps itself.");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_root WHERE rel_path = 'shorts'"), ==, 0);
	/* With the kind left as it is, the same folder is added as every one was. */
	g_free(form);
	form = g_strdup_printf("volume=%" G_GINT64_FORMAT "&path=shorts&type=movies&mode=keep", fx->volume_id);
	reply = post_as(fx, fx->admin, "/storage/roots", "/storage/roots", form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_root WHERE rel_path = 'shorts' AND mode = 'keep'"), ==,
		1);

	reply = get_as(fx, fx->admin, "/storage/roots");
	assert_contains(reply.body, "data-label=\"Holds\">Books, an ingest folder</td>");
	axis_test_reply_clear(&reply);

	/* Its page: the kind, the form that changes it, and no scan. */
	page = g_strdup_printf("/storage/roots/%" G_GINT64_FORMAT, root);
	action = g_strdup_printf("%s/kind", page);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<dt>Kind</dt><dd>An ingest folder that a library application watches</dd>");
	assert_contains(reply.body, "<dt>Scanned</dt><dd>Never: another program takes what is in an ingest folder</dd>");
	assert_contains(reply.body, "This is an ingest folder: Axis hands each book it imports to the library application "
		"that watches it, and keeps no copy. Axis does not scan it.");
	assert_contains(reply.body, "<input id=\"root-mode-handover\" checked=\"checked\" type=\"radio\" name=\"mode\" "
		"value=\"handover\" />");
	assert_contains(reply.body, "href=\"" HANDOVER_GUIDE);
	assert_contains(reply.body, "Save the kind of folder");
	assert_lacks(reply.body, "Scan this library folder now");
	assert_lacks(reply.body, "Recent scans");
	assert_csp_clean(reply.body);
	save_page("root-ingest.html", reply.body);
	axis_test_reply_clear(&reply);
	/* A scan asked for anyway: refused. */
	{
		g_autofree gchar *scan = g_strdup_printf("%s/scan", page);

		reply = post_as(fx, fx->admin, page, scan, NULL);
		g_assert_cmpuint(reply.status, ==, 409);
		assert_contains(reply.body, "is an ingest folder, which Axis does not scan");
		axis_test_reply_clear(&reply);
	}

	/* Someone who is not an administrator sees the kind, not the form. */
	reply = get_as(fx, fx->viewer, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<dt>Kind</dt><dd>An ingest folder that a library application watches</dd>");
	assert_lacks(reply.body, "Save the kind of folder");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, page, action, "mode=keep");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);

	/* Back to a folder Axis keeps, on its page. */
	reply = post_as(fx, fx->admin, page, action, "mode=keep");
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=kind-saved");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "<dt>Kind</dt><dd>A folder Axis keeps itself</dd>");
	assert_contains(reply.body, "Scan this library folder now");
	axis_test_reply_clear(&reply);

	/* A folder of films has no kind to choose; it cannot be made one. */
	films = query_int(fx, "SELECT id FROM library_root WHERE rel_path = 'films'");
	films_action = g_strdup_printf("/storage/roots/%" G_GINT64_FORMAT "/kind", films);
	g_free(page);
	page = g_strdup_printf("/storage/roots/%" G_GINT64_FORMAT, films);
	reply = get_as(fx, fx->admin, page);
	assert_lacks(reply.body, "<dt>Kind</dt>");
	assert_lacks(reply.body, "Save the kind of folder");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, page, films_action, "mode=handover");
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "Only a library folder for Books can be an ingest folder.");
	axis_test_reply_clear(&reply);

	/* The top of another disk, a Books folder Axis keeps: its kind cannot be
	 * changed to an ingest folder. */
	disk2 = axis_test_library_disk(fx->t, "disk2");
	volume2 = axis_test_library_add_volume_beside(fx->t, disk2, "Disk two");
	g_assert_true(axis_storage_add_root(fx->t->storage, volume2, "", AXIS_MEDIA_BOOKS, "All books", &top, &error));
	g_assert_no_error(error);
	g_free(page);
	page = g_strdup_printf("/storage/roots/%" G_GINT64_FORMAT, top);
	top_action = g_strdup_printf("%s/kind", page);
	reply = post_as(fx, fx->admin, page, top_action, "mode=handover");
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "The ingest folder must be a folder inside the disk, not the top of the disk");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_root WHERE mode = 'handover'"), ==, 0);
}

/* A made-up book with no library folder. */
static void
add_folderless_books(
	Fixture *fx,
	guint    n
){
	g_autofree gchar *sql = g_strdup_printf("INSERT INTO meta_title (kind, title, provider, provider_id) SELECT 'book',"
		" 'Folderless Book ' || g, 'openlibrary', 'OL' || (9300000 + g + (SELECT count(*) FROM book) * 100) || 'W'"
		" FROM generate_series(1, %u) g", n);

	axis_test_db_exec(fx->t->db, sql);
	axis_test_db_exec(fx->t->db, "INSERT INTO book (title_id, profile_id) SELECT id, (SELECT min(id) FROM"
		" book_profile) FROM meta_title WHERE title LIKE 'Folderless Book %' AND id NOT IN"
		" (SELECT title_id FROM book)");
}

/* Adds a library folder of @type (and @mode) at a new directory @name of the
 * disk; the Location of the answer. */
static gchar *
add_folder(
	Fixture     *fx,
	const gchar *name,
	const gchar *type,
	const gchar *mode
){
	g_autofree gchar *dir = g_build_filename(fx->disk, name, NULL);
	g_autofree gchar *form = g_strdup_printf("volume=%" G_GINT64_FORMAT "&path=%s&type=%s&mode=%s", fx->volume_id,
		name, type, mode);
	AxisTestReply reply;
	gchar *location;

	g_assert_cmpint(g_mkdir(dir, 0755), ==, 0);
	reply = post_as(fx, fx->admin, "/storage/roots", "/storage/roots", form);
	g_assert_cmpuint(reply.status, ==, 303);
	location = g_strdup(axis_test_reply_header(&reply, "Location"));
	axis_test_reply_clear(&reply);
	return location;
}

/*
 * Spec (books): A library folder added later.  The books that have no folder
 * take the first library folder for Books, with a line of history each, and
 * the confirmation says how many.
 */
static void
test_folder_added_is_taken(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *location = NULL;
	AxisTestReply reply;

	add_folderless_books(fx, 2);
	location = add_folder(fx, "shelf", "books", "keep");
	assert_contains(location, "done=root-added-took-2");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book WHERE root_id = (SELECT id FROM library_root WHERE"
		" rel_path = 'shelf')"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_event WHERE kind = 'changed' AND text = 'Library folder"
		" set to shelf: it is the only one for Books.'"), ==, 2);
	reply = get_as(fx, fx->admin, location);
	assert_contains(reply.body, "The library folder has been added. 2 books that had no library folder took it, "
		"because it is the only library folder for Books. Axis searches for them as it does for any book.");
	axis_test_reply_clear(&reply);
	/* Nothing started a search: the scheduler finds them. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind LIKE 'books.%'"), ==, 0);

	/* A second folder, an ingest folder, takes nothing; the books of no folder are counted. */
	add_folderless_books(fx, 1);
	g_free(location);
	location = add_folder(fx, "inbox", "books", "handover");
	assert_contains(location, "done=root-added-waiting-1");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book WHERE root_id IS NULL"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_event WHERE kind = 'changed'"), ==, 2);
	reply = get_as(fx, fx->admin, location);
	assert_contains(reply.body, "1 book has still no library folder, because there is another library folder for "
		"Books");
	axis_test_reply_clear(&reply);
}

/* An ingest folder that is the only one for Books takes the books too; a
 * folder that no book waits for, and the folders of Movies and TV, add no
 * sentence and give no book a folder. */
static void
test_folder_added_plain(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *location = NULL;

	add_folderless_books(fx, 1);
	location = add_folder(fx, "extra-films", "movies", "keep");
	g_assert_cmpstr(location, ==, "/storage/roots?done=root-added&at=roots-add#roots-add");
	g_free(location);
	location = add_folder(fx, "extra-tv", "tv", "keep");
	g_assert_cmpstr(location, ==, "/storage/roots?done=root-added&at=roots-add#roots-add");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book WHERE root_id IS NULL"), ==, 1);
	g_free(location);
	location = add_folder(fx, "inbox", "books", "handover");
	assert_contains(location, "done=root-added-took-1");
	g_free(location);
	/* No book waits: the confirmation is the one it always was. */
	location = add_folder(fx, "second-shelf", "books", "keep");
	g_assert_cmpstr(location, ==, "/storage/roots?done=root-added&at=roots-add#roots-add");
}

/* The Books list has the state tabs of the Movies list: the same class. */
static void
test_list_tabs_like_movies(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	switch_books(fx, TRUE);
	add_folderless_books(fx, 1);
	reply = get_as(fx, fx->admin, "/books");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<nav class=\"kind-tabs\" aria-label=\"Books by state\">");
	assert_lacks(reply.body, "state-tabs");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (books): Not taken, on the pages.  A book's file waits in an ingest
 * folder past books.handover_wait: "Needs attention" has a notice that names
 * the book and links to its page; the page says where the file is, links to
 * the guide, and offers an administrator "Take it back", which moves the
 * file into the recycle folder of its disk and ends the notice.
 */
static void
test_handover_not_taken_pages(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *href = NULL;
	g_autofree gchar *action = NULL;
	g_autofree gchar *file = NULL;
	g_autofree gchar *sql = NULL;
	g_autofree gchar *recycled = NULL;
	g_autofree gchar *location = NULL;
	struct stat st;
	AxisTestReply reply;
	gint64 root = 0;
	gint64 book;

	switch_books(fx, TRUE);
	{
		g_autofree gchar *inbox = g_build_filename(fx->disk, "inbox", NULL);

		g_assert_cmpint(g_mkdir(inbox, 0755), ==, 0);
	}
	g_assert_true(axis_storage_add_root_mode(fx->t->storage, fx->volume_id, "inbox", AXIS_MEDIA_BOOKS, "Reader inbox",
		AXIS_ROOT_MODE_HANDOVER, &root, &error));
	g_assert_no_error(error);
	book = add_as_admin(fx, find_paperback(fx));
	href = g_strdup_printf("/books/%" G_GINT64_FORMAT, book);
	action = g_strdup_printf("%s/take-back", href);
	sql = g_strdup_printf("UPDATE book SET root_id = %" G_GINT64_FORMAT " WHERE id = %" G_GINT64_FORMAT, root, book);
	axis_test_db_exec(fx->t->db, sql);
	g_clear_pointer(&sql, g_free);

	/* Before anything is handed over: the folder is an ingest folder, and
	 * the guide says what it needs. */
	reply = get_as(fx, fx->admin, href);
	assert_contains(reply.body, "Reader inbox, an ingest folder: Axis hands the book&#39;s file to the library application "
		"that watches it, and keeps no copy");
	assert_contains(reply.body, "href=\"" HANDOVER_GUIDE);
	axis_test_reply_clear(&reply);

	/* Its file waits in the folder, two hours after it was handed over (its
	 * SHA-256 the one recorded: "Take it back" moves only that file). */
	file = g_build_filename(fx->disk, "inbox", "The Saltmere Ledger - Ann Example.epub", NULL);
	g_assert_true(g_file_set_contents(file, "PK a made-up book", -1, &error));
	g_assert_cmpint(g_lstat(file, &st), ==, 0);
	{
		g_autofree gchar *sum = g_compute_checksum_for_string(G_CHECKSUM_SHA256, "PK a made-up book", -1);

		sql = g_strdup_printf("INSERT INTO book_handover (book_id, root_id, volume_id, folder, folder_name, name, format,"
			" size_bytes, inode, sha256, release_name, state, handed_at) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT
			", %" G_GINT64_FORMAT ", 'inbox', 'Reader inbox', 'The Saltmere Ledger - Ann Example.epub', 'epub', %"
			G_GINT64_FORMAT ", %" G_GUINT64_FORMAT ", '%s', 'Ann Example - The Saltmere Ledger (2021) (epub)',"
			" 'not_taken', now() - interval '2 hours')", book, root, fx->volume_id, (gint64)st.st_size,
			(guint64)st.st_ino, sum);
	}
	axis_test_db_exec(fx->t->db, sql);

	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The file of </span><bdi>The Saltmere Ledger by Ann Example</bdi><span> was handed to "
		"the ingest folder Reader inbox as The Saltmere Ledger - Ann Example.epub, and the library application has not "
		"taken it. Check that it watches that folder and may delete files in it, or take the file back.");
	{
		g_autofree gchar *link = g_strdup_printf("href=\"%s\"", href);

		assert_contains(reply.body, link);
	}
	assert_contains(reply.body, "Open the book");
	/* One notice of the book: not also the book's own "needs attention". */
	assert_lacks(reply.body, "<bdi>The Saltmere Ledger by Ann Example</bdi><span> needs attention");
	assert_csp_clean(reply.body);
	save_page("notice-handover.html", reply.body);
	axis_test_reply_clear(&reply);

	/* The book's page: where its file is, the guide, Take it back. */
	reply = get_as(fx, fx->admin, href);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Needs attention");
	assert_contains(reply.body, "<dt>Ingest folder</dt><dd>Reader inbox</dd>");
	assert_contains(reply.body, "<dt>File name</dt><dd>The Saltmere Ledger - Ann Example.epub</dd>");
	assert_contains(reply.body, "<dt>Taken</dt><dd>Not yet, and it has waited longer than Axis waits before it says "
		"so</dd>");
	assert_contains(reply.body, "href=\"" HANDOVER_GUIDE);
	{
		g_autofree gchar *form = g_strdup_printf("action=\"%s\"", action);

		assert_contains(reply.body, form);
	}
	assert_contains(reply.body, "Take it back");
	assert_csp_clean(reply.body);
	save_page("book-handover.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, href);
	assert_contains(reply.body, "<dt>Ingest folder</dt><dd>Reader inbox</dd>");
	assert_lacks(reply.body, "take-back");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, href, action, NULL);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(file, G_FILE_TEST_IS_REGULAR));

	/* Taken back: into the recycle folder of its disk; the notice ends. */
	reply = post_as(fx, fx->admin, href, action, NULL);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=taken-back");
	location = g_strdup(axis_test_reply_header(&reply, "Location"));
	axis_test_reply_clear(&reply);
	g_assert_false(g_file_test(file, G_FILE_TEST_EXISTS));
	recycled = axis_test_db_query(fx->t->db, "SELECT recycle_path FROM import_recycle WHERE state = 'kept'");
	g_assert_nonnull(recycled);
	{
		g_autofree gchar *path = g_build_filename(fx->disk, recycled, NULL);
		g_autofree gchar *bytes = NULL;

		g_assert_true(g_str_has_suffix(recycled, "/inbox/The Saltmere Ledger - Ann Example.epub"));
		g_assert_true(g_file_get_contents(path, &bytes, NULL, &error));
		g_assert_cmpstr(bytes, ==, "PK a made-up book");
	}
	reply = get_as(fx, fx->admin, location);
	assert_contains(reply.body, "Taken back: the file is in the recycle folder of its disk, and the book is wanted "
		"again.");
	assert_lacks(reply.body, "<dt>Ingest folder</dt>");
	axis_test_reply_clear(&reply);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_lacks(reply.body, "<bdi>The Saltmere Ledger by Ann Example</bdi>");
	axis_test_reply_clear(&reply);
	/* Nothing waits now. */
	reply = post_as(fx, fx->admin, href, action, NULL);
	g_assert_cmpuint(reply.status, ==, 404);
	assert_contains(reply.body, "The book has no file waiting in an ingest folder to take back.");
	axis_test_reply_clear(&reply);
}

/* ── The import folder (stage 3) ────────────────────────────────── */

/* A Books folder Axis keeps ("shelf") and an import folder ("inbox"),
 * added on the Storage page's form as a person adds them; the import
 * folder's id. */
static gint64
import_folders(Fixture *fx)
{
	g_autofree gchar *kept = NULL;
	g_autofree gchar *added = NULL;
	AxisTestReply reply;

	switch_books(fx, TRUE);
	/* With none, the page says where one is added. */
	reply = get_as(fx, fx->admin, "/books/import-folder");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "There is no import folder yet. Open </span><a href=\"/storage\">Storage</a>");
	assert_contains(reply.body, "and add a library folder for Books of the kind &quot;An import folder&quot;. Movies "
		"and TV have no import folder yet.");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	/* The form offers the kind, with its words and its guide. */
	reply = get_as(fx, fx->admin, "/storage/roots");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "A library folder for Books is one of four kinds.");
	assert_contains(reply.body, "An import folder: Axis takes the books put here and files them");
	assert_contains(reply.body, "Put book files here, or folders of them. Axis takes each file once it stops changing, "
		"checks it, finds its book, and moves it into the Books folder you choose for it on the Import folder page");
	assert_contains(reply.body, "Once a book is filed, Axis cleans up after it (a setting on that page, on unless you "
		"turn it off): a second copy of the book, and the covers and other small files left in its folder, go to the "
		"recycle folder of the disk, and a folder left empty is removed.");
	assert_lacks(reply.body, "never deletes anything here");
	assert_contains(reply.body, ">Put books into an import folder</a>");
	axis_test_reply_clear(&reply);
	kept = add_folder(fx, "shelf", "books", "keep");
	added = add_folder(fx, "inbox", "books", "import");
	g_assert_true(g_str_has_prefix(added, "/storage/roots?done=root-added"));
	return query_int(fx, "SELECT id FROM library_root WHERE mode = 'import'");
}

/* The job of the import folders, twice, past the settle time. */
static void
import_settle(
	Fixture *fx,
	gint64  *offset
){
	g_autoptr(GError) error = NULL;
	AxisBooksImportFolderReport report;
	guint i;

	for (i = 0; i < 2; i++) {
		axis_books_import_folder_test_clock(*offset);
		g_assert_true(axis_books_import_folder_run(fx->books, NULL, &report, &error));
		g_assert_no_error(error);
		*offset += 130 * G_USEC_PER_SEC;
	}
}

static void
drop_book(
	Fixture     *fx,
	const gchar *name,
	GByteArray  *epub
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = g_build_filename(fx->disk, "inbox", name, NULL);

	g_assert_true(g_file_set_contents(path, (const gchar *)epub->data, epub->len, &error));
	g_assert_no_error(error);
}

/*
 * 5.37: No book found.  A file whose title and author fit no book waits on
 * the Import folder page with why, Choose the book, Try again and Dismiss;
 * "Needs attention" names the file and links to its row; the page is an
 * administrator's.
 */
static void
test_import_folder_no_book(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = axis_test_books_epub("Lantern Hours", "Dee Nobody", NULL, NULL, 12000, 'a');
	g_autofree gchar *item = NULL;
	g_autofree gchar *row = NULL;
	g_autofree gchar *link = NULL;
	g_autofree gchar *choose = NULL;
	g_autofree gchar *path = g_build_filename(fx->disk, "inbox", "lantern.epub", NULL);
	AxisTestReply reply;
	gint64 offset = 0;
	gint64 inbox = import_folders(fx);

	g_assert_cmpint(inbox, >, 0);
	drop_book(fx, "lantern.epub", epub);
	import_settle(fx, &offset);
	item = axis_test_db_query(fx->t->db, "SELECT id FROM book_import_item WHERE path = 'lantern.epub'");
	g_assert_nonnull(item);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_import_item WHERE state = 'waiting'"
		" AND reason = 'no_book'"), ==, 1);

	reply = get_as(fx, fx->admin, "/books/import-folder");
	g_assert_cmpuint(reply.status, ==, 200);
	{
		g_autofree gchar *card = g_strdup_printf("id=\"folder-%" G_GINT64_FORMAT "\"", inbox);

		assert_contains(reply.body, card);
	}
	assert_contains(reply.body, "Put book files here, or folders of them. Axis takes each file once it stops changing, "
		"checks it, finds its book, and moves it into shelf. Once a book is filed, Axis cleans up after it: a second "
		"copy of the book, and the covers and other small files left in its folder, go to the recycle folder of the "
		"disk, and a folder left empty is removed. A file that it cannot match, and a locked or broken file, stay "
		"here, and Axis lists them on this page.");
	assert_contains(reply.body, "Where its books are filed");
	assert_contains(reply.body, "Ebook, any format");
	assert_contains(reply.body, "Add books that Books does not have yet");
	row = g_strdup_printf("id=\"item-%s\"", item);
	assert_contains(reply.body, row);
	assert_contains(reply.body, "<h3>lantern.epub</h3>");
	assert_contains(reply.body, "It says: &quot;Lantern Hours&quot; by Dee Nobody.");
	assert_contains(reply.body, "Axis found no book that this file&#39;s ISBN, title and authors fit, or its folders&#39; "
		"names: choose its book.");
	choose = g_strdup_printf("href=\"/books/import-folder/%s/choose\"", item);
	assert_contains(reply.body, choose);
	assert_contains(reply.body, ">Try again</button>");
	assert_contains(reply.body, ">Dismiss</button>");
	assert_contains(reply.body, "Dismiss leaves the file where it is, and Axis does not look at it again while it stays "
		"as it is.");
	assert_lacks(reply.body, "Axis deletes nothing");
	assert_csp_clean(reply.body);
	save_page("import-folder.html", reply.body);
	axis_test_reply_clear(&reply);
	/* Not a viewer's. */
	reply = get_as(fx, fx->viewer, "/books/import-folder");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);

	/* The notice: the file, linked to its row. */
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "The file </span><bdi>lantern.epub</bdi><span> in the import folder inbox waits for "
		"you: Axis found no book that it fits: choose its book.");
	link = g_strdup_printf("href=\"/books/import-folder#item-%s\"", item);
	assert_contains(reply.body, link);
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);

	/* Tried again: looked for again, with the same outcome; the file stays. */
	{
		g_autofree gchar *action = g_strdup_printf("/books/import-folder/%s/retry", item);

		reply = post_as(fx, fx->admin, "/books/import-folder", action, "");
		g_assert_cmpuint(reply.status, ==, 303);
		assert_contains(axis_test_reply_header(&reply, "Location"), "done=retried");
		axis_test_reply_clear(&reply);
	}
	import_settle(fx, &offset);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_import_item WHERE state = 'waiting'"
		" AND reason = 'no_book'"), ==, 1);
	g_assert_true(g_file_test(path, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 0);
	axis_books_import_folder_test_clock(0);
}

/*
 * 5.38: Chosen by hand.  Choose the book searches as Add a book does; the
 * choice adds the book (monitored, into the destination) and files the file,
 * which the page then lists as moved, and the notice ends.
 */
static void
test_import_folder_chosen(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) epub = axis_test_books_epub("Ledger", NULL, NULL, NULL, 12000, 'b');
	g_autofree gchar *item = NULL;
	g_autofree gchar *choose = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *title = NULL;
	g_autofree gchar *filed = g_build_filename(fx->disk, "shelf", "Ann Example", "The Saltmere Ledger",
		"The Saltmere Ledger - Ann Example.epub", NULL);
	g_autofree gchar *path = g_build_filename(fx->disk, "inbox", "ledger.epub", NULL);
	AxisTestReply reply;
	gint64 offset = 0;

	(void)import_folders(fx);
	drop_book(fx, "ledger.epub", epub);
	import_settle(fx, &offset);
	item = axis_test_db_query(fx->t->db, "SELECT id FROM book_import_item WHERE path = 'ledger.epub'"
		" AND state = 'waiting'");
	g_assert_nonnull(item);

	/* The search page: what the file says, and the works found. */
	choose = g_strdup_printf("/books/import-folder/%s/choose", item);
	{
		g_autofree gchar *url = g_strdup_printf("%s?q=Saltmere", choose);

		reply = get_as(fx, fx->admin, url);
	}
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Find the book that ledger.epub, in the import folder inbox, is, and file it as that "
		"book.");
	assert_contains(reply.body, "The Saltmere Ledger");
	assert_contains(reply.body, ">File it as this book</button>");
	assert_csp_clean(reply.body);
	save_page("import-folder-choose.html", reply.body);
	axis_test_reply_clear(&reply);

	title = axis_test_db_query(fx->t->db, "SELECT id FROM meta_title WHERE provider_id = '" AXIS_TEST_BOOKS_WORK "'");
	g_assert_nonnull(title);
	form = g_strdup_printf("title=%s", title);
	{
		g_autofree gchar *from = g_strdup_printf("%s?q=Saltmere", choose);

		reply = post_as(fx, fx->admin, from, choose, form);
	}
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=chosen");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book WHERE added_how = 'import_folder' AND added_by = 'root'"
		" AND monitored"), ==, 1);

	import_settle(fx, &offset);
	g_assert_false(g_file_test(path, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(filed, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_file WHERE came = 'import_folder'"), ==, 1);

	reply = get_as(fx, fx->admin, "/books/import-folder?done=chosen");
	assert_contains(reply.body, "The book is chosen. Axis files the file within a minute");
	assert_contains(reply.body, "No file waits for you.");
	assert_contains(reply.body, "ledger.epub, from inbox, into shelf as Ann Example/The Saltmere Ledger/The Saltmere "
		"Ledger - Ann Example.epub (Axis added its book).");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);

	/* The book's history says how it came. */
	{
		g_autofree gchar *book = axis_test_db_query(fx->t->db, "SELECT id FROM book");
		g_autofree gchar *href = g_strdup_printf("/books/%s", book);

		reply = get_as(fx, fx->admin, href);
		assert_contains(reply.body, "Added by the import folder inbox, for the file ledger.epub; monitored.");
		axis_test_reply_clear(&reply);
	}
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_lacks(reply.body, "ledger.epub");
	axis_test_reply_clear(&reply);
	axis_books_import_folder_test_clock(0);
}

/*
 * 5.39: Dismissed.  A dismissed file is not looked at again while it stays as
 * it is, and stays where it is; a change makes it a new item, which Axis
 * takes as any other.
 */
static void
test_import_folder_dismissed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) locked = axis_test_books_epub("The Saltmere Ledger", "Ann Example", NULL,
		"META-INF/rights.xml", 12000, 'c');
	g_autoptr(GByteArray) open_copy = axis_test_books_epub("The Saltmere Ledger", "Ann Example", NULL, NULL, 12000,
		'd');
	g_autofree gchar *item = NULL;
	g_autofree gchar *action = NULL;
	g_autofree gchar *path = g_build_filename(fx->disk, "inbox", "saltmere.epub", NULL);
	AxisTestReply reply;
	gint64 offset = 0;

	(void)import_folders(fx);
	drop_book(fx, "saltmere.epub", locked);
	import_settle(fx, &offset);
	item = axis_test_db_query(fx->t->db, "SELECT id FROM book_import_item WHERE state = 'refused'"
		" AND reason = 'locked'");
	g_assert_nonnull(item);
	reply = get_as(fx, fx->admin, "/books/import-folder");
	assert_contains(reply.body, "The file is locked by DRM (");
	assert_contains(reply.body, "Axis does not remove DRM, and does not file a locked book.");
	axis_test_reply_clear(&reply);

	action = g_strdup_printf("/books/import-folder/%s/dismiss", item);
	reply = post_as(fx, fx->admin, "/books/import-folder", action, "");
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=dismissed");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/books/import-folder?done=dismissed");
	assert_contains(reply.body, "Dismissed. The file stays where it is, and Axis does not look at it again while it "
		"stays as it is.");
	assert_contains(reply.body, "No file waits for you.");
	axis_test_reply_clear(&reply);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_lacks(reply.body, "saltmere.epub");
	axis_test_reply_clear(&reply);

	/* Unchanged: not looked at again, and not deleted. */
	import_settle(fx, &offset);
	import_settle(fx, &offset);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_import_item"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_import_item WHERE state = 'dismissed'"), ==, 1);
	g_assert_true(g_file_test(path, G_FILE_TEST_IS_REGULAR));
	/* Dismissed again: it is gone from the list already. */
	reply = post_as(fx, fx->admin, "/books/import-folder", action, "");
	g_assert_cmpuint(reply.status, ==, 404);
	assert_contains(reply.body, "That file no longer waits in an import folder.");
	axis_test_reply_clear(&reply);

	/* Changed (a copy without DRM in its place): a new item, filed. */
	drop_book(fx, "saltmere.epub", open_copy);
	import_settle(fx, &offset);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_import_item"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_import_item WHERE state = 'done'"), ==, 1);
	g_assert_false(g_file_test(path, G_FILE_TEST_EXISTS));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_file WHERE came = 'import_folder'"), ==, 1);
	axis_books_import_folder_test_clock(0);
}

/* The value of the hidden input @name of @html ("name=\"@name\" value=\"...\""), or NULL. */
static gchar *
hidden_of(
	const gchar *html,
	const gchar *name
){
	g_autofree gchar *marker = g_strdup_printf("name=\"%s\" value=\"", name);
	const gchar *start = strstr(html, marker);
	const gchar *end;

	if (start == NULL)
		return NULL;
	start += strlen(marker);
	end = strchr(start, '"');
	return end != NULL ? g_strndup(start, (gsize)(end - start)) : NULL;
}

/* @values ("...:ctime", or several joined by ","), the last change time
 * of the last one other: a file that is not the one shown. */
static gchar *
stale_of(const gchar *values)
{
	const gchar *last = strrchr(values, ':');

	g_assert_nonnull(last);
	return g_strdup_printf("%.*s:1", (gint)(last - values), values);
}

/*
 * 5.90: Delete what waits.  Each file that waits has Delete this file, and
 * each reason that more than one file waits for has a Delete of its own;
 * each asks first on a page that says which files go, where to and for how
 * long, and that nothing in the library changes; the files go to the
 * recycle folder of the disk.  Only an administrator's, with the CSRF
 * token, and only for the files of the import folder asked for.  The review
 * of pull request 145, S2: a delete posts the files as the page showed them
 * (their five values), and a file that is not that file any more stays.
 */
static void
test_import_folder_delete(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) lantern = axis_test_books_epub("Lantern Hours", "Dee Nobody", NULL, NULL, 12000, 'k');
	g_autoptr(GByteArray) locked_a = axis_test_books_epub("The Saltmere Ledger", "Ann Example", NULL,
		"META-INF/rights.xml", 12000, 'l');
	g_autoptr(GByteArray) locked_b = axis_test_books_epub("The Saltmere Ledger", "Ann Example", NULL,
		"META-INF/rights.xml", 12000, 'm');
	g_autofree gchar *item = NULL;
	g_autofree gchar *a = NULL;
	g_autofree gchar *b = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *action = NULL;
	g_autofree gchar *bulk = NULL;
	g_autofree gchar *bulk_page = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *other_form = NULL;
	g_autofree gchar *bulk_form = NULL;
	g_autofree gchar *other_bulk = NULL;
	g_autofree gchar *path = g_build_filename(fx->disk, "inbox", "lantern.epub", NULL);
	g_autofree gchar *path_a = g_build_filename(fx->disk, "inbox", "locked-a.epub", NULL);
	g_autofree gchar *path_b = g_build_filename(fx->disk, "inbox", "locked-b.epub", NULL);
	g_autofree gchar *recycled = g_build_filename(fx->disk, ".axis-recycle", "inbox", "lantern.epub", NULL);
	g_autofree gchar *added = NULL;
	g_autofree gchar *shown = NULL;
	g_autofree gchar *items = NULL;
	g_autofree gchar *stale = NULL;
	AxisTestReply reply;
	gint64 offset = 0;
	gint64 inbox = import_folders(fx);
	gint64 other;

	drop_book(fx, "lantern.epub", lantern);
	drop_book(fx, "locked-a.epub", locked_a);
	drop_book(fx, "locked-b.epub", locked_b);
	import_settle(fx, &offset);
	item = axis_test_db_query(fx->t->db, "SELECT id FROM book_import_item WHERE path = 'lantern.epub'"
		" AND state = 'waiting'");
	a = axis_test_db_query(fx->t->db, "SELECT id FROM book_import_item WHERE path = 'locked-a.epub'"
		" AND reason = 'locked'");
	b = axis_test_db_query(fx->t->db, "SELECT id FROM book_import_item WHERE path = 'locked-b.epub'"
		" AND reason = 'locked'");
	g_assert_nonnull(item);
	g_assert_nonnull(a);
	g_assert_nonnull(b);
	/* A second import folder. */
	added = add_folder(fx, "inbox2", "books", "import");
	other = query_int(fx, "SELECT id FROM library_root WHERE mode = 'import' AND rel_path = 'inbox2'");
	g_assert_cmpint(other, >, 0);

	/* The page: a Delete for each file, and one for the locked files. */
	reply = get_as(fx, fx->admin, "/books/import-folder");
	g_assert_cmpuint(reply.status, ==, 200);
	page = g_strdup_printf("/books/import-folder/%s/delete", item);
	{
		g_autofree gchar *link = g_strdup_printf("href=\"%s\">Delete this file</a>", page);

		assert_contains(reply.body, link);
	}
	bulk_page = g_strdup_printf("/books/import-folder/folders/%" G_GINT64_FORMAT "/delete?reason=locked", inbox);
	{
		g_autofree gchar *link = g_strdup_printf("href=\"%s\">Delete the 2 locked files</a>", bulk_page);

		assert_contains(reply.body, link);
	}
	assert_lacks(reply.body, "Delete the 1 ");
	assert_contains(reply.body, "Dismiss leaves the file where it is, and Axis does not look at it again while it stays "
		"as it is. Delete this file asks first, then moves the file to the recycle folder of its disk.");
	assert_contains(reply.body, "Clean up after filing");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);

	/* The page that asks: which file, where to and for how long. */
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<h1>Delete this file</h1>");
	assert_contains(reply.body, "What is deleted: 1 file of the import folder inbox");
	assert_contains(reply.body, "<li>lantern.epub (");
	assert_contains(reply.body, "/.axis-recycle), under its path in the import folder, and deletes it from there after 2 "
		"days. Until then you can take it back from there yourself: put it somewhere other than the import folder, since "
		"with Clean up after filing on, Axis removes a second copy put back there again.");
	assert_contains(reply.body, "Nothing in your library changes: no book, book file or history of a book is touched");
	assert_contains(reply.body, ">Delete this file</button>");
	assert_contains(reply.body, ">Keep it</a>");
	assert_csp_clean(reply.body);
	save_page("import-folder-delete.html", reply.body);
	/* The file as the page showed it: "dev:ino:size:mtime:ctime". */
	shown = hidden_of(reply.body, "file");
	g_assert_nonnull(shown);
	{
		g_auto(GStrv) parts = g_strsplit(shown, ":", -1);

		g_assert_cmpuint(g_strv_length(parts), ==, 5);
		g_assert_cmpint(g_ascii_strtoll(parts[2], NULL, 10), ==, query_int(fx, "SELECT size_bytes FROM "
			"book_import_item WHERE path = 'lantern.epub' AND state = 'waiting'"));
	}
	axis_test_reply_clear(&reply);
	/* Not a viewer's: neither the page nor the delete. */
	reply = get_as(fx, fx->viewer, page);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	form = g_strdup_printf("folder=%" G_GINT64_FORMAT "&file=%s", inbox, shown);
	reply = post_as(fx, fx->viewer, "/books", page, form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	/* Without the CSRF token: refused. */
	reply = post_as(fx, fx->admin, NULL, page, form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	/* Said to be of another import folder: nothing is deleted. */
	other_form = g_strdup_printf("folder=%" G_GINT64_FORMAT "&file=%s", other, shown);
	reply = post_as(fx, fx->admin, page, page, other_form);
	g_assert_cmpuint(reply.status, ==, 404);
	assert_contains(reply.body, "That file is not in that import folder, so Axis deleted nothing.");
	axis_test_reply_clear(&reply);
	/* Without the file as the page showed it: nothing is deleted. */
	{
		g_autofree gchar *bare = g_strdup_printf("folder=%" G_GINT64_FORMAT, inbox);

		reply = post_as(fx, fx->admin, page, page, bare);
		g_assert_cmpuint(reply.status, ==, 400);
		assert_contains(reply.body, "Choose the files to delete.");
		axis_test_reply_clear(&reply);
	}
	/* Another file than the page showed (its change time other): refused,
	 * with why, and nothing is deleted. */
	{
		g_autofree gchar *other_file = stale_of(shown);

		stale = g_strdup_printf("folder=%" G_GINT64_FORMAT "&file=%s", inbox, other_file);
	}
	reply = post_as(fx, fx->admin, page, page, stale);
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "The file at that name is not the one the page showed any more (it changed, or another "
		"file has its name now). Axis left it, and reads it again: look at it on the Import folder page, and delete it "
		"from there if you still want to.");
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(path, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle"), ==, 0);

	/* Deleted: in the recycle folder, and listed so. */
	reply = post_as(fx, fx->admin, page, page, form);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=deleted");
	axis_test_reply_clear(&reply);
	g_assert_false(g_file_test(path, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(recycled, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept'"
		" AND original_path = 'inbox/lantern.epub'"), ==, 1);
	reply = get_as(fx, fx->admin, "/books/import-folder?done=deleted");
	assert_contains(reply.body, "Deleted: Axis moved the file to the recycle folder of its disk");
	assert_contains(reply.body, "Moved to the recycle folder");
	assert_contains(reply.body, "lantern.epub, from inbox (deleted by root): in ");
	assert_contains(reply.body, "/.axis-recycle/inbox/lantern.epub until ");
	assert_contains(reply.body, "What Axis moved out of the import folders and still keeps in the recycle folder of "
		"their disks");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	/* Listed while it is kept, not only for a day (review S8). */
	axis_test_db_exec(fx->t->db, "UPDATE book_import_removal SET created_at = now() - interval '36 hours'");
	reply = get_as(fx, fx->admin, "/books/import-folder");
	assert_contains(reply.body, "lantern.epub, from inbox (deleted by root): in ");
	axis_test_reply_clear(&reply);
	/* Again: it waits no more. */
	reply = post_as(fx, fx->admin, "/books/import-folder", page, form);
	g_assert_cmpuint(reply.status, ==, 404);
	assert_contains(reply.body, "That file no longer waits in an import folder.");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);

	/* The locked files, in one go: the page lists them. */
	reply = get_as(fx, fx->admin, bulk_page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<h1>Delete the 2 locked files</h1>");
	assert_contains(reply.body, "What is deleted: 2 files of the import folder inbox");
	assert_contains(reply.body, "<li>locked-a.epub (");
	assert_contains(reply.body, "<li>locked-b.epub (");
	assert_contains(reply.body, "Axis moves them into the recycle folder of the disk (");
	assert_contains(reply.body, ">Delete the 2 locked files</button>");
	assert_contains(reply.body, ">Keep them</a>");
	assert_csp_clean(reply.body);
	/* "id:dev:ino:size:mtime:ctime" of each, as the page showed them. */
	items = hidden_of(reply.body, "items");
	g_assert_nonnull(items);
	{
		g_auto(GStrv) each = g_strsplit(items, ",", -1);
		g_autofree gchar *a_at = g_strdup_printf("%s:", a);
		g_autofree gchar *b_at = g_strdup_printf("%s:", b);

		g_assert_cmpuint(g_strv_length(each), ==, 2);
		g_assert_true(g_str_has_prefix(each[0], a_at) || g_str_has_prefix(each[0], b_at));
		g_assert_true(g_str_has_prefix(each[1], a_at) || g_str_has_prefix(each[1], b_at));
	}
	axis_test_reply_clear(&reply);
	bulk = g_strdup_printf("/books/import-folder/folders/%" G_GINT64_FORMAT "/delete", inbox);
	bulk_form = g_strdup_printf("reason=locked&items=%s", items);
	reply = get_as(fx, fx->viewer, bulk_page);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, "/books", bulk, bulk_form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, NULL, bulk, bulk_form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	/* Posted to the other import folder: nothing is deleted. */
	other_bulk = g_strdup_printf("/books/import-folder/folders/%" G_GINT64_FORMAT "/delete", other);
	reply = post_as(fx, fx->admin, bulk_page, other_bulk, bulk_form);
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(path_a, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(path_b, G_FILE_TEST_IS_REGULAR));
	/* Ids alone, as before the review: nothing is deleted. */
	{
		g_autofree gchar *ids = g_strdup_printf("reason=locked&items=%s%%2C%s", a, b);

		reply = post_as(fx, fx->admin, bulk_page, bulk, ids);
		g_assert_cmpuint(reply.status, ==, 400);
		assert_contains(reply.body, "Choose the files to delete.");
		axis_test_reply_clear(&reply);
	}
	/* One of them not as the page showed it: the other is deleted, it stays. */
	{
		g_autofree gchar *last_other = stale_of(items);
		g_autofree gchar *one_stale = g_strdup_printf("reason=locked&items=%s", last_other);

		reply = post_as(fx, fx->admin, bulk_page, bulk, one_stale);
		g_assert_cmpuint(reply.status, ==, 303);
		assert_contains(axis_test_reply_header(&reply, "Location"), "done=deleted-some");
		axis_test_reply_clear(&reply);
		g_assert_cmpint(g_file_test(path_a, G_FILE_TEST_EXISTS) + g_file_test(path_b, G_FILE_TEST_EXISTS), ==, 1);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept'"), ==, 2);
		reply = get_as(fx, fx->admin, "/books/import-folder?done=deleted-some");
		assert_contains(reply.body, "Axis moved some of the files to the recycle folder of their disk. The others are not "
			"the files the page showed any more");
		axis_test_reply_clear(&reply);
	}
	/* The one left, as the page shows it now. */
	reply = get_as(fx, fx->admin, bulk_page);
	g_assert_cmpuint(reply.status, ==, 200);
	g_free(items);
	items = hidden_of(reply.body, "items");
	g_assert_nonnull(items);
	g_assert_null(strchr(items, ','));
	axis_test_reply_clear(&reply);
	g_free(bulk_form);
	bulk_form = g_strdup_printf("reason=locked&items=%s", items);
	/* Deleted. */
	reply = post_as(fx, fx->admin, bulk_page, bulk, bulk_form);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=deleted");
	axis_test_reply_clear(&reply);
	g_assert_false(g_file_test(path_a, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(path_b, G_FILE_TEST_EXISTS));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept'"), ==, 3);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_import_removal WHERE kind = 'person'"
		" AND by_user = 'root'"), ==, 3);
	reply = get_as(fx, fx->admin, "/books/import-folder");
	assert_contains(reply.body, "No file waits for you.");
	axis_test_reply_clear(&reply);
	/* None waits for that reason now. */
	reply = get_as(fx, fx->admin, bulk_page);
	g_assert_cmpuint(reply.status, ==, 404);
	assert_contains(reply.body, "No file waits for that reason in that import folder now.");
	axis_test_reply_clear(&reply);
	/* Nothing in the library changed. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 0);
	axis_books_import_folder_test_clock(0);
}

/*
 * The setting: Clean up after filing, on for a new import folder, is
 * turned off and on again on the folder's card.
 */
static void
test_import_folder_cleanup_setting(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *action = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *box = NULL;
	AxisTestReply reply;
	gint64 inbox = import_folders(fx);
	gint64 shelf = query_int(fx, "SELECT id FROM library_root WHERE media_type = 'books' AND mode = 'keep'");
	gint64 profile = 0;

	reply = get_as(fx, fx->admin, "/books/import-folder");
	g_assert_cmpuint(reply.status, ==, 200);
	profile = query_int(fx, "SELECT profile_id FROM book_import_folder");
	g_assert_cmpint(profile, >, 0);
	box = g_strdup_printf("id=\"folder-%" G_GINT64_FORMAT "-cleanup\"", inbox);
	assert_contains(reply.body, box);
	assert_contains(reply.body, "Clean up after filing");
	assert_contains(reply.body, "The recycle folder is .axis-recycle at the top of the disk, and Axis deletes each file "
		"from there after 2 days. What always stays:");
	assert_contains(reply.body, "Once a book is filed, Axis cleans up after it");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_import_folder WHERE cleanup"), ==, 1);
	action = g_strdup_printf("/books/import-folder/folders/%" G_GINT64_FORMAT, inbox);
	form = g_strdup_printf("dest=%" G_GINT64_FORMAT "&profile=%" G_GINT64_FORMAT "&add_books=yes", shelf, profile);
	reply = post_as(fx, fx->admin, "/books/import-folder", action, form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_import_folder WHERE cleanup"), ==, 0);
	reply = get_as(fx, fx->admin, "/books/import-folder");
	assert_contains(reply.body, "With Clean up after filing off, Axis moves nothing else out of this folder, and "
		"removes no folder");
	axis_test_reply_clear(&reply);
	g_free(form);
	form = g_strdup_printf("dest=%" G_GINT64_FORMAT "&profile=%" G_GINT64_FORMAT "&add_books=yes&cleanup=yes", shelf,
		profile);
	reply = post_as(fx, fx->admin, "/books/import-folder", action, form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_import_folder WHERE cleanup"), ==, 1);
}

/*
 * The review of pull request 137, items 2 and 12: a file held in the work
 * area of its disk is listed with where it is and no button, and its notice
 * says so; the files that one look found more than three of make one
 * notice, naming the count and the first three, linked to the rows that
 * wait.
 */
static void
test_import_folder_held_and_grouped(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *held = NULL;
	g_autofree gchar *where = NULL;
	g_autofree gchar *dismiss = NULL;
	g_autofree gchar *sql = NULL;
	AxisTestReply reply;
	gint64 inbox = import_folders(fx);

	sql = g_strdup_printf("INSERT INTO book_import_item (root_id, volume_id, path, kind, format, state, reason,"
		" reason_text, sha256, token, claim_name, waiting_since) SELECT r.id, r.volume_id, 'held.epub', 'book', 'epub',"
		" 'held', 'changed', 'Axis was moving this file and did not file it: it changed while Axis moved it.',"
		" repeat('a', 64), gen_random_uuid(), '.axis-import-1-0123456789abcdef0123456789abcdef', now()"
		" FROM library_root r WHERE r.id = %" G_GINT64_FORMAT, inbox);
	axis_test_db_exec(fx->t->db, sql);
	g_free(sql);
	sql = g_strdup_printf("INSERT INTO book_import_item (root_id, volume_id, path, kind, format, state, reason,"
		" reason_text, waiting_since) SELECT r.id, r.volume_id, p, 'book', 'epub', 'refused', 'not_format',"
		" 'Not a book file.', now() FROM library_root r, unnest(ARRAY['a.epub', 'b.epub', 'c.epub', 'd.epub']) p"
		" WHERE r.id = %" G_GINT64_FORMAT, inbox);
	axis_test_db_exec(fx->t->db, sql);
	axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET notice_group = (SELECT min(id) FROM book_import_item"
		" WHERE path <> 'held.epub') WHERE path <> 'held.epub'");
	held = axis_test_db_query(fx->t->db, "SELECT id FROM book_import_item WHERE state = 'held'");

	reply = get_as(fx, fx->admin, "/books/import-folder");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<h3>held.epub</h3>");
	where = g_strdup_printf("Where it is: %s/.axis-work/.axis-import-1-0123456789abcdef0123456789abcdef. What you can "
		"do: move the file where you want it, or remove it if you do not want it. Axis lets this row go once the "
		"file is no longer there.", fx->disk);
	assert_contains(reply.body, where);
	dismiss = g_strdup_printf("/books/import-folder/%s/dismiss", held);
	assert_lacks(reply.body, dismiss);
	assert_contains(reply.body, "id=\"waiting\"");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);

	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "The file </span><bdi>held.epub</bdi><span> in the import folder inbox waits for "
		"you: Axis could not finish or undo a move that did not end, and keeps the file where the page says: "
		"move it where you want it, or remove it.");
	assert_contains(reply.body, "4 files that Axis found together in the import folder inbox wait for you, the "
		"first of them: </span><bdi>a.epub, b.epub, c.epub</bdi><span>, and more. See why on the page.");
	assert_contains(reply.body, "href=\"/books/import-folder#waiting\"");
	assert_lacks(reply.body, "<bdi>d.epub</bdi>");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
}

/*
 * Stage 3 (review): the Calibre library page.  A book folder that Axis did
 * not match is listed with what that means and Choose the book, whose
 * choice makes the managed book In library and writes nothing in the
 * library; a choice made already is refused.  A Calibre library stays one:
 * its folder's page offers no kind, and a post of one is refused.
 */
static void
test_calibre_choose(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *disk2 = NULL;
	g_autofree gchar *db = NULL;
	g_autofree gchar *row = NULL;
	g_autofree gchar *choose = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *kind = NULL;
	gint64 volume2;
	gint64 calibre = 0;
	gint64 title;
	AxisTestReply reply;

	switch_books(fx, TRUE);
	disk2 = axis_test_library_disk(fx->t, "disk2");
	volume2 = axis_test_library_add_volume_beside(fx->t, disk2, "Disk two");
	db = g_build_filename(disk2, "metadata.db", NULL);
	g_assert_true(g_file_set_contents(db, "SQLite format 3", -1, &error));
	g_assert_true(axis_storage_add_root_mode(fx->t->storage, volume2, "", AXIS_MEDIA_BOOKS, "Calibre Library",
		AXIS_ROOT_MODE_CALIBRE, &calibre, &error));
	g_assert_no_error(error);
	title = find_paperback(fx);
	(void)add_as_admin(fx, title);
	{
		g_autofree gchar *sql = g_strdup_printf("INSERT INTO book_calibre_library (root_id, read_at, books) VALUES (%"
			G_GINT64_FORMAT ", now(), 1) RETURNING root_id", calibre);
		g_autofree gchar *done = axis_test_db_query(fx->t->db, sql);

		g_assert_nonnull(done);
		g_free(sql);
		sql = g_strdup_printf("INSERT INTO book_calibre_book (root_id, path, from_opf, state, said_title, said_authors,"
			" title_key, author_key, fingerprint, match_state, match_text) VALUES (%" G_GINT64_FORMAT ", 'Zed Nobody/The"
			" Saltmere Ledger (9)', true, 'ok', 'The Saltmere Ledger', 'Zed Nobody', 'saltmereledger', 'zednobody',"
			" repeat('a', 32), 'none', 'No book that the provider knows fits what it says.') RETURNING id", calibre);
		row = axis_test_db_query(fx->t->db, sql);
		g_assert_nonnull(row);
	}

	/* The page: the book folder, what not matched means, and the way to
	 * say which book it is. */
	choose = g_strdup_printf("/books/calibre/book/%s/choose", row);
	reply = get_as(fx, fx->admin, "/books/calibre");
	g_assert_cmpuint(reply.status, ==, 200);
	{
		g_autofree gchar *id = g_strdup_printf("id=\"calibre-book-%s\"", row);
		g_autofree gchar *href = g_strdup_printf("href=\"%s\"", choose);

		assert_contains(reply.body, id);
		assert_contains(reply.body, href);
	}
	assert_contains(reply.body, ">Choose the book</a>");
	assert_contains(reply.body, "Not matched: Axis does not guess. A managed book whose Calibre book is one of these is "
		"not In library, so Axis searches for it and hands it over again. Choose the book tells Axis which book it is: "
		"Axis then does neither, and writes nothing in the library.");
	assert_lacks(reply.body, "add it by its ISBN");
	assert_csp_clean(reply.body);
	save_page("calibre-not-matched.html", reply.body);
	axis_test_reply_clear(&reply);

	/* Choose the book: what the folder says is the first search. */
	reply = get_as(fx, fx->admin, choose);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "in the Calibre library Calibre Library, is. Axis then knows it: a managed book of it is "
		"In library there, so Axis does not search for it or hand it over. Axis writes nothing in the library.");
	assert_contains(reply.body, "Why Axis did not match it: No book that the provider knows fits what it says.");
	assert_contains(reply.body, "value=\"The Saltmere Ledger Zed Nobody\"");
	assert_contains(reply.body, ">This is the book</button>");
	assert_csp_clean(reply.body);
	save_page("calibre-choose.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, choose);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);

	form = g_strdup_printf("title=%" G_GINT64_FORMAT, title);
	reply = post_as(fx, fx->admin, choose, choose, form);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=chosen");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_calibre_book WHERE match_state = 'matched'"
		" AND matched_how = 'person' AND match_text = 'Chosen by root.'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_event WHERE kind = 'in_calibre'"), ==, 1);
	reply = get_as(fx, fx->admin, "/books/calibre?done=chosen");
	assert_contains(reply.body, "Chosen: a managed book of it is In library there, so Axis does not search for it or "
		"hand it over. Nothing was written in the library.");
	assert_lacks(reply.body, ">Choose the book</a>");
	axis_test_reply_clear(&reply);
	/* Chosen already. */
	reply = post_as(fx, fx->admin, "/books/calibre", choose, form);
	g_assert_cmpuint(reply.status, ==, 404);
	assert_contains(reply.body, "That book folder is not one Axis did not match.");
	axis_test_reply_clear(&reply);

	/* Its library folder's page: the kind stays. */
	page = g_strdup_printf("/storage/roots/%" G_GINT64_FORMAT, calibre);
	kind = g_strdup_printf("%s/kind", page);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "A Calibre library stays one. To use the folder as another kind, remove this library "
		"folder (nothing on the disk is deleted) and add the folder again; a folder that holds metadata.db at its top "
		"can only be a Calibre library.");
	assert_lacks(reply.body, "Save the kind of folder");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, page, kind, "mode=keep");
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "A Calibre library stays one");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_root WHERE mode = 'calibre'"), ==, 1);
	(void)data;
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	AXIS_TEST_ADD_DB_CASE("/web/books/viewer", Fixture, NULL, test_viewer);
	AXIS_TEST_ADD_DB_CASE("/web/books/attribution", Fixture, NULL, test_attribution);
	AXIS_TEST_ADD_DB_CASE("/web/books/three-media-types", Fixture, NULL, test_three_media_types);
	AXIS_TEST_ADD_DB_CASE("/web/books/checklist-item", Fixture, NULL, test_checklist_item);
	AXIS_TEST_ADD_DB_CASE("/web/books/notice-blocked-import", Fixture, NULL, test_notice_blocked_import);
	AXIS_TEST_ADD_DB_CASE("/web/books/handover-volume-top", Fixture, NULL, test_handover_volume_top);
	AXIS_TEST_ADD_DB_CASE("/web/books/handover-not-taken", Fixture, NULL, test_handover_not_taken_pages);
	AXIS_TEST_ADD_DB_CASE("/web/books/folder-added-is-taken", Fixture, NULL, test_folder_added_is_taken);
	AXIS_TEST_ADD_DB_CASE("/web/books/folder-added-plain", Fixture, NULL, test_folder_added_plain);
	AXIS_TEST_ADD_DB_CASE("/web/books/list-tabs-like-movies", Fixture, NULL, test_list_tabs_like_movies);
	AXIS_TEST_ADD_DB_CASE("/web/books/import-folder/no-book-found", Fixture, NULL, test_import_folder_no_book);
	AXIS_TEST_ADD_DB_CASE("/web/books/import-folder/chosen-by-hand", Fixture, NULL, test_import_folder_chosen);
	AXIS_TEST_ADD_DB_CASE("/web/books/calibre/choose", Fixture, NULL, test_calibre_choose);
	AXIS_TEST_ADD_DB_CASE("/web/books/import-folder/dismissed", Fixture, NULL, test_import_folder_dismissed);
	AXIS_TEST_ADD_DB_CASE("/web/books/import-folder/held-and-grouped", Fixture, NULL,
		test_import_folder_held_and_grouped);
	AXIS_TEST_ADD_DB_CASE("/web/books/import-folder/delete", Fixture, NULL, test_import_folder_delete);
	AXIS_TEST_ADD_DB_CASE("/web/books/import-folder/cleanup-setting", Fixture, NULL,
		test_import_folder_cleanup_setting);
	return g_test_run();
}
