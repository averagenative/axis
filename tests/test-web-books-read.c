/*
 * test-web-books-read.c - reading a book in the browser and its Download,
 * with the real shell on an ephemeral loopback port, a real database and a
 * real volume
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (books): "Reading a book in the browser", "A book's
 * images", "Download" and "Who may read, send and download".  design.md,
 * section 6d, "Tests": each /web/books/read-... test below is one of its
 * list, with /web/books/download and /web/books/rights (the reading and
 * Download part).  Made-up books, people and paths only.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <glib.h>
#include <glib/gstdio.h>
#include <htmx-glib.h>
#include <libsoup/soup.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>

#include "axis-test-books.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-epub.h"
#include "axis-test-jobs.h"
#include "axis-test-library.h"
#include "axis-test-web.h"
#include "core/axis-data-dir.h"
#include "core/axis-module-state.h"
#include "meta/axis-meta.h"
#include "modules/books/axis-books.h"
#include "modules/books/axis-books-convert.h"
#include "modules/books/axis-books-read.h"
#include "probe/axis-probe.h"
#include "storage/axis-storage.h"
#include "web/axis-session-store.h"
#include "web/axis-web.h"
#include "web/axis-web-auth.h"
#include "web/axis-web-headers.h"
#include "web/axis-web-preview.h"
#include "web/axis-web-settings.h"

#define SANDBOX "default-src 'none'; sandbox"
#define PDF_BYTES (4 * 1024 * 1024)

typedef struct
{
	AxisTestLibrary     *t;
	gchar               *disk;
	gint64               volume_id;
	gint64               books_root;
	gint64               ingest_root;
	AxisDataDir         *data;
	AxisSettings        *settings;
	AxisWebSettings     *web_settings;
	AxisMeta            *meta;
	AxisBooks           *books;
	AxisProbe           *probe;
	AxisWebPreview      *preview;
	AxisModuleRegistry  *registry;
	HtmxServer          *server;
	AxisWebAuth         *auth;
	AxisWeb             *web;
	SoupSession         *session;
	guint16              port;
	gchar               *admin;
	gchar               *viewer;	/* a user without the switch */
	gchar               *reader;	/* a user with it */
	gchar               *asker;		/* a requester */
	/* The books. */
	gint64               ledger;	/* an EPUB */
	gint64               ledger_file;	/* its book_file */
	gint64               lanterns;	/* a PDF */
	gint64               mobi;
	gint64               azw3;
	gint64               locked;	/* an EPUB with Adobe's mark */
	gint64               handed;	/* an EPUB in an ingest folder */
	gint64               other;	/* another EPUB, for another file's number */
	gint64               other_file;
	gint64               plates;	/* an EPUB of one chapter of 300 pictures */
} Fixture;

/* ── The made-up books ──────────────────────────────────────────── */

static GByteArray *
png_bytes(void)
{
	static const guint8 png[] = {
		0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n',
		0, 0, 0, 13, 'I', 'H', 'D', 'R', 0, 0, 0, 40, 0, 0, 0, 30, 8, 6, 0, 0, 0, 0, 0, 0, 0,
		0, 0, 0, 0, 'I', 'E', 'N', 'D', 0xae, 0x42, 0x60, 0x82
	};
	GByteArray *b = g_byte_array_new();

	g_byte_array_append(b, png, sizeof(png));
	return b;
}

/* A GIF of @frames frames of one pixel. */
static GByteArray *
gif_bytes(guint frames)
{
	GByteArray *b = g_byte_array_new();
	static const guint8 screen[7] = { 1, 0, 1, 0, 0, 0, 0 };
	static const guint8 descriptor[10] = { 0x2c, 0, 0, 0, 0, 1, 0, 1, 0, 0 };
	static const guint8 data[] = { 2, 2, 0x4c, 0x01, 0 };
	guint i;

	g_byte_array_append(b, (const guint8 *)"GIF89a", 6);
	g_byte_array_append(b, screen, 7);
	for (i = 0; i < frames; i++) {
		g_byte_array_append(b, descriptor, 10);
		g_byte_array_append(b, data, sizeof(data));
	}
	g_byte_array_append(b, (const guint8 *)";", 1);
	return b;
}

