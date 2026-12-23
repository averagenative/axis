/*
 * test-books-sources.c - the direct sources of Books: reading a definition,
 * the switch, the limits, a rest, and a book's search through one
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (books): Installed and off; No host; Another host; The daily
 * limit; A challenge, with its notice; A parked host, with its notice; From
 * Library Genesis, by the definition that Axis ships and pages of its shape
 * (tests/fixtures/sources).  And of the requirements around them: a source is off until it is switched on,
 * one whose host is a setting not before it is set, one whose terms do not
 * permit automated clients only when it is named; the order of the kinds of
 * source; a key and a quota; a file fetched by the MD5 another source
 * listed, and whose fault it is when neither has it; the name of a release;
 * how long a search waits for its turn; a source whose host or definition
 * changed; a step that expects a redirect; the notices, and when each goes.
 * "Public Shelf" is made up, and its server is a stand-in on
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
	g_assert_cmpstr(moved->host_status, ==, NULL);
	/* A page that shows which of its hosts answer. */
	{
		static const gchar *const pages[] = { "https://status.example.org/books", "http://status.example.org/", "/status",
			"https://root:word@status.example.org/", "status.example.org", "javascript:alert(1)" };
		guint i;

		for (i = 0; i < G_N_ELEMENTS(pages); i++) {
			g_autofree gchar *with = g_strdup_printf("%shost-status: {address: \"%s\", says: It lists others too.}\n", setting,
				pages[i]);
			g_autofree gchar *lacks = NULL;
			g_autoptr(AxisDefSource) watched = load(with, &lacks);

			if (i == 0) {
				g_assert_cmpstr(lacks, ==, NULL);
				g_assert_cmpstr(watched->host_status, ==, pages[i]);
				g_assert_cmpstr(watched->host_status_says, ==, "It lists others too.");
			} else {
				assert_has(lacks, "the address of its host-status (https)");
				g_assert_cmpstr(watched->host_status, ==, NULL);
			}
		}
	}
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
		  "the filter rot13" },
		/* Nothing tells its files apart at every search. */
		{ "    md5: {selector: md5, optional: true}\n    id: {selector: id}\n", "", "names the file for good: \"id\"" },
		{ "wait: 0", "wait: 61", "limits.wait that is a whole number from 0 to 60" },
		{ "  wait: 0\nsearch:\n  paths:\n", "  wait: 31\nsearch:\n  paths:\n    - {path: /a.json, response: {type: json}}\n"
		  "    - {path: /b.json, response: {type: json}}\n", "waits at most 60 seconds in all" },
		/* What a direct source's search has no use for, or never does. */
		{ "search:\n", "search:\n  headers: {accept: [text/html]}\n", "request headers of its own (search.headers)" },
		{ "expect: results}", "expect: results, filters: [{name: andmatch}]}", "the row filter andmatch" },
		{ "    title: {selector: title}\n", "    title: {selector: title, filters: [{name: append, args: ' {{ .Config.key }}'}]}\n",
		  "It puts the key into what its search finds, which Axis does not do" },
		{ "    ref: {selector: id}\n", "    ref: {selector: id}\n    x: {text: '{{ if .Config.key }}a{{ end }}'}\n",
		  "It puts the key into what its search finds" },
		{ "expect: results}", "expect: 'results{{ .Config.key }}'}", "It puts the key into what its search finds" },
		{ "    read: {link: {selector: link}}\n  - address: link\n", "    read: {link: {selector: link, filters: [{name: append,"
		  " args: '{{ .Config.key }}'}]}}\n  - {address: link, any-host: true}\n", "It reads the key into an address that may "
		  "leave its hosts" },
		/* A redirect is expected of the step before the last alone, whose
		 * address it is, and that step reads nothing. */
		{ "  - address: link\n", "  - {address: link, redirect: file}\n", "a redirect that the fetch step before the last "
		  "expects" },
		{ "  - address: link\n", "  - {address: link, redirect: a}\n  - {address: a, redirect: b}\n  - address: b\n", "a redirect "
		  "that the fetch step before the last expects" },
		{ "  - address: link\n", "  - {address: link, redirect: file}\n  - address: link\n", "the address which the redirect "
		  "before it leads to" },
		{ "  - address: link\n", "  - {address: link, redirect: file}\n  - path: /x\n", "the address which the redirect before "
		  "it leads to" },
		{ "  - address: link\n", "  - {address: link, redirect: file, expect: a, read: {b: {selector: b}}}\n"
		  "  - address: file\n", "expects a redirect and reads nothing else" },
		{ "  - address: link\n", "  - {address: link, redirect: A File}\n  - address: A File\n", "with a name in small letters" },
		{ "  - address: link\n", "  - {address: link, any-host: true, redirect: file}\n  - address: file\n", "It leaves its hosts "
		  "for something else than the file" }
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

/* What a definition may just have: 32 fields of a result, a name of the file
 * or a checksum alone, the longest waits; and one field more. */
static void
test_definition_bounds(void)
{
	static const struct
	{
		const gchar *from;
		const gchar *to;
	} good[] = {
		{ "    md5: {selector: md5, optional: true}\n    id: {selector: id}\n", "    sha1: {selector: sum, optional: true}\n" },
		{ "    md5: {selector: md5, optional: true}\n", "" },
		{ "wait: 0", "wait: 60" },
		{ "  wait: 0\nsearch:\n  paths:\n", "  wait: 30\nsearch:\n  paths:\n    - {path: /a.json, response: {type: json}}\n"
		  "    - {path: /b.json, response: {type: json}}\n" }
	};
	g_autofree gchar *text = axis_test_sources_definition("shelf.example.org", 20, NULL);
	g_auto(GStrv) parts = g_strsplit(text, "    ref: {selector: id}\n", 2);
	guint i;

	for (i = 0; i < G_N_ELEMENTS(good); i++) {
		g_auto(GStrv) at = g_strsplit(text, good[i].from, 2);
		g_autofree gchar *changed = g_strconcat(at[0], good[i].to, at[1], NULL);
		g_autofree gchar *needs = NULL;
		g_autoptr(AxisDefSource) source = load(changed, &needs);

		if (needs != NULL)
			g_error("case %u: %s", i, needs);
	}
	/* (The definition has eight of its own.) */
	for (i = 24; i <= 25; i++) {
		GString *more = g_string_new(parts[0]);
		g_autofree gchar *needs = NULL;
		g_autoptr(AxisDefSource) source = NULL;
		guint k;

		g_string_append(more, "    ref: {selector: id}\n");
		for (k = 0; k < i; k++)
			g_string_append_printf(more, "    f%u: {text: x}\n", k);
		g_string_append(more, parts[1]);
		source = load(more->str, &needs);
		g_string_free(more, TRUE);
		if (i == 24)
			g_assert_cmpstr(needs, ==, NULL);
		else
			assert_has(needs, "fewer search fields (at most 32)");
	}
}

/* The seeds of the fuzz target are what they are meant to be: a definition
 * that is refused is run no further. */
