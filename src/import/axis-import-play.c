/*
 * axis-import-play.c - opening a file of a download to be played, for the
 * person who decides what to do with a blocked import
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A file is named by its import's number and its position in the import's
 * list (import_file), never by a path.  Its place is resolved as the import
 * resolves it (axis_import_open_found_why()): the source's volume through a
 * read guard, the source and every folder under it opened with O_NOFOLLOW,
 * the file with O_RDONLY | O_NOFOLLOW | O_CLOEXEC.  A symbolic link in the
 * way is therefore never followed: it is refused, as the walk and the
 * import refuse it.  The file must still be the one the import read: its
 * inode and size, and its modification time when the import recorded it.
 *
 * Reading a file a download client is writing or seeding is harmless: the
 * descriptor is read-only, no lock is taken, and nothing is written.
 */

#include "import/axis-import-private.h"

#include <string.h>
#include <unistd.h>

#include "db/axis-db-error.h"
#include "library/axis-library-name.h"
#include "storage/axis-storage-error.h"

void
axis_import_play_info_free(AxisImportPlayInfo *info)
{
	if (info == NULL)
		return;
	g_free(info->message);
	g_free(info->title_label);
	g_free(info->module);
	g_free(info->state);
	g_free(info->release_name);
	g_free(info->path);
	g_free(info->name);
	g_free(info->video_codec);
	g_free(info->unit_label);
	g_free(info);
}

gboolean
axis_import_play_state_allows(
	const gchar *state,
	gboolean     files_left
){
	if (state == NULL)
		return FALSE;
	if (g_strcmp0(state, "blocked") == 0 || g_strcmp0(state, "waiting") == 0 || g_strcmp0(state, "partial") == 0 ||
	    g_strcmp0(state, "dismissed") == 0)
		return TRUE;
	return g_strcmp0(state, "imported") == 0 && files_left;
}

/* Whether a folder name (in any case) is the folder of a disc's video. */
static gboolean
disc_folder(const gchar *part)
{
	return g_ascii_strcasecmp(part, "VIDEO_TS") == 0 || g_ascii_strcasecmp(part, "BDMV") == 0 ||
		g_ascii_strcasecmp(part, "HVDVD_TS") == 0 || g_ascii_strcasecmp(part, "AUDIO_TS") == 0;
}

gboolean
axis_import_play_file_ok(
	const gchar  *kind,
	const gchar  *path,
	const gchar **why
){
	g_auto(GStrv) parts = NULL;
	gsize length;
	guint i;

	if (g_strcmp0(kind, "video") != 0) {
		if (why != NULL)
			*why = "It is not a video file.";
		return FALSE;
	}
	if (path == NULL)
		path = "";
	length = strlen(path);
	if (length >= 4 && g_ascii_strcasecmp(path + length - 4, ".vob") == 0) {
		if (why != NULL)
			*why = "It is one part of a disc, which does not play alone.";
		return FALSE;
	}
	parts = g_strsplit(path, "/", -1);
	for (i = 0; parts[i] != NULL; i++) {
		if (disc_folder(parts[i])) {
			if (why != NULL)
				*why = "It is a part of a disc, which does not play alone.";
			return FALSE;
		}
	}
	return TRUE;
}

/* The file's folder and name as raw bytes, as the walk found them. */
static AxisImportFound *
found_of(
	const gchar *path,
	const gchar *source_path,
	gint64       size,
	gint64       inode
){
	AxisImportFound *f = g_new0(AxisImportFound, 1);
	g_autoptr(GString) bytes = NULL;
	const gchar *slash;

	f->path = g_strdup(path);
	if (!axis_library_name_decode(f->path[0] != '\0' ? f->path : source_path, &bytes) || bytes == NULL)
		bytes = g_string_new(f->path);
	slash = strrchr(bytes->str, '/');
	f->name = g_strdup(slash != NULL ? slash + 1 : bytes->str);
	f->dir = f->path[0] != '\0' && slash != NULL ? g_strndup(bytes->str, (gsize)(slash - bytes->str)) : g_strdup("");
	f->type = AXIS_IMPORT_FOUND_FILE;
	f->kind = AXIS_IMPORT_FILE_VIDEO;
	f->size = (guint64)MAX(size, 0);
	f->inode = (guint64)MAX(inode, 0);
	f->unit_of = -1;
	return f;
}

/* For a series' file: the episodes Axis reads from its name, and what they
 * should run, as the import's own rule reads them. */
