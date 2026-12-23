/*
 * axis-book-file.h - what a downloaded book file says of itself, read
 * within bounds
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A book file comes from a download, and is read as hostile input.  Nothing
 * of it is executed, rendered, unpacked to a disk or followed: the readers
 * look up a handful of named parts and stop.
 *
 * EPUB and KEPUB (a ZIP): the central directory at the end, every entry's
 * name checked (no absolute name, no ".." component, no name twice), the
 * first entry "mimetype" stored with "application/epub+zip", the DRM marks
 * (META-INF/rights.xml, META-INF/license.lcpl, META-INF/sinf.xml, and an
 * encryption in META-INF/encryption.xml other than the two font
 * obfuscations), then META-INF/container.xml and the package document it
 * names: the first dc:title, the dc:creator elements whose role is the
 * author's or not given, the first dc:language and every dc:identifier that
 * is an ISBN.  An entry is inflated through GIO's raw deflate, never past
 * its own bound (AXIS_BOOK_FILE_MAX_XML) or the size the directory states.
 * The XML is read by the bounded reader of indexer/axis-indexer-xml.h, which
 * refuses any document type declaration: no entity, no network, no DTD.
 *
 * MOBI, AZW and AZW3 (a Palm database of the type BOOKMOBI): the record
 * list, the first record's PalmDOC header (its encryption field: not 0 is
 * locked), the MOBI header and its EXTH records 100 (author), 503 (title),
 * 104 (ISBN) and 524 (language), the full name when there is no 503.  A
 * KFX file is not one of these (a DRMION container is locked).
 *
 * PDF: the header ("%PDF-" in the first 1024 bytes), the first 64 KiB
 * (where a linearized PDF has its first-page trailer) and the last 64 KiB,
 * which must hold "%%EOF", and the 64 KiB from where its last "startxref"
 * points (the dictionary of a cross-reference stream, which is the trailer of
 * a PDF of many objects and may be further from the end); an /Encrypt in any
 * of them is locked.  Nothing else of a PDF is read: it says nothing of its
 * title here.
 *
 * What a page of the import folder tells of a file besides
 * (axis_book_file_inside()): how long it is, from the sizes that it states and
 * at most AXIS_BOOK_FILE_MAX_COUNTED bytes of an EPUB's text, and the first
 * entries of an EPUB's contents.
 *
 * GLib and GIO only, no file of its own opened: the caller hands the bytes
 * through a reader (axis_book_file_read()), so the fuzz targets read memory
 * (tests/fuzz/fuzz-book-epub.c, fuzz-book-mobi.c, fuzz-book-pdf.c) and the
 * import a descriptor it opened through the volume guard.
 */

#ifndef AXIS_BOOK_FILE_H
#define AXIS_BOOK_FILE_H

#include <glib.h>

#include "release/axis-release-book.h"

G_BEGIN_DECLS

/* The bounds. */
#define AXIS_BOOK_FILE_MAX_ENTRIES   10000	/* entries of a ZIP's directory */
#define AXIS_BOOK_FILE_MAX_DIRECTORY (4 * 1024 * 1024)	/* a ZIP's directory, bytes */
#define AXIS_BOOK_FILE_MAX_XML       (1024 * 1024)	/* one XML entry, inflated */
#define AXIS_BOOK_FILE_MAX_PACKED    (16 * 1024 * 1024)	/* one XML entry, as stored */
#define AXIS_BOOK_FILE_MAX_RECORD0   (1024 * 1024)	/* a MOBI's first record */
#define AXIS_BOOK_FILE_MAX_EXTH      1024	/* EXTH records read */
#define AXIS_BOOK_FILE_PDF_HEAD      (64 * 1024)	/* a PDF's start read for /Encrypt */
#define AXIS_BOOK_FILE_PDF_TAIL      (64 * 1024)
#define AXIS_BOOK_FILE_MAX_TEXT      1000	/* bytes of a title, an author, a language */
#define AXIS_BOOK_FILE_MAX_AUTHORS   20
#define AXIS_BOOK_FILE_MAX_ISBNS     20
#define AXIS_BOOK_FILE_MAX_IDENTIFIERS 20	/* other identifiers of an OPF document */
#define AXIS_BOOK_FILE_MAX_CONTENTS  12	/* entries of the contents given */
#define AXIS_BOOK_FILE_MAX_ENTRY     200	/* characters of one of them */
#define AXIS_BOOK_FILE_BLANK_BLOCK   4096	/* what is blank or not */
#define AXIS_BOOK_FILE_BLANK_MAX     (G_GUINT64_CONSTANT(256) * 1024 * 1024)	/* looked at for blank parts */
/* A page of a book, in bytes of its text with its markup (measured on 60
 * EPUBs: 7.2 bytes a word, of 6.5 to 9 for four in five, and 300 words a
 * page), and the lengths that are told: a file of less is no book, and one of
 * more states what cannot be so. */
