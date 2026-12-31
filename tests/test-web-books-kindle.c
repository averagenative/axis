/*
 * test-web-books-kindle.c - Send to Kindle's pages with the real shell on an
 * ephemeral loopback port, a real database and a real volume: Your devices,
 * Sending books, and the card of a book's page
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * add-books-module, design.md, section 6c, "Tests": /web/books/rights (the
 * Send part), /web/books/device-ids-of-others, /web/books/mail-off,
 * /web/books/send-state, /web/books/history-private, /web/books/check-server,
 * /web/books/mobi-not-sent, /web/books/device-address-where and
 * /web/books/mail-app-password-where; and /web/books/send-several/... of the
 * books-send-to-several tasks (one press, several devices; with
 * test-books-kindle.c's /books/kindle/several/...).  Made-up books, people
 * and addresses
 * only.  No message is sent: the sends are made, and their states are set by
 * hand, or the stand-in mail server answers the check.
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

#include "axis-test-books.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-epub.h"
#include "axis-test-jobs.h"
#include "axis-test-library.h"
#include "axis-test-smtp.h"
#include "axis-test-web.h"
#include "core/axis-data-dir.h"
#include "core/axis-module-state.h"
#include "core/axis-outbound-connect.h"
#include "meta/axis-meta.h"
#include "modules/books/axis-books.h"
#include "modules/books/axis-books-mail.h"
#include "web/axis-session-store.h"
#include "web/axis-web.h"
#include "web/axis-web-auth.h"
#include "web/axis-web-settings.h"

#define DEVICE "kitchen-tablet@kindle.example"

typedef struct
{
	AxisTestLibrary     *t;
	gchar               *disk;
	gint64               volume_id;
	gint64               books_root;
	AxisDataDir         *data;
	AxisSettings        *settings;
	AxisWebSettings     *web_settings;
	AxisMeta            *meta;
	AxisBooks           *books;
	AxisModuleRegistry  *registry;
	HtmxServer          *server;
	AxisWebAuth         *auth;
	AxisWeb             *web;
	SoupSession         *session;
	guint16              port;
	AxisTestSmtp        *smtp;
	GTlsDatabase        *authority;
	gchar               *admin;	/* id 1 */
	gchar               *viewer;	/* id 2, a user without the switch */
	gchar               *reader;	/* id 3, with it */
	gchar               *asker;	/* id 4, a requester */
	gint64               ledger;	/* an EPUB */
	gint64               pdf;	/* a PDF, sent as it is */
	gint64               mobi;	/* a MOBI without its copy */
	gint64               wanted;	/* no file yet */
	gint64               device;	/* the reader's approved Kitchen tablet */
	gint64               admin_device;
} Fixture;

static const gchar *const LOOPBACK[] = { "127.0.0.1", NULL };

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
	const gchar *title
){
	g_autofree gchar *t = axis_test_library_q(fx->t, "WITH a AS (INSERT INTO meta_book_author (name) VALUES "
		"('Ann Example') RETURNING id), t AS (INSERT INTO meta_title (kind, title, provider, provider_id) VALUES "
		"('book', '%s', 'openlibrary', 'OL%uW') RETURNING id), c AS (INSERT INTO meta_book_credit (title_id, position,"
		" author_id, role) SELECT t.id, 0, a.id, 'author' FROM t, a) SELECT id FROM t", title,
		g_str_hash(title) % 1000000);

	return axis_test_library_n(fx->t, "INSERT INTO book (title_id, profile_id, root_id) VALUES (%s,"
		" (SELECT min(id) FROM book_profile), %" G_GINT64_FORMAT ") RETURNING id", t, fx->books_root);
}

static void
write_bytes(
	Fixture      *fx,
	const gchar  *rel,
	const guint8 *bytes,
	gsize         length
){
	g_autofree gchar *path = g_build_filename(fx->disk, "books", rel, NULL);
	g_autofree gchar *parent = g_path_get_dirname(path);

	g_assert_cmpint(g_mkdir_with_parents(parent, 0755), ==, 0);
	g_assert_true(g_file_set_contents(path, (const gchar *)bytes, (gssize)length, NULL));
}

static void
add_file(
	Fixture     *fx,
	gint64       book,
	const gchar *rel,
	const gchar *format
){
	gint64 file = axis_test_library_n(fx->t, "SELECT id FROM library_file WHERE root_id = %" G_GINT64_FORMAT
		" AND rel_path = '%s'", fx->books_root, rel);

	g_assert_cmpint(file, >, 0);
	exec_sql(fx, "INSERT INTO book_file (book_id, file_id, format, size_bytes, came, language) SELECT %" G_GINT64_FORMAT
		", id, '%s', size, 'import', 'en' FROM library_file WHERE id = %" G_GINT64_FORMAT, book, format, file);
}

static void
set(
	Fixture     *fx,
	const gchar *key,
	const gchar *value
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->settings, key, value, &error));
	g_assert_no_error(error);
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *anchors = g_canonicalize_filename(AXIS_TEST_SMTP_CERTIFICATE, NULL);
	AxisBooksMailTuning tuning;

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
	path = g_build_filename(fx->t->dir, "data", NULL);
	fx->data = axis_data_dir_open(path, &error);
	g_assert_no_error(error);
	{
		AxisTestEpubPart parts[] = {
			{ "OEBPS/ch1.xhtml", "application/xhtml+xml", NULL, TRUE, FALSE, "<html/>", 0 },
		};
		g_autoptr(GByteArray) epub = axis_test_epub_build("The Saltmere Ledger", NULL, parts, 1, NULL);

		write_bytes(fx, "Ann Example/The Saltmere Ledger/The Saltmere Ledger - Ann Example.epub", epub->data,
			epub->len);
		write_bytes(fx, "Ann Example/The Tidewater Clock/The Tidewater Clock - Ann Example.mobi",
			(const guint8 *)"BOOKMOBI made up", 16);
		write_bytes(fx, "Ann Example/The Gull Road/The Gull Road - Ann Example.pdf",
			(const guint8 *)"%PDF-1.4\nmade up\n%%EOF\n", 24);
	}
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->books_root));
	fx->ledger = add_book(fx, "The Saltmere Ledger");
	add_file(fx, fx->ledger, "Ann Example/The Saltmere Ledger/The Saltmere Ledger - Ann Example.epub", "epub");
	fx->mobi = add_book(fx, "The Tidewater Clock");
	add_file(fx, fx->mobi, "Ann Example/The Tidewater Clock/The Tidewater Clock - Ann Example.mobi", "mobi");
	fx->wanted = add_book(fx, "Copper Lanterns");
	fx->pdf = add_book(fx, "The Gull Road");
	add_file(fx, fx->pdf, "Ann Example/The Gull Road/The Gull Road - Ann Example.pdf", "pdf");

	fx->settings = axis_settings_new();
	fx->web_settings = axis_web_settings_new(fx->settings, fx->t->pool);
	fx->meta = axis_meta_new(fx->t->pool, fx->settings, fx->data, &error);
	g_assert_no_error(error);
	fx->books = axis_books_new(fx->t->pool, fx->settings, fx->meta, NULL, NULL, fx->t->storage);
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

	fx->smtp = axis_test_smtp_new(AXIS_TEST_SMTP_STARTTLS, NULL, NULL);
	fx->authority = g_tls_file_database_new(anchors, &error);
	g_assert_no_error(error);
	axis_outbound_connect_set_testing(TRUE, fx->authority);
	memset(&tuning, 0, sizeof(tuning));
	tuning.first = LOOPBACK;
	tuning.answer_ms = 2000;
	axis_books_mail_set_tuning(fx->books, &tuning);
	set(fx, AXIS_BOOKS_SETTING_MAIL_WAY, "smtp");
	set(fx, AXIS_BOOKS_SETTING_SMTP_HOST, "localhost");
	{
		g_autofree gchar *port = g_strdup_printf("%u", axis_test_smtp_port(fx->smtp));

		set(fx, AXIS_BOOKS_SETTING_SMTP_PORT, port);
	}
	set(fx, AXIS_BOOKS_SETTING_SMTP_SECURITY, "starttls");
	set(fx, AXIS_BOOKS_SETTING_SMTP_USER, "axis-sender@example.com");
	set(fx, AXIS_BOOKS_SETTING_SMTP_PASSWORD, "made-up-app-password");
	set(fx, AXIS_BOOKS_SETTING_MAIL_FROM, "axis-sender@example.com");
	set(fx, AXIS_BOOKS_SETTING_DEVICE_DOMAINS, "kindle.example");
	fx->device = axis_test_library_n(fx->t, "INSERT INTO book_device (user_id, name, address, state, decided_by,"
		" decided_by_name, decided_at) VALUES (3, 'Kitchen tablet', '" DEVICE "', 'approved', 1, 'root', now())"
		" RETURNING id");
	fx->admin_device = axis_test_library_n(fx->t, "INSERT INTO book_device (user_id, name, address, state, decided_by,"
		" decided_by_name, decided_at) VALUES (1, 'Desk reader', 'desk@kindle.example', 'approved', 1, 'root', now())"
		" RETURNING id");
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
	axis_meta_unref(fx->meta);
	axis_web_settings_free(fx->web_settings);
	axis_settings_unref(fx->settings);
	axis_data_dir_unref(fx->data);
	axis_test_smtp_free(fx->smtp);
	axis_outbound_connect_set_testing(FALSE, NULL);
	g_clear_object(&fx->authority);
	g_free(fx->disk);
	g_free(fx->admin);
	g_free(fx->viewer);
	g_free(fx->reader);
	g_free(fx->asker);
	axis_test_library_free(fx->t);
	axis_test_log_reset();
}

