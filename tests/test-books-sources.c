/*
 * test-books-sources.c - the direct sources of Books: reading a definition,
 * the switch, the limits, a rest, and a book's search through one
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (books): Another host; The daily limit; A challenge (its
 * notice comes with the Book sources page); A parked host (the same).  And
 * of the requirements around them: a source is off until it is switched on,
 * one whose host is a setting not before it is set, one whose terms do not
 * permit automated clients only when it is named; the order of the kinds of
 * source; a key and a quota; a file fetched by the MD5 another source
 * listed.  "Public Shelf" is made up, and its server is a stand-in on
 * loopback (tests/axis-test-sources.h).
 */

#include <glib.h>
#include <string.h>

#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-jobs.h"
#include "axis-test-sources.h"
#include "core/axis-http.h"
#include "core/axis-outbound.h"
#include "indexer/def/axis-def-source.h"
#include "modules/books/axis-books-source-private.h"

#define KEY "made-up-member-key-41"

typedef AxisTestSources Fixture;

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	axis_test_sources_setup(fx);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	axis_test_sources_teardown(fx);
}

AXIS_TEST_DB_CASES(Fixture, fx->t != NULL)

#define ADD_DB(path, func, data) AXIS_TEST_ADD_DB_CASE(path, Fixture, data, func)

static void
assert_has(
	const gchar *text,
	const gchar *words
){
	if (text == NULL || strstr(text, words) == NULL)
		g_error("\"%s\" is not in: %s", words, text != NULL ? text : "(nothing)");
}

static void
assert_lacks(
	const gchar *text,
	const gchar *words
){
	if (text != NULL && strstr(text, words) != NULL)
		g_error("\"%s\" is in: %s", words, text);
}

/* ── The definition ─────────────────────────────────────────────── */

static AxisDefSource *
load(
	const gchar  *text,
	gchar       **needs
){
	g_autofree gchar *problem = NULL;
	AxisDefSource *source = axis_def_source_load(text, strlen(text), &problem);

	g_assert_cmpstr(problem, ==, NULL);
	g_assert_nonnull(source);
	*needs = axis_def_problem(source->def);
	return source;
}

static void
test_definition(void)
{
	g_autofree gchar *text = axis_test_sources_definition("Shelf.Example.org", 20, NULL);
	g_autofree gchar *setting = axis_test_sources_definition(NULL, 20, NULL);
	g_autofree gchar *needs = NULL;
	g_autofree gchar *more = NULL;
	g_autofree gchar *problem = NULL;
	g_autoptr(AxisDefSource) source = load(text, &needs);
	g_autoptr(AxisDefSource) moved = NULL;

	g_assert_cmpstr(needs, ==, NULL);
	g_assert_cmpstr(source->def->id, ==, "publicshelf");
	g_assert_cmpstr(source->def->name, ==, "Public Shelf");
	g_assert_cmpint(source->def->version, ==, 1);
	g_assert_cmpint(source->kind, ==, AXIS_DEF_SOURCE_PUBLIC_DOMAIN);
	g_assert_cmpint(source->terms, ==, AXIS_DEF_SOURCE_PERMITTED);
	g_assert_cmpstr(source->terms_address, ==, "https://shelf.example.org/terms");
	g_assert_false(source->host_setting);
	g_assert_cmpuint(source->hosts->len, ==, 1);
	g_assert_cmpstr(g_ptr_array_index(source->hosts, 0), ==, "shelf.example.org");
	g_assert_cmpuint(source->fetches_day, ==, 20);
	g_assert_cmpuint(source->steps->len, ==, 2);
	g_assert_false(source->takes_key);
	moved = load(setting, &more);
	g_assert_cmpstr(more, ==, NULL);
	g_assert_true(moved->host_setting);
	g_assert_cmpuint(moved->hosts->len, ==, 0);
	/* An indexer's definition is not one. */
	g_assert_null(axis_def_source_load("id: a\nname: A\nlinks: [https://a.example/]\n", 41, &problem));
	assert_has(problem, "source: books");
}

/* What Axis lacks or never does, each with its reason. */
static void
test_definition_refused(void)
{
	static const struct
	{
		const gchar *from;
		const gchar *to;
		const gchar *words;
	} cases[] = {
		{ "expect: results}", "after: 0}", "rows.expect" },
		{ "    expect: link\n", "", "what every answer of a fetch step has" },
		{ "- address: link", "- address: other", "an earlier step reads" },
		{ "- address: link", "- {path: /x, host: other.example.org}", "not among its hosts" },
		{ "- path: '/file/{{ .Result.ref }}'", "- path: 'https://other.example.org/f'", "writes out an address" },
		{ "- path: /search.json", "- path: https://other.example.org/s", "not one of its site's" },
		{ "- path: /search.json\n", "- path: /search.json\n      method: post\n", "sent as a form (POST)" },
		{ "automated: permitted", "automated: maybe", "terms.automated" },
		{ "kind: public-domain", "kind: shadow", "a kind that is" },
		{ "minute: 30, day: 100", "minute: 3000, day: 100", "limits.searches.minute" },
		{ "wait: 0", "wait: -1", "limits.wait" },
		{ "means: file-unknown", "means: nothing", "answers that mean" },
		{ "version: 1", "version: 1\nlogin: {path: /in}", "the definition key login" },
		{ "    ref: {selector: id}\n", "    ref: {selector: id}\n    x: {selector: a, filters: [{name: rot13}]}\n",
		  "the filter rot13" }
	};
	g_autofree gchar *text = axis_test_sources_definition("shelf.example.org", 20, NULL);
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_auto(GStrv) parts = g_strsplit(text, cases[i].from, 2);
		g_autofree gchar *changed = NULL;
		g_autofree gchar *needs = NULL;
		g_autoptr(AxisDefSource) source = NULL;

		if (parts[1] == NULL)
			g_error("case %u: \"%s\" is not in the definition", i, cases[i].from);
		changed = g_strconcat(parts[0], cases[i].to, parts[1], NULL);
		source = load(changed, &needs);
		if (needs == NULL || strstr(needs, cases[i].words) == NULL)
			g_error("case %u: expected \"%s\", got: %s", i, cases[i].words, needs != NULL ? needs : "usable");
	}
}

static void
test_hosts(void)
{
	static const gchar *const good[][2] = {
		{ "books.example.org", "books.example.org" }, { " Books.Example.ORG ", "books.example.org" },
		{ "books.example.org:8443", "books.example.org:8443" }, { "books.example.org:443", "books.example.org" }
	};
	static const gchar *const bad[] = { "", "https://books.example.org", "books.example.org/x", "localhost", "a..b.example",
		"-a.example.org", "a.example.org:0", "a.example.org:99999", "user@books.example.org", "bo oks.example.org",
		"b\xc3\xb6oks.example.org", "books.example.org." };
	guint i;

	for (i = 0; i < G_N_ELEMENTS(good); i++) {
		g_autofree gchar *clean = axis_def_source_host_clean(good[i][0], NULL);

		g_assert_cmpstr(clean, ==, good[i][1]);
	}
	for (i = 0; i < G_N_ELEMENTS(bad); i++) {
		g_autofree gchar *problem = NULL;
		g_autofree gchar *clean = axis_def_source_host_clean(bad[i], &problem);

		if (clean != NULL)
			g_error("%s was taken as %s", bad[i], clean);
		assert_has(problem, "books.example.org");
	}
}

