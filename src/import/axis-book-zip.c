/*
 * axis-book-zip.c - a ZIP archive's directory, and one entry inflated,
 * within bounds (see axis-book-zip.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "import/axis-book-zip.h"

#include <errno.h>
#include <gio/gio.h>
#include <string.h>
#include <unistd.h>

/* @length bytes at @offset, all of them inside the file. */
static gboolean
read_exact(
	const AxisBookSource *src,
	guint64               offset,
	guint8               *buffer,
	gsize                 length
){
	gsize done = 0;

	if (offset > src->size || (guint64)length > src->size - offset)
		return FALSE;
	while (done < length) {
		gssize n = src->read_at(src->data, offset + done, buffer + done, length - done);

		if (n <= 0)
			return FALSE;
		done += (gsize)n;
	}
	return TRUE;
}

static guint16
le16(const guint8 *p)
{
	return (guint16)(p[0] | (p[1] << 8));
}

static guint32
le32(const guint8 *p)
{
	return (guint32)p[0] | ((guint32)p[1] << 8) | ((guint32)p[2] << 16) | ((guint32)p[3] << 24);
}

/* ── Sources ────────────────────────────────────────────────────── */

static gssize
fd_read_at(
	gpointer  data,
	guint64   offset,
	guint8   *buffer,
	gsize     length
){
	gint fd = GPOINTER_TO_INT(data);
	gssize n;

	do
		n = pread(fd, buffer, length, (off_t)offset);
	while (n < 0 && errno == EINTR);
	return n;
}

void
axis_book_source_init_fd(
	AxisBookSource *src,
	gint            fd,
	guint64         size
){
	src->size = size;
	src->read_at = fd_read_at;
	src->data = GINT_TO_POINTER(fd);
}

static gssize
memory_read_at(
	gpointer  data,
	guint64   offset,
	guint8   *buffer,
	gsize     length
){
	const AxisBookMemorySource *m = data;
	gsize n;

	if (offset >= m->length)
		return 0;
	n = (gsize)MIN((guint64)length, m->length - offset);
	memcpy(buffer, m->bytes + offset, n);
	return (gssize)n;
}

void
axis_book_source_init_memory(
	AxisBookMemorySource *src,
	const guint8         *bytes,
	gsize                 length
){
	src->bytes = bytes;
	src->length = length;
	src->source.size = length;
	src->source.read_at = memory_read_at;
	src->source.data = src;
}

/* ── ZIP ────────────────────────────────────────────────────────── */

static void
zip_entry_free(AxisBookZipEntry *entry)
{
	g_free(entry->name);
	g_free(entry);
}

void
axis_book_zip_clear(AxisBookZip *zip)
{
	g_clear_pointer(&zip->by_name, g_tree_unref);
	g_clear_pointer(&zip->entries, g_ptr_array_unref);
}

/* Whether an entry's name stays inside the archive: not absolute, no drive,
 * no ".." component (with '/' or '\' between components). */
gboolean
axis_book_zip_name_inside(
	const gchar *name,
	gsize        length
){
	gsize start = 0;
	gsize i;

	if (length == 0 || name[0] == '/' || name[0] == '\\' || (length >= 2 && name[1] == ':'))
		return FALSE;
	for (i = 0; i <= length; i++) {
		if (i == length || name[i] == '/' || name[i] == '\\') {
			if (i - start == 2 && name[start] == '.' && name[start + 1] == '.')
				return FALSE;
			start = i + 1;
		}
	}
	return TRUE;
}

/* The directory of the ZIP @src, of at most @max_entries entries: %AXIS_BOOK_FILE_OK,
 * or why not with *@problem. */