static const gchar NAV[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE html>\n<html "
	"xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\"><head><title>Contents</title>"
	"</head><body><nav epub:type=\"toc\"><ol><li><a href=\"ch1.xhtml\">The Lighthouse</a><ol><li><a "
	"href=\"ch1.xhtml#far\">The far shore</a></li></ol></li><li><a href=\"ch2.xhtml\">Copper and Salt</a></li>"
	"<li><a href=\"notes.css\">Notes</a></li></ol></nav></body></html>\n";

/* The Saltmere Ledger: a contents; a first chapter of two pages; a second
 * with a picture and a link back to an id on the first's second page; a
 * spine item that is not XHTML; and a chapter that cannot be shown. */
static GByteArray *
ledger_bytes(const gchar *title)
{
	g_autoptr(GString) long_body = g_string_new("<h1>The Lighthouse</h1><p id=\"start\">It began at the lamp.</p>");
	g_autofree gchar *one = NULL;
	g_autofree gchar *two = axis_test_epub_chapter("<h1>Copper and Salt</h1><p><img src=\"img/b.png\" "
		"alt=\"A lantern\"/></p><p><a href=\"ch1.xhtml#far\">Back to the far shore</a> <a "
		"href=\"https://www.example.org/ledger\">elsewhere</a></p><p><img src=\"img/many.gif\" alt=\"Many\"/></p>");
	static const gchar broken[] = "<?xml version=\"1.0\"?>\n<!DOCTYPE html [<!ENTITY a \"b\">]>\n<html "
		"xmlns=\"http://www.w3.org/1999/xhtml\"><body><p>&a;</p></body></html>";
	g_autoptr(GByteArray) png = png_bytes();
	g_autoptr(GByteArray) gif = gif_bytes(1001);
	guint i;

	/* About 80 KiB of text: two pages. */
	for (i = 0; i < 130; i++)
		g_string_append(long_body, "<p>The ledger lay in the drawer of the lighthouse, and every keeper wrote a line "
			"in it before sleep: the weather, the ships, the oil burned and the oil left, the names of the gulls "
			"that came to the rail and the names of the gulls that did not, the wind's turn at dawn, and what the "
			"sea said when nobody asked it. The ledger lay in the drawer of the lighthouse, and every keeper wrote a "
			"line in it before sleep: the weather, the ships, the oil burned and the oil left, the names of the "
			"gulls that came to the rail and the names of the gulls that did not, the wind's turn at dawn.</p>");
	g_string_append(long_body, "<h2 id=\"far\">The far shore</h2><p>The end of the first part.</p>");
	one = axis_test_epub_chapter(long_body->str);
	{
		AxisTestEpubPart parts[] = {
			{ "OEBPS/nav.xhtml", "application/xhtml+xml", "nav", FALSE, FALSE, NAV, 0 },
			{ "OEBPS/ch1.xhtml", "application/xhtml+xml", NULL, TRUE, FALSE, one, 0 },
			{ "OEBPS/ch2.xhtml", "application/xhtml+xml", NULL, TRUE, FALSE, two, 0 },
			{ "OEBPS/notes.css", "text/css", NULL, TRUE, FALSE, "p { color: red }", 0 },
			{ "OEBPS/broken.xhtml", "application/xhtml+xml", NULL, TRUE, FALSE, broken, 0 },
			{ "OEBPS/img/b.png", "image/png", NULL, FALSE, FALSE, (const gchar *)png->data, png->len },
			{ "OEBPS/img/many.gif", "image/gif", NULL, FALSE, FALSE, (const gchar *)gif->data, gif->len },
			{ "OEBPS/img/x.svg", "image/svg+xml", NULL, FALSE, FALSE,
				"<svg xmlns=\"http://www.w3.org/2000/svg\"><script>alert(1)</script></svg>", 0 },
			{ "OEBPS/img/evil.jpg", "image/jpeg", NULL, FALSE, FALSE, "alert(document.cookie)", 0 },
		};

		return axis_test_epub_build(title, NULL, parts, G_N_ELEMENTS(parts), NULL);
	}
}

#define PLATES 300

/* The Plate Atlas: one chapter of PLATES pictures, each its own item. */
static GByteArray *
plates_bytes(void)
{
	g_autoptr(GString) body = g_string_new("<h1>Plates</h1>");
	g_autofree gchar *chapter = NULL;
	g_autoptr(GByteArray) png = png_bytes();
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
	g_autofree AxisTestEpubPart *parts = g_new0(AxisTestEpubPart, PLATES + 1);
	guint i;

	for (i = 0; i < PLATES; i++)
		g_string_append_printf(body, "<img src=\"img/p%u.png\" alt=\"\"/>", i);
	chapter = axis_test_epub_chapter(body->str);
	parts[0] = (AxisTestEpubPart){ "OEBPS/ch1.xhtml", "application/xhtml+xml", NULL, TRUE, FALSE, chapter, 0 };
	for (i = 0; i < PLATES; i++) {
		gchar *name = g_strdup_printf("OEBPS/img/p%u.png", i);

		g_ptr_array_add(names, name);
		parts[i + 1] = (AxisTestEpubPart){ name, "image/png", NULL, FALSE, FALSE, (const gchar *)png->data,
			png->len };
	}
	return axis_test_epub_build("The Plate Atlas", NULL, parts, PLATES + 1, NULL);
}

/* The items of the manifest (1-based), as the image route numbers them. */
#define ITEM_PNG  6
#define ITEM_GIF  7
#define ITEM_SVG  8
#define ITEM_EVIL 9

static void
write_bytes(
	const gchar  *dir,
	const gchar  *rel,
	const guint8 *bytes,
	gsize         length
){
	g_autofree gchar *path = g_build_filename(dir, rel, NULL);
	g_autofree gchar *parent = g_path_get_dirname(path);
	g_autoptr(GError) error = NULL;

	g_assert_cmpint(g_mkdir_with_parents(parent, 0755), ==, 0);
	g_assert_true(g_file_set_contents(path, (const gchar *)bytes, (gssize)length, &error));
	g_assert_no_error(error);
}

static void
exec_sql(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static void
exec_sql(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	va_list ap;

	va_start(ap, format);
	sql = g_strdup_vprintf(format, ap);
	va_end(ap);
	axis_test_db_exec(fx->t->db, sql);
}

static gint64
add_book(
	Fixture     *fx,
	const gchar *title,
	gint64       root
){
	g_autofree gchar *t = axis_test_library_q(fx->t, "INSERT INTO meta_title (kind, title, provider, provider_id)"
		" VALUES ('book', '%s', 'openlibrary', 'OL%uW') RETURNING id", title, g_str_hash(title) % 1000000);

	return axis_test_library_n(fx->t, "INSERT INTO book (title_id, profile_id, root_id) VALUES (%s,"
		" (SELECT min(id) FROM book_profile), %" G_GINT64_FORMAT ") RETURNING id", t, root);
}

/* Links the scanned file @rel_path of @root to @book as @format. */
static gint64
add_file(
	Fixture     *fx,
	gint64       book,
	gint64       root,
	const gchar *rel_path,
	const gchar *format
){
	gint64 file = axis_test_library_n(fx->t, "SELECT id FROM library_file WHERE root_id = %" G_GINT64_FORMAT
		" AND rel_path = '%s'", root, rel_path);

	g_assert_cmpint(file, >, 0);
	return axis_test_library_n(fx->t, "INSERT INTO book_file (book_id, file_id, format, size_bytes, came, language)"
		" SELECT %" G_GINT64_FORMAT ", id, '%s', size, 'hand', 'en' FROM library_file WHERE id = %" G_GINT64_FORMAT
		" RETURNING id", book, format, file);
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *books_dir = NULL;
	g_autofree gchar *ingest_dir = NULL;
	AxisWebPreviewOptions options;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	axis_session_store_set_idle_seconds(30 * 24 * 3600);
	fx->t = axis_test_library_new(16);
	if (fx->t == NULL)
		return;
	fx->disk = axis_test_library_disk(fx->t, "disk1");
	fx->volume_id = axis_test_library_add_volume(fx->t, fx->disk, "Disk one");
	fx->books_root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "books", AXIS_MEDIA_BOOKS);
	fx->ingest_root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "ingest", AXIS_MEDIA_BOOKS);
	path = g_build_filename(fx->t->dir, "data", NULL);
	fx->data = axis_data_dir_open(path, &error);
	g_assert_no_error(error);

	/* The files, on the disk, then scanned into the index. */
	books_dir = g_build_filename(fx->disk, "books", NULL);
	ingest_dir = g_build_filename(fx->disk, "ingest", NULL);
	{
		g_autoptr(GByteArray) ledger = ledger_bytes("The Saltmere Ledger");
		g_autoptr(GByteArray) other = ledger_bytes("Copper Lanterns at Sea");
		AxisTestEpubPart lock_parts[] = {
			{ "OEBPS/ch1.xhtml", "application/xhtml+xml", NULL, TRUE, FALSE, "<html/>", 0 },
		};
		g_autoptr(GByteArray) locked = axis_test_epub_build("The Locked Harbour", NULL, lock_parts, 1,
			"META-INF/rights.xml");
		guint8 *pdf = g_malloc(PDF_BYTES);

		memset(pdf, 'p', PDF_BYTES);
		memcpy(pdf, "%PDF-1.4\n", 9);
		write_bytes(books_dir, "Ann Example/The Saltmere Ledger/The Saltmere Ledger.epub", ledger->data, ledger->len);
		write_bytes(books_dir, "Ann Example/Copper Lanterns at Sea/Copper Lanterns at Sea.epub", other->data,
			other->len);
		write_bytes(books_dir, "Ann Example/Copper Lanterns/Copper Lanterns \xc3\x89" "dition \"1\".pdf", pdf,
			PDF_BYTES);
		write_bytes(books_dir, "Ann Example/The Tidewater Clock/The Tidewater Clock.mobi",
			(const guint8 *)"BOOKMOBI made up", 16);
		write_bytes(books_dir, "Ann Example/The Gull Road/The Gull Road.azw3", (const guint8 *)"BOOKMOBI made up", 16);
		write_bytes(books_dir, "Ann Example/The Locked Harbour/The Locked Harbour.epub", locked->data, locked->len);
		write_bytes(ingest_dir, "The Saltmere Ledger.epub", ledger->data, ledger->len);
		{
			g_autoptr(GByteArray) plates = plates_bytes();

			write_bytes(books_dir, "Ann Example/The Plate Atlas/The Plate Atlas.epub", plates->data, plates->len);
		}
		g_free(pdf);
	}
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->books_root));
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->ingest_root));
	exec_sql(fx, "UPDATE library_root SET mode = 'handover' WHERE id = %" G_GINT64_FORMAT, fx->ingest_root);

	fx->ledger = add_book(fx, "The Saltmere Ledger", fx->books_root);
	fx->ledger_file = add_file(fx, fx->ledger, fx->books_root,
		"Ann Example/The Saltmere Ledger/The Saltmere Ledger.epub", "epub");
	fx->other = add_book(fx, "Copper Lanterns at Sea", fx->books_root);
	fx->other_file = add_file(fx, fx->other, fx->books_root,
		"Ann Example/Copper Lanterns at Sea/Copper Lanterns at Sea.epub", "kepub");
	fx->plates = add_book(fx, "The Plate Atlas", fx->books_root);
	add_file(fx, fx->plates, fx->books_root, "Ann Example/The Plate Atlas/The Plate Atlas.epub", "epub");
	fx->lanterns = add_book(fx, "Copper Lanterns", fx->books_root);
	add_file(fx, fx->lanterns, fx->books_root, "Ann Example/Copper Lanterns/Copper Lanterns \xc3\x89" "dition \"1\".pdf",
		"pdf");
	fx->mobi = add_book(fx, "The Tidewater Clock", fx->books_root);
	add_file(fx, fx->mobi, fx->books_root, "Ann Example/The Tidewater Clock/The Tidewater Clock.mobi", "mobi");
	fx->azw3 = add_book(fx, "The Gull Road", fx->books_root);
	add_file(fx, fx->azw3, fx->books_root, "Ann Example/The Gull Road/The Gull Road.azw3", "azw3");
	fx->locked = add_book(fx, "The Locked Harbour", fx->books_root);
	add_file(fx, fx->locked, fx->books_root, "Ann Example/The Locked Harbour/The Locked Harbour.epub", "epub");
	fx->handed = add_book(fx, "The Saltmere Ledger Again", fx->ingest_root);
	add_file(fx, fx->handed, fx->ingest_root, "The Saltmere Ledger.epub", "epub");

	fx->settings = axis_settings_new();
	fx->web_settings = axis_web_settings_new(fx->settings, fx->t->pool);
	fx->meta = axis_meta_new(fx->t->pool, fx->settings, fx->data, &error);
	g_assert_no_error(error);
	fx->books = axis_books_new(fx->t->pool, fx->settings, fx->meta, NULL, NULL, fx->t->storage);
	fx->probe = axis_probe_new(fx->t->pool, fx->t->storage, NULL);
	memset(&options, 0, sizeof(options));
	options.max_streams = AXIS_WEB_PREVIEW_MAX_STREAMS;
	options.chunk_bytes = 16 * 1024;
	options.stall_ms = 60000;
	options.tick_ms = 100;
	fx->preview = axis_web_preview_new(fx->t->storage, fx->probe, NULL, &options);
	axis_books_set_preview(fx->books, fx->preview);

	fx->registry = axis_module_registry_new();
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_settings_get_module(), fx->web_settings,
		&error));
	{
		static AxisModuleInfo meta_stand_in;

		meta_stand_in.id = AXIS_META_MODULE_ID;
		meta_stand_in.name = "Metadata";
		g_assert_true(axis_module_registry_register(fx->registry, &meta_stand_in, NULL, &error));
	}
	axis_test_books_register_dependencies(fx->registry);
	g_assert_true(axis_module_registry_register(fx->registry, axis_books_get_module(), fx->books, &error));
	g_assert_no_error(error);
	g_assert_true(axis_settings_add_modules(fx->settings, fx->registry, &error));
	g_assert_true(axis_settings_load(fx->settings, fx->t->pool, &error));
	g_assert_true(axis_module_state_load(fx->registry, fx->t->pool, &error));
	g_assert_no_error(error);
	axis_web_settings_sync(fx->web_settings);
	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_BOOKS_MODULE_ID, TRUE, &error));
	g_assert_no_error(error);

	fx->server = htmx_server_new();
	g_assert_true(htmx_server_listen_on(fx->server, "127.0.0.1", 0, &error));
	fx->auth = axis_web_auth_new(NULL, "", AXIS_SECURE_COOKIES_AUTO, &error);
	g_assert_no_error(error);
	fx->web = axis_web_new(fx->server, fx->registry, fx->auth);
	g_assert_true(htmx_server_start(fx->server, &error));
	g_assert_true(axis_module_registry_start_all(fx->registry, &error));
	g_assert_no_error(error);
	/* The people, in memory (ids 1 to 4 in this order) and in the database,
	 * where a place refers to its person. */
	fx->admin = axis_web_auth_open_test_session(fx->auth, "root", AXIS_USER_ROLE_ADMIN);
	fx->viewer = axis_web_auth_open_test_session(fx->auth, "viewer", AXIS_USER_ROLE_USER);
	fx->reader = axis_web_auth_open_test_session(fx->auth, "reader", AXIS_USER_ROLE_USER);
	fx->asker = axis_web_auth_open_test_session(fx->auth, "asker", AXIS_USER_ROLE_REQUESTER);
	axis_web_auth_set_test_books_in_hand(fx->auth, "reader", TRUE);
	axis_test_db_exec(fx->t->db, "INSERT INTO app_user (id, username, password_hash, role, books_in_hand)"
		" OVERRIDING SYSTEM VALUE VALUES (1, 'root', '$argon2id$made-up', 'admin', false),"
		" (2, 'viewer', '$argon2id$made-up', 'user', false), (3, 'reader', '$argon2id$made-up', 'user', true),"
		" (4, 'asker', '$argon2id$made-up', 'requester', false)");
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
	axis_web_preview_stop(fx->preview);
	axis_books_stop(fx->books);
	axis_module_registry_stop_all(fx->registry);
	axis_web_settings_stop(fx->web_settings);
	axis_meta_stop(fx->meta);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_web_free(fx->web);
	axis_web_auth_free(fx->auth);
	g_object_unref(fx->server);
	axis_module_registry_free(fx->registry);
	axis_books_unref(fx->books);
	axis_web_preview_unref(fx->preview);
	axis_probe_unref(fx->probe);
	axis_meta_unref(fx->meta);
	axis_web_settings_free(fx->web_settings);
	axis_settings_unref(fx->settings);
	axis_data_dir_unref(fx->data);
	g_free(fx->disk);
	g_free(fx->admin);
	g_free(fx->viewer);
	g_free(fx->reader);
	g_free(fx->asker);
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

