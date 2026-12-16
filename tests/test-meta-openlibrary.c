/*
 * test-meta-openlibrary.c - Open Library as the books' details provider
 * (add-books-module, stage 1a): its answers read into the model (from the
 * hand-written fixtures of tests/fixtures/openlibrary, in the shape its API
 * documents), ISBNs and a book's part of an answer checked, and the provider
 * run through the metadata layer against a stand-in Open Library on
 * loopback, with a real database
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (metadata): An ISBN; Without a contact; Found twice.
 *
 * No request ever goes to Open Library: the stand-ins are axis_test_plex
 * servers, one for the API and one for covers.  That a cover behind the
 * Internet Archive's redirects is fetched, and that no other host is, is
 * tests/test-http.c's (/http/image-hosts/...).
 */

#include <glib.h>
#include <string.h>

#include "axis-version.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-jobs.h"
#include "axis-test-meta-fixture.h"
#include "axis-test-plex.h"
#include "axis-test-storage.h"
#include "meta/axis-meta.h"
#include "meta/axis-meta-book.h"
#include "meta/axis-meta-openlibrary.h"

#define WAIT 5000
#define DIR "tests/fixtures/openlibrary/"
#define PAPERBACK "9780000000019"
#define EBOOK "9780000000026"
#define CONTACT "books@example.org"

/* ── Parsing, without a network ─────────────────────────────────── */

static gchar *
read_fixture(
	const gchar *name,
	gsize       *length
){
	g_autofree gchar *path = g_strconcat(DIR, name, NULL);
	g_autoptr(GError) error = NULL;
	gchar *text = NULL;

	if (!g_file_get_contents(path, &text, length, &error))
		g_error("cannot read %s: %s", path, error->message);
	return text;
}

static const AxisMetaBookCredit *
credit_at(
	const AxisMetaTitle *title,
	guint                i
){
	g_assert_nonnull(title->book);
	g_assert_nonnull(title->book->credits);
	g_assert_cmpuint(i, <, title->book->credits->len);
	return g_ptr_array_index(title->book->credits, i);
}

static void
test_parse_search(void)
{
	gsize length = 0;
	g_autofree gchar *text = read_fixture("search-works.json", &length);
	g_autoptr(GPtrArray) titles = NULL;
	g_autoptr(GError) error = NULL;
	const AxisMetaTitle *one;
	const AxisMetaTitle *two;
	const AxisMetaTitle *four;
	gint64 found = 0;
	guint i;

	g_assert_true(axis_meta_openlibrary_parse_search(text, length, &titles, &found, &error));
	g_assert_no_error(error);
	g_assert_cmpint(found, ==, 5);
	/* The edition, the repeat and the work without a title are left out. */
	g_assert_cmpuint(titles->len, ==, 3);
	for (i = 0; i < titles->len; i++) {
		g_autofree gchar *problem = NULL;

		if (!axis_meta_title_check(g_ptr_array_index(titles, i), "openlibrary", &problem))
			g_error("result %u does not pass the check: %s", i, problem);
	}
	one = g_ptr_array_index(titles, 0);
	g_assert_cmpint(one->kind, ==, AXIS_META_KIND_BOOK);
	g_assert_cmpstr(one->provider, ==, "openlibrary");
	g_assert_cmpstr(one->provider_id, ==, "OL9000001W");
	g_assert_cmpstr(axis_meta_title_get_id(one, "openlibrary"), ==, "OL9000001W");
	g_assert_false(one->detail);
	g_assert_cmpstr(one->title, ==, "The Saltmere Ledger");
	g_assert_cmpstr(one->book->subtitle, ==, "A Novel");
	g_assert_cmpint(one->year, ==, 2019);
	/* A year only: out from its first day. */
	g_assert_cmpstr(one->release_date, ==, "2019-01-01");
	g_assert_cmpint(one->book->precision, ==, AXIS_META_DATE_YEAR);
	g_assert_cmpstr(one->poster_ref, ==, "/b/id/9000001");
	g_assert_cmpuint(one->book->credits->len, ==, 1);
	g_assert_cmpstr(credit_at(one, 0)->name, ==, "Ann Example");
	g_assert_cmpstr(credit_at(one, 0)->key, ==, "OL9000001A");
	g_assert_cmpstr(credit_at(one, 0)->role, ==, "author");
	g_assert_null(one->book->editions);

	/* Two people in Open Library's order; the title cleaned. */
	two = g_ptr_array_index(titles, 1);
	g_assert_cmpstr(two->title, ==, "A Quiet Orchard");
	g_assert_null(two->poster_ref);
	g_assert_cmpstr(credit_at(two, 0)->name, ==, "Bo Sample");
	g_assert_cmpstr(credit_at(two, 1)->name, ==, "Ann Example");
	g_assert_cmpstr(credit_at(two, 1)->key, ==, "OL9000001A");

	/* A key that is not an author's is dropped, the name kept; a cover of
	 * -1 is none; a year as a string is not a year. */
	four = g_ptr_array_index(titles, 2);
	g_assert_cmpstr(four->provider_id, ==, "OL9000004W");
	g_assert_cmpstr(credit_at(four, 0)->name, ==, "Cy Placeholder");
	g_assert_null(credit_at(four, 0)->key);
	g_assert_null(four->poster_ref);
	g_assert_cmpint(four->year, ==, 0);
	g_assert_null(four->release_date);
}

