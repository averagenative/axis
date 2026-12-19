/*
 * axis-book-epub.c - the container of an EPUB or a KEPUB, read within
 * bounds (see axis-book-epub.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "import/axis-book-epub.h"

#include <errno.h>
#include <gio/gio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef AxisBookSource Source;

/* @length bytes at @offset, all of them inside the file. */
static gboolean
read_exact(
	const Source *src,
	guint64       offset,
	guint8       *buffer,
	gsize         length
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

typedef struct
{
	gchar   *name;
	guint16  flags;
	guint16  method;
	guint32  packed;
	guint32  size;
	guint32  offset;
	guint    index;	/* its place in the directory */
} ZipEntry;

typedef struct
{
	GPtrArray  *entries;	/* ZipEntry */
	GHashTable *by_name;	/* (borrowed) */
} Zip;

static void
zip_entry_free(ZipEntry *entry)
{
	g_free(entry->name);
	g_free(entry);
}

static void
zip_clear(Zip *zip)
{
	g_clear_pointer(&zip->by_name, g_hash_table_unref);
	g_clear_pointer(&zip->entries, g_ptr_array_unref);
}

/* Whether an entry's name stays inside the archive: not absolute, no drive,
 * no ".." component (with '/' or '\' between components). */
static gboolean
name_inside(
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

/* The directory of the ZIP @src: %AXIS_BOOK_FILE_OK, or why not with
 * *@problem. */
static AxisBookFileState
zip_open(
	const Source  *src,
	Zip           *zip,
	const gchar  **problem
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
	dir = g_malloc(MAX(dir_size, 1));
	if (!read_exact(src, dir_at, dir, dir_size)) {
		*problem = "its ZIP directory could not be read";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	zip->entries = g_ptr_array_new_with_free_func((GDestroyNotify)zip_entry_free);
	zip->by_name = g_hash_table_new(g_str_hash, g_str_equal);
	p = 0;
	for (i = 0; i < total; i++) {
		ZipEntry *entry;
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
		if (!name_inside((const gchar *)dir + p + 46, n)) {
			*problem = "an entry's name leads out of the archive (an absolute name or \"..\")";
			return AXIS_BOOK_FILE_UNREADABLE;
		}
		entry = g_new0(ZipEntry, 1);
		entry->name = g_strndup((const gchar *)dir + p + 46, n);
		entry->flags = le16(dir + p + 8);
		entry->method = le16(dir + p + 10);
		entry->packed = le32(dir + p + 20);
		entry->size = le32(dir + p + 24);
		entry->offset = le32(dir + p + 42);
		entry->index = zip->entries->len;
		g_ptr_array_add(zip->entries, entry);
		if (g_hash_table_contains(zip->by_name, entry->name)) {
			*problem = "two of its entries have one name";
			return AXIS_BOOK_FILE_UNREADABLE;
		}
		g_hash_table_insert(zip->by_name, entry->name, entry);
		if ((guint64)entry->offset + 30 > src->size || (guint64)entry->packed > src->size) {
			*problem = "an entry of its ZIP directory points outside the file";
			return AXIS_BOOK_FILE_UNREADABLE;
		}
		p += 46 + (gsize)n + extra + comment;
	}
	return AXIS_BOOK_FILE_OK;
}

/* The entry named @name in any case, or %NULL. */
static const ZipEntry *
zip_find_any_case(
	const Zip   *zip,
	const gchar *name
){
	guint i;

	for (i = 0; i < zip->entries->len; i++) {
		const ZipEntry *entry = g_ptr_array_index(zip->entries, i);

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
static AxisBookFileState
zip_data_at(
	const Source    *src,
	const ZipEntry  *entry,
	guint64         *data_at,
	const gchar    **problem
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
static AxisBookFileState
zip_read_head(
	const Source    *src,
	const ZipEntry  *entry,
	gsize            want,
	guint8         **bytes,
	gsize           *length,
	const gchar    **problem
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
	state = zip_data_at(src, entry, &data_at, problem);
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
static AxisBookFileState
zip_read(
	const Source    *src,
	const ZipEntry  *entry,
	gsize            max,
	gchar          **bytes,
	gsize           *length,
	const gchar    **problem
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
	state = zip_data_at(src, entry, &data_at, problem);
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

/* ── EPUB ───────────────────────────────────────────────────────── */

static AxisXmlLimits
xml_limits(
	gsize    length,
	gboolean decoded
){
	AxisXmlLimits limits;

	memset(&limits, 0, sizeof(limits));
	limits.max_bytes = MAX(length, 1);
	limits.max_depth = 32;
	limits.max_attributes = 32;
	limits.max_elements = 50000;
	limits.encoding_handled = decoded;
	return limits;
}

/* For container.xml and the package document, which open() decoded when
 * they were written in ISO-8859-1 or windows-1252 (or are ASCII). */
AxisXmlLimits
axis_book_epub_xml_limits(gsize length)
{
	return xml_limits(length, TRUE);
}

/* Whether @name is an XML EncName ([A-Za-z][A-Za-z0-9._-]*) of at most 40
 * bytes: only then is it named in a problem. */
static gboolean
is_enc_name(
	const gchar *name,
	gsize        length
){
	gsize i;

	if (length == 0 || length > 40 || !g_ascii_isalpha(name[0]))
		return FALSE;
	for (i = 1; i < length; i++) {
		if (!g_ascii_isalnum(name[i]) && name[i] != '.' && name[i] != '_' && name[i] != '-')
			return FALSE;
	}
	return TRUE;
}

/* A text for the problem of a refused encoding: it holds a name only when
 * the name is an EncName. */
static __thread gchar encoding_problem[200];

/*
 * Makes a document of container.xml or of the package a document the XML
 * reader reads: one declared ISO-8859-1 or windows-1252 with a byte at or
 * above 0x80 is decoded into UTF-8 by a fixed table (no iconv, no locale),
 * its 1 MiB bound already applied to *@bytes; one of only ASCII is left as
 * it is, since it is the same in UTF-8; any other encoding is refused,
 * named.  *@decoded says whether *@bytes was changed.
 */
AxisBookFileState
axis_book_epub_decode_declared(
	const gchar   *what,
	gchar        **bytes,
	gsize         *length,
	gboolean      *decoded,
	const gchar  **problem
){
	gsize at = 0;
	gsize n = 0;
	gsize i;
	gboolean high = FALSE;
	AxisXmlSingleByte kind;
	g_autofree gchar *name = NULL;
	GString *out;

	*decoded = FALSE;
	if (*length >= 2 && (memcmp(*bytes, "\xfe\xff", 2) == 0 || memcmp(*bytes, "\xff\xfe", 2) == 0)) {
		g_snprintf(encoding_problem, sizeof(encoding_problem),
		           "its %s is written in UTF-16, an encoding that Axis does not read", what);
		*problem = encoding_problem;
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	if (!axis_xml_declared_encoding(*bytes, *length, &at, &n))
		return AXIS_BOOK_FILE_OK;
	name = g_strndup(*bytes + at, n);
	kind = axis_xml_single_byte_name(name);
	if (kind == AXIS_XML_SINGLE_BYTE_NONE) {
		if (g_ascii_strcasecmp(name, "utf-8") != 0 && g_ascii_strcasecmp(name, "utf8") != 0 &&
		    g_ascii_strcasecmp(name, "us-ascii") != 0 && g_ascii_strcasecmp(name, "ascii") != 0) {
			if (is_enc_name(name, n))
				g_snprintf(encoding_problem, sizeof(encoding_problem),
				           "its %s is written in %s, an encoding that Axis does not read", what, name);
			else
				g_snprintf(encoding_problem, sizeof(encoding_problem),
				           "its %s is written in an encoding Axis does not know", what);
			*problem = encoding_problem;
			return AXIS_BOOK_FILE_UNREADABLE;
		}
		return AXIS_BOOK_FILE_OK;
	}
	for (i = 0; i < *length; i++) {
		if ((guchar)(*bytes)[i] >= 0x80) {
			high = TRUE;
			break;
		}
	}
	if (!high)
		return AXIS_BOOK_FILE_OK;
	if (*length >= 3 && memcmp(*bytes, "\xef\xbb\xbf", 3) == 0) {
		g_snprintf(encoding_problem, sizeof(encoding_problem),
		           "its %s begins with a UTF-8 byte order mark and says it is written in %s", what, name);
		*problem = encoding_problem;
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	out = g_string_sized_new(*length + *length / 2 + 1);
	for (i = 0; i < *length; i++) {
		guchar c = (guchar)(*bytes)[i];
		gunichar u = c;

		if (c >= 0x80 && c < 0xA0 && kind == AXIS_XML_SINGLE_BYTE_CP1252) {
			u = axis_xml_windows_1252(c);
			if (u == 0xfffd) {
				g_string_free(out, TRUE);
				g_snprintf(encoding_problem, sizeof(encoding_problem),
				           "its %s says windows-1252 and holds a byte (0x%02X) that windows-1252 does not have", what, c);
				*problem = encoding_problem;
				return AXIS_BOOK_FILE_UNREADABLE;
			}
		}
		g_string_append_unichar(out, u);
	}
	g_free(*bytes);
	*length = out->len;
	*bytes = g_string_free(out, FALSE);
	*decoded = TRUE;
	return AXIS_BOOK_FILE_OK;
}

/* Whether META-INF/encryption.xml encrypts more than fonts. */
static AxisBookFileState
read_encryption(
	const gchar  *xml,
	gsize         length,
	const gchar **problem
){
	AxisXmlLimits limits = xml_limits(length, TRUE);
	g_autoptr(AxisXmlReader) reader = axis_xml_reader_new(xml, length, &limits);
	AxisXmlEvent event;
	gboolean other = FALSE;

	while ((event = axis_xml_reader_next(reader)) != AXIS_XML_DONE && event != AXIS_XML_ERROR) {
		const gchar *algorithm;

		if (event != AXIS_XML_START || strcmp(axis_xml_local_name(axis_xml_reader_name(reader)), "EncryptionMethod") != 0)
			continue;
		algorithm = axis_xml_reader_attribute(reader, "Algorithm");
		if (g_strcmp0(algorithm, "http://www.idpf.org/2008/embedding") != 0 &&
		    g_strcmp0(algorithm, "http://ns.adobe.com/pdf/enc#RC") != 0)
			other = TRUE;
	}
	if (event == AXIS_XML_ERROR) {
		*problem = "its META-INF/encryption.xml is not XML Axis reads: a document type declaration or an entity, "
			"which Axis never reads, or broken XML";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	if (other) {
		*problem = "its META-INF/encryption.xml encrypts its content, not only its fonts: it is locked by DRM";
		return AXIS_BOOK_FILE_LOCKED;
	}
	return AXIS_BOOK_FILE_OK;
}

/* The package document's name in META-INF/container.xml (%NULL: none). */
static AxisBookFileState
read_container(
	const gchar   *xml,
	gsize          length,
	gchar        **path,
	const gchar  **problem
){
	AxisXmlLimits limits = axis_book_epub_xml_limits(length);
	g_autoptr(AxisXmlReader) reader = axis_xml_reader_new(xml, length, &limits);
	g_autofree gchar *first = NULL;
	g_autofree gchar *package = NULL;
	AxisXmlEvent event;

	*path = NULL;
	while ((event = axis_xml_reader_next(reader)) != AXIS_XML_DONE && event != AXIS_XML_ERROR) {
		const gchar *full;
		const gchar *type;

		if (event != AXIS_XML_START || strcmp(axis_xml_local_name(axis_xml_reader_name(reader)), "rootfile") != 0)
			continue;
		full = axis_xml_reader_attribute(reader, "full-path");
		type = axis_xml_reader_attribute(reader, "media-type");
		if (full == NULL || full[0] == '\0')
			continue;
		if (first == NULL)
			first = g_strdup(full);
		if (package == NULL && g_strcmp0(type, "application/oebps-package+xml") == 0)
			package = g_strdup(full);
	}
	if (event == AXIS_XML_ERROR) {
		*problem = "its META-INF/container.xml is not XML Axis reads: a document type declaration or an entity, "
			"which Axis never reads, or broken XML";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	*path = package != NULL ? g_steal_pointer(&package) : g_steal_pointer(&first);
	if (*path == NULL) {
		*problem = "its META-INF/container.xml names no package document";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	return AXIS_BOOK_FILE_OK;
}
/* ── The container ──────────────────────────────────────────────── */

struct _AxisBookEpub
{
	gint           refs;
	Zip            zip;
	gchar         *package_name;
	gchar         *package;	/* the package document, NUL-ended */
	gsize          package_length;
	gboolean       package_decoded;	/* it was decoded from ISO-8859-1 or windows-1252 */
	gboolean       structure_read;
	GPtrArray     *items;	/* AxisBookEpubItem */
	GHashTable    *item_by_name;	/* entry's name (borrowed) -> index + 1 */
	GArray        *spine;	/* AxisBookEpubSpine */
	gint           nav;
	gint           ncx;
	gboolean       pre_paginated;
	gpointer       data;
	GDestroyNotify free_data;
};

static void
item_free(AxisBookEpubItem *item)
{
	g_free(item->id);
	g_free(item->name);
	g_free(item->media_type);
	g_free(item->properties);
	g_free(item);
}

AxisBookEpub *
axis_book_epub_ref(AxisBookEpub *self)
{
	g_return_val_if_fail(self != NULL, NULL);
	g_atomic_int_inc(&self->refs);
	return self;
}

void
axis_book_epub_unref(AxisBookEpub *self)
{
	if (self == NULL || !g_atomic_int_dec_and_test(&self->refs))
		return;
	if (self->free_data != NULL && self->data != NULL)
		self->free_data(self->data);
	zip_clear(&self->zip);
	g_free(self->package_name);
	g_free(self->package);
	g_clear_pointer(&self->item_by_name, g_hash_table_unref);
	g_clear_pointer(&self->items, g_ptr_array_unref);
	g_clear_pointer(&self->spine, g_array_unref);
	g_free(self);
}

AxisBookFileState
axis_book_epub_open(
	const AxisBookSource  *src,
	AxisBookEpub         **epub,
	const gchar          **problem
){
	static const gchar *const marks[] = { "META-INF/rights.xml", "META-INF/license.lcpl", "META-INF/sinf.xml", NULL };
	static const gchar *const mark_problems[] = {
		"it holds META-INF/rights.xml, the mark of Adobe's DRM: it is locked",
		"it holds META-INF/license.lcpl, the mark of Readium LCP: it is locked",
		"it holds META-INF/sinf.xml, the mark of Apple's DRM: it is locked"
	};
	g_autoptr(AxisBookEpub) self = g_new0(AxisBookEpub, 1);
	const ZipEntry *entry;
	g_autofree gchar *bytes = NULL;
	gsize length = 0;
	gboolean decoded = FALSE;
	AxisBookFileState state;
	guint i;

	*epub = NULL;
	self->refs = 1;
	self->nav = -1;
	self->ncx = -1;
	state = zip_open(src, &self->zip, problem);
	if (state != AXIS_BOOK_FILE_OK)
		return state;
	/* Its "mimetype" says what it is, wherever it is in the directory and
	 * stored or deflated (zip_open() refused a second one of that name);
	 * the archive still begins at byte 0 with a local file header, and the
	 * directory names an entry that begins there, so that no byte comes
	 * before the first entry. */
	entry = g_hash_table_lookup(self->zip.by_name, "mimetype");
	if (entry == NULL) {
		*problem = "it has no entry named \"mimetype\": it is a ZIP archive, not an EPUB";
		return AXIS_BOOK_FILE_NOT_FORMAT;
	}
	for (i = 0; i < self->zip.entries->len; i++) {
		if (((const ZipEntry *)g_ptr_array_index(self->zip.entries, i))->offset == 0)
			break;
	}
	if (i == self->zip.entries->len) {
		*problem = "its ZIP directory names no entry at the start of the file: bytes come before its first entry";
		return AXIS_BOOK_FILE_NOT_FORMAT;
	}
	{
		guint64 first_data = 0;

		/* The entry at byte 0 is checked like any other: its local header
		 * must be the one its directory entry names. */
		state = zip_data_at(src, g_ptr_array_index(self->zip.entries, i), &first_data, problem);
		if (state != AXIS_BOOK_FILE_OK)
			return state;
	}
	state = zip_read(src, entry, 64, &bytes, &length, problem);
	if (state != AXIS_BOOK_FILE_OK)
		return state;
	while (length > 0 && g_ascii_isspace(bytes[length - 1]))
		length--;
	if (length != strlen("application/epub+zip") || memcmp(bytes, "application/epub+zip", length) != 0) {
		*problem = "its \"mimetype\" does not say application/epub+zip: it is not an EPUB";
		return AXIS_BOOK_FILE_NOT_FORMAT;
	}
	g_clear_pointer(&bytes, g_free);
	/* The marks of DRM. */
	for (i = 0; marks[i] != NULL; i++) {
		if (zip_find_any_case(&self->zip, marks[i]) != NULL) {
			*problem = mark_problems[i];
			return AXIS_BOOK_FILE_LOCKED;
		}
	}
	entry = zip_find_any_case(&self->zip, "META-INF/encryption.xml");
	if (entry != NULL) {
		state = zip_read(src, entry, AXIS_BOOK_FILE_MAX_XML, &bytes, &length, problem);
		if (state == AXIS_BOOK_FILE_OK)
			state = axis_book_epub_decode_declared("META-INF/encryption.xml", &bytes, &length, &decoded, problem);
		if (state == AXIS_BOOK_FILE_OK)
			state = read_encryption(bytes, length, problem);
		g_clear_pointer(&bytes, g_free);
		if (state != AXIS_BOOK_FILE_OK)
			return state;
	}
	/* Where its package document is. */
	entry = g_hash_table_lookup(self->zip.by_name, "META-INF/container.xml");
	if (entry == NULL) {
		*problem = "it has no META-INF/container.xml, which names its package document";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	state = zip_read(src, entry, AXIS_BOOK_FILE_MAX_XML, &bytes, &length, problem);
	if (state == AXIS_BOOK_FILE_OK)
		state = axis_book_epub_decode_declared("META-INF/container.xml", &bytes, &length, &decoded, problem);
	if (state == AXIS_BOOK_FILE_OK)
		state = read_container(bytes, length, &self->package_name, problem);
	g_clear_pointer(&bytes, g_free);
	if (state == AXIS_BOOK_FILE_OK && !name_inside(self->package_name, strlen(self->package_name))) {
		state = AXIS_BOOK_FILE_UNREADABLE;
		*problem = "its package document's name leads out of the archive";
	}
	if (state == AXIS_BOOK_FILE_OK && (entry = g_hash_table_lookup(self->zip.by_name, self->package_name)) == NULL) {
		state = AXIS_BOOK_FILE_UNREADABLE;
		*problem = "the package document its META-INF/container.xml names is not in it";
	}
	if (state == AXIS_BOOK_FILE_OK)
		state = zip_read(src, entry, AXIS_BOOK_FILE_MAX_XML, &self->package, &self->package_length, problem);
	if (state == AXIS_BOOK_FILE_OK)
		state = axis_book_epub_decode_declared("package document", &self->package, &self->package_length,
		                        &self->package_decoded, problem);
	if (state != AXIS_BOOK_FILE_OK)
		return state;
	*epub = g_steal_pointer(&self);
	return AXIS_BOOK_FILE_OK;
}

const gchar *
axis_book_epub_get_package(
	AxisBookEpub *self,
	gsize        *length
){
	*length = self->package_length;
	return self->package;
}

gboolean
axis_book_epub_get_package_decoded(AxisBookEpub *self)
{
	return self->package_decoded;
}

const gchar *
axis_book_epub_get_package_name(AxisBookEpub *self)
{
	return self->package_name;
}

/* ── Addresses ──────────────────────────────────────────────────── */

gboolean
axis_book_epub_resolve(
	const gchar  *base,
	const gchar  *path,
	gsize         length,
	gchar       **name
){
	g_autoptr(GString) decoded = g_string_new(NULL);
	g_autoptr(GPtrArray) parts = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GString) joined = g_string_new(NULL);
	const gchar *slash;
	gsize start;
	gsize i;

	*name = NULL;
	if (base == NULL)
		return FALSE;
	if (length == 0) {
		*name = g_strdup(base);
		return TRUE;
	}
	if (path[0] == '/' || length > AXIS_BOOK_EPUB_MAX_PATH * 3)
		return FALSE;
	for (i = 0; i < length; i++) {
		if (path[i] == '%') {
			gint high = i + 2 < length ? g_ascii_xdigit_value(path[i + 1]) : -1;
			gint low = i + 2 < length ? g_ascii_xdigit_value(path[i + 2]) : -1;

			if (high < 0 || low < 0)
				return FALSE;
			g_string_append_c(decoded, (gchar)(high * 16 + low));
			i += 2;
		} else {
			g_string_append_c(decoded, path[i]);
		}
	}
	if (memchr(decoded->str, '\0', decoded->len) != NULL || !g_utf8_validate(decoded->str, (gssize)decoded->len, NULL))
		return FALSE;
	/* The folder of the document that holds it. */
	slash = strrchr(base, '/');
	if (slash != NULL) {
		gchar **folders = g_strsplit_set(base, "/", -1);
		guint k;

		for (k = 0; folders[k] != NULL && folders[k + 1] != NULL; k++)
			g_ptr_array_add(parts, g_strdup(folders[k]));
		g_strfreev(folders);
	}
	start = 0;
	for (i = 0; i <= decoded->len; i++) {
		if (i < decoded->len && decoded->str[i] != '/')
			continue;
		if (i == start)
			return FALSE;	/* an empty segment */
		if (i - start == 1 && decoded->str[start] == '.') {
			/* dropped */
		} else if (i - start == 2 && decoded->str[start] == '.' && decoded->str[start + 1] == '.') {
			if (parts->len == 0)
				return FALSE;
			g_ptr_array_set_size(parts, parts->len - 1);
		} else {
			g_ptr_array_add(parts, g_strndup(decoded->str + start, i - start));
		}
		start = i + 1;
	}
	if (parts->len == 0)
		return FALSE;
	for (i = 0; i < parts->len; i++) {
		if (i > 0)
			g_string_append_c(joined, '/');
		g_string_append(joined, g_ptr_array_index(parts, i));
	}
	if (joined->len > AXIS_BOOK_EPUB_MAX_PATH)
		return FALSE;
	*name = g_string_free(g_steal_pointer(&joined), FALSE);
	return TRUE;
}

/* ── The structure ──────────────────────────────────────────────── */

/* Whether the space-separated @list holds @word. */
static gboolean
has_word(
	const gchar *list,
	const gchar *word
){
	gsize n = strlen(word);
	const gchar *p = list;

	while (p != NULL && *p != '\0') {
		const gchar *end;

		while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
			p++;
		end = p;
		while (*end != '\0' && *end != ' ' && *end != '\t' && *end != '\n' && *end != '\r')
			end++;
		if ((gsize)(end - p) == n && memcmp(p, word, n) == 0)
			return TRUE;
		p = end;
	}
	return FALSE;
}

/* A media type as compared: lower case, without parameters or spaces. */
static gchar *
media_type_of(const gchar *value)
{
	const gchar *semi;
	g_autofree gchar *bare = NULL;

	if (value == NULL)
		return g_strdup("");
	semi = strchr(value, ';');
	bare = g_strstrip(g_strndup(value, semi != NULL ? (gsize)(semi - value) : strlen(value)));
	return g_ascii_strdown(bare, -1);
}

AxisBookFileState
axis_book_epub_read_structure(
	AxisBookEpub  *self,
	const gchar  **problem
){
	AxisXmlLimits limits = axis_book_epub_xml_limits(self->package_length);
	g_autoptr(AxisXmlReader) reader = axis_xml_reader_new(self->package, self->package_length, &limits);
	g_autoptr(GHashTable) by_id = g_hash_table_new(g_str_hash, g_str_equal);	/* borrowed -> index + 1 */
	g_autoptr(GPtrArray) idrefs = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GArray) linear = g_array_new(FALSE, FALSE, sizeof(gboolean));
	g_autoptr(GString) text = g_string_new(NULL);
	g_autofree gchar *toc = NULL;
	guint manifest = 0;	/* the depth of <manifest>, 0 outside */
	guint spine = 0;
	guint layout = 0;	/* the depth of <meta property="rendition:layout"> */
	AxisXmlEvent event;
	guint i;

	if (self->structure_read)
		return AXIS_BOOK_FILE_OK;
	self->items = g_ptr_array_new_with_free_func((GDestroyNotify)item_free);
	self->item_by_name = g_hash_table_new(g_str_hash, g_str_equal);
	self->spine = g_array_new(FALSE, FALSE, sizeof(AxisBookEpubSpine));
	while ((event = axis_xml_reader_next(reader)) != AXIS_XML_DONE && event != AXIS_XML_ERROR) {
		guint depth = axis_xml_reader_depth(reader);
		const gchar *local;

		if (event == AXIS_XML_TEXT) {
			gsize n = 0;
			const gchar *t = axis_xml_reader_text(reader, &n);

			if (layout > 0 && text->len + n <= 64)
				g_string_append_len(text, t, (gssize)n);
			continue;
		}
		local = axis_xml_local_name(axis_xml_reader_name(reader));
		if (event == AXIS_XML_END) {
			if (depth == manifest)
				manifest = 0;
			if (depth == spine)
				spine = 0;
			if (layout > 0 && depth == layout) {
				g_strstrip(text->str);
				if (strcmp(text->str, "pre-paginated") == 0)
					self->pre_paginated = TRUE;
				layout = 0;
			}
			continue;
		}
		if (manifest == 0 && spine == 0 && strcmp(local, "manifest") == 0) {
			manifest = depth;
		} else if (manifest == 0 && spine == 0 && strcmp(local, "spine") == 0) {
			spine = depth;
			g_free(toc);
			toc = g_strdup(axis_xml_reader_attribute(reader, "toc"));
		} else if (manifest > 0 && depth == manifest + 1 && strcmp(local, "item") == 0) {
			const gchar *id = axis_xml_reader_attribute(reader, "id");
			const gchar *href = axis_xml_reader_attribute(reader, "href");
			AxisBookEpubItem *item;
			const gchar *hash;

			if (id == NULL || href == NULL || g_hash_table_contains(by_id, id))
				continue;
			if (self->items->len >= AXIS_BOOK_EPUB_MAX_MANIFEST) {
				*problem = "its manifest has more items than Axis reads";
				return AXIS_BOOK_FILE_UNREADABLE;
			}
			item = g_new0(AxisBookEpubItem, 1);
			item->id = g_strdup(id);
			item->media_type = media_type_of(axis_xml_reader_attribute(reader, "media-type"));
			item->properties = g_strdup(axis_xml_reader_attribute(reader, "properties") != NULL ?
				axis_xml_reader_attribute(reader, "properties") : "");
			item->entry = -1;
			hash = strchr(href, '#');
			/* An address outside the book names no entry. */
			if (strchr(href, ':') == NULL && strchr(href, '?') == NULL && !g_str_has_prefix(href, "//") &&
			    axis_book_epub_resolve(self->package_name, href, hash != NULL ? (gsize)(hash - href) : strlen(href),
			        &item->name)) {
				const ZipEntry *entry = g_hash_table_lookup(self->zip.by_name, item->name);

				if (entry != NULL)
					item->entry = (gint)entry->index;
			}
			g_ptr_array_add(self->items, item);
			g_hash_table_insert(by_id, item->id, GUINT_TO_POINTER(self->items->len));
			if (item->name != NULL && !g_hash_table_contains(self->item_by_name, item->name))
				g_hash_table_insert(self->item_by_name, item->name, GUINT_TO_POINTER(self->items->len));
			if (self->nav < 0 && has_word(item->properties, "nav"))
				self->nav = (gint)self->items->len - 1;
		} else if (spine > 0 && depth == spine + 1 && strcmp(local, "itemref") == 0) {
			const gchar *idref = axis_xml_reader_attribute(reader, "idref");
			gboolean is_linear = g_strcmp0(axis_xml_reader_attribute(reader, "linear"), "no") != 0;

			if (idref == NULL)
				continue;
			if (idrefs->len >= AXIS_BOOK_EPUB_MAX_SPINE) {
				*problem = "its spine has more items than Axis reads";
				return AXIS_BOOK_FILE_UNREADABLE;
			}
			g_ptr_array_add(idrefs, g_strdup(idref));
			g_array_append_val(linear, is_linear);
		} else if (manifest == 0 && spine == 0 && layout == 0 && strcmp(local, "meta") == 0 &&
		           g_strcmp0(axis_xml_reader_attribute(reader, "property"), "rendition:layout") == 0 &&
		           axis_xml_reader_attribute(reader, "refines") == NULL) {
			layout = depth;
			g_string_truncate(text, 0);
		}
	}
	if (event == AXIS_XML_ERROR) {
		*problem = "its package document is not XML Axis reads: a document type declaration or an entity, which Axis "
			"never reads, or broken XML";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	for (i = 0; i < idrefs->len; i++) {
		guint index = GPOINTER_TO_UINT(g_hash_table_lookup(by_id, g_ptr_array_index(idrefs, i)));
		AxisBookEpubSpine one;

		if (index == 0)
			continue;
		one.item = index - 1;
		one.linear = g_array_index(linear, gboolean, i);
		g_array_append_val(self->spine, one);
	}
	if (toc != NULL) {
		guint index = GPOINTER_TO_UINT(g_hash_table_lookup(by_id, toc));

		if (index > 0)
			self->ncx = (gint)index - 1;
	}
	self->structure_read = TRUE;
	return AXIS_BOOK_FILE_OK;
}

guint
axis_book_epub_get_n_items(AxisBookEpub *self)
{
	return self->items != NULL ? self->items->len : 0;
}

const AxisBookEpubItem *
axis_book_epub_get_item(
	AxisBookEpub *self,
	guint         index
){
	if (self->items == NULL || index >= self->items->len)
		return NULL;
	return g_ptr_array_index(self->items, index);
}

gint
axis_book_epub_find_item(
	AxisBookEpub *self,
	const gchar  *name
){
	if (self->item_by_name == NULL || name == NULL)
		return -1;
	return (gint)GPOINTER_TO_UINT(g_hash_table_lookup(self->item_by_name, name)) - 1;
}

guint
axis_book_epub_get_n_spine(AxisBookEpub *self)
{
	return self->spine != NULL ? self->spine->len : 0;
}

const AxisBookEpubSpine *
axis_book_epub_get_spine(
	AxisBookEpub *self,
	guint         index
){
	if (self->spine == NULL || index >= self->spine->len)
		return NULL;
	return &g_array_index(self->spine, AxisBookEpubSpine, index);
}

gint
axis_book_epub_spine_of_item(
	AxisBookEpub *self,
	guint         item
){
	guint i;

	for (i = 0; self->spine != NULL && i < self->spine->len; i++) {
		if (g_array_index(self->spine, AxisBookEpubSpine, i).item == item)
			return (gint)i;
	}
	return -1;
}

gint
axis_book_epub_get_nav(AxisBookEpub *self)
{
	return self->nav;
}

gint
axis_book_epub_get_ncx(AxisBookEpub *self)
{
	return self->ncx;
}

gboolean
axis_book_epub_get_pre_paginated(AxisBookEpub *self)
{
	return self->pre_paginated;
}

guint32
axis_book_epub_get_item_size(
	AxisBookEpub *self,
	guint         item
){
	const AxisBookEpubItem *it = axis_book_epub_get_item(self, item);

	if (it == NULL || it->entry < 0)
		return 0;
	return ((const ZipEntry *)g_ptr_array_index(self->zip.entries, (guint)it->entry))->size;
}

AxisBookFileState
axis_book_epub_read_item(
	AxisBookEpub          *self,
	const AxisBookSource  *src,
	guint                  item,
	gsize                  max,
	gchar                **bytes,
	gsize                 *length,
	const gchar          **problem
){
	const AxisBookEpubItem *it = axis_book_epub_get_item(self, item);

	*bytes = NULL;
	*length = 0;
	if (it == NULL || it->entry < 0) {
		*problem = "the part of the book it names is not in its file";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	return zip_read(src, g_ptr_array_index(self->zip.entries, (guint)it->entry), max, bytes, length, problem);
}

AxisBookFileState
axis_book_epub_read_item_head(
	AxisBookEpub          *self,
	const AxisBookSource  *src,
	guint                  item,
	gsize                  want,
	guint8               **bytes,
	gsize                 *length,
	const gchar          **problem
){
	const AxisBookEpubItem *it = axis_book_epub_get_item(self, item);

	*bytes = NULL;
	*length = 0;
	if (it == NULL || it->entry < 0) {
		*problem = "the part of the book it names is not in its file";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	return zip_read_head(src, g_ptr_array_index(self->zip.entries, (guint)it->entry), want, bytes, length, problem);
}

gpointer
axis_book_epub_get_data(AxisBookEpub *self)
{
	return self->data;
}

/* ── The container kept in memory ───────────────────────────────── */

typedef struct
{
	dev_t         dev;
	ino_t         ino;
	off_t         size;
	gint64        ctime_s;
	glong         ctime_ns;
	gint64        mtime_s;
	glong         mtime_ns;
} Identity;

typedef struct
{
	Identity      identity;
	AxisBookEpub *epub;
	gint64        used_us;
} Kept;

struct _AxisBookEpubCache
{
	GMutex              lock;
	Kept                kept[AXIS_BOOK_EPUB_CACHE_FILES];
	guint               reads;
	AxisBookEpubPrepare prepare;
	GDestroyNotify      free_data;
	gpointer            user_data;
};

AxisBookEpubCache *
axis_book_epub_cache_new(
	AxisBookEpubPrepare prepare,
	GDestroyNotify      free_data,
	gpointer            user_data
){
	AxisBookEpubCache *self = g_new0(AxisBookEpubCache, 1);

	g_mutex_init(&self->lock);
	self->prepare = prepare;
	self->free_data = free_data;
	self->user_data = user_data;
	return self;
}

void
axis_book_epub_cache_free(AxisBookEpubCache *self)
{
	guint i;

	if (self == NULL)
		return;
	for (i = 0; i < AXIS_BOOK_EPUB_CACHE_FILES; i++)
		g_clear_pointer(&self->kept[i].epub, axis_book_epub_unref);
	g_mutex_clear(&self->lock);
	g_free(self);
}

static gboolean
same_identity(
	const Identity *a,
	const Identity *b
){
	return a->dev == b->dev && a->ino == b->ino && a->size == b->size && a->ctime_s == b->ctime_s &&
		a->ctime_ns == b->ctime_ns && a->mtime_s == b->mtime_s && a->mtime_ns == b->mtime_ns;
}

AxisBookEpub *
axis_book_epub_cache_open(
	AxisBookEpubCache  *self,
	gint                fd,
	gint64              now_us,
	AxisBookFileState  *state,
	const gchar       **problem
){
	struct stat st;
	Identity identity;
	AxisBookSource src;
	g_autoptr(AxisBookEpub) epub = NULL;
	guint i;
	guint oldest = 0;

	*state = AXIS_BOOK_FILE_UNREADABLE;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		*problem = "its file could not be read";
		return NULL;
	}
	memset(&identity, 0, sizeof(identity));
	identity.dev = st.st_dev;
	identity.ino = st.st_ino;
	identity.size = st.st_size;
	identity.ctime_s = (gint64)st.st_ctim.tv_sec;
	identity.ctime_ns = st.st_ctim.tv_nsec;
	identity.mtime_s = (gint64)st.st_mtim.tv_sec;
	identity.mtime_ns = st.st_mtim.tv_nsec;
	g_mutex_lock(&self->lock);
	for (i = 0; i < AXIS_BOOK_EPUB_CACHE_FILES; i++) {
		Kept *k = &self->kept[i];

		/* Unused for the idle time: dropped. */
		if (k->epub != NULL && now_us - k->used_us >= AXIS_BOOK_EPUB_CACHE_IDLE_US)
			g_clear_pointer(&k->epub, axis_book_epub_unref);
		if (k->epub != NULL && same_identity(&k->identity, &identity)) {
			k->used_us = now_us;
			epub = axis_book_epub_ref(k->epub);
			g_mutex_unlock(&self->lock);
			*state = AXIS_BOOK_FILE_OK;
			return g_steal_pointer(&epub);
		}
	}
	self->reads++;
	g_mutex_unlock(&self->lock);

	/* Read now, outside the lock. */
	axis_book_source_init_fd(&src, fd, (guint64)st.st_size);
	*state = axis_book_epub_open(&src, &epub, problem);
	if (*state == AXIS_BOOK_FILE_OK)
		*state = axis_book_epub_read_structure(epub, problem);
	if (*state == AXIS_BOOK_FILE_OK && self->prepare != NULL) {
		epub->data = self->prepare(epub, &src, state, problem, self->user_data);
		epub->free_data = self->free_data;
	}
	if (*state != AXIS_BOOK_FILE_OK)
		return NULL;

	g_mutex_lock(&self->lock);
	for (i = 0; i < AXIS_BOOK_EPUB_CACHE_FILES; i++) {
		if (self->kept[i].epub == NULL) {
			oldest = i;
			break;
		}
		if (self->kept[i].used_us < self->kept[oldest].used_us)
			oldest = i;
	}
	g_clear_pointer(&self->kept[oldest].epub, axis_book_epub_unref);
	self->kept[oldest].identity = identity;
	self->kept[oldest].epub = axis_book_epub_ref(epub);
	self->kept[oldest].used_us = now_us;
	g_mutex_unlock(&self->lock);
	return g_steal_pointer(&epub);
}

guint
axis_book_epub_cache_get_reads(AxisBookEpubCache *self)
{
	guint reads;

	g_mutex_lock(&self->lock);
	reads = self->reads;
	g_mutex_unlock(&self->lock);
	return reads;
}
