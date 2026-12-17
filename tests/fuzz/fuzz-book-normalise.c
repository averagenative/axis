/*
 * fuzz-book-normalise.c - libFuzzer target for the normaliser of the MOBI
 * converter (import/axis-book-normalise.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input is a raw EPUB, as libmobi's output would be, normalised in
 * memory; on inputs of odd length with words that carry markup, control
 * characters and invalid values.  Whatever it is, the normaliser must not
 * crash, read outside it or inflate past its bounds, and it ends with 0 or
 * with one of the verdicts 20 to 24 (never 14: nothing is read from a
 * descriptor here), with a new EPUB exactly when 0.  On 0 a checker of this
 * file's own, written from design.md section 6e and the allow-list of 6d,
 * not from the normaliser's code, checks the new EPUB:
 *
 *  - the text check holds: the text of the raw parts (the XHTML items of
 *    the spine, read by the mending mode) outside style, script, head,
 *    template and title, with XML's four characters of white space taken
 *    out, is the text of the new parts outside head and Axis's notes and
 *    addresses, taken out the same way; text is left out only when the
 *    element around it, and every one left out around that, ended by its
 *    own end tag or is a title with no element inside ended by a mend at
 *    its head's end tag (else it counts); no reference gave a C1 control;
 *    and a raw part holds at most 256 characters of text left out outside
 *    style and script;
 *  - the daemon's own check (axis_book_shown_whole()) passes;
 *  - every new part is OEBPS/text/partNNNN.xhtml, numbered from 1 in spine
 *    order, whose elements are html, head, meta, title and body in their
 *    places and below body only elements of 6d's table, Axis's span of
 *    class book-note and bdi of class book-address; every attribute one
 *    that the list keeps on that element; every id bk-N, numbered from 1 in
 *    the order written;
 *  - every address is one that Axis made: an a's href partNNNN.xhtml or
 *    partNNNN.xhtml#bk-N of a part and an id that exist, an img's src
 *    ../images/imageNNNN.ext of an image entry that exists, and the same in
 *    the navigation document under text/.
 *
 * Seeds (tests/fuzz/corpus/fuzz-book-normalise, written by
 * tests/tools/make-raw-epub-seeds.py): each construct of libmobi's output
 * and the hostile forms; /book-normalise/text-kept runs them too.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "import/axis-book-chapter.h"
#include "import/axis-book-epub.h"
#include "import/axis-book-helpers.h"
#include "import/axis-book-normalise.h"
#include "import/axis-book-shown-whole.h"
#include "indexer/axis-indexer-xml.h"
#include "indexer/axis-indexer-xml-mend.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define FAIL(why) do { fprintf(stderr, "fuzz-book-normalise: %s\n", why); abort(); } while (0)

#define NS_XHTML "http://www.w3.org/1999/xhtml"

static const gchar WORDS[] =
	"title A <b>title</b> & \"quoted\" \001 one\n"
	"author Ann Example\n"
	"author \n"
	"author Ben <Sample>\n"
	"language en-GB\n"
	"language not valid\n"
	"isbn 123456789X\n"
	"sha256 00112233445566778899AABBCCDDEEFF00112233445566778899aabbccddeeff\n"
	"modified 2026-12-01T10:00:00Z\n"
	"unknown \t value\n";

/* ── Text, taken out as the check takes it ──────────────────────── */

static void
add_ink(
	GString     *out,
	const gchar *text,
	gsize        length
){
	gsize i;

	for (i = 0; i < length; i++) {
		if (text[i] != ' ' && text[i] != '\t' && text[i] != '\n' && text[i] != '\r')
			g_string_append_c(out, text[i]);
	}
}

static guint64
ink_chars(
	const gchar *text,
	gsize        length
){
	g_autoptr(GString) ink = g_string_new(NULL);

	add_ink(ink, text, length);
	return (guint64)g_utf8_strlen(ink->str, (gssize)ink->len);
}

