/*
 * axis-music-move-run.c - a person's yes to new names, the run that makes them
 * album by album, and its undo
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 6, task 8.12; design.md section 13, Names and
 * folders.)  The job music.move_run renames the albums that a person confirmed
 * (axis_music_move_confirm()), or takes back those of a run that a person had
 * undone (axis_music_move_undo_confirm()).  Without such a row of
 * music_move_run it begins no album.
 *
 *  - An album is looked at again just before its first move, by the plan's own
 *    look: one that is not as the plan said is left as it is.
 *  - An album is renamed whole or put back.  What cannot be put back is left
 *    where it is, with its place recorded.
 *  - What a crash left in hand is found by its rows and finished, or put back,
 *    first of all, whatever the setting says.
 *  - Nothing waits inside the job: when no album can be begun now, it ends and
 *    is queued again.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "modules/music/axis-music-move.h"

#include <string.h>
#include <unistd.h>

#include "compat/axis-compat-notify.h"
#include "jobs/axis-job-queue.h"
#include "library/axis-library-name.h"

/* How long until what could not be had is asked for again, and a file at a
 * temporary name tried again. */
#define AGAIN_S 600

/* And while the media servers are to be told of its folder. */
#define NOTICE_S 60
#define TEMP_S  3600
/* A record that the database refused so often is given up, and an album in hand
 * whose disk does not come back after a person's stop. */
#define TRIES   AXIS_LIBRARY_RENAMES_TRIES

typedef AxisMusicMoveHand  Hand;
typedef AxisMusicMoveThing Thing;

typedef struct
{
	AxisMusic      *self;
	AxisJobContext *context;	/* nullable */
	GCancellable   *cancellable;	/* nullable */
	gint64          id;		/* 0: no run is active */
	gboolean        undo;
	gboolean        stop;
	gboolean        over;	/* the run of the album in hand has ended, or is to stop */
} Run;

/* ── Small pieces ───────────────────────────────────────────────── */

static gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

static gint64
row_int(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	return axis_db_result_get_int64(result, row, column, &value) ? value : 0;
}

static gboolean
row_bool(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gboolean value = FALSE;

	return axis_db_result_get_boolean(result, row, column, &value) && value;
}

static gboolean
refuse(
	GError         **error,
	AxisMusicError   code,
	const gchar     *message
){
	g_set_error_literal(error, AXIS_MUSIC_ERROR, code, message);
	return FALSE;
}

static void
set_text(
	gchar       **where,
	const gchar  *text
){
	gchar *copy = g_strdup(text);

	g_free(*where);
	*where = copy;
}

static gboolean
queue_run(
	AxisDbConn  *conn,
	guint        turn,
	gint64       delay_ms,
	GError     **error
){
	g_autoptr(JsonObject) payload = json_object_new();
	g_autofree gchar *key = g_strdup_printf(AXIS_MUSIC_MOVE_RUN_KIND ":%u", turn);
	g_autofree gchar *delay = int_text(delay_ms);
	const gchar *params[2] = { key, delay };
	AxisJobSpec spec;

	json_object_set_int_member(payload, "turn", turn);
	memset(&spec, 0, sizeof(spec));
	spec.kind = AXIS_MUSIC_MOVE_RUN_KIND;
	spec.queue = AXIS_MUSIC_FIX_TAGS_QUEUE;
	spec.payload = payload;
	spec.delay_ms = delay_ms;
	spec.dedupe_key = key;
	spec.max_attempts = AXIS_MUSIC_MOVE_RUN_ATTEMPTS;
	/* (One that is queued for later comes forward.) */
	return axis_job_enqueue(conn, &spec, NULL, NULL, error) &&
		axis_db_conn_exec(conn, "UPDATE job SET run_at = now() + $2::bigint * interval '1 millisecond' WHERE dedupe_key = $1"
			" AND state = 'queued' AND run_at > now() + $2::bigint * interval '1 millisecond'", 2, params, NULL, error);
}

/* ── What a person says yes to ──────────────────────────────────── */

static gboolean
no_run(
	AxisDbConn  *conn,
	GError     **error
){
	g_autoptr(AxisDbResult) row = NULL;

	if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_move_run WHERE state = 'active'", 0, NULL, &row, error))
		return FALSE;
	return axis_db_result_get_n_rows(row) == 0 ||
		refuse(error, AXIS_MUSIC_ERROR_IN_FLIGHT, "Axis is renaming albums already. Wait until that has ended, or stop it.");
}

static gboolean
confirm_on(
	AxisDbConn   *conn,
	gint64        plan,
	gint          from,
	const gchar  *digest,
	const gchar  *by,
	gint64       *run,
	GError      **error
){
	g_auto(AxisMusicMoveBatch) batch = { 0 };
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(GString) ids = g_string_new("{");
	g_autofree gchar *id = int_text(plan);
	g_autofree gchar *run_text = NULL;
	const gchar *params[2] = { id, by };
	guint i;

	if (!axis_music_fix_lock_presses(conn, error) ||
	    !axis_db_conn_exec(conn, "SELECT 1 FROM music_move_plan WHERE id = $1::bigint FOR UPDATE", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return refuse(error, AXIS_MUSIC_ERROR_NOT_FOUND, "There is no such plan.");
	if (!no_run(conn, error) || !axis_music_move_batch(conn, plan, from, &batch, error))
		return FALSE;
	if (g_strcmp0(batch.digest, digest) != 0)
		return refuse(error, AXIS_MUSIC_ERROR_EXPIRED, "The plan is not the one that the page showed.");
	if (batch.albums == 0)
		return refuse(error, AXIS_MUSIC_ERROR_REFUSED, "This plan has no album to rename.");
	g_clear_pointer(&row, axis_db_result_free);
	if (!axis_db_conn_exec(conn, "INSERT INTO music_move_run (plan_id, confirmed_by) VALUES ($1::bigint, left($2, 200))"
	        " RETURNING id", 2, params, &row, error))
		return FALSE;
	*run = row_int(row, 0, 0);
	run_text = int_text(*run);
	for (i = 0; i < batch.ids->len; i++)
		g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(batch.ids, gint64, i));
	g_string_append_c(ids, '}');
	params[0] = run_text;
	params[1] = ids->str;
	return axis_db_conn_exec(conn, "UPDATE music_move_album SET run_id = $1::bigint, tries = 0, try_at = NULL"
			" WHERE id = ANY ($2::bigint[])", 2, params, NULL, error) && queue_run(conn, 0, 0, error);
}

gboolean
axis_music_move_confirm(
	AxisMusic    *self,
	gint64        plan,
	gint          from,
	const gchar  *digest,
	const gchar  *by,
	gint64       *run,
	GError      **error
){
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && by != NULL && by[0] != '\0' && run != NULL, FALSE);

	*run = 0;
	if (!axis_music_move_may(self, error))
		return FALSE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && confirm_on(conn, plan, from, digest, by, run, error) &&
		axis_db_conn_commit(conn, error);
	if (!ok) {
		axis_db_conn_rollback(conn, NULL);
		*run = 0;
	}
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_music_move_stop(
	AxisMusic    *self,
	gint64        run,
	const gchar  *by,
	gboolean     *stopped,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(run);
	const gchar *params[2] = { id, by };
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && stopped != NULL, FALSE);

	*stopped = FALSE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	/* (0 for the one that is active, whichever.) */
	ok = axis_db_conn_begin(conn, error) && axis_db_conn_exec(conn, "UPDATE music_move_run SET stop_asked = true,"
			" stop_by = coalesce(stop_by, left($2, 200)) WHERE state = 'active' AND ($1::bigint = 0 OR id = $1::bigint)"
			" RETURNING id", 2, params, &row, error);
	*stopped = ok && axis_db_result_get_n_rows(row) > 0;
	ok = ok && (!*stopped || queue_run(conn, 2, 0, error)) && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* ── The undo that a person asks for ────────────────────────────── */

void
axis_music_move_undo_clear(AxisMusicMoveUndo *undo)
{
	g_clear_pointer(&undo->albums, g_ptr_array_unref);
	g_clear_pointer(&undo->digest, g_free);
	memset(undo, 0, sizeof(*undo));
}

static void
undo_album_free(gpointer data)
{
	AxisMusicMoveUndoAlbum *album = data;

	g_free(album->title);
	g_free(album->folder_from);
	g_free(album->folder_to);
	g_free(album->code);
	g_ptr_array_unref(album->things);
	g_ptr_array_unref(album->left);
	g_free(album);
}

/* The things of the album @row the other way round: each from where the run
 * left it to where it was.  A song is the file that the index has at that place
 * now, which Fix tags may have written since; one that the index has elsewhere,
 * or not at all, stays where it is (@left: its paths). */
static GPtrArray *
turned(
	AxisDbConn  *conn,
	gint64       row,
	GPtrArray   *left,
	GError     **error
){
	g_autoptr(GPtrArray) things = axis_music_move_things_load(conn, row, error);
	g_autoptr(AxisDbResult) files = NULL;
	g_autoptr(AxisDbResult) made = NULL;
	g_autofree gboolean *made_by_a_run = NULL;
	g_autofree gchar *id = int_text(row);
	const gchar *params[1] = { id };
	guint i;

	if (things == NULL || !axis_db_conn_exec(conn, "SELECT f.place, l.id, l.rel_path, l.inode, l.size,"
	        " l.mtime_sec * 1000000000 + l.mtime_nsec, l.state = 'present' FROM music_move_file f LEFT JOIN library_file l"
	        " ON l.id = f.library_file_id WHERE f.move_album_id = $1::bigint AND f.kind = 'song' ORDER BY f.place", 1, params,
	        &files, error))
		return NULL;
	for (i = 0; i < axis_db_result_get_n_rows(files); i++) {
		const gint place = (gint)row_int(files, i, 0);
		Thing *t = g_ptr_array_index(things, place);
		g_autofree gchar *path = axis_music_move_path(things, place, TRUE);

		if (axis_music_move_thing_moves(t) && t->at != AXIS_MUSIC_MOVE_AT_TO)
			t->at = AXIS_MUSIC_MOVE_AT_LOST;
		if (row_int(files, i, 1) == 0 || !row_bool(files, i, 6) || g_strcmp0(axis_db_result_get_text(files, i, 2), path) != 0)
			t->at = AXIS_MUSIC_MOVE_AT_LOST;
		if (t->at == AXIS_MUSIC_MOVE_AT_LOST)
			continue;
		t->inode = (guint64)row_int(files, i, 3);
		t->size = row_int(files, i, 4);
		t->mtime_ns = row_int(files, i, 5);
	}
	made_by_a_run = g_new0(gboolean, things->len + 1);
	/* (An artist's folder that a run made is removed by whichever undo takes the
	 * last album out of it, and not only by that of the album it was made
	 * for.) */
	if (!axis_db_conn_exec(conn, "SELECT f.place FROM music_move_file f JOIN music_move_album a ON a.id = f.move_album_id"
	        " WHERE a.id = $1::bigint AND f.kind = 'artist' AND EXISTS (SELECT 1 FROM music_move_file o JOIN music_move_album b"
	        " ON b.id = o.move_album_id WHERE o.kind = 'artist' AND o.made AND o.name_to = f.name_to AND b.root_id = a.root_id"
	        " AND b.undo_of IS NULL AND b.state = 'moved')", 1, params, &made, error))
		return NULL;
	for (i = 0; i < axis_db_result_get_n_rows(made); i++)
		made_by_a_run[row_int(made, i, 0)] = TRUE;
	for (i = 0; i < things->len; i++) {
		Thing *t = g_ptr_array_index(things, i);
		const gint in = t->in_from;
		gchar *name = t->name_from;
		const gboolean folder = axis_music_move_kind_is_folder(t->kind);
		const gboolean gone = t->at == AXIS_MUSIC_MOVE_AT_GONE;

		if (!folder && axis_music_move_thing_moves(t) && t->at != AXIS_MUSIC_MOVE_AT_TO)
			t->at = AXIS_MUSIC_MOVE_AT_LOST;
		if (t->at == AXIS_MUSIC_MOVE_AT_LOST && !folder) {
			g_ptr_array_add(left, axis_music_move_path(things, (gint)i, TRUE));
			set_text(&t->note, AXIS_MUSIC_MOVE_STAYS);
		}
		t->in_from = t->in_to;
		t->in_to = in;
		t->name_from = t->name_to;
		t->name_to = name;
		t->empties = folder && (t->made || (t->kind == AXIS_MUSIC_MOVE_ARTIST && made_by_a_run[i]));
		/* (The folder that the album goes back into may be gone too by then, or
		 * another one: axis_music_move_locate() sees to it.) */
		t->made = gone;
		if (t->at != AXIS_MUSIC_MOVE_AT_LOST)
			t->at = gone ? AXIS_MUSIC_MOVE_AT_NONE : AXIS_MUSIC_MOVE_AT_FROM;
		if (gone)
			t->inode = 0;
		t->id = 0;
		t->going = -1;
	}
	return g_steal_pointer(&things);
}

/* Whether the index still has one of the songs that the run renamed for the
 * album @row, wherever it is.  By none, nothing says whose the folder is, and an
 * undo would move files that the run never saw. */
static gboolean
any_song(
	AxisDbConn  *conn,
	gint64       row,
	gboolean    *any,
	GError     **error
){
	g_autoptr(AxisDbResult) found = NULL;
	g_autofree gchar *id = int_text(row);
	const gchar *params[1] = { id };

	if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_move_file f JOIN library_file l ON l.id = f.library_file_id"
	        " AND l.state = 'present' WHERE f.move_album_id = $1::bigint AND f.kind = 'song' LIMIT 1", 1, params, &found, error))
		return FALSE;
	*any = axis_db_result_get_n_rows(found) > 0;
	return TRUE;
}

