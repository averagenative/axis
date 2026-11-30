/*
 * axis-import-rename.c - a file linked by hand, given the name an import
 * would give it, in its own folder, with its subtitles (by-hand)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A link made by hand on a links page leaves the file's name as it was, so a
 * media server may still read the file by that name.  This gives it the
 * import's name for what it is linked to now: the import's naming
 * (axis_import_names_for()), from the title, the episodes it holds, the
 * quality and release name its link records, its own name and what the
 * analysis read of it.  Only the name changes: the file stays in its folder,
 * on its disk, under its inode, and keeps its link.
 *
 * In order:
 *
 *  1. The review (axis_import_rename_preview()): the file, its link (the
 *     owner's file_link(): only a link a person made on the links page,
 *     "linked"), its new name and the new name of each subtitle beside it
 *     whose name begins with its own; each new name looked at in the folder,
 *     through a read guard, without following a link.  A name that is taken,
 *     on the disk or in the index, is never replaced: the review says so, and
 *     nothing is renamed.  Writes nothing.
 *  2. The record of intent: one library_rename row for each name, in the
 *     transaction that holds the title (assign_lock) and judges the review
 *     again, committed before anything is renamed.
 *  3. The renames (axis_volume_write_rename(), through a write guard), the
 *     video file first: each one rename in the folder that never replaces a
 *     name and checks the inode before and after.  One that fails stops the
 *     others.
 *  4. The record (axis_db_pool_record()): each renamed name's index row takes
 *     its new path, the rows of intent go (those of names not renamed too),
 *     and the title's history says what was renamed, in one transaction.
 *     Lost (the daemon died, or lost the database): the rows of intent stay,
 *     and the cleanup finishes them by where each inode is
 *     (axis_import_recover_renames()); a scan would also find the move by the
 *     inode, as a move.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "import/axis-import-private.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "compat/axis-compat-notify.h"
#include "library/axis-library-name.h"
#include "storage/axis-storage-error.h"
#include "storage/axis-volume-write.h"

/* At most this many subtitles are renamed with a file. */
#define RENAME_SUBTITLES_MAX 50
/* A folder of more names than this is not read for subtitles. */
#define RENAME_FOLDER_NAMES_MAX 5000

static void
name_free(AxisImportRenameName *name)
{
	g_free(name->from);
	g_free(name->to);
	g_free(name->problem);
	g_free(name);
}

void
axis_import_rename_free(AxisImportRename *rename)
{
	if (rename == NULL)
		return;
	g_free(rename->module);
	g_free(rename->label);
	g_free(rename->volume_name);
	g_free(rename->root_name);
	g_free(rename->folder);
	g_clear_pointer(&rename->names, g_ptr_array_unref);
	g_free(rename->refused);
	g_free(rename->digest);
	g_free(rename);
}

/* ── The file ───────────────────────────────────────────────────── */

typedef struct
{
	gint64    id;
	gint64    root_id;
	gint64    volume_id;
	gchar    *root_path;	/* the library folder on its disk (storage form) */
	gchar    *root_name;
	gchar    *rel;	/* stored, in the library folder */
	gint64    inode;
	gint64    size;
	gchar    *kind;
	gchar    *state;
	gboolean  pinned;
	gchar    *volume_name;
	gchar    *video_codec;
	gchar    *hdr;
	gchar    *audio_codec;
	gint      audio_channels;
} Indexed;

static void
indexed_free(Indexed *f)
{
	if (f == NULL)
		return;
	g_free(f->root_path);
	g_free(f->root_name);
	g_free(f->rel);
	g_free(f->kind);
	g_free(f->state);
	g_free(f->volume_name);
	g_free(f->video_codec);
	g_free(f->hdr);
	g_free(f->audio_codec);
	g_free(f);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Indexed, indexed_free)

static gchar *
text_at(
	AxisDbResult *rows,
	guint         row,
	guint         column
){
	return g_strdup(axis_db_result_get_text(rows, row, column));
}

static gboolean
read_file(
	AxisDbConn  *conn,
	gint64       file_id,
	Indexed    **out,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = axis_import_int_text(file_id);
	Indexed *f;
	const gchar *params[1];
	gboolean current = FALSE;
	gint64 channels = 0;

	*out = NULL;
	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT lf.id, lf.root_id, lf.volume_id, r.rel_path, r.name, lf.rel_path, lf.inode,"
	        " lf.size, lf.kind, lf.state, lf.pinned OR lf.pinned_links OR lf.pinned_downloads, v.name, mi.video_codec,"
	        " mi.hdr_format, mi.audio_codec, mi.audio_channels, coalesce(mi.inode = lf.inode AND mi.file_size = lf.size,"
	        " false) FROM library_file lf JOIN library_root r ON r.id = lf.root_id JOIN volume v ON v.id = lf.volume_id"
	        " LEFT JOIN media_info mi ON mi.file_id = lf.id AND mi.status = 'ok' WHERE lf.id = $1::bigint", 1, params,
	        &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) == 0)
		return TRUE;
	f = g_new0(Indexed, 1);
	axis_db_result_get_int64(rows, 0, 0, &f->id);
	axis_db_result_get_int64(rows, 0, 1, &f->root_id);
	axis_db_result_get_int64(rows, 0, 2, &f->volume_id);
	f->root_path = text_at(rows, 0, 3);
	f->root_name = text_at(rows, 0, 4);
	f->rel = text_at(rows, 0, 5);
	axis_db_result_get_int64(rows, 0, 6, &f->inode);
	axis_db_result_get_int64(rows, 0, 7, &f->size);
	f->kind = text_at(rows, 0, 8);
	f->state = text_at(rows, 0, 9);
	axis_db_result_get_boolean(rows, 0, 10, &f->pinned);
	f->volume_name = text_at(rows, 0, 11);
	/* What the analysis read, of the file as it is now only. */
	axis_db_result_get_boolean(rows, 0, 16, &current);
	if (current) {
		f->video_codec = text_at(rows, 0, 12);
		f->hdr = text_at(rows, 0, 13);
		f->audio_codec = text_at(rows, 0, 14);
		if (!axis_db_result_is_null(rows, 0, 15))
			axis_db_result_get_int64(rows, 0, 15, &channels);
		f->audio_channels = (gint)CLAMP(channels, 0, 64);
	}
	*out = f;
	return TRUE;
}

