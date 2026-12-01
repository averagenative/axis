/*
 * axis-import-disc.c - DVD disc folders in a download: recognised, their
 * titles listed, the one that is the film (or those a person chose)
 * assembled into one file each, checked, and put beside the disc folder for
 * the import to take (dvd-disc-folders)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The disc folder itself is never changed.  A title is assembled by a job:
 * on a worker that has proved the download's disk (disc.assemble, through
 * the worker API), or on this server when a person asked for it there and
 * convert.checks_where is not worker_only (import.disc, on the conversions'
 * queue).  Either way its output is made in the work area of the download's
 * disk (disc-<row>-<attempt>.tmp) with what was measured of it; this server
 * judges the measurements (disc/axis-disc-assemble.h, axis_disc_judge()),
 * and only a file that passed every check is moved, by the volume write
 * layer, into the folder that holds the disc folder, as "DVD title NN
 * (assembled by Axis).mkv": from there the import takes it as it takes any
 * video of a download, and removes it with the download as it removes any
 * imported download's files.  Its names are recorded before the move, so a
 * run that dies in the middle finds the file again (placing_*).
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "import/axis-import-private.h"
#include "import/axis-import-disc.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <glib/gstdio.h>
#include <json-glib/json-glib.h>

#include "api/axis-worker-proto.h"
#include "disc/axis-disc-assemble.h"
#include "jobs/axis-job-error.h"
#include "jobs/axis-job-lifecycle.h"
#include "library/axis-library-name.h"
#include "storage/axis-storage-error.h"
#include "storage/axis-volume-write.h"
#include "transcode/axis-conversion.h"

/* A worker counts for a download's disk when it proved it and was heard
 * from within a day. */
#define WORKER_SEEN_S        86400
/* How often a waiting import looks at its title's job again (the job's end
 * queues the import at once; this is the backstop). */
#define WAIT_S               600

/* ── The model ──────────────────────────────────────────────────── */

void
axis_import_disc_free(AxisImportDisc *disc)
{
	if (disc == NULL)
		return;
	g_free(disc->dir);
	g_free(disc->stored);
	axis_disc_free(disc->disc);
	g_free(disc);
}

void
axis_import_disc_row_free(AxisImportDiscRow *row)
{
	if (row == NULL)
		return;
	g_free(row->folder);
	g_free(row->chosen_by);
	g_free(row->state);
	g_free(row->where_run);
	g_free(row->worker);
	g_free(row->output);
	g_free(row->plan);
	g_free(row->evidence);
	g_free(row->checks);
	g_free(row->reason);
	g_free(row->placing_name);
	g_free(row->placing_temp);
	g_free(row->placed_name);
	g_free(row);
}

gint
axis_import_disc_index(
	const GPtrArray *discs,
	const gchar     *stored
){
	guint i;

	for (i = 0; discs != NULL && i < discs->len; i++) {
		const AxisImportDisc *d = g_ptr_array_index(discs, i);

		if (g_strcmp0(d->stored, stored) == 0)
			return (gint)i;
	}
	return -1;
}

const AxisDiscTitle *
axis_import_disc_title(
	const AxisImportDisc *disc,
	guint                 number
){
	guint i;

	for (i = 0; disc != NULL && disc->disc != NULL && i < disc->disc->titles->len; i++) {
		const AxisDiscTitle *t = g_ptr_array_index(disc->disc->titles, i);

		if (t->number == number)
			return t;
	}
	return NULL;
}

gchar *
axis_import_disc_file_name(guint title)
{
	return g_strdup_printf("DVD title %02u (assembled by Axis).mkv", title);
}

/* The parent of a stored path ("" for a name at the top). */
static gchar *
stored_parent(const gchar *stored)
{
	const gchar *slash = strrchr(stored, '/');

	return slash != NULL ? g_strndup(stored, (gsize)(slash - stored)) : g_strdup("");
}

static gchar *
stored_join(
	const gchar *dir,
	const gchar *name
){
	GString *s = g_string_new(dir);

	if (dir[0] != '\0')
		g_string_append_c(s, '/');
	axis_library_name_encode(s, name, strlen(name));
	return g_string_free(s, FALSE);
}

/* ── Recognition ────────────────────────────────────────────────── */

static gint
disc_at(
	GPtrArray   *discs,
	AxisDiscKind kind,
	const gchar *dir
){
	guint i;

	for (i = 0; i < discs->len; i++) {
		const AxisImportDisc *d = g_ptr_array_index(discs, i);

		if (d->kind == kind && strcmp(d->dir, dir) == 0)
			return (gint)i;
	}
	return -1;
}

static AxisImportDisc *
disc_new(
	AxisDiscKind kind,
	const gchar *dir,
	const gchar *stored
){
	AxisImportDisc *d = g_new0(AxisImportDisc, 1);

	d->kind = kind;
	d->dir = g_strdup(dir);
	d->stored = g_strdup(stored);
	return d;
}

/* Whether @dir is @root or below it. */
static gboolean
inside(
	const gchar *dir,
	const gchar *root
){
	gsize n = strlen(root);

	return root[0] == '\0' || strcmp(dir, root) == 0 || (strncmp(dir, root, n) == 0 && dir[n] == '/');
}

GPtrArray *
axis_import_discs_find(
	AxisVolumeGuard *source,
	const gchar     *source_path,
	GPtrArray       *found
){
	GPtrArray *discs = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_disc_free);
	guint i;
	guint k;

	/* What each disc is, by the names that make one. */
	for (i = 0; i < found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(found, i);

		if (f->type != AXIS_IMPORT_FOUND_FILE)
			continue;
		if (axis_disc_file_name(f->name, NULL, NULL) == AXIS_DISC_FILE_VMG_IFO &&
		    disc_at(discs, AXIS_DISC_KIND_DVD, f->dir) < 0) {
			g_autofree gchar *stored = stored_parent(f->path);
			AxisImportDisc *d = disc_new(AXIS_DISC_KIND_DVD, f->dir, stored);
			GError *local = NULL;
			gint dir = -1;

			if (axis_import_open_found(source, source_path, f, &dir, NULL, &local)) {
				d->disc = axis_disc_read(dir);
				close(dir);
			} else {
				d->disc = axis_disc_new(AXIS_DISC_KIND_DVD);
				d->disc->problem = g_strdup_printf("The disc's folder cannot be read: %s", local->message);
				g_error_free(local);
			}
			g_ptr_array_add(discs, d);
		} else if (axis_disc_bluray_index(f->dir, f->name)) {
			const gchar *slash = strrchr(f->dir, '/');
			g_autofree gchar *root = slash != NULL ? g_strndup(f->dir, (gsize)(slash - f->dir)) : g_strdup("");
			g_autofree gchar *stored = stored_parent(f->path);
			g_autofree gchar *root_stored = stored_parent(stored);

			if (disc_at(discs, AXIS_DISC_KIND_BLURAY, root) < 0)
				g_ptr_array_add(discs, disc_new(AXIS_DISC_KIND_BLURAY, root, root_stored));
		} else if (axis_disc_image_name(f->name)) {
			g_autofree gchar *path = f->dir[0] != '\0' ? g_strconcat(f->dir, "/", f->name, NULL) : g_strdup(f->name);

			g_ptr_array_add(discs, disc_new(AXIS_DISC_KIND_IMAGE, path, f->path));
		}
		if (discs->len >= 16)
			break;
	}

	/* Every entry of a disc is the disc's. */
	for (i = 0; i < found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(found, i);
		g_autofree gchar *path = f->dir[0] != '\0' ? g_strconcat(f->dir, "/", f->name, NULL) : g_strdup(f->name);

		for (k = 0; k < discs->len; k++) {
			const AxisImportDisc *d = g_ptr_array_index(discs, k);
			gboolean member = FALSE;

			switch (d->kind) {
			case AXIS_DISC_KIND_DVD:
				member = strcmp(f->dir, d->dir) == 0 && axis_disc_file_name(f->name, NULL, NULL) != AXIS_DISC_FILE_NONE;
				break;
			case AXIS_DISC_KIND_BLURAY:
				member = inside(f->dir, d->dir) && (d->dir[0] != '\0' || f->type == AXIS_IMPORT_FOUND_FILE);
				break;
			case AXIS_DISC_KIND_IMAGE:
				member = strcmp(path, d->dir) == 0;
				break;
			default:
				break;
			}
			if (member) {
				f->disc = (gint)k + 1;
				break;
			}
		}
	}
	return discs;
}