static void
test_definition_seeds(void)
{
	static const struct
	{
		const gchar *name;
		const gchar *needs;	/* NULL: usable */
	} seeds[] = {
		{ "html-setting-md5", NULL }, { "json-steps", NULL }, { "members-any-host", NULL }, { "names-by-id", NULL },
		{ "redirect-any-host", NULL }, { "redirect-key", NULL },
		{ "key-kept-in", "It puts the key into what its search finds, which Axis does not do; it reads the key into an address "
		  "that may leave its hosts, which Axis does not do; it also needs request headers of its own (search.headers), the "
		  "row filter andmatch." }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(seeds); i++) {
		g_autofree gchar *path = g_build_filename("tests/fuzz/corpus/fuzz-book-source", seeds[i].name, NULL);
		g_autofree gchar *text = NULL;
		g_autofree gchar *needs = NULL;
		g_autoptr(AxisDefSource) source = NULL;
		g_autoptr(GError) error = NULL;

		g_file_get_contents(path, &text, NULL, &error);
		g_assert_no_error(error);
		*strstr(text, "%%%%") = '\0';
		source = load(text, &needs);
		g_assert_cmpstr(needs, ==, seeds[i].needs);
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
	static const gchar nameless[] = "{\"results\": [{\"title\": \"One\", \"md5\": \"nonsense\", \"id\": \"\"},"
		" {\"title\": \"Two\", \"id\": \"\"}, {\"title\": \"Three\", \"id\": \"s4\"}]}";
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

	g_assert_cmpstr(((const AxisDefSourceResult *)g_ptr_array_index(results, 2))->id, ==, "s3");

	/* One with neither a checksum nor the source's name of it is left out,
	 * and that is no sign that the site changed. */
	g_ptr_array_set_size(results, 0);
	g_assert_cmpint(axis_def_source_search_read(search, 0, nameless, strlen(nameless), results, &means, &problem), ==,
		AXIS_DEF_ANSWER_READ);
	g_assert_cmpuint(results->len, ==, 1);
	g_assert_cmpstr(((const AxisDefSourceResult *)g_ptr_array_index(results, 0))->title, ==, "Three");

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

/* The steps of a definition whose second expects a redirect, up to that
 * step's answer. */
static AxisDefSourceFetch *
fetch_to_redirect(
	const AxisDefSourceSite *site,
	GHashTable              *fields
){
	static const gchar body[] = "{\"link\": \"/get?ref=s1\"}";
	AxisDefSourceFetch *fetch = axis_def_source_fetch_new(site, fields, NULL);
	AxisDefSourceRequest request;
	AxisDefMeaning means;

	g_assert_true(axis_def_source_fetch_next(fetch, &request, NULL, NULL));
	g_assert_false(request.redirect);
	axis_def_source_request_clear(&request);
	/* (That step expects none.) */
	g_assert_false(axis_def_source_fetch_redirected(fetch, "https://files.example.net/a", NULL));
	g_assert_cmpint(axis_def_source_fetch_read(fetch, body, strlen(body), &means, NULL), ==, AXIS_DEF_ANSWER_READ);
	g_assert_true(axis_def_source_fetch_next(fetch, &request, NULL, NULL));
	g_assert_cmpstr(request.host, ==, "shelf.example.org");
	g_assert_cmpstr(request.path, ==, "/get?ref=s1");
	g_assert_true(request.redirect);
	g_assert_false(request.file);
	g_assert_false(request.bare);
	axis_def_source_request_clear(&request);
	return fetch;
}

/* A redirect that a definition expects gives the last step its address, under
 * the rules of any that an answer gives; anything else in its place is never
 * read. */
static void
test_definition_redirect(void)
{
	static const struct
	{
		gboolean     any_host;
		const gchar *location;
		const gchar *host;	/* NULL: refused */
		const gchar *path;
		const gchar *words;
	} cases[] = {
		{ TRUE, "https://files7.example.net/d/a%20b.epub?s=1", "files7.example.net", "/d/a%20b.epub?s=1", NULL },
		{ TRUE, "/kept/here.epub", "shelf.example.org", "/kept/here.epub", NULL },
		{ TRUE, "http://files7.example.net/d", NULL, NULL, "not https" },
		{ TRUE, "https://me:pass@files7.example.net/d", NULL, NULL, "cannot be used" },
		{ TRUE, "ftp://files7.example.net/d", NULL, NULL, "not https" },
		{ TRUE, "https://localhost/d", NULL, NULL, "cannot be used" },
		/* The key goes to the source's own hosts alone, and may go there. */
		{ TRUE, "https://files7.example.net/d?k=" KEY, NULL, NULL, "with the key in it" },
		{ TRUE, "https://files7.example.net/d?k=made%2Dup%2Dmember%2Dkey%2D41", NULL, NULL, "with the key in it" },
		{ TRUE, "/kept?k=" KEY, "shelf.example.org", "/kept?k=" KEY, NULL },
		/* Nor does it go out as part of a name that is asked of a resolver, in
		 * any case of letters. */
		{ TRUE, "https://" KEY ".files7.example.net/d", NULL, NULL, "with the key in it" },
		{ TRUE, "https://files7." "MADE-UP-MEMBER-KEY-41" ".example.net/d", NULL, NULL, "with the key in it" },
		/* Without any-host, a listed host alone. */
		{ FALSE, "https://files7.example.net/d", NULL, NULL, "leads to files7.example.net" },
		{ FALSE, "https://shelf.example.org/d", "shelf.example.org", "/d", NULL }
	};
	static const gchar *const nowhere[] = { NULL, "" };
	g_autofree gchar *plain = axis_test_sources_definition("shelf.example.org", 20, "  - {field: none, means: file-unknown}\n"
		"key: {label: Key}\n");
	g_auto(GStrv) parts = g_strsplit(plain, "  - address: link\n", 2);
	g_autoptr(GHashTable) fields = g_hash_table_new(g_str_hash, g_str_equal);
	AxisDefMeaning means;
	guint i;

	g_hash_table_insert(fields, (gpointer)"ref", (gpointer)"s1");
	for (i = 0; i < G_N_ELEMENTS(cases) + G_N_ELEMENTS(nowhere) + 3; i++) {
		gboolean any = i >= G_N_ELEMENTS(cases) || cases[i].any_host;
		g_autofree gchar *text = g_strconcat(parts[0], "  - {address: link, redirect: file}\n  - {address: file, any-host: ",
			any ? "true" : "false", "}\n", parts[1], NULL);
		g_autofree gchar *needs = NULL;
		g_autofree gchar *problem = NULL;
		g_autoptr(AxisDefSource) source = load(text, &needs);
		g_autoptr(AxisDefSourceFetch) fetch = NULL;
		AxisDefSourceRequest request;
		AxisDefSourceSite site;

		g_assert_cmpstr(needs, ==, NULL);
		memset(&site, 0, sizeof(site));
		site.source = source;
		site.key = KEY;
		fetch = fetch_to_redirect(&site, fields);
		if (i >= G_N_ELEMENTS(cases) + G_N_ELEMENTS(nowhere)) {
			/* A page, a challenge, or a whole book, in its place. */
			guint n = i - G_N_ELEMENTS(cases) - G_N_ELEMENTS(nowhere);
			g_autoptr(GBytes) book = axis_test_sources_epub();
			const gchar *body = n == 0 ? "<html><body>For sale</body></html>" : n == 1 ? "<title>Just a moment...</title>" :
				g_bytes_get_data(book, NULL);

			g_assert_cmpint(axis_def_source_fetch_read(fetch, body, n == 2 ? g_bytes_get_size(book) : strlen(body), &means,
				&problem), ==, n == 1 ? AXIS_DEF_ANSWER_CHALLENGE : AXIS_DEF_ANSWER_DRIFT);
			g_assert_cmpint(means, ==, AXIS_DEF_MEANS_NOTHING);
			g_assert_nonnull(problem);
			continue;
		}
		if (i >= G_N_ELEMENTS(cases)) {
			g_assert_false(axis_def_source_fetch_redirected(fetch, nowhere[i - G_N_ELEMENTS(cases)], &problem));
			assert_has(problem, "does not say where it leads");
			continue;
		}
		g_assert_true(axis_def_source_fetch_redirected(fetch, cases[i].location, &problem));
		if (!axis_def_source_fetch_next(fetch, &request, NULL, &problem)) {
			if (cases[i].host != NULL)
				g_error("case %u: %s was refused: %s", i, cases[i].location, problem);
			assert_has(problem, cases[i].words);
			assert_lacks(problem, KEY);
			continue;
		}
		if (cases[i].host == NULL)
			g_error("case %u: %s was taken", i, cases[i].location);
		g_assert_cmpstr(request.host, ==, cases[i].host);
		g_assert_cmpstr(request.path, ==, cases[i].path);
		g_assert_true(request.file);
		g_assert_false(request.redirect);
		g_assert_cmpint(request.bare, ==, cases[i].any_host);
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

/* ── The notices ────────────────────────────────────────────────── */

/* The kind of the notice that notices() read last: what is used up has a kind
 * of its own, so that dismissing it hides nothing else. */
static gchar noticed_kind[32];

/* What "Needs attention" is given of the sources, one to a line: how serious
 * it is, its sentence and where it links to; "" for nothing. */
static gchar *
notices(Fixture *fx)
{
	g_autoptr(GPtrArray) items = g_ptr_array_new_with_free_func((GDestroyNotify)axis_attention_item_free);
	g_autoptr(GError) error = NULL;
	GString *text = g_string_new(NULL);
	AxisAttentionReading reading;
	guint i;

	noticed_kind[0] = '\0';
	memset(&reading, 0, sizeof(reading));
	reading.now_us = g_get_real_time();
	reading.deadline_ms = 10000;
	axis_books_sources_attention(fx->books, &reading, items, &error);
	g_assert_no_error(error);
	for (i = 0; i < items->len; i++) {
		const AxisAttentionItem *item = g_ptr_array_index(items, i);

		g_assert_true(strcmp(item->kind, "books.source") == 0 || strcmp(item->kind, "books.source_used") == 0);
		g_strlcpy(noticed_kind, item->kind, sizeof(noticed_kind));
		g_assert_true(item->admin_only);
		g_string_append_printf(text, "%s%s: %s%s%s -> %s", i > 0 ? "\n" : "", item->severity == AXIS_ATTENTION_WAITING ?
			"waiting" : "look", item->text, item->name, item->tail, item->href);
	}
	return g_string_free(text, FALSE);
}

static void
assert_notice(
	Fixture     *fx,
	gint64       id,
	const gchar *starts,
	const gchar *has
){
	g_autofree gchar *said = notices(fx);
	g_autofree gchar *link = g_strdup_printf(" -> /books/sources#source-%" G_GINT64_FORMAT, id);

	if (!g_str_has_prefix(said, starts) || !g_str_has_suffix(said, link) || strstr(said, has) == NULL ||
	    strchr(said, '\n') != NULL)
		g_error("expected one notice \"%s ... %s ...%s\", got: %s", starts, has, link, said);
}

static void
assert_no_notice(Fixture *fx)
{
	g_autofree gchar *said = notices(fx);

	g_assert_cmpstr(said, ==, "");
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

/*
 * Spec (books): Installed and off.  A definition that an administrator
 * installs is listed as off, with its terms and its limits, and no search
 * asks it.
 */
static void
test_installed_off(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition(fx->host, 20, NULL);
	g_autoptr(GPtrArray) sources = NULL;
	g_autoptr(GError) error = NULL;
	const AxisBooksSourceInfo *info;
	gint64 book = axis_test_sources_book(fx);
	gint64 id = axis_test_sources_install(fx, text, FALSE);

	axis_test_sources_lists(fx, "");
	g_assert_true(axis_books_sources_list(fx->books, &sources, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(sources->len, ==, 1);
	info = g_ptr_array_index(sources, 0);
	g_assert_cmpint(info->id, ==, id);
	g_assert_cmpstr(info->name, ==, "Public Shelf");
	g_assert_false(info->enabled);
	g_assert_cmpstr(info->enabled_by, ==, NULL);
	g_assert_cmpint(info->terms, ==, AXIS_DEF_SOURCE_PERMITTED);
	g_assert_cmpstr(info->terms_says, ==, "Programs may read the catalogue.");
	g_assert_cmpstr(info->terms_address, ==, "https://shelf.example.org/terms");
	g_assert_cmpuint(info->searches_day, ==, 100);
	g_assert_cmpuint(info->fetches_day, ==, 20);
	/* Nothing is missing: a person can switch it on. */
	g_assert_cmpstr(info->needs, ==, NULL);
	g_assert_false(info->needs_word);
	g_assert_cmpint(info->shipped_version, ==, 0);
	axis_test_sources_search(fx, book, "manual");
	axis_test_sources_search(fx, book, "scheduled");
	g_assert_cmpuint(axis_test_plex_n_requests(fx->site), ==, 0);
	assert_no_notice(fx);
}

/* The ids that begin with "axis." are for the sources built into Axis. */
static void
test_own_ids(Fixture *fx, gconstpointer data)
{
	static const gchar *const ids[] = { "axis.irc", "AXIS.Shelf", "axis." };
	g_autofree gchar *text = axis_test_sources_definition(fx->host, 20, NULL);
	g_auto(GStrv) parts = g_strsplit(text, "id: publicshelf\n", 2);
	g_autofree gchar *n = NULL;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(ids); i++) {
		g_autofree gchar *own = g_strdup_printf("%sid: %s\n%s", parts[0], ids[i], parts[1]);
		g_autoptr(GError) error = NULL;

		g_assert_false(axis_books_sources_install(fx->books, own, strlen(own), "root", NULL, &error));
		g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
		assert_has(error->message, ids[i]);
		assert_has(error->message, "is kept for the sources that are built into Axis");
	}
	n = axis_test_sources_q(fx, "SELECT count(*) FROM book_source WHERE kind <> 'irc'");
	g_assert_cmpstr(n, ==, "0");
	{
		g_autofree gchar *near = g_strdup_printf("%sid: axiom-shelf.one\n%s", parts[0], parts[1]);

		(void)axis_test_sources_install(fx, near, FALSE);
	}
}

/* Spec (books): The ids that begin with "axis-" are for the definitions that
 * Axis ships.  A file with one is installed only when its text is the shipped
 * one, so that it cannot take the place of Axis's own, and the shipped one
 * is still installed and updated from its card. */
static void
test_shipped_ids(Fixture *fx, gconstpointer data)
{
	static const gchar *const ids[] = { "axis-shelf.one", "AXIS-Library-Genesis", "Axis-library-genesis", "axis-library-genesis" };
	const gchar *shipped = axis_books_sources_shipped_text("axis-library-genesis");
	g_autofree gchar *text = axis_test_sources_definition(fx->host, 20, NULL);
	g_auto(GStrv) parts = g_strsplit(text, "id: publicshelf\n", 2);
	g_autofree gchar *other_case = NULL;
	g_autofree gchar *n = NULL;
	g_autoptr(GError) error = NULL;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(ids); i++) {
		/* (The last has the id of the shipped one, and the text of another.) */
		g_autofree gchar *own = g_strdup_printf("%sid: %s\n%s", parts[0], ids[i], parts[1]);
		g_autoptr(GError) failure = NULL;

		g_assert_false(axis_books_sources_install(fx->books, own, strlen(own), "root", NULL, &failure));
		g_assert_error(failure, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
		assert_has(failure->message, ids[i]);
		assert_has(failure->message, "is kept for the definitions that come with Axis");
	}
	/* The shipped text with its id in other letters is another text. */
	other_case = g_strdup(shipped);
	{
		gchar *at = strstr(other_case, "\nid: axis-library-genesis\n");

		g_assert_nonnull(at);
		memcpy(at + 5, "AXIS", 4);
	}
	g_assert_false(axis_books_sources_install(fx->books, other_case, strlen(other_case), "root", NULL, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_clear_error(&error);
	n = axis_test_sources_q(fx, "SELECT count(*) FROM book_source WHERE kind <> 'irc'");
	g_assert_cmpstr(n, ==, "0");
	/* Axis's own text is installed, again, and from the card. */
	g_assert_true(axis_books_sources_install(fx->books, shipped, strlen(shipped), "root", NULL, &error));
	g_assert_no_error(error);
	g_assert_true(axis_books_sources_install(fx->books, shipped, strlen(shipped), "root", NULL, &error));
	g_assert_no_error(error);
	{
		g_autofree gchar *newer = g_strdup_printf("%sid: axis-library-genesis\n%s", parts[0], parts[1]);

		g_assert_false(axis_books_sources_install(fx->books, newer, strlen(newer), "root", NULL, &error));
		g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	}
	g_free(n);
	n = axis_test_sources_q(fx, "SELECT name || ' ' || version FROM book_source WHERE kind <> 'irc'");
	g_assert_cmpstr(n, ==, "Library Genesis 1");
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
	g_assert_false(axis_books_sources_set_host(fx->books, id, -1, "https://books-mirror.example/", &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_clear_error(&error);
	g_assert_true(axis_books_sources_set_host(fx->books, id, -1, "Books-Mirror.example", &error));
	g_assert_no_error(error);
	refused(fx, id, NULL, AXIS_BOOKS_ERROR_INVALID, "It needs a key (Member's key)");
	g_assert_false(axis_books_sources_set_key(fx->books, id, -1, "with a space", &error));
	g_clear_error(&error);
	g_assert_true(axis_books_sources_set_key(fx->books, id, -1, KEY, &error));
	g_assert_true(axis_books_sources_set_enabled(fx->books, id, TRUE, NULL, "root", &error));
	g_assert_no_error(error);
	set = axis_test_sources_info(fx, id);
	g_assert_true(set->enabled);
	g_assert_cmpstr(set->host, ==, "books-mirror.example");
	g_assert_true(set->key_set);
	g_assert_cmpstr(set->key_address, ==, "https://books-mirror.example/account/");
	g_assert_true(set->key_paid);
	/* Its host emptied: off. */
	g_assert_true(axis_books_sources_set_host(fx->books, id, -1, "", &error));
	emptied = axis_test_sources_info(fx, id);
	g_assert_false(emptied->enabled);
	g_assert_cmpstr(emptied->key_address, ==, NULL);

	/* Nor one whose terms do not say. */
	{
		g_auto(GStrv) at = g_strsplit(plain, "automated: permitted", 2);
		g_autofree gchar *silent = g_strconcat(at[0], "automated: not-stated", at[1], NULL);
		g_auto(GStrv) rest = g_strsplit(silent, "id: publicshelf\nname: Public Shelf", 2);
		g_autofree gchar *quiet = g_strconcat("id: quietshelf\nname: Quiet Shelf", rest[1], NULL);
		gint64 other = axis_test_sources_install(fx, quiet, FALSE);

		refused(fx, other, NULL, AXIS_BOOKS_ERROR_REFUSED, "do not say whether automated clients are permitted");
		g_assert_true(axis_books_sources_set_enabled(fx->books, other, TRUE, "Quiet Shelf", "root", &error));
		g_assert_no_error(error);
	}
	refused(fx, closed, NULL, AXIS_BOOKS_ERROR_REFUSED, "do not permit automated clients");
	refused(fx, closed, "Public Shelf", AXIS_BOOKS_ERROR_REFUSED, "by its name");
	g_assert_true(axis_books_sources_set_enabled(fx->books, closed, TRUE, "Closed Shelf", "root", &error));
	g_assert_no_error(error);
	/* The hosts of a definition are no setting. */
	g_assert_false(axis_books_sources_set_host(fx->books, closed, -1, "books-mirror.example", &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_clear_error(&error);
	g_assert_true(axis_books_sources_remove(fx->books, closed, &error));
	g_assert_false(axis_books_sources_remove(fx->books, closed, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND);
}

/* The key was given for the hosts that the definition names: another list of
 * them, or a list in place of a setting, takes it away; other changes, and a
 * host that an administrator types, do not. */
static void
test_key_and_hosts(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *hosts;	/* NULL: a setting */
		gboolean     kept;
	} steps[] = {
		{ "members.example.org", TRUE }, { "members.example.org', 'files.example.org", FALSE },
		{ "files.example.org', 'members.example.org", TRUE }, { "files.example.org", FALSE }, { NULL, FALSE }, { NULL, TRUE },
		{ "files.example.org", FALSE }
	};
	g_autofree gchar *first = axis_test_sources_definition("members.example.org", 20, "key: {label: Key}\n");
	gint64 id = axis_test_sources_install(fx, first, FALSE);
	g_autoptr(GError) error = NULL;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(steps); i++) {
		g_autofree gchar *text = axis_test_sources_definition(steps[i].hosts, 30 + i, "key: {label: Key}\n");
		g_autoptr(AxisBooksSourceInfo) info = NULL;

		g_assert_true(axis_books_sources_set_key(fx->books, id, -1, KEY, &error));
		g_assert_no_error(error);
		g_assert_cmpint(axis_test_sources_install(fx, text, FALSE), ==, id);
		info = axis_test_sources_info(fx, id);
		if (info->key_set != steps[i].kept)
			g_error("step %u: the key was %s", i, info->key_set ? "kept" : "taken away");
		if (steps[i].hosts == NULL && steps[i].kept) {
			g_autoptr(AxisBooksSourceInfo) typed = NULL;

			g_assert_true(axis_books_sources_set_host(fx->books, id, -1, "books-mirror.example", &error));
			typed = axis_test_sources_info(fx, id);
			g_assert_true(typed->key_set);
		}
	}
	refused(fx, id, NULL, AXIS_BOOKS_ERROR_INVALID, "It needs a key");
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
		" (date_trunc('day', now() AT TIME ZONE 'UTC') - interval '1 minute') AT TIME ZONE 'UTC' FROM book_source"
		" WHERE kind <> 'irc'");
	info = axis_test_sources_info(fx, id);
	g_assert_cmpuint(info->fetches_today, ==, 0);
	g_assert_cmpstr(info->trouble, ==, NULL);
	axis_test_db_exec(fx->t->db, "INSERT INTO book_source_use (source_id, kind) SELECT id, 'fetch' FROM book_source"
		" WHERE kind <> 'irc'");
	g_clear_pointer(&info, axis_books_source_info_free);
	info = axis_test_sources_info(fx, id);
	g_assert_cmpuint(info->fetches_today, ==, 1);
	assert_has(info->trouble, "Public Shelf has given its 1 file of the day: it is asked again from ");
	assert_has(info->trouble, "00:00 UTC");
	/* No book waits for it: that is on its row, and no notice. */
	assert_no_notice(fx);

	report = axis_test_sources_search(fx, book, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "waiting");
	reasons = axis_test_sources_q(fx, "SELECT reasons::text FROM book_candidate WHERE protocol = 'direct' AND NOT accepted"
		" AND NOT safety");
	assert_has(reasons, AXIS_ACQUIRE_REASON_SOURCE_WAITS);
	assert_has(reasons, "it waits: Public Shelf has given its 1 file of the day");
	text = axis_test_sources_q(fx, "SELECT outcome_text FROM book_search WHERE id = %" G_GINT64_FORMAT, report.search_id);
	assert_has(text, "is at a direct source that cannot give it now");
	/* A book waits for it, so it is a notice; it goes with the book. */
	assert_notice(fx, id, "look: The book source Public Shelf has given its 1 file of the day: it is asked again from ",
		" 1 book waits for it.");
	g_assert_cmpstr(noticed_kind, ==, "books.source_used");
	axis_test_db_exec(fx->t->db, "UPDATE book SET monitored = false");
	assert_no_notice(fx);
	axis_test_db_exec(fx->t->db, "UPDATE book SET monitored = true");
	/* Searched for again no later than the next day begins (or in an hour, in
	 * the last hour of a day), and it does not count as a search that found
	 * nothing. */
	next = axis_test_sources_q(fx, "SELECT next_search_at <= greatest((date_trunc('day', now() AT TIME ZONE 'UTC') + interval"
		" '1 day 1 minute') AT TIME ZONE 'UTC', now() + interval '61 minutes') AND searches_unfound = 0 FROM book");
	g_assert_cmpstr(next, ==, "t");
	/* Nor does a person's grab of it fetch anything. */
	{
		g_autofree gchar *candidate = axis_test_sources_q(fx, "SELECT id FROM book_candidate");
		g_autoptr(GError) error = NULL;
		AxisAcquireGrabResult result;

		g_assert_false(axis_books_grab_by_hand(fx->books, book, g_ascii_strtoll(candidate, NULL, 10), NULL, "root", NULL,
			&result, &error));
		assert_has(error->message, "file of the day");
	}
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/file/s1"), ==, 0);
	yesterday = axis_test_sources_q(fx, "SELECT count(*) FROM download");
	g_assert_cmpstr(yesterday, ==, "0");

	/* The next day it can be fetched. */
	axis_test_db_exec(fx->t->db, "UPDATE book_source_use SET used_at = used_at - interval '1 day' WHERE kind = 'fetch'");
	assert_no_notice(fx);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
}

/* The searches of the day are used up: a book whose search passes the source
 * over waits for it, and the book that had the last one does not. */
static void
test_daily_searches(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisBooksSourceLimits limits;
	gint64 book = axis_test_sources_book(fx);
	g_autofree gchar *text = axis_test_sources_definition(fx->host, 20, NULL);
	gint64 id = axis_test_sources_install(fx, text, TRUE);

	axis_test_sources_lists(fx, "");
	memset(&limits, 0, sizeof(limits));
	limits.searches_day = 1;
	limits.wait_s = -1;
	g_assert_true(axis_books_sources_set_limits(fx->books, id, -1, &limits, &error));
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "nothing_found");
	assert_no_notice(fx);
	/* (As if another book had had it.) */
	axis_test_db_exec(fx->t->db, "UPDATE book_source_use SET answered = false, book_id = book_id + 1000");
	axis_test_db_exec(fx->t->db, "DELETE FROM book_search");
	assert_no_notice(fx);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "indexer_error");
	assert_notice(fx, id, "look: The book source Public Shelf has given its 1 search of the day: it is asked again from ",
		" 1 book waits for it.");
	/* A person allows it more. */
	limits.searches_day = 2;
	g_assert_true(axis_books_sources_set_limits(fx->books, id, -1, &limits, &error));
	assert_no_notice(fx);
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
	g_assert_true(axis_books_sources_set_limits(fx->books, id, -1, &limits, &error));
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
	begun = g_get_monotonic_time();
	g_assert_cmpstr(axis_test_sources_search(fx, book, "list").outcome, ==, "listed");
	axis_test_db_exec(fx->t->db, "UPDATE book_source_use SET used_at = now() - interval '2 hours', answered = false");
	g_assert_cmpstr(axis_test_sources_search(fx, book, "list").outcome, ==, "listed");
	times = axis_test_plex_request_times(fx->site);
	g_assert_cmpuint(times->len, ==, 2);
	/* (From the start: how long each takes to arrive is the machine's.) */
	g_assert_cmpint(g_array_index(times, gint64, 1) - begun, >=, G_USEC_PER_SEC);
}

/*
 * A search does not hold up the others that wait for it: a turn that comes
 * later than half a minute from now passes the source over, with the reason
 * and the time, and does not count as a search of it.
 */
static void
test_patience(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *text = NULL;
	AxisBooksSourceLimits limits;
	gint64 book;
	gint64 id = shelf(fx, 20, &book);
	gint64 begun;

	memset(&limits, 0, sizeof(limits));
	limits.searches_minute = 1;
	limits.wait_s = 60;
	g_assert_true(axis_books_sources_set_limits(fx->books, id, -1, &limits, &error));
	g_assert_no_error(error);
	begun = g_get_monotonic_time();
	if (GPOINTER_TO_UINT(data) == 0) {
		/* The limit a minute, reached 10 seconds ago. */
		axis_test_db_exec(fx->t->db, "INSERT INTO book_source_use (source_id, kind, used_at) SELECT id, 'search', now() -"
			" interval '10 seconds' FROM book_source WHERE kind <> 'irc'");
	} else {
		/* The wait, begun 10 seconds ago by something else's request. */
		axis_test_db_exec(fx->t->db, "UPDATE book_source SET next_request_at = now() + interval '50 seconds'"
			" WHERE kind <> 'irc'");
	}
	g_assert_cmpstr(axis_test_sources_search(fx, book, "manual").outcome, ==, "indexer_error");
	g_assert_cmpint(g_get_monotonic_time() - begun, <, 20 * G_USEC_PER_SEC);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->site), ==, 0);
	text = axis_test_sources_q(fx, "SELECT outcome_text FROM book_search ORDER BY id DESC LIMIT 1");
	assert_has(text, GPOINTER_TO_UINT(data) == 0 ? "Public Shelf: has given its 1 search of this minute: it is asked again "
		"from 20" : "Public Shelf: is asked one request every 60 seconds, and its next turn is at 20");
	{
		g_autofree gchar *uses = axis_test_sources_q(fx, "SELECT count(*) FROM book_source_use");

		g_assert_cmpstr(uses, ==, GPOINTER_TO_UINT(data) == 0 ? "1" : "0");
	}
	/* A wait with which a search could not end in good time is refused. */
	limits.wait_s = 61;
	g_assert_false(axis_books_sources_set_limits(fx->books, id, -1, &limits, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
}

typedef struct
{
	Fixture *fx;
	gint64   source;
} Switch;

/* Once the search of it is counted, and so waits for its turn. */
static gpointer
switch_off_soon(gpointer user_data)
{
	const Switch *what = user_data;
	g_autoptr(GError) error = NULL;
	guint searches = 0;
	guint i;

	for (i = 0; searches == 0 && i < 3000; i++) {
		AxisBooksSourceInfo *info = NULL;

		g_usleep(10000);
		g_assert_true(axis_books_sources_get(what->fx->books, what->source, &info, &error));
		searches = info->searches_today;
		axis_books_source_info_free(info);
	}
	g_assert_true(axis_books_sources_set_enabled(what->fx->books, what->source, FALSE, NULL, "root", &error));
	g_assert_no_error(error);
	return NULL;
}

/* Answers a search once the source has another definition. */
static void
answer_changed(
	const AxisTestPlexRequest *request,
	AxisTestPlexAnswer        *answer,
	gpointer                   user_data
){
	const Switch *what = user_data;
	g_autofree gchar *newer = axis_test_sources_definition(what->fx->host, 19, NULL);
	g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub", 40000, NULL);
	g_autofree gchar *text = g_strdup_printf("{\"results\": [%s]}", result);

	axis_test_sources_install(what->fx, newer, TRUE);
	answer->status = 200;
	answer->content_type = g_strdup("application/json");
	answer->body = g_bytes_new(text, strlen(text));
}

/* A source that is switched off while a search waits for its turn is not
 * asked, and what an old definition found is not kept for the new one. */
static void
test_search_meanwhile(Fixture *fx, gconstpointer data)
{
	gboolean off = GPOINTER_TO_UINT(data) == 0;
	g_autofree gchar *text = NULL;
	g_autofree gchar *kept = NULL;
	AxisBooksSourceLimits limits;
	g_autoptr(GError) error = NULL;
	Switch what;
	GThread *thread = NULL;
	gint64 book;

	what.fx = fx;
	what.source = shelf(fx, 20, &book);
	if (off) {
		memset(&limits, 0, sizeof(limits));
		limits.wait_s = 15;
		g_assert_true(axis_books_sources_set_limits(fx->books, what.source, -1, &limits, &error));
		axis_test_db_exec(fx->t->db, "UPDATE book_source SET next_request_at = now() + interval '15 seconds'"
			" WHERE kind <> 'irc'");
		thread = g_thread_new("switch", switch_off_soon, &what);
	} else {
		axis_test_plex_clear_routes(fx->site);
		axis_test_plex_set_handler(fx->site, answer_changed, &what);
	}
	g_assert_cmpstr(axis_test_sources_search(fx, book, "manual").outcome, ==, "indexer_error");
	if (thread != NULL)
		g_thread_join(thread);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->site), ==, off ? 0 : 1);
	text = axis_test_sources_q(fx, "SELECT outcome_text FROM book_search ORDER BY id DESC LIMIT 1");
	assert_has(text, off ? "Public Shelf: was switched off or removed meanwhile" : "Public Shelf: was changed meanwhile: it has "
		"another host or another definition");
	kept = axis_test_sources_q(fx, "SELECT (SELECT count(*) FROM book_source_release) || ' ' || count(*) FILTER (WHERE answered)"
		" FROM book_source_use");
	g_assert_cmpstr(kept, ==, "0 0");
}

/* What a search's own requests wait for each other is beside that: a search
 * of three paths keeps the wait between them, and an administrator's longer
 * wait is held to what still ends in good time. */
static void
test_own_waits(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *base = axis_test_sources_definition(fx->host, 20, NULL);
	g_auto(GStrv) parts = g_strsplit(base, "  wait: 0\nsearch:\n  paths:\n", 2);
	g_autofree gchar *text = g_strconcat(parts[0], "  wait: 1\nsearch:\n  paths:\n"
		"    - {path: /a.json, response: {type: json}}\n    - {path: /b.json, response: {type: json}}\n", parts[1], NULL);
	static const gchar none[] = "{\"results\": []}";
	g_autoptr(GBytes) body = g_bytes_new_static(none, strlen(none));
	g_autoptr(GArray) times = NULL;
	g_autoptr(GError) error = NULL;
	AxisBooksSourceLimits limits;
	gint64 book = axis_test_sources_book(fx);
	gint64 id = axis_test_sources_install(fx, text, TRUE);
	gint64 begun;

	axis_test_sources_lists(fx, "");
	axis_test_plex_route_full(fx->site, "/a.json", 200, "application/json", body, NULL);
	axis_test_plex_route_full(fx->site, "/b.json", 200, "application/json", body, NULL);
	begun = g_get_monotonic_time();
	g_assert_cmpstr(axis_test_sources_search(fx, book, "manual").outcome, ==, "nothing_found");
	times = axis_test_plex_request_times(fx->site);
	g_assert_cmpuint(times->len, ==, 3);
	/* (From the start: how long each takes to arrive is the machine's.) */
	g_assert_cmpint(g_array_index(times, gint64, 1) - begun, >=, G_USEC_PER_SEC);
	g_assert_cmpint(g_array_index(times, gint64, 2) - begun, >=, 2 * G_USEC_PER_SEC);
	memset(&limits, 0, sizeof(limits));
	limits.wait_s = 31;
	g_assert_false(axis_books_sources_set_limits(fx->books, id, -1, &limits, &error));
	assert_has(error->message, "A search of Public Shelf makes 3 requests, which may wait for each other for at most 60 "
		"seconds in all: set at most 30 seconds between two requests.");
	g_clear_error(&error);
	limits.wait_s = 30;
	g_assert_true(axis_books_sources_set_limits(fx->books, id, -1, &limits, &error));
	g_assert_no_error(error);
}

/* A clock that was ahead and was corrected holds nothing up: the moment of
 * the next request is no further away than the wait, and uses dated in the
 * future count for neither limit. */
static void
test_clock(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisBooksSourceInfo) info = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *next = NULL;
	AxisBooksSourceLimits limits;
	gint64 book;
	gint64 id = shelf(fx, 1, &book);
	gint64 begun;

	memset(&limits, 0, sizeof(limits));
	limits.searches_minute = 1;
	limits.searches_day = 1;
	limits.wait_s = 2;
	g_assert_true(axis_books_sources_set_limits(fx->books, id, -1, &limits, &error));
	axis_test_db_exec(fx->t->db, "UPDATE book_source SET next_request_at = now() + interval '3 years' WHERE kind <> 'irc'");
	axis_test_db_exec(fx->t->db, "INSERT INTO book_source_use (source_id, kind, used_at, book_id, answered) SELECT s.id, k,"
		" now() + interval '3 years', b.id, true FROM book_source s, book b, unnest(ARRAY['search', 'fetch']) k");
	info = axis_test_sources_info(fx, id);
	g_assert_cmpuint(info->searches_today, ==, 0);
	g_assert_cmpuint(info->fetches_today, ==, 0);
	g_assert_cmpstr(info->trouble, ==, NULL);
	begun = g_get_monotonic_time();
	g_assert_cmpstr(axis_test_sources_search(fx, book, "list").outcome, ==, "listed");
	g_assert_cmpint(g_get_monotonic_time() - begun, >, 1900000);
	g_assert_cmpint(g_get_monotonic_time() - begun, <, 20 * G_USEC_PER_SEC);
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/search.json"), ==, 1);
	next = axis_test_sources_q(fx, "SELECT next_request_at <= now() + interval '2 seconds' FROM book_source"
		" WHERE kind <> 'irc'");
	g_assert_cmpstr(next, ==, "t");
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
	axis_test_db_exec(fx->t->db, "UPDATE book_source SET rest_until = now() - interval '1 second' WHERE kind <> 'irc'");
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
 * the source is not asked for an hour, its row says so, and "Needs attention"
 * has a notice that names it and links to its row, until it answers again. */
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
	assert_notice(fx, id, "look: The book source Public Shelf answered with a browser challenge, which Axis does not pass.",
		"Axis does not ask it again before ");
	g_assert_cmpstr(noticed_kind, ==, "books.source");
	/* The hour is over, and nothing says that it is mended. */
	axis_test_db_exec(fx->t->db, "UPDATE book_source SET rest_until = now() - interval '1 second' WHERE kind <> 'irc'");
	assert_notice(fx, id, "look: The book source Public Shelf answered with a browser challenge", "The next search asks it "
		"again.");
	if (GPOINTER_TO_UINT(data) == 0) {
		axis_test_sources_lists(fx, "");
		g_assert_cmpstr(axis_test_sources_search(fx, book, "manual").outcome, ==, "nothing_found");
	} else {
		/* Nor has a source that is off anything to say. */
		g_assert_true(axis_books_sources_set_enabled(fx->books, id, FALSE, NULL, "root", NULL));
	}
	assert_no_notice(fx);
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

	g_assert_true(axis_books_sources_set_host(fx->books, id, -1, fx->host, &error));
	g_assert_true(axis_books_sources_set_enabled(fx->books, id, TRUE, NULL, "root", &error));
	g_assert_no_error(error);
	switch (GPOINTER_TO_UINT(data)) {
	case 0:
		answers(fx, 200, "text/html", "<html><body><h1>This domain is for sale</h1></body></html>");
		break;
	case 1:
		answers(fx, 200, "application/json", "{\"status\": \"seized\"}");
		break;
	case 3:
		/* Or has no such page.  (The definition says what a 404 means of a
		 * file, and a search asks for none.) */
		answers(fx, 404, "text/html", "<html><body>Not found</body></html>");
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
	assert_notice(fx, id, "look: The book source Public Shelf: 127.0.0.1:", " Set another host for it.");
	/* The same host again is no other: the rest, and the refusal, stay. */
	g_assert_true(axis_books_sources_set_host(fx->books, id, -1, fx->host, &error));
	info = axis_test_sources_info(fx, id);
	g_assert_nonnull(info->trouble);
	g_assert_nonnull(info->refusal);
	assert_notice(fx, id, "look: The book source Public Shelf: 127.0.0.1:", " Set another host for it.");
	g_clear_pointer(&info, axis_books_source_info_free);
	/* Another host is asked at once. */
	g_assert_true(axis_books_sources_set_host(fx->books, id, -1, "books-mirror.example", &error));
	info = axis_test_sources_info(fx, id);
	g_assert_cmpstr(info->trouble, ==, NULL);
	assert_no_notice(fx);
}

/* Spec (books): What a person saved was looked at.  A key, a host or limits
 * that come from a card that showed another host or another definition than
 * the source has now are not saved, and the person is told to look again. */
static void
test_stale_form(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition(NULL, 20, "key: {label: Key}\n");
	g_autoptr(AxisBooksSourceInfo) seen = NULL;
	g_autoptr(AxisBooksSourceInfo) now = NULL;
	AxisBooksSourceLimits limits;
	gint64 id = axis_test_sources_install(fx, text, FALSE);
	gint64 looked;
	guint i;

	g_assert_true(axis_books_sources_set_host(fx->books, id, -1, "books-mirror.example", NULL));
	seen = axis_test_sources_info(fx, id);
	looked = seen->revision;
	/* Another administrator gives the source another host. */
	g_assert_true(axis_books_sources_set_host(fx->books, id, looked, "other-mirror.example", NULL));
	now = axis_test_sources_info(fx, id);
	g_assert_cmpint(now->revision, ==, looked + 1);
	memset(&limits, 0, sizeof(limits));
	limits.wait_s = -1;
	for (i = 0; i < 3; i++) {
		g_autoptr(GError) error = NULL;
		g_autofree gchar *saved = NULL;
		gboolean ok = i == 0 ? axis_books_sources_set_key(fx->books, id, looked, KEY, &error) :
			i == 1 ? axis_books_sources_set_host(fx->books, id, looked, "third-mirror.example", &error) :
			axis_books_sources_set_limits(fx->books, id, looked, &limits, &error);

		g_assert_false(ok);
		g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_REFUSED);
		assert_has(error->message, "Public Shelf was changed since you opened this page");
		assert_has(error->message, "Look at its card again");
		saved = axis_test_sources_q(fx, "SELECT (secret IS NOT NULL)::text || ' ' || host FROM book_source"
			" WHERE kind <> 'irc'");
		g_assert_cmpstr(saved, ==, "false other-mirror.example");
	}
	/* What was looked at last is saved. */
	g_assert_true(axis_books_sources_set_key(fx->books, id, looked + 1, KEY, NULL));
	g_assert_true(axis_books_sources_set_limits(fx->books, id, looked + 1, &limits, NULL));
}

/*
 * Spec (books): No host.  An administrator switches on Library Genesis while
 * its host is not set: it stays off, and its row says to set its host first.
 * As Axis ships it, it is not even installed.
 */
static void
test_no_host(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) shipped = NULL;
	g_autoptr(GPtrArray) after = NULL;
	g_autoptr(GPtrArray) none = NULL;
	g_autoptr(AxisBooksSourceInfo) info = NULL;
	g_autoptr(GError) error = NULL;
	const AxisBooksSourceInfo *offered = NULL;
	const gchar *text = axis_books_sources_shipped_text("axis-library-genesis");
	gint64 id;
	guint i;

	g_assert_true(axis_books_sources_list(fx->books, &none, &error));
	g_assert_cmpuint(none->len, ==, 0);
	g_assert_true(axis_books_sources_list_shipped(fx->books, &shipped, &error));
	g_assert_no_error(error);
	for (i = 0; i < shipped->len; i++) {
		if (strcmp(((const AxisBooksSourceInfo *)g_ptr_array_index(shipped, i))->definition_id, "axis-library-genesis") == 0)
			offered = g_ptr_array_index(shipped, i);
	}
	g_assert_nonnull(offered);
	g_assert_cmpint(offered->id, ==, 0);
	g_assert_false(offered->enabled);
	g_assert_cmpstr(offered->name, ==, "Library Genesis");
	g_assert_true(offered->host_setting);
	g_assert_cmpstr(offered->hosts, ==, "");
	id = axis_test_sources_install(fx, text, FALSE);
	refused(fx, id, "Library Genesis", AXIS_BOOKS_ERROR_INVALID, "Set the host of Library Genesis first");
	info = axis_test_sources_info(fx, id);
	assert_has(info->needs, "Its host is not set. Set the host of Library Genesis first");
	assert_has(info->host_help, "/index.php?req=");
	g_assert_cmpint(info->shipped_version, ==, info->version);
	g_assert_false(info->newer);
	g_assert_true(axis_books_sources_list_shipped(fx->books, &after, &error));
	g_assert_cmpuint(after->len, ==, shipped->len - 1);
	/* And with one, only for a person who confirms it by its name, since its
	 * terms say nothing. */
	g_assert_true(axis_books_sources_set_host(fx->books, id, -1, "books-mirror.example", &error));
	refused(fx, id, NULL, AXIS_BOOKS_ERROR_REFUSED, "The terms of Library Genesis do not say");
	g_assert_true(axis_books_sources_set_enabled(fx->books, id, TRUE, "Library Genesis", "root", &error));
	g_assert_no_error(error);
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
	/* That is on its row; nobody has to do anything. */
	assert_no_notice(fx);
}

/* An answer that was only too slow has the source rest for ten minutes, one that
 * broke off or a host that is not reached for an hour. */
static void
test_slow_is_no_hour(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		AxisHttpError code;
		guint         status;	/* 200: it began to answer */
		gint64        rest_s;
	} cases[] = {
		{ AXIS_HTTP_ERROR_TIMEOUT, 200, 600 }, { AXIS_HTTP_ERROR_TIMEOUT, 0, 600 },
		{ AXIS_HTTP_ERROR_FAILED, 200, 3600 }, { AXIS_HTTP_ERROR_FAILED, 0, 3600 }
	};
	static const AxisBooksAskFor asked[] = { AXIS_BOOKS_ASK_SEARCH, AXIS_BOOKS_ASK_STEP, AXIS_BOOKS_ASK_FILE };
	g_autofree gchar *text = axis_test_sources_definition(fx->host, 20, NULL);
	g_autoptr(GPtrArray) sources = NULL;
	g_autoptr(GError) error = NULL;
	guint i;
	guint k;

	(void)axis_test_sources_install(fx, text, TRUE);
	g_assert_true(axis_books_source_load(fx->books, "true", NULL, &sources, &error));
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		for (k = 0; k < G_N_ELEMENTS(asked); k++) {
			g_autoptr(GError) failure = g_error_new_literal(AXIS_HTTP_ERROR, (gint)cases[i].code, "it said so");
			AxisHttpResponse response;
			AxisBooksSourceFault fault;

			memset(&response, 0, sizeof(response));
			memset(&fault, 0, sizeof(fault));
			response.status = cases[i].status;
			axis_books_source_fault_of(g_ptr_array_index(sources, 0), fx->host, &response, failure, asked[k], FALSE, FALSE,
				&fault);
			g_assert_cmpstr(fault.reason, ==, "no_answer");
			g_assert_cmpint(fault.rest_s, ==, cases[i].rest_s);
			axis_books_source_fault_clear(&fault);
		}
	}
}

/* A rest in force gives way to a longer one alone, and one without an end to
 * nothing but a person's act; nor does an answer of the host that a source had
 * before say anything of the one it has now. */
static void
test_longest_rest(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *reason;
		gint64       rest_s;	/* 0: without an end */
		const gchar *then;
	} steps[] = {
		{ "asked", 7200, "asked" }, { "challenge", 3600, "asked" }, { "quota", 64800, "quota" }, { "no_answer", 3600, "quota" },
		{ "key", 0, "key" }, { "quota", 64800, "key" }, { "key", 0, "key" }
	};
	g_autofree gchar *text = axis_test_sources_definition(NULL, 20, "key: {label: Key}\n");
	g_autoptr(GPtrArray) sources = NULL;
	g_autoptr(GPtrArray) again = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *rest = NULL;
	AxisBooksSourceFault fault;
	gint64 id = axis_test_sources_install(fx, text, FALSE);
	guint i;

	g_assert_true(axis_books_sources_set_host(fx->books, id, -1, "books-mirror.example", &error));
	g_assert_true(axis_books_source_load(fx->books, "true", NULL, &sources, &error));
	for (i = 0; i < G_N_ELEMENTS(steps); i++) {
		g_autofree gchar *now = NULL;
		g_autofree gchar *expected = g_strdup_printf("%s It said %s.", steps[i].then, steps[i].then);

		memset(&fault, 0, sizeof(fault));
		fault.reason = steps[i].reason;
		fault.rest_s = steps[i].rest_s;
		fault.text = g_strdup_printf("It said %s.", steps[i].reason);
		g_assert_true(axis_books_source_note(fx->books, g_ptr_array_index(sources, 0), &fault, &error));
		axis_books_source_fault_clear(&fault);
		now = axis_test_sources_q(fx, "SELECT rest_reason || ' ' || refusal FROM book_source WHERE kind <> 'irc'");
		g_assert_cmpstr(now, ==, expected);
	}
	/* Its key set again, and another host: what the old one said is late. */
	g_assert_true(axis_books_sources_set_key(fx->books, id, -1, KEY, &error));
	g_assert_true(axis_books_sources_set_host(fx->books, id, -1, "other-mirror.example", &error));
	memset(&fault, 0, sizeof(fault));
	fault.reason = "not_itself";
	fault.rest_s = 3600;
	fault.text = g_strdup("It may be parked.");
	g_assert_true(axis_books_source_note(fx->books, g_ptr_array_index(sources, 0), &fault, &error));
	rest = axis_test_sources_q(fx, "SELECT coalesce(rest_reason, 'none') FROM book_source WHERE kind <> 'irc'");
	g_assert_cmpstr(rest, ==, "none");
	g_assert_true(axis_books_source_load(fx->books, "true", NULL, &again, &error));
	g_assert_true(axis_books_source_note(fx->books, g_ptr_array_index(again, 0), &fault, &error));
	axis_books_source_fault_clear(&fault);
	g_free(rest);
	rest = axis_test_sources_q(fx, "SELECT rest_reason FROM book_source WHERE kind <> 'irc'");
	g_assert_cmpstr(rest, ==, "not_itself");
}

/* The last download of the day was given, and then the file does not come:
 * the source rests until its quota renews, not for the hour of the second. */
static void
test_quota_then_fails(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition(fx->host, 20, "quota: {left: account.left, renews: 18}\n");
	g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub", 40000, NULL);
	static const gchar last[] = "{\"link\": \"/files/s1\", \"account\": {\"left\": 0}}";
	g_autoptr(GBytes) link = g_bytes_new_static(last, strlen(last));
	g_autoptr(GBytes) none = g_bytes_new_static("", 0);
	g_autofree gchar *rest = NULL;
	gint64 book = axis_test_sources_book(fx);

	axis_test_sources_install(fx, text, TRUE);
	axis_test_sources_lists(fx, result);
	axis_test_plex_route_full(fx->site, "/file/s1", 200, "application/json", link, NULL);
	axis_test_plex_route_full(fx->site, "/files/s1", 502, "text/plain", none, NULL);
	axis_test_sources_start_queue(fx);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	axis_test_sources_settle(fx);
	rest = axis_test_sources_q(fx, "SELECT rest_reason || ' ' || quota_left || ' ' || (rest_until > now() + interval '17 hours')"
		" || ' ' || refusal FROM book_source WHERE kind <> 'irc'");
	g_assert_cmpstr(rest, ==, "quota 0 true Public Shelf has no downloads left.");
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
	rest = axis_test_sources_q(fx, "SELECT rest_reason FROM book_source WHERE kind <> 'irc'");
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

	g_assert_true(axis_books_sources_set_key(fx->books, id, -1, KEY, &error));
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
		assert_no_notice(fx);
		g_assert_cmpstr(axis_test_sources_search(fx, book, "manual").outcome, ==, "waiting");
		g_assert_cmpuint(axis_test_plex_count(fx->site, "/file/s1"), ==, 1);
		assert_notice(fx, id, "look: The book source Public Shelf has no downloads left. It is not asked again before ",
			" 1 book waits for it.");
		break;
	default:
		stopped = axis_test_sources_info(fx, id);
		assert_has(stopped->trouble, "Public Shelf refused its key. It takes the key of a paid membership.");
		assert_has(stopped->trouble, "until its key is set again");
		assert_lacks(stopped->trouble, KEY);
		g_assert_cmpint(stopped->trouble_until_us, ==, 0);
		assert_notice(fx, id, "waiting: The book source Public Shelf refused its key.", "until you set its key again.");
		/* Another host does not mend it, another key does. */
		g_assert_true(axis_books_sources_set_key(fx->books, id, -1, KEY "-new", &error));
		again = axis_test_sources_info(fx, id);
		g_assert_true(again->enabled);
		g_assert_cmpstr(again->trouble, ==, NULL);
		assert_no_notice(fx);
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
	/* (It was not itself a while ago, and is searched for nothing: only a file
	 * that it gives says that it is mended.) */
	{
		g_autofree gchar *sql = g_strdup_printf("UPDATE book_source SET rest_reason = 'not_itself', rest_until = now() - interval"
			" '1 minute', refusal = 'It may be parked.' WHERE id = %" G_GINT64_FORMAT, desk);

		axis_test_db_exec(fx->t->db, sql);
	}
	assert_notice(fx, desk, "look: The book source Member Desk: It may be parked.", "The next search asks it again.");
	axis_test_sources_start_queue(fx);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	axis_test_sources_settle(fx);
	assert_no_notice(fx);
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

/* ── Library Genesis ────────────────────────────────────────────── */

/* A page of tests/fixtures/sources, with @md5 and @size in their places. */
static gchar *
lg_page(
	const gchar *name,
	const gchar *md5,
	const gchar *size
){
	g_autofree gchar *path = g_build_filename("tests/fixtures/sources", name, NULL);
	g_autoptr(GString) page = g_string_new(NULL);
	g_autofree gchar *text = NULL;
	g_autoptr(GError) error = NULL;

	g_file_get_contents(path, &text, NULL, &error);
	g_assert_no_error(error);
	g_string_append(page, text);
	g_string_replace(page, "@MD5@", md5, 0);
	g_string_replace(page, "@SIZE@", size, 0);
	return g_string_free(g_steal_pointer(&page), FALSE);
}

/* The definitions that Axis ships are usable, name themselves as their files
 * do, state a version, and leave the host of a source whose domains move to a
 * setting without a default: no address of one is in them. */
static void
test_shipped(void)
{
	static const gchar *const ids[] = { "axis-library-genesis" };
	guint i;

	for (i = 0; i < G_N_ELEMENTS(ids); i++) {
		const gchar *text = axis_books_sources_shipped_text(ids[i]);
		g_autofree gchar *needs = NULL;
		g_autoptr(AxisDefSource) source = NULL;

		g_assert_nonnull(text);
		source = load(text, &needs);
		g_assert_cmpstr(needs, ==, NULL);
		g_assert_cmpstr(source->def->id, ==, ids[i]);
		g_assert_cmpint(source->def->version, >=, 1);
		g_assert_true(source->host_setting);
		g_assert_cmpuint(source->hosts->len, ==, 0);
		g_assert_nonnull(source->host_help);
		g_assert_cmpstr(source->terms_address, ==, NULL);
		g_assert_cmpint(source->terms, ==, AXIS_DEF_SOURCE_NOT_STATED);
		/* (Its help says "between https:// and the next slash", and no
		 * more of one.  The one address in it is that of a page which shows
		 * what answers, and that is no host of the source's.) */
		g_assert_cmpstr(source->host_status, ==, "https://open-slum.org/");
		assert_has(source->host_status_says, "shows as UP");
		g_assert_false(g_regex_match_simple("https?://(?!open-slum\\.org/\")[a-z0-9]", text, G_REGEX_CASELESS, 0));
		/* Within a definition's own bounds. */
		g_assert_cmpuint(source->wait_s, <=, axis_def_source_longest_wait(source));
	}
	g_assert_null(axis_books_sources_shipped_text("axis-other"));
	g_assert_null(axis_books_sources_shipped_text(NULL));
}

/* A search's page has half a minute, and a page on the way to a file two
 * minutes, since a download page took more than 40 seconds: they are not
 * the other's, and a page has the whole of its time to begin while a file's
 * server may be silent for a minute at most. */
static void
test_deadlines(void)
{
	AxisBooksSourceTuning tuning;
	guint timeout = 0;
	guint idle = 0;

	memset(&tuning, 0, sizeof(tuning));
	axis_books_source_deadlines(AXIS_BOOKS_ASK_SEARCH, &tuning, &timeout, &idle);
	g_assert_cmpuint(timeout, ==, 30000);
	g_assert_cmpuint(idle, ==, 30000);
	axis_books_source_deadlines(AXIS_BOOKS_ASK_STEP, &tuning, &timeout, &idle);
	g_assert_cmpuint(timeout, ==, 120000);
	g_assert_cmpuint(idle, ==, 120000);
	axis_books_source_deadlines(AXIS_BOOKS_ASK_FILE, &tuning, &timeout, &idle);
	g_assert_cmpuint(timeout, ==, 30 * 60 * 1000);
	g_assert_cmpuint(idle, ==, 60000);
	/* What a test sets holds for every page, and the idle one for each. */
	tuning.page_ms = 5000;
	tuning.file_ms = 10000;
	tuning.idle_ms = 3000;
	axis_books_source_deadlines(AXIS_BOOKS_ASK_STEP, &tuning, &timeout, &idle);
	g_assert_cmpuint(timeout, ==, 5000);
	g_assert_cmpuint(idle, ==, 3000);
	axis_books_source_deadlines(AXIS_BOOKS_ASK_FILE, &tuning, &timeout, &idle);
	g_assert_cmpuint(timeout, ==, 10000);
	g_assert_cmpuint(idle, ==, 3000);
}

/* What a definition shows of itself is text of its own: what only steers the
 * direction of it, or hides in it, is left out. */
static void
test_definition_marks(void)
{
	g_autofree gchar *plain = axis_test_sources_definition("shelf.example.org", 20, NULL);
	g_auto(GStrv) parts = g_strsplit(plain, "name: Public Shelf", 2);
	g_autofree gchar *text = g_strconcat(parts[0], "name: \"Pub\xE2\x80\xAElic\xE2\x80\x8B Shelf\xC2\x85\"", parts[1], NULL);
	g_autofree gchar *needs = NULL;
	g_autoptr(AxisDefSource) source = load(text, &needs);

	g_assert_nonnull(source);
	g_assert_cmpstr(source->def->name, ==, "Public Shelf");
}

/* What the definition asks of a search and reads of a page of the site's
 * shape, and what it takes for "nothing found". */
static void
test_lg_search(void)
{
	static const struct
	{
		const gchar *title;
		const gchar *authors;
		gint         year;
		const gchar *language;
		const gchar *format;
		const gchar *md5;
		const gchar *isbn;
	} rows[] = {
		{ "The Saltmere Ledger", "Ann Example; Bo Sample", 2019, "English", "epub", "0123456789abcdef0123456789abcdef",
		  "9780000000026" },
		{ "The Saltmere Tides", "Ann Example", 2021, "English", "pdf", "1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a", NULL },
		/* (Five cells: neither its pages nor its size is taken for an
		 * author.) */
		{ "The Saltmere Ledger", NULL, 0, NULL, "mobi", "2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b", NULL },
		{ "Saltmere #1", "Example A", 1973, "English", "cbr", "3c3c3c3c3c3c3c3c3c3c3c3c3c3c3c3c", NULL }
	};
	static const struct
	{
		const gchar    *page;
		AxisDefVerdict  verdict;
	} empty[] = {
		{ "<form id=formlibgen></form><table id=\"tablelibgen\"><thead><tr><th>ID</th></tr></thead><tbody></tbody></table>",
		  AXIS_DEF_ANSWER_READ },
		{ "<ul class=\"nav\"><li><a class=\"nav-link active\" href=\"/index.php?req=a&curtab=f\">Files <span class=\"badge "
		  "badge-primary\">0</span></a></li></ul>", AXIS_DEF_ANSWER_READ },
		/* Ten files, and no table of them; none of something else; and no
		 * page of the site's. */
		{ "<ul class=\"nav\"><li><a class=\"nav-link active\" href=\"/index.php?req=a&curtab=f\">Files <span class=\"badge "
		  "badge-primary\">10</span></a></li></ul>", AXIS_DEF_ANSWER_DRIFT },
		{ "<ul class=\"nav\"><li><a class=\"nav-link active\" href=\"/index.php?req=a&curtab=a\">Authors <span class=\"badge "
		  "badge-primary\">0</span></a></li></ul>", AXIS_DEF_ANSWER_DRIFT },
		{ "<html><body><h1>This domain is for sale</h1></body></html>", AXIS_DEF_ANSWER_DRIFT },
		{ "", AXIS_DEF_ANSWER_DRIFT }
	};
	g_autofree gchar *page = lg_page("library-genesis-search.html", "0123456789ABCDEF0123456789abcdef", "676 kB");
	g_autofree gchar *needs = NULL;
	g_autofree gchar *problem = NULL;
	g_autoptr(AxisDefSource) source = load(axis_books_sources_shipped_text("axis-library-genesis"), &needs);
	g_autoptr(AxisDefSourceSearch) search = NULL;
	g_autoptr(AxisDefSourceSearch) without = NULL;
	g_autoptr(GPtrArray) results = g_ptr_array_new_with_free_func((GDestroyNotify)axis_def_source_result_free);
	AxisDefSourceSite site;
	AxisDefMeaning means;
	guint i;

	memset(&site, 0, sizeof(site));
	site.source = source;
	site.host = "books-mirror.example";
	search = axis_def_source_search_new(&site, "Saltmere: Ashes & Ann's Half-Light - ", "Ann Example", "9780000000026",
		&problem);
	g_assert_cmpstr(problem, ==, NULL);
	g_assert_cmpuint(axis_def_source_search_n_requests(search), ==, 2);
	g_assert_cmpstr(axis_def_source_search_path(search, 0), ==, "/index.php?req=Ann+Example+Saltmere+Ashes+Ann%27s+"
		"Half-Light&res=50&topics%5B%5D=l&topics%5B%5D=f&topics%5B%5D=r");
	g_assert_cmpstr(axis_def_source_search_path(search, 1), ==, "/index.php?req=9780000000026&res=50&topics%5B%5D=l"
		"&topics%5B%5D=f&topics%5B%5D=r");
	/* Without an ISBN, by the title alone. */
	without = axis_def_source_search_new(&site, "The Saltmere Ledger", "Ann Example", NULL, &problem);
	g_assert_cmpstr(axis_def_source_search_path(without, 1), ==, "/index.php?req=The+Saltmere+Ledger&res=50&topics%5B%5D=l"
		"&topics%5B%5D=f&topics%5B%5D=r");

	g_assert_cmpint(axis_def_source_search_read(search, 0, page, strlen(page), results, &means, &problem), ==,
		AXIS_DEF_ANSWER_READ);
	g_assert_cmpuint(results->len, ==, G_N_ELEMENTS(rows));
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		AxisDefSourceResult *result = g_ptr_array_index(results, i);

		g_assert_cmpstr(result->title, ==, rows[i].title);
		g_assert_cmpstr(result->authors, ==, rows[i].authors);
		g_assert_cmpint(result->year, ==, rows[i].year);
		g_assert_cmpstr(result->language, ==, rows[i].language);
		g_assert_cmpstr(result->format, ==, rows[i].format);
		g_assert_cmpstr(result->md5, ==, rows[i].md5);
		g_assert_cmpstr(result->isbn, ==, rows[i].isbn);
		g_assert_cmpint(result->size_bytes, >, 500000);
		/* The comic is no book that Axis takes. */
		g_assert_cmpint(axis_books_source_take_result(result), ==, i < 3);
	}
	g_ptr_array_set_size(results, 0);
	for (i = 0; i < G_N_ELEMENTS(empty); i++) {
		g_clear_pointer(&problem, g_free);
		if (axis_def_source_search_read(search, 0, empty[i].page, strlen(empty[i].page), results, &means, &problem) !=
		    empty[i].verdict)
			g_error("page %u: %s", i, problem != NULL ? problem : "read");
		g_assert_cmpuint(results->len, ==, 0);
	}
}

/* A book of two editions lists the ISBNs of both beside its title: the one
 * that was asked for is kept when it is there, else the first. */
static void
test_lg_isbns(void)
{
	static const struct
	{
		const gchar *asked;	/* nullable */
		const gchar *kept;
	} cases[] = {
		{ "9781111111113", "9781111111113" }, { "1111111111", "9781111111113" }, { "9780000000019", "9780000000019" },
		{ "9782222222222", "9780000000019" }, { NULL, "9780000000019" }
	};
	g_autoptr(GString) page = g_string_new(NULL);
	g_autofree gchar *needs = NULL;
	g_autoptr(AxisDefSource) source = load(axis_books_sources_shipped_text("axis-library-genesis"), &needs);
	g_autofree gchar *plain = lg_page("library-genesis-search.html", "0123456789ABCDEF0123456789abcdef", "676 kB");
	guint i;

	g_string_append(page, plain);
	g_assert_cmpuint(g_string_replace(page, "9780000000026; 0000000019", "9780000000019; 0000000019; 9781111111113; 1111111111",
		0), ==, 1);
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autoptr(AxisDefSourceSearch) search = NULL;
		g_autoptr(GPtrArray) results = g_ptr_array_new_with_free_func((GDestroyNotify)axis_def_source_result_free);
		g_autofree gchar *problem = NULL;
		AxisDefSourceSite site;
		AxisDefMeaning means;

		memset(&site, 0, sizeof(site));
		site.source = source;
		site.host = "books-mirror.example";
		search = axis_def_source_search_new(&site, "The Saltmere Ledger", "Ann Example", cases[i].asked, &problem);
		g_assert_cmpint(axis_def_source_search_read(search, 0, page->str, page->len, results, &means, &problem), ==,
			AXIS_DEF_ANSWER_READ);
		g_assert_cmpuint(results->len, >, 0);
		g_assert_cmpstr(((AxisDefSourceResult *)g_ptr_array_index(results, 0))->isbn, ==, cases[i].kept);
	}
}

