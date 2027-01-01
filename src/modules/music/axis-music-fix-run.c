/*
 * axis-music-fix-run.c - Fix tags: what a person confirms for a run, and when
 * a run may begin an album
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 6, task 8.7; design.md section 13, A run, and one
 * file's write.)  A run is one confirmation: at most AXIS_MUSIC_FIX_BULK_ALBUMS
 * albums of one plan, the groups of fields ticked, and its limits.  It is made
 * here alone, by a person's yes to a page that said what it would do
 * (AxisMusicFixBatch.digest), and only while Fix tags is on and storage is not
 * read-only.  At most one run waits or runs on an installation.
 *
 * A run that ended before it came to all of its albums can go on
 * (axis_music_fix_go_on_confirm(), task 8.17): the same run, so that its undo is
 * one undo, with a person's yes of its own and every rule of a new run.
 *
 * This file writes rows of the database and no file.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "modules/music/axis-music-fix-private.h"
#include "modules/music/axis-music-fix-write.h"

#include <string.h>

#include "import/axis-import.h"

#define DAY_S 86400
#define DAY_MINUTES 1440

/* How often a run reads or writes each byte of a file: the writer's copy and
 * its comparison read the original; the new file is written, compared, and
 * read back (design.md section 13, Pace, stop and progress). */
#define PASSES 5

/* The albums a of the plan $1 that a run may write, with its music_album m;
 * $2: the groups kept in every album now; $3: "Write the files Axis can".  A
 * run looks at each again before it begins it.  (A file without track_writes
 * was compared by a version that did not ask what puts it on its track: it is
 * unsure too.) */
#define MAY "a.plan_id = $1::bigint AND a.state = 'planned' AND a.run_id IS NULL AND NOT m.tags_skipped AND " \
	AXIS_MUSIC_WEB_TAGS_CHANGES_SQL " AND NOT " AXIS_MUSIC_WEB_TAGS_UNSURE_SQL " AND ($3::boolean OR NOT " \
	AXIS_MUSIC_WEB_TAGS_LEFT_SQL ") AND " \
	AXIS_MUSIC_WEB_TAGS_KEEP_SQL("$2")

/* The albums a, with m, that the run r may go on with; $2: as above.  Those that
 * it did not come to, and those that it left without a file begun, for want of
 * room or since a program had a file open: that passes.  Not one that was
 * compared again since: what was confirmed is not its plan any more; nor one whose
 * library folder is gone (IN_A_FOLDER).  They are
 * of one confirmation, so that there are never more than one may cover.  A run
 * that ended before it was noted what it left (left_albums) has none: nobody could
 * say which albums stay out. */
#define IN_A_FOLDER "NOT EXISTS (SELECT 1 FROM music_tag_file s WHERE s.tag_album_id = a.id AND s.verdict <> 'left' AND" \
	" s.root_id IS NULL)"
#define GOES_ON_WITH IN_A_FOLDER " AND r.left_albums IS NOT NULL AND ((a.left_by = r.id AND a.run_id IS NULL AND a.state =" \
	" 'planned') OR (a.run_id = r.id AND a.state =" \
	" 'not_written' AND a.reason IN ('share_full', 'never_fits', 'kept_open') AND NOT EXISTS (SELECT 1 FROM music_tag_file s" \
	" WHERE s.tag_album_id = a.id AND s.step IS NOT NULL))) AND NOT EXISTS (SELECT 1 FROM music_tag_album n WHERE n.album_id" \
	" = a.album_id AND n.id > a.id) AND NOT m.tags_skipped AND " AXIS_MUSIC_WEB_TAGS_CHANGES_SQL " AND NOT " \
	AXIS_MUSIC_WEB_TAGS_UNSURE_SQL " AND (r.partial OR NOT " AXIS_MUSIC_WEB_TAGS_LEFT_SQL ") AND " \
	AXIS_MUSIC_WEB_TAGS_KEEP_SQL("$2")

/* The numbers of the albums (id) that @may selects, with the fields @groups,
 * and their digest, which begins with @seed. */
#define COUNTED(may, groups, seed) "WITH may AS (" may ")," \
	" files AS (SELECT may.id AS album, f.id, f.size FROM may JOIN music_tag_file f ON f.tag_album_id = may.id" \
	"  WHERE f.verdict = 'changes' AND EXISTS (SELECT 1 FROM music_tag_change c WHERE c.tag_file_id = f.id" \
	"  AND c.action IN ('added', 'changed', 'style', 'removed') AND c.field_group = ANY (" groups "::text[])))" \
	" SELECT count(DISTINCT album), count(*), coalesce(sum(size), 0)::bigint, md5(concat_ws('|', " seed \
	", string_agg(album || ':' || id || ':' || size, ',' ORDER BY id))), coalesce(array_agg(DISTINCT album), '{}')::text" \
	" FROM files"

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
	GError      **error,
	gint          code,
	const gchar  *text
){
	g_set_error_literal(error, AXIS_MUSIC_ERROR, code, text);
	return FALSE;
}

/* ── The limits ─────────────────────────────────────────────────── */

gint64
axis_music_fix_run_seconds(
	gint64 bytes,
	guint  files,
	guint  rate_mb
){
	const gint64 rate = (gint64)MAX(rate_mb, 1) * 1000 * 1000;

	return MAX(bytes, 0) / rate * PASSES + (MAX(bytes, 0) % rate * PASSES + rate - 1) / rate + files;
}

