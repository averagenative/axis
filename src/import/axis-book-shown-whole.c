/*
 * axis-book-shown-whole.c - whether the reader would show an EPUB that Axis
 * made whole (see axis-book-shown-whole.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "import/axis-book-shown-whole.h"

#include "import/axis-book-chapter.h"
#include "import/axis-book-image.h"

#include <string.h>

void
axis_book_shown_whole_strip(
	GString     *out,
	const gchar *text,
	gsize        length
){
	gsize i;

	for (i = 0; i < length; i++) {
		gchar c = text[i];

		if (c != ' ' && c != '\t' && c != '\n' && c != '\r')
			g_string_append_c(out, c);
	}
}

/* The first entry is "mimetype", stored. */
static gboolean
mimetype_first(const AxisBookSource *src)
{
	guint8 head[38];

	if (src->size < sizeof(head) || src->read_at(src->data, 0, head, sizeof(head)) != (gssize)sizeof(head))
		return FALSE;
	return memcmp(head, "PK\003\004", 4) == 0 && head[8] == 0 && head[9] == 0 && head[26] == 8 && head[27] == 0 &&
	       memcmp(head + 30, "mimetype", 8) == 0;
}

/* A part's ids in order, and its text outside head, from its bytes as
 * written, by the XHTML mode. */
static gboolean
read_written(
	const gchar *bytes,
	gsize        length,
	guint       *ids,
	GString     *text
){
	AxisXmlLimits limits;
	g_autoptr(AxisXmlReader) reader = NULL;
	AxisXmlEvent event;
	guint head = 0;	/* the depth of head, 0 outside it */

	memset(&limits, 0, sizeof(limits));
	limits.max_bytes = MAX(length, 1);
	limits.max_depth = AXIS_BOOK_CHAPTER_MAX_DEPTH;
	limits.max_attributes = AXIS_XML_MAX_ATTRIBUTES;
	limits.max_elements = AXIS_BOOK_CHAPTER_MAX_ELEMENTS;
	limits.xhtml = TRUE;
	reader = axis_xml_reader_new(bytes, length, &limits);
	*ids = 0;
	while ((event = axis_xml_reader_next(reader)) != AXIS_XML_DONE) {
		if (event == AXIS_XML_ERROR)
			return FALSE;
		if (event == AXIS_XML_START) {
			const gchar *id = axis_xml_reader_attribute(reader, "id");

			if (head == 0 && strcmp(axis_xml_reader_name(reader), "head") == 0)
				head = axis_xml_reader_depth(reader);
			if (id != NULL) {
				g_autofree gchar *want = g_strdup_printf("bk-%u", *ids + 1);

				if (strcmp(id, want) != 0 || *ids >= AXIS_BOOK_CHAPTER_MAX_IDS)
					return FALSE;
				(*ids)++;
			}
		} else if (event == AXIS_XML_END) {
			if (head > 0 && axis_xml_reader_depth(reader) == head)
				head = 0;
		} else if (head == 0) {
			gsize n = 0;
			const gchar *t = axis_xml_reader_text(reader, &n);

			axis_book_shown_whole_strip(text, t, n);
		}
	}
	return TRUE;
}

typedef struct
{
	AxisBookEpub         *epub;
	const AxisBookSource *src;
	GHashTable           *images;	/* the items checked */
	GString              *text;
	gboolean              ok;
} Walk;

static gboolean
image_passes(
	Walk  *w,
	guint  item
){
	const AxisBookEpubItem *it;
	g_autofree gchar *bytes = NULL;
	gsize length = 0;
	const gchar *problem = NULL;
	AxisBookImageInfo info;

	if (g_hash_table_contains(w->images, GUINT_TO_POINTER(item + 1)))
		return TRUE;
	if (item >= axis_book_epub_get_n_items(w->epub))
		return FALSE;
	it = axis_book_epub_get_item(w->epub, item);
	if (it->entry < 0)
		return FALSE;
	if (axis_book_epub_read_item(w->epub, w->src, item, AXIS_BOOK_IMAGE_MAX_BYTES, &bytes, &length, &problem) !=
	    AXIS_BOOK_FILE_OK)
		return FALSE;
	if (!axis_book_image_read((const guint8 *)bytes, length, TRUE, &info, &problem))
		return FALSE;
	g_hash_table_add(w->images, GUINT_TO_POINTER(item + 1));
	return TRUE;
}

/* The rebuilt tree's text, notes included, and its images checked. */
static void
walk(
	Walk               *w,
	const AxisBookNode *node
){
	guint i;

	if (node->tag == AXIS_BOOK_TAG_TEXT || node->tag == AXIS_BOOK_TAG_NOTE) {
		if (node->text != NULL)
			axis_book_shown_whole_strip(w->text, node->text, strlen(node->text));
		return;
	}
	if (node->tag == AXIS_BOOK_TAG_IMG && !image_passes(w, node->image_item))
		w->ok = FALSE;
	for (i = 0; node->children != NULL && i < node->children->len; i++)
		walk(w, g_ptr_array_index(node->children, i));
}

