/*
 * axis-plugin-deliver.c - events brought to the plugins that asked for them
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * At least once, and in order for one entity (one download, one conversion):
 * a delivery is not made while an earlier one of the same plugin and entity
 * waits.  A plugin that is slow holds up itself alone, one round at a time.
 * Nothing is locked in the database while a plugin runs: there is one daemon,
 * and one thread that delivers.
 */

#include "plugin/axis-plugin-private.h"

#include <stdarg.h>
#include <string.h>

#include <json-glib/json-glib.h>

#include "axis-version.h"
#include "core/axis-error.h"

#define POLL_MS      2000
#define BATCH        20
#define PRUNE_S      G_GINT64_CONSTANT(3600)
#define TICK_S       G_GINT64_CONSTANT(30)

typedef struct
{
	gchar *event;
	gchar *fields; /* JSON */
} Note;

static void
note_free(Note *note)
{
	g_free(note->event);
	g_free(note->fields);
	g_free(note);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Note, note_free)

void
axis_plugin_note(
	const gchar *event,
	const gchar *field,
	...
){
	AxisPluginManager *self = g_atomic_pointer_get(&axis_plugin_current);
	g_autoptr(JsonNode) node = NULL;
	JsonObject *object;
	const gchar *name = field;
	va_list args;
	g_autoptr(Note) note = NULL;

	if (self == NULL)
		return;
	node = json_node_new(JSON_NODE_OBJECT);
	object = json_object_new();
	va_start(args, field);
	while (name != NULL) {
		const gchar *value = va_arg(args, const gchar *);

		if (value != NULL) {
			g_autofree gchar *clean = axis_plugin_clean(value, 1000, FALSE);

			json_object_set_string_member(object, name, clean);
		}
		name = va_arg(args, const gchar *);
	}
	va_end(args);
	json_node_take_object(node, object);
	note = g_new0(Note, 1);
	note->event = g_strdup(event);
	note->fields = json_to_string(node, FALSE);
	g_mutex_lock(&self->lock);
	/* Someone trying passwords must not fill the memory. */
	if (g_queue_get_length(&self->notes) < 1000)
		g_queue_push_tail(&self->notes, g_steal_pointer(&note));
	g_mutex_unlock(&self->lock);
}

void
axis_plugin_write_notes(AxisPluginManager *self)
{
	for (;;) {
		g_autoptr(Note) note = NULL;
		const gchar *params[2];

		g_mutex_lock(&self->lock);
		note = g_queue_pop_head(&self->notes);
		g_mutex_unlock(&self->lock);
		if (note == NULL)
			return;
		params[0] = note->event;
		params[1] = note->fields;
		/* One kind does not wait for another that a plugin does not take. */
		if (!axis_db_pool_exec(self->pool, "SELECT plugin_emit($1, $1, NULL, $2::jsonb)", 2, params, NULL, NULL)) {
			/* Kept for the next time, in its place. */
			g_mutex_lock(&self->lock);
			g_queue_push_head(&self->notes, g_steal_pointer(&note));
			g_mutex_unlock(&self->lock);
			return;
		}
	}
}

static void
add_fields(
	Invocation  *invocation,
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
		g_autofree gchar *made = NULL;

		if (!JSON_NODE_HOLDS_VALUE(value))
			continue;
		if (json_node_get_value_type(value) == G_TYPE_STRING)
			made = json_node_dup_string(value);
		else if (json_node_get_value_type(value) == G_TYPE_BOOLEAN)
			made = g_strdup(json_node_get_boolean(value) ? "true" : "false");
		else if (json_node_get_value_type(value) == G_TYPE_INT64)
			made = g_strdup_printf("%" G_GINT64_FORMAT, json_node_get_int(value));
		else
			made = json_to_string(value, FALSE);
		axis_plugin_invocation_add(invocation, key, made);
	}
}

