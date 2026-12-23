/*
 * fuzz-book-epub.c - libFuzzer target for the reader of a downloaded EPUB
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input is the file, as bytes, read as an EPUB and as a KEPUB.
 * Whatever they are, the reader must not crash, read outside them, inflate
 * past its bounds or take long, and:
 *
 *  - its state is one of the four, with a problem exactly when it is not
 *    read, and nothing of the file kept then;
 *  - every text it reports is valid UTF-8 without a control character, of
 *    at most AXIS_BOOK_FILE_MAX_TEXT bytes, with no space at either end;
 *  - at most AXIS_BOOK_FILE_MAX_AUTHORS authors and
 *    AXIS_BOOK_FILE_MAX_ISBNS ISBNs, each an ISBN-13 of thirteen ASCII
 *    digits beginning 978 or 979 that the ISBN reader reads as itself;
 *  - what is kept of it with a book's file (axis_book_file_stored()) fits
 *    book_file's checks: texts within their columns' lengths, an ISBN of
 *    thirteen ASCII digits, nothing of a file that was not read;
 *  - reading the same bytes twice gives the same reading;
 *  - what a page tells of the file besides (axis_book_file_inside(): its
 *    length and the first entries of its contents) is within its bounds.
 *
 * Seeds (tests/fuzz/corpus/fuzz-book-epub): EPUBs that are read, locked
 * (rights.xml, license.lcpl, an encryption of the content), a ZIP bomb (an
 * entry that inflates to 4 MiB, and the same with its directory stating a
 * small size), a package document that declares an entity, an entry named
 * "../../outside.txt", an ISBN with an X inside thirteen characters
 * (ok-isbn-x: read, with no ISBN), one with a navigation document and
 * thirty pages, one with an NCX, and files that are no EPUB.
 * test-book-file reads each of them and checks the state its name begins
 * with.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "import/axis-book-file.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define BOUND_US (2 * G_USEC_PER_SEC)

#define FAIL(why) do { fprintf(stderr, "fuzz-book-epub: %s\n", why); abort(); } while (0)

static void
check_text(const gchar *text)
{
	const gchar *p;
	size_t length;

	if (text == NULL)
		return;
	length = strlen(text);
	if (length == 0 || length > AXIS_BOOK_FILE_MAX_TEXT || !g_utf8_validate(text, -1, NULL))
		FAIL("a text that is empty, too long or not UTF-8");
	if (text[0] == ' ' || text[length - 1] == ' ')
		FAIL("a text with stray spaces");
	for (p = text; *p != '\0'; p = g_utf8_next_char(p)) {
		if (g_unichar_iscntrl(g_utf8_get_char(p)))
			FAIL("a text with a control character");
	}
}

/* An ISBN as the reader gives it and a book file keeps it: thirteen ASCII
 * digits beginning 978 or 979, which the ISBN reader reads as itself. */
static void
check_isbn(const gchar *isbn)
{
	g_autofree gchar *again = NULL;
	guint i;

	if (isbn == NULL)
		return;
	if (strlen(isbn) != 13 || (strncmp(isbn, "978", 3) != 0 && strncmp(isbn, "979", 3) != 0))
		FAIL("an ISBN that is not an ISBN-13");
	for (i = 0; i < 13; i++) {
		if (isbn[i] < '0' || isbn[i] > '9')
			FAIL("an ISBN-13 that is not thirteen ASCII digits");
	}
	again = axis_book_file_isbn(isbn);
	if (g_strcmp0(again, isbn) != 0 || !axis_book_file_isbn13_valid(isbn))
		FAIL("an ISBN the ISBN reader does not read as itself");
}

static void
check_kept(
	const gchar *text,
	glong        max
){
	check_text(text);
	if (text != NULL && g_utf8_strlen(text, -1) > max)
		FAIL("a text kept with a book's file that is longer than its column takes");
}

/* What is kept of it with a book's file fits book_file's checks. */
static void
check_stored(const AxisBookFile *file)
{
	AxisBookFileStored stored;

	axis_book_file_stored(file, &stored);
	check_kept(stored.title, AXIS_BOOK_FILE_STORED_TITLE);
	check_kept(stored.authors, AXIS_BOOK_FILE_STORED_AUTHORS);
	check_kept(stored.language, AXIS_BOOK_FILE_STORED_LANGUAGE);
	check_isbn(stored.isbn);
	if (file->state != AXIS_BOOK_FILE_OK && (stored.title != NULL || stored.authors != NULL || stored.language != NULL ||
	        stored.isbn != NULL))
		FAIL("something kept of a file that was not read");
	axis_book_file_stored_clear(&stored);
}