/* An element left out: style, script, head, template or title.  Its text
 * is left out only when it, and every element left out around it, ended
 * by its own end tag (or is a title holding only text, ended by a mend at
 * its head's end tag); else the text counts.  So text inside one is held
 * until the outermost ends. */
typedef struct
{
	gint      parent;	/* the index of the one around it, or -1 */
	gboolean  unlimited;	/* style or script */
	gboolean  proper;
} Left;

typedef struct
{
	gint      left;	/* the innermost element left out around it */
	GString  *text;
} Held;

typedef struct
{
	gboolean  title;
	gboolean  child;	/* an element began inside it */
	gint      own;	/* its own Left, or -1 */
	gint      around;	/* the innermost Left around its content, or -1 */
	gchar    *own_ns;
	const gchar *ns;
} Frame;

static void
resolve(
	GArray    *lefts,
	GPtrArray *held,
	GString   *out,
	guint64   *head_ink
){
	guint i;

	for (i = 0; i < held->len; i++) {
		Held *h = g_ptr_array_index(held, i);
		gboolean left_out = TRUE;
		gboolean unlimited = FALSE;
		gint l;

		for (l = h->left; l >= 0; l = g_array_index(lefts, Left, l).parent) {
			left_out = left_out && g_array_index(lefts, Left, l).proper;
			unlimited = unlimited || g_array_index(lefts, Left, l).unlimited;
		}
		if (!left_out)
			add_ink(out, h->text->str, h->text->len);
		else if (!unlimited)
			*head_ink += ink_chars(h->text->str, h->text->len);
	}
	g_ptr_array_set_size(held, 0);
	g_array_set_size(lefts, 0);
}

static void
held_free(gpointer data)
{
	Held *h = data;

	g_string_free(h->text, TRUE);
	g_free(h);
}

/* The raw part's text outside the elements left out. */
static void
raw_text(
	const gchar *bytes,
	gsize        length,
	GString     *out
){
	AxisXmlLimits limits;
	AxisXmlReader *reader;
	GArray *frames = g_array_new(FALSE, TRUE, sizeof(Frame));
	GArray *lefts = g_array_new(FALSE, TRUE, sizeof(Left));
	GPtrArray *held = g_ptr_array_new_with_free_func(held_free);
	AxisXmlEvent event;
	guint64 head_ink = 0;
	guint i;

	memset(&limits, 0, sizeof(limits));
	limits.max_bytes = MAX(length, 1);
	limits.max_depth = AXIS_BOOK_CHAPTER_MAX_DEPTH;
	limits.max_attributes = AXIS_XML_MAX_ATTRIBUTES;
	limits.max_elements = AXIS_BOOK_NORMALISE_MAX_PART_ELEMENTS;
	reader = axis_xml_mend_reader_new(bytes, length, &limits, 0);
	while ((event = axis_xml_reader_next(reader)) != AXIS_XML_DONE) {
		Frame *top = frames->len > 0 ? &g_array_index(frames, Frame, frames->len - 1) : NULL;

		if (event == AXIS_XML_ERROR)
			FAIL("a raw part that the normaliser read is refused by the mending mode");
		if (event == AXIS_XML_START) {
			Frame f;
			const gchar *name = axis_xml_reader_name(reader);
			const gchar *xmlns = axis_xml_reader_attribute(reader, "xmlns");
			gboolean style;

			memset(&f, 0, sizeof(f));
			if (top != NULL)
				top->child = TRUE;
			f.own_ns = g_strdup(xmlns);
			f.ns = xmlns != NULL ? f.own_ns : top != NULL ? top->ns : NULL;
			f.own = -1;
			f.around = top != NULL ? top->around : -1;
			f.title = strcmp(name, "title") == 0;
			style = (strcmp(name, "style") == 0 || strcmp(name, "script") == 0) &&
			        (f.ns == NULL || f.ns[0] == '\0' || strcmp(f.ns, NS_XHTML) == 0);
			if (style || f.title || strcmp(name, "head") == 0 || strcmp(name, "template") == 0) {
				Left l;

				l.parent = f.around;
				l.unlimited = style;
				l.proper = FALSE;
				g_array_append_val(lefts, l);
				f.own = (gint)lefts->len - 1;
				f.around = f.own;
			}
			g_array_append_val(frames, f);
		} else if (event == AXIS_XML_END) {
			Frame f = *top;

			g_array_set_size(frames, frames->len - 1);
			if (f.own >= 0) {
				Left *l = &g_array_index(lefts, Left, f.own);

				l->proper = !axis_xml_mend_reader_end_mended(reader) ||
				            (f.title && !f.child &&
				             g_strcmp0(axis_xml_mend_reader_mend_cause(reader), "head") == 0);
				if (l->parent < 0)
					resolve(lefts, held, out, &head_ink);
			}
			g_free(f.own_ns);
		} else {
			gsize n = 0;
			const gchar *t = axis_xml_reader_text(reader, &n);

			if (top == NULL || top->around < 0) {
				add_ink(out, t, n);
			} else {
				Held *h = g_new0(Held, 1);

				h->left = top->around;
				h->text = g_string_new_len(t, (gssize)n);
				g_ptr_array_add(held, h);
			}
		}
	}
	if (head_ink > AXIS_BOOK_NORMALISE_HEAD_TEXT)
		FAIL("more than 256 characters of text left out of a raw part");
	if (axis_xml_mend_reader_get_c1_references(reader) > 0)
		FAIL("a reference gave a C1 control");
	for (i = 0; i < frames->len; i++)
		g_free(g_array_index(frames, Frame, i).own_ns);
	g_array_unref(frames);
	g_array_unref(lefts);
	g_ptr_array_unref(held);
	axis_xml_reader_free(reader);
}

