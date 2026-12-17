/*
 * fuzz-book-chapter.c - libFuzzer target for the rebuild of a book's
 * chapter (import/axis-book-chapter.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input is a chapter's bytes, read as the chapter "OEBPS/ch1.xhtml" of
 * a made-up book whose spine is ch1, ch2 and text/c3, and whose manifest
 * holds the images img/a.jpg and img/b.png.  Whatever it is, the rebuild
 * returns a chapter or a reason without crashing or taking long, and every
 * page it writes is checked by a checker of this file's own, written from
 * HTML's rules and from the allow-list of books' design.md (section 6d), not
 * from the rebuild's code:
 *
 *  - the page is a sequence of tags and text that a tokenizer reads whole:
 *    every '<' begins a tag, every '&' one of the five escapes, every
 *    element of the table (or Axis's span of class book-note) and nothing
 *    else, the void ones (br, wbr, hr, img) written " />" and never closed,
 *    every other one closed in order;
 *  - every attribute is one the list keeps on that element, each within its
 *    range, every id bk-N, every address one that Axis makes (a chapter's
 *    page, ?to= of percent-encoding, #bk-N, an image's address of numbers),
 *    and every img has its src, loading="lazy" and decoding="async";
 *  - the content model holds: no p with an element below it that closes a
 *    p, no heading whose parent is a heading, no a inside an a, li only in
 *    ul or ol, dt and dd only in dl, rt and rp only in ruby, a table's
 *    children caption (first only), thead, tbody and tfoot, theirs tr, a
 *    tr's td and th, with no text among them, a pre that begins with a line
 *    feed begun by two, and no element nested deeper than 32;
 *  - at most 200 pages, and reading the same bytes twice writes the same
 *    pages.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "import/axis-book-chapter.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define BOUND_US (5 * G_USEC_PER_SEC)

#define FAIL(why) do { fprintf(stderr, "fuzz-book-chapter: %s\n", why); abort(); } while (0)

static gint
spine_of(
	const gchar *name,
	gpointer     data
){
	if (strcmp(name, "OEBPS/ch1.xhtml") == 0)
		return 0;
	if (strcmp(name, "OEBPS/ch2.xhtml") == 0)
		return 1;
	if (strcmp(name, "OEBPS/text/c3.xhtml") == 0)
		return 2;
	return -1;
}

static gint
image_of(
	const gchar *name,
	gpointer     data
){
	if (strcmp(name, "OEBPS/img/a.jpg") == 0)
		return 5;
	if (strcmp(name, "OEBPS/img/b.png") == 0)
		return 6;
	return -1;
}

static guint64
image_pixels(
	guint    item,
	gpointer data
){
	return item == 5 ? 30000000 : 1000;
}

/* ── The checker ────────────────────────────────────────────────── */

typedef struct
{
	gchar     *name;
	gboolean   has_text;	/* text that is not white space directly in it */
	guint      children;	/* elements directly in it */
	gboolean   pre_first;	/* a pre whose first child is not yet seen */
} Open;

static const gchar *const kept[] = { "p", "h1", "h2", "h3", "h4", "h5", "h6", "blockquote", "pre", "hr", "ul", "ol",
	"li", "dl", "dt", "dd", "figure", "figcaption", "table", "caption", "thead", "tbody", "tfoot", "tr", "th", "td", "a",
	"em", "strong", "i", "b", "u", "s", "small", "sub", "sup", "cite", "q", "abbr", "code", "kbd", "samp", "var",
	"mark", "dfn", "del", "ins", "ruby", "rt", "rp", "bdi", "bdo", "br", "wbr", "img", "div", "span", NULL };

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

static gboolean
is_void(const gchar *name)
{
	return strcmp(name, "br") == 0 || strcmp(name, "wbr") == 0 || strcmp(name, "hr") == 0 || strcmp(name, "img") == 0;
}

static gboolean
heading(const gchar *name)
{
	return name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && name[2] == '\0';
}

static gboolean
closes_p(const gchar *name)
{
	static const gchar *const list[] = { "blockquote", "dd", "div", "dl", "dt", "figcaption", "figure", "hr", "li",
		"ol", "p", "pre", "table", "ul", NULL };

	return heading(name) || in_list(name, list);
}

/* ASCII digits making a number from @min to @max (a sign allowed when
 * @min is below 0). */
