/*
 * fuzz-book-convert.c - libFuzzer target for the MOBI converter's run
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * add-books-module, design.md section 6e, "Fuzzed and run under
 * sanitizers".  The input is a book's file, as bytes, converted as the
 * helper axis-book-convert converts it (axis_book_convert_bytes(), the
 * design's axis_book_convert_run()), writing into memory, with libmobi's
 * objects of the fuzz build linked in statically (LIBMOBI_FUZZ_CFLAGS).
 * Whatever the bytes, the run must not crash, read outside them or take
 * long; it ends with one of the converter's own codes for a book (0 or 10
 * to 13: there is no descriptor, so never 14); it gives a raw EPUB exactly
 * when it ends with 0; that EPUB is a ZIP whose first entry is "mimetype",
 * stored, with "application/epub+zip", and which the EPUB reader of the
 * import reads or refuses within its bounds; and the same bytes give the
 * same code and the same EPUB twice.  With its check of the encryption
 * fields off (the test hook), a file the helper calls locked must not give
 * an EPUB when libmobi calls it locked too.
 *
 * Seeds (tests/fuzz/corpus/fuzz-book-convert, written by
 * tests/tools/make-mobi-seeds.py, all made up): books of header versions 6
 * and KF8 and a hybrid, in UTF-8 and windows-1252, with images and
 * compression; locked forms (each encryption field, a hybrid locked in its
 * KF8 part alone); KFX and a print replica; the hostile forms of section
 * 6e; the seeds of the patches to mobi_cp1252_to_utf8(),
 * mobi_decode_font_resource() and mobi_decompress_lz77(); and two inputs
 * that this target found, kept as they were (locked-kf8-record-too-short: a
 * KF8 record 0 too short to hold its field, which the import read as locked
 * and the converter converted; patch-found-font-short-distance-zero: a font
 * with less data than it declares and a PalmDOC pair of distance 0, on
 * which libmobi put memory that it had not written into the EPUB, so that
 * two conversions of the same bytes differed).
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mobi.h>

#include "import/axis-book-epub.h"
#include "import/axis-book-file.h"
#include "import/axis-book-helpers.h"
#include "../../clients/book-convert/axis-book-convert-run.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/* libmobi under AddressSanitizer and UndefinedBehaviorSanitizer is several
 * times slower than the helper; the helper's own CPU limit is 60 s. */
#define BOUND_US (10 * G_USEC_PER_SEC)

#define FAIL(why) do { fprintf(stderr, "fuzz-book-convert: %s\n", why); abort(); } while (0)

static void
check_epub(const GByteArray *raw)
{
	AxisBookMemorySource src;
	g_autoptr(AxisBookEpub) epub = NULL;
	const gchar *problem = NULL;
	AxisBookFileState state;

	if (raw->len < 58 || memcmp(raw->data, "PK\003\004", 4) != 0)
		FAIL("an EPUB that is not a ZIP");
	/* The first entry: stored (method 0), its name "mimetype" at 30, its
	 * content after it. */
	if (raw->data[8] != 0 || raw->data[9] != 0 || raw->data[26] != 8 || raw->data[27] != 0 ||
	    raw->data[28] != 0 || raw->data[29] != 0 || memcmp(raw->data + 30, "mimetypeapplication/epub+zip", 28) != 0)
		FAIL("an EPUB whose first entry is not mimetype, stored, first");
	axis_book_source_init_memory(&src, raw->data, raw->len);
	state = axis_book_epub_open(&src.source, &epub, &problem);
	if (state == AXIS_BOOK_FILE_OK) {
		problem = NULL;
		state = axis_book_epub_read_structure(epub, &problem);
		if ((state == AXIS_BOOK_FILE_OK) != (problem == NULL))
			FAIL("a structure read without its problem, or a problem without a state");
	} else if (problem == NULL) {
		FAIL("an EPUB refused without a problem");
	}
	if (state == AXIS_BOOK_FILE_LOCKED)
		FAIL("an EPUB that the converter made and the reader calls locked");
}

