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
 * free of scripts and inline styles.  (books, stages 4 and 5) A series of
 * four; A book published later; Only new books; All books, reviewed: the
 * follows, with the stand-in Hardcover's series and author lists.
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
#include "axis-test-browse.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-epub.h"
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
#include "modules/books/axis-books-follows.h"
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
 * list.  The books.
 */
static void
test_browse(Fixture *fx, gconstpointer data)
{
	switch_books(fx, TRUE);
	axis_test_browse_make(fx->t->db, "book", "book", query_int(fx, "SELECT min(id) FROM library_root"));
	axis_test_db_exec(fx->t->db, "INSERT INTO book (title_id, profile_id, added_at) SELECT title_id,"
		" (SELECT min(id) FROM book_profile), now() - make_interval(days => CASE WHEN n = 4 THEN 0 ELSE 1000 - n END)"
		" FROM browse");
	axis_test_db_exec(fx->t->db, "INSERT INTO book_file (book_id, file_id, format, size_bytes, linked_at) SELECT k.id,"
		" b.file_id, 'epub', b.size, now() - make_interval(days => b.days) FROM browse b JOIN book k"
		" ON k.title_id = b.title_id WHERE b.file_id IS NOT NULL");
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_book_author (name) SELECT DISTINCT made_by FROM browse");
	/* (Who is credited first and is no author is not whom the book is by.) */
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_book_credit (title_id, position, author_id, role) SELECT b.title_id,"
		" 1, a.id, 'author' FROM browse b JOIN meta_book_author a ON a.name = b.made_by"
		" UNION ALL SELECT b.title_id, 0, a.id, 'editor' FROM browse b, meta_book_author a WHERE b.n = 1"
		" AND a.name = 'Ann Example'");
	axis_test_browse_check(browse_get, fx, fx->t->db, "/books", "in_library", "author");
	axis_test_browse_filter_check(browse_get, fx, "/books", "in_library", FALSE, "author");
	/* A series, alone and with an author. */
	{
		AxisTestReply reply;

		axis_test_db_exec(fx->t->db, "WITH s AS (INSERT INTO meta_book_series (name) VALUES ('The Saltmere Cycle')"
			" RETURNING id) INSERT INTO meta_book_series_member (series_id, title_id, position) SELECT s.id, b.title_id,"
			" b.n::text FROM s, browse b WHERE b.n IN (1, 5)");
		reply = get_as(fx, fx->viewer, "/books?series=saltmere&view=overview");
		assert_contains(reply.body, "The Amber Quay");
		assert_contains(reply.body, "Zinc Orchard");
		assert_lacks(reply.body, "9 Lanterns");
		assert_contains(reply.body, "Filtered by series &quot;saltmere&quot;.");
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->viewer, "/books?series=saltmere&author=zora&view=overview");
		assert_contains(reply.body, "The Amber Quay");
		assert_lacks(reply.body, "Zinc Orchard");
		save_page("browse-filtered.html", reply.body);
		axis_test_reply_clear(&reply);
	}
	{
		AxisTestPlex *providers[] = { fx->ol->api, fx->ol->images, fx->hc->api };

		axis_test_browse_library_check(browse_get, fx, providers, G_N_ELEMENTS(providers), "/books", "book");
	}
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
	/* The button to its settings is an administrator's. */
	assert_lacks(reply.body, "Book settings");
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
	/* Found again: its state, which is the way to its page, not a second
	 * Add. */
	reply = get_as(fx, fx->admin, "/books/add?q=saltmere");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "class=\"film-mark film-mark-wanted\"");
	assert_contains(reply.body, "aria-label=\"The Saltmere Ledger in Books, Wanted: open it\"");
	assert_contains(reply.body, ">Wanted</a>");
	assert_lacks(reply.body, "aria-label=\"Add The Saltmere Ledger\"");
	axis_test_reply_clear(&reply);

	/* An administrator's page leads to its settings card with a button. */
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<a class=\"button button-small\" href=\"#settings\">Book settings</a>");
	assert_contains(reply.body, "id=\"settings\"");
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
	/* The add waits AXIS_BOOKS_META_WAIT_MS for Open Library's answer, and
	 * the question goes on after that: on a busy machine the cover comes
	 * later, and is stored then.  Waited for here, then counted as before. */
	(void)axis_test_wait_query(fx->t->db, "SELECT count(*) FROM meta_title WHERE provider = 'hardcover' AND"
		" poster_provider = 'openlibrary' AND poster_ref = '/b/id/9000001'", "1", 60000);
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
	assert_contains(reply.body, "class=\"film-mark film-mark-wanted\"");
	/* A label: the card itself opens the book. */
	assert_contains(reply.body, ">Wanted</span>");
	assert_lacks(reply.body, ">Wanted</a>");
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

/* The store id of the title with @provider_id. */
static gint64
title_of(
	Fixture     *fx,
	const gchar *provider_id
){
	g_autofree gchar *sql = g_strdup_printf("SELECT id FROM meta_title WHERE kind = 'book' AND provider_id = '%s'",
		provider_id);

	return query_int(fx, sql);
}

/* A Books library folder with a file of @book in it. */
static void
own_file(
	Fixture *fx,
	gint64   book
){
	gint64 root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "books", AXIS_MEDIA_BOOKS);
	g_autofree gchar *sql = g_strdup_printf(
		"WITH f AS (INSERT INTO library_file (root_id, volume_id, rel_path, kind, size, mtime_sec, mtime_nsec, ctime_sec,"
		"  ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads, state, first_seen_generation,"
		"  last_seen_generation, changed_generation, changed) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT
		", 'made-up.epub', 'other', 1000, 1600000000, 0, 1600000000, 0, 900001, 1, false, false, false, 'present',"
		"  1, 1, 1, false) RETURNING id, size)"
		" INSERT INTO book_file (book_id, file_id, format, size_bytes, came, language)"
		" SELECT %" G_GINT64_FORMAT ", id, 'epub', size, 'hand', 'en' FROM f", root, fx->volume_id, book);

	axis_test_db_exec(fx->t->db, sql);
}

/*
 * Spec (web-shell): What a person has comes first; An owned book.  Of the
 * three books found, the second is in the library: it is under "In your
 * library" before the others, its card opens its page in Books with the way
 * back, and the title page has one button to it beside plain labels.  The
 * order asks the provider nothing.
 */
static void
test_search_in_library(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *form = NULL;
	g_autofree gchar *own = NULL;
	g_autofree gchar *others = NULL;
	g_autofree gchar *button = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *page = NULL;
	AxisTestReply reply;
	const gchar *had;
	const gchar *rest;
	const gchar *orchard;
	const gchar *ledger;
	gint64 ledger_title;
	gint64 orchard_title;
	gint64 book;

	switch_books(fx, TRUE);
	/* Nothing had: no headings, and a card opens the title page. */
	reply = get_as(fx, fx->admin, "/search?q=saltmere&kind=book");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, ">In your library</h2>");
	assert_lacks(reply.body, "Other books");
	axis_test_reply_clear(&reply);
	ledger_title = title_of(fx, "OL9000001W");
	orchard_title = title_of(fx, "OL9000002W");
	others = g_strdup_printf("href=\"/title/%" G_GINT64_FORMAT "?from=%%2Fsearch%%3Fq%%3Dsaltmere%%26kind%%3Dbook\"",
		ledger_title);

	form = g_strdup_printf("profile=0&root=0&monitored=yes&title=%" G_GINT64_FORMAT, orchard_title);
	reply = post_as(fx, fx->admin, "/books/add", "/books", form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	book = query_int(fx, "SELECT id FROM book");
	own = g_strdup_printf("href=\"/books/%" G_GINT64_FORMAT "?from=%%2Fsearch%%3Fq%%3Dsaltmere%%26kind%%3Dbook\"", book);
	button = g_strdup_printf("<a class=\"button button-primary\" href=\"/books/%" G_GINT64_FORMAT
		"?from=%%2Fsearch%%3Fq%%3Dsaltmere%%26kind%%3Dbook\">", book);
	path = g_strdup_printf("/title/%" G_GINT64_FORMAT "?from=%%2Fsearch%%3Fq%%3Dsaltmere%%26kind%%3Dbook", orchard_title);

	/* Managed, with no file: its own page, but it is not had. */
	reply = get_as(fx, fx->admin, "/search?q=saltmere&kind=book");
	assert_contains(reply.body, own);
	assert_lacks(reply.body, ">In your library</h2>");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, path);
	assert_contains(reply.body, button);
	assert_contains(reply.body, "Open in Books</a>");
	assert_lacks(reply.body, "Open in your library");
	axis_test_reply_clear(&reply);

	own_file(fx, book);
	reply = get_as(fx, fx->admin, "/search?q=saltmere&kind=book");
	g_assert_cmpuint(reply.status, ==, 200);
	had = strstr(reply.body, ">In your library</h2>");
	rest = strstr(reply.body, ">Other books</h2>");
	orchard = strstr(reply.body, own);
	ledger = strstr(reply.body, others);
	g_assert_nonnull(had);
	g_assert_nonnull(rest);
	g_assert_nonnull(orchard);
	g_assert_nonnull(ledger);
	g_assert_true(had < orchard && orchard < rest && rest < ledger);
	assert_contains(reply.body, ">In library</span>");
	assert_csp_clean(reply.body);
	save_page("search-in-library.html", reply.body);
	axis_test_reply_clear(&reply);

	/* The title page: a button, and no link drawn as a badge. */
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, button);
	assert_contains(reply.body, "Open in your library</a>");
	assert_contains(reply.body, ">In library</span>");
	assert_lacks(reply.body, "<a class=\"film-mark");
	assert_csp_clean(reply.body);
	save_page("title-in-library.html", reply.body);
	axis_test_reply_clear(&reply);

	/* The book's page leads back to its card. */
	page = g_strdup_printf("/books/%" G_GINT64_FORMAT "?from=%%2Fsearch%%3Fq%%3Dsaltmere%%26kind%%3Dbook", book);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Back to the search results");
	{
		g_autofree gchar *card = g_strdup_printf("#title-%" G_GINT64_FORMAT "\"", orchard_title);

		assert_contains(reply.body, card);
	}
	axis_test_reply_clear(&reply);
}

/*
 * Spec (web-shell): A long description; Marks of emphasis; A hostile
 * description; A subtitle in the heading.  On the title page and on the
 * book's page the description opens the card, not the header.
 */
