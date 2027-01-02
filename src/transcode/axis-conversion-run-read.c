/*
 * axis-conversion-run-read.c - what the pages read of the conversion runs
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Every read is a bounded number of statements whatever the size of the
 * list: a run's summary is four, a page of units two, a page of files one,
 * the files not in the list one; pages are by position (or by size and id),
 * never by offset.
 */

#include "transcode/axis-conversion-run-private.h"

#include <string.h>

#define US(column) "coalesce((extract(epoch FROM " column ") * 1000000)::bigint, 0)"

static gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

static gint64
int_at(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	if (!axis_db_result_is_null(result, row, column))
		axis_db_result_get_int64(result, row, column, &value);
	return value;
}

static gchar *
text_at(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	return axis_db_result_is_null(result, row, column) ? NULL : g_strdup(axis_db_result_get_text(result, row, column));
}

static gboolean
bool_at(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gboolean value = FALSE;

	axis_db_result_get_boolean(result, row, column, &value);
	return value;
}

static gdouble
double_at(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	const gchar *text = axis_db_result_is_null(result, row, column) ? NULL : axis_db_result_get_text(result, row, column);

	return text != NULL ? g_ascii_strtod(text, NULL) : 0.0;
}

static gboolean
exec(
	AxisConversionRuns  *self,
	const gchar         *sql,
	guint                n_params,
	const gchar *const  *params,
	AxisDbResult       **result,
	GError             **error
){
	return axis_db_pool_exec(self->conversions->pool, sql, n_params, params, result, error);
}

/* ── Freeing ────────────────────────────────────────────────────── */

void
axis_conversion_run_wait_free(AxisConversionRunWait *wait)
{
	if (wait == NULL)
		return;
	g_free(wait->volume_name);
	g_free(wait->code);
	g_free(wait->text);
	g_free(wait);
}

void
axis_conversion_run_info_free(AxisConversionRunInfo *info)
{
	if (info == NULL)
		return;
	g_free(info->profile_name);
	g_free(info->profile_slug);
	g_free(info->scope);
	g_free(info->scope_text);
	g_free(info->state);
	g_free(info->outcome);
	g_free(info->created_by);
	g_free(info->started_by);
	g_free(info->confirmed_by);
	g_free(info->finish_text);
	g_free(info->list_text);
	g_free(info->list_job_state);
	g_free(info->list_message);
	g_free(info->pause_code);
	g_free(info->pause_text);
	g_free(info->paused_by);
	g_free(info->wait_code);
	g_free(info->wait_text);
	g_free(info->convert_kept_by);
	g_free(info->relist_state);
	g_free(info->root_ids);
	g_free(info->standing_off_by);
	g_free(info->uncovered);
	if (info->waits != NULL)
		g_ptr_array_unref(info->waits);
	g_free(info);
}

void
axis_conversion_run_unit_free(AxisConversionRunUnit *unit)
{
	if (unit == NULL)
		return;
	g_free(unit->kind);
	g_free(unit->title);
	g_free(unit->root_name);
	g_free(unit->rel_path);
	g_free(unit);
}

void
axis_conversion_run_entry_free(AxisConversionRunEntry *entry)
{
	if (entry == NULL)
		return;
	g_free(entry->volume_name);
	g_free(entry->rel_path);
	g_free(entry->state);
	g_free(entry->conversion_state);
	g_free(entry->outcome);
	g_free(entry->reason_code);
	g_free(entry->reason_text);
	g_free(entry->job_state);
	g_free(entry->verify_state);
	g_free(entry);
}

void
axis_conversion_run_evidence_free(AxisConversionRunEvidence *evidence)
{
	if (evidence == NULL)
		return;
	g_free(evidence->name);
	g_free(evidence);
}

void
axis_conversion_run_reason_free(AxisConversionRunReason *reason)
{
	if (reason == NULL)
		return;
	g_free(reason->reason);
	g_free(reason);
}

void
axis_conversion_run_excluded_free(AxisConversionRunExcluded *file)
{
	if (file == NULL)
		return;
	g_free(file->root_name);
	g_free(file->rel_path);
	g_free(file->state);
	g_free(file->kept_how);
	g_free(file);
}

/* ── A run ──────────────────────────────────────────────────────── */

/* The run's row (0..59), then for a list the counts of its files by state
 * (RUN_N_COLUMNS..). */
#define RUN_COLUMNS \
	"r.id, r.revision_id, pr.name, p.slug, pr.number," \
	" EXISTS (SELECT 1 FROM conversion_profile_proof pf WHERE pf.revision_id = r.revision_id)," \
	" p.current_revision_id = r.revision_id, r.scope, r.scope_text, r.state, r.outcome, r.at_once," \
	" coalesce(r.cap_files, 0), coalesce(r.cap_bytes, 0), coalesce(r.cap_seconds, 0), coalesce(r.cap_unit, -1)," \
	" coalesce(r.window_start, -1), coalesce(r.window_end, -1), r.created_by, " US("r.created_at") "," \
	" r.started_by, " US("r.started_at") ", r.confirmed_by, " US("r.confirmed_at") ", " US("r.finished_at") "," \
	" r.finish_text, r.list_text, " US("r.listed_at") ", j.state::text, coalesce(j.progress, 0), j.progress_message," \
	" r.scope_files, r.pause_code, r.pause_text, r.paused_by, " US("r.paused_at") ", r.wait_code, r.wait_text," \
	" " US("r.wait_since") ", r.failed_in_row, r.refused_in_row, p.archived," \
	" r.convert_kept, r.convert_kept_by, " US("r.convert_kept_at") ", r.relist_state, r.ordering," \
	" coalesce(r.title_id, 0), array_to_string(r.root_ids, ','), r.standing, r.standing_off_by," \
	" " US("r.standing_off_at") ", " US("r.looked_at") ", r.looked_added, r.looked_quiet, r.looked_held," \
	" " US("r.quiet_until") ", coalesce(r.held_from, 0)," \
	" CASE WHEN r.standing THEN (SELECT string_agg(lr.name, ', ' ORDER BY lr.name) FROM library_root lr" \
	"  WHERE lr.media_type = ANY (r.standing_media) AND NOT (lr.id = ANY (coalesce(r.standing_roots, '{}')))) END," \
	" CASE WHEN r.state IN ('idle', 'paused', 'ready') THEN (SELECT min(x.id) FROM conversion_run x" \
	"  WHERE x.state = 'running' AND x.id <> r.id) END"
#define RUN_N_COLUMNS 60

#define RUN_FROM \
	" FROM conversion_run r JOIN conversion_profile_revision pr ON pr.id = r.revision_id" \
	" JOIN conversion_profile p ON p.id = pr.profile_id LEFT JOIN job j ON j.id = r.list_job_id"

