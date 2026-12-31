/*
 * axis-library-root.c - library roots: directories on volumes with a media
 * type
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A root is checked against its volume through a read guard: the volume
 * must be online, and the directory is opened beneath the guard's
 * descriptor without following a symbolic link or leaving the volume's
 * filesystem, then the guard is checked again so the walk cannot have
 * happened on a disk swapped in meanwhile.  Nesting is decided while the
 * volume's row is locked, so two roots added at once cannot nest.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "storage/axis-library-renames.h"
#include "storage/axis-storage-private.h"
#include "storage/axis-storage-path.h"
#include "storage/axis-volume-guard.h"
#include "storage/axis-volume-write.h"

#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define ROOT_COLUMNS \
	"id, volume_id, rel_path, media_type, name, " \
	"(extract(epoch FROM created_at) * 1000000)::bigint, mode"

static const gchar *const mode_names[] = { "keep", "handover", "import", "calibre" };

const gchar *
axis_root_mode_to_string(AxisRootMode mode)
{
	return (guint)mode < G_N_ELEMENTS(mode_names) ? mode_names[mode] : "keep";
}

gboolean
axis_root_mode_from_string(
	const gchar  *text,
	AxisRootMode *mode
){
	guint i;

	for (i = 0; text != NULL && i < G_N_ELEMENTS(mode_names); i++) {
		if (strcmp(text, mode_names[i]) == 0) {
			*mode = (AxisRootMode)i;
			return TRUE;
		}
	}
	return FALSE;
}

const gchar *
axis_storage_root_mode_refusal(
	AxisMediaType  media_type,
	const gchar   *rel_path,
	AxisRootMode   mode
){
	/* (add-books-module, design.md section 6e, "Never taken for a book's
	 * file": no library folder of any kind and of any media is one of Axis's
	 * own folders at the top of a disk (.axis-work, .axis-recycle,
	 * .axis-converted, and any other whose name begins with .axis-), or
	 * inside one, at any depth.) */
	if (rel_path != NULL) {
		g_auto(GStrv) parts = g_strsplit(rel_path, "/", -1);
		guint i;

		for (i = 0; parts[i] != NULL; i++) {
			if (g_str_has_prefix(parts[i], ".axis-"))
				return "Axis keeps its own files in folders whose names begin with .axis-, and a library folder "
					"cannot be one of them or inside one. Make a folder of its own on the disk, and choose that.";
		}
	}
	if (mode == AXIS_ROOT_MODE_KEEP)
		return NULL;
	if (mode != AXIS_ROOT_MODE_HANDOVER && mode != AXIS_ROOT_MODE_IMPORT && mode != AXIS_ROOT_MODE_CALIBRE)
		return "That is not a kind of library folder Axis knows.";
	/* (add-music-module, stage 4: a folder for Music may be an import
	 * folder too, and no other kind.) */
	if (media_type != AXIS_MEDIA_BOOKS && !(media_type == AXIS_MEDIA_MUSIC && mode == AXIS_ROOT_MODE_IMPORT))
		return mode == AXIS_ROOT_MODE_IMPORT ? "Only a library folder for Books or Music can be an import folder." :
			mode == AXIS_ROOT_MODE_CALIBRE ? "Only a library folder for Books can be a Calibre library." :
			"Only a library folder for Books can be an ingest folder.";
	/* (Stage 3.)  A Calibre library is only read: it may be the top of its
	 * disk (a library mounted read-only on its own), and Axis writes nothing
	 * in it, so Axis's own folders at that top are no matter; its read leaves
	 * out every name that begins with a dot.) */
	if (mode == AXIS_ROOT_MODE_CALIBRE)
		return NULL;
	/* (library_root_ingest: the volume's marker, recycle folder and work area
	 * are at its top, and must never be inside the folder another program
	 * empties, nor inside the folder whose files Axis moves out.) */
	if ((rel_path == NULL || rel_path[0] == '\0') && mode == AXIS_ROOT_MODE_IMPORT)
		return "The import folder must be a folder inside the disk, not the top of the disk: the disk's top holds "
			"Axis's own files (its marker, its recycle folder and its work area) and its other library folders, and Axis "
			"moves the books and the music put into an import folder out of it. Make a folder on the disk for it, and "
			"choose that.";
	if (rel_path == NULL || rel_path[0] == '\0')
		return "The ingest folder must be a folder inside the disk, not the top of the disk: the disk's top holds "
			"Axis's own files (its marker, its recycle folder and its work area), which the program that empties the "
			"ingest folder must never see. Make a folder on the disk for it, and choose that.";
	/* (Nor Axis's own folders, or a folder in them, at any depth: the
	 * hand-over's work file is written in the work area, and the recycle
	 * folder keeps files for a person to get back.) */
	{
		g_auto(GStrv) parts = g_strsplit(rel_path, "/", -1);
		guint i;

		for (i = 0; parts[i] != NULL; i++) {
			if (strcmp(parts[i], AXIS_VOLUME_WORK_DIR) == 0 || strcmp(parts[i], AXIS_VOLUME_RECYCLE_DIR) == 0)
				return "The ingest folder cannot be Axis's work area (.axis-work) or recycle folder (.axis-recycle), "
					"nor a folder inside them: Axis writes its unfinished copies in the one and keeps files for you to "
					"get back in the other, and the program that empties the ingest folder would take them. Make a "
					"folder of its own on the disk for it, and choose that.";
		}
	}
	return NULL;
}

