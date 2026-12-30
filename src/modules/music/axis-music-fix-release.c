/*
 * axis-music-fix-release.c - Fix tags: the originals that it kept are let go
 * once their period is over
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 6, task 8.8; design.md section 13, Fix tags'
 * originals, and their release.)  A row of import_recycle that Fix tags made
 * for an original has no end of its period (remove_after) while Fix tags holds
 * it, so that the cleanup of the recycle folders never removes it.  The job
 * music.tags_release sets it to now, once
 *
 *  - the period of the album is over (music_tag_file.original_until, set at
 *    the album's end; it is empty as long as the album is left part written);
 *  - a person said that the first album looks right, for that one;
 *  - and the song and its original are found on the disk as the run left them
 *    (axis_music_fix_song_release()).
 *
 * This file removes no original: the cleanup does, at its next run, as any
 * replaced file.  The job runs each hour, on the queue of the runs, so that it
 * never acts beside one, and whatever the switch of Fix tags says.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "modules/music/axis-music-fix-write.h"

#include <string.h>

#include "import/axis-import-watch.h"
#include "jobs/axis-job-error.h"

#define DAY_S G_GINT64_CONSTANT(86400)
/* No album is begun in a job that took this long: after a restart of the
 * system every file is read whole, and a run waits behind this job. */
#define JOB_US (20 * G_TIME_SPAN_MINUTE)

/* The rows c of the recycle folders whose files Fix tags put there: an
 * original by its second name.  (No other act of Axis's makes such a row: one
 * of an import has its number, and one of a person's removal a label.) */
#define AN_ORIGINAL "c.owner_module = '" AXIS_MUSIC_MODULE_ID "' AND c.how = 'linked' AND c.import_id IS NULL AND c.label IS" \
	" NULL"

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

/* ── The room that they take ────────────────────────────────────── */

gboolean
axis_music_fix_held(
	AxisMusic         *self,
	gint64             volume,
	AxisMusicFixHeld  *held,
	GError           **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(volume);
	const gchar *params[2] = { id, axis_music_fix_tags_tried(self) ? "true" : "false" };

	memset(held, 0, sizeof(*held));
	if (!axis_db_pool_exec(self->pool, "SELECT coalesce(sum(size), 0)::bigint, coalesce(sum(size) FILTER (WHERE ends > now()"
	        " - interval '1 day'), 0)::bigint, greatest(ceil(extract(epoch FROM min(ends) FILTER (WHERE ends > now()"
	        " - interval '1 day') - now())), 0)::bigint FROM (SELECT c.size, coalesce(c.remove_after, (SELECT"
	        "  max(f.original_until) FROM music_tag_file f WHERE f.recycle_id = c.id AND f.step = 'settled' AND $2::boolean))"
	        "  AS ends FROM import_recycle c WHERE c.volume_id = $1::bigint AND c.state IN ('moving', 'kept') AND (("
	        AN_ORIGINAL ")"
	        /* (Its row has the number of Axis's file, by which the undo made
	         * it.) */
	        " OR (c.owner_module = '" AXIS_MUSIC_MODULE_ID "' AND c.how = 'moved' AND EXISTS (SELECT 1 FROM music_tag_file f"
	        "  JOIN music_tag_album a ON a.id = f.tag_album_id WHERE f.step = 'undone' AND f.temp_inode = c.inode"
	        "  AND a.album_id = c.owner_id)))) x", 2, params, &row, error))
		return FALSE;
	held->bytes = (guint64)MAX(row_int(row, 0, 0), 0);
	held->ending = (guint64)MAX(row_int(row, 0, 1), 0);
	held->first_s = row_int(row, 0, 2);
	return TRUE;
}

gboolean
axis_music_fix_held_bytes(
	AxisMusic  *self,
	gint64      volume,
	guint64    *held,
	GError    **error
){
	AxisMusicFixHeld all;

	*held = 0;
	if (!axis_music_fix_held(self, volume, &all, error))
		return FALSE;
	*held = all.bytes;
	return TRUE;
}

