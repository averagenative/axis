/*
 * axis-book-normalise.h - the normaliser of the MOBI converter: libmobi's
 * raw EPUB rebuilt clean into an EPUB of Axis's own
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * add-books-module, design.md section 6e, "The normaliser".  It runs in the
 * helper axis-book-normalise (clients/book-normalise), never in the daemon:
 * every function here begins with axis_book_normalise_, and none is linked
 * into axisd, axis-worker or axis-portal (make check-book-convert).  Its
 * input, the raw EPUB, is hostile: it may be anything a compromised
 * converter chose to write.
 *
 * What it does, in order:
 *
 *  1. the raw EPUB is opened by the EPUB reader of section 6d with its
 *     bounds, except a markup part of up to 64 MiB inflated and a raw file of
 *     up to 256 MiB inflated in all (by the sizes its directory states);
 *  2. pass one: each XHTML part of the spine is read by the bounded XML
 *     reader in its mending mode (indexer/axis-indexer-xml-mend.h) and rebuilt
 *     by the rebuild of section 6d with the converter's rules
 *     (axis_book_chapter_rebuild_converted()); the links and the contents name
 *     the targets, ids of the book that something leads to;
 *  3. pass two: each part is rebuilt again and its split worked out (below),
 *     each target numbered bk-1 on in its new part, each kept image numbered
 *     in the order it is first named;
 *  4. the package document, the navigation document and the NCX are
 *     written, the contents resolved to the new parts;
 *  5. pass three: each part is rebuilt again, split the same way, and each
 *     new part written as Axis's XHTML; its text, read back from the bytes
 *     written, is compared with the raw part's (the text check, below);
 *  6. the images kept are copied byte for byte;
 *  7. the new EPUB is checked shown whole (import/axis-book-shown-whole.h),
 *     as the daemon checks it again, and only then given to its caller.
 *
 * The split: a part is split when the raw spine has one XHTML part (an old
 * Mobipocket book), and when a part has more than
 * AXIS_BOOK_NORMALISE_PART_TEXT bytes of text, AXIS_BOOK_NORMALISE_PART_NODES
 * nodes or AXIS_BOOK_NORMALISE_PART_TARGETS targets.  Its marks come from
 * the contents' targets, else the page breaks, else the headings h1 and h2:
 * the first that gives two parts or more.  Its blocks are the children of
 * body, a div opened (its children become blocks, inside a copy of it) when
 * it is the only block of its parent that holds text or an image, or holds
 * two marks or more, or is past the size; a new part begins at a block that
 * holds a mark; then a part past the size is cut at the edges of its blocks,
 * and a block past the size that is not a div is past_bound.  A new part
 * with no text and no image is joined to the next one made from the same
 * raw part (the last such to the one before).
 *
 * The text check: the raw side is every text event of the mending mode over
 * each raw part, less the text inside style and script, and up to
 * AXIS_BOOK_NORMALISE_HEAD_TEXT characters other than white space a part
 * inside head (the root's child before body, and no other), title and template,
 * in both cases only when each such
 * element around the text was ended by its own end tag (a title that holds
 * only text, ended by a mend at the end tag of its head, counts as ended by
 * its own); the new side is every text event of the XHTML mode over each new
 * part's bytes as written, less the text inside head and inside an element
 * of the class book-note or book-address.  Both without U+0020, U+0009,
 * U+000A and U+000D, compared byte for byte.  A numeric reference that gave
 * a C1 control fails it too.
 *
 * The words of the package document (descriptor 5 of the helper): lines of
 * "<name> <value>", each ended by a line feed, at most
 * AXIS_BOOK_HELPER_WORDS_MAX bytes in all:
 *
 *   title <the book's title>
 *   author <one author>            (once for each author, in their order)
 *   language <a language tag>      (letters, digits and '-', at most 35)
 *   isbn <10 or 13 digits>         (an ISBN-10's last may be X)
 *   sha256 <64 lower-case hexadecimal digits: the book's file's SHA-256>
 *   modified <YYYY-MM-DDTHH:MM:SSZ> (when the book's file was recorded)
 *
 * A name not listed is skipped; a value that is not valid UTF-8 or not of
 * its form is dropped; control characters are taken out of the others.
 * Empty words are taken: the title, the authors (as one) and the language
 * come from the raw package document, else "Untitled", none and "und"; the
 * identifier from the raw package document's SHA-256; the time is
 * 2000-01-01T00:00:00Z.  The identifier written is urn:uuid: and a UUID of
 * version 8 (RFC 9562) made from the first 16 bytes of that SHA-256.
 *
 * Exit codes are those of import/axis-book-helpers.h: 0, done; 14, an error
 * of input or output, for any errno, also when a read failed and the EPUB
 * reader then said something else of the file; 20, not_epub; 21,
 * part_refused; 22, text_changed; 23, not_whole; 24, past_bound, a large
 * buffer that g_try_malloc() could not get included.
 *
 * GLib only, no file of its own opened: in the fuzz library.
 */

#ifndef AXIS_BOOK_NORMALISE_H
#define AXIS_BOOK_NORMALISE_H

#include <glib.h>

#include "import/axis-book-epub.h"

G_BEGIN_DECLS

/* Raised whenever the normaliser's result for some input changes, a
 * refusal included (design.md 6e, rule 4: the versions of a stage). */