/* A search's request, what its answer reads as, and what is never taken for
 * "nothing found". */
static void
test_definition_search(void)
{
	static const gchar answer[] = "{\"results\": ["
		"{\"title\": \"The Saltmere Ledger\", \"author\": \"Ann Example; Bo Sample\", \"language\": \"English\","
		" \"format\": \"EPUB\", \"size\": \"1.5 MB\", \"md5\": \"0123456789ABCDEF0123456789abcdef\", \"id\": \"s 1\"},"
		"{\"title\": \"The Saltmere Ledger\", \"format\": \"cbz\", \"id\": \"s2\"},"
		"{\"title\": \"Another\", \"format\": \"pdf\", \"md5\": \"nonsense\", \"id\": \"s3\"}]}";
	g_autofree gchar *text = axis_test_sources_definition(NULL, 20, NULL);
	g_autofree gchar *needs = NULL;
	g_autofree gchar *problem = NULL;
	g_autofree gchar *name = NULL;
	g_autoptr(AxisDefSource) source = load(text, &needs);
	g_autoptr(AxisDefSourceSearch) search = NULL;
	g_autoptr(GPtrArray) results = g_ptr_array_new_with_free_func((GDestroyNotify)axis_def_source_result_free);
	AxisDefSourceResult *first;
	AxisDefSourceSite site;
	AxisDefMeaning means;

	memset(&site, 0, sizeof(site));
	site.source = source;
	g_assert_null(axis_def_source_search_new(&site, "The Saltmere Ledger", "Ann Example", NULL, &problem));
	assert_has(problem, "host is not set");
	g_clear_pointer(&problem, g_free);
	site.host = "books-mirror.example";
	search = axis_def_source_search_new(&site, "The Saltmere Ledger", "Ann Example", "9780000000026", &problem);
	g_assert_cmpstr(problem, ==, NULL);
	g_assert_cmpuint(axis_def_source_search_n_requests(search), ==, 1);
	g_assert_cmpstr(axis_def_source_search_path(search, 0), ==,
		"/search.json?title=The+Saltmere+Ledger&author=Ann+Example&isbn=9780000000026");
	g_assert_cmpint(axis_def_source_search_read(search, 0, answer, strlen(answer), results, &means, &problem), ==,
		AXIS_DEF_ANSWER_READ);
	/* In the source's words, and then in Axis's: a comic is left out. */
	g_assert_cmpuint(results->len, ==, 3);
	{
		guint i;
		guint taken = 0;

		for (i = 0; i < results->len; i++)
			taken += axis_books_source_take_result(g_ptr_array_index(results, i)) ? 1 : 0;
		g_assert_cmpuint(taken, ==, 2);
	}
	first = g_ptr_array_index(results, 0);
	g_assert_cmpstr(first->authors, ==, "Ann Example; Bo Sample");
	g_assert_cmpstr(first->language, ==, "en");
	g_assert_cmpstr(first->format, ==, "epub");
	g_assert_cmpint(first->size_bytes, >, 1000000);
	g_assert_cmpstr(first->md5, ==, "0123456789abcdef0123456789abcdef");
	g_assert_cmpstr(g_hash_table_lookup(first->fields, "ref"), ==, "s 1");
	name = axis_def_source_result_name(first, "publicshelf 01234567");
	g_assert_cmpstr(name, ==, "Ann Example - The Saltmere Ledger [en] (epub) [publicshelf 01234567]");
	/* One that states no checksum of the right form states none. */
	g_assert_cmpstr(((const AxisDefSourceResult *)g_ptr_array_index(results, 2))->title, ==, "Another");
	g_assert_null(((const AxisDefSourceResult *)g_ptr_array_index(results, 2))->md5);

	/* Nothing found, and three answers that are not that. */
	g_ptr_array_set_size(results, 0);
	g_assert_cmpint(axis_def_source_search_read(search, 0, "{\"results\": []}", 15, results, &means, &problem), ==,
		AXIS_DEF_ANSWER_READ);
	g_assert_cmpuint(results->len, ==, 0);
	g_assert_cmpint(axis_def_source_search_read(search, 0, "{\"other\": []}", 13, results, &means, &problem), ==,
		AXIS_DEF_ANSWER_DRIFT);
	g_clear_pointer(&problem, g_free);
	g_assert_cmpint(axis_def_source_search_read(search, 0, "<html>For sale</html>", 21, results, &means, &problem), ==,
		AXIS_DEF_ANSWER_DRIFT);
	g_clear_pointer(&problem, g_free);
	g_assert_cmpint(axis_def_source_search_read(search, 0, "<title>Just a moment...</title>", 31, results, &means,
		&problem), ==, AXIS_DEF_ANSWER_CHALLENGE);
}

/* The steps, and that none leaves the source's hosts but by its word. */
static void
test_definition_fetch(void)
{
	static const struct
	{
		const gchar *link;
		const gchar *host;	/* NULL: refused */
		const gchar *path;
		const gchar *elsewhere;
	} cases[] = {
		{ "/files/s1?t=1", "shelf.example.org", "/files/s1?t=1", NULL },
		{ "s1.epub", "shelf.example.org", "/file/s1.epub", NULL },
		{ "https://shelf.example.org/d/1#top", "shelf.example.org", "/d/1", NULL },
		{ "https://other.example.org/d/1", NULL, NULL, "other.example.org" },
		{ "//other.example.org/d/1", NULL, NULL, "other.example.org" },
		{ "http://shelf.example.org/d/1", NULL, NULL, NULL },
		{ "https://shelf.example.org:8443/d/1", NULL, NULL, "shelf.example.org:8443" },
		{ "https://me@shelf.example.org/d/1", NULL, NULL, NULL },
		{ "ftp://shelf.example.org/d/1", NULL, NULL, NULL },
		{ "", NULL, NULL, NULL }
	};
	g_autofree gchar *text = axis_test_sources_definition("shelf.example.org", 20, NULL);
	g_autofree gchar *needs = NULL;
	g_autoptr(AxisDefSource) source = load(text, &needs);
	g_autoptr(GHashTable) fields = g_hash_table_new(g_str_hash, g_str_equal);
	AxisDefSourceSite site;
	guint i;

	memset(&site, 0, sizeof(site));
	site.source = source;
	g_hash_table_insert(fields, (gpointer)"ref", (gpointer)"s1 ?&x=2#");
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autoptr(AxisDefSourceFetch) fetch = axis_def_source_fetch_new(&site, fields, NULL);
		g_autofree gchar *body = g_strdup_printf("{\"link\": \"%s\"}", cases[i].link);
		g_autofree gchar *problem = NULL;
		g_autofree gchar *elsewhere = NULL;
		AxisDefSourceRequest request;
		AxisDefMeaning means;

		g_assert_true(axis_def_source_fetch_next(fetch, &request, &elsewhere, &problem));
		g_assert_cmpstr(request.host, ==, "shelf.example.org");
		/* What a result says is encoded. */
		g_assert_cmpstr(request.path, ==, "/file/s1+%3F%26x%3D2%23");
		g_assert_false(request.file);
		axis_def_source_request_clear(&request);
		g_assert_cmpint(axis_def_source_fetch_read(fetch, body, strlen(body), &means, &problem), ==, AXIS_DEF_ANSWER_READ);
		if (cases[i].host == NULL) {
			if (axis_def_source_fetch_next(fetch, &request, &elsewhere, &problem))
				g_error("case %u: %s was taken", i, cases[i].link);
			g_assert_nonnull(problem);
			g_assert_cmpstr(elsewhere, ==, cases[i].elsewhere);
			continue;
		}
		g_assert_true(axis_def_source_fetch_next(fetch, &request, &elsewhere, &problem));
		g_assert_cmpstr(request.host, ==, cases[i].host);
		g_assert_cmpstr(request.path, ==, cases[i].path);
		g_assert_true(request.file);
		g_assert_false(request.bare);
		axis_def_source_request_clear(&request);
	}
}

