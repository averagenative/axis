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
 * PDF: the header ("%PDF-" in the first 1024 bytes) and the last 64 KiB,
 * which must hold "%%EOF"; an /Encrypt there is locked.  Nothing else of a
 * PDF is read: it says nothing of its title here.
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
#define AXIS_BOOK_FILE_PDF_TAIL      (64 * 1024)
#define AXIS_BOOK_FILE_MAX_TEXT      1000	/* bytes of a title, an author, a language */
#define AXIS_BOOK_FILE_MAX_AUTHORS   20
#define AXIS_BOOK_FILE_MAX_ISBNS     20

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

/* The format a file's name states by its extension: ".epub" (".kepub.epub"
 * is KEPUB), ".kepub", ".azw3", ".azw", ".mobi", ".pdf", in any case;
 * %AXIS_BOOK_FORMAT_NONE for any other name.  @name is bytes. */
AxisBookFormat
axis_book_file_format_of_name(
	const gchar *name,
	gsize        length
);

/* What the file says, in words: "\"The Saltmere Ledger\" by Ann Example, in
 * en, ISBN 9780000000026"; "nothing of its title or authors" when it says
 * nothing. */
gchar *
axis_book_file_describe(const AxisBookFile *file);

/* The ISBN-13 of @text ("urn:isbn:978-0-00-000002-6", "0000000019"), or
 * %NULL when it is no ISBN with a right check digit. */
gchar *
axis_book_file_isbn(const gchar *text);

G_END_DECLS

#endif /* AXIS_BOOK_FILE_H */
