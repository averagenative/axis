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
 * limits; the source removed; and Project Gutenberg and Standard Ebooks from the
 * page alone, with the contact address that the first asks for.  And of the IRC source (web-shell: An IRC
 * network; books: Results as they arrive): its card, its forms, its notices and
 * its part of a book's manual search, with no connection to anything.
 */

#include <glib.h>
#include <libsoup/soup.h>
#include <string.h>

#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-sources.h"
#include "axis-test-web.h"
#include "core/axis-outbound.h"
#include "modules/books/axis-books-irc.h"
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
	/* The page that shows which addresses answer, which learns nothing of where
	 * its link was followed. */
	assert_has(installed, "Which addresses answer now: see ");
	assert_has(installed, "href=\"https://open-slum.org/\"");
	assert_has(installed, "rel=\"noreferrer noopener\"");
	assert_has(installed, ">open-slum.org</a>");
	/* One that was installed before the definition had the link has it too. */
	axis_test_db_exec(fx->s.t->db, "UPDATE book_source SET definition = regexp_replace(definition,"
		" E'\\nhost-status:\\n  address:[^\\n]*\\n  says:[^\\n]*', '') WHERE kind <> 'irc'");
	{
		g_autofree gchar *has = axis_test_sources_q(&fx->s, "SELECT count(*) FROM book_source"
			" WHERE position('host-status:' in definition) > 0");
		g_autofree gchar *earlier = page_as(fx, fx->admin, PAGE);

		g_assert_cmpstr(has, ==, "0");
		assert_has(earlier, "href=\"https://open-slum.org/\"");
	}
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

/* A definition that Axis ships, installed from its card; its row. */
static gint64
install_shipped(
	Fixture     *fx,
	const gchar *definition
){
	g_autofree gchar *form = g_strconcat("definition=", definition, NULL);
	g_autofree gchar *sql = g_strdup_printf("SELECT id FROM book_source WHERE definition_id = '%s'", definition);
	g_autofree gchar *id = NULL;
	AxisTestReply reply = post_as(fx, fx->admin, PAGE "/shipped", form);

	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	id = axis_test_sources_q(&fx->s, "%s", sql);
	g_assert_nonnull(id);
	return g_ascii_strtoll(id, NULL, 10);
}

/*
 * Project Gutenberg from the page alone (spec: A contact address that is asked
 * for).  Its card says what its terms permit, that it wants a contact address,
 * which host gets it, and where it is set; it is not switched on without one,
 * however it is asked; the card says that the address goes there before the
 * switch; and when it is taken away, the card says why nothing is asked.
 * Standard Ebooks asks for none, and says nothing of one.
 */
