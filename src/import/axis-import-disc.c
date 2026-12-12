/*
 * axis-import-disc.c - DVD disc folders in a download: recognised, their
 * titles listed, the one that is the film (or those a person chose)
 * assembled into one file each, checked, and put beside the disc folder for
 * the import to take (dvd-disc-folders)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The disc folder itself is never changed.  A title is assembled by a job:
 * on a worker that has proved the download's disk (disc.assemble, through
 * the worker API), or, with no such worker and convert.checks_where not
 * worker_only, on this server with no click (import.disc, on the conversions'
 * queue).  Either way its output is made in the work area of the download's
 * disk (disc-<row>-<attempt>.tmp).  A worker's measurements are its word
 * only: the title waits (checking) for this server's check
 * (import.disc.check), which binds the file it reads there to the worker's
 * digests and measures it itself (ffprobe; the decode where
 * convert.checks_where says).  This server judges its measurements
 * (disc/axis-disc-assemble.h, axis_disc_judge()), and only a file that
 * passed every check, as it was checked, is moved, by the volume write
 * layer, into the folder that holds the disc folder, as "DVD title NN from
 * import I (assembled by Axis, R).mkv" (never over a file): from there the
 * import takes it as it takes any video of a download, and removes it with
 * the download as it removes any imported download's files.  Its names are
 * recorded before the move, so a run that dies in the middle finds the file
 * again (placing_*).  When the download is the disc folder itself, there is
 * no folder that holds it in the download: the checked file stays in the
 * work area, renamed to disc-<row>-<attempt>.mkv there, and the import takes
 * it from there (disc-download-is-the-disc; axis_import_disc_work_file()).
 * An import dismissed, assigned elsewhere or whose download is deleted stops
 * its titles (axis_import_disc_stop()).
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
#include <sys/statvfs.h>
#include <unistd.h>

#include <glib/gstdio.h>
#include <json-glib/json-glib.h>

#include "api/axis-worker-proto.h"
#include "disc/axis-disc-assemble.h"
#include "jobs/axis-job-error.h"
#include "jobs/axis-job-lifecycle.h"
#include "library/axis-library-name.h"
#include "storage/axis-file-check.h"
#include "storage/axis-storage-error.h"
#include "storage/axis-volume-write.h"
#include "transcode/axis-conversion.h"

/* A worker counts for a download's disk when it proved it, is connected
 * now (heard from within this, as the conversions count one), is not held
 * paused, and listed disc.assemble in its last claim. */
#define WORKER_SEEN_S        AXIS_CONVERSION_WORKER_SEEN_S
/* How long a title handed to the workers may wait unclaimed while no such
 * worker is connected, before the import is blocked saying so. */
#define UNCLAIMED_S          (30 * 60)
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
	g_free(row->worker_evidence);
	g_free(row->output_sample);
	g_free(row->output_digest);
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
axis_import_disc_file_name(
	gint64 import_id,
	guint  title,
	gint64 row_id,
	guint  other
){
	g_autofree gchar *again = other >= 2 ? g_strdup_printf(" %u", other) : g_strdup("");

	return g_strdup_printf("DVD title %02u from import %" G_GINT64_FORMAT " (assembled by Axis, %" G_GINT64_FORMAT
		")%s.mkv", title, import_id, row_id, again);
}

/* Takes @word off the front of *@at. */
static gboolean
eat(
	const gchar **at,
	const gchar  *word
){
	gsize n = strlen(word);

	if (strncmp(*at, word, n) != 0)
		return FALSE;
	*at += n;
	return TRUE;
}

/* Takes a number (no leading zero unless @digits fixes its length) off the
 * front of *@at. */
static gboolean
eat_number(
	const gchar **at,
	guint         digits,
	gint64       *value
){
	const gchar *p = *at;
	gint64 v = 0;
	guint n = 0;

	while (g_ascii_isdigit(*p) && n < 19) {
		v = v * 10 + (*p - '0');
		p++;
		n++;
	}
	if (n == 0 || g_ascii_isdigit(*p) || (digits != 0 && n != digits) || (digits == 0 && **at == '0'))
		return FALSE;
	*at = p;
	if (value != NULL)
		*value = v;
	return TRUE;
}

gboolean
axis_import_disc_file_name_parse(
	const gchar *name,
	gint64      *row_id
){
	const gchar *at = name;
	gint64 row = 0;

	if (row_id != NULL)
		*row_id = 0;
	if (name == NULL || !eat(&at, "DVD title ") || !eat_number(&at, 2, NULL) || !eat(&at, " from import ") ||
	    !eat_number(&at, 0, NULL) || !eat(&at, " (assembled by Axis, ") || !eat_number(&at, 0, &row) ||
	    !eat(&at, ")"))
		return FALSE;
	if (at[0] == ' ' && at[1] >= '2' && at[1] <= '9')
		at += 2;
	if (strcmp(at, ".mkv") != 0)
		return FALSE;
	if (row_id != NULL)
		*row_id = row;
	return TRUE;
}

/* The name in the work area of a checked title imported from there: its
 * output's, with .mkv for .tmp. */
static gchar *
work_name_of(const gchar *output)
{
	if (output == NULL || !g_str_has_prefix(output, "disc-") || !g_str_has_suffix(output, ".tmp") ||
	    !axis_volume_write_work_name_valid(output))
		return NULL;
	return g_strdup_printf("%.*s.mkv", (gint)(strlen(output) - 4), output);
}

gboolean
axis_import_disc_work_file(
	const gchar *dir,
	const gchar *name
){
	return g_strcmp0(dir, AXIS_VOLUME_WORK_DIR) == 0 && name != NULL && g_str_has_prefix(name, "disc-") &&
		g_str_has_suffix(name, ".mkv") && axis_volume_write_work_name_valid(name);
}

gboolean
axis_import_disc_work_path(
	const gchar  *path,
	const gchar **name
){
	const gchar *slash = path != NULL ? strchr(path, '/') : NULL;
	g_autofree gchar *dir = slash != NULL ? g_strndup(path, (gsize)(slash - path)) : NULL;

	if (name != NULL)
		*name = NULL;
	if (slash == NULL || !axis_import_disc_work_file(dir, slash + 1))
		return FALSE;
	if (name != NULL)
		*name = slash + 1;
	return TRUE;
}

