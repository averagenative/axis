/*
 * axis-plugin-hook.c - decisions that are asked of plugins, and what is held
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "plugin/axis-plugin-private.h"

#include <stdarg.h>
#include <gio/gio.h>
#include <string.h>

#include "core/axis-error.h"

#define MAX_PAIRS 32

void
axis_plugin_decision_clear(AxisPluginDecision *decision)
{
	g_clear_pointer(&decision->plugin, g_free);
	g_clear_pointer(&decision->name, g_free);
	g_clear_pointer(&decision->reason, g_free);
	g_clear_pointer(&decision->set, g_hash_table_unref);
	decision->verdict = AXIS_PLUGIN_ALLOW;
	decision->delay_s = 0;
}

gboolean
axis_plugin_has_hook(const gchar *hook)
{
	AxisPluginManager *self = g_atomic_pointer_get(&axis_plugin_current);

	return self != NULL && (g_atomic_int_get(&self->hook_bits) & axis_plugin_hook_bit(hook)) != 0;
}

/* This thread's guards record no hold (axis_plugin_guard_quietly()). */
static __thread gboolean quietly;

void
axis_plugin_guard_quietly(gboolean yes)
{
	quietly = yes;
}

gboolean
axis_plugin_guards(const gchar *hook)
{
	AxisPluginManager *self = g_atomic_pointer_get(&axis_plugin_current);
	gint bit = axis_plugin_hook_bit(hook);
	gint bits = self != NULL ? g_atomic_int_get(&self->hook_bits) : g_atomic_int_get(&axis_plugin_stopped_bits);

	return ((bits | (gint)((guint)bits >> AXIS_PLUGIN_HELD_SHIFT)) & bit) != 0;
}

static guint
collect(
	const gchar **pairs,
	const gchar  *first,
	va_list       args
){
	const gchar *name = first;
	guint n = 0;

	while (name != NULL && n < MAX_PAIRS) {
		pairs[2 * n] = name;
		pairs[2 * n + 1] = va_arg(args, const gchar *);
		n++;
		name = va_arg(args, const gchar *);
	}
	return n;
}

/* Who is asked of a hook, and who should have been and cannot: one look, so
 * that a plugin which is started or stopped meanwhile is one or the other and
 * never neither. */
typedef struct
{
	Plugin *plugin;
	guint   epoch;
	gint    priority;
} Asked;

static gint
compare_asked(
	gconstpointer a,
	gconstpointer b
){
	const Asked *x = a;
	const Asked *y = b;

	if (x->priority != y->priority)
		return x->priority < y->priority ? -1 : 1;
	return strcmp(x->plugin->id, y->plugin->id);
}

static GArray *
look(
	AxisPluginManager  *self,
	const gchar        *hook,
	GPtrArray          *absent
){
	g_autoptr(GArray) list = g_array_new(FALSE, TRUE, sizeof(Asked));
	guint i;

	g_mutex_lock(&self->lock);
	for (i = 0; i < self->plugins->len; i++) {
		Plugin *plugin = g_ptr_array_index(self->plugins, i);

		if (plugin->state == AXIS_PLUGIN_ACTIVE) {
			Asked asked = { plugin, plugin->epoch, plugin->priority };

			if (plugin->guards != NULL && g_strv_contains((const gchar *const *)plugin->guards, hook))
				g_array_append_val(list, asked);
		} else if (absent != NULL && plugin->enabled && plugin->guards != NULL &&
		    g_strv_contains((const gchar *const *)plugin->guards, hook)) {
			g_ptr_array_add(absent, g_strdup(plugin->id));
		}
	}
	g_mutex_unlock(&self->lock);
	g_array_sort(list, compare_asked);
	return g_steal_pointer(&list);
}