static gboolean
number_in(
	const gchar *s,
	gint64       min,
	gint64       max
){
	gchar *end = NULL;
	gint64 n;

	if (*s == '\0' || (s[0] == '-' && min >= 0) || (s[0] == '0' && s[1] != '\0'))
		return FALSE;
	n = g_ascii_strtoll(s, &end, 10);
	return end != NULL && *end == '\0' && n >= min && n <= max;
}

static gboolean
digits(
	const gchar **p
){
	const gchar *s = *p;

	if (!g_ascii_isdigit(*s) || *s == '0')
		return FALSE;
	while (g_ascii_isdigit(*s))
		s++;
	*p = s;
	return TRUE;
}

static gboolean
bk_id(const gchar *s)
{
	return g_str_has_prefix(s, "bk-") && number_in(s + 3, 1, AXIS_BOOK_CHAPTER_MAX_IDS);
}

/* An address Axis makes for a link. */
static gboolean
link_address(const gchar *v)
{
	const gchar *p = v;

	if (v[0] == '#')
		return bk_id(v + 1);
	if (!g_str_has_prefix(p, "/books/7/read/"))
		return FALSE;
	p += strlen("/books/7/read/");
	if (!digits(&p))
		return FALSE;
	if (*p == '\0')
		return TRUE;
	if (g_str_has_prefix(p, "?to=")) {
		for (p += 4; *p != '\0'; p++) {
			if (!(g_ascii_isalnum(*p) || *p == '-' || *p == '.' || *p == '_' || *p == '~' ||
			      (*p == '%' && g_ascii_isxdigit(p[1]) && g_ascii_isxdigit(p[2]))))
				return FALSE;
			if (*p == '%')
				p += 2;
		}
		return TRUE;
	}
	if (*p++ != '/' || !digits(&p) || *p++ != '#')
		return FALSE;
	return bk_id(p);
}

static gboolean
image_address(const gchar *v)
{
	const gchar *p = v;

	if (!g_str_has_prefix(p, "/books/7/read/image/9/"))
		return FALSE;
	p += strlen("/books/7/read/image/9/");
	return digits(&p) && *p == '\0';
}

static gboolean
language_tag(const gchar *v)
{
	gsize n = strlen(v);
	gsize i = 0;

	if (n < 2 || n > 35)
		return FALSE;
	while (g_ascii_isalpha(v[i]))
		i++;
	if (i < 2 || i > 3)
		return FALSE;
	while (v[i] != '\0') {
		gsize run = 0;

		if (v[i++] != '-')
			return FALSE;
		while (g_ascii_isalnum(v[i])) {
			i++;
			run++;
		}
		if (run < 1 || run > 8)
			return FALSE;
	}
	return TRUE;
}

/* Whether attribute @a="@v" may be on @tag. */
static gboolean
attribute_ok(
	const gchar *tag,
	const gchar *a,
	const gchar *v
){
	if (strcmp(tag, "span") == 0)
		return strcmp(a, "class") == 0 && strcmp(v, AXIS_BOOK_NOTE_CLASS) == 0;
	if (strcmp(a, "class") == 0)
		return strcmp(tag, "bdi") == 0 && strcmp(v, AXIS_BOOK_ADDRESS_CLASS) == 0;
	if (strcmp(a, "lang") == 0)
		return language_tag(v);
	if (strcmp(a, "dir") == 0)
		return strcmp(v, "ltr") == 0 || strcmp(v, "rtl") == 0 || (strcmp(v, "auto") == 0 && strcmp(tag, "bdo") != 0);
	if (strcmp(a, "id") == 0)
		return bk_id(v);
	if (strcmp(tag, "a") == 0)
		return strcmp(a, "href") == 0 && link_address(v);
	if (strcmp(tag, "img") == 0) {
		if (strcmp(a, "src") == 0)
			return image_address(v);
		if (strcmp(a, "alt") == 0)
			return g_utf8_strlen(v, -1) <= AXIS_BOOK_CHAPTER_MAX_ALT;
		if (strcmp(a, "width") == 0 || strcmp(a, "height") == 0)
			return number_in(v, 1, 10000);
		if (strcmp(a, "loading") == 0)
			return strcmp(v, "lazy") == 0;
		if (strcmp(a, "decoding") == 0)
			return strcmp(v, "async") == 0;
		return FALSE;
	}
	if (strcmp(tag, "td") == 0 || strcmp(tag, "th") == 0) {
		if (strcmp(a, "colspan") == 0 || strcmp(a, "rowspan") == 0)
			return number_in(v, 1, 100);
		if (strcmp(tag, "th") == 0 && strcmp(a, "scope") == 0)
			return strcmp(v, "row") == 0 || strcmp(v, "col") == 0 || strcmp(v, "rowgroup") == 0 ||
				strcmp(v, "colgroup") == 0;
		return FALSE;
	}
	if (strcmp(tag, "ol") == 0) {
		if (strcmp(a, "start") == 0)
			return number_in(v, -1000000, 1000000);
		if (strcmp(a, "reversed") == 0)
			return v[0] == '\0';
		if (strcmp(a, "type") == 0)
			return strcmp(v, "1") == 0 || strcmp(v, "a") == 0 || strcmp(v, "A") == 0 || strcmp(v, "i") == 0 ||
				strcmp(v, "I") == 0;
		return FALSE;
	}
	if (strcmp(tag, "li") == 0)
		return strcmp(a, "value") == 0 && number_in(v, -1000000, 1000000);
	if (strcmp(tag, "abbr") == 0)
		return strcmp(a, "title") == 0 && g_utf8_strlen(v, -1) <= AXIS_BOOK_CHAPTER_MAX_TITLE;
	return FALSE;
}