gint
axis_import_disc_open_work(
	AxisVolumeGuard  *guard,
	GError          **error
){
	struct stat st;
	gint fd = openat(axis_volume_guard_get_fd(guard), AXIS_VOLUME_WORK_DIR, O_RDONLY | O_DIRECTORY | O_NOFOLLOW |
		O_NOCTTY | O_CLOEXEC);

	if (fd < 0) {
		gint err = errno;

		g_set_error(error, G_IO_ERROR, g_io_error_from_errno(err), "The work area cannot be opened: %s",
			g_strerror(err));
		return -1;
	}
	if (fstat(fd, &st) != 0 || (guint64)st.st_dev != axis_volume_guard_get_dev(guard)) {
		close(fd);
		g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED, "The work area is not on the "
			"volume's filesystem.");
		return -1;
	}
	return fd;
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

/* A DVD title whose plan the reader of a job would refuse (a length of
 * nothing or more than a day, a chapter at or past its end, too many
 * chapters, cells outside the parts) cannot be assembled: it says so here,
 * before it can be picked and handed to a job that would fail for good. */
static void
refuse_unplannable(AxisDisc *disc)
{
	guint i;

	for (i = 0; disc != NULL && i < disc->titles->len; i++) {
		AxisDiscTitle *t = g_ptr_array_index(disc->titles, i);
		g_autoptr(AxisDiscPlan) plan = NULL;

		if (t->refusal != NULL || t->first_part == 0)
			continue;
		plan = axis_disc_plan_for(disc, t, 0);
		if (plan == NULL || !axis_disc_plan_check(plan, NULL))
			t->refusal = "Its information files describe it in a way Axis cannot assemble from: its length, chapters "
				"or cells are out of range (a chapter at or past its end, a length of nothing or more than a day).";
	}
}

