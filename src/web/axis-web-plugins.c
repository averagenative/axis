/*
 * axis-web-plugins.c - the Plugins pages
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Everything that calls a plugin or the database runs on a worker thread and
 * is answered from the main loop.  What a plugin says of itself is text, put
 * into the page as text.
 */

#include "web/axis-web-plugins.h"

#include <string.h>

#include <htmx-glib.h>

#include "web/axis-web.h"
#include "web/axis-web-attention.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-notice.h"
#include "web/axis-web-notify.h"
#include "web/axis-web-place.h"
#include "web/axis-web-settings-private.h"
#include "web/axis-web-table.h"
#include "web/axis-web-action-row.h"
#include "plugin/axis-plugin-thread.h"

#define ADD axis_web_settings_add

#define PAGE        "/admin/plugins"
#define MAX_PENDING 8
/* Of their own, so that neither keeps an administrator from the pages that
 * stop a plugin. */
#define MAX_PUBLIC  2
#define MAX_TESTS   2
#define STOP_MS     5000
#define ROWS        50

struct _AxisWebPlugins
{
	AxisPluginManager *manager;
	AxisDbPool        *pool;
	AxisWebNotify     *notify;  /* the page Notices */
	guint              pending;
	guint              public_pending;
	guint              tests_pending;
	gboolean           stopping;
};

typedef enum
{
	ACTION_LIST,
	ACTION_SHOW,
	ACTION_PUBLIC,
	ACTION_RESCAN,
	ACTION_ENABLE,
	ACTION_DISABLE,
	ACTION_RETRY,
	ACTION_RECOMPILE,
	ACTION_SETTINGS,
	ACTION_CLEAR,
	ACTION_TEST,
	ACTION_RELEASE,
	ACTION_AGAIN
} Action;

typedef struct
{
	AxisWebPlugins *owner;
	HtmxRequest    *request;
	HtmxResponse   *deferred;
	Action          action;
	gchar          *id;
	gchar          *extra;  /* a hash, a key, an event or a number */
	gchar          *user;
	GPtrArray      *names;  /* settings submitted */
	GPtrArray      *values;
	/* What was found. */
	GPtrArray      *list;
	AxisPluginView *view;
	AxisDbResult   *holds;
	AxisDbResult   *deliveries;
	AxisDbResult   *runs;
	GPtrArray      *blocks;
	gchar          *text;
	gboolean        took;   /* a test: the plugin took the event */
	GError         *error;
} Work;

static void
work_free(Work *work)
{
	g_clear_object(&work->request);
	g_clear_object(&work->deferred);
	g_free(work->id);
	g_free(work->extra);
	g_free(work->user);
	g_free(work->text);
	g_clear_pointer(&work->names, g_ptr_array_unref);
	g_clear_pointer(&work->values, g_ptr_array_unref);
	g_clear_pointer(&work->list, g_ptr_array_unref);
	g_clear_pointer(&work->blocks, g_ptr_array_unref);
	axis_plugin_view_free(work->view);
	axis_db_result_free(work->holds);
	axis_db_result_free(work->deliveries);
	axis_db_result_free(work->runs);
	g_clear_error(&work->error);
	g_free(work);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Work, work_free)

/* ── On a worker thread ─────────────────────────────────────────── */

static void
read_list(Work *work)
{
	work->list = axis_plugin_manager_list(work->owner->manager);
	(void)axis_db_pool_exec(work->owner->pool, "SELECT id, hook, label, reason, to_char(created_at, 'YYYY-MM-DD HH24:MI')"
		" FROM plugin_hold WHERE released_at IS NULL ORDER BY id DESC LIMIT " G_STRINGIFY(ROWS), 0, NULL, &work->holds,
		NULL);
}

static void
read_one(Work *work)
{
	const gchar *params[1];

	work->view = axis_plugin_manager_get(work->owner->manager, work->id);
	if (work->view == NULL)
		return;
	params[0] = work->id;
	(void)axis_db_pool_exec(work->owner->pool, "SELECT d.id, e.event, d.state, d.attempts, coalesce(d.result_text, ''),"
		" to_char(e.created_at, 'YYYY-MM-DD HH24:MI:SS') FROM plugin_delivery d JOIN plugin_event e ON e.id = d.event_id"
		" WHERE d.plugin_id = $1 ORDER BY d.id DESC LIMIT " G_STRINGIFY(ROWS), 1, params, &work->deliveries, NULL);
	(void)axis_db_pool_exec(work->owner->pool, "SELECT event, what, result, elapsed_ms, left(output, 2000),"
		" to_char(started_at, 'YYYY-MM-DD HH24:MI:SS') FROM plugin_run WHERE plugin_id = $1 ORDER BY id DESC LIMIT 20", 1,
		params, &work->runs, NULL);
}

static void
work_run(Work *work)
{
	AxisPluginManager *manager = work->owner->manager;
	const gchar *params[2];

	switch (work->action) {
	case ACTION_RESCAN:
		axis_plugin_manager_rescan(manager);
		break;
	case ACTION_ENABLE:
		(void)axis_plugin_manager_enable(manager, work->id, work->extra, work->user, &work->error);
		break;
	case ACTION_DISABLE:
		(void)axis_plugin_manager_disable(manager, work->id, &work->error);
		break;
	case ACTION_RETRY:
	case ACTION_RECOMPILE:
		(void)axis_plugin_manager_retry(manager, work->id, work->action == ACTION_RECOMPILE, &work->error);
		break;
	case ACTION_SETTINGS:
		(void)axis_plugin_manager_set_settings(manager, work->id, (const gchar *const *)work->names->pdata,
			(const gchar *const *)work->values->pdata, &work->error);
		break;
	case ACTION_CLEAR:
		(void)axis_plugin_manager_clear_secret(manager, work->id, work->extra, &work->error);
		break;
	case ACTION_TEST:
		(void)axis_plugin_manager_test_to(manager, work->id, work->extra, NULL, &work->took, &work->text,
			&work->error);
		break;
	case ACTION_RELEASE:
		params[0] = work->extra;
		params[1] = work->user;
		(void)axis_db_pool_exec(work->owner->pool, "UPDATE plugin_hold SET released_at = now(), released_by = left($2, 200)"
			" WHERE id = $1::bigint AND released_at IS NULL", 2, params, NULL, &work->error);
		break;
	case ACTION_AGAIN:
		params[0] = work->extra;
		params[1] = work->id;
		(void)axis_db_pool_exec(work->owner->pool, "UPDATE plugin_delivery SET state = 'waiting', attempts = 0,"
			" finished_at = NULL, run_at = now() WHERE id = $1::bigint AND plugin_id = $2 AND state = 'parked'", 2, params,
			NULL, &work->error);
		break;
	case ACTION_PUBLIC:
		work->blocks = axis_plugin_blocks(work->id, work->id, work->user);
		return;
	case ACTION_LIST:
	case ACTION_SHOW:
	default:
		break;
	}
	/* What a page shows: after a failure, or a test's words. */
	if (work->action == ACTION_LIST || (work->id == NULL && work->error != NULL))
		read_list(work);
	else if (work->action == ACTION_SHOW || work->action == ACTION_TEST || work->error != NULL)
		read_one(work);
}