static gboolean
part_whole(
	AxisBookEpub          *epub,
	const AxisBookSource  *src,
	guint                  spine,
	GHashTable            *images,
	const gchar          **problem
){
	const AxisBookEpubSpine *s = axis_book_epub_get_spine(epub, spine);
	const AxisBookEpubItem *item = axis_book_epub_get_item(epub, s->item);
	g_autofree gchar *bytes = NULL;
	gsize length = 0;
	AxisBookChapterContext ctx;
	g_autoptr(AxisBookChapter) chapter = NULL;
	g_autoptr(GString) written = g_string_new(NULL);
	g_autoptr(GString) rebuilt = g_string_new(NULL);
	guint ids = 0;
	guint page;
	guint k;
	Walk w;

	if (strcmp(item->media_type, "application/xhtml+xml") != 0) {
		*problem = "an item of the spine is not XHTML";
		return FALSE;
	}
	if (axis_book_epub_read_item(epub, src, s->item, AXIS_BOOK_CHAPTER_MAX_BYTES, &bytes, &length, problem) !=
	    AXIS_BOOK_FILE_OK)
		return FALSE;
	if (!read_written(bytes, length, &ids, written)) {
		*problem = "a part is not read, or its ids are not Axis's";
		return FALSE;
	}
	axis_book_chapter_context_init(&ctx, epub, spine, "");
	chapter = axis_book_chapter_read(bytes, length, &ctx, problem);
	if (chapter == NULL)
		return FALSE;
	if (axis_book_chapter_get_cut(chapter)) {
		*problem = "a part is cut short by the reader";
		return FALSE;
	}
	for (page = 1; page <= axis_book_chapter_get_n_pages(chapter); page++) {
		const AxisBookPageBlocks *p = axis_book_chapter_get_page(chapter, page);
		guint b;

		for (b = 0; p != NULL && b < p->blocks->len; b++) {
			const AxisBookBlock *block = g_ptr_array_index(p->blocks, b);

			if (block->cut) {
				*problem = "a block of a part is cut by the reader";
				return FALSE;
			}
		}
	}
	for (k = 1; k <= ids; k++) {
		g_autofree gchar *id = g_strdup_printf("bk-%u", k);

		if (axis_book_chapter_id_of(chapter, id) != k || axis_book_chapter_page_of_id(chapter, k) == 0) {
			*problem = "an id of a part is not kept by the reader";
			return FALSE;
		}
	}
	w.epub = epub;
	w.src = src;
	w.images = images;
	w.text = rebuilt;
	w.ok = TRUE;
	walk(&w, axis_book_chapter_get_root(chapter));
	if (!w.ok) {
		*problem = "an image that a part names does not pass its checks";
		return FALSE;
	}
	if (!g_string_equal(written, rebuilt)) {
		*problem = "the reader does not show a part's text whole";
		return FALSE;
	}
	return TRUE;
}

gboolean
axis_book_shown_whole(
	const AxisBookSource  *src,
	const gchar          **problem
){
	g_autoptr(AxisBookEpub) epub = NULL;
	g_autoptr(GHashTable) images = g_hash_table_new(g_direct_hash, g_direct_equal);
	guint n;
	guint i;
	gint nav;

	*problem = NULL;
	if (!mimetype_first(src)) {
		*problem = "the first entry is not mimetype, stored";
		return FALSE;
	}
	if (axis_book_epub_open(src, &epub, problem) != AXIS_BOOK_FILE_OK)
		return FALSE;
	if (axis_book_epub_read_structure(epub, problem) != AXIS_BOOK_FILE_OK)
		return FALSE;
	n = axis_book_epub_get_n_spine(epub);
	if (n == 0) {
		*problem = "the spine is empty";
		return FALSE;
	}
	for (i = 0; i < n; i++) {
		if (!part_whole(epub, src, i, images, problem))
			return FALSE;
	}
	nav = axis_book_epub_get_nav(epub);
	if (nav >= 0) {
		const AxisBookEpubItem *item = axis_book_epub_get_item(epub, (guint)nav);
		g_autofree gchar *bytes = NULL;
		gsize length = 0;
		GPtrArray *entries = NULL;

		if (axis_book_epub_read_item(epub, src, (guint)nav, AXIS_BOOK_FILE_MAX_XML, &bytes, &length, problem) !=
		    AXIS_BOOK_FILE_OK)
			return FALSE;
		if (!axis_book_contents_read(AXIS_BOOK_CONTENTS_NAV, bytes, length, item->name, &entries, problem))
			return FALSE;
		g_ptr_array_unref(entries);
	}
	return TRUE;
}