/* What a child may be of its parent, by the content model. */
static void
check_child(
	GPtrArray   *open,
	const gchar *name
){
	const Open *parent = open->len > 0 ? g_ptr_array_index(open, open->len - 1) : NULL;
	const gchar *pn = parent != NULL ? parent->name : "body";
	guint i;

	if (open->len + 1 > AXIS_BOOK_CHAPTER_MAX_NESTING)
		FAIL("an element nested deeper than 32");
	if (closes_p(name)) {
		for (i = 0; i < open->len; i++) {
			if (strcmp(((Open *)g_ptr_array_index(open, i))->name, "p") == 0)
				FAIL("a p with an element below it that closes a p");
		}
	}
	if (heading(name) && heading(pn))
		FAIL("a heading whose parent is a heading");
	if (strcmp(name, "a") == 0) {
		for (i = 0; i < open->len; i++) {
			if (strcmp(((Open *)g_ptr_array_index(open, i))->name, "a") == 0)
				FAIL("an a inside an a");
		}
	}
	if (strcmp(name, "li") == 0 && strcmp(pn, "ul") != 0 && strcmp(pn, "ol") != 0)
		FAIL("an li outside ul and ol");
	if ((strcmp(name, "dt") == 0 || strcmp(name, "dd") == 0) && strcmp(pn, "dl") != 0)
		FAIL("a dt or dd outside dl");
	if ((strcmp(name, "rt") == 0 || strcmp(name, "rp") == 0) && strcmp(pn, "ruby") != 0)
		FAIL("an rt or rp outside ruby");
	if (strcmp(pn, "table") == 0) {
		if (strcmp(name, "caption") == 0 && parent->children != 0)
			FAIL("a caption that is not a table's first child");
		if (strcmp(name, "caption") != 0 && strcmp(name, "thead") != 0 && strcmp(name, "tbody") != 0 &&
		    strcmp(name, "tfoot") != 0)
			FAIL("an element in a table that is not a table part");
	} else if (strcmp(name, "caption") == 0 || strcmp(name, "thead") == 0 || strcmp(name, "tbody") == 0 ||
	           strcmp(name, "tfoot") == 0) {
		FAIL("a table part outside a table");
	}
	if (strcmp(pn, "thead") == 0 || strcmp(pn, "tbody") == 0 || strcmp(pn, "tfoot") == 0) {
		if (strcmp(name, "tr") != 0)
			FAIL("an element in a table section that is not a tr");
	} else if (strcmp(name, "tr") == 0) {
		FAIL("a tr outside a table section");
	}
	if (strcmp(pn, "tr") == 0) {
		if (strcmp(name, "td") != 0 && strcmp(name, "th") != 0)
			FAIL("an element in a tr that is not a cell");
	} else if (strcmp(name, "td") == 0 || strcmp(name, "th") == 0) {
		FAIL("a cell outside a tr");
	}
}