static void
test_parse_work(void)
{
	gsize length = 0;
	g_autofree gchar *text = read_fixture("work-OL9000001W.json", &length);
	g_autofree gchar *people = NULL;
	g_autoptr(AxisMetaTitle) title = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *problem = NULL;

	g_assert_true(axis_meta_openlibrary_parse_work(text, length, "OL9000001W", &title, &error));
	g_assert_no_error(error);
	g_assert_true(title->detail);
	g_assert_cmpstr(title->title, ==, "The Saltmere Ledger");
	g_assert_cmpstr(title->book->subtitle, ==, "A Novel");
	g_assert_cmpstr(title->overview, ==,
		"A harbour clerk finds a ledger that keeps accounts of tides that have not come yet.");
	/* The first cover that is one. */
	g_assert_cmpstr(title->poster_ref, ==, "/b/id/9000001");
	/* "March 2019": a month, out from its first day. */
	g_assert_cmpstr(title->release_date, ==, "2019-03-01");
	g_assert_cmpint(title->book->precision, ==, AXIS_META_DATE_MONTH);
	g_assert_cmpint(title->year, ==, 2019);
	g_assert_true(title->adult_known);
	g_assert_false(title->adult);

	/* Its people come from the search by its key. */
	people = read_fixture("people-OL9000001W.json", &length);
	g_assert_true(axis_meta_openlibrary_parse_people(people, length, "OL9000001W", title, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(title->book->credits->len, ==, 1);
	g_assert_cmpstr(credit_at(title, 0)->name, ==, "Ann Example");
	g_assert_cmpstr(credit_at(title, 0)->key, ==, "OL9000001A");
	/* The search's year does not replace the work's own date. */
	g_assert_cmpstr(title->release_date, ==, "2019-03-01");
	g_assert_true(axis_meta_title_check(title, "openlibrary", &problem));

	/* Another work's answer is refused. */
	g_clear_pointer(&title, axis_meta_title_free);
	g_assert_false(axis_meta_openlibrary_parse_work(text, length, "OL9000002W", &title, &error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE);
	g_assert_null(title);
}

static void
test_parse_editions(void)
{
	gsize length = 0;
	g_autofree gchar *text = read_fixture("editions-OL9000001W.json", &length);
	g_autofree gchar *single = NULL;
	g_autoptr(GPtrArray) editions = NULL;
	g_autoptr(AxisMetaBookEdition) edition = NULL;
	g_autofree gchar *work = NULL;
	g_autoptr(GError) error = NULL;
	const AxisMetaBookEdition *paper;
	const AxisMetaBookEdition *ebook;
	const AxisMetaBookEdition *audio;

	g_assert_true(axis_meta_openlibrary_parse_editions(text, length, &editions, &error));
	g_assert_no_error(error);
	/* Neither a key nor an ISBN, and the same key twice, are left out. */
	g_assert_cmpuint(editions->len, ==, 3);
	paper = g_ptr_array_index(editions, 0);
	g_assert_cmpstr(paper->key, ==, "OL9000101M");
	/* Hyphens are not part of an ISBN. */
	g_assert_cmpstr(paper->isbn13, ==, PAPERBACK);
	g_assert_cmpstr(paper->isbn10, ==, "0000000019");
	g_assert_cmpstr(paper->language, ==, "eng");
	g_assert_cmpstr(paper->format, ==, "print");
	g_assert_cmpstr(paper->publisher, ==, "Example Press");
	g_assert_cmpstr(paper->date, ==, "2019-03-03");
	g_assert_cmpint(paper->precision, ==, AXIS_META_DATE_DAY);
	/* An ISBN-10 only: made into an ISBN-13. */
	ebook = g_ptr_array_index(editions, 1);
	g_assert_cmpstr(ebook->isbn13, ==, EBOOK);
	g_assert_cmpstr(ebook->isbn10, ==, "0000000027");
	g_assert_cmpstr(ebook->format, ==, "ebook");
	g_assert_cmpstr(ebook->date, ==, "2019-01-01");
	g_assert_cmpint(ebook->precision, ==, AXIS_META_DATE_YEAR);
	audio = g_ptr_array_index(editions, 2);
	g_assert_cmpstr(audio->key, ==, "OL9000103M");
	g_assert_null(audio->isbn13);
	g_assert_cmpstr(audio->language, ==, "fre");
	g_assert_cmpstr(audio->format, ==, "audio");
	g_assert_cmpstr(audio->date, ==, "2020-10-01");
	g_assert_cmpint(audio->precision, ==, AXIS_META_DATE_MONTH);

	single = read_fixture("edition-OL9000101M.json", &length);
	g_assert_true(axis_meta_openlibrary_parse_edition(single, length, &edition, &work, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(work, ==, "OL9000001W");
	g_assert_cmpstr(edition->key, ==, "OL9000101M");
	g_assert_cmpstr(edition->isbn13, ==, PAPERBACK);
}

static void
test_parse_refused(void)
{
	static const struct
	{
		const gchar *text;
		guint        which;	/* 0 search, 1 work, 2 editions, 3 edition */
	} cases[] = {
		{ "", 0 },
		{ "not json", 0 },
		{ "[]", 0 },
		{ "{\"docs\": {}}", 0 },
		{ "{\"numFound\": 0}", 0 },
		{ "{\"key\": \"/works/OL1W\"}", 1 },
		{ "{\"key\": \"/works/OL9000001W\", \"title\": \"Moved\", \"type\": {\"key\": \"/type/redirect\"}}", 1 },
		{ "{\"key\": \"/books/OL9000001W\", \"title\": \"An edition's path\"}", 1 },
		{ "{\"key\": \"/works/OL9000001W\", \"title\": 7}", 1 },
		{ "{\"entries\": null}", 2 },
		{ "{\"key\": \"/books/OL9000101M\", \"title\": \"No work\"}", 3 },
		{ "{\"key\": \"/books/OL9000101M\", \"works\": [{\"key\": \"/authors/OL1A\"}]}", 3 },
		{ "{\"works\": [{\"key\": \"/works/OL9000001W\"}], \"isbn_13\": [\"" PAPERBACK "\"]}", 3 }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autoptr(GError) error = NULL;
		gsize length = strlen(cases[i].text);
		gboolean ok = TRUE;

		switch (cases[i].which) {
		case 0: {
			g_autoptr(GPtrArray) titles = NULL;
			gint64 found = 0;

			ok = axis_meta_openlibrary_parse_search(cases[i].text, length, &titles, &found, &error);
			g_assert_cmpint(found, ==, -1);
			g_assert_null(titles);
			break;
		}
		case 1: {
			g_autoptr(AxisMetaTitle) title = NULL;

			ok = axis_meta_openlibrary_parse_work(cases[i].text, length, "OL9000001W", &title, &error);
			g_assert_null(title);
			break;
		}
		case 2: {
			g_autoptr(GPtrArray) editions = NULL;

			ok = axis_meta_openlibrary_parse_editions(cases[i].text, length, &editions, &error);
			g_assert_null(editions);
			break;
		}
		default: {
			g_autoptr(AxisMetaBookEdition) edition = NULL;
			g_autofree gchar *work = NULL;

			ok = axis_meta_openlibrary_parse_edition(cases[i].text, length, &edition, &work, &error);
			g_assert_null(edition);
			g_assert_null(work);
			break;
		}
		}
		if (ok)
			g_error("case %u was read: %s", i, cases[i].text);
		g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE);
	}
}

static void
test_dates(void)
{
	static const struct
	{
		const gchar           *text;
		const gchar           *date;
		AxisMetaDatePrecision  precision;
	} cases[] = {
		{ "2005", "2005-01-01", AXIS_META_DATE_YEAR },
		{ "March 2005", "2005-03-01", AXIS_META_DATE_MONTH },
		{ "Sept. 2005", "2005-09-01", AXIS_META_DATE_MONTH },
		{ "March 3, 2005", "2005-03-03", AXIS_META_DATE_DAY },
		{ "March 3rd 2005", "2005-03-03", AXIS_META_DATE_DAY },
		{ "3 Mar 2005", "2005-03-03", AXIS_META_DATE_DAY },
		{ "2005-03-03", "2005-03-03", AXIS_META_DATE_DAY },
		{ "2005-03", "2005-03-01", AXIS_META_DATE_MONTH },
		{ "c1988", "1988-01-01", AXIS_META_DATE_YEAR },
		{ "[1988?]", "1988-01-01", AXIS_META_DATE_YEAR },
		{ "February 30, 2005", NULL, 0 },
		{ "1700", NULL, 0 },
		{ "1988-1990", NULL, 0 },
		{ "someday", NULL, 0 },
		{ "", NULL, 0 },
		{ "1 2 3 4 5 6 7 8 9 2005", NULL, 0 }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *date = NULL;
		AxisMetaDatePrecision precision = AXIS_META_DATE_UNKNOWN;
		gboolean ok = axis_meta_openlibrary_date(cases[i].text, &date, &precision);

		if (cases[i].date == NULL) {
			if (ok)
				g_error("\"%s\" was read as %s", cases[i].text, date);
			continue;
		}
		if (!ok || g_strcmp0(date, cases[i].date) != 0 || precision != cases[i].precision)
			g_error("\"%s\" was read as %s (%d)", cases[i].text, date != NULL ? date : "nothing", precision);
	}
	g_assert_cmpstr(axis_meta_openlibrary_format_of("Hardcover"), ==, "print");
	g_assert_cmpstr(axis_meta_openlibrary_format_of("Kindle Edition"), ==, "ebook");
	g_assert_cmpstr(axis_meta_openlibrary_format_of("MP3 CD"), ==, "audio");
	g_assert_null(axis_meta_openlibrary_format_of(""));
}

static void
test_isbns(void)
{
	static const struct
	{
		const gchar *text;
		const gchar *isbn13;
	} cases[] = {
		{ PAPERBACK, PAPERBACK },
		{ "978-0-00-000001-9", PAPERBACK },
		{ "ISBN 978-0-00-000001-9", PAPERBACK },
		{ "isbn-13: 9780000000019", PAPERBACK },
		{ "0000000019", PAPERBACK },
		{ "0-00-000002-7", EBOOK },
		/* A check digit of X, as an ISBN-10 has. */
		{ "000000006X", "9780000000064" },
		{ "000000006x", "9780000000064" },
		{ "9780000000018", NULL },
		{ "0000000018", NULL },
		{ "1230000000019", NULL },
		{ "97800000000190", NULL },
		{ "978000000001", NULL },
		{ "X000000019", NULL },
		{ "The Saltmere Ledger", NULL },
		{ "9780000000019 9780000000026", NULL },
		{ "", NULL }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *isbn = axis_meta_isbn13_of(cases[i].text);

		if (g_strcmp0(isbn, cases[i].isbn13) != 0)
			g_error("\"%s\" gave %s", cases[i].text, isbn != NULL ? isbn : "nothing");
	}
	g_assert_null(axis_meta_isbn13_of(NULL));
	g_assert_true(axis_meta_isbn13_valid(PAPERBACK));
	g_assert_false(axis_meta_isbn13_valid("9780000000018"));
	g_assert_true(axis_meta_isbn10_valid("000000006X"));
	g_assert_false(axis_meta_isbn10_valid("000000006x"));
	{
		g_autofree gchar *ten = axis_meta_isbn10_of(EBOOK);
		g_autofree gchar *none = axis_meta_isbn10_of("9790000000001");

		g_assert_cmpstr(ten, ==, "0000000027");
		g_assert_null(none);
	}
	/* An ISBN is an identifier of the scheme "isbn" only when it is one. */
	g_assert_true(axis_meta_id_valid(AXIS_META_ISBN_SCHEME, PAPERBACK));
	g_assert_false(axis_meta_id_valid(AXIS_META_ISBN_SCHEME, "0000000019"));
}

static AxisMetaBookEdition *
edition_new(
	const gchar *key,
	const gchar *isbn13
){
	AxisMetaBookEdition *edition = g_new0(AxisMetaBookEdition, 1);

	edition->key = g_strdup(key);
	edition->isbn13 = g_strdup(isbn13);
	return edition;
}

/* A book's part is refused whole when any of it is not as the model says. */
static void
test_book_check(void)
{
	g_autoptr(AxisMetaTitle) title = axis_meta_title_new(AXIS_META_KIND_BOOK);
	g_autoptr(AxisMetaTitle) film = axis_meta_title_new(AXIS_META_KIND_FILM);
	g_autofree gchar *problem = NULL;
	AxisMetaBookEdition *edition;
	guint i;

	title->provider = g_strdup("openlibrary");
	title->provider_id = g_strdup("OL9000001W");
	title->title = g_strdup("The Saltmere Ledger");
	axis_meta_title_add_id(title, "openlibrary", "OL9000001W");
	title->book = axis_meta_book_new();
	g_assert_true(axis_meta_book_add_credit(title->book, "OL9000001A", "  Ann   Example ", "author"));
	g_assert_false(axis_meta_book_add_credit(title->book, NULL, "Bo Sample", "narrator"));
	g_assert_false(axis_meta_book_add_credit(title->book, NULL, " ", "author"));
	g_assert_cmpstr(credit_at(title, 0)->name, ==, "Ann Example");
	title->book->editions = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_book_edition_free);
	g_ptr_array_add(title->book->editions, edition_new("OL9000101M", PAPERBACK));
	g_assert_true(axis_meta_title_check(title, "openlibrary", &problem));

	/* The same ISBN twice. */
	edition = edition_new("OL9000102M", PAPERBACK);
	g_ptr_array_add(title->book->editions, edition);
	g_assert_false(axis_meta_title_check(title, "openlibrary", NULL));
	/* A check digit that is wrong. */
	g_free(edition->isbn13);
	edition->isbn13 = g_strdup("9780000000018");
	g_assert_false(axis_meta_title_check(title, "openlibrary", NULL));
	/* No key and no ISBN. */
	g_clear_pointer(&edition->isbn13, g_free);
	g_clear_pointer(&edition->key, g_free);
	g_assert_false(axis_meta_title_check(title, "openlibrary", NULL));
	/* A date not at its precision's first day. */
	edition->key = g_strdup("OL9000102M");
	edition->date = g_strdup("2019-03-03");
	edition->precision = AXIS_META_DATE_MONTH;
	g_assert_false(axis_meta_title_check(title, "openlibrary", NULL));
	edition->precision = AXIS_META_DATE_DAY;
	edition->format = g_strdup("scroll");
	g_assert_false(axis_meta_title_check(title, "openlibrary", NULL));
	g_free(edition->format);
	edition->format = g_strdup("ebook");
	g_assert_true(axis_meta_title_check(title, "openlibrary", NULL));
	/* Too many people. */
	for (i = 0; i < AXIS_META_BOOK_MAX_CREDITS + 2; i++)
		axis_meta_book_add_credit(title->book, NULL, "Bo Sample", "editor");
	g_assert_cmpuint(title->book->credits->len, ==, AXIS_META_BOOK_MAX_CREDITS);
	g_assert_true(axis_meta_title_check(title, "openlibrary", NULL));

	/* A film has no book's part. */
	film->provider = g_strdup("tmdb");
	film->provider_id = g_strdup("6001");
	film->title = g_strdup("A Film");
	axis_meta_title_add_id(film, "tmdb", "6001");
	film->book = axis_meta_book_new();
	g_assert_false(axis_meta_title_check(film, "tmdb", NULL));
	g_assert_cmpstr(axis_meta_kind_to_string(AXIS_META_KIND_BOOK), ==, "book");
}

static void
test_declaration(void)
{
	const AxisMetaProviderInfo *info = axis_meta_openlibrary_get_info();
	g_autofree gchar *small = axis_meta_openlibrary_image_path("/b/id/9000001", AXIS_META_ART_POSTER_SMALL);
	g_autofree gchar *large = axis_meta_openlibrary_image_path("/b/id/9000001", AXIS_META_ART_BACKDROP);
	g_autofree gchar *bad = axis_meta_openlibrary_image_path("/b/isbn/9780000000019", AXIS_META_ART_POSTER);

	g_assert_cmpstr(info->name, ==, "openlibrary");
	g_assert_cmpstr(info->label, ==, "Open Library");
	g_assert_cmpuint(info->kinds, ==, AXIS_META_KIND_BIT(AXIS_META_KIND_BOOK));
	g_assert_cmpstr(info->api_origin, ==, "https://openlibrary.org");
	g_assert_cmpstr(info->image_origin, ==, "https://covers.openlibrary.org");
	g_assert_null(info->key_header);
	g_assert_null(info->season);
	g_assert_false(info->secondary);
	g_assert_cmpfloat(info->default_rate, ==, 3.0);
	g_assert_cmpfloat(info->rate_without_contact, ==, 1.0);
	g_assert_cmpstr(info->contact_setting, ==, "books.contact");
	g_assert_cmpuint(info->burst, ==, 1);
	g_assert_nonnull(info->image_hosts);
	g_assert_cmpstr(info->image_hosts[0], ==, "archive.org");
	g_assert_cmpstr(info->attribution_url, ==, "https://openlibrary.org");
	/* Covers by cover id only, never by ISBN. */
	g_assert_cmpstr(small, ==, "/b/id/9000001-S.jpg");
	g_assert_cmpstr(large, ==, "/b/id/9000001-L.jpg");
	g_assert_null(bad);
	g_assert_true(axis_meta_contact_valid(CONTACT));
	g_assert_false(axis_meta_contact_valid("no at sign"));
	g_assert_false(axis_meta_contact_valid("a@b (c)"));
	g_assert_false(axis_meta_contact_valid("a@b\r\nX-Other: 1"));
}

/* ── Through the metadata layer, against a stand-in Open Library ─── */

/* The books module's contact setting, as this test registers it. */
static const AxisSettingInfo contact_table[] = {
	{ "books.contact", AXIS_SETTING_STRING, "Contact for Open Library", "An address.", 0, "", 0, 100, 0, 0, NULL },
	{ NULL, 0, NULL, NULL, 0, NULL, 0, 0, 0, 0, NULL }
};

typedef struct
{
	AxisTestDb           *db;
	AxisDbPool           *pool;
	AxisSettings         *settings;
	gchar                *dir;
	gchar                *data_path;
	AxisDataDir          *data;
	AxisMeta             *meta;
	AxisMetaProviderInfo  info;	/* the real one, pointed at the stand-ins */
	AxisMetaProviderInfo  other;	/* a second books provider (Found twice) */
	AxisTestPlex         *api;
	AxisTestPlex         *images;
	gchar                *api_origin;
	gchar                *image_origin;
} Fixture;

/* /search.json answers a search by a work's key with its people, and any
 * other with the search fixture. */
static void
handle(
	const AxisTestPlexRequest *request,
	AxisTestPlexAnswer        *answer,
	gpointer                   user_data
){
	gsize length = 0;
	gchar *text;

	if (strcmp(request->path, "/search.json") != 0) {
		answer->status = 404;
		return;
	}
	if (request->query != NULL && strstr(request->query, "q=key:/works/OL9000001W") != NULL)
		text = read_fixture("people-OL9000001W.json", &length);
	else
		text = read_fixture("search-works.json", &length);
	answer->status = 200;
	answer->content_type = g_strdup("application/json");
	answer->body = g_bytes_new_take(text, length);
}

/* A second provider of books, which answers its one work from memory: the
 * paperback is among that work's editions. */
static gboolean
other_title(
	const AxisMetaProviderInfo  *info,
	AxisMetaFetch               *fetch,
	AxisMetaKind                 kind,
	const gchar                 *id,
	AxisMetaTitle              **out,
	GError                     **error
){
	AxisMetaTitle *title;

	if (g_strcmp0(id, "BF1") != 0) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND, "no such work");
		return FALSE;
	}
	title = axis_meta_title_new(AXIS_META_KIND_BOOK);
	title->provider = g_strdup("bookfixture");
	title->provider_id = g_strdup("BF1");
	title->title = g_strdup("The Saltmere Ledger");
	title->detail = TRUE;
	title->adult_known = TRUE;
	axis_meta_title_add_id(title, "bookfixture", "BF1");
	title->book = axis_meta_book_new();
	axis_meta_book_add_credit(title->book, "BFA1", "Ann Example", "author");
	title->book->editions = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_book_edition_free);
	g_ptr_array_add(title->book->editions, edition_new("BFE1", PAPERBACK));
	*out = title;
	return TRUE;
}

