/*
 * axis-book-file.c - what a downloaded book file says of itself, read
 * within bounds (see axis-book-file.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "import/axis-book-file.h"

#include <errno.h>
#include <gio/gio.h>
#include <string.h>
#include <unistd.h>

#include "indexer/axis-indexer-xml.h"

typedef struct
{
	guint64             size;
	AxisBookFileReadAt  read_at;
	gpointer            data;
} Source;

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

static guint16
be16(const guint8 *p)
{
	return (guint16)((p[0] << 8) | p[1]);
}

static guint32
be32(const guint8 *p)
{
	return ((guint32)p[0] << 24) | ((guint32)p[1] << 16) | ((guint32)p[2] << 8) | (guint32)p[3];
}

/* Where @needle is in @hay, or -1. */
static gssize
find(
	const guint8 *hay,
	gsize         length,
	const gchar  *needle
){
	gsize n = strlen(needle);
	gsize i;

	for (i = 0; n > 0 && i + n <= length; i++) {
		if (hay[i] == (guint8)needle[0] && memcmp(hay + i, needle, n) == 0)
			return (gssize)i;
	}
	return -1;
}

/* ── The result ─────────────────────────────────────────────────── */

void
axis_book_file_free(AxisBookFile *file)
{
	if (file == NULL)
		return;
	g_free(file->title);
	g_clear_pointer(&file->authors, g_ptr_array_unref);
	g_free(file->language);
	g_clear_pointer(&file->isbns, g_ptr_array_unref);
	g_free(file);
}

static AxisBookFile *
file_new(AxisBookFormat format)
{
	AxisBookFile *file = g_new0(AxisBookFile, 1);

	file->format = format;
	file->state = AXIS_BOOK_FILE_OK;
	file->authors = g_ptr_array_new_with_free_func(g_free);
	file->isbns = g_ptr_array_new_with_free_func(g_free);
	return file;
}

/* Not read: nothing of what was read is kept. */
static void
refuse(
	AxisBookFile      *file,
	AxisBookFileState  state,
	const gchar       *problem
){
	file->state = state;
	file->problem = problem;
	g_clear_pointer(&file->title, g_free);
	g_clear_pointer(&file->language, g_free);
	g_ptr_array_set_size(file->authors, 0);
	g_ptr_array_set_size(file->isbns, 0);
}

/* A text the file states, as one line of valid UTF-8 of at most
 * AXIS_BOOK_FILE_MAX_TEXT bytes, or %NULL when nothing is left. */
static gchar *
text_of(
	const gchar *bytes,
	gsize        length
){
	g_autofree gchar *valid = g_utf8_make_valid(bytes, (gssize)MIN(length, (gsize)AXIS_BOOK_FILE_MAX_TEXT * 4));
	GString *out = g_string_new(NULL);
	const gchar *p;
	gboolean space = FALSE;

	for (p = valid; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (g_unichar_isspace(c) || g_unichar_iscntrl(c) || c == 0x200e || c == 0x200f ||
		    (c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069)) {
			space = out->len > 0;
			continue;
		}
		/* (A character takes at most 4 bytes, and the space before it 1.) */
		if (out->len + 5 > AXIS_BOOK_FILE_MAX_TEXT)
			break;
		if (space)
			g_string_append_c(out, ' ');
		space = FALSE;
		g_string_append_unichar(out, c);
	}
	if (out->len == 0) {
		g_string_free(out, TRUE);
		return NULL;
	}
	return g_string_free(out, FALSE);
}

static gboolean
isbn10_valid(const gchar *d)
{
	guint sum = 0;
	guint i;

	for (i = 0; i < 10; i++)
		sum += (10 - i) * (guint)(d[i] == 'X' ? 10 : d[i] - '0');
	return sum % 11 == 0;
}

static gboolean
isbn13_valid(const gchar *d)
{
	guint sum = 0;
	guint i;

	for (i = 0; i < 13; i++)
		sum += (i % 2 == 0 ? 1 : 3) * (guint)(d[i] - '0');
	return sum % 10 == 0;
}