AXIS_TEST_DB_CASES(Fixture, fx->t != NULL)

#define ADD_CASE(path, func) AXIS_TEST_ADD_DB_CASE(path, Fixture, NULL, func)

/* ── Helpers ────────────────────────────────────────────────────── */

static AxisTestReply
get_as(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *path
){
	return axis_test_web_request(fx->session, fx->port, "GET", path, cookie, NULL, NULL);
}

/* The page @path as @cookie's person: its body (the test fails on another
 * status than @status). */
static gchar *
page(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *path,
	guint        status
){
	AxisTestReply reply = get_as(fx, cookie, path);
	gchar *body = axis_test_web_unbroken(reply.body);

	if (reply.status != status)
		g_error("GET %s: %u, not %u", path, reply.status, status);
	axis_test_reply_clear(&reply);
	return body;
}

/* A post of @form (urlencoded, without the token) to @path with the token
 * of @token_from: its status; *@location its redirect, *@body its page. */
static guint
post(
	Fixture      *fx,
	const gchar  *cookie,
	const gchar  *token_from,
	const gchar  *path,
	const gchar  *form,
	gchar       **location,
	gchar       **body
){
	AxisTestReply opened = get_as(fx, cookie, token_from);
	g_autofree gchar *token = axis_test_web_csrf_token(opened.body);
	g_autofree gchar *escaped = g_uri_escape_string(token != NULL ? token : "", NULL, TRUE);
	g_autofree gchar *all = g_strdup_printf("_csrf=%s%s%s", escaped, form != NULL ? "&" : "", form != NULL ? form : "");
	AxisTestReply reply;
	guint status;

	axis_test_reply_clear(&opened);
	reply = axis_test_web_request(fx->session, fx->port, "POST", path, cookie, NULL, all);
	status = reply.status;
	if (location != NULL)
		*location = g_strdup(axis_test_reply_header(&reply, "Location"));
	if (body != NULL)
		*body = g_strdup(reply.body);
	axis_test_reply_clear(&reply);
	return status;
}

static gchar *
book_path(gint64 book)
{
	return g_strdup_printf("/books/%" G_GINT64_FORMAT, book);
}

static void
no_script_no_style(const gchar *html)
{
	const gchar *p;

	/* (htmx's own script is the only one served.) */
	for (p = html; (p = strstr(p, "<script")) != NULL; p++)
		g_assert_nonnull(strstr(p, "src=\"/static/"));
	g_assert_null(strstr(html, " style=\""));
	g_assert_null(strstr(html, " onclick"));
}

/* ── Who may ────────────────────────────────────────────────────── */

/* Spec: Read, Send and Download for each person (the Send part) */
static void
test_rights(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *path = book_path(fx->ledger);
	g_autofree gchar *send = g_strdup_printf("%s/send", path);
	g_autofree gchar *form = g_strdup_printf("device=%" G_GINT64_FORMAT, fx->device);
	g_autofree gchar *admin_page = page(fx, fx->admin, path, 200);
	g_autofree gchar *reader_page = page(fx, fx->reader, path, 200);
	g_autofree gchar *viewer_page = page(fx, fx->viewer, path, 200);

	g_assert_nonnull(strstr(admin_page, "Send to Kindle"));
	g_assert_nonnull(strstr(reader_page, "Send to Kindle"));
	g_assert_nonnull(strstr(reader_page, "Kitchen tablet"));
	/* The administrator's own device only, never the reader's. */
	g_assert_null(strstr(admin_page, ">Kitchen tablet<"));
	g_assert_nonnull(strstr(admin_page, ">Desk reader<"));
	g_assert_null(strstr(viewer_page, "Send to Kindle"));
	no_script_no_style(reader_page);
	/* A post of a person who may not makes nothing. */
	g_assert_cmpuint(post(fx, fx->viewer, path, send, form, NULL, NULL), ==, 403);
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_send"), ==, 0);
	/* The reader's makes one, and the page then follows it. */
	{
		g_autofree gchar *location = NULL;
		g_autofree gchar *after = NULL;

		g_assert_cmpuint(post(fx, fx->reader, path, send, form, &location, NULL), ==, 303);
		g_assert_nonnull(strstr(location, "done=send-queued"));
		g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_send WHERE user_id = 3"), ==, 1);
		after = page(fx, fx->reader, location, 200);
		g_assert_nonnull(strstr(after, "Queued: Axis mails it"));
		g_assert_nonnull(strstr(after, "Waiting to be sent."));
		g_assert_nonnull(strstr(after, "hx-trigger=\"every 5s\""));
		/* A second post while it is on its way makes none. */
		g_clear_pointer(&location, g_free);
		g_assert_cmpuint(post(fx, fx->reader, path, send, form, &location, NULL), ==, 303);
		g_assert_nonnull(strstr(location, "done=send-open"));
		g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_send"), ==, 1);
	}
	/* The pages of a person who may not are not there. */
	{
		g_autofree gchar *devices = page(fx, fx->viewer, AXIS_BOOKS_DEVICES_PATH, 404);
		g_autofree gchar *sending = page(fx, fx->reader, AXIS_BOOKS_SENDING_PATH, 403);
		/* (A requester is sent away from Axis's own pages altogether.) */
		AxisTestReply asker = get_as(fx, fx->asker, AXIS_BOOKS_DEVICES_PATH);

		g_assert_cmpuint(asker.status, !=, 200);
		axis_test_reply_clear(&asker);
		(void)devices;
		(void)sending;
	}
}

