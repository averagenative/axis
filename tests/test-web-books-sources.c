/*
 * test-web-books-sources.c - the Book sources page with the real shell on an
 * ephemeral loopback port, a real database, and the made-up "Public Shelf" as
 * a stand-in on loopback (tests/axis-test-sources.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (books): Switched on; No host, as a person meets it; A
 * challenge, whose notice names the source and links to its row; Viewer, of
 * this page.  And the page as an administrator uses it: a source that Axis
 * ships installed, its host set, confirmed and switched on; one installed from
 * a file, and files that are refused; a key that is never shown; lower
 * limits; the source removed.
 */

#include <glib.h>
#include <libsoup/soup.h>
#include <string.h>

#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-sources.h"
#include "axis-test-web.h"
#include "web/axis-session-store.h"
#include "web/axis-web.h"
#include "web/axis-web-auth.h"

AXIS_TEST_SOURCES_MAIN

#define PAGE "/books/sources"
#define KEY  "made-up-member-key-52"

typedef struct
{
	AxisTestSources  s;
	HtmxServer      *server;
	AxisWebAuth     *auth;
	AxisWeb         *web;
	SoupSession     *session;
	guint16          port;
	gchar           *admin;
	gchar           *viewer;
} Fixture;

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	memset(fx, 0, sizeof(*fx));
	axis_session_store_set_idle_seconds(30 * 24 * 3600);
	axis_test_sources_setup(&fx->s);
	if (fx->s.t == NULL)
		return;
	fx->server = htmx_server_new();
	g_assert_true(htmx_server_listen_on(fx->server, "127.0.0.1", 0, &error));
	fx->auth = axis_web_auth_new(NULL, "", AXIS_SECURE_COOKIES_AUTO, &error);
	g_assert_no_error(error);
	fx->web = axis_web_new(fx->server, fx->s.registry, fx->auth);
	g_assert_true(htmx_server_start(fx->server, &error));
	g_assert_no_error(error);
	fx->admin = axis_web_auth_open_test_session(fx->auth, "root", AXIS_USER_ROLE_ADMIN);
	fx->viewer = axis_web_auth_open_test_session(fx->auth, "viewer", AXIS_USER_ROLE_USER);
	fx->port = axis_test_web_port(fx->server);
	fx->session = soup_session_new_with_options("timeout", 30, "idle-timeout", 30, NULL);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	if (fx->s.t != NULL) {
		g_object_unref(fx->session);
		htmx_server_stop(fx->server);
		axis_web_stop(fx->web);
		axis_books_stop(fx->s.books);
		while (g_main_context_iteration(NULL, FALSE))
			;
		axis_web_free(fx->web);
		axis_web_auth_free(fx->auth);
		g_object_unref(fx->server);
		g_free(fx->admin);
		g_free(fx->viewer);
	}
	axis_test_sources_teardown(&fx->s);
}

AXIS_TEST_DB_CASES(Fixture, fx->s.t != NULL)

#define ADD_DB(path, func, data) AXIS_TEST_ADD_DB_CASE(path, Fixture, data, func)

/* ── Helpers ────────────────────────────────────────────────────── */

static void
assert_has(
	const gchar *text,
	const gchar *words
){
	g_autofree gchar *plain = text != NULL ? axis_test_web_unbroken(text) : NULL;

	if (plain == NULL || strstr(plain, words) == NULL)
		g_error("\"%s\" is not in: %s\n(\"%s\" is not there)", words, text != NULL ? text : "(nothing)", words);
}

static void
assert_lacks(
	const gchar *text,
	const gchar *words
){
	if (text != NULL && strstr(text, words) != NULL)
		g_error("\"%s\" is in: %s\n(\"%s\" is there)", words, text, words);
}

/* The page as @cookie sees it, which is a page of Axis's: no script and no
 * style in it. */
static gchar *
page_as(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *path
){
	AxisTestReply reply = axis_test_web_request(fx->session, fx->port, "GET", path, cookie, NULL, NULL);
	g_autoptr(GRegex) script = g_regex_new("<script(?![^>]*\\ssrc=)|<[a-zA-Z][^>]*\\son[a-z]+=|style=\"|<style", 0, 0, NULL);
	gchar *body;

	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_false(g_regex_match(script, reply.body, 0, NULL));
	body = g_strdup(reply.body);
	axis_test_reply_clear(&reply);
	return body;
}

/* The card of the element @id in @page, to the next card. */
static gchar *
card_of(
	const gchar *page,
	const gchar *id
){
	g_autofree gchar *mark = g_strdup_printf("id=\"%s\"", id);
	const gchar *at = strstr(page, mark);
	const gchar *end;

	if (at == NULL)
		g_error("no %s in: %s", mark, page);
	end = strstr(at, "<section");
	return end != NULL ? g_strndup(at, (gsize)(end - at)) : g_strdup(at);
}

