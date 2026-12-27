/*
 * axis-import-restore.c - a duplicate removed on the Duplicates page, put
 * back from the recycle folder of its disk to the place it had, and linked
 * again to what it was a file of (by-hand)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A removed duplicate's recycle row says where it was (original_path, from
 * the disk's top), where it is (recycle_path), its inode and size, and, from
 * this change on, the title it was a file of with the episodes it held, its
 * quality and its release name.  Putting it back is the removal undone, by
 * the same discipline:
 *
 *  1. The review (axis_import_restore_preview()): the row, the place it goes
 *     back to (its folder there, its name free), the file in the recycle
 *     folder as recorded, and what it is linked to; looked at through a read
 *     guard, nothing written.
 *  2. The record of intent: the row "restoring", only while it is "kept" and
 *     its time is more than AXIS_IMPORT_RESTORE_MARGIN_S away, in the
 *     transaction that holds the title (assign_lock) and judges the review
 *     again, committed before anything is moved.  The cleanup deletes only a
 *     row that is "kept" and due, so nothing deletes the file meanwhile.
 *  3. The rename (axis_volume_write_restore(), through a write guard): one
 *     rename on its own disk that never replaces a name.  When it fails the
 *     row is "kept" again, its time as it was.
 *  4. The record (axis_db_pool_record()): the file in the index at its place,
 *     linked to the title as a link made by hand by the person who put it
 *     back (the owner's link(), "linked"), the row "restored", and the
 *     title's history, in one transaction.  Lost (the daemon died, or lost
 *     the database): the row stays "restoring", and the cleanup finishes it
 *     by where the file is (axis_import_recover_restores()).
 *
 * Nothing here deletes a file, and nothing is put over a name that is taken.
 */

#include "import/axis-import-private.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "compat/axis-compat-notify.h"
#include "library/axis-library-name.h"
#include "storage/axis-storage-error.h"
#include "storage/axis-volume-write.h"

#define AXIS_IMPORT_RESTORE_CLAIM "axis.import.restore"

#define US(column) "(extract(epoch FROM " column ") * 1000000)::bigint"

void
axis_import_restore_free(AxisImportRestore *restore)
{
	if (restore == NULL)
		return;
	g_free(restore->label);
	g_free(restore->volume_name);
	g_free(restore->recycle_path);
	g_free(restore->original_path);
	g_free(restore->link_label);
	g_free(restore->link_standing);
	g_free(restore->unlinked_why);
	g_free(restore->refused);
	g_free(restore->digest);
	g_free(restore);
}

/* ── The row ────────────────────────────────────────────────────── */

typedef struct
{
	gint64    id;
	gint64    volume_id;
	gchar    *original;	/* stored, from the disk's top */
	gchar    *recycle;	/* stored, from the disk's top; nullable */
	gint64    inode;
	gint64    size;
	gchar    *state;
	gchar    *label;
	gint64    remove_after_us;
	gboolean  in_time;	/* more than the margin before it is deleted */
	gchar    *module;	/* nullable: no title recorded */
	gint64    owner_id;
	GArray   *items;	/* gint64 */
	gchar    *quality;
	gchar    *release;
	gchar    *volume_name;
	gchar    *restored_by;
	/* The standing its link had (0091_restore_standing.sql): @standing is
	 * whether it was stored; without it, it goes back as an ordinary link. */
	gboolean  standing;
	gboolean  kept;
	gchar    *kept_how;
	gchar    *hand_how;
	gchar    *hand_by;
	gchar    *hand_at;
	/* Its library folder, found by the place: the longest one of its disk
	 * that holds it (never a downloads folder). */
	gint64    root_id;
	gchar    *root_path;
	gchar    *root_media;	/* what it holds: movies, tv, music... */
	gchar    *root_mode;	/* keep, or import (an import folder) */
	gchar    *rel;	/* stored, in the library folder */
} Recycled;

static void
recycled_free(Recycled *r)
{
	if (r == NULL)
		return;
	g_free(r->original);
	g_free(r->recycle);
	g_free(r->state);
	g_free(r->label);
	g_free(r->module);
	g_free(r->root_media);
	g_free(r->root_mode);
	g_clear_pointer(&r->items, g_array_unref);
	g_free(r->quality);
	g_free(r->release);
	g_free(r->volume_name);
	g_free(r->restored_by);
	g_free(r->kept_how);
	g_free(r->hand_how);
	g_free(r->hand_by);
	g_free(r->hand_at);
	g_free(r->root_path);
	g_free(r->rel);
	g_free(r);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Recycled, recycled_free)

static gchar *
text_at(
	AxisDbResult *rows,
	guint         row,
	guint         column
){
	return g_strdup(axis_db_result_get_text(rows, row, column));
}

/* The row of a duplicate removed by hand (it has a label and no import), on
 * @conn (or the pool), FOR UPDATE when @lock.  *@out %NULL when there is
 * none. */