static gboolean
undo_look_on(
	AxisDbConn         *conn,
	gint64              run,
	gint64              album,
	AxisMusicMoveUndo  *undo,
	GError            **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(AxisDbResult) there = NULL;
	g_autoptr(GChecksum) sum = g_checksum_new(G_CHECKSUM_SHA256);
	g_autofree gchar *run_text = int_text(run);
	g_autofree gchar *album_text = int_text(album);
	const gchar *params[2] = { run_text, album_text };
	guint i;

	axis_music_move_undo_clear(undo);
	undo->albums = g_ptr_array_new_with_free_func(undo_album_free);
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_move_run r WHERE r.id = $1::bigint AND NOT r.undo AND ($2::bigint = 0"
	        " OR EXISTS (SELECT 1 FROM music_move_album WHERE id = $2::bigint AND run_id = r.id))", 2, params, &there, error))
		return FALSE;
	if (axis_db_result_get_n_rows(there) == 0)
		return refuse(error, AXIS_MUSIC_ERROR_NOT_FOUND, "There is no such run.");
	/* The last renamed first.  (One that was renamed again since goes back by
	 * the later one's undo first.) */
	if (!axis_db_conn_exec(conn, "SELECT a.id, t.title, a.folder_from, a.folder_to, EXISTS (SELECT 1 FROM"
	        " music_move_album l WHERE l.album_id = a.album_id AND l.id > a.id AND l.undo_of IS NULL AND l.state = 'moved'"
	        " AND NOT EXISTS (SELECT 1 FROM music_move_album u WHERE u.undo_of = l.id AND u.state = 'moved')), a.album_id"
	        " FROM music_move_album a JOIN music_album m ON m.id = a.album_id JOIN meta_title t ON t.id = m.title_id"
	        " WHERE a.run_id = $1::bigint AND ($2::bigint = 0 OR a.id = $2::bigint) AND a.undo_of IS NULL AND a.state = 'moved'"
	        " AND NOT EXISTS (SELECT 1 FROM music_move_album u WHERE u.undo_of = a.id AND u.state NOT IN ('not_moved',"
	        " 'put_back')) ORDER BY a.ended_at DESC, a.id DESC", 2, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisMusicMoveUndoAlbum *a = g_new0(AxisMusicMoveUndoAlbum, 1);
		AxisMusicReplacing replacing = AXIS_MUSIC_REPLACING_NOT;
		g_autofree gchar *head = NULL;
		gboolean any = FALSE;
		guint k;

		g_ptr_array_add(undo->albums, a);
		a->row = row_int(rows, i, 0);
		a->album = row_int(rows, i, 5);
		a->title = g_strdup(axis_db_result_get_text(rows, i, 1));
		a->folder_from = g_strdup(axis_db_result_get_text(rows, i, 3));
		a->folder_to = g_strdup(axis_db_result_get_text(rows, i, 2));
		a->left = g_ptr_array_new_with_free_func(g_free);
		a->things = turned(conn, a->row, a->left, error);
		if (a->things == NULL) {
			a->things = g_ptr_array_new();
			return FALSE;
		}
		if (row_bool(rows, i, 4))
			a->code = g_strdup("renamed_since");
		if (a->code == NULL && (!axis_music_replacing(conn, a->album, &replacing, error) ||
		    !any_song(conn, a->row, &any, error)))
			return FALSE;
		if (a->code == NULL && (replacing != AXIS_MUSIC_REPLACING_NOT || !any)) {
			a->code = g_strdup(replacing != AXIS_MUSIC_REPLACING_NOT ? AXIS_MUSIC_REPLACING_CODE : "replaced_since");
			/* (The album stays whole: no file of it is one that stays behind.) */
			g_ptr_array_set_size(a->left, 0);
		}
		head = g_strdup_printf("%" G_GINT64_FORMAT "|%s", a->row, a->code != NULL ? a->code : "");
		g_checksum_update(sum, (const guchar *)head, (gssize)strlen(head) + 1);
		for (k = 0; k < a->things->len; k++) {
			const Thing *t = g_ptr_array_index(a->things, k);
			g_autofree gchar *before = axis_music_move_path(a->things, (gint)k, FALSE);
			g_autofree gchar *after = axis_music_move_path(a->things, (gint)k, TRUE);
			g_autofree gchar *line = g_strdup_printf("%d|%d|%d|%" G_GUINT64_FORMAT "|%" G_GINT64_FORMAT "|%" G_GINT64_FORMAT,
				(gint)t->kind, (gint)t->at, t->made, t->inode, t->size, t->mtime_ns);

			g_checksum_update(sum, (const guchar *)line, (gssize)strlen(line) + 1);
			g_checksum_update(sum, (const guchar *)before, (gssize)strlen(before) + 1);
			g_checksum_update(sum, (const guchar *)after, (gssize)strlen(after) + 1);
			if (a->code == NULL && !axis_music_move_kind_is_folder(t->kind) && t->at == AXIS_MUSIC_MOVE_AT_FROM &&
			    strcmp(before, after) != 0)
				undo->files++;
		}
		undo->can += a->code == NULL ? 1 : 0;
	}
	undo->digest = g_strdup(g_checksum_get_string(sum));
	return TRUE;
}

gboolean
axis_music_move_undo_look(
	AxisMusic          *self,
	gint64              run,
	gint64              album,
	AxisMusicMoveUndo  *undo,
	GError            **error
){
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && undo != NULL, FALSE);

	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = undo_look_on(conn, run, album, undo, error);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

