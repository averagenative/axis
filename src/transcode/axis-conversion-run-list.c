/*
 * axis-conversion-run-list.c - the suggested list of a conversion run
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Every video file of the scope is read with the estimator's own columns
 * (AXIS_ESTIMATE_SQL_COLUMNS_BASE, axis_estimator_read_row(), the streams by
 * axis_estimator_attach_streams()) and decided by the estimator's own
 * function for the run's revision (axis_estimate_eligibility(), the target
 * configured as every estimate is): there is no second estimator.  Before
 * the estimate, a file the conversions remember for this revision (not
 * worth it, or converted with it already: gate 13) or that has a
 * conversion in flight (gate 11) is not listed, with that reason.  A file
 * the estimator would convert (eligible, or eligible on a volume that is
 * away now, which then waits) is an entry; any other keeps its one reason.
 *
 * It runs as a job, through a cursor, a batch at a time, in one REPEATABLE
 * READ transaction: the list appears whole when the run becomes ready, and
 * describes one moment.  Units are made at the end in SQL: a series (every
 * episode file identification linked to it, whichever TV root it is in), a
 * TV folder that is no identified series (taken as one), or a file; ranked
 * in the run's order (by their estimated saving, largest first, unless
 * another was chosen; ties by the unit's key); a unit's files in season and
 * episode order (then by path).
 *
 * Each file listed keeps its kind (axis_estimate_video_kind()) and the
 * model's uncalibrated middle for it (the priors, decided by the same
 * function with a model that has no sample).  When files of its kind were
 * converted with the revision by a run, at least the floor of them, its
 * estimate is corrected from them (axis_conversion_run_correct()) and the
 * estimator's middle is kept beside it; the order follows the corrected
 * figures.  The results are read in the list's own transaction, so the list
 * describes one moment for them too.
 *
 * A standing run (standing-conversion-runs) takes the files that arrive in
 * its scope later with the same code: the pick-up reads the files past the
 * run's mark that are in neither its list nor its files left out, and
 * decides each one that has settled exactly as the list decided its files
 * (decide()), with the choice about kept files off (it covers the files kept
 * when it was made).  A file that has not settled is not decided, only
 * counted, and the mark stays below it: its import or a step by hand on it
 * is open, a file its import replaced is still in the recycle folder, it is
 * a TV file identification has not looked at, another conversion of it is in
 * flight, its probe is missing or stale, or less than convert.run_quiet has
 * passed since it was linked or found.  New entries take places after every
 * entry there is (add_units()).
 */

#include "transcode/axis-conversion-run-private.h"

#include <json-glib/json-glib.h>
#include <string.h>

#include "db/axis-db-error.h"
#include "jobs/axis-job-builtin.h"
#include "jobs/axis-job-error.h"
#include "jobs/axis-job-lifecycle.h"
#include "transcode/axis-convert-picture.h"
#include "transcode/axis-estimator-load.h"

/* The reasons for leaving a file out that "Convert every file by size
 * alone, with no checks before converting" lifts, and those that "Convert
 * files Axis is not sure of" lifts (docs/PLUGIN-EVENTS.md,
 * conversion.skipped), as arrays of PostgreSQL.  None of a setting's comes
 * back for a file with a size while it is on. */
#define LIFTED_BY_NO_CHECKS "{hdr_uncertain,dolby_vision,hdr10plus,interlaced,field_order_unknown,codec_unknown," \
	"facts_missing,facts_inconsistent,better_codec,already_efficient,would_not_shrink}"
#define LIFTED_BY_UNSURE "{hdr_uncertain,field_order_unknown,facts_missing,facts_inconsistent}"

static const gchar *
lifted_reasons(
	gboolean no_checks,
	gboolean unsure
){
	return no_checks ? LIFTED_BY_NO_CHECKS : unsure ? LIFTED_BY_UNSURE : "{}";
}

#define BATCH "2000"

/* The extra columns, after AXIS_ESTIMATE_SQL_COLUMNS_BASE and its 0 (55). */
#define COL_MEMORY    56
#define COL_IN_FLIGHT 57
#define COL_SERIES    58
#define COL_MOVIE     59
#define COL_FOLDER    60
#define COL_SEASON    61
#define COL_EPISODE   62
#define COL_KEPT      63
/* The pick-up's own (standing-conversion-runs): what the file waits for
 * besides its quiet period (a code, or NULL), when its quiet period ends
 * (epoch seconds), and whether it is still in it. */
#define COL_WAIT        64
#define COL_QUIET_UNTIL 65
#define COL_QUIET       66

typedef struct
{
	gint64 files;
	gint64 bytes;
} Count;

typedef struct
{
	AxisConversionRuns       *self;
	AxisDbConn               *conn;
	AxisJobContext           *context;
	gint64                    run_id;
	gchar                    *run_text;
	AxisEstimateTarget        target;
	AxisEstimateModel        *model;
	GHashTable               *reasons;	/* reason -> Count */
	JsonBuilder              *entries;
	guint                     n_entries;
	JsonBuilder              *excluded;
	guint                     n_excluded;
	gint64                    scope_files;
	gint64                    listed;
	/* convert-kept-files: the run's choice (the reason "kept" is lifted,
	 * and no other), and whether this job adds the files left out as kept
	 * to a list there is already instead of making the list. */
	gboolean                  convert_kept;
	gboolean                  adding;
	/* run-projection-orderings-estimates: the order of the list; the model
	 * without samples (the reference of a correction); the results of the
	 * revision by kind (AxisConversionRunResults); files corrected. */
	AxisConversionRunOrder    order;
	AxisEstimateModel        *prior;
	GHashTable               *results;
	gint64                    corrected;
	/* standing-conversion-runs: picking up the files that arrived since the
	 * run's mark (@after); the quiet period; the files that wait (in their
	 * quiet period, or for something else), the lowest id among them
	 * (G_MAXINT64: none) and when the first quiet one ends (epoch seconds, 0:
	 * none); the revision, for the results read when a file is decided. */
	gboolean                  picking;
	gint64                    after;
	gint64                    quiet_s;
	gint64                    quiet;
	gint64                    held;
	gint64                    first_wait;
	gint64                    quiet_until;
	gint64                    revision_id;
	gboolean                  results_read;
	/* standing-conversion-runs: the library folders the run covers (an
	 * array as PostgreSQL writes it; NULL: every folder of its scope); the
	 * pass that looks again at the files the run left out as pinned whose
	 * links have dropped since, and the files it decided again. */
	gchar                    *standing_roots;
	gboolean                  relooking;
	GArray                   *relooked;
	gint64                    relook_decided;
} List;

static gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