static AxisConversionRunInfo *
info_from(
	AxisDbResult *result,
	guint         i
){
	AxisConversionRunInfo *info = g_new0(AxisConversionRunInfo, 1);

	info->id = int_at(result, i, 0);
	info->revision_id = int_at(result, i, 1);
	info->profile_name = text_at(result, i, 2);
	info->profile_slug = text_at(result, i, 3);
	info->revision_number = (gint)int_at(result, i, 4);
	info->proven = bool_at(result, i, 5);
	info->current = bool_at(result, i, 6);
	info->scope = text_at(result, i, 7);
	info->scope_text = text_at(result, i, 8);
	info->state = text_at(result, i, 9);
	info->outcome = text_at(result, i, 10);
	info->at_once = (gint)int_at(result, i, 11);
	info->cap_files = int_at(result, i, 12);
	info->cap_bytes = int_at(result, i, 13);
	info->cap_seconds = int_at(result, i, 14);
	info->cap_unit = (gint)int_at(result, i, 15);
	info->window_start = (gint)int_at(result, i, 16);
	info->window_end = (gint)int_at(result, i, 17);
	info->created_by = text_at(result, i, 18);
	info->created_us = int_at(result, i, 19);
	info->started_by = text_at(result, i, 20);
	info->started_us = int_at(result, i, 21);
	info->confirmed_by = text_at(result, i, 22);
	info->confirmed_us = int_at(result, i, 23);
	info->finished_us = int_at(result, i, 24);
	info->finish_text = text_at(result, i, 25);
	info->list_text = text_at(result, i, 26);
	info->listed_us = int_at(result, i, 27);
	info->list_job_state = text_at(result, i, 28);
	info->list_progress = double_at(result, i, 29);
	info->list_message = text_at(result, i, 30);
	info->scope_files = int_at(result, i, 31);
	info->pause_code = text_at(result, i, 32);
	info->pause_text = text_at(result, i, 33);
	info->paused_by = text_at(result, i, 34);
	info->paused_us = int_at(result, i, 35);
	info->wait_code = text_at(result, i, 36);
	info->wait_text = text_at(result, i, 37);
	info->wait_us = int_at(result, i, 38);
	info->failed_in_row = (gint)int_at(result, i, 39);
	info->refused_in_row = (gint)int_at(result, i, 40);
	info->convert_kept = bool_at(result, i, 42);
	info->convert_kept_by = text_at(result, i, 43);
	info->convert_kept_us = int_at(result, i, 44);
	info->relist_state = text_at(result, i, 45);
	if (!axis_conversion_run_order_from_string(axis_db_result_get_text(result, i, 46), &info->order))
		info->order = AXIS_CONVERSION_RUN_BY_SAVING;
	/* What the run was asked to look at, for planning it again; standing. */
	info->title_id = int_at(result, i, 47);
	info->root_ids = text_at(result, i, 48);
	if (info->root_ids != NULL && info->root_ids[0] == '\0')
		g_clear_pointer(&info->root_ids, g_free);
	info->standing = bool_at(result, i, 49);
	info->standing_off_by = text_at(result, i, 50);
	info->standing_off_us = int_at(result, i, 51);
	info->looked_us = int_at(result, i, 52);
	info->looked_added = int_at(result, i, 53);
	info->looked_quiet = int_at(result, i, 54);
	info->looked_held = int_at(result, i, 55);
	info->quiet_until_us = int_at(result, i, 56);
	info->held_from = int_at(result, i, 57);
	info->uncovered = text_at(result, i, 58);
	info->other_running = int_at(result, i, 59);
	return info;
}

/* The counts of a run's files by state, over e (in that order). */
#define ENTRY_COUNTS \
	"count(*) FILTER (WHERE e.state = 'waiting'), count(*) FILTER (WHERE e.state = 'asked')," \
	" count(*) FILTER (WHERE e.state = 'done'), count(*) FILTER (WHERE e.state = 'skipped')," \
	" count(*) FILTER (WHERE e.state = 'failed'), count(*) FILTER (WHERE e.state = 'removed')"

static void
counts_from(
	AxisConversionRunInfo *info,
	AxisDbResult          *result,
	guint                  i,
	guint                  first
){
	info->waiting = int_at(result, i, first);
	info->asked = int_at(result, i, first + 1);
	info->done = int_at(result, i, first + 2);
	info->skipped = int_at(result, i, first + 3);
	info->failed = int_at(result, i, first + 4);
	info->removed = int_at(result, i, first + 5);
}

gboolean
axis_conversion_runs_list(
	AxisConversionRuns  *self,
	guint                limit,
	GPtrArray          **out,
	GError             **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *n = int_text(CLAMP(limit, 1, 200));
	const gchar *params[1];
	GPtrArray *list;
	guint i;

	*out = NULL;
	params[0] = n;
	if (!exec(self, "SELECT " RUN_COLUMNS ", s.* " RUN_FROM
	        " LEFT JOIN LATERAL (SELECT " ENTRY_COUNTS ", coalesce(sum(e.size - e.result_size) FILTER (WHERE"
	        "  e.state = 'done' AND e.outcome = 'replace'), 0) FROM conversion_run_entry e WHERE e.run_id = r.id) s ON true"
	        " ORDER BY r.id DESC LIMIT $1::integer", 1, params, &result, error))
		return FALSE;
	list = g_ptr_array_new_with_free_func((GDestroyNotify)axis_conversion_run_info_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisConversionRunInfo *info = info_from(result, i);

		counts_from(info, result, i, RUN_N_COLUMNS);
		/* Saved for real: replacements done. */
		info->done_after = int_at(result, i, RUN_N_COLUMNS + 6);
		g_ptr_array_add(list, info);
	}
	*out = list;
	return TRUE;
}