static void
read_unit(
	AxisImport         *self,
	AxisDbConn         *conn,
	gint64              download_id,
	gint64              owner_id,
	const gchar        *name,
	AxisImportPlayInfo *info
){
	const AxisImportOwner *owner = axis_import_find_owner(self, info->module);
	g_autoptr(AxisImportTarget) target = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *problem = NULL;
	g_autofree gchar *ext = NULL;
	g_autofree gchar *stem = NULL;
	g_autoptr(AxisRelease) parsed = NULL;
	g_autofree gchar *why = NULL;
	AxisImportUnit *unit = NULL;
	gsize length = strlen(name);

	if (owner == NULL || owner->info->match == NULL)
		return;
	if (!owner->info->resolve(owner->data, conn, download_id, owner_id, &target, &problem, &error) || target == NULL)
		return;
	ext = axis_import_extension(name, length);
	stem = ext != NULL ? g_strndup(name, length - strlen(ext)) : g_strdup(name);
	parsed = axis_release_parse(stem);
	if (owner->info->match(owner->data, target, parsed, name, &unit, &why) && unit != NULL) {
		info->unit_label = g_strdup(unit->label);
		info->expected_ms = (gint64)unit->runtime_minutes * 60 * 1000;
	}
	axis_import_unit_free(unit);
}

#define FILE_COLUMNS "i.state, i.module, i.title_label, i.release_name, i.source_volume_id, i.source_path," \
	" i.download_id, i.owner_id, " AXIS_IMPORT_FILES_LEFT("i.") ", f.position, f.path, f.kind, f.size, f.inode," \
	" f.duration_ms, f.width, f.height, f.video_codec, f.source_mtime_ns"

#define AWAY_TEXT "The disk that holds this download is offline or does not answer. Try again when it is back."
#define CHANGED_TEXT "The file has changed since the import read it (its size or its time differs), so Axis does not " \
	"play it: it may still be downloading or may have been replaced. Retry the import to read it again."

static void
refuse(
	AxisImportPlayInfo   *info,
	AxisImportPlayStatus  status,
	const gchar          *message
){
	info->status = status;
	g_free(info->message);
	info->message = g_strdup(message);
}