/*
 * Spec (books): From Library Genesis.  It lists an EPUB of the book with its
 * MD5.  The release is grabbed and fetched from its own download pages: the
 * page, whose link answers with a redirect to a file server of another name,
 * which gets nothing of Axis's.  The file is kept only when its MD5 is the one
 * listed (1).  And what is never taken for the site: an empty download page
 * (2), a page where the redirect should be (3), and a file server that sends
 * Axis on (4).  A download page that says that the site has no such file (5)
 * is the release's own: the source is not at fault and does not rest.
 */
static void
test_lg_own_pages(Fixture *fx, gconstpointer data)
{
	guint n = GPOINTER_TO_UINT(data);
	g_autoptr(GBytes) file = axis_test_sources_epub();
	g_autofree gchar *right = axis_test_sources_md5(file);
	const gchar *md5 = n == 1 ? "0123456789abcdef0123456789abcdef" : right;
	g_autofree gchar *size = g_strdup_printf("%" G_GSIZE_FORMAT " B", g_bytes_get_size(file));
	g_autofree gchar *listed = lg_page("library-genesis-search.html", md5, size);
	/* (The site's own words for a file that it does not have: an alert, on a page that answers 200.) */
	g_autofree gchar *download = n == 2 ? g_strdup("") : n == 5 ? g_strdup("<html><body><div class=\"alert alert-danger\" "
		"role=\"alert\">File not found in DB</div></body></html>") : lg_page("library-genesis-download.html", md5, size);
	g_autoptr(GBytes) search_page = g_bytes_new(listed, strlen(listed));
	g_autoptr(GBytes) download_page = g_bytes_new(download, strlen(download));
	g_autoptr(GBytes) nothing = g_bytes_new_static("", 0);
	g_autoptr(GBytes) page = g_bytes_new_static("<html><body>Too busy</body></html>", 34);
	AxisTestPlex *server = axis_test_plex_new_tls("tests/fixtures/compat/tls/cert.pem", "tests/fixtures/compat/tls/key.pem");
	g_autofree gchar *file_host = g_strdup_printf("127.0.0.1:%u", axis_test_plex_port(server));
	g_autofree gchar *at = g_strdup_printf("https://%s/kept/%s?t=1", file_host, md5);
	g_autofree gchar *path = g_strdup_printf("/kept/%s", md5);
	const gchar *to_file[] = { "Location", at, NULL };
	const gchar *further[] = { "Location", "/kept/elsewhere", NULL };
	g_autofree gchar *asked = NULL;
	g_autofree gchar *release = NULL;
	g_autoptr(GError) error = NULL;
	gint64 book = axis_test_sources_book(fx);
	gint64 id = axis_test_sources_install(fx, axis_books_sources_shipped_text("axis-library-genesis"), FALSE);

	g_assert_true(axis_books_sources_set_host(fx->books, id, -1, fx->host, &error));
	g_assert_true(axis_books_sources_set_enabled(fx->books, id, TRUE, "Library Genesis", "root", &error));
	g_assert_no_error(error);
	/* (Its wait is five seconds between two requests: not in a test.) */
	{
		g_autofree gchar *quick = NULL;
		g_auto(GStrv) parts = g_strsplit(axis_books_sources_shipped_text("axis-library-genesis"), "\n  wait: 5\n", 2);

		g_assert_nonnull(parts[1]);
		quick = g_strconcat(parts[0], "\n  wait: 0\n", parts[1], NULL);
		/* (A file may not take the id of a shipped definition: the row is changed.) */
		{
			g_autofree gchar *sql = g_strdup_printf("UPDATE book_source SET definition = $axis$%s$axis$"
				" WHERE kind <> 'irc'", quick);

			axis_test_db_exec(fx->t->db, sql);
		}
		g_assert_true(axis_books_sources_set_enabled(fx->books, id, TRUE, "Library Genesis", "root", &error));
		g_assert_no_error(error);
	}
	axis_test_plex_route_full(fx->site, "/index.php", 200, "text/html; charset=UTF-8", search_page, NULL);
	axis_test_plex_route_full(fx->site, "/ads.php", 200, "text/html; charset=UTF-8", download_page, NULL);
	if (n == 3)
		axis_test_plex_route_full(fx->site, "/get.php", 200, "text/html; charset=UTF-8", page, NULL);
	else
		axis_test_plex_route_full(fx->site, "/get.php", 307, "text/html; charset=UTF-8", nothing, to_file);
	/* (Sent on within the file server itself, where the file is.) */
	axis_test_plex_route_full(server, "/kept/elsewhere", 200, "application/octet-stream", file, NULL);
	if (n == 4)
		axis_test_plex_route_full(server, path, 302, "text/html", nothing, further);
	else
		axis_test_plex_route_full(server, path, 200, "application/octet-stream", file, NULL);
	axis_test_sources_start_queue(fx);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	/* Asked twice, by words and by ISBN, and each file is listed once. */
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/index.php"), ==, 2);
	{
		g_autofree gchar *found = axis_test_sources_q(fx, "SELECT string_agg(format || ' ' || coalesce(authors, '-'), ', ' ORDER BY id)"
			" FROM book_source_release");

		g_assert_cmpstr(found, ==, "epub Ann Example; Bo Sample, pdf Ann Example, mobi -");
	}
	release = axis_test_sources_q(fx, "SELECT release_name FROM book_grab");
	assert_has(release, "Ann Example - The Saltmere Ledger (2019) [en] (epub) [axis-library-genesis ");
	axis_test_sources_settle(fx);
	asked = axis_test_plex_transcript(fx->site);
	assert_has(asked, "/ads.php?md5=");
	assert_lacks(asked, "Referer");
	assert_lacks(asked, "Cookie");
	if (n == 2 || n == 5) {
		g_assert_cmpuint(axis_test_plex_count(fx->site, "/get.php"), ==, 0);
	} else {
		assert_has(asked, "&key=MADEUPKEY7QX2");
		g_assert_cmpuint(axis_test_plex_count(fx->site, "/get.php"), ==, 1);
	}
	g_assert_cmpuint(axis_test_plex_n_requests(server), ==, n == 2 || n == 3 || n == 5 ? 0 : 1);
	if (n != 2 && n != 3 && n != 5) {
		g_autofree gchar *there = axis_test_plex_transcript(server);

		assert_has(there, "/kept/");
		assert_has(there, "Axis");
		assert_lacks(there, "Accept:");
		assert_lacks(there, "Referer");
		assert_lacks(there, "Cookie");
		assert_lacks(there, fx->host);
	}
	{
		static const gchar *const ends[] = { "fetched - - -", "failed release false 1", "failed source true 0",
			"failed source true 0", "failed source true 0", "failed release false 1" };
		static const gchar *const rests[] = { "none", "none", "not_itself", "not_itself", "no_answer", "none" };
		g_autofree gchar *how = axis_test_sources_q(fx, "SELECT CASE WHEN state = 'fetched' THEN 'fetched - - -' ELSE state || ' ' ||"
			" fault || ' ' || counted || ' ' || (SELECT count(*) FROM book_blocklist) END FROM book_source_fetch");
		g_autofree gchar *rest = axis_test_sources_q(fx, "SELECT coalesce(rest_reason, 'none') FROM book_source"
			" WHERE kind <> 'irc'");

		g_assert_cmpstr(how, ==, ends[n]);
		g_assert_cmpstr(rest, ==, rests[n]);
	}
	if (n == 2 || n == 3)
		assert_notice(fx, id, "look: The book source Library Genesis: 127.0.0.1:", "does not answer as Library Genesis does, and "
			"may be parked or seized. Set another host for it.");
	axis_test_plex_free(server);
}

