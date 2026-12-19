/*
 * axis-books-follow.c - after the grab (the books.follow job, every
 * minute), and the scheduler of automatic searches (books.schedule)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The follow-up is the acquisition layer's (axis_acquire_run_follow():
 * failures, stalls and downloads that are gone, completions, claims that
 * were never handed over), and after it the books' follow_more(): an import
 * for each completed download (axis-books-import.c), which checks the file
 * and files it.
 *
 * The scheduler picks the monitored books that are out, have no file in the
 * library, have a format profile that takes a format, a library folder on a
 * volume that is usable, nothing in flight and no search in hand, and whose
 * next search time has come; never searched first, then the least recently searched, then the
 * earliest added; at most books.searches_per_run.  The floor itself
 * (doubling while searches find nothing) is the acquisition layer's pacing;
 * the week between searches of a book that needs attention is
 * axis_books_run_search()'s.
 */

#include "modules/books/axis-books-private.h"
#include "modules/books/axis-books-calibre.h"

#include <string.h>

gboolean
axis_books_run_follow(
	AxisBooks                *self,
	AxisAcquireFollowReport  *report,
	GError                  **error
){
	if (self->acquire == NULL) {
		if (report != NULL)
			memset(report, 0, sizeof(*report));
		return TRUE;
	}
	return axis_acquire_run_follow(self->acquire, report, error);
}

gboolean
axis_books_run_schedule(
	AxisBooks                *self,
	AxisBooksScheduleReport  *report_out,
	GError                  **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	AxisBooksScheduleReport report;
	gint64 per_run = 5;
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	memset(&report, 0, sizeof(report));
	if (self->acquire == NULL) {
		if (report_out != NULL)
			*report_out = report;
		return TRUE;
	}
	if (self->settings != NULL && axis_settings_lookup(self->settings, AXIS_BOOKS_SETTING_PER_RUN, NULL) != NULL)
		per_run = axis_settings_get_integer(self->settings, AXIS_BOOKS_SETTING_PER_RUN);
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	/* The times of the next searches were written by the database's clock,
	 * and are read against it. */
	ok = axis_db_conn_exec(conn, "SELECT b.id, v.state FROM book b JOIN meta_title t ON t.id = b.title_id"
		" JOIN book_profile p ON p.id = b.profile_id JOIN library_root r ON r.id = b.root_id"
		" JOIN volume v ON v.id = r.volume_id"
		" WHERE b.monitored AND NOT coalesce(t.release_date > current_date, false) AND cardinality(p.formats) > 0"
		" AND (b.next_search_at IS NULL OR b.next_search_at <= now())"
		" AND NOT EXISTS (SELECT 1 FROM book_grab g WHERE g.book_id = b.id AND g.closed_at IS NULL)"
		" AND NOT EXISTS (SELECT 1 FROM book_file bf JOIN library_file lf ON lf.id = bf.file_id"
		"  WHERE bf.book_id = b.id AND lf.state = 'present')"
		/* (Nor one handed to an ingest folder, waiting or taken: stage 2.) */
		" AND NOT EXISTS (SELECT 1 FROM book_handover h WHERE h.book_id = b.id"
		"  AND h.state IN ('handed', 'not_taken', 'taken'))"
		/* (Nor one in a Calibre library that Axis reads: stage 3.) */
		" AND NOT " AXIS_BOOKS_IN_CALIBRE_SQL("b")
		" AND NOT EXISTS (SELECT 1 FROM job j WHERE j.dedupe_key = '" AXIS_BOOKS_SEARCH_KEY_PREFIX "' || b.id::text"
		"  AND j.state IN ('queued', 'running'))"
		" ORDER BY b.last_search_at ASC NULLS FIRST, b.added_at, b.id", 0, NULL, &rows, error);
	for (i = 0; ok && i < axis_db_result_get_n_rows(rows); i++) {
		AxisVolumeState state = AXIS_VOLUME_OFFLINE;
		gboolean created = FALSE;
		gint64 book_id = 0;

		if (!axis_volume_state_from_string(axis_db_result_get_text(rows, i, 1), &state) ||
		    !axis_volume_state_is_usable(state))
			continue;
		report.due++;
		if ((gint64)report.queued >= per_run)
			continue;
		axis_db_result_get_int64(rows, i, 0, &book_id);
		ok = axis_books_store_enqueue_search(conn, book_id, "scheduled", NULL, &created, error);
		if (ok && created)
			report.queued++;
	}
	axis_db_pool_release(self->pool, conn);
	if (report_out != NULL)
		*report_out = report;
	return ok;
}

AxisAcquire *
axis_books_get_acquire(AxisBooks *self)
{
	return self->acquire;
}