static void
check(const AxisBookFile *file)
{
	g_autofree gchar *said = NULL;
	guint i;

	if (file->state > AXIS_BOOK_FILE_UNREADABLE || (file->state == AXIS_BOOK_FILE_OK) != (file->problem == NULL))
		FAIL("a state without its problem, or a problem without a state");
	if (file->state != AXIS_BOOK_FILE_OK && (file->title != NULL || file->language != NULL || file->authors->len > 0 ||
	        file->isbns->len > 0))
		FAIL("something kept of a file that was not read");
	check_text(file->title);
	check_text(file->language);
	if (file->authors->len > AXIS_BOOK_FILE_MAX_AUTHORS || file->isbns->len > AXIS_BOOK_FILE_MAX_ISBNS)
		FAIL("too many authors or ISBNs");
	for (i = 0; i < file->authors->len; i++)
		check_text(g_ptr_array_index(file->authors, i));
	for (i = 0; i < file->isbns->len; i++)
		check_isbn(g_ptr_array_index(file->isbns, i));
	said = axis_book_file_describe(file);
	if (!g_utf8_validate(said, -1, NULL))
		FAIL("a description that is not UTF-8");
	check_stored(file);
}

/* @problem is the first reading's problem, copied before the second reading
 * (the text of a problem may live in a buffer that the next reading on the
 * thread overwrites). */
static gboolean
same(
	const AxisBookFile *a,
	const gchar        *problem,
	const AxisBookFile *b
){
	guint i;

	if (a->state != b->state || g_strcmp0(problem, b->problem) != 0 || g_strcmp0(a->title, b->title) != 0 ||
	    g_strcmp0(a->language, b->language) != 0 || a->authors->len != b->authors->len || a->isbns->len != b->isbns->len)
		return FALSE;
	for (i = 0; i < a->authors->len; i++)
		if (strcmp(g_ptr_array_index(a->authors, i), g_ptr_array_index(b->authors, i)) != 0)
			return FALSE;
	for (i = 0; i < a->isbns->len; i++)
		if (strcmp(g_ptr_array_index(a->isbns, i), g_ptr_array_index(b->isbns, i)) != 0)
			return FALSE;
	return TRUE;
}

/* What a page tells of it besides: a length within its bounds, to two figures;
 * at most AXIS_BOOK_FILE_MAX_CONTENTS entries, each a text as the title is,
 * of at most AXIS_BOOK_FILE_MAX_ENTRY characters; the same twice; and nothing
 * of a file that is locked or of another format. */
static void
check_inside(
	AxisBookFormat       format,
	const AxisBookFile  *file,
	const uint8_t       *data,
	size_t               size
){
	g_autoptr(AxisBookFileInside) inside = axis_book_file_inside_bytes(format, data, size);
	g_autoptr(AxisBookFileInside) again = axis_book_file_inside_bytes(format, data, size);
	guint unit = 1;
	guint i;

	if (inside->pages != 0 && (inside->pages < AXIS_BOOK_FILE_MIN_PAGES || inside->pages > AXIS_BOOK_FILE_MAX_PAGES))
		FAIL("a length out of its bounds");
	while (inside->pages / unit >= 100)
		unit *= 10;
	if (inside->pages % unit != 0)
		FAIL("a length of more than two figures");
	if (inside->contents->len > AXIS_BOOK_FILE_MAX_CONTENTS)
		FAIL("too many entries of the contents");
	if (inside->pages != again->pages || inside->contents->len != again->contents->len)
		FAIL("two looks inside the same bytes differ");
	for (i = 0; i < inside->contents->len; i++) {
		const gchar *entry = g_ptr_array_index(inside->contents, i);

		if (entry == NULL || g_utf8_strlen(entry, -1) > AXIS_BOOK_FILE_MAX_ENTRY)
			FAIL("an entry of the contents that is none or too long");
		check_text(entry);
		if (strcmp(entry, g_ptr_array_index(again->contents, i)) != 0)
			FAIL("two looks inside the same bytes differ");
	}
	if (file->state != AXIS_BOOK_FILE_OK && file->state != AXIS_BOOK_FILE_UNREADABLE &&
	    (inside->pages != 0 || inside->contents->len != 0))
		FAIL("something told of a file that is locked or no EPUB");
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	gint64 start = g_get_monotonic_time();
	g_autoptr(AxisBookFile) file = axis_book_file_read_bytes(AXIS_BOOK_FORMAT_EPUB, data, size);
	g_autoptr(AxisBookFile) again = NULL;
	g_autoptr(AxisBookFile) kepub = NULL;
	g_autofree gchar *problem = NULL;

	if (g_get_monotonic_time() - start > BOUND_US)
		FAIL("a read that took too long");
	check(file);
	problem = g_strdup(file->problem);
	if (problem != NULL) {
		const gchar *c;

		for (c = problem; *c != '\0'; c++) {
			if ((guchar)*c < 0x20 || (guchar)*c > 0x7e)
				FAIL("a problem text holds a byte of the file or a control character");
		}
	}
	again = axis_book_file_read_bytes(AXIS_BOOK_FORMAT_EPUB, data, size);
	if (!same(file, problem, again))
		FAIL("two readings of the same bytes differ");
	kepub = axis_book_file_read_bytes(AXIS_BOOK_FORMAT_KEPUB, data, size);
	if (!same(file, problem, kepub))
		FAIL("a KEPUB is not read as an EPUB");
	check_inside(AXIS_BOOK_FORMAT_EPUB, file, data, size);
	return 0;
}
