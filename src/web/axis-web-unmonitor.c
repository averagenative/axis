/*
 * axis-web-unmonitor.c - "Stop monitoring" for many at once, from the Wanted
 * pages: what Movies and TV share (axis-web-unmonitor.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "web/axis-web-unmonitor.h"

#include <string.h>

#include "web/axis-web-auth-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-storage-private.h"

#define ADD axis_web_storage_add

HtmxNode *
axis_web_unmonitor_tick(
	gint64       id,
	const gchar *label
){
	g_autofree gchar *name = g_strdup_printf(AXIS_WEB_UNMONITOR_PICK "%" G_GINT64_FORMAT, id);
	g_autofree gchar *field = g_strdup_printf("pick-%" G_GINT64_FORMAT, id);
	g_autofree gchar *text = g_strdup_printf("Select %s", label != NULL ? label : "this one");
	HtmxSpan *box = htmx_span_new();
	HtmxInput *tick = htmx_input_new(HTMX_INPUT_CHECKBOX);
	HtmxLabel *words = htmx_label_new_for(field);

	htmx_element_add_class(HTMX_ELEMENT(box), "row-pick");
	htmx_element_set_id(HTMX_ELEMENT(tick), field);
	htmx_input_set_name(tick, name);
	htmx_input_set_value(tick, "yes");
	htmx_element_add_class(HTMX_ELEMENT(words), "visually-hidden");
	htmx_node_set_text_content(HTMX_NODE(words), text);
	ADD(box, tick);
	ADD(box, words);
	return HTMX_NODE(box);
}

/* A whole number above 0 of at most 18 digits, else 0. */
static gint64
id_of(const gchar *text)
{
	gsize i;

	if (text == NULL || text[0] == '\0' || strlen(text) > 18)
		return 0;
	for (i = 0; text[i] != '\0'; i++) {
		if (!g_ascii_isdigit(text[i]))
			return 0;
	}
	return g_ascii_strtoll(text, NULL, 10);
}

static void
add_once(
	GArray *ids,
	gint64  id
){
	guint i;

	for (i = 0; i < ids->len; i++) {
		if (g_array_index(ids, gint64, i) == id)
			return;
	}
	g_array_append_val(ids, id);
}

gboolean
axis_web_unmonitor_posted(
	HtmxRequest *request,
	GArray      *ids,
	gboolean    *all
){
	const gchar *which = htmx_request_get_form_value(request, "which");

	*all = g_strcmp0(which, "all") == 0;
	if (*all) {
		const gchar *text = htmx_request_get_form_value(request, "all");
		g_auto(GStrv) parts = NULL;
		guint i;

		if (text == NULL || text[0] == '\0' || strlen(text) > AXIS_WEB_UNMONITOR_MAX * 19)
			return FALSE;
		parts = g_strsplit(text, ",", AXIS_WEB_UNMONITOR_MAX + 1);
		if (g_strv_length(parts) > AXIS_WEB_UNMONITOR_MAX)
			return FALSE;
		for (i = 0; parts[i] != NULL; i++) {
			gint64 id = id_of(parts[i]);

			if (id <= 0)
				return FALSE;
			add_once(ids, id);
		}
	} else if (g_strcmp0(which, "picked") == 0) {
		GHashTable *fields = htmx_request_get_form_data(request);
		GHashTableIter iter;
		gpointer key;
		gpointer value;

		if (fields == NULL)
			return FALSE;
		g_hash_table_iter_init(&iter, fields);
		while (g_hash_table_iter_next(&iter, &key, &value)) {
			gint64 id;

			if (!g_str_has_prefix(key, AXIS_WEB_UNMONITOR_PICK) || g_strcmp0(value, "yes") != 0)
				continue;
			id = id_of((const gchar *)key + strlen(AXIS_WEB_UNMONITOR_PICK));
			if (id <= 0 || ids->len >= AXIS_WEB_UNMONITOR_MAX)
				return FALSE;
			add_once(ids, id);
		}
	} else {
		return FALSE;
	}
	return ids->len > 0;
}

void
axis_web_unmonitor_counts_add(
	GString                  *location,
	const AxisWebUnmonitored *counts
){
	const struct
	{
		const gchar *name;
		guint        value;
	} each[] = {
		{ "stopped", counts->stopped }, { "not_needed", counts->not_needed }, { "other", counts->other },
		{ "in_flight", counts->in_flight }, { "gone", counts->gone }, { "refused", counts->refused }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(each); i++) {
		if (each[i].value > 0 || i == 0)
			g_string_append_printf(location, "%c%s=%u", strchr(location->str, '?') != NULL ? '&' : '?',
				each[i].name, each[i].value);
	}
}