static void
test_description_pages(Fixture *fx, gconstpointer data)
{
	static const gchar *const cards[] = { "Details of this book", "About this book" };
	g_autofree gchar *title_page = NULL;
	g_autofree gchar *book_page = NULL;
	const gchar *paths[2];
	gint64 title;
	gint64 book;
	guint i;

	switch_books(fx, TRUE);
	title = find_paperback(fx);
	book = add_as_admin(fx, title);
	title_page = g_strdup_printf("/title/%" G_GINT64_FORMAT, title);
	book_page = g_strdup_printf("/books/%" G_GINT64_FORMAT, book);
	paths[0] = title_page;
	paths[1] = book_page;
	for (i = 0; i < G_N_ELEMENTS(paths); i++) {
		AxisTestReply reply = get_as(fx, fx->admin, paths[i]);

		/* Its title does not hold the subtitle: a line of its own.  And a
		 * short description has no fold. */
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "<p class=\"title-subtitle\">A Novel</p>");
		assert_contains(reply.body, "A harbour clerk finds a ledger");
		assert_lacks(reply.body, "description-fold");
		axis_test_reply_clear(&reply);
	}
	axis_test_db_exec(fx->t->db, "UPDATE meta_title SET title = 'The Saltmere Ledger: a novel', overview ="
		" '**A tide that has not come.** <script>alert(1)</script> *Odd* &amp; ' || repeat('made-up words ', 60)"
		" WHERE provider_id = 'OL9000001W'");
	for (i = 0; i < G_N_ELEMENTS(paths); i++) {
		AxisTestReply reply = get_as(fx, fx->admin, paths[i]);
		const gchar *card;
		const gchar *text;

		g_assert_cmpuint(reply.status, ==, 200);
		assert_lacks(reply.body, "title-subtitle");
		assert_lacks(reply.body, "title-overview");
		card = strstr(reply.body, cards[i]);
		g_assert_nonnull(card);
		text = strstr(card, "<p class=\"description-text\">");
		g_assert_nonnull(text);
		g_assert_true(strstr(card, "<details class=\"description-fold\">") < text);
		assert_contains(text, "<strong>A tide that has not come.</strong>");
		assert_contains(text, "<em>Odd</em>");
		assert_contains(text, "&lt;script&gt;alert(1)&lt;/script&gt;");
		assert_lacks(reply.body, "<script>alert");
		assert_lacks(reply.body, "**A tide");
		assert_csp_clean(reply.body);
		save_page(i == 0 ? "title-description.html" : "book-description.html", reply.body);
		axis_test_reply_clear(&reply);
	}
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
	assert_contains(reply.body, "<legend>Kind of folder (Books and Music only)</legend>");
	assert_contains(reply.body, "A library folder for Books is one of four kinds, and one for Music is one Axis keeps "
		"or an import folder. A folder that holds anything else is always one Axis keeps.");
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
	assert_contains(reply.body, "A library folder for Books is one of four kinds, and one for Music is one Axis keeps "
		"or an import folder.");
	assert_contains(reply.body, "An import folder: Axis takes the books or the music put here and files them");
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
 * the Import folder page with why, Choose the book, Try the import again and Dismiss;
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
		"copy of the book that Axis knows to be one, and the covers and other small files left in its folder, go to "
		"the recycle folder of the disk, and a folder left empty is removed. A file that it cannot match, a second "
		"copy that it does not know to be one, and a locked or broken file, stay here, and Axis lists them on this "
		"page.");
	assert_contains(reply.body, "It goes only while Axis sees the book&#39;s file on its disk and knows the copy to be "
		"a copy of it: the same bytes, or the same title, author and language that the file gives inside it, and not "
		"clearly longer; any other waits for you, and its card says why.");
	assert_contains(reply.body, "Where its books are filed");
	assert_contains(reply.body, "Ebook, any format");
	assert_contains(reply.body, "Add books that Books does not have yet");
	row = g_strdup_printf("id=\"item-%s\"", item);
	assert_contains(reply.body, row);
	assert_contains(reply.body, "<h3>&quot;Lantern Hours&quot; by Dee Nobody</h3><p class=\"help\">EPUB, 12.8\302\240KiB.</p>");
	assert_contains(reply.body, "<p class=\"import-path\">In the import folder inbox: lantern.epub</p>");
	assert_contains(reply.body, "Axis found no book that this file&#39;s ISBN, title and authors fit, or its folders&#39; "
		"names: choose its book.");
	choose = g_strdup_printf("href=\"/books/import-folder/%s/choose\"", item);
	assert_contains(reply.body, choose);
	assert_contains(reply.body, ">Try the import again</button>");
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
 * Force import.  A better format than the book's file has a Force import and
 * no way to try the import again, which could only end the same; it asks
 * first on a page that names the file, the file of the book that it
 * replaces, where that goes and for how long, and its button says what
 * happens.  Only an administrator's, with the CSRF token, and only for the
 * files as the page showed them.  Then the file is filed in place of the
 * other, and the page, the book's history and Recycled duplicates say so.
 * Names are text, whatever they hold.
 */
static void
test_import_folder_force(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) first = axis_test_books_epub("The Saltmere Ledger", "Ann Example", NULL, NULL, 12000, 'e');
	g_autoptr(GByteArray) better = axis_test_books_epub("The Saltmere Ledger", "Ann Example", NULL, NULL, 13000, 'f');
	g_autofree gchar *shelf = g_build_filename(fx->disk, "shelf", "Ann Example", "The Saltmere Ledger", NULL);
	g_autofree gchar *filed = g_build_filename(shelf, "The Saltmere Ledger - Ann Example.epub", NULL);
	g_autofree gchar *old = g_build_filename(shelf, "old <i>one<i>.mobi", NULL);
	g_autofree gchar *recycled = g_build_filename(fx->disk, ".axis-recycle", "shelf", "Ann Example",
		"The Saltmere Ledger", "old <i>one<i>.mobi", NULL);
	g_autofree gchar *path = g_build_filename(fx->disk, "inbox", "new <b>saltmere.epub", NULL);
	g_autofree gchar *item = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *book = NULL;
	g_autofree gchar *file = NULL;
	g_autofree gchar *into = NULL;
	g_autofree gchar *replaces = NULL;
	g_autofree gchar *form = NULL;
	AxisTestReply reply;
	gint64 offset = 0;
	guint i;

	(void)import_folders(fx);
	drop_book(fx, "first.epub", first);
	import_settle(fx, &offset);
	g_assert_true(g_file_test(filed, G_FILE_TEST_IS_REGULAR));
	/* The book's file, under a name and of a format that make the case. */
	g_assert_cmpint(g_rename(filed, old), ==, 0);
	axis_test_db_exec(fx->t->db, "UPDATE library_file SET rel_path = 'Ann Example/The Saltmere Ledger/old <i>one<i>.mobi'");
	axis_test_db_exec(fx->t->db, "UPDATE book_file SET format = 'mobi'");
	drop_book(fx, "new <b>saltmere.epub", better);
	import_settle(fx, &offset);
	item = axis_test_db_query(fx->t->db, "SELECT id FROM book_import_item WHERE state = 'duplicate'"
		" AND reason = 'better_format'");
	g_assert_nonnull(item);
	page = g_strdup_printf("/books/import-folder/%s/force", item);

	/* The list: Force import, and nothing to try again. */
	reply = get_as(fx, fx->admin, "/books/import-folder");
	g_assert_cmpuint(reply.status, ==, 200);
	{
		g_autofree gchar *link = g_strdup_printf("href=\"%s\">Force import</a>", page);

		assert_contains(reply.body, link);
	}
	assert_lacks(reply.body, "Try the import again");
	assert_contains(reply.body, "<h3>&quot;The Saltmere Ledger&quot; by Ann Example</h3>");
	assert_contains(reply.body, "In the import folder inbox: new &lt;b&gt;saltmere.epub</p>");
	assert_contains(reply.body, "The file stays here: select Force import to file it in place of the book&#39;s file, "
		"delete it if you do not want it, or dismiss it.");
	assert_contains(reply.body, "Force import asks first, then files this file in place of the file that its book has, "
		"which goes to the recycle folder of its disk.");
	assert_contains(reply.body, ">Delete this file</a>");
	assert_contains(reply.body, ">Dismiss</button>");
	assert_csp_clean(reply.body);
	save_page("import-folder-better.html", reply.body);
	axis_test_reply_clear(&reply);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "so it stays there: select Force import to file it in place of the book&#39;s file, "
		"delete it if you do not want it, or dismiss it");
	axis_test_reply_clear(&reply);

	/* The page that asks. */
	reply = get_as(fx, fx->viewer, page);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<h1>Force import</h1>");
	assert_contains(reply.body, "Axis never replaces a book&#39;s file by itself. Here you can have it done for this one "
		"file.");
	assert_contains(reply.body, "What is filed");
	assert_contains(reply.body, "<li>new &lt;b&gt;saltmere.epub (EPUB, ");
	assert_contains(reply.body, "), from the import folder inbox</li>");
	assert_contains(reply.body, "Axis files it into shelf as Ann Example/The Saltmere Ledger/The Saltmere Ledger - Ann "
		"Example.epub.");
	assert_contains(reply.body, "What it replaces");
	assert_contains(reply.body, "<li>Ann Example/The Saltmere Ledger/old &lt;i&gt;one&lt;i&gt;.mobi (MOBI, ");
	assert_contains(reply.body, "), in shelf</li>");
	assert_contains(reply.body, "Once the new file is filed, Axis moves this file to the recycle folder of its disk (");
	assert_contains(reply.body, "/.axis-recycle), and deletes it from there after 2 days. Until then you can put it back: "
		"open Duplicates, then Recycled duplicates.");
	assert_contains(reply.body, "The book stays in the library all the while: Axis searches for nothing, and the "
		"book&#39;s history says what replaced what.");
	assert_lacks(reply.body, "The EPUB copy that Axis made");
	assert_lacks(reply.body, "a place kept in");
	assert_contains(reply.body, ">Force import, and recycle the MOBI file</button>");
	assert_contains(reply.body, ">Keep the book&#39;s file</a>");
	assert_lacks(reply.body, "<b>saltmere");
	assert_lacks(reply.body, "<i>one");
	assert_csp_clean(reply.body);
	save_page("import-folder-force.html", reply.body);
	file = hidden_of(reply.body, "file");
	into = hidden_of(reply.body, "into");
	replaces = hidden_of(reply.body, "replaces");
	g_assert_nonnull(file);
	g_assert_nonnull(into);
	g_assert_nonnull(replaces);
	axis_test_reply_clear(&reply);
	form = g_strdup_printf("file=%s&into=%s&replaces=%s", file, into, replaces);

	/* Not a viewer's word, and not without the token. */
	reply = post_as(fx, fx->viewer, "/books", page, form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, NULL, page, form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	/* A form that is out of date, for either file or for the folder, and one
	 * that does not say what it is about: refused, with why. */
	{
		g_autofree gchar *file_other = stale_of(file);
		g_autofree gchar *replaces_other = stale_of(replaces);
		g_autofree gchar *forms[] = {
			g_strdup_printf("file=%s&into=%s&replaces=%s", file_other, into, replaces),
			g_strdup_printf("file=%s&into=%s&replaces=%s", file, into, replaces_other),
			g_strdup_printf("file=%s&into=9%s&replaces=%s", file, into, replaces),
			g_strdup_printf("file=%s&into=%s&replaces=%s%%2C%s", file, into, replaces, replaces)
		};
		const gchar *const bare[] = { "", "file=1:2:3:4:5&into=1", "file=x&into=1&replaces=1:2:3:4:5",
			"file=1:2:3:4:5&into=1&replaces=1:2:3" };

		for (i = 0; i < G_N_ELEMENTS(forms); i++) {
			reply = post_as(fx, fx->admin, page, page, forms[i]);
			g_assert_cmpuint(reply.status, ==, 400);
			assert_contains(reply.body, "Nothing is replaced");
			assert_contains(reply.body, "The page is out of date: the file, a file of its book or the folder it is filed "
				"into is not what the page showed any more. Axis moved nothing.");
			axis_test_reply_clear(&reply);
			if (i > 0)
				g_clear_pointer(&forms[i], g_free);
		}
		for (i = 0; i < G_N_ELEMENTS(bare); i++) {
			reply = post_as(fx, fx->admin, page, page, bare[i]);
			g_assert_cmpuint(reply.status, ==, 400);
			assert_contains(reply.body, "The form does not say which files it was about.");
			axis_test_reply_clear(&reply);
		}
	}
	import_settle(fx, &offset);
	g_assert_true(g_file_test(old, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(path, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_import_replace"), ==, 0);

	/* The word, and the next run. */
	reply = post_as(fx, fx->admin, page, page, form);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=forced");
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(old, G_FILE_TEST_IS_REGULAR));
	reply = get_as(fx, fx->admin, "/books/import-folder?done=forced");
	assert_contains(reply.body, "Axis files the file in place of its book&#39;s within a minute, and lists it under Moved "
		"in the last hour. If it cannot, the file waits here again, and says why.");
	assert_contains(reply.body, "No file waits for you.");
	axis_test_reply_clear(&reply);
	import_settle(fx, &offset);
	g_assert_false(g_file_test(old, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(path, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(filed, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(recycled, G_FILE_TEST_IS_REGULAR));
	reply = get_as(fx, fx->admin, "/books/import-folder");
	assert_contains(reply.body, "new &lt;b&gt;saltmere.epub, from inbox, into shelf as Ann Example/The Saltmere Ledger/The "
		"Saltmere Ledger - Ann Example.epub.");
	assert_contains(reply.body, "In place of Ann Example/The Saltmere Ledger/old &lt;i&gt;one&lt;i&gt;.mobi (MOBI), which "
		"is in the recycle folder of its disk. The Duplicates page lists it under Recycled duplicates.");
	assert_csp_clean(reply.body);
	save_page("import-folder-forced.html", reply.body);
	axis_test_reply_clear(&reply);
	/* Its row after a stop, or with a disk that keeps it. */
	axis_test_db_exec(fx->t->db, "UPDATE book_import_replace SET state = 'asked', note = 'The disk <u>is away.'");
	reply = get_as(fx, fx->admin, "/books/import-folder");
	assert_contains(reply.body, "(MOBI), which Axis still has to move to the recycle folder of its disk. The disk "
		"&lt;u&gt;is away.");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE book_import_replace SET state = 'left', note = 'It changed.'");
	reply = get_as(fx, fx->admin, "/books/import-folder");
	assert_contains(reply.body, "(MOBI), which Axis did not move to the recycle folder. It changed.");
	axis_test_reply_clear(&reply);

	/* The book's history, and the way back. */
	book = axis_test_db_query(fx->t->db, "SELECT '/books/' || id FROM book");
	reply = get_as(fx, fx->admin, book);
	assert_contains(reply.body, "Filed from the import folder inbox (new &lt;b&gt;saltmere.epub) into shelf as ");
	assert_contains(reply.body, "): root chose Force import on the Import folder page.");
	assert_contains(reply.body, "In library");
	axis_test_reply_clear(&reply);
	/* Asked again: it waits no more. */
	reply = post_as(fx, fx->admin, "/books/import-folder", page, form);
	g_assert_cmpuint(reply.status, ==, 404);
	assert_contains(reply.body, "That file no longer waits in an import folder.");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	axis_books_import_folder_test_clock(0);
}

/* The import folder's settings, by the database. */
static void
import_cleans_up(
	Fixture  *fx,
	gboolean  on
){
	axis_test_db_exec(fx->t->db, on ? "UPDATE book_import_folder SET cleanup = true" :
		"UPDATE book_import_folder SET cleanup = false");
}

static void
retention(
	Fixture     *fx,
	const gchar *value
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_RETENTION, value, &error));
	g_assert_no_error(error);
}

/*
 * Force import when other files wait for the same book: the page that asks
 * names each one that goes to the recycle folder because of this one, and for
 * how long, and says of the others that they stay, and why.  A file whose
 * Force import a stop left in the middle says on its card what Axis waits
 * for, with nothing to select; its book is not removed meanwhile.  And what
 * the pages promise holds when recycled files are kept for no time.
 */
static void
test_import_folder_force_others(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) first = axis_test_books_epub("The Saltmere Ledger", "Ann Example", NULL, NULL, 12000, 'e');
	g_autoptr(GByteArray) better = axis_test_books_epub("The Saltmere Ledger", "Ann Example", NULL, NULL, 13000, 'f');
	g_autoptr(GByteArray) second = axis_test_books_epub("The Saltmere Ledger", "Ann Example", NULL, NULL, 14000, 'g');
	g_autoptr(GByteArray) third = axis_test_books_epub("The Saltmere Ledger", "Ann Example", NULL, NULL, 15000, 'h');
	g_autofree gchar *item = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *card = NULL;
	g_autofree gchar *remove = NULL;
	AxisTestReply reply;
	gint64 offset = 0;

	(void)import_folders(fx);
	drop_book(fx, "first.epub", first);
	import_settle(fx, &offset);
	axis_test_db_exec(fx->t->db, "UPDATE book_file SET format = 'mobi'");
	drop_book(fx, "new.epub", better);
	import_settle(fx, &offset);
	item = axis_test_db_query(fx->t->db, "SELECT id FROM book_import_item WHERE path = 'new.epub'");
	page = g_strdup_printf("/books/import-folder/%s/force", item);

	/* No other file waits: nothing is said of any. */
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "What else waits for this book");
	axis_test_reply_clear(&reply);

	/* One that goes with this one, and how long it is kept. */
	drop_book(fx, "a <b>second.epub", second);
	import_settle(fx, &offset);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "What else waits for this book");
	assert_contains(reply.body, "<li>a &lt;b&gt;second.epub (EPUB, ");
	assert_contains(reply.body, "), in the import folder inbox</li>");
	assert_contains(reply.body, "Once the new file is filed, Axis takes this file for a second copy of the book, moves it "
		"to the recycle folder of its disk, and deletes it from there after 2 days. To keep it, move it out of the import "
		"folder first.");
	assert_lacks(reply.body, "wait on:");
	assert_lacks(reply.body, "<b>second");
	assert_csp_clean(reply.body);
	save_page("import-folder-force-others.html", reply.body);
	axis_test_reply_clear(&reply);

	/* Two, of which one would wait on: a better format than the new file. */
	drop_book(fx, "third.epub", third);
	import_settle(fx, &offset);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "Axis takes these files for second copies of the book, moves them to the recycle folder of "
		"their disks, and deletes them from there after 2 days. To keep one of them, move that one out of the import "
		"folder first.");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET format = 'azw3' WHERE path IN ('new.epub',"
		" 'a <b>second.epub')");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "Axis takes this file for a second copy of the book");
	assert_contains(reply.body, "These stay in the import folder, and wait on:");
	assert_contains(reply.body, "<li>third.epub (EPUB, ");
	assert_contains(reply.body, "), in the import folder inbox: the folder&#39;s format profile names its format before "
		"the new file&#39;s</li>");
	axis_test_reply_clear(&reply);

	/* Kept for no time. */
	retention(fx, "0");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "Once the new file is filed, Axis takes this file for a second copy of the book, and moves "
		"it to the recycle folder of its disk, which keeps nothing now (import.recycle_retention is 0): it is deleted for "
		"good at the next clean-up, within the hour, and cannot be brought back. To keep it, move it out of the import "
		"folder first.");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/books/import-folder?done=forced");
	assert_contains(reply.body, "Axis files the file in place of its book&#39;s within a minute, and the book&#39;s "
		"history says so. If it cannot, the file waits here again, and says why.");
	assert_lacks(reply.body, "and lists it under Moved in the last hour");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/books/import-folder?done=chosen");
	assert_contains(reply.body, "The book is chosen. Axis files the file within a minute, and the book&#39;s history says "
		"so.");
	axis_test_reply_clear(&reply);
	retention(fx, "172800");

	/* Clean up after filing off: they stay, and nothing says that one goes. */
	import_cleans_up(fx, FALSE);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "These also wait for the book. They stay in the import folder, and wait on:");
	assert_contains(reply.body, "<li>a &lt;b&gt;second.epub (");
	assert_contains(reply.body, "), in the import folder inbox: Clean up after filing is off for that folder</li>");
	assert_lacks(reply.body, "for a second copy of the book");
	axis_test_reply_clear(&reply);

	/* One that waits in the middle of its Force import. */
	axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET state = 'placing', token = gen_random_uuid(), reason ="
		" 'force_waits', reason_text = 'Axis waits for the folder /srv/<u>x, which is not there now.' WHERE path ="
		" 'new.epub'");
	reply = get_as(fx, fx->admin, "/books/import-folder");
	assert_contains(reply.body, "Axis waits for the folder /srv/&lt;u&gt;x, which is not there now.");
	card = g_strdup_printf("/books/import-folder/%s/", item);
	assert_lacks(reply.body, card);
	assert_csp_clean(reply.body);
	save_page("import-folder-force-waits.html", reply.body);
	axis_test_reply_clear(&reply);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "Axis stopped while it put this file in the place of its book&#39;s file, and waits before "
		"it goes on: the page says for what");
	axis_test_reply_clear(&reply);
	remove = axis_test_db_query(fx->t->db, "SELECT '/books/' || id || '/remove' FROM book");
	reply = post_as(fx, fx->admin, "/books", remove, "confirm=yes");
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Not removed");
	assert_contains(reply.body, "Axis is moving a file of an import folder to this book now, and what says where the files "
		"are would go with the book. Axis finishes that within a minute or two, unless the Import folder page says what it "
		"waits for: once it has finished, try again.");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 1);
	axis_books_import_folder_test_clock(0);
}