/* ── The order of the kinds of source ───────────────────────────── */

static void
test_order(void)
{
	AxisAcquireKindOrder order;

	g_assert_true(axis_acquire_kind_order_read("any", &order));
	g_assert_cmpuint(axis_acquire_kind_order_rank(&order, AXIS_DOWNLOAD_USENET), ==, 0);
	g_assert_cmpuint(axis_acquire_kind_order_rank(&order, AXIS_DOWNLOAD_DIRECT), ==, 0);
	/* What the setting held when it named one kind. */
	g_assert_true(axis_acquire_kind_order_read("torrent", &order));
	g_assert_cmpuint(axis_acquire_kind_order_rank(&order, AXIS_DOWNLOAD_TORRENT), ==, 3);
	g_assert_cmpuint(axis_acquire_kind_order_rank(&order, AXIS_DOWNLOAD_USENET), ==, 2);
	g_assert_cmpuint(axis_acquire_kind_order_rank(&order, AXIS_DOWNLOAD_DIRECT), ==, 1);
	g_assert_true(axis_acquire_kind_order_read("usenet-direct-torrent", &order));
	g_assert_cmpuint(axis_acquire_kind_order_rank(&order, AXIS_DOWNLOAD_USENET), ==, 3);
	g_assert_cmpuint(axis_acquire_kind_order_rank(&order, AXIS_DOWNLOAD_DIRECT), ==, 2);
	g_assert_cmpuint(axis_acquire_kind_order_rank(&order, AXIS_DOWNLOAD_TORRENT), ==, 1);
	g_assert_true(axis_acquire_kind_order_read("direct", &order));
	g_assert_cmpuint(axis_acquire_kind_order_rank(&order, AXIS_DOWNLOAD_DIRECT), ==, 3);
	g_assert_false(axis_acquire_kind_order_read("direct-direct", &order));
	g_assert_false(axis_acquire_kind_order_read("youtube", &order));
	g_assert_false(axis_acquire_kind_order_read("usenet-torrent-direct-usenet", &order));
	g_assert_false(axis_acquire_kind_order_read("", &order));
	g_assert_cmpuint(order.n, ==, 0);
}

/* The setting takes the orders, and what it held before. */
static void
test_order_setting(Fixture *fx, gconstpointer data)
{
	static const gchar *const values[] = { "any", "usenet", "torrent", "usenet-direct-torrent", "torrent-direct-usenet",
		"direct", "direct-torrent-usenet" };
	g_autoptr(GError) error = NULL;
	AxisAcquireKindOrder order;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(values); i++) {
		g_assert_true(axis_settings_set(fx->settings, AXIS_BOOKS_SETTING_PROTOCOL, values[i], &error));
		g_assert_no_error(error);
		g_assert_true(axis_acquire_kind_order_read(values[i], &order));
		g_assert_cmpuint(order.n, ==, i == 0 ? 0 : 3);
	}
	g_assert_false(axis_settings_set(fx->settings, AXIS_BOOKS_SETTING_PROTOCOL, "usenet-torrent", &error));
}

/* ── The switch ─────────────────────────────────────────────────── */

static void
refused(
	Fixture        *fx,
	gint64          id,
	const gchar    *confirmed,
	AxisBooksError  code,
	const gchar    *words
){
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisBooksSourceInfo) info = NULL;

	g_assert_false(axis_books_sources_set_enabled(fx->books, id, TRUE, confirmed, "root", &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, (gint)code);
	assert_has(error->message, words);
	info = axis_test_sources_info(fx, id);
	g_assert_false(info->enabled);
}

/* Off until it is switched on: while it is, nothing about a search is other
 * than without it, and nothing is asked of it. */
static void
test_switch(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition(fx->host, 20, NULL);
	g_autofree gchar *newer = axis_test_sources_definition(fx->host, 10, NULL);
	g_autofree gchar *how = NULL;
	g_autoptr(AxisBooksSourceInfo) off = NULL;
	g_autoptr(AxisBooksSourceInfo) on = NULL;
	g_autoptr(AxisBooksSourceInfo) again = NULL;
	g_autoptr(AxisBooksSourceInfo) changed = NULL;
	gint64 book = axis_test_sources_book(fx);
	gint64 id;

	/* None installed. */
	g_assert_cmpstr(axis_test_sources_search(fx, book, "manual").outcome, ==, "no_client");
	id = axis_test_sources_install(fx, text, FALSE);
	axis_test_sources_lists(fx, "");
	off = axis_test_sources_info(fx, id);
	g_assert_false(off->enabled);
	g_assert_true(off->usable);
	g_assert_cmpstr(off->hosts, ==, fx->host);
	g_assert_cmpstr(off->terms_address, ==, "https://shelf.example.org/terms");
	g_assert_cmpstr(off->trouble, ==, NULL);
	g_assert_cmpstr(off->installed_by, ==, "root");
	g_assert_cmpuint(off->fetches_day, ==, 20);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "manual").outcome, ==, "no_client");
	g_assert_cmpuint(axis_test_plex_n_requests(fx->site), ==, 0);

	g_assert_true(axis_books_sources_set_enabled(fx->books, id, TRUE, NULL, "root", NULL));
	on = axis_test_sources_info(fx, id);
	g_assert_true(on->enabled);
	g_assert_cmpstr(on->enabled_by, ==, "root");
	g_assert_cmpint(on->enabled_us, >, 0);
	/* The next search asks it, though no indexer is set up. */
	g_assert_cmpstr(axis_test_sources_search(fx, book, "manual").outcome, ==, "nothing_found");
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/search.json"), ==, 1);
	how = axis_test_sources_q(fx, "SELECT how FROM book_search ORDER BY id DESC LIMIT 1");
	assert_has(how, "Public Shelf, a direct source: 0 releases");
	{
		g_autofree gchar *asked = axis_test_plex_transcript(fx->site);

		assert_has(asked, "title=The+Saltmere+Ledger&author=Ann+Example&isbn=" AXIS_TEST_BOOKS_EBOOK);
		/* It never says that it is a browser. */
		assert_has(asked, "Axis");
		assert_lacks(asked, "Mozilla");
	}
	/* The same text again changes nothing; another switches it off. */
	g_assert_cmpint(axis_test_sources_install(fx, text, FALSE), ==, id);
	again = axis_test_sources_info(fx, id);
	g_assert_true(again->enabled);
	g_assert_cmpint(axis_test_sources_install(fx, newer, FALSE), ==, id);
	changed = axis_test_sources_info(fx, id);
	g_assert_false(changed->enabled);
	g_assert_cmpuint(changed->fetches_day, ==, 10);
}