/* ── Two ways to a file ─────────────────────────────────────────── */

/* The definition of "Member Desk", which fetches by an MD5 at the stand-in
 * and allows @fetches a day. */
static gchar *
desk_definition(
	Fixture *fx,
	guint    fetches
){
	return g_strdup_printf("id: memberdesk\nname: Member Desk\nsource: books\nkind: members\n"
		"terms: {automated: route, address: /faq}\nhosts: ['%s']\nlimits: {wait: 0, fetches: {minute: 60, day: %u}}\n"
		"takes: md5\nfetch:\n"
		"  - path: /api/fast.json\n    inputs: {md5: '{{ .Result.md5 }}'}\n    response: {type: json}\n"
		"    expect: download_url\n    read: {url: {selector: download_url}}\n"
		"  - {address: url, any-host: true}\n"
		"answers:\n  - {status: 404, means: file-unknown}\n", fx->host, fetches);
}

static void
desk_answers(
	Fixture     *fx,
	guint        status,
	const gchar *text
){
	g_autoptr(GBytes) body = g_bytes_new(text, strlen(text));

	axis_test_plex_route_full(fx->site, "/api/fast.json", status, "application/json", body, NULL);
}

static void
assert_q(
	Fixture     *fx,
	const gchar *sql,
	const gchar *expected
){
	g_autofree gchar *got = axis_test_db_query(fx->t->db, sql);

	if (g_strcmp0(got, expected) != 0)
		g_error("%s\n  gave: %s\n  expected: %s", sql, got != NULL ? got : "(null)", expected);
}

