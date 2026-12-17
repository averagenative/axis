/*
 * axis-book-chapter.h - a chapter of a book, rebuilt from an allow-list, cut
 * into pages; and a book's table of contents
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The reader in the browser (books, design.md section 6d) never copies a
 * book's markup.  A chapter is read by the bounded XML reader in its XHTML
 * mode (8 MiB, a nesting of 64, 32 attributes, 100,000 elements), and its
 * events go through the allow-list into a tree of Axis's own: a node is a tag
 * of Axis's table (AxisBookTag), a few attributes whose values Axis wrote,
 * a run of text, and children.  Elements are kept, kept as div, unwrapped,
 * dropped, or dropped with a placeholder of Axis's in their place, as the
 * table of section 6d says; only an element in the XHTML namespace is kept
 * or unwrapped (and epub:switch's epub:default); the SVG cover form becomes
 * one img.  Attributes are kept only from the list, each within its range;
 * ids become bk-N, N their number in the chapter (at most
 * AXIS_BOOK_CHAPTER_MAX_IDS); links become addresses that Axis makes (at
 * most AXIS_BOOK_CHAPTER_MAX_LINKS), images Axis's address of a manifest's
 * item of the four image types, and an address outside the book no link,
 * its http or https address shown as text without bidirectional controls.
 *
 * Then the content model: the rules by which an HTML parser would close,
 * move or reopen an element of Axis's are applied to the tree, so that the
 * page the browser builds is the tree Axis wrote (design.md, "The content
 * model"), and elements nested deeper than AXIS_BOOK_CHAPTER_MAX_NESTING are
 * unwrapped.
 *
 * Then the pages: the chapter's blocks (the children of body, a lone div
 * opened, a div too large for a page opened) are cut into pages of
 * AXIS_BOOK_CHAPTER_PAGE_TEXT bytes of text or AXIS_BOOK_CHAPTER_PAGE_NODES
 * nodes, at the edges of blocks, a block larger than
 * AXIS_BOOK_CHAPTER_BLOCK_TEXT or AXIS_BOOK_CHAPTER_BLOCK_NODES cut with a
 * note, at most AXIS_BOOK_CHAPTER_MAX_PAGES pages.  The same bytes give the
 * same pages every time.
 *
 * A page is written by axis_book_chapter_page_html() here (the fuzz target's
 * and the tests' writer) and by the reader's views with htmx-glib's nodes
 * (src/modules/books/axis-books-read.c), which write the same HTML; a run of
 * text is always text, escaped as htmx-glib escapes it.  No function here
 * returns a book's markup.
 *
 * The contents (axis_book_contents_read()) are read from the navigation
 * document's nav of epub:type toc, else from the NCX's navMap, by the same
 * reader in the same mode, within AXIS_BOOK_CONTENTS_MAX_ENTRIES entries,
 * AXIS_BOOK_CONTENTS_MAX_LEVELS levels and AXIS_BOOK_CONTENTS_MAX_LABEL
 * characters a label.
 *
 * GLib only: in the fuzz library, read by tests/fuzz/fuzz-book-chapter.c and
 * fuzz-book-contents.c.
 */

#ifndef AXIS_BOOK_CHAPTER_H
#define AXIS_BOOK_CHAPTER_H

#include <glib.h>

#include "import/axis-book-epub.h"

G_BEGIN_DECLS

