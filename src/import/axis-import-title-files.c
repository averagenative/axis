/*
 * axis-import-title-files.c - a title's files deleted with it, or a
 * season's (delete-with-files)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * See "A title's files deleted" in axis-import.h.  This file deletes nothing
 * at once and has no way of its own to remove a file: every file it takes
 * goes into the recycle folder of its own disk by
 * axis_import_retire_duplicate() (axis-import-run.c), the one retirement a
 * person's removal of a duplicate uses, with its checks (the regular file
 * recorded, one name only, never through a link, never off its disk, through
 * the volume's write guard), its records (a recycle row before the move, the
 * index row dropped after it) and its cleanup.  The only other thing it
 * removes is a folder, by one rmdir through the write guard
 * (axis_volume_write_remove_empty_folder()), which the system refuses for a
 * folder that holds anything.
 *
 * What it adds is the choice of what is taken, made twice: once for the
 * review a person confirms (axis_import_title_files_judge(), in the owner's
 * transaction), and again for each file by the job, under the lock of the
 * file's index row, from what the person confirmed (the job's payload): a
 * file is taken only when it is still the file reviewed, still linked to
 * nothing but what is deleted, and nothing is in the way.  When in doubt a
 * file stays, and the history says which and why.
 */

#include "import/axis-import-private.h"

#include <errno.h>
#include <fcntl.h>
#include <json-glib/json-glib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "core/axis-size.h"
#include "jobs/axis-job-builtin.h"
#include "jobs/axis-job-lifecycle.h"
#include "library/axis-library-name.h"
#include "storage/axis-storage-error.h"
#include "storage/axis-volume-write.h"

/* At most this many folders are named on the review, and this many files
 * that stay in the history's event. */
#define FOLDERS_NAMED  20
#define LEFT_NAMED     5
/* A folder of more files than this is not looked into for subtitles. */
#define DIR_FILES_MAX  10000
/* The history's event is cut to this many characters. */
#define EVENT_CHARS    3900

/* ── Allocation ─────────────────────────────────────────────────── */

AxisImportTitleVideo *
axis_import_title_video_new(void)
{
	AxisImportTitleVideo *video = g_new0(AxisImportTitleVideo, 1);

	video->items = g_array_new(FALSE, FALSE, sizeof(gint64));
	return video;
}

void
axis_import_title_video_free(AxisImportTitleVideo *video)
{
	if (video == NULL)
		return;
	g_free(video->label);
	g_free(video->left);
	g_clear_pointer(&video->items, g_array_unref);
	g_free(video);
}

void
axis_import_title_file_free(AxisImportTitleFile *file)
{
	if (file == NULL)
		return;
	g_free(file->root_path);
	g_free(file->rel_path);
	g_free(file->label);
	g_clear_pointer(&file->items, g_array_unref);
	g_free(file->volume_name);
	g_free(file->root_name);
	g_free(file->left);
	g_free(file);
}

static void
disk_free(AxisImportTitleDisk *disk)
{
	if (disk == NULL)
		return;
	g_free(disk->name);
	g_free(disk);
}

AxisImportTitleFiles *
axis_import_title_files_new(
	const gchar *module,
	gint64       owner_id,
	gint         season
){
	AxisImportTitleFiles *plan = g_new0(AxisImportTitleFiles, 1);

	plan->module = module;
	plan->owner_id = owner_id;
	plan->season = season;
	plan->take = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_title_file_free);
	plan->left = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_title_file_free);
	plan->disks = g_ptr_array_new_with_free_func((GDestroyNotify)disk_free);
	plan->folders = g_ptr_array_new_with_free_func(g_free);
	plan->others = g_ptr_array_new_with_free_func(g_free);
	return plan;
}

void
axis_import_title_files_free(AxisImportTitleFiles *plan)
{
	if (plan == NULL)
		return;
	g_free(plan->title_label);
	g_free(plan->label);
	g_free(plan->href);
	g_clear_pointer(&plan->take, g_ptr_array_unref);
	g_clear_pointer(&plan->left, g_ptr_array_unref);
	g_clear_pointer(&plan->disks, g_ptr_array_unref);
	g_clear_pointer(&plan->folders, g_ptr_array_unref);
	g_clear_pointer(&plan->others, g_ptr_array_unref);
	g_free(plan->busy);
	g_free(plan->digest);
	g_free(plan);
}

void
axis_import_title_files_report_clear(AxisImportTitleFilesReport *report)
{
	if (report == NULL)
		return;
	g_clear_pointer(&report->text, g_free);
	g_clear_pointer(&report->summary, g_free);
	memset(report, 0, sizeof(*report));
}

void
axis_import_title_files_job_free(AxisImportTitleFilesJob *job)
{
	if (job == NULL)
		return;
	g_free(job->state);
	g_free(job->label);
	g_free(job->message);
	g_free(job->last_error);
	g_free(job);
}

gchar *
axis_import_retention_words(gint64 seconds)
{
	if (seconds <= 0)
		return g_strdup("at the next clean-up");
	if (seconds % 86400 == 0)
		return g_strdup_printf("after %" G_GINT64_FORMAT " %s", seconds / 86400, seconds == 86400 ? "day" : "days");
	if (seconds % 3600 == 0)
		return g_strdup_printf("after %" G_GINT64_FORMAT " %s", seconds / 3600, seconds == 3600 ? "hour" : "hours");
	if (seconds % 60 == 0)
		return g_strdup_printf("after %" G_GINT64_FORMAT " %s", seconds / 60, seconds == 60 ? "minute" : "minutes");
	return g_strdup_printf("after %" G_GINT64_FORMAT " seconds", seconds);
}

/* ── Small helpers ──────────────────────────────────────────────── */

static gint64
row_int(
	AxisDbResult *rows,
	guint         row,
	guint         column
){
	gint64 value = 0;

	if (!axis_db_result_is_null(rows, row, column))
		axis_db_result_get_int64(rows, row, column, &value);
	return value;
}

static gboolean
row_bool(
	AxisDbResult *rows,
	guint         row,
	guint         column
){
	gboolean value = FALSE;

	if (!axis_db_result_is_null(rows, row, column))
		axis_db_result_get_boolean(rows, row, column, &value);
	return value;
}

static gchar *
key_of(const AxisImportTitleFiles *plan)
{
	/* A title with no owner (a series on disk that Axis does not manage): by
	 * its metadata title. */
	if (plan->owner_id <= 0 && plan->title_id > 0)
		return g_strdup_printf(AXIS_IMPORT_TITLE_FILES_KEY_PREFIX "%s:title-%" G_GINT64_FORMAT, plan->module,
			plan->title_id);
	return g_strdup_printf(AXIS_IMPORT_TITLE_FILES_KEY_PREFIX "%s:%" G_GINT64_FORMAT, plan->module, plan->owner_id);
}

/* The folder of a stored path ("" for its top), and its last name. */
static gchar *
dir_of(const gchar *rel)
{
	const gchar *slash = rel != NULL ? strrchr(rel, '/') : NULL;

	return slash != NULL ? g_strndup(rel, (gsize)(slash - rel)) : g_strdup("");
}

static const gchar *
base_of(const gchar *rel)
{
	const gchar *slash = rel != NULL ? strrchr(rel, '/') : NULL;

	return slash != NULL ? slash + 1 : rel != NULL ? rel : "";
}

/* A stored name without its extension. */
static gchar *
stem_of(const gchar *name)
{
	g_autofree gchar *ext = axis_import_extension(name, strlen(name));

	return ext != NULL ? g_strndup(name, strlen(name) - strlen(ext)) : g_strdup(name);
}

/* "Season 01/Harbour Lights - S01E01.mkv", as a person reads it. */
static gchar *
shown_path(const gchar *rel)
{
	return axis_library_name_display(rel);
}

/* "Harbour Lights (2024)/Season 01 in TV"; "the top of TV" for a root's own. */
static gchar *
folder_words(
	const gchar *dir,
	const gchar *root_name
){
	g_autofree gchar *shown = NULL;

	if (dir == NULL || dir[0] == '\0')
		return g_strdup_printf("the top of %s", root_name != NULL ? root_name : "its library folder");
	shown = axis_library_name_display(dir);
	return g_strdup_printf("%s in %s", shown, root_name != NULL ? root_name : "its library folder");
}

/* ── What a file is a file of ───────────────────────────────────── */

/* Every owner's link to @file_id: *@mine: the plan's title has it (@items:
 * what it holds then, when given); *@why: another title has it, in words
 * ("it is a file of Hearth (1995) too"); both may be unset. */
static gboolean
owners_of(
	AxisImport                  *self,
	AxisDbConn                  *conn,
	const gchar                 *module,
	gint64                       owner_id,
	gint64                       file_id,
	gboolean                    *mine,
	GArray                      *items,
	gchar                      **why,
	GError                     **error
){
	guint i;

	*mine = FALSE;
	*why = NULL;
	for (i = 0; i < self->owners->len; i++) {
		const AxisImportOwner *owner = &g_array_index(self->owners, AxisImportOwner, i);
		g_autoptr(AxisImportFileTitle) title = NULL;

		if (owner->info->file_title == NULL)
			continue;
		title = axis_import_file_title_new();
		if (!owner->info->file_title(owner->data, conn, file_id, title, error))
			return FALSE;
		if (title->owner_id <= 0)
			continue;
		if (owner_id > 0 && g_strcmp0(owner->info->module, module) == 0 && title->owner_id == owner_id) {
			*mine = TRUE;
			if (items != NULL && title->items != NULL)
				g_array_append_vals(items, title->items->data, title->items->len);
			continue;
		}
		if (*why == NULL)
			*why = g_strdup_printf("it is a file of %s", title->label != NULL ? title->label :
				title->title_label != NULL ? title->title_label : "another title");
	}
	return TRUE;
}

/* ── The review ─────────────────────────────────────────────────── */

#define FILE_COLUMNS \
	"lf.id, lf.root_id, lf.volume_id, r.rel_path, lf.rel_path, lf.inode, lf.size, lf.state, lf.nlink," \
	" lf.pinned_downloads, lf.kind, r.media_type, r.name, v.name, lf.base_name"
#define FILE_FROM \
	" FROM library_file lf JOIN library_root r ON r.id = lf.root_id JOIN volume v ON v.id = lf.volume_id"

enum
{
	C_ID, C_ROOT, C_VOLUME, C_ROOT_PATH, C_REL, C_INODE, C_SIZE, C_STATE, C_NLINK, C_PINNED_DOWNLOADS, C_KIND,
	C_MEDIA_TYPE, C_ROOT_NAME, C_VOLUME_NAME, C_BASE
};

/* One file of @rows, and why it stays by what the index says of it (%NULL:
 * nothing there keeps it). */