/*
 * A source that takes an MD5 does not have the file, and the one that listed
 * it has given its files of the day.  The searches run by themselves, as in
 * the daemon: the first source is asked once and not once more, nothing is
 * blocklisted, and the release waits for the source that it can still come
 * from, which is the one that is named.
 */
static void
test_md5_once(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *desk = desk_definition(fx, 25);
	g_autofree gchar *text = axis_test_sources_definition(fx->host, 1, NULL);
	g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub", 40000,
		"00000000000000000000000000000001");
	g_autofree gchar *message = NULL;
	g_autofree gchar *reasons = NULL;
	g_autoptr(GError) error = NULL;
	AxisAcquireGrabResult grabbed;
	g_autofree gchar *candidate = NULL;
	gint64 book = axis_test_sources_book(fx);
	guint i;

	axis_test_sources_install(fx, text, TRUE);
	axis_test_db_exec(fx->t->db, "INSERT INTO book_source_use (source_id, kind) SELECT id, 'fetch' FROM book_source"
		" WHERE kind <> 'irc'");
	axis_test_sources_install(fx, desk, TRUE);
	axis_test_sources_lists(fx, result);
	desk_answers(fx, 404, "{}");
	axis_test_sources_start_queue_searching(fx);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	for (i = 0; i < 12; i++) {
		axis_test_sources_settle(fx);
		g_assert_true(axis_test_wait_query(fx->t->db, "SELECT count(*) FROM job WHERE kind = '" AXIS_BOOKS_SEARCH_KIND "'"
			" AND (state = 'running' OR (state = 'queued' AND run_at <= now()))", "0", 30000));
	}
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/api/fast.json"), ==, 1);
	assert_q(fx, "SELECT count(*) FROM book_source_fetch", "1");
	assert_q(fx, "SELECT count(*) FROM book_blocklist", "0");
	/* The search that the failure queued ran, and waits. */
	assert_q(fx, "SELECT cause || ' ' || outcome FROM book_search ORDER BY id DESC LIMIT 1", "retry waiting");
	message = axis_test_sources_q(fx, "SELECT fault || ' ' || counted || ': ' || message FROM book_source_fetch");
	if (!g_str_has_prefix(message, "source false: Public Shelf has given its 1 file of the day: it is asked again from ") ||
	    !g_str_has_suffix(message, " UTC. Member Desk does not have the file."))
		g_error("the fetch said: %s", message);
	assert_q(fx, "SELECT s.name || ' ' || w.fault || ': ' || w.message FROM book_source_way w JOIN book_source s"
		" ON s.id = w.source_id", "Member Desk release: Member Desk does not have the file.");
	reasons = axis_test_sources_q(fx, "SELECT reasons::text FROM book_candidate ORDER BY id DESC LIMIT 1");
	assert_has(reasons, "it waits: Public Shelf has given its 1 file of the day");
	/* An hour later, and by hand: that way is still no way to this file. */
	axis_test_db_exec(fx->t->db, "UPDATE book_source_fetch SET finished_at = finished_at - interval '2 hours'");
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "waiting");
	candidate = axis_test_sources_q(fx, "SELECT id FROM book_candidate ORDER BY id DESC LIMIT 1");
	g_assert_false(axis_books_grab_by_hand(fx->books, book, g_ascii_strtoll(candidate, NULL, 10), NULL, "root", NULL, &grabbed,
		&error));
	assert_has(error->message, "Public Shelf has given its 1 file of the day");
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/api/fast.json"), ==, 1);
	/* The next day it comes from the source that listed it alone. */
	axis_test_sources_later(fx, 86400);
	axis_test_db_exec(fx->t->db, "UPDATE book_source_use SET used_at = now() - interval '25 hours' WHERE kind = 'fetch'");
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	axis_test_sources_settle(fx);
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/api/fast.json"), ==, 1);
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/file/s1"), ==, 1);
	/* It has not got it either: every way was gone, and each says so. */
	assert_q(fx, "SELECT fault || ': ' || message FROM book_source_fetch ORDER BY id DESC LIMIT 1", "release: Public Shelf does "
		"not have the file.");
	assert_q(fx, "SELECT count(*) FROM book_blocklist", "1");
}