GPtrArray *
axis_import_discs_find(
	AxisVolumeGuard *source,
	const gchar     *source_path,
	GPtrArray       *found
){
	GPtrArray *discs = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_disc_free);
	guint read = 0;
	guint i;
	guint k;

	/* What each disc is, by the names that make one.  Every DVD folder is
	 * recognised (its VOBs are never a film of their own); only the first
	 * AXIS_IMPORT_DISC_CAP are read. */
	for (i = 0; i < found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(found, i);
		AxisDiscFileName name;

		if (f->type != AXIS_IMPORT_FOUND_FILE)
			continue;
		name = axis_disc_file_name(f->name, NULL, NULL);
		if ((name == AXIS_DISC_FILE_VMG_IFO || name == AXIS_DISC_FILE_VMG_BUP) &&
		    disc_at(discs, AXIS_DISC_KIND_DVD, f->dir) < 0) {
			g_autofree gchar *stored = stored_parent(f->path);
			AxisImportDisc *d = disc_new(AXIS_DISC_KIND_DVD, f->dir, stored);
			GError *local = NULL;
			gint dir = -1;

			if (read >= AXIS_IMPORT_DISC_CAP) {
				d->over = TRUE;
			} else if (axis_import_open_found(source, source_path, f, &dir, NULL, &local)) {
				d->disc = axis_disc_read(dir);
				close(dir);
				refuse_unplannable(d->disc);
			} else {
				d->disc = axis_disc_new(AXIS_DISC_KIND_DVD);
				d->disc->problem = g_strdup_printf("The disc's folder cannot be read: %s", local->message);
				g_error_free(local);
			}
			if (!d->over)
				read++;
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
			if (d->over) {
				json_builder_set_member_name(b, "over");
				json_builder_add_boolean_value(b, TRUE);
			}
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
	" placed_name, placed_inode, worker_evidence::text, output_sample, output_digest, checked_mtime_sec," \
	" checked_mtime_nsec, checked_ctime_sec, checked_ctime_nsec"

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
	row->worker_evidence = text_at(r, i, 22);
	row->output_sample = text_at(r, i, 23);
	row->output_digest = text_at(r, i, 24);
	row->checked_mtime_sec = int_at(r, i, 25);
	row->checked_mtime_nsec = (gint)int_at(r, i, 26);
	row->checked_ctime_sec = int_at(r, i, 27);
	row->checked_ctime_nsec = (gint)int_at(r, i, 28);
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
	g_free(row->worker_evidence);
	g_free(row->output_sample);
	g_free(row->output_digest);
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

/* Workers that would assemble on @volume_id now: they proved it, are not
 * revoked or held paused, are connected (heard from within WORKER_SEEN_S),
 * and listed disc.assemble in their last claim (a worker of an earlier
 * release never takes the kind). */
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
	const gchar *params[3];

	*count = 0;
	params[0] = volume;
	params[1] = seen;
	params[2] = AXIS_WORKER_KIND_DISC;
	if (!axis_db_pool_exec(self->pool, "SELECT count(DISTINCT w.id) FROM worker w JOIN worker_volume wv"
	        " ON wv.worker_id = w.id WHERE wv.volume_id = $1::bigint AND w.revoked_at IS NULL"
	        " AND w.paused_at IS NULL AND w.refused_protocol IS NULL AND w.registered_at IS NOT NULL"
	        " AND w.last_seen_at > now() - $2::bigint * interval '1 second' AND $3::text = ANY (w.kinds)", 3, params,
	        &result, error))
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
	        " evidence = NULL, worker_evidence = NULL, output_sample = NULL, output_digest = NULL,"
	        " checked_mtime_sec = NULL, checked_mtime_nsec = NULL, checked_ctime_sec = NULL, checked_ctime_nsec = NULL,"
	        " checks = NULL, reason = NULL, attempt = $7::integer, queued_at = now(), updated_at = now()"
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
 * the disc folder itself, since nothing may be written into it (place()
 * takes such a title from the work area instead: place_in_work()). */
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

/* Whether the work area's file is still the one checked: a plain file of
 * one name, its size, inode and times as they were when it was measured. */
static gboolean
still_checked(
	const AxisImportDiscRow *row,
	const struct stat       *st
){
	if (!S_ISREG(st->st_mode) || st->st_nlink != 1 || (gint64)st->st_size != row->output_size ||
	    (gint64)st->st_ino != row->output_inode)
		return FALSE;
	/* (Recorded since the check; a row from before has none.) */
	if (row->checked_ctime_sec == 0 && row->checked_mtime_sec == 0)
		return TRUE;
	return (gint64)st->st_mtim.tv_sec == row->checked_mtime_sec && (gint)st->st_mtim.tv_nsec == row->checked_mtime_nsec &&
		(gint64)st->st_ctim.tv_sec == row->checked_ctime_sec && (gint)st->st_ctim.tv_nsec == row->checked_ctime_nsec;
}

/* A checked title whose download is the disc folder itself: nothing may be
 * written inside it, so the file stays in the work area of the download's
 * disk, under its output's name with .mkv (never over a file), and the
 * import takes it from there (disc-download-is-the-disc).  A run taken up
 * again finds it under either name. */
static gboolean
place_in_work(
	AxisImport        *self,
	AxisImportDiscRow *row,
	gint64             source_volume_id,
	gboolean          *placed,
	gchar            **why,
	GError           **error
){
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autofree gchar *name = work_name_of(row->output);
	g_autofree gchar *stored = NULL;
	g_autofree gchar *id = axis_import_int_text(row->id);
	g_autofree gchar *ino_text = NULL;
	GError *local = NULL;
	struct stat st;
	gboolean ok = FALSE;
	const gchar *params[3];
	gint work = -1;

	*placed = FALSE;
	*why = NULL;
	guard = axis_volume_guard_acquire(self->storage, source_volume_id, AXIS_VOLUME_INTENT_WRITE, &local);
	if (guard == NULL) {
		*why = g_strdup_printf("The download's disk cannot be written now: %s", local->message);
		g_error_free(local);
		return TRUE;
	}
	work = name != NULL ? open_work(guard, FALSE, &local) : -1;
	g_clear_error(&local);
	/* Taken up again after it was given its name: the very file, as it was
	 * checked (a rename changes no content, nor its time of change). */
	if (work >= 0 && row->output_inode > 0 && fstatat(work, name, &st, AT_SYMLINK_NOFOLLOW) == 0 &&
	    S_ISREG(st.st_mode) && st.st_nlink == 1 && (gint64)st.st_ino == row->output_inode &&
	    (gint64)st.st_size == row->output_size && (row->checked_mtime_sec == 0 ||
	    ((gint64)st.st_mtim.tv_sec == row->checked_mtime_sec && (gint)st.st_mtim.tv_nsec == row->checked_mtime_nsec)))
		goto recorded;
	if (work < 0 || fstatat(work, row->output, &st, AT_SYMLINK_NOFOLLOW) != 0 || !still_checked(row, &st)) {
		*why = g_strdup("The assembled file is not in the work area of the download's disk as it was checked (gone, "
			"changed, or not a plain file): it is assembled again when the import is retried.");
		goto out;
	}
	if (!axis_volume_write_rename_work(guard, work, row->output, (guint64)st.st_ino, name, &local)) {
		*why = g_strdup_printf("The assembled file could not be given its name in the work area of the download's disk "
			"(%s): %s", name, local->message);
		g_clear_error(&local);
		goto out;
	}
recorded:
	stored = g_strconcat(AXIS_VOLUME_WORK_DIR "/", name, NULL);
	ino_text = axis_import_int_text((gint64)st.st_ino);
	params[0] = id;
	params[1] = stored;
	params[2] = ino_text;
	if (!axis_db_pool_exec(self->pool, "UPDATE import_disc_title SET state = 'placed', placed_name = $2,"
	        " placed_inode = $3::bigint, placing_name = NULL, placing_temp = NULL, reason = NULL, updated_at = now()"
	        " WHERE id = $1::bigint", 3, params, NULL, error))
		goto fail;
	*placed = TRUE;
out:
	ok = TRUE;
fail:
	if (work >= 0)
		close(work);
	if (guard != NULL)
		axis_volume_guard_release(g_steal_pointer(&guard));
	return ok;
}

/* An assembled file that passed its checks, moved from the work area into
 * the download's folder beside its disc folder, under a name of its own
 * (its import, title and row: axis_import_disc_file_name()), never over a
 * file (the next name is tried when one is taken); its names are recorded
 * first, and a run taken up again finds it at whichever it has. */
static gboolean
place(
	AxisImport          *self,
	gint64               import_id,
	AxisImportDiscRow   *row,
	const AxisImportDisc *disc,
	gint64               source_volume_id,
	const gchar         *source_path,
	gboolean            *placed,
	gchar              **why,
	GError             **error
){
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autofree gchar *final = NULL;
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
	guint other;

	*placed = FALSE;
	*why = NULL;
	/* The download is the disc folder itself: taken from the work area. */
	if (disc->stored[0] == '\0')
		return place_in_work(self, row, source_volume_id, placed, why, error);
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

	/* Taken up again: where is it now? */
	if (row->placing_temp != NULL && row->placing_name != NULL && row->output_inode > 0) {
		const gchar *slash = strrchr(row->placing_name, '/');
		g_autoptr(GString) bytes = NULL;

		final_stored = g_strdup(row->placing_name);
		if (axis_library_name_decode(slash != NULL ? slash + 1 : row->placing_name, &bytes) && bytes != NULL)
			final = g_strdup(bytes->str);
		if (final != NULL && fstatat(dir, final, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode) &&
		    (gint64)st.st_ino == row->output_inode) {
			ino = (guint64)st.st_ino;
			goto recorded;
		}
		if (final != NULL && fstatat(dir, row->placing_temp, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode) &&
		    (gint64)st.st_ino == row->output_inode) {
			ino = (guint64)st.st_ino;
			goto publish;
		}
		g_clear_pointer(&final, g_free);
		g_clear_pointer(&final_stored, g_free);
	}
	work = open_work(guard, FALSE, &local);
	if (work < 0 || fstatat(work, row->output, &st, AT_SYMLINK_NOFOLLOW) != 0 || !still_checked(row, &st)) {
		*why = g_strdup("The assembled file is not in the work area of the download's disk as it was checked (gone, "
			"changed, or not a plain file): it is assembled again when the import is retried.");
		g_clear_error(&local);
		goto out;
	}
	/* A name of its own, never one that is taken. */
	for (other = 0; other <= 9 && final == NULL; other = other == 0 ? 2 : other + 1) {
		g_autofree gchar *name = axis_import_disc_file_name(import_id, row->title, row->id, other);
		struct stat taken;

		if (fstatat(dir, name, &taken, AT_SYMLINK_NOFOLLOW) != 0 && errno == ENOENT)
			final = g_steal_pointer(&name);
	}
	if (final == NULL) {
		*why = g_strdup("Every name Axis would give the assembled file is taken in the download's folder by a file "
			"Axis did not put there: move those files and retry the import.");
		goto out;
	}
	final_stored = stored_join(beside, final);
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
	        " placed_inode = $3::bigint, placing_name = NULL, placing_temp = NULL, reason = NULL, updated_at = now()"
	        " WHERE id = $1::bigint", 3, params, NULL, error))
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
	if (!place(self, import_id, row, disc, source_volume_id, source_path, &placed, &why, error))
		return FALSE;
	if (!placed && why == NULL)
		why = g_strdup("The assembled file could not be moved into the download's folder.");
	if (!placed) {
		/* The file passed its checks: it stays in the work area, and a retry
		 * moves it then (unless it is gone or changed: assembled again). */
		params[0] = id;
		params[1] = why;
		if (g_str_has_suffix(why, "assembled again when the import is retried.")) {
			drop_output(self, row);
			if (!row_fail(self, row, why, NULL, error))
				return FALSE;
		} else if (!axis_db_pool_exec(self->pool, "UPDATE import_disc_title SET reason = left($2, 3900),"
		               " updated_at = now() WHERE id = $1::bigint", 2, params, NULL, error)) {
			return FALSE;
		}
		*step = AXIS_IMPORT_DISC_BLOCKED;
		*code = "disc_place";
		*text = g_strdup_printf("%s The checked file waits in the work area; retry the import to %s.", why,
			disc->stored[0] == '\0' ? "take it from there" : "move it");
		if (g_str_has_suffix(why, "assembled again when the import is retried.")) {
			g_free(*text);
			*text = g_steal_pointer(&why);
		}
		return TRUE;
	}
	*step = AXIS_IMPORT_DISC_PLACED;
	*text = g_strdup_printf("DVD title %u was assembled into one file, passed its %u checks, and is in the %s: the "
		"import goes on with it.", row->title, checks->len, disc->stored[0] == '\0' ? "work area of the download's disk" :
		"download's folder");
	return row_reload(self, row, error);
}