static gboolean
undo_confirm_on(
	AxisDbConn   *conn,
	gint64        run,
	gint64        album,
	const gchar  *digest,
	const gchar  *by,
	gint64       *id,
	GError      **error
){
	g_auto(AxisMusicMoveUndo) undo = { 0 };
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *run_text = int_text(run);
	g_autofree gchar *id_text = NULL;
	const gchar *params[4] = { run_text, by };
	guint i;

	if (!axis_music_fix_lock_presses(conn, error) || !no_run(conn, error) || !undo_look_on(conn, run, album, &undo, error))
		return FALSE;
	if (g_strcmp0(undo.digest, digest) != 0)
		return refuse(error, AXIS_MUSIC_ERROR_EXPIRED, "The undo is not the one that the page showed.");
	if (undo.can == 0)
		return refuse(error, AXIS_MUSIC_ERROR_REFUSED, "There is nothing here that can go back.");
	if (!axis_db_conn_exec(conn, "INSERT INTO music_move_run (plan_id, undo, of_run, confirmed_by) SELECT plan_id, true, id,"
	        " left($2, 200) FROM music_move_run WHERE id = $1::bigint RETURNING id", 2, params, &row, error))
		return FALSE;
	*id = row_int(row, 0, 0);
	id_text = int_text(*id);
	for (i = 0; i < undo.albums->len; i++) {
		const AxisMusicMoveUndoAlbum *a = g_ptr_array_index(undo.albums, i);
		g_autoptr(AxisDbResult) made = NULL;
		g_autofree gchar *of = int_text(a->row);
		g_autofree gchar *place = int_text(i);

		if (a->code != NULL)
			continue;
		params[0] = of;
		params[1] = id_text;
		params[2] = place;
		if (!axis_db_conn_exec(conn, "DELETE FROM music_move_album WHERE undo_of = $1::bigint"
		        " AND state IN ('not_moved', 'put_back')", 1, params, NULL, error) ||
		    !axis_db_conn_exec(conn, "INSERT INTO music_move_album (plan_id, run_id, undo_of, album_id, place, state, root_id,"
		        " volume_id, folder_from, folder_to, folder_stays, looked_at) SELECT plan_id, $2::bigint, id, album_id,"
		        " $3::integer, 'planned', root_id, volume_id, folder_to, folder_from, folder_stays, now()"
		        " FROM music_move_album WHERE id = $1::bigint RETURNING id", 3, params, &made, error) ||
		    !axis_music_move_things_store(conn, row_int(made, 0, 0), a->things, error))
			return FALSE;
	}
	return queue_run(conn, 0, 0, error);
}

gboolean
axis_music_move_undo_confirm(
	AxisMusic    *self,
	gint64        run,
	gint64        album,
	const gchar  *digest,
	const gchar  *by,
	gint64       *id,
	GError      **error
){
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && by != NULL && by[0] != '\0' && id != NULL, FALSE);

	*id = 0;
	/* (Whatever "Rename albums" says: it gives a person back what was.) */
	if (axis_storage_is_read_only_mode(self->storage))
		return refuse(error, AXIS_MUSIC_ERROR_REFUSED, "Read-only storage is on, so Axis renames nothing.");
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && undo_confirm_on(conn, run, album, digest, by, id, error) &&
		axis_db_conn_commit(conn, error);
	if (!ok) {
		axis_db_conn_rollback(conn, NULL);
		*id = 0;
	}
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* ── An album in hand ───────────────────────────────────────────── */