/*
 * Whose fault it is when a file has two ways: the release's only when each
 * says so.  While one could not be gone, the release waits for that one, and
 * what the other said is remembered.
 */
static void
test_md5_both(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *desk = desk_definition(fx, 25);
	g_autofree gchar *message = NULL;
	g_autofree gchar *reasons = NULL;
	gboolean rests = GPOINTER_TO_UINT(data) == 1;
	gint64 book;

	/* The listing source gives another file than the one it listed. */
	(void)shelf(fx, 20, &book);
	axis_test_plex_clear_routes(fx->site);
	{
		g_autoptr(GBytes) file = axis_test_sources_epub();
		g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub", 40000,
			"00000000000000000000000000000001");

		axis_test_sources_lists(fx, result);
		axis_test_sources_gives(fx, "s1", file, "application/epub+zip");
	}
	axis_test_sources_install(fx, desk, TRUE);
	desk_answers(fx, 404, "{}");
	if (rests)
		axis_test_db_exec(fx->t->db, "UPDATE book_source SET rest_reason = 'challenge', rest_until = now() + interval"
			" '2 hours', refusal = 'Member Desk answered with a browser challenge, which Axis does not pass.'"
			" WHERE name = 'Member Desk'");
	axis_test_sources_start_queue(fx);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	axis_test_sources_settle(fx);
	message = axis_test_sources_q(fx, "SELECT fault || ': ' || message FROM book_source_fetch");
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/files/s1"), ==, 1);
	if (!rests) {
		g_assert_cmpstr(message, ==, "release: Member Desk does not have the file. The file the source gave is not the one it "
			"listed.");
		assert_q(fx, "SELECT string_agg(s.name || ' ' || w.fault, ', ' ORDER BY w.id) FROM book_source_way w JOIN book_source s"
			" ON s.id = w.source_id", "Member Desk release, Public Shelf release");
		assert_q(fx, "SELECT count(*) FROM book_blocklist", "1");
		return;
	}
	g_assert_true(g_str_has_prefix(message, "source: Member Desk answered with a browser challenge"));
	g_assert_true(g_str_has_suffix(message, " UTC. The file the source gave is not the one it listed."));
	assert_q(fx, "SELECT count(*) FROM book_blocklist", "0");
	axis_test_db_exec(fx->t->db, "UPDATE book_source_fetch SET finished_at = finished_at - interval '61 minutes'");
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "waiting");
	reasons = axis_test_sources_q(fx, "SELECT reasons::text FROM book_candidate ORDER BY id DESC LIMIT 1");
	assert_has(reasons, "it waits: Member Desk answered with a browser challenge");
	/* It is asked again: it alone, since the other way is known to fail. */
	axis_test_sources_later(fx, 3 * 3600);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	axis_test_sources_settle(fx);
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/api/fast.json"), ==, 1);
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/files/s1"), ==, 1);
	assert_q(fx, "SELECT fault FROM book_source_fetch ORDER BY id DESC LIMIT 1", "release");
	assert_q(fx, "SELECT count(*) FROM book_blocklist", "1");
}