/* ── What the page shows ────────────────────────────────────────── */

static const gchar *
kind_word(AxisDiscKind kind)
{
	switch (kind) {
	case AXIS_DISC_KIND_DVD:
		return "dvd";
	case AXIS_DISC_KIND_BLURAY:
		return "bluray";
	default:
		return "image";
	}
}

gboolean
axis_import_discs_store(
	AxisImport  *self,
	gint64       import_id,
	GPtrArray   *discs,
	GError     **error
){
	g_autoptr(JsonBuilder) b = json_builder_new();
	g_autofree gchar *id = axis_import_int_text(import_id);
	g_autofree gchar *json = NULL;
	const gchar *params[2];
	guint i;
	guint k;

	if (discs != NULL && discs->len > 0) {
		g_autoptr(JsonGenerator) gen = json_generator_new();
		g_autoptr(JsonNode) root = NULL;

		json_builder_begin_array(b);
		for (i = 0; i < discs->len; i++) {
			const AxisImportDisc *d = g_ptr_array_index(discs, i);
			g_autofree gchar *shown = axis_library_name_display(d->stored);

			json_builder_begin_object(b);
			json_builder_set_member_name(b, "kind");
			json_builder_add_string_value(b, kind_word(d->kind));
			json_builder_set_member_name(b, "folder");
			json_builder_add_string_value(b, d->stored);
			json_builder_set_member_name(b, "shown");
			json_builder_add_string_value(b, shown);
			if (d->disc != NULL) {
				json_builder_set_member_name(b, "problem");
				if (d->disc->problem != NULL)
					json_builder_add_string_value(b, d->disc->problem);
				else
					json_builder_add_null_value(b);
				json_builder_set_member_name(b, "scrambled");
				json_builder_add_boolean_value(b, d->disc->scrambled);
				json_builder_set_member_name(b, "sets");
				json_builder_add_int_value(b, d->disc->sets->len);
				json_builder_set_member_name(b, "titles");
				json_builder_begin_array(b);
				for (k = 0; k < d->disc->titles->len && k < AXIS_DISC_MAX_TITLES; k++) {
					const AxisDiscTitle *t = g_ptr_array_index(d->disc->titles, k);
					g_autofree gchar *streams = axis_disc_title_streams_text(t);

					json_builder_begin_object(b);
					json_builder_set_member_name(b, "number");
					json_builder_add_int_value(b, t->number);
					json_builder_set_member_name(b, "duration_ms");
					json_builder_add_int_value(b, t->duration_ms);
					json_builder_set_member_name(b, "parts");
					json_builder_add_int_value(b, t->first_part > 0 ? t->last_part - t->first_part + 1 : 0);
					json_builder_set_member_name(b, "chapters");
					json_builder_add_int_value(b, t->chapters->len);
					json_builder_set_member_name(b, "streams");
					json_builder_add_string_value(b, streams);
					json_builder_set_member_name(b, "refusal");
					if (t->refusal != NULL)
						json_builder_add_string_value(b, t->refusal);
					else
						json_builder_add_null_value(b);
					json_builder_end_object(b);
				}
				json_builder_end_array(b);
			}
			json_builder_end_object(b);
		}
		json_builder_end_array(b);
		root = json_builder_get_root(b);
		json_generator_set_root(gen, root);
		json = json_generator_to_data(gen, NULL);
	}
	params[0] = id;
	params[1] = json;
	return axis_db_pool_exec(self->pool, "UPDATE import SET discs = $2::jsonb WHERE id = $1::bigint", 2, params, NULL,
		error);
}

/* ── The rows ───────────────────────────────────────────────────── */

#define ROW_COLUMNS "id, folder, title, chosen_by, state, here, job_id, where_run, worker, attempt, volume_id, output," \
	" output_inode, output_size, plan::text, evidence::text, checks::text, reason, placing_name, placing_temp," \
	" placed_name, placed_inode"

static gint64
int_at(
	AxisDbResult *r,
	guint         row,
	guint         column
){
	gint64 value = 0;

	if (axis_db_result_is_null(r, row, column))
		return 0;
	axis_db_result_get_int64(r, row, column, &value);
	return value;
}

static gchar *
text_at(
	AxisDbResult *r,
	guint         row,
	guint         column
){
	return axis_db_result_is_null(r, row, column) ? NULL : g_strdup(axis_db_result_get_text(r, row, column));
}

static AxisImportDiscRow *
row_from(
	AxisDbResult *r,
	guint         i
){
	AxisImportDiscRow *row = g_new0(AxisImportDiscRow, 1);

	row->id = int_at(r, i, 0);
	row->folder = text_at(r, i, 1);
	row->title = (guint)int_at(r, i, 2);
	row->chosen_by = text_at(r, i, 3);
	row->state = text_at(r, i, 4);
	row->here = g_strcmp0(axis_db_result_get_text(r, i, 5), "t") == 0;
	row->job_id = int_at(r, i, 6);
	row->where_run = text_at(r, i, 7);
	row->worker = text_at(r, i, 8);
	row->attempt = (gint)int_at(r, i, 9);
	row->volume_id = int_at(r, i, 10);
	row->output = text_at(r, i, 11);
	row->output_inode = int_at(r, i, 12);
	row->output_size = int_at(r, i, 13);
	row->plan = text_at(r, i, 14);
	row->evidence = text_at(r, i, 15);
	row->checks = text_at(r, i, 16);
	row->reason = text_at(r, i, 17);
	row->placing_name = text_at(r, i, 18);
	row->placing_temp = text_at(r, i, 19);
	row->placed_name = text_at(r, i, 20);
	row->placed_inode = int_at(r, i, 21);
	return row;
}

gboolean
axis_import_disc_rows_load(
	AxisImport  *self,
	gint64       import_id,
	GPtrArray  **rows,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = axis_import_int_text(import_id);
	const gchar *params[1];
	guint i;

	*rows = NULL;
	params[0] = id;
	if (!axis_db_pool_exec(self->pool, "SELECT " ROW_COLUMNS " FROM import_disc_title WHERE import_id = $1::bigint"
	        " ORDER BY id", 1, params, &result, error))
		return FALSE;
	*rows = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_disc_row_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++)
		g_ptr_array_add(*rows, row_from(result, i));
	return TRUE;
}

/* Brings @row up to date from the database. */
static gboolean
row_reload(
	AxisImport        *self,
	AxisImportDiscRow *row,
	GError           **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = axis_import_int_text(row->id);
	const gchar *params[1];
	AxisImportDiscRow *fresh;
	gint64 keep;

	params[0] = id;
	if (!axis_db_pool_exec(self->pool, "SELECT " ROW_COLUMNS " FROM import_disc_title WHERE id = $1::bigint", 1, params,
	        &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0) {
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_NOT_FOUND, "the DVD title's row is gone");
		return FALSE;
	}
	fresh = row_from(result, 0);
	keep = row->id;
	g_free(row->folder);
	g_free(row->chosen_by);
	g_free(row->state);
	g_free(row->where_run);
	g_free(row->worker);
	g_free(row->output);
	g_free(row->plan);
	g_free(row->evidence);
	g_free(row->checks);
	g_free(row->reason);
	g_free(row->placing_name);
	g_free(row->placing_temp);
	g_free(row->placed_name);
	*row = *fresh;
	row->id = keep;
	g_free(fresh);
	return TRUE;
}

static gboolean
row_fail(
	AxisImport        *self,
	AxisImportDiscRow *row,
	const gchar       *reason,
	const gchar       *checks,
	GError           **error
){
	g_autofree gchar *id = axis_import_int_text(row->id);
	g_autofree gchar *cut = axis_import_text_cut(reason, 3900);
	const gchar *params[3];

	params[0] = id;
	params[1] = cut;
	params[2] = checks;
	if (!axis_db_pool_exec(self->pool, "UPDATE import_disc_title SET state = 'failed', reason = $2,"
	        " checks = coalesce($3::jsonb, checks), placing_name = NULL, placing_temp = NULL, updated_at = now()"
	        " WHERE id = $1::bigint", 3, params, NULL, error))
		return FALSE;
	g_free(row->state);
	row->state = g_strdup("failed");
	g_free(row->reason);
	row->reason = g_strdup(reason);
	return TRUE;
}

