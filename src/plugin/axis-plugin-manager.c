/*
 * axis-plugin-manager.c - finding, approving, loading and calling plugins
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Two locks.  "change" is held through a change of a plugin's state (loading
 * it, activating it), which calls the plugin and the database.  "lock" guards
 * the fields, is never held during either, and is taken after "change".
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "plugin/axis-plugin-private.h"

#include <elf.h>
#include <errno.h>
#include <link.h>
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <glib/gstdio.h>
#include <json-glib/json-glib.h>

#include "core/axis-error.h"
#include "plugin/axis-plugin-journal.h"
#include "plugin/axis-plugin-trust.h"
#include "plugin/axis-plugin-loadsum.h"
#include "probe/axis-probe-run.h"

#define JOURNAL "journal"

#define SAFE_TEXT(self) ((self)->safe_text != NULL ? (self)->safe_text : "Axis was started with --no-plugins.")

/* Of the constraint's 256 KiB, which counts the database's own form. */
#define MAX_SETTINGS 200000

/* How long loading may hold up a start, all plugins together. */
#define START_MS 30000

/* How long a compile may take at a start; asked for by a person, it may take
 * as long as the compiler lets it. */
#define START_COMPILE_MS 15000

AxisPluginManager *axis_plugin_current;

/* What is out of use and not freed, since a call that was abandoned may come
 * back to it: managers that stopped, and tables that a load replaced. */
static GMutex retired_lock;
static GPtrArray *retired;

static void
retire(gpointer data)
{
	if (data == NULL)
		return;
	g_mutex_lock(&retired_lock);
	if (retired == NULL)
		retired = g_ptr_array_new();
	g_ptr_array_add(retired, data);
	g_mutex_unlock(&retired_lock);
}

static void fail(Plugin *plugin, guint epoch, AxisPluginState state, const gchar *text);
static void refresh(AxisPluginManager *self);
static void refresh_locked(AxisPluginManager *self);
static void narrow_hooks_locked(Plugin *plugin);
static void set_state_enabled(Plugin *plugin, AxisPluginState state, const gchar *text, gint enabled);
static gboolean no_threads(void);
static gboolean stopped(AxisPluginManager *self, GError **error);

/* ── Plugins ────────────────────────────────────────────────────── */

static gboolean
id_valid(const gchar *id)
{
	gsize i;

	for (i = 0; id[i] != '\0'; i++) {
		if (!g_ascii_islower(id[i]) && !(i > 0 && (g_ascii_isdigit(id[i]) || id[i] == '-')))
			return FALSE;
	}
	return i > 0 && i <= 40;
}

Plugin *
axis_plugin_find(
	AxisPluginManager *self,
	const gchar       *id
){
	guint i;

	for (i = 0; i < self->plugins->len; i++) {
		Plugin *plugin = g_ptr_array_index(self->plugins, i);

		if (strcmp(plugin->id, id) == 0)
			return plugin;
	}
	return NULL;
}

static gint
compare_ids(
	gconstpointer a,
	gconstpointer b
){
	return strcmp((*(Plugin *const *)a)->id, (*(Plugin *const *)b)->id);
}

static gint
compare_priority(
	gconstpointer a,
	gconstpointer b
){
	const Plugin *x = *(Plugin *const *)a;
	const Plugin *y = *(Plugin *const *)b;

	if (x->priority != y->priority)
		return x->priority < y->priority ? -1 : 1;
	return strcmp(x->id, y->id);
}

/* (lock) */
static Plugin *
ensure(
	AxisPluginManager *self,
	const gchar       *id
){
	Plugin *plugin = axis_plugin_find(self, id);

	if (plugin != NULL)
		return plugin;
	plugin = g_new0(Plugin, 1);
	axis_plugin_host_fill(&plugin->host);
	plugin->manager = self;
	plugin->id = g_strdup(id);
	plugin->state = AXIS_PLUGIN_MISSING;
	plugin->values = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	g_ptr_array_add(self->plugins, plugin);
	g_ptr_array_sort(self->plugins, compare_ids);
	return plugin;
}

GPtrArray *
axis_plugin_snapshot(AxisPluginManager *self)
{
	g_autoptr(GPtrArray) list = g_ptr_array_new();
	guint i;

	g_mutex_lock(&self->lock);
	for (i = 0; i < self->plugins->len; i++) {
		Plugin *plugin = g_ptr_array_index(self->plugins, i);

		if (plugin->state == AXIS_PLUGIN_ACTIVE)
			g_ptr_array_add(list, plugin);
	}
	g_mutex_unlock(&self->lock);
	g_ptr_array_sort(list, compare_priority);
	return g_steal_pointer(&list);
}

gint
axis_plugin_hook_bit(const gchar *hook)
{
	const AxisPluginHookInfo *hooks;
	guint n;
	guint i;

	hooks = axis_plugin_catalogue_hooks(&n);
	for (i = 0; i < n; i++) {
		if (strcmp(hooks[i].name, hook) == 0)
			return 1 << i;
	}
	return 0;
}

const AxisPluginSetting *
axis_plugin_setting(
	Plugin      *plugin,
	const gchar *key
){
	guint i;

	for (i = 0; i < plugin->n_settings; i++) {
		if (strcmp(plugin->settings[i].key, key) == 0)
			return &plugin->settings[i];
	}
	return NULL;
}

/* ── Settings ───────────────────────────────────────────────────── */

static gboolean
check_value(
	AxisPluginManager        *self,
	const AxisPluginSetting  *info,
	const gchar              *value,
	GError                  **error
){
	const gchar *why = NULL;
	gchar *end = NULL;
	gint64 n;
	const gchar *p;

	if (!g_utf8_validate(value, -1, NULL) || strlen(value) > AXIS_PLUGIN_MAX_VALUE) {
		why = "is too long, or is not text";
		goto out;
	}
	for (p = value; *p != '\0'; p++) {
		if ((guchar)*p < 0x20 && !((*p == '\n' || *p == '\r' || *p == '\t') &&
		    (info->type == AXIS_PLUGIN_SETTING_LINES || info->type == AXIS_PLUGIN_SETTING_EVENTS ||
		     info->type == AXIS_PLUGIN_SETTING_HOOKS))) {
			why = "has a character that is not text";
			goto out;
		}
	}
	switch (info->type) {
	case AXIS_PLUGIN_SETTING_BOOLEAN:
		if (strcmp(value, "true") != 0 && strcmp(value, "false") != 0)
			why = "is neither on nor off";
		break;
	case AXIS_PLUGIN_SETTING_INTEGER:
		errno = 0;
		n = g_ascii_strtoll(value, &end, 10);
		if (errno != 0 || end == value || *end != '\0' || g_ascii_isspace(*value) || n < info->minimum ||
		    n > info->maximum) {
			g_set_error(error, AXIS_ERROR, AXIS_ERROR_SETTING, "\"%s\" must be a number from %" G_GINT64_FORMAT
				" to %" G_GINT64_FORMAT ".", info->label, info->minimum, info->maximum);
			return FALSE;
		}
		break;
	case AXIS_PLUGIN_SETTING_CHOICE: {
		g_auto(GStrv) choices = g_strsplit(info->choices != NULL ? info->choices : "", "|", -1);

		if (!g_strv_contains((const gchar *const *)choices, value))
			why = "is not one of the choices";
		break;
	}
	case AXIS_PLUGIN_SETTING_EVENTS: {
		g_auto(GStrv) names = g_strsplit(value, "\n", -1);
		guint i;

		for (i = 0; names[i] != NULL; i++) {
			g_strstrip(names[i]);
			/* "*": all that the plugin declares. */
			if (*names[i] != '\0' && strcmp(names[i], "*") != 0 && axis_plugin_catalogue_event(names[i]) == NULL)
				why = "names an event there is not";
		}
		break;
	}
	case AXIS_PLUGIN_SETTING_HOOKS: {
		g_auto(GStrv) names = g_strsplit(value, "\n", -1);
		guint i;

		for (i = 0; names[i] != NULL; i++) {
			g_strstrip(names[i]);
			if (*names[i] != '\0' && strcmp(names[i], "*") != 0 && axis_plugin_catalogue_hook(names[i]) == NULL)
				why = "names a decision there is not";
		}
		break;
	}
	case AXIS_PLUGIN_SETTING_SCRIPT: {
		g_auto(GStrv) scripts = axis_plugin_list_scripts(self);

		if (*value != '\0' && !g_strv_contains((const gchar *const *)scripts, value))
			why = "is not a file of the scripts folder";
		break;
	}
	default:
		break;
	}
out:
	if (why == NULL)
		return TRUE;
	g_set_error(error, AXIS_ERROR, AXIS_ERROR_SETTING, "\"%s\" %s.", info->label, why);
	return FALSE;
}

gchar *
axis_plugin_value(
	Plugin      *plugin,
	const gchar *key
){
	const AxisPluginSetting *info;
	g_autofree gchar *copy = NULL;
	const gchar *value;

	g_mutex_lock(&plugin->manager->lock);
	info = axis_plugin_setting(plugin, key);
	value = info != NULL ? g_hash_table_lookup(plugin->values, key) : NULL;
	/* Kept from a version whose setting was another: the default. */
	if (value != NULL && info->type != AXIS_PLUGIN_SETTING_SCRIPT &&
	    !check_value(plugin->manager, info, value, NULL))
		value = NULL;
	copy = g_strdup(value != NULL ? value : info != NULL && info->default_value != NULL ? info->default_value : "");
	g_mutex_unlock(&plugin->manager->lock);
	return g_steal_pointer(&copy);
}

static gchar *
values_json(GHashTable *values)
{
	g_autoptr(JsonNode) node = json_node_new(JSON_NODE_OBJECT);
	JsonObject *object = json_object_new();
	GHashTableIter iter;
	gpointer key;
	gpointer value;

	g_hash_table_iter_init(&iter, values);
	while (g_hash_table_iter_next(&iter, &key, &value))
		json_object_set_string_member(object, key, value);
	json_node_take_object(node, object);
	return json_to_string(node, FALSE);
}

static void
read_values(
	GHashTable  *values,
	const gchar *text
){
	g_autoptr(JsonNode) node = json_from_string(text, NULL);
	JsonObjectIter iter;
	const gchar *key;
	JsonNode *value;

	if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node))
		return;
	json_object_iter_init(&iter, json_node_get_object(node));
	while (json_object_iter_next(&iter, &key, &value)) {
		if (JSON_NODE_HOLDS_VALUE(value) && json_node_get_value_type(value) == G_TYPE_STRING)
			g_hash_table_replace(values, g_strdup(key), json_node_dup_string(value));
	}
}

/* ── The database ───────────────────────────────────────────────── */

static gchar *
array_text(gchar **items)
{
	g_autoptr(GString) text = g_string_new("{");
	guint i;

	for (i = 0; items != NULL && items[i] != NULL; i++)
		g_string_append_printf(text, "%s\"%s\"", i > 0 ? "," : "", items[i]);
	g_string_append_c(text, '}');
	return g_string_free(g_steal_pointer(&text), FALSE);
}

/* (lock) What @plugin said of itself. */
static gchar *
about_json(Plugin *plugin)
{
	g_autoptr(JsonNode) node = json_node_new(JSON_NODE_OBJECT);
	JsonObject *object = json_object_new();
	JsonArray *settings = json_array_new();
	guint i;

	if (plugin->name != NULL) {
		json_object_set_string_member(object, "name", plugin->name);
		json_object_set_string_member(object, "version", plugin->version);
		json_object_set_string_member(object, "licence", plugin->licence);
		json_object_set_string_member(object, "description", plugin->description);
	}
	for (i = 0; i < plugin->n_settings; i++) {
		const AxisPluginSetting *s = &plugin->settings[i];
		JsonObject *one = json_object_new();

		json_object_set_string_member(one, "key", s->key);
		json_object_set_int_member(one, "type", s->type);
		json_object_set_string_member(one, "label", s->label);
		json_object_set_string_member(one, "help", s->help);
		json_object_set_string_member(one, "default", s->default_value);
		json_object_set_string_member(one, "choices", s->choices);
		json_object_set_int_member(one, "minimum", s->minimum);
		json_object_set_int_member(one, "maximum", s->maximum);
		json_array_add_object_element(settings, one);
	}
	json_object_set_array_member(object, "settings", settings);
	if (plugin->object_key != NULL && plugin->object_sha256 != NULL) {
		json_object_set_string_member(object, "object_key", plugin->object_key);
		json_object_set_string_member(object, "object_sha256", plugin->object_sha256);
	}
	json_node_take_object(node, object);
	return json_to_string(node, FALSE);
}

static gchar *
member(
	JsonObject  *object,
	const gchar *name
){
	return g_strdup(json_object_get_string_member_with_default(object, name, ""));
}

/* Before anything of it is loaded; nothing else uses @plugin yet. */
static void
read_about(
	Plugin      *plugin,
	const gchar *text
){
	g_autoptr(JsonNode) node = json_from_string(text, NULL);
	JsonObject *object;
	JsonArray *list;
	guint i;

	if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node))
		return;
	object = json_node_get_object(node);
	plugin->object_key = g_strdup(json_object_get_string_member_with_default(object, "object_key", NULL));
	plugin->object_sha256 = g_strdup(json_object_get_string_member_with_default(object, "object_sha256", NULL));
	if (!json_object_has_member(object, "name") || !json_object_has_member(object, "settings"))
		return;
	plugin->name = member(object, "name");
	plugin->version = member(object, "version");
	plugin->licence = member(object, "licence");
	plugin->description = member(object, "description");
	list = json_object_get_array_member(object, "settings");
	plugin->n_settings = MIN(json_array_get_length(list), AXIS_PLUGIN_MAX_SETTINGS);
	plugin->settings = g_new0(AxisPluginSetting, plugin->n_settings + 1);
	for (i = 0; i < plugin->n_settings; i++) {
		JsonObject *one = json_array_get_object_element(list, i);

		plugin->settings[i].key = member(one, "key");
		plugin->settings[i].type = (AxisPluginSettingType)json_object_get_int_member_with_default(one, "type", 0);
		plugin->settings[i].label = member(one, "label");
		plugin->settings[i].help = member(one, "help");
		plugin->settings[i].default_value = member(one, "default");
		plugin->settings[i].choices = member(one, "choices");
		plugin->settings[i].minimum = json_object_get_int_member_with_default(one, "minimum", 0);
		plugin->settings[i].maximum = json_object_get_int_member_with_default(one, "maximum", 0);
	}
}