static AxisRootInfo *
root_from_row(
	AxisDbResult *result,
	guint         row
){
	AxisRootInfo *root = g_new0(AxisRootInfo, 1);

	axis_db_result_get_int64(result, row, 0, &root->id);
	axis_db_result_get_int64(result, row, 1, &root->volume_id);
	root->rel_path = g_strdup(axis_db_result_get_text(result, row, 2));
	if (!axis_media_type_from_string(axis_db_result_get_text(result, row, 3), &root->media_type))
		root->media_type = AXIS_MEDIA_OTHER;
	root->name = g_strdup(axis_db_result_get_text(result, row, 4));
	axis_db_result_get_int64(result, row, 5, &root->created_us);
	if (!axis_root_mode_from_string(axis_db_result_get_text(result, row, 6), &root->mode))
		root->mode = AXIS_ROOT_MODE_KEEP;

	if (root->rel_path == NULL)
		root->rel_path = g_strdup("");
	if (root->name == NULL)
		root->name = g_strdup("");
	return root;
}

gboolean
axis_storage_list_roots(
	AxisStorage  *self,
	gint64        volume_id,
	GPtrArray   **roots,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, volume_id);
	const gchar *params[1];
	gboolean ok;
	guint i;

	g_return_val_if_fail(self != NULL, FALSE);
	g_return_val_if_fail(roots != NULL, FALSE);

	*roots = NULL;
	params[0] = id;
	if (volume_id > 0)
		ok = axis_db_pool_exec(self->pool, "SELECT " ROOT_COLUMNS " FROM library_root"
			" WHERE volume_id = $1::bigint ORDER BY rel_path, id", 1, params, &result, error);
	else
		ok = axis_db_pool_exec(self->pool, "SELECT " ROOT_COLUMNS " FROM library_root"
			" ORDER BY volume_id, rel_path, id", 0, NULL, &result, error);
	if (!ok)
		return FALSE;

	*roots = g_ptr_array_new_with_free_func((GDestroyNotify)axis_root_info_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++)
		g_ptr_array_add(*roots, root_from_row(result, i));

	return TRUE;
}

gboolean
axis_storage_get_root(
	AxisStorage   *self,
	gint64         id,
	AxisRootInfo **root,
	GError       **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id_text = g_strdup_printf("%" G_GINT64_FORMAT, id);
	const gchar *params[1];

	g_return_val_if_fail(self != NULL, FALSE);
	g_return_val_if_fail(root != NULL, FALSE);

	*root = NULL;
	params[0] = id_text;
	if (!axis_db_pool_exec(self->pool, "SELECT " ROOT_COLUMNS " FROM library_root WHERE id = $1::bigint",
	                       1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) != 1) {
		g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_FOUND,
			"there is no root %" G_GINT64_FORMAT, id);
		return FALSE;
	}

	*root = root_from_row(result, 0);
	return TRUE;
}

/* @input as a path relative to the volume at @volume_path. */
static gboolean
relative_path(
	const gchar  *input,
	const gchar  *volume_path,
	gchar       **relative,
	GError      **error
){
	const gchar *problem = NULL;
	const gchar *p = input != NULL ? input : "";
	g_autofree gchar *absolute = NULL;
	gsize length;

	while (*p != '\0' && g_ascii_isspace(*p))
		p++;

	if (*p != '/') {
		if (!axis_storage_path_normalize(input, FALSE, relative, &problem)) {
			g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID, problem);
			return FALSE;
		}
		return TRUE;
	}

	/* An absolute path is accepted when it is inside the volume. */
	if (!axis_storage_path_normalize(input, TRUE, &absolute, &problem)) {
		g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID, problem);
		return FALSE;
	}
	if (!axis_storage_path_contains(volume_path, absolute)) {
		g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED,
			"That path is not inside the chosen disk as Axis sees it: the disk is at %s here (inside a container, "
			"the container's path, not the path on the host). Type the folder's name relative to the disk "
			"instead, such as Books, or a full path that starts with %s.", volume_path, volume_path);
		return FALSE;
	}

	length = strlen(volume_path);
	*relative = g_strdup(absolute[length] == '/' ? absolute + length + 1 : "");
	return TRUE;
}

/* (Stage 3.)  A folder that holds a Calibre library's metadata.db at its
 * top is a Calibre library: as a folder Axis keeps it would be scanned and
 * Duplicates would offer Calibre's own files for deletion, as an import
 * folder its books would be moved out, as an ingest folder they would be
 * handed over.  It can only be a Calibre library, which Axis only reads. */
#define CALIBRE_DB_NAME "metadata.db"
#define CALIBRE_DB_REFUSAL \
	"The folder holds metadata.db at its top: it is a Calibre library, which Axis only reads. Add it as \"A " \
	"Calibre library that Axis only reads\" (a library folder for Books). As any other kind, Axis would scan, move " \
	"or hand over the files that Calibre keeps in it."
#define CALIBRE_STAYS_REFUSAL \
	"A Calibre library stays one: Axis only reads it and never scanned it, so it does not know which of its files " \
	"are Calibre's own. To use the folder as another kind, remove this library folder (nothing on the disk is " \
	"deleted) and add the folder again; a folder that holds metadata.db at its top can only be a Calibre library."

/* Whether the directory @fd holds an entry named metadata.db (a link
 * too, unfollowed). */
static gboolean
holds_calibre_db(
	gint       fd,
	gboolean  *holds,
	GError   **error
){
	struct stat st;

	*holds = FALSE;
	if (fstatat(fd, CALIBRE_DB_NAME, &st, AT_SYMLINK_NOFOLLOW) == 0) {
		*holds = TRUE;
		return TRUE;
	}
	if (errno == ENOENT)
		return TRUE;
	g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED, "Axis could not look for a Calibre library's "
		"metadata.db in the folder: %s.", g_strerror(errno));
	return FALSE;
}

