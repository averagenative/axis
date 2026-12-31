/*
 * axis-music-fix-undo.c - Fix tags: the original files of an album, or of a
 * run, put back at a person's word: what it would do, and its confirmation
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 6, task 8.9; design.md section 13, Undo.)  An undo
 * is made of what Fix tags still holds: each original goes back under its
 * song's name byte for byte, and the file that Axis wrote goes to the
 * original's place in the recycle folder, with a period of its own, so that
 * nothing is lost by an undo either.  The files change their names in the job
 * of the runs (axis-music-fix-tags-run.c), one at a time, by the same exchange,
 * proofs and recovery as when a run puts an album back
 * (axis_music_fix_song_put_back()).
 *
 * Here is what comes before:
 *
 *  - the look: which albums the run left written, and which of their files can
 *    go back, by the two names of each on the disk.  It reads no file and
 *    changes nothing;
 *  - the confirmation.  From its transaction on, nothing lets go of the
 *    originals that the undo covers: those that the release pass let go of a
 *    moment ago are held again, and when the cleanup removed one meanwhile,
 *    nothing is confirmed.
 *
 * An undo needs no Fix tags switched on: it begins no write, and brings back
 * what a person had.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "modules/music/axis-music-fix-write.h"

#include <string.h>

#define ACTIVE "state IN ('waiting', 'running')"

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
refuse(
	GError         **error,
	AxisMusicError   code,
	const gchar     *message
){
	g_set_error_literal(error, AXIS_MUSIC_ERROR, code, message);
	return FALSE;
}

/* ── What an undo would do ──────────────────────────────────────── */

static void
left_free(gpointer data)
{
	AxisMusicFixUndoLeft *left = data;

	g_free(left->title);
	g_free(left->said);
	g_free(left);
}

void
axis_music_fix_undo_clear(AxisMusicFixUndo *undo)
{
	g_clear_pointer(&undo->left, g_ptr_array_unref);
	g_free(undo->title);
	g_free(undo->digest);
	g_free(undo->ids);
	g_free(undo->files_held);
	memset(undo, 0, sizeof(*undo));
}

static void
add_left(
	AxisMusicFixUndo *undo,
	gint64            album,
	const gchar      *title,
	const gchar      *code,
	const gchar      *said
){
	AxisMusicFixUndoLeft *left = g_new0(AxisMusicFixUndoLeft, 1);

	left->album = album;
	left->title = g_strdup(title);
	left->code = code;
	left->said = g_strdup(said);
	g_ptr_array_add(undo->left, left);
}

/* The disk of the album's files, or 0 when they are on none or on more than
 * one.  (Those whose library folder is gone are on none, and hold back only
 * themselves.) */
static gboolean
volume_of(
	AxisDbConn   *conn,
	const gchar  *tag_album,
	gint64       *volume,
	GError      **error
){
	g_autoptr(AxisDbResult) disks = NULL;
	const gchar *params[1] = { tag_album };

	*volume = 0;
	if (!axis_db_conn_exec(conn, "SELECT DISTINCT r.volume_id FROM music_tag_file f LEFT JOIN library_file l"
	        " ON l.id = f.library_file_id LEFT JOIN library_root r ON r.id = coalesce(l.root_id, f.root_id)"
	        " WHERE f.tag_album_id = $1::bigint AND f.step IS NOT NULL AND r.id IS NOT NULL", 1, params, &disks, error))
		return FALSE;
	if (axis_db_result_get_n_rows(disks) == 1)
		*volume = row_int(disks, 0, 0);
	return TRUE;
}

/* The album @albums' row @at: its files looked at, and counted when the undo
 * would take it. */
