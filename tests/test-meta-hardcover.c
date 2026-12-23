/*
 * test-meta-hardcover.c - Hardcover as the books' details provider
 * (add-books-module, task 1.3): its answers read strictly, the sign-in by
 * the device authorization grant on the Book details page, the rotating
 * refresh token kept safe, the day's budget, and Open Library answering
 * when Hardcover does not; with the real shell on loopback, stand-ins of
 * Hardcover and Open Library on loopback, and a real database
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (metadata): A work with its series; An answer of another
 * shape; A book of another shape in a list; A question that no longer
 * fits, and an error of Hardcover's own; Signed in; Refused; A search by an
 * author's name; A cover from Hardcover; The refresh's share is spent.
 *
 * No request ever goes to Hardcover or Open Library: the stand-ins are
 * tests/axis-test-hardcover.h and tests/axis-test-books.h, answering the
 * made-up fixtures of tests/fixtures/hardcover and tests/fixtures/openlibrary.
 * They prove that Axis follows what src/meta/axis-meta-hardcover-assumed.h
 * assumes of Hardcover, not that Hardcover does (task 1.5 tries that).
 *
 * With AXIS_TEST_BOOKS_PAGES set to a directory, the pages are also saved
 * there, for looking at in a browser.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <glib.h>
#include <htmx-glib.h>
#include <libsoup/soup.h>
#include <string.h>

#include "axis-test-books.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-hardcover.h"
#include "axis-test-jobs.h"
#include "axis-test-library.h"
#include "axis-test-web.h"
#include "check/axis-database-check.h"
#include "core/axis-data-dir.h"
#include "core/axis-module-state.h"
#include "db/axis-db-pool.h"
#include "download/axis-download.h"
#include "indexer/axis-indexer.h"
#include "meta/axis-meta.h"
#include "meta/axis-meta-book.h"
#include "meta/axis-meta-hardcover.h"
#include "meta/axis-meta-hardcover-assumed.h"
#include "meta/axis-meta-hardcover-parse.h"
#include "meta/axis-meta-json.h"
#include "meta/axis-meta-oauth-parse.h"
#include "modules/books/axis-books.h"
#include "modules/books/axis-books-follows.h"
#include "modules/books/axis-books-private.h"
#include "quality/axis-quality-store.h"
#include "web/axis-session-store.h"
#include "web/axis-web.h"
#include "web/axis-web-auth.h"
#include "web/axis-web-downloads.h"
#include "web/axis-web-indexers.h"
#include "web/axis-web-meta.h"
#include "web/axis-web-quality.h"
#include "web/axis-web-settings.h"

#define DIR "tests/fixtures/hardcover/"
#define WAIT 5000
#define REFRESH_SETTING "metadata.hardcover_refresh_token"
#define ALL_LEVELS (G_LOG_LEVEL_DEBUG | G_LOG_LEVEL_INFO | G_LOG_LEVEL_MESSAGE | G_LOG_LEVEL_WARNING | \
	G_LOG_LEVEL_CRITICAL)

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

static AxisMetaTitle *
parse_work(
	const gchar *name,
	const gchar *id
){
	gsize length = 0;
	g_autofree gchar *text = read_fixture(name, &length);
	g_autoptr(GError) error = NULL;
	AxisMetaHardcoverLeftOut left = { 0 };
	AxisMetaTitle *title = NULL;
	gint64 canonical = -1;

	if (!axis_meta_hardcover_parse_work(text, length, id, &title, &canonical, &left, &error))
		g_error("%s was not read: %s", name, error->message);
	g_assert_cmpint(canonical, ==, 0);
	g_assert_cmpuint(left.count, ==, 0);
	g_assert_null(left.why);
	return title;
}

static const AxisMetaBookSeries *
series_at(
	const AxisMetaTitle *title,
	guint                i
){
	g_assert_nonnull(title->book->series);
	g_assert_cmpuint(i, <, title->book->series->len);
	return g_ptr_array_index(title->book->series, i);
}

static const AxisMetaBookEdition *
edition_at(
	const AxisMetaTitle *title,
	guint                i
){
	g_assert_nonnull(title->book->editions);
	g_assert_cmpuint(i, <, title->book->editions->len);
	return g_ptr_array_index(title->book->editions, i);
}

static const AxisMetaBookCredit *
credit_at(
	const AxisMetaTitle *title,
	guint                i
){
	g_assert_nonnull(title->book->credits);
	g_assert_cmpuint(i, <, title->book->credits->len);
	return g_ptr_array_index(title->book->credits, i);
}

/* A work with its people by role, its places in series, and its editions
 * (the paperback given twice read once), as the store takes them. */
static void
test_parse_work(void)
{
	g_autoptr(AxisMetaTitle) gate = parse_work("work-9100003.json", AXIS_TEST_HARDCOVER_GATE);
	g_autoptr(AxisMetaTitle) omnibus = parse_work("work-9100004.json", "9100004");
	const AxisMetaBookSeries *series;
	const AxisMetaBookEdition *edition;

	g_assert_cmpstr(gate->provider, ==, AXIS_META_HARDCOVER_NAME);
	g_assert_cmpstr(gate->provider_id, ==, AXIS_TEST_HARDCOVER_GATE);
	g_assert_cmpstr(gate->title, ==, "The Copperfen Gate");
	g_assert_cmpstr(gate->book->subtitle, ==, "A Saltmere Tale");
	g_assert_cmpstr(gate->release_date, ==, "2021-04-06");
	g_assert_cmpint(gate->year, ==, 2021);
	g_assert_cmpint(gate->book->precision, ==, AXIS_META_DATE_DAY);
	g_assert_true(gate->detail);
	g_assert_true(gate->adult_known);
	g_assert_false(gate->book->compilation);
	g_assert_false(gate->book->partial);
	/* Its cover, on Hardcover's image host: the path is the reference. */
	g_assert_cmpstr(gate->poster_ref, ==, AXIS_TEST_HARDCOVER_GATE_COVER);
	g_assert_cmpstr(gate->overview, ==, "A made-up third tale of the Saltmere Cycle.");
	g_assert_cmpstr(axis_meta_title_get_id(gate, AXIS_META_HARDCOVER_NAME), ==, AXIS_TEST_HARDCOVER_GATE);
	g_assert_true(axis_meta_title_check(gate, AXIS_META_HARDCOVER_NAME, NULL));

	/* Its people: the author (no role said), a translator, and a foreword's
	 * writer, who is a contributor. */
	g_assert_cmpuint(gate->book->credits->len, ==, 3);
	g_assert_cmpstr(credit_at(gate, 0)->name, ==, "Ann Example");
	g_assert_cmpstr(credit_at(gate, 0)->role, ==, "author");
	g_assert_cmpstr(credit_at(gate, 0)->key, ==, "8100001");
	g_assert_cmpstr(credit_at(gate, 1)->name, ==, "Bea Sample");
	g_assert_cmpstr(credit_at(gate, 1)->role, ==, "translator");
	g_assert_cmpstr(credit_at(gate, 2)->role, ==, "contributor");

	/* Book 3 of five main books of "Saltmere Cycle", and in a series without
	 * a place. */
	g_assert_cmpuint(gate->book->series->len, ==, 2);
	series = series_at(gate, 0);
	g_assert_cmpstr(series->key, ==, "7100001");
	g_assert_cmpstr(series->name, ==, "Saltmere Cycle");
	g_assert_cmpstr(series->position, ==, "3");
	g_assert_cmpint(series->works, ==, 5);
	g_assert_true(series->main);
	series = series_at(gate, 1);
	g_assert_cmpstr(series->name, ==, "Made-up Harbour Tales");
	g_assert_null(series->position);
	g_assert_cmpint(series->works, ==, -1);
	g_assert_false(series->main);

	/* Its editions: printed, ebook, audio, a translation; the paperback's
	 * second record is left out. */
	g_assert_cmpuint(gate->book->editions->len, ==, 4);
	edition = edition_at(gate, 0);
	g_assert_cmpstr(edition->key, ==, "6100003");
	g_assert_cmpstr(edition->isbn13, ==, AXIS_TEST_HARDCOVER_GATE_ISBN);
	g_assert_cmpstr(edition->isbn10, ==, "0000000035");
	g_assert_cmpstr(edition->format, ==, "print");
	g_assert_cmpstr(edition->language, ==, "eng");
	g_assert_cmpstr(edition->publisher, ==, "Made-up House");
	g_assert_cmpstr(edition->date, ==, "2021-04-06");
	edition = edition_at(gate, 1);
	g_assert_cmpstr(edition->isbn13, ==, "9780000000040");
	g_assert_cmpstr(edition->asin, ==, "B000000002");
	g_assert_cmpstr(edition->format, ==, "ebook");
	edition = edition_at(gate, 2);
	g_assert_null(edition->isbn13);
	g_assert_cmpstr(edition->format, ==, "audio");
	g_assert_null(edition->language);
	g_assert_null(edition->publisher);
	edition = edition_at(gate, 3);
	g_assert_cmpstr(edition->language, ==, "fre");
	g_assert_cmpstr(edition->title, ==, "La Porte de Copperfen");
	g_assert_true(axis_meta_book_check(gate->book, AXIS_META_HARDCOVER_NAME, NULL));

	/* An omnibus of books 1 to 3: a compilation, in the series but not one
	 * of its main books.  Its cover is on another host: not read. */
	g_assert_true(omnibus->book->compilation);
	g_assert_null(omnibus->poster_ref);
	g_assert_null(omnibus->overview);
	series = series_at(omnibus, 0);
	g_assert_cmpstr(series->position, ==, "1-3");
	g_assert_false(series->main);
}

/* A search: the ids in order (numbers and strings of digits), then the
 * books in that order, the duplicate merged into another left out. */