gchar *
axis_book_file_isbn(const gchar *text)
{
	gchar digits[14];
	const gchar *p;
	guint n = 0;
	gboolean x = FALSE;

	if (text == NULL)
		return NULL;
	p = text;
	while (*p == ' ')
		p++;
	if (g_ascii_strncasecmp(p, "urn:isbn:", 9) == 0)
		p += 9;
	else if (g_ascii_strncasecmp(p, "isbn:", 5) == 0 || g_ascii_strncasecmp(p, "isbn ", 5) == 0)
		p += 5;
	for (; *p != '\0'; p++) {
		if (*p == '-' || *p == ' ')
			continue;
		/* (Nothing after an X: it is the check digit of an ISBN-10.) */
		if (n >= 13 || x)
			return NULL;
		if (g_ascii_isdigit(*p)) {
			digits[n++] = *p;
		} else if ((*p == 'X' || *p == 'x') && n == 9) {
			digits[n++] = 'X';
			x = TRUE;
		} else {
			return NULL;
		}
	}
	digits[n] = '\0';
	/* An X only as the last of ten characters; an ISBN-13 is thirteen digits. */
	if (x && n != 10)
		return NULL;
	if (n == 10 && isbn10_valid(digits)) {
		gchar thirteen[14];
		guint sum = 0;
		guint i;

		memcpy(thirteen, "978", 3);
		memcpy(thirteen + 3, digits, 9);
		for (i = 0; i < 12; i++)
			sum += (i % 2 == 0 ? 1 : 3) * (guint)(thirteen[i] - '0');
		thirteen[12] = (gchar)('0' + (10 - sum % 10) % 10);
		thirteen[13] = '\0';
		return g_strdup(thirteen);
	}
	if (n == 13 && (strncmp(digits, "978", 3) == 0 || strncmp(digits, "979", 3) == 0) && isbn13_valid(digits))
		return g_strdup(digits);
	return NULL;
}

static void
add_isbn(
	AxisBookFile *file,
	const gchar  *text
){
	gchar *isbn = axis_book_file_isbn(text);
	guint i;

	if (isbn == NULL)
		return;
	for (i = 0; i < file->isbns->len; i++) {
		if (strcmp(g_ptr_array_index(file->isbns, i), isbn) == 0) {
			g_free(isbn);
			return;
		}
	}
	if (file->isbns->len < AXIS_BOOK_FILE_MAX_ISBNS)
		g_ptr_array_add(file->isbns, isbn);
	else
		g_free(isbn);
}

static void
add_author(
	AxisBookFile *file,
	gchar        *name
){
	guint i;

	if (name == NULL)
		return;
	for (i = 0; i < file->authors->len; i++) {
		if (strcmp(g_ptr_array_index(file->authors, i), name) == 0) {
			g_free(name);
			return;
		}
	}
	if (file->authors->len < AXIS_BOOK_FILE_MAX_AUTHORS)
		g_ptr_array_add(file->authors, name);
	else
		g_free(name);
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
} ZipEntry;