static AxisImportTitleFile *
file_of_row(
	AxisDbResult  *rows,
	guint          i,
	gchar        **why
){
	AxisImportTitleFile *f = g_new0(AxisImportTitleFile, 1);
	gint64 nlink = row_int(rows, i, C_NLINK);

	f->library_file_id = row_int(rows, i, C_ID);
	f->root_id = row_int(rows, i, C_ROOT);
	f->volume_id = row_int(rows, i, C_VOLUME);
	f->root_path = g_strdup(axis_db_result_get_text(rows, i, C_ROOT_PATH));
	f->rel_path = g_strdup(axis_db_result_get_text(rows, i, C_REL));
	f->inode = row_int(rows, i, C_INODE);
	f->size = row_int(rows, i, C_SIZE);
	f->volume_name = g_strdup(axis_db_result_get_text(rows, i, C_VOLUME_NAME));
	f->root_name = g_strdup(axis_db_result_get_text(rows, i, C_ROOT_NAME));
	f->items = g_array_new(FALSE, FALSE, sizeof(gint64));
	*why = NULL;
	if (g_strcmp0(axis_db_result_get_text(rows, i, C_MEDIA_TYPE), "downloads") == 0)
		*why = g_strdup("it lies in a downloads folder, where a download client or an import may still use it");
	else if (g_strcmp0(axis_db_result_get_text(rows, i, C_KIND), "symlink") == 0)
		*why = g_strdup("it is a symbolic link, and Axis deletes nothing through a link");
	else if (g_strcmp0(axis_db_result_get_text(rows, i, C_STATE), "present") != 0)
		*why = g_strdup("the last scan did not find it on its disk");
	else if (nlink != 1 || row_bool(rows, i, C_PINNED_DOWNLOADS))
		*why = g_strdup("it has another name on its disk (a hard link, as a download that still seeds has): "
			"deleting this name would free no space, so Axis leaves it");
	return f;
}

static void
count_disk(
	AxisImportTitleFiles      *plan,
	const AxisImportTitleFile *f
){
	const gchar *name = f->volume_name != NULL ? f->volume_name : "a disk";
	AxisImportTitleDisk *disk = NULL;
	guint i;

	for (i = 0; i < plan->disks->len && disk == NULL; i++) {
		AxisImportTitleDisk *d = g_ptr_array_index(plan->disks, i);

		if (g_strcmp0(d->name, name) == 0)
			disk = d;
	}
	if (disk == NULL) {
		disk = g_new0(AxisImportTitleDisk, 1);
		disk->name = g_strdup(name);
		g_ptr_array_add(plan->disks, disk);
	}
	disk->files++;
	disk->bytes += (guint64)MAX(f->size, 0);
}

static void
take(
	AxisImportTitleFiles *plan,
	AxisImportTitleFile  *f
){
	if (f->video_id == 0)
		plan->n_videos++;
	plan->bytes += (guint64)MAX(f->size, 0);
	count_disk(plan, f);
	g_ptr_array_add(plan->take, f);
}

static void
leave(
	AxisImportTitleFiles *plan,
	AxisImportTitleFile  *f,
	gchar                *why
){
	g_free(f->left);
	f->left = why;
	g_ptr_array_add(plan->left, f);
}

/* The subtitles of the videos of @plan taken from the folder @dir of
 * @root_id: read from the index once, each judged; added after its video
 * (@order: the files taken so far, rebuilt in the order video, its
 * subtitles). */
static gboolean
subtitles_in(
	AxisImport            *self,
	AxisDbConn            *conn,
	AxisImportTitleFiles  *plan,
	gint64                 root_id,
	const gchar           *dir,
	GHashTable            *claimed,
	GHashTable            *subs_of,
	GError               **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GPtrArray) names = g_ptr_array_new();
	g_autofree gchar *root = axis_import_int_text(root_id);
	const gchar *params[2];
	guint i;
	guint j;

	params[0] = root;
	params[1] = dir;
	if (!axis_db_conn_exec(conn, "SELECT " FILE_COLUMNS FILE_FROM " WHERE lf.root_id = $1::bigint"
	        " AND lf.dir_hash = library_path_hash($2::text) AND library_dir_of(lf.rel_path) = $2::text"
	        " ORDER BY lf.rel_path, lf.id LIMIT " G_STRINGIFY(DIR_FILES_MAX), 2, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++)
		g_ptr_array_add(names, (gpointer)axis_db_result_get_text(rows, i, C_BASE));
	/* Each video of the plan in this folder, by its own name. */
	for (j = 0; j < plan->take->len; j++) {
		AxisImportTitleFile *video = g_ptr_array_index(plan->take, j);
		g_autofree gchar *vdir = NULL;
		g_autofree gchar *stem = NULL;
		GPtrArray *subs;

		if (video->video_id != 0 || video->root_id != root_id)
			continue;
		vdir = dir_of(video->rel_path);
		if (strcmp(vdir, dir) != 0)
			continue;
		stem = stem_of(base_of(video->rel_path));
		subs = g_hash_table_lookup(subs_of, &video->library_file_id);
		for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
			gint64 id = row_int(rows, i, C_ID);
			const gchar *base = axis_db_result_get_text(rows, i, C_BASE);
			AxisImportTitleFile *sub;
			gchar *why = NULL;
			gboolean mine = FALSE;
			gint64 *key;

			if (g_strcmp0(axis_db_result_get_text(rows, i, C_KIND), "subtitle") != 0 || base == NULL ||
			    g_hash_table_contains(claimed, &id) || !axis_import_subtitle_of(base, stem, names))
				continue;
			sub = file_of_row(rows, i, &why);
			sub->video_id = video->library_file_id;
			sub->label = g_strdup(video->label);
			g_array_append_vals(sub->items, video->items->data, video->items->len);
			sub->folders = video->folders;
			sub->no_item = video->no_item;
			if (why == NULL && !owners_of(self, conn, plan->module, 0, id, &mine, NULL, &why, error)) {
				axis_import_title_file_free(sub);
				return FALSE;
			}
			key = g_new(gint64, 1);
			*key = id;
			g_hash_table_add(claimed, key);
			if (why != NULL)
				leave(plan, sub, why);
			else
				g_ptr_array_add(subs, sub);
		}
	}
	return TRUE;
}

/* What else the index has in the folders the files are in, which stays: for
 * each video, below the highest folder that may go (deep), or in its own
 * folder (not deep) when none may. */
typedef struct
{
	gint64    root_id;
	gchar    *top;
	gboolean  deep;
} Scope;

static void
scope_free(Scope *scope)
{
	g_free(scope->top);
	g_free(scope);
}

static gboolean
within(
	const gchar *path,
	const gchar *top
){
	gsize n = strlen(top);

	return strcmp(path, top) == 0 || (strncmp(path, top, n) == 0 && path[n] == '/');
}

static GPtrArray *
scopes_of(const GPtrArray *files)
{
	GPtrArray *scopes = g_ptr_array_new_with_free_func((GDestroyNotify)scope_free);
	guint i;
	guint j;

	for (i = 0; i < files->len; i++) {
		const AxisImportTitleFile *f = g_ptr_array_index(files, i);
		g_autofree gchar *dir = dir_of(f->rel_path);
		Scope *scope;

		if (dir[0] == '\0')
			continue;
		scope = g_new0(Scope, 1);
		scope->root_id = f->root_id;
		scope->deep = f->folders > 0;
		if (f->folders >= 2 && strchr(dir, '/') != NULL)
			scope->top = dir_of(dir);
		else
			scope->top = g_strdup(dir);
		g_ptr_array_add(scopes, scope);
	}
	/* Those inside another deep one go. */
	for (i = 0; i < scopes->len; i++) {
		Scope *a = g_ptr_array_index(scopes, i);
		gboolean inside = FALSE;

		for (j = 0; j < scopes->len && !inside; j++) {
			Scope *b = g_ptr_array_index(scopes, j);

			if (i == j || a->root_id != b->root_id)
				continue;
			if (b->deep && within(a->top, b->top) && (strcmp(a->top, b->top) != 0 || !a->deep || j < i))
				inside = TRUE;
			else if (!b->deep && !a->deep && strcmp(a->top, b->top) == 0 && j < i)
				inside = TRUE;
		}
		if (inside) {
			g_ptr_array_remove_index(scopes, i);
			i--;
		}
	}
	return scopes;
}

static gboolean
others_in(
	AxisDbConn            *conn,
	AxisImportTitleFiles  *plan,
	GError               **error
){
	g_autoptr(GPtrArray) scopes = NULL;
	g_autoptr(GString) skip = g_string_new("{");
	guint i;

	for (i = 0; i < plan->take->len; i++) {
		const AxisImportTitleFile *f = g_ptr_array_index(plan->take, i);

		g_string_append_printf(skip, "%s%" G_GINT64_FORMAT, skip->len > 1 ? "," : "", f->library_file_id);
	}
	for (i = 0; i < plan->left->len; i++) {
		const AxisImportTitleFile *f = g_ptr_array_index(plan->left, i);

		g_string_append_printf(skip, "%s%" G_GINT64_FORMAT, skip->len > 1 ? "," : "", f->library_file_id);
	}
	g_string_append_c(skip, '}');
	/* The scopes of the files that go, and of those that stay (their folder
	 * is the same, and holds them). */
	{
		g_autoptr(GPtrArray) all = g_ptr_array_new();

		for (i = 0; i < plan->take->len; i++)
			g_ptr_array_add(all, g_ptr_array_index(plan->take, i));
		scopes = scopes_of(all);
	}
	for (i = 0; i < scopes->len; i++) {
		const Scope *scope = g_ptr_array_index(scopes, i);
		g_autoptr(AxisDbResult) rows = NULL;
		g_autofree gchar *root = axis_import_int_text(scope->root_id);
		const gchar *params[3];
		guint j;

		params[0] = root;
		params[1] = scope->top;
		params[2] = skip->str;
		if (!axis_db_conn_exec(conn, scope->deep ?
		        "SELECT lf.rel_path, count(*) OVER () FROM library_file lf WHERE lf.root_id = $1::bigint"
		        " AND starts_with(lf.rel_path, $2::text || '/')"
		        " AND left(lf.rel_path, 600) COLLATE \"C\" >= left($2::text || '/', 600)"
		        " AND (length($2::text) >= 599 OR left(lf.rel_path, 600) COLLATE \"C\" < $2::text || '0')"
		        " AND lf.id <> ALL ($3::bigint[]) ORDER BY lf.rel_path LIMIT " G_STRINGIFY(AXIS_IMPORT_TITLE_FILES_NAMED) :
		        "SELECT lf.rel_path, count(*) OVER () FROM library_file lf WHERE lf.root_id = $1::bigint"
		        " AND lf.dir_hash = library_path_hash($2::text) AND library_dir_of(lf.rel_path) = $2::text"
		        " AND lf.id <> ALL ($3::bigint[]) ORDER BY lf.rel_path LIMIT " G_STRINGIFY(AXIS_IMPORT_TITLE_FILES_NAMED),
		        3, params, &rows, error))
			return FALSE;
		if (axis_db_result_get_n_rows(rows) > 0)
			plan->n_others += (guint)CLAMP(row_int(rows, 0, 1), 0, G_MAXINT32);
		for (j = 0; j < axis_db_result_get_n_rows(rows) && plan->others->len < AXIS_IMPORT_TITLE_FILES_NAMED; j++)
			g_ptr_array_add(plan->others, shown_path(axis_db_result_get_text(rows, j, 0)));
	}
	return TRUE;
}

/* What stands in the way of the whole deletion, first of all: another
 * deletion of the title's files, an import of the title. */
