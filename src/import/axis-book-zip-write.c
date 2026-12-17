/*
 * axis-book-zip-write.c - writes a ZIP file of the form Axis's EPUB reader
 * reads
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "import/axis-book-zip-write.h"
#include "import/axis-book-file.h"

#include <errno.h>
#include <gio/gio.h>
#include <string.h>
#include <unistd.h>

/* 1980-01-01 00:00 in DOS's form. */
#define DOS_TIME 0x0000
#define DOS_DATE 0x0021
#define ZIP_LIMIT G_GUINT64_CONSTANT(0xFFFFFFFE)

struct _AxisBookZipWriter
{
	int                    fd;	/* -1: to memory */
	GByteArray            *memory;
	GByteArray            *directory;
	GHashTable            *names;
	guint64                offset;
	guint                  entries;
	AxisBookZipWriteState  state;
	int                    error;
	const gchar           *problem;
	gboolean               finished;
};

/* ── CRC-32 ─────────────────────────────────────────────────────── */

static guint32 crc_table[256];
static gsize crc_table_ready;

static void
crc_table_init(void)
{
	guint32 n;

	if (!g_once_init_enter(&crc_table_ready))
		return;
	for (n = 0; n < 256; n++) {
		guint32 c = n;
		guint k;

		for (k = 0; k < 8; k++)
			c = (c & 1) != 0 ? 0xEDB88320U ^ (c >> 1) : c >> 1;
		crc_table[n] = c;
	}
	g_once_init_leave(&crc_table_ready, 1);
}

guint32
axis_book_zip_crc32(
	guint32       crc,
	const guint8 *bytes,
	gsize         length
){
	gsize i;

	crc_table_init();
	crc = crc ^ 0xFFFFFFFFU;
	for (i = 0; i < length; i++)
		crc = crc_table[(crc ^ bytes[i]) & 0xFF] ^ (crc >> 8);
	return crc ^ 0xFFFFFFFFU;
}

/* ── Names ──────────────────────────────────────────────────────── */

gboolean
axis_book_zip_write_name_valid(const gchar *name)
{
	gsize length;
	const gchar *p;
	const gchar *segment;

	if (name == NULL)
		return FALSE;
	length = strlen(name);
	if (length == 0 || length > AXIS_BOOK_ZIP_WRITE_MAX_NAME || name[0] == '/' ||
	    !g_utf8_validate(name, (gssize)length, NULL))
		return FALSE;
	for (p = name; *p != '\0'; p++) {
		if ((guchar)*p < 0x20 || *p == 0x7F || *p == '\\')
			return FALSE;
	}
	segment = name;
	for (;;) {
		const gchar *end = strchr(segment, '/');
		gsize n = end != NULL ? (gsize)(end - segment) : strlen(segment);

		if (n == 0 || (n == 1 && segment[0] == '.') || (n == 2 && segment[0] == '.' && segment[1] == '.'))
			return FALSE;
		if (end == NULL)
			return TRUE;
		segment = end + 1;
	}
}

/* ── Output ─────────────────────────────────────────────────────── */

static void
fail(
	AxisBookZipWriter     *w,
	AxisBookZipWriteState  state,
	int                    error,
	const gchar           *problem
){
	if (w->state != AXIS_BOOK_ZIP_WRITE_OK)
		return;
	w->state = state;
	w->error = error;
	w->problem = problem;
}

static gboolean
emit(
	AxisBookZipWriter *w,
	const guint8      *bytes,
	gsize              length
){
	if (w->state != AXIS_BOOK_ZIP_WRITE_OK)
		return FALSE;
	if (w->offset + length > ZIP_LIMIT) {
		fail(w, AXIS_BOOK_ZIP_WRITE_BOUND, 0, "the file would pass 4 GiB, and Axis writes no ZIP64");
		return FALSE;
	}
	if (w->fd < 0) {
		if (length > 0)
			g_byte_array_append(w->memory, bytes, (guint)length);
	} else {
		gsize done = 0;

		while (done < length) {
			gssize n = write(w->fd, bytes + done, MIN(length - done, (gsize)(1 << 20)));

			if (n < 0 && errno == EINTR)
				continue;
			if (n <= 0) {
				fail(w, AXIS_BOOK_ZIP_WRITE_IO, n < 0 ? errno : EIO, "the output could not be written");
				return FALSE;
			}
			done += (gsize)n;
		}
	}
	w->offset += length;
	return TRUE;
}

static void
put16(guint8 *p, guint v)
{
	p[0] = (guint8)(v & 0xFF);
	p[1] = (guint8)((v >> 8) & 0xFF);
}