static AxisTestReply
get_with(
	Fixture            *fx,
	const gchar        *cookie,
	const gchar        *method,
	const gchar        *path,
	const gchar *const *extra
){
	return axis_test_web_request(fx->session, fx->port, method, path, cookie, extra, NULL);
}

static guint
status_of(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *path
){
	AxisTestReply reply = get_as(fx, cookie, path);
	guint status = reply.status;

	axis_test_reply_clear(&reply);
	return status;
}

static void
assert_contains(
	const gchar *haystack,
	const gchar *needle
){
	if (haystack == NULL || strstr(haystack, needle) == NULL)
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

/* Every value of the response header @name, in order. */
static GPtrArray *
header_values(
	AxisTestReply *reply,
	const gchar   *name
){
	GPtrArray *values = g_ptr_array_new_with_free_func(g_free);
	SoupMessageHeadersIter iter;
	const gchar *n;
	const gchar *v;

	soup_message_headers_iter_init(&iter, soup_message_get_response_headers(reply->message));
	while (soup_message_headers_iter_next(&iter, &n, &v)) {
		if (g_ascii_strcasecmp(n, name) == 0)
			g_ptr_array_add(values, g_strdup(v));
	}
	return values;
}

/* A page's answer: the page's policy alone, nosniff and no-store. */
static void
assert_page_headers(AxisTestReply *reply)
{
	g_autoptr(GPtrArray) csp = header_values(reply, "Content-Security-Policy");

	g_assert_cmpuint(csp->len, ==, 1);
	g_assert_cmpstr(g_ptr_array_index(csp, 0), ==, AXIS_WEB_CSP);
	g_assert_cmpstr(axis_test_reply_header(reply, "Cache-Control"), ==, "no-store");
	g_assert_cmpstr(axis_test_reply_header(reply, "X-Content-Type-Options"), ==, "nosniff");
}

/* An answer of a book's bytes: the page's policy and the sandbox, two
 * policies; nosniff and no-store. */
static void
assert_bytes_headers(AxisTestReply *reply)
{
	g_autoptr(GPtrArray) csp = header_values(reply, "Content-Security-Policy");

	g_assert_cmpuint(csp->len, ==, 2);
	g_assert_cmpstr(g_ptr_array_index(csp, 0), ==, AXIS_WEB_CSP);
	g_assert_cmpstr(g_ptr_array_index(csp, 1), ==, SANDBOX);
	g_assert_cmpstr(axis_test_reply_header(reply, "Cache-Control"), ==, "no-store");
	g_assert_cmpstr(axis_test_reply_header(reply, "X-Content-Type-Options"), ==, "nosniff");
}

static gchar *
path_of(
	gint64       book,
	const gchar *rest
){
	return g_strdup_printf("/books/%" G_GINT64_FORMAT "%s", book, rest);
}

static gint64
query_int(
	Fixture     *fx,
	const gchar *sql
){
	return axis_test_library_n(fx->t, "%s", sql);
}

/* ── Tests ──────────────────────────────────────────────────────── */

/*
 * /web/books/read-numbers: a number with a leading zero, 0, or 10 digits
 * answers as an address that does not exist; a ?to= of 257 bytes, or not
 * UTF-8, leads to the first page.
 */
static void
test_read_numbers(Fixture *fx, gconstpointer data)
{
	static const gchar *const bad[] = {
		"/read/01", "/read/0", "/read/1234567890", "/read/1/0", "/read/1/01", "/read/1/2x", "/read/-1",
		"/read/image/0/6", "/read/image/1/06", "/read/x", "/read/5001", "/read/1/201", "/read/1/3", "/read/6",
		NULL
	};
	guint i;

	for (i = 0; bad[i] != NULL; i++) {
		g_autofree gchar *path = path_of(fx->ledger, bad[i]);

		if (status_of(fx, fx->admin, path) != 404)
			g_error("%s did not answer 404", path);
	}
	g_assert_cmpuint(status_of(fx, fx->admin, "/books/0123/read"), ==, 404);
	g_assert_cmpuint(status_of(fx, fx->admin, "/books/9999999/read"), ==, 404);
	{
		g_autofree gchar *fill = g_strnfill(AXIS_BOOK_CHAPTER_MAX_TO + 1, 'a');
		g_autofree gchar *too_long = g_strdup_printf("/books/%" G_GINT64_FORMAT "/read/1?to=%s", fx->ledger, fill);
		g_autofree gchar *invalid = path_of(fx->ledger, "/read/1?to=%ff%fe");
		g_autofree gchar *unknown = path_of(fx->ledger, "/read/1?to=nowhere");
		AxisTestReply reply;

		reply = get_as(fx, fx->admin, too_long);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "Page 1 of 2");
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->admin, invalid);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "Page 1 of 2");
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->admin, unknown);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "Page 1 of 2");
		axis_test_reply_clear(&reply);
	}
	/* ?to= that is found: 303 to its page, at bk-N. */
	{
		g_autofree gchar *to = path_of(fx->ledger, "/read/1?to=far");
		AxisTestReply reply = get_as(fx, fx->admin, to);
		g_autofree gchar *expected = path_of(fx->ledger, "/read/1/2#bk-2");

		g_assert_cmpuint(reply.status, ==, 303);
		g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, expected);
		axis_test_reply_clear(&reply);
	}
}

/*
 * /web/books/read-previous-last: Previous on an item's first page links to
 * the previous item's /last, which answers 303 to its last page, or, when
 * that item cannot be read, to its first address, which says why; Next
 * passes a spine item that is not XHTML.
 */
static void
test_read_previous_last(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *two = path_of(fx->ledger, "/read/2");
	g_autofree gchar *last = path_of(fx->ledger, "/read/1/last");
	g_autofree gchar *broken_last = path_of(fx->ledger, "/read/4/last");
	g_autofree gchar *broken = path_of(fx->ledger, "/read/4");
	g_autofree gchar *expected = NULL;
	AxisTestReply reply;

	reply = get_as(fx, fx->reader, two);
	g_assert_cmpuint(reply.status, ==, 200);
	expected = g_strdup_printf("href=\"%s\"", last);
	assert_contains(reply.body, expected);
	/* Next passes item 3 (a stylesheet) to item 4. */
	g_clear_pointer(&expected, g_free);
	expected = g_strdup_printf("href=\"%s\"", broken);
	assert_contains(reply.body, expected);
	axis_test_reply_clear(&reply);

	reply = get_as(fx, fx->reader, last);
	g_assert_cmpuint(reply.status, ==, 303);
	g_clear_pointer(&expected, g_free);
	expected = path_of(fx->ledger, "/read/1/2");
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, expected);
	axis_test_reply_clear(&reply);

	reply = get_as(fx, fx->reader, broken_last);
	g_assert_cmpuint(reply.status, ==, 303);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, broken);
	axis_test_reply_clear(&reply);

	reply = get_as(fx, fx->reader, broken);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Axis cannot show this chapter: the document type declaration has an internal subset");
	assert_contains(reply.body, ">Download</a>");
	assert_contains(reply.body, ">Previous</a>");
	assert_contains(reply.body, ">Contents</a>");
	axis_test_reply_clear(&reply);

	/* Item 3 is not XHTML: it says so. */
	{
		g_autofree gchar *css = path_of(fx->ledger, "/read/3");

		reply = get_as(fx, fx->reader, css);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "Axis cannot show this chapter: it is a part of the book that Axis does not show.");
		assert_lacks(reply.body, "color: red");
		axis_test_reply_clear(&reply);
	}
}

/*
 * /web/books/read-place: the place is kept for each person, never shown to
 * another, and starts again when the book's file changed; a ?to= and a /last
 * redirect write nothing; a page asked cross-site writes nothing; places go
 * with their person and with their book.
 */