/* The card of @path's file, from its heading to the next card's. */
static gchar *
card_of(
	Fixture     *fx,
	const gchar *html,
	const gchar *path
){
	g_autofree gchar *sql = g_strdup_printf("SELECT 'id=\"item-' || id || '\"' FROM book_import_item WHERE path = '%s'"
		" ORDER BY id DESC LIMIT 1", path);
	g_autofree gchar *id = axis_test_db_query(fx->t->db, sql);
	const gchar *start;
	const gchar *end;

	g_assert_nonnull(id);
	start = strstr(html, id);
	g_assert_nonnull(start);
	end = strstr(start + 1, "id=\"item-");
	return end != NULL ? g_strndup(start, (gsize)(end - start)) : g_strdup(start);
}

/* That @html holds each of the words @..., in this order (a NULL ends them). */
static void G_GNUC_NULL_TERMINATED
assert_in_order(
	const gchar *html,
	...
){
	const gchar *at = html;
	const gchar *words;
	va_list args;

	va_start(args, html);
	while ((words = va_arg(args, const gchar *)) != NULL) {
		at = strstr(at, words);
		if (at == NULL)
			g_error("\"%s\" is missing, or not in its place, in:\n%s", words, html);
		at += strlen(words);
	}
	va_end(args);
}

/*
 * Section 20 of the tasks: the card of a file that waits says which book it
 * is, or what is odd about it, to a person who has never seen the file: what
 * it says it is, or its name; its format, size and length, and that it is long
 * for one novel; why it waits; what is in it, closed; each book offered with
 * why it is and what Axis knows of it; and its whole path, small.  What a file
 * says is text.  No provider is asked for the page.  Choose the book opens
 * with the search for the file's title done.
 */
