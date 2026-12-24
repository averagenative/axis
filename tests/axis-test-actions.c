/*
 * axis-test-actions.c - the rule of a row of actions, checked of a page
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A small walk over the page's tags: the markup is htmx-glib's, every
 * attribute value in double quotes, every element closed but the void ones.
 */

#include "axis-test-actions.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

typedef struct
{
	gboolean  link;		/* an <a>: else a button or a summary */
	gboolean  looks_like_button;
	gboolean  danger;
	gchar    *href;		/* a link's address, else NULL */
	GString  *label;
} Item;

typedef struct
{
	gchar    *tag;
	gchar    *classes;	/* " a b " (spaces around each), or "" */
	gboolean  row;
	gboolean  card;
	guint     primaries;
	GPtrArray *items;	/* of Item*, when a row */
	Item     *collecting;	/* the pressable this element is, if any */
	Item     *own;		/* the same, when it is in no row: owned here */
	gboolean  primary;	/* it has the class button-primary */
	GString  *primary_labels;	/* in a card: the labels of its main buttons */
} Open;

static void
item_free(Item *item)
{
	g_string_free(item->label, TRUE);
	g_free(item->href);
	g_free(item);
}

static void
open_free(Open *open)
{
	g_free(open->tag);
	g_free(open->classes);
	if (open->items != NULL)
		g_ptr_array_free(open->items, TRUE);
	if (open->own != NULL)
		item_free(open->own);
	if (open->primary_labels != NULL)
		g_string_free(open->primary_labels, TRUE);
	g_free(open);
}

static gboolean
has_class(
	const Open  *open,
	const gchar *name
){
	g_autofree gchar *needle = g_strdup_printf(" %s ", name);

	return strstr(open->classes, needle) != NULL;
}

/* A row of actions: "actions", any "...-actions" but the area of a title's
 * page that holds its state and its rows ("title-actions"), the one-step
 * add ("quick-add"), or a table's cell of actions or controls. */
static gboolean
is_row(const Open *open)
{
	g_auto(GStrv) words = g_strsplit(open->classes, " ", -1);
	guint i;

	if (strcmp(open->tag, "td") == 0 && (has_class(open, "col-actions") || has_class(open, "col-controls")))
		return TRUE;
	for (i = 0; words[i] != NULL; i++)
		if (strcmp(words[i], "actions") == 0 || strcmp(words[i], "quick-add") == 0 ||
		    (g_str_has_suffix(words[i], "-actions") && strcmp(words[i], "title-actions") != 0))
			return TRUE;
	return FALSE;
}

static const gchar *const destructive[] = {
	"Remove", "Delete", "Block and delete", "Cancel the run", "Cancel this run", "Cancel the conversion",
	"Clear the blocklist", "Forget", "Revoke", "Erase", "Discard", "Give up", "Yes, give up", NULL
};

gboolean
axis_test_actions_label_is_destructive(const gchar *label)
{
	guint i;

	while (*label == ' ' || *label == '\n' || *label == '\t')
		label++;
	for (i = 0; destructive[i] != NULL; i++) {
		gsize n = strlen(destructive[i]);

		if (strncmp(label, destructive[i], n) == 0 && (label[n] == '\0' || label[n] == ' '))
			return TRUE;
	}
	return FALSE;
}

/* The value of attribute @name in the tag's attributes @attrs, or NULL. */
static gchar *
attribute(
	const gchar *attrs,
	const gchar *name
){
	g_autofree gchar *needle = g_strdup_printf(" %s=\"", name);
	const gchar *start = strstr(attrs, needle);
	const gchar *end;

	if (start == NULL)
		return NULL;
	start += strlen(needle);
	end = strchr(start, '"');
	return end != NULL ? g_strndup(start, (gsize)(end - start)) : NULL;
}

static gboolean
is_void(const gchar *tag)
{
	static const gchar *const voids[] = {
		"area", "base", "br", "col", "embed", "hr", "img", "input", "link", "meta", "source", "track", "wbr", NULL
	};

	return g_strv_contains(voids, tag);
}