static void
test_read_place(Fixture *fx, gconstpointer data)
{
	static const gchar *const cross_site[] = { "Sec-Fetch-Site", "cross-site", NULL };
	static const gchar *const same_site[] = { "Sec-Fetch-Site", "same-site", NULL };
	static const gchar *const same_origin[] = { "Sec-Fetch-Site", "same-origin", NULL };
	static const gchar *const typed[] = { "Sec-Fetch-Site", "none", NULL };
	g_autofree gchar *page2 = path_of(fx->ledger, "/read/1/2");
	g_autofree gchar *item2 = path_of(fx->ledger, "/read/2");
	g_autofree gchar *book = path_of(fx->ledger, "");
	g_autofree gchar *contents = path_of(fx->ledger, "/read");
	g_autofree gchar *continue_href = NULL;
	AxisTestReply reply;

	/* Asked from another site: shown, and nothing written. */
	reply = get_with(fx, fx->reader, "GET", page2, cross_site);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	reply = get_with(fx, fx->reader, "GET", page2, same_site);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_place"), ==, 0);
	/* ?to= and /last redirect, and write nothing. */
	{
		g_autofree gchar *to = path_of(fx->ledger, "/read/1?to=far");
		g_autofree gchar *last = path_of(fx->ledger, "/read/1/last");

		g_assert_cmpuint(status_of(fx, fx->reader, to), ==, 303);
		g_assert_cmpuint(status_of(fx, fx->reader, last), ==, 303);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_place"), ==, 0);
	}
	/* From Axis's own page, or typed: written. */
	reply = get_with(fx, fx->reader, "GET", page2, same_origin);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_place WHERE user_id = 3 AND item = 1 AND page = 2"), ==, 1);
	reply = get_with(fx, fx->admin, "GET", item2, typed);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_place WHERE user_id = 1 AND item = 2 AND page = 1"), ==, 1);

	/* Each person sees their own place on the book's page and its contents. */
	continue_href = g_strdup_printf("href=\"%s\"", page2);
	reply = get_as(fx, fx->reader, book);
	assert_contains(reply.body, "Continue reading");
	assert_contains(reply.body, continue_href);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->reader, contents);
	assert_contains(reply.body, "Continue reading");
	assert_contains(reply.body, continue_href);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, book);
	assert_lacks(reply.body, continue_href);
	axis_test_reply_clear(&reply);

	/* Another file of the book: the place starts again, and the contents
	 * say so. */
	exec_sql(fx, "DELETE FROM book_file WHERE book_id = %" G_GINT64_FORMAT, fx->ledger);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_place WHERE user_id = 3 AND book_file_id IS NULL"), ==, 1);
	fx->ledger_file = add_file(fx, fx->ledger, fx->books_root, "Ann Example/The Saltmere Ledger/The Saltmere Ledger.epub",
		"epub");
	reply = get_as(fx, fx->reader, contents);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Start reading");
	assert_contains(reply.body, "Your place was in another file of this book");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->reader, book);
	assert_contains(reply.body, "Start reading");
	axis_test_reply_clear(&reply);

	/* Places go with their person and with their book. */
	axis_test_db_exec(fx->t->db, "DELETE FROM app_user WHERE id = 3");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_place WHERE user_id = 3"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_place"), ==, 1);
	exec_sql(fx, "DELETE FROM book WHERE id = %" G_GINT64_FORMAT, fx->ledger);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_place"), ==, 0);
}

/*
 * /web/books/read-rights (and the reading and Download part of
 * /web/books/rights): an administrator, a user with and without the switch,
 * a requester, the module off, a book handed over, and the image route with
 * another book's file number.
 */
static void
test_read_rights(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *image = g_strdup_printf("/books/%" G_GINT64_FORMAT "/read/image/%" G_GINT64_FORMAT "/%d",
		fx->ledger, fx->ledger_file, ITEM_PNG);
	g_auto(GStrv) routes = g_new0(gchar *, 7);
	g_autofree gchar *book = path_of(fx->ledger, "");
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;
	guint i;

	routes[0] = path_of(fx->ledger, "/read");
	routes[1] = path_of(fx->ledger, "/read/1");
	routes[2] = path_of(fx->ledger, "/read/1/2");
	routes[3] = path_of(fx->ledger, "/read/1/last");
	routes[4] = g_strdup(image);
	routes[5] = path_of(fx->ledger, "/file");
	for (i = 0; routes[i] != NULL; i++) {
		guint expected = i == 3 ? 303 : 200;

		g_assert_cmpuint(status_of(fx, fx->admin, routes[i]), ==, expected);
		g_assert_cmpuint(status_of(fx, fx->reader, routes[i]), ==, expected);
		reply = get_as(fx, fx->viewer, routes[i]);
		g_assert_cmpuint(reply.status, ==, 403);
		assert_contains(reply.body, "You may not read or download books: an administrator can allow it under Users.");
		axis_test_reply_clear(&reply);
		/* A requester is no one in the engine's pages. */
		reply = get_as(fx, fx->asker, routes[i]);
		g_assert_cmpuint(reply.status, !=, 200);
		g_assert_cmpuint(reply.status, !=, 403);
		assert_lacks(reply.body, "The Saltmere Ledger");
		axis_test_reply_clear(&reply);
	}
	/* The book's page: Read and Download for whoever may (each has a
	 * place now, from the pages above). */
	reply = get_as(fx, fx->admin, book);
	assert_contains(reply.body, "Continue reading");
	assert_contains(reply.body, ">Download</a>");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->reader, book);
	assert_contains(reply.body, "Continue reading");
	assert_contains(reply.body, ">Download</a>");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, book);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "Start reading");
	assert_lacks(reply.body, "Continue reading");
	assert_lacks(reply.body, ">Download</a>");
	assert_lacks(reply.body, "/read");
	axis_test_reply_clear(&reply);

	/* A book handed over to an ingest folder is not read here. */
	{
		g_autofree gchar *handed = path_of(fx->handed, "/read");
		g_autofree gchar *handed_file = path_of(fx->handed, "/file");
		g_autofree gchar *handed_page = path_of(fx->handed, "");

		g_assert_cmpuint(status_of(fx, fx->admin, handed), ==, 404);
		g_assert_cmpuint(status_of(fx, fx->admin, handed_file), ==, 404);
		reply = get_as(fx, fx->admin, handed_page);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_lacks(reply.body, "Start reading");
		assert_lacks(reply.body, ">Download</a>");
		axis_test_reply_clear(&reply);
	}
	/* The image route with another book's file number. */
	{
		g_autofree gchar *wrong = g_strdup_printf("/books/%" G_GINT64_FORMAT "/read/image/%" G_GINT64_FORMAT "/%d",
			fx->ledger, fx->other_file, ITEM_PNG);
		g_autofree gchar *right = g_strdup_printf("/books/%" G_GINT64_FORMAT "/read/image/%" G_GINT64_FORMAT "/%d",
			fx->other, fx->other_file, ITEM_PNG);

		g_assert_cmpuint(status_of(fx, fx->admin, wrong), ==, 404);
		g_assert_cmpuint(status_of(fx, fx->admin, right), ==, 200);
	}
	/* The switch turned off takes effect at the next request. */
	axis_web_auth_set_test_books_in_hand(fx->auth, "reader", FALSE);
	g_assert_cmpuint(status_of(fx, fx->reader, routes[0]), ==, 403);
	axis_web_auth_set_test_books_in_hand(fx->auth, "reader", TRUE);

	/* The module off: none of them is there. */
	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_BOOKS_MODULE_ID, FALSE, &error));
	g_assert_no_error(error);
	for (i = 0; routes[i] != NULL; i++)
		g_assert_cmpuint(status_of(fx, fx->admin, routes[i]), ==, 404);
}

/*
 * /web/books/read-not-epub: a PDF, a MOBI and an AZW3 offer Download and no
 * Read; a locked EPUB and a chapter that cannot be shown say why and offer
 * Download.
 */
static void
test_read_not_epub(Fixture *fx, gconstpointer data)
{
	struct
	{
		gint64       book;
		const gchar *says;
	} cases[] = {
		{ fx->lanterns, "This book is a PDF. Download it to read it." },
		{ fx->mobi, "This book is a MOBI file. Axis reads it through an EPUB copy that it makes; until then, download "
		  "it to read it." },
		{ fx->azw3, "This book is an AZW3 file. Axis reads it through an EPUB copy that it makes; until then, "
		  "download it to read it." },
		{ fx->locked, "Axis cannot show this book: it holds META-INF/rights.xml, the mark of Adobe&#39;s DRM" },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *page = path_of(cases[i].book, "");
		g_autofree gchar *read = path_of(cases[i].book, "/read");
		g_autofree gchar *file = path_of(cases[i].book, "/file");
		g_autofree gchar *download = g_strdup_printf("href=\"%s\"", file);
		AxisTestReply reply = get_as(fx, fx->reader, page);

		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, cases[i].says);
		assert_contains(reply.body, download);
		assert_lacks(reply.body, "Start reading");
		axis_test_reply_clear(&reply);
		if (cases[i].book == fx->mobi || cases[i].book == fx->azw3) {
			/* Stage 2c: no copy yet.  The page says so, and Read asks for
			 * one as a conversion that someone waits on. */
			gint64 conversion;

			reply = get_as(fx, fx->reader, page);
			assert_contains(reply.body, "Axis makes an EPUB copy of this book in the background");
			axis_test_reply_clear(&reply);
			reply = get_as(fx, fx->reader, read);
			g_assert_cmpuint(reply.status, ==, 200);
			assert_contains(reply.body, "Axis is making an EPUB copy of this book, for reading and sending.");
			assert_contains(reply.body, download);
			assert_lacks(reply.body, "Start reading");
			assert_lacks(reply.body, "/file/epub");
			axis_test_reply_clear(&reply);
			conversion = axis_test_library_n(fx->t, "SELECT c.id FROM book_conversion c JOIN book_file f ON"
				" f.id = c.book_file_id WHERE f.book_id = %" G_GINT64_FORMAT " AND c.state = 'queued'", cases[i].book);
			g_assert_cmpint(conversion, >, 0);
			g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM job WHERE dedupe_key ="
				" 'books.convert-now:%" G_GINT64_FORMAT "' AND priority = 10 AND state = 'queued'", conversion), ==, 1);
			/* Asked again: the same conversion, no second. */
			g_assert_cmpuint(status_of(fx, fx->reader, read), ==, 200);
			g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_conversion c JOIN book_file f ON"
				" f.id = c.book_file_id WHERE f.book_id = %" G_GINT64_FORMAT, cases[i].book), ==, 1);
			g_assert_cmpuint(status_of(fx, fx->reader, file), ==, 200);
			{
				g_autofree gchar *epub = path_of(cases[i].book, "/file/epub");

				g_assert_cmpuint(status_of(fx, fx->reader, epub), ==, 404);
			}
		} else if (cases[i].book != fx->locked) {
			g_assert_cmpuint(status_of(fx, fx->reader, read), ==, 404);
		} else {
			reply = get_as(fx, fx->reader, read);
			g_assert_cmpuint(reply.status, ==, 200);
			assert_contains(reply.body, "Axis cannot show this book: it holds META-INF/rights.xml");
			assert_contains(reply.body, download);
			axis_test_reply_clear(&reply);
		}
	}
}

