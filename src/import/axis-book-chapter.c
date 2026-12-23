/*
 * axis-book-chapter.c - a chapter of a book, rebuilt from an allow-list and
 * cut into pages; and a book's table of contents (see axis-book-chapter.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "import/axis-book-chapter.h"

#include <string.h>

#include "import/axis-book-image.h"
#include "indexer/axis-indexer-xml.h"

#define NS_XHTML  "http://www.w3.org/1999/xhtml"
#define NS_SVG    "http://www.w3.org/2000/svg"
#define NS_XLINK  "http://www.w3.org/1999/xlink"
#define NS_MATHML "http://www.w3.org/1998/Math/MathML"
#define NS_OPS    "http://www.idpf.org/2007/ops"
#define NS_XML    "http://www.w3.org/XML/1998/namespace"

#define NOTE_EMBEDDED "[Something embedded that Axis does not show]"
#define NOTE_MEDIA    "[Sound or video that Axis does not show]"
#define NOTE_DRAWING  "[A drawing that Axis does not show]"
#define NOTE_FORMULA  "[A formula that Axis does not show]"
#define NOTE_PICTURE  "[A picture that Axis does not show]"

/* ── Axis's table ───────────────────────────────────────────────── */

static const gchar *const tag_names[AXIS_BOOK_TAG_N] = {
	NULL,
	"p", "h1", "h2", "h3", "h4", "h5", "h6", "blockquote", "pre", "hr", "ul", "ol", "li", "dl", "dt", "dd",
	"figure", "figcaption", "table", "caption", "thead", "tbody", "tfoot", "tr", "th", "td", "a", "em",
	"strong", "i", "b", "u", "s", "small", "sub", "sup", "cite", "q", "abbr", "code", "kbd", "samp", "var",
	"mark", "dfn", "del", "ins", "ruby", "rt", "rp", "bdi", "bdo", "br", "wbr", "img", "div",
	"span"
};

const gchar *
axis_book_tag_name(AxisBookTag tag)
{
	return tag < AXIS_BOOK_TAG_N ? tag_names[tag] : NULL;
}

gboolean
axis_book_tag_is_void(AxisBookTag tag)
{
	return tag == AXIS_BOOK_TAG_BR || tag == AXIS_BOOK_TAG_WBR || tag == AXIS_BOOK_TAG_HR || tag == AXIS_BOOK_TAG_IMG;
}

static gboolean
is_heading(AxisBookTag tag)
{
	return tag >= AXIS_BOOK_TAG_H1 && tag <= AXIS_BOOK_TAG_H6;
}

static gboolean
is_table_part(AxisBookTag tag)
{
	return tag == AXIS_BOOK_TAG_CAPTION || tag == AXIS_BOOK_TAG_THEAD || tag == AXIS_BOOK_TAG_TBODY ||
		tag == AXIS_BOOK_TAG_TFOOT || tag == AXIS_BOOK_TAG_TR || tag == AXIS_BOOK_TAG_TH || tag == AXIS_BOOK_TAG_TD;
}

/* The tags Axis writes whose start tag closes an open p (HTML's "in body"). */
static gboolean
closes_p(AxisBookTag tag)
{
	switch (tag) {
	case AXIS_BOOK_TAG_BLOCKQUOTE:
	case AXIS_BOOK_TAG_DD:
	case AXIS_BOOK_TAG_DIV:
	case AXIS_BOOK_TAG_DL:
	case AXIS_BOOK_TAG_DT:
	case AXIS_BOOK_TAG_FIGCAPTION:
	case AXIS_BOOK_TAG_FIGURE:
	case AXIS_BOOK_TAG_HR:
	case AXIS_BOOK_TAG_LI:
	case AXIS_BOOK_TAG_OL:
	case AXIS_BOOK_TAG_P:
	case AXIS_BOOK_TAG_PRE:
	case AXIS_BOOK_TAG_TABLE:
	case AXIS_BOOK_TAG_UL:
		return TRUE;
	default:
		return is_heading(tag);
	}
}

/* What becomes of an XHTML element. */
typedef enum
{
	BECOME_UNWRAP,
	BECOME_KEEP,
	BECOME_DROP,
	BECOME_NOTE
} Become;

static Become
xhtml_element(
	const gchar  *local,
	AxisBookTag  *tag,
	const gchar **note
){
	static const gchar *const as_div[] = { "div", "section", "article", "aside", "header", "footer", "nav", "main",
		"address", "hgroup", "center", "details", NULL };
	static const gchar *const dropped[] = { "script", "noscript", "template", "style", "head", "title", "meta",
		"link", "base", "input", "button", "select", "option", "optgroup", "textarea", "datalist", NULL };
	static const gchar *const embedded[] = { "iframe", "frame", "frameset", "object", "embed", "applet", "param",
		NULL };
	static const gchar *const media[] = { "audio", "video", "source", "track", NULL };
	static const gchar *const drawing[] = { "canvas", "map", "area", "svg", NULL };
	guint i;

	*tag = AXIS_BOOK_TAG_TEXT;
	*note = NULL;
	for (i = AXIS_BOOK_TAG_P; i < AXIS_BOOK_TAG_DIV; i++) {
		if (strcmp(local, tag_names[i]) == 0) {
			*tag = (AxisBookTag)i;
			return BECOME_KEEP;
		}
	}
	for (i = 0; as_div[i] != NULL; i++) {
		if (strcmp(local, as_div[i]) == 0) {
			*tag = AXIS_BOOK_TAG_DIV;
			return BECOME_KEEP;
		}
	}
	if (strcmp(local, "summary") == 0) {
		*tag = AXIS_BOOK_TAG_P;
		return BECOME_KEEP;
	}
	for (i = 0; dropped[i] != NULL; i++) {
		if (strcmp(local, dropped[i]) == 0)
			return BECOME_DROP;
	}
	for (i = 0; embedded[i] != NULL; i++) {
		if (strcmp(local, embedded[i]) == 0) {
			*note = NOTE_EMBEDDED;
			return BECOME_NOTE;
		}
	}
	for (i = 0; media[i] != NULL; i++) {
		if (strcmp(local, media[i]) == 0) {
			*note = NOTE_MEDIA;
			return BECOME_NOTE;
		}
	}
	for (i = 0; drawing[i] != NULL; i++) {
		if (strcmp(local, drawing[i]) == 0) {
			*note = NOTE_DRAWING;
			return BECOME_NOTE;
		}
	}
	if (strcmp(local, "math") == 0) {
		*note = NOTE_FORMULA;
		return BECOME_NOTE;
	}
	/* span, font, big, tt, time, data, label, legend, fieldset, form,
	 * dialog, html, body, and every XHTML element not named. */
	return BECOME_UNWRAP;
}

/* ── Nodes ──────────────────────────────────────────────────────── */

static AxisBookNode *
node_new(AxisBookTag tag)
{
	AxisBookNode *node = g_new0(AxisBookNode, 1);

	node->tag = tag;
	return node;
}

static void
node_free(AxisBookNode *node)
{
	guint i;

	if (node == NULL)
		return;
	g_free(node->text);
	for (i = 0; i < node->n_attributes; i++)
		g_free(node->attribute_values[i]);
	g_free(node->link_fragment);
	g_free(node->book_id);
	if (node->children != NULL)
		g_ptr_array_unref(node->children);
	g_free(node);
}

void
axis_book_node_free(AxisBookNode *node)
{
	node_free(node);
}

static GPtrArray *
children_new(void)
{
	return g_ptr_array_new_with_free_func((GDestroyNotify)node_free);
}

static void
node_add_attribute(
	AxisBookNode *node,
	const gchar  *name,
	gchar        *value
){
	if (node->n_attributes >= AXIS_BOOK_NODE_MAX_ATTRIBUTES) {
		g_free(value);
		return;
	}
	node->attribute_names[node->n_attributes] = name;
	node->attribute_values[node->n_attributes] = value;
	node->n_attributes++;
}

const gchar *
axis_book_node_attribute(
	const AxisBookNode *node,
	const gchar        *name
){
	guint i;

	for (i = 0; i < node->n_attributes; i++) {
		if (strcmp(node->attribute_names[i], name) == 0)
			return node->attribute_values[i];
	}
	return NULL;
}

/* Appends a run of text to @list, merged with a run before it. */
static void
append_text(
	GPtrArray   *list,
	const gchar *text,
	gsize        length
){
	AxisBookNode *last;

	if (length == 0)
		return;
	last = list->len > 0 ? g_ptr_array_index(list, list->len - 1) : NULL;
	if (last != NULL && last->tag == AXIS_BOOK_TAG_TEXT) {
		gsize had = strlen(last->text);

		last->text = g_realloc(last->text, had + length + 1);
		memcpy(last->text + had, text, length);
		last->text[had + length] = '\0';
		return;
	}
	last = node_new(AXIS_BOOK_TAG_TEXT);
	last->text = g_strndup(text, length);
	g_ptr_array_add(list, last);
}

static AxisBookNode *
note_new(const gchar *text)
{
	AxisBookNode *node = node_new(AXIS_BOOK_TAG_NOTE);

	node->text = g_strdup(text);
	return node;
}

static gboolean
all_space(const gchar *text)
{
	for (; *text != '\0'; text++) {
		if (*text != ' ' && *text != '\t' && *text != '\n' && *text != '\r')
			return FALSE;
	}
	return TRUE;
}

/* ── Values ─────────────────────────────────────────────────────── */

/* At most @max characters of @text (valid UTF-8). */
static gchar *
cut_chars(
	const gchar *text,
	glong        max
){
	if (g_utf8_strlen(text, -1) <= max)
		return g_strdup(text);
	return g_utf8_substring(text, 0, max);
}

/* A language tag: 2 or 3 letters, then subtags of 1 to 8 letters or digits
 * joined by hyphens, at most 35 characters. */
static gboolean
language_tag(const gchar *value)
{
	gsize n = strlen(value);
	gsize i = 0;
	gsize run;

	if (n < 2 || n > AXIS_BOOK_CHAPTER_MAX_LANG)
		return FALSE;
	while (i < n && g_ascii_isalpha(value[i]))
		i++;
	if (i < 2 || i > 3)
		return FALSE;
	while (i < n) {
		if (value[i] != '-')
			return FALSE;
		i++;
		run = 0;
		while (i < n && g_ascii_isalnum(value[i])) {
			i++;
			run++;
		}
		if (run < 1 || run > 8)
			return FALSE;
	}
	return TRUE;
}

/* A whole number from @min to @max, written as ASCII digits with an
 * optional sign, white space around it taken off. */
static gboolean
whole_number(
	const gchar *value,
	gint64       min,
	gint64       max,
	gint64      *out
){
	gint64 n = 0;
	gboolean negative = FALSE;
	guint digits = 0;

	while (g_ascii_isspace(*value))
		value++;
	if (*value == '-' || *value == '+')
		negative = *value++ == '-';
	while (g_ascii_isdigit(*value)) {
		if (++digits > 7)
			return FALSE;
		n = n * 10 + (*value++ - '0');
	}
	while (g_ascii_isspace(*value))
		value++;
	if (digits == 0 || *value != '\0')
		return FALSE;
	if (negative)
		n = -n;
	if (n < min || n > max)
		return FALSE;
	*out = n;
	return TRUE;
}

