/*
 * axis-music-fix-tags-run.c - Fix tags: a run, album by album
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 6, task 8.7; design.md section 13, A run, and one
 * file's write.)  The job music.tags_run writes the albums that a person
 * confirmed (axis_music_fix_run_confirm()), one after another, one file at a
 * time (axis-music-fix-write.c).  Nothing schedules a run and nothing here
 * makes one: without a row of music_tag_run that a person's yes made, the job
 * ends at once.
 *
 *  - An album is written whole or not at all.  Before its first file every
 *    check of the comparison is made again, by the comparison, and what is
 *    not as the plan says leaves the album as it is.  At the first file that
 *    is not written, the album's others get their originals back, last written
 *    first, and the run goes on with the next album.
 *  - An album that a crash or a stop of Axis cut short is taken up first, from
 *    what its files' names hold.  While Fix tags is off it is put back, since
 *    writing its other files would be a new write.
 *  - An undo that a person confirmed (axis_music_fix_undo_confirm()) goes the
 *    same way: album by album, each file's names exchanged back as when a run
 *    puts an album back.  No undo goes on beside a run.
 *  - Nothing waits inside the job but the rate after a file: when no album can
 *    be begun now, the job ends and is queued again.  So the release of
 *    originals (axis-music-fix-release.c), on the same queue, can give back the
 *    room that a run waits for.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "modules/music/axis-music-fix-write.h"
#include "modules/music/axis-music-move.h"

#include <string.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "import/axis-import.h"
#include "import/axis-import-watch.h"
#include "jobs/axis-job-error.h"
#include "jobs/axis-job-lifecycle.h"
#include "library/axis-library-name.h"
#include "storage/axis-volume-write.h"

/* An album whose file a program keeps open is tried so often in all; so is a
 * file that is put back. */
#define TRIES 3
/* How long until an album, a disk or a file that could not be had is looked
 * at again. */
#define AGAIN_S 600
/* And while a media server is to be told of its folder. */
#define NOTICE_S 60
#define DAY_S   G_GINT64_CONSTANT(86400)

typedef struct
{
	AxisMusic      *self;
	AxisJobContext *context;	/* nullable: the tests' */
	GCancellable   *cancellable;	/* nullable */
	gint64          id;
	gchar          *id_text;
	guint           groups;
	gboolean        partial;
	gboolean        keep_date;
	gint            window_start;
	gint            window_end;
	guint           rate_mb;
	guint           share;
	gboolean        stop;
	gboolean        undo;	/* the job takes back what a run wrote: @id is of music_tag_undo */
	gchar          *by;	/* who confirmed that */
	gchar          *boot;
	GHashTable     *away;	/* the ids of the disks that failed in this job */
	GHashTable     *full;	/* and Full, of those with no room for an album now */
} Run;

/* A disk on which no album is begun in this job, for want of room. */
typedef struct
{
	gchar  *said;
	gint64  wait_s;
} Full;

/* The album in hand. */
typedef struct
{
	gint64              row;	/* music_tag_album */
	gint64              album;
	gint64              title;
	gchar              *state;
	gchar              *reason;	/* nullable */
	gchar              *said;	/* nullable */
	gint                tries;
	AxisMusicFixWriter  w;
	GPtrArray          *songs;	/* AxisMusicFixSong, those of the run */
} Album;

typedef enum
{
	WENT_ON,	/* the album is over, or left for later; the run goes on */
	WENT_WRONG	/* with an error: the job ends */
} Went;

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

static void
set_text(
	gchar       **where,
	const gchar  *text
){
	gchar *copy = g_strdup(text);

	g_free(*where);
	*where = copy;
}

/* A job of the run, claimable after @delay_ms at the latest: one that is
 * queued for later comes forward, since a run that was stopped while it waited
 * for days leaves its own.  @turn is the other one of the
 * job that queues the next (axis-music-fix-walk.c, queue_job()); 2 for a
 * person's stop, which does not wait for either. */
static gboolean
queue_job(
	AxisDbConn  *conn,
	guint        turn,
	gint64       delay_ms,
	GError     **error
){
	g_autoptr(JsonObject) payload = json_object_new();
	g_autofree gchar *key = g_strdup_printf(AXIS_MUSIC_FIX_TAGS_KIND ":%u", turn);
	g_autofree gchar *delay = int_text(delay_ms);
	const gchar *params[2] = { key, delay };
	AxisJobSpec spec;

	json_object_set_int_member(payload, "turn", turn);
	memset(&spec, 0, sizeof(spec));
	spec.kind = AXIS_MUSIC_FIX_TAGS_KIND;
	spec.queue = AXIS_MUSIC_FIX_TAGS_QUEUE;
	spec.payload = payload;
	spec.delay_ms = delay_ms;
	spec.dedupe_key = key;
	spec.max_attempts = AXIS_MUSIC_FIX_TAGS_ATTEMPTS;
	return axis_job_enqueue(conn, &spec, NULL, NULL, error) &&
		axis_db_conn_exec(conn, "UPDATE job SET run_at = now() + $2::bigint * interval '1 millisecond' WHERE dedupe_key = $1"
			" AND state = 'queued' AND run_at > now() + $2::bigint * interval '1 millisecond'", 2, params, NULL, error);
}

gboolean
axis_music_fix_run_queue(
	AxisDbConn  *conn,
	gboolean     stop,
	GError     **error
){
	return queue_job(conn, stop ? 2 : 0, 0, error);
}