static gboolean
busy_title(
	AxisDbConn            *conn,
	AxisImportTitleFiles  *plan,
	GError               **error
){
	g_autoptr(AxisDbResult) jobs = NULL;
	g_autoptr(AxisDbResult) imports = NULL;
	g_autofree gchar *key = key_of(plan);
	g_autofree gchar *owner = axis_import_int_text(plan->owner_id);
	g_autofree gchar *title = axis_import_int_text(plan->title_id);
	const gchar *params[3];
	const gchar *state;

	params[0] = key;
	if (!axis_db_conn_exec(conn, "SELECT id FROM job WHERE dedupe_key = $1 AND state IN ('queued', 'running')"
	        " ORDER BY id LIMIT 1", 1, params, &jobs, error))
		return FALSE;
	if (axis_db_result_get_n_rows(jobs) > 0) {
		plan->job_id = row_int(jobs, 0, 0);
		plan->busy = g_strdup_printf("A deletion of files of %s is under way already. Let it finish, then look again.",
			plan->title_label != NULL ? plan->title_label : "this title");
		return TRUE;
	}
	params[0] = plan->module;
	params[1] = owner;
	params[2] = title;
	if (!axis_db_conn_exec(conn, "SELECT id, state FROM import WHERE module = $1 AND (owner_id = $2::bigint"
	        " OR ($3::bigint > 0 AND title_id = $3::bigint)) AND state IN ('waiting', 'running', 'blocked', 'partial')"
	        " ORDER BY id LIMIT 1", 3, params, &imports, error))
		return FALSE;
	if (axis_db_result_get_n_rows(imports) == 0)
		return TRUE;
	state = axis_db_result_get_text(imports, 0, 1);
	plan->import_id = row_int(imports, 0, 0);
	plan->busy = g_strdup_printf("An import of %s is open (%s). It may place files where these are. "
		"Let it finish, or dismiss it on its page, then look again.", plan->title_label != NULL ? plan->title_label :
		"this title", g_strcmp0(state, "running") == 0 ? "running" :
		g_strcmp0(state, "blocked") == 0 ? "waiting for a person to decide" : g_strcmp0(state, "partial") == 0 ?
		"partly imported" : "waiting to go on");
	return TRUE;
}

/* The disks of the files taken: each must be there and writable now. */
static void
busy_disks(
	AxisImport            *self,
	AxisImportTitleFiles  *plan
){
	g_autoptr(GHashTable) seen = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	guint i;

	if (plan->busy != NULL || plan->take->len == 0)
		return;
	if (axis_storage_is_read_only_mode(self->storage)) {
		plan->busy = g_strdup("Read-only storage is on (Settings, Storage), and Axis moves no file while it is. Turn "
			"it off to delete these files.");
		return;
	}
	for (i = 0; i < plan->take->len && plan->busy == NULL; i++) {
		const AxisImportTitleFile *f = g_ptr_array_index(plan->take, i);
		g_autoptr(AxisVolumeInfo) volume = NULL;
		const gchar *name;
		gint64 *key;

		if (g_hash_table_contains(seen, &f->volume_id))
			continue;
		key = g_new(gint64, 1);
		*key = f->volume_id;
		g_hash_table_add(seen, key);
		volume = axis_storage_get_volume(self->storage, f->volume_id);
		name = volume != NULL && volume->name != NULL ? volume->name : "its disk";
		if (volume == NULL)
			plan->busy = g_strdup("A disk these files are on is not one Axis knows any more. Nothing can be deleted.");
		else if (volume->state == AXIS_VOLUME_OFFLINE)
			plan->busy = g_strdup_printf("The disk %s is offline, and Axis deletes nothing on a disk that is away. "
				"When it is back, look again.", name);
		else if (volume->state == AXIS_VOLUME_MISMATCH)
			plan->busy = g_strdup_printf("Something else is where the disk %s should be, and Axis deletes nothing "
				"there. Put it right under Storage, then look again.", name);
		else if (volume->state == AXIS_VOLUME_READ_ONLY)
			plan->busy = g_strdup_printf("The disk %s is mounted read-only, so nothing on it can be moved.", name);
	}
}

gboolean
axis_import_title_files_judge(
	AxisImport            *self,
	AxisDbConn            *conn,
	AxisImportTitleFiles  *plan,
	const GPtrArray       *videos,
	GError               **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GString) ids = g_string_new("{");
	g_autoptr(GString) text = g_string_new("title-files");
	g_autoptr(GHashTable) by_id = g_hash_table_new(g_int64_hash, g_int64_equal);
	g_autoptr(GHashTable) claimed = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	g_autoptr(GHashTable) subs_of = g_hash_table_new_full(g_int64_hash, g_int64_equal, NULL,
		(GDestroyNotify)g_ptr_array_unref);
	g_autoptr(GHashTable) dirs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autoptr(GHashTable) folders = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autoptr(GPtrArray) videos_taken = NULL;
	AxisImportSettings settings;
	const gchar *params[1];
	guint i;

	g_return_val_if_fail(self != NULL && conn != NULL && plan != NULL && videos != NULL, FALSE);

	axis_import_settings_read(self, &settings);
	plan->retention_s = settings.retention_s;
	axis_import_settings_clear(&settings);
	if (!busy_title(conn, plan, error))
		return FALSE;
	for (i = 0; i < videos->len; i++) {
		AxisImportTitleVideo *video = g_ptr_array_index(videos, i);

		g_hash_table_insert(by_id, &video->library_file_id, video);
		g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", video->library_file_id);
	}
	g_string_append_c(ids, '}');
	params[0] = ids->str;
	if (!axis_db_conn_exec(conn, "SELECT " FILE_COLUMNS FILE_FROM " WHERE lf.id = ANY ($1::bigint[])"
	        " ORDER BY r.name, lf.rel_path, lf.id", 1, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		gint64 id = row_int(rows, i, C_ID);
		AxisImportTitleVideo *video = g_hash_table_lookup(by_id, &id);
		AxisImportTitleFile *f;
		gchar *why = NULL;
		gboolean mine = FALSE;
		gint64 *key;

		if (video == NULL)
			continue;
		f = file_of_row(rows, i, &why);
		f->label = g_strdup(video->label);
		g_array_append_vals(f->items, video->items->data, video->items->len);
		f->folders = video->folders;
		f->no_item = video->no_item;
		f->tied_title_id = video->tied_title_id;
		if (video->left != NULL) {
			g_free(why);
			why = g_strdup(video->left);
		}
		if (why == NULL && !owners_of(self, conn, plan->module, plan->owner_id, id, &mine, NULL, &why, error)) {
			axis_import_title_file_free(f);
			return FALSE;
		}
		key = g_new(gint64, 1);
		*key = id;
		g_hash_table_add(claimed, key);
		if (why != NULL) {
			leave(plan, f, why);
			continue;
		}
		g_ptr_array_add(plan->take, f);
		g_hash_table_insert(subs_of, &f->library_file_id, g_ptr_array_new_with_free_func(
			(GDestroyNotify)axis_import_title_file_free));
		{
			g_autofree gchar *dir = dir_of(f->rel_path);
			gchar *dkey = g_strdup_printf("%" G_GINT64_FORMAT "/%s", f->root_id, dir);

			if (!g_hash_table_contains(dirs, dkey)) {
				g_hash_table_add(dirs, dkey);
				if (!subtitles_in(self, conn, plan, f->root_id, dir, claimed, subs_of, error))
					return FALSE;
			} else {
				g_free(dkey);
			}
		}
	}
	/* The files taken in order: each video, then its subtitles.  (A
	 * subtitles_in() of a later folder only adds to the videos of that
	 * folder, all of which were read before it.) */
	videos_taken = g_ptr_array_new();
	for (i = 0; i < plan->take->len; i++)
		g_ptr_array_add(videos_taken, g_ptr_array_index(plan->take, i));
	g_ptr_array_set_free_func(plan->take, NULL);
	g_ptr_array_set_size(plan->take, 0);
	g_ptr_array_set_free_func(plan->take, (GDestroyNotify)axis_import_title_file_free);
	for (i = 0; i < videos_taken->len; i++) {
		AxisImportTitleFile *video = g_ptr_array_index(videos_taken, i);
		GPtrArray *subs = g_hash_table_lookup(subs_of, &video->library_file_id);
		guint j;

		take(plan, video);
		for (j = 0; subs != NULL && j < subs->len; j++)
			take(plan, g_ptr_array_index(subs, j));
		if (subs != NULL)
			g_ptr_array_set_free_func(subs, NULL);
	}
	/* The folders they are in, as shown. */
	for (i = 0; i < plan->take->len; i++) {
		const AxisImportTitleFile *f = g_ptr_array_index(plan->take, i);
		g_autofree gchar *dir = dir_of(f->rel_path);
		g_autoptr(AxisDbResult) root = NULL;
		gchar *fkey = g_strdup_printf("%" G_GINT64_FORMAT "/%s", f->root_id, dir);
		g_autofree gchar *rid = axis_import_int_text(f->root_id);
		const gchar *rparams[1];

		if (g_hash_table_contains(folders, fkey)) {
			g_free(fkey);
			continue;
		}
		g_hash_table_add(folders, fkey);
		plan->n_folders++;
		if (plan->folders->len >= FOLDERS_NAMED)
			continue;
		rparams[0] = rid;
		if (!axis_db_conn_exec(conn, "SELECT name FROM library_root WHERE id = $1::bigint", 1, rparams, &root, error))
			return FALSE;
		g_ptr_array_add(plan->folders, folder_words(dir, axis_db_result_get_n_rows(root) > 0 ?
			axis_db_result_get_text(root, 0, 0) : NULL));
	}
	if (!others_in(conn, plan, error))
		return FALSE;
	/* What stands in the way, in order.  The job's payload holds every file
	 * (its path, its label and a few numbers): long paths fill it before the
	 * count does, so its size is bounded too, with room to spare. */
	{
		gsize bytes = 0;

		for (i = 0; i < plan->take->len; i++) {
			const AxisImportTitleFile *f = g_ptr_array_index(plan->take, i);

			bytes += 2 * strlen(f->rel_path) + (f->label != NULL ? 2 * strlen(f->label) : 0) + 200 +
				20 * (f->items != NULL ? f->items->len : 0);
		}
		if (plan->busy == NULL && (plan->take->len > AXIS_IMPORT_TITLE_FILES_MAX ||
		    bytes > AXIS_JOB_MAX_PAYLOAD_BYTES / 4 * 3))
			plan->busy = g_strdup_printf("There are too many files to delete at once (%u; at most %u, fewer with long "
				"names). Delete them a season at a time.", plan->take->len, (guint)AXIS_IMPORT_TITLE_FILES_MAX);
	}
	busy_disks(self, plan);
	for (i = 0; i < plan->take->len && plan->busy == NULL; i++) {
		const AxisImportTitleFile *f = g_ptr_array_index(plan->take, i);
		gboolean converting = FALSE;

		if (!axis_import_converting(conn, f->library_file_id, &converting, error))
			return FALSE;
		if (converting) {
			g_autofree gchar *shown = shown_path(f->rel_path);

			plan->busy = g_strdup_printf("A conversion of %s is under way, and its result takes the file's place. Let "
				"it finish, then look again.", shown);
		}
	}
	/* What a deletion must find unchanged. */
	g_string_append_printf(text, "|%s|%" G_GINT64_FORMAT "|%d", plan->module, plan->owner_id, plan->season);
	for (i = 0; i < plan->take->len; i++) {
		const AxisImportTitleFile *f = g_ptr_array_index(plan->take, i);

		g_string_append_printf(text, "|t%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT ":%"
			G_GINT64_FORMAT ":%s", f->library_file_id, f->inode, f->size, f->video_id, f->rel_path);
	}
	for (i = 0; i < plan->left->len; i++) {
		const AxisImportTitleFile *f = g_ptr_array_index(plan->left, i);

		g_string_append_printf(text, "|l%" G_GINT64_FORMAT ":%s", f->library_file_id, f->left);
	}
	g_string_append_printf(text, "|o%u", plan->n_others);
	g_free(plan->digest);
	plan->digest = g_compute_checksum_for_string(G_CHECKSUM_MD5, text->str, -1);
	return TRUE;
}