static void
check_text(
	GPtrArray   *open,
	const gchar *text,
	gsize        n
){
	Open *parent = open->len > 0 ? g_ptr_array_index(open, open->len - 1) : NULL;
	gsize i;

	for (i = 0; i < n; i++) {
		if (text[i] == '>')
			FAIL("a '>' in text");
		if (text[i] == '&') {
			static const gchar *const escapes[] = { "&amp;", "&lt;", "&gt;", "&quot;", "&#39;", NULL };
			guint k;
			gboolean ok = FALSE;

			for (k = 0; escapes[k] != NULL && !ok; k++)
				ok = i + strlen(escapes[k]) <= n && memcmp(text + i, escapes[k], strlen(escapes[k])) == 0;
			if (!ok)
				FAIL("a '&' in text that is not an escape");
		}
	}
	if (parent == NULL)
		return;
	if (strcmp(parent->name, "table") == 0 || strcmp(parent->name, "thead") == 0 || strcmp(parent->name, "tbody") == 0 ||
	    strcmp(parent->name, "tfoot") == 0 || strcmp(parent->name, "tr") == 0)
		FAIL("text in a table, a table section or a tr");
	if (parent->pre_first && n > 0 && text[0] == '\n' && (n < 2 || text[1] != '\n'))
		FAIL("a pre that begins with one line feed");
}

static void
open_free(Open *o)
{
	g_free(o->name);
	g_free(o);
}

/* Reads a page whole and checks it. */
static void
check_page(const gchar *html)
{
	g_autoptr(GPtrArray) open = g_ptr_array_new_with_free_func((GDestroyNotify)open_free);
	const gchar *p = html;

	while (*p != '\0') {
		const gchar *lt = strchr(p, '<');
		gsize n = lt != NULL ? (gsize)(lt - p) : strlen(p);

		if (n > 0) {
			Open *parent = open->len > 0 ? g_ptr_array_index(open, open->len - 1) : NULL;

			check_text(open, p, n);
			if (parent != NULL)
				parent->pre_first = FALSE;
		}
		if (lt == NULL)
			break;
		p = lt + 1;
		if (*p == '/') {
			const gchar *gt = strchr(p, '>');
			g_autofree gchar *name = NULL;
			Open *top;

			if (gt == NULL)
				FAIL("an end tag that does not end");
			name = g_strndup(p + 1, (gsize)(gt - p - 1));
			if (open->len == 0)
				FAIL("an end tag with nothing open");
			top = g_ptr_array_index(open, open->len - 1);
			if (strcmp(top->name, name) != 0)
				FAIL("an end tag that does not match");
			if (is_void(name))
				FAIL("a void element closed");
			g_ptr_array_set_size(open, open->len - 1);
			p = gt + 1;
		} else {
			g_autofree gchar *name = NULL;
			g_autoptr(GHashTable) attrs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
			const gchar *s = p;
			gboolean self_closed = FALSE;
			Open *parent = open->len > 0 ? g_ptr_array_index(open, open->len - 1) : NULL;

			while (g_ascii_isalnum(*s))
				s++;
			if (s == p)
				FAIL("a '<' in text");
			name = g_strndup(p, (gsize)(s - p));
			if (!in_list(name, kept))
				FAIL("an element outside the table");
			for (;;) {
				const gchar *a;
				const gchar *q;
				g_autofree gchar *an = NULL;

				if (g_str_has_prefix(s, " />")) {
					self_closed = TRUE;
					s += 3;
					break;
				}
				if (*s == '>') {
					s++;
					break;
				}
				if (*s != ' ')
					FAIL("a tag that is not written as Axis writes one");
				a = ++s;
				while (g_ascii_isalpha(*s))
					s++;
				if (s == a || s[0] != '=' || s[1] != '"')
					FAIL("an attribute that is not written as Axis writes one");
				an = g_strndup(a, (gsize)(s - a));
				q = strchr(s + 2, '"');
				if (q == NULL)
					FAIL("an attribute value that does not end");
				{
					g_autofree gchar *raw = g_strndup(s + 2, (gsize)(q - s - 2));
					g_autoptr(GString) value = g_string_new(NULL);
					const gchar *r;

					for (r = raw; *r != '\0'; r++) {
						if (g_str_has_prefix(r, "&amp;")) {
							g_string_append_c(value, '&');
							r += 4;
						} else if (g_str_has_prefix(r, "&quot;")) {
							g_string_append_c(value, '"');
							r += 5;
						} else if (*r == '&') {
							FAIL("a '&' in a value that is not an escape");
						} else {
							g_string_append_c(value, *r);
						}
					}
					if (!attribute_ok(name, an, value->str))
						FAIL("an attribute outside the list, or out of its range");
					if (g_hash_table_contains(attrs, an))
						FAIL("an attribute twice");
					g_hash_table_insert(attrs, g_strdup(an), g_string_free(g_steal_pointer(&value), FALSE));
				}
				s = q + 1;
			}
			if (self_closed != is_void(name))
				FAIL("a void element not written void, or another one written void");
			if (strcmp(name, "img") == 0 && (!g_hash_table_contains(attrs, "src") ||
			        !g_hash_table_contains(attrs, "loading") || !g_hash_table_contains(attrs, "decoding")))
				FAIL("an img without its src, loading or decoding");
			if (strcmp(name, "span") == 0 && !g_hash_table_contains(attrs, "class"))
				FAIL("a span that is not Axis's note");
			/* The address of an outside link isolates itself: left to right. */
			if (g_hash_table_contains(attrs, "class") && strcmp(name, "span") != 0 &&
			        g_strcmp0(g_hash_table_lookup(attrs, "dir"), "ltr") != 0)
				FAIL("an address that is not isolated left to right");
			check_child(open, name);
			if (parent != NULL) {
				parent->children++;
				parent->pre_first = FALSE;
			}
			if (!self_closed) {
				Open *o = g_new0(Open, 1);

				o->name = g_steal_pointer(&name);
				o->pre_first = strcmp(o->name, "pre") == 0;
				g_ptr_array_add(open, o);
			}
			p = s;
		}
	}
	if (open->len != 0)
		FAIL("an element left open");
}