/* The bounds of section 6d. */
#define AXIS_BOOK_CHAPTER_MAX_BYTES     (8 * 1024 * 1024)	/* a chapter's entry, inflated */
#define AXIS_BOOK_CHAPTER_MAX_ELEMENTS  100000
#define AXIS_BOOK_CHAPTER_MAX_DEPTH     64	/* nesting read */
#define AXIS_BOOK_CHAPTER_MAX_NESTING   32	/* nesting kept */
#define AXIS_BOOK_CHAPTER_MAX_IDS       10000
#define AXIS_BOOK_CHAPTER_MAX_LINKS     10000
#define AXIS_BOOK_CHAPTER_PAGE_TEXT     (64 * 1024)
#define AXIS_BOOK_CHAPTER_PAGE_NODES    5000
#define AXIS_BOOK_CHAPTER_BLOCK_TEXT    (256 * 1024)
#define AXIS_BOOK_CHAPTER_BLOCK_NODES   20000
#define AXIS_BOOK_CHAPTER_MAX_PAGES     200
#define AXIS_BOOK_CHAPTER_PAGE_IMAGES   100
#define AXIS_BOOK_CHAPTER_PAGE_PIXELS   G_GUINT64_CONSTANT(200000000)
#define AXIS_BOOK_CHAPTER_MAX_ALT       500	/* characters */
#define AXIS_BOOK_CHAPTER_MAX_TITLE     200
#define AXIS_BOOK_CHAPTER_MAX_SHOWN     200	/* characters of an address outside the book */
#define AXIS_BOOK_CHAPTER_MAX_TO        256	/* bytes of a fragment in ?to= */
#define AXIS_BOOK_CHAPTER_MAX_LANG      35
#define AXIS_BOOK_CHAPTER_MAX_NUMBER    1000000	/* start and value, either side of 0 */

#define AXIS_BOOK_CONTENTS_MAX_ENTRIES  2000
#define AXIS_BOOK_CONTENTS_MAX_LEVELS   6
#define AXIS_BOOK_CONTENTS_MAX_LABEL    300

/* Axis's table of the elements a page holds.  0 is a run of text. */
typedef enum
{
	AXIS_BOOK_TAG_TEXT = 0,
	AXIS_BOOK_TAG_P, AXIS_BOOK_TAG_H1, AXIS_BOOK_TAG_H2, AXIS_BOOK_TAG_H3, AXIS_BOOK_TAG_H4, AXIS_BOOK_TAG_H5,
	AXIS_BOOK_TAG_H6, AXIS_BOOK_TAG_BLOCKQUOTE, AXIS_BOOK_TAG_PRE, AXIS_BOOK_TAG_HR, AXIS_BOOK_TAG_UL,
	AXIS_BOOK_TAG_OL, AXIS_BOOK_TAG_LI, AXIS_BOOK_TAG_DL, AXIS_BOOK_TAG_DT, AXIS_BOOK_TAG_DD,
	AXIS_BOOK_TAG_FIGURE, AXIS_BOOK_TAG_FIGCAPTION, AXIS_BOOK_TAG_TABLE, AXIS_BOOK_TAG_CAPTION,
	AXIS_BOOK_TAG_THEAD, AXIS_BOOK_TAG_TBODY, AXIS_BOOK_TAG_TFOOT, AXIS_BOOK_TAG_TR, AXIS_BOOK_TAG_TH,
	AXIS_BOOK_TAG_TD, AXIS_BOOK_TAG_A, AXIS_BOOK_TAG_EM, AXIS_BOOK_TAG_STRONG, AXIS_BOOK_TAG_I,
	AXIS_BOOK_TAG_B, AXIS_BOOK_TAG_U, AXIS_BOOK_TAG_S, AXIS_BOOK_TAG_SMALL, AXIS_BOOK_TAG_SUB,
	AXIS_BOOK_TAG_SUP, AXIS_BOOK_TAG_CITE, AXIS_BOOK_TAG_Q, AXIS_BOOK_TAG_ABBR, AXIS_BOOK_TAG_CODE,
	AXIS_BOOK_TAG_KBD, AXIS_BOOK_TAG_SAMP, AXIS_BOOK_TAG_VAR, AXIS_BOOK_TAG_MARK, AXIS_BOOK_TAG_DFN,
	AXIS_BOOK_TAG_DEL, AXIS_BOOK_TAG_INS, AXIS_BOOK_TAG_RUBY, AXIS_BOOK_TAG_RT, AXIS_BOOK_TAG_RP,
	AXIS_BOOK_TAG_BDI, AXIS_BOOK_TAG_BDO, AXIS_BOOK_TAG_BR, AXIS_BOOK_TAG_WBR, AXIS_BOOK_TAG_IMG,
	AXIS_BOOK_TAG_DIV,
	/* Axis's own: a placeholder, or a note, written as <span class="book-note">. */
	AXIS_BOOK_TAG_NOTE,
	AXIS_BOOK_TAG_N
} AxisBookTag;