/* Spec: Another person's device id in a wish, a send or a removal */
static void
test_device_ids_of_others(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *path = book_path(fx->ledger);
	g_autofree gchar *wanted = book_path(fx->wanted);
	g_autofree gchar *send = g_strdup_printf("%s/send", path);
	g_autofree gchar *arrival = g_strdup_printf("%s/arrival", wanted);
	g_autofree gchar *remove = g_strdup_printf(AXIS_BOOKS_DEVICES_PATH "/%" G_GINT64_FORMAT "/remove", fx->admin_device);
	g_autofree gchar *form = g_strdup_printf("device=%" G_GINT64_FORMAT, fx->admin_device);
	g_autofree gchar *wish = g_strdup_printf("device=%" G_GINT64_FORMAT "&on=yes", fx->admin_device);

	g_assert_cmpuint(post(fx, fx->reader, path, send, form, NULL, NULL), ==, 404);
	g_assert_cmpuint(post(fx, fx->reader, wanted, arrival, wish, NULL, NULL), ==, 404);
	g_assert_cmpuint(post(fx, fx->reader, AXIS_BOOKS_DEVICES_PATH, remove, NULL, NULL, NULL), ==, 404);
	/* An administrator's post of the reader's device is refused too. */
	{
		g_autofree gchar *theirs = g_strdup_printf("device=%" G_GINT64_FORMAT, fx->device);

		g_assert_cmpuint(post(fx, fx->admin, path, send, theirs, NULL, NULL), ==, 404);
	}
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_send"), ==, 0);
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_send_wish"), ==, 0);
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_device"), ==, 2);
}

/* ── Your devices ───────────────────────────────────────────────── */

/* Spec: The steps to Amazon, written out, with the address Axis sends
 * from */
static void
test_device_address_where(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *devices = page(fx, fx->reader, AXIS_BOOKS_DEVICES_PATH, 200);
	g_autofree gchar *account = page(fx, fx->reader, "/account", 200);
	g_autofree gchar *viewer_account = page(fx, fx->viewer, "/account", 200);
	g_autofree gchar *location = NULL;
	g_autofree gchar *refused = NULL;

	g_assert_nonnull(strstr(devices, "Manage Your Content and Devices"));
	g_assert_nonnull(strstr(devices, "Personal Document Settings"));
	g_assert_nonnull(strstr(devices, "Approved Personal Document E-mail List"));
	g_assert_nonnull(strstr(devices, "axis-sender@example.com"));
	g_assert_nonnull(strstr(devices, "Kitchen tablet"));
	/* No link to Amazon: its addresses differ by store (A3). */
	g_assert_null(strstr(devices, "amazon."));
	no_script_no_style(devices);
	/* The account page links to it, for a person who may take books only. */
	g_assert_nonnull(strstr(account, AXIS_BOOKS_DEVICES_PATH));
	g_assert_null(strstr(viewer_account, AXIS_BOOKS_DEVICES_PATH));
	/* Adding one: it waits. */
	g_assert_cmpuint(post(fx, fx->reader, AXIS_BOOKS_DEVICES_PATH, AXIS_BOOKS_DEVICES_PATH,
		"name=Hall%20reader&address=Hall%40KINDLE.example", &location, NULL), ==, 303);
	g_assert_nonnull(strstr(location, "done=added-waiting"));
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_device WHERE address = "
		"'hall@kindle.example' AND state = 'waiting' AND user_id = 3"), ==, 1);
	/* One of another domain is refused, saying where. */
	g_assert_cmpuint(post(fx, fx->reader, AXIS_BOOKS_DEVICES_PATH, AXIS_BOOKS_DEVICES_PATH,
		"name=Lamp&address=lamp%40mail.example", NULL, &refused), ==, 422);
	g_assert_nonnull(strstr(refused, "kindle.example"));
}

/* The <input ...> tag of @id in @html, or %NULL. */
static gchar *
input_tag(
	const gchar *html,
	const gchar *id
){
	g_autofree gchar *needle = g_strdup_printf("id=\"%s\"", id);
	const gchar *at = strstr(html, needle);
	const gchar *start = at;
	const gchar *end;

	if (at == NULL)
		return NULL;
	while (start > html && *start != '<')
		start--;
	end = strchr(at, '>');
	return end != NULL ? g_strndup(start, (gsize)(end - start + 1)) : NULL;
}

static void
assert_plain_input(
	const gchar *html,
	const gchar *id,
	gboolean     email
){
	g_autofree gchar *tag = input_tag(html, id);

	g_assert_nonnull(tag);
	g_assert_nonnull(strstr(tag, "autocorrect=\"off\""));
	g_assert_nonnull(strstr(tag, "autocapitalize=\"off\""));
	g_assert_nonnull(strstr(tag, "spellcheck=\"false\""));
	g_assert_cmpint(strstr(tag, "inputmode=\"email\"") != NULL, ==, email);
}

/* Spec: A phone does not change what is typed in a name or an address */
static void
test_no_autocorrect(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *devices = page(fx, fx->reader, AXIS_BOOKS_DEVICES_PATH, 200);
	g_autofree gchar *sending = page(fx, fx->admin, AXIS_BOOKS_SENDING_PATH, 200);
	g_autofree gchar *rename_id = g_strdup_printf("device-rename-%" G_GINT64_FORMAT, fx->device);

	assert_plain_input(devices, "device-name", FALSE);
	assert_plain_input(devices, "device-address", TRUE);
	assert_plain_input(devices, rename_id, FALSE);
	assert_plain_input(sending, "mail-host", FALSE);
	assert_plain_input(sending, "mail-user", TRUE);
	assert_plain_input(sending, "mail-from", TRUE);
}

/* Spec: A device is renamed, never re-addressed */
static void
test_device_rename(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *rename = g_strdup_printf(AXIS_BOOKS_DEVICES_PATH "/%" G_GINT64_FORMAT "/rename", fx->device);
	g_autofree gchar *theirs = g_strdup_printf(AXIS_BOOKS_DEVICES_PATH "/%" G_GINT64_FORMAT "/rename", fx->admin_device);
	g_autofree gchar *devices = page(fx, fx->reader, AXIS_BOOKS_DEVICES_PATH, 200);
	g_autofree gchar *location = NULL;
	g_autofree gchar *refused = NULL;
	const gchar *renamed = strstr(devices, "/rename\"");
	const gchar *removed = strstr(devices, "/remove\"");

	/* The edit comes first in the row, Remove last, in the warning look. */
	g_assert_nonnull(renamed);
	g_assert_nonnull(removed);
	g_assert_true(renamed < removed);
	g_assert_nonnull(strstr(devices, "button-small button-danger"));
	g_assert_cmpuint(post(fx, fx->reader, AXIS_BOOKS_DEVICES_PATH, rename, "name=Bedroom%20reader", &location, NULL),
		==, 303);
	g_assert_nonnull(strstr(location, "done=renamed"));
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_device WHERE id = %" G_GINT64_FORMAT
		" AND name = 'Bedroom reader' AND address = '" DEVICE "' AND state = 'approved'", fx->device), ==, 1);
	/* A name that is not one, or taken, says so and changes nothing. */
	g_assert_cmpuint(post(fx, fx->reader, AXIS_BOOKS_DEVICES_PATH, rename, "name=%20%20", NULL, &refused), ==, 422);
	g_assert_nonnull(strstr(refused, "1 to 60 characters"));
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_device WHERE id = %" G_GINT64_FORMAT
		" AND name = 'Bedroom reader'", fx->device), ==, 1);
	/* Another person's device: not found, not changed. */
	g_assert_cmpuint(post(fx, fx->reader, AXIS_BOOKS_DEVICES_PATH, theirs, "name=Mine", NULL, NULL), ==, 404);
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_device WHERE id = %" G_GINT64_FORMAT
		" AND name = 'Desk reader'", fx->admin_device), ==, 1);
}