/* ── The new parts ──────────────────────────────────────────────── */

static gboolean
in_list(
	const gchar        *name,
	const gchar *const *list
){
	guint i;

	for (i = 0; list[i] != NULL; i++) {
		if (strcmp(name, list[i]) == 0)
			return TRUE;
	}
	return FALSE;
}

/* 6d's table, less span (Axis's notes only). */
static const gchar *const BODY_ELEMENTS[] = {
	"p", "h1", "h2", "h3", "h4", "h5", "h6", "blockquote", "pre", "hr", "ul", "ol", "li", "dl", "dt", "dd",
	"figure", "figcaption", "table", "caption", "thead", "tbody", "tfoot", "tr", "th", "td", "a", "em",
	"strong", "i", "b", "u", "s", "small", "sub", "sup", "cite", "q", "abbr", "code", "kbd", "samp", "var",
	"mark", "dfn", "del", "ins", "ruby", "rt", "rp", "bdi", "bdo", "br", "wbr", "img", "div", NULL
};

/* Whether @value is a whole number in [@min, @max], written as Axis writes
 * one. */
static gboolean
number_in(
	const gchar *value,
	gint64       min,
	gint64       max
){
	gchar *end = NULL;
	gint64 n;
	g_autofree gchar *again = NULL;

	if (value[0] == '\0')
		return FALSE;
	n = g_ascii_strtoll(value, &end, 10);
	if (*end != '\0' || n < min || n > max)
		return FALSE;
	again = g_strdup_printf("%" G_GINT64_FORMAT, n);
	return strcmp(again, value) == 0;
}

/* "bk-N" with N from 1, no leading zero: N, else 0. */
static guint
book_id(const gchar *value)
{
	if (!g_str_has_prefix(value, "bk-") || value[3] < '1' || value[3] > '9' ||
	    !number_in(value + 3, 1, G_MAXUINT32))
		return 0;
	return (guint)g_ascii_strtoull(value + 3, NULL, 10);
}

typedef struct
{
	guint      n_parts;
	guint     *ids;	/* the number of ids of each part, from 1 */
	GPtrArray *links;	/* hrefs, as written */
	GPtrArray *images;	/* srcs, as written */
} Seen;