/* ── Pages ──────────────────────────────────────────────────────── */

static HtmxNode *
paragraph(
	const gchar *css_class,
	const gchar *text
){
	HtmxP *p = htmx_p_new();

	if (css_class != NULL)
		htmx_element_add_class(HTMX_ELEMENT(p), css_class);
	htmx_node_set_text_content(HTMX_NODE(p), text);
	return HTMX_NODE(p);
}

static HtmxNode *
cell(const gchar *text)
{
	return HTMX_NODE(htmx_td_new_with_text(text != NULL ? text : ""));
}

const gchar *
axis_web_plugins_state_words(AxisPluginState state)
{
	switch (state) {
	case AXIS_PLUGIN_ACTIVE:      return "On";
	case AXIS_PLUGIN_NOT_STARTED: return "Not started";
	case AXIS_PLUGIN_FAULTED:     return "Faulted";
	case AXIS_PLUGIN_QUARANTINED: return "In quarantine";
	case AXIS_PLUGIN_CHANGED:     return "File changed";
	case AXIS_PLUGIN_BROKEN:      return "Cannot be loaded";
	case AXIS_PLUGIN_MISSING:     return "File gone";
	default:                      return "Off";
	}
}

static HtmxNode *
state_badge(const AxisPluginView *view)
{
	HtmxSpan *badge = htmx_span_new();

	htmx_element_add_class(HTMX_ELEMENT(badge), "badge");
	if (view->state == AXIS_PLUGIN_ACTIVE)
		htmx_element_add_class(HTMX_ELEMENT(badge), "badge-running");
	else if (view->state != AXIS_PLUGIN_OFF)
		htmx_element_add_class(HTMX_ELEMENT(badge), "badge-failed");
	htmx_node_set_text_content(HTMX_NODE(badge), axis_web_plugins_state_words(view->state));
	return HTMX_NODE(badge);
}

static HtmxNode *
button_form(
	HtmxRequest *request,
	const gchar *action,
	const gchar *label,
	const gchar *css_class
){
	HtmxNode *form = axis_web_auth_post_form(request, action);

	htmx_element_add_class(HTMX_ELEMENT(form), "inline-form");
	axis_web_auth_add(form, axis_web_auth_button(label, css_class));
	return form;
}

static HtmxNode *
link_to(
	const gchar *path,
	const gchar *text
){
	HtmxA *a = htmx_a_new_with_href(path);

	htmx_node_set_text_content(HTMX_NODE(a), text);
	return HTMX_NODE(a);
}

static HtmxDiv *
page_begin(
	const gchar *title,
	const gchar *intro
){
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxHeading *heading = htmx_h1_new();

	htmx_node_set_text_content(HTMX_NODE(heading), title);
	ADD(content, heading);
	axis_web_auth_add(content, axis_web_page_intro(intro));
	return g_steal_pointer(&content);
}

#define INTRO "Plugins are programs of other people or your own that run inside Axis. Each is off until you switch it on, " \
	"and one that crashes is switched off."

static HtmxResponse *
respond(
	HtmxRequest *request,
	const gchar *title,
	HtmxDiv     *made,
	guint        status
){
	g_autoptr(HtmxDiv) content = made; /* (transfer full) */
	HtmxResponse *response = axis_web_page_respond(request, title, HTMX_NODE(content));

	htmx_response_set_status(response, status);
	return response;
}

static HtmxResponse *
off_page(HtmxRequest *request)
{
	g_autoptr(HtmxDiv) content = page_begin("Plugins", INTRO);
	HtmxNode *card = axis_web_settings_card("Plugins are off");

	ADD(card, paragraph(NULL, "No plugin is loaded, and nothing of them runs. To turn them on, set AXIS_PLUGINS_ENABLED=true "
		"(plugins.enabled in the configuration file) where Axis is started, and restart it. Each plugin is then still "
		"off until you switch it on here."));
	axis_web_auth_add(content, card);
	return respond(request, "Plugins", g_steal_pointer(&content), 200);
}

static const gchar *
done_words(const gchar *key)
{
	if (g_strcmp0(key, "enabled") == 0)
		return "The plugin was switched on.";
	if (g_strcmp0(key, "disabled") == 0)
		return "The plugin was switched off. Its settings are kept.";
	if (g_strcmp0(key, "saved") == 0)
		return "The settings were saved.";
	if (g_strcmp0(key, "cleared") == 0)
		return "The stored value was removed.";
	if (g_strcmp0(key, "retried") == 0)
		return "The plugin was tried again.";
	if (g_strcmp0(key, "looked") == 0)
		return "The folders were read again.";
	if (g_strcmp0(key, "released") == 0)
		return "It is no longer held.";
	if (g_strcmp0(key, "again") == 0)
		return "The event is delivered again.";
	return NULL;
}

static HtmxNode *
holds_card(
	HtmxRequest  *request,
	AxisDbResult *holds
){
	static const AxisWebColumn columns[] = {
		{ "What", AXIS_WEB_COL_NAME },
		{ "Why", AXIS_WEB_COL_WIDE },
		{ "Since", AXIS_WEB_COL_DATE },
		{ "", AXIS_WEB_COL_CONTROLS },
		{ NULL, 0 }
	};
	HtmxNode *card = axis_web_settings_card("Held for you");
	HtmxNode *table = axis_web_table_new("plugin-holds", columns);
	HtmxTbody *body = htmx_tbody_new();
	guint i;

	ADD(card, paragraph("help", "A plugin that may say no to each of these could not be asked, so Axis did nothing. Release "
		"one to let Axis go on with it the next time it comes to it."));
	for (i = 0; i < axis_db_result_get_n_rows(holds); i++) {
		g_autofree gchar *action = g_strdup_printf("/admin/plugin-holds/%s/release", axis_db_result_get_text(holds, i, 0));
		const AxisPluginHookInfo *hook = axis_plugin_catalogue_hook(axis_db_result_get_text(holds, i, 1));
		g_autofree gchar *why = g_strdup_printf("%s: %s", hook != NULL ? hook->label : "",
			axis_db_result_get_text(holds, i, 3));
		HtmxTr *row = htmx_tr_new();
		HtmxTd *controls = htmx_td_new();

		ADD(row, cell(axis_db_result_get_text(holds, i, 2)));
		ADD(row, cell(why));
		ADD(row, cell(axis_db_result_get_text(holds, i, 4)));
		ADD(controls, button_form(request, action, "Release", NULL));
		ADD(row, controls);
		ADD(body, row);
	}
	ADD(table, body);
	ADD(card, table);
	return card;
}