/* The converter's own codes for a book: 0 and 10 to 13. */
static gboolean
own_code(gint code)
{
	return code == AXIS_BOOK_EXIT_DONE || (code >= AXIS_BOOK_EXIT_LOCKED && code <= AXIS_BOOK_EXIT_TOO_LARGE);
}

static gint
convert(
	const uint8_t  *data,
	size_t          size,
	gboolean        skip_header_check,
	GByteArray    **raw
){
	AxisBookConvertOptions options;

	memset(&options, 0, sizeof(options));
	options.skip_header_check = skip_header_check;
	return axis_book_convert_bytes(data, size, &options, raw, NULL);
}

/* The lock oracle: whether libmobi, loading the bytes on its own (no check of
 * the converter's), or the import's reader, calls the file locked.  A file
 * that either calls locked never gives an EPUB (the review of task 13.12,
 * S2: the two readings of EXTH 121 were such a disagreement). */
static gboolean
others_say_locked(const uint8_t *data, size_t size, const gchar **who)
{
	MOBIData *m;
	FILE *file;
	gboolean locked = FALSE;
	g_autoptr(AxisBookFile) imported = NULL;

	imported = axis_book_file_read_bytes(AXIS_BOOK_FORMAT_MOBI, data, size);
	if (imported != NULL && imported->state == AXIS_BOOK_FILE_LOCKED) {
		*who = "the import's reader";
		return TRUE;
	}
	if (size == 0)
		return FALSE;
	m = mobi_init();
	if (m == NULL)
		return FALSE;
	file = fmemopen((void *)data, size, "r");
	if (file != NULL) {
		if (mobi_load_file(m, file) == MOBI_SUCCESS || m->rh != NULL) {
			if (mobi_is_encrypted(m) || (m->next != NULL && mobi_is_encrypted(m->next))) {
				*who = "libmobi";
				locked = TRUE;
			}
		}
		(void)fclose(file);
	}
	mobi_free(m);
	return locked;
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	gint64 start = g_get_monotonic_time();
	GByteArray *raw = NULL;
	GByteArray *again = NULL;
	GByteArray *unchecked = NULL;
	gint code;
	gint code_again;
	gint code_unchecked;

	code = convert(data, size, FALSE, &raw);
	if (g_get_monotonic_time() - start > BOUND_US)
		FAIL("a conversion that took too long");
	if (!own_code(code))
		FAIL("an exit code that is not the converter's own for a book");
	if ((code == AXIS_BOOK_EXIT_DONE) != (raw != NULL))
		FAIL("an EPUB without exit 0, or exit 0 without an EPUB");
	if (raw != NULL)
		check_epub(raw);
	if (code == AXIS_BOOK_EXIT_DONE) {
		const gchar *who = NULL;

		if (others_say_locked(data, size, &who)) {
			fprintf(stderr, "fuzz-book-convert: %s calls the file locked, the converter made an EPUB\n", who);
			abort();
		}
	}

	code_again = convert(data, size, FALSE, &again);
	if (code_again != code || (raw != NULL && (again == NULL || again->len != raw->len ||
	                                           memcmp(again->data, raw->data, raw->len) != 0)))
		FAIL("two conversions of the same bytes differ");

	/* The helper's own check off: libmobi's own refusal of a locked file
	 * still writes nothing (the test hook of /book-convert/helper/
	 * libmobi-refuses-v1).  A file that the helper calls locked may give
	 * any code here; it must never give an EPUB with libmobi calling it
	 * encrypted. */
	if (code == AXIS_BOOK_EXIT_LOCKED) {
		code_unchecked = convert(data, size, TRUE, &unchecked);
		if (!own_code(code_unchecked) ||
		    (code_unchecked == AXIS_BOOK_EXIT_DONE) != (unchecked != NULL))
			FAIL("a run with the test hook that is not the converter's own");
		if (unchecked != NULL)
			check_epub(unchecked);
	}
	if (raw != NULL)
		g_byte_array_unref(raw);
	if (again != NULL)
		g_byte_array_unref(again);
	if (unchecked != NULL)
		g_byte_array_unref(unchecked);
	return 0;
}