/* ── Settings this follows ──────────────────────────────────────── */

static AxisConversionChecksWhere
checks_where(AxisImport *self)
{
	g_autofree gchar *where = NULL;

	if (self->settings == NULL || axis_settings_lookup(self->settings, AXIS_CONVERSION_SETTING_CHECKS_WHERE, NULL) == NULL)
		return AXIS_CONVERSION_CHECKS_SERVER;
	where = axis_settings_get_string(self->settings, AXIS_CONVERSION_SETTING_CHECKS_WHERE);
	if (g_strcmp0(where, "worker_only") == 0)
		return AXIS_CONVERSION_CHECKS_WORKER_ONLY;
	if (g_strcmp0(where, "worker") == 0)
		return AXIS_CONVERSION_CHECKS_WORKER;
	return AXIS_CONVERSION_CHECKS_SERVER;
}

/* A tool by the setting that names it (or @fallback), as an absolute path
 * the runner can execute; %NULL when it is not found. */
static gchar *
tool_path(
	AxisImport  *self,
	const gchar *key,
	const gchar *fallback
){
	g_autofree gchar *named = NULL;

	if (self->settings != NULL && axis_settings_lookup(self->settings, key, NULL) != NULL)
		named = axis_settings_get_string(self->settings, key);
	if (named == NULL || named[0] == '\0') {
		g_free(named);
		named = g_strdup(fallback);
	}
	if (g_path_is_absolute(named))
		return g_file_test(named, G_FILE_TEST_IS_EXECUTABLE) ? g_strdup(named) : NULL;
	return g_find_program_in_path(named);
}

/* ── Advancing a title ──────────────────────────────────────────── */

static gboolean
volume_uuid(
	AxisImport  *self,
	gint64       volume_id,
	gchar      **uuid,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = axis_import_int_text(volume_id);
	const gchar *params[1];

	*uuid = NULL;
	params[0] = id;
	if (!axis_db_pool_exec(self->pool, "SELECT uuid::text, name FROM volume WHERE id = $1::bigint", 1, params, &result,
	        error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 1)
		*uuid = g_strdup(axis_db_result_get_text(result, 0, 0));
	return TRUE;
}

static gchar *
volume_name(
	AxisImport *self,
	gint64      volume_id
){
	g_autoptr(AxisVolumeInfo) info = axis_storage_get_volume(self->storage, volume_id);

	return g_strdup(info != NULL && info->name != NULL ? info->name : "the download's disk");
}

/* Workers that could assemble on @volume_id: they proved it, are not
 * revoked, and were heard from within WORKER_SEEN_S. */
static gboolean
able_workers(
	AxisImport  *self,
	gint64       volume_id,
	gint64      *count,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *volume = axis_import_int_text(volume_id);
	g_autofree gchar *seen = axis_import_int_text(WORKER_SEEN_S);
	const gchar *params[2];

	*count = 0;
	params[0] = volume;
	params[1] = seen;
	if (!axis_db_pool_exec(self->pool, "SELECT count(DISTINCT w.id) FROM worker w JOIN worker_volume wv"
	        " ON wv.worker_id = w.id WHERE wv.volume_id = $1::bigint AND w.revoked_at IS NULL"
	        " AND w.refused_protocol IS NULL AND w.registered_at IS NOT NULL"
	        " AND w.last_seen_at > now() - $2::bigint * interval '1 second'", 2, params, &result, error))
		return FALSE;
	axis_db_result_get_int64(result, 0, 0, count);
	return TRUE;
}

/* Hands the title to a worker (@remote) or to this server's job. */
static gboolean
dispatch(
	AxisImport          *self,
	AxisImportDiscRow   *row,
	const AxisDiscPlan  *plan,
	gint64               volume_id,
	const gchar         *uuid,
	gboolean             remote,
	GError             **error
){
	g_autoptr(JsonObject) payload = json_object_new();
	g_autofree gchar *key = g_strdup_printf("%s:%" G_GINT64_FORMAT, remote ? AXIS_WORKER_KIND_DISC : AXIS_IMPORT_DISC_KIND,
		row->id);
	g_autofree gchar *plan_json = axis_disc_plan_to_json(plan);
	g_autofree gchar *id = axis_import_int_text(row->id);
	g_autofree gchar *volume = axis_import_int_text(volume_id);
	g_autofree gchar *attempt = axis_import_int_text(MIN(row->attempt + 1, 999));
	g_autofree gchar *output = g_strdup_printf("disc-%" G_GINT64_FORMAT "-%d", row->id, MIN(row->attempt + 1, 999));
	g_autofree gchar *output_name = g_strconcat(output, ".tmp", NULL);
	g_autofree gchar *job_text = NULL;
	const gchar *params[7];
	AxisJobSpec spec;
	AxisDbConn *conn;
	gint64 job = 0;

	json_object_set_int_member(payload, "disc_title", row->id);
	if (remote) {
		g_autoptr(JsonObject) requires = json_object_new();
		g_autoptr(JsonArray) volumes = json_array_new();

		json_array_add_string_element(volumes, uuid);
		json_object_set_array_member(requires, "volumes", json_array_ref(volumes));
		json_object_set_object_member(payload, "requires", json_object_ref(requires));
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	if (!axis_db_conn_begin(conn, error))
		goto fail;
	memset(&spec, 0, sizeof(spec));
	spec.kind = remote ? AXIS_WORKER_KIND_DISC : AXIS_IMPORT_DISC_KIND;
	spec.queue = remote ? AXIS_WORKER_QUEUE : AXIS_CONVERSION_QUEUE;
	spec.payload = payload;
	spec.dedupe_key = key;
	spec.max_attempts = remote ? 2 : 1;
	if (!axis_job_enqueue(conn, &spec, &job, NULL, error))
		goto rollback;
	job_text = axis_import_int_text(job);
	params[0] = id;
	params[1] = job_text;
	params[2] = remote ? "worker" : "server";
	params[3] = volume;
	params[4] = output_name;
	params[5] = plan_json;
	params[6] = attempt;
	if (!axis_db_conn_exec(conn, "UPDATE import_disc_title SET state = 'queued', job_id = $2::bigint, where_run = $3,"
	        " worker = NULL, volume_id = $4::bigint, output = $5, output_inode = NULL, output_size = NULL, plan = $6::jsonb,"
	        " evidence = NULL, checks = NULL, reason = NULL, attempt = $7::integer, updated_at = now()"
	        " WHERE id = $1::bigint", 7, params, NULL, error))
		goto rollback;
	if (!axis_db_conn_commit(conn, error))
		goto rollback;
	axis_db_pool_release(self->pool, conn);
	g_message("import: DVD title %u of import's disc is handed to %s (job %" G_GINT64_FORMAT ")", row->title,
		remote ? "a worker" : "this server", job);
	return row_reload(self, row, error);

rollback:
	axis_db_conn_rollback(conn, NULL);
fail:
	axis_db_pool_release(self->pool, conn);
	return FALSE;
}

/* The job's state and last error ("gone" when there is none). */
static gboolean
job_state(
	AxisImport  *self,
	gint64       job,
	gchar      **state,
	gchar      **last_error,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *text = axis_import_int_text(job);
	const gchar *params[1];

	*state = NULL;
	*last_error = NULL;
	params[0] = text;
	if (!axis_db_pool_exec(self->pool, "SELECT state::text, last_error FROM job WHERE id = $1::bigint", 1, params,
	        &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0) {
		*state = g_strdup("gone");
		return TRUE;
	}
	*state = g_strdup(axis_db_result_get_text(result, 0, 0));
	if (!axis_db_result_is_null(result, 0, 1))
		*last_error = g_strdup(axis_db_result_get_text(result, 0, 1));
	return TRUE;
}

/* The checks as stored with the row: [{"n": 1, "ok": true, "t": "..."}]. */
static gchar *
checks_json(GPtrArray *checks)
{
	g_autoptr(JsonBuilder) b = json_builder_new();
	g_autoptr(JsonGenerator) gen = json_generator_new();
	g_autoptr(JsonNode) root = NULL;
	guint i;

	json_builder_begin_array(b);
	for (i = 0; checks != NULL && i < checks->len; i++) {
		const AxisDiscCheck *c = g_ptr_array_index(checks, i);

		json_builder_begin_object(b);
		json_builder_set_member_name(b, "n");
		json_builder_add_int_value(b, c->number);
		json_builder_set_member_name(b, "ok");
		json_builder_add_boolean_value(b, c->passed);
		json_builder_set_member_name(b, "t");
		json_builder_add_string_value(b, c->text);
		json_builder_end_object(b);
	}
	json_builder_end_array(b);
	root = json_builder_get_root(b);
	json_generator_set_root(gen, root);
	return json_generator_to_data(gen, NULL);
}

/* The folder that holds the disc folder (the assembled file goes there),
 * opened through @guard below the download: refused when the download is
 * the disc folder itself, since nothing may be written into it. */
static gint
open_beside(
	AxisVolumeGuard *guard,
	const gchar     *source_path,
	const gchar     *disc_stored,
	gchar          **beside_stored,
	GError         **error
){
	g_autofree gchar *parent = stored_parent(disc_stored);
	g_auto(GStrv) parts = NULL;
	gint top;
	gint fd;

	*beside_stored = NULL;
	if (disc_stored[0] == '\0') {
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_REFUSED, "The download is the disc folder "
			"itself: Axis puts the assembled file beside the disc folder, in the download, and never inside it. Put the "
			"disc folder in a folder of its own and retry the import.");
		return -1;
	}
	top = axis_volume_guard_open_dir(guard, source_path, error);
	if (top < 0)
		return -1;
	if (parent[0] == '\0') {
		*beside_stored = g_strdup("");
		return top;
	}
	parts = axis_import_stored_parts(parent);
	if (parts == NULL) {
		close(top);
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "The disc's folder is not a path "
			"Axis can read.");
		return -1;
	}
	fd = axis_import_open_below(top, parts, g_strv_length(parts), axis_volume_guard_get_dev(guard), error);
	close(top);
	if (fd >= 0)
		*beside_stored = g_steal_pointer(&parent);
	return fd;
}

/* The work area of @guard's volume, never made here. */
static gint
open_work(
	AxisVolumeGuard  *guard,
	gboolean          make,
	GError          **error
){
	if (make)
		return axis_volume_write_mkdir(guard, axis_volume_guard_get_fd(guard), AXIS_VOLUME_WORK_DIR, 0700, NULL, NULL,
			error);
	{
		gint fd = openat(axis_volume_guard_get_fd(guard), AXIS_VOLUME_WORK_DIR, O_RDONLY | O_DIRECTORY | O_NOFOLLOW |
			O_NOCTTY | O_CLOEXEC);

		if (fd < 0)
			g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno), "The work area cannot be opened: %s",
				g_strerror(errno));
		return fd;
	}
}