gboolean
axis_conversion_runs_get(
	AxisConversionRuns     *self,
	gint64                  run_id,
	AxisConversionRunInfo **out,
	GError                **error
){
	g_autoptr(AxisConversionRunInfo) info = NULL;
	g_autoptr(AxisDbResult) run = NULL;
	g_autoptr(AxisDbResult) entries = NULL;
	g_autoptr(AxisDbResult) units = NULL;
	g_autoptr(AxisDbResult) waits = NULL;
	g_autoptr(AxisDbResult) trials = NULL;
	g_autofree gchar *id = int_text(run_id);
	g_autofree gchar *cap = NULL;
	g_autofree gchar *revision = NULL;
	const gchar *params[2];
	guint i;

	*out = NULL;
	params[0] = id;
	if (!exec(self, "SELECT " RUN_COLUMNS RUN_FROM " WHERE r.id = $1::bigint", 1, params, &run, error))
		return FALSE;
	if (axis_db_result_get_n_rows(run) != 1) {
		g_set_error_literal(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_NOT_FOUND, "There is no such conversion run.");
		return FALSE;
	}
	info = info_from(run, 0);
	cap = int_text(info->cap_unit);
	revision = int_text(info->revision_id);

	/* Its files by state, what the done ones came to, its units done (every
	 * file of the unit settled and one done at least), the files that wait
	 * within its caps; the files a standing run added after its list was
	 * made, and those of them done. */
	params[1] = cap;
	if (!exec(self, "SELECT " ENTRY_COUNTS ","
	        " coalesce(sum(e.size) FILTER (WHERE e.state = 'done'), 0), coalesce(sum(e.mid) FILTER (WHERE e.state = 'done'), 0),"
	        " coalesce(sum(e.result_size) FILTER (WHERE e.state = 'done'), 0),"
	        " count(*) FILTER (WHERE e.state = 'done' AND e.outcome = 'trial'),"
	        " (SELECT count(*) FROM (SELECT 1 FROM conversion_run_entry x WHERE x.run_id = $1::bigint GROUP BY x.unit_position"
	        "   HAVING count(*) FILTER (WHERE x.state IN ('waiting', 'asked')) = 0"
	        "   AND count(*) FILTER (WHERE x.state = 'done') > 0) d),"
	        " count(*) FILTER (WHERE e.state = 'waiting' AND ($2::integer < 0 OR e.unit_position <= $2::integer)),"
	        " count(*) FILTER (WHERE (e.state = 'waiting' OR (e.state = 'done' AND e.outcome = 'trial'))"
	        "   AND ($2::integer < 0 OR e.unit_position <= $2::integer)),"
	        " count(*) FILTER (WHERE (e.state = 'waiting' OR (e.state = 'done' AND e.outcome = 'trial'))"
	        "   AND e.convert_kept AND ($2::integer < 0 OR e.unit_position <= $2::integer)),"
	        " count(*) FILTER (WHERE e.corrected_from IS NOT NULL AND e.state <> 'removed'),"
	        " count(*) FILTER (WHERE e.added_at IS NOT NULL AND e.state <> 'removed'),"
	        " count(*) FILTER (WHERE e.added_at IS NOT NULL AND e.state = 'done')"
	        " FROM conversion_run_entry e WHERE e.run_id = $1::bigint", 2, params, &entries, error))
		return FALSE;
	counts_from(info, entries, 0, 0);
	info->done_before = int_at(entries, 0, 6);
	info->done_estimate = int_at(entries, 0, 7);
	info->done_after = int_at(entries, 0, 8);
	info->done_trials = int_at(entries, 0, 9);
	info->units_done = int_at(entries, 0, 10);
	info->waiting_in = int_at(entries, 0, 11);
	info->replace_in = int_at(entries, 0, 12);
	info->replace_kept_in = int_at(entries, 0, 13);
	info->corrected = int_at(entries, 0, 14);
	info->added = int_at(entries, 0, 15);
	info->added_done = int_at(entries, 0, 16);

	if (!exec(self, "SELECT count(*), coalesce(sum(u.files), 0), coalesce(sum(u.bytes), 0), coalesce(sum(u.mid), 0),"
	        " count(*) FILTER (WHERE $2::integer < 0 OR u.position <= $2::integer),"
	        " coalesce(sum(u.files) FILTER (WHERE $2::integer < 0 OR u.position <= $2::integer), 0),"
	        " coalesce(sum(u.bytes) FILTER (WHERE $2::integer < 0 OR u.position <= $2::integer), 0),"
	        " coalesce(sum(u.mid) FILTER (WHERE $2::integer < 0 OR u.position <= $2::integer), 0)"
	        " FROM conversion_run_unit u WHERE u.run_id = $1::bigint AND NOT u.removed", 2, params, &units, error))
		return FALSE;
	info->units = int_at(units, 0, 0);
	info->files = int_at(units, 0, 1);
	info->bytes = int_at(units, 0, 2);
	info->mid = int_at(units, 0, 3);
	info->cap_units_in = int_at(units, 0, 4);
	info->cap_files_in = int_at(units, 0, 5);
	info->cap_bytes_in = int_at(units, 0, 6);
	info->cap_mid_in = int_at(units, 0, 7);

	if (!exec(self, "SELECT w.volume_id, v.name, w.code, w.text, " US("w.since") " FROM conversion_run_wait w"
	        " JOIN volume v ON v.id = w.volume_id WHERE w.run_id = $1::bigint ORDER BY v.name", 1, params, &waits, error))
		return FALSE;
	info->waits = g_ptr_array_new_with_free_func((GDestroyNotify)axis_conversion_run_wait_free);
	for (i = 0; i < axis_db_result_get_n_rows(waits); i++) {
		AxisConversionRunWait *w = g_new0(AxisConversionRunWait, 1);

		w->volume_id = int_at(waits, i, 0);
		w->volume_name = text_at(waits, i, 1);
		w->code = text_at(waits, i, 2);
		w->text = text_at(waits, i, 3);
		w->since_us = int_at(waits, i, 4);
		g_ptr_array_add(info->waits, w);
	}

	/* The revision's trials (as proving by hand counts them) and what its
	 * finished conversions came to beside their estimates. */
	params[0] = revision;
	{
		g_autofree gchar *passed = axis_conversion_passed_trial_sql();
		g_autofree gchar *bad = axis_conversion_bad_trial_sql();
		g_autofree gchar *sql = g_strconcat("SELECT"
			" (SELECT count(DISTINCT c.file_id) FROM conversion c WHERE c.revision_id = $1::bigint AND c.file_id IS NOT NULL"
			"  AND ", passed, "),"
			" (SELECT count(*) FROM conversion c WHERE c.revision_id = $1::bigint AND ", bad, "),"
			" coalesce(s.files, 0), coalesce(s.estimated_bytes, 0), coalesce(s.actual_bytes, 0)"
			" FROM (SELECT 1) one LEFT JOIN conversion_estimate_seen s ON s.revision_id = $1::bigint", NULL);

		if (!exec(self, sql, 1, params, &trials, error))
			return FALSE;
	}
	info->passed_trials = int_at(trials, 0, 0);
	info->bad_trials = int_at(trials, 0, 1);
	info->seen_files = int_at(trials, 0, 2);
	info->seen_estimated = int_at(trials, 0, 3);
	info->seen_actual = int_at(trials, 0, 4);
	info->needed_trials = axis_conversion_setting_integer(self->conversions, AXIS_CONVERSION_SETTING_PROVE_TRIALS, 3);
	info->quiet_s = axis_conversion_setting_integer(self->conversions, AXIS_CONVERSION_SETTING_RUN_QUIET,
		AXIS_CONVERSION_RUN_QUIET_DEFAULT_S);
	*out = g_steal_pointer(&info);
	return TRUE;
}

gboolean
axis_conversion_runs_unfinished(
	AxisConversionRuns  *self,
	guint                limit,
	GPtrArray          **runs,
	gint64              *total,
	GError             **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *n = int_text(CLAMP(limit, 1, 200));
	const gchar *params[1];
	guint i;

	*runs = NULL;
	*total = 0;
	params[0] = n;
	if (!exec(self, "SELECT " RUN_COLUMNS ", count(*) OVER ()" RUN_FROM
	        " WHERE r.state IN ('running', 'paused', 'idle', 'ready', 'listing')"
	        " ORDER BY array_position(ARRAY['running', 'paused', 'idle', 'ready', 'listing'], r.state), r.id DESC"
	        " LIMIT $1::integer", 1, params, &result, error))
		return FALSE;
	*runs = g_ptr_array_new_with_free_func((GDestroyNotify)axis_conversion_run_info_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		*total = int_at(result, i, RUN_N_COLUMNS);
		g_ptr_array_add(*runs, info_from(result, i));
	}
	return TRUE;
}