/* (change) Writes what is known of @plugin. */
static gboolean
store(
	Plugin  *plugin,
	GError **error
){
	g_autofree gchar *values = NULL;
	g_autofree gchar *guards = NULL;
	g_autofree gchar *approved = NULL;
	g_autofree gchar *by = NULL;
	g_autofree gchar *fault = NULL;
	g_autofree gchar *unclean = NULL;
	g_autofree gchar *about = NULL;
	g_autoptr(GError) local = NULL;
	gboolean ok;
	const gchar *params[10];

	g_mutex_lock(&plugin->manager->lock);
	values = values_json(plugin->values);
	about = about_json(plugin);
	guards = array_text(plugin->guards);
	approved = g_strdup(plugin->approved);
	by = g_strdup(plugin->approved_by);
	fault = g_strdup(plugin->fault);
	unclean = g_strdup_printf("%d", plugin->unclean);
	params[2] = plugin->enabled ? "true" : "false";
	params[7] = plugin->quarantined ? "true" : "false";
	g_mutex_unlock(&plugin->manager->lock);
	params[0] = plugin->id;
	params[1] = approved;
	params[3] = by;
	params[4] = values;
	params[5] = guards;
	params[6] = fault;
	params[8] = unclean;
	params[9] = about;
	/* The database names the row that it refuses, and the row has secrets. */
	if (strlen(values) > MAX_SETTINGS) {
		g_set_error_literal(error, AXIS_ERROR, AXIS_ERROR_SETTING, "All settings of the plugin together are too long.");
		return FALSE;
	}
	ok = axis_db_pool_exec(plugin->manager->pool, "INSERT INTO plugin AS p (id, sha256, enabled, approved_by,"
		" approved_at, settings, hooks, fault_text, fault_at, quarantined, unclean, about) VALUES ($1, $2, $3::boolean, $4,"
		" now(), $5::jsonb, $6::text[], $7, CASE WHEN $7::text IS NOT NULL THEN now() END, $8::boolean, $9::integer, $10::jsonb)"
		" ON CONFLICT (id) DO UPDATE SET sha256 = EXCLUDED.sha256, enabled = EXCLUDED.enabled,"
		" approved_at = CASE WHEN p.sha256 IS DISTINCT FROM EXCLUDED.sha256 THEN now() ELSE p.approved_at END,"
		" approved_by = EXCLUDED.approved_by, settings = EXCLUDED.settings, hooks = EXCLUDED.hooks,"
		" fault_at = CASE WHEN EXCLUDED.fault_text IS NULL THEN NULL WHEN p.fault_text IS DISTINCT FROM"
		" EXCLUDED.fault_text THEN now() ELSE p.fault_at END, fault_text = EXCLUDED.fault_text,"
		" quarantined = EXCLUDED.quarantined, unclean = EXCLUDED.unclean, about = EXCLUDED.about", 10, params, NULL, &local);
	if (!ok) {
		const gchar *end = strchr(local->message, '\n');
		g_autofree gchar *line = end != NULL ? g_strndup(local->message, (gsize)(end - local->message)) :
			g_strdup(local->message);
		gchar *detail = strstr(line, "DETAIL");

		if (detail != NULL)
			*detail = '\0';
		if ((detail = strstr(line, "Failing row")) != NULL)
			*detail = '\0';
		g_set_error(error, AXIS_ERROR, AXIS_ERROR_FAILED, "It could not be stored: %s", line);
	}
	return ok;
}

/* (change) */
static void
store_or_warn(Plugin *plugin)
{
	g_autoptr(GError) error = NULL;

	if (!store(plugin, &error)) {
		g_warning("plugin %s: what is known of it could not be stored: %s", plugin->id, error->message);
		axis_plugin_journal_owe(plugin->id, plugin->quarantined);
	} else {
		axis_plugin_journal_owe(plugin->id, FALSE);
	}
}

/* Any thread: its fault alone, so that nothing a person changes meanwhile is
 * written back as it was.  What cannot be stored is kept in the journal, for
 * the next start. */
static void
store_fault(Plugin *plugin)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *fault = NULL;
	const gchar *params[2];

	g_mutex_lock(&plugin->manager->lock);
	fault = g_strdup(plugin->fault);
	g_mutex_unlock(&plugin->manager->lock);
	params[0] = plugin->id;
	params[1] = fault;
	if (axis_db_pool_exec(plugin->manager->pool, "UPDATE plugin SET quarantined = true, fault_text = $2, fault_at = now()"
	        " WHERE id = $1", 2, params, NULL, &error)) {
		axis_plugin_journal_owe(plugin->id, FALSE);
		return;
	}
	axis_plugin_journal_owe(plugin->id, TRUE);
	g_warning("plugin %s: its fault could not be stored: %s", plugin->id, error->message);
}

/* What the events' triggers look at: the subscriptions of @plugin, none
 * when it is not active. */
static void
subscribe(Plugin *plugin)
{
	const AxisPluginEventInfo *all;
	g_autoptr(GPtrArray) names = g_ptr_array_new();
	g_autofree gchar *text = NULL;
	g_autoptr(GError) error = NULL;
	const gchar *params[2];
	guint n;
	guint i;

	g_autoptr(GHashTable) chosen = NULL;

	all = axis_plugin_catalogue_events(&n);
	g_mutex_lock(&plugin->manager->lock);
	/* A plugin with settings that name events (AXIS_PLUGIN_SETTING_EVENTS)
	 * is told those and no other, whatever it declared: one that declares
	 * "*" and filters for itself would have every watched table write an
	 * event for each row it changes. */
	for (i = 0; i < plugin->n_settings; i++) {
		const AxisPluginSetting *setting = &plugin->settings[i];
		const gchar *value;
		g_auto(GStrv) lines = NULL;
		guint k;

		if (setting->type != AXIS_PLUGIN_SETTING_EVENTS)
			continue;
		if (chosen == NULL)
			chosen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
		value = g_hash_table_lookup(plugin->values, setting->key);
		if (value == NULL)
			value = setting->default_value;
		lines = g_strsplit(value != NULL ? value : "", "\n", -1);
		for (k = 0; lines[k] != NULL; k++)
			g_hash_table_add(chosen, g_strdup(g_strstrip(lines[k])));
	}
	if (chosen != NULL && g_hash_table_contains(chosen, "*"))
		g_clear_pointer(&chosen, g_hash_table_unref);
	for (i = 0; plugin->state == AXIS_PLUGIN_ACTIVE && i < n; i++) {
		if (chosen != NULL && !g_hash_table_contains(chosen, all[i].name))
			continue;
		if (g_strv_contains((const gchar *const *)plugin->events, all[i].name) ||
		    (g_strv_contains((const gchar *const *)plugin->events, "*") &&
		     strcmp(all[i].name, "download.progress") != 0))
			g_ptr_array_add(names, (gpointer)all[i].name);
	}
	g_mutex_unlock(&plugin->manager->lock);
	g_ptr_array_add(names, NULL);
	text = array_text((gchar **)names->pdata);
	params[0] = plugin->id;
	params[1] = text;
	if (!axis_db_pool_exec(plugin->manager->pool, "WITH gone AS (DELETE FROM plugin_subscription WHERE plugin_id = $1"
	        " AND NOT (event = ANY ($2::text[]))) INSERT INTO plugin_subscription (event, plugin_id)"
	        " SELECT e, $1 FROM unnest($2::text[]) e ON CONFLICT DO NOTHING", 2, params, NULL, &error))
		g_warning("plugin %s: its events could not be subscribed to: %s", plugin->id, error->message);
}

/* ── Calls ──────────────────────────────────────────────────────── */

Invocation *
axis_plugin_invocation_new(
	Plugin      *plugin,
	Operation    operation,
	const gchar *name
){
	g_autoptr(Invocation) self = g_new0(Invocation, 1);

	self->plugin = plugin;
	g_mutex_lock(&plugin->manager->lock);
	self->info = plugin->info;
	self->epoch = plugin->epoch;
	g_mutex_unlock(&plugin->manager->lock);
	self->watch = axis_plugin_call_watch_new();
	self->operation = operation;
	self->name = g_strdup(name);
	self->event_id = g_strdup("0");
	self->fields = g_new0(AxisPluginField, 64);
	self->answer.rows = g_ptr_array_new_with_free_func((GDestroyNotify)g_hash_table_unref);
	g_ptr_array_add(self->answer.rows, g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free));
	self->answer.blocks = g_ptr_array_new();
	self->call.size = sizeof(AxisPluginCall);
	self->call.time = g_get_real_time() / G_USEC_PER_SEC;
	self->call.attempt = 1;
	return g_steal_pointer(&self);
}

void
axis_plugin_invocation_add(
	Invocation  *self,
	const gchar *field,
	const gchar *value
){
	AxisPluginField *slot;

	if (value == NULL || self->call.n_fields >= 64)
		return;
	slot = &self->fields[self->call.n_fields++];
	slot->name = g_strdup(field);
	slot->value = g_utf8_make_valid(value, (gssize)MIN(strlen(value),
		strcmp(field, "file") == 0 ? AXIS_PLUGIN_MAX_FILE : AXIS_PLUGIN_MAX_FIELD));
}

void
axis_plugin_invocation_free(gpointer data)
{
	Invocation *self = data;
	guint i;

	if (self == NULL)
		return;
	if (self->counted)
		(void)g_atomic_int_add(&self->plugin->running, -1);
	for (i = 0; i < self->call.n_fields; i++) {
		g_free((gchar *)self->fields[i].name);
		g_free((gchar *)self->fields[i].value);
	}
	for (i = 0; i < self->answer.blocks->len; i++) {
		AxisPluginBlock *block = g_ptr_array_index(self->answer.blocks, i);

		g_free(block->plugin);
		g_free(block->kind);
		g_free(block->a);
		g_free(block->b);
		g_free(block);
	}
	g_ptr_array_unref(self->answer.blocks);
	g_ptr_array_unref(self->answer.rows);
	g_free(self->answer.reason);
	g_free(self->fields);
	g_free(self->name);
	g_free(self->event_id);
	g_free(self->reason);
	g_free(self->said);
	axis_plugin_call_watch_unref(self->watch);
	g_free(self);
}

/* The call that this thread runs. */
static __thread Invocation *running_here;

void
axis_plugin_mark_cut(void)
{
	if (running_here != NULL)
		running_here->cut = TRUE;
}

void
axis_plugin_set_reason(const gchar *text)
{
	if (running_here == NULL)
		return;
	g_free(running_here->said);
	running_here->said = axis_plugin_clean(text, AXIS_PLUGIN_MAX_REASON, FALSE);
}

void
axis_plugin_database_begin(void)
{
	if (running_here != NULL)
		axis_plugin_call_watch_enter(running_here->watch);
}

void
axis_plugin_database_end(void)
{
	if (running_here != NULL)
		axis_plugin_call_watch_leave(running_here->watch);
}

gboolean
axis_plugin_may_act(const gchar *what)
{
	Invocation *self = running_here;
	Plugin *plugin;
	const gchar *why = NULL;

	/* (Not on a plugin thread: a test, or Axis itself.) */
	if (self == NULL)
		return TRUE;
	plugin = self->plugin;
	if (self->watch != NULL && g_atomic_int_get(&self->watch->abandoned))
		why = "Axis stopped waiting for this call";
	g_mutex_lock(&plugin->manager->lock);
	if (why == NULL && plugin->epoch != self->epoch && self->operation != OP_ACTIVATE &&
	    self->operation != OP_DEACTIVATE)
		why = "the plugin was switched off or on again since this call began";
	/* (While Axis stops, the calls of the stop itself, system.stopping
	 * among them, still act; one that was given up does not, above.) */
	if (why == NULL && plugin->manager->paused)
		why = "plugins are paused: this daemon lost its lock on the database";
	g_mutex_unlock(&plugin->manager->lock);
	if (why == NULL)
		return TRUE;
	if (!self->refused) {
		self->refused = TRUE;
		g_message("plugin %s: %s was refused: %s", plugin->id, what, why);
	}
	return FALSE;
}

/* On a plugin thread, guarded. */
static void
invoke_body(gpointer data)
{
	Invocation *self = data;
	const AxisPluginInfo *info = self->info;
	const AxisPluginHost *host = &self->plugin->host;
	gchar *reason = NULL;
	gchar *copy = NULL;
	gsize n;

	running_here = self;
	switch (self->operation) {
	case OP_ACTIVATE:
		self->ok = info->activate == NULL || info->activate(host, &reason);
		break;
	case OP_DEACTIVATE:
		if (info->deactivate != NULL)
			info->deactivate(host);
		self->ok = TRUE;
		break;
	case OP_EVENT:
		self->ok = info->event == NULL || info->event(host, &self->call, &reason);
		break;
	case OP_DECIDE:
		self->verdict = info->decide != NULL ? info->decide(host, &self->call, &self->answer) : AXIS_PLUGIN_ABSTAIN;
		self->ok = TRUE;
		break;
	case OP_PROVIDE:
		self->ok = info->provide != NULL && info->provide(host, &self->call, &self->answer);
		break;
	case OP_TICK:
		self->ok = info->tick == NULL || info->tick(host, &self->call, &reason);
		break;
	}
	running_here = NULL;
	/* Its reason is read here, in this very function, while a bad one is
	 * still its own fault: the guard is told, as no frame of the plugin's
	 * is on the stack now (axis_fault_guard_set_copying()). */
	if (reason != NULL) {
		copy = g_malloc0(2001);
		axis_fault_guard_set_copying(TRUE);
		for (n = 0; n < 2000 && ((volatile gchar *)reason)[n] != '\0'; n++)
			copy[n] = reason[n];
		axis_fault_guard_set_copying(FALSE);
		/* Copied, never freed: Axis cannot tell what it points to (a literal,
		 * the plugin's own buffer, or g_malloc()'s), and a free() of what
		 * malloc() did not give ends the process. */
		axis_fault_guard_host_enter();
		self->reason = axis_plugin_clean(copy, AXIS_PLUGIN_MAX_REASON, FALSE);
		g_free(copy);
		axis_fault_guard_host_leave();
	}
	/* What it gave through host->reason() goes before. */
	if (self->said != NULL) {
		g_free(self->reason);
		self->reason = g_steal_pointer(&self->said);
	}
}

static const gchar *
operation_text(const Invocation *self)
{
	switch (self->operation) {
	case OP_ACTIVATE:   return "when it was started";
	case OP_DEACTIVATE: return "when it was stopped";
	default:            return self->name;
	}
}

Invocation *
axis_plugin_invoke(
	Invocation  *invocation,
	guint        timeout_ms,
	gchar      **problem
){
	AxisPluginCallStatus status;

	return axis_plugin_invoke_status(invocation, timeout_ms, problem, &status);
}