/* The element's name ("p"; "span" for a note); %NULL for a run of text. */
const gchar *
axis_book_tag_name(AxisBookTag tag);

/* Whether it is written as a void element (br, wbr, hr, img). */
gboolean
axis_book_tag_is_void(AxisBookTag tag);

/* The class Axis gives a note's span. */
#define AXIS_BOOK_NOTE_CLASS "book-note"

/* The class Axis gives the element that holds the address of an outside link
 * (a bdi with dir="ltr"). */
#define AXIS_BOOK_ADDRESS_CLASS "book-address"

/* What a link of a chapter leads to. */
typedef enum
{
	AXIS_BOOK_LINK_NONE,
	AXIS_BOOK_LINK_ITEM,	/* another item of the spine: /books/<id>/read/<n>[?to=] */
	AXIS_BOOK_LINK_HERE	/* an id of this chapter: #bk-N, on its page */
} AxisBookLinkKind;

/* The most attributes Axis writes on one element (besides an a's href and
 * an img's src, which depend on the page). */
#define AXIS_BOOK_NODE_MAX_ATTRIBUTES 8

typedef struct _AxisBookNode AxisBookNode;

struct _AxisBookNode
{
	AxisBookTag       tag;
	gchar            *text;	/* a run of text: its text; a note: its text */
	/* A note that is the address of an outside link, shown after its text:
	 * written as <bdi class="book-address" dir="ltr">, which isolates it
	 * from the text around it. */
	gboolean          address;
	/* The attributes Axis wrote: constant names, values of Axis's making. */
	guint             n_attributes;
	const gchar      *attribute_names[AXIS_BOOK_NODE_MAX_ATTRIBUTES];
	gchar            *attribute_values[AXIS_BOOK_NODE_MAX_ATTRIBUTES];
	/* a: where it leads. */
	AxisBookLinkKind  link;
	guint             link_item;	/* the spine's index (0-based) */
	gchar            *link_fragment;	/* the target's id, as the book wrote it */
	guint             link_id;	/* AXIS_BOOK_LINK_HERE: N of bk-N */
	/* img: the manifest's item (0-based) of the picture. */
	guint             image_item;
	GPtrArray        *children;	/* AxisBookNode, or NULL */
	/* Counted once the tree is made: in this node and below. */
	guint64           text_bytes;
	guint             nodes;
	/* The converter's rules only (axis_book_chapter_rebuild_converted()):
	 * the id as the book wrote it, on the first element that has it (no
	 * bk-N is written: the normaliser numbers the targets); and a note
	 * with no text that is a page break (mbp:pagebreak), a mark of the
	 * split that is never written. */
	gchar            *book_id;
	gboolean          pagebreak;
	/* The normaliser's own counts, in this node and below: its targets,
	 * its marks of the split, and its text other than white space and
	 * images. */
	guint             n_targets;
	guint             n_marks;
	guint64           n_ink;
};

/* How a chapter's addresses are resolved. */
typedef struct
{
	const gchar *name;	/* the chapter's entry's name */
	guint        spine;	/* its index in the spine */
	const gchar *title;	/* the book's title: the alt of a cover */
	/* The spine's index of the item whose entry is @name, or -1. */
	gint         (*spine_of)(const gchar *name, gpointer data);
	/* The manifest's index of the item whose entry is @name, when it is one
	 * of the four image types and its entry exists, or -1. */
	gint         (*image_of)(const gchar *name, gpointer data);
	gpointer     data;
} AxisBookChapterContext;

/* A context that resolves against an EPUB's manifest and spine. */
void
axis_book_chapter_context_init(
	AxisBookChapterContext *ctx,
	AxisBookEpub           *epub,
	guint                   spine,
	const gchar            *title
);

typedef struct _AxisBookChapter AxisBookChapter;