/*
 * /web/books/read-unopened: a file that Axis may not open is the reason that
 * the book's page and the reader give, and takes neither page away.
 */
static void
test_read_unopened(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *file = g_build_filename(fx->disk, "books", "Ann Example", "The Saltmere Ledger",
		"The Saltmere Ledger.epub", NULL);
	static const gchar *const rests[] = { "", "/read" };
	guint i;

	if (geteuid() == 0) {
		g_test_skip("root opens every file");
		return;
	}
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*could not be opened to be read*");
	g_assert_cmpint(g_chmod(file, 0), ==, 0);
	for (i = 0; i < G_N_ELEMENTS(rests); i++) {
		g_autofree gchar *path = path_of(fx->ledger, rests[i]);
		AxisTestReply reply = get_as(fx, fx->reader, path);

		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "Axis cannot show this book: Axis cannot open its file now.");
		assert_lacks(reply.body, "Download it to read it");
		assert_lacks(reply.body, "Start reading");
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpint(g_chmod(file, 0644), ==, 0);
	{
		g_autofree gchar *path = path_of(fx->ledger, "");
		AxisTestReply reply = get_as(fx, fx->reader, path);

		assert_contains(reply.body, "Start reading");
		axis_test_reply_clear(&reply);
	}
}

/*
 * /web/books/read-csp: every reader page carries AXIS_WEB_CSP unchanged and
 * alone; the image answers, and the file's 200, 206 and HEAD answers, carry
 * it and the sandbox policy as two policies.  And /book-read/image/checked
 * through the route: an image is served only with its proved type; an SVG,
 * a script named .jpg, an image of 1,001 frames and an item not in the
 * manifest give 404.
 */
static void
test_read_csp(Fixture *fx, gconstpointer data)
{
	static const gchar *const range[] = { "Range", "bytes=0-9", NULL };
	g_auto(GStrv) pages = g_new0(gchar *, 5);
	AxisTestReply reply;
	guint i;

	pages[0] = path_of(fx->ledger, "/read");
	pages[1] = path_of(fx->ledger, "/read/1");
	pages[2] = path_of(fx->ledger, "/read/1/2");
	pages[3] = path_of(fx->ledger, "/read/2");
	for (i = 0; pages[i] != NULL; i++) {
		reply = get_as(fx, fx->reader, pages[i]);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_page_headers(&reply);
		axis_test_reply_clear(&reply);
	}
	/* The image: its type from its first bytes. */
	{
		g_autofree gchar *png = g_strdup_printf("/books/%" G_GINT64_FORMAT "/read/image/%" G_GINT64_FORMAT "/%d",
			fx->ledger, fx->ledger_file, ITEM_PNG);
		guint refused[] = { ITEM_GIF, ITEM_SVG, ITEM_EVIL, 1, 2, 10, 5000 };

		reply = get_as(fx, fx->reader, png);
		g_assert_cmpuint(reply.status, ==, 200);
		g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Type"), ==, "image/png");
		g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Disposition"), ==, "inline");
		g_assert_cmpuint(reply.length, ==, 45);
		g_assert_true(memcmp(reply.body, "\x89PNG", 4) == 0);
		assert_bytes_headers(&reply);
		axis_test_reply_clear(&reply);
		for (i = 0; i < G_N_ELEMENTS(refused); i++) {
			g_autofree gchar *path = g_strdup_printf("/books/%" G_GINT64_FORMAT "/read/image/%" G_GINT64_FORMAT "/%u",
				fx->ledger, fx->ledger_file, refused[i]);

			reply = get_as(fx, fx->reader, path);
			g_assert_cmpuint(reply.status, ==, 404);
			assert_lacks(reply.body, "alert(");
			axis_test_reply_clear(&reply);
		}
	}
	/* The file: 200, 206 and HEAD. */
	{
		g_autofree gchar *file = path_of(fx->ledger, "/file");

		reply = get_as(fx, fx->reader, file);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_bytes_headers(&reply);
		axis_test_reply_clear(&reply);
		reply = get_with(fx, fx->reader, "GET", file, range);
		g_assert_cmpuint(reply.status, ==, 206);
		g_assert_cmpuint(reply.length, ==, 10);
		g_assert_true(memcmp(reply.body, "PK\003\004", 4) == 0);
		assert_bytes_headers(&reply);
		axis_test_reply_clear(&reply);
		reply = get_with(fx, fx->reader, "HEAD", file, NULL);
		g_assert_cmpuint(reply.status, ==, 200);
		g_assert_cmpuint(reply.length, ==, 0);
		assert_bytes_headers(&reply);
		axis_test_reply_clear(&reply);
	}
}

/*
 * /web/books/read-no-history: every reader page has hx-history="false"
 * outside the hx-disable container, and no-store; and /book-read/chapter/
 * htmx-and-ids through the route: the content sits under hx-disable.
 */
static void
test_read_no_history(Fixture *fx, gconstpointer data)
{
	g_auto(GStrv) pages = g_new0(gchar *, 4);
	guint i;

	pages[0] = path_of(fx->ledger, "/read");
	pages[1] = path_of(fx->ledger, "/read/1");
	pages[2] = path_of(fx->ledger, "/read/2");
	for (i = 0; pages[i] != NULL; i++) {
		AxisTestReply reply = get_as(fx, fx->reader, pages[i]);
		const gchar *wrapper = strstr(reply.body, "<div class=\"book-reader\" hx-history=\"false\">");
		const gchar *content = strstr(reply.body, "hx-disable=\"\"");

		g_assert_cmpuint(reply.status, ==, 200);
		g_assert_nonnull(wrapper);
		g_assert_cmpstr(axis_test_reply_header(&reply, "Cache-Control"), ==, "no-store");
		if (i > 0) {
			/* The article is inside the wrapper, and the wrapper not inside
			 * the article. */
			g_assert_nonnull(content);
			g_assert_true(wrapper < content);
			assert_contains(reply.body, "<article class=\"book-text\"");
		}
		axis_test_reply_clear(&reply);
	}
	/* A page of a chapter: the book's text, its picture through Axis, its
	 * outside link as text, and lazy images. */
	{
		g_autofree gchar *two = path_of(fx->ledger, "/read/2");
		g_autofree gchar *src = g_strdup_printf("src=\"/books/%" G_GINT64_FORMAT "/read/image/%" G_GINT64_FORMAT "/%d\"",
			fx->ledger, fx->ledger_file, ITEM_PNG);
		AxisTestReply reply = get_as(fx, fx->reader, two);

		assert_contains(reply.body, "Copper and Salt");
		assert_contains(reply.body, src);
		assert_contains(reply.body, "loading=\"lazy\"");
		assert_contains(reply.body, "decoding=\"async\"");
		assert_contains(reply.body, "<a>elsewhere</a> <bdi ");
		assert_contains(reply.body, "dir=\"ltr\"");
		assert_contains(reply.body, ">[https://www.example.org/ledger]</bdi>");
		assert_lacks(reply.body, "href=\"https://www.example.org/ledger\"");
		axis_test_reply_clear(&reply);
	}
}

/* Pumps the main loop until the reader's counts are these (at most 30
 * seconds, a guard against a hang, never a wait the test needs). */
static void
wait_counts(
	Fixture *fx,
	guint    renders,
	guint    renders_waiting,
	guint    images,
	guint    images_waiting
){
	gint64 until = g_get_monotonic_time() + 30 * G_USEC_PER_SEC;

	for (;;) {
		guint r = 0;
		guint rw = 0;
		guint im = 0;
		guint iw = 0;

		axis_books_read_get_test_counts(fx->books, &r, &rw, &im, &iw);
		if (r == renders && rw == renders_waiting && im == images && iw == images_waiting)
			return;
		if (g_get_monotonic_time() > until)
			g_error("the reader's counts stayed at %u, %u, %u, %u", r, rw, im, iw);
		g_main_context_iteration(NULL, FALSE);
		g_usleep(1000);
	}
}

/*
 * /web/books/read-busy: a third render at once waits, and past 10 seconds
 * answers 503; a request beyond the eight waiting answers 503 at once; a
 * fifth image waits, and past its sixteen answers 503.
 */