/* ── The names ──────────────────────────────────────────────────── */

/* The stem of @name: without its extension, when it has one. */
static gchar *
stem_of(const gchar *name)
{
	g_autofree gchar *ext = axis_import_extension(name, strlen(name));

	return ext != NULL ? g_strndup(name, strlen(name) - strlen(ext)) : g_strdup(name);
}

static gchar *
stored_name(const gchar *raw)
{
	GString *s = g_string_new(NULL);

	axis_library_name_encode(s, raw, strlen(raw));
	return g_string_free(s, FALSE);
}

static gint
compare_names(
	gconstpointer a,
	gconstpointer b
){
	return strcmp(*(const gchar *const *)a, *(const gchar *const *)b);
}

/* The names in @dir (bytes), at most RENAME_FOLDER_NAMES_MAX; %NULL when it
 * cannot be read or holds more. */
static GPtrArray *
folder_names(gint dir)
{
	GPtrArray *names;
	struct dirent *entry;
	DIR *stream;
	gint copy = openat(dir, ".", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);

	if (copy < 0)
		return NULL;
	stream = fdopendir(copy);
	if (stream == NULL) {
		close(copy);
		return NULL;
	}
	names = g_ptr_array_new_with_free_func(g_free);
	while ((entry = readdir(stream)) != NULL) {
		if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
			continue;
		if (names->len >= RENAME_FOLDER_NAMES_MAX) {
			g_ptr_array_unref(names);
			closedir(stream);
			return NULL;
		}
		g_ptr_array_add(names, g_strdup(entry->d_name));
	}
	closedir(stream);
	return names;
}

/* Whether @sub (a subtitle's name) is the subtitle of the video @stem in
 * @names: it begins with "@stem.", and no other video there has a longer stem
 * it begins with (the subtitle of "Film.2.mkv" is not "Film.mkv"'s). */
static gboolean
subtitle_of(
	const gchar     *sub,
	const gchar     *stem,
	const GPtrArray *names
){
	gsize n = strlen(stem);
	guint i;

	if (strncmp(sub, stem, n) != 0 || sub[n] != '.')
		return FALSE;
	for (i = 0; i < names->len; i++) {
		const gchar *other = g_ptr_array_index(names, i);
		g_autofree gchar *other_stem = NULL;
		gsize m;

		if (axis_import_file_kind(other, strlen(other)) != AXIS_IMPORT_FILE_VIDEO)
			continue;
		other_stem = stem_of(other);
		m = strlen(other_stem);
		if (m > n && strncmp(sub, other_stem, m) == 0 && sub[m] == '.')
			return FALSE;
	}
	return TRUE;
}

/* The index row at @rel in @root, if there is one: its id, or 0. */
static gboolean
indexed_at(
	AxisDbConn   *conn,
	gint64        root_id,
	const gchar  *rel,
	gint64       *file_id,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *root = axis_import_int_text(root_id);
	const gchar *params[2];

	*file_id = 0;
	params[0] = root;
	params[1] = rel;
	if (!axis_db_conn_exec(conn, "SELECT id FROM library_file WHERE root_id = $1::bigint"
	        " AND path_hash = library_path_hash($2) AND rel_path = $2", 2, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) > 0)
		axis_db_result_get_int64(rows, 0, 0, file_id);
	return TRUE;
}

static gchar *
rel_in(
	const gchar *folder,
	const gchar *name
){
	return folder[0] != '\0' ? g_strconcat(folder, "/", name, NULL) : g_strdup(name);
}

/* A name of the review, looked at on the disk and in the index: taken, it
 * says so. */
static gboolean
name_free_there(
	AxisDbConn            *conn,
	gint64                 root_id,
	const gchar           *folder,
	gint                   dir,
	AxisImportRenameName  *name,
	GError               **error
){
	g_autoptr(GString) bytes = NULL;
	g_autofree gchar *rel = rel_in(folder, name->to);
	g_autofree gchar *shown = axis_library_name_display(name->to);
	struct stat st;
	gint64 other = 0;

	if (!axis_library_name_decode(name->to, &bytes))
		return TRUE;
	if (fstatat(dir, bytes->str, &st, AT_SYMLINK_NOFOLLOW) == 0) {
		name->problem = g_strdup_printf("A file named %s is in that folder already: Axis does not replace it.", shown);
		return TRUE;
	}
	if (errno != ENOENT) {
		name->problem = g_strdup_printf("The name %s cannot be looked at in that folder now (%s).", shown,
			g_strerror(errno));
		return TRUE;
	}
	if (!indexed_at(conn, root_id, rel, &other, error))
		return FALSE;
	if (other > 0)
		name->problem = g_strdup_printf("The library still lists a file named %s in that folder (it was there at the "
			"last scan): scan the library, then look again.", shown);
	return TRUE;
}

/* ── The review ─────────────────────────────────────────────────── */

typedef struct
{
	const AxisImportOwner *owner;
	AxisImportTarget      *target;
	AxisImportUnit        *unit;
	AxisImportFileLink    *link;
	Indexed               *file;
} Judged;