static gboolean
look_album(
	AxisMusic         *self,
	AxisDbConn        *conn,
	GHashTable        *guards,
	AxisDbResult      *albums,
	guint              at,
	gboolean           partial,
	AxisMusicFixUndo  *undo,
	GString           *ids,
	GString           *held,
	GChecksum         *sum,
	GError           **error
){
	const gchar *row = axis_db_result_get_text(albums, at, 0);
	const gchar *title = axis_db_result_get_text(albums, at, 3);
	g_autoptr(GPtrArray) songs = NULL;
	g_autoptr(GString) own = g_string_new(NULL);
	AxisMusicFixWriter w;
	AxisMusicReplacing replacing = AXIS_MUSIC_REPLACING_NOT;
	guint can = 0;
	guint cannot = 0;
	gint64 bytes = 0;
	guint i;

	memset(&w, 0, sizeof(w));
	w.self = self;
	w.conn = conn;
	w.album = row_int(albums, at, 1);
	w.groups = (1u << AXIS_MUSIC_FIX_N_GROUPS) - 1;
	w.placeless = TRUE;
	if (row_int(albums, at, 4) != 0) {
		undo->later++;
		add_left(undo, w.album, title, "later_run", NULL);
		g_checksum_update(sum, (const guchar *)row, -1);
		g_checksum_update(sum, (const guchar *)" later\n", -1);
		return TRUE;
	}
	/* (An original has no way back while the files are being replaced.) */
	if (!axis_music_replacing(conn, w.album, &replacing, error))
		return FALSE;
	if (replacing != AXIS_MUSIC_REPLACING_NOT) {
		g_autofree gchar *said = g_strconcat(axis_music_fix_file_reason_words(AXIS_MUSIC_REPLACING_CODE), ".", NULL);

		undo->later++;
		add_left(undo, w.album, title, AXIS_MUSIC_REPLACING_CODE, said);
		g_checksum_update(sum, (const guchar *)row, -1);
		g_checksum_update(sum, (const guchar *)" replacing\n", -1);
		return TRUE;
	}
	if (!volume_of(conn, row, &w.volume, error))
		return FALSE;
	songs = axis_music_fix_songs_load(&w, row_int(albums, at, 0), TRUE, error);
	if (songs == NULL)
		return FALSE;
	if (w.volume != 0 && !g_hash_table_contains(guards, &w.volume)) {
		gint64 *key = g_new(gint64, 1);

		*key = w.volume;
		g_hash_table_insert(guards, key, axis_volume_guard_acquire(self->storage, w.volume, AXIS_VOLUME_INTENT_READ, NULL));
	}
	w.guard = g_hash_table_lookup(guards, &w.volume);
	for (i = 0; i < songs->len; i++) {
		AxisMusicFixSong *s = g_ptr_array_index(songs, i);
		const gchar *code;
		g_autofree gchar *line = NULL;

		if (s->step == AXIS_MUSIC_FIX_STEP_NONE || s->step == AXIS_MUSIC_FIX_STEP_UNDONE ||
		    s->step == AXIS_MUSIC_FIX_STEP_GIVEN_UP)
			continue;
		code = axis_music_fix_song_undo_look(&w, s);
		line = g_strdup_printf("%s %" G_GINT64_FORMAT " %s\n", row, s->id, code != NULL ? code : "-");
		g_checksum_update(sum, (const guchar *)line, -1);
		if (code != NULL) {
			cannot++;
			add_left(undo, w.album, title, code, s->said);
			continue;
		}
		can++;
		bytes += s->source_size + s->written_size;
		g_string_append_printf(own, "%s%" G_GINT64_FORMAT, own->len > 0 ? "," : "", s->id);
	}
	w.guard = NULL;
	undo->files += can + cannot;
	if (can == 0)
		return TRUE;
	if (cannot > 0)
		undo->parts++;
	if (cannot > 0 && !partial)
		return TRUE;
	undo->albums++;
	undo->can += can;
	/* (An album that goes back whole is read whole first, and each of its
	 * files once more as it goes back.) */
	undo->bytes += partial ? bytes : 2 * bytes;
	g_string_append_printf(ids, "%s%s", ids->len > 1 ? "," : "", row);
	g_string_append_printf(held, "%s%s", held->len > 1 ? "," : "", own->str);
	return TRUE;
}

