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
 *  - no other run of the album has it in hand, or left it part written;
 *  - and the file under the name of each song of the album was read whole just
 *    now, and is Axis's own or has the original's audio, and each original is
 *    as the run left it (axis_music_fix_song_release()).
 *
 * The originals of an album go together, in one transaction, or none does.  One
 * that is kept has a row in music_tag_original that says why, and is looked at
 * again a day later.  So has each original of an album that was removed from
 * Axis: the same look decides about it.  Beside this look, only a person's
 * press gives an original of Fix tags an end (axis-music-fix-kept.c; and
 * axis_music_fix_originals_replaced(), of a song whose file a person had
 * replaced).  One that
 * is gone from the recycle folder is held by nothing (follow_disk()).
 *
 * With its end, the row of an original says which file made it needless, and
 * what that file was (import_recycle.stands_*): the cleanup looks at it once
 * more, and gives the original back to this pass when it is not that any
 * more.
 *
 * This file removes no original: the cleanup does, at its next run, as any
 * replaced file.  The job runs each hour, on the queue of the runs, so that it
 * never acts beside one, and whatever the switch of Fix tags says.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "modules/music/axis-music-fix-write.h"
#include "modules/music/axis-music-move.h"

#include <string.h>

#include "core/axis-size.h"
#include "import/axis-import-watch.h"
#include "jobs/axis-job-error.h"
#include "library/axis-library-name.h"
#include "web/axis-web-private.h"

#define DAY_S G_GINT64_CONSTANT(86400)
/* No album is begun in a job that took this long: after a restart of the
 * system every file is read whole, and a run waits behind this job. */
#define JOB_US (20 * G_TIME_SPAN_MINUTE)

/* The rows c of the recycle folders whose files Fix tags put there: an
 * original by its second name.  (No other act of Axis's makes such a row: one
 * of an import has its number, and one of a person's removal a label.) */
#define AN_ORIGINAL "c.owner_module = '" AXIS_MUSIC_MODULE_ID "' AND c.how = 'linked' AND c.import_id IS NULL AND c.label IS" \
	" NULL"

/* No look found that the original c must be kept. */
#define NOT_KEPT "NOT EXISTS (SELECT 1 FROM music_tag_original o WHERE o.recycle_id = c.id AND o.reason IS NOT NULL)"

/* No file made the recycled one needless. */
#define NOTHING_STANDS "stands_path = NULL, stands_inode = NULL, stands_size = NULL, stands_mtime_ns = NULL, stands_ctime_ns = NULL"

/* How long until one that is kept is looked at again. */
#define AGAIN "interval '1 day'"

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
	        "  max(f.original_until) FROM music_tag_file f WHERE f.recycle_id = c.id AND f.step IN ('settled', 'stuck')"
	        "  AND $2::boolean AND " NOT_KEPT "), (SELECT o.until FROM music_tag_original o WHERE o.recycle_id = c.id"
	        "  AND o.reason IS NULL)) AS ends FROM import_recycle c WHERE c.volume_id = $1::bigint AND c.state IN ('moving', 'kept') AND (("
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

gboolean
axis_music_fix_originals_end(
	AxisDbConn  *conn,
	gint64       album_id,
	const gchar *label,
	gint64       retention_s,
	GError     **error
){
	g_autofree gchar *id = int_text(album_id);
	g_autofree gchar *keep = int_text(MAX(retention_s, DAY_S));
	const gchar *params[3] = { id, keep, label };

	return axis_db_conn_exec(conn, "INSERT INTO music_tag_original (recycle_id, reason, album_id, until, label, library_file_id,"
		" root_id, rel_path, audio, inode, temp_inode, temp_name, source_sum, source_size, settled_ctime_ns, written_sum,"
		" written_size, written_mtime_ns, placed_ctime_ns, step_boot, proof_boot) SELECT DISTINCT ON (c.id) c.id,"
		" NULL, a.album_id, now() + $2::bigint * interval '1 second', $3,"
		" l.id, coalesce(l.root_id, f.root_id), coalesce(l.rel_path, f.rel_path), f.audio, f.inode, f.temp_inode,"
		" f.temp_name, f.source_sum, f.source_size, f.settled_ctime_ns, f.written_sum, f.written_size, f.written_mtime_ns,"
		" f.placed_ctime_ns, f.step_boot, f.proof_boot FROM music_tag_file f JOIN music_tag_album a ON a.id = f.tag_album_id"
		" JOIN import_recycle c ON c.id = f.recycle_id LEFT JOIN library_file l ON l.id = f.library_file_id"
		" WHERE a.album_id = $1::bigint AND c.state = 'kept' AND c.remove_after IS NULL AND f.inode IS NOT NULL"
		" AND f.temp_name IS NOT NULL AND " AN_ORIGINAL " ORDER BY c.id, f.id DESC ON CONFLICT (recycle_id) DO UPDATE SET"
		" looked_at = NULL, album_id = EXCLUDED.album_id,"
		" until = EXCLUDED.until, label = EXCLUDED.label, library_file_id = EXCLUDED.library_file_id, root_id = EXCLUDED.root_id,"
		" rel_path = EXCLUDED.rel_path, audio = EXCLUDED.audio, inode = EXCLUDED.inode, temp_inode = EXCLUDED.temp_inode,"
		" temp_name = EXCLUDED.temp_name, source_sum = EXCLUDED.source_sum, source_size = EXCLUDED.source_size,"
		" settled_ctime_ns = EXCLUDED.settled_ctime_ns, written_sum = EXCLUDED.written_sum,"
		" written_size = EXCLUDED.written_size, written_mtime_ns = EXCLUDED.written_mtime_ns,"
		" placed_ctime_ns = EXCLUDED.placed_ctime_ns, step_boot = EXCLUDED.step_boot, proof_boot = EXCLUDED.proof_boot", 3,
		params, NULL, error);
}