Invocation *
axis_plugin_invoke_status(
	Invocation            *invocation,
	guint                  timeout_ms,
	gchar                **problem,
	AxisPluginCallStatus  *ended
){
	Plugin *plugin = invocation->plugin;
	g_autofree gchar *what = g_strdup(operation_text(invocation));
	g_autofree gchar *text = NULL;
	gboolean deactivating = invocation->operation == OP_DEACTIVATE;
	gboolean activating = invocation->operation == OP_ACTIVATE;
	AxisPluginCallStatus status;
	g_autoptr(Invocation) owned = invocation;
	g_autoptr(AxisPluginCallWatch) watch = NULL;
	gpointer keep = NULL;
	AxisFault fault;

	gboolean current;
	gconstpointer code;
	gsize code_length;
	guint epoch = invocation->epoch;

	*problem = NULL;
	*ended = AXIS_PLUGIN_CALL_REFUSED;
	/* A plugin may take as long as it is let, and may ask for a connection
	 * itself: whoever holds one here could wait for itself. */
	if (axis_db_pool_held_here())
		g_critical("plugin %s is asked (%s) while a database connection is held", plugin->id, what);
	invocation->call.name = invocation->name;
	invocation->call.id = invocation->event_id;
	invocation->call.fields = invocation->fields;
	/* Whether it may be called, and that it is, are one step: who stops it
	 * waits for what runs, and nothing begins after that. */
	g_mutex_lock(&plugin->manager->lock);
	current = activating || deactivating || (plugin->state == AXIS_PLUGIN_ACTIVE && plugin->epoch == epoch &&
		plugin->info == invocation->info);
	if (current && !deactivating && g_atomic_int_get(&plugin->running) >= AXIS_PLUGIN_MAX_RUNNING) {
		current = FALSE;
		*problem = g_strdup("As many calls of it as it may have are running.");
	}
	if (current) {
		g_atomic_int_inc(&plugin->running);
		invocation->counted = TRUE;
	}
	code = plugin->code;
	code_length = plugin->code_length;
	g_mutex_unlock(&plugin->manager->lock);
	if (!current) {
		if (*problem == NULL)
			*problem = g_strdup("It is not on.");
		return NULL;
	}
	/* Time in the database is given on top of its own, up to a point: past
	 * that, a plugin that keeps asking the database (a loop) is taken out of
	 * service like any other that does not come back. */
	watch = axis_plugin_call_watch_ref(owned->watch);
	status = axis_plugin_thread_call_watched(plugin->id, invoke_body, g_steal_pointer(&owned), axis_plugin_invocation_free,
		code, code_length, timeout_ms, watch, AXIS_PLUGIN_DATABASE_MS, &keep, &fault);
	*ended = status;
	switch (status) {
	case AXIS_PLUGIN_CALL_OK:
		owned = g_steal_pointer(&keep);
		owned->counted = FALSE;
		(void)g_atomic_int_add(&plugin->running, -1);
		return g_steal_pointer(&owned);
	case AXIS_PLUGIN_CALL_FAULT:
		text = g_strdup_printf("It faulted (%s at 0x%" G_GINTPTR_MODIFIER "x): %s.",
			axis_fault_signal_name(fault.signo), fault.pc, what);
		break;
	case AXIS_PLUGIN_CALL_TIMEOUT:
		text = g_strdup_printf("It did not answer in %u ms: %s.", timeout_ms, what);
		break;
	case AXIS_PLUGIN_CALL_STALLED:
		/* Waiting for the database, which did not answer: not the plugin's
		 * doing.  The call is given up and acts no more (its thread is
		 * counted as lost); the plugin stays in service. */
		*problem = g_strdup_printf("The database did not answer it in time (%u ms and %u ms more): %s.", timeout_ms,
			AXIS_PLUGIN_DATABASE_MS, what);
		g_warning("plugin %s: %s The call was given up; the plugin is not blamed.", plugin->id, *problem);
		return NULL;
	case AXIS_PLUGIN_CALL_HANDLERS:
		text = g_strdup_printf("It replaced Axis's signal handlers, or blocked the signals: %s.", what);
		owned = g_steal_pointer(&keep);
		break;
	case AXIS_PLUGIN_CALL_REFUSED:
	default:
		/* Not this plugin's doing: too many threads were lost, or the guard
		 * cannot be set up here. */
		*problem = axis_fault_guard_get_problem() != NULL ?
			g_strdup_printf("Plugins cannot run on this machine: %s.", axis_fault_guard_get_problem()) :
			axis_plugin_thread_get_lost_of(plugin->id) >= axis_plugin_thread_get_max_lost_each() ?
			g_strdup_printf("Calls of this plugin that faulted or hung hold %u of Axis's threads; it rests until "
				"Axis is restarted.", axis_plugin_thread_get_lost_of(plugin->id)) :
			g_strdup("Too many calls of plugins faulted or hung; plugins rest until Axis is restarted.");
		return NULL;
	}
	*problem = g_strdup(text);
	g_warning("plugin %s: %s It was taken out of service.", plugin->id, text);
	if (!deactivating && !activating)
		fail(plugin, epoch, AXIS_PLUGIN_FAULTED, text);
	return NULL;
}

/* Whether a call that came back empty was refused, and not the plugin's
 * doing. */
gboolean
axis_plugin_is_refused(
	Plugin      *plugin,
	const gchar *problem
){
	gboolean yes;

	g_mutex_lock(&plugin->manager->lock);
	yes = !plugin->quarantined;
	g_mutex_unlock(&plugin->manager->lock);
	return yes && problem != NULL;
}

/* ── Reading the descriptor ─────────────────────────────────────── */

/* What is copied out of a loaded plugin, on a plugin thread: the descriptor
 * is the plugin's memory, and may be nonsense. */
typedef struct
{
	gchar                *path;
	const AxisPluginInfo *info;
	gconstpointer         symbol;	/* in the plugin's object: where its code is */
	gchar                *problem;
	gchar                *id;
	gchar                *name;
	gchar                *version;
	gchar                *licence;
	gchar                *description;
	GArray               *settings;
	GPtrArray            *events;
	GPtrArray            *hooks;
	GPtrArray            *depends;
	GPtrArray            *conflicts;
	GArray               *providers;
	gint                  priority;
	guint                 event_timeout_s;
	guint                 decide_timeout_s;
	guint                 parallel;
} Reading;

static void
setting_clear(gpointer data)
{
	AxisPluginSetting *s = data;

	g_free((gchar *)s->key);
	g_free((gchar *)s->label);
	g_free((gchar *)s->help);
	g_free((gchar *)s->default_value);
	g_free((gchar *)s->choices);
}

static void
reading_free(gpointer data)
{
	Reading *self = data;

	if (self == NULL)
		return;
	g_free(self->path);
	g_free(self->problem);
	g_free(self->id);
	g_free(self->name);
	g_free(self->version);
	g_free(self->licence);
	g_free(self->description);
	g_array_unref(self->settings);
	g_ptr_array_unref(self->events);
	g_ptr_array_unref(self->hooks);
	g_ptr_array_unref(self->depends);
	g_ptr_array_unref(self->conflicts);
	g_array_unref(self->providers);
	g_free(self);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Reading, reading_free)

static void
read_names(
	const gchar *const *from,
	GPtrArray          *to
){
	guint i;

	for (i = 0; from != NULL && from[i] != NULL && i < 200; i++)
		g_ptr_array_add(to, g_strndup(from[i], 200));
	g_ptr_array_add(to, NULL);
}

static gboolean
key_valid(const gchar *key)
{
	gsize i;

	for (i = 0; key[i] != '\0'; i++) {
		if (!g_ascii_islower(key[i]) && !(i > 0 && (g_ascii_isdigit(key[i]) || key[i] == '_' || key[i] == '-')))
			return FALSE;
	}
	return i > 0 && i <= 60;
}

/* Guarded.  It opens the object too: constructors are the plugin's code. */
static void
read_body(gpointer data)
{
	Reading *self = data;
	const AxisPluginInfo *info = NULL;
	GModule *module;
	gpointer symbol = NULL;
	guint i;

	/* Not lazily: a name that is missing is told now.  Locally: every
	 * plugin has a symbol of the same name. */
	module = g_module_open(self->path, G_MODULE_BIND_LOCAL);
	if (module == NULL) {
		self->problem = axis_plugin_clean(g_module_error(), 400, FALSE);
		return;
	}
	g_module_make_resident(module);
	if (!g_module_symbol(module, "axis_plugin", &symbol) || symbol == NULL) {
		self->problem = g_strdup("It has no symbol axis_plugin, so it is not a plugin for Axis.");
		return;
	}
	info = symbol;
	if (info->abi != AXIS_PLUGIN_ABI) {
		self->problem = g_strdup_printf("It was built for version %u of the plugin interface; this is version %d.",
			info->abi, AXIS_PLUGIN_ABI);
		return;
	}
	/* Shorter than the first version of the interface had, or absurd: not
	 * a description.  Longer: built against a later header, whose fields
	 * this Axis does not read.  Shorter than this Axis's but long enough (a
	 * field added since): what it lacks counts as zero. */
	if (info->size < AXIS_PLUGIN_INFO_SIZE_1 || info->size > 65536) {
		self->problem = g_strdup("Its description is not of a size any version of the interface has. Build it again.");
		return;
	}
	self->symbol = symbol;
	if (info->size < sizeof(AxisPluginInfo)) {
		AxisPluginInfo *padded = g_new0(AxisPluginInfo, 1);	/* resident, as the plugin */

		memcpy(padded, info, info->size);
		info = padded;
	}
	if (info->id == NULL || info->name == NULL || info->version == NULL || info->licence == NULL) {
		self->problem = g_strdup("Its description has no id, name, version or licence.");
		return;
	}
	self->id = g_strndup(info->id, 100);
	self->name = axis_plugin_clean(info->name, 100, FALSE);
	self->version = axis_plugin_clean(info->version, 50, FALSE);
	self->licence = axis_plugin_clean(info->licence, 100, FALSE);
	self->description = axis_plugin_clean(info->description, 1000, FALSE);
	self->priority = info->priority;
	self->event_timeout_s = info->event_timeout_s;
	self->decide_timeout_s = info->decide_timeout_s;
	self->parallel = info->parallel;
	read_names(info->events, self->events);
	read_names(info->hooks, self->hooks);
	read_names(info->depends, self->depends);
	read_names(info->conflicts, self->conflicts);
	for (i = 0; info->settings != NULL && info->settings[i].key != NULL && i <= AXIS_PLUGIN_MAX_SETTINGS; i++) {
		const AxisPluginSetting *from = &info->settings[i];
		AxisPluginSetting to;

		memset(&to, 0, sizeof(to));
		to.key = g_strndup(from->key, 100);
		to.type = from->type;
		to.label = axis_plugin_clean(from->label != NULL ? from->label : from->key, 200, FALSE);
		to.help = axis_plugin_clean(from->help, 1000, FALSE);
		to.default_value = axis_plugin_clean(from->default_value, 4000, TRUE);
		to.choices = axis_plugin_clean(from->choices, 1000, FALSE);
		to.minimum = from->minimum;
		to.maximum = from->maximum;
		g_array_append_val(self->settings, to);
	}
	for (i = 0; info->providers != NULL && info->providers[i].type != NULL && i < 16; i++) {
		const AxisPluginProvider *from = &info->providers[i];
		AxisPluginProvider to;

		memset(&to, 0, sizeof(to));
		to.type = g_intern_string(from->type);
		to.name = g_intern_string(from->name);
		to.label = g_intern_string(from->label);
		to.protocol = g_intern_string(from->protocol);
		to.address_help = g_intern_string(from->address_help);
		to.secret_label = g_intern_string(from->secret_label);
		g_array_append_val(self->providers, to);
	}
	self->info = info;
}

static gboolean
provider_valid(const AxisPluginProvider *p)
{
	gsize i;

	if (p->name == NULL || p->label == NULL || *p->label == '\0' || strlen(p->label) > 60 ||
	    !g_utf8_validate(p->label, -1, NULL) ||
	    (strcmp(p->type, "indexer") != 0 && strcmp(p->type, "download-client") != 0 && strcmp(p->type, "metadata") != 0))
		return FALSE;
	for (i = 0; p->name[i] != '\0'; i++) {
		if (!g_ascii_islower(p->name[i]) && !(i > 0 && g_ascii_isdigit(p->name[i])))
			return FALSE;
	}
	if (i < 2 || i > 16)
		return FALSE;
	return strcmp(p->type, "metadata") == 0 || g_strcmp0(p->protocol, "usenet") == 0 ||
		g_strcmp0(p->protocol, "torrent") == 0;
}

gint
axis_plugin_check_object(
	const gchar *path,
	const gchar *token
){
	Reading *reading = g_new0(Reading, 1);

	alarm(30);
	reading->path = g_strdup(path);
	reading->settings = g_array_new(FALSE, TRUE, sizeof(AxisPluginSetting));
	reading->events = g_ptr_array_new();
	reading->hooks = g_ptr_array_new();
	reading->depends = g_ptr_array_new();
	reading->conflicts = g_ptr_array_new();
	reading->providers = g_array_new(FALSE, TRUE, sizeof(AxisPluginProvider));
	read_body(reading);
	if (reading->problem != NULL)
		g_printerr("%s\n", reading->problem);
	else
		(void)!write(STDOUT_FILENO, token, strlen(token));
	/* Not by way of exit(): its handlers would run the plugin's. */
	_exit(reading->problem != NULL ? 2 : 0);
}

/* How long a load may take: its trial in a child, then here. */
static gint load_ms = AXIS_PLUGIN_ACTIVATE_MS;

void
axis_plugin_manager_set_load_timeout(guint timeout_ms)
{
	g_atomic_int_set(&load_ms, timeout_ms != 0 ? (gint)timeout_ms : AXIS_PLUGIN_ACTIVATE_MS);
}

/* Loads it in a child first: a constructor that faults or hangs leaves the
 * loader's lock held, and with that the whole process. */