static void
judged_clear(Judged *j)
{
	g_clear_pointer(&j->target, axis_import_target_free);
	g_clear_pointer(&j->unit, axis_import_unit_free);
	g_clear_pointer(&j->link, axis_import_file_link_free);
	g_clear_pointer(&j->file, indexed_free);
}

/* What the file is named after, from what it is linked to: %NULL with
 * *@problem when it cannot be named. */
static gchar *
new_name(
	AxisImport       *self,
	const Judged     *j,
	const gchar      *current,
	gchar           **problem
){
	g_autofree gchar *ext = axis_import_extension(current, strlen(current));
	g_autofree gchar *stem = stem_of(current);
	g_autoptr(AxisRelease) own = axis_release_parse(stem);
	g_autoptr(AxisRelease) release = j->link->release_name != NULL ? axis_release_parse(j->link->release_name) : NULL;
	const AxisRelease *fields = release != NULL ? release : own;
	AxisImportSettings settings;
	AxisImportNaming naming;
	AxisImportName name;
	const gchar *why = NULL;
	gchar *result = NULL;

	*problem = NULL;
	axis_import_settings_read(self, &settings);
	memset(&naming, 0, sizeof(naming));
	memset(&name, 0, sizeof(name));
	naming.rename = settings.rename;
	naming.layout = settings.layout;
	naming.format = settings.format;
	naming.title = j->target->title;
	naming.year = j->target->year;
	naming.tmdb_id = j->target->tmdb_id;
	naming.imdb_id = j->target->imdb_id;
	naming.release = release;
	naming.file = own;
	naming.file_name = current;
	naming.extension = ext;
	naming.quality = j->link->quality;
	naming.proper = fields != NULL && (fields->revision & (AXIS_RELEASE_REVISION_PROPER |
		AXIS_RELEASE_REVISION_REPACK)) != 0;
	naming.video_codec = j->file->video_codec;
	naming.hdr = j->file->hdr;
	naming.audio_codec = j->file->audio_codec;
	naming.audio_channels = j->file->audio_channels;
	if (j->unit != NULL) {
		naming.episode = TRUE;
		naming.tvdb_id = j->target->tvdb_id;
		naming.season = j->unit->season;
		naming.episodes = j->unit->episodes;
		naming.n_episodes = j->unit->n_episodes;
		naming.episode_title = j->unit->episode_title;
		naming.air_date = j->unit->air_date;
	}
	if (ext == NULL)
		*problem = g_strdup("Its name has no extension, so Axis cannot tell what to call it.");
	else if (axis_import_names_for(&naming, &name, &why))
		result = g_strdup(name.file);
	else
		*problem = g_strdup_printf("It cannot be named (%s).", why != NULL ? why : "no reason");
	axis_import_name_clear(&name);
	axis_import_settings_clear(&settings);
	return result;
}

/* An import of the title is open: a run may name a file in that folder. */
static gboolean
import_open(
	AxisDbConn   *conn,
	const gchar  *module,
	gint64        owner_id,
	gchar       **why,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *owner = axis_import_int_text(owner_id);
	const gchar *params[2];

	*why = NULL;
	params[0] = module;
	params[1] = owner;
	if (!axis_db_conn_exec(conn, "SELECT id FROM import WHERE module = $1 AND owner_id = $2::bigint"
	        " AND state IN ('waiting', 'running', 'blocked') ORDER BY id LIMIT 1", 2, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) > 0) {
		gint64 id = 0;

		axis_db_result_get_int64(rows, 0, 0, &id);
		*why = g_strdup_printf("An import of this title is open (import %" G_GINT64_FORMAT "): it may name a file in "
			"that folder. Deal with it first. Nothing was renamed.", id);
	}
	return TRUE;
}

/* A conversion of the file is under way: its result takes the file's name. */
gboolean
axis_import_converting(
	AxisDbConn  *conn,
	gint64       file_id,
	gboolean    *busy,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = axis_import_int_text(file_id);
	const gchar *params[1];

	*busy = FALSE;
	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM conversion WHERE file_id = $1::bigint"
	        " AND state IN ('queued', 'encoding', 'verifying', 'placing') LIMIT 1", 1, params, &rows, error))
		return FALSE;
	*busy = axis_db_result_get_n_rows(rows) > 0;
	return TRUE;
}