static void
test_import_folder_cards(Fixture *fx, gconstpointer data)
{
	static const gchar nav[] = "<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\">"
		"<body><nav epub:type=\"toc\"><ol><li><a href=\"a\">Harbor One</a></li><li><a href=\"b\">Harbor &lt;b&gt;Two</a>"
		"</li><li><a href=\"c\">Harbor Three</a></li></ol></nav></body></html>";
	/* (A title, then an ISBN beside it: the paperback's of the ledger.) */
	static const gchar title[] = "Harbor &lt;i&gt;Nights: Novels 1-3</dc:title><dc:identifier>urn:isbn:"
		AXIS_TEST_BOOKS_PAPERBACK "</dc:identifier><dc:title>x";
	static const gchar *const omnibus = "Top 100 Tales/Ann Example - [SALTMERE 07] - Harbor <u>One.epub";
	g_autofree gchar *text = g_strnfill(1800 * (gsize)AXIS_BOOK_FILE_PAGE_BYTES, 'a');
	g_autofree gchar *folder = g_build_filename(fx->disk, "inbox", "Top 100 Tales", NULL);
	AxisTestEpubPart parts[] = {
		{ "OEBPS/nav.xhtml", "application/xhtml+xml", "nav", FALSE, FALSE, nav, 0 },
		{ "OEBPS/one.xhtml", "application/xhtml+xml", NULL, TRUE, FALSE, text, 0 }
	};
	g_autoptr(GByteArray) ledger = axis_test_books_epub("The Saltmere Ledger", "Ann Example", NULL, NULL, 12000, 'p');
	g_autoptr(GByteArray) orchard = axis_test_books_epub("A Quiet Orchard", "Bo Sample", NULL, NULL, 12000, 's');
	g_autoptr(GByteArray) novels = axis_test_epub_build(title, NULL, parts, G_N_ELEMENTS(parts), NULL);
	g_autoptr(GByteArray) slip = axis_test_books_epub("Tidewater Almanack", "Cy Placeholder", NULL, NULL, 12000, 'q');
	g_autoptr(GByteArray) nothing = axis_test_books_epub(NULL, "Ann Example", NULL, NULL, 12000, 'r');
	g_autofree gchar *item = NULL;
	g_autofree gchar *choose = NULL;
	AxisTestReply reply;
	gint64 offset = 0;
	guint asked;

	(void)import_folders(fx);
	drop_book(fx, "ledger.epub", ledger);
	drop_book(fx, "orchard.epub", orchard);
	import_settle(fx, &offset);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_file"), ==, 2);
	/* (Another book's, of another format.) */
	axis_test_db_exec(fx->t->db, "UPDATE book_file SET format = 'mobi' WHERE said_title = 'A Quiet Orchard'");
	axis_test_db_exec(fx->t->db, "WITH s AS (INSERT INTO meta_book_series (name) VALUES ('Saltmere <Cycle>') RETURNING id)"
		" INSERT INTO meta_book_series_member (series_id, title_id, position, main) SELECT s.id, b.title_id, '3', true"
		" FROM s, book b JOIN meta_title t ON t.id = b.title_id WHERE t.title = 'The Saltmere Ledger'");
	g_assert_cmpint(g_mkdir(folder, 0755), ==, 0);
	drop_book(fx, omnibus, novels);
	drop_book(fx, "slip.epub", slip);
	drop_book(fx, "scan <i>1.epub", nothing);
	import_settle(fx, &offset);

	asked = axis_test_plex_n_requests(fx->ol->api);
	reply = get_as(fx, fx->admin, "/books/import-folder");
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->ol->api), ==, asked);
	{
		g_autofree gchar *card = card_of(fx, reply.body, omnibus);

		assert_in_order(card, "<h3>&quot;Harbor &lt;i&gt;Nights: Novels 1-3&quot; by Ann Example</h3>",
			"<p class=\"help\">EPUB, 3.7\302\240MiB, about 1,800 pages, ISBN " AXIS_TEST_BOOKS_PAPERBACK ". That is long for one "
			"novel: it may hold several books.</p>", "The file&#39;s ISBN is that of another book than the file says it is, so "
			"Axis does not trust the ISBN: choose the book it is.</p>", "<details class=\"import-inside\"><summary>What is in "
			"it</summary><ul><li>Harbor One</li><li>Harbor &lt;b&gt;Two</li><li>Harbor Three</li></ul></details>",
			"The Saltmere Ledger by Ann Example</span>", ">File it as this book</button>", "<p class=\"help\">The ISBN in the "
			"file is this book&#39;s. From 2019; Saltmere &lt;Cycle&gt;, book 3; in Books, with an EPUB.</p>",
			"<p class=\"import-path\">In the import folder inbox: Top 100 Tales/Ann Example - [SALTMERE 07] - Harbor "
			"&lt;u&gt;One.epub</p>", ">Choose the book</a>", NULL);
		assert_lacks(card, "Dismiss leaves");
	}
	{
		g_autofree gchar *card = card_of(fx, reply.body, "slip.epub");

		assert_in_order(card, "<h3>&quot;Tidewater Almanack&quot; by Cy Placeholder</h3>", "EPUB, 12.8\302\240KiB.</p>",
			"the one offered comes close. Choose it if it is the book.</p>", "Tidewater Almanac by Cy Placeholder</span>",
			"<p class=\"help\">Its title differs from the file&#39;s by a letter or two.</p>",
			"In the import folder inbox: slip.epub</p>", NULL);
		assert_lacks(card, "What is in it");
		assert_lacks(card, "pages");
		assert_lacks(card, "in Books");
	}
	{
		g_autofree gchar *card = card_of(fx, reply.body, "scan <i>1.epub");

		assert_in_order(card, "<h3>scan &lt;i&gt;1.epub</h3>", "EPUB, 12.7\302\240KiB. The file gives no title, only its author, Ann "
			"Example.</p>", "In the import folder inbox: scan &lt;i&gt;1.epub</p>", NULL);
	}
	/* What the buttons do is said once. */
	assert_in_order(reply.body, "Waiting for you</h2>", "Dismiss leaves the file where it is", "id=\"item-", NULL);
	assert_lacks(strstr(reply.body, "id=\"item-"), "Dismiss leaves the file where it is");
	assert_lacks(reply.body, "<i>Nights");
	assert_lacks(reply.body, "<b>Two");
	assert_lacks(reply.body, "<u>One");
	assert_csp_clean(reply.body);
	save_page("import-folder-cards.html", reply.body);
	axis_test_reply_clear(&reply);

	/* Below the length that is told of, and for a file that waited before
	 * Axis looked inside: neither the words nor the contents. */
	axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET pages = 1400, contents = NULL WHERE pages IS NOT NULL");
	axis_test_db_exec(fx->t->db, "UPDATE book_file SET format = 'mobi' WHERE said_title = 'The Saltmere Ledger'");
	reply = get_as(fx, fx->admin, "/books/import-folder");
	assert_contains(reply.body, ", about 1,400 pages, ISBN");
	assert_contains(reply.body, "book 3; in Books, with a MOBI.</p>");
	assert_lacks(reply.body, "That is long for one novel");
	assert_lacks(reply.body, "What is in it");
	axis_test_reply_clear(&reply);

	/* The ISBN's book is known by the provider's answer too, for a provider
	 * may give an edition with another of its ISBNs. */
	axis_test_db_exec(fx->t->db, "UPDATE meta_book_edition SET isbn13 = NULL, isbn10 = NULL");
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_search (provider, kind, lookup, query, year, result_ids) SELECT"
		" 'openlibrary', 'book', 'find', 'isbn:" AXIS_TEST_BOOKS_PAPERBACK "', 0, ARRAY[id] FROM meta_title WHERE title ="
		" 'The Saltmere Ledger'");
	reply = get_as(fx, fx->admin, "/books/import-folder");
	assert_contains(reply.body, "The ISBN in the file is this book&#39;s.");
	axis_test_reply_clear(&reply);

	/* Books has the book, whose file is gone from its disk. */
	axis_test_db_exec(fx->t->db, "UPDATE library_file SET state = 'missing', missing_at = now(), suspected_at = now(),"
		" suspected_scan_id = 1");
	reply = get_as(fx, fx->admin, "/books/import-folder");
	assert_contains(reply.body, "; in Books, with no file.</p>");
	axis_test_reply_clear(&reply);

	/* Choose the book: searched by the title, not by the ISBN, which is
	 * another book's. */
	item = axis_test_db_query(fx->t->db, "SELECT id FROM book_import_item WHERE reason = 'isbn_differs'");
	choose = g_strdup_printf("/books/import-folder/%s/choose", item);
	reply = get_as(fx, fx->admin, choose);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "name=\"q\" value=\"Harbor <i>Nights: Novels 1-3 Ann Example\"");
	assert_contains(reply.body, "Tidewater Almanac");
	assert_contains(reply.body, ">File it as this book</button>");
	axis_test_reply_clear(&reply);
	axis_books_import_folder_test_clock(0);
}

/* "Try the import again" is offered only for a file whose import can end
 * another way: by what the file waits for. */
static void
test_import_folder_try_again(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *state;
		const gchar *reason;
		gboolean     offered;
	} cases[] = {
		{ "waiting", "no_book", TRUE }, { "waiting", "several", TRUE }, { "waiting", "isbn_differs", TRUE },
		{ "waiting", "folder_differs", TRUE }, { "waiting", "folder_alike", TRUE }, { "waiting", "not_added", TRUE },
		{ "waiting", "cannot_move", TRUE },
		{ "waiting", "changed", TRUE }, { "waiting", "copy_differs", TRUE }, { "waiting", "copy_failed", TRUE },
		{ "waiting", "dest_unwritable", TRUE }, { "waiting", "name_taken", TRUE }, { "waiting", "lost", TRUE },
		{ "waiting", "failed", TRUE }, { "identifying", "provider", TRUE }, { "identifying", "failed", TRUE },
		{ "refused", "broken", TRUE }, { "refused", "too_large", TRUE }, { "refused", "format_not_taken", TRUE },
		{ "duplicate", "has_file", TRUE }, { "duplicate", "better_format", TRUE }, { "duplicate", "force_failed", TRUE },
		{ "waiting", "no_destination", FALSE }, { "waiting", "too_many", FALSE }, { "refused", "locked", FALSE },
		{ "refused", "not_format", FALSE }, { "refused", "too_small", FALSE }
	};
	g_autoptr(GByteArray) epub = axis_test_books_epub("Lantern Hours", "Dee Nobody", NULL, NULL, 12000, 'g');
	AxisTestReply reply;
	gint64 offset = 0;
	guint i;

	(void)import_folders(fx);
	drop_book(fx, "lantern.epub", epub);
	import_settle(fx, &offset);
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *sql = g_strdup_printf("UPDATE book_import_item SET state = '%s', reason = '%s'", cases[i].state,
			cases[i].reason);

		axis_test_db_exec(fx->t->db, sql);
		reply = get_as(fx, fx->admin, "/books/import-folder");
		assert_contains(reply.body, "<h3>&quot;Lantern Hours&quot; by Dee Nobody</h3>");
		if ((strstr(reply.body, ">Try the import again</button>") != NULL) != cases[i].offered)
			g_error("%s %s: the import can%s be tried again", cases[i].state, cases[i].reason, cases[i].offered ? "" :
				"not");
		/* (Its book has no file, or there is none: nothing to replace.) */
		assert_lacks(reply.body, ">Force import</a>");
		assert_lacks(reply.body, ">Try again</button>");
		axis_test_reply_clear(&reply);
	}
	/* Two files of one folder that say nothing, which Axis cannot tell apart
	 * (attack on Books, part A, finding 1c): the book is offered on the card
	 * of each, to be filed with one click. */
	axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET state = 'waiting', reason = 'folder_alike',"
		" reason_text = 'This file and part 2.pdf, in the same folder, give no title of their own.',"
		" candidates = (SELECT jsonb_build_array(jsonb_build_object('t', id, 'l', 'Tidewater Almanac by Cy Placeholder'))"
		" FROM meta_title WHERE kind = 'book' ORDER BY id LIMIT 1)");
	reply = get_as(fx, fx->admin, "/books/import-folder");
	assert_contains(reply.body, "This file and part 2.pdf, in the same folder, give no title of their own.");
	assert_contains(reply.body, ">File it as this book</button>");
	assert_contains(reply.body, ">Try the import again</button>");
	axis_test_reply_clear(&reply);
	/* A file that says nothing, whose name and folder name no book: there is
	 * nothing to look for; when its folders or its own name do, there is. */
	axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET state = 'waiting', reason = 'no_book', said_title = NULL,"
		" said_authors = NULL, said_isbn = NULL");
	reply = get_as(fx, fx->admin, "/books/import-folder");
	assert_lacks(reply.body, ">Try the import again</button>");
	assert_contains(reply.body, ">Choose the book</a>");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET path = 'Dee Nobody/Lantern Hours/x.epub'");
	reply = get_as(fx, fx->admin, "/books/import-folder");
	assert_contains(reply.body, ">Try the import again</button>");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->t->db, "UPDATE book_import_item SET path = 'Dee Nobody - [SALTMERE 02] - Lantern Hours.epub'");
	reply = get_as(fx, fx->admin, "/books/import-folder");
	assert_contains(reply.body, ">Try the import again</button>");
	axis_test_reply_clear(&reply);
	axis_books_import_folder_test_clock(0);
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

/* ── Followed series and authors (stages 4 and 5) ───────────────── */

/* Signed in to Hardcover, the first book of "Saltmere Cycle" added as the
 * Add page does it, by its ISBN; returns the book's id.  Its series and its
 * author are then known, with Hardcover's keys. */
static gint64
add_ledger_from_hardcover(Fixture *fx)
{
	g_autofree gchar *title = NULL;
	g_autofree gchar *form = NULL;
	AxisTestReply reply;
	gint64 book;

	switch_books(fx, TRUE);
	axis_test_hardcover_sign_in(fx->hc, fx->meta);
	reply = get_as(fx, fx->admin, "/books/add?q=978-0-00-000001-9");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Hardcover: Book details and covers from Hardcover.");
	axis_test_reply_clear(&reply);
	title = axis_test_db_query(fx->t->db, "SELECT id FROM meta_title WHERE provider = 'hardcover' AND"
		" provider_id = '9100001'");
	g_assert_nonnull(title);
	form = g_strdup_printf("profile=0&root=0&monitored=yes&title=%s", title);
	reply = post_as(fx, fx->admin, "/books/add", "/books", form);
	g_assert_cmpuint(reply.status, ==, 303);
	book = g_ascii_strtoll(axis_test_reply_header(&reply, "Location") + strlen("/books/"), NULL, 10);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(book, >, 0);
	return book;
}

static gint64
series_id(Fixture *fx)
{
	return query_int(fx, "SELECT series_id FROM meta_book_series_key WHERE scheme = 'hardcover' AND value = '7100001'");
}

static gint64
ann_id(Fixture *fx)
{
	return query_int(fx, "SELECT author_id FROM meta_book_author_key WHERE scheme = 'hardcover' AND value = '8100001'");
}

/* The book of the Hardcover work @work, or 0. */
static gint64
book_of(
	Fixture     *fx,
	const gchar *work
){
	g_autofree gchar *sql = g_strdup_printf("SELECT coalesce((SELECT b.id FROM book b JOIN meta_title t ON t.id ="
		" b.title_id WHERE t.provider = 'hardcover' AND t.provider_id = '%s'), 0)", work);

	return query_int(fx, sql);
}

static gint64
work_of(
	Fixture     *fx,
	const gchar *work
){
	g_autofree gchar *sql = g_strdup_printf("SELECT id FROM meta_title WHERE provider = 'hardcover' AND provider_id ="
		" '%s'", work);

	return query_int(fx, sql);
}

/* The tag of the element whose id is @id in @body, whatever the order of
 * its attributes; it must be there. */
static gchar *
tag_of(
	const gchar *body,
	const gchar *id
){
	g_autofree gchar *needle = g_strdup_printf(" id=\"%s\"", id);
	const gchar *at = body != NULL ? strstr(body, needle) : NULL;
	const gchar *start;
	const gchar *end;

	if (at == NULL)
		g_error("no element with the id %s in:\n%s", id, body != NULL ? body : "(null)");
	for (start = at; start > body && *start != '<'; start--)
		;
	end = strchr(at, '>');
	g_assert_nonnull(end);
	return g_strndup(start, (gsize)(end - start + 1));
}