#define AXIS_BOOK_NORMALISER_VERSION            "1"

/* Its bounds. */
#define AXIS_BOOK_NORMALISE_MAX_PART_BYTES      (64 * 1024 * 1024)	/* a markup part, inflated */
#define AXIS_BOOK_NORMALISE_MAX_RAW_BYTES       (G_GUINT64_CONSTANT(256) * 1024 * 1024)	/* in all */
#define AXIS_BOOK_NORMALISE_MAX_PART_ELEMENTS   1000000
#define AXIS_BOOK_NORMALISE_MAX_PASS_ELEMENTS   2000000
#define AXIS_BOOK_NORMALISE_MAX_TARGETS         100000
#define AXIS_BOOK_NORMALISE_MAX_PARTS           5000
#define AXIS_BOOK_NORMALISE_PART_TEXT           (256 * 1024)
#define AXIS_BOOK_NORMALISE_PART_NODES          20000
#define AXIS_BOOK_NORMALISE_PART_TARGETS        10000
#define AXIS_BOOK_NORMALISE_HEAD_TEXT           256	/* characters, in a part */

/* The test hooks, which only the tests set and no word of the command line
 * reaches. */
typedef enum
{
	AXIS_BOOK_NORMALISE_TEST_NONE = 0,
	/* The writer drops the book's first run of text, adds one after it, or
	 * swaps its first two that differ (/book-normalise/text-kept). */
	AXIS_BOOK_NORMALISE_TEST_DROP_RUN = 1 << 0,
	AXIS_BOOK_NORMALISE_TEST_ADD_RUN = 1 << 1,
	AXIS_BOOK_NORMALISE_TEST_SWAP_RUNS = 1 << 2,
	/* The mending mode reads references to 128 to 159 as XML does
	 * (/book-normalise/c1-references). */
	AXIS_BOOK_NORMALISE_TEST_NO_WINDOWS_1252 = 1 << 3,
	/* The first large buffer cannot be had (/book-normalise/bounds). */
	AXIS_BOOK_NORMALISE_TEST_NO_MEMORY = 1 << 4
} AxisBookNormaliseTest;

typedef struct
{
	guint test;	/* AxisBookNormaliseTest */
} AxisBookNormaliseOptions;

/* What a run says of itself. */
typedef struct
{
	guint        mends;	/* the mends made, in all parts */
	guint        parts;	/* the new parts */
	guint        images;	/* the images copied */
	guint        images_dropped;	/* the images of the raw file refused */
	const gchar *problem;	/* why not, a fixed sentence fragment, or NULL */
	gint         write_errno;	/* the errno of a failed write of the output */
} AxisBookNormaliseReport;

/**
 * axis_book_normalise_source:
 * @src: the raw EPUB; every read that fails, or that ends short of the
 *   size @src states, makes the run exit 14
 * @words: (nullable): the words of the package document (above)
 * @options: (nullable): %NULL for a run as the helper makes it
 * @out: (out) (transfer full) (nullable): the new EPUB, on exit 0 only
 * @report: (out caller-allocates) (nullable): what the run says
 *
 * Returns: the helper's exit code, 0 or 14 and 20 to 24
 */
gint
axis_book_normalise_source(
	const AxisBookSource           *src,
	const gchar                    *words,
	gsize                           words_length,
	const AxisBookNormaliseOptions *options,
	GByteArray                    **out,
	AxisBookNormaliseReport        *report
);

/* The same, from memory. */
gint
axis_book_normalise_bytes(
	const guint8                   *raw,
	gsize                           raw_length,
	const gchar                    *words,
	gsize                           words_length,
	const AxisBookNormaliseOptions *options,
	GByteArray                    **out,
	AxisBookNormaliseReport        *report
);

/**
 * axis_book_normalise_run:
 * @in_fd: the raw EPUB (the helper's descriptor 3), read with pread(2)
 * @out_fd: where the new EPUB goes (descriptor 4), written whole once it
 *   passed its checks, then flushed
 * @words_fd: the words (descriptor 5), read to its end
 *
 * Returns: the helper's exit code.  @report->write_errno is the errno of a
 * failed write or flush (EFBIG for the caller to end with SIGXFSZ).
 */
gint
axis_book_normalise_run(
	gint                            in_fd,
	gint                            out_fd,
	gint                            words_fd,
	const AxisBookNormaliseOptions *options,
	AxisBookNormaliseReport        *report
);

/* The made-up raw EPUB of the self-test: an old Mobipocket book as libmobi
 * writes it, with a page break, a reference to 146, a picture and a link. */
GByteArray *
axis_book_normalise_self_test_input(void);

/**
 * axis_book_normalise_self_test:
 * @out_fd: where its EPUB goes, or -1
 *
 * Normalises the made-up raw EPUB and writes its EPUB to @out_fd.
 *
 * Returns: 0 when it passed, else 1: a failed self-test never gives a book's
 *   exit code (20 to 24) or the I/O code
 */
gint
axis_book_normalise_self_test(
	gint                     out_fd,
	AxisBookNormaliseReport *report
);

/* The same with @options (a test's changes), for tests. */
gint
axis_book_normalise_self_test_with(
	gint                            out_fd,
	const AxisBookNormaliseOptions *options,
	AxisBookNormaliseReport        *report
);

G_END_DECLS

#endif /* AXIS_BOOK_NORMALISE_H */
