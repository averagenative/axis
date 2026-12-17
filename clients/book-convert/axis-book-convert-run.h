/*
 * axis-book-convert-run.h - the conversion of a file of the MOBI family to a
 * raw EPUB with libmobi, as the helper axis-book-convert does it
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * add-books-module, design.md section 6e, "axis-book-convert".  A book is
 * hostile input: the file is read whole into memory (at most
 * AXIS_BOOK_CONVERT_MAX_INPUT bytes), refused when it is a KFX container
 * or a print replica (11) or locked (10: the encryption field of the first
 * record 0, and of a hybrid file's KF8 record 0, found through its EXTH
 * record 121, and libmobi's own MOBI_FILE_ENCRYPTED), given to libmobi
 * through fmemopen(), parsed with mobi_parse_rawml_opt() (the contents and
 * the links, no dictionary), and written as the raw EPUB of libmobi's tool
 * (mobitool -e): "mimetype", "META-INF/container.xml", then under OEBPS/
 * the parts, the flows after the first, the resources and content.opf,
 * at most AXIS_BOOK_CONVERT_MAX_ENTRIES entries.  Nothing is written
 * unless the whole conversion succeeded.  No function of libmobi's for DRM
 * is named here.
 *
 * Linked only into axis-book-convert, its fuzz target and the test that
 * calls it with its test hook: never into axisd, axis-worker or
 * axis-portal (make check-book-convert).
 */

#ifndef AXIS_BOOK_CONVERT_RUN_H
#define AXIS_BOOK_CONVERT_RUN_H

#include <glib.h>

G_BEGIN_DECLS

/* Raised whenever the converter's result for some input changes, a
 * refusal included (design.md 6e, rule 4: the versions of a stage). */
#define AXIS_BOOK_CONVERTER_VERSION   "1"
#define AXIS_BOOK_CONVERT_MAX_INPUT   (256 * 1024 * 1024)
#define AXIS_BOOK_CONVERT_MAX_ENTRIES 10000

typedef struct
{
	/* The test hook, which only the tests set and no word of the command
	 * line reaches: the converter's own check of the encryption fields is
	 * not made, so that a test sees libmobi itself refuse a locked file
	 * (/book-convert/helper/libmobi-refuses-v1). */
	gboolean skip_header_check;
	/* Store every entry, for the self-test, which reads its own output. */
	gboolean store;
} AxisBookConvertOptions;

/**
 * axis_book_convert_bytes:
 * @data: the whole file
 * @options: (nullable): %NULL for a conversion as the helper makes it
 * @out: (out) (transfer full) (nullable): the raw EPUB, on exit 0 only
 * @log: (nullable): a line or two of why, for standard error
 *
 * Returns: the helper's exit code: 0, 10, 11, 12 or 13 (never 14: there is
 *   no descriptor)
 */
gint
axis_book_convert_bytes(
	const guint8                 *data,
	gsize                         length,
	const AxisBookConvertOptions *options,
	GByteArray                  **out,
	GString                      *log
);

/**
 * axis_book_convert_fds:
 * @in_fd: the book's file (the helper's descriptor 3), read whole with
 *   read(2)
 * @out_fd: where the raw EPUB goes (the helper's descriptor 4), flushed
 *   and closed here
 *
 * Returns: the helper's exit code, 0 and 10 to 14.  *@write_errno is the
 * errno of a failed write, flush or close (EFBIG for the caller to end
 * with SIGXFSZ), 0 otherwise.
 */
gint
axis_book_convert_fds(
	gint                          in_fd,
	gint                          out_fd,
	const AxisBookConvertOptions *options,
	gint                         *write_errno,
	GString                      *log
);

/* libmobi's version (mobi_version()). */
const gchar *
axis_book_convert_libmobi_version(void);

G_END_DECLS

#endif /* AXIS_BOOK_CONVERT_RUN_H */