/* Whether the attribute @name="@value" is one the list keeps on @element. */
static gboolean
attribute_kept(
	const gchar *element,
	const gchar *name,
	const gchar *value,
	Seen        *seen,
	guint       *next_id
){
	if (strcmp(name, "id") == 0) {
		if (book_id(value) != *next_id + 1)
			FAIL("an id that is not the next bk-N");
		(*next_id)++;
		return TRUE;
	}
	if (strcmp(name, "lang") == 0)
		return value[0] != '\0' && strlen(value) <= 35;
	if (strcmp(name, "dir") == 0)
		return strcmp(value, "ltr") == 0 || strcmp(value, "rtl") == 0 || strcmp(value, "auto") == 0;
	if (strcmp(element, "a") == 0 && strcmp(name, "href") == 0) {
		g_ptr_array_add(seen->links, g_strdup(value));
		return TRUE;
	}
	if (strcmp(element, "img") == 0) {
		if (strcmp(name, "src") == 0) {
			g_ptr_array_add(seen->images, g_strdup(value));
			return TRUE;
		}
		if (strcmp(name, "alt") == 0)
			return g_utf8_strlen(value, -1) <= AXIS_BOOK_CHAPTER_MAX_ALT;
		if (strcmp(name, "width") == 0 || strcmp(name, "height") == 0)
			return number_in(value, 1, 100000);
		return FALSE;
	}
	if ((strcmp(element, "td") == 0 || strcmp(element, "th") == 0) &&
	    (strcmp(name, "colspan") == 0 || strcmp(name, "rowspan") == 0))
		return number_in(value, 1, 100);
	if (strcmp(element, "th") == 0 && strcmp(name, "scope") == 0)
		return strcmp(value, "row") == 0 || strcmp(value, "col") == 0 || strcmp(value, "rowgroup") == 0 ||
		       strcmp(value, "colgroup") == 0;
	if (strcmp(element, "ol") == 0) {
		if (strcmp(name, "start") == 0)
			return number_in(value, -AXIS_BOOK_CHAPTER_MAX_NUMBER, AXIS_BOOK_CHAPTER_MAX_NUMBER);
		if (strcmp(name, "reversed") == 0)
			return value[0] == '\0';
		if (strcmp(name, "type") == 0)
			return strcmp(value, "1") == 0 || strcmp(value, "a") == 0 || strcmp(value, "A") == 0 ||
			       strcmp(value, "i") == 0 || strcmp(value, "I") == 0;
		return FALSE;
	}
	if (strcmp(element, "li") == 0 && strcmp(name, "value") == 0)
		return number_in(value, -AXIS_BOOK_CHAPTER_MAX_NUMBER, AXIS_BOOK_CHAPTER_MAX_NUMBER);
	if (strcmp(element, "abbr") == 0 && strcmp(name, "title") == 0)
		return g_utf8_strlen(value, -1) <= AXIS_BOOK_CHAPTER_MAX_TITLE;
	return FALSE;
}

/* Checks a new part's elements and attributes, and appends its text outside
 * head and Axis's notes to @text. */