static void
test_public_domain(Fixture *fx, gconstpointer data)
{
	static const gchar link[] = "<a href=\"/admin/settings#module-books\">Set the contact address in Settings</a>";
	g_autofree gchar *before = page_as(fx, fx->admin, PAGE);
	g_autofree gchar *offered = card_of(before, "shipped-axis-project-gutenberg");
	g_autofree gchar *offered_other = card_of(before, "shipped-axis-standard-ebooks");
	g_autofree gchar *card_id = NULL;
	g_autofree gchar *other_id = NULL;
	g_autoptr(GError) error = NULL;
	gint64 id;
	gint64 other;

	/* By name. */
	g_assert_true(strstr(before, "id=\"shipped-axis-library-genesis\"") < strstr(before, "id=\"shipped-axis-project-gutenberg\""));
	g_assert_true(strstr(before, "id=\"shipped-axis-project-gutenberg\"") < strstr(before, "id=\"shipped-axis-standard-ebooks\""));
	assert_has(offered, "Not installed");
	assert_has(offered, "In your country a book may still be under copyright: that is yours to check.");
	assert_has(offered, "Public domain");
	assert_has(offered, "Its terms permit automated clients by a stated route, which this definition takes.");
	assert_has(offered, "href=\"https://www.gutenberg.org/policy/terms_of_use.html\"");
	assert_has(offered, "www.gutenberg.org, gutenberg.pglaf.org");
	assert_has(offered, "At most 100 a day and 3 a minute");
	assert_has(offered, "At most 20 a day and 1 a minute");
	assert_has(offered, "None is set. The source asks programs for one, and Axis would send it to www.gutenberg.org alone.");
	assert_has(offered, "Installed, it is off: you then set your contact address, and switch it on.");
	assert_has(offered, link);
	assert_has(offered_other, "Not installed");
	assert_has(offered_other, "Its terms do not say whether automated clients are permitted.");
	assert_has(offered_other, "In your country a book may still be under copyright: that is yours to check.");
	assert_has(offered_other, "Installed, it is off until you switch it on.");
	assert_lacks(offered_other, "contact address");

	id = install_shipped(fx, "axis-project-gutenberg");
	other = install_shipped(fx, "axis-standard-ebooks");
	card_id = g_strdup_printf("source-%" G_GINT64_FORMAT, id);
	other_id = g_strdup_printf("source-%" G_GINT64_FORMAT, other);
	{
		g_autofree gchar *page = page_as(fx, fx->admin, PAGE);
		g_autofree gchar *card = card_of(page, card_id);
		g_autofree gchar *second = card_of(page, other_id);

		assert_has(card, "Off: Axis asks it nothing.");
		assert_has(card, "Project Gutenberg asks programs for a contact address, and none is set. Set yours in Settings: until "
			"then, Axis asks Project Gutenberg nothing.");
		assert_has(card, link);
		assert_lacks(card, "Switch Project Gutenberg on");
		assert_has(second, "Switch Standard Ebooks on, although its terms do not say whether programs such as Axis are "
			"permitted");
		assert_lacks(second, "contact address");
	}
	refused_for(fx, id, "on", "", "Project Gutenberg asks programs for a contact address, and none is set.");
	refused_for(fx, id, "on", "confirm=yes&name=Project+Gutenberg", "and none is set.");
	refused_for(fx, other, "on", "", "The terms of Standard Ebooks do not say");
	act(fx, other, "on", "confirm=yes&name=Standard+Ebooks", "on");

	g_assert_true(axis_settings_set(fx->s.settings, AXIS_BOOKS_SETTING_CONTACT, "ledgers@books.example", &error));
	g_assert_no_error(error);
	{
		g_autofree gchar *page = page_as(fx, fx->admin, PAGE);
		g_autofree gchar *card = card_of(page, card_id);
		g_autofree gchar *second = card_of(page, other_id);

		assert_has(card, "ledgers@books.example. The source asks programs for one: once it is on, Axis sends it to "
			"www.gutenberg.org with each request there, and to no other host.");
		/* Said once more where it is decided. */
		assert_has(card, "It also sends www.gutenberg.org your contact address, ledgers@books.example, with each request, "
			"because Project Gutenberg asks programs whom to contact. You can change the address in ");
		assert_has(card, "Switch Project Gutenberg on");
		assert_lacks(card, "and none is set");
		assert_lacks(card, link);
		assert_lacks(second, "ledgers@books.example");
	}
	act(fx, id, "on", "", "on");
	{
		g_autofree gchar *page = page_as(fx, fx->admin, PAGE);
		g_autofree gchar *card = card_of(page, card_id);

		assert_has(card, ">On</span>");
		assert_has(card, "ledgers@books.example. The source asks programs for one: Axis sends it to www.gutenberg.org with "
			"each request there, and to no other host.");
	}
	/* Taken away: it stays on, and the card says why it is asked nothing. */
	g_assert_true(axis_settings_set(fx->s.settings, AXIS_BOOKS_SETTING_CONTACT, "", &error));
	g_assert_no_error(error);
	{
		g_autofree gchar *page = page_as(fx, fx->admin, PAGE);
		g_autofree gchar *card = card_of(page, card_id);

		assert_has(card, "On, and not asked now");
		assert_has(card, "Project Gutenberg asks programs for a contact address, and none is set.");
		assert_has(card, link);
		assert_has(card, "Switch Project Gutenberg off");
	}
	/* What the setting says of itself names who gets the address. */
	{
		const AxisSettingInfo *setting = axis_settings_lookup(fx->s.settings, AXIS_BOOKS_SETTING_CONTACT, NULL);

		assert_has(setting->help, "Open Library");
		assert_has(setting->help, "Project Gutenberg");
		assert_has(setting->help, "The address goes nowhere else.");
	}
	g_assert_cmpuint(axis_test_plex_n_requests(fx->s.site), ==, 0);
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

/* ── IRC ────────────────────────────────────────────────────────── */

#define IRC      PAGE "/irc"
#define SETTINGS "nickname=saltmere_reader&network=irc.example.org&channel=%23shelf&search_bot=&list_bot=&searches_day=45" \
	"&files_day=45"

static gchar *
irc_card(Fixture *fx)
{
	g_autofree gchar *page = page_as(fx, fx->admin, PAGE);

	return card_of(page, "irc");
}

/* What the card's form carries of what it was drawn with, as
 * "&revision=1&saves=1". */
static gchar *
irc_revision(Fixture *fx)
{
	return axis_test_sources_q(&fx->s, "SELECT '&revision=' || s.revision || '&saves=' || i.saves FROM book_source s JOIN book_irc i"
		" ON i.source_id = s.id");
}

static void
irc_act(
	Fixture     *fx,
	const gchar *what,
	const gchar *form,
	const gchar *seen,
	const gchar *done
){
	g_autofree gchar *path = g_strconcat(IRC "/", what, NULL);
	g_autofree gchar *whole = g_strconcat(form, seen, NULL);
	g_autofree gchar *to = g_strdup_printf(PAGE "?done=%s&at=irc#irc", done);
	AxisTestReply reply = post_as(fx, fx->admin, path, whole);

	if (reply.status != 303 || g_strcmp0(axis_test_reply_header(&reply, "Location"), to) != 0)
		g_error("%s: %u to %s: %s", path, reply.status, axis_test_reply_header(&reply, "Location"), reply.body);
	axis_test_reply_clear(&reply);
}

/* IRC with its settings, and on. */
static void
irc_on(Fixture *fx)
{
	g_autofree gchar *seen = irc_revision(fx);
	g_autofree gchar *now = NULL;

	irc_act(fx, "settings", SETTINGS, seen, "irc-settings");
	now = irc_revision(fx);
	irc_act(fx, "on", "", now, "irc-on");
}

#define IRC_SQL(fx, set) axis_test_db_exec((fx)->s.t->db, "UPDATE book_source SET " set " WHERE kind = 'irc'")

/*
 * Spec (web-shell): An IRC network; (books): Without a nickname; A server that
 * is not known.  What the card says before the switch, each of its states with
 * its words, and what an administrator does there.
 */
static void
test_irc_where(Fixture *fx, gconstpointer data)
{
	static const gchar sha[] = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
	g_autofree gchar *before = irc_card(fx);
	g_autofree gchar *form = NULL;
	g_autofree gchar *revision = NULL;
	g_autoptr(GError) error = NULL;

	/* Off, without a nickname, and with what a person must know first. */
	assert_has(before, ">Off</span>");
	assert_has(before, "Axis joins a channel of an IRC network, asks its search bot for a book, and takes the file from a member"
		"&#39;s bot that has it.");
	assert_has(before, "Everyone in the channel can see the nickname and each title that Axis asks for. Others in the channel may see "
		"your internet address, or a part of it. The bot that gives a file always sees it. The files come from strangers, "
		"unencrypted.");
	assert_has(before, "The network&#39;s rules tolerate programs that do not abuse it");
	assert_has(before, "with 1, it makes none.");
	assert_has(before, "have banned programs that searched too much. Whether you may use the channel, and what you may take from "
		"it, is yours to answer for. ");
	assert_has(before, ">The network&#39;s rules</a>");
	assert_has(before, "Choose a nickname first.");
	assert_has(before, AXIS_BOOKS_IRC_NETWORK);
	assert_has(before, AXIS_BOOKS_IRC_CHANNEL);
	assert_has(before, "Not read yet");
	assert_has(before, "0 of 45 searches and 0 of 45 files today");
	assert_has(before, "not your real name. Axis keeps it: the operators dislike names that a program makes up.");
	assert_has(before, "Leave it empty unless this row says that a nickname offered a list.");
	assert_lacks(before, "Switch IRC on");
	assert_lacks(before, "Try the connection");
	refused(fx, IRC "/on", "", 400, "Choose a nickname first.");
	refused(fx, IRC "/try", "", 400, "IRC is switched off. Switch it on first.");

	/* What is wrong is said, and what was typed stays. */
	revision = irc_revision(fx);
	form = g_strconcat("nickname=salt mere&network=irc.example.org&channel=%23shelf&search_bot=&list_bot=&searches_day=45"
		"&files_day=45", revision, NULL);
	refused(fx, IRC "/settings", form, 400, "A nickname has 3 to 24 letters");
	refused(fx, IRC "/settings", form, 400, "value=\"salt mere\"");
	refused(fx, IRC "/settings", SETTINGS "&revision=99", 400, "IRC was changed since you opened this page");
	/* Switched on for what the card showed, and no other. */
	irc_act(fx, "settings", "nickname=saltmere_reader&network=irc.example.net&channel=%23shelf&search_bot=&list_bot=&searches_day=45"
		"&files_day=45", revision, "irc-settings");
	refused(fx, IRC "/on", revision, 400, "IRC was changed since you opened this page: it has another network, channel or search bot. "
		"Look at its card again, and then switch it on.");
	{
		g_autofree gchar *n = axis_test_sources_q(&fx->s, "SELECT enabled FROM book_source WHERE kind = 'irc'");

		g_assert_cmpstr(n, ==, "f");
	}
	irc_on(fx);
	/* It is built in, and none of the sources that are installed. */
	{
		g_autofree gchar *page = page_as(fx, fx->admin, PAGE);
		g_autofree gchar *id = axis_test_sources_q(&fx->s, "SELECT 'source-' || id FROM book_source WHERE kind = 'irc'");

		assert_lacks(page, id);
	}
	{
		g_autofree gchar *on = irc_card(fx);

		assert_has(on, ">On</span>");
		assert_has(on, "Switched on by root, 20");
		assert_has(on, "Not in the channel: nothing waits.");
		assert_has(on, "irc.example.org:6697");
		assert_has(on, "Try the connection");
		assert_has(on, "It sends no message to the channel.");
		assert_has(on, "Switch IRC off");
		/* (The rules of another network are not known here.) */
		assert_lacks(on, ">The network&#39;s rules</a>");
		assert_lacks(on, "The network&#39;s rules tolerate");
		assert_has(on, "Axis does not know the rules of this network, which may forbid programs");
		/* Nothing follows a visit that is not there. */
		assert_lacks(on, "hx-trigger");
	}

	/* In the channel. */
	g_assert_true(axis_books_irc_visit_begin(fx->s.books, &error));
	{
		g_autofree gchar *connecting = irc_card(fx);

		assert_has(connecting, "Axis is connecting to the network.");
		assert_has(connecting, "hx-get=\"/books/sources/irc/state\"");
		assert_has(connecting, "hx-trigger=\"every 5s\"");
	}
	axis_books_irc_visit_joined(fx->s.books, "saltmere_reader");
	{
		g_autofree gchar *there = page_as(fx, fx->admin, IRC "/state");

		assert_has(there, "In the channel since 20");
		assert_has(there, ", as saltmere_reader. 0 requests are in hand.");
	}
	g_assert_true(axis_books_irc_visit_end(fx->s.books, &error));
	g_assert_no_error(error);

	/* Why it is not. */
	IRC_SQL(fx, "rest_reason = 'refused', rest_until = 'infinity', refused_at = now(), refusal = 'Axis was removed from the "
		"channel #shelf by one of its operators: \"no scripts please\".'");
	{
		g_autofree gchar *stopped = irc_card(fx);

		assert_has(stopped, "On, and not asked now");
		assert_has(stopped, "Axis was removed from the channel #shelf by one of its operators: &quot;no scripts please&quot;. "
			"Nothing is sent until you act. Ask the channel&#39;s operators before you try again. Only Try the connection ends this "
			"stop: another network, channel or nickname does not.");
	}
	/* A card that was opened before it does not end a stop that nobody has seen
	 * on it. */
	refused(fx, IRC "/try", "stop=0", 400, "IRC has stopped since you opened this page. Axis was removed from the channel #shelf by "
		"one of its operators");
	refused(fx, IRC "/try", "", 400, "IRC has stopped since you opened this page.");
	{
		g_autofree gchar *n = axis_test_sources_q(&fx->s, "SELECT rest_reason || ' ' || (SELECT count(*) FROM job WHERE kind ="
			" 'books.irc') FROM book_source WHERE kind = 'irc'");

		g_assert_cmpstr(n, ==, "refused 0");
	}
	/* Try the connection on the card that shows it ends it, and queues one
	 * visit. */
	{
		g_autofree gchar *stopped = irc_card(fx);
		g_autofree gchar *at = axis_test_sources_q(&fx->s, "SELECT (extract(epoch FROM refused_at) * 1000000)::bigint FROM book_source"
			" WHERE kind = 'irc'");
		g_autofree gchar *field = g_strdup_printf("name=\"stop\" value=\"%s\"", at);
		g_autofree gchar *stop = g_strconcat("stop=", at, NULL);

		assert_has(stopped, field);
		irc_act(fx, "try", stop, "", "irc-try");
	}
	{
		g_autofree gchar *n = axis_test_sources_q(&fx->s, "SELECT (rest_reason IS NULL) || ' ' || (SELECT count(*) || ' ' ||"
			" min(payload::text) FROM job WHERE kind = 'books.irc') FROM book_source WHERE kind = 'irc'");
		g_autofree gchar *waits = irc_card(fx);

		g_assert_cmpstr(n, ==, "true 1 {\"try\": true}");
		assert_has(waits, "hx-get=\"/books/sources/irc/state\"");
		assert_lacks(waits, "Axis connects to the network at");
	}
	/* Within a minute of the last connection, it says when it will connect. */
	axis_test_db_exec(fx->s.t->db, "UPDATE book_irc SET connected_at = now() - interval '5 seconds'");
	irc_act(fx, "try", "", "", "irc-try-soon");
	{
		g_autofree gchar *waits = irc_card(fx);
		g_autofree gchar *page = page_as(fx, fx->admin, PAGE "?done=irc-try-soon&at=irc");
		g_autofree gchar *when = axis_test_sources_q(&fx->s, "SELECT to_char(date_trunc('second', connected_at) + interval '61 seconds',"
			" 'HH24:MI:SS') FROM (SELECT connected_at AT TIME ZONE 'UTC' AS connected_at FROM book_irc) i");
		g_autofree gchar *says = g_strdup_printf("Axis connects to the network at %s UTC. It connects once a minute at most.", when);

		assert_has(waits, says);
		assert_has(page, "Axis connects once a minute at most, and did a moment ago.");
	}
	/* So does one that waits for its minute. */
	g_assert_true(axis_books_irc_visit_begin(fx->s.books, &error));
	axis_books_irc_visit_waits(fx->s.books, G_GINT64_CONSTANT(1800000000) * G_USEC_PER_SEC);
	{
		g_autofree gchar *waits = page_as(fx, fx->admin, IRC "/state");

		assert_has(waits, "Axis connects to the network at 08:00:00 UTC.");
	}
	g_assert_true(axis_books_irc_visit_end(fx->s.books, &error));
	g_assert_no_error(error);
	axis_test_db_exec(fx->s.t->db, "DELETE FROM job");

	/* A server that is not known, and the button for the one that was seen. */
	axis_test_db_exec(fx->s.t->db, "INSERT INTO book_irc_certificate (source_id, sha256, address, subject, ends_at) SELECT source_id,"
		" repeat('a', 64), '192.0.2.7', 'CN=irc.example.org<b>', '2021-01-01 00:00 UTC' FROM book_irc");
	IRC_SQL(fx, "rest_reason = 'certificate', rest_until = 'infinity', refused_at = now(), refusal = 'The server at 192.0.2.7 has "
		"a certificate that Axis does not know. Nothing was sent.'");
	{
		g_autofree gchar *unknown = irc_card(fx);

		assert_has(unknown, "The server at 192.0.2.7 has a certificate that Axis does not know. Nothing was sent.");
		assert_has(unknown, "CN=irc.example.org&lt;b&gt;");
		assert_has(unknown, "Ended on 2021-01-01 00:00 UTC");
		assert_has(unknown, sha);
		assert_has(unknown, "Axis cannot tell whether this one is genuine: somebody between Axis and the network could be answering "
			"in its place.");
		assert_has(unknown, "Trust this server");
	}
	refused(fx, IRC "/trust", "sha256=bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb", 400,
		"That is not the server that Axis asks about now.");
	{
		g_autofree gchar *that = g_strconcat("sha256=", sha, NULL);

		irc_act(fx, "trust", that, "", "irc-trusted");
	}
	{
		g_autofree gchar *trusted = irc_card(fx);
		g_autofree gchar *id = axis_test_sources_q(&fx->s, "SELECT 'certificate=' || id FROM book_irc_certificate");

		assert_has(trusted, "192.0.2.7, CN=irc.example.org&lt;b&gt;, trusted by root on 20");
		assert_has(trusted, "Axis asks you again when it meets this server.");
		assert_lacks(trusted, "Trust this server");
		assert_lacks(trusted, "On, and not asked now");
		irc_act(fx, "untrust", id, "", "irc-untrusted");
		refused(fx, IRC "/untrust", id, 400, "That server is not trusted any more.");
	}

	/* Not reached, silent, stopped by a person, the interface down. */
	IRC_SQL(fx, "rest_reason = 'no_answer', rest_until = now() + interval '10 minutes', refusal = 'The network does not answer: it "
		"timed out.'");
	axis_test_db_exec(fx->s.t->db, "UPDATE book_irc SET failures = 4, failing_since = now() - interval '20 minutes'");
	{
		g_autofree gchar *down = irc_card(fx);

		assert_has(down, "Not reached since 20");
		assert_has(down, ": the network does not answer: it timed out. Axis tries again at 20");
	}
	/* Reached since, and then stopped by a person: that is no network that does
	 * not answer. */
	axis_test_db_exec(fx->s.t->db, "UPDATE book_irc SET joined_at = now() - interval '5 minutes'");
	IRC_SQL(fx, "rest_reason = 'stopped', rest_until = now() + interval '1 hour', refusal = 'A person stopped the visit to the channel on "
		"the Jobs page.'");
	{
		g_autofree gchar *stopped = irc_card(fx);

		assert_lacks(stopped, "Not reached since");
		assert_has(stopped, "A person stopped the visit to the channel on the Jobs page. Axis asks nothing until 20");
	}
	axis_test_db_exec(fx->s.t->db, "UPDATE book_irc SET failures = 0, failing_since = NULL");
	IRC_SQL(fx, "refusal = 'The search bot did not answer the last three searches.', rest_until = now() + interval '1 day'");
	{
		g_autofree gchar *silent = irc_card(fx);

		assert_has(silent, "The search bot did not answer the last three searches. Axis asks nothing until 20");
	}
	IRC_SQL(fx, "rest_reason = NULL, rest_until = NULL, refusal = NULL");
	/* What waits, and for what. */
	axis_test_db_exec(fx->s.t->db, "INSERT INTO book_irc_search (source_id, revision, question, question_key, person, for_grab)"
		" SELECT id, revision, 'Lantern Sample', k, k = 'lanternone', true FROM book_source, unnest(ARRAY['lanternone', 'lanterntwo'])"
		" k WHERE kind = 'irc'");
	{
		g_autofree gchar *waits = irc_card(fx);

		assert_has(waits, "Not in the channel. 2 searches and 0 files wait for the next visit.");
	}
	axis_test_db_exec(fx->s.t->db, "INSERT INTO book_source_use (source_id, kind) SELECT id, 'search' FROM book_source,"
		" generate_series(1, 22) WHERE kind = 'irc'");
	{
		g_autofree gchar *waits = irc_card(fx);

		assert_has(waits, "Not in the channel. 2 searches and 0 files wait. Half of the day&#39;s searches are used, and the others are "
			"for people: 1 search that Axis makes by itself waits until 00:00 UTC.");
	}
	axis_test_db_exec(fx->s.t->db, "INSERT INTO book_source_use (source_id, kind) SELECT id, 'search' FROM book_source,"
		" generate_series(1, 23) WHERE kind = 'irc'");
	{
		g_autofree gchar *waits = irc_card(fx);

		assert_has(waits, "2 searches and 0 files wait. The searches of today are used up, and go on from 00:00 UTC.");
	}
	axis_test_db_exec(fx->s.t->db, "DELETE FROM book_source_use");
	IRC_SQL(fx, "searches_day = 1");
	{
		g_autofree gchar *waits = irc_card(fx);

		assert_has(waits, "2 searches and 0 files wait. Axis makes no search by itself with 1 search a day, since half of them are for "
			"people: 1 search of its own waits until you set more.");
	}
	IRC_SQL(fx, "searches_day = NULL");
	axis_test_db_exec(fx->s.t->db, "DELETE FROM book_irc_search");
	{
		AxisOutboundTarget target;
		g_autofree gchar *problem = NULL;
		g_autofree gchar *down = NULL;

		g_assert_true(axis_outbound_target_parse("axisnone0", &target, &problem));
		axis_test_log_allow(G_LOG_LEVEL_WARNING, "outbound connections: *");
		axis_outbound_configure(&target, AXIS_OUTBOUND_SCOPE_INTERNET);
		down = irc_card(fx);
		axis_outbound_configure(NULL, AXIS_OUTBOUND_SCOPE_INTERNET);
		assert_has(down, "The outbound interface axisnone0 does not exist. Nothing is sent.");
	}

	/* What strangers said is text; a nickname that offered a list; the last
	 * list. */
	axis_test_db_exec(fx->s.t->db, "UPDATE book_irc SET topic = 'Be <b>patient</b>', joined_at = now(), said = 'No <i>scripts</i>',"
		" said_by = 'search', said_at = now(), offered_by = 'LanternServ', offered_at = now()");
	axis_test_db_exec(fx->s.t->db, "INSERT INTO book_irc_search (source_id, revision, question, question_key, person, state, tries,"
		" ended_at, list, n_lines, n_kept) SELECT id, revision, 'Saltmere Example', 'saltmereexample', true, 'listed', 1, now(),"
		" 'x', 120, 97 FROM book_source WHERE kind = 'irc'");
	/* What a bot offered that Axis refuses is on the card (spec: A passive
	 * offer); what Axis gave up itself is not. */
	axis_test_db_exec(fx->s.t->db, "WITH f AS (INSERT INTO book_source_fetch (source_id, source_name, revision, release_name,"
		" file_key, max_bytes, state, fault, message, finished_at) SELECT id, name, revision, 'Ann Example - The Saltmere Ledger',"
		" 'id:' || repeat('b', 64), 1000000, 'failed', 'source', 'No bot is left to ask.', now() FROM book_source WHERE kind = 'irc'"
		" RETURNING id, source_id, file_key) INSERT INTO book_irc_request (source_id,"
		" fetch_id, file_key, bot, line, state, ended_at, outcome, message) SELECT source_id, id, file_key, 'bot' || o.n, '!bot a.epub',"
		" 'ended', now() + o.n * interval '1 second', o.outcome, o.message FROM f, (VALUES (1, 'bad_offer', 'ShelfBot offered <b>it</b>'),"
		" (2, 'stopped', 'The file was not wanted any more.')) o(n, outcome, message)");
	{
		g_autofree gchar *said = irc_card(fx);

		assert_has(said, "Be &lt;b&gt;patient&lt;/b&gt; (read on 20");
		assert_has(said, "search: &quot;No &lt;i&gt;scripts&lt;/i&gt;&quot; (20");
		assert_has(said, "LanternServ offered a list for the last question, and Axis did not take it. If it is the channel&#39;s second "
			"list bot, enter it as List bot.");
		assert_has(said, "120 lines, 97 kept (20");
		assert_has(said, "The last file that a bot did not give");
		assert_has(said, "ShelfBot offered &lt;b&gt;it&lt;/b&gt; (20");
		assert_lacks(said, "was not wanted any more");
		assert_has(said, "Not in the channel: nothing waits. Last there on 20");
	}
	irc_act(fx, "off", "", "", "irc-off");
	{
		g_autofree gchar *off = irc_card(fx);

		assert_has(off, "Off: Axis holds no connection and asks nothing.");
		assert_has(off, "Switch IRC on");
	}
}

/* Two administrators with the same card: what the second saves is not for what
 * the first has made of it, whichever setting that was.  They are told so, and
 * see what is set now. */
static void
test_irc_two(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *seen = NULL;
	g_autofree gchar *now = NULL;

	irc_on(fx);
	seen = irc_revision(fx);
	irc_act(fx, "settings", "nickname=other_reader&network=irc.example.org&channel=%23shelf&search_bot=&list_bot=ListServ&searches_day=5"
		"&files_day=5", seen, "irc-settings");
	{
		g_autofree gchar *form = g_strconcat(SETTINGS, seen, NULL);

		refused(fx, IRC "/settings", form, 400, "IRC was changed since you opened this page: somebody saved its settings. Look at what "
			"they are now, and then try again.");
		refused(fx, IRC "/settings", form, 400, "value=\"other_reader\"");
		refused(fx, IRC "/settings", form, 400, "value=\"ListServ\"");
	}
	refused(fx, IRC "/on", seen, 400, "somebody saved its settings. Look at what they are now, and then switch it on.");
	/* A form that does not say what it was drawn with saves nothing. */
	{
		g_autofree gchar *n = axis_test_sources_q(&fx->s, "SELECT revision FROM book_source WHERE kind = 'irc'");
		g_autofree gchar *form = g_strconcat(SETTINGS "&revision=", n, NULL);

		refused(fx, IRC "/settings", form, 400, "somebody saved its settings.");
	}
	now = axis_test_sources_q(&fx->s, "SELECT nickname || ' ' || list_bot || ' ' || searches_day || ' ' || fetches_day FROM book_irc"
		" JOIN book_source s ON s.id = source_id");
	g_assert_cmpstr(now, ==, "other_reader ListServ 5 5");
}

/* Its forms are an administrator's, and each needs its token. */
static void
test_irc_forms(Fixture *fx, gconstpointer data)
{
	static const gchar *const posts[] = { "settings", "on", "off", "try", "trust", "untrust" };
	g_autofree gchar *n = NULL;
	AxisTestReply reply;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(posts); i++) {
		g_autofree gchar *path = g_strconcat(IRC "/", posts[i], NULL);

		reply = post_as(fx, fx->viewer, path, SETTINGS "&revision=1");
		g_assert_cmpuint(reply.status, ==, 403);
		axis_test_reply_clear(&reply);
		reply = axis_test_web_request(fx->session, fx->port, "POST", path, fx->admin, NULL, SETTINGS "&revision=1");
		g_assert_cmpuint(reply.status, ==, 403);
		axis_test_reply_clear(&reply);
	}
	reply = axis_test_web_request(fx->session, fx->port, "GET", IRC "/state", fx->viewer, NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	n = axis_test_sources_q(&fx->s, "SELECT s.enabled || ' ' || (i.nickname IS NULL) FROM book_source s JOIN book_irc i ON"
		" i.source_id = s.id");
	g_assert_cmpstr(n, ==, "false true");
}

static void
assert_attention(
	Fixture     *fx,
	const gchar *words
){
	g_autofree gchar *page = NULL;

	axis_test_web_read_attention(fx->web);
	page = page_as(fx, fx->admin, "/attention");
	if (words == NULL) {
		assert_lacks(page, "/books/sources#irc");
		return;
	}
	assert_has(page, words);
	assert_has(page, "href=\"/books/sources#irc\"");
}

/* Spec (books): It stays down; Removed from the channel; A server that is not
 * known: each a notice that links to the card, while it lasts. */
static void
test_irc_notice(Fixture *fx, gconstpointer data)
{
	irc_on(fx);
	assert_attention(fx, NULL);
	/* Not reached for an hour: while something waits. */
	IRC_SQL(fx, "rest_reason = 'no_answer', rest_until = now() + interval '20 minutes', refusal = 'The network does not answer.',"
		" refused_at = now()");
	axis_test_db_exec(fx->s.t->db, "UPDATE book_irc SET failures = 6, failing_since = now() - interval '61 minutes'");
	assert_attention(fx, NULL);
	axis_test_db_exec(fx->s.t->db, "WITH t AS (INSERT INTO meta_title (kind, title, provider, provider_id) SELECT 'book', 'Lantern ' ||"
		" n, 'openlibrary', 'OL' || n || 'W' FROM generate_series(1, 3) n RETURNING id), b AS (INSERT INTO book (title_id, profile_id)"
		" SELECT t.id, (SELECT min(id) FROM book_profile) FROM t RETURNING id) INSERT INTO book_irc_search (source_id, revision, book_id,"
		" question, question_key, person, for_grab) SELECT s.id, s.revision, b.id, 'Lantern Sample', 'lanternsample', false, true"
		" FROM b, book_source s WHERE s.kind = 'irc'");
	assert_attention(fx, "<bdi>IRC</bdi><span> cannot be reached since 20");
	assert_attention(fx, ": the network does not answer. 3 books wait for it.");
	axis_test_db_exec(fx->s.t->db, "UPDATE book_irc SET failing_since = now() - interval '59 minutes'");
	assert_attention(fx, NULL);
	/* It was reached since. */
	axis_test_db_exec(fx->s.t->db, "UPDATE book_irc SET failing_since = now() - interval '61 minutes', joined_at = now() - interval"
		" '10 minutes'");
	assert_attention(fx, NULL);
	/* A stop until a person acts, whether anything waits or not. */
	axis_test_db_exec(fx->s.t->db, "DELETE FROM book_irc_search");
	IRC_SQL(fx, "rest_reason = 'refused', rest_until = 'infinity', refusal = 'Axis was taken out of the channel #shelf.'");
	assert_attention(fx, "<bdi>IRC</bdi><span> has stopped: Axis was taken out of the channel #shelf. Nothing is sent until you act.");
	IRC_SQL(fx, "rest_reason = 'certificate', refusal = 'The server at 192.0.2.7 has a certificate that Axis does not know.'");
	assert_attention(fx, "<bdi>IRC</bdi><span> has stopped: a server of the network has a certificate that Axis does not know. Nothing "
		"is sent until you act.");
	/* A silent day and a day's number that is used up are on the card alone. */
	IRC_SQL(fx, "rest_reason = 'no_answer', rest_until = now() + interval '1 day', refusal = 'The search bot did not answer.'");
	assert_attention(fx, NULL);
	IRC_SQL(fx, "rest_reason = 'refused', rest_until = 'infinity', enabled = false");
	assert_attention(fx, NULL);
}

/*
 * The adversarial check, section 12 (a live search): the books provider
 * lists two works of one title by one author.  On the manual search the
 * release of that title is not ruled out by a fixed rule: it has Grab this
 * one, not Grab it by force, and its row says why no search takes it; the
 * confirmation says that Axis cannot tell which of the two works it is and
 * names the other.
 */
static void
test_two_works_grab_this_one(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition(fx->s.host, 20, NULL);
	g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub", 40000, NULL);
	gint64 book = axis_test_sources_book(&fx->s);
	g_autofree gchar *path = g_strdup_printf("/books/%" G_GINT64_FORMAT "/manual?level=book", book);
	g_autofree gchar *other = g_strdup_printf("WITH t AS (INSERT INTO meta_title (kind, title, provider, provider_id,"
		" year, fetched_at, detail_fetched_at) VALUES ('book', 'The Saltmere Ledger', 'openlibrary', 'OL9000099W', 1999,"
		" now(), now()) RETURNING id) INSERT INTO meta_book_credit (title_id, position, author_id, role) SELECT t.id, 0,"
		" c.author_id, 'author' FROM t, meta_book_credit c WHERE c.title_id = (SELECT title_id FROM book WHERE id = %"
		G_GINT64_FORMAT ") AND c.role = 'author' AND c.position = 0", book);
	g_autofree gchar *page = NULL;
	g_autofree gchar *results = NULL;
	g_autofree gchar *candidate = NULL;
	g_autofree gchar *confirm_path = NULL;
	g_autofree gchar *confirm = NULL;

	(void)axis_test_sources_install(&fx->s, text, TRUE);
	axis_test_sources_lists(&fx->s, result);
	axis_test_db_exec(fx->s.t->db, other);
	g_assert_cmpstr(axis_test_sources_search(&fx->s, book, "list").outcome, ==, "listed");
	page = page_as(fx, fx->admin, path);
	results = card_of(page, "manual-results");
	assert_has(results, "Axis cannot tell which of two works of this title by Ann Example it is: this book, or The "
		"Saltmere Ledger by Ann Example, another work that the books provider lists by the same title and author.");
	assert_has(results, ">Grab this one</button>");
	assert_lacks(results, "Grab it by force");
	assert_lacks(results, "Ruled out by a fixed rule");
	candidate = axis_test_sources_q(&fx->s, "SELECT max(id) FROM book_candidate");
	confirm_path = g_strdup_printf("/books/%" G_GINT64_FORMAT "/manual/grab?candidate=%s&level=book", book, candidate);
	confirm = page_as(fx, fx->admin, confirm_path);
	assert_has(confirm, "Grab this release by hand?");
	assert_has(confirm, "Axis cannot tell which of two works of this title by Ann Example it is: this book, or The "
		"Saltmere Ledger by Ann Example");
	assert_has(confirm, "Grab this one by hand");
}

/*
 * Spec (books): Results as they arrive.  The others' releases at once; IRC's
 * part, which asks for itself while a list is awaited, with each of its
 * sentences; and the list with IRC's releases when it came.
 */
static void
test_irc_results_arrive(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition(fx->s.host, 20, NULL);
	g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub", 40000, NULL);
	gint64 book = axis_test_sources_book(&fx->s);
	g_autofree gchar *path = g_strdup_printf("/books/%" G_GINT64_FORMAT "/manual?level=book", book);
	g_autofree gchar *part = g_strdup_printf("/books/%" G_GINT64_FORMAT "/irc", book);
	g_autofree gchar *follows = NULL;
	g_autofree gchar *first = NULL;
	g_autofree gchar *seen = NULL;

	(void)axis_test_sources_install(&fx->s, text, TRUE);
	axis_test_sources_lists(&fx->s, result);
	/* While IRC is off, the page is as it is without it. */
	g_assert_cmpstr(axis_test_sources_search(&fx->s, book, "list").outcome, ==, "listed");
	{
		g_autofree gchar *without = page_as(fx, fx->admin, path);

		assert_lacks(without, "irc-part");
		assert_has(without, "[publicshelf ");
	}
	irc_on(fx);
	g_assert_cmpstr(axis_test_sources_search(&fx->s, book, "list").outcome, ==, "listed");
	seen = axis_test_sources_q(&fx->s, "SELECT max(id) FROM book_search");
	follows = g_strdup_printf("hx-get=\"%s?seen=%s\"", part, seen);
	first = page_as(fx, fx->admin, path);
	/* The shelf's release is there, and IRC's part above the list waits. */
	assert_has(first, "[publicshelf ");
	assert_has(first, "IRC: waiting for its turn. Axis writes in the channel once a minute at most.");
	assert_has(first, follows);
	assert_has(first, "hx-trigger=\"every 5s\"");
	g_assert_true(strstr(first, "id=\"irc-part\"") < strstr(first, "id=\"manual-results\""));
	/* Everyone who may see the page sees it; and how it is sorted stays. */
	{
		g_autofree gchar *sorted = g_strdup_printf("%s?seen=%s&sort=size&dir=asc", part, seen);
		g_autofree gchar *viewed = page_as(fx, fx->viewer, sorted);

		assert_has(viewed, "IRC: waiting for its turn.");
		assert_has(viewed, "sort=size&amp;dir=asc");
	}
	axis_test_db_exec(fx->s.t->db, "UPDATE book_irc_search SET state = 'asked', asked_at = now(), tries = 1");
	{
		g_autofree gchar *asked = page_as(fx, fx->admin, part);

		assert_has(asked, "IRC: asked at 20");
		assert_has(asked, "Its files join this list when the answer comes; you can also reload the page.");
		assert_has(asked, "hx-trigger=\"every 5s\"");
	}
	/* The list has come, and the search with it has not run: it goes on asking. */
	axis_test_db_exec(fx->s.t->db, "UPDATE book_irc_search SET state = 'listed', ended_at = now(), n_lines = 3, n_kept = 2, list ="
		" '!ShelfBot Ann Example - The Saltmere Ledger (Retail).epub  ::INFO:: 1.3MB' || chr(10) ||"
		" '!LanternServ Ann Example - The Saltmere Ledger (Retail).epub' || chr(10)");
	{
		g_autofree gchar *with = g_strdup_printf("%s?seen=%s", part, seen);
		g_autofree gchar *came = page_as(fx, fx->admin, with);

		assert_has(came, "IRC: 2 files, from the answer of 20");
		assert_has(came, "hx-trigger=\"every 5s\"");
		assert_lacks(came, "Ask the channel again");
	}
	/* It has run: the list is drawn anew, once, and nothing asks any more. */
	axis_test_db_exec(fx->s.t->db, "UPDATE book_irc_search SET for_list = false");
	g_assert_cmpstr(axis_test_sources_search(&fx->s, book, "list").outcome, ==, "listed");
	{
		g_autofree gchar *with = g_strdup_printf("%s?seen=%s&sort=size", part, seen);
		g_autofree gchar *came = page_as(fx, fx->admin, with);
		g_autofree gchar *anew = g_strdup_printf("hx-get=\"/books/%" G_GINT64_FORMAT "/manual?level=book&amp;sort=size&amp;part=results\"",
			book);
		g_autofree gchar *list = NULL;
		g_autofree gchar *whole = NULL;

		assert_has(came, anew);
		assert_has(came, "hx-target=\"#manual-results\"");
		assert_has(came, "hx-trigger=\"load\"");
		assert_lacks(came, "every 5s");
		list = g_strdup_printf("%s&part=results", path);
		whole = page_as(fx, fx->admin, list);
		assert_has(whole, "The Saltmere Ledger (Retail) (epub) [irc ");
		assert_has(whole, "IRC, 2 bots");
		assert_has(whole, "[publicshelf ");
	}
	{
		/* The page itself knows that search, and draws nothing twice. */
		g_autofree gchar *now = page_as(fx, fx->admin, path);

		assert_has(now, "IRC: 2 files, from the answer of 20");
		assert_lacks(now, "part=results");
		assert_lacks(now, "Ask the channel again");
	}

	/* A day later a person may ask again, and only an administrator. */
	axis_test_db_exec(fx->s.t->db, "UPDATE book_irc_search SET ended_at = ended_at - interval '25 hours', created_at = created_at -"
		" interval '25 hours'");
	{
		g_autofree gchar *mine = page_as(fx, fx->admin, path);
		g_autofree gchar *theirs = page_as(fx, fx->viewer, path);
		g_autofree gchar *n = NULL;
		g_autofree gchar *to = g_strdup_printf("%s&at=irc-part#irc-part", path);
		AxisTestReply reply = post_as(fx, fx->viewer, part, "");

		g_assert_cmpuint(reply.status, ==, 403);
		axis_test_reply_clear(&reply);
		assert_has(mine, "Ask the channel again");
		assert_lacks(theirs, "Ask the channel again");
		reply = post_as(fx, fx->admin, part, "");
		g_assert_cmpuint(reply.status, ==, 303);
		g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, to);
		axis_test_reply_clear(&reply);
		n = axis_test_sources_q(&fx->s, "SELECT string_agg(state, ' ' ORDER BY id) FROM book_irc_search");
		g_assert_cmpstr(n, ==, "listed waiting");
	}
	axis_test_db_exec(fx->s.t->db, "DELETE FROM book_irc_search");
	/* The bot found nothing. */
	axis_test_db_exec(fx->s.t->db, "INSERT INTO book_irc_search (source_id, revision, book_id, question, question_key, person, state,"
		" tries, ended_at) SELECT s.id, s.revision, b.id, 'The Saltmere Ledger Example', 'thesaltmereledgerexample', true, 'nothing', 1,"
		" now() FROM book_source s, book b WHERE s.kind = 'irc'");
	{
		g_autofree gchar *nothing = page_as(fx, fx->admin, path);

		assert_has(nothing, "IRC: the search bot found nothing on 20");
	}
	/* It sent a list, of which Axis can use no line: that is not nothing. */
	axis_test_db_exec(fx->s.t->db, "UPDATE book_irc_search SET state = 'listed', n_lines = 4, n_kept = 0");
	{
		g_autofree gchar *unusable = page_as(fx, fx->admin, path);

		assert_has(unusable, "IRC: the search bot sent a list on 20");
		assert_has(unusable, ", and it has no file that Axis can use.");
		assert_lacks(unusable, "found nothing");
	}
	axis_test_db_exec(fx->s.t->db, "DELETE FROM book_irc_search");
	/* And why it is not asked. */
	IRC_SQL(fx, "searches_day = 1");
	axis_test_db_exec(fx->s.t->db, "INSERT INTO book_source_use (source_id, kind) SELECT id, 'search' FROM book_source WHERE kind ="
		" 'irc'");
	{
		g_autofree gchar *used = page_as(fx, fx->admin, path);

		assert_has(used, "IRC: not asked. The one search of today is used up. The next is possible from 00:00 UTC.");
	}
	IRC_SQL(fx, "rest_reason = 'no_answer', rest_until = now() + interval '1 day', refusal = 'The search bot did not answer the last "
		"three searches.'");
	{
		g_autofree gchar *silent = page_as(fx, fx->admin, path);

		assert_has(silent, "IRC: not asked. The search bot did not answer the last three searches. See Book sources.");
		assert_lacks(silent, "every 5s");
	}
}