/* Spec: The address Axis sends from may be left empty */
static void
test_from_empty(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *refused = NULL;
	g_autofree gchar *location = NULL;
	g_autofree gchar *sending = NULL;
	g_autofree gchar *devices = NULL;

	/* Saved empty with the user name an address: the page says where the address comes from. */
	g_assert_cmpuint(post(fx, fx->admin, AXIS_BOOKS_SENDING_PATH, AXIS_BOOKS_SENDING_PATH,
		"way=smtp&user=axis-sender%40example.com&from=", &location, NULL), ==, 303);
	sending = page(fx, fx->admin, AXIS_BOOKS_SENDING_PATH, 200);
	g_assert_nonnull(strstr(sending, "axis-sender@example.com, the mail user name"));
	g_assert_nonnull(strstr(sending, "Leave it empty when it is the same as the mail user name"));
	devices = page(fx, fx->reader, AXIS_BOOKS_DEVICES_PATH, 200);
	g_assert_nonnull(strstr(devices, "add axis-sender@example.com."));
	/* The user name no address, and nothing to send from: refused with a sentence. */
	g_assert_cmpuint(post(fx, fx->admin, AXIS_BOOKS_SENDING_PATH, AXIS_BOOKS_SENDING_PATH,
		"way=smtp&user=relay-user&from=", NULL, &refused), ==, 422);
	g_assert_nonnull(strstr(refused, "Fill in"));
	g_assert_nonnull(strstr(refused, "Address Axis sends from"));
	{
		g_autofree gchar *user = axis_settings_get_string(fx->settings, AXIS_BOOKS_SETTING_SMTP_USER);

		g_assert_cmpstr(user, ==, "axis-sender@example.com");
	}
	/* With sending off, there is nothing to refuse. */
	g_assert_cmpuint(post(fx, fx->admin, AXIS_BOOKS_SENDING_PATH, AXIS_BOOKS_SENDING_PATH,
		"way=off&user=relay-user&from=", NULL, NULL), ==, 303);
}

/* Spec: The card says which file is sent */
static void
test_card_says_what_is_sent(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *path = book_path(fx->ledger);
	g_autofree gchar *epub = page(fx, fx->reader, path, 200);
	g_autofree gchar *pdf_path = NULL;
	g_autofree gchar *pdf = NULL;

	g_assert_nonnull(strstr(epub, "Sends the EPUB file, "));
	g_assert_nonnull(strstr(epub, " MB; the mail server takes messages up to "));
	g_assert_null(strstr(epub, "The file is "));
	/* A PDF goes as it is. */
	pdf_path = book_path(fx->pdf);
	pdf = page(fx, fx->reader, pdf_path, 200);
	g_assert_nonnull(strstr(pdf, "Sends the PDF file, "));
	/* (A MOBI goes as its EPUB copy: the words are tried in test-books-kindle.) */
}

/* ── Sending books ──────────────────────────────────────────────── */

/* Spec: The steps of an app password, and the link to Google's page */
static void
test_mail_app_password_where(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *sending = page(fx, fx->admin, AXIS_BOOKS_SENDING_PATH, 200);
	g_autofree gchar *location = NULL;

	g_assert_nonnull(strstr(sending, "https://myaccount.google.com/apppasswords"));
	g_assert_nonnull(strstr(sending, "Make a Gmail account only for Axis"));
	g_assert_nonnull(strstr(sending, "2-Step Verification"));
	g_assert_nonnull(strstr(sending, "AXIS_BOOKS_SMTP_PASSWORD_FILE"));
	g_assert_nonnull(strstr(sending, "Check the server"));
	/* The password is never in the page. */
	g_assert_null(strstr(sending, "made-up-app-password"));
	g_assert_nonnull(strstr(sending, "It is set."));
	/* Empty keeps the password, so the browser must not insist on it. */
	{
		const gchar *box = strstr(sending, "id=\"mail-password\"");
		g_autofree gchar *tag = NULL;

		g_assert_nonnull(box);
		while (box > sending && *box != '<')
			box--;
		tag = g_strndup(box, (gsize)(strchr(box, '>') - box));
		g_assert_null(strstr(tag, "required"));
	}
	no_script_no_style(sending);
	/* The devices, waiting first, with the person, and "also a device of". */
	exec_sql(fx, "INSERT INTO book_device (user_id, name, address) VALUES (1, 'Family Kindle', '" DEVICE "')");
	g_clear_pointer(&sending, g_free);
	sending = page(fx, fx->admin, AXIS_BOOKS_SENDING_PATH, 200);
	g_assert_nonnull(strstr(sending, "also a device of reader"));
	g_assert_nonnull(strstr(sending, ">Approve<"));
	/* Saving: an empty password field keeps the password; a new domain says
	 * what it opens. */
	g_assert_cmpuint(post(fx, fx->admin, AXIS_BOOKS_SENDING_PATH, AXIS_BOOKS_SENDING_PATH,
		"way=smtp&host=localhost&password=&domains=kindle.example%0Akindle.example.net", &location, NULL), ==, 303);
	g_assert_nonnull(strstr(location, "done=saved-domain"));
	g_assert_true(axis_settings_is_set(fx->settings, AXIS_BOOKS_SETTING_SMTP_PASSWORD));
	{
		g_autofree gchar *after = page(fx, fx->admin, location, 200);

		g_assert_nonnull(strstr(after, "never a general mail domain"));
	}
	/* An IP address as the server's name is refused, saying why. */
	{
		g_autofree gchar *refused = NULL;

		g_assert_cmpuint(post(fx, fx->admin, AXIS_BOOKS_SENDING_PATH, AXIS_BOOKS_SENDING_PATH, "host=192.0.2.7", NULL,
			&refused), ==, 422);
		g_assert_nonnull(strstr(refused, "not an IP address"));
	}
	/* An approval, recorded. */
	{
		gint64 waiting = axis_test_library_n(fx->t, "SELECT id FROM book_device WHERE name = 'Family Kindle'");
		g_autofree gchar *approve = g_strdup_printf(AXIS_BOOKS_SENDING_PATH "/devices/%" G_GINT64_FORMAT "/approve",
			waiting);

		g_clear_pointer(&location, g_free);
		g_assert_cmpuint(post(fx, fx->admin, AXIS_BOOKS_SENDING_PATH, approve, NULL, &location, NULL), ==, 303);
		g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_device WHERE id = %" G_GINT64_FORMAT
			" AND state = 'approved' AND decided_by_name = 'root'", waiting), ==, 1);
	}
}

/* Spec: Check the server */
static void
test_check_server(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *first = NULL;
	g_autofree gchar *second = NULL;

	g_assert_cmpuint(post(fx, fx->admin, AXIS_BOOKS_SENDING_PATH, AXIS_BOOKS_SENDING_PATH "/check", NULL, NULL, &first),
		==, 200);
	g_assert_nonnull(strstr(first, "took the sign-in"));
	/* The page says how long the check may make it wait. */
	g_assert_nonnull(strstr(first, "waits at most 30 seconds for the server"));
	g_assert_nonnull(strstr(first, "TLS 1."));
	g_assert_nonnull(strstr(first, "PLAIN LOGIN"));
	g_assert_nonnull(strstr(first, "35.0 MB"));
	g_assert_cmpuint(axis_test_smtp_ends(fx->smtp), ==, 0);
	g_assert_cmpuint(post(fx, fx->admin, AXIS_BOOKS_SENDING_PATH, AXIS_BOOKS_SENDING_PATH "/check", NULL, NULL,
		&second), ==, 200);
	g_assert_nonnull(strstr(second, "less than a minute ago"));
	g_assert_cmpuint(axis_test_smtp_sessions(fx->smtp), ==, 1);
}