gint64
axis_music_fix_run_wait_s(
	gint   window_start,
	gint   window_end,
	gint   now_s,
	gint64 needs_s
){
	gint64 length;
	gint64 into;

	if (window_start < 0 || window_end < 0)
		return 0;
	length = (gint64)((window_end - window_start + DAY_MINUTES) % DAY_MINUTES) * 60;
	into = (now_s - (gint64)window_start * 60 + DAY_S) % DAY_S;
	/* (One that is longer than the window begins with it, within its first
	 * minute; it is finished past its end.) */
	if (into < length && (needs_s <= length - into || (needs_s > length && into < 60)))
		return 0;
	return DAY_S - into;
}

/* @a + @b, at most the largest number there is. */
static guint64
plus(
	guint64 a,
	guint64 b
){
	return a > G_MAXUINT64 - b ? G_MAXUINT64 : a + b;
}

guint64
axis_music_fix_all_room(
	guint64 free_bytes,
	guint64 floor_bytes,
	guint64 held_bytes
){
	const guint64 all = plus(free_bytes, held_bytes);

	return all > floor_bytes ? all - floor_bytes : 0;
}

AxisMusicFixRoom
axis_music_fix_run_room_of(
	guint64 all_bytes,
	guint64 free_bytes,
	guint64 floor_bytes,
	guint64 held_bytes,
	guint64 needs_bytes,
	guint   share
){
	const guint64 most = all_bytes / 100 * MIN(share, 90);
	/* What the album's new files must leave free: the floor, and what is not
	 * Fix tags' to take. */
	const guint64 leaves = plus(plus(needs_bytes, floor_bytes), all_bytes - most);

	if (needs_bytes > most)
		return AXIS_MUSIC_FIX_ROOM_NEVER;
	if (held_bytes <= most - needs_bytes && free_bytes >= leaves)
		return AXIS_MUSIC_FIX_ROOM_FITS;
	/* (Not even with every original gone.) */
	return plus(free_bytes, held_bytes) < leaves ? AXIS_MUSIC_FIX_ROOM_DISK : AXIS_MUSIC_FIX_ROOM_SHARE;
}

AxisMusicFixRoom
axis_music_fix_run_room(
	guint64 free_bytes,
	guint64 floor_bytes,
	guint64 held_bytes,
	guint64 needs_bytes,
	guint   share
){
	return axis_music_fix_run_room_of(axis_music_fix_all_room(free_bytes, floor_bytes, held_bytes), free_bytes, floor_bytes,
		held_bytes, needs_bytes, share);
}

guint64
axis_music_fix_floor_bytes(AxisMusic *self)
{
	if (self->settings == NULL || axis_settings_lookup(self->settings, AXIS_IMPORT_SETTING_FREE_FLOOR, NULL) == NULL)
		return 100 * 1024 * 1024;
	return (guint64)MAX(axis_settings_get_byte_size(self->settings, AXIS_IMPORT_SETTING_FREE_FLOOR), 0);
}

/* ── What a person confirms ─────────────────────────────────────── */

gchar *
axis_music_fix_group_array(guint groups)
{
	GString *out = g_string_new("{");
	guint i;

	for (i = 0; i < AXIS_MUSIC_FIX_N_GROUPS; i++) {
		if ((groups & (1u << i)) != 0)
			g_string_append_printf(out, "%s%s", out->len > 1 ? "," : "", axis_music_fix_group_name((AxisMusicFixGroup)i));
	}
	g_string_append_c(out, '}');
	return g_string_free(out, FALSE);
}

void
axis_music_fix_batch_clear(AxisMusicFixBatch *batch)
{
	g_free(batch->digest);
	g_free(batch->ids);
	g_clear_pointer(&batch->disks, g_ptr_array_unref);
	memset(batch, 0, sizeof(*batch));
}

static void
disk_free(gpointer data)
{
	AxisMusicFixDisk *disk = data;

	g_free(disk->name);
	g_free(disk);
}

/* The room of the batch's albums, one after another as a run comes to them:
 * each new file takes room of the disk, and its original stays in the recycle
 * folder and counts as held, until its period ends (has_room() of
 * axis-music-fix-tags-run.c). */