typedef struct
{
	const Source *src;
	GPtrArray    *entries;	/* ZipEntry */
	GHashTable   *by_name;	/* (borrowed) */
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
	zip->src = src;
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

/* The bytes of @entry, at most @max of them inflated, NUL-ended. */
static AxisBookFileState
zip_read(
	const Zip       *zip,
	const ZipEntry  *entry,
	gsize            max,
	gchar          **bytes,
	gsize           *length,
	const gchar    **problem
){
	guint8 local[30];
	g_autofree guint8 *packed = NULL;
	guint8 *out = NULL;
	guint64 data_at;
	guint16 n;
	AxisBookFileState state;

	*bytes = NULL;
	*length = 0;
	if ((entry->flags & 1) != 0) {
		*problem = "an entry is encrypted by the ZIP archive itself";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	if (entry->size > max || entry->packed > AXIS_BOOK_FILE_MAX_PACKED) {
		*problem = "an entry would inflate past the bound";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	if (!read_exact(zip->src, entry->offset, local, sizeof(local)) || le32(local) != 0x04034b50) {
		*problem = "an entry of its ZIP directory points at nothing";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	n = le16(local + 26);
	data_at = (guint64)entry->offset + 30 + n + le16(local + 28);
	if (n != strlen(entry->name) || data_at > zip->src->size || (guint64)entry->packed > zip->src->size - data_at) {
		*problem = "its ZIP directory and its entries disagree";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	{
		g_autofree guint8 *name = g_malloc(MAX(n, 1));

		if (!read_exact(zip->src, (guint64)entry->offset + 30, name, n) || memcmp(name, entry->name, n) != 0) {
			*problem = "its ZIP directory and its entries disagree";
			return AXIS_BOOK_FILE_UNREADABLE;
		}
	}
	packed = g_malloc((gsize)entry->packed + 1);
	if (!read_exact(zip->src, data_at, packed, entry->packed)) {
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
xml_limits(gsize length)
{
	AxisXmlLimits limits;

	memset(&limits, 0, sizeof(limits));
	limits.max_bytes = MAX(length, 1);
	limits.max_depth = 32;
	limits.max_attributes = 32;
	limits.max_elements = 50000;
	return limits;
}

/* Whether META-INF/encryption.xml encrypts more than fonts. */
static AxisBookFileState
read_encryption(
	const gchar  *xml,
	gsize         length,
	const gchar **problem
){
	AxisXmlLimits limits = xml_limits(length);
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
	AxisXmlLimits limits = xml_limits(length);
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

typedef struct
{
	gchar *name;
	gchar *id;
	gchar *role;	/* as its element says */
} Creator;

static void
creator_free(Creator *c)
{
	g_free(c->name);
	g_free(c->id);
	g_free(c->role);
	g_free(c);
}

/* The package document's metadata into @file. */
static AxisBookFileState
read_package(
	const gchar   *xml,
	gsize          length,
	AxisBookFile  *file,
	const gchar  **problem
){
	AxisXmlLimits limits = xml_limits(length);
	g_autoptr(AxisXmlReader) reader = axis_xml_reader_new(xml, length, &limits);
	g_autoptr(GPtrArray) creators = g_ptr_array_new_with_free_func((GDestroyNotify)creator_free);
	g_autoptr(GHashTable) roles = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	g_autoptr(GString) text = g_string_new(NULL);
	g_autofree gchar *what = NULL;	/* the element whose text is read */
	g_autofree gchar *what_id = NULL;
	g_autofree gchar *what_role = NULL;
	g_autofree gchar *refines = NULL;
	guint metadata = 0;	/* the depth of <metadata>, 0 outside */
	guint at = 0;	/* the depth of the element read */
	AxisXmlEvent event;
	guint i;

	while ((event = axis_xml_reader_next(reader)) != AXIS_XML_DONE && event != AXIS_XML_ERROR) {
		guint depth = axis_xml_reader_depth(reader);
		const gchar *local;

		if (event == AXIS_XML_TEXT) {
			gsize n = 0;
			const gchar *t = axis_xml_reader_text(reader, &n);

			if (at > 0 && text->len + n <= (gsize)AXIS_BOOK_FILE_MAX_TEXT * 4)
				g_string_append_len(text, t, (gssize)n);
			continue;
		}
		local = axis_xml_local_name(axis_xml_reader_name(reader));
		if (event == AXIS_XML_START) {
			if (metadata == 0 && strcmp(local, "metadata") == 0) {
				metadata = depth;
			} else if (metadata > 0 && at == 0 && depth == metadata + 1 &&
			           (strcmp(local, "title") == 0 || strcmp(local, "creator") == 0 || strcmp(local, "language") == 0 ||
			            strcmp(local, "identifier") == 0 || strcmp(local, "meta") == 0)) {
				const gchar *property = axis_xml_reader_attribute(reader, "property");

				/* EPUB 3's role of a creator: <meta refines="#id"
				 * property="role">aut</meta>. */
				if (strcmp(local, "meta") == 0 && (g_strcmp0(property, "role") != 0 ||
				        axis_xml_reader_attribute(reader, "refines") == NULL))
					continue;
				at = depth;
				g_string_truncate(text, 0);
				g_free(what);
				what = g_strdup(local);
				g_free(what_id);
				what_id = g_strdup(axis_xml_reader_attribute(reader, "id"));
				g_free(what_role);
				what_role = g_strdup(axis_xml_reader_attribute(reader, "role"));
				g_free(refines);
				refines = g_strdup(axis_xml_reader_attribute(reader, "refines"));
			}
			continue;
		}
		/* An end. */
		if (at > 0 && depth == at) {
			gchar *value = text_of(text->str, text->len);

			if (strcmp(what, "title") == 0 && file->title == NULL) {
				file->title = value;
			} else if (strcmp(what, "language") == 0 && file->language == NULL) {
				file->language = value;
			} else if (strcmp(what, "identifier") == 0) {
				add_isbn(file, value);
				g_free(value);
			} else if (strcmp(what, "creator") == 0 && value != NULL && creators->len < AXIS_BOOK_FILE_MAX_AUTHORS * 2) {
				Creator *c = g_new0(Creator, 1);

				c->name = value;
				c->id = g_strdup(what_id);
				c->role = g_strdup(what_role);
				g_ptr_array_add(creators, c);
			} else if (strcmp(what, "meta") == 0 && refines != NULL && refines[0] == '#' && value != NULL &&
			           g_hash_table_size(roles) < 200) {
				g_hash_table_replace(roles, g_strdup(refines + 1), value);
			} else {
				g_free(value);
			}
			at = 0;
		} else if (metadata > 0 && depth == metadata) {
			metadata = 0;
		}
	}
	if (event == AXIS_XML_ERROR) {
		*problem = "its package document is not XML Axis reads: a document type declaration or an entity, which Axis "
			"never reads, or broken XML";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	/* The authors: a creator whose role is not given, or is "aut". */
	for (i = 0; i < creators->len; i++) {
		Creator *c = g_ptr_array_index(creators, i);
		const gchar *role = c->role != NULL ? c->role : c->id != NULL ? g_hash_table_lookup(roles, c->id) : NULL;

		if (role == NULL || g_ascii_strcasecmp(role, "aut") == 0)
			add_author(file, g_steal_pointer(&c->name));
	}
	return AXIS_BOOK_FILE_OK;
}

static void
read_epub(
	const Source *src,
	AxisBookFile *file
){
	static const gchar *const marks[] = { "META-INF/rights.xml", "META-INF/license.lcpl", "META-INF/sinf.xml", NULL };
	static const gchar *const mark_problems[] = {
		"it holds META-INF/rights.xml, the mark of Adobe's DRM: it is locked",
		"it holds META-INF/license.lcpl, the mark of Readium LCP: it is locked",
		"it holds META-INF/sinf.xml, the mark of Apple's DRM: it is locked"
	};
	Zip zip;
	const ZipEntry *entry;
	const gchar *problem = NULL;
	g_autofree gchar *bytes = NULL;
	g_autofree gchar *package = NULL;
	gsize length = 0;
	AxisBookFileState state;
	guint i;

	state = zip_open(src, &zip, &problem);
	if (state != AXIS_BOOK_FILE_OK) {
		refuse(file, state, problem);
		zip_clear(&zip);
		return;
	}
	/* Its first entry says what it is. */
	entry = g_hash_table_lookup(zip.by_name, "mimetype");
	if (entry == NULL || entry->offset != 0) {
		refuse(file, AXIS_BOOK_FILE_NOT_FORMAT, "its first entry is not \"mimetype\": it is a ZIP archive, not an EPUB");
		zip_clear(&zip);
		return;
	}
	state = zip_read(&zip, entry, 64, &bytes, &length, &problem);
	if (state != AXIS_BOOK_FILE_OK) {
		refuse(file, state, problem);
		zip_clear(&zip);
		return;
	}
	while (length > 0 && g_ascii_isspace(bytes[length - 1]))
		length--;
	if (length != strlen("application/epub+zip") || memcmp(bytes, "application/epub+zip", length) != 0) {
		refuse(file, AXIS_BOOK_FILE_NOT_FORMAT, "its \"mimetype\" does not say application/epub+zip: it is not an "
			"EPUB");
		zip_clear(&zip);
		return;
	}
	g_clear_pointer(&bytes, g_free);
	/* The marks of DRM. */
	for (i = 0; marks[i] != NULL; i++) {
		if (zip_find_any_case(&zip, marks[i]) != NULL) {
			refuse(file, AXIS_BOOK_FILE_LOCKED, mark_problems[i]);
			zip_clear(&zip);
			return;
		}
	}
	entry = zip_find_any_case(&zip, "META-INF/encryption.xml");
	if (entry != NULL) {
		state = zip_read(&zip, entry, AXIS_BOOK_FILE_MAX_XML, &bytes, &length, &problem);
		if (state == AXIS_BOOK_FILE_OK)
			state = read_encryption(bytes, length, &problem);
		g_clear_pointer(&bytes, g_free);
		if (state != AXIS_BOOK_FILE_OK) {
			refuse(file, state, problem);
			zip_clear(&zip);
			return;
		}
	}
	/* What it says of itself. */
	entry = g_hash_table_lookup(zip.by_name, "META-INF/container.xml");
	if (entry == NULL) {
		refuse(file, AXIS_BOOK_FILE_UNREADABLE, "it has no META-INF/container.xml, which names its package document");
		zip_clear(&zip);
		return;
	}
	state = zip_read(&zip, entry, AXIS_BOOK_FILE_MAX_XML, &bytes, &length, &problem);
	if (state == AXIS_BOOK_FILE_OK)
		state = read_container(bytes, length, &package, &problem);
	g_clear_pointer(&bytes, g_free);
	if (state == AXIS_BOOK_FILE_OK && !name_inside(package, strlen(package))) {
		state = AXIS_BOOK_FILE_UNREADABLE;
		problem = "its package document's name leads out of the archive";
	}
	if (state == AXIS_BOOK_FILE_OK && (entry = g_hash_table_lookup(zip.by_name, package)) == NULL) {
		state = AXIS_BOOK_FILE_UNREADABLE;
		problem = "the package document its META-INF/container.xml names is not in it";
	}
	if (state == AXIS_BOOK_FILE_OK)
		state = zip_read(&zip, entry, AXIS_BOOK_FILE_MAX_XML, &bytes, &length, &problem);
	if (state == AXIS_BOOK_FILE_OK)
		state = read_package(bytes, length, file, &problem);
	if (state != AXIS_BOOK_FILE_OK)
		refuse(file, state, problem);
	zip_clear(&zip);
}

/* ── MOBI, AZW, AZW3 ────────────────────────────────────────────── */

/* A text of the MOBI header or of an EXTH record, in its encoding. */
static gchar *
mobi_text(
	const guint8 *bytes,
	gsize         length,
	guint32       encoding
){
	g_autofree gchar *utf8 = NULL;

	length = MIN(length, (gsize)AXIS_BOOK_FILE_MAX_TEXT * 4);
	if (encoding == 65001)
		return text_of((const gchar *)bytes, length);
	utf8 = g_convert((const gchar *)bytes, (gssize)length, "UTF-8", "CP1252", NULL, NULL, NULL);
	if (utf8 == NULL)
		utf8 = g_convert((const gchar *)bytes, (gssize)length, "UTF-8", "ISO-8859-1", NULL, NULL, NULL);
	return utf8 != NULL ? text_of(utf8, strlen(utf8)) : NULL;
}

static void
read_mobi(
	const Source *src,
	AxisBookFile *file
){
	guint8 head[78];
	guint8 list[16];
	g_autofree guint8 *record = NULL;
	g_autofree gchar *full_name = NULL;
	guint64 list_end;
	guint64 first;
	guint64 end;
	gsize length;
	guint32 header;
	guint32 encoding;
	guint n;

	if (src->size >= 8 && read_exact(src, 0, head, 8) && memcmp(head, "\352DRMION\356", 8) == 0) {
		refuse(file, AXIS_BOOK_FILE_LOCKED, "it is a KFX file locked by DRM");
		return;
	}
	if (src->size >= 4 && read_exact(src, 0, head, 4) && memcmp(head, "CONT", 4) == 0) {
		refuse(file, AXIS_BOOK_FILE_NOT_FORMAT, "it is a KFX file, which Axis does not take");
		return;
	}
	if (src->size < 78 || !read_exact(src, 0, head, 78) || memcmp(head + 60, "BOOKMOBI", 8) != 0) {
		refuse(file, AXIS_BOOK_FILE_NOT_FORMAT, "it is not a Mobipocket book: it has no BOOKMOBI header");
		return;
	}
	n = be16(head + 76);
	list_end = 78 + 8 * (guint64)n;
	if (n == 0 || list_end > src->size || !read_exact(src, 78, list, n > 1 ? 16 : 8)) {
		refuse(file, AXIS_BOOK_FILE_UNREADABLE, "its record list is out of bounds");
		return;
	}
	first = be32(list);
	end = n > 1 ? be32(list + 8) : src->size;
	if (first < list_end || first >= src->size || end <= first || end > src->size) {
		refuse(file, AXIS_BOOK_FILE_UNREADABLE, "its record list points outside the file");
		return;
	}
	length = (gsize)MIN(end - first, (guint64)AXIS_BOOK_FILE_MAX_RECORD0);
	if (length < 16) {
		refuse(file, AXIS_BOOK_FILE_UNREADABLE, "its first record is too short");
		return;
	}
	record = g_malloc(length);
	if (!read_exact(src, first, record, length)) {
		refuse(file, AXIS_BOOK_FILE_UNREADABLE, "its first record could not be read");
		return;
	}
	/* The PalmDOC header's encryption field. */
	if (be16(record + 12) != 0) {
		refuse(file, AXIS_BOOK_FILE_LOCKED, "its encryption field is not 0: it is locked by DRM");
		return;
	}
	if (length < 24 || memcmp(record + 16, "MOBI", 4) != 0) {
		refuse(file, AXIS_BOOK_FILE_UNREADABLE, "it has no MOBI header");
		return;
	}
	header = be32(record + 20);
	if (header < 24 || (guint64)16 + header > length) {
		refuse(file, AXIS_BOOK_FILE_UNREADABLE, "its MOBI header is out of bounds");
		return;
	}
	encoding = be32(record + 28);
	/* The full name, when the header has it. */
	if (16 + header >= 92) {
		guint32 at = be32(record + 84);
		guint32 len = be32(record + 88);

		if (len > 0 && (guint64)at + len <= length)
			full_name = mobi_text(record + at, len, encoding);
	}
	/* EXTH. */
	if (16 + header >= 132 && (be32(record + 128) & 0x40) != 0) {
		gsize exth = 16 + header;
		gsize exth_end;
		gsize p;
		guint32 count;
		guint i;

		if (exth + 12 > length || memcmp(record + exth, "EXTH", 4) != 0) {
			refuse(file, AXIS_BOOK_FILE_UNREADABLE, "its EXTH header is missing or out of bounds");
			return;
		}
		exth_end = (gsize)MIN((guint64)exth + be32(record + exth + 4), (guint64)length);
		count = be32(record + exth + 8);
		p = exth + 12;
		for (i = 0; i < count && i < AXIS_BOOK_FILE_MAX_EXTH; i++) {
			guint32 type;
			guint32 len;
			const guint8 *data;

			if (p + 8 > exth_end) {
				refuse(file, AXIS_BOOK_FILE_UNREADABLE, "its EXTH records are out of bounds");
				return;
			}
			type = be32(record + p);
			len = be32(record + p + 4);
			if (len < 8 || (guint64)p + len > exth_end) {
				refuse(file, AXIS_BOOK_FILE_UNREADABLE, "its EXTH records are out of bounds");
				return;
			}
			data = record + p + 8;
			switch (type) {
			case 100:
				add_author(file, mobi_text(data, len - 8, encoding));
				break;
			case 503:
				if (file->title == NULL)
					file->title = mobi_text(data, len - 8, encoding);
				break;
			case 104: {
				g_autofree gchar *isbn = mobi_text(data, len - 8, encoding);

				add_isbn(file, isbn);
				break;
			}
			case 524:
				if (file->language == NULL)
					file->language = mobi_text(data, len - 8, encoding);
				break;
			default:
				break;
			}
			p += len;
		}
	}
	if (file->title == NULL)
		file->title = g_steal_pointer(&full_name);
}

/* ── PDF ────────────────────────────────────────────────────────── */

/* The header in the first 1024 bytes, the end in the last
 * AXIS_BOOK_FILE_PDF_TAIL, and an /Encrypt in either the end's trailer or
 * the first AXIS_BOOK_FILE_PDF_HEAD bytes: a linearized PDF may name it only
 * in its first-page trailer, which comes right after its first object. */
static void
read_pdf(
	const Source *src,
	AxisBookFile *file
){
	gsize head_len = (gsize)MIN(src->size, (guint64)AXIS_BOOK_FILE_PDF_HEAD);
	gsize tail_len = (gsize)MIN(src->size, (guint64)AXIS_BOOK_FILE_PDF_TAIL);
	g_autofree guint8 *head = g_malloc(MAX(head_len, 1));
	g_autofree guint8 *tail = g_malloc(MAX(tail_len, 1));

	if (src->size < 8 || !read_exact(src, 0, head, head_len) || find(head, MIN(head_len, (gsize)1024), "%PDF-") < 0) {
		refuse(file, AXIS_BOOK_FILE_NOT_FORMAT, "it does not begin as a PDF does");
		return;
	}
	if (!read_exact(src, src->size - tail_len, tail, tail_len) || find(tail, tail_len, "%%EOF") < 0) {
		refuse(file, AXIS_BOOK_FILE_UNREADABLE, "its end is missing: it may be cut short");
		return;
	}
	if (find(tail, tail_len, "/Encrypt") >= 0)
		refuse(file, AXIS_BOOK_FILE_LOCKED, "its trailer names an /Encrypt dictionary: it is locked");
	else if (find(head, head_len, "/Encrypt") >= 0)
		refuse(file, AXIS_BOOK_FILE_LOCKED, "its start names an /Encrypt dictionary (the first-page trailer of a "
			"linearized PDF): it is locked");
}

/* ── Reading ────────────────────────────────────────────────────── */

AxisBookFile *
axis_book_file_read(
	AxisBookFormat      format,
	guint64             size,
	AxisBookFileReadAt  read_at,
	gpointer            data
){
	AxisBookFile *file = file_new(format);
	Source src;

	src.size = size;
	src.read_at = read_at;
	src.data = data;
	switch (format) {
	case AXIS_BOOK_FORMAT_EPUB:
	case AXIS_BOOK_FORMAT_KEPUB:
		read_epub(&src, file);
		break;
	case AXIS_BOOK_FORMAT_MOBI:
	case AXIS_BOOK_FORMAT_AZW:
	case AXIS_BOOK_FORMAT_AZW3:
		read_mobi(&src, file);
		break;
	case AXIS_BOOK_FORMAT_PDF:
		read_pdf(&src, file);
		break;
	default:
		refuse(file, AXIS_BOOK_FILE_NOT_FORMAT, "its name states no format of a book");
		break;
	}
	return file;
}

typedef struct
{
	const guint8 *bytes;
	gsize         length;
} Memory;

static gssize
memory_read_at(
	gpointer  data,
	guint64   offset,
	guint8   *buffer,
	gsize     length
){
	const Memory *m = data;
	gsize n;

	if (offset >= m->length)
		return 0;
	n = (gsize)MIN((guint64)length, m->length - offset);
	memcpy(buffer, m->bytes + offset, n);
	return (gssize)n;
}

AxisBookFile *
axis_book_file_read_bytes(
	AxisBookFormat  format,
	const guint8   *bytes,
	gsize           length
){
	Memory m;

	m.bytes = bytes;
	m.length = length;
	return axis_book_file_read(format, length, memory_read_at, &m);
}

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

AxisBookFile *
axis_book_file_read_fd(
	AxisBookFormat  format,
	gint            fd,
	guint64         size
){
	return axis_book_file_read(format, size, fd_read_at, GINT_TO_POINTER(fd));
}

AxisBookFormat
axis_book_file_format_of_name(
	const gchar *name,
	gsize        length
){
	static const struct
	{
		const gchar    *suffix;
		AxisBookFormat  format;
	} suffixes[] = {
		{ ".kepub.epub", AXIS_BOOK_FORMAT_KEPUB }, { ".epub", AXIS_BOOK_FORMAT_EPUB },
		{ ".kepub", AXIS_BOOK_FORMAT_KEPUB }, { ".azw3", AXIS_BOOK_FORMAT_AZW3 }, { ".azw", AXIS_BOOK_FORMAT_AZW },
		{ ".mobi", AXIS_BOOK_FORMAT_MOBI }, { ".pdf", AXIS_BOOK_FORMAT_PDF }
	};
	guint i;

	if (name == NULL)
		return AXIS_BOOK_FORMAT_NONE;
	for (i = 0; i < G_N_ELEMENTS(suffixes); i++) {
		gsize n = strlen(suffixes[i].suffix);

		/* A name that is the suffix alone (".epub") is a dot-file. */
		if (length > n && g_ascii_strncasecmp(name + length - n, suffixes[i].suffix, n) == 0)
			return suffixes[i].format;
	}
	return AXIS_BOOK_FORMAT_NONE;
}

gchar *
axis_book_file_describe(const AxisBookFile *file)
{
	GString *out = g_string_new(NULL);
	guint i;

	if (file->title != NULL)
		g_string_append_printf(out, "\"%s\"", file->title);
	for (i = 0; i < file->authors->len; i++)
		g_string_append_printf(out, "%s%s", i == 0 ? (out->len > 0 ? " by " : "by ") : i + 1 == file->authors->len ?
			" and " : ", ", (const gchar *)g_ptr_array_index(file->authors, i));
	if (out->len == 0)
		g_string_append(out, "nothing of its title or authors");
	if (file->language != NULL)
		g_string_append_printf(out, ", in %s", file->language);
	for (i = 0; i < file->isbns->len; i++)
		g_string_append_printf(out, "%s%s", i == 0 ? ", ISBN " : ", ", (const gchar *)g_ptr_array_index(file->isbns, i));
	return g_string_free(out, FALSE);
}

/* ── What is kept ───────────────────────────────────────────────── */

gboolean
axis_book_file_isbn13_valid(const gchar *isbn)
{
	guint i;

	if (isbn == NULL || strlen(isbn) != 13 || (strncmp(isbn, "978", 3) != 0 && strncmp(isbn, "979", 3) != 0))
		return FALSE;
	for (i = 0; i < 13; i++) {
		if (isbn[i] < '0' || isbn[i] > '9')
			return FALSE;
	}
	return isbn13_valid(isbn);
}

/* @text as one line (text_of()), of at most @max characters, or %NULL. */
static gchar *
fit(
	const gchar *text,
	glong        max
){
	g_autofree gchar *line = NULL;
	gchar *cut;

	if (text == NULL)
		return NULL;
	line = text_of(text, strlen(text));
	if (line == NULL)
		return NULL;
	if (g_utf8_strlen(line, -1) <= max)
		return g_steal_pointer(&line);
	cut = g_utf8_substring(line, 0, max);
	g_strchomp(cut);
	if (cut[0] == '\0') {
		g_free(cut);
		return NULL;
	}
	return cut;
}

void
axis_book_file_stored(
	const AxisBookFile *file,
	AxisBookFileStored *stored
){
	guint i;

	memset(stored, 0, sizeof(*stored));
	if (file == NULL || file->state != AXIS_BOOK_FILE_OK)
		return;
	stored->title = fit(file->title, AXIS_BOOK_FILE_STORED_TITLE);
	stored->language = fit(file->language, AXIS_BOOK_FILE_STORED_LANGUAGE);
	if (file->authors != NULL && file->authors->len > 0) {
		g_autoptr(GString) joined = g_string_new(NULL);

		for (i = 0; i < file->authors->len; i++) {
			g_autofree gchar *name = fit(g_ptr_array_index(file->authors, i), AXIS_BOOK_FILE_STORED_AUTHORS);

			if (name != NULL)
				g_string_append_printf(joined, "%s%s", joined->len > 0 ? ", " : "", name);
		}
		stored->authors = fit(joined->str, AXIS_BOOK_FILE_STORED_AUTHORS);
	}
	for (i = 0; file->isbns != NULL && i < file->isbns->len && stored->isbn == NULL; i++) {
		const gchar *isbn = g_ptr_array_index(file->isbns, i);

		if (axis_book_file_isbn13_valid(isbn))
			stored->isbn = g_strdup(isbn);
	}
}

void
axis_book_file_stored_clear(AxisBookFileStored *stored)
{
	g_clear_pointer(&stored->title, g_free);
	g_clear_pointer(&stored->authors, g_free);
	g_clear_pointer(&stored->language, g_free);
	g_clear_pointer(&stored->isbn, g_free);
}