/* A form posted from the page: its answer. */
static AxisTestReply
post_as(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *path,
	const gchar *form
){
	AxisTestReply opened = axis_test_web_request(fx->session, fx->port, "GET", cookie == fx->admin ? PAGE : "/books", cookie,
		NULL, NULL);
	g_autofree gchar *token = axis_test_web_csrf_token(opened.body);
	g_autofree gchar *escaped = g_uri_escape_string(token != NULL ? token : "", NULL, TRUE);
	g_autofree gchar *body = g_strdup_printf("_csrf=%s%s%s", escaped, form[0] != '\0' ? "&" : "", form);

	axis_test_reply_clear(&opened);
	return axis_test_web_request(fx->session, fx->port, "POST", path, cookie, NULL, body);
}

/* Posts what an administrator does to the source @id ("on", "host", ...),
 * which leads back to its card with @done. */
static void
act(
	Fixture     *fx,
	gint64       id,
	const gchar *what,
	const gchar *form,
	const gchar *done
){
	g_autofree gchar *path = g_strdup_printf(PAGE "/%" G_GINT64_FORMAT "/%s", id, what);
	g_autofree gchar *to = g_strdup_printf(PAGE "?done=%s&at=source-%" G_GINT64_FORMAT "#source-%" G_GINT64_FORMAT, done, id,
		id);
	AxisTestReply reply = post_as(fx, fx->admin, path, form);

	if (reply.status != 303 || g_strcmp0(axis_test_reply_header(&reply, "Location"), to) != 0)
		g_error("%s: %u to %s: %s", path, reply.status, axis_test_reply_header(&reply, "Location"), reply.body);
	axis_test_reply_clear(&reply);
}

/* The same, refused with @words; the page is still there. */
static void
refused(
	Fixture     *fx,
	const gchar *path,
	const gchar *form,
	guint        status,
	const gchar *words
){
	AxisTestReply reply = post_as(fx, fx->admin, path, form);

	if (reply.status != status)
		g_error("%s: %u: %s", path, reply.status, reply.body);
	assert_has(reply.body, words);
	axis_test_reply_clear(&reply);
}

static void
refused_for(
	Fixture     *fx,
	gint64       id,
	const gchar *what,
	const gchar *form,
	const gchar *words
){
	g_autofree gchar *path = g_strdup_printf(PAGE "/%" G_GINT64_FORMAT "/%s", id, what);

	refused(fx, path, form, 400, words);
}

static gint64
only_source(Fixture *fx)
{
	g_autofree gchar *id = axis_test_sources_q(&fx->s, "SELECT id FROM book_source WHERE kind <> 'irc'");

	g_assert_nonnull(id);
	return g_ascii_strtoll(id, NULL, 10);
}

/* The definition file @text uploaded as the page's form does it. */
static AxisTestReply
upload(
	Fixture     *fx,
	const gchar *text
){
	g_autofree gchar *page = page_as(fx, fx->admin, PAGE);
	g_autofree gchar *token = axis_test_web_csrf_token(page);
	g_autofree gchar *url = g_strdup_printf("http://127.0.0.1:%u" PAGE "/install", (guint)fx->port);
	g_autofree gchar *body = g_strdup_printf("--XbX\r\nContent-Disposition: form-data; name=\"_csrf\"\r\n\r\n%s\r\n"
		"--XbX\r\nContent-Disposition: form-data; name=\"definition\"; filename=\"source.yml\"\r\n"
		"Content-Type: application/yaml\r\n\r\n%s\r\n--XbX--\r\n", token, text);
	g_autoptr(GBytes) bytes = g_bytes_new(body, strlen(body));
	g_autoptr(GBytes) answer = NULL;
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;
	gsize size = 0;
	gconstpointer data;

	memset(&reply, 0, sizeof(reply));
	reply.message = soup_message_new("POST", url);
	soup_message_add_flags(reply.message, SOUP_MESSAGE_NO_REDIRECT);
	soup_message_headers_append(soup_message_get_request_headers(reply.message), "Cookie", fx->admin);
	soup_message_set_request_body_from_bytes(reply.message, "multipart/form-data; boundary=XbX", bytes);
	answer = axis_test_web_send(fx->session, reply.message, &error);
	g_assert_no_error(error);
	data = g_bytes_get_data(answer, &size);
	reply.body = g_strndup(data != NULL ? data : "", size);
	reply.length = size;
	reply.status = soup_message_get_status(reply.message);
	return reply;
}

/* ── The page ───────────────────────────────────────────────────── */

/*
 * Spec (books): Switched on.  The source is there as off, with its terms, its
 * limits and what it is; an administrator switches it on, the page shows who
 * and when, and the next search of a book asks it.  Switched off again, it is
 * asked nothing.
 */