static gchar *
check_first(
	AxisPluginManager *self,
	gint               fd
){
	g_autofree gchar *token = g_uuid_string_random();
	const gchar *argv[5];
	AxisProbeRunSpec spec;
	AxisProbeRunResult result;
	g_autofree gchar *problem = NULL;

	/* (A test's fixture has none.) */
	if (self->checker == NULL)
		return NULL;
	argv[0] = self->checker;
	argv[1] = "--check-plugin";
	argv[2] = "/proc/self/fd/3";
	argv[3] = token;
	argv[4] = NULL;
	memset(&spec, 0, sizeof(spec));
	spec.argv = argv;
	spec.fd = fd;
	/* The probe's: it reads the object it is given and the system's
	 * libraries, writes nothing and has no network, which is all a trial
	 * load needs. */
	spec.sandbox.profile = AXIS_SANDBOX_PROBE;
	spec.timeout_ms = (guint)g_atomic_int_get(&load_ms);
	spec.output_cap = 65536;
	spec.error_cap = 65536;
	spec.cancellable = self->cancellable;
	axis_probe_run(&spec, &result);
	/* That it ended well is not enough: a constructor may end the process
	 * with any status.  What it cannot know is the word it is asked for. */
	if (result.status == AXIS_PROBE_RUN_OK) {
		if (result.output->len < strlen(token) || memcmp(result.output->data + result.output->len - strlen(token), token,
		        strlen(token)) != 0)
			problem = g_strdup("It ended the process that tried it, while it was loaded.");
	} else if (result.status == AXIS_PROBE_RUN_EXITED && result.exit_status == 2 && result.errors->len > 0) {
		g_autofree gchar *said = g_strndup((const gchar *)result.errors->data, result.errors->len);
		g_autofree gchar *line = g_strchomp(axis_plugin_clean(said, 400, TRUE));

		problem = g_steal_pointer(&line);
	} else if (result.status == AXIS_PROBE_RUN_SIGNALLED) {
		problem = g_strdup_printf("It faulted while it was loaded (SIG%s).",
			axis_probe_run_signal_name(result.exit_status));
	} else if (result.status == AXIS_PROBE_RUN_EXITED) {
		problem = g_strdup_printf("It ended the process that tried it, while it was loaded (status %d).",
			result.exit_status);
	} else if (result.status == AXIS_PROBE_RUN_TIMEOUT) {
		problem = g_strdup("It did not finish loading in time.");
	} else {
		problem = g_strdup_printf("It could not be tried in a process of its own: %s.",
			axis_probe_run_status_describe(result.status));
	}
	axis_probe_run_result_clear(&result);
	return g_steal_pointer(&problem);
}

/* What @reading says, judged. */
static gchar *
judge(
	AxisPluginManager *self,
	const gchar       *id,
	const Reading     *reading
){
	guint i;
	guint k;

	if (strcmp(reading->id, id) != 0)
		return g_strdup("Its id is not the name of its file.");
	if (*reading->name == '\0' || *reading->licence == '\0')
		return g_strdup("It has no name or no licence.");
	if (reading->settings->len > AXIS_PLUGIN_MAX_SETTINGS)
		return g_strdup("It has more settings than a plugin may have.");
	for (i = 0; i < reading->settings->len; i++) {
		const AxisPluginSetting *s = &g_array_index(reading->settings, AxisPluginSetting, i);

		if (!key_valid(s->key) || (gint)s->type < 0 || s->type > AXIS_PLUGIN_SETTING_HOOKS || *s->label == '\0')
			return g_strdup_printf("Its setting number %u is not one Axis can show.", i + 1);
		for (k = 0; k < i; k++) {
			if (strcmp(g_array_index(reading->settings, AxisPluginSetting, k).key, s->key) == 0)
				return g_strdup_printf("It has the setting \"%s\" twice.", s->key);
		}
		if (s->type != AXIS_PLUGIN_SETTING_SCRIPT && s->type != AXIS_PLUGIN_SETTING_SECRET &&
		    !(s->type == AXIS_PLUGIN_SETTING_INTEGER && s->minimum > s->maximum) &&
		    !check_value(self, s, s->default_value, NULL))
			return g_strdup_printf("The default of its setting \"%s\" is not a value it may have.", s->key);
	}
	for (i = 0; i + 1 < reading->events->len; i++) {
		const gchar *name = g_ptr_array_index(reading->events, i);

		if (strcmp(name, "*") != 0 && axis_plugin_catalogue_event(name) == NULL)
			return g_strdup("It asks for an event this version of Axis does not have.");
	}
	for (i = 0; i + 1 < reading->hooks->len; i++) {
		if (axis_plugin_catalogue_hook(g_ptr_array_index(reading->hooks, i)) == NULL)
			return g_strdup("It asks for a hook this version of Axis does not have.");
	}
	for (i = 0; i + 1 < reading->depends->len; i++) {
		if (!id_valid(g_ptr_array_index(reading->depends, i)))
			return g_strdup("It depends on something that is no plugin's id.");
	}
	for (i = 0; i < reading->providers->len; i++) {
		if (!provider_valid(&g_array_index(reading->providers, AxisPluginProvider, i)))
			return g_strdup("It has a kind of indexer, client or provider that Axis cannot take.");
	}
	return NULL;
}

/* (lock) */
static void
take_reading(
	Plugin  *plugin,
	Reading *reading
){
	guint i;

	plugin->info = reading->info;
	(void)axis_fault_guard_find_code(reading->symbol, &plugin->code, &plugin->code_length);
	retire(plugin->name);
	retire(plugin->version);
	retire(plugin->licence);
	retire(plugin->description);
	plugin->name = g_steal_pointer(&reading->name);
	plugin->version = g_steal_pointer(&reading->version);
	plugin->licence = g_steal_pointer(&reading->licence);
	plugin->description = g_steal_pointer(&reading->description);
	plugin->priority = reading->priority;
	plugin->event_timeout_s = CLAMP(reading->event_timeout_s == 0 ? AXIS_PLUGIN_EVENT_S : reading->event_timeout_s, 1,
		3700);
	plugin->decide_timeout_s = CLAMP(reading->decide_timeout_s == 0 ? AXIS_PLUGIN_DECIDE_MS / 1000 :
		reading->decide_timeout_s, 1, 30);
	plugin->parallel = CLAMP(reading->parallel, 1, 8);
	/* A page or a decision may be reading the old ones. */
	retire(plugin->settings);
	retire(plugin->events);
	retire(plugin->hooks);
	retire(plugin->depends);
	retire(plugin->conflicts);
	retire(plugin->providers);
	plugin->n_settings = reading->settings->len;
	plugin->settings = g_new0(AxisPluginSetting, plugin->n_settings + 1);
	for (i = 0; i < plugin->n_settings; i++)
		plugin->settings[i] = g_array_index(reading->settings, AxisPluginSetting, i);
	g_array_set_clear_func(reading->settings, NULL);
	plugin->events = g_strdupv((gchar **)reading->events->pdata);
	plugin->hooks = g_strdupv((gchar **)reading->hooks->pdata);
	plugin->depends = g_strdupv((gchar **)reading->depends->pdata);
	plugin->conflicts = g_strdupv((gchar **)reading->conflicts->pdata);
	plugin->providers = g_array_ref(reading->providers);
	narrow_hooks_locked(plugin);
}

/* ── Loading ────────────────────────────────────────────────────── */

/* (lock) The hooks it is asked at, and held for when it cannot answer
 * ("guards"): those it declares; for a plugin with settings that name hooks
 * (AXIS_PLUGIN_SETTING_HOOKS), those of them that the settings name.  A
 * plugin that may gate many decisions but is set to gate none holds none.
 * One not read in this run (safe, off, quarantined, missing) declares nothing
 * that is known: it keeps the guards it was stored with. */
static void
narrow_hooks_locked(Plugin *plugin)
{
	g_autoptr(GHashTable) chosen = NULL;
	GPtrArray *kept;
	guint i;

	if (plugin->hooks == NULL)
		return;
	kept = g_ptr_array_new();
	for (i = 0; i < plugin->n_settings; i++) {
		const AxisPluginSetting *setting = &plugin->settings[i];
		const gchar *value;
		g_auto(GStrv) lines = NULL;
		guint k;

		if (setting->type != AXIS_PLUGIN_SETTING_HOOKS)
			continue;
		if (chosen == NULL)
			chosen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
		value = g_hash_table_lookup(plugin->values, setting->key);
		if (value == NULL)
			value = setting->default_value;
		lines = g_strsplit(value != NULL ? value : "", "\n", -1);
		for (k = 0; lines[k] != NULL; k++)
			g_hash_table_add(chosen, g_strdup(g_strstrip(lines[k])));
	}
	if (chosen != NULL && g_hash_table_contains(chosen, "*"))
		g_clear_pointer(&chosen, g_hash_table_unref);
	for (i = 0; plugin->hooks != NULL && plugin->hooks[i] != NULL; i++) {
		if (chosen == NULL || g_hash_table_contains(chosen, plugin->hooks[i]))
			g_ptr_array_add(kept, g_strdup(plugin->hooks[i]));
	}
	g_ptr_array_add(kept, NULL);
	retire(plugin->guards);
	plugin->guards = (gchar **)g_ptr_array_free(kept, FALSE);
}

/* (change) Read as a fault on another thread may write it. */
static AxisPluginState
state_of(Plugin *plugin)
{
	AxisPluginState state;

	g_mutex_lock(&plugin->manager->lock);
	state = plugin->state;
	g_mutex_unlock(&plugin->manager->lock);
	return state;
}

/* The state, and with it (unless -1) whether it is enabled.  What the guards
 * look at changes in the same step. */
static void
set_state_enabled(
	Plugin          *plugin,
	AxisPluginState  state,
	const gchar     *text,
	gint             enabled
){
	GCancellable *ended = NULL;

	g_mutex_lock(&plugin->manager->lock);
	if (enabled >= 0)
		plugin->enabled = enabled != 0;
	if ((plugin->state == AXIS_PLUGIN_ACTIVE) != (state == AXIS_PLUGIN_ACTIVE)) {
		plugin->epoch++;
		ended = plugin->cancellable;
		plugin->cancellable = state == AXIS_PLUGIN_ACTIVE ? g_cancellable_new() : NULL;
	}
	plugin->state = state;
	g_free(plugin->text);
	plugin->text = g_strdup(text);
	refresh_locked(plugin->manager);
	g_mutex_unlock(&plugin->manager->lock);
	if (ended != NULL)
		g_cancellable_cancel(ended);
	g_clear_object(&ended);
}

static void
set_state(
	Plugin          *plugin,
	AxisPluginState  state,
	const gchar     *text
){
	set_state_enabled(plugin, state, text, -1);
}

/* Takes a plugin that misbehaved out of service.  Any thread; it may be
 * called for one plugin by several at once. */
static void
fail(
	Plugin          *plugin,
	guint            epoch,
	AxisPluginState  state,
	const gchar     *text
){
	GCancellable *ended = NULL;
	gboolean active;

	g_mutex_lock(&plugin->manager->lock);
	/* A late fault of what was replaced or stopped says nothing of what is
	 * there now. */
	if (plugin->epoch != epoch) {
		g_mutex_unlock(&plugin->manager->lock);
		return;
	}
	g_free(plugin->fault);
	plugin->fault = axis_plugin_clean(text, 500, FALSE);
	plugin->quarantined = TRUE;
	/* Stopped meanwhile by a person, or by another call's fault: its state
	 * is theirs. */
	active = plugin->state == AXIS_PLUGIN_ACTIVE;
	if (active) {
		plugin->state = state;
		g_free(plugin->text);
		plugin->text = g_strdup(text);
		/* Its other calls act no more, and its scripts are ended, as when a
		 * person switches it off. */
		plugin->epoch++;
		ended = plugin->cancellable;
		plugin->cancellable = NULL;
	}
	refresh_locked(plugin->manager);
	g_mutex_unlock(&plugin->manager->lock);
	if (ended != NULL)
		g_cancellable_cancel(ended);
	g_clear_object(&ended);
	store_fault(plugin);
	if (active)
		subscribe(plugin);
}

/* The bits of the hooks that are asked, and of those that are held. */
static void
refresh_locked(AxisPluginManager *self)
{
	gint have = 0;
	gint held = 0;
	guint i;
	guint k;

	for (i = 0; i < self->plugins->len; i++) {
		Plugin *plugin = g_ptr_array_index(self->plugins, i);

		if (plugin->state == AXIS_PLUGIN_ACTIVE) {
			for (k = 0; plugin->guards != NULL && plugin->guards[k] != NULL; k++)
				have |= axis_plugin_hook_bit(plugin->guards[k]);
		} else if (plugin->enabled) {
			for (k = 0; plugin->guards != NULL && plugin->guards[k] != NULL; k++) {
				const AxisPluginHookInfo *hook = axis_plugin_catalogue_hook(plugin->guards[k]);

				if (hook != NULL && hook->policy == AXIS_PLUGIN_POLICY_HOLD)
					held |= axis_plugin_hook_bit(hook->name);
			}
		}
	}
	g_atomic_int_set(&self->hook_bits, have | (gint)((guint)held << AXIS_PLUGIN_HELD_SHIFT));
}

static void
refresh(AxisPluginManager *self)
{
	g_mutex_lock(&self->lock);
	refresh_locked(self);
	g_mutex_unlock(&self->lock);
}

static gchar *
dir_of(
	AxisPluginManager *self,
	const Plugin      *plugin
){
	return g_strdup(plugin->built_in ? self->built_in_dir : self->plugin_dir);
}

/* Whether @bytes load as one of the plugins this build of Axis brought. */
static gboolean
is_own(
	AxisPluginManager *self,
	GBytes            *bytes
){
	gsize length = 0;
	const guint8 *data = g_bytes_get_data(bytes, &length);
	g_autofree gchar *loaded = axis_plugin_load_sha256(data, length);

	return loaded != NULL && g_strv_contains((const gchar *const *)self->own_sha256, loaded);
}

/* The bytes of @plugin's file, whose hash must be the approved one. */
static GBytes *
read_approved(
	AxisPluginManager  *self,
	Plugin             *plugin,
	AxisPluginState    *state,
	GError            **error
){
	g_autofree gchar *path = dir_of(self, plugin);
	g_autofree gchar *sha256 = NULL;
	g_autoptr(GBytes) bytes = NULL;
	gint dir;

	*state = AXIS_PLUGIN_BROKEN;
	dir = axis_plugin_trust_open_dir(path, error);
	if (dir < 0)
		return NULL;
	bytes = axis_plugin_trust_read(dir, plugin->file, &sha256, error);
	close(dir);
	if (bytes == NULL)
		return NULL;
	g_mutex_lock(&self->lock);
	g_free(plugin->sha256);
	plugin->sha256 = g_strdup(sha256);
	/* One of Axis's own, approved before, in the very file this build of
	 * Axis brought: trusted as Axis itself is, as an update of Axis.  By what
	 * the loader loads of it, so that a package that strips it keeps that. */
	if (plugin->built_in && plugin->approved != NULL && g_strcmp0(plugin->approved, sha256) != 0 &&
	    self->own_sha256 != NULL && is_own(self, bytes)) {
		g_free(plugin->approved);
		plugin->approved = g_strdup(sha256);
		g_free(plugin->approved_by);
		plugin->approved_by = g_strdup("Axis: its own plugin, as this version of Axis brought it");
		g_mutex_unlock(&self->lock);
		g_message("plugin %s: the file of this version of Axis is approved, as the one before was", plugin->id);
		store_or_warn(plugin);
		g_mutex_lock(&self->lock);
	}
	g_mutex_unlock(&self->lock);
	if (g_strcmp0(plugin->approved, sha256) != 0) {
		*state = AXIS_PLUGIN_CHANGED;
		g_set_error_literal(error, AXIS_ERROR, AXIS_ERROR_CONFIG,
			"Its file has changed since it was approved. Look at the change, and approve it again.");
		return NULL;
	}
	return g_steal_pointer(&bytes);
}