static gboolean
read_row(
	AxisImport   *self,
	AxisDbConn   *conn,
	gint64        row,
	gboolean      lock,
	Recycled    **out,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(AxisDbResult) roots = NULL;
	g_autoptr(Recycled) r = NULL;
	g_autofree gchar *id = axis_import_int_text(row);
	g_autofree gchar *volume = NULL;
	g_autofree gchar *margin = axis_import_int_text(AXIS_IMPORT_RESTORE_MARGIN_S);
	g_autofree gchar *sql = g_strdup_printf("SELECT c.id, c.volume_id, c.original_path, c.recycle_path, c.inode,"
		" c.size, c.state, c.label, coalesce(" US("c.remove_after") ", 0),"
		" coalesce(c.remove_after > clock_timestamp() + $2::bigint * interval '1 second', false), c.owner_module, c.owner_id,"
		" array_to_string(c.owner_items, ','), c.link_quality, c.link_release, v.name, c.restored_by,"
		" c.link_kept, c.link_kept_how, c.link_hand_how, c.link_hand_by, c.link_hand_at::text"
		" FROM import_recycle c LEFT JOIN volume v ON v.id = c.volume_id"
		" WHERE c.id = $1::bigint AND c.label IS NOT NULL AND c.import_id IS NULL%s",
		lock ? " FOR UPDATE OF c" : "");
	const gchar *params[2];
	const gchar *items;

	*out = NULL;
	params[0] = id;
	params[1] = margin;
	if (!(conn != NULL ? axis_db_conn_exec(conn, sql, 2, params, &rows, error) :
	      axis_db_pool_exec(self->pool, sql, 2, params, &rows, error)))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) == 0)
		return TRUE;
	r = g_new0(Recycled, 1);
	axis_db_result_get_int64(rows, 0, 0, &r->id);
	axis_db_result_get_int64(rows, 0, 1, &r->volume_id);
	r->original = text_at(rows, 0, 2);
	r->recycle = text_at(rows, 0, 3);
	axis_db_result_get_int64(rows, 0, 4, &r->inode);
	axis_db_result_get_int64(rows, 0, 5, &r->size);
	r->state = text_at(rows, 0, 6);
	r->label = text_at(rows, 0, 7);
	axis_db_result_get_int64(rows, 0, 8, &r->remove_after_us);
	axis_db_result_get_boolean(rows, 0, 9, &r->in_time);
	r->module = text_at(rows, 0, 10);
	if (!axis_db_result_is_null(rows, 0, 11))
		axis_db_result_get_int64(rows, 0, 11, &r->owner_id);
	items = axis_db_result_get_text(rows, 0, 12);
	r->items = axis_import_file_ids(items != NULL ? items : "");
	r->quality = text_at(rows, 0, 13);
	r->release = text_at(rows, 0, 14);
	r->volume_name = text_at(rows, 0, 15);
	r->restored_by = text_at(rows, 0, 16);
	r->standing = !axis_db_result_is_null(rows, 0, 17);
	if (r->standing)
		axis_db_result_get_boolean(rows, 0, 17, &r->kept);
	r->kept_how = text_at(rows, 0, 18);
	r->hand_how = text_at(rows, 0, 19);
	r->hand_by = text_at(rows, 0, 20);
	r->hand_at = text_at(rows, 0, 21);
	/* Its library folder, by its place. */
	volume = axis_import_int_text(r->volume_id);
	params[0] = volume;
	params[1] = r->original;
	if (!(conn != NULL ? axis_db_conn_exec(conn, "SELECT id, rel_path, media_type, mode FROM library_root WHERE volume_id = $1::bigint"
	        " AND media_type <> 'downloads' AND (rel_path = '' OR left($2, char_length(rel_path) + 1) = rel_path || '/')"
	        " ORDER BY char_length(rel_path) DESC, id LIMIT 1", 2, params, &roots, error) :
	      axis_db_pool_exec(self->pool, "SELECT id, rel_path, media_type, mode FROM library_root WHERE volume_id = $1::bigint"
	        " AND media_type <> 'downloads' AND (rel_path = '' OR left($2, char_length(rel_path) + 1) = rel_path || '/')"
	        " ORDER BY char_length(rel_path) DESC, id LIMIT 1", 2, params, &roots, error)))
		return FALSE;
	if (axis_db_result_get_n_rows(roots) > 0) {
		axis_db_result_get_int64(roots, 0, 0, &r->root_id);
		r->root_path = text_at(roots, 0, 1);
		r->root_media = text_at(roots, 0, 2);
		r->root_mode = text_at(roots, 0, 3);
		r->rel = g_strdup(r->original + (r->root_path[0] != '\0' ? strlen(r->root_path) + 1 : 0));
	}
	*out = g_steal_pointer(&r);
	return TRUE;
}

/* ── What it is linked to ───────────────────────────────────────── */

typedef struct
{
	const AxisImportOwner *owner;
	AxisImportTarget      *target;
	AxisImportUnit        *unit;	/* a series' episodes; %NULL for a movie */
	gchar                 *label;	/* "Hearth (1995)", "Harbour Lights (2024) S01E03-E04" */
	gchar                 *why;	/* (nullable) why it goes back unlinked */
} Link;

static void
link_clear(Link *l)
{
	g_clear_pointer(&l->target, axis_import_target_free);
	g_clear_pointer(&l->unit, axis_import_unit_free);
	g_clear_pointer(&l->label, g_free);
	g_clear_pointer(&l->why, g_free);
	l->owner = NULL;
}

/* What @r is linked to when it goes back, read on @conn: the title and, for
 * a series, the unit of the episodes it held.  @l->why when it goes back
 * unlinked. */