/* What must be there first: a host that is a setting, a key, and the name
 * of a source whose terms do not permit automated clients. */
static void
test_switch_needs(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *setting = axis_test_sources_definition(NULL, 20, "key: {label: Member's key, page: /account/,"
		" paid: true}\n");
	g_autofree gchar *plain = axis_test_sources_definition(fx->host, 20, NULL);
	g_auto(GStrv) parts = g_strsplit(plain, "automated: permitted", 2);
	g_autofree gchar *first = g_strconcat(parts[0], "automated: not-permitted", parts[1], NULL);
	g_auto(GStrv) ids = g_strsplit(first, "id: publicshelf\nname: Public Shelf", 2);
	g_autofree gchar *forbids = g_strconcat("id: closedshelf\nname: Closed Shelf", ids[1], NULL);
	g_autoptr(AxisBooksSourceInfo) set = NULL;
	g_autoptr(AxisBooksSourceInfo) emptied = NULL;
	g_autoptr(GError) error = NULL;
	gint64 id = axis_test_sources_install(fx, setting, FALSE);
	gint64 closed = axis_test_sources_install(fx, forbids, FALSE);

	refused(fx, id, NULL, AXIS_BOOKS_ERROR_INVALID, "Set the host of Public Shelf first");
	g_assert_false(axis_books_sources_set_host(fx->books, id, "https://books-mirror.example/", &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_clear_error(&error);
	g_assert_true(axis_books_sources_set_host(fx->books, id, "Books-Mirror.example", &error));
	g_assert_no_error(error);
	refused(fx, id, NULL, AXIS_BOOKS_ERROR_INVALID, "It needs a key (Member's key)");
	g_assert_false(axis_books_sources_set_key(fx->books, id, "with a space", &error));
	g_clear_error(&error);
	g_assert_true(axis_books_sources_set_key(fx->books, id, KEY, &error));
	g_assert_true(axis_books_sources_set_enabled(fx->books, id, TRUE, NULL, "root", &error));
	g_assert_no_error(error);
	set = axis_test_sources_info(fx, id);
	g_assert_true(set->enabled);
	g_assert_cmpstr(set->host, ==, "books-mirror.example");
	g_assert_true(set->key_set);
	g_assert_cmpstr(set->key_address, ==, "https://books-mirror.example/account/");
	g_assert_true(set->key_paid);
	/* Its host emptied: off. */
	g_assert_true(axis_books_sources_set_host(fx->books, id, "", &error));
	emptied = axis_test_sources_info(fx, id);
	g_assert_false(emptied->enabled);
	g_assert_cmpstr(emptied->key_address, ==, NULL);

	refused(fx, closed, NULL, AXIS_BOOKS_ERROR_REFUSED, "do not permit automated clients");
	refused(fx, closed, "Public Shelf", AXIS_BOOKS_ERROR_REFUSED, "by its name");
	g_assert_true(axis_books_sources_set_enabled(fx->books, closed, TRUE, "Closed Shelf", "root", &error));
	g_assert_no_error(error);
	/* The hosts of a definition are no setting. */
	g_assert_false(axis_books_sources_set_host(fx->books, closed, "books-mirror.example", &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_clear_error(&error);
	g_assert_true(axis_books_sources_remove(fx->books, closed, &error));
	g_assert_false(axis_books_sources_remove(fx->books, closed, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND);
}

/* ── Its limits ─────────────────────────────────────────────────── */

/* A shelf that lists "The Saltmere Ledger" as an EPUB, and gives it. */
static gint64
shelf(
	Fixture *fx,
	guint    fetches,
	gint64  *book
){
	g_autofree gchar *text = axis_test_sources_definition(fx->host, fetches, NULL);
	g_autoptr(GBytes) file = axis_test_sources_epub();
	g_autofree gchar *md5 = axis_test_sources_md5(file);
	g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub",
		(gint64)g_bytes_get_size(file), md5);

	*book = axis_test_sources_book(fx);
	axis_test_sources_lists(fx, result);
	axis_test_sources_gives(fx, "s1", file, "application/epub+zip");
	return axis_test_sources_install(fx, text, TRUE);
}

/*
 * Spec (books): The daily limit.  The fetches of the day are counted from
 * rows: with the limit reached the release is listed as waiting for the
 * next day, nothing is fetched, and the book is searched for again then.
 */
static void
test_daily_limit(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisBooksSourceInfo) info = NULL;
	g_autofree gchar *reasons = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *next = NULL;
	g_autofree gchar *yesterday = NULL;
	gint64 book;
	gint64 id = shelf(fx, 1, &book);
	AxisAcquireSearchReport report;

	/* Yesterday's does not count; today's does. */
	axis_test_db_exec(fx->t->db, "INSERT INTO book_source_use (source_id, kind, used_at) SELECT id, 'fetch',"
		" (date_trunc('day', now() AT TIME ZONE 'UTC') - interval '1 minute') AT TIME ZONE 'UTC' FROM book_source");
	info = axis_test_sources_info(fx, id);
	g_assert_cmpuint(info->fetches_today, ==, 0);
	g_assert_cmpstr(info->trouble, ==, NULL);
	axis_test_db_exec(fx->t->db, "INSERT INTO book_source_use (source_id, kind) SELECT id, 'fetch' FROM book_source");
	g_clear_pointer(&info, axis_books_source_info_free);
	info = axis_test_sources_info(fx, id);
	g_assert_cmpuint(info->fetches_today, ==, 1);
	assert_has(info->trouble, "Public Shelf has given its 1 files of the day: it is asked again from ");
	assert_has(info->trouble, "00:00 UTC");

	report = axis_test_sources_search(fx, book, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "waiting");
	reasons = axis_test_sources_q(fx, "SELECT reasons::text FROM book_candidate WHERE protocol = 'direct' AND NOT accepted"
		" AND NOT safety");
	assert_has(reasons, AXIS_ACQUIRE_REASON_SOURCE_WAITS);
	assert_has(reasons, "it waits: Public Shelf has given its 1 files of the day");
	text = axis_test_sources_q(fx, "SELECT outcome_text FROM book_search WHERE id = %" G_GINT64_FORMAT, report.search_id);
	assert_has(text, "is at a direct source that cannot give it now");
	/* Searched for again no later than the next day begins, and it does not
	 * count as a search that found nothing. */
	next = axis_test_sources_q(fx, "SELECT next_search_at <= (date_trunc('day', now() AT TIME ZONE 'UTC') + interval"
		" '1 day 1 minute') AT TIME ZONE 'UTC' AND searches_unfound = 0 FROM book");
	g_assert_cmpstr(next, ==, "t");
	/* Nor does a person's grab of it fetch anything. */
	{
		g_autofree gchar *candidate = axis_test_sources_q(fx, "SELECT id FROM book_candidate");
		g_autoptr(GError) error = NULL;
		AxisAcquireGrabResult result;

		g_assert_false(axis_books_grab_by_hand(fx->books, book, g_ascii_strtoll(candidate, NULL, 10), NULL, "root", NULL,
			&result, &error));
		assert_has(error->message, "files of the day");
	}
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/file/s1"), ==, 0);
	yesterday = axis_test_sources_q(fx, "SELECT count(*) FROM download");
	g_assert_cmpstr(yesterday, ==, "0");

	/* The next day it can be fetched. */
	axis_test_db_exec(fx->t->db, "UPDATE book_source_use SET used_at = used_at - interval '1 day' WHERE kind = 'fetch'");
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
}

/* A search within a quarter of an hour of the last is answered from it, the
 * limit a minute is waited for, and the wait is kept between requests. */
static void
test_pace(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisBooksSourceInfo) info = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GArray) times = NULL;
	AxisBooksSourceLimits limits;
	gint64 book;
	gint64 id = shelf(fx, 20, &book);
	gint64 begun;

	g_assert_cmpstr(axis_test_sources_search(fx, book, "list").outcome, ==, "listed");
	g_assert_cmpstr(axis_test_sources_search(fx, book, "list").outcome, ==, "listed");
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/search.json"), ==, 1);
	/* Lower limits hold; higher ones than the definition's do not. */
	memset(&limits, 0, sizeof(limits));
	limits.searches_minute = 1;
	limits.fetches_day = 5000;
	limits.wait_s = 1;
	g_assert_true(axis_books_sources_set_limits(fx->books, id, &limits, &error));
	g_assert_no_error(error);
	info = axis_test_sources_info(fx, id);
	g_assert_cmpuint(info->searches_minute, ==, 1);
	g_assert_cmpuint(info->fetches_day, ==, 20);
	g_assert_cmpuint(info->wait_s, ==, 1);
	/* The last search is 58 seconds ago: this one waits for two. */
	axis_test_db_exec(fx->t->db, "UPDATE book_source_use SET used_at = now() - interval '58 seconds', answered = false");
	begun = g_get_monotonic_time();
	g_assert_cmpstr(axis_test_sources_search(fx, book, "list").outcome, ==, "listed");
	g_assert_cmpint(g_get_monotonic_time() - begun, >, G_USEC_PER_SEC);
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/search.json"), ==, 2);
	/* Two searches more, a second apart. */
	axis_test_db_exec(fx->t->db, "UPDATE book_source_use SET used_at = now() - interval '2 hours', answered = false");
	axis_test_plex_reset_requests(fx->site);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "list").outcome, ==, "listed");
	axis_test_db_exec(fx->t->db, "UPDATE book_source_use SET used_at = now() - interval '2 hours', answered = false");
	g_assert_cmpstr(axis_test_sources_search(fx, book, "list").outcome, ==, "listed");
	times = axis_test_plex_request_times(fx->site);
	g_assert_cmpuint(times->len, ==, 2);
	g_assert_cmpint(g_array_index(times, gint64, 1) - g_array_index(times, gint64, 0), >, 900000);
}