static void
guard_free(gpointer data)
{
	if (data != NULL)
		axis_volume_guard_release(data);
}

gboolean
axis_music_fix_undo_look(
	AxisMusic         *self,
	gint64             run,
	gint64             tag_album,
	gboolean           partial,
	AxisMusicFixUndo  *undo,
	GError           **error
){
	g_autoptr(AxisDbResult) of = NULL;
	g_autoptr(AxisDbResult) albums = NULL;
	g_autoptr(AxisDbResult) let = NULL;
	g_autoptr(GHashTable) guards = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, guard_free);
	g_autoptr(GChecksum) sum = g_checksum_new(G_CHECKSUM_SHA256);
	g_autoptr(GString) ids = g_string_new("{");
	g_autoptr(GString) held = g_string_new("{");
	g_autofree gchar *run_id = int_text(run);
	g_autofree gchar *only = int_text(tag_album);
	const gchar *params[2] = { run_id, only };
	AxisDbConn *conn;
	gboolean ok = FALSE;
	guint i;

	g_return_val_if_fail(self != NULL && undo != NULL, FALSE);

	memset(undo, 0, sizeof(*undo));
	undo->run = run;
	undo->tag_album = tag_album;
	undo->partial = partial;
	undo->left = g_ptr_array_new_with_free_func(left_free);
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	/* (A later run wrote what this one did, or it left some of the album: its
	 * originals are what this one wrote.) */
	if (!axis_db_conn_exec(conn, "SELECT r.rate_mb, coalesce(r.window_start, -1), coalesce(r.window_end, -1), a.album_id,"
	        " t.title FROM music_tag_run r LEFT JOIN music_tag_album a ON a.id = $2::bigint AND a.run_id = r.id"
	        " LEFT JOIN music_album m ON m.id = a.album_id LEFT JOIN meta_title t ON t.id = m.title_id WHERE r.id = $1::bigint", 2,
	        params, &of, error) ||
	    !axis_db_conn_exec(conn, "SELECT a.id, a.album_id, m.title_id, t.title, (EXISTS (SELECT 1 FROM music_tag_album n"
	        " WHERE n.album_id = a.album_id AND n.id > a.id AND n.run_id IS NOT NULL AND n.state IN ('written',"
	        " 'part_written', 'writing', 'putting_back')))::integer FROM music_tag_album a JOIN music_album m"
	        " ON m.id = a.album_id JOIN meta_title t ON t.id = m.title_id WHERE a.run_id = $1::bigint"
	        " AND ($2::bigint = 0 OR a.id = $2::bigint) AND a.state IN ('written', 'part_written') ORDER BY a.place", 2, params,
	        &albums, error))
		goto out;
	if (axis_db_result_get_n_rows(of) == 0 || (tag_album != 0 && row_int(of, 0, 3) == 0)) {
		(void)refuse(error, AXIS_MUSIC_ERROR_NOT_FOUND, "There is no such run, or it did not write this album.");
		goto out;
	}
	undo->rate_mb = (guint)row_int(of, 0, 0);
	undo->window_start = (gint)row_int(of, 0, 1);
	undo->window_end = (gint)row_int(of, 0, 2);
	undo->album = row_int(of, 0, 3);
	undo->title = g_strdup(axis_db_result_get_text(of, 0, 4));
	for (i = 0; i < axis_db_result_get_n_rows(albums); i++) {
		if (!look_album(self, conn, guards, albums, i, partial, undo, ids, held, sum, error))
			goto out;
	}
	g_string_append_c(ids, '}');
	g_string_append_c(held, '}');
	g_checksum_update(sum, (const guchar *)(partial ? "part" : "whole"), -1);
	g_checksum_update(sum, (const guchar *)ids->str, -1);
	undo->digest = g_strdup(g_checksum_get_string(sum));
	undo->ids = g_strdup(ids->str);
	undo->files_held = g_strdup(held->str);
	/* (Only a person's press gives an original a time that is still to come.) */
	params[0] = undo->files_held;
	if (!axis_db_conn_exec(conn, "SELECT count(*), coalesce(floor(extract(epoch FROM min(c.remove_after))), 0)::bigint FROM"
	        " music_tag_file f JOIN import_recycle c ON c.id = f.recycle_id WHERE f.id = ANY ($1::bigint[]) AND c.state = 'kept'"
	        " AND c.remove_after > now()", 1, params, &let, error))
		goto out;
	undo->let = (guint)row_int(let, 0, 0);
	undo->let_at = row_int(let, 0, 1);
	ok = TRUE;