gchar *
axis_book_percent_encode(const gchar *text)
{
	GString *out = g_string_new(NULL);
	const guchar *p;

	for (p = (const guchar *)text; *p != '\0'; p++) {
		if (g_ascii_isalnum(*p) || *p == '-' || *p == '.' || *p == '_' || *p == '~')
			g_string_append_c(out, (gchar)*p);
		else
			g_string_append_printf(out, "%%%02X", *p);
	}
	return g_string_free(out, FALSE);
}

/* @text percent-decoded when that gives valid UTF-8 without NUL; else as
 * it is. */
static gchar *
percent_decode_or_keep(const gchar *text)
{
	GString *out = g_string_new(NULL);
	const gchar *p;

	for (p = text; *p != '\0'; p++) {
		if (*p == '%' && g_ascii_isxdigit(p[1]) && g_ascii_isxdigit(p[2])) {
			g_string_append_c(out, (gchar)(g_ascii_xdigit_value(p[1]) * 16 + g_ascii_xdigit_value(p[2])));
			p += 2;
		} else {
			g_string_append_c(out, *p);
		}
	}
	if (memchr(out->str, '\0', out->len) != NULL || !g_utf8_validate(out->str, (gssize)out->len, NULL)) {
		g_string_free(out, TRUE);
		return g_strdup(text);
	}
	return g_string_free(out, FALSE);
}

/* Whether @c is a bidirectional control: U+061C, U+200E, U+200F, U+202A to
 * U+202E, U+2066 to U+2069. */
static gboolean
bidi_control(gunichar c)
{
	return c == 0x061c || c == 0x200e || c == 0x200f || (c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069);
}

/* An address outside the book as it is shown: without bidirectional
 * controls or line breaks, at most AXIS_BOOK_CHAPTER_MAX_SHOWN characters. */
static gchar *
address_shown(const gchar *address)
{
	GString *out = g_string_new(NULL);
	const gchar *p;
	glong n = 0;

	for (p = address; *p != '\0' && n < AXIS_BOOK_CHAPTER_MAX_SHOWN; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (bidi_control(c) || c == '\t' || c == '\n' || c == '\r')
			continue;
		g_string_append_unichar(out, c);
		n++;
	}
	return g_string_free(out, FALSE);
}

/* How an address of a book is read: split at its first '#'; "outside" for
 * a query, a scheme or "//"; else its path and fragment. */
typedef enum
{
	ADDRESS_INSIDE,
	ADDRESS_OUTSIDE_WEB,	/* http or https */
	ADDRESS_OUTSIDE,	/* any other scheme, a query, // */
	ADDRESS_REFUSED	/* a path that starts with '/' */
} AddressKind;

static AddressKind
address_split(
	const gchar  *value,
	gsize        *path_length,
	const gchar **fragment
){
	const gchar *hash = strchr(value, '#');
	gsize n = hash != NULL ? (gsize)(hash - value) : strlen(value);
	gsize i;

	*path_length = n;
	*fragment = hash != NULL ? hash + 1 : NULL;
	for (i = 0; i < n && g_ascii_isalpha(value[i]); i++)
		;
	if (i > 0 && i < n && value[i] == ':') {
		if ((i == 4 && g_ascii_strncasecmp(value, "http", 4) == 0) || (i == 5 && g_ascii_strncasecmp(value, "https",
		    5) == 0))
			return ADDRESS_OUTSIDE_WEB;
		return ADDRESS_OUTSIDE;
	}
	if (memchr(value, '?', n) != NULL || (n >= 2 && value[0] == '/' && value[1] == '/'))
		return ADDRESS_OUTSIDE;
	if (n > 0 && value[0] == '/')
		return ADDRESS_REFUSED;
	return ADDRESS_INSIDE;
}

/* ── The rebuild ────────────────────────────────────────────────── */

typedef enum
{
	FRAME_KEEP,	/* the element became @node */
	FRAME_UNWRAP,	/* its content goes where it is */
	FRAME_DROP,	/* nothing of it, or of its content */
	FRAME_SVG	/* inside an svg that may be the cover form */
} FrameKind;

typedef struct
{
	FrameKind     kind;
	AxisBookNode *node;	/* FRAME_KEEP */
	gchar        *default_ns;	/* declared on it, or NULL */
	GPtrArray    *prefixes;	/* declared on it: prefix, namespace, ...; or NULL */
	const gchar  *ns;	/* the default namespace in its scope */
	gboolean      outside_link;	/* an a whose address is shown after it */
	gchar        *shown;
	/* The converter's rules: an unknown element unwrapped, which gets a
	 * space at each end when it held text: where its content began (in
	 * the text node @space_index of @space_list at @space_offset, or as a
	 * node at @space_index), and the text seen before it. */
	gboolean      space;
	GPtrArray    *space_list;
	guint         space_index;
	gboolean      space_in_text;
	gsize         space_offset;
	guint64       space_text;
} Frame;

typedef struct
{
	const AxisBookChapterContext *ctx;
	AxisBookNode  *root;
	GArray        *frames;	/* Frame */
	GHashTable    *ids;	/* the book's id -> N */
	guint          n_ids;
	guint          n_links;
	GPtrArray     *here_links;	/* AxisBookNode (borrowed) of links to this chapter */
	/* The svg being read. */
	guint          svg_depth;
	guint          svg_images;
	gboolean       svg_other;
	gchar         *svg_href;
	/* The converter's rules (axis_book_chapter_rebuild_converted()). */
	gboolean       converted;
	guint64        text_seen;	/* bytes of text other than white space kept */
} Build;

static void
frame_clear(Frame *f)
{
	g_free(f->default_ns);
	if (f->prefixes != NULL)
		g_ptr_array_unref(f->prefixes);
	g_free(f->shown);
}

/* The namespace bound to @prefix (@length bytes) in scope, or NULL. */
static const gchar *
lookup_prefix(
	Build       *b,
	const gchar *prefix,
	gsize        length
){
	guint i;
	guint k;

	if (length == 3 && memcmp(prefix, "xml", 3) == 0)
		return NS_XML;
	for (i = b->frames->len; i > 0; i--) {
		Frame *f = &g_array_index(b->frames, Frame, i - 1);

		for (k = 0; f->prefixes != NULL && k + 1 < f->prefixes->len; k += 2) {
			const gchar *p = g_ptr_array_index(f->prefixes, k);

			if (strlen(p) == length && memcmp(p, prefix, length) == 0)
				return g_ptr_array_index(f->prefixes, k + 1);
		}
	}
	return NULL;
}

/* Where the content of the elements open goes. */
static GPtrArray *
current_list(Build *b)
{
	guint i;

	for (i = b->frames->len; i > 0; i--) {
		Frame *f = &g_array_index(b->frames, Frame, i - 1);

		if (f->kind == FRAME_KEEP) {
			if (f->node->children == NULL)
				f->node->children = children_new();
			return f->node->children;
		}
	}
	return b->root->children;
}

static gboolean
dropping(Build *b)
{
	return b->frames->len > 0 &&
		g_array_index(b->frames, Frame, b->frames->len - 1).kind == FRAME_DROP;
}

static gboolean
in_svg(Build *b)
{
	return b->frames->len > 0 && g_array_index(b->frames, Frame, b->frames->len - 1).kind == FRAME_SVG;
}

/* An id: bk-N for the first of its value, within the bound. */
static void
take_id(
	Build        *b,
	AxisBookNode *node,
	const gchar  *value
){
	if (b->converted) {
		/* The book's id, on its first element; the normaliser numbers the
		 * ones that are targets. */
		if (value[0] == '\0' || node->book_id != NULL || g_hash_table_contains(b->ids, value))
			return;
		g_hash_table_add(b->ids, g_strdup(value));
		node->book_id = g_strdup(value);
		return;
	}
	if (value[0] == '\0' || b->n_ids >= AXIS_BOOK_CHAPTER_MAX_IDS || g_hash_table_contains(b->ids, value))
		return;
	b->n_ids++;
	g_hash_table_insert(b->ids, g_strdup(value), GUINT_TO_POINTER(b->n_ids));
	node_add_attribute(node, "id", g_strdup_printf("bk-%u", b->n_ids));
}

/* An a's href: where it leads, or an address shown after it.  Returns the
 * address to show, or NULL. */
static gchar *
take_link(
	Build        *b,
	AxisBookNode *node,
	const gchar  *value
){
	gsize n = 0;
	const gchar *fragment = NULL;
	AddressKind kind = address_split(value, &n, &fragment);
	g_autofree gchar *name = NULL;
	gint spine;

	if (kind == ADDRESS_OUTSIDE_WEB)
		return address_shown(value);
	if (kind != ADDRESS_INSIDE || (!b->converted && b->n_links >= AXIS_BOOK_CHAPTER_MAX_LINKS))
		return NULL;
	if (!axis_book_epub_resolve(b->ctx->name, value, n, &name))
		return NULL;
	spine = b->ctx->spine_of != NULL ? b->ctx->spine_of(name, b->ctx->data) : -1;
	if (spine < 0)
		return NULL;
	b->n_links++;
	if (b->converted) {
		/* Every link names the spine's item, its own included, and the
		 * book's fragment: the normaliser resolves both. */
		node->link = AXIS_BOOK_LINK_ITEM;
		node->link_item = (guint)spine;
		if (fragment != NULL && fragment[0] != '\0')
			node->link_fragment = percent_decode_or_keep(fragment);
		return NULL;
	}
	if ((guint)spine == b->ctx->spine && fragment != NULL && fragment[0] != '\0') {
		node->link = AXIS_BOOK_LINK_HERE;
		node->link_fragment = percent_decode_or_keep(fragment);
		g_ptr_array_add(b->here_links, node);
		return NULL;
	}
	node->link = AXIS_BOOK_LINK_ITEM;
	node->link_item = (guint)spine;
	if (fragment != NULL && fragment[0] != '\0' && strlen(fragment) <= AXIS_BOOK_CHAPTER_MAX_TO)
		node->link_fragment = percent_decode_or_keep(fragment);
	return NULL;
}

/* The manifest's item of an image's address, or -1. */
static gint
image_item(
	Build       *b,
	const gchar *value
){
	gsize n = 0;
	const gchar *fragment = NULL;
	g_autofree gchar *name = NULL;

	if (address_split(value, &n, &fragment) != ADDRESS_INSIDE || n == 0)
		return -1;
	if (!axis_book_epub_resolve(b->ctx->name, value, n, &name))
		return -1;
	return b->ctx->image_of != NULL ? b->ctx->image_of(name, b->ctx->data) : -1;
}

/* The attributes of a kept element, from the allow-list.  For an img,
 * whether it is shown (its src made an address of Axis's). */
