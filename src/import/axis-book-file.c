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

#include "import/axis-book-chapter.h"
#include "import/axis-book-epub.h"
#include "indexer/axis-indexer-xml.h"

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

static gchar *fit(const gchar *text, glong max);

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

/* ── EPUB: the package document's metadata; the container is read by
 * axis-book-epub.c ─────────────────────────────────────────────── */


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

/* What a package document's identifier is, by its scheme: an ISBN when
 * it names none or names ISBN (or the text says urn:isbn:), else another
 * identifier (@scheme, folded to lower case, and @value) into @identifiers,
 * at most AXIS_BOOK_FILE_MAX_IDENTIFIERS of them. */
static void
add_identifier(
	AxisBookFile *file,
	GPtrArray    *identifiers,
	const gchar  *scheme,
	const gchar  *value
){
	g_autofree gchar *folded = NULL;
	gchar *isbn;
	guint i;

	if (value == NULL)
		return;
	if (scheme == NULL || scheme[0] == '\0' || g_ascii_strcasecmp(scheme, "isbn") == 0 ||
	    g_ascii_strncasecmp(value, "urn:isbn:", 9) == 0) {
		add_isbn(file, value);
		return;
	}
	isbn = NULL;
	folded = g_ascii_strdown(scheme, -1);
	/* An identifier of letters and digits only, as the store keeps them. */
	for (i = 0; value[i] != '\0'; i++) {
		if (!g_ascii_isalnum(value[i]) || i >= 24)
			return;
	}
	for (i = 0; folded[i] != '\0'; i++) {
		if ((!g_ascii_isalnum(folded[i]) && folded[i] != '-' && folded[i] != '_') || i >= 16)
			return;
	}
	if (identifiers->len >= AXIS_BOOK_FILE_MAX_IDENTIFIERS * 2)
		return;
	for (i = 0; i + 1 < identifiers->len; i += 2) {
		if (strcmp(g_ptr_array_index(identifiers, i), folded) == 0)
			return;
	}
	g_ptr_array_add(identifiers, g_steal_pointer(&folded));
	g_ptr_array_add(identifiers, g_strdup(value));
	(void)isbn;
}

/* The package document's metadata into @file; with @identifiers (an OPF
 * document of its own, a Calibre book folder's metadata.opf), an
 * identifier is read by its scheme (add_identifier()). */