static HtmxResponse *
list_page(
	Work        *work,
	const gchar *problem,
	guint        status
){
	static const AxisWebColumn columns[] = {
		{ "Plugin", AXIS_WEB_COL_NAME },
		{ "What it does", AXIS_WEB_COL_WIDE },
		{ "File", AXIS_WEB_COL_CODE },
		{ "State", AXIS_WEB_COL_STATE },
		{ NULL, 0 }
	};
	g_autoptr(HtmxDiv) content = page_begin("Plugins", INTRO);
	g_autofree gchar *folder_problem = axis_plugin_manager_get_dir_problem(work->owner->manager);
	HtmxNode *card = axis_web_settings_card("Plugins found");
	g_autoptr(HtmxNode) table = axis_web_table_new("plugins", columns);
	HtmxTbody *body = htmx_tbody_new();
	const gchar *done = done_words(htmx_request_get_query_param(work->request, "done"));
	guint i;

	if (problem != NULL)
		axis_web_auth_add(content, axis_web_auth_notice(TRUE, problem));
	else if (done != NULL)
		axis_web_auth_add(content, axis_web_auth_notice(FALSE, done));
	if (work->holds != NULL && axis_db_result_get_n_rows(work->holds) > 0)
		axis_web_auth_add(content, holds_card(work->request, work->holds));
	for (i = 0; i < work->list->len; i++) {
		const AxisPluginView *view = g_ptr_array_index(work->list, i);
		g_autofree gchar *path = g_strdup_printf(PAGE "/%s", view->id);
		HtmxTr *row = htmx_tr_new();
		HtmxTd *name = htmx_td_new();
		HtmxTd *state = htmx_td_new();

		ADD(name, link_to(path, view->name));
		ADD(row, name);
		ADD(row, cell(view->text != NULL && view->state != AXIS_PLUGIN_ACTIVE ? view->text : view->description));
		ADD(row, cell(view->file));
		ADD(state, state_badge(view));
		ADD(row, state);
		ADD(body, row);
	}
	ADD(table, body);
	if (work->list->len > 0)
		axis_web_auth_add(card, g_steal_pointer(&table));
	else
		ADD(card, paragraph(NULL, "No plugin was found."));
	if (folder_problem != NULL) {
		g_autofree gchar *words = g_strdup_printf("The plugin folder was not read: %s.", folder_problem);

		ADD(card, paragraph("notice", words));
	}
	ADD(card, button_form(work->request, PAGE "/rescan", "Read the folders again", NULL));
	axis_web_auth_add(content, card);
	return respond(work->request, "Plugins", g_steal_pointer(&content), status);
}

static void
add_option(
	HtmxSelect  *select,
	const gchar *value,
	const gchar *label,
	const gchar *now
){
	HtmxOption *option = htmx_option_new_with_value(value, label);

	htmx_option_set_selected(option, g_strcmp0(value, now) == 0);
	ADD(select, option);
}

static gboolean
line_in(
	const gchar *text,
	const gchar *line
){
	g_auto(GStrv) lines = g_strsplit(text != NULL ? text : "", "\n", -1);
	guint i;

	for (i = 0; lines[i] != NULL; i++) {
		g_strstrip(lines[i]);
		if (strcmp(lines[i], line) == 0)
			return TRUE;
	}
	return FALSE;
}

static HtmxNode *
events_field(
	const AxisPluginSetting *s,
	const gchar             *value
){
	HtmxFieldset *field = htmx_fieldset_new();
	HtmxLegend *legend = htmx_legend_new();
	const AxisPluginEventInfo *events;
	guint n;
	guint i;

	events = axis_plugin_catalogue_events(&n);
	htmx_element_add_class(HTMX_ELEMENT(field), "field");
	htmx_node_set_text_content(HTMX_NODE(legend), s->label);
	ADD(field, legend);
	if (*s->help != '\0')
		ADD(field, paragraph("help", s->help));
	{
		g_autofree gchar *shown = g_strconcat(s->key, ":shown", NULL);

		axis_web_auth_add(field, axis_web_auth_hidden(shown, "yes"));
	}
	for (i = 0; i < n; i++) {
		g_autofree gchar *name = g_strdup_printf("%s:%s", s->key, events[i].name);
		g_autofree gchar *id = g_strdup_printf("plugin-%s-%u", s->key, i);
		g_autofree gchar *words = g_strdup_printf("%s (%s)", events[i].label, events[i].name);
		HtmxDiv *line = htmx_div_new();
		HtmxInput *input = htmx_input_new(HTMX_INPUT_CHECKBOX);
		HtmxLabel *label = htmx_label_new_for(id);

		htmx_input_set_name(input, name);
		htmx_input_set_value(input, "yes");
		htmx_element_set_id(HTMX_ELEMENT(input), id);
		if (line_in(value, events[i].name))
			htmx_element_set_attribute(HTMX_ELEMENT(input), "checked", "checked");
		htmx_node_set_text_content(HTMX_NODE(label), words);
		htmx_element_add_class(HTMX_ELEMENT(line), "field-check");
		ADD(line, input);
		ADD(line, label);
		ADD(field, line);
	}
	return HTMX_NODE(field);
}

static HtmxNode *
setting_field(
	const AxisPluginView *view,
	guint                 index,
	const gchar          *submitted
){
	const AxisPluginSetting *s = &view->settings[index];
	const gchar *value = submitted != NULL ? submitted : view->values[index] != NULL ? view->values[index] : "";
	g_autofree gchar *id = g_strdup_printf("plugin-%s", s->key);
	HtmxDiv *field;
	HtmxLabel *label;
	HtmxNode *control;
	guint i;

	if (s->type == AXIS_PLUGIN_SETTING_EVENTS)
		return events_field(s, value);
	field = htmx_div_new();
	label = htmx_label_new_for(id);
	htmx_element_add_class(HTMX_ELEMENT(field), "field");
	htmx_element_add_class(HTMX_ELEMENT(field), "setting");
	htmx_node_set_text_content(HTMX_NODE(label), s->label);
	ADD(field, label);
	switch (s->type) {
	case AXIS_PLUGIN_SETTING_BOOLEAN:
	case AXIS_PLUGIN_SETTING_CHOICE:
	case AXIS_PLUGIN_SETTING_SCRIPT: {
		HtmxSelect *select = htmx_select_new_with_name(s->key);

		if (s->type == AXIS_PLUGIN_SETTING_BOOLEAN) {
			add_option(select, "true", "On", value);
			add_option(select, "false", "Off", value);
		} else if (s->type == AXIS_PLUGIN_SETTING_CHOICE) {
			g_auto(GStrv) choices = g_strsplit(s->choices, "|", -1);

			for (i = 0; choices[i] != NULL; i++)
				add_option(select, choices[i], choices[i], value);
		} else {
			add_option(select, "", "None", value);
			for (i = 0; view->scripts[i] != NULL; i++)
				add_option(select, view->scripts[i], view->scripts[i], value);
		}
		control = HTMX_NODE(select);
		break;
	}
	case AXIS_PLUGIN_SETTING_LINES:
	case AXIS_PLUGIN_SETTING_HOOKS: {
		HtmxTextarea *area = htmx_textarea_new_with_name(s->key);

		htmx_textarea_set_rows(area, 8);
		htmx_node_set_text_content(HTMX_NODE(area), value);
		control = HTMX_NODE(area);
		break;
	}
	default: {
		gboolean secret = s->type == AXIS_PLUGIN_SETTING_SECRET;
		HtmxInput *input = htmx_input_new(secret ? HTMX_INPUT_PASSWORD : HTMX_INPUT_TEXT);

		htmx_input_set_name(input, s->key);
		htmx_element_set_attribute(HTMX_ELEMENT(input), "autocomplete", secret ? "new-password" : "off");
		if (!secret)
			htmx_input_set_value(input, value);
		control = HTMX_NODE(input);
		break;
	}
	}
	htmx_element_set_id(HTMX_ELEMENT(control), id);
	ADD(field, control);
	if (*s->help != '\0')
		ADD(field, paragraph("help", s->help));
	if (s->type == AXIS_PLUGIN_SETTING_SECRET)
		ADD(field, paragraph("setting-meta", view->is_set[index] ?
			"A value is stored. Type a new one to replace it; leave this empty to keep it." : "No value is stored."));
	return HTMX_NODE(field);
}