/* Why no worker assembles a title, and the ways out (only where this server
 * does no heavy work: otherwise it assembles the title itself). */
static gchar *
no_worker_text(
	guint        title,
	const gchar *disk,
	gboolean     waited
){
	g_autofree gchar *why = waited ?
		g_strdup_printf("no worker that can read the disk this download is on (%s) took it in the half hour it waited, "
			"and none is connected now", disk) :
		g_strdup_printf("no worker that can read the disk this download is on (%s) is connected", disk);

	return g_strdup_printf("DVD title %u is to be assembled into one file, and %s. Mount that disk on a worker (it proves it "
		"by its marker, as it proves library disks; a worker of an earlier release, or one held paused, does not "
		"count) and retry the import. This server does no heavy work (Settings, \"Where converted files are "
		"checked\").", title, why);
}

/* A title handed to the workers that none has taken for UNCLAIMED_S while
 * none that would is connected: its job is cancelled and it is wanted
 * again, so that the import is blocked saying so, or (where this server may
 * assemble) goes on to assemble it here.  *@gave_up when that was done. */
static gboolean
give_up_unclaimed(
	AxisImport         *self,
	AxisImportDiscRow  *row,
	gint64              source_volume_id,
	gboolean           *gave_up,
	GError            **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = axis_import_int_text(row->id);
	g_autofree gchar *wait = axis_import_int_text(UNCLAIMED_S);
	const gchar *params[2];
	gint64 workers = 0;
	AxisDbConn *conn;
	GError *local = NULL;
	gboolean ok;

	*gave_up = FALSE;
	if (g_strcmp0(row->where_run, "worker") != 0)
		return TRUE;
	if (!able_workers(self, source_volume_id, &workers, error))
		return FALSE;
	if (workers > 0)
		return TRUE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = id;
	params[1] = wait;
	/* The job's row first, then the title's (the lock order). */
	ok = axis_db_conn_begin(conn, error) && axis_job_lock(conn, row->job_id, NULL, error) &&
		axis_db_conn_exec(conn, "SELECT t.job_id FROM import_disc_title t JOIN job j ON j.id = t.job_id"
		" WHERE t.id = $1::bigint AND t.state = 'queued' AND j.state = 'queued' AND t.job_id = j.id"
		" AND t.queued_at < now() - $2::bigint * interval '1 second' FOR UPDATE OF t", 2, params, &result, error);
	if (ok && axis_db_result_get_n_rows(result) == 1) {
		if (!axis_job_cancel(conn, row->job_id, NULL, &local) &&
		    !g_error_matches(local, AXIS_JOB_ERROR, AXIS_JOB_ERROR_NOT_FOUND)) {
			g_propagate_error(error, local);
			local = NULL;
			ok = FALSE;
		}
		g_clear_error(&local);
		ok = ok && axis_db_conn_exec(conn, "UPDATE import_disc_title SET state = 'wanted', job_id = NULL,"
			" where_run = NULL, here = false, queued_at = NULL, updated_at = now() WHERE id = $1::bigint", 1, params,
			NULL, error);
		*gave_up = ok;
	}
	ok = ok && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		*gave_up = FALSE;
	return ok && (!*gave_up || row_reload(self, row, error));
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
	gboolean gave_up = FALSE;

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
	if (g_strcmp0(row->state, "queued") == 0 || g_strcmp0(row->state, "checking") == 0) {
		gboolean checking = g_strcmp0(row->state, "checking") == 0;
		g_autofree gchar *state = NULL;
		g_autofree gchar *last_error = NULL;

		if (!job_state(self, row->job_id, &state, &last_error, error))
			return FALSE;
		/* Unclaimed for long, with no worker that would take it: given up. */
		if (!checking && g_strcmp0(state, "queued") == 0 &&
		    !give_up_unclaimed(self, row, source_volume_id, &gave_up, error))
			return FALSE;
		if (gave_up && checks_where(self) == AXIS_CONVERSION_CHECKS_WORKER_ONLY) {
			g_autofree gchar *name = volume_name(self, source_volume_id);

			*code = "disc_no_worker";
			*text = no_worker_text(row->title, name, TRUE);
			return TRUE;
		}
		/* Given up, and this server may assemble it: the title is wanted
		 * again, and goes on below to be assembled here. */
		if (!gave_up && (g_strcmp0(state, "queued") == 0 || g_strcmp0(state, "running") == 0)) {
			*step = AXIS_IMPORT_DISC_WAIT;
			if (checking) {
				*code = "disc_checking";
				*text = g_strdup_printf("DVD title %u was assembled on a worker, and this server is checking the file "
					"it made (that it is the file the worker measured, its length, streams, chapters and size%s); the "
					"import goes on when its checks have passed.", row->title, checks_where(self) ==
					AXIS_CONVERSION_CHECKS_SERVER ? ", and a full decode" : "");
			} else {
				*code = "disc_assembling";
				*text = g_strdup_printf("DVD title %u is being assembled into one file %s; the import goes on when its "
					"checks have passed.", row->title, g_strcmp0(row->where_run, "server") == 0 ? "on this server" :
					"on a worker");
			}
			return TRUE;
		}
		/* Its job ended and left nothing (the result would have moved the
		 * row on): a failure. */
		if (!gave_up && !row_reload(self, row, error))
			return FALSE;
		if (!gave_up && (g_strcmp0(row->state, "queued") == 0 || g_strcmp0(row->state, "checking") == 0)) {
			g_autofree gchar *reason = g_strdup_printf(checking ? "Checking the DVD title %u assembled on a worker "
				"failed: %s" : "Assembling DVD title %u failed: %s", row->title, last_error != NULL ? last_error :
				"its job ended without a result.");

			drop_output(self, row);
			if (!row_fail(self, row, reason, NULL, error))
				return FALSE;
			*code = "disc_failed";
			*text = g_strdup_printf("%s Retry the import to assemble it again.", reason);
			return TRUE;
		}
	}
	if (g_strcmp0(row->state, "assembled") == 0)
		return conclude(self, import_id, disc, row, source_volume_id, source_path, step, code, text, error);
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
		g_autofree gchar *problem = NULL;
		AxisConversionChecksWhere where = checks_where(self);
		gint64 workers = 0;

		if (title == NULL || disc->disc == NULL) {
			*code = "disc_title_refused";
			*text = g_strdup_printf("The disc has no title %u that can be read any more.", row->title);
			return TRUE;
		}
		plan = axis_disc_plan_for(disc->disc, title, 0);
		if (plan == NULL || !axis_disc_plan_check(plan, &problem)) {
			*code = "disc_title_refused";
			*text = g_strdup_printf("DVD title %u cannot be assembled: %s", row->title, title->refusal != NULL ?
				title->refusal : problem != NULL ? problem : "its title set's VOB files are not in the folder.");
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
		} else if (where != AXIS_CONVERSION_CHECKS_WORKER_ONLY) {
			/* No worker would take it: assembled here, with no click. */
			if (!dispatch(self, row, plan, source_volume_id, uuid, FALSE, error))
				return FALSE;
		} else {
			*code = "disc_no_worker";
			*text = no_worker_text(row->title, name, FALSE);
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
disc_progress_shared(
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
	/* Room for the title (an information file can list cells over and over:
	 * the output is bounded by the cells' bytes, as on a worker). */
	{
		struct statvfs vfs;

		if (fstatvfs(work, &vfs) != 0 ||
		    (guint64)vfs.f_bavail * (guint64)vfs.f_frsize < plan->bytes + plan->bytes / 20) {
			failure = g_strdup("there is not room on the download's disk for the assembled title");
			goto done;
		}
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
		tools.progress = disc_progress_shared;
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
		const gchar *more[8];
		struct stat st;
		AxisDbConn *conn;
		gboolean ok;

		/* Measured here, by this server: its own evidence, and the file's
		 * stamp as it was measured (the move into the download takes only
		 * that file). */
		if (fstat(in, &st) != 0) {
			failure = g_strdup_printf("the output cannot be looked at: %s", g_strerror(errno));
			goto done;
		}
		conn = axis_db_pool_acquire(self->pool, error);
		if (conn == NULL)
			goto fail;
		{
			g_autofree gchar *ino = axis_import_int_text((gint64)st.st_ino);
			g_autofree gchar *m_sec = axis_import_int_text((gint64)st.st_mtim.tv_sec);
			g_autofree gchar *m_nsec = axis_import_int_text((gint64)st.st_mtim.tv_nsec);
			g_autofree gchar *c_sec = axis_import_int_text((gint64)st.st_ctim.tv_sec);
			g_autofree gchar *c_nsec = axis_import_int_text((gint64)st.st_ctim.tv_nsec);

			more[0] = id;
			more[1] = json;
			more[2] = size;
			more[3] = ino;
			more[4] = m_sec;
			more[5] = m_nsec;
			more[6] = c_sec;
			more[7] = c_nsec;
			ok = axis_db_conn_begin(conn, error) &&
				axis_db_conn_exec(conn, "UPDATE import_disc_title SET state = 'assembled', evidence = $2::jsonb,"
				" output_size = $3::bigint, output_inode = $4::bigint, checked_mtime_sec = $5::bigint,"
				" checked_mtime_nsec = $6::integer, checked_ctime_sec = $7::bigint, checked_ctime_nsec = $8::integer,"
				" worker = NULL, updated_at = now() WHERE id = $1::bigint AND state = 'queued'", 8, more, NULL, error) &&
				axis_import_enqueue(conn, import_id, 10, error) &&
				axis_db_conn_commit(conn, error);
		}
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

/* ── This server's check of a title a worker assembled ──────────── */

static void
stop_flag(
	GCancellable *cancellable,
	gpointer      data
){
	(void)cancellable;
	g_atomic_int_set((gint *)data, 1);
}

/* Records the end of a check: the title assembled, with this server's
 * evidence and the file's stamp as it was checked, or failed with
 * @failure; the import is queued either way. */
static gboolean
check_record(
	AxisImport         *self,
	gint64              row_id,
	gint64              import_id,
	const gchar        *failure,
	AxisDiscEvidence   *evidence,
	const struct stat  *st,
	GError            **error
){
	g_autofree gchar *id = axis_import_int_text(row_id);
	g_autofree gchar *json = evidence != NULL ? axis_disc_evidence_to_json(evidence) : NULL;
	g_autofree gchar *ino = st != NULL ? axis_import_int_text((gint64)st->st_ino) : NULL;
	g_autofree gchar *m_sec = st != NULL ? axis_import_int_text((gint64)st->st_mtim.tv_sec) : NULL;
	g_autofree gchar *m_nsec = st != NULL ? axis_import_int_text((gint64)st->st_mtim.tv_nsec) : NULL;
	g_autofree gchar *c_sec = st != NULL ? axis_import_int_text((gint64)st->st_ctim.tv_sec) : NULL;
	g_autofree gchar *c_nsec = st != NULL ? axis_import_int_text((gint64)st->st_ctim.tv_nsec) : NULL;
	g_autofree gchar *reason = failure != NULL ? axis_import_text_cut(failure, 3900) : NULL;
	const gchar *params[7];
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	params[0] = id;
	if (failure != NULL) {
		params[1] = reason;
		ok = axis_db_conn_begin(conn, error) &&
			axis_db_conn_exec(conn, "UPDATE import_disc_title SET state = 'failed', reason = $2, updated_at = now()"
			" WHERE id = $1::bigint AND state = 'checking'", 2, params, NULL, error);
	} else {
		params[1] = json;
		params[2] = ino;
		params[3] = m_sec;
		params[4] = m_nsec;
		params[5] = c_sec;
		params[6] = c_nsec;
		ok = axis_db_conn_begin(conn, error) &&
			axis_db_conn_exec(conn, "UPDATE import_disc_title SET state = 'assembled', evidence = $2::jsonb,"
			" output_inode = $3::bigint, checked_mtime_sec = $4::bigint, checked_mtime_nsec = $5::integer,"
			" checked_ctime_sec = $6::bigint, checked_ctime_nsec = $7::integer, reason = NULL, updated_at = now()"
			" WHERE id = $1::bigint AND state = 'checking'", 7, params, NULL, error);
	}
	ok = ok && axis_import_enqueue(conn, import_id, 10, error) && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_import_disc_check(
	AxisImport      *self,
	gint64           row_id,
	AxisJobContext  *context,
	GError         **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(AxisDiscPlan) plan = NULL;
	g_autoptr(AxisDiscEvidence) reported = NULL;
	g_autoptr(AxisDiscEvidence) evidence = NULL;
	g_autofree gchar *id = axis_import_int_text(row_id);
	g_autofree gchar *problem = NULL;
	g_autofree gchar *failure = NULL;
	g_autofree gchar *output = NULL;
	g_autofree gchar *sample = NULL;
	g_autofree gchar *whole = NULL;
	g_autofree gchar *ffmpeg = NULL;
	g_autofree gchar *ffprobe = NULL;
	g_autofree gchar *scratch = NULL;
	GCancellable *cancellable = context != NULL ? axis_job_context_get_cancellable(context) : NULL;
	AxisImportDiscRow drop;
	const gchar *params[1];
	GError *local = NULL;
	struct stat st;
	struct stat after;
	gint64 import_id = 0;
	gint64 volume_id = 0;
	gint64 size = 0;
	gint work = -1;
	gint fd = -1;
	gint err = 0;
	gboolean ok;

	params[0] = id;
	if (!axis_db_pool_exec(self->pool, "SELECT import_id, volume_id, output, output_size, plan::text,"
	        " worker_evidence::text, output_sample, output_digest, state FROM import_disc_title WHERE id = $1::bigint", 1,
	        params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0 || g_strcmp0(axis_db_result_get_text(result, 0, 8), "checking") != 0)
		return TRUE;
	import_id = int_at(result, 0, 0);
	volume_id = int_at(result, 0, 1);
	output = text_at(result, 0, 2);
	size = int_at(result, 0, 3);
	if (!axis_db_result_is_null(result, 0, 4))
		plan = axis_disc_plan_parse(axis_db_result_get_text(result, 0, 4), strlen(axis_db_result_get_text(result, 0, 4)),
			&problem);
	if (plan != NULL && !axis_db_result_is_null(result, 0, 5))
		reported = axis_disc_evidence_parse(axis_db_result_get_text(result, 0, 5),
			strlen(axis_db_result_get_text(result, 0, 5)), &problem);
	if (plan == NULL || reported == NULL || output == NULL || !axis_disc_output_name_valid(output) ||
	    axis_db_result_is_null(result, 0, 6) || axis_db_result_is_null(result, 0, 7)) {
		failure = g_strdup_printf("What the worker reported of the assembled title cannot be read (%s): it is assembled "
			"again when the import is retried.", problem != NULL ? problem : "nothing kept");
		goto done;
	}
	ffmpeg = tool_path(self, AXIS_CONVERSION_SETTING_FFMPEG, "ffmpeg");
	ffprobe = tool_path(self, AXIS_CONVERSION_SETTING_FFPROBE, "ffprobe");
	if (ffmpeg == NULL || ffprobe == NULL) {
		failure = g_strdup("ffmpeg or ffprobe is not installed on this server (Settings, \"ffmpeg for checking converted "
			"files\"), so the file a worker assembled cannot be checked here.");
		goto done;
	}
	/* The disk may be away for a while: the job is tried again. */
	guard = axis_volume_guard_acquire(self->storage, volume_id, AXIS_VOLUME_INTENT_READ, error);
	if (guard == NULL)
		return FALSE;

	/* The file the job was told to write, by the name this server gave it:
	 * a plain file, one name, the size the worker reported. */
	work = openat(axis_volume_guard_get_fd(guard), AXIS_VOLUME_WORK_DIR, O_RDONLY | O_DIRECTORY | O_NOFOLLOW |
		O_NOCTTY | O_CLOEXEC);
	fd = work >= 0 ? openat(work, output, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC) : -1;
	if (fd < 0 || fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_nlink != 1 || (gint64)st.st_size != size) {
		failure = g_strdup_printf("The file in the work area of the download's disk is not the one the worker was to "
			"write (%s): nothing the worker measured is taken. It is assembled again when the import is retried.",
			fd < 0 ? "it is not there" : "not a plain file of one name and the size the worker reported");
		goto done;
	}
	(void)fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) & ~O_NONBLOCK);

	/* Bound to what the worker read: its samples, and by default every
	 * byte (convert.confirm_whole_file, as for a converted file). */
	if (context != NULL)
		axis_job_context_set_progress(context, 0.05, "checking: comparing the assembled file with the worker's digests");
	if (!axis_file_sample_digest(fd, size, &sample, &err)) {
		g_set_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "the assembled file cannot be read now: %s",
			g_strerror(err != 0 ? err : EIO));
		goto fail;
	}
	if (g_strcmp0(sample, axis_db_result_get_text(result, 0, 6)) != 0) {
		failure = g_strdup_printf("The samples of the assembled file the worker read (%.12s...) are not the ones this "
			"server reads (%.12s...): nothing the worker measured is taken. It is assembled again when the import is "
			"retried.", axis_db_result_get_text(result, 0, 6), sample);
		goto done;
	}
	if (self->settings == NULL || axis_settings_lookup(self->settings, AXIS_CONVERSION_SETTING_CONFIRM_WHOLE, NULL) == NULL ||
	    axis_settings_get_boolean(self->settings, AXIS_CONVERSION_SETTING_CONFIRM_WHOLE)) {
		gint stop = 0;
		gulong handler = cancellable != NULL ? g_cancellable_connect(cancellable, G_CALLBACK(stop_flag), &stop, NULL) : 0;
		gboolean read_whole = axis_file_whole_digest(fd, size, &stop, &whole, &err);

		if (cancellable != NULL)
			g_cancellable_disconnect(cancellable, handler);
		if (!read_whole) {
			g_set_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "the assembled file cannot be read whole "
				"now: %s", g_strerror(err != 0 ? err : EIO));
			goto fail;
		}
		if (g_strcmp0(whole, axis_db_result_get_text(result, 0, 7)) != 0) {
			failure = g_strdup_printf("The assembled file read whole here (SHA-256 %.12s...) is not the one the worker "
				"read (%.12s...): nothing the worker measured is taken. It is assembled again when the import is "
				"retried.", whole, axis_db_result_get_text(result, 0, 7));
			goto done;
		}
	}

	/* This server's own measurements: ffprobe's reading always (cheap),
	 * the whole decode here when convert.checks_where keeps checks on this
	 * server, else the worker's, bound above. */
	scratch = g_dir_make_tmp("axis-disc-XXXXXX", &local);
	if (scratch == NULL) {
		g_propagate_error(error, local);
		local = NULL;
		goto fail;
	}
	{
		const gchar *ffmpeg_argv[2] = { ffmpeg, NULL };
		const gchar *ffprobe_argv[2] = { ffprobe, NULL };
		AxisDiscTools tools;

		memset(&tools, 0, sizeof(tools));
		tools.ffmpeg = ffmpeg_argv;
		tools.ffprobe = ffprobe_argv;
		tools.scratch = scratch;
		tools.threads = self->settings != NULL && axis_settings_lookup(self->settings,
			AXIS_CONVERSION_SETTING_CHECK_THREADS, NULL) != NULL ?
			(guint)axis_settings_get_integer(self->settings, AXIS_CONVERSION_SETTING_CHECK_THREADS) : 2;
		tools.cancellable = cancellable;
		tools.progress = disc_progress_shared;
		tools.progress_data = context;
		evidence = axis_disc_evidence_new();
		evidence->method = reported->method;
		evidence->fell_back = reported->fell_back;
		evidence->dvdvideo = reported->dvdvideo;
		memset(&reported->dvdvideo, 0, sizeof(reported->dvdvideo));
		evidence->assemble = reported->assemble;
		memset(&reported->assemble, 0, sizeof(reported->assemble));
		axis_disc_measure_probe(&tools, plan, fd, evidence);
		if (checks_where(self) == AXIS_CONVERSION_CHECKS_SERVER) {
			axis_disc_measure_decode(&tools, plan, fd, evidence);
		} else {
			evidence->decoded = reported->decoded;
			evidence->decode = reported->decode;
			memset(&reported->decode, 0, sizeof(reported->decode));
		}
		(void)g_rmdir(scratch);
	}
	if (cancellable != NULL && g_cancellable_is_cancelled(cancellable)) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "The check was stopped.");
		goto fail;
	}
	/* The file did not change while it was read. */
	if (fstat(fd, &after) != 0 || after.st_ino != st.st_ino || after.st_size != st.st_size ||
	    after.st_mtim.tv_sec != st.st_mtim.tv_sec || after.st_mtim.tv_nsec != st.st_mtim.tv_nsec ||
	    after.st_ctim.tv_sec != st.st_ctim.tv_sec || after.st_ctim.tv_nsec != st.st_ctim.tv_nsec) {
		failure = g_strdup("The assembled file changed while this server checked it: nothing of it is taken. It is "
			"assembled again when the import is retried.");
		goto done;
	}
	close(fd);
	close(work);
	axis_volume_guard_release(g_steal_pointer(&guard));
	return check_record(self, row_id, import_id, NULL, evidence, &st, error);

done:
	if (fd >= 0)
		close(fd);
	if (work >= 0)
		close(work);
	if (guard != NULL)
		axis_volume_guard_release(g_steal_pointer(&guard));
	memset(&drop, 0, sizeof(drop));
	drop.output = output;
	drop.volume_id = volume_id;
	drop_output(self, &drop);
	ok = check_record(self, row_id, import_id, failure, NULL, NULL, error);
	g_clear_error(&local);
	return ok;

fail:
	if (fd >= 0)
		close(fd);
	if (work >= 0)
		close(work);
	if (scratch != NULL)
		(void)g_rmdir(scratch);
	g_clear_error(&local);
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
	if (!axis_db_conn_exec(conn, "SELECT v.uuid::text, i.source_path, t.folder, t.output, t.plan::text, t.attempt"
	        " FROM import_disc_title t JOIN import i ON i.id = t.import_id JOIN volume v ON v.id = t.volume_id"
	        " WHERE t.id = $1::bigint AND t.state = 'queued' AND t.where_run = 'worker' AND t.job_id = $2::bigint"
	        " AND i.state IN ('waiting', 'running', 'blocked') FOR UPDATE OF t", 2, params, &result, error))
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
	/* Claimed again (a worker died with it, or its lease ran out): the
	 * output gets a name of its own, since the one before may be in the
	 * work area still (a leftover, which the tidy job removes). */
	if (claim->attempt > 1) {
		gint64 attempt = int_at(result, 0, 5) + 1;
		g_autofree gchar *count = NULL;

		if (attempt > 999) {
			*why_not = g_strdup("the DVD title was handed out too many times");
			return TRUE;
		}
		g_free(out->output);
		out->output = g_strdup_printf("disc-%" G_GINT64_FORMAT "-%" G_GINT64_FORMAT ".tmp", row, attempt);
		count = axis_import_int_text(attempt);
		params[1] = count;
		{
			const gchar *more[3] = { id, count, out->output };

			if (!axis_db_conn_exec(conn, "UPDATE import_disc_title SET attempt = $2::integer, output = $3,"
			        " updated_at = now() WHERE id = $1::bigint", 3, more, NULL, error))
				return FALSE;
		}
	}
	params[1] = worker;
	if (!axis_db_conn_exec(conn, "UPDATE import_disc_title SET worker = $2, updated_at = now() WHERE id = $1::bigint", 2,
	        params, NULL, error))
		return FALSE;
	*work = g_steal_pointer(&out);
	return TRUE;
}