gboolean
axis_music_fix_held_all(
	AxisMusic  *self,
	guint64    *held,
	GError    **error
){
	g_autoptr(AxisDbResult) disks = NULL;
	guint i;

	*held = 0;
	if (!axis_db_pool_exec(self->pool, "SELECT DISTINCT volume_id FROM import_recycle WHERE owner_module = '"
	        AXIS_MUSIC_MODULE_ID "' AND state IN ('moving', 'kept') AND volume_id IS NOT NULL", 0, NULL, &disks, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(disks); i++) {
		guint64 one = 0;

		if (!axis_music_fix_held_bytes(self, row_int(disks, i, 0), &one, error))
			return FALSE;
		*held += one;
	}
	return TRUE;
}

/* ── Originals whose album is gone from Axis ────────────────────── */

/* A file that Axis left for a person to look at ("stuck"): its original may be
 * the only whole copy, so that it keeps no end also without its album, and its
 * row says why. */
#define FOR_A_PERSON "The original of a song that Axis left for a person to look at. Its album was removed from Axis."

gboolean
axis_music_fix_originals_end(
	AxisDbConn  *conn,
	gint64       album_id,
	gint64       retention_s,
	GError     **error
){
	g_autofree gchar *id = int_text(album_id);
	g_autofree gchar *keep = int_text(MAX(retention_s, DAY_S));
	const gchar *params[3] = { id, keep, FOR_A_PERSON };

	return axis_db_conn_exec(conn, "UPDATE import_recycle c SET remove_after = CASE WHEN f.step <> 'stuck' THEN now()"
		" + $2::bigint * interval '1 second' END, note = CASE WHEN f.step = 'stuck' THEN $3 ELSE c.note END"
		" FROM music_tag_file f JOIN music_tag_album a ON a.id = f.tag_album_id WHERE a.album_id = $1::bigint"
		" AND f.recycle_id = c.id AND c.state = 'kept' AND c.remove_after IS NULL AND " AN_ORIGINAL, 3, params, NULL, error);
}

/* The originals that nothing names any more, since their album's rows went
 * some other way: they get a period from now on. */
static gboolean
end_forgotten(
	AxisMusic  *self,
	GError    **error
){
	g_autofree gchar *keep = int_text(MAX(axis_music_recycle_retention(self), DAY_S));
	const gchar *params[2] = { keep, FOR_A_PERSON };

	return axis_db_pool_exec(self->pool, "UPDATE import_recycle c SET remove_after = now() + $1::bigint * interval '1 second'"
		" WHERE c.state = 'kept' AND c.remove_after IS NULL AND c.note IS DISTINCT FROM $2 AND " AN_ORIGINAL
		" AND NOT EXISTS (SELECT 1 FROM music_tag_file f WHERE f.recycle_id = c.id)", 2, params, NULL, error);
}

/* ── One album ──────────────────────────────────────────────────── */

/* The file f, of the album a, with its original c, may be released: its period
 * is over, and nothing holds it. */
#define DUE "f.step = 'settled' AND f.original_until <= now() AND c.state = 'kept' AND c.remove_after IS NULL AND" \
	" a.state NOT IN ('writing', 'putting_back') AND NOT EXISTS (SELECT 1 FROM music_tag_undo u WHERE u.id = a.undo_id" \
	" AND a.undo_over IS NULL AND u.state IN ('waiting', 'running')) AND " AN_ORIGINAL

typedef struct
{
	const AxisMusicFixWriter *w;
	gint64                    row;	/* music_tag_album */
	const AxisMusicFixSong   *song;	/* the one let go, or that is not as it was */
	gint64                    file;
	guint                     let_go;
} Act;

/* The cleanup may remove the original from now on.  Decided again under the
 * lock of the album, which every press of a person that holds an original
 * takes. */
static gboolean
let_go_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Act *act = data;
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *album = int_text(act->w->album);
	g_autofree gchar *file = int_text(act->file);
	const gchar *params[1] = { album };

	if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_album WHERE id = $1::bigint FOR UPDATE", 1, params, NULL, error))
		return FALSE;
	params[0] = file;
	if (!axis_db_conn_exec(conn, "UPDATE import_recycle c SET remove_after = now() FROM music_tag_file f JOIN music_tag_album"
	        " a ON a.id = f.tag_album_id WHERE f.id = $1::bigint AND c.id = f.recycle_id AND " DUE " RETURNING c.id", 1, params,
	        &row, error))
		return FALSE;
	act->let_go = axis_db_result_get_n_rows(row);
	return TRUE;
}