static gint64
int_at(
	AxisDbResult *result,
	guint         row,
	guint         column,
	gint64        fallback
){
	gint64 value = fallback;

	if (!axis_db_result_is_null(result, row, column))
		axis_db_result_get_int64(result, row, column, &value);
	return value;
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

static void
count(
	List        *l,
	const gchar *reason,
	gint64       bytes
){
	Count *c = g_hash_table_lookup(l->reasons, reason);

	if (c == NULL) {
		c = g_new0(Count, 1);
		g_hash_table_insert(l->reasons, g_strdup(reason), c);
	}
	c->files++;
	c->bytes += MAX(bytes, 0);
}

static void
begin_batches(List *l)
{
	g_clear_object(&l->entries);
	g_clear_object(&l->excluded);
	l->entries = json_builder_new();
	l->excluded = json_builder_new();
	json_builder_begin_array(l->entries);
	json_builder_begin_array(l->excluded);
	l->n_entries = 0;
	l->n_excluded = 0;
}

/* Writes what the batch kept: the entries, the files left out. */
static gboolean
flush(
	List    *l,
	GError **error
){
	g_autofree gchar *run = int_text(l->run_id);
	const gchar *params[3];

	json_builder_end_array(l->entries);
	json_builder_end_array(l->excluded);
	params[0] = run;
	if (l->n_entries > 0) {
		g_autoptr(JsonGenerator) generator = json_generator_new();
		g_autoptr(JsonNode) root = json_builder_get_root(l->entries);
		g_autofree gchar *json = NULL;

		json_generator_set_root(generator, root);
		json = json_generator_to_data(generator, NULL);
		params[1] = json;
		params[2] = l->picking ? "true" : "false";
		if (!axis_db_conn_exec(l->conn, "INSERT INTO conversion_run_entry (run_id, unit_key, unit_kind, unit_title_id,"
		        " unit_path, file_id, volume_id, root_id, rel_path, season_number, episode_number, size, low, mid, high,"
		        " convert_kept, kind, prior_mid, model_mid, corrected_from, added_at)"
		        " SELECT $1::bigint, x.k, x.uk, x.t, x.up, x.f, x.v, x.r, x.p, x.s, x.e, x.z, x.l, x.m, x.h, x.kk,"
		        "  x.kd, x.pm, x.mm, x.cf, CASE WHEN $3::boolean THEN now() END"
		        " FROM jsonb_to_recordset($2::jsonb) AS x(k text, uk text, t bigint, up text, f bigint, v bigint,"
		        "  r bigint, p text, s integer, e integer, z bigint, l bigint, m bigint, h bigint, kk boolean, kd text,"
		        "  pm bigint, mm bigint, cf integer)", 3, params, NULL, error))
			return FALSE;
	}
	if (l->n_excluded > 0) {
		g_autoptr(JsonGenerator) generator = json_generator_new();
		g_autoptr(JsonNode) root = json_builder_get_root(l->excluded);
		g_autofree gchar *json = NULL;

		json_generator_set_root(generator, root);
		json = json_generator_to_data(generator, NULL);
		params[1] = json;
		params[2] = l->picking ? "true" : "false";
		if (!axis_db_conn_exec(l->conn, "INSERT INTO conversion_run_excluded (run_id, reason, file_id, size, added_at)"
		        " SELECT $1::bigint, x.w, x.f, x.z, CASE WHEN $3::boolean THEN now() END"
		        " FROM jsonb_to_recordset($2::jsonb) AS x(w text, f bigint, z bigint)"
		        " ON CONFLICT DO NOTHING", 3, params, NULL, error))
			return FALSE;
	}
	begin_batches(l);
	return TRUE;
}

static void
exclude(
	List                   *l,
	const AxisEstimateFile *file,
	const gchar            *reason
){
	count(l, reason, file->index.size);
	json_builder_begin_object(l->excluded);
	json_builder_set_member_name(l->excluded, "w");
	json_builder_add_string_value(l->excluded, reason);
	json_builder_set_member_name(l->excluded, "f");
	json_builder_add_int_value(l->excluded, file->index.file_id);
	json_builder_set_member_name(l->excluded, "z");
	json_builder_add_int_value(l->excluded, MAX(file->index.size, 0));
	json_builder_end_object(l->excluded);
	l->n_excluded++;
}

static void
add_null_or_int(
	JsonBuilder *b,
	const gchar *member,
	gint64       value,
	gboolean     present
){
	json_builder_set_member_name(b, member);
	if (present)
		json_builder_add_int_value(b, value);
	else
		json_builder_add_null_value(b);
}

/* A file the pick-up does not decide yet: counted, and the run's mark kept
 * below it. */
static void
wait_for(
	List                   *l,
	const AxisEstimateFile *file,
	gboolean                quiet,
	gint64                  until
){
	if (quiet) {
		l->quiet++;
		if (until > 0 && (l->quiet_until == 0 || until < l->quiet_until))
			l->quiet_until = until;
	} else {
		l->held++;
	}
	/* A file left out before and looked at again is below the mark, and is
	 * found again by its exclusion. */
	if (!l->relooking)
		l->first_wait = MIN(l->first_wait, file->index.file_id);
}

/* One file of the scope, with the run's own columns of @result's @row. */
static void
decide(
	List                   *l,
	const AxisEstimateFile *file,
	AxisDbResult           *result,
	guint                   row
){
	AxisEstimateResult estimate;
	AxisEstimateResult prior;
	AxisEstimateReason reason;
	g_autofree gchar *kind_text = NULL;
	gint64 prior_mid = -1;
	gint64 low;
	gint64 mid;
	gint64 high;
	gint64 from = 0;
	const gchar *memory = axis_db_result_is_null(result, row, COL_MEMORY) ? NULL :
		axis_db_result_get_text(result, row, COL_MEMORY);
	gboolean series = !axis_db_result_is_null(result, row, COL_SERIES);
	gboolean movie = !axis_db_result_is_null(result, row, COL_MOVIE);
	const gchar *folder = axis_db_result_is_null(result, row, COL_FOLDER) ? NULL :
		axis_db_result_get_text(result, row, COL_FOLDER);
	g_autofree gchar *key = NULL;
	gboolean kept = bool_at(result, row, COL_KEPT);
	const gchar *kind;
	const gchar *unit_path;
	gint64 title = 0;

	/* The pick-up: a file that has not settled is not decided now. */
	if (l->picking) {
		if (!axis_db_result_is_null(result, row, COL_WAIT) || bool_at(result, row, COL_IN_FLIGHT)) {
			wait_for(l, file, FALSE, 0);
			return;
		}
		if (bool_at(result, row, COL_QUIET)) {
			wait_for(l, file, TRUE, int_at(result, row, COL_QUIET_UNTIL, 0));
			return;
		}
	}
	l->scope_files++;
	/* A file a person keeps by hand: a run replaces files, and does not
	 * replace this one (gate "kept"), until the keep is lifted, or unless an
	 * administrator chose, for this run, to convert kept files.  A file
	 * brought over is not kept for this (brought-over-not-kept): it is listed
	 * as any file.  The choice passes over this reason only: the file is
	 * decided by everything below exactly as a file that is not kept.  The
	 * entry says that the choice covers it (it is kept now); a file that is
	 * not kept now is not covered, and a mark set on it later refuses it when
	 * its turn comes.  The one test: axis_library_conversion_may_replace(). */
	if (!axis_library_conversion_may_replace(kept, l->convert_kept)) {
		exclude(l, file, "kept");
		return;
	}
	/* What the conversions remember of the file for this revision, and a
	 * conversion in flight: gates 13 and 11, before the estimate. */
	if (g_strcmp0(memory, "not_worth_it") == 0 || g_strcmp0(memory, "converted") == 0 ||
	    g_strcmp0(memory, "not_smaller") == 0) {
		exclude(l, file, memory);
		return;
	}
	if (bool_at(result, row, COL_IN_FLIGHT)) {
		exclude(l, file, "in_flight");
		return;
	}
	memset(&estimate, 0, sizeof(estimate));
	reason = axis_estimate_eligibility(file, &l->target, l->model, &estimate);
	/* Not probed yet, or changed since its probe: the pick-up waits for the
	 * probe rather than leave the file out for good.  A pinned file (other
	 * hard links, a download still seeding) is judged once its probe is
	 * there too: its links may drop by the next scan, and the run looks at a
	 * file it left out as pinned again when they do. */
	if (l->picking && reason == AXIS_ESTIMATE_PINNED) {
		AxisEstimateFile unpinned = *file;
		AxisEstimateResult ignored;

		unpinned.index.pinned = FALSE;
		unpinned.index.nlink = 1;
		memset(&ignored, 0, sizeof(ignored));
		if (axis_estimate_eligibility(&unpinned, &l->target, l->model, &ignored) == AXIS_ESTIMATE_NOT_PROBED ||
		    axis_estimate_eligibility(&unpinned, &l->target, l->model, &ignored) == AXIS_ESTIMATE_PROBE_STALE)
			reason = AXIS_ESTIMATE_NOT_PROBED;
	}
	if (l->picking && (reason == AXIS_ESTIMATE_NOT_PROBED || reason == AXIS_ESTIMATE_PROBE_STALE)) {
		l->scope_files--;
		wait_for(l, file, FALSE, 0);
		return;
	}
	if (!axis_estimate_result_converts(&estimate) || !estimate.sized) {
		exclude(l, file, axis_estimate_reason_to_string(reason == AXIS_ESTIMATE_ELIGIBLE ?
			AXIS_ESTIMATE_FACTS_MISSING : reason));
		return;
	}
	/* The kind and the uncalibrated figure; the estimate corrected from the
	 * results of its kind when there are enough. */
	kind_text = axis_estimate_video_kind(file->info, l->target.encoder);
	memset(&prior, 0, sizeof(prior));
	axis_estimate_eligibility(file, &l->target, l->prior, &prior);
	/* A file counted at its own size has no figure to correct, nor one to
	 * correct others by (with no checks, as that setting has it). */
	if (prior.sized && (l->target.no_checks || !prior.own_size))
		prior_mid = prior.mid;
	low = estimate.low;
	mid = estimate.mid;
	high = estimate.high;
	if (kind_text != NULL && prior_mid >= 0) {
		const AxisConversionRunResults *results = l->results != NULL ?
			g_hash_table_lookup(l->results, kind_text) : NULL;
		gint64 corrected = 0;

		if (axis_conversion_run_correct(MAX(file->index.size, 0), prior_mid, results, &corrected)) {
			axis_conversion_run_correct_range(MAX(file->index.size, 0), estimate.low, estimate.mid, estimate.high,
				corrected, &low, &high);
			mid = corrected;
			from = results->files;
			/* The corrected figure decides eligibility as the model's
			 * does: a file that would save less than the profile's
			 * minimum is left out. */
			if (!l->target.no_checks && !axis_estimate_saving_enough(&l->target, MAX(file->index.size, 0), corrected)) {
				exclude(l, file, axis_estimate_reason_to_string(AXIS_ESTIMATE_WOULD_NOT_SHRINK));
				return;
			}
			l->corrected++;
		}
	}
	/* Its unit. */
	if (series) {
		title = int_at(result, row, COL_SERIES, 0);
		key = g_strdup_printf("s:%" G_GINT64_FORMAT, title);
		kind = "series";
		unit_path = folder != NULL ? folder : file->index.rel_path;
	} else if (folder != NULL) {
		key = g_strdup_printf("d:%" G_GINT64_FORMAT ":%s", file->index.root_id, folder);
		kind = "folder";
		unit_path = folder;
	} else {
		if (movie)
			title = int_at(result, row, COL_MOVIE, 0);
		key = g_strdup_printf("f:%" G_GINT64_FORMAT, file->index.file_id);
		kind = movie ? "movie" : "file";
		unit_path = file->index.rel_path;
	}
	json_builder_begin_object(l->entries);
	json_builder_set_member_name(l->entries, "k");
	json_builder_add_string_value(l->entries, key);
	json_builder_set_member_name(l->entries, "uk");
	json_builder_add_string_value(l->entries, kind);
	add_null_or_int(l->entries, "t", title, title > 0);
	json_builder_set_member_name(l->entries, "up");
	json_builder_add_string_value(l->entries, unit_path);
	json_builder_set_member_name(l->entries, "f");
	json_builder_add_int_value(l->entries, file->index.file_id);
	json_builder_set_member_name(l->entries, "v");
	json_builder_add_int_value(l->entries, file->index.volume_id);
	json_builder_set_member_name(l->entries, "r");
	json_builder_add_int_value(l->entries, file->index.root_id);
	json_builder_set_member_name(l->entries, "p");
	json_builder_add_string_value(l->entries, file->index.rel_path);
	add_null_or_int(l->entries, "s", int_at(result, row, COL_SEASON, 0), !axis_db_result_is_null(result, row, COL_SEASON));
	add_null_or_int(l->entries, "e", int_at(result, row, COL_EPISODE, 0),
		!axis_db_result_is_null(result, row, COL_EPISODE));
	json_builder_set_member_name(l->entries, "z");
	json_builder_add_int_value(l->entries, MAX(file->index.size, 0));
	json_builder_set_member_name(l->entries, "l");
	json_builder_add_int_value(l->entries, low);
	json_builder_set_member_name(l->entries, "m");
	json_builder_add_int_value(l->entries, mid);
	json_builder_set_member_name(l->entries, "h");
	json_builder_add_int_value(l->entries, high);
	json_builder_set_member_name(l->entries, "kk");
	json_builder_add_boolean_value(l->entries, kept && l->convert_kept);
	json_builder_set_member_name(l->entries, "kd");
	if (kind_text != NULL)
		json_builder_add_string_value(l->entries, kind_text);
	else
		json_builder_add_null_value(l->entries);
	add_null_or_int(l->entries, "pm", prior_mid, prior_mid >= 0);
	add_null_or_int(l->entries, "mm", estimate.mid, from > 0);
	add_null_or_int(l->entries, "cf", from, from > 0);
	json_builder_end_object(l->entries);
	l->n_entries++;
	l->listed++;
}

/* An array of ids as PostgreSQL wrote it, as a list for IN (): digits and
 * commas only ("0" for none). */
static gchar *
id_list(const gchar *array)
{
	GString *ids = g_string_new(NULL);
	const gchar *p;

	for (p = array != NULL ? array : ""; *p != '\0'; p++) {
		if (g_ascii_isdigit(*p) || *p == ',')
			g_string_append_c(ids, *p);
	}
	if (ids->len == 0)
		g_string_append(ids, "0");
	return g_string_free(ids, FALSE);
}

/* The scope as SQL over f and r (numbers only, from the run's row).  A
 * standing run covers the library folders of @standing_roots only: those
 * its scope reached when it was planned. */
static gchar *
scope_sql(
	const gchar *scope,
	const gchar *root_ids,
	gint64       title_id,
	gboolean     picking,
	const gchar *standing_roots
){
	g_autofree gchar *only = NULL;
	g_autofree gchar *roots = NULL;

	if (standing_roots != NULL) {
		g_autofree gchar *ids = id_list(standing_roots);

		only = g_strdup_printf(" AND r.id IN (%s)", ids);
	}
	if (g_strcmp0(scope, "tv") == 0)
		return g_strdup_printf("r.media_type = 'tv'%s", only != NULL ? only : "");
	if (g_strcmp0(scope, "roots") == 0) {
		roots = id_list(root_ids);
		return g_strdup_printf("r.media_type IN ('movies', 'tv', 'other') AND r.id IN (%s)%s", roots,
			only != NULL ? only : "");
	}
	/* The pick-up also reads a TV file identification has not looked at
	 * that is in a folder of the series: it waits for that, rather than be
	 * passed by.  One in another folder is another series' matter. */
	if (g_strcmp0(scope, "series") == 0) {
		g_autofree gchar *unidentified = picking ? g_strdup_printf(" OR (lif.file_id IS NULL AND EXISTS (SELECT 1"
			" FROM library_identity si WHERE si.root_id = f.root_id AND si.title_id = %" G_GINT64_FORMAT
			" AND si.state = 'linked' AND si.rel_path <> '' AND starts_with(f.rel_path, si.rel_path || '/')))",
			title_id) : NULL;

		return g_strdup_printf("r.media_type = 'tv' AND (li.title_id = %" G_GINT64_FORMAT "%s)%s", title_id,
			unidentified != NULL ? unidentified : "", only != NULL ? only : "");
	}
	return g_strdup_printf("r.media_type = 'movies'%s", only != NULL ? only : "");
}

/* The results of the run's revision by kind, as the connection sees them. */
static gboolean
read_results(
	List    *l,
	GError **error
){
	g_autoptr(AxisDbResult) results = NULL;
	g_autofree gchar *revision_text = int_text(l->revision_id);
	const gchar *params[1];

	params[0] = revision_text;
	if (!axis_db_conn_exec(l->conn, AXIS_CONVERSION_RUN_RESULTS_SQL, 1, params, &results, error))
		return FALSE;
	if (l->results != NULL)
		g_hash_table_unref(l->results);
	l->results = axis_conversion_run_results_table(results);
	l->results_read = TRUE;
	return TRUE;
}

static gboolean
read_scope(
	List         *l,
	const gchar  *scope,
	const gchar  *root_ids,
	gint64        title_id,
	gint64        revision_id,
	GError      **error
){
	g_autofree gchar *where = NULL;
	g_autofree gchar *sql = NULL;
	g_autofree gchar *columns = NULL;

	where = scope_sql(scope, root_ids, title_id, l->picking, l->standing_roots);
	/* Adding to a list there is: only the files it left out as kept. */
	if (l->adding) {
		g_autofree gchar *scope_only = g_steal_pointer(&where);

		where = g_strdup_printf("%s AND f.id IN (SELECT x.file_id FROM conversion_run_excluded x WHERE x.run_id = %"
			G_GINT64_FORMAT " AND x.reason = 'kept')", scope_only, l->run_id);
	}
	/* The pick-up: the files past the run's mark that it has neither
	 * listed nor left out (a file is decided once), with what each waits
	 * for.  Numbers only reach the statement. */
	if (l->picking && !l->relooking) {
		g_autofree gchar *scope_only = g_steal_pointer(&where);

		where = g_strdup_printf("%s AND f.id > %" G_GINT64_FORMAT
			" AND NOT EXISTS (SELECT 1 FROM conversion_run_entry pe WHERE pe.file_id = f.id AND pe.run_id = %" G_GINT64_FORMAT ")"
			" AND NOT EXISTS (SELECT 1 FROM conversion_run_excluded px WHERE px.file_id = f.id AND px.run_id = %"
			G_GINT64_FORMAT ")", scope_only, l->after, l->run_id, l->run_id);
	}
	/* Looked at again: the files the run left out as pinned after its
	 * list was made whose links have dropped since (the download client
	 * removed its copy, and a scan saw it).  With "Convert every file by
	 * size alone" or "Convert files Axis is not sure of" on, also the files
	 * it left out after its list was made for a reason that setting lifts
	 * (lifted_reasons()): switched on later, it reaches the
	 * files that arrived before.  None of those reasons comes back while
	 * the setting stays on, so a file is not looked at again each time. */
	if (l->relooking) {
		g_autofree gchar *scope_only = g_steal_pointer(&where);

		where = g_strdup_printf("%s AND f.id IN (SELECT px.file_id FROM conversion_run_excluded px"
			" WHERE px.run_id = %" G_GINT64_FORMAT " AND px.added_at IS NOT NULL"
			" AND ((px.reason = 'pinned' AND NOT f.pinned AND f.nlink = 1)"
			" OR (px.reason = ANY ('%s'::text[]) AND f.size > 0)))"
			" AND NOT EXISTS (SELECT 1 FROM conversion_run_entry pe WHERE pe.file_id = f.id"
			" AND pe.run_id = %" G_GINT64_FORMAT ")", scope_only, l->run_id,
			lifted_reasons(l->target.no_checks, l->target.unsure), l->run_id);
	}
	if (l->picking)
		columns = g_strdup_printf(", " AXIS_CONVERSION_SETTLE_SQL ","
			" extract(epoch FROM pst.settled)::bigint + %" G_GINT64_FORMAT ","
			" pst.settled > now() - %" G_GINT64_FORMAT " * interval '1 second'", l->quiet_s, l->quiet_s);
	sql = g_strdup_printf("DECLARE axis_run_files NO SCROLL CURSOR FOR"
		" SELECT " AXIS_ESTIMATE_SQL_COLUMNS_BASE ", 0,"
		" mem.reason,"
		" EXISTS (SELECT 1 FROM conversion c WHERE c.file_id = f.id"
		"  AND c.state IN ('queued', 'encoding', 'verifying', 'placing')),"
		" CASE WHEN r.media_type = 'tv' AND mt.kind = 'series' THEN li.title_id END,"
		" CASE WHEN r.media_type = 'movies' AND mt.kind = 'film' THEN li.title_id END,"
		" CASE WHEN r.media_type = 'tv' AND strpos(f.rel_path, '/') > 0 THEN split_part(f.rel_path, '/', 1) END,"
		" ep.season_number, ep.number,"
		" " AXIS_LIBRARY_SQL_FILE_KEPT_BY_HAND("f.id") "%s"
		" " AXIS_ESTIMATE_SQL_FROM
		" LEFT JOIN conversion_memory mem ON mem.file_id = f.id AND mem.revision_id = %" G_GINT64_FORMAT
		" LEFT JOIN library_identity_file lif ON lif.file_id = f.id"
		" LEFT JOIN library_identity li ON li.id = lif.identity_id AND li.state = 'linked'"
		" LEFT JOIN meta_title mt ON mt.id = li.title_id"
		" LEFT JOIN library_identity_episode ep ON ep.file_id = lif.file_id AND ep.position = 0"
		"  AND ep.air_date IS NULL%s"
		" WHERE f.kind = 'video' AND f.state = 'present' AND %s"
		" ORDER BY f.id", columns != NULL ? columns : "", revision_id, l->picking ? " LEFT JOIN LATERAL (SELECT "
		AXIS_CONVERSION_SETTLED_AT_SQL " AS settled) pst ON true" : "", where);
	if (!axis_db_conn_exec(l->conn, sql, 0, NULL, NULL, error))
		return FALSE;
	begin_batches(l);
	for (;;) {
		g_autoptr(AxisDbResult) result = NULL;
		g_autoptr(AxisEstimateRows) batch = NULL;
		guint n;
		guint i;

		if (l->context != NULL && axis_job_context_is_cancelled(l->context)) {
			g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_CANCELLED, "cancelled");
			return FALSE;
		}
		if (!axis_db_conn_exec(l->conn, "FETCH " BATCH " FROM axis_run_files", 0, NULL, &result, error))
			return FALSE;
		n = axis_db_result_get_n_rows(result);
		if (n == 0)
			break;
		batch = axis_estimate_rows_new();
		for (i = 0; i < n; i++)
			g_ptr_array_add(batch->owned, axis_estimator_read_row(batch, result, i));
		if (!axis_estimator_attach_streams(l->conn, batch, 0, error))
			return FALSE;
		/* The pick-up reads the results the first time a file may be
		 * decided. */
		if (l->picking && !l->results_read) {
			for (i = 0; i < n && !l->results_read; i++) {
				if (axis_db_result_is_null(result, i, COL_WAIT) && !bool_at(result, i, COL_QUIET) &&
				    !bool_at(result, i, COL_IN_FLIGHT) && !read_results(l, error))
					return FALSE;
			}
		}
		for (i = 0; i < n; i++) {
			const AxisEstimateFile *file = &((AxisEstimateLoaded *)g_ptr_array_index(batch->owned, i))->file;
			gint64 waiting = l->quiet + l->held;

			decide(l, file, result, i);
			/* Decided again: its exclusion goes, for what it is now
			 * (written by flush(), or left out once more). */
			if (l->relooking && l->quiet + l->held == waiting)
				g_array_append_val(l->relooked, file->index.file_id);
		}
		if (l->relooking && l->relooked->len > 0) {
			GString *ids = g_string_new("{");
			g_autofree gchar *run = int_text(l->run_id);
			const gchar *params[3];
			guint k;
			gboolean deleted;

			for (k = 0; k < l->relooked->len; k++)
				g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, k > 0 ? "," : "",
					g_array_index(l->relooked, gint64, k));
			g_string_append_c(ids, '}');
			params[0] = run;
			params[1] = ids->str;
			params[2] = lifted_reasons(l->target.no_checks, l->target.unsure);
			deleted = axis_db_conn_exec(l->conn, "DELETE FROM conversion_run_excluded WHERE run_id = $1::bigint"
				" AND added_at IS NOT NULL AND (reason = 'pinned' OR reason = ANY ($3::text[]))"
				" AND file_id = ANY ($2::bigint[])", 3, params, NULL, error);
			g_string_free(ids, TRUE);
			if (!deleted)
				return FALSE;
			l->relook_decided += l->relooked->len;
			g_array_set_size(l->relooked, 0);
		}
		if (!flush(l, error))
			return FALSE;
		if (l->context != NULL) {
			g_autofree gchar *message = g_strdup_printf("%" G_GINT64_FORMAT " files looked at, %" G_GINT64_FORMAT
				" listed", l->scope_files, l->listed);

			axis_job_context_set_progress(l->context, 0.5, message);
		}
	}
	json_builder_end_array(l->entries);
	json_builder_end_array(l->excluded);
	g_clear_object(&l->entries);
	g_clear_object(&l->excluded);
	return axis_db_conn_exec(l->conn, "CLOSE axis_run_files", 0, NULL, NULL, error);
}