static gboolean
other_search(
	const AxisMetaProviderInfo  *info,
	AxisMetaFetch               *fetch,
	AxisMetaKind                 kind,
	const gchar                 *text,
	gint                         year,
	guint                        page,
	GPtrArray                  **results,
	GError                     **error
){
	*results = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
	return TRUE;
}

static gboolean
other_find(
	const AxisMetaProviderInfo  *info,
	AxisMetaFetch               *fetch,
	AxisMetaKind                 kind,
	const gchar                 *scheme,
	const gchar                 *value,
	GPtrArray                  **results,
	GError                     **error
){
	*results = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
	return TRUE;
}

static gchar *
other_image_path(
	const AxisMetaProviderInfo *info,
	const gchar                *ref,
	AxisMetaArtSize             size
){
	return NULL;
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) png = axis_test_meta_png();
	g_autoptr(GError) error = NULL;
	AxisMetaTuning tuning;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	fx->dir = axis_test_storage_dir_new();
	fx->db = axis_test_db_new();
	if (fx->db == NULL)
		return;
	fx->pool = axis_test_jobs_pool(fx->db, 8);
	fx->data_path = g_build_filename(fx->dir, "data", NULL);
	fx->data = axis_data_dir_open(fx->data_path, &error);
	g_assert_no_error(error);
	fx->settings = axis_settings_new();
	fx->meta = axis_meta_new(fx->pool, fx->settings, fx->data, &error);
	g_assert_no_error(error);

	fx->api = axis_test_plex_new();
	fx->images = axis_test_plex_new();
	fx->api_origin = axis_test_plex_base(fx->api);
	fx->image_origin = axis_test_plex_base(fx->images);
	fx->info = *axis_meta_openlibrary_get_info();
	fx->info.api_origin = fx->api_origin;
	fx->info.image_origin = fx->image_origin;
	g_assert_true(axis_meta_add_provider(fx->meta, &fx->info, &error));
	memset(&fx->other, 0, sizeof(fx->other));
	fx->other.name = "bookfixture";
	fx->other.label = "Book fixture";
	fx->other.kinds = AXIS_META_KIND_BIT(AXIS_META_KIND_BOOK);
	fx->other.attribution = "Made-up details.";
	fx->other.api_origin = "http://127.0.0.1:9";
	fx->other.image_origin = "http://127.0.0.1:9";
	fx->other.default_rate = 50.0;
	fx->other.burst = 5;
	fx->other.search = other_search;
	fx->other.title = other_title;
	fx->other.find_by_external = other_find;
	fx->other.image_path = other_image_path;
	g_assert_true(axis_meta_add_provider(fx->meta, &fx->other, &error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_META_MODULE_ID, axis_meta_get_setting_table(fx->meta),
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, "books", contact_table, &error));
	g_assert_true(axis_settings_load(fx->settings, fx->pool, &error));
	g_assert_no_error(error);
	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 3000;
	tuning.background_ms = 8000;
	axis_meta_set_tuning(fx->meta, &tuning);

	axis_test_plex_route(fx->api, "/isbn/" PAPERBACK ".json", -1, AXIS_TEST_PLEX_REDIRECT, 302,
		"/books/OL9000101M.json", 0);
	axis_test_plex_route_file(fx->api, "/books/OL9000101M.json", -1, DIR "edition-OL9000101M.json");
	axis_test_plex_route_file(fx->api, "/works/OL9000001W.json", -1, DIR "work-OL9000001W.json");
	axis_test_plex_route_file(fx->api, "/works/OL9000001W/editions.json", -1, DIR "editions-OL9000001W.json");
	axis_test_plex_set_handler(fx->api, handle, NULL);
	axis_test_plex_route_full(fx->images, "/b/id/9000001-S.jpg", 200, "image/png", png, NULL);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	if (fx->meta != NULL) {
		axis_meta_stop(fx->meta);
		axis_meta_unref(fx->meta);
	}
	if (fx->settings != NULL)
		axis_settings_unref(fx->settings);
	axis_test_plex_free(fx->api);
	axis_test_plex_free(fx->images);
	g_free(fx->api_origin);
	g_free(fx->image_origin);
	if (fx->data != NULL)
		axis_data_dir_unref(fx->data);
	if (fx->pool != NULL)
		axis_db_pool_free(fx->pool);
	axis_test_db_free(fx->db);
	g_free(fx->data_path);
	axis_test_storage_dir_free(fx->dir);
	axis_test_log_reset();
	while (g_main_context_iteration(NULL, FALSE))
		;
}