/* A file of the album was not as the run left it, and has its original again,
 * or its names are left for a person: the album is no longer one that Fix tags
 * wrote.  The originals of its other files are held for a person's choice, but
 * for those let go already. */
static gboolean
turned_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Act *act = data;
	g_autoptr(AxisDbResult) left = NULL;
	g_autofree gchar *id = int_text(act->row);
	g_autofree gchar *album = int_text(act->w->album);
	g_autofree gchar *label = NULL;
	g_autofree gchar *text = NULL;
	const gchar *said = act->song->said != NULL ? act->song->said : "";
	const gchar *params[4] = { album };
	gboolean part;

	if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_album WHERE id = $1::bigint FOR UPDATE", 1, params, NULL, error))
		return FALSE;
	label = axis_music_label_of(conn, act->w->title, error);
	params[0] = id;
	if (label == NULL || !axis_db_conn_exec(conn, "SELECT count(*) FROM music_tag_file WHERE tag_album_id = $1::bigint"
	        " AND step IN ('settled', 'stuck')", 1, params, &left, error))
		return FALSE;
	part = row_int(left, 0, 0) > 0;
	text = g_strdup_printf("Before Axis let go of an original of this album, it looked at the song, and it was not as Fix tags "
		"left it. %s%s", said, part ? "" : " Every file of the album is the original again.");
	params[1] = part ? "part_written" : "put_back";
	params[2] = act->song->outcome != NULL ? act->song->outcome : "names_changed";
	params[3] = act->song->said;
	return axis_db_conn_exec(conn, "UPDATE music_tag_album SET state = $2, reason = $3, said = left($4, 1000)"
			" WHERE id = $1::bigint", 4, params, NULL, error) &&
		axis_db_conn_exec(conn, "UPDATE music_tag_file SET original_until = NULL WHERE tag_album_id = $1::bigint", 1, params,
			NULL, error) &&
		axis_music_store_event(conn, act->w->album, act->w->title, label, part ? "tags_written" : "tags_put_back", text,
			"Fix tags", 0, 0, error);
}

/* The originals of the album @rows' row @at that are due.  *@away: its disk
 * cannot be used now. */