/* ── The job ────────────────────────────────────────────────────── */

gboolean
axis_import_title_files_enqueue(
	AxisImport            *self,
	AxisDbConn            *conn,
	AxisImportTitleFiles  *plan,
	const gchar           *user,
	gboolean               removed,
	GError               **error
){
	g_autoptr(JsonObject) payload = json_object_new();
	g_autofree gchar *key = key_of(plan);
	JsonArray *files = json_array_new();
	JsonArray *left = json_array_new();
	AxisJobSpec spec;
	gboolean created = FALSE;
	guint i;

	g_return_val_if_fail(self != NULL && conn != NULL && plan != NULL, FALSE);

	if (plan->busy != NULL || plan->take->len == 0) {
		json_array_unref(files);
		json_array_unref(left);
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_REFUSED, plan->busy != NULL ? plan->busy :
			"There is no file to delete.");
		return FALSE;
	}
	json_object_set_string_member(payload, "module", plan->module);
	json_object_set_int_member(payload, "owner_id", plan->owner_id);
	json_object_set_int_member(payload, "season", plan->season);
	json_object_set_int_member(payload, "title_id", plan->title_id);
	json_object_set_string_member(payload, "title_label", plan->title_label != NULL ? plan->title_label : "");
	json_object_set_string_member(payload, "label", plan->label != NULL ? plan->label : "");
	if (user != NULL)
		json_object_set_string_member(payload, "user", user);
	json_object_set_boolean_member(payload, "removed", removed);
	json_object_set_int_member(payload, "retention_s", plan->retention_s);
	for (i = 0; i < plan->take->len; i++) {
		const AxisImportTitleFile *f = g_ptr_array_index(plan->take, i);
		JsonObject *o = json_object_new();
		JsonArray *items = json_array_new();
		guint j;

		json_object_set_int_member(o, "id", f->library_file_id);
		json_object_set_int_member(o, "inode", f->inode);
		json_object_set_int_member(o, "size", f->size);
		json_object_set_string_member(o, "rel", f->rel_path);
		if (f->video_id != 0)
			json_object_set_int_member(o, "video", f->video_id);
		if (f->label != NULL)
			json_object_set_string_member(o, "label", f->label);
		for (j = 0; f->items != NULL && j < f->items->len; j++)
			json_array_add_int_element(items, g_array_index(f->items, gint64, j));
		json_object_set_array_member(o, "items", items);
		json_object_set_int_member(o, "folders", f->folders);
		if (f->no_item)
			json_object_set_boolean_member(o, "no_item", TRUE);
		if (f->tied_title_id > 0)
			json_object_set_int_member(o, "tied", f->tied_title_id);
		json_array_add_object_element(files, o);
	}
	json_object_set_array_member(payload, "files", files);
	for (i = 0; i < plan->left->len && i < LEFT_NAMED; i++) {
		const AxisImportTitleFile *f = g_ptr_array_index(plan->left, i);
		g_autofree gchar *shown = shown_path(f->rel_path);
		g_autofree gchar *line = g_strdup_printf("%s (%s)", shown, f->left);

		json_array_add_string_element(left, line);
	}
	json_object_set_array_member(payload, "left", left);
	json_object_set_int_member(payload, "n_left", plan->left->len);
	memset(&spec, 0, sizeof(spec));
	spec.kind = AXIS_IMPORT_TITLE_FILES_KIND;
	spec.queue = AXIS_JOB_MAINTENANCE_QUEUE;
	spec.payload = payload;
	spec.priority = 10;
	spec.dedupe_key = key;
	spec.max_attempts = 1;
	if (!axis_job_enqueue(conn, &spec, &plan->job_id, &created, error))
		return FALSE;
	if (!created) {
		g_set_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_BUSY, "A deletion of files of %s is under way already "
			"(/jobs/%" G_GINT64_FORMAT ").", plan->title_label != NULL ? plan->title_label : "this title", plan->job_id);
		return FALSE;
	}
	return TRUE;
}

/* One file of the payload. */
typedef struct
{
	gint64   id;
	gint64   inode;
	gint64   size;
	gchar   *rel;
	gint64   video;
	gchar   *label;
	GArray  *items;
	guint    folders;
	gint64   tied;	/* identification alone ties it to this title */
} Wanted;

static void
wanted_free(Wanted *w)
{
	g_free(w->rel);
	g_free(w->label);
	g_clear_pointer(&w->items, g_array_unref);
	g_free(w);
}

typedef enum
{
	OUT_NONE,
	OUT_MOVED,
	OUT_GONE,
	OUT_LEFT,
	OUT_STOP
} Outcome;

/* The job's own state. */
typedef struct
{
	AxisImport             *self;
	const AxisImportOwner  *owner;
	const gchar            *module;
	gint64                  owner_id;
	gint                    season;
	gint64                  title_id;
	const gchar            *title_label;
	const gchar            *label;
	const gchar            *user;
	gboolean                removed;
	GHashTable             *allowed;	/* season: the episodes reviewed */
	/* What was done. */
	GHashTable             *outcome_of;	/* gint64 id -> Outcome */
	GPtrArray              *left;	/* "name (why)" */
	GPtrArray              *disks;	/* names of the disks moved onto */
	GPtrArray              *moved;	/* Wanted (borrowed) of the files moved */
	GHashTable             *where;	/* gint64 id -> root and volume, for the folders */
	GPtrArray              *moved_shown;	/* the first files moved, as a person reads them */
	gchar                  *stop;	/* why it stopped */
} Job;

typedef struct
{
	gint64  root_id;
	gint64  volume_id;
	gchar  *root_path;
	gchar  *rel;
	guint   folders;
} Place;

static void
place_free(Place *place)
{
	g_free(place->root_path);
	g_free(place->rel);
	g_free(place);
}

static gint64
member_int(
	JsonObject  *o,
	const gchar *name
){
	JsonNode *node = o != NULL && json_object_has_member(o, name) ? json_object_get_member(o, name) : NULL;

	if (node == NULL || !JSON_NODE_HOLDS_VALUE(node) || json_node_get_value_type(node) != G_TYPE_INT64)
		return 0;
	return json_node_get_int(node);
}

static const gchar *
member_text(
	JsonObject  *o,
	const gchar *name
){
	JsonNode *node = o != NULL && json_object_has_member(o, name) ? json_object_get_member(o, name) : NULL;

	if (node == NULL || !JSON_NODE_HOLDS_VALUE(node) || json_node_get_value_type(node) != G_TYPE_STRING)
		return NULL;
	return json_node_get_string(node);
}

static gboolean
member_bool(
	JsonObject  *o,
	const gchar *name
){
	JsonNode *node = o != NULL && json_object_has_member(o, name) ? json_object_get_member(o, name) : NULL;

	if (node == NULL || !JSON_NODE_HOLDS_VALUE(node) || json_node_get_value_type(node) != G_TYPE_BOOLEAN)
		return FALSE;
	return json_node_get_boolean(node);
}

static GPtrArray *
wanted_of(JsonObject *payload)
{
	JsonNode *node = payload != NULL && json_object_has_member(payload, "files") ?
		json_object_get_member(payload, "files") : NULL;
	JsonArray *files;
	GPtrArray *out;
	guint i;

	if (node == NULL || !JSON_NODE_HOLDS_ARRAY(node))
		return NULL;
	files = json_node_get_array(node);
	out = g_ptr_array_new_with_free_func((GDestroyNotify)wanted_free);
	for (i = 0; i < json_array_get_length(files); i++) {
		JsonNode *e = json_array_get_element(files, i);
		JsonObject *o = JSON_NODE_HOLDS_OBJECT(e) ? json_node_get_object(e) : NULL;
		JsonNode *items = o != NULL && json_object_has_member(o, "items") ? json_object_get_member(o, "items") : NULL;
		Wanted *w;
		guint j;

		if (o == NULL || member_int(o, "id") <= 0 || member_int(o, "inode") <= 0 || member_text(o, "rel") == NULL) {
			g_ptr_array_unref(out);
			return NULL;
		}
		w = g_new0(Wanted, 1);
		w->id = member_int(o, "id");
		w->inode = member_int(o, "inode");
		w->size = member_int(o, "size");
		w->rel = g_strdup(member_text(o, "rel"));
		w->video = member_int(o, "video");
		w->label = g_strdup(member_text(o, "label"));
		w->folders = (guint)CLAMP(member_int(o, "folders"), 0, 2);
		w->tied = MAX(member_int(o, "tied"), 0);
		w->items = g_array_new(FALSE, FALSE, sizeof(gint64));
		if (items != NULL && JSON_NODE_HOLDS_ARRAY(items)) {
			JsonArray *a = json_node_get_array(items);

			for (j = 0; j < json_array_get_length(a); j++) {
				JsonNode *n = json_array_get_element(a, j);
				gint64 v;

				if (!JSON_NODE_HOLDS_VALUE(n) || json_node_get_value_type(n) != G_TYPE_INT64)
					continue;
				v = json_node_get_int(n);
				g_array_append_val(w->items, v);
			}
		}
		g_ptr_array_add(out, w);
	}
	return out;
}

static void
note_left(
	Job          *job,
	const gchar  *rel,
	const gchar  *why
){
	g_autofree gchar *shown = shown_path(rel);

	g_ptr_array_add(job->left, g_strdup_printf("%s (%s)", shown, why));
}

static void
note_disk(
	Job         *job,
	const gchar *name
){
	guint i;

	for (i = 0; i < job->disks->len; i++)
		if (g_strcmp0(g_ptr_array_index(job->disks, i), name) == 0)
			return;
	g_ptr_array_add(job->disks, g_strdup(name != NULL ? name : "its disk"));
}

/* Whether an import of the title is open now: *@why says so. */
static gboolean
import_opened(
	Job          *job,
	AxisDbConn   *conn,
	gchar       **why,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *owner = axis_import_int_text(job->owner_id);
	g_autofree gchar *title = axis_import_int_text(job->title_id);
	const gchar *params[3];

	*why = NULL;
	params[0] = job->module;
	params[1] = owner;
	params[2] = title;
	if (!axis_db_conn_exec(conn, "SELECT id FROM import WHERE module = $1 AND (owner_id = $2::bigint"
	        " OR ($3::bigint > 0 AND title_id = $3::bigint)) AND state IN ('waiting', 'running', 'blocked', 'partial')"
	        " ORDER BY id LIMIT 1", 3, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) > 0)
		*why = g_strdup_printf("an import of %s opened (/imports/%s), and it may place files where these are",
			job->title_label, axis_db_result_get_text(rows, 0, 0));
	return TRUE;
}

/* One file, in its own transaction on @conn: taken (*@place: where it was),
 * or left, or the run stops (*@why says why for both). */