static HtmxNode *
settings_card(
	Work                 *work,
	const AxisPluginView *view
){
	HtmxNode *card = axis_web_settings_card("Settings");
	g_autofree gchar *action = g_strdup_printf(PAGE "/%s/settings", view->id);
	HtmxNode *form = axis_web_auth_post_form(work->request, action);
	guint i;
	guint k;

	for (i = 0; i < view->n_settings; i++) {
		const gchar *submitted = NULL;

		for (k = 0; work->names != NULL && k + 1 < work->names->len; k++) {
			if (strcmp(g_ptr_array_index(work->names, k), view->settings[i].key) == 0 &&
			    view->settings[i].type != AXIS_PLUGIN_SETTING_SECRET)
				submitted = g_ptr_array_index(work->values, k);
		}
		ADD(form, setting_field(view, i, submitted));
	}
	axis_web_auth_add(form, axis_web_auth_button("Save", NULL));
	ADD(card, form);
	for (i = 0; i < view->n_settings; i++) {
		if (view->settings[i].type == AXIS_PLUGIN_SETTING_SECRET && view->is_set[i]) {
			g_autofree gchar *clear = g_strdup_printf(PAGE "/%s/clear", view->id);
			g_autofree gchar *words = g_strdup_printf("Remove the stored value of \"%s\"", view->settings[i].label);
			HtmxNode *remove = axis_web_auth_post_form(work->request, clear);

			htmx_element_add_class(HTMX_ELEMENT(remove), "inline-form");
			axis_web_auth_add(remove, axis_web_auth_hidden("key", view->settings[i].key));
			/* It cannot be undone: drawn as what deletes. */
			axis_web_auth_add(remove, axis_web_auth_button(words, "button-danger"));
			ADD(card, remove);
		}
	}
	return card;
}

static void
fact(
	HtmxDl      *list,
	const gchar *term,
	const gchar *text
){
	HtmxDt *dt;
	HtmxDd *dd;

	if (text == NULL || *text == '\0')
		return;
	dt = htmx_dt_new();
	dd = htmx_dd_new();
	htmx_node_set_text_content(HTMX_NODE(dt), term);
	htmx_node_set_text_content(HTMX_NODE(dd), text);
	ADD(list, dt);
	ADD(list, dd);
}

static HtmxNode *
deliveries_card(
	Work                 *work,
	const AxisPluginView *view
){
	static const AxisWebColumn columns[] = {
		{ "Event", AXIS_WEB_COL_NAME },
		{ "When", AXIS_WEB_COL_DATE },
		{ "State", AXIS_WEB_COL_STATE },
		{ "Tries", AXIS_WEB_COL_COUNT },
		{ "What it said", AXIS_WEB_COL_WIDE },
		{ "", AXIS_WEB_COL_CONTROLS },
		{ NULL, 0 }
	};
	HtmxNode *card = axis_web_settings_card("Events");
	HtmxNode *table = axis_web_table_new("plugin-events", columns);
	HtmxTbody *body = htmx_tbody_new();
	guint i;

	for (i = 0; i < axis_db_result_get_n_rows(work->deliveries); i++) {
		const gchar *state = axis_db_result_get_text(work->deliveries, i, 2);
		HtmxTr *row = htmx_tr_new();
		HtmxTd *controls = htmx_td_new();

		ADD(row, cell(axis_db_result_get_text(work->deliveries, i, 1)));
		ADD(row, cell(axis_db_result_get_text(work->deliveries, i, 5)));
		ADD(row, cell(strcmp(state, "done") == 0 ? "Delivered" : strcmp(state, "parked") == 0 ? "Given up" : "Waiting"));
		ADD(row, cell(axis_db_result_get_text(work->deliveries, i, 3)));
		ADD(row, cell(axis_db_result_get_text(work->deliveries, i, 4)));
		if (strcmp(state, "parked") == 0) {
			g_autofree gchar *action = g_strdup_printf(PAGE "/%s/deliveries/%s", view->id,
				axis_db_result_get_text(work->deliveries, i, 0));

			ADD(controls, button_form(work->request, action, "Deliver again", NULL));
		}
		ADD(row, controls);
		ADD(body, row);
	}
	ADD(table, body);
	ADD(card, table);
	return card;
}

static HtmxNode *
runs_card(Work *work)
{
	static const AxisWebColumn columns[] = {
		{ "Script", AXIS_WEB_COL_NAME },
		{ "Event", AXIS_WEB_COL_TEXT },
		{ "When", AXIS_WEB_COL_DATE },
		{ "Result", AXIS_WEB_COL_TEXT },
		{ "Output", AXIS_WEB_COL_WIDE },
		{ NULL, 0 }
	};
	HtmxNode *card = axis_web_settings_card("Scripts that ran");
	HtmxNode *table = axis_web_table_new("plugin-runs", columns);
	HtmxTbody *body = htmx_tbody_new();
	guint i;

	for (i = 0; i < axis_db_result_get_n_rows(work->runs); i++) {
		g_autofree gchar *result = g_strdup_printf("%s (%s ms)", axis_db_result_get_text(work->runs, i, 2),
			axis_db_result_get_text(work->runs, i, 3));
		HtmxTr *row = htmx_tr_new();

		ADD(row, cell(axis_db_result_get_text(work->runs, i, 1)));
		ADD(row, cell(axis_db_result_get_text(work->runs, i, 0)));
		ADD(row, cell(axis_db_result_get_text(work->runs, i, 5)));
		ADD(row, cell(result));
		ADD(row, cell(axis_db_result_get_text(work->runs, i, 4)));
		ADD(body, row);
	}
	ADD(table, body);
	ADD(card, table);
	return card;
}