/*
 * The order of units for the run's order, over u (a unit's sums: bytes, mid,
 * unit_key) and v (the volume that holds most of its bytes, m.volume_id).
 * Ties are broken by the unit's key, which is unique in a run, so the same
 * files always give the same order.  Fixed texts only.
 */
static const gchar *
order_sql(AxisConversionRunOrder order)
{
	switch (order) {
	case AXIS_CONVERSION_RUN_FULLEST_VOLUME:
		/* The least space available to a conversion first (the figure gate 12
		 * reads, not the space the file system keeps for itself); a volume
		 * whose space is not known, or
		 * files whose volume is gone, last; on each volume, by saving. */
		return "v.available_bytes IS NULL, v.available_bytes, m.volume_id NULLS LAST, u.bytes - u.mid DESC, u.unit_key";
	case AXIS_CONVERSION_RUN_BY_SIZE:
		return "u.bytes DESC, u.unit_key";
	default:
		return "u.bytes - u.mid DESC, u.unit_key";
	}
}

/*
 * The units of the entries not in a unit yet, ranked in the run's order,
 * after the units there are (none, for a list being made): with @adding,
 * only the entries added (position 0) whose unit the list does not have.
 * A unit is on the volume that holds most of its bytes (the lowest volume's
 * id on a tie), as the list found its files.
 */