/* Asks @plugin.  %FALSE when it could not answer. */
static gboolean
ask_one(
	const Asked              *asked,
	const AxisPluginHookInfo *hook,
	const gchar *const       *pairs,
	guint                     n_pairs,
	AxisPluginDecision       *decision
){
	Plugin *plugin = asked->plugin;
	g_autoptr(Invocation) invocation = axis_plugin_invocation_new(plugin, OP_DECIDE, hook->name);
	g_autofree gchar *problem = NULL;
	AxisPluginVerdict verdict;
	GHashTableIter iter;
	gpointer key;
	gpointer value;
	guint i;

	invocation->epoch = asked->epoch;
	for (i = 0; i < n_pairs; i++) {
		const gchar *now = decision->set != NULL ? g_hash_table_lookup(decision->set, pairs[2 * i]) : NULL;

		/* Each is shown what those before it changed. */
		axis_plugin_invocation_add(invocation, pairs[2 * i], now != NULL ? now : pairs[2 * i + 1]);
	}
	if (decision->set != NULL && g_hash_table_contains(decision->set, "rank"))
		axis_plugin_invocation_add(invocation, "rank", g_hash_table_lookup(decision->set, "rank"));
	invocation = axis_plugin_invoke(g_steal_pointer(&invocation), plugin->decide_timeout_s * 1000, &problem);
	if (invocation == NULL)
		return FALSE;
	verdict = invocation->verdict;
	if ((verdict == AXIS_PLUGIN_DENY && hook->may_deny) || (verdict == AXIS_PLUGIN_DELAY && hook->may_delay)) {
		decision->verdict = verdict;
		decision->plugin = g_strdup(plugin->id);
		decision->name = g_strdup(plugin->name);
		decision->reason = g_strdup(invocation->answer.reason != NULL && *invocation->answer.reason != '\0' ?
			invocation->answer.reason : "It gave no reason.");
		decision->delay_s = invocation->answer.delay_s != 0 ? invocation->answer.delay_s : 900;
	} else if (verdict == AXIS_PLUGIN_APPROVE && hook->may_approve) {
		decision->approved = TRUE;
	} else if (verdict != AXIS_PLUGIN_ABSTAIN && verdict != AXIS_PLUGIN_ALLOW) {
		/* A verdict the hook does not have is no answer. */
		if (verdict != AXIS_PLUGIN_CANNOT_SAY)
			g_message("plugin %s: its answer to %s is not one it may give", plugin->id, hook->name);
		return FALSE;
	}
	g_hash_table_iter_init(&iter, g_ptr_array_index(invocation->answer.rows, 0));
	while (g_hash_table_iter_next(&iter, &key, &value)) {
		if (!axis_plugin_catalogue_has(hook->settable, key))
			continue;
		if (decision->set == NULL)
			decision->set = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
		g_hash_table_replace(decision->set, g_strdup(key), g_strdup(value));
	}
	return TRUE;
}

static void
ask(
	AxisPluginManager         *self,
	const AxisPluginHookInfo  *hook,
	const gchar *const        *pairs,
	guint                      n_pairs,
	AxisPluginDecision        *decision,
	const gchar *const        *let,
	GPtrArray                 *failed
){
	g_autoptr(GArray) list = look(self, hook->name, failed);
	guint i;

	for (i = 0; i < list->len && decision->verdict == AXIS_PLUGIN_ALLOW; i++) {
		const Asked *asked = &g_array_index(list, Asked, i);
		gboolean off;

		if (ask_one(asked, hook, pairs, n_pairs, decision)) {
			if (decision->verdict == AXIS_PLUGIN_DENY && let != NULL && g_strv_contains(let, decision->plugin)) {
				decision->verdict = AXIS_PLUGIN_ALLOW;
				g_clear_pointer(&decision->plugin, g_free);
				g_clear_pointer(&decision->name, g_free);
				g_clear_pointer(&decision->reason, g_free);
			}
			continue;
		}
		if (failed == NULL)
			continue;
		/* Switched off by a person meanwhile: it has no say any more. */
		g_mutex_lock(&self->lock);
		off = !asked->plugin->enabled;
		g_mutex_unlock(&self->lock);
		if (!off)
			g_ptr_array_add(failed, g_strdup(asked->plugin->id));
	}
}

void
axis_plugin_ask(
	const gchar        *hook,
	AxisPluginDecision *decision,
	const gchar        *field,
	...
){
	AxisPluginManager *self = g_atomic_pointer_get(&axis_plugin_current);
	const AxisPluginHookInfo *info;
	const gchar *pairs[2 * MAX_PAIRS];
	va_list args;
	guint n;

	memset(decision, 0, sizeof(*decision));
	decision->verdict = AXIS_PLUGIN_ALLOW;
	if (!axis_plugin_has_hook(hook))
		return;
	info = axis_plugin_catalogue_hook(hook);
	va_start(args, field);
	n = collect(pairs, field, args);
	va_end(args);
	ask(self, info, pairs, n, decision, NULL, NULL);
}

/* ── Holding ────────────────────────────────────────────────────── */

/* Whether a person let @entity go on. */
/* A person who let one thing go on said so of now, and not of next year. */
#define RELEASE_LASTS "7 days"