static HtmxNode *
test_card(
	Work                 *work,
	const AxisPluginView *view
){
	HtmxNode *card = axis_web_settings_card("Test");
	g_autofree gchar *action = g_strdup_printf(PAGE "/%s/test", view->id);
	HtmxNode *form = axis_web_auth_post_form(work->request, action);
	HtmxSelect *select = htmx_select_new_with_name("event");
	HtmxLabel *label = htmx_label_new_for("plugin-test-event");
	const AxisPluginEventInfo *events;
	gboolean all = g_strv_contains((const gchar *const *)view->events, "*");
	guint n;
	guint i;

	events = axis_plugin_catalogue_events(&n);
	ADD(card, paragraph("help", "Sends the plugin a made-up event now. Nothing of your library is touched by Axis; what the "
		"plugin or its script does with it is its own."));
	htmx_element_set_id(HTMX_ELEMENT(select), "plugin-test-event");
	for (i = 0; i < n; i++) {
		if (all || g_strv_contains((const gchar *const *)view->events, events[i].name))
			add_option(select, events[i].name, events[i].label, work->extra);
	}
	htmx_node_set_text_content(HTMX_NODE(label), "Event");
	ADD(form, label);
	ADD(form, select);
	axis_web_auth_add(form, axis_web_auth_button("Send a test event", NULL));
	ADD(card, form);
	return card;
}

static HtmxResponse *
show_page(
	Work        *work,
	const gchar *problem,
	guint        status
){
	const AxisPluginView *view = work->view;
	g_autoptr(HtmxDiv) content = NULL;
	HtmxNode *card;
	HtmxDl *facts = htmx_dl_new();
	const gchar *done = done_words(htmx_request_get_query_param(work->request, "done"));
	g_autofree gchar *enable = g_strdup_printf(PAGE "/%s/enable", view->id);
	g_autofree gchar *disable = g_strdup_printf(PAGE "/%s/disable", view->id);
	g_autofree gchar *retry = g_strdup_printf(PAGE "/%s/retry", view->id);
	g_autofree gchar *recompile = g_strdup_printf(PAGE "/%s/recompile", view->id);
	g_autofree gchar *events = g_strjoinv(", ", view->events);
	g_autofree gchar *hooks = g_strjoinv(", ", view->hooks);

	content = page_begin(view->name, *view->description != '\0' ? view->description :
		"This plugin has not been loaded, so nothing is known of it but its file.");
	if (problem != NULL)
		axis_web_auth_add(content, axis_web_auth_notice(TRUE, problem));
	else if (work->text != NULL)
		/* A test that the plugin did not take is a problem, not a success. */
		axis_web_auth_add(content, axis_web_auth_notice(!work->took, work->text));
	else if (done != NULL)
		axis_web_auth_add(content, axis_web_auth_notice(FALSE, done));

	card = axis_web_settings_card("This plugin");
	ADD(card, state_badge(view));
	if (view->text != NULL && view->state != AXIS_PLUGIN_ACTIVE)
		ADD(card, paragraph(NULL, view->text));
	htmx_element_add_class(HTMX_ELEMENT(facts), "facts");
	fact(facts, "Version", view->version);
	fact(facts, "Licence", view->licence);
	fact(facts, "File", view->file);
	fact(facts, "Comes from", view->built_in ? "Axis" : "The plugin folder");
	fact(facts, "SHA-256", view->sha256);
	if (g_strcmp0(view->sha256, view->approved) != 0)
		fact(facts, "SHA-256 approved", view->approved);
	fact(facts, "Approved by", view->approved_by);
	fact(facts, "Events it hears", events);
	fact(facts, "Decisions it takes part in", hooks);
	fact(facts, "Last fault", view->fault);
	if (view->lost_threads > 0) {
		g_autofree gchar *lost = g_strdup_printf("%u; at %u its calls are refused until Axis is restarted",
			view->lost_threads, axis_plugin_thread_get_max_lost_each());

		fact(facts, "Threads its faults and hangs hold", lost);
	}
	ADD(card, facts);
	if (view->provides)
		ADD(card, paragraph("help", "It brings a kind of indexer, download client or details provider. Axis takes these when "
			"it starts: restart Axis after you switch it on or off."));
	if (view->file != NULL && view->sha256 != NULL && (!view->enabled || view->state == AXIS_PLUGIN_CHANGED)) {
		HtmxNode *form = axis_web_auth_post_form(work->request, enable);

		ADD(card, paragraph("notice", "A plugin runs inside Axis with all that Axis has: your media, its database, the "
			"passwords and keys stored in it, and the network. Axis catches its crashes; it does not confine it. Switch on "
			"only what you trust. What you approve is this exact file: if it changes, it is off until you approve it "
			"again."));
		/* What it says of itself is known only once its code ran, and none
		 * of it runs before it is approved. */
		if (view->approved != NULL && g_strcmp0(view->sha256, view->approved) != 0)
			ADD(card, paragraph("notice", "The name, version, events and decisions shown are those of the file approved "
				"before. Axis runs none of the new file's code until you approve it, so it cannot show what the new file "
				"says of itself: compare the SHA-256 with the one its author gives, and read what changed. After you "
				"approve it, this page shows the new file's."));
		axis_web_auth_add(form, axis_web_auth_hidden("sha256", view->sha256));
		/* What the card is there for, while it is offered: its main button. */
		axis_web_auth_add(form, axis_web_auth_button(view->enabled ? "Approve the changed file" :
			"Approve this file and switch it on", "button-primary"));
		ADD(card, form);
	}
	{
		/* What is done to it, in one row; switching it off can be undone,
		 * so it is outlined as the others. */
		AxisWebActionRow *row = axis_web_action_row_new(work->request);

		if (view->enabled && view->state != AXIS_PLUGIN_ACTIVE && view->state != AXIS_PLUGIN_CHANGED)
			axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, retry, "Try the plugin again");
		if (view->enabled && view->source)
			axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, recompile, "Compile it again");
		if (view->enabled)
			axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, disable, "Switch it off");
		if (axis_web_action_row_is_empty(row))
			axis_web_action_row_free(row);
		else
			ADD(card, axis_web_action_row_end(row));
	}
	axis_web_auth_add(content, card);

	if (view->n_settings > 0)
		axis_web_auth_add(content, settings_card(work, view));
	if (view->state == AXIS_PLUGIN_ACTIVE && view->events[0] != NULL)
		axis_web_auth_add(content, test_card(work, view));
	if (work->runs != NULL && axis_db_result_get_n_rows(work->runs) > 0)
		axis_web_auth_add(content, runs_card(work));
	if (work->deliveries != NULL && axis_db_result_get_n_rows(work->deliveries) > 0)
		axis_web_auth_add(content, deliveries_card(work, view));
	return respond(work->request, view->name, g_steal_pointer(&content), status);
}