static Open *
nearest(
	GPtrArray *stack,
	gboolean   row
){
	guint i;

	for (i = stack->len; i > 0; i--) {
		Open *open = g_ptr_array_index(stack, i - 1);

		if (row ? open->row : open->card)
			return open;
	}
	return NULL;
}

static gchar *
row_words(const Open *row)
{
	GString *words = g_string_new(NULL);
	g_autofree gchar *classes = g_strstrip(g_strdup(row->classes));
	guint i;

	g_string_append_printf(words, "<%s class=\"%s\"> [", row->tag, classes);
	for (i = 0; i < row->items->len; i++) {
		Item *item = g_ptr_array_index(row->items, i);
		g_autofree gchar *label = g_strstrip(g_strdup(item->label->str));

		g_string_append_printf(words, "%s%s%s%s", i > 0 ? " | " : "", label, item->link ? " (link" : " (button",
			item->danger ? ", danger)" : (item->link && !item->looks_like_button ? ", bare)" : ")"));
	}
	g_string_append(words, "]");
	return g_string_free(words, FALSE);
}

/* Every row seen, for a survey (AXIS_TEST_ACTIONS_SURVEY), or NULL. */
static GString *every_row;

static void
check_row(
	const Open *row,
	GString    *found
){
	gboolean button = FALSE;
	gboolean bare = FALSE;
	gboolean danger_seen = FALSE;
	gboolean after_danger = FALSE;
	gboolean unmarked = FALSE;
	gboolean edit_late = FALSE;
	guint i;

	for (i = 0; i < row->items->len; i++) {
		Item *item = g_ptr_array_index(row->items, i);

		if (item->looks_like_button)
			button = TRUE;
		else
			bare = TRUE;
		if (item->danger)
			danger_seen = TRUE;
		else if (danger_seen)
			after_danger = TRUE;
		if (!item->danger && axis_test_actions_label_is_destructive(item->label->str))
			unmarked = TRUE;
		/* What edits the thing, the way to its settings card, is first. */
		if (i > 0 && g_strcmp0(item->href, "#settings") == 0)
			edit_late = TRUE;
	}
	if (every_row != NULL && row->items->len > 0) {
		g_autofree gchar *words = row_words(row);

		g_string_append_printf(every_row, "%s\n", words);
	}
	if (button && bare) {
		g_autofree gchar *words = row_words(row);

		g_string_append_printf(found, "a bare link among buttons: %s\n", words);
	}
	if (after_danger) {
		g_autofree gchar *words = row_words(row);

		g_string_append_printf(found, "an action after the dangerous one: %s\n", words);
	}
	if (unmarked) {
		g_autofree gchar *words = row_words(row);

		g_string_append_printf(found, "a destructive action without the danger class: %s\n", words);
	}
	if (edit_late) {
		g_autofree gchar *words = row_words(row);

		g_string_append_printf(found, "the edit action (the link to #settings) is not first: %s\n", words);
	}
}

static void
close_open(
	GPtrArray *stack,
	GString   *found
){
	Open *open = g_ptr_array_steal_index(stack, stack->len - 1);

	if (open->primary) {
		Open *card = nearest(stack, FALSE);

		if (card != NULL) {
			g_autofree gchar *label = open->collecting != NULL ? g_strstrip(g_strdup(open->collecting->label->str)) :
				g_strdup("?");

			if (card->primary_labels == NULL)
				card->primary_labels = g_string_new(NULL);
			g_string_append_printf(card->primary_labels, "%s%s", card->primary_labels->len > 0 ? " | " : "", label);
		}
	}
	if (open->row)
		check_row(open, found);
	if (open->card && open->primaries > 1)
		g_string_append_printf(found, "%u main buttons in one card <%s class=\"%s\"> [%s]\n", open->primaries,
			open->tag, g_strstrip(open->classes), open->primary_labels != NULL ? open->primary_labels->str : "");
	open_free(open);
}

/* The line of a title's state (its mark, its words): its actions are
 * buttons in the row of actions under it, not links beside the mark. */