static void
test_switched_on(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition(fx->s.host, 20, NULL);
	gint64 book = axis_test_sources_book(&fx->s);
	gint64 id = axis_test_sources_install(&fx->s, text, FALSE);
	g_autofree gchar *card_id = g_strdup_printf("source-%" G_GINT64_FORMAT, id);
	g_autofree gchar *off = page_as(fx, fx->admin, PAGE);
	g_autofree gchar *off_card = card_of(off, card_id);
	g_autofree gchar *on = NULL;
	g_autofree gchar *on_card = NULL;
	g_autofree gchar *back = NULL;

	axis_test_sources_lists(&fx->s, "");
	assert_has(off, "<h1>Book sources</h1><p class=\"page-intro\">");
	/* In Books' row, for administrators. */
	assert_has(off, "<a class=\"current\" aria-current=\"page\" href=\"/books/sources\">Book sources</a>");
	assert_has(off_card, "Public Shelf");
	assert_has(off_card, ">Off</span>");
	assert_has(off_card, "Off: Axis asks it nothing.");
	assert_has(off_card, "Public domain");
	assert_has(off_card, "Its terms permit automated clients.");
	assert_has(off_card, "Programs may read the catalogue.");
	assert_has(off_card, "<a rel=\"noreferrer noopener\" href=\"https://shelf.example.org/terms\" target=\"_blank\">Read its "
		"terms</a>");
	assert_has(off_card, "0 of 100 today, and at most 30 a minute");
	assert_has(off_card, "0 of 20 today, and at most 30 a minute");
	assert_has(off_card, "is yours to answer for.");
	assert_has(off_card, "Switch Public Shelf on");
	/* Its terms permit it: nothing more to confirm. */
	assert_lacks(off_card, "although its terms");
	assert_lacks(off_card, "Switched on by");

	act(fx, id, "on", "", "on");
	on = page_as(fx, fx->admin, PAGE "?done=on");
	on_card = card_of(on, card_id);
	assert_has(on, "Switched on. The next search of a book asks it too.");
	assert_has(on_card, "Switched on by root, 20");
	assert_has(on_card, ">On</span>");
	assert_has(on_card, "Switch Public Shelf off");
	assert_has(on_card, "Axis is fetching no file from it now. A file that is on its way is given up:");
	assert_has(on_card, "the release goes on no blocklist. A file that has arrived is imported as ever.");
	g_assert_cmpstr(axis_test_sources_search(&fx->s, book, "manual").outcome, ==, "nothing_found");
	g_assert_cmpuint(axis_test_plex_count(fx->s.site, "/search.json"), ==, 1);

	act(fx, id, "off", "", "off");
	back = page_as(fx, fx->admin, PAGE);
	assert_has(back, "Off: Axis asks it nothing.");
	assert_has(back, "1 of 100 today");
	axis_test_db_exec(fx->s.t->db, "UPDATE book_source_use SET answered = false");
	axis_test_sources_search(&fx->s, book, "manual");
	g_assert_cmpuint(axis_test_plex_count(fx->s.site, "/search.json"), ==, 1);
}

/*
 * Library Genesis from the page alone: it comes with Axis and is not
 * installed; installed, it is off and says to set its host first (spec: No
 * host); then it is switched on only by a person who confirms it by its name.
 */