static gboolean
link_of(
	AxisImport      *self,
	AxisDbConn      *conn,
	const Recycled  *r,
	Link            *l,
	GError         **error
){
	g_autofree gchar *problem = NULL;
	g_autofree gchar *reason = NULL;

	memset(l, 0, sizeof(*l));
	/* (Music links no file it puts back: Music on disk recognizes it, as it
	 * recognizes any file of a Music folder.  One that an import folder's
	 * clean-up took, a cover or a log, goes back there.) */
	if ((r->module == NULL || r->owner_id <= 0) && g_strcmp0(r->root_media, "music") == 0 &&
	    g_strcmp0(r->root_mode, "import") == 0) {
		l->why = g_strdup("It goes back into the import folder it came from, as a file of no album. Axis looks at it "
			"there as it looks at anything put into the import folder, and files only songs.");
		return TRUE;
	}
	if ((r->module == NULL || r->owner_id <= 0) && g_strcmp0(r->root_media, "music") == 0) {
		l->why = g_strdup("It goes back as a file of no album, and Axis then recognizes its folder again, as it "
			"recognizes any folder of a Music folder, and links the songs it finds to their album.");
		return TRUE;
	}
	if (r->module == NULL || r->owner_id <= 0) {
		l->why = g_strdup("Axis did not record what it was a file of when it was removed (a version of Axis before "
			"this one removed it), so it goes back unlinked. Link it on the title's links page afterwards.");
		return TRUE;
	}
	l->owner = axis_import_find_owner(self, r->module);
	if (l->owner == NULL) {
		l->why = g_strdup("The module it was a file of is switched off, so it goes back unlinked.");
		return TRUE;
	}
	if (!l->owner->info->resolve(l->owner->data, conn, 0, r->owner_id, &l->target, &problem, error))
		return FALSE;
	if (l->target == NULL) {
		l->why = g_strdup_printf("What it was a file of is not managed any more (%s), so it goes back unlinked.",
			problem != NULL ? problem : "the title was removed");
		return TRUE;
	}
	if (l->owner->info->match != NULL) {
		/* A series: the episodes it held, as they are now. */
		if (r->items->len == 0 || l->owner->info->assigned == NULL ||
		    !l->owner->info->assigned(l->owner->data, l->target, r->items, &l->unit, &reason) || l->unit == NULL) {
			g_clear_pointer(&l->unit, axis_import_unit_free);
			l->why = g_strdup_printf("The episodes it held are not the series' any more (%s), so it goes back "
				"unlinked.", reason != NULL ? reason : "they are gone from its data");
			g_clear_pointer(&l->target, axis_import_target_free);
			return TRUE;
		}
		l->label = g_strdup_printf("%s %s", l->target->label, l->unit->label);
	} else {
		l->label = g_strdup(l->target->label);
	}
	return TRUE;
}

/* How the file is linked when it goes back, in words (the review, the result
 * and the title's history say the same): the standing its link had when it was
 * removed, or, when that was not recorded, an ordinary link. */
static gchar *
standing_words(const Recycled *r)
{
	if (!r->standing)
		return g_strdup("as an ordinary link, not kept by hand (Axis did not record how it was linked when it was "
			"removed)");
	if (g_strcmp0(r->hand_how, "brought") == 0)
		return g_strdup("as it was when it was removed: brought over from another app, so not upgraded "
			"automatically");
	if (r->hand_how != NULL)
		return g_strdup_printf("as it was when it was removed: a link made by hand%s%s, kept by hand",
			r->hand_by != NULL ? " by " : "", r->hand_by != NULL ? r->hand_by : "");
	return g_strdup("as it was when it was removed: an ordinary link, not kept by hand");
}

/* ── The look on disk ───────────────────────────────────────────── */

/* Whether @r can be put back, looked at through @guard (a read guard will
 * do): its folder, its name free, the file in the recycle folder as
 * recorded.  *@why when not. */
static void
look(
	AxisVolumeGuard  *guard,
	const Recycled   *r,
	gchar           **why
){
	g_auto(GStrv) original = axis_import_stored_parts(r->original);
	g_auto(GStrv) recycle = r->recycle != NULL ? axis_import_stored_parts(r->recycle) : NULL;
	g_autofree gchar *shown = axis_library_name_display(r->original);
	g_autoptr(GError) local = NULL;
	struct stat st;
	guint n = 0;
	guint m = 0;
	gint dir;

	*why = NULL;
	if (original == NULL || (n = g_strv_length(original)) == 0 || recycle == NULL ||
	    (m = g_strv_length(recycle)) < 2 || strcmp(recycle[0], AXIS_VOLUME_RECYCLE_DIR) != 0) {
		*why = g_strdup("Its recorded places are not valid.");
		return;
	}
	/* In the recycle folder, as recorded. */
	dir = axis_import_open_below(axis_volume_guard_get_fd(guard), recycle, m - 1, axis_volume_guard_get_dev(guard),
		&local);
	if (dir < 0 || fstatat(dir, recycle[m - 1], &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode) ||
	    (gint64)st.st_ino != r->inode || (gint64)st.st_size != r->size) {
		if (dir >= 0)
			close(dir);
		*why = g_strdup("It is not in the recycle folder as Axis recorded it (it is gone, or another file has its "
			"place there). Nothing was moved.");
		return;
	}
	close(dir);
	g_clear_error(&local);
	/* Its folder, there as it was, and its name free. */
	dir = axis_import_open_below(axis_volume_guard_get_fd(guard), original, n - 1, axis_volume_guard_get_dev(guard),
		&local);
	if (dir < 0) {
		g_autofree gchar *folder = g_path_get_dirname(shown);

		*why = g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND) ?
			g_strdup_printf("The folder it was in (%s) is not there any more: Axis does not make it again. Make the "
				"folder, or move the file back by hand. Nothing was moved.", folder) :
			g_strdup_printf("The folder it was in (%s) cannot be looked at now (%s). Nothing was moved.", folder,
				local != NULL ? local->message : "unknown");
		return;
	}
	if (fstatat(dir, original[n - 1], &st, AT_SYMLINK_NOFOLLOW) == 0)
		*why = g_strdup_printf("A file is at its place again (%s): Axis does not replace it. Move that file away "
			"first, or move this one back by hand under another name. Nothing was moved.", shown);
	else if (errno != ENOENT)
		*why = g_strdup_printf("Its place (%s) cannot be looked at now (%s). Nothing was moved.", shown,
			g_strerror(errno));
	close(dir);
}