/* The element @id has each of the attributes @...: "checked=\"checked\"". */
static void
assert_tag(
	const gchar *body,
	const gchar *id,
	...
){
	g_autofree gchar *tag = tag_of(body, id);
	const gchar *attribute;
	va_list args;

	va_start(args, id);
	while ((attribute = va_arg(args, const gchar *)) != NULL) {
		if (g_str_has_prefix(attribute, "!"))
			assert_lacks(tag, attribute + 1);
		else
			assert_contains(tag, attribute);
	}
	va_end(args);
}

static guint
hardcover_queries(Fixture *fx)
{
	return axis_test_hardcover_count(fx->hc, &fx->hc->queries);
}

/* The follows that are due, read again as the job does. */
static AxisBooksFollowsReport
refresh_due(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	AxisBooksFollowsReport report;

	axis_test_db_exec(fx->t->db, "UPDATE book_follow SET next_refresh_at = now() - interval '1 minute'");
	g_assert_true(axis_books_follows_refresh(fx->books, NULL, &report, &error));
	g_assert_no_error(error);
	return report;
}

static void
set_later(
	Fixture  *fx,
	gboolean  later
){
	g_mutex_lock(&fx->hc->lock);
	fx->hc->later = later;
	g_mutex_unlock(&fx->hc->lock);
}

/* Follows "Saltmere Cycle" from its form, "Only main books" ticked; returns
 * the follow's id. */
static gint64
follow_cycle(Fixture *fx)
{
	g_autofree gchar *path = g_strdup_printf("/books/series/follow?series=%" G_GINT64_FORMAT, series_id(fx));
	g_autofree gchar *form = g_strdup_printf("series=%" G_GINT64_FORMAT "&profile=0&root=0&main_only=yes",
		series_id(fx));
	AxisTestReply reply = post_as(fx, fx->admin, path, "/books/series/follow", form);
	const gchar *location;
	gint64 follow;

	g_assert_cmpuint(reply.status, ==, 303);
	location = axis_test_reply_header(&reply, "Location");
	follow = query_int(fx, "SELECT id FROM book_follow WHERE kind = 'series'");
	{
		g_autofree gchar *own = g_strdup_printf("/books/follows/%" G_GINT64_FORMAT "?done=followed", follow);

		g_assert_cmpstr(location, ==, own);
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow WHERE started_at IS NOT NULL AND pending_listed IS"
		" NULL"), >=, 1);
	axis_test_reply_clear(&reply);
	return follow;
}

/*
 * Spec (books): A series of four.  Followed from the first book's page,
 * the books at places 1, 2 and 3 are Axis's (the first was already, and is
 * not added again), and the novella at 2.5 and the omnibus are listed on the
 * Series page as not taken, each with its reason.  One question to
 * Hardcover.  A viewer sees the page and may not follow; a series is
 * followed once; ending the follow with "Also remove the books it added
 * that have no file" removes those two, and not the first book.
 */
static void
test_series_four(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = NULL;
	g_autofree gchar *form_path = NULL;
	g_autofree gchar *text = NULL;
	gint64 ledger = add_ledger_from_hardcover(fx);
	AxisTestReply reply;
	gint64 follow;
	guint asked;

	/* The book's page offers to follow its series and its author. */
	page = g_strdup_printf("/books/%" G_GINT64_FORMAT, ledger);
	form_path = g_strdup_printf("/books/series/follow?series=%" G_GINT64_FORMAT, series_id(fx));
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	text = g_strdup_printf("<span>The series Saltmere Cycle: </span><a href=\"%s\">Follow this series</a>", form_path);
	assert_contains(reply.body, text);
	g_free(text);
	text = g_strdup_printf("<span>The author Ann Example: </span><a href=\"/books/authors/follow?author=%"
		G_GINT64_FORMAT "\">Follow this author</a>", ann_id(fx));
	assert_contains(reply.body, text);
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, page);
	assert_lacks(reply.body, "Follow this series");
	axis_test_reply_clear(&reply);

	/* The form: profile, folder, "Only main books" ticked. */
	reply = get_as(fx, fx->admin, form_path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Follow the series Saltmere Cycle");
	assert_contains(reply.body, "Format profile of the books it adds");
	assert_contains(reply.body, "Library folder of the books it adds");
	assert_tag(reply.body, "follow-main-only", "name=\"main_only\"", "value=\"yes\"", "checked=\"checked\"", NULL);
	assert_contains(reply.body, ">Only main books</label>");
	assert_csp_clean(reply.body);
	save_page("series-follow.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, form_path);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_free(text);
	text = g_strdup_printf("series=%" G_GINT64_FORMAT "&profile=0&root=0&main_only=yes", series_id(fx));
	reply = post_as(fx, fx->viewer, "/books", "/books/series/follow", text);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow"), ==, 0);

	asked = hardcover_queries(fx);
	follow = follow_cycle(fx);
	g_assert_cmpuint(hardcover_queries(fx), ==, asked + 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 3);
	g_assert_cmpint(book_of(fx, "9100001"), ==, ledger);
	g_assert_cmpint(book_of(fx, "9100002"), >, 0);
	g_assert_cmpint(book_of(fx, "9100003"), >, 0);
	g_assert_cmpint(book_of(fx, "9100005"), ==, 0);
	g_assert_cmpint(book_of(fx, "9100004"), ==, 0);
	g_free(text);
	text = g_strdup_printf("SELECT count(*) FROM book WHERE follow_id = %" G_GINT64_FORMAT " AND added_how = 'series'"
		" AND monitored", follow);
	g_assert_cmpint(query_int(fx, text), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book WHERE follow_id IS NULL"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow_work WHERE state = 'skipped'"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_event WHERE kind = 'followed' AND by_user = 'root'"), ==,
		1);

	/* The Series page: the follow, each book with its place and state, and
	 * why the two were not taken. */
	reply = get_as(fx, fx->admin, "/books/series?done=followed");
	g_assert_cmpuint(reply.status, ==, 200);
	g_free(text);
	text = g_strdup_printf("id=\"follow-%" G_GINT64_FORMAT "\"", follow);
	assert_contains(reply.body, text);
	assert_contains(reply.body, "Followed. The list below says which books Axis added, and why it left any out.");
	assert_contains(reply.body, "The Brinewater Oath");
	assert_contains(reply.body, "A Saltmere Interlude");
	assert_contains(reply.body, "Its place is 2.5, between the series&#39; main books, so it is not one of them.");
	assert_contains(reply.body, "A compilation of books 1-3, not a main book of the series.");
	assert_contains(reply.body, "The main books: each with a whole number in the series, not a compilation");
	assert_contains(reply.body, ">Read it again now</button>");
	assert_contains(reply.body, ">Also remove the books it added that have no file</label>");
	assert_contains(reply.body, "No book in Books is in a series that you do not follow.");
	assert_csp_clean(reply.body);
	save_page("series.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/books/series");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "A Saltmere Interlude");
	assert_no_action(reply.body);
	axis_test_reply_clear(&reply);

	/* A book it added says so on its page. */
	g_free(page);
	page = g_strdup_printf("/books/%" G_GINT64_FORMAT, book_of(fx, "9100002"));
	reply = get_as(fx, fx->admin, page);
	g_free(text);
	text = g_strdup_printf("<span>The follow of the series Saltmere Cycle. </span><a href=\"/books/follows/%"
		G_GINT64_FORMAT "\">Open the follow</a>", follow);
	assert_contains(reply.body, text);
	g_free(text);
	text = g_strdup_printf("<span>The series Saltmere Cycle: followed. </span><a href=\"/books/follows/%"
		G_GINT64_FORMAT "\">Open its follow</a>", follow);
	assert_contains(reply.body, text);
	axis_test_reply_clear(&reply);

	/* Its own page, where the links go. */
	g_free(page);
	page = g_strdup_printf("/books/follows/%" G_GINT64_FORMAT, follow);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The followed series Saltmere Cycle");
	assert_contains(reply.body, "A Saltmere Interlude");
	assert_contains(reply.body, ">Read it again now</button>");
	assert_contains(reply.body, "name=\"kind\" value=\"series\"");
	assert_csp_clean(reply.body);
	save_page("follow.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_no_action(reply.body);
	axis_test_reply_clear(&reply);

	/* Followed once. */
	reply = get_as(fx, fx->admin, form_path);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "You follow this series already.");
	g_free(text);
	text = g_strdup_printf("href=\"/books/follows/%" G_GINT64_FORMAT "\"", follow);
	assert_contains(reply.body, text);
	axis_test_reply_clear(&reply);
	g_free(text);
	text = g_strdup_printf("series=%" G_GINT64_FORMAT "&profile=0&root=0&main_only=yes", series_id(fx));
	reply = post_as(fx, fx->admin, "/books/series", "/books/series/follow", text);
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 3);

	/* Ended, with the books it added that have no file. */
	g_free(page);
	page = g_strdup_printf("/books/follows/%" G_GINT64_FORMAT "/remove", follow);
	reply = post_as(fx, fx->admin, "/books/series", page, "books=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=unfollowed");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 1);
	g_assert_cmpint(book_of(fx, "9100001"), ==, ledger);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_event WHERE kind = 'unfollowed' AND text LIKE"
		" '%removed 2 books it added%'"), ==, 1);
	reply = get_as(fx, fx->admin, "/books/series");
	assert_contains(reply.body, "You follow no series yet.");
	assert_contains(reply.body, "Follow this series</a>");
	axis_test_reply_clear(&reply);
	(void)data;
}

/*
 * Spec (books): A book published later.  Hardcover lists a fourth book of
 * the followed series, first published in 2090: the next refresh adds it,
 * Not out yet, and its history says the series' follow added it.  Reading
 * again adds nothing twice, does not bring back a book a person removed nor
 * watch again one a person stopped; a book Hardcover no longer lists stays,
 * and its page says so; a follow whose reads fail three times in a row is a
 * notice that links to it.
 */