gboolean
axis_music_fix_originals_replaced(
	AxisDbConn  *conn,
	gint64       album_id,
	gint64       download_id,
	GError     **error
){
	g_autofree gchar *album = int_text(album_id);
	g_autofree gchar *download = int_text(download_id);
	const gchar *params[2] = { album, download };

	return axis_db_conn_exec(conn, "WITH ends AS (UPDATE import_recycle c SET " NOTHING_STANDS ", remove_after = greatest(now() +"
		" greatest(x.retention_s, 86400) * interval '1 second', x.until) FROM (SELECT t.recycle_id, a.retention_s,"
		"  max(t.original_until) AS until FROM music_replace a JOIN music_replace_file f ON f.replace_id = a.id"
		"  JOIN music_file m ON m.id = f.music_file_id AND m.import_id = a.import_id JOIN library_file l ON l.id = m.file_id"
		"  AND l.inode <> f.inode JOIN music_tag_file t ON t.music_file_id = m.id AND t.step = 'settled'"
		"  WHERE a.album_id = $1::bigint AND a.download_id = $2::bigint GROUP BY t.recycle_id, a.retention_s) x"
		" WHERE c.id = x.recycle_id AND c.state = 'kept' AND c.remove_after IS NULL AND " AN_ORIGINAL " RETURNING c.id)"
		" DELETE FROM music_tag_original WHERE recycle_id IN (SELECT id FROM ends)", 2, params, NULL, error);
}

gboolean
axis_music_fix_originals_of(
	AxisDbConn             *conn,
	const gchar            *albums,
	AxisMusicFixOriginals  *out,
	GError                **error
){
	g_autoptr(AxisDbResult) row = NULL;
	const gchar *params[1] = { albums };

	memset(out, 0, sizeof(*out));
	if (!axis_db_conn_exec(conn, "SELECT count(*) FILTER (WHERE x.remove_after IS NULL), coalesce(sum(x.size) FILTER (WHERE"
	        " x.remove_after IS NULL), 0)::bigint, count(*) FILTER (WHERE x.remove_after IS NOT NULL), coalesce(sum(x.size)"
	        " FILTER (WHERE x.remove_after IS NOT NULL), 0)::bigint, coalesce(extract(epoch FROM max(x.remove_after) FILTER (WHERE"
	        " x.remove_after > now())), 0)::bigint FROM (SELECT DISTINCT c.id, c.size, c.remove_after"
	        " FROM music_tag_file f JOIN music_tag_album a ON a.id = f.tag_album_id JOIN import_recycle c ON c.id = f.recycle_id"
	        " WHERE a.album_id = ANY ($1::bigint[]) AND c.state = 'kept' AND " AN_ORIGINAL ") x", 1, params, &row, error))
		return FALSE;
	out->files = (guint)row_int(row, 0, 0);
	out->bytes = (guint64)MAX(row_int(row, 0, 1), 0);
	out->going = (guint)row_int(row, 0, 2);
	out->going_bytes = (guint64)MAX(row_int(row, 0, 3), 0);
	out->going_at = row_int(row, 0, 4);
	return TRUE;
}

gchar *
axis_music_fix_originals_say(
	const AxisMusicFixOriginals *o,
	gboolean                     songs,
	gint64                       retention_s
){
	g_autofree gchar *bytes = axis_size_format(o->bytes);
	g_autofree gchar *going_bytes = axis_size_format(o->going_bytes);
	g_autofree gchar *kept = axis_music_kept_for(MAX(retention_s, DAY_S));
	GString *said;

	if (o->files == 0 && o->going == 0)
		return NULL;
	said = g_string_new(NULL);
	if (o->files > 0) {
		g_string_append_printf(said, "Fix tags also keeps %u original file%s (%s) in the recycle folder, from before it wrote "
			"new tags. ", o->files, o->files == 1 ? "" : "s", bytes);
		if (songs)
			g_string_append_printf(said, "After %s, Axis reads the songs. When each of them is there and whole, Axis deletes "
				"the original%s for good. When one is missing or damaged, Axis keeps the original%s, without an end.", kept,
				o->files == 1 ? "" : "s", o->files == 1 ? "" : "s");
		else
			g_string_append_printf(said, "With no song in the library to compare %s with, Axis keeps %s without an end.",
				o->files == 1 ? "it" : "them", o->files == 1 ? "it" : "them");
		g_string_append(said, " You cannot undo what Fix tags wrote to the album after this.");
	}
	if (o->going > 0) {
		/* (In a while: a person let them go.) */
		g_autofree gchar *at = o->going_at > 0 ? axis_web_format_time(o->going_at * G_USEC_PER_SEC, "") : NULL;

		g_string_append_printf(said, "%s%u original file%s (%s) of Fix tags, %s, %s deleted for good %s%s.",
			said->len > 0 ? " " : "", o->going, o->going == 1 ? "" : "s", going_bytes, at != NULL ? "which a person let go" :
			"whose time is over already", o->going == 1 ? "is" : "are", at != NULL ? "after " :
			"at the next cleanup of the recycle folders", at != NULL ? at : "");
	}
	return g_string_free(said, FALSE);
}

/* The originals that nothing names any more, since their album's rows went
 * some other way.  Nothing is left that says which song each is of, so that no
 * look can be made, and each is kept. */
static gboolean
keep_forgotten(
	AxisMusic  *self,
	GError    **error
){
	return axis_db_pool_exec(self->pool, "INSERT INTO music_tag_original (recycle_id, reason) SELECT c.id, 'record_gone'"
		" FROM import_recycle c WHERE c.state = 'kept' AND c.remove_after IS NULL AND " AN_ORIGINAL
		" AND NOT EXISTS (SELECT 1 FROM music_tag_file f WHERE f.recycle_id = c.id) AND NOT EXISTS (SELECT 1 FROM"
		" music_tag_original o WHERE o.recycle_id = c.id)", 0, NULL, NULL, error);
}