/* The review, on @conn; @j keeps what was judged (for the record). */
static gboolean
review(
	AxisImport         *self,
	AxisDbConn         *conn,
	const gchar        *module,
	gint64              owner_id,
	gint64              file_id,
	Judged             *j,
	AxisImportRename  **out_p,
	GError            **error
){
	g_autoptr(AxisImportRename) out = g_new0(AxisImportRename, 1);
	g_autoptr(GString) digest = g_string_new("rename");
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GPtrArray) names = NULL;
	g_autoptr(GError) local = NULL;
	g_auto(GStrv) parts = NULL;
	g_autofree gchar *problem = NULL;
	g_autofree gchar *current = NULL;
	g_autofree gchar *to = NULL;
	g_autofree gchar *old_stem = NULL;
	g_autofree gchar *new_stem = NULL;
	AxisImportRenameName *video;
	AxisImportSettings settings;
	struct stat st;
	gboolean busy = FALSE;
	guint n;
	guint i;
	gint root = -1;
	gint dir = -1;

	*out_p = NULL;
	memset(j, 0, sizeof(*j));
	out->module = g_strdup(module);
	out->owner_id = owner_id;
	out->file_id = file_id;
	out->names = g_ptr_array_new_with_free_func((GDestroyNotify)name_free);
	out->folder = g_strdup("");
	if (!read_file(conn, file_id, &j->file, error))
		return FALSE;
	if (j->file == NULL) {
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_NOT_FOUND, "There is no such file in the "
			"library.");
		return FALSE;
	}
	out->volume_name = g_strdup(j->file->volume_name);
	out->root_name = g_strdup(j->file->root_name);
	parts = axis_import_stored_parts(j->file->rel);
	if (parts == NULL || (n = g_strv_length(parts)) == 0) {
		out->refused = g_strdup("Its recorded place is not valid.");
		goto judged;
	}
	{
		const gchar *slash = strrchr(j->file->rel, '/');

		g_free(out->folder);
		out->folder = slash != NULL ? g_strndup(j->file->rel, (gsize)(slash - j->file->rel)) : g_strdup("");
	}
	current = g_strdup(parts[n - 1]);
	j->owner = axis_import_find_owner(self, module);
	if (j->owner == NULL || j->owner->info->file_link == NULL) {
		out->refused = g_strdup("Nothing in this version of Axis can rename the files of that.");
		goto judged;
	}
	if (!j->owner->info->file_link(j->owner->data, conn, owner_id, file_id, &j->link, error))
		return FALSE;
	if (!j->owner->info->resolve(j->owner->data, conn, 0, owner_id, &j->target, &problem, error))
		return FALSE;
	if (j->target == NULL) {
		out->refused = g_strdup(problem != NULL ? problem : "There is no such title.");
		goto judged;
	}
	out->label = g_strdup(j->target->label);
	if (j->link == NULL) {
		out->refused = g_strdup_printf("This file is not linked to %s.", j->target->label);
		goto judged;
	}
	if (j->owner->info->match != NULL) {
		g_autofree gchar *reason = NULL;

		if (j->owner->info->assigned == NULL || j->link->items->len == 0 ||
		    !j->owner->info->assigned(j->owner->data, j->target, j->link->items, &j->unit, &reason) || j->unit == NULL) {
			g_clear_pointer(&j->unit, axis_import_unit_free);
			out->refused = g_strdup_printf("What it holds cannot be named (%s).", reason != NULL ? reason :
				"its episodes are not the series' any more");
			goto judged;
		}
		g_free(out->label);
		out->label = g_strdup_printf("%s %s", j->target->label, j->unit->label);
	}
	axis_import_settings_read(self, &settings);
	if (!settings.rename)
		out->refused = g_strdup("Renaming is off in Settings, under Imports, so an import keeps a file's own name; "
			"this one keeps its name too.");
	axis_import_settings_clear(&settings);
	if (out->refused != NULL)
		goto judged;
	if (g_strcmp0(j->link->hand_how, "linked") != 0) {
		out->refused = g_strdup("Only a file linked by hand on the links page is renamed here. Axis names a file "
			"when it imports it, and leaves the names of the files it found on the disk as they are.");
		goto judged;
	}
	if (g_strcmp0(j->file->kind, "video") != 0 || g_strcmp0(j->file->state, "present") != 0) {
		out->refused = g_strdup("It is not a video file that the library sees on its disk now.");
		goto judged;
	}
	if (j->file->pinned) {
		out->refused = g_strdup("It has another name on its disk, or a download still holds it: Axis leaves a pinned "
			"file's name as it is.");
		goto judged;
	}
	if (!import_open(conn, module, owner_id, &out->refused, error) ||
	    (out->refused == NULL && !axis_import_converting(conn, file_id, &busy, error)))
		return FALSE;
	if (out->refused == NULL && busy)
		out->refused = g_strdup("A conversion of this file is under way: its result takes the file's name. Wait for "
			"it to end.");
	if (out->refused != NULL)
		goto judged;
	to = new_name(self, j, current, &problem);
	if (to == NULL) {
		out->refused = g_steal_pointer(&problem);
		goto judged;
	}
	if (strcmp(to, current) == 0) {
		out->same = TRUE;
		goto judged;
	}

	/* The folder, through a read guard, without a link. */
	guard = axis_volume_guard_acquire(self->storage, j->file->volume_id, AXIS_VOLUME_INTENT_READ, &local);
	if (guard != NULL)
		root = axis_volume_guard_open_dir(guard, j->file->root_path, &local);
	if (root >= 0) {
		dir = axis_import_open_below(root, parts, n - 1, axis_volume_guard_get_dev(guard), &local);
		close(root);
	}
	if (dir < 0) {
		out->refused = g_strdup_printf("Its folder cannot be looked at now (%s). Nothing was renamed.",
			local != NULL ? local->message : "unknown");
		goto judged;
	}
	if (fstatat(dir, current, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode) ||
	    (gint64)st.st_ino != j->file->inode) {
		out->refused = g_strdup("The file on its disk is not the one the library records (it is gone, or another "
			"file has its name): scan the library, then look again. Nothing was renamed.");
		close(dir);
		goto judged;
	}
	video = g_new0(AxisImportRenameName, 1);
	video->from = stored_name(current);
	video->to = stored_name(to);
	video->file_id = file_id;
	video->inode = j->file->inode;
	g_ptr_array_add(out->names, video);
	if (!name_free_there(conn, j->file->root_id, out->folder, dir, video, error)) {
		close(dir);
		return FALSE;
	}
	/* Its subtitles: as an import names a film's, after its new stem. */
	old_stem = stem_of(current);
	new_stem = stem_of(to);
	names = folder_names(dir);
	if (names != NULL)
		g_ptr_array_sort(names, compare_names);
	for (i = 0; names != NULL && i < names->len && out->names->len <= RENAME_SUBTITLES_MAX; i++) {
		const gchar *sub_name = g_ptr_array_index(names, i);
		AxisImportSubtitle sub;
		AxisImportRenameName *one;
		g_autofree gchar *rel = NULL;
		gchar *candidate = NULL;
		guint number;

		if (axis_import_file_kind(sub_name, strlen(sub_name)) != AXIS_IMPORT_FILE_SUBTITLE ||
		    !subtitle_of(sub_name, old_stem, names) || !axis_import_subtitle_read(sub_name, strlen(sub_name), &sub) ||
		    fstatat(dir, sub_name, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode))
			continue;
		/* A number tells apart two that would have one name. */
		for (number = sub.language == NULL ? 1 : 0; number < 100; number++) {
			g_autofree gchar *stored = NULL;
			gboolean taken = FALSE;
			guint k;

			g_free(candidate);
			candidate = axis_import_subtitle_name(new_stem, &sub, number);
			stored = stored_name(candidate);
			for (k = 0; k < out->names->len && !taken; k++)
				taken = strcmp(((AxisImportRenameName *)g_ptr_array_index(out->names, k))->to, stored) == 0;
			if (!taken)
				break;
		}
		if (candidate == NULL || strcmp(candidate, sub_name) == 0) {
			g_free(candidate);
			continue;
		}
		one = g_new0(AxisImportRenameName, 1);
		one->from = stored_name(sub_name);
		one->to = stored_name(candidate);
		one->inode = (gint64)st.st_ino;
		one->subtitle = TRUE;
		g_free(candidate);
		rel = rel_in(out->folder, one->from);
		if (!indexed_at(conn, j->file->root_id, rel, &one->file_id, error) ||
		    !name_free_there(conn, j->file->root_id, out->folder, dir, one, error)) {
			name_free(one);
			close(dir);
			return FALSE;
		}
		g_ptr_array_add(out->names, one);
	}
	close(dir);

