/*
 * fuzz-release-book.c - libFuzzer target for the reader of a book's release
 * name
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input is the name, as bytes.  Whatever they are, the reader must not
 * crash, read past them or take long, and:
 *
 *  - it returns within a fixed time (the name is capped, and each step is
 *    linear in it);
 *  - bytes that are not valid UTF-8, contain a NUL or a control character,
 *    or are longer than the limit are refused, and nothing else is reported;
 *  - every text it reports (author, title, series, the words not understood)
 *    is valid UTF-8 without a control character, no longer than the input,
 *    with no space at either end and no two spaces together;
 *  - a format is reported only when its word is in the input, and the first
 *    format is among the formats; a year is in range, a series number is 0
 *    to 999 or -1, a language is two lower-case letters;
 *  - reading the same bytes twice gives the same reading.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "release/axis-release.h"
#include "release/axis-release-book.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define BOUND_US (250 * 1000)

#define FAIL(why) do { fprintf(stderr, "fuzz-release-book: %s\n", why); abort(); } while (0)

static void
check_text(
	const gchar *text,
	size_t       size
){
	const gchar *p;
	size_t length;

	if (text == NULL)
		return;
	length = strlen(text);
	if (length == 0 || length > size || !g_utf8_validate(text, -1, NULL))
		FAIL("a text that is empty, longer than the input or not UTF-8");
	if (text[0] == ' ' || text[length - 1] == ' ' || strstr(text, "  ") != NULL)
		FAIL("a text with stray spaces");
	for (p = text; *p != '\0'; p = g_utf8_next_char(p)) {
		if (g_unichar_iscntrl(g_utf8_get_char(p)))
			FAIL("a text with a control character");
	}
}

/* Whether @word occurs in @data, in any case. */
static gboolean
stated(
	const uint8_t *data,
	size_t         size,
	const gchar   *word
){
	size_t length = strlen(word);
	size_t i;

	for (i = 0; length > 0 && i + length <= size; i++) {
		if (g_ascii_strncasecmp((const gchar *)data + i, word, length) == 0)
			return TRUE;
	}
	return FALSE;
}

static gboolean
same(
	const AxisReleaseBook *a,
	const AxisReleaseBook *b
){
	guint i;

	if (g_strcmp0(a->refused, b->refused) != 0 || g_strcmp0(a->author, b->author) != 0 ||
	    g_strcmp0(a->title, b->title) != 0 || g_strcmp0(a->series, b->series) != 0 ||
	    a->series_number != b->series_number || a->year != b->year || a->formats != b->formats ||
	    a->format != b->format || g_strcmp0(a->language, b->language) != 0 || a->retail != b->retail ||
	    a->pack != b->pack || a->summary != b->summary || a->study_guide != b->study_guide || a->audio != b->audio ||
	    a->either_order != b->either_order || a->unknown->len != b->unknown->len)
		return FALSE;
	for (i = 0; i < a->unknown->len; i++) {
		if (g_strcmp0(g_ptr_array_index(a->unknown, i), g_ptr_array_index(b->unknown, i)) != 0)
			return FALSE;
	}
	return TRUE;
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	gchar *name = g_strndup((const gchar *)data, size);
	gboolean readable;
	gint64 start;
	AxisReleaseBook *book;
	AxisReleaseBook *again;
	gint64 took;
	const gchar *p;
	guint k;

	/* A NUL ends the name: what comes before it is read. */
	size = strlen(name);
	readable = size > 0 && size <= AXIS_RELEASE_NAME_MAX && g_utf8_validate(name, (gssize)size, NULL);
	start = g_get_monotonic_time();
	book = axis_release_book_parse(name);
	took = g_get_monotonic_time() - start;
	if (took > BOUND_US)
		FAIL("reading took too long");
	for (p = name; readable && *p != '\0'; p = g_utf8_next_char(p)) {
		if (g_unichar_iscntrl(g_utf8_get_char(p)))
			readable = FALSE;
	}
	if (!readable) {
		if (book->refused == NULL)
			FAIL("input that is not a name was read");
		if (book->author != NULL || book->title != NULL || book->series != NULL || book->year != 0 ||
		    book->formats != 0 || book->format != AXIS_BOOK_FORMAT_NONE || book->language != NULL ||
		    book->retail || book->pack || book->summary || book->study_guide || book->audio ||
		    book->unknown->len != 0)
			FAIL("refused input reported a field");
	} else {
		if (book->refused != NULL)
			FAIL("a name was refused");
		check_text(book->author, size);
		check_text(book->title, size);
		check_text(book->series, size);
		for (k = 0; k < book->unknown->len; k++)
			check_text(g_ptr_array_index(book->unknown, k), size);
		for (k = 1; k < AXIS_BOOK_N_FORMATS; k++) {
			if ((book->formats & AXIS_BOOK_FORMAT_BIT(k)) != 0 && !stated(data, size, axis_book_format_name(k)))
				FAIL("a format that is not stated");
		}
		if (book->formats & ~((1u << AXIS_BOOK_N_FORMATS) - 2u))
			FAIL("a format out of range");
		if ((book->format == AXIS_BOOK_FORMAT_NONE) != (book->formats == 0) ||
		    (book->format != AXIS_BOOK_FORMAT_NONE && (book->formats & AXIS_BOOK_FORMAT_BIT(book->format)) == 0))
			FAIL("the first format is not among the formats");
		if (book->year != 0 && (book->year < 1450 || book->year > 2100))
			FAIL("a year out of range");
		if (book->series_number < -1 || book->series_number > 999)
			FAIL("a series number out of range");
		if (book->language != NULL && (strlen(book->language) != 2 || !g_ascii_islower(book->language[0]) ||
		    !g_ascii_islower(book->language[1])))
			FAIL("a language that is not a code");
		if (book->pack && book->pack_words == NULL)
			FAIL("a pack without its words");
	}
	{
		gchar *said = axis_release_book_describe(book);

		if (said == NULL || !g_utf8_validate(said, -1, NULL))
			FAIL("the description is not text");
		g_free(said);
	}
	again = axis_release_book_parse(name);
	if (!same(book, again))
		FAIL("two readings of the same name differ");
	axis_release_book_free(again);
	/* As the search reads it, which knows the author looked for: a name that
	 * is one, and what comes before its first hyphen. */
	{
		const gchar *hyphen = strchr(name, '-');
		g_autofree gchar *first = hyphen != NULL ? g_strndup(name, (gsize)(hyphen - name)) : g_strdup("Ann Example");
		const gchar *authors[] = { "Ann Example", first };

		for (k = 0; k < G_N_ELEMENTS(authors); k++) {
			AxisReleaseBook *one;

			start = g_get_monotonic_time();
			one = axis_release_book_parse_for(name, authors[k]);
			if (g_get_monotonic_time() - start > BOUND_US)
				FAIL("reading for an author took too long");
			if ((one->refused != NULL) != (book->refused != NULL))
				FAIL("a name is refused for one author and not for another");
			/* (Spaces may be put about three hyphens.) */
			check_text(one->author, size + 6);
			check_text(one->title, size + 6);
			check_text(one->series, size + 6);
			axis_release_book_free(one);
		}
	}
	axis_release_book_free(book);
	g_free(name);
	return 0;
}