static void
test_library_genesis(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = page_as(fx, fx->admin, PAGE);
	g_autofree gchar *offered = card_of(before, "shipped-axis-library-genesis");
	g_autofree gchar *installed = NULL;
	g_autofree gchar *ready = NULL;
	g_autofree gchar *on = NULL;
	g_autofree gchar *saved = NULL;
	g_autofree gchar *n = NULL;
	AxisTestReply reply;
	gint64 id;

	assert_has(offered, "Library Genesis");
	assert_has(offered, "Not installed");
	assert_has(offered, "Its terms do not say whether automated clients are permitted.");
	assert_has(offered, "Not set");
	assert_has(offered, "Its definition comes with Axis. Installed, it is off: you then set its host, and switch it on.");
	assert_lacks(offered, "/on\"");
	n = axis_test_sources_q(&fx->s, "SELECT count(*) FROM book_source WHERE kind <> 'irc'");
	g_assert_cmpstr(n, ==, "0");

	refused(fx, PAGE "/shipped", "definition=axis-other", 404, "There is no such book source");
	reply = post_as(fx, fx->admin, PAGE "/shipped", "definition=axis-library-genesis");
	g_assert_cmpuint(reply.status, ==, 303);
	assert_has(axis_test_reply_header(&reply, "Location"), "done=installed&at=source-");
	axis_test_reply_clear(&reply);
	id = only_source(fx);
	installed = page_as(fx, fx->admin, PAGE);
	assert_lacks(installed, "id=\"shipped-axis-library-genesis\"");
	assert_has(installed, "Its host is not set. Set the host of Library Genesis first");
	assert_has(installed, "Axis has no address of Library Genesis and does not look for one.");
	assert_has(installed, "Where to find it: ");
	/* A search is two requests, and the count of searches says so. */
	assert_has(installed, "0 of 200 today, and at most 5 a minute. Each search is 2 requests.");
	assert_lacks(installed, "Switch Library Genesis on");
	/* No host: it stays off, however it is asked. */
	refused_for(fx, id, "on", "confirm=yes&name=Library+Genesis", "Set the host of Library Genesis first");
	/* What is not a name is refused, with what is wrong, and stays in the field. */
	refused_for(fx, id, "host", "host=books+mirror.example", "The host cannot be used: a name is made of letters, digits, dots "
		"and dashes");
	refused_for(fx, id, "host", "host=books+mirror.example", "value=\"books mirror.example\"");
	/* An address copied from the browser is taken for the name in it, and the name that was saved is said. */
	act(fx, id, "host", "host=+HTTPS%3A%2F%2FBooks-Mirror.example%2Findex.php%3Freq%3Dx+", "host");
	{
		g_autofree gchar *where = g_strdup_printf(PAGE "?done=host&at=source-%" G_GINT64_FORMAT, id);

		saved = page_as(fx, fx->admin, where);
	}
	assert_has(saved, "The host is saved: books-mirror.example.");
	g_free(n);
	n = axis_test_sources_q(&fx->s, "SELECT host FROM book_source WHERE kind <> 'irc'");
	g_assert_cmpstr(n, ==, "books-mirror.example");
	/* (Axis asks over https in any case.) */
	act(fx, id, "host", "host=http%3A%2F%2Fbooks-mirror.example", "host");
	act(fx, id, "host", "host=+Books-Mirror.example+", "host");
	ready = page_as(fx, fx->admin, PAGE);
	assert_has(ready, "value=\"books-mirror.example\"");
	assert_lacks(ready, "Its host is not set");
	assert_has(ready, "Switch Library Genesis on, although its terms do not say whether programs such as Axis are permitted");
	refused_for(fx, id, "on", "name=Library+Genesis", "The terms of Library Genesis do not say");
	refused_for(fx, id, "on", "confirm=yes&name=Public+Shelf", "when you confirm it by its name");
	/* A page that is out of date: its host was set since. */
	assert_has(ready, "name=\"revision\" value=\"2\"");
	refused_for(fx, id, "on", "confirm=yes&name=Library+Genesis&revision=1", "Library Genesis was changed since you opened this "
		"page");
	g_free(n);
	n = axis_test_sources_q(&fx->s, "SELECT enabled FROM book_source WHERE kind <> 'irc'");
	g_assert_cmpstr(n, ==, "f");
	act(fx, id, "on", "confirm=yes&name=Library+Genesis&revision=2", "on");
	on = page_as(fx, fx->admin, PAGE);
	assert_has(on, "Switched on by root, ");
	/* Emptied, it is off again. */
	act(fx, id, "host", "host=", "host-none");
	g_free(n);
	n = axis_test_sources_q(&fx->s, "SELECT enabled FROM book_source WHERE kind <> 'irc'");
	g_assert_cmpstr(n, ==, "f");
}

/* A newer version of a definition that Axis ships is offered, and installed
 * on a person's word: the source is then off, and its host stays. */
static void
test_newer(Fixture *fx, gconstpointer data)
{
	const gchar *text = axis_books_sources_shipped_text("axis-library-genesis");
	g_auto(GStrv) parts = g_strsplit(text, "\nversion: ", 2);
	const gchar *rest = strchr(parts[1], '\n');
	/* (A version of 0 is one that states none.) */
	g_autofree gchar *older = g_strconcat(parts[0], rest, NULL);
	g_autoptr(GError) error = NULL;
	gint64 id = axis_test_sources_install(&fx->s, text, FALSE);
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	AxisTestReply reply;

	/* (A file may not take the id of a shipped definition: the row is made older.) */
	{
		g_autofree gchar *sql = g_strdup_printf("UPDATE book_source SET definition = $axis$%s$axis$, version = 0"
			" WHERE kind <> 'irc'", older);

		axis_test_db_exec(fx->s.t->db, sql);
	}
	g_assert_true(axis_books_sources_set_host(fx->s.books, id, -1, "books-mirror.example", &error));
	g_assert_true(axis_books_sources_set_enabled(fx->s.books, id, TRUE, "Library Genesis", "root", &error));
	g_assert_no_error(error);
	before = page_as(fx, fx->admin, PAGE);
	assert_has(before, "of its definition, and version 0 is installed. Installing the newer one switches the source off");
	reply = post_as(fx, fx->admin, PAGE "/shipped", "definition=axis-library-genesis");
	assert_has(axis_test_reply_header(&reply, "Location"), "done=replaced");
	axis_test_reply_clear(&reply);
	after = page_as(fx, fx->admin, PAGE "?done=replaced");
	assert_has(after, "the source is switched off, because its terms may have changed");
	assert_has(after, "Off: Axis asks it nothing.");
	assert_has(after, "value=\"books-mirror.example\"");
	assert_lacks(after, "is installed. Installing the newer one");
	/* The same once more. */
	reply = post_as(fx, fx->admin, PAGE "/shipped", "definition=axis-library-genesis");
	assert_has(axis_test_reply_header(&reply, "Location"), "done=unchanged");
	axis_test_reply_clear(&reply);
}