static void
put32(guint8 *p, guint32 v)
{
	p[0] = (guint8)(v & 0xFF);
	p[1] = (guint8)((v >> 8) & 0xFF);
	p[2] = (guint8)((v >> 16) & 0xFF);
	p[3] = (guint8)((v >> 24) & 0xFF);
}

/* Raw deflate of @bytes into a new buffer; NULL (and *memory) when memory
 * could not be had. */
static guint8 *
deflate_bytes(
	const guint8 *bytes,
	gsize         length,
	gsize        *out_length,
	gboolean     *memory
){
	g_autoptr(GZlibCompressor) compressor = g_zlib_compressor_new(G_ZLIB_COMPRESSOR_FORMAT_RAW, 9);
	gsize capacity = length + length / 1000 + 1024;
	gsize used = 0;
	gsize read_at = 0;
	guint8 *out = g_try_malloc(capacity);

	*memory = FALSE;
	if (out == NULL) {
		*memory = TRUE;
		return NULL;
	}
	for (;;) {
		gsize bytes_read = 0;
		gsize bytes_written = 0;
		GConverterResult r;
		g_autoptr(GError) error = NULL;

		if (capacity - used < 1024) {
			guint8 *bigger;

			if (capacity > G_MAXSIZE / 2) {
				g_free(out);
				*memory = TRUE;
				return NULL;
			}
			bigger = g_try_realloc(out, capacity * 2);
			if (bigger == NULL) {
				g_free(out);
				*memory = TRUE;
				return NULL;
			}
			out = bigger;
			capacity *= 2;
		}
		r = g_converter_convert(G_CONVERTER(compressor), bytes + read_at, length - read_at,
		                        out + used, capacity - used, G_CONVERTER_INPUT_AT_END,
		                        &bytes_read, &bytes_written, &error);
		if (r == G_CONVERTER_ERROR) {
			if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NO_SPACE))
				continue;	/* never with 1024 bytes free; grown above */
			g_free(out);
			*memory = TRUE;
			return NULL;
		}
		read_at += bytes_read;
		used += bytes_written;
		if (r == G_CONVERTER_FINISHED)
			break;
	}
	*out_length = used;
	return out;
}

/* ── The writer ─────────────────────────────────────────────────── */

static AxisBookZipWriter *
writer_new(int fd)
{
	AxisBookZipWriter *w = g_new0(AxisBookZipWriter, 1);

	w->fd = fd;
	w->memory = fd < 0 ? g_byte_array_new() : NULL;
	w->directory = g_byte_array_new();
	w->names = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	return w;
}

AxisBookZipWriter *
axis_book_zip_writer_new_fd(int fd)
{
	g_return_val_if_fail(fd >= 0, NULL);
	return writer_new(fd);
}

AxisBookZipWriter *
axis_book_zip_writer_new_memory(void)
{
	return writer_new(-1);
}