/* Whether all that the loader would map is there.  It maps what the headers
 * say, also past the end of a file that was cut short; whoever then looks
 * through what is loaded (a walk of the stack, the crash report) dies of it. */
static gboolean
is_whole(GBytes *bytes)
{
	gsize length = 0;
	const guint8 *data = g_bytes_get_data(bytes, &length);
	ElfW(Ehdr) header;
	guint i;

	if (length < sizeof(header))
		return FALSE;
	memcpy(&header, data, sizeof(header));
	if (memcmp(header.e_ident, ELFMAG, SELFMAG) != 0 || header.e_ident[EI_CLASS] != (sizeof(void *) == 8 ? ELFCLASS64 :
	        ELFCLASS32) || header.e_phentsize != sizeof(ElfW(Phdr)) || header.e_phoff > length ||
	    header.e_phnum > (length - header.e_phoff) / sizeof(ElfW(Phdr)))
		return FALSE;
	/* (What is cut is its end, where the table of sections is.) */
	if (header.e_shnum > 0 && (header.e_shoff > length || header.e_shentsize != sizeof(ElfW(Shdr)) ||
	    header.e_shnum > (length - header.e_shoff) / sizeof(ElfW(Shdr))))
		return FALSE;
	for (i = 0; i < header.e_phnum; i++) {
		ElfW(Phdr) part;

		memcpy(&part, data + header.e_phoff + i * sizeof(part), sizeof(part));
		if (part.p_filesz > length || part.p_offset > length - part.p_filesz)
			return FALSE;
	}
	return TRUE;
}

/* The file offset of @address, by the segments that load it; -1 when none
 * does. */
static gint64
offset_of(
	const guint8 *data,
	gsize         length,
	const ElfW(Ehdr) *header,
	guint64       address
){
	guint i;

	for (i = 0; i < header->e_phnum; i++) {
		ElfW(Phdr) part;

		memcpy(&part, data + header->e_phoff + i * sizeof(part), sizeof(part));
		if (part.p_type == PT_LOAD && address >= part.p_vaddr && address - part.p_vaddr < part.p_filesz)
			return (gint64)(part.p_offset + (address - part.p_vaddr));
	}
	return -1;
}

/*
 * What the object makes the loader load besides itself is not in what was
 * approved: a library that it names by a path (DT_NEEDED with a "/"), that
 * it looks for in folders of its own (DT_RPATH, DT_RUNPATH), or that it names
 * to be loaded in its place or beside it (DT_FILTER, DT_AUXILIARY: by a path
 * or by a name, and then before the system's), could be any file there,
 * changed at any time.  A library by its name alone is the system's, found
 * where Axis's own are.  The table is read where the loader reads it, at the
 * address of its segment (p_vaddr) and not at the offset a header says; an
 * object with two such tables, or whose table or names cannot be read so, is
 * refused.  (After is_whole().)
 */
static gchar *
dynamic_problem(GBytes *bytes)
{
	gsize length = 0;
	const guint8 *data = g_bytes_get_data(bytes, &length);
	ElfW(Ehdr) header;
	ElfW(Phdr) dynamic;
	gint64 table;
	gint64 strings = -1;
	guint64 strings_address = 0;
	guint64 strings_size = 0;
	gboolean needs = FALSE;
	gboolean ended = FALSE;
	guint found = 0;
	guint i;

	memcpy(&header, data, sizeof(header));
	for (i = 0; i < header.e_phnum; i++) {
		ElfW(Phdr) part;

		memcpy(&part, data + header.e_phoff + i * sizeof(part), sizeof(part));
		if (part.p_type == PT_DYNAMIC && found++ == 0)
			dynamic = part;
	}
	if (found == 0)
		return NULL;
	if (found > 1)
		return g_strdup("It has more than one table of what it loads.");
	table = dynamic.p_filesz == 0 ? -1 : offset_of(data, length, &header, dynamic.p_vaddr);
	if (table < 0 || dynamic.p_filesz > length - (guint64)table ||
	    offset_of(data, length, &header, dynamic.p_vaddr + dynamic.p_filesz - 1) != table + (gint64)dynamic.p_filesz - 1)
		return g_strdup("Its table of what it loads cannot be read where the loader reads it.");
	for (i = 0; (i + 1) * sizeof(ElfW(Dyn)) <= dynamic.p_filesz; i++) {
		ElfW(Dyn) entry;

		memcpy(&entry, data + table + i * sizeof(entry), sizeof(entry));
		if (entry.d_tag == DT_NULL) {
			ended = TRUE;
			break;
		}
		if (entry.d_tag == DT_RPATH || entry.d_tag == DT_RUNPATH)
			return g_strdup("It names folders of its own to look for libraries in (RPATH or RUNPATH). What it loads "
				"from there is not a part of what was approved. Build it without -rpath.");
		if (entry.d_tag == DT_FILTER || entry.d_tag == DT_AUXILIARY || entry.d_tag == DT_AUDIT ||
		    entry.d_tag == DT_DEPAUDIT)
			return g_strdup("It names a library to be loaded in its place or beside it (a filter or an auditor). "
				"What is loaded so is not a part of what was approved. Build it without --filter or --auxiliary.");
		if (entry.d_tag == DT_NEEDED)
			needs = TRUE;
		if (entry.d_tag == DT_STRTAB) {
			strings_address = entry.d_un.d_ptr;
			strings = offset_of(data, length, &header, entry.d_un.d_ptr);
		}
		if (entry.d_tag == DT_STRSZ)
			strings_size = entry.d_un.d_val;
	}
	/* The loader reads up to the closing entry, whatever the header says. */
	if (!ended)
		return g_strdup("Its table of what it loads does not end within the size its header gives: the loader would "
			"read past what was checked.");
	if (!needs)
		return NULL;
	if (strings < 0 || (guint64)strings > length || strings_size > length - (guint64)strings ||
	    (strings_size > 0 &&
	     offset_of(data, length, &header, strings_address + strings_size - 1) != strings + (gint64)strings_size - 1))
		return g_strdup("The names of the libraries it loads cannot be read where the loader reads them.");
	for (i = 0; (i + 1) * sizeof(ElfW(Dyn)) <= dynamic.p_filesz; i++) {
		ElfW(Dyn) entry;
		const gchar *name;
		gsize left;

		memcpy(&entry, data + table + i * sizeof(entry), sizeof(entry));
		if (entry.d_tag == DT_NULL)
			break;
		if (entry.d_tag != DT_NEEDED)
			continue;
		if (entry.d_un.d_val >= strings_size)
			return g_strdup("The name of a library it loads cannot be read.");
		name = (const gchar *)data + strings + entry.d_un.d_val;
		left = strings_size - entry.d_un.d_val;
		if (memchr(name, '\0', left) == NULL || strchr(name, '/') != NULL) {
			g_autofree gchar *shown = axis_plugin_clean(memchr(name, '\0', left) != NULL ? name : "?", 200, FALSE);

			return g_strdup_printf("It loads the library %s by its path, which is not a part of what was approved. Link "
				"it by name (-lname), from the system's folders.", shown);
		}
	}
	return NULL;
}

/* The bytes that were checked, in memory that nobody can change: they are
 * loaded from there, and from no folder in which another file could be put in
 * their place.  The descriptor stays open: the loader gives what it has for a
 * name it knows, and the name is the number. */
static gint
keep_bytes(
	Plugin  *plugin,
	GBytes  *bytes,
	GError **error
){
	g_autofree gchar *name = g_strdup_printf("axis-plugin-%s", plugin->id);
	gsize length = 0;
	const gchar *data = g_bytes_get_data(bytes, &length);
	gsize done = 0;
	gint fd = memfd_create(name, MFD_CLOEXEC | MFD_ALLOW_SEALING);

	while (fd >= 0 && done < length) {
		gssize n = write(fd, data + done, length - done);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		done += (gsize)n;
	}
	if (fd >= 0 && done == length && fcntl(fd, F_ADD_SEALS, F_SEAL_WRITE | F_SEAL_SHRINK | F_SEAL_GROW |
	        F_SEAL_SEAL) == 0)
		return fd;
	g_set_error(error, AXIS_ERROR, AXIS_ERROR_CONFIG, "It could not be put in memory to be loaded: %s", g_strerror(errno));
	if (fd >= 0)
		close(fd);
	return -1;
}

/* (change) The object of @plugin's approved bytes: they themselves, or what
 * they compile to.  Compiled before: kept in the data folder, and used only
 * when it is the very object that was made then. */
static GBytes *
object_of(
	Plugin    *plugin,
	GBytes    *bytes,
	gboolean   recompile,
	gchar    **problem
){
	AxisPluginManager *self = plugin->manager;
	g_autofree gchar *key = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *sha256 = NULL;
	g_autoptr(GError) error = NULL;
	gboolean at_start = self->start_until != 0;
	g_autofree gchar *data = NULL;
	gsize length = 0;
	g_autoptr(GBytes) object = NULL;
	gint slot;

	if (!plugin->source)
		return g_bytes_ref(bytes);
	if (self->compiler == NULL) {
		*problem = g_strdup(self->compiler_problem);
		return NULL;
	}
	key = axis_plugin_compiler_get_key(self->compiler, bytes, self->cancellable, &error);
	if (key == NULL) {
		*problem = axis_plugin_clean(error->message, 4000, TRUE);
		return NULL;
	}
	path = g_strdup_printf("%s/%s.so", self->data_dir, key);
	if (!recompile && g_strcmp0(plugin->object_key, key) == 0 && plugin->object_sha256 != NULL &&
	    g_file_get_contents(path, &data, &length, NULL)) {
		object = g_bytes_new_take(g_steal_pointer(&data), length);
		sha256 = g_compute_checksum_for_bytes(G_CHECKSUM_SHA256, object);
		if (strcmp(sha256, plugin->object_sha256) == 0)
			return g_steal_pointer(&object);
		g_clear_pointer(&object, g_bytes_unref);
		g_clear_pointer(&sha256, g_free);
		g_message("plugin %s: what it was compiled to is not what is there now; it is compiled anew", plugin->id);
	}
	/* At a start nobody can press a button while it lasts: one that the
	 * machine does not survive, or that takes too long, is remembered. */
	slot = axis_plugin_journal_enter(plugin->id);
	object = axis_plugin_compiler_build(self->compiler, plugin->id, bytes, at_start ? START_COMPILE_MS : 0,
		self->cancellable, &error);
	axis_plugin_journal_leave(slot);
	if (object == NULL) {
		*problem = axis_plugin_clean(error->message, 4000, TRUE);
		if (at_start && !g_cancellable_is_cancelled(self->cancellable) &&
		    g_error_matches(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT)) {
			g_mutex_lock(&self->lock);
			plugin->quarantined = TRUE;
			g_free(plugin->fault);
			plugin->fault = g_strdup("It took too long to compile when Axis started.");
			g_mutex_unlock(&self->lock);
		}
		return NULL;
	}
	sha256 = g_compute_checksum_for_bytes(G_CHECKSUM_SHA256, object);
	if (!g_file_set_contents_full(path, g_bytes_get_data(object, NULL), (gssize)g_bytes_get_size(object),
	        G_FILE_SET_CONTENTS_CONSISTENT, 0600, &error))
		g_message("plugin %s: what it was compiled to could not be kept: %s", plugin->id, error->message);
	if (plugin->object_key != NULL && strcmp(plugin->object_key, key) != 0) {
		g_autofree gchar *old = g_strdup_printf("%s/%s.so", self->data_dir, plugin->object_key);

		(void)g_unlink(old);
	}
	g_mutex_lock(&self->lock);
	g_free(plugin->object_key);
	g_free(plugin->object_sha256);
	plugin->object_key = g_steal_pointer(&key);
	plugin->object_sha256 = g_steal_pointer(&sha256);
	g_mutex_unlock(&self->lock);
	return g_steal_pointer(&object);
}

gchar *
axis_plugin_installed(
	const gchar *self,
	const gchar *path
){
	g_autofree gchar *bin = self != NULL ? g_path_get_dirname(self) : NULL;
	g_autofree gchar *name = bin != NULL ? g_path_get_basename(bin) : NULL;
	g_autofree gchar *prefix = NULL;

	if (g_strcmp0(name, "bin") != 0)
		return g_strdup(path);
	prefix = g_path_get_dirname(bin);
	return g_build_filename(prefix, path + strlen("/usr"), NULL);
}

static gint any_loaded;

gboolean
axis_plugin_any_loaded(void)
{
	return g_atomic_int_get(&any_loaded) != 0;
}

/* (change) Loads what is approved, if it is not what is loaded. */
static gboolean
load(
	Plugin          *plugin,
	gboolean         recompile,
	AxisPluginState *state,
	gchar          **problem
){
	AxisPluginManager *self = plugin->manager;
	g_autoptr(GBytes) bytes = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GBytes) object = NULL;
	gint fd;
	g_autoptr(Reading) reading = NULL;
	AxisPluginCallStatus status;
	gpointer keep = NULL;
	AxisFault fault;

	bytes = read_approved(self, plugin, state, &error);
	if (bytes == NULL) {
		*problem = g_strdup(error->message);
		return FALSE;
	}
	if (plugin->info != NULL && g_strcmp0(plugin->loaded_sha256, plugin->approved) == 0 && !recompile)
		return TRUE;
	*state = AXIS_PLUGIN_BROKEN;
	if (self->start_until != 0 && g_get_monotonic_time() > self->start_until) {
		*problem = g_strdup("It was not loaded, so that Axis could start: the plugins before it took too long. "
			"Select Try the plugin again.");
		return FALSE;
	}
	object = object_of(plugin, bytes, recompile, problem);
	if (object == NULL)
		return FALSE;
	if (!is_whole(object)) {
		*problem = g_strdup("It is not an object this machine can load, or it was cut short.");
		return FALSE;
	}
	if ((*problem = dynamic_problem(object)) != NULL)
		return FALSE;
	fd = keep_bytes(plugin, object, &error);
	if (fd < 0) {
		*problem = axis_plugin_clean(error->message, 400, FALSE);
		return FALSE;
	}
	*problem = check_first(self, fd);
	if (*problem != NULL) {
		close(fd);
		return FALSE;
	}
	reading = g_new0(Reading, 1);
	g_atomic_int_set(&any_loaded, 1);
	reading->path = g_strdup_printf("/proc/self/fd/%d", fd);
	reading->settings = g_array_new(FALSE, TRUE, sizeof(AxisPluginSetting));
	g_array_set_clear_func(reading->settings, setting_clear);
	reading->events = g_ptr_array_new_with_free_func(g_free);
	reading->hooks = g_ptr_array_new_with_free_func(g_free);
	reading->depends = g_ptr_array_new_with_free_func(g_free);
	reading->conflicts = g_ptr_array_new_with_free_func(g_free);
	reading->providers = g_array_new(FALSE, TRUE, sizeof(AxisPluginProvider));
	status = axis_plugin_thread_call(plugin->id, read_body, g_steal_pointer(&reading), reading_free, NULL, 0,
		(guint)g_atomic_int_get(&load_ms), &keep, &fault);
	reading = g_steal_pointer(&keep);
	/* Hung in here, it holds the loader's lock.  (A fault is told by the
	 * probe.) */
	if (status == AXIS_PLUGIN_CALL_TIMEOUT)
		axis_plugin_thread_end_process(plugin->id);
	*state = AXIS_PLUGIN_BROKEN;
	if (status == AXIS_PLUGIN_CALL_FAULT)
		*problem = g_strdup_printf("It faulted while it was loaded (%s).", axis_fault_signal_name(fault.signo));
	else if (status == AXIS_PLUGIN_CALL_TIMEOUT)
		*problem = g_strdup("It did not finish loading in time.");
	else if (status == AXIS_PLUGIN_CALL_HANDLERS)
		*problem = g_strdup("It replaced Axis's signal handlers while it was loaded.");
	else if (status != AXIS_PLUGIN_CALL_OK)
		*problem = g_strdup("Plugins cannot be loaded now: too many calls faulted or hung. Restart Axis.");
	else if (reading->problem != NULL)
		*problem = g_steal_pointer(&reading->problem);
	else
		*problem = judge(self, plugin->id, reading);
	if (status == AXIS_PLUGIN_CALL_FAULT || status == AXIS_PLUGIN_CALL_TIMEOUT || status == AXIS_PLUGIN_CALL_HANDLERS) {
		*state = AXIS_PLUGIN_FAULTED;
		g_mutex_lock(&self->lock);
		plugin->quarantined = TRUE;
		g_free(plugin->fault);
		plugin->fault = g_strdup(*problem);
		g_mutex_unlock(&self->lock);
	}
	if (*problem == NULL) {
		g_mutex_lock(&self->lock);
		take_reading(plugin, reading);
		g_free(plugin->loaded_sha256);
		plugin->loaded_sha256 = g_strdup(plugin->approved);
		g_mutex_unlock(&self->lock);
	}
	return *problem == NULL;
}