static void
test_parse_search(void)
{
	gsize length = 0;
	g_autofree gchar *found = read_fixture("search.json", &length);
	g_autofree gchar *books = NULL;
	g_autofree gchar *empty = NULL;
	g_autofree gchar *isbn = NULL;
	g_autoptr(GArray) ids = NULL;
	g_autoptr(GPtrArray) titles = NULL;
	g_autoptr(GError) error = NULL;
	const AxisMetaTitle *title;
	gint64 book = -1;
	gint64 count = -2;

	g_assert_true(axis_meta_hardcover_parse_search(found, length, &ids, &count, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpint(count, ==, 4);
	g_assert_cmpuint(ids->len, ==, 4);
	g_assert_cmpint(g_array_index(ids, gint64, 0), ==, 9100003);
	g_assert_cmpint(g_array_index(ids, gint64, 1), ==, 9100001);
	g_assert_cmpint(g_array_index(ids, gint64, 3), ==, 9100099);

	books = read_fixture("books.json", &length);
	g_assert_true(axis_meta_hardcover_parse_books(books, length, ids, &titles, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(titles->len, ==, 3);
	title = g_ptr_array_index(titles, 0);
	g_assert_cmpstr(title->provider_id, ==, "9100003");
	g_assert_cmpstr(title->title, ==, "The Copperfen Gate");
	g_assert_cmpstr(title->poster_ref, ==, AXIS_TEST_HARDCOVER_GATE_COVER);
	g_assert_false(title->detail);
	g_assert_null(title->book->series);
	g_assert_null(title->book->editions);
	title = g_ptr_array_index(titles, 1);
	g_assert_cmpstr(title->provider_id, ==, "9100001");
	g_assert_cmpstr(title->release_date, ==, "2019-03-12");
	g_assert_null(title->poster_ref);
	title = g_ptr_array_index(titles, 2);
	g_assert_cmpstr(title->provider_id, ==, "9100004");
	g_assert_true(title->book->compilation);
	g_assert_null(title->poster_ref);

	empty = read_fixture("search-empty.json", &length);
	g_clear_pointer(&ids, g_array_unref);
	g_assert_true(axis_meta_hardcover_parse_search(empty, length, &ids, &count, NULL, &error));
	g_assert_cmpuint(ids->len, ==, 0);
	g_assert_cmpint(count, ==, 0);
	/* No count: the page is read all the same. */
	g_clear_pointer(&ids, g_array_unref);
	{
		static const gchar no_count[] = "{\"data\": {\"search\": {\"ids\": [9100001], \"results\": null}}}";

		g_assert_true(axis_meta_hardcover_parse_search(no_count, sizeof(no_count) - 1, &ids, &count, NULL, &error));
	}
	g_assert_cmpuint(ids->len, ==, 1);
	g_assert_cmpint(count, ==, -1);

	isbn = read_fixture("isbn-9100003.json", &length);
	g_assert_true(axis_meta_hardcover_parse_isbn(isbn, length, &book, NULL, &error));
	g_assert_cmpint(book, ==, 9100003);
	g_free(isbn);
	isbn = read_fixture("isbn-none.json", &length);
	g_assert_true(axis_meta_hardcover_parse_isbn(isbn, length, &book, NULL, &error));
	g_assert_cmpint(book, ==, 0);
}

static void
assert_unreadable(
	const gchar *text,
	const gchar *id
){
	g_autoptr(GError) error = NULL;
	AxisMetaHardcoverLeftOut left = { 0 };
	AxisMetaTitle *title = NULL;
	gint64 canonical = 0;

	g_assert_false(axis_meta_hardcover_parse_work(text, strlen(text), id, &title, &canonical, &left, &error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE);
	g_assert_null(title);
	g_assert_cmpuint(left.count, ==, 0);
	g_assert_true(g_str_has_prefix(error->message, "Hardcover's answer cannot be read: "));
}

/* What is not read: a field of the work of another type, an answer whose
 * question no longer fits, a book other than the one asked for, and a
 * missing book. */
static void
test_parse_refusals(void)
{
	gsize length = 0;
	g_autofree gchar *other = read_fixture("work-other-shape.json", &length);
	g_autofree gchar *errors = read_fixture("errors.json", &length);
	g_autofree gchar *missing = read_fixture("work-missing.json", &length);
	g_autofree gchar *gate = read_fixture("work-9100003.json", &length);
	g_autoptr(GError) error = NULL;
	g_autoptr(GArray) ids = NULL;
	AxisMetaTitle *title = NULL;
	gint64 canonical = 0;
	gint64 count = 0;
	static const gchar *const not_shaped[] = {
		"{\"data\": {\"books_by_pk\": {\"id\": \"9100003\"}}}",
		"{\"data\": {\"books_by_pk\": []}}",
		"{\"data\": null}",
		"{\"data\": {\"books_by_pk\": {\"id\": 9100003, \"title\": 7}}}",
		"[]",
		"{\"data\": {\"books_by_pk\": null}, \"errors\": 7}",
		"{\"data\": {\"books_by_pk\": null}, \"errors\": [\"made up\"]}",
	};
	guint i;

	assert_unreadable(other, AXIS_TEST_HARDCOVER_GATE);
	{
		AxisMetaHardcoverLeftOut left = { 0 };

		g_assert_false(axis_meta_hardcover_parse_work(other, strlen(other), AXIS_TEST_HARDCOVER_GATE, &title,
			&canonical, &left, &error));
		g_assert_cmpstr(error->message, ==, "Hardcover's answer cannot be read: the release_year of the book is not a "
			"whole number");
		g_clear_error(&error);
	}
	assert_unreadable(errors, AXIS_TEST_HARDCOVER_GATE);
	assert_unreadable(gate, "9100004");
	for (i = 0; i < G_N_ELEMENTS(not_shaped); i++)
		assert_unreadable(not_shaped[i], AXIS_TEST_HARDCOVER_GATE);
	g_assert_false(axis_meta_hardcover_parse_work(missing, strlen(missing), "9100005", &title, &canonical, NULL,
		&error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND);
	g_clear_error(&error);
	/* A search none of whose ids is a number. */
	g_assert_false(axis_meta_hardcover_parse_search("{\"data\": {\"search\": {\"ids\": [\"9a\"]}}}", 37, &ids,
		&count, NULL, &error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE);
	g_assert_cmpstr(error->message, ==, "Hardcover's answer cannot be read: no id of its list could be read: an id of "
		"the search is not a number");
	g_assert_null(ids);
	g_assert_true(axis_meta_hardcover_id_valid("9100003"));
	g_assert_false(axis_meta_hardcover_id_valid("09100003"));
	g_assert_false(axis_meta_hardcover_id_valid("91000031234567"));
	g_assert_false(axis_meta_hardcover_id_valid("9100003 "));
}

/* @name's text with each @from replaced by @to (pairs, NULL-terminated). */
static gchar *
fixture_with(
	const gchar *name,
	...
){
	gsize length = 0;
	g_autofree gchar *text = read_fixture(name, &length);
	GString *out = g_string_new(text);
	const gchar *from;
	va_list args;

	va_start(args, name);
	while ((from = va_arg(args, const gchar *)) != NULL) {
		const gchar *to = va_arg(args, const gchar *);

		if (g_string_replace(out, from, to, 1) != 1)
			g_error("'%s' is not in %s", from, name);
	}
	va_end(args);
	return g_string_free(out, FALSE);
}

/* add-books-module, task 15.10.  An entry of another shape, or one Axis does
 * not keep, is left out of a list with its reason, and the rest of the
 * answer is read: a book of a search's books (one of three left out, the
 * search read with two), a place and an edition of a work, a place of a
 * series (the list is then cut), a book and an edition of an author's
 * books, an id of a search and an edition of an ISBN.  A list with entries
 * none of which could be read is no list Axis reads. */
static void
test_parse_left_out(void)
{
	static const gint64 asked[] = { 9100003, 9100001, 9100004, 9100099 };
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GPtrArray) titles = NULL;
	g_autoptr(GError) error = NULL;
	AxisMetaHardcoverLeftOut left = { 0 };
	gsize length = 0;
	gchar *text;

	g_array_append_vals(ids, asked, G_N_ELEMENTS(asked));

	/* The omnibus's compilation as text: left out, the two others read. */
	text = read_fixture("books-other-shape.json", &length);
	g_assert_true(axis_meta_hardcover_parse_books(text, length, ids, &titles, &left, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(titles->len, ==, 2);
	g_assert_cmpstr(((AxisMetaTitle *)g_ptr_array_index(titles, 0))->provider_id, ==, "9100003");
	g_assert_cmpstr(((AxisMetaTitle *)g_ptr_array_index(titles, 1))->provider_id, ==, "9100001");
	g_assert_cmpuint(left.count, ==, 1);
	g_assert_cmpuint(left.works, ==, 1);
	g_assert_cmpstr(left.why, ==, "the compilation of a book is not true or false");
	g_assert_cmpint(left.id, ==, 9100004);
	axis_meta_hardcover_left_out_clear(&left);
	g_clear_pointer(&titles, g_ptr_array_unref);
	g_free(text);

	/* Its compilation null: not one, and read. */
	text = fixture_with("books.json", "\"compilation\": true", "\"compilation\": null", NULL);
	g_assert_true(axis_meta_hardcover_parse_books(text, strlen(text), ids, &titles, &left, &error));
	g_assert_cmpuint(titles->len, ==, 3);
	g_assert_false(((AxisMetaTitle *)g_ptr_array_index(titles, 2))->book->compilation);
	g_assert_cmpuint(left.count, ==, 0);
	g_clear_pointer(&titles, g_ptr_array_unref);
	g_free(text);

	/* A person of a book with an author of another shape: the book is left
	 * out whole. */
	text = fixture_with("books.json", "\"name\": \"Bea Sample\"", "\"name\": 7", NULL);
	g_assert_true(axis_meta_hardcover_parse_books(text, strlen(text), ids, &titles, &left, &error));
	g_assert_cmpuint(titles->len, ==, 2);
	g_assert_cmpstr(left.why, ==, "the name of a person of a book is not text");
	g_assert_cmpint(left.id, ==, 9100003);
	axis_meta_hardcover_left_out_clear(&left);
	g_clear_pointer(&titles, g_ptr_array_unref);
	g_free(text);

	/* Every book of another shape: no list Axis reads. */
	{
		static const gchar none[] = "{\"data\": {\"books\": [{\"id\": 9100003}, {\"id\": \"9100001\"}]}}";

		g_assert_false(axis_meta_hardcover_parse_books(none, sizeof(none) - 1, ids, &titles, &left, &error));
		g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE);
		g_assert_cmpstr(error->message, ==, "Hardcover's answer cannot be read: no book of its list could be read: a "
			"book has no title");
		g_assert_null(titles);
		g_assert_cmpuint(left.count, ==, 0);
		g_clear_error(&error);
	}

	/* A work: a place in a series and an edition of another shape are left
	 * out, the work read with the rest. */
	text = fixture_with("work-9100003.json", "\"position\": 3,", "\"position\": \"three\",",
		"\"reading_format_id\": 2,", "\"reading_format_id\": \"audio\",", NULL);
	{
		AxisMetaTitle *work = NULL;
		gint64 canonical = -1;

		g_assert_true(axis_meta_hardcover_parse_work(text, strlen(text), AXIS_TEST_HARDCOVER_GATE, &work, &canonical,
			&left, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(work->book->series->len, ==, 1);
		g_assert_cmpstr(series_at(work, 0)->name, ==, "Made-up Harbour Tales");
		/* Its places are not all there: the stored ones stay (15.26). */
		g_assert_true(work->book->series_partial);
		g_assert_cmpuint(work->book->editions->len, ==, 3);
		g_assert_cmpuint(left.count, ==, 2);
		g_assert_cmpuint(left.works, ==, 0);
		g_assert_cmpstr(left.why, ==, "the position of a place of the book in a series is not a number");
		g_assert_cmpint(left.id, ==, 7100001);
		axis_meta_hardcover_left_out_clear(&left);
		axis_meta_title_free(work);
	}
	g_free(text);
	/* As it is: all its places. */
	text = read_fixture("work-9100003.json", &length);
	{
		AxisMetaTitle *work = NULL;
		gint64 canonical = -1;

		g_assert_true(axis_meta_hardcover_parse_work(text, length, AXIS_TEST_HARDCOVER_GATE, &work, &canonical, &left,
			&error));
		g_assert_cmpuint(work->book->series->len, ==, 2);
		g_assert_false(work->book->series_partial);
		g_assert_cmpuint(left.count, ==, 0);
		axis_meta_title_free(work);
	}
	g_free(text);

	/* A series' place of another shape: left out, and the list is cut (a
	 * book left out may be a member: none is taken out of the series). */
	text = fixture_with("series-7100001.json", "\"position\": 2,", "\"position\": \"two\",", NULL);
	{
		AxisMetaSeriesList *list = NULL;

		g_assert_true(axis_meta_hardcover_parse_series(text, strlen(text), "7100001", &list, &left, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(list->titles->len, ==, 4);
		g_assert_true(list->cut);
		g_assert_cmpuint(left.count, ==, 1);
		g_assert_cmpuint(left.works, ==, 1);
		g_assert_cmpint(left.id, ==, 9100002);
		axis_meta_hardcover_left_out_clear(&left);
		axis_meta_series_list_free(list);
	}
	g_free(text);
	/* As it is: whole. */
	text = read_fixture("series-7100001.json", &length);
	{
		AxisMetaSeriesList *list = NULL;

		g_assert_true(axis_meta_hardcover_parse_series(text, length, "7100001", &list, &left, &error));
		g_assert_false(list->cut);
		g_assert_cmpuint(left.count, ==, 0);
		axis_meta_series_list_free(list);
	}
	g_free(text);

	/* A series whose entries left out leave nothing Axis keeps: no list
	 * Axis reads, never one that lists no book (15.27).  Its places of
	 * another shape, or its books. */
	{
		static const gchar *const nothing_kept[] = {
			"{\"data\": {\"book_series\": [{\"position\": \"one\", \"series\": {\"id\": 7100001, \"name\": "
			"\"Saltmere Cycle\"}, \"book\": {\"id\": 9100001, \"title\": \"The Saltmere Ledger\"}}, {\"position\": 2, "
			"\"series\": {\"id\": 7100001, \"name\": \"Saltmere Cycle\"}, \"book\": {\"id\": 9100002, \"title\": "
			"\"The Brinewater Oath\", \"canonical_id\": 9100001}}]}}",
			"{\"data\": {\"book_series\": [{\"position\": 1, \"series\": {\"id\": 7100001, \"name\": "
			"\"Saltmere Cycle\"}, \"book\": {\"id\": 9100001, \"title\": 7}}]}}",
			"{\"data\": {\"book_series\": [{\"position\": \"one\", \"series\": {\"id\": 7100001, \"name\": "
			"\"Saltmere Cycle\"}, \"book\": {\"id\": 9100001, \"title\": \"The Saltmere Ledger\"}}]}}",
		};
		static const gchar merged_only[] = "{\"data\": {\"book_series\": [{\"position\": 1, \"details\": null, "
			"\"compilation\": false, \"series\": {\"id\": 7100001, \"name\": \"Saltmere Cycle\", \"primary_books_count\": "
			"3}, \"book\": {\"id\": 9100002, \"title\": \"The Brinewater Oath\", \"subtitle\": null, "
			"\"release_date\": null, \"release_year\": null, \"compilation\": false, \"is_partial_book\": false, "
			"\"canonical_id\": 9100001, \"image\": null, \"contributions\": []}}]}}";
		AxisMetaSeriesList *list = NULL;
		guint i;

		for (i = 0; i < G_N_ELEMENTS(nothing_kept); i++) {
			g_assert_false(axis_meta_hardcover_parse_series(nothing_kept[i], strlen(nothing_kept[i]), "7100001", &list,
				&left, &error));
			g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE);
			g_assert_true(g_str_has_prefix(error->message, "Hardcover's answer cannot be read: no "));
			g_assert_nonnull(strstr(error->message, " of its list could be read: "));
			g_assert_null(list);
			g_clear_error(&error);
		}
		/* Nothing left out, and no book kept: none listed. */
		g_assert_false(axis_meta_hardcover_parse_series(merged_only, sizeof(merged_only) - 1, "7100001", &list, &left,
			&error));
		g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND);
		g_clear_error(&error);
	}

	/* An author's books: an edition's language of another shape is left out
	 * of the book's languages; a book of another shape is left out. */
	text = fixture_with("author-8100001.json", "\"code2\": \"de\"", "\"code2\": 7", "\"release_year\": 2022,",
		"\"release_year\": \"2022\",", NULL);
	{
		guint entries = 0;

		g_assert_true(axis_meta_hardcover_parse_author_works(text, strlen(text), &titles, &entries, &left, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(entries, ==, 8);
		g_assert_cmpuint(titles->len, ==, 6);
		g_assert_cmpuint(left.count, ==, 2);
		g_assert_cmpuint(left.works, ==, 1);
		g_assert_nonnull(left.why);
		axis_meta_hardcover_left_out_clear(&left);
		g_clear_pointer(&titles, g_ptr_array_unref);
	}
	g_free(text);

	/* An id of a search and an edition of an ISBN. */
	{
		static const gchar search[] = "{\"data\": {\"search\": {\"ids\": [\"9a\", 9100001, true]}}}";
		static const gchar isbn[] = "{\"data\": {\"editions\": [{\"book_id\": \"x\"}, {\"book_id\": 9100003}]}}";
		static const gchar isbn_none[] = "{\"data\": {\"editions\": [{\"book_id\": \"x\"}]}}";
		g_autoptr(GArray) found = NULL;
		gint64 count = 0;
		gint64 book = 0;

		g_assert_true(axis_meta_hardcover_parse_search(search, sizeof(search) - 1, &found, &count, &left, &error));
		g_assert_cmpuint(found->len, ==, 1);
		g_assert_cmpint(g_array_index(found, gint64, 0), ==, 9100001);
		g_assert_cmpuint(left.count, ==, 2);
		g_assert_cmpuint(left.works, ==, 0);
		axis_meta_hardcover_left_out_clear(&left);
		g_assert_true(axis_meta_hardcover_parse_isbn(isbn, sizeof(isbn) - 1, &book, &left, &error));
		g_assert_cmpint(book, ==, 9100003);
		g_assert_cmpuint(left.count, ==, 1);
		g_assert_cmpstr(left.why, ==, "the book_id of an edition is not a whole number above 0");
		axis_meta_hardcover_left_out_clear(&left);
		g_assert_false(axis_meta_hardcover_parse_isbn(isbn_none, sizeof(isbn_none) - 1, &book, &left, &error));
		g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE);
		g_assert_cmpint(book, ==, 0);
		g_clear_error(&error);
	}
}

/* add-books-module, task 15.11.  A GraphQL error: the first one's code tells
 * a question that no longer fits Hardcover (unreadable, a newer version of
 * Axis needed) from one Hardcover could not answer just now (no answer,
 * tried again later); its message is cut and cleaned. */
static void
test_parse_graphql_errors(void)
{
	gsize length = 0;
	g_autofree gchar *old = read_fixture("errors.json", &length);
	g_autofree gchar *busy = read_fixture("graphql-busy.json", &length);
	g_autoptr(GError) error = NULL;
	g_autoptr(GString) long_message = g_string_new("{\"errors\": [{\"message\": \"made\\u0007 up");
	AxisMetaTitle *title = NULL;
	gint64 canonical = 0;
	guint i;
	static const gchar *const unavailable[] = {
		"{\"errors\": [{\"message\": \"timeout\", \"extensions\": {\"code\": \"unexpected\"}}]}",
		"{\"data\": null, \"errors\": [{\"message\": \"made up\"}]}",
		"{\"errors\": [{\"message\": \"made up\", \"extensions\": {\"code\": \"too-many-requests\"}}]}",
	};

	g_assert_false(axis_meta_hardcover_parse_work(old, strlen(old), AXIS_TEST_HARDCOVER_GATE, &title, &canonical,
		NULL, &error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE);
	g_assert_cmpstr(error->message, ==, "Hardcover's answer cannot be read: " AXIS_META_GRAPHQL_SCHEMA_WHY
		"Hardcover: field 'made_up_field' not found in type: 'books'");
	g_clear_error(&error);
	g_assert_false(axis_meta_hardcover_parse_work(busy, strlen(busy), AXIS_TEST_HARDCOVER_GATE, &title, &canonical,
		NULL, &error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE);
	g_assert_cmpstr(error->message, ==, "Hardcover could not answer the question just now (postgres-error): database "
		"query error");
	g_clear_error(&error);
	for (i = 0; i < G_N_ELEMENTS(unavailable); i++) {
		g_assert_false(axis_meta_hardcover_parse_work(unavailable[i], strlen(unavailable[i]), AXIS_TEST_HARDCOVER_GATE,
			&title, &canonical, NULL, &error));
		g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE);
		g_clear_error(&error);
	}
	/* "errors" empty or null: none. */
	{
		static const gchar none[] = "{\"data\": {\"books_by_pk\": null}, \"errors\": []}";

		g_assert_false(axis_meta_hardcover_parse_work(none, sizeof(none) - 1, AXIS_TEST_HARDCOVER_GATE, &title,
			&canonical, NULL, &error));
		g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND);
		g_clear_error(&error);
	}
	/* A long message with a control character: cut and cleaned. */
	for (i = 0; i < 100; i++)
		g_string_append(long_message, " word");
	g_string_append(long_message, "\", \"extensions\": {\"code\": \"PARSE_FAILED\"}}]}");
	g_assert_false(axis_meta_hardcover_parse_work(long_message->str, long_message->len, AXIS_TEST_HARDCOVER_GATE,
		&title, &canonical, NULL, &error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE);
	g_assert_null(strchr(error->message, '\a'));
	g_assert_true(g_str_has_prefix(error->message, "Hardcover's answer cannot be read: " AXIS_META_GRAPHQL_SCHEMA_WHY
		"Hardcover: made"));
	g_assert_cmpuint(g_utf8_strlen(error->message, -1), <=, 80 + AXIS_META_GRAPHQL_MESSAGE_MAX_CHARS);
	g_clear_error(&error);

	/* As the sign-in's query reads a 200 first: what its errors mean. */
	{
		g_autofree gchar *jwt = read_fixture("graphql-invalid-jwt.json", &length);
		static const gchar *const signin[] = {
			"{\"errors\": [{\"message\": \"made up\", \"extensions\": {\"code\": \"access-denied\"}}]}",
			"{\"errors\": [{\"message\": \"made up\", \"extensions\": {\"code\": \"invalid-headers\"}}]}",
		};
		AxisMetaGraphqlRefusal kind = AXIS_META_GRAPHQL_SCHEMA;

		g_assert_true(axis_meta_json_graphql_answered("Hardcover", "{\"data\": {}}", 12, NULL, &kind, &error));
		g_assert_cmpint(kind, ==, AXIS_META_GRAPHQL_ANSWERED);
		g_assert_true(axis_meta_json_graphql_answered("Hardcover", "not json \"errors\"", 17, NULL, &kind, &error));
		g_assert_no_error(error);
		g_assert_false(axis_meta_json_graphql_answered("Hardcover", busy, strlen(busy), NULL, &kind, &error));
		g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE);
		g_assert_cmpint(kind, ==, AXIS_META_GRAPHQL_TROUBLE);
		g_clear_error(&error);
		g_assert_false(axis_meta_json_graphql_answered("Hardcover", old, strlen(old), NULL, &kind, &error));
		g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE);
		g_assert_cmpint(kind, ==, AXIS_META_GRAPHQL_SCHEMA);
		g_clear_error(&error);
		/* Hasura's codes of a refused sign-in: as an HTTP 401 (15.28). */
		g_assert_false(axis_meta_json_graphql_answered("Hardcover", jwt, strlen(jwt), NULL, &kind, &error));
		g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE);
		g_assert_cmpstr(error->message, ==, "Hardcover refused Axis's access token (invalid-jwt): Could not verify JWT: "
			"JWTExpired");
		g_assert_cmpint(kind, ==, AXIS_META_GRAPHQL_SIGNIN);
		g_clear_error(&error);
		for (i = 0; i < G_N_ELEMENTS(signin); i++) {
			g_assert_false(axis_meta_json_graphql_answered("Hardcover", signin[i], strlen(signin[i]), NULL, &kind, &error));
			g_assert_cmpint(kind, ==, AXIS_META_GRAPHQL_SIGNIN);
			g_clear_error(&error);
		}
		/* (The readers pass none.) */
		g_assert_false(axis_meta_hardcover_parse_work(jwt, strlen(jwt), AXIS_TEST_HARDCOVER_GATE, &title, &canonical,
			NULL, &error));
		g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE);
	}
}

/* Whether @text holds a part of @secret of @least bytes or more. */
static gboolean
holds_part(
	const gchar *text,
	const gchar *secret,
	gsize        least
){
	gsize n = strlen(secret);
	gsize i;

	if (text == NULL)
		return FALSE;
	for (i = 0; i + least <= n; i++) {
		g_autofree gchar *part = g_strndup(secret + i, least);

		if (strstr(text, part) != NULL)
			return TRUE;
	}
	return FALSE;
}

/* add-books-module, task 12.5.  Hardcover gives a token back in an error of
 * an answer of 200: its message keeps none of Axis's tokens, whole, cut by
 * the cut at 200 characters, or given back in part, whatever the error's
 * code; a code that holds one is no code. */
static void
test_graphql_secrets(void)
{
	static const gchar access[] = "made-up-access-token-0123456789abcdefghijklmnop";
	static const gchar refresh[] = "made-up-refresh-token-9876543210zyxwvutsrqponm";
	static const gchar *const codes[] = { "validation-failed", "unexpected", "access-denied", NULL };
	const gchar *const secrets[] = { access, refresh, NULL };
	g_autofree gchar *pad = g_strnfill(AXIS_META_GRAPHQL_MESSAGE_MAX_CHARS - 20, 'w');
	g_autofree gchar *head = g_strndup(access, 20);
	g_autofree gchar *short_part = g_strndup(access + 5, AXIS_META_SECRET_PART_BYTES - 1);
	const gchar *said[5];
	g_autoptr(GError) error = NULL;
	AxisMetaGraphqlRefusal kind;
	guint i;
	guint j;

	said[0] = "cannot parse the header 'Bearer " "made-up-access-token-0123456789abcdefghijklmnop" "'";
	said[1] = NULL;	/* the token where the cut ends it: below */
	said[2] = NULL;	/* its first 20 bytes alone */
	said[3] = "the refresh token " "made-up-refresh-token-9876543210zyxwvutsrqponm" " is spent";
	said[4] = NULL;
	for (i = 0; codes[i] != NULL; i++) {
		for (j = 0; j < G_N_ELEMENTS(said) - 1; j++) {
			g_autofree gchar *message = j == 1 ? g_strconcat(pad, access, NULL) : j == 2 ?
				g_strdup_printf("the header began with %s and then", head) : g_strdup(said[j]);
			g_autofree gchar *body = g_strdup_printf("{\"errors\": [{\"message\": \"%s\", \"extensions\": {\"code\": "
				"\"%s\"}}]}", message, codes[i]);

			g_assert_false(axis_meta_json_graphql_answered("Hardcover", body, strlen(body), secrets, &kind, &error));
			g_assert_nonnull(error);
			g_assert_false(holds_part(error->message, access, AXIS_META_SECRET_PART_BYTES));
			g_assert_false(holds_part(error->message, refresh, AXIS_META_SECRET_PART_BYTES));
			g_assert_nonnull(strstr(error->message, "***"));
			g_assert_cmpuint(g_utf8_strlen(error->message, -1), <=, 80 + AXIS_META_GRAPHQL_MESSAGE_MAX_CHARS);
			g_clear_error(&error);
		}
	}
	/* A part shorter than 12 bytes is no token: kept as it was said. */
	{
		g_autofree gchar *body = g_strdup_printf("{\"errors\": [{\"message\": \"made up %s\", \"extensions\": "
			"{\"code\": \"unexpected\"}}]}", short_part);

		g_assert_false(axis_meta_json_graphql_answered("Hardcover", body, strlen(body), secrets, &kind, &error));
		g_assert_nonnull(strstr(error->message, short_part));
		g_clear_error(&error);
	}
	/* A code that holds a token: none, so not a refused sign-in. */
	{
		g_autofree gchar *body = g_strdup_printf("{\"errors\": [{\"message\": \"made up\", \"extensions\": "
			"{\"code\": \"%s\"}}]}", "made-up-access-token-0123456789");
		const gchar *const code_secret[] = { "made-up-access-token-0123456789", NULL };

		g_assert_false(axis_meta_json_graphql_answered("Hardcover", body, strlen(body), code_secret, &kind, &error));
		g_assert_cmpint(kind, ==, AXIS_META_GRAPHQL_TROUBLE);
		g_assert_null(strstr(error->message, "made-up-access-token"));
		g_assert_null(strstr(error->message, "token-0123"));
		g_clear_error(&error);
	}
}

/* A cover's address: read only when it is https on Hardcover's image host
 * with a plain path (assumption 12). */
static void
test_parse_image(void)
{
	static const gchar *const refused[] = {
		"http://assets.hardcover.app/editions/1/a.jpg",
		"https://images.example/editions/1/a.jpg",
		"https://assets.hardcover.app.example/editions/1/a.jpg",
		"https://cdn.assets.hardcover.app/editions/1/a.jpg",
		"https://assets.hardcover.app:8443/editions/1/a.jpg",
		"https://assets.hardcover.app@images.example/editions/1/a.jpg",
		"https://:@assets.hardcover.app/editions/1/a.jpg",
		"https://@assets.hardcover.app/editions/1/a.jpg",
		"https://assets.hardcover.app/editions/1/a.jpg?width=200",
		"https://assets.hardcover.app/editions/1/a.jpg#cover",
		"https://assets.hardcover.app/editions/../a.jpg",
		"https://assets.hardcover.app/editions/1/a%20b.jpg",
		"https://assets.hardcover.app/",
		"https://assets.hardcover.app",
		"//assets.hardcover.app/editions/1/a.jpg",
		"/editions/1/a.jpg",
		"",
	};
	guint i;

	{
		g_autofree gchar *ref = axis_meta_hardcover_image_ref("https://assets.hardcover.app/editions/6100003/"
			"made-up-copperfen-cover.jpg");
		g_autofree gchar *upper = axis_meta_hardcover_image_ref("https://ASSETS.hardcover.app/editions/1/a.webp");

		g_assert_cmpstr(ref, ==, AXIS_TEST_HARDCOVER_GATE_COVER);
		g_assert_cmpstr(upper, ==, "/editions/1/a.webp");
	}
	for (i = 0; i < G_N_ELEMENTS(refused); i++) {
		g_autofree gchar *ref = axis_meta_hardcover_image_ref(refused[i]);

		if (ref != NULL)
			g_error("%s was read as %s", refused[i], ref);
	}
	g_assert_null(axis_meta_hardcover_image_ref(NULL));
}

/* The words of a search, folded; an author's name among them. */
static void
test_words(void)
{
	g_autofree gchar *one = axis_meta_book_words("  Gus  MOCKNAME!  ");
	g_autofree gchar *two = axis_meta_book_words("G\xc3\xbcs Mockn\xc3\xa4me");
	g_autofree gchar *none = axis_meta_book_words(" -- ");
	g_autoptr(AxisMetaTitle) tale = axis_meta_title_new(AXIS_META_KIND_BOOK);

	g_assert_cmpstr(one, ==, "gus mockname");
	g_assert_cmpstr(two, ==, "gus mockname");
	g_assert_null(none);
	tale->book = axis_meta_book_new();
	g_assert_true(axis_meta_book_add_credit(tale->book, "8100010", "Gus Mockname", "author"));
	g_assert_true(axis_meta_book_add_credit(tale->book, "8100002", "Bea Sample", "translator"));
	g_assert_true(axis_meta_book_by_author(tale, "gus mockname"));
	g_assert_true(axis_meta_book_by_author(tale, "mockname"));
	g_assert_false(axis_meta_book_by_author(tale, "gus mock"));
	g_assert_false(axis_meta_book_by_author(tale, "gus other"));
	/* A translator is not the author. */
	g_assert_false(axis_meta_book_by_author(tale, "bea sample"));
}

static GArray *
ids_of(
	const gchar *name,
	gint64      *count
){
	gsize length = 0;
	g_autofree gchar *text = read_fixture(name, &length);
	g_autoptr(GError) error = NULL;
	GArray *ids = NULL;

	if (!axis_meta_hardcover_parse_search(text, length, &ids, count, NULL, &error))
		g_error("%s was not read: %s", name, error->message);
	return ids;
}

static GPtrArray *
briefs_of(GArray *ids)
{
	gsize length = 0;
	g_autofree gchar *text = read_fixture("books-gus.json", &length);
	g_autoptr(GError) error = NULL;
	GPtrArray *titles = NULL;

	if (!axis_meta_hardcover_parse_books(text, length, ids, &titles, NULL, &error))
		g_error("books-gus.json was not read: %s", error->message);
	return titles;
}

/* Spec (metadata): A search by an author's name, as the page is made of
 * its two searches: the book of that title first, then the author's works
 * most read first, then the other books with the words in their titles;
 * and on the second page the author's works that are left, each once. */
static void
test_merge(void)
{
	static const guint read[] = { 4, 11, 18, 25, 7, 14, 21, 3, 10, 17, 24, 6, 13, 20, 2, 9, 16, 23, 5, 12, 19, 1, 8,
		15, 22 };
	g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	guint page;
	guint at = 0;

	for (page = 1; page <= 2; page++) {
		g_autofree gchar *title_name = g_strdup_printf("search-gus-%u.json", page);
		g_autofree gchar *author_name = g_strdup_printf("author-gus-%u.json", page);
		gint64 title_count = 0;
		gint64 author_count = 0;
		g_autoptr(GArray) by_title = ids_of(title_name, &title_count);
		g_autoptr(GArray) by_author = ids_of(author_name, &author_count);
		g_autoptr(GPtrArray) merged = axis_meta_book_merge_search("Gus Mockname", briefs_of(by_title),
			briefs_of(by_author));
		guint i = 0;

		g_assert_cmpint(title_count, ==, 28);
		g_assert_cmpint(author_count, ==, 25);
		if (page == 1) {
			g_assert_cmpuint(merged->len, ==, 23);
			g_assert_cmpstr(((AxisMetaTitle *)g_ptr_array_index(merged, 0))->title, ==, "Gus Mockname");
			i = 1;
		} else {
			g_assert_cmpuint(merged->len, ==, 5);
		}
		for (; i < merged->len; i++) {
			const AxisMetaTitle *title = g_ptr_array_index(merged, i);
			g_autofree gchar *want = NULL;

			if (page == 1 && i >= 21) {
				g_assert_false(g_str_has_prefix(title->title, "Made-up Tale"));
				continue;
			}
			want = g_strdup_printf("Made-up Tale %02u", read[at++]);
			g_assert_cmpstr(title->title, ==, want);
			g_assert_true(g_hash_table_add(seen, g_strdup(title->title)));
		}
		if (page == 1) {
			g_assert_cmpstr(((AxisMetaTitle *)g_ptr_array_index(merged, 21))->title, ==, "The Mockname Papers");
			g_assert_cmpstr(((AxisMetaTitle *)g_ptr_array_index(merged, 22))->title, ==, "Gus and the Mockname Fair");
		}
	}
	/* All 25 of his works, once each. */
	g_assert_cmpuint(at, ==, 25);
	g_assert_cmpuint(g_hash_table_size(seen), ==, 25);

	/* Without the search of the authors' names (a year asked for): the
	 * plain search's order, the book of that title first. */
	{
		gint64 count = 0;
		g_autoptr(GArray) by_title = ids_of("search-gus-1.json", &count);
		g_autoptr(GPtrArray) merged = axis_meta_book_merge_search("gus mockname", briefs_of(by_title), NULL);

		g_assert_cmpuint(merged->len, ==, 20);
		g_assert_cmpstr(((AxisMetaTitle *)g_ptr_array_index(merged, 0))->title, ==, "Gus Mockname");
		g_assert_cmpstr(((AxisMetaTitle *)g_ptr_array_index(merged, 1))->title, ==, "The Mockname Papers");
		g_assert_cmpstr(((AxisMetaTitle *)g_ptr_array_index(merged, 3))->title, ==, "Made-up Tale 22");
	}
}

/* The sign-in's answers: the device answer, the tokens, the errors of the
 * fixtures, and both RateLimit headers. */
static void
test_parse_oauth(void)
{
	static const struct
	{
		const gchar        *file;
		AxisMetaOauthError  said;
	} errors[] = {
		{ "pending.json", AXIS_META_OAUTH_ERROR_PENDING },
		{ "slow-down.json", AXIS_META_OAUTH_ERROR_SLOW_DOWN },
		{ "denied.json", AXIS_META_OAUTH_ERROR_DENIED },
		{ "expired.json", AXIS_META_OAUTH_ERROR_EXPIRED },
		{ "invalid-grant.json", AXIS_META_OAUTH_ERROR_INVALID_GRANT },
		{ "invalid-token.json", AXIS_META_OAUTH_ERROR_INVALID_TOKEN },
		{ "insufficient-scope.json", AXIS_META_OAUTH_ERROR_SCOPE },
		{ "capacity.json", AXIS_META_OAUTH_ERROR_CAPACITY },
	};
	static const gchar *const bad_tokens[] = {
		"{\"access_token\": \"hc_at_made_up_0001\", \"refresh_token\": \"hc_at_made_up_0001\"}",
		"{\"access_token\": \"hc_at_made_up_0001\", \"refresh_token\": \"hc_rt_made_up_0001\", \"token_type\": \"mac\"}",
		"{\"access_token\": \"short\", \"refresh_token\": \"hc_rt_made_up_0001\"}",
		"{\"access_token\": \"hc_at made up\", \"refresh_token\": \"hc_rt_made_up_0001\"}",
		"{\"access_token\": \"hc_at_made_up_0001\"}",
		"{\"access_token\": \"hc_at_made_up_0001\", \"refresh_token\": \"hc_rt_made_up_0001\", \"expires_in\": 5}",
	};
	static const gchar *const bad_devices[] = {
		"{\"device_code\": \"made-up-device-code-0001\", \"user_code\": \"wxyz-2345\","
		" \"verification_uri\": \"https://hardcover.app/link\", \"expires_in\": 900}",
		"{\"device_code\": \"made-up-device-code-0001\", \"user_code\": \"WXYZ-2345\","
		" \"verification_uri\": \"http://hardcover.app/link\", \"expires_in\": 900}",
		"{\"device_code\": \"made-up-device-code-0001\", \"user_code\": \"WXYZ-2345\","
		" \"verification_uri\": \"https://hardcover.app/link\", \"expires_in\": 0}",
		"{\"user_code\": \"WXYZ-2345\", \"verification_uri\": \"https://hardcover.app/link\", \"expires_in\": 900}",
	};
	gsize length = 0;
	g_autofree gchar *device_text = read_fixture("device.json", &length);
	AxisMetaOauthDevice device;
	AxisMetaOauthTokens tokens;
	AxisMetaRatelimit limits;
	guint i;

	g_assert_true(axis_meta_oauth_parse_device(device_text, length, &device));
	g_assert_cmpstr(device.device_code, ==, AXIS_TEST_HARDCOVER_DEVICE_CODE);
	g_assert_cmpstr(device.user_code, ==, AXIS_TEST_HARDCOVER_USER_CODE);
	g_assert_cmpstr(device.verification_uri, ==, "https://hardcover.app/link");
	g_assert_cmpstr(device.verification_uri_complete, ==, "https://hardcover.app/link?user_code=WXYZ-2345");
	g_assert_cmpint(device.expires_in, ==, 900);
	g_assert_cmpint(device.interval, ==, 5);
	axis_meta_oauth_device_clear(&device);
	g_assert_null(device.device_code);
	for (i = 0; i < G_N_ELEMENTS(bad_devices); i++) {
		g_assert_false(axis_meta_oauth_parse_device(bad_devices[i], strlen(bad_devices[i]), &device));
		g_assert_null(device.device_code);
	}

	{
		static const gchar good[] = "{\"access_token\": \"hc_at_made_up_0001\", \"refresh_token\":"
			" \"hc_rt_made_up_0001\", \"token_type\": \"Bearer\", \"expires_in\": 604800}";

		g_assert_true(axis_meta_oauth_parse_tokens(good, strlen(good), &tokens));
		g_assert_cmpstr(tokens.access_token, ==, "hc_at_made_up_0001");
		g_assert_cmpstr(tokens.refresh_token, ==, "hc_rt_made_up_0001");
		g_assert_cmpint(tokens.expires_in, ==, 604800);
		axis_meta_oauth_tokens_clear(&tokens);
	}
	for (i = 0; i < G_N_ELEMENTS(bad_tokens); i++) {
		g_assert_false(axis_meta_oauth_parse_tokens(bad_tokens[i], strlen(bad_tokens[i]), &tokens));
		g_assert_null(tokens.access_token);
		g_assert_null(tokens.refresh_token);
	}

	for (i = 0; i < G_N_ELEMENTS(errors); i++) {
		g_autofree gchar *text = read_fixture(errors[i].file, &length);

		if (axis_meta_oauth_error_of(text) != errors[i].said)
			g_error("%s is not read as %d", errors[i].file, errors[i].said);
	}
	/* Cut off where the answer's start was kept. */
	g_assert_cmpint(axis_meta_oauth_error_of("{\"error\": \"slow_do"), ==, AXIS_META_OAUTH_ERROR_OTHER);
	g_assert_cmpint(axis_meta_oauth_error_of("{\"errors\": [\"request_exceeds_capacity\"], \"mess"), ==,
		AXIS_META_OAUTH_ERROR_CAPACITY);
	g_assert_cmpint(axis_meta_oauth_error_of(NULL), ==, AXIS_META_OAUTH_ERROR_NONE);

	g_assert_true(axis_meta_ratelimit_parse("\"Free\";q=60;w=60;burst=10, \"daily\";q=5000;w=86400",
		"\"Free\";r=8;t=0, \"daily\";r=4231;t=51234", &limits));
	g_assert_cmpint(limits.minute_limit, ==, 60);
	g_assert_cmpint(limits.minute_window_s, ==, 60);
	g_assert_cmpint(limits.burst, ==, 10);
	g_assert_cmpint(limits.minute_remaining, ==, 8);
	g_assert_cmpint(limits.minute_reset_s, ==, 0);
	g_assert_cmpint(limits.day_limit, ==, 5000);
	g_assert_cmpint(limits.day_remaining, ==, 4231);
	g_assert_cmpint(limits.day_reset_s, ==, 51234);
	/* The day used up: the plan's entry left out. */
	g_assert_true(axis_meta_ratelimit_parse(NULL, "\"daily\";r=0;t=600", &limits));
	g_assert_cmpint(limits.day_remaining, ==, 0);
	g_assert_cmpint(limits.minute_remaining, ==, -1);
	g_assert_false(axis_meta_ratelimit_parse(NULL, NULL, &limits));
	g_assert_false(axis_meta_ratelimit_parse("garbage", "\"Free\";r=x", &limits));
}

/* The provider as the daemon registers it: books only, Hardcover's own
 * address, 60 requests a minute in bursts of 10, 5,000 a day, the scope
 * read:catalog, the project's public client by default, and covers from
 * its image host, at the path of the reference, without a redirect. */
static void
test_info(void)
{
	const AxisMetaProviderInfo *info = axis_meta_hardcover_get_info();

	g_assert_cmpstr(info->name, ==, AXIS_META_HARDCOVER_NAME);
	g_assert_cmpstr(info->label, ==, "Hardcover");
	g_assert_cmpuint(info->kinds, ==, AXIS_META_KIND_BIT(AXIS_META_KIND_BOOK));
	g_assert_cmpstr(info->api_origin, ==, "https://api.hardcover.app");
	g_assert_cmpfloat(info->default_rate * 60.0, ==, 60.0);
	g_assert_cmpuint(info->burst, ==, 10);
	g_assert_false(info->secondary);
	g_assert_null(info->key_header);
	g_assert_nonnull(info->signin);
	g_assert_cmpstr(info->signin->scope, ==, "read:catalog");
	g_assert_cmpstr(info->signin->client_setting, ==, "books.hardcover_client_id");
	g_assert_cmpstr(info->signin->client_default, ==, AXIS_BOOKS_HARDCOVER_CLIENT_ID);
	g_assert_cmpstr(info->signin->link, ==, "https://hardcover.app/link");
	g_assert_cmpstr(info->signin->link_host, ==, "hardcover.app");
	g_assert_cmpint(info->signin->day_budget, ==, 5000);
	g_assert_cmpuint(info->signin->slow_down_s, ==, 5);
	g_assert_cmpstr(info->image_origin, ==, "https://assets.hardcover.app");
	g_assert_null(info->image_hosts);
	{
		g_autofree gchar *path = info->image_path(info, AXIS_TEST_HARDCOVER_GATE_COVER, AXIS_META_ART_POSTER_SMALL);
		g_autofree gchar *bad = info->image_path(info, "/editions/../a.jpg", AXIS_META_ART_POSTER);

		g_assert_cmpstr(path, ==, AXIS_TEST_HARDCOVER_GATE_COVER);
		g_assert_null(bad);
	}
	g_assert_cmpstr(info->attribution, ==, "Book details and covers from Hardcover.");
}

/* ── With the shell, the stand-ins and a database ───────────────── */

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
	AxisBooks           *books;
	AxisModuleRegistry  *registry;
	HtmxServer          *server;
	AxisWebAuth         *auth;
	AxisWeb             *web;
	SoupSession         *session;
	guint16              port;
	gchar               *admin;
	GPtrArray           *pages;	/* every page body a test got, for the tokens */
} Fixture;

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	AxisMetaTuning tuning;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	axis_session_store_set_idle_seconds(30 * 24 * 3600);
	fx->t = axis_test_library_new(16);
	if (fx->t == NULL)
		return;
	fx->pages = g_ptr_array_new_with_free_func(g_free);
	fx->disk = axis_test_library_disk(fx->t, "disk1");
	fx->volume_id = axis_test_library_add_volume(fx->t, fx->disk, "Disk one");
	path = g_build_filename(fx->t->dir, "data", NULL);
	fx->data = axis_data_dir_open(path, &error);
	g_assert_no_error(error);

	fx->settings = axis_settings_new();
	fx->web_settings = axis_web_settings_new(fx->settings, fx->t->pool);
	fx->meta = axis_meta_new(fx->t->pool, fx->settings, fx->data, &error);
	g_assert_no_error(error);
	/* As the daemon: Hardcover first, then Open Library. */
	fx->hc = axis_test_hardcover_new();
	fx->ol = axis_test_openlibrary_new();
	g_assert_true(axis_meta_add_provider(fx->meta, &fx->hc->info, &error));
	g_assert_true(axis_meta_add_provider(fx->meta, &fx->ol->info, &error));
	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 1500;
	tuning.background_ms = 8000;
	tuning.signin_poll_ms = 20;
	axis_meta_set_tuning(fx->meta, &tuning);
	fx->meta_ui = axis_web_meta_new(fx->meta);
	fx->indexers = axis_indexers_new(fx->t->pool, fx->settings);
	fx->indexers_ui = axis_web_indexers_new(fx->indexers);
	fx->downloads = axis_downloads_new(fx->t->pool, fx->t->storage, fx->settings);
	fx->downloads_ui = axis_web_downloads_new(fx->downloads, fx->t->storage, NULL);
	fx->quality = axis_quality_store_new(fx->t->pool, fx->settings);
	fx->quality_ui = axis_web_quality_new(fx->quality);
	fx->books = axis_books_new(fx->t->pool, fx->settings, fx->meta, NULL, NULL, fx->t->storage);

	fx->registry = axis_module_registry_new();
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_settings_get_module(), fx->web_settings,
		&error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_meta_get_module(fx->meta_ui), fx->meta_ui,
		&error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_downloads_get_module(), fx->downloads_ui,
		&error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_indexers_get_module(), fx->indexers_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_quality_get_module(), fx->quality_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_books_get_module(), fx->books, &error));
	g_assert_no_error(error);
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
	g_assert_true(htmx_server_start(fx->server, &error));
	g_assert_true(axis_module_registry_start_all(fx->registry, &error));
	g_assert_no_error(error);
	fx->admin = axis_web_auth_open_test_session(fx->auth, "root", AXIS_USER_ROLE_ADMIN);
	fx->port = axis_test_web_port(fx->server);
	fx->session = soup_session_new_with_options("timeout", 30, "idle-timeout", 30, NULL);
	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_BOOKS_MODULE_ID, TRUE, &error));
	g_assert_no_error(error);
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
	axis_web_auth_free(fx->auth);
	g_object_unref(fx->server);
	axis_module_registry_free(fx->registry);
	axis_books_unref(fx->books);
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
	g_ptr_array_unref(fx->pages);
	axis_test_library_free(fx->t);
	axis_test_log_reset();
}

AXIS_TEST_DB_CASES(Fixture, fx->t != NULL)

/* ── Helpers ────────────────────────────────────────────────────── */

static void
save_page(
	const gchar *name,
	const gchar *body
){
	const gchar *dir = g_getenv("AXIS_TEST_BOOKS_PAGES");
	g_autofree gchar *path = NULL;

	if (dir == NULL || dir[0] == '\0' || body == NULL)
		return;
	path = g_build_filename(dir, name, NULL);
	g_assert_true(g_file_set_contents(path, body, -1, NULL));
}

/* Every page is kept, to look for the tokens in. */
static AxisTestReply
get_page(
	Fixture     *fx,
	const gchar *path,
	const gchar *const *extra
){
	AxisTestReply reply = axis_test_web_request(fx->session, fx->port, "GET", path, fx->admin, extra, NULL);

	g_ptr_array_add(fx->pages, g_strdup(reply.body != NULL ? reply.body : ""));
	return reply;
}

static AxisTestReply
get_as_admin(
	Fixture     *fx,
	const gchar *path
){
	return get_page(fx, path, NULL);
}

static AxisTestReply
post_as_admin(
	Fixture     *fx,
	const gchar *token_from,
	const gchar *path,
	const gchar *form
){
	AxisTestReply opened = get_as_admin(fx, token_from);
	g_autofree gchar *token = axis_test_web_csrf_token(opened.body);
	g_autofree gchar *escaped = g_uri_escape_string(token != NULL ? token : "", NULL, TRUE);
	g_autofree gchar *body = g_strdup_printf("_csrf=%s%s%s", escaped, form != NULL ? "&" : "",
		form != NULL ? form : "");
	AxisTestReply reply;

	axis_test_reply_clear(&opened);
	reply = axis_test_web_request(fx->session, fx->port, "POST", path, fx->admin, NULL, body);
	g_ptr_array_add(fx->pages, g_strdup(reply.body != NULL ? reply.body : ""));
	return reply;
}

/* @html as one line, with the apostrophes and quotes of its text as typed. */
static gchar *
plain_of(const gchar *html)
{
	g_autofree gchar *unbroken = NULL;
	GString *text;

	if (html == NULL)
		return NULL;
	unbroken = axis_test_web_unbroken(html);
	text = g_string_new(unbroken);
	g_string_replace(text, "&#39;", "'", 0);
	g_string_replace(text, "&quot;", "\"", 0);
	return g_string_free(text, FALSE);
}

static void
assert_contains(
	const gchar *haystack,
	const gchar *needle
){
	g_autofree gchar *plain = plain_of(haystack);

	if (plain == NULL || strstr(plain, needle) == NULL)
		g_error("expected to find '%s' in:\n%s\n(expected to find '%s')", needle, haystack != NULL ? haystack : "(null)",
			needle);
}

static void
assert_lacks(
	const gchar *haystack,
	const gchar *needle
){
	g_autofree gchar *plain = plain_of(haystack);

	if (plain != NULL && strstr(plain, needle) != NULL)
		g_error("did not expect '%s' in:\n%s\n(did not expect '%s')", needle, haystack, needle);
}

/* No script of the page's own, no inline style, no handler attribute. */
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

static gint64
query_int(
	Fixture     *fx,
	const gchar *sql
){
	g_autofree gchar *text = axis_test_db_query(fx->t->db, sql);

	return text != NULL ? g_ascii_strtoll(text, NULL, 10) : -1;
}

static guint
requests_to_hardcover(Fixture *fx)
{
	return axis_test_plex_n_requests(fx->hc->api);
}

/* The work of @isbn found on the Add page, by Hardcover or Open Library;
 * returns the stored work's id. */
static gint64
find_on_add_page(
	Fixture     *fx,
	const gchar *query,
	const gchar *title,
	const gchar *page_name
){
	g_autofree gchar *path = g_strdup_printf("/books/add?q=%s", query);
	g_autofree gchar *escaped = g_strescape(title, NULL);
	g_autofree gchar *sql = NULL;
	g_autofree gchar *id = NULL;
	AxisTestReply reply = get_as_admin(fx, path);

	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, title);
	assert_csp_clean(reply.body);
	save_page(page_name, reply.body);
	axis_test_reply_clear(&reply);
	sql = g_strdup_printf("SELECT min(id) FROM meta_title WHERE kind = 'book' AND title = '%s'", escaped);
	id = axis_test_db_query(fx->t->db, sql);
	g_assert_nonnull(id);
	return g_ascii_strtoll(id, NULL, 10);
}