/* Every page of the chapter, written. */
static GPtrArray *
pages_of(
	const uint8_t *data,
	size_t         size
){
	AxisBookChapterContext ctx;
	g_autoptr(AxisBookChapter) chapter = NULL;
	const gchar *problem = NULL;
	GPtrArray *pages = g_ptr_array_new_with_free_func(g_free);
	guint p;

	memset(&ctx, 0, sizeof(ctx));
	ctx.name = "OEBPS/ch1.xhtml";
	ctx.spine = 0;
	ctx.title = "The Saltmere Ledger";
	ctx.spine_of = spine_of;
	ctx.image_of = image_of;
	chapter = axis_book_chapter_read((const gchar *)data, size, &ctx, &problem);
	if (chapter == NULL) {
		if (problem == NULL || !g_utf8_validate(problem, -1, NULL))
			FAIL("a chapter refused without a reason");
		/* A refusal: its reason, marked as no page. */
		g_ptr_array_add(pages, g_strconcat("\001", problem, NULL));
		return pages;
	}
	if (axis_book_chapter_get_n_pages(chapter) < 1 || axis_book_chapter_get_n_pages(chapter) >
	    AXIS_BOOK_CHAPTER_MAX_PAGES)
		FAIL("a number of pages out of its bounds");
	for (p = 1; p <= axis_book_chapter_get_n_pages(chapter); p++) {
		AxisBookPageContext page;

		memset(&page, 0, sizeof(page));
		page.book_id = 7;
		page.file_id = 9;
		page.spine = 0;
		page.page = p;
		page.image_pixels = image_pixels;
		g_ptr_array_add(pages, axis_book_chapter_page_html(chapter, &page));
	}
	return pages;
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	gint64 start = g_get_monotonic_time();
	g_autoptr(GPtrArray) pages = NULL;
	g_autoptr(GPtrArray) again = NULL;
	guint i;

	if (size > AXIS_BOOK_CHAPTER_MAX_BYTES)
		return 0;
	pages = pages_of(data, size);
	if (g_get_monotonic_time() - start > BOUND_US)
		FAIL("a chapter that took too long");
	again = pages_of(data, size);
	if (pages->len != again->len)
		FAIL("two readings of the same bytes cut different pages");
	for (i = 0; i < pages->len; i++) {
		if (strcmp(g_ptr_array_index(pages, i), g_ptr_array_index(again, i)) != 0)
			FAIL("two readings of the same bytes wrote different pages");
	}
	for (i = 0; i < pages->len; i++) {
		const gchar *page = g_ptr_array_index(pages, i);

		if (page[0] != '\001')
			check_page(page);
	}
	return 0;
}