/* ── The name of a release, and what is no longer the source's ──── */

/* What a source says of a file may change from search to search: the release
 * keeps its name, and the blocklist its hold. */
static void
test_lasting_name(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *base = axis_test_sources_definition(fx->host, 20, NULL);
	g_auto(GStrv) parts = g_strsplit(base, "    ref: {selector: id}\n", 2);
	g_autofree gchar *text = g_strconcat(parts[0], "    ref: {selector: id}\n    hits: {selector: hits, optional: true}\n",
		parts[1], NULL);
	static const gchar bytes[] = "Nothing here begins as a book does.";
	g_autoptr(GBytes) file = g_bytes_new_static(bytes, strlen(bytes));
	g_autofree gchar *name = NULL;
	gint64 book = axis_test_sources_book(fx);
	guint i;

	axis_test_sources_install(fx, text, TRUE);
	axis_test_sources_gives(fx, "s1", file, "application/epub+zip");
	axis_test_sources_start_queue(fx);
	for (i = 1; i <= 2; i++) {
		g_autofree gchar *result = g_strdup_printf("{\"results\": [{\"title\": \"The Saltmere Ledger\", \"author\":"
			" \"Ann Example\", \"format\": \"epub\", \"size\": 40000, \"id\": \"s1\", \"hits\": %u}]}", 100 + i);
		g_autoptr(GBytes) body = g_bytes_new(result, strlen(result));

		axis_test_plex_set_handler(fx->site, NULL, NULL);
		axis_test_plex_clear_routes(fx->site);
		axis_test_plex_route_full(fx->site, "/search.json", 200, "application/json", body, NULL);
		axis_test_sources_gives(fx, "s1", file, "application/epub+zip");
		g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, i == 1 ? "grabbed" : "exhausted");
		axis_test_sources_settle(fx);
		axis_test_sources_later(fx, 3600);
	}
	assert_q(fx, "SELECT count(DISTINCT name) || ' ' || count(*) FROM book_source_release", "1 2");
	name = axis_test_sources_q(fx, "SELECT DISTINCT name FROM book_source_release");
	/* (Of the source's own name of it, "s1".) */
	{
		g_autofree gchar *sum = g_compute_checksum_for_string(G_CHECKSUM_SHA256, "s1", -1);
		g_autofree gchar *expected = g_strdup_printf("Ann Example - The Saltmere Ledger (epub) [publicshelf %.8s]", sum);

		g_assert_cmpstr(name, ==, expected);
	}
	assert_q(fx, "SELECT count(*) FROM book_blocklist", "1");
}