/* What became of a delivery: done, to be tried again later, or given up. */
static void
record(
	AxisPluginManager *self,
	const gchar       *id,
	guint              attempt,
	gboolean           ok,
	const gchar       *text
){
	g_autofree gchar *clean = text != NULL ? axis_plugin_clean(text, 500, FALSE) : NULL;
	g_autofree gchar *number = g_strdup_printf("%u", attempt);
	g_autoptr(GError) error = NULL;
	const gchar *params[4];

	params[0] = id;
	params[1] = number;
	params[2] = ok ? "done" : attempt >= AXIS_PLUGIN_ATTEMPTS ? "parked" : "waiting";
	params[3] = clean;
	/* 10 s, 40 s, 160 s, ...: about an hour until it is parked. */
	if (!axis_db_pool_exec(self->pool, "UPDATE plugin_delivery SET state = $3, attempts = $2::integer, result_text = $4,"
	        " finished_at = CASE WHEN $3 = 'waiting' THEN NULL ELSE now() END,"
	        " run_at = now() + 10 * power(4, $2::integer - 1) * interval '1 second' WHERE id = $1::bigint", 4, params,
	        NULL, &error))
		g_warning("plugins: the result of a delivery could not be recorded: %s", error->message);
}

static gboolean
halted(AxisPluginManager *self)
{
	gboolean yes;

	g_mutex_lock(&self->lock);
	yes = self->paused;
	g_mutex_unlock(&self->lock);
	return yes;
}

/* The entities @plugin has a delivery of under way, as an array literal. */
static gchar *
busy_entities(
	AxisPluginManager *self,
	Plugin            *plugin,
	guint             *n
){
	g_autofree gchar *prefix = g_strconcat(plugin->id, " ", NULL);
	g_autoptr(GString) text = g_string_new("{");
	GHashTableIter iter;
	gpointer key;

	*n = 0;
	g_hash_table_iter_init(&iter, self->in_flight);
	while (g_hash_table_iter_next(&iter, &key, NULL)) {
		g_auto(GStrv) by_slash = NULL;
		g_auto(GStrv) by_quote = NULL;
		g_autofree gchar *slashes = NULL;
		g_autofree gchar *escaped = NULL;

		if (!g_str_has_prefix(key, prefix))
			continue;
		/* Quotes and backslashes: as an array's element has them. */
		by_slash = g_strsplit((const gchar *)key + strlen(prefix), "\\", -1);
		slashes = g_strjoinv("\\\\", by_slash);
		by_quote = g_strsplit(slashes, "\"", -1);
		escaped = g_strjoinv("\\\"", by_quote);
		g_string_append_printf(text, "%s\"%s\"", *n > 0 ? "," : "", escaped);
		(*n)++;
	}
	g_string_append_c(text, '}');
	return g_string_free(g_steal_pointer(&text), FALSE);
}

typedef struct
{
	AxisPluginManager *manager;
	Plugin            *plugin;
	Invocation        *invocation;
	gchar             *id;
	gchar             *key;  /* in in_flight */
	guint              attempt;
	gboolean           last; /* the word that Axis is stopping */
} Delivery;

static void
delivery_free(Delivery *delivery)
{
	axis_plugin_invocation_free(delivery->invocation);
	g_free(delivery->id);
	g_free(delivery->key);
	g_free(delivery);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Delivery, delivery_free)

/* The earliest delivery of @plugin that may be made now, taken; %NULL when
 * there is none, or as many as it may have are under way.  With @last, only
 * the word that Axis is stopping: what else waits is for the next start, and
 * is not begun to be cut short. */