static void
hand_clear(Hand *h)
{
	axis_music_fix_writer_close(&h->w);
	g_free(h->root_path);
	g_free(h->by);
	g_free(h->state);
	g_free(h->reason);
	g_free(h->said);
	g_free(h->folder_from);
	g_free(h->folder_to);
	g_clear_pointer(&h->things, g_ptr_array_unref);
	memset(h, 0, sizeof(*h));
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(Hand, hand_clear)

/* The album waits, for @said, and is asked for again in @wait_s.  (What its reason
 * is about stays: that is told in the end.)  %NULL: what it waited for before, if
 * anything, still holds. */
static gboolean
later(
	Run          *run,
	Hand         *h,
	const gchar  *said,
	gint64        wait_s,
	gboolean      count,
	GError      **error
){
	g_autofree gchar *id = int_text(h->row);
	g_autofree gchar *wait = int_text(wait_s);
	const gchar *params[4] = { id, said, wait, count ? "1" : "0" };

	if (count)
		h->tries++;
	return axis_db_pool_exec(run->self->pool, "UPDATE music_move_album SET try_at = now() + $3::bigint * interval '1 second',"
		" waits_for = coalesce(nullif(left($2, 1000), ''), waits_for), tries = tries + $4::integer WHERE id = $1::bigint", 4, params,
		NULL, error);
}

static gboolean
set_state(
	Hand         *h,
	const gchar  *state,
	GError      **error
){
	g_autofree gchar *id = int_text(h->row);
	const gchar *params[4] = { id, state, h->reason, h->said };

	set_text(&h->state, state);
	h->tries = 0;
	return axis_db_conn_exec(h->w.conn, "UPDATE music_move_album SET state = $2, reason = $3, said = left($4, 1000),"
		" waits_for = NULL, tries = 0, try_at = NULL, began_at = coalesce(began_at, now()) WHERE id = $1::bigint", 4, params, NULL,
		error);
}

/* Nothing of the album was touched. */
static gboolean
not_moved(
	Run          *run,
	Hand         *h,
	const gchar  *reason,
	const gchar  *said,
	GError      **error
){
	g_autofree gchar *id = int_text(h->row);
	const gchar *params[3] = { id, reason, said };

	return axis_db_pool_exec(run->self->pool, "UPDATE music_move_album SET state = 'not_moved', reason = $2,"
		" said = left($3, 1000), waits_for = NULL, try_at = NULL, ended_at = now() WHERE id = $1::bigint"
		" AND state = 'planned'", 3, params, NULL, error);
}

/* ── The record ─────────────────────────────────────────────────── */

typedef struct
{
	Hand        *h;
	const gchar *state;	/* that it has after */
} Record;

/* A row of the index that gets another path. */
typedef struct
{
	gchar *id;
	gchar *path;
	gint   thing;	/* the file's, or -1 */
} Moved;

static void
moved_free(gpointer data)
{
	Moved *m = data;

	g_free(m->id);
	g_free(m->path);
	g_free(m);
}

/* The path that the file of the index at @path has now; %NULL when it is not
 * known, or at a temporary name.  *@index: its thing, or -1. */
static gchar *
path_for(
	const Hand  *h,
	gint64       file,
	const gchar *path,
	guint64      inode,
	gint        *index
){
	gint folder = -1;
	gsize best = 0;
	guint after;
	guint i;

	*index = -1;
	for (i = 0; i < h->things->len; i++) {
		const Thing *t = g_ptr_array_index(h->things, i);

		if (t->kind != AXIS_MUSIC_MOVE_SONG && t->kind != AXIS_MUSIC_MOVE_LYRICS)
			continue;
		if (t->library_file > 0 ? t->library_file != file : t->inode != inode)
			continue;
		/* (Another file has the song's name since, which the run does not know: it
		 * is one more file that goes with its folder.) */
		if (axis_music_move_stays(t) && t->inode != inode)
			break;
		*index = (gint)i;
		if (axis_music_move_in_lost(h, (gint)i))
			return NULL;
		return t->at == AXIS_MUSIC_MOVE_AT_FROM || t->at == AXIS_MUSIC_MOVE_AT_TO ? axis_music_move_path_now(h, (gint)i) : NULL;
	}
	/* A file that goes with its folder: the innermost one that it is in, by the
	 * paths before, or after when a scan found it there first. */
	for (after = 0; after < 2 && folder < 0; after++) {
		for (i = 0; i < h->things->len; i++) {
			const Thing *t = g_ptr_array_index(h->things, i);
			g_autofree gchar *at = NULL;
			gsize n;

			if ((t->kind != AXIS_MUSIC_MOVE_ALBUM && t->kind != AXIS_MUSIC_MOVE_DISC) || (t->made && after == 0))
				continue;
			at = axis_music_move_path(h->things, (gint)i, after == 1);
			n = strlen(at);
			if (n > best && strncmp(path, at, n) == 0 && path[n] == '/') {
				folder = (gint)i;
				best = n;
			}
		}
	}
	if (folder < 0 || axis_music_move_in_lost(h, folder) ||
	    ((const Thing *)g_ptr_array_index(h->things, folder))->at == AXIS_MUSIC_MOVE_AT_TEMP ||
	    ((const Thing *)g_ptr_array_index(h->things, folder))->at == AXIS_MUSIC_MOVE_AT_LOST)
		return NULL;
	{
		g_autofree gchar *now = axis_music_move_path_now(h, folder);

		return g_strconcat(now, path + best, NULL);
	}
}

static gboolean
record_files(
	AxisDbConn  *conn,
	Hand        *h,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GPtrArray) moved = g_ptr_array_new_with_free_func(moved_free);
	g_autofree gchar *root = int_text(h->root);
	g_autofree gchar *row = int_text(h->row);
	const gchar *params[4] = { root, h->folder_from, h->folder_to, row };
	guint i;

	if (!axis_db_conn_exec(conn, "SELECT id, rel_path, inode FROM library_file WHERE root_id = $1::bigint"
	        " AND ((rel_path > $2 || '/' AND rel_path < $2 || '0') OR (rel_path > $3 || '/' AND rel_path < $3 || '0')"
	        " OR id IN (SELECT library_file_id FROM music_move_file WHERE move_album_id = $4::bigint)) ORDER BY id FOR UPDATE",
	        4, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		gint thing = -1;
		gchar *to = path_for(h, row_int(rows, i, 0), axis_db_result_get_text(rows, i, 1), (guint64)row_int(rows, i, 2),
			&thing);
		Moved *m;

		if (to == NULL || strcmp(to, axis_db_result_get_text(rows, i, 1)) == 0) {
			g_free(to);
			if (to == NULL || thing < 0)
				continue;
			to = g_strdup(axis_db_result_get_text(rows, i, 1));
		}
		m = g_new0(Moved, 1);
		m->id = g_strdup(axis_db_result_get_text(rows, i, 0));
		m->path = to;
		m->thing = thing;
		g_ptr_array_add(moved, m);
		/* (Two files may have each other's old names, and a path is one row's
		 * at every moment.) */
		params[0] = m->id;
		if (!axis_db_conn_exec(conn, "UPDATE library_file SET rel_path = '.axis-moving/' || id WHERE id = $1::bigint", 1,
		        params, NULL, error))
			return FALSE;
	}
	for (i = 0; i < moved->len; i++) {
		const Moved *m = g_ptr_array_index(moved, i);
		g_autofree gchar *sec = NULL;
		g_autofree gchar *nsec = NULL;
		const gchar *set[6] = { m->id, m->path, axis_library_name_is_invalid(m->path) ? "true" : "false" };
		const gchar *in_way[3] = { root, m->path, m->id };
		struct stat st;

		/* (A rename is a change of the file's own times, which the next scan
		 * would take for a change of the file.) */
		if (m->thing >= 0 && axis_music_move_stat(h, m->thing, &st)) {
			sec = int_text((gint64)st.st_ctim.tv_sec);
			nsec = int_text((gint64)st.st_ctim.tv_nsec);
		}
		set[3] = sec;
		set[4] = nsec;
		/* (A scan before this found the file under its new name, as a new one.
		 * The song's row stays, and that one goes.) */
		if (!axis_db_conn_exec(conn, "DELETE FROM library_file o USING library_file own WHERE o.root_id = $1::bigint"
		        " AND o.path_hash = library_path_hash($2) AND o.rel_path = $2 AND own.id = $3::bigint AND o.id <> own.id"
		        " AND o.inode = own.inode AND NOT EXISTS (SELECT 1 FROM music_file f WHERE f.file_id = o.id)", 3, in_way, NULL,
		        error) ||
		    !axis_db_conn_exec(conn, "UPDATE library_file SET moved_at = now(), rel_path = $2, name_invalid_utf8 = $3::boolean,"
		        " ctime_sec = coalesce($4::bigint, ctime_sec), ctime_nsec = coalesce($5::integer, ctime_nsec)"
		        " WHERE id = $1::bigint", 5, set, NULL, error))
			return FALSE;
	}
	return TRUE;
}

/* The artist's folder that new albums of the artist go into: the one that this
 * album went into, when none is known.  An undo takes that back. */
static gboolean
record_artist(
	AxisDbConn  *conn,
	Hand        *h,
	GError     **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(h->row);
	g_autofree gchar *root = int_text(h->root);
	g_autofree gchar *from = NULL;
	g_autofree gchar *to = NULL;
	const gchar *params[3] = { id, root };
	const gchar *slash = strrchr(h->folder_to, '/');

	if (h->undo)
		return axis_db_conn_exec(conn, "DELETE FROM music_artist_folder f USING music_move_album u, music_move_album o,"
			" music_album a, meta_music_credit c, music_artist m WHERE u.id = $1::bigint AND o.id = u.undo_of AND o.artist_added"
			" AND a.id = u.album_id AND c.title_id = a.title_id AND m.artist_id = c.artist_id AND f.artist_id = m.id"
			" AND f.root_id = $2::bigint AND f.folder = split_part(u.folder_from, '/', 1)", 2, params, NULL, error);
	to = slash != NULL ? g_strndup(h->folder_to, (gsize)(slash - h->folder_to)) : NULL;
	slash = strrchr(h->folder_from, '/');
	from = slash != NULL ? g_strndup(h->folder_from, (gsize)(slash - h->folder_from)) : NULL;
	/* (The column holds one name.) */
	if (to == NULL || g_strcmp0(from, to) == 0 || strchr(to, '/') != NULL || strlen(to) > 255)
		return TRUE;
	params[2] = to;
	if (!axis_db_conn_exec(conn, "INSERT INTO music_artist_folder (artist_id, root_id, folder) SELECT m.id, $2::bigint, $3"
	        " FROM music_move_album x JOIN music_album a ON a.id = x.album_id JOIN music_artist m ON m.artist_id ="
	        " (SELECT c.artist_id FROM meta_music_credit c WHERE c.title_id = a.title_id ORDER BY c.position LIMIT 1)"
	        " WHERE x.id = $1::bigint ON CONFLICT DO NOTHING RETURNING id", 3, params, &row, error))
		return FALSE;
	return axis_db_result_get_n_rows(row) == 0 ||
		axis_db_conn_exec(conn, "UPDATE music_move_album SET artist_added = true WHERE id = $1::bigint", 1, params, NULL,
			error);
}

/* Everything of the album at the names that its files have, in one
 * transaction. */
static gboolean
record_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	const Record *r = data;
	Hand *h = r->h;
	const gboolean whole = strcmp(r->state, "tidying") == 0;
	const gboolean part = strcmp(r->state, "part_moved") == 0;
	g_autofree gchar *row = int_text(h->row);
	g_autofree gchar *root = int_text(h->root);
	g_autofree gchar *album = int_text(h->w.album);
	g_autofree gchar *folder = NULL;
	g_autofree gchar *again = int_text(TEMP_S);
	const gchar *lock[3] = { root, h->folder_from, h->folder_to };
	const gchar *state[5] = { row, r->state, whole ? NULL : h->reason, whole ? NULL : h->said, again };
	const gchar *where[4] = { album, NULL, h->folder_from, h->folder_to };
	g_autoptr(AxisDbResult) recorded = NULL;
	guint i;

	for (i = 0; i < h->things->len && folder == NULL; i++) {
		const Thing *t = g_ptr_array_index(h->things, i);

		if (t->kind == AXIS_MUSIC_MOVE_ALBUM && (t->at == AXIS_MUSIC_MOVE_AT_FROM || t->at == AXIS_MUSIC_MOVE_AT_TO) &&
		    !axis_music_move_in_lost(h, (gint)i))
			folder = axis_music_move_path_now(h, (gint)i);
	}
	/* (Recognition takes them in this order too.) */
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_disk_unit WHERE root_id = $1::bigint AND path IN ($2, $3) ORDER BY id"
	        " FOR UPDATE", 3, lock, NULL, error) ||
	    !axis_db_conn_exec(conn, "SELECT 1 FROM music_album WHERE id = $1::bigint FOR UPDATE", 1, where, NULL, error) ||
	    !record_files(conn, h, error))
		return FALSE;
	where[1] = folder;
	if (folder != NULL &&
	    (!axis_db_conn_exec(conn, "UPDATE music_album SET folder = $2 WHERE id = $1::bigint AND folder IN ($3, $4)", 4, where,
	        NULL, error) ||
	     !axis_music_disk_moved(conn, h->root, strcmp(folder, h->folder_to) == 0 ? h->folder_from : h->folder_to, folder,
	        error)))
		return FALSE;
	if (whole && !record_artist(conn, h, error))
		return FALSE;
	/* (Its history gets one line, at the first record: ended_at is of that.) */
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_move_album WHERE id = $1::bigint AND ended_at IS NOT NULL", 1, &state[0],
	        &recorded, error))
		return FALSE;
	if (axis_db_result_get_n_rows(recorded) == 0 && (whole || part)) {
		g_autofree gchar *label = axis_music_label_of(conn, h->w.title, error);
		g_autofree gchar *from = axis_library_name_display(h->folder_from);
		g_autofree gchar *to = axis_library_name_display(h->folder_to);
		const guint n = axis_music_move_renamed(h);
		g_autofree gchar *text = part ? g_strdup_printf("Axis could not finish the new names, and could not put every old name "
			"back%s%s. The run's page under Music, Album names says which file is where.", h->said != NULL ? ": " : "",
			h->said != NULL ? h->said : "") : strcmp(from, to) != 0 ? g_strdup_printf("%s the folder from %s to %s, "
			"and renamed %u files.", h->undo ? "Moved back" : "Moved", from, to, n) : g_strdup_printf("Renamed %u files in %s.",
			n, from);

		if (label == NULL || !axis_music_store_event(conn, h->w.album, h->w.title, label, h->undo ? "rename_undone" : "renamed",
		        text, h->by, 0, 0, error))
			return FALSE;
	}
	return axis_db_conn_exec(conn, "UPDATE music_move_album SET state = $2, reason = $3, said = left($4, 1000),"
		" waits_for = NULL, tries = 0,"
		" try_at = CASE WHEN $2 = 'part_moved' THEN now() + $5::bigint * interval '1 second' END,"
		" ended_at = CASE $2 WHEN 'tidying' THEN NULL WHEN 'part_moved' THEN coalesce(ended_at, now()) ELSE now() END"
		" WHERE id = $1::bigint", 5, state, NULL, error);
}

/* Everything that was moved is on its disk, as far as the disk says. */
static gboolean
flush_disk(const Hand *h)
{
	const AxisMusicFixHooks *hooks = h->w.self->fix_hooks;

	if (hooks != NULL && hooks->flush_disk != NULL && hooks->flush_disk(hooks->read_data) != 0)
		return FALSE;
	return syncfs(axis_volume_guard_get_fd(h->w.guard)) == 0;
}