/* Spec: Sending off */
static void
test_mail_off(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *path = book_path(fx->ledger);
	g_autofree gchar *body = NULL;
	g_autofree gchar *refused = NULL;
	g_autofree gchar *send = g_strdup_printf("%s/send", path);
	g_autofree gchar *form = g_strdup_printf("device=%" G_GINT64_FORMAT, fx->device);

	set(fx, AXIS_BOOKS_SETTING_MAIL_WAY, "off");
	body = page(fx, fx->reader, path, 200);
	g_assert_nonnull(strstr(body, "Sending books to a Kindle is off"));
	g_assert_null(strstr(body, "name=\"device\""));
	g_assert_cmpuint(post(fx, fx->reader, path, send, form, NULL, &refused), ==, 409);
	g_assert_nonnull(strstr(refused, "sending books is off"));
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_send"), ==, 0);
	/* "When it arrives" is refused too, though no page offers it then. */
	{
		gint64 book = add_book(fx, "Copper Lanterns");
		g_autofree gchar *wanted = book_path(book);
		g_autofree gchar *arrival = g_strdup_printf("%s/arrival", wanted);
		g_autofree gchar *wish = g_strdup_printf("device=%" G_GINT64_FORMAT "&on=yes", fx->device);
		g_autofree gchar *said = NULL;

		g_assert_cmpuint(post(fx, fx->reader, wanted, arrival, wish, NULL, &said), ==, 409);
		g_assert_nonnull(strstr(said, "Not chosen: sending books is off."));
		g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_send_wish"), ==, 0);
	}
}

/* Spec: A MOBI whose EPUB copy is not ready */
static void
test_mobi_not_sent(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *path = book_path(fx->mobi);
	g_autofree gchar *body = page(fx, fx->reader, path, 200);

	g_assert_nonnull(strstr(body, "sent to a Kindle as its EPUB copy, and the copy is not ready"));
	g_assert_null(strstr(body, "id=\"send-device\""));
}

/* ── A send's states ────────────────────────────────────────────── */

static gint64
send_in(
	Fixture     *fx,
	const gchar *state,
	const gchar *extra
){
	return axis_test_library_n(fx->t, "INSERT INTO book_send (book_id, book_file_id, user_id, device_id, address_key,"
		" book_label, user_label, device_label, why, state, lease, ending_at, ended_at %s) SELECT %" G_GINT64_FORMAT
		", (SELECT id FROM book_file WHERE book_id = %" G_GINT64_FORMAT "), 3, %" G_GINT64_FORMAT ","
		" sha256(convert_to('" DEVICE "', 'UTF8')), 'The Saltmere Ledger by Ann Example', 'reader', 'Kitchen tablet',"
		" 'by_hand', '%s', gen_random_uuid(), CASE WHEN '%s' IN ('ending', 'sent', 'not_known') THEN now() END,"
		" CASE WHEN '%s' IN ('sent', 'not_known', 'failed', 'not_sent') THEN now() END %s RETURNING id",
		extra != NULL ? ", reason" : "", fx->ledger, fx->ledger, fx->device, state, state, state,
		extra != NULL ? extra : "");
}

/* Spec: The book's page says what became of a send */
static void
test_send_state(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *path = book_path(fx->ledger);
	g_autofree gchar *body = NULL;

	send_in(fx, "sent", NULL);
	body = page(fx, fx->reader, path, 200);
	g_assert_nonnull(strstr(body, "the mail server took it"));
	g_assert_nonnull(strstr(body, "Amazon may have refused it"));
	/* Only final sends: the card does not ask for itself again. */
	g_assert_null(strstr(body, "hx-trigger=\"every 5s\""));
	g_assert_nonnull(strstr(body, ">Send again<"));
	g_clear_pointer(&body, g_free);
	exec_sql(fx, "DELETE FROM book_send");
	send_in(fx, "not_known", ", 'no_answer'");
	body = page(fx, fx->reader, path, 200);
	g_assert_nonnull(strstr(body, "Axis cannot tell whether the mail server took it"));
	g_assert_nonnull(strstr(body, "Send again delivers a second copy"));
	g_clear_pointer(&body, g_free);
	/* A failure before the end: no warning. */
	exec_sql(fx, "DELETE FROM book_send");
	send_in(fx, "failed", ", 'recipient_refused'");
	exec_sql(fx, "UPDATE book_send SET ending_at = NULL");
	body = page(fx, fx->reader, path, 200);
	g_assert_nonnull(strstr(body, "Not sent: the mail server refused the device"));
	g_assert_null(strstr(body, "delivers a second copy"));
	g_clear_pointer(&body, g_free);
	/* A refusal of the end: the warning. */
	exec_sql(fx, "UPDATE book_send SET ending_at = now(), reason = 'end_refused', server_code = 554,"
		" server_status = '5.6.0'");
	body = page(fx, fx->reader, path, 200);
	g_assert_nonnull(strstr(body, "The mail server refused it (554 5.6.0)"));
	g_assert_nonnull(strstr(body, "delivers a second copy"));
	g_clear_pointer(&body, g_free);
	/* The card alone, while one runs, asks for itself. */
	exec_sql(fx, "DELETE FROM book_send");
	send_in(fx, "sending", NULL);
	{
		g_autofree gchar *sends = g_strdup_printf("%s/sends", path);
		g_autofree gchar *card = page(fx, fx->reader, sends, 200);

		g_assert_nonnull(strstr(card, "Sending."));
		g_assert_nonnull(strstr(card, "hx-get=\"/books/"));
		g_assert_true(g_str_has_prefix(card, "<div id=\"sends\""));
	}
}

/* Spec: A send's events name neither the person nor the device */
static void
test_history_private(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *path = book_path(fx->ledger);
	g_autofree gchar *history = NULL;
	g_autofree gchar *admin_page = NULL;
	g_autofree gchar *other = NULL;

	send_in(fx, "sent", NULL);
	exec_sql(fx, "INSERT INTO book_event (book_id, title_label, kind, text) VALUES (%" G_GINT64_FORMAT ", 'The Saltmere "
		"Ledger by Ann Example', 'sent_to_device', 'A copy was sent to a Kindle by mail.')", fx->ledger);
	history = page(fx, fx->viewer, "/books/history", 200);
	g_assert_nonnull(strstr(history, "A copy was sent to a Kindle by mail."));
	g_assert_null(strstr(history, "Kitchen tablet"));
	g_assert_null(strstr(history, DEVICE));
	/* The administrator sees the send with its person; another person
	 * does not see it. */
	admin_page = page(fx, fx->admin, path, 200);
	g_assert_nonnull(strstr(admin_page, "by reader"));
	g_assert_null(strstr(admin_page, DEVICE));
	exec_sql(fx, "UPDATE app_user SET books_in_hand = true WHERE id = 2");
	axis_web_auth_set_test_books_in_hand(fx->auth, "viewer", TRUE);
	other = page(fx, fx->viewer, path, 200);
	g_assert_null(strstr(other, "Kitchen tablet"));
}

/* Spec: From a followed series or author (the choice; its sends are
 * test-books-kindle.c's /books/kindle/arrival-never-fails-import) */
