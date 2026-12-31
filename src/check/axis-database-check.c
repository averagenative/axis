/*
 * axis-database-check.c - axisd --check-database: the reading of the
 * records, the looks at the disks, and the report
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * axis-database-check.h says what is found and what is promised.  The order
 * of the work: the schema version (a database at another one is not
 * judged), the findings the database alone tells (jobs, folders, unlinks),
 * then each volume: its look on a helper thread (the marker, the recycle
 * folder, the library folders), the records of what it found, read after
 * the look, and a second look at whatever the records do not account for,
 * which a daemon may have just made or removed.
 */

#include "check/axis-database-check-private.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "api/axis-worker-proto.h"
#include "core/axis-size.h"
#include "db/axis-db-conn.h"
#include "db/axis-db-error.h"
#include "db/axis-db-migrate.h"
#include "db/axis-db-result.h"
#include "identify/axis-identify.h"
#include "import/axis-import.h"
#include "library/axis-library.h"
#include "library/axis-library-name.h"
#include "modules/movies/axis-movies.h"
#include "modules/music/axis-music.h"
#include "modules/tv/axis-tv.h"
#include "probe/axis-probe.h"
#include "storage/axis-storage-probe.h"
#include "storage/axis-volume-write.h"
#include "transcode/axis-conversion.h"
#include "transcode/axis-conversion-run.h"
#include "youtube/axis-youtube.h"

/* The schema version is asked within this. */
#define VERSION_TIMEOUT_MS 10000

static const gchar *const kind_names[AXIS_DATABASE_CHECK_N_KINDS] = {
	"job-without-holder",
	"job-for-nothing",
	"recycle-file-unrecorded",
	"partial-file-unrecorded",
	"recycle-row-without-file",
	"folder-without-parent",
	"unlink-without-title",
	"volume-without-marker",
	"volume-marker-not-its-own",
	"step-unfinished"
};

/* The groups of the report, each with its first kind. */
static const struct
{
	AxisDatabaseCheckKind  first;
	const gchar           *heading;
} groups[] = {
	{ AXIS_DATABASE_CHECK_JOB_WITHOUT_HOLDER, "Orphaned jobs" },
	{ AXIS_DATABASE_CHECK_RECYCLE_FILE_UNRECORDED, "Files that no row records" },
	{ AXIS_DATABASE_CHECK_RECYCLE_ROW_WITHOUT_FILE, "Rows that point at nothing" },
	{ AXIS_DATABASE_CHECK_VOLUME_WITHOUT_MARKER, "Volumes without a marker" },
	{ AXIS_DATABASE_CHECK_STEP_UNFINISHED, "Steps left unfinished" }
};

/*
 * The jobs that name a record in their payload: the kind, the member, and
 * the table and column the record is in (an integer id, or a text one).
 * When a kind's payload changes, this must change with it.  A member that
 * is there and names no row is a job for nothing: its handler refuses it.
 */
static const struct
{
	const gchar *kind;
	const gchar *member;
	const gchar *table;
	const gchar *column;
	gboolean     text;
	const gchar *what;
} job_references[] = {
	{ AXIS_IMPORT_KIND, "import", "import", "id", FALSE, "import" },
	{ AXIS_PROBE_FILE_KIND, "file_id", "library_file", "id", FALSE, "file of the library index" },
	{ AXIS_LIBRARY_SCAN_KIND, "volume_id", "volume", "id", FALSE, "volume" },
	{ AXIS_LIBRARY_SCAN_KIND, "root_id", "library_root", "id", FALSE, "library folder" },
	{ AXIS_IDENTIFY_KIND, "root", "library_root", "id", FALSE, "library folder" },
	{ AXIS_WORKER_KIND_CONVERT, "conversion", "conversion", "id", FALSE, "conversion" },
	{ AXIS_WORKER_KIND_DISC, "disc_title", "import_disc_title", "id", FALSE, "DVD title of an import" },
	{ AXIS_IMPORT_DISC_KIND, "disc_title", "import_disc_title", "id", FALSE, "DVD title of an import" },
	{ AXIS_IMPORT_DISC_CHECK_KIND, "disc_title", "import_disc_title", "id", FALSE, "DVD title of an import" },
	{ AXIS_CONVERSION_FINISH_KIND, "conversion", "conversion", "id", FALSE, "conversion" },
	{ AXIS_CONVERSION_RUN_LIST_KIND, "run", "conversion_run", "id", FALSE, "conversion run" },
	{ AXIS_MOVIES_SEARCH_KIND, "movie", "movie", "id", FALSE, "movie" },
	{ AXIS_TV_SEARCH_KIND, "series", "series", "id", FALSE, "series" },
	{ AXIS_YOUTUBE_FETCH_KIND, "video", "youtube_video", "video_id", TRUE, "YouTube video" }
};

/* ── The report ─────────────────────────────────────────────────── */

const gchar *
axis_database_check_kind_name(AxisDatabaseCheckKind kind)
{
	g_return_val_if_fail(kind < AXIS_DATABASE_CHECK_N_KINDS, "");

	return kind_names[kind];
}

static AxisDatabaseCheckReport *
report_new(void)
{
	AxisDatabaseCheckReport *report = g_new0(AxisDatabaseCheckReport, 1);
	guint i;

	for (i = 0; i < AXIS_DATABASE_CHECK_N_KINDS; i++)
		report->listed[i] = g_ptr_array_new_with_free_func(g_free);
	report->not_looked_at = g_ptr_array_new_with_free_func(g_free);
	return report;
}

void
axis_database_check_report_free(AxisDatabaseCheckReport *report)
{
	guint i;

	if (report == NULL)
		return;
	for (i = 0; i < AXIS_DATABASE_CHECK_N_KINDS; i++)
		g_ptr_array_unref(report->listed[i]);
	g_ptr_array_unref(report->not_looked_at);
	g_free(report->not_run);
	g_free(report);
}

AxisDatabaseCheckReport *
axis_database_check_report_not_run(const gchar *why)
{
	AxisDatabaseCheckReport *report = report_new();

	report->not_run = g_strdup(why != NULL ? why : "no reason was given");
	return report;
}

AxisDatabaseCheckStatus
axis_database_check_report_status(const AxisDatabaseCheckReport *report)
{
	guint i;

	g_return_val_if_fail(report != NULL, AXIS_DATABASE_CHECK_NOT_CHECKED);

	if (report->not_run != NULL)
		return AXIS_DATABASE_CHECK_NOT_CHECKED;
	for (i = 0; i < AXIS_DATABASE_CHECK_N_KINDS; i++) {
		if (report->found[i] > 0)
			return AXIS_DATABASE_CHECK_FINDINGS;
	}
	return report->not_looked_at->len > 0 ? AXIS_DATABASE_CHECK_NOT_CHECKED : AXIS_DATABASE_CHECK_CLEAN;
}

/* The state of one run: its report and its bounds. */
typedef struct
{
	AxisDbPool              *pool;
	AxisDatabaseCheckReport *report;
	guint                    max_listed;
	guint                    lease_grace_s;
	guint                    max_entries;
	guint                    volume_timeout_ms;
	AxisStorageProbe        *probe;
	GHashTable              *volume_names;	/* uuid -> name, for another volume's marker */
} Check;

