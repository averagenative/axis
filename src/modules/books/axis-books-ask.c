/*
 * axis-books-ask.c - a person's click on a book's search, the searches'
 * jobs, and what a book's page reads of its searches
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A book has two searches a person can ask for, as a film has: Search now
 * (the key "books.search:<id>", shared with the automatic ones) and a
 * manual search ("books.search:<id>:list"), which only lists.  A click is
 * answered with the one of its kind queued or running, or with the one that
 * ended less than AXIS_ACQUIRE_SEARCH_AGAIN_S ago, and makes nothing new;
 * the job key still makes two clicks at the same moment one job.
 */

#include "modules/books/axis-books-private.h"

#include <string.h>

#include <json-glib/json-glib.h>

#include "jobs/axis-job-lifecycle.h"

static gchar *
key_of(
	gint64   book_id,
	gboolean list
){
	return g_strdup_printf(AXIS_BOOKS_SEARCH_KEY_PREFIX "%" G_GINT64_FORMAT "%s", book_id, list ? ":list" : "");
}

gboolean
axis_books_store_enqueue_search(
	AxisDbConn   *conn,
	gint64        book_id,
	const gchar  *cause,
	const gchar  *user,
	gboolean     *created,
	GError      **error
){
	g_autoptr(JsonObject) payload = json_object_new();
	/* A manual search's job is never merged with an automatic one. */
	g_autofree gchar *key = key_of(book_id, g_strcmp0(cause, "list") == 0);
	gboolean made = FALSE;
	AxisJobSpec spec;

	if (created != NULL)
		*created = FALSE;
	json_object_set_int_member(payload, "book", book_id);
	json_object_set_string_member(payload, "cause", cause);
	if (user != NULL)
		json_object_set_string_member(payload, "user", user);
	memset(&spec, 0, sizeof(spec));
	spec.kind = AXIS_BOOKS_SEARCH_KIND;
	spec.queue = AXIS_ACQUIRE_SEARCH_QUEUE;
	spec.payload = payload;
	spec.priority = g_strcmp0(cause, "scheduled") == 0 ? 0 : 10;
	spec.dedupe_key = key;
	spec.max_attempts = 2;
	if (!axis_job_enqueue(conn, &spec, NULL, &made, error))
		return FALSE;
	if (created != NULL)
		*created = made;
	/* The same search queued already by the scheduler: raised to a person's
	 * priority, not left behind the scheduler's backlog. */
	if (!made && spec.priority > 0) {
		const gchar *params[1];

		params[0] = key;
		return axis_db_conn_exec(conn, "UPDATE job SET priority = 10 WHERE dedupe_key = $1 AND state = 'queued'"
			" AND priority < 10", 1, params, NULL, error);
	}
	return TRUE;
}

/* Whether a job of @key is queued or running. */
static gboolean
job_in_hand(
	AxisDbConn   *conn,
	const gchar  *key,
	gboolean     *in_hand,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	const gchar *params[1];

	*in_hand = FALSE;
	params[0] = key;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM job WHERE dedupe_key = $1 AND state IN ('queued', 'running') LIMIT 1",
	        1, params, &rows, error))
		return FALSE;
	*in_hand = axis_db_result_get_n_rows(rows) > 0;
	return TRUE;
}