/* The originals that are at their places in the recycle folders no more, since a
 * person or another program took them away, are held by nothing: whatever kept
 * them, the cleanup says what became of them, and their room is no longer
 * counted.  Asked of those whose period is over, or has no end, before their
 * songs are looked at, each as often as those are. */
static gboolean
follow_disk(
	AxisMusic     *self,
	GCancellable  *cancellable,
	GError       **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GString) gone = g_string_new("{");
	g_autoptr(GString) there = g_string_new("{");
	g_autoptr(AxisVolumeGuard) guard = NULL;
	const gchar *params[2];
	gint64 volume = 0;
	guint i;

	if (!axis_db_pool_exec(self->pool, "SELECT c.id, c.volume_id, c.recycle_path FROM import_recycle c LEFT JOIN"
	        " music_tag_original o ON o.recycle_id = c.id WHERE c.state = 'kept' AND c.remove_after IS NULL AND ((" AN_ORIGINAL ")"
	        " OR o.reason = 'undone_changed') AND (o.until IS NULL OR o.until <= now()) AND (o.reason IS NULL OR o.looked_at IS NULL OR o.looked_at <= now() - " AGAIN ")"
	        " AND NOT EXISTS (SELECT 1 FROM music_tag_file f JOIN music_tag_album a ON a.id = f.tag_album_id"
	        " WHERE f.recycle_id = c.id AND (f.step IS DISTINCT FROM 'settled' OR f.original_until > now() OR a.state IN"
	        " ('writing', 'putting_back') OR EXISTS (SELECT 1 FROM music_tag_undo u WHERE u.id = a.undo_id AND a.undo_over IS NULL"
	        " AND u.state IN ('waiting', 'running')))) ORDER BY c.volume_id, c.id", 0, NULL, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		gboolean is = TRUE;

		if (g_cancellable_set_error_if_cancelled(cancellable, error))
			return FALSE;
		if (i == 0 || row_int(rows, i, 1) != volume) {
			g_clear_pointer(&guard, axis_volume_guard_release);
			volume = row_int(rows, i, 1);
			guard = axis_volume_guard_acquire(self->storage, volume, AXIS_VOLUME_INTENT_WRITE, NULL);
		}
		/* (A disk that is away says nothing of what is on it.) */
		if (guard == NULL || !axis_music_fix_original_there(guard, axis_db_result_get_text(rows, i, 2), &is))
			continue;
		g_string_append_printf(is ? there : gone, "%s%s", (is ? there : gone)->len > 1 ? "," : "",
			axis_db_result_get_text(rows, i, 0));
	}
	g_string_append_c(gone, '}');
	g_string_append_c(there, '}');
	params[0] = gone->str;
	params[1] = there->str;
	/* (Of those that no look at a song comes to, this is the look.) */
	return axis_db_pool_exec(self->pool, "WITH ends AS (UPDATE import_recycle SET remove_after = now(), " NOTHING_STANDS " WHERE id ="
		" ANY ($1::bigint[]) AND state = 'kept' AND remove_after IS NULL RETURNING id), looked AS (UPDATE music_tag_original SET"
		" looked_at = now() WHERE recycle_id = ANY ($2::bigint[]) AND reason IN ('record_gone', 'undone_changed')) DELETE FROM music_tag_original"
		" WHERE recycle_id IN (SELECT id FROM ends)", 2, params, NULL, error);
}

/* ── One album ──────────────────────────────────────────────────── */

/* The file f, of the album a, with its original c, may be released: its period
 * is over, and nothing holds it.  A run of the album that is not over, or whose
 * writing ended in part and was not made whole since, holds the originals of
 * the earlier ones too: the first run's are the only files that Axis never
 * wrote.  (A song in another step than its last had its recovery cut short: it
 * is looked at with the others.)  So does an undo that still has to come to the
 * album. */
#define DUE "f.step NOT IN ('undone', 'given_up') AND a.state <> 'undone' AND f.original_until <= now() AND c.state = 'kept' AND c.remove_after IS NULL AND" \
	" a.state NOT IN ('writing', 'putting_back') AND NOT EXISTS (SELECT 1 FROM music_tag_album n WHERE n.album_id = a.album_id" \
	" AND (n.state IN ('writing', 'putting_back') OR (n.state = 'part_written' AND n.id >= a.id AND NOT EXISTS (SELECT 1 FROM" \
	" music_tag_album w WHERE w.album_id = n.album_id AND w.id > n.id AND w.state = 'written')))) AND NOT EXISTS (SELECT 1 FROM" \
	" music_tag_undo u WHERE u.id = a.undo_id AND a.undo_over IS NULL AND u.state IN ('waiting', 'running')) AND " AN_ORIGINAL

/* And no song of its album was found not to be as it was left in the last
 * day. */
#define NOT_LOOKED "NOT EXISTS (SELECT 1 FROM music_tag_original o JOIN music_tag_file k ON k.recycle_id = o.recycle_id WHERE" \
	" k.tag_album_id = a.id AND o.reason IS NOT NULL AND o.looked_at > now() - " AGAIN ")"

/* The files of an album that was written whole and whose record of a look was
 * cut short: Axis ended after one of its songs had its original again. */
#define BROKEN "f.step IN ('undone', 'given_up', 'stuck') AND a.state = 'written'"

typedef struct
{
	AxisMusic   *self;
	gint64       row;	/* music_tag_album; 0: of an album that is gone */
	gint64       album;
	gint64       title;
	GPtrArray   *songs;	/* those looked at, or NULL */
	const gchar *outcome;	/* of the song that is not as it was */
	const gchar *said;
	guint        let_go;
	guint        held;
} Act;