/* An assembled file that passed its checks, moved from the work area into
 * the download's folder beside its disc folder: its names are recorded
 * first, and a run taken up again finds it at whichever it has. */
static gboolean
place(
	AxisImport          *self,
	AxisImportDiscRow   *row,
	const AxisImportDisc *disc,
	gint64               source_volume_id,
	const gchar         *source_path,
	gboolean            *placed,
	gchar              **why,
	GError             **error
){
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autofree gchar *final = axis_import_disc_file_name(row->title);
	g_autofree gchar *temp = g_strdup_printf(AXIS_VOLUME_TEMP_PREFIX "%" G_GINT64_FORMAT, row->id);
	g_autofree gchar *beside = NULL;
	g_autofree gchar *final_stored = NULL;
	g_autofree gchar *id = axis_import_int_text(row->id);
	g_autofree gchar *ino_text = NULL;
	GError *local = NULL;
	struct stat st;
	guint64 ino = 0;
	gint dir = -1;
	gint work = -1;
	gboolean ok = FALSE;
	const gchar *params[4];

	*placed = FALSE;
	*why = NULL;
	guard = axis_volume_guard_acquire(self->storage, source_volume_id, AXIS_VOLUME_INTENT_WRITE, &local);
	if (guard == NULL) {
		*why = g_strdup_printf("The download's disk cannot be written now: %s", local->message);
		g_error_free(local);
		return TRUE;
	}
	dir = open_beside(guard, source_path, disc->stored, &beside, &local);
	if (dir < 0) {
		*why = g_strdup(local->message);
		g_error_free(local);
		return TRUE;
	}
	final_stored = stored_join(beside, final);

	/* Taken up again: where is it now? */
	if (row->placing_temp != NULL && row->output_inode > 0) {
		if (fstatat(dir, final, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode) &&
		    (gint64)st.st_ino == row->output_inode) {
			ino = (guint64)st.st_ino;
			goto recorded;
		}
		if (fstatat(dir, row->placing_temp, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode) &&
		    (gint64)st.st_ino == row->output_inode) {
			ino = (guint64)st.st_ino;
			goto publish;
		}
	}
	work = open_work(guard, FALSE, &local);
	if (work < 0 || fstatat(work, row->output, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode) ||
	    st.st_nlink != 1 || (gint64)st.st_size != row->output_size) {
		*why = g_strdup("The assembled file is not in the work area of the download's disk as its job left it (gone, "
			"changed, or not a plain file): it is assembled again when the import is retried.");
		g_clear_error(&local);
		goto out;
	}
	if (fstatat(dir, final, &st, AT_SYMLINK_NOFOLLOW) == 0) {
		g_autofree gchar *shown = axis_library_name_display(final_stored);

		*why = g_strdup_printf("%s is taken in the download already, by a file Axis did not put there: move it and "
			"retry the import.", shown);
		goto out;
	}
	if (fstatat(work, row->output, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode)) {
		*why = g_strdup("The assembled file went from the work area while it was being moved: it is assembled again "
			"when the import is retried.");
		goto out;
	}
	ino = (guint64)st.st_ino;
	ino_text = axis_import_int_text((gint64)ino);
	params[0] = id;
	params[1] = final_stored;
	params[2] = temp;
	params[3] = ino_text;
	if (!axis_db_pool_exec(self->pool, "UPDATE import_disc_title SET placing_name = $2, placing_temp = $3,"
	        " output_inode = $4::bigint, updated_at = now() WHERE id = $1::bigint", 4, params, NULL, error))
		goto fail;
	if (!axis_volume_write_adopt(guard, work, row->output, ino, dir, temp, &local)) {
		*why = g_strdup_printf("The assembled file could not be moved into the download's folder: %s", local->message);
		g_clear_error(&local);
		goto out;
	}
publish:
	if (!axis_volume_write_publish(guard, dir, temp, ino, final, &local)) {
		*why = g_strdup_printf("The assembled file could not be given its name in the download's folder (it waits "
			"there under %s): %s", temp, local->message);
		g_clear_error(&local);
		goto out;
	}
recorded:
	g_free(ino_text);
	ino_text = axis_import_int_text((gint64)ino);
	params[0] = id;
	params[1] = final_stored;
	params[2] = ino_text;
	if (!axis_db_pool_exec(self->pool, "UPDATE import_disc_title SET state = 'placed', placed_name = $2,"
	        " placed_inode = $3::bigint, placing_name = NULL, placing_temp = NULL, updated_at = now() WHERE id = $1::bigint",
	        3, params, NULL, error))
		goto fail;
	*placed = TRUE;
out:
	ok = TRUE;
fail:
	if (work >= 0)
		close(work);
	if (dir >= 0)
		close(dir);
	if (guard != NULL)
		axis_volume_guard_release(g_steal_pointer(&guard));
	return ok;
}

/* Removes a failed title's output from the work area (what cannot be
 * removed now is the tidy job's: it is no longer accounted for). */
static void
drop_output(
	AxisImport              *self,
	const AxisImportDiscRow *row
){
	g_autoptr(AxisVolumeGuard) guard = NULL;
	GError *local = NULL;
	gint work;

	if (row->output == NULL || row->volume_id <= 0)
		return;
	guard = axis_volume_guard_acquire(self->storage, row->volume_id, AXIS_VOLUME_INTENT_WRITE, NULL);
	if (guard == NULL)
		return;
	work = open_work(guard, FALSE, NULL);
	if (work >= 0) {
		if (!axis_volume_write_unlink_work(guard, work, row->output, 0, NULL, &local)) {
			g_debug("import: a failed DVD title's output stays in the work area: %s", local->message);
			g_clear_error(&local);
		}
		close(work);
	}
	axis_volume_guard_release(g_steal_pointer(&guard));
}