/* Added as the Add page's form does it; returns the book's page. */
static gchar *
add_book(
	Fixture *fx,
	gint64   title
){
	g_autofree gchar *form = g_strdup_printf("profile=0&root=0&monitored=yes&title=%" G_GINT64_FORMAT, title);
	AxisTestReply reply = post_as_admin(fx, "/books/add", "/books", form);
	const gchar *location;
	gint64 book;

	g_assert_cmpuint(reply.status, ==, 303);
	location = axis_test_reply_header(&reply, "Location");
	g_assert_nonnull(location);
	g_assert_true(g_str_has_prefix(location, "/books/"));
	book = g_ascii_strtoll(location + strlen("/books/"), NULL, 10);
	g_assert_cmpint(book, >, 0);
	axis_test_reply_clear(&reply);
	return g_strdup_printf("/books/%" G_GINT64_FORMAT, book);
}

static gchar *
attention_page(Fixture *fx)
{
	AxisTestReply reply;
	gchar *body;

	axis_test_web_read_attention(fx->web);
	reply = get_as_admin(fx, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	body = g_strdup(reply.body);
	axis_test_reply_clear(&reply);
	return body;
}

static void
sign_in(Fixture *fx)
{
	axis_test_hardcover_sign_in(fx->hc, fx->meta);
}

static gchar *
stored_refresh(Fixture *fx)
{
	gchar *token = axis_settings_get_string(fx->settings, REFRESH_SETTING);

	if (token != NULL && token[0] == '\0')
		g_clear_pointer(&token, g_free);
	return token;
}

/* Every token and device code the stand-in gave: in no page the tests got,
 * no log line, no table of the database but the setting that keeps the
 * refresh token that is good now, and not in `axisd --check-database`'s
 * output. */
static void
assert_secrets_kept(Fixture *fx)
{
	g_autoptr(GPtrArray) secrets = axis_test_hardcover_secrets(fx->hc);
	g_autofree gchar *current = axis_test_hardcover_refresh(fx->hc);
	g_autofree gchar *kept = stored_refresh(fx);
	g_autoptr(AxisDatabaseCheckReport) report = axis_database_check_run(fx->t->pool, NULL);
	g_autofree gchar *checked = axis_database_check_report_text(report);
	guint i;
	guint j;

	g_assert_cmpuint(secrets->len, >=, 3);
	for (i = 0; i < secrets->len; i++) {
		const gchar *secret = g_ptr_array_index(secrets, i);
		g_autofree gchar *pattern = g_strdup_printf("*%s*", secret);
		g_autofree gchar *sql = g_strdup_printf("SELECT coalesce(string_agg(t.table_name::text, ',' ORDER BY"
			" t.table_name), '') FROM information_schema.tables t WHERE t.table_schema = current_schema()"
			" AND t.table_type = 'BASE TABLE' AND query_to_xml(format('SELECT * FROM %%I', t.table_name), true,"
			" false, '')::text LIKE '%%%s%%'", secret);
		g_autofree gchar *tables = axis_test_db_query(fx->t->db, sql);

		for (j = 0; j < fx->pages->len; j++) {
			if (strstr(g_ptr_array_index(fx->pages, j), secret) != NULL)
				g_error("a page holds a secret of the sign-in:\n%s", (gchar *)g_ptr_array_index(fx->pages, j));
		}
		g_assert_cmpuint(axis_test_log_count(ALL_LEVELS, pattern), ==, 0);
		g_assert_null(strstr(checked, secret));
		if (g_strcmp0(secret, kept) == 0)
			g_assert_cmpstr(tables, ==, "setting");
		else
			g_assert_cmpstr(tables, ==, "");
	}
	/* The setting holds the refresh token that is good now, if any, and
	 * nothing else of the sign-in. */
	if (kept != NULL)
		g_assert_cmpstr(kept, ==, current);
}

static gboolean
cover_kept(gpointer data)
{
	gpointer *args = data;
	Fixture *fx = args[0];
	g_autofree gchar *sql = g_strdup_printf("SELECT count(*) FROM meta_artwork WHERE provider = '%s' AND"
		" source_ref = '%s' AND sha256 IS NOT NULL AND size = 'poster'", (const gchar *)args[1], (const gchar *)args[2]);

	return query_int(fx, sql) >= 1;
}

/* The cover @ref of @provider that @body shows: its placeholder asks for it,
 * Axis fetches and keeps it, and the placeholder asked again shows Axis's
 * own copy. */
static void
fetch_cover(
	Fixture     *fx,
	const gchar *body,
	const gchar *provider,
	const gchar *ref
){
	g_autofree gchar *escaped = g_uri_escape_string(ref, NULL, TRUE);
	g_autofree gchar *wanted = g_strdup_printf("hx-get=\"/search/poster?provider=%s&amp;ref=%s&amp;", provider,
		escaped);
	const gchar *start = strstr(body, wanted);
	const gchar *end = start != NULL ? strchr(start + 8, '"') : NULL;
	g_autofree gchar *href = end != NULL ? g_strndup(start + 8, (gsize)(end - start - 8)) : NULL;
	g_autoptr(GString) path = NULL;
	gpointer args[3];
	AxisTestReply poster;

	if (href == NULL)
		g_error("expected to find '%s' in:\n%s", wanted, body);
	path = g_string_new(href);
	g_string_replace(path, "&amp;", "&", 0);
	poster = get_as_admin(fx, path->str);
	g_assert_cmpuint(poster.status, ==, 200);
	axis_test_reply_clear(&poster);
	args[0] = fx;
	args[1] = (gpointer)provider;
	args[2] = (gpointer)ref;
	g_assert_true(axis_test_pump_until(cover_kept, args, AXIS_TEST_WAIT_MS));
	g_string_replace(path, "try=0", "try=1", 0);
	poster = get_as_admin(fx, path->str);
	g_assert_cmpuint(poster.status, ==, 200);
	assert_contains(poster.body, "src=\"/art/");
	axis_test_reply_clear(&poster);
}

static guint
count_of(
	const gchar *haystack,
	const gchar *needle
){
	guint count = 0;
	const gchar *p = haystack;

	while ((p = strstr(p, needle)) != NULL) {
		count++;
		p += strlen(needle);
	}
	return count;
}

/* Where the card of @title's Add button is in @body (it must be there). */
static const gchar *
card_at(
	const gchar *body,
	const gchar *title
){
	g_autofree gchar *needle = g_strdup_printf("aria-label=\"Add %s\"", title);
	const gchar *at = strstr(body, needle);

	if (at == NULL)
		g_error("expected the card of '%s' in:\n%s", title, body);
	return at;
}

static gboolean
never(gpointer data)
{
	return FALSE;
}

/* ── Tests ──────────────────────────────────────────────────────── */

/*
 * Spec (metadata): A work with its series.  With Axis signed in, "The
 * Copperfen Gate" by Ann Example is found by its ISBN at Hardcover, which
 * gives it at position 3 of "Saltmere Cycle": the work, its people, its
 * editions with their ISBNs and its places in series are stored, and its
 * page shows "Saltmere Cycle, book 3".
 *
 * Spec (metadata): A cover from Hardcover.  Its cover is Hardcover's, on
 * the image host: fetched once its page shows it, without the Authorization
 * header, kept in Axis's own copy, and served from there.  A cover Open
 * Library gave a book stays when Hardcover's record is fetched again.
 */
static void
test_work_with_series(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *page = NULL;
	gint64 title;

	sign_in(fx);
	title = find_on_add_page(fx, "978-0-00-000003-3", "The Copperfen Gate", "hardcover-add.html");
	/* Two questions to Hardcover: the ISBN's book and the book. */
	g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->queries), ==, 2);

	/* Added: its full record fetched and stored. */
	page = add_book(fx, title);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_title WHERE provider = 'hardcover' AND provider_id ="
		" '9100003' AND detail_fetched_at IS NOT NULL"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_book_edition e JOIN meta_title t ON t.id = e.title_id"
		" WHERE t.provider_id = '9100003' AND e.isbn13 IN ('9780000000033', '9780000000040')"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_book_edition e JOIN meta_title t ON t.id = e.title_id"
		" WHERE t.provider_id = '9100003'"), ==, 4);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_book_credit c JOIN meta_book_author a ON a.id ="
		" c.author_id JOIN meta_title t ON t.id = c.title_id WHERE t.provider_id = '9100003' AND"
		" ((a.name = 'Ann Example' AND c.role = 'author') OR (a.name = 'Bea Sample' AND c.role = 'translator'))"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_book_series_member m JOIN meta_book_series s ON s.id ="
		" m.series_id JOIN meta_book_series_key k ON k.series_id = s.id JOIN meta_title t ON t.id = m.title_id"
		" WHERE t.provider_id = '9100003' AND s.name = 'Saltmere Cycle' AND s.works = 5 AND m.position = '3'"
		" AND m.sort_key = 3 AND m.main AND k.scheme = 'hardcover' AND k.value = '7100001'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_book_series_member m JOIN meta_book_series s ON s.id ="
		" m.series_id WHERE s.name = 'Made-up Harbour Tales' AND m.position IS NULL AND NOT m.main"), ==, 1);
	reply = get_as_admin(fx, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The Copperfen Gate");
	assert_contains(reply.body, "Saltmere Cycle, book 3; Made-up Harbour Tales");
	assert_contains(reply.body, "From Hardcover, fetched");
	assert_contains(reply.body, "Hardcover: Book details and covers from Hardcover.");
	assert_contains(reply.body, "href=\"https://hardcover.app\"");
	assert_contains(reply.body, "<code>9780000000033</code>");
	assert_contains(reply.body, "La Porte de Copperfen");
	assert_csp_clean(reply.body);
	save_page("hardcover-book.html", reply.body);
	fetch_cover(fx, reply.body, "hardcover", AXIS_TEST_HARDCOVER_GATE_COVER);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->images), >=, 1);
	g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->images_with_auth), ==, 0);
	/* Nothing was asked of Open Library for a cover. */
	g_assert_cmpuint(axis_test_plex_n_requests(fx->ol->api), ==, 0);

	/* A cover of Open Library's, once stored, stays: the record fetched
	 * again keeps it. */
	axis_test_db_exec(fx->t->db, "UPDATE meta_title SET poster_ref = '/b/id/9000001', poster_provider ="
		" 'openlibrary', detail_fetched_at = now() - interval '400 days' WHERE provider = 'hardcover' AND"
		" provider_id = '9100003'");
	{
		g_autoptr(GError) error = NULL;
		AxisMetaTitleAnswer answer;

		memset(&answer, 0, sizeof(answer));
		g_assert_true(axis_meta_get_title(fx->meta, title, WAIT, &answer, &error));
		g_assert_no_error(error);
		g_assert_false(answer.saved);
		axis_meta_title_answer_clear(&answer);
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_title WHERE provider = 'hardcover' AND provider_id ="
		" '9100003' AND poster_provider = 'openlibrary' AND poster_ref = '/b/id/9000001' AND detail_fetched_at >"
		" now() - interval '1 day'"), ==, 1);

	/* The omnibus, found by a search: in the same series, books 1-3, not a
	 * main book; the merged duplicate is not a result of its own. */
	reply = get_as_admin(fx, "/books/add?q=saltmere");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Saltmere Cycle Omnibus");
	assert_contains(reply.body, "The Saltmere Ledger");
	assert_contains(reply.body, "Hardcover: Book details and covers from Hardcover.");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_title WHERE provider_id = '9100099'"), ==, 0);
}