static gboolean
in_state_line(GPtrArray *stack)
{
	guint i;

	for (i = stack->len; i > 0; i--) {
		Open *open = g_ptr_array_index(stack, i - 1);

		if (has_class(open, "film-state-line") || has_class(open, "series-profile-line"))
			return TRUE;
	}
	return FALSE;
}

/* A pressable opened as @open: given to its row, if it has one. */
static void
add_item(
	GPtrArray   *stack,
	Open        *open,
	gboolean     link,
	gboolean     looks_like_button,
	gboolean     danger,
	const gchar *href
){
	Open *row = nearest(stack, TRUE);
	Item *item;

	item = g_new0(Item, 1);
	item->link = link;
	item->looks_like_button = looks_like_button;
	item->danger = danger;
	item->href = g_strdup(href);
	item->label = g_string_new(NULL);
	if (row != NULL)
		g_ptr_array_add(row->items, item);
	else
		open->own = item;
	open->collecting = item;
}

gchar *
axis_test_actions_find(const gchar *html)
{
	g_autoptr(GPtrArray) stack = g_ptr_array_new_with_free_func((GDestroyNotify)open_free);
	GString *found = g_string_new(NULL);
	const gchar *p = html;

	while (*p != '\0') {
		const gchar *lt = strchr(p, '<');
		const gchar *q;
		const gchar *name_end;
		g_autofree gchar *tag = NULL;
		g_autofree gchar *attrs = NULL;
		gboolean closing;
		gboolean in_quote = FALSE;

		/* Text up to the next tag: a pressable's label. */
		if (lt == NULL)
			lt = p + strlen(p);
		if (lt > p && stack->len > 0) {
			guint i;

			for (i = stack->len; i > 0; i--) {
				Open *open = g_ptr_array_index(stack, i - 1);

				if (open->collecting != NULL) {
					g_string_append_len(open->collecting->label, p, lt - p);
					break;
				}
			}
		}
		if (*lt == '\0')
			break;
		p = lt;
		if (g_str_has_prefix(p, "<!--")) {
			const gchar *end = strstr(p, "-->");

			p = end != NULL ? end + 3 : p + strlen(p);
			continue;
		}
		if (p[1] == '!' || p[1] == '?') {
			const gchar *end = strchr(p, '>');

			p = end != NULL ? end + 1 : p + strlen(p);
			continue;
		}
		closing = p[1] == '/';
		q = p + (closing ? 2 : 1);
		name_end = q;
		while (g_ascii_isalnum(*name_end) || *name_end == '-')
			name_end++;
		if (name_end == q) {
			/* A '<' that opens no tag. */
			p++;
			continue;
		}
		tag = g_ascii_strdown(q, name_end - q);
		/* The end of the tag, outside its quoted values. */
		for (q = name_end; *q != '\0' && (in_quote || *q != '>'); q++)
			if (*q == '"')
				in_quote = !in_quote;
		attrs = g_strndup(name_end, (gsize)(q - name_end));
		p = *q == '>' ? q + 1 : q;

		if (closing) {
			guint i;

			for (i = stack->len; i > 0; i--) {
				Open *open = g_ptr_array_index(stack, i - 1);

				if (strcmp(open->tag, tag) == 0)
					break;
			}
			if (i == 0)
				continue;
			while (stack->len >= i)
				close_open(stack, found);
			continue;
		}

		if (strcmp(tag, "script") == 0 || strcmp(tag, "style") == 0) {
			g_autofree gchar *end_tag = g_strdup_printf("</%s>", tag);
			const gchar *end = strstr(p, end_tag);

			p = end != NULL ? end + strlen(end_tag) : p + strlen(p);
			continue;
		}

		{
			g_autofree gchar *classes = attribute(attrs, "class");
			Open *open = g_new0(Open, 1);
			gboolean self_closing = g_str_has_suffix(attrs, "/");

			open->tag = g_strdup(tag);
			open->classes = g_strdup_printf(" %s ", classes != NULL ? classes : "");
			open->row = is_row(open);
			open->card = has_class(open, "card") || has_class(open, "title-card");
			if (open->row)
				open->items = g_ptr_array_new_with_free_func((GDestroyNotify)item_free);

			if (has_class(open, "button-primary")) {
				Open *card = nearest(stack, FALSE);

				open->primary = TRUE;
				if (card != NULL)
					card->primaries++;
			}

			if (strcmp(tag, "a") == 0 && strstr(attrs, " href=\"") != NULL && !has_class(open, "mark-link")) {
				g_autofree gchar *href = attribute(attrs, "href");

				/* A way to a card of the same page, beside a title's
				 * mark: an action, drawn in the row instead. */
				if (href != NULL && href[0] == '#' && in_state_line(stack))
					g_string_append_printf(found, "a link to %s in a title's state line: an action there is a "
						"button in the row of actions under it\n", href);
				add_item(stack, open, TRUE, has_class(open, "button"), has_class(open, "button-danger"), href);
			} else if (strcmp(tag, "button") == 0) {
				add_item(stack, open, FALSE, TRUE, has_class(open, "button-danger"), NULL);
			} else if (strcmp(tag, "summary") == 0 && stack->len > 0) {
				Open *details = g_ptr_array_index(stack, stack->len - 1);

				if (strcmp(details->tag, "details") == 0 && has_class(details, "film-confirm"))
					add_item(stack, open, FALSE, TRUE, has_class(details, "film-confirm-danger"), NULL);
			} else if (strcmp(tag, "input") == 0) {
				g_autofree gchar *type = attribute(attrs, "type");
				g_autofree gchar *value = attribute(attrs, "value");

				if (g_strcmp0(type, "submit") == 0) {
					add_item(stack, open, FALSE, TRUE, has_class(open, "button-danger"), NULL);
					if (open->collecting != NULL && value != NULL)
						g_string_append(open->collecting->label, value);
				}
			}

			if (is_void(tag) || self_closing) {
				/* A void element that is a row or a card holds nothing. */
				g_ptr_array_add(stack, open);
				close_open(stack, found);
			} else {
				g_ptr_array_add(stack, open);
			}
		}
	}
	while (stack->len > 0)
		close_open(stack, found);
	if (found->len == 0) {
		g_string_free(found, TRUE);
		return NULL;
	}
	return g_string_free(found, FALSE);
}