/* (change) Why @plugin cannot be active beside what is, or NULL. */
static gchar *
check_others(Plugin *plugin)
{
	AxisPluginManager *self = plugin->manager;
	g_autofree gchar *why = NULL;
	guint i;
	guint k;

	g_mutex_lock(&self->lock);
	for (i = 0; plugin->depends[i] != NULL && why == NULL; i++) {
		Plugin *other = axis_plugin_find(self, plugin->depends[i]);

		if (other == NULL || other->state != AXIS_PLUGIN_ACTIVE)
			why = g_strdup_printf("It needs the plugin \"%s\", which is not on.", plugin->depends[i]);
	}
	for (k = 0; k < self->plugins->len && why == NULL; k++) {
		Plugin *other = g_ptr_array_index(self->plugins, k);

		if (other == plugin || other->state != AXIS_PLUGIN_ACTIVE)
			continue;
		if (g_strv_contains((const gchar *const *)plugin->conflicts, other->id) ||
		    g_strv_contains((const gchar *const *)other->conflicts, plugin->id))
			why = g_strdup_printf("It cannot be on together with the plugin \"%s\".", other->id);
	}
	g_mutex_unlock(&self->lock);
	return g_steal_pointer(&why);
}

/* (change) Loads and activates an enabled plugin; its state says how it
 * went. */
static void
start_plugin(
	Plugin   *plugin,
	gboolean  recompile
){
	AxisPluginState state = AXIS_PLUGIN_BROKEN;
	g_autofree gchar *problem = NULL;
	g_autoptr(Invocation) invocation = NULL;
	gboolean there;
	g_autofree gchar *fault = NULL;

	/* A call of it that still runs may change these. */
	g_mutex_lock(&plugin->manager->lock);
	there = plugin->file != NULL;
	if (plugin->quarantined)
		fault = g_strdup(plugin->fault != NULL ? plugin->fault : "Axis ended while its code ran.");
	g_mutex_unlock(&plugin->manager->lock);
	if (!there) {
		set_state(plugin, AXIS_PLUGIN_MISSING, "Its file is gone.");
	} else if (fault != NULL) {
		set_state(plugin, AXIS_PLUGIN_QUARANTINED, fault);
	} else if (!load(plugin, recompile, &state, &problem)) {
		set_state(plugin, state, problem);
		g_message("plugin %s: not started: %s", plugin->id, problem);
	} else if ((problem = check_others(plugin)) != NULL) {
		set_state(plugin, AXIS_PLUGIN_NOT_STARTED, problem);
	} else {
		g_mutex_lock(&plugin->manager->lock);
		plugin->activating = TRUE;
		g_mutex_unlock(&plugin->manager->lock);
		invocation = axis_plugin_invoke(axis_plugin_invocation_new(plugin, OP_ACTIVATE, "activate"),
			AXIS_PLUGIN_ACTIVATE_MS, &problem);
		g_mutex_lock(&plugin->manager->lock);
		plugin->activating = FALSE;
		g_mutex_unlock(&plugin->manager->lock);
		if (invocation == NULL && no_threads()) {
			/* Not its doing. */
			set_state(plugin, AXIS_PLUGIN_NOT_STARTED, problem);
		} else if (invocation == NULL) {
			g_mutex_lock(&plugin->manager->lock);
			plugin->quarantined = TRUE;
			g_free(plugin->fault);
			plugin->fault = g_strdup(problem);
			g_mutex_unlock(&plugin->manager->lock);
			set_state(plugin, AXIS_PLUGIN_FAULTED, problem);
		} else if (!invocation->ok) {
			set_state(plugin, AXIS_PLUGIN_NOT_STARTED, invocation->reason != NULL ? invocation->reason :
				"It said that it cannot start, and not why.");
		} else {
			g_mutex_lock(&plugin->manager->lock);
			plugin->activated = TRUE;
			g_mutex_unlock(&plugin->manager->lock);
			set_state(plugin, AXIS_PLUGIN_ACTIVE, NULL);
			g_message("plugin %s %s started (sha256 %s)", plugin->id, plugin->version, plugin->loaded_sha256);
		}
	}
	refresh(plugin->manager);
	store_or_warn(plugin);
	subscribe(plugin);
}

static gboolean
no_threads(void)
{
	return axis_plugin_thread_get_lost(NULL) >= axis_plugin_thread_get_max_lost();
}

/* It faulted when it was stopped. */
static void
quarantine(
	Plugin      *plugin,
	const gchar *text
){
	g_mutex_lock(&plugin->manager->lock);
	plugin->quarantined = TRUE;
	g_free(plugin->fault);
	plugin->fault = g_strdup(text);
	g_mutex_unlock(&plugin->manager->lock);
	store_fault(plugin);
}

/* (change) What of @plugin's is held is let go by its being switched off. */
static void
forget_holds(Plugin *plugin)
{
	const gchar *params[1];

	params[0] = plugin->id;
	(void)axis_db_pool_exec(plugin->manager->pool, "DELETE FROM plugin_hold WHERE plugin_id = $1", 1, params, NULL, NULL);
}

/* (change) */
static void
stop_plugin(
	Plugin          *plugin,
	AxisPluginState  state,
	const gchar     *text
){
	gboolean was;
	g_autofree gchar *problem = NULL;
	g_autoptr(Invocation) said = NULL;
	guint i;

	g_mutex_lock(&plugin->manager->lock);
	was = plugin->activated;
	plugin->activated = FALSE;
	g_mutex_unlock(&plugin->manager->lock);
	set_state(plugin, state, text);
	refresh(plugin->manager);
	subscribe(plugin);
	g_mutex_lock(&plugin->manager->lock);
	was = was && !plugin->quarantined;
	g_mutex_unlock(&plugin->manager->lock);
	if (!was)
		return;
	/* No new call begins; those in flight are waited for, a while. */
	for (i = 0; i < 5000 && g_atomic_int_get(&plugin->running) > 0; i++)
		g_usleep(1000);
	said = axis_plugin_invoke(axis_plugin_invocation_new(plugin, OP_DEACTIVATE, "deactivate"),
		AXIS_PLUGIN_ACTIVATE_MS, &problem);
	if (problem != NULL && !no_threads())
		quarantine(plugin, problem);
}

/* (change) Starts those that are enabled, dependencies first: rounds until
 * one starts nothing.  At the start of the daemon (@all) each is tried;
 * later only those that wait for another, or whose file came back. */
static void
start_enabled(
	AxisPluginManager *self,
	gboolean           all
){
	gboolean again = TRUE;
	guint round;
	guint i;

	for (round = 0; again && round <= self->plugins->len && !g_cancellable_is_cancelled(self->cancellable); round++) {
		again = FALSE;
		for (i = 0; i < self->plugins->len; i++) {
			Plugin *plugin = g_ptr_array_index(self->plugins, i);
			gboolean waits;

			g_mutex_lock(&self->lock);
			waits = plugin->enabled && plugin->state != AXIS_PLUGIN_ACTIVE && ((all && round == 0) ||
				(plugin->state == AXIS_PLUGIN_NOT_STARTED && plugin->info != NULL && plugin->depends[0] != NULL) ||
				(plugin->state == AXIS_PLUGIN_MISSING && plugin->file != NULL) ||
				(plugin->state == AXIS_PLUGIN_CHANGED && g_strcmp0(plugin->sha256, plugin->approved) == 0));
			g_mutex_unlock(&self->lock);
			if (!waits)
				continue;
			start_plugin(plugin, FALSE);
			again = again || state_of(plugin) == AXIS_PLUGIN_ACTIVE;
		}
	}
}

gchar *
axis_plugin_manager_get_dir_problem(AxisPluginManager *self)
{
	g_autofree gchar *problem = NULL;

	g_mutex_lock(&self->lock);
	problem = g_strdup(self->dir_problem);
	g_mutex_unlock(&self->lock);
	return g_steal_pointer(&problem);
}

gchar *
axis_plugin_manager_get_safe_text(AxisPluginManager *self)
{
	/* (Both are set when it is made, and never changed.) */
	return self->safe ? g_strdup(SAFE_TEXT(self)) : NULL;
}

/* (change) What is in one folder. */
static void
look_into(
	AxisPluginManager *self,
	const gchar       *path,
	gboolean           built_in
){
	static const gchar *const suffixes[] = { ".so", ".c", NULL };
	g_autoptr(GError) error = NULL;
	guint pass;
	g_auto(GStrv) names = NULL;
	gint dir;
	guint i;

	if (path == NULL)
		return;
	dir = axis_plugin_trust_open_dir(path, &error);
	if (dir >= 0)
		names = axis_plugin_trust_list(dir, suffixes, &error);
	if (names == NULL) {
		if (!built_in) {
			g_mutex_lock(&self->lock);
			g_free(self->dir_problem);
			self->dir_problem = axis_plugin_clean(error->message, 500, FALSE);
			g_mutex_unlock(&self->lock);
		}
		g_message("plugins: the folder %s is not read: %s", path, error->message);
		if (dir >= 0)
			close(dir);
		return;
	}
	/* Built ones first, then sources; each time those that can be read. */
	for (pass = 0; pass < 4; pass++)
	for (i = 0; names[i] != NULL; i++) {
		gboolean source = g_str_has_suffix(names[i], ".c");
		g_autofree gchar *id = g_strndup(names[i], strlen(names[i]) - (source ? 2 : 3));
		g_autofree gchar *sha256 = NULL;
		g_autoptr(GBytes) bytes = NULL;
		g_autoptr(GError) local = NULL;
		Plugin *plugin;

		if (!id_valid(id) || source != ((pass & 1) != 0))
			continue;
		bytes = axis_plugin_trust_read(dir, names[i], &sha256, &local);
		if ((bytes == NULL) != (pass >= 2))
			continue;
		if (bytes == NULL)
			g_message("plugins: %s", local->message);
		g_mutex_lock(&self->lock);
		plugin = ensure(self, id);
		/* Found already: Axis's own before an administrator's of the same
		 * name, and a built one before its source. */
		if (plugin->file == NULL) {
			plugin->file = g_strdup(names[i]);
			plugin->built_in = built_in;
			plugin->source = source;
			g_free(plugin->sha256);
			plugin->sha256 = g_steal_pointer(&sha256);
			if (local != NULL) {
				g_free(plugin->text);
				plugin->text = g_strdup(local->message);
			}
		}
		g_mutex_unlock(&self->lock);
	}
	close(dir);
}

/* (change) */
static void
look(AxisPluginManager *self)
{
	guint i;

	g_mutex_lock(&self->lock);
	for (i = 0; i < self->plugins->len; i++) {
		Plugin *plugin = g_ptr_array_index(self->plugins, i);

		g_clear_pointer(&plugin->file, g_free);
		g_clear_pointer(&plugin->sha256, g_free);
	}
	g_clear_pointer(&self->dir_problem, g_free);
	g_mutex_unlock(&self->lock);
	look_into(self, self->built_in_dir, TRUE);
	look_into(self, self->plugin_dir, FALSE);
	g_mutex_lock(&self->lock);
	for (i = 0; i < self->plugins->len; i++) {
		Plugin *plugin = g_ptr_array_index(self->plugins, i);

		if (plugin->state == AXIS_PLUGIN_MISSING && plugin->file != NULL && !plugin->enabled)
			plugin->state = AXIS_PLUGIN_OFF;
		else if (plugin->state == AXIS_PLUGIN_OFF && plugin->file == NULL)
			plugin->state = AXIS_PLUGIN_MISSING;
	}
	g_mutex_unlock(&self->lock);
}