static void
take_attributes(
	Build         *b,
	AxisXmlReader *reader,
	AxisBookNode  *node,
	gchar        **shown
){
	const gchar *lang = NULL;
	const gchar *xml_lang = NULL;
	const gchar *dir = NULL;
	const gchar *id = NULL;
	guint n = axis_xml_reader_n_attributes(reader);
	guint i;

	*shown = NULL;
	for (i = 0; i < n; i++) {
		const gchar *name = axis_xml_reader_attribute_name(reader, i);
		const gchar *value = axis_xml_reader_attribute_value(reader, i);
		const gchar *colon = strchr(name, ':');

		if (colon != NULL) {
			if (strcmp(colon + 1, "lang") == 0 && g_strcmp0(lookup_prefix(b, name, (gsize)(colon - name)), NS_XML) == 0)
				xml_lang = value;
			continue;
		}
		if (strcmp(name, "lang") == 0)
			lang = value;
		else if (strcmp(name, "dir") == 0)
			dir = value;
		else if (strcmp(name, "id") == 0)
			id = value;
	}
	if (xml_lang != NULL && language_tag(xml_lang))
		node_add_attribute(node, "lang", g_strdup(xml_lang));
	else if (lang != NULL && language_tag(lang))
		node_add_attribute(node, "lang", g_strdup(lang));
	if (dir != NULL && (g_ascii_strcasecmp(dir, "ltr") == 0 || g_ascii_strcasecmp(dir, "rtl") == 0 ||
	        (node->tag != AXIS_BOOK_TAG_BDO && g_ascii_strcasecmp(dir, "auto") == 0)))
		node_add_attribute(node, "dir", g_ascii_strdown(dir, -1));
	if (id != NULL)
		take_id(b, node, id);

	for (i = 0; i < n; i++) {
		const gchar *name = axis_xml_reader_attribute_name(reader, i);
		const gchar *value = axis_xml_reader_attribute_value(reader, i);
		gint64 number = 0;

		switch (node->tag) {
		case AXIS_BOOK_TAG_A:
			if (strcmp(name, "href") == 0 && *shown == NULL && node->link == AXIS_BOOK_LINK_NONE)
				*shown = take_link(b, node, value);
			break;
		case AXIS_BOOK_TAG_IMG:
			if (strcmp(name, "alt") == 0)
				node_add_attribute(node, "alt", cut_chars(value, AXIS_BOOK_CHAPTER_MAX_ALT));
			else if ((strcmp(name, "width") == 0 || strcmp(name, "height") == 0) &&
			         whole_number(value, 1, AXIS_BOOK_IMAGE_MAX_SIDE, &number))
				node_add_attribute(node, strcmp(name, "width") == 0 ? "width" : "height",
					g_strdup_printf("%" G_GINT64_FORMAT, number));
			break;
		case AXIS_BOOK_TAG_TD:
		case AXIS_BOOK_TAG_TH:
			if ((strcmp(name, "colspan") == 0 || strcmp(name, "rowspan") == 0) && whole_number(value, 1, 100,
			    &number))
				node_add_attribute(node, strcmp(name, "colspan") == 0 ? "colspan" : "rowspan",
					g_strdup_printf("%" G_GINT64_FORMAT, number));
			else if (node->tag == AXIS_BOOK_TAG_TH && strcmp(name, "scope") == 0 && (strcmp(value, "row") == 0 ||
			         strcmp(value, "col") == 0 || strcmp(value, "rowgroup") == 0 || strcmp(value, "colgroup") == 0))
				node_add_attribute(node, "scope", g_strdup(value));
			break;
		case AXIS_BOOK_TAG_OL:
			if (strcmp(name, "start") == 0 && whole_number(value, -AXIS_BOOK_CHAPTER_MAX_NUMBER,
			    AXIS_BOOK_CHAPTER_MAX_NUMBER, &number))
				node_add_attribute(node, "start", g_strdup_printf("%" G_GINT64_FORMAT, number));
			else if (strcmp(name, "reversed") == 0)
				node_add_attribute(node, "reversed", g_strdup(""));
			else if (strcmp(name, "type") == 0 && (strcmp(value, "1") == 0 || strcmp(value, "a") == 0 ||
			         strcmp(value, "A") == 0 || strcmp(value, "i") == 0 || strcmp(value, "I") == 0))
				node_add_attribute(node, "type", g_strdup(value));
			break;
		case AXIS_BOOK_TAG_LI:
			if (strcmp(name, "value") == 0 && whole_number(value, -AXIS_BOOK_CHAPTER_MAX_NUMBER,
			    AXIS_BOOK_CHAPTER_MAX_NUMBER, &number))
				node_add_attribute(node, "value", g_strdup_printf("%" G_GINT64_FORMAT, number));
			break;
		case AXIS_BOOK_TAG_ABBR:
			if (strcmp(name, "title") == 0)
				node_add_attribute(node, "title", cut_chars(value, AXIS_BOOK_CHAPTER_MAX_TITLE));
			break;
		default:
			break;
		}
	}
}

/* The namespace declarations of the element just started, into @frame. */
static void
take_namespaces(
	Build         *b,
	AxisXmlReader *reader,
	Frame         *frame
){
	guint n = axis_xml_reader_n_attributes(reader);
	guint i;

	for (i = 0; i < n; i++) {
		const gchar *name = axis_xml_reader_attribute_name(reader, i);
		const gchar *value = axis_xml_reader_attribute_value(reader, i);

		if (strcmp(name, "xmlns") == 0) {
			g_free(frame->default_ns);
			frame->default_ns = g_strdup(value);
		} else if (g_str_has_prefix(name, "xmlns:") && name[6] != '\0') {
			if (frame->prefixes == NULL)
				frame->prefixes = g_ptr_array_new_with_free_func(g_free);
			g_ptr_array_add(frame->prefixes, g_strdup(name + 6));
			g_ptr_array_add(frame->prefixes, g_strdup(value));
		}
	}
	frame->ns = frame->default_ns != NULL ? frame->default_ns :
		b->frames->len > 0 ? g_array_index(b->frames, Frame, b->frames->len - 1).ns : NULL;
}

static void
push(
	Build *b,
	Frame *frame
){
	g_array_append_val(b->frames, *frame);
}

/* An svg read to its end: the cover form gives an img; anything else a
 * note. */
static void
svg_done(Build *b)
{
	GPtrArray *list = current_list(b);
	gint item = -1;

	if (!b->svg_other && b->svg_images == 1 && b->svg_href != NULL)
		item = image_item(b, b->svg_href);
	if (item >= 0) {
		AxisBookNode *img = node_new(AXIS_BOOK_TAG_IMG);

		img->image_item = (guint)item;
		node_add_attribute(img, "alt", cut_chars(b->ctx->title != NULL ? b->ctx->title : "",
			AXIS_BOOK_CHAPTER_MAX_ALT));
		g_ptr_array_add(list, img);
	} else {
		g_ptr_array_add(list, note_new(NOTE_DRAWING));
	}
	g_clear_pointer(&b->svg_href, g_free);
	b->svg_depth = 0;
}

/* The converter's rules: the id of an element that is unwrapped or
 * dropped, kept on an empty a where the element began. */
static void
converted_target(
	Build         *b,
	AxisXmlReader *reader
){
	const gchar *id = NULL;
	guint i;
	AxisBookNode *a;

	if (!b->converted)
		return;
	for (i = 0; i < axis_xml_reader_n_attributes(reader); i++) {
		if (strcmp(axis_xml_reader_attribute_name(reader, i), "id") == 0)
			id = axis_xml_reader_attribute_value(reader, i);
	}
	if (id == NULL || id[0] == '\0' || g_hash_table_contains(b->ids, id))
		return;
	a = node_new(AXIS_BOOK_TAG_A);
	take_id(b, a, id);
	g_ptr_array_add(current_list(b), a);
}

/* The elements the rebuild unwraps by name: inline, so no space is added
 * around them. */
static gboolean
named_unwrap(const gchar *local)
{
	static const gchar *const names[] = { "span", "font", "big", "tt", "time", "data", "label", "legend",
		"fieldset", "form", "dialog", "html", "body", "bdo", NULL };
	guint i;

	for (i = 0; names[i] != NULL; i++) {
		if (strcmp(local, names[i]) == 0)
			return TRUE;
	}
	return FALSE;
}

/* The converter's rules: @top, an element the rebuild does not name, is
 * unwrapped; where its content begins is noted, for a space at each end
 * when it holds text (on_end()). */
static void
unwrap_space(
	Build *b,
	Frame *top
){
	GPtrArray *list;
	AxisBookNode *last;

	top->kind = FRAME_UNWRAP;
	if (!b->converted)
		return;
	list = current_list(b);
	last = list->len > 0 ? g_ptr_array_index(list, list->len - 1) : NULL;
	top->space = TRUE;
	top->space_list = list;
	top->space_text = b->text_seen;
	if (last != NULL && last->tag == AXIS_BOOK_TAG_TEXT) {
		top->space_in_text = TRUE;
		top->space_index = list->len - 1;
		top->space_offset = strlen(last->text);
	} else {
		top->space_index = list->len;
	}
}