/* Opens @relative through a read guard to prove it is a directory inside
 * the volume, then checks the guard again; *@calibre_db: whether it holds
 * metadata.db at its top (%NULL: not looked for). */
static gboolean
verify_directory(
	AxisStorage          *self,
	const AxisVolumeInfo *volume,
	const gchar          *relative,
	gboolean             *calibre_db,
	GError              **error
){
	g_autoptr(AxisVolumeGuard) guard = NULL;
	GError *local = NULL;
	gint fd;

	if (calibre_db != NULL)
		*calibre_db = FALSE;
	guard = axis_volume_guard_acquire(self, volume->id, AXIS_VOLUME_INTENT_READ, error);
	if (guard == NULL)
		return FALSE;

	fd = axis_volume_guard_open_dir(guard, relative, &local);
	if (fd < 0) {
		if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
			g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED,
				"There is no directory %s on disk '%s'.", relative, volume->name);
			g_error_free(local);
		} else if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_DIRECTORY)) {
			g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED,
				"%s on disk '%s' is not a directory.", relative, volume->name);
			g_error_free(local);
		} else {
			g_propagate_error(error, local);
		}
		return FALSE;
	}
	if (calibre_db != NULL && !holds_calibre_db(fd, calibre_db, error)) {
		close(fd);
		return FALSE;
	}
	close(fd);

	return axis_volume_guard_check(guard, error);
}

/* Whether the folder @relative of the disk @volume_id holds metadata.db at
 * its top. */
static gboolean
root_holds_calibre_db(
	AxisStorage  *self,
	gint64        volume_id,
	const gchar  *relative,
	gboolean     *holds,
	GError      **error
){
	g_autoptr(AxisVolumeGuard) guard = NULL;
	gint fd;

	*holds = FALSE;
	guard = axis_volume_guard_acquire(self, volume_id, AXIS_VOLUME_INTENT_READ, error);
	if (guard == NULL)
		return FALSE;
	fd = axis_volume_guard_open_dir(guard, relative, error);
	if (fd < 0)
		return FALSE;
	if (!holds_calibre_db(fd, holds, error)) {
		close(fd);
		return FALSE;
	}
	close(fd);
	return axis_volume_guard_check(guard, error);
}

gboolean
axis_storage_add_root(
	AxisStorage    *self,
	gint64          volume_id,
	const gchar    *path,
	AxisMediaType   media_type,
	const gchar    *name,
	gint64         *id,
	GError        **error
){
	return axis_storage_add_root_mode(self, volume_id, path, media_type, name, AXIS_ROOT_MODE_KEEP, id, error);
}

gboolean
axis_storage_add_root_mode(
	AxisStorage    *self,
	gint64          volume_id,
	const gchar    *path,
	AxisMediaType   media_type,
	const gchar    *name,
	AxisRootMode    mode,
	gint64         *id,
	GError        **error
){
	return axis_storage_add_root_adopting(self, volume_id, path, media_type, name, mode, id, NULL, NULL, error);
}

/* The books without a library folder take the new one when it is the only
 * one for Books; otherwise they are counted.  In @conn's transaction. */
static gboolean
adopt_books(
	AxisDbConn  *conn,
	gint64       root_id,
	const gchar *label,
	guint       *taken,
	guint       *waiting,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *root = g_strdup_printf("%" G_GINT64_FORMAT, root_id);
	g_autofree gchar *text = g_strdup_printf("Library folder set to %s: it is the only one for Books.", label);
	const gchar *params[2];
	gint64 others = 0;
	gint64 count = 0;

	params[0] = root;
	/* (An import folder and a Calibre library are no book's folder: they do
	 * not count, and are never taken; add-books-module, stage 3.) */
	if (!axis_db_conn_exec(conn, "SELECT count(*) FROM library_root WHERE media_type = 'books'"
	        " AND mode IN ('keep', 'handover')"
	        " AND id <> $1::bigint", 1, params, &result, error) ||
	    !axis_db_result_get_int64(result, 0, 0, &others))
		return FALSE;
	g_clear_pointer(&result, axis_db_result_free);
	if (others > 0) {
		if (!axis_db_conn_exec(conn, "SELECT count(*) FROM book WHERE root_id IS NULL", 0, NULL, &result, error) ||
		    !axis_db_result_get_int64(result, 0, 0, &count))
			return FALSE;
		if (waiting != NULL)
			*waiting = (guint)count;
		return TRUE;
	}
	params[1] = text;
	if (!axis_db_conn_exec(conn, "WITH took AS (UPDATE book SET root_id = $1::bigint, updated_at = now()"
	        " WHERE root_id IS NULL RETURNING id, title_id),"
	        " said AS (INSERT INTO book_event (book_id, title_id, title_label, kind, text)"
	        " SELECT k.id, k.title_id, left(t.title || coalesce(' by ' || (SELECT a.name FROM meta_book_credit c"
	        " JOIN meta_book_author a ON a.id = c.author_id WHERE c.title_id = t.id ORDER BY c.position LIMIT 1),"
	        " ''), 600), 'changed', $2 FROM took k JOIN meta_title t ON t.id = k.title_id RETURNING 1)"
	        " SELECT (SELECT count(*) FROM took)", 2, params, &result, error) ||
	    !axis_db_result_get_int64(result, 0, 0, &count))
		return FALSE;
	if (taken != NULL)
		*taken = (guint)count;
	return TRUE;
}