judged:
	out->ready = out->refused == NULL && !out->same && out->names->len > 0;
	for (i = 0; i < out->names->len; i++) {
		const AxisImportRenameName *one = g_ptr_array_index(out->names, i);

		if (one->problem != NULL)
			out->ready = FALSE;
		g_string_append_printf(digest, "|%s>%s:%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT ":%s", one->from, one->to,
			one->inode, one->file_id, one->problem != NULL ? one->problem : "");
	}
	g_string_append_printf(digest, "|%" G_GINT64_FORMAT "|%" G_GINT64_FORMAT "|%s|%s|%s|%d", file_id,
		j->file != NULL ? j->file->inode : 0, j->file != NULL ? j->file->rel : "", out->label != NULL ? out->label : "",
		out->refused != NULL ? out->refused : "", out->same);
	out->digest = g_compute_checksum_for_string(G_CHECKSUM_MD5, digest->str, -1);
	*out_p = g_steal_pointer(&out);
	return TRUE;
}

gboolean
axis_import_rename_preview(
	AxisImport         *self,
	const gchar        *module,
	gint64              owner_id,
	gint64              file_id,
	AxisImportRename  **rename,
	GError            **error
){
	AxisDbConn *conn;
	Judged j;
	gboolean ok;

	g_return_val_if_fail(self != NULL && module != NULL && rename != NULL, FALSE);

	*rename = NULL;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = review(self, conn, module, owner_id, file_id, &j, rename, error);
	judged_clear(&j);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* ── The record ─────────────────────────────────────────────────── */

typedef struct
{
	AxisImport        *self;
	AxisImportRename  *rename;
	gint64             root_id;
	gint               dir;	/* the folder, for each renamed name's times */
	GArray            *rows;	/* gint64: the rows of intent, one for each name */
	const gchar       *user;
	const AxisImportOwner *owner;
	const AxisImportTarget *target;	/* (nullable) for the history */
} Record;

/* The history's words: what was renamed. */
static gchar *
event_text(
	const AxisImportRename  *rename,
	const gchar             *user
){
	g_autoptr(GString) text = g_string_new(NULL);
	guint renamed = 0;
	guint i;

	for (i = 0; i < rename->names->len; i++) {
		const AxisImportRenameName *one = g_ptr_array_index(rename->names, i);
		g_autofree gchar *from = axis_library_name_display(one->from);
		g_autofree gchar *to = axis_library_name_display(one->to);

		if (!one->renamed)
			continue;
		g_string_append_printf(text, "%s%s to %s", renamed > 0 ? "; " : "", from, to);
		renamed++;
	}
	return g_strdup_printf("%s renamed %s to match its link made by hand (%s), in its folder: %s.", user != NULL ? user :
		"A person", rename->names->len > 1 ? "a file and its subtitles" : "a file", rename->label != NULL ?
		rename->label : "its title", text->str);
}

static gboolean
record_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Record *rec = data;
	g_autoptr(GString) ids = g_string_new("{");
	g_autofree gchar *root = axis_import_int_text(rec->root_id);
	guint i;

	for (i = 0; i < rec->rows->len; i++)
		g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(rec->rows, gint64, i));
	g_string_append_c(ids, '}');
	for (i = 0; i < rec->rename->names->len; i++) {
		const AxisImportRenameName *one = g_ptr_array_index(rec->rename->names, i);
		g_autofree gchar *id = NULL;
		g_autofree gchar *ino = NULL;
		g_autofree gchar *from = NULL;
		g_autofree gchar *to = NULL;
		g_autofree gchar *cs = NULL;
		g_autofree gchar *cn = NULL;
		g_autoptr(GString) bytes = NULL;
		struct stat st;
		const gchar *params[8];

		if (!one->renamed)
			continue;
		id = axis_import_int_text(one->file_id);
		ino = axis_import_int_text(one->inode);
		from = rel_in(rec->rename->folder, one->from);
		to = rel_in(rec->rename->folder, one->to);
		/* Its change time as the rename left it, so that a scan does not take
		 * the renamed file for one whose content changed. */
		if (rec->dir >= 0 && axis_library_name_decode(one->to, &bytes) &&
		    fstatat(rec->dir, bytes->str, &st, AT_SYMLINK_NOFOLLOW) == 0 && (gint64)st.st_ino == one->inode) {
			cs = axis_import_int_text((gint64)st.st_ctim.tv_sec);
			cn = axis_import_int_text((gint64)st.st_ctim.tv_nsec);
		}
		params[0] = root;
		params[1] = from;
		params[2] = to;
		params[3] = ino;
		params[4] = axis_library_name_is_invalid(to) ? "true" : "false";
		params[5] = cs;
		params[6] = cn;
		params[7] = one->file_id > 0 ? id : NULL;
		/* By its id, or (a subtitle the review found no row for) by its old
		 * path; only while it is that inode at the old path. */
		if (!axis_db_conn_exec(conn, "UPDATE library_file SET rel_path = $3, name_invalid_utf8 = $5::boolean,"
		        " ctime_sec = coalesce($6::bigint, ctime_sec), ctime_nsec = coalesce($7::integer, ctime_nsec),"
		        " moved_at = now() WHERE root_id = $1::bigint AND path_hash = library_path_hash($2) AND rel_path = $2"
		        " AND inode = $4::bigint AND ($8::bigint IS NULL OR id = $8::bigint)", 8, params, NULL, error))
			return FALSE;
	}
	{
		const gchar *params[1];

		params[0] = ids->str;
		if (!axis_db_conn_exec(conn, "DELETE FROM library_rename WHERE id = ANY ($1::bigint[])", 1, params, NULL,
		        error))
			return FALSE;
	}
	if (rec->owner != NULL && rec->target != NULL && rec->owner->info->note != NULL) {
		g_autofree gchar *text = event_text(rec->rename, rec->user);

		if (!rec->owner->info->note(rec->owner->data, conn, rec->target, "hand_link", text, rec->user, error))
			return FALSE;
	}
	return TRUE;
}