static void
on_start(
	Build         *b,
	AxisXmlReader *reader
){
	const gchar *name = axis_xml_reader_name(reader);
	const gchar *colon = strchr(name, ':');
	const gchar *local = colon != NULL ? colon + 1 : name;
	gboolean parent_dropping = dropping(b);
	gboolean parent_svg = in_svg(b);
	const gchar *ns;
	Frame frame;
	Frame *top;
	AxisBookTag tag;
	const gchar *note = NULL;
	Become become;

	memset(&frame, 0, sizeof(frame));
	frame.kind = FRAME_DROP;
	if (parent_dropping) {
		push(b, &frame);
		return;
	}
	/* Pushed first, so that its own declarations are in scope for its name
	 * and its attributes; FRAME_UNWRAP until it is known. */
	take_namespaces(b, reader, &frame);
	frame.kind = FRAME_UNWRAP;
	push(b, &frame);
	top = &g_array_index(b->frames, Frame, b->frames->len - 1);
	ns = colon != NULL ? lookup_prefix(b, name, (gsize)(colon - name)) : top->ns;

	if (parent_svg) {
		/* Inside the svg: its one image, and title, desc and metadata. */
		top->kind = FRAME_DROP;
		if (axis_xml_reader_depth(reader) == b->svg_depth + 1 && g_strcmp0(ns, NS_SVG) == 0 &&
		    strcmp(local, "image") == 0) {
			guint i;

			top->kind = FRAME_SVG;
			b->svg_images++;
			for (i = 0; i < axis_xml_reader_n_attributes(reader); i++) {
				const gchar *a = axis_xml_reader_attribute_name(reader, i);
				const gchar *ac = strchr(a, ':');

				if ((ac == NULL && strcmp(a, "href") == 0) || (ac != NULL && strcmp(ac + 1, "href") == 0 &&
				        g_strcmp0(lookup_prefix(b, a, (gsize)(ac - a)), NS_XLINK) == 0)) {
					g_free(b->svg_href);
					b->svg_href = g_strdup(axis_xml_reader_attribute_value(reader, i));
				}
			}
		} else if (!(axis_xml_reader_depth(reader) == b->svg_depth + 1 && g_strcmp0(ns, NS_SVG) == 0 &&
		             (strcmp(local, "title") == 0 || strcmp(local, "desc") == 0 || strcmp(local, "metadata") == 0))) {
			b->svg_other = TRUE;
		}
		return;
	}
	if (b->converted) {
		/* The converter's rules: no namespace means XHTML; a page break is
		 * a mark of the split; an undeclared prefix or a namespace of no
		 * use is unwrapped, svg: and math: given their placeholders. */
		if (colon == NULL && ns == NULL)
			ns = NS_XHTML;
		if (strcmp(name, "mbp:pagebreak") == 0) {
			AxisBookNode *mark = note_new("");

			converted_target(b, reader);
			mark->pagebreak = TRUE;
			g_ptr_array_add(current_list(b), mark);
			top->kind = FRAME_UNWRAP;
			return;
		}
		if (colon != NULL && ns == NULL) {
			gsize prefix = (gsize)(colon - name);

			converted_target(b, reader);
			if ((prefix == 3 && memcmp(name, "svg", 3) == 0) || (prefix == 4 && memcmp(name, "math", 4) == 0)) {
				top->kind = FRAME_DROP;
				g_ptr_array_add(current_list(b), note_new(prefix == 3 ? NOTE_DRAWING : NOTE_FORMULA));
				return;
			}
			unwrap_space(b, top);
			return;
		}
		if (ns != NULL && strcmp(ns, NS_XHTML) != 0 && strcmp(ns, NS_SVG) != 0 && strcmp(ns, NS_MATHML) != 0 &&
		    strcmp(ns, NS_OPS) != 0) {
			converted_target(b, reader);
			unwrap_space(b, top);
			return;
		}
	}
	if (g_strcmp0(ns, NS_SVG) == 0 && strcmp(local, "svg") == 0) {
		converted_target(b, reader);
		top->kind = FRAME_SVG;
		b->svg_depth = axis_xml_reader_depth(reader);
		b->svg_images = 0;
		b->svg_other = FALSE;
		g_clear_pointer(&b->svg_href, g_free);
		return;
	}
	if (g_strcmp0(ns, NS_MATHML) == 0 && strcmp(local, "math") == 0) {
		converted_target(b, reader);
		top->kind = FRAME_DROP;
		g_ptr_array_add(current_list(b), note_new(NOTE_FORMULA));
		return;
	}
	if (g_strcmp0(ns, NS_OPS) == 0) {
		/* epub:switch: its epub:default kept, every epub:case dropped. */
		converted_target(b, reader);
		top->kind = strcmp(local, "switch") == 0 || strcmp(local, "default") == 0 ? FRAME_UNWRAP : FRAME_DROP;
		return;
	}
	if (g_strcmp0(ns, NS_XHTML) != 0) {
		converted_target(b, reader);
		top->kind = FRAME_DROP;
		return;
	}

	become = xhtml_element(local, &tag, &note);
	if (become == BECOME_KEEP && tag == AXIS_BOOK_TAG_BDO) {
		const gchar *dir = axis_xml_reader_attribute(reader, "dir");

		if (dir == NULL || (g_ascii_strcasecmp(dir, "ltr") != 0 && g_ascii_strcasecmp(dir, "rtl") != 0))
			become = BECOME_UNWRAP;
	}
	switch (become) {
	case BECOME_DROP:
		converted_target(b, reader);
		top->kind = FRAME_DROP;
		break;
	case BECOME_NOTE:
		converted_target(b, reader);
		top->kind = FRAME_DROP;
		g_ptr_array_add(current_list(b), note_new(note));
		break;
	case BECOME_UNWRAP:
		converted_target(b, reader);
		if (named_unwrap(local))
			top->kind = FRAME_UNWRAP;
		else
			unwrap_space(b, top);
		break;
	case BECOME_KEEP: {
		AxisBookNode *node = node_new(tag);
		GPtrArray *list = current_list(b);
		gchar *shown = NULL;

		take_attributes(b, reader, node, &shown);
		if (tag == AXIS_BOOK_TAG_IMG) {
			const gchar *src = axis_xml_reader_attribute(reader, "src");
			gint item = src != NULL ? image_item(b, src) : -1;

			if (item < 0) {
				const gchar *alt = axis_book_node_attribute(node, "alt");

				if (b->converted) {
					/* The converter's rules: its id on an empty a, its
					 * alt as a note (text that the raw side does not
					 * have would otherwise be added). */
					if (node->book_id != NULL) {
						AxisBookNode *a = node_new(AXIS_BOOK_TAG_A);

						a->book_id = g_steal_pointer(&node->book_id);
						g_ptr_array_add(list, a);
					}
					g_ptr_array_add(list, note_new(alt != NULL && alt[0] != '\0' ? alt : NOTE_PICTURE));
				} else if (alt != NULL && alt[0] != '\0') {
					append_text(list, alt, strlen(alt));
				} else {
					g_ptr_array_add(list, note_new(NOTE_PICTURE));
				}
				node_free(node);
				g_free(shown);
				top->kind = FRAME_DROP;
				break;
			}
			node->image_item = (guint)item;
		}
		g_ptr_array_add(list, node);
		top->kind = FRAME_KEEP;
		top->node = node;
		top->shown = shown;
		top->outside_link = shown != NULL;
		break;
	}
	}
}

static void
on_end(Build *b)
{
	Frame frame = g_array_index(b->frames, Frame, b->frames->len - 1);

	g_array_set_size(b->frames, b->frames->len - 1);
	if (frame.space && b->text_seen > frame.space_text) {
		/* The converter's rules: an unknown element unwrapped that held
		 * text, with a space before its content and after it, so that two
		 * words it separated do not run together. */
		GPtrArray *list = frame.space_list;

		if (frame.space_in_text) {
			AxisBookNode *text = g_ptr_array_index(list, frame.space_index);
			gsize n = strlen(text->text);
			gchar *spaced = g_malloc(n + 2);

			memcpy(spaced, text->text, frame.space_offset);
			spaced[frame.space_offset] = ' ';
			memcpy(spaced + frame.space_offset + 1, text->text + frame.space_offset, n - frame.space_offset + 1);
			g_free(text->text);
			text->text = spaced;
		} else {
			AxisBookNode *space = node_new(AXIS_BOOK_TAG_TEXT);

			space->text = g_strdup(" ");
			g_ptr_array_insert(list, (gint)frame.space_index, space);
		}
		append_text(list, " ", 1);
	}
	if (frame.kind == FRAME_SVG && b->svg_depth > 0 && !in_svg(b))
		svg_done(b);
	if (frame.kind == FRAME_KEEP && frame.outside_link && frame.shown != NULL && frame.shown[0] != '\0') {
		g_autofree gchar *text = g_strdup_printf("[%s]", frame.shown);
		AxisBookNode *address = note_new(text);

		/* In an element of its own that isolates it from the text around
		 * it, so that no control in that text reads it backward. */
		address->address = TRUE;
		append_text(current_list(b), " ", 1);
		g_ptr_array_add(current_list(b), address);
	}
	frame_clear(&frame);
}

static void
on_text(
	Build         *b,
	AxisXmlReader *reader
){
	gsize n = 0;
	const gchar *text = axis_xml_reader_text(reader, &n);

	if (dropping(b))
		return;
	if (in_svg(b)) {
		gsize i;

		for (i = 0; i < n; i++) {
			if (text[i] != ' ' && text[i] != '\t' && text[i] != '\n' && text[i] != '\r')
				b->svg_other = TRUE;
		}
		return;
	}
	if (b->converted) {
		gsize i;

		for (i = 0; i < n; i++) {
			if (text[i] != ' ' && text[i] != '\t' && text[i] != '\n' && text[i] != '\r')
				b->text_seen++;
		}
	}
	append_text(current_list(b), text, n);
}

/* ── The content model ──────────────────────────────────────────── */

typedef enum
{
	IN_TABLE,
	IN_SECTION,
	IN_ROW
} TablePlace;

static void place(AxisBookNode *node, AxisBookTag parent, guint depth, gboolean in_a, GPtrArray *out, gboolean conv);

/* @node's children placed as children of @node at @depth + 1. */
static void
place_children(
	AxisBookNode *node,
	guint         depth,
	gboolean      in_a,
	gboolean      conv
){
	GPtrArray *old = node->children;
	guint i;

	if (old == NULL)
		return;
	node->children = children_new();
	for (i = 0; i < old->len; i++) {
		AxisBookNode *child = g_ptr_array_index(old, i);

		g_ptr_array_index(old, i) = NULL;
		place(child, node->tag, depth + 1, in_a || node->tag == AXIS_BOOK_TAG_A, node->children, conv);
	}
	g_ptr_array_unref(old);
}

/* Moves a node to the list of what goes after a table. */
static void
after_table(
	GPtrArray    *after,
	AxisBookNode *node
){
	if (node->tag == AXIS_BOOK_TAG_TEXT) {
		AxisBookNode *last = after->len > 0 ? g_ptr_array_index(after, after->len - 1) : NULL;

		if (all_space(node->text)) {
			node_free(node);
			return;
		}
		/* Text in a p. */
		if (last == NULL || last->tag != AXIS_BOOK_TAG_P || last->text_bytes != 1) {
			last = node_new(AXIS_BOOK_TAG_P);
			last->children = children_new();
			last->text_bytes = 1;	/* marks a p of Axis's, for text to join */
			g_ptr_array_add(after, last);
		}
		append_text(last->children, node->text, strlen(node->text));
		node_free(node);
		return;
	}
	g_ptr_array_add(after, node);
}

static AxisBookNode *
made(AxisBookTag tag)
{
	AxisBookNode *node = node_new(tag);

	node->children = children_new();
	return node;
}

static void place_table_part(GPtrArray *children, TablePlace where, AxisBookNode *table, AxisBookNode **section,
	AxisBookNode **row, guint depth, gboolean in_a, GPtrArray *after, gboolean conv);

/* A cell at @depth, its content placed as a flow. */
static AxisBookNode *
place_cell(
	AxisBookNode *cell,
	guint         depth,
	gboolean      in_a,
	gboolean      conv
){
	place_children(cell, depth, in_a, conv);
	return cell;
}

/* The children of a table part, placed where @where says.  @section and
 * @row are the parts that Axis made for loose rows and cells, or NULL. */
