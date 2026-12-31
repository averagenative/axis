/*
 * axis-music-fix-walk.c - Fix tags: a comparison of many albums, one at a
 * time, as a job
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 6, task 8.4; design.md section 13, The comparison
 * and the plan.)  axis_music_fix_plan() makes a plan, which lists its albums
 * as still to be compared, and queues the job music.tags_compare that
 * compares them (axis_music_fix_compare()).  Nothing else queues the job: it
 * has no schedule, and nothing makes a plan but a person's request.
 *
 * What the job queue gives, and is used for: one comparison at a time (a
 * queue of its own with one worker); a person's album before a whole
 * collection (priorities); a stop of Axis, which hands the job back, and a
 * crash, whose job is taken back, both without a schedule; a database that
 * is away, whose job is tried again later; Cancel and Retry on the Jobs page.
 * What is the walk's own: where it is, which is each album's own state, so
 * that no album is compared again; the pause after each file (in
 * axis-music-fix-compare.c); waiting while others work on the disks; and an
 * album whose disk does not read, or in which Axis itself ends, which is
 * tried a few times and then left with what was wrong.  How a comparison
 * stands is the plan's state and its jobs' together: axis_music_fix_plan_look()
 * says it, so that one whose job was cancelled or has failed is never taken
 * for a running one.  axis_music_fix_plan_ask(), _stop() and _go_on() are
 * a person's presses on the pages (axis-music-web-tags.c).
 *
 * It writes rows of the database and no file.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "modules/music/axis-music-fix-private.h"
#include "modules/music/axis-music-move.h"

#include <errno.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "jobs/axis-job-error.h"
#include "jobs/axis-job-lifecycle.h"
#include "jobs/axis-job-queue.h"
#include "library/axis-library.h"
#include "web/axis-web-text.h"

/* ioprio_set(2) has no glibc wrapper. */
#define IOPRIO_CLASS_SHIFT 13
#define IOPRIO_CLASS_IDLE  3
#define IOPRIO_WHO_PROCESS 1

/* How often the walk looks again whether the others are done. */
#define LOOK_AGAIN_MS 2000
/* The longest text of what was wrong with an album (the check of
 * music_tag_album has it too). */
#define ERROR_CHARS 1000
/* What is wrong with an album in which Axis ended. */
#define ENDED_WORDS "Axis or its database stopped while this album's files were read."

static const struct
{
	const gchar *name;
	gint         priority;	/* of its job: the shorter comparison goes first */
} scopes[] = {
	[AXIS_MUSIC_FIX_SCOPE_ALBUM] = { "album", 20 },
	[AXIS_MUSIC_FIX_SCOPE_ARTIST] = { "artist", 10 },
	[AXIS_MUSIC_FIX_SCOPE_FOLDER] = { "folder", 0 },
	[AXIS_MUSIC_FIX_SCOPE_ALL] = { "all", 0 },
	[AXIS_MUSIC_FIX_SCOPE_RUN] = { "run", 10 },
};

static gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

static gint64
row_int(
	AxisDbResult *result,
	guint         column
){
	gint64 value = 0;

	return axis_db_result_get_int64(result, 0, column, &value) ? value : 0;
}

/* ── Making a plan ──────────────────────────────────────────────── */

/* The job of the plan @plan, claimable after @delay_ms.  @turn (0 or 1) is
 * the other one of the job that queues the next: a job cannot take its own
 * key while it runs, and with two keys a plan never has more than one job
 * besides the one that runs.  @after: that job, 0 for a person's request. */
static gboolean
queue_job(
	AxisDbConn         *conn,
	gint64              plan,
	AxisMusicFixScope   scope,
	guint               turn,
	gint64              after,
	gint64              delay_ms,
	GError            **error
){
	g_autoptr(JsonObject) payload = json_object_new();
	g_autofree gchar *key = g_strdup_printf(AXIS_MUSIC_FIX_COMPARE_KIND ":%" G_GINT64_FORMAT ":%u", plan, turn);
	AxisJobSpec spec;

	json_object_set_int_member(payload, "plan", plan);
	json_object_set_int_member(payload, "turn", turn);
	if (after > 0)
		json_object_set_int_member(payload, "after", after);
	memset(&spec, 0, sizeof(spec));
	spec.kind = AXIS_MUSIC_FIX_COMPARE_KIND;
	spec.queue = AXIS_MUSIC_FIX_COMPARE_QUEUE;
	spec.payload = payload;
	spec.priority = scopes[scope].priority;
	spec.delay_ms = delay_ms;
	spec.dedupe_key = key;
	spec.max_attempts = AXIS_MUSIC_FIX_COMPARE_ATTEMPTS;
	return axis_job_enqueue(conn, &spec, NULL, NULL, error);
}

gboolean
axis_music_fix_plan_settle(
	AxisDbConn  *conn,
	const gchar *plans,
	GError     **error
){
	const gchar *params[1] = { plans };

	return axis_db_conn_exec(conn, "UPDATE music_tag_plan p SET state = x.state, compared_at = CASE x.state"
		" WHEN 'ready' THEN now() END FROM (SELECT q.id, CASE WHEN count(a.id) = 0 THEN 'superseded' ELSE 'ready' END"
		" AS state, count(a.id) FILTER (WHERE a.state = 'to_compare') AS left_over FROM music_tag_plan q"
		" LEFT JOIN music_tag_album a ON a.plan_id = q.id WHERE q.id = ANY ($1::bigint[]) GROUP BY q.id) x"
		" WHERE p.id = x.id AND p.state = 'comparing' AND x.left_over = 0", 1, params, NULL, error);
}

/* The albums a that @scope ($1) of @id ($2) is of. */
#define ASKED "CASE $1::text WHEN 'album' THEN a.id = $2::bigint WHEN 'artist' THEN EXISTS (SELECT 1" \
	"  FROM meta_music_credit c WHERE c.title_id = a.title_id AND c.artist_id = $2::bigint)" \
	"  WHEN 'folder' THEN EXISTS (SELECT 1 FROM music_file g JOIN library_file h ON h.id = g.file_id" \
	"  WHERE g.album_id = a.id AND h.root_id = $2::bigint) ELSE true END"