static gboolean
is_released(
	AxisPluginManager *self,
	const gchar       *hook,
	const gchar       *entity,
	const gchar       *plugin
){
	g_autoptr(AxisDbResult) rows = NULL;
	const gchar *params[3];

	params[0] = hook;
	params[1] = entity;
	params[2] = plugin;
	return axis_db_pool_exec(self->pool, "SELECT 1 FROM plugin_hold WHERE hook = $1 AND entity = $2 AND plugin_id = $3"
		" AND released_at > now() - interval '" RELEASE_LASTS "'", 3, params, &rows, NULL) &&
		axis_db_result_get_n_rows(rows) > 0;
}

static void
hold(
	AxisPluginManager *self,
	const gchar       *hook,
	const gchar       *entity,
	const gchar       *plugin,
	const gchar       *label,
	const gchar       *reason
){
	g_autofree gchar *shown = axis_plugin_clean(label, 1000, FALSE);
	g_autoptr(GError) error = NULL;
	const gchar *params[5];

	params[0] = hook;
	params[1] = entity;
	params[2] = plugin;
	params[3] = shown;
	params[4] = reason;
	if (!axis_db_pool_exec(self->pool, "INSERT INTO plugin_hold (hook, entity, plugin_id, label, reason) VALUES ($1, $2,"
	        " $3, $4, $5) ON CONFLICT (hook, entity, plugin_id) DO UPDATE SET label = $4, reason = $5, seen_at = now(),"
	        " created_at = CASE WHEN plugin_hold.released_at IS NULL THEN plugin_hold.created_at ELSE now() END,"
	        " released_at = NULL, released_by = NULL", 5, params, NULL, &error))
		g_warning("plugins: what is held could not be recorded (%s, %s): %s", hook, entity, error->message);
}

/* What was held and is answered now is held no more: there is nothing left for
 * a person to let go, and a click on what is left over would let go something
 * that comes later. */
static void
unhold(
	AxisPluginManager *self,
	const gchar       *hook,
	const gchar       *entity,
	GPtrArray         *failed
){
	const gchar *params[3];
	g_autofree gchar *except = NULL;
	g_autoptr(GString) list = g_string_new("{");
	guint i;

	if (g_atomic_int_get(&self->n_holds) == 0)
		return;
	for (i = 0; i < failed->len; i++)
		g_string_append_printf(list, "%s\"%s\"", i > 0 ? "," : "", (const gchar *)g_ptr_array_index(failed, i));
	g_string_append_c(list, '}');
	params[0] = hook;
	params[1] = entity;
	params[2] = list->str;
	(void)axis_db_pool_exec(self->pool, "DELETE FROM plugin_hold WHERE hook = $1 AND entity = $2 AND NOT (plugin_id ="
		" ANY ($3::text[])) AND released_at IS NULL", 3, params, NULL, NULL);
}

/* The hooks that were guarded when the manager stopped: what still runs then
 * must not take its absence for a yes. */
gint axis_plugin_stopped_bits;

gchar *
axis_plugin_title_of_file(
	AxisDbPool *pool,
	gint64      file_id
){
	AxisPluginManager *self = g_atomic_pointer_get(&axis_plugin_current);
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = NULL;
	const gchar *params[1];

	if (self == NULL || g_atomic_int_get(&self->hook_bits) == 0 || file_id <= 0)
		return NULL;
	id = g_strdup_printf("%" G_GINT64_FORMAT, file_id);
	params[0] = id;
	if (!axis_db_pool_exec(pool, "SELECT plugin_title_of_file($1::bigint)", 1, params, &rows, NULL) ||
	    axis_db_result_get_n_rows(rows) != 1)
		return NULL;
	return g_strdup(axis_db_result_get_text(rows, 0, 0));
}