/* From a file: a definition is installed, and off; an indexer's, one with an
 * id of Axis's own, and nothing at all are refused with the reason. */
static void
test_from_file(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition("shelf.example.org", 20, NULL);
	g_auto(GStrv) parts = g_strsplit(text, "id: publicshelf\n", 2);
	g_autofree gchar *own = g_strdup_printf("%sid: axis.irc\n%s", parts[0], parts[1]);
	g_autofree gchar *shipped_id = g_strdup_printf("%sid: Axis-Library-Genesis\n%s", parts[0], parts[1]);
	const struct
	{
		const gchar *text;
		const gchar *words;
	} bad[] = {
		{ own, "Its id, axis.irc, begins with &quot;axis.&quot;, which is kept for the sources that are built into Axis" },
		{ shipped_id, "Its id, Axis-Library-Genesis, begins with &quot;axis-&quot;, which is kept for the definitions that come with "
			"Axis" },
		{ "id: a\nname: A\nlinks: [https://a.example/]\n", "It is not the definition of a direct source of books" },
		{ "", "Choose a definition file to install." }
	};
	g_autofree gchar *page = NULL;
	g_autofree gchar *n = NULL;
	AxisTestReply reply;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(bad); i++) {
		g_autofree gchar *plain = NULL;

		reply = upload(fx, bad[i].text);
		g_assert_cmpuint(reply.status, ==, 400);
		plain = g_strdup(reply.body);
		if (strstr(plain, bad[i].words) == NULL)
			assert_has(plain, i == 0 ? "is kept for the sources that are built into Axis" : bad[i].words);
		axis_test_reply_clear(&reply);
	}
	n = axis_test_sources_q(&fx->s, "SELECT count(*) FROM book_source WHERE kind <> 'irc'");
	g_assert_cmpstr(n, ==, "0");
	reply = upload(fx, text);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_has(axis_test_reply_header(&reply, "Location"), "done=installed");
	axis_test_reply_clear(&reply);
	page = page_as(fx, fx->admin, PAGE);
	assert_has(page, "Public Shelf");
	assert_has(page, "Off: Axis asks it nothing.");
	assert_has(page, "Version 1, by root, ");
	assert_has(page, "shelf.example.org");
}

/* A key: where a person finds theirs, that it is set and never what it is;
 * an empty field changes nothing. */
static void
test_key(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition(NULL, 20, "key: {label: Member's key, page: /account/, paid: true}\n");
	gint64 id = axis_test_sources_install(&fx->s, text, FALSE);
	g_autofree gchar *none = page_as(fx, fx->admin, PAGE);
	g_autofree gchar *set = NULL;
	g_autofree gchar *kept = NULL;
	g_autofree gchar *removed = NULL;

	assert_has(none, "No key is set.");
	assert_has(none, "Set the host first: this then links to the page of the source where you find yours.");
	act(fx, id, "host", "host=books-mirror.example", "host");
	refused_for(fx, id, "on", "", "It needs a key");
	refused_for(fx, id, "key", "key=with+a+space", "without a space");
	act(fx, id, "key", "key=" KEY, "key");
	set = page_as(fx, fx->admin, PAGE);
	assert_has(set, "A key is set. Axis shows it nowhere");
	assert_lacks(set, KEY);
	assert_has(set, "href=\"https://books-mirror.example/account/\"");
	assert_has(set, "It comes with a paid membership.");
	refused_for(fx, id, "key", "key=", "Type the key, or use the button that removes it.");
	kept = axis_test_sources_q(&fx->s, "SELECT secret FROM book_source WHERE kind <> 'irc'");
	g_assert_cmpstr(kept, ==, KEY);
	act(fx, id, "on", "", "on");
	act(fx, id, "key", "remove=yes", "key-removed");
	removed = axis_test_sources_q(&fx->s, "SELECT (secret IS NULL) || ' ' || enabled FROM book_source WHERE kind <> 'irc'");
	g_assert_cmpstr(removed, ==, "true false");
}

/* Lower limits than the definition's hold; higher ones are refused, with the
 * most that can be set. */
