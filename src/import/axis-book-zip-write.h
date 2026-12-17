/*
 * axis-book-zip-write.h - writes a ZIP file of the form Axis's EPUB reader
 * reads: "mimetype" first and stored, every other entry deflated or stored,
 * fixed times, no ZIP64, no data descriptor, no extra field, no comment
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The two helpers of the MOBI converter write their EPUB with it (books,
 * design.md section 6e, task 13.4), and the repair of section 6c will
 * (task 10.8).  The output goes to a descriptor or to memory.  Every write
 * is checked: the first error is kept with its errno, and nothing more is
 * written after it.  The bounds are the reader's (axis-book-file.h): at most
 * AXIS_BOOK_ZIP_WRITE_MAX_ENTRIES entries and a central directory of at
 * most AXIS_BOOK_FILE_MAX_DIRECTORY bytes; and, since there is no ZIP64,
 * every size and offset below 4 GiB.  A name is refused unless it is
 * plain: 1 to 255 bytes of UTF-8, no control character, no backslash, not
 * beginning with '/', no empty, "." or ".." segment.
 *
 * Deflating goes through GIO's GZlibCompressor (raw deflate, level 9), and
 * the CRC-32 is Axis's own.  Every entry's time is the same fixed time
 * (1980-01-01 00:00, the first DOS time), so the same entries in the same
 * order give the same bytes with the same zlib.
 *
 * GLib and GIO only: in the fuzz library.
 */

#ifndef AXIS_BOOK_ZIP_WRITE_H
#define AXIS_BOOK_ZIP_WRITE_H

#include <glib.h>

G_BEGIN_DECLS

#define AXIS_BOOK_ZIP_WRITE_MAX_ENTRIES 10000
#define AXIS_BOOK_ZIP_WRITE_MAX_NAME    255

typedef enum
{
	AXIS_BOOK_ZIP_WRITE_OK,
	/* A write, a flush or a close of the descriptor failed: see errno. */
	AXIS_BOOK_ZIP_WRITE_IO,
	/* Past a bound (entries, directory, 4 GiB), or a name refused. */
	AXIS_BOOK_ZIP_WRITE_BOUND,
	/* Memory could not be had (g_try_malloc()). */
	AXIS_BOOK_ZIP_WRITE_MEMORY
} AxisBookZipWriteState;

typedef struct _AxisBookZipWriter AxisBookZipWriter;

/* A writer to @fd, which it does not own (the caller closes it). */
AxisBookZipWriter *
axis_book_zip_writer_new_fd(int fd);

/* A writer to memory (axis_book_zip_writer_steal()). */
AxisBookZipWriter *
axis_book_zip_writer_new_memory(void);

/**
 * axis_book_zip_writer_add:
 * @name: the entry's name (see above)
 * @deflate: whether to deflate it; the first entry, which must be
 *   "mimetype", is always stored
 *
 * Writes one entry.  Returns FALSE, and keeps the state, on any error,
 * and after one.
 */
gboolean
axis_book_zip_writer_add(
	AxisBookZipWriter *writer,
	const gchar       *name,
	const guint8      *bytes,
	gsize              length,
	gboolean           deflate
);

/* Writes the central directory and its end.  For a writer to a
 * descriptor, then fsync()s it (EINVAL, a descriptor that cannot be
 * flushed, such as a pipe, is not an error).  Returns FALSE on any error. */
gboolean
axis_book_zip_writer_finish(AxisBookZipWriter *writer);

AxisBookZipWriteState
axis_book_zip_writer_state(const AxisBookZipWriter *writer);

/* The errno of the first error of AXIS_BOOK_ZIP_WRITE_IO; 0 otherwise. */
int
axis_book_zip_writer_errno(const AxisBookZipWriter *writer);

/* What went wrong, a fixed sentence fragment; NULL when nothing did. */
const gchar *
axis_book_zip_writer_problem(const AxisBookZipWriter *writer);

/* How many entries were written. */
guint
axis_book_zip_writer_entries(const AxisBookZipWriter *writer);

/* The bytes of a writer to memory, after finish(); NULL for one to a
 * descriptor.  Transfer full. */
GByteArray *
axis_book_zip_writer_steal(AxisBookZipWriter *writer);

void
axis_book_zip_writer_free(AxisBookZipWriter *writer);

/* The CRC-32 of ZIP (and of PNG and gzip): polynomial 0xEDB88320. */
guint32
axis_book_zip_crc32(
	guint32       crc,
	const guint8 *bytes,
	gsize         length
);

/* Whether @name is a name the writer takes. */
gboolean
axis_book_zip_write_name_valid(const gchar *name);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisBookZipWriter, axis_book_zip_writer_free)

G_END_DECLS

#endif /* AXIS_BOOK_ZIP_WRITE_H */