static Delivery *
take_one(
	AxisPluginManager *self,
	Plugin            *plugin,
	gboolean           last
){
	static GMutex taking; /* a look, and the note of it, are one step */
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *busy = NULL;
	g_autoptr(Delivery) delivery = NULL;
	const gchar *params[3];
	gint64 attempts = 0;
	gint64 when = 0;
	guint tries;
	guint n = 0;

	g_mutex_lock(&taking);
	g_mutex_lock(&self->lock);
	busy = busy_entities(self, plugin, &n);
	g_mutex_unlock(&self->lock);
	params[0] = plugin->id;
	params[1] = busy;
	params[2] = last ? "system.stopping" : NULL;
	/* Written so that it stays a walk along the index of what is due, by
	 * when it is due: as a join over a large backlog, planned without
	 * statistics, it did not end in a minute; and the deliveries that wait
	 * out a back-off are not walked over at each look.  Of each thing, the
	 * earliest alone. */
	/* A delivery whose event is gone (no foreign key keeps it) is dropped,
	 * and said: it would be the earliest of its plugin for ever, and nothing
	 * after it would be made. */
	for (tries = 0; tries < 100; tries++) {
		g_clear_pointer(&rows, axis_db_result_free);
		if (n >= plugin->parallel || !axis_db_pool_exec(self->pool, "SELECT d.id, e.id, e.event, e.fields::text,"
		        " d.attempts, floor(extract(epoch FROM e.created_at))::bigint, d.entity FROM (SELECT w.id, w.event_id,"
		        " w.attempts, w.entity FROM plugin_delivery w WHERE w.plugin_id = $1 AND w.state = 'waiting'"
		        " AND w.run_at <= now() AND NOT (w.entity = ANY ($2::text[])) AND ($3::text IS NULL OR w.entity = $3)"
		        " AND w.id = (SELECT min(o.id) FROM plugin_delivery o WHERE o.plugin_id = $1 AND o.state = 'waiting'"
		        " AND o.entity = w.entity) ORDER BY w.run_at, w.id LIMIT 1) d"
		        " LEFT JOIN LATERAL (SELECT * FROM plugin_event WHERE id = d.event_id LIMIT 1) e ON true", 3, params, &rows,
		        &error)) {
			if (error != NULL)
				g_message("plugins: the events could not be read: %s", error->message);
			break;
		}
		if (axis_db_result_get_n_rows(rows) == 0 || axis_db_result_get_text(rows, 0, 1) != NULL)
			break;
		{
			const gchar *gone[1] = { axis_db_result_get_text(rows, 0, 0) };

			g_message("plugin %s: a delivery whose event is gone was dropped", plugin->id);
			if (!axis_db_pool_exec(self->pool, "DELETE FROM plugin_delivery WHERE id = $1::bigint", 1, gone, NULL, &error)) {
				g_message("plugins: a delivery whose event is gone could not be dropped: %s", error->message);
				g_clear_pointer(&rows, axis_db_result_free);
				break;
			}
		}
	}
	/* (A hundred gone in a row: the last was dropped too, and what follows
	 * waits for the next look.) */
	if (rows != NULL && axis_db_result_get_n_rows(rows) > 0 && axis_db_result_get_text(rows, 0, 1) == NULL)
		g_clear_pointer(&rows, axis_db_result_free);
	if (rows != NULL && axis_db_result_get_n_rows(rows) > 0 &&
	    (!last || strcmp(axis_db_result_get_text(rows, 0, 2), "system.stopping") == 0)) {
		delivery = g_new0(Delivery, 1);
		delivery->manager = self;
		delivery->plugin = plugin;
		delivery->last = last;
		delivery->id = g_strdup(axis_db_result_get_text(rows, 0, 0));
		delivery->key = g_strdup_printf("%s %s", plugin->id, axis_db_result_get_text(rows, 0, 6));
		axis_db_result_get_int64(rows, 0, 4, &attempts);
		axis_db_result_get_int64(rows, 0, 5, &when);
		delivery->attempt = (guint)attempts + 1;
		delivery->invocation = axis_plugin_invocation_new(plugin, OP_EVENT, axis_db_result_get_text(rows, 0, 2));
		g_free(delivery->invocation->event_id);
		delivery->invocation->event_id = g_strdup(axis_db_result_get_text(rows, 0, 1));
		delivery->invocation->call.attempt = delivery->attempt;
		delivery->invocation->call.time = when;
		add_fields(delivery->invocation, axis_db_result_get_text(rows, 0, 3));
		g_mutex_lock(&self->lock);
		g_hash_table_add(self->in_flight, g_strdup(delivery->key));
		g_mutex_unlock(&self->lock);
	}
	g_mutex_unlock(&taking);
	return g_steal_pointer(&delivery);
}