/*
 * A worker's result: nothing of it is taken yet.  The title waits for this
 * server's check (import.disc.check), which binds the file in the work area
 * (by the name this server gave the job) to the worker's digests and
 * measures what it can itself; the worker's report is kept beside, as its
 * word only.  A result that names another output than the job's is refused.
 */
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
	g_autoptr(JsonObject) payload = json_object_new();
	g_autofree gchar *job_text = axis_import_int_text(job);
	g_autofree gchar *json = NULL;
	g_autofree gchar *size = NULL;
	g_autofree gchar *key = NULL;
	g_autofree gchar *check_text = NULL;
	const gchar *params[7];
	AxisJobSpec spec;
	gint64 row = 0;
	gint64 check = 0;

	(void)data;
	params[0] = job_text;
	if (!axis_db_conn_exec(conn, "SELECT t.id, t.output FROM import_disc_title t JOIN import i ON i.id = t.import_id"
	        " WHERE t.job_id = $1::bigint AND t.state = 'queued' AND t.where_run = 'worker'"
	        " AND i.state IN ('waiting', 'running', 'blocked') FOR UPDATE OF t", 1, params, &rows, error))
		return FALSE;
	/* Nothing waits for it any more (the import was dismissed, or the title
	 * given up): the result is let go, and its output is a leftover the tidy
	 * job removes. */
	if (axis_db_result_get_n_rows(rows) == 0)
		return TRUE;
	if (g_strcmp0(axis_db_result_get_text(rows, 0, 1), result->output) != 0) {
		g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_INVALID, "the result names another output than the "
			"job's");
		return FALSE;
	}
	axis_db_result_get_int64(rows, 0, 0, &row);
	json_object_set_int_member(payload, "disc_title", row);
	key = g_strdup_printf("%s:%" G_GINT64_FORMAT, AXIS_IMPORT_DISC_CHECK_KIND, row);
	memset(&spec, 0, sizeof(spec));
	spec.kind = AXIS_IMPORT_DISC_CHECK_KIND;
	spec.queue = AXIS_CONVERSION_QUEUE;
	spec.payload = payload;
	spec.dedupe_key = key;
	spec.max_attempts = 3;
	if (!axis_job_enqueue(conn, &spec, &check, NULL, error))
		return FALSE;
	json = axis_disc_evidence_to_json(result->evidence);
	size = axis_import_int_text(result->output_size);
	check_text = axis_import_int_text(check);
	params[0] = axis_db_result_get_text(rows, 0, 0);
	params[1] = json;
	params[2] = size;
	params[3] = worker;
	params[4] = result->output_sample;
	params[5] = result->output_digest;
	params[6] = check_text;
	return axis_db_conn_exec(conn, "UPDATE import_disc_title SET state = 'checking', worker_evidence = $2::jsonb,"
		" evidence = NULL, output_size = $3::bigint, worker = $4, output_sample = $5, output_digest = $6,"
		" job_id = $7::bigint, updated_at = now() WHERE id = $1::bigint", 7, params, NULL, error);
}

