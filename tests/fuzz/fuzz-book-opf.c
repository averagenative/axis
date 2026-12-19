/*
 * fuzz-book-opf.c - libFuzzer target for the reader of a Calibre book
 * folder's metadata.opf
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 3, design.md section 7.)  The input is the
 * document, as bytes, read by axis_book_file_read_opf().  Whatever it is (an
 * entity, an external document type, a huge attribute, deep nesting, a
 * wrong or lying encoding, more than 1 MiB), the reader must not crash,
 * read outside it, expand anything or take long, and:
 *
 *  - its state is one of the four, with a problem exactly when it is not
 *    read, and nothing of it kept then (no identifier either);
 *  - every text it reports is valid UTF-8 without a control character, of
 *    at most AXIS_BOOK_FILE_MAX_TEXT bytes, with no space at either end;
 *  - each ISBN is an ISBN-13 that the ISBN reader reads as itself;
 *  - its other identifiers are pairs, at most
 *    AXIS_BOOK_FILE_MAX_IDENTIFIERS, a scheme of lower-case letters, digits,
 *    '-' and '_' of 1 to 16 bytes, one of each scheme, and a value of
 *    letters and digits of 1 to 24 bytes;
 *  - what is kept of it (axis_book_file_stored()) fits book_file's checks;
 *  - its problem is fixed text, no byte of the document in it;
 *  - reading the same bytes twice gives the same reading.
 *
 * Seeds (tests/fuzz/corpus/fuzz-book-opf): made-up documents as Calibre
 * writes them (OPF 2 with opf:scheme, OPF 3 with refines), and hostile ones;
 * each name begins with what the reader must make of it ("ok-",
 * "unreadable-"), which test-identify-books checks.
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

#define FAIL(why) do { fprintf(stderr, "fuzz-book-opf: %s\n", why); abort(); } while (0)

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
check_isbn(const gchar *isbn)
{
	g_autofree gchar *again = NULL;

	if (isbn == NULL)
		return;
	if (strlen(isbn) != 13 || !axis_book_file_isbn13_valid(isbn))
		FAIL("an ISBN that is not an ISBN-13");
	again = axis_book_file_isbn(isbn);
	if (g_strcmp0(again, isbn) != 0)
		FAIL("an ISBN the ISBN reader does not read as itself");
}

static void
check_identifiers(const GPtrArray *identifiers)
{
	guint i;
	guint k;

	if (identifiers->len % 2 != 0 || identifiers->len > AXIS_BOOK_FILE_MAX_IDENTIFIERS * 2)
		FAIL("identifiers that are not pairs, or too many");
	for (i = 0; i < identifiers->len; i += 2) {
		const gchar *scheme = g_ptr_array_index(identifiers, i);
		const gchar *value = g_ptr_array_index(identifiers, i + 1);
		const gchar *p;

		if (strlen(scheme) == 0 || strlen(scheme) > 16 || strlen(value) == 0 || strlen(value) > 24)
			FAIL("an identifier of a wrong length");
		for (p = scheme; *p != '\0'; p++) {
			if (!(g_ascii_islower(*p) || g_ascii_isdigit(*p) || *p == '-' || *p == '_'))
				FAIL("a scheme of another character");
		}
		for (p = value; *p != '\0'; p++) {
			if (!g_ascii_isalnum(*p))
				FAIL("an identifier of another character");
		}
		for (k = 0; k < i; k += 2) {
			if (strcmp(g_ptr_array_index(identifiers, k), scheme) == 0)
				FAIL("a scheme twice");
		}
	}
}

static void
check(
	const AxisBookFile *file,
	const GPtrArray    *identifiers
){
	AxisBookFileStored stored;
	g_autofree gchar *said = NULL;
	guint i;

	if (file->state > AXIS_BOOK_FILE_UNREADABLE || (file->state == AXIS_BOOK_FILE_OK) != (file->problem == NULL))
		FAIL("a state without its problem, or a problem without a state");
	if (file->state != AXIS_BOOK_FILE_OK && (file->title != NULL || file->language != NULL || file->authors->len > 0 ||
	        file->isbns->len > 0 || identifiers->len > 0))
		FAIL("something kept of a document that was not read");
	check_text(file->title);
	check_text(file->language);
	if (file->authors->len > AXIS_BOOK_FILE_MAX_AUTHORS || file->isbns->len > AXIS_BOOK_FILE_MAX_ISBNS)
		FAIL("too many authors or ISBNs");
	for (i = 0; i < file->authors->len; i++)
		check_text(g_ptr_array_index(file->authors, i));
	for (i = 0; i < file->isbns->len; i++)
		check_isbn(g_ptr_array_index(file->isbns, i));
	check_identifiers(identifiers);
	said = axis_book_file_describe(file);
	if (!g_utf8_validate(said, -1, NULL))
		FAIL("a description that is not UTF-8");
	axis_book_file_stored(file, &stored);
	check_text(stored.title);
	check_text(stored.authors);
	check_text(stored.language);
	check_isbn(stored.isbn);
	if ((stored.title != NULL && g_utf8_strlen(stored.title, -1) > AXIS_BOOK_FILE_STORED_TITLE) ||
	    (stored.authors != NULL && g_utf8_strlen(stored.authors, -1) > AXIS_BOOK_FILE_STORED_AUTHORS) ||
	    (stored.language != NULL && g_utf8_strlen(stored.language, -1) > AXIS_BOOK_FILE_STORED_LANGUAGE))
		FAIL("a text kept that is longer than its column takes");
	axis_book_file_stored_clear(&stored);
}

static gboolean
same(
	const AxisBookFile *a,
	const gchar        *problem,
	const GPtrArray    *ai,
	const AxisBookFile *b,
	const GPtrArray    *bi
){
	guint i;

	if (a->state != b->state || g_strcmp0(problem, b->problem) != 0 || g_strcmp0(a->title, b->title) != 0 ||
	    g_strcmp0(a->language, b->language) != 0 || a->authors->len != b->authors->len ||
	    a->isbns->len != b->isbns->len || ai->len != bi->len)
		return FALSE;
	for (i = 0; i < a->authors->len; i++)
		if (strcmp(g_ptr_array_index(a->authors, i), g_ptr_array_index(b->authors, i)) != 0)
			return FALSE;
	for (i = 0; i < a->isbns->len; i++)
		if (strcmp(g_ptr_array_index(a->isbns, i), g_ptr_array_index(b->isbns, i)) != 0)
			return FALSE;
	for (i = 0; i < ai->len; i++)
		if (strcmp(g_ptr_array_index(ai, i), g_ptr_array_index(bi, i)) != 0)
			return FALSE;
	return TRUE;
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	g_autoptr(GPtrArray) identifiers = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) again_ids = g_ptr_array_new_with_free_func(g_free);
	gint64 start = g_get_monotonic_time();
	g_autoptr(AxisBookFile) file = axis_book_file_read_opf(data, size, identifiers);
	g_autoptr(AxisBookFile) again = NULL;
	g_autofree gchar *problem = NULL;

	if (g_get_monotonic_time() - start > BOUND_US)
		FAIL("a read that took too long");
	check(file, identifiers);
	problem = g_strdup(file->problem);
	if (problem != NULL) {
		const gchar *c;

		for (c = problem; *c != '\0'; c++) {
			if ((guchar)*c < 0x20 || (guchar)*c > 0x7e)
				FAIL("a problem text holds a byte of the document or a control character");
		}
	}
	again = axis_book_file_read_opf(data, size, again_ids);
	if (!same(file, problem, identifiers, again, again_ids))
		FAIL("two readings of the same bytes differ");
	return 0;
}
