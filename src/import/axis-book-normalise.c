/*
 * axis-book-normalise.c - the normaliser of the MOBI converter (see
 * axis-book-normalise.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Every symbol defined here begins with axis_book_normalise_: none may be
 * in axisd, axis-worker or axis-portal (make check-book-convert).
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "import/axis-book-normalise.h"

#include "import/axis-book-chapter.h"
#include "import/axis-book-helpers.h"
#include "import/axis-book-image.h"
#include "import/axis-book-shown-whole.h"
#include "import/axis-book-zip-write.h"
#include "indexer/axis-indexer-xml-mend.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define NS_XHTML "http://www.w3.org/1999/xhtml"

#define CONTAINER_XML \
	"<?xml version=\"1.0\" encoding=\"utf-8\"?>\n" \
	"<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">" \
	"<rootfiles><rootfile full-path=\"OEBPS/package.opf\" media-type=\"application/oebps-package+xml\"/>" \
	"</rootfiles></container>\n"

#define DEFAULT_MODIFIED "2000-01-01T00:00:00Z"

/* What a block may hold, below the part's bounds: room is kept for the
 * copies of the wrappers around it, at most the nesting deep. */
#define BUDGET_TEXT    AXIS_BOOK_NORMALISE_PART_TEXT
#define BUDGET_NODES   (AXIS_BOOK_NORMALISE_PART_NODES - 2 * AXIS_BOOK_CHAPTER_MAX_NESTING)
#define BUDGET_TARGETS (AXIS_BOOK_NORMALISE_PART_TARGETS - 2 * AXIS_BOOK_CHAPTER_MAX_NESTING)

/* ── Text ───────────────────────────────────────────────────────── */