static void
place_table_part(
	GPtrArray     *children,
	TablePlace     where,
	AxisBookNode  *table,
	AxisBookNode **section,
	AxisBookNode **row,
	guint          depth,	/* the table's depth */
	gboolean       in_a,
	GPtrArray     *after,
	gboolean       conv
){
	AxisBookNode *loose = NULL;	/* the converter's cell of loose content */
	guint i;

	for (i = 0; children != NULL && i < children->len; i++) {
		AxisBookNode *c = g_ptr_array_index(children, i);

		g_ptr_array_index(children, i) = NULL;
		if (conv && !is_table_part(c->tag) && c->tag != AXIS_BOOK_TAG_CAPTION) {
			/* The converter's rules: content outside the cells stays where
			 * it stands, in a cell of Axis's, so that no text moves. */
			if (c->tag == AXIS_BOOK_TAG_TEXT && all_space(c->text)) {
				node_free(c);
				continue;
			}
			if (loose == NULL) {
				loose = made(AXIS_BOOK_TAG_TD);
				if (where != IN_ROW) {
					if (*section == NULL) {
						*section = made(AXIS_BOOK_TAG_TBODY);
						g_ptr_array_add(table->children, *section);
					}
					if (*row == NULL) {
						*row = made(AXIS_BOOK_TAG_TR);
						g_ptr_array_add((*section)->children, *row);
					}
				}
				g_ptr_array_add((*row)->children, loose);
			}
			g_ptr_array_add(loose->children, c);
			continue;
		}
		if (loose != NULL) {
			place_cell(loose, depth + 3, in_a, conv);
			loose = NULL;
		}
		switch (c->tag) {
		case AXIS_BOOK_TAG_CAPTION:
			if (where == IN_TABLE && table->children->len == 0) {
				g_ptr_array_add(table->children, place_cell(c, depth + 1, in_a, conv));
			} else {
				place_table_part(c->children, where, table, section, row, depth, in_a, after, conv);
				node_free(c);
			}
			break;
		case AXIS_BOOK_TAG_THEAD:
		case AXIS_BOOK_TAG_TBODY:
		case AXIS_BOOK_TAG_TFOOT:
			if (where == IN_TABLE) {
				AxisBookNode *own = NULL;
				AxisBookNode *own_row = NULL;
				GPtrArray *grand = c->children;

				c->children = children_new();
				own = c;
				g_ptr_array_add(table->children, c);
				*section = NULL;
				*row = NULL;
				place_table_part(grand, IN_SECTION, table, &own, &own_row, depth, in_a, after, conv);
				if (grand != NULL)
					g_ptr_array_unref(grand);
			} else {
				place_table_part(c->children, where, table, section, row, depth, in_a, after, conv);
				node_free(c);
			}
			break;
		case AXIS_BOOK_TAG_TR:
			if (where == IN_ROW) {
				place_table_part(c->children, where, table, section, row, depth, in_a, after, conv);
				node_free(c);
				break;
			}
			if (*section == NULL) {
				*section = made(AXIS_BOOK_TAG_TBODY);
				g_ptr_array_add(table->children, *section);
			}
			{
				GPtrArray *grand = c->children;
				AxisBookNode *own_row = c;

				c->children = children_new();
				g_ptr_array_add((*section)->children, c);
				*row = NULL;
				place_table_part(grand, IN_ROW, table, section, &own_row, depth, in_a, after, conv);
				if (grand != NULL)
					g_ptr_array_unref(grand);
			}
			break;
		case AXIS_BOOK_TAG_TD:
		case AXIS_BOOK_TAG_TH:
			if (where != IN_ROW) {
				if (*section == NULL) {
					*section = made(AXIS_BOOK_TAG_TBODY);
					g_ptr_array_add(table->children, *section);
				}
				if (*row == NULL) {
					*row = made(AXIS_BOOK_TAG_TR);
					g_ptr_array_add((*section)->children, *row);
				}
			}
			g_ptr_array_add((*row)->children, place_cell(c, depth + 3, in_a, conv));
			break;
		default:
			after_table(after, c);
			break;
		}
	}
	if (loose != NULL)
		place_cell(loose, depth + 3, in_a, conv);
	if (children != NULL && children != table->children)
		g_ptr_array_set_size(children, 0);
}

static void
place(
	AxisBookNode *node,
	AxisBookTag   parent,
	guint         depth,
	gboolean      in_a,
	GPtrArray    *out,
	gboolean      conv
){
	gboolean unwrap = FALSE;
	guint i;

	if (node->tag == AXIS_BOOK_TAG_TEXT) {
		append_text(out, node->text, strlen(node->text));
		node_free(node);
		return;
	}
	if (node->tag == AXIS_BOOK_TAG_NOTE) {
		/* Too deep for its span: its text. */
		if (depth > AXIS_BOOK_CHAPTER_MAX_NESTING) {
			append_text(out, node->text, strlen(node->text));
			node_free(node);
			return;
		}
		g_ptr_array_add(out, node);
		return;
	}
	if (depth > AXIS_BOOK_CHAPTER_MAX_NESTING || is_table_part(node->tag))
		unwrap = TRUE;
	else if (node->tag == AXIS_BOOK_TAG_LI && parent != AXIS_BOOK_TAG_UL && parent != AXIS_BOOK_TAG_OL)
		node->tag = AXIS_BOOK_TAG_DIV;
	else if ((node->tag == AXIS_BOOK_TAG_DT || node->tag == AXIS_BOOK_TAG_DD) && parent != AXIS_BOOK_TAG_DL)
		node->tag = AXIS_BOOK_TAG_DIV;
	else if ((node->tag == AXIS_BOOK_TAG_RT || node->tag == AXIS_BOOK_TAG_RP) && parent != AXIS_BOOK_TAG_RUBY)
		unwrap = TRUE;
	else if (is_heading(node->tag) && is_heading(parent))
		unwrap = TRUE;
	else if (node->tag == AXIS_BOOK_TAG_A && in_a)
		unwrap = TRUE;
	else if (node->tag == AXIS_BOOK_TAG_TABLE && depth + 3 > AXIS_BOOK_CHAPTER_MAX_NESTING)
		unwrap = TRUE;

	if (unwrap) {
		GPtrArray *children = node->children;

		/* The converter's rules: its id stays where it began, on an empty
		 * a (which the normaliser gives to the a around it, if any). */
		if (conv && node->book_id != NULL) {
			AxisBookNode *a = node_new(AXIS_BOOK_TAG_A);

			a->book_id = g_steal_pointer(&node->book_id);
			g_ptr_array_add(out, a);
		}
		node->children = NULL;
		for (i = 0; children != NULL && i < children->len; i++) {
			AxisBookNode *child = g_ptr_array_index(children, i);

			g_ptr_array_index(children, i) = NULL;
			place(child, parent, depth, in_a, out, conv);
		}
		if (children != NULL)
			g_ptr_array_unref(children);
		node_free(node);
		return;
	}
	/* A void element holds nothing: what came inside it in the file goes after
	 * it, beside it, as a browser puts it (a heading inside a br of a heading
	 * would end that heading early).  Both writers then write the same. */
	if (axis_book_tag_is_void(node->tag)) {
		GPtrArray *children = node->children;

		node->children = NULL;
		g_ptr_array_add(out, node);
		for (i = 0; children != NULL && i < children->len; i++) {
			AxisBookNode *child = g_ptr_array_index(children, i);

			g_ptr_array_index(children, i) = NULL;
			place(child, parent, depth, in_a, out, conv);
		}
		if (children != NULL)
			g_ptr_array_unref(children);
		return;
	}
	if (node->tag == AXIS_BOOK_TAG_TABLE) {
		GPtrArray *children = node->children;
		g_autoptr(GPtrArray) after = g_ptr_array_new();
		AxisBookNode *section = NULL;
		AxisBookNode *row = NULL;

		node->children = children_new();
		place_table_part(children, IN_TABLE, node, &section, &row, depth, in_a, after, conv);
		if (children != NULL)
			g_ptr_array_unref(children);
		g_ptr_array_add(out, node);
		/* What a browser would move out of the table, after it. */
		for (i = 0; i < after->len; i++) {
			AxisBookNode *moved = g_ptr_array_index(after, i);

			if (moved->tag == AXIS_BOOK_TAG_P && moved->text_bytes == 1)
				moved->text_bytes = 0;
			place(moved, parent, depth, in_a, out, conv);
		}
		return;
	}
	place_children(node, depth, in_a, conv);
	/* HTML drops a line feed right after <pre>. */
	if (node->tag == AXIS_BOOK_TAG_PRE && node->children != NULL && node->children->len > 0) {
		AxisBookNode *first = g_ptr_array_index(node->children, 0);

		if (first->tag == AXIS_BOOK_TAG_TEXT && first->text[0] == '\n') {
			gchar *text = g_strconcat("\n", first->text, NULL);

			g_free(first->text);
			first->text = text;
		}
	}
	g_ptr_array_add(out, node);
}

/* A p with an element below it that closes a p becomes a div.  Returns
 * whether @node or something below it closes a p. */
static gboolean
fix_p(AxisBookNode *node)
{
	gboolean below = FALSE;
	guint i;

	for (i = 0; node->children != NULL && i < node->children->len; i++) {
		if (fix_p(g_ptr_array_index(node->children, i)))
			below = TRUE;
	}
	if (node->tag == AXIS_BOOK_TAG_P && below)
		node->tag = AXIS_BOOK_TAG_DIV;
	return below || closes_p(node->tag);
}

static void
count(AxisBookNode *node)
{
	guint i;

	node->nodes = 1;
	node->text_bytes = node->text != NULL ? strlen(node->text) : 0;
	for (i = 0; node->children != NULL && i < node->children->len; i++) {
		AxisBookNode *child = g_ptr_array_index(node->children, i);

		count(child);
		node->nodes += child->nodes;
		node->text_bytes += child->text_bytes;
	}
}

/* ── Pages ──────────────────────────────────────────────────────── */

struct _AxisBookChapter
{
	AxisBookNode *root;	/* a div standing for body */
	GHashTable   *ids;	/* the book's id -> N */
	guint         n_ids;
	guint        *id_page;	/* N -> page, [0, n_ids] */
	GPtrArray    *pages;	/* AxisBookPageBlocks */
	GPtrArray    *wrappers;	/* GPtrArray of AxisBookNode (borrowed), kept for the blocks */
	guint         spine;
	gboolean      cut;
};

static void
page_free(AxisBookPageBlocks *page)
{
	g_ptr_array_unref(page->blocks);
	g_free(page);
}

void
axis_book_chapter_free(AxisBookChapter *self)
{
	if (self == NULL)
		return;
	node_free(self->root);
	g_hash_table_unref(self->ids);
	g_free(self->id_page);
	g_ptr_array_unref(self->pages);
	g_ptr_array_unref(self->wrappers);
	g_free(self);
}