AXIS_TEST_DB_CASES(Fixture, fx->db != NULL)

static gint64
query_int(
	Fixture     *fx,
	const gchar *sql
){
	g_autofree gchar *text = axis_test_db_query(fx->db, sql);

	return text != NULL ? g_ascii_strtoll(text, NULL, 10) : -1;
}

/* Spec (metadata): An ISBN.  Open Library is asked for that edition, and the
 * result names the work it belongs to, stored with its people and editions;
 * the same work is found again by another of its editions' ISBNs without a
 * request. */
static void
test_isbn(Fixture *fx, gconstpointer data)
{
	AxisMetaSearchAnswer answer;
	AxisMetaTitleAnswer title;
	g_autoptr(GError) error = NULL;
	const AxisMetaTitle *work;
	const AxisMetaBookEdition *paper = NULL;
	gint64 id;
	guint requests;
	guint i;

	g_assert_true(axis_meta_find(fx->meta, "openlibrary", AXIS_META_KIND_BOOK, AXIS_META_ISBN_SCHEME, PAPERBACK, WAIT,
		&answer, &error));
	g_assert_no_error(error);
	g_assert_null(answer.problem);
	g_assert_cmpuint(answer.titles->len, ==, 1);
	work = g_ptr_array_index(answer.titles, 0);
	g_assert_cmpint(work->kind, ==, AXIS_META_KIND_BOOK);
	g_assert_cmpstr(work->title, ==, "The Saltmere Ledger");
	g_assert_cmpstr(work->provider_id, ==, "OL9000001W");
	/* A list's record names its first author. */
	g_assert_cmpstr(credit_at(work, 0)->name, ==, "Ann Example");
	id = work->id;
	axis_meta_search_answer_clear(&answer);
	/* The edition, then the work, its people and its editions. */
	g_assert_cmpuint(axis_test_plex_count(fx->api, "/isbn/" PAPERBACK ".json"), ==, 1);
	g_assert_cmpuint(axis_test_plex_count(fx->api, "/books/OL9000101M.json"), ==, 1);
	g_assert_cmpuint(axis_test_plex_count(fx->api, "/works/OL9000001W.json"), ==, 1);
	g_assert_cmpuint(axis_test_plex_count(fx->api, "/works/OL9000001W/editions.json"), ==, 1);
	g_assert_cmpuint(axis_test_plex_count(fx->api, "/search.json"), ==, 1);

	/* Stored whole: the work once, of the kind book, its date's precision,
	 * its author under Open Library's key, its three editions. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_title WHERE kind = 'book'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_title WHERE kind = 'book' AND date_precision = 'month'"
		" AND release_date = '2019-03-01' AND subtitle = 'A Novel'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_book_author_key WHERE scheme = 'openlibrary'"
		" AND value = 'OL9000001A'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_book_edition"), ==, 3);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_book_edition_key WHERE value = 'OL9000101M'"), ==, 1);

	g_assert_true(axis_meta_get_title(fx->meta, id, WAIT, &title, &error));
	g_assert_no_error(error);
	g_assert_nonnull(title.title->book);
	g_assert_cmpuint(title.title->book->editions->len, ==, 3);
	for (i = 0; i < title.title->book->editions->len; i++) {
		const AxisMetaBookEdition *edition = g_ptr_array_index(title.title->book->editions, i);

		if (g_strcmp0(edition->isbn13, PAPERBACK) == 0)
			paper = edition;
	}
	g_assert_nonnull(paper);
	g_assert_cmpstr(paper->key, ==, "OL9000101M");
	g_assert_cmpstr(paper->format, ==, "print");
	g_assert_cmpstr(credit_at(title.title, 0)->key, ==, "OL9000001A");
	axis_meta_title_answer_clear(&title);

	/* Another edition's ISBN names the same stored work. */
	requests = axis_test_plex_n_requests(fx->api);
	g_assert_true(axis_meta_find_book_by_isbn(fx->meta, EBOOK, &id, &error));
	g_assert_no_error(error);
	g_assert_cmpint(id, ==, query_int(fx, "SELECT id FROM meta_title WHERE kind = 'book'"));
	g_assert_cmpuint(axis_test_plex_n_requests(fx->api), ==, requests);
}

