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
 *    AXIS_BOOK_FILE_MAX_ISBNS ISBNs, each an ISBN-13 the ISBN reader reads
 *    as itself;
 *  - reading the same bytes twice gives the same reading.
 *
 * Seeds (tests/fuzz/corpus/fuzz-book-epub): EPUBs that are read, locked
 * (rights.xml, license.lcpl, an encryption of the content), a ZIP bomb (an
 * entry that inflates to 4 MiB, and the same with its directory stating a
 * small size), a package document that declares an entity, an entry named
 * "../../outside.txt", and files that are no EPUB.  test-book-file reads
 * each of them and checks the state its name begins with.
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
	for (i = 0; i < file->isbns->len; i++) {
		const gchar *isbn = g_ptr_array_index(file->isbns, i);
		g_autofree gchar *again = axis_book_file_isbn(isbn);

		if (strlen(isbn) != 13 || g_strcmp0(again, isbn) != 0)
			FAIL("an ISBN that is not an ISBN-13");
	}
	said = axis_book_file_describe(file);
	if (!g_utf8_validate(said, -1, NULL))
		FAIL("a description that is not UTF-8");
}

static gboolean
same(
	const AxisBookFile *a,
	const AxisBookFile *b
){
	guint i;

	if (a->state != b->state || g_strcmp0(a->problem, b->problem) != 0 || g_strcmp0(a->title, b->title) != 0 ||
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

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	gint64 start = g_get_monotonic_time();
	g_autoptr(AxisBookFile) file = axis_book_file_read_bytes(AXIS_BOOK_FORMAT_EPUB, data, size);
	g_autoptr(AxisBookFile) again = NULL;
	g_autoptr(AxisBookFile) kepub = NULL;

	if (g_get_monotonic_time() - start > BOUND_US)
		FAIL("a read that took too long");
	check(file);
	again = axis_book_file_read_bytes(AXIS_BOOK_FORMAT_EPUB, data, size);
	if (!same(file, again))
		FAIL("two readings of the same bytes differ");
	kepub = axis_book_file_read_bytes(AXIS_BOOK_FORMAT_KEPUB, data, size);
	if (!same(file, kepub))
		FAIL("a KEPUB is not read as an EPUB");
	return 0;
}