/* ── A rest ─────────────────────────────────────────────────────── */

/* The book's search ends with @words said of the source, which is never
 * "nothing found"; the source rests, for an hour, and is not asked again. */
static void
rests(
	Fixture     *fx,
	gint64       id,
	gint64       book,
	const gchar *words
){
	g_autoptr(AxisBooksSourceInfo) info = NULL;
	g_autoptr(AxisBooksSourceInfo) later = NULL;
	g_autofree gchar *text = NULL;
	AxisAcquireSearchReport report;
	guint asked;

	report = axis_test_sources_search(fx, book, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "indexer_error");
	text = axis_test_sources_q(fx, "SELECT outcome_text FROM book_search WHERE id = %" G_GINT64_FORMAT, report.search_id);
	assert_has(text, words);
	info = axis_test_sources_info(fx, id);
	g_assert_true(info->enabled);
	assert_has(info->trouble, words);
	assert_has(info->trouble, "It is not asked again before ");
	assert_has(info->refusal, words);
	g_assert_cmpint(info->trouble_until_us, >, g_get_real_time() + G_GINT64_CONSTANT(55) * 60 * G_USEC_PER_SEC);
	g_assert_cmpint(info->trouble_until_us, <, g_get_real_time() + G_GINT64_CONSTANT(65) * 60 * G_USEC_PER_SEC);
	asked = axis_test_plex_n_requests(fx->site);
	g_assert_cmpuint(asked, ==, 1);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "manual").outcome, ==, "indexer_error");
	g_assert_cmpuint(axis_test_plex_n_requests(fx->site), ==, asked);
	/* An hour later it is asked again. */
	axis_test_db_exec(fx->t->db, "UPDATE book_source SET rest_until = now() - interval '1 second'");
	later = axis_test_sources_info(fx, id);
	g_assert_cmpstr(later->trouble, ==, NULL);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "manual").outcome, ==, "indexer_error");
	g_assert_cmpuint(axis_test_plex_n_requests(fx->site), ==, asked + 1);
}

static void
answers(
	Fixture     *fx,
	guint        status,
	const gchar *type,
	const gchar *text
){
	g_autoptr(GBytes) body = g_bytes_new(text, strlen(text));

	axis_test_plex_route_full(fx->site, "/search.json", status, type, body, NULL);
}

/* Spec (books): A challenge.  A search answered with a browser challenge:
 * the source is not asked for an hour, and says so.  (Its notice comes with
 * the page that it links to.) */
static void
test_challenge(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition(fx->host, 20, NULL);
	gint64 book = axis_test_sources_book(fx);
	gint64 id = axis_test_sources_install(fx, text, TRUE);

	/* In place of the answer, or with a refusal. */
	if (GPOINTER_TO_UINT(data) == 0)
		answers(fx, 200, "text/html", "<html><head><title>Just a moment...</title></head></html>");
	else
		answers(fx, 403, "text/html", "<html><head><title>Just a moment...</title></head></html>");
	rests(fx, id, book, "answered with a browser challenge, which Axis does not pass");
}

/* Spec (books): A parked host.  The host set answers with a page that has
 * none of the parts the definition reads: not "nothing found", an hour's
 * rest, and the row says that the host may be parked or seized. */