static gboolean
rank_units(
	List      *l,
	gboolean   adding,
	GError   **error
){
	g_autofree gchar *run = int_text(l->run_id);
	g_autofree gchar *sql = NULL;
	const gchar *only = adding ? " AND e.position = 0 AND NOT EXISTS (SELECT 1 FROM conversion_run_unit x"
		" WHERE x.run_id = $1::bigint AND x.unit_key = e.unit_key)" : "";
	const gchar *params[1];

	params[0] = run;
	sql = g_strdup_printf("INSERT INTO conversion_run_unit (run_id, position, unit_key, kind, title_id, root_id,"
		" rel_path, files, bytes, mid)"
		" SELECT $1::bigint, (SELECT coalesce(max(x.position), 0) FROM conversion_run_unit x WHERE x.run_id = $1::bigint)"
		"  + row_number() OVER (ORDER BY %s), u.unit_key, u.kind, u.title_id, u.root_id, u.unit_path, u.files, u.bytes,"
		"  u.mid"
		" FROM (SELECT e.unit_key, min(e.unit_kind) AS kind, min(e.unit_title_id) AS title_id, min(e.root_id) AS root_id,"
		"   min(e.unit_path) AS unit_path, count(*) AS files, sum(e.size) AS bytes, sum(e.mid) AS mid"
		"  FROM conversion_run_entry e WHERE e.run_id = $1::bigint%s GROUP BY e.unit_key) u"
		" LEFT JOIN (SELECT DISTINCT ON (b.unit_key) b.unit_key, b.volume_id FROM (SELECT e.unit_key, e.volume_id,"
		"   sum(e.size) AS bytes FROM conversion_run_entry e WHERE e.run_id = $1::bigint%s"
		"   GROUP BY e.unit_key, e.volume_id) b ORDER BY b.unit_key, b.bytes DESC, b.volume_id NULLS LAST) m"
		"  ON m.unit_key = u.unit_key"
		" LEFT JOIN volume v ON v.id = m.volume_id", order_sql(l->order), only, only);
	return axis_db_conn_exec(l->conn, sql, 1, params, NULL, error);
}

/*
 * The entries and units of the run are written in the list's own
 * transaction, which autovacuum cannot see: the statistics know none of
 * them, and once the tables were analysed with the entries of other runs in
 * them (as they are after the first run), the planner takes this run for a
 * row or two.  Misled, it joined the units to the entries in a nested loop,
 * every entry of the run for every unit: 6,000 units and 49,500 entries were
 * 297 million rows looked at, a minute on a developer's machine and over
 * three on a GitHub runner, against the list's statement timeout.  So the
 * nested loop is ruled out for the statements that join them (and allowed
 * again for the rest of the transaction), as for the scan's directories
 * (axis_library_index_update_dirs()).
 *
 * An index on the entries' (run_id, unit_key) is no cure, measured with the
 * scale test of tests/test-web-conversion-runs.c on four cores: taking the
 * run for a row, the planner sees nothing to gain in looking up each unit's
 * entries by their key, and still read every entry of the run for every
 * unit, from that index (the second list 96 to 98 s, against 64 to 65 s
 * without it).  With nested loops off it joined by merge on the index
 * (18 ms) instead of by hash (15 ms), and keeping the index up to date made
 * every list 0.3 s slower (9.0 s against 8.7 s for the first), so there is
 * none.
 *
 * Nor is an ANALYZE of the two tables in the list's transaction, before the
 * joins, though it gives the planner the right numbers (the second list
 * 9.0 to 9.3 s, the ANALYZE 50 to 60 ms of it, the same test): it waits for
 * a lock that a VACUUM or another session's ANALYZE holds (that session's
 * until it commits), and past the lock timeout the list fails; with
 * SKIP_LOCKED, or for a role that may not analyse the tables, it is skipped
 * with a warning, and the joins are planned as misled as before.  The
 * setting depends on nothing.  The tables are analysed once the list is
 * committed instead (analyse_run_tables()), for what reads the run then.
 */
static gboolean
no_nested_loops(
	List      *l,
	gboolean   off,
	GError   **error
){
	return axis_db_conn_exec(l->conn, off ? "SET LOCAL enable_nestloop = off" : "RESET enable_nestloop", 0, NULL, NULL,
		error);
}

/*
 * Once a list is committed, its entries and units are analysed, so that
 * what reads the run from then on (its pages, its steps) is planned knowing
 * its rows.  Autovacuum analyses a table once a tenth of it has changed:
 * with the entries of many runs in the table, only several runs later, and
 * until then every statement about the new run takes it for a row or two
 * (the page of a second run of 50,000 files: 270 ms, against 130 ms
 * analysed).  ANALYZE reads a sample of 30,000 rows whatever the table's
 * size: 0.2 s of a list with 100,000 entries, 0.35 s with 3,000,000, on four
 * cores with the tables in memory (on a disk, up to 30,000 pages read).
 *
 * After the commit, in a transaction of its own: the lock it takes (SHARE
 * UPDATE EXCLUSIVE, which no read or write of the tables waits for) is held
 * for the ANALYZE alone, and the list stands whatever becomes of it.
 * SKIP_LOCKED: a table that a VACUUM or another ANALYZE holds is skipped
 * rather than waited for, and keeps the statistics it has, as does one this
 * role may not analyse (PostgreSQL warns, and the warning is logged).
 */
static void
analyse_run_tables(List *l)
{
	g_autoptr(GError) local = NULL;

	if (!axis_db_conn_exec(l->conn, "ANALYZE (SKIP_LOCKED) conversion_run_entry, conversion_run_unit", 0, NULL, NULL,
	        &local))
		g_message("conversion runs: run %" G_GINT64_FORMAT ": its entries and units could not be analysed: %s",
			l->run_id, local->message);
}

/* The units, ranked; every entry's unit and place in the run's order. */
static gboolean
make_units(
	List    *l,
	GError **error
){
	g_autofree gchar *run = int_text(l->run_id);
	const gchar *params[1];

	params[0] = run;
	return no_nested_loops(l, TRUE, error) &&
		rank_units(l, FALSE, error) &&
		axis_db_conn_exec(l->conn, "UPDATE conversion_run_entry e SET unit_position = o.unit, position = o.n"
		" FROM (SELECT e2.id, u.position AS unit, row_number() OVER (ORDER BY u.position, e2.season_number NULLS LAST,"
		"  e2.episode_number NULLS LAST, e2.rel_path, e2.id) AS n FROM conversion_run_entry e2"
		"  JOIN conversion_run_unit u ON u.run_id = e2.run_id AND u.unit_key = e2.unit_key"
		"  WHERE e2.run_id = $1::bigint) o WHERE e.run_id = $1::bigint AND e.id = o.id", 1, params, NULL, error) &&
		no_nested_loops(l, FALSE, error);
}

static gboolean
write_reasons(
	List    *l,
	GError **error
){
	g_autoptr(JsonBuilder) builder = json_builder_new();
	g_autoptr(JsonGenerator) generator = json_generator_new();
	g_autoptr(JsonNode) root = NULL;
	g_autofree gchar *json = NULL;
	g_autofree gchar *run = int_text(l->run_id);
	GHashTableIter iter;
	gpointer key;
	gpointer value;
	const gchar *params[2];

	json_builder_begin_array(builder);
	g_hash_table_iter_init(&iter, l->reasons);
	while (g_hash_table_iter_next(&iter, &key, &value)) {
		const Count *c = value;

		json_builder_begin_object(builder);
		json_builder_set_member_name(builder, "w");
		json_builder_add_string_value(builder, key);
		json_builder_set_member_name(builder, "n");
		json_builder_add_int_value(builder, c->files);
		json_builder_set_member_name(builder, "b");
		json_builder_add_int_value(builder, c->bytes);
		json_builder_end_object(builder);
	}
	json_builder_end_array(builder);
	root = json_builder_get_root(builder);
	json_generator_set_root(generator, root);
	json = json_generator_to_data(generator, NULL);
	params[0] = run;
	params[1] = json;
	/* Added to what is there: the pick-up counts its files to the list's. */
	return axis_db_conn_exec(l->conn, "INSERT INTO conversion_run_reason (run_id, reason, files, bytes)"
		" SELECT $1::bigint, x.w, x.n, x.b FROM jsonb_to_recordset($2::jsonb) AS x(w text, n bigint, b bigint)"
		" ON CONFLICT (run_id, reason) DO UPDATE SET files = conversion_run_reason.files + EXCLUDED.files,"
		" bytes = conversion_run_reason.bytes + EXCLUDED.bytes", 2, params, NULL, error);
}