/* A job of the plan p that waits or runs. */
#define LIVE_JOBS "FROM job j WHERE j.kind = '" AXIS_MUSIC_FIX_COMPARE_KIND "' AND j.state IN ('queued', 'running')" \
	" AND j.payload->>'plan' = p.id::text"

/* The plan p goes on.  (One that is being stopped does not.) */
#define GOES_ON "p.state = 'comparing' AND EXISTS (SELECT 1 " LIVE_JOBS " AND NOT j.cancel_requested)"

/* Takes from the older plans that go on, of the scopes @of_scopes, the albums that
 * the plan @plan has too and they have still to compare. */
static gboolean
take_albums(
	AxisDbConn   *conn,
	const gchar  *plan,
	const gchar  *of_scopes,
	GError      **error
){
	g_autoptr(AxisDbResult) older = NULL;
	g_autoptr(GString) after = g_string_new("{");
	const gchar *params[2] = { plan, of_scopes };
	guint i;

	if (!axis_db_conn_exec(conn, "SELECT p.id FROM music_tag_plan p WHERE " GOES_ON " AND p.id < $1::bigint"
	        " AND p.scope = ANY ($2::text[]) ORDER BY p.id FOR UPDATE", 2, params, &older, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(older); i++)
		g_string_append_printf(after, "%s%s", i > 0 ? "," : "", axis_db_result_get_text(older, i, 0));
	g_string_append_c(after, '}');
	params[1] = after->str;
	return axis_db_conn_exec(conn, "DELETE FROM music_tag_album o USING music_tag_album n WHERE n.plan_id = $1::bigint"
	        " AND o.album_id = n.album_id AND o.plan_id = ANY ($2::bigint[]) AND o.state = 'to_compare'", 2, params, NULL,
	        error) &&
		axis_music_fix_plan_settle(conn, after->str, error);
}

/* The plan's rows, and its job, in the transaction of @conn. */
static gboolean
make_plan(
	AxisDbConn         *conn,
	AxisMusicFixScope   scope,
	const gchar        *id,
	const gchar        *made_by,
	const gchar        *keep,
	gint64             *plan_id,
	GError            **error
){
	g_autoptr(AxisDbResult) plan = NULL;
	g_autoptr(AxisDbResult) albums = NULL;
	g_autofree gchar *plan_text = NULL;
	const gchar *params[4] = { scopes[scope].name, id, made_by, keep };

	if (!axis_db_conn_exec(conn, "INSERT INTO music_tag_plan (scope, album_id, artist_id, root_id, label, made_by, keep)"
	        " SELECT $1::text, CASE $1::text WHEN 'album' THEN $2::bigint END, CASE $1::text WHEN 'artist' THEN $2::bigint"
	        " END, CASE $1::text WHEN 'folder' THEN $2::bigint END, left(x.label, 600), $3, $4::text[] FROM ("
	        "SELECT t.title AS label FROM music_album a JOIN meta_title t ON t.id = a.title_id"
	        "  WHERE $1::text = 'album' AND a.id = $2::bigint"
	        " UNION ALL SELECT name FROM meta_music_artist WHERE $1::text = 'artist' AND id = $2::bigint"
	        " UNION ALL SELECT name FROM library_root WHERE $1::text = 'folder' AND id = $2::bigint"
	        "  AND media_type = 'music'"
	        " UNION ALL SELECT 'Every album' WHERE $1::text = 'all') x RETURNING id", 4, params, &plan, error))
		return FALSE;
	if (axis_db_result_get_n_rows(plan) == 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND,
			scope == AXIS_MUSIC_FIX_SCOPE_ALBUM ? "There is no such album." :
			scope == AXIS_MUSIC_FIX_SCOPE_ARTIST ? "There is no such artist." : "There is no such library folder.");
		return FALSE;
	}
	*plan_id = row_int(plan, 0);
	plan_text = int_text(*plan_id);
	/* (In the order of their folders on the disks, which is the artists' too.
	 * Added in the order of their ids, by which any two plans lock them.) */
	params[2] = plan_text;
	if (!axis_db_conn_exec(conn, "INSERT INTO music_tag_album (plan_id, album_id, place)"
	        " SELECT $3::bigint, y.id, row_number() OVER (ORDER BY y.volume, y.root, y.path, y.id) - 1 FROM ("
	        "SELECT a.id, min(lf.volume_id) AS volume, min(lf.root_id) AS root, min(lf.rel_path) AS path"
	        " FROM music_album a LEFT JOIN music_file f ON f.album_id = a.id LEFT JOIN library_file lf ON lf.id = f.file_id"
	        " WHERE " ASKED " GROUP BY a.id HAVING $1::text = 'album' OR count(f.id) > 0) y ORDER BY y.id RETURNING id", 3,
	        params, &albums, error))
		return FALSE;
	if (axis_db_result_get_n_rows(albums) == 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND,
			"No album there has a song on disk, so there is nothing to compare.");
		return FALSE;
	}
	/* Older plans that go on give these albums up where they are still to be
	 * compared, unless the older plan goes first in the queue: one that a
	 * person asked for by itself is compared before the many.  (A person's
	 * press never comes here while such a plan goes on: plan_of().)  One that
	 * was cancelled or stopped keeps its albums, and says how many it has
	 * left, until they are compared.  (The plans are locked in the order of
	 * their ids after the albums, as a comparison that is stored locks
	 * them.) */
	return take_albums(conn, plan_text, scope == AXIS_MUSIC_FIX_SCOPE_ALBUM ? "{album,artist,folder,all,run}" :
		scope == AXIS_MUSIC_FIX_SCOPE_ARTIST ? "{artist,folder,all,run}" : "{folder,all}", error) &&
		queue_job(conn, *plan_id, scope, 0, 0, 0, error);
}