static gboolean
read_rows(
	AxisPluginManager  *self,
	GError            **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	guint i;

	if (!axis_db_pool_exec(self->pool, "SELECT id, enabled, sha256, settings::text, fault_text, quarantined, unclean,"
	        " array_to_string(hooks, ' '), approved_by, about::text FROM plugin ORDER BY id", 0, NULL, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		Plugin *plugin;
		gint64 unclean = 0;
		const gchar *hooks = axis_db_result_get_text(rows, i, 7);

		if (!id_valid(axis_db_result_get_text(rows, i, 0)))
			continue;
		plugin = ensure(self, axis_db_result_get_text(rows, i, 0));
		axis_db_result_get_boolean(rows, i, 1, &plugin->enabled);
		plugin->approved = g_strdup(axis_db_result_get_text(rows, i, 2));
		read_values(plugin->values, axis_db_result_get_text(rows, i, 3));
		plugin->fault = g_strdup(axis_db_result_get_text(rows, i, 4));
		axis_db_result_get_boolean(rows, i, 5, &plugin->quarantined);
		axis_db_result_get_int64(rows, i, 6, &unclean);
		plugin->unclean = (gint)unclean;
		plugin->guards = g_strsplit(hooks != NULL ? hooks : "", " ", -1);
		plugin->approved_by = g_strdup(axis_db_result_get_text(rows, i, 8));
		read_about(plugin, axis_db_result_get_text(rows, i, 9));
	}
	return TRUE;
}

/* What the last run left in the journal.  A call whose fault ended it: the
 * plugin is put in quarantine.  One that merely ran then: counted. */
static void
read_journal(
	AxisPluginManager *self,
	GArray            *left
){
	guint i;

	for (i = 0; i < left->len; i++) {
		const AxisPluginJournalEntry *entry = &g_array_index(left, AxisPluginJournalEntry, i);
		Plugin *plugin = axis_plugin_find(self, entry->id);

		if (plugin == NULL)
			continue;
		if (entry->owed) {
			plugin->quarantined = TRUE;
			if (plugin->fault == NULL)
				plugin->fault = g_strdup("It faulted, and Axis could not store it then.");
			store_or_warn(plugin);
			continue;
		}
		if (entry->abandoned && !entry->fatal && !entry->host)
			continue;
		plugin->unclean++;
		/* Axis's own code faulted in a call of it: Axis's crash, which its
		 * report shows, and not the plugin's at first.  Again and again in
		 * its calls, it is what the plugin gives Axis, or a heap it damaged:
		 * without it Axis starts. */
		if (entry->host && !entry->fatal && plugin->unclean < AXIS_PLUGIN_MAX_UNCLEAN) {
			g_warning("plugin %s: Axis ended by a fault of its own code during a call of this plugin, %d time%s in a row; "
				"the plugin is not blamed yet (see the crash report)", plugin->id, plugin->unclean,
				plugin->unclean == 1 ? "" : "s");
		} else if (entry->host && !entry->fatal) {
			plugin->quarantined = TRUE;
			g_free(plugin->fault);
			plugin->fault = g_strdup("Axis's own code faulted during its calls several times in a row: what it gives Axis, "
				"or memory it damaged, may be the cause.");
			g_warning("plugin %s: %s It is in quarantine.", plugin->id, plugin->fault);
		} else if (!entry->fatal && plugin->unclean < AXIS_PLUGIN_MAX_UNCLEAN) {
			g_message("plugin %s: its code ran when Axis last ended, %d time%s in a row", plugin->id, plugin->unclean,
				plugin->unclean == 1 ? "" : "s");
		} else {
			plugin->quarantined = TRUE;
			g_free(plugin->fault);
			plugin->fault = g_strdup(entry->fatal ? "A fault in its code ended Axis." :
				"Axis ended several times while its code ran.");
			g_warning("plugin %s: %s It is in quarantine.", plugin->id, plugin->fault);
		}
		store_or_warn(plugin);
	}
	/* A plugin that was not running when Axis ended starts its count anew. */
	for (i = 0; i < self->plugins->len; i++) {
		Plugin *plugin = g_ptr_array_index(self->plugins, i);
		gboolean there = FALSE;
		guint k;

		for (k = 0; k < left->len; k++)
			there = there || strcmp(g_array_index(left, AxisPluginJournalEntry, k).id, plugin->id) == 0;
		if (!there && plugin->unclean > 0) {
			plugin->unclean = 0;
			store_or_warn(plugin);
		}
	}
}

/* (change) What was compiled for a version that is no longer approved. */
static void
remove_old_objects(AxisPluginManager *self)
{
	g_autoptr(GDir) dir = g_dir_open(self->data_dir, 0, NULL);
	const gchar *name;
	guint i;

	while (dir != NULL && (name = g_dir_read_name(dir)) != NULL) {
		g_autofree gchar *path = NULL;
		gboolean used = FALSE;

		if (strlen(name) != 67 || !g_str_has_suffix(name, ".so"))
			continue;
		for (i = 0; i < self->plugins->len && !used; i++) {
			const Plugin *plugin = g_ptr_array_index(self->plugins, i);

			used = plugin->object_key != NULL && strncmp(name, plugin->object_key, 64) == 0;
		}
		path = g_build_filename(self->data_dir, name, NULL);
		if (!used)
			(void)g_unlink(path);
	}
}

AxisPluginManager *
axis_plugin_manager_new(
	const AxisPluginConfig  *config,
	GError                 **error
){
	AxisPluginManager *self;
	g_autoptr(GArray) left = NULL;
	g_autoptr(GError) local = NULL;
	g_autoptr(GError) journal_error = NULL;

	g_return_val_if_fail(g_atomic_pointer_get(&axis_plugin_current) == NULL, NULL);

	/* Safe mode loads no plugin's code: nothing to guard, and no handler is
	 * added. */
	if (!config->safe && !axis_fault_guard_init()) {
		g_set_error(error, AXIS_ERROR, AXIS_ERROR_CONFIG, "the fault guard could not be installed: %s",
			axis_fault_guard_get_problem() != NULL ? axis_fault_guard_get_problem() : "a signal handler was refused");
		return NULL;
	}
	self = g_new0(AxisPluginManager, 1);
	g_mutex_init(&self->lock);
	g_mutex_init(&self->change);
	g_cond_init(&self->wake);
	g_queue_init(&self->notes);
	self->in_flight = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	self->cancellable = g_cancellable_new();
	self->plugins = g_ptr_array_new();
	self->pool = config->pool;
	self->built_in_dir = g_strdup(config->built_in_dir);
	self->own_sha256 = g_strdupv((gchar **)config->own_sha256);
	self->plugin_dir = g_strdup(config->plugin_dir != NULL && *config->plugin_dir != '\0' ? config->plugin_dir : NULL);
	self->data_dir = g_strdup(config->data_dir);
	self->data_dir_fd = config->data_dir_fd;
	self->safe = config->safe;
	self->safe_text = g_strdup(config->safe_text);
	self->scripts_unconfined = config->scripts_unconfined;
	self->checker = g_strdup(config->checker);
	self->request = config->request;
	self->request_data = config->request_data;
	self->compiler = axis_plugin_compiler_new(config->cc, config->include_dir != NULL ? config->include_dir :
		AXIS_PLUGIN_INCLUDE_DIR, config->data_dir, &local);
	if (self->compiler == NULL)
		self->compiler_problem = g_strdup(local->message);
	if (!read_rows(self, error) || (!axis_plugin_journal_open(config->data_dir_fd, JOURNAL, &left, &journal_error) &&
	        !self->safe)) {
		if (journal_error != NULL)
			g_propagate_error(error, g_steal_pointer(&journal_error));
		/* Nothing was loaded: there is nothing that could use it. */
		g_ptr_array_unref(self->plugins);
		axis_plugin_compiler_free(self->compiler);
		g_free(self);
		return NULL;
	}
	g_mutex_lock(&self->change);
	/* The way out when nothing else starts does without it. */
	if (left != NULL) {
		read_journal(self, left);
		axis_plugin_journal_begin();
	} else if (journal_error != NULL) {
		g_warning("plugins: %s", journal_error->message);
	}
	g_atomic_int_set(&self->n_holds, 1);
	g_atomic_int_set(&axis_plugin_stopped_bits, 0);
	look(self);
	g_atomic_pointer_set(&axis_plugin_current, self);
	/* A stop that came until now found no manager to cancel; one that comes
	 * from now on does. */
	if (config->stop != NULL && g_atomic_int_get(config->stop) != 0)
		axis_plugin_manager_cancel(self);
	if (self->safe) {
		guint i;

		for (i = 0; i < self->plugins->len; i++) {
			Plugin *plugin = g_ptr_array_index(self->plugins, i);

			if (plugin->enabled) {
				set_state(plugin, AXIS_PLUGIN_NOT_STARTED, SAFE_TEXT(self));
				subscribe(plugin);
			}
		}
		refresh(self);
	} else {
		self->start_until = g_get_monotonic_time() + START_MS * 1000;
		start_enabled(self, TRUE);
		self->start_until = 0;
		refresh(self);
		remove_old_objects(self);
	}
	g_mutex_unlock(&self->change);
	return self;
}

void
axis_plugin_manager_start(AxisPluginManager *self)
{
	self->thread = g_thread_new("axis-plugin-events", axis_plugin_deliver_main, self);
}

void
axis_plugin_manager_set_paused(
	AxisPluginManager *self,
	gboolean           paused
){
	g_mutex_lock(&self->lock);
	self->paused = paused;
	g_cond_broadcast(&self->wake);
	g_mutex_unlock(&self->lock);
}

void
axis_plugin_manager_cancel(AxisPluginManager *self)
{
	guint i;

	if (self == NULL)
		self = g_atomic_pointer_get(&axis_plugin_current);
	if (self == NULL)
		return;
	g_mutex_lock(&self->lock);
	self->stopping = TRUE;
	g_cond_broadcast(&self->wake);
	for (i = 0; i < self->plugins->len; i++) {
		Plugin *plugin = g_ptr_array_index(self->plugins, i);

		/* (Cancelled outside the lock would need a copy; a script's runner
		 * has no handler connected to it, and only polls it.) */
		if (plugin->cancellable != NULL)
			g_cancellable_cancel(plugin->cancellable);
	}
	g_mutex_unlock(&self->lock);
	g_cancellable_cancel(self->cancellable);
}

gboolean
axis_plugin_any_guards(
	AxisDbPool  *pool,
	gboolean    *guards,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;

	*guards = FALSE;
	if (!axis_db_pool_exec(pool, "SELECT 1 FROM plugin WHERE enabled AND hooks && ARRAY['import.decide', 'replace.before',"
	        " 'purge.before', 'convert.before'] LIMIT 1", 0, NULL, &rows, error))
		return FALSE;
	*guards = axis_db_result_get_n_rows(rows) > 0;
	return TRUE;
}

void
axis_plugin_manager_stop(AxisPluginManager *self)
{
	guint i;

	if (self == NULL)
		return;
	axis_plugin_manager_cancel(self);
	if (self->thread != NULL)
		g_thread_join(self->thread);
	self->thread = NULL;
	g_mutex_lock(&self->change);
	self->stopped = TRUE;
	for (i = 0; i < self->plugins->len; i++) {
		Plugin *plugin = g_ptr_array_index(self->plugins, i);
		g_autofree gchar *problem = NULL;
		g_autoptr(Invocation) said = NULL;

		if (state_of(plugin) != AXIS_PLUGIN_ACTIVE)
			continue;
		/* Its subscriptions stay: what changes while Axis is down is told
		 * when it is up again. */
		set_state(plugin, AXIS_PLUGIN_NOT_STARTED, NULL);
		said = axis_plugin_invoke(axis_plugin_invocation_new(plugin, OP_DEACTIVATE, "deactivate"),
			2000, &problem);
		if (problem != NULL && !no_threads())
			quarantine(plugin, problem);
	}
	g_mutex_unlock(&self->change);
	/* A job that did not end in time may still come to a guard. */
	g_atomic_int_set(&axis_plugin_stopped_bits, g_atomic_int_get(&self->hook_bits));
	g_atomic_pointer_set(&axis_plugin_current, NULL);
	retire(self);
	/* An orderly end: what still runs did not end it. */
	axis_plugin_journal_clean();
}

gboolean
axis_plugin_manager_is_busy(AxisPluginManager *self)
{
	gboolean busy;

	g_mutex_lock(&self->lock);
	busy = self->deliverers > 0;
	g_mutex_unlock(&self->lock);
	return busy;
}

void
axis_plugin_forget_subscriptions(AxisDbPool *pool)
{
	g_autoptr(GError) error = NULL;

	if (!axis_db_pool_exec(pool, "DELETE FROM plugin_subscription", 0, NULL, NULL, &error))
		g_warning("plugins: the subscriptions could not be removed: %s", error->message);
}

/* ── For the pages ──────────────────────────────────────────────── */

void
axis_plugin_view_free(AxisPluginView *view)
{
	guint i;

	if (view == NULL)
		return;
	for (i = 0; i < view->n_settings; i++) {
		setting_clear(&view->settings[i]);
		g_free(view->values[i]);
	}
	g_free(view->settings);
	g_free(view->values);
	g_free(view->is_set);
	g_free(view->id);
	g_free(view->name);
	g_free(view->version);
	g_free(view->licence);
	g_free(view->description);
	g_free(view->file);
	g_free(view->text);
	g_free(view->sha256);
	g_free(view->approved);
	g_free(view->approved_by);
	g_free(view->fault);
	g_strfreev(view->events);
	g_strfreev(view->hooks);
	g_strfreev(view->scripts);
	g_free(view);
}

/* (lock) */
static AxisPluginView *
view_of(Plugin *plugin)
{
	g_autoptr(AxisPluginView) view = g_new0(AxisPluginView, 1);
	guint i;

	view->id = g_strdup(plugin->id);
	view->name = g_strdup(plugin->name != NULL ? plugin->name : plugin->id);
	view->version = g_strdup(plugin->version != NULL ? plugin->version : "");
	view->licence = g_strdup(plugin->licence != NULL ? plugin->licence : "");
	view->description = g_strdup(plugin->description != NULL ? plugin->description : "");
	if (plugin->built_in && plugin->name == NULL) {
		const gchar *name;
		const gchar *description;

		/* What Axis's own are need not be found out from them. */
		if (axis_plugin_catalogue_own(plugin->id, &name, &description)) {
			g_free(view->name);
			g_free(view->description);
			view->name = g_strdup(name);
			view->description = g_strdup(description);
		}
	}
	view->file = g_strdup(plugin->file);
	view->built_in = plugin->built_in;
	view->source = plugin->source;
	view->enabled = plugin->enabled;
	view->loaded = plugin->info != NULL;
	view->state = plugin->state;
	view->text = g_strdup(plugin->text);
	view->sha256 = g_strdup(plugin->sha256);
	view->approved = g_strdup(plugin->approved);
	view->approved_by = g_strdup(plugin->approved_by);
	view->fault = g_strdup(plugin->fault);
	view->lost_threads = axis_plugin_thread_get_lost_of(plugin->id);
	view->events = plugin->events != NULL ? g_strdupv(plugin->events) : g_new0(gchar *, 1);
	view->hooks = plugin->hooks != NULL ? g_strdupv(plugin->hooks) : g_new0(gchar *, 1);
	view->provides = plugin->providers != NULL && plugin->providers->len > 0;
	view->n_settings = plugin->n_settings;
	view->settings = g_new0(AxisPluginSetting, view->n_settings + 1);
	view->values = g_new0(gchar *, view->n_settings + 1);
	view->is_set = g_new0(gboolean, view->n_settings + 1);
	for (i = 0; i < view->n_settings; i++) {
		const AxisPluginSetting *from = &plugin->settings[i];
		AxisPluginSetting *to = &view->settings[i];
		const gchar *value = g_hash_table_lookup(plugin->values, from->key);

		*to = *from;
		to->key = g_strdup(from->key);
		to->label = g_strdup(from->label);
		to->help = g_strdup(from->help);
		to->default_value = g_strdup(from->default_value);
		to->choices = g_strdup(from->choices);
		view->is_set[i] = value != NULL && *value != '\0';
		if (from->type != AXIS_PLUGIN_SETTING_SECRET)
			view->values[i] = g_strdup(value != NULL ? value : from->default_value);
	}
	return g_steal_pointer(&view);
}

GPtrArray *
axis_plugin_manager_list(AxisPluginManager *self)
{
	g_autoptr(GPtrArray) list = g_ptr_array_new_with_free_func((GDestroyNotify)axis_plugin_view_free);
	guint i;

	g_mutex_lock(&self->lock);
	for (i = 0; i < self->plugins->len; i++) {
		Plugin *plugin = g_ptr_array_index(self->plugins, i);

		/* A file that was there once, and that nobody approved. */
		if (plugin->file != NULL || plugin->approved != NULL || plugin->info != NULL)
			g_ptr_array_add(list, view_of(plugin));
	}
	g_mutex_unlock(&self->lock);
	return g_steal_pointer(&list);
}

AxisPluginView *
axis_plugin_manager_get(
	AxisPluginManager *self,
	const gchar       *id
){
	g_autoptr(AxisPluginView) view = NULL;
	Plugin *plugin;

	g_mutex_lock(&self->lock);
	plugin = axis_plugin_find(self, id);
	if (plugin != NULL)
		view = view_of(plugin);
	g_mutex_unlock(&self->lock);
	if (view != NULL)
		view->scripts = axis_plugin_list_scripts(self);
	return g_steal_pointer(&view);
}

AxisDbPool *
axis_plugin_manager_get_pool(AxisPluginManager *self)
{
	return self->pool;
}

void
axis_plugin_manager_rescan(AxisPluginManager *self)
{
	guint i;

	g_mutex_lock(&self->change);
	if (stopped(self, NULL)) {
		g_mutex_unlock(&self->change);
		return;
	}
	look(self);
	/* One whose file is no longer the approved one is stopped; the code
	 * that runs is not the code that is there. */
	for (i = 0; !self->safe && i < self->plugins->len; i++) {
		Plugin *plugin = g_ptr_array_index(self->plugins, i);

		if (!plugin->enabled)
			continue;
		if (state_of(plugin) == AXIS_PLUGIN_ACTIVE && plugin->file == NULL)
			stop_plugin(plugin, AXIS_PLUGIN_MISSING, "Its file is gone.");
		else if (state_of(plugin) == AXIS_PLUGIN_ACTIVE && g_strcmp0(plugin->sha256, plugin->approved) != 0)
			stop_plugin(plugin, AXIS_PLUGIN_CHANGED,
				"Its file has changed since it was approved. Look at the change, and approve it again.");
	}
	if (!self->safe)
		start_enabled(self, FALSE);
	refresh(self);
	g_mutex_unlock(&self->change);
}

/* (change) Nothing is started, or begun to be stopped, once Axis is. */
static gboolean
stopped(
	AxisPluginManager  *self,
	GError            **error
){
	if (self->stopped || g_cancellable_is_cancelled(self->cancellable)) {
		g_set_error_literal(error, AXIS_ERROR, AXIS_ERROR_CONFIG, "Axis is stopping.");
		return TRUE;
	}
	return FALSE;
}

static Plugin *
find_for(
	AxisPluginManager  *self,
	const gchar        *id,
	GError            **error
){
	Plugin *plugin;

	g_mutex_lock(&self->lock);
	plugin = axis_plugin_find(self, id);
	g_mutex_unlock(&self->lock);
	if (plugin == NULL)
		g_set_error_literal(error, AXIS_ERROR, AXIS_ERROR_CONFIG, "There is no such plugin.");
	return plugin;
}

gboolean
axis_plugin_manager_enable(
	AxisPluginManager  *self,
	const gchar        *id,
	const gchar        *sha256,
	const gchar        *user,
	GError            **error
){
	Plugin *plugin = find_for(self, id, error);
	gboolean ok = FALSE;

	if (plugin == NULL)
		return FALSE;
	g_mutex_lock(&self->change);
	look(self);
	if (stopped(self, error)) {
		/* (Said.) */
	} else if (plugin->file == NULL || plugin->sha256 == NULL) {
		g_set_error_literal(error, AXIS_ERROR, AXIS_ERROR_CONFIG, "Its file is gone or cannot be read.");
	} else if (g_strcmp0(plugin->sha256, sha256) != 0) {
		g_set_error_literal(error, AXIS_ERROR, AXIS_ERROR_CONFIG,
			"The file has changed since the page was shown. Look at it again before you approve it.");
	} else {
		g_autofree gchar *approved = NULL;
		g_autofree gchar *approved_by = NULL;
		g_autofree gchar *fault = NULL;
		gboolean quarantined;
		gboolean enabled;
		gint unclean;

		/* Stored first.  When that fails all is as it was, and what it
		 * guards stays guarded. */
		g_mutex_lock(&self->lock);
		enabled = plugin->enabled;
		quarantined = plugin->quarantined;
		unclean = plugin->unclean;
		approved = g_steal_pointer(&plugin->approved);
		approved_by = g_steal_pointer(&plugin->approved_by);
		fault = g_steal_pointer(&plugin->fault);
		plugin->enabled = TRUE;
		plugin->approved = g_strdup(sha256);
		plugin->approved_by = g_strndup(user != NULL ? user : "", 200);
		plugin->quarantined = FALSE;
		plugin->unclean = 0;
		g_mutex_unlock(&self->lock);
		ok = store(plugin, error);
		if (!ok) {
			g_mutex_lock(&self->lock);
			plugin->enabled = enabled;
			plugin->quarantined = quarantined;
			plugin->unclean = unclean;
			g_free(plugin->approved);
			plugin->approved = g_steal_pointer(&approved);
			g_free(plugin->approved_by);
			plugin->approved_by = g_steal_pointer(&approved_by);
			g_free(plugin->fault);
			plugin->fault = g_steal_pointer(&fault);
			refresh_locked(self);
			g_mutex_unlock(&self->lock);
		} else {
			if (state_of(plugin) == AXIS_PLUGIN_ACTIVE)
				stop_plugin(plugin, AXIS_PLUGIN_NOT_STARTED, NULL);
			if (self->safe) {
				set_state(plugin, AXIS_PLUGIN_NOT_STARTED, SAFE_TEXT(self));
			} else {
				start_plugin(plugin, FALSE);
				start_enabled(self, FALSE);
			}
		}
	}
	g_mutex_unlock(&self->change);
	return ok;
}

gboolean
axis_plugin_manager_disable(
	AxisPluginManager  *self,
	const gchar        *id,
	GError            **error
){
	Plugin *plugin = find_for(self, id, error);
	gboolean ok;
	guint i;

	if (plugin == NULL)
		return FALSE;
	g_mutex_lock(&self->change);
	if (stopped(self, error)) {
		g_mutex_unlock(&self->change);
		return FALSE;
	}
	/* What runs is stopped whatever the database says: a person who sees it
	 * misbehave must be able to.  What it guards is let go only when it is
	 * known for good that it is off. */
	set_state(plugin, AXIS_PLUGIN_NOT_STARTED, NULL);
	g_mutex_lock(&self->lock);
	plugin->enabled = FALSE;
	g_mutex_unlock(&self->lock);
	ok = store(plugin, error);
	if (!ok) {
		g_mutex_lock(&self->lock);
		plugin->enabled = TRUE;
		refresh_locked(self);
		g_mutex_unlock(&self->lock);
		stop_plugin(plugin, AXIS_PLUGIN_NOT_STARTED, "It was stopped, and that it is off could not be stored.");
		g_mutex_unlock(&self->change);
		return FALSE;
	}
	stop_plugin(plugin, plugin->file != NULL ? AXIS_PLUGIN_OFF : AXIS_PLUGIN_MISSING, NULL);
	forget_holds(plugin);
	/* What needed it stops too. */
	for (i = 0; i < self->plugins->len; i++) {
		Plugin *other = g_ptr_array_index(self->plugins, i);

		if (other->state == AXIS_PLUGIN_ACTIVE && g_strv_contains((const gchar *const *)other->depends, id)) {
			g_autofree gchar *text = g_strdup_printf("It needs the plugin \"%s\", which is not on.", id);

			stop_plugin(other, AXIS_PLUGIN_NOT_STARTED, text);
			i = (guint)-1; /* again from the start: it may have been needed */
		}
	}
	refresh(self);
	g_mutex_unlock(&self->change);
	return ok;
}

gboolean
axis_plugin_manager_retry(
	AxisPluginManager  *self,
	const gchar        *id,
	gboolean            recompile,
	GError            **error
){
	Plugin *plugin = find_for(self, id, error);

	if (plugin == NULL)
		return FALSE;
	g_mutex_lock(&self->change);
	if (stopped(self, error)) {
		g_mutex_unlock(&self->change);
		return FALSE;
	}
	if (!plugin->enabled || self->safe) {
		g_set_error_literal(error, AXIS_ERROR, AXIS_ERROR_CONFIG, self->safe ? SAFE_TEXT(self) :
			"It is not enabled.");
		g_mutex_unlock(&self->change);
		return FALSE;
	}
	look(self);
	stop_plugin(plugin, AXIS_PLUGIN_NOT_STARTED, NULL);
	g_mutex_lock(&self->lock);
	plugin->quarantined = FALSE;
	plugin->unclean = 0;
	g_clear_pointer(&plugin->fault, g_free);
	g_mutex_unlock(&self->lock);
	start_plugin(plugin, recompile);
	start_enabled(self, FALSE);
	g_mutex_unlock(&self->change);
	return TRUE;
}

/* (change) Stores @plugin's values as they are, or puts @former (transfer
 * full) back. */
static gboolean
store_values(
	Plugin      *plugin,
	GHashTable  *former,
	GError     **error
){
	g_autoptr(GHashTable) before = former;
	AxisPluginState state = state_of(plugin);

	/* What it is asked, and holds, follows what it is set to do. */
	g_mutex_lock(&plugin->manager->lock);
	narrow_hooks_locked(plugin);
	refresh_locked(plugin->manager);
	g_mutex_unlock(&plugin->manager->lock);
	if (store(plugin, error)) {
		if (plugin->enabled && !plugin->manager->safe &&
		    (state == AXIS_PLUGIN_ACTIVE || state == AXIS_PLUGIN_NOT_STARTED)) {
			stop_plugin(plugin, AXIS_PLUGIN_NOT_STARTED, NULL);
			start_plugin(plugin, FALSE);
			start_enabled(plugin->manager, FALSE);
		}
		return TRUE;
	}
	g_mutex_lock(&plugin->manager->lock);
	g_hash_table_unref(plugin->values);
	plugin->values = g_steal_pointer(&before);
	narrow_hooks_locked(plugin);
	refresh_locked(plugin->manager);
	g_mutex_unlock(&plugin->manager->lock);
	return FALSE;
}

static GHashTable *
copy_values(GHashTable *from)
{
	g_autoptr(GHashTable) to = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	GHashTableIter iter;
	gpointer key;
	gpointer value;

	g_hash_table_iter_init(&iter, from);
	while (g_hash_table_iter_next(&iter, &key, &value))
		g_hash_table_insert(to, g_strdup(key), g_strdup(value));
	return g_steal_pointer(&to);
}

gboolean
axis_plugin_manager_set_settings(
	AxisPluginManager   *self,
	const gchar         *id,
	const gchar *const  *names,
	const gchar *const  *values,
	GError             **error
){
	Plugin *plugin = find_for(self, id, error);
	g_autoptr(GHashTable) next = NULL;
	g_autoptr(GHashTable) before = NULL;
	gboolean ok;
	guint i;

	if (plugin == NULL)
		return FALSE;
	g_mutex_lock(&self->change);
	if (stopped(self, error)) {
		g_mutex_unlock(&self->change);
		return FALSE;
	}
	g_mutex_lock(&self->lock);
	next = copy_values(plugin->values);
	g_mutex_unlock(&self->lock);
	for (i = 0; names[i] != NULL; i++) {
		const AxisPluginSetting *info = axis_plugin_setting(plugin, names[i]);

		if (info == NULL) {
			g_set_error_literal(error, AXIS_ERROR, AXIS_ERROR_SETTING, "The plugin has no such setting.");
			break;
		}
		/* Not shown, so sent empty when it is to stay. */
		if (info->type == AXIS_PLUGIN_SETTING_SECRET && *values[i] == '\0')
			continue;
		if (!check_value(self, info, values[i], error))
			break;
		g_hash_table_replace(next, g_strdup(names[i]), g_strdup(values[i]));
	}
	if (names[i] != NULL) {
		g_mutex_unlock(&self->change);
		return FALSE;
	}
	g_mutex_lock(&self->lock);
	before = g_steal_pointer(&plugin->values);
	plugin->values = g_steal_pointer(&next);
	g_mutex_unlock(&self->lock);
	ok = store_values(plugin, g_steal_pointer(&before), error);
	g_mutex_unlock(&self->change);
	return ok;
}

gboolean
axis_plugin_manager_clear_secret(
	AxisPluginManager  *self,
	const gchar        *id,
	const gchar        *key,
	GError            **error
){
	Plugin *plugin = find_for(self, id, error);
	const AxisPluginSetting *info;
	g_autoptr(GHashTable) before = NULL;
	gboolean ok;

	if (plugin == NULL)
		return FALSE;
	g_mutex_lock(&self->change);
	if (stopped(self, error)) {
		g_mutex_unlock(&self->change);
		return FALSE;
	}
	info = axis_plugin_setting(plugin, key);
	if (info == NULL || info->type != AXIS_PLUGIN_SETTING_SECRET) {
		g_mutex_unlock(&self->change);
		g_set_error_literal(error, AXIS_ERROR, AXIS_ERROR_SETTING, "The plugin has no such secret.");
		return FALSE;
	}
	g_mutex_lock(&self->lock);
	before = copy_values(plugin->values);
	g_hash_table_remove(plugin->values, key);
	g_mutex_unlock(&self->lock);
	ok = store_values(plugin, g_steal_pointer(&before), error);
	g_mutex_unlock(&self->change);
	return ok;
}

void
axis_plugin_manager_each_provider(
	AxisPluginManager *self,
	void             (*func)(const gchar *id, const AxisPluginProvider *provider, gpointer data),
	gpointer           data
){
	g_autoptr(GPtrArray) list = axis_plugin_snapshot(self);
	guint i;
	guint k;

	for (i = 0; i < list->len; i++) {
		Plugin *plugin = g_ptr_array_index(list, i);

		for (k = 0; k < plugin->providers->len; k++)
			func(plugin->id, &g_array_index(plugin->providers, AxisPluginProvider, k), data);
	}
}