/*
 * Adding to a list there is (convert-kept-files): the new entries are those
 * with position 0.  Those of a unit the list has join it, after its files;
 * the others make new units after the ones there are, ranked among
 * themselves in the run's order.  Nothing of an entry or a unit that was
 * there is changed but a unit's totals.  A unit a person took out of the
 * list stays out: its new files are taken out with it, and so are the new
 * files of a movie a file of which a person took out.  (A run whose list
 * grows, such as a standing run would, can take its new files the same way:
 * the places there are do not move.)
 */
static gboolean
add_units(
	List    *l,
	GError **error
){
	g_autofree gchar *run = int_text(l->run_id);
	const gchar *params[1];

	params[0] = run;
	/* The same joins as make_units(), over the same unknown rows. */
	if (!no_nested_loops(l, TRUE, error) ||
	    !axis_db_conn_exec(l->conn, "UPDATE conversion_run_unit u SET files = u.files + n.files,"
	        " bytes = u.bytes + n.bytes, mid = u.mid + n.mid"
	        " FROM (SELECT e.unit_key, count(*) AS files, sum(e.size) AS bytes, sum(e.mid) AS mid"
	        "  FROM conversion_run_entry e WHERE e.run_id = $1::bigint AND e.position = 0 GROUP BY e.unit_key) n"
	        " WHERE u.run_id = $1::bigint AND u.unit_key = n.unit_key", 1, params, NULL, error))
		return FALSE;
	if (!rank_units(l, TRUE, error))
		return FALSE;
	/* A movie a person took out (a file of it, or its unit) stays out: a
	 * unit made now for another file of the same movie is taken out with
	 * it.  (A series' unit is its title already.) */
	if (!axis_db_conn_exec(l->conn, "UPDATE conversion_run_unit u SET removed = true WHERE u.run_id = $1::bigint"
	        " AND NOT u.removed AND u.kind = 'movie' AND u.title_id IS NOT NULL"
	        " AND EXISTS (SELECT 1 FROM conversion_run_entry rx WHERE rx.run_id = $1::bigint AND rx.unit_kind = 'movie'"
	        "  AND rx.unit_title_id = u.title_id AND rx.state = 'removed' AND rx.position > 0)"
	        " AND NOT EXISTS (SELECT 1 FROM conversion_run_entry x WHERE x.run_id = $1::bigint AND x.unit_key = u.unit_key"
	        "  AND x.position > 0)", 1, params, NULL, error))
		return FALSE;
	return axis_db_conn_exec(l->conn, "UPDATE conversion_run_entry e SET unit_position = o.unit, position = o.n,"
		" state = CASE WHEN o.removed THEN 'removed' ELSE e.state END,"
		" reason_code = CASE WHEN o.removed THEN 'removed' ELSE e.reason_code END,"
		" reason_text = CASE WHEN o.removed THEN 'Its movie or series was taken out of the list.' ELSE e.reason_text END,"
		" settled_at = CASE WHEN o.removed THEN now() ELSE e.settled_at END"
		" FROM (SELECT e2.id, u.position AS unit, u.removed,"
		"  (SELECT coalesce(max(x.position), 0) FROM conversion_run_entry x WHERE x.run_id = $1::bigint)"
		"  + row_number() OVER (ORDER BY u.position, e2.season_number NULLS LAST, e2.episode_number NULLS LAST,"
		"   e2.rel_path, e2.id) AS n"
		"  FROM conversion_run_entry e2 JOIN conversion_run_unit u ON u.run_id = e2.run_id AND u.unit_key = e2.unit_key"
		"  WHERE e2.run_id = $1::bigint AND e2.position = 0) o WHERE e.run_id = $1::bigint AND e.id = o.id", 1, params,
		NULL, error) &&
		no_nested_loops(l, FALSE, error);
}

/* The reasons' counts, from the files left out as they are now. */
static gboolean
recount_reasons(
	List    *l,
	GError **error
){
	g_autofree gchar *run = int_text(l->run_id);
	const gchar *params[1];

	params[0] = run;
	return axis_db_conn_exec(l->conn, "DELETE FROM conversion_run_reason WHERE run_id = $1::bigint", 1, params, NULL,
	        error) &&
		axis_db_conn_exec(l->conn, "INSERT INTO conversion_run_reason (run_id, reason, files, bytes)"
		" SELECT x.run_id, x.reason, count(*), coalesce(sum(x.size), 0) FROM conversion_run_excluded x"
		" WHERE x.run_id = $1::bigint GROUP BY x.run_id, x.reason", 1, params, NULL, error);
}

/* The run is not listed: it says why.  A run that had a list, to which the
 * kept files were being added, is as it was before: its state, its list, and
 * the choice off (nothing of the adding was committed). */
static void
list_failed(
	AxisConversionRuns *self,
	gint64              run_id,
	const gchar        *text
){
	g_autoptr(GError) local = NULL;
	g_autofree gchar *id = int_text(run_id);
	const gchar *params[2];

	params[0] = id;
	params[1] = text;
	if (!axis_db_pool_exec(self->conversions->pool, "UPDATE conversion_run SET"
	        " state = CASE WHEN relist_state IS NULL THEN 'failed' ELSE relist_state END,"
	        " list_text = left(CASE WHEN relist_state IS NULL THEN $2 ELSE"
	        "  'The files Axis keeps were not added, and the run is as it was. ' || $2 END, 2000),"
	        " finished_at = CASE WHEN relist_state IS NULL THEN now() ELSE finished_at END,"
	        " convert_kept = CASE WHEN relist_state IS NULL THEN convert_kept ELSE false END,"
	        " convert_kept_by = CASE WHEN relist_state IS NULL THEN convert_kept_by END,"
	        " convert_kept_at = CASE WHEN relist_state IS NULL THEN convert_kept_at END,"
	        " relist_state = NULL, updated_at = now() WHERE id = $1::bigint AND state = 'listing'", 2, params, NULL, &local))
		g_message("conversion runs: run %" G_GINT64_FORMAT " could not be marked: %s", run_id, local->message);
}