const AxisWorkerDiscHooks *
axis_import_disc_worker_hooks(void)
{
	static const AxisWorkerDiscHooks hooks = { worker_describe, worker_assembled };

	return &hooks;
}

/* ── What a person does ─────────────────────────────────────────── */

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
		" AND state IN ('queued', 'checking', 'assembled')", 1, params, &busy, error);
	if (!ok)
		goto out;
	if (axis_db_result_get_n_rows(busy) > 0) {
		ok = refused(error, "A title of this disc is being assembled now: wait for it, or dismiss the import.");
		goto out;
	}
	/* A movie's choice replaces the earlier one, a title already placed
	 * included: its file stays in the download (removed with it), where the
	 * import knows it by its name as one Axis assembled and leaves it
	 * alone, and the title chosen now is the film. */
	if (owner == NULL || owner->info->match == NULL) {
		g_autofree gchar *chosen = axis_import_int_text(titles[0]);
		const gchar *keep[3] = { id, folder, chosen };

		ok = axis_db_conn_exec(conn, "DELETE FROM import_disc_title WHERE import_id = $1::bigint"
			" AND state IN ('wanted', 'failed', 'placed') AND NOT (folder = $2 AND title = $3::integer)", 3, keep, NULL,
			error);
	}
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
axis_import_disc_stop(
	AxisDbConn   *conn,
	gint64        import_id,
	const gchar  *why,
	GError      **error
){
	g_autoptr(AxisDbResult) live = NULL;
	g_autofree gchar *id = axis_import_int_text(import_id);
	const gchar *params[2];
	guint i;

	params[0] = id;
	params[1] = why;
	if (!axis_db_conn_exec(conn, "SELECT job_id FROM import_disc_title WHERE import_id = $1::bigint"
	        " AND state IN ('queued', 'checking') AND job_id IS NOT NULL", 1, params, &live, error))
		return FALSE;
	/* Each job first (the lock order), then the titles. */
	for (i = 0; i < axis_db_result_get_n_rows(live); i++) {
		GError *local = NULL;
		gint64 job = int_at(live, i, 0);

		if (!axis_job_lock(conn, job, NULL, error))
			return FALSE;
		if (!axis_job_cancel(conn, job, NULL, &local) && !g_error_matches(local, AXIS_JOB_ERROR, AXIS_JOB_ERROR_NOT_FOUND)) {
			g_propagate_error(error, local);
			return FALSE;
		}
		g_clear_error(&local);
	}
	return axis_db_conn_exec(conn, "UPDATE import_disc_title SET state = 'failed', reason = left($2, 3900),"
		" placing_name = NULL, placing_temp = NULL, updated_at = now() WHERE import_id = $1::bigint"
		" AND state IN ('wanted', 'queued', 'checking', 'assembled')", 2, params, NULL, error);
}

void
axis_import_disc_drop_outputs(
	AxisImport *self,
	gint64      import_id
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = axis_import_int_text(import_id);
	const gchar *params[1];
	guint i;

	params[0] = id;
	/* (A job still running writes its own file: it removes it when it
	 * learns it was stopped, and the tidy job what is left.) */
	if (!axis_db_pool_exec(self->pool, "SELECT t.volume_id, t.output FROM import_disc_title t"
	        " LEFT JOIN job j ON j.id = t.job_id WHERE t.import_id = $1::bigint AND t.state = 'failed'"
	        " AND t.output IS NOT NULL AND t.volume_id IS NOT NULL AND (j.id IS NULL OR j.state <> 'running')", 1, params,
	        &rows, NULL))
		return;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisImportDiscRow row;

		memset(&row, 0, sizeof(row));
		row.volume_id = int_at(rows, i, 0);
		row.output = (gchar *)axis_db_result_get_text(rows, i, 1);
		drop_output(self, &row);
	}
}