/* The rows of import_recycle of @songs, as an array's text; with @held, those
 * alone that are kept. */
static gchar *
recycle_ids(
	GPtrArray *songs,
	gboolean   held
){
	GString *ids = g_string_new("{");
	guint i;

	for (i = 0; i < songs->len; i++) {
		const AxisMusicFixSong *s = g_ptr_array_index(songs, i);

		if (s->recycle_id != 0 && (!held || s->held != NULL))
			g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, ids->len > 1 ? "," : "", s->recycle_id);
	}
	g_string_append_c(ids, '}');
	return g_string_free(ids, FALSE);
}

static gboolean
lock_album(
	AxisDbConn  *conn,
	const Act   *act,
	GError     **error
){
	g_autofree gchar *album = int_text(act->album);
	const gchar *params[1] = { album };

	return axis_db_conn_exec(conn, "SELECT 1 FROM music_album WHERE id = $1::bigint FOR UPDATE", 1, params, NULL, error);
}

/* The cleanup may remove the originals of @songs from now on, every one of them
 * or none.  Decided again under the lock of the album, which every press of a
 * person that holds an original takes. */
static gboolean
let_go_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Act *act = data;
	g_autoptr(AxisDbResult) due = NULL;
	g_autofree gchar *ids = recycle_ids(act->songs, FALSE);
	g_autofree gchar *row = int_text(act->row);
	const gchar *params[2] = { ids, row };
	guint i;

	act->let_go = 0;
	if (act->row != 0 && !lock_album(conn, act, error))
		return FALSE;
	if (!axis_db_conn_exec(conn, act->row != 0 ? "SELECT c.id FROM music_tag_file f JOIN music_tag_album a ON a.id ="
	        " f.tag_album_id JOIN import_recycle c ON c.id = f.recycle_id WHERE a.id = $2::bigint AND c.id = ANY"
	        " ($1::bigint[]) AND " DUE " FOR UPDATE OF c" :
	        "SELECT c.id FROM import_recycle c JOIN music_tag_original o ON o.recycle_id = c.id WHERE $2::bigint = 0 AND"
	        " c.id = ANY ($1::bigint[]) AND o.album_id IS NOT NULL AND o.until <= now() AND c.state = 'kept' AND"
	        " c.remove_after IS NULL FOR UPDATE OF c", 2, params, &due, error))
		return FALSE;
	if (axis_db_result_get_n_rows(due) != act->songs->len)
		return TRUE;
	act->let_go = axis_db_result_get_n_rows(due);
	/* (What is known of the songs of a removed album is needed again when the
	 * cleanup finds that one of them changed.) */
	if (!axis_db_conn_exec(conn, act->row != 0 ? "DELETE FROM music_tag_original WHERE recycle_id = ANY ($1::bigint[])" :
	        "UPDATE music_tag_original SET reason = NULL WHERE recycle_id = ANY ($1::bigint[])", 1, params, NULL, error) ||
	    !axis_db_conn_exec(conn, "UPDATE import_recycle SET remove_after = now(), " NOTHING_STANDS " WHERE id = ANY"
	        " ($1::bigint[])", 1, params, NULL, error))
		return FALSE;
	for (i = 0; i < act->songs->len; i++) {
		const AxisMusicFixSong *s = g_ptr_array_index(act->songs, i);
		g_autofree gchar *id = int_text(s->recycle_id);
		g_autofree gchar *place = axis_music_fix_song_place(s);
		g_autofree gchar *inode = int_text((gint64)s->stood_inode);
		g_autofree gchar *size = int_text(s->stood.size);
		g_autofree gchar *mtime = int_text(s->stood.mtime);
		g_autofree gchar *ctime = int_text(s->stood.ctime);
		const gchar *stands[6] = { id, place, inode, size, mtime, ctime };

		if (s->stands && !axis_db_conn_exec(conn, "UPDATE import_recycle SET stands_path = $2, stands_inode = $3::bigint,"
		        " stands_size = $4::bigint, stands_mtime_ns = $5::bigint, stands_ctime_ns = $6::bigint WHERE id = $1::bigint",
		        6, stands, NULL, error))
			return FALSE;
	}
	return TRUE;
}

/* The original of a song stays, and why.  With it stay those of the album's
 * other songs, which have no reason of their own. */
static gboolean
keep_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Act *act = data;
	g_autoptr(AxisDbResult) before = NULL;
	g_autofree gchar *all = recycle_ids(act->songs, FALSE);
	g_autofree gchar *held = recycle_ids(act->songs, TRUE);
	g_autoptr(GString) text = NULL;
	g_autofree gchar *label = NULL;
	const gchar *params[2] = { all, held };
	guint named = 0;
	guint i;

	if (act->row != 0 && !lock_album(conn, act, error))
		return FALSE;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_tag_original WHERE recycle_id = ANY ($1::bigint[]) AND reason IS NOT"
	        " NULL LIMIT 1", 1, params, &before, error))
		return FALSE;
	/* (Those of a removed album have a row that says more.) */
	if (!axis_db_conn_exec(conn, act->row != 0 ? "DELETE FROM music_tag_original WHERE recycle_id = ANY ($1::bigint[]) AND"
	        " recycle_id <> ALL ($2::bigint[])" : "UPDATE music_tag_original SET reason = NULL WHERE recycle_id = ANY"
	        " ($1::bigint[]) AND recycle_id <> ALL ($2::bigint[])", 2, params, NULL, error))
		return FALSE;
	text = g_string_new("Axis keeps the originals of this album although their time is over, since a song is not as Fix tags "
		"left it.");
	for (i = 0; i < act->songs->len; i++) {
		const AxisMusicFixSong *s = g_ptr_array_index(act->songs, i);
		g_autofree gchar *id = int_text(s->recycle_id);
		const gchar *row[2] = { id, s->held };

		if (s->held == NULL)
			continue;
		if (!axis_db_conn_exec(conn, "INSERT INTO music_tag_original (recycle_id, reason, looked_at) SELECT id, $2, now()"
		        " FROM import_recycle WHERE id = $1::bigint ON CONFLICT (recycle_id) DO UPDATE SET looked_at = now(), since = CASE WHEN"
		        " music_tag_original.reason IS NULL THEN now() ELSE music_tag_original.since END, reason = EXCLUDED.reason", 2, row,
		        NULL, error))
			return FALSE;
		if (++named <= 5) {
			g_autofree gchar *shown = axis_library_name_display(s->rel_path);
			const gchar *slash = shown != NULL ? strrchr(shown, '/') : NULL;

			g_string_append_printf(text, " %s: %s.", slash != NULL ? slash + 1 : shown != NULL ? shown : "A song",
				axis_music_fix_file_reason_words(s->held));
		}
	}
	/* (Said once, not at each look.) */
	if (act->row == 0 || axis_db_result_get_n_rows(before) > 0)
		return TRUE;
	label = axis_music_label_of(conn, act->title, error);
	return label != NULL && axis_music_store_event(conn, act->album, act->title, label, "tags_written", text->str, "Fix tags",
		0, 0, error);
}