gboolean
axis_conversion_runs_waiting(
	AxisConversionRuns  *self,
	guint                timeout_ms,
	AxisDbResult       **result,
	GError             **error
){
	g_return_val_if_fail(self != NULL && result != NULL, FALSE);

	return axis_db_pool_query_bounded(self->conversions->pool,
		"SELECT r.id, r.state, coalesce(r.pause_code, ''), coalesce(floor(extract(epoch FROM r.paused_at))::bigint, 0),"
		" floor(extract(epoch FROM coalesce(r.listed_at, r.created_at)))::bigint,"
		" CASE WHEN r.pause_code = 'added' THEN (SELECT count(*) FROM conversion_run_entry e WHERE e.run_id = r.id"
		"  AND e.state = 'waiting' AND e.position >= r.held_from) ELSE 0 END"
		" FROM conversion_run r WHERE r.state IN ('paused', 'ready') ORDER BY r.id DESC LIMIT 6", timeout_ms, result,
		error);
}

/* ── Units ──────────────────────────────────────────────────────── */

#define UNIT_COLUMNS \
	"u.position, u.kind, coalesce(u.title_id, 0), t.title, coalesce(t.year, 0), lr.name, u.rel_path, u.files, u.bytes," \
	" u.mid, u.removed, (SELECT coalesce(cap_unit, -1) FROM conversion_run WHERE id = u.run_id)"

#define UNIT_FROM \
	" FROM conversion_run_unit u LEFT JOIN meta_title t ON t.id = u.title_id" \
	" LEFT JOIN library_root lr ON lr.id = u.root_id"

static AxisConversionRunUnit *
unit_from(
	AxisDbResult *result,
	guint         i
){
	AxisConversionRunUnit *u = g_new0(AxisConversionRunUnit, 1);
	gint cap;

	u->position = (gint)int_at(result, i, 0);
	u->kind = text_at(result, i, 1);
	u->title_id = int_at(result, i, 2);
	u->title = text_at(result, i, 3);
	u->year = (gint)int_at(result, i, 4);
	u->root_name = text_at(result, i, 5);
	u->rel_path = text_at(result, i, 6);
	u->files = (gint)int_at(result, i, 7);
	u->bytes = int_at(result, i, 8);
	u->mid = int_at(result, i, 9);
	u->removed = bool_at(result, i, 10);
	cap = (gint)int_at(result, i, 11);
	u->beyond_cap = cap >= 0 && u->position > cap;
	return u;
}

/* The counts of the units of @units from their files, in one statement. */
static gboolean
unit_counts(
	AxisConversionRuns  *self,
	gint64               run_id,
	GPtrArray           *units,
	GError             **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = int_text(run_id);
	g_autofree gchar *first = NULL;
	g_autofree gchar *last = NULL;
	const gchar *params[3];
	guint i;
	guint j;

	if (units->len == 0)
		return TRUE;
	first = int_text(((AxisConversionRunUnit *)g_ptr_array_index(units, 0))->position);
	last = int_text(((AxisConversionRunUnit *)g_ptr_array_index(units, units->len - 1))->position);
	params[0] = id;
	params[1] = first;
	params[2] = last;
	if (!exec(self, "SELECT e.unit_position, count(*) FILTER (WHERE e.state = 'done'),"
	        " count(*) FILTER (WHERE e.state = 'skipped'), count(*) FILTER (WHERE e.state = 'failed'),"
	        " count(*) FILTER (WHERE e.state = 'asked'), count(*) FILTER (WHERE e.state = 'waiting'),"
	        " coalesce(sum(e.result_size) FILTER (WHERE e.state = 'done'), 0),"
	        " coalesce(sum(e.size) FILTER (WHERE e.state = 'done'), 0),"
	        " count(*) FILTER (WHERE e.corrected_from IS NOT NULL)"
	        " FROM conversion_run_entry e WHERE e.run_id = $1::bigint AND e.unit_position BETWEEN $2::integer AND $3::integer"
	        " GROUP BY e.unit_position", 3, params, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		gint position = (gint)int_at(result, i, 0);

		for (j = 0; j < units->len; j++) {
			AxisConversionRunUnit *u = g_ptr_array_index(units, j);

			if (u->position != position)
				continue;
			u->done = (gint)int_at(result, i, 1);
			u->skipped = (gint)int_at(result, i, 2);
			u->failed = (gint)int_at(result, i, 3);
			u->asked = (gint)int_at(result, i, 4);
			u->waiting = (gint)int_at(result, i, 5);
			u->done_after = int_at(result, i, 6);
			u->done_before = int_at(result, i, 7);
			u->corrected = (gint)int_at(result, i, 8);
			break;
		}
	}
	return TRUE;
}

gboolean
axis_conversion_runs_units(
	AxisConversionRuns  *self,
	gint64               run_id,
	gint                 after,
	guint                limit,
	GPtrArray          **out,
	gboolean            *more,
	GError             **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GPtrArray) units = g_ptr_array_new_with_free_func((GDestroyNotify)axis_conversion_run_unit_free);
	g_autofree gchar *id = int_text(run_id);
	g_autofree gchar *from = int_text(MAX(after, 0));
	g_autofree gchar *n = int_text((gint64)CLAMP(limit, 1, 500) + 1);
	const gchar *params[3];
	guint i;

	*out = NULL;
	*more = FALSE;
	params[0] = id;
	params[1] = from;
	params[2] = n;
	if (!exec(self, "SELECT " UNIT_COLUMNS UNIT_FROM " WHERE u.run_id = $1::bigint AND u.position > $2::integer"
	        " ORDER BY u.position LIMIT $3::integer", 3, params, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		if (i == CLAMP(limit, 1, 500)) {
			*more = TRUE;
			break;
		}
		g_ptr_array_add(units, unit_from(result, i));
	}
	if (!unit_counts(self, run_id, units, error))
		return FALSE;
	*out = g_steal_pointer(&units);
	return TRUE;
}

gboolean
axis_conversion_runs_unit(
	AxisConversionRuns     *self,
	gint64                  run_id,
	gint                    position,
	AxisConversionRunUnit **out,
	GError                **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GPtrArray) units = g_ptr_array_new_with_free_func((GDestroyNotify)axis_conversion_run_unit_free);
	g_autofree gchar *id = int_text(run_id);
	g_autofree gchar *pos = int_text(position);
	const gchar *params[2];

	*out = NULL;
	params[0] = id;
	params[1] = pos;
	if (!exec(self, "SELECT " UNIT_COLUMNS UNIT_FROM " WHERE u.run_id = $1::bigint AND u.position = $2::integer", 2,
	        params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) != 1) {
		g_set_error_literal(error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_NOT_FOUND, "There is no such unit.");
		return FALSE;
	}
	g_ptr_array_add(units, unit_from(result, 0));
	if (!unit_counts(self, run_id, units, error))
		return FALSE;
	*out = g_ptr_array_steal_index(units, 0);
	return TRUE;
}

/* ── Files ──────────────────────────────────────────────────────── */