AxisBookFileState
axis_book_zip_open(
	const AxisBookSource  *src,
	guint                  max_entries,
	AxisBookZip           *zip,
	const gchar          **problem
){
	guint8 head[4];
	g_autofree guint8 *tail = NULL;
	g_autofree guint8 *dir = NULL;
	gsize tail_len;
	guint64 tail_at;
	gssize eocd = -1;
	guint32 total;
	guint32 dir_size;
	guint32 dir_at;
	gsize p;
	guint i;

	memset(zip, 0, sizeof(*zip));
	if (src->size < 22 || !read_exact(src, 0, head, 4) || memcmp(head, "PK\003\004", 4) != 0) {
		*problem = "it is not a ZIP archive, which an EPUB is";
		return AXIS_BOOK_FILE_NOT_FORMAT;
	}
	tail_len = (gsize)MIN(src->size, (guint64)(22 + 65535));
	tail_at = src->size - tail_len;
	tail = g_malloc(tail_len);
	if (!read_exact(src, tail_at, tail, tail_len)) {
		*problem = "it could not be read to its end";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	for (p = tail_len - 22 + 1; p > 0; p--) {
		if (le32(tail + p - 1) == 0x06054b50 && p - 1 + 22 + le16(tail + p - 1 + 20) <= tail_len) {
			eocd = (gssize)(p - 1);
			break;
		}
	}
	if (eocd < 0) {
		*problem = "its ZIP directory is missing: it may be cut short";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	total = le16(tail + eocd + 10);
	dir_size = le32(tail + eocd + 12);
	dir_at = le32(tail + eocd + 16);
	if (le16(tail + eocd + 4) != 0 || le16(tail + eocd + 6) != 0 || le16(tail + eocd + 8) != total) {
		*problem = "it is a ZIP archive in several parts, which Axis does not read";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	if (total == 0xffff || dir_size == 0xffffffff || dir_at == 0xffffffff) {
		*problem = "it is a ZIP64 archive, which Axis does not read for a book";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	if (total == 0 || total > AXIS_BOOK_FILE_MAX_ENTRIES || dir_size > AXIS_BOOK_FILE_MAX_DIRECTORY ||
	    (guint64)dir_at + dir_size > tail_at + (guint64)eocd) {
		*problem = "its ZIP directory is out of bounds";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	/* Before the directory is read: what the caller does not take is never
	 * worked through. */
	if (total > max_entries) {
		*problem = AXIS_BOOK_ZIP_TOO_MANY;
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	dir = g_malloc(MAX(dir_size, 1));
	if (!read_exact(src, dir_at, dir, dir_size)) {
		*problem = "its ZIP directory could not be read";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	zip->entries = g_ptr_array_new_with_free_func((GDestroyNotify)zip_entry_free);
	/* Ordered by strcmp, not hashed: a stranger chooses the names, and a hash
	 * that they make collide costs seconds. */
	zip->by_name = g_tree_new((GCompareFunc)strcmp);
	p = 0;
	for (i = 0; i < total; i++) {
		AxisBookZipEntry *entry;
		guint16 n;
		guint16 extra;
		guint16 comment;

		if (p + 46 > dir_size || le32(dir + p) != 0x02014b50) {
			*problem = "its ZIP directory is broken";
			return AXIS_BOOK_FILE_UNREADABLE;
		}
		n = le16(dir + p + 28);
		extra = le16(dir + p + 30);
		comment = le16(dir + p + 32);
		if (p + 46 + (gsize)n + extra + comment > dir_size || n == 0 || memchr(dir + p + 46, '\0', n) != NULL) {
			*problem = "its ZIP directory is broken";
			return AXIS_BOOK_FILE_UNREADABLE;
		}
		if (!axis_book_zip_name_inside((const gchar *)dir + p + 46, n)) {
			*problem = "an entry's name leads out of the archive (an absolute name or \"..\")";
			return AXIS_BOOK_FILE_UNREADABLE;
		}
		entry = g_new0(AxisBookZipEntry, 1);
		entry->name = g_strndup((const gchar *)dir + p + 46, n);
		entry->flags = le16(dir + p + 8);
		entry->method = le16(dir + p + 10);
		entry->packed = le32(dir + p + 20);
		entry->size = le32(dir + p + 24);
		entry->offset = le32(dir + p + 42);
		entry->index = zip->entries->len;
		g_ptr_array_add(zip->entries, entry);
		if (g_tree_lookup(zip->by_name, entry->name) != NULL) {
			*problem = "two of its entries have one name";
			return AXIS_BOOK_FILE_UNREADABLE;
		}
		g_tree_insert(zip->by_name, entry->name, entry);
		if ((guint64)entry->offset + 30 > src->size || (guint64)entry->packed > src->size) {
			*problem = "an entry of its ZIP directory points outside the file";
			return AXIS_BOOK_FILE_UNREADABLE;
		}
		p += 46 + (gsize)n + extra + comment;
	}
	return AXIS_BOOK_FILE_OK;
}

/* The entry named @name in any case, or %NULL. */
const AxisBookZipEntry *
axis_book_zip_find_any_case(
	const AxisBookZip *zip,
	const gchar       *name
){
	guint i;

	for (i = 0; i < zip->entries->len; i++) {
		const AxisBookZipEntry *entry = g_ptr_array_index(zip->entries, i);

		if (g_ascii_strcasecmp(entry->name, name) == 0)
			return entry;
	}
	return NULL;
}

/* Inflates @packed (raw deflate) into exactly @size bytes. */
static AxisBookFileState
inflate_raw(
	const guint8  *packed,
	gsize          packed_len,
	gsize          size,
	guint8       **out,
	const gchar  **problem
){
	g_autoptr(GConverter) conv = G_CONVERTER(g_zlib_decompressor_new(G_ZLIB_COMPRESSOR_FORMAT_RAW));
	/* One byte more than it may be: a stream that would go past it is
	 * stopped there. */
	gsize cap = size + 1;
	g_autofree guint8 *buffer = g_malloc(cap);
	gsize in_done = 0;
	gsize out_len = 0;

	for (;;) {
		g_autoptr(GError) local = NULL;
		gsize read = 0;
		gsize written = 0;
		GConverterResult r;

		if (out_len >= cap) {
			*problem = "an entry would inflate past the bound";
			return AXIS_BOOK_FILE_UNREADABLE;
		}
		r = g_converter_convert(conv, packed + in_done, packed_len - in_done, buffer + out_len, cap - out_len,
			G_CONVERTER_INPUT_AT_END, &read, &written, &local);
		if (r == G_CONVERTER_ERROR) {
			if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NO_SPACE)) {
				*problem = "an entry would inflate past the bound";
				return AXIS_BOOK_FILE_UNREADABLE;
			}
			*problem = "an entry's packed data is broken or cut short";
			return AXIS_BOOK_FILE_UNREADABLE;
		}
		in_done += read;
		out_len += written;
		if (out_len > size) {
			*problem = "an entry would inflate past the bound";
			return AXIS_BOOK_FILE_UNREADABLE;
		}
		if (r == G_CONVERTER_FINISHED)
			break;
		if (read == 0 && written == 0) {
			*problem = "an entry's packed data is broken or cut short";
			return AXIS_BOOK_FILE_UNREADABLE;
		}
	}
	if (out_len != size) {
		*problem = "an entry is shorter than its ZIP directory says";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	*out = g_steal_pointer(&buffer);
	return AXIS_BOOK_FILE_OK;
}

/* Where @entry's packed data begins, after its local header is checked
 * against the directory. */
AxisBookFileState
axis_book_zip_data_at(
	const AxisBookSource    *src,
	const AxisBookZipEntry  *entry,
	guint64                 *data_at,
	const gchar            **problem
){
	guint8 local[30];
	guint16 n;

	if ((entry->flags & 1) != 0) {
		*problem = "an entry is encrypted by the ZIP archive itself";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	if (entry->packed > AXIS_BOOK_FILE_MAX_PACKED) {
		*problem = "an entry would inflate past the bound";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	if (!read_exact(src, entry->offset, local, sizeof(local)) || le32(local) != 0x04034b50) {
		*problem = "an entry of its ZIP directory points at nothing";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	n = le16(local + 26);
	*data_at = (guint64)entry->offset + 30 + n + le16(local + 28);
	if (n != strlen(entry->name) || *data_at > src->size || (guint64)entry->packed > src->size - *data_at) {
		*problem = "its ZIP directory and its entries disagree";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	{
		g_autofree guint8 *name = g_malloc(MAX(n, 1));

		if (!read_exact(src, (guint64)entry->offset + 30, name, n) || memcmp(name, entry->name, n) != 0) {
			*problem = "its ZIP directory and its entries disagree";
			return AXIS_BOOK_FILE_UNREADABLE;
		}
	}
	return AXIS_BOOK_FILE_OK;
}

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
){
	g_autoptr(GConverter) conv = NULL;
	g_autofree guint8 *out = NULL;
	g_autofree guint8 *piece = NULL;
	guint64 data_at = 0;
	guint64 in_at = 0;
	gsize out_len = 0;
	gsize cap;
	AxisBookFileState state;

	*bytes = NULL;
	*length = 0;
	state = axis_book_zip_data_at(src, entry, &data_at, problem);
	if (state != AXIS_BOOK_FILE_OK)
		return state;
	cap = MIN(want, (gsize)entry->size);
	out = g_malloc(cap + 1);
	if (entry->method == 0) {
		if (entry->packed != entry->size || !read_exact(src, data_at, out, cap)) {
			*problem = "an entry could not be read";
			return AXIS_BOOK_FILE_UNREADABLE;
		}
		*length = cap;
		*bytes = g_steal_pointer(&out);
		return AXIS_BOOK_FILE_OK;
	}
	if (entry->method != 8) {
		*problem = "an entry is packed in a way Axis does not read";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	conv = G_CONVERTER(g_zlib_decompressor_new(G_ZLIB_COMPRESSOR_FORMAT_RAW));
	piece = g_malloc(64 * 1024);
	while (out_len < cap) {
		gsize in_len = (gsize)MIN((guint64)64 * 1024, entry->packed - in_at);
		gsize in_done = 0;
		gboolean last = in_at + in_len >= entry->packed;

		if (in_len > 0 && !read_exact(src, data_at + in_at, piece, in_len)) {
			*problem = "an entry could not be read";
			return AXIS_BOOK_FILE_UNREADABLE;
		}
		in_at += in_len;
		for (;;) {
			g_autoptr(GError) local = NULL;
			gsize read = 0;
			gsize written = 0;
			GConverterResult r;

			r = g_converter_convert(conv, piece + in_done, in_len - in_done, out + out_len, cap - out_len,
				last ? G_CONVERTER_INPUT_AT_END : G_CONVERTER_NO_FLAGS, &read, &written, &local);
			if (r == G_CONVERTER_ERROR) {
				/* Its first bytes are all that is wanted: a full buffer is
				 * where it stops. */
				if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NO_SPACE) && out_len == cap)
					break;
				if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_PARTIAL_INPUT) && !last)
					break;
				*problem = "an entry's packed data is broken or cut short";
				return AXIS_BOOK_FILE_UNREADABLE;
			}
			in_done += read;
			out_len += written;
			if (r == G_CONVERTER_FINISHED || out_len >= cap)
				goto done;
			if (in_done >= in_len)
				break;
			if (read == 0 && written == 0) {
				*problem = "an entry's packed data is broken or cut short";
				return AXIS_BOOK_FILE_UNREADABLE;
			}
		}
		if (last) {
			*problem = "an entry's packed data is broken or cut short";
			return AXIS_BOOK_FILE_UNREADABLE;
		}
	}
done:
	*length = out_len;
	*bytes = g_steal_pointer(&out);
	return AXIS_BOOK_FILE_OK;
}

/* The bytes of @entry, read through @src, at most @max of them inflated,
 * NUL-ended. */
AxisBookFileState
axis_book_zip_read(
	const AxisBookSource    *src,
	const AxisBookZipEntry  *entry,
	gsize                    max,
	gchar                  **bytes,
	gsize                   *length,
	const gchar            **problem
){
	g_autofree guint8 *packed = NULL;
	guint8 *out = NULL;
	guint64 data_at = 0;
	AxisBookFileState state;

	*bytes = NULL;
	*length = 0;
	if ((entry->flags & 1) == 0 && entry->size > max) {
		*problem = "an entry would inflate past the bound";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	state = axis_book_zip_data_at(src, entry, &data_at, problem);
	if (state != AXIS_BOOK_FILE_OK)
		return state;
	packed = g_malloc((gsize)entry->packed + 1);
	if (!read_exact(src, data_at, packed, entry->packed)) {
		*problem = "an entry could not be read";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	if (entry->method == 0) {
		if (entry->packed != entry->size) {
			*problem = "its ZIP directory and its entries disagree";
			return AXIS_BOOK_FILE_UNREADABLE;
		}
		out = g_steal_pointer(&packed);
	} else if (entry->method == 8) {
		state = inflate_raw(packed, entry->packed, entry->size, &out, problem);
		if (state != AXIS_BOOK_FILE_OK)
			return state;
	} else {
		*problem = "an entry is packed in a way Axis does not read";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	*bytes = g_realloc(out, (gsize)entry->size + 1);
	(*bytes)[entry->size] = '\0';
	*length = entry->size;
	return AXIS_BOOK_FILE_OK;
}