/* Whether identification still ties @file_id to the metadata title
 * @title_id (a unit linked to it holds the file). */
static gboolean
still_tied(
	AxisDbConn  *conn,
	gint64       file_id,
	gint64       title_id,
	gboolean    *tied,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *file = axis_import_int_text(file_id);
	g_autofree gchar *title = axis_import_int_text(title_id);
	const gchar *params[2];

	params[0] = file;
	params[1] = title;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM library_identity_file lif JOIN library_identity li"
	        " ON li.id = lif.identity_id AND li.state = 'linked' AND li.title_id = $2::bigint"
	        " WHERE lif.file_id = $1::bigint", 2, params, &rows, error))
		return FALSE;
	*tied = axis_db_result_get_n_rows(rows) > 0;
	return TRUE;
}

static gboolean
take_one(
	Job            *job,
	AxisDbConn     *conn,
	const Wanted   *w,
	Outcome        *outcome,
	gchar         **why,
	Place         **place,
	GError        **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GArray) items = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(AxisImportFileLink) link = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *id = axis_import_int_text(w->id);
	g_autofree gchar *disk = NULL;
	g_autofree gchar *recycle_label = NULL;
	g_autofree gchar *recycled = NULL;
	AxisImportTitleFile *f;
	AxisImportExisting existing;
	const gchar *params[1];
	gchar *other = NULL;
	gboolean mine = FALSE;
	gboolean converting = FALSE;
	gboolean moved = FALSE;
	gboolean ok = TRUE;
	gint64 row = 0;
	guint i;

	*outcome = OUT_NONE;
	*why = NULL;
	*place = NULL;
	memset(&existing, 0, sizeof(existing));
	if (!axis_db_conn_begin(conn, error))
		return FALSE;
	/* The title first, as an import and a link by hand take it, then the
	 * file's row: what would link the file waits for the end of this
	 * transaction, and then finds it gone. */
	if (!job->removed && job->owner->info->assign_lock != NULL &&
	    !job->owner->info->assign_lock(job->owner->data, conn, job->owner_id, error))
		return FALSE;
	if (!import_opened(job, conn, why, error))
		return FALSE;
	if (*why != NULL) {
		*outcome = OUT_STOP;
		goto out;
	}
	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT " FILE_COLUMNS FILE_FROM " WHERE lf.id = $1::bigint FOR UPDATE OF lf", 1,
	        params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) == 0) {
		*outcome = OUT_GONE;
		goto out;
	}
	if (row_int(rows, 0, C_INODE) != w->inode || row_int(rows, 0, C_SIZE) != w->size ||
	    g_strcmp0(axis_db_result_get_text(rows, 0, C_REL), w->rel) != 0) {
		*outcome = OUT_LEFT;
		*why = g_strdup("it changed since the review (it was renamed, replaced or written to)");
		goto out;
	}
	f = file_of_row(rows, 0, why);
	existing.library_file_id = f->library_file_id;
	existing.root_id = f->root_id;
	existing.volume_id = f->volume_id;
	existing.root_path = g_steal_pointer(&f->root_path);
	existing.rel_path = g_steal_pointer(&f->rel_path);
	existing.inode = f->inode;
	existing.size = f->size;
	disk = g_steal_pointer(&f->volume_name);
	axis_import_title_file_free(f);
	if (*why != NULL) {
		*outcome = OUT_LEFT;
		goto out;
	}
	/* Linked to nothing but what is deleted. */
	if (!owners_of(job->self, conn, job->module, job->removed ? 0 : job->owner_id, w->id, &mine, items, &other,
	        error)) {
		ok = FALSE;
		goto out;
	}
	if (other != NULL) {
		*outcome = OUT_LEFT;
		*why = other;
		goto out;
	}
	if (!job->removed && w->video == 0 && !mine && w->tied == 0) {
		*outcome = OUT_LEFT;
		*why = g_strdup("it is no longer a file of this series");
		goto out;
	}
	/* A file that identification alone tied to the title: still so. */
	if (w->tied > 0) {
		gboolean tied = FALSE;

		if (!still_tied(conn, w->id, w->tied, &tied, error)) {
			ok = FALSE;
			goto out;
		}
		if (!tied) {
			*outcome = OUT_LEFT;
			*why = g_strdup("Identify no longer ties it to this title");
			goto out;
		}
	}
	for (i = 0; mine && job->allowed != NULL && i < items->len; i++)
		if (!g_hash_table_contains(job->allowed, &g_array_index(items, gint64, i))) {
			*outcome = OUT_LEFT;
			*why = g_strdup("it holds an episode of another season now");
			goto out;
		}
	if (!axis_import_converting(conn, w->id, &converting, error)) {
		ok = FALSE;
		goto out;
	}
	if (converting) {
		*outcome = OUT_LEFT;
		*why = g_strdup("a conversion of it is under way");
		goto out;
	}
	/* (Tests: between the checks and the move.) */
	if (axis_import_hook(job->self, "title_files_checked", 0, w->id) != AXIS_IMPORT_HOOK_GO) {
		*outcome = OUT_STOP;
		*why = g_strdup("the test's hook stopped it");
		goto out;
	}
	/* What it goes back to when a person puts it back: a season's file to its
	 * episodes again; a removed title's to nothing. */
	if (!job->removed && mine && job->owner->info->file_link != NULL &&
	    !job->owner->info->file_link(job->owner->data, conn, job->owner_id, w->id, &link, error)) {
		ok = FALSE;
		goto out;
	}
	recycle_label = w->label != NULL && w->label[0] != '\0' ?
		g_strdup_printf("%s %s", job->title_label, w->label) : g_strdup(job->title_label);
	if (!axis_import_retire_duplicate(job->self, conn, &existing, recycle_label, job->user,
	        link != NULL ? job->module : NULL, link != NULL ? job->owner_id : 0, link, &row, &recycled, &moved,
	        &local)) {
		if (moved) {
			/* In the recycle folder; its record is the cleanup's. */
			*outcome = OUT_MOVED;
			*why = g_strdup(local->message);
		} else if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_READ_ONLY) ||
		    g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_UNAVAILABLE)) {
			*outcome = OUT_STOP;
			*why = g_strdup_printf("the disk %s cannot be written now (%s)", disk != NULL ? disk : "of a file",
				local->message);
		} else {
			*outcome = OUT_LEFT;
			*why = g_strdup(local->message);
		}
		goto out;
	}
	*outcome = OUT_MOVED;
	if (!axis_db_conn_commit(conn, &local)) {
		/* The move stands; its record is made again on a connection of its own
		 * (and else by the cleanup). */
		g_autoptr(GError) again = NULL;

		axis_db_conn_rollback(conn, NULL);
		if (!axis_import_record_duplicate(job->self, NULL, row, recycled, &existing, recycle_label, job->user,
		        &again)) {
			g_warning("title files: %s was moved into the recycle folder, but its record could not be made: %s; "
				"then: %s", w->rel, local->message, again->message);
			*why = g_strdup("the database could not be told at once");
		}
	}
out:
	axis_db_conn_rollback(conn, NULL);
	if (*outcome == OUT_MOVED) {
		note_disk(job, disk);
		*place = g_new0(Place, 1);
		(*place)->root_id = existing.root_id;
		(*place)->volume_id = existing.volume_id;
		(*place)->root_path = g_strdup(existing.root_path);
		(*place)->rel = g_strdup(existing.rel_path);
		(*place)->folders = w->folders;
	}
	g_free(existing.root_path);
	g_free(existing.rel_path);
	return ok;
}

/* ── Folders ────────────────────────────────────────────────────── */

typedef struct
{
	gint64    root_id;
	gint64    volume_id;
	gchar    *root_path;
	gchar    *dir;	/* in the root, stored form */
	gboolean  removed;
	gboolean  not_empty;
} Folder;

static void
folder_free(Folder *folder)
{
	g_free(folder->root_path);
	g_free(folder->dir);
	g_free(folder);
}

static guint
depth_of(const gchar *dir)
{
	guint n = 1;

	for (; *dir != '\0'; dir++)
		n += *dir == '/';
	return n;
}

static gint
deepest_first(
	gconstpointer a,
	gconstpointer b
){
	const Folder *x = *(const Folder *const *)a;
	const Folder *y = *(const Folder *const *)b;
	guint dx = depth_of(x->dir);
	guint dy = depth_of(y->dir);

	if (dx != dy)
		return dx > dy ? -1 : 1;
	if (x->root_id != y->root_id)
		return x->root_id < y->root_id ? -1 : 1;
	return strcmp(x->dir, y->dir);
}

static void
add_folder(
	GPtrArray    *folders,
	const Place  *place,
	const gchar  *dir
){
	guint i;
	Folder *folder;

	if (dir == NULL || dir[0] == '\0')
		return;
	for (i = 0; i < folders->len; i++) {
		Folder *f = g_ptr_array_index(folders, i);

		if (f->root_id == place->root_id && strcmp(f->dir, dir) == 0)
			return;
	}
	folder = g_new0(Folder, 1);
	folder->root_id = place->root_id;
	folder->volume_id = place->volume_id;
	folder->root_path = g_strdup(place->root_path);
	folder->dir = g_strdup(dir);
	g_ptr_array_add(folders, folder);
}

/* Whether @folder is a library folder, or holds one: never removed. */
static gboolean
holds_root(
	AxisDbConn    *conn,
	const Folder  *folder,
	gboolean      *holds,
	GError       **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *volume = axis_import_int_text(folder->volume_id);
	g_autofree gchar *full = folder->root_path != NULL && folder->root_path[0] != '\0' ?
		g_strdup_printf("%s/%s", folder->root_path, folder->dir) : g_strdup(folder->dir);
	const gchar *params[2];

	params[0] = volume;
	params[1] = full;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM library_root WHERE volume_id = $1::bigint AND (rel_path = $2::text"
	        " OR starts_with(rel_path, $2::text || '/')) LIMIT 1", 2, params, &rows, error))
		return FALSE;
	*holds = axis_db_result_get_n_rows(rows) > 0;
	return TRUE;
}

/* The folder alone, when it is empty, through the disk's write guard. */
static gboolean
remove_folder(
	AxisImport  *self,
	Folder      *folder,
	GError     **error
){
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_auto(GStrv) parts = axis_import_stored_parts(folder->dir);
	AxisVolumeFolderOutcome gone = AXIS_VOLUME_FOLDER_GONE;
	struct stat st;
	guint n;
	gint root;
	gint parent;
	gboolean ok;

	if (parts == NULL || (n = g_strv_length(parts)) == 0) {
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "A recorded path is not valid.");
		return FALSE;
	}
	guard = axis_volume_guard_acquire(self->storage, folder->volume_id, AXIS_VOLUME_INTENT_WRITE, error);
	if (guard == NULL)
		return FALSE;
	root = axis_volume_guard_open_dir(guard, folder->root_path, error);
	if (root < 0)
		return FALSE;
	parent = axis_import_open_below(root, parts, n - 1, axis_volume_guard_get_dev(guard), error);
	close(root);
	if (parent < 0)
		return FALSE;
	if (fstatat(parent, parts[n - 1], &st, AT_SYMLINK_NOFOLLOW) != 0) {
		gint saved = errno;

		close(parent);
		if (saved == ENOENT)
			return TRUE;
		g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved), "%s", g_strerror(saved));
		return FALSE;
	}
	if (!S_ISDIR(st.st_mode)) {
		close(parent);
		folder->not_empty = TRUE;
		return TRUE;
	}
	ok = axis_volume_write_remove_empty_folder(guard, parent, parts[n - 1], (guint64)st.st_ino, &gone, error);
	close(parent);
	if (!ok)
		return FALSE;
	folder->removed = gone == AXIS_VOLUME_FOLDER_REMOVED;
	folder->not_empty = gone == AXIS_VOLUME_FOLDER_NOT_EMPTY || gone == AXIS_VOLUME_FOLDER_NOT_FOLDER ||
		gone == AXIS_VOLUME_FOLDER_CHANGED || gone == AXIS_VOLUME_FOLDER_OTHER_FS;
	return TRUE;
}