static void
test_read_busy(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = path_of(fx->ledger, "/read/1");
	g_autofree gchar *image = g_strdup_printf("/books/%" G_GINT64_FORMAT "/read/image/%" G_GINT64_FORMAT "/%d",
		fx->ledger, fx->ledger_file, ITEM_PNG);
	g_autoptr(GPtrArray) streams = g_ptr_array_new_with_free_func((GDestroyNotify)axis_test_stream_free);
	g_autofree gchar *cookie = g_strdup(fx->reader);
	guint i;

	axis_books_read_set_test_hold(fx->books, TRUE);
	/* Two renders at once, eight waiting. */
	for (i = 0; i < AXIS_BOOKS_READ_RENDERS + AXIS_BOOKS_READ_RENDERS_WAITING; i++) {
		g_ptr_array_add(streams, axis_test_stream_open(fx->port, page, cookie, 0));
		wait_counts(fx, MIN(i + 1, AXIS_BOOKS_READ_RENDERS), i + 1 > AXIS_BOOKS_READ_RENDERS ?
			i + 1 - AXIS_BOOKS_READ_RENDERS : 0, 0, 0);
	}
	/* The eleventh: 503 at once. */
	{
		g_autoptr(AxisTestStream) beyond = axis_test_stream_open(fx->port, page, cookie, 0);
		g_autofree gchar *retry = NULL;

		g_assert_cmpuint(axis_test_stream_get_status(beyond), ==, 503);
		retry = axis_test_stream_get_header(beyond, "Retry-After");
		g_assert_cmpstr(retry, ==, "5");
		g_assert_true(axis_test_stream_wait_for(beyond, AXIS_BOOKS_READ_BUSY_TEXT, 10000));
	}
	/* Four images at once, sixteen waiting, the twenty-first 503. */
	for (i = 0; i < AXIS_BOOKS_READ_IMAGES + AXIS_BOOKS_READ_IMAGES_WAITING; i++) {
		g_ptr_array_add(streams, axis_test_stream_open(fx->port, image, cookie, 0));
		wait_counts(fx, AXIS_BOOKS_READ_RENDERS, AXIS_BOOKS_READ_RENDERS_WAITING, MIN(i + 1, AXIS_BOOKS_READ_IMAGES),
			i + 1 > AXIS_BOOKS_READ_IMAGES ? i + 1 - AXIS_BOOKS_READ_IMAGES : 0);
	}
	{
		g_autoptr(AxisTestStream) beyond = axis_test_stream_open(fx->port, image, cookie, 0);

		g_assert_cmpuint(axis_test_stream_get_status(beyond), ==, 503);
	}
	/* Those that wait reach their 10 seconds: 503. */
	axis_books_read_test_expire_waits(fx->books);
	wait_counts(fx, AXIS_BOOKS_READ_RENDERS, 0, AXIS_BOOKS_READ_IMAGES, 0);
	for (i = AXIS_BOOKS_READ_RENDERS; i < AXIS_BOOKS_READ_RENDERS + AXIS_BOOKS_READ_RENDERS_WAITING; i++)
		g_assert_cmpuint(axis_test_stream_get_status(g_ptr_array_index(streams, i)), ==, 503);
	/* The held ones are answered once let go. */
	axis_books_read_set_test_hold(fx->books, FALSE);
	for (i = 0; i < AXIS_BOOKS_READ_RENDERS; i++)
		g_assert_cmpuint(axis_test_stream_get_status(g_ptr_array_index(streams, i)), ==, 200);
	wait_counts(fx, 0, 0, 0, 0);
	{
		guint first_image = AXIS_BOOKS_READ_RENDERS + AXIS_BOOKS_READ_RENDERS_WAITING;

		for (i = 0; i < AXIS_BOOKS_READ_IMAGES; i++)
			g_assert_cmpuint(axis_test_stream_get_status(g_ptr_array_index(streams, first_image + i)), ==, 200);
		for (i = AXIS_BOOKS_READ_IMAGES; i < AXIS_BOOKS_READ_IMAGES + AXIS_BOOKS_READ_IMAGES_WAITING; i++)
			g_assert_cmpuint(axis_test_stream_get_status(g_ptr_array_index(streams, first_image + i)), ==, 503);
	}
	/* And one waiting is taken when a place is free. */
	axis_books_read_set_test_hold(fx->books, TRUE);
	g_ptr_array_set_size(streams, 0);
	for (i = 0; i < AXIS_BOOKS_READ_RENDERS + 1; i++) {
		g_ptr_array_add(streams, axis_test_stream_open(fx->port, page, cookie, 0));
		wait_counts(fx, MIN(i + 1, AXIS_BOOKS_READ_RENDERS), i + 1 > AXIS_BOOKS_READ_RENDERS ? 1 : 0, 0, 0);
	}
	axis_books_read_set_test_hold(fx->books, FALSE);
	for (i = 0; i < streams->len; i++)
		g_assert_cmpuint(axis_test_stream_get_status(g_ptr_array_index(streams, i)), ==, 200);
}

/*
 * /web/books/read-image-reads: a page of 300 pictures reads the header of 100
 * of them and no more, for each view (counted through a hook, not timed).
 */
static void
test_read_image_reads(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = path_of(fx->plates, "/read/1");

	g_assert_cmpuint(axis_books_read_get_head_reads(fx->books), ==, 0);
	g_assert_cmpuint(status_of(fx, fx->admin, page), ==, 200);
	g_assert_cmpuint(axis_books_read_get_head_reads(fx->books), ==, 100);
	g_assert_cmpuint(status_of(fx, fx->admin, page), ==, 200);
	g_assert_cmpuint(axis_books_read_get_head_reads(fx->books), ==, 200);
}

static gboolean
busy_is(gpointer data)
{
	Fixture *fx = data;

	return axis_web_preview_get_n_busy(fx->preview) == GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(fx->session),
		"axis-test-busy"));
}

/* Pumps until the preview sends @busy answers (a guard of 10 seconds
 * against a hang). */
static void
wait_busy(
	Fixture *fx,
	guint    busy
){
	g_object_set_data(G_OBJECT(fx->session), "axis-test-busy", GUINT_TO_POINTER(busy));
	if (!axis_test_pump_until(busy_is, fx, 10000))
		g_error("expected %u answers being sent, there are %u", busy, axis_web_preview_get_n_busy(fx->preview));
}

/*
 * /web/books/download: Download is an attachment with filename and a single
 * filename*=UTF-8'', the type of its format, nosniff and the sandbox policy,
 * streamed through the volume guard; a ninth stream with eight running
 * answers 503.
 */
static void
test_download(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *file = path_of(fx->lanterns, "/file");
	g_autoptr(GPtrArray) streams = g_ptr_array_new_with_free_func((GDestroyNotify)axis_test_stream_free);
	AxisTestReply reply;
	const gchar *disposition;
	guint i;

	reply = get_as(fx, fx->reader, file);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpuint(reply.length, ==, PDF_BYTES);
	g_assert_true(memcmp(reply.body, "%PDF-1.4", 8) == 0);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Type"), ==, "application/pdf");
	disposition = axis_test_reply_header(&reply, "Content-Disposition");
	g_assert_cmpstr(disposition, ==, "attachment; filename=\"Copper Lanterns _dition _1_.pdf\"; "
		"filename*=UTF-8''Copper%20Lanterns%20%C3%89dition%20%221%22.pdf");
	g_assert_null(strstr(disposition, "filename*0"));
	g_assert_null(strstr(strstr(disposition, "filename*") + 1, "filename*"));
	assert_bytes_headers(&reply);
	{
		g_autoptr(GPtrArray) dispositions = header_values(&reply, "Content-Disposition");

		g_assert_cmpuint(dispositions->len, ==, 1);
	}
	axis_test_reply_clear(&reply);
	/* EPUB and KEPUB: application/epub+zip. */
	{
		g_autofree gchar *kepub = path_of(fx->other, "/file");

		reply = get_as(fx, fx->admin, kepub);
		g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Type"), ==, "application/epub+zip");
		axis_test_reply_clear(&reply);
	}
	/* The file gone from the disk: not found, through the volume guard. */
	{
		g_autofree gchar *mobi = path_of(fx->mobi, "/file");
		g_autofree gchar *on_disk = g_build_filename(fx->disk, "books", "Ann Example", "The Tidewater Clock",
			"The Tidewater Clock.mobi", NULL);

		g_assert_cmpuint(status_of(fx, fx->admin, mobi), ==, 200);
		g_assert_cmpint(g_unlink(on_disk), ==, 0);
		g_assert_cmpuint(status_of(fx, fx->admin, mobi), ==, 404);
	}
	/* Eight streams that do not read: the ninth 503. */
	for (i = 0; i < AXIS_WEB_PREVIEW_MAX_STREAMS; i++) {
		AxisTestStream *stream = axis_test_stream_open(fx->port, file, fx->reader, 4096);

		g_ptr_array_add(streams, stream);
		g_assert_true(axis_test_stream_wait_for(stream, "HTTP/1.1 200", 10000));
		axis_test_stream_set_paused(stream, TRUE);
	}
	wait_busy(fx, AXIS_WEB_PREVIEW_MAX_STREAMS);
	reply = get_as(fx, fx->reader, file);
	g_assert_cmpuint(reply.status, ==, 503);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Retry-After"), ==, "5");
	axis_test_reply_clear(&reply);
	g_ptr_array_set_size(streams, 0);
}

/* The name in HTTP's form, whatever the name. */
static void
test_disposition(void)
{
	static const struct
	{
		const gchar *name;
		const gchar *header;
	} cases[] = {
		{ "The Saltmere Ledger.epub", "attachment; filename=\"The Saltmere Ledger.epub\"; "
			"filename*=UTF-8''The%20Saltmere%20Ledger.epub" },
		{ "a\"b\\c/d%e.pdf", "attachment; filename=\"a_b_c_d_e.pdf\"; filename*=UTF-8''a%22b%5Cc%2Fd%25e.pdf" },
		{ "line\r\nInjected: yes.epub", "attachment; filename=\"line__Injected_ yes.epub\"; "
			"filename*=UTF-8''line%0D%0AInjected%3A%20yes.epub" },
		{ "The Saltmere Ledger - Ann Example (2nd ed.); copy, 'b'.epub", "attachment; filename=\"The Saltmere "
			"Ledger - Ann Example (2nd ed.)_ copy_ _b_.epub\"; filename*=UTF-8''The%20Saltmere%20Ledger%20-%20Ann%20"
			"Example%20%282nd%20ed.%29%3B%20copy%2C%20%27b%27.epub" },
		{ "Copper Lanterns.kepub.epub", "attachment; filename=\"Copper Lanterns.kepub.epub\"; "
			"filename*=UTF-8''Copper%20Lanterns.kepub.epub" },
		{ ".epub", "attachment; filename=\".epub\"; filename*=UTF-8''.epub" },
		{ "no extension.", "attachment; filename=\"no extension.\"; filename*=UTF-8''no%20extension." },
		{ "\xe2\x80\xae" "bupe.exe", "attachment; filename=\"_bupe.exe\"; filename*=UTF-8''%E2%80%AEbupe.exe" },
		{ "", "attachment; filename=\"book\"; filename*=UTF-8''book" },
		{ "\xff\xfe.epub", "attachment; filename=\"book\"; filename*=UTF-8''book" },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *header = axis_web_preview_disposition(cases[i].name);

		g_assert_cmpstr(header, ==, cases[i].header);
	}
	/* Long: 120 characters in all, 60 before the extension in ASCII, cut on
	 * a character boundary, the extension kept. */
	{
		g_autoptr(GString) name = g_string_new(NULL);
		g_autofree gchar *header = NULL;
		g_autofree gchar *ascii = g_strnfill(60, 'x');
		g_autofree gchar *expected_ascii = g_strdup_printf("filename=\"%s.epub\";", ascii);
		const gchar *star;

		for (i = 0; i < 200; i++)
			g_string_append(name, "\xc3\xa9");
		g_string_append(name, ".epub");
		header = axis_web_preview_disposition(name->str);
		{
			g_autofree gchar *underscores = g_strnfill(60, '_');
			g_autofree gchar *expected = g_strdup_printf("attachment; filename=\"%s.epub\"; ", underscores);

			g_assert_true(g_str_has_prefix(header, expected));
		}
		star = strstr(header, "filename*=UTF-8''");
		g_assert_nonnull(star);
		/* 115 characters of two bytes, each "%C3%A9", then ".epub". */
		g_assert_cmpuint(strlen(star), ==, strlen("filename*=UTF-8''") + 115 * 6 + 5);
		g_assert_true(g_str_has_suffix(star, "%C3%A9.epub"));
		g_clear_pointer(&header, g_free);
		g_string_assign(name, "");
		for (i = 0; i < 200; i++)
			g_string_append_c(name, 'x');
		g_string_append(name, ".epub");
		header = axis_web_preview_disposition(name->str);
		g_assert_nonnull(strstr(header, expected_ascii));
		g_assert_null(strchr(strstr(header, "filename*"), ';'));
	}
}


