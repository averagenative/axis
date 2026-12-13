/*
 * axis-library-forget.c - "I removed these: forget them now": the records of
 * files the last scan did not find, removed at once after a look at their
 * disk (forget-suspected-files)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A file one complete scan did not find is suspected; the next complete
 * scan, an hour or more later, marks it missing; its record is removed
 * AXIS_LIBRARY_RETENTION_DAYS after that, or at once by
 * axis_library_forget_missing().  A person who removed the files themselves
 * need not wait for the second scan: axis_library_forget_suspected() looks
 * at each file on its disk now, through the volume's guard as a scan does,
 * and concludes for the ones that are not there what the scan would: marked
 * missing (the scan's columns), then removed by the scan's own statement
 * (axis_library_index_remove_missing()), under the lock the scan's
 * conclusions are made with.  A file that is there after all is left as it
 * is, for the next scan (which finds it and keeps its record); a file whose
 * disk is away or does not answer is left too.
 */

#include "library/axis-library-private.h"

#include <errno.h>
#include <string.h>
#include <unistd.h>

#include "storage/axis-storage-open.h"
#include "storage/axis-volume-guard.h"

typedef enum
{
	SEEN_UNREAD,	/* not read (yet) */
	SEEN_GONE,
	SEEN_PRESENT,	/* the last complete scan found it */
	SEEN_CANDIDATE,	/* suspected or missing: looked at on its disk */
	SEEN_ABSENT,	/* not there, and its disk is the one proven */
	SEEN_THERE,
	SEEN_AWAY,
	SEEN_UNCHECKED
} Seen;

typedef struct
{
	gint64  id;
	gint64  root_id;
	gint64  volume_id;
	gchar  *root_path;
	gchar  *rel_path;
	Seen    seen;
} Item;

static void
item_clear(gpointer data)
{
	Item *item = data;

	g_free(item->root_path);
	g_free(item->rel_path);
}

/* The files' rows, in one statement. */
static gboolean
read_items(
	AxisLibrary  *self,
	GArray       *items,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GString) ids = g_string_new("{");
	const gchar *params[1];
	AxisDbConn *conn;
	gboolean ok;
	guint i;
	guint r;

	for (i = 0; i < items->len; i++)
		g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(items, Item, i).id);
	g_string_append_c(ids, '}');
	params[0] = ids->str;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_exec(conn, "SELECT f.id, f.root_id, r.volume_id, f.state, r.rel_path, f.rel_path"
		" FROM library_file f JOIN library_root r ON r.id = f.root_id WHERE f.id = ANY ($1::bigint[])", 1, params,
		&rows, error);
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		return FALSE;
	for (i = 0; i < items->len; i++)
		g_array_index(items, Item, i).seen = SEEN_GONE;
	for (r = 0; r < axis_db_result_get_n_rows(rows); r++) {
		gint64 id = 0;

		axis_db_result_get_int64(rows, r, 0, &id);
		for (i = 0; i < items->len; i++) {
			Item *item = &g_array_index(items, Item, i);
			const gchar *state = axis_db_result_get_text(rows, r, 3);

			if (item->id != id)
				continue;
			axis_db_result_get_int64(rows, r, 1, &item->root_id);
			axis_db_result_get_int64(rows, r, 2, &item->volume_id);
			item->root_path = g_strdup(axis_db_result_get_text(rows, r, 4));
			item->rel_path = g_strdup(axis_db_result_get_text(rows, r, 5));
			item->seen = g_strcmp0(state, "suspected") == 0 || g_strcmp0(state, "missing") == 0 ? SEEN_CANDIDATE :
				SEEN_PRESENT;
		}
	}
	return TRUE;
}

/* The candidates of one volume, looked at through one guard: a file that
 * cannot be found is absent only when the check after the look still
 * passes. */
static void
look_on_volume(
	AxisLibrary *self,
	GArray      *items,
	gint64       volume_id
){
	g_autoptr(GError) local = NULL;
	AxisVolumeGuard *guard;
	gboolean any_absent = FALSE;
	guint i;

	guard = volume_id > 0 ? axis_volume_guard_acquire(self->storage, volume_id, AXIS_VOLUME_INTENT_READ, &local) :
		NULL;
	for (i = 0; i < items->len; i++) {
		Item *item = &g_array_index(items, Item, i);
		AxisStorageOpenStatus status;
		gint fd = -1;
		gint saved = 0;

		if (item->seen != SEEN_CANDIDATE || item->volume_id != volume_id)
			continue;
		if (guard == NULL) {
			item->seen = SEEN_AWAY;
			continue;
		}
		status = axis_storage_open_file_beneath(axis_volume_guard_get_fd(guard), item->root_path, item->rel_path, &fd,
			NULL, &saved);
		if (fd >= 0)
			close(fd);
		switch (status) {
		case AXIS_STORAGE_OPEN_OK:
			item->seen = SEEN_THERE;
			break;
		case AXIS_STORAGE_OPEN_MISSING:
			item->seen = SEEN_ABSENT;
			any_absent = TRUE;
			break;
		default:
			/* A link, another mount or a folder on the way, a path not in
			 * its stored form, or an error: not known to be gone. */
			item->seen = SEEN_UNCHECKED;
			break;
		}
	}
	if (guard != NULL && any_absent && !axis_volume_guard_check(guard, NULL)) {
		for (i = 0; i < items->len; i++) {
			Item *item = &g_array_index(items, Item, i);

			if (item->seen == SEEN_ABSENT && item->volume_id == volume_id)
				item->seen = SEEN_AWAY;
		}
	}
	if (guard != NULL)
		axis_volume_guard_release(guard);
}