/* (transfer full) */
static void
make(Delivery *made)
{
	g_autoptr(Delivery) delivery = made;
	AxisPluginManager *self = delivery->manager;
	g_autofree gchar *problem = NULL;
	Plugin *plugin = delivery->plugin;
	guint epoch = delivery->invocation->epoch;
	guint timeout_ms;
	gboolean cut;
	gboolean failed;
	AxisPluginCallStatus status;
	g_autoptr(Invocation) invocation = NULL;

	g_mutex_lock(&self->lock);
	timeout_ms = plugin->event_timeout_s * 1000;
	g_mutex_unlock(&self->lock);
	invocation = axis_plugin_invoke_status(g_steal_pointer(&delivery->invocation), timeout_ms, &problem, &status);
	/* One that was cut short by Axis's stop, or by the plugin's own, neither
	 * failed nor is done: it is made again, as if it had not begun.  So is
	 * one that was not made at all.  Its own fault, hang or handlers is an
	 * attempt, though that took the plugin out of service (a new epoch):
	 * else an event that makes it fault would be the earliest for ever. */
	failed = invocation == NULL && (status == AXIS_PLUGIN_CALL_FAULT || status == AXIS_PLUGIN_CALL_TIMEOUT ||
		status == AXIS_PLUGIN_CALL_HANDLERS);
	g_mutex_lock(&self->lock);
	cut = !failed && (plugin->epoch != epoch || (self->stopping && !delivery->last));
	g_mutex_unlock(&self->lock);
	if (invocation == NULL && !failed && axis_plugin_is_refused(plugin, problem))
		cut = TRUE;
	if (cut && invocation == NULL)
		g_usleep(100000);
	if (!cut || (invocation != NULL && invocation->ok && !invocation->cut))
		record(self, delivery->id, delivery->attempt, invocation != NULL && invocation->ok, invocation == NULL ? problem :
			invocation->reason);
	g_mutex_lock(&self->lock);
	g_hash_table_remove(self->in_flight, delivery->key);
	g_cond_broadcast(&self->wake);
	g_mutex_unlock(&self->lock);
}

static gpointer
make_thread(gpointer data)
{
	Delivery *delivery = data;
	AxisPluginManager *self = delivery->manager;

	make(delivery);
	g_mutex_lock(&self->lock);
	self->deliverers--;
	g_cond_broadcast(&self->wake);
	g_mutex_unlock(&self->lock);
	return NULL;
}

static gboolean
deliver_one(
	AxisPluginManager *self,
	Plugin            *plugin
){
	g_autoptr(Delivery) delivery = take_one(self, plugin, FALSE);

	if (delivery == NULL)
		return FALSE;
	make(g_steal_pointer(&delivery));
	return TRUE;
}

/* Begins what may begin, each on a thread of its own, so that a plugin that
 * takes an hour holds up nobody else. */
static guint
begin_all(
	AxisPluginManager *self,
	gboolean           last
){
	g_autoptr(GPtrArray) list = axis_plugin_snapshot(self);
	guint begun = 0;
	guint i;

	for (i = 0; i < list->len; i++) {
		Plugin *plugin = g_ptr_array_index(list, i);
		Delivery *delivery;

		while ((delivery = take_one(self, plugin, last)) != NULL) {
			GThread *thread;

			g_mutex_lock(&self->lock);
			self->deliverers++;
			g_mutex_unlock(&self->lock);
			thread = g_thread_try_new("axis-plugin-ev", make_thread, delivery, NULL);
			if (thread != NULL)
				g_thread_unref(thread);
			else
				(void)make_thread(delivery);
			begun++;
		}
	}
	return begun;
}

static gboolean
is_active(Plugin *plugin)
{
	gboolean yes;

	g_mutex_lock(&plugin->manager->lock);
	yes = plugin->state == AXIS_PLUGIN_ACTIVE;
	g_mutex_unlock(&plugin->manager->lock);
	return yes;
}