gboolean
axis_storage_add_root_adopting(
	AxisStorage    *self,
	gint64          volume_id,
	const gchar    *path,
	AxisMediaType   media_type,
	const gchar    *name,
	AxisRootMode    mode,
	gint64         *id,
	guint          *taken,
	guint          *waiting,
	GError        **error
){
	g_autoptr(AxisVolumeInfo) volume = NULL;
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *relative = NULL;
	g_autofree gchar *label = NULL;
	g_autofree gchar *default_name = NULL;
	g_autofree gchar *volume_text = g_strdup_printf("%" G_GINT64_FORMAT, volume_id);
	const gchar *problem = NULL;
	const gchar *params[5];
	AxisDbConn *conn;
	gint64 new_id = 0;
	guint i;

	g_return_val_if_fail(self != NULL, FALSE);

	if (id != NULL)
		*id = 0;
	if (taken != NULL)
		*taken = 0;
	if (waiting != NULL)
		*waiting = 0;
	if ((guint)media_type >= AXIS_MEDIA_TYPE_COUNT) {
		g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID,
			"The media type is not one Axis knows.");
		return FALSE;
	}

	volume = axis_storage_get_volume(self, volume_id);
	if (volume == NULL) {
		g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_FOUND,
			"That disk is no longer in Axis. Reload the page.");
		return FALSE;
	}

	if (!relative_path(path, volume->path, &relative, error))
		return FALSE;
	problem = axis_storage_root_mode_refusal(media_type, relative, mode);
	if (problem != NULL) {
		g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID, problem);
		return FALSE;
	}

	default_name = relative[0] != '\0' ? axis_storage_path_last_segment(relative) :
		g_strdup(volume->name);
	if (!axis_storage_label_normalize(name != NULL && name[0] != '\0' ? name : default_name, &label,
	                                  &problem)) {
		g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID, problem);
		return FALSE;
	}

	{
		gboolean calibre_db = FALSE;

		if (!verify_directory(self, volume, relative, &calibre_db, error))
			return FALSE;
		if (calibre_db && mode != AXIS_ROOT_MODE_CALIBRE) {
			g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID, CALIBRE_DB_REFUSAL);
			return FALSE;
		}
	}

	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;

	params[0] = volume_text;
	if (!axis_db_conn_begin(conn, error) ||
	    !axis_db_conn_exec(conn, "SELECT id FROM volume WHERE id = $1::bigint FOR UPDATE", 1, params,
	                       &result, error))
		goto fail;
	if (axis_db_result_get_n_rows(result) != 1) {
		g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_FOUND,
			"Disk '%s' was removed meanwhile.", volume->name);
		goto fail;
	}
	g_clear_pointer(&result, axis_db_result_free);

	if (!axis_db_conn_exec(conn, "SELECT rel_path, name FROM library_root WHERE volume_id = $1::bigint",
	                       1, params, &result, error))
		goto fail;
	if (axis_db_result_get_n_rows(result) >= AXIS_STORAGE_MAX_ROOTS_PER_VOLUME) {
		g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED,
			"This disk has as many library folders as Axis allows.");
		goto fail;
	}
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		const gchar *other = axis_db_result_get_text(result, i, 0);
		const gchar *other_name = axis_db_result_get_text(result, i, 1);

		if (other == NULL)
			continue;
		if (strcmp(other, relative) == 0) {
			g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED,
				"That directory is library folder '%s' already.", other_name);
			goto fail;
		}
		if (axis_storage_path_contains(other, relative)) {
			g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED,
				"That directory is inside library folder '%s'. Library folders cannot be inside one another.",
				other_name);
			goto fail;
		}
		if (axis_storage_path_contains(relative, other)) {
			g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED,
				"Library folder '%s' is inside that directory. Library folders cannot contain one another.",
				other_name);
			goto fail;
		}
	}
	g_clear_pointer(&result, axis_db_result_free);

	params[1] = relative;
	params[2] = axis_media_type_to_string(media_type);
	params[3] = label;
	params[4] = axis_root_mode_to_string(mode);
	if (!axis_db_conn_exec(conn, "INSERT INTO library_root (volume_id, rel_path, media_type, name, mode)"
	                       " VALUES ($1::bigint, $2, $3, $4, $5) RETURNING id", 5, params, &result, error) ||
	    !axis_db_result_get_int64(result, 0, 0, &new_id) ||
	    (media_type == AXIS_MEDIA_BOOKS && mode != AXIS_ROOT_MODE_IMPORT && mode != AXIS_ROOT_MODE_CALIBRE &&
	     !adopt_books(conn, new_id, label, taken, waiting, error)) ||
	    !axis_db_conn_commit(conn, error))
		goto fail;
	axis_db_pool_release(self->pool, conn);

	axis_storage_count_roots(self, volume_id, 1);
	g_message("root '%s' (%s%s) added on volume '%s' at %s%s%s", label,
		axis_media_type_to_string(media_type), mode == AXIS_ROOT_MODE_HANDOVER ? ", an ingest folder" :
		mode == AXIS_ROOT_MODE_IMPORT ? ", an import folder" : mode == AXIS_ROOT_MODE_CALIBRE ?
		", a Calibre library that Axis only reads" : "",
		volume->name, volume->path, relative[0] != '\0' ? "/" : "", relative);
	axis_storage_notify(self, NULL, FALSE);
	if (id != NULL)
		*id = new_id;
	return TRUE;

fail:
	if (error != NULL && *error == NULL)
		g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_FAILED,
			"The library folder could not be saved.");
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return FALSE;
}