/* Keeps a prefix of @node within the budgets, freeing the rest. */
static void
truncate_node(
	AxisBookNode *node,
	guint64      *text,
	guint        *nodes
){
	guint i;

	if (*nodes > 0)
		(*nodes)--;
	if (node->tag == AXIS_BOOK_TAG_TEXT || node->tag == AXIS_BOOK_TAG_NOTE) {
		gsize n = strlen(node->text);

		if (n > *text) {
			const gchar *end = node->text + *text;

			/* At a character's edge. */
			while (end > node->text && (((guchar)*end) & 0xc0) == 0x80)
				end--;
			node->text[end - node->text] = '\0';
			n = (gsize)(end - node->text);
		}
		*text -= MIN(*text, n);
		return;
	}
	for (i = 0; node->children != NULL && i < node->children->len; i++) {
		AxisBookNode *child = g_ptr_array_index(node->children, i);

		if (*nodes == 0 || *text == 0) {
			g_ptr_array_set_size(node->children, i);
			break;
		}
		if (child->nodes <= *nodes && child->text_bytes <= *text) {
			*nodes -= child->nodes;
			*text -= child->text_bytes;
			continue;
		}
		truncate_node(child, text, nodes);
		g_ptr_array_set_size(node->children, i + 1);
		break;
	}
}

typedef struct
{
	GPtrArray *blocks;	/* AxisBookBlock */
	GPtrArray *wrapper_lists;	/* GPtrArray (owned) */
} Flat;

static void
block_free(AxisBookBlock *block)
{
	g_free(block);
}

/* The blocks of @container's children, a div too large for a page opened. */
static void
flatten(
	Flat         *flat,
	AxisBookNode *container,
	GPtrArray    *wrappers
){
	guint i;

	for (i = 0; container->children != NULL && i < container->children->len; i++) {
		AxisBookNode *child = g_ptr_array_index(container->children, i);
		AxisBookBlock *block;

		if (child->tag == AXIS_BOOK_TAG_DIV && child->children != NULL && child->children->len > 0 &&
		    (child->text_bytes > AXIS_BOOK_CHAPTER_PAGE_TEXT || child->nodes > AXIS_BOOK_CHAPTER_PAGE_NODES)) {
			GPtrArray *inner = g_ptr_array_new();
			guint k;

			for (k = 0; wrappers != NULL && k < wrappers->len; k++)
				g_ptr_array_add(inner, g_ptr_array_index(wrappers, k));
			g_ptr_array_add(inner, child);
			g_ptr_array_add(flat->wrapper_lists, inner);
			flatten(flat, child, inner);
			continue;
		}
		block = g_new0(AxisBookBlock, 1);
		block->node = child;
		block->wrappers = wrappers;
		if (child->text_bytes > AXIS_BOOK_CHAPTER_BLOCK_TEXT || child->nodes > AXIS_BOOK_CHAPTER_BLOCK_NODES) {
			guint64 text = AXIS_BOOK_CHAPTER_BLOCK_TEXT;
			guint nodes = AXIS_BOOK_CHAPTER_BLOCK_NODES;

			truncate_node(child, &text, &nodes);
			count(child);
			block->cut = TRUE;
		}
		g_ptr_array_add(flat->blocks, block);
	}
}

/* Whether @node holds no text but white space and no element. */
static gboolean
blank(const AxisBookNode *node)
{
	return node->tag == AXIS_BOOK_TAG_TEXT && all_space(node->text);
}

static void
note_ids(
	AxisBookChapter *self,
	AxisBookNode    *node,
	guint            page
){
	const gchar *id = axis_book_node_attribute(node, "id");
	guint i;

	if (id != NULL && g_str_has_prefix(id, "bk-")) {
		guint64 n = g_ascii_strtoull(id + 3, NULL, 10);

		if (n >= 1 && n <= self->n_ids && self->id_page[n] == 0)
			self->id_page[n] = page;
	}
	for (i = 0; node->children != NULL && i < node->children->len; i++)
		note_ids(self, g_ptr_array_index(node->children, i), page);
}

/* A smaller bound of pages, for tests (0: AXIS_BOOK_CHAPTER_MAX_PAGES):
 * within the other bounds, a chapter of more than 200 pages cannot be made
 * (each element gives at most a few nodes, and 100,000 elements at most
 * about 60 pages of 5,000 nodes; 8 MiB of text at most 128 pages of 64
 * KiB), so the bound is tested at a smaller number. */
static gint test_max_pages;

void
axis_book_chapter_set_test_max_pages(guint pages)
{
	g_atomic_int_set(&test_max_pages, (gint)pages);
}

static void
cut_pages(AxisBookChapter *self)
{
	Flat flat;
	GPtrArray *top = NULL;
	AxisBookNode *container = self->root;
	AxisBookPageBlocks *page = NULL;
	guint64 text = 0;
	guint nodes = 0;
	guint i;

	flat.blocks = g_ptr_array_new();
	flat.wrapper_lists = self->wrappers;
	/* While body holds one div only, with no text beside it, it is opened. */
	for (;;) {
		AxisBookNode *only = NULL;
		guint k;
		gboolean one = TRUE;

		for (k = 0; container->children != NULL && k < container->children->len; k++) {
			AxisBookNode *c = g_ptr_array_index(container->children, k);

			if (blank(c))
				continue;
			if (only != NULL || c->tag != AXIS_BOOK_TAG_DIV) {
				one = FALSE;
				break;
			}
			only = c;
		}
		if (!one || only == NULL || only->children == NULL)
			break;
		{
			GPtrArray *inner = g_ptr_array_new();

			for (k = 0; top != NULL && k < top->len; k++)
				g_ptr_array_add(inner, g_ptr_array_index(top, k));
			g_ptr_array_add(inner, only);
			g_ptr_array_add(self->wrappers, inner);
			top = inner;
			container = only;
		}
	}
	flatten(&flat, container, top);

	for (i = 0; i < flat.blocks->len; i++) {
		AxisBookBlock *block = g_ptr_array_index(flat.blocks, i);

		if (page != NULL && (text >= AXIS_BOOK_CHAPTER_PAGE_TEXT || nodes >= AXIS_BOOK_CHAPTER_PAGE_NODES)) {
			/* White space does not begin a page. */
			if (blank(block->node)) {
				g_ptr_array_add(page->blocks, block);
				g_ptr_array_index(flat.blocks, i) = NULL;
				continue;
			}
			if (self->pages->len >= (g_atomic_int_get(&test_max_pages) > 0 ? (guint)g_atomic_int_get(&test_max_pages) :
			    AXIS_BOOK_CHAPTER_MAX_PAGES)) {
				self->cut = TRUE;
				break;
			}
			page = NULL;
		}
		if (page == NULL) {
			page = g_new0(AxisBookPageBlocks, 1);
			page->blocks = g_ptr_array_new_with_free_func((GDestroyNotify)block_free);
			page->n = self->pages->len + 1;
			g_ptr_array_add(self->pages, page);
			text = 0;
			nodes = 0;
		}
		text += block->node->text_bytes;
		nodes += block->node->nodes;
		g_ptr_array_add(page->blocks, block);
		g_ptr_array_index(flat.blocks, i) = NULL;
	}
	/* The blocks past the last page. */
	for (i = 0; i < flat.blocks->len; i++)
		block_free(g_ptr_array_index(flat.blocks, i));
	g_ptr_array_unref(flat.blocks);
	if (self->pages->len == 0) {
		page = g_new0(AxisBookPageBlocks, 1);
		page->blocks = g_ptr_array_new_with_free_func((GDestroyNotify)block_free);
		page->n = 1;
		g_ptr_array_add(self->pages, page);
	}
	/* Each id's page. */
	for (i = 0; i < self->pages->len; i++) {
		AxisBookPageBlocks *p = g_ptr_array_index(self->pages, i);
		guint k;

		for (k = 0; k < p->blocks->len; k++) {
			AxisBookBlock *block = g_ptr_array_index(p->blocks, k);
			guint w;

			for (w = 0; block->wrappers != NULL && w < block->wrappers->len; w++) {
				AxisBookNode *wrapper = g_ptr_array_index(block->wrappers, w);
				const gchar *id = axis_book_node_attribute(wrapper, "id");

				if (id != NULL) {
					guint64 n = g_ascii_strtoull(id + 3, NULL, 10);

					if (n >= 1 && n <= self->n_ids && self->id_page[n] == 0)
						self->id_page[n] = p->n;
				}
			}
			note_ids(self, block->node, p->n);
		}
	}
}

/* ── Reading ────────────────────────────────────────────────────── */

AxisBookChapter *
axis_book_chapter_read(
	const gchar                  *xhtml,
	gsize                         length,
	const AxisBookChapterContext *ctx,
	const gchar                 **problem
){
	AxisXmlLimits limits;
	g_autoptr(AxisXmlReader) reader = NULL;
	AxisBookChapter *self;
	Build b;
	AxisXmlEvent event;
	GPtrArray *placed;
	GPtrArray *children;
	guint i;

	*problem = NULL;
	if (length > AXIS_BOOK_CHAPTER_MAX_BYTES) {
		*problem = "the chapter is larger than Axis shows";
		return NULL;
	}
	memset(&limits, 0, sizeof(limits));
	limits.max_bytes = MAX(length, 1);
	limits.max_depth = AXIS_BOOK_CHAPTER_MAX_DEPTH;
	limits.max_attributes = AXIS_XML_MAX_ATTRIBUTES;
	limits.max_elements = AXIS_BOOK_CHAPTER_MAX_ELEMENTS;
	limits.xhtml = TRUE;
	reader = axis_xml_reader_new(xhtml, length, &limits);

	memset(&b, 0, sizeof(b));
	b.ctx = ctx;
	b.root = node_new(AXIS_BOOK_TAG_DIV);
	b.root->children = children_new();
	b.frames = g_array_new(FALSE, TRUE, sizeof(Frame));
	b.ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	b.here_links = g_ptr_array_new();
	while ((event = axis_xml_reader_next(reader)) != AXIS_XML_DONE && event != AXIS_XML_ERROR) {
		if (event == AXIS_XML_START)
			on_start(&b, reader);
		else if (event == AXIS_XML_END)
			on_end(&b);
		else
			on_text(&b, reader);
	}
	for (i = 0; i < b.frames->len; i++)
		frame_clear(&g_array_index(b.frames, Frame, i));
	g_array_unref(b.frames);
	g_free(b.svg_href);
	if (event == AXIS_XML_ERROR) {
		*problem = axis_xml_reader_error(reader);
		node_free(b.root);
		g_hash_table_unref(b.ids);
		g_ptr_array_unref(b.here_links);
		return NULL;
	}
	/* Links to this chapter's ids, now that all are known. */
	for (i = 0; i < b.here_links->len; i++) {
		AxisBookNode *a = g_ptr_array_index(b.here_links, i);
		guint n = GPOINTER_TO_UINT(g_hash_table_lookup(b.ids, a->link_fragment));

		if (n == 0)
			a->link = AXIS_BOOK_LINK_NONE;
		else
			a->link_id = n;
	}
	g_ptr_array_unref(b.here_links);

	/* The content model, from the root down. */
	children = b.root->children;
	placed = children_new();
	for (i = 0; i < children->len; i++) {
		AxisBookNode *child = g_ptr_array_index(children, i);

		g_ptr_array_index(children, i) = NULL;
		place(child, AXIS_BOOK_TAG_DIV, 1, FALSE, placed, FALSE);
	}
	g_ptr_array_unref(children);
	b.root->children = placed;
	for (i = 0; i < placed->len; i++)
		fix_p(g_ptr_array_index(placed, i));
	count(b.root);

	self = g_new0(AxisBookChapter, 1);
	self->root = b.root;
	self->ids = b.ids;
	self->n_ids = b.n_ids;
	self->id_page = g_new0(guint, b.n_ids + 1);
	self->pages = g_ptr_array_new_with_free_func((GDestroyNotify)page_free);
	self->wrappers = g_ptr_array_new_with_free_func((GDestroyNotify)g_ptr_array_unref);
	self->spine = ctx->spine;
	cut_pages(self);
	return self;
}