/* ── The EPUB copy of a MOBI (stage 2c) ──────────────────────────── */

/* The first match of @pattern's group 1 in @html, or NULL. */
static gchar *
first_match(
	const gchar *html,
	const gchar *pattern
){
	g_autoptr(GRegex) regex = g_regex_new(pattern, 0, 0, NULL);
	g_autoptr(GMatchInfo) match = NULL;

	g_assert_nonnull(regex);
	if (!g_regex_match(regex, html, 0, &match))
		return NULL;
	return g_match_info_fetch(match, 1);
}

/* Writing allowed, and the helpers of this build (stage 2c). */
static void
converter_ready(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_true(axis_settings_set(fx->settings, AXIS_BOOKS_SETTING_CONVERTER_DIR, AXIS_BOOK_HELPERS_DIR, &error));
	g_assert_no_error(error);
	while (g_main_context_iteration(NULL, FALSE))
		;
}

static gint64
make_copy(
	Fixture *fx,
	gint64   file
){
	AxisBooksConvertReport report;
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	g_assert_true(axis_books_convert_ask(fx->books, file, FALSE, &id, &error));
	g_assert_cmpint(id, >, 0);
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_books_convert_run(fx->books, id, 0, TRUE, NULL, &report, &error));
	g_assert_no_error(error);
	if (!g_str_has_prefix(report.outcome, "ready") && !g_str_has_prefix(report.outcome, "failed"))
		g_error("the conversion %s", report.outcome);
	axis_books_convert_report_clear(&report);
	return id;
}

static gchar *
post_as(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *token_from,
	const gchar *path,
	guint       *status
){
	AxisTestReply opened = get_as(fx, cookie, token_from);
	g_autofree gchar *token = axis_test_web_csrf_token(opened.body);
	g_autofree gchar *escaped = g_uri_escape_string(token != NULL ? token : "", NULL, TRUE);
	g_autofree gchar *body = g_strdup_printf("_csrf=%s", escaped);
	AxisTestReply reply;
	gchar *location;

	axis_test_reply_clear(&opened);
	reply = axis_test_web_request(fx->session, fx->port, "POST", path, cookie, NULL, body);
	*status = reply.status;
	location = g_strdup(axis_test_reply_header(&reply, "Location"));
	axis_test_reply_clear(&reply);
	return location;
}

/* /web/books/converted-read (13.49), /web/books/converted-download-both
 * (13.50), /web/books/converted-routes (13.85), /books/convert/upgraded
 * (13.48, the reading place) and /web/books/converted-file-missing (13.77):
 * a MOBI is read through its EPUB copy, made by the real helpers: the
 * reader's addresses name the copy; its images are at c<id>; Download
 * offers the file and the copy; a copy made again leaves the old
 * addresses: an old chapter goes to the contents, which say so, an old
 * image is not found, a place starts again; a link at the copy's name is
 * not followed; a book's file that is missing makes the copy not used. */
static void
test_converted_read(Fixture *fx, gconstpointer data)
{
	static const gchar *const same_origin[] = { "Sec-Fetch-Site", "same-origin", NULL };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *seed = g_build_filename(AXIS_SOURCE_DIR, "tests", "fuzz", "corpus", "fuzz-book-convert",
		"ok-v6-images", NULL);
	g_autofree gchar *bytes = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *contents = NULL;
	g_autofree gchar *epub = NULL;
	g_autofree gchar *start = NULL;
	g_autofree gchar *chapter = NULL;
	g_autofree gchar *image = NULL;
	g_autofree gchar *copy_param = NULL;
	g_autofree gchar *copy_file = NULL;
	AxisTestReply reply;
	gsize length = 0;
	gint64 book;
	gint64 file;
	gint64 first;
	gint64 second;

	g_assert_true(g_file_get_contents(seed, &bytes, &length, NULL));
	write_bytes(fx->disk, "books/Ann Example/The Brine Almanac/The Brine Almanac.mobi", (const guint8 *)bytes,
		length);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->books_root));
	book = add_book(fx, "The Brine Almanac", fx->books_root);
	exec_sql(fx, "WITH a AS (INSERT INTO meta_book_author (name) VALUES ('Ann Example') RETURNING id)"
		" INSERT INTO meta_book_credit (title_id, position, author_id, role) SELECT b.title_id, 0, a.id, 'author'"
		" FROM book b, a WHERE b.id = %" G_GINT64_FORMAT, book);
	file = add_file(fx, book, fx->books_root, "Ann Example/The Brine Almanac/The Brine Almanac.mobi", "mobi");
	converter_ready(fx);
	first = make_copy(fx, file);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_conversion WHERE state = 'ready'"), ==, 1);
	page = path_of(book, "");
	contents = path_of(book, "/read");
	epub = path_of(book, "/file/epub");
	copy_param = g_strdup_printf("?copy=%" G_GINT64_FORMAT, first);

	/* The book's page: Read, both downloads, the copy's sentence. */
	reply = get_as(fx, fx->reader, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Start reading");
	assert_contains(reply.body, "Download the file");
	assert_contains(reply.body, "Download as EPUB (made by Axis)");
	assert_contains(reply.body, "This book is a MOBI file. Axis reads it, and offers it as EPUB, through an EPUB copy");
	assert_contains(reply.body, "An EPUB copy that Axis made on ");
	assert_contains(reply.body, copy_param);
	assert_lacks(reply.body, "Try the EPUB copy again");
	axis_test_reply_clear(&reply);

	/* The contents, and a chapter: every address names the copy. */
	reply = get_as(fx, fx->reader, contents);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "You read an EPUB copy that Axis made of the book");
	start = first_match(reply.body, "href=\"(/books/[0-9]+/read/[^\"]*)\"[^>]*>Start reading");
	g_assert_nonnull(start);
	g_assert_nonnull(strstr(start, copy_param));
	axis_test_reply_clear(&reply);
	reply = get_with(fx, fx->reader, "GET", start, same_origin);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_place WHERE user_id = 3 AND conversion_id IS NOT NULL"),
		==, 1);
	axis_test_reply_clear(&reply);
	/* An image of the copy, at c<id>: the first that a chapter shows. */
	{
		guint n;

		for (n = 1; n <= 20 && image == NULL; n++) {
			g_autofree gchar *path = g_strdup_printf("/books/%" G_GINT64_FORMAT "/read/%u%s", book, n, copy_param);

			reply = get_as(fx, fx->reader, path);
			if (reply.status == 200) {
				g_autofree gchar *pattern = g_strdup_printf("src=\"(/books/[0-9]+/read/image/c%" G_GINT64_FORMAT
					"/[0-9]+)\"", first);

				image = first_match(reply.body, pattern);
				if (image != NULL)
					chapter = g_strdup(path);
			}
			axis_test_reply_clear(&reply);
		}
	}
	g_assert_nonnull(image);
	reply = get_as(fx, fx->reader, image);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_true(g_str_has_prefix(axis_test_reply_header(&reply, "Content-Type"), "image/"));
	axis_test_reply_clear(&reply);
	/* Another copy's image, and the book's own file's: not there. */
	{
		g_autofree gchar *other = g_strdup_printf("/books/%" G_GINT64_FORMAT "/read/image/c%" G_GINT64_FORMAT "/1",
			book, first + 1000);
		g_autofree gchar *own = g_strdup_printf("/books/%" G_GINT64_FORMAT "/read/image/%" G_GINT64_FORMAT "/1", book,
			file);

		g_assert_cmpuint(status_of(fx, fx->reader, other), ==, 404);
		g_assert_cmpuint(status_of(fx, fx->reader, own), ==, 404);
	}

	/* Download as EPUB: the copy, named <Title> - <Author>.epub. */
	reply = get_as(fx, fx->reader, epub);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Type"), ==, "application/epub+zip");
	assert_contains(axis_test_reply_header(&reply, "Content-Disposition"),
		"filename=\"The Brine Almanac - Ann Example.epub\"");
	g_assert_cmpint(reply.length, ==, query_int(fx, "SELECT size_bytes FROM book_conversion WHERE state = 'ready'"));
	g_assert_true(memcmp(reply.body, "PK\x03\x04", 4) == 0);
	axis_test_reply_clear(&reply);
	/* And the file as it arrived. */
	{
		g_autofree gchar *own = path_of(book, "/file");

		reply = get_as(fx, fx->reader, own);
		g_assert_cmpuint(reply.status, ==, 200);
		g_assert_cmpuint(reply.length, ==, length);
		axis_test_reply_clear(&reply);
	}

	/* The copy removed: not served; made again, as someone waits. */
	copy_file = g_build_filename(fx->disk, ".axis-converted", NULL);
	{
		g_autofree gchar *name = g_strdup_printf("%" G_GINT64_FORMAT "-%" G_GINT64_FORMAT ".epub", file, first);
		g_autofree gchar *path = g_build_filename(copy_file, name, NULL);

		g_assert_cmpint(g_unlink(path), ==, 0);
	}
	reply = get_as(fx, fx->reader, contents);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Axis is making the EPUB copy again.");
	assert_lacks(reply.body, "Start reading");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(status_of(fx, fx->reader, epub), ==, 404);
	second = query_int(fx, "SELECT id FROM book_conversion WHERE state = 'queued'");
	g_assert_cmpint(second, >, first);
	g_assert_cmpint(make_copy(fx, file), ==, second);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_conversion WHERE state = 'ready'"), ==, 1);

	/* The old copy's addresses: the chapter goes to the contents, which say
	 * the copy was made again; its image is not found; the place starts
	 * again. */
	reply = get_as(fx, fx->reader, chapter);
	g_assert_cmpuint(reply.status, ==, 303);
	{
		g_autofree gchar *expected = g_strdup_printf("/books/%" G_GINT64_FORMAT "/read%s", book, copy_param);

		g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, expected);
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->reader, expected);
	}
	assert_contains(reply.body, "Axis made the EPUB copy of this book again since that page was shown, so the place in"
		" it starts again.");
	assert_contains(reply.body, "Start reading");
	assert_lacks(reply.body, "Continue reading");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(status_of(fx, fx->reader, image), ==, 404);
	reply = get_as(fx, fx->reader, contents);
	assert_contains(reply.body, "Your place was in another file or another EPUB copy of this book");
	assert_lacks(reply.body, "Continue reading");
	axis_test_reply_clear(&reply);

	/* A link at the copy's name: never followed. */
	{
		g_autofree gchar *name = g_strdup_printf("%" G_GINT64_FORMAT "-%" G_GINT64_FORMAT ".epub", file, second);
		g_autofree gchar *path = g_build_filename(copy_file, name, NULL);
		g_autofree gchar *elsewhere = g_build_filename(fx->t->dir, "elsewhere.epub", NULL);

		g_assert_cmpint(g_rename(path, elsewhere), ==, 0);
		g_assert_cmpint(symlink(elsewhere, path), ==, 0);
	}
	g_assert_cmpuint(status_of(fx, fx->reader, epub), ==, 404);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_conversion WHERE state = 'superseded' AND reason = 'gone'"),
		==, 2);
	(void)make_copy(fx, file);

	/* The book's file missing: the copy is not used (the reader has no
	 * file to offer, as for any book), and stays for when it is back. */
	exec_sql(fx, "UPDATE library_file SET state = 'missing', suspected_at = now(), suspected_scan_id = 1,"
		" missing_at = now() WHERE id = (SELECT file_id FROM book_file WHERE id = %" G_GINT64_FORMAT ")", file);
	g_assert_cmpuint(status_of(fx, fx->reader, contents), ==, 404);
	g_assert_cmpuint(status_of(fx, fx->reader, epub), ==, 404);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_conversion WHERE state = 'ready'"), ==, 1);
	exec_sql(fx, "UPDATE library_file SET state = 'present', suspected_at = NULL, suspected_scan_id = NULL,"
		" missing_at = NULL WHERE id = (SELECT file_id FROM book_file WHERE id = %" G_GINT64_FORMAT ")", file);
	/* Its disk offline: not used, and the contents say why. */
	axis_test_library_unplug(fx->t, fx->disk, "disk1");
	reply = get_as(fx, fx->reader, contents);
	assert_contains(reply.body, "cannot be found on Disk one right now. Axis offers the EPUB copy only while the file is"
		" there.");
	assert_lacks(reply.body, "Start reading");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(status_of(fx, fx->reader, epub), ==, 503);
	axis_test_library_plug(fx->t, fx->disk, "disk1");
	g_assert_cmpuint(status_of(fx, fx->reader, epub), ==, 200);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_conversion WHERE state = 'ready'"), ==, 1);
}