gboolean
axis_books_ask_search(
	AxisBooks       *self,
	gint64           book_id,
	gboolean         list,
	const gchar     *user,
	AxisBooksAsked  *asked,
	GError         **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, book_id);
	g_autofree gchar *within = g_strdup_printf("%d", AXIS_ACQUIRE_SEARCH_AGAIN_S);
	g_autofree gchar *key = key_of(book_id, list);
	const gchar *params[3];
	gboolean in_hand = FALSE;
	gboolean made = FALSE;
	gint64 title_id = 0;
	AxisDbConn *conn;
	gboolean ok;

	*asked = AXIS_BOOKS_ASKED_IN_HAND;
	if (self->acquire == NULL) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_UNUSABLE, "this Axis does not search for "
			"books");
		return FALSE;
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = id;
	params[1] = within;
	params[2] = list ? "true" : "false";
	ok = axis_db_conn_exec(conn, "SELECT b.title_id, EXISTS (SELECT 1 FROM book_search s WHERE s.book_id = b.id"
		"  AND (s.cause = 'list') = $3::boolean AND s.finished_at > now() - $2::integer * interval '1 second')"
		" FROM book b WHERE b.id = $1::bigint", 3, params, &rows, error);
	if (ok && axis_db_result_get_n_rows(rows) == 0) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "there is no such book");
		ok = FALSE;
	}
	ok = ok && job_in_hand(conn, key, &in_hand, error);
	if (ok && in_hand) {
		/* In hand: one the scheduler queued is raised to a person's priority. */
		params[0] = key;
		ok = axis_db_conn_exec(conn, "UPDATE job SET priority = 10 WHERE dedupe_key = $1 AND state = 'queued'"
			" AND priority < 10", 1, params, NULL, error);
	} else if (ok) {
		gboolean recent = FALSE;

		axis_db_result_get_int64(rows, 0, 0, &title_id);
		axis_db_result_get_boolean(rows, 0, 1, &recent);
		if (recent) {
			*asked = AXIS_BOOKS_ASKED_RECENT;
		} else {
			ok = axis_db_conn_begin(conn, error) &&
				axis_books_store_enqueue_search(conn, book_id, list ? "list" : "manual", user, &made, error);
			if (ok && made && list) {
				g_autofree gchar *label = axis_books_label_of(conn, title_id, error);
				g_autofree gchar *text = g_strdup_printf("A manual search asked for%s%s: it lists what the indexers "
					"have and grabs nothing by itself.", user != NULL ? " by " : "", user != NULL ? user : "");

				ok = label != NULL && axis_books_store_event(conn, book_id, title_id, label, "searched", text, user, 0,
					0, error);
			}
			ok = ok && axis_db_conn_commit(conn, error);
			axis_db_conn_rollback(conn, NULL);
			if (ok)
				*asked = made ? AXIS_BOOKS_ASKED_QUEUED : AXIS_BOOKS_ASKED_IN_HAND;
		}
	}
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_books_get_search(
	AxisBooks              *self,
	gint64                  book_id,
	gboolean                list,
	AxisAcquireSearchInfo **search,
	GPtrArray             **candidates,
	gboolean               *running,
	GError                **error
){
	g_autoptr(AxisDbResult) found = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, book_id);
	g_autofree gchar *key = key_of(book_id, list);
	const gchar *params[2];
	gboolean in_hand = FALSE;
	gint64 search_id = 0;
	AxisDbConn *conn;
	gboolean ok;

	*search = NULL;
	*candidates = NULL;
	if (running != NULL)
		*running = FALSE;
	if (self->acquire == NULL) {
		*candidates = g_ptr_array_new_with_free_func((GDestroyNotify)axis_acquire_candidate_free);
		return TRUE;
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = id;
	params[1] = list ? "true" : "false";
	ok = axis_db_conn_exec(conn, "SELECT id FROM book_search WHERE book_id = $1::bigint AND (cause = 'list') ="
		" $2::boolean ORDER BY id DESC LIMIT 1", 2, params, &found, error);
	if (ok && axis_db_result_get_n_rows(found) > 0) {
		axis_db_result_get_int64(found, 0, 0, &search_id);
		/* With the blocklist as it is now. */
		ok = axis_acquire_store_search(self->acquire, conn, book_id, search_id, search, error) &&
			axis_acquire_store_candidates(self->acquire, conn, search_id, candidates, error) &&
			axis_acquire_candidates_mark_blocked(self->acquire, conn, book_id, *candidates, error);
	}
	ok = ok && job_in_hand(conn, key, &in_hand, error);
	axis_db_pool_release(self->pool, conn);
	if (!ok) {
		g_clear_pointer(search, axis_acquire_search_info_free);
		g_clear_pointer(candidates, g_ptr_array_unref);
		return FALSE;
	}
	if (*candidates == NULL)
		*candidates = g_ptr_array_new_with_free_func((GDestroyNotify)axis_acquire_candidate_free);
	if (running != NULL)
		*running = in_hand;
	return TRUE;
}

gboolean
axis_books_blocklist(
	AxisBooks    *self,
	gint64        book_id,
	GPtrArray   **blocks,
	GError      **error
){
	AxisDbConn *conn;
	gboolean ok;

	*blocks = NULL;
	if (self->acquire == NULL) {
		*blocks = g_ptr_array_new_with_free_func((GDestroyNotify)axis_acquire_block_free);
		return TRUE;
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_acquire_store_blocklist(self->acquire, conn, book_id, blocks, error);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_books_unblock(
	AxisBooks    *self,
	gint64        book_id,
	gint64        entry_id,
	const gchar  *user,
	GError      **error
){
	g_autoptr(GPtrArray) deleted = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, book_id);
	g_autofree gchar *label = NULL;
	const gchar *params[1];
	gboolean found = FALSE;
	gint64 title_id = 0;
	AxisDbConn *conn;
	gboolean ok;

	if (self->acquire == NULL) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "there is no such entry");
		return FALSE;
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = id;
	ok = axis_db_conn_begin(conn, error) && axis_acquire_store_lock(self->acquire, conn, book_id, &found, error);
	if (ok && !found) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "there is no such book");
		ok = FALSE;
	}
	ok = ok && axis_db_conn_exec(conn, "SELECT title_id FROM book WHERE id = $1::bigint", 1, params, &row, error) &&
		axis_acquire_store_unblock(self->acquire, conn, book_id, entry_id, &deleted, error);
	if (ok && deleted->len == 0) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "that release is not on the book's "
			"blocklist");
		ok = FALSE;
	}
	if (ok) {
		const gchar *name = g_ptr_array_index(deleted, 0);
		g_autofree gchar *text = g_strdup_printf("%s was taken off the blocklist%s%s: a search may take it again.",
			name, user != NULL ? " by " : "", user != NULL ? user : "");

		axis_db_result_get_int64(row, 0, 0, &title_id);
		label = axis_books_label_of(conn, title_id, error);
		ok = label != NULL && axis_books_store_event(conn, book_id, title_id, label, "unblocked", text, user, 0, 0,
			error);
	}
	ok = ok && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}