static AxisBookFileState
read_package(
	const gchar   *xml,
	gsize          length,
	AxisBookFile  *file,
	GPtrArray     *identifiers,
	const gchar  **problem
){
	AxisXmlLimits limits = axis_book_epub_xml_limits(length);
	g_autoptr(AxisXmlReader) reader = axis_xml_reader_new(xml, length, &limits);
	g_autoptr(GPtrArray) creators = g_ptr_array_new_with_free_func((GDestroyNotify)creator_free);
	g_autoptr(GHashTable) roles = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	g_autoptr(GString) text = g_string_new(NULL);
	g_autofree gchar *what = NULL;	/* the element whose text is read */
	g_autofree gchar *what_id = NULL;
	g_autofree gchar *what_role = NULL;
	g_autofree gchar *refines = NULL;
	g_autofree gchar *what_scheme = NULL;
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
				g_free(what_scheme);
				what_scheme = g_strdup(axis_xml_reader_attribute(reader, "scheme"));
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
				if (identifiers != NULL)
					add_identifier(file, identifiers, what_scheme, value);
				else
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
	g_autoptr(AxisBookEpub) epub = NULL;
	const gchar *problem = NULL;
	const gchar *package;
	gsize length = 0;
	AxisBookFileState state;

	state = axis_book_epub_open(src, &epub, &problem);
	if (state == AXIS_BOOK_FILE_OK) {
		package = axis_book_epub_get_package(epub, &length);
		state = read_package(package, length, file, NULL, &problem);
	}
	if (state != AXIS_BOOK_FILE_OK)
		refuse(file, state, problem);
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

/* Where the first record of the Palm database @src is, from *@first to
 * *@end, and how many records it has: read by its header of 78 bytes and its
 * list, each inside the file.  %NULL, or what is wrong with it, with
 * *@state. */
static const gchar *
first_record(
	const Source      *src,
	guint             *n_records,
	guint64           *first,
	guint64           *end,
	AxisBookFileState *state
){
	guint8 head[78];
	guint8 list[16];
	guint64 list_end;
	guint n;

	*state = AXIS_BOOK_FILE_NOT_FORMAT;
	if (src->size < 78 || !read_exact(src, 0, head, 78) || memcmp(head + 60, "BOOKMOBI", 8) != 0)
		return "it is not a Mobipocket book: it has no BOOKMOBI header";
	*state = AXIS_BOOK_FILE_UNREADABLE;
	n = be16(head + 76);
	list_end = 78 + 8 * (guint64)n;
	if (n == 0 || list_end > src->size || !read_exact(src, 78, list, n > 1 ? 16 : 8))
		return "its record list is out of bounds";
	*first = be32(list);
	*end = n > 1 ? be32(list + 8) : src->size;
	if (*first < list_end || *first >= src->size || *end <= *first || *end > src->size)
		return "its record list points outside the file";
	*n_records = n;
	return NULL;
}

static void
read_mobi(
	const Source *src,
	AxisBookFile *file
){
	guint8 head[8];
	g_autofree guint8 *record = NULL;
	g_autofree gchar *full_name = NULL;
	const gchar *problem;
	AxisBookFileState state;
	guint64 first = 0;
	guint64 end = 0;
	gsize length;
	guint32 header;
	guint32 encoding;
	guint32 kf8 = 0;
	gboolean seen_121 = FALSE;
	guint n = 0;

	if (src->size >= 8 && read_exact(src, 0, head, 8) && memcmp(head, "\352DRMION\356", 8) == 0) {
		refuse(file, AXIS_BOOK_FILE_LOCKED, "it is a KFX file locked by DRM");
		return;
	}
	if (src->size >= 4 && read_exact(src, 0, head, 4) && memcmp(head, "CONT", 4) == 0) {
		refuse(file, AXIS_BOOK_FILE_NOT_FORMAT, "it is a KFX file, which Axis does not take");
		return;
	}
	problem = first_record(src, &n, &first, &end, &state);
	if (problem != NULL) {
		refuse(file, state, problem);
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
			case 121:
				/* The KF8 boundary of a hybrid file: the record
				 * number of its KF8 record 0.  Read as libmobi
				 * reads it (mobi_get_kf8boundary_seqnumber): the
				 * first such record, whatever its length, and
				 * 1 to 4 bytes of it, big-endian. */
				if (!seen_121) {
					guint32 value = 0;
					guint64 k;

					seen_121 = TRUE;
					for (k = 0; k < MIN((guint64)len - 8, (guint64)4); k++)
						value = (value << 8) | data[k];
					kf8 = value;
				}
				break;
			default:
				break;
			}
			p += len;
		}
	}
	/* A hybrid file's KF8 record 0 has an encryption field of its own
	 * (add-books-module 6e, "Locked"): a file locked there alone is locked.
	 * It is read at offset 12 from where the record list says the record
	 * begins, whatever length the list gives it, and the converter reads it
	 * from the same place (kf8_encryption_field() in
	 * clients/book-convert/axis-book-convert-run.c). */
	if (kf8 > 0 && kf8 < n) {
		guint8 entry[8];
		guint8 kf8_head[16];

		if (read_exact(src, 78 + 8 * (guint64)kf8, entry, 8) &&
		    (guint64)be32(entry) + 16 <= src->size && read_exact(src, be32(entry), kf8_head, 16) &&
		    be16(kf8_head + 12) != 0) {
			refuse(file, AXIS_BOOK_FILE_LOCKED,
			       "the encryption field of its KF8 part is not 0: it is locked by DRM");
			return;
		}
	}
	if (file->title == NULL)
		file->title = g_steal_pointer(&full_name);
}

/* ── PDF ────────────────────────────────────────────────────────── */

/* Whether the trailer that the last "startxref" of @tail points to names
 * /Encrypt: a PDF of many objects (1.5 on) whose trailer is the dictionary of
 * a cross-reference stream, which comes before that stream's data and may be
 * more than AXIS_BOOK_FILE_PDF_TAIL bytes from the end.  The
 * AXIS_BOOK_FILE_PDF_TAIL bytes from the offset that it gives are read; an
 * offset that is no number, or not within the file, tells nothing. */