/*
 * What a source found at a host, or by a definition, that it no longer has is
 * forgotten: the next search asks anew, what was listed cannot be grabbed,
 * and a fetch that waits fails for no fault of the release, with nothing
 * asked at the new host.
 */
static void
test_new_revision(Fixture *fx, gconstpointer data)
{
	guint n = GPOINTER_TO_UINT(data);
	gboolean host = n < 2;
	gboolean queued = n % 2 == 1;
	g_autofree gchar *text = axis_test_sources_definition(NULL, 20, NULL);
	g_autofree gchar *newer = axis_test_sources_definition(NULL, 19, NULL);
	g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub", 40000, NULL);
	AxisTestPlex *other = axis_test_plex_new_tls("tests/fixtures/compat/tls/cert.pem", "tests/fixtures/compat/tls/key.pem");
	g_autofree gchar *moved = g_strdup_printf("127.0.0.1:%u", axis_test_plex_port(other));
	g_autoptr(GError) error = NULL;
	gint64 book = axis_test_sources_book(fx);
	gint64 id = axis_test_sources_install(fx, text, FALSE);
	guint asked;

	g_assert_true(axis_books_sources_set_host(fx->books, id, -1, fx->host, &error));
	g_assert_true(axis_books_sources_set_enabled(fx->books, id, TRUE, NULL, "root", &error));
	g_assert_no_error(error);
	axis_test_sources_lists(fx, result);
	g_assert_cmpstr(axis_test_sources_search(fx, book, queued ? "scheduled" : "list").outcome, ==, queued ? "grabbed" :
		"listed");
	/* The same host, or the same text, again changes nothing. */
	g_assert_true(axis_books_sources_set_host(fx->books, id, -1, fx->host, &error));
	axis_test_sources_install(fx, text, TRUE);
	assert_q(fx, "SELECT count(*) FROM book_source_release", "1");
	if (host)
		g_assert_true(axis_books_sources_set_host(fx->books, id, -1, moved, &error));
	else
		axis_test_sources_install(fx, newer, TRUE);
	g_assert_no_error(error);
	assert_q(fx, "SELECT count(*) FROM book_source_release", "0");
	asked = axis_test_plex_n_requests(fx->site);
	if (queued) {
		axis_test_sources_start_queue(fx);
		axis_test_sources_settle(fx);
		assert_q(fx, "SELECT fault || ' ' || counted || ': ' || message FROM book_source_fetch", "source false: Public Shelf was "
			"changed since it listed this release: it has another host or another definition. The next search asks it anew.");
		assert_q(fx, "SELECT count(*) FROM book_blocklist", "0");
		assert_q(fx, "SELECT coalesce(rest_reason, 'none') FROM book_source WHERE kind <> 'irc'", "none");
		g_assert_cmpuint(axis_test_plex_n_requests(fx->site), ==, asked);
		g_assert_cmpuint(axis_test_plex_n_requests(other), ==, 0);
	} else {
		g_autofree gchar *candidate = axis_test_sources_q(fx, "SELECT id FROM book_candidate");
		AxisAcquireGrabResult grabbed;

		g_assert_false(axis_books_grab_by_hand(fx->books, book, g_ascii_strtoll(candidate, NULL, 10), NULL, "root", NULL,
			&grabbed, &error));
		g_assert_cmpint(grabbed, ==, AXIS_ACQUIRE_GRAB_EXPIRED);
		g_assert_cmpuint(axis_test_plex_n_requests(fx->site), ==, asked);
	}
	/* The next search is not answered from the last one. */
	if (host) {
		g_autofree gchar *listed = g_strdup_printf("{\"results\": [%s]}", result);
		g_autoptr(GBytes) body = g_bytes_new(listed, strlen(listed));

		axis_test_plex_route_full(other, "/search.json", 200, "application/json", body, NULL);
	}
	/* (And the failure at the old one holds nothing back at the new.) */
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	g_assert_cmpuint(axis_test_plex_count(host ? other : fx->site, "/search.json"), ==, host ? 1 : 2);
	if (fx->queue != NULL)
		axis_test_sources_settle(fx);
	axis_test_plex_free(other);
}

AXIS_TEST_SOURCES_MAIN

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/books/sources/definition/read", test_definition);
	g_test_add_func("/books/sources/definition/refused", test_definition_refused);
	g_test_add_func("/books/sources/definition/bounds", test_definition_bounds);
	g_test_add_func("/books/sources/definition/seeds", test_definition_seeds);
	g_test_add_func("/books/sources/definition/hosts", test_hosts);
	g_test_add_func("/books/sources/definition/search", test_definition_search);
	g_test_add_func("/books/sources/definition/fetch", test_definition_fetch);
	g_test_add_func("/books/sources/definition/redirect", test_definition_redirect);
	g_test_add_func("/books/sources/shipped", test_shipped);
	g_test_add_func("/books/sources/libgen-search", test_lg_search);
	g_test_add_func("/books/sources/libgen-isbns", test_lg_isbns);
	g_test_add_func("/books/sources/deadlines", test_deadlines);
	g_test_add_func("/books/sources/definition-marks", test_definition_marks);
	g_test_add_func("/books/sources/order", test_order);
	ADD_DB("/books/sources/order-setting", test_order_setting, NULL);
	ADD_DB("/books/sources/installed-off", test_installed_off, NULL);
	ADD_DB("/books/sources/own-ids", test_own_ids, NULL);
	ADD_DB("/books/sources/shipped-ids", test_shipped_ids, NULL);
	ADD_DB("/books/sources/stale-form", test_stale_form, NULL);
	ADD_DB("/books/sources/switch", test_switch, NULL);
	ADD_DB("/books/sources/switch-needs", test_switch_needs, NULL);
	ADD_DB("/books/sources/key/other-hosts", test_key_and_hosts, NULL);
	ADD_DB("/books/sources/another-host", test_another_host, NULL);
	ADD_DB("/books/sources/another-host/redirect", test_another_host, GUINT_TO_POINTER(1));
	ADD_DB("/books/sources/daily-limit", test_daily_limit, NULL);
	ADD_DB("/books/sources/daily-limit/searches", test_daily_searches, NULL);
	ADD_DB("/books/sources/pace", test_pace, NULL);
	ADD_DB("/books/sources/patience/minute", test_patience, NULL);
	ADD_DB("/books/sources/patience/turn", test_patience, GUINT_TO_POINTER(1));
	ADD_DB("/books/sources/patience/own-requests", test_own_waits, NULL);
	ADD_DB("/books/sources/search-meanwhile/off", test_search_meanwhile, NULL);
	ADD_DB("/books/sources/search-meanwhile/definition", test_search_meanwhile, GUINT_TO_POINTER(1));
	ADD_DB("/books/sources/clock", test_clock, NULL);
	ADD_DB("/books/sources/slow-is-no-hour", test_slow_is_no_hour, NULL);
	ADD_DB("/books/sources/longest-rest", test_longest_rest, NULL);
	ADD_DB("/books/sources/longest-rest/quota", test_quota_then_fails, NULL);
	ADD_DB("/books/sources/challenge", test_challenge, NULL);
	ADD_DB("/books/sources/challenge/refusal", test_challenge, GUINT_TO_POINTER(1));
	ADD_DB("/books/sources/parked-host", test_parked_host, NULL);
	ADD_DB("/books/sources/parked-host/json", test_parked_host, GUINT_TO_POINTER(1));
	ADD_DB("/books/sources/parked-host/redirect", test_parked_host, GUINT_TO_POINTER(2));
	ADD_DB("/books/sources/parked-host/not-found", test_parked_host, GUINT_TO_POINTER(3));
	ADD_DB("/books/sources/no-host", test_no_host, NULL);
	ADD_DB("/books/sources/asked-to-wait", test_asked_to_wait, NULL);
	ADD_DB("/books/sources/private-address", test_private_address, NULL);
	ADD_DB("/books/sources/certificate", test_certificate, NULL);
	ADD_DB("/outbound/book-sources/direct-interface-down", test_interface_down, NULL);
	ADD_DB("/books/sources/judged", test_judged, NULL);
	ADD_DB("/books/sources/key/sent", test_key_and_quota, NULL);
	ADD_DB("/books/sources/key/quota-spent", test_key_and_quota, GUINT_TO_POINTER(1));
	ADD_DB("/books/sources/key/refused", test_key_and_quota, GUINT_TO_POINTER(2));
	ADD_DB("/books/sources/libgen-own-pages", test_lg_own_pages, NULL);
	ADD_DB("/books/sources/libgen-own-pages/another-file", test_lg_own_pages, GUINT_TO_POINTER(1));
	ADD_DB("/books/sources/libgen-own-pages/empty-page", test_lg_own_pages, GUINT_TO_POINTER(2));
	ADD_DB("/books/sources/libgen-own-pages/no-redirect", test_lg_own_pages, GUINT_TO_POINTER(3));
	ADD_DB("/books/sources/libgen-own-pages/sent-on", test_lg_own_pages, GUINT_TO_POINTER(4));
	ADD_DB("/books/sources/libgen-own-pages/no-such-file", test_lg_own_pages, GUINT_TO_POINTER(5));
	ADD_DB("/books/sources/by-md5", test_by_md5, NULL);
	ADD_DB("/books/sources/by-md5/falls-back", test_by_md5, GUINT_TO_POINTER(1));
	ADD_DB("/books/sources/by-md5/once", test_md5_once, NULL);
	ADD_DB("/books/sources/by-md5/both-fail", test_md5_both, NULL);
	ADD_DB("/books/sources/by-md5/one-rests", test_md5_both, GUINT_TO_POINTER(1));
	ADD_DB("/books/sources/lasting-name", test_lasting_name, NULL);
	ADD_DB("/books/sources/new-revision/host", test_new_revision, NULL);
	ADD_DB("/books/sources/new-revision/host/queued", test_new_revision, GUINT_TO_POINTER(1));
	ADD_DB("/books/sources/new-revision/definition", test_new_revision, GUINT_TO_POINTER(2));
	ADD_DB("/books/sources/new-revision/definition/queued", test_new_revision, GUINT_TO_POINTER(3));

	return g_test_run();
}