static void
check_part(
	const gchar *bytes,
	gsize        length,
	guint        k,
	Seen        *seen,
	GString     *text
){
	AxisXmlLimits limits;
	AxisXmlReader *reader;
	AxisXmlEvent event;
	GPtrArray *path = g_ptr_array_new_with_free_func(g_free);
	guint skip = 0;
	guint next_id = 0;
	gboolean head_done = FALSE;

	if (!g_str_has_prefix(bytes, "<?xml version=\"1.0\" encoding=\"utf-8\"?>"))
		FAIL("a part without its XML declaration");
	memset(&limits, 0, sizeof(limits));
	limits.max_bytes = MAX(length, 1);
	limits.max_depth = AXIS_BOOK_CHAPTER_MAX_DEPTH + 8;
	limits.max_attributes = AXIS_XML_MAX_ATTRIBUTES;
	limits.max_elements = 4 * AXIS_BOOK_NORMALISE_PART_NODES;
	limits.xhtml = TRUE;
	reader = axis_xml_reader_new(bytes, length, &limits);
	while ((event = axis_xml_reader_next(reader)) != AXIS_XML_DONE) {
		if (event == AXIS_XML_ERROR)
			FAIL("a new part that the XHTML mode refuses");
		if (event == AXIS_XML_START) {
			const gchar *name = axis_xml_reader_name(reader);
			const gchar *parent = path->len > 0 ? g_ptr_array_index(path, path->len - 1) : NULL;
			const gchar *class_name = axis_xml_reader_attribute(reader, "class");
			guint n = axis_xml_reader_n_attributes(reader);
			guint i;

			if (parent == NULL) {
				if (strcmp(name, "html") != 0)
					FAIL("a part whose root is not html");
				for (i = 0; i < n; i++) {
					const gchar *a = axis_xml_reader_attribute_name(reader, i);
					const gchar *v = axis_xml_reader_attribute_value(reader, i);

					if (strcmp(a, "xmlns") == 0 ? strcmp(v, NS_XHTML) != 0 :
					    (strcmp(a, "lang") != 0 && strcmp(a, "xml:lang") != 0))
						FAIL("an attribute of html that Axis does not write");
				}
			} else if (strcmp(parent, "html") == 0) {
				if (strcmp(name, head_done ? "body" : "head") != 0 || n != 0)
					FAIL("html holds other than head and body");
				head_done = TRUE;
			} else if (strcmp(parent, "head") == 0) {
				if (strcmp(name, "meta") == 0) {
					if (n != 1 || g_strcmp0(axis_xml_reader_attribute(reader, "charset"), "utf-8") != 0)
						FAIL("a meta that Axis does not write");
				} else if (strcmp(name, "title") != 0 || n != 0) {
					FAIL("head holds other than meta and title");
				}
			} else if (strcmp(name, "span") == 0 || (strcmp(name, "bdi") == 0 && class_name != NULL)) {
				const gchar *want = strcmp(name, "span") == 0 ? AXIS_BOOK_NOTE_CLASS : AXIS_BOOK_ADDRESS_CLASS;

				if (g_strcmp0(class_name, want) != 0 || n != (strcmp(name, "span") == 0 ? 1u : 2u) ||
				    (n == 2 && g_strcmp0(axis_xml_reader_attribute(reader, "dir"), "ltr") != 0))
					FAIL("a note or an address that Axis does not write");
				if (skip == 0)
					skip = axis_xml_reader_depth(reader);
			} else if (!in_list(name, BODY_ELEMENTS)) {
				FAIL("an element outside the allow-list");
			} else {
				for (i = 0; i < n; i++) {
					if (!attribute_kept(name, axis_xml_reader_attribute_name(reader, i),
					                    axis_xml_reader_attribute_value(reader, i), seen, &next_id))
						FAIL("an attribute outside the allow-list");
				}
				if (strcmp(name, "img") == 0 && axis_xml_reader_attribute(reader, "src") == NULL)
					FAIL("an img without src");
			}
			if (skip == 0 && strcmp(name, "head") == 0)
				skip = axis_xml_reader_depth(reader);
			g_ptr_array_add(path, g_strdup(name));
		} else if (event == AXIS_XML_END) {
			if (skip > 0 && axis_xml_reader_depth(reader) == skip)
				skip = 0;
			g_ptr_array_set_size(path, path->len - 1);
		} else if (skip == 0) {
			gsize n = 0;
			const gchar *t = axis_xml_reader_text(reader, &n);

			add_ink(text, t, n);
		}
	}
	seen->ids[k] = next_id;
	g_ptr_array_unref(path);
	axis_xml_reader_free(reader);
}

/* partNNNN.xhtml or partNNNN.xhtml#bk-N, of a part and an id that exist,
 * after @prefix. */