out:
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		axis_music_fix_undo_clear(undo);
	return ok;
}

/* ── The confirmation ───────────────────────────────────────────── */

#define CHANGED "What the undo would do changed since the page was shown, so nothing was confirmed. Look at it again."

gboolean
axis_music_fix_undo_active(
	AxisDbConn  *conn,
	gint64       album_id,
	gboolean    *active,
	GError     **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(album_id);
	const gchar *params[1] = { id };

	*active = FALSE;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_tag_undo u WHERE u." ACTIVE " AND ($1::bigint = 0 OR EXISTS (SELECT 1"
	        " FROM music_tag_album a WHERE a.undo_id = u.id AND a.album_id = $1::bigint AND a.undo_over IS NULL))", 1, params,
	        &row, error))
		return FALSE;
	*active = axis_db_result_get_n_rows(row) > 0;
	return TRUE;
}

static gboolean
confirm_on(
	AxisDbConn              *conn,
	const AxisMusicFixUndo  *undo,
	const gchar             *by,
	gint64                  *id,
	GError                 **error
){
	g_autoptr(AxisDbResult) runs = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) taken = NULL;
	g_autoptr(AxisDbResult) held = NULL;
	g_autofree gchar *run = int_text(undo->run);
	g_autofree gchar *album = undo->tag_album != 0 ? int_text(undo->tag_album) : NULL;
	g_autofree gchar *undo_id = NULL;
	g_autofree gchar *albums = int_text(undo->albums);
	const gchar *params[5] = { run, album, undo->partial ? "true" : "false", by, albums };
	const gchar *ids[2] = { undo->ids, NULL };
	gboolean active = FALSE;

	if (!axis_music_fix_lock_presses(conn, error) ||
	    !axis_db_conn_exec(conn, "SELECT 1 FROM music_tag_run WHERE " ACTIVE, 0, NULL, &runs, error) ||
	    !axis_music_fix_undo_active(conn, 0, &active, error))
		return FALSE;
	if (axis_db_result_get_n_rows(runs) > 0 || active)
		return refuse(error, AXIS_MUSIC_ERROR_IN_FLIGHT, active ? "An undo of Fix tags goes on already. Wait until it is done." :
			"Fix tags is writing now. Wait until that run is done, or stop it first.");
	/* (The lock under which the release pass lets go of an original, and an
	 * album is removed.  In the order of their ids, as two presses must.) */
	if (!axis_db_conn_exec(conn, "SELECT id FROM music_album WHERE id IN (SELECT album_id FROM music_tag_album"
	        " WHERE id = ANY ($1::bigint[])) ORDER BY id FOR UPDATE", 1, ids, NULL, error) ||
	    !axis_db_conn_exec(conn, "INSERT INTO music_tag_undo (run_id, tag_album_id, partial, confirmed_by, albums)"
	        " VALUES ($1::bigint, $2::bigint, $3::boolean, $4, $5::integer) RETURNING id", 5, params, &row, error))
		return FALSE;
	*id = row_int(row, 0, 0);
	undo_id = int_text(*id);
	ids[1] = undo_id;
	if (!axis_db_conn_exec(conn, "UPDATE music_tag_album a SET undo_id = $2::bigint, undo_over = NULL, undo_left = NULL,"
	        " run_tries = 0, run_try_at = NULL WHERE a.id = ANY ($1::bigint[]) AND a.state IN ('written', 'part_written')"
	        " AND NOT EXISTS (SELECT 1 FROM music_tag_album n WHERE n.album_id = a.album_id AND n.id > a.id"
	        " AND n.run_id IS NOT NULL AND n.state IN ('written', 'part_written', 'writing', 'putting_back')) RETURNING a.id", 2,
	        ids, &taken, error))
		return FALSE;
	if (axis_db_result_get_n_rows(taken) != undo->albums)
		return refuse(error, AXIS_MUSIC_ERROR_EXPIRED, CHANGED);
	/* Held from here on, also those that the release pass let go of: the
	 * cleanup removes a file with its row locked, so that a row is either held
	 * here or no longer kept. */
	ids[0] = undo->files_held;
	if (!axis_db_conn_exec(conn, "UPDATE import_recycle c SET remove_after = NULL FROM music_tag_file f"
	        " WHERE f.id = ANY ($1::bigint[]) AND f.step = 'settled' AND c.id = f.recycle_id AND c.state = 'kept' RETURNING c.id",
	        1, ids, &held, error))
		return FALSE;
	if (axis_db_result_get_n_rows(held) != undo->can)
		return refuse(error, AXIS_MUSIC_ERROR_EXPIRED, CHANGED);
	return axis_music_fix_run_queue(conn, FALSE, error);
}