#define AXIS_BOOK_FILE_PAGE_BYTES    2160
/* The same page in characters that a person reads (measured on some 200 EPUBs), and
 * how much of an EPUB's text is unpacked to count them. */
#define AXIS_BOOK_FILE_PAGE_CHARACTERS 1650
#define AXIS_BOOK_FILE_MAX_COUNTED   (8 * 1024 * 1024)
#define AXIS_BOOK_FILE_MIN_PAGES     10
#define AXIS_BOOK_FILE_MAX_PAGES     20000

/**
 * AxisBookFileState:
 * @AXIS_BOOK_FILE_OK: read; what it says is in the result
 * @AXIS_BOOK_FILE_LOCKED: locked by DRM
 * @AXIS_BOOK_FILE_NOT_FORMAT: not the format its name states
 * @AXIS_BOOK_FILE_UNREADABLE: it cannot be read within the bounds: broken,
 *   cut short or hostile
 */
typedef enum
{
	AXIS_BOOK_FILE_OK = 0,
	AXIS_BOOK_FILE_LOCKED,
	AXIS_BOOK_FILE_NOT_FORMAT,
	AXIS_BOOK_FILE_UNREADABLE
} AxisBookFileState;

/**
 * AxisBookFile:
 * @format: the format it was read as
 * @state: what came of it
 * @problem: (nullable): why, when not %AXIS_BOOK_FILE_OK: fixed text, never
 *   anything of the file
 * @title: (nullable): its title, valid UTF-8 of at most
 *   %AXIS_BOOK_FILE_MAX_TEXT bytes, as are the others
 * @authors: (element-type utf8): its authors, in its order (never %NULL)
 * @language: (nullable): its language as written ("en", "en-GB", "eng")
 * @isbns: (element-type utf8): the ISBNs it states, as ISBN-13 (never %NULL)
 */
typedef struct
{
	AxisBookFormat     format;
	AxisBookFileState  state;
	const gchar       *problem;
	gchar             *title;
	GPtrArray         *authors;
	gchar             *language;
	GPtrArray         *isbns;
} AxisBookFile;

void
axis_book_file_free(AxisBookFile *file);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisBookFile, axis_book_file_free)

/* Reads @length bytes at @offset into @buffer: how many it read (fewer only
 * at the end), -1 when it could not. */
typedef gssize (*AxisBookFileReadAt)(gpointer data, guint64 offset, guint8 *buffer, gsize length);

/**
 * axis_book_file_read:
 * @format: what its name states (KEPUB is read as EPUB, AZW and AZW3 as
 *   MOBI); %AXIS_BOOK_FORMAT_NONE is never read (not the format)
 * @size: its size in bytes
 * @read_at: (scope call): reads it
 *
 * Returns: (transfer full): what it says, or why not
 */
AxisBookFile *
axis_book_file_read(
	AxisBookFormat      format,
	guint64             size,
	AxisBookFileReadAt  read_at,
	gpointer            data
);

/* The same, from memory. */
AxisBookFile *
axis_book_file_read_bytes(
	AxisBookFormat  format,
	const guint8   *bytes,
	gsize           length
);

/* The same, from a descriptor open for reading (pread: its offset stays). */
AxisBookFile *
axis_book_file_read_fd(
	AxisBookFormat  format,
	gint            fd,
	guint64         size
);