gboolean
axis_music_fix_run_wake(
	AxisMusic  *self,
	GError    **error
){
	g_autoptr(AxisDbResult) row = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	/* (Fix tags was switched off by some other way than its page: a run that
	 * waits for days is over now, not then.) */
	const gchar *params[1] = { axis_music_fix_tags(self) ? "true" : "false" };
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && axis_music_fix_lock_presses(conn, error) &&
		axis_db_conn_exec(conn, "SELECT 1 FROM (SELECT state, true AS run FROM music_tag_run UNION ALL SELECT state, false"
			" FROM music_tag_undo) x WHERE state IN ('waiting', 'running') AND NOT EXISTS"
			" (SELECT 1 FROM job WHERE kind = '" AXIS_MUSIC_FIX_TAGS_KIND "' AND (state = 'running' OR (state = 'queued'"
			" AND ($1::boolean OR NOT x.run OR run_at <= now() + interval '10 minutes'))))", 1, params, &row, error) &&
		(axis_db_result_get_n_rows(row) == 0 || queue_job(conn, 0, 0, error)) && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* ── An album in hand ───────────────────────────────────────────── */

static void
album_clear(Album *a)
{
	g_clear_pointer(&a->songs, g_ptr_array_unref);
	axis_music_fix_writer_close(&a->w);
	g_free(a->state);
	g_free(a->reason);
	g_free(a->said);
	memset(a, 0, sizeof(*a));
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(Album, album_clear)

/* Notes what the album waits for, and that it is looked at again in @wait_s;
 * nothing of it is done now. */
static gboolean
later_in(
	Run          *run,
	Album        *a,
	const gchar  *code,
	const gchar  *said,
	gboolean      count,
	gint64        wait_s,
	GError      **error
){
	g_autofree gchar *id = int_text(a->row);
	g_autofree gchar *wait = int_text(wait_s);
	const gchar *params[4] = { id, said, count ? "1" : "0", wait };

	g_info("music: Fix tags leaves an album for later (%s)", code);
	if (count)
		a->tries++;
	return axis_db_pool_exec(run->self->pool, "UPDATE music_tag_album SET run_try_at = now() + $4::bigint"
		" * interval '1 second', run_tries = run_tries + $3::integer, said = left($2, 1000) WHERE id = $1::bigint", 4,
		params, NULL, error);
}

static gboolean
later(
	Run          *run,
	Album        *a,
	const gchar  *code,
	const gchar  *said,
	gboolean      count,
	GError      **error
){
	return later_in(run, a, code, said, count, AGAIN_S, error);
}

static gboolean
abandon(
	Run          *run,
	Album        *a,
	const gchar  *said,
	GError      **error
);

static Went
undo_not(
	Run          *run,
	Album        *a,
	const gchar  *code,
	const gchar  *said,
	GError      **error
);

/* Whether the album's files are in hand: its names may be exchanged. */
static gboolean
in_hand(const Album *a)
{
	return strcmp(a->state, "writing") == 0 || strcmp(a->state, "putting_back") == 0;
}

/* Whether the album's tries are counted: a person wants the run, or the undo, to
 * end, and the album in hand holds it. */
static gboolean
must_end(
	const Run   *run,
	const Album *a
){
	return in_hand(a) && (run->stop || (!run->undo && !axis_music_fix_tags(run->self))) &&
		!axis_storage_is_read_only_mode(run->self->storage);
}

/* A song of the album in hand waits for a program that has it open.  It is waited
 * for as long as it takes, since its names must be read before they are let be;
 * but a person who stopped the run, or the undo, has its end: after the last try
 * the song is left as it is ("stuck").  *@left: that this is so; else the album
 * waits. */
static gboolean
song_wait(
	Run              *run,
	Album            *a,
	AxisMusicFixSong *s,
	gboolean         *left,
	GError          **error
){
	const gboolean ends = must_end(run, a);
	g_autofree gchar *code = NULL;

	*left = ends && a->tries + 1 >= TRIES;
	if (!*left)
		return later(run, a, "lease", s->said, ends, error);
	code = g_strdup(s->outcome != NULL ? s->outcome : "kept_open");
	return axis_music_fix_song_leave(&a->w, s, code, error) != AXIS_MUSIC_FIX_END_FAILED;
}

/* The album waits for its disk, or for its folder on it.  One that is in hand
 * holds the run, and imports and removals of it, so that a disk that never
 * comes back must have an end: once a person stopped the run, or switched Fix
 * tags off, it is tried so often more, and then left where it is.  (An undo
 * goes on while Fix tags is off.  Read-only storage is a person's to switch
 * off again, and says nothing of the disk.) */
static gboolean
disk_wait(
	Run          *run,
	Album        *a,
	const gchar  *said,
	GError      **error
){
	const gboolean ends = must_end(run, a);

	if (ends && a->tries + 1 >= TRIES)
		return abandon(run, a, said, error);
	return later(run, a, "disk", said, ends, error);
}

/* The album is not written, and none of its files was touched. */
static gboolean
not_written(
	Run          *run,
	Album        *a,
	const gchar  *reason,
	const gchar  *said,
	GError      **error
){
	g_autofree gchar *id = int_text(a->row);
	const gchar *params[3] = { id, reason, said };

	return axis_db_pool_exec(run->self->pool, "UPDATE music_tag_album SET state = 'not_written', reason = $2,"
		" said = left($3, 1000), ended_at = now(), run_try_at = NULL WHERE id = $1::bigint"
		" AND state IN ('planned', 'writing')", 3, params, NULL, error);
}

/* A disk that refused an act: none of its albums is begun in this job. */
static void
disk_away(
	Run         *run,
	const Album *a
){
	gint64 *away = g_new(gint64, 1);

	*away = a->w.volume;
	g_hash_table_add(run->away, away);
}

/* The library folder of a file of the album was removed from Axis: nothing of it
 * can be written or put back any more, now or later. */
static gboolean
root_removed(
	Run     *run,
	Album   *a,
	GError **error
){
	if (strcmp(a->state, "planned") == 0)
		return not_written(run, a, "root_removed", NULL, error);
	if (in_hand(a))
		return abandon(run, a, "Its library folder was removed from Axis.", error);
	if (a->w.conn == NULL) {
		a->w.conn = axis_db_pool_acquire(run->self->pool, error);
		if (a->w.conn == NULL)
			return FALSE;
	}
	return undo_not(run, a, "root_removed", NULL, error) == WENT_ON;
}

/* The songs f of the album $1 that an undo is about, each with the library folder
 * r that it is in now. */
#define UNDO_SONGS "FROM music_tag_file f LEFT JOIN library_file l ON l.id = f.library_file_id LEFT JOIN library_root r" \
	" ON r.id = coalesce(l.root_id, f.root_id) WHERE f.tag_album_id = $1::bigint AND f.step IS NOT NULL AND f.step <>" \
	" 'given_up'"

/* Holds the library folders of the album in Axis, for the transaction of its
 * connection: whoever removes one waits, and then finds the album in hand.
 * *@held: %FALSE when one is gone already; of an undo, when one is that was there
 * as the songs were loaded.  (Before the album's row, as the removal takes
 * them.) */
static gboolean
hold_roots(
	const Run  *run,
	Album      *a,
	gboolean   *held,
	GError    **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(a->row);
	const gchar *params[1] = { id };

	if (run->undo) {
		gint64 gone = 0;
		guint i;

		for (i = 0; i < a->songs->len; i++)
			gone += ((const AxisMusicFixSong *)g_ptr_array_index(a->songs, i))->root_path == NULL ? 1 : 0;
		if (!axis_db_conn_exec(a->w.conn, "SELECT 1 FROM library_root WHERE id IN (SELECT r.id " UNDO_SONGS ") ORDER BY id"
		        " FOR KEY SHARE", 1, params, NULL, error) ||
		    !axis_db_conn_exec(a->w.conn, "SELECT count(*) " UNDO_SONGS " AND r.id IS NULL", 1, params, &row, error))
			return FALSE;
		*held = row_int(row, 0, 0) == gone;
		return TRUE;
	}
	if (!axis_db_conn_exec(a->w.conn, "SELECT 1 FROM library_root WHERE id IN (SELECT root_id FROM music_tag_file WHERE"
	        " tag_album_id = $1::bigint AND verdict <> 'left') ORDER BY id FOR KEY SHARE", 1, params, NULL, error) ||
	    !axis_db_conn_exec(a->w.conn, "SELECT 1 FROM music_tag_file WHERE tag_album_id = $1::bigint AND verdict <> 'left'"
	        " AND root_id IS NULL LIMIT 1", 1, params, &row, error))
		return FALSE;
	*held = axis_db_result_get_n_rows(row) == 0;
	return TRUE;
}

/* The album's locks, tried once each, its disk and its songs.  *@had: %FALSE
 * when it waits (noted), or its disk is away. */
static gboolean
take(
	Run       *run,
	Album     *a,
	gboolean  *had,
	GError   **error
){
	g_autoptr(AxisDbResult) disks = NULL;
	g_autofree gchar *id = int_text(a->row);
	g_autofree gchar *said = NULL;
	const gchar *params[1] = { id };
	const gchar *busy = NULL;
	const Full *full;
	guint gone = 0;
	guint i;

	*had = FALSE;
	a->w.self = run->self;
	a->w.cancellable = run->cancellable;
	a->w.boot = run->boot;
	a->w.album = a->album;
	a->w.title = a->title;
	a->w.groups = run->groups;
	a->w.keep_date = run->keep_date;
	a->w.dir_mode = axis_import_watch_dir_mode(run->self->settings);
	a->w.retention_s = axis_music_recycle_retention(run->self);
	a->w.placeless = run->undo;
	if (!axis_db_pool_exec(run->self->pool, run->undo ? "SELECT DISTINCT r.volume_id " UNDO_SONGS
	        " AND (r.id IS NOT NULL OR f.step <> 'undone')" : "SELECT DISTINCT r.volume_id FROM music_tag_file f"
	        " LEFT JOIN library_root r ON r.id = f.root_id WHERE f.tag_album_id = $1::bigint AND f.verdict <> 'left'", 1,
	        params, &disks, error))
		return FALSE;
	/* (A library folder that was removed from Axis does not come back: an album
	 * that is made again has another row.  "Put back the files that can be" is
	 * for the songs in the others.) */
	for (i = 0; i < axis_db_result_get_n_rows(disks); i++) {
		if (row_int(disks, i, 0) != 0)
			a->w.volume = row_int(disks, i, 0);
		else if (!run->undo || !run->partial)
			return root_removed(run, a, error);
		else
			gone++;
	}
	if (gone > 0 && gone == axis_db_result_get_n_rows(disks))
		return root_removed(run, a, error);
	/* (Its files are exchanged and flushed on one disk, under one lock.) */
	if (axis_db_result_get_n_rows(disks) - gone != 1) {
		if (strcmp(a->state, "planned") == 0)
			return not_written(run, a, "several_disks", NULL, error);
		return disk_wait(run, a, "Its library folder is not there.", error);
	}
	if (g_hash_table_contains(run->away, &a->w.volume))
		return later(run, a, "disk", a->said, FALSE, error);
	/* (An album in hand has its room.) */
	full = strcmp(a->state, "planned") == 0 ? g_hash_table_lookup(run->full, &a->w.volume) : NULL;
	if (full != NULL)
		return later_in(run, a, "room", full->said, FALSE, full->wait_s, error);

	if (!axis_music_fix_writer_open(&a->w, &busy, &said, error))
		return FALSE;
	if (g_strcmp0(busy, "disk") == 0) {
		disk_away(run, a);
		return disk_wait(run, a, said, error);
	}
	if (busy != NULL)
		return later(run, a, busy, said, FALSE, error);
	/* (An undo finds a song where it is now, also in a folder that was renamed
	 * since; the run writes a song at its plan's place only.) */
	a->songs = axis_music_fix_songs_load(&a->w, a->row, run->undo, error);
	if (a->songs == NULL)
		return FALSE;
	for (i = a->songs->len; i > 0; i--) {
		const AxisMusicFixSong *s = g_ptr_array_index(a->songs, i - 1);

		if (run->undo ? s->step == AXIS_MUSIC_FIX_STEP_NONE || s->step == AXIS_MUSIC_FIX_STEP_GIVEN_UP : !s->wanted)
			g_ptr_array_remove_index(a->songs, i - 1);
	}
	*had = TRUE;
	return TRUE;
}

/* The album's state while its files are in hand. */
static gboolean
set_state(
	Album        *a,
	const gchar  *state,
	const gchar  *reason,
	const gchar  *said,
	GError      **error
){
	g_autofree gchar *id = int_text(a->row);
	const gchar *params[4] = { id, state, reason, said };

	set_text(&a->state, state);
	set_text(&a->reason, reason);
	set_text(&a->said, said);
	a->tries = 0;
	return axis_db_conn_exec(a->w.conn, "UPDATE music_tag_album SET state = $2, reason = $3, said = left($4, 1000),"
		" run_tries = 0, run_try_at = NULL WHERE id = $1::bigint", 4, params, NULL, error);
}

typedef struct
{
	Run         *run;
	Album       *a;
	const gchar *state;
	guint        written;
	guint        left;
	gboolean     leave;	/* its files are not reached: *@left is counted here */
} Ending;

static gboolean
ending_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Ending *e = data;
	const Album *a = e->a;
	const gboolean back = strcmp(e->state, "written") != 0;
	g_autofree gchar *id = int_text(a->row);
	g_autofree gchar *keep = int_text(MAX(a->w.retention_s, DAY_S));
	g_autofree gchar *label = axis_music_label_of(conn, a->title, error);
	g_autofree gchar *text = NULL;
	const gchar *params[4] = { id, e->state, back ? a->reason : NULL, back ? a->said : NULL };
	const gchar *hold[2] = { id, keep };

	if (label == NULL || (e->leave && !axis_music_fix_songs_leave(conn, a->row, &e->left, error)))
		return FALSE;
	if (e->leave)
		text = g_strdup_printf("Fix tags left the album where it was, since its files could not be reached: %u of them may "
			"have the new tags. %s", e->left, a->said != NULL ? a->said : "");
	else if (strcmp(e->state, "written") == 0)
		text = g_strdup_printf(a->songs != NULL && a->songs->len > 0 &&
			((const AxisMusicFixSong *)g_ptr_array_index(a->songs, 0))->old != NULL ?
			"Fix tags wrote the old values of an earlier run back into the tags of %u %s." :
			"Fix tags wrote the tags of %u %s.", e->written, e->written == 1 ? "file" : "files");
	else if (strcmp(e->state, "put_back") == 0)
		text = g_strdup_printf("Fix tags put the original files back. %s", a->said != NULL ? a->said : "");
	else
		text = g_strdup_printf("Fix tags left the album part written: %u of its files %s not have the original back. %s",
			e->left, e->left == 1 ? "does" : "do", a->said != NULL ? a->said : "");
	/* (Originals of an album left part written have no end of their period
	 * until a person chooses what becomes of it: to have it written whole by a
	 * later run is one choice, and ends the hold of the earlier one's.) */
	return axis_music_store_event(conn, a->album, a->title, label, strcmp(e->state, "put_back") == 0 ? "tags_put_back" :
			"tags_written", text, "Fix tags", 0, 0, error) &&
		(strcmp(e->state, "written") != 0 ||
		 axis_db_conn_exec(conn, "UPDATE music_tag_file SET original_until = now() + $2::bigint * interval '1 second'"
			" WHERE step IN ('settled', 'stuck') AND recycle_id IS NOT NULL AND (tag_album_id = $1::bigint OR (original_until IS NULL"
			" AND tag_album_id IN (SELECT o.id FROM music_tag_album o JOIN music_tag_album a ON a.album_id = o.album_id"
			" WHERE a.id = $1::bigint AND o.id < a.id AND o.state = 'part_written')))", 2, hold, NULL, error)) &&
		/* (A person's choice of an old value is used up by the undo that wrote
		 * it: the same other value, given again later, needs a new yes.) */
		axis_db_conn_exec(conn, "UPDATE music_tag_back b SET back = false, created_at = now() FROM music_tag_album a"
			" JOIN music_tag_run r ON r.id = a.run_id JOIN music_tag_file f ON f.tag_album_id = a.id AND f.step = 'settled'"
			" JOIN music_tag_file o ON o.tag_album_id = a.undoes AND o.music_file_id = f.music_file_id WHERE a.id = $1::bigint"
			" AND b.tag_file_id = o.id AND b.back AND EXISTS (SELECT 1 FROM music_tag_change c WHERE c.tag_file_id = f.id"
			" AND c.field = b.field AND c.action NOT IN ('same', 'kept') AND c.field_group = ANY (r.field_groups))", 1, hold, NULL,
			error) &&
		axis_db_conn_exec(conn, "UPDATE music_tag_album SET state = $2, reason = $3, said = left($4, 1000),"
			" ended_at = now(), run_try_at = NULL WHERE id = $1::bigint", 4, params, NULL, error);
}

/* The run lets go of an album in hand whose files do not come back: none of
 * them is touched, and their rows say which names to look at. */
static gboolean
abandon(
	Run          *run,
	Album        *a,
	const gchar  *said,
	GError      **error
){
	Ending e = { run, a, "part_written", 0, 0, TRUE };

	if (a->w.conn == NULL) {
		a->w.conn = axis_db_pool_acquire(run->self->pool, error);
		if (a->w.conn == NULL)
			return FALSE;
	}
	set_text(&a->reason, "not_reached");
	set_text(&a->said, said);
	g_message("music: Fix tags lets go of an album whose files do not come back: %s", said != NULL ? said : "");
	return axis_db_conn_transact(a->w.conn, "leaving an album of Fix tags", ending_work, &e, error);
}

static Went
put_back(
	Run     *run,
	Album   *a,
	GError **error
);

/* The same, begun because of @s after the album's @tries: what was waited for is
 * not waited for as often again. */
static Went
put_back_after(
	Run                     *run,
	Album                   *a,
	const AxisMusicFixSong  *s,
	gint                     tries,
	GError                 **error
){
	if (!set_state(a, "putting_back", s->outcome, s->said, error))
		return WENT_WRONG;
	a->tries = tries;
	return put_back(run, a, error);
}

/* Everything of the album is on its disk, as far as the disk says: only then
 * may the originals lose their temporary names. */
static gboolean
flush_disk(
	Run         *run,
	const Album *a
){
	const AxisMusicFixHooks *hooks = run->self->fix_hooks;

	if (hooks != NULL && hooks->flush_disk != NULL && hooks->flush_disk(hooks->read_data) != 0)
		return FALSE;
	return syncfs(axis_volume_guard_get_fd(a->w.guard)) == 0;
}

/* The album's end: its disk flushed, the originals' temporary names removed,
 * its record. */
static Went
finish(
	Run         *run,
	Album       *a,
	const gchar *state,
	GError     **error
){
	Ending e = { run, a, state, 0, 0, FALSE };
	const gint tries = a->tries;
	gboolean left;
	guint i;

	if (!axis_music_fix_point(run->self, "end", error))
		return WENT_WRONG;
	if (!flush_disk(run, a)) {
		disk_away(run, a);
		return disk_wait(run, a, "Its disk did not confirm the write.", error) ? WENT_ON : WENT_WRONG;
	}
	for (i = 0; i < a->songs->len; i++) {
		AxisMusicFixSong *s = g_ptr_array_index(a->songs, i);

		switch (axis_music_fix_song_settle(&a->w, s, error)) {
		case AXIS_MUSIC_FIX_END_FAILED:
			return WENT_WRONG;
		case AXIS_MUSIC_FIX_END_DISK:
			disk_away(run, a);
			return disk_wait(run, a, s->said, error) ? WENT_ON : WENT_WRONG;
		case AXIS_MUSIC_FIX_END_WAIT:
			if (!song_wait(run, a, s, &left, error))
				return WENT_WRONG;
			if (!left)
				return WENT_ON;
			/* fall through */
		case AXIS_MUSIC_FIX_END_GIVEN_UP:
		case AXIS_MUSIC_FIX_END_STUCK:
			/* (Found only now, by the last look at its names.) */
			if (strcmp(state, "written") == 0)
				return put_back_after(run, a, s, tries, error);
			if (s->step == AXIS_MUSIC_FIX_STEP_STUCK) {
				if (strcmp(e.state, "part_written") != 0) {
					set_text(&a->reason, s->outcome);
					set_text(&a->said, s->said);
				}
				e.state = "part_written";
				e.left++;
			}
			break;
		default:
			e.written += s->step == AXIS_MUSIC_FIX_STEP_SETTLED ? 1 : 0;
			e.left += s->step == AXIS_MUSIC_FIX_STEP_SETTLED && strcmp(state, "written") != 0 ? 1 : 0;
			break;
		}
	}
	if (!axis_music_fix_point(run->self, "settled", error) ||
	    !axis_db_conn_transact(a->w.conn, "recording an album of Fix tags", ending_work, &e, error))
		return WENT_WRONG;
	axis_music_fix_tell(&a->w, a->songs);
	return WENT_ON;
}

/* Every file of the album that Axis wrote gets its original back, last written
 * first; whatever is left of a write is taken up from its names first. */
static Went
put_back(
	Run     *run,
	Album   *a,
	GError **error
){
	guint left = 0;	/* files that could not be put back */
	guint i;

	for (i = a->songs->len; i > 0; i--) {
		AxisMusicFixSong *s = g_ptr_array_index(a->songs, i - 1);
		AxisMusicFixEnd end = axis_music_fix_song_recover(&a->w, s, error);
		gboolean written = FALSE;
		gboolean stays = FALSE;

		if (end == AXIS_MUSIC_FIX_END_WRITTEN) {
			written = TRUE;
			end = axis_music_fix_song_put_back(&a->w, s, error);
		}
		switch (end) {
		case AXIS_MUSIC_FIX_END_FAILED:
			return WENT_WRONG;
		case AXIS_MUSIC_FIX_END_DISK:
			disk_away(run, a);
			return disk_wait(run, a, s->said, error) ? WENT_ON : WENT_WRONG;
		case AXIS_MUSIC_FIX_END_WAIT:
			/* (A file that is whole stays after its last try.) */
			if (written && a->tries + 1 < TRIES)
				return later(run, a, "lease", s->said, TRUE, error) ? WENT_ON : WENT_WRONG;
			if (!written && !song_wait(run, a, s, &stays, error))
				return WENT_WRONG;
			if (!written && !stays)
				return WENT_ON;
			left++;
			break;
		case AXIS_MUSIC_FIX_END_WRITTEN:
		case AXIS_MUSIC_FIX_END_STUCK:
			left++;
			break;
		default:
			break;
		}
		if (left > 0 && (end == AXIS_MUSIC_FIX_END_WRITTEN || end == AXIS_MUSIC_FIX_END_STUCK ||
		    end == AXIS_MUSIC_FIX_END_WAIT) && s->said != NULL)
			set_text(&a->said, s->said);
	}
	return finish(run, a, left > 0 ? "part_written" : "put_back", error);
}

/* ── The next album ─────────────────────────────────────────────── */

static void
full_free(gpointer data)
{
	Full *full = data;

	g_free(full->said);
	g_free(full);
}

/* No album of @a's disk is begun in this job. */
static gboolean
no_room(
	Run          *run,
	Album        *a,
	const gchar  *said,
	gint64        wait_s,
	GError      **error
){
	Full *full = g_new0(Full, 1);
	gint64 *volume = g_new(gint64, 1);

	full->said = g_strdup(said);
	full->wait_s = wait_s;
	*volume = a->w.volume;
	g_hash_table_replace(run->full, volume, full);
	return later_in(run, a, "room", said, FALSE, wait_s, error);
}

/* Whether the album's new files, of @needs bytes, have room on its disk now
 * (design.md section 13, Room on the disk): *@fits.  When not, what becomes of
 * the album is recorded. */
static gboolean
has_room(
	Run       *run,
	Album     *a,
	guint64    needs,
	gboolean  *fits,
	GError   **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisVolumeInfo) info = axis_storage_get_volume(run->self->storage, a->w.volume);
	const gchar *name = info != NULL ? info->name : "its disk";
	const guint64 floor_bytes = axis_music_fix_floor_bytes(run->self);
	g_autofree gchar *volume = int_text(a->w.volume);
	g_autofree gchar *noted = NULL;
	g_autofree gchar *said = NULL;
	const gchar *params[3] = { run->id_text, volume, NULL };
	AxisMusicFixHeld held;
	AxisMusicFixRoom room;
	struct statvfs disk;
	guint64 available;
	gboolean imports;
	gboolean paused;
	guint64 all;

	*fits = FALSE;
	if (fstatvfs(axis_volume_guard_get_fd(a->w.guard), &disk) != 0) {
		disk_away(run, a);
		return later(run, a, "disk", "The room on its disk cannot be read.", FALSE, error);
	}
	available = (guint64)disk.f_bavail * disk.f_frsize;
	if (!axis_music_fix_held(run->self, a->w.volume, &held, error))
		return FALSE;
	/* The room that the run found when it first came to the disk, so that what
	 * others take of it later is seen; and an import that waits for room. */
	noted = int_text((gint64)MIN(axis_music_fix_all_room(available, floor_bytes, held.bytes), (guint64)G_MAXINT64));
	params[2] = noted;
	if (!axis_db_pool_exec(run->self->pool, "INSERT INTO music_tag_run_disk (run_id, volume_id, room) VALUES ($1::bigint,"
	        " $2::bigint, $3::bigint) ON CONFLICT DO NOTHING", 3, params, NULL, error) ||
	    !axis_db_pool_exec(run->self->pool, "SELECT room, (EXISTS (SELECT 1 FROM import WHERE state = 'waiting' AND reason ="
	        " 'no_space' AND dest_volume_id = $2::bigint))::integer FROM music_tag_run_disk WHERE run_id = $1::bigint AND"
	        " volume_id = $2::bigint", 2, params, &row, error))
		return FALSE;
	all = (guint64)MAX(row_int(row, 0, 0), 0);
	imports = row_int(row, 0, 1) != 0;
	room = axis_music_fix_run_room_of(all, available, floor_bytes, held.bytes, needs, run->share);
	/* (An album that never fits is no reason to pause.) */
	paused = room != AXIS_MUSIC_FIX_ROOM_NEVER && (imports || room == AXIS_MUSIC_FIX_ROOM_DISK);
	params[2] = paused ? "true" : "false";
	if (!axis_db_pool_exec(run->self->pool, "UPDATE music_tag_run_disk SET paused = $3::boolean WHERE run_id = $1::bigint"
	        " AND volume_id = $2::bigint AND paused <> $3::boolean", 3, params, NULL, error))
		return FALSE;
	if (room == AXIS_MUSIC_FIX_ROOM_NEVER)
		return not_written(run, a, "never_fits", NULL, error);
	if (paused) {
		said = g_strdup_printf(imports ? "An import waits for room on %s, so Fix tags takes none there now." :
			"%s needs its room for imports: something else took the room that Fix tags leaves free there.", name);
		return no_room(run, a, said, AGAIN_S, error);
	}
	if (room == AXIS_MUSIC_FIX_ROOM_SHARE) {
		/* (Would it have room once every original there is gone whose period
		 * ends?  Those of an album left part written have none, and a run that
		 * waited for them would wait for good.) */
		if (axis_music_fix_run_room_of(all, available + held.ending, floor_bytes, held.bytes - held.ending, needs,
		        run->share) != AXIS_MUSIC_FIX_ROOM_FITS)
			return not_written(run, a, "share_full", NULL, error);
		said = g_strdup_printf("Fix tags keeps as many originals on %s as it may. The next album there waits until enough of "
			"them are removed.", name);
		return no_room(run, a, said, held.first_s > 0 ? held.first_s : AGAIN_S, error);
	}
	*fits = TRUE;
	return TRUE;
}

