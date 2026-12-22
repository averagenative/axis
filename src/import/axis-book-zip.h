/*
 * axis-book-zip.h - a ZIP archive's directory, and one entry inflated,
 * within bounds
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Moved out of the EPUB reader (axis-book-epub.c), which uses it for the
 * archive that an EPUB is; the list of an IRC search bot is the other ZIP
 * that is read with it (modules/books/axis-books-irc-list.h).  A ZIP is
 * hostile input.
 *
 * axis_book_zip_open() reads the central directory at the end: every
 * entry's name checked (no absolute name, no ".." component, no name
 * twice), at most AXIS_BOOK_FILE_MAX_ENTRIES entries (and no more than the
 * caller takes, which is compared before the directory is read; the names
 * are kept in a tree ordered by strcmp(), since a hash of names that a
 * stranger chooses can be made to collide) in a directory of at
 * most AXIS_BOOK_FILE_MAX_DIRECTORY bytes; no ZIP64, no archive in parts; the
 * archive begins at byte 0 with a local file header.
 *
 * An entry is read stored or through GIO's raw deflate, after its local
 * header is checked against the directory; never past the bound its caller
 * gives or the size the directory states, and never from more than
 * AXIS_BOOK_FILE_MAX_PACKED bytes as stored.  One that the ZIP itself
 * encrypts is not read.
 *
 * Each problem is a static sentence fragment ("its ZIP directory is
 * broken"), never anything of the file.  Nothing is unpacked to a disk, and
 * a name is only compared.
 *
 * GLib and GIO only, no file of its own opened: in the fuzz library.
 */

#ifndef AXIS_BOOK_ZIP_H
#define AXIS_BOOK_ZIP_H

#include <glib.h>

#include "import/axis-book-file.h"

G_BEGIN_DECLS

/* The problem of a directory that states more entries than its caller takes,
 * to be told apart from a broken one. */
#define AXIS_BOOK_ZIP_TOO_MANY "its ZIP directory has more entries than are read"

/* Where a file's bytes are read from. */
typedef struct
{
	guint64             size;
	AxisBookFileReadAt  read_at;
	gpointer            data;
} AxisBookSource;

/* A source that reads a descriptor with pread(). */
void
axis_book_source_init_fd(
	AxisBookSource *src,
	gint            fd,
	guint64         size
);

/* A source that reads memory, which must outlive it. */
typedef struct
{
	AxisBookSource  source;
	const guint8   *bytes;
	gsize           length;
} AxisBookMemorySource;

void
axis_book_source_init_memory(
	AxisBookMemorySource *src,
	const guint8         *bytes,
	gsize                 length
);

/* An entry as the directory states it. */
typedef struct
{
	gchar   *name;
	guint16  flags;
	guint16  method;
	guint32  packed;
	guint32  size;
	guint32  offset;
	guint    index;	/* its place in the directory */
} AxisBookZipEntry;

typedef struct
{
	GPtrArray  *entries;	/* AxisBookZipEntry, in the directory's order */
	GTree      *by_name;	/* name -> AxisBookZipEntry (borrowed); ordered by strcmp() */
} AxisBookZip;

/**
 * axis_book_zip_open:
 * @max_entries: the most entries that the caller takes; a directory that
 *   states more is refused (with %AXIS_BOOK_ZIP_TOO_MANY) before it is read
 * @zip: (out caller-allocates): its directory; clear it whatever is returned
 * @problem: (out): why not
 *
 * Returns: %AXIS_BOOK_FILE_OK; %AXIS_BOOK_FILE_NOT_FORMAT for what is no
 *   ZIP; %AXIS_BOOK_FILE_UNREADABLE for one out of the bounds
 */
AxisBookFileState
axis_book_zip_open(
	const AxisBookSource  *src,
	guint                  max_entries,
	AxisBookZip           *zip,
	const gchar          **problem
);

void
axis_book_zip_clear(AxisBookZip *zip);

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(AxisBookZip, axis_book_zip_clear)

/* Whether an entry's name stays inside the archive: not absolute, no drive,
 * no ".." component (with '/' or '\' between components). */
gboolean
axis_book_zip_name_inside(
	const gchar *name,
	gsize        length
);

/* The entry named @name in any case, or %NULL. */
const AxisBookZipEntry *
axis_book_zip_find_any_case(
	const AxisBookZip *zip,
	const gchar       *name
);

/* Where @entry's packed data begins, after its local header is checked
 * against the directory. */
AxisBookFileState
axis_book_zip_data_at(
	const AxisBookSource    *src,
	const AxisBookZipEntry  *entry,
	guint64                 *data_at,
	const gchar            **problem
);

/* The first @want bytes of @entry inflated (fewer when it is shorter), its
 * packed data read a piece at a time and inflated no further than that. */
AxisBookFileState
axis_book_zip_read_head(
	const AxisBookSource    *src,
	const AxisBookZipEntry  *entry,
	gsize                    want,
	guint8                 **bytes,
	gsize                   *length,
	const gchar            **problem
);

/* The bytes of @entry, at most @max of them inflated (an entry that states
 * more is refused), NUL-ended; *@length does not count the NUL. */
AxisBookFileState
axis_book_zip_read(
	const AxisBookSource    *src,
	const AxisBookZipEntry  *entry,
	gsize                    max,
	gchar                  **bytes,
	gsize                   *length,
	const gchar            **problem
);

G_END_DECLS

#endif /* AXIS_BOOK_ZIP_H */