#define ENTRY_COLUMNS \
	"e.id, e.position, e.unit_position, coalesce(e.file_id, 0), coalesce(e.volume_id, 0), v.name, e.rel_path," \
	" coalesce(e.season_number, -1), coalesce(e.episode_number, -1), e.size, e.low, e.mid, e.high, e.state," \
	" coalesce(e.conversion_id, 0), c.state, coalesce(e.trial_id, 0), e.outcome, coalesce(e.result_size, -1)," \
	" e.reason_code, e.reason_text, " US("e.settled_at") "," \
	" j.state::text, coalesce(j.progress, -1)," \
	" CASE WHEN j.state = 'running' AND j.started_at IS NOT NULL" \
	"  THEN greatest(extract(epoch FROM now() - j.started_at), 0)::bigint ELSE -1 END," \
	" vj.state::text, coalesce(vj.progress, -1)," \
	" CASE WHEN vj.state = 'running' AND vj.started_at IS NOT NULL" \
	"  THEN greatest(extract(epoch FROM now() - vj.started_at), 0)::bigint ELSE -1 END," \
	" CASE WHEN e.state = 'asked' THEN coalesce((SELECT mi.duration_ms FROM media_info mi" \
	"  WHERE mi.file_id = e.file_id), 0) ELSE 0 END," \
	" coalesce(e.corrected_from, 0), coalesce(e.model_mid, -1), " US("e.added_at") ", " US("e.waits_until")

/* The jobs are those of a file in flight only: a settled entry's row joins
 * none (its page of the list reads no job). */
#define ENTRY_FROM \
	" FROM conversion_run_entry e LEFT JOIN volume v ON v.id = e.volume_id" \
	" LEFT JOIN conversion c ON c.id = e.conversion_id" \
	" LEFT JOIN job j ON e.state = 'asked' AND j.id = c.job_id" \
	" LEFT JOIN job vj ON e.state = 'asked' AND vj.id = c.verify_job_id"

static AxisConversionRunEntry *
entry_from(
	AxisDbResult *result,
	guint         i
){
	AxisConversionRunEntry *e = g_new0(AxisConversionRunEntry, 1);

	e->id = int_at(result, i, 0);
	e->position = (gint)int_at(result, i, 1);
	e->unit_position = (gint)int_at(result, i, 2);
	e->file_id = int_at(result, i, 3);
	e->volume_id = int_at(result, i, 4);
	e->volume_name = text_at(result, i, 5);
	e->rel_path = text_at(result, i, 6);
	e->season_number = (gint)int_at(result, i, 7);
	e->episode_number = (gint)int_at(result, i, 8);
	e->size = int_at(result, i, 9);
	e->low = int_at(result, i, 10);
	e->mid = int_at(result, i, 11);
	e->high = int_at(result, i, 12);
	e->state = text_at(result, i, 13);
	e->conversion_id = int_at(result, i, 14);
	e->conversion_state = text_at(result, i, 15);
	e->trial_id = int_at(result, i, 16);
	e->outcome = text_at(result, i, 17);
	e->result_size = int_at(result, i, 18);
	e->reason_code = text_at(result, i, 19);
	e->reason_text = text_at(result, i, 20);
	e->settled_us = int_at(result, i, 21);
	e->job_state = text_at(result, i, 22);
	e->job_fraction = double_at(result, i, 23);
	e->job_running_s = int_at(result, i, 24);
	e->verify_state = text_at(result, i, 25);
	e->verify_fraction = double_at(result, i, 26);
	e->verify_running_s = int_at(result, i, 27);
	e->duration_ms = int_at(result, i, 28);
	e->corrected_from = int_at(result, i, 29);
	e->model_mid = int_at(result, i, 30);
	e->added_us = int_at(result, i, 31);
	e->waits_until_us = int_at(result, i, 32);
	return e;
}

static gboolean
entries_where(
	AxisConversionRuns  *self,
	const gchar         *where,
	guint                n_params,
	const gchar *const  *params,
	guint                limit,
	GPtrArray          **out,
	gboolean            *more,
	GError             **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *sql = g_strdup_printf("SELECT " ENTRY_COLUMNS ENTRY_FROM " %s", where);
	GPtrArray *list;
	guint i;

	*out = NULL;
	if (more != NULL)
		*more = FALSE;
	if (!exec(self, sql, n_params, params, &result, error))
		return FALSE;
	list = g_ptr_array_new_with_free_func((GDestroyNotify)axis_conversion_run_entry_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		if (limit > 0 && i == limit) {
			if (more != NULL)
				*more = TRUE;
			break;
		}
		g_ptr_array_add(list, entry_from(result, i));
	}
	*out = list;
	return TRUE;
}

gboolean
axis_conversion_runs_entries(
	AxisConversionRuns  *self,
	gint64               run_id,
	gint                 unit_position,
	gint                 after,
	guint                limit,
	GPtrArray          **entries,
	gboolean            *more,
	GError             **error
){
	g_autofree gchar *id = int_text(run_id);
	g_autofree gchar *unit = int_text(unit_position);
	g_autofree gchar *from = int_text(MAX(after, 0));
	g_autofree gchar *n = int_text((gint64)CLAMP(limit, 1, 1000) + 1);
	const gchar *params[4];

	params[0] = id;
	params[1] = unit;
	params[2] = from;
	params[3] = n;
	return entries_where(self, "WHERE e.run_id = $1::bigint AND e.unit_position = $2::integer"
		" AND e.position > $3::integer ORDER BY e.position LIMIT $4::integer", 4, params, CLAMP(limit, 1, 1000), entries,
		more, error);
}

gboolean
axis_conversion_runs_held(
	AxisConversionRuns  *self,
	gint64               run_id,
	guint                limit,
	GPtrArray          **entries,
	gboolean            *more,
	GError             **error
){
	g_autofree gchar *id = int_text(run_id);
	g_autofree gchar *n = int_text((gint64)CLAMP(limit, 1, 1000) + 1);
	const gchar *params[2];

	params[0] = id;
	params[1] = n;
	return entries_where(self, "WHERE e.run_id = $1::bigint AND e.state = 'waiting'"
		" AND e.position >= (SELECT r.held_from FROM conversion_run r WHERE r.id = $1::bigint)"
		" ORDER BY e.position LIMIT $2::integer", 2, params, CLAMP(limit, 1, 1000), entries, more, error);
}

gboolean
axis_conversion_runs_in_flight(
	AxisConversionRuns  *self,
	gint64               run_id,
	GPtrArray          **entries,
	GError             **error
){
	g_autofree gchar *id = int_text(run_id);
	const gchar *params[1];

	params[0] = id;
	return entries_where(self, "WHERE e.run_id = $1::bigint AND e.state = 'asked' ORDER BY e.position LIMIT 20", 1,
		params, 0, entries, NULL, error);
}

gboolean
axis_conversion_runs_recent(
	AxisConversionRuns  *self,
	gint64               run_id,
	guint                limit,
	GPtrArray          **entries,
	GError             **error
){
	g_autofree gchar *id = int_text(run_id);
	g_autofree gchar *n = int_text(CLAMP(limit, 1, 200));
	const gchar *params[2];

	params[0] = id;
	params[1] = n;
	return entries_where(self, "WHERE e.run_id = $1::bigint AND e.settled_at IS NOT NULL AND e.state <> 'removed'"
		" ORDER BY e.settled_at DESC, e.id DESC LIMIT $2::integer", 2, params, 0, entries, NULL, error);
}

/* ── Series on disk ─────────────────────────────────────────────── */

void
axis_conversion_run_series_free(AxisConversionRunSeries *series)
{
	if (series == NULL)
		return;
	g_free(series->title);
	g_free(series);
}