/* The folders the files moved from, when they are empty now: each file's own
 * (folders 1 or 2) and the one above it (2), deepest first, never a library
 * folder; *@kept: what still holds anything, said with what the index has
 * in it. */
static void
remove_folders(
	Job           *job,
	AxisDbConn    *conn,
	guint         *removed,
	GPtrArray     *kept
){
	g_autoptr(GPtrArray) folders = g_ptr_array_new_with_free_func((GDestroyNotify)folder_free);
	GHashTableIter iter;
	gpointer value;
	guint i;

	g_hash_table_iter_init(&iter, job->where);
	while (g_hash_table_iter_next(&iter, NULL, &value)) {
		const Place *place = value;
		g_autofree gchar *dir = dir_of(place->rel);

		if (place->folders >= 1)
			add_folder(folders, place, dir);
		if (place->folders >= 2 && strchr(dir, '/') != NULL) {
			g_autofree gchar *up = dir_of(dir);

			add_folder(folders, place, up);
		}
	}
	g_ptr_array_sort(folders, deepest_first);
	for (i = 0; i < folders->len; i++) {
		Folder *folder = g_ptr_array_index(folders, i);
		g_autoptr(GError) local = NULL;
		gboolean holds = TRUE;

		if (!holds_root(conn, folder, &holds, &local) || holds) {
			if (local != NULL)
				g_debug("title files: a folder was not looked at: %s", local->message);
			continue;
		}
		if (!remove_folder(job->self, folder, &local)) {
			g_autofree gchar *shown = axis_library_name_display(folder->dir);

			g_debug("title files: %s was not removed: %s", shown, local->message);
			folder->not_empty = TRUE;
			continue;
		}
		if (folder->removed)
			(*removed)++;
	}
	/* What stays, and what the index has in it (deepest first: a folder above
	 * one that stays holds it). */
	for (i = 0; i < folders->len && kept->len < AXIS_IMPORT_TITLE_FILES_NAMED; i++) {
		Folder *folder = g_ptr_array_index(folders, i);
		g_autoptr(AxisDbResult) rows = NULL;
		g_autofree gchar *root = axis_import_int_text(folder->root_id);
		g_autofree gchar *shown = axis_library_name_display(folder->dir);
		g_autoptr(GString) names = g_string_new(NULL);
		const gchar *params[2];
		gint64 count = 0;
		guint j;

		if (!folder->not_empty)
			continue;
		params[0] = root;
		params[1] = folder->dir;
		if (axis_db_conn_exec(conn, "SELECT lf.rel_path, count(*) OVER () FROM library_file lf"
		        " WHERE lf.root_id = $1::bigint AND starts_with(lf.rel_path, $2::text || '/')"
		        " AND left(lf.rel_path, 600) COLLATE \"C\" >= left($2::text || '/', 600)"
		        " AND (length($2::text) >= 599 OR left(lf.rel_path, 600) COLLATE \"C\" < $2::text || '0')"
		        " ORDER BY lf.rel_path LIMIT 3", 2, params, &rows, NULL) && axis_db_result_get_n_rows(rows) > 0)
			count = row_int(rows, 0, 1);
		for (j = 0; rows != NULL && j < axis_db_result_get_n_rows(rows); j++) {
			g_autofree gchar *name = axis_library_name_display(base_of(axis_db_result_get_text(rows, j, 0)));

			g_string_append_printf(names, "%s%s", j > 0 ? ", " : "", name);
		}
		if (count > 3)
			g_string_append_printf(names, " and %" G_GINT64_FORMAT " more", count - 3);
		if (count > 0)
			g_ptr_array_add(kept, g_strdup_printf("%s, which still holds %" G_GINT64_FORMAT " %s (%s)", shown, count,
				count == 1 ? "file" : "files", names->str));
		else
			g_ptr_array_add(kept, g_strdup_printf("%s, which still holds something the last scan has not seen", shown));
	}
}

/* ── What was done, said ────────────────────────────────────────── */

static void
append_list(
	GString          *out,
	const GPtrArray  *items,
	guint             total,
	guint             shown
){
	guint i;

	for (i = 0; i < items->len && i < shown; i++)
		g_string_append_printf(out, "%s%s", i == 0 ? "" : "; ", (const gchar *)g_ptr_array_index(items, i));
	if (total > MIN(items->len, shown))
		g_string_append_printf(out, "; and %u more", total - MIN(items->len, shown));
}

static gchar *
event_text(
	Job                               *job,
	const AxisImportTitleFilesReport  *report,
	gint64                             retention_s,
	const GPtrArray                   *kept,
	JsonObject                        *payload
){
	GString *out = g_string_new(NULL);
	g_autofree gchar *size = axis_size_format(report->bytes);
	g_autofree gchar *when = axis_import_retention_words(retention_s);
	guint n_left = (guint)CLAMP(member_int(payload, "n_left"), 0, G_MAXINT32);

	if (report->stopped)
		g_string_append_printf(out, "The deletion of the files of %s%s%s stopped: %s. ", job->label,
			job->user != NULL ? " asked for by " : "", job->user != NULL ? job->user : "",
			job->stop != NULL ? job->stop : "it was cancelled");
	else
		g_string_append_printf(out, "The files of %s were deleted%s%s. ", job->label,
			job->user != NULL ? " by " : "", job->user != NULL ? job->user : "");
	if (report->moved > 0) {
		g_autoptr(GString) disks = g_string_new(NULL);
		guint i;

		for (i = 0; i < job->disks->len; i++)
			g_string_append_printf(disks, "%s%s", i == 0 ? "" : i + 1 == job->disks->len ? " and " : ", ",
				(const gchar *)g_ptr_array_index(job->disks, i));
		g_string_append_printf(out, "%u %s (%s) went into the recycle folder of %s (.axis-recycle at the top of the "
			"disk), and Axis deletes %s for good %s; until then an administrator can put %s back from Duplicates, "
			"Recycled duplicates.", report->moved, report->moved == 1 ? "file" : "files", size, disks->str,
			report->moved == 1 ? "it" : "them", when, report->moved == 1 ? "it" : "each");
		if (report->unrecorded > 0)
			g_string_append_printf(out, " For %u of them the database could not be told at once; the clean-up job "
				"finishes that record.", report->unrecorded);
	} else {
		g_string_append(out, "No file was moved.");
	}
	if (report->gone > 0)
		g_string_append_printf(out, " %u %s gone already.", report->gone, report->gone == 1 ? "was" : "were");
	if (report->folders_removed > 0)
		g_string_append_printf(out, " %u empty %s removed.", report->folders_removed,
			report->folders_removed == 1 ? "folder was" : "folders were");
	if (job->left->len > 0) {
		g_string_append(out, " Left on disk: ");
		append_list(out, job->left, job->left->len, LEFT_NAMED);
		g_string_append_c(out, '.');
	}
	if (n_left > 0) {
		JsonNode *node = json_object_has_member(payload, "left") ? json_object_get_member(payload, "left") : NULL;
		g_autoptr(GPtrArray) lines = g_ptr_array_new();
		guint i;

		if (node != NULL && JSON_NODE_HOLDS_ARRAY(node)) {
			JsonArray *a = json_node_get_array(node);

			for (i = 0; i < json_array_get_length(a); i++) {
				JsonNode *e = json_array_get_element(a, i);

				if (JSON_NODE_HOLDS_VALUE(e) && json_node_get_value_type(e) == G_TYPE_STRING)
					g_ptr_array_add(lines, (gpointer)json_node_get_string(e));
			}
		}
		g_string_append(out, " Left by the review: ");
		append_list(out, lines, n_left, LEFT_NAMED);
		g_string_append_c(out, '.');
	}
	if (kept->len > 0) {
		g_string_append(out, " Folders that stay: ");
		append_list(out, kept, kept->len, LEFT_NAMED);
		g_string_append_c(out, '.');
	}
	if (report->stopped && report->remaining > 0)
		g_string_append_printf(out, " %u %s not looked at and %s where %s %s: retry the job (Jobs), or delete again "
			"from the page, to take %s.", report->remaining, report->remaining == 1 ? "file was" : "files were",
			report->remaining == 1 ? "stays" : "stay", report->remaining == 1 ? "it" : "they",
			report->remaining == 1 ? "was" : "were", report->remaining == 1 ? "it" : "them");
	return g_string_free(out, FALSE);
}

/* The title's history, on a connection of its own. */
static void
tell(
	Job          *job,
	AxisDbConn   *conn,
	const gchar  *text
){
	g_autoptr(GError) local = NULL;
	g_autofree gchar *cut = axis_import_text_cut(text, EVENT_CHARS);
	g_autofree gchar *owner_label = g_strdup(job->title_label);
	AxisImportTarget target;

	memset(&target, 0, sizeof(target));
	/* A title that was removed has its event by its metadata title alone. */
	target.owner_id = job->removed ? 0 : job->owner_id;
	target.title_id = job->title_id;
	target.label = owner_label;
	if (!axis_db_conn_begin(conn, &local) ||
	    !job->owner->info->note(job->owner->data, conn, &target, job->removed ? "removed" : "hand_link", cut,
	        job->user, &local) ||
	    !axis_db_conn_commit(conn, &local)) {
		axis_db_conn_rollback(conn, NULL);
		/* (The season's series may have been removed meanwhile: told by its
		 * title alone.) */
		g_clear_error(&local);
		target.owner_id = 0;
		if (!axis_db_conn_begin(conn, &local) ||
		    !job->owner->info->note(job->owner->data, conn, &target, job->removed ? "removed" : "hand_link", cut,
		        job->user, &local) ||
		    !axis_db_conn_commit(conn, &local)) {
			axis_db_conn_rollback(conn, NULL);
			g_warning("title files: the history of %s could not be written: %s. The event: %s", job->label,
				local != NULL ? local->message : "?", cut);
		}
	}
}

/* @label cut to at most 100 bytes at a character's start, for a progress
 * message (at most 200). */
static gchar *
cut_label(const gchar *label)
{
	const gchar *end;

	if (label == NULL)
		return g_strdup("");
	if (strlen(label) <= 100)
		return g_strdup(label);
	end = label + 100;
	while (end > label && ((guchar)*end & 0xC0) == 0x80)
		end--;
	return g_strdup_printf("%.*s...", (gint)(end - label), label);
}

/* ── What was done, for the job's page ─────────────────────────── */