/* A file of the album was not as the run left it, and has its original again,
 * or its names are left for a person: the album is no longer one that Fix tags
 * wrote.  The originals of its other files are held for a person's choice.  An
 * undo that was confirmed meanwhile has nothing left to do in an album that is
 * whole again. */
static gboolean
turned_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Act *act = data;
	g_autoptr(AxisDbResult) left = NULL;
	g_autofree gchar *id = int_text(act->row);
	g_autofree gchar *label = NULL;
	g_autofree gchar *text = NULL;
	const gchar *params[4] = { id };
	gboolean part;

	if (!lock_album(conn, act, error))
		return FALSE;
	label = axis_music_label_of(conn, act->title, error);
	if (label == NULL || !axis_db_conn_exec(conn, "SELECT count(*) FROM music_tag_file WHERE tag_album_id = $1::bigint"
	        " AND step IN ('settled', 'stuck')", 1, params, &left, error))
		return FALSE;
	part = row_int(left, 0, 0) > 0;
	text = g_strdup_printf("Before Axis let go of an original of this album, it looked at the song, and it was not as Fix tags "
		"left it. %s%s", act->said != NULL ? act->said : "", part ? "" : " Every file of the album is the original again.");
	params[1] = part ? "part_written" : "put_back";
	params[2] = act->outcome != NULL ? act->outcome : "names_changed";
	params[3] = act->said;
	return axis_db_conn_exec(conn, "UPDATE music_tag_album SET state = $2, reason = $3, said = left($4, 1000),"
			" turned_at = now(), undo_over = CASE WHEN undo_id IS NOT NULL AND $2 = 'put_back' THEN coalesce(undo_over, now())"
			" ELSE undo_over END WHERE id = $1::bigint", 4, params, NULL, error) &&
		axis_db_conn_exec(conn, "UPDATE music_tag_file SET original_until = NULL WHERE tag_album_id = $1::bigint", 1, params,
			NULL, error) &&
		axis_music_store_event(conn, act->album, act->title, label, part ? "tags_written" : "tags_put_back", text,
			"Fix tags", 0, 0, error);
}

/* The albums of which a look was cut short between the record of a song and
 * that of the album. */