gboolean
axis_music_fix_plan_undo(
	AxisDbConn                *conn,
	const AxisMusicFixValues  *values,
	const gchar               *made_by,
	gint64                    *plan_id,
	AxisMusicFixAsked         *asked,
	GError                   **error
){
	const AxisMusicFixScope scope = values->tag_album != 0 ? AXIS_MUSIC_FIX_SCOPE_ALBUM : AXIS_MUSIC_FIX_SCOPE_RUN;
	g_autoptr(AxisDbResult) running = NULL;
	g_autoptr(AxisDbResult) plan = NULL;
	g_autofree gchar *run = int_text(values->run);
	g_autofree gchar *plan_text = NULL;
	const gchar *params[5] = { scopes[scope].name, values->ids, run, made_by, values->label };

	/* (An album's plan is the same when it undoes the same row.) */
	if (!axis_db_conn_exec(conn, "SELECT p.id, (coalesce(p.undoes = $3::bigint AND p.scope = $1::text, false))::integer FROM"
	        " music_tag_plan p WHERE " GOES_ON " AND EXISTS (SELECT 1 FROM music_tag_album m JOIN music_tag_album s"
	        " ON s.album_id = m.album_id WHERE m.plan_id = p.id AND s.id = ANY ($2::bigint[])) ORDER BY 2 DESC, p.id LIMIT 1", 3,
	        params, &running, error))
		return FALSE;
	if (axis_db_result_get_n_rows(running) > 0) {
		*plan_id = row_int(running, 0);
		*asked = row_int(running, 1) != 0 ? AXIS_MUSIC_FIX_ASKED_RUNS : AXIS_MUSIC_FIX_ASKED_HELD;
		return TRUE;
	}
	*asked = AXIS_MUSIC_FIX_ASKED_STARTED;
	/* (The page of an album's plan is the album's, by its title.) */
	if (!axis_db_conn_exec(conn, "INSERT INTO music_tag_plan (scope, album_id, label, made_by, undoes) SELECT $1::text, x.album,"
	        " left(coalesce(x.title, $5::text), 560) || ' (undo by the values)', $4, $3::bigint FROM (SELECT (SELECT s.album_id"
	        " FROM music_tag_album s WHERE $1::text = 'album' AND s.id = ANY ($2::bigint[])) AS album, (SELECT t.title FROM"
	        " music_tag_album s JOIN music_album a ON a.id = s.album_id JOIN meta_title t ON t.id = a.title_id WHERE $1::text ="
	        " 'album' AND s.id = ANY ($2::bigint[])) AS title) x RETURNING id", 5, params, &plan, error))
		return FALSE;
	*plan_id = row_int(plan, 0);
	plan_text = int_text(*plan_id);
	params[0] = plan_text;
	return axis_db_conn_exec(conn, "INSERT INTO music_tag_album (plan_id, album_id, place, undoes) SELECT $1::bigint, y.album_id,"
	        " row_number() OVER (ORDER BY y.place, y.id) - 1, y.id FROM (SELECT s.id, s.album_id, s.place FROM music_tag_album s"
	        " WHERE s.id = ANY ($2::bigint[])) y ORDER BY y.album_id", 2, params, NULL, error) &&
		take_albums(conn, plan_text, "{album,artist,folder,all,run}", error) &&
		queue_job(conn, *plan_id, scope, 0, 0, 0, error);
}

gboolean
axis_music_fix_album_written(
	AxisDbConn  *conn,
	gint64       album_id,
	gboolean    *writes,
	GError     **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(album_id);
	const gchar *params[1] = { id };

	*writes = FALSE;
	/* Two statements: the second sees what the holder of the lock before
	 * committed, which one statement of both would not. */
	if (!axis_db_conn_exec(conn, "SELECT id FROM music_album WHERE id = $1::bigint FOR UPDATE", 1, params, NULL, error) ||
	    !axis_db_conn_exec(conn, "SELECT 1 FROM music_tag_album WHERE album_id = $1::bigint"
	        " AND state IN ('writing', 'putting_back') LIMIT 1", 1, params, &row, error))
		return FALSE;
	*writes = axis_db_result_get_n_rows(row) > 0;
	return *writes || axis_music_move_in_hand(conn, album_id, writes, error);
}

/* One press after another, until the transaction of @conn ends: two at once
 * must not both find that nothing runs. */
gboolean
axis_music_fix_lock_presses(
	AxisDbConn  *conn,
	GError     **error
){
	return axis_db_conn_exec(conn, "SELECT pg_advisory_xact_lock(hashtext('axis.music.tags_plan'), 0)", 0, NULL, NULL,
		error);
}

void
axis_music_fix_running_free(AxisMusicFixRunning *running)
{
	if (running == NULL)
		return;
	g_free(running->scope);
	g_free(running->label);
	g_free(running);
}

/* A running comparison that is of the same albums as @scope of @id, or
 * else has at least one of them, whatever came of it there; with @scope
 * %NULL, one that has an album that the plan @id has still to compare.
 * *@running is %NULL for none. */