gboolean
axis_music_fix_undo_confirm(
	AxisMusic    *self,
	gint64        run,
	gint64        tag_album,
	gboolean      partial,
	const gchar  *digest,
	const gchar  *by,
	gint64       *id,
	GError      **error
){
	g_auto(AxisMusicFixUndo) undo = { 0 };
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && by != NULL && by[0] != '\0' && id != NULL, FALSE);

	*id = 0;
	if (axis_storage_is_read_only_mode(self->storage))
		return refuse(error, AXIS_MUSIC_ERROR_REFUSED, "Read-only storage is on, so Axis moves no file.");
	if (!axis_music_fix_undo_look(self, run, tag_album, partial, &undo, error))
		return FALSE;
	if (g_strcmp0(undo.digest, digest) != 0 || undo.albums == 0)
		return refuse(error, AXIS_MUSIC_ERROR_EXPIRED, CHANGED);
	if (!axis_music_fix_point(self, "undo-looked", error))
		return FALSE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && confirm_on(conn, &undo, by, id, error) && axis_db_conn_commit(conn, error);
	if (!ok) {
		axis_db_conn_rollback(conn, NULL);
		*id = 0;
	}
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* ── Its stop, and its end ──────────────────────────────────────── */

gboolean
axis_music_fix_undo_stop(
	AxisMusic  *self,
	gint64      undo,
	GError    **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(undo);
	const gchar *params[1] = { id };
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL, FALSE);

	if (!axis_db_pool_exec(self->pool, "UPDATE music_tag_undo SET stop_asked = true WHERE id = $1::bigint AND " ACTIVE
	        " RETURNING id", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return refuse(error, AXIS_MUSIC_ERROR_NOT_FOUND, "The undo is not going on.");
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_music_fix_run_queue(conn, TRUE, error);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_music_fix_undo_end(
	AxisDbConn  *conn,
	gint64       undo,
	gboolean     stopped,
	GError     **error
){
	g_autofree gchar *id = int_text(undo);
	const gchar *params[2] = { id, stopped ? "stopped" : "done" };

	/* The albums that it did not come to stay as the run left them, and their
	 * originals have the time that they had. */
	return axis_db_conn_exec(conn, "UPDATE music_tag_album SET undo_id = NULL, run_tries = 0, run_try_at = NULL"
			" WHERE undo_id = $1::bigint AND undo_over IS NULL AND state <> 'putting_back'", 1, params, NULL, error) &&
		axis_db_conn_exec(conn, "UPDATE music_tag_undo SET state = $2, ended_at = now(), waits_for = NULL,"
			" waits_until = NULL WHERE id = $1::bigint AND " ACTIVE, 2, params, NULL, error);
}