gboolean
axis_import_play_open(
	AxisImport           *self,
	gint64                import_id,
	gint                  position,
	gboolean              want_fd,
	AxisImportPlayInfo  **info_out,
	gint                 *fd_out,
	struct stat          *st_out,
	GError              **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisImportPlayInfo) info = NULL;
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *id = NULL;
	g_autofree gchar *pos = NULL;
	AxisImportFound *found = NULL;
	const gchar *params[2];
	const gchar *source_path;
	const gchar *why = NULL;
	AxisDbConn *conn;
	AxisImportOpenWhy open_why = AXIS_IMPORT_OPEN_CHANGED;
	gboolean files_left = FALSE;
	gint64 volume_id = 0;
	gint64 download_id = 0;
	gint64 owner_id = 0;
	gint64 inode = 0;
	gint64 mtime_ns = 0;
	gint64 value = 0;
	struct stat st;
	gint dir = -1;
	gint fd = -1;

	g_return_val_if_fail(self != NULL, FALSE);

	if (info_out != NULL)
		*info_out = NULL;
	if (fd_out != NULL)
		*fd_out = -1;
	id = axis_import_int_text(import_id);
	pos = axis_import_int_text(position);
	params[0] = id;
	params[1] = pos;
	info = g_new0(AxisImportPlayInfo, 1);
	info->import_id = import_id;
	info->position = position;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	if (!axis_db_conn_exec(conn, "SELECT " FILE_COLUMNS " FROM import i JOIN import_file f ON f.import_id = i.id"
	        " WHERE i.id = $1::bigint AND f.position = $2::integer", 2, params, &row, error)) {
		axis_db_pool_release(self->pool, conn);
		return FALSE;
	}
	if (axis_db_result_get_n_rows(row) == 0) {
		axis_db_pool_release(self->pool, conn);
		refuse(info, AXIS_IMPORT_PLAY_NO_SUCH, "There is no such file in this import.");
		goto done;
	}
	info->state = g_strdup(axis_db_result_get_text(row, 0, 0));
	info->module = g_strdup(axis_db_result_get_text(row, 0, 1));
	info->title_label = g_strdup(axis_db_result_get_text(row, 0, 2));
	info->release_name = g_strdup(axis_db_result_get_text(row, 0, 3));
	axis_db_result_get_int64(row, 0, 4, &volume_id);
	source_path = axis_db_result_get_text(row, 0, 5);
	axis_db_result_get_int64(row, 0, 6, &download_id);
	axis_db_result_get_int64(row, 0, 7, &owner_id);
	axis_db_result_get_boolean(row, 0, 8, &files_left);
	info->path = g_strdup(axis_db_result_get_text(row, 0, 10) != NULL ? axis_db_result_get_text(row, 0, 10) : "");
	axis_db_result_get_int64(row, 0, 12, &info->size);
	axis_db_result_get_int64(row, 0, 13, &inode);
	if (!axis_db_result_is_null(row, 0, 14))
		axis_db_result_get_int64(row, 0, 14, &info->duration_ms);
	axis_db_result_get_int64(row, 0, 15, &value);
	info->width = (gint)value;
	value = 0;
	axis_db_result_get_int64(row, 0, 16, &value);
	info->height = (gint)value;
	info->video_codec = g_strdup(axis_db_result_get_text(row, 0, 17));
	if (!axis_db_result_is_null(row, 0, 18))
		axis_db_result_get_int64(row, 0, 18, &mtime_ns);
	source_path = source_path != NULL ? source_path : "";
	{
		const gchar *whole = info->path[0] != '\0' ? info->path : source_path;
		const gchar *slash = strrchr(whole, '/');

		info->name = g_strdup(slash != NULL ? slash + 1 : whole);
	}

	if (!axis_import_play_state_allows(info->state, files_left)) {
		axis_db_pool_release(self->pool, conn);
		refuse(info, AXIS_IMPORT_PLAY_STATE, g_strcmp0(info->state, "imported") == 0 ?
			"This import is finished and its files are not left where they were, so there is nothing to play here." :
			"This import is being placed now, so its files cannot be played until it stops.");
		goto done;
	}
	if (!axis_import_play_file_ok(axis_db_result_get_text(row, 0, 11), info->path, &why)) {
		axis_db_pool_release(self->pool, conn);
		refuse(info, AXIS_IMPORT_PLAY_NOT_PLAYABLE, why);
		goto done;
	}
	found = found_of(info->path, source_path, info->size, inode);
	/* What Axis reads from a series' file's name. */
	read_unit(self, conn, download_id, owner_id, found->name, info);
	axis_db_pool_release(self->pool, conn);

	if (volume_id <= 0) {
		refuse(info, AXIS_IMPORT_PLAY_GONE, "The disk this download was on is not known to Axis any more.");
		goto done;
	}
	guard = axis_volume_guard_acquire(self->storage, volume_id, AXIS_VOLUME_INTENT_READ, &local);
	if (guard == NULL) {
		if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_FOUND))
			refuse(info, AXIS_IMPORT_PLAY_GONE, "The disk this download was on is not known to Axis any more.");
		else
			refuse(info, AXIS_IMPORT_PLAY_AWAY, AWAY_TEXT);
		goto done;
	}
	if (!axis_import_open_found_why(guard, source_path, found, &dir, &fd, &open_why, &local)) {
		if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_UNAVAILABLE)) {
			refuse(info, AXIS_IMPORT_PLAY_AWAY, AWAY_TEXT);
		} else if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED) &&
		           open_why == AXIS_IMPORT_OPEN_GONE) {
			/* Gone, as long as the volume is still the one proven. */
			if (!axis_volume_guard_check(guard, NULL))
				refuse(info, AXIS_IMPORT_PLAY_AWAY, AWAY_TEXT);
			else
				refuse(info, AXIS_IMPORT_PLAY_GONE, "The file is not where the import found it any more: the download "
					"was moved or deleted, or its client replaced it.");
		} else if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED) &&
		           open_why == AXIS_IMPORT_OPEN_CHANGED) {
			refuse(info, AXIS_IMPORT_PLAY_CHANGED, CHANGED_TEXT);
		} else if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED) ||
		           g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID)) {
			refuse(info, AXIS_IMPORT_PLAY_NOT_CONTAINED, "Axis does not play this file: a symbolic link, another disk, "
				"or something that is not a regular file is where the file should be.");
		} else if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
			refuse(info, AXIS_IMPORT_PLAY_GONE, "The folder of this download is not there any more.");
		} else {
			g_propagate_error(error, g_steal_pointer(&local));
			axis_import_found_free(found);
			return FALSE;
		}
		goto done;
	}
	if (dir >= 0)
		close(dir);
	if (fstat(fd, &st) != 0) {
		close(fd);
		refuse(info, AXIS_IMPORT_PLAY_GONE, "The file could not be read.");
		goto done;
	}
	/* The modification time the import recorded, when it did. */
	if (mtime_ns > 0 && (gint64)st.st_mtim.tv_sec * G_GINT64_CONSTANT(1000000000) + st.st_mtim.tv_nsec != mtime_ns) {
		close(fd);
		refuse(info, AXIS_IMPORT_PLAY_CHANGED, CHANGED_TEXT);
		goto done;
	}
	info->status = AXIS_IMPORT_PLAY_OK;
	if (want_fd && fd_out != NULL) {
		*fd_out = fd;
		if (st_out != NULL)
			*st_out = st;
	} else {
		close(fd);
	}
done:
	axis_import_found_free(found);
	if (info_out != NULL)
		*info_out = g_steal_pointer(&info);
	return TRUE;
}