/* One finding of @kind: listed (taking @text) while the kind has room. */
static void
found(
	Check                 *check,
	AxisDatabaseCheckKind  kind,
	gchar                 *text
){
	check->report->found[kind]++;
	if (check->report->listed[kind]->len < check->max_listed)
		g_ptr_array_add(check->report->listed[kind], text);
	else
		g_free(text);
}

/* @n more findings of @kind than were listed (a count read with them). */
static void
found_more(
	Check                 *check,
	AxisDatabaseCheckKind  kind,
	guint64                listed,
	guint64                total
){
	if (total > listed)
		check->report->found[kind] += total - listed;
}

static void
not_looked_at(
	Check *check,
	gchar *text
){
	g_ptr_array_add(check->report->not_looked_at, text);
}

/* "3 minutes", "2 hours", "4 days". */
static gchar *
span_text(gint64 seconds)
{
	if (seconds < 120)
		return g_strdup_printf("%" G_GINT64_FORMAT " seconds", MAX(seconds, 0));
	if (seconds < 2 * 3600)
		return g_strdup_printf("%" G_GINT64_FORMAT " minutes", seconds / 60);
	if (seconds < 2 * 86400)
		return g_strdup_printf("%" G_GINT64_FORMAT " hours", seconds / 3600);
	return g_strdup_printf("%" G_GINT64_FORMAT " days", seconds / 86400);
}

gchar *
axis_database_check_report_text(const AxisDatabaseCheckReport *report)
{
	GString *out = g_string_new(NULL);
	AxisDatabaseCheckStatus status;
	guint64 total = 0;
	guint kinds = 0;
	guint g;
	guint i;

	g_return_val_if_fail(report != NULL, NULL);

	status = axis_database_check_report_status(report);
	g_string_append(out, "axisd --check-database: read only; nothing was changed in the database or on a disk.\n");
	if (report->not_run != NULL) {
		g_string_append_printf(out, "\nThe check could not be made: %s.\n", report->not_run);
		g_string_append_printf(out, "\nExit status %d: the database could not be checked.\n", (gint)status);
		return g_string_free(out, FALSE);
	}

	for (g = 0; g < G_N_ELEMENTS(groups); g++) {
		AxisDatabaseCheckKind last = g + 1 < G_N_ELEMENTS(groups) ? groups[g + 1].first : AXIS_DATABASE_CHECK_N_KINDS;
		guint64 in_group = 0;
		guint k;

		for (k = groups[g].first; k < last; k++)
			in_group += report->found[k];
		g_string_append_printf(out, "\n%s: %s\n", groups[g].heading, in_group == 0 ? "none" :
			in_group == 1 ? "1 finding" : "");
		if (in_group > 1) {
			g_string_truncate(out, out->len - 1);
			g_string_append_printf(out, "%" G_GUINT64_FORMAT " findings\n", in_group);
		}
		for (k = groups[g].first; k < last; k++) {
			const GPtrArray *listed = report->listed[k];

			if (report->found[k] == 0)
				continue;
			kinds++;
			total += report->found[k];
			for (i = 0; i < listed->len; i++) {
				const gchar *line = g_ptr_array_index(listed, i);

				g_string_append_printf(out, "  %s: %s.\n", kind_names[k], line);
			}
			if (report->found[k] > listed->len)
				g_string_append_printf(out, "  %s: and %" G_GUINT64_FORMAT " more of this kind, not listed (the "
					"check lists %u of each kind).\n", kind_names[k], report->found[k] - listed->len, listed->len);
		}
	}

	if (report->not_looked_at->len > 0) {
		g_string_append(out, "\nNot looked at, or not wholly:\n");
		for (i = 0; i < report->not_looked_at->len; i++) {
			const gchar *line = g_ptr_array_index(report->not_looked_at, i);

			g_string_append_printf(out, "  %c%s.\n", g_ascii_toupper(line[0]), line + 1);
		}
	}

	g_string_append_printf(out, "\n%u volume%s looked at, %" G_GUINT64_FORMAT " directory entr%s read, in %.1f s.\n",
		report->volumes, report->volumes == 1 ? "" : "s", report->entries, report->entries == 1 ? "y" : "ies",
		report->ms / 1000.0);
	switch (status) {
	case AXIS_DATABASE_CHECK_CLEAN:
		g_string_append(out, "Exit status 0: nothing was found.\n");
		break;
	case AXIS_DATABASE_CHECK_FINDINGS:
		g_string_append_printf(out, "Exit status 1: %" G_GUINT64_FORMAT " finding%s of %u kind%s.\n", total,
			total == 1 ? "" : "s", kinds, kinds == 1 ? "" : "s");
		break;
	case AXIS_DATABASE_CHECK_NOT_CHECKED:
	default:
		g_string_append(out, "Exit status 2: nothing was found in what was looked at, but not everything could be "
			"looked at.\n");
		break;
	}
	return g_string_free(out, FALSE);
}

/* ── Reading ────────────────────────────────────────────────────── */

/* One statement in a read-only transaction of its own, never waiting long
 * behind another session's lock. */
static gboolean
read_only(
	Check               *check,
	const gchar         *sql,
	guint                n_params,
	const gchar *const  *params,
	AxisDbResult       **result,
	GError             **error
){
	g_autofree gchar *lock = g_strdup_printf("SET LOCAL lock_timeout = %u", AXIS_DATABASE_CHECK_LOCK_TIMEOUT_MS);
	g_autofree gchar *statement = g_strdup_printf("SET LOCAL statement_timeout = %u",
		AXIS_DATABASE_CHECK_STATEMENT_TIMEOUT_MS);
	AxisDbConn *conn;
	gboolean ok;

	conn = axis_db_pool_acquire(check->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) &&
	     axis_db_conn_exec(conn, "SET TRANSACTION READ ONLY", 0, NULL, NULL, error) &&
	     axis_db_conn_exec(conn, lock, 0, NULL, NULL, error) &&
	     axis_db_conn_exec(conn, statement, 0, NULL, NULL, error) &&
	     axis_db_conn_exec(conn, sql, n_params, params, result, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(check->pool, conn);
	return ok;
}

static gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

static gint64
column_int64(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	axis_db_result_get_int64(result, row, column, &value);
	return value;
}

static const gchar *
column_text(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	const gchar *text = axis_db_result_get_text(result, row, column);

	return text != NULL ? text : "";
}

/* The total of a listing read with "count(*) OVER ()" in @column. */
static guint64
listing_total(
	AxisDbResult *result,
	guint         column
){
	return axis_db_result_get_n_rows(result) > 0 ? (guint64)column_int64(result, 0, column) : 0;
}

/* ── What the database alone tells ──────────────────────────────── */

static void
jobs_without_holder(Check *check)
{
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *grace = int_text(check->lease_grace_s);
	g_autofree gchar *limit = int_text(check->max_listed);
	const gchar *params[2];
	guint i;

	params[0] = grace;
	params[1] = limit;
	/* job_lease_expiry_idx: the running jobs, by when their lease ends. */
	if (!read_only(check, "SELECT id, kind, coalesce(worker_id, ''),"
	        " extract(epoch FROM now() - lease_expires_at)::bigint,"
	        " to_char(lease_expires_at AT TIME ZONE 'UTC', 'YYYY-MM-DD HH24:MI'), count(*) OVER ()"
	        " FROM job WHERE state = 'running' AND lease_expires_at < now() - $1::bigint * interval '1 second'"
	        " ORDER BY lease_expires_at, id LIMIT $2::bigint", 2, params, &rows, &error)) {
		not_looked_at(check, g_strdup_printf("the running jobs could not be read: %s", error->message));
		return;
	}
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		const gchar *holder = column_text(rows, i, 2);
		g_autofree gchar *span = span_text(column_int64(rows, i, 3));

		found(check, AXIS_DATABASE_CHECK_JOB_WITHOUT_HOLDER, g_strdup_printf("job %" G_GINT64_FORMAT " (%s) is "
			"running, but its lease ran out %s ago (%s UTC)%s%s%s: no daemon holds it, and none sweeps the leases, "
			"which hands such a job back within seconds", column_int64(rows, i, 0), column_text(rows, i, 1), span,
			column_text(rows, i, 4), *holder != '\0' ? " and it was held by \"" : "", holder,
			*holder != '\0' ? "\"" : ""));
	}
	found_more(check, AXIS_DATABASE_CHECK_JOB_WITHOUT_HOLDER, axis_db_result_get_n_rows(rows), listing_total(rows, 5));
}