/**
 * axis_book_file_read_opf:
 * @bytes: an OPF package document of its own (a Calibre book folder's
 *   metadata.opf), at most %AXIS_BOOK_FILE_MAX_XML bytes (a longer one is
 *   refused unread)
 * @identifiers: (element-type utf8): where its identifiers other than an
 *   ISBN go, a scheme (folded to lower case: "calibre", "uuid", "amazon")
 *   then its value, each of letters and digits only; one of each scheme,
 *   at most %AXIS_BOOK_FILE_MAX_IDENTIFIERS (free function g_free)
 *
 * Reads it as an EPUB's package document is read (the bounded reader: no
 * document type declaration, no entity, no network; ISO-8859-1 and
 * windows-1252 decoded by a fixed table, any other encoding but UTF-8
 * refused), except that an identifier is an ISBN only when it names no
 * scheme or the scheme ISBN.  Its format is %AXIS_BOOK_FORMAT_NONE.
 *
 * Returns: (transfer full): what it says, or why not
 */
AxisBookFile *
axis_book_file_read_opf(
	const guint8  *bytes,
	gsize          length,
	GPtrArray     *identifiers
);

/**
 * AxisBookFileInside:
 * @pages: about how many pages it has, rounded to two figures; 0 when that
 *   cannot be told
 * @contents: (element-type utf8): the first %AXIS_BOOK_FILE_MAX_CONTENTS
 *   entries of its contents, each a line of text of at most
 *   %AXIS_BOOK_FILE_MAX_ENTRY characters, as the title is one (never %NULL)
 */
typedef struct
{
	guint      pages;
	GPtrArray *contents;
} AxisBookFileInside;

void
axis_book_file_inside_free(AxisBookFileInside *inside);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisBookFileInside, axis_book_file_inside_free)

/**
 * axis_book_file_inside:
 * @format: as for axis_book_file_read(), which has read the file
 *
 * What helps a person to tell which book a file is.  Its length is reckoned
 * from sizes: for an EPUB, those that the ZIP's directory states of its
 * entries named .xhtml, .html and .htm, but no more than the characters in
 * them that are not markup make; for the MOBI family, the length of its text
 * in the PalmDOC header.  None is told of a PDF, nor from sizes that
 * cannot be so: more than the packed bytes can hold, or than
 * %AXIS_BOOK_FILE_MAX_PAGES.  The contents are an EPUB's: the top entries of
 * its navigation document, else of its NCX, or those one level below when
 * there is but one at the top, which holds them all.
 *
 * Returns: (transfer full): what was found, for a file that was read
 *   (%AXIS_BOOK_FILE_OK); of any other it means nothing, and is within the
 *   same bounds
 */
AxisBookFileInside *
axis_book_file_inside(
	AxisBookFormat      format,
	guint64             size,
	AxisBookFileReadAt  read_at,
	gpointer            data
);

/* The same, from memory and from a descriptor. */
AxisBookFileInside *
axis_book_file_inside_bytes(
	AxisBookFormat  format,
	const guint8   *bytes,
	gsize           length
);

AxisBookFileInside *
axis_book_file_inside_fd(
	AxisBookFormat  format,
	gint            fd,
	guint64         size
);

/* Whether parts of a file are blank, as in a download that did not finish:
 * one in ten or more of its blocks of %AXIS_BOOK_FILE_BLANK_BLOCK bytes, in
 * its first %AXIS_BOOK_FILE_BLANK_MAX bytes, holds zero bytes only.  It reads
 * all of them: asked only of a file that is refused. */
gboolean
axis_book_file_blank_fd(
	gint    fd,
	guint64 size
);

/* How many bytes of a file axis_book_file_first_bytes() looks at. */
#define AXIS_BOOK_FILE_FIRST_BYTES 1024