static void
test_limits(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition("shelf.example.org", 20, NULL);
	gint64 id = axis_test_sources_install(&fx->s, text, FALSE);
	g_autofree gchar *page = NULL;
	g_autofree gchar *row = NULL;

	refused_for(fx, id, "limits", "searches_day=101&searches_minute=30&fetches_day=20&fetches_minute=30&wait=0",
		"Public Shelf: set 1 to 100 searches a day. Its definition allows no more.");
	refused_for(fx, id, "limits", "searches_day=100&searches_minute=30&fetches_day=0&fetches_minute=30&wait=0",
		"set 1 to 20 files a day");
	refused_for(fx, id, "limits", "searches_day=100&searches_minute=30&fetches_day=many&fetches_minute=30&wait=0",
		"set 1 to 20 files a day");
	refused_for(fx, id, "limits", "searches_day=100&searches_minute=30&fetches_day=20&fetches_minute=30&wait=900",
		"set 0 to 60 seconds between two requests");
	act(fx, id, "limits", "searches_day=100&searches_minute=30&fetches_day=3&fetches_minute=30&wait=4", "limits");
	page = page_as(fx, fx->admin, PAGE);
	assert_has(page, "0 of 3 today, and at most 30 a minute");
	assert_has(page, "0 of 100 today, and at most 30 a minute");
	assert_has(page, "4 seconds between two requests, at least");
	/* What is the definition's own stays the definition's. */
	row = axis_test_sources_q(&fx->s, "SELECT coalesce(searches_day::text, '-') || ' ' || fetches_day || ' ' || wait_s"
		" FROM book_source WHERE kind <> 'irc'");
	g_assert_cmpstr(row, ==, "- 3 4");
}

/*
 * Spec (books): A challenge.  The page says why the source is not asked and
 * until when, and its last refusal; and "Needs attention" has one notice that
 * names it and links to its card.  Removed on a person's word, both are gone.
 */
static void
test_notice(Fixture *fx, gconstpointer data)
{
	static const gchar challenge[] = "<html><head><title>Just a moment...</title></head></html>";
	g_autofree gchar *text = axis_test_sources_definition(fx->s.host, 20, NULL);
	g_autoptr(GBytes) body = g_bytes_new_static(challenge, strlen(challenge));
	gint64 book = axis_test_sources_book(&fx->s);
	gint64 id = axis_test_sources_install(&fx->s, text, TRUE);
	g_autofree gchar *link = g_strdup_printf("href=\"/books/sources#source-%" G_GINT64_FORMAT "\"", id);
	g_autofree gchar *remove = g_strdup_printf(PAGE "/%" G_GINT64_FORMAT "/remove", id);
	g_autofree gchar *page = NULL;
	g_autofree gchar *attention = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *n = NULL;
	AxisTestReply reply;

	axis_test_plex_route_full(fx->s.site, "/search.json", 200, "text/html", body, NULL);
	g_assert_cmpstr(axis_test_sources_search(&fx->s, book, "scheduled").outcome, ==, "indexer_error");
	page = page_as(fx, fx->admin, PAGE);
	assert_has(page, "On, and not asked now");
	assert_has(page, "Public Shelf answered with a browser challenge, which Axis does not pass. It is not asked again before ");
	assert_has(page, "Its last refusal");
	axis_test_web_read_attention(fx->web);
	attention = page_as(fx, fx->admin, "/attention");
	assert_has(attention, "The book source </span><bdi>Public Shelf</bdi><span> answered with a browser challenge, which Axis "
		"does not pass.");
	assert_has(attention, link);

	refused(fx, remove, "", 400, "Tick the box to remove the source.");
	reply = post_as(fx, fx->admin, remove, "confirm=yes");
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, PAGE "?done=removed");
	axis_test_reply_clear(&reply);
	n = axis_test_sources_q(&fx->s, "SELECT count(*) FROM book_source WHERE kind <> 'irc'");
	g_assert_cmpstr(n, ==, "0");
	axis_test_web_read_attention(fx->web);
	after = page_as(fx, fx->admin, "/attention");
	assert_lacks(after, "The book source");
	/* What is not there any more is said so. */
	refused(fx, remove, "confirm=yes", 404, "There is no such book source");
}

/* What a person saves is what they looked at: the forms of the host, the key
 * and the limits carry the revision of the card, and one that is out of date
 * is answered with a plain sentence and saves nothing. */