void
axis_test_actions_assert(
	const gchar *path,
	const gchar *html
){
	const gchar *survey = g_getenv("AXIS_TEST_ACTIONS_SURVEY");
	g_autofree gchar *found = NULL;

	if (survey != NULL && survey[0] != '\0') {
		g_autofree gchar *file = g_strdup_printf("%s/rows-%d.txt", survey, (gint)getpid());
		FILE *out;

		every_row = g_string_new(NULL);
		found = axis_test_actions_find(html);
		out = fopen(file, "a");
		g_assert_nonnull(out);
		{
			g_auto(GStrv) lines = g_strsplit(every_row->str, "\n", -1);
			guint i;

			for (i = 0; lines[i] != NULL; i++)
				if (lines[i][0] != '\0')
					fprintf(out, "%s\t%s\t%s\n", g_get_prgname() != NULL ? g_get_prgname() : "?", path, lines[i]);
		}
		fclose(out);
		g_string_free(every_row, TRUE);
		every_row = NULL;
	} else {
		found = axis_test_actions_find(html);
	}
	if (found == NULL)
		return;
	if (survey != NULL && survey[0] != '\0') {
		/* Collecting what breaks the rule, one file a program. */
		g_autofree gchar *file = g_strdup_printf("%s/actions-%d.txt", survey, (gint)getpid());
		FILE *out = fopen(file, "a");
		g_auto(GStrv) lines = g_strsplit(found, "\n", -1);
		guint i;

		g_assert_nonnull(out);
		for (i = 0; lines[i] != NULL; i++)
			if (lines[i][0] != '\0')
				fprintf(out, "%s\t%s\t%s\n", g_get_prgname() != NULL ? g_get_prgname() : "?", path, lines[i]);
		fclose(out);
		return;
	}
	g_error("%s breaks the rule of a row of actions (web-shell, \"A row of actions has one look and one "
		"order\"):\n%s", path, found);
}