/* The status of Hardcover (the first provider), copied. */
static void
hardcover_status(
	Fixture                *fx,
	AxisMetaProviderStatus *status
){
	g_assert_cmpstr(axis_meta_provider_at(fx->meta, 0)->name, ==, AXIS_META_HARDCOVER_NAME);
	axis_meta_provider_status(fx->meta, 0, status);
}

/* Two of Hardcover's answers in a row could not be read. */
static gboolean
two_unreadable(gpointer data)
{
	AxisMetaProviderStatus status;
	gboolean two;

	hardcover_status(data, &status);
	two = status.unreadable_runs >= 2;
	axis_meta_provider_status_clear(&status);
	return two;
}

/* A search of books at Hardcover alone. */
static void
search_hardcover(
	Fixture              *fx,
	const gchar          *text,
	AxisMetaSearchAnswer *answer
){
	g_autoptr(GError) error = NULL;

	memset(answer, 0, sizeof(*answer));
	g_assert_true(axis_meta_search(fx->meta, AXIS_META_HARDCOVER_NAME, AXIS_META_KIND_BOOK, text, 0, WAIT, answer,
		&error));
	g_assert_no_error(error);
}

/*
 * Spec (metadata): An answer of another shape.  Hardcover answers a stored
 * work's request with a field of the work of another type: the request
 * fails, the stored work is shown with its age, and the Book details page
 * says when Hardcover last gave an answer Axis could read, and when and why
 * its last answer could not be; one or two such answers in a row are no
 * notice yet.  At three in a row, "Needs attention" says that Hardcover's
 * answers cannot be read and why, linking to the Book details page, without
 * "a newer version of Axis may be needed" (the question still fits).  An
 * answer read again ends it.  (add-books-module, task 15.12.)
 */
static void
test_other_shape(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *board = NULL;
	AxisMetaProviderStatus status;
	AxisMetaTitleAnswer answer;
	AxisTestReply reply;
	gint64 title;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "Hardcover's answer to a * could not be read: *");
	sign_in(fx);
	title = find_on_add_page(fx, "978-0-00-000003-3", "The Copperfen Gate", "other-add.html");
	page = add_book(fx, title);
	board = attention_page(fx);
	assert_lacks(board, "Hardcover's answers cannot be read");
	g_clear_pointer(&board, g_free);
	reply = get_as_admin(fx, "/books/details");
	assert_contains(reply.body, "Hardcover last gave an answer that Axis could read on ");
	assert_contains(reply.body, " UTC.");
	assert_lacks(reply.body, "Axis could not read Hardcover's last answer");
	axis_test_reply_clear(&reply);

	/* A month later, Hardcover's answer has another shape. */
	axis_test_db_exec(fx->t->db, "UPDATE meta_title SET detail_fetched_at = now() - interval '400 days'"
		" WHERE provider = 'hardcover'");
	axis_test_hardcover_set_modes(fx->hc, AXIS_TEST_HARDCOVER_OK, AXIS_TEST_HARDCOVER_OTHER_SHAPE);
	memset(&answer, 0, sizeof(answer));
	g_assert_true(axis_meta_get_title(fx->meta, title, WAIT, &answer, &error));
	g_assert_no_error(error);
	g_assert_true(answer.saved);
	g_assert_nonnull(answer.problem);
	g_assert_nonnull(answer.title);
	g_assert_cmpstr(answer.title->title, ==, "The Copperfen Gate");
	g_assert_true(answer.stale);
	g_assert_cmpint(answer.fetched_us, >, 0);
	axis_meta_title_answer_clear(&answer);
	/* Nothing of it was kept: the place in the series is still 3. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_book_series_member WHERE position = '3'"), ==, 1);
	/* One line in the log, naming the question and why. */
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "Hardcover's answer to a title could not be read: "
		"the release_year of the book is not a whole number"), ==, 1);
	hardcover_status(fx, &status);
	g_assert_cmpint(status.unreadable_us, >, 0);
	g_assert_cmpuint(status.unreadable_runs, ==, 1);
	g_assert_cmpstr(status.unreadable_why, ==, "the release_year of the book is not a whole number");
	g_assert_cmpint(status.readable_us, >, 0);
	axis_meta_provider_status_clear(&status);

	/* One answer that could not be read is no notice yet. */
	board = attention_page(fx);
	assert_lacks(board, "Hardcover's answers cannot be read");
	g_clear_pointer(&board, g_free);
	reply = get_as_admin(fx, "/books/details");
	assert_contains(reply.body, "Hardcover last gave an answer that Axis could read on ");
	assert_contains(reply.body, "Axis could not read Hardcover's last answer, on ");
	assert_contains(reply.body, "UTC: the release_year of the book is not a whole number. Axis kept nothing of it, "
		"and shows the details that it stored before. That is one answer in a row, so it is not a notice yet: the "
		"answers after it may be fine.");
	assert_lacks(reply.body, "A newer version of Axis may be needed");
	assert_contains(reply.body, "Axis is signed in to Hardcover since");
	assert_csp_clean(reply.body);
	save_page("other-details.html", reply.body);
	axis_test_reply_clear(&reply);

	/* The book's page shows the stored work with its age, and asks for it
	 * again in the background: a second answer in a row, still no notice. */
	reply = get_as_admin(fx, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The Copperfen Gate");
	assert_contains(reply.body, "Saltmere Cycle, book 3");
	assert_contains(reply.body, "From Hardcover, fetched");
	assert_contains(reply.body, "(to be refreshed)");
	axis_test_reply_clear(&reply);
	g_assert_true(axis_test_pump_until(two_unreadable, fx, AXIS_TEST_WAIT_MS));
	board = attention_page(fx);
	assert_lacks(board, "Hardcover's answers cannot be read");
	g_clear_pointer(&board, g_free);

	/* The third in a row: a notice, naming why. */
	memset(&answer, 0, sizeof(answer));
	g_assert_true(axis_meta_get_title(fx->meta, title, WAIT, &answer, &error));
	g_assert_true(answer.saved);
	axis_meta_title_answer_clear(&answer);
	board = attention_page(fx);
	assert_contains(board, "Hardcover's answers cannot be read: the release_year of the book is not a whole number. "
		"The details stored before are shown.");
	assert_lacks(board, "A newer version of Axis may be needed");
	assert_contains(board, "href=\"/books/details#hardcover\"");
	assert_contains(board, "Open Book details");
	save_page("other-attention.html", board);
	reply = get_as_admin(fx, "/books/details");
	assert_contains(reply.body, "That is 3 answers in a row.");
	axis_test_reply_clear(&reply);

	/* Read again: the notice ends. */
	axis_test_hardcover_set_modes(fx->hc, AXIS_TEST_HARDCOVER_OK, AXIS_TEST_HARDCOVER_OK);
	memset(&answer, 0, sizeof(answer));
	g_assert_true(axis_meta_get_title(fx->meta, title, WAIT, &answer, &error));
	g_assert_false(answer.saved);
	axis_meta_title_answer_clear(&answer);
	g_free(board);
	board = attention_page(fx);
	assert_lacks(board, "Hardcover's answers cannot be read");
	reply = get_as_admin(fx, "/books/details");
	assert_lacks(reply.body, "Axis could not read Hardcover's last answer");
	axis_test_reply_clear(&reply);
	hardcover_status(fx, &status);
	g_assert_cmpint(status.unreadable_us, ==, 0);
	g_assert_cmpuint(status.unreadable_runs, ==, 0);
	g_assert_null(status.unreadable_why);
	axis_meta_provider_status_clear(&status);
}

/*
 * add-books-module, tasks 15.13 and 15.29.  Hardcover answers that Axis's
 * question no longer fits its schema ("validation-failed"): each answer
 * cannot be read, and at the third in a row the notice says that a newer
 * version of Axis may be needed.  An answer whose error is Hardcover's own
 * trouble ("postgres-error") fails that question, which is asked again
 * later; it is an answer all the same, so it starts no back-off of every
 * question, is never an answer that could not be read, and leaves the
 * notice as it was.  An answer read clears it.
 */
static void
test_question_old(Fixture *fx, gconstpointer data)
{
	static const gchar *const searches[] = { "made up one", "made up two", "made up three" };
	g_autofree gchar *board = NULL;
	AxisMetaProviderStatus status;
	AxisMetaSearchAnswer answer;
	AxisTestReply reply;
	guint i;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "Hardcover's answer to a * could not be read: *");
	sign_in(fx);
	axis_test_hardcover_set_modes(fx->hc, AXIS_TEST_HARDCOVER_OK, AXIS_TEST_HARDCOVER_QUESTION_OLD);
	for (i = 0; i < G_N_ELEMENTS(searches); i++) {
		search_hardcover(fx, searches[i], &answer);
		g_assert_true(answer.saved);
		g_assert_cmpint(answer.fetched_us, ==, 0);
		g_assert_cmpstr(answer.unreadable, ==, AXIS_META_GRAPHQL_SCHEMA_WHY "Hardcover: field 'made_up_field' not "
			"found in type: 'books'");
		axis_meta_search_answer_clear(&answer);
		board = attention_page(fx);
		if (i + 1 < G_N_ELEMENTS(searches))
			assert_lacks(board, "Hardcover's answers cannot be read");
		else
			assert_contains(board, "Hardcover's answers cannot be read: Axis's question no longer fits Hardcover: "
				"field 'made_up_field' not found in type: 'books'. The details stored before are shown. A newer "
				"version of Axis may be needed.");
		g_clear_pointer(&board, g_free);
	}
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "Hardcover's answer to a search could not be read: "
		"Axis's question no longer fits Hardcover: *"), ==, 3);
	reply = get_as_admin(fx, "/books/details");
	assert_contains(reply.body, "Hardcover has not given an answer that Axis could read since Axis last started.");
	assert_contains(reply.body, "That is 3 answers in a row. A newer version of Axis may be needed.");
	axis_test_reply_clear(&reply);

	/* Hardcover's own trouble: the question fails, and no back-off. */
	axis_test_hardcover_set_modes(fx->hc, AXIS_TEST_HARDCOVER_OK, AXIS_TEST_HARDCOVER_GRAPHQL_BUSY);
	for (i = 0; i < 2; i++) {
		guint before = axis_test_hardcover_count(fx->hc, &fx->hc->queries);

		search_hardcover(fx, i == 0 ? "made up four" : "made up four again", &answer);
		g_assert_true(answer.saved);
		g_assert_cmpint(answer.fetched_us, ==, 0);
		g_assert_null(answer.unreadable);
		g_assert_nonnull(answer.problem);
		axis_meta_search_answer_clear(&answer);
		/* Asked at once, both times. */
		g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->queries), ==, before + 1);
		hardcover_status(fx, &status);
		g_assert_cmpuint(status.unreadable_runs, ==, 3);
		g_assert_cmpuint(status.limit.failures, ==, 0);
		axis_meta_provider_status_clear(&status);
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_search WHERE query LIKE 'made up four%'"), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "Hardcover's answer to a search could not be read: *"),
		==, 3);
	board = attention_page(fx);
	assert_contains(board, "Hardcover's answers cannot be read: Axis's question no longer fits Hardcover");
	g_clear_pointer(&board, g_free);

	/* Read again: the notice ends, and so does the back-off. */
	axis_test_hardcover_set_modes(fx->hc, AXIS_TEST_HARDCOVER_OK, AXIS_TEST_HARDCOVER_OK);
	search_hardcover(fx, "made up five", &answer);
	g_assert_false(answer.saved);
	axis_meta_search_answer_clear(&answer);
	hardcover_status(fx, &status);
	g_assert_cmpuint(status.unreadable_runs, ==, 0);
	g_assert_cmpuint(status.limit.failures, ==, 0);
	g_assert_cmpint(status.readable_us, >, 0);
	axis_meta_provider_status_clear(&status);
	board = attention_page(fx);
	assert_lacks(board, "Hardcover's answers cannot be read");
}

/* The work Axis's matcher finds for the file at @path (nullable) that says
 * @title by @authors, with @isbn (nullable), asking Hardcover. */
static AxisBooksFound
match_file_at(
	Fixture           *fx,
	const gchar       *path,
	const gchar       *title,
	const gchar       *authors,
	const gchar       *isbn,
	gint64            *work,
	AxisBooksMatchHow *how
){
	g_autoptr(GError) error = NULL;
	g_autoptr(GArray) fit = g_array_new(FALSE, FALSE, sizeof(gint64));
	AxisDbConn *conn = axis_db_pool_acquire(fx->t->pool, &error);
	AxisBooksFound found = AXIS_BOOKS_FOUND_NONE;
	AxisBooksSaid said;

	g_assert_no_error(error);
	memset(&said, 0, sizeof(said));
	said.title = title;
	said.authors = authors;
	said.isbn = isbn;
	said.path = path;
	g_assert_true(axis_books_match(fx->books, conn, axis_meta_provider_at(fx->meta, 0), &said, work, fit, &found, how,
		&error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->t->pool, conn);
	return found;
}

static AxisBooksFound
match_file(
	Fixture           *fx,
	const gchar       *title,
	const gchar       *authors,
	const gchar       *isbn,
	gint64            *work,
	AxisBooksMatchHow *how
){
	return match_file_at(fx, NULL, title, authors, isbn, work, how);
}

/*
 * add-books-module, tasks 15.14 and 15.23.  A search's books with one of
 * another shape (the omnibus's "compilation" as text): that book is left
 * out with its reason, logged once, and the search is read with the two
 * others, so Hardcover's answers stay readable, and is shown, partly read;
 * a file that fits one of them is identified by its title.  A file titled
 * "<Title> (with bonus short story <Other>): A Novel" whose ISBN names the
 * work "<Title>" is identified by the ISBN: the edition's note is no part
 * of the file's title.
 */
static void
test_book_left_out(Fixture *fx, gconstpointer data)
{
	AxisMetaProviderStatus status;
	AxisMetaSearchAnswer answer;
	AxisBooksMatchHow how = AXIS_BOOKS_BY_NONE;
	gint64 work = 0;
	g_autofree gchar *board = NULL;

	sign_in(fx);
	axis_test_hardcover_set_modes(fx->hc, AXIS_TEST_HARDCOVER_OK, AXIS_TEST_HARDCOVER_BOOK_OTHER_SHAPE);
	search_hardcover(fx, "saltmere", &answer);
	g_assert_false(answer.saved);
	g_assert_null(answer.unreadable);
	g_assert_true(answer.partly);
	g_assert_cmpuint(answer.left_out, ==, 1);
	g_assert_cmpstr(answer.left_out_why, ==, "the compilation of a book is not true or false");
	g_assert_cmpint(answer.fetched_us, >, 0);
	g_assert_false(answer.stale);
	g_assert_cmpuint(answer.titles->len, ==, 2);
	g_assert_cmpstr(((AxisMetaTitle *)g_ptr_array_index(answer.titles, 0))->title, ==, "The Copperfen Gate");
	g_assert_cmpstr(((AxisMetaTitle *)g_ptr_array_index(answer.titles, 1))->title, ==, "The Saltmere Ledger");
	axis_meta_search_answer_clear(&answer);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_INFO, "Hardcover's answer to a search was read with 1 entry "
		"left out; the first (Hardcover id 9100004) because the compilation of a book is not true or false"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "*"), ==, 0);
	hardcover_status(fx, &status);
	g_assert_cmpint(status.unreadable_us, ==, 0);
	g_assert_cmpuint(status.unreadable_runs, ==, 0);
	g_assert_cmpint(status.readable_us, >, 0);
	axis_meta_provider_status_clear(&status);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_title WHERE provider_id = '9100004'"), ==, 0);

	/* A file that fits one of the two: identified by its title. */
	g_assert_cmpint(match_file(fx, "The Copperfen Gate: A Novel", "Example, Ann", NULL, &work, &how), ==,
		AXIS_BOOKS_FOUND_ONE);
	g_assert_cmpint(how, ==, AXIS_BOOKS_BY_TITLE);
	g_assert_cmpint(work, ==, query_int(fx, "SELECT id FROM meta_title WHERE provider = 'hardcover' AND provider_id ="
		" '9100003'"));
	board = attention_page(fx);
	assert_lacks(board, "Hardcover's answers cannot be read");

	/* A file whose title carries an edition's note, with the ISBN of the
	 * work: identified by the ISBN. */
	axis_test_hardcover_set_modes(fx->hc, AXIS_TEST_HARDCOVER_OK, AXIS_TEST_HARDCOVER_OK);
	work = 0;
	g_assert_cmpint(match_file(fx, "The Copperfen Gate (with bonus short story The Saltmere Ledger): A Novel",
		"Example, Ann", AXIS_TEST_HARDCOVER_GATE_ISBN, &work, &how), ==, AXIS_BOOKS_FOUND_ONE);
	g_assert_cmpint(how, ==, AXIS_BOOKS_BY_ISBN);
	g_assert_cmpint(work, ==, query_int(fx, "SELECT id FROM meta_title WHERE provider = 'hardcover' AND provider_id ="
		" '9100003'"));
	/* A note that is not an edition's ("Part 2") still tells another book. */
	g_assert_cmpint(match_file(fx, "The Copperfen Gate (Part 2)", "Example, Ann", AXIS_TEST_HARDCOVER_GATE_ISBN, &work,
		&how), ==, AXIS_BOOKS_FOUND_ISBN_DIFFERS);
}