/**
 * axis_book_file_first_bytes:
 * @bytes: the file's first %AXIS_BOOK_FILE_FIRST_BYTES bytes, or all of it
 * @stated: the format it is said to have, %AXIS_BOOK_FORMAT_NONE for none
 *
 * What its first bytes say it can be, for a file that is not on a disk yet (a
 * direct source's): a ZIP's local header is an EPUB (or KEPUB), whatever its
 * first entry is; a Palm database of the type BOOKMOBI is of the MOBI
 * family; "%PDF-" a PDF.  Nothing more is read: the import's check from
 * inside follows.
 *
 * Returns: @stated when the bytes can be that format, the format they show
 *   when none is stated, and %AXIS_BOOK_FORMAT_NONE for anything else
 */
AxisBookFormat
axis_book_file_first_bytes(
	const guint8   *bytes,
	gsize           length,
	AxisBookFormat  stated
);

/* The format a file's name states by its extension: ".epub" (".kepub.epub"
 * is KEPUB), ".kepub", ".azw3", ".azw", ".mobi", ".pdf", in any case;
 * %AXIS_BOOK_FORMAT_NONE for any other name.  @name is bytes. */
AxisBookFormat
axis_book_file_format_of_name(
	const gchar *name,
	gsize        length
);

/* Whether a file's name ends in ".prc", in any case.  Palm's own ending for
 * any of its databases, a program or a book: axis_book_file_format_of_name()
 * gives none for it, and only what is inside tells. */
gboolean
axis_book_file_name_is_prc(
	const gchar *name,
	gsize        length
);

/* Whether the file open at @fd, whose name ends in ".prc", is a Mobipocket
 * book, by its first bytes: 1 it is, 0 it is not, -1 they cannot be read. */
gint
axis_book_file_prc_is_mobi_fd(gint fd);

/* What the file says, in words: "\"The Saltmere Ledger\" by Ann Example, in
 * en, ISBN 9780000000026"; "nothing of its title or authors" when it says
 * nothing. */
gchar *
axis_book_file_describe(const AxisBookFile *file);

/* The ISBN-13 of @text ("urn:isbn:978-0-00-000002-6", "0000000019"), or
 * %NULL when it is no ISBN with a right check digit: thirteen ASCII digits
 * beginning 978 or 979, or ten whose last may be an X. */
gchar *
axis_book_file_isbn(const gchar *text);

/* The longest of what a file says that is kept with a book's file, in
 * characters (book_file's checks, migration 20261216154032_books_import). */
#define AXIS_BOOK_FILE_STORED_TITLE    1000	/* said_title */
#define AXIS_BOOK_FILE_STORED_AUTHORS  1000	/* said_authors (the column takes 2000) */
#define AXIS_BOOK_FILE_STORED_LANGUAGE 35	/* said_language (the column takes 1000) */

/**
 * AxisBookFileStored:
 * @title: (nullable): its title, 1 to %AXIS_BOOK_FILE_STORED_TITLE
 *   characters
 * @authors: (nullable): its authors, ", " between them, 1 to
 *   %AXIS_BOOK_FILE_STORED_AUTHORS characters
 * @language: (nullable): its language as it writes it, 1 to
 *   %AXIS_BOOK_FILE_STORED_LANGUAGE characters
 * @isbn: (nullable): its first ISBN, thirteen ASCII digits beginning 978 or
 *   979
 *
 * What of a file's word is kept with the book's file: each valid UTF-8 of
 * one line, without a control character or a space at either end, and
 * within its column's bounds, or %NULL (dropped).  Made before the file is
 * linked, from whatever @file holds, so that what the file says can never
 * be refused by the table.
 */
typedef struct
{
	gchar *title;
	gchar *authors;
	gchar *language;
	gchar *isbn;
} AxisBookFileStored;

/* @file (nullable: nothing) as it is kept; clear @stored after. */
void
axis_book_file_stored(
	const AxisBookFile *file,
	AxisBookFileStored *stored
);

void
axis_book_file_stored_clear(AxisBookFileStored *stored);

/* Whether @isbn is as a book file keeps it: thirteen ASCII digits beginning
 * 978 or 979 with a right check digit. */
gboolean
axis_book_file_isbn13_valid(const gchar *isbn);

G_END_DECLS

#endif /* AXIS_BOOK_FILE_H */