/* An assembled title judged: placed, or failed with the check that did not
 * pass. */
static gboolean
conclude(
	AxisImport           *self,
	const AxisImportDisc *disc,
	AxisImportDiscRow    *row,
	gint64                source_volume_id,
	const gchar          *source_path,
	AxisImportDiscStep   *step,
	const gchar         **code,
	gchar               **text,
	GError              **error
){
	g_autoptr(AxisDiscPlan) plan = NULL;
	g_autoptr(AxisDiscEvidence) evidence = NULL;
	g_autoptr(GPtrArray) checks = NULL;
	g_autofree gchar *problem = NULL;
	g_autofree gchar *stored = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *id = axis_import_int_text(row->id);
	gboolean passed;
	gboolean placed = FALSE;
	const gchar *params[2];
	guint i;

	if (row->plan != NULL)
		plan = axis_disc_plan_parse(row->plan, strlen(row->plan), &problem);
	if (plan != NULL && row->evidence != NULL)
		evidence = axis_disc_evidence_parse(row->evidence, strlen(row->evidence), &problem);
	if (plan == NULL || evidence == NULL) {
		g_autofree gchar *reason = g_strdup_printf("What was measured of the assembled title cannot be read (%s): it is "
			"assembled again when the import is retried.", problem != NULL ? problem : "nothing kept");

		drop_output(self, row);
		if (!row_fail(self, row, reason, NULL, error))
			return FALSE;
		*step = AXIS_IMPORT_DISC_BLOCKED;
		*code = "disc_check";
		*text = g_steal_pointer(&reason);
		return TRUE;
	}
	passed = axis_disc_judge(plan, evidence, &checks);
	stored = checks_json(checks);
	params[0] = id;
	params[1] = stored;
	if (!axis_db_pool_exec(self->pool, "UPDATE import_disc_title SET checks = $2::jsonb, updated_at = now()"
	        " WHERE id = $1::bigint", 2, params, NULL, error))
		return FALSE;
	if (!passed) {
		g_autofree gchar *reason = NULL;

		for (i = 0; i < checks->len && reason == NULL; i++) {
			const AxisDiscCheck *c = g_ptr_array_index(checks, i);

			if (!c->passed)
				reason = g_strdup_printf("The assembled DVD title %u failed check %u: %s Nothing was imported; the disc "
					"folder is as it was.", row->title, c->number, c->text);
		}
		drop_output(self, row);
		if (!row_fail(self, row, reason, stored, error))
			return FALSE;
		*step = AXIS_IMPORT_DISC_BLOCKED;
		*code = "disc_check";
		*text = g_steal_pointer(&reason);
		return TRUE;
	}
	if (!place(self, row, disc, source_volume_id, source_path, &placed, &why, error))
		return FALSE;
	if (!placed && why == NULL)
		why = g_strdup("The assembled file could not be moved into the download's folder.");
	if (!placed) {
		if (!row_fail(self, row, why, NULL, error))
			return FALSE;
		*step = AXIS_IMPORT_DISC_BLOCKED;
		*code = "disc_place";
		*text = g_steal_pointer(&why);
		return TRUE;
	}
	*step = AXIS_IMPORT_DISC_PLACED;
	*text = g_strdup_printf("DVD title %u was assembled into one file, passed its %u checks, and is in the download's "
		"folder: the import goes on with it.", row->title, checks->len);
	return row_reload(self, row, error);
}

gboolean
axis_import_disc_advance(
	AxisImport           *self,
	gint64                import_id,
	const AxisImportDisc *disc,
	AxisImportDiscRow    *row,
	gint64                source_volume_id,
	const gchar          *source_path,
	AxisImportDiscStep   *step,
	const gchar         **code,
	gchar               **text,
	GError              **error
){
	*step = AXIS_IMPORT_DISC_BLOCKED;
	*code = NULL;
	*text = NULL;
	(void)import_id;

	if (g_strcmp0(row->state, "failed") == 0) {
		*code = "disc_failed";
		*text = g_strdup_printf("%s Retry the import to assemble it again.", row->reason != NULL ? row->reason :
			"Assembling the DVD title failed.");
		return TRUE;
	}
	if (g_strcmp0(row->state, "queued") == 0) {
		g_autofree gchar *state = NULL;
		g_autofree gchar *last_error = NULL;

		if (!job_state(self, row->job_id, &state, &last_error, error))
			return FALSE;
		if (g_strcmp0(state, "queued") == 0 || g_strcmp0(state, "running") == 0) {
			*step = AXIS_IMPORT_DISC_WAIT;
			*code = "disc_assembling";
			*text = g_strdup_printf("DVD title %u is being assembled into one file %s; the import goes on when its "
				"checks have passed.", row->title, g_strcmp0(row->where_run, "server") == 0 ? "on this server" :
				"on a worker");
			return TRUE;
		}
		/* Its job ended and left nothing (the result would have made the row
		 * assembled): a failure. */
		if (!row_reload(self, row, error))
			return FALSE;
		if (g_strcmp0(row->state, "queued") == 0) {
			g_autofree gchar *reason = g_strdup_printf("Assembling DVD title %u failed: %s", row->title,
				last_error != NULL ? last_error : "its job ended without a result.");

			drop_output(self, row);
			if (!row_fail(self, row, reason, NULL, error))
				return FALSE;
			*code = "disc_failed";
			*text = g_strdup_printf("%s Retry the import to assemble it again.", reason);
			return TRUE;
		}
	}
	if (g_strcmp0(row->state, "assembled") == 0)
		return conclude(self, disc, row, source_volume_id, source_path, step, code, text, error);
	if (g_strcmp0(row->state, "placed") == 0) {
		/* Placed, but the import did not find it in the download (it was
		 * moved or deleted since): assembled again. */
		g_autofree gchar *id = axis_import_int_text(row->id);
		const gchar *params[1];

		params[0] = id;
		if (!axis_db_pool_exec(self->pool, "UPDATE import_disc_title SET state = 'wanted', placed_name = NULL,"
		        " placed_inode = NULL, updated_at = now() WHERE id = $1::bigint", 1, params, NULL, error) ||
		    !row_reload(self, row, error))
			return FALSE;
	}

	/* Wanted: to a worker, or here, or blocked. */
	{
		const AxisDiscTitle *title = axis_import_disc_title(disc, row->title);
		g_autoptr(AxisDiscPlan) plan = NULL;
		g_autofree gchar *uuid = NULL;
		g_autofree gchar *name = NULL;
		AxisConversionChecksWhere where = checks_where(self);
		gint64 workers = 0;

		if (title == NULL || disc->disc == NULL) {
			*code = "disc_title_refused";
			*text = g_strdup_printf("The disc has no title %u that can be read any more.", row->title);
			return TRUE;
		}
		plan = axis_disc_plan_for(disc->disc, title, 0);
		if (plan == NULL) {
			*code = "disc_title_refused";
			*text = g_strdup_printf("DVD title %u cannot be assembled: %s", row->title, title->refusal != NULL ?
				title->refusal : "its title set's VOB files are not in the folder.");
			return TRUE;
		}
		if (!volume_uuid(self, source_volume_id, &uuid, error) || !able_workers(self, source_volume_id, &workers, error))
			return FALSE;
		name = volume_name(self, source_volume_id);
		if (uuid != NULL && workers > 0) {
			g_autoptr(AxisVolumeGuard) guard = NULL;
			GError *local = NULL;
			gint work = -1;

			/* A worker opens the work area and never makes it (as for a
			 * conversion): it is made here first. */
			guard = axis_volume_guard_acquire(self->storage, source_volume_id, AXIS_VOLUME_INTENT_WRITE, &local);
			if (guard != NULL)
				work = open_work(guard, TRUE, &local);
			if (work < 0) {
				*code = "disc_place";
				*text = g_strdup_printf("DVD title %u is to be assembled on a worker, and the work area of the "
					"download's disk (%s) cannot be made: %s", row->title, name, local != NULL ? local->message : "?");
				g_clear_error(&local);
				return TRUE;
			}
			close(work);
			if (!dispatch(self, row, plan, source_volume_id, uuid, TRUE, error))
				return FALSE;
		} else if (row->here && where != AXIS_CONVERSION_CHECKS_WORKER_ONLY) {
			if (!dispatch(self, row, plan, source_volume_id, uuid, FALSE, error))
				return FALSE;
		} else {
			*code = "disc_no_worker";
			*text = where == AXIS_CONVERSION_CHECKS_WORKER_ONLY ?
				g_strdup_printf("DVD title %u is to be assembled into one file, and no worker can read the disk this "
					"download is on (%s). Mount that disk on a worker (it proves it by its marker, as it proves library "
					"disks) and retry the import. This server does no heavy work (Settings, \"Where converted files "
					"are checked\").", row->title, name) :
				g_strdup_printf("DVD title %u is to be assembled into one file, and no worker can read the disk this "
					"download is on (%s). Mount that disk on a worker (it proves it by its marker, as it proves library "
					"disks) and retry the import, or assemble it on this server: about a minute of reading and writing "
					"for each gigabyte, and a full decode of the title to check it.", row->title, name);
			return TRUE;
		}
		*step = AXIS_IMPORT_DISC_WAIT;
		*code = "disc_assembling";
		*text = g_strdup_printf("DVD title %u is being assembled into one file %s; the import goes on when its checks "
			"have passed.", row->title, g_strcmp0(row->where_run, "server") == 0 ? "on this server" : "on a worker");
		return TRUE;
	}
}