/* Whether the record is there: no row of intent left. */
static gboolean
record_there(
	AxisDbConn  *conn,
	gpointer     data,
	gboolean    *there,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GString) ids = g_string_new("{");
	Record *rec = data;
	const gchar *params[1];
	guint i;

	*there = FALSE;
	for (i = 0; i < rec->rows->len; i++)
		g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(rec->rows, gint64, i));
	g_string_append_c(ids, '}');
	params[0] = ids->str;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM library_rename WHERE id = ANY ($1::bigint[])", 1, params, &rows,
	        error))
		return FALSE;
	*there = axis_db_result_get_n_rows(rows) == 0;
	return TRUE;
}

/* The title's folder, for the media servers (best effort). */
static void
tell_servers(
	AxisImport              *self,
	gint64                   root_id,
	const AxisImportRename  *rename
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GError) local = NULL;
	g_auto(GStrv) parts = axis_import_stored_parts(rename->folder);
	g_autofree gchar *root = axis_import_int_text(root_id);
	g_autofree gchar *folder = NULL;
	const gchar *params[1];

	if (parts == NULL || parts[0] == NULL)
		return;
	params[0] = root;
	if (!axis_db_pool_exec(self->pool, "SELECT CASE WHEN r.rel_path = '' THEN v.path ELSE v.path || '/' || r.rel_path"
	        " END FROM library_root r JOIN volume v ON v.id = r.volume_id WHERE r.id = $1::bigint", 1, params, &rows,
	        &local) || axis_db_result_get_n_rows(rows) == 0)
		return;
	folder = g_strconcat(axis_db_result_get_text(rows, 0, 0), "/", parts[0], NULL);
	if (!axis_compat_notify_record(self->pool, self->settings, folder, AXIS_COMPAT_CHANGE_MODIFIED, &local))
		g_warning("rename: the media servers could not be told which folder changed (they find it when they scan): "
			"%s", local != NULL ? local->message : "unknown");
}