/* Why an import folder of Books, or the Books folder that one files into,
 * cannot be changed or removed now (@what: "remove it"): files of it that
 * Axis is moving, or keeps in the work area of its disk, which its rows are
 * the one record of; files that Axis is moving into it, or a copy that it
 * keeps there under a temporary name, whose row names the folder; or files
 * of it, or of a book that a file of it replaced, that Axis is moving to the
 * recycle folder of its disk (what says where they are goes with the
 * folder); *@why %NULL when none is.  Inside the caller's transaction, the
 * folder's row locked (a move and a removal hold it shared while they record
 * themselves). */
static gboolean
import_claims_refusal(
	AxisDbConn   *conn,
	const gchar  *id_text,
	const gchar  *what,
	gchar       **why,
	GError      **error
){
	g_autoptr(AxisDbResult) claims = NULL;
	const gchar *params[1];
	gint64 n = 0;
	gint64 removing = 0;
	gint64 into = 0;

	*why = NULL;
	params[0] = id_text;
	if (!axis_db_conn_exec(conn, "SELECT (SELECT count(*) FROM book_import_item WHERE root_id = $1::bigint"
	                       " AND (state IN ('placing', 'held') OR claim_name IS NOT NULL)),"
	                       " (SELECT count(*) FROM book_import_removal m JOIN import_recycle c ON c.id = m.recycle_id"
	                       " WHERE m.root_id = $1::bigint AND c.state = 'moving')"
	                       " + (SELECT count(*) FROM book_import_replace p JOIN book_import_item i ON i.id = p.item_id"
	                       " JOIN import_recycle c ON c.id = p.recycle_id WHERE (i.root_id = $1::bigint"
	                       " OR p.root_id = $1::bigint) AND i.state = 'done' AND c.state = 'moving'),"
	                       " (SELECT count(*) FROM book_import_item WHERE dest_root_id = $1::bigint"
	                       " AND (state = 'placing' OR (state = 'held' AND dest_temp IS NOT NULL)))", 1, params, &claims,
	                       error))
		return FALSE;
	axis_db_result_get_int64(claims, 0, 0, &n);
	axis_db_result_get_int64(claims, 0, 1, &removing);
	axis_db_result_get_int64(claims, 0, 2, &into);
	/* (add-music-module, stage 4.)  What an import folder of Music is
	 * filing, or holds for a person's answer: its import moves the files
	 * out of this folder. */
	{
		g_autoptr(AxisDbResult) music = NULL;
		gint64 filing = 0;

		if (!axis_db_conn_exec(conn, "SELECT count(*) FROM music_drop d JOIN import i ON i.id = d.import_id"
		                       " WHERE d.root_id = $1::bigint AND i.state IN ('waiting', 'running', 'blocked')", 1,
		                       params, &music, error))
			return FALSE;
		axis_db_result_get_int64(music, 0, 0, &filing);
		if (filing > 0) {
			*why = g_strdup_printf("Axis is filing %" G_GINT64_FORMAT " album%s of this import folder, and %s import "
				"moves %s files out of it. The Import folder page under Music says what each waits for: let Axis "
				"finish, or select Leave it there, then %s.", filing, filing == 1 ? "" : "s", filing == 1 ? "its" :
				"their", filing == 1 ? "its" : "their", what);
			return TRUE;
		}
	}
	if (n == 0 && into > 0) {
		*why = g_strdup_printf("Axis is moving %" G_GINT64_FORMAT " file%s of an import folder into this folder, or "
			"keeps %s here under a temporary name, and the record of where %s would go with the folder. The Import "
			"folder page under Books says what Axis waits for, when it waits, and where such a copy is: let Axis finish, "
			"or move the copy where you want it, then %s.", into, into == 1 ? "" : "s", into == 1 ? "its copy" :
			"their copies", into == 1 ? "it is" : "they are", what);
		return TRUE;
	}
	if (n == 0 && removing > 0) {
		*why = g_strdup_printf("Axis is moving %" G_GINT64_FORMAT " file%s of this folder to the recycle "
			"folder of its disk, and this folder's record is the one that says where %s. Axis finishes that on its "
			"next run of the import folder job (or, after a stop, within minutes): wait for it, then %s.", removing,
			removing == 1 ? "" : "s", removing == 1 ? "it goes" : "they go", what);
		return TRUE;
	}
	if (n > 0)
		*why = g_strdup_printf("Axis is moving %" G_GINT64_FORMAT " file%s of this import folder, or keeps %s in the "
			"work area of its disk, and this folder's record is the one that says where %s. The Import folder page "
			"under Books lists %s: let Axis finish, or move %s where you want %s, then %s.", n, n == 1 ? "" : "s",
			n == 1 ? "it" : "them", n == 1 ? "it is" : "they are", n == 1 ? "it" : "them", n == 1 ? "it" : "them",
			n == 1 ? "it" : "them", what);
	return TRUE;
}