static void
outcome_clear(
	AxisDbConn *conn,
	gint64      job_id
){
	g_autofree gchar *id = axis_import_int_text(job_id);
	g_autoptr(GError) local = NULL;
	const gchar *params[1];

	params[0] = id;
	if (!axis_db_conn_exec(conn, "UPDATE job SET payload = payload - 'outcome' WHERE id = $1::bigint"
	        " AND payload ? 'outcome'", 1, params, NULL, &local))
		g_debug("title files: the job's earlier outcome was not cleared: %s", local->message);
}

static JsonArray *
text_array(
	const GPtrArray *texts,
	guint            most
){
	JsonArray *a = json_array_new();
	guint i;

	for (i = 0; texts != NULL && i < texts->len && i < most; i++)
		json_array_add_string_element(a, g_ptr_array_index(texts, i));
	return a;
}

/* The outcome, a member of the job's own payload (the job table has no
 * column for a result); written once, by the run that ends.  A failure to
 * write it changes nothing that was done: the page then says less. */
static void
outcome_write(
	Job                               *job,
	AxisDbConn                        *conn,
	gint64                             job_id,
	const AxisImportTitleFilesReport  *report,
	const GPtrArray                   *kept
){
	g_autoptr(JsonObject) o = json_object_new();
	g_autoptr(JsonNode) node = json_node_new(JSON_NODE_OBJECT);
	g_autofree gchar *id = axis_import_int_text(job_id);
	g_autofree gchar *text = NULL;
	g_autoptr(GError) local = NULL;
	const gchar *params[2];

	json_object_set_int_member(o, "moved", report->moved);
	json_object_set_int_member(o, "bytes", (gint64)MIN(report->bytes, (guint64)G_MAXINT64));
	json_object_set_int_member(o, "gone", report->gone);
	json_object_set_int_member(o, "left", report->left);
	json_object_set_int_member(o, "remaining", report->remaining);
	json_object_set_int_member(o, "folders_removed", report->folders_removed);
	json_object_set_boolean_member(o, "stopped", report->stopped);
	json_object_set_boolean_member(o, "cancelled", report->cancelled);
	if (job->stop != NULL)
		json_object_set_string_member(o, "stop", job->stop);
	json_object_set_array_member(o, "disks", text_array(job->disks, G_MAXUINT));
	json_object_set_array_member(o, "left_files", text_array(job->left, AXIS_IMPORT_TITLE_FILES_SHOWN));
	json_object_set_array_member(o, "kept", text_array(kept, AXIS_IMPORT_TITLE_FILES_SHOWN));
	json_object_set_array_member(o, "moved_files", text_array(job->moved_shown, AXIS_IMPORT_TITLE_FILES_SHOWN));
	json_object_set_int_member(o, "ended_us", g_get_real_time());
	json_node_set_object(node, o);
	text = json_to_string(node, FALSE);
	params[0] = id;
	params[1] = text;
	if (!axis_db_conn_exec(conn, "UPDATE job SET payload = jsonb_set(payload, '{outcome}', $2::jsonb)"
	        " WHERE id = $1::bigint", 2, params, NULL, &local))
		g_warning("title files: what job %" G_GINT64_FORMAT " did could not be written for its page: %s", job_id,
			local->message);
}

gboolean
axis_import_title_files_run(
	AxisImport                  *self,
	JsonObject                  *payload,
	AxisJobContext              *context,
	AxisImportTitleFilesReport  *report,
	GError                     **error
){
	g_autoptr(GPtrArray) wanted = NULL;
	g_autoptr(GPtrArray) kept = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *text = NULL;
	g_autofree gchar *short_label = NULL;
	Job job;
	AxisDbConn *conn;
	gint64 retention_s;
	guint i;

	g_return_val_if_fail(self != NULL && report != NULL, FALSE);

	memset(report, 0, sizeof(*report));
	memset(&job, 0, sizeof(job));
	wanted = wanted_of(payload);
	job.module = member_text(payload, "module");
	job.owner = job.module != NULL ? axis_import_find_owner(self, job.module) : NULL;
	job.owner_id = member_int(payload, "owner_id");
	/* An owner's title; or a title with none, whose files go as a removed
	 * title's (a series on disk that Axis does not manage). */
	if (wanted == NULL || job.owner == NULL || job.owner->info->note == NULL || (job.owner_id <= 0 &&
	    !(member_bool(payload, "removed") && member_int(payload, "title_id") > 0))) {
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "The job names no files of a title "
			"Axis knows.");
		return FALSE;
	}
	job.self = self;
	job.season = (gint)member_int(payload, "season");
	job.title_id = member_int(payload, "title_id");
	job.title_label = member_text(payload, "title_label") != NULL ? member_text(payload, "title_label") : "the title";
	job.label = member_text(payload, "label") != NULL ? member_text(payload, "label") : job.title_label;
	job.user = member_text(payload, "user");
	job.removed = member_bool(payload, "removed");
	short_label = cut_label(job.label);
	retention_s = member_int(payload, "retention_s");
	job.outcome_of = g_hash_table_new_full(g_int64_hash, g_int64_equal, NULL, NULL);
	job.left = g_ptr_array_new_with_free_func(g_free);
	job.disks = g_ptr_array_new_with_free_func(g_free);
	job.where = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, (GDestroyNotify)place_free);
	if (!job.removed) {
		job.allowed = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
		for (i = 0; i < wanted->len; i++) {
			const Wanted *w = g_ptr_array_index(wanted, i);
			guint j;

			for (j = 0; j < w->items->len; j++) {
				gint64 *item = g_new(gint64, 1);

				*item = g_array_index(w->items, gint64, j);
				g_hash_table_add(job.allowed, item);
			}
		}
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL) {
		g_hash_table_unref(job.outcome_of);
		g_ptr_array_unref(job.left);
		g_ptr_array_unref(job.disks);
		g_hash_table_unref(job.where);
		g_clear_pointer(&job.allowed, g_hash_table_unref);
		return FALSE;
	}
	/* What an earlier run did is not this run's. */
	if (context != NULL)
		outcome_clear(conn, axis_job_context_get_id(context));
	job.moved_shown = g_ptr_array_new_with_free_func(g_free);
	for (i = 0; i < wanted->len; i++) {
		const Wanted *w = g_ptr_array_index(wanted, i);
		g_autoptr(GError) local = NULL;
		g_autofree gchar *why = NULL;
		g_autofree gchar *words = g_strdup_printf("%s: %u of %u files", short_label, i, wanted->len);
		Outcome outcome = OUT_NONE;
		Place *place = NULL;

		if (context != NULL && !axis_job_context_set_progress(context, wanted->len > 0 ? (gdouble)i / wanted->len : 0,
		        words)) {
			report->stopped = TRUE;
			report->cancelled = axis_job_context_get_stop_reason(context) == AXIS_JOB_STOP_CANCELLED;
			job.stop = g_strdup(report->cancelled ? "it was cancelled" : "Axis was stopping");
			report->remaining = wanted->len - i;
			break;
		}
		/* A subtitle goes with its video only. */
		if (w->video != 0) {
			gpointer seen = NULL;

			if (!g_hash_table_lookup_extended(job.outcome_of, &w->video, NULL, &seen) ||
			    (GPOINTER_TO_INT(seen) != OUT_MOVED && GPOINTER_TO_INT(seen) != OUT_GONE)) {
				note_left(&job, w->rel, "its video stays");
				report->left++;
				continue;
			}
		}
		if (!take_one(&job, conn, w, &outcome, &why, &place, &local)) {
			axis_db_conn_rollback(conn, NULL);
			outcome = OUT_STOP;
			g_free(why);
			why = g_strdup_printf("the database could not be read (%s)", local != NULL ? local->message : "?");
		}
		g_hash_table_insert(job.outcome_of, (gpointer)&w->id, GINT_TO_POINTER(outcome));
		switch (outcome) {
		case OUT_MOVED: {
			gint64 *key = g_new(gint64, 1);

			report->moved++;
			report->bytes += (guint64)MAX(w->size, 0);
			if (job.moved_shown->len < AXIS_IMPORT_TITLE_FILES_SHOWN)
				g_ptr_array_add(job.moved_shown, shown_path(w->rel));
			if (why != NULL)
				report->unrecorded++;
			*key = w->id;
			g_hash_table_insert(job.where, key, g_steal_pointer(&place));
			axis_import_hook(self, "title_files_moved", 0, w->id);
			break;
		}
		case OUT_GONE:
			report->gone++;
			break;
		case OUT_LEFT:
			note_left(&job, w->rel, why != NULL ? why : "it was left");
			report->left++;
			break;
		case OUT_STOP:
		default:
			report->stopped = TRUE;
			job.stop = g_steal_pointer(&why);
			report->remaining = wanted->len - i;
			break;
		}
		g_clear_pointer(&place, place_free);
		if (report->stopped)
			break;
	}
	/* The folders, once every file was looked at (a run that stopped leaves
	 * them all). */
	if (!report->stopped)
		remove_folders(&job, conn, &report->folders_removed, kept);
	text = event_text(&job, report, retention_s, kept, payload);
	/* A run that Axis's stopping ended is run again: it tells nothing yet. */
	if (!(report->stopped && !report->cancelled && context != NULL &&
	    axis_job_context_get_stop_reason(context) == AXIS_JOB_STOP_SHUTDOWN))
		tell(&job, conn, text);
	/* What was done, for the job's page. */
	if (context != NULL)
		outcome_write(&job, conn, axis_job_context_get_id(context), report, kept);
	axis_db_pool_release(self->pool, conn);
	report->text = g_steal_pointer(&text);
	{
		g_autofree gchar *size = axis_size_format(report->bytes);
		GString *line = g_string_new(NULL);

		g_string_append_printf(line, "%s: %u %s (%s) moved into the recycle folder", short_label, report->moved,
			report->moved == 1 ? "file" : "files", size);
		if (report->left > 0)
			g_string_append_printf(line, "; %u left", report->left);
		if (report->gone > 0)
			g_string_append_printf(line, "; %u gone already", report->gone);
		if (report->folders_removed > 0)
			g_string_append_printf(line, "; %u empty %s removed", report->folders_removed,
				report->folders_removed == 1 ? "folder" : "folders");
		if (report->stopped && report->remaining > 0)
			g_string_append_printf(line, "; stopped with %u not looked at", report->remaining);
		g_string_append_c(line, '.');
		report->summary = g_string_free(line, FALSE);
	}
	g_hash_table_unref(job.outcome_of);
	g_ptr_array_unref(job.left);
	g_ptr_array_unref(job.disks);
	g_hash_table_unref(job.where);
	g_clear_pointer(&job.allowed, g_hash_table_unref);
	g_ptr_array_unref(job.moved_shown);
	g_free(job.stop);
	return TRUE;
}

/* ── For the title's page ───────────────────────────────────────── */

/* The columns of a job read for a page, and the row made of them. */
#define JOB_COLUMNS \
	"id, state::text, payload->>'season', payload->>'label', progress, progress_message, last_error," \
	" CASE WHEN jsonb_typeof(payload->'files') = 'array' THEN jsonb_array_length(payload->'files') ELSE 0 END," \
	" (SELECT coalesce(sum(CASE WHEN jsonb_typeof(f->'size') = 'number' THEN (f->>'size')::numeric ELSE 0 END), 0)" \
	"  FROM jsonb_array_elements(CASE WHEN jsonb_typeof(payload->'files') = 'array' THEN payload->'files'" \
	"  ELSE '[]'::jsonb END) f)::text," \
	" CASE WHEN jsonb_typeof(payload->'retention_s') = 'number' THEN (payload->>'retention_s')::numeric ELSE 0 END" \
	"  ::text," \
	" coalesce(payload->>'removed' = 'true', false)"

