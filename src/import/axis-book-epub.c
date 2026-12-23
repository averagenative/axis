/*
 * axis-book-epub.c - the container of an EPUB or a KEPUB, read within
 * bounds (see axis-book-epub.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "import/axis-book-epub.h"

#include <string.h>
#include <sys/stat.h>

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
	AxisBookZip    zip;
	gchar         *package_name;
	gchar         *package;	/* the package document, NUL-ended */
	gsize          package_length;
	gboolean       package_decoded;	/* it was decoded from ISO-8859-1 or windows-1252 */
	gboolean       structure_read;
	GPtrArray     *items;	/* AxisBookEpubItem */
	GTree         *item_by_name;	/* entry's name (borrowed) -> index + 1 */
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
	axis_book_zip_clear(&self->zip);
	g_free(self->package_name);
	g_free(self->package);
	g_clear_pointer(&self->item_by_name, g_tree_unref);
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
	const AxisBookZipEntry *entry;
	g_autofree gchar *bytes = NULL;
	gsize length = 0;
	gboolean decoded = FALSE;
	AxisBookFileState state;
	guint i;

	*epub = NULL;
	self->refs = 1;
	self->nav = -1;
	self->ncx = -1;
	state = axis_book_zip_open(src, AXIS_BOOK_FILE_MAX_ENTRIES, &self->zip, problem);
	if (state != AXIS_BOOK_FILE_OK)
		return state;
	/* Its "mimetype" says what it is, wherever it is in the directory and
	 * stored or deflated (axis_book_zip_open() refused a second one of that
	 * name); the archive still begins at byte 0 with a local file header, and
	 * the directory names an entry that begins there, so that no byte comes
	 * before the first entry. */
	entry = g_tree_lookup(self->zip.by_name, "mimetype");
	if (entry == NULL) {
		*problem = "it has no entry named \"mimetype\": it is a ZIP archive, not an EPUB";
		return AXIS_BOOK_FILE_NOT_FORMAT;
	}
	for (i = 0; i < self->zip.entries->len; i++) {
		if (((const AxisBookZipEntry *)g_ptr_array_index(self->zip.entries, i))->offset == 0)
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
		state = axis_book_zip_data_at(src, g_ptr_array_index(self->zip.entries, i), &first_data, problem);
		if (state != AXIS_BOOK_FILE_OK)
			return state;
	}
	state = axis_book_zip_read(src, entry, 64, &bytes, &length, problem);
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
		if (axis_book_zip_find_any_case(&self->zip, marks[i]) != NULL) {
			*problem = mark_problems[i];
			return AXIS_BOOK_FILE_LOCKED;
		}
	}
	entry = axis_book_zip_find_any_case(&self->zip, "META-INF/encryption.xml");
	if (entry != NULL) {
		state = axis_book_zip_read(src, entry, AXIS_BOOK_FILE_MAX_XML, &bytes, &length, problem);
		if (state == AXIS_BOOK_FILE_OK)
			state = axis_book_epub_decode_declared("META-INF/encryption.xml", &bytes, &length, &decoded, problem);
		if (state == AXIS_BOOK_FILE_OK)
			state = read_encryption(bytes, length, problem);
		g_clear_pointer(&bytes, g_free);
		if (state != AXIS_BOOK_FILE_OK)
			return state;
	}
	/* Where its package document is. */
	entry = g_tree_lookup(self->zip.by_name, "META-INF/container.xml");
	if (entry == NULL) {
		*problem = "it has no META-INF/container.xml, which names its package document";
		return AXIS_BOOK_FILE_UNREADABLE;
	}
	state = axis_book_zip_read(src, entry, AXIS_BOOK_FILE_MAX_XML, &bytes, &length, problem);
	if (state == AXIS_BOOK_FILE_OK)
		state = axis_book_epub_decode_declared("META-INF/container.xml", &bytes, &length, &decoded, problem);
	if (state == AXIS_BOOK_FILE_OK)
		state = read_container(bytes, length, &self->package_name, problem);
	g_clear_pointer(&bytes, g_free);
	if (state == AXIS_BOOK_FILE_OK && !axis_book_zip_name_inside(self->package_name, strlen(self->package_name))) {
		state = AXIS_BOOK_FILE_UNREADABLE;
		*problem = "its package document's name leads out of the archive";
	}
	if (state == AXIS_BOOK_FILE_OK && (entry = g_tree_lookup(self->zip.by_name, self->package_name)) == NULL) {
		state = AXIS_BOOK_FILE_UNREADABLE;
		*problem = "the package document its META-INF/container.xml names is not in it";
	}
	if (state == AXIS_BOOK_FILE_OK)
		state = axis_book_zip_read(src, entry, AXIS_BOOK_FILE_MAX_XML, &self->package, &self->package_length, problem);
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
	g_autoptr(GTree) by_id = g_tree_new((GCompareFunc)strcmp);	/* borrowed -> index + 1 */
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
	self->item_by_name = g_tree_new((GCompareFunc)strcmp);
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

			if (id == NULL || href == NULL || g_tree_lookup(by_id, id) != NULL)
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
				const AxisBookZipEntry *entry = g_tree_lookup(self->zip.by_name, item->name);

				if (entry != NULL)
					item->entry = (gint)entry->index;
			}
			g_ptr_array_add(self->items, item);
			g_tree_insert(by_id, item->id, GUINT_TO_POINTER(self->items->len));
			if (item->name != NULL && g_tree_lookup(self->item_by_name, item->name) == NULL)
				g_tree_insert(self->item_by_name, item->name, GUINT_TO_POINTER(self->items->len));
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
		guint index = GPOINTER_TO_UINT(g_tree_lookup(by_id, g_ptr_array_index(idrefs, i)));
		AxisBookEpubSpine one;

		if (index == 0)
			continue;
		one.item = index - 1;
		one.linear = g_array_index(linear, gboolean, i);
		g_array_append_val(self->spine, one);
	}
	if (toc != NULL) {
		guint index = GPOINTER_TO_UINT(g_tree_lookup(by_id, toc));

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
	return (gint)GPOINTER_TO_UINT(g_tree_lookup(self->item_by_name, name)) - 1;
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
	return ((const AxisBookZipEntry *)g_ptr_array_index(self->zip.entries, (guint)it->entry))->size;
}