static gboolean
xref_encrypted(
	const Source *src,
	const guint8 *tail,
	gsize         tail_len
){
	static const gchar mark[] = "startxref";
	const gsize n = sizeof(mark) - 1;
	g_autofree guint8 *part = NULL;
	guint64 offset = 0;
	gboolean digits = FALSE;
	gboolean found = FALSE;
	gsize length;
	gsize at;
	gsize p;

	/* The last "startxref". */
	for (at = tail_len >= n ? tail_len - n + 1 : 0; at > 0 && !found; at--)
		found = memcmp(tail + at - 1, mark, n) == 0;
	if (!found)
		return FALSE;
	for (p = at + n; p < tail_len && (tail[p] == ' ' || tail[p] == '\r' || tail[p] == '\n' || tail[p] == '\t'); p++)
		;
	for (; p < tail_len && g_ascii_isdigit(tail[p]) && offset <= src->size; p++) {
		offset = offset * 10 + (guint64)(tail[p] - '0');
		digits = TRUE;
	}
	if (!digits || offset >= src->size)
		return FALSE;
	length = (gsize)MIN(src->size - offset, (guint64)AXIS_BOOK_FILE_PDF_TAIL);
	part = g_malloc(MAX(length, 1));
	return read_exact(src, offset, part, length) && find(part, length, "/Encrypt") >= 0;
}

/* The header in the first 1024 bytes, the end in the last
 * AXIS_BOOK_FILE_PDF_TAIL, and an /Encrypt in the end's trailer, in the first
 * AXIS_BOOK_FILE_PDF_HEAD bytes (a linearized PDF may name it only in its
 * first-page trailer, which comes right after its first object), or in the
 * AXIS_BOOK_FILE_PDF_TAIL bytes from where the last "startxref" points
 * (xref_encrypted()). */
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
	else if (xref_encrypted(src, tail, tail_len))
		refuse(file, AXIS_BOOK_FILE_LOCKED, "its cross-reference stream, which is its trailer, names an /Encrypt "
			"dictionary: it is locked");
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

/* ── What helps a person to tell which book it is ───────────────── */

void
axis_book_file_inside_free(AxisBookFileInside *inside)
{
	if (inside == NULL)
		return;
	g_ptr_array_unref(inside->contents);
	g_free(inside);
}

/* About how many pages @bytes of text with its markup are, to two figures;
 * 0 for fewer or more than a book has. */
static guint
pages_of(guint64 bytes)
{
	guint64 pages = (bytes + AXIS_BOOK_FILE_PAGE_BYTES / 2) / AXIS_BOOK_FILE_PAGE_BYTES;
	guint64 unit = 1;

	if (pages < AXIS_BOOK_FILE_MIN_PAGES || pages > AXIS_BOOK_FILE_MAX_PAGES)
		return 0;
	while (pages / unit >= 100)
		unit *= 10;
	return (guint)((pages + unit / 2) / unit * unit);
}

/* The contents of @epub in the form @form, of its item @item (-1: none);
 * %NULL for none that can be read, or that has an entry. */
static GPtrArray *
contents_of(
	const Source         *src,
	AxisBookEpub         *epub,
	gint                  item,
	AxisBookContentsForm  form
){
	g_autoptr(GPtrArray) entries = NULL;
	g_autofree gchar *bytes = NULL;
	const gchar *problem = NULL;
	gsize length = 0;

	if (item < 0 || axis_book_epub_read_item(epub, src, (guint)item, AXIS_BOOK_FILE_MAX_XML, &bytes, &length,
	        &problem) != AXIS_BOOK_FILE_OK ||
	    !axis_book_contents_read(form, bytes, length, axis_book_epub_get_item(epub, (guint)item)->name, &entries,
	        &problem) || entries->len == 0)
		return NULL;
	return g_steal_pointer(&entries);
}

/* About how many pages the text of @epub has: by the sizes that its directory
 * states, but no more than the text that a person reads in it makes, for some
 * have pictures written into their text, or a tag at each sentence. */
static guint
epub_pages(
	const Source *src,
	AxisBookEpub *epub
){
	guint64 bytes = axis_book_epub_get_text_size(epub, src->size);
	guint64 unpacked = 0;
	guint64 read;

	/* (Nothing is unpacked of what is no book by its sizes.) */
	if (pages_of(bytes) == 0)
		return 0;
	read = axis_book_epub_count_text(epub, src, AXIS_BOOK_FILE_MAX_COUNTED, &unpacked);
	if (unpacked > 0) {
		/* (At most 8 MiB, times the bytes of 20,000 pages: no overflow.) */
		guint64 characters = read * bytes / unpacked;

		bytes = MIN(bytes, characters * AXIS_BOOK_FILE_PAGE_BYTES / AXIS_BOOK_FILE_PAGE_CHARACTERS);
	}
	return pages_of(bytes);
}