/* ── The review ─────────────────────────────────────────────────── */

/* An import of the title is open: a run may place a file there. */
static gboolean
import_open(
	AxisDbConn      *conn,
	const Recycled  *r,
	gchar          **why,
	GError         **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *owner = axis_import_int_text(r->owner_id);
	const gchar *params[2];

	*why = NULL;
	if (r->module == NULL || r->owner_id <= 0)
		return TRUE;
	params[0] = r->module;
	params[1] = owner;
	if (!axis_db_conn_exec(conn, "SELECT id FROM import WHERE module = $1 AND owner_id = $2::bigint"
	        " AND state IN ('waiting', 'running', 'blocked') ORDER BY id LIMIT 1", 2, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) > 0) {
		gint64 id = 0;

		axis_db_result_get_int64(rows, 0, 0, &id);
		*why = g_strdup_printf("An import of %s is open (import %" G_GINT64_FORMAT "): it may place a file where this "
			"one goes back. Deal with it first. Nothing was moved.", r->label, id);
	}
	return TRUE;
}

/* The review of @r, on @conn, with @l what it is linked to. */
static AxisImportRestore *
review(
	AxisImport      *self,
	AxisDbConn      *conn,
	const Recycled  *r,
	const Link      *l,
	GError         **error
){
	g_autoptr(AxisImportRestore) out = g_new0(AxisImportRestore, 1);
	g_autoptr(GString) digest = g_string_new("restore");

	out->row = r->id;
	out->label = g_strdup(r->label);
	out->volume_name = g_strdup(r->volume_name);
	out->recycle_path = g_strdup(r->recycle);
	out->original_path = g_strdup(r->original);
	out->size = r->size;
	out->remove_after_us = r->remove_after_us;
	out->link_label = g_strdup(l->label);
	out->link_standing = l->label != NULL ? standing_words(r) : NULL;
	out->unlinked_why = g_strdup(l->why);
	if (g_strcmp0(r->state, "restored") == 0)
		out->refused = g_strdup_printf("It was put back already%s%s.", r->restored_by != NULL ? ", by " : "",
			r->restored_by != NULL ? r->restored_by : "");
	else if (g_strcmp0(r->state, "restoring") == 0)
		out->refused = g_strdup("It is being put back now, or its record was cut short: the clean-up job finishes it "
			"within the hour.");
	else if (g_strcmp0(r->state, "removed") == 0)
		out->refused = g_strdup("It was deleted from the recycle folder when its time there was up.");
	else if (g_strcmp0(r->state, "kept") != 0)
		out->refused = g_strdup("It is not in the recycle folder as Axis recorded it, so it cannot be put back.");
	else if (!r->in_time)
		out->refused = g_strdup("Its time in the recycle folder is up, or nearly: the clean-up job deletes it now. "
			"Nothing was moved.");
	else if (r->root_id <= 0)
		out->refused = g_strdup("The library folder it was in is not one of Axis's any more. Nothing was moved.");
	if (out->refused == NULL && !import_open(conn, r, &out->refused, error))
		return NULL;
	if (out->refused == NULL) {
		g_autoptr(GError) local = NULL;
		AxisVolumeGuard *guard = axis_volume_guard_acquire(axis_import_get_storage(self), r->volume_id,
			AXIS_VOLUME_INTENT_READ, &local);

		if (guard == NULL) {
			out->refused = g_strdup_printf("Its disk cannot be looked at now (%s). Nothing was moved.",
				local != NULL ? local->message : "unknown");
		} else {
			look(guard, r, &out->refused);
			axis_volume_guard_release(guard);
		}
	}
	/* The index lists nothing at its place: a row left there (a file that
	 * went missing, within the scan's retention) would be revived by the
	 * record, with whatever is tied to it. */
	if (out->refused == NULL) {
		g_autoptr(AxisDbResult) listed = NULL;
		g_autofree gchar *root = axis_import_int_text(r->root_id);
		g_autofree gchar *shown = axis_library_name_display(r->original);
		const gchar *params[2];

		params[0] = root;
		params[1] = r->rel;
		if (!axis_db_conn_exec(conn, "SELECT 1 FROM library_file WHERE root_id = $1::bigint"
		        " AND path_hash = library_path_hash($2) AND rel_path = $2", 2, params, &listed, error))
			return NULL;
		if (axis_db_result_get_n_rows(listed) > 0)
			out->refused = g_strdup_printf("The library still lists a file at its place (%s), one that was there at the "
				"last scan: scan the library, then look again. Nothing was moved.", shown);
	}
	g_string_append_printf(digest, "|%" G_GINT64_FORMAT "|%s|%s|%s|%" G_GINT64_FORMAT "|%" G_GINT64_FORMAT "|%s|%s|%s|%s",
		r->id, r->state, r->original, r->recycle != NULL ? r->recycle : "", r->inode, r->size,
		l->label != NULL ? l->label : "", out->link_standing != NULL ? out->link_standing : "", l->why != NULL ? l->why : "", out->refused != NULL ? out->refused : "");
	out->digest = g_compute_checksum_for_string(G_CHECKSUM_MD5, digest->str, -1);
	return g_steal_pointer(&out);
}