/* The most bytes that deflate makes of one: 258 of the two bits of a length
 * and a distance. */
#define DEFLATE_MOST 1032

static gboolean
is_text_name(const gchar *name)
{
	static const gchar *const endings[] = { ".xhtml", ".html", ".htm" };
	gsize length = strlen(name);
	guint i;

	for (i = 0; i < G_N_ELEMENTS(endings); i++) {
		gsize n = strlen(endings[i]);

		if (length > n && g_ascii_strcasecmp(name + length - n, endings[i]) == 0)
			return TRUE;
	}
	return FALSE;
}

guint64
axis_book_epub_get_text_size(
	AxisBookEpub *self,
	guint64       file_size
){
	guint64 total = 0;
	guint64 packed = 0;
	guint i;

	/* (At most AXIS_BOOK_FILE_MAX_ENTRIES sums of 32 bits: no overflow.) */
	for (i = 0; i < self->zip.entries->len; i++) {
		const AxisBookZipEntry *entry = g_ptr_array_index(self->zip.entries, i);

		if (!is_text_name(entry->name))
			continue;
		if (entry->method == 0 ? entry->size != entry->packed : (guint64)entry->size > (guint64)entry->packed * DEFLATE_MOST)
			return 0;
		total += entry->size;
		packed += entry->packed;
	}
	return packed <= file_size ? total : 0;
}

/* Where @name, a tag's name in small letters after its "<" or "</", begins in
 * @bytes from @at on; @length when it does not.  "<header" is not "<head". */
static gsize
find_tag(
	const gchar *bytes,
	gsize        length,
	gsize        at,
	const gchar *name
){
	gsize n = strlen(name);

	for (; at + n < length; at++) {
		if (bytes[at] == '<' && g_ascii_strncasecmp(bytes + at, name, n) == 0 && !g_ascii_isalnum(bytes[at + n]) &&
		    bytes[at + n] != '-')
			return at;
	}
	return length;
}

/* How many characters a person reads of the document @bytes: without its
 * tags and comments, its head, styles and scripts, a run of white space and an
 * entity one each.  One pass: what does not end takes the rest. */
static gsize
count_characters(
	const gchar *bytes,
	gsize        length
){
	static const struct
	{
		const gchar *start;
		const gchar *end;
	} unread[] = { { "<head", "</head" }, { "<style", "</style" }, { "<script", "</script" } };
	gsize count = 0;
	gsize at = 0;
	gboolean space = TRUE;

	while (at < length) {
		const gchar *end;
		guint i;

		if (bytes[at] == '<') {
			if (length - at >= 4 && memcmp(bytes + at, "<!--", 4) == 0) {
				end = g_strstr_len(bytes + at + 4, (gssize)(length - at - 4), "-->");
				at = end != NULL ? (gsize)(end - bytes) + 3 : length;
				continue;
			}
			end = memchr(bytes + at, '>', length - at);
			if (end == NULL)
				break;
			for (i = 0; i < G_N_ELEMENTS(unread); i++) {
				/* (<script src="x"/> holds nothing.) */
				if (end[-1] != '/' && find_tag(bytes, MIN(length, at + strlen(unread[i].start) + 1), at,
				        unread[i].start) == at)
					break;
			}
			at = (gsize)(end - bytes) + 1;
			if (i < G_N_ELEMENTS(unread))
				at = find_tag(bytes, length, at, unread[i].end);
			continue;
		}
		if (g_ascii_isspace(bytes[at])) {
			count += space ? 0 : 1;
			space = TRUE;
			at++;
			continue;
		}
		if (bytes[at] == '&' && (end = memchr(bytes + at, ';', MIN(length - at, 10))) != NULL)
			at = (gsize)(end - bytes);
		/* (The bytes of a character after its first are none.) */
		if (((guchar)bytes[at] & 0xc0) != 0x80)
			count++;
		space = FALSE;
		at++;
	}
	return count;
}

guint64
axis_book_epub_count_text(
	AxisBookEpub         *self,
	const AxisBookSource *src,
	gsize                 max,
	guint64              *unpacked
){
	guint64 count = 0;
	guint i;

	*unpacked = 0;
	for (i = 0; i < self->zip.entries->len && *unpacked < max; i++) {
		const AxisBookZipEntry *entry = g_ptr_array_index(self->zip.entries, i);
		g_autofree guint8 *bytes = NULL;
		const gchar *problem = NULL;
		gsize length = 0;

		if (!is_text_name(entry->name) || entry->size == 0 || axis_book_zip_read_head(src, entry,
		        (gsize)(max - *unpacked), &bytes, &length, &problem) != AXIS_BOOK_FILE_OK)
			continue;
		*unpacked += length;
		count += count_characters((const gchar *)bytes, length);
	}
	return count;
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
	return axis_book_zip_read(src, g_ptr_array_index(self->zip.entries, (guint)it->entry), max, bytes, length,
		problem);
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
	return axis_book_zip_read_head(src, g_ptr_array_index(self->zip.entries, (guint)it->entry), want, bytes, length,
		problem);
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