static AxisImportTitleFilesJob *
job_of_row(AxisDbResult *rows)
{
	AxisImportTitleFilesJob *out = g_new0(AxisImportTitleFilesJob, 1);
	const gchar *bytes = axis_db_result_get_text(rows, 0, 8);
	const gchar *retention = axis_db_result_get_text(rows, 0, 9);

	out->id = row_int(rows, 0, 0);
	out->state = g_strdup(axis_db_result_get_text(rows, 0, 1));
	out->season = axis_db_result_is_null(rows, 0, 2) ? -1 : (gint)g_ascii_strtoll(axis_db_result_get_text(rows, 0, 2),
		NULL, 10);
	out->label = g_strdup(axis_db_result_get_text(rows, 0, 3));
	out->progress = axis_db_result_is_null(rows, 0, 4) ? 0 : g_ascii_strtod(axis_db_result_get_text(rows, 0, 4), NULL);
	out->message = g_strdup(axis_db_result_get_text(rows, 0, 5));
	out->last_error = g_strdup(axis_db_result_get_text(rows, 0, 6));
	out->n_files = (guint)CLAMP(row_int(rows, 0, 7), 0, G_MAXINT32);
	out->bytes = bytes != NULL ? g_ascii_strtoull(bytes, NULL, 10) : 0;
	out->retention_s = retention != NULL ? MAX(g_ascii_strtoll(retention, NULL, 10), 0) : 0;
	out->removed = row_bool(rows, 0, 10);
	return out;
}

gboolean
axis_import_title_files_job_get(
	AxisImport                *self,
	gint64                     job_id,
	const gchar               *module,
	AxisImportTitleFilesJob  **job,
	GError                   **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = axis_import_int_text(job_id);
	const gchar *params[3];

	g_return_val_if_fail(self != NULL && job != NULL && module != NULL, FALSE);

	*job = NULL;
	if (job_id <= 0)
		return TRUE;
	params[0] = id;
	params[1] = AXIS_IMPORT_TITLE_FILES_KIND;
	params[2] = module;
	if (!axis_db_pool_exec(self->pool, "SELECT " JOB_COLUMNS " FROM job WHERE id = $1::bigint AND kind = $2"
	        " AND payload->>'module' = $3", 3, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) > 0)
		*job = job_of_row(rows);
	return TRUE;
}

void
axis_import_title_files_description_free(AxisImportTitleFilesDescription *self)
{
	if (self == NULL)
		return;
	g_free(self->module);
	g_free(self->title_label);
	g_free(self->label);
	g_free(self->user);
	g_clear_pointer(&self->asked, g_ptr_array_unref);
	g_clear_pointer(&self->review_left, g_ptr_array_unref);
	g_free(self->state);
	g_free(self->stop);
	g_clear_pointer(&self->disks, g_ptr_array_unref);
	g_clear_pointer(&self->left_files, g_ptr_array_unref);
	g_clear_pointer(&self->kept, g_ptr_array_unref);
	g_clear_pointer(&self->moved_files, g_ptr_array_unref);
	g_free(self);
}

/* The strings of @o's array @name (at most @most), as a person reads them
 * when @paths. */
static GPtrArray *
texts_of(
	JsonObject  *o,
	const gchar *name,
	guint        most,
	gboolean     paths
){
	GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
	JsonNode *node = o != NULL && json_object_has_member(o, name) ? json_object_get_member(o, name) : NULL;
	JsonArray *a;
	guint i;

	if (node == NULL || !JSON_NODE_HOLDS_ARRAY(node))
		return out;
	a = json_node_get_array(node);
	for (i = 0; i < json_array_get_length(a) && out->len < most; i++) {
		JsonNode *e = json_array_get_element(a, i);

		if (JSON_NODE_HOLDS_VALUE(e) && json_node_get_value_type(e) == G_TYPE_STRING)
			g_ptr_array_add(out, paths ? shown_path(json_node_get_string(e)) : g_strdup(json_node_get_string(e)));
	}
	return out;
}

static guint
count_of(
	JsonObject  *o,
	const gchar *name
){
	return (guint)CLAMP(member_int(o, name), 0, G_MAXINT32);
}

/* @text parsed as a JSON object; %NULL when it is not one. */
static JsonObject *
object_of(const gchar *text)
{
	g_autoptr(JsonParser) parser = json_parser_new();
	JsonNode *root;

	if (text == NULL || !json_parser_load_from_data(parser, text, -1, NULL))
		return NULL;
	root = json_parser_get_root(parser);
	if (root == NULL || !JSON_NODE_HOLDS_OBJECT(root))
		return NULL;
	return json_object_ref(json_node_get_object(root));
}

gboolean
axis_import_title_files_describe(
	AxisImport                        *self,
	gint64                             job_id,
	AxisImportTitleFilesDescription  **out,
	GError                           **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = axis_import_int_text(job_id);
	g_autofree gchar *shown = g_strdup_printf("%d", AXIS_IMPORT_TITLE_FILES_SHOWN);
	g_autoptr(JsonObject) asked = NULL;
	g_autoptr(JsonObject) done = NULL;
	g_autoptr(JsonObject) first = NULL;
	AxisImportTitleFilesDescription *d;
	const gchar *params[3];

	g_return_val_if_fail(self != NULL && out != NULL, FALSE);

	*out = NULL;
	if (job_id <= 0)
		return TRUE;
	params[0] = id;
	params[1] = AXIS_IMPORT_TITLE_FILES_KIND;
	params[2] = shown;
	/* The payload without its list of files, which may be long; the list
	 * counted, and its first files. */
	if (!axis_db_pool_exec(self->pool, "WITH j AS (SELECT state::text AS state, finished_at, payload,"
	        "   CASE WHEN jsonb_typeof(payload->'files') = 'array' THEN payload->'files' ELSE '[]'::jsonb END AS files"
	        "   FROM job WHERE id = $1::bigint AND kind = $2)"
	        " SELECT j.state, " "coalesce((extract(epoch FROM j.finished_at) * 1000000)::bigint, 0)::text,"
	        " (j.payload - 'files' - 'outcome')::text, (j.payload->'outcome')::text,"
	        " jsonb_array_length(j.files)::text,"
	        " (SELECT count(*) FROM jsonb_array_elements(j.files) f WHERE NOT f ? 'video')::text,"
	        " (SELECT count(*) FROM jsonb_array_elements(j.files) f WHERE NOT f ? 'video'"
	        "   AND f->'no_item' = 'true'::jsonb)::text,"
	        " (SELECT coalesce(sum(CASE WHEN jsonb_typeof(f->'size') = 'number' THEN (f->>'size')::numeric ELSE 0 END),"
	        "   0) FROM jsonb_array_elements(j.files) f)::text,"
	        " json_build_object('rels', (SELECT coalesce(json_agg(f->>'rel' ORDER BY n), '[]'::json)"
	        "   FROM jsonb_array_elements(j.files) WITH ORDINALITY AS x(f, n) WHERE n <= $3::int))::text"
	        " FROM j", 3, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) == 0)
		return TRUE;
	asked = object_of(axis_db_result_get_text(rows, 0, 2));
	if (asked == NULL)
		return TRUE;
	done = object_of(axis_db_result_get_text(rows, 0, 3));
	first = object_of(axis_db_result_get_text(rows, 0, 8));
	d = g_new0(AxisImportTitleFilesDescription, 1);
	d->state = g_strdup(axis_db_result_get_text(rows, 0, 0));
	d->finished_us = row_int(rows, 0, 1);
	d->module = g_strdup(member_text(asked, "module"));
	d->owner_id = member_int(asked, "owner_id");
	d->season = (gint)CLAMP(member_int(asked, "season"), -1, G_MAXINT32);
	if (!json_object_has_member(asked, "season"))
		d->season = -1;
	d->title_id = member_int(asked, "title_id");
	d->title_label = g_strdup(member_text(asked, "title_label"));
	d->label = g_strdup(member_text(asked, "label"));
	d->user = g_strdup(member_text(asked, "user"));
	d->removed = member_bool(asked, "removed");
	d->retention_s = member_int(asked, "retention_s");
	d->n_files = (guint)CLAMP(row_int(rows, 0, 4), 0, G_MAXINT32);
	d->n_videos = (guint)CLAMP(row_int(rows, 0, 5), 0, G_MAXINT32);
	d->n_no_item = (guint)CLAMP(row_int(rows, 0, 6), 0, G_MAXINT32);
	d->bytes = (guint64)MAX(g_ascii_strtoll(axis_db_result_get_text(rows, 0, 7) != NULL ?
		axis_db_result_get_text(rows, 0, 7) : "0", NULL, 10), 0);
	d->asked = texts_of(first, "rels", AXIS_IMPORT_TITLE_FILES_SHOWN, TRUE);
	d->n_review_left = count_of(asked, "n_left");
	d->review_left = texts_of(asked, "left", AXIS_IMPORT_TITLE_FILES_SHOWN, FALSE);
	d->has_outcome = done != NULL;
	d->moved = count_of(done, "moved");
	d->moved_bytes = (guint64)MAX(member_int(done, "bytes"), 0);
	d->gone = count_of(done, "gone");
	d->left = count_of(done, "left");
	d->remaining = count_of(done, "remaining");
	d->folders_removed = count_of(done, "folders_removed");
	d->stopped = member_bool(done, "stopped");
	d->cancelled = member_bool(done, "cancelled");
	d->stop = g_strdup(member_text(done, "stop"));
	d->disks = texts_of(done, "disks", AXIS_IMPORT_TITLE_FILES_SHOWN, FALSE);
	d->left_files = texts_of(done, "left_files", AXIS_IMPORT_TITLE_FILES_SHOWN, FALSE);
	d->kept = texts_of(done, "kept", AXIS_IMPORT_TITLE_FILES_SHOWN, FALSE);
	d->moved_files = texts_of(done, "moved_files", AXIS_IMPORT_TITLE_FILES_SHOWN, FALSE);
	d->ended_us = member_int(done, "ended_us");
	*out = d;
	return TRUE;
}

gboolean
axis_import_title_files_job(
	AxisImport                *self,
	const gchar               *module,
	gint64                     owner_id,
	AxisImportTitleFilesJob  **job,
	GError                   **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *key = g_strdup_printf(AXIS_IMPORT_TITLE_FILES_KEY_PREFIX "%s:%" G_GINT64_FORMAT, module,
		owner_id);
	const gchar *params[3];

	*job = NULL;
	params[0] = AXIS_IMPORT_TITLE_FILES_KIND;
	params[1] = AXIS_JOB_MAINTENANCE_QUEUE;
	params[2] = key;
	if (!axis_db_pool_exec(self->pool, "SELECT " JOB_COLUMNS " FROM job WHERE kind = $1 AND queue = $2"
	        " AND dedupe_key = $3 AND (state IN ('queued', 'running') OR finished_at > now() - interval '1 hour')"
	        " ORDER BY state IN ('queued', 'running') DESC, id DESC LIMIT 1", 3, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) == 0)
		return TRUE;
	*job = job_of_row(rows);
	return TRUE;
}