gboolean
axis_conversion_runs_series_on_disk(
	AxisConversionRuns  *self,
	guint                limit,
	GPtrArray          **out,
	GError             **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *n = int_text(CLAMP(limit, 1, 10000));
	const gchar *params[1];
	GPtrArray *list;
	guint i;

	*out = NULL;
	params[0] = n;
	if (!exec(self, "SELECT t.id, t.title, coalesce(t.year, 0) FROM meta_title t WHERE t.kind = 'series'"
	        " AND EXISTS (SELECT 1 FROM library_identity li JOIN library_root r ON r.id = li.root_id"
	        "  WHERE li.title_id = t.id AND li.state = 'linked' AND r.media_type = 'tv')"
	        " ORDER BY lower(t.title), t.year, t.id LIMIT $1::integer", 1, params, &result, error))
		return FALSE;
	list = g_ptr_array_new_with_free_func((GDestroyNotify)axis_conversion_run_series_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisConversionRunSeries *s = g_new0(AxisConversionRunSeries, 1);

		s->title_id = int_at(result, i, 0);
		s->title = text_at(result, i, 1);
		s->year = (gint)int_at(result, i, 2);
		g_ptr_array_add(list, s);
	}
	*out = list;
	return TRUE;
}

gboolean
axis_conversion_runs_kept_counts(
	AxisConversionRuns          *self,
	AxisConversionRunKeptCounts *counts,
	GError                     **error
){
	g_autoptr(AxisDbResult) result = NULL;

	memset(counts, 0, sizeof *counts);
	if (!exec(self, "SELECT count(*) FILTER (WHERE r.media_type = 'movies'),"
	        " count(*) FILTER (WHERE r.media_type = 'movies' AND k.kept),"
	        " count(*) FILTER (WHERE r.media_type = 'tv'),"
	        " count(*) FILTER (WHERE r.media_type = 'tv' AND k.kept)"
	        " FROM library_file f JOIN library_root r ON r.id = f.root_id"
	        " CROSS JOIN LATERAL (SELECT " AXIS_LIBRARY_SQL_FILE_KEPT_BY_HAND("f.id") " AS kept) k"
	        " WHERE f.kind = 'video' AND f.state = 'present' AND r.media_type IN ('movies', 'tv')", 0, NULL, &result, error))
		return FALSE;
	counts->movies = int_at(result, 0, 0);
	counts->movies_kept = int_at(result, 0, 1);
	counts->tv = int_at(result, 0, 2);
	counts->tv_kept = int_at(result, 0, 3);
	return TRUE;
}

/* ── What is not in the list ────────────────────────────────────── */

/*
 * The reasons files were left out of the list (@left, with conversion_run_
 * reason) and those the run skipped as it went (@skips, by the entries'
 * reason codes), in one statement: either may be NULL.
 */
static gboolean
reasons_read(
	AxisConversionRuns  *self,
	gint64               run_id,
	GPtrArray          **left,
	GPtrArray          **skips,
	GError             **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = int_text(run_id);
	const gchar *params[3];
	guint i;

	params[0] = id;
	params[1] = left != NULL ? "t" : "f";
	params[2] = skips != NULL ? "t" : "f";
	if (!exec(self, "SELECT 0, reason, files, bytes FROM conversion_run_reason WHERE run_id = $1::bigint AND $2::boolean"
	        " UNION ALL SELECT 1, coalesce(reason_code, 'other'), count(*), coalesce(sum(size), 0)::bigint"
	        " FROM conversion_run_entry WHERE run_id = $1::bigint AND $3::boolean"
	        "  AND (state = 'skipped' OR (state = 'done' AND reason_code = 'damaged_in_original')) GROUP BY 2"
	        " ORDER BY 1, 3 DESC, 2", 3, params, &result, error))
		return FALSE;
	if (left != NULL)
		*left = g_ptr_array_new_with_free_func((GDestroyNotify)axis_conversion_run_reason_free);
	if (skips != NULL)
		*skips = g_ptr_array_new_with_free_func((GDestroyNotify)axis_conversion_run_reason_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisConversionRunReason *r = g_new0(AxisConversionRunReason, 1);

		r->reason = text_at(result, i, 1);
		r->files = int_at(result, i, 2);
		r->bytes = int_at(result, i, 3);
		g_ptr_array_add(int_at(result, i, 0) == 0 ? *left : *skips, r);
	}
	return TRUE;
}

gboolean
axis_conversion_runs_reasons(
	AxisConversionRuns  *self,
	gint64               run_id,
	GPtrArray          **out,
	GPtrArray          **skips,
	GError             **error
){
	*out = NULL;
	if (skips != NULL)
		*skips = NULL;
	return reasons_read(self, run_id, out, skips, error);
}

gboolean
axis_conversion_runs_skips(
	AxisConversionRuns  *self,
	gint64               run_id,
	GPtrArray          **out,
	GError             **error
){
	*out = NULL;
	return reasons_read(self, run_id, NULL, out, error);
}

gboolean
axis_conversion_runs_skipped(
	AxisConversionRuns  *self,
	gint64               run_id,
	const gchar         *reason,
	gint                 after,
	guint                limit,
	GPtrArray          **entries,
	gboolean            *more,
	GPtrArray          **evidence,
	GError             **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = int_text(run_id);
	g_autofree gchar *from = int_text(MAX(after, 0));
	g_autofree gchar *n = int_text((gint64)CLAMP(limit, 1, 1000) + 1);
	g_autofree gchar *ids = NULL;
	GString *list;
	const gchar *params[4];
	guint i;

	if (evidence != NULL)
		*evidence = NULL;
	params[0] = id;
	params[1] = reason;
	params[2] = from;
	params[3] = n;
	/* The files of one skip reason; and the files converted with a copied
	 * track damaged in the original too, which the run's page lists the
	 * same way. */
	if (!entries_where(self, "WHERE e.run_id = $1::bigint"
	        " AND (e.state = 'skipped' OR (e.state = 'done' AND e.reason_code = 'damaged_in_original'))"
	        " AND coalesce(e.reason_code, 'other') = $2 AND e.position > $3::integer ORDER BY e.position LIMIT $4::integer",
	        4, params, CLAMP(limit, 1, 1000), entries, more, error))
		return FALSE;
	if (evidence == NULL)
		return TRUE;
	*evidence = g_ptr_array_new_with_free_func((GDestroyNotify)axis_conversion_run_evidence_free);
	if ((*entries)->len == 0)
		return TRUE;
	/* What the files of this page were skipped on, in one statement. */
	list = g_string_new("{");
	for (i = 0; i < (*entries)->len; i++) {
		const AxisConversionRunEntry *e = g_ptr_array_index(*entries, i);

		g_string_append_printf(list, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", e->id);
	}
	g_string_append_c(list, '}');
	ids = g_string_free(list, FALSE);
	params[0] = ids;
	if (!exec(self, "SELECT e.id, x.c, coalesce(c.rel_path, '') FROM conversion_run_entry e"
	        " CROSS JOIN LATERAL unnest(e.alike_of) WITH ORDINALITY x(c, n) LEFT JOIN conversion c ON c.id = x.c"
	        " WHERE e.id = ANY ($1::bigint[]) ORDER BY e.id, x.n", 1, params, &result, error)) {
		g_clear_pointer(evidence, g_ptr_array_unref);
		return FALSE;
	}
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisConversionRunEvidence *ev = g_new0(AxisConversionRunEvidence, 1);

		ev->entry_id = int_at(result, i, 0);
		ev->conversion_id = int_at(result, i, 1);
		ev->name = text_at(result, i, 2);
		g_ptr_array_add(*evidence, ev);
	}
	return TRUE;
}