/**
 * axis_book_chapter_read:
 * @xhtml: the chapter's bytes
 * @problem: (out): why it is not shown, a fixed sentence fragment
 *
 * Returns: (transfer full) (nullable): the chapter, rebuilt and cut, or
 *   %NULL with *@problem
 */
AxisBookChapter *
axis_book_chapter_read(
	const gchar                  *xhtml,
	gsize                         length,
	const AxisBookChapterContext *ctx,
	const gchar                 **problem
);

void
axis_book_chapter_free(AxisBookChapter *self);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisBookChapter, axis_book_chapter_free)

/* How many pages it has (at least 1). */
guint
axis_book_chapter_get_n_pages(AxisBookChapter *self);

/* For tests: a smaller bound of pages than AXIS_BOOK_CHAPTER_MAX_PAGES, or
 * 0 for that one. */
void
axis_book_chapter_set_test_max_pages(guint pages);

/* Whether pages past AXIS_BOOK_CHAPTER_MAX_PAGES were left out. */
gboolean
axis_book_chapter_get_cut(AxisBookChapter *self);

/* The page (1-based) of bk-@id, or 0 when no page holds it. */
guint
axis_book_chapter_page_of_id(
	AxisBookChapter *self,
	guint            id
);

/* N of the bk-N that the book's id @book_id became, or 0. */
guint
axis_book_chapter_id_of(
	AxisBookChapter *self,
	const gchar     *book_id
);

/* The rebuilt tree: its root's children (for tests). */
AxisBookNode *
axis_book_chapter_get_root(AxisBookChapter *self);

/* ── The converter's rules ──────────────────────────────────────── */

/**
 * axis_book_chapter_rebuild_converted:
 * @reader: the part's reader, made by the normaliser in the mending mode
 *   (indexer/axis-indexer-xml-mend.h) with the normaliser's bounds
 * @ctx: how its addresses are resolved
 * @problem: (out): why not, the reader's sentence fragment
 *
 * The rebuild of section 6d with the converter's rules of section 6e, for
 * the normaliser of the MOBI converter alone (import/axis-book-normalise.c):
 *
 *  - an element with no namespace in scope is read as XHTML;
 *  - an element whose prefix no xmlns declares, or whose namespace is
 *    neither XHTML's, SVG's, MathML's nor that of EPUB's own, is unwrapped;
 *    mbp:pagebreak becomes a page break (AxisBookNode.pagebreak) and its
 *    content stays; an undeclared svg: or math: prefix gets the placeholder
 *    of a drawing or a formula;
 *  - an element that is unwrapped and that the rebuild does not name (span,
 *    font, big, tt, time, data, label, legend, fieldset, form, dialog,
 *    html, body and bdo are named), and that held text, gets a U+0020
 *    before its content and after it;
 *  - the alt of an img whose src names no image that passes is a note;
 *  - content in a table outside its cells is put, where it stands, into a
 *    td of its own, placed as a loose cell is, so that the content model
 *    moves nothing;
 *  - no id is written: an element's id as the book wrote it is kept in
 *    AxisBookNode.book_id on its first element, and an element that is
 *    unwrapped or dropped leaves its id on an empty a where it began;
 *  - every link inside the book is AXIS_BOOK_LINK_ITEM, its own chapter's
 *    included, with its fragment as the book wrote it, and no bound of
 *    links.
 *
 * The content model is applied; the tree is not cut into pages.
 *
 * Returns: (transfer full) (nullable): the tree's root (a div standing for
 *   body), free with axis_book_node_free(); %NULL when the reader refused
 *   the part
 */
AxisBookNode *
axis_book_chapter_rebuild_converted(
	AxisXmlReader                *reader,
	const AxisBookChapterContext *ctx,
	const gchar                 **problem
);

void
axis_book_node_free(AxisBookNode *node);

/* ── A page ─────────────────────────────────────────────────────── */

/* A block of a page, with the divs opened around it (outermost first). */
typedef struct
{
	AxisBookNode *node;
	GPtrArray    *wrappers;	/* AxisBookNode (borrowed); NULL for none */
	gboolean      cut;	/* a block cut at its bound: a note follows it */
} AxisBookBlock;