AxisBookNode *
axis_book_chapter_rebuild_converted(
	AxisXmlReader                *reader,
	const AxisBookChapterContext *ctx,
	const gchar                 **problem
){
	Build b;
	AxisXmlEvent event;
	GPtrArray *placed;
	GPtrArray *children;
	guint i;

	*problem = NULL;
	memset(&b, 0, sizeof(b));
	b.ctx = ctx;
	b.converted = TRUE;
	b.root = node_new(AXIS_BOOK_TAG_DIV);
	b.root->children = children_new();
	b.frames = g_array_new(FALSE, TRUE, sizeof(Frame));
	b.ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	b.here_links = g_ptr_array_new();
	while ((event = axis_xml_reader_next(reader)) != AXIS_XML_DONE && event != AXIS_XML_ERROR) {
		if (event == AXIS_XML_START)
			on_start(&b, reader);
		else if (event == AXIS_XML_END)
			on_end(&b);
		else
			on_text(&b, reader);
	}
	for (i = 0; i < b.frames->len; i++)
		frame_clear(&g_array_index(b.frames, Frame, i));
	g_array_unref(b.frames);
	g_free(b.svg_href);
	g_hash_table_unref(b.ids);
	g_ptr_array_unref(b.here_links);
	if (event == AXIS_XML_ERROR) {
		*problem = axis_xml_reader_error(reader);
		node_free(b.root);
		return NULL;
	}
	children = b.root->children;
	placed = children_new();
	for (i = 0; i < children->len; i++) {
		AxisBookNode *child = g_ptr_array_index(children, i);

		g_ptr_array_index(children, i) = NULL;
		place(child, AXIS_BOOK_TAG_DIV, 1, FALSE, placed, TRUE);
	}
	g_ptr_array_unref(children);
	b.root->children = placed;
	for (i = 0; i < placed->len; i++)
		fix_p(g_ptr_array_index(placed, i));
	count(b.root);
	return b.root;
}

guint
axis_book_chapter_get_n_pages(AxisBookChapter *self)
{
	return self->pages->len;
}

gboolean
axis_book_chapter_get_cut(AxisBookChapter *self)
{
	return self->cut;
}

guint
axis_book_chapter_page_of_id(
	AxisBookChapter *self,
	guint            id
){
	return id >= 1 && id <= self->n_ids ? self->id_page[id] : 0;
}

guint
axis_book_chapter_id_of(
	AxisBookChapter *self,
	const gchar     *book_id
){
	return book_id != NULL ? GPOINTER_TO_UINT(g_hash_table_lookup(self->ids, book_id)) : 0;
}

AxisBookNode *
axis_book_chapter_get_root(AxisBookChapter *self)
{
	return self->root;
}

const AxisBookPageBlocks *
axis_book_chapter_get_page(
	AxisBookChapter *self,
	guint            page
){
	if (page < 1 || page > self->pages->len)
		return NULL;
	return g_ptr_array_index(self->pages, page - 1);
}

/* ── Addresses of a page ────────────────────────────────────────── */

gchar *
axis_book_chapter_link_href(
	AxisBookChapter           *self,
	const AxisBookNode        *node,
	const AxisBookPageContext *ctx
){
	guint page;

	/* A page of an EPUB copy names the copy (?copy=), so that a copy made
	 * again never answers it with its own parts. */
	g_autofree gchar *copy = ctx->copy_id > 0 ? g_strdup_printf("copy=%" G_GINT64_FORMAT, ctx->copy_id) : NULL;

	switch (node->link) {
	case AXIS_BOOK_LINK_ITEM:
		if (node->link_fragment != NULL) {
			g_autofree gchar *to = axis_book_percent_encode(node->link_fragment);

			return g_strdup_printf("/books/%" G_GINT64_FORMAT "/read/%u?%s%sto=%s", ctx->book_id, node->link_item + 1,
				copy != NULL ? copy : "", copy != NULL ? "&" : "", to);
		}
		return g_strdup_printf("/books/%" G_GINT64_FORMAT "/read/%u%s%s", ctx->book_id, node->link_item + 1,
			copy != NULL ? "?" : "", copy != NULL ? copy : "");
	case AXIS_BOOK_LINK_HERE:
		page = axis_book_chapter_page_of_id(self, node->link_id);
		if (page == 0)
			return NULL;
		if (page == ctx->page)
			return g_strdup_printf("#bk-%u", node->link_id);
		return g_strdup_printf("/books/%" G_GINT64_FORMAT "/read/%u/%u%s%s#bk-%u", ctx->book_id, ctx->spine + 1, page,
			copy != NULL ? "?" : "", copy != NULL ? copy : "", node->link_id);
	default:
		return NULL;
	}
}

gchar *
axis_book_chapter_image_src(
	const AxisBookNode        *node,
	const AxisBookPageContext *ctx
){
	/* An EPUB copy's image: its file segment is c<conversion id>. */
	if (ctx->copy_id > 0)
		return g_strdup_printf("/books/%" G_GINT64_FORMAT "/read/image/c%" G_GINT64_FORMAT "/%u", ctx->book_id,
			ctx->copy_id, node->image_item + 1);
	return g_strdup_printf("/books/%" G_GINT64_FORMAT "/read/image/%" G_GINT64_FORMAT "/%u", ctx->book_id,
		ctx->file_id, node->image_item + 1);
}

const gchar *
axis_book_chapter_image_alt(const AxisBookNode *node)
{
	const gchar *alt = axis_book_node_attribute(node, "alt");

	return alt != NULL && alt[0] != '\0' ? alt : NULL;
}

static void
budget_walk(
	AxisBookNode              *node,
	const AxisBookPageContext *ctx,
	guint                     *n,
	guint64                   *pixels,
	GHashTable                *as_alt
){
	guint i;

	if (node->tag == AXIS_BOOK_TAG_IMG) {
		guint64 p;

		/* Nothing is read of an image that is past a limit: the count and
		 * the spent pixel budget are checked before its header is read, so
		 * a page reads at most AXIS_BOOK_CHAPTER_PAGE_IMAGES headers. */
		if (++(*n) > AXIS_BOOK_CHAPTER_PAGE_IMAGES || *pixels >= AXIS_BOOK_CHAPTER_PAGE_PIXELS) {
			g_hash_table_add(as_alt, node);
			return;
		}
		p = ctx->image_pixels != NULL ? ctx->image_pixels(node->image_item, ctx->data) : 1;
		if (p == 0 || *pixels + p > AXIS_BOOK_CHAPTER_PAGE_PIXELS)
			g_hash_table_add(as_alt, node);
		else
			*pixels += p;
		return;
	}
	for (i = 0; node->children != NULL && i < node->children->len; i++)
		budget_walk(g_ptr_array_index(node->children, i), ctx, n, pixels, as_alt);
}

GHashTable *
axis_book_chapter_page_images_as_alt(
	AxisBookChapter           *self,
	const AxisBookPageContext *ctx
){
	const AxisBookPageBlocks *page = axis_book_chapter_get_page(self, ctx->page);
	GHashTable *as_alt = g_hash_table_new(g_direct_hash, g_direct_equal);
	guint n = 0;
	guint64 pixels = 0;
	guint i;

	for (i = 0; page != NULL && i < page->blocks->len; i++)
		budget_walk(((AxisBookBlock *)g_ptr_array_index(page->blocks, i))->node, ctx, &n, &pixels, as_alt);
	return as_alt;
}

/* ── The writer of a page ───────────────────────────────────────── */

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
		case '"':
			g_string_append(out, "&quot;");
			break;
		case '\'':
			g_string_append(out, "&#39;");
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
		if (*value == '"')
			g_string_append(out, "&quot;");
		else if (*value == '&')
			g_string_append(out, "&amp;");
		else
			g_string_append_c(out, *value);
	}
	g_string_append_c(out, '"');
}

static void
write_address(
	GString     *out,
	const gchar *text
){
	g_string_append(out, "<bdi class=\"" AXIS_BOOK_ADDRESS_CLASS "\" dir=\"ltr\">");
	escape_text(out, text);
	g_string_append(out, "</bdi>");
}

static void
write_note(
	GString     *out,
	const gchar *text
){
	g_string_append(out, "<span class=\"" AXIS_BOOK_NOTE_CLASS "\">");
	escape_text(out, text);
	g_string_append(out, "</span>");
}

typedef struct
{
	AxisBookChapter           *chapter;
	const AxisBookPageContext *ctx;
	GHashTable                *as_alt;
	GString                   *out;
} Writer;

static void
write_open(
	Writer             *w,
	const AxisBookNode *node,
	gboolean            with_id
){
	guint i;

	g_string_append_printf(w->out, "<%s", tag_names[node->tag]);
	for (i = 0; i < node->n_attributes; i++) {
		if (!with_id && strcmp(node->attribute_names[i], "id") == 0)
			continue;
		write_attribute(w->out, node->attribute_names[i], node->attribute_values[i]);
	}
	if (node->tag == AXIS_BOOK_TAG_A) {
		g_autofree gchar *href = axis_book_chapter_link_href(w->chapter, node, w->ctx);

		if (href != NULL)
			write_attribute(w->out, "href", href);
	} else if (node->tag == AXIS_BOOK_TAG_IMG) {
		g_autofree gchar *src = axis_book_chapter_image_src(node, w->ctx);

		write_attribute(w->out, "src", src);
		write_attribute(w->out, "loading", "lazy");
		write_attribute(w->out, "decoding", "async");
	}
	g_string_append(w->out, axis_book_tag_is_void(node->tag) ? " />" : ">");
}

static void
write_node(
	Writer             *w,
	const AxisBookNode *node
){
	guint i;

	if (node->tag == AXIS_BOOK_TAG_TEXT) {
		escape_text(w->out, node->text);
		return;
	}
	if (node->tag == AXIS_BOOK_TAG_NOTE) {
		if (node->address)
			write_address(w->out, node->text);
		else
			write_note(w->out, node->text);
		return;
	}
	if (node->tag == AXIS_BOOK_TAG_IMG && g_hash_table_contains(w->as_alt, node)) {
		const gchar *alt = axis_book_chapter_image_alt(node);

		if (alt != NULL)
			escape_text(w->out, alt);
		else
			write_note(w->out, NOTE_PICTURE);
		return;
	}
	write_open(w, node, TRUE);
	if (axis_book_tag_is_void(node->tag))
		return;
	for (i = 0; node->children != NULL && i < node->children->len; i++)
		write_node(w, g_ptr_array_index(node->children, i));
	g_string_append_printf(w->out, "</%s>", tag_names[node->tag]);
}