/* The media servers are told of the album's folder, and of the nearest folder
 * above its old one that is there still (never the library folder). */
static void
tell(const Hand *h)
{
	g_autoptr(AxisVolumeInfo) info = axis_storage_get_volume(h->w.self->storage, h->w.volume);
	g_autofree gchar *above = strcmp(h->folder_from, h->folder_to) != 0 ? g_strdup(h->folder_from) : NULL;
	guint i;

	for (i = 0; info != NULL && i < 2; i++) {
		g_autoptr(GError) local = NULL;
		g_autoptr(GString) bytes = NULL;
		g_autofree gchar *folder = NULL;

		if (i == 1) {
			gboolean there = FALSE;

			while (above != NULL && !there) {
				gchar *slash = strrchr(above, '/');
				g_autoptr(GString) name = NULL;
				g_autofree gchar *whole = NULL;
				gint fd;

				if (slash == NULL)
					return;
				*slash = '\0';
				if (!axis_library_name_decode(above, &name))
					return;
				whole = g_strconcat(h->root_path, h->root_path[0] != '\0' ? "/" : "", name->str, NULL);
				fd = h->w.guard != NULL ? axis_volume_guard_open_dir(h->w.guard, whole, NULL) : -1;
				there = fd >= 0;
				if (there)
					close(fd);
			}
			if (above == NULL)
				return;
		}
		if (!axis_library_name_decode(i == 0 ? h->folder_to : above, &bytes))
			return;
		folder = g_build_filename(info->path, h->root_path, bytes->str, NULL);
		if (!axis_compat_notify_record(h->w.self->pool, h->w.self->settings, folder, i == 0 &&
		        strcmp(h->folder_from, h->folder_to) != 0 ? AXIS_COMPAT_CHANGE_CREATED : AXIS_COMPAT_CHANGE_MODIFIED, &local))
			g_warning("music: the media servers could not be told which folder changed (they find it when they scan): %s",
				local != NULL ? local->message : "unknown");
	}
}

/* ── Its end ────────────────────────────────────────────────────── */

/* The disk is away, or it is there and refuses a folder.  An album in hand holds
 * the run and the album's imports, so that after a person's stop, or when its
 * run is over, it is let go of at last, where it is: renamed, when every new name
 * is recorded.  Axis looks for it after that too.  What the disk refused so often
 * while it was there holds nothing up any more (AXIS_LIBRARY_RENAMES_LOST). */
static gboolean
disk_wait(
	Run     *run,
	Hand    *h,
	GError **error
){
	const gboolean in_hand = strcmp(h->state, "planned") != 0 && strcmp(h->state, "part_moved") != 0;
	const gboolean may = !axis_storage_is_read_only_mode(run->self->storage);
	const gboolean ends = in_hand && run->over && may;
	const gboolean refuses = may && h->w.guard != NULL && axis_volume_guard_check(h->w.guard, NULL);
	const gboolean counts = ends || (!in_hand && refuses && strcmp(h->state, "part_moved") == 0 && h->tries < TRIES);
	g_autofree gchar *said = g_strdup(h->said != NULL ? h->said : "Its disk is not there.");

	if (ends && h->tries + 1 >= TRIES) {
		g_autofree gchar *id = int_text(h->row);
		g_autofree gchar *wait = int_text(TEMP_S);
		const gchar *params[4] = { id, said, wait, refuses ? G_STRINGIFY(AXIS_LIBRARY_RENAMES_TRIES) : "0" };

		if (strcmp(h->state, "tidying") == 0) {
			/* (Only folders that hold nothing may be left.) */
			tell(h);
			return axis_db_pool_exec(run->self->pool, "UPDATE music_move_album SET state = 'moved', reason = NULL, said = NULL,"
				" waits_for = NULL, tries = 0, try_at = NULL, ended_at = now() WHERE id = $1::bigint", 1, params, NULL, error);
		}
		return axis_db_pool_exec(run->self->pool, "UPDATE music_move_album SET state = 'part_moved', tries = $4::integer,"
			" reason = CASE state WHEN 'putting_back' THEN reason ELSE 'not_reached' END, said = CASE state WHEN 'putting_back'"
			" THEN said END, waits_for = left($2, 1000), try_at = now() + $3::bigint * interval '1 second'"
			" WHERE id = $1::bigint",
			4, params, NULL, error);
	}
	return later(run, h, said, strcmp(h->state, "part_moved") == 0 && !counts ? TEMP_S : AGAIN_S, counts, error);
}

static gboolean
tidy(
	Run     *run,
	Hand    *h,
	GError **error
){
	g_autofree gchar *id = int_text(h->row);
	const gchar *params[1] = { id };
	const AxisMusicMoveEnd end = axis_music_move_tidy(h, error);

	if (end == AXIS_MUSIC_MOVE_END_FAILED)
		return FALSE;
	if (end == AXIS_MUSIC_MOVE_END_DISK)
		return disk_wait(run, h, error);
	tell(h);
	return axis_music_fix_point(run->self, "told", error) && axis_db_conn_exec(h->w.conn, "UPDATE music_move_album SET"
		" state = 'moved', reason = NULL, said = NULL, waits_for = NULL, tries = 0, try_at = NULL, ended_at = now()"
		" WHERE id = $1::bigint", 1,
		params, NULL, error);
}

/* The record of what the album came to: by where each file is. */
static gboolean
settle(
	Run          *run,
	Hand         *h,
	const gchar  *state,
	GError      **error
){
	Record r = { h, state };

	if (!axis_music_fix_point(run->self, "before-record", error))
		return FALSE;
	if (!flush_disk(h)) {
		set_text(&h->said, "Its disk did not confirm the new names.");
		return disk_wait(run, h, error);
	}
	if (!axis_db_conn_transact(h->w.conn, "recording an album's new names", record_work, &r, error))
		return FALSE;
	set_text(&h->state, state);
	return axis_music_fix_point(run->self, "recorded", error);
}

static gboolean
is_whole_back(const Hand *h)
{
	guint i;

	for (i = 0; i < h->things->len; i++) {
		const Thing *t = g_ptr_array_index(h->things, i);

		if (axis_music_move_stays(t))
			continue;
		if (t->at == AXIS_MUSIC_MOVE_AT_LOST || t->at == AXIS_MUSIC_MOVE_AT_TEMP ||
		    (t->at == AXIS_MUSIC_MOVE_AT_TO && axis_music_move_thing_moves(t)))
			return FALSE;
	}
	return TRUE;
}

/* Every thing that moves has its new name. */
static gboolean
is_whole_there(const Hand *h)
{
	guint i;

	for (i = 0; i < h->things->len; i++) {
		const Thing *t = g_ptr_array_index(h->things, i);

		if (!axis_music_move_stays(t) && axis_music_move_thing_moves(t) && t->at != AXIS_MUSIC_MOVE_AT_TO)
			return FALSE;
	}
	return TRUE;
}

/* Every move taken back, or as many as can be. */
static gboolean
put_back(
	Run     *run,
	Hand    *h,
	GError **error
){
	g_autofree gchar *reason = g_strdup(h->reason);
	g_autofree gchar *said = g_strdup(h->said);
	AxisMusicMoveEnd end;
	gboolean folder_lost = FALSE;
	guint lost = 0;
	guint left = 0;

	/* (The last move may have been made or not: the disk says.) */
	end = axis_music_move_locate(h, &lost, &folder_lost, error);
	if (end == AXIS_MUSIC_MOVE_END_DONE && !folder_lost)
		end = axis_music_move_back(h, error);
	if (end == AXIS_MUSIC_MOVE_END_REFUSED && !folder_lost)
		end = axis_music_move_from_temp(h, &left, error);
	if (end == AXIS_MUSIC_MOVE_END_FAILED)
		return FALSE;
	if (end == AXIS_MUSIC_MOVE_END_DISK)
		return disk_wait(run, h, error);
	/* (A folder that is gone is what a person has to know, whatever came first;
	 * and once it is back, what is in the way now.) */
	if (!folder_lost && (g_strcmp0(reason, "folder_lost") != 0 || is_whole_back(h))) {
		set_text(&h->reason, reason);
		set_text(&h->said, said);
	}
	return settle(run, h, is_whole_back(h) ? "put_back" : "part_moved", error);
}

static gboolean
begin_back(
	Run          *run,
	Hand         *h,
	const gchar  *reason,
	const gchar  *said,
	GError      **error
){
	g_autofree gchar *why = g_strdup(reason);
	g_autofree gchar *text = g_strdup(said);

	set_text(&h->reason, why);
	set_text(&h->said, text);
	return set_state(h, "putting_back", error) && axis_music_fix_point(run->self, "going-back", error) &&
		put_back(run, h, error);
}

static gboolean
go_forward(
	Run     *run,
	Hand    *h,
	GError **error
){
	AxisMusicMoveEnd end = axis_music_move_forward(h, error);
	g_autofree gchar *id = int_text(h->row);
	const gchar *params[1] = { id };
	gboolean folder_lost = FALSE;
	guint lost = 0;

	/* (Nothing is said to be renamed that is not at its new name on the
	 * disk.) */
	if (end == AXIS_MUSIC_MOVE_END_DONE)
		end = axis_music_move_locate(h, &lost, &folder_lost, error);
	if (end == AXIS_MUSIC_MOVE_END_DONE && (lost > 0 || !is_whole_there(h))) {
		if (lost == 0) {
			set_text(&h->reason, "rename_failed");
			set_text(&h->said, NULL);
		}
		end = AXIS_MUSIC_MOVE_END_REFUSED;
	}
	switch (end) {
	case AXIS_MUSIC_MOVE_END_FAILED:
		return FALSE;
	case AXIS_MUSIC_MOVE_END_DISK:
		return disk_wait(run, h, error);
	case AXIS_MUSIC_MOVE_END_REFUSED:
		return begin_back(run, h, h->reason, h->said, error);
	default:
		break;
	}
	/* (Counted before it is tried, since it may end the job.) */
	if (h->tries >= TRIES)
		return begin_back(run, h, "not_recorded", NULL, error);
	return axis_db_conn_exec(h->w.conn, "UPDATE music_move_album SET tries = tries + 1 WHERE id = $1::bigint", 1, params,
			NULL, error) && settle(run, h, "tidying", error) && (strcmp(h->state, "tidying") != 0 || tidy(run, h, error));
}