static gboolean
release_album(
	AxisMusic     *self,
	GCancellable  *cancellable,
	const gchar   *boot,
	AxisDbResult  *rows,
	guint          at,
	gboolean      *away,
	guint         *let_go,
	GError       **error
){
	g_autoptr(GPtrArray) songs = NULL;
	g_autoptr(AxisDbResult) due = NULL;
	g_autofree gchar *said = NULL;
	const gchar *params[1] = { axis_db_result_get_text(rows, at, 0) };
	const gchar *busy = NULL;
	AxisMusicFixWriter w;
	const AxisMusicFixSong *turned = NULL;
	gboolean ok = FALSE;
	guint i;
	guint k;

	memset(&w, 0, sizeof(w));
	w.self = self;
	w.cancellable = cancellable;
	w.boot = (gchar *)boot;
	w.album = row_int(rows, at, 1);
	w.title = row_int(rows, at, 2);
	w.volume = row_int(rows, at, 3);
	w.groups = (1u << AXIS_MUSIC_FIX_N_GROUPS) - 1;
	w.dir_mode = axis_import_watch_dir_mode(self->settings);
	w.retention_s = axis_music_recycle_retention(self);
	if (!axis_music_fix_writer_open(&w, &busy, &said, error))
		goto out;
	if (busy != NULL) {
		g_info("music: originals of an album are let go later: %s", said);
		*away = strcmp(busy, "disk") == 0;
		ok = TRUE;
		goto out;
	}
	songs = axis_music_fix_songs_load(&w, row_int(rows, at, 0), TRUE, error);
	/* (Only the files on the disk that the writer has.) */
	if (songs == NULL || !axis_db_conn_exec(w.conn, "SELECT f.id FROM music_tag_file f JOIN music_tag_album a"
	        " ON a.id = f.tag_album_id JOIN import_recycle c ON c.id = f.recycle_id LEFT JOIN library_file l"
	        " ON l.id = f.library_file_id JOIN library_root r ON r.id = coalesce(l.root_id, f.root_id)"
	        " AND r.volume_id = c.volume_id WHERE a.id = $1::bigint AND " DUE, 1, params, &due, error))
		goto out;
	for (i = 0; i < songs->len && turned == NULL; i++) {
		AxisMusicFixSong *s = g_ptr_array_index(songs, i);
		Act act = { &w, 0, NULL, s->id, 0 };
		gboolean release = FALSE;
		gboolean its_turn = FALSE;

		for (k = 0; k < axis_db_result_get_n_rows(due); k++)
			its_turn = its_turn || row_int(due, k, 0) == s->id;
		if (!its_turn)
			continue;
		if (g_cancellable_set_error_if_cancelled(cancellable, error))
			goto out;
		switch (axis_music_fix_song_release(&w, s, &release, error)) {
		case AXIS_MUSIC_FIX_END_FAILED:
			goto out;
		case AXIS_MUSIC_FIX_END_DISK:
			*away = TRUE;
			ok = TRUE;
			goto out;
		case AXIS_MUSIC_FIX_END_WAIT:
			break;
		case AXIS_MUSIC_FIX_END_WRITTEN:
			if (!release)
				break;
			if (!axis_music_fix_point(self, "releasing", error) ||
			    !axis_db_conn_transact(w.conn, "letting go of a song's original", let_go_work, &act, error))
				goto out;
			*let_go += act.let_go;
			break;
		default:
			turned = s;
			break;
		}
	}
	if (turned != NULL) {
		Act act = { &w, row_int(rows, at, 0), turned, 0, 0 };

		g_message("music: Fix tags keeps the originals of an album: %s", turned->said != NULL ? turned->said :
			"a song is not as it was left");
		if (!axis_db_conn_transact(w.conn, "keeping an album's originals", turned_work, &act, error))
			goto out;
		axis_music_fix_tell(&w, songs);
	}
	ok = TRUE;

out:
	g_clear_pointer(&songs, g_ptr_array_unref);
	axis_music_fix_writer_close(&w);
	return ok;
}

/* ── Undos that a disk lost ──────────────────────────────────────── */

/* The undone files f of the album a that no look since the last start of the
 * system found as they were left, as long as Axis's file is still kept; and
 * those whose undo this job took up again and did not end. */
#define UNSEEN "a.state NOT IN ('writing', 'putting_back') AND (f.step = 'undoing' OR (f.step = 'undone' AND f.step_boot <> $1" \
	" AND f.proof_boot IS DISTINCT FROM $1 AND EXISTS (SELECT 1 FROM import_recycle c WHERE c.how = 'moved'" \
	" AND c.state = 'kept' AND c.inode = f.temp_inode AND c.recycle_path = f.recycle_path)))"

/* The album @rows' row @at.  (design.md section 13: a power cut that lost the
 * exchange of an undo whose record says that it is made.) */