gchar *
axis_book_chapter_page_html(
	AxisBookChapter           *self,
	const AxisBookPageContext *ctx
){
	const AxisBookPageBlocks *page = axis_book_chapter_get_page(self, ctx->page);
	Writer w;
	GPtrArray *open = NULL;	/* the wrappers open */
	guint depth = 0;
	guint i;

	w.chapter = self;
	w.ctx = ctx;
	w.as_alt = axis_book_chapter_page_images_as_alt(self, ctx);
	w.out = g_string_new(NULL);
	for (i = 0; page != NULL && i < page->blocks->len; i++) {
		AxisBookBlock *block = g_ptr_array_index(page->blocks, i);
		guint want = block->wrappers != NULL ? block->wrappers->len : 0;
		guint same = 0;

		while (same < depth && same < want && g_ptr_array_index(open, same) == g_ptr_array_index(block->wrappers, same))
			same++;
		while (depth > same) {
			g_string_append(w.out, "</div>");
			depth--;
		}
		while (depth < want) {
			AxisBookNode *wrapper = g_ptr_array_index(block->wrappers, depth);
			const gchar *id = axis_book_node_attribute(wrapper, "id");
			guint n = id != NULL ? (guint)g_ascii_strtoull(id + 3, NULL, 10) : 0;

			write_open(&w, wrapper, n > 0 && axis_book_chapter_page_of_id(self, n) == ctx->page);
			depth++;
		}
		open = block->wrappers;
		write_node(&w, block->node);
		if (block->cut)
			write_note(w.out, "[" AXIS_BOOK_CHAPTER_BLOCK_CUT_NOTE "]");
	}
	while (depth > 0) {
		g_string_append(w.out, "</div>");
		depth--;
	}
	g_hash_table_unref(w.as_alt);
	return g_string_free(w.out, FALSE);
}

/* ── Resolving against an EPUB ──────────────────────────────────── */

static gint
epub_spine_of(
	const gchar *name,
	gpointer     data
){
	AxisBookEpub *epub = data;
	gint item = axis_book_epub_find_item(epub, name);

	return item < 0 ? -1 : axis_book_epub_spine_of_item(epub, (guint)item);
}

static gint
epub_image_of(
	const gchar *name,
	gpointer     data
){
	AxisBookEpub *epub = data;
	gint item = axis_book_epub_find_item(epub, name);
	const AxisBookEpubItem *it;

	if (item < 0)
		return -1;
	it = axis_book_epub_get_item(epub, (guint)item);
	if (it->entry < 0 || (strcmp(it->media_type, "image/jpeg") != 0 && strcmp(it->media_type, "image/png") != 0 &&
	        strcmp(it->media_type, "image/gif") != 0 && strcmp(it->media_type, "image/webp") != 0))
		return -1;
	return item;
}

void
axis_book_chapter_context_init(
	AxisBookChapterContext *ctx,
	AxisBookEpub           *epub,
	guint                   spine,
	const gchar            *title
){
	const AxisBookEpubSpine *s = axis_book_epub_get_spine(epub, spine);
	const AxisBookEpubItem *item = s != NULL ? axis_book_epub_get_item(epub, s->item) : NULL;

	memset(ctx, 0, sizeof(*ctx));
	ctx->name = item != NULL ? item->name : NULL;
	ctx->spine = spine;
	ctx->title = title;
	ctx->spine_of = epub_spine_of;
	ctx->image_of = epub_image_of;
	ctx->data = epub;
}

/* ── The contents ───────────────────────────────────────────────── */

void
axis_book_contents_entry_free(AxisBookContentsEntry *entry)
{
	if (entry == NULL)
		return;
	g_free(entry->label);
	g_free(entry->name);
	g_free(entry->fragment);
	g_free(entry);
}

/* A label: its white space joined, at most AXIS_BOOK_CONTENTS_MAX_LABEL
 * characters, with no space at its end where the cut fell on one. */
static gchar *
label_of(const gchar *text)
{
	g_autoptr(GString) out = g_string_new(NULL);
	const gchar *p;
	gboolean space = FALSE;

	for (p = text; *p != '\0'; p++) {
		if (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
			space = out->len > 0;
			continue;
		}
		if (space)
			g_string_append_c(out, ' ');
		space = FALSE;
		g_string_append_c(out, *p);
	}
	return g_strchomp(cut_chars(out->str, AXIS_BOOK_CONTENTS_MAX_LABEL));
}

static void
entry_target(
	AxisBookContentsEntry *entry,
	const gchar           *base,
	const gchar           *value
){
	gsize n = 0;
	const gchar *fragment = NULL;

	if (value == NULL || address_split(value, &n, &fragment) != ADDRESS_INSIDE)
		return;
	if (!axis_book_epub_resolve(base, value, n, &entry->name))
		return;
	if (fragment != NULL && fragment[0] != '\0' && strlen(fragment) <= AXIS_BOOK_CHAPTER_MAX_TO)
		entry->fragment = percent_decode_or_keep(fragment);
}

gboolean
axis_book_contents_read(
	AxisBookContentsForm   form,
	const gchar           *bytes,
	gsize                  length,
	const gchar           *name,
	GPtrArray            **entries,
	const gchar          **problem
){
	AxisXmlLimits limits;
	g_autoptr(AxisXmlReader) reader = NULL;
	g_autoptr(GPtrArray) list = g_ptr_array_new_with_free_func((GDestroyNotify)axis_book_contents_entry_free);
	g_autoptr(GString) text = g_string_new(NULL);
	AxisBookContentsEntry *entry = NULL;	/* the entry whose label is read */
	guint toc = 0;	/* the depth of the nav of the contents, or of navMap */
	guint label = 0;	/* the depth of the element whose text is the label */
	guint level = 0;	/* the ol or navPoint nesting */
	gboolean done = FALSE;	/* the toc nav was read */
	AxisXmlEvent event;

	*entries = NULL;
	if (length > AXIS_BOOK_CHAPTER_MAX_BYTES) {
		*problem = "the contents are larger than Axis reads";
		return FALSE;
	}
	memset(&limits, 0, sizeof(limits));
	limits.max_bytes = MAX(length, 1);
	limits.max_depth = AXIS_BOOK_CHAPTER_MAX_DEPTH;
	limits.max_attributes = AXIS_XML_MAX_ATTRIBUTES;
	limits.max_elements = AXIS_BOOK_CHAPTER_MAX_ELEMENTS;
	limits.xhtml = TRUE;
	reader = axis_xml_reader_new(bytes, length, &limits);
	while ((event = axis_xml_reader_next(reader)) != AXIS_XML_DONE && event != AXIS_XML_ERROR) {
		guint depth = axis_xml_reader_depth(reader);
		const gchar *local;

		if (event == AXIS_XML_TEXT) {
			gsize n = 0;
			const gchar *t = axis_xml_reader_text(reader, &n);

			if (label > 0 && text->len + n <= (gsize)AXIS_BOOK_CONTENTS_MAX_LABEL * 8)
				g_string_append_len(text, t, (gssize)n);
			continue;
		}
		local = axis_xml_local_name(axis_xml_reader_name(reader));
		if (event == AXIS_XML_END) {
			if (label > 0 && depth == label) {
				if (entry != NULL) {
					g_free(entry->label);
					entry->label = label_of(text->str);
				}
				label = 0;
				g_string_truncate(text, 0);
			}
			if (toc > 0 && ((form == AXIS_BOOK_CONTENTS_NAV && strcmp(local, "ol") == 0) ||
			        (form == AXIS_BOOK_CONTENTS_NCX && strcmp(local, "navPoint") == 0)) && level > 0)
				level--;
			if (toc > 0 && depth == toc) {
				toc = 0;
				if (form == AXIS_BOOK_CONTENTS_NAV)
					done = TRUE;
			}
			continue;
		}
		if (toc == 0) {
			if (done)
				continue;
			if (form == AXIS_BOOK_CONTENTS_NAV && strcmp(local, "nav") == 0) {
				guint i;

				for (i = 0; i < axis_xml_reader_n_attributes(reader); i++) {
					const gchar *a = axis_xml_reader_attribute_name(reader, i);
					const gchar *colon = strchr(a, ':');
					g_auto(GStrv) words = NULL;
					guint k;

					if (colon == NULL || strcmp(colon + 1, "type") != 0)
						continue;
					words = g_strsplit_set(axis_xml_reader_attribute_value(reader, i), " \t\n\r", -1);
					for (k = 0; words[k] != NULL; k++) {
						if (strcmp(words[k], "toc") == 0)
							toc = depth;
					}
				}
			} else if (form == AXIS_BOOK_CONTENTS_NCX && strcmp(local, "navMap") == 0) {
				toc = depth;
			}
			continue;
		}
		if (form == AXIS_BOOK_CONTENTS_NAV) {
			if (strcmp(local, "ol") == 0) {
				level++;
			} else if (strcmp(local, "li") == 0) {
				entry = NULL;
			} else if (label == 0 && entry == NULL && level > 0 && (strcmp(local, "a") == 0 ||
			           strcmp(local, "span") == 0)) {
				if (list->len >= AXIS_BOOK_CONTENTS_MAX_ENTRIES)
					continue;
				entry = g_new0(AxisBookContentsEntry, 1);
				entry->level = MIN(level, AXIS_BOOK_CONTENTS_MAX_LEVELS);
				if (strcmp(local, "a") == 0)
					entry_target(entry, name, axis_xml_reader_attribute(reader, "href"));
				g_ptr_array_add(list, entry);
				label = depth;
				g_string_truncate(text, 0);
			}
		} else {
			if (strcmp(local, "navPoint") == 0) {
				level++;
				entry = NULL;
				if (list->len < AXIS_BOOK_CONTENTS_MAX_ENTRIES) {
					entry = g_new0(AxisBookContentsEntry, 1);
					entry->level = MIN(MAX(level, 1), AXIS_BOOK_CONTENTS_MAX_LEVELS);
					g_ptr_array_add(list, entry);
				}
			} else if (entry != NULL && strcmp(local, "text") == 0 && label == 0 && entry->label == NULL) {
				label = depth;
				g_string_truncate(text, 0);
			} else if (entry != NULL && strcmp(local, "content") == 0 && entry->name == NULL) {
				entry_target(entry, name, axis_xml_reader_attribute(reader, "src"));
			}
		}
	}
	if (event == AXIS_XML_ERROR) {
		*problem = axis_xml_reader_error(reader);
		return FALSE;
	}
	/* An entry without a label is named by nothing: dropped. */
	{
		guint i;

		for (i = list->len; i > 0; i--) {
			AxisBookContentsEntry *e = g_ptr_array_index(list, i - 1);

			if (e->label == NULL || e->label[0] == '\0')
				g_ptr_array_remove_index(list, i - 1);
		}
	}
	*entries = g_steal_pointer(&list);
	return TRUE;
}