gboolean
axis_conversion_runs_build_list(
	AxisConversionRuns  *self,
	gint64               run_id,
	AxisJobContext      *context,
	GError             **error
){
	g_autoptr(AxisDbResult) run = NULL;
	g_autoptr(AxisProfileRevision) revision = NULL;
	g_autoptr(AxisDbResult) updated = NULL;
	g_autofree gchar *id = int_text(run_id);
	g_autofree gchar *scope = NULL;
	g_autofree gchar *roots = NULL;
	g_autofree gchar *relist = NULL;
	g_autofree gchar *chosen_by = NULL;
	g_autofree gchar *outcome = NULL;
	AxisEstimateTarget built;
	const gchar *params[4];
	gint64 title_id = 0;
	gint64 revision_id = 0;
	gint64 cap_files = 0;
	gint64 cap_bytes = 0;
	gint64 cap_seconds = 0;
	gint64 started_us = 0;
	List l;
	gboolean ok = FALSE;

	memset(&l, 0, sizeof(l));
	l.self = self;
	l.context = context;
	l.run_id = run_id;
	params[0] = id;
	if (!axis_db_pool_exec(self->conversions->pool, "SELECT state, scope, root_ids::text, coalesce(title_id, 0),"
	        " revision_id, convert_kept, relist_state, coalesce(cap_files, 0), coalesce(cap_bytes, 0), convert_kept_by,"
	        " outcome, coalesce(cap_seconds, 0), coalesce((extract(epoch FROM started_at) * 1000000)::bigint, 0),"
	        " ordering, standing_roots::text FROM conversion_run WHERE id = $1::bigint", 1, params, &run, error))
		return FALSE;
	if (axis_db_result_get_n_rows(run) != 1 || g_strcmp0(axis_db_result_get_text(run, 0, 0), "listing") != 0)
		return TRUE;
	scope = g_strdup(axis_db_result_get_text(run, 0, 1));
	roots = axis_db_result_is_null(run, 0, 2) ? NULL : g_strdup(axis_db_result_get_text(run, 0, 2));
	title_id = int_at(run, 0, 3, 0);
	revision_id = int_at(run, 0, 4, 0);
	l.convert_kept = bool_at(run, 0, 5);
	relist = axis_db_result_is_null(run, 0, 6) ? NULL : g_strdup(axis_db_result_get_text(run, 0, 6));
	/* Kept files are added only to a run that has the choice (the row's
	 * constraint says so too). */
	l.adding = relist != NULL && l.convert_kept;
	cap_files = int_at(run, 0, 7, 0);
	cap_bytes = int_at(run, 0, 8, 0);
	chosen_by = axis_db_result_is_null(run, 0, 9) ? NULL : g_strdup(axis_db_result_get_text(run, 0, 9));
	outcome = axis_db_result_is_null(run, 0, 10) ? NULL : g_strdup(axis_db_result_get_text(run, 0, 10));
	cap_seconds = int_at(run, 0, 11, 0);
	started_us = int_at(run, 0, 12, 0);
	/* A value the row's check does not know is the default order. */
	if (!axis_conversion_run_order_from_string(axis_db_result_get_text(run, 0, 13), &l.order))
		l.order = AXIS_CONVERSION_RUN_BY_SAVING;
	/* A standing run lists the library folders it covers only. */
	l.standing_roots = axis_db_result_is_null(run, 0, 14) ? NULL : g_strdup(axis_db_result_get_text(run, 0, 14));

	/* The revision's target, configured as every estimate's is, and the
	 * model with its calibration. */
	l.conn = axis_db_pool_acquire(self->conversions->pool, error);
	if (l.conn == NULL)
		return FALSE;
	if (!axis_profile_store_revision_by_id(l.conn, revision_id, &revision, error))
		goto out;
	if (revision == NULL || !revision->usable || !axis_profile_revision_target(revision, &built)) {
		axis_db_pool_release(self->conversions->pool, l.conn);
		l.conn = NULL;
		list_failed(self, run_id, "The run's profile revision cannot be used to decide files (its definition is not "
			"usable).");
		return TRUE;
	}
	axis_estimator_configure(self->conversions->estimator, &built, &l.target);
	axis_db_pool_release(self->conversions->pool, l.conn);
	l.conn = NULL;
	l.model = axis_estimator_get_model(self->conversions->estimator, error);
	if (l.model == NULL)
		return FALSE;
	l.reasons = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	/* The reference of a correction: the same model with no sample, its
	 * priors. */
	l.prior = axis_estimate_model_new();
	axis_estimate_model_finish(l.prior);

	l.conn = axis_db_pool_acquire(self->conversions->pool, error);
	if (l.conn == NULL)
		goto out;
	if (!axis_db_conn_exec(l.conn, "BEGIN ISOLATION LEVEL REPEATABLE READ", 0, NULL, NULL, error))
		goto out;
	if (!axis_db_conn_exec(l.conn, "SET LOCAL statement_timeout = '" AXIS_ESTIMATE_STATEMENT_TIMEOUT "'", 0, NULL, NULL,
	        error))
		goto rollback;
	/* The results of the revision by kind, as this transaction sees them. */
	{
		g_autoptr(AxisDbResult) results = NULL;
		g_autofree gchar *revision_text = int_text(revision_id);
		const gchar *more[1];

		more[0] = revision_text;
		if (!axis_db_conn_exec(l.conn, AXIS_CONVERSION_RUN_RESULTS_SQL, 1, more, &results, error))
			goto rollback;
		l.results = axis_conversion_run_results_table(results);
	}
	if (l.adding) {
		g_autoptr(AxisDbResult) before = NULL;
		g_autoptr(AxisDbResult) added = NULL;
		g_autofree gchar *last = NULL;
		g_autofree gchar *cap = NULL;
		g_autofree gchar *pause = NULL;
		g_autofree gchar *finish = NULL;
		const gchar *who = chosen_by != NULL ? chosen_by : "An administrator";
		const gchar *target;
		const gchar *more[5];
		gboolean replacing = g_strcmp0(outcome, "replace") == 0;
		gboolean budget_used = cap_seconds > 0 && started_us > 0 &&
			axis_conversion_run_now(self) - started_us >= cap_seconds * G_USEC_PER_SEC;
		gint cap_unit = -1;
		gint64 within = 0;
		gint64 beyond = 0;
		gint64 taken_out = 0;

		/* The list there is stays: only the files it left out as kept are
		 * decided, listed after what is there, or left out for their other
		 * reason; then no file is left out as kept.  The entries added are
		 * those after the last one there is. */
		if (!axis_db_conn_exec(l.conn, "SELECT coalesce(max(id), 0) FROM conversion_run_entry WHERE run_id = $1::bigint",
		        1, params, &before, error))
			goto rollback;
		last = int_text(int_at(before, 0, 0, 0));
		if (!read_scope(&l, scope, roots, title_id, revision_id, error))
			goto rollback;
		if (context != NULL)
			axis_job_context_set_progress(context, 0.9, "adding to the list");
		/* Added to a run that replaces originals: each file's original is
		 * replaced on the confirmation given for it (with the choice, in one
		 * step, by the same person), not on the one the run had. */
		if (replacing && !axis_db_conn_exec(l.conn, "UPDATE conversion_run_entry e SET confirmed_by = r.convert_kept_by,"
		        " confirmed_at = r.convert_kept_at FROM conversion_run r WHERE e.run_id = $1::bigint AND e.position = 0"
		        " AND r.id = e.run_id", 1, params, NULL, error))
			goto rollback;
		if (!axis_db_conn_exec(l.conn, "DELETE FROM conversion_run_excluded WHERE run_id = $1::bigint AND reason = 'kept'",
		        1, params, NULL, error) ||
		    !add_units(&l, error) || !recount_reasons(&l, error) ||
		    !axis_conversion_run_cap_unit(l.conn, run_id, cap_files, cap_bytes, &cap_unit, error))
			goto rollback;
		cap = cap_unit >= 0 ? int_text(cap_unit) : NULL;
		/* What the run can convert of them: those that wait within its caps
		 * (not those of a movie or series taken out, not those beyond). */
		more[0] = id;
		more[1] = last;
		more[2] = cap;
		if (!axis_db_conn_exec(l.conn, "SELECT count(*) FILTER (WHERE e.state = 'waiting' AND ($3::integer IS NULL"
		        "  OR e.unit_position <= $3::integer)),"
		        " count(*) FILTER (WHERE e.state = 'waiting' AND $3::integer IS NOT NULL AND e.unit_position > $3::integer),"
		        " count(*) FILTER (WHERE e.state = 'removed')"
		        " FROM conversion_run_entry e WHERE e.run_id = $1::bigint AND e.id > $2::bigint", 3, more, &added, error))
			goto rollback;
		within = int_at(added, 0, 0, 0);
		beyond = int_at(added, 0, 1, 0);
		taken_out = int_at(added, 0, 2, 0);
		/* A finished run with files it can convert now waits for a person;
		 * one that can convert none of them stays finished, and says why.  No
		 * run starts by itself: a ready run waits to be started, a paused
		 * one to be resumed. */
		target = g_strcmp0(relist, "finished") == 0 && within > 0 && !budget_used ? "paused" : relist;
		if (g_strcmp0(target, "paused") == 0 && g_strcmp0(relist, "finished") == 0)
			pause = g_strdup_printf("%s added %" G_GINT64_FORMAT " file%s Axis keeps to the list of this run, which had "
				"finished%s. Resume the run to convert %s%s.", who, within, within == 1 ? "" : "s", replacing ?
				", and confirmed that their originals are replaced" : "", within == 1 ? "it" : "them",
				replacing ? "" : " as trials");
		else if (g_strcmp0(relist, "finished") == 0 && l.listed > 0)
			finish = g_strdup_printf("%s added %" G_GINT64_FORMAT " file%s Axis keeps to the list after the run "
				"finished; it cannot convert any of them, %s. Make a new run with \"Also convert files Axis keeps\" to "
				"convert them.", who, l.listed, l.listed == 1 ? "" : "s", budget_used ? "as its time budget is used up" :
				beyond > 0 && taken_out > 0 ? "as they are beyond its caps or in a movie or series taken out of its list" :
				beyond > 0 ? "as they are beyond its caps" : "as they are in a movie or series taken out of its list");
		more[1] = target;
		more[2] = cap;
		more[3] = pause;
		more[4] = finish;
		if (!axis_db_conn_exec(l.conn, "UPDATE conversion_run SET state = $2, relist_state = NULL, cap_unit = $3::integer,"
		        " list_text = NULL, listed_at = now(),"
		        " pause_code = CASE WHEN $4::text IS NOT NULL THEN 'person' ELSE pause_code END,"
		        " pause_text = coalesce($4::text, pause_text),"
		        " paused_at = CASE WHEN $4::text IS NOT NULL THEN now() ELSE paused_at END,"
		        " paused_by = CASE WHEN $4::text IS NOT NULL THEN convert_kept_by ELSE paused_by END,"
		        " finished_at = CASE WHEN $2 = 'finished' THEN finished_at END,"
		        " finish_text = CASE WHEN $2 = 'finished' THEN CASE WHEN $5::text IS NULL THEN finish_text"
		        "  ELSE left(coalesce(finish_text || ' ', '') || $5::text, 2000) END END,"
		        " failed_in_row = CASE WHEN $4::text IS NOT NULL THEN 0 ELSE failed_in_row END,"
		        " refused_in_row = CASE WHEN $4::text IS NOT NULL THEN 0 ELSE refused_in_row END,"
		        " updated_at = now() WHERE id = $1::bigint AND state = 'listing' RETURNING id", 5, more, &updated, error))
			goto rollback;
		if (axis_db_result_get_n_rows(updated) != 1)
			goto rollback_quietly;
		if (!axis_db_conn_commit(l.conn, error))
			goto rollback;
		analyse_run_tables(&l);
		g_message("conversion runs: run %" G_GINT64_FORMAT ": %" G_GINT64_FORMAT " of the %" G_GINT64_FORMAT " files "
			"left out as kept were added to its list (chosen by %s); the run is %s", run_id, l.listed, l.scope_files,
			chosen_by != NULL ? chosen_by : "?", target);
		ok = TRUE;
		goto out;
	}
	/* Built once: a list job run again after an interruption starts over. */
	if (!axis_db_conn_exec(l.conn, "DELETE FROM conversion_run_entry WHERE run_id = $1::bigint", 1, params, NULL,
	        error) ||
	    !axis_db_conn_exec(l.conn, "DELETE FROM conversion_run_excluded WHERE run_id = $1::bigint", 1, params, NULL,
	        error) ||
	    !axis_db_conn_exec(l.conn, "DELETE FROM conversion_run_reason WHERE run_id = $1::bigint", 1, params, NULL,
	        error) ||
	    !axis_db_conn_exec(l.conn, "DELETE FROM conversion_run_unit WHERE run_id = $1::bigint", 1, params, NULL, error))
		goto rollback;
	if (!read_scope(&l, scope, roots, title_id, revision_id, error))
		goto rollback;
	if (context != NULL)
		axis_job_context_set_progress(context, 0.9, "ranking the list");
	if (!make_units(&l, error) || !write_reasons(&l, error))
		goto rollback;
	{
		g_autofree gchar *files = int_text(l.scope_files);

		params[1] = files;
		/* A standing run's mark: every file older than the margin was in
		 * this transaction's view, so the files after it that the list does
		 * not hold are the pick-up's. */
		if (!axis_db_conn_exec(l.conn, "UPDATE conversion_run SET state = 'ready', listed_at = now(),"
		        " scope_files = $2::bigint, list_text = NULL, updated_at = now(),"
		        " standing_after = CASE WHEN standing THEN (SELECT coalesce(max(f.id), 0) FROM library_file f"
		        "  WHERE f.created_at < now() - " G_STRINGIFY(AXIS_CONVERSION_RUN_STANDING_MARGIN_S) " * interval '1 second')"
		        "  END WHERE id = $1::bigint AND state = 'listing' RETURNING id", 2, params, &updated, error))
			goto rollback;
	}
	/* Cancelled while it was listed: nothing of it is kept. */
	if (axis_db_result_get_n_rows(updated) != 1)
		goto rollback_quietly;
	if (!axis_db_conn_commit(l.conn, error))
		goto rollback;
	analyse_run_tables(&l);
	g_message("conversion runs: run %" G_GINT64_FORMAT " listed: %" G_GINT64_FORMAT " of %" G_GINT64_FORMAT
		" files, %" G_GINT64_FORMAT " of their estimates corrected from results, in the order \"%s\"", run_id, l.listed,
		l.scope_files, l.corrected, axis_conversion_run_order_to_string(l.order));
	ok = TRUE;
	goto out;

rollback_quietly:
	axis_db_conn_rollback(l.conn, NULL);
	ok = TRUE;
	goto out;
rollback:
	axis_db_conn_rollback(l.conn, NULL);
	if (error != NULL && *error != NULL && !g_error_matches(*error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_CANCELLED)) {
		g_autofree gchar *text = g_strdup_printf("The list could not be made: %s", (*error)->message);

		axis_db_pool_release(self->conversions->pool, l.conn);
		l.conn = NULL;
		list_failed(self, run_id, text);
	}
out:
	if (l.conn != NULL)
		axis_db_pool_release(self->conversions->pool, l.conn);
	if (l.model != NULL)
		axis_estimator_model_unref(l.model);
	if (l.prior != NULL)
		axis_estimate_model_free(l.prior);
	if (l.results != NULL)
		g_hash_table_unref(l.results);
	if (l.reasons != NULL)
		g_hash_table_unref(l.reasons);
	g_clear_object(&l.entries);
	g_clear_object(&l.excluded);
	g_free(l.standing_roots);
	return ok;
}