static void
test_series_published_later(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisBookFacts) facts = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *text = NULL;
	AxisBooksFollowsReport report;
	AxisTestReply reply;
	gint64 follow;
	gint64 reckoning;

	(void)add_ledger_from_hardcover(fx);
	follow = follow_cycle(fx);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 3);

	/* Not due: nothing is asked. */
	g_assert_true(axis_books_follows_refresh(fx->books, NULL, &report, &error));
	g_assert_cmpuint(report.refreshed, ==, 0);

	set_later(fx, TRUE);
	report = refresh_due(fx);
	g_assert_cmpuint(report.refreshed, ==, 1);
	g_assert_cmpuint(report.added, ==, 1);
	g_assert_cmpuint(report.failed, ==, 0);
	reckoning = book_of(fx, "9100006");
	g_assert_cmpint(reckoning, >, 0);
	g_assert_true(axis_books_get(fx->books, reckoning, &facts, &error));
	g_assert_cmpint(axis_book_derive(facts, NULL), ==, AXIS_BOOK_NOT_OUT_YET);
	text = g_strdup_printf("SELECT count(*) FROM book_event WHERE book_id = %" G_GINT64_FORMAT " AND kind = 'added'"
		" AND text = 'Added by the follow of the series Saltmere Cycle.' AND by_user IS NULL", reckoning);
	g_assert_cmpint(query_int(fx, text), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow WHERE refreshed_at IS NOT NULL AND failures = 0"
		" AND next_refresh_at > now() + interval '23 hours'"), ==, 1);
	page = g_strdup_printf("/books/%" G_GINT64_FORMAT, reckoning);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "Not out yet");
	assert_contains(reply.body, "The follow of the series Saltmere Cycle.");
	axis_test_reply_clear(&reply);

	/* Again: nothing twice; a removed book stays removed, a stopped one
	 * stopped. */
	g_assert_true(axis_books_remove(fx->books, book_of(fx, "9100002"), "root", &error));
	g_assert_no_error(error);
	g_free(text);
	text = g_strdup_printf("UPDATE book SET monitored = false WHERE id = %" G_GINT64_FORMAT, book_of(fx, "9100003"));
	axis_test_db_exec(fx->t->db, text);
	report = refresh_due(fx);
	g_assert_cmpuint(report.refreshed, ==, 1);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpint(book_of(fx, "9100002"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book WHERE monitored"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 3);

	/* Read it again now, a person's: the same. */
	g_free(page);
	page = g_strdup_printf("/books/follows/%" G_GINT64_FORMAT "/refresh", follow);
	reply = post_as(fx, fx->admin, "/books/series", page, NULL);
	g_assert_cmpuint(reply.status, ==, 303);
	g_free(text);
	text = g_strdup_printf("/books/follows/%" G_GINT64_FORMAT "?done=read", follow);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, text);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 3);

	/* No longer listed: it stays, and its page says so. */
	set_later(fx, FALSE);
	report = refresh_due(fx);
	g_assert_cmpuint(report.refreshed, ==, 1);
	g_assert_cmpint(book_of(fx, "9100006"), ==, reckoning);
	g_free(page);
	page = g_strdup_printf("/books/%" G_GINT64_FORMAT, reckoning);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "Hardcover no longer lists it in the series Saltmere Cycle; it stays in Books.");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/books/series");
	assert_contains(reply.body, "Not out yet; Hardcover no longer lists it here");
	axis_test_reply_clear(&reply);

	/* Three failed reads in a row (Hardcover no longer lists the series
	 * under its key): a notice that links to the follow. */
	axis_test_db_exec(fx->t->db, "UPDATE meta_book_series_key SET value = '7100099' WHERE value = '7100001'");
	report = refresh_due(fx);
	g_assert_cmpuint(report.failed, ==, 1);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_lacks(reply.body, "The followed series");
	axis_test_reply_clear(&reply);
	(void)refresh_due(fx);
	(void)refresh_due(fx);
	g_assert_cmpint(query_int(fx, "SELECT failures FROM book_follow"), ==, 3);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "<span>The followed series </span><bdi>Saltmere Cycle</bdi><span> could not be read at"
		" Hardcover 3 times in a row, so Axis adds nothing new of it: Hardcover lists no book in the series Saltmere"
		" Cycle now. It may have merged the series into another: if it did, follow that series and stop following this"
		" one.</span>");
	g_free(text);
	text = g_strdup_printf("href=\"/books/follows/%" G_GINT64_FORMAT "\"", follow);
	assert_contains(reply.body, text);
	assert_contains(reply.body, "Open the follow");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/books/series");
	assert_contains(reply.body, "The last 3 reads failed: Hardcover lists no book in the series Saltmere Cycle now.");
	axis_test_reply_clear(&reply);
	/* Nothing was marked gone by the failed reads. */
	g_free(text);
	text = g_strdup_printf("SELECT count(*) FROM book_follow_work WHERE follow_id = %" G_GINT64_FORMAT " AND gone_at IS"
		" NOT NULL AND title_id <> %" G_GINT64_FORMAT, follow, work_of(fx, "9100006"));
	g_assert_cmpint(query_int(fx, text), ==, 0);
	axis_test_db_exec(fx->t->db, "UPDATE meta_book_series_key SET value = '7100001' WHERE value = '7100099'");
	report = refresh_due(fx);
	g_assert_cmpuint(report.refreshed, ==, 1);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_lacks(reply.body, "The followed series");
	axis_test_reply_clear(&reply);
	(void)data;
}

/*
 * Spec (books): Only new books.  Following Ann Example with "Only new
 * books" adds nothing at once; when Hardcover later lists a new work of
 * hers (2090), the refresh adds it, and not an older one it lists only now
 * (2015).
 */
static void
test_author_only_new(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *form_path = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *text = NULL;
	AxisBooksFollowsReport report;
	AxisTestReply reply;
	gint64 follow;

	(void)add_ledger_from_hardcover(fx);
	reply = get_as(fx, fx->admin, "/books/authors");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "You follow no author yet.");
	form_path = g_strdup_printf("/books/authors/follow?author=%" G_GINT64_FORMAT, ann_id(fx));
	text = g_strdup_printf("<a href=\"%s\">Follow this author</a>", form_path);
	assert_contains(reply.body, text);
	assert_contains(reply.body, "Ann Example");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);

	reply = get_as(fx, fx->admin, form_path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Follow the author Ann Example");
	assert_tag(reply.body, "follow-mode-new", "name=\"mode\"", "value=\"new\"", "checked=\"checked\"", NULL);
	assert_tag(reply.body, "follow-mode-all", "name=\"mode\"", "value=\"all\"", "!checked", NULL);
	assert_contains(reply.body, ">Only new books</label>");
	assert_contains(reply.body, ">All books</label>");
	assert_csp_clean(reply.body);
	save_page("author-follow.html", reply.body);
	axis_test_reply_clear(&reply);

	form = g_strdup_printf("author=%" G_GINT64_FORMAT "&mode=new&profile=0&root=0", ann_id(fx));
	reply = post_as(fx, fx->admin, form_path, "/books/authors/follow", form);
	g_assert_cmpuint(reply.status, ==, 303);
	follow = query_int(fx, "SELECT id FROM book_follow WHERE kind = 'author' AND mode = 'new'");
	g_free(text);
	text = g_strdup_printf("/books/follows/%" G_GINT64_FORMAT "?done=followed", follow);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, text);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(follow, >, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow_work WHERE state = 'before'"), ==, 6);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow_work WHERE state = 'managed'"), ==, 1);

	set_later(fx, TRUE);
	report = refresh_due(fx);
	g_assert_cmpuint(report.refreshed, ==, 1);
	g_assert_cmpuint(report.added, ==, 1);
	g_assert_cmpint(book_of(fx, "9100006"), >, 0);
	g_assert_cmpint(book_of(fx, "9100009"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 2);
	g_free(text);
	text = g_strdup_printf("SELECT count(*) FROM book WHERE follow_id = %" G_GINT64_FORMAT " AND added_how = 'author'",
		follow);
	g_assert_cmpint(query_int(fx, text), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_event WHERE kind = 'added' AND text = 'Added by the follow"
		" of the author Ann Example.'"), ==, 1);
	g_free(text);
	text = g_strdup_printf("SELECT state || ': ' || reason FROM book_follow_work WHERE title_id = %" G_GINT64_FORMAT,
		work_of(fx, "9100009"));
	{
		g_autofree gchar *state = axis_test_db_query(fx->t->db, text);

		g_assert_cmpstr(state, ==, "before: First published before the follow began.");
	}
	report = refresh_due(fx);
	g_assert_cmpuint(report.added, ==, 0);

	reply = get_as(fx, fx->admin, "/books/authors");
	assert_contains(reply.body, "Only new books: each book first published on or after the day the follow began");
	assert_contains(reply.body, "The Saltmere Reckoning");
	assert_contains(reply.body, "earlier books of the author&#39;s are not taken: Hardcover listed them before the follow"
		" began.");
	assert_lacks(reply.body, "Das Saltmere-Kontobuch");
	assert_csp_clean(reply.body);
	save_page("authors.html", reply.body);
	axis_test_reply_clear(&reply);
	(void)data;
}

/*
 * Spec (books): All books, reviewed.  "All books" first lists Ann
 * Example's works, nothing added: the German translation, the omnibus and
 * the summary unticked with their reasons, the book Axis manages unticked
 * and not to be ticked, her other books ticked.  The person's answer adds
 * what was left ticked; a book the list did not show is refused.
 */
static void
test_author_all_reviewed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *form_path = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *text = NULL;
	GString *answer;
	AxisTestReply reply;
	const gchar *const works[] = { "9100001", "9100002", "9100003", "9100004", "9100005", "9100007", "9100008", NULL };
	guint i;

	(void)add_ledger_from_hardcover(fx);
	form_path = g_strdup_printf("/books/authors/follow?author=%" G_GINT64_FORMAT, ann_id(fx));
	form = g_strdup_printf("author=%" G_GINT64_FORMAT "&mode=all&profile=0&root=0", ann_id(fx));
	reply = post_as(fx, fx->admin, form_path, "/books/authors/follow", form);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Follow the author Ann Example: all books");
	assert_contains(reply.body, "Its editions are in German, while most of Ann Example&#39;s books are in English: it is"
		" likely a translation.");
	assert_contains(reply.body, "A compilation, such as a box set or an omnibus.");
	assert_contains(reply.body, "Its title says it is a summary of a book or a guide to one.");
	assert_contains(reply.body, "Axis manages it already.");
	assert_contains(reply.body, ">Follow and add the ticked books</button>");
	assert_contains(reply.body, "name=\"reviewed\"");
	assert_lacks(reply.body, "Made-up Harbour Stories");
	text = g_strdup_printf("pick-%" G_GINT64_FORMAT, work_of(fx, "9100007"));
	assert_tag(reply.body, text, "aria-label=\"Add Das Saltmere-Kontobuch\"", "value=\"yes\"", "!checked", NULL);
	g_free(text);
	text = g_strdup_printf("pick-%" G_GINT64_FORMAT, work_of(fx, "9100002"));
	assert_tag(reply.body, text, "aria-label=\"Add The Brinewater Oath\"", "checked=\"checked\"", NULL);
	g_free(text);
	text = g_strdup_printf("pick-%" G_GINT64_FORMAT, work_of(fx, "9100001"));
	assert_tag(reply.body, text, "aria-label=\"Add The Saltmere Ledger\"", "disabled=\"disabled\"", "!checked",
		NULL);
	g_free(text);
	text = g_strdup_printf("name=\"listed_%" G_GINT64_FORMAT "\"", work_of(fx, "9100008"));
	assert_contains(reply.body, text);
	assert_contains(reply.body, "3 of 7 books are ticked.");
	assert_csp_clean(reply.body);
	save_page("author-review.html", reply.body);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 1);

	/* A viewer may not; nor a book the list did not show. */
	reply = post_as(fx, fx->viewer, "/books", "/books/authors/follow", form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_free(text);
	text = g_strdup_printf("%s&reviewed=yes&listed_%" G_GINT64_FORMAT "=yes&pick_%" G_GINT64_FORMAT "=yes", form,
		work_of(fx, "9100006") > 0 ? work_of(fx, "9100006") : (gint64)999999, work_of(fx, "9100006") > 0 ?
		work_of(fx, "9100006") : (gint64)999999);
	reply = post_as(fx, fx->admin, form_path, "/books/authors/follow", text);
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "A book ticked is not one of the author&#39;s that the list showed.");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow"), ==, 0);

	/* The answer: every work listed; The Brinewater Oath and The Copperfen
	 * Gate left ticked, the novella unticked by the person. */
	answer = g_string_new(form);
	g_string_append(answer, "&reviewed=yes");
	for (i = 0; works[i] != NULL; i++)
		g_string_append_printf(answer, "&listed_%" G_GINT64_FORMAT "=yes", work_of(fx, works[i]));
	g_string_append_printf(answer, "&pick_%" G_GINT64_FORMAT "=yes&pick_%" G_GINT64_FORMAT "=yes",
		work_of(fx, "9100002"), work_of(fx, "9100003"));
	reply = post_as(fx, fx->admin, form_path, "/books/authors/follow", answer->str);
	g_string_free(answer, TRUE);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "?done=followed");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 3);
	g_assert_cmpint(book_of(fx, "9100002"), >, 0);
	g_assert_cmpint(book_of(fx, "9100003"), >, 0);
	g_assert_cmpint(book_of(fx, "9100005"), ==, 0);
	g_assert_cmpint(book_of(fx, "9100007"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow WHERE mode = 'all'"), ==, 1);
	g_free(text);
	text = g_strdup_printf("SELECT state || ': ' || coalesce(reason, '') FROM book_follow_work WHERE title_id = %"
		G_GINT64_FORMAT, work_of(fx, "9100005"));
	{
		g_autofree gchar *state = axis_test_db_query(fx->t->db, text);

		g_assert_cmpstr(state, ==, "unticked: ");
	}
	g_free(text);
	text = g_strdup_printf("SELECT state || ': ' || coalesce(reason, '') FROM book_follow_work WHERE title_id = %"
		G_GINT64_FORMAT, work_of(fx, "9100007"));
	{
		g_autofree gchar *state = axis_test_db_query(fx->t->db, text);

		g_assert_cmpstr(state, ==, "unticked: Its editions are in German, while most of Ann Example's books are in "
			"English: it is likely a translation.");
	}
	reply = get_as(fx, fx->admin, "/books/authors");
	assert_contains(reply.body, "All books (the ones left ticked when it began), then each book first published on or"
		" after the day the follow began");
	assert_contains(reply.body, "You left it unticked when the follow began.");
	assert_contains(reply.body, "The Brinewater Oath");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	(void)data;
}

/* Follows Ann Example with "Only new books" from her form; returns the
 * follow's id. */
static gint64
follow_ann_new(Fixture *fx)
{
	g_autofree gchar *path = g_strdup_printf("/books/authors/follow?author=%" G_GINT64_FORMAT, ann_id(fx));
	g_autofree gchar *form = g_strdup_printf("author=%" G_GINT64_FORMAT "&mode=new&profile=0&root=0", ann_id(fx));
	AxisTestReply reply = post_as(fx, fx->admin, path, "/books/authors/follow", form);

	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	return query_int(fx, "SELECT id FROM book_follow WHERE kind = 'author'");
}

/* The state and reason a follow recorded of the Hardcover work @work. */
static gchar *
record_of(
	Fixture     *fx,
	gint64       follow,
	const gchar *work
){
	g_autofree gchar *sql = g_strdup_printf("SELECT w.state || ': ' || coalesce(w.reason, '') FROM book_follow_work w"
		" JOIN meta_title t ON t.id = w.title_id WHERE w.follow_id = %" G_GINT64_FORMAT " AND t.provider = 'hardcover'"
		" AND t.provider_id = '%s'", follow, work);

	return axis_test_db_query(fx->t->db, sql);
}

/*
 * Ending a follow with "Also remove the books it added that have no file"
 * removes only a book with nothing of it anywhere: one with a search queued
 * stays, and so does one another follow met.  Another follow's list says
 * of a book a person removed that it was removed, and why it stays out.
 */
static void
test_follow_end_keeps(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *sql = NULL;
	g_autofree gchar *path = NULL;
	gint64 ledger = add_ledger_from_hardcover(fx);
	AxisTestReply reply;
	gint64 cycle;
	gint64 reckoning;

	/* Ann's follow meets her books there are; the series' follow then adds
	 * The Brinewater Oath, The Copperfen Gate and (listed later) The
	 * Saltmere Reckoning, which Ann's follow has not met. */
	(void)follow_ann_new(fx);
	set_later(fx, TRUE);
	cycle = follow_cycle(fx);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 4);
	reckoning = book_of(fx, "9100006");
	g_assert_cmpint(reckoning, >, 0);
	sql = g_strdup_printf("INSERT INTO job (kind, queue, max_attempts, dedupe_key, run_at) VALUES ('"
		AXIS_BOOKS_SEARCH_KIND "', 'search', 1, '" AXIS_BOOKS_SEARCH_KEY_PREFIX "%" G_GINT64_FORMAT "', now() +"
		" interval '1 day')", reckoning);
	axis_test_db_exec(fx->t->db, sql);

	/* A person removes the first book: the series' list says so. */
	g_assert_true(axis_books_remove(fx->books, ledger, "root", &error));
	g_assert_no_error(error);
	path = g_strdup_printf("/books/follows/%" G_GINT64_FORMAT, cycle);
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "data-label=\"State\">Removed from Books</td><td class=\"col-wide\" data-label=\"Why it"
		" is not taken\">A person removed it from Books, and no follow adds it again. To have it again, add it from"
		" Add.</td>");
	assert_lacks(reply.body, ">Not taken</td><td class=\"col-wide\" data-label=\"Why it is not taken\"></td>");
	axis_test_reply_clear(&reply);

	/* Ended, the box ticked: all three stay. */
	g_free(path);
	path = g_strdup_printf("/books/follows/%" G_GINT64_FORMAT "/remove", cycle);
	reply = post_as(fx, fx->admin, "/books/series", path, "kind=series&books=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow WHERE kind = 'series'"), ==, 0);
	g_assert_cmpint(book_of(fx, "9100002"), >, 0);
	g_assert_cmpint(book_of(fx, "9100003"), >, 0);
	g_assert_cmpint(book_of(fx, "9100006"), ==, reckoning);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_event WHERE kind = 'unfollowed' AND text LIKE"
		" '%removed 0 books it added%'"), ==, 1);
	(void)data;
}