static gboolean
finish_looks(
	AxisMusic  *self,
	GError    **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	guint i;

	if (!axis_db_pool_exec(self->pool, "SELECT DISTINCT ON (a.id) a.id, a.album_id, m.title_id, f.outcome, f.said"
	        " FROM music_tag_file f JOIN music_tag_album a ON a.id = f.tag_album_id JOIN music_album m ON m.id = a.album_id"
	        " WHERE " BROKEN " ORDER BY a.id, f.said IS NULL, f.id", 0, NULL, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		Act act = { self, row_int(rows, i, 0), row_int(rows, i, 1), row_int(rows, i, 2), NULL,
			axis_db_result_get_text(rows, i, 3), axis_db_result_get_text(rows, i, 4), 0, 0 };

		if (!axis_db_pool_transact(self->pool, "keeping an album's originals", turned_work, &act, error))
			return FALSE;
	}
	return TRUE;
}

typedef AxisMusicFixEnd (*Look)(AxisMusicFixWriter *w, AxisMusicFixSong *s, GError **error);

/* What came of an album. */
typedef enum
{
	LOOKED,		/* what was found is recorded, or it is looked at again later */
	DISK_AWAY,	/* its disk cannot be used now */
	SKIPPED,	/* it could not be loaded: *@error, which is about it alone */
	WENT_WRONG	/* with an error: the job ends */
} Looked;

/* Why the original of @s is kept when its look came to @end; %NULL when that is
 * about now, or about its disk.  A song that cannot be reached although its
 * disk answers, behind a symbolic link or in a folder that Axis may not open, or
 * on a damaged part of the disk, keeps its album and no other one's. */
static const gchar *
cannot_look(
	AxisMusicFixWriter     *w,
	const AxisMusicFixSong *s,
	AxisMusicFixEnd         end
){
	if (end == AXIS_MUSIC_FIX_END_WAIT)
		return g_strcmp0(s->outcome, "no_lease") == 0 ? "no_lease" : NULL;
	return axis_volume_guard_check(w->guard, NULL) ? "not_opened" : NULL;
}

/* Looks at every one of @act's songs, whose originals are due, and lets all of
 * them go, or none. */
static Looked
look_at(
	AxisMusicFixWriter *w,
	Act                *act,
	Look                look,
	GPtrArray          *all,
	GError            **error
){
	const AxisMusicFixSong *turned = NULL;
	gboolean wait = FALSE;
	guint held = 0;
	guint i;

	/* (Those kept before come first: as long as one still is, no other is
	 * read.) */
	for (i = 0; i < act->songs->len && turned == NULL; i++) {
		AxisMusicFixSong *s = g_ptr_array_index(act->songs, i);
		AxisMusicFixEnd end;

		if (i > 0 && i == act->held && held > 0)
			return axis_db_conn_transact(w->conn, "keeping an album's originals", keep_work, act, error) ? LOOKED :
				WENT_WRONG;
		if (g_cancellable_set_error_if_cancelled(w->cancellable, error))
			return WENT_WRONG;
		end = look(w, s, error);
		switch (end) {
		case AXIS_MUSIC_FIX_END_FAILED:
			return WENT_WRONG;
		case AXIS_MUSIC_FIX_END_DISK:
		case AXIS_MUSIC_FIX_END_WAIT:
			s->held = cannot_look(w, s, end);
			if (s->held == NULL && end == AXIS_MUSIC_FIX_END_DISK)
				return DISK_AWAY;
			held += s->held != NULL ? 1 : 0;
			wait = wait || s->held == NULL;
			break;
		case AXIS_MUSIC_FIX_END_WRITTEN:
			held += s->held != NULL ? 1 : 0;
			break;
		default:
			turned = s;
			break;
		}
	}
	if (turned != NULL) {
		act->outcome = turned->outcome;
		act->said = turned->said;
		g_message("music: Fix tags keeps the originals of an album: %s", turned->said != NULL ? turned->said :
			"a song is not as it was left");
		if (!axis_db_conn_transact(w->conn, "keeping an album's originals", turned_work, act, error))
			return WENT_WRONG;
		axis_music_fix_tell(w, all);
		return LOOKED;
	}
	if (held > 0)
		return axis_db_conn_transact(w->conn, "keeping an album's originals", keep_work, act, error) ? LOOKED : WENT_WRONG;
	/* (A program has one of the files open: the next job looks again.) */
	if (wait)
		return LOOKED;
	if (!axis_music_fix_point(w->self, "releasing", error))
		return WENT_WRONG;
	for (i = 0; i < act->songs->len; i++) {
		if (!axis_music_fix_song_still(w, g_ptr_array_index(act->songs, i)))
			return LOOKED;
	}
	return axis_music_fix_point(w->self, "still", error) &&
		axis_db_conn_transact(w->conn, "letting go of an album's originals", let_go_work, act, error) ? LOOKED : WENT_WRONG;
}

static void
writer_of(
	AxisMusicFixWriter *w,
	AxisMusic          *self,
	GCancellable       *cancellable,
	const gchar        *boot
){
	memset(w, 0, sizeof(*w));
	w->self = self;
	w->cancellable = cancellable;
	w->boot = (gchar *)boot;
	w->groups = (1u << AXIS_MUSIC_FIX_N_GROUPS) - 1;
	w->dir_mode = axis_import_watch_dir_mode(self->settings);
	w->retention_s = axis_music_recycle_retention(self);
	w->looks = TRUE;
}

/* The originals of the album @rows' row @at that are due: an album that is
 * gone from Axis has no row of music_tag_album (0). */
static Looked
release_album(
	AxisMusic     *self,
	GCancellable  *cancellable,
	const gchar   *boot,
	AxisDbResult  *rows,
	guint          at,
	guint         *let_go,
	GError       **error
){
	g_autoptr(GPtrArray) songs = NULL;
	g_autoptr(GPtrArray) mine = g_ptr_array_new();
	g_autoptr(AxisDbResult) due = NULL;
	g_autofree gchar *said = NULL;
	const gchar *params[1] = { axis_db_result_get_text(rows, at, 0) };
	const gchar *busy = NULL;
	AxisMusicFixWriter w;
	Act act = { self, row_int(rows, at, 0), row_int(rows, at, 1), row_int(rows, at, 2), mine, NULL, NULL, 0, 0 };
	Looked came = WENT_WRONG;
	gboolean renames = FALSE;
	guint i;
	guint k;

	writer_of(&w, self, cancellable, boot);
	w.album = act.album;
	w.title = act.title;
	w.volume = row_int(rows, at, 3);
	if (!axis_music_fix_writer_open(&w, &busy, &said, error))
		goto out;
	if (busy != NULL) {
		g_info("music: originals of an album are let go later: %s", said);
		came = strcmp(busy, "disk") == 0 ? DISK_AWAY : LOOKED;
		goto out;
	}
	if (!axis_music_move_in_hand(w.conn, act.album, &renames, error))
		goto out;
	if (renames) {
		/* (No song is missing for being between two names.) */
		g_info("music: originals of an album are let go later: it is being renamed");
		came = LOOKED;
		goto out;
	}
	if (act.row == 0) {
		songs = axis_music_fix_originals_load(&w, act.album, error);
		for (i = 0; songs != NULL && i < songs->len; i++) {
			AxisMusicFixSong *s = g_ptr_array_index(songs, i);

			act.held += s->held_before ? 1 : 0;
			g_ptr_array_add(mine, s);
		}
	} else {
		songs = axis_music_fix_songs_load(&w, act.row, TRUE, error);
		if (songs != NULL && !axis_db_conn_exec(w.conn, "SELECT f.id, coalesce(r.volume_id = c.volume_id, false)::integer,"
		        " (NOT " NOT_KEPT ")::integer FROM music_tag_file f JOIN music_tag_album a ON a.id = f.tag_album_id"
		        " JOIN import_recycle c ON c.id = f.recycle_id LEFT JOIN library_file l ON l.id = f.library_file_id"
		        " LEFT JOIN library_root r ON r.id = coalesce(l.root_id, f.root_id) WHERE a.id = $1::bigint AND " DUE
		        " ORDER BY 3 DESC, f.rel_path, f.id", 1, params, &due, error))
			goto out;
		for (i = 0; due != NULL && i < axis_db_result_get_n_rows(due); i++) {
			for (k = 0; k < songs->len; k++) {
				AxisMusicFixSong *s = g_ptr_array_index(songs, k);

				if (s->id != row_int(due, i, 0))
					continue;
				/* (Only a file on the disk that the writer has.) */
				s->elsewhere = row_int(due, i, 1) == 0;
				act.held += row_int(due, i, 2) != 0 ? 1 : 0;
				g_ptr_array_add(mine, s);
			}
		}
	}
	if (songs == NULL) {
		/* (A song has no place any more, as after its library folder was
		 * removed.  It is about this album alone.) */
		if (act.row != 0 && error != NULL && *error != NULL && (*error)->domain == AXIS_MUSIC_ERROR) {
			g_autoptr(GError) local = NULL;

			came = SKIPPED;
			if (!axis_db_conn_exec(w.conn, "INSERT INTO music_tag_original (recycle_id, reason, looked_at) SELECT c.id,"
			        " 'song_elsewhere', now() FROM music_tag_file f JOIN music_tag_album a ON a.id = f.tag_album_id JOIN"
			        " import_recycle c ON c.id = f.recycle_id WHERE a.id = $1::bigint AND " DUE " ON CONFLICT (recycle_id) DO"
			        " UPDATE SET reason = EXCLUDED.reason, looked_at = now()", 1, params, NULL, &local))
				g_message("music: %s", local->message);
		}
		goto out;
	}
	came = mine->len == 0 ? LOOKED : look_at(&w, &act, act.row == 0 ? axis_music_fix_original_look :
		axis_music_fix_song_release, songs, error);
	*let_go += act.let_go;

out:
	g_clear_pointer(&songs, g_ptr_array_unref);
	axis_music_fix_writer_close(&w);
	return came;
}

/* ── Undos that a disk lost ──────────────────────────────────────── */

/* The undone files f of the album a that no look since the last start of the
 * system found as they were left, as long as the recycle folder may hold one
 * of the two files: Axis's, which is kept, or something else than Axis's, as
 * the cleanup found when its time came.  And those whose undo a job took up
 * again and did not end.  (One "undoing" in an album that is written is of the
 * look at its originals, which was cut short.) */
#define UNSEEN "((f.step = 'undoing' AND a.state IN ('undone', 'part_written')) OR (f.step = 'undone' AND f.step_boot <> $1" \
	" AND a.state NOT IN ('writing', 'putting_back') AND f.proof_boot IS DISTINCT FROM $1 AND EXISTS (SELECT 1 FROM" \
	" import_recycle c WHERE c.how = 'moved' AND c.state IN ('kept', 'changed') AND c.inode = f.temp_inode" \
	" AND c.recycle_path = f.recycle_path)))"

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
	g_autoptr(GError) local = NULL;
	g_autofree gchar *said = NULL;
	const gchar *busy = NULL;
	AxisMusicFixWriter w;
	gboolean moved = FALSE;
	gboolean ok = FALSE;
	guint i;

	writer_of(&w, self, cancellable, boot);
	w.looks = FALSE;
	w.placeless = TRUE;
	w.album = row_int(rows, at, 1);
	w.title = row_int(rows, at, 2);
	w.volume = row_int(rows, at, 3);
	if (!axis_music_fix_writer_open(&w, &busy, &said, error))
		goto out;
	if (busy != NULL) {
		ok = TRUE;
		goto out;
	}
	songs = axis_music_fix_songs_load(&w, row_int(rows, at, 0), TRUE, &local);
	if (songs == NULL) {
		/* (It is about this album alone, and the others are looked at.) */
		ok = local != NULL && local->domain == AXIS_MUSIC_ERROR;
		if (ok)
			g_message("music: the files of an album that was undone are not looked at, since its songs could not be loaded: %s",
				local->message);
		else
			g_propagate_error(error, g_steal_pointer(&local));
		goto out;
	}
	for (i = 0; i < songs->len; i++) {
		AxisMusicFixSong *s = g_ptr_array_index(songs, i);
		AxisMusicFixEnd end;
		gboolean lost = FALSE;

		/* (Its library folder is gone: it holds back no other.) */
		if (s->root_path == NULL)
			continue;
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
			Act act = { self, row_int(rows, at, 0), w.album, w.title, NULL, s->outcome, s->said, 0, 0 };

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

/* ── What is kept ───────────────────────────────────────────────── */

/* The original y is held for a reason that a look found. */
#define SAYS_WHY "x.reason IS NOT NULL AND y.state = 'kept' AND y.remove_after IS NULL"

/* (Those of an album that is no longer in Axis are all listed, also before a look:
 * nothing but the record of their disk says where they are, and it holds that
 * disk.) */
gboolean
axis_music_fix_kept_rows(
	AxisDbConn    *conn,
	gint64         album,
	AxisDbResult **rows,
	GError       **error
){
	g_autofree gchar *id = int_text(album);
	const gchar *params[1] = { id };

	return axis_db_conn_exec(conn, "WITH held AS ((SELECT DISTINCT ON (c.id) c.id FROM music_tag_file f JOIN music_tag_album a"
		" ON a.id = f.tag_album_id JOIN import_recycle c ON c.id = f.recycle_id WHERE " DUE " AND EXISTS (SELECT 1 FROM"
		" music_tag_file k JOIN music_tag_original x ON x.recycle_id = k.recycle_id JOIN import_recycle y ON y.id = x.recycle_id"
		" WHERE k.tag_album_id = a.id AND " SAYS_WHY ")) UNION SELECT c.id FROM music_tag_original o JOIN import_recycle c"
		" ON c.id = o.recycle_id WHERE c.state = 'kept' AND c.remove_after IS NULL AND o.reason IS NOT NULL AND NOT EXISTS (SELECT 1"
		" FROM music_tag_file f WHERE f.recycle_id = c.id) UNION SELECT c.id FROM import_recycle c WHERE c.state = 'kept' AND"
		" c.remove_after IS NULL AND " AN_ORIGINAL " AND NOT EXISTS (SELECT 1 FROM music_tag_file f WHERE f.recycle_id = c.id) UNION"
		/* (Its library folder is gone: no look comes to it.) */
		" SELECT c.id FROM music_tag_original o JOIN import_recycle c ON c.id = o.recycle_id WHERE o.reason = 'root_removed'"
		" AND c.state = 'kept' AND c.remove_after IS NULL)"
		" SELECT c.id, c.owner_id, c.size, o.reason, extract(epoch FROM o.since)::bigint, c.original_path, c.recycle_path,"
		" v.name, t.title, o.label, coalesce(m.id, 0), coalesce(m.title_id, 0), rtrim(v.path, '/'),"
		" coalesce(extract(epoch FROM o.until), 0)::bigint FROM held h JOIN import_recycle c ON c.id = h.id"
		" LEFT JOIN music_tag_original o ON o.recycle_id = c.id LEFT JOIN volume v ON v.id = c.volume_id LEFT JOIN music_album m"
		" ON m.id = c.owner_id LEFT JOIN meta_title t ON t.id = m.title_id WHERE $1::bigint = 0 OR c.owner_id = $1::bigint"
		" ORDER BY c.owner_id, c.recycle_path, c.id", 1, params, rows, error);
}

gboolean
axis_music_fix_kept_end_rows(
	AxisDbConn   *conn,
	const gchar  *ids,
	gint64        keep_s,
	guint        *ended,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *keep = int_text(keep_s);
	const gchar *params[2] = { ids, keep };

	if (!axis_db_conn_exec(conn, "UPDATE import_recycle SET remove_after = now() + $2::bigint * interval '1 second', "
	        NOTHING_STANDS " WHERE id = ANY ($1::bigint[]) AND state = 'kept' AND remove_after IS NULL RETURNING id", 2, params,
	        &rows, error))
		return FALSE;
	*ended = axis_db_result_get_n_rows(rows);
	return TRUE;
}

/* ── The job ────────────────────────────────────────────────────── */

gboolean
axis_music_fix_release(
	AxisMusic       *self,
	AxisJobContext  *context,
	GError         **error
){
	g_autoptr(GHashTable) disks = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	g_autoptr(AxisDbResult) undone = NULL;
	g_autofree gchar *boot = NULL;
	const gchar *params[1];
	GCancellable *cancellable = context != NULL ? axis_job_context_get_cancellable(context) : NULL;
	const gint64 began = g_get_monotonic_time();
	guint let_go = 0;
	guint pass;
	guint i;

	g_return_val_if_fail(self != NULL, FALSE);

	if (!keep_forgotten(self, error) || !finish_looks(self, error) || !follow_disk(self, cancellable, error))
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
	/* The originals of removed albums, then those of the others. */
	for (pass = 0; pass < 2; pass++) {
		g_autoptr(AxisDbResult) rows = NULL;

		/* (The one album that can be written before a person's answer.) */
		if (pass == 1 && !axis_music_fix_tags_tried(self))
			break;
		if (!axis_db_pool_exec(self->pool, pass == 0 ? "SELECT 0, o.album_id, 0, c.volume_id FROM music_tag_original o JOIN"
		        " import_recycle c ON c.id = o.recycle_id WHERE o.album_id IS NOT NULL AND c.state = 'kept' AND c.remove_after"
		        " IS NULL GROUP BY o.album_id, c.volume_id HAVING max(o.until)"
		        " <= now() AND coalesce(max(o.looked_at) FILTER (WHERE o.reason IS NOT NULL), '-infinity') <= now() - " AGAIN
		        " ORDER BY max(o.until), o.album_id" :
		        "SELECT a.id, a.album_id, m.title_id, c.volume_id FROM music_tag_file f"
		        " JOIN music_tag_album a ON a.id = f.tag_album_id JOIN music_album m ON m.id = a.album_id JOIN import_recycle c"
		        " ON c.id = f.recycle_id WHERE " DUE " AND " NOT_LOOKED " GROUP BY a.id, a.album_id, m.title_id, c.volume_id"
		        " ORDER BY min(f.original_until), a.id", 0, NULL, &rows, error))
			return FALSE;
		for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
			g_autoptr(GError) local = NULL;
			const gint64 volume = row_int(rows, i, 3);

			if (g_hash_table_contains(disks, &volume))
				continue;
			if (g_get_monotonic_time() - began > JOB_US)
				break;
			if (g_cancellable_is_cancelled(cancellable)) {
				g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_CANCELLED, "The job was stopped.");
				return FALSE;
			}
			switch (release_album(self, cancellable, boot, rows, i, &let_go, &local)) {
			case WENT_WRONG:
				g_propagate_error(error, g_steal_pointer(&local));
				return FALSE;
			case SKIPPED:
				g_message("music: the originals of an album stay, since its songs could not be loaded: %s", local->message);
				break;
			case DISK_AWAY: {
				gint64 *key = g_new(gint64, 1);

				*key = volume;
				g_hash_table_add(disks, key);
				break;
			}
			default:
				break;
			}
		}
	}
	if (let_go > 0)
		g_message("music: Fix tags let go of %u %s, which the cleanup of the recycle folders removes", let_go, let_go == 1 ?
			"original" : "originals");
	return TRUE;
}
