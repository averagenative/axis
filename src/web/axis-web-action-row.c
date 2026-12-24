/*
 * axis-web-action-row.c - a row of actions, the one way every page makes one
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "web/axis-web-action-row.h"

#include "web/axis-web.h"

struct _AxisWebActionRow
{
	HtmxRequest *request;	/* borrowed */
	GPtrArray   *first;	/* of HtmxNode*: PLAIN and MAIN, in the order given */
	GPtrArray   *last;	/* of HtmxNode*: DANGER, in the order given */
	gboolean     small;
};

AxisWebActionRow *
axis_web_action_row_new(HtmxRequest *request)
{
	AxisWebActionRow *self = g_new0(AxisWebActionRow, 1);

	self->request = request;
	self->first = g_ptr_array_new_with_free_func(g_object_unref);
	self->last = g_ptr_array_new_with_free_func(g_object_unref);
	return self;
}

void
axis_web_action_row_free(AxisWebActionRow *self)
{
	if (self == NULL)
		return;
	g_ptr_array_free(self->first, TRUE);
	g_ptr_array_free(self->last, TRUE);
	g_free(self);
}

const gchar *
axis_web_action_class(AxisWebActionKind kind)
{
	switch (kind) {
	case AXIS_WEB_ACTION_MAIN:
		return "button-primary";
	case AXIS_WEB_ACTION_DANGER:
		return "button-danger";
	case AXIS_WEB_ACTION_PLAIN:
	default:
		return NULL;
	}
}

HtmxNode *
axis_web_action_link_new(
	AxisWebActionKind  kind,
	const gchar       *href,
	const gchar       *label
){
	HtmxA *a = htmx_a_new_with_href(href);
	const gchar *look = axis_web_action_class(kind);

	htmx_element_add_class(HTMX_ELEMENT(a), "button");
	if (look != NULL)
		htmx_element_add_class(HTMX_ELEMENT(a), look);
	htmx_node_set_text_content(HTMX_NODE(a), label);
	return HTMX_NODE(a);
}

void
axis_web_action_row_add(
	AxisWebActionRow  *self,
	AxisWebActionKind  kind,
	gpointer           node
){
	g_return_if_fail(self != NULL);
	g_return_if_fail(HTMX_IS_NODE(node));

	g_ptr_array_add(kind == AXIS_WEB_ACTION_DANGER ? self->last : self->first, node);
}

void
axis_web_action_row_set_small(AxisWebActionRow *self)
{
	self->small = TRUE;
}

void
axis_web_action_row_link(
	AxisWebActionRow  *self,
	AxisWebActionKind  kind,
	const gchar       *href,
	const gchar       *label
){
	HtmxNode *link = axis_web_action_link_new(kind, href, label);

	if (self->small)
		htmx_element_add_class(HTMX_ELEMENT(link), "button-small");
	axis_web_action_row_add(self, kind, link);
}

HtmxNode *
axis_web_action_row_post(
	AxisWebActionRow  *self,
	AxisWebActionKind  kind,
	const gchar       *action,
	const gchar       *label
){
	HtmxForm *form = htmx_form_new();
	HtmxButton *button = htmx_button_new_submit();
	HtmxNode *csrf = self->request != NULL ? axis_web_csrf_field(self->request) : NULL;
	const gchar *look = axis_web_action_class(kind);

	htmx_element_set_attribute(HTMX_ELEMENT(form), "action", action);
	htmx_element_add_class(HTMX_ELEMENT(form), "inline-form");
	if (csrf != NULL) {
		htmx_node_add_child(HTMX_NODE(form), csrf);
		g_object_unref(csrf);
	}
	htmx_node_set_text_content(HTMX_NODE(button), label);
	if (look != NULL)
		htmx_element_add_class(HTMX_ELEMENT(button), look);
	if (self->small)
		htmx_element_add_class(HTMX_ELEMENT(button), "button-small");
	htmx_node_add_child(HTMX_NODE(form), HTMX_NODE(button));
	g_object_unref(button);
	axis_web_action_row_add(self, kind, form);
	return HTMX_NODE(form);
}

gboolean
axis_web_action_row_is_empty(const AxisWebActionRow *self)
{
	return self->first->len == 0 && self->last->len == 0;
}

HtmxNode *
axis_web_action_row_end(AxisWebActionRow *self)
{
	HtmxDiv *row = htmx_div_new();
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(row), "actions");
	for (i = 0; i < self->first->len; i++)
		htmx_node_add_child(HTMX_NODE(row), g_ptr_array_index(self->first, i));
	for (i = 0; i < self->last->len; i++) {
		HtmxNode *node = g_ptr_array_index(self->last, i);

		/* The first dangerous one stands apart from what comes before. */
		if (i == 0 && self->first->len > 0)
			htmx_element_add_class(HTMX_ELEMENT(node), "actions-apart");
		htmx_node_add_child(HTMX_NODE(row), node);
	}
	axis_web_action_row_free(self);
	return HTMX_NODE(row);
}