static void
test_stale_forms(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition(NULL, 20, "key: {label: Member's key, page: /account/}\n");
	gint64 id = axis_test_sources_install(&fx->s, text, FALSE);
	g_autofree gchar *card_id = g_strdup_printf("source-%" G_GINT64_FORMAT, id);
	g_autofree gchar *before = NULL;
	g_autofree gchar *card = NULL;
	g_autofree gchar *kept = NULL;
	const gchar *at;
	guint n = 0;

	act(fx, id, "host", "host=books-mirror.example", "host");
	act(fx, id, "key", "key=" KEY "&revision=2", "key");
	before = page_as(fx, fx->admin, PAGE);
	card = card_of(before, card_id);
	/* The host, the key, its removal, the limits and the switch. */
	for (at = card; (at = strstr(at, "name=\"revision\" value=\"2\"")) != NULL; at++)
		n++;
	g_assert_cmpuint(n, ==, 5);
	/* Another host meanwhile: the revision is 3. */
	act(fx, id, "host", "host=other-mirror.example&revision=2", "host");
	refused_for(fx, id, "key", "key=" KEY "-new&revision=2", "Public Shelf was changed since you opened this page");
	refused_for(fx, id, "key", "remove=yes&revision=2", "Look at its card again");
	refused_for(fx, id, "host", "host=third-mirror.example&revision=2", "Public Shelf was changed since you opened this page");
	refused_for(fx, id, "limits", "searches_day=1&searches_minute=1&fetches_day=1&fetches_minute=1&wait=0&revision=2",
		"Public Shelf was changed since you opened this page");
	kept = axis_test_sources_q(&fx->s, "SELECT secret || ' ' || host || ' ' || coalesce(searches_day::text, '-') FROM book_source"
		" WHERE kind <> 'irc'");
	g_assert_cmpstr(kept, ==, KEY " other-mirror.example -");
	act(fx, id, "limits", "searches_day=1&searches_minute=1&fetches_day=1&fetches_minute=1&wait=0&revision=3", "limits");
}

/* A stored definition that cannot be read at all has no kind and no terms to
 * show: nothing is said that it does not say. */
static void
test_unreadable(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = NULL;
	g_autofree gchar *card = NULL;
	g_autofree gchar *id = NULL;

	axis_test_db_exec(fx->s.t->db, "INSERT INTO book_source (definition_id, name, version, definition, enabled)"
		" VALUES ('broken', 'Broken Shelf', 1, 'not a definition: [', false)");
	id = axis_test_sources_q(&fx->s, "SELECT 'source-' || id FROM book_source WHERE kind <> 'irc'");
	page = page_as(fx, fx->admin, PAGE);
	card = card_of(page, id);
	assert_has(card, "Broken Shelf");
	assert_has(card, "Cannot be used");
	assert_lacks(card, "Public domain");
	assert_lacks(card, "Its terms permit");
	assert_lacks(card, "Terms");
	assert_lacks(card, "Kind");
}

/* What a definition says is shown as text and nothing else: markup in it is
 * escaped, and what only steers the direction of a text, or hides in it, is
 * left out. */
static void
test_markup(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *plain = axis_test_sources_definition("shelf.example.org", 20, NULL);
	g_auto(GStrv) parts = g_strsplit(plain, "name: Public Shelf", 2);
	g_autofree gchar *text = g_strconcat(parts[0], "name: \"<b>Evil</b> Pub\xE2\x80\xAElic\xE2\x80\x8B Shelf\xC2\x85\"", parts[1], NULL);
	g_autofree gchar *page = NULL;
	AxisTestReply reply = upload(fx, text);

	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	page = page_as(fx, fx->admin, PAGE);
	assert_has(page, "&lt;b&gt;Evil&lt;/b&gt; Public Shelf");
	assert_lacks(page, "<b>Evil");
	assert_lacks(page, "\xE2\x80\xAE");
	assert_lacks(page, "\xE2\x80\x8B");
	assert_lacks(page, "\xC2\x85");
}

/* The files that are being fetched from a source are counted on its card. */
static void
test_fetching_count(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition(fx->s.host, 20, NULL);
	gint64 id = axis_test_sources_install(&fx->s, text, FALSE);
	g_autofree gchar *card_id = g_strdup_printf("source-%" G_GINT64_FORMAT, id);
	g_autofree gchar *none = page_as(fx, fx->admin, PAGE);
	g_autofree gchar *one = NULL;
	g_autofree gchar *two = NULL;

	{
		g_autofree gchar *c = card_of(none, card_id);

		assert_has(c, "Axis is fetching no file from it now.");
	}
	axis_test_db_exec(fx->s.t->db, "INSERT INTO book_source_fetch (source_id, source_name, revision, release_name, file_key,"
		" max_bytes, state) SELECT id, name, revision, 'a', 'md5:00000000000000000000000000000001', 100, 'queued' FROM book_source"
		" WHERE kind <> 'irc'");
	axis_test_db_exec(fx->s.t->db, "INSERT INTO book_source_fetch (source_id, source_name, revision, release_name, file_key,"
		" max_bytes, state) SELECT id, name, revision, 'b', 'md5:00000000000000000000000000000002', 100, 'fetched' FROM book_source"
		" WHERE kind <> 'irc'");
	one = page_as(fx, fx->admin, PAGE);
	{
		g_autofree gchar *c = card_of(one, card_id);

		assert_has(c, "Axis is fetching 1 file from it now, or is about to.");
	}
	axis_test_db_exec(fx->s.t->db, "INSERT INTO book_source_fetch (source_id, source_name, revision, release_name, file_key,"
		" max_bytes, state) SELECT id, name, revision, 'c', 'md5:00000000000000000000000000000003', 100, 'fetching' FROM book_source"
		" WHERE kind <> 'irc'");
	two = page_as(fx, fx->admin, PAGE);
	{
		g_autofree gchar *c = card_of(two, card_id);

		assert_has(c, "Axis is fetching 2 files from it now, or is about to.");
	}
}