gboolean
axis_import_restore_preview(
	AxisImport          *self,
	gint64               row,
	AxisImportRestore  **restore,
	GError             **error
){
	g_autoptr(Recycled) r = NULL;
	AxisDbConn *conn;
	Link l;
	gboolean ok;

	g_return_val_if_fail(self != NULL && restore != NULL, FALSE);

	*restore = NULL;
	memset(&l, 0, sizeof(l));
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = read_row(self, conn, row, FALSE, &r, error);
	if (ok && r == NULL) {
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_NOT_FOUND, "There is no such removed "
			"duplicate.");
		ok = FALSE;
	}
	ok = ok && link_of(self, conn, r, &l, error) && (*restore = review(self, conn, r, &l, error)) != NULL;
	link_clear(&l);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* ── The record ─────────────────────────────────────────────────── */

typedef struct
{
	AxisImport      *self;
	const Recycled  *r;
	const gchar     *user;	/* who put it back; the recovery: the row's */
	gint             dir;	/* the folder it is in now */
	const gchar     *name;	/* its name there */
	gint64           file_id;	/* set by each attempt */
	gchar           *linked;	/* set by each attempt: what it was linked to, or %NULL */
	gchar           *why;	/* set by each attempt: why it was not linked */
} Record;

/* The history of the title, said once. */
static gchar *
event_text(
	const Recycled  *r,
	const gchar     *user,
	const gchar     *linked,
	const gchar     *standing
){
	g_autofree gchar *from = axis_library_name_display(r->recycle != NULL ? r->recycle : "");
	g_autofree gchar *to = axis_library_name_display(r->original);

	return g_strdup_printf("%s put a removed duplicate back from the recycle folder: %s is at %s again%s%s%s%s.",
		user != NULL ? user : "A person", from, to, linked != NULL ? ", linked to " : "",
		linked != NULL ? linked : "", linked != NULL ? ", " : ", unlinked", linked != NULL ? standing : "");
}

static gboolean
record_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Record *rec = data;
	const Recycled *r = rec->r;
	g_autoptr(AxisDbResult) state = NULL;
	g_autofree gchar *id = axis_import_int_text(r->id);
	g_autofree gchar *text = NULL;
	g_autofree gchar *note = NULL;
	g_autofree gchar *standing = NULL;
	const gchar *params[3];
	Link l;
	gboolean ok;

	rec->file_id = 0;
	g_clear_pointer(&rec->linked, g_free);
	g_clear_pointer(&rec->why, g_free);
	params[0] = id;
	/* Its row first: a recovery and the put back itself do not both make
	 * it. */
	if (!axis_db_conn_exec(conn, "SELECT state FROM import_recycle WHERE id = $1::bigint FOR UPDATE", 1, params,
	        &state, error))
		return FALSE;
	if (axis_db_result_get_n_rows(state) == 0 || g_strcmp0(axis_db_result_get_text(state, 0, 0), "restoring") != 0) {
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_CHANGED, "The removed duplicate's row is not "
			"being put back any more.");
		return FALSE;
	}
	memset(&l, 0, sizeof(l));
	/* The title, locked before its files change, as an assignment locks it;
	 * then what it is linked to, read again under that lock. */
	if (r->module != NULL && r->owner_id > 0) {
		const AxisImportOwner *owner = axis_import_find_owner(rec->self, r->module);

		if (owner != NULL && owner->info->assign_lock != NULL &&
		    !owner->info->assign_lock(owner->data, conn, r->owner_id, error))
			return FALSE;
	}
	if (!link_of(rec->self, conn, r, &l, error))
		return FALSE;
	ok = axis_import_index_file(conn, r->root_id, r->volume_id, rec->dir, rec->name, r->rel, &rec->file_id, error);
	if (ok && l.target != NULL && l.owner->info->link != NULL) {
		AxisImportLinked linked;

		memset(&linked, 0, sizeof(linked));
		linked.library_file_id = rec->file_id;
		linked.quality = AXIS_QUALITY_UNKNOWN;
		if (r->quality != NULL && !axis_quality_from_name(r->quality, &linked.quality))
			linked.quality = AXIS_QUALITY_UNKNOWN;
		linked.release_name = r->release;
		linked.user = rec->user;
		linked.unit = l.unit;
		/* Its standing as it was when it was removed, with the hand facts
		 * it had (who and when, not the person's who puts it back): an
		 * ordinary link has none, so it is not kept by hand.  A row with no
		 * standing recorded goes back as an ordinary link. */
		if (r->standing) {
			linked.hand_how = r->hand_how;
			linked.hand_by = r->hand_by;
			linked.hand_at = r->hand_at;
			linked.kept_how = r->kept_how;
		}
		ok = l.owner->info->link(l.owner->data, conn, l.target, &linked, error);
		if (ok)
			rec->linked = g_strdup(l.label);
	}
	if (ok && l.target == NULL)
		rec->why = g_strdup(l.why);
	standing = standing_words(r);
	text = event_text(r, rec->user, rec->linked, standing);
	note = rec->linked != NULL ? g_strdup_printf("Put back by %s; linked again to %s.", rec->user != NULL ?
		rec->user : "a person", rec->linked) : g_strdup_printf("Put back by %s, unlinked: %s", rec->user != NULL ?
		rec->user : "a person", rec->why != NULL ? rec->why : "");
	{
		g_autofree gchar *cut = axis_import_text_cut(note, 1000);

		params[1] = cut;
		ok = ok && axis_db_conn_exec(conn, "UPDATE import_recycle SET state = 'restored', restored_at = now(),"
			" note = $2 WHERE id = $1::bigint AND state = 'restoring'", 2, params, NULL, error);
	}
	if (ok && l.target != NULL && l.owner->info->note != NULL)
		ok = l.owner->info->note(l.owner->data, conn, l.target, "hand_link", text, rec->user, error);
	link_clear(&l);
	return ok;
}