/* /web/books/convert-state (13.56) and /web/books/locked-after-import
 * (13.88): a MOBI whose copy could not be made (locked) stays In library:
 * its page says why, offers Download of the file and no Read; Try the EPUB copy again for
 * administrators only, which makes a new conversion. */
static void
test_convert_state(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *seed = g_build_filename(AXIS_SOURCE_DIR, "tests", "fuzz", "corpus", "fuzz-book-convert",
		"locked-hybrid-exth-two-records", NULL);
	g_autofree gchar *bytes = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *action = NULL;
	g_autofree gchar *location = NULL;
	AxisTestReply reply;
	gsize length = 0;
	guint status = 0;
	gint64 book;
	gint64 file;

	g_assert_true(g_file_get_contents(seed, &bytes, &length, NULL));
	write_bytes(fx->disk, "books/Ann Example/The Shut Harbour/The Shut Harbour.azw3", (const guint8 *)bytes, length);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->books_root));
	book = add_book(fx, "The Shut Harbour", fx->books_root);
	file = add_file(fx, book, fx->books_root, "Ann Example/The Shut Harbour/The Shut Harbour.azw3", "azw3");
	converter_ready(fx);
	(void)make_copy(fx, file);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_conversion WHERE state = 'failed' AND reason = 'locked'"),
		==, 1);
	page = path_of(book, "");
	action = path_of(book, "/convert");

	reply = get_as(fx, fx->reader, page);
	assert_contains(reply.body, "This book is an AZW3 file. Download it to read it.");
	assert_contains(reply.body, "This file is locked by DRM, and Axis does not convert it.");
	assert_contains(reply.body, ">Download<");
	assert_lacks(reply.body, "Start reading");
	assert_lacks(reply.body, "Download as EPUB");
	assert_lacks(reply.body, "Try the EPUB copy again");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "Try the EPUB copy again");
	axis_test_reply_clear(&reply);
	/* Not for a person who is not an administrator. */
	g_free(post_as(fx, fx->reader, page, action, &status));
	g_assert_cmpuint(status, !=, 303);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_conversion"), ==, 1);
	/* An administrator's: a new conversion, waited on, and the page. */
	location = post_as(fx, fx->admin, page, action, &status);
	g_assert_cmpuint(status, ==, 303);
	g_assert_true(g_str_has_prefix(location, page));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_conversion WHERE state = 'queued'"), ==, 1);
	reply = get_as(fx, fx->reader, page);
	assert_contains(reply.body, "Axis is making an EPUB copy of this book, for reading and sending.");
	axis_test_reply_clear(&reply);
	/* Each wait's reason, on the book's page. */
	{
		static const struct
		{
			const gchar *wait;
			const gchar *detail;
			const gchar *text;
		} waits[] = {
			{ "read_only", "write: EROFS", "Disk one is read-only, so Axis cannot keep an EPUB copy there." },
			{ "no_room", "room", "There is not enough room on Disk one to convert the book." },
			{ "io_error", "read: EIO", "Axis could not read or write what it needs to convert this book, and tries"
			  " again; an administrator has a notice." },
			{ "converter_fault", "self-test", "Axis&#39;s converter is not working; an administrator has a notice." },
			{ "not_started", "sandbox: this machine has no Landlock", "Axis could not start its converter: this"
			  " machine has no Landlock." },
			{ "source_unavailable", "offline", "The book&#39;s file cannot be found on Disk one right now." },
		};
		guint i;

		for (i = 0; i < G_N_ELEMENTS(waits); i++) {
			exec_sql(fx, "UPDATE book_conversion SET wait_reason = '%s', wait_detail = '%s', retry_at = now() +"
				" interval '1 hour' WHERE state = 'queued'", waits[i].wait, waits[i].detail);
			reply = get_as(fx, fx->reader, page);
			assert_contains(reply.body, waits[i].text);
			assert_lacks(reply.body, "Start reading");
			axis_test_reply_clear(&reply);
		}
	}
	/* books.convert off, and no conversion: Make an EPUB copy. */
	exec_sql(fx, "DELETE FROM book_conversion");
	g_assert_true(axis_settings_set(fx->settings, AXIS_BOOKS_SETTING_CONVERT, "false", &error));
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "Make an EPUB copy");
	assert_contains(reply.body, "copies are made only when someone asks for one");
	axis_test_reply_clear(&reply);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/web/books/download-name", test_disposition);
	AXIS_TEST_ADD_DB_CASE("/web/books/read-numbers", Fixture, NULL, test_read_numbers);
	AXIS_TEST_ADD_DB_CASE("/web/books/read-previous-last", Fixture, NULL, test_read_previous_last);
	AXIS_TEST_ADD_DB_CASE("/web/books/read-place", Fixture, NULL, test_read_place);
	AXIS_TEST_ADD_DB_CASE("/web/books/read-rights", Fixture, NULL, test_read_rights);
	AXIS_TEST_ADD_DB_CASE("/web/books/read-not-epub", Fixture, NULL, test_read_not_epub);
	AXIS_TEST_ADD_DB_CASE("/web/books/read-unopened", Fixture, NULL, test_read_unopened);
	AXIS_TEST_ADD_DB_CASE("/web/books/read-csp", Fixture, NULL, test_read_csp);
	AXIS_TEST_ADD_DB_CASE("/web/books/read-no-history", Fixture, NULL, test_read_no_history);
	AXIS_TEST_ADD_DB_CASE("/web/books/read-busy", Fixture, NULL, test_read_busy);
	AXIS_TEST_ADD_DB_CASE("/web/books/read-image-reads", Fixture, NULL, test_read_image_reads);
	AXIS_TEST_ADD_DB_CASE("/web/books/download", Fixture, NULL, test_download);
	AXIS_TEST_ADD_DB_CASE("/web/books/converted-read", Fixture, NULL, test_converted_read);
	AXIS_TEST_ADD_DB_CASE("/web/books/convert-state", Fixture, NULL, test_convert_state);
	return g_test_run();
}