/* ── The pick-up of the standing runs ───────────────────────────── */

/* A standing run that waits for new files ends or pauses by itself: @state
 * is 'finished' (with @text as how it ended) or 'paused' (code 'revision',
 * @text as why). */
static gboolean
standing_ends(
	AxisConversionRuns  *self,
	gint64               run_id,
	const gchar         *state,
	const gchar         *text,
	GError             **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = int_text(run_id);
	const gchar *params[3];

	params[0] = id;
	params[1] = state;
	params[2] = text;
	if (!axis_db_pool_exec(self->conversions->pool, "UPDATE conversion_run SET state = $2,"
	        " finished_at = CASE WHEN $2 = 'finished' THEN now() ELSE finished_at END,"
	        " finish_text = CASE WHEN $2 = 'finished' THEN left($3, 2000) ELSE finish_text END,"
	        " pause_code = CASE WHEN $2 = 'paused' THEN 'revision' ELSE pause_code END,"
	        " pause_text = CASE WHEN $2 = 'paused' THEN left($3, 2000) ELSE pause_text END,"
	        " paused_at = CASE WHEN $2 = 'paused' THEN now() ELSE paused_at END,"
	        " paused_by = CASE WHEN $2 = 'paused' THEN NULL ELSE paused_by END, looked_at = now(), updated_at = now()"
	        " WHERE id = $1::bigint AND state = 'idle' AND standing RETURNING id", 3, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 1)
		g_message("conversion runs: standing run %" G_GINT64_FORMAT " %s: %s", run_id,
			g_strcmp0(state, "paused") == 0 ? "paused itself" : "finished", text);
	return TRUE;
}

/* The files that arrived in one standing run's scope since its mark, and the
 * files it left out as pinned whose links have dropped: in one transaction,
 * the run's row locked (a person's action on the run waits for it).  A look
 * that adds more files at once than convert.run_pickup_limit holds the run
 * for a person (paused, code 'added'): they are listed, and none is
 * converted until an administrator confirms them or takes them out. */
static gboolean
pick_up_run(
	AxisConversionRuns             *self,
	gint64                          run_id,
	AxisConversionRunPickupReport  *report,
	GError                        **error
){
	g_autoptr(AxisDbResult) run = NULL;
	g_autoptr(AxisProfileRevision) revision = NULL;
	g_autoptr(AxisDbResult) updated = NULL;
	g_autofree gchar *id = int_text(run_id);
	g_autofree gchar *scope = NULL;
	g_autofree gchar *roots = NULL;
	g_autofree gchar *cap = NULL;
	g_autofree gchar *first_wait = NULL;
	g_autofree gchar *added = NULL;
	g_autofree gchar *quiet = NULL;
	g_autofree gchar *held = NULL;
	g_autofree gchar *until = NULL;
	g_autofree gchar *decided = NULL;
	g_autofree gchar *hold_from = NULL;
	g_autofree gchar *hold_text = NULL;
	AxisEstimateTarget built;
	const gchar *params[11];
	gint64 title_id = 0;
	gint64 cap_files = 0;
	gint64 cap_bytes = 0;
	gint64 last_position = 0;
	gint64 limit;
	gint64 waiting_added = 0;
	gint cap_unit = -1;
	List l;
	gboolean ok = FALSE;

	memset(&l, 0, sizeof(l));
	l.self = self;
	l.run_id = run_id;
	l.picking = TRUE;
	l.first_wait = G_MAXINT64;
	l.relooked = g_array_new(FALSE, FALSE, sizeof(gint64));
	l.quiet_s = MAX(axis_conversion_setting_integer(self->conversions, AXIS_CONVERSION_SETTING_RUN_QUIET,
		AXIS_CONVERSION_RUN_QUIET_DEFAULT_S), 0);
	limit = MAX(axis_conversion_setting_integer(self->conversions, AXIS_CONVERSION_SETTING_RUN_PICKUP_LIMIT,
		AXIS_CONVERSION_RUN_PICKUP_LIMIT_DEFAULT), 0);
	l.model = axis_estimator_get_model(self->conversions->estimator, error);
	if (l.model == NULL)
		goto out;
	l.reasons = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	l.prior = axis_estimate_model_new();
	axis_estimate_model_finish(l.prior);
	l.conn = axis_db_pool_acquire(self->conversions->pool, error);
	if (l.conn == NULL)
		goto out;
	if (!axis_db_conn_begin(l.conn, error))
		goto out;
	if (!axis_db_conn_exec(l.conn, "SET LOCAL statement_timeout = '" AXIS_ESTIMATE_STATEMENT_TIMEOUT "'", 0, NULL, NULL,
	        error))
		goto rollback;
	params[0] = id;
	/* A paused run takes no file: it looks again once it is resumed (a run
	 * held for a person is paused too). */
	if (!axis_db_conn_exec(l.conn, "SELECT r.scope, r.root_ids::text, coalesce(r.title_id, 0), r.revision_id,"
	        " r.ordering, coalesce(r.standing_after, 0), coalesce(r.cap_files, 0), coalesce(r.cap_bytes, 0),"
	        " r.standing_roots::text,"
	        " (SELECT coalesce(max(e.position), 0) FROM conversion_run_entry e WHERE e.run_id = r.id)"
	        " FROM conversion_run r WHERE r.id = $1::bigint AND r.standing AND r.state IN ('running', 'idle')"
	        " FOR NO KEY UPDATE OF r", 1, params, &run, error))
		goto rollback;
	/* Switched off, paused, cancelled or finished meanwhile. */
	if (axis_db_result_get_n_rows(run) != 1) {
		axis_db_conn_rollback(l.conn, NULL);
		ok = TRUE;
		goto out;
	}
	scope = g_strdup(axis_db_result_get_text(run, 0, 0));
	roots = axis_db_result_is_null(run, 0, 1) ? NULL : g_strdup(axis_db_result_get_text(run, 0, 1));
	title_id = int_at(run, 0, 2, 0);
	l.revision_id = int_at(run, 0, 3, 0);
	if (!axis_conversion_run_order_from_string(axis_db_result_get_text(run, 0, 4), &l.order))
		l.order = AXIS_CONVERSION_RUN_BY_SAVING;
	l.after = int_at(run, 0, 5, 0);
	cap_files = int_at(run, 0, 6, 0);
	cap_bytes = int_at(run, 0, 7, 0);
	l.standing_roots = axis_db_result_is_null(run, 0, 8) ? NULL : g_strdup(axis_db_result_get_text(run, 0, 8));
	last_position = int_at(run, 0, 9, 0);
	if (!axis_profile_store_revision_by_id(l.conn, l.revision_id, &revision, error))
		goto rollback;
	if (revision == NULL || !revision->usable || !axis_profile_revision_target(revision, &built)) {
		axis_db_conn_rollback(l.conn, NULL);
		ok = TRUE;
		goto out;
	}
	axis_estimator_configure(self->conversions->estimator, &built, &l.target);

	if (!read_scope(&l, scope, roots, title_id, l.revision_id, error))
		goto rollback;
	/* The files it left out as pinned whose links have dropped since. */
	l.relooking = TRUE;
	if (!read_scope(&l, scope, roots, title_id, l.revision_id, error))
		goto rollback;
	l.relooking = FALSE;
	if (l.listed > 0 && (!add_units(&l, error) ||
	    !axis_conversion_run_cap_unit(l.conn, run_id, cap_files, cap_bytes, &cap_unit, error)))
		goto rollback;
	/* The reasons' counts: added to, or (a file left out before decided
	 * again) counted again from the files left out as they are now. */
	if (l.relook_decided > 0 ? !recount_reasons(&l, error) :
	    g_hash_table_size(l.reasons) > 0 && !write_reasons(&l, error))
		goto rollback;
	/* More files at once than a person would have read: held. */
	if (l.listed > 0 && limit > 0) {
		g_autoptr(AxisDbResult) counted = NULL;
		g_autofree gchar *after = int_text(last_position);
		const gchar *more[2];

		more[0] = id;
		more[1] = after;
		if (!axis_db_conn_exec(l.conn, "SELECT count(*) FROM conversion_run_entry WHERE run_id = $1::bigint"
		        " AND position > $2::integer AND state = 'waiting'", 2, more, &counted, error))
			goto rollback;
		waiting_added = int_at(counted, 0, 0, 0);
		if (waiting_added > limit) {
			hold_from = int_text(last_position + 1);
			hold_text = g_strdup_printf("%" G_GINT64_FORMAT " new files were found at once; read the list before they "
				"are converted. The run converts none of its files until an administrator confirms them on its page, "
				"or takes out the ones not to convert (Settings, \"Hold new files for a person when more arrive at "
				"once than\", is %" G_GINT64_FORMAT ").", waiting_added, limit);
		}
	}
	/* Its mark: below the first file that waits, and never past a file
	 * younger than the margin. */
	cap = cap_unit >= 0 ? int_text(cap_unit) : NULL;
	first_wait = l.first_wait < G_MAXINT64 ? int_text(l.first_wait - 1) : NULL;
	added = int_text(l.listed);
	quiet = int_text(l.quiet);
	held = int_text(l.held);
	until = l.quiet_until > 0 ? int_text(l.quiet_until) : NULL;
	decided = int_text(l.scope_files - l.relook_decided);
	params[1] = first_wait;
	params[2] = added;
	params[3] = quiet;
	params[4] = held;
	params[5] = until;
	params[6] = cap;
	params[7] = decided;
	params[8] = l.listed > 0 ? "true" : "false";
	params[9] = hold_from;
	params[10] = hold_text;
	if (!axis_db_conn_exec(l.conn, "UPDATE conversion_run SET standing_after = greatest(coalesce(standing_after, 0),"
	        "  least(coalesce($2::bigint, 9223372036854775807), (SELECT coalesce(max(f.id), 0) FROM library_file f"
	        "   WHERE f.created_at < now() - " G_STRINGIFY(AXIS_CONVERSION_RUN_STANDING_MARGIN_S) " * interval '1 second'))),"
	        " looked_at = now(), looked_added = $3::integer, looked_quiet = $4::integer, looked_held = $5::integer,"
	        " quiet_until = to_timestamp($6::bigint),"
	        " cap_unit = CASE WHEN $9::boolean THEN $7::integer ELSE cap_unit END,"
	        " scope_files = scope_files + $8::bigint,"
	        " state = CASE WHEN $10::integer IS NOT NULL THEN 'paused' ELSE state END,"
	        " pause_code = CASE WHEN $10::integer IS NOT NULL THEN 'added' ELSE pause_code END,"
	        " pause_text = CASE WHEN $10::integer IS NOT NULL THEN left($11, 2000) ELSE pause_text END,"
	        " paused_at = CASE WHEN $10::integer IS NOT NULL THEN now() ELSE paused_at END,"
	        " paused_by = CASE WHEN $10::integer IS NOT NULL THEN NULL ELSE paused_by END,"
	        " wait_code = CASE WHEN $10::integer IS NOT NULL THEN NULL ELSE wait_code END,"
	        " wait_text = CASE WHEN $10::integer IS NOT NULL THEN NULL ELSE wait_text END,"
	        " held_from = coalesce($10::integer, held_from), updated_at = now()"
	        " WHERE id = $1::bigint RETURNING id", 11, params, &updated, error))
		goto rollback;
	if (!axis_db_conn_commit(l.conn, error))
		goto rollback;
	if (report != NULL) {
		report->looked += (guint)(l.scope_files + l.quiet + l.held);
		report->added += (guint)l.listed;
		report->left_out += (guint)(l.scope_files - l.listed);
		report->quiet += (guint)l.quiet;
		report->held += (guint)l.held;
		if (hold_from != NULL)
			report->held_runs++;
	}
	if (l.scope_files > 0)
		g_message("conversion runs: standing run %" G_GINT64_FORMAT " took %" G_GINT64_FORMAT " new file%s into its list "
			"and left %" G_GINT64_FORMAT " out; %" G_GINT64_FORMAT " wait%s for their quiet period, %" G_GINT64_FORMAT
			" for something else", run_id, l.listed, l.listed == 1 ? "" : "s", l.scope_files - l.listed, l.quiet,
			l.quiet == 1 ? "s" : "", l.held);
	if (hold_from != NULL)
		g_message("conversion runs: standing run %" G_GINT64_FORMAT " is held for a person: %s", run_id, hold_text);
	ok = TRUE;
	goto out;

rollback:
	axis_db_conn_rollback(l.conn, NULL);
out:
	if (l.conn != NULL)
		axis_db_pool_release(self->conversions->pool, l.conn);
	if (l.model != NULL)
		axis_estimator_model_unref(l.model);
	if (l.prior != NULL)
		axis_estimate_model_free(l.prior);
	if (l.results != NULL)
		g_hash_table_unref(l.results);
	if (l.reasons != NULL)
		g_hash_table_unref(l.reasons);
	g_clear_object(&l.entries);
	g_clear_object(&l.excluded);
	g_free(l.standing_roots);
	g_array_unref(l.relooked);
	/* Files added: the step asks for them (and makes an idle run running
	 * when it can convert them now and no other run is) now rather than at
	 * its next minute. */
	if (ok && l.listed > 0 && hold_from == NULL) {
		g_autoptr(GError) local = NULL;

		if (!axis_conversion_runs_request_step(self, &local))
			g_message("conversion runs: the step could not be queued: %s", local->message);
	}
	return ok;
}

gboolean
axis_conversion_runs_pick_up(
	AxisConversionRuns             *self,
	AxisConversionRunPickupReport  *report,
	GError                        **error
){
	g_autoptr(AxisDbResult) runs = NULL;
	const gchar *params[1];
	guint i;

	if (report != NULL)
		memset(report, 0, sizeof(*report));
	params[0] = lifted_reasons(
		axis_conversion_setting_boolean(self->conversions, AXIS_CONVERSION_SETTING_NO_CHECKS, FALSE),
		axis_conversion_setting_boolean(self->conversions, AXIS_CONVERSION_SETTING_UNSURE, FALSE));
	/*
	 * One statement for every standing run that is not over: whether a
	 * present video file is past its mark, or a file it left out as pinned
	 * has lost its other links, or one it left out for a reason that a
	 * setting now lifts (lifted_reasons()); whether its revision can still
	 * replace; whether its time budget is used up, or its caps are reached with no
	 * file waiting within them.  A run with no such file has looked, and its
	 * mark moves past the files older than the margin (none of them is a
	 * present video file past the mark): that is all an idle standing run
	 * costs.
	 */
	if (!axis_db_pool_exec(self->conversions->pool, "WITH s AS (SELECT r.id, r.state,"
	        "  EXISTS (SELECT 1 FROM library_file f WHERE f.id > coalesce(r.standing_after, 0) AND f.kind = 'video'"
	        "   AND f.state = 'present')"
	        "  OR EXISTS (SELECT 1 FROM conversion_run_excluded x JOIN library_file f ON f.id = x.file_id"
	        "   WHERE x.run_id = r.id AND x.reason = 'pinned' AND x.added_at IS NOT NULL AND NOT f.pinned"
	        "   AND f.nlink = 1 AND f.state = 'present')"
	        "  OR EXISTS (SELECT 1 FROM conversion_run_excluded x JOIN library_file f ON f.id = x.file_id"
	        "   WHERE x.run_id = r.id AND x.reason = ANY ($1::text[]) AND x.added_at IS NOT NULL"
	        "   AND f.size > 0 AND f.kind = 'video' AND f.state = 'present') AS news,"
	        "  EXISTS (SELECT 1 FROM conversion_profile_proof pf WHERE pf.revision_id = r.revision_id)"
	        "   AND p.current_revision_id = r.revision_id AND NOT p.archived AS may,"
	        "  r.cap_seconds IS NOT NULL AND r.started_at IS NOT NULL"
	        "   AND r.started_at + r.cap_seconds * interval '1 second' <= now() AS spent,"
	        "  r.cap_unit IS NOT NULL AND NOT EXISTS (SELECT 1 FROM conversion_run_entry e WHERE e.run_id = r.id"
	        "   AND e.state IN ('waiting', 'asked') AND e.unit_position <= r.cap_unit) AS capped,"
	        "  coalesce(r.cap_seconds, 0) AS budget"
	        "  FROM conversion_run r JOIN conversion_profile_revision pr ON pr.id = r.revision_id"
	        "  JOIN conversion_profile p ON p.id = pr.profile_id"
	        "  WHERE r.standing AND r.state IN ('running', 'idle', 'paused')),"
	        " looked AS (UPDATE conversion_run c SET looked_at = now(), looked_added = 0, looked_quiet = 0, looked_held = 0,"
	        "  quiet_until = NULL, standing_after = greatest(coalesce(c.standing_after, 0), (SELECT coalesce(max(f.id), 0)"
	        "   FROM library_file f WHERE f.created_at < now() - " G_STRINGIFY(AXIS_CONVERSION_RUN_STANDING_MARGIN_S)
	        "   * interval '1 second'))"
	        "  FROM s WHERE c.id = s.id AND NOT s.news AND s.may AND s.state <> 'paused' RETURNING c.id)"
	        " SELECT s.id, s.state, s.news, s.may, s.spent, s.capped, s.budget, (SELECT count(*) FROM looked)"
	        " FROM s ORDER BY s.id", 1, params, &runs, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(runs); i++) {
		gint64 run = int_at(runs, i, 0, 0);
		const gchar *state = axis_db_result_get_text(runs, i, 1);
		gboolean idle = g_strcmp0(state, "idle") == 0;

		if (report != NULL)
			report->runs++;
		/* A paused run takes no file until it is resumed. */
		if (g_strcmp0(state, "paused") == 0)
			continue;
		/* Its revision cannot replace any more: an idle run pauses, and
		 * says why (a running one is paused by the step); nothing is
		 * added. */
		if (!bool_at(runs, i, 3)) {
			if (idle && !standing_ends(self, run, "paused", "The run's profile version cannot replace files any more: it "
			        "is not proven, or no longer its profile's current version (a new version was made, or the profile "
			        "was archived). A standing run replaces originals with a proven, current version only. Cancel this "
			        "run (or switch its standing off), then make a new standing run with the current version.", error))
				return FALSE;
			continue;
		}
		if (idle && bool_at(runs, i, 4)) {
			gint64 budget = int_at(runs, i, 6, 0);
			g_autofree gchar *text = g_strdup_printf("Its time budget of %" G_GINT64_FORMAT " hour%s is used up.",
				MAX(budget / 3600, 1), budget / 3600 == 1 ? "" : "s");

			if (!standing_ends(self, run, "finished", text, error))
				return FALSE;
			continue;
		}
		/* Its caps reached, and nothing within them waits or is in
		 * flight: a file added later would be beyond them. */
		if (idle && bool_at(runs, i, 5)) {
			if (!standing_ends(self, run, "finished", "Every file within its caps is done or was skipped. A standing run "
			        "ends when its caps are reached: a file added later would be beyond them.", error))
				return FALSE;
			continue;
		}
		if (bool_at(runs, i, 2) && !pick_up_run(self, run, report, error))
			return FALSE;
	}
	return TRUE;
}

gboolean
axis_conversion_runs_run_pickup_job(
	AxisConversionRuns  *self,
	AxisJobContext      *context,
	GError             **error
){
	AxisConversionRunPickupReport report;

	(void)context;
	if (!axis_conversion_runs_pick_up(self, &report, error))
		return FALSE;
	if (report.added > 0 || report.left_out > 0)
		g_message("conversion runs: the standing runs took %u new file%s and left %u out; %u wait for their quiet "
			"period, %u for something else", report.added, report.added == 1 ? "" : "s", report.left_out, report.quiet,
			report.held);
	return TRUE;
}

void
axis_conversion_runs_nudge(AxisConversions *conversions)
{
	g_autoptr(GError) local = NULL;
	AxisJobSpec spec;
	AxisDbConn *conn;

	g_return_if_fail(conversions != NULL);

	memset(&spec, 0, sizeof(spec));
	spec.kind = AXIS_CONVERSION_RUN_PICKUP_KIND;
	spec.queue = AXIS_JOB_MAINTENANCE_QUEUE;
	spec.dedupe_key = "schedule:" AXIS_CONVERSION_RUN_PICKUP_SCHEDULE;
	spec.max_attempts = 1;
	conn = axis_db_pool_acquire(conversions->pool, &local);
	if (conn != NULL) {
		axis_job_enqueue(conn, &spec, NULL, NULL, &local);
		axis_db_pool_release(conversions->pool, conn);
	}
	if (local != NULL)
		g_message("conversion runs: the standing runs could not be told of a new import (they look by themselves "
			"within %d minutes): %s", AXIS_CONVERSION_RUN_PICKUP_INTERVAL_S / 60, local->message);
}