/* ── The job on this server (import.disc) ───────────────────────── */

static void
disc_progress(
	gdouble      fraction,
	const gchar *message,
	gpointer     data
){
	AxisJobContext *context = data;

	if (context != NULL)
		axis_job_context_set_progress(context, fraction, message);
}

gboolean
axis_import_disc_run_here(
	AxisImport      *self,
	gint64           row_id,
	AxisJobContext  *context,
	GError         **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(AxisDiscPlan) plan = NULL;
	g_autoptr(AxisDiscEvidence) evidence = NULL;
	g_autofree gchar *id = axis_import_int_text(row_id);
	g_autofree gchar *problem = NULL;
	g_autofree gchar *failure = NULL;
	g_autofree gchar *ffmpeg = NULL;
	g_autofree gchar *ffprobe = NULL;
	g_autofree gchar *scratch = NULL;
	g_autofree gchar *source_path = NULL;
	g_autofree gchar *folder = NULL;
	g_autofree gchar *output = NULL;
	gint parts[AXIS_DISC_MAX_PARTS];
	const gchar *params[4];
	GError *local = NULL;
	AxisDiscTools tools;
	gint64 import_id = 0;
	gint64 volume_id = 0;
	guint n_parts = 0;
	gint top = -1;
	gint dir = -1;
	gint work = -1;
	gint out = -1;
	gint in = -1;
	guint i;

	for (i = 0; i < AXIS_DISC_MAX_PARTS; i++)
		parts[i] = -1;
	params[0] = id;
	if (!axis_db_pool_exec(self->pool, "SELECT t.import_id, t.volume_id, t.folder, t.output, t.plan::text,"
	        " i.source_path, t.state, t.where_run FROM import_disc_title t JOIN import i ON i.id = t.import_id"
	        " WHERE t.id = $1::bigint", 1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	if (g_strcmp0(axis_db_result_get_text(result, 0, 6), "queued") != 0 ||
	    g_strcmp0(axis_db_result_get_text(result, 0, 7), "server") != 0)
		return TRUE;
	import_id = int_at(result, 0, 0);
	volume_id = int_at(result, 0, 1);
	folder = text_at(result, 0, 2);
	output = text_at(result, 0, 3);
	source_path = text_at(result, 0, 5);
	plan = axis_disc_plan_parse(axis_db_result_get_text(result, 0, 4), strlen(axis_db_result_get_text(result, 0, 4)),
		&problem);
	if (plan == NULL || output == NULL || !axis_disc_output_name_valid(output)) {
		failure = g_strdup_printf("the title's plan cannot be read: %s", problem != NULL ? problem : "no plan");
		goto done;
	}
	ffmpeg = tool_path(self, AXIS_CONVERSION_SETTING_FFMPEG, "ffmpeg");
	ffprobe = tool_path(self, AXIS_CONVERSION_SETTING_FFPROBE, "ffprobe");
	if (ffmpeg == NULL || ffprobe == NULL) {
		failure = g_strdup("ffmpeg or ffprobe is not installed on this server (Settings, \"ffmpeg for checking converted "
			"files\")");
		goto done;
	}
	guard = axis_volume_guard_acquire(self->storage, volume_id, AXIS_VOLUME_INTENT_WRITE, &local);
	if (guard == NULL) {
		failure = g_strdup_printf("the download's disk cannot be written now: %s", local->message);
		goto done;
	}
	top = axis_volume_guard_open_dir(guard, source_path, &local);
	if (top < 0) {
		failure = g_strdup_printf("the download cannot be opened: %s", local->message);
		goto done;
	}
	if (folder[0] != '\0') {
		g_auto(GStrv) dirs = axis_import_stored_parts(folder);

		dir = dirs != NULL ? axis_import_open_below(top, dirs, g_strv_length(dirs), axis_volume_guard_get_dev(guard),
			&local) : -1;
		if (dir < 0) {
			failure = g_strdup_printf("the disc's folder cannot be opened: %s", local != NULL ? local->message :
				"not a path Axis can read");
			goto done;
		}
	} else {
		dir = dup(top);
	}
	for (i = 0; i < plan->parts->len; i++) {
		const AxisDiscPart *part = g_ptr_array_index(plan->parts, i);
		struct stat st;

		parts[i] = openat(dir, part->name, O_RDONLY | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC);
		n_parts = i + 1;
		if (parts[i] < 0 || fstat(parts[i], &st) != 0 || !S_ISREG(st.st_mode) || (guint64)st.st_size != part->size ||
		    (guint64)st.st_ino != part->inode || (gint64)st.st_mtim.tv_sec != part->mtime_sec ||
		    (gint)st.st_mtim.tv_nsec != part->mtime_nsec) {
			failure = g_strdup_printf("the disc's part %s is not the file Axis read (gone, or changed since)", part->name);
			goto done;
		}
	}
	work = open_work(guard, TRUE, &local);
	if (work < 0) {
		failure = g_strdup_printf("the work area cannot be made: %s", local->message);
		goto done;
	}
	out = axis_volume_write_work_create(guard, work, output, &local);
	if (out < 0) {
		failure = g_strdup_printf("the output cannot be made in the work area: %s", local->message);
		goto done;
	}
	scratch = g_dir_make_tmp("axis-disc-XXXXXX", &local);
	if (scratch == NULL) {
		failure = g_strdup_printf("no scratch directory: %s", local->message);
		goto done;
	}
	{
		const gchar *ffmpeg_argv[2] = { ffmpeg, NULL };
		const gchar *ffprobe_argv[2] = { ffprobe, NULL };

		memset(&tools, 0, sizeof(tools));
		tools.ffmpeg = ffmpeg_argv;
		tools.ffprobe = ffprobe_argv;
		tools.scratch = scratch;
		tools.threads = self->settings != NULL && axis_settings_lookup(self->settings,
			AXIS_CONVERSION_SETTING_CHECK_THREADS, NULL) != NULL ?
			(guint)axis_settings_get_integer(self->settings, AXIS_CONVERSION_SETTING_CHECK_THREADS) : 2;
		tools.cancellable = context != NULL ? axis_job_context_get_cancellable(context) : NULL;
		tools.progress = disc_progress;
		tools.progress_data = context;
		evidence = axis_disc_evidence_new();
		axis_disc_assemble(&tools, plan, dir, parts, n_parts, out, axis_disc_tool_has_dvdvideo(tools.ffmpeg), evidence);
		if (fsync(out) != 0 && evidence->assemble.status == AXIS_PROBE_RUN_OK) {
			failure = g_strdup_printf("the output cannot be flushed to the disk: %s", g_strerror(errno));
			goto done;
		}
		close(out);
		out = -1;
		if (evidence->assemble.status == AXIS_PROBE_RUN_CANCELLED) {
			failure = g_strdup("the assembly was stopped");
			goto done;
		}
		in = openat(work, output, O_RDONLY | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC);
		if (in < 0) {
			failure = g_strdup_printf("the output cannot be read back: %s", g_strerror(errno));
			goto done;
		}
		if (evidence->assemble.status == AXIS_PROBE_RUN_OK) {
			axis_disc_measure(&tools, plan, in, evidence);
		} else {
			struct stat st;

			if (fstat(in, &st) == 0)
				evidence->output_size = (gint64)st.st_size;
		}
	}
	{
		g_autofree gchar *json = axis_disc_evidence_to_json(evidence);
		g_autofree gchar *size = axis_import_int_text(evidence->output_size);
		AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
		gboolean ok;

		if (conn == NULL)
			goto fail;
		params[0] = id;
		params[1] = json;
		params[2] = size;
		ok = axis_db_conn_begin(conn, error) &&
			axis_db_conn_exec(conn, "UPDATE import_disc_title SET state = 'assembled', evidence = $2::jsonb,"
			" output_size = $3::bigint, worker = NULL, updated_at = now() WHERE id = $1::bigint AND state = 'queued'", 3,
			params, NULL, error) &&
			axis_import_enqueue(conn, import_id, 10, error) &&
			axis_db_conn_commit(conn, error);
		axis_db_conn_rollback(conn, NULL);
		axis_db_pool_release(self->pool, conn);
		if (!ok)
			goto fail;
	}
	goto cleanup;

done:
	/* A failure is the title's: recorded, its output removed, and the
	 * import told. */
	if (out >= 0) {
		close(out);
		out = -1;
	}
	if (work >= 0 && guard != NULL && output != NULL)
		(void)axis_volume_write_unlink_work(guard, work, output, 0, NULL, NULL);
	{
		g_autofree gchar *reason = g_strdup_printf("Assembling the DVD title on this server failed: %s.", failure);
		AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
		gboolean ok;

		g_clear_error(&local);
		if (conn == NULL)
			goto fail;
		params[0] = id;
		params[1] = reason;
		ok = axis_db_conn_begin(conn, error) &&
			axis_db_conn_exec(conn, "UPDATE import_disc_title SET state = 'failed', reason = $2, updated_at = now()"
			" WHERE id = $1::bigint AND state = 'queued'", 2, params, NULL, error) &&
			axis_import_enqueue(conn, import_id, 10, error) &&
			axis_db_conn_commit(conn, error);
		axis_db_conn_rollback(conn, NULL);
		axis_db_pool_release(self->pool, conn);
		if (!ok)
			goto fail;
	}
cleanup:
	if (scratch != NULL) {
		g_autofree gchar *chapters = g_build_filename(scratch, "chapters.txt", NULL);

		(void)g_unlink(chapters);
		(void)g_rmdir(scratch);
	}
	for (i = 0; i < n_parts; i++) {
		if (parts[i] >= 0)
			close(parts[i]);
	}
	if (in >= 0)
		close(in);
	if (out >= 0)
		close(out);
	if (work >= 0)
		close(work);
	if (dir >= 0)
		close(dir);
	if (top >= 0)
		close(top);
	g_clear_error(&local);
	if (guard != NULL)
		axis_volume_guard_release(g_steal_pointer(&guard));
	return TRUE;

fail:
	if (scratch != NULL)
		(void)g_rmdir(scratch);
	for (i = 0; i < n_parts; i++) {
		if (parts[i] >= 0)
			close(parts[i]);
	}
	if (in >= 0)
		close(in);
	if (out >= 0)
		close(out);
	if (work >= 0)
		close(work);
	if (dir >= 0)
		close(dir);
	if (top >= 0)
		close(top);
	g_clear_error(&local);
	if (guard != NULL)
		axis_volume_guard_release(g_steal_pointer(&guard));
	return FALSE;
}

/* ── On a worker (disc.assemble, through the worker API) ────────── */

static gboolean
worker_describe(
	gpointer             data,
	AxisDbConn          *conn,
	const AxisJobClaim  *claim,
	const gchar         *worker,
	AxisDiscWork       **work,
	gchar              **why_not,
	gboolean            *permanent,
	GError             **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(JsonParser) parser = json_parser_new();
	g_autoptr(AxisDiscWork) out = NULL;
	g_autofree gchar *id = NULL;
	g_autofree gchar *job = axis_import_int_text(claim->id);
	g_autofree gchar *problem = NULL;
	const gchar *params[2];
	JsonNode *root;
	gint64 row = 0;

	(void)data;
	*work = NULL;
	*permanent = TRUE;
	if (claim->payload != NULL && json_parser_load_from_data(parser, claim->payload, -1, NULL) &&
	    (root = json_parser_get_root(parser)) != NULL && JSON_NODE_HOLDS_OBJECT(root))
		row = json_object_get_int_member_with_default(json_node_get_object(root), "disc_title", 0);
	if (row <= 0) {
		*why_not = g_strdup("the job names no DVD title");
		return TRUE;
	}
	id = axis_import_int_text(row);
	params[0] = id;
	params[1] = job;
	if (!axis_db_conn_exec(conn, "SELECT v.uuid::text, i.source_path, t.folder, t.output, t.plan::text"
	        " FROM import_disc_title t JOIN import i ON i.id = t.import_id JOIN volume v ON v.id = t.volume_id"
	        " WHERE t.id = $1::bigint AND t.state = 'queued' AND t.where_run = 'worker' AND t.job_id = $2::bigint", 2,
	        params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0) {
		*why_not = g_strdup("the DVD title is no longer waiting for this job");
		return TRUE;
	}
	out = g_new0(AxisDiscWork, 1);
	out->volume = g_strdup(axis_db_result_get_text(result, 0, 0));
	out->root = g_strdup(axis_db_result_get_text(result, 0, 1));
	out->folder = g_strdup(axis_db_result_get_text(result, 0, 2));
	out->output = g_strdup(axis_db_result_get_text(result, 0, 3));
	out->plan = axis_disc_plan_parse(axis_db_result_get_text(result, 0, 4), strlen(axis_db_result_get_text(result, 0, 4)),
		&problem);
	if (out->plan == NULL || !axis_disc_work_check(out, &problem)) {
		*why_not = g_strdup_printf("the DVD title's work cannot be described: %s", problem != NULL ? problem : "?");
		return TRUE;
	}
	params[1] = worker;
	if (!axis_db_conn_exec(conn, "UPDATE import_disc_title SET worker = $2, updated_at = now() WHERE id = $1::bigint", 2,
	        params, NULL, error))
		return FALSE;
	*work = g_steal_pointer(&out);
	return TRUE;
}

static gboolean
worker_assembled(
	gpointer               data,
	AxisDbConn            *conn,
	gint64                 job,
	const AxisDiscResult  *result,
	const gchar           *worker,
	GError               **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *job_text = axis_import_int_text(job);
	g_autofree gchar *json = NULL;
	g_autofree gchar *size = NULL;
	const gchar *params[5];
	gint64 import_id = 0;

	(void)data;
	params[0] = job_text;
	if (!axis_db_conn_exec(conn, "SELECT id, import_id, output FROM import_disc_title WHERE job_id = $1::bigint"
	        " AND state = 'queued' AND where_run = 'worker' FOR UPDATE", 1, params, &rows, error))
		return FALSE;
	/* Nothing waits for it any more: the result is let go (the output is a
	 * leftover the tidy job removes). */
	if (axis_db_result_get_n_rows(rows) == 0)
		return TRUE;
	if (g_strcmp0(axis_db_result_get_text(rows, 0, 2), result->output) != 0) {
		g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_INVALID, "the result names another output than the "
			"job's");
		return FALSE;
	}
	axis_db_result_get_int64(rows, 0, 1, &import_id);
	json = axis_disc_evidence_to_json(result->evidence);
	size = axis_import_int_text(result->output_size);
	params[0] = axis_db_result_get_text(rows, 0, 0);
	params[1] = json;
	params[2] = size;
	params[3] = worker;
	if (!axis_db_conn_exec(conn, "UPDATE import_disc_title SET state = 'assembled', evidence = $2::jsonb,"
	        " output_size = $3::bigint, worker = $4, updated_at = now() WHERE id = $1::bigint", 4, params, NULL, error))
		return FALSE;
	return axis_import_enqueue(conn, import_id, 10, error);
}

const AxisWorkerDiscHooks *
axis_import_disc_worker_hooks(void)
{
	static const AxisWorkerDiscHooks hooks = { worker_describe, worker_assembled };

	return &hooks;
}

/* ── What a person does ─────────────────────────────────────────── */

gboolean
axis_import_disc_here_allowed(AxisImport *self)
{
	return checks_where(self) != AXIS_CONVERSION_CHECKS_WORKER_ONLY;
}

/* The DVD folder @folder of the import's stored discs, as JSON. */
static JsonObject *
stored_disc(
	const gchar *discs,
	const gchar *folder,
	JsonParser  *parser
){
	JsonNode *root;
	JsonArray *list;
	guint i;

	if (discs == NULL || !json_parser_load_from_data(parser, discs, -1, NULL))
		return NULL;
	root = json_parser_get_root(parser);
	if (root == NULL || !JSON_NODE_HOLDS_ARRAY(root))
		return NULL;
	list = json_node_get_array(root);
	for (i = 0; i < json_array_get_length(list); i++) {
		JsonObject *d = json_array_get_object_element(list, i);

		if (d != NULL && g_strcmp0(json_object_get_string_member_with_default(d, "kind", ""), "dvd") == 0 &&
		    g_strcmp0(json_object_get_string_member_with_default(d, "folder", NULL), folder) == 0)
			return d;
	}
	return NULL;
}

/* Whether the stored disc has title @number that can be assembled; *@why
 * when not. */
static gboolean
stored_title_ok(
	JsonObject   *disc,
	guint         number,
	const gchar **why
){
	JsonArray *titles = json_object_has_member(disc, "titles") ? json_object_get_array_member(disc, "titles") : NULL;
	guint i;

	*why = "The disc has no such title.";
	for (i = 0; titles != NULL && i < json_array_get_length(titles); i++) {
		JsonObject *t = json_array_get_object_element(titles, i);

		if (t == NULL || json_object_get_int_member_with_default(t, "number", 0) != (gint64)number)
			continue;
		if (json_object_has_member(t, "refusal") && !json_object_get_null_member(t, "refusal")) {
			*why = "That title cannot be assembled: its line on the page says why.";
			return FALSE;
		}
		return TRUE;
	}
	return FALSE;
}

static gboolean
refused(
	GError     **error,
	const gchar *text
){
	g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_REFUSED, text);
	return FALSE;
}

gboolean
axis_import_disc_choose(
	AxisImport   *self,
	gint64        import_id,
	const gchar  *folder,
	const guint  *titles,
	guint         n_titles,
	const gchar  *user,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) busy = NULL;
	g_autoptr(JsonParser) parser = json_parser_new();
	g_autofree gchar *id = axis_import_int_text(import_id);
	g_autoptr(GString) list = g_string_new(NULL);
	const AxisImportOwner *owner;
	JsonObject *disc;
	const gchar *params[4];
	const gchar *why = NULL;
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	g_return_val_if_fail(self != NULL && folder != NULL && user != NULL, FALSE);

	if (n_titles == 0 || n_titles > AXIS_DISC_MAX_TITLES)
		return refused(error, "Choose a title.");
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = id;
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "SELECT state, module, discs::text FROM import WHERE id = $1::bigint FOR UPDATE", 1,
		params, &row, error);
	if (!ok)
		goto out;
	if (axis_db_result_get_n_rows(row) == 0) {
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_NOT_FOUND, "There is no such import.");
		ok = FALSE;
		goto out;
	}
	if (g_strcmp0(axis_db_result_get_text(row, 0, 0), "blocked") != 0 &&
	    g_strcmp0(axis_db_result_get_text(row, 0, 0), "waiting") != 0) {
		ok = refused(error, "Only an import that waits or is blocked can be given a DVD title.");
		goto out;
	}
	owner = axis_import_find_owner(self, axis_db_result_get_text(row, 0, 1));
	disc = stored_disc(axis_db_result_is_null(row, 0, 2) ? NULL : axis_db_result_get_text(row, 0, 2), folder, parser);
	if (disc == NULL) {
		ok = refused(error, "That is not a DVD folder of this import's download.");
		goto out;
	}
	/* A movie is one title. */
	if (n_titles > 1 && (owner == NULL || owner->info->match == NULL)) {
		ok = refused(error, "A movie is one title: choose one.");
		goto out;
	}
	for (i = 0; i < n_titles; i++) {
		if (!stored_title_ok(disc, titles[i], &why)) {
			ok = refused(error, why);
			goto out;
		}
	}
	ok = axis_db_conn_exec(conn, "SELECT 1 FROM import_disc_title WHERE import_id = $1::bigint"
		" AND state IN ('queued', 'assembled')", 1, params, &busy, error);
	if (!ok)
		goto out;
	if (axis_db_result_get_n_rows(busy) > 0) {
		ok = refused(error, "A title of this disc is being assembled now: wait for it, or dismiss the import.");
		goto out;
	}
	/* A movie's choice replaces the earlier one (what was placed stays in
	 * the download, and is a video of it like any other). */
	if (owner == NULL || owner->info->match == NULL)
		ok = axis_db_conn_exec(conn, "DELETE FROM import_disc_title WHERE import_id = $1::bigint"
			" AND state IN ('wanted', 'failed')", 1, params, NULL, error);
	for (i = 0; ok && i < n_titles; i++) {
		g_autofree gchar *title = axis_import_int_text(titles[i]);

		params[1] = folder;
		params[2] = title;
		params[3] = user;
		ok = axis_db_conn_exec(conn, "INSERT INTO import_disc_title (import_id, folder, title, chosen_by)"
			" VALUES ($1::bigint, $2, $3::integer, $4) ON CONFLICT (import_id, folder, title) DO UPDATE SET"
			" chosen_by = EXCLUDED.chosen_by, state = CASE WHEN import_disc_title.state = 'failed' THEN 'wanted'"
			" ELSE import_disc_title.state END, reason = NULL, updated_at = now()", 4, params, NULL, error);
		g_string_append_printf(list, "%s%u", i == 0 ? "" : ", ", titles[i]);
	}
	ok = ok && axis_db_conn_exec(conn, "UPDATE import SET state = 'waiting', reason = NULL, reason_text = NULL,"
		" blockers = '[]', attempts = 0, retry_after = NULL, updated_at = now() WHERE id = $1::bigint", 1, params, NULL,
		error);
	if (ok) {
		g_autofree gchar *shown = axis_library_name_display(folder);
		g_autofree gchar *text = g_strdup_printf("Chose DVD title%s %s of %s to assemble into %s.", n_titles == 1 ? "" :
			"s", list->str, shown[0] != '\0' ? shown : "the download", n_titles == 1 ? "one file" : "one file each");

		ok = axis_import_action_record(conn, import_id, "disc_title", user, text, error);
	}
	ok = ok && axis_import_enqueue(conn, import_id, 10, error) && axis_db_conn_commit(conn, error);