guint
axis_plugin_manager_deliver(AxisPluginManager *self)
{
	g_autoptr(GPtrArray) list = NULL;
	guint handled = 0;
	guint i;
	guint k;

	axis_plugin_write_notes(self);
	list = axis_plugin_snapshot(self);
	/* One of each in turn. */
	for (k = 0; k < BATCH; k++) {
		guint now = 0;

		for (i = 0; i < list->len; i++) {
			Plugin *plugin = g_ptr_array_index(list, i);

			if (!halted(self) && is_active(plugin) && deliver_one(self, plugin))
				now++;
		}
		handled += now;
		if (now == 0)
			break;
	}
	return handled;
}

/* ── Ticks ──────────────────────────────────────────────────────── */

/* Whether @plugin is active, has a tick() and none of it runs; it is marked
 * as running. */
static gboolean
tick_begins(Plugin *plugin)
{
	gboolean yes;

	g_mutex_lock(&plugin->manager->lock);
	yes = plugin->state == AXIS_PLUGIN_ACTIVE && plugin->info != NULL && plugin->info->tick != NULL && !plugin->ticking;
	if (yes)
		plugin->ticking = TRUE;
	g_mutex_unlock(&plugin->manager->lock);
	return yes;
}

/* Calls @plugin's tick(), with @now_s as the time (0: now), as an event is
 * called, and marks it as no longer running.  Whether it did its work. */
static gboolean
tick_one(
	AxisPluginManager *self,
	Plugin            *plugin,
	gint64             now_s
){
	g_autoptr(Invocation) invocation = axis_plugin_invocation_new(plugin, OP_TICK, "tick");
	g_autofree gchar *problem = NULL;
	AxisPluginCallStatus status = AXIS_PLUGIN_CALL_OK;
	guint timeout_ms;
	gboolean ok;

	if (now_s > 0)
		invocation->call.time = now_s;
	g_mutex_lock(&self->lock);
	timeout_ms = plugin->event_timeout_s * 1000;
	g_mutex_unlock(&self->lock);
	invocation = axis_plugin_invoke_status(g_steal_pointer(&invocation), timeout_ms, &problem, &status);
	ok = invocation != NULL && invocation->ok;
	if (invocation == NULL && status != AXIS_PLUGIN_CALL_REFUSED)
		g_message("plugin %s: its tick did not run to its end: %s", plugin->id, problem != NULL ? problem : "no reason");
	else if (invocation != NULL && !invocation->ok)
		g_message("plugin %s: its tick could not do its work now: %s", plugin->id, invocation->reason != NULL ?
			invocation->reason : "it gave no reason");
	g_mutex_lock(&self->lock);
	plugin->ticking = FALSE;
	g_mutex_unlock(&self->lock);
	return ok;
}

static gpointer
tick_thread(gpointer data)
{
	Plugin *plugin = data;
	AxisPluginManager *self = plugin->manager;

	(void)tick_one(self, plugin, 0);
	g_mutex_lock(&self->lock);
	self->deliverers--;
	g_cond_broadcast(&self->wake);
	g_mutex_unlock(&self->lock);
	return NULL;
}

/* Each active plugin with a tick() whose last one ended, on a thread of its
 * own: one that takes long holds up nobody else. */
static void
tick_all(AxisPluginManager *self)
{
	g_autoptr(GPtrArray) list = axis_plugin_snapshot(self);
	guint i;

	for (i = 0; i < list->len; i++) {
		Plugin *plugin = g_ptr_array_index(list, i);
		GThread *thread;

		if (!tick_begins(plugin))
			continue;
		g_mutex_lock(&self->lock);
		self->deliverers++;
		g_mutex_unlock(&self->lock);
		thread = g_thread_try_new("axis-plugin-tick", tick_thread, plugin, NULL);
		if (thread != NULL)
			g_thread_unref(thread);
		else
			(void)tick_thread(plugin);
	}
}