static gboolean
look_undone(
	AxisMusic     *self,
	GCancellable  *cancellable,
	const gchar   *boot,
	AxisDbResult  *rows,
	guint          at,
	GError       **error
){
	g_autoptr(GPtrArray) songs = NULL;
	g_autofree gchar *said = NULL;
	const gchar *busy = NULL;
	AxisMusicFixWriter w;
	gboolean moved = FALSE;
	gboolean ok = FALSE;
	guint i;

	memset(&w, 0, sizeof(w));
	w.self = self;
	w.cancellable = cancellable;
	w.boot = (gchar *)boot;
	w.album = row_int(rows, at, 1);
	w.title = row_int(rows, at, 2);
	w.volume = row_int(rows, at, 3);
	w.groups = (1u << AXIS_MUSIC_FIX_N_GROUPS) - 1;
	w.dir_mode = axis_import_watch_dir_mode(self->settings);
	w.retention_s = axis_music_recycle_retention(self);
	if (!axis_music_fix_writer_open(&w, &busy, &said, error))
		goto out;
	if (busy != NULL) {
		ok = TRUE;
		goto out;
	}
	songs = axis_music_fix_songs_load(&w, row_int(rows, at, 0), TRUE, error);
	if (songs == NULL)
		goto out;
	for (i = 0; i < songs->len; i++) {
		AxisMusicFixSong *s = g_ptr_array_index(songs, i);
		AxisMusicFixEnd end;
		gboolean lost = FALSE;

		if (g_cancellable_set_error_if_cancelled(cancellable, error) ||
		    !axis_music_fix_song_undone_look(&w, s, &lost, error))
			goto out;
		if (s->step != AXIS_MUSIC_FIX_STEP_UNDOING)
			continue;
		end = axis_music_fix_song_recover(&w, s, error);
		if (end == AXIS_MUSIC_FIX_END_FAILED)
			goto out;
		moved = TRUE;
		/* (One that waits for a lease or its disk stays "undoing", and is
		 * taken up by the next job.) */
		if (end == AXIS_MUSIC_FIX_END_WRITTEN || end == AXIS_MUSIC_FIX_END_STUCK) {
			Act act = { &w, row_int(rows, at, 0), s, 0, 0 };

			if (!axis_db_conn_transact(w.conn, "keeping an album's originals", turned_work, &act, error))
				goto out;
		}
	}
	if (moved)
		axis_music_fix_tell(&w, songs);
	ok = TRUE;

out:
	g_clear_pointer(&songs, g_ptr_array_unref);
	axis_music_fix_writer_close(&w);
	return ok;
}

/* ── The job ────────────────────────────────────────────────────── */

gboolean
axis_music_fix_release(
	AxisMusic       *self,
	AxisJobContext  *context,
	GError         **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GHashTable) disks = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	g_autoptr(AxisDbResult) undone = NULL;
	g_autofree gchar *boot = NULL;
	const gchar *params[1];
	GCancellable *cancellable = context != NULL ? axis_job_context_get_cancellable(context) : NULL;
	const gint64 began = g_get_monotonic_time();
	guint let_go = 0;
	guint i;

	g_return_val_if_fail(self != NULL, FALSE);

	if (!end_forgotten(self, error))
		return FALSE;
	boot = axis_music_fix_boot(self);
	params[0] = boot;
	if (!axis_db_pool_exec(self->pool, "SELECT a.id, a.album_id, m.title_id, min(r.volume_id) FROM music_tag_file f"
	        " JOIN music_tag_album a ON a.id = f.tag_album_id JOIN music_album m ON m.id = a.album_id JOIN library_file l"
	        " ON l.id = f.library_file_id JOIN library_root r ON r.id = l.root_id WHERE " UNSEEN " GROUP BY a.id, a.album_id,"
	        " m.title_id HAVING count(DISTINCT r.volume_id) = 1 ORDER BY a.id", 1, params, &undone, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(undone); i++) {
		if (!look_undone(self, cancellable, boot, undone, i, error))
			return FALSE;
	}
	/* (The one album that can be written before a person's answer.) */
	if (!axis_music_fix_tags_tried(self))
		return TRUE;
	if (!axis_db_pool_exec(self->pool, "SELECT a.id, a.album_id, m.title_id, c.volume_id FROM music_tag_file f"
	        " JOIN music_tag_album a ON a.id = f.tag_album_id JOIN music_album m ON m.id = a.album_id JOIN import_recycle c"
	        " ON c.id = f.recycle_id WHERE " DUE " GROUP BY a.id, a.album_id, m.title_id, c.volume_id"
	        " ORDER BY min(f.original_until), a.id", 0, NULL, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		const gint64 volume = row_int(rows, i, 3);
		gboolean away = FALSE;

		if (g_hash_table_contains(disks, &volume))
			continue;
		if (g_get_monotonic_time() - began > JOB_US)
			break;
		if (g_cancellable_is_cancelled(cancellable)) {
			g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_CANCELLED, "The job was stopped.");
			return FALSE;
		}
		if (!release_album(self, cancellable, boot, rows, i, &away, &let_go, error))
			return FALSE;
		if (away) {
			gint64 *key = g_new(gint64, 1);

			*key = volume;
			g_hash_table_add(disks, key);
		}
	}
	if (let_go > 0)
		g_message("music: Fix tags let go of %u %s, which the cleanup of the recycle folders removes", let_go, let_go == 1 ?
			"original" : "originals");
	return TRUE;
}