static gboolean
room_on(
	AxisMusic          *self,
	AxisDbConn         *conn,
	const gchar        *groups,
	AxisMusicFixBatch  *batch,
	GError            **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	const gchar *params[2] = { batch->ids, groups };
	const guint share = axis_music_fix_tags_room_share(self);
	const guint64 floor_bytes = axis_music_fix_floor_bytes(self);
	AxisMusicFixDisk *disk = NULL;
	AxisMusicFixHeld held = { 0 };
	guint64 room = 0;
	guint i;

	batch->disks = g_ptr_array_new_with_free_func(disk_free);
	/* (The files that take() of axis-music-fix-tags-run.c asks the disk of.) */
	if (!axis_db_conn_exec(conn, "SELECT CASE WHEN count(DISTINCT r.volume_id) = 1 AND count(*) = count(r.volume_id)"
	        " THEN min(r.volume_id) ELSE 0 END AS volume, coalesce(sum(f.size) FILTER (WHERE f.verdict = 'changes' AND EXISTS"
	        " (SELECT 1 FROM music_tag_change c WHERE c.tag_file_id = f.id AND c.action IN ('added', 'changed', 'style',"
	        " 'removed') AND c.field_group = ANY ($2::text[]))), 0)::bigint FROM music_tag_album a JOIN music_tag_file f"
	        " ON f.tag_album_id = a.id LEFT JOIN library_root r ON r.id = f.root_id WHERE a.id = ANY ($1::bigint[])"
	        " AND f.verdict <> 'left' GROUP BY a.id ORDER BY volume, a.place", 2, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		const gint64 volume = row_int(rows, i, 0);
		const guint64 needs = (guint64)MAX(row_int(rows, i, 1), 0);

		if (disk == NULL || disk->volume != volume) {
			g_autoptr(AxisVolumeInfo) info = volume > 0 ? axis_storage_get_volume(self->storage, volume) : NULL;

			disk = g_new0(AxisMusicFixDisk, 1);
			g_ptr_array_add(batch->disks, disk);
			disk->volume = volume;
			disk->name = g_strdup(info != NULL ? info->name : "A disk that Axis does not know");
			disk->online = info != NULL && info->state == AXIS_VOLUME_ONLINE;
			disk->known = disk->online && info->has_space;
			room = disk->known ? info->available_bytes : 0;
			memset(&held, 0, sizeof(held));
			if (volume > 0 && !axis_music_fix_held(self, volume, &held, error))
				return FALSE;
			disk->held = held.bytes;
			disk->most = axis_music_fix_all_room(room, floor_bytes, held.bytes) / 100 * MIN(share, 90);
		}
		disk->albums++;
		disk->bytes += (gint64)needs;
		if (volume == 0)
			continue;
		/* (An album waits behind one that waits on its disk.) */
		if (disk->known && (disk->waits > 0 || axis_music_fix_run_room(room - (guint64)disk->fit_bytes, floor_bytes,
		    disk->held + (guint64)disk->fit_bytes, needs, share) != AXIS_MUSIC_FIX_ROOM_FITS)) {
			if (axis_music_fix_run_room(room + held.ending, floor_bytes, held.bytes - held.ending, needs, share) ==
			    AXIS_MUSIC_FIX_ROOM_FITS) {
				disk->waits++;
				batch->waits++;
			}
			continue;
		}
		disk->fits++;
		disk->fit_bytes += (gint64)needs;
		batch->fits++;
	}
	return TRUE;
}

static gboolean
counted(
	AxisMusic          *self,
	AxisDbConn         *conn,
	const gchar        *sql,
	guint               n_params,
	const gchar *const *params,
	const gchar        *groups,
	AxisMusicFixBatch  *batch,
	GError            **error
){
	g_autoptr(AxisDbResult) row = NULL;

	memset(batch, 0, sizeof(*batch));
	if (!axis_db_conn_exec(conn, sql, n_params, params, &row, error))
		return FALSE;
	batch->ids = g_strdup(axis_db_result_get_text(row, 0, 4));
	batch->albums = (guint)row_int(row, 0, 0);
	batch->files = (guint)row_int(row, 0, 1);
	batch->bytes = row_int(row, 0, 2);
	batch->digest = g_strdup(axis_db_result_get_text(row, 0, 3));
	return room_on(self, conn, groups, batch, error);
}

/* The digest is of the plan, its albums and what is asked of them: a page that
 * shows other numbers than those that would be written has another one.  The
 * plan's last run is in it too, and how often one of its runs went on: a yes is
 * for one run, also when that run was stopped before it wrote anything. */
static gboolean
batch_on(
	AxisMusic              *self,
	AxisDbConn             *conn,
	gint64                  plan,
	const AxisMusicFixAsk  *ask,
	AxisMusicFixBatch      *batch,
	GError                **error
){
	g_autofree gchar *id = int_text(plan);
	g_autofree gchar *every = axis_music_fix_tags_keep_array(self);
	g_autofree gchar *groups = axis_music_fix_group_array(ask->groups);
	const gchar *params[4] = { id, every, ask->partial ? "true" : "false", groups };

	return counted(self, conn, COUNTED("SELECT a.id, a.place FROM music_tag_album a JOIN music_album m ON m.id = a.album_id"
		" WHERE " MAY " ORDER BY a.place LIMIT " G_STRINGIFY(AXIS_MUSIC_FIX_BULK_ALBUMS), "$4", "$1::text, $3::text, $4::text,"
		" (SELECT concat(max(r.id), '+', sum(r.gone_on)) FROM music_tag_run r WHERE r.plan_id = $1::bigint)"), 4, params,
		groups, batch, error);
}

gboolean
axis_music_fix_batch(
	AxisMusic              *self,
	gint64                  plan,
	const AxisMusicFixAsk  *ask,
	AxisMusicFixBatch      *batch,
	GError                **error
){
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && ask != NULL && batch != NULL, FALSE);

	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = batch_on(self, conn, plan, ask, batch, error);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_music_fix_tags_tried(AxisMusic *self)
{
	g_autofree gchar *tried = NULL;

	if (self->settings != NULL && axis_settings_lookup(self->settings, AXIS_MUSIC_SETTING_FIX_TAGS_TRIED, NULL) != NULL)
		tried = axis_settings_get_string(self->settings, AXIS_MUSIC_SETTING_FIX_TAGS_TRIED);
	return tried != NULL && tried[0] != '\0';
}

gboolean
axis_music_fix_may_write(
	AxisMusic  *self,
	GError    **error
){
	g_return_val_if_fail(self != NULL, FALSE);

	if (!axis_music_fix_tags(self))
		return refuse(error, AXIS_MUSIC_ERROR_REFUSED,
			"Fix tags is off. An administrator switches it on in Music settings.");
	if (axis_storage_is_read_only_mode(self->storage))
		return refuse(error, AXIS_MUSIC_ERROR_REFUSED, "Read-only storage is on, so Axis writes no file.");
	/* (At 0 an original would go with the next cleanup.) */
	if (axis_music_recycle_retention(self) < DAY_S)
		return refuse(error, AXIS_MUSIC_ERROR_REFUSED, "Keep replaced files is set to less than a day. Fix tags keeps "
			"each original for at least a day.");
	return TRUE;
}

/* The first write of an installation is one album, which a person looks at
 * before any other is written. */
static gboolean
first_first(
	AxisMusic     *self,
	AxisDbConn    *conn,
	const gchar   *plan,
	GError       **error
){
	g_autoptr(AxisDbResult) row = NULL;
	const gchar *params[1] = { plan };

	if (axis_music_fix_tags_tried(self))
		return TRUE;
	if (!axis_db_conn_exec(conn, "SELECT (scope = 'album')::integer, (EXISTS (SELECT 1 FROM music_tag_album"
	        " WHERE state IN ('writing', 'putting_back', 'written', 'part_written')))::integer, (EXISTS (SELECT 1 FROM"
	        " music_tag_album WHERE state = 'part_written'))::integer FROM music_tag_plan WHERE id = $1::bigint", 1, params,
	        &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) > 0 && row_int(row, 0, 2) != 0)
		return refuse(error, AXIS_MUSIC_ERROR_REFUSED, AXIS_MUSIC_FIX_FIRST_IN_PART);
	if (axis_db_result_get_n_rows(row) > 0 && row_int(row, 0, 0) == 0)
		return refuse(error, AXIS_MUSIC_ERROR_REFUSED,
			"Write one album first, from its own plan, and look at it in your player.");
	if (axis_db_result_get_n_rows(row) > 0 && row_int(row, 0, 1) != 0)
		return refuse(error, AXIS_MUSIC_ERROR_REFUSED, "Look at the first album that Fix tags wrote in your player, and "
			"say on its page that it looks right. Axis writes no other album until then.");
	return TRUE;
}

/* The confirmation, in the transaction of @conn. */
static gboolean
confirm_on(
	AxisMusic              *self,
	AxisDbConn             *conn,
	gint64                  plan,
	const AxisMusicFixAsk  *ask,
	const gchar            *digest,
	const gchar            *by,
	gint64                 *run,
	GError                **error
){
	g_auto(AxisMusicFixBatch) batch = { 0 };
	g_autoptr(AxisDbResult) state = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) taken = NULL;
	g_autofree gchar *id = int_text(plan);
	g_autofree gchar *every = axis_music_fix_tags_keep_array(self);
	g_autofree gchar *groups = axis_music_fix_group_array(ask->groups);
	g_autofree gchar *from = ask->window_start >= 0 ? int_text(ask->window_start) : NULL;
	g_autofree gchar *to = ask->window_start >= 0 ? int_text(ask->window_end) : NULL;
	g_autofree gchar *share = int_text(axis_music_fix_tags_room_share(self));
	g_autofree gchar *run_id = NULL;
	const gchar *params[9] = { id, NULL };

	/* (One confirmation after another, and not beside a comparison that is
	 * asked for: its lock.) */
	if (!axis_music_fix_lock_presses(conn, error) ||
	    !axis_db_conn_exec(conn, "SELECT state, (SELECT count(*) FROM music_tag_run WHERE state IN ('waiting', 'running')),"
	        " (SELECT count(*) FROM music_tag_undo WHERE state IN ('waiting', 'running'))"
	        " FROM music_tag_plan WHERE id = $1::bigint FOR UPDATE", 1, params, &state, error))
		return FALSE;
	if (axis_db_result_get_n_rows(state) == 0)
		return refuse(error, AXIS_MUSIC_ERROR_NOT_FOUND, "There is no such plan.");
	if (strcmp(axis_db_result_get_text(state, 0, 0), "ready") != 0)
		return refuse(error, AXIS_MUSIC_ERROR_EXPIRED, "The plan is not ready: its albums are still compared, or a newer "
			"plan took them.");
	if (row_int(state, 0, 1) != 0)
		return refuse(error, AXIS_MUSIC_ERROR_IN_FLIGHT, "Fix tags is writing already. Wait until that run is done.");
	if (row_int(state, 0, 2) != 0)
		return refuse(error, AXIS_MUSIC_ERROR_IN_FLIGHT, "An undo of Fix tags goes on. Wait until it is done.");
	if (!first_first(self, conn, id, error) || !batch_on(self, conn, plan, ask, &batch, error))
		return FALSE;
	if (batch.albums == 0)
		return refuse(error, AXIS_MUSIC_ERROR_EXPIRED, "The plan has no album left that Axis can write with these "
			"fields.");
	if (g_strcmp0(batch.digest, digest) != 0)
		return refuse(error, AXIS_MUSIC_ERROR_EXPIRED, "The plan changed since the page was shown, so nothing was "
			"confirmed. Look at it again.");
	/* (A run would come to the end of it without a file written.) */
	if (batch.fits + batch.waits == 0)
		return refuse(error, AXIS_MUSIC_ERROR_REFUSED, AXIS_MUSIC_FIX_NO_ROOM);
	params[1] = groups;
	params[2] = ask->partial ? "true" : "false";
	params[3] = ask->keep_date ? "true" : "false";
	params[4] = from;
	params[5] = to;
	params[6] = share;
	params[7] = by;
	if (!axis_db_conn_exec(conn, "INSERT INTO music_tag_run (plan_id, field_groups, partial, keep_date, window_start,"
	        " window_end, room_share, confirmed_by) VALUES ($1::bigint, $2::text[], $3::boolean, $4::boolean, $5::integer,"
	        " $6::integer, $7::integer, $8) RETURNING id", 8, params, &row, error))
		return FALSE;
	*run = row_int(row, 0, 0);
	run_id = int_text(*run);
	params[1] = every;
	params[3] = batch.ids;
	params[4] = run_id;
	if (!axis_db_conn_exec(conn, "UPDATE music_tag_album o SET run_id = $5::bigint, left_by = NULL FROM music_tag_album a JOIN music_album m"
	        " ON m.id = a.album_id WHERE o.id = a.id AND a.id = ANY ($4::bigint[]) AND " MAY " RETURNING o.id", 5, params, &taken, error))
		return FALSE;
	/* (The albums that were counted, and no other in the place of one of them.
	 * Both read under the plan's lock, but what a person keeps or skips is
	 * another row: it may have changed between the two.) */
	if (axis_db_result_get_n_rows(taken) != batch.albums)
		return refuse(error, AXIS_MUSIC_ERROR_EXPIRED, "The plan changed since the page was shown, so nothing was "
			"confirmed. Look at it again.");
	return axis_music_fix_run_queue(conn, FALSE, error);
}