/* Whether the record is there: the row "restored" (its last statement but
 * the history's). */
static gboolean
record_there(
	AxisDbConn  *conn,
	gpointer     data,
	gboolean    *there,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	Record *rec = data;
	g_autofree gchar *id = axis_import_int_text(rec->r->id);
	const gchar *params[1];

	*there = FALSE;
	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM import_recycle WHERE id = $1::bigint AND state = 'restored'", 1, params,
	        &rows, error))
		return FALSE;
	*there = axis_db_result_get_n_rows(rows) > 0;
	return TRUE;
}

/* The media servers are told that the title's folder changed (best effort):
 * the library folder's path on its disk and the first folder of the file's
 * place in it.  A file at the library folder's top is left to their scans. */
static void
tell_servers(
	AxisImport      *self,
	const Recycled  *r
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GError) local = NULL;
	g_auto(GStrv) parts = axis_import_stored_parts(r->rel);
	g_autofree gchar *root = axis_import_int_text(r->root_id);
	g_autofree gchar *folder = NULL;
	const gchar *params[1];

	if (parts == NULL || g_strv_length(parts) < 2)
		return;
	params[0] = root;
	if (!axis_db_pool_exec(self->pool, "SELECT CASE WHEN r.rel_path = '' THEN v.path ELSE v.path || '/' || r.rel_path"
	        " END FROM library_root r JOIN volume v ON v.id = r.volume_id WHERE r.id = $1::bigint", 1, params, &rows,
	        &local) || axis_db_result_get_n_rows(rows) == 0) {
		g_debug("restore: the media servers were not told (%s)", local != NULL ? local->message : "no folder");
		return;
	}
	folder = g_strconcat(axis_db_result_get_text(rows, 0, 0), "/", parts[0], NULL);
	if (!axis_compat_notify_record(self->pool, self->settings, folder, AXIS_COMPAT_CHANGE_MODIFIED, &local))
		g_warning("restore: the media servers could not be told which folder changed (they find it when they scan): "
			"%s", local != NULL ? local->message : "unknown");
}

/* The folder @r goes back to, opened beneath @guard; -1 with @error. */
static gint
open_place(
	AxisVolumeGuard  *guard,
	const Recycled   *r,
	gchar           **name,
	GError          **error
){
	g_auto(GStrv) parts = axis_import_stored_parts(r->original);
	guint n;

	*name = NULL;
	if (parts == NULL || (n = g_strv_length(parts)) == 0) {
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_INVALID, "A recorded place is not valid.");
		return -1;
	}
	*name = g_strdup(parts[n - 1]);
	return axis_import_open_below(axis_volume_guard_get_fd(guard), parts, n - 1, axis_volume_guard_get_dev(guard),
		error);
}

/* The claim on one row's put back, held from before its intent is committed
 * to after its record, on a connection of its own (a session lock: it goes
 * with the session when the daemon dies).  The recovery passes a row it
 * cannot claim, so it never takes over a put back that is only slow.
 * *@claim is %NULL when another has it. */
static gboolean
claim_take(
	AxisImport   *self,
	gint64        row,
	AxisDbConn  **claim,
	GError      **error
){
	g_autoptr(AxisDbResult) got = NULL;
	g_autofree gchar *id = axis_import_int_text(row);
	const gchar *params[1];
	AxisDbConn *conn;

	*claim = NULL;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT pg_try_advisory_lock(hashtext('" AXIS_IMPORT_RESTORE_CLAIM "'),"
	        " ($1::bigint % 2147483647)::integer)", 1, params, &got, error)) {
		axis_db_pool_release(self->pool, conn);
		return FALSE;
	}
	if (axis_db_result_get_n_rows(got) == 0 || g_strcmp0(axis_db_result_get_text(got, 0, 0), "t") != 0) {
		axis_db_pool_release(self->pool, conn);
		return TRUE;
	}
	axis_db_conn_note_session_lock(conn);
	*claim = conn;
	return TRUE;
}

static void
claim_release(
	AxisImport  *self,
	AxisDbConn  *claim,
	gint64       row
){
	g_autoptr(GError) local = NULL;
	g_autofree gchar *id = axis_import_int_text(row);
	const gchar *params[1];

	params[0] = id;
	if (!axis_db_conn_unlock(claim, "SELECT pg_advisory_unlock(hashtext('" AXIS_IMPORT_RESTORE_CLAIM "'),"
	        " ($1::bigint % 2147483647)::integer)", 1, params, &local))
		g_warning("restore: the claim on a put back could not be let go: %s", local->message);
	axis_db_pool_release(self->pool, claim);
}

/* The row is "kept" again (a put back whose rename failed), its time as it
 * was. */
static void
keep_again(
	AxisImport  *self,
	gint64       row
){
	g_autoptr(GError) local = NULL;
	g_autofree gchar *id = axis_import_int_text(row);
	const gchar *params[1];

	params[0] = id;
	if (!axis_db_pool_exec(self->pool, "UPDATE import_recycle SET state = 'kept', restored_by = NULL, restored_at = NULL"
	        " WHERE id = $1::bigint AND state = 'restoring'", 1, params, NULL, &local))
		g_warning("restore: a removed duplicate that was not moved could not be marked as in the recycle folder again "
			"(the clean-up job does it): %s", local != NULL ? local->message : "?");
}