guint
axis_plugin_manager_tick(
	AxisPluginManager *self,
	gint64             now_s
){
	g_autoptr(GPtrArray) list = axis_plugin_snapshot(self);
	guint done = 0;
	guint i;

	for (i = 0; i < list->len; i++) {
		Plugin *plugin = g_ptr_array_index(list, i);

		if (!halted(self) && tick_begins(plugin) && tick_one(self, plugin, now_s))
			done++;
	}
	return done;
}

/* What is old goes: what was delivered, the runs, and the events that nobody
 * waits for any more. */
void
axis_plugin_deliver_prune(AxisPluginManager *self)
{
	static const gchar *const statements[] = {
		"DELETE FROM plugin_delivery WHERE state <> 'waiting' AND finished_at < now() - interval '"
			G_STRINGIFY(AXIS_PLUGIN_KEEP_HOURS) " hours'",
		/* A plugin's row that a person removed by hand: its deliveries
		 * (there is no foreign key, 0101_plugins.sql). */
		"DELETE FROM plugin_delivery d WHERE NOT EXISTS (SELECT 1 FROM plugin p WHERE p.id = d.plugin_id)",
		"DELETE FROM plugin_event e WHERE created_at < now() - interval '1 hour'"
			" AND NOT EXISTS (SELECT 1 FROM plugin_delivery d WHERE d.event_id = e.id)",
		"DELETE FROM plugin_run WHERE started_at < now() - interval '" G_STRINGIFY(AXIS_PLUGIN_KEEP_DAYS) " days'",
		/* A backlog nobody works off: a plugin that is enabled and broken. */
		"DELETE FROM plugin_delivery WHERE id IN (SELECT id FROM (SELECT id, row_number() OVER (PARTITION BY plugin_id"
			" ORDER BY id DESC) AS n FROM plugin_delivery WHERE state = 'waiting') w WHERE n > 100000)",
		/* What was delivered, too: somebody trying passwords makes events. */
		"DELETE FROM plugin_delivery WHERE id IN (SELECT id FROM (SELECT id, row_number() OVER (PARTITION BY plugin_id"
			" ORDER BY id DESC) AS n FROM plugin_delivery WHERE state <> 'waiting') w WHERE n > 20000)",
		"DELETE FROM plugin_run WHERE id IN (SELECT id FROM (SELECT id, row_number() OVER (PARTITION BY plugin_id"
			" ORDER BY id DESC) AS n FROM plugin_run) w WHERE n > 5000)",
		/* The values a plugin marked as passing (docs/PLUGIN-API.md). */
		"DELETE FROM plugin_data WHERE key LIKE 'tmp:%' AND written_at < now() - interval '7 days'",
		"DELETE FROM plugin_hold WHERE seen_at < now() - interval '30 days'",
		"DELETE FROM plugin_hold h USING plugin p WHERE p.id = h.plugin_id AND NOT p.enabled",
		"DELETE FROM plugin_delivery d USING plugin p WHERE p.id = d.plugin_id AND NOT p.enabled AND d.state = 'waiting'"
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(statements); i++)
		(void)axis_db_pool_exec(self->pool, statements[i], 0, NULL, NULL, NULL);
}

static void
renew_cancellables(AxisPluginManager *self)
{
	guint i;

	g_mutex_lock(&self->lock);
	for (i = 0; i < self->plugins->len; i++) {
		Plugin *plugin = g_ptr_array_index(self->plugins, i);

		if (plugin->cancellable == NULL)
			continue;
		g_object_unref(plugin->cancellable);
		plugin->cancellable = g_cancellable_new();
	}
	g_mutex_unlock(&self->lock);
}

static void
end_cancellables(AxisPluginManager *self)
{
	guint i;

	g_mutex_lock(&self->lock);
	for (i = 0; i < self->plugins->len; i++) {
		Plugin *plugin = g_ptr_array_index(self->plugins, i);

		if (plugin->cancellable != NULL)
			g_cancellable_cancel(plugin->cancellable);
	}
	g_mutex_unlock(&self->lock);
}