static HtmxNode *
block_node(const AxisPluginBlock *block)
{
	HtmxDl *list;

	if (strcmp(block->kind, "link") == 0) {
		HtmxP *p = htmx_p_new();

		ADD(p, link_to(block->b, block->a));
		return HTMX_NODE(p);
	}
	if (strcmp(block->kind, "text") == 0)
		return paragraph(NULL, block->a);
	list = htmx_dl_new();
	htmx_element_add_class(HTMX_ELEMENT(list), "facts");
	fact(list, block->a, *block->b != '\0' ? block->b : "-");
	return HTMX_NODE(list);
}

static HtmxResponse *
not_found(HtmxRequest *request)
{
	return axis_web_error_respond(request, 404, "Not found",
		"There is no page at this address. The link may be old, or what it showed was removed.");
}

static HtmxResponse *
public_page(Work *work)
{
	g_autoptr(HtmxDiv) content = NULL;
	HtmxNode *card = NULL;
	guint i;

	if (work->blocks->len == 0)
		return not_found(work->request);
	content = page_begin("Plugins", "What the plugins that are switched on show here.");
	for (i = 0; i < work->blocks->len; i++) {
		const AxisPluginBlock *block = g_ptr_array_index(work->blocks, i);

		if (card == NULL)
			card = axis_web_settings_card(block->plugin);
		ADD(card, block_node(block));
	}
	axis_web_auth_add(content, card);
	return respond(work->request, "Plugins", g_steal_pointer(&content), 200);
}

static const gchar *
action_words(Action action)
{
	switch (action) {
	case ACTION_ENABLE:    return "enabled";
	case ACTION_DISABLE:   return "disabled";
	case ACTION_SETTINGS:  return "saved";
	case ACTION_CLEAR:     return "cleared";
	case ACTION_RESCAN:    return "looked";
	case ACTION_RELEASE:   return "released";
	case ACTION_AGAIN:     return "again";
	default:               return "retried";
	}
}

/* What came in the address, only when it is what it should be: a line of the
 * log is written with it. */
static const gchar *
audit_id(const Work *work)
{
	gsize i;

	for (i = 0; work->id != NULL && work->id[i] != '\0'; i++) {
		if (i >= 40 || (!g_ascii_islower(work->id[i]) && !g_ascii_isdigit(work->id[i]) && work->id[i] != '-'))
			return "-";
	}
	return work->id != NULL && i > 0 ? work->id : "-";
}

static gboolean
number_or_hash(const gchar *text)
{
	gsize i;

	for (i = 0; text[i] != '\0'; i++) {
		if (i >= 64 || !g_ascii_isxdigit(text[i]))
			return FALSE;
	}
	return i > 0;
}

static HtmxResponse *
work_answer(Work *work)
{
	g_autofree gchar *back = NULL;

	if (work->action != ACTION_LIST && work->action != ACTION_SHOW && work->action != ACTION_PUBLIC)
		axis_web_auth_audit("plugin %s%s: plugin=%s what=%s by=%s client=%s", work->action == ACTION_TEST ? "tested" :
			action_words(work->action), work->error != NULL ? " refused" : "", audit_id(work), work->extra != NULL &&
			work->action != ACTION_SETTINGS && number_or_hash(work->extra) ? work->extra : "-", work->user,
			axis_web_request_get_client_address(work->request));
	switch (work->action) {
	case ACTION_LIST:
		return list_page(work, NULL, 200);
	case ACTION_PUBLIC:
		return public_page(work);
	case ACTION_SHOW:
	case ACTION_TEST:
		if (work->view == NULL)
			return not_found(work->request);
		return show_page(work, work->error != NULL ? work->error->message : NULL, work->error != NULL ? 409 : 200);
	default:
		break;
	}
	if (work->error != NULL) {
		if (work->id == NULL)
			return list_page(work, work->error->message, 409);
		if (work->view == NULL)
			return not_found(work->request);
		return show_page(work, work->error->message, 409);
	}
	back = work->id != NULL ? g_strdup_printf(PAGE "/%s", work->id) : g_strdup(PAGE);
	return axis_web_place_redirect(work->request, back, action_words(work->action), NULL);
}

/* ── Dispatch ───────────────────────────────────────────────────── */

static void
task_thread(
	GTask        *task,
	gpointer      source,
	gpointer      data,
	GCancellable *cancellable
){
	work_run(data);
	g_task_return_boolean(task, TRUE);
}

static guint *
count_of(
	AxisWebPlugins *self,
	Action          action
){
	return action == ACTION_PUBLIC ? &self->public_pending : action == ACTION_TEST ? &self->tests_pending : &self->pending;
}

static void
task_finished(
	GObject      *source,
	GAsyncResult *result,
	gpointer      data
){
	g_autoptr(Work) work = data;
	g_autoptr(HtmxResponse) response = work_answer(work);

	(*count_of(work->owner, work->action))--;
	htmx_response_complete(work->deferred, response);
}

static HtmxResponse *
dispatch(
	AxisWebPlugins *self,
	HtmxRequest    *request,
	GHashTable     *params,
	Action          action,
	Work           *given /* (transfer full) (nullable) */
){
	g_autoptr(Work) work = given != NULL ? given : g_new0(Work, 1);
	g_autoptr(HtmxResponse) returned = NULL;
	g_autoptr(GTask) task = NULL;

	work->owner = self;
	work->action = action;
	if (work->id == NULL && params != NULL)
		work->id = g_strdup(g_hash_table_lookup(params, "id"));
	work->user = g_strdup(axis_web_request_get_username(request));
	if (self->manager == NULL)
		return action == ACTION_LIST ? off_page(request) : not_found(request);
	if (self->stopping || *count_of(self, action) >= (action == ACTION_PUBLIC ? MAX_PUBLIC : action == ACTION_TEST ?
	    MAX_TESTS : MAX_PENDING)) {
		HtmxResponse *busy = axis_web_error_respond(request, 503, "Axis is busy",
			"Axis is busy. Try again in a few seconds.");

		htmx_response_add_header(busy, "Retry-After", "5");
		return busy;
	}
	work->request = g_object_ref(request);
	work->deferred = htmx_response_new_deferred();
	returned = g_object_ref(work->deferred);
	(*count_of(self, action))++;
	task = g_task_new(NULL, NULL, task_finished, work);
	/* task_finished() frees it. */
	g_task_set_task_data(task, g_steal_pointer(&work), NULL);
	g_task_run_in_thread(task, task_thread);
	return g_steal_pointer(&returned);
}

static HtmxResponse *
handle_list(HtmxRequest *request, GHashTable *params, gpointer data)
{
	return dispatch(data, request, NULL, ACTION_LIST, NULL);
}

static HtmxResponse *
handle_rescan(HtmxRequest *request, GHashTable *params, gpointer data)
{
	return dispatch(data, request, NULL, ACTION_RESCAN, NULL);
}

static HtmxResponse *
handle_show(HtmxRequest *request, GHashTable *params, gpointer data)
{
	return dispatch(data, request, params, ACTION_SHOW, NULL);
}

static HtmxResponse *
handle_public(HtmxRequest *request, GHashTable *params, gpointer data)
{
	return dispatch(data, request, params, ACTION_PUBLIC, NULL);
}