/* Whether the album's checks hold now, before anything of it is written:
 * *@ready.  When not, what becomes of it is recorded. */
static gboolean
check(
	Run       *run,
	Album     *a,
	gboolean  *ready,
	gchar    **state,
	GError   **error
){
	guint64 needs = 0;
	gboolean same = FALSE;
	gboolean fits = FALSE;
	guint i;

	*ready = FALSE;
	if (a->songs->len == 0)
		return not_written(run, a, "nothing_left", NULL, error);
	for (i = 0; i < a->songs->len; i++) {
		const AxisMusicFixSong *s = g_ptr_array_index(a->songs, i);

		needs += (guint64)s->size;
		/* (section 13, R10: what a write takes from the song's track is only
		 * as true as the song's place on it.) */
		if (s->track_writes && s->track_by == NULL) {
			g_autofree gchar *name = axis_library_name_display(s->rel_path);

			return not_written(run, a, "track_not_sure", name, error);
		}
	}
	if (!has_room(run, a, needs, &fits, error))
		return FALSE;
	if (!fits)
		return TRUE;
	/* Every check of the comparison, by the comparison. */
	if (!axis_music_fix_compare_again(run->self, a->row, run->cancellable, &same, state, error))
		return FALSE;
	if (!same)
		return not_written(run, a, "changed_since_plan", NULL, error);
	for (i = 0; i < a->songs->len; i++) {
		AxisMusicFixSong *s = g_ptr_array_index(a->songs, i);

		switch (axis_music_fix_song_try(&a->w, s, error)) {
		case AXIS_MUSIC_FIX_END_AGAIN:
			break;
		case AXIS_MUSIC_FIX_END_WAIT:
			if (a->tries + 1 >= TRIES)
				return not_written(run, a, "kept_open", s->said, error);
			return later(run, a, "lease", s->said, TRUE, error);
		case AXIS_MUSIC_FIX_END_GIVEN_UP:
			return not_written(run, a, "changed_since_plan", s->said, error);
		case AXIS_MUSIC_FIX_END_DISK:
			disk_away(run, a);
			return later(run, a, "disk", s->said, FALSE, error);
		default:
			return FALSE;
		}
	}
	*ready = TRUE;
	return TRUE;
}