/*
 * A start cut short: "All books" with two books ticked, and the first add
 * fails.  The follow is kept with the person's choice and says its start is
 * not finished; the refresh then adds exactly the two, without asking
 * Hardcover again.
 */
static void
test_follow_start_cut_short(Fixture *fx, gconstpointer data)
{
	const gchar *const works[] = { "9100001", "9100002", "9100003", "9100004", "9100005", "9100007", "9100008", NULL };
	g_autofree gchar *form_path = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *state = NULL;
	AxisBooksFollowsReport report;
	AxisTestReply reply;
	GString *answer;
	gint64 follow;
	guint asked;
	guint i;

	(void)add_ledger_from_hardcover(fx);
	form_path = g_strdup_printf("/books/authors/follow?author=%" G_GINT64_FORMAT, ann_id(fx));
	form = g_strdup_printf("author=%" G_GINT64_FORMAT "&mode=all&profile=0&root=0", ann_id(fx));
	reply = post_as(fx, fx->admin, form_path, "/books/authors/follow", form);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);

	axis_test_db_exec(fx->t->db, "CREATE FUNCTION test_refuse_book() RETURNS trigger LANGUAGE plpgsql AS"
		" $$ BEGIN RAISE EXCEPTION 'made-up refusal of a book'; END $$");
	axis_test_db_exec(fx->t->db, "CREATE TRIGGER test_refuse_book BEFORE INSERT ON book FOR EACH ROW EXECUTE"
		" FUNCTION test_refuse_book()");
	answer = g_string_new(form);
	g_string_append(answer, "&reviewed=yes");
	for (i = 0; works[i] != NULL; i++)
		g_string_append_printf(answer, "&listed_%" G_GINT64_FORMAT "=yes", work_of(fx, works[i]));
	g_string_append_printf(answer, "&pick_%" G_GINT64_FORMAT "=yes&pick_%" G_GINT64_FORMAT "=yes",
		work_of(fx, "9100002"), work_of(fx, "9100003"));
	reply = post_as(fx, fx->admin, form_path, "/books/authors/follow", answer->str);
	g_string_free(answer, TRUE);
	g_assert_cmpuint(reply.status, ==, 503);
	assert_contains(reply.body, "Followed, but not all of its books could be added yet");
	follow = query_int(fx, "SELECT id FROM book_follow WHERE kind = 'author'");
	text = g_strdup_printf("href=\"/books/follows/%" G_GINT64_FORMAT "\"", follow);
	assert_contains(reply.body, text);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow WHERE started_at IS NULL AND mode = 'all'"
		" AND cardinality(pending_picked) = 2 AND cardinality(pending_listed) = 7"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_event WHERE kind = 'followed'"), ==, 1);
	g_free(text);
	text = g_strdup_printf("/books/follows/%" G_GINT64_FORMAT, follow);
	reply = get_as(fx, fx->admin, text);
	assert_contains(reply.body, "Not finished: Axis adds the books as they were chosen when the follow began");
	axis_test_reply_clear(&reply);

	/* The refresh finishes it as chosen. */
	axis_test_db_exec(fx->t->db, "DROP TRIGGER test_refuse_book ON book");
	asked = hardcover_queries(fx);
	report = refresh_due(fx);
	g_assert_cmpuint(report.refreshed, ==, 1);
	g_assert_cmpuint(report.added, ==, 2);
	g_assert_cmpuint(hardcover_queries(fx), ==, asked);
	g_assert_cmpint(book_of(fx, "9100002"), >, 0);
	g_assert_cmpint(book_of(fx, "9100003"), >, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 3);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow WHERE started_at IS NOT NULL AND pending_listed IS"
		" NULL AND pending_picked IS NULL"), ==, 1);
	state = record_of(fx, follow, "9100005");
	g_assert_cmpstr(state, ==, "unticked: ");
	(void)data;
}

/*
 * Failed reads.  Hardcover's failure for every follow (Axis signed out) is
 * no notice of each follow.  A series' answer with no book Axis keeps, and
 * an author's with no work while the follow met some, are failed reads of
 * that follow that change nothing, and say that Hardcover may have merged
 * it into another.
 */
static void
test_follow_failed_reads(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *text = NULL;
	AxisBooksFollowsReport report;
	AxisTestReply reply;
	gint64 cycle;
	gint64 ann;
	guint i;

	(void)add_ledger_from_hardcover(fx);
	cycle = follow_cycle(fx);
	ann = follow_ann_new(fx);

	/* Signed out: three failed runs, no notice. */
	g_assert_true(axis_meta_signin_sign_out(fx->meta, AXIS_META_HARDCOVER_NAME, NULL, &error));
	g_assert_no_error(error);
	for (i = 0; i < 3; i++) {
		report = refresh_due(fx);
		g_assert_cmpuint(report.failed, ==, 2);
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow WHERE failures = 0 AND last_error IS NOT NULL"
		" AND tried_at IS NOT NULL"), ==, 2);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_lacks(reply.body, "The followed series");
	assert_lacks(reply.body, "The followed author");
	axis_test_reply_clear(&reply);
	text = g_strdup_printf("/books/follows/%" G_GINT64_FORMAT, cycle);
	reply = get_as(fx, fx->admin, text);
	assert_contains(reply.body, "Not counted as a problem of this follow");
	axis_test_reply_clear(&reply);

	/* Signed in again, the series' answer lists no book: the follow's own
	 * failure, and nothing is marked gone. */
	axis_test_hardcover_sign_in(fx->hc, fx->meta);
	axis_test_hardcover_set_body(fx->hc, FALSE, "{\"data\":{\"book_series\":[{\"position\":1,\"details\":null,"
		"\"compilation\":false,\"series\":{\"id\":7100001,\"name\":\"Made-up Cycle\",\"primary_books_count\":3},"
		"\"book\":null}]}}");
	report = refresh_due(fx);
	g_assert_cmpuint(report.failed, ==, 1);
	g_assert_cmpuint(report.refreshed, ==, 1);
	g_free(text);
	text = g_strdup_printf("SELECT count(*) FROM book_follow WHERE id = %" G_GINT64_FORMAT " AND failures = 1 AND"
		" last_error LIKE '%%It may have merged the series into another: if it did, follow that series and stop"
		" following this one.'", cycle);
	g_assert_cmpint(query_int(fx, text), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow_work WHERE gone_at IS NOT NULL"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow WHERE kind = 'author' AND failures = 0 AND"
		" last_error IS NULL"), ==, 1);

	/* The author's answer lists no work: the same. */
	axis_test_hardcover_set_body(fx->hc, FALSE, NULL);
	axis_test_hardcover_set_body(fx->hc, TRUE, "{\"data\": {\"contributions\": []}}");
	report = refresh_due(fx);
	g_assert_cmpuint(report.failed, ==, 1);
	g_free(text);
	text = g_strdup_printf("SELECT count(*) FROM book_follow WHERE id = %" G_GINT64_FORMAT " AND failures = 1 AND"
		" last_error LIKE 'Hardcover lists no book of the author Ann Example now%%It may have merged the author into"
		" another: if it did, follow that author and stop following this one.'", ann);
	g_assert_cmpint(query_int(fx, text), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow_work WHERE gone_at IS NOT NULL"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow WHERE kind = 'series' AND failures = 0"), ==, 1);
	axis_test_hardcover_set_body(fx->hc, TRUE, NULL);
	(void)data;
}

/*
 * A place left out (add-books-module, task 15.22).  Hardcover's answer for
 * The Copperfen Gate, in "Saltmere Cycle" and "Made-up Harbour Tales", has
 * its place in the cycle of another shape: its other place is read, and its
 * place in the cycle stays, so the follow of the cycle marks nothing gone.
 * A series' answer that leaves the work out marks nothing gone either, even
 * when the store no longer lists the work in the series; read whole again,
 * the work is listed again.
 */
