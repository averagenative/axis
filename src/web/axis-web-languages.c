/*
 * axis-web-languages.c - a list of languages chosen by name
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "web/axis-web-languages.h"

#include <string.h>

#include "core/axis-region.h"

static const gchar *const ordinals[] = {
	"First", "Second", "Third", "Fourth", "Fifth", "Sixth", "Seventh", "Eighth", "Ninth", "Tenth", "Eleventh",
	"Twelfth", "Thirteenth", "Fourteenth", "Fifteenth", "Sixteenth"
};

/* Adds @child to @parent and drops the caller's reference. */
static void
add(
	gpointer parent,
	gpointer child
){
	htmx_node_add_child(HTMX_NODE(parent), HTMX_NODE(child));
	g_object_unref(child);
}

guint
axis_web_languages_row_count(
	guint n_chosen,
	guint max
){
	guint rows = MAX(n_chosen + 1, AXIS_WEB_LANGUAGES_MIN_ROWS);

	if (max == 0 || max > AXIS_WEB_LANGUAGES_MAX_ROWS)
		max = AXIS_WEB_LANGUAGES_MAX_ROWS;
	return MIN(rows, max);
}

gchar **
axis_web_languages_split(const gchar *text)
{
	GPtrArray *codes = g_ptr_array_new_with_free_func(g_free);
	g_auto(GStrv) parts = g_strsplit_set(text != NULL ? text : "", "\n\r, ", -1);
	guint i;

	for (i = 0; parts[i] != NULL; i++) {
		g_autofree gchar *code = g_ascii_strdown(g_strstrip(parts[i]), -1);
		guint k;
		gboolean again = FALSE;

		for (k = 0; k < codes->len; k++)
			again = again || strcmp(g_ptr_array_index(codes, k), code) == 0;
		if (code[0] != '\0' && !again)
			g_ptr_array_add(codes, g_steal_pointer(&code));
	}
	g_ptr_array_add(codes, NULL);
	return (gchar **)g_ptr_array_free(codes, FALSE);
}

static gboolean
offered(const gchar *code)
{
	const gchar *const *choices = axis_region_language_choices();
	guint i;

	for (i = 0; choices[i] != NULL; i++) {
		if (strcmp(choices[i], code) == 0)
			return TRUE;
	}
	return FALSE;
}

HtmxNode *
axis_web_languages_rows(
	const gchar        *name,
	const gchar        *id,
	const gchar *const *chosen,
	guint               max,
	gboolean            first_required,
	const gchar        *described_by
){
	HtmxDiv *rows = htmx_div_new();
	const gchar *const *choices = axis_region_language_choices();
	guint n_chosen = chosen != NULL ? g_strv_length((gchar **)chosen) : 0;
	guint n = axis_web_languages_row_count(n_chosen, max);
	guint row;

	htmx_element_add_class(HTMX_ELEMENT(rows), "language-rows");
	for (row = 0; row < n; row++) {
		HtmxDiv *field = htmx_div_new();
		g_autofree gchar *row_id = row == 0 ? g_strdup(id) : g_strdup_printf("%s-%u", id, row + 1);
		g_autofree gchar *row_name = g_strdup_printf("%s.%u", name, row + 1);
		g_autofree gchar *words = g_strdup_printf("%s language", ordinals[row]);
		HtmxLabel *label = htmx_label_new_for(row_id);
		HtmxSelect *select = htmx_select_new_with_name(row_name);
		const gchar *code = row < n_chosen ? chosen[row] : NULL;
		gboolean known = code != NULL && offered(code);
		guint i;

		htmx_element_add_class(HTMX_ELEMENT(field), "field");
		htmx_element_add_class(HTMX_ELEMENT(field), "language-row");
		htmx_node_set_text_content(HTMX_NODE(label), words);
		htmx_element_set_id(HTMX_ELEMENT(select), row_id);
		if (described_by != NULL)
			htmx_element_set_attribute(HTMX_ELEMENT(select), "aria-describedby", described_by);
		if (row == 0 && first_required) {
			htmx_element_set_attribute(HTMX_ELEMENT(select), "required", "required");
			add(select, htmx_option_new_with_value("", "Choose a language"));
		} else {
			HtmxOption *none = htmx_option_new_with_value("", "None");

			htmx_option_set_selected(none, code == NULL);
			add(select, none);
		}
		for (i = 0; choices[i] != NULL; i++) {
			HtmxOption *option = htmx_option_new_with_value(choices[i], axis_region_language_name(choices[i]));

			htmx_option_set_selected(option, code != NULL && strcmp(code, choices[i]) == 0);
			add(select, option);
		}
		if (code != NULL && !known) {
			/* Stored, and not a language Axis names: kept, as its code. */
			const gchar *name_of = axis_region_language_name(code);
			HtmxOption *option = htmx_option_new_with_value(code, name_of != NULL ? name_of : code);

			htmx_option_set_selected(option, TRUE);
			add(select, option);
		}
		add(field, label);
		add(field, select);
		add(rows, field);
	}
	return HTMX_NODE(rows);
}

gboolean
axis_web_languages_read(
	const gchar         *name,
	const gchar *const  *stored,
	AxisWebLanguagesGet  get,
	gpointer             user_data,
	gchar             ***codes,
	gchar              **reason
){
	GPtrArray *taken = g_ptr_array_new_with_free_func(g_free);
	gboolean any = FALSE;
	guint row;

	*codes = NULL;
	*reason = NULL;
	for (row = 1; row <= AXIS_WEB_LANGUAGES_MAX_ROWS; row++) {
		g_autofree gchar *field = g_strdup_printf("%s.%u", name, row);
		const gchar *value = get(field, user_data);
		g_autofree gchar *copy = value != NULL ? g_strdup(value) : NULL;
		g_autofree gchar *code = NULL;
		guint k;
		gboolean again = FALSE;

		if (value == NULL)
			continue;
		any = TRUE;
		code = g_ascii_strdown(g_strstrip(copy), -1);
		if (code[0] == '\0')
			continue;
		if (!offered(code) && (stored == NULL || !g_strv_contains(stored, code))) {
			if (*reason == NULL)
				*reason = g_strdup("holds a language that is not in the list; choose a language from it");
			continue;
		}
		for (k = 0; k < taken->len; k++)
			again = again || strcmp(g_ptr_array_index(taken, k), code) == 0;
		if (!again)
			g_ptr_array_add(taken, g_steal_pointer(&code));
	}
	g_ptr_array_add(taken, NULL);
	*codes = (gchar **)g_ptr_array_free(taken, FALSE);
	if (!any) {
		g_clear_pointer(codes, g_strfreev);
		return FALSE;
	}
	return TRUE;
}