static void
test_follow_wish(
	Fixture       *fx,
	gconstpointer  data
){
	gint64 follow = axis_test_library_n(fx->t, "INSERT INTO book_follow (kind, author_id, name, mode, profile_id,"
		" root_id) SELECT 'author', (SELECT min(id) FROM meta_book_author), 'Ann Example', 'new', (SELECT min(id) FROM"
		" book_profile), %" G_GINT64_FORMAT " RETURNING id", fx->books_root);
	g_autofree gchar *path = g_strdup_printf("/books/follows/%" G_GINT64_FORMAT, follow);
	g_autofree gchar *action = g_strdup_printf("%s/arrival", path);
	g_autofree gchar *form = g_strdup_printf("device=%" G_GINT64_FORMAT "&on=yes", fx->device);
	g_autofree gchar *body = page(fx, fx->reader, path, 200);
	g_autofree gchar *viewer = page(fx, fx->viewer, path, 200);
	g_autofree gchar *after = NULL;

	g_assert_nonnull(strstr(body, "Send its new books to Kitchen tablet when they arrive"));
	g_assert_null(strstr(viewer, "Send its new books"));
	g_assert_cmpuint(post(fx, fx->reader, path, action, form, NULL, NULL), ==, 303);
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_send_wish WHERE follow_id = %" G_GINT64_FORMAT
		" AND user_id = 3 AND book_id IS NULL", follow), ==, 1);
	after = page(fx, fx->reader, path, 200);
	g_assert_nonnull(strstr(after, "Do not send its new books to Kitchen tablet"));
	/* A follow that does not exist: 404, not done. */
	g_assert_cmpuint(post(fx, fx->reader, path, "/books/follows/999999/arrival", form, NULL, NULL), ==, 404);
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_send_wish WHERE follow_id = 999999"), ==, 0);
}

/* Spec: The Jobs page refuses Retry of a send */
static void
test_send_retry_elsewhere(
	Fixture       *fx,
	gconstpointer  data
){
	const AxisModuleInfo *module = axis_books_get_module();
	gboolean found = FALSE;
	guint i;

	for (i = 0; module->job_retry_elsewhere != NULL && module->job_retry_elsewhere[i] != NULL; i += 2) {
		if (strcmp(module->job_retry_elsewhere[i], AXIS_BOOKS_SEND_KIND) == 0) {
			found = strstr(module->job_retry_elsewhere[i + 1], "Send again") != NULL;
			/* The Jobs page says first that it cannot be retried there: not
			 * twice. */
			g_assert_null(strstr(module->job_retry_elsewhere[i + 1], "cannot be retried"));
		}
		/* books.send-check is retried as itself. */
		g_assert_cmpstr(module->job_retry_elsewhere[i], !=, AXIS_BOOKS_SEND_CHECK_KIND);
	}
	g_assert_true(found);
}

/* ── One press, several devices (books-send-to-several) ─────────── */

/* An approved device of the reader's, added @minutes after the fixture's
 * Kitchen tablet. */
static gint64
reader_device(
	Fixture     *fx,
	const gchar *name,
	const gchar *address,
	gint         minutes
){
	return axis_test_library_n(fx->t, "INSERT INTO book_device (user_id, name, address, state, decided_by,"
		" decided_by_name, decided_at, added_at) VALUES (3, '%s', '%s', 'approved', 1, 'root', now(), now() + interval"
		" '%d minutes') RETURNING id", name, address, minutes);
}

/* Whether the box of @device in @html is ticked; the test fails when there
 * is none. */
static gboolean
ticked(
	const gchar *html,
	gint64       device
){
	g_autofree gchar *id = g_strdup_printf("send-device-%" G_GINT64_FORMAT, device);
	g_autofree gchar *tag = input_tag(html, id);

	g_assert_nonnull(tag);
	g_assert_nonnull(strstr(tag, "type=\"checkbox\""));
	return strstr(tag, "checked") != NULL;
}

/* How often @needle is in @haystack. */
static guint
count_of(
	const gchar *haystack,
	const gchar *needle
){
	const gchar *p;
	guint seen = 0;

	for (p = haystack; (p = strstr(p, needle)) != NULL; p += strlen(needle))
		seen++;
	return seen;
}

/* Spec: The card of one device, and of several */
static void
test_several_card(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *path = book_path(fx->ledger);
	g_autofree gchar *one = page(fx, fx->reader, path, 200);
	g_autofree gchar *several = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *box = NULL;
	gint64 hall;

	/* One approved device: the card as it was, without boxes. */
	g_assert_nonnull(strstr(one, "id=\"send-device\""));
	g_assert_null(strstr(one, "name=\"device-"));
	g_assert_null(strstr(one, "send-devices"));
	/* Two: a box of each, named, and one Send, the card's one filled button. */
	hall = reader_device(fx, "Hall reader", "hall@kindle.example", 1);
	several = page(fx, fx->reader, path, 200);
	g_assert_null(strstr(several, "id=\"send-device\""));
	box = g_strdup_printf("name=\"device-%" G_GINT64_FORMAT "\"", fx->device);
	g_assert_nonnull(strstr(several, box));
	g_clear_pointer(&box, g_free);
	box = g_strdup_printf("name=\"device-%" G_GINT64_FORMAT "\"", hall);
	g_assert_nonnull(strstr(several, box));
	g_assert_nonnull(strstr(several, ">Kitchen tablet</label>"));
	g_assert_nonnull(strstr(several, ">Hall reader</label>"));
	g_assert_nonnull(strstr(several, "<legend>Send to</legend>"));
	{
		const gchar *start = strstr(several, "id=\"send\"");
		const gchar *end;

		g_assert_nonnull(start);
		start = strstr(start, "<form");
		g_assert_nonnull(start);
		end = strstr(start, "</form>");
		g_assert_nonnull(end);
		form = g_strndup(start, (gsize)(end - start));
	}
	g_assert_nonnull(strstr(form, "send-devices"));
	g_assert_cmpuint(count_of(form, "<button"), ==, 1);
	g_assert_cmpuint(count_of(form, "button-primary"), ==, 1);
	g_assert_nonnull(strstr(form, ">Send</button>"));
	no_script_no_style(several);
	/* Your devices says that a device may be anyone's. */
	{
		g_autofree gchar *devices = page(fx, fx->reader, AXIS_BOOKS_DEVICES_PATH, 200);

		g_assert_nonnull(strstr(devices, "A device can be anyone"));
		g_assert_nonnull(strstr(devices, "under your own account, with a name you choose"));
		g_assert_nonnull(strstr(devices, "on their own Amazon account"));
	}
}

/* Spec: The boxes ticked when the card is drawn */
static void
test_several_default_ticks(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *path = book_path(fx->ledger);
	g_autofree gchar *pdf = book_path(fx->pdf);
	g_autofree gchar *send = g_strdup_printf("%s/send", path);
	g_autofree gchar *form = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *location = NULL;
	/* (Added after the fixture's device, and listed before it by name.) */
	gint64 hall = reader_device(fx, "Hall reader", "hall@kindle.example", 1);
	gint64 den = reader_device(fx, "Den paperwhite", "den@kindle.example", 2);

	/* Nobody chose: the device added first. */
	before = page(fx, fx->reader, path, 200);
	g_assert_true(ticked(before, fx->device));
	g_assert_false(ticked(before, hall));
	g_assert_false(ticked(before, den));
	/* A press to the two others changes nothing about what is ticked. */
	form = g_strdup_printf("device-%" G_GINT64_FORMAT "=yes&device-%" G_GINT64_FORMAT "=yes", hall, den);
	g_assert_cmpuint(post(fx, fx->reader, path, send, form, &location, NULL), ==, 303);
	g_assert_nonnull(strstr(location, "done=send-queued-several"));
	after = page(fx, fx->reader, pdf, 200);
	g_assert_true(ticked(after, fx->device));
	g_assert_false(ticked(after, hall));
	g_assert_false(ticked(after, den));
}