static HtmxResponse *
handle_enable(HtmxRequest *request, GHashTable *params, gpointer data)
{
	g_autoptr(Work) work = g_new0(Work, 1);

	work->extra = g_strdup(htmx_request_get_form_value(request, "sha256"));
	return dispatch(data, request, params, ACTION_ENABLE, g_steal_pointer(&work));
}

static HtmxResponse *
handle_disable(HtmxRequest *request, GHashTable *params, gpointer data)
{
	return dispatch(data, request, params, ACTION_DISABLE, NULL);
}

static HtmxResponse *
handle_retry(HtmxRequest *request, GHashTable *params, gpointer data)
{
	return dispatch(data, request, params, ACTION_RETRY, NULL);
}

static HtmxResponse *
handle_recompile(HtmxRequest *request, GHashTable *params, gpointer data)
{
	return dispatch(data, request, params, ACTION_RECOMPILE, NULL);
}

/* The settings the form carries.  Read against what the plugin has: a field
 * it does not have is ignored, and one that is not there (another plugin's
 * form, an old page) is left as it is. */
static HtmxResponse *
handle_settings(HtmxRequest *request, GHashTable *params, gpointer data)
{
	AxisWebPlugins *self = data;
	g_autoptr(AxisPluginView) view = NULL;
	g_autoptr(Work) work = NULL;
	guint i;
	guint k;
	guint n;
	const AxisPluginEventInfo *events = axis_plugin_catalogue_events(&n);

	if (self->manager == NULL || (view = axis_plugin_manager_get(self->manager, g_hash_table_lookup(params, "id"))) == NULL)
		return not_found(request);
	work = g_new0(Work, 1);
	work->names = g_ptr_array_new_with_free_func(g_free);
	work->values = g_ptr_array_new_with_free_func(g_free);
	for (i = 0; i < view->n_settings; i++) {
		const AxisPluginSetting *s = &view->settings[i];

		if (s->type == AXIS_PLUGIN_SETTING_EVENTS) {
			g_autoptr(GString) chosen = g_string_new(NULL);
			g_autofree gchar *shown = g_strconcat(s->key, ":shown", NULL);

			/* A form that does not have it says nothing of it: no box
			 * that is ticked is not a box that is not there. */
			if (htmx_request_get_form_value(request, shown) == NULL)
				continue;
			for (k = 0; k < n; k++) {
				g_autofree gchar *name = g_strdup_printf("%s:%s", s->key, events[k].name);

				if (htmx_request_get_form_value(request, name) != NULL)
					g_string_append_printf(chosen, "%s\n", events[k].name);
			}
			g_ptr_array_add(work->names, g_strdup(s->key));
			g_ptr_array_add(work->values, g_string_free(g_steal_pointer(&chosen), FALSE));
		} else if (htmx_request_get_form_value(request, s->key) != NULL) {
			g_auto(GStrv) parts = g_strsplit(htmx_request_get_form_value(request, s->key), "\r\n", -1);

			g_ptr_array_add(work->names, g_strdup(s->key));
			g_ptr_array_add(work->values, g_strjoinv("\n", parts));
		}
	}
	g_ptr_array_add(work->names, NULL);
	g_ptr_array_add(work->values, NULL);
	return dispatch(self, request, params, ACTION_SETTINGS, g_steal_pointer(&work));
}

static HtmxResponse *
handle_clear(HtmxRequest *request, GHashTable *params, gpointer data)
{
	g_autoptr(Work) work = g_new0(Work, 1);
	const gchar *key = htmx_request_get_form_value(request, "key");

	work->extra = g_strdup(key != NULL ? key : "");
	return dispatch(data, request, params, ACTION_CLEAR, g_steal_pointer(&work));
}

static HtmxResponse *
handle_test(HtmxRequest *request, GHashTable *params, gpointer data)
{
	g_autoptr(Work) work = g_new0(Work, 1);
	const gchar *event = htmx_request_get_form_value(request, "event");

	work->extra = g_strdup(event != NULL ? event : "");
	return dispatch(data, request, params, ACTION_TEST, g_steal_pointer(&work));
}

static gboolean
number_valid(const gchar *text)
{
	gsize i;

	for (i = 0; text != NULL && text[i] != '\0'; i++) {
		if (!g_ascii_isdigit(text[i]))
			return FALSE;
	}
	return text != NULL && i > 0 && i <= 18;
}

static HtmxResponse *
handle_release(HtmxRequest *request, GHashTable *params, gpointer data)
{
	const gchar *number = g_hash_table_lookup(params, "id");
	g_autoptr(Work) work = NULL;

	if (!number_valid(number))
		return not_found(request);
	work = g_new0(Work, 1);
	work->extra = g_strdup(number);
	return dispatch(data, request, NULL, ACTION_RELEASE, g_steal_pointer(&work));
}

static HtmxResponse *
handle_again(HtmxRequest *request, GHashTable *params, gpointer data)
{
	const gchar *number = g_hash_table_lookup(params, "delivery");
	g_autoptr(Work) work = NULL;

	if (!number_valid(number))
		return not_found(request);
	work = g_new0(Work, 1);
	work->extra = g_strdup(number);
	return dispatch(data, request, params, ACTION_AGAIN, g_steal_pointer(&work));
}

/* ── Dashboard and attention ────────────────────────────────────── */

static gpointer
dashboard_collect(gpointer data)
{
	return axis_plugin_blocks("dashboard", NULL, NULL);
}

static void
dashboard_render(
	AxisWebDashboard *board,
	HtmxRequest      *request,
	gpointer          figures,
	gpointer          data
){
	GPtrArray *blocks = figures;
	guint i;

	for (i = 0; blocks != NULL && i < blocks->len; i++)
		axis_web_dashboard_add(board, AXIS_WEB_DASHBOARD_NOW, 100 + (gint)i, NULL,
			block_node(g_ptr_array_index(blocks, i)));
}