static AxisPluginGuard
guard(
	const gchar         *hook,
	const gchar         *entity,
	const gchar         *label,
	const gchar *const  *let,
	gchar              **who,
	gchar              **reason,
	const gchar *const  *pairs,
	guint                n
){
	AxisPluginManager *self = g_atomic_pointer_get(&axis_plugin_current);
	g_auto(AxisPluginDecision) decision = { 0 };
	g_autoptr(GPtrArray) failed = NULL;
	g_autofree gchar *text = NULL;
	const gchar *holding = NULL;
	gint bit = axis_plugin_hook_bit(hook);
	gint bits;
	guint i;

	if (reason != NULL)
		*reason = NULL;
	if (who != NULL)
		*who = NULL;
	bits = self != NULL ? g_atomic_int_get(&self->hook_bits) : g_atomic_int_get(&axis_plugin_stopped_bits);
	if (((bits | (gint)((guint)bits >> AXIS_PLUGIN_HELD_SHIFT)) & bit) == 0)
		return AXIS_PLUGIN_GUARD_PASS;
	if (self == NULL) {
		if (reason != NULL)
			*reason = g_strdup("Axis is stopping, and a plugin that has a say in this is stopped already.");
		return AXIS_PLUGIN_GUARD_HELD;
	}
	decision.verdict = AXIS_PLUGIN_ALLOW;
	failed = g_ptr_array_new_with_free_func(g_free);
	ask(self, axis_plugin_catalogue_hook(hook), pairs, n, &decision, let, failed);
	unhold(self, hook, entity, failed);
	if (decision.verdict != AXIS_PLUGIN_ALLOW) {
		if (who != NULL)
			*who = g_strdup(decision.plugin);
		if (reason != NULL)
			*reason = g_strdup_printf("The plugin %s says %s: %s", decision.name, decision.verdict == AXIS_PLUGIN_DELAY ?
				"later" : "no", decision.reason);
		return decision.verdict == AXIS_PLUGIN_DELAY ? AXIS_PLUGIN_GUARD_LATER : AXIS_PLUGIN_GUARD_DENIED;
	}
	/* Each is let go by a person for itself. */
	for (i = 0; i < failed->len; i++) {
		const gchar *id = g_ptr_array_index(failed, i);
		g_autofree gchar *why = NULL;

		if (is_released(self, hook, entity, id))
			continue;
		why = g_strdup_printf("The plugin %s has a say in this and cannot answer.", id);
		if (!quietly) {
			hold(self, hook, entity, id, label, why);
			g_atomic_int_set(&self->n_holds, 1);
		}
		if (holding == NULL) {
			holding = id;
			text = g_steal_pointer(&why);
		}
	}
	if (holding == NULL)
		return AXIS_PLUGIN_GUARD_PASS;
	if (reason != NULL)
		*reason = g_strconcat(text, " It waits for a person (System, General, Plugins).", NULL);
	return AXIS_PLUGIN_GUARD_HELD;
}

AxisPluginGuard
axis_plugin_guard(
	const gchar  *hook,
	const gchar  *entity,
	const gchar  *label,
	gchar       **reason,
	const gchar  *field,
	...
){
	const gchar *pairs[2 * MAX_PAIRS];
	va_list args;
	guint n;

	va_start(args, field);
	n = collect(pairs, field, args);
	va_end(args);
	return guard(hook, entity, label, NULL, NULL, reason, pairs, n);
}

AxisPluginGuard
axis_plugin_guard_let(
	const gchar         *hook,
	const gchar         *entity,
	const gchar         *label,
	const gchar *const  *let,
	gchar              **who,
	gchar              **reason,
	const gchar         *field,
	...
){
	const gchar *pairs[2 * MAX_PAIRS];
	va_list args;
	guint n;

	va_start(args, field);
	n = collect(pairs, field, args);
	va_end(args);
	return guard(hook, entity, label, let, who, reason, pairs, n);
}

gchar *
axis_plugin_import_name(
	gint64       import_id,
	const gchar *folder,
	const gchar *stem,
	const gchar *title,
	const gchar *release,
	const gchar *quality
){
	AxisPluginManager *self = g_atomic_pointer_get(&axis_plugin_current);
	g_auto(AxisPluginDecision) decision = { 0 };
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, import_id);
	const gchar *name;
	const gchar *params[2];

	if (self == NULL)
		return NULL;
	params[0] = id;
	/* Not known whether it was asked: the name Axis gives. */
	if (!axis_db_pool_exec(self->pool, "SELECT name FROM plugin_name WHERE import_id = $1::bigint", 1, params, &rows, NULL))
		return NULL;
	if (axis_db_result_get_n_rows(rows) > 0)
		return g_strdup(axis_db_result_get_text(rows, 0, 0));
	if (!axis_plugin_has_hook("import.name"))
		return NULL;
	axis_plugin_ask("import.name", &decision, "title", title, "title_kind", "movie", "import_id", id, "release", release,
		"quality", quality, "folder", folder, "name", stem, NULL);
	name = decision.set != NULL ? g_hash_table_lookup(decision.set, "name") : NULL;
	if (name == NULL || strlen(name) > 240)
		return NULL;
	/* Not kept: not used, or the next run would name it otherwise. */
	params[1] = name;
	if (!axis_db_pool_exec(self->pool, "INSERT INTO plugin_name (import_id, name) VALUES ($1::bigint, $2)", 2, params, NULL,
	        NULL))
		return NULL;
	return g_strdup(name);
}