/* As match_file(), through axis_books_match_full(): *@problem is what of
 * Hardcover's answer could not be used. */
static AxisBooksFound
match_file_full(
	Fixture      *fx,
	const gchar  *title,
	const gchar  *authors,
	gint64       *work,
	gchar       **problem
){
	g_autoptr(GError) error = NULL;
	g_autoptr(GArray) fit = g_array_new(FALSE, FALSE, sizeof(gint64));
	AxisDbConn *conn = axis_db_pool_acquire(fx->t->pool, &error);
	AxisBooksFound found = AXIS_BOOKS_FOUND_NONE;
	AxisBooksMatchHow how = AXIS_BOOKS_BY_NONE;
	AxisBooksSaid said;

	g_assert_no_error(error);
	memset(&said, 0, sizeof(said));
	said.title = title;
	said.authors = authors;
	g_assert_true(axis_books_match_full(fx->books, conn, axis_meta_provider_at(fx->meta, 0), &said, work, fit, &found,
		&how, problem, &error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->t->pool, conn);
	return found;
}

/*
 * add-books-module, task 15.23.  A search whose answer left a book out, of
 * which no book fits the file, is no answer: the file waits, and its
 * reason says how many books Hardcover's answer left out and why.  The
 * lookup is stored, but never as fresh: the next ask goes to Hardcover
 * again, and once the book is read, the file is identified.
 */
static void
test_partly_no_fit(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *problem = NULL;
	gint64 work = 0;
	guint before;

	sign_in(fx);
	axis_test_hardcover_set_modes(fx->hc, AXIS_TEST_HARDCOVER_OK, AXIS_TEST_HARDCOVER_BOOK_OTHER_SHAPE);
	g_assert_cmpint(match_file_full(fx, "Saltmere Cycle Omnibus", "Example, Ann", &work, &problem), ==,
		AXIS_BOOKS_FOUND_NO_ANSWER);
	g_assert_cmpint(work, ==, 0);
	g_assert_cmpstr(problem, ==, "Hardcover's answer about this file left out 1 book it could not read: the "
		"compilation of a book is not true or false");
	g_clear_pointer(&problem, g_free);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_search WHERE provider = 'hardcover' AND fetched_at ="
		" 'epoch'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_search WHERE provider = 'hardcover' AND fetched_at >"
		" 'epoch'"), ==, 0);

	/* Asked again: Hardcover is asked again, not the stored lookup. */
	before = axis_test_hardcover_count(fx->hc, &fx->hc->queries);
	g_assert_cmpint(match_file_full(fx, "Saltmere Cycle Omnibus", "Example, Ann", &work, &problem), ==,
		AXIS_BOOKS_FOUND_NO_ANSWER);
	g_assert_nonnull(problem);
	g_clear_pointer(&problem, g_free);
	g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->queries), >, before);

	/* The book read: identified, and the lookup stored as fresh. */
	axis_test_hardcover_set_modes(fx->hc, AXIS_TEST_HARDCOVER_OK, AXIS_TEST_HARDCOVER_OK);
	g_assert_cmpint(match_file_full(fx, "Saltmere Cycle Omnibus", "Example, Ann", &work, &problem), ==,
		AXIS_BOOKS_FOUND_ONE);
	g_assert_null(problem);
	g_assert_cmpint(work, ==, query_int(fx, "SELECT id FROM meta_title WHERE provider = 'hardcover' AND provider_id ="
		" '9100004'"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_search WHERE provider = 'hardcover' AND fetched_at ="
		" 'epoch'"), ==, 0);
	(void)data;
}

/* The books of any search: "Grey" (9100003) and "Grey (Movie Tie-in
 * Edition)" (9100001), both by Ann Example. */
static const gchar grey_books[] = "{\"data\": {\"books\": ["
	"{\"id\": 9100003, \"title\": \"Grey\", \"subtitle\": null, \"release_date\": \"2021-04-06\", "
	"\"release_year\": 2021, \"compilation\": false, \"is_partial_book\": false, \"canonical_id\": null, "
	"\"image\": null, \"contributions\": [{\"contribution\": null, \"author\": {\"id\": 8100001, \"name\": "
	"\"Ann Example\"}}]}, "
	"{\"id\": 9100001, \"title\": \"Grey (Movie Tie-in Edition)\", \"subtitle\": null, \"release_date\": "
	"\"2023-01-10\", \"release_year\": 2023, \"compilation\": false, \"is_partial_book\": false, "
	"\"canonical_id\": null, \"image\": null, \"contributions\": [{\"contribution\": null, \"author\": {\"id\": "
	"8100001, \"name\": \"Ann Example\"}}]}]}}";

/*
 * add-books-module, task 15.24.  Hardcover lists "Grey" and "Grey (Movie
 * Tie-in Edition)" by the same author.  A file titled "Grey" is the one
 * work "Grey"; one titled "Grey (Movie Tie-in Edition)" is that work only;
 * one titled "Grey (with bonus short story The Copperfen Gate)" fits no
 * work as written, and is "Grey" without its note.  A file titled "Grey
 * (Sample)" or "Grey (Deluxe Edition, Book Two)" fits neither.
 */
static void
test_edition_note_works(Fixture *fx, gconstpointer data)
{
	AxisBooksMatchHow how = AXIS_BOOKS_BY_NONE;
	gint64 grey;
	gint64 tie_in;
	gint64 work = 0;

	sign_in(fx);
	axis_test_hardcover_set_answer(fx->hc, TRUE, grey_books);
	g_assert_cmpint(match_file(fx, "Grey", "Example, Ann", NULL, &work, &how), ==, AXIS_BOOKS_FOUND_ONE);
	g_assert_cmpint(how, ==, AXIS_BOOKS_BY_TITLE);
	grey = query_int(fx, "SELECT id FROM meta_title WHERE provider = 'hardcover' AND provider_id = '9100003'");
	tie_in = query_int(fx, "SELECT id FROM meta_title WHERE provider = 'hardcover' AND provider_id = '9100001'");
	g_assert_cmpint(work, ==, grey);
	g_assert_cmpint(match_file(fx, "Grey (Movie Tie-in Edition)", "Ann Example", NULL, &work, &how), ==,
		AXIS_BOOKS_FOUND_ONE);
	g_assert_cmpint(work, ==, tie_in);
	g_assert_cmpint(match_file(fx, "Grey (with bonus short story The Copperfen Gate)", "Ann Example", NULL, &work,
		&how), ==, AXIS_BOOKS_FOUND_ONE);
	g_assert_cmpint(work, ==, grey);
	g_assert_cmpint(match_file(fx, "Grey (with bonus short story The Copperfen Gate): A Novel", "Ann Example", NULL,
		&work, &how), ==, AXIS_BOOKS_FOUND_ONE);
	g_assert_cmpint(work, ==, grey);
	g_assert_cmpint(match_file(fx, "Grey (Sample)", "Ann Example", NULL, &work, &how), ==, AXIS_BOOKS_FOUND_NONE);
	g_assert_cmpint(match_file(fx, "Grey (Deluxe Edition, Book Two)", "Ann Example", NULL, &work, &how), ==,
		AXIS_BOOKS_FOUND_NONE);
	axis_test_hardcover_set_answer(fx->hc, TRUE, NULL);
	(void)data;
}

/* A book of a search's answer: @id, titled @title, by Ann Example; with
 * the subtitle @subtitle, as JSON. */
#define BOOK_BY_ANN(id, title) BOOK_BY_ANN_SUB(id, title, "null")
#define BOOK_BY_ANN_SUB(id, title, subtitle) \
	"{\"id\": " id ", \"title\": \"" title "\", \"subtitle\": " subtitle ", \"release_date\": \"2021-04-06\", " \
	"\"release_year\": 2021, \"compilation\": false, \"is_partial_book\": false, \"canonical_id\": null, " \
	"\"image\": null, \"contributions\": [{\"contribution\": null, \"author\": {\"id\": 8100001, \"name\": " \
	"\"Ann Example\"}}]}"

static gint64
work_of(
	Fixture     *fx,
	const gchar *key
){
	g_autofree gchar *sql = g_strdup_printf("SELECT id FROM meta_title WHERE provider = 'hardcover' AND provider_id ="
		" '%s'", key);

	return query_int(fx, sql);
}

/*
 * add-books-module, task 16.10.  Hardcover lists a book twice and beside it
 * a volume of it: the file is the entry with exactly its title, the most
 * read (the first).  A file whose only work is a comic of the book is not
 * filed as the comic.
 */
static void
test_match_twins(Fixture *fx, gconstpointer data)
{
	AxisBooksMatchHow how = AXIS_BOOKS_BY_NONE;
	gint64 work = 0;

	sign_in(fx);
	axis_test_hardcover_set_answer(fx->hc, TRUE, "{\"data\": {\"books\": [" BOOK_BY_ANN("9100001", "Grey Harbor") ", "
		BOOK_BY_ANN("9100003", "Grey Harbor") ", " BOOK_BY_ANN("9100004", "Grey Harbor: Volume 1") "]}}");
	g_assert_cmpint(match_file(fx, "Grey Harbor", "Example, Ann", NULL, &work, &how), ==, AXIS_BOOKS_FOUND_ONE);
	g_assert_cmpint(how, ==, AXIS_BOOKS_BY_TITLE);
	g_assert_cmpint(work, ==, work_of(fx, "9100003"));
	g_assert_cmpint(match_file(fx, "Grey Harbor: Volume 1", "Example, Ann", NULL, &work, &how), ==,
		AXIS_BOOKS_FOUND_ONE);
	g_assert_cmpint(work, ==, work_of(fx, "9100004"));

	/* A subtitle that is a volume tells another book; one that notes the
	 * edition does not. */
	axis_test_hardcover_set_answer(fx->hc, TRUE, "{\"data\": {\"books\": [" BOOK_BY_ANN_SUB("9100003", "Quiet Orchard",
		"\"Volume 2\"") ", " BOOK_BY_ANN_SUB("9100001", "Quiet Orchard", "\"30th anniversary edition\"") "]}}");
	g_assert_cmpint(match_file(fx, "Quiet Orchard", "Example, Ann", NULL, &work, &how), ==, AXIS_BOOKS_FOUND_ONE);
	g_assert_cmpint(work, ==, work_of(fx, "9100001"));
	g_assert_cmpint(match_file(fx, "Ann Example", "Quiet Orchard", NULL, &work, &how), ==, AXIS_BOOKS_FOUND_ONE);
	g_assert_cmpint(work, ==, work_of(fx, "9100001"));

	axis_test_hardcover_set_answer(fx->hc, TRUE, "{\"data\": {\"books\": [" BOOK_BY_ANN("9100003",
		"Ember Road: The Graphic Novel") "]}}");
	g_assert_cmpint(match_file(fx, "Ember Road", "Example, Ann", NULL, &work, &how), ==, AXIS_BOOKS_FOUND_SEVERAL);
	g_assert_cmpint(match_file(fx, "Ember Road: The Graphic Novel", "Example, Ann", NULL, &work, &how), ==,
		AXIS_BOOKS_FOUND_ONE);
	axis_test_hardcover_set_answer(fx->hc, TRUE, NULL);
	(void)data;
}

/*
 * add-books-module, tasks 16.11 and 16.12.  What a file says, read
 * otherwise: a series before its title, its author misspelt, its title and
 * author swapped, no author, and an ISBN of another book.  The file's own
 * name is the witness.
 */
static void
test_match_otherwise(Fixture *fx, gconstpointer data)
{
	static const gchar gate[] = AXIS_TEST_HARDCOVER_GATE_ISBN;
	AxisBooksMatchHow how = AXIS_BOOKS_BY_NONE;
	gint64 work = 0;

	sign_in(fx);
	/* A series before the title: by the ISBN, and without one. */
	g_assert_cmpint(match_file(fx, "Saltmere 2 - The Copperfen Gate", "Example, Ann", gate, &work, &how), ==,
		AXIS_BOOKS_FOUND_ONE);
	g_assert_cmpint(how, ==, AXIS_BOOKS_BY_ISBN);
	g_assert_cmpint(work, ==, work_of(fx, "9100003"));
	g_assert_cmpint(match_file(fx, "Saltmere 2 - The Copperfen Gate", "Example, Ann", NULL, &work, &how), ==,
		AXIS_BOOKS_FOUND_ONE);
	g_assert_cmpint(how, ==, AXIS_BOOKS_BY_TITLE);
	g_assert_cmpint(work, ==, work_of(fx, "9100003"));

	/* An author misspelt inside the file, and not in its name. */
	g_assert_cmpint(match_file(fx, "The Copperfen Gate", "Exmaple, Ann", gate, &work, &how), ==,
		AXIS_BOOKS_FOUND_ISBN_DIFFERS);
	g_assert_cmpint(match_file_at(fx, "List/014 The Copperfen Gate - Ann Example.epub", "The Copperfen Gate",
		"Exmaple, Ann", gate, &work, &how), ==, AXIS_BOOKS_FOUND_ONE);
	g_assert_cmpint(how, ==, AXIS_BOOKS_BY_ISBN);

	/* The title and the author swapped; of another person, no book. */
	g_assert_cmpint(match_file(fx, "Ann Example", "The Copperfen Gate", NULL, &work, &how), ==, AXIS_BOOKS_FOUND_ONE);
	g_assert_cmpint(work, ==, work_of(fx, "9100003"));
	g_assert_cmpint(match_file(fx, "2004 - Example, Ann", "The Copperfen Gate [html]", NULL, &work, &how), ==,
		AXIS_BOOKS_FOUND_ONE);
	g_assert_cmpint(match_file(fx, "Bo Example", "The Copperfen Gate", NULL, &work, &how), ==, AXIS_BOOKS_FOUND_NONE);

	/* No author: the one the file's own name gives beside the title. */
	g_assert_cmpint(match_file(fx, "The Copperfen Gate", "Unknown", NULL, &work, &how), ==, AXIS_BOOKS_FOUND_NONE);
	g_assert_cmpint(match_file_at(fx, "List/008 The Copperfen Gate - Ann Example.epub", "The Copperfen Gate", "Unknown",
		NULL, &work, &how), ==, AXIS_BOOKS_FOUND_ONE);
	g_assert_cmpint(work, ==, work_of(fx, "9100003"));

	/* The ISBN of another book: a person chooses, unless the file's own
	 * name says what the file does. */
	g_assert_cmpint(match_file(fx, "The Saltmere Ledger", "Ann Example", gate, &work, &how), ==,
		AXIS_BOOKS_FOUND_ISBN_DIFFERS);
	g_assert_cmpint(match_file_at(fx, "List/The Copperfen Gate - Ann Example.epub", "The Saltmere Ledger",
		"Ann Example", gate, &work, &how), ==, AXIS_BOOKS_FOUND_ISBN_DIFFERS);
	g_assert_cmpint(match_file_at(fx, "List/007 The Saltmere Ledger - Ann Example.epub", "The Saltmere Ledger",
		"Ann Example", gate, &work, &how), ==, AXIS_BOOKS_FOUND_ONE);
	g_assert_cmpint(how, ==, AXIS_BOOKS_BY_TITLE);
	g_assert_cmpint(work, ==, work_of(fx, "9100001"));
	(void)data;
}

/* ── A file that its own words do not find (section 19 of the tasks) ─── */

/* What the matcher finds for the file at @path (nullable) that says @title
 * by @authors, with @isbn (each nullable), its folders' names used: how, and
 * the titles of the works in their order: "one by title: Grey", "near: Grey,
 * Silver", "isbn differs: Grey", "none". */
static gchar *
matched(
	Fixture     *fx,
	const gchar *path,
	const gchar *title,
	const gchar *authors,
	const gchar *isbn
){
	static const gchar *const founds[] = { "none", "one", "several", "no answer", "isbn differs", "folder differs",
		"near" };
	static const gchar *const hows[] = { "", " by isbn", " by identifier", " by title", " by name", " by folders" };
	g_autoptr(GError) error = NULL;
	g_autoptr(GArray) fit = g_array_new(FALSE, FALSE, sizeof(gint64));
	AxisDbConn *conn = axis_db_pool_acquire(fx->t->pool, &error);
	AxisBooksFound found = AXIS_BOOKS_FOUND_NONE;
	AxisBooksMatchHow how = AXIS_BOOKS_BY_NONE;
	AxisBooksSaid said;
	GString *text;
	gint64 work = 0;
	guint i;

	g_assert_no_error(error);
	memset(&said, 0, sizeof(said));
	said.title = title;
	said.authors = authors;
	said.isbn = isbn;
	said.path = path;
	said.use_folders = TRUE;
	g_assert_true(axis_books_match(fx->books, conn, axis_meta_provider_at(fx->meta, 0), &said, &work, fit, &found, &how,
		&error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->t->pool, conn);
	text = g_string_new(NULL);
	g_string_append_printf(text, "%s%s", founds[found], hows[how]);
	if (found == AXIS_BOOKS_FOUND_ONE) {
		g_array_set_size(fit, 0);
		g_array_append_val(fit, work);
	}
	for (i = 0; i < fit->len; i++) {
		g_autofree gchar *sql = g_strdup_printf("SELECT title FROM meta_title WHERE id = %" G_GINT64_FORMAT,
			g_array_index(fit, gint64, i));
		g_autofree gchar *name = axis_test_db_query(fx->t->db, sql);

		g_string_append_printf(text, "%s%s", i == 0 ? ": " : ", ", name);
	}
	return g_string_free(text, FALSE);
}

/* matched() is @expected, and Hardcover was asked for exactly the words
 * @asked ("; " between two searches).  Nothing of a search is kept from one
 * check to the next. */
static void
check_matched(
	Fixture     *fx,
	const gchar *path,
	const gchar *title,
	const gchar *authors,
	const gchar *isbn,
	const gchar *expected,
	const gchar *asked
){
	g_autofree gchar *got = NULL;
	g_autofree gchar *words = NULL;

	axis_test_db_exec(fx->t->db, "DELETE FROM meta_search");
	g_free(axis_test_hardcover_take_asked(fx->hc));
	got = matched(fx, path, title, authors, isbn);
	words = axis_test_hardcover_take_asked(fx->hc);
	if (g_strcmp0(got, expected) != 0 || g_strcmp0(words, asked) != 0) {
		g_printerr("# the file \"%s\" that says \"%s\" by \"%s\"\n#   is     \"%s\"\n#   not    \"%s\"\n"
			"#   asked  \"%s\"\n#   not    \"%s\"\n", path != NULL ? path : "", title != NULL ? title : "",
			authors != NULL ? authors : "", got, expected, words, asked);
		g_test_fail();
	}
}

#define BOOKS(list) "{\"data\": {\"books\": [" list "]}}"

/* The account of a person who is not an administrator, for the share. */
#define PERSON 2

typedef struct
{
	Fixture     *fx;
	gint64       asker;
	const gchar *words;
	gboolean     answered;
	gboolean     held;
} Searcher;

static gpointer
searcher_main(gpointer data)
{
	Searcher *searcher = data;
	g_autoptr(GError) error = NULL;
	AxisMetaSearchAnswer answer;

	memset(&answer, 0, sizeof(answer));
	g_assert_true(axis_meta_search_page_for(searcher->fx->meta, searcher->asker, AXIS_META_HARDCOVER_NAME,
		AXIS_META_KIND_BOOK, searcher->words, 0, 1, 4000, &answer, &error));
	g_assert_no_error(error);
	searcher->answered = !answer.saved;
	searcher->held = answer.held;
	axis_meta_search_answer_clear(&answer);
	return NULL;
}

/* (add-books-module, stage 7.)  At Hardcover's own pace, one a second in
 * bursts of 10, one person makes six searches at the same moment: three are
 * sent and answered, and an administrator's after them is answered in the 4
 * seconds that a page waits.  Another person's is not sent either. */
static void
test_share_at_once(Fixture *fx, gconstpointer data)
{
	static const gchar *const words[] = { "tide one", "tide two", "tide three", "tide four", "tide five", "tide six" };
	Searcher people[G_N_ELEMENTS(words)];
	Searcher other = { fx, PERSON + 1, "tide seven", FALSE, FALSE };
	Searcher admin = { fx, 0, "harbor", FALSE, FALSE };
	g_autoptr(GError) error = NULL;
	GThread *threads[G_N_ELEMENTS(words)];
	guint answered = 0;
	guint held = 0;
	guint before;
	guint i;

	fx->hc->info.burst = 10;
	sign_in(fx);
	g_assert_true(axis_settings_set(fx->settings, "metadata.hardcover_rate", "1", &error));
	g_assert_no_error(error);
	/* (The bucket is full again after the sign-in.) */
	g_usleep(1000 * 1000);
	before = axis_test_hardcover_count(fx->hc, &fx->hc->queries);
	for (i = 0; i < G_N_ELEMENTS(people); i++) {
		people[i] = admin;
		people[i].asker = PERSON;
		people[i].words = words[i];
		threads[i] = g_thread_new("searcher", searcher_main, &people[i]);
	}
	g_usleep(200 * 1000);
	searcher_main(&admin);
	searcher_main(&other);
	for (i = 0; i < G_N_ELEMENTS(people); i++) {
		g_thread_join(threads[i]);
		answered += people[i].answered ? 1 : 0;
		held += people[i].held ? 1 : 0;
	}
	g_assert_true(admin.answered);
	g_assert_true(other.held);
	g_assert_cmpuint(answered, ==, 3);
	g_assert_cmpuint(held, ==, 3);
	g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->queries), ==, before + 12);
}

/* The work of the ISBN AXIS_TEST_HARDCOVER_GATE_ISBN is titled @title from
 * now on, by @author. */
static void
isbn_is(
	Fixture     *fx,
	const gchar *title,
	const gchar *subtitle,
	const gchar *author
){
	g_autofree gchar *sub = subtitle != NULL ? g_strdup_printf("\"subtitle\": \"%s\"", subtitle) :
		g_strdup("\"subtitle\": null");
	g_autofree gchar *body = axis_test_hardcover_fixture_text("work-9100003.json", "The Copperfen Gate", title,
		"\"subtitle\": \"A Saltmere Tale\"", sub, "Ann Example", author, NULL);

	axis_test_hardcover_set_answer(fx->hc, FALSE, body);
	axis_test_db_exec(fx->t->db, "TRUNCATE meta_title CASCADE");
}

