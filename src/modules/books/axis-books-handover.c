/*
 * axis-books-handover.c - a book handed to an ingest folder, watched until
 * the library application takes it, and taken back when it does not
 * (add-books-module, stage 2)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The import hands a book over (axis-import-run.c, "Handing a book over")
 * and its link records it here (book_handover, axis-books-import.c).  From
 * then on:
 *
 *  - The watch (books.handover, every minute) looks at each hand-over that
 *    waits, when it is due, by its name in the folder alone: no file at that
 *    name, or a file of another inode or another size, means the application
 *    took it (the book is Handed over; another file at that name, or the file
 *    changed, is never touched).  The same inode and size mean it is still
 *    there; past books.handover_wait it is "not taken" (the book needs
 *    attention, and a notice names it).  It is looked
 *    at once a minute in its first hour and once an hour after.  A disk or a
 *    folder that cannot be read changes nothing.
 *  - "Take it back" (a person, on the book's page) moves the file, still the
 *    one handed over by its inode and size, into the recycle folder of its
 *    disk (axis_import_take_back_handed()), under the folder's guard; a file
 *    that is gone was taken, and that is what is recorded.  The book is
 *    wanted again.
 *
 * Axis reads nothing in the folder but the one name, and changes nothing
 * there but its own file.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "modules/books/axis-books-private.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "library/axis-library-name.h"
#include "storage/axis-storage-error.h"
#include "storage/axis-volume-guard.h"

/* The most hand-overs one turn of the watch looks at. */
#define WATCH_BATCH 200

static gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

typedef enum
{
	LOOK_THERE,
	LOOK_TAKEN,
	LOOK_UNKNOWN
} Look;

/* Whether the file handed over is still at @name (stored form) in @folder of
 * @volume_id: by the name, the inode and the size. */
static Look
look(
	AxisBooks    *self,
	gint64        volume_id,
	const gchar  *folder,
	const gchar  *name,
	gint64        inode,
	gint64        size,
	gchar       **why
){
	g_autoptr(AxisVolumeGuard) guard = NULL;
	g_autoptr(GString) bytes = NULL;
	g_autoptr(GError) local = NULL;
	struct stat st;
	gint dir;
	gint err;

	*why = NULL;
	if (!axis_library_name_decode(name, &bytes) || bytes->len == 0 || strchr(bytes->str, '/') != NULL) {
		*why = g_strdup("its recorded name is not valid");
		return LOOK_UNKNOWN;
	}
	guard = axis_volume_guard_acquire(self->storage, volume_id, AXIS_VOLUME_INTENT_READ, &local);
	if (guard == NULL) {
		*why = g_strdup(local->message);
		return LOOK_UNKNOWN;
	}
	dir = axis_volume_guard_open_dir(guard, folder, &local);
	if (dir < 0) {
		*why = g_strdup(local->message);
		return LOOK_UNKNOWN;
	}
	if (fstatat(dir, bytes->str, &st, AT_SYMLINK_NOFOLLOW) == 0) {
		close(dir);
		return S_ISREG(st.st_mode) && (gint64)st.st_ino == inode && (gint64)st.st_size == size ? LOOK_THERE :
			LOOK_TAKEN;
	}
	err = errno;
	close(dir);
	if (err == ENOENT)
		return LOOK_TAKEN;
	*why = g_strdup(g_strerror(err));
	return LOOK_UNKNOWN;
}

/* The change of one hand-over's state, with its event, in one transaction;
 * nothing when it is no longer in a state of @from (a person took it back
 * meanwhile). */