/* The path of "Make default" of @device. */
static gchar *
default_path(gint64 device)
{
	return g_strdup_printf(AXIS_BOOKS_DEVICES_PATH "/%" G_GINT64_FORMAT "/default", device);
}

/* The row of @name on Your devices, to the next row or the card's end. */
static gchar *
device_row(
	const gchar *html,
	const gchar *name
){
	g_autofree gchar *start_of = g_strdup_printf(">%s, ", name);
	const gchar *start = strstr(html, start_of);
	const gchar *end;

	g_assert_nonnull(start);
	end = strstr(start, "device-row");
	if (end == NULL)
		end = strstr(start, "Add a device");
	g_assert_nonnull(end);
	return g_strndup(start, (gsize)(end - start));
}

/* Spec: A person makes another device their default */
static void
test_default_make(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *path = book_path(fx->ledger);
	g_autofree gchar *location = NULL;
	gint64 hall = reader_device(fx, "Hall reader", "hall@kindle.example", 1);
	gint64 den = reader_device(fx, "Den paperwhite", "den@kindle.example", 2);
	g_autofree gchar *make_hall = default_path(hall);
	g_autofree gchar *make_den = default_path(den);

	{
		g_autofree gchar *devices = page(fx, fx->reader, AXIS_BOOKS_DEVICES_PATH, 200);
		g_autofree gchar *kitchen = device_row(devices, "Kitchen tablet");
		g_autofree gchar *other = device_row(devices, "Hall reader");
		const gchar *make = strstr(other, ">Make default</button>");

		g_assert_nonnull(strstr(kitchen, ">Default: "));
		g_assert_null(strstr(kitchen, "Make default"));
		g_assert_null(strstr(other, ">Default: "));
		g_assert_nonnull(make);
		/* The edit, the action, and the destructive one last; none filled. */
		g_assert_true(strstr(other, ">Rename</button>") < make);
		g_assert_true(make < strstr(other, ">Remove</button>"));
		g_assert_null(strstr(other, "button-primary"));
		g_assert_nonnull(strstr(other, make_hall));
	}
	g_assert_cmpuint(post(fx, fx->reader, AXIS_BOOKS_DEVICES_PATH, make_hall, NULL, &location, NULL), ==, 303);
	g_assert_nonnull(strstr(location, "done=default"));
	{
		g_autofree gchar *devices = page(fx, fx->reader, location, 200);
		g_autofree gchar *kitchen = device_row(devices, "Kitchen tablet");
		g_autofree gchar *chosen = device_row(devices, "Hall reader");
		g_autofree gchar *card = page(fx, fx->reader, path, 200);

		g_assert_nonnull(strstr(chosen, ">Default: "));
		g_assert_null(strstr(chosen, "Make default"));
		g_assert_nonnull(strstr(kitchen, "Make default"));
		g_assert_false(ticked(card, fx->device));
		g_assert_true(ticked(card, hall));
		g_assert_false(ticked(card, den));
	}
	/* Another choice takes the place of the one before. */
	g_assert_cmpuint(post(fx, fx->reader, AXIS_BOOKS_DEVICES_PATH, make_den, NULL, NULL, NULL), ==, 303);
	{
		g_autofree gchar *card = page(fx, fx->reader, path, 200);

		g_assert_false(ticked(card, hall));
		g_assert_true(ticked(card, den));
	}
}

/* Spec: The default device is removed */
static void
test_default_removed(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *path = book_path(fx->ledger);
	/* (Den is added last and Hall between, so neither names nor ids decide.) */
	gint64 den = reader_device(fx, "Den paperwhite", "den@kindle.example", 2);
	gint64 hall = reader_device(fx, "Hall reader", "hall@kindle.example", 1);
	g_autofree gchar *make_den = default_path(den);
	g_autofree gchar *remove_den = g_strdup_printf(AXIS_BOOKS_DEVICES_PATH "/%" G_GINT64_FORMAT "/remove", den);
	g_autofree gchar *remove_kitchen = g_strdup_printf(AXIS_BOOKS_DEVICES_PATH "/%" G_GINT64_FORMAT "/remove",
		fx->device);

	g_assert_cmpuint(post(fx, fx->reader, AXIS_BOOKS_DEVICES_PATH, make_den, NULL, NULL, NULL), ==, 303);
	g_assert_cmpuint(post(fx, fx->reader, AXIS_BOOKS_DEVICES_PATH, remove_den, NULL, NULL, NULL), ==, 303);
	{
		g_autofree gchar *card = page(fx, fx->reader, path, 200);

		g_assert_true(ticked(card, fx->device));
		g_assert_false(ticked(card, hall));
	}
	g_assert_cmpuint(post(fx, fx->reader, AXIS_BOOKS_DEVICES_PATH, remove_kitchen, NULL, NULL, NULL), ==, 303);
	{
		g_autofree gchar *devices = page(fx, fx->reader, AXIS_BOOKS_DEVICES_PATH, 200);
		g_autofree gchar *only = device_row(devices, "Hall reader");

		g_assert_nonnull(strstr(only, ">Default: "));
		g_assert_null(strstr(devices, "Make default"));
	}
}

/* Spec: Another person's device cannot be made the default */
static void
test_default_others(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *path = book_path(fx->ledger);
	gint64 hall = reader_device(fx, "Hall reader", "hall@kindle.example", 1);
	g_autofree gchar *make_hall = default_path(hall);
	g_autofree gchar *make_admins = default_path(fx->admin_device);

	g_assert_cmpuint(post(fx, fx->reader, AXIS_BOOKS_DEVICES_PATH, make_hall, NULL, NULL, NULL), ==, 303);
	g_assert_cmpuint(post(fx, fx->reader, AXIS_BOOKS_DEVICES_PATH, make_admins, NULL, NULL, NULL), ==, 404);
	/* An administrator's post of the reader's device is refused too. */
	{
		g_autofree gchar *make_kitchen = default_path(fx->device);

		g_assert_cmpuint(post(fx, fx->admin, AXIS_BOOKS_DEVICES_PATH, make_kitchen, NULL, NULL, NULL), ==, 404);
	}
	{
		g_autofree gchar *card = page(fx, fx->reader, path, 200);

		g_assert_true(ticked(card, hall));
		g_assert_false(ticked(card, fx->device));
	}
}