gboolean
axis_import_rename(
	AxisImport               *self,
	const gchar              *module,
	gint64                    owner_id,
	gint64                    file_id,
	const gchar              *digest,
	const gchar              *user,
	AxisImportRenameOutcome  *outcome,
	AxisImportRename        **rename_out,
	GError                  **error
){
	g_autoptr(AxisImportRename) rename = NULL;
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GArray) rows = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GError) local = NULL;
	g_auto(GStrv) parts = NULL;
	g_autofree gchar *who = axis_import_text_cut(user, 200);
	g_autofree gchar *root_text = NULL;
	AxisDbConn *conn;
	Record rec;
	Judged j;
	gboolean ok;
	gboolean stopped = FALSE;
	guint renamed = 0;
	guint i;
	gint root = -1;
	gint dir = -1;
	gint64 root_id = 0;

	g_return_val_if_fail(self != NULL && module != NULL && outcome != NULL && user != NULL, FALSE);

	*outcome = AXIS_IMPORT_RENAME_REFUSED;
	if (rename_out != NULL)
		*rename_out = NULL;
	memset(&j, 0, sizeof(j));
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	/* The title locked, then everything judged again under the lock; the
	 * records of intent are committed with it. */
	ok = axis_db_conn_begin(conn, error);
	if (ok) {
		const AxisImportOwner *owner = axis_import_find_owner(self, module);

		if (owner != NULL && owner->info->assign_lock != NULL && owner_id > 0)
			ok = owner->info->assign_lock(owner->data, conn, owner_id, error);
	}
	ok = ok && review(self, conn, module, owner_id, file_id, &j, &rename, error);
	if (!ok)
		goto done;
	if (g_strcmp0(rename->digest, digest) != 0) {
		*outcome = AXIS_IMPORT_RENAME_CHANGED;
		goto done;
	}
	if (!rename->ready)
		goto done;
	root_id = j.file->root_id;
	root_text = axis_import_int_text(root_id);
	for (i = 0; ok && i < rename->names->len; i++) {
		const AxisImportRenameName *one = g_ptr_array_index(rename->names, i);
		g_autoptr(AxisDbResult) inserted = NULL;
		g_autofree gchar *id = one->file_id > 0 ? axis_import_int_text(one->file_id) : NULL;
		g_autofree gchar *ino = axis_import_int_text(one->inode);
		const gchar *params[7];
		gint64 row = 0;

		params[0] = root_text;
		params[1] = id;
		params[2] = rename->folder;
		params[3] = one->from;
		params[4] = one->to;
		params[5] = ino;
		params[6] = who;
		ok = axis_db_conn_exec(conn, "INSERT INTO library_rename (root_id, file_id, dir_path, from_name, to_name, inode,"
			" by_user) VALUES ($1::bigint, $2::bigint, $3, $4, $5, $6::bigint, $7) RETURNING id", 7, params, &inserted,
			error) && axis_db_result_get_int64(inserted, 0, 0, &row);
		g_array_append_val(rows, row);
	}
	ok = ok && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	conn = NULL;
	if (!ok)
		goto done;

	/* The renames, the video file first. */
	parts = axis_import_stored_parts(j.file->rel);
	guard = axis_volume_guard_acquire(self->storage, j.file->volume_id, AXIS_VOLUME_INTENT_WRITE, &local);
	if (guard != NULL)
		root = axis_volume_guard_open_dir(guard, j.file->root_path, &local);
	if (root >= 0 && parts != NULL && g_strv_length(parts) > 0) {
		dir = axis_import_open_below(root, parts, g_strv_length(parts) - 1, axis_volume_guard_get_dev(guard), &local);
		close(root);
	} else if (root >= 0) {
		close(root);
	}
	for (i = 0; i < rename->names->len; i++) {
		AxisImportRenameName *one = g_ptr_array_index(rename->names, i);
		g_autoptr(GString) from = NULL;
		g_autoptr(GString) to = NULL;
		g_autoptr(GError) failed = NULL;

		if (dir < 0 || !axis_library_name_decode(one->from, &from) || !axis_library_name_decode(one->to, &to) ||
		    !axis_volume_write_rename(guard, dir, from->str, (guint64)one->inode, to->str, &failed)) {
			g_autofree gchar *shown = axis_library_name_display(one->to);
			const GError *why = failed != NULL ? failed : local;

			one->problem = g_error_matches(why, G_IO_ERROR, G_IO_ERROR_EXISTS) ?
				g_strdup_printf("A file named %s is in that folder now: Axis does not replace it, and renamed nothing "
					"more.", shown) :
				g_strdup_printf("It could not be renamed (%s), and nothing more was.", why != NULL ? why->message :
					"unknown");
			stopped = TRUE;
			break;
		}
		one->renamed = TRUE;
		renamed++;
	}
	if (renamed > 0)
		g_message("rename: %s renamed %u %s of %s to match its link made by hand", who, renamed,
			renamed == 1 ? "name" : "names", rename->label);
	memset(&rec, 0, sizeof(rec));
	rec.self = self;
	rec.rename = rename;
	rec.root_id = root_id;
	rec.dir = dir;
	rec.rows = rows;
	rec.user = who;
	rec.owner = renamed > 0 ? j.owner : NULL;
	rec.target = j.target;
	/* A test's: the record fails here as a lost database would, or the
	 * daemon stops between the renames and their record. */
	if (renamed > 0 && axis_import_hook(self, "rename_moved", 0, file_id) != AXIS_IMPORT_HOOK_GO) {
		g_clear_error(&local);
		g_set_error_literal(&local, G_IO_ERROR, G_IO_ERROR_FAILED, "the test's hook failed the record");
		ok = FALSE;
	} else {
		g_clear_error(&local);
		ok = axis_db_pool_record(self->pool, "recording a file renamed", record_work, record_there, &rec, &local);
	}
	if (dir >= 0)
		close(dir);
	if (!ok && renamed == 0) {
		/* Nothing was renamed: the rows of intent are the cleanup's to
		 * forget, by what it finds. */
		g_debug("rename: the rows of intent of a rename that renamed nothing stay for the clean-up: %s",
			local != NULL ? local->message : "?");
		*outcome = AXIS_IMPORT_RENAME_STOPPED;
		ok = TRUE;
	} else if (!ok) {
		g_warning("rename: %s was renamed, but that could not be recorded (the clean-up job records it): %s",
			rename->label, local != NULL ? local->message : "?");
		g_free(rename->refused);
		rename->refused = g_strdup_printf("It was renamed, but the database could not be reached to record that (%s): "
			"the clean-up job finishes the record within the hour.", local != NULL ? local->message : "unknown");
		*outcome = AXIS_IMPORT_RENAME_UNRECORDED;
		ok = TRUE;
	} else {
		*outcome = stopped ? AXIS_IMPORT_RENAME_STOPPED : AXIS_IMPORT_RENAME_DONE;
		if (renamed > 0)
			tell_servers(self, root_id, rename);
	}

done:
	if (conn != NULL) {
		axis_db_conn_rollback(conn, NULL);
		axis_db_pool_release(self->pool, conn);
	}
	judged_clear(&j);
	if (ok && rename_out != NULL)
		*rename_out = g_steal_pointer(&rename);
	return ok;
}

/* ── After a stop ───────────────────────────────────────────────── */

typedef struct
{
	gint64       id;
	gint64       root_id;
	gint64       file_id;
	const gchar *folder;
	const gchar *from;
	const gchar *to;
	gint64       inode;
	gboolean     finish;	/* at the new name: the record; else forgotten */
	gint64       ctime_sec;
	gint64       ctime_nsec;
} Settle;