/* The album's files are between two names.  A rename that goes on is waited for.
 * One that is over, and left a file whose names are both taken, has no end but a
 * person's: such an album is left out after some tries, so that the run goes on
 * and ends. */
static gboolean
rename_part(
	Run     *run,
	Album   *a,
	GError **error
){
	g_autoptr(GPtrArray) parts = NULL;
	g_autofree gchar *where = g_strdup_printf("a.album_id = %" G_GINT64_FORMAT " AND " AXIS_LIBRARY_RENAMES_LEFT, a->album);
	g_autofree gchar *said = NULL;

	if (!axis_library_renames_list(NULL, a->w.conn, 0, where, &parts, error))
		return FALSE;
	if (parts->len == 0)
		return later(run, a, "rename", "Rename albums has its files in hand.", FALSE, error);
	said = axis_library_renames_text(g_ptr_array_index(parts, 0), 3, FALSE);
	if (a->tries + 1 < TRIES)
		return later(run, a, "rename", "Rename albums renamed its files only in part, and tries again.", TRUE, error);
	return run->undo ? undo_not(run, a, "renamed_in_part", said, error) == WENT_ON :
		not_written(run, a, "renamed_in_part", said, error);
}

/* Whether the album waits for Rename albums (noted), or is left out since that
 * left it in part: its files are between two names, or a media server is still
 * to be told of the names that they got. */
static gboolean
rename_first(
	Run       *run,
	Album     *a,
	gboolean  *waits,
	GError   **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *album = int_text(a->album);
	const gchar *params[1] = { album };
	guint i;

	if (!axis_music_move_in_hand(a->w.conn, a->album, waits, error))
		return FALSE;
	if (*waits)
		return rename_part(run, a, error);
	if (!axis_db_conn_exec(a->w.conn, "SELECT 1 FROM music_move_album WHERE album_id = $1::bigint AND state = 'moved'"
	        " AND ended_at > now() - interval '1 day' LIMIT 1", 1, params, &row, error))
		return FALSE;
	for (i = 0; axis_db_result_get_n_rows(row) > 0 && i < a->songs->len && !*waits; i++) {
		const AxisMusicFixSong *s = g_ptr_array_index(a->songs, i);

		if (s->folder != NULL && !axis_music_fix_notice_waits(&a->w, s->folder, waits, error))
			return FALSE;
	}
	return !*waits || later_in(run, a, "notice", "The media servers are told of its new names first.", FALSE, NOTICE_S, error);
}

/* Whether the album's files are being replaced on a person's word (task 8.15),
 * and what becomes of it is noted: it waits for that while it goes on by itself,
 * and is left out when it waits for a person, which can last for days. */
static gboolean
replace_first(
	Run       *run,
	Album     *a,
	gboolean  *waits,
	GError   **error
){
	AxisMusicReplacing replacing = AXIS_MUSIC_REPLACING_NOT;

	if (!axis_music_replacing(a->w.conn, a->album, &replacing, error))
		return FALSE;
	*waits = replacing != AXIS_MUSIC_REPLACING_NOT;
	if (replacing == AXIS_MUSIC_REPLACING_GOES_ON)
		return later(run, a, "replace", AXIS_MUSIC_REPLACING_WAITS, FALSE, error);
	if (replacing == AXIS_MUSIC_REPLACING_STANDS)
		return run->undo ? undo_not(run, a, AXIS_MUSIC_REPLACING_CODE, NULL, error) == WENT_ON :
			not_written(run, a, AXIS_MUSIC_REPLACING_CODE, NULL, error);
	return TRUE;
}

/* The album is Axis's to write, from here until its end: decided under its
 * row's lock, which an import, a comparison and a removal of it take too, and
 * under the run's, which Stop takes.  The checks before it took their time: a
 * run that was stopped meanwhile, or may not write any more, leaves the album
 * planned, and go() says what comes of the run. */