static gboolean
attention_source(
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	gpointer                     data,
	GError                     **error
){
	AxisWebPlugins *self = data;
	g_autoptr(GPtrArray) list = NULL;
	g_autoptr(AxisDbResult) result = NULL;
	guint bad = 0;
	gint64 n = 0;
	gint64 newest = 0;
	gint64 parked = 0;
	AxisAttentionItem *item;
	guint i;

	if (self->manager == NULL)
		return TRUE;
	list = axis_plugin_manager_list(self->manager);
	for (i = 0; i < list->len; i++) {
		const AxisPluginView *view = g_ptr_array_index(list, i);

		bad += view->enabled && view->state != AXIS_PLUGIN_ACTIVE;
	}
	if (bad > 0) {
		g_autofree gchar *text = bad == 1 ? g_strdup("1 plugin that is switched on does not run.") :
			g_strdup_printf("%u plugins that are switched on do not run.", bad);

		item = axis_attention_item_new("plugins.not_running", "", AXIS_ATTENTION_BROKEN, bad, 0);
		axis_attention_item_say(item, text, NULL, NULL);
		axis_attention_item_link(item, PAGE, "Open Plugins");
		g_ptr_array_add(items, item);
	}
	if (!axis_db_pool_query_bounded(self->pool, "SELECT (SELECT count(*) FROM plugin_hold WHERE released_at IS NULL),"
	        " coalesce((SELECT floor(extract(epoch FROM max(created_at)))::bigint FROM plugin_hold WHERE released_at IS"
	        " NULL), 0), (SELECT count(*) FROM plugin_delivery WHERE state = 'parked' AND finished_at > now() -"
	        " interval '7 days')", reading->deadline_ms, &result, error))
		return FALSE;
	axis_db_result_get_int64(result, 0, 0, &n);
	axis_db_result_get_int64(result, 0, 1, &newest);
	axis_db_result_get_int64(result, 0, 2, &parked);
	if (n > 0) {
		g_autofree gchar *text = n == 1 ? g_strdup("1 action is held, because a plugin that has a say in it could not "
			"answer.") : g_strdup_printf("%" G_GINT64_FORMAT " actions are held, because a plugin that has a say in them "
			"could not answer.", n);

		item = axis_attention_item_new("plugins.held", "", AXIS_ATTENTION_BROKEN, (guint64)n, newest);
		axis_attention_item_say(item, text, NULL, NULL);
		axis_attention_item_link(item, PAGE, "Open Plugins");
		g_ptr_array_add(items, item);
	}
	if (parked > 0) {
		g_autofree gchar *text = parked == 1 ? g_strdup("1 event could not be delivered to a plugin.") :
			g_strdup_printf("%" G_GINT64_FORMAT " events could not be delivered to plugins.", parked);

		item = axis_attention_item_new("plugins.parked", "", AXIS_ATTENTION_LOOK, (guint64)parked, 0);
		axis_attention_item_say(item, text, NULL, NULL);
		axis_attention_item_link(item, PAGE, "Open Plugins");
		g_ptr_array_add(items, item);
	}
	return TRUE;
}

/* ── The module ─────────────────────────────────────────────────── */

static void
register_routes(
	AxisWeb  *web,
	gpointer  data
){
	AxisWebPlugins *self = data;
	static const struct
	{
		HtmxMethod         method;
		const gchar       *pattern;
		HtmxRouteCallback  handler;
	} routes[] = {
		{ HTMX_METHOD_GET, PAGE, handle_list },
		{ HTMX_METHOD_POST, PAGE "/rescan", handle_rescan },
		{ HTMX_METHOD_GET, PAGE "/:id", handle_show },
		{ HTMX_METHOD_POST, PAGE "/:id/enable", handle_enable },
		{ HTMX_METHOD_POST, PAGE "/:id/disable", handle_disable },
		{ HTMX_METHOD_POST, PAGE "/:id/retry", handle_retry },
		{ HTMX_METHOD_POST, PAGE "/:id/recompile", handle_recompile },
		{ HTMX_METHOD_POST, PAGE "/:id/settings", handle_settings },
		{ HTMX_METHOD_POST, PAGE "/:id/clear", handle_clear },
		{ HTMX_METHOD_POST, PAGE "/:id/test", handle_test },
		{ HTMX_METHOD_POST, PAGE "/:id/deliveries/:delivery", handle_again },
		{ HTMX_METHOD_POST, "/admin/plugin-holds/:id/release", handle_release }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(routes); i++)
		axis_web_route_full(web, routes[i].method, routes[i].pattern, AXIS_WEB_ROUTE_ADMIN, routes[i].handler, data);
	axis_web_route_full(web, HTMX_METHOD_GET, "/plugins/:id", AXIS_WEB_ROUTE_DEFAULT, handle_public, data);
	axis_web_notify_register(self->notify, web);
	if (self->manager != NULL) {
		axis_web_add_dashboard_part(web, dashboard_collect, dashboard_render, (GDestroyNotify)g_ptr_array_unref, data);
		axis_web_add_attention_source(web, "the plugins", attention_source, data);
	}
}

static const AxisNavEntry nav_entries[] = {
	{ "Plugins", PAGE, 33, AXIS_NAV_GROUP_SYSTEM, TRUE, AXIS_NAV_SYSTEM_GENERAL, 0 },
	{ "Notices", AXIS_WEB_NOTIFY_PAGE, 40, AXIS_NAV_GROUP_SYSTEM, TRUE, AXIS_NAV_SYSTEM_GENERAL, 0 },
	{ NULL, NULL, 0, 0, FALSE, NULL, 0 }
};

const AxisModuleInfo *
axis_web_plugins_get_module(void)
{
	static AxisModuleInfo info;

	if (info.id == NULL) {
		info.name = "Plugins";
		info.register_routes = register_routes;
		info.nav_entries = nav_entries;
		info.description = "Programs of other people or your own that run inside Axis, each off until it is switched on.";
		/* Its pages are how a plugin is stopped. */
		info.flags = AXIS_MODULE_REQUIRED;
		info.id = AXIS_WEB_PLUGINS_MODULE_ID;
	}
	return &info;
}

AxisWebPlugins *
axis_web_plugins_new(
	AxisPluginManager *manager,
	AxisDbPool        *pool
){
	AxisWebPlugins *self = g_new0(AxisWebPlugins, 1);

	self->manager = manager;
	self->pool = pool;
	self->notify = axis_web_notify_new(manager, pool);
	return self;
}

void
axis_web_plugins_set_plugins_off(
	AxisWebPlugins *self,
	gboolean        off
){
	axis_web_notify_set_plugins_off(self->notify, off);
}

void
axis_web_plugins_age_matrix_sign_ins(
	AxisWebPlugins *self,
	gint64          us
){
	axis_web_notify_age_setups(self->notify, us);
}

static guint
in_flight(AxisWebPlugins *self)
{
	return self->pending + self->public_pending + self->tests_pending + axis_web_notify_pending(self->notify);
}

static gboolean
on_stop_timeout(gpointer data)
{
	*(gboolean *)data = TRUE;
	return G_SOURCE_REMOVE;
}

gboolean
axis_web_plugins_stop(AxisWebPlugins *self)
{
	gboolean over = FALSE;
	guint source;

	self->stopping = TRUE;
	axis_web_notify_stopping(self->notify);
	/* What waits for a script or a compile is let go; a call that hangs is
	 * not waited for longer than this. */
	axis_plugin_manager_cancel(self->manager);
	source = g_timeout_add(STOP_MS, on_stop_timeout, &over);
	while (!over && in_flight(self) > 0)
		g_main_context_iteration(NULL, TRUE);
	if (!over)
		g_source_remove(source);
	return in_flight(self) == 0;
}

void
axis_web_plugins_free(AxisWebPlugins *self)
{
	/* What is left running may come back to it. */
	if (self == NULL || in_flight(self) > 0)
		return;
	axis_web_notify_free(self->notify);
	g_free(self);
}