/* ── Providers and blocks ───────────────────────────────────────── */

gboolean
axis_plugin_provide(
	const gchar         *id,
	const gchar         *operation,
	const gchar *const  *fields,
	guint                timeout_ms,
	GPtrArray          **rows,
	GError             **error
){
	AxisPluginManager *self = g_atomic_pointer_get(&axis_plugin_current);
	g_autofree gchar *problem = NULL;
	g_autoptr(Invocation) invocation = NULL;
	Plugin *plugin = NULL;
	gboolean active = FALSE;
	guint i;

	*rows = NULL;
	if (self != NULL) {
		g_mutex_lock(&self->lock);
		plugin = axis_plugin_find(self, id);
		active = plugin != NULL && plugin->state == AXIS_PLUGIN_ACTIVE;
		g_mutex_unlock(&self->lock);
	}
	if (!active) {
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "the plugin %s is not on", id);
		return FALSE;
	}
	invocation = axis_plugin_invocation_new(plugin, OP_PROVIDE, operation);
	for (i = 0; fields != NULL && fields[i] != NULL; i += 2)
		axis_plugin_invocation_add(invocation, fields[i], fields[i + 1]);
	invocation = axis_plugin_invoke(g_steal_pointer(&invocation), timeout_ms, &problem);
	if (invocation == NULL && axis_plugin_is_refused(plugin, problem)) {
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "the plugin %s was not asked: %s", id, problem);
		return FALSE;
	}
	if (invocation == NULL) {
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "the plugin %s failed", id);
		return FALSE;
	}
	if (!invocation->ok) {
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, "%s", invocation->answer.reason != NULL ?
			invocation->answer.reason : "the plugin gave no reason");
		return FALSE;
	}
	*rows = g_ptr_array_ref(invocation->answer.rows);
	return TRUE;
}

static void
block_free(gpointer data)
{
	AxisPluginBlock *block = data;

	g_free(block->plugin);
	g_free(block->kind);
	g_free(block->a);
	g_free(block->b);
	g_free(block);
}

GPtrArray *
axis_plugin_blocks(
	const gchar *page,
	const gchar *only,
	const gchar *user
){
	g_autoptr(GPtrArray) blocks = g_ptr_array_new_with_free_func(block_free);
	AxisPluginManager *self = g_atomic_pointer_get(&axis_plugin_current);
	g_autoptr(GPtrArray) list = NULL;
	guint i;
	guint k;

	if (!axis_plugin_has_hook("page.block"))
		return g_steal_pointer(&blocks);
	list = axis_plugin_snapshot(self);
	for (i = 0; i < list->len; i++) {
		Plugin *plugin = g_ptr_array_index(list, i);
		g_autofree gchar *problem = NULL;
		g_autoptr(Invocation) invocation = NULL;

		if (!g_strv_contains((const gchar *const *)plugin->hooks, "page.block") ||
		    (only != NULL && strcmp(plugin->id, only) != 0))
			continue;
		invocation = axis_plugin_invocation_new(plugin, OP_DECIDE, "page.block");
		axis_plugin_invocation_add(invocation, "page", page);
		axis_plugin_invocation_add(invocation, "user", user);
		invocation = axis_plugin_invoke(g_steal_pointer(&invocation), AXIS_PLUGIN_DECIDE_MS, &problem);
		for (k = 0; invocation != NULL && k < invocation->answer.blocks->len; k++) {
			AxisPluginBlock *block = g_ptr_array_index(invocation->answer.blocks, k);

			/* A link leads within Axis, and nowhere else. */
			if (strcmp(block->kind, "text") != 0 && strcmp(block->kind, "fact") != 0 &&
			    !(strcmp(block->kind, "link") == 0 && block->b[0] == '/' && block->b[1] != '/' &&
			      strpbrk(block->b, "\\\"'<> ") == NULL))
				continue;
			block->plugin = g_strdup(plugin->name);
			g_ptr_array_add(blocks, block);
			invocation->answer.blocks->pdata[k] = g_new0(AxisPluginBlock, 1);
		}
	}
	return g_steal_pointer(&blocks);
}