static gboolean
settle_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Settle *s = data;
	g_autofree gchar *id = axis_import_int_text(s->id);

	if (s->finish) {
		g_autofree gchar *root = axis_import_int_text(s->root_id);
		g_autofree gchar *file = s->file_id > 0 ? axis_import_int_text(s->file_id) : NULL;
		g_autofree gchar *ino = axis_import_int_text(s->inode);
		g_autofree gchar *from = rel_in(s->folder, s->from);
		g_autofree gchar *to = rel_in(s->folder, s->to);
		g_autofree gchar *cs = axis_import_int_text(s->ctime_sec);
		g_autofree gchar *cn = axis_import_int_text(s->ctime_nsec);
		const gchar *params[8];

		params[0] = root;
		params[1] = from;
		params[2] = to;
		params[3] = ino;
		params[4] = axis_library_name_is_invalid(to) ? "true" : "false";
		params[5] = cs;
		params[6] = cn;
		params[7] = file;
		/* Only while the index still has it at the old path: a scan may have
		 * found the move first. */
		if (!axis_db_conn_exec(conn, "UPDATE library_file SET rel_path = $3, name_invalid_utf8 = $5::boolean,"
		        " ctime_sec = $6::bigint, ctime_nsec = $7::integer, moved_at = now() WHERE root_id = $1::bigint"
		        " AND path_hash = library_path_hash($2) AND rel_path = $2 AND inode = $4::bigint"
		        " AND ($8::bigint IS NULL OR id = $8::bigint)", 8, params, NULL, error))
			return FALSE;
	}
	{
		const gchar *params[1];

		params[0] = id;
		return axis_db_conn_exec(conn, "DELETE FROM library_rename WHERE id = $1::bigint", 1, params, NULL, error);
	}
}

static gboolean
settle_there(
	AxisDbConn  *conn,
	gpointer     data,
	gboolean    *there,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	Settle *s = data;
	g_autofree gchar *id = axis_import_int_text(s->id);
	const gchar *params[1];

	*there = FALSE;
	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM library_rename WHERE id = $1::bigint", 1, params, &rows, error))
		return FALSE;
	*there = axis_db_result_get_n_rows(rows) == 0;
	return TRUE;
}

gboolean
axis_import_recover_renames(
	AxisImport               *self,
	gint64                    older_than_s,
	AxisImportCleanupReport  *report,
	GError                  **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *age = axis_import_int_text(MAX(older_than_s, 0));
	const gchar *params[1];
	guint i;

	g_return_val_if_fail(self != NULL, FALSE);

	params[0] = age;
	if (!axis_db_pool_exec(self->pool, "SELECT n.id, n.root_id, coalesce(n.file_id, 0), n.dir_path, n.from_name,"
	        " n.to_name, n.inode, r.volume_id, r.rel_path FROM library_rename n JOIN library_root r ON r.id = n.root_id"
	        " WHERE n.created_at <= now() - $1::bigint * interval '1 second' ORDER BY n.id LIMIT 500", 1, params, &rows,
	        error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		g_autoptr(AxisVolumeGuard) guard = NULL;
		g_autoptr(GString) from = NULL;
		g_autoptr(GString) to = NULL;
		g_autoptr(GError) local = NULL;
		g_auto(GStrv) parts = axis_import_stored_parts(axis_db_result_get_text(rows, i, 3));
		struct stat st;
		gboolean at_new = FALSE;
		gboolean at_old = FALSE;
		gboolean new_free = FALSE;
		gint64 volume = 0;
		gint root;
		gint dir = -1;
		Settle s;

		memset(&s, 0, sizeof(s));
		axis_db_result_get_int64(rows, i, 0, &s.id);
		axis_db_result_get_int64(rows, i, 1, &s.root_id);
		axis_db_result_get_int64(rows, i, 2, &s.file_id);
		s.folder = axis_db_result_get_text(rows, i, 3);
		s.from = axis_db_result_get_text(rows, i, 4);
		s.to = axis_db_result_get_text(rows, i, 5);
		axis_db_result_get_int64(rows, i, 6, &s.inode);
		axis_db_result_get_int64(rows, i, 7, &volume);
		if (parts == NULL || !axis_library_name_decode(s.from, &from) || !axis_library_name_decode(s.to, &to))
			continue;
		/* A disk that cannot be read now tells nothing: next time. */
		guard = axis_volume_guard_acquire(self->storage, volume, AXIS_VOLUME_INTENT_READ, NULL);
		if (guard == NULL)
			continue;
		root = axis_volume_guard_open_dir(guard, axis_db_result_get_text(rows, i, 8), NULL);
		if (root >= 0) {
			dir = axis_import_open_below(root, parts, g_strv_length(parts), axis_volume_guard_get_dev(guard), NULL);
			close(root);
		}
		if (dir < 0)
			continue;
		if (fstatat(dir, to->str, &st, AT_SYMLINK_NOFOLLOW) == 0) {
			at_new = S_ISREG(st.st_mode) && (gint64)st.st_ino == s.inode;
			s.ctime_sec = (gint64)st.st_ctim.tv_sec;
			s.ctime_nsec = (gint64)st.st_ctim.tv_nsec;
		} else {
			new_free = errno == ENOENT;
		}
		if (!at_new && fstatat(dir, from->str, &st, AT_SYMLINK_NOFOLLOW) == 0)
			at_old = S_ISREG(st.st_mode) && (gint64)st.st_ino == s.inode;
		close(dir);
		/* Looked at again through the guard: the disk is still the one. */
		if (!axis_volume_guard_check(guard, NULL))
			continue;
		if (!at_new && !(at_old && new_free))
			continue;
		s.finish = at_new;
		if (!axis_db_pool_record(self->pool, "recording a file renamed", settle_work, settle_there, &s, &local)) {
			g_warning("import cleanup: a rename's record could not be finished yet: %s", local != NULL ?
				local->message : "?");
			continue;
		}
		if (at_new)
			g_message("import cleanup: a file renamed to match its link had its record unfinished; it is finished now");
		if (report != NULL)
			report->recovered++;
	}
	return TRUE;
}