gboolean
axis_import_restore(
	AxisImport                *self,
	gint64                     row,
	const gchar               *digest,
	const gchar               *user,
	AxisImportRestoreOutcome  *outcome,
	AxisImportRestore        **restore_out,
	GError                   **error
){
	g_autoptr(Recycled) r = NULL;
	g_autoptr(AxisImportRestore) restore = NULL;
	g_autoptr(AxisDbResult) marked = NULL;
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GError) local = NULL;
	g_auto(GStrv) recycle = NULL;
	g_autofree gchar *id = axis_import_int_text(row);
	g_autofree gchar *margin = axis_import_int_text(AXIS_IMPORT_RESTORE_MARGIN_S);
	g_autofree gchar *name = NULL;
	g_autofree gchar *who = axis_import_text_cut(user, 200);
	const gchar *params[3];
	AxisDbConn *claim = NULL;
	AxisDbConn *conn;
	Record rec;
	Link l;
	gboolean ok;
	gint dir;

	g_return_val_if_fail(self != NULL && outcome != NULL && user != NULL, FALSE);

	*outcome = AXIS_IMPORT_RESTORE_REFUSED;
	if (restore_out != NULL)
		*restore_out = NULL;
	memset(&l, 0, sizeof(l));
	/* The claim first: the recovery leaves a row alone while it is held. */
	if (!claim_take(self, row, &claim, error))
		return FALSE;
	if (claim == NULL) {
		*outcome = AXIS_IMPORT_RESTORE_CHANGED;
		return TRUE;
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL) {
		claim_release(self, claim, row);
		return FALSE;
	}
	/* The row, then the title, then everything judged again under the
	 * locks; the record of intent is committed with them. */
	ok = axis_db_conn_begin(conn, error) && read_row(self, conn, row, TRUE, &r, error);
	if (ok && r == NULL) {
		g_set_error_literal(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_NOT_FOUND, "There is no such removed "
			"duplicate.");
		ok = FALSE;
	}
	if (ok && r->module != NULL && r->owner_id > 0) {
		const AxisImportOwner *owner = axis_import_find_owner(self, r->module);

		if (owner != NULL && owner->info->assign_lock != NULL)
			ok = owner->info->assign_lock(owner->data, conn, r->owner_id, error);
	}
	ok = ok && link_of(self, conn, r, &l, error) && (restore = review(self, conn, r, &l, error)) != NULL;
	link_clear(&l);
	if (ok && g_strcmp0(restore->digest, digest) != 0) {
		*outcome = AXIS_IMPORT_RESTORE_CHANGED;
		goto done;
	}
	if (ok && restore->refused != NULL)
		goto done;
	params[0] = id;
	params[1] = who;
	params[2] = margin;
	ok = ok && axis_db_conn_exec(conn, "UPDATE import_recycle SET state = 'restoring', restored_by = $2,"
		" restored_at = now() WHERE id = $1::bigint AND state = 'kept'"
		" AND remove_after > clock_timestamp() + $3::bigint * interval '1 second' RETURNING id", 3, params, &marked,
		error);
	if (ok && axis_db_result_get_n_rows(marked) == 0) {
		*outcome = AXIS_IMPORT_RESTORE_CHANGED;
		goto done;
	}
	ok = ok && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	conn = NULL;
	if (!ok)
		goto done;
	g_free(r->restored_by);
	r->restored_by = g_strdup(who);

	/* The rename, on its own disk. */
	recycle = axis_import_stored_parts(r->recycle);
	guard = axis_volume_guard_acquire(self->storage, r->volume_id, AXIS_VOLUME_INTENT_WRITE, &local);
	dir = guard != NULL ? open_place(guard, r, &name, &local) : -1;
	if (dir < 0 || recycle == NULL ||
	    !axis_volume_write_restore(guard, (const gchar *const *)recycle, (guint64)r->inode, (guint64)r->size, dir, name,
	        &local)) {
		g_autofree gchar *shown = axis_library_name_display(r->original);

		if (dir >= 0)
			close(dir);
		keep_again(self, r->id);
		g_free(restore->refused);
		restore->refused = g_error_matches(local, G_IO_ERROR, G_IO_ERROR_EXISTS) ?
			g_strdup_printf("A file is at its place again (%s): Axis does not replace it. Nothing was moved.", shown) :
			g_strdup_printf("It could not be moved back (%s). Nothing was moved.", local != NULL ? local->message :
				"unknown");
		*outcome = AXIS_IMPORT_RESTORE_REFUSED;
		goto done;
	}
	g_message("restore: %s put %s back from the recycle folder", who, r->label);
	memset(&rec, 0, sizeof(rec));
	rec.self = self;
	rec.r = r;
	rec.user = who;
	rec.dir = dir;
	rec.name = name;
	/* A test's: the record fails here as a lost database would, or the
	 * daemon stops between the move and its record. */
	if (axis_import_hook(self, "restore_moved", 0, r->id) != AXIS_IMPORT_HOOK_GO) {
		g_set_error_literal(&local, G_IO_ERROR, G_IO_ERROR_FAILED, "the test's hook failed the record");
		ok = FALSE;
	} else {
		g_clear_error(&local);
		ok = axis_db_pool_record(self->pool, "recording a duplicate put back", record_work, record_there, &rec, &local);
	}
	close(dir);
	if (!ok) {
		g_warning("restore: %s is at its place again, but that could not be recorded (the clean-up job records it): "
			"%s", r->label, local != NULL ? local->message : "?");
		g_free(restore->refused);
		restore->refused = g_strdup_printf("It is at its place again, but the database could not be reached to record "
			"that (%s): the clean-up job finishes the record within the hour.", local != NULL ? local->message :
			"unknown");
		*outcome = AXIS_IMPORT_RESTORE_UNRECORDED;
		ok = TRUE;
	} else {
		*outcome = AXIS_IMPORT_RESTORE_DONE;
		g_free(restore->link_label);
		restore->link_label = g_steal_pointer(&rec.linked);
		g_free(restore->unlinked_why);
		restore->unlinked_why = g_steal_pointer(&rec.why);
		if (rec.file_id > 0) {
			g_autoptr(GError) probe = NULL;

			if (!axis_probe_request_file(self->probe, rec.file_id, NULL, &probe))
				g_debug("restore: the probe of the file put back was not queued: %s", probe->message);
		}
		tell_servers(self, r);
	}
	g_free(rec.linked);
	g_free(rec.why);