/* Spec (metadata): Without a contact.  Many lookups at once, and no more
 * than one request a second reaches Open Library; the User-Agent names Axis
 * only.  With a contact it names it too, and the limit is three a second. */
typedef struct
{
	Fixture     *fx;
	const gchar *text;
} Ask;

static gpointer
ask_search(gpointer data)
{
	Ask *ask = data;
	AxisMetaSearchAnswer answer;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_meta_search(ask->fx->meta, "openlibrary", AXIS_META_KIND_BOOK, ask->text, 0, 15000, &answer,
		&error));
	g_assert_false(answer.saved);
	g_assert_no_error(error);
	axis_meta_search_answer_clear(&answer);
	return NULL;
}

static void
test_without_contact(Fixture *fx, gconstpointer data)
{
	static const gchar *const texts[] = { "saltmere", "orchard", "tidewater", "almanac" };
	Ask asks[G_N_ELEMENTS(texts)];
	GThread *threads[G_N_ELEMENTS(texts)];
	g_autoptr(GArray) times = NULL;
	g_autofree gchar *agent = NULL;
	g_autofree gchar *expected = NULL;
	g_autoptr(GError) error = NULL;
	AxisMetaProviderStatus status;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(texts); i++) {
		asks[i].fx = fx;
		asks[i].text = texts[i];
		threads[i] = g_thread_new("ask", ask_search, &asks[i]);
	}
	for (i = 0; i < G_N_ELEMENTS(texts); i++)
		g_thread_join(threads[i]);
	times = axis_test_plex_request_times(fx->api);
	/* Two requests a search: by every field, and by the authors' names. */
	g_assert_cmpuint(times->len, ==, 2 * G_N_ELEMENTS(texts));
	for (i = 1; i < times->len; i++) {
		gint64 gap = g_array_index(times, gint64, i) - g_array_index(times, gint64, i - 1);

		/* A second apart, less the scheduler's slack. */
		if (gap < 900 * 1000)
			g_error("requests %u and %u were %" G_GINT64_FORMAT " ms apart", i - 1, i, gap / 1000);
	}
	agent = axis_test_plex_last_header(fx->api, "/search.json", "User-Agent");
	g_assert_true(g_str_has_prefix(agent, "Axis/"));
	g_assert_null(strchr(agent, '('));
	g_assert_null(strchr(agent, '@'));
	axis_meta_provider_status(fx->meta, 0, &status);
	g_assert_cmpfloat(status.limit.rate, ==, 1.0);
	axis_meta_provider_status_clear(&status);

	/* With a contact: named, and three a second. */
	g_assert_true(axis_settings_set(fx->settings, "books.contact", CONTACT, &error));
	g_assert_no_error(error);
	asks[0].text = "harbour clerk";
	ask_search(&asks[0]);
	g_free(agent);
	agent = axis_test_plex_last_header(fx->api, "/search.json", "User-Agent");
	expected = g_strdup_printf("Axis/%s (" CONTACT ")", AXIS_VERSION);
	g_assert_cmpstr(agent, ==, expected);
	axis_meta_provider_status(fx->meta, 0, &status);
	g_assert_cmpfloat(status.limit.rate, ==, 3.0);
	axis_meta_provider_status_clear(&status);
}