static void
test_follow_place_left_out(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *body = NULL;
	g_autofree gchar *member = NULL;
	g_autofree gchar *drop = NULL;
	AxisBooksFollowsReport report;
	AxisMetaTitleAnswer answer;

	(void)add_ledger_from_hardcover(fx);
	(void)follow_cycle(fx);
	member = g_strdup_printf("SELECT count(*) FROM meta_book_series_member WHERE series_id = %" G_GINT64_FORMAT
		" AND title_id = %" G_GINT64_FORMAT, series_id(fx), work_of(fx, "9100003"));
	drop = g_strdup_printf("DELETE FROM meta_book_series_member WHERE series_id = %" G_GINT64_FORMAT
		" AND title_id = %" G_GINT64_FORMAT, series_id(fx), work_of(fx, "9100003"));
	g_assert_cmpint(query_int(fx, member), ==, 1);

	/* The work fetched again, its place in the cycle of another shape. */
	body = axis_test_hardcover_fixture_text("work-9100003.json", "\"position\": 3,", "\"position\": \"3\",", NULL);
	axis_test_hardcover_set_answer(fx->hc, FALSE, body);
	axis_test_db_exec(fx->t->db, "UPDATE meta_title SET detail_fetched_at = now() - interval '400 days'"
		" WHERE provider = 'hardcover'");
	memset(&answer, 0, sizeof(answer));
	g_assert_true(axis_meta_get_title(fx->meta, work_of(fx, "9100003"), AXIS_TEST_WAIT_MS, &answer, &error));
	g_assert_no_error(error);
	g_assert_false(answer.saved);
	axis_meta_title_answer_clear(&answer);
	axis_test_hardcover_set_answer(fx->hc, FALSE, NULL);
	g_assert_cmpint(query_int(fx, member), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_book_series_member m JOIN meta_book_series s ON s.id ="
		" m.series_id WHERE s.name = 'Made-up Harbour Tales'"), ==, 1);
	report = refresh_due(fx);
	g_assert_cmpuint(report.refreshed, ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow_work WHERE gone_at IS NOT NULL"), ==, 0);

	/* The series' answer leaves the work out, and the store has lost it. */
	axis_test_db_exec(fx->t->db, drop);
	g_free(body);
	body = axis_test_hardcover_fixture_text("series-7100001.json", "\"subtitle\": \"A Saltmere Tale\",",
		"\"subtitle\": 7,", NULL);
	axis_test_hardcover_set_body(fx->hc, FALSE, body);
	report = refresh_due(fx);
	g_assert_cmpuint(report.refreshed, ==, 1);
	g_assert_cmpuint(report.failed, ==, 0);
	g_assert_cmpint(query_int(fx, member), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow_work WHERE gone_at IS NOT NULL"), ==, 0);

	/* Read whole again: listed again, and still not gone. */
	axis_test_hardcover_set_body(fx->hc, FALSE, NULL);
	report = refresh_due(fx);
	g_assert_cmpuint(report.refreshed, ==, 1);
	g_assert_cmpint(query_int(fx, member), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow_work WHERE gone_at IS NOT NULL"), ==, 0);
	(void)data;
}

/*
 * Weighed again.  A novella the series' follow skipped at 2.5 is taken
 * once Hardcover gives it a place of its own; a new book of the author's
 * that Hardcover lists with no date yet waits for it, and is added once
 * its date is known to be after the follow began.
 */
static void
test_follow_weighed_again(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *body = NULL;
	g_autofree gchar *state = NULL;
	AxisBooksFollowsReport report;
	gint64 cycle;
	gint64 ann;

	(void)add_ledger_from_hardcover(fx);
	cycle = follow_cycle(fx);
	g_assert_cmpint(book_of(fx, "9100005"), ==, 0);
	state = record_of(fx, cycle, "9100005");
	g_assert_true(g_str_has_prefix(state, "skipped: "));
	body = axis_test_hardcover_fixture_text("series-7100001.json", "\"position\": 2.5,", "\"position\": 5,",
		"\"details\": \"2.5\",", "\"details\": \"5\",", NULL);
	axis_test_hardcover_set_body(fx->hc, FALSE, body);
	report = refresh_due(fx);
	g_assert_cmpuint(report.refreshed, ==, 1);
	g_assert_cmpuint(report.added, ==, 1);
	g_assert_cmpint(book_of(fx, "9100005"), >, 0);
	g_free(state);
	state = record_of(fx, cycle, "9100005");
	g_assert_cmpstr(state, ==, "added: ");

	/* The Saltmere Reckoning, listed with no date when Ann is followed. */
	g_free(body);
	body = axis_test_hardcover_fixture_text("author-8100001-later.json", "\"release_date\": \"2090-05-02\",",
		"\"release_date\": null,", "\"release_year\": 2090,", "\"release_year\": null,", NULL);
	axis_test_hardcover_set_body(fx->hc, TRUE, body);
	ann = follow_ann_new(fx);
	g_free(state);
	state = record_of(fx, ann, "9100006");
	g_assert_true(g_str_has_prefix(state, "waiting: "));
	report = refresh_due(fx);
	g_assert_cmpuint(report.refreshed, ==, 2);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpint(book_of(fx, "9100006"), ==, 0);
	g_free(state);
	state = record_of(fx, ann, "9100006");
	g_assert_true(g_str_has_prefix(state, "waiting: "));
	/* Its date known: added. */
	axis_test_hardcover_set_body(fx->hc, TRUE, NULL);
	set_later(fx, TRUE);
	report = refresh_due(fx);
	g_assert_cmpuint(report.added, ==, 1);
	g_assert_cmpint(book_of(fx, "9100006"), >, 0);
	g_free(state);
	state = record_of(fx, ann, "9100006");
	g_assert_cmpstr(state, ==, "added: ");
	axis_test_hardcover_set_body(fx->hc, FALSE, NULL);
	(void)data;
}

/*
 * Not again.  A book a person removed is not added by a follow, even one
 * begun anew, and its list says why; a work Hardcover lists under a new
 * key that is the same book as one Axis manages is not added a second
 * time.  An add for a follow that has ended adds nothing.
 */
static void
test_follow_not_again(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *body = NULL;
	g_autofree gchar *state = NULL;
	AxisBooksFollowsReport report;
	AxisTestReply reply;
	AxisBooksAdd add;
	gint64 cycle;
	gint64 book = 0;

	(void)add_ledger_from_hardcover(fx);
	cycle = follow_cycle(fx);
	g_assert_true(axis_books_remove(fx->books, book_of(fx, "9100002"), "root", &error));
	g_assert_no_error(error);
	path = g_strdup_printf("/books/follows/%" G_GINT64_FORMAT "/remove", cycle);
	reply = post_as(fx, fx->admin, "/books/series", path, "kind=series");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);

	/* An add for the ended follow: nothing. */
	memset(&add, 0, sizeof(add));
	add.title_id = work_of(fx, "9100005");
	add.monitored = TRUE;
	add.follow_id = cycle;
	add.stored_only = TRUE;
	g_assert_false(axis_books_add(fx->books, &add, NULL, &book, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND);
	g_clear_error(&error);
	g_assert_cmpint(book_of(fx, "9100005"), ==, 0);

	/* Followed anew: the removed book stays out, with the reason. */
	cycle = follow_cycle(fx);
	g_assert_cmpint(book_of(fx, "9100002"), ==, 0);
	state = record_of(fx, cycle, "9100002");
	g_assert_cmpstr(state, ==, "skipped: A person removed it from Books, and Axis does not add again a book that was "
		"removed. To have it again, add it from Add.");
	g_free(path);
	path = g_strdup_printf("/books/follows/%" G_GINT64_FORMAT, cycle);
	reply = get_as(fx, fx->admin, path);
	assert_contains(reply.body, "A person removed it from Books, and Axis does not add again a book that was removed.");
	axis_test_reply_clear(&reply);

	/* Hardcover lists The Copperfen Gate under a new key. */
	body = axis_test_hardcover_fixture_text("series-7100001.json", "\"id\": 9100003,", "\"id\": 9100099,", NULL);
	axis_test_hardcover_set_body(fx->hc, FALSE, body);
	report = refresh_due(fx);
	g_assert_cmpuint(report.refreshed, ==, 1);
	g_assert_cmpuint(report.added, ==, 0);
	g_assert_cmpint(book_of(fx, "9100099"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book"), ==, 2);
	g_free(state);
	state = record_of(fx, cycle, "9100099");
	g_assert_cmpstr(state, ==, "skipped: Axis already manages a book of the same title by the same author, The "
		"Copperfen Gate: A Saltmere Tale; Hardcover may list one book twice.");
	axis_test_hardcover_set_body(fx->hc, FALSE, NULL);
	(void)data;
}

/*
 * The refresh keeps to its time: past it, the follows left are the next
 * run's.  Past AXIS_BOOKS_FOLLOWS_SHOWN follows, the page lists the others
 * by name, each linking to its own page.  An answer to a form of a follow
 * that is gone links to the page of its kind.
 */
static void
test_follow_run_and_pages(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = NULL;
	g_autofree gchar *last = NULL;
	AxisBooksFollowsReport report;
	AxisTestReply reply;

	(void)add_ledger_from_hardcover(fx);
	(void)follow_cycle(fx);
	(void)follow_ann_new(fx);
	axis_books_follows_test_budget(0);
	report = refresh_due(fx);
	axis_books_follows_test_budget(-1);
	g_assert_cmpuint(report.refreshed, ==, 1);
	g_assert_cmpuint(report.left, ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow WHERE next_refresh_at <= now()"), ==, 1);

	/* A form of a follow that is gone: the Authors page, as it said. */
	reply = post_as(fx, fx->admin, "/books/authors", "/books/follows/999999/refresh", "kind=author");
	g_assert_cmpuint(reply.status, ==, 404);
	assert_contains(reply.body, "href=\"/books/authors\"");
	assert_contains(reply.body, "Open the Authors page");
	axis_test_reply_clear(&reply);

	/* Two hundred and one more series followed. */
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_book_series (name) SELECT 'Made-up Shelf ' || lpad(n::text, 3, '0')"
		" FROM generate_series(1, 201) n");
	axis_test_db_exec(fx->t->db, "INSERT INTO book_follow (kind, series_id, name, profile_id, started_at, refreshed_at,"
		" next_refresh_at) SELECT 'series', s.id, s.name, (SELECT id FROM book_profile WHERE built_in ORDER BY id"
		" LIMIT 1), now(), now(), now() + interval '1 day' FROM meta_book_series s WHERE s.name LIKE 'Made-up Shelf %'");
	last = axis_test_db_query(fx->t->db, "SELECT id FROM book_follow WHERE name = 'Saltmere Cycle'");
	reply = get_as(fx, fx->admin, "/books/series");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "More followed series");
	text = g_strdup_printf("<a href=\"/books/follows/%s\">Saltmere Cycle</a>", last);
	assert_contains(reply.body, text);
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	g_free(text);
	text = g_strdup_printf("/books/follows/%s", last);
	reply = get_as(fx, fx->admin, text);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The followed series Saltmere Cycle");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/books/follows/999999");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	(void)data;
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	AXIS_TEST_ADD_DB_CASE("/web/books/browse", Fixture, NULL, test_browse);
	AXIS_TEST_ADD_DB_CASE("/web/books/viewer", Fixture, NULL, test_viewer);
	AXIS_TEST_ADD_DB_CASE("/web/books/attribution", Fixture, NULL, test_attribution);
	AXIS_TEST_ADD_DB_CASE("/web/books/three-media-types", Fixture, NULL, test_three_media_types);
	AXIS_TEST_ADD_DB_CASE("/web/books/search-in-library", Fixture, NULL, test_search_in_library);
	AXIS_TEST_ADD_DB_CASE("/web/books/description", Fixture, NULL, test_description_pages);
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
	AXIS_TEST_ADD_DB_CASE("/web/books/import-folder/force", Fixture, NULL, test_import_folder_force);
	AXIS_TEST_ADD_DB_CASE("/web/books/import-folder/force-others", Fixture, NULL, test_import_folder_force_others);
	AXIS_TEST_ADD_DB_CASE("/web/books/import-folder/try-again", Fixture, NULL, test_import_folder_try_again);
	AXIS_TEST_ADD_DB_CASE("/web/books/import-folder/cards", Fixture, NULL, test_import_folder_cards);
	AXIS_TEST_ADD_DB_CASE("/web/books/import-folder/cleanup-setting", Fixture, NULL,
		test_import_folder_cleanup_setting);
	AXIS_TEST_ADD_DB_CASE("/books/series/four", Fixture, NULL, test_series_four);
	AXIS_TEST_ADD_DB_CASE("/books/series/published-later", Fixture, NULL, test_series_published_later);
	AXIS_TEST_ADD_DB_CASE("/books/author/only-new", Fixture, NULL, test_author_only_new);
	AXIS_TEST_ADD_DB_CASE("/web/books/author-all-reviewed", Fixture, NULL, test_author_all_reviewed);
	AXIS_TEST_ADD_DB_CASE("/books/follow/end-keeps", Fixture, NULL, test_follow_end_keeps);
	AXIS_TEST_ADD_DB_CASE("/books/follow/start-cut-short", Fixture, NULL, test_follow_start_cut_short);
	AXIS_TEST_ADD_DB_CASE("/books/follow/failed-reads", Fixture, NULL, test_follow_failed_reads);
	AXIS_TEST_ADD_DB_CASE("/books/follow/weighed-again", Fixture, NULL, test_follow_weighed_again);
	AXIS_TEST_ADD_DB_CASE("/books/follow/not-again", Fixture, NULL, test_follow_not_again);
	AXIS_TEST_ADD_DB_CASE("/web/books/follow-run-and-pages", Fixture, NULL, test_follow_run_and_pages);
	AXIS_TEST_ADD_DB_CASE("/web/books/follow-place-left-out", Fixture, NULL, test_follow_place_left_out);
	return g_test_run();
}