/* One absent file's record: the scan's conclusions, at once, in one
 * transaction.  *@done: removed; FALSE with no error when a scan of its
 * disk runs now or its record changed since it was read. */
static gboolean
forget_one(
	AxisLibrary  *self,
	const Item   *item,
	gboolean     *busy,
	gboolean     *done,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *volume = axis_library_int_text(item->volume_id);
	g_autofree gchar *root = axis_library_int_text(item->root_id);
	g_autofree gchar *id = axis_library_int_text(item->id);
	const gchar *params[2];
	gint64 generation = 0;
	guint64 removed = 0;
	gboolean got = FALSE;
	AxisDbConn *conn;
	gboolean ok;

	*busy = FALSE;
	*done = FALSE;
	if (item->volume_id <= 0 || item->volume_id > G_MAXINT32) {
		*busy = TRUE;
		return TRUE;
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	/* Not while a scan of its disk runs (the scan holds the volume's lock
	 * alone), and under the lock its root's conclusions are made with, as
	 * axis_library_forget_missing() does. */
	params[0] = volume;
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "SELECT pg_try_advisory_xact_lock_shared(" AXIS_LIBRARY_VOLUME_LOCK_KEY ")", 1,
			params, &rows, error);
	if (ok && (!axis_db_result_get_boolean(rows, 0, 0, &got) || !got))
		*busy = TRUE;
	if (ok && !*busy) {
		g_clear_pointer(&rows, axis_db_result_free);
		params[0] = root;
		ok = axis_db_conn_exec(conn, "SELECT generation FROM library_root_state WHERE root_id = $1::bigint FOR UPDATE",
			1, params, &rows, error);
		if (ok && axis_db_result_get_n_rows(rows) > 0)
			axis_db_result_get_int64(rows, 0, 0, &generation);
		g_clear_pointer(&rows, axis_db_result_free);
		/* What the scan's second look concludes (the columns it sets), for
		 * this file, now: still not found by any scan since. */
		params[0] = id;
		params[1] = root;
		ok = ok && axis_db_conn_exec(conn, "UPDATE library_file SET state = 'missing', missing_at = now()"
			" WHERE id = $1::bigint AND root_id = $2::bigint AND state = 'suspected'", 2, params, NULL, error);
		/* Then the scan's own removal, for this one file, at once. */
		ok = ok && axis_library_index_remove_missing(conn, item->root_id, MAX(generation, 0) + 1, 0, item->id, &removed,
			error);
		if (ok && removed == 0)
			*busy = TRUE;
		else
			ok = ok && axis_db_conn_commit(conn, error);
		*done = ok && removed > 0;
	}
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_library_forget_suspected(
	AxisLibrary          *self,
	GArray               *file_ids,
	const gchar          *user,
	AxisLibraryForgotten *result,
	GError              **error
){
	g_autoptr(GArray) items = NULL;
	g_autoptr(GHashTable) volumes = NULL;
	GHashTableIter iter;
	gpointer key;
	guint i;

	g_return_val_if_fail(self != NULL && file_ids != NULL && result != NULL, FALSE);

	memset(result, 0, sizeof(*result));
	if (file_ids->len == 0)
		return TRUE;
	items = g_array_sized_new(FALSE, TRUE, sizeof(Item), file_ids->len);
	g_array_set_clear_func(items, item_clear);
	for (i = 0; i < file_ids->len; i++) {
		Item item;

		memset(&item, 0, sizeof(item));
		item.id = g_array_index(file_ids, gint64, i);
		g_array_append_val(items, item);
	}
	if (!read_items(self, items, error))
		return FALSE;
	/* Each disk looked at once. */
	volumes = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	for (i = 0; i < items->len; i++) {
		const Item *item = &g_array_index(items, Item, i);

		if (item->seen == SEEN_CANDIDATE && !g_hash_table_contains(volumes, &item->volume_id))
			g_hash_table_add(volumes, g_memdup2(&item->volume_id, sizeof(gint64)));
	}
	g_hash_table_iter_init(&iter, volumes);
	while (g_hash_table_iter_next(&iter, &key, NULL))
		look_on_volume(self, items, *(gint64 *)key);
	for (i = 0; i < items->len; i++) {
		const Item *item = &g_array_index(items, Item, i);
		gboolean busy = FALSE;
		gboolean done = FALSE;

		switch (item->seen) {
		case SEEN_GONE:
			result->gone++;
			break;
		case SEEN_PRESENT:
			result->found_by_scan++;
			break;
		case SEEN_THERE:
			result->there++;
			break;
		case SEEN_AWAY:
			result->away++;
			break;
		case SEEN_ABSENT:
			if (!forget_one(self, item, &busy, &done, error))
				return FALSE;
			if (done)
				result->forgotten++;
			else
				result->busy++;
			break;
		default:
			result->unchecked++;
			break;
		}
	}
	if (result->forgotten > 0)
		g_message("library: %s removed the record%s of %u file%s the last scan did not find and that %s not on %s "
			"disk%s", user != NULL ? user : "a person", result->forgotten == 1 ? "" : "s", result->forgotten,
			result->forgotten == 1 ? "" : "s", result->forgotten == 1 ? "was" : "were",
			result->forgotten == 1 ? "its" : "their", result->forgotten == 1 ? "" : "s");
	return TRUE;
}