gpointer
axis_plugin_deliver_main(gpointer data)
{
	AxisPluginManager *self = data;
	gint64 prune_at = 0;
	gint64 tick_at = 0;
	guint stuck;
	gint64 until;

	axis_plugin_note("system.started", "version", AXIS_VERSION, NULL);
	for (;;) {
		gboolean stopping;

		until = g_get_monotonic_time() + POLL_MS * 1000;
		if (!halted(self)) {
			if (g_get_monotonic_time() >= prune_at) {
				axis_plugin_deliver_prune(self);
				prune_at = g_get_monotonic_time() + PRUNE_S * G_USEC_PER_SEC;
			}
			axis_plugin_write_notes(self);
			(void)begin_all(self, FALSE);
			/* The first at the start: what a plugin held back while Axis was
			 * stopped is sent when it is due. */
			if (g_get_monotonic_time() >= tick_at) {
				tick_all(self);
				tick_at = g_get_monotonic_time() + TICK_S * G_USEC_PER_SEC;
			}
		}
		g_mutex_lock(&self->lock);
		/* Woken when a delivery is done: the next may begin. */
		if (!self->stopping)
			(void)g_cond_wait_until(&self->wake, &self->lock, until);
		stopping = self->stopping;
		g_mutex_unlock(&self->lock);
		if (stopping)
			break;
	}
	/* Scripts were told to end.  What does not is left behind, and the pool
	 * with it (serve()); nothing below waits for it again. */
	until = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
	g_mutex_lock(&self->lock);
	while (self->deliverers > 0 && g_cond_wait_until(&self->wake, &self->lock, until))
		;
	stuck = self->deliverers;
	g_mutex_unlock(&self->lock);
	if (!halted(self)) {
		/* The last word, and a moment to say it in: for scripts too. */
		renew_cancellables(self);
		axis_plugin_note("system.stopping", "version", AXIS_VERSION, NULL);
		axis_plugin_write_notes(self);
		(void)begin_all(self, TRUE);
		until = g_get_monotonic_time() + 2 * G_USEC_PER_SEC;
		g_mutex_lock(&self->lock);
		while (self->deliverers > stuck && g_cond_wait_until(&self->wake, &self->lock, until))
			;
		g_mutex_unlock(&self->lock);
		end_cancellables(self);
		until = g_get_monotonic_time() + G_USEC_PER_SEC;
		g_mutex_lock(&self->lock);
		while (self->deliverers > stuck && g_cond_wait_until(&self->wake, &self->lock, until))
			;
		g_mutex_unlock(&self->lock);
	}
	return NULL;
}

/* ── The Test button ────────────────────────────────────────────── */

/* What a field of @event is made up as. */
static const gchar *
made_up(
	const gchar *event,
	const gchar *field
){
	static const struct
	{
		const gchar *field;
		const gchar *value;
	} values[] = {
		{ "title", "The Lantern Keepers" }, { "title_id", "1" }, { "title_kind", "movie" }, { "year", "2031" },
		{ "tmdb_id", "1" }, { "imdb_id", "tt0000001" }, { "release", "The.Lantern.Keepers.2031.1080p.WEB-DL.x264-TEST" },
		{ "quality", "web_1080p" }, { "size_bytes", "4294967296" }, { "size_before", "4294967296" },
		{ "size_after", "1073741824" }, { "indexer", "Example indexer" }, { "protocol", "torrent" },
		{ "client", "Example client" }, { "download_id", "1" }, { "conversion_id", "1" }, { "import_id", "1" },
		{ "library", "Movies" }, { "download_path", "/nonexistent/axis-test/The.Lantern.Keepers" },
		{ "file_path", "/nonexistent/axis-test/The Lantern Keepers (2031).mkv" }, { "old_path", "/nonexistent/axis-test/old.mkv" },
		{ "recycle_path", "/nonexistent/axis-test/recycled.mkv" }, { "profile", "Space saver" }, { "encoder", "libx265" },
		{ "worker", "example-worker" }, { "percent", "50" }, { "user", "example" }, { "duration_s", "60" },
		/* A notice of "Needs attention": a disk that has been offline for 10
		 * minutes. */
		{ "notice", "volume.offline" }, { "subject", "1" },
		{ "text", "The disk Example disk has been offline for 10 minutes. The directory is no longer a mount point: "
		  "the disk is not mounted." },
		/* The link is the Notices page, where the test was asked for: the
		 * page of disk 1 would be a real disk's, which is not offline. */
		{ "link", "/admin/notices" }, { "count", "1" }, { "since", "1964994600" }
	};
	guint i;

	/* The notice is raised as not working, and ends from there: a level
	 * that a plugin can put into words. */
	if (strcmp(event, "attention.raised") == 0 && strcmp(field, "state") == 0)
		return "not-working";
	if (strcmp(event, "attention.ended") == 0 && strcmp(field, "state") == 0)
		return "ended";
	if (strcmp(event, "attention.ended") == 0 && strcmp(field, "old_state") == 0)
		return "not-working";
	/* And it ended because the disk is back, which says what it was about
	 * (ended-notice-says-why). */
	if (strcmp(event, "attention.ended") == 0 && strcmp(field, "reason") == 0)
		return "The disk Example disk is online again, after 12 minutes offline.";
	if (strcmp(event, "attention.ended") == 0 && strcmp(field, "reason_stands_alone") == 0)
		return "true";
	for (i = 0; i < G_N_ELEMENTS(values); i++) {
		if (strcmp(values[i].field, field) == 0)
			return values[i].value;
	}
	return "";
}