static void
jobs_for_nothing(Check *check)
{
	g_autoptr(GString) sql = g_string_new(NULL);
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *limit = int_text(check->max_listed);
	const gchar *params[1];
	guint i;

	/* The live jobs once, by the two partial indexes of the queued and the
	 * running ones; then each reference that names nothing. */
	g_string_append(sql, "WITH live AS MATERIALIZED (SELECT id, kind, state, payload FROM job WHERE state = 'queued'"
		" UNION ALL SELECT id, kind, state, payload FROM job WHERE state = 'running')"
		" SELECT id, kind, state::text, member, value, what, count(*) OVER () FROM (");
	for (i = 0; i < G_N_ELEMENTS(job_references); i++) {
		const gchar *m = job_references[i].member;

		if (i > 0)
			g_string_append(sql, " UNION ALL ");
		g_string_append_printf(sql, "SELECT j.id, j.kind, j.state, '%s' AS member, j.payload->>'%s' AS value,"
			" '%s' AS what FROM live j WHERE j.kind = '%s' AND j.payload ? '%s' AND NOT EXISTS (SELECT 1 FROM %s t"
			" WHERE t.%s = ", m, m, job_references[i].what, job_references[i].kind, m, job_references[i].table,
			job_references[i].column);
		if (job_references[i].text)
			g_string_append_printf(sql, "j.payload->>'%s')", m);
		else
			g_string_append_printf(sql, "CASE WHEN j.payload->>'%s' ~ '^[0-9]{1,18}$' THEN (j.payload->>'%s')::bigint"
				" END)", m, m);
	}
	g_string_append(sql, ") x ORDER BY id LIMIT $1::bigint");
	params[0] = limit;
	if (!read_only(check, sql->str, 1, params, &rows, &error)) {
		not_looked_at(check, g_strdup_printf("the queued and running jobs could not be read: %s", error->message));
		return;
	}
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		const gchar *value = axis_db_result_get_text(rows, i, 4);
		g_autofree gchar *shown = g_strescape(value != NULL ? value : "", NULL);

		found(check, AXIS_DATABASE_CHECK_JOB_FOR_NOTHING, g_strdup_printf("job %" G_GINT64_FORMAT " (%s, %s) names "
			"the %s \"%s\" (\"%s\" of its payload), and there is none: its handler refuses it when it runs",
			column_int64(rows, i, 0), column_text(rows, i, 1), column_text(rows, i, 2), column_text(rows, i, 5),
			shown, column_text(rows, i, 3)));
	}
	found_more(check, AXIS_DATABASE_CHECK_JOB_FOR_NOTHING, axis_db_result_get_n_rows(rows), listing_total(rows, 6));
}

static void
folders_without_parent(Check *check)
{
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *limit = int_text(check->max_listed);
	const gchar *params[1];
	guint i;

	params[0] = limit;
	if (!read_only(check, "SELECT d.id, r.name, d.path, d.parent_id, count(*) OVER () FROM library_dir d"
	        " JOIN library_root r ON r.id = d.root_id WHERE d.parent_id IS NOT NULL"
	        " AND NOT EXISTS (SELECT 1 FROM library_dir p WHERE p.id = d.parent_id) ORDER BY d.id LIMIT $1::bigint",
	        1, params, &rows, &error)) {
		not_looked_at(check, g_strdup_printf("the folders of the library index could not be read: %s",
			error->message));
		return;
	}
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		g_autofree gchar *path = axis_library_name_display(column_text(rows, i, 2));

		found(check, AXIS_DATABASE_CHECK_FOLDER_WITHOUT_PARENT, g_strdup_printf("the folder \"%s\" of library folder "
			"\"%s\" (row %" G_GINT64_FORMAT ") names as its parent the row %" G_GINT64_FORMAT ", which is gone, so "
			"the Library pages cannot reach it from the folder above until a complete scan of the library folder "
			"sets its parent again", path, column_text(rows, i, 1),
			column_int64(rows, i, 0), column_int64(rows, i, 3)));
	}
	found_more(check, AXIS_DATABASE_CHECK_FOLDER_WITHOUT_PARENT, axis_db_result_get_n_rows(rows),
		listing_total(rows, 4));
}

static void
unlinks_without_title(Check *check)
{
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *limit = int_text(check->max_listed);
	const gchar *params[1];
	guint i;

	params[0] = limit;
	/* Removing a movie or a series deletes its unlinks: one left names
	 * nothing, and keeps identification off the file for good. */
	if (!read_only(check, "SELECT u.file_id, u.module, u.owner_id, r.name, f.rel_path, count(*) OVER ()"
	        " FROM library_hand_unlink u JOIN library_file f ON f.id = u.file_id JOIN library_root r ON r.id = f.root_id"
	        " WHERE (u.module = '" AXIS_MOVIES_MODULE_ID "' AND NOT EXISTS (SELECT 1 FROM movie m WHERE m.id = u.owner_id))"
	        " OR (u.module = '" AXIS_TV_MODULE_ID "' AND NOT EXISTS (SELECT 1 FROM series s WHERE s.id = u.owner_id))"
	        " ORDER BY u.file_id LIMIT $1::bigint", 1, params, &rows, &error)) {
		not_looked_at(check, g_strdup_printf("the files unlinked by hand could not be read: %s", error->message));
		return;
	}
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		g_autofree gchar *path = axis_library_name_display(column_text(rows, i, 4));
		gboolean movie = g_strcmp0(column_text(rows, i, 1), AXIS_MOVIES_MODULE_ID) == 0;

		found(check, AXIS_DATABASE_CHECK_UNLINK_WITHOUT_TITLE, g_strdup_printf("the file \"%s\" of library folder "
			"\"%s\" was unlinked by hand from the %s %" G_GINT64_FORMAT ", which no longer exists, so identification "
			"leaves the file alone for a title that is gone", path, column_text(rows, i, 3), movie ? "movie" :
			"series", column_int64(rows, i, 2)));
	}
	found_more(check, AXIS_DATABASE_CHECK_UNLINK_WITHOUT_TITLE, axis_db_result_get_n_rows(rows),
		listing_total(rows, 5));
}