/* A cover is asked for by its cover id at the size wanted, from the covers
 * host, with no credential. */
static void
test_cover(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *hash = NULL;
	g_autofree gchar *transcript = NULL;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_meta_artwork_fetch(fx->meta, "openlibrary", "/b/id/9000001", AXIS_META_ART_POSTER_SMALL, &hash,
		&error));
	g_assert_no_error(error);
	g_assert_nonnull(hash);
	g_assert_cmpuint(axis_test_plex_count(fx->images, "/b/id/9000001-S.jpg"), ==, 1);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->api), ==, 0);
	transcript = axis_test_plex_transcript(fx->images);
	g_assert_null(strstr(transcript, "Authorization"));
	g_assert_null(strstr(transcript, "Cookie"));
}

/* Spec (metadata): Found twice.  A work stored from another provider is
 * found again through Open Library by an ISBN of one of its editions: one
 * stored work holds both providers' keys, its record stays the first
 * provider's, and the edition is one, known under both keys. */
static void
test_found_twice(Fixture *fx, gconstpointer data)
{
	AxisMetaTitleAnswer first;
	AxisMetaSearchAnswer found;
	g_autoptr(GError) error = NULL;
	gint64 id;

	g_assert_true(axis_meta_lookup(fx->meta, "bookfixture", AXIS_META_KIND_BOOK, "BF1", WAIT, &first, &error));
	g_assert_no_error(error);
	g_assert_nonnull(first.title);
	id = first.title->id;
	axis_meta_title_answer_clear(&first);

	g_assert_true(axis_meta_find(fx->meta, "openlibrary", AXIS_META_KIND_BOOK, AXIS_META_ISBN_SCHEME, PAPERBACK, WAIT,
		&found, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(found.titles->len, ==, 1);
	g_assert_cmpint(((AxisMetaTitle *)g_ptr_array_index(found.titles, 0))->id, ==, id);
	axis_meta_search_answer_clear(&found);

	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_title WHERE kind = 'book'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_external_id WHERE kind = 'book' AND scheme IN"
		" ('bookfixture', 'openlibrary')"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_title WHERE provider = 'bookfixture'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_book_edition WHERE isbn13 = '" PAPERBACK "'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(DISTINCT k.scheme) FROM meta_book_edition_key k"
		" JOIN meta_book_edition e ON e.id = k.edition_id WHERE e.isbn13 = '" PAPERBACK "'"), ==, 2);
	/* Open Library's other editions are added to the work. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_book_edition"), ==, 3);
	/* The record's people stay the first provider's. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_book_credit c JOIN meta_book_author_key k"
		" ON k.author_id = c.author_id WHERE k.scheme = 'bookfixture'"), ==, 1);
}

/* While the Books module is off, Open Library is not asked: not for a
 * search, a lookup, a cover or the refresh of a stored book. */
static void
test_switched_off(Fixture *fx, gconstpointer data)
{
	AxisMetaSearchAnswer answer;
	AxisMetaRefreshReport report;
	g_autofree gchar *hash = NULL;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_meta_find(fx->meta, "openlibrary", AXIS_META_KIND_BOOK, AXIS_META_ISBN_SCHEME, PAPERBACK, WAIT,
		&answer, &error));
	axis_meta_search_answer_clear(&answer);
	axis_test_plex_reset_requests(fx->api);
	axis_test_db_exec(fx->db, "UPDATE meta_title SET detail_fetched_at = now() - interval '400 days',"
		" fetched_at = now() - interval '400 days', viewed_at = now()");

	axis_meta_set_kind_enabled(fx->meta, AXIS_META_KIND_BOOK, FALSE);
	g_assert_false(axis_meta_search(fx->meta, "openlibrary", AXIS_META_KIND_BOOK, "saltmere", 0, WAIT, &answer,
		&error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID);
	g_assert_nonnull(strstr(error->message, "Books module is off"));
	g_clear_error(&error);
	g_assert_false(axis_meta_artwork_fetch(fx->meta, "openlibrary", "/b/id/9000001", AXIS_META_ART_POSTER_SMALL,
		&hash, &error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE);
	g_clear_error(&error);
	g_assert_true(axis_meta_run_refresh(fx->meta, NULL, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.titles, ==, 0);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->api), ==, 0);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->images), ==, 0);

	/* On again: asked as before. */
	axis_meta_set_kind_enabled(fx->meta, AXIS_META_KIND_BOOK, TRUE);
	g_assert_true(axis_meta_run_refresh(fx->meta, NULL, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.titles, ==, 1);
	g_assert_cmpuint(axis_test_plex_count(fx->api, "/works/OL9000001W.json"), ==, 1);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/meta/openlibrary/parse/search", test_parse_search);
	g_test_add_func("/meta/openlibrary/parse/work", test_parse_work);
	g_test_add_func("/meta/openlibrary/parse/editions", test_parse_editions);
	g_test_add_func("/meta/openlibrary/parse/refused", test_parse_refused);
	g_test_add_func("/meta/openlibrary/dates", test_dates);
	g_test_add_func("/meta/openlibrary/declaration", test_declaration);
	g_test_add_func("/meta/books/isbn-forms", test_isbns);
	g_test_add_func("/meta/books/check", test_book_check);
	AXIS_TEST_ADD_DB_CASE("/meta/openlibrary/isbn", Fixture, NULL, test_isbn);
	AXIS_TEST_ADD_DB_CASE("/meta/openlibrary/without-contact", Fixture, NULL, test_without_contact);
	AXIS_TEST_ADD_DB_CASE("/meta/openlibrary/cover", Fixture, NULL, test_cover);
	AXIS_TEST_ADD_DB_CASE("/meta/openlibrary/switched-off", Fixture, NULL, test_switched_off);
	AXIS_TEST_ADD_DB_CASE("/meta/books/found-twice", Fixture, NULL, test_found_twice);
	return g_test_run();
}