static void
test_parked_host(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition(NULL, 20, NULL);
	g_autofree gchar *words = g_strdup_printf("%s does not answer as Public Shelf does, and may be parked or seized. Set "
		"another host for it.", fx->host);
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisBooksSourceInfo) info = NULL;
	gint64 book = axis_test_sources_book(fx);
	gint64 id = axis_test_sources_install(fx, text, FALSE);

	g_assert_true(axis_books_sources_set_host(fx->books, id, fx->host, &error));
	g_assert_true(axis_books_sources_set_enabled(fx->books, id, TRUE, NULL, "root", &error));
	g_assert_no_error(error);
	switch (GPOINTER_TO_UINT(data)) {
	case 0:
		answers(fx, 200, "text/html", "<html><body><h1>This domain is for sale</h1></body></html>");
		break;
	case 1:
		answers(fx, 200, "application/json", "{\"status\": \"seized\"}");
		break;
	default: {
		/* Or sends its visitors elsewhere: nothing is asked there. */
		const gchar *headers[] = { "Location", "https://parking.example.net/lander", NULL };
		g_autoptr(GBytes) none = g_bytes_new_static("", 0);

		axis_test_plex_route_full(fx->site, "/search.json", 302, "text/html", none, headers);
		break;
	}
	}
	words[strlen(words) - 1] = '\0';
	rests(fx, id, book, words);
	/* Another host is asked at once. */
	g_assert_true(axis_books_sources_set_host(fx->books, id, "books-mirror.example", &error));
	info = axis_test_sources_info(fx, id);
	g_assert_cmpstr(info->trouble, ==, NULL);
}

/* A source that asks to wait is not asked before then. */
static void
test_asked_to_wait(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition(fx->host, 20, NULL);
	const gchar *headers[] = { "Retry-After", "7200", NULL };
	g_autoptr(GBytes) none = g_bytes_new_static("", 0);
	g_autoptr(AxisBooksSourceInfo) info = NULL;
	gint64 book = axis_test_sources_book(fx);
	gint64 id = axis_test_sources_install(fx, text, TRUE);

	axis_test_plex_route_full(fx->site, "/search.json", 429, "text/plain", none, headers);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "manual").outcome, ==, "indexer_error");
	info = axis_test_sources_info(fx, id);
	assert_has(info->trouble, "asked Axis to wait (it answered 429)");
	g_assert_cmpint(info->trouble_until_us, >, g_get_real_time() + G_GINT64_CONSTANT(115) * 60 * G_USEC_PER_SEC);
}

/* A host at an address that is not public is not asked. */
static void
test_private_address(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition(fx->host, 20, NULL);
	g_autoptr(AxisBooksSourceInfo) info = NULL;
	gint64 book = axis_test_sources_book(fx);
	gint64 id = axis_test_sources_install(fx, text, TRUE);

	axis_test_sources_lists(fx, "");
	axis_http_set_offsite_testing(FALSE, fx->authority);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "manual").outcome, ==, "indexer_error");
	info = axis_test_sources_info(fx, id);
	assert_has(info->trouble, "is not at a public address");
	g_assert_cmpuint(axis_test_plex_n_requests(fx->site), ==, 0);
}

/* A certificate that does not verify is refused, whatever the source. */
static void
test_certificate(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition(fx->host, 20, NULL);
	g_autoptr(AxisBooksSourceInfo) info = NULL;
	gint64 book = axis_test_sources_book(fx);
	gint64 id = axis_test_sources_install(fx, text, TRUE);

	axis_http_set_offsite_testing(TRUE, NULL);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "manual").outcome, ==, "indexer_error");
	info = axis_test_sources_info(fx, id);
	assert_has(info->trouble, "certificate was not accepted");
	assert_lacks(info->trouble, "allow that in the settings");
	g_assert_cmpuint(axis_test_plex_n_requests(fx->site), ==, 0);
}

/*
 * Spec (outbound-binding): A direct source while the interface is down.
 * With outbound.bind naming an interface that cannot be used, no request is
 * sent to the source, no use of it is counted, and its row says why; when
 * the binding is gone it is asked again.  (That the connection itself is
 * refused is /outbound/namespace/book-source-down in test-outbound.c.)
 */
static void
test_interface_down(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition(fx->host, 20, NULL);
	g_autoptr(AxisBooksSourceInfo) info = NULL;
	g_autoptr(AxisBooksSourceInfo) back = NULL;
	g_autofree gchar *uses = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *problem = NULL;
	AxisOutboundTarget target;
	gint64 book = axis_test_sources_book(fx);
	gint64 id = axis_test_sources_install(fx, text, TRUE);

	axis_test_sources_lists(fx, "");
	g_assert_true(axis_outbound_target_parse("axisnone0", &target, &problem));
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "outbound connections: *");
	axis_outbound_configure(&target, AXIS_OUTBOUND_SCOPE_INTERNET);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "manual").outcome, ==, "indexer_error");
	info = axis_test_sources_info(fx, id);
	axis_outbound_configure(NULL, AXIS_OUTBOUND_SCOPE_INTERNET);
	g_assert_cmpstr(info->trouble, ==, "The outbound interface axisnone0 does not exist: nothing is sent to Public Shelf "
		"until it is back.");
	g_assert_cmpstr(info->refusal, ==, NULL);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->site), ==, 0);
	uses = axis_test_sources_q(fx, "SELECT count(*) FROM book_source_use");
	g_assert_cmpstr(uses, ==, "0");
	said = axis_test_sources_q(fx, "SELECT outcome_text FROM book_search ORDER BY id DESC LIMIT 1");
	assert_has(said, "The outbound interface axisnone0 does not exist");
	back = axis_test_sources_info(fx, id);
	g_assert_cmpstr(back->trouble, ==, NULL);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "manual").outcome, ==, "nothing_found");
}

/* ── A release and its file ─────────────────────────────────────── */

/*
 * Spec (books): Another host.  The fetch step leads to a host that the
 * definition does not list, by the address an answer gives or by a
 * redirect: nothing is asked there, and the release is refused with the
 * host named.
 */
static void
test_another_host(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *message = NULL;
	g_autofree gchar *blocked = NULL;
	g_autofree gchar *rest = NULL;
	gint64 book;

	(void)shelf(fx, 20, &book);
	axis_test_plex_clear_routes(fx->site);
	{
		g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub", 40000, NULL);
		static const gchar away[] = "{\"link\": \"https://elsewhere.example.net/f/1.epub\"}";
		static const gchar here[] = "{\"link\": \"/files/s1\"}";
		const gchar *headers[] = { "Location", "https://elsewhere.example.net/f/1.epub", NULL };
		const gchar *link = GPOINTER_TO_UINT(data) == 0 ? away : here;
		g_autoptr(GBytes) body = g_bytes_new_static(link, strlen(link));
		g_autoptr(GBytes) none = g_bytes_new_static("", 0);

		axis_test_sources_lists(fx, result);
		axis_test_plex_route_full(fx->site, "/file/s1", 200, "application/json", body, NULL);
		axis_test_plex_route_full(fx->site, "/files/s1", 302, "text/html", none, headers);
	}
	axis_test_sources_start_queue(fx);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	axis_test_sources_settle(fx);
	message = axis_test_sources_q(fx, "SELECT message || ' ' || fault FROM book_source_fetch");
	g_assert_cmpstr(message, ==, "Public Shelf leads to elsewhere.example.net, which is not one of its hosts. Nothing was "
		"fetched from there. release");
	blocked = axis_test_sources_q(fx, "SELECT count(*) FROM book_blocklist WHERE reason = 'failed' AND reason_text LIKE"
		" '%%elsewhere.example.net%%'");
	g_assert_cmpstr(blocked, ==, "1");
	/* The source itself did nothing wrong. */
	rest = axis_test_sources_q(fx, "SELECT rest_reason FROM book_source");
	g_assert_cmpstr(rest, ==, NULL);
}