typedef struct
{
	GPtrArray *blocks;	/* AxisBookBlock (borrowed from the chapter) */
	guint      n;	/* 1-based */
} AxisBookPageBlocks;

/* The blocks of page @page (1-based); %NULL past the last. */
const AxisBookPageBlocks *
axis_book_chapter_get_page(
	AxisBookChapter *self,
	guint            page
);

/* What a page's addresses are made of. */
typedef struct
{
	gint64       book_id;
	gint64       file_id;
	gint64       copy_id;	/* the EPUB copy read (a conversion's id), 0: the book's own file */
	guint        spine;	/* the chapter's index in the spine, 0-based */
	guint        page;	/* 1-based */
	/* The pixels of the manifest's item @item by its header, or 0 when it
	 * cannot be read; %NULL: every image counts 1 pixel. */
	guint64      (*image_pixels)(guint item, gpointer data);
	gpointer     data;
} AxisBookPageContext;

/* The images of a page that are shown as their alt instead (past
 * AXIS_BOOK_CHAPTER_PAGE_IMAGES or AXIS_BOOK_CHAPTER_PAGE_PIXELS, or whose
 * header cannot be read): a set of AxisBookNode. */
GHashTable *
axis_book_chapter_page_images_as_alt(
	AxisBookChapter           *self,
	const AxisBookPageContext *ctx
);

/* The address of an a, or %NULL when it is no link. */
gchar *
axis_book_chapter_link_href(
	AxisBookChapter           *self,
	const AxisBookNode        *node,
	const AxisBookPageContext *ctx
);

/* The address of an img. */
gchar *
axis_book_chapter_image_src(
	const AxisBookNode        *node,
	const AxisBookPageContext *ctx
);

/* The text written for an img shown as its alt (its alt, else the note). */
const gchar *
axis_book_chapter_image_alt(const AxisBookNode *node);

/* The value of attribute @name of @node, or %NULL. */
const gchar *
axis_book_node_attribute(
	const AxisBookNode *node,
	const gchar        *name
);

/* The note after a block cut at its bound, and on the last page of a
 * chapter cut short. */
#define AXIS_BOOK_CHAPTER_BLOCK_CUT_NOTE "The rest of this part is in the book's file: Axis shows this much of it."
#define AXIS_BOOK_CHAPTER_PAGES_CUT_NOTE "The rest of this chapter is in the book's file: Axis shows its first 200 pages."

/* Page @page's content as HTML, as the reader's views write it with
 * htmx-glib (the attributes of an element in the order of
 * axis_book_node_attributes(), then a's href or img's src, then img's
 * loading and decoding). */
gchar *
axis_book_chapter_page_html(
	AxisBookChapter           *self,
	const AxisBookPageContext *ctx
);

/* Percent-encodes @text for an address: every byte but letters, digits and
 * "-._~". */
gchar *
axis_book_percent_encode(const gchar *text);

/* ── The contents ───────────────────────────────────────────────── */

typedef struct
{
	guint  level;	/* 1 to AXIS_BOOK_CONTENTS_MAX_LEVELS */
	gchar *label;
	gchar *name;	/* the entry's name it leads to, or NULL */
	gchar *fragment;	/* NULL for none */
} AxisBookContentsEntry;

typedef enum
{
	AXIS_BOOK_CONTENTS_NAV,
	AXIS_BOOK_CONTENTS_NCX
} AxisBookContentsForm;

/**
 * axis_book_contents_read:
 * @name: the entry's name of the navigation document or the NCX
 * @entries: (out) (transfer full): AxisBookContentsEntry
 *
 * Returns: whether it was read (an empty list is read)
 */
gboolean
axis_book_contents_read(
	AxisBookContentsForm   form,
	const gchar           *bytes,
	gsize                  length,
	const gchar           *name,
	GPtrArray            **entries,
	const gchar          **problem
);

void
axis_book_contents_entry_free(AxisBookContentsEntry *entry);

G_END_DECLS

#endif /* AXIS_BOOK_CHAPTER_H */