static gboolean
address_made(
	const gchar *href,
	const gchar *prefix,
	const Seen  *seen
){
	const gchar *p;
	const gchar *hash;
	guint k = 0;
	guint i;

	if (!g_str_has_prefix(href, prefix))
		return FALSE;
	p = href + strlen(prefix);
	if (!g_str_has_prefix(p, "part") || strlen(p) < 14 || strncmp(p + 8, ".xhtml", 6) != 0)
		return FALSE;
	for (i = 4; i < 8; i++) {
		if (!g_ascii_isdigit(p[i]))
			return FALSE;
		k = k * 10 + (guint)(p[i] - '0');
	}
	if (k < 1 || k > seen->n_parts)
		return FALSE;
	hash = p + 14;
	if (*hash == '\0')
		return TRUE;
	if (*hash != '#')
		return FALSE;
	return book_id(hash + 1) >= 1 && book_id(hash + 1) <= seen->ids[k];
}

static void
check_new(
	const guint8 *bytes,
	gsize         length,
	GString      *text
){
	AxisBookMemorySource src;
	AxisBookEpub *e = NULL;
	const gchar *problem = NULL;
	Seen seen;
	guint k;
	guint i;
	gint nav;

	axis_book_source_init_memory(&src, bytes, length);
	if (!axis_book_shown_whole(&src.source, &problem))
		FAIL("the daemon's check fails the new EPUB");
	if (axis_book_epub_open(&src.source, &e, &problem) != AXIS_BOOK_FILE_OK ||
	    axis_book_epub_read_structure(e, &problem) != AXIS_BOOK_FILE_OK)
		FAIL("the new EPUB is not read");
	memset(&seen, 0, sizeof(seen));
	seen.n_parts = axis_book_epub_get_n_spine(e);
	seen.ids = g_new0(guint, seen.n_parts + 1);
	seen.links = g_ptr_array_new_with_free_func(g_free);
	seen.images = g_ptr_array_new_with_free_func(g_free);
	for (k = 1; k <= seen.n_parts; k++) {
		const AxisBookEpubSpine *s = axis_book_epub_get_spine(e, k - 1);
		const AxisBookEpubItem *item = axis_book_epub_get_item(e, s->item);
		g_autofree gchar *want = g_strdup_printf("OEBPS/text/part%04u.xhtml", k);
		gchar *part = NULL;
		gsize n = 0;

		if (g_strcmp0(item->name, want) != 0)
			FAIL("a part not named in order");
		if (axis_book_epub_read_item(e, &src.source, s->item, 64 * 1024 * 1024, &part, &n, &problem) !=
		    AXIS_BOOK_FILE_OK)
			FAIL("a new part is not read");
		check_part(part, n, k, &seen, text);
		g_free(part);
	}
	for (i = 0; i < seen.links->len; i++) {
		if (!address_made(g_ptr_array_index(seen.links, i), "", &seen))
			FAIL("a link that Axis did not make");
	}
	for (i = 0; i < seen.images->len; i++) {
		const gchar *src_value = g_ptr_array_index(seen.images, i);
		g_autofree gchar *name = NULL;
		const gchar *dot;

		if (!g_str_has_prefix(src_value, "../images/image") || strlen(src_value) < 23 ||
		    strspn(src_value + 15, "0123456789") != 4 || strncmp(src_value + 15, "0000", 4) == 0)
			FAIL("an image's address that Axis did not make");
		dot = src_value + 19;
		if (*dot != '.' || !(strcmp(dot, ".jpg") == 0 || strcmp(dot, ".png") == 0 || strcmp(dot, ".gif") == 0 ||
		    strcmp(dot, ".webp") == 0))
			FAIL("an image's address that Axis did not make");
		name = g_strdup_printf("OEBPS/%s", src_value + 3);
		if (axis_book_epub_find_item(e, name) < 0)
			FAIL("an image's address of no entry");
	}
	/* The navigation document's addresses. */
	nav = axis_book_epub_find_item(e, "OEBPS/nav.xhtml");
	if (nav < 0)
		FAIL("no navigation document");
	{
		gchar *doc = NULL;
		gsize n = 0;
		AxisXmlLimits limits;
		AxisXmlReader *reader;
		AxisXmlEvent event;

		if (axis_book_epub_read_item(e, &src.source, (guint)nav, 16 * 1024 * 1024, &doc, &n, &problem) !=
		    AXIS_BOOK_FILE_OK)
			FAIL("the navigation document is not read");
		memset(&limits, 0, sizeof(limits));
		limits.max_bytes = MAX(n, 1);
		limits.max_elements = 2000000;
		limits.xhtml = TRUE;
		reader = axis_xml_reader_new(doc, n, &limits);
		while ((event = axis_xml_reader_next(reader)) != AXIS_XML_DONE) {
			if (event == AXIS_XML_ERROR)
				FAIL("the navigation document is refused");
			if (event == AXIS_XML_START && strcmp(axis_xml_reader_name(reader), "a") == 0 &&
			    !address_made(axis_xml_reader_attribute(reader, "href") != NULL ?
			                  axis_xml_reader_attribute(reader, "href") : "", "text/", &seen))
				FAIL("a contents entry's address that Axis did not make");
		}
		axis_xml_reader_free(reader);
		g_free(doc);
	}
	g_free(seen.ids);
	g_ptr_array_unref(seen.links);
	g_ptr_array_unref(seen.images);
	axis_book_epub_unref(e);
}

