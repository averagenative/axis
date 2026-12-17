/*
 * axis-books-read-page.c - a page of a book's chapter as htmx-glib nodes
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The writer whose output the reader serves (the string writer of
 * axis-book-chapter.c is for tests and the fuzz targets, and no file of the
 * reader calls it: make check-book-markup).  The book's text reaches the
 * page only as text: each run is an HtmxFragment whose text is set, which
 * htmx-glib escapes.  Depends on htmx-glib and the rebuild only, so that
 * tests/fuzz/fuzz-book-chapter-served.c links it.
 */

#include "modules/books/axis-books-read-page.h"

#include <string.h>

/* ── The page's nodes ───────────────────────────────────────────── */

/* @child added to @parent, which takes it. */
static void
add(
	HtmxNode *parent,
	HtmxNode *child
){
	htmx_node_add_child(parent, child);
	g_object_unref(child);
}

static HtmxNode *
text_run(const gchar *text)
{
	HtmxNode *run = HTMX_NODE(htmx_fragment_new());

	htmx_node_set_text_content(run, text);
	return run;
}

static HtmxNode *
note_node(const gchar *text)
{
	HtmxNode *span = htmx_node_new("span");

	htmx_element_add_class(HTMX_ELEMENT(span), AXIS_BOOK_NOTE_CLASS);
	add(span, text_run(text));
	return span;
}

/* The address of an outside link, in an element of Axis's that isolates it
 * from the text around it. */
static HtmxNode *
address_node(const gchar *text)
{
	HtmxNode *bdi = htmx_node_new("bdi");

	htmx_element_add_class(HTMX_ELEMENT(bdi), AXIS_BOOK_ADDRESS_CLASS);
	htmx_element_set_attribute(HTMX_ELEMENT(bdi), "dir", "ltr");
	add(bdi, text_run(text));
	return bdi;
}

typedef struct
{
	AxisBookChapter           *chapter;
	const AxisBookPageContext *ctx;
	GHashTable                *as_alt;
} Views;

/* An element of Axis's table, its attributes as Axis wrote them. */
static HtmxNode *
open_node(
	Views              *v,
	const AxisBookNode *node,
	gboolean            with_id
){
	HtmxNode *element = htmx_node_new(axis_book_tag_name(node->tag));
	guint i;

	for (i = 0; i < node->n_attributes; i++) {
		if (!with_id && strcmp(node->attribute_names[i], "id") == 0)
			continue;
		htmx_element_set_attribute(HTMX_ELEMENT(element), node->attribute_names[i], node->attribute_values[i]);
	}
	if (node->tag == AXIS_BOOK_TAG_A) {
		g_autofree gchar *href = axis_book_chapter_link_href(v->chapter, node, v->ctx);

		if (href != NULL)
			htmx_element_set_attribute(HTMX_ELEMENT(element), "href", href);
	} else if (node->tag == AXIS_BOOK_TAG_IMG) {
		g_autofree gchar *src = axis_book_chapter_image_src(node, v->ctx);

		htmx_element_set_attribute(HTMX_ELEMENT(element), "src", src);
		htmx_element_set_attribute(HTMX_ELEMENT(element), "loading", "lazy");
		htmx_element_set_attribute(HTMX_ELEMENT(element), "decoding", "async");
	}
	if (axis_book_tag_is_void(node->tag))
		htmx_node_set_void_element(element, TRUE);
	return element;
}

/* @node as htmx-glib nodes, added to @parent. */
static void
build_node(
	Views              *v,
	HtmxNode           *parent,
	const AxisBookNode *node
){
	HtmxNode *element;
	guint i;

	if (node->tag == AXIS_BOOK_TAG_TEXT) {
		add(parent, text_run(node->text));
		return;
	}
	if (node->tag == AXIS_BOOK_TAG_NOTE) {
		add(parent, node->address ? address_node(node->text) : note_node(node->text));
		return;
	}
	if (node->tag == AXIS_BOOK_TAG_IMG && g_hash_table_contains(v->as_alt, node)) {
		const gchar *alt = axis_book_chapter_image_alt(node);

		if (alt != NULL)
			add(parent, text_run(alt));
		else
			add(parent, note_node("[A picture that Axis does not show]"));
		return;
	}
	element = open_node(v, node, TRUE);
	for (i = 0; node->children != NULL && i < node->children->len; i++)
		build_node(v, element, g_ptr_array_index(node->children, i));
	add(parent, element);
}

HtmxNode *
axis_books_read_page_content(
	AxisBookChapter           *chapter,
	const AxisBookPageContext *ctx
){
	const AxisBookPageBlocks *page = axis_book_chapter_get_page(chapter, ctx->page);
	HtmxNode *root = HTMX_NODE(htmx_fragment_new());
	HtmxNode *stack[AXIS_BOOK_CHAPTER_MAX_NESTING + 2];
	GPtrArray *open = NULL;
	guint depth = 0;
	Views v;
	guint i;

	v.chapter = chapter;
	v.ctx = ctx;
	v.as_alt = axis_book_chapter_page_images_as_alt(chapter, ctx);
	stack[0] = root;
	for (i = 0; page != NULL && i < page->blocks->len; i++) {
		AxisBookBlock *block = g_ptr_array_index(page->blocks, i);
		guint want = block->wrappers != NULL ? MIN(block->wrappers->len, AXIS_BOOK_CHAPTER_MAX_NESTING) : 0;
		guint same = 0;

		while (same < depth && same < want && g_ptr_array_index(open, same) == g_ptr_array_index(block->wrappers, same))
			same++;
		while (depth > same) {
			add(stack[depth - 1], stack[depth]);
			depth--;
		}
		while (depth < want) {
			AxisBookNode *wrapper = g_ptr_array_index(block->wrappers, depth);
			const gchar *id = axis_book_node_attribute(wrapper, "id");
			guint n = id != NULL ? (guint)g_ascii_strtoull(id + 3, NULL, 10) : 0;

			stack[depth + 1] = open_node(&v, wrapper, n > 0 && axis_book_chapter_page_of_id(chapter, n) == ctx->page);
			depth++;
		}
		open = block->wrappers;
		build_node(&v, stack[depth], block->node);
		if (block->cut)
			add(stack[depth], note_node("[" AXIS_BOOK_CHAPTER_BLOCK_CUT_NOTE "]"));
	}
	while (depth > 0) {
		add(stack[depth - 1], stack[depth]);
		depth--;
	}
	g_hash_table_unref(v.as_alt);
	return root;
}