/* Spec: One device ticked of three, none ticked, and the field of before */
static void
test_several_post(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *path = book_path(fx->ledger);
	g_autofree gchar *send = g_strdup_printf("%s/send", path);
	g_autofree gchar *form = NULL;
	g_autofree gchar *location = NULL;
	g_autofree gchar *refused = NULL;
	gint64 hall = reader_device(fx, "Hall reader", "hall@kindle.example", 1);
	gint64 den = reader_device(fx, "Den paperwhite", "den@kindle.example", 2);

	/* None ticked: the card again, saying so, and nothing sent. */
	g_assert_cmpuint(post(fx, fx->reader, path, send, NULL, &location, NULL), ==, 303);
	g_assert_nonnull(strstr(location, "done=send-none"));
	{
		g_autofree gchar *card = page(fx, fx->reader, location, 200);

		g_assert_nonnull(strstr(card, "Tick at least one device."));
		g_assert_nonnull(strstr(card, "send-devices"));
	}
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_send"), ==, 0);
	/* One of three. */
	form = g_strdup_printf("device-%" G_GINT64_FORMAT "=yes", den);
	g_clear_pointer(&location, g_free);
	g_assert_cmpuint(post(fx, fx->reader, path, send, form, &location, NULL), ==, 303);
	g_assert_nonnull(strstr(location, "done=send-queued"));
	g_assert_null(strstr(location, "several"));
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_send"), ==, 1);
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_send WHERE device_id = %" G_GINT64_FORMAT,
		den), ==, 1);
	/* The one field of a page drawn before the boxes, on another book. */
	{
		g_autofree gchar *pdf = book_path(fx->pdf);
		g_autofree gchar *pdf_send = g_strdup_printf("%s/send", pdf);
		g_autofree gchar *old = g_strdup_printf("device=%" G_GINT64_FORMAT, hall);

		g_clear_pointer(&location, g_free);
		g_assert_cmpuint(post(fx, fx->reader, pdf, pdf_send, old, &location, NULL), ==, 303);
		g_assert_nonnull(strstr(location, "done=send-queued"));
		g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_send WHERE device_id = %" G_GINT64_FORMAT
			" AND book_id = %" G_GINT64_FORMAT, hall, fx->pdf), ==, 1);
	}
	/* A revoked device among those ticked: none, and the page names it. */
	exec_sql(fx, "UPDATE book_device SET state = 'revoked' WHERE id = %" G_GINT64_FORMAT, hall);
	g_clear_pointer(&form, g_free);
	form = g_strdup_printf("device-%" G_GINT64_FORMAT "=yes&device-%" G_GINT64_FORMAT "=yes", fx->device, hall);
	g_assert_cmpuint(post(fx, fx->reader, path, send, form, NULL, &refused), ==, 409);
	g_assert_nonnull(strstr(refused, "Nothing was sent. Hall reader: an administrator revoked the address."));
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_send"), ==, 2);
	/* A box that is not a number: not one this page made. */
	g_assert_cmpuint(post(fx, fx->reader, path, send, "device-x=yes", NULL, NULL), ==, 404);
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_send"), ==, 2);
}

/* Spec: Another person's device among those ticked */
static void
test_several_others(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *path = book_path(fx->ledger);
	g_autofree gchar *send = g_strdup_printf("%s/send", path);
	g_autofree gchar *form = g_strdup_printf("device-%" G_GINT64_FORMAT "=yes&device-%" G_GINT64_FORMAT "=yes",
		fx->device, fx->admin_device);

	reader_device(fx, "Hall reader", "hall@kindle.example", 1);
	g_assert_cmpuint(post(fx, fx->reader, path, send, form, NULL, NULL), ==, 404);
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_send"), ==, 0);
}

/* Spec: Send it again, to one device sent to and one not */
static void
test_several_again(
	Fixture       *fx,
	gconstpointer  data
){
	g_autofree gchar *path = book_path(fx->ledger);
	g_autofree gchar *send = g_strdup_printf("%s/send", path);
	g_autofree gchar *form = NULL;
	g_autofree gchar *body = NULL;
	g_autofree gchar *location = NULL;
	g_autofree gchar *field = NULL;
	gint64 hall = reader_device(fx, "Hall reader", "hall@kindle.example", 1);

	send_in(fx, "sent", NULL);
	form = g_strdup_printf("device-%" G_GINT64_FORMAT "=yes&device-%" G_GINT64_FORMAT "=yes", fx->device, hall);
	g_assert_cmpuint(post(fx, fx->reader, path, send, form, NULL, &body), ==, 200);
	g_assert_nonnull(strstr(body, "Send it again?"));
	g_assert_nonnull(strstr(body, "Kitchen tablet: sent on "));
	g_assert_nonnull(strstr(body, "; it is sent again."));
	g_assert_nonnull(strstr(body, "Hall reader: not sent yet; it is sent now."));
	g_assert_nonnull(strstr(body, ">Send to these 2 devices</button>"));
	g_assert_nonnull(strstr(body, "Back to the book"));
	field = g_strdup_printf("name=\"device-%" G_GINT64_FORMAT "\"", hall);
	g_assert_nonnull(strstr(body, field));
	g_assert_nonnull(strstr(body, "name=\"again\""));
	no_script_no_style(body);
	/* Nothing is sent before its button. */
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_send"), ==, 1);
	g_clear_pointer(&form, g_free);
	form = g_strdup_printf("device-%" G_GINT64_FORMAT "=yes&device-%" G_GINT64_FORMAT "=yes&again=yes", fx->device,
		hall);
	g_assert_cmpuint(post(fx, fx->reader, path, send, form, &location, NULL), ==, 303);
	g_assert_nonnull(strstr(location, "done=send-queued-several"));
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM book_send WHERE state = 'queued'"), ==, 2);
	/* The card then has a row of each send, each naming its device. */
	{
		g_autofree gchar *card = page(fx, fx->reader, location, 200);

		g_assert_cmpuint(count_of(card, "class=\"send-row\""), ==, 3);
		g_assert_nonnull(strstr(card, ", to Hall reader, by hand:"));
		g_assert_nonnull(strstr(card, ", to Kitchen tablet, by hand:"));
		g_assert_nonnull(strstr(card, "Queued: Axis mails it to each device you ticked"));
	}
	/* One device alone: the page as it was, with its one button. */
	exec_sql(fx, "UPDATE book_send SET state = 'sent', lease = gen_random_uuid(), ending_at = now(), ended_at = now()"
		" WHERE state = 'queued'");
	g_clear_pointer(&form, g_free);
	g_clear_pointer(&body, g_free);
	form = g_strdup_printf("device-%" G_GINT64_FORMAT "=yes", hall);
	g_assert_cmpuint(post(fx, fx->reader, path, send, form, NULL, &body), ==, 200);
	g_assert_nonnull(strstr(body, ">Send it again</button>"));
	g_assert_nonnull(strstr(body, "Hall reader: sent on "));
	g_assert_nonnull(strstr(body, "name=\"device\""));
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	ADD_CASE("/web/books/rights/send", test_rights);
	ADD_CASE("/web/books/device-ids-of-others", test_device_ids_of_others);
	ADD_CASE("/web/books/device-address-where", test_device_address_where);
	ADD_CASE("/web/books/no-autocorrect", test_no_autocorrect);
	ADD_CASE("/web/books/device-rename", test_device_rename);
	ADD_CASE("/web/books/from-empty", test_from_empty);
	ADD_CASE("/web/books/card-says-what-is-sent", test_card_says_what_is_sent);
	ADD_CASE("/web/books/mail-app-password-where", test_mail_app_password_where);
	ADD_CASE("/web/books/check-server", test_check_server);
	ADD_CASE("/web/books/mail-off/page", test_mail_off);
	ADD_CASE("/web/books/mobi-not-sent", test_mobi_not_sent);
	ADD_CASE("/web/books/send-state", test_send_state);
	ADD_CASE("/web/books/history-private", test_history_private);
	ADD_CASE("/web/jobs/send-retry-elsewhere", test_send_retry_elsewhere);
	ADD_CASE("/books/kindle/send-when-it-arrives-series/choice", test_follow_wish);
	ADD_CASE("/web/books/send-several/card", test_several_card);
	ADD_CASE("/web/books/send-several/default-ticks", test_several_default_ticks);
	ADD_CASE("/web/books/send-several/post", test_several_post);
	ADD_CASE("/web/books/send-several/others", test_several_others);
	ADD_CASE("/web/books/send-several/again", test_several_again);
	ADD_CASE("/web/books/default-device/make", test_default_make);
	ADD_CASE("/web/books/default-device/removed", test_default_removed);
	ADD_CASE("/web/books/default-device/others", test_default_others);

	return g_test_run();
}