/* ── One album ──────────────────────────────────────────────────── */

/* Its locks, its disk and its things.  *@had: %FALSE when it waits (noted). */
static gboolean
take(
	Run       *run,
	Hand      *h,
	gboolean  *had,
	GError   **error
){
	g_autofree gchar *said = NULL;
	const gchar *busy = NULL;

	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(h->row);
	const gchar *params[1] = { id };

	*had = FALSE;
	h->w.self = run->self;
	h->w.cancellable = run->cancellable;
	if (h->root == 0 || h->w.volume == 0) {
		set_text(&h->said, "Its library folder is not one of Axis's now.");
		if (strcmp(h->state, "planned") == 0)
			return not_moved(run, h, "not_reached", h->said, error);
		/* (Nothing leads to its files any more, and its rows say where they
		 * were.) */
		return axis_db_pool_exec(run->self->pool, "UPDATE music_move_album SET state = 'part_moved', reason = 'root_removed',"
			" waits_for = NULL, try_at = NULL, ended_at = coalesce(ended_at, now()) WHERE id = $1::bigint AND state <> 'planned'",
			1, params, NULL, error);
	}
	if (!axis_music_fix_writer_open(&h->w, &busy, &said, error))
		return FALSE;
	if (busy != NULL) {
		set_text(&h->said, said);
		/* (An album in part that waits for no disk has nothing to be put back
		 * for after a scan.) */
		return g_strcmp0(busy, "disk") == 0 ? disk_wait(run, h, error) : later(run, h, strcmp(h->state, "part_moved") == 0 ?
			NULL : said, AGAIN_S, FALSE, error);
	}
	/* (Another job may have had the album until now: what it is at is read again
	 * once it is this one's.) */
	if (!axis_music_fix_point(run->self, "claimed", error) || !axis_db_conn_exec(h->w.conn, "SELECT state, reason, said, tries"
	        " FROM music_move_album WHERE id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0 || g_strcmp0(axis_db_result_get_text(row, 0, 0), h->state) != 0)
		return TRUE;
	set_text(&h->reason, axis_db_result_get_text(row, 0, 1));
	set_text(&h->said, axis_db_result_get_text(row, 0, 2));
	h->tries = (gint)row_int(row, 0, 3);
	h->things = axis_music_move_things_load(h->w.conn, h->row, error);
	*had = h->things != NULL;
	return *had;
}

/* What the album waits for of Fix tags, or %NULL: tags that a person said yes to
 * go first, or their undo, and then what the media servers are told of them. */
static gboolean
tags_first(
	Hand         *h,
	const gchar **said,
	gint64       *wait_s,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(GString) bytes = NULL;
	g_autofree gchar *album = int_text(h->w.album);
	g_autofree gchar *folder = NULL;
	const gchar *params[1] = { album };
	gboolean waits = FALSE;

	if (!axis_db_conn_exec(h->w.conn, "SELECT 1 FROM music_tag_album a LEFT JOIN music_tag_run r ON r.id = a.run_id"
	        " LEFT JOIN music_tag_undo u ON u.id = a.undo_id WHERE a.album_id = $1::bigint AND ((a.state = 'planned'"
	        "  AND r.state IN ('waiting', 'running')) OR (a.undo_over IS NULL AND u.state IN ('waiting', 'running'))) LIMIT 1", 1,
	        params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) > 0) {
		*said = "A run of Fix tags has this album to do first.";
		*wait_s = AGAIN_S;
		return TRUE;
	}
	if (!axis_library_name_decode(h->folder_from, &bytes))
		return TRUE;
	folder = g_build_filename(h->root_path, bytes->str, NULL);
	if (!axis_music_fix_notice_waits(&h->w, folder, &waits, error))
		return FALSE;
	if (waits) {
		*said = "The media servers are told of the last change in its folder first.";
		*wait_s = NOTICE_S;
	}
	return TRUE;
}

/* The album is this run's, from here to its end: under the album's lock, which
 * an import, a comparison, a removal and a run of Fix tags take too, and the
 * run's, which Stop takes. */
static gboolean
begin(
	Run          *run,
	Hand         *h,
	gboolean     *begun,
	const gchar **waits,
	gint64       *wait_s,
	GError      **error
){
	g_autoptr(AxisDbResult) active = NULL;
	g_autoptr(AxisDbResult) import = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	AxisMusicReplacing replacing = AXIS_MUSIC_REPLACING_NOT;
	g_autofree gchar *id = int_text(h->row);
	g_autofree gchar *run_text = int_text(run->id);
	g_autofree gchar *album = int_text(h->w.album);
	const gchar *params[1] = { run_text };
	const gchar *album_params[1] = { album };
	const gchar *row_params[1] = { id };
	gboolean writes = FALSE;
	gboolean ok;

	*begun = FALSE;
	*waits = NULL;
	*wait_s = AGAIN_S;
	ok = axis_db_conn_begin(h->w.conn, error) && axis_db_conn_exec(h->w.conn, "SELECT 1 FROM music_move_run WHERE id ="
		" $1::bigint AND state = 'active' AND NOT stop_asked FOR SHARE", 1, params, &active, error);
	if (ok && (axis_db_result_get_n_rows(active) == 0 || (!run->undo && !axis_music_move_may(run->self, NULL)) ||
	           axis_storage_is_read_only_mode(run->self->storage))) {
		axis_db_conn_rollback(h->w.conn, NULL);
		return TRUE;
	}
	ok = ok && axis_music_fix_album_written(h->w.conn, h->w.album, &writes, error) &&
		axis_db_conn_exec(h->w.conn, "SELECT 1 FROM import WHERE module = '" AXIS_MUSIC_MODULE_ID "' AND owner_id = $1::bigint"
			" AND state = 'running'", 1, album_params, &import, error) &&
		axis_music_replacing(h->w.conn, h->w.album, &replacing, error);
	if (ok && replacing != AXIS_MUSIC_REPLACING_NOT)
		/* (Confirmed since check() asked, which says what comes of it.) */
		*waits = AXIS_MUSIC_REPLACING_WAITS;
	else if (ok && (writes || axis_db_result_get_n_rows(import) > 0))
		*waits = "Another action works on its files.";
	else
		ok = ok && tags_first(h, waits, wait_s, error);
	if (ok && *waits == NULL) {
		ok = axis_db_conn_exec(h->w.conn, "UPDATE music_move_album SET state = 'moving', reason = NULL, said = NULL,"
			" waits_for = NULL, tries = 0, try_at = NULL, began_at = now() WHERE id = $1::bigint AND state = 'planned'"
			" RETURNING id", 1, row_params, &row,
			error);
		*begun = ok && axis_db_result_get_n_rows(row) == 1;
	}
	ok = ok && axis_db_conn_commit(h->w.conn, error);
	if (!ok) {
		axis_db_conn_rollback(h->w.conn, NULL);
		*begun = FALSE;
		return FALSE;
	}
	if (*begun) {
		set_text(&h->state, "moving");
		h->tries = 0;
	}
	return TRUE;
}

static guint
lost_folders(const Hand *h)
{
	guint n = 0;
	guint i;

	for (i = 0; i < h->things->len; i++) {
		const Thing *t = g_ptr_array_index(h->things, i);

		n += axis_music_move_kind_is_folder(t->kind) && t->at == AXIS_MUSIC_MOVE_AT_LOST ? 1 : 0;
	}
	return n;
}

/* Whether the index still has one of the songs of the undo @h as it was
 * confirmed. */
static gboolean
songs_known(
	Hand      *h,
	gboolean  *known,
	GError   **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(h->row);
	const gchar *params[1] = { id };

	if (!axis_db_conn_exec(h->w.conn, "SELECT 1 FROM music_move_file f JOIN library_file l ON l.id = f.library_file_id"
	        " AND l.state = 'present' AND l.inode = f.inode WHERE f.move_album_id = $1::bigint AND f.kind = 'song' LIMIT 1", 1,
	        params, &row, error))
		return FALSE;
	*known = axis_db_result_get_n_rows(row) > 0;
	return TRUE;
}

/* The checks of an album that is not begun, on its disk as it is now.  *@ready:
 * %FALSE when it is left (noted). */
static gboolean
check(
	Run       *run,
	Hand      *h,
	gboolean  *ready,
	GError   **error
){
	g_autoptr(AxisMusicMoveLook) look = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(h->row);
	const gchar *params[1] = { id };
	AxisMusicNaming naming = AXIS_MUSIC_NAMING_ALBUM_YEAR;
	AxisMusicReplacing replacing = AXIS_MUSIC_REPLACING_NOT;
	guint i;

	*ready = FALSE;
	/* (Neither way while the album is replaced in part: the rest of its new files
	 * go where the confirmation said.  One that waits for a person can do so for
	 * days, and does not hold the run.) */
	if (!axis_music_replacing(h->w.conn, h->w.album, &replacing, error))
		return FALSE;
	if (replacing == AXIS_MUSIC_REPLACING_GOES_ON)
		return later(run, h, AXIS_MUSIC_REPLACING_WAITS, AGAIN_S, FALSE, error);
	if (replacing == AXIS_MUSIC_REPLACING_STANDS)
		return not_moved(run, h, AXIS_MUSIC_REPLACING_CODE, NULL, error);
	if (run->undo) {
		gboolean folder_lost = FALSE;
		gboolean known = FALSE;
		guint lost = 0;

		/* (Its songs may have been replaced since the confirmation.) */
		if (!songs_known(h, &known, error))
			return FALSE;
		if (!known)
			return not_moved(run, h, "replaced_since", NULL, error);
		switch (axis_music_move_locate(h, &lost, &folder_lost, error)) {
		case AXIS_MUSIC_MOVE_END_FAILED:
			return FALSE;
		case AXIS_MUSIC_MOVE_END_DISK:
			return disk_wait(run, h, error);
		default:
			break;
		}
		if (folder_lost || (lost > 0 && lost_folders(h) > 0))
			return not_moved(run, h, h->reason, h->said, error);
		/* (A file that went since the confirmation stays wherever it is, as
		 * those do that its page listed.) */
		if (lost > 0) {
			if (!axis_db_conn_exec(h->w.conn, "UPDATE music_move_file SET note = '" AXIS_MUSIC_MOVE_STAYS "', going = NULL"
			        " WHERE move_album_id = $1::bigint AND at_name = 'lost'", 1, params, NULL, error))
				return FALSE;
			for (i = 0; i < h->things->len; i++) {
				Thing *t = g_ptr_array_index(h->things, i);

				if (t->at == AXIS_MUSIC_MOVE_AT_LOST)
					set_text(&t->note, AXIS_MUSIC_MOVE_STAYS);
			}
			set_text(&h->reason, NULL);
			set_text(&h->said, NULL);
		}
		*ready = TRUE;
		return TRUE;
	}
	if (!axis_db_conn_exec(h->w.conn, "SELECT p.naming FROM music_move_album a JOIN music_move_plan p ON p.id = a.plan_id"
	        " WHERE a.id = $1::bigint", 1, params, &row, error))
		return FALSE;
	for (i = 0; i < AXIS_MUSIC_N_NAMINGS; i++) {
		if (g_strcmp0(axis_db_result_get_text(row, 0, 0), axis_music_naming_value((AxisMusicNaming)i)) == 0)
			naming = (AxisMusicNaming)i;
	}
	look = axis_music_move_look(run->self, h->w.conn, h->w.guard, h->w.album, naming, error);
	if (look == NULL)
		return FALSE;
	/* (Those two end by themselves.) */
	if (g_strcmp0(look->reason, AXIS_MUSIC_REPLACING_CODE) == 0)
		return later(run, h, AXIS_MUSIC_REPLACING_WAITS, AGAIN_S, FALSE, error);
	if (g_strcmp0(look->reason, "import_running") == 0 || g_strcmp0(look->reason, "converting") == 0)
		return later(run, h, look->reason[0] == 'i' ? "An import of the album is running." : "A song of it is being converted.", AGAIN_S, FALSE, error);
	if (look->reason != NULL)
		return not_moved(run, h, look->reason, look->said, error);
	if (look->same || look->root != h->root || g_strcmp0(look->folder_from, h->folder_from) != 0 ||
	    g_strcmp0(look->folder_to, h->folder_to) != 0 || !axis_music_move_things_same(h->things, look->things))
		return not_moved(run, h, "changed_since_plan", NULL, error);
	*ready = TRUE;
	return TRUE;
}

/* Nothing of an album in part is another way than at the last look. */
static gboolean
as_it_was(
	Run     *run,
	Hand    *h,
	GError **error
){
	g_autofree gchar *id = int_text(h->row);
	g_autofree gchar *wait = int_text(TEMP_S);
	const gchar *params[2] = { id, wait };

	return axis_db_pool_exec(run->self->pool, "UPDATE music_move_album SET waits_for = NULL, tries = 0,"
		" try_at = now() + $2::bigint * interval '1 second' WHERE id = $1::bigint", 2, params, NULL, error);
}

/* The hourly look at an album in part.  When something of it is another way than
 * the rows say, or a name is free, every old name is given back as far as it can
 * be; that is stored in one transaction with what was found, so that a crash
 * between the two forgets neither. */
static gboolean
look_again(
	Run      *run,
	Hand     *h,
	gboolean  waited,
	GError  **error
){
	g_autofree gchar *reason = g_strdup(h->reason);
	g_autofree gchar *said = g_strdup(h->said);
	g_autofree AxisMusicMoveAt *was = g_new0(AxisMusicMoveAt, h->things->len + 1);
	g_autofree guint64 *inodes = g_new0(guint64, h->things->len + 1);
	gboolean changed = FALSE;
	gboolean folder_lost = FALSE;
	AxisMusicMoveEnd end;
	guint lost = 0;
	guint i;

	for (i = 0; i < h->things->len; i++) {
		was[i] = ((const Thing *)g_ptr_array_index(h->things, i))->at;
		inodes[i] = ((const Thing *)g_ptr_array_index(h->things, i))->inode;
	}
	if (!axis_db_conn_begin(h->w.conn, error))
		return FALSE;
	end = axis_music_move_locate(h, &lost, &folder_lost, error);
	if (end == AXIS_MUSIC_MOVE_END_FAILED || end == AXIS_MUSIC_MOVE_END_DISK) {
		axis_db_conn_rollback(h->w.conn, NULL);
		return end == AXIS_MUSIC_MOVE_END_DISK && disk_wait(run, h, error);
	}
	for (i = 0; i < h->things->len; i++) {
		const Thing *t = g_ptr_array_index(h->things, i);

		changed = changed || t->at != was[i] || t->inode != inodes[i];
	}
	if (!folder_lost && (waited || changed || axis_music_move_can_name(h))) {
		const gboolean stopped = g_strcmp0(reason, "not_reached") == 0;

		set_text(&h->reason, stopped ? "stopped" : reason);
		set_text(&h->said, stopped ? NULL : said);
		if (!set_state(h, "putting_back", error) || !axis_db_conn_commit(h->w.conn, error)) {
			axis_db_conn_rollback(h->w.conn, NULL);
			return FALSE;
		}
		return axis_music_fix_point(run->self, "going-back", error) && put_back(run, h, error);
	}
	if (!axis_db_conn_commit(h->w.conn, error)) {
		axis_db_conn_rollback(h->w.conn, NULL);
		return FALSE;
	}
	return folder_lost && (changed || g_strcmp0(reason, h->reason) != 0) ? settle(run, h, "part_moved", error) :
		as_it_was(run, h, error);
}

static gboolean
one_album(
	Run          *run,
	AxisDbResult *rows,
	GError      **error
){
	g_auto(Hand) h = { 0 };
	gboolean folder_lost = FALSE;
	gboolean had = FALSE;
	gboolean begun = FALSE;
	const gchar *waits = NULL;
	gint64 wait_s = 0;
	guint lost = 0;

	h.row = row_int(rows, 0, 0);
	h.w.album = row_int(rows, 0, 1);
	h.w.title = row_int(rows, 0, 2);
	h.state = g_strdup(axis_db_result_get_text(rows, 0, 3));
	h.reason = g_strdup(axis_db_result_get_text(rows, 0, 4));
	h.said = g_strdup(axis_db_result_get_text(rows, 0, 5));
	h.tries = (gint)row_int(rows, 0, 6);
	h.root = row_int(rows, 0, 7);
	h.root_path = g_strdup(axis_db_result_get_text(rows, 0, 8));
	h.w.volume = row_int(rows, 0, 9);
	h.folder_from = g_strdup(axis_db_result_get_text(rows, 0, 10));
	h.folder_to = g_strdup(axis_db_result_get_text(rows, 0, 11));
	h.undo = row_bool(rows, 0, 12);
	h.by = g_strdup(axis_db_result_get_text(rows, 0, 13));
	run->over = row_bool(rows, 0, 15);
	if (!take(run, &h, &had, error))
		return FALSE;
	if (!had)
		return TRUE;
	if (strcmp(h.state, "tidying") == 0)
		return tidy(run, &h, error);
	if (strcmp(h.state, "putting_back") == 0)
		return put_back(run, &h, error);
	if (strcmp(h.state, "moving") == 0) {
		/* What a crash, or an end of the job, left. */
		switch (axis_music_move_locate(&h, &lost, &folder_lost, error)) {
		case AXIS_MUSIC_MOVE_END_FAILED:
			return FALSE;
		case AXIS_MUSIC_MOVE_END_DISK:
			return disk_wait(run, &h, error);
		default:
			break;
		}
		if (lost > 0)
			return begin_back(run, &h, h.reason, h.said, error);
		if (!h.undo && !axis_music_move_on(run->self))
			return begin_back(run, &h, "switched_off", NULL, error);
		return go_forward(run, &h, error);
	}
	if (strcmp(h.state, "part_moved") == 0)
		return look_again(run, &h, row_bool(rows, 0, 14), error);
	if (!check(run, &h, &had, error))
		return FALSE;
	if (!had)
		return TRUE;
	if (!axis_music_fix_point(run->self, "checked", error) || !begin(run, &h, &begun, &waits, &wait_s, error))
		return FALSE;
	if (waits != NULL)
		return later(run, &h, waits, wait_s, FALSE, error);
	if (!begun)
		return TRUE;
	return axis_music_fix_point(run->self, "begun", error) && go_forward(run, &h, error);
}

/* ── The job ────────────────────────────────────────────────────── */

#define ALBUM_COLUMNS "a.id, a.album_id, m.title_id, a.state, a.reason, a.said, a.tries, coalesce(r.id, 0), r.rel_path," \
	" coalesce(r.volume_id, 0), a.folder_from, a.folder_to, a.undo_of IS NOT NULL, u.confirmed_by," \
	" a.waits_for IS NOT NULL, u.state <> 'active' OR u.stop_asked"
#define ALBUM_TABLES " FROM music_move_album a JOIN music_album m ON m.id = a.album_id JOIN music_move_run u" \
	" ON u.id = a.run_id LEFT JOIN library_root r ON r.id = a.root_id"

/* In hand: moves were made, or may have been, that no record has; or a file is
 * at a temporary name. */
#define HAND AXIS_LIBRARY_RENAMES_OPEN
#define DUE  "(a.try_at IS NULL OR a.try_at <= now())"

static gboolean
load_run(
	Run     *run,
	GError **error
){
	g_autoptr(AxisDbResult) row = NULL;

	if (!axis_db_pool_exec(run->self->pool, "SELECT id, undo, stop_asked FROM music_move_run WHERE state = 'active'", 0, NULL,
	        &row, error))
		return FALSE;
	run->id = axis_db_result_get_n_rows(row) > 0 ? row_int(row, 0, 0) : 0;
	run->undo = run->id != 0 && row_bool(row, 0, 1);
	run->stop = run->id != 0 && row_bool(row, 0, 2);
	return TRUE;
}

static gboolean
end_run(
	Run          *run,
	const gchar  *state,
	GError      **error
){
	g_autofree gchar *id = int_text(run->id);
	const gchar *params[2] = { id, state };
	AxisDbConn *conn = axis_db_pool_acquire(run->self->pool, error);
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	/* (The albums that a run did not come to can be confirmed again; those of
	 * an undo have no other meaning than it.) */
	ok = axis_db_conn_begin(conn, error) && axis_music_fix_lock_presses(conn, error) &&
		axis_db_conn_exec(conn, "UPDATE music_move_run SET state = $2, stop_asked = stop_asked OR $2 = 'stopped',"
			" ended_at = now(), waits_for = NULL, wait_until = NULL WHERE id = $1::bigint AND state = 'active'", 2, params, NULL,
			error) &&
		axis_db_conn_exec(conn, "DELETE FROM music_move_album WHERE run_id = $1::bigint AND state = 'planned' AND undo_of IS NOT"
			" NULL", 1, params, NULL, error) &&
		axis_db_conn_exec(conn, "UPDATE music_move_album SET run_id = NULL, said = NULL, waits_for = NULL, tries = 0,"
			" try_at = NULL"
			" WHERE run_id = $1::bigint AND state = 'planned'", 1, params, NULL, error) && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(run->self->pool, conn);
	return ok;
}

/* The job ends, and is queued again when the first of what waits is due. */
static gboolean
come_again(
	Run          *run,
	guint         turn,
	const gchar  *why,
	gint64        wait_s,
	GError      **error
){
	g_autofree gchar *id = int_text(run->id);
	g_autofree gchar *wait = int_text(wait_s);
	const gchar *params[3] = { id, why, wait };
	AxisDbConn *conn = axis_db_pool_acquire(run->self->pool, error);
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && axis_db_conn_exec(conn, "UPDATE music_move_run SET"
			" waits_for = coalesce(left($2, 1000), waits_for),"
			" wait_until = now() + $3::bigint * interval '1 second' WHERE id = $1::bigint AND state = 'active'", 3, params, NULL,
			error) && queue_run(conn, turn == 0 ? 1 : 0, wait_s * 1000, error) && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(run->self->pool, conn);
	return ok;
}

static void
progress(Run *run)
{
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(run->id);
	g_autofree gchar *text = NULL;
	const gchar *params[1] = { id };
	gint64 all;
	gint64 done;

	if (run->context == NULL || run->id == 0 || !axis_db_pool_exec(run->self->pool, "SELECT count(*), count(*) FILTER"
	    " (WHERE state NOT IN ('planned', 'moving', 'putting_back', 'tidying')) FROM music_move_album WHERE run_id ="
	    " $1::bigint", 1, params, &row, NULL))
		return;
	all = row_int(row, 0, 0);
	done = row_int(row, 0, 1);
	text = g_strdup_printf("%s: album %" G_GINT64_FORMAT " of %" G_GINT64_FORMAT, run->undo ? "Putting old names back" :
		"Renaming albums", MIN(done + 1, all), all);
	axis_job_context_set_progress(run->context, all > 0 ? (gdouble)done / (gdouble)all : 0, text);
}

static gboolean
go(
	Run     *run,
	guint    turn,
	GError **error
){
	for (;;) {
		g_autoptr(AxisDbResult) next = NULL;
		g_autoptr(AxisDbResult) waits = NULL;
		g_autofree gchar *id = NULL;
		const gchar *params[1];

		if (g_cancellable_set_error_if_cancelled(run->cancellable, error) || !load_run(run, error))
			return FALSE;
		progress(run);
		/* What is in hand first, whoever's it is and whatever the setting
		 * says. */
		if (!axis_db_pool_exec(run->self->pool, "SELECT " ALBUM_COLUMNS ALBUM_TABLES " WHERE " HAND " AND " DUE
		        " ORDER BY a.state = 'part_moved', a.id LIMIT 1", 0, NULL, &next, error))
			return FALSE;
		if (axis_db_result_get_n_rows(next) > 0) {
			if (!one_album(run, next, error))
				return FALSE;
			continue;
		}
		if (run->id == 0)
			return TRUE;
		id = int_text(run->id);
		params[0] = id;
		if (!axis_db_pool_exec(run->self->pool, "SELECT count(*) FILTER (WHERE a.state IN ('moving', 'putting_back', 'tidying')),"
		        " greatest(ceil(extract(epoch FROM min(a.try_at) FILTER (WHERE a.state <> 'part_moved') - now())), 1)::bigint,"
		        " (array_agg(a.waits_for ORDER BY a.try_at) FILTER (WHERE a.try_at IS NOT NULL AND a.state <> 'part_moved'))[1]"
		        " FROM music_move_album a WHERE a.run_id = $1::bigint AND a.state IN ('planned', 'moving', 'putting_back',"
		        " 'tidying')", 1, params, &waits, error))
			return FALSE;
		if (row_int(waits, 0, 0) > 0)
			return come_again(run, turn, axis_db_result_get_text(waits, 0, 2), row_int(waits, 0, 1), error);
		if (run->stop || (!run->undo && !axis_music_move_on(run->self)))
			return end_run(run, "stopped", error);
		if (axis_storage_is_read_only_mode(run->self->storage))
			return come_again(run, turn, "Read-only storage is on.", AGAIN_S, error);
		g_clear_pointer(&next, axis_db_result_free);
		if (!axis_db_pool_exec(run->self->pool, "SELECT " ALBUM_COLUMNS ALBUM_TABLES " WHERE a.run_id = $1::bigint"
		        " AND a.state = 'planned' AND " DUE " ORDER BY a.place LIMIT 1", 1, params, &next, error))
			return FALSE;
		if (axis_db_result_get_n_rows(next) > 0) {
			if (!one_album(run, next, error))
				return FALSE;
			continue;
		}
		if (axis_db_result_get_text(waits, 0, 1) != NULL && row_int(waits, 0, 1) > 0 &&
		    axis_db_result_get_text(waits, 0, 2) != NULL)
			return come_again(run, turn, axis_db_result_get_text(waits, 0, 2), row_int(waits, 0, 1), error);
		return end_run(run, "done", error);
	}
}

gboolean
axis_music_move_run(
	AxisMusic       *self,
	AxisJobContext  *context,
	guint            turn,
	GError         **error
){
	Run run = { 0 };
	gboolean ok;

	g_return_val_if_fail(self != NULL, FALSE);

	run.self = self;
	run.context = context;
	run.cancellable = context != NULL ? axis_job_context_get_cancellable(context) : NULL;
	ok = go(&run, turn, error);
	/* (A job that a person cancels is a run that a person stops.) */
	if (!ok && context != NULL && run.id != 0 && axis_job_context_get_stop_reason(context) == AXIS_JOB_STOP_CANCELLED) {
		gboolean stopped = FALSE;

		(void)axis_music_move_stop(self, run.id, "The job was cancelled", &stopped, NULL);
	}
	return ok;
}

gboolean
axis_music_move_wake(
	AxisMusic  *self,
	GError    **error
){
	g_autoptr(AxisDbResult) row = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && axis_music_fix_lock_presses(conn, error) &&
		axis_db_conn_exec(conn, "SELECT 1 WHERE (EXISTS (SELECT 1 FROM music_move_run WHERE state = 'active')"
			" OR EXISTS (SELECT 1 FROM music_move_album a WHERE " HAND " AND " DUE ")) AND NOT EXISTS (SELECT 1 FROM job"
			" WHERE kind = '" AXIS_MUSIC_MOVE_RUN_KIND "' AND state IN ('queued', 'running'))", 0, NULL, &row, error) &&
		(axis_db_result_get_n_rows(row) == 0 || queue_run(conn, 0, 0, error)) && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_music_move_in_hand(
	AxisDbConn  *conn,
	gint64       album,
	gboolean    *in_hand,
	GError     **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(album);
	const gchar *params[1] = { id };

	*in_hand = FALSE;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_move_album a WHERE a.album_id = $1::bigint AND " HAND " AND NOT "
	        AXIS_LIBRARY_RENAMES_LOST " LIMIT 1", 1,
	        params, &row, error))
		return FALSE;
	*in_hand = axis_db_result_get_n_rows(row) > 0;
	return TRUE;
}