/* A release of a direct source is matched and decided as any: another work,
 * another author and a format the profile does not take are refused. */
static void
test_judged(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition(fx->host, 20, NULL);
	g_autofree gchar *right = axis_test_sources_result("The Saltmere Ledger: A Novel", "Example, Ann", "a", "azw3", 900000,
		NULL);
	g_autofree gchar *best = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "b", "epub", 900000, NULL);
	g_autofree gchar *pdf = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "c", "pdf", 900000, NULL);
	g_autofree gchar *other = axis_test_sources_result("The Saltmere Cookbook", "Ann Example", "d", "epub", 900000, NULL);
	g_autofree gchar *author = axis_test_sources_result("The Saltmere Ledger", "Bo Sample", "e", "epub", 900000, NULL);
	g_autofree gchar *large = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "f", "epub",
		G_GINT64_CONSTANT(900000000), NULL);
	g_autofree gchar *all = g_strjoin(",", right, best, pdf, other, author, large, NULL);
	g_autofree gchar *accepted = NULL;
	g_autofree gchar *refused_for = NULL;
	gint64 book = axis_test_sources_book(fx);

	axis_test_sources_install(fx, text, TRUE);
	axis_test_sources_lists(fx, all);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "list").outcome, ==, "listed");
	accepted = axis_test_sources_q(fx, "SELECT string_agg(rank || ' ' || quality, ', ' ORDER BY rank) FROM book_candidate"
		" WHERE accepted AND protocol = 'direct' AND indexer = 'Public Shelf' AND source_id = 0");
	g_assert_cmpstr(accepted, ==, "1 epub, 2 azw3");
	refused_for = axis_test_sources_q(fx, "SELECT string_agg(reasons->0->>'c', ', ' ORDER BY position) FROM book_candidate"
		" WHERE NOT accepted");
	g_assert_cmpstr(refused_for, ==, "book_format, no_match, no_match, too_large");
}

/* The key goes to the source's host alone, and is in no message, row, job or
 * log line; refused, it stops the source until it is set again.  The quota
 * is read from an answer; none left, and the releases wait. */
static void
test_key_and_quota(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *base = axis_test_sources_definition(fx->host, 20, "  - {status: 403, means: key-refused}\n"
		"  - {field: error, has: no downloads left, means: quota-spent}\n"
		"quota: {left: account.left, day: account.a_day, renews: 18}\n"
		"key: {label: Member's key, page: /account/, paid: true}\n");
	g_auto(GStrv) parts = g_strsplit(base, "  - path: '/file/{{ .Result.ref }}'\n", 2);
	g_autofree gchar *text = g_strconcat(parts[0], "  - path: '/file/{{ .Result.ref }}'\n    inputs: {key: '{{ .Config.key }}'}\n",
		parts[1], NULL);
	g_autoptr(AxisBooksSourceInfo) read = NULL;
	g_autoptr(AxisBooksSourceInfo) spent = NULL;
	g_autoptr(AxisBooksSourceInfo) stopped = NULL;
	g_autoptr(AxisBooksSourceInfo) again = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GBytes) file = axis_test_sources_epub();
	g_autoptr(GBytes) one = NULL;
	g_autoptr(GBytes) none = NULL;
	g_autoptr(GBytes) empty = g_bytes_new_static("", 0);
	g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub",
		(gint64)g_bytes_get_size(file), NULL);
	g_autofree gchar *asked = NULL;
	g_autofree gchar *stored = NULL;
	g_autofree gchar *blocked = NULL;
	static const gchar gives[] = "{\"link\": \"/files/s1\", \"account\": {\"left\": 23, \"a_day\": 25}}";
	static const gchar nothing[] = "{\"error\": \"No downloads left\"}";
	gint64 book = axis_test_sources_book(fx);
	gint64 id = axis_test_sources_install(fx, text, FALSE);

	g_assert_true(axis_books_sources_set_key(fx->books, id, KEY, &error));
	g_assert_true(axis_books_sources_set_enabled(fx->books, id, TRUE, NULL, "root", &error));
	g_assert_no_error(error);
	one = g_bytes_new_static(gives, strlen(gives));
	none = g_bytes_new_static(nothing, strlen(nothing));
	axis_test_sources_lists(fx, result);
	axis_test_sources_start_queue(fx);
	switch (GPOINTER_TO_UINT(data)) {
	case 0:
		axis_test_plex_route_full(fx->site, "/file/s1", 200, "application/json", one, NULL);
		axis_test_plex_route_full(fx->site, "/files/s1", 200, "application/epub+zip", file, NULL);
		break;
	case 1:
		axis_test_plex_route_full(fx->site, "/file/s1", 200, "application/json", none, NULL);
		break;
	default:
		axis_test_plex_route_full(fx->site, "/file/s1", 403, "text/plain", empty, NULL);
		break;
	}
	g_assert_cmpstr(axis_test_sources_search(fx, book, "manual").outcome, ==, "grabbed");
	axis_test_sources_settle(fx);
	asked = axis_test_plex_transcript(fx->site);
	assert_has(asked, "/file/s1?key=" KEY);
	stored = axis_test_sources_q(fx, "SELECT (SELECT string_agg(f::text, ' ') FROM book_source_fetch f) ||"
		" (SELECT string_agg(j::text, ' ') FROM job j) || (SELECT string_agg(d::text, ' ') FROM download d) ||"
		" (SELECT string_agg(e::text, ' ') FROM book_event e) || (SELECT string_agg(r::text, ' ') FROM book_source_release r)");
	assert_lacks(stored, KEY);
	blocked = axis_test_sources_q(fx, "SELECT count(*) FROM book_blocklist");
	g_assert_cmpstr(blocked, ==, "0");
	switch (GPOINTER_TO_UINT(data)) {
	case 0:
		read = axis_test_sources_info(fx, id);
		g_assert_cmpint(read->quota_left, ==, 23);
		g_assert_cmpint(read->quota_day, ==, 25);
		g_assert_cmpint(read->quota_read_us, >, 0);
		g_assert_cmpstr(read->trouble, ==, NULL);
		break;
	case 1:
		spent = axis_test_sources_info(fx, id);
		assert_has(spent->trouble, "Public Shelf has no downloads left.");
		g_assert_cmpint(spent->trouble_until_us, >, g_get_real_time() + G_GINT64_CONSTANT(17) * 3600 * G_USEC_PER_SEC);
		/* Its releases wait; nothing more is asked. */
		g_assert_cmpuint(axis_test_plex_count(fx->site, "/file/s1"), ==, 1);
		g_assert_cmpstr(axis_test_sources_search(fx, book, "manual").outcome, ==, "waiting");
		g_assert_cmpuint(axis_test_plex_count(fx->site, "/file/s1"), ==, 1);
		break;
	default:
		stopped = axis_test_sources_info(fx, id);
		assert_has(stopped->trouble, "Public Shelf refused its key. It takes the key of a paid membership.");
		assert_has(stopped->trouble, "until its key is set again");
		assert_lacks(stopped->trouble, KEY);
		g_assert_cmpint(stopped->trouble_until_us, ==, 0);
		/* Another host does not mend it, another key does. */
		g_assert_true(axis_books_sources_set_key(fx->books, id, KEY "-new", &error));
		again = axis_test_sources_info(fx, id);
		g_assert_true(again->enabled);
		g_assert_cmpstr(again->trouble, ==, NULL);
		break;
	}
}