gboolean
axis_music_fix_run_confirm(
	AxisMusic              *self,
	gint64                  plan,
	const AxisMusicFixAsk  *ask,
	const gchar            *digest,
	const gchar            *by,
	gint64                 *run,
	GError                **error
){
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && ask != NULL && run != NULL && by != NULL && by[0] != '\0', FALSE);

	*run = 0;
	if (!axis_music_fix_may_write(self, error))
		return FALSE;
	if (ask->groups == 0 || ask->groups >= 1u << AXIS_MUSIC_FIX_N_GROUPS)
		return refuse(error, AXIS_MUSIC_ERROR_INVALID, "No field is ticked, so there is nothing to write.");
	if (ask->window_start >= 0 && (ask->window_start >= DAY_MINUTES || ask->window_end < 0 ||
	    ask->window_end >= DAY_MINUTES || ask->window_start == ask->window_end))
		return refuse(error, AXIS_MUSIC_ERROR_INVALID, "The hours are not two times of a day.");
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && confirm_on(self, conn, plan, ask, digest, by, run, error) &&
		axis_db_conn_commit(conn, error);
	if (!ok) {
		axis_db_conn_rollback(conn, NULL);
		*run = 0;
	}
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_music_fix_looks_right(
	AxisMusic    *self,
	gint64        album,
	const gchar  *by,
	gboolean     *changed,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(album);
	g_autofree gchar *value = NULL;
	const gchar *params[1] = { id };
	AxisDbConn *conn;
	gboolean undo = FALSE;

	g_return_val_if_fail(self != NULL && by != NULL && by[0] != '\0' && changed != NULL, FALSE);

	*changed = FALSE;
	if (axis_music_fix_tags_tried(self))
		return TRUE;
	if (self->settings == NULL)
		return refuse(error, AXIS_MUSIC_ERROR_REFUSED, "Axis has no settings to store the answer in.");
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	/* (No undo of the album is confirmed between the look and the answer: it
	 * takes the same lock.) */
	if (!axis_db_conn_begin(conn, error) || !axis_music_fix_lock_presses(conn, error) ||
	    !axis_music_fix_undo_active(conn, album, &undo, error) ||
	    !axis_db_conn_exec(conn, "SELECT count(*) FILTER (WHERE id = (SELECT max(id) FROM music_tag_album WHERE album_id ="
	        " $1::bigint AND run_id IS NOT NULL) AND state = 'written'), count(*) FILTER (WHERE state IN ('writing',"
	        " 'putting_back', 'part_written')) FROM music_tag_album", 1, params, &row, error))
		goto out;
	if (undo) {
		(void)refuse(error, AXIS_MUSIC_ERROR_REFUSED, "An undo of this album is confirmed, so its new tags do not stay. "
			"Stop the undo first if you want to keep them.");
		goto out;
	}
	if (row_int(row, 0, 0) == 0 || row_int(row, 0, 1) != 0) {
		(void)refuse(error, AXIS_MUSIC_ERROR_REFUSED, "Fix tags has not written this album whole, or it was undone, so "
			"there is nothing to say of it yet.");
		goto out;
	}
	if (!axis_music_fix_point(self, "looks-right", error))
		goto out;
	value = g_strdup_printf("%" G_GINT64_FORMAT " %" G_GINT64_FORMAT " %s", album, g_get_real_time() / G_USEC_PER_SEC, by);
	*changed = axis_settings_set(self->settings, AXIS_MUSIC_SETTING_FIX_TAGS_TRIED, value, error);

out:
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return *changed;
}