done:
	if (conn != NULL) {
		axis_db_conn_rollback(conn, NULL);
		axis_db_pool_release(self->pool, conn);
	}
	claim_release(self, claim, row);
	if (ok && restore_out != NULL)
		*restore_out = g_steal_pointer(&restore);
	return ok;
}

/* ── After a stop ───────────────────────────────────────────────── */

gboolean
axis_import_recover_restores(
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
	if (!axis_db_pool_exec(self->pool, "SELECT id FROM import_recycle WHERE state = 'restoring' AND import_id IS NULL"
	        " AND label IS NOT NULL AND coalesce(restored_at, retired_at) <= now() - $1::bigint * interval '1 second'"
	        " ORDER BY id LIMIT 200", 1, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		g_autoptr(Recycled) r = NULL;
		g_autoptr(AxisVolumeGuard) guard = NULL;
		g_autoptr(GError) local = NULL;
		g_auto(GStrv) recycle = NULL;
		g_autofree gchar *name = NULL;
		struct stat st;
		gint64 row = 0;
		gboolean at_place;
		gboolean recycled = FALSE;
		AxisDbConn *claim = NULL;
		guint m = 0;
		gint dir;

		axis_db_result_get_int64(rows, i, 0, &row);
		if (!read_row(self, NULL, row, FALSE, &r, error))
			return FALSE;
		if (r == NULL || g_strcmp0(r->state, "restoring") != 0)
			continue;
		/* A put back that holds its claim is slow, not dead: not taken over. */
		if (!claim_take(self, row, &claim, error))
			return FALSE;
		if (claim == NULL)
			continue;
		/* Read again under the claim: it may have just finished. */
		g_clear_pointer(&r, recycled_free);
		if (!read_row(self, NULL, row, FALSE, &r, error)) {
			claim_release(self, claim, row);
			return FALSE;
		}
		if (r == NULL || g_strcmp0(r->state, "restoring") != 0) {
			claim_release(self, claim, row);
			continue;
		}
		/* A disk that cannot be read now tells nothing: next time. */
		guard = axis_volume_guard_acquire(self->storage, r->volume_id, AXIS_VOLUME_INTENT_READ, NULL);
		if (guard == NULL) {
			claim_release(self, claim, row);
			continue;
		}
		/* Its library folder gone from Axis: the file at its place cannot be
		 * indexed, but one still in the recycle folder is kept there again. */
		dir = r->root_id > 0 ? open_place(guard, r, &name, NULL) : -1;
		at_place = dir >= 0 && fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode) &&
			(gint64)st.st_ino == r->inode && (gint64)st.st_size == r->size;
		if (!at_place) {
			gint other;

			recycle = r->recycle != NULL ? axis_import_stored_parts(r->recycle) : NULL;
			other = recycle != NULL && (m = g_strv_length(recycle)) >= 2 ?
				axis_import_open_below(axis_volume_guard_get_fd(guard), recycle, m - 1,
					axis_volume_guard_get_dev(guard), NULL) : -1;
			recycled = other >= 0 && fstatat(other, recycle[m - 1], &st, AT_SYMLINK_NOFOLLOW) == 0 &&
				S_ISREG(st.st_mode) && (gint64)st.st_ino == r->inode && (gint64)st.st_size == r->size;
			if (other >= 0)
				close(other);
		}
		/* Looked at again through the guard: the disk is still the one. */
		if (!axis_volume_guard_check(guard, NULL)) {
			if (dir >= 0)
				close(dir);
			claim_release(self, claim, row);
			continue;
		}
		if (at_place) {
			Record rec;

			memset(&rec, 0, sizeof(rec));
			rec.self = self;
			rec.r = r;
			rec.user = r->restored_by;
			rec.dir = dir;
			rec.name = name;
			if (axis_db_pool_record(self->pool, "recording a duplicate put back", record_work, record_there, &rec,
			        &local)) {
				g_message("import cleanup: a removed duplicate put back (%s) had its record unfinished; it is "
					"finished now", r->label);
				if (report != NULL)
					report->recovered++;
				tell_servers(self, r);
			} else {
				g_warning("import cleanup: a removed duplicate put back (%s) could not be recorded yet: %s", r->label,
					local != NULL ? local->message : "?");
			}
			g_free(rec.linked);
			g_free(rec.why);
		} else if (recycled) {
			keep_again(self, r->id);
			g_message("import cleanup: a removed duplicate (%s) that was to be put back is still in the recycle "
				"folder; it is kept there, its time as it was", r->label);
			if (report != NULL)
				report->recovered++;
		}
		if (dir >= 0)
			close(dir);
		claim_release(self, claim, row);
	}
	return TRUE;
}