/* (by-hand) The records of intent of the steps made by hand that are still
 * there long after: a file renamed to match its link (library_rename), a
 * removed duplicate being put back (import_recycle "restoring"). */
static void
steps_unfinished(Check *check)
{
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *grace = int_text(AXIS_DATABASE_CHECK_STEP_GRACE_S);
	g_autofree gchar *limit = int_text(check->max_listed);
	const gchar *params[2];
	guint i;

	params[0] = grace;
	params[1] = limit;
	if (!read_only(check, "SELECT what, id, place, extract(epoch FROM now() - since)::bigint,"
	        " to_char(since AT TIME ZONE 'UTC', 'YYYY-MM-DD HH24:MI'), count(*) OVER () FROM ("
	        " SELECT 'rename' AS what, n.id, r.name || ': ' || CASE WHEN n.dir_path = '' THEN n.from_name"
	        "  ELSE n.dir_path || '/' || n.from_name END || ' to ' || n.to_name AS place, n.created_at AS since"
	        " FROM library_rename n JOIN library_root r ON r.id = n.root_id"
	        " WHERE n.created_at < now() - $1::bigint * interval '1 second'"
	        " UNION ALL SELECT 'restore', c.id, coalesce(v.name, 'a disk') || ': ' || coalesce(c.recycle_path, '') || ' to '"
	        "  || c.original_path, coalesce(c.restored_at, c.retired_at)"
	        " FROM import_recycle c LEFT JOIN volume v ON v.id = c.volume_id WHERE c.state = 'restoring'"
	        " AND coalesce(c.restored_at, c.retired_at) < now() - $1::bigint * interval '1 second') x"
	        " ORDER BY since, what, id LIMIT $2::bigint", 2, params, &rows, &error)) {
		not_looked_at(check, g_strdup_printf("the records of steps made by hand could not be read: %s",
			error->message));
		return;
	}
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		g_autofree gchar *place = axis_library_name_display(column_text(rows, i, 2));
		g_autofree gchar *span = span_text(column_int64(rows, i, 3));
		gboolean rename = g_strcmp0(column_text(rows, i, 0), "rename") == 0;

		found(check, AXIS_DATABASE_CHECK_STEP_UNFINISHED, g_strdup_printf("%s (%s %" G_GINT64_FORMAT ") was begun %s "
			"ago (%s UTC) and its record was never finished: %s. The hourly clean-up finishes it by where the file is, "
			"or forgets it when the file never moved; until then %s", rename ? "a file renamed to match its link" :
			"a removed duplicate put back", rename ? "rename" : "recycle row", column_int64(rows, i, 1), span,
			column_text(rows, i, 4), place, rename ? "the library may list the file under its old name" :
			"the library does not list the file, and it is not linked"));
	}
	found_more(check, AXIS_DATABASE_CHECK_STEP_UNFINISHED, axis_db_result_get_n_rows(rows), listing_total(rows, 5));
}

/* ── The volumes ────────────────────────────────────────────────── */

typedef struct
{
	gint64     id;
	gchar     *uuid;
	gchar     *name;
	gchar     *path;
	gboolean   by_marker;	/* identity 'marker' */
	gchar     *problem;	/* (nullable) the last failure to write its marker */
	GPtrArray *roots;	/* of AxisCheckRoot*, not the downloads folders */
} Volume;

static void
volume_free(Volume *v)
{
	guint i;

	g_free(v->uuid);
	g_free(v->name);
	g_free(v->path);
	g_free(v->problem);
	for (i = 0; i < v->roots->len; i++) {
		AxisCheckRoot *root = g_ptr_array_index(v->roots, i);

		g_free(root->rel_path);
		g_free(root->name);
		g_free(root);
	}
	g_ptr_array_unref(v->roots);
	g_free(v);
}

static GPtrArray *
read_volumes(
	Check   *check,
	GError **error
){
	g_autoptr(AxisDbResult) volumes = NULL;
	g_autoptr(AxisDbResult) roots = NULL;
	GPtrArray *list;
	guint i;
	guint j;

	if (!read_only(check, "SELECT id, uuid::text, name, path, identity = 'marker', marker_problem FROM volume"
	        " ORDER BY id", 0, NULL, &volumes, error) ||
	    !read_only(check, "SELECT volume_id, id, rel_path, name FROM library_root WHERE media_type <> 'downloads'"
	        " ORDER BY volume_id, id", 0, NULL, &roots, error))
		return NULL;
	list = g_ptr_array_new_with_free_func((GDestroyNotify)volume_free);
	for (i = 0; i < axis_db_result_get_n_rows(volumes); i++) {
		Volume *v = g_new0(Volume, 1);
		gboolean by_marker = FALSE;

		v->id = column_int64(volumes, i, 0);
		v->uuid = g_strdup(column_text(volumes, i, 1));
		v->name = g_strdup(column_text(volumes, i, 2));
		v->path = g_strdup(column_text(volumes, i, 3));
		axis_db_result_get_boolean(volumes, i, 4, &by_marker);
		v->by_marker = by_marker;
		v->problem = g_strdup(axis_db_result_get_text(volumes, i, 5));
		v->roots = g_ptr_array_new();
		for (j = 0; j < axis_db_result_get_n_rows(roots); j++) {
			AxisCheckRoot *root;

			if (column_int64(roots, j, 0) != v->id)
				continue;
			root = g_new0(AxisCheckRoot, 1);
			root->id = column_int64(roots, j, 1);
			root->rel_path = g_strdup(column_text(roots, j, 2));
			root->name = g_strdup(column_text(roots, j, 3));
			g_ptr_array_add(v->roots, root);
		}
		g_hash_table_replace(check->volume_names, g_strdup(v->uuid), g_strdup(v->name));
		g_ptr_array_add(list, v);
	}
	return list;
}

static void
copy_roots(
	AxisCheckLook *look,
	const Volume  *v
){
	guint i;

	for (i = 0; i < v->roots->len; i++) {
		const AxisCheckRoot *root = g_ptr_array_index(v->roots, i);
		AxisCheckRoot *copy = g_new0(AxisCheckRoot, 1);

		copy->id = root->id;
		copy->rel_path = g_strdup(root->rel_path);
		copy->name = g_strdup(root->name);
		g_ptr_array_add(look->roots, copy);
	}
}

/* Runs @look on a helper thread, waiting until its deadline.  Returns: the
 * call (the look is its data) when it returned in time; else %NULL, and the
 * volume is said not looked at. */