gboolean
axis_conversion_runs_excluded(
	AxisConversionRuns  *self,
	gint64               run_id,
	const gchar         *reason,
	gint64               after_size,
	gint64               after_file,
	guint                limit,
	GPtrArray          **out,
	gboolean            *more,
	GError             **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = int_text(run_id);
	g_autofree gchar *size = int_text(after_size);
	g_autofree gchar *file = int_text(after_file);
	g_autofree gchar *n = int_text((gint64)CLAMP(limit, 1, 1000) + 1);
	const gchar *params[5];
	GPtrArray *list;
	guint i;

	*out = NULL;
	*more = FALSE;
	params[0] = id;
	params[1] = reason;
	params[2] = size;
	params[3] = file;
	params[4] = n;
	/* Each file as it is now: kept by hand, or brought over (a run planned
	 * before brought-over-not-kept left those out as kept; they stay on its
	 * list of what it left out, which is its history). */
	if (!exec(self, "SELECT x.file_id, x.size, lr.name, f.rel_path, f.state,"
	        " " AXIS_LIBRARY_SQL_FILE_KEPT_BY_HAND("x.file_id") ","
	        " CASE WHEN " AXIS_LIBRARY_SQL_FILE_BROUGHT("x.file_id") " THEN '" AXIS_LIBRARY_KEPT_HOW_BROUGHT "' END"
	        " FROM conversion_run_excluded x"
	        " LEFT JOIN library_file f ON f.id = x.file_id LEFT JOIN library_root lr ON lr.id = f.root_id"
	        " WHERE x.run_id = $1::bigint AND x.reason = $2"
	        " AND ($4::bigint <= 0 OR x.size < $3::bigint OR (x.size = $3::bigint AND x.file_id < $4::bigint))"
	        " ORDER BY x.size DESC, x.file_id DESC LIMIT $5::integer", 5, params, &result, error))
		return FALSE;
	list = g_ptr_array_new_with_free_func((GDestroyNotify)axis_conversion_run_excluded_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisConversionRunExcluded *x;

		if (i == CLAMP(limit, 1, 1000)) {
			*more = TRUE;
			break;
		}
		x = g_new0(AxisConversionRunExcluded, 1);
		x->file_id = int_at(result, i, 0);
		x->size = int_at(result, i, 1);
		x->root_name = text_at(result, i, 2);
		x->rel_path = text_at(result, i, 3);
		x->state = text_at(result, i, 4);
		x->kept = g_strcmp0(axis_db_result_get_text(result, i, 5), "t") == 0;
		x->kept_how = text_at(result, i, 6);
		g_ptr_array_add(list, x);
	}
	*out = list;
	return TRUE;
}

/* ── Results and the space on each volume ───────────────────────── */

GHashTable *
axis_conversion_run_results_table(AxisDbResult *result)
{
	GHashTable *table = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	guint i;

	for (i = 0; result != NULL && i < axis_db_result_get_n_rows(result); i++) {
		AxisConversionRunResults *r;

		if (axis_db_result_is_null(result, i, 0))
			continue;
		r = g_new0(AxisConversionRunResults, 1);
		r->files = int_at(result, i, 1);
		r->prior = int_at(result, i, 2);
		r->actual = int_at(result, i, 3);
		g_hash_table_replace(table, g_strdup(axis_db_result_get_text(result, i, 0)), r);
	}
	return table;
}

void
axis_conversion_run_volume_free(AxisConversionRunVolume *volume)
{
	if (volume == NULL)
		return;
	g_free(volume->name);
	g_free(volume->state);
	g_free(volume);
}

void
axis_conversion_run_projection_free(AxisConversionRunProjection *projection)
{
	if (projection == NULL)
		return;
	if (projection->volumes != NULL)
		g_ptr_array_unref(projection->volumes);
	g_free(projection);
}

/* The entries a run may still replace, within its caps, while it can ask for
 * files (ready, running, paused): those that wait, those in flight, and
 * those converted as trials (asked for again as replacements when the run
 * is switched to replacing). */
#define TO_COME \
	"(e.state IN ('waiting', 'asked') OR (e.state = 'done' AND e.outcome = 'trial'))" \
	" AND r.state IN ('ready', 'running', 'idle', 'paused') AND (r.cap_unit IS NULL OR e.unit_position <= r.cap_unit)"