static gboolean
begin(
	Run          *run,
	Album        *a,
	const gchar  *state,
	gboolean     *begun,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(a->row);
	g_autofree gchar *every = axis_music_fix_tags_keep_array(run->self);
	const gchar *params[4] = { id, every, run->partial ? "true" : "false", run->id_text };
	const gchar *run_params[1] = { run->id_text };
	g_autoptr(AxisDbResult) goes_on = NULL;
	AxisMusicReplacing replacing = AXIS_MUSIC_REPLACING_NOT;
	gboolean may = FALSE;
	gboolean held = FALSE;
	gboolean writes = FALSE;
	gboolean same = FALSE;
	gboolean ok;

	*begun = FALSE;
	ok = axis_db_conn_begin(a->w.conn, error) &&
		axis_db_conn_exec(a->w.conn, "SELECT 1 FROM music_tag_run WHERE id = $1::bigint AND state = 'running'"
			" AND NOT stop_asked FOR SHARE", 1, run_params, &goes_on, error);
	may = ok && axis_db_result_get_n_rows(goes_on) == 1 && axis_music_fix_may_write(run->self, NULL);
	if (ok && !may) {
		axis_db_conn_rollback(a->w.conn, NULL);
		return TRUE;
	}
	ok = ok && hold_roots(run, a, &held, error) && axis_music_fix_album_written(a->w.conn, a->album, &writes, error) &&
		axis_music_replacing(a->w.conn, a->album, &replacing, error) &&
		axis_music_fix_album_as_read(a->w.conn, a->album, state, &same, error);
	if (ok && replacing != AXIS_MUSIC_REPLACING_NOT) {
		/* (Confirmed since replace_first() asked, which is asked again.) */
		axis_db_conn_rollback(a->w.conn, NULL);
		return later(run, a, "replace", AXIS_MUSIC_REPLACING_WAITS, FALSE, error);
	}
	if (ok && held && !writes && same) {
		ok = axis_db_conn_exec(a->w.conn, "UPDATE music_tag_album a SET state = 'writing', said = NULL, run_tries = 0,"
			" run_try_at = NULL FROM music_album m WHERE a.id = $1::bigint AND m.id = a.album_id AND a.state = 'planned'"
			" AND a.run_id = $4::bigint AND NOT m.tags_skipped AND " AXIS_MUSIC_WEB_TAGS_KEEP_SQL("$2")
			" AND ($3::boolean OR NOT " AXIS_MUSIC_WEB_TAGS_LEFT_SQL ") RETURNING a.id", 4, params, &row, error);
		*begun = ok && axis_db_result_get_n_rows(row) == 1;
	}
	ok = ok && axis_db_conn_commit(a->w.conn, error);
	if (!ok) {
		axis_db_conn_rollback(a->w.conn, NULL);
		*begun = FALSE;
		return FALSE;
	}
	if (*begun)
		set_text(&a->state, "writing");
	return *begun || not_written(run, a, held ? "changed_since_plan" : "root_removed", NULL, error);
}

static gboolean
stopping(
	Run     *run,
	GError **error
){
	if (!g_cancellable_is_cancelled(run->cancellable))
		return FALSE;
	g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_CANCELLED, "The run was stopped.");
	return TRUE;
}

/* After a file of @bytes that took @took_us: the time that keeps the run under
 * its rate.  No lease is held. */
static void
rest(
	Run    *run,
	gint64  bytes,
	gint64  took_us
){
	const gint64 wait_ms = (axis_music_fix_run_seconds(bytes, 0, run->rate_mb) * G_USEC_PER_SEC - took_us) / 1000;

	if (run->context != NULL && wait_ms > 0 && bytes > (gint64)run->rate_mb * 1000 * 1000 / 5)
		(void)axis_job_context_wait(run->context, (guint)MIN(wait_ms, 3600 * 1000));
}

static void
progress(
	Run         *run,
	const Album *a,
	guint        file
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *text = NULL;
	const gchar *params[1] = { run->id_text };
	gint64 all;
	gint64 done;

	if (run->context == NULL || !axis_db_pool_exec(run->self->pool, "SELECT count(*), count(*) FILTER (WHERE state NOT IN"
	    " ('planned', 'writing', 'putting_back')) FROM music_tag_album WHERE run_id = $1::bigint", 1, params, &row, NULL))
		return;
	all = row_int(row, 0, 0);
	done = row_int(row, 0, 1);
	text = g_strdup_printf("Writing tags: album %" G_GINT64_FORMAT " of %" G_GINT64_FORMAT ", file %u of %u", done + 1, all,
		file, a->songs->len);
	axis_job_context_set_progress(run->context, all > 0 ? (gdouble)done / (gdouble)all : 0, text);
}

/* The album in the state "writing": its files, one after another. */
static Went
write_files(
	Run      *run,
	Album    *a,
	gboolean  taken_up,
	GError  **error
){
	const gint tries = a->tries;
	gboolean any = FALSE;
	gboolean left = FALSE;
	guint i;

	for (i = 0; i < a->songs->len; i++) {
		AxisMusicFixSong *s = g_ptr_array_index(a->songs, i);
		const gint64 began = g_get_monotonic_time();
		AxisMusicFixEnd end;

		if (stopping(run, error))
			return WENT_WRONG;
		progress(run, a, i + 1);
		end = axis_music_fix_song_recover(&a->w, s, error);
		/* (A song whose write was cut short, or none was begun of.  An album
		 * found in hand while Fix tags may not write is not written on.) */
		if (end == AXIS_MUSIC_FIX_END_AGAIN) {
			if (taken_up && !axis_music_fix_may_write(run->self, NULL))
				return set_state(a, "putting_back", "switched_off", NULL, error) ? put_back(run, a, error) : WENT_WRONG;
			end = axis_music_fix_song_write(&a->w, s, error);
		}
		switch (end) {
		case AXIS_MUSIC_FIX_END_WRITTEN:
			any = TRUE;
			rest(run, s->size, g_get_monotonic_time() - began);
			break;
		case AXIS_MUSIC_FIX_END_FAILED:
			return WENT_WRONG;
		case AXIS_MUSIC_FIX_END_WAIT:
			/* Its write is taken up from its names, once they can be had. */
			if (s->step != AXIS_MUSIC_FIX_STEP_NONE) {
				if (!song_wait(run, a, s, &left, error))
					return WENT_WRONG;
				return left ? put_back_after(run, a, s, tries, error) : WENT_ON;
			}
			/* Opened since the album's start looked: nothing is written yet,
			 * and the album waits as it would have then. */
			if (!any) {
				g_autofree gchar *said = g_strdup(s->said);
				g_autofree gchar *row_id = int_text(a->row);

				if (a->tries + 1 >= TRIES)
					return not_written(run, a, "kept_open", said, error) ? WENT_ON : WENT_WRONG;
				return axis_db_conn_exec(a->w.conn, "UPDATE music_tag_album SET state = 'planned' WHERE id = $1::bigint",
						1, (const gchar *[]){ row_id }, NULL, error) &&
					later(run, a, "lease", said, TRUE, error) ? WENT_ON : WENT_WRONG;
			}
			return set_state(a, "putting_back", s->outcome, s->said, error) ? put_back(run, a, error) : WENT_WRONG;
		case AXIS_MUSIC_FIX_END_DISK:
			disk_away(run, a);
			return set_state(a, "putting_back", s->outcome, s->said, error) &&
				disk_wait(run, a, s->said, error) ? WENT_ON : WENT_WRONG;
		default:
			return set_state(a, "putting_back", s->outcome != NULL ? s->outcome : "names_changed", s->said, error) ?
				put_back(run, a, error) : WENT_WRONG;
		}
	}
	return finish(run, a, "written", error);
}

/* The album of @rows' row 0. */
static void
album_of(
	Album        *a,
	AxisDbResult *rows
){
	memset(a, 0, sizeof(*a));
	a->row = row_int(rows, 0, 0);
	a->album = row_int(rows, 0, 1);
	a->title = row_int(rows, 0, 2);
	a->state = g_strdup(axis_db_result_get_text(rows, 0, 3));
	a->reason = g_strdup(axis_db_result_get_text(rows, 0, 4));
	a->said = g_strdup(axis_db_result_get_text(rows, 0, 5));
	a->tries = (gint)row_int(rows, 0, 6);
}

#define ALBUM_COLUMNS "a.id, a.album_id, m.title_id, a.state, a.reason, a.said, a.run_tries"

/* One album of the run, whatever its state: in hand, or planned. */
static Went
one_album(
	Run          *run,
	AxisDbResult *rows,
	GError      **error
){
	g_auto(Album) a;
	g_autofree gchar *state = NULL;
	gboolean had = FALSE;
	gboolean waits = FALSE;
	gboolean ready = FALSE;
	gboolean begun = FALSE;

	album_of(&a, rows);
	if (!take(run, &a, &had, error))
		return WENT_WRONG;
	if (!had)
		return WENT_ON;
	if (strcmp(a.state, "writing") == 0)
		return write_files(run, &a, TRUE, error);
	if (strcmp(a.state, "putting_back") == 0)
		return put_back(run, &a, error);
	if (!rename_first(run, &a, &waits, error))
		return WENT_WRONG;
	if (waits)
		return WENT_ON;
	if (!replace_first(run, &a, &waits, error))
		return WENT_WRONG;
	if (waits)
		return WENT_ON;
	if (!check(run, &a, &ready, &state, error))
		return WENT_WRONG;
	if (!ready)
		return WENT_ON;
	if (!axis_music_fix_point(run->self, "checked", error) || !begin(run, &a, state, &begun, error))
		return WENT_WRONG;
	if (!begun)
		return WENT_ON;
	if (!axis_music_fix_point(run->self, "begun", error))
		return WENT_WRONG;
	return write_files(run, &a, FALSE, error);
}

/* ── An undo ────────────────────────────────────────────────────── */

typedef struct
{
	Run         *run;
	Album       *a;
	const gchar *state;
	const gchar *left;	/* why a file did not go back, nullable */
	guint        back;	/* files that are the original again */
	guint        stay;	/* and that are not */
	const gchar *but;	/* of one that is the original, but not as Axis knew it, nullable */
} Undone;