static void
epub_inside(
	const Source       *src,
	AxisBookFileInside *inside
){
	g_autoptr(AxisBookEpub) epub = NULL;
	g_autoptr(GPtrArray) entries = NULL;
	const gchar *problem = NULL;
	guint at_top = 0;
	guint level;
	guint i;

	if (axis_book_epub_open(src, &epub, &problem) != AXIS_BOOK_FILE_OK)
		return;
	inside->pages = epub_pages(src, epub);
	if (axis_book_epub_read_structure(epub, &problem) != AXIS_BOOK_FILE_OK)
		return;
	entries = contents_of(src, epub, axis_book_epub_get_nav(epub), AXIS_BOOK_CONTENTS_NAV);
	if (entries == NULL)
		entries = contents_of(src, epub, axis_book_epub_get_ncx(epub), AXIS_BOOK_CONTENTS_NCX);
	if (entries == NULL)
		return;
	for (i = 0; i < entries->len; i++)
		at_top += ((const AxisBookContentsEntry *)g_ptr_array_index(entries, i))->level == 1;
	/* (One entry over all the others is the file's own title again.) */
	level = at_top == 1 && entries->len > 1 ? 2 : 1;
	for (i = 0; i < entries->len && inside->contents->len < AXIS_BOOK_FILE_MAX_CONTENTS; i++) {
		const AxisBookContentsEntry *entry = g_ptr_array_index(entries, i);
		gchar *text = entry->level == level ? fit(entry->label, AXIS_BOOK_FILE_MAX_ENTRY) : NULL;

		if (text != NULL)
			g_ptr_array_add(inside->contents, text);
	}
}

/* The length of the text that the PalmDOC header states, when the records of
 * text that it states can hold it, and the file has them. */
static void
mobi_inside(
	const Source       *src,
	AxisBookFileInside *inside
){
	guint8 record[16];
	guint64 first = 0;
	guint64 end = 0;
	AxisBookFileState state;
	guint32 length;
	guint n = 0;

	if (first_record(src, &n, &first, &end, &state) != NULL || end - first < sizeof(record) ||
	    !read_exact(src, first, record, sizeof(record)))
		return;
	length = be32(record + 4);
	if (be16(record + 8) < n && length <= (guint64)be16(record + 8) * be16(record + 10))
		inside->pages = pages_of(length);
}