gboolean
axis_music_fix_run_stop(
	AxisMusic  *self,
	gint64      run,
	GError    **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(run);
	const gchar *params[1] = { id };
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL, FALSE);

	if (!axis_db_pool_exec(self->pool, "UPDATE music_tag_run SET stop_asked = true WHERE id = $1::bigint"
	        " AND state IN ('waiting', 'running') RETURNING id", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return refuse(error, AXIS_MUSIC_ERROR_NOT_FOUND, "The run is not going on.");
	/* (Its job may wait until the night, or for a disk.) */
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_music_fix_run_queue(conn, TRUE, error);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_music_fix_run_stop_any(
	AxisMusic  *self,
	GError    **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(GError) local = NULL;

	g_return_val_if_fail(self != NULL, FALSE);

	if (!axis_db_pool_exec(self->pool, "SELECT id FROM music_tag_run WHERE state IN ('waiting', 'running')", 0, NULL, &row,
	        error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0 || axis_music_fix_run_stop(self, row_int(row, 0, 0), &local) ||
	    g_error_matches(local, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND))
		return TRUE;
	g_propagate_error(error, g_steal_pointer(&local));
	return FALSE;
}

gboolean
axis_music_fix_run_end(
	AxisDbConn   *conn,
	gint64        run,
	gboolean      stopped,
	GError      **error
){
	g_autofree gchar *id = int_text(run);
	const gchar *params[2] = { id, stopped ? "stopped" : "done" };

	/* The albums that it did not come to are the plan's again, to be confirmed
	 * anew, by a new run or for this one to go on: a yes holds until its run
	 * ends. */
	return axis_db_conn_exec(conn, "WITH left_over AS (UPDATE music_tag_album SET run_id = NULL, left_by = $1::bigint,"
		" run_tries = 0, run_try_at = NULL WHERE run_id = $1::bigint AND state = 'planned' RETURNING id)"
		" UPDATE music_tag_run SET state = $2, ended_at = now(), waits_for = NULL, waits_until = NULL, left_albums ="
		" (SELECT count(*) FROM left_over) WHERE id = $1::bigint AND state IN ('waiting', 'running')", 2, params, NULL, error);
}

/* ── Going on ───────────────────────────────────────────────────── */

void
axis_music_fix_go_on_clear(AxisMusicFixGoOn *go)
{
	g_free(go->title);
	g_free(go->by);
	g_free(go->blocked);
	g_clear_pointer(&go->outs, axis_db_result_free);
	g_clear_pointer(&go->taken_back, axis_db_result_free);
	axis_music_fix_batch_clear(&go->batch);
	memset(go, 0, sizeof(*go));
}

/* The run r was undone as a whole: such an undo is over, and it took an album
 * back, or it came to the end of the run's albums and none of them says that it
 * did not; or an undo by the values of the whole run wrote an album.  (One of a
 * single album says nothing of the others.) */
#define UNDONE "EXISTS (SELECT 1 FROM music_tag_undo u WHERE u.run_id = r.id AND u.tag_album_id IS NULL AND u.state IN" \
	" ('done', 'stopped') AND (EXISTS (SELECT 1 FROM music_tag_album b WHERE b.undo_id = u.id AND b.state IN ('undone'," \
	" 'part_written')) OR (u.state = 'done' AND NOT EXISTS (SELECT 1 FROM music_tag_album b WHERE b.undo_id = u.id AND" \
	" b.state = 'written')))) OR EXISTS (SELECT 1 FROM music_tag_plan v JOIN music_tag_album b ON b.plan_id = v.id WHERE" \
	" v.undoes = r.id AND v.scope = 'run' AND b.state IN ('written', 'part_written'))"

/* The run, what it wrote, and what it can go on with; @lock: under the locks of
 * a confirmation. */
static gboolean
go_on_load(
	AxisMusic         *self,
	AxisDbConn        *conn,
	gint64             run,
	gboolean           lock,
	AxisMusicFixGoOn  *go,
	GError           **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) done = NULL;
	g_autofree gchar *id = int_text(run);
	g_autofree gchar *every = axis_music_fix_tags_keep_array(self);
	g_auto(GStrv) names = NULL;
	const gchar *params[2] = { id, every };
	guint i;
	guint k;

	memset(go, 0, sizeof(*go));
	/* (The plan's row as confirm_on() takes it, before those of its albums.) */
	if ((lock && !axis_db_conn_exec(conn, "SELECT 1 FROM music_tag_plan WHERE id = (SELECT plan_id FROM music_tag_run WHERE"
	        " id = $1::bigint) FOR UPDATE", 1, params, NULL, error)) ||
	    !axis_db_conn_exec(conn, "SELECT r.plan_id, p.album_id, coalesce(t.title, p.label), (p.state = 'ready')::integer,"
	        " (r.state IN ('stopped', 'done'))::integer, array_to_string(r.field_groups, ','), r.partial::integer,"
	        " r.keep_date::integer, coalesce(r.window_start, -1), coalesce(r.window_end, -1), r.rate_mb, r.confirmed_by,"
	        " extract(epoch FROM r.confirmed_at)::bigint, r.left_albums,"
	        " r.field_groups::text, (" UNDONE ")::integer FROM music_tag_run r JOIN music_tag_plan p ON p.id = r.plan_id LEFT JOIN music_album m"
	        " ON m.id = p.album_id LEFT JOIN meta_title t ON t.id = m.title_id WHERE r.id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return refuse(error, AXIS_MUSIC_ERROR_NOT_FOUND, "There is no such run.");
	go->plan = row_int(row, 0, 0);
	go->album = row_int(row, 0, 1);
	go->title = g_strdup(axis_db_result_get_text(row, 0, 2));
	go->ended = row_int(row, 0, 4) != 0;
	go->undone = row_int(row, 0, 15) != 0;
	names = g_strsplit(axis_db_result_get_text(row, 0, 5), ",", -1);
	for (i = 0; i < AXIS_MUSIC_FIX_N_GROUPS; i++) {
		for (k = 0; names[k] != NULL; k++) {
			if (strcmp(names[k], axis_music_fix_group_name((AxisMusicFixGroup)i)) == 0)
				go->ask.groups |= 1u << i;
		}
	}
	go->ask.partial = row_int(row, 0, 6) != 0;
	go->ask.keep_date = row_int(row, 0, 7) != 0;
	go->ask.window_start = (gint)row_int(row, 0, 8);
	go->ask.window_end = (gint)row_int(row, 0, 9);
	go->rate_mb = (guint)row_int(row, 0, 10);
	go->by = g_strdup(axis_db_result_get_text(row, 0, 11));
	go->at = row_int(row, 0, 12);
	if (!axis_db_conn_exec(conn, "SELECT count(DISTINCT a.id) FILTER (WHERE a.state = 'written'), count(f.id) FILTER (WHERE"
	        " a.state = 'written' AND f.step = 'settled') FROM music_tag_album a LEFT JOIN music_tag_file f ON f.tag_album_id ="
	        " a.id WHERE a.run_id = $1::bigint", 1, params, &done, error) ||
	    !axis_db_conn_exec(conn, "SELECT a.album_id, t.title, CASE WHEN a.state = 'part_written' THEN 'undo_in_part' END FROM"
	        " music_tag_album a JOIN music_album m ON m.id = a.album_id JOIN meta_title t ON t.id = m.title_id WHERE a.run_id ="
	        " $1::bigint AND (a.state = 'undone' OR (a.state = 'part_written' AND a.undo_over IS NOT NULL AND EXISTS (SELECT 1 FROM"
	        " music_tag_file f WHERE f.tag_album_id = a.id AND f.step = 'undone'))) ORDER BY a.place", 1, params,
	        &go->taken_back, error))
		return FALSE;
	go->written = (guint)row_int(done, 0, 0);
	go->written_files = (guint)row_int(done, 0, 1);
	if (!go->ended)
		return TRUE;
	/* (Its plan is not ready any more once a newer one has all of its albums.) */
	if (!counted(self, conn, COUNTED("SELECT a.id, a.place FROM music_tag_run r JOIN music_tag_plan p ON p.id = r.plan_id"
	        " JOIN music_tag_album a ON a.plan_id = r.plan_id JOIN music_album m ON m.id = a.album_id WHERE r.id = $1::bigint AND"
	        " p.state = 'ready' AND " GOES_ON_WITH " ORDER BY a.place LIMIT " G_STRINGIFY(AXIS_MUSIC_FIX_BULK_ALBUMS),
	        "(SELECT field_groups FROM music_tag_run WHERE id = $1::bigint)", "'go on', $1::text, (SELECT gone_on FROM"
	        " music_tag_run WHERE id = $1::bigint)"), 2, params, axis_db_result_get_text(row, 0, 14), &go->batch, error) ||
	    !axis_db_conn_exec(conn, "SELECT a.album_id, t.title, CASE WHEN NOT " IN_A_FOLDER " THEN 'root_removed' WHEN m.tags_skipped THEN 'skipped' WHEN NOT "
	        AXIS_MUSIC_WEB_TAGS_KEEP_SQL("$2") " THEN 'keep_changed' ELSE 'compared_again' END FROM music_tag_run r JOIN"
	        " music_tag_plan p ON p.id = r.plan_id JOIN music_tag_album a ON a.left_by = r.id JOIN music_album m ON m.id ="
	        " a.album_id JOIN meta_title t ON t.id = m.title_id WHERE r.id = $1::bigint AND NOT (p.state = 'ready' AND "
	        GOES_ON_WITH ") ORDER BY a.place", 2, params, &go->outs, error))
		return FALSE;
	{
		g_autoptr(AxisDbResult) of = NULL;
		const gchar *ids[2] = { go->batch.ids, id };

		if (!axis_db_conn_exec(conn, "SELECT count(*) FILTER (WHERE left_by = $2::bigint), count(*) FILTER (WHERE run_id ="
		        " $2::bigint) FROM music_tag_album WHERE id = ANY ($1::bigint[])", 2, ids, &of, error))
			return FALSE;
		go->again = (guint)row_int(of, 0, 1);
		go->out = (guint)MAX(row_int(row, 0, 13) - row_int(of, 0, 0), 0);
	}
	return TRUE;
}

/* Whether the run may go on now, by every rule of a new one. */
static gboolean
go_on_may(
	AxisMusic               *self,
	AxisDbConn              *conn,
	const AxisMusicFixGoOn  *go,
	GError                 **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *plan = int_text(go->plan);

	if (!axis_db_conn_exec(conn, "SELECT (SELECT count(*) FROM music_tag_run WHERE state IN ('waiting', 'running')),"
	        " (SELECT count(*) FROM music_tag_undo WHERE state IN ('waiting', 'running'))", 0, NULL, &row, error))
		return FALSE;
	if (row_int(row, 0, 0) != 0)
		return refuse(error, AXIS_MUSIC_ERROR_IN_FLIGHT, "Fix tags is writing already. Wait until that run is done.");
	if (row_int(row, 0, 1) != 0)
		return refuse(error, AXIS_MUSIC_ERROR_IN_FLIGHT, "An undo of Fix tags goes on. Wait until it is done.");
	/* (A person who took back what it wrote does not have the rest written by one
	 * press.) */
	if (go->undone)
		return refuse(error, AXIS_MUSIC_ERROR_REFUSED, AXIS_MUSIC_FIX_UNDONE);
	if (go->batch.albums == 0)
		return refuse(error, AXIS_MUSIC_ERROR_EXPIRED, "The run has no album left that Axis can write as it was confirmed.");
	if (!axis_music_fix_may_write(self, error) || !first_first(self, conn, plan, error))
		return FALSE;
	if (go->batch.fits + go->batch.waits == 0)
		return refuse(error, AXIS_MUSIC_ERROR_REFUSED, AXIS_MUSIC_FIX_NO_ROOM);
	return TRUE;
}

gboolean
axis_music_fix_go_on_look(
	AxisMusic         *self,
	gint64             run,
	AxisMusicFixGoOn  *go,
	GError           **error
){
	g_autoptr(GError) refused = NULL;
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && go != NULL, FALSE);

	memset(go, 0, sizeof(*go));
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = go_on_load(self, conn, run, FALSE, go, error);
	if (ok && !go_on_may(self, conn, go, &refused)) {
		if (refused->domain == AXIS_MUSIC_ERROR) {
			go->blocked = g_strdup(refused->message);
		} else {
			g_propagate_error(error, g_steal_pointer(&refused));
			ok = FALSE;
		}
	}
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		axis_music_fix_go_on_clear(go);
	return ok;
}

/* The confirmation, in the transaction of @conn. */
static gboolean
go_on_confirm_on(
	AxisMusic    *self,
	AxisDbConn   *conn,
	gint64        run,
	const gchar  *digest,
	const gchar  *by,
	GError      **error
){
	g_auto(AxisMusicFixGoOn) go = { 0 };
	g_autoptr(AxisDbResult) taken = NULL;
	g_autofree gchar *id = int_text(run);
	g_autofree gchar *every = axis_music_fix_tags_keep_array(self);
	g_autofree gchar *share = int_text(axis_music_fix_tags_room_share(self));
	g_autofree gchar *out = NULL;
	const gchar *params[4] = { id, every, NULL, NULL };

	if (!axis_music_fix_lock_presses(conn, error) || !go_on_load(self, conn, run, TRUE, &go, error) ||
	    !go_on_may(self, conn, &go, error))
		return FALSE;
	if (g_strcmp0(go.batch.digest, digest) != 0)
		return refuse(error, AXIS_MUSIC_ERROR_EXPIRED, "What is left of the run changed since the page was shown, so nothing "
			"was confirmed. Look at it again.");
	params[2] = go.batch.ids;
	if (!axis_db_conn_exec(conn, "UPDATE music_tag_album o SET run_id = $1::bigint, left_by = NULL, state = 'planned', reason ="
	        " NULL, said = NULL, ended_at = NULL, run_tries = 0, run_try_at = NULL FROM music_tag_run r, music_tag_album a JOIN"
	        " music_album m ON m.id = a.album_id WHERE r.id = $1::bigint AND o.id = a.id AND a.id = ANY ($3::bigint[]) AND "
	        GOES_ON_WITH " RETURNING o.id", 3, params, &taken, error))
		return FALSE;
	/* (As in confirm_on().) */
	if (axis_db_result_get_n_rows(taken) != go.batch.albums)
		return refuse(error, AXIS_MUSIC_ERROR_EXPIRED, "What is left of the run changed since the page was shown, so nothing "
			"was confirmed. Look at it again.");
	/* The room of each disk is measured anew, as for a new run. */
	out = int_text(go.out);
	params[1] = share;
	params[2] = by;
	params[3] = out;
	return axis_db_conn_exec(conn, "UPDATE music_tag_album SET left_by = NULL WHERE left_by = $1::bigint", 1, params, NULL,
			error) &&
		axis_db_conn_exec(conn, "DELETE FROM music_tag_run_disk WHERE run_id = $1::bigint", 1, params, NULL, error) &&
		axis_db_conn_exec(conn, "UPDATE music_tag_run SET state = 'waiting', stop_asked = false, ended_at = NULL, waits_for ="
			" NULL, waits_until = NULL, room_share = $2::integer, gone_on = gone_on + 1, gone_on_by = $3, gone_on_at = now(),"
			" left_albums = 0, left_out = left_out + $4::integer WHERE id = $1::bigint", 4, params, NULL, error) &&
		axis_music_fix_run_queue(conn, FALSE, error);
}

gboolean
axis_music_fix_go_on_confirm(
	AxisMusic    *self,
	gint64        run,
	const gchar  *digest,
	const gchar  *by,
	GError      **error
){
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && by != NULL && by[0] != '\0', FALSE);

	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && go_on_confirm_on(self, conn, run, digest, by, error) &&
		axis_music_fix_point(self, "go-on", error) && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}