/* A form without the token of its session, or with another, changes nothing
 * and is answered 403: of every form on the page. */
static void
test_forms_need_a_token(Fixture *fx, gconstpointer data)
{
	static const gchar *const posts[] = { "install", "shipped", "host", "key", "limits", "on", "off", "remove" };
	g_autofree gchar *text = axis_test_sources_definition("shelf.example.org", 20, NULL);
	gint64 id = axis_test_sources_install(&fx->s, text, FALSE);
	g_autofree gchar *n = NULL;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(posts); i++) {
		g_autofree gchar *path = i < 2 ? g_strdup_printf(PAGE "/%s", posts[i]) : g_strdup_printf(PAGE "/%" G_GINT64_FORMAT "/%s",
			id, posts[i]);
		AxisTestReply plain = axis_test_web_request(fx->session, fx->port, "POST", path, fx->admin, NULL,
			"confirm=yes&name=Public+Shelf&host=a.example.org&definition=axis-library-genesis");
		AxisTestReply wrong = axis_test_web_request(fx->session, fx->port, "POST", path, fx->admin, NULL,
			"_csrf=not-the-token&confirm=yes&name=Public+Shelf&host=a.example.org&definition=axis-library-genesis");

		if (plain.status != 403 || wrong.status != 403)
			g_error("%s: %u and %u", path, plain.status, wrong.status);
		axis_test_reply_clear(&plain);
		axis_test_reply_clear(&wrong);
	}
	n = axis_test_sources_q(&fx->s, "SELECT count(*) || ' ' || bool_or(enabled) FROM book_source WHERE kind <> 'irc'");
	g_assert_cmpstr(n, ==, "1 false");
}

/* Someone who is not an administrator sees neither the page nor a link to
 * it, and changes nothing. */
static void
test_viewer(Fixture *fx, gconstpointer data)
{
	static const gchar *const posts[] = { "/install", "/shipped", "/1/host", "/1/key", "/1/limits", "/1/on", "/1/off",
		"/1/remove" };
	g_autofree gchar *text = axis_test_sources_definition("shelf.example.org", 20, NULL);
	g_autofree gchar *books = page_as(fx, fx->viewer, "/books");
	g_autofree gchar *n = NULL;
	AxisTestReply reply;
	guint i;

	(void)axis_test_sources_install(&fx->s, text, FALSE);
	assert_lacks(books, "/books/sources");
	reply = axis_test_web_request(fx->session, fx->port, "GET", PAGE, fx->viewer, NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 403);
	assert_lacks(reply.body, "Public Shelf");
	axis_test_reply_clear(&reply);
	for (i = 0; i < G_N_ELEMENTS(posts); i++) {
		g_autofree gchar *path = g_strconcat(PAGE, posts[i], NULL);

		reply = post_as(fx, fx->viewer, path, "confirm=yes&name=Public+Shelf&host=a.example.org&definition=axis-library-genesis");
		if (reply.status != 403)
			g_error("%s: %u", path, reply.status);
		axis_test_reply_clear(&reply);
	}
	n = axis_test_sources_q(&fx->s, "SELECT string_agg(definition_id || ' ' || enabled, ',') FROM book_source"
		" WHERE kind <> 'irc'");
	g_assert_cmpstr(n, ==, "publicshelf false");
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	ADD_DB("/web/books/sources-switched-on", test_switched_on, NULL);
	ADD_DB("/web/books/sources-library-genesis", test_library_genesis, NULL);
	ADD_DB("/web/books/sources-newer", test_newer, NULL);
	ADD_DB("/web/books/sources-from-file", test_from_file, NULL);
	ADD_DB("/web/books/sources-key", test_key, NULL);
	ADD_DB("/web/books/sources-limits", test_limits, NULL);
	ADD_DB("/web/books/sources-notice", test_notice, NULL);
	ADD_DB("/web/books/sources-stale-forms", test_stale_forms, NULL);
	ADD_DB("/web/books/sources-unreadable", test_unreadable, NULL);
	ADD_DB("/web/books/sources-markup", test_markup, NULL);
	ADD_DB("/web/books/sources-fetching-count", test_fetching_count, NULL);
	ADD_DB("/web/books/sources-forms-need-a-token", test_forms_need_a_token, NULL);
	ADD_DB("/web/books/sources-viewer", test_viewer, NULL);
	return g_test_run();
}