/*
 * add-books-module, tasks 19.10 and 19.11.  The name of a file as the
 * source of its book, after its own words: by itself only for a file that
 * gives no title, or as its title only the series and the number that the
 * name gives too, and only for exactly the title and the author; offered
 * otherwise.
 */
static void
test_match_name(Fixture *fx, gconstpointer data)
{
	sign_in(fx);
	axis_test_hardcover_set_search(fx->hc, "Grey Harbor Ann Example", BOOKS(BOOK_BY_ANN("9100001", "Grey Harbor") ", "
		BOOK_BY_ANN("9100004", "Grey Harbor and Other Tales")));
	axis_test_hardcover_set_search(fx->hc, "Ann Example Grey Harbor", BOOKS(BOOK_BY_ANN("9100001", "Grey Harbor")));
	axis_test_hardcover_set_search(fx->hc, "Silver Ann Example", BOOKS(BOOK_BY_ANN("9100003", "Silver: Ashes")));

	/* A file that says nothing: its name, in every form. */
	check_matched(fx, "List/Ann Example - [SALTMERE 06] - Grey Harbor (v5.0).mobi", NULL, NULL, NULL,
		"one by name: Grey Harbor", "Grey Harbor Ann Example");
	check_matched(fx, "List/Example, Ann - [Saltmere 06] - Grey Harbor (retail).epub", NULL, NULL, NULL,
		"one by name: Grey Harbor", "Grey Harbor Ann Example");
	check_matched(fx, "List/06. Grey Harbor by Ann Example.mobi", NULL, NULL, NULL, "one by name: Grey Harbor",
		"Grey Harbor Ann Example");
	check_matched(fx, "List/[SALTMERE 06] - Grey Harbor.epub", NULL, "Ann Example", NULL, "one by name: Grey Harbor",
		"Grey Harbor Ann Example");
	/* Nothing tells the author from the title: one search, read both ways,
	 * for exact fits. */
	check_matched(fx, "List/Ann Example - Grey Harbor.epub", NULL, NULL, NULL, "one by name: Grey Harbor",
		"Grey Harbor Ann Example");
	check_matched(fx, "List/Grey Harbor - Ann Example.epub", NULL, NULL, NULL, "one by name: Grey Harbor",
		"Ann Example Grey Harbor");
	/* Not exactly the title: offered. */
	check_matched(fx, "List/Ann Example - [SALTMERE 02] - Silver.epub", NULL, NULL, NULL, "near: Silver: Ashes",
		"Silver Ann Example");
	/* Not the author's whole name: offered. */
	axis_test_hardcover_set_search(fx->hc, "Grey Harbor Bo Example", BOOKS(BOOK_BY_ANN("9100001", "Grey Harbor")));
	check_matched(fx, "List/Bo Example - [SALTMERE 06] - Grey Harbor.epub", NULL, NULL, NULL, "near: Grey Harbor",
		"Grey Harbor Bo Example");
	/* Another author than the file says, a volume or several books: offered. */
	check_matched(fx, "List/Ann Example - [SALTMERE 06] - Grey Harbor.epub", NULL, "Bo Sample", NULL,
		"near: Grey Harbor", "Grey Harbor Ann Example");
	check_matched(fx, "List/Ann Example - Grey Harbor (Part 2).epub", NULL, "Ann Example", NULL, "near: Grey Harbor",
		"Grey Harbor Ann Example");
	check_matched(fx, "List/Ann Example - [SALTMERE 01-03] - Grey Harbor.epub", NULL, NULL, NULL, "near: Grey Harbor",
		"Grey Harbor Ann Example");
	check_matched(fx, "List/Summary of Grey Harbor - Ann Example.epub", NULL, "Ann Example", NULL, "near: Grey Harbor",
		"Grey Harbor Ann Example");
	check_matched(fx, "List/Ann Example - Summary of Grey Harbor.epub", NULL, "Ann Example", NULL, "none",
		"Summary of Grey Harbor Ann Example; Ann Example");

	/* Its title is only the series and the number that its name gives too. */
	check_matched(fx, "List/Ann Example - [SALTMERE, THE 06] - Grey Harbor (v5.0).mobi", "Saltmere VI, The",
		"Ann Example", NULL, "one by name: Grey Harbor",
		"Saltmere VI, The Ann Example; Ann Example The Saltmere VI; Grey Harbor Ann Example");
	check_matched(fx, "List/[SALTMERE 06] - Grey Harbor.epub", "Saltmere 06", "Example, Ann", NULL,
		"one by name: Grey Harbor", "Saltmere 06 Ann Example; Grey Harbor Ann Example");
	/* Another volume, another series, or another author: offered. */
	check_matched(fx, "List/Ann Example - [SALTMERE 07] - Grey Harbor.epub", "Saltmere 06", "Ann Example", NULL,
		"near: Grey Harbor", "Saltmere 06 Ann Example; Grey Harbor Ann Example");
	check_matched(fx, "List/Ann Example - [EMBER 06] - Grey Harbor.epub", "Saltmere 06", "Ann Example", NULL,
		"near: Grey Harbor", "Saltmere 06 Ann Example; Grey Harbor Ann Example");
	check_matched(fx, "List/Ann Example - [SALTMERE 06] - Grey Harbor.epub", "Saltmere 06", "Bo Sample", NULL,
		"near: Grey Harbor", "Saltmere 06 Bo Sample; Grey Harbor Ann Example");
	/* A title of its own is never overridden: the author's other book is
	 * offered. */
	check_matched(fx, "List/Ann Example - Grey Harbor.epub", "Tidewater", "Ann Example", NULL, "near: Grey Harbor",
		"Tidewater Ann Example; Grey Harbor Ann Example");
	/* And a file that its own words find asks nothing more. */
	check_matched(fx, "List/Ann Example - [SALTMERE 02] - Silver.epub", "Grey Harbor", "Ann Example", NULL,
		"one by title: Grey Harbor", "Grey Harbor Ann Example");

	/* With an ISBN: its work, when the name gives exactly its title and
	 * author beside a title that is none. */
	isbn_is(fx, "Quiet Orchard", NULL, "Ann Example");
	check_matched(fx, "List/Ann Example - [SALTMERE 06] - Quiet Orchard, The.epub", "Saltmere 06", "Ann Example",
		AXIS_TEST_HARDCOVER_GATE_ISBN, "one by isbn: Quiet Orchard", "");
	check_matched(fx, "List/Ann Example - [SALTMERE 05] - Quiet Orchard, The.epub", "Saltmere 06", "Ann Example",
		AXIS_TEST_HARDCOVER_GATE_ISBN, "isbn differs: Quiet Orchard",
		"Saltmere 06 Ann Example; Quiet Orchard, The Ann Example");
	/* The ISBN's book and the name's are two: both are offered. */
	check_matched(fx, "List/Ann Example - [SALTMERE 06] - Grey Harbor.epub", "Saltmere 06", "Ann Example",
		AXIS_TEST_HARDCOVER_GATE_ISBN, "isbn differs: Quiet Orchard, Grey Harbor",
		"Saltmere 06 Ann Example; Grey Harbor Ann Example");
	(void)data;
}

/*
 * add-books-module, task 19.12.  A folder that is no person's is no author,
 * and a list's folder "23. Title by Author" gives both.  A file that says
 * nothing is its folders' book as before, and asks no more for it, but not
 * when its name gives another book of that author or another volume.
 */
static void
test_match_folder(Fixture *fx, gconstpointer data)
{
	sign_in(fx);
	axis_test_hardcover_set_search(fx->hc, "Grey Harbor Ann Example", BOOKS(BOOK_BY_ANN("9100001", "Grey Harbor")));
	axis_test_hardcover_set_search(fx->hc, "Silver Ann Example", BOOKS(BOOK_BY_ANN("9100003", "Silver")));
	axis_test_hardcover_set_search(fx->hc, "Saltmere Ann Example", BOOKS(BOOK_BY_ANN("9100004", "Saltmere")));

	check_matched(fx, "Ann Example/Grey Harbor/untitled.epub", NULL, NULL, NULL, "one by folders: Grey Harbor",
		"Grey Harbor Ann Example");
	check_matched(fx, "Ann Example/Grey Harbor/Grey Harbor - Ann Example.epub", NULL, NULL, NULL,
		"one by folders: Grey Harbor", "Grey Harbor Ann Example");
	check_matched(fx, "Ann Example/Grey Harbor/gate - final.epub", NULL, NULL, NULL, "one by folders: Grey Harbor",
		"Grey Harbor Ann Example");
	check_matched(fx, "Top 100 Tales of the Sea/23. Grey Harbor by Ann Example/book.mobi", NULL, NULL, NULL,
		"one by folders: Grey Harbor", "Grey Harbor Ann Example");
	/* A pack's folder is no author: nobody is asked for by its name. */
	check_matched(fx, "Top 100 Tales of the Sea/Grey Harbor/book.epub", NULL, NULL, NULL, "none", "");
	check_matched(fx, "Fantasy Pack/Grey Harbor/book.epub", "Grey Harbor", NULL, NULL, "none", "");

	/* The name gives another book than the folder. */
	check_matched(fx, "Ann Example/Saltmere/Ann Example - [SALTMERE 02] - Silver.epub", NULL, NULL, NULL,
		"one by name: Silver", "Silver Ann Example");
	check_matched(fx, "Ann Example/Saltmere/Ann Example - Saltmere 3.epub", NULL, NULL, NULL, "near: Saltmere",
		"Saltmere 3 Ann Example; Saltmere Ann Example");
	(void)data;
}

/*
 * add-books-module, task 19.13.  A title that is a number, in digits or in
 * words: compared as one, and asked for the other way when no one work has
 * it as the file writes it.
 */
static void
test_match_number(Fixture *fx, gconstpointer data)
{
	sign_in(fx);
	axis_test_hardcover_set_search(fx->hc, "1931 Ann Example", BOOKS(BOOK_BY_ANN("9100001", "1931")));
	axis_test_hardcover_set_search(fx->hc, "Nineteen Thirty-One Ann Example", BOOKS(BOOK_BY_ANN("9100004",
		"Nineteen Thirty-One: The Graphic Novel")));
	axis_test_hardcover_set_search(fx->hc, "Forty-Two Ann Example", BOOKS(BOOK_BY_ANN("9100003", "42")));
	axis_test_hardcover_set_search(fx->hc, "1932 Ann Example", BOOKS(BOOK_BY_ANN("9100001", "1931")));

	check_matched(fx, NULL, "Nineteen Thirty-One", "Ann Example", NULL, "one by title: 1931",
		"Nineteen Thirty-One Ann Example; 1931 Ann Example");
	check_matched(fx, NULL, "1931", "Ann Example", NULL, "one by title: 1931", "1931 Ann Example");
	check_matched(fx, NULL, "Forty-Two", "Ann Example", NULL, "one by title: 42", "Forty-Two Ann Example");
	check_matched(fx, NULL, "42", "Ann Example", NULL, "one by title: 42", "42 Ann Example; Forty-Two Ann Example");
	/* Another number, and a title that merely holds one. */
	check_matched(fx, NULL, "1932", "Ann Example", NULL, "none",
		"1932 Ann Example; Nineteen Thirty-Two Ann Example");
	check_matched(fx, NULL, "Saltmere Two", "Ann Example", NULL, "none", "Saltmere Two Ann Example; "
		"Ann Example Saltmere Two; Ann Example");
	/* No more than two searches beyond those of its own words. */
	check_matched(fx, "List/Ann Example - Silver.epub", "Nineteen Thirty-Two", "Ann Example", NULL, "none",
		"Nineteen Thirty-Two Ann Example; 1932 Ann Example; Ann Example Nineteen Thirty-Two; Silver Ann Example");
	(void)data;
}

/*
 * add-books-module, task 19.14.  The ISBN of a study guide, a comic or a
 * play about the novel that the file says it is: the novel is looked for,
 * offered first, and never taken by itself.
 */
static void
test_match_guide(Fixture *fx, gconstpointer data)
{
	static const gchar isbn[] = AXIS_TEST_HARDCOVER_GATE_ISBN;

	sign_in(fx);
	axis_test_hardcover_set_search(fx->hc, "1931 Ann Example", BOOKS(BOOK_BY_ANN("9100001", "1931")));
	axis_test_hardcover_set_search(fx->hc, "Nineteen Thirty-One Ann Example", BOOKS(BOOK_BY_ANN("9100004",
		"Nineteen Thirty-One: The Graphic Novel")));
	axis_test_hardcover_set_search(fx->hc, "Grey Ann Example", BOOKS(BOOK_BY_ANN("9100001", "Grey")));
	axis_test_hardcover_set_search(fx->hc, "Notes on the Tide Ann Example", BOOKS(BOOK_BY_ANN("9100001",
		"Notes on the Tide")));

	isbn_is(fx, "Made-up Notes on Nineteen Thirty-One", NULL, "Dee Nobody");
	check_matched(fx, "List/Nineteen Thirty-One - Ann Example.epub", "Nineteen Thirty-One", "Ann Example", isbn,
		"isbn differs: 1931, Nineteen Thirty-One: The Graphic Novel, Made-up Notes on Nineteen Thirty-One",
		"Nineteen Thirty-One Ann Example; 1931 Ann Example");
	/* (The import folder names the ISBN's work, now last, by the store.) */
	{
		g_autoptr(GError) error = NULL;
		gint64 work = 0;

		g_assert_true(axis_meta_find_book_by_isbn(fx->meta, isbn, &work, &error));
		g_assert_no_error(error);
		g_assert_cmpint(work, ==, work_of(fx, "9100003"));
	}
	/* A guide whose title starts as the novel's, by the novel's author. */
	isbn_is(fx, "Grey: A Reader's Guide", NULL, "Ann Example");
	check_matched(fx, "List/Grey - Ann Example.epub", "Grey", "Ann Example", isbn,
		"isbn differs: Grey, Grey: A Reader's Guide", "Grey Ann Example");
	isbn_is(fx, "Grey", "The Graphic Novel", "Ann Example");
	check_matched(fx, NULL, "Grey", "Ann Example", isbn, "isbn differs: Grey, Grey", "Grey Ann Example");
	/* Without an ISBN, a comic whose title alone is the novel's. */
	axis_test_hardcover_set_search(fx->hc, "Ember Road Ann Example", BOOKS(BOOK_BY_ANN_SUB("9100004", "Ember Road",
		"\"The Graphic Novel\"")));
	check_matched(fx, NULL, "Ember Road", "Ann Example", NULL, "several by title: Ember Road",
		"Ember Road Ann Example");
	/* A guide that says it is one is the ISBN's, and a novel whose title
	 * only reads like a guide's is itself. */
	isbn_is(fx, "Grey: A Reader's Guide", NULL, "Ann Example");
	check_matched(fx, NULL, "Grey: A Reader's Guide", "Ann Example", isbn, "one by isbn: Grey: A Reader's Guide", "");
	isbn_is(fx, "Grey", "Notes on a Drowning", "Ann Example");
	check_matched(fx, NULL, "Grey", "Ann Example", isbn, "one by isbn: Grey", "");
	check_matched(fx, NULL, "Notes on the Tide", "Ann Example", NULL, "one by title: Notes on the Tide",
		"Notes on the Tide Ann Example");
	(void)data;
}

/*
 * add-books-module, task 19.15.  Two novels in one file, whose ISBN is that
 * of the first alone: the work that holds both is asked for and offered,
 * never taken; the first novel alone, or the collection for a file of the
 * first, is not taken either.
 */
static void
test_match_pair(Fixture *fx, gconstpointer data)
{
	static const gchar isbn[] = AXIS_TEST_HARDCOVER_GATE_ISBN;

	sign_in(fx);
	axis_test_hardcover_set_search(fx->hc, "Grey / Lantern Hours Ann Example", BOOKS(BOOK_BY_ANN("9100001",
		"Grey / Lantern Hours") ", " BOOK_BY_ANN("9100004", "Lantern Hours")));
	axis_test_hardcover_set_search(fx->hc, "Grey and the Lantern Ann Example", BOOKS(BOOK_BY_ANN("9100001",
		"Grey/The Lantern")));
	isbn_is(fx, "Grey", NULL, "Ann Example");
	check_matched(fx, "List/Ann Example - Grey & Lantern Hours.epub", "Grey & Lantern Hours", "Ann Example", isbn,
		"isbn differs: Grey / Lantern Hours, Grey", "Grey & Lantern Hours Ann Example; Ann Example Grey & Lantern "
		"Hours; Grey / Lantern Hours Ann Example");
	/* The first search holds it already: no more is asked. */
	check_matched(fx, "List/Ann Example - Grey and the Lantern.epub", "Grey and the Lantern", "Ann Example", isbn,
		"isbn differs: Grey/The Lantern, Grey", "Grey and the Lantern Ann Example; Ann Example Grey and the Lantern");
	/* Without an ISBN: offered. */
	check_matched(fx, NULL, "Grey and the Lantern", "Ann Example", NULL, "near: Grey/The Lantern",
		"Grey and the Lantern Ann Example; Ann Example Grey and the Lantern");
	/* A file of the first alone, with the ISBN of both. */
	axis_test_hardcover_set_search(fx->hc, "Grey Ann Example", BOOKS(BOOK_BY_ANN("9100001", "Grey")));
	isbn_is(fx, "Grey / Lantern Hours", NULL, "Ann Example");
	check_matched(fx, "List/Ann Example - Grey.epub", "Grey", "Ann Example", isbn,
		"isbn differs: Grey / Lantern Hours, Grey", "Grey Ann Example");
	(void)data;
}

/*
 * add-books-module, task 19.16.  A title with a slip of the pen, by exactly
 * the author: the work is offered, never taken, from the file's own search
 * or, when that finds nothing, from the author's books.
 */
static void
test_match_slip(Fixture *fx, gconstpointer data)
{
	sign_in(fx);
	axis_test_hardcover_set_search(fx->hc, "Ann Example", BOOKS(BOOK_BY_ANN("9100001", "Soul of the Tide") ", "
		BOOK_BY_ANN("9100003", "Saltmere 2") ", " BOOK_BY_ANN("9100004", "Silver")));
	axis_test_hardcover_set_search(fx->hc, "Soul of teh Tide Ann Example", BOOKS(BOOK_BY_ANN("9100001",
		"Soul of the Tide")));
	axis_test_hardcover_set_search(fx->hc, "Soulf of the Tide Bo Sample", BOOKS(BOOK_BY_ANN("9100001",
		"Soul of the Tide")));
	axis_test_hardcover_set_search(fx->hc, "Soul of the Tide Ann Example", BOOKS(BOOK_BY_ANN("9100001",
		"Soul of the Tide")));

	check_matched(fx, "List/Ann Example - [SALTMERE 05] - Soulf of the Tide.epub", "Soulf of the Tide", "Ann Example",
		NULL, "near: Soul of the Tide", "Soulf of the Tide Ann Example; Ann Example Soulf of the Tide; Ann Example");
	check_matched(fx, NULL, "Soul of teh Tide", "Ann Example", NULL, "near: Soul of the Tide",
		"Soul of teh Tide Ann Example; Ann Example Soul of teh Tide");
	/* The file's own title has the slip and its name does not: offered. */
	check_matched(fx, "List/Ann Example - Soul of the Tide.epub", "Soulf of the Tide", "Ann Example", NULL,
		"near: Soul of the Tide", "Soulf of the Tide Ann Example; Ann Example Soulf of the Tide; "
		"Soul of the Tide Ann Example");
	/* Another author, another volume, and a short title: not offered. */
	check_matched(fx, NULL, "Soulf of the Tide", "Bo Sample", NULL, "none",
		"Soulf of the Tide Bo Sample; Bo Sample Soulf of the Tide; Bo Sample");
	check_matched(fx, NULL, "Saltmere 3", "Ann Example", NULL, "none", "Saltmere 3 Ann Example; Ann Example");
	check_matched(fx, NULL, "Silvre", "Ann Example", NULL, "none", "Silvre Ann Example");
	(void)data;
}

/*
 * add-books-module, task 19.20.  The file's own search was answered, and
 * Hardcover does not answer the next one: a file that its name may find is
 * asked for again later; one whose title may only have a slip waits for a
 * person at once.
 */
static void
test_match_unanswered(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *name = NULL;
	g_autofree gchar *slip = NULL;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*Hardcover*");
	sign_in(fx);
	axis_test_hardcover_set_search(fx->hc, "Ann Example", BOOKS(BOOK_BY_ANN("9100001", "Soul of the Tide")));
	check_matched(fx, NULL, "Saltmere 06", "Ann Example", NULL, "none", "Saltmere 06 Ann Example; Ann Example");
	axis_test_db_exec(fx->t->db, "DELETE FROM meta_search WHERE query NOT ILIKE 'saltmere 06%'");
	axis_test_hardcover_set_modes(fx->hc, AXIS_TEST_HARDCOVER_OK, AXIS_TEST_HARDCOVER_BROKEN);
	name = matched(fx, "[SALTMERE 06] - Grey Harbor.epub", "Saltmere 06", "Ann Example", NULL);
	g_assert_cmpstr(name, ==, "no answer");
	slip = matched(fx, NULL, "Saltmere 06", "Ann Example", NULL);
	g_assert_cmpstr(slip, ==, "none");
	axis_test_hardcover_set_modes(fx->hc, AXIS_TEST_HARDCOVER_OK, AXIS_TEST_HARDCOVER_OK);
	(void)data;
}

/*
 * add-books-module, task 15.28.  Hardcover answers a token it does not take
 * as Hasura does, with a 200 whose error is "invalid-jwt": that is its 401.
 * Axis renews the sign-in once and asks again, with no back-off; refused
 * again with the token just given, the question fails, to be asked later,
 * with no back-off and no answer that could not be read; and when the
 * renewal is refused too, the sign-in is lost, as with a 401.
 */