gboolean
axis_conversion_runs_projection(
	AxisConversionRuns           *self,
	gint64                        run_id,
	AxisConversionRunProjection **out,
	GError                      **error
){
	g_autoptr(AxisConversionRunProjection) p = g_new0(AxisConversionRunProjection, 1);
	g_autoptr(AxisDbResult) volumes = NULL;
	g_autoptr(AxisDbResult) to_come = NULL;
	g_autoptr(AxisDbResult) next = NULL;
	g_autoptr(AxisDbResult) results = NULL;
	g_autoptr(AxisDbResult) settled = NULL;
	g_autoptr(GHashTable) by_id = g_hash_table_new(g_int64_hash, g_int64_equal);
	g_autoptr(GHashTable) kinds = NULL;
	g_autoptr(GHashTable) used = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autofree gchar *id = int_text(run_id);
	const gchar *params[1];
	GHashTableIter iter;
	gpointer value;
	guint i;

	*out = NULL;
	params[0] = id;
	p->volumes = g_ptr_array_new_with_free_func((GDestroyNotify)axis_conversion_run_volume_free);
	p->keep_original_s = axis_conversions_keep_original(self->conversions);
	p->trial_keep_s = axis_conversion_setting_integer(self->conversions, AXIS_CONVERSION_SETTING_TRIAL_RETENTION,
		G_GINT64_CONSTANT(14) * 86400);

	/* Each volume of the list (files taken out aside), as its last check
	 * found it, with what the replacements done on it saved and the
	 * originals of those still in its recycle folder. */
	if (!exec(self, "SELECT coalesce(e.volume_id, 0), v.name, v.state, coalesce(v.state IN ('online', 'read_only'), false),"
	        " v.total_bytes IS NOT NULL AND v.free_bytes IS NOT NULL AND v.available_bytes IS NOT NULL,"
	        " coalesce(v.total_bytes, 0), coalesce(v.free_bytes, 0),"
	        " coalesce(v.available_bytes, 0), " US("v.space_checked_at") ","
	        " count(*) FILTER (WHERE e.state = 'done' AND e.outcome = 'replace'),"
	        " coalesce(sum(e.size - e.result_size) FILTER (WHERE e.state = 'done' AND e.outcome = 'replace'), 0)::bigint,"
	        " coalesce(sum(coalesce(c.recycle_size, e.size)) FILTER (WHERE e.state = 'done' AND e.outcome = 'replace'"
	        "  AND c.recycle_state = 'kept'), 0)::bigint,"
	        " coalesce(max((extract(epoch FROM c.recycle_remove_after) * 1000000)::bigint) FILTER (WHERE e.state = 'done'"
	        "  AND e.outcome = 'replace' AND c.recycle_state = 'kept'), 0)"
	        " FROM conversion_run_entry e LEFT JOIN volume v ON v.id = e.volume_id"
	        " LEFT JOIN conversion c ON e.state = 'done' AND c.id = e.conversion_id"
	        " WHERE e.run_id = $1::bigint AND e.state <> 'removed'"
	        " GROUP BY coalesce(e.volume_id, 0), v.name, v.state, v.total_bytes, v.free_bytes, v.available_bytes,"
	        " v.space_checked_at"
	        " ORDER BY v.name NULLS LAST, 1", 1, params, &volumes, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(volumes); i++) {
		AxisConversionRunVolume *v = g_new0(AxisConversionRunVolume, 1);

		v->volume_id = int_at(volumes, i, 0);
		v->name = text_at(volumes, i, 1);
		v->state = text_at(volumes, i, 2);
		v->usable = bool_at(volumes, i, 3);
		v->has_space = bool_at(volumes, i, 4);
		v->total_bytes = int_at(volumes, i, 5);
		v->free_bytes = int_at(volumes, i, 6);
		v->available_bytes = int_at(volumes, i, 7);
		v->space_checked_us = int_at(volumes, i, 8);
		v->done = int_at(volumes, i, 9);
		v->saved = int_at(volumes, i, 10);
		v->held = int_at(volumes, i, 11);
		v->held_until_us = int_at(volumes, i, 12);
		g_ptr_array_add(p->volumes, v);
		g_hash_table_insert(by_id, &v->volume_id, v);
	}

	/* The results of the run's revision, by kind; and how many of its files
	 * ran to the end, and how many of those saved nothing. */
	if (!exec(self, AXIS_CONVERSION_RUN_RESULTS_SQL_OF_RUN, 1, params, &results, error))
		return FALSE;
	kinds = axis_conversion_run_results_table(results);
	g_hash_table_iter_init(&iter, kinds);
	while (g_hash_table_iter_next(&iter, NULL, &value)) {
		const AxisConversionRunResults *r = value;

		p->results += r->files;
		if (axis_conversion_run_results_correct(r))
			p->kinds++;
	}
	if (!exec(self, AXIS_CONVERSION_RUN_SETTLED_SQL_OF_RUN, 1, params, &settled, error))
		return FALSE;
	p->settled = int_at(settled, 0, 0);
	p->nothing = int_at(settled, 0, 1);
	p->share = axis_conversion_run_nothing_share(p->settled, p->nothing);

	/* What is still to come on each volume, by kind: corrected again from
	 * the results there are now, else the list's figures.  A file whose trial
	 * result is known (converted as a trial, whether it is still done or was
	 * asked for again as a replacement) has its real saving instead. */
	if (!exec(self, "SELECT coalesce(e.volume_id, 0), e.kind, e.prior_mid IS NOT NULL,"
	        " coalesce(e.result_size, e.trial_size) IS NOT NULL, count(*), coalesce(sum(e.size), 0)::bigint,"
	        " coalesce(sum(e.mid), 0)::bigint, coalesce(sum(e.prior_mid), 0)::bigint,"
	        " coalesce(sum(greatest(e.size - coalesce(e.result_size, e.trial_size), 0)), 0)::bigint"
	        " FROM conversion_run_entry e JOIN conversion_run r ON r.id = e.run_id"
	        " WHERE e.run_id = $1::bigint AND " TO_COME
	        " GROUP BY coalesce(e.volume_id, 0), e.kind, e.prior_mid IS NOT NULL,"
	        "  coalesce(e.result_size, e.trial_size) IS NOT NULL", 1, params, &to_come, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(to_come); i++) {
		gint64 volume = int_at(to_come, i, 0);
		const gchar *kind = axis_db_result_is_null(to_come, i, 1) ? NULL : axis_db_result_get_text(to_come, i, 1);
		gboolean has_prior = bool_at(to_come, i, 2);
		gboolean real = bool_at(to_come, i, 3);
		gint64 files = int_at(to_come, i, 4);
		gint64 size = int_at(to_come, i, 5);
		gint64 mid = int_at(to_come, i, 6);
		gint64 prior = int_at(to_come, i, 7);
		gint64 saved = int_at(to_come, i, 8);
		AxisConversionRunVolume *v = g_hash_table_lookup(by_id, &volume);
		gint64 after = mid;

		if (v == NULL)
			continue;
		v->to_come += files;
		if (real) {
			v->known += saved;
			continue;
		}
		if (has_prior && kind != NULL &&
		    axis_conversion_run_correct(size, prior, g_hash_table_lookup(kinds, kind), &after)) {
			const AxisConversionRunResults *r = g_hash_table_lookup(kinds, kind);

			v->corrected += files;
			/* The results this list's corrections are made of: each kind
			 * used counts once. */
			if (g_hash_table_add(used, g_strdup(kind)))
				p->corrected_results += r->files;
		}
		v->estimate += MAX(size - after, 0);
	}

	/* The file each volume is asked for next (the first that waits by the
	 * list's places): gate 12 needs its high estimate and the floor free on
	 * the volume, and a volume with less cannot be started on. */
	if (!exec(self, "SELECT DISTINCT ON (coalesce(e.volume_id, 0)) coalesce(e.volume_id, 0), e.high"
	        " FROM conversion_run_entry e JOIN conversion_run r ON r.id = e.run_id"
	        " WHERE e.run_id = $1::bigint AND e.state = 'waiting' AND r.state IN ('ready', 'running', 'idle', 'paused')"
	        "  AND (r.cap_unit IS NULL OR e.unit_position <= r.cap_unit)"
	        " ORDER BY coalesce(e.volume_id, 0), e.position", 1, params, &next, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(next); i++) {
		gint64 volume = int_at(next, i, 0);
		AxisConversionRunVolume *v = g_hash_table_lookup(by_id, &volume);

		if (v == NULL || !v->usable || !v->has_space)
			continue;
		v->need_next = int_at(next, i, 1) +
			(gint64)MIN(axis_conversion_space_floor(self->conversions, (guint64)MAX(v->total_bytes, 0)),
				(guint64)G_MAXINT64 / 2);
		v->blocked = v->available_bytes < v->need_next;
	}

	for (i = 0; i < p->volumes->len; i++) {
		AxisConversionRunVolume *v = g_ptr_array_index(p->volumes, i);

		/* The share of files expected to save nothing comes off the
		 * estimates only: a trial's saving is known. */
		v->expected = axis_conversion_run_expected(v->estimate, p->share) + v->known;
		v->estimate += v->known;
		/* The originals in the recycle folder are counted as removed: their
		 * space comes back when they are.  The space is what a conversion
		 * may use (the gate's figure). */
		v->free_after = v->usable && v->has_space ? v->available_bytes + v->held + v->expected : -1;
		p->done += v->done;
		p->saved += v->saved;
		p->held += v->held;
		p->to_come += v->to_come;
		p->estimate += v->estimate;
		p->known += v->known;
		p->expected += v->expected;
		p->corrected += v->corrected;
	}
	*out = g_steal_pointer(&p);
	return TRUE;
}
