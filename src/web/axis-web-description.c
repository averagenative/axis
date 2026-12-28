/*
 * axis-web-description.c - a provider's long description on a page
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "web/axis-web-description.h"

#include <string.h>

/* How deep marks may stand in each other; deeper ones are printed. */
#define MAX_DEPTH 4

/* The longest run of one character that is a mark. */
#define MAX_RUN 3

static void
add(
	gpointer parent,
	gpointer child
){
	htmx_node_add_child(HTMX_NODE(parent), HTMX_NODE(child));
	g_object_unref(child);
}

static void
add_run(
	HtmxNode    *parent,
	const gchar *from,
	const gchar *to
){
	g_autofree gchar *text = NULL;
	HtmxFragment *run;

	if (to <= from)
		return;
	text = g_strndup(from, (gsize)(to - from));
	run = htmx_fragment_new();
	htmx_node_set_text_content(HTMX_NODE(run), text);
	add(parent, run);
}

/* ── Marks of emphasis ──────────────────────────────────────────── */

/* The end of the run of the character at @p, within @end. */
static const gchar *
run_end(
	const gchar *p,
	const gchar *end
){
	const gchar c = *p;

	while (p < end && *p == c)
		p++;
	return p;
}

/* Whether the run from @at to @after, in the text from @start to @end, may
 * open (or close: @closes) an emphasis. */
static gboolean
may(
	const gchar *start,
	const gchar *end,
	const gchar *at,
	const gchar *after,
	gboolean     closes
){
	gunichar before = at > start ? g_utf8_get_char(g_utf8_prev_char(at)) : ' ';
	gunichar next = after < end ? g_utf8_get_char(after) : ' ';
	gunichar inside = closes ? before : next;
	gunichar outside = closes ? next : before;

	if (after - at > MAX_RUN || g_unichar_isspace(inside))
		return FALSE;
	return *at != '_' || !g_unichar_isalnum(outside);
}

/* The run that closes the one from @at to @after, or %NULL. */
static const gchar *
closing(
	const gchar *start,
	const gchar *end,
	const gchar *at,
	const gchar *after
){
	const gchar *p = after;

	while (p < end) {
		const gchar *stop;

		if (*p != *at) {
			p++;
			continue;
		}
		stop = run_end(p, end);
		if (stop - p == after - at && may(start, end, p, stop, TRUE))
			return p;
		p = stop;
	}
	return NULL;
}

static void
add_marked(
	HtmxNode    *parent,
	const gchar *start,
	const gchar *end,
	guint        depth
){
	const gchar *plain = start;	/* the text not added yet */
	const gchar *p = start;

	/* The marks are ASCII: a byte of another character is never one. */
	while (p < end) {
		const gchar *after;
		const gchar *close;
		HtmxNode *outer;
		HtmxNode *inner;
		gsize length;

		if (*p != '*' && *p != '_') {
			p++;
			continue;
		}
		after = run_end(p, end);
		close = depth < MAX_DEPTH && may(start, end, p, after, FALSE) ? closing(start, end, p, after) : NULL;
		if (close == NULL) {
			p = after;
			continue;
		}
		length = (gsize)(after - p);
		add_run(parent, plain, p);
		outer = length == 1 ? HTMX_NODE(htmx_em_new()) : HTMX_NODE(htmx_strong_new());
		inner = outer;
		if (length == 3)
			inner = HTMX_NODE(htmx_em_new());
		add_marked(inner, after, close, depth + 1);
		if (inner != outer)
			add(outer, inner);
		add(parent, outer);
		p = close + length;
		plain = p;
	}
	add_run(parent, plain, end);
}

void
axis_web_description_add_text(
	HtmxNode    *parent,
	const gchar *text
){
	g_autofree gchar *valid = NULL;

	g_return_if_fail(parent != NULL);

	if (text == NULL)
		return;
	valid = g_utf8_make_valid(text, -1);
	add_marked(parent, valid, valid + strlen(valid), 0);
}

/* ── The fold ───────────────────────────────────────────────────── */

static HtmxNode *
label_new(
	const gchar *css,
	const gchar *text
){
	HtmxSpan *label = htmx_span_new();

	htmx_element_add_class(HTMX_ELEMENT(label), css);
	htmx_node_set_text_content(HTMX_NODE(label), text);
	return HTMX_NODE(label);
}

HtmxNode *
axis_web_description_new(const gchar *text)
{
	HtmxDiv *box = htmx_div_new();
	HtmxP *words = htmx_p_new();

	g_return_val_if_fail(text != NULL, HTMX_NODE(box));

	htmx_element_add_class(HTMX_ELEMENT(box), "description");
	/* The control comes before the text, so that the stylesheet can open
	 * the text by it; the page shows it after. */
	if (g_utf8_strlen(text, -1) > AXIS_WEB_DESCRIPTION_FOLD_CHARS) {
		HtmxDetails *fold = htmx_details_new();
		HtmxSummary *summary = htmx_summary_new();

		htmx_element_add_class(HTMX_ELEMENT(fold), "description-fold");
		add(summary, label_new("description-more", "Show all"));
		add(summary, label_new("description-less", "Show less"));
		add(fold, summary);
		add(box, fold);
	}
	htmx_element_add_class(HTMX_ELEMENT(words), "description-text");
	axis_web_description_add_text(HTMX_NODE(words), text);
	add(box, words);
	return HTMX_NODE(box);
}

/* ── A heading that holds the subtitle ──────────────────────────── */

/* @text without case, and without what is no letter and no digit at its
 * ends. */
static gchar *
bare(const gchar *text)
{
	g_autofree gchar *valid = g_utf8_make_valid(text, -1);
	g_autofree gchar *normal = g_utf8_normalize(valid, -1, G_NORMALIZE_ALL_COMPOSE);
	g_autofree gchar *folded = g_utf8_casefold(normal != NULL ? normal : valid, -1);
	const gchar *start = folded;
	const gchar *end = folded + strlen(folded);

	while (start < end && !g_unichar_isalnum(g_utf8_get_char(start)))
		start = g_utf8_next_char(start);
	while (end > start && !g_unichar_isalnum(g_utf8_get_char(g_utf8_prev_char(end))))
		end = g_utf8_prev_char(end);
	return g_strndup(start, (gsize)(end - start));
}

gboolean
axis_web_description_heading_has(
	const gchar *heading,
	const gchar *subtitle
){
	g_autofree gchar *whole = NULL;
	g_autofree gchar *part = NULL;
	const gchar *at;

	if (heading == NULL || subtitle == NULL)
		return FALSE;
	whole = bare(heading);
	part = bare(subtitle);
	if (part[0] == '\0' || !g_str_has_suffix(whole, part))
		return FALSE;
	at = whole + strlen(whole) - strlen(part);
	return at == whole || !g_unichar_isalnum(g_utf8_get_char(g_utf8_prev_char(at)));
}