static void
test_signin_in_errors(Fixture *fx, gconstpointer data)
{
	AxisMetaProviderStatus status;
	AxisMetaSearchAnswer answer;
	g_autofree gchar *kept = NULL;
	guint renewals;
	guint refused;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "Hardcover refused Axis's sign-in*");
	sign_in(fx);
	axis_test_hardcover_set_signin_in_errors(fx->hc, TRUE);
	renewals = axis_test_hardcover_count(fx->hc, &fx->hc->renewals);
	refused = axis_test_hardcover_count(fx->hc, &fx->hc->refused_queries);

	/* The token expired: renewed once, and the search answered. */
	axis_test_hardcover_expire_access(fx->hc);
	search_hardcover(fx, "made up refused once", &answer);
	g_assert_false(answer.saved);
	g_assert_cmpuint(answer.titles->len, >, 0);
	axis_meta_search_answer_clear(&answer);
	g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->renewals), ==, renewals + 1);
	g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->refused_queries), ==, refused + 1);
	hardcover_status(fx, &status);
	g_assert_cmpuint(status.limit.failures, ==, 0);
	g_assert_cmpuint(status.unreadable_runs, ==, 0);
	axis_meta_provider_status_clear(&status);

	/* Every token refused, the one just given too: the question fails. */
	axis_test_hardcover_set_modes(fx->hc, AXIS_TEST_HARDCOVER_OK, AXIS_TEST_HARDCOVER_REFUSE);
	search_hardcover(fx, "made up refused twice", &answer);
	g_assert_true(answer.saved);
	g_assert_null(answer.unreadable);
	g_assert_nonnull(answer.problem);
	g_assert_nonnull(strstr(answer.problem, "refused the access token it had just given Axis"));
	axis_meta_search_answer_clear(&answer);
	g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->renewals), ==, renewals + 2);
	hardcover_status(fx, &status);
	g_assert_cmpuint(status.limit.failures, ==, 0);
	g_assert_cmpuint(status.unreadable_runs, ==, 0);
	axis_meta_provider_status_clear(&status);
	kept = stored_refresh(fx);
	g_assert_nonnull(kept);
	g_clear_pointer(&kept, g_free);

	/* The renewal refused as well: the sign-in is lost. */
	axis_test_hardcover_set_modes(fx->hc, AXIS_TEST_HARDCOVER_REFUSE, AXIS_TEST_HARDCOVER_REFUSE);
	search_hardcover(fx, "made up refused for good", &answer);
	g_assert_true(answer.saved);
	axis_meta_search_answer_clear(&answer);
	kept = stored_refresh(fx);
	g_assert_null(kept);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_signin WHERE ended_why = 'refused'"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "Hardcover refused Axis's sign-in*"), ==, 1);
	axis_test_hardcover_set_modes(fx->hc, AXIS_TEST_HARDCOVER_OK, AXIS_TEST_HARDCOVER_OK);
	axis_test_hardcover_set_signin_in_errors(fx->hc, FALSE);
	(void)data;
}

/*
 * add-books-module, task 12.5.  Hardcover gives Axis's tokens back in the
 * error of an answer of 200, of a question that no longer fits
 * ("validation-failed") or of any other trouble ("unexpected"): whole, where
 * the cut at 200 characters ends one, and in part.  The search's problem
 * holds no part of 12 bytes or more of either token, and the tokens are in
 * no page, log line or table.
 */
static void
test_token_given_back(Fixture *fx, gconstpointer data)
{
	const gchar *code = data;
	g_autofree gchar *access = NULL;
	g_autofree gchar *refresh = NULL;
	g_autofree gchar *pad = g_strnfill(AXIS_META_GRAPHQL_MESSAGE_MAX_CHARS - 40, 'w');
	g_autofree gchar *body = NULL;
	AxisMetaSearchAnswer answer;
	AxisTestReply reply;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "Hardcover's answer*");
	sign_in(fx);
	g_mutex_lock(&fx->hc->lock);
	access = g_strdup(fx->hc->access);
	g_mutex_unlock(&fx->hc->lock);
	refresh = axis_test_hardcover_refresh(fx->hc);
	g_assert_nonnull(access);
	g_assert_nonnull(refresh);
	body = g_strdup_printf("{\"errors\": [{\"message\": \"the refresh token %s %.14s %s %sBearer %s\", \"extensions\": "
		"{\"code\": \"%s\"}}]}", refresh, access, access, pad, access, code);
	axis_test_hardcover_set_search(fx->hc, "made up given back", body);
	search_hardcover(fx, "made up given back", &answer);
	g_assert_true(answer.problem != NULL || answer.unreadable != NULL);
	g_assert_false(holds_part(answer.problem, access, AXIS_META_SECRET_PART_BYTES));
	g_assert_false(holds_part(answer.problem, refresh, AXIS_META_SECRET_PART_BYTES));
	g_assert_false(holds_part(answer.unreadable, access, AXIS_META_SECRET_PART_BYTES));
	g_assert_false(holds_part(answer.unreadable, refresh, AXIS_META_SECRET_PART_BYTES));
	axis_meta_search_answer_clear(&answer);
	reply = get_as_admin(fx, "/books/details");
	g_assert_false(holds_part(reply.body, access, AXIS_META_SECRET_PART_BYTES));
	axis_test_reply_clear(&reply);
	reply = get_as_admin(fx, "/books/add?q=made+up+given+back");
	g_assert_false(holds_part(reply.body, access, AXIS_META_SECRET_PART_BYTES));
	axis_test_reply_clear(&reply);
	assert_secrets_kept(fx);
}

/*
 * Spec (metadata): Signed in.  An administrator starts the sign-in on the
 * Book details page, which shows the code and Hardcover's address and
 * follows the sign-in by itself (htmx, no script of its own), and approves
 * Axis at Hardcover: the page says that Axis is signed in to Hardcover and
 * since when, and the budget used today.  Hardcover then leads, and its
 * tokens, renewed once on the way, are in no page, log line, stored job,
 * table or `axisd --check-database` output.  Signed out, the refresh token
 * is revoked at Hardcover and forgotten.
 */
static void
test_signed_in(Fixture *fx, gconstpointer data)
{
	static const gchar *const htmx_request[] = { "HX-Request", "true", NULL };
	AxisTestReply reply;
	g_autofree gchar *first = NULL;
	g_autofree gchar *second = NULL;

	/* Not signed in: Open Library gives the details; nothing is sent to
	 * Hardcover. */
	reply = get_as_admin(fx, "/books/details");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Axis is not signed in to Hardcover. Open Library gives the details and covers of "
		"books.");
	assert_contains(reply.body, "action=\"/books/details/sign-in\"");
	assert_contains(reply.body, "Open Library gives the details and covers of books.");
	assert_lacks(reply.body, "hx-get=\"/books/details/sign-in\"");
	assert_csp_clean(reply.body);
	save_page("signin-out.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as_admin(fx, "/books/add?q=saltmere");
	assert_contains(reply.body, "Open Library: Book details and covers from Open Library.");
	axis_test_reply_clear(&reply);
	/* The Metadata page sends a person to the Book details page. */
	reply = get_as_admin(fx, "/metadata");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "A sign-in, on the Book details page");
	assert_contains(reply.body, "Not signed in");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(requests_to_hardcover(fx), ==, 0);

	/* The sign-in: the code, Hardcover's address, the address with the code
	 * in it, and the part that follows it. */
	reply = post_as_admin(fx, "/books/details", "/books/details/sign-in", NULL);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "/books/details");
	axis_test_reply_clear(&reply);
	reply = get_as_admin(fx, "/books/details");
	assert_contains(reply.body, "<code>" AXIS_TEST_HARDCOVER_USER_CODE "</code>");
	assert_contains(reply.body, "href=\"https://hardcover.app/link\"");
	assert_contains(reply.body, "href=\"https://hardcover.app/link?user_code=WXYZ-2345\"");
	assert_contains(reply.body, "hx-get=\"/books/details/sign-in\"");
	assert_contains(reply.body, "hx-trigger=\"every 3s\"");
	assert_contains(reply.body, "hx-swap=\"outerHTML\"");
	assert_contains(reply.body, "action=\"/books/details/cancel\"");
	assert_csp_clean(reply.body);
	save_page("signin-waiting.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_page(fx, "/books/details/sign-in", htmx_request);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "id=\"hardcover-signin\"");
	assert_contains(reply.body, AXIS_TEST_HARDCOVER_USER_CODE);
	g_assert_null(axis_test_reply_header(&reply, "HX-Refresh"));
	axis_test_reply_clear(&reply);
	/* Asked again: the same code, no second request for one. */
	reply = post_as_admin(fx, "/books/details", "/books/details/sign-in", NULL);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_plex_count(fx->hc->api, "/oauth2/device"), ==, 1);

	/* Approved at Hardcover: the part says so by drawing the page again. */
	axis_test_hardcover_approve(fx->hc);
	g_assert_true(axis_test_hardcover_wait_state(fx->meta, AXIS_META_SIGNIN_SIGNED_IN, WAIT));
	reply = get_page(fx, "/books/details/sign-in", htmx_request);
	g_assert_cmpstr(axis_test_reply_header(&reply, "HX-Refresh"), ==, "true");
	axis_test_reply_clear(&reply);
	reply = get_as_admin(fx, "/books/details");
	assert_contains(reply.body, "Axis is signed in to Hardcover since");
	assert_contains(reply.body, "Hardcover does not tell Axis whose account it is signed in with");
	assert_contains(reply.body, "Questions to Hardcover today: 0 of 5000 used");
	assert_contains(reply.body, "action=\"/books/details/sign-out\"");
	assert_contains(reply.body, "Hardcover gives the details and covers of books. Open Library gives the cover of a "
		"book that Hardcover has none for, and answers when Hardcover does not.");
	assert_lacks(reply.body, AXIS_TEST_HARDCOVER_USER_CODE);
	assert_csp_clean(reply.body);
	save_page("signin-in.html", reply.body);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_signin WHERE provider = 'hardcover' AND signed_in_at IS"
		" NOT NULL AND renewing_since IS NULL AND ended_at IS NULL"), ==, 1);
	first = stored_refresh(fx);
	g_assert_nonnull(first);

	/* Hardcover leads: a search and an add ask it. */
	{
		g_autofree gchar *page = add_book(fx, find_on_add_page(fx, "copperfen", "The Copperfen Gate",
			"signin-add.html"));

		reply = get_as_admin(fx, page);
		assert_contains(reply.body, "From Hardcover, fetched");
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->queries), >=, 3);

	/* A week later the access token is refused: renewed once, the new
	 * refresh token stored before the new access token is used, and the
	 * question asked again. */
	axis_test_hardcover_expire_access(fx->hc);
	reply = get_as_admin(fx, "/books/add?q=ledger");
	assert_contains(reply.body, "The Saltmere Ledger");
	assert_contains(reply.body, "Hardcover: Book details and covers from Hardcover.");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->renewals), ==, 1);
	g_assert_false(fx->hc->chain_revoked);
	second = stored_refresh(fx);
	g_assert_nonnull(second);
	g_assert_cmpstr(second, !=, first);

	/* The Settings page neither shows the sign-in nor offers it. */
	reply = get_as_admin(fx, "/admin/settings");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, REFRESH_SETTING);
	assert_lacks(reply.body, "Hardcover sign-in");
	axis_test_reply_clear(&reply);
	reply = get_as_admin(fx, "/books/details");
	assert_contains(reply.body, "Questions to Hardcover today:");
	axis_test_reply_clear(&reply);
	reply = get_as_admin(fx, "/metadata");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "Not signed in");
	axis_test_reply_clear(&reply);

	assert_secrets_kept(fx);

	/* Signed out: revoked at Hardcover, then forgotten. */
	reply = post_as_admin(fx, "/books/details", "/books/details/sign-out", NULL);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=signed-out");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->revokes), ==, 1);
	g_assert_null(fx->hc->refresh);
	g_assert_null(stored_refresh(fx));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_signin"), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "audit: a sign-in to Hardcover started by=root*"), ==, 2);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "audit: signed Axis out of Hardcover by=root*"), ==, 1);
	reply = get_as_admin(fx, "/books/details?done=signed-out");
	assert_contains(reply.body, "Signed out: Hardcover revoked Axis's access, and Axis forgot it.");
	assert_contains(reply.body, "Axis is not signed in to Hardcover.");
	axis_test_reply_clear(&reply);
	assert_secrets_kept(fx);
}

/*
 * Spec (metadata): Refused.  Hardcover refuses the refresh token: nothing
 * more is sent to Hardcover, not even a request for a cover, Open Library
 * answers the searches, and "Needs
 * attention" says to sign in to Hardcover again, linking to the Book
 * details page.
 */
static void
test_refused(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *board = NULL;
	guint sent;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "Hardcover refused Axis's sign-in*");
	sign_in(fx);
	reply = get_as_admin(fx, "/books/add?q=copperfen");
	assert_contains(reply.body, "Hardcover: Book details and covers from Hardcover.");
	axis_test_reply_clear(&reply);

	axis_test_hardcover_set_modes(fx->hc, AXIS_TEST_HARDCOVER_REFUSE, AXIS_TEST_HARDCOVER_OK);
	axis_test_hardcover_expire_access(fx->hc);
	reply = get_as_admin(fx, "/books/add?q=ledger");
	g_assert_cmpuint(reply.status, ==, 200);
	/* Open Library answered instead, and the page says why. */
	assert_contains(reply.body, "The Saltmere Ledger");
	assert_contains(reply.body, "Open Library: Book details and covers from Open Library.");
	assert_contains(reply.body, "Hardcover did not answer (");
	assert_contains(reply.body, "so Open Library answered instead.");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->renewals), ==, 1);
	g_assert_null(stored_refresh(fx));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_signin WHERE ended_why = 'refused' AND signed_in_at IS"
		" NULL AND renewing_since IS NULL"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "Hardcover refused Axis's sign-in*"), ==, 1);

	/* Nothing more is sent to Hardcover: searches, the header's search,
	 * the pages, the notices. */
	sent = requests_to_hardcover(fx);
	reply = get_as_admin(fx, "/books/add?q=saltmere+again");
	assert_contains(reply.body, "Open Library: Book details and covers from Open Library.");
	assert_lacks(reply.body, "Hardcover did not answer");
	axis_test_reply_clear(&reply);
	reply = get_as_admin(fx, "/search?q=saltmere&kind=book");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The Saltmere Ledger");
	axis_test_reply_clear(&reply);
	board = attention_page(fx);
	assert_contains(board, "Hardcover refused Axis's sign-in: sign in to Hardcover again.");
	assert_contains(board, "href=\"/books/details#hardcover\"");
	assert_contains(board, "Open Book details");
	save_page("refused-attention.html", board);
	reply = get_as_admin(fx, "/books/details");
	assert_contains(reply.body, "Hardcover refused Axis's sign-in on");
	assert_contains(reply.body, "href=\"" AXIS_META_HARDCOVER_ACCOUNT_URL "\"");
	assert_contains(reply.body, "action=\"/books/details/sign-in\"");
	assert_contains(reply.body, "Open Library gives the details and covers of books.");
	assert_csp_clean(reply.body);
	save_page("refused-details.html", reply.body);
	axis_test_reply_clear(&reply);
	/* Not even a cover of Hardcover's that is not kept yet: it waits for a
	 * sign-in. */
	reply = get_as_admin(fx, "/search/poster?provider=hardcover&ref=%2Feditions%2F6100003%2Fmade-up-copperfen-cover.jpg"
		"&size=page&try=0&t=The%20Copperfen%20Gate");
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	(void)axis_test_pump_until(never, NULL, 500);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_artwork WHERE provider = 'hardcover' AND size = 'poster'"
		" AND sha256 IS NOT NULL"), ==, 0);
	g_assert_cmpuint(requests_to_hardcover(fx), ==, sent);
	g_assert_false(fx->hc->chain_revoked);
	assert_secrets_kept(fx);

	/* Signed in again: the notice ends. */
	axis_test_hardcover_set_modes(fx->hc, AXIS_TEST_HARDCOVER_OK, AXIS_TEST_HARDCOVER_OK);
	sign_in(fx);
	g_free(board);
	board = attention_page(fx);
	assert_lacks(board, "sign in to Hardcover again");
}

/*
 * The refresh token's rotation, step by step (axis-meta-signin.c): a 429
 * keeps it; an answer that is lost spends it, so it is never sent again
 * and the sign-in is lost; one renewal at a time for many questions; and a
 * daemon stopped in the middle of one.
 */
static gpointer
search_thread(gpointer data)
{
	gpointer *args = data;
	Fixture *fx = args[0];
	g_autoptr(GError) error = NULL;
	AxisMetaSearchAnswer answer;

	if (!axis_meta_search(fx->meta, AXIS_META_HARDCOVER_NAME, AXIS_META_KIND_BOOK, args[1], 0, WAIT, &answer, &error))
		g_error("the search failed: %s", error->message);
	axis_meta_search_answer_clear(&answer);
	return NULL;
}

static AxisMeta *
restarted(
	Fixture   *fx,
	gboolean   with_provider
){
	g_autoptr(GError) error = NULL;
	AxisMeta *meta = axis_meta_new(fx->t->pool, fx->settings, fx->data, &error);
	AxisMetaTuning tuning;

	g_assert_no_error(error);
	if (with_provider)
		g_assert_true(axis_meta_add_provider(meta, &fx->hc->info, &error));
	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 1500;
	tuning.signin_poll_ms = 20;
	axis_meta_set_tuning(meta, &tuning);
	return meta;
}

static void
test_rotation(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *kept = NULL;
	g_autofree gchar *after = NULL;
	AxisMetaSearchAnswer answer;
	AxisMetaSigninStatus status;
	GThread *threads[3];
	gpointer args[3][2];
	guint i;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "Hardcover: the answer to the renewal*");
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "Hardcover: the daemon stopped while the sign-in was being renewed*");
	sign_in(fx);
	kept = stored_refresh(fx);

	/* A 429 to the renewal: the token was not spent, and is kept. */
	axis_test_hardcover_set_modes(fx->hc, AXIS_TEST_HARDCOVER_BUSY, AXIS_TEST_HARDCOVER_OK);
	axis_test_hardcover_expire_access(fx->hc);
	g_assert_true(axis_meta_search(fx->meta, AXIS_META_HARDCOVER_NAME, AXIS_META_KIND_BOOK, "first", 0, WAIT, &answer,
		&error));
	g_assert_true(answer.saved);
	axis_meta_search_answer_clear(&answer);
	after = stored_refresh(fx);
	g_assert_cmpstr(after, ==, kept);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_signin WHERE renewing_since IS NULL AND ended_at IS"
		" NULL"), ==, 1);

	/* Three questions at once, the Retry-After waited out: one renewal, with
	 * the token kept, and the three answered. */
	axis_test_hardcover_set_modes(fx->hc, AXIS_TEST_HARDCOVER_OK, AXIS_TEST_HARDCOVER_OK);
	g_usleep(1100 * 1000);
	for (i = 0; i < G_N_ELEMENTS(threads); i++) {
		args[i][0] = fx;
		args[i][1] = i == 0 ? "second" : i == 1 ? "third" : "fourth";
		threads[i] = g_thread_new("search", search_thread, args[i]);
	}
	for (i = 0; i < G_N_ELEMENTS(threads); i++)
		g_thread_join(threads[i]);
	g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->renewals), ==, 2);
	g_assert_false(fx->hc->chain_revoked);
	g_free(after);
	after = stored_refresh(fx);
	g_assert_cmpstr(after, !=, kept);
	{
		g_autofree gchar *good = axis_test_hardcover_refresh(fx->hc);

		g_assert_cmpstr(after, ==, good);
	}

	/* A daemon stopped after marking a renewal but before sending it: the
	 * token in the store is good, and is used. */
	axis_test_db_exec(fx->t->db, "UPDATE meta_signin SET renewing_since = now()");
	{
		AxisMeta *meta = restarted(fx, TRUE);

		axis_meta_signin_get_status(meta, AXIS_META_HARDCOVER_NAME, &status);
		g_assert_cmpint(status.state, ==, AXIS_META_SIGNIN_SIGNED_IN);
		axis_meta_signin_status_clear(&status);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_signin WHERE renewing_since IS NULL"), ==, 1);
		axis_meta_stop(meta);
		axis_meta_unref(meta);
	}

	/* The answer to a renewal lost: the token may be spent, so it is never
	 * sent again; the sign-in is lost, and the page and the notice say so. */
	axis_test_hardcover_set_modes(fx->hc, AXIS_TEST_HARDCOVER_DROP, AXIS_TEST_HARDCOVER_OK);
	axis_test_hardcover_expire_access(fx->hc);
	g_assert_true(axis_meta_search(fx->meta, AXIS_META_HARDCOVER_NAME, AXIS_META_KIND_BOOK, "fifth", 0, WAIT, &answer,
		&error));
	g_assert_true(answer.saved);
	axis_meta_search_answer_clear(&answer);
	g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->renewals), ==, 3);
	g_assert_null(stored_refresh(fx));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_signin WHERE ended_why = 'lost'"), ==, 1);
	axis_test_hardcover_set_modes(fx->hc, AXIS_TEST_HARDCOVER_OK, AXIS_TEST_HARDCOVER_OK);
	g_assert_true(axis_meta_search(fx->meta, AXIS_META_HARDCOVER_NAME, AXIS_META_KIND_BOOK, "sixth", 0, WAIT, &answer,
		&error));
	axis_meta_search_answer_clear(&answer);
	g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->renewals), ==, 3);
	g_assert_false(fx->hc->chain_revoked);
	{
		AxisTestReply reply = get_as_admin(fx, "/books/details");
		g_autofree gchar *board = attention_page(fx);

		assert_contains(reply.body, "Axis's sign-in to Hardcover was lost on");
		assert_contains(reply.body, "so it may have been used up, and Axis does not use it again");
		axis_test_reply_clear(&reply);
		assert_contains(board, "Axis's sign-in to Hardcover was lost: sign in to Hardcover again.");
	}

	/* A daemon stopped after taking the token out of the store, and before
	 * the answer was stored: lost, and said so. */
	sign_in(fx);
	axis_test_db_exec(fx->t->db, "UPDATE meta_signin SET renewing_since = now()");
	g_assert_true(axis_settings_clear(fx->settings, REFRESH_SETTING, &error));
	{
		AxisMeta *meta = restarted(fx, TRUE);

		axis_meta_signin_get_status(meta, AXIS_META_HARDCOVER_NAME, &status);
		g_assert_cmpint(status.state, ==, AXIS_META_SIGNIN_LOST);
		axis_meta_signin_status_clear(&status);
		axis_meta_stop(meta);
		axis_meta_unref(meta);
	}
	assert_secrets_kept(fx);
}

/*
 * Spec (metadata): A search by an author's name.  "gus mockname" on the Add
 * page, first answered by Open Library (Axis not signed in to Hardcover),
 * then by Hardcover: the book of that title first, then the made-up Gus
 * Mockname's works, most read first, then the other books with his name's
 * words in their titles, and how many books the provider counts; the next
 * page has the rest of his works, and no page after it.  Each of his 25
 * works is on one page, once.  A page is two questions to Open Library, or
 * three to Hardcover.
 */
