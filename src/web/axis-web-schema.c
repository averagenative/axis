/*
 * axis-web-schema.c - what the schema check at start found, for an
 * administrator: the page /admin/schema and its notice
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "web/axis-web-schema.h"

#include "web/axis-web-attention.h"

typedef struct
{
	const AxisDbSchemaReport *report;	/* (nullable) */
	gint64                    started_s;
} Schema;

static void
add(
	gpointer parent,
	gpointer child
){
	htmx_node_add_child(HTMX_NODE(parent), HTMX_NODE(child));
	g_object_unref(child);
}

static HtmxNode *
paragraph(const gchar *text)
{
	HtmxP *p = htmx_p_new();

	htmx_node_set_text_content(HTMX_NODE(p), text);
	return HTMX_NODE(p);
}

static HtmxNode *
card(const gchar *heading)
{
	HtmxSection *section = htmx_section_new();
	HtmxHeading *title = htmx_h2_new();

	htmx_element_add_class(HTMX_ELEMENT(section), "card");
	htmx_node_set_text_content(HTMX_NODE(title), heading);
	add(section, title);
	return HTMX_NODE(section);
}

/* Each sentence, with a capital and a full stop. */
static HtmxNode *
sentences(GPtrArray *lines)
{
	HtmxUl *list = htmx_ul_new();
	guint i;

	for (i = 0; i < lines->len; i++) {
		const gchar *line = g_ptr_array_index(lines, i);
		g_autofree gchar *text = g_strdup_printf("%c%s.", g_ascii_toupper(line[0]), line + 1);

		add(list, htmx_li_new_with_text(text));
	}
	return HTMX_NODE(list);
}

static HtmxResponse *
handle_page(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	const Schema *self = user_data;
	const AxisDbSchemaReport *report = self->report;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxHeading *title = htmx_h1_new();
	HtmxNode *found;

	htmx_node_set_text_content(HTMX_NODE(title), "Database schema");
	add(content, title);
	add(content, axis_web_page_intro("At each start, after the migrations, Axis compares its database's tables, "
		"columns, keys, indexes, triggers and functions with what its migrations make. This is what the check at "
		"the last start found."));

	found = card("What the check found");
	if (report == NULL) {
		add(found, paragraph("No check was made at this start."));
	} else if (report->not_run != NULL) {
		g_autofree gchar *text = g_strdup_printf("The check could not be made, so nothing is held back for it: %s.",
			report->not_run);

		add(found, paragraph(text));
	} else if (report->differences->len == 0) {
		g_autofree gchar *text = g_strdup_printf("The database has every object the migrations make, as they make "
			"it: %u objects checked in %.0f ms.", report->checked, report->ms);

		add(found, paragraph(text));
	} else {
		g_autofree gchar *text = g_strdup_printf("%u object%s differ%s from what the migrations make (%u objects "
			"checked in %.0f ms). %s", report->differences->len, report->differences->len == 1 ? "" : "s",
			report->differences->len == 1 ? "s" : "", report->checked, report->ms,
			axis_db_schema_report_blocks(report) ?
			"Axis serves and works, but its readiness check (/readyz) answers \"" AXIS_DB_SCHEMA_NOT_READY "\", "
			"so a container platform sends it no traffic." :
			"The schema check is set to warn (database.schema_check), so Axis reports ready all the same.");

		add(found, paragraph(text));
		add(found, sentences(report->differences));
	}
	add(content, found);

	if (report != NULL && report->differences->len > 0) {
		HtmxNode *what = card("What to do");

		add(what, paragraph("Mend each difference in the database: restore it from a backup taken before the "
			"change, or make the object again as the migration in data/migrations makes it. Then restart Axis; the "
			"check runs again at start. The deployment guide, deploy/README.md, says more under \"The schema "
			"check\"."));
		add(what, paragraph("If you changed the schema knowingly, set schema_check to warn in the [database] "
			"section of the configuration file, or AXIS_DATABASE_SCHEMA_CHECK=warn in the environment, and "
			"restart Axis: it then logs and shows the differences and reports ready all the same."));
		add(content, what);
	}
	if (report != NULL && report->notes->len > 0) {
		HtmxNode *alone = card("Left alone");

		add(alone, paragraph("Objects in Axis's schema that its migrations do not make, such as a table or an index "
			"of your own. They change nothing Axis does, and the check leaves them alone."));
		add(alone, sentences(report->notes));
		add(content, alone);
	}

	return axis_web_page_respond(request, "Database schema", HTMX_NODE(content));
}

/* Read from the report alone: no statement. */
static gboolean
attention_source(
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	gpointer                     user_data,
	GError                     **error
){
	const Schema *self = user_data;
	const AxisDbSchemaReport *report = self->report;
	AxisAttentionItem *item;
	g_autofree gchar *text = NULL;

	if (report == NULL)
		return TRUE;
	if (report->not_run != NULL) {
		item = axis_attention_item_new("database.schema", "", AXIS_ATTENTION_LOOK, 1, self->started_s);
		axis_attention_item_say(item, "The schema check at start could not be made, so Axis cannot say whether its "
			"database is as its migrations make it.", NULL, NULL);
	} else if (report->differences->len > 0) {
		guint n = report->differences->len;

		item = axis_attention_item_new("database.schema", "", axis_db_schema_report_blocks(report) ?
			AXIS_ATTENTION_BROKEN : AXIS_ATTENTION_LOOK, n, self->started_s);
		text = g_strdup_printf("The database differs from what Axis's migrations make in %u place%s, %s", n,
			n == 1 ? "" : "s", axis_db_schema_report_blocks(report) ?
			"so Axis reports itself not ready to a container platform." :
			"and the schema check is set to warn.");
		axis_attention_item_say(item, text, NULL, NULL);
	} else {
		return TRUE;
	}
	axis_attention_item_link(item, AXIS_WEB_SCHEMA_PATH, "Open Database schema");
	item->since_us = self->started_s * G_USEC_PER_SEC;
	g_ptr_array_add(items, item);
	return TRUE;
}

void
axis_web_schema_register(
	AxisWeb                  *web,
	const AxisDbSchemaReport *report,
	gint64                    started_s
){
	Schema *self;

	g_return_if_fail(web != NULL);

	self = g_new0(Schema, 1);
	self->report = report;
	self->started_s = started_s;
	axis_web_keep(web, self, g_free);
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_WEB_SCHEMA_PATH, AXIS_WEB_ROUTE_ADMIN, handle_page, self);
	axis_web_add_attention_source(web, "the schema check", attention_source, self);
}