AxisBookFileInside *
axis_book_file_inside(
	AxisBookFormat      format,
	guint64             size,
	AxisBookFileReadAt  read_at,
	gpointer            data
){
	AxisBookFileInside *inside = g_new0(AxisBookFileInside, 1);
	Source src;

	inside->contents = g_ptr_array_new_with_free_func(g_free);
	src.size = size;
	src.read_at = read_at;
	src.data = data;
	switch (format) {
	case AXIS_BOOK_FORMAT_EPUB:
	case AXIS_BOOK_FORMAT_KEPUB:
		epub_inside(&src, inside);
		break;
	case AXIS_BOOK_FORMAT_MOBI:
	case AXIS_BOOK_FORMAT_AZW:
	case AXIS_BOOK_FORMAT_AZW3:
		mobi_inside(&src, inside);
		break;
	default:
		break;
	}
	return inside;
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

AxisBookFileInside *
axis_book_file_inside_bytes(
	AxisBookFormat  format,
	const guint8   *bytes,
	gsize           length
){
	Memory m;

	m.bytes = bytes;
	m.length = length;
	return axis_book_file_inside(format, length, memory_read_at, &m);
}

AxisBookFileInside *
axis_book_file_inside_fd(
	AxisBookFormat  format,
	gint            fd,
	guint64         size
){
	return axis_book_file_inside(format, size, fd_read_at, GINT_TO_POINTER(fd));
}

gboolean
axis_book_file_blank_fd(
	gint    fd,
	guint64 size
){
	static const guint8 zero[AXIS_BOOK_FILE_BLANK_BLOCK];
	const gsize piece = 256 * AXIS_BOOK_FILE_BLANK_BLOCK;
	g_autofree guint8 *buffer = g_malloc(piece);
	guint64 blocks = 0;
	guint64 blank = 0;
	guint64 at;
	Source src;

	axis_book_source_init_fd(&src, fd, size);
	size = MIN(size, AXIS_BOOK_FILE_BLANK_MAX);
	for (at = 0; at < size; at += piece) {
		gsize length = (gsize)MIN((guint64)piece, size - at);
		gsize p;

		if (!read_exact(&src, at, buffer, length))
			break;
		for (p = 0; p < length; p += AXIS_BOOK_FILE_BLANK_BLOCK) {
			blocks++;
			blank += memcmp(buffer + p, zero, MIN(length - p, (gsize)AXIS_BOOK_FILE_BLANK_BLOCK)) == 0;
		}
	}
	return blank > 0 && blank * 10 >= blocks;
}

AxisBookFile *
axis_book_file_read_opf(
	const guint8  *bytes,
	gsize          length,
	GPtrArray     *identifiers
){
	AxisBookFile *file = file_new(AXIS_BOOK_FORMAT_NONE);
	g_autofree gchar *copy = NULL;
	const gchar *problem = NULL;
	gboolean decoded = FALSE;
	AxisBookFileState state;

	g_return_val_if_fail(identifiers != NULL, file);

	if (length > AXIS_BOOK_FILE_MAX_XML) {
		refuse(file, AXIS_BOOK_FILE_UNREADABLE, "its metadata.opf is larger than 1 MiB, more than Axis reads");
		return file;
	}
	copy = g_malloc(length + 1);
	if (length > 0)
		memcpy(copy, bytes, length);
	copy[length] = '\0';
	state = axis_book_epub_decode_declared("metadata.opf", &copy, &length, &decoded, &problem);
	if (state == AXIS_BOOK_FILE_OK)
		state = read_package(copy, length, file, identifiers, &problem);
	if (state != AXIS_BOOK_FILE_OK)
		g_ptr_array_set_size(identifiers, 0);
	if (state != AXIS_BOOK_FILE_OK)
		refuse(file, state, problem != NULL && strstr(problem, "package document") != NULL ?
			"its metadata.opf is not XML Axis reads: a document type declaration or an entity, which Axis never "
			"reads, or broken XML" : problem);
	return file;
}

AxisBookFormat
axis_book_file_first_bytes(
	const guint8   *bytes,
	gsize           length,
	AxisBookFormat  stated
){
	static const guint8 zip[4] = { 'P', 'K', 3, 4 };
	gboolean is_zip = length >= sizeof(zip) && memcmp(bytes, zip, sizeof(zip)) == 0;
	gboolean is_mobi = length >= 68 && memcmp(bytes + 60, "BOOKMOBI", 8) == 0;
	gboolean is_pdf = FALSE;
	gsize i;

	for (i = 0; !is_pdf && i + 5 <= MIN(length, (gsize)AXIS_BOOK_FILE_FIRST_BYTES); i++)
		is_pdf = memcmp(bytes + i, "%PDF-", 5) == 0;
	switch (stated) {
	case AXIS_BOOK_FORMAT_EPUB:
	case AXIS_BOOK_FORMAT_KEPUB:
		return is_zip ? stated : AXIS_BOOK_FORMAT_NONE;
	case AXIS_BOOK_FORMAT_MOBI:
	case AXIS_BOOK_FORMAT_AZW:
	case AXIS_BOOK_FORMAT_AZW3:
		return is_mobi ? stated : AXIS_BOOK_FORMAT_NONE;
	case AXIS_BOOK_FORMAT_PDF:
		return is_pdf ? stated : AXIS_BOOK_FORMAT_NONE;
	default:
		return is_zip ? AXIS_BOOK_FORMAT_EPUB : is_mobi ? AXIS_BOOK_FORMAT_MOBI : is_pdf ? AXIS_BOOK_FORMAT_PDF :
			AXIS_BOOK_FORMAT_NONE;
	}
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

gboolean
axis_book_file_name_is_prc(
	const gchar *name,
	gsize        length
){
	return name != NULL && length > 4 && g_ascii_strncasecmp(name + length - 4, ".prc", 4) == 0;
}

gint
axis_book_file_prc_is_mobi_fd(gint fd)
{
	guint8 first[AXIS_BOOK_FILE_FIRST_BYTES];
	gsize length = 0;

	while (length < sizeof(first)) {
		gssize n = fd_read_at(GINT_TO_POINTER(fd), length, first + length, sizeof(first) - length);

		if (n < 0)
			return -1;
		if (n == 0)
			break;
		length += (gsize)n;
	}
	return axis_book_file_first_bytes(first, length, AXIS_BOOK_FORMAT_MOBI) == AXIS_BOOK_FORMAT_MOBI ? 1 : 0;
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
