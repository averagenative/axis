/*
 * fuzz-meta-openlibrary.c - libFuzzer target for the Open Library provider's
 * reading of Open Library's answers (meta/axis-meta-openlibrary-parse.h), its
 * dates, and the ISBN rules of a book's part (meta/axis-meta-book.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The first byte chooses what is read ('0' a search, '1' a work and then a
 * search by its key, '2' a work's editions, '3' an edition, '4' text for the
 * dates and ISBNs); the rest is the input.  Whatever it is, the parser
 * returns without crashing or allocating without bound, and what it returns
 * passes the checks the store applies before anything is kept:
 * axis_meta_title_check() for every work, axis_meta_book_check() for the
 * editions.  A failure is always an %AXIS_META_ERROR_UNREADABLE and returns
 * nothing.  A cover is "/b/id/" and digits or nothing; an ISBN read is a
 * valid ISBN-13; a date read is a date at its precision's first day.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "meta/axis-meta-openlibrary-parse.h"
#include "meta/axis-meta-provider.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void
check_failure(GError *error)
{
	if (error == NULL || error->domain != AXIS_META_ERROR || error->code != AXIS_META_ERROR_UNREADABLE)
		abort();
	g_error_free(error);
}

static void
check_title(
	const AxisMetaTitle *title,
	gboolean             detail
){
	if (title == NULL || title->kind != AXIS_META_KIND_BOOK || title->detail != detail || title->book == NULL ||
	    !axis_meta_title_check(title, AXIS_META_OPENLIBRARY_NAME, NULL))
		abort();
	if (title->poster_ref != NULL && !axis_meta_openlibrary_cover_ref_valid(title->poster_ref))
		abort();
	if (!axis_meta_openlibrary_key_valid(title->provider_id, 'W'))
		abort();
}

static void
check_search(
	const gchar *text,
	gsize        length
){
	GPtrArray *titles = NULL;
	GError *error = NULL;
	gint64 found = -2;
	guint i;

	if (!axis_meta_openlibrary_parse_search(text, length, &titles, &found, &error)) {
		if (titles != NULL)
			abort();
		check_failure(error);
		return;
	}
	if (error != NULL || titles == NULL || titles->len > AXIS_META_OPENLIBRARY_RESULTS || found < -1 ||
	    found > 1000000000)
		abort();
	for (i = 0; i < titles->len; i++)
		check_title(g_ptr_array_index(titles, i), FALSE);
	g_ptr_array_unref(titles);
}

static void
check_work(
	const gchar *text,
	gsize        length
){
	AxisMetaTitle *title = NULL;
	GError *error = NULL;

	if (!axis_meta_openlibrary_parse_work(text, length, "OL9000001W", &title, &error)) {
		if (title != NULL)
			abort();
		check_failure(error);
		return;
	}
	check_title(title, TRUE);
	/* The same text, read as the search by its key, adds people or fails
	 * leaving a work that still passes. */
	if (!axis_meta_openlibrary_parse_people(text, length, "OL9000001W", title, &error))
		check_failure(error);
	else if (error != NULL)
		abort();
	check_title(title, TRUE);
	axis_meta_title_free(title);
}

static void
check_editions(
	const gchar *text,
	gsize        length
){
	GPtrArray *editions = NULL;
	GError *error = NULL;
	AxisMetaBook *book;

	if (!axis_meta_openlibrary_parse_editions(text, length, &editions, &error)) {
		if (editions != NULL)
			abort();
		check_failure(error);
		return;
	}
	if (editions == NULL || editions->len > AXIS_META_OPENLIBRARY_EDITIONS)
		abort();
	book = axis_meta_book_new();
	book->editions = editions;
	if (!axis_meta_book_check(book, AXIS_META_OPENLIBRARY_NAME, NULL))
		abort();
	axis_meta_book_free(book);
}

static void
check_edition(
	const gchar *text,
	gsize        length
){
	AxisMetaBookEdition *edition = NULL;
	gchar *work = NULL;
	GError *error = NULL;
	AxisMetaBook *book;

	if (!axis_meta_openlibrary_parse_edition(text, length, &edition, &work, &error)) {
		if (edition != NULL || work != NULL)
			abort();
		check_failure(error);
		return;
	}
	if (!axis_meta_openlibrary_key_valid(work, 'W') || edition->key == NULL)
		abort();
	book = axis_meta_book_new();
	book->editions = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_book_edition_free);
	g_ptr_array_add(book->editions, edition);
	if (!axis_meta_book_check(book, AXIS_META_OPENLIBRARY_NAME, NULL))
		abort();
	axis_meta_book_free(book);
	g_free(work);
}

static void
check_text(
	const gchar *data,
	gsize        length
){
	gchar *text = g_strndup(data, length);
	gchar *date = NULL;
	gchar *isbn;
	AxisMetaDatePrecision precision = AXIS_META_DATE_UNKNOWN;

	if (axis_meta_openlibrary_date(text, &date, &precision)) {
		if (!axis_meta_date_valid(date) || precision == AXIS_META_DATE_UNKNOWN ||
		    (precision == AXIS_META_DATE_MONTH && strcmp(date + 8, "01") != 0) ||
		    (precision == AXIS_META_DATE_YEAR && strcmp(date + 5, "01-01") != 0))
			abort();
	} else if (date != NULL) {
		abort();
	}
	g_free(date);
	isbn = axis_meta_isbn13_of(text);
	if (isbn != NULL) {
		gchar *ten = axis_meta_isbn10_of(isbn);

		if (!axis_meta_isbn13_valid(isbn) || (ten != NULL && !axis_meta_isbn10_valid(ten)))
			abort();
		g_free(ten);
	}
	g_free(isbn);
	(void)axis_meta_openlibrary_format_of(text);
	g_free(text);
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const gchar *text;
	gsize length;

	if (size < 1 || size > 1 << 20)
		return 0;
	text = (const gchar *)data + 1;
	length = size - 1;
	switch (data[0]) {
	case '0':
		check_search(text, length);
		break;
	case '1':
		check_work(text, length);
		break;
	case '2':
		check_editions(text, length);
		break;
	case '3':
		check_edition(text, length);
		break;
	case '4':
		check_text(text, length);
		break;
	default:
		break;
	}
	return 0;
}