static gboolean
find_running(
	AxisDbConn           *conn,
	const gchar          *scope,
	const gchar          *id,
	AxisMusicFixRunning **running,
	GError              **error
){
#define RUNNING(same, holds) "SELECT p.id, p.scope, p.label, (" same ")::integer, (SELECT count(*) FROM music_tag_album b" \
	" WHERE b.plan_id = p.id), (SELECT count(*) FROM music_tag_album b WHERE b.plan_id = p.id AND b.state <> 'to_compare')" \
	" FROM music_tag_plan p WHERE " GOES_ON " AND ((" same ") OR EXISTS (" holds ")) ORDER BY 4 DESC, p.id LIMIT 1"
	static const gchar of_scope[] = RUNNING("p.scope = $1::text AND ($1::text = 'all' OR coalesce(p.album_id, p.artist_id,"
		" p.root_id) = $2::bigint)", "SELECT 1 FROM music_tag_album m JOIN music_album a ON a.id = m.album_id"
		" WHERE m.plan_id = p.id AND " ASKED);
	static const gchar of_plan[] = RUNNING("false", "SELECT 1 FROM music_tag_album m JOIN music_tag_album o"
		" ON o.album_id = m.album_id WHERE m.plan_id = p.id AND o.plan_id = $1::bigint AND o.state = 'to_compare'"
		" AND o.plan_id <> m.plan_id");
#undef RUNNING
	g_autoptr(AxisDbResult) row = NULL;
	const gchar *params[2] = { scope != NULL ? scope : id, id };
	AxisMusicFixRunning *r;

	*running = NULL;
	if (!axis_db_conn_exec(conn, scope != NULL ? of_scope : of_plan, scope != NULL ? 2 : 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	r = *running = g_new0(AxisMusicFixRunning, 1);
	r->plan = row_int(row, 0);
	r->scope = g_strdup(axis_db_result_get_text(row, 0, 1));
	r->label = g_strdup(axis_db_result_get_text(row, 0, 2));
	r->same = row_int(row, 3) != 0;
	r->albums = row_int(row, 4);
	r->done = row_int(row, 5);
	return TRUE;
}

static gboolean
look_for_running(
	AxisMusic            *self,
	const gchar          *scope,
	gint64                id,
	AxisMusicFixRunning **running,
	GError              **error
){
	g_autofree gchar *text = int_text(id);
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	gboolean ok;

	*running = NULL;
	if (conn == NULL)
		return FALSE;
	ok = find_running(conn, scope, text, running, error);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_music_fix_running(
	AxisMusic            *self,
	AxisMusicFixScope     scope,
	gint64                id,
	AxisMusicFixRunning **running,
	GError              **error
){
	g_return_val_if_fail(self != NULL && running != NULL && (guint)scope < G_N_ELEMENTS(scopes), FALSE);

	return look_for_running(self, scopes[scope].name, id, running, error);
}

gboolean
axis_music_fix_plan_held(
	AxisMusic            *self,
	gint64                plan,
	AxisMusicFixRunning **running,
	GError              **error
){
	g_return_val_if_fail(self != NULL && running != NULL, FALSE);

	return look_for_running(self, NULL, plan, running, error);
}

/* @asked: (nullable): a person's press, which starts no plan beside one that
 * goes on and has any of its albums: that one is given back, and *@asked says
 * so. */
static gboolean
plan_of(
	AxisMusic          *self,
	AxisMusicFixScope   scope,
	gint64              id,
	const gchar        *made_by,
	gint64             *plan_id,
	AxisMusicFixAsked  *asked,
	GError            **error
){
	g_autofree gchar *keep = NULL;
	g_autoptr(AxisMusicFixRunning) running = NULL;
	g_autofree gchar *id_text = int_text(id);
	AxisDbConn *conn;
	gint64 plan = 0;
	gboolean ok;

	g_return_val_if_fail(self != NULL && (guint)scope < AXIS_MUSIC_FIX_SCOPE_RUN, FALSE);
	g_return_val_if_fail(made_by != NULL && made_by[0] != '\0', FALSE);

	keep = axis_music_fix_tags_keep_array(self);
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && (asked == NULL || (axis_music_fix_lock_presses(conn, error) &&
		find_running(conn, scopes[scope].name, id_text, &running, error)));
	if (ok && running != NULL) {
		plan = running->plan;
		*asked = running->same ? AXIS_MUSIC_FIX_ASKED_RUNS : AXIS_MUSIC_FIX_ASKED_HELD;
	} else if (ok) {
		ok = make_plan(conn, scope, id_text, made_by, keep, &plan, error);
		if (asked != NULL)
			*asked = AXIS_MUSIC_FIX_ASKED_STARTED;
	}
	ok = ok && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	if (ok && plan_id != NULL)
		*plan_id = plan;
	return ok;
}

gboolean
axis_music_fix_plan(
	AxisMusic          *self,
	AxisMusicFixScope   scope,
	gint64              id,
	const gchar        *made_by,
	gint64             *plan_id,
	GError            **error
){
	return plan_of(self, scope, id, made_by, plan_id, NULL, error);
}

gboolean
axis_music_fix_plan_ask(
	AxisMusic          *self,
	AxisMusicFixScope   scope,
	gint64              id,
	const gchar        *made_by,
	gint64             *plan_id,
	AxisMusicFixAsked  *asked,
	GError            **error
){
	g_return_val_if_fail(self != NULL && asked != NULL, FALSE);

	return plan_of(self, scope, id, made_by, plan_id, asked, error);
}

/* ── Stopping a plan, and going on with it ──────────────────────── */

gboolean
axis_music_fix_plan_stop(
	AxisMusic  *self,
	gint64      plan,
	gboolean   *stopping,
	GError    **error
){
	g_autoptr(AxisDbResult) jobs = NULL;
	g_autofree gchar *id = int_text(plan);
	const gchar *params[1] = { id };
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	g_return_val_if_fail(self != NULL && stopping != NULL, FALSE);

	*stopping = FALSE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	/* (Under the lock, the job that runs queues no next one: it did before,
	 * and that one is found here, or it waits and is told; go_on_later().) */
	ok = axis_db_conn_begin(conn, error) && axis_music_fix_lock_presses(conn, error) &&
		axis_db_conn_exec(conn, "SELECT j.id FROM music_tag_plan p, LATERAL (SELECT j.id " LIVE_JOBS ") j"
			" WHERE p.id = $1::bigint ORDER BY j.id", 1, params, &jobs, error);
	for (i = 0; ok && i < axis_db_result_get_n_rows(jobs); i++) {
		AxisJobCancelOutcome outcome = AXIS_JOB_CANCEL_TOO_LATE;
		gint64 job = 0;

		(void)axis_db_result_get_int64(jobs, i, 0, &job);
		ok = axis_job_cancel(conn, job, &outcome, error);
		*stopping = *stopping || outcome != AXIS_JOB_CANCEL_TOO_LATE;
	}
	ok = ok && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_music_fix_plan_go_on(
	AxisMusic  *self,
	gint64      plan,
	gboolean   *queued,
	gboolean   *held,
	GError    **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisMusicFixRunning) running = NULL;
	g_autofree gchar *id = int_text(plan);
	const gchar *params[1] = { id };
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	g_return_val_if_fail(self != NULL && queued != NULL && held != NULL, FALSE);

	*queued = FALSE;
	*held = FALSE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && axis_music_fix_lock_presses(conn, error) && find_running(conn, NULL, id, &running, error) &&
		axis_db_conn_exec(conn, "SELECT p.scope FROM music_tag_plan p WHERE p.id = $1::bigint AND p.state = 'comparing'"
			" AND NOT EXISTS (SELECT 1 " LIVE_JOBS ") FOR UPDATE", 1, params, &row, error);
	*held = ok && running != NULL && axis_db_result_get_n_rows(row) > 0;
	for (i = 0; ok && !*held && axis_db_result_get_n_rows(row) > 0 && i < G_N_ELEMENTS(scopes); i++) {
		if (g_strcmp0(axis_db_result_get_text(row, 0, 0), scopes[i].name) != 0)
			continue;
		ok = queue_job(conn, plan, (AxisMusicFixScope)i, 0, 0, 0, error);
		*queued = ok;
	}
	ok = ok && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* ── How a plan stands ──────────────────────────────────────────── */

gboolean
axis_music_fix_plan_look(
	AxisMusic            *self,
	gint64                plan,
	AxisMusicFixPlanNow  *now,
	gchar               **why,
	GError              **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(plan);
	const gchar *params[1] = { id };
	const gchar *state;
	const gchar *job;

	g_return_val_if_fail(self != NULL && now != NULL && why != NULL, FALSE);

	*now = AXIS_MUSIC_FIX_PLAN_GONE;
	*why = NULL;
	/* (The job that waits or runs, or else the one that ended last.) */
	if (!axis_db_pool_exec(self->pool, "SELECT p.state, j.state::text, j.cancel_requested::integer, j.last_error"
	        " FROM music_tag_plan p LEFT JOIN LATERAL (SELECT state, cancel_requested, last_error FROM job"
	        " WHERE kind = '" AXIS_MUSIC_FIX_COMPARE_KIND "' AND payload->>'plan' = p.id::text"
	        " ORDER BY state IN ('queued', 'running') DESC, finished_at DESC NULLS LAST, id DESC LIMIT 1) j ON true"
	        " WHERE p.id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	state = axis_db_result_get_text(row, 0, 0);
	job = axis_db_result_get_text(row, 0, 1);
	if (g_strcmp0(state, "ready") == 0) {
		*now = AXIS_MUSIC_FIX_PLAN_READY;
	} else if (g_strcmp0(state, "superseded") == 0) {
		*now = AXIS_MUSIC_FIX_PLAN_SUPERSEDED;
	} else if (g_strcmp0(job, "queued") == 0 || g_strcmp0(job, "running") == 0) {
		*now = AXIS_MUSIC_FIX_PLAN_COMPARING;
	} else if (job != NULL && row_int(row, 2) != 0) {
		*now = AXIS_MUSIC_FIX_PLAN_CANCELLED;
		*why = g_strdup("The comparison was cancelled.");
	} else {
		const gchar *last = axis_db_result_get_text(row, 0, 3);

		*now = AXIS_MUSIC_FIX_PLAN_STOPPED;
		*why = job == NULL ? g_strdup("The comparison stopped, and its job is no longer kept.") :
			last == NULL || last[0] == '\0' ? g_strdup("The comparison stopped.") :
			g_strdup_printf("The comparison stopped: %s", last);
	}
	return TRUE;
}

/* ── The walk ───────────────────────────────────────────────────── */

typedef struct
{
	AxisMusic         *self;
	AxisJobContext    *context;
	gint64             plan;
	gchar             *plan_text;
	AxisMusicFixScope  scope;
	guint              turn;
} Walk;

/* How far the plan is. */
typedef struct
{
	gboolean comparing;
	gint64   all;
	gint64   done;
	gint64   planned;
	gint64   left;	/* left out, or skipped by a person */
	gint64   to_scan;	/* of those, waiting for a scan */
	gint64   failed;
	gint64   later;	/* still to be compared, tried without success before */
	gint64   wait_ms;	/* until the first of those is tried again; 0: now, or there is none */
} Counts;

/* %FALSE with an error, or without one where the plan is gone. */
static gboolean
count(
	Walk    *walk,
	Counts  *counts,
	GError **error
){
	g_autoptr(AxisDbResult) row = NULL;
	const gchar *params[1] = { walk->plan_text };
	guint i;

	memset(counts, 0, sizeof(*counts));
	if (!axis_db_pool_exec(walk->self->pool, "SELECT p.scope, (p.state = 'comparing')::integer, count(a.id),"
	        " count(a.id) FILTER (WHERE a.state <> 'to_compare'), count(*) FILTER (WHERE a.state = 'planned'),"
	        " count(*) FILTER (WHERE a.state IN ('left', 'skipped')), count(*) FILTER (WHERE a.reason ="
	        " 'changed_since_scan'), count(*) FILTER (WHERE a.state = 'failed'), count(*) FILTER (WHERE a.state ="
	        " 'to_compare' AND a.tries > 0), coalesce(ceil(extract(epoch FROM min(a.try_at) - now()) * 1000), 0)::bigint"
	        " FROM music_tag_plan p LEFT JOIN music_tag_album a ON a.plan_id = p.id WHERE p.id = $1::bigint GROUP BY p.id",
	        1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return FALSE;
	for (i = 0; i < G_N_ELEMENTS(scopes); i++) {
		if (g_strcmp0(axis_db_result_get_text(row, 0, 0), scopes[i].name) == 0)
			walk->scope = (AxisMusicFixScope)i;
	}
	counts->comparing = row_int(row, 1) != 0;
	counts->all = row_int(row, 2);
	counts->done = row_int(row, 3);
	counts->planned = row_int(row, 4);
	counts->left = row_int(row, 5);
	counts->to_scan = row_int(row, 6);
	counts->failed = row_int(row, 7);
	counts->later = row_int(row, 8);
	counts->wait_ms = MAX(row_int(row, 9), 0);
	return TRUE;
}

/* "Comparing tags: 120 of 2,400 albums", and what it waits for. */
static void
say(
	Walk         *walk,
	const Counts *counts,
	const gchar  *waits
){
	g_autofree gchar *done = axis_web_format_count((guint64)counts->done);
	g_autofree gchar *all = axis_web_format_count((guint64)counts->all);
	g_autofree gchar *text = g_strdup_printf("Comparing tags: %s of %s %s%s%s", done, all,
		counts->all == 1 ? "album" : "albums", waits != NULL ? "; " : "", waits != NULL ? waits : "");

	axis_job_context_set_progress(walk->context, counts->all > 0 ? (gdouble)counts->done / (gdouble)counts->all : 0,
		text);
}

/* The job's last words.  The queue writes a job's words at most once a second,
 * and none after its handler has returned: it is given the time. */
static void
say_last(
	Walk        *walk,
	gdouble      fraction,
	const gchar *text
){
	axis_job_context_set_progress(walk->context, fraction, text);
	(void)axis_job_context_wait(walk->context, 2 * AXIS_JOB_QUEUE_PROGRESS_INTERVAL_MS);
}

/* What came of the plan, when nothing of it is left to do now. */
static void
say_end(
	Walk         *walk,
	const Counts *counts
){
	g_autofree gchar *planned = axis_web_format_count((guint64)counts->planned);
	g_autofree gchar *left = axis_web_format_count((guint64)counts->left);
	g_autofree gchar *all = axis_web_format_count((guint64)counts->all);
	g_autoptr(GString) text = g_string_new(NULL);

	g_string_append_printf(text, "Compared the tags of %s of %s %s", planned, all, counts->all == 1 ? "album" : "albums");
	if (counts->left > 0)
		g_string_append_printf(text, "; %s left out", left);
	if (counts->to_scan > 0)
		g_string_append_printf(text, " (%" G_GINT64_FORMAT " changed since the last scan: scan, then compare again)",
			counts->to_scan);
	if (counts->failed > 0)
		g_string_append_printf(text, "; %" G_GINT64_FORMAT " could not be read", counts->failed);
	if (counts->later > 0)
		g_string_append_printf(text, "; %" G_GINT64_FORMAT " could not be read now and will be tried again", counts->later);
	say_last(walk, counts->all > 0 ? (gdouble)counts->done / (gdouble)counts->all : 1.0, text->str);
}

/* Whether a comparison that goes first waits on the queue. */
static gboolean
queue_wanted(
	Walk      *walk,
	gboolean  *wanted,
	GError   **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *priority = int_text(scopes[walk->scope].priority);
	const gchar *params[1] = { priority };

	if (!axis_db_pool_exec(walk->self->pool, "SELECT count(*) FROM job WHERE queue = '" AXIS_MUSIC_FIX_COMPARE_QUEUE "'"
	        " AND state = 'queued' AND priority > $1::integer AND run_at <= now()", 1, params, &row, error))
		return FALSE;
	*wanted = row_int(row, 0) > 0;
	return TRUE;
}

/* What else works on the disks now, which goes first; %NULL for nothing. */
static gboolean
others(
	Walk         *walk,
	const gchar **waits,
	GError      **error
){
	static const gchar *const words[] = { NULL, "waiting for an import", "waiting for a conversion",
		"waiting for a scan of a library folder", "waiting for the recognition of music on disk" };
	g_autoptr(AxisDbResult) row = NULL;

	if (!axis_db_pool_exec(walk->self->pool, "SELECT CASE"
	        " WHEN EXISTS (SELECT 1 FROM import WHERE state = 'running') THEN 1"
	        " WHEN EXISTS (SELECT 1 FROM conversion WHERE state IN ('encoding', 'verifying', 'placing')) THEN 2"
	        " WHEN EXISTS (SELECT 1 FROM job WHERE state = 'running' AND kind = '" AXIS_LIBRARY_SCAN_KIND "') THEN 3"
	        " WHEN EXISTS (SELECT 1 FROM job WHERE state = 'running' AND kind = '" AXIS_MUSIC_IDENTIFY_KIND "') THEN 4"
	        " ELSE 0 END", 0, NULL, &row, error))
		return FALSE;
	*waits = words[CLAMP(row_int(row, 0), 0, (gint64)G_N_ELEMENTS(words) - 1)];
	return TRUE;
}

/* The next album that is to be compared now, 0 for none. */
static gboolean
next_album(
	Walk    *walk,
	gint64  *tag_album,
	GError **error
){
	g_autoptr(AxisDbResult) row = NULL;
	const gchar *params[1] = { walk->plan_text };

	if (!axis_db_pool_exec(walk->self->pool, "SELECT id FROM music_tag_album WHERE plan_id = $1::bigint"
	        " AND state = 'to_compare' AND (try_at IS NULL OR try_at <= now()) ORDER BY place LIMIT 1", 1, params, &row,
	        error))
		return FALSE;
	*tag_album = axis_db_result_get_n_rows(row) > 0 ? row_int(row, 0) : 0;
	return TRUE;
}

/* The album @tag_album is about to be read (@begun), or was left as it was.
 * A row that is still marked when the plan's next job starts is of an album in
 * which Axis ended. */
static gboolean
mark(
	Walk      *walk,
	gint64     tag_album,
	gboolean   begun,
	GError   **error
){
	g_autofree gchar *id = int_text(tag_album);
	const gchar *params[2] = { id, begun ? "true" : "false" };

	return axis_db_pool_exec(walk->self->pool, "UPDATE music_tag_album SET begun_at = CASE WHEN $2::boolean THEN now() END"
		" WHERE id = $1::bigint AND state = 'to_compare'", 2, params, NULL, error);
}

/* The album @tag_album was left as it was, by a stop or since the database is
 * away: that is no try.  Where the database does not take that now, this
 * process remembers it for the plan's next job. */
static void
unmark(
	Walk    *walk,
	gint64   tag_album
){
	g_autoptr(GError) local = NULL;

	if (mark(walk, tag_album, FALSE, &local))
		return;
	g_debug("music: an album that was not compared stays marked: %s", local->message);
	g_mutex_lock(&walk->self->lock);
	walk->self->fix_left = tag_album;
	g_mutex_unlock(&walk->self->lock);
}

/* The album @tag_album was not compared, for @why: it is tried again after a
 * wait that grows, and after the last try it is left with what was wrong.
 * (Its row alone is locked, by one statement: a newer plan that is being made
 * holds the older plans when it takes such rows.  The plan is settled apart,
 * once no album of it is left.) */
static gboolean
note_failure(
	Walk         *walk,
	gint64        tag_album,
	const gchar  *why,
	GError      **error
){
	g_autofree gchar *valid = g_utf8_make_valid(why != NULL && why[0] != '\0' ? why :
		"The album could not be compared.", -1);
	g_autofree gchar *text = g_utf8_substring(valid, 0, MIN(g_utf8_strlen(valid, -1), ERROR_CHARS));
	g_autofree gchar *id = int_text(tag_album);
	const gchar *params[4] = { id, text, G_STRINGIFY(AXIS_MUSIC_FIX_COMPARE_TRIES),
		G_STRINGIFY(AXIS_MUSIC_FIX_COMPARE_RETRY_S) };

	g_info("music: the tags of an album could not be compared: %s", text);
	return axis_db_pool_exec(walk->self->pool, "UPDATE music_tag_album SET tries = tries + 1, error = $2, begun_at = NULL,"
		" state = CASE WHEN tries + 1 >= $3::integer THEN 'failed' ELSE state END,"
		" try_at = CASE WHEN tries + 1 < $3::integer THEN now() + $4::integer * power(5, tries)"
		" * interval '1 second' END WHERE id = $1::bigint AND state = 'to_compare'", 4, params, NULL, error);
}

/* The albums of the plan in which Axis ended: each has a try the less, as one
 * that does not read.  So an album that ends Axis each time is left after its
 * last try, and the others are compared meanwhile. */
static gboolean
note_ended(
	Walk    *walk,
	GError **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	const gchar *params[1] = { walk->plan_text };
	gint64 left;
	guint i;

	if (!axis_db_pool_exec(walk->self->pool, "SELECT id FROM music_tag_album WHERE plan_id = $1::bigint"
	        " AND state = 'to_compare' AND begun_at IS NOT NULL ORDER BY id", 1, params, &rows, error))
		return FALSE;
	g_mutex_lock(&walk->self->lock);
	left = walk->self->fix_left;
	g_mutex_unlock(&walk->self->lock);
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		gint64 id = 0;

		(void)axis_db_result_get_int64(rows, i, 0, &id);
		if (id == left ? !mark(walk, id, FALSE, error) : !note_failure(walk, id, ENDED_WORDS, error))
			return FALSE;
	}
	return TRUE;
}

/* The plan is done where no album of it is left to compare: the last one
 * failed, or was removed from Axis, which nobody told the plan. */
static gboolean
settle(
	Walk    *walk,
	GError **error
){
	AxisDbConn *conn = axis_db_pool_acquire(walk->self->pool, error);
	g_autofree gchar *plans = g_strdup_printf("{%s}", walk->plan_text);
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	ok = axis_music_fix_plan_settle(conn, plans, error);
	axis_db_pool_release(walk->self->pool, conn);
	return ok;
}

/* The plan's next job, for what is left of it.  Under the lock of a person's
 * presses, and not once this job was told to stop: Stop comparing then never
 * looks for the plan's jobs between this job's last look at its own cancel
 * and the next one's row. */
static gboolean
go_on_later(
	Walk    *walk,
	gint64   delay_ms,
	GError **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(axis_job_context_get_id(walk->context));
	const gchar *params[1] = { id };
	AxisDbConn *conn = axis_db_pool_acquire(walk->self->pool, error);
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && axis_music_fix_lock_presses(conn, error) &&
		axis_db_conn_exec(conn, "SELECT 1 FROM job WHERE id = $1::bigint AND cancel_requested", 1, params, &row, error);
	/* (With the request, the queue records the failure as a cancel.) */
	if (ok && axis_db_result_get_n_rows(row) > 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED, "The comparison was cancelled.");
		ok = FALSE;
	}
	ok = ok && queue_job(conn, walk->plan, walk->scope, walk->turn == 0 ? 1 : 0,
		axis_job_context_get_id(walk->context), delay_ms, error) && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(walk->self->pool, conn);
	return ok;
}

static gboolean
stopped(
	Walk    *walk,
	GError **error
){
	if (!axis_job_context_is_cancelled(walk->context))
		return FALSE;
	g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_CANCELLED, "The comparison was stopped.");
	return TRUE;
}

/* A cancel can come when the job it is meant for has just queued the next one
 * and ends well all the same: the next one, this job, then ends as cancelled
 * before it does anything.  (Not when a person retried it since.) */
static gboolean
cancelled_before(
	Walk    *walk,
	gint64   after,
	GError **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(axis_job_context_get_id(walk->context));
	g_autofree gchar *before = int_text(after);
	const gchar *params[2] = { id, before };
	AxisDbConn *conn;
	gboolean ok;

	if (after <= 0)
		return FALSE;
	conn = axis_db_pool_acquire(walk->self->pool, error);
	if (conn == NULL)
		return TRUE;
	ok = axis_db_conn_exec(conn, "SELECT 1 FROM job j, job b WHERE j.id = $1::bigint AND b.id = $2::bigint"
		" AND b.cancel_requested AND j.earlier_runs = '[]'", 2, params, &row, error);
	if (ok && axis_db_result_get_n_rows(row) == 0) {
		axis_db_pool_release(walk->self->pool, conn);
		return FALSE;
	}
	/* (With the request, the queue records the failure as a cancel.) */
	ok = ok && axis_job_cancel(conn, axis_job_context_get_id(walk->context), NULL, error);
	axis_db_pool_release(walk->self->pool, conn);
	if (ok)
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED, "The comparison was cancelled.");
	return TRUE;
}

/* Waits while others work on the disks, and no longer than
 * AXIS_MUSIC_FIX_COMPARE_GIVE_WAY_S before one album, or a collection that is
 * being converted for weeks would never be compared.  An album that a person
 * asked for by itself does not wait: it is a few files.  *@wanted: a
 * comparison that goes first came meanwhile. */
static gboolean
give_way(
	Walk          *walk,
	const Counts  *counts,
	gboolean      *wanted,
	GError       **error
){
	const AxisMusicFixHooks *hooks = walk->self->fix_hooks;
	const guint most_ms = hooks != NULL && hooks->give_way_ms > 0 ? hooks->give_way_ms :
		AXIS_MUSIC_FIX_COMPARE_GIVE_WAY_S * 1000;
	guint waited = 0;

	for (;;) {
		const gchar *waits = NULL;
		const guint step = MIN(LOOK_AGAIN_MS, most_ms - waited);

		if (!queue_wanted(walk, wanted, error))
			return FALSE;
		if (*wanted || walk->scope == AXIS_MUSIC_FIX_SCOPE_ALBUM || step == 0)
			return TRUE;
		if (!others(walk, &waits, error))
			return FALSE;
		if (waits == NULL)
			return TRUE;
		say(walk, counts, waits);
		if (axis_job_context_wait(walk->context, step))
			return TRUE;
		waited += step;
	}
}

/* A fault of the database itself, not of one album. */
static gboolean
database_away(const GError *error)
{
	return g_error_matches(error, AXIS_DB_ERROR, AXIS_DB_ERROR_CONNECT) ||
		g_error_matches(error, AXIS_DB_ERROR, AXIS_DB_ERROR_CONNECTION_LOST);
}

static gboolean
walk_plan(
	Walk    *walk,
	GError **error
){
	GCancellable *cancellable = axis_job_context_get_cancellable(walk->context);

	for (;;) {
		g_autoptr(GError) local = NULL;
		Counts counts;
		gboolean wanted = FALSE;
		gint64 album = 0;

		if (stopped(walk, error))
			return FALSE;
		if (!count(walk, &counts, &local)) {
			if (local != NULL) {
				g_propagate_error(error, g_steal_pointer(&local));
				return FALSE;
			}
			say_last(walk, 1.0, "The album was removed from Axis, so there is nothing to compare");
			return TRUE;
		}
		if (!counts.comparing) {
			if (counts.all > 0)
				say_end(walk, &counts);
			else
				say_last(walk, 1.0, "Nothing is left to compare: a newer comparison took the albums, or they were"
					" removed from Axis");
			return TRUE;
		}
		if (!next_album(walk, &album, error))
			return FALSE;
		if (album == 0) {
			const gint64 began = g_get_monotonic_time();

			/* The next job is only for an album that waits for its next try,
			 * and is queued last, so that a cancel until then ends both.
			 * Without one the plan is done, or an album is due by now. */
			if (!settle(walk, error))
				return FALSE;
			if (!count(walk, &counts, &local)) {
				if (local == NULL)
					continue;
				g_propagate_error(error, g_steal_pointer(&local));
				return FALSE;
			}
			if (!counts.comparing || counts.wait_ms == 0)
				continue;
			say_end(walk, &counts);
			if (stopped(walk, error))
				return FALSE;
			return go_on_later(walk, MAX(counts.wait_ms - (g_get_monotonic_time() - began) / 1000, 1000), error);
		}
		if (!give_way(walk, &counts, &wanted, error))
			return FALSE;
		if (stopped(walk, error))
			return FALSE;
		say(walk, &counts, NULL);
		if (wanted) {
			if (!go_on_later(walk, 0, error))
				return FALSE;
			say(walk, &counts, "a shorter comparison goes first");
			return TRUE;
		}
		if (!mark(walk, album, TRUE, error))
			return FALSE;
		if (axis_music_fix_compare(walk->self, album, cancellable, &local))
			continue;
		if (stopped(walk, error)) {
			unmark(walk, album);
			return FALSE;
		}
		/* (The queue tries the job again, and the album has no part in it.) */
		if (database_away(local)) {
			unmark(walk, album);
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
		if (!note_failure(walk, album, local->message, error))
			return FALSE;
	}
}

gboolean
axis_music_fix_walk(
	AxisMusic       *self,
	AxisJobContext  *context,
	GError         **error
){
	JsonObject *payload = axis_job_context_get_payload(context);
	Walk walk = { self, context, 0, NULL, AXIS_MUSIC_FIX_SCOPE_ALL, 0 };
	gboolean ok;

	walk.plan = payload != NULL ? json_object_get_int_member_with_default(payload, "plan", 0) : 0;
	walk.turn = payload != NULL && json_object_get_int_member_with_default(payload, "turn", 0) == 1 ? 1 : 0;
	if (walk.plan <= 0) {
		g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_PERMANENT, "the job names no comparison");
		return FALSE;
	}
	if (cancelled_before(&walk, json_object_get_int_member_with_default(payload, "after", 0), error))
		return FALSE;
	walk.plan_text = int_text(walk.plan);
	/* Its reads wait for everyone else's, on a disk whose scheduler knows
	 * classes.  (Per thread on Linux, and the thread is this queue's alone;
	 * the class goes back all the same.) */
	if (syscall(SYS_ioprio_set, IOPRIO_WHO_PROCESS, 0, IOPRIO_CLASS_IDLE << IOPRIO_CLASS_SHIFT) != 0)
		g_debug("music: the idle I/O class is not available: %s", g_strerror(errno));
	ok = note_ended(&walk, error) && walk_plan(&walk, error);
	(void)syscall(SYS_ioprio_set, IOPRIO_WHO_PROCESS, 0, 0);
	g_free(walk.plan_text);
	return ok;
}