/* A search that waits for a person, for a silent day to end or for the next
 * day is not waiting for its turn: the page says why the channel is not asked,
 * and asks no more itself. */
static void
test_irc_part_waits(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *sql;
		const gchar *says;	/* nullable: it waits for its turn */
	} cases[] = {
		{ "SELECT 1", NULL },
		{ "UPDATE book_source SET rest_reason = 'certificate', rest_until = 'infinity', refusal = 'The server at 192.0.2.7 has a "
		  "certificate that Axis does not know. Nothing was sent.' WHERE kind = 'irc'", "IRC: not asked. The server at 192.0.2.7 has a "
		  "certificate that Axis does not know. Nothing was sent. See Book sources." },
		{ "UPDATE book_source SET rest_reason = 'no_answer', rest_until = now() + interval '1 day', refusal = 'The search bot did not "
		  "answer the last three searches.' WHERE kind = 'irc'", "IRC: not asked. The search bot did not answer the last three searches. "
		  "See Book sources." },
		/* A rest that is over soon is waited for. */
		{ "UPDATE book_source SET rest_until = now() + interval '10 minutes' WHERE kind = 'irc'", NULL },
		{ "UPDATE book_source SET rest_reason = NULL, rest_until = NULL, refusal = NULL WHERE kind = 'irc'; INSERT INTO book_source_use"
		  " (source_id, kind) SELECT id, 'search' FROM book_source, generate_series(1, 45) WHERE kind = 'irc'",
		  "IRC: not asked. The 45 searches of today are used up. The next is possible from 00:00 UTC." }
	};
	gint64 book = axis_test_sources_book(&fx->s);
	g_autofree gchar *part = g_strdup_printf("/books/%" G_GINT64_FORMAT "/irc", book);
	g_autoptr(GError) error = NULL;
	guint i;

	irc_on(fx);
	g_assert_cmpstr(axis_test_sources_search(&fx->s, book, "list").outcome, ==, "listed");
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *state = NULL;
		g_autofree gchar *says = NULL;

		axis_test_db_exec(fx->s.t->db, "DELETE FROM job WHERE kind = 'books.irc'");
		axis_test_db_exec(fx->s.t->db, cases[i].sql);
		g_assert_true(axis_books_irc_look(fx->s.books, &error));
		g_assert_no_error(error);
		state = axis_test_sources_q(&fx->s, "SELECT state FROM book_irc_search");
		g_assert_cmpstr(state, ==, "waiting");
		says = page_as(fx, fx->admin, part);
		assert_has(says, cases[i].says != NULL ? cases[i].says : "IRC: waiting for its turn.");
		if (cases[i].says != NULL)
			assert_lacks(says, "every 5s");
		else
			assert_has(says, "every 5s");
	}
	/* The same with an older answer that is kept, whose files are listed. */
	axis_test_db_exec(fx->s.t->db, "INSERT INTO book_irc_search (source_id, revision, book_id, question, question_key, person, state,"
		" tries, ended_at, list, n_lines, n_kept) SELECT source_id, revision, NULL, question, question_key, true, 'listed', 1, now() -"
		" interval '2 days', 'x', 2, 2 FROM book_irc_search");
	{
		g_autofree gchar *says = page_as(fx, fx->admin, part);

		assert_has(says, "IRC: 2 files, from the answer of 20");
		assert_has(says, " It is not asked again. The 45 searches of today are used up.");
		assert_lacks(says, "every 5s");
	}
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	ADD_DB("/web/books/sources-switched-on", test_switched_on, NULL);
	ADD_DB("/web/books/sources-library-genesis", test_library_genesis, NULL);
	ADD_DB("/web/books/sources-public-domain", test_public_domain, NULL);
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
	ADD_DB("/web/books/irc-where", test_irc_where, NULL);
	ADD_DB("/web/books/irc-two-administrators", test_irc_two, NULL);
	ADD_DB("/web/books/irc-forms", test_irc_forms, NULL);
	ADD_DB("/web/books/irc-notice", test_irc_notice, NULL);
	ADD_DB("/web/books/irc-results-arrive", test_irc_results_arrive, NULL);
	ADD_DB("/web/books/two-works-grab-this-one", test_two_works_grab_this_one, NULL);
	ADD_DB("/web/books/irc-results-wait", test_irc_part_waits, NULL);
	return g_test_run();
}