/* With a source that fetches by an MD5 on, a file that another source lists
 * with its MD5 is fetched through it, and checked against that MD5; when it
 * cannot, from the source that listed it. */
static void
test_by_md5(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *members = g_strdup_printf("id: memberdesk\nname: Member Desk\nsource: books\nkind: members\n"
		"terms: {automated: route, address: /faq}\nhosts: ['%s']\nlimits: {wait: 0, fetches: {minute: 30, day: 50}}\n"
		"takes: md5\nfetch:\n"
		"  - path: /api/fast.json\n    inputs: {md5: '{{ .Result.md5 }}'}\n    response: {type: json}\n"
		"    expect: download_url\n    read: {url: {selector: download_url}}\n"
		"  - {address: url, any-host: true}\n"
		"answers:\n  - {status: 429, means: quota-spent}\n", fx->host);
	g_autoptr(GBytes) file = axis_test_sources_epub();
	g_autofree gchar *md5 = axis_test_sources_md5(file);
	g_autofree gchar *link = g_strdup_printf("{\"download_url\": \"https://%s/cdn/a%%2Fb.epub?s=1\"}", fx->host);
	g_autoptr(GBytes) body = g_bytes_new(link, strlen(link));
	g_autoptr(GBytes) none = g_bytes_new_static("", 0);
	g_autoptr(AxisBooksSourceInfo) info = NULL;
	g_autofree gchar *state = NULL;
	gint64 book;
	gint64 desk;

	(void)shelf(fx, 20, &book);
	desk = axis_test_sources_install(fx, members, TRUE);
	axis_test_plex_route_full(fx->site, "/api/fast.json", GPOINTER_TO_UINT(data) == 0 ? 200 : 429, "application/json",
		GPOINTER_TO_UINT(data) == 0 ? body : none, NULL);
	axis_test_plex_route_full(fx->site, "/cdn/a%2Fb.epub", 200, "application/octet-stream", file, NULL);
	axis_test_plex_route_full(fx->site, "/cdn/a/b.epub", 200, "application/octet-stream", file, NULL);
	axis_test_sources_start_queue(fx);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	axis_test_sources_settle(fx);
	state = axis_test_sources_q(fx, "SELECT state FROM book_source_fetch");
	g_assert_cmpstr(state, ==, "fetched");
	/* It is never searched. */
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/search.json"), ==, 1);
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/api/fast.json"), ==, 1);
	{
		g_autofree gchar *asked = axis_test_plex_transcript(fx->site);
		g_autofree gchar *by = g_strdup_printf("/api/fast.json?md5=%s", md5);

		assert_has(asked, by);
	}
	info = axis_test_sources_info(fx, desk);
	if (GPOINTER_TO_UINT(data) == 0) {
		g_autoptr(GPtrArray) requests = axis_test_plex_requests(fx->site);
		const gchar *last = g_ptr_array_index(requests, requests->len - 1);

		g_assert_cmpuint(axis_test_plex_count(fx->site, "/file/s1"), ==, 0);
		/* The address that the answer gave gets nothing of Axis's. */
		assert_has(last, "/cdn/");
		assert_lacks(last, "Accept:");
		assert_lacks(last, "Cookie");
		assert_lacks(last, "Referer");
	} else {
		assert_has(info->trouble, "Member Desk has no downloads left.");
		g_assert_cmpuint(axis_test_plex_count(fx->site, "/files/s1"), ==, 1);
	}
}

AXIS_TEST_SOURCES_MAIN

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/books/sources/definition/read", test_definition);
	g_test_add_func("/books/sources/definition/refused", test_definition_refused);
	g_test_add_func("/books/sources/definition/hosts", test_hosts);
	g_test_add_func("/books/sources/definition/search", test_definition_search);
	g_test_add_func("/books/sources/definition/fetch", test_definition_fetch);
	g_test_add_func("/books/sources/order", test_order);
	ADD_DB("/books/sources/order-setting", test_order_setting, NULL);
	ADD_DB("/books/sources/switch", test_switch, NULL);
	ADD_DB("/books/sources/switch-needs", test_switch_needs, NULL);
	ADD_DB("/books/sources/another-host", test_another_host, NULL);
	ADD_DB("/books/sources/another-host/redirect", test_another_host, GUINT_TO_POINTER(1));
	ADD_DB("/books/sources/daily-limit", test_daily_limit, NULL);
	ADD_DB("/books/sources/pace", test_pace, NULL);
	ADD_DB("/books/sources/challenge", test_challenge, NULL);
	ADD_DB("/books/sources/challenge/refusal", test_challenge, GUINT_TO_POINTER(1));
	ADD_DB("/books/sources/parked-host", test_parked_host, NULL);
	ADD_DB("/books/sources/parked-host/json", test_parked_host, GUINT_TO_POINTER(1));
	ADD_DB("/books/sources/parked-host/redirect", test_parked_host, GUINT_TO_POINTER(2));
	ADD_DB("/books/sources/asked-to-wait", test_asked_to_wait, NULL);
	ADD_DB("/books/sources/private-address", test_private_address, NULL);
	ADD_DB("/books/sources/certificate", test_certificate, NULL);
	ADD_DB("/outbound/book-sources/direct-interface-down", test_interface_down, NULL);
	ADD_DB("/books/sources/judged", test_judged, NULL);
	ADD_DB("/books/sources/key/sent", test_key_and_quota, NULL);
	ADD_DB("/books/sources/key/quota-spent", test_key_and_quota, GUINT_TO_POINTER(1));
	ADD_DB("/books/sources/key/refused", test_key_and_quota, GUINT_TO_POINTER(2));
	ADD_DB("/books/sources/by-md5", test_by_md5, NULL);
	ADD_DB("/books/sources/by-md5/falls-back", test_by_md5, GUINT_TO_POINTER(1));

	return g_test_run();
}