gboolean
axis_storage_set_root_mode(
	AxisStorage   *self,
	gint64         id,
	AxisRootMode   mode,
	GError       **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id_text = g_strdup_printf("%" G_GINT64_FORMAT, id);
	const gchar *params[2];
	const gchar *problem;
	AxisRootMode was = AXIS_ROOT_MODE_KEEP;
	AxisMediaType media_type = AXIS_MEDIA_OTHER;
	AxisDbConn *conn;
	gint64 present = 0;
	gint64 placing = 0;

	g_return_val_if_fail(self != NULL, FALSE);

	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = id_text;
	/* The folder's row held while it is looked at and changed.  An import
	 * of a book reads the kind again under that row's share lock before it
	 * writes anything in the folder, and records its first step before it
	 * lets go (axis-import-run.c, kind_held()): so the row is taken first,
	 * which waits for such an import, and what is in the folder is counted
	 * in a statement of its own after, which sees what that import
	 * recorded.  (A scan that runs now finds the folder of its kind when it
	 * reads it.) */
	if (!axis_db_conn_begin(conn, error) ||
	    !axis_db_conn_exec(conn, "SELECT rel_path, media_type, mode, volume_id FROM library_root WHERE id = $1::bigint"
	                       " FOR UPDATE", 1, params, &result, error))
		goto fail;
	if (axis_db_result_get_n_rows(result) != 1) {
		g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_FOUND,
			"there is no root %" G_GINT64_FORMAT, id);
		goto fail;
	}
	if (!axis_media_type_from_string(axis_db_result_get_text(result, 0, 1), &media_type))
		media_type = AXIS_MEDIA_OTHER;
	if (!axis_root_mode_from_string(axis_db_result_get_text(result, 0, 2), &was))
		was = AXIS_ROOT_MODE_KEEP;
	{
		g_autoptr(AxisDbResult) counts = NULL;

		if (!axis_db_conn_exec(conn, "SELECT (SELECT count(*) FROM library_file f"
		                       " WHERE f.root_id = $1::bigint AND f.state = 'present'),"
		                       " (SELECT count(*) FROM import i WHERE i.state IN ('waiting', 'running', 'blocked')"
		                       "  AND ((i.root_id = $1::bigint AND EXISTS (SELECT 1 FROM import_file f"
		                       "   WHERE f.import_id = i.id AND f.step IS NOT NULL AND f.library_file_id IS NULL))"
		                       "  OR EXISTS (SELECT 1 FROM import_handover h WHERE h.import_id = i.id"
		                       "   AND h.root_id = $1::bigint AND h.step <> 'recorded')))", 1, params, &counts, error))
			goto fail;
		axis_db_result_get_int64(counts, 0, 0, &present);
		axis_db_result_get_int64(counts, 0, 1, &placing);
	}
	if (was == mode) {
		axis_db_conn_rollback(conn, NULL);
		axis_db_pool_release(self->pool, conn);
		return TRUE;
	}
	/* (Stage 3.)  A Calibre library was never scanned, so the files Axis
	 * knows of it are none and say nothing: it becomes another kind only by
	 * being removed and added again.  A folder that holds metadata.db at its
	 * top becomes no other kind. */
	if (was == AXIS_ROOT_MODE_CALIBRE) {
		g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID, CALIBRE_STAYS_REFUSAL);
		goto fail;
	}
	problem = axis_storage_root_mode_refusal(media_type, axis_db_result_get_text(result, 0, 0), mode);
	if (problem != NULL) {
		g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID, problem);
		goto fail;
	}
	if (mode != AXIS_ROOT_MODE_CALIBRE) {
		g_autoptr(GError) local = NULL;
		gint64 volume_id = 0;
		gboolean calibre_db = FALSE;

		axis_db_result_get_int64(result, 0, 3, &volume_id);
		if (!root_holds_calibre_db(self, volume_id, axis_db_result_get_text(result, 0, 0), &calibre_db, &local)) {
			g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED, "Axis could not look in the folder on "
				"its disk, and a folder that holds a Calibre library's metadata.db can only be a Calibre library: %s",
				local->message);
			goto fail;
		}
		if (calibre_db) {
			g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID, CALIBRE_DB_REFUSAL);
			goto fail;
		}
	}
	/* A folder whose files Axis knows is a folder of the library: the
	 * program that empties an ingest folder would take every one of them, and
	 * an import folder would move them. */
	if (mode == AXIS_ROOT_MODE_IMPORT && present > 0) {
		g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID, "The folder holds %" G_GINT64_FORMAT
			" file%s that Axis keeps in its library, and Axis moves what is put into an import folder out of it. Move "
			"them to another library folder first, or choose another folder for the import folder.", present,
			present == 1 ? "" : "s");
		goto fail;
	}
	/* (Stage 3.)  A Calibre library is never scanned: the files Axis knows
	 * in a folder of its library would stay as they were. */
	if (mode == AXIS_ROOT_MODE_CALIBRE && present > 0) {
		g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID, "The folder holds %" G_GINT64_FORMAT
			" file%s that Axis knows as a Books folder of its library, and a Calibre library is only read, never scanned. "
			"To read it as a Calibre library, remove this library folder (nothing on the disk is deleted) and add the "
			"folder again as a Calibre library.", present, present == 1 ? "" : "s");
		goto fail;
	}
	if (mode == AXIS_ROOT_MODE_HANDOVER && present > 0) {
		g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID, "The folder holds %" G_GINT64_FORMAT
			" file%s that Axis keeps in its library, and the program that watches an ingest folder takes every file in "
			"it, those in its folders too. Move them to another library folder first, or choose another folder for "
			"the ingest folder.", present, present == 1 ? "" : "s");
		goto fail;
	}
	/* An import that has begun to place or hand over a file into the folder
	 * finishes as it began (axis-import-run.c): its kind changes once none
	 * does. */
	if (placing > 0) {
		g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID, "%" G_GINT64_FORMAT " import%s began to "
			"put a file into this folder and %s not finished. Let %s finish, or dismiss %s under Imports, and change "
			"the kind of folder then.", placing, placing == 1 ? "" : "s", placing == 1 ? "has" : "have",
			placing == 1 ? "it" : "them", placing == 1 ? "it" : "them");
		goto fail;
	}
	/* (Stage 3.)  An import folder is no book's folder and files into a
	 * folder Axis keeps: a folder that books have, or that an import folder
	 * files into, cannot become one; and a folder that an import folder files
	 * into stays one that Axis keeps. */
	{
		g_autoptr(AxisDbResult) uses = NULL;
		gint64 books = 0;
		gint64 filed_into = 0;
		gint64 albums = 0;
		gint64 music_into = 0;

		if (!axis_db_conn_exec(conn, "SELECT (SELECT count(*) FROM book WHERE root_id = $1::bigint),"
		                       " (SELECT count(*) FROM book_import_folder WHERE dest_root_id = $1::bigint),"
		                       " (SELECT count(*) FROM music_album WHERE root_id = $1::bigint),"
		                       " (SELECT count(*) FROM music_import_folder WHERE dest_root_id = $1::bigint)", 1, params,
		                       &uses, error))
			goto fail;
		axis_db_result_get_int64(uses, 0, 0, &books);
		axis_db_result_get_int64(uses, 0, 1, &filed_into);
		axis_db_result_get_int64(uses, 0, 2, &albums);
		axis_db_result_get_int64(uses, 0, 3, &music_into);
		/* (add-music-module, stage 4.)  Music's, as Books': an album's folder
		 * is no import folder, and the folder an import folder of Music files
		 * into stays one Axis keeps. */
		if (mode == AXIS_ROOT_MODE_IMPORT && albums > 0) {
			g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID, "%" G_GINT64_FORMAT " album%s %s this "
				"folder as %s Music folder, and an import folder is no album's folder: Axis files the music put into it "
				"elsewhere. Choose another Music folder for %s first, on %s page.", albums, albums == 1 ? "" : "s",
				albums == 1 ? "has" : "have", albums == 1 ? "its" : "their", albums == 1 ? "it" : "them",
				albums == 1 ? "its" : "each one's");
			goto fail;
		}
		if (mode != AXIS_ROOT_MODE_KEEP && music_into > 0) {
			g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID, "%" G_GINT64_FORMAT " import folder%s "
				"%s %s music into this folder, and an import folder files into a folder Axis keeps itself. Choose "
				"another folder for %s first, on the Import folder page under Music.", music_into, music_into == 1 ?
				"" : "s", music_into == 1 ? "files" : "file", music_into == 1 ? "its" : "their", music_into == 1 ?
				"it" : "them");
			goto fail;
		}
		if (mode == AXIS_ROOT_MODE_IMPORT && books > 0) {
			g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID, "%" G_GINT64_FORMAT " book%s %s this "
				"folder as %s library folder, and an import folder is no book's folder: Axis files the books put into it "
				"elsewhere. Choose another folder for %s first, on %s page.", books, books == 1 ? "" : "s",
				books == 1 ? "has" : "have", books == 1 ? "its" : "their", books == 1 ? "it" : "them",
				books == 1 ? "its" : "each one's");
			goto fail;
		}
		if (mode == AXIS_ROOT_MODE_CALIBRE && books > 0) {
			g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID, "%" G_GINT64_FORMAT " book%s %s this "
				"folder as %s library folder, and Axis never writes in a Calibre library: it is no book's folder. Choose "
				"another folder for %s first, on %s page.", books, books == 1 ? "" : "s",
				books == 1 ? "has" : "have", books == 1 ? "its" : "their", books == 1 ? "it" : "them",
				books == 1 ? "its" : "each one's");
			goto fail;
		}
		if (mode != AXIS_ROOT_MODE_KEEP && filed_into > 0) {
			g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID, "%" G_GINT64_FORMAT " import folder%s "
				"%s %s books into this folder, and an import folder files into a folder Axis keeps itself. Choose another "
				"folder for %s first, on the Import folder page under Books.", filed_into, filed_into == 1 ? "" : "s",
				filed_into == 1 ? "files" : "file", filed_into == 1 ? "its" : "their", filed_into == 1 ? "it" : "them");
			goto fail;
		}
	}
	/* (Stage 3.)  An import folder whose files Axis is moving, or keeps in
	 * the work area of its disk, stays one: its record of those files would
	 * go with its kind.  A move takes the row's share lock to begin
	 * (axis-books-import-folder.c, place()), so what is counted here is all
	 * there is. */
	if (was == AXIS_ROOT_MODE_IMPORT) {
		g_autofree gchar *why = NULL;

		if (!import_claims_refusal(conn, id_text, "change its kind", &why, error))
			goto fail;
		if (why != NULL) {
			g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_INVALID, why);
			goto fail;
		}
	}
	g_clear_pointer(&result, axis_db_result_free);
	params[1] = axis_root_mode_to_string(mode);
	if (!axis_db_conn_exec(conn, "UPDATE library_root SET mode = $2 WHERE id = $1::bigint", 2, params, NULL,
	                       error))
		goto fail;
	/* (Stage 3.)  The Calibre library an ingest folder named goes with its
	 * kind.  (A Calibre library never becomes another kind: see above.) */
	if (was == AXIS_ROOT_MODE_HANDOVER &&
	    !axis_db_conn_exec(conn, "DELETE FROM book_ingest_calibre WHERE ingest_root_id = $1::bigint", 1, params, NULL,
	                       error))
		goto fail;
	/* (Identification's units of a Books folder that Axis kept, and with
	 * them its links, go when the folder becomes another kind.) */
	if (was == AXIS_ROOT_MODE_KEEP && media_type == AXIS_MEDIA_BOOKS &&
	    (!axis_db_conn_exec(conn, "DELETE FROM library_identity WHERE root_id = $1::bigint", 1, params, NULL, error) ||
	     !axis_db_conn_exec(conn, "DELETE FROM library_identity_scope WHERE root_id = $1::bigint", 1, params, NULL,
	                        error) ||
	     !axis_db_conn_exec(conn, "DELETE FROM library_identity_root WHERE root_id = $1::bigint", 1, params, NULL,
	                        error)))
		goto fail;
	if (!axis_db_conn_commit(conn, error))
		goto fail;
	axis_db_pool_release(self->pool, conn);
	g_message("root %" G_GINT64_FORMAT " is %s now", id, mode == AXIS_ROOT_MODE_HANDOVER ?
		"an ingest folder" : mode == AXIS_ROOT_MODE_IMPORT ? "an import folder" : mode == AXIS_ROOT_MODE_CALIBRE ?
		"a Calibre library that Axis only reads" : "a folder Axis keeps");
	axis_storage_notify(self, NULL, FALSE);
	return TRUE;