/* The raw parts' text, read again from the input. */
static void
check_raw(
	const guint8 *bytes,
	gsize         length,
	GString      *text
){
	AxisBookMemorySource src;
	AxisBookEpub *e = NULL;
	const gchar *problem = NULL;
	guint i;

	axis_book_source_init_memory(&src, bytes, length);
	if (axis_book_epub_open(&src.source, &e, &problem) != AXIS_BOOK_FILE_OK ||
	    axis_book_epub_read_structure(e, &problem) != AXIS_BOOK_FILE_OK)
		FAIL("an accepted raw EPUB is not read");
	for (i = 0; i < axis_book_epub_get_n_spine(e); i++) {
		const AxisBookEpubSpine *s = axis_book_epub_get_spine(e, i);
		const AxisBookEpubItem *item = axis_book_epub_get_item(e, s->item);
		gchar *part = NULL;
		gsize n = 0;

		if (strcmp(item->media_type, "application/xhtml+xml") != 0)
			continue;
		if (axis_book_epub_read_item(e, &src.source, s->item, AXIS_BOOK_NORMALISE_MAX_PART_BYTES, &part, &n,
		                             &problem) != AXIS_BOOK_FILE_OK)
			FAIL("a raw part that the normaliser read is not read");
		raw_text(part, n, text);
		g_free(part);
	}
	axis_book_epub_unref(e);
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	AxisBookNormaliseReport report;
	GByteArray *out = NULL;
	gint code;

	memset(&report, 0, sizeof(report));
	if (size % 2 == 1)
		code = axis_book_normalise_bytes(data, size, WORDS, strlen(WORDS), NULL, &out, &report);
	else
		code = axis_book_normalise_bytes(data, size, NULL, 0, NULL, &out, &report);
	if (code == AXIS_BOOK_EXIT_DONE) {
		GString *raw = g_string_new(NULL);
		GString *made = g_string_new(NULL);

		if (out == NULL || report.problem != NULL)
			FAIL("0 without a new EPUB, or with a problem");
		check_new(out->data, out->len, made);
		check_raw(data, size, raw);
		if (raw->len != made->len || memcmp(raw->str, made->str, raw->len) != 0)
			FAIL("the text check does not hold");
		g_string_free(raw, TRUE);
		g_string_free(made, TRUE);
		g_byte_array_unref(out);
		return 0;
	}
	if (code < AXIS_BOOK_EXIT_NOT_EPUB || code > AXIS_BOOK_EXIT_PAST_BOUND)
		FAIL("an exit code that is no verdict");
	if (out != NULL || report.problem == NULL)
		FAIL("a verdict with a new EPUB, or without its problem");
	return 0;
}