static gboolean
is_space(gchar c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/* The characters of @text other than white space. */
static guint64
ink_of(
	const gchar *text,
	gsize        length
){
	guint64 n = 0;
	gsize i;

	for (i = 0; i < length; i++) {
		guchar c = (guchar)text[i];

		if (!is_space((gchar)c) && (c & 0xc0) != 0x80)
			n++;
	}
	return n;
}

/* A buffer that grows with g_try_realloc(): a large one, whose failure is
 * past_bound, never an abort. */
typedef struct
{
	gchar    *data;
	gsize     length;
	gsize     size;
	gboolean  failed;
} Buffer;

static void
buffer_add(
	Buffer      *buf,
	const gchar *text,
	gsize        length
){
	if (buf->failed || length == 0)
		return;
	if (buf->length + length + 1 > buf->size) {
		gsize want = MAX(buf->size * 2, buf->length + length + 1);
		gchar *more = want > buf->length ? g_try_realloc(buf->data, MAX(want, 4096)) : NULL;

		if (more == NULL) {
			buf->failed = TRUE;
			return;
		}
		buf->data = more;
		buf->size = MAX(want, 4096);
	}
	memcpy(buf->data + buf->length, text, length);
	buf->length += length;
	buf->data[buf->length] = '\0';
}

/* @text without white space. */
static void
buffer_add_stripped(
	Buffer      *buf,
	const gchar *text,
	gsize        length
){
	gsize from = 0;
	gsize i;

	for (i = 0; i <= length; i++) {
		if (i == length || is_space(text[i])) {
			buffer_add(buf, text + from, i - from);
			from = i + 1;
		}
	}
}

static void
escape_text(
	GString     *out,
	const gchar *text
){
	for (; *text != '\0'; text++) {
		switch (*text) {
		case '&':
			g_string_append(out, "&amp;");
			break;
		case '<':
			g_string_append(out, "&lt;");
			break;
		case '>':
			g_string_append(out, "&gt;");
			break;
		case '\r':
			g_string_append(out, "&#13;");
			break;
		default:
			g_string_append_c(out, *text);
			break;
		}
	}
}

static void
write_attribute(
	GString     *out,
	const gchar *name,
	const gchar *value
){
	g_string_append_printf(out, " %s=\"", name);
	for (; *value != '\0'; value++) {
		switch (*value) {
		case '&':
			g_string_append(out, "&amp;");
			break;
		case '<':
			g_string_append(out, "&lt;");
			break;
		case '"':
			g_string_append(out, "&quot;");
			break;
		case '\t':
			g_string_append(out, "&#9;");
			break;
		case '\n':
			g_string_append(out, "&#10;");
			break;
		case '\r':
			g_string_append(out, "&#13;");
			break;
		default:
			g_string_append_c(out, *value);
			break;
		}
	}
	g_string_append_c(out, '"');
}

/* A value of the words or of the raw package document: valid UTF-8, its
 * control characters taken out, its white space joined and trimmed; %NULL
 * when nothing is left. */
static gchar *
clean_value(
	const gchar *value,
	gsize        length
){
	GString *out;
	const gchar *p;
	const gchar *end = value + length;
	gboolean space = FALSE;

	if (!g_utf8_validate(value, (gssize)length, NULL))
		return NULL;
	out = g_string_new(NULL);
	for (p = value; p < end; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
			space = out->len > 0;
			continue;
		}
		if (c < 0x20 || (c >= 0x7f && c <= 0x9f))
			continue;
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
language_valid(const gchar *value)
{
	gsize i;

	for (i = 0; value[i] != '\0'; i++) {
		if (!g_ascii_isalnum(value[i]) && value[i] != '-')
			return FALSE;
	}
	return i >= 1 && i <= AXIS_BOOK_CHAPTER_MAX_LANG && g_ascii_isalpha(value[0]);
}

static gboolean
isbn_valid(const gchar *value)
{
	gsize n = strlen(value);
	gsize i;

	if (n != 10 && n != 13)
		return FALSE;
	for (i = 0; i < n; i++) {
		if (!g_ascii_isdigit(value[i]) && !(n == 10 && i == 9 && value[i] == 'X'))
			return FALSE;
	}
	return TRUE;
}

static gboolean
sha256_valid(const gchar *value)
{
	gsize i;

	for (i = 0; value[i] != '\0'; i++) {
		if (!g_ascii_isdigit(value[i]) && !(value[i] >= 'a' && value[i] <= 'f'))
			return FALSE;
	}
	return i == 64;
}

/* YYYY-MM-DDTHH:MM:SSZ */
static gboolean
modified_valid(const gchar *value)
{
	static const gchar form[] = "0000-00-00T00:00:00Z";
	gsize i;

	if (strlen(value) != sizeof(form) - 1)
		return FALSE;
	for (i = 0; form[i] != '\0'; i++) {
		if (form[i] == '0' ? !g_ascii_isdigit(value[i]) : value[i] != form[i])
			return FALSE;
	}
	return TRUE;
}

/* ── The words of the package document ──────────────────────────── */

typedef struct
{
	gchar     *title;
	GPtrArray *authors;	/* gchar * */
	gchar     *language;
	gchar     *isbn;
	gchar     *sha256;
	gchar     *modified;
} Words;

static void
words_clear(Words *w)
{
	g_free(w->title);
	if (w->authors != NULL)
		g_ptr_array_unref(w->authors);
	g_free(w->language);
	g_free(w->isbn);
	g_free(w->sha256);
	g_free(w->modified);
	memset(w, 0, sizeof(*w));
}

static void
words_read(
	Words       *w,
	const gchar *text,
	gsize        length
){
	gsize from = 0;
	gsize i;

	w->authors = g_ptr_array_new_with_free_func(g_free);
	for (i = 0; i <= length; i++) {
		const gchar *line;
		const gchar *space;
		gsize n;
		gchar *value;
		gsize name_length;

		if (i < length && text[i] != '\n')
			continue;
		line = text + from;
		n = i - from;
		from = i + 1;
		space = memchr(line, ' ', n);
		if (space == NULL)
			continue;
		name_length = (gsize)(space - line);
		value = clean_value(space + 1, n - name_length - 1);
		if (value == NULL)
			continue;
		if (name_length == 5 && memcmp(line, "title", 5) == 0 && w->title == NULL) {
			w->title = value;
		} else if (name_length == 6 && memcmp(line, "author", 6) == 0) {
			if (w->authors->len < AXIS_BOOK_FILE_MAX_AUTHORS)
				g_ptr_array_add(w->authors, value);
			else
				g_free(value);
		} else if (name_length == 8 && memcmp(line, "language", 8) == 0 && w->language == NULL &&
		           language_valid(value)) {
			w->language = value;
		} else if (name_length == 4 && memcmp(line, "isbn", 4) == 0 && w->isbn == NULL && isbn_valid(value)) {
			w->isbn = value;
		} else if (name_length == 6 && memcmp(line, "sha256", 6) == 0 && w->sha256 == NULL && sha256_valid(value)) {
			w->sha256 = value;
		} else if (name_length == 8 && memcmp(line, "modified", 8) == 0 && w->modified == NULL &&
		           modified_valid(value)) {
			w->modified = value;
		} else {
			g_free(value);
		}
	}
}

/* ── The run's state ────────────────────────────────────────────── */

typedef struct
{
	guint part;	/* the new part, 0-based in the book */
	guint id;	/* N of bk-N; 0: the part itself */
} Target;

/* An XHTML part of the raw spine. */
typedef struct
{
	guint        spine;
	guint        item;
	const gchar *name;
	guint32      size;	/* inflated, as its directory states */
	GHashTable  *targets;	/* gchar *: the book's ids that something names */
	GHashTable  *contents;	/* gchar *: the ids that the contents name */
	GHashTable  *ids;	/* gchar * -> Target *: where each target went */
	guint        first_part;
	guint        n_parts;
} Raw;

typedef struct
{
	guint             item;
	gint              state;	/* 1 kept, -1 refused */
	AxisBookImageType type;
	guint             number;	/* 1-based once named, else 0 */
	gboolean          cover;
} Image;

typedef struct
{
	AxisBookSource        source;	/* the recording source the reader reads */
	const AxisBookSource *inner;
	gboolean              read_failed;
	guint                 test;
	AxisBookEpub         *epub;
	Words                 words;
	gchar                *title;
	GPtrArray            *authors;	/* gchar * */
	gchar                *language;
	gchar                *identifier;
	gchar                *raw_cover;	/* the raw package's cover item's id */
	GArray               *raws;	/* Raw */
	gint                 *spine_raw;	/* the raw spine's index -> its Raw, or -1 */
	guint                 n_spine;
	guint64               inflated;
	gboolean              past;	/* a bound passed in a callback */
	GHashTable           *images;	/* item + 1 -> Image * */
	GPtrArray            *image_order;	/* Image *, by number */
	GPtrArray            *contents;	/* AxisBookContentsEntry, or NULL */
	guint                 n_parts;
	GPtrArray            *labels;	/* gchar *: each new part's first heading, or NULL */
	guint                 n_targets;
	guint                 pass_elements;
	guint                 mends;
	gboolean              numbering_differs;
	/* The test hooks of the writer. */
	gboolean              hook_done;
	gchar                *swap_first;
	gssize                swap_at;
	const gchar          *problem;
} Norm;

static gint
fail(
	Norm        *n,
	gint         code,
	const gchar *why
){
	if (n->read_failed) {
		n->problem = "a read of the raw file failed";
		return AXIS_BOOK_EXIT_IO;
	}
	n->problem = why;
	return code;
}

/* Whether a large buffer of @size bytes can be had. */
static gboolean
can_have(
	Norm  *n,
	gsize  size
){
	gpointer p;

	if ((n->test & AXIS_BOOK_NORMALISE_TEST_NO_MEMORY) != 0)
		return FALSE;
	p = g_try_malloc(MAX(size, 1));
	if (p == NULL)
		return FALSE;
	g_free(p);
	return TRUE;
}

static gssize
recording_read_at(
	gpointer  data,
	guint64   offset,
	guint8   *buffer,
	gsize     length
){
	Norm *n = data;
	gssize got = n->inner->read_at(n->inner->data, offset, buffer, length);

	if (got < 0 || (gsize)got > length ||
	    ((gsize)got < length && offset + (guint64)got < n->inner->size)) {
		n->read_failed = TRUE;
		return -1;
	}
	return got;
}

static Raw *
raw_at(
	Norm  *n,
	guint  r
){
	return &g_array_index(n->raws, Raw, r);
}

/* ── Images ─────────────────────────────────────────────────────── */

static Image *
image_check(
	Norm  *n,
	guint  item
){
	Image *img = g_hash_table_lookup(n->images, GUINT_TO_POINTER(item + 1));
	const AxisBookEpubItem *it;
	guint32 size;
	g_autofree gchar *bytes = NULL;
	gsize length = 0;
	const gchar *problem = NULL;
	AxisBookImageInfo info;

	if (img != NULL)
		return img;
	img = g_new0(Image, 1);
	img->item = item;
	img->state = -1;
	g_hash_table_insert(n->images, GUINT_TO_POINTER(item + 1), img);
	it = axis_book_epub_get_item(n->epub, item);
	if (it->entry < 0)
		return img;
	size = axis_book_epub_get_item_size(n->epub, item);
	if (size > AXIS_BOOK_IMAGE_MAX_BYTES)
		return img;
	n->inflated += size;
	if (n->inflated > AXIS_BOOK_NORMALISE_MAX_RAW_BYTES) {
		n->past = TRUE;
		return img;
	}
	if (axis_book_epub_read_item(n->epub, &n->source, item, AXIS_BOOK_IMAGE_MAX_BYTES, &bytes, &length, &problem) !=
	    AXIS_BOOK_FILE_OK)
		return img;
	if (axis_book_image_read((const guint8 *)bytes, length, TRUE, &info, &problem)) {
		img->state = 1;
		img->type = info.type;
	}
	return img;
}

static const gchar *
image_extension(AxisBookImageType type)
{
	switch (type) {
	case AXIS_BOOK_IMAGE_JPEG:
		return "jpg";
	case AXIS_BOOK_IMAGE_PNG:
		return "png";
	case AXIS_BOOK_IMAGE_GIF:
		return "gif";
	default:
		return "webp";
	}
}

/* The rebuild's resolvers: a part of the raw spine that is XHTML, and an
 * image that passes its checks. */
static gint
norm_spine_of(
	const gchar *name,
	gpointer     data
){
	Norm *n = data;
	gint item = axis_book_epub_find_item(n->epub, name);
	gint spine;

	if (item < 0)
		return -1;
	spine = axis_book_epub_spine_of_item(n->epub, (guint)item);
	if (spine < 0 || (guint)spine >= n->n_spine || n->spine_raw[spine] < 0)
		return -1;
	return spine;
}

static gint
norm_image_of(
	const gchar *name,
	gpointer     data
){
	Norm *n = data;
	gint item = axis_book_epub_find_item(n->epub, name);

	if (item < 0)
		return -1;
	return image_check(n, (guint)item)->state > 0 ? item : -1;
}

/* ── Reading a raw part ─────────────────────────────────────────── */

static gint
read_raw(
	Norm   *n,
	Raw    *raw,
	gchar **bytes,
	gsize  *length
){
	const gchar *problem = NULL;

	*bytes = NULL;
	if (!can_have(n, (gsize)raw->size + 1))
		return fail(n, AXIS_BOOK_EXIT_PAST_BOUND, "a part's buffer could not be had");
	if (axis_book_epub_read_item(n->epub, &n->source, raw->item, AXIS_BOOK_NORMALISE_MAX_PART_BYTES, bytes, length,
	                             &problem) != AXIS_BOOK_FILE_OK)
		return fail(n, AXIS_BOOK_EXIT_NOT_EPUB, problem != NULL ? problem : "a part cannot be read");
	if (n->read_failed)
		return fail(n, AXIS_BOOK_EXIT_IO, NULL);
	return AXIS_BOOK_EXIT_DONE;
}

static AxisXmlLimits
part_limits(
	Norm  *n,
	gsize  length,
	gboolean count
){
	AxisXmlLimits limits;

	memset(&limits, 0, sizeof(limits));
	limits.max_bytes = MAX(length, 1);
	limits.max_depth = AXIS_BOOK_CHAPTER_MAX_DEPTH;
	limits.max_attributes = AXIS_XML_MAX_ATTRIBUTES;
	limits.max_elements = AXIS_BOOK_NORMALISE_MAX_PART_ELEMENTS;
	if (count)
		limits.max_elements = MIN(limits.max_elements, AXIS_BOOK_NORMALISE_MAX_PASS_ELEMENTS - n->pass_elements);
	limits.xhtml = TRUE;
	return limits;
}

static guint
mend_flags(Norm *n)
{
	return (n->test & AXIS_BOOK_NORMALISE_TEST_NO_WINDOWS_1252) != 0 ? AXIS_XML_MEND_TEST_NO_WINDOWS_1252 : 0;
}

/* A raw part rebuilt by the converter's rules; its elements counted in the
 * pass. */
static gint
rebuild(
	Norm          *n,
	Raw           *raw,
	const gchar   *bytes,
	gsize          length,
	AxisBookNode **root,
	guint         *mends
){
	AxisXmlLimits limits = part_limits(n, length, TRUE);
	g_autoptr(AxisXmlReader) reader = NULL;
	AxisBookChapterContext ctx;
	const gchar *problem = NULL;

	*root = NULL;
	if (limits.max_elements == 0)
		return fail(n, AXIS_BOOK_EXIT_PAST_BOUND, "the book has more elements than the normaliser reads");
	if (!can_have(n, length * 4 + 4096))
		return fail(n, AXIS_BOOK_EXIT_PAST_BOUND, "a part's tree could not be had");
	reader = axis_xml_mend_reader_new(bytes, length, &limits, mend_flags(n));
	memset(&ctx, 0, sizeof(ctx));
	ctx.name = raw->name;
	ctx.spine = raw->spine;
	ctx.title = n->title;
	ctx.spine_of = norm_spine_of;
	ctx.image_of = norm_image_of;
	ctx.data = n;
	*root = axis_book_chapter_rebuild_converted(reader, &ctx, &problem);
	n->pass_elements += axis_xml_mend_reader_get_elements(reader);
	if (mends != NULL)
		*mends = axis_xml_mend_reader_get_mends(reader);
	if (n->read_failed || n->past || *root == NULL) {
		g_clear_pointer(root, axis_book_node_free);
		if (n->past)
			return fail(n, AXIS_BOOK_EXIT_PAST_BOUND, "the raw file is larger than the normaliser reads");
		if (axis_xml_mend_reader_past_bound(reader))
			return fail(n, AXIS_BOOK_EXIT_PAST_BOUND, problem);
		return fail(n, AXIS_BOOK_EXIT_PART_REFUSED, problem);
	}
	return AXIS_BOOK_EXIT_DONE;
}

/* ── The raw side of the text check ─────────────────────────────── */

typedef struct _Out Out;

/* An element whose text is left out when it ends by its own end tag. */
struct _Out
{
	Out      *parent;
	gboolean  unlimited;	/* style or script */
	gboolean  proper;	/* ended by its own end tag */
};

typedef enum
{
	KIND_NONE,
	KIND_STYLE,	/* style, script */
	KIND_HEAD,	/* head, template */
	KIND_TITLE
} Kind;

typedef struct
{
	Kind      kind;
	gboolean  child;	/* an element began inside it */
	Out      *out;	/* its own, or NULL */
	Out      *around;	/* the innermost around its content, or NULL */
	gchar    *own_ns;
	const gchar *ns;	/* the default namespace in scope */
} RawFrame;

typedef struct
{
	Out   *out;
	gsize  from;
	gsize  to;
} Segment;

/* Resolves the text held while elements to leave out were open. */
static gboolean
resolve_segments(
	GArray      *segments,
	Buffer      *held,
	Buffer      *text,
	guint64     *head_chars
){
	guint i;

	for (i = 0; i < segments->len; i++) {
		Segment *s = &g_array_index(segments, Segment, i);
		gboolean left_out = TRUE;
		gboolean unlimited = FALSE;
		Out *o;

		for (o = s->out; o != NULL; o = o->parent) {
			if (!o->proper)
				left_out = FALSE;
			if (o->unlimited)
				unlimited = TRUE;
		}
		if (!left_out) {
			buffer_add_stripped(text, held->data + s->from, s->to - s->from);
		} else if (!unlimited) {
			*head_chars += ink_of(held->data + s->from, s->to - s->from);
			if (*head_chars > AXIS_BOOK_NORMALISE_HEAD_TEXT)
				return FALSE;
		}
	}
	g_array_set_size(segments, 0);
	held->length = 0;
	return TRUE;
}

/* The raw part's text, as the text check takes it, appended to @text. */
static gint
raw_side(
	Norm        *n,
	const gchar *bytes,
	gsize        length,
	Buffer      *text
){
	AxisXmlLimits limits = part_limits(n, length, FALSE);
	g_autoptr(AxisXmlReader) reader = axis_xml_mend_reader_new(bytes, length, &limits, mend_flags(n));
	GArray *frames = g_array_new(FALSE, TRUE, sizeof(RawFrame));
	GPtrArray *outs = g_ptr_array_new_with_free_func(g_free);
	GArray *segments = g_array_new(FALSE, TRUE, sizeof(Segment));
	Buffer held = { NULL, 0, 0, FALSE };
	guint64 head_chars = 0;
	gboolean body_seen = FALSE;
	AxisXmlEvent event;
	gint code = AXIS_BOOK_EXIT_DONE;
	guint i;

	while (code == AXIS_BOOK_EXIT_DONE && (event = axis_xml_reader_next(reader)) != AXIS_XML_DONE) {
		RawFrame *top = frames->len > 0 ? &g_array_index(frames, RawFrame, frames->len - 1) : NULL;

		if (event == AXIS_XML_ERROR) {
			code = fail(n, axis_xml_mend_reader_past_bound(reader) ? AXIS_BOOK_EXIT_PAST_BOUND :
			            AXIS_BOOK_EXIT_PART_REFUSED, axis_xml_reader_error(reader));
		} else if (event == AXIS_XML_START) {
			RawFrame f;
			const gchar *name = axis_xml_reader_name(reader);
			const gchar *xmlns = axis_xml_reader_attribute(reader, "xmlns");

			memset(&f, 0, sizeof(f));
			if (top != NULL)
				top->child = TRUE;
			if (frames->len == 1 && strcmp(name, "body") == 0)
				body_seen = TRUE;
			if (xmlns != NULL) {
				f.own_ns = g_strdup(xmlns);
				f.ns = f.own_ns;
			} else {
				f.ns = top != NULL ? top->ns : NULL;
			}
			if ((strcmp(name, "style") == 0 || strcmp(name, "script") == 0) &&
			    (f.ns == NULL || f.ns[0] == '\0' || strcmp(f.ns, NS_XHTML) == 0))
				f.kind = KIND_STYLE;
			else if (strcmp(name, "head") == 0 && frames->len == 1 && !body_seen)
				/* The head of the document: the root's child before
				 * body.  A head anywhere else is a stray tag that a
				 * reader ignores and shows the text of (S3 of the
				 * review of task 13.12): its text counts. */
				f.kind = KIND_HEAD;
			else if (strcmp(name, "template") == 0)
				f.kind = KIND_HEAD;
			else if (strcmp(name, "title") == 0)
				f.kind = KIND_TITLE;
			f.around = top != NULL ? top->around : NULL;
			if (f.kind != KIND_NONE) {
				f.out = g_new0(Out, 1);
				f.out->parent = f.around;
				f.out->unlimited = f.kind == KIND_STYLE;
				g_ptr_array_add(outs, f.out);
				f.around = f.out;
			}
			g_array_append_val(frames, f);
		} else if (event == AXIS_XML_END) {
			RawFrame f = *top;

			g_array_set_size(frames, frames->len - 1);
			if (f.out != NULL) {
				/* Ended by its own end tag; or a title holding only text,
				 * ended by a mend at the end tag of its head. */
				f.out->proper = !axis_xml_mend_reader_end_mended(reader) ||
				                (f.kind == KIND_TITLE && !f.child &&
				                 g_strcmp0(axis_xml_mend_reader_mend_cause(reader), "head") == 0);
				if (f.out->parent == NULL) {
					if (!resolve_segments(segments, &held, text, &head_chars))
						code = fail(n, AXIS_BOOK_EXIT_TEXT_CHANGED,
						            "more text inside head, title and template than the check leaves out");
					g_ptr_array_set_size(outs, 0);
				}
			}
			g_free(f.own_ns);
		} else {
			gsize length_text = 0;
			const gchar *t = axis_xml_reader_text(reader, &length_text);

			if (top == NULL || top->around == NULL) {
				buffer_add_stripped(text, t, length_text);
			} else {
				Segment s;

				s.out = top->around;
				s.from = held.length;
				buffer_add(&held, t, length_text);
				s.to = held.length;
				g_array_append_val(segments, s);
			}
		}
		if (code == AXIS_BOOK_EXIT_DONE && (held.failed || text->failed))
			code = fail(n, AXIS_BOOK_EXIT_PAST_BOUND, "a buffer of the text check could not be had");
	}
	if (code == AXIS_BOOK_EXIT_DONE && axis_xml_mend_reader_get_c1_references(reader) > 0)
		code = fail(n, AXIS_BOOK_EXIT_TEXT_CHANGED, "a reference gave a C1 control");
	for (i = 0; i < frames->len; i++)
		g_free(g_array_index(frames, RawFrame, i).own_ns);
	g_array_unref(frames);
	g_ptr_array_unref(outs);
	g_array_unref(segments);
	g_free(held.data);
	return code;
}

/* The new side: a new part's text as written, less head and Axis's notes. */
static gboolean
new_side(
	const gchar *bytes,
	gsize        length,
	GString     *text
){
	AxisXmlLimits limits;
	g_autoptr(AxisXmlReader) reader = NULL;
	AxisXmlEvent event;
	guint skip = 0;	/* the depth of the element left out, 0 for none */

	memset(&limits, 0, sizeof(limits));
	limits.max_bytes = MAX(length, 1);
	limits.max_depth = AXIS_BOOK_CHAPTER_MAX_DEPTH;
	limits.max_attributes = AXIS_XML_MAX_ATTRIBUTES;
	limits.max_elements = AXIS_BOOK_NORMALISE_MAX_PART_ELEMENTS;
	limits.xhtml = TRUE;
	reader = axis_xml_reader_new(bytes, length, &limits);
	while ((event = axis_xml_reader_next(reader)) != AXIS_XML_DONE) {
		if (event == AXIS_XML_ERROR)
			return FALSE;
		if (event == AXIS_XML_START) {
			const gchar *class_name = axis_xml_reader_attribute(reader, "class");

			if (skip == 0 && (strcmp(axis_xml_reader_name(reader), "head") == 0 ||
			    g_strcmp0(class_name, AXIS_BOOK_NOTE_CLASS) == 0 || g_strcmp0(class_name, AXIS_BOOK_ADDRESS_CLASS) == 0))
				skip = axis_xml_reader_depth(reader);
		} else if (event == AXIS_XML_END) {
			if (skip > 0 && axis_xml_reader_depth(reader) == skip)
				skip = 0;
		} else if (skip == 0) {
			gsize n = 0;
			const gchar *t = axis_xml_reader_text(reader, &n);

			axis_book_shown_whole_strip(text, t, n);
		}
	}
	return TRUE;
}

/* ── The split ──────────────────────────────────────────────────── */

typedef enum
{
	MARKS_NONE,
	MARKS_CONTENTS,
	MARKS_PAGEBREAKS,
	MARKS_HEADINGS
} Marks;

static gboolean
is_target(
	const Raw          *raw,
	const AxisBookNode *node
){
	return node->book_id != NULL && g_hash_table_contains(raw->targets, node->book_id);
}

/* An empty a: an anchor of the book, or where an element with an id began. */
static gboolean
is_marker(const AxisBookNode *node)
{
	return node->tag == AXIS_BOOK_TAG_A && node->link == AXIS_BOOK_LINK_NONE && node->n_attributes == 0 &&
	       (node->children == NULL || node->children->len == 0);
}

static void
measure(
	const Raw    *raw,
	AxisBookNode *node
){
	guint i;

	node->nodes = node->tag == AXIS_BOOK_TAG_NOTE && node->address ? 2 : 1;
	node->text_bytes = node->text != NULL ? strlen(node->text) : 0;
	node->n_targets = is_target(raw, node) ? 1 : 0;
	node->n_ink = node->text != NULL ? ink_of(node->text, node->text_bytes) : 0;
	if (node->tag == AXIS_BOOK_TAG_IMG)
		node->n_ink++;
	for (i = 0; node->children != NULL && i < node->children->len; i++) {
		AxisBookNode *c = g_ptr_array_index(node->children, i);

		measure(raw, c);
		node->nodes += c->nodes;
		node->text_bytes += c->text_bytes;
		node->n_targets += c->n_targets;
		node->n_ink += c->n_ink;
	}
}

static void
count_marks(
	const Raw    *raw,
	AxisBookNode *node,
	Marks         marks
){
	guint i;

	switch (marks) {
	case MARKS_CONTENTS:
		node->n_marks = node->book_id != NULL && g_hash_table_contains(raw->contents, node->book_id) ? 1 : 0;
		break;
	case MARKS_PAGEBREAKS:
		node->n_marks = node->tag == AXIS_BOOK_TAG_NOTE && node->pagebreak ? 1 : 0;
		break;
	case MARKS_HEADINGS:
		node->n_marks = node->tag == AXIS_BOOK_TAG_H1 || node->tag == AXIS_BOOK_TAG_H2 ? 1 : 0;
		break;
	default:
		node->n_marks = 0;
		break;
	}
	for (i = 0; node->children != NULL && i < node->children->len; i++) {
		AxisBookNode *c = g_ptr_array_index(node->children, i);

		count_marks(raw, c, marks);
		node->n_marks += c->n_marks;
	}
}

static gboolean
over(const AxisBookNode *node)
{
	return node->text_bytes > BUDGET_TEXT || node->nodes > BUDGET_NODES || node->n_targets > BUDGET_TARGETS;
}

typedef struct
{
	AxisBookNode *node;
	GPtrArray    *chain;	/* the opened divs above it, outermost first (borrowed), or NULL */
	guint         depth;	/* its depth in the tree, 1 below body */
} Block;

/* A raw part's blocks and where its new parts begin. */
typedef struct
{
	GArray    *blocks;	/* Block */
	GPtrArray *chains;	/* GPtrArray (owned) */
	GArray    *starts;	/* guint: the first block of each new part */
} Plan;

static void
plan_clear(Plan *plan)
{
	if (plan->blocks != NULL)
		g_array_unref(plan->blocks);
	if (plan->chains != NULL)
		g_ptr_array_unref(plan->chains);
	if (plan->starts != NULL)
		g_array_unref(plan->starts);
	memset(plan, 0, sizeof(*plan));
}

static void
plan_init(Plan *plan)
{
	plan->blocks = g_array_new(FALSE, TRUE, sizeof(Block));
	plan->chains = g_ptr_array_new_with_free_func((GDestroyNotify)g_ptr_array_unref);
	plan->starts = g_array_new(FALSE, TRUE, sizeof(guint));
}

/* Whether @c is the only child of @parent that holds text or an image. */
static gboolean
lone(
	const AxisBookNode *parent,
	const AxisBookNode *c
){
	guint i;

	if (c->n_ink == 0)
		return FALSE;
	for (i = 0; i < parent->children->len; i++) {
		const AxisBookNode *o = g_ptr_array_index(parent->children, i);

		if (o != c && o->n_ink > 0)
			return FALSE;
	}
	return TRUE;
}

/* The blocks of @parent's children, a div opened as the split says. */
static void
plan_open(
	Plan         *plan,
	AxisBookNode *parent,
	GPtrArray    *chain,
	guint         depth,
	gboolean      opening
){
	guint i;

	for (i = 0; parent->children != NULL && i < parent->children->len; i++) {
		AxisBookNode *c = g_ptr_array_index(parent->children, i);
		Block block;

		if (opening && c->tag == AXIS_BOOK_TAG_DIV && c->children != NULL && c->children->len > 0 &&
		    depth + 2 <= AXIS_BOOK_CHAPTER_MAX_NESTING && (lone(parent, c) || c->n_marks >= 2 || over(c))) {
			GPtrArray *inner = g_ptr_array_new();
			guint k;

			for (k = 0; chain != NULL && k < chain->len; k++)
				g_ptr_array_add(inner, g_ptr_array_index(chain, k));
			g_ptr_array_add(inner, c);
			g_ptr_array_add(plan->chains, inner);
			plan_open(plan, c, inner, depth + 1, opening);
			continue;
		}
		block.node = c;
		block.chain = chain;
		block.depth = depth;
		g_array_append_val(plan->blocks, block);
	}
}

static guint
start_at(
	const Plan *plan,
	guint       k
){
	return k < plan->starts->len ? g_array_index(plan->starts, guint, k) : plan->blocks->len;
}

/* A new part with no text and no image is joined to the next made from the
 * same raw part; the last such to the one before. */
static void
join_empty(Plan *plan)
{
	GArray *kept = g_array_new(FALSE, TRUE, sizeof(guint));
	gint pending = -1;
	guint k;

	for (k = 0; k < plan->starts->len; k++) {
		guint from = start_at(plan, k);
		guint to = start_at(plan, k + 1);
		guint64 ink = 0;
		guint b;

		for (b = from; b < to; b++)
			ink += g_array_index(plan->blocks, Block, b).node->n_ink;
		if (ink == 0) {
			if (pending < 0)
				pending = (gint)from;
			continue;
		}
		{
			guint s = pending >= 0 ? (guint)pending : from;

			g_array_append_val(kept, s);
		}
		pending = -1;
	}
	if (pending >= 0 && kept->len == 0) {
		guint s = (guint)pending;

		g_array_append_val(kept, s);
	}
	if (kept->len == 0) {
		guint s = 0;

		g_array_append_val(kept, s);
	}
	g_array_index(kept, guint, 0) = 0;
	g_array_unref(plan->starts);
	plan->starts = kept;
}

/* A new part begins at a block that holds a mark. */
static void
cut_marks(Plan *plan)
{
	guint zero = 0;
	guint i;

	g_array_set_size(plan->starts, 0);
	g_array_append_val(plan->starts, zero);
	for (i = 1; i < plan->blocks->len; i++) {
		if (g_array_index(plan->blocks, Block, i).node->n_marks > 0)
			g_array_append_val(plan->starts, i);
	}
}

/* Each part past the size cut at the edges of its blocks. */
static void
cut_size(Plan *plan)
{
	GArray *cut = g_array_new(FALSE, TRUE, sizeof(guint));
	guint k;

	for (k = 0; k < plan->starts->len; k++) {
		guint from = start_at(plan, k);
		guint to = start_at(plan, k + 1);
		guint64 text = 0;
		guint64 nodes = 0;
		guint64 targets = 0;
		guint b;

		g_array_append_val(cut, from);
		for (b = from; b < to; b++) {
			const AxisBookNode *node = g_array_index(plan->blocks, Block, b).node;

			if (b > from && (text + node->text_bytes > BUDGET_TEXT || nodes + node->nodes > BUDGET_NODES ||
			    targets + node->n_targets > BUDGET_TARGETS)) {
				g_array_append_val(cut, b);
				text = nodes = targets = 0;
			}
			text += node->text_bytes;
			nodes += node->nodes;
			targets += node->n_targets;
		}
	}
	g_array_unref(plan->starts);
	plan->starts = cut;
}

/* How a raw part is cut into new parts. */
static gint
plan_part(
	Norm         *n,
	Raw          *raw,
	AxisBookNode *root,
	Plan         *plan
){
	static const Marks sources[] = { MARKS_CONTENTS, MARKS_PAGEBREAKS, MARKS_HEADINGS };
	gboolean split;
	gboolean chosen = FALSE;
	guint i;

	measure(raw, root);
	split = n->raws->len == 1 || root->text_bytes > AXIS_BOOK_NORMALISE_PART_TEXT ||
	        root->nodes - 1 > AXIS_BOOK_NORMALISE_PART_NODES || root->n_targets > AXIS_BOOK_NORMALISE_PART_TARGETS;
	plan_init(plan);
	if (!split) {
		guint zero = 0;

		count_marks(raw, root, MARKS_NONE);
		plan_open(plan, root, NULL, 1, FALSE);
		g_array_append_val(plan->starts, zero);
		return AXIS_BOOK_EXIT_DONE;
	}
	for (i = 0; i < G_N_ELEMENTS(sources) && !chosen; i++) {
		if (sources[i] == MARKS_CONTENTS && g_hash_table_size(raw->contents) == 0)
			continue;
		count_marks(raw, root, sources[i]);
		if (root->n_marks == 0)
			continue;
		plan_clear(plan);
		plan_init(plan);
		plan_open(plan, root, NULL, 1, TRUE);
		cut_marks(plan);
		join_empty(plan);
		chosen = plan->starts->len >= 2;
	}
	if (!chosen) {
		guint zero = 0;

		count_marks(raw, root, MARKS_NONE);
		plan_clear(plan);
		plan_init(plan);
		plan_open(plan, root, NULL, 1, TRUE);
		g_array_append_val(plan->starts, zero);
	}
	for (i = 0; i < plan->blocks->len; i++) {
		if (over(g_array_index(plan->blocks, Block, i).node))
			return fail(n, AXIS_BOOK_EXIT_PAST_BOUND, "a block of a part is larger than a part may be");
	}
	cut_size(plan);
	join_empty(plan);
	return AXIS_BOOK_EXIT_DONE;
}

/* ── Writing a new part ─────────────────────────────────────────── */

typedef struct
{
	Norm       *n;
	Raw        *raw;
	guint       part;	/* the new part, 0-based in the book */
	guint       ids;	/* the bk-N given in it */
	GString    *out;	/* NULL: numbering only (pass two) */
	GHashTable *seen;	/* the wrappers written already, for the raw part */
	gchar      *label;	/* pass two: its first heading's text */
} Emit;

/* Records that the book's id @book_id went to bk-@id of this part; pass
 * three checks that each went where pass two put it. */
static void
record(
	Emit        *e,
	const gchar *book_id,
	guint        id
){
	Target *t = g_hash_table_lookup(e->raw->ids, book_id);

	if (e->out != NULL) {
		if (t == NULL || t->part != e->part || t->id != id)
			e->n->numbering_differs = TRUE;
		return;
	}
	if (t != NULL)
		return;
	t = g_new0(Target, 1);
	t->part = e->part;
	t->id = id;
	g_hash_table_insert(e->raw->ids, g_strdup(book_id), t);
	e->n->n_targets++;
}

/* The targets on empty a that lead to @node instead: every one inside an
 * a, and one too deep for the reader below any other element. */
static gboolean
aliases(
	Emit         *e,
	AxisBookNode *node,
	guint         depth,
	gboolean      in_a,
	gboolean      deep,	/* inside the a, at any depth */
	guint         id
){
	gboolean any = FALSE;
	guint i;

	for (i = 0; node->children != NULL && i < node->children->len; i++) {
		AxisBookNode *c = g_ptr_array_index(node->children, i);

		if (is_marker(c) && is_target(e->raw, c) &&
		    (deep || (!in_a && depth + 1 > AXIS_BOOK_CHAPTER_MAX_NESTING))) {
			any = TRUE;
			if (id > 0)
				record(e, c->book_id, id);
		}
		if (deep && aliases(e, c, depth + 1, TRUE, TRUE, id))
			any = TRUE;
	}
	return any;
}

/* N of bk-N for an element that needs an id, else 0. */
static guint
number(
	Emit         *e,
	AxisBookNode *node,
	guint         depth,
	gboolean      in_a
){
	gboolean deep = node->tag == AXIS_BOOK_TAG_A;
	guint id;

	if (!is_target(e->raw, node) && !aliases(e, node, depth, in_a, deep, 0))
		return 0;
	id = ++e->ids;
	if (is_target(e->raw, node))
		record(e, node->book_id, id);
	aliases(e, node, depth, in_a, deep, id);
	return id;
}

static void
heading_text(
	const AxisBookNode *node,
	GString            *out
){
	guint i;

	if (node->tag == AXIS_BOOK_TAG_TEXT) {
		g_string_append(out, node->text);
		return;
	}
	for (i = 0; node->children != NULL && i < node->children->len; i++)
		heading_text(g_ptr_array_index(node->children, i), out);
}

static gchar *
link_href(
	Emit               *e,
	const AxisBookNode *node
){
	Norm *n = e->n;
	Raw *to;
	Target *t;

	if (node->link != AXIS_BOOK_LINK_ITEM || node->link_item >= n->n_spine || n->spine_raw[node->link_item] < 0)
		return NULL;
	to = raw_at(n, (guint)n->spine_raw[node->link_item]);
	if (node->link_fragment == NULL)
		return g_strdup_printf("part%04u.xhtml", to->first_part + 1);
	t = g_hash_table_lookup(to->ids, node->link_fragment);
	if (t == NULL)
		return NULL;
	if (t->id == 0)
		return g_strdup_printf("part%04u.xhtml", t->part + 1);
	return g_strdup_printf("part%04u.xhtml#bk-%u", t->part + 1, t->id);
}

/* A run of text, through the writer's test hooks. */
static void
emit_text(
	Emit        *e,
	const gchar *text
){
	Norm *n = e->n;
	gboolean ink = ink_of(text, strlen(text)) > 0;

	if (e->out == NULL)
		return;
	if (!n->hook_done && ink && (n->test & AXIS_BOOK_NORMALISE_TEST_DROP_RUN) != 0) {
		n->hook_done = TRUE;
		return;
	}
	if (!n->hook_done && ink && (n->test & AXIS_BOOK_NORMALISE_TEST_ADD_RUN) != 0) {
		n->hook_done = TRUE;
		escape_text(e->out, text);
		g_string_append(e->out, "Added");
		return;
	}
	if (!n->hook_done && ink && (n->test & AXIS_BOOK_NORMALISE_TEST_SWAP_RUNS) != 0) {
		if (n->swap_first == NULL) {
			n->swap_first = g_strdup(text);
			n->swap_at = (gssize)e->out->len;
			return;
		}
		if (strcmp(n->swap_first, text) != 0) {
			g_autoptr(GString) second = g_string_new(NULL);

			escape_text(second, text);
			g_string_insert(e->out, n->swap_at, second->str);
			escape_text(e->out, n->swap_first);
			g_clear_pointer(&n->swap_first, g_free);
			n->hook_done = TRUE;
			return;
		}
	}
	escape_text(e->out, text);
}

static void
emit_open(
	Emit               *e,
	const AxisBookNode *node,
	guint               id
){
	guint i;

	if (e->out == NULL)
		return;
	g_string_append_printf(e->out, "<%s", axis_book_tag_name(node->tag));
	if (id > 0) {
		g_autofree gchar *value = g_strdup_printf("bk-%u", id);

		write_attribute(e->out, "id", value);
	}
	for (i = 0; i < node->n_attributes; i++) {
		if (strcmp(node->attribute_names[i], "id") != 0)
			write_attribute(e->out, node->attribute_names[i], node->attribute_values[i]);
	}
	if (node->tag == AXIS_BOOK_TAG_A) {
		g_autofree gchar *href = link_href(e, node);

		if (href != NULL)
			write_attribute(e->out, "href", href);
	} else if (node->tag == AXIS_BOOK_TAG_IMG) {
		Image *img = g_hash_table_lookup(e->n->images, GUINT_TO_POINTER(node->image_item + 1));
		g_autofree gchar *src = g_strdup_printf("../images/image%04u.%s", img != NULL ? img->number : 0,
		                                        image_extension(img != NULL ? img->type : AXIS_BOOK_IMAGE_NONE));

		write_attribute(e->out, "src", src);
	}
	g_string_append(e->out, axis_book_tag_is_void(node->tag) ? "/>" : ">");
}

static void
emit_node(
	Emit         *e,
	AxisBookNode *node,
	guint         depth,
	gboolean      in_a
){
	guint id;
	guint i;

	if (node->tag == AXIS_BOOK_TAG_TEXT) {
		emit_text(e, node->text);
		return;
	}
	if (node->tag == AXIS_BOOK_TAG_NOTE) {
		if (node->pagebreak || e->out == NULL)
			return;
		if (node->address) {
			g_string_append(e->out, "<bdi class=\"" AXIS_BOOK_ADDRESS_CLASS "\" dir=\"ltr\">");
			escape_text(e->out, node->text);
			g_string_append(e->out, "</bdi>");
		} else {
			g_string_append(e->out, "<span class=\"" AXIS_BOOK_NOTE_CLASS "\">");
			escape_text(e->out, node->text);
			g_string_append(e->out, "</span>");
		}
		return;
	}
	if (is_marker(node)) {
		/* Inside an a, or too deep for the reader: its target is the
		 * element around it (aliases()). */
		if (in_a || depth > AXIS_BOOK_CHAPTER_MAX_NESTING || !is_target(e->raw, node))
			return;
		id = number(e, node, depth, in_a);
		if (e->out != NULL)
			g_string_append_printf(e->out, "<a id=\"bk-%u\"></a>", id);
		return;
	}
	id = number(e, node, depth, in_a);
	if (node->tag == AXIS_BOOK_TAG_IMG && e->out == NULL) {
		Image *img = g_hash_table_lookup(e->n->images, GUINT_TO_POINTER(node->image_item + 1));

		if (img != NULL && img->number == 0) {
			g_ptr_array_add(e->n->image_order, img);
			img->number = e->n->image_order->len;
		}
	}
	if (e->out == NULL && e->label == NULL &&
	    (node->tag == AXIS_BOOK_TAG_H1 || node->tag == AXIS_BOOK_TAG_H2 || node->tag == AXIS_BOOK_TAG_H3)) {
		g_autoptr(GString) text = g_string_new(NULL);
		gchar *label;

		heading_text(node, text);
		label = clean_value(text->str, text->len);
		if (label != NULL && g_utf8_strlen(label, -1) > AXIS_BOOK_CONTENTS_MAX_LABEL) {
			gchar *cut = g_utf8_substring(label, 0, AXIS_BOOK_CONTENTS_MAX_LABEL);

			g_free(label);
			label = cut;
		}
		e->label = label;
	}
	emit_open(e, node, id);
	if (axis_book_tag_is_void(node->tag))
		return;
	for (i = 0; node->children != NULL && i < node->children->len; i++)
		emit_node(e, g_ptr_array_index(node->children, i), depth + 1, in_a || node->tag == AXIS_BOOK_TAG_A);
	if (e->out != NULL)
		g_string_append_printf(e->out, "</%s>", axis_book_tag_name(node->tag));
}

/* New part @k of @plan: its wrappers opened as its blocks need them, each
 * wrapper's id given only where it is first written. */
static void
emit_part(
	Emit       *e,
	const Plan *plan,
	guint       k
){
	guint from = start_at(plan, k);
	guint to = start_at(plan, k + 1);
	GPtrArray *open = NULL;
	guint depth = 0;
	guint b;

	if (e->out != NULL) {
		g_string_append(e->out, "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!DOCTYPE html>\n<html xmlns=\""
		                NS_XHTML "\"");
		write_attribute(e->out, "lang", e->n->language);
		write_attribute(e->out, "xml:lang", e->n->language);
		g_string_append(e->out, "><head><meta charset=\"utf-8\"/><title>");
		escape_text(e->out, e->n->title);
		g_string_append(e->out, "</title></head><body>");
	}
	for (b = from; b < to; b++) {
		const Block *block = &g_array_index(plan->blocks, Block, b);
		guint want = block->chain != NULL ? block->chain->len : 0;
		guint same = 0;

		while (same < depth && same < want && g_ptr_array_index(open, same) == g_ptr_array_index(block->chain, same))
			same++;
		while (depth > same) {
			if (e->out != NULL)
				g_string_append(e->out, "</div>");
			depth--;
		}
		while (depth < want) {
			AxisBookNode *wrapper = g_ptr_array_index(block->chain, depth);
			guint id = 0;

			if (!g_hash_table_contains(e->seen, wrapper)) {
				g_hash_table_add(e->seen, wrapper);
				id = number(e, wrapper, depth + 1, FALSE);
			}
			emit_open(e, wrapper, id);
			depth++;
		}
		open = block->chain;
		emit_node(e, block->node, block->depth, FALSE);
	}
	while (depth > 0) {
		if (e->out != NULL)
			g_string_append(e->out, "</div>");
		depth--;
	}
	if (e->out != NULL) {
		g_string_append(e->out, "</body></html>\n");
		/* The swap hook found no second run in this part: the first goes
		 * back where it was. */
		if (e->n->swap_first != NULL) {
			g_autoptr(GString) first = g_string_new(NULL);

			escape_text(first, e->n->swap_first);
			g_string_insert(e->out, e->n->swap_at, first->str);
			g_clear_pointer(&e->n->swap_first, g_free);
		}
	}
}

/* ── The passes ─────────────────────────────────────────────────── */

static void
collect_links(
	Norm               *n,
	const AxisBookNode *node
){
	guint i;

	if (node->tag == AXIS_BOOK_TAG_A && node->link == AXIS_BOOK_LINK_ITEM && node->link_fragment != NULL &&
	    node->link_item < n->n_spine && n->spine_raw[node->link_item] >= 0) {
		Raw *to = raw_at(n, (guint)n->spine_raw[node->link_item]);

		g_hash_table_add(to->targets, g_strdup(node->link_fragment));
	}
	for (i = 0; node->children != NULL && i < node->children->len; i++)
		collect_links(n, g_ptr_array_index(node->children, i));
}

/* Pass one: the targets that the links name. */
static gint
pass_one(Norm *n)
{
	guint r;

	n->pass_elements = 0;
	for (r = 0; r < n->raws->len; r++) {
		Raw *raw = raw_at(n, r);
		g_autofree gchar *bytes = NULL;
		gsize length = 0;
		AxisBookNode *root = NULL;
		gint code;

		code = read_raw(n, raw, &bytes, &length);
		if (code != AXIS_BOOK_EXIT_DONE)
			return code;
		code = rebuild(n, raw, bytes, length, &root, NULL);
		if (code != AXIS_BOOK_EXIT_DONE)
			return code;
		collect_links(n, root);
		axis_book_node_free(root);
	}
	return AXIS_BOOK_EXIT_DONE;
}

/* Pass two: each raw part's split, its targets numbered, its images. */
static gint
pass_two(Norm *n)
{
	guint r;

	n->pass_elements = 0;
	for (r = 0; r < n->raws->len; r++) {
		Raw *raw = raw_at(n, r);
		g_autofree gchar *bytes = NULL;
		gsize length = 0;
		AxisBookNode *root = NULL;
		Plan plan;
		Emit e;
		guint k;
		gint code;

		code = read_raw(n, raw, &bytes, &length);
		if (code != AXIS_BOOK_EXIT_DONE)
			return code;
		code = rebuild(n, raw, bytes, length, &root, NULL);
		if (code != AXIS_BOOK_EXIT_DONE)
			return code;
		memset(&plan, 0, sizeof(plan));
		code = plan_part(n, raw, root, &plan);
		if (code != AXIS_BOOK_EXIT_DONE) {
			plan_clear(&plan);
			axis_book_node_free(root);
			return code;
		}
		raw->first_part = n->n_parts;
		raw->n_parts = plan.starts->len;
		if (n->n_parts + raw->n_parts > AXIS_BOOK_NORMALISE_MAX_PARTS) {
			plan_clear(&plan);
			axis_book_node_free(root);
			return fail(n, AXIS_BOOK_EXIT_PAST_BOUND, "the book would need more parts than an EPUB may have");
		}
		memset(&e, 0, sizeof(e));
		e.n = n;
		e.raw = raw;
		e.seen = g_hash_table_new(g_direct_hash, g_direct_equal);
		for (k = 0; k < plan.starts->len && code == AXIS_BOOK_EXIT_DONE; k++) {
			e.part = n->n_parts + k;
			e.ids = 0;
			e.label = NULL;
			emit_part(&e, &plan, k);
			g_ptr_array_add(n->labels, e.label);
			if (e.ids > AXIS_BOOK_NORMALISE_PART_TARGETS)
				code = fail(n, AXIS_BOOK_EXIT_PAST_BOUND, "a part has more targets than the reader numbers");
			else if (n->n_targets > AXIS_BOOK_NORMALISE_MAX_TARGETS)
				code = fail(n, AXIS_BOOK_EXIT_PAST_BOUND, "the book has more targets than the normaliser keeps");
		}
		n->n_parts += raw->n_parts;
		g_hash_table_unref(e.seen);
		plan_clear(&plan);
		axis_book_node_free(root);
		if (code != AXIS_BOOK_EXIT_DONE)
			return code;
	}
	return AXIS_BOOK_EXIT_DONE;
}

/* Pass three: each new part written and its text checked. */
static gint
pass_three(
	Norm              *n,
	AxisBookZipWriter *zip
){
	guint r;

	n->pass_elements = 0;
	n->mends = 0;
	for (r = 0; r < n->raws->len; r++) {
		Raw *raw = raw_at(n, r);
		g_autofree gchar *bytes = NULL;
		gsize length = 0;
		AxisBookNode *root = NULL;
		Buffer text = { NULL, 0, 0, FALSE };
		gsize checked = 0;
		Plan plan;
		Emit e;
		guint mends = 0;
		guint k;
		gint code;

		code = read_raw(n, raw, &bytes, &length);
		if (code != AXIS_BOOK_EXIT_DONE)
			return code;
		text.data = g_try_malloc(length + 1);
		if (text.data == NULL || !can_have(n, length + 1)) {
			g_free(text.data);
			return fail(n, AXIS_BOOK_EXIT_PAST_BOUND, "a buffer of the text check could not be had");
		}
		text.size = length + 1;
		text.data[0] = '\0';
		code = raw_side(n, bytes, length, &text);
		if (code == AXIS_BOOK_EXIT_DONE)
			code = rebuild(n, raw, bytes, length, &root, &mends);
		if (code != AXIS_BOOK_EXIT_DONE) {
			g_free(text.data);
			return code;
		}
		n->mends += mends;
		memset(&plan, 0, sizeof(plan));
		code = plan_part(n, raw, root, &plan);
		if (code == AXIS_BOOK_EXIT_DONE && plan.starts->len != raw->n_parts)
			code = fail(n, AXIS_BOOK_EXIT_NOT_WHOLE, "a part was cut otherwise the second time");
		memset(&e, 0, sizeof(e));
		e.n = n;
		e.raw = raw;
		e.seen = g_hash_table_new(g_direct_hash, g_direct_equal);
		for (k = 0; code == AXIS_BOOK_EXIT_DONE && k < plan.starts->len; k++) {
			g_autoptr(GString) out = g_string_new(NULL);
			g_autoptr(GString) written = g_string_new(NULL);
			g_autofree gchar *name = g_strdup_printf("OEBPS/text/part%04u.xhtml", raw->first_part + k + 1);

			e.part = raw->first_part + k;
			e.ids = 0;
			e.out = out;
			emit_part(&e, &plan, k);
			if (n->numbering_differs) {
				code = fail(n, AXIS_BOOK_EXIT_NOT_WHOLE, "a part's ids were given otherwise the second time");
				break;
			}
			if (!new_side(out->str, out->len, written)) {
				code = fail(n, AXIS_BOOK_EXIT_NOT_WHOLE, "a part that Axis wrote is not read back");
				break;
			}
			if (checked + written->len > text.length || memcmp(text.data + checked, written->str, written->len) != 0) {
				code = fail(n, AXIS_BOOK_EXIT_TEXT_CHANGED, "the text of a part is not the text before");
				break;
			}
			checked += written->len;
			if (!axis_book_zip_writer_add(zip, name, (const guint8 *)out->str, out->len, TRUE))
				code = fail(n, AXIS_BOOK_EXIT_PAST_BOUND, "the new EPUB cannot be written within its bounds");
		}
		if (code == AXIS_BOOK_EXIT_DONE && checked != text.length)
			code = fail(n, AXIS_BOOK_EXIT_TEXT_CHANGED, "the text of a part is not the text before");
		g_hash_table_unref(e.seen);
		plan_clear(&plan);
		axis_book_node_free(root);
		g_free(text.data);
		if (code != AXIS_BOOK_EXIT_DONE)
			return code;
	}
	return AXIS_BOOK_EXIT_DONE;
}

/* ── The raw package document and the contents ──────────────────── */

typedef struct
{
	gchar   *title;
	GString *authors;
	gchar   *language;
	gchar   *cover;
} RawMeta;

static void
raw_meta_read(
	Norm    *n,
	RawMeta *meta
){
	gsize length = 0;
	const gchar *bytes = axis_book_epub_get_package(n->epub, &length);
	AxisXmlLimits limits = axis_book_epub_xml_limits(length);
	g_autoptr(AxisXmlReader) reader = axis_xml_reader_new(bytes, length, &limits);
	g_autoptr(GString) text = g_string_new(NULL);
	AxisXmlEvent event;
	guint metadata = 0;	/* the depth of metadata */
	guint taking = 0;	/* the depth of the element whose text is taken */
	gint which = 0;	/* 1 title, 2 creator, 3 language */

	meta->authors = g_string_new(NULL);
	while ((event = axis_xml_reader_next(reader)) != AXIS_XML_DONE && event != AXIS_XML_ERROR) {
		const gchar *name;
		const gchar *local;

		if (event == AXIS_XML_TEXT) {
			if (taking > 0 && text->len < AXIS_BOOK_FILE_MAX_TEXT) {
				gsize t = 0;
				const gchar *s = axis_xml_reader_text(reader, &t);

				g_string_append_len(text, s, (gssize)MIN(t, AXIS_BOOK_FILE_MAX_TEXT - text->len));
			}
			continue;
		}
		name = axis_xml_reader_name(reader);
		local = strchr(name, ':') != NULL ? strchr(name, ':') + 1 : name;
		if (event == AXIS_XML_START) {
			if (strcmp(local, "metadata") == 0 && metadata == 0)
				metadata = axis_xml_reader_depth(reader);
			if (metadata == 0 || taking > 0)
				continue;
			if (strcmp(local, "meta") == 0 && g_strcmp0(axis_xml_reader_attribute(reader, "name"), "cover") == 0 &&
			    meta->cover == NULL && axis_xml_reader_attribute(reader, "content") != NULL)
				meta->cover = g_strdup(axis_xml_reader_attribute(reader, "content"));
			which = strcmp(local, "title") == 0 ? 1 : strcmp(local, "creator") == 0 ? 2 :
			        strcmp(local, "language") == 0 ? 3 : 0;
			if (which != 0) {
				taking = axis_xml_reader_depth(reader);
				g_string_truncate(text, 0);
			}
			continue;
		}
		if (taking > 0 && axis_xml_reader_depth(reader) == taking) {
			gchar *value = clean_value(text->str, text->len);

			taking = 0;
			if (value == NULL)
				continue;
			if (which == 1 && meta->title == NULL) {
				meta->title = value;
			} else if (which == 2 && meta->authors->len < AXIS_BOOK_FILE_MAX_TEXT) {
				if (meta->authors->len > 0)
					g_string_append(meta->authors, ", ");
				g_string_append(meta->authors, value);
				g_free(value);
			} else if (which == 3 && meta->language == NULL && language_valid(value)) {
				meta->language = value;
			} else {
				g_free(value);
			}
		}
		if (metadata > 0 && axis_xml_reader_depth(reader) == metadata)
			metadata = 0;
	}
}

/* The words, the raw package document's, else Axis's defaults. */
static void
settle_words(Norm *n)
{
	RawMeta meta;
	guint8 digest[32];
	gsize digest_length = sizeof(digest);
	g_autoptr(GChecksum) sum = NULL;
	guint i;

	memset(&meta, 0, sizeof(meta));
	raw_meta_read(n, &meta);
	n->title = g_strdup(n->words.title != NULL ? n->words.title : meta.title != NULL ? meta.title : "Untitled");
	n->authors = g_ptr_array_new_with_free_func(g_free);
	for (i = 0; n->words.authors != NULL && i < n->words.authors->len; i++)
		g_ptr_array_add(n->authors, g_strdup(g_ptr_array_index(n->words.authors, i)));
	if (n->authors->len == 0 && meta.authors->len > 0)
		g_ptr_array_add(n->authors, g_strdup(meta.authors->str));
	n->language = g_strdup(n->words.language != NULL ? n->words.language :
	                       meta.language != NULL ? meta.language : "und");
	n->raw_cover = g_steal_pointer(&meta.cover);
	/* urn:uuid: of version 8, from the first 16 bytes of the book's file's
	 * SHA-256, else of the raw package document's. */
	if (n->words.sha256 != NULL) {
		for (i = 0; i < 32; i++)
			digest[i] = (guint8)(g_ascii_xdigit_value(n->words.sha256[2 * i]) * 16 +
			                     g_ascii_xdigit_value(n->words.sha256[2 * i + 1]));
	} else {
		gsize length = 0;
		const gchar *package = axis_book_epub_get_package(n->epub, &length);

		sum = g_checksum_new(G_CHECKSUM_SHA256);
		g_checksum_update(sum, (const guchar *)package, (gssize)length);
		g_checksum_get_digest(sum, digest, &digest_length);
	}
	digest[6] = (guint8)((digest[6] & 0x0f) | 0x80);
	digest[8] = (guint8)((digest[8] & 0x3f) | 0x80);
	n->identifier = g_strdup_printf("urn:uuid:%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
	                                digest[0], digest[1], digest[2], digest[3], digest[4], digest[5], digest[6],
	                                digest[7], digest[8], digest[9], digest[10], digest[11], digest[12], digest[13],
	                                digest[14], digest[15]);
	g_free(meta.title);
	g_string_free(meta.authors, TRUE);
	g_free(meta.language);
}

/* The raw contents: the navigation document, else the NCX; none when
 * neither is read. */
static void
read_contents(Norm *n)
{
	gint items[2];
	AxisBookContentsForm forms[2] = { AXIS_BOOK_CONTENTS_NAV, AXIS_BOOK_CONTENTS_NCX };
	guint f;
	guint i;

	items[0] = axis_book_epub_get_nav(n->epub);
	items[1] = axis_book_epub_get_ncx(n->epub);
	for (f = 0; f < 2 && n->contents == NULL; f++) {
		const AxisBookEpubItem *item;
		g_autofree gchar *bytes = NULL;
		gsize length = 0;
		const gchar *problem = NULL;
		GPtrArray *entries = NULL;

		if (items[f] < 0)
			continue;
		item = axis_book_epub_get_item(n->epub, (guint)items[f]);
		if (item->name == NULL ||
		    axis_book_epub_read_item(n->epub, &n->source, (guint)items[f], AXIS_BOOK_FILE_MAX_XML, &bytes, &length,
		                             &problem) != AXIS_BOOK_FILE_OK)
			continue;
		if (axis_book_contents_read(forms[f], bytes, length, item->name, &entries, &problem) && entries->len > 0)
			n->contents = entries;
		else if (entries != NULL)
			g_ptr_array_unref(entries);
	}
	for (i = 0; n->contents != NULL && i < n->contents->len; i++) {
		AxisBookContentsEntry *entry = g_ptr_array_index(n->contents, i);
		gint spine = entry->name != NULL ? norm_spine_of(entry->name, n) : -1;
		Raw *raw;

		if (spine < 0 || entry->fragment == NULL || entry->fragment[0] == '\0')
			continue;
		raw = raw_at(n, (guint)n->spine_raw[spine]);
		g_hash_table_add(raw->targets, g_strdup(entry->fragment));
		g_hash_table_add(raw->contents, g_strdup(entry->fragment));
	}
}

/* ── The documents of the package ───────────────────────────────── */

typedef struct
{
	guint  level;
	gchar *label;
	gchar *href;	/* from OEBPS/ */
} Entry;

static void
entry_free(Entry *entry)
{
	g_free(entry->label);
	g_free(entry->href);
	g_free(entry);
}

/* The contents of the new EPUB: the raw contents resolved to the new parts,
 * else one entry for each part. */
static GPtrArray *
new_contents(Norm *n)
{
	GPtrArray *entries = g_ptr_array_new_with_free_func((GDestroyNotify)entry_free);
	guint level = 0;
	guint i;

	for (i = 0; n->contents != NULL && i < n->contents->len; i++) {
		AxisBookContentsEntry *c = g_ptr_array_index(n->contents, i);
		gint spine = c->name != NULL ? norm_spine_of(c->name, n) : -1;
		Raw *raw;
		Target *t = NULL;
		guint part;
		Entry *entry;

		if (spine < 0)
			continue;
		raw = raw_at(n, (guint)n->spine_raw[spine]);
		if (c->fragment != NULL)
			t = g_hash_table_lookup(raw->ids, c->fragment);
		part = t != NULL ? t->part : raw->first_part;
		entry = g_new0(Entry, 1);
		entry->level = MIN(c->level, level + 1);
		entry->level = MAX(entry->level, 1);
		level = entry->level;
		entry->label = c->label != NULL ? clean_value(c->label, strlen(c->label)) : NULL;
		if (entry->label == NULL)
			entry->label = g_strdup_printf("Part %u", part + 1);
		if (t != NULL && t->id > 0)
			entry->href = g_strdup_printf("text/part%04u.xhtml#bk-%u", part + 1, t->id);
		else
			entry->href = g_strdup_printf("text/part%04u.xhtml", part + 1);
		g_ptr_array_add(entries, entry);
	}
	if (entries->len > 0)
		return entries;
	for (i = 0; i < n->n_parts; i++) {
		Entry *entry = g_new0(Entry, 1);
		const gchar *label = g_ptr_array_index(n->labels, i);

		entry->level = 1;
		entry->label = label != NULL ? g_strdup(label) : g_strdup_printf("Part %u", i + 1);
		entry->href = g_strdup_printf("text/part%04u.xhtml", i + 1);
		g_ptr_array_add(entries, entry);
	}
	return entries;
}

/* Nested lists of @entries, @open and @close around each level. */
static void
write_levels(
	GString     *out,
	GPtrArray   *entries,
	gboolean     ncx
){
	guint current = 0;
	guint i;

	for (i = 0; i < entries->len; i++) {
		Entry *entry = g_ptr_array_index(entries, i);

		if (i > 0 && entry->level > current) {
			if (!ncx)
				g_string_append(out, "<ol>");
		} else if (i > 0) {
			g_string_append(out, ncx ? "</navPoint>" : "</li>");
			while (current > entry->level) {
				g_string_append(out, ncx ? "</navPoint>" : "</ol></li>");
				current--;
			}
		}
		current = entry->level;
		if (ncx) {
			g_string_append_printf(out, "<navPoint id=\"navpoint%u\" playOrder=\"%u\"><navLabel><text>", i + 1, i + 1);
			escape_text(out, entry->label);
			g_string_append(out, "</text></navLabel><content");
			write_attribute(out, "src", entry->href);
			g_string_append(out, "/>");
		} else {
			g_string_append(out, "<li><a");
			write_attribute(out, "href", entry->href);
			g_string_append_c(out, '>');
			escape_text(out, entry->label);
			g_string_append(out, "</a>");
		}
	}
	if (entries->len > 0)
		g_string_append(out, ncx ? "</navPoint>" : "</li>");
	while (current > 1) {
		g_string_append(out, ncx ? "</navPoint>" : "</ol></li>");
		current--;
	}
}

static gchar *
package_document(Norm *n)
{
	GString *out = g_string_new("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
	                            "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" "
	                            "unique-identifier=\"uid\"");
	guint i;
	Image *cover = NULL;

	write_attribute(out, "xml:lang", n->language);
	g_string_append(out, "><metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:identifier id=\"uid\">");
	escape_text(out, n->identifier);
	g_string_append(out, "</dc:identifier>");
	if (n->words.isbn != NULL) {
		g_string_append(out, "<dc:identifier>urn:isbn:");
		escape_text(out, n->words.isbn);
		g_string_append(out, "</dc:identifier>");
	}
	g_string_append(out, "<dc:title>");
	escape_text(out, n->title);
	g_string_append(out, "</dc:title>");
	for (i = 0; i < n->authors->len; i++) {
		g_string_append(out, "<dc:creator>");
		escape_text(out, g_ptr_array_index(n->authors, i));
		g_string_append(out, "</dc:creator>");
	}
	g_string_append(out, "<dc:language>");
	escape_text(out, n->language);
	g_string_append(out, "</dc:language><meta property=\"dcterms:modified\">");
	escape_text(out, n->words.modified != NULL ? n->words.modified : DEFAULT_MODIFIED);
	g_string_append(out, "</meta>");
	for (i = 0; i < n->image_order->len; i++) {
		Image *img = g_ptr_array_index(n->image_order, i);

		if (img->cover)
			cover = img;
	}
	if (cover != NULL)
		g_string_append_printf(out, "<meta name=\"cover\" content=\"image%04u\"/>", cover->number);
	g_string_append(out, "</metadata><manifest>"
	                "<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>"
	                "<item id=\"ncx\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/>");
	for (i = 0; i < n->n_parts; i++)
		g_string_append_printf(out, "<item id=\"part%04u\" href=\"text/part%04u.xhtml\" "
		                       "media-type=\"application/xhtml+xml\"/>", i + 1, i + 1);
	for (i = 0; i < n->image_order->len; i++) {
		Image *img = g_ptr_array_index(n->image_order, i);

		g_string_append_printf(out, "<item id=\"image%04u\" href=\"images/image%04u.%s\" media-type=\"%s\"%s/>",
		                       img->number, img->number, image_extension(img->type),
		                       axis_book_image_content_type(img->type), img->cover ? " properties=\"cover-image\"" : "");
	}
	g_string_append(out, "</manifest><spine toc=\"ncx\">");
	for (i = 0; i < n->n_parts; i++)
		g_string_append_printf(out, "<itemref idref=\"part%04u\"/>", i + 1);
	g_string_append(out, "</spine></package>\n");
	return g_string_free(out, FALSE);
}

static gchar *
nav_document(
	Norm      *n,
	GPtrArray *entries
){
	GString *out = g_string_new("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!DOCTYPE html>\n<html xmlns=\""
	                            NS_XHTML "\" xmlns:epub=\"http://www.idpf.org/2007/ops\"");

	write_attribute(out, "lang", n->language);
	write_attribute(out, "xml:lang", n->language);
	g_string_append(out, "><head><meta charset=\"utf-8\"/><title>");
	escape_text(out, n->title);
	g_string_append(out, "</title></head><body><nav epub:type=\"toc\" id=\"toc\"><h1>Contents</h1><ol>");
	write_levels(out, entries, FALSE);
	g_string_append(out, "</ol></nav></body></html>\n");
	return g_string_free(out, FALSE);
}

static gchar *
ncx_document(
	Norm      *n,
	GPtrArray *entries
){
	GString *out = g_string_new("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
	                            "<ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\" version=\"2005-1\"><head>"
	                            "<meta name=\"dtb:uid\"");
	guint depth = 1;
	guint i;

	for (i = 0; i < entries->len; i++)
		depth = MAX(depth, ((Entry *)g_ptr_array_index(entries, i))->level);
	write_attribute(out, "content", n->identifier);
	g_string_append_printf(out, "/><meta name=\"dtb:depth\" content=\"%u\"/>"
	                       "<meta name=\"dtb:totalPageCount\" content=\"0\"/>"
	                       "<meta name=\"dtb:maxPageNumber\" content=\"0\"/></head><docTitle><text>", depth);
	escape_text(out, n->title);
	g_string_append(out, "</text></docTitle><navMap>");
	write_levels(out, entries, TRUE);
	g_string_append(out, "</navMap></ncx>\n");
	return g_string_free(out, FALSE);
}

/* The cover of the raw package, when it passes its checks: numbered after
 * the images that the parts name, when none names it. */
static void
take_cover(Norm *n)
{
	guint count = axis_book_epub_get_n_items(n->epub);
	gint found = -1;
	guint i;
	Image *img;

	for (i = 0; i < count; i++) {
		const AxisBookEpubItem *item = axis_book_epub_get_item(n->epub, i);
		g_auto(GStrv) words = g_strsplit(item->properties, " ", -1);

		if (n->raw_cover != NULL && strcmp(item->id, n->raw_cover) == 0) {
			found = (gint)i;
			break;
		}
		if (found < 0 && g_strv_contains((const gchar *const *)words, "cover-image"))
			found = (gint)i;
	}
	if (found < 0)
		return;
	img = image_check(n, (guint)found);
	if (img->state <= 0)
		return;
	img->cover = TRUE;
	if (img->number == 0) {
		g_ptr_array_add(n->image_order, img);
		img->number = n->image_order->len;
	}
}

static gint
add_images(
	Norm              *n,
	AxisBookZipWriter *zip
){
	guint i;

	for (i = 0; i < n->image_order->len; i++) {
		Image *img = g_ptr_array_index(n->image_order, i);
		g_autofree gchar *bytes = NULL;
		g_autofree gchar *name = g_strdup_printf("OEBPS/images/image%04u.%s", img->number, image_extension(img->type));
		gsize length = 0;
		const gchar *problem = NULL;

		if (axis_book_epub_read_item(n->epub, &n->source, img->item, AXIS_BOOK_IMAGE_MAX_BYTES, &bytes, &length,
		                             &problem) != AXIS_BOOK_FILE_OK)
			return fail(n, AXIS_BOOK_EXIT_NOT_EPUB, problem);
		if (!axis_book_zip_writer_add(zip, name, (const guint8 *)bytes, length, TRUE))
			return fail(n, AXIS_BOOK_EXIT_PAST_BOUND, "the new EPUB cannot be written within its bounds");
	}
	return AXIS_BOOK_EXIT_DONE;
}

/* ── The run ────────────────────────────────────────────────────── */

static void
raw_free(Raw *raw)
{
	g_hash_table_unref(raw->targets);
	g_hash_table_unref(raw->contents);
	g_hash_table_unref(raw->ids);
}

static gint
open_raw(Norm *n)
{
	const gchar *problem = NULL;
	guint i;

	if (axis_book_epub_open(&n->source, &n->epub, &problem) != AXIS_BOOK_FILE_OK)
		return fail(n, AXIS_BOOK_EXIT_NOT_EPUB, problem);
	if (axis_book_epub_read_structure(n->epub, &problem) != AXIS_BOOK_FILE_OK)
		return fail(n, AXIS_BOOK_EXIT_NOT_EPUB, problem);
	n->n_spine = axis_book_epub_get_n_spine(n->epub);
	n->spine_raw = g_new(gint, MAX(n->n_spine, 1));
	for (i = 0; i < n->n_spine; i++) {
		const AxisBookEpubSpine *s = axis_book_epub_get_spine(n->epub, i);
		const AxisBookEpubItem *item = axis_book_epub_get_item(n->epub, s->item);
		Raw raw;

		n->spine_raw[i] = -1;
		/* A part that is not XHTML is in neither side of the text check: it
		 * is refused, not skipped (S4 of the review of task 13.12). */
		if (strcmp(item->media_type, "application/xhtml+xml") != 0)
			return fail(n, AXIS_BOOK_EXIT_PART_REFUSED, "a part of the spine is not XHTML");
		if (item->entry < 0 || item->name == NULL)
			return fail(n, AXIS_BOOK_EXIT_NOT_EPUB, "a part of the spine has no entry");
		memset(&raw, 0, sizeof(raw));
		raw.spine = i;
		raw.item = s->item;
		raw.name = item->name;
		raw.size = axis_book_epub_get_item_size(n->epub, s->item);
		if (raw.size > AXIS_BOOK_NORMALISE_MAX_PART_BYTES)
			return fail(n, AXIS_BOOK_EXIT_PAST_BOUND, "a part is larger than the normaliser reads");
		n->inflated += raw.size;
		if (n->inflated > AXIS_BOOK_NORMALISE_MAX_RAW_BYTES)
			return fail(n, AXIS_BOOK_EXIT_PAST_BOUND, "the raw file is larger than the normaliser reads");
		raw.targets = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
		raw.contents = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
		raw.ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
		n->spine_raw[i] = (gint)n->raws->len;
		g_array_append_val(n->raws, raw);
	}
	if (n->raws->len == 0)
		return fail(n, AXIS_BOOK_EXIT_NOT_EPUB, "the spine has no XHTML part");
	return AXIS_BOOK_EXIT_DONE;
}

static gint
normalise(
	Norm        *n,
	GByteArray **out
){
	g_autoptr(AxisBookZipWriter) zip = NULL;
	g_autoptr(GPtrArray) entries = NULL;
	g_autofree gchar *package = NULL;
	g_autofree gchar *nav = NULL;
	g_autofree gchar *ncx = NULL;
	GByteArray *bytes;
	AxisBookMemorySource check;
	const gchar *problem = NULL;
	gint code;

	code = open_raw(n);
	if (code != AXIS_BOOK_EXIT_DONE)
		return code;
	settle_words(n);
	read_contents(n);
	if (n->read_failed)
		return fail(n, AXIS_BOOK_EXIT_IO, NULL);
	code = pass_one(n);
	if (code == AXIS_BOOK_EXIT_DONE)
		code = pass_two(n);
	if (code != AXIS_BOOK_EXIT_DONE)
		return code;
	take_cover(n);
	if (n->read_failed || n->past)
		return fail(n, AXIS_BOOK_EXIT_PAST_BOUND, "the raw file is larger than the normaliser reads");

	zip = axis_book_zip_writer_new_memory();
	entries = new_contents(n);
	package = package_document(n);
	nav = nav_document(n, entries);
	ncx = ncx_document(n, entries);
	if (!axis_book_zip_writer_add(zip, "mimetype", (const guint8 *)"application/epub+zip", 20, FALSE) ||
	    !axis_book_zip_writer_add(zip, "META-INF/container.xml", (const guint8 *)CONTAINER_XML,
	                              strlen(CONTAINER_XML), TRUE) ||
	    !axis_book_zip_writer_add(zip, "OEBPS/package.opf", (const guint8 *)package, strlen(package), TRUE) ||
	    !axis_book_zip_writer_add(zip, "OEBPS/nav.xhtml", (const guint8 *)nav, strlen(nav), TRUE) ||
	    !axis_book_zip_writer_add(zip, "OEBPS/toc.ncx", (const guint8 *)ncx, strlen(ncx), TRUE))
		return fail(n, AXIS_BOOK_EXIT_PAST_BOUND, "the new EPUB cannot be written within its bounds");
	code = pass_three(n, zip);
	if (code == AXIS_BOOK_EXIT_DONE)
		code = add_images(n, zip);
	if (code != AXIS_BOOK_EXIT_DONE)
		return code;
	if (!axis_book_zip_writer_finish(zip))
		return fail(n, AXIS_BOOK_EXIT_PAST_BOUND, "the new EPUB cannot be written within its bounds");
	bytes = axis_book_zip_writer_steal(zip);
	if (bytes == NULL)
		return fail(n, AXIS_BOOK_EXIT_PAST_BOUND, "the new EPUB cannot be written within its bounds");
	axis_book_source_init_memory(&check, bytes->data, bytes->len);
	if (!axis_book_shown_whole(&check.source, &problem)) {
		g_byte_array_unref(bytes);
		return fail(n, AXIS_BOOK_EXIT_NOT_WHOLE, problem);
	}
	*out = bytes;
	return AXIS_BOOK_EXIT_DONE;
}

gint
axis_book_normalise_source(
	const AxisBookSource           *src,
	const gchar                    *words,
	gsize                           words_length,
	const AxisBookNormaliseOptions *options,
	GByteArray                    **out,
	AxisBookNormaliseReport        *report
){
	Norm n;
	GByteArray *bytes = NULL;
	gint code;
	guint i;

	if (out != NULL)
		*out = NULL;
	memset(&n, 0, sizeof(n));
	n.inner = src;
	n.source.size = src->size;
	n.source.read_at = recording_read_at;
	n.source.data = &n;
	n.test = options != NULL ? options->test : 0;
	n.raws = g_array_new(FALSE, TRUE, sizeof(Raw));
	n.images = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
	n.image_order = g_ptr_array_new();
	n.labels = g_ptr_array_new_with_free_func(g_free);
	n.swap_at = -1;
	words_read(&n.words, words != NULL ? words : "", words != NULL ? words_length : 0);

	code = normalise(&n, &bytes);
	if (report != NULL) {
		memset(report, 0, sizeof(*report));
		report->mends = n.mends;
		report->parts = n.n_parts;
		report->images = n.image_order->len;
		report->problem = n.problem;
	}
	if (report != NULL) {
		GHashTableIter iter;
		gpointer value;

		g_hash_table_iter_init(&iter, n.images);
		while (g_hash_table_iter_next(&iter, NULL, &value)) {
			if (((Image *)value)->state < 0)
				report->images_dropped++;
		}
	}
	if (code == AXIS_BOOK_EXIT_DONE && out != NULL)
		*out = bytes;
	else if (bytes != NULL)
		g_byte_array_unref(bytes);

	for (i = 0; i < n.raws->len; i++)
		raw_free(raw_at(&n, i));
	g_array_unref(n.raws);
	g_free(n.spine_raw);
	g_hash_table_unref(n.images);
	g_ptr_array_unref(n.image_order);
	g_ptr_array_unref(n.labels);
	if (n.contents != NULL)
		g_ptr_array_unref(n.contents);
	if (n.epub != NULL)
		axis_book_epub_unref(n.epub);
	words_clear(&n.words);
	g_free(n.title);
	if (n.authors != NULL)
		g_ptr_array_unref(n.authors);
	g_free(n.language);
	g_free(n.identifier);
	g_free(n.raw_cover);
	g_free(n.swap_first);
	return code;
}

gint
axis_book_normalise_bytes(
	const guint8                   *raw,
	gsize                           raw_length,
	const gchar                    *words,
	gsize                           words_length,
	const AxisBookNormaliseOptions *options,
	GByteArray                    **out,
	AxisBookNormaliseReport        *report
){
	AxisBookMemorySource src;

	axis_book_source_init_memory(&src, raw, raw_length);
	return axis_book_normalise_source(&src.source, words, words_length, options, out, report);
}

/* ── Descriptors ────────────────────────────────────────────────── */

typedef struct
{
	gint fd;
} FdSource;

static gssize
fd_read_at(
	gpointer  data,
	guint64   offset,
	guint8   *buffer,
	gsize     length
){
	FdSource *s = data;
	gsize done = 0;

	while (done < length) {
		gssize got = pread(s->fd, buffer + done, length - done, (off_t)(offset + done));

		if (got < 0 && errno == EINTR)
			continue;
		if (got < 0)
			return -1;
		if (got == 0)
			break;
		done += (gsize)got;
	}
	return (gssize)done;
}

static gboolean
write_all(
	gint          fd,
	const guint8 *data,
	gsize         length,
	gint         *write_errno
){
	gsize done = 0;

	while (done < length) {
		gssize w = write(fd, data + done, length - done);

		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0) {
			*write_errno = w < 0 ? errno : EIO;
			return FALSE;
		}
		done += (gsize)w;
	}
	if (fsync(fd) != 0 && errno != EINVAL && errno != EROFS) {
		*write_errno = errno;
		return FALSE;
	}
	return TRUE;
}

gint
axis_book_normalise_run(
	gint                            in_fd,
	gint                            out_fd,
	gint                            words_fd,
	const AxisBookNormaliseOptions *options,
	AxisBookNormaliseReport        *report
){
	AxisBookNormaliseReport own;
	struct stat st;
	FdSource fd_source;
	AxisBookSource src;
	g_autoptr(GString) words = g_string_new(NULL);
	GByteArray *out = NULL;
	gint code;

	if (report == NULL)
		report = &own;
	memset(report, 0, sizeof(*report));
	if (fstat(in_fd, &st) != 0 || st.st_size < 0) {
		report->problem = "the raw file cannot be read";
		return AXIS_BOOK_EXIT_IO;
	}
	for (;;) {
		gchar chunk[4096];
		gssize got = read(words_fd, chunk, sizeof(chunk));

		if (got < 0 && errno == EINTR)
			continue;
		if (got < 0) {
			report->problem = "the words of the package document cannot be read";
			return AXIS_BOOK_EXIT_IO;
		}
		if (got == 0)
			break;
		g_string_append_len(words, chunk, got);
		if (words->len > AXIS_BOOK_HELPER_WORDS_MAX) {
			report->problem = "the words of the package document are longer than their bound";
			return AXIS_BOOK_EXIT_IO;
		}
	}
	fd_source.fd = in_fd;
	src.size = (guint64)st.st_size;
	src.read_at = fd_read_at;
	src.data = &fd_source;
	code = axis_book_normalise_source(&src, words->str, words->len, options, &out, report);
	if (code != AXIS_BOOK_EXIT_DONE)
		return code;
	if (!write_all(out_fd, out->data, out->len, &report->write_errno)) {
		g_byte_array_unref(out);
		report->problem = "the new EPUB cannot be written";
		return AXIS_BOOK_EXIT_IO;
	}
	g_byte_array_unref(out);
	return AXIS_BOOK_EXIT_DONE;
}

/* ── The self-test ──────────────────────────────────────────────── */

/* A made-up book, in the form libmobi writes an old Mobipocket book. */
#define SELF_TEST_PART \
	"<html><head><guide><reference type=\"toc\" title=\"Contents\" href=\"#0000000100\" /></guide></head>" \
	"<body><a id=\"0000000100\"></a><h1>The First Lantern</h1>" \
	"<P>The lamplighter of Example Lane went out at dusk.<br>She carried a copper lantern.</P>" \
	"<mbp:pagebreak/><h1>The Second Lantern</h1>" \
	"<p>It was the town&#146;s oldest light.<img src=\"resource00000.gif\" alt=\"A lantern\"></p>" \
	"<p><a href=\"#0000000100\">Back to the start</a></p></body></html>"

#define SELF_TEST_OPF \
	"<?xml version=\"1.0\"?>\n<package version=\"2.0\" xmlns=\"http://www.idpf.org/2007/opf\" " \
	"unique-identifier=\"uid\"><metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\" " \
	"xmlns:opf=\"http://www.idpf.org/2007/opf\"><dc:title>The Copper Lanterns</dc:title>" \
	"<dc:creator>Ann Example</dc:creator><dc:language>en</dc:language>" \
	"<dc:identifier id=\"uid\">made-up-0001</dc:identifier><meta name=\"cover\" content=\"resource00000\"/>" \
	"</metadata><manifest><item id=\"part00000\" href=\"part00000.html\" media-type=\"application/xhtml+xml\"/>" \
	"<item id=\"resource00000\" href=\"resource00000.gif\" media-type=\"image/gif\"/></manifest>" \
	"<spine><itemref idref=\"part00000\"/></spine></package>\n"

#define SELF_TEST_CONTAINER \
	"<?xml version=\"1.0\"?>\n<container version=\"1.0\" " \
	"xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles><rootfile " \
	"full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles></container>\n"

/* A GIF of one pixel. */
static const guint8 self_test_gif[] = {
	0x47, 0x49, 0x46, 0x38, 0x39, 0x61, 0x01, 0x00, 0x01, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00,
	0xff, 0xff, 0xff, 0x21, 0xf9, 0x04, 0x01, 0x00, 0x00, 0x00, 0x00, 0x2c, 0x00, 0x00, 0x00, 0x00,
	0x01, 0x00, 0x01, 0x00, 0x00, 0x02, 0x02, 0x44, 0x01, 0x00, 0x3b
};

GByteArray *
axis_book_normalise_self_test_input(void)
{
	g_autoptr(AxisBookZipWriter) zip = axis_book_zip_writer_new_memory();

	if (!axis_book_zip_writer_add(zip, "mimetype", (const guint8 *)"application/epub+zip", 20, FALSE) ||
	    !axis_book_zip_writer_add(zip, "META-INF/container.xml", (const guint8 *)SELF_TEST_CONTAINER,
	                              strlen(SELF_TEST_CONTAINER), TRUE) ||
	    !axis_book_zip_writer_add(zip, "OEBPS/part00000.html", (const guint8 *)SELF_TEST_PART,
	                              strlen(SELF_TEST_PART), TRUE) ||
	    !axis_book_zip_writer_add(zip, "OEBPS/resource00000.gif", self_test_gif, sizeof(self_test_gif), TRUE) ||
	    !axis_book_zip_writer_add(zip, "OEBPS/content.opf", (const guint8 *)SELF_TEST_OPF, strlen(SELF_TEST_OPF),
	                              TRUE) ||
	    !axis_book_zip_writer_finish(zip))
		return NULL;
	return axis_book_zip_writer_steal(zip);
}

gint
axis_book_normalise_self_test_with(
	gint                            out_fd,
	const AxisBookNormaliseOptions *options,
	AxisBookNormaliseReport        *report
){
	AxisBookNormaliseReport own;
	g_autoptr(GByteArray) input = axis_book_normalise_self_test_input();
	GByteArray *out = NULL;
	gint code;

	if (report == NULL)
		report = &own;
	memset(report, 0, sizeof(*report));
	if (input == NULL) {
		report->problem = "the self-test's raw file cannot be made";
		return 1;
	}
	code = axis_book_normalise_bytes(input->data, input->len, NULL, 0, options, &out, report);
	if (code != AXIS_BOOK_EXIT_DONE) {
		/* A failed self-test is never a book's outcome: whatever code
		 * the run gave (22, say), the self-test says 1 (review of task
		 * 13.12, N3). */
		if (report->problem == NULL)
			report->problem = "the self-test's raw file was not normalised";
		return 1;
	}
	if (report->parts != 2 || report->images != 1) {
		g_byte_array_unref(out);
		report->problem = "the self-test's EPUB is not what it should be";
		return 1;
	}
	if (out_fd >= 0 && fcntl(out_fd, F_GETFD) != -1 && !write_all(out_fd, out->data, out->len, &report->write_errno)) {
		g_byte_array_unref(out);
		report->problem = "the self-test's EPUB cannot be written";
		return 1;
	}
	g_byte_array_unref(out);
	return AXIS_BOOK_EXIT_DONE;
}

gint
axis_book_normalise_self_test(
	gint                     out_fd,
	AxisBookNormaliseReport *report
){
	return axis_book_normalise_self_test_with(out_fd, NULL, report);
}