static gboolean
undone_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Undone *u = data;
	const Album *a = u->a;
	const gboolean part = strcmp(u->state, "part_written") == 0;
	const gboolean over = strcmp(u->state, "written") != 0 && strcmp(u->state, "undone") != 0 && !part;
	const gchar *said = a->said != NULL ? a->said : "";
	g_autofree gchar *id = int_text(a->row);
	g_autofree gchar *label = axis_music_label_of(conn, a->title, error);
	g_autofree gchar *text = NULL;
	const gchar *params[5] = { id, u->state, part ? a->reason != NULL ? a->reason : "undo_in_part" : NULL,
		u->left != NULL ? a->said : NULL, u->left };

	if (label == NULL)
		return FALSE;
	/* (The album was put back some other way meanwhile, which its history says:
	 * its state and reason are of that.) */
	if (over)
		return axis_db_conn_exec(conn, "UPDATE music_tag_album SET undo_over = now(), run_tries = 0, run_try_at = NULL"
			" WHERE id = $1::bigint", 1, params, NULL, error);
	if (u->left == NULL)
		text = g_strdup_printf("The tags that Axis wrote were taken back: %u %s the original again.%s%s", u->back, u->back == 1 ?
			"file is" : "files are", u->but != NULL ? " " : "", u->but != NULL ? u->but : "");
	else if (u->back == 0)
		text = g_strdup_printf("The tags that Axis wrote were not taken back, and no file was changed. %s", said);
	else
		text = g_strdup_printf("The tags that Axis wrote were taken back in part: %u %s the original again, and %u %s not. "
			"%s%s%s", u->back, u->back == 1 ? "file is" : "files are", u->stay, u->stay == 1 ? "is" : "are", said,
			u->but != NULL ? " " : "", u->but != NULL ? u->but : "");
	/* (What is left of an album in part has no end of its period, as after a
	 * run: a person chooses what becomes of it.) */
	return axis_music_store_event(conn, a->album, a->title, label, "tags_put_back", text, u->run->by, 0, 0, error) &&
		(!part || axis_db_conn_exec(conn, "UPDATE music_tag_file SET original_until = NULL WHERE tag_album_id = $1::bigint", 1,
			params, NULL, error)) &&
		axis_db_conn_exec(conn, "UPDATE music_tag_album SET state = $2, reason = $3, said = left($4, 1000),"
			" undo_left = $5, undo_over = now(), run_tries = 0, run_try_at = NULL WHERE id = $1::bigint", 5, params, NULL, error);
}

/* The undo is over with the album; @left: why it did not end with every
 * original in its place, or %NULL. */
static Went
undo_finish(
	Run          *run,
	Album        *a,
	const gchar  *left,
	GError      **error
){
	Undone u = { run, a, "undone", left, 0, 0, NULL };
	gboolean stuck = FALSE;
	gboolean stays;
	guint i;

	if (!axis_music_fix_point(run->self, "end", error))
		return WENT_WRONG;
	if (!flush_disk(run, a)) {
		disk_away(run, a);
		return disk_wait(run, a, "Its disk did not confirm the write.", error) ? WENT_ON : WENT_WRONG;
	}
	for (i = 0; i < a->songs->len; i++) {
		AxisMusicFixSong *s = g_ptr_array_index(a->songs, i);

		if (s->step == AXIS_MUSIC_FIX_STEP_UNDONE && s->root_path != NULL) {
			switch (axis_music_fix_song_settle(&a->w, s, error)) {
			case AXIS_MUSIC_FIX_END_FAILED:
				return WENT_WRONG;
			case AXIS_MUSIC_FIX_END_DISK:
				disk_away(run, a);
				return disk_wait(run, a, s->said, error) ? WENT_ON : WENT_WRONG;
			case AXIS_MUSIC_FIX_END_WAIT:
				if (!song_wait(run, a, s, &stays, error))
					return WENT_WRONG;
				if (!stays)
					return WENT_ON;
				break;
			default:
				break;
			}
		}
		if (s->step == AXIS_MUSIC_FIX_STEP_UNDONE) {
			u.back++;
			if (u.but == NULL && (g_strcmp0(s->outcome, "written_since") == 0 || g_strcmp0(s->outcome, "original_damaged") == 0))
				u.but = s->said;
			continue;
		}
		u.stay++;
		stuck = stuck || s->step == AXIS_MUSIC_FIX_STEP_STUCK;
		if (u.left == NULL) {
			u.left = s->outcome != NULL ? s->outcome : "names_changed";
			set_text(&a->said, s->said);
		}
	}
	/* (An album that was whole is so again when nothing of it went back.  One
	 * that the run left in part has its reason still.) */
	if (u.stay > 0)
		u.state = u.back == 0 && !stuck && a->reason == NULL ? "written" : "part_written";
	if (!axis_music_fix_point(run->self, "settled", error) ||
	    !axis_db_conn_transact(a->w.conn, "recording an undo of Fix tags", undone_work, &u, error))
		return WENT_WRONG;
	if (u.back > 0)
		axis_music_fix_tell(&a->w, a->songs);
	return WENT_ON;
}

/* The album stays as the run left it: nothing of it was begun. */
static Went
undo_not(
	Run          *run,
	Album        *a,
	const gchar  *code,
	const gchar  *said,
	GError      **error
){
	Undone u = { run, a, a->state, code, 0, 0, NULL };

	set_text(&a->said, said != NULL ? said : axis_music_fix_file_reason_words(code));
	return axis_db_conn_transact(a->w.conn, "recording an undo of Fix tags", undone_work, &u, error) ? WENT_ON : WENT_WRONG;
}

/* The album is the undo's, decided under its lock as a run's begin().  *@why:
 * why not, or %NULL; without a reason and not begun, the undo was stopped. */
static gboolean
undo_begin(
	Run          *run,
	Album        *a,
	gboolean     *begun,
	const gchar **why,
	GError      **error
){
	g_autoptr(AxisDbResult) goes_on = NULL;
	g_autoptr(AxisDbResult) imports = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(a->row);
	g_autofree gchar *album = int_text(a->album);
	const gchar *params[2] = { id, run->id_text };
	const gchar *undo[1] = { run->id_text };
	const gchar *of[1] = { album };
	AxisMusicReplacing replacing = AXIS_MUSIC_REPLACING_NOT;
	gboolean renames = FALSE;
	gboolean writes = FALSE;
	gboolean held = FALSE;
	gboolean ok;

	*begun = FALSE;
	*why = NULL;
	ok = axis_db_conn_begin(a->w.conn, error) &&
		axis_db_conn_exec(a->w.conn, "SELECT 1 FROM music_tag_undo WHERE id = $1::bigint AND state = 'running'"
			" AND NOT stop_asked FOR SHARE", 1, undo, &goes_on, error);
	if (ok && (axis_db_result_get_n_rows(goes_on) == 0 || axis_storage_is_read_only_mode(run->self->storage))) {
		axis_db_conn_rollback(a->w.conn, NULL);
		return TRUE;
	}
	/* (An import asks for the same lock once it runs, and waits.) */
	ok = ok && hold_roots(run, a, &held, error) && axis_music_fix_album_written(a->w.conn, a->album, &writes, error) &&
		axis_db_conn_exec(a->w.conn, "SELECT 1 FROM import WHERE module = '" AXIS_MUSIC_MODULE_ID "' AND owner_id = $1::bigint"
			" AND state = 'running' LIMIT 1", 1, of, &imports, error);
	ok = ok && axis_music_move_in_hand(a->w.conn, a->album, &renames, error) &&
		axis_music_replacing(a->w.conn, a->album, &replacing, error);
	if (ok && !held) {
		/* (The files in the other library folders may still go back: the album
		 * is looked at again, at once.) */
		*why = run->partial ? NULL : "root_removed";
	} else if (ok && axis_db_result_get_n_rows(imports) > 0) {
		*why = "import_running";
	} else if (ok && replacing != AXIS_MUSIC_REPLACING_NOT) {
		/* (Confirmed since replace_first() asked, which is asked again.) */
		*why = AXIS_MUSIC_REPLACING_CODE;
	} else if (ok && renames) {
		*why = "rename_in_hand";
	} else if (ok) {
		ok = axis_db_conn_exec(a->w.conn, "UPDATE music_tag_album a SET state = 'putting_back', run_tries = 0,"
			" run_try_at = NULL WHERE a.id = $1::bigint AND a.undo_id = $2::bigint AND a.undo_over IS NULL"
			" AND a.state IN ('written', 'part_written') AND NOT EXISTS (SELECT 1 FROM music_tag_album n"
			"  WHERE n.album_id = a.album_id AND n.id > a.id AND n.run_id IS NOT NULL"
			"  AND n.state IN ('written', 'part_written', 'writing', 'putting_back')) RETURNING a.id", 2, params, &row, error);
		*begun = ok && axis_db_result_get_n_rows(row) == 1;
		if (ok && !*begun)
			*why = "later_run";
	}
	ok = ok && axis_db_conn_commit(a->w.conn, error);
	if (!ok) {
		axis_db_conn_rollback(a->w.conn, NULL);
		*begun = FALSE;
		return FALSE;
	}
	if (*begun) {
		set_text(&a->state, "putting_back");
		a->tries = 0;
	}
	return TRUE;
}

/* One album of the undo: in hand, or still as the run left it.  Its files get
 * their originals back, last written first.  At the first that does not, the
 * rest stay too, but for "Put back the files that can be". */