static AxisStorageProbeCall *
run_look(
	Check         *check,
	const Volume  *v,
	AxisCheckLook *look
){
	g_autoptr(GError) error = NULL;
	gint64 deadline = g_get_monotonic_time() + (gint64)check->volume_timeout_ms * 1000;
	AxisStorageProbeCall *call;

	/* The walk stops itself a little before the wait gives it up, so that
	 * what it read is not lost. */
	look->deadline_us = deadline - (gint64)check->volume_timeout_ms * 100;
	call = axis_storage_probe_start(check->probe, v->uuid, axis_check_look_run, look,
		(GDestroyNotify)axis_check_look_free, &error);
	if (call == NULL) {
		not_looked_at(check, g_strdup_printf("volume \"%s\" (%s) could not be looked at: %s", v->name, v->path,
			error->message));
		return NULL;
	}
	if (!axis_storage_probe_wait(call, deadline)) {
		not_looked_at(check, g_strdup_printf("volume \"%s\" (%s) did not answer within %u s, so it was not looked "
			"at", v->name, v->path, check->volume_timeout_ms / 1000));
		axis_storage_probe_call_unref(call);
		return NULL;
	}
	return call;
}

/* The volume's own marker is at its path, or the finding or the reason
 * why its disk was not looked at.  Returns: whether it was walked. */
static gboolean
judge_top(
	Check               *check,
	const Volume        *v,
	const AxisCheckLook *look
){
	switch (look->top) {
	case AXIS_CHECK_TOP_OURS:
		return TRUE;
	case AXIS_CHECK_TOP_MISSING:
		not_looked_at(check, g_strdup_printf("volume \"%s\": there is no directory at %s, so its disk was not looked "
			"at (it is not mounted, or the path changed)", v->name, v->path));
		break;
	case AXIS_CHECK_TOP_NOT_DIRECTORY:
		not_looked_at(check, g_strdup_printf("volume \"%s\": %s is, or passes through, a symbolic link, or is not a "
			"directory, so its disk was not looked at", v->name, v->path));
		break;
	case AXIS_CHECK_TOP_EMPTY:
		not_looked_at(check, g_strdup_printf("volume \"%s\": %s is an empty directory: no disk is mounted there, so "
			"it was not looked at", v->name, v->path));
		break;
	case AXIS_CHECK_TOP_NO_MARKER:
		found(check, AXIS_DATABASE_CHECK_VOLUME_WITHOUT_MARKER, g_strdup_printf("volume \"%s\": the directory %s has "
			"files and no marker (" AXIS_VOLUME_MARKER_NAME "): another disk is mounted there, or its marker was "
			"deleted; Axis takes the volume as not recognised until a person looks, and its folders were not "
			"walked", v->name, v->path));
		break;
	case AXIS_CHECK_TOP_BAD_MARKER:
		found(check, AXIS_DATABASE_CHECK_VOLUME_MARKER_NOT_ITS_OWN, g_strdup_printf("volume \"%s\": the marker %s/"
			AXIS_VOLUME_MARKER_NAME " is not a valid marker (edited, cut short, or not Axis's), so its folders were "
			"not walked", v->name, v->path));
		break;
	case AXIS_CHECK_TOP_OTHER_MARKER:
		{
			const gchar *other = g_hash_table_lookup(check->volume_names, look->marker.uuid);
			g_autofree gchar *whose = other != NULL ? g_strdup_printf("volume \"%s\"", other) :
				g_strdup("a volume this database does not have");

			found(check, AXIS_DATABASE_CHECK_VOLUME_MARKER_NOT_ITS_OWN, g_strdup_printf("volume \"%s\": the directory "
				"%s carries the marker of %s (%s), not its own (%s), so its folders were not walked", v->name,
				v->path, whose, look->marker.uuid, v->uuid));
		}
		break;
	case AXIS_CHECK_TOP_UNREADABLE:
	default:
		not_looked_at(check, g_strdup_printf("volume \"%s\": %s could not be read (%s), so its disk was not looked "
			"at", v->name, v->path, g_strerror(look->top_errno != 0 ? look->top_errno : EIO)));
		break;
	}
	return FALSE;
}

/* A record of a file in the recycle folder: by its place, with its inode
 * and who retired it. */
typedef struct
{
	gint64  inode;
	gchar  *who;	/* "import 12", "conversion 4", "a file removed by hand" */
	gchar  *state;	/* the record's state */
	gchar  *until;	/* (nullable) when it is due to be removed */
	gint64  size;
} Recorded;

static void
recorded_free(Recorded *r)
{
	g_free(r->who);
	g_free(r->state);
	g_free(r->until);
	g_free(r);
}

/* Every record of a place in @v's recycle folder: kept or being retired
 * (which the cleanup will remove when its time comes, and which a run that
 * stopped will finish), and the others, for what they say of a file no
 * such record names.  Keyed by the stored place. */
static GHashTable *
read_recycle_records(
	Check         *check,
	const Volume  *v,
	GHashTable   **others,
	GError       **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *volume = int_text(v->id);
	const gchar *params[1];
	GHashTable *live;
	guint i;

	params[0] = volume;
	if (!read_only(check, "SELECT recycle_path, inode, CASE WHEN import_id IS NULL THEN 'a file removed by hand'"
	        "  ELSE 'import ' || import_id END, state, to_char(remove_after AT TIME ZONE 'UTC', 'YYYY-MM-DD HH24:MI'), size"
	        " FROM import_recycle WHERE volume_id = $1::bigint AND recycle_path IS NOT NULL"
	        " UNION ALL SELECT recycle_path, recycle_inode, 'conversion ' || id,"
	        "  coalesce(recycle_state, CASE WHEN state = 'placing' THEN 'moving' ELSE 'none' END),"
	        "  to_char(recycle_remove_after AT TIME ZONE 'UTC', 'YYYY-MM-DD HH24:MI'), recycle_size"
	        " FROM conversion WHERE volume_id = $1::bigint AND recycle_path IS NOT NULL", 1, params, &rows, error))
		return NULL;
	live = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)recorded_free);
	*others = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)recorded_free);
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		Recorded *r = g_new0(Recorded, 1);
		const gchar *state = column_text(rows, i, 3);

		r->inode = column_int64(rows, i, 1);
		r->who = g_strdup(column_text(rows, i, 2));
		r->state = g_strdup(state);
		r->until = g_strdup(axis_db_result_get_text(rows, i, 4));
		r->size = column_int64(rows, i, 5);
		/* (by-hand) A file being put back is the row's too: in the recycle
		 * folder until it is moved. */
		g_hash_table_replace(strcmp(state, "kept") == 0 || strcmp(state, "moving") == 0 ||
			strcmp(state, "restoring") == 0 ? live : *others,
			g_strdup(column_text(rows, i, 0)), r);
	}
	return live;
}

/* What the records say of the temporary files @look found: for each, a
 * record that accounts for it (an open import's file, a conversion being
 * placed), or what else named it. */
typedef struct
{
	gboolean  accounted;
	gchar    *named;	/* (nullable) "import 12 (imported)" */
} PartialRecord;