/* A made-up @event for plugin @id now, with the field "destination" when
 * @destination is not %NULL. */
static gboolean
test_with(
	AxisPluginManager  *self,
	const gchar        *id,
	const gchar        *event,
	const gchar        *destination,
	gboolean           *took,
	gchar             **text,
	GError            **error
){
	const AxisPluginEventInfo *info = axis_plugin_catalogue_event(event);
	g_auto(GStrv) fields = NULL;
	g_autofree gchar *problem = NULL;
	g_autoptr(Invocation) invocation = NULL;
	Plugin *plugin;
	guint i;

	*text = NULL;
	if (took != NULL)
		*took = FALSE;
	g_mutex_lock(&self->lock);
	plugin = axis_plugin_find(self, id);
	g_mutex_unlock(&self->lock);
	if (plugin == NULL || info == NULL || !is_active(plugin)) {
		g_set_error_literal(error, AXIS_ERROR, AXIS_ERROR_CONFIG, "The plugin is not on, or there is no such event.");
		return FALSE;
	}
	invocation = axis_plugin_invocation_new(plugin, OP_EVENT, event);
	invocation->call.test = TRUE;
	g_free(invocation->event_id);
	invocation->event_id = g_strdup("test");
	fields = g_strsplit(info->fields, " ", -1);
	for (i = 0; fields[i] != NULL; i++)
		axis_plugin_invocation_add(invocation, fields[i], made_up(event, fields[i]));
	if (destination != NULL)
		axis_plugin_invocation_add(invocation, "destination", destination);
	invocation = axis_plugin_invoke(g_steal_pointer(&invocation), plugin->event_timeout_s * 1000, &problem);
	if (invocation == NULL)
		*text = g_steal_pointer(&problem);
	else if (!invocation->ok)
		*text = g_strdup(invocation->reason != NULL ? invocation->reason : "The plugin did not take the event.");
	else
		*text = g_strdup(invocation->reason != NULL ? invocation->reason : "The plugin took the event.");
	if (took != NULL)
		*took = invocation != NULL && invocation->ok;
	return TRUE;
}

gboolean
axis_plugin_manager_test(
	AxisPluginManager  *self,
	const gchar        *id,
	const gchar        *event,
	gchar             **text,
	GError            **error
){
	return test_with(self, id, event, NULL, NULL, text, error);
}

gboolean
axis_plugin_manager_test_to(
	AxisPluginManager  *self,
	const gchar        *id,
	const gchar        *event,
	const gchar        *destination,
	gboolean           *took,
	gchar             **text,
	GError            **error
){
	return test_with(self, id, event, destination, took, text, error);
}