static Went
undo_album(
	Run          *run,
	AxisDbResult *rows,
	GError      **error
){
	g_auto(Album) a;
	const gchar *left = NULL;
	const gchar *code;
	gboolean had = FALSE;
	guint can = 0;
	guint i;

	album_of(&a, rows);
	if (!take(run, &a, &had, error))
		return WENT_WRONG;
	if (!had)
		return WENT_ON;
	if (!in_hand(&a)) {
		const gboolean stands = strcmp(a.state, "written") == 0 || strcmp(a.state, "part_written") == 0;
		const gchar *why = NULL;
		g_autofree gchar *said = NULL;
		gboolean waits = FALSE;
		gboolean begun = FALSE;

		if (!rename_first(run, &a, &waits, error))
			return WENT_WRONG;
		if (waits)
			return WENT_ON;
		if (!replace_first(run, &a, &waits, error))
			return WENT_WRONG;
		if (waits)
			return WENT_ON;
		if (!stands)
			return undo_not(run, &a, "names_changed", NULL, error);
		for (i = 0; i < a.songs->len; i++) {
			AxisMusicFixSong *s = g_ptr_array_index(a.songs, i);

			if (s->step == AXIS_MUSIC_FIX_STEP_UNDONE)
				continue;
			code = axis_music_fix_song_undo_look(&a.w, s);
			if (g_strcmp0(code, "not_there_now") == 0) {
				disk_away(run, &a);
				return later(run, &a, "disk", s->said, FALSE, error) ? WENT_ON : WENT_WRONG;
			}
			can += code == NULL ? 1 : 0;
			if (code != NULL && why == NULL) {
				why = code;
				said = g_strdup(s->said);
			}
		}
		if (can == 0 || (why != NULL && !run->partial))
			return undo_not(run, &a, why != NULL ? why : "names_changed", said, error);
		if (!axis_music_fix_point(run->self, "undo-checked", error))
			return WENT_WRONG;
		/* A whole album goes back, or nothing of it: every file is read before
		 * the first changes places. */
		for (i = 0; i < a.songs->len && !run->partial; i++) {
			AxisMusicFixSong *s = g_ptr_array_index(a.songs, i);
			const gint64 began = g_get_monotonic_time();

			if (stopping(run, error))
				return WENT_WRONG;
			if (s->step == AXIS_MUSIC_FIX_STEP_UNDONE)
				continue;
			switch (axis_music_fix_song_undo_prove(&a.w, s, &code, error)) {
			case AXIS_MUSIC_FIX_END_WRITTEN:
				break;
			case AXIS_MUSIC_FIX_END_DISK:
				disk_away(run, &a);
				return later(run, &a, "disk", s->said, FALSE, error) ? WENT_ON : WENT_WRONG;
			case AXIS_MUSIC_FIX_END_WAIT:
				if (a.tries + 1 < TRIES)
					return later(run, &a, "lease", s->said, TRUE, error) ? WENT_ON : WENT_WRONG;
				code = s->outcome != NULL ? s->outcome : "kept_open";
				break;
			default:
				return WENT_WRONG;
			}
			if (code != NULL)
				return undo_not(run, &a, code, s->said, error);
			rest(run, s->source_size + s->written_size, g_get_monotonic_time() - began);
		}
		if (!axis_music_fix_point(run->self, "undo-proven", error) || !undo_begin(run, &a, &begun, &why, error))
			return WENT_WRONG;
		if (!begun && why == NULL)
			return WENT_ON;
		if (!begun && strcmp(why, "import_running") == 0)
			return later(run, &a, "import", axis_music_fix_file_reason_words(why), FALSE, error) ? WENT_ON : WENT_WRONG;
		if (!begun && strcmp(why, AXIS_MUSIC_REPLACING_CODE) == 0)
			return later(run, &a, "replace", AXIS_MUSIC_REPLACING_WAITS, FALSE, error) ? WENT_ON : WENT_WRONG;
		if (!begun && strcmp(why, "rename_in_hand") == 0)
			return later(run, &a, "rename", "Rename albums has its files in hand.", FALSE, error) ? WENT_ON : WENT_WRONG;
		if (!begun)
			return undo_not(run, &a, why, NULL, error);
		if (!axis_music_fix_point(run->self, "undo-begun", error))
			return WENT_WRONG;
	}
	for (i = a.songs->len; i > 0 && (left == NULL || run->partial); i--) {
		AxisMusicFixSong *s = g_ptr_array_index(a.songs, i - 1);
		const gint64 began = g_get_monotonic_time();
		AxisMusicFixEnd end;
		gboolean lost = FALSE;
		gboolean whole = FALSE;
		gboolean cut;

		/* (Its library folder is gone: it stays, and holds back no other.) */
		if (s->root_path == NULL) {
			if (s->step != AXIS_MUSIC_FIX_STEP_UNDONE && left == NULL) {
				left = axis_music_fix_song_undo_look(&a.w, s);
				set_text(&a.said, s->said);
			}
			continue;
		}
		if (stopping(run, error) || !axis_music_fix_song_undone_look(&a.w, s, &lost, error))
			return WENT_WRONG;
		if (s->step == AXIS_MUSIC_FIX_STEP_UNDONE)
			continue;
		cut = s->step == AXIS_MUSIC_FIX_STEP_UNDOING;
		/* (One that the run left whole goes back by the proofs of that alone: to
		 * the recovery, an original that somebody wrote into would be the song,
		 * and it is not the file that a person asks for here.) */
		end = s->step == AXIS_MUSIC_FIX_STEP_SETTLED ? AXIS_MUSIC_FIX_END_WRITTEN : axis_music_fix_song_recover(&a.w, s, error);
		/* (Where an undo was cut short, the recovery made it, or says why it
		 * could not be.) */
		if (end == AXIS_MUSIC_FIX_END_WRITTEN && !cut) {
			whole = TRUE;
			end = axis_music_fix_song_put_back(&a.w, s, error);
		}
		switch (end) {
		case AXIS_MUSIC_FIX_END_FAILED:
			return WENT_WRONG;
		case AXIS_MUSIC_FIX_END_DISK:
			disk_away(run, &a);
			return disk_wait(run, &a, s->said, error) ? WENT_ON : WENT_WRONG;
		case AXIS_MUSIC_FIX_END_WAIT:
			/* (What a crash left waits for as long as it takes, since the
			 * names must be read before they are let be; but a person who
			 * stopped the undo has its end.) */
			if ((!whole && !run->stop) || a.tries + 1 < TRIES)
				return later(run, &a, "lease", s->said, whole || run->stop, error) ? WENT_ON : WENT_WRONG;
			if (!whole) {
				g_autofree gchar *waited = g_strdup(s->outcome != NULL ? s->outcome : "kept_open");

				if (axis_music_fix_song_leave(&a.w, s, waited, error) == AXIS_MUSIC_FIX_END_FAILED)
					return WENT_WRONG;
			}
			break;
		case AXIS_MUSIC_FIX_END_WRITTEN:
		case AXIS_MUSIC_FIX_END_STUCK:
			break;
		default:
			rest(run, s->source_size + s->written_size, g_get_monotonic_time() - began);
			continue;
		}
		if (left == NULL) {
			left = s->outcome != NULL ? s->outcome : "names_changed";
			set_text(&a.said, s->said);
		}
	}
	return undo_finish(run, &a, left, error);
}

/* ── The run ────────────────────────────────────────────────────── */