fail:
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return FALSE;
}

gboolean
axis_storage_remove_root(
	AxisStorage  *self,
	gint64        id,
	GError      **error
){
	return axis_storage_remove_root_told(self, id, FALSE, error);
}

gboolean
axis_storage_remove_root_told(
	AxisStorage  *self,
	gint64        id,
	gboolean      renames_told,
	GError      **error
){
	g_autoptr(AxisRootInfo) root = NULL;
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(AxisVolumeInfo) volume = NULL;
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id_text = g_strdup_printf("%" G_GINT64_FORMAT, id);
	const gchar *params[1];
	GError *local = NULL;

	g_return_val_if_fail(self != NULL, FALSE);

	if (!axis_storage_get_root(self, id, &root, error))
		return FALSE;
	volume = axis_storage_get_volume(self, root->volume_id);
	if (volume == NULL) {
		g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_FOUND,
			"there is no volume %" G_GINT64_FORMAT, root->volume_id);
		return FALSE;
	}

	/* Nothing about a volume is forgotten while it is away. */
	guard = axis_volume_guard_acquire(self, root->volume_id, AXIS_VOLUME_INTENT_READ, &local);
	if (guard == NULL) {
		g_propagate_prefixed_error(error, local, "A library folder is only removed while its disk is "
			"online. ");
		return FALSE;
	}

	params[0] = id_text;
	/* Not while a book is being handed into it (an import that has begun to
	 * and not yet recorded it): that import finishes in the folder and
	 * records it as one of Axis's.  The row is taken first, which waits for
	 * an import that is recording its first step of a hand-over under the
	 * row's share lock (axis-import-run.c, kind_held()), and the hand-overs
	 * are counted after, in a statement that sees that step. */
	{
		g_autoptr(AxisDbResult) open = NULL;
		AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
		gboolean ok;

		if (conn == NULL)
			return FALSE;
		ok = axis_db_conn_begin(conn, error) &&
			axis_db_conn_exec(conn, "SELECT id FROM library_root WHERE id = $1::bigint FOR UPDATE", 1, params, NULL,
			                  error) &&
			axis_db_conn_exec(conn, "SELECT count(*), min(i.title_label) FROM import_handover h"
			                  " JOIN import i ON i.id = h.import_id WHERE h.root_id = $1::bigint AND h.step <> 'recorded'"
			                  " AND i.state IN ('waiting', 'running', 'blocked')", 1, params, &open, error);
		if (ok) {
			gint64 n = 0;

			axis_db_result_get_int64(open, 0, 0, &n);
			if (n > 0) {
				const gchar *label = axis_db_result_get_text(open, 0, 1);

				g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED, "Axis is handing %s to this "
					"ingest folder%s, and records the hand-over in it. Let %s finish, or dismiss %s under Imports, then "
					"remove the folder.", label != NULL ? label : "a book", n > 1 ? " (and other books besides)" : "",
					n > 1 ? "those imports" : "its import", n > 1 ? "them" : "it");
				ok = FALSE;
			}
		}
		/* Nor while Axis moves a file of the import folder, or keeps one in
		 * the work area of its disk: the folder's rows are its record of
		 * them, and would go with it. */
		if (ok) {
			g_autofree gchar *why = NULL;

			ok = import_claims_refusal(conn, id_text, "remove it", &why, error);
			if (ok && why != NULL) {
				g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED, why);
				ok = FALSE;
			}
		}
		/* Nor while an album in it is between its old names and its new ones,
		 * unless its folder is not there any more and the page said so. */
		if (ok) {
			g_autofree gchar *where = g_strdup_printf("a.root_id = %" G_GINT64_FORMAT, id);
			g_autofree gchar *why = NULL;

			ok = axis_library_renames_refusal(conn, where, renames_told, FALSE, &why, error);
			if (ok && why != NULL) {
				g_set_error_literal(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED, why);
				ok = FALSE;
			}
			ok = ok && axis_library_renames_give_up(conn, where, error);
		}
		ok = ok && axis_db_conn_exec(conn, "DELETE FROM library_root WHERE id = $1::bigint", 1, params, &result,
		                             error);
		if (ok && axis_db_result_get_affected_rows(result) != 1) {
			g_set_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_FOUND,
				"there is no root %" G_GINT64_FORMAT, id);
			ok = FALSE;
		}
		ok = ok && axis_db_conn_commit(conn, error);
		if (!ok)
			axis_db_conn_rollback(conn, NULL);
		axis_db_pool_release(self->pool, conn);
		if (!ok)
			return FALSE;
	}

	axis_storage_count_roots(self, root->volume_id, -1);
	g_message("root '%s' (id %" G_GINT64_FORMAT ") on volume '%s' removed; nothing on the disk was "
		"touched", root->name, id, volume->name);
	axis_storage_notify(self, NULL, FALSE);
	return TRUE;
}