out:
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_import_disc_here(
	AxisImport   *self,
	gint64        import_id,
	const gchar  *user,
	GError      **error
){
	g_autoptr(AxisDbResult) set = NULL;
	g_autofree gchar *id = axis_import_int_text(import_id);
	const gchar *params[1];
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && user != NULL, FALSE);

	if (!axis_import_disc_here_allowed(self))
		return refused(error, "This server does no heavy work (Settings, \"Where converted files are checked\" is "
			"\"Only on a worker\"): mount the download's disk on a worker instead.");
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = id;
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "UPDATE import_disc_title SET here = true, updated_at = now() WHERE import_id = $1::bigint"
		" AND state = 'wanted' RETURNING id", 1, params, &set, error);
	if (ok && axis_db_result_get_n_rows(set) == 0)
		ok = refused(error, "Nothing of this import waits to be assembled.");
	ok = ok && axis_db_conn_exec(conn, "UPDATE import SET state = 'waiting', reason = NULL, reason_text = NULL,"
		" blockers = '[]', attempts = 0, retry_after = NULL, updated_at = now() WHERE id = $1::bigint"
		" AND state IN ('waiting', 'blocked')", 1, params, NULL, error) &&
		axis_import_action_record(conn, import_id, "disc_here", user, "Asked for the DVD title to be assembled on this "
		"server.", error) &&
		axis_import_enqueue(conn, import_id, 10, error) &&
		axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}