static gboolean
load_run(
	Run     *run,
	GError **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_auto(GStrv) groups = NULL;
	guint i;
	guint k;

	/* (The one there can be: music_tag_run_one.) */
	if (!axis_db_pool_exec(run->self->pool, "UPDATE music_tag_run SET state = 'running', waits_for = NULL,"
	        " waits_until = NULL WHERE state IN ('waiting', 'running') RETURNING id, array_to_string(field_groups, ','),"
	        " partial, keep_date, coalesce(window_start, -1), coalesce(window_end, -1), rate_mb, room_share, stop_asked", 0,
	        NULL, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	run->id = row_int(row, 0, 0);
	run->id_text = int_text(run->id);
	groups = g_strsplit(axis_db_result_get_text(row, 0, 1), ",", -1);
	for (i = 0; groups[i] != NULL; i++) {
		for (k = 0; k < AXIS_MUSIC_FIX_N_GROUPS; k++) {
			if (strcmp(groups[i], axis_music_fix_group_name((AxisMusicFixGroup)k)) == 0)
				run->groups |= 1u << k;
		}
	}
	run->partial = row_bool(row, 0, 2);
	run->keep_date = row_bool(row, 0, 3);
	run->window_start = (gint)row_int(row, 0, 4);
	run->window_end = (gint)row_int(row, 0, 5);
	run->rate_mb = (guint)row_int(row, 0, 6);
	run->share = (guint)row_int(row, 0, 7);
	run->stop = row_bool(row, 0, 8);
	return TRUE;
}

/* The undo that a person confirmed, when there is no run. */
static gboolean
load_undo(
	Run     *run,
	GError **error
){
	g_autoptr(AxisDbResult) row = NULL;

	/* (At its run's pace and in its hours.) */
	if (!axis_db_pool_exec(run->self->pool, "UPDATE music_tag_undo u SET state = 'running', waits_for = NULL,"
	        " waits_until = NULL FROM music_tag_run r WHERE r.id = u.run_id AND u.state IN ('waiting', 'running') RETURNING u.id,"
	        " u.partial, coalesce(r.window_start, -1), coalesce(r.window_end, -1), r.rate_mb, u.stop_asked, u.confirmed_by", 0,
	        NULL, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	run->undo = TRUE;
	run->id = row_int(row, 0, 0);
	run->id_text = int_text(run->id);
	run->groups = (1u << AXIS_MUSIC_FIX_N_GROUPS) - 1;
	run->partial = row_bool(row, 0, 1);
	run->window_start = (gint)row_int(row, 0, 2);
	run->window_end = (gint)row_int(row, 0, 3);
	run->rate_mb = (guint)row_int(row, 0, 4);
	run->stop = row_bool(row, 0, 5);
	run->by = g_strdup(axis_db_result_get_text(row, 0, 6));
	return TRUE;
}

/* The run waits, for @code, and its job is queued again in @wait_s. */
static gboolean
wait_until(
	Run          *run,
	guint         turn,
	const gchar  *code,
	gint64        wait_s,
	GError      **error
){
	g_autofree gchar *seconds = int_text(wait_s);
	const gchar *params[4] = { run->id_text, code, seconds, g_hash_table_size(run->full) > 0 ? "true" : "false" };
	AxisDbConn *conn = axis_db_pool_acquire(run->self->pool, error);
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && axis_music_fix_lock_presses(conn, error) &&
		axis_db_conn_exec(conn, run->undo ? "UPDATE music_tag_undo SET state = 'waiting', waits_for = CASE WHEN $4::boolean"
			" THEN 'room' ELSE $2 END, waits_until = now() + $3::bigint * interval '1 second' WHERE id = $1::bigint"
			" AND state = 'running'" :
			"UPDATE music_tag_run SET state = 'waiting', waits_for = CASE WHEN $2 = 'album' AND"
			" $4::boolean THEN 'room' ELSE $2 END, waits_until = now() + $3::bigint * interval '1 second' WHERE id = $1::bigint"
			" AND state = 'running'", 4, params, NULL, error) &&
		queue_job(conn, turn == 0 ? 1 : 0, wait_s * 1000, error) && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(run->self->pool, conn);
	return ok;
}

static gboolean
end_run(
	Run       *run,
	gboolean   stopped,
	GError   **error
){
	AxisDbConn *conn = axis_db_pool_acquire(run->self->pool, error);
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && (run->undo ? axis_music_fix_undo_end(conn, run->id, stopped, error) :
		axis_music_fix_run_end(conn, run->id, stopped, error)) &&
		axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(run->self->pool, conn);
	return ok;
}

/* Whether the run has a window, and how long its next album waits for it. */
static gint64
hours_wait(
	const Run *run,
	gint64     bytes,
	guint      files
){
	g_autoptr(GDateTime) now = g_date_time_new_now_local();
	const gint at = (g_date_time_get_hour(now) * 60 + g_date_time_get_minute(now)) * 60 + g_date_time_get_second(now);

	return axis_music_fix_run_wait_s(run->window_start, run->window_end, at,
		axis_music_fix_run_seconds(bytes, files, run->rate_mb));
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
		g_autoptr(AxisDbResult) asked = NULL;
		g_autoptr(AxisDbResult) size = NULL;
		g_autoptr(GError) why = NULL;
		const gchar *params[1] = { run->id_text };
		gint64 wait;
		gboolean held;

		if (stopping(run, error))
			return FALSE;
		if (!axis_db_pool_exec(run->self->pool, "SELECT stop_asked FROM music_tag_run WHERE id = $1::bigint", 1, params,
		        &asked, error))
			return FALSE;
		if (axis_db_result_get_n_rows(asked) == 0)
			return TRUE;
		run->stop = row_bool(asked, 0, 0);
		/* The album in hand first, whatever else. */
		if (!axis_db_pool_exec(run->self->pool, "SELECT " ALBUM_COLUMNS " FROM music_tag_album a JOIN music_album m"
		        " ON m.id = a.album_id WHERE a.run_id = $1::bigint AND a.state IN ('writing', 'putting_back')"
		        " AND (a.run_try_at IS NULL OR a.run_try_at <= now()) ORDER BY a.place LIMIT 1", 1, params, &next, error))
			return FALSE;
		if (axis_db_result_get_n_rows(next) > 0) {
			if (one_album(run, next, error) == WENT_WRONG)
				return FALSE;
			continue;
		}
		if (!axis_db_pool_exec(run->self->pool, "SELECT count(*) FILTER (WHERE state IN ('writing', 'putting_back')),"
		        " greatest(ceil(extract(epoch FROM min(run_try_at) FILTER (WHERE run_try_at > now()) - now())), 1)::bigint,"
		        " count(*) FILTER (WHERE state = 'planned') FROM music_tag_album WHERE run_id = $1::bigint", 1, params,
		        &waits, error))
			return FALSE;
		held = row_int(waits, 0, 0) > 0;
		if (run->stop || !axis_music_fix_may_write(run->self, &why)) {
			/* An album in hand is finished before the run is over. */
			if (held)
				return wait_until(run, turn, "album", row_int(waits, 0, 1), error);
			/* (Neither read-only storage nor a short keep of replaced files is a
			 * person's no: the run waits for them to change.) */
			if (!run->stop && axis_music_fix_tags(run->self))
				return wait_until(run, turn, axis_storage_is_read_only_mode(run->self->storage) ? "read_only" : "retention",
					AGAIN_S, error);
			return end_run(run, TRUE, error);
		}
		g_clear_pointer(&next, axis_db_result_free);
		if (!axis_db_pool_exec(run->self->pool, "SELECT " ALBUM_COLUMNS " FROM music_tag_album a JOIN music_album m"
		        " ON m.id = a.album_id WHERE a.run_id = $1::bigint AND a.state = 'planned'"
		        " AND (a.run_try_at IS NULL OR a.run_try_at <= now()) ORDER BY a.place LIMIT 1", 1, params, &next, error))
			return FALSE;
		if (axis_db_result_get_n_rows(next) == 0) {
			if (held || row_int(waits, 0, 2) > 0)
				return wait_until(run, turn, "album", row_int(waits, 0, 1), error);
			return end_run(run, FALSE, error);
		}
		params[0] = axis_db_result_get_text(next, 0, 0);
		if (!axis_db_pool_exec(run->self->pool, "SELECT coalesce(sum(size), 0)::bigint, count(*) FROM music_tag_file"
		        " WHERE tag_album_id = $1::bigint AND verdict = 'changes'", 1, params, &size, error))
			return FALSE;
		wait = hours_wait(run, row_int(size, 0, 0), (guint)row_int(size, 0, 1));
		if (wait > 0)
			return wait_until(run, turn, "hours", wait, error);
		if (one_album(run, next, error) == WENT_WRONG)
			return FALSE;
	}
}

/* The undo is over.  When no album is left that Fix tags wrote, nobody has one
 * to look at, and "They look right" was said of nothing that stands: the next
 * write is one album again. */
static gboolean
end_undo(
	Run       *run,
	gboolean   stopped,
	GError   **error
){
	g_autoptr(AxisDbResult) stand = NULL;
	const gchar *params[1] = { run->id_text };

	if (!axis_db_pool_exec(run->self->pool, "SELECT (EXISTS (SELECT 1 FROM music_tag_album WHERE undo_id = $1::bigint AND"
	        " state = 'undone') AND NOT EXISTS (SELECT 1 FROM music_tag_album WHERE state IN ('written', 'part_written',"
	        " 'writing', 'putting_back')))::integer", 1, params, &stand, error) ||
	    (row_int(stand, 0, 0) != 0 && axis_music_fix_tags_tried(run->self) &&
	     !axis_settings_set(run->self->settings, AXIS_MUSIC_SETTING_FIX_TAGS_TRIED, "", error)))
		return FALSE;
	return end_run(run, stopped, error);
}

static gboolean
go_back(
	Run     *run,
	guint    turn,
	GError **error
){
	for (;;) {
		g_autoptr(AxisDbResult) next = NULL;
		g_autoptr(AxisDbResult) waits = NULL;
		g_autoptr(AxisDbResult) asked = NULL;
		g_autoptr(AxisDbResult) size = NULL;
		const gchar *params[1] = { run->id_text };
		gint64 wait;
		gboolean held;

		if (stopping(run, error))
			return FALSE;
		if (!axis_db_pool_exec(run->self->pool, "SELECT stop_asked FROM music_tag_undo WHERE id = $1::bigint", 1, params,
		        &asked, error))
			return FALSE;
		if (axis_db_result_get_n_rows(asked) == 0)
			return TRUE;
		run->stop = row_bool(asked, 0, 0);
		if (!axis_db_pool_exec(run->self->pool, "SELECT count(*) FILTER (WHERE state = 'putting_back'),"
		        " greatest(ceil(extract(epoch FROM min(run_try_at) FILTER (WHERE run_try_at > now()) - now())), 1)::bigint,"
		        " count(*) FROM music_tag_album WHERE undo_id = $1::bigint AND undo_over IS NULL", 1, params, &waits, error))
			return FALSE;
		held = row_int(waits, 0, 0) > 0;
		if (row_int(waits, 0, 2) == 0 || (run->stop && !held))
			return end_undo(run, run->stop && row_int(waits, 0, 2) > 0, error);
		if (axis_storage_is_read_only_mode(run->self->storage))
			return wait_until(run, turn, "read_only", AGAIN_S, error);
		/* The album in hand first; after a stop, no other. */
		if (!axis_db_pool_exec(run->self->pool, "SELECT " ALBUM_COLUMNS " FROM music_tag_album a JOIN music_album m"
		        " ON m.id = a.album_id WHERE a.undo_id = $1::bigint AND a.undo_over IS NULL"
		        " AND (a.run_try_at IS NULL OR a.run_try_at <= now()) ORDER BY a.state <> 'putting_back', a.place LIMIT 1", 1,
		        params, &next, error))
			return FALSE;
		if (axis_db_result_get_n_rows(next) == 0 ||
		    (run->stop && strcmp(axis_db_result_get_text(next, 0, 3), "putting_back") != 0))
			return wait_until(run, turn, "album", row_int(waits, 0, 1), error);
		if (strcmp(axis_db_result_get_text(next, 0, 3), "putting_back") != 0) {
			params[0] = axis_db_result_get_text(next, 0, 0);
			if (!axis_db_pool_exec(run->self->pool, run->partial ? "SELECT coalesce(sum(source_size + written_size), 0)::bigint,"
			        " count(*) FROM music_tag_file WHERE tag_album_id = $1::bigint AND step = 'settled'" :
			        "SELECT 2 * coalesce(sum(source_size + written_size), 0)::bigint, count(*)"
			        " FROM music_tag_file WHERE tag_album_id = $1::bigint AND step = 'settled'", 1, params, &size, error))
				return FALSE;
			wait = hours_wait(run, row_int(size, 0, 0), (guint)row_int(size, 0, 1));
			if (wait > 0)
				return wait_until(run, turn, "hours", wait, error);
		}
		if (undo_album(run, next, error) == WENT_WRONG)
			return FALSE;
	}
}

gboolean
axis_music_fix_tags_run(
	AxisMusic       *self,
	AxisJobContext  *context,
	guint            turn,
	GError         **error
){
	Run run;
	gboolean ok;

	g_return_val_if_fail(self != NULL, FALSE);

	memset(&run, 0, sizeof(run));
	run.self = self;
	run.context = context;
	run.cancellable = context != NULL ? axis_job_context_get_cancellable(context) : NULL;
	run.away = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	run.full = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, full_free);
	run.boot = axis_music_fix_boot(self);
	/* (Without a run that a person confirmed there is nothing to do.) */
	ok = load_run(&run, error) && (run.id != 0 || load_undo(&run, error)) &&
		(run.id == 0 || (run.undo ? go_back(&run, turn, error) : go(&run, turn, error)));
	/* A job that a person cancels is a run that a person stops: its next job
	 * finishes the album in hand (axis_music_fix_run_wake()). */
	if (!ok && context != NULL && run.id != 0 && axis_job_context_get_stop_reason(context) == AXIS_JOB_STOP_CANCELLED)
		(void)(run.undo ? axis_music_fix_undo_stop(self, run.id, NULL) : axis_music_fix_run_stop(self, run.id, NULL));
	g_hash_table_unref(run.away);
	g_hash_table_unref(run.full);
	g_free(run.by);
	g_free(run.id_text);
	g_free(run.boot);
	return ok;
}
