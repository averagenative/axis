/*
 * axis-web-picks.c - "Select all" and "Select none" for a list whose rows
 * have tick boxes (axis-web-picks.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "web/axis-web-picks.h"

#include <string.h>

/* Adds @child to @parent and drops the caller's reference. */
static void
add_owned(
	HtmxNode *parent,
	gpointer  child
){
	htmx_node_add_child(parent, HTMX_NODE(child));
	g_object_unref(child);
}

AxisWebPicks
axis_web_picks_read(HtmxRequest *request)
{
	const gchar *value = htmx_request_get_query_param(request, AXIS_WEB_PICKS_PARAM);

	if (g_strcmp0(value, "all") == 0)
		return AXIS_WEB_PICKS_ALL;
	if (g_strcmp0(value, "none") == 0)
		return AXIS_WEB_PICKS_NONE;
	return AXIS_WEB_PICKS_DEFAULT;
}

gboolean
axis_web_picks_ticked(
	AxisWebPicks picks,
	gboolean     by_default
){
	if (picks == AXIS_WEB_PICKS_ALL)
		return TRUE;
	if (picks == AXIS_WEB_PICKS_NONE)
		return FALSE;
	return by_default;
}

/* @href with "picks=@value", and "#@anchor" when there is one. */
static gchar *
picks_href(
	const gchar *href,
	const gchar *value,
	const gchar *anchor
){
	return g_strdup_printf("%s%c" AXIS_WEB_PICKS_PARAM "=%s%s%s", href, strchr(href, '?') != NULL ? '&' : '?', value,
		anchor != NULL ? "#" : "", anchor != NULL ? anchor : "");
}

static gboolean
is_tag(
	gpointer     node,
	const gchar *tag
){
	const gchar *name = htmx_node_get_tag_name(HTMX_NODE(node));

	return name != NULL && g_ascii_strcasecmp(name, tag) == 0;
}

/* The heading of @column in @table's <thead>, or %NULL. */
static HtmxNode *
heading_of(
	HtmxNode *table,
	guint     column
){
	GList *l;

	for (l = htmx_node_get_children(table); l != NULL; l = l->next) {
		GList *r;

		if (!is_tag(l->data, "thead"))
			continue;
		for (r = htmx_node_get_children(l->data); r != NULL; r = r->next) {
			if (is_tag(r->data, "tr"))
				return g_list_nth_data(htmx_node_get_children(r->data), column);
		}
	}
	return NULL;
}

void
axis_web_picks_add(
	HtmxNode    *table,
	guint        column,
	const gchar *id,
	const gchar *noun,
	const gchar *href,
	gboolean     ticked
){
	HtmxNode *heading = heading_of(table, column);
	g_autofree gchar *box_id = g_strconcat(id, "-all", NULL);
	g_autofree gchar *target = g_strconcat("#", id, NULL);
	g_autofree gchar *label = g_strdup_printf("Select all %s on this page", noun);
	g_autofree gchar *other = picks_href(href, ticked ? "none" : "all", NULL);
	HtmxInput *box;

	g_return_if_fail(heading != NULL && is_tag(heading, "th"));

	htmx_element_set_id(HTMX_ELEMENT(table), id);
	box = htmx_input_new(HTMX_INPUT_CHECKBOX);
	/* No name: the form it is in never posts it.  Its id keeps the focus
	 * on it when htmx swaps the table. */
	htmx_element_set_id(HTMX_ELEMENT(box), box_id);
	htmx_element_set_attribute(HTMX_ELEMENT(box), "aria-label", label);
	if (ticked)
		htmx_element_set_attribute(HTMX_ELEMENT(box), "checked", "checked");
	htmx_element_set_attribute(HTMX_ELEMENT(box), "hx-get", other);
	htmx_element_set_attribute(HTMX_ELEMENT(box), "hx-trigger", "change");
	htmx_element_set_attribute(HTMX_ELEMENT(box), "hx-target", target);
	htmx_element_set_attribute(HTMX_ELEMENT(box), "hx-select", target);
	htmx_element_set_attribute(HTMX_ELEMENT(box), "hx-swap", "outerHTML");
	add_owned(heading, box);
}

HtmxNode *
axis_web_picks_links(
	const gchar *href,
	const gchar *anchor
){
	HtmxDiv *line = htmx_div_new();
	g_autofree gchar *all = picks_href(href, "all", anchor);
	g_autofree gchar *none = picks_href(href, "none", anchor);
	HtmxA *select_all = htmx_a_new_with_href(all);
	HtmxA *select_none = htmx_a_new_with_href(none);

	htmx_element_add_class(HTMX_ELEMENT(line), "list-links");
	htmx_node_set_text_content(HTMX_NODE(select_all), "Select all");
	htmx_node_set_text_content(HTMX_NODE(select_none), "Select none");
	add_owned(HTMX_NODE(line), select_all);
	add_owned(HTMX_NODE(line), select_none);
	return HTMX_NODE(line);
}