/* A count in the address: digits only, at most six of them; anything else
 * is none. */
static guint
count_of(
	HtmxRequest *request,
	const gchar *name
){
	const gchar *text = htmx_request_get_query_param(request, name);
	gsize i;

	if (text == NULL || text[0] == '\0' || strlen(text) > 6)
		return 0;
	for (i = 0; text[i] != '\0'; i++) {
		if (!g_ascii_isdigit(text[i]))
			return 0;
	}
	return (guint)g_ascii_strtoull(text, NULL, 10);
}

gchar *
axis_web_unmonitor_notice(
	HtmxRequest *request,
	const gchar *one,
	const gchar *many
){
	g_autoptr(GPtrArray) parts = NULL;
	g_autofree gchar *joined = NULL;
	AxisWebUnmonitored counts;
	GString *text;
	guint left;

	if (g_strcmp0(htmx_request_get_query_param(request, AXIS_WEB_PLACE_DONE), "unmonitored") != 0)
		return NULL;
	counts.stopped = count_of(request, "stopped");
	counts.not_needed = count_of(request, "not_needed");
	counts.other = count_of(request, "other");
	counts.in_flight = count_of(request, "in_flight");
	counts.gone = count_of(request, "gone");
	counts.refused = count_of(request, "refused");
	text = g_string_new(NULL);
	if (counts.stopped == 0)
		g_string_append_printf(text, "No %s was changed.", one);
	else
		g_string_append_printf(text, "%u %s %s no longer monitored: Axis does not search for %s by itself. Each "
			"change is in its history with your name.", counts.stopped, counts.stopped == 1 ? one : many,
			counts.stopped == 1 ? "is" : "are", counts.stopped == 1 ? "it" : "them");
	left = counts.not_needed + counts.other + counts.in_flight + counts.gone + counts.refused;
	if (left == 0)
		return g_string_free(text, FALSE);
	parts = g_ptr_array_new_with_free_func(g_free);
	if (counts.not_needed > 0)
		g_ptr_array_add(parts, g_strdup_printf("%u no longer needed attention", counts.not_needed));
	if (counts.other > 0)
		g_ptr_array_add(parts, g_strdup_printf("%u %s attention for another reason now", counts.other,
			counts.other == 1 ? "needs" : "need"));
	if (counts.in_flight > 0)
		g_ptr_array_add(parts, g_strdup_printf("%u %s attention for a blocked import or a download left at its "
			"client, which stopping the monitoring does not end", counts.in_flight, counts.in_flight == 1 ? "needs" :
			"need"));
	if (counts.refused > 0)
		g_ptr_array_add(parts, g_strdup_printf("%u could not be changed when Axis looked again", counts.refused));
	if (counts.gone > 0)
		g_ptr_array_add(parts, g_strdup_printf("%u removed since the page was shown", counts.gone));
	g_ptr_array_add(parts, NULL);
	joined = g_strjoinv("; ", (gchar **)parts->pdata);
	g_string_append_printf(text, " %u %s left as %s: %s.", left, left == 1 ? "was" : "were",
		left == 1 ? "it was" : "they were", joined);
	return g_string_free(text, FALSE);
}

void
axis_web_unmonitor_buttons(
	HtmxNode    *form,
	guint        n_ticks,
	const gchar *all_ids,
	guint        n_all,
	const gchar *help
){
	HtmxDiv *buttons = htmx_div_new();

	htmx_element_add_class(HTMX_ELEMENT(buttons), "film-actions");
	if (n_ticks > 0) {
		HtmxButton *picked = htmx_button_new_submit();

		htmx_node_set_text_content(HTMX_NODE(picked), "Stop monitoring the selected");
		htmx_element_set_attribute(HTMX_ELEMENT(picked), "name", "which");
		htmx_element_set_attribute(HTMX_ELEMENT(picked), "value", "picked");
		ADD(buttons, picked);
	}
	if (all_ids != NULL && n_all > 0) {
		g_autofree gchar *label = g_strdup_printf("Stop monitoring all %u that need attention for this reason", n_all);
		HtmxButton *every = htmx_button_new_submit();

		ADD(form, axis_web_auth_hidden("all", all_ids));
		htmx_node_set_text_content(HTMX_NODE(every), label);
		htmx_element_set_attribute(HTMX_ELEMENT(every), "name", "which");
		htmx_element_set_attribute(HTMX_ELEMENT(every), "value", "all");
		ADD(buttons, every);
	}
	ADD(form, buttons);
	if (help != NULL)
		ADD(form, axis_web_storage_text("help", help));
}