static gboolean
read_partial_records(
	Check          *check,
	const Volume   *v,
	GPtrArray      *partials,
	PartialRecord  *out,
	GError        **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GString) numbers = g_string_new("{");
	g_autofree gchar *volume = int_text(v->id);
	g_autofree gchar *base = int_text(AXIS_CONVERSION_TEMP_BASE);
	g_autofree gchar *fix = int_text(AXIS_MUSIC_FIX_TEMP_BASE);
	g_autofree gchar *fix_end = int_text(AXIS_MUSIC_FIX_TEMP_BASE + AXIS_CONVERSION_TEMP_BASE);
	g_autofree gchar *move = int_text(AXIS_MUSIC_MOVE_TEMP_BASE);
	g_autofree gchar *move_end = int_text(AXIS_MUSIC_MOVE_TEMP_BASE + AXIS_CONVERSION_TEMP_BASE);
	g_autoptr(GString) inodes = g_string_new("{");
	const gchar *params[8];
	guint i;

	for (i = 0; i < partials->len; i++) {
		const AxisCheckSeen *seen = g_ptr_array_index(partials, i);

		g_string_append_printf(numbers, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", seen->number);
		g_string_append_printf(inodes, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", (gint64)seen->inode);
	}
	g_string_append_c(numbers, '}');
	g_string_append_c(inodes, '}');
	params[0] = volume;
	params[1] = numbers->str;
	params[2] = base;
	params[3] = fix;
	params[4] = fix_end;
	params[5] = move;
	params[6] = move_end;
	params[7] = inodes->str;
	/* By the number in the name: an import's file, or a conversion's id and
	 * the base its temporary names start at. */
	if (!read_only(check, "SELECT n.i,"
	        " EXISTS (SELECT 1 FROM import_file f JOIN import i ON i.id = f.import_id WHERE f.id = n.n"
	        "  AND f.temp_name = '" AXIS_VOLUME_TEMP_PREFIX "' || n.n AND f.step IS NOT NULL"
	        "  AND i.state IN ('waiting', 'running', 'blocked') AND i.dest_volume_id = $1::bigint)"
	        " OR EXISTS (SELECT 1 FROM conversion c WHERE n.n > $3::bigint AND c.id = n.n - $3::bigint"
	        "  AND c.temp_name = '" AXIS_VOLUME_TEMP_PREFIX "' || n.n AND c.state = 'placing' AND c.volume_id = $1::bigint)"
	        /* A copy that a move of an import folder of Books is making, or
	         * keeps (held), by the item's id in its name (stage 3). */
	        " OR EXISTS (SELECT 1 FROM book_import_item m JOIN library_root d ON d.id = m.dest_root_id"
	        "  WHERE n.n >= 9000000000000000000::bigint AND m.id = n.n - 9000000000000000000::bigint"
	        "  AND m.dest_temp = '" AXIS_VOLUME_TEMP_PREFIX "' || n.n AND m.state IN ('placing', 'held')"
	        "  AND d.volume_id = $1::bigint)"
	        /* A song's new file, or its original, while Fix tags writes the
	         * album or a person has to look at the song. */
	        " OR EXISTS (SELECT 1 FROM music_tag_file t JOIN music_tag_album a ON a.id = t.tag_album_id"
	        "  JOIN library_root d ON d.id = t.root_id WHERE n.n >= $4::bigint AND n.n < $5::bigint"
	        "  AND t.id = n.n - $4::bigint AND t.temp_name = '" AXIS_VOLUME_TEMP_PREFIX "' || n.n"
	        "  AND (a.state IN ('writing', 'putting_back') OR t.step = 'stuck') AND d.volume_id = $1::bigint)"
	        /* A file between its old name and its new one, which a run of Rename
	         * albums finishes or puts back. */
	        " OR EXISTS (SELECT 1 FROM music_move_file t JOIN music_move_album a ON a.id = t.move_album_id"
	        "  WHERE n.n >= $6::bigint AND n.n < $7::bigint AND t.id = n.n - $6::bigint"
	        "  AND t.temp_name = '" AXIS_VOLUME_TEMP_PREFIX "' || n.n AND (a.state IN ('moving', 'putting_back')"
	        "  OR (a.state = 'part_moved' AND (t.at_name = 'temp' OR t.going = 'temp' OR a.waits_for IS NOT NULL"
	        "  OR EXISTS (SELECT 1 FROM music_move_file f WHERE f.move_album_id = a.id AND f.at_name = 'lost'"
	        "  AND f.kind IN ('artist', 'album', 'disc')))))"
	        "  AND a.volume_id = $1::bigint),"
	        " coalesce((SELECT 'import ' || i.id || ' (' || i.state || ')' FROM import_file f JOIN import i"
	        "  ON i.id = f.import_id WHERE f.id = n.n AND f.temp_name = '" AXIS_VOLUME_TEMP_PREFIX "' || n.n),"
	        "  (SELECT 'conversion ' || c.id || ' (' || c.state || ')' FROM conversion c WHERE n.n > $3::bigint"
	        "  AND c.id = n.n - $3::bigint AND c.temp_name = '" AXIS_VOLUME_TEMP_PREFIX "' || n.n),"
	        "  (SELECT 'import folder file ' || m.id || ' (' || m.state || ')' FROM book_import_item m"
	        "  WHERE n.n >= 9000000000000000000::bigint AND m.id = n.n - 9000000000000000000::bigint"
	        "  AND m.dest_temp = '" AXIS_VOLUME_TEMP_PREFIX "' || n.n),"
	        "  (SELECT 'Fix tags file ' || t.id || ' (' || coalesce(t.step, 'not begun') || ')' FROM music_tag_file t"
	        "  WHERE n.n >= $4::bigint AND n.n < $5::bigint AND t.id = n.n - $4::bigint"
	        "  AND t.temp_name = '" AXIS_VOLUME_TEMP_PREFIX "' || n.n),"
	        /* (Of a rename, the path that the index has the file at: its inode
	         * says which file it is.) */
	        "  (SELECT l.rel_path FROM library_file l WHERE n.n >= $6::bigint AND n.n < $7::bigint"
	        "  AND l.volume_id = $1::bigint AND l.inode = n.inode ORDER BY l.id LIMIT 1),"
	        /* (Or, when the index has it no more, the path that it had before the
	         * rename.) */
	        "  (SELECT concat_ws('/', a.folder_from, CASE WHEN d.kind = 'disc' THEN d.name_from END, t.name_from)"
	        "  FROM music_move_file t JOIN music_move_album a ON a.id = t.move_album_id LEFT JOIN music_move_file d"
	        "  ON d.id = t.in_from WHERE n.n >= $6::bigint AND n.n < $7::bigint AND t.id = n.n - $6::bigint"
	        "  AND t.temp_name = '" AXIS_VOLUME_TEMP_PREFIX "' || n.n))"
	        " FROM unnest($2::bigint[], $8::bigint[]) WITH ORDINALITY AS n(n, inode, i) ORDER BY n.i", 8, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows) && i < partials->len; i++) {
		gboolean accounted = FALSE;

		axis_db_result_get_boolean(rows, i, 1, &accounted);
		out[i].accounted = accounted;
		out[i].named = g_strdup(axis_db_result_get_text(rows, i, 2));
	}
	return TRUE;
}

static const gchar *
root_name_of(
	const Volume *v,
	gint64        root_id
){
	guint i;

	for (i = 0; i < v->roots->len; i++) {
		const AxisCheckRoot *root = g_ptr_array_index(v->roots, i);

		if (root->id == root_id)
			return root->name;
	}
	return "?";
}

static AxisCheckSeen *
seen_copy(const AxisCheckSeen *seen)
{
	AxisCheckSeen *copy = g_new0(AxisCheckSeen, 1);

	*copy = *seen;
	copy->stored = g_strdup(seen->stored);
	return copy;
}

static gint
compare_texts(
	gconstpointer a,
	gconstpointer b
){
	return strcmp(*(const gchar *const *)a, *(const gchar *const *)b);
}

/* The keys of @table (strings), sorted: the report's order is stable. */
static gpointer *
sorted_keys(
	GHashTable *table,
	guint      *n
){
	gpointer *keys = g_hash_table_get_keys_as_array(table, n);

	qsort(keys, *n, sizeof(keys[0]), compare_texts);
	return keys;
}

/* What is to be looked at again on one volume, and why. */
typedef enum
{
	AGAIN_RECYCLE_FILE,	/* a file in the recycle folder no live record names */
	AGAIN_RECYCLE_ROW,	/* a live record whose file the look did not see */
	AGAIN_PARTIAL		/* a temporary file nothing accounts for */
} AgainWhy;

typedef struct
{
	AgainWhy       why;
	guint          index;	/* into the look's again array */
	const Recorded *record;	/* (nullable) the record it concerns */
	gchar          *named;	/* (nullable) a partial's other record */
	guint64        inode;	/* what was seen, or what the record says */
} Again;

static void
again_free(Again *a)
{
	g_free(a->named);
	g_free(a);
}

static void
check_volume(
	Check        *check,
	const Volume *v
){
	g_autoptr(GHashTable) live = NULL;
	g_autoptr(GHashTable) others = NULL;
	g_autoptr(GPtrArray) agains = g_ptr_array_new_with_free_func((GDestroyNotify)again_free);
	g_autoptr(GPtrArray) again_seen = g_ptr_array_new_with_free_func((GDestroyNotify)axis_check_seen_free);
	g_autoptr(GError) error = NULL;
	AxisStorageProbeCall *call;
	AxisCheckLook *look;
	PartialRecord *partial_records = NULL;
	guint n = 0;
	guint i;
	guint k;

	if (!v->by_marker) {
		found(check, AXIS_DATABASE_CHECK_VOLUME_WITHOUT_MARKER, g_strdup_printf("volume \"%s\" (%s) was added without "
			"a marker, from a disk mounted read-only, and still has none: Axis recognises it by its filesystem until "
			"the disk is mounted read-write and the marker can be written, and the check did not walk its folders, "
			"having no marker to prove the disk is the volume%s%s%s", v->name, v->path, v->problem != NULL ?
			" (the last attempt to write it said: " : "", v->problem != NULL ? v->problem : "", v->problem != NULL ?
			")" : ""));
		return;
	}

	look = axis_check_look_new(v->path, v->uuid);
	look->max_entries = check->max_entries;
	copy_roots(look, v);
	call = run_look(check, v, look);
	if (call == NULL)
		return;
	check->report->entries += look->entries;
	if (!judge_top(check, v, look)) {
		axis_storage_probe_call_unref(call);
		return;
	}
	check->report->volumes++;
	if (look->stopped != NULL)
		not_looked_at(check, g_strdup_printf("volume \"%s\": %s", v->name, look->stopped));
	else if (!look->recycle_whole || !look->partials_whole)
		not_looked_at(check, g_strdup_printf("volume \"%s\": some of its %s could not be read (a folder that cannot "
			"be opened, or one deeper than %u levels)", v->name, !look->recycle_whole ? "recycle folder" :
			"library folders", AXIS_DATABASE_CHECK_MAX_DEPTH));

	/* The records, read after the look. */
	live = read_recycle_records(check, v, &others, &error);
	if (live == NULL) {
		not_looked_at(check, g_strdup_printf("volume \"%s\": the records of its recycle folder could not be read: %s",
			v->name, error->message));
		g_clear_error(&error);
	}
	if (look->partials->len > 0) {
		partial_records = g_new0(PartialRecord, look->partials->len);
		if (!read_partial_records(check, v, look->partials, partial_records, &error)) {
			not_looked_at(check, g_strdup_printf("volume \"%s\": the records of its temporary files could not be "
				"read: %s", v->name, error->message));
			g_clear_error(&error);
			for (i = 0; i < look->partials->len; i++)
				partial_records[i].accounted = TRUE;
		}
	}

	/* What the records do not account for, by place. */
	if (live != NULL) {
		g_autofree gpointer *places = sorted_keys(look->recycle, &n);

		for (k = 0; k < n; k++) {
			const AxisCheckSeen *seen = g_hash_table_lookup(look->recycle, places[k]);
			const Recorded *r = g_hash_table_lookup(live, seen->stored);
			Again *a;

			if (r != NULL && (guint64)r->inode == seen->inode)
				continue;
			a = g_new0(Again, 1);
			a->why = AGAIN_RECYCLE_FILE;
			a->index = again_seen->len;
			a->record = r != NULL ? r : g_hash_table_lookup(others, seen->stored);
			a->inode = seen->inode;
			g_ptr_array_add(agains, a);
			g_ptr_array_add(again_seen, seen_copy(seen));
		}
		/* A record's missing file can be told only from a whole walk. */
		if (look->recycle_whole) {
			g_autofree gpointer *rows = sorted_keys(live, &n);

			for (k = 0; k < n; k++) {
				const gchar *key = rows[k];
				const Recorded *r = g_hash_table_lookup(live, key);
				const AxisCheckSeen *seen = g_hash_table_lookup(look->recycle, key);
				AxisCheckSeen *want;
				Again *a;

				if (strcmp(r->state, "kept") != 0 || (seen != NULL && seen->inode == (guint64)r->inode))
					continue;
				want = g_new0(AxisCheckSeen, 1);
				want->stored = g_strdup(key);
				a = g_new0(Again, 1);
				a->why = AGAIN_RECYCLE_ROW;
				a->index = again_seen->len;
				a->record = r;
				a->inode = (guint64)r->inode;
				g_ptr_array_add(agains, a);
				g_ptr_array_add(again_seen, want);
			}
		}
	}
	for (i = 0; partial_records != NULL && i < look->partials->len; i++) {
		const AxisCheckSeen *seen = g_ptr_array_index(look->partials, i);
		Again *a;

		if (partial_records[i].accounted)
			continue;
		a = g_new0(Again, 1);
		a->why = AGAIN_PARTIAL;
		a->index = again_seen->len;
		a->named = g_strdup(partial_records[i].named);
		a->inode = seen->inode;
		g_ptr_array_add(agains, a);
		g_ptr_array_add(again_seen, seen_copy(seen));
	}

	/* Looked at again, after the records were read: what a daemon made or
	 * removed meanwhile is not a finding. */
	if (agains->len > 0) {
		AxisCheckLook *second = axis_check_look_new(v->path, v->uuid);
		AxisStorageProbeCall *again_call;

		copy_roots(second, v);
		second->again = g_steal_pointer(&again_seen);
		again_call = run_look(check, v, second);
		if (again_call != NULL && second->top != AXIS_CHECK_TOP_OURS) {
			not_looked_at(check, g_strdup_printf("volume \"%s\": its marker could not be read again, so what its first "
				"look found was not judged", v->name));
		} else if (again_call != NULL) {
			for (i = 0; i < agains->len; i++) {
				const Again *a = g_ptr_array_index(agains, i);
				const AxisCheckSeen *now = g_ptr_array_index(second->again, a->index);
				g_autofree gchar *where = axis_library_name_display(now->stored);
				g_autofree gchar *size = axis_size_format(now->size);

				switch (a->why) {
				case AGAIN_RECYCLE_FILE:
					if (!now->present || now->inode != a->inode)
						break;
					found(check, AXIS_DATABASE_CHECK_RECYCLE_FILE_UNRECORDED, g_strdup_printf("volume \"%s\": %s "
						"(%s) is in the recycle folder, and no record of a retired file kept there names it%s%s%s%s%s, "
						"so the recycle cleanup never removes it", v->name, where, size, a->record != NULL ?
						" (the record of " : "", a->record != NULL ? a->record->who : "", a->record != NULL ?
						" names its place, and says it is " : "", a->record != NULL ? a->record->state : "",
						a->record != NULL ? (a->record->inode != (gint64)a->inode ? " with another inode)" : ")") :
						""));
					break;
				case AGAIN_RECYCLE_ROW:
					if (now->present && now->inode == a->inode)
						break;
					found(check, AXIS_DATABASE_CHECK_RECYCLE_ROW_WITHOUT_FILE, g_strdup_printf("volume \"%s\": the "
						"record of %s says it keeps %s in the recycle folder%s%s, and %s", v->name, a->record->who,
						where, a->record->until != NULL ? " until " : "", a->record->until != NULL ?
						a->record->until : "", now->present ? "another file is there (another inode)" :
						"nothing is there: the retired file was removed outside Axis"));
					break;
				case AGAIN_PARTIAL:
				default:
					if (!now->present || now->inode != a->inode)
						break;
					/* (Of a write of Fix tags the name can be the original's
					 * last: nobody must take it for a leftover.) */
					if (now->number >= AXIS_MUSIC_FIX_TEMP_BASE &&
					    now->number < AXIS_MUSIC_FIX_TEMP_BASE + AXIS_CONVERSION_TEMP_BASE) {
						found(check, AXIS_DATABASE_CHECK_PARTIAL_FILE_UNRECORDED, g_strdup_printf("volume \"%s\", "
							"library folder \"%s\": %s (%s) is a file at a temporary name of Fix tags that no "
							"unfinished write accounts for%s%s%s: it may be the only copy of a person's song. Do not "
							"remove it", v->name, root_name_of(v, now->root_id), where, size,
							a->named != NULL ? " (" : "", a->named != NULL ? a->named : "", a->named != NULL ?
							" named it)" : ""));
						break;
					}
					/* (And of a rename it is the song itself, at no other name.) */
					if (now->number >= AXIS_MUSIC_MOVE_TEMP_BASE &&
					    now->number < AXIS_MUSIC_MOVE_TEMP_BASE + AXIS_CONVERSION_TEMP_BASE) {
						g_autofree gchar *index = a->named != NULL ? axis_library_name_display(a->named) : NULL;

						found(check, AXIS_DATABASE_CHECK_PARTIAL_FILE_UNRECORDED, g_strdup_printf("volume \"%s\", "
							"library folder \"%s\": %s (%s) is a file at a temporary name of Rename albums that no "
							"unfinished rename accounts for: it may be the only copy of a person's song. Do not remove it%s%s%s",
							v->name, root_name_of(v, now->root_id), where, size, index != NULL ? ". Axis knows it as " : "",
							index != NULL ? index : "", index != NULL ? ", so give it that name back" : ""));
						break;
					}
					found(check, AXIS_DATABASE_CHECK_PARTIAL_FILE_UNRECORDED, g_strdup_printf("volume \"%s\", "
						"library folder \"%s\": %s (%s) is a temporary file that no open import and no conversion being "
						"placed records%s%s%s, so nothing removes it", v->name, root_name_of(v, now->root_id), where,
						size, a->named != NULL ? " (" : "", a->named != NULL ? a->named : "", a->named != NULL ?
						" named it)" : ""));
					break;
				}
			}
		}
		if (again_call != NULL)
			axis_storage_probe_call_unref(again_call);
	}

	for (i = 0; partial_records != NULL && i < look->partials->len; i++)
		g_free(partial_records[i].named);
	g_free(partial_records);
	axis_storage_probe_call_unref(call);
}

static void
check_volumes(Check *check)
{
	g_autoptr(GPtrArray) volumes = NULL;
	g_autoptr(GError) error = NULL;
	guint i;

	volumes = read_volumes(check, &error);
	if (volumes == NULL) {
		not_looked_at(check, g_strdup_printf("the volumes could not be read, so no disk was looked at: %s",
			error->message));
		return;
	}
	for (i = 0; i < volumes->len; i++)
		check_volume(check, g_ptr_array_index(volumes, i));
}

/* ── The run ────────────────────────────────────────────────────── */

AxisDatabaseCheckReport *
axis_database_check_run(
	AxisDbPool                     *pool,
	const AxisDatabaseCheckOptions *options
){
	g_autoptr(GError) error = NULL;
	gint64 began = g_get_monotonic_time();
	Check check;

	g_return_val_if_fail(pool != NULL, NULL);

	memset(&check, 0, sizeof(check));
	check.pool = pool;
	check.report = report_new();
	check.max_listed = options != NULL && options->max_listed > 0 ? options->max_listed : AXIS_DATABASE_CHECK_MAX_LISTED;
	check.lease_grace_s = options != NULL && options->lease_grace_s > 0 ? options->lease_grace_s :
		AXIS_DATABASE_CHECK_LEASE_GRACE_S;
	check.max_entries = options != NULL && options->max_entries > 0 ? options->max_entries :
		AXIS_DATABASE_CHECK_MAX_ENTRIES;
	check.volume_timeout_ms = options != NULL && options->volume_timeout_ms > 0 ? options->volume_timeout_ms :
		AXIS_DATABASE_CHECK_VOLUME_TIMEOUT_MS;

	/* Records of another schema are not judged by this build's rules. */
	if (!axis_db_migrate_check_current(pool, VERSION_TIMEOUT_MS, &error)) {
		g_autofree gchar *wanted = axis_db_migration_format_version(axis_db_migrate_latest_version());

		check.report->not_run = g_strdup_printf("the database's schema is not the one this build expects (version "
			"%s), or could not be read: %s", wanted, error->message);
		return check.report;
	}

	check.probe = axis_storage_probe_new(2);
	check.volume_names = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	jobs_without_holder(&check);
	jobs_for_nothing(&check);
	folders_without_parent(&check);
	unlinks_without_title(&check);
	check_volumes(&check);
	steps_unfinished(&check);
	g_hash_table_unref(check.volume_names);
	axis_storage_probe_unref(check.probe);

	check.report->ms = (g_get_monotonic_time() - began) / 1000.0;
	return check.report;
}