static gboolean
change(
	AxisBooks    *self,
	gint64        id,
	const gchar  *from,
	const gchar  *to,
	const gchar  *kind,
	const gchar  *text,
	const gchar  *user,
	gboolean     *changed,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id_text = int_text(id);
	const gchar *params[4];
	AxisDbConn *conn;
	gint64 book = 0;
	gint64 title = 0;
	gboolean ok;

	*changed = FALSE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = id_text;
	params[1] = from;
	params[2] = to;
	params[3] = user;
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "UPDATE book_handover h SET state = $3,"
		        " taken_at = CASE WHEN $3 = 'taken' THEN now() END,"
		        " back_at = CASE WHEN $3 = 'taken_back' THEN now() END,"
		        " back_by = CASE WHEN $3 = 'taken_back' THEN left($4, 200) END,"
		        " looked_at = now() FROM book b WHERE h.id = $1::bigint AND b.id = h.book_id"
		        " AND h.state = ANY (string_to_array($2, ',')) RETURNING h.book_id, b.title_id", 4, params, &row, error);
	if (ok && axis_db_result_get_n_rows(row) > 0) {
		g_autofree gchar *label = NULL;

		axis_db_result_get_int64(row, 0, 0, &book);
		axis_db_result_get_int64(row, 0, 1, &title);
		label = axis_books_label_of(conn, title, error);
		ok = label != NULL && axis_books_store_event(conn, book, title, label, kind, text, user, 0, 0, error);
		*changed = ok;
	}
	ok = ok && axis_db_conn_commit(conn, error);
	if (!ok) {
		axis_db_conn_rollback(conn, NULL);
		*changed = FALSE;
	}
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_books_watch_handovers(
	AxisBooks                 *self,
	AxisBooksHandoverReport   *report,
	GError                   **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *wait = NULL;
	const gchar *params[1];
	guint i;

	g_return_val_if_fail(self != NULL, FALSE);

	if (report != NULL)
		memset(report, 0, sizeof(*report));
	wait = int_text(self->settings != NULL && axis_settings_lookup(self->settings, AXIS_BOOKS_SETTING_HANDOVER_WAIT,
		NULL) != NULL ? axis_settings_get_duration(self->settings, AXIS_BOOKS_SETTING_HANDOVER_WAIT) :
		AXIS_BOOKS_HANDOVER_WAIT_DEFAULT_S);
	params[0] = wait;
	/* (The times were written by the database's clock, and are read against
	 * it.) */
	if (!axis_db_pool_exec(self->pool, "SELECT h.id, h.volume_id, h.folder, h.name, h.inode, h.state,"
	        " h.handed_at + make_interval(secs => $1::bigint) <= now(), h.handed_at + interval '1 hour' > now(),"
	        " h.folder_name, h.size_bytes"
	        " FROM book_handover h WHERE h.state IN ('handed', 'not_taken') AND h.next_look_at <= now()"
	        " ORDER BY h.next_look_at, h.id LIMIT " G_STRINGIFY(WATCH_BATCH), 1, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		g_autofree gchar *why = NULL;
		g_autofree gchar *id_text = NULL;
		g_autofree gchar *shown = axis_library_name_display(axis_db_result_get_text(rows, i, 3));
		const gchar *state = axis_db_result_get_text(rows, i, 5);
		const gchar *folder_name = axis_db_result_get_text(rows, i, 8);
		const gchar *more[2];
		gboolean overdue = FALSE;
		gboolean first_hour = FALSE;
		gboolean changed = FALSE;
		gint64 id = 0;
		gint64 volume = 0;
		gint64 inode = 0;
		gint64 size = 0;
		Look seen;

		axis_db_result_get_int64(rows, i, 0, &id);
		axis_db_result_get_int64(rows, i, 1, &volume);
		axis_db_result_get_int64(rows, i, 4, &inode);
		axis_db_result_get_int64(rows, i, 9, &size);
		axis_db_result_get_boolean(rows, i, 6, &overdue);
		axis_db_result_get_boolean(rows, i, 7, &first_hour);
		seen = look(self, volume, axis_db_result_get_text(rows, i, 2), axis_db_result_get_text(rows, i, 3), inode,
			size, &why);
		if (report != NULL)
			report->looked++;
		if (seen == LOOK_TAKEN) {
			g_autofree gchar *text = g_strdup_printf("The library application took the file handed to the ingest "
				"folder %s as %s: it is no longer there as Axis wrote it. That says only that the application processed it; whether it "
				"added the book, converted it or set it aside as failed is for the application to say.", folder_name,
				shown);

			if (!change(self, id, "handed,not_taken", "taken", "handover_taken", text, NULL, &changed, error))
				return FALSE;
			if (changed && report != NULL)
				report->taken++;
			continue;
		}
		if (seen == LOOK_THERE && overdue && g_strcmp0(state, "handed") == 0) {
			g_autofree gchar *text = g_strdup_printf("The file handed to the ingest folder %s as %s is still there: the "
				"library application has not taken it. Check that it watches that folder and may delete files in it, or "
				"take the file back on this page.", folder_name, shown);

			if (!change(self, id, "handed", "not_taken", "handover_not_taken", text, NULL, &changed, error))
				return FALSE;
			if (changed && report != NULL)
				report->not_taken++;
		}
		if (seen == LOOK_UNKNOWN) {
			if (report != NULL)
				report->unknown++;
			g_debug("books: hand-over %" G_GINT64_FORMAT " could not be looked at: %s", id, why);
		}
		/* Next: in a minute in its first hour, in an hour after. */
		id_text = int_text(id);
		more[0] = id_text;
		more[1] = first_hour ? "60" : "3600";
		if (!axis_db_pool_exec(self->pool, "UPDATE book_handover SET next_look_at = now() + make_interval(secs =>"
		        " $2::integer), looked_at = now() WHERE id = $1::bigint AND state IN ('handed', 'not_taken')", 2, more,
		        NULL, error))
			return FALSE;
	}
	return TRUE;
}

gboolean
axis_books_take_back(
	AxisBooks    *self,
	gint64        book_id,
	const gchar  *user,
	gchar       **said,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *book = int_text(book_id);
	g_autofree gchar *recycled = NULL;
	g_autofree gchar *shown = NULL;
	g_autofree gchar *text = NULL;
	const gchar *params[1];
	const gchar *folder_name;
	gint64 id = 0;
	gint64 import = 0;
	gint64 volume = 0;
	gint64 inode = 0;
	gint64 size = 0;
	gboolean gone = FALSE;
	gboolean changed = FALSE;

	g_return_val_if_fail(self != NULL, FALSE);

	if (said != NULL)
		*said = NULL;
	params[0] = book;
	if (!axis_db_pool_exec(self->pool, "SELECT h.id, coalesce(h.import_id, 0), h.volume_id, h.folder, h.name, h.inode,"
	        " h.size_bytes, h.folder_name FROM book_handover h WHERE h.book_id = $1::bigint"
	        " AND h.state IN ('handed', 'not_taken') ORDER BY h.id DESC LIMIT 1", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "the book has no file waiting in an "
			"ingest folder to take back");
		return FALSE;
	}
	if (self->import == NULL) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_UNUSABLE, "the imports are not running");
		return FALSE;
	}
	axis_db_result_get_int64(row, 0, 0, &id);
	axis_db_result_get_int64(row, 0, 1, &import);
	axis_db_result_get_int64(row, 0, 2, &volume);
	axis_db_result_get_int64(row, 0, 5, &inode);
	axis_db_result_get_int64(row, 0, 6, &size);
	folder_name = axis_db_result_get_text(row, 0, 7);
	shown = axis_library_name_display(axis_db_result_get_text(row, 0, 4));
	if (!axis_import_take_back_handed(self->import, import, volume, axis_db_result_get_text(row, 0, 3),
	        axis_db_result_get_text(row, 0, 4), inode, size, &recycled, &gone, error)) {
		/* (Said in the books' words: the page shows it.) */
		if (error != NULL && *error != NULL && (*error)->domain != AXIS_BOOKS_ERROR &&
		    (*error)->domain != AXIS_DB_ERROR) {
			gchar *message = g_strdup_printf("the file was not taken back: %s", (*error)->message);

			g_clear_error(error);
			g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_UNUSABLE, message);
			g_free(message);
		}
		return FALSE;
	}
	if (gone) {
		/* Gone: the application took it after all, and that is all there is
		 * to record. */
		text = g_strdup_printf("%s asked to take back the file handed to the ingest folder %s as %s, and it was no "
			"longer there: the library application took it.", user != NULL ? user : "A person", folder_name, shown);
		if (!change(self, id, "handed,not_taken", "taken", "handover_taken", text, user, &changed, error))
			return FALSE;
		if (said != NULL)
			*said = g_strdup("The file was no longer in the ingest folder: the library application took it, and the "
				"book is Handed over.");
		return TRUE;
	}
	{
		g_autofree gchar *where = recycled != NULL ? axis_library_name_display(recycled) : g_strdup("its recycle folder");

		text = g_strdup_printf("The file handed to the ingest folder %s as %s was taken back into the recycle folder of "
			"its disk (%s), where it is deleted after the retention time. The book is wanted again.", folder_name, shown,
			where);
	}
	if (!change(self, id, "handed,not_taken", "taken_back", "taken_back", text, user, &changed, error))
		return FALSE;
	if (said != NULL)
		*said = g_strdup("Taken back: the file is in the recycle folder of its disk, and the book is wanted again.");
	return TRUE;
}