gboolean
axis_book_zip_writer_add(
	AxisBookZipWriter *w,
	const gchar       *name,
	const guint8      *bytes,
	gsize              length,
	gboolean           deflate
){
	g_autofree guint8 *packed = NULL;
	const guint8 *data = bytes;
	gsize data_length = length;
	guint8 head[30];
	guint8 central[46];
	guint32 crc;
	guint64 local_at;
	guint method = 0;
	guint flags = 0;
	gsize name_length;
	const gchar *p;

	if (w->state != AXIS_BOOK_ZIP_WRITE_OK)
		return FALSE;
	if (w->finished) {
		fail(w, AXIS_BOOK_ZIP_WRITE_BOUND, 0, "an entry was added after the end");
		return FALSE;
	}
	if (!axis_book_zip_write_name_valid(name)) {
		fail(w, AXIS_BOOK_ZIP_WRITE_BOUND, 0, "an entry's name is not plain");
		return FALSE;
	}
	if (w->entries == 0 && strcmp(name, "mimetype") != 0) {
		fail(w, AXIS_BOOK_ZIP_WRITE_BOUND, 0, "the first entry is not mimetype");
		return FALSE;
	}
	if (w->entries >= AXIS_BOOK_ZIP_WRITE_MAX_ENTRIES) {
		fail(w, AXIS_BOOK_ZIP_WRITE_BOUND, 0, "there would be more entries than the reader takes");
		return FALSE;
	}
	if (g_hash_table_contains(w->names, name)) {
		fail(w, AXIS_BOOK_ZIP_WRITE_BOUND, 0, "two entries have the same name");
		return FALSE;
	}
	name_length = strlen(name);
	if ((guint64)length > ZIP_LIMIT ||
	    (guint64)w->directory->len + 46 + name_length + 22 > AXIS_BOOK_FILE_MAX_DIRECTORY) {
		fail(w, AXIS_BOOK_ZIP_WRITE_BOUND, 0, "an entry or the directory is larger than the reader takes");
		return FALSE;
	}
	crc = axis_book_zip_crc32(0, bytes, length);
	if (deflate && w->entries > 0 && length > 0) {
		gboolean memory = FALSE;
		gsize packed_length = 0;

		packed = deflate_bytes(bytes, length, &packed_length, &memory);
		if (packed == NULL) {
			fail(w, AXIS_BOOK_ZIP_WRITE_MEMORY, 0, "memory for deflating an entry could not be had");
			return FALSE;
		}
		data = packed;
		data_length = packed_length;
		method = 8;
	}
	for (p = name; *p != '\0'; p++) {
		if ((guchar)*p >= 0x80) {
			flags |= 1 << 11;
			break;
		}
	}

	local_at = w->offset;
	put32(head, 0x04034b50);
	put16(head + 4, 20);
	put16(head + 6, flags);
	put16(head + 8, method);
	put16(head + 10, DOS_TIME);
	put16(head + 12, DOS_DATE);
	put32(head + 14, crc);
	put32(head + 18, (guint32)data_length);
	put32(head + 22, (guint32)length);
	put16(head + 26, (guint)name_length);
	put16(head + 28, 0);
	if (!emit(w, head, sizeof(head)) || !emit(w, (const guint8 *)name, name_length) ||
	    !emit(w, data, data_length))
		return FALSE;

	put32(central, 0x02014b50);
	put16(central + 4, 20);
	put16(central + 6, 20);
	put16(central + 8, flags);
	put16(central + 10, method);
	put16(central + 12, DOS_TIME);
	put16(central + 14, DOS_DATE);
	put32(central + 16, crc);
	put32(central + 20, (guint32)data_length);
	put32(central + 24, (guint32)length);
	put16(central + 28, (guint)name_length);
	put16(central + 30, 0);
	put16(central + 32, 0);
	put16(central + 34, 0);
	put16(central + 36, 0);
	put32(central + 38, 0);
	put32(central + 42, (guint32)local_at);
	g_byte_array_append(w->directory, central, sizeof(central));
	g_byte_array_append(w->directory, (const guint8 *)name, (guint)name_length);
	g_hash_table_add(w->names, g_strdup(name));
	w->entries++;
	return TRUE;
}

gboolean
axis_book_zip_writer_finish(AxisBookZipWriter *w)
{
	guint8 end[22];
	guint64 directory_at = w->offset;

	if (w->state != AXIS_BOOK_ZIP_WRITE_OK)
		return FALSE;
	if (w->finished)
		return TRUE;
	if (w->entries == 0) {
		fail(w, AXIS_BOOK_ZIP_WRITE_BOUND, 0, "there is no entry");
		return FALSE;
	}
	if (!emit(w, w->directory->data, w->directory->len))
		return FALSE;
	put32(end, 0x06054b50);
	put16(end + 4, 0);
	put16(end + 6, 0);
	put16(end + 8, w->entries);
	put16(end + 10, w->entries);
	put32(end + 12, w->directory->len);
	put32(end + 16, (guint32)directory_at);
	put16(end + 20, 0);
	if (!emit(w, end, sizeof(end)))
		return FALSE;
	if (w->fd >= 0 && fsync(w->fd) != 0 && errno != EINVAL && errno != EROFS) {
		fail(w, AXIS_BOOK_ZIP_WRITE_IO, errno, "the output could not be flushed");
		return FALSE;
	}
	w->finished = TRUE;
	return TRUE;
}

AxisBookZipWriteState
axis_book_zip_writer_state(const AxisBookZipWriter *w)
{
	return w->state;
}

int
axis_book_zip_writer_errno(const AxisBookZipWriter *w)
{
	return w->state == AXIS_BOOK_ZIP_WRITE_IO ? w->error : 0;
}

const gchar *
axis_book_zip_writer_problem(const AxisBookZipWriter *w)
{
	return w->problem;
}

guint
axis_book_zip_writer_entries(const AxisBookZipWriter *w)
{
	return w->entries;
}

GByteArray *
axis_book_zip_writer_steal(AxisBookZipWriter *w)
{
	GByteArray *out;

	if (w->fd >= 0 || !w->finished)
		return NULL;
	out = w->memory;
	w->memory = NULL;
	return out;
}

void
axis_book_zip_writer_free(AxisBookZipWriter *w)
{
	if (w == NULL)
		return;
	if (w->memory != NULL)
		g_byte_array_unref(w->memory);
	g_byte_array_unref(w->directory);
	g_hash_table_unref(w->names);
	g_free(w);
}