static void
test_author_pages(Fixture *fx, gconstpointer data)
{
	static const guint read[] = { 4, 11, 18, 25, 7, 14, 21, 3, 10, 17, 24, 6, 13, 20, 2, 9, 16, 23, 5, 12, 19, 1, 8,
		15, 22 };
	guint pass;

	for (pass = 0; pass < 2; pass++) {
		const gchar *label = pass == 0 ? "Open Library" : "Hardcover";
		const gchar *name = pass == 0 ? "openlibrary" : "hardcover";
		g_autofree gchar *found = g_strdup_printf("%s found 28 books.", label);
		g_autofree gchar *second = g_strdup_printf("/books/add?q=gus%%20mockname&page=2&from=%s", name);
		g_autofree gchar *next = g_strdup_printf("href=\"/books/add?q=gus%%20mockname&amp;page=2&amp;from=%s\"", name);
		g_autofree gchar *first = g_strdup_printf("href=\"/books/add?q=gus%%20mockname&amp;page=1&amp;from=%s\"",
			name);
		guint questions;
		guint searches;
		AxisTestReply reply;
		const gchar *before;
		guint i;

		if (pass == 1)
			sign_in(fx);
		questions = axis_test_hardcover_count(fx->hc, &fx->hc->queries);
		searches = axis_test_plex_count(fx->ol->api, "/search.json");
		reply = get_as_admin(fx, "/books/add?q=gus%20mockname");
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, found);
		/* The book of that title, his works most read first, the others. */
		before = card_at(reply.body, "Gus Mockname");
		for (i = 0; i < 20; i++) {
			g_autofree gchar *tale = g_strdup_printf("Made-up Tale %02u", read[i]);
			const gchar *at = card_at(reply.body, tale);

			g_assert_true(at > before);
			before = at;
		}
		g_assert_true(card_at(reply.body, "The Mockname Papers") > before);
		g_assert_true(card_at(reply.body, "Gus and the Mockname Fair") > before);
		g_assert_cmpuint(count_of(reply.body, "aria-label=\"Add Made-up Tale "), ==, 20);
		g_assert_cmpuint(count_of(reply.body, "aria-label=\"Add "), ==, 23);
		assert_contains(reply.body, "<nav class=\"pager\" aria-label=\"Pages\">");
		assert_contains(reply.body, next);
		assert_contains(reply.body, ">Next</a>");
		assert_lacks(reply.body, "Previous page");
		if (pass == 1)
			assert_contains(reply.body, "provider=hardcover&amp;ref=%2Feditions%2F6100304%2Fmade-up-tale.jpg");
		assert_csp_clean(reply.body);
		save_page(pass == 0 ? "author-openlibrary-1.html" : "author-hardcover-1.html", reply.body);
		axis_test_reply_clear(&reply);
		if (pass == 1) {
			g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->queries), ==, questions + 3);
		} else {
			g_assert_cmpuint(axis_test_plex_count(fx->ol->api, "/search.json"), ==, searches + 2);
			g_assert_cmpuint(requests_to_hardcover(fx), ==, 0);
		}

		/* The next page: the rest of his works, and none after it. */
		reply = get_as_admin(fx, second);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, found);
		assert_contains(reply.body, "This is page 2 of them.");
		before = reply.body;
		for (i = 20; i < G_N_ELEMENTS(read); i++) {
			g_autofree gchar *tale = g_strdup_printf("Made-up Tale %02u", read[i]);
			const gchar *at = card_at(reply.body, tale);

			g_assert_true(at > before);
			before = at;
		}
		g_assert_cmpuint(count_of(reply.body, "aria-label=\"Add "), ==, 5);
		/* The page before is the first. */
		assert_contains(reply.body, first);
		assert_contains(reply.body, ">Previous</a>");
		assert_contains(reply.body, ">First</a>");
		assert_lacks(reply.body, "Next page");
		assert_csp_clean(reply.body);
		save_page(pass == 0 ? "author-openlibrary-2.html" : "author-hardcover-2.html", reply.body);
		axis_test_reply_clear(&reply);
		if (pass == 1)
			g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->queries), ==, questions + 6);
		else
			g_assert_cmpuint(axis_test_plex_count(fx->ol->api, "/search.json"), ==, searches + 4);
	}

	/* Past the last page: said, with the way back. */
	{
		AxisTestReply reply = get_as_admin(fx, "/books/add?q=gus%20mockname&page=3&from=hardcover");

		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "There are no more results.");
		assert_contains(reply.body, ">First</a>");
		axis_test_reply_clear(&reply);
	}
	/* A page that is not one: the first. */
	{
		AxisTestReply reply = get_as_admin(fx, "/books/add?q=gus%20mockname&page=0x2&from=..%2F");

		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "Hardcover found 28 books.");
		assert_lacks(reply.body, "This is page");
		axis_test_reply_clear(&reply);
	}
}

/*
 * The day's budget: Hardcover's RateLimit headers say what is left; when
 * nothing is, no question is sent, Open Library answers the Books pages,
 * and the Book details page says how much was used.  Without the headers,
 * Axis counts its own questions.
 */
static void
test_budget(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisMetaSearchAnswer answer;
	AxisMetaSigninStatus status;
	AxisTestReply reply;
	guint sent;

	sign_in(fx);
	g_assert_true(axis_meta_search(fx->meta, AXIS_META_HARDCOVER_NAME, AXIS_META_KIND_BOOK, "counted", 0, WAIT,
		&answer, &error));
	axis_meta_search_answer_clear(&answer);
	axis_meta_signin_get_status(fx->meta, AXIS_META_HARDCOVER_NAME, &status);
	g_assert_false(status.budget_from_provider);
	/* A search is three questions. */
	g_assert_cmpint(status.budget_used, ==, 3);
	g_assert_cmpint(status.budget_limit, ==, AXIS_META_HARDCOVER_DAY_BUDGET);
	axis_meta_signin_status_clear(&status);

	g_mutex_lock(&fx->hc->lock);
	fx->hc->ratelimit = TRUE;
	fx->hc->day_remaining = 3;
	g_mutex_unlock(&fx->hc->lock);
	g_assert_true(axis_meta_search(fx->meta, AXIS_META_HARDCOVER_NAME, AXIS_META_KIND_BOOK, "the last three", 0, WAIT,
		&answer, &error));
	g_assert_false(answer.saved);
	axis_meta_search_answer_clear(&answer);
	axis_meta_signin_get_status(fx->meta, AXIS_META_HARDCOVER_NAME, &status);
	g_assert_true(status.budget_from_provider);
	g_assert_cmpint(status.budget_used, ==, 5000);
	g_assert_cmpint(status.budget_limit, ==, 5000);
	g_assert_cmpint(status.budget_reset_us, >, g_get_real_time());
	axis_meta_signin_status_clear(&status);

	/* Spent: nothing is sent, and Open Library answers. */
	sent = requests_to_hardcover(fx);
	g_assert_true(axis_meta_search(fx->meta, AXIS_META_HARDCOVER_NAME, AXIS_META_KIND_BOOK, "one more", 0, WAIT,
		&answer, &error));
	g_assert_true(answer.saved);
	assert_contains(answer.problem, "questions for today are used up");
	axis_meta_search_answer_clear(&answer);
	reply = get_as_admin(fx, "/books/add?q=ledger");
	assert_contains(reply.body, "Open Library: Book details and covers from Open Library.");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(requests_to_hardcover(fx), ==, sent);
	reply = get_as_admin(fx, "/books/details");
	assert_contains(reply.body, "Questions to Hardcover today: 5000 of 5000 used, as Hardcover counts them");
	assert_contains(reply.body, "Open Library gives the details and covers of books.");
	axis_test_reply_clear(&reply);
}

/*
 * The sign-in's other ends: Hardcover asks Axis to slow down, a person
 * declines, the code's addresses are on another host (the declared one is
 * shown), a sign-in is cancelled, and a second one while signed in is
 * refused.
 */
static void
test_signin_ends(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisMetaSigninStatus status;
	AxisTestReply reply;

	/* Declined, after a slow_down. */
	g_mutex_lock(&fx->hc->lock);
	fx->hc->slow_down = TRUE;
	g_mutex_unlock(&fx->hc->lock);
	g_assert_true(axis_meta_signin_start(fx->meta, AXIS_META_HARDCOVER_NAME, &error));
	g_assert_no_error(error);
	axis_test_hardcover_deny(fx->hc);
	g_assert_true(axis_test_hardcover_wait_state(fx->meta, AXIS_META_SIGNIN_SIGNED_OUT, WAIT));
	axis_meta_signin_get_status(fx->meta, AXIS_META_HARDCOVER_NAME, &status);
	g_assert_cmpstr(status.problem, ==, "The sign-in was declined at Hardcover.");
	axis_meta_signin_status_clear(&status);
	g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->polls), >=, 2);
	reply = get_as_admin(fx, "/books/details");
	assert_contains(reply.body, "The sign-in was declined at Hardcover.");
	axis_test_reply_clear(&reply);

	/* Addresses elsewhere: never shown. */
	g_mutex_lock(&fx->hc->lock);
	fx->hc->denied = FALSE;
	fx->hc->elsewhere = TRUE;
	g_mutex_unlock(&fx->hc->lock);
	g_assert_true(axis_meta_signin_start(fx->meta, AXIS_META_HARDCOVER_NAME, &error));
	axis_meta_signin_get_status(fx->meta, AXIS_META_HARDCOVER_NAME, &status);
	g_assert_cmpint(status.state, ==, AXIS_META_SIGNIN_WAITING);
	g_assert_cmpstr(status.link, ==, "https://hardcover.app/link");
	g_assert_null(status.link_complete);
	axis_meta_signin_status_clear(&status);
	reply = get_as_admin(fx, "/books/details");
	assert_lacks(reply.body, "link.example");
	axis_test_reply_clear(&reply);

	/* Cancelled. */
	reply = post_as_admin(fx, "/books/details", "/books/details/cancel", NULL);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	axis_meta_signin_get_status(fx->meta, AXIS_META_HARDCOVER_NAME, &status);
	g_assert_cmpint(status.state, ==, AXIS_META_SIGNIN_SIGNED_OUT);
	axis_meta_signin_status_clear(&status);

	/* Signed in, a second sign-in is refused. */
	g_mutex_lock(&fx->hc->lock);
	fx->hc->elsewhere = FALSE;
	g_mutex_unlock(&fx->hc->lock);
	sign_in(fx);
	g_assert_false(axis_meta_signin_start(fx->meta, AXIS_META_HARDCOVER_NAME, &error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID);
	g_clear_error(&error);
	reply = post_as_admin(fx, "/books/details", "/books/details/sign-in", NULL);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Axis is signed in to Hardcover already");
	axis_test_reply_clear(&reply);
	assert_secrets_kept(fx);
}

/*
 * Spec (metadata): The refresh's share is spent.  The refresh of follows
 * asks Hardcover at most its share of the day: past it, nothing is sent and
 * the follows not yet read wait for the next day, still due, while a
 * person's search, add and follow are still answered.
 */
static void
test_refresh_share_spent(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GArray) works = NULL;
	AxisMetaSearchAnswer answer;
	AxisMetaSigninStatus status;
	AxisBooksFollowsReport report;
	AxisBooksFollowSpec spec;
	gboolean complete = FALSE;
	gint64 series = 0;
	gint64 follow = 0;
	guint added = 0;
	guint sent;

	sign_in(fx);
	/* A share of two: two reads, and the third is not sent. */
	g_assert_true(axis_meta_fetch_series_works(fx->meta, AXIS_META_HARDCOVER_NAME, "7100001", 2, NULL, &series,
		NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpint(series, >, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_book_series_member m JOIN meta_book_series_key k"
		" ON k.series_id = m.series_id WHERE k.value = '7100001'"), ==, 5);
	g_assert_true(axis_meta_fetch_author_works(fx->meta, AXIS_META_HARDCOVER_NAME, "8100001", 2, NULL, &works,
		&complete, &error));
	g_assert_no_error(error);
	g_assert_true(complete);
	/* Her works, not the book she wrote a foreword for. */
	g_assert_cmpuint(works->len, ==, 7);
	sent = requests_to_hardcover(fx);
	g_assert_false(axis_meta_fetch_series_works(fx->meta, AXIS_META_HARDCOVER_NAME, "7100001", 2, NULL, &series,
		NULL, &error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_RATE_LIMITED);
	assert_contains(error->message, "the refresh of follows has used its 2 questions of Hardcover for today");
	g_clear_error(&error);
	g_assert_cmpuint(requests_to_hardcover(fx), ==, sent);
	axis_meta_signin_get_status(fx->meta, AXIS_META_HARDCOVER_NAME, &status);
	g_assert_cmpint(status.share_used, ==, 2);
	g_assert_cmpint(status.budget_used, ==, 2);
	axis_meta_signin_status_clear(&status);

	/* A person's search is still answered by Hardcover, and a person's
	 * read of the series. */
	g_assert_true(axis_meta_search(fx->meta, AXIS_META_HARDCOVER_NAME, AXIS_META_KIND_BOOK, "still asked", 0, WAIT,
		&answer, &error));
	g_assert_false(answer.saved);
	axis_meta_search_answer_clear(&answer);
	g_assert_true(axis_meta_fetch_series_works(fx->meta, AXIS_META_HARDCOVER_NAME, "7100001", 0, NULL, &series,
		NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(requests_to_hardcover(fx), ==, sent + 4);

	/* The module's refresh, with a share of three (two used): the series
	 * and the author are followed, a person's follows (not counted), and
	 * both are due; the series is read, and the author waits, still due. */
	g_assert_true(axis_settings_set(fx->settings, "books.provider_budget", "3", &error));
	g_assert_no_error(error);
	memset(&spec, 0, sizeof(spec));
	spec.kind = AXIS_BOOKS_FOLLOW_SERIES;
	spec.target_id = series;
	spec.main_only = TRUE;
	g_assert_true(axis_books_follow_start(fx->books, &spec, "root", &follow, &added, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(added, ==, 3);
	spec.kind = AXIS_BOOKS_FOLLOW_AUTHOR;
	spec.target_id = query_int(fx, "SELECT author_id FROM meta_book_author_key WHERE value = '8100001'");
	g_assert_true(axis_books_follow_start(fx->books, &spec, "root", &follow, &added, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(added, ==, 0);
	axis_meta_signin_get_status(fx->meta, AXIS_META_HARDCOVER_NAME, &status);
	g_assert_cmpint(status.share_used, ==, 2);
	axis_meta_signin_status_clear(&status);
	axis_test_db_exec(fx->t->db, "UPDATE book_follow SET next_refresh_at = now() - CASE kind WHEN 'series' THEN"
		" interval '2 minutes' ELSE interval '1 minute' END");
	sent = requests_to_hardcover(fx);
	g_assert_true(axis_books_follows_refresh(fx->books, NULL, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.refreshed, ==, 1);
	g_assert_cmpuint(report.waiting, ==, 1);
	g_assert_cmpuint(report.failed, ==, 0);
	g_assert_cmpuint(requests_to_hardcover(fx), ==, sent + 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow WHERE kind = 'author' AND next_refresh_at <= now()"
		" AND failures = 0 AND last_error IS NULL"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow WHERE kind = 'series' AND next_refresh_at > now()"),
		==, 1);
	/* Still a person's search. */
	g_assert_true(axis_meta_search(fx->meta, AXIS_META_HARDCOVER_NAME, AXIS_META_KIND_BOOK, "asked again", 0, WAIT,
		&answer, &error));
	g_assert_false(answer.saved);
	axis_meta_search_answer_clear(&answer);
	(void)data;
}

static void
set_author_pages(
	Fixture  *fx,
	guint     pages,
	gboolean  repeat
){
	g_mutex_lock(&fx->hc->lock);
	fx->hc->author_pages = pages;
	fx->hc->author_repeat = repeat;
	g_mutex_unlock(&fx->hc->lock);
}

/*
 * An author's list is read whole only when a page that is not full ends
 * it: a list of exactly one full page asks once more and is whole; a list
 * still full at the tenth page, or a page that brings no work not read
 * already, is cut, and is said so (complete %FALSE), so that the module
 * marks no work gone by it.
 */
static void
test_author_list_cut(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gboolean complete = TRUE;
	guint sent;

	sign_in(fx);
	/* One full page, then an empty one: whole. */
	set_author_pages(fx, 1, FALSE);
	sent = requests_to_hardcover(fx);
	{
		g_autoptr(GArray) works = NULL;

		g_assert_true(axis_meta_fetch_author_works(fx->meta, AXIS_META_HARDCOVER_NAME, "8100002", 0, NULL, &works,
			&complete, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(works->len, ==, 100);
		g_assert_true(complete);
		g_assert_cmpuint(requests_to_hardcover(fx), ==, sent + 2);
	}
	/* Still full at the tenth page: cut, not whole. */
	set_author_pages(fx, 12, FALSE);
	sent = requests_to_hardcover(fx);
	{
		g_autoptr(GArray) works = NULL;

		g_assert_true(axis_meta_fetch_author_works(fx->meta, AXIS_META_HARDCOVER_NAME, "8100002", 0, NULL, &works,
			&complete, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(works->len, ==, 1000);
		g_assert_false(complete);
		g_assert_cmpuint(requests_to_hardcover(fx), ==, sent + 10);
	}
	/* The same full page again: Axis stops at once, not whole. */
	set_author_pages(fx, 5, TRUE);
	sent = requests_to_hardcover(fx);
	{
		g_autoptr(GArray) works = NULL;

		g_assert_true(axis_meta_fetch_author_works(fx->meta, AXIS_META_HARDCOVER_NAME, "8100002", 0, NULL, &works,
			&complete, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(works->len, ==, 100);
		g_assert_false(complete);
		g_assert_cmpuint(requests_to_hardcover(fx), ==, sent + 2);
	}
	(void)data;
}

/*
 * A follow that needs more of the day's share than is left waits for the
 * next UTC day instead of staying first in line: the follows behind it are
 * read before it when there is share again.
 */
static void
test_refresh_share_waits(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisBooksFollowsReport report;
	AxisBooksFollowSpec spec;
	gint64 series = 0;
	gint64 follow = 0;
	guint added = 0;

	sign_in(fx);
	set_author_pages(fx, 1, FALSE);
	{
		g_autoptr(GArray) works = NULL;

		g_assert_true(axis_meta_fetch_author_works(fx->meta, AXIS_META_HARDCOVER_NAME, "8100002", 0, NULL, &works,
			NULL, &error));
		g_assert_no_error(error);
	}
	g_assert_true(axis_meta_fetch_series_works(fx->meta, AXIS_META_HARDCOVER_NAME, "7100001", 0, NULL, &series,
		NULL, &error));
	g_assert_no_error(error);
	memset(&spec, 0, sizeof(spec));
	spec.kind = AXIS_BOOKS_FOLLOW_AUTHOR;
	spec.target_id = query_int(fx, "SELECT author_id FROM meta_book_author_key WHERE value = '8100002'");
	g_assert_true(axis_books_follow_start(fx->books, &spec, "root", &follow, &added, &error));
	g_assert_no_error(error);
	spec.kind = AXIS_BOOKS_FOLLOW_SERIES;
	spec.target_id = series;
	spec.main_only = TRUE;
	g_assert_true(axis_books_follow_start(fx->books, &spec, "root", &follow, &added, &error));
	g_assert_no_error(error);

	/* A share of three; the author, first in line, now lists five full
	 * pages: it asks three, and waits for the next UTC day. */
	g_assert_true(axis_settings_set(fx->settings, "books.provider_budget", "3", &error));
	g_assert_no_error(error);
	set_author_pages(fx, 5, FALSE);
	axis_test_db_exec(fx->t->db, "UPDATE book_follow SET next_refresh_at = now() - CASE kind WHEN 'author' THEN"
		" interval '2 minutes' ELSE interval '1 minute' END");
	g_assert_true(axis_books_follows_refresh(fx->books, NULL, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.refreshed, ==, 0);
	g_assert_cmpuint(report.waiting, ==, 2);
	g_assert_cmpuint(report.failed, ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow WHERE kind = 'author' AND next_refresh_at ="
		" (date_trunc('day', now() AT TIME ZONE 'UTC') + interval '1 day') AT TIME ZONE 'UTC' AND failures = 0"),
		==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow WHERE kind = 'series' AND next_refresh_at <="
		" now()"), ==, 1);

	/* With share again, the series behind it is read; the author waits. */
	g_assert_true(axis_settings_set(fx->settings, "books.provider_budget", "10", &error));
	g_assert_no_error(error);
	g_assert_true(axis_books_follows_refresh(fx->books, NULL, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.refreshed, ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM book_follow WHERE kind = 'series' AND next_refresh_at >"
		" now()"), ==, 1);
	(void)data;
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/meta/hardcover/parse/work", test_parse_work);
	g_test_add_func("/meta/hardcover/parse/search", test_parse_search);
	g_test_add_func("/meta/hardcover/parse/refusals", test_parse_refusals);
	g_test_add_func("/meta/hardcover/parse/left-out", test_parse_left_out);
	g_test_add_func("/meta/hardcover/parse/graphql-errors", test_parse_graphql_errors);
	g_test_add_func("/meta/hardcover/parse/graphql-secrets", test_graphql_secrets);
	g_test_add_func("/meta/hardcover/parse/image", test_parse_image);
	g_test_add_func("/meta/hardcover/words", test_words);
	g_test_add_func("/meta/hardcover/merge", test_merge);
	g_test_add_func("/meta/hardcover/parse/oauth", test_parse_oauth);
	g_test_add_func("/meta/hardcover/info", test_info);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/work-with-series", Fixture, NULL, test_work_with_series);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/other-shape", Fixture, NULL, test_other_shape);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/question-old", Fixture, NULL, test_question_old);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/book-left-out", Fixture, NULL, test_book_left_out);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/partly-no-fit", Fixture, NULL, test_partly_no_fit);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/edition-note-works", Fixture, NULL, test_edition_note_works);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/match-twins", Fixture, NULL, test_match_twins);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/match-otherwise", Fixture, NULL, test_match_otherwise);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/match-name", Fixture, NULL, test_match_name);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/match-folder", Fixture, NULL, test_match_folder);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/match-number", Fixture, NULL, test_match_number);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/match-guide", Fixture, NULL, test_match_guide);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/match-pair", Fixture, NULL, test_match_pair);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/match-slip", Fixture, NULL, test_match_slip);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/match-unanswered", Fixture, NULL, test_match_unanswered);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/signin-in-errors", Fixture, NULL, test_signin_in_errors);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/token-given-back/schema", Fixture, "validation-failed", test_token_given_back);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/token-given-back/other", Fixture, "unexpected", test_token_given_back);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/signed-in", Fixture, NULL, test_signed_in);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/refused", Fixture, NULL, test_refused);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/rotation", Fixture, NULL, test_rotation);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/author-pages", Fixture, NULL, test_author_pages);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/budget", Fixture, NULL, test_budget);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/share-at-once", Fixture, NULL, test_share_at_once);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/signin-ends", Fixture, NULL, test_signin_ends);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/refresh-share-spent", Fixture, NULL, test_refresh_share_spent);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/author-list-cut", Fixture, NULL, test_author_list_cut);
	AXIS_TEST_ADD_DB_CASE("/meta/hardcover/refresh-share-waits", Fixture, NULL, test_refresh_share_waits);
	return g_test_run();
}
