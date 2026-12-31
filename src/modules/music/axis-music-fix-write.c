/*
 * axis-music-fix-write.c - Fix tags: the write of one song's file, what a
 * crash left of it, and its original put back
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 6, task 8.7; design.md section 13, Each file.)
 * This is the one place where Axis changes a file that a person had in the
 * library, and nothing calls it but a run that a person confirmed
 * (axis-music-fix-tags-run.c).
 *
 * The song's file is never written into.  A new file is made beside it, under
 * a temporary name (T), proven, and given the original's owner, mode and
 * attributes; the original gets a second name in the recycle folder (R); then
 * the new file and the original exchange the names T and the song's own (S) in
 * one act of the kernel.  A lease on each of the two files tells whether a
 * program opened one of them to write meanwhile.  In the words below O is the
 * original (its inode is the plan's) and W the new file (temp_inode).
 *
 * Each act is recorded in music_tag_file, before it or after it, so that a run
 * that finds a write cut short decides by what the three names hold and never
 * by where the record says it was: axis_music_fix_song_recover() has the crash
 * tables of the design, cell by cell.  The one word of the record that decides
 * is the direction, "back".
 *
 * What holds in every line of this file:
 *  - a name of O is removed only just after another name of O was seen;
 *  - a name of W is removed only when W never had the song's name, or while a
 *    lease on it is held and its bytes are those that Axis wrote;
 *  - a lease that was found broken is not taken again for the same write.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "modules/music/axis-music-fix-write.h"

#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <string.h>
#include <sys/xattr.h>
#include <unistd.h>

#include "compat/axis-compat-notify.h"
#include "compat/axis-compat-path.h"
#include "db/axis-db-error.h"
#include "library/axis-library.h"
#include "library/axis-library-name.h"
#include "probe/axis-probe.h"
#include "storage/axis-storage-error.h"
#include "storage/axis-volume-lease.h"
#include "storage/axis-volume-write.h"

/* The most of a file's own attributes that a new file is given. */
#define ATTRIBUTES_MAX       64
#define ATTRIBUTES_BYTES_MAX (64 * 1024)
#define ACCESS_LIST          "system.posix_acl_access"
#define SELINUX              "security.selinux"

/* One piece of a file that is read whole. */
#define PIECE (1024 * 1024)

/* How many acts of the crash tables one file can need. */
#define RECOVER_ACTS 16

static const gchar *const step_names[AXIS_MUSIC_FIX_N_STEPS] = { NULL, "writing", "written", "ready", "linking", "linked",
	"exchanging", "exchanged", "placed", "done", "settling", "settled", "undoing", "undone", "given_up", "stuck" };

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

static gint64
ns_of(struct timespec t)
{
	return (gint64)t.tv_sec * G_GINT64_CONSTANT(1000000000) + t.tv_nsec;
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

gboolean
axis_music_fix_point(
	AxisMusic    *self,
	const gchar  *point,
	GError      **error
){
	const AxisMusicFixHooks *hooks = self->fix_hooks;

	if (hooks == NULL || hooks->point == NULL || hooks->point(hooks->read_data, point))
		return TRUE;
	g_set_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED, "A test ends Axis at \"%s\".", point);
	return FALSE;
}

gchar *
axis_music_fix_boot(AxisMusic *self)
{
	g_autofree gchar *text = NULL;

	if (self->fix_hooks != NULL && self->fix_hooks->boot != NULL)
		return g_strdup(self->fix_hooks->boot);
	/* (Not known: every act is then taken for one of another boot than any
	 * later, so that files are read rather than believed.) */
	if (!g_file_get_contents("/proc/sys/kernel/random/boot_id", &text, NULL, NULL) || g_strstrip(text)[0] == '\0')
		return g_uuid_string_random();
	return g_steal_pointer(&text);
}

void
axis_music_fix_song_free(AxisMusicFixSong *s)
{
	if (s == NULL)
		return;
	axis_volume_lease_close(s->old_fd);
	axis_volume_lease_close(s->new_fd);
	if (s->dir >= 0)
		close(s->dir);
	g_free(s->root_path);
	g_free(s->rel_path);
	g_free(s->region_sum);
	axis_music_tag_fields_clear(&s->fields);
	if (s->old != NULL)
		g_ptr_array_unref(s->old->items);
	g_free(s->old);
	g_free(s->audio_sum);
	g_free(s->track_by);
	g_free(s->step_boot);
	g_free(s->proof_boot);
	g_free(s->temp_name);
	g_free(s->source_sum);
	g_free(s->written_sum);
	g_free(s->recycle_path);
	g_free(s->outcome);
	g_free(s->said);
	g_free(s->folder);
	g_free(s->name);
	g_strfreev(s->parts);
	g_strfreev(s->temp_parts);
	g_strfreev(s->where);
	g_free(s);
}

/* Both leases given back: the original's first, so that a program that waits
 * for the song goes on. */
static void
close_files(AxisMusicFixSong *s)
{
	axis_volume_lease_close(s->old_fd);
	s->old_fd = -1;
	axis_volume_lease_close(s->new_fd);
	s->new_fd = -1;
}

/* ── The writer of an album ─────────────────────────────────────── */

gboolean
axis_music_fix_writer_open(
	AxisMusicFixWriter  *w,
	const gchar        **busy,
	gchar              **said,
	GError             **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *volume = int_text(w->volume);
	const gchar *params[1] = { volume };

	*busy = NULL;
	*said = NULL;
	w->conn = axis_db_pool_acquire(w->self->pool, error);
	if (w->conn == NULL || !axis_music_moving_try(w->conn, w->album, &w->claimed, error))
		return FALSE;
	if (!w->claimed) {
		*busy = "moving";
		*said = g_strdup("Another action works on its files.");
		return TRUE;
	}
	if (!axis_db_conn_exec(w->conn, "SELECT pg_try_advisory_lock_shared(" AXIS_LIBRARY_VOLUME_LOCK_KEY ")", 1, params, &row,
	        error))
		return FALSE;
	(void)axis_db_result_get_boolean(row, 0, 0, &w->locked);
	if (!w->locked) {
		*busy = "scan";
		*said = g_strdup("A scan of its disk is running.");
		return TRUE;
	}
	axis_db_conn_note_session_lock(w->conn);
	w->guard = axis_volume_guard_acquire(w->self->storage, w->volume, AXIS_VOLUME_INTENT_WRITE, &local);
	if (w->guard == NULL) {
		*busy = "disk";
		*said = g_strdup(local->message);
	}
	return TRUE;
}

void
axis_music_fix_writer_close(AxisMusicFixWriter *w)
{
	g_clear_pointer(&w->guard, axis_volume_guard_release);
	if (w->conn == NULL)
		return;
	if (w->locked) {
		g_autofree gchar *volume = int_text(w->volume);
		const gchar *params[1] = { volume };

		(void)axis_db_conn_unlock(w->conn, "SELECT pg_advisory_unlock_shared(" AXIS_LIBRARY_VOLUME_LOCK_KEY ")", 1, params,
			NULL);
	}
	if (w->claimed)
		axis_music_moving_leave(w->conn, w->album);
	w->locked = w->claimed = FALSE;
	axis_db_pool_release(w->self->pool, w->conn);
	w->conn = NULL;
}

/* ── The rows ───────────────────────────────────────────────────── */

/* The song's folder and name from its two paths, as conversions split them. */
static gboolean
split(AxisMusicFixSong *s)
{
	g_autoptr(GString) bytes = NULL;
	g_autofree gchar *whole = NULL;
	g_autofree gchar *temp = NULL;
	gchar *slash;

	if (s->root_path == NULL || s->rel_path == NULL || !axis_library_name_decode(s->rel_path, &bytes) ||
	    bytes->len == 0 || memchr(bytes->str, '\0', bytes->len) != NULL)
		return FALSE;
	whole = s->root_path[0] != '\0' ? g_strconcat(s->root_path, "/", bytes->str, NULL) : g_strdup(bytes->str);
	s->parts = g_strsplit(whole, "/", -1);
	slash = strrchr(whole, '/');
	s->name = g_strdup(slash != NULL ? slash + 1 : whole);
	s->folder = slash != NULL ? g_strndup(whole, (gsize)(slash - whole)) : g_strdup("");
	s->where = s->folder[0] != '\0' ? g_strsplit(s->folder, "/", -1) : g_new0(gchar *, 1);
	temp = s->folder[0] != '\0' ? g_strconcat(s->folder, "/", s->temp_name, NULL) : g_strdup(s->temp_name);
	s->temp_parts = g_strsplit(temp, "/", -1);
	return s->name[0] != '\0';
}

/* The old values that a run writes into the song, of the fields @names: those of
 * the plan, byte for byte. */
static gboolean
load_old(
	AxisMusicFixWriter  *w,
	AxisMusicFixSong    *s,
	const gchar         *names,
	GError             **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = int_text(s->id);
	const gchar *params[1] = { id };
	guint i;

	/* (The version is that of the run's file, which an old frame is of; in a
	 * file that has had none, nothing goes back but what is in it now.) */
	if (!axis_db_conn_exec(w->conn, "SELECT c.field, c.key, encode(c.after_bytes, 'hex'), CASE coalesce(nullif(o.id3_version,"
	        " 'none'), nullif(f.id3_version, 'none')) WHEN '2.4' THEN 4 WHEN '2.3' THEN 3 ELSE 0 END FROM music_tag_file f"
	        " JOIN music_tag_album a ON a.id = f.tag_album_id LEFT JOIN music_tag_file o ON o.tag_album_id = a.undoes"
	        " AND o.music_file_id = f.music_file_id LEFT JOIN music_tag_change c ON c.tag_file_id = f.id AND c.after_bytes IS NOT"
	        " NULL WHERE f.id = $1::bigint ORDER BY c.id", 1, params, &rows, error))
		return FALSE;
	s->old = g_new0(AxisMusicTagOld, 1);
	s->old->fields = axis_music_fix_field_bits(names);
	s->old->items = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_tag_old_item_free);
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisMusicTagOldItem *item;

		s->old->version = (guint)row_int(rows, i, 3);
		if ((axis_music_fix_field_bits(axis_db_result_get_text(rows, i, 0)) & s->old->fields) == 0)
			continue;
		item = g_new0(AxisMusicTagOldItem, 1);
		item->key = g_strdup(axis_db_result_get_text(rows, i, 1));
		item->bytes = axis_music_fix_bytes_of(axis_db_result_get_text(rows, i, 2));
		g_ptr_array_add(s->old->items, item);
	}
	return TRUE;
}

GPtrArray *
axis_music_fix_songs_load(
	AxisMusicFixWriter *w,
	gint64              tag_album,
	gboolean            now,
	GError            **error
){
	g_autoptr(GPtrArray) songs = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_fix_song_free);
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = int_text(tag_album);
	g_autofree gchar *groups = axis_music_fix_group_array(w->groups);
	const gchar *params[3] = { id, groups, now ? "true" : "false" };
	guint32 unticked = 0;
	guint i;

	for (i = 0; i < AXIS_MUSIC_FIX_N_GROUPS; i++) {
		if ((w->groups & (1u << i)) == 0)
			unticked |= axis_music_fix_group_fields((AxisMusicFixGroup)i);
	}
	if (!axis_db_conn_exec(w->conn, "SELECT f.id, f.music_file_id, f.library_file_id, r.id, r.rel_path, p.rel_path,"
	        " f.verdict = 'changes' AND EXISTS (SELECT 1 FROM music_tag_change c WHERE c.tag_file_id = f.id"
	        "  AND c.action IN ('added', 'changed', 'style', 'removed') AND c.field_group = ANY ($2::text[])),"
	        " (SELECT string_agg(DISTINCT c.field, ',') FROM music_tag_change c WHERE c.tag_file_id = f.id"
	        "  AND c.action IN ('added', 'changed', 'style', 'removed') AND c.field_group = ANY ($2::text[])),"
	        " f.inode, f.size, f.mode, f.uid, f.gid, f.region_sum, f.audio, f.fields::text, array_to_string(f.kept, ','),"
	        " f.track_by, f.step, f.direction, f.step_boot, f.proof_boot, f.temp_name, f.temp_inode, f.source_sum,"
	        " f.source_size, f.source_mtime_ns, f.source_ctime_ns, f.linked_ctime_ns, f.swapped_ctime_ns,"
	        " f.settled_ctime_ns, f.written_sum, f.written_size, f.written_mtime_ns, f.ready_ctime_ns, f.placed_ctime_ns,"
	        " f.recycle_id, f.recycle_path, f.recorded, f.outcome, f.said, l.inode, (SELECT (a.undoes IS NOT NULL)::integer FROM music_tag_album a"
	        "  WHERE a.id = f.tag_album_id) FROM music_tag_file f"
	        " LEFT JOIN library_file l ON l.id = f.library_file_id CROSS JOIN LATERAL (SELECT CASE WHEN $3::boolean THEN"
	        " coalesce(l.rel_path, f.rel_path) ELSE f.rel_path END AS rel_path, CASE WHEN $3::boolean THEN"
	        " coalesce(l.root_id, f.root_id) ELSE f.root_id END AS root_id) p"
	        " LEFT JOIN library_root r ON r.id = p.root_id WHERE f.tag_album_id = $1::bigint AND f.verdict <> 'left'"
	        " ORDER BY f.rel_path, f.id", 3, params, &rows, error))
		return NULL;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisMusicFixSong *s = g_new0(AxisMusicFixSong, 1);
		const gchar *step;
		guint k;

		s->dir = s->old_fd = s->new_fd = -1;
		g_ptr_array_add(songs, s);
		s->id = row_int(rows, i, 0);
		s->song = row_int(rows, i, 1);
		s->library_file = row_int(rows, i, 2);
		s->root = row_int(rows, i, 3);
		s->root_path = g_strdup(axis_db_result_get_text(rows, i, 4));
		s->rel_path = g_strdup(axis_db_result_get_text(rows, i, 5));
		s->wanted = row_bool(rows, i, 6);
		s->track_writes = (axis_music_fix_field_bits(axis_db_result_get_text(rows, i, 7)) &
			axis_music_fix_track_facts()) != 0;
		s->inode = (guint64)row_int(rows, i, 8);
		s->size = row_int(rows, i, 9);
		s->mode = (guint)row_int(rows, i, 10);
		s->uid = (guint)row_int(rows, i, 11);
		s->gid = (guint)row_int(rows, i, 12);
		s->region_sum = g_strdup(axis_db_result_get_text(rows, i, 13));
		s->kind = g_strcmp0(axis_db_result_get_text(rows, i, 14), "flac") == 0 ? AXIS_MUSIC_TAG_FLAC : AXIS_MUSIC_TAG_MP3;
		/* Written from what the comparison stored, never asked for anew, and
		 * never the fields alone: what was kept of the file is kept, and so
		 * is each group that was not ticked. */
		s->fields_ok = axis_music_fix_fields_from_json(axis_db_result_get_text(rows, i, 15), &s->fields);
		s->keep = axis_music_fix_field_bits(axis_db_result_get_text(rows, i, 16)) | unticked;
		s->track_by = g_strdup(axis_db_result_get_text(rows, i, 17));
		step = axis_db_result_get_text(rows, i, 18);
		for (k = 1; step != NULL && k < AXIS_MUSIC_FIX_N_STEPS; k++) {
			if (strcmp(step, step_names[k]) == 0)
				s->step = (AxisMusicFixStep)k;
		}
		s->back = g_strcmp0(axis_db_result_get_text(rows, i, 19), "back") == 0;
		s->step_boot = g_strdup(axis_db_result_get_text(rows, i, 20));
		s->proof_boot = g_strdup(axis_db_result_get_text(rows, i, 21));
		s->temp_name = axis_db_result_get_text(rows, i, 22) != NULL ? g_strdup(axis_db_result_get_text(rows, i, 22)) :
			g_strdup_printf(".axis-partial-%" G_GINT64_FORMAT, AXIS_MUSIC_FIX_TEMP_BASE + s->id);
		s->temp_inode = (guint64)row_int(rows, i, 23);
		s->source_sum = g_strdup(axis_db_result_get_text(rows, i, 24));
		s->source_size = row_int(rows, i, 25);
		s->source_mtime = row_int(rows, i, 26);
		s->source_ctime = row_int(rows, i, 27);
		s->linked_ctime = row_int(rows, i, 28);
		s->swapped_ctime = row_int(rows, i, 29);
		s->settled_ctime = row_int(rows, i, 30);
		s->written_sum = g_strdup(axis_db_result_get_text(rows, i, 31));
		s->written_size = row_int(rows, i, 32);
		s->written_mtime = row_int(rows, i, 33);
		s->ready_ctime = row_int(rows, i, 34);
		s->placed_ctime = row_int(rows, i, 35);
		s->recycle_id = row_int(rows, i, 36);
		s->recycle_path = g_strdup(axis_db_result_get_text(rows, i, 37));
		s->recorded = row_bool(rows, i, 38);
		s->outcome = g_strdup(axis_db_result_get_text(rows, i, 39));
		s->said = g_strdup(axis_db_result_get_text(rows, i, 40));
		s->indexed = (guint64)row_int(rows, i, 41);
		if (row_int(rows, i, 42) != 0) {
			/* (The song's own old values: nothing of its track is written.) */
			s->track_writes = FALSE;
			if (!load_old(w, s, axis_db_result_get_text(rows, i, 7), error))
				return NULL;
		}
		if (!split(s) && !(w->placeless && s->root_path == NULL)) {
			g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED, "A song's path cannot be read.");
			return NULL;
		}
	}
	return g_steal_pointer(&songs);
}

/* Whether the last act on the song's files, and the last whole read of them,
 * were before the system last started: a disk may then have lost what it said
 * that it had. */
static gboolean
rebooted(
	const AxisMusicFixWriter *w,
	const AxisMusicFixSong   *s
){
	return g_strcmp0(s->step_boot, w->boot) != 0 && g_strcmp0(s->proof_boot, w->boot) != 0;
}

/* The song's record as it is now, with @step as its last act. */
static gboolean
record(
	AxisMusicFixWriter *w,
	AxisDbConn         *conn,
	AxisMusicFixSong   *s,
	AxisMusicFixStep    step,
	GError            **error
){
	g_autoptr(GPtrArray) own = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(AxisDbResult) row = NULL;
	const gchar *params[27];
	guint n = 0;

#define NUMBER(value) (g_ptr_array_add(own, int_text((gint64)(value))), (const gchar *)g_ptr_array_index(own, own->len - 1))
#define OR_NULL(value) ((value) != 0 ? NUMBER(value) : NULL)
	s->step = step;
	/* The boot of the last act stays what it was as long as the files were not
	 * read whole since the system started: a record that a recovery makes on
	 * its way must not hide that a disk may have lost what it was given. */
	if (s->step_boot == NULL || !rebooted(w, s))
		set_text(&s->step_boot, w->boot);
	params[n++] = NUMBER(s->id);
	params[n++] = step_names[step];
	params[n++] = step == AXIS_MUSIC_FIX_STEP_NONE ? NULL : s->back ? "back" : "forward";
	params[n++] = step == AXIS_MUSIC_FIX_STEP_NONE ? NULL : s->step_boot;
	params[n++] = s->proof_boot;
	params[n++] = s->temp_name;
	params[n++] = OR_NULL(s->temp_inode);
	params[n++] = s->source_sum;
	params[n++] = s->source_sum != NULL ? NUMBER(s->source_size) : NULL;
	params[n++] = OR_NULL(s->source_mtime);
	params[n++] = OR_NULL(s->source_ctime);
	params[n++] = OR_NULL(s->linked_ctime);
	params[n++] = OR_NULL(s->swapped_ctime);
	params[n++] = OR_NULL(s->settled_ctime);
	params[n++] = s->written_sum;
	params[n++] = s->written_sum != NULL ? NUMBER(s->written_size) : NULL;
	params[n++] = OR_NULL(s->written_mtime);
	params[n++] = OR_NULL(s->ready_ctime);
	params[n++] = OR_NULL(s->placed_ctime);
	params[n++] = OR_NULL(s->recycle_id);
	params[n++] = s->recycle_path;
	params[n++] = s->recorded ? "true" : "false";
	params[n++] = s->outcome;
	params[n++] = s->said;
	params[n++] = s->audio_sum;
#undef OR_NULL
#undef NUMBER
	if (!axis_db_conn_exec(conn, "UPDATE music_tag_file SET step = $2, direction = $3, step_boot = $4, proof_boot = $5,"
	        " temp_name = $6, temp_inode = $7::bigint, source_sum = $8, source_size = $9::bigint,"
	        " source_mtime_ns = $10::bigint, source_ctime_ns = $11::bigint, linked_ctime_ns = $12::bigint,"
	        " swapped_ctime_ns = $13::bigint, settled_ctime_ns = $14::bigint, written_sum = $15,"
	        " written_size = $16::bigint, written_mtime_ns = $17::bigint, ready_ctime_ns = $18::bigint,"
	        " placed_ctime_ns = $19::bigint, recycle_id = $20::bigint, recycle_path = $21, recorded = $22::boolean,"
	        " outcome = $23, said = left($24, 2000), audio_sum = coalesce($25, audio_sum) WHERE id = $1::bigint RETURNING id", n,
	        params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 1)
		return TRUE;
	g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED, "The record of a song's write is gone.");
	return FALSE;
}

/* Why, by its code, and in words with the song's name. */
static void
say(
	AxisMusicFixSong *s,
	const gchar      *code,
	const gchar      *more
){
	g_autofree gchar *name = axis_library_name_display(s->rel_path);
	const gchar *base = name != NULL && strrchr(name, '/') != NULL ? strrchr(name, '/') + 1 : name;
	const gchar *words = axis_music_fix_file_reason_words(code);

	set_text(&s->outcome, code);
	g_free(s->said);
	s->said = g_strdup_printf("%s: %s%s%s.", base != NULL ? base : "A song", words != NULL ? words : code,
		more != NULL ? ". " : "", more != NULL ? more : "");
	if (g_str_has_suffix(s->said, ".."))
		s->said[strlen(s->said) - 1] = '\0';
}

/* The song's write is over with its original, or a file of another's, under
 * its name. */
static AxisMusicFixEnd
given_up(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	GError            **error
){
	close_files(s);
	return record(w, w->conn, s, AXIS_MUSIC_FIX_STEP_GIVEN_UP, error) ? AXIS_MUSIC_FIX_END_GIVEN_UP :
		AXIS_MUSIC_FIX_END_FAILED;
}

/* A place on the disk as a person sees it. */
static gchar *
shown_path(
	const gchar *folder,
	const gchar *name
){
	g_autoptr(GString) stored = g_string_new(NULL);

	axis_library_name_encode(stored, folder, strlen(folder));
	if (stored->len > 0)
		g_string_append_c(stored, '/');
	axis_library_name_encode(stored, name, strlen(name));
	return axis_library_name_display(stored->str);
}

/* The names are not what an act of Axis's left, or what they hold must not be
 * decided by a program: nothing more is done to them. */
static AxisMusicFixEnd
stuck(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	const gchar        *code,
	GError            **error
){
	g_autofree gchar *path = shown_path(s->folder, s->name);
	g_autofree gchar *temp = shown_path(s->folder, s->temp_name);
	g_autofree gchar *recycled = s->recycle_path != NULL ? axis_library_name_display(s->recycle_path) : NULL;
	g_autofree gchar *more = g_strdup_printf("Look at %s and at %s%s%s, which Axis left as they are", path, temp,
		recycled != NULL ? ", and at " : "", recycled != NULL ? recycled : "");

	close_files(s);
	say(s, code, more);
	g_warning("music: Fix tags left a song's files as they are (%s): %s", code, s->said);
	return record(w, w->conn, s, AXIS_MUSIC_FIX_STEP_STUCK, error) ? AXIS_MUSIC_FIX_END_STUCK :
		AXIS_MUSIC_FIX_END_FAILED;
}

/* An act that the disk refused: the names are taken up from where they are. */
static AxisMusicFixEnd
disk_failed(
	AxisMusicFixSong *s,
	const gchar      *code,
	const GError     *why
){
	close_files(s);
	say(s, code, why != NULL ? why->message : NULL);
	g_message("music: Fix tags stopped at a disk: %s", s->said);
	return AXIS_MUSIC_FIX_END_DISK;
}

static AxisMusicFixEnd
wait_for(
	AxisMusicFixSong *s,
	const gchar      *code
){
	close_files(s);
	say(s, code, NULL);
	return AXIS_MUSIC_FIX_END_WAIT;
}

/* ── The names ──────────────────────────────────────────────────── */

typedef enum
{
	NOTHING = 0,
	ORIGINAL,
	WRITTEN,
	OTHER
} Holds;

typedef struct
{
	Holds       song;
	Holds       temp;
	Holds       recycled;	/* NOTHING too for a file that is neither */
	struct stat song_st;
	struct stat temp_st;
	struct stat recycled_st;
} Names;

/* W had the song's name, or may have: the exchange was recorded as begun. */
static gboolean
had_name(const AxisMusicFixSong *s)
{
	return s->step >= AXIS_MUSIC_FIX_STEP_EXCHANGING && s->step != AXIS_MUSIC_FIX_STEP_GIVEN_UP;
}

static gboolean
look_error(
	GError      **error,
	gint          err,
	const gchar  *what
){
	g_set_error(error, G_IO_ERROR, g_io_error_from_errno(err), "%s cannot be looked at (%s)", what, g_strerror(err));
	return FALSE;
}

static gboolean
look(
	const AxisMusicFixSong  *s,
	gint                     dir,
	const gchar             *name,
	Holds                   *holds,
	struct stat             *st,
	GError                 **error
){
	*holds = NOTHING;
	memset(st, 0, sizeof(*st));
	if (fstatat(dir, name, st, AT_SYMLINK_NOFOLLOW) != 0)
		return errno == ENOENT ? TRUE : look_error(error, errno, "One of the song's names");
	*holds = !S_ISREG(st->st_mode) ? OTHER : (guint64)st->st_ino == s->inode ? ORIGINAL :
		s->temp_inode != 0 && (guint64)st->st_ino == s->temp_inode ? WRITTEN : OTHER;
	return TRUE;
}

/* The song's folder. */
static gboolean
open_folder(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	GError            **error
){
	if (s->dir < 0)
		s->dir = axis_volume_guard_open_dir(w->guard, s->folder, error);
	return s->dir >= 0;
}

/* The folder of the song's original in the recycle folder: that of its recorded
 * path, since a rename moves the song and not its original; else the song's
 * own. */
static gchar *
recycle_folder(const AxisMusicFixSong *s)
{
	g_autoptr(GString) bytes = NULL;
	const gchar *slash = NULL;

	if (s->recycle_path != NULL && axis_library_name_decode(s->recycle_path, &bytes) &&
	    memchr(bytes->str, '\0', bytes->len) == NULL)
		slash = strrchr(bytes->str, '/');
	if (slash != NULL)
		return g_strndup(bytes->str, (gsize)(slash - bytes->str));
	return s->folder[0] != '\0' ? g_strconcat(AXIS_VOLUME_RECYCLE_DIR "/", s->folder, NULL) :
		g_strdup(AXIS_VOLUME_RECYCLE_DIR);
}

/* The same folder, open; -1 without an error when it is not there. */
static gint
open_recycle(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	GError            **error
){
	g_autofree gchar *path = recycle_folder(s);
	g_autoptr(GError) local = NULL;
	const gint dir = axis_volume_guard_open_dir(w->guard, path, &local);

	if (dir < 0 && !g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND))
		g_propagate_error(error, g_steal_pointer(&local));
	return dir;
}

/* The stored form of @name's place in that folder. */
static gchar *
recycle_stored(
	const AxisMusicFixSong *s,
	const gchar            *name
){
	g_autofree gchar *folder = recycle_folder(s);
	GString *out = g_string_new(NULL);

	axis_library_name_encode(out, folder, strlen(folder));
	g_string_append_c(out, '/');
	axis_library_name_encode(out, name, strlen(name));
	return g_string_free(out, FALSE);
}

static gchar **
recycle_parts(const AxisMusicFixSong *s)
{
	g_autoptr(GString) bytes = NULL;

	if (s->recycle_path == NULL || !axis_library_name_decode(s->recycle_path, &bytes) ||
	    memchr(bytes->str, '\0', bytes->len) != NULL || strchr(bytes->str, '/') == NULL)
		return NULL;
	return g_strsplit(bytes->str, "/", -1);
}

/* The last part of the song's recycle path. */
static gchar *
recycle_name(const AxisMusicFixSong *s)
{
	g_auto(GStrv) parts = recycle_parts(s);

	return parts != NULL ? g_strdup(parts[g_strv_length(parts) - 1]) : NULL;
}

/* The original has the name @name in the recycle folder, and its row says so.
 * (It has no end of its period: Fix tags holds it.) */
static gboolean
note_recycled(
	AxisMusicFixWriter *w,
	AxisDbConn         *conn,
	AxisMusicFixSong   *s,
	const gchar        *name,
	GError            **error
){
	g_autofree gchar *path = recycle_stored(s, name);
	g_autofree gchar *id = int_text(s->recycle_id);
	const gchar *params[2] = { id, path };

	(void)w;
	set_text(&s->recycle_path, path);
	return axis_db_conn_exec(conn, "UPDATE import_recycle SET state = 'kept', recycle_path = $2, remove_after = NULL,"
		" retired_at = now(), note = 'The original of a song whose tags Axis wrote.' WHERE id = $1::bigint", 2, params,
		NULL, error);
}

/* The row that says that the original gets a name in the recycle folder: made
 * before the name is. */
static gboolean
recycle_row(
	AxisMusicFixWriter *w,
	AxisDbConn         *conn,
	AxisMusicFixSong   *s,
	GError            **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(GString) path = g_string_new(NULL);
	g_autofree gchar *volume = int_text(w->volume);
	g_autofree gchar *ino = int_text((gint64)s->inode);
	g_autofree gchar *size = int_text(s->size);
	g_autofree gchar *album = int_text(w->album);
	const gchar *params[5] = { volume, NULL, ino, size, album };

	axis_library_name_encode(path, s->folder, strlen(s->folder));
	if (path->len > 0)
		g_string_append_c(path, '/');
	axis_library_name_encode(path, s->name, strlen(s->name));
	params[1] = path->str;
	if (!axis_db_conn_exec(conn, "INSERT INTO import_recycle (volume_id, original_path, inode, size, how, owner_module,"
	        " owner_id, owner_items, note) VALUES ($1::bigint, $2, $3::bigint, $4::bigint, 'linked', '"
	        AXIS_MUSIC_MODULE_ID "', $5::bigint, '{}', 'The original of a song whose tags Axis writes.') RETURNING id", 5,
	        params, &row, error))
		return FALSE;
	s->recycle_id = row_int(row, 0, 0);
	return TRUE;
}

/* The original has no name in the recycle folder any more. */
static gboolean
recycle_gone(
	AxisDbConn        *conn,
	AxisMusicFixSong  *s,
	const gchar       *state,
	GError           **error
){
	g_autofree gchar *id = int_text(s->recycle_id);
	const gchar *params[2] = { id, state };

	if (s->recycle_id == 0)
		return TRUE;
	return axis_db_conn_exec(conn, "UPDATE import_recycle SET state = $2, removed_at = CASE WHEN $2 <> 'restored' THEN"
		" now() END, restored_at = CASE WHEN $2 = 'restored' THEN now() END, remove_after = NULL WHERE id = $1::bigint",
		2, params, NULL, error);
}

/* Whether the place @path of the recycle folder is another row's than this
 * song's: its file is then not Axis's to act on here. */
static gboolean
recycle_owned(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	const gchar        *path,
	gboolean           *owned,
	GError            **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *volume = int_text(w->volume);
	g_autofree gchar *id = int_text(s->recycle_id);
	const gchar *params[3] = { volume, path, id };

	if (!axis_db_conn_exec(w->conn, "SELECT 1 FROM import_recycle WHERE volume_id = $1::bigint AND recycle_path = $2"
	        " AND id <> $3::bigint AND state IN ('moving', 'kept', 'restoring') LIMIT 1", 3, params, &rows, error))
		return FALSE;
	*owned = axis_db_result_get_n_rows(rows) > 0;
	return TRUE;
}

/* What the song's place in the recycle folder holds.  A name that was made and
 * not recorded is found by the original's inode, among the names that the
 * volume layer gives, and recorded.  *@database: the error is the
 * database's. */
static gboolean
look_recycled(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	Names              *names,
	gboolean           *database,
	GError            **error
){
	g_autoptr(GError) local = NULL;
	g_autofree gchar *known = recycle_name(s);
	gboolean ok = TRUE;
	gint dir;
	guint n;

	names->recycled = NOTHING;
	if (s->recycle_id == 0 && s->recycle_path == NULL)
		return TRUE;
	dir = open_recycle(w, s, &local);
	if (dir < 0) {
		if (local == NULL)
			return TRUE;
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	if (known != NULL) {
		ok = look(s, dir, known, &names->recycled, &names->recycled_st, error);
		if (names->recycled == OTHER)
			names->recycled = NOTHING;
	}
	for (n = 0; ok && names->recycled == NOTHING && n < AXIS_VOLUME_RECYCLE_TRIES; n++) {
		g_autofree gchar *name = axis_volume_write_recycle_candidate(s->name, n);
		g_autofree gchar *path = recycle_stored(s, name);
		Holds holds = NOTHING;
		gboolean owned = FALSE;

		ok = look(s, dir, name, &holds, &names->recycled_st, error);
		if (!ok || holds != ORIGINAL)
			continue;
		ok = recycle_owned(w, s, path, &owned, error) && (owned || note_recycled(w, w->conn, s, name, error));
		*database = !ok;
		if (ok && !owned) {
			names->recycled = ORIGINAL;
			ok = record(w, w->conn, s, s->step, error);
			*database = !ok;
		}
	}
	close(dir);
	return ok;
}

static gboolean
look_names(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	Names              *names,
	gboolean           *database,
	GError            **error
){
	memset(names, 0, sizeof(*names));
	*database = FALSE;
	if (!open_folder(w, s, error) || !look(s, s->dir, s->name, &names->song, &names->song_st, error) ||
	    !look(s, s->dir, s->temp_name, &names->temp, &names->temp_st, error) ||
	    !look_recycled(w, s, names, database, error))
		return FALSE;
	/* (An inode's number is given again once its file is gone: before the
	 * exchange, a file with it under the song's name is another's.) */
	if (names->song == WRITTEN && !had_name(s))
		names->song = OTHER;
	return TRUE;
}

/* ── Leases, and files read whole ───────────────────────────────── */

/* The file at @parts by a lease, when it is the file @ino.  *@end: what comes
 * of the song when it is not had. */
static gint
lease(
	AxisMusicFixWriter  *w,
	AxisMusicFixSong    *s,
	gchar              **parts,
	guint64              ino,
	struct stat         *st,
	AxisMusicFixEnd     *end
){
	g_autoptr(GError) local = NULL;
	AxisVolumeLeaseRefusal refusal = AXIS_VOLUME_LEASE_OK;
	gint fd = -1;

	if (w->self->fix_hooks != NULL && w->self->fix_hooks->no_lease)
		refusal = AXIS_VOLUME_LEASE_NOT_SUPPORTED;
	else
		fd = axis_volume_lease_open(w->guard, (const gchar *const *)parts, st, &refusal, &local);
	if (fd >= 0 && (guint64)st->st_ino == ino)
		return fd;
	axis_volume_lease_close(fd);
	if (fd >= 0 || refusal == AXIS_VOLUME_LEASE_BUSY || refusal == AXIS_VOLUME_LEASE_NOT_OWNER ||
	    refusal == AXIS_VOLUME_LEASE_NOT_SUPPORTED || g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND))
		*end = wait_for(s, refusal == AXIS_VOLUME_LEASE_BUSY ? "kept_open" : fd >= 0 || refusal == AXIS_VOLUME_LEASE_OK ?
			"changing" : "no_lease");
	else
		*end = disk_failed(s, "disk_error", local);
	return -1;
}

/* What a file must still be at a look: its size, its times and its names.  An
 * open that empties it does not break the lease and shows in the change time. */
typedef AxisMusicFixSeen Seen;

static gboolean
unchanged(
	gint         fd,
	const Seen  *seen
){
	struct stat st;

	return axis_volume_lease_held(fd) && fstat(fd, &st) == 0 && (gint64)st.st_size == seen->size &&
		ns_of(st.st_mtim) == seen->mtime && ns_of(st.st_ctim) == seen->ctime && st.st_nlink == seen->names;
}

typedef enum
{
	PROOF_SAME,
	PROOF_DIFFERS,
	PROOF_UNREADABLE,
	PROOF_BROKEN	/* the lease: a program is about to write into it, or did meanwhile */
} Proof;

/* Reads the whole file and compares its SHA-256 with @sum, with a look at its
 * lease between two pieces, and at the file too at the end: an open that
 * empties it does not break the lease.  @seen (nullable) is what it was: a
 * later look asks unchanged() of it. */
static Proof
prove(
	AxisMusicFixWriter *w,
	gint                fd,
	gint64              size,
	const gchar        *sum,
	const gchar        *which,
	Seen               *seen
){
	const AxisMusicFixHooks *hooks = w->self->fix_hooks;
	g_autoptr(GChecksum) checksum = g_checksum_new(G_CHECKSUM_SHA256);
	g_autofree guint8 *piece = g_malloc(PIECE);
	struct stat st;
	Seen was;
	gint64 at = 0;

	if (hooks != NULL && hooks->unreadable != NULL && hooks->unreadable(hooks->read_data, which) != 0)
		return PROOF_UNREADABLE;
	if (fstat(fd, &st) != 0)
		return PROOF_UNREADABLE;
	was.size = (gint64)st.st_size;
	was.mtime = ns_of(st.st_mtim);
	was.ctime = ns_of(st.st_ctim);
	was.names = st.st_nlink;
	if (seen != NULL)
		*seen = was;
	if (sum == NULL || (gint64)st.st_size != size)
		return axis_volume_lease_held(fd) ? PROOF_DIFFERS : PROOF_BROKEN;
	while (at < size) {
		const gssize n = pread(fd, piece, PIECE, (off_t)at);

		if (n < 0 && errno == EINTR)
			continue;
		if (!axis_volume_lease_held(fd))
			return PROOF_BROKEN;
		if (n <= 0)
			return PROOF_UNREADABLE;
		g_checksum_update(checksum, piece, n);
		at += n;
	}
	(void)axis_music_fix_point(w->self, "proved", NULL);
	if (!unchanged(fd, &was))
		return PROOF_BROKEN;
	return strcmp(g_checksum_get_string(checksum), sum) == 0 ? PROOF_SAME : PROOF_DIFFERS;
}

/* What the file is right after an act of Axis's that changed its change time
 * and gave it @names names: noted in @seen.  %FALSE when it is no longer what
 * it was but for that. */
static gboolean
note_after(
	gint      fd,
	Seen     *seen,
	nlink_t   names
){
	struct stat st;

	if (!axis_volume_lease_held(fd) || fstat(fd, &st) != 0 || (gint64)st.st_size != seen->size ||
	    ns_of(st.st_mtim) != seen->mtime || st.st_nlink != names)
		return FALSE;
	seen->ctime = ns_of(st.st_ctim);
	seen->names = names;
	return TRUE;
}

/* ── The new file's attributes ──────────────────────────────────── */

typedef struct
{
	gchar  *name;
	gchar  *value;
	gsize   length;
} Attribute;

static void
attribute_clear(gpointer data)
{
	Attribute *a = data;

	g_free(a->name);
	g_free(a->value);
}

/* The attributes of @fd that a new file must have: those of the namespace
 * user, and its access list.  %FALSE: they cannot be read, or are more than
 * Axis copies. */
static gboolean
attributes_read(
	gint     fd,
	GArray **out
){
	g_autoptr(GArray) all = g_array_new(FALSE, TRUE, sizeof(Attribute));
	g_autofree gchar *names = NULL;
	gsize bytes = 0;
	gssize length;
	const gchar *name;

	g_array_set_clear_func(all, attribute_clear);
	*out = NULL;
	length = flistxattr(fd, NULL, 0);
	if (length < 0 && errno != ENOTSUP)
		return FALSE;
	if (length > 0) {
		names = g_malloc0((gsize)length + 1);
		length = flistxattr(fd, names, (gsize)length);
		if (length < 0)
			return FALSE;
	}
	for (name = names; name != NULL && length > 0 && name < names + length; name += strlen(name) + 1) {
		Attribute a = { NULL, NULL, 0 };
		gssize size;

		if (!g_str_has_prefix(name, "user.") && strcmp(name, ACCESS_LIST) != 0)
			continue;
		size = fgetxattr(fd, name, NULL, 0);
		if (size < 0 || all->len >= ATTRIBUTES_MAX || (bytes += strlen(name) + (gsize)size) > ATTRIBUTES_BYTES_MAX)
			return FALSE;
		a.name = g_strdup(name);
		a.value = g_malloc0((gsize)size + 1);
		a.length = (gsize)size;
		g_array_append_val(all, a);
		if (fgetxattr(fd, name, a.value, (gsize)size) != size)
			return FALSE;
	}
	*out = g_steal_pointer(&all);
	return TRUE;
}

static gboolean
attribute_in(
	GArray          *all,
	const Attribute *a
){
	guint i;

	for (i = 0; i < all->len; i++) {
		const Attribute *b = &g_array_index(all, Attribute, i);

		if (strcmp(a->name, b->name) == 0)
			return a->length == b->length && memcmp(a->value, b->value, a->length) == 0;
	}
	return FALSE;
}

/* The label of SELinux of @fd, or %NULL. */
static gchar *
label_of(gint fd)
{
	gchar value[1024];
	const gssize n = fgetxattr(fd, SELINUX, value, sizeof(value) - 1);

	return n > 0 ? g_strndup(value, (gsize)n) : NULL;
}

/* Gives Axis's file @fd the mode, the attributes, the time (@keep_date) and,
 * last, the owner of the original @from: after a change of owner Axis may
 * change nothing of it any more.  Then all of it is read back. */
static gboolean
attributes_give(
	AxisMusicFixWriter  *w,
	const struct stat   *original,
	gint                 from,
	gint                 fd,
	gboolean            *point,
	GError             **error
){
	g_autoptr(GArray) wanted = NULL;
	g_autoptr(GArray) had = NULL;
	g_autoptr(GArray) now = NULL;
	g_autofree gchar *label = label_of(from);
	g_autofree gchar *new_label = NULL;
	struct stat st;
	guint i;

	*point = TRUE;
	if (!attributes_read(from, &wanted) || !attributes_read(fd, &had) || fstat(fd, &st) != 0)
		return FALSE;
	/* (What its folder gave it by itself and the original does not have.) */
	for (i = 0; i < had->len; i++) {
		const Attribute *a = &g_array_index(had, Attribute, i);

		if (!attribute_in(wanted, a) && fremovexattr(fd, a->name) != 0 && errno != ENODATA)
			return FALSE;
	}
	if (fchmod(fd, original->st_mode & 07777) != 0)
		return FALSE;
	for (i = 0; i < wanted->len; i++) {
		const Attribute *a = &g_array_index(wanted, Attribute, i);

		if (fsetxattr(fd, a->name, a->value, a->length, 0) != 0)
			return FALSE;
	}
	if (w->keep_date) {
		const struct timespec times[2] = { { 0, UTIME_OMIT }, original->st_mtim };

		if (futimens(fd, times) != 0)
			return FALSE;
	}
	if (!axis_music_fix_point(w->self, "attributes", error)) {
		*point = FALSE;
		return FALSE;
	}
	if ((st.st_uid != original->st_uid || st.st_gid != original->st_gid) &&
	    fchown(fd, original->st_uid, original->st_gid) != 0)
		return FALSE;
	if (!axis_music_fix_point(w->self, "owned", error)) {
		*point = FALSE;
		return FALSE;
	}
	if (fstat(fd, &st) != 0 || st.st_uid != original->st_uid || st.st_gid != original->st_gid ||
	    (st.st_mode & 07777) != (original->st_mode & 07777) || !attributes_read(fd, &now) || now->len != wanted->len ||
	    (w->keep_date && ns_of(st.st_mtim) != ns_of(original->st_mtim)))
		return FALSE;
	for (i = 0; i < wanted->len; i++) {
		if (!attribute_in(now, &g_array_index(wanted, Attribute, i)))
			return FALSE;
	}
	new_label = label_of(fd);
	return g_strcmp0(label, new_label) == 0;
}

/* ── The record of a written file ───────────────────────────────── */

/* What goes into the index and the song's row, in one transaction, for the
 * file @st under the song's name: Axis's (@written), or the original again. */
typedef struct
{
	AxisMusicFixWriter *w;
	AxisMusicFixSong   *s;
	gboolean            written;
	struct stat         st;
	const gchar        *sum;	/* nullable: not known */
	AxisMediaInfo      *info;	/* nullable */
	gboolean            gone;	/* Axis's file is not in the recycle folder */
} Record;

static gboolean
index_work(
	AxisDbConn  *conn,
	Record      *r,
	GError     **error
){
	g_autoptr(AxisDbResult) before = NULL;
	g_autoptr(AxisDbResult) updated = NULL;
	g_autofree gchar *file = int_text(r->s->library_file);
	g_autofree gchar *song = int_text(r->s->song);
	g_autofree gchar *row = int_text(r->s->id);
	g_autofree gchar *size = int_text((gint64)r->st.st_size);
	g_autofree gchar *ms = int_text((gint64)r->st.st_mtim.tv_sec);
	g_autofree gchar *mn = int_text((gint64)r->st.st_mtim.tv_nsec);
	g_autofree gchar *cs = int_text((gint64)r->st.st_ctim.tv_sec);
	g_autofree gchar *cn = int_text((gint64)r->st.st_ctim.tv_nsec);
	g_autofree gchar *ino = int_text((gint64)r->st.st_ino);
	g_autofree gchar *o = int_text((gint64)r->s->inode);
	g_autofree gchar *n = int_text((gint64)r->s->temp_inode);
	const gchar *params[10] = { file, size, ms, mn, cs, cn, ino, o, n, r->s->rel_path };
	const gchar *more[4] = { row, song, r->sum, r->s->track_by };

	if (!axis_db_conn_exec(conn, "SELECT id, size, inode, coalesce(mtime_sec, 0), coalesce(mtime_nsec, 0)"
	        " FROM library_file WHERE id = $1::bigint FOR UPDATE", 1, params, &before, error) ||
	    !axis_db_conn_exec(conn, "UPDATE library_file SET size = $2::bigint, mtime_sec = $3::bigint,"
	        " mtime_nsec = $4::integer, ctime_sec = $5::bigint, ctime_nsec = $6::integer, inode = $7::bigint, nlink = 1,"
	        " pinned = false, pinned_links = false, stat_racy = true, changed = true,"
	        " changed_generation = last_seen_generation, content_changed_at = now(), equal_dts = NULL"
	        " WHERE id = $1::bigint AND inode IN ($8::bigint, $9::bigint) AND rel_path = $10 RETURNING id", 10, params,
	        &updated, error))
		return FALSE;
	/* (Recognition locks its folder before the album: this comes before any
	 * lock of the album's row.) */
	if (axis_db_result_get_n_rows(updated) == 1 && r->info != NULL) {
		const AxisMusicDiskFile was = { row_int(before, 0, 0), row_int(before, 0, 1), row_int(before, 0, 2),
			row_int(before, 0, 3), row_int(before, 0, 4) };
		gboolean kept = FALSE;

		if (!axis_music_disk_written(conn, &was, r->info, &kept, error))
			return FALSE;
	} else if (axis_db_result_get_n_rows(updated) != 1) {
		g_message("music: the index row of a song that Axis wrote was not the one expected; the next scan settles it");
	}
	if (r->written)
		return axis_db_conn_exec(conn, "UPDATE music_tag_file t SET was_sha256 = m.sha256, was_tags = m.tags,"
			" was_track_by = m.track_by FROM music_file m WHERE t.id = $1::bigint AND m.id = $2::bigint", 2, more, NULL,
			error) &&
			/* (What the file itself said of its track before Axis wrote its
			 * tags; from now on they say what Axis wrote.) */
			axis_db_conn_exec(conn, "UPDATE music_file SET sha256 = $1, tags = 'axis', track_by = coalesce($2, track_by)"
				" WHERE id = $3::bigint", 3, (const gchar *[]){ r->sum, r->s->track_by, song }, NULL, error) &&
			/* (After an undo by the values that left nothing in the file of what
			 * any run wrote, they say again what they said before the first of the
			 * runs that are undone now: the last row of this
			 * very file that found them not Axis's.
			 * What put the song on its track then says nothing of another.) */
			(r->s->old == NULL || axis_db_conn_exec(conn, "WITH RECURSIVE" AXIS_MUSIC_FIX_STANDS_SQL("SELECT $2::bigint",
				"$1::bigint") " UPDATE music_file m SET tags = o.was_tags, track_by = CASE WHEN o.track_id IS NOT DISTINCT FROM"
				" m.track_id THEN o.was_track_by ELSE m.track_by END FROM (SELECT f.was_tags, f.was_track_by, f.track_id"
				" FROM music_tag_file f JOIN music_file s ON s.id = f.music_file_id AND s.file_id = f.library_file_id"
				" WHERE s.id = $2::bigint AND f.was_tags <> 'axis' ORDER BY f.id DESC LIMIT 1) o"
				" WHERE m.id = $2::bigint AND NOT EXISTS (SELECT 1 FROM stands WHERE undoes IS NULL)", 2, more, NULL, error));
	return axis_db_conn_exec(conn, "UPDATE music_file m SET sha256 = $3, tags = coalesce(t.was_tags, m.tags),"
		" track_by = t.was_track_by FROM music_tag_file t WHERE t.id = $1::bigint AND m.id = $2::bigint", 3, more, NULL,
		error);
}

static gboolean
record_written_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Record *r = data;

	r->s->recorded = TRUE;
	return index_work(conn, r, error) && record(r->w, conn, r->s, AXIS_MUSIC_FIX_STEP_DONE, error);
}

static gboolean
record_undone_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Record *r = data;
	AxisMusicFixSong *s = r->s;
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(s->recycle_id);
	g_autofree gchar *ino = int_text((gint64)s->temp_inode);
	g_autofree gchar *size = int_text(s->written_size);
	g_autofree gchar *keep = int_text(MAX(r->w->retention_s, G_GINT64_CONSTANT(86400)));
	const gchar *params[5] = { id, ino, size, keep, s->keep_new ? "true" : "false" };

	if (s->recorded && !index_work(conn, r, error))
		return FALSE;
	/* Its file, at the original's place there, goes at its own period's end, or
	 * when a person lets it go. */
	if (s->recycle_id != 0 && !r->gone &&
	    !axis_db_conn_exec(conn, "WITH w AS (INSERT INTO import_recycle (volume_id, original_path, recycle_path, inode, size, how,"
	        " state, remove_after, owner_module, owner_id, owner_items, note) SELECT volume_id, original_path, recycle_path,"
	        " $2::bigint, $3::bigint, 'moved', 'kept', CASE WHEN NOT $5::boolean THEN now() + $4::bigint * interval '1 second' END,"
	        " owner_module, owner_id,"
	        " owner_items, 'A file that Axis wrote, taken out again when its original was put back.' FROM import_recycle"
	        " WHERE id = $1::bigint RETURNING id) INSERT INTO music_tag_original (recycle_id, reason, looked_at) SELECT id,"
	        " 'undone_changed', now() FROM w WHERE $5::boolean", 5, params, NULL, error))
		return FALSE;
	return recycle_gone(conn, s, "restored", error) && record(r->w, conn, s, AXIS_MUSIC_FIX_STEP_UNDONE, error);
}

/* Whether the song's record says @data's step: one transaction, so that says
 * it all.  (After its answer was lost.) */
static gboolean
record_there(
	AxisDbConn  *conn,
	gpointer     data,
	gboolean    *there,
	GError     **error
){
	Record *r = data;
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(r->s->id);
	const gchar *params[2] = { id, step_names[r->s->step] };

	if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_tag_file WHERE id = $1::bigint AND step = $2", 2, params, &row, error))
		return FALSE;
	*there = axis_db_result_get_n_rows(row) > 0;
	return TRUE;
}

/* Reads what a player reads of the song's file now, and makes the record.
 * @proven: it is the file whose bytes Axis read or wrote, so that its sum
 * holds as long as its times say so. */
static AxisMusicFixEnd
make_record(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	gboolean            written,
	gboolean            gone,
	gboolean            proven,
	GError            **error
){
	g_autoptr(GError) local = NULL;
	Record r = { w, s, written, { 0 }, NULL, NULL, gone };
	const gboolean was_recorded = s->recorded;
	gint fd;
	gboolean ok;

	fd = openat(s->dir, s->name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK | O_NOCTTY);
	if (fd < 0 || fstat(fd, &r.st) != 0 || (guint64)r.st.st_ino != (written ? s->temp_inode : s->inode)) {
		if (fd >= 0)
			close(fd);
		return AXIS_MUSIC_FIX_END_AGAIN;
	}
	if (w->self->probe != NULL && !axis_probe_inspect_fd(w->self->probe, fd, (gint64)r.st.st_size, &r.info, &local)) {
		g_message("music: a song that Axis wrote could not be read again (%s); recognition reads it later",
			local->message);
		g_clear_error(&local);
	}
	/* (As it was while it was read.) */
	ok = fstat(fd, &r.st) == 0;
	close(fd);
	if (!ok)
		return disk_failed(s, "read_error", NULL);
	/* A sum is of the bytes that Axis knows: after a program's write into the
	 * song there is none. */
	if (written)
		r.sum = proven && (gint64)r.st.st_size == s->written_size && ns_of(r.st.st_mtim) == s->written_mtime &&
			ns_of(r.st.st_ctim) == s->placed_ctime ? s->written_sum : NULL;
	else
		r.sum = proven ? s->source_sum : NULL;
	ok = axis_db_conn_transact(w->conn, written ? "recording a song's written tags" : "recording a song put back",
		written ? record_written_work : record_undone_work, &r, &local);
	g_clear_pointer(&r.info, axis_media_info_free);
	if (!ok) {
		gboolean there = FALSE;

		if (!axis_db_error_is_unknown_outcome(local) ||
		    !axis_db_pool_check(w->self->pool, record_there, &r, &there, NULL) || !there) {
			s->recorded = was_recorded;
			g_propagate_error(error, g_steal_pointer(&local));
			return AXIS_MUSIC_FIX_END_FAILED;
		}
	}
	return written ? AXIS_MUSIC_FIX_END_WRITTEN : AXIS_MUSIC_FIX_END_GIVEN_UP;
}

/* ── What an earlier run left ───────────────────────────────────── */

/* The kernel gives the two files of one exchange their change times one after
 * the other. */
#define ONE_EXCHANGE_NS G_GINT64_CONSTANT(1000000000)

/* Axis's file, whose bytes are not those that Axis wrote, lost them with the
 * power: its modification time is the one that Axis noted, and its change time
 * is not later than @exchanged, that of its last exchange.  A program's write
 * gives it a later change time, and another modification time also where the
 * clock went back meanwhile. */
static gboolean
damaged(
	const AxisMusicFixSong *s,
	const struct stat      *st,
	gint64                  exchanged,
	gboolean                reboot
){
	return reboot && ns_of(st->st_mtim) == s->written_mtime && ns_of(st->st_ctim) <= exchanged;
}

/* The original, in the recycle folder, and Axis's file, under the song's name,
 * exchange their names across the folders.  *@end is set when they did not. */
static gboolean
exchange_with_recycled(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	guint64             recycled,
	guint64             named,
	AxisMusicFixEnd    *end,
	GError            **error
){
	g_autoptr(GError) local = NULL;
	g_auto(GStrv) parts = recycle_parts(s);
	AxisVolumeExchange found = { AXIS_VOLUME_EXCHANGE_NONE, FALSE, FALSE, 0, 0 };
	gboolean synced = FALSE;

	if (parts != NULL && axis_volume_write_exchange_recycled(w->guard, (const gchar *const *)parts, recycled, s->dir,
	    s->name, named, &found, &synced, &local)) {
		if (synced)
			return TRUE;
		*end = disk_failed(s, "flush_failed", NULL);
		return FALSE;
	}
	if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED) || parts == NULL)
		*end = stuck(w, s, "names_changed", error);
	else
		*end = disk_failed(s, "disk_error", local);
	return FALSE;
}

/* Removes the temporary name of Axis's file.  @named: it had the song's name
 * for a moment, so that a program may have written into it: it goes only while
 * its lease is held and its bytes are Axis's.  %TRUE when the name is gone. */
static gboolean
drop_new_file(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	gboolean            named,
	AxisMusicFixEnd    *end,
	GError            **error
){
	g_autoptr(GError) local = NULL;
	struct stat st;
	gint fd = -1;
	gboolean ok;

	if (named) {
		Proof proof;

		fd = lease(w, s, s->temp_parts, s->temp_inode, &st, end);
		if (fd < 0)
			return FALSE;
		proof = prove(w, fd, s->written_size, s->written_sum, "written", NULL);
		if (proof != PROOF_SAME) {
			axis_volume_lease_close(fd);
			*end = proof == PROOF_BROKEN ? wait_for(s, "kept_open") :
				stuck(w, s, proof == PROOF_UNREADABLE ? "read_error" : "new_file_opened", error);
			return FALSE;
		}
	}
	ok = axis_volume_write_unlink_temp(w->guard, s->dir, s->temp_name, s->temp_inode, TRUE, NULL, &local);
	axis_volume_lease_close(fd);
	if (ok)
		return TRUE;
	*end = g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED) ?
		stuck(w, s, "temp_foreign", error) : disk_failed(s, "disk_error", local);
	return FALSE;
}

/* The original's name in the recycle folder goes, beside the song's name. */
static gboolean
drop_recycled(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	AxisMusicFixEnd    *end,
	GError            **error
){
	g_autoptr(GError) local = NULL;
	g_auto(GStrv) parts = recycle_parts(s);

	if (parts == NULL ||
	    !axis_volume_write_unlink_recycled_beside(w->guard, (const gchar *const *)parts, s->inode, s->dir, s->name, NULL,
	        &local)) {
		*end = parts == NULL || g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED) ?
			stuck(w, s, "names_changed", error) : disk_failed(s, "disk_error", local);
		return FALSE;
	}
	if (recycle_gone(w->conn, s, "removed", error)) {
		s->recycle_id = 0;
		g_clear_pointer(&s->recycle_path, g_free);
		return TRUE;
	}
	*end = AXIS_MUSIC_FIX_END_FAILED;
	return FALSE;
}

/* The original's temporary name goes, beside the song's name or its recycled
 * one. */
static gboolean
drop_old_temp(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	gboolean            beside_recycled,
	AxisMusicFixEnd    *end,
	GError            **error
){
	g_autoptr(GError) local = NULL;
	g_autofree gchar *name = beside_recycled ? recycle_name(s) : g_strdup(s->name);
	const gint dir = beside_recycled ? open_recycle(w, s, &local) : s->dir;
	gboolean ok = dir >= 0 && name != NULL &&
		axis_volume_write_unlink_temp_beside(w->guard, s->dir, s->temp_name, s->inode, dir, name, NULL, &local);

	if (beside_recycled && dir >= 0)
		close(dir);
	if (ok)
		return TRUE;
	*end = local == NULL || g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED) ?
		stuck(w, s, "names_changed", error) : disk_failed(s, "disk_error", local);
	return FALSE;
}

/* The original gets its name in the recycle folder from the name @from of the
 * song's folder.  *@end is set when it did not. */
static gboolean
recycle_original(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	const gchar        *from,
	gchar             **name,
	AxisMusicFixEnd    *end,
	GError            **error
){
	g_autoptr(GError) local = NULL;
	gboolean synced = FALSE;

	*name = NULL;
	if (!axis_volume_write_retire_as(w->guard, s->dir, from, s->inode, s->name, (const gchar *const *)s->where, w->dir_mode,
	        AXIS_VOLUME_RETIRE_LINK, name, &synced, &local)) {
		*end = g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED) ? AXIS_MUSIC_FIX_END_AGAIN :
			disk_failed(s, "disk_error", local);
		return FALSE;
	}
	if (!synced) {
		*end = disk_failed(s, "flush_failed", NULL);
		return FALSE;
	}
	(void)error;
	return TRUE;
}

/* The direction "back", recorded before the first act of going back. */
static gboolean
turn_back(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	const gchar        *code,
	GError            **error
){
	s->back = TRUE;
	if (code != NULL)
		say(s, code, NULL);
	return record(w, w->conn, s, s->step, error);
}

/* The original's name in the recycle folder is not there any more, and its row
 * may not say so yet: Axis ended between the two. */
static gboolean
recycle_forget(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	GError            **error
){
	if (!recycle_gone(w->conn, s, "removed", error))
		return FALSE;
	s->recycle_id = 0;
	g_clear_pointer(&s->recycle_path, g_free);
	return TRUE;
}

/* Cells 5 and 7 of the crash table, and 8: Axis's file has the song's name.
 * @temp: the original has its temporary name too.  *@again: something was
 * done, and the names are looked at again. */
static AxisMusicFixEnd
recover_exchanged(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	const Names        *names,
	gboolean           *again,
	GError            **error
){
	const gboolean reboot = rebooted(w, s);
	const gboolean temp = names->temp == ORIGINAL;
	const gboolean gone = names->recycled != ORIGINAL;
	/* While the temporary name is there no act tells what the change times
	 * must be; without it, the last act noted the original's. */
	const gboolean whole = temp || reboot || s->settled_ctime == 0 || (gone && reboot);
	g_auto(GStrv) parts = recycle_parts(s);
	AxisMusicFixEnd end = AXIS_MUSIC_FIX_END_FAILED;
	Proof old_file = PROOF_SAME;
	Proof new_file = PROOF_SAME;
	struct stat old_st = { 0 };
	struct stat new_st = names->song_st;
	Seen old_seen = { 0, 0, 0, 0 };
	Seen new_seen = { 0, 0, 0, 0 };
	gboolean old_read = FALSE;
	gint64 exchanged;
	gint old_fd = -1;
	gint new_fd = -1;

	*again = FALSE;
	if (!gone) {
		old_fd = lease(w, s, temp ? s->temp_parts : parts, s->inode, &old_st, &end);
		if (old_fd < 0)
			return end;
		old_read = whole || ns_of(old_st.st_ctim) != s->settled_ctime;
		if (old_read)
			old_file = prove(w, old_fd, s->source_size, s->source_sum, "original", &old_seen);
	}
	/* (An original that a program wrote into takes the song's name again only
	 * from a file that nobody wrote into.) */
	if (temp || reboot || old_file == PROOF_DIFFERS) {
		new_fd = lease(w, s, s->parts, s->temp_inode, &new_st, &end);
		if (new_fd < 0) {
			axis_volume_lease_close(old_fd);
			return end;
		}
		new_file = prove(w, new_fd, s->written_size, s->written_sum, "written", &new_seen);
		/* (The one was read while the other could still be changed.) */
		if (old_read && old_file != PROOF_UNREADABLE && !unchanged(old_fd, &old_seen))
			old_file = PROOF_BROKEN;
	}
	/* (Axis may have ended before it noted the exchange, or could not note it:
	 * the original's change time is then of the same one.) */
	exchanged = s->placed_ctime != 0 ? s->placed_ctime : gone ? G_MAXINT64 : ns_of(old_st.st_ctim) + ONE_EXCHANGE_NS;
	/* (What is decided below removes no name; a program that opens one of the
	 * two from here on writes into a file that keeps its place.) */
	if (old_file == PROOF_BROKEN || new_file == PROOF_BROKEN) {
		axis_volume_lease_close(old_fd);
		axis_volume_lease_close(new_fd);
		return wait_for(s, "kept_open");
	}
	if (old_file == PROOF_UNREADABLE || new_file == PROOF_UNREADABLE)
		end = stuck(w, s, "read_error", error);
	else if (old_file == PROOF_DIFFERS && w->looks) {
		/* (During the write it is a program that had the song open.  After the
		 * album's end nothing says what wrote into the recycle folder: both
		 * files are kept, and a person decides.) */
		s->held = "original_changed";
		end = AXIS_MUSIC_FIX_END_WRITTEN;
	} else if (old_file == PROOF_DIFFERS && (new_file == PROOF_DIFFERS || gone))
		end = stuck(w, s, "both_changed", error);
	else if (gone && new_file == PROOF_DIFFERS && damaged(s, &new_st, exchanged, reboot))
		end = stuck(w, s, "damaged_gone", error);
	else if (old_file == PROOF_DIFFERS && temp) {
		/* A program wrote into the original: it is the song. */
		*again = turn_back(w, s, "changed_during", error);
	} else if (old_file == PROOF_DIFFERS) {
		*again = turn_back(w, s, "original_written", error) &&
			exchange_with_recycled(w, s, s->inode, s->temp_inode, &end, error);
	} else if (new_file == PROOF_DIFFERS && damaged(s, &new_st, exchanged, reboot)) {
		*again = turn_back(w, s, "damaged", error) &&
			exchange_with_recycled(w, s, s->inode, s->temp_inode, &end, error);
	} else {
		if (whole || reboot)
			set_text(&s->proof_boot, w->boot);
		if (!gone && temp)
			s->swapped_ctime = ns_of(old_st.st_ctim);
		if (!gone && !temp)
			s->settled_ctime = ns_of(old_st.st_ctim);
		/* (What was read whole just now is Axis's, whatever changed its
		 * times: a program's write after this look changes them again.) */
		if (new_fd >= 0 && new_file == PROOF_SAME && fstat(new_fd, &new_st) == 0) {
			s->written_mtime = ns_of(new_st.st_mtim);
			s->placed_ctime = ns_of(new_st.st_ctim);
			s->stands = TRUE;
			s->stood_inode = s->temp_inode;
			s->stood = new_seen;
		}
		if (gone)
			say(s, "original_gone", NULL);
		/* (Nothing that can wait is done while a lease is held.) */
		axis_volume_lease_close(old_fd);
		axis_volume_lease_close(new_fd);
		old_fd = new_fd = -1;
		end = AXIS_MUSIC_FIX_END_WRITTEN;
		if (!s->recorded)
			end = make_record(w, s, TRUE, FALSE, new_file == PROOF_SAME, error);
		if (end == AXIS_MUSIC_FIX_END_WRITTEN &&
		    !record(w, w->conn, s, temp ? AXIS_MUSIC_FIX_STEP_DONE : AXIS_MUSIC_FIX_STEP_SETTLED, error))
			end = AXIS_MUSIC_FIX_END_FAILED;
		*again = end == AXIS_MUSIC_FIX_END_AGAIN;
	}
	axis_volume_lease_close(old_fd);
	axis_volume_lease_close(new_fd);
	return end;
}

/* Cell 9: another program replaced or removed the song's name, which is not
 * touched. */
static AxisMusicFixEnd
recover_replaced(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	const Names        *names,
	GError            **error
){
	AxisMusicFixEnd end = AXIS_MUSIC_FIX_END_FAILED;

	if (names->temp == WRITTEN && !drop_new_file(w, s, had_name(s), &end, error))
		return end;
	if (names->temp == ORIGINAL) {
		struct stat st;
		gint fd;
		Proof proof;

		if (names->recycled != ORIGINAL)
			return stuck(w, s, "song_replaced", error);
		fd = lease(w, s, s->temp_parts, s->inode, &st, &end);
		if (fd < 0)
			return end;
		proof = prove(w, fd, s->source_size, s->source_sum, "original", NULL);
		if (proof != PROOF_SAME) {
			axis_volume_lease_close(fd);
			return proof == PROOF_BROKEN ? wait_for(s, "kept_open") :
				stuck(w, s, proof == PROOF_UNREADABLE ? "read_error" : "song_replaced", error);
		}
		if (!drop_old_temp(w, s, TRUE, &end, error)) {
			axis_volume_lease_close(fd);
			return end;
		}
		axis_volume_lease_close(fd);
	}
	if (names->recycled != ORIGINAL && !recycle_forget(w, s, error))
		return AXIS_MUSIC_FIX_END_FAILED;
	say(s, "song_replaced", NULL);
	return given_up(w, s, error);
}

static AxisMusicFixEnd
recover_undoing(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	GError            **error
);

AxisMusicFixEnd
axis_music_fix_song_recover(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	GError            **error
){
	guint i;

	close_files(s);
	switch (s->step) {
	case AXIS_MUSIC_FIX_STEP_NONE:
		return AXIS_MUSIC_FIX_END_AGAIN;
	case AXIS_MUSIC_FIX_STEP_UNDONE:
	case AXIS_MUSIC_FIX_STEP_GIVEN_UP:
		return AXIS_MUSIC_FIX_END_GIVEN_UP;
	case AXIS_MUSIC_FIX_STEP_STUCK:
		return AXIS_MUSIC_FIX_END_STUCK;
	case AXIS_MUSIC_FIX_STEP_UNDOING:
		return recover_undoing(w, s, error);
	default:
		break;
	}
	for (i = 0; i < RECOVER_ACTS; i++) {
		g_autoptr(GError) local = NULL;
		AxisMusicFixEnd end = AXIS_MUSIC_FIX_END_FAILED;
		gboolean database = FALSE;
		gboolean again = FALSE;
		Names names;

		if (!look_names(w, s, &names, &database, &local)) {
			if (!database)
				return disk_failed(s, "disk_error", local);
			g_propagate_error(error, g_steal_pointer(&local));
			return AXIS_MUSIC_FIX_END_FAILED;
		}
		/* Cell 2: a file that is not proven has this row's name, which was
		 * free when the row was recorded.  Its inode was not. */
		if (names.temp == OTHER && s->step == AXIS_MUSIC_FIX_STEP_WRITING && s->temp_inode == 0 &&
		    S_ISREG(names.temp_st.st_mode)) {
			if (!drop_new_file(w, s, FALSE, &end, error))
				return end;
			continue;
		}
		/* Cell 10. */
		if (names.temp == OTHER || (names.temp == ORIGINAL && !had_name(s)) ||
		    (names.song == WRITTEN && names.temp == WRITTEN))
			return stuck(w, s, "temp_foreign", error);

		if (names.song == ORIGINAL) {
			/* Its new file is where the original was, in the recycle folder:
			 * a damaged one, or one whose original was written into. */
			if (names.temp == ORIGINAL) {
				if (!drop_old_temp(w, s, FALSE, &end, error))
					return end;
			} else if (names.recycled == ORIGINAL) {
				/* Cells 4 and 11. */
				if (!drop_recycled(w, s, &end, error))
					return end;
				if (!axis_music_fix_point(w->self, "unrecycled", error))
					return AXIS_MUSIC_FIX_END_FAILED;
			} else if (names.temp == WRITTEN) {
				/* Cell 3. */
				if (!drop_new_file(w, s, s->back && had_name(s), &end, error))
					return end;
			} else if (s->back) {
				if (names.recycled == WRITTEN) {
					/* (With a program's write in it, no sum is known.) */
					end = make_record(w, s, FALSE, FALSE, g_strcmp0(s->outcome, "damaged") == 0, error);
					if (end == AXIS_MUSIC_FIX_END_AGAIN)
						continue;
					return end;
				}
				return recycle_forget(w, s, error) ? given_up(w, s, error) : AXIS_MUSIC_FIX_END_FAILED;
			} else {
				/* Cell 1. */
				s->temp_inode = 0;
				s->source_size = s->source_mtime = s->source_ctime = s->linked_ctime = s->swapped_ctime = 0;
				s->settled_ctime = s->written_size = s->written_mtime = s->ready_ctime = s->placed_ctime = 0;
				g_clear_pointer(&s->source_sum, g_free);
				g_clear_pointer(&s->written_sum, g_free);
				g_clear_pointer(&s->proof_boot, g_free);
				g_clear_pointer(&s->outcome, g_free);
				g_clear_pointer(&s->said, g_free);
				/* (Its next write is of this start of the system.) */
				g_clear_pointer(&s->step_boot, g_free);
				if (!recycle_forget(w, s, error))
					return AXIS_MUSIC_FIX_END_FAILED;
				return record(w, w->conn, s, AXIS_MUSIC_FIX_STEP_NONE, error) ? AXIS_MUSIC_FIX_END_AGAIN :
					AXIS_MUSIC_FIX_END_FAILED;
			}
			continue;
		}
		if (names.song != WRITTEN)
			return recover_replaced(w, s, &names, error);

		if (names.temp == ORIGINAL && names.recycled != ORIGINAL) {
			/* Cell 6: the temporary name is the original's one name. */
			g_autofree gchar *name = NULL;

			if (s->recycle_id == 0 && !recycle_row(w, w->conn, s, error))
				return AXIS_MUSIC_FIX_END_FAILED;
			if (!recycle_original(w, s, s->temp_name, &name, &end, error)) {
				if (end == AXIS_MUSIC_FIX_END_AGAIN)
					continue;
				return end;
			}
			/* (Its new name is in the folder of the song as it is now.) */
			g_clear_pointer(&s->recycle_path, g_free);
			if (!note_recycled(w, w->conn, s, name, error) || !record(w, w->conn, s, s->step, error))
				return AXIS_MUSIC_FIX_END_FAILED;
			continue;
		}
		if (names.temp == ORIGINAL && s->back) {
			gboolean synced = FALSE;

			if (!axis_volume_write_swap_back(w->guard, s->dir, s->temp_name, s->inode, s->name, s->temp_inode, NULL,
			        &synced, &local)) {
				if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED))
					continue;
				return disk_failed(s, "disk_error", local);
			}
			if (!synced)
				return disk_failed(s, "flush_failed", NULL);
			if (!axis_music_fix_point(w->self, "backed", error))
				return AXIS_MUSIC_FIX_END_FAILED;
			continue;
		}
		end = recover_exchanged(w, s, &names, &again, error);
		if (!again)
			return end;
	}
	return stuck(w, s, "names_changed", error);
}

/* ── The write ──────────────────────────────────────────────────── */

/* What the volume layer is given for one write. */
typedef struct
{
	AxisMusicFixWriter  *w;
	AxisMusicFixSong    *s;
	Seen                 old;
	GCancellable        *halt;	/* the lease is lost, or Axis is stopping */
	gboolean             lost;	/* the lease */
	gchar               *source_sum;
	gchar               *audio_sum;
	AxisMusicTagRefusal  refusal;
	GError              *database;	/* a record that was not made */
} Making;

/* The look at the original between two pieces of the write. */
static gboolean
still_held(Making *m)
{
	if (!m->lost && !unchanged(m->s->old_fd, &m->old))
		m->lost = TRUE;
	if (m->lost || g_cancellable_is_cancelled(m->w->cancellable))
		g_cancellable_cancel(m->halt);
	return !g_cancellable_is_cancelled(m->halt);
}

static void
making_progress(
	gpointer     data,
	const gchar *step
){
	Making *m = data;

	if (m->w->self->tag_progress != NULL)
		m->w->self->tag_progress(m->w->self->tag_progress_data, step);
	(void)still_held(m);
}

static gboolean
making_write(
	gpointer      data,
	gint          source,
	gint          out,
	struct stat  *proven,
	gchar       **proven_sum,
	gchar       **why
){
	Making *m = data;
	AxisMusicTagOptions options;

	memset(&options, 0, sizeof(options));
	options.expected = m->s->kind;
	options.keep.fields = m->s->keep;
	/* (A person's own file: a fact of the release goes only from a file that
	 * names another release.) */
	options.keep.unless_named = TRUE;
	options.old = m->s->old;
	options.refusal = &m->refusal;
	options.region_sha256 = m->s->region_sum;
	options.source_sha256 = &m->source_sum;
	options.audio_sha256 = &m->audio_sum;
	options.cancellable = m->halt;
	options.tamper = m->w->self->tag_tamper;
	options.progress = making_progress;
	options.progress_data = m;
	if (!still_held(m)) {
		*why = g_strdup("another program opened the song");
		return FALSE;
	}
	if (!axis_music_tag_write(&options, &m->s->fields, source, out, proven, proven_sum, why))
		return FALSE;
	if (still_held(m))
		return TRUE;
	g_clear_pointer(proven_sum, g_free);
	*why = g_strdup("another program opened the song");
	return FALSE;
}

static gboolean
making_step(
	gpointer   data,
	guint64    ino,
	guint64    written,
	GError   **error
){
	Making *m = data;

	if (written == 0) {
		m->s->temp_inode = ino;
		if (!record(m->w, m->w->conn, m->s, AXIS_MUSIC_FIX_STEP_WRITING, &m->database)) {
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, m->database->message);
			return FALSE;
		}
	}
	if (still_held(m))
		return TRUE;
	g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "Another program opened the song.");
	return FALSE;
}

/* The write is given up before the exchange: the original's second name goes
 * first, beside the song's, and then the new file, which never had the song's
 * name; the leases are given back last, so that what waits writes into the
 * song.  (A crash in between leaves a cell of the table, which goes the same
 * way.) */
static AxisMusicFixEnd
give_up(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	const gchar        *code,
	const gchar        *more,
	GError            **error
){
	g_autoptr(GError) local = NULL;
	g_autofree gchar *outcome = g_strdup(code);
	AxisMusicFixEnd end = AXIS_MUSIC_FIX_END_FAILED;
	gboolean database = FALSE;
	Names names;

	say(s, outcome, more);
	if (!look_names(w, s, &names, &database, &local)) {
		if (!database)
			return disk_failed(s, "disk_error", local);
		g_propagate_error(error, g_steal_pointer(&local));
		return AXIS_MUSIC_FIX_END_FAILED;
	}
	if (names.song != ORIGINAL) {
		close_files(s);
		return recover_replaced(w, s, &names, error);
	}
	if (names.temp == ORIGINAL || names.temp == OTHER)
		return stuck(w, s, "temp_foreign", error);
	if (names.recycled == ORIGINAL && !drop_recycled(w, s, &end, error))
		return end;
	if (!axis_music_fix_point(w->self, "given-up-recycled", error))
		return AXIS_MUSIC_FIX_END_FAILED;
	if (names.temp == WRITTEN && !drop_new_file(w, s, FALSE, &end, error))
		return end;
	if (s->recycle_id != 0) {
		if (!recycle_gone(w->conn, s, "removed", error))
			return AXIS_MUSIC_FIX_END_FAILED;
		s->recycle_id = 0;
	}
	return given_up(w, s, error);
}

/* The song and its place are the plan's, and nothing has its temporary
 * name. */
static gboolean
row_current(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	gboolean           *current,
	GError            **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(s->id);
	g_autofree gchar *album = int_text(w->album);
	const gchar *params[2] = { id, album };

	if (!axis_db_conn_exec(w->conn, "SELECT 1 FROM music_tag_file t JOIN music_file m ON m.id = t.music_file_id"
	        " AND m.track_id = t.track_id AND m.file_id = t.library_file_id AND m.album_id = $2::bigint"
	        " JOIN library_file l ON l.id = m.file_id AND l.rel_path = t.rel_path AND l.root_id = t.root_id"
	        " WHERE t.id = $1::bigint", 2, params, &row, error))
		return FALSE;
	*current = axis_db_result_get_n_rows(row) == 1;
	return TRUE;
}

/* Whether the file by @st is the plan's: the same file, of its size, with one
 * name and the owner and mode that it had. */
static gboolean
is_planned(
	const AxisMusicFixSong *s,
	const struct stat      *st
){
	return S_ISREG(st->st_mode) && (guint64)st->st_ino == s->inode && (gint64)st->st_size == s->size && st->st_nlink == 1 &&
		(guint)st->st_uid == s->uid && (guint)st->st_gid == s->gid && (guint)(st->st_mode & 07777) == s->mode;
}

AxisMusicFixEnd
axis_music_fix_song_try(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	GError            **error
){
	g_autoptr(GError) local = NULL;
	g_autoptr(GArray) attributes = NULL;
	AxisMusicFixEnd end = AXIS_MUSIC_FIX_END_FAILED;
	gboolean current = FALSE;
	struct stat st;
	gint fd;

	if (!row_current(w, s, &current, error))
		return AXIS_MUSIC_FIX_END_FAILED;
	if (!open_folder(w, s, &local))
		return disk_failed(s, "disk_error", local);
	if (!current || !s->fields_ok || s->region_sum == NULL ||
	    fstatat(s->dir, s->name, &st, AT_SYMLINK_NOFOLLOW) != 0 || !is_planned(s, &st)) {
		say(s, current && s->fields_ok ? "stale" : "stale_song", NULL);
		return AXIS_MUSIC_FIX_END_GIVEN_UP;
	}
	if (fstatat(s->dir, s->temp_name, &st, AT_SYMLINK_NOFOLLOW) == 0 || errno != ENOENT) {
		say(s, "temp_foreign", NULL);
		return AXIS_MUSIC_FIX_END_GIVEN_UP;
	}
	fd = lease(w, s, s->parts, s->inode, &st, &end);
	if (fd < 0)
		return end;
	end = AXIS_MUSIC_FIX_END_AGAIN;
	if (!is_planned(s, &st) || !attributes_read(fd, &attributes)) {
		say(s, is_planned(s, &st) ? "attributes_not_kept" : "stale", NULL);
		end = AXIS_MUSIC_FIX_END_GIVEN_UP;
	}
	axis_volume_lease_close(fd);
	return end;
}

/* Steps 1 and 2: the original by its lease, and the new file, written and
 * proven.  @end is only set with %FALSE. */
static gboolean
write_new_file(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	struct stat        *original,
	Seen               *old,
	AxisVolumeSourceId *made,
	AxisMusicFixEnd    *end,
	GError            **error
){
	g_autoptr(GCancellable) halt = g_cancellable_new();
	g_autoptr(GError) local = NULL;
	g_autofree gchar *sum = NULL;
	g_autofree gchar *refused = NULL;
	Making m = { w, s, { 0, 0, 0, 0 }, halt, FALSE, NULL, NULL, AXIS_MUSIC_TAG_REFUSAL_NONE, NULL };
	AxisVolumeWrittenRefusal refusal = AXIS_VOLUME_WRITTEN_OK;
	AxisVolumeSourceId copied = { 0, 0, 0, 0 };
	guint64 ino = 0;
	guint64 written = 0;
	gboolean ok;

	*end = axis_music_fix_song_try(w, s, error);
	if (*end != AXIS_MUSIC_FIX_END_AGAIN)
		return FALSE;
	s->old_fd = lease(w, s, s->parts, s->inode, original, end);
	if (s->old_fd < 0)
		return FALSE;
	if (!is_planned(s, original)) {
		say(s, "stale", NULL);
		close_files(s);
		*end = AXIS_MUSIC_FIX_END_GIVEN_UP;
		return FALSE;
	}
	old->size = (gint64)original->st_size;
	old->mtime = ns_of(original->st_mtim);
	old->ctime = ns_of(original->st_ctim);
	old->names = 1;
	m.old = *old;
	*end = AXIS_MUSIC_FIX_END_FAILED;
	if (!record(w, w->conn, s, AXIS_MUSIC_FIX_STEP_WRITING, error) || !axis_music_fix_point(w->self, "writing", error))
		return FALSE;
	ok = axis_volume_write_written_temp_full(w->guard, s->old_fd, s->dir, s->name, (guint64)s->size, s->dir, s->temp_name,
		0600, making_step, &m, making_write, &m, &ino, &written, &copied, made, &sum, &refusal, &refused, &local);
	/* (A read-back can outlast what the lease holds off.) */
	(void)still_held(&m);
	if (m.database != NULL) {
		g_propagate_error(error, m.database);
		g_free(m.source_sum);
		g_free(m.audio_sum);
		return FALSE;
	}
	if (!ok || m.lost) {
		g_free(m.source_sum);
		g_free(m.audio_sum);
		/* The volume layer removed its file; what stays is found by its name. */
		if (m.lost)
			*end = give_up(w, s, axis_volume_lease_held(s->old_fd) ? "changed_during" : "opened_during", NULL, error);
		else if (g_cancellable_is_cancelled(w->cancellable))
			(void)g_cancellable_set_error_if_cancelled(w->cancellable, error);
		/* (An error comes before the code, which is none for one of the
		 * system.) */
		else if (local != NULL && refusal != AXIS_VOLUME_WRITTEN_SOURCE_CHANGED)
			*end = disk_failed(s, g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NO_SPACE) ? "no_space" : "disk_error", local);
		else if (refusal == AXIS_VOLUME_WRITTEN_WRITER && m.refusal == AXIS_MUSIC_TAG_REFUSAL_WRITE_FAILED)
			*end = disk_failed(s, axis_music_tag_refusal_name(m.refusal), local);
		else if (refusal == AXIS_VOLUME_WRITTEN_WRITER)
			*end = give_up(w, s, axis_music_tag_refusal_name(m.refusal), NULL, error);
		else if (refusal == AXIS_VOLUME_WRITTEN_SOURCE_CHANGED)
			*end = give_up(w, s, "changed_during", NULL, error);
		else
			*end = give_up(w, s, axis_volume_written_refusal_name(refusal), NULL, error);
		return FALSE;
	}
	s->temp_inode = ino;
	s->written_size = (gint64)written;
	g_free(s->written_sum);
	s->written_sum = g_steal_pointer(&sum);
	g_free(s->source_sum);
	s->source_sum = m.source_sum;
	g_free(s->audio_sum);
	s->audio_sum = m.audio_sum;
	s->source_size = (gint64)copied.size;
	s->source_mtime = copied.mtime_ns;
	s->source_ctime = copied.ctime_ns;
	if (s->source_sum == NULL || copied.ino != s->inode || s->source_size != old->size || s->source_mtime != old->mtime ||
	    s->source_ctime != old->ctime) {
		*end = give_up(w, s, "changed_during", NULL, error);
		return FALSE;
	}
	return record(w, w->conn, s, AXIS_MUSIC_FIX_STEP_WRITTEN, error) && axis_music_fix_point(w->self, "written", error);
}

/* The transaction that says that the original gets its second name. */
static gboolean
linking_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Record *r = data;

	return recycle_row(r->w, conn, r->s, error) && record(r->w, conn, r->s, AXIS_MUSIC_FIX_STEP_LINKING, error);
}

/* And the one that says that it has it. */
static gboolean
linked_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Record *r = data;

	return note_recycled(r->w, conn, r->s, r->sum, error) && record(r->w, conn, r->s, AXIS_MUSIC_FIX_STEP_LINKED, error);
}

/* The song's name leads to @song and the temporary one to @temp. */
static gboolean
names_lead(
	const AxisMusicFixSong *s,
	Holds                   song,
	Holds                   temp
){
	struct stat st;
	Holds a = NOTHING;
	Holds b = NOTHING;

	return look(s, s->dir, s->name, &a, &st, NULL) && look(s, s->dir, s->temp_name, &b, &st, NULL) && a == song &&
		b == temp;
}

/* Back over the exchange with both leases in hand (the second row of step 7's
 * table): the program that opened the original, or changed it, finds it under
 * the song's name. */
static AxisMusicFixEnd
go_back(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	const gchar        *code,
	GError            **error
){
	g_autoptr(GError) local = NULL;
	AxisMusicFixEnd end = AXIS_MUSIC_FIX_END_FAILED;
	gboolean synced = FALSE;
	struct stat st;
	gboolean ok;

	if (!turn_back(w, s, code, error) || !axis_music_fix_point(w->self, "back", error))
		return AXIS_MUSIC_FIX_END_FAILED;
	ok = axis_volume_write_swap_back(w->guard, s->dir, s->temp_name, s->inode, s->name, s->temp_inode, NULL, &synced,
		&local);
	/* (By what the names hold then.) */
	if (!ok && g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED))
		return axis_music_fix_song_recover(w, s, error);
	if (!ok || !synced)
		return disk_failed(s, ok ? "flush_failed" : "disk_error", local);
	if (!axis_music_fix_point(w->self, "backed", error))
		return AXIS_MUSIC_FIX_END_FAILED;
	if (!drop_recycled(w, s, &end, error))
		return end;
	if (!axis_music_fix_point(w->self, "back-unrecycled", error))
		return AXIS_MUSIC_FIX_END_FAILED;
	/* The song was the new file for a moment: a second program that opened it
	 * then writes into it, and it is kept for a person. */
	if (!axis_volume_lease_held(s->new_fd) || fstat(s->new_fd, &st) != 0 || (gint64)st.st_size != s->written_size ||
	    ns_of(st.st_mtim) != s->written_mtime)
		return stuck(w, s, "new_file_opened", error);
	/* (Its last name goes while the lease is held: every later open of the
	 * song finds the original.) */
	if (!drop_new_file(w, s, FALSE, &end, error))
		return end;
	axis_volume_lease_close(s->new_fd);
	s->new_fd = -1;
	return given_up(w, s, error);
}

/* Step 7's table, and step 8's last look, by the same rows.  %TRUE: forward. */
static gboolean
look_after(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	const Seen         *old,
	const Seen         *new,
	AxisMusicFixEnd    *end,
	GError            **error
){
	const gboolean old_lease = axis_volume_lease_held(s->old_fd);
	const gboolean old_same = unchanged(s->old_fd, old);
	const gboolean new_same = unchanged(s->new_fd, new);

	if (!names_lead(s, WRITTEN, ORIGINAL)) {
		close_files(s);
		*end = axis_music_fix_song_recover(w, s, error);
		return FALSE;
	}
	if (old_same)
		return TRUE;
	*end = !new_same ? stuck(w, s, "both_changed", error) :
		go_back(w, s, old_lease ? "changed_during" : "opened_during", error);
	return FALSE;
}

AxisMusicFixEnd
axis_music_fix_song_write(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	GError            **error
){
	g_autoptr(GError) local = NULL;
	g_autofree gchar *name = NULL;
	AxisMusicFixEnd end = AXIS_MUSIC_FIX_END_FAILED;
	Record r = { w, s, FALSE, { 0 }, NULL, NULL, FALSE };
	AxisVolumeLeaseRefusal refusal = AXIS_VOLUME_LEASE_OK;
	AxisVolumeSourceId made = { 0, 0, 0, 0 };
	struct stat original;
	struct stat st;
	Seen old = { 0, 0, 0, 0 };
	Seen new = { 0, 0, 0, 0 };
	gboolean point = TRUE;
	gboolean synced = FALSE;

	g_return_val_if_fail(s->step == AXIS_MUSIC_FIX_STEP_NONE, AXIS_MUSIC_FIX_END_STUCK);

	/* 1 and 2. */
	if (!write_new_file(w, s, &original, &old, &made, &end, error))
		goto out;
	end = AXIS_MUSIC_FIX_END_FAILED;

	/* 3. */
	s->new_fd = axis_volume_lease_open(w->guard, (const gchar *const *)s->temp_parts, &st, &refusal, &local);
	/* (The proof is of the file at its read-back: what is held now must be that
	 * file, untouched since.) */
	if (s->new_fd < 0 || (guint64)st.st_ino != s->temp_inode || st.st_nlink != 1 || (guint64)st.st_size != made.size ||
	    ns_of(st.st_mtim) != made.mtime_ns || ns_of(st.st_ctim) != made.ctime_ns) {
		end = give_up(w, s, "new_file_opened", NULL, error);
		goto out;
	}
	if (!attributes_give(w, &original, s->old_fd, s->new_fd, &point, error)) {
		if (point)
			end = give_up(w, s, "attributes_not_kept", NULL, error);
		goto out;
	}
	if (!axis_volume_write_flush_file(w->guard, s->new_fd)) {
		end = disk_failed(s, "flush_failed", NULL);
		goto out;
	}
	if (!axis_volume_lease_held(s->new_fd) || fstat(s->new_fd, &st) != 0 || (gint64)st.st_size != s->written_size ||
	    ns_of(st.st_mtim) != (w->keep_date ? ns_of(original.st_mtim) : made.mtime_ns) || st.st_nlink != 1) {
		end = give_up(w, s, "new_file_opened", NULL, error);
		goto out;
	}
	new.size = (gint64)st.st_size;
	new.mtime = ns_of(st.st_mtim);
	new.ctime = ns_of(st.st_ctim);
	new.names = 1;
	s->written_mtime = new.mtime;
	s->ready_ctime = new.ctime;
	if (!record(w, w->conn, s, AXIS_MUSIC_FIX_STEP_READY, error) || !axis_music_fix_point(w->self, "ready", error))
		goto out;

	/* 4. */
	if (!unchanged(s->old_fd, &old)) {
		end = give_up(w, s, axis_volume_lease_held(s->old_fd) ? "changed_during" : "opened_during", NULL, error);
		goto out;
	}
	if (!unchanged(s->new_fd, &new) || !names_lead(s, ORIGINAL, WRITTEN)) {
		end = give_up(w, s, "new_file_opened", NULL, error);
		goto out;
	}

	/* 5. */
	if (!axis_db_conn_transact(w->conn, "noting a song's original", linking_work, &r, error) ||
	    !axis_music_fix_point(w->self, "linking", error))
		goto out;
	if (!recycle_original(w, s, s->name, &name, &end, error)) {
		if (end == AXIS_MUSIC_FIX_END_AGAIN)
			end = give_up(w, s, "song_replaced", NULL, error);
		goto out;
	}
	end = AXIS_MUSIC_FIX_END_FAILED;
	if (!axis_music_fix_point(w->self, "link-made", error))
		goto out;
	if (!note_after(s->old_fd, &old, 2)) {
		end = give_up(w, s, axis_volume_lease_held(s->old_fd) ? "link_during" : "opened_during", NULL, error);
		goto out;
	}
	s->linked_ctime = old.ctime;
	r.sum = name;
	if (!axis_db_conn_transact(w->conn, "noting a song's original", linked_work, &r, error) ||
	    !axis_music_fix_point(w->self, "linked", error))
		goto out;

	/* 6. */
	if (!unchanged(s->old_fd, &old)) {
		end = give_up(w, s, axis_volume_lease_held(s->old_fd) ? "changed_during" : "opened_during", NULL, error);
		goto out;
	}
	if (!unchanged(s->new_fd, &new)) {
		end = give_up(w, s, "new_file_opened", NULL, error);
		goto out;
	}
	if (!record(w, w->conn, s, AXIS_MUSIC_FIX_STEP_EXCHANGING, error) ||
	    !axis_music_fix_point(w->self, "exchanging", error))
		goto out;
	/* (Asked again: the record took its time.) */
	if (!unchanged(s->old_fd, &old) || !unchanged(s->new_fd, &new)) {
		end = give_up(w, s, axis_volume_lease_held(s->old_fd) ? "changed_during" : "opened_during", NULL, error);
		goto out;
	}
	if (!axis_volume_write_swap_synced(w->guard, s->dir, s->temp_name, s->temp_inode, s->name, s->inode, &synced, &local)) {
		if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED))
			end = disk_failed(s, "no_exchange", NULL);
		else if (g_error_matches(local, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_NOT_CONTAINED))
			end = give_up(w, s, "song_replaced", NULL, error);
		else
			end = disk_failed(s, "disk_error", local);
		goto out;
	}
	if (!axis_music_fix_point(w->self, "swapped", error))
		goto out;
	if (!synced) {
		end = disk_failed(s, "flush_failed", NULL);
		goto out;
	}
	{
		const gboolean old_ok = note_after(s->old_fd, &old, 2);
		const gboolean new_ok = note_after(s->new_fd, &new, 1);

		/* (Where one is not as it was, its time is left as noted before, and
		 * the look below finds the difference.) */
		s->swapped_ctime = old_ok ? old.ctime : 0;
		s->placed_ctime = new_ok ? new.ctime : 0;
	}
	if (!record(w, w->conn, s, AXIS_MUSIC_FIX_STEP_EXCHANGED, error) || !axis_music_fix_point(w->self, "exchanged", error))
		goto out;

	/* 7, and 8 with the last look just before the leases are given back. */
	if (!look_after(w, s, &old, &new, &end, error))
		goto out;
	end = AXIS_MUSIC_FIX_END_FAILED;
	if (!axis_music_fix_point(w->self, "looked", error))
		goto out;
	if (!look_after(w, s, &old, &new, &end, error))
		goto out;
	end = AXIS_MUSIC_FIX_END_FAILED;
	close_files(s);
	if (!record(w, w->conn, s, AXIS_MUSIC_FIX_STEP_PLACED, error) || !axis_music_fix_point(w->self, "placed", error))
		goto out;

	/* 9. */
	end = make_record(w, s, TRUE, FALSE, TRUE, error);
	if (end == AXIS_MUSIC_FIX_END_AGAIN)
		end = axis_music_fix_song_recover(w, s, error);
	else if (end == AXIS_MUSIC_FIX_END_WRITTEN && !axis_music_fix_point(w->self, "done", error))
		end = AXIS_MUSIC_FIX_END_FAILED;

out:
	close_files(s);
	return end;
}

/* ── The album's end ────────────────────────────────────────────── */

AxisMusicFixEnd
axis_music_fix_song_settle(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	GError            **error
){
	g_autoptr(GError) local = NULL;
	AxisMusicFixEnd end = AXIS_MUSIC_FIX_END_FAILED;
	gboolean database = FALSE;
	guint i;

	if (s->step == AXIS_MUSIC_FIX_STEP_NONE || s->step == AXIS_MUSIC_FIX_STEP_GIVEN_UP ||
	    s->step == AXIS_MUSIC_FIX_STEP_STUCK || s->step == AXIS_MUSIC_FIX_STEP_SETTLED)
		return s->step == AXIS_MUSIC_FIX_STEP_STUCK ? AXIS_MUSIC_FIX_END_STUCK : AXIS_MUSIC_FIX_END_WRITTEN;
	for (i = 0; i < 3; i++) {
		Names names;

		if (!look_names(w, s, &names, &database, &local)) {
			if (!database)
				return disk_failed(s, "disk_error", local);
			g_propagate_error(error, g_steal_pointer(&local));
			return AXIS_MUSIC_FIX_END_FAILED;
		}
		if (s->step == AXIS_MUSIC_FIX_STEP_UNDONE) {
			/* Its original has the song's name again. */
			if (names.temp == ORIGINAL && names.song != ORIGINAL)
				return stuck(w, s, "song_replaced", error);
			if (names.temp == ORIGINAL && !drop_old_temp(w, s, FALSE, &end, error))
				return end;
			return AXIS_MUSIC_FIX_END_WRITTEN;
		}
		if (names.temp != ORIGINAL || names.recycled != ORIGINAL || s->swapped_ctime == 0 ||
		    ns_of(names.temp_st.st_ctim) != s->swapped_ctime) {
			/* Not as the exchange left it: its files are read whole. */
			end = axis_music_fix_song_recover(w, s, error);
			if (end != AXIS_MUSIC_FIX_END_WRITTEN || s->step == AXIS_MUSIC_FIX_STEP_SETTLED)
				return end;
			continue;
		}
		if (!record(w, w->conn, s, AXIS_MUSIC_FIX_STEP_SETTLING, error) ||
		    !axis_music_fix_point(w->self, "settling", error))
			return AXIS_MUSIC_FIX_END_FAILED;
		if (!drop_old_temp(w, s, TRUE, &end, error))
			return end;
		if (!axis_music_fix_point(w->self, "unlinked", error))
			return AXIS_MUSIC_FIX_END_FAILED;
		if (!axis_volume_write_flush_dir(w->guard, s->dir))
			return disk_failed(s, "flush_failed", NULL);
		if (!look_recycled(w, s, &names, &database, &local) || names.recycled != ORIGINAL) {
			if (!database)
				return disk_failed(s, "disk_error", local);
			g_propagate_error(error, g_steal_pointer(&local));
			return AXIS_MUSIC_FIX_END_FAILED;
		}
		s->settled_ctime = ns_of(names.recycled_st.st_ctim);
		return record(w, w->conn, s, AXIS_MUSIC_FIX_STEP_SETTLED, error) ? AXIS_MUSIC_FIX_END_WRITTEN :
			AXIS_MUSIC_FIX_END_FAILED;
	}
	return stuck(w, s, "names_changed", error);
}

/* ── The original released ──────────────────────────────────────── */

/* What the song's place in the recycle folder holds, by its recorded name
 * alone. */
static gboolean
look_kept(
	AxisMusicFixWriter  *w,
	AxisMusicFixSong    *s,
	Holds               *holds,
	struct stat         *st,
	GError             **error
){
	g_autofree gchar *name = recycle_name(s);
	g_autoptr(GError) local = NULL;
	gboolean ok;
	gint dir;

	*holds = NOTHING;
	memset(st, 0, sizeof(*st));
	if (name == NULL)
		return TRUE;
	dir = open_recycle(w, s, &local);
	if (dir < 0 && local == NULL)
		return TRUE;
	if (dir < 0) {
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	ok = look(s, dir, name, holds, st, error);
	close(dir);
	return ok;
}

static gboolean
read_whole(
	gint     fd,
	gint64   at,
	guint8  *piece,
	gsize    length
){
	while (length > 0) {
		const gssize n = pread(fd, piece, length, (off_t)at);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return FALSE;
		piece += n;
		at += n;
		length -= (gsize)n;
	}
	return TRUE;
}

/* AxisMusicTagReadAt. */
static gboolean
read_at(
	gpointer  data,
	guint64   offset,
	guint8   *buffer,
	gsize     length
){
	return read_whole(*(const gint *)data, (gint64)offset, buffer, length);
}

/* Where the audio of the file @fd of @size bytes ends: before an ID3v1 tag, and
 * before an APEv2 tag, with its header where it says that it has one.  Any
 * tagger may add, change or remove these. */
static gboolean
audio_end(
	gint    fd,
	gint64  size,
	gint64 *end
){
	guint8 tail[128];
	guint8 foot[32];
	gint64 tag;

	*end = size;
	if (size >= (gint64)sizeof(tail)) {
		if (!read_whole(fd, size - (gint64)sizeof(tail), tail, sizeof(tail)))
			return FALSE;
		if (memcmp(tail, "TAG", 3) == 0)
			*end -= (gint64)sizeof(tail);
	}
	if (*end < (gint64)sizeof(foot))
		return TRUE;
	if (!read_whole(fd, *end - (gint64)sizeof(foot), foot, sizeof(foot)))
		return FALSE;
	if (memcmp(foot, "APETAGEX", 8) != 0)
		return TRUE;
	/* (Its items and this footer; the header is not counted.) */
	tag = (gint64)((guint32)foot[12] | (guint32)foot[13] << 8 | (guint32)foot[14] << 16 | (guint32)foot[15] << 24);
	if ((foot[23] & 0x80) != 0)
		tag += (gint64)sizeof(foot);
	if (tag >= (gint64)sizeof(foot) && tag <= *end)
		*end -= tag;
	return TRUE;
}

/* Whether the lengths in the body @p of a FLAC file's picture block, of @n
 * bytes, fill the block. */
static gboolean
picture_whole(
	const guint8 *p,
	gsize         n
){
	gsize at = 4;
	guint i;

	/* (Its type; its MIME type and its description, each after its length; four
	 * numbers; the picture, after its length.) */
	for (i = 0; i < 3; i++) {
		gsize length;

		if (i == 2)
			at += 16;
		if (at > n || n - at < 4)
			return FALSE;
		length = (gsize)p[at] << 24 | (gsize)p[at + 1] << 16 | (gsize)p[at + 2] << 8 | (gsize)p[at + 3];
		at += 4;
		if (length > n - at)
			return FALSE;
		at += length;
	}
	return at == n;
}

/* Whether a player gets over the blocks of the FLAC file @song to its audio as
 * it does over those of @original: STREAMINFO, which says how the audio is
 * read, and every other block that no tagger writes, is one of the original's,
 * byte for byte.  (The reader found the blocks to lead to the audio, and
 * STREAMINFO to be the first.) */
static gboolean
same_blocks(
	const AxisMusicTagFile *original,
	const AxisMusicTagFile *song
){
	guint i;
	guint k;

	for (i = 0; i < song->blocks->len; i++) {
		const AxisMusicTagItem *b = &g_array_index(song->blocks, AxisMusicTagItem, i);

		/* (Padding, the comments, a picture: a tagger's, and well formed.) */
		if (b->type == 1 || b->type == 4 || (b->type == 6 && picture_whole(song->region + b->offset + 4, b->length - 4)))
			continue;
		for (k = 0; k < original->blocks->len; k++) {
			const AxisMusicTagItem *o = &g_array_index(original->blocks, AxisMusicTagItem, k);

			/* (Past the first byte, which says which block is the last.) */
			if (o->type == b->type && o->length == b->length && memcmp(original->region + o->offset + 1,
			    song->region + b->offset + 1, b->length - 1) == 0)
				break;
		}
		if (k == original->blocks->len)
			return FALSE;
	}
	return TRUE;
}

/* Whether a player that knows nothing of the tag at the start of the MP3 @fd
 * but its header comes to @audio: there is none, or one ID3v2 tag that ends
 * there.  (Of a tag that Axis's reader refuses, such as an ID3v2.2 one.) */
static Proof
tag_ends_at(
	gint   fd,
	gint64 audio
){
	guint8 h[10];
	gint64 end;

	if (audio == 0)
		return PROOF_SAME;
	if (audio < (gint64)sizeof(h))
		return PROOF_DIFFERS;
	if (!read_whole(fd, 0, h, sizeof(h)))
		return PROOF_UNREADABLE;
	if (memcmp(h, "ID3", 3) != 0 || h[3] < 2 || h[3] > 4 || h[4] == 0xff || ((h[6] | h[7] | h[8] | h[9]) & 0x80) != 0)
		return PROOF_DIFFERS;
	end = 10 + ((gint64)h[6] << 21 | (gint64)h[7] << 14 | (gint64)h[8] << 7 | (gint64)h[9]);
	if (h[3] == 4 && (h[5] & 0x10) != 0)
		end += 10;
	return end == audio ? PROOF_SAME : PROOF_DIFFERS;
}

/* Whether the song @fd of @size bytes is the original @old, of @old_size, with
 * other tags, and plays as it does: PROOF_SAME.  Two things are asked, and what cannot be shown
 * by a comparison with the original is not taken for granted:
 *
 *  - its audio is the original's, every byte of it.  Where the original's
 *    begins is what Axis's reader says, as at the write, and it ends where the
 *    tags at the end of the file begin;
 *  - and a player comes to that audio: tag_ends_at(), same_blocks(). */
static Proof
same_audio(
	AxisMusicFixWriter *w,
	gint                fd,
	gint64              size,
	gint                old,
	gint64              old_size
){
	g_autoptr(AxisMusicTagFile) original = NULL;
	g_autoptr(AxisMusicTagFile) song = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *not = NULL;
	g_autofree guint8 *a = g_malloc(PIECE);
	g_autofree guint8 *b = g_malloc(PIECE);
	AxisMusicTagRefusal refusal = AXIS_MUSIC_TAG_REFUSAL_NONE;
	gint64 end = size;
	gint64 old_end = old_size;
	gint64 length;
	gint64 at;

	original = axis_music_tag_file_read_full(read_at, &old, (guint64)old_size, &refusal, &why);
	if (original == NULL)
		return PROOF_UNREADABLE;
	if (!audio_end(fd, size, &end) || !audio_end(old, old_size, &old_end))
		return PROOF_UNREADABLE;
	length = old_end - (gint64)original->audio;
	if (length <= 0 || end < length)
		return PROOF_DIFFERS;
	song = axis_music_tag_file_read_full(read_at, &fd, (guint64)size, &refusal, &not);
	if (song != NULL ? song->kind != original->kind || (gint64)song->audio != end - length :
	    original->kind == AXIS_MUSIC_TAG_FLAC)
		return PROOF_DIFFERS;
	if (song == NULL) {
		const Proof start = tag_ends_at(fd, end - length);

		if (start != PROOF_SAME)
			return start;
	} else if (song->kind == AXIS_MUSIC_TAG_FLAC && !same_blocks(original, song)) {
		return PROOF_DIFFERS;
	}
	for (at = 0; at < length; at += PIECE) {
		const gsize n = (gsize)MIN((gint64)PIECE, length - at);

		if (!axis_volume_lease_held(fd) || !axis_volume_lease_held(old))
			return PROOF_BROKEN;
		if (!read_whole(fd, end - length + at, a, n) || !read_whole(old, (gint64)original->audio + at, b, n))
			return PROOF_UNREADABLE;
		if (memcmp(a, b, n) != 0)
			return PROOF_DIFFERS;
	}
	(void)axis_music_fix_point(w->self, "compared", NULL);
	return PROOF_SAME;
}

/* Reads the file under the song's name whole, which @song and @st are: Axis's
 * own, or one with the original's audio.  Otherwise the song's @held says why
 * not. */
static AxisMusicFixEnd
look_stands(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	Holds               song,
	const struct stat  *found
){
	AxisMusicFixEnd end = AXIS_MUSIC_FIX_END_FAILED;
	const guint64 ino = (guint64)found->st_ino;
	g_auto(GStrv) parts = NULL;
	struct stat st;
	Proof proof;
	Seen seen = { 0, 0, 0, 0 };
	Seen old_seen = { 0, 0, 0, 0 };
	gint fd;
	gint old;

	s->stands = FALSE;
	fd = lease(w, s, s->parts, ino, &st, &end);
	if (fd < 0)
		return end;
	if (song == WRITTEN) {
		proof = prove(w, fd, s->written_size, s->written_sum, "written", &seen);
		if (proof != PROOF_DIFFERS)
			goto out;
		/* (Its times say that nobody wrote into it: its disk, or the memory,
		 * changed it.) */
		if (ns_of(st.st_mtim) == s->written_mtime && s->placed_ctime != 0 && ns_of(st.st_ctim) <= s->placed_ctime) {
			axis_volume_lease_close(fd);
			s->held = "song_damaged";
			return AXIS_MUSIC_FIX_END_WRITTEN;
		}
	}
	seen.size = (gint64)st.st_size;
	seen.mtime = ns_of(st.st_mtim);
	seen.ctime = ns_of(st.st_ctim);
	seen.names = st.st_nlink;
	parts = recycle_parts(s);
	old = parts != NULL ? lease(w, s, parts, s->inode, &st, &end) : -1;
	if (old < 0) {
		axis_volume_lease_close(fd);
		return parts != NULL ? end : wait_for(s, "names_changed");
	}
	proof = prove(w, old, s->source_size, s->source_sum, "original", &old_seen);
	if (proof == PROOF_DIFFERS) {
		axis_volume_lease_close(old);
		axis_volume_lease_close(fd);
		s->held = "original_changed";
		return AXIS_MUSIC_FIX_END_WRITTEN;
	}
	if (proof == PROOF_SAME)
		proof = same_audio(w, fd, seen.size, old, s->source_size);
	if (proof == PROOF_SAME && (!unchanged(old, &old_seen) || !unchanged(fd, &seen)))
		proof = PROOF_BROKEN;
	axis_volume_lease_close(old);

out:
	axis_volume_lease_close(fd);
	if (proof == PROOF_BROKEN)
		return wait_for(s, "kept_open");
	if (proof != PROOF_SAME) {
		s->held = proof == PROOF_UNREADABLE ? "read_error" : "song_changed";
		return AXIS_MUSIC_FIX_END_WRITTEN;
	}
	s->stands = TRUE;
	s->stood_inode = ino;
	s->stood = seen;
	return AXIS_MUSIC_FIX_END_WRITTEN;
}

/* The original @st is as Axis left it, or, where its times or a restart of the
 * system leave a doubt, proven by its bytes.  Otherwise @held says so. */
static AxisMusicFixEnd
look_original(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	const struct stat  *found
){
	AxisMusicFixEnd end = AXIS_MUSIC_FIX_END_FAILED;
	g_auto(GStrv) parts = NULL;
	struct stat st;
	Proof proof;
	gint fd;

	if (!rebooted(w, s) && s->settled_ctime != 0 && ns_of(found->st_ctim) == s->settled_ctime &&
	    (gint64)found->st_size == s->source_size)
		return AXIS_MUSIC_FIX_END_WRITTEN;
	parts = recycle_parts(s);
	fd = parts != NULL ? lease(w, s, parts, s->inode, &st, &end) : -1;
	if (fd < 0)
		return parts != NULL ? end : wait_for(s, "names_changed");
	proof = prove(w, fd, s->source_size, s->source_sum, "original", NULL);
	axis_volume_lease_close(fd);
	if (proof == PROOF_BROKEN)
		return wait_for(s, "kept_open");
	if (proof != PROOF_SAME)
		s->held = proof == PROOF_UNREADABLE ? "read_error" : "original_changed";
	return AXIS_MUSIC_FIX_END_WRITTEN;
}

/* The temporary name of the original, that a power cut brought back beside
 * another program's file under the song's name, goes, once the original is
 * proven. */
static AxisMusicFixEnd
drop_beside_other(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	GError            **error
){
	AxisMusicFixEnd end = AXIS_MUSIC_FIX_END_FAILED;
	struct stat st;
	gboolean gone = FALSE;
	Proof proof;
	const gint fd = lease(w, s, s->temp_parts, s->inode, &st, &end);

	if (fd < 0)
		return end;
	proof = prove(w, fd, s->source_size, s->source_sum, "original", NULL);
	if (proof == PROOF_SAME)
		gone = drop_old_temp(w, s, TRUE, &end, error);
	axis_volume_lease_close(fd);
	if (proof == PROOF_BROKEN)
		return wait_for(s, "kept_open");
	if (proof != PROOF_SAME) {
		s->held = proof == PROOF_UNREADABLE ? "read_error" : "original_changed";
		return AXIS_MUSIC_FIX_END_WRITTEN;
	}
	return gone ? AXIS_MUSIC_FIX_END_WRITTEN : end;
}

/* The song's folder, for a look.  One that is not there holds its songs'
 * originals, and says nothing against the disk. */
static gboolean
look_folder(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	AxisMusicFixEnd    *end
){
	g_autoptr(GError) local = NULL;

	if (open_folder(w, s, &local))
		return TRUE;
	if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
		s->held = "song_gone";
		*end = AXIS_MUSIC_FIX_END_WRITTEN;
	} else {
		*end = disk_failed(s, "disk_error", local);
	}
	return FALSE;
}

/* What of the song's name alone keeps its original; %NULL: its file is to be
 * read. */
static const gchar *
name_holds(
	const AxisMusicFixSong *s,
	Holds                   song,
	const struct stat      *st
){
	/* (The original may then be the only copy of the song.) */
	if (song == NOTHING)
		return "song_gone";
	/* Until the index knows a file that another program saved, nothing says that
	 * it is the song. */
	if (song == OTHER && (!S_ISREG(st->st_mode) || (guint64)st->st_ino != s->indexed))
		return "song_unknown";
	return NULL;
}

/* What the later look of axis_music_fix_song_still() compares. */
static void
note_kept(
	AxisMusicFixSong  *s,
	Holds              kept,
	const struct stat *st
){
	s->kept_ctime = kept == ORIGINAL ? ns_of(st->st_ctim) : 0;
}

AxisMusicFixEnd
axis_music_fix_song_release(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	GError            **error
){
	AxisMusicFixEnd end = AXIS_MUSIC_FIX_END_WRITTEN;
	guint i;

	s->held = s->elsewhere ? "song_elsewhere" : NULL;
	s->stands = FALSE;
	if (s->held != NULL || !look_folder(w, s, &end))
		return end;
	for (i = 0; i < 4; i++) {
		g_autoptr(GError) local = NULL;
		gboolean database = FALSE;
		gboolean gone;
		Names names;

		if (!look_names(w, s, &names, &database, &local)) {
			if (!database)
				return disk_failed(s, "disk_error", local);
			g_propagate_error(error, g_steal_pointer(&local));
			return AXIS_MUSIC_FIX_END_FAILED;
		}
		gone = names.recycled != ORIGINAL;
		/* (Somebody took it away: there is nothing to hold, whatever the song's
		 * name has.  The cleanup says so in its row.) */
		if (names.recycled == NOTHING && names.song != ORIGINAL && names.temp != ORIGINAL) {
			s->held = NULL;
			s->stands = FALSE;
			return AXIS_MUSIC_FIX_END_WRITTEN;
		}
		s->held = name_holds(s, names.song, &names.song_st);
		if (s->held != NULL)
			return AXIS_MUSIC_FIX_END_WRITTEN;
		if (names.song == OTHER || s->step == AXIS_MUSIC_FIX_STEP_STUCK) {
			/* Another program saved the song anew, or a later run wrote it; or
			 * Axis left its names for a person, and a later run wrote the album
			 * whole. */
			if (names.song == ORIGINAL || gone) {
				s->held = names.song == ORIGINAL || names.temp == ORIGINAL ? "names_changed" : "original_changed";
				return AXIS_MUSIC_FIX_END_WRITTEN;
			}
			if (names.song == OTHER && names.temp == ORIGINAL) {
				end = drop_beside_other(w, s, error);
				if (end != AXIS_MUSIC_FIX_END_WRITTEN || s->held != NULL)
					return end;
				/* (The removal of its second name changed its change time.) */
				if (!look_names(w, s, &names, &database, &local))
					return disk_failed(s, "disk_error", local);
			}
			end = look_original(w, s, &names.recycled_st);
			if (end != AXIS_MUSIC_FIX_END_WRITTEN || s->held != NULL)
				return end;
			note_kept(s, names.recycled, &names.recycled_st);
			return look_stands(w, s, names.song, &names.song_st);
		}
		if (s->step == AXIS_MUSIC_FIX_STEP_SETTLED && names.song == WRITTEN && names.temp == NOTHING && !rebooted(w, s)) {
			if (s->settled_ctime != 0 && ns_of(names.recycled_st.st_ctim) == s->settled_ctime &&
			    (gint64)names.recycled_st.st_size == s->source_size) {
				note_kept(s, names.recycled, &names.recycled_st);
				/* (The recovery read it whole just now.) */
				return s->stands ? AXIS_MUSIC_FIX_END_WRITTEN : look_stands(w, s, WRITTEN, &names.song_st);
			}
		}
		/* Not as it was left: the crash tables, which read both files whole. */
		end = axis_music_fix_song_recover(w, s, error);
		if (end == AXIS_MUSIC_FIX_END_WRITTEN && s->held == NULL && s->step != AXIS_MUSIC_FIX_STEP_SETTLED)
			end = axis_music_fix_song_settle(w, s, error);
		if (end != AXIS_MUSIC_FIX_END_WRITTEN || s->held != NULL)
			return end;
	}
	s->held = "names_changed";
	return end;
}

gchar *
axis_music_fix_song_place(const AxisMusicFixSong *s)
{
	GString *out = g_string_new(NULL);

	axis_library_name_encode(out, s->folder, strlen(s->folder));
	if (out->len > 0)
		g_string_append_c(out, '/');
	axis_library_name_encode(out, s->name, strlen(s->name));
	return g_string_free(out, FALSE);
}

gboolean
axis_music_fix_original_there(
	AxisVolumeGuard  *guard,
	const gchar      *stored,
	gboolean         *there
){
	g_autoptr(GString) bytes = NULL;
	g_autofree gchar *folder = NULL;
	g_autoptr(GError) local = NULL;
	const gchar *slash;
	struct stat st;
	gint dir;
	gint err;

	*there = TRUE;
	if (stored == NULL || !axis_library_name_decode(stored, &bytes) || memchr(bytes->str, '\0', bytes->len) != NULL ||
	    (slash = strrchr(bytes->str, '/')) == NULL)
		return FALSE;
	folder = g_strndup(bytes->str, (gsize)(slash - bytes->str));
	dir = axis_volume_guard_open_dir(guard, folder, &local);
	/* (It asked whether the disk is there before it said that the folder is
	 * not.) */
	if (dir < 0) {
		*there = FALSE;
		return g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
	}
	err = fstatat(dir, slash + 1, &st, AT_SYMLINK_NOFOLLOW) == 0 ? 0 : errno;
	close(dir);
	*there = err != ENOENT;
	return *there || axis_volume_guard_check(guard, NULL);
}

gboolean
axis_music_fix_song_still(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s
){
	Holds kept = NOTHING;
	struct stat st;

	/* (One whose original is gone has nothing to lose, as long as it is.) */
	if (!s->stands)
		return look_kept(w, s, &kept, &st, NULL) && kept != ORIGINAL;
	return fstatat(s->dir, s->name, &st, AT_SYMLINK_NOFOLLOW) == 0 && (guint64)st.st_ino == s->stood_inode &&
		(gint64)st.st_size == s->stood.size && ns_of(st.st_mtim) == s->stood.mtime && ns_of(st.st_ctim) == s->stood.ctime &&
		look_kept(w, s, &kept, &st, NULL) && (kept == ORIGINAL ? ns_of(st.st_ctim) : 0) == s->kept_ctime;
}

GPtrArray *
axis_music_fix_originals_load(
	AxisMusicFixWriter  *w,
	gint64               album,
	GError             **error
){
	g_autoptr(GPtrArray) songs = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_fix_song_free);
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = int_text(album);
	const gchar *params[1] = { id };
	guint i;

	if (!axis_db_conn_exec(w->conn, "SELECT o.recycle_id, coalesce(o.library_file_id, 0), coalesce(r.id, 0), r.rel_path,"
	        " coalesce(l.rel_path, o.rel_path), o.audio, o.inode, o.temp_inode, o.temp_name, o.source_sum, o.source_size,"
	        " o.settled_ctime_ns, o.written_sum, o.written_size, o.written_mtime_ns, o.placed_ctime_ns, o.step_boot,"
	        " o.proof_boot, c.recycle_path, l.inode, r.volume_id = c.volume_id, o.reason IS NOT NULL FROM music_tag_original o JOIN import_recycle c"
	        " ON c.id = o.recycle_id LEFT JOIN library_file l ON l.id = o.library_file_id LEFT JOIN library_root r"
	        " ON r.id = coalesce(l.root_id, o.root_id) WHERE o.album_id = $1::bigint AND c.state = 'kept'"
	        " AND c.remove_after IS NULL ORDER BY o.reason IS NULL, o.rel_path,"
	        " o.recycle_id", 1, params, &rows, error))
		return NULL;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisMusicFixSong *s = g_new0(AxisMusicFixSong, 1);

		s->dir = s->old_fd = s->new_fd = -1;
		g_ptr_array_add(songs, s);
		s->step = AXIS_MUSIC_FIX_STEP_SETTLED;
		s->recycle_id = row_int(rows, i, 0);
		s->library_file = row_int(rows, i, 1);
		s->root = row_int(rows, i, 2);
		s->root_path = g_strdup(axis_db_result_get_text(rows, i, 3));
		s->rel_path = g_strdup(axis_db_result_get_text(rows, i, 4));
		s->kind = g_strcmp0(axis_db_result_get_text(rows, i, 5), "flac") == 0 ? AXIS_MUSIC_TAG_FLAC : AXIS_MUSIC_TAG_MP3;
		s->inode = (guint64)row_int(rows, i, 6);
		s->temp_inode = (guint64)row_int(rows, i, 7);
		s->temp_name = g_strdup(axis_db_result_get_text(rows, i, 8));
		s->source_sum = g_strdup(axis_db_result_get_text(rows, i, 9));
		s->source_size = row_int(rows, i, 10);
		s->settled_ctime = row_int(rows, i, 11);
		s->written_sum = g_strdup(axis_db_result_get_text(rows, i, 12));
		s->written_size = row_int(rows, i, 13);
		s->written_mtime = row_int(rows, i, 14);
		s->placed_ctime = row_int(rows, i, 15);
		s->step_boot = g_strdup(axis_db_result_get_text(rows, i, 16));
		s->proof_boot = g_strdup(axis_db_result_get_text(rows, i, 17));
		s->recycle_path = g_strdup(axis_db_result_get_text(rows, i, 18));
		s->indexed = (guint64)row_int(rows, i, 19);
		s->held_before = row_bool(rows, i, 21);
		/* (On another disk than this writer has, or in a library folder that is
		 * no more, it is not looked at.) */
		if (s->root_path == NULL || !row_bool(rows, i, 20))
			s->held = "song_elsewhere";
		else if (!split(s))
			s->held = "names_changed";
	}
	return g_steal_pointer(&songs);
}

AxisMusicFixEnd
axis_music_fix_original_look(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	GError            **error
){
	g_autoptr(GError) local = NULL;
	AxisMusicFixEnd end = AXIS_MUSIC_FIX_END_WRITTEN;
	Holds song = NOTHING;
	Holds kept = NOTHING;
	struct stat song_st;
	struct stat kept_st;

	(void)error;
	if (s->held != NULL)
		return AXIS_MUSIC_FIX_END_WRITTEN;
	if (!look_kept(w, s, &kept, &kept_st, &local))
		return disk_failed(s, "disk_error", local);
	note_kept(s, kept, &kept_st);
	/* (A person took it away: the cleanup says so in its row.) */
	if (kept != ORIGINAL)
		return AXIS_MUSIC_FIX_END_WRITTEN;
	if (!look_folder(w, s, &end))
		return end;
	if (!look(s, s->dir, s->name, &song, &song_st, &local))
		return disk_failed(s, "disk_error", local);
	if (song == ORIGINAL)
		s->held = "names_changed";
	else
		s->held = name_holds(s, song, &song_st);
	if (s->held != NULL)
		return AXIS_MUSIC_FIX_END_WRITTEN;
	end = look_original(w, s, &kept_st);
	if (end != AXIS_MUSIC_FIX_END_WRITTEN || s->held != NULL)
		return end;
	return look_stands(w, s, song, &song_st);
}

/* ── The original put back ──────────────────────────────────────── */

/* It stays Axis's file, for the reason @code. */
static AxisMusicFixEnd
stays(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	const gchar        *code,
	GError            **error
){
	close_files(s);
	say(s, code, NULL);
	s->back = FALSE;
	return record(w, w->conn, s, s->settled_ctime != 0 ? AXIS_MUSIC_FIX_STEP_SETTLED : AXIS_MUSIC_FIX_STEP_DONE, error) ?
		AXIS_MUSIC_FIX_END_WRITTEN : AXIS_MUSIC_FIX_END_FAILED;
}

/* Both files by their leases, each read whole: the one under the song's name
 * and the one in the recycle folder.  @undone: the original has the song's
 * name. */
static gboolean
prove_both(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	gboolean            undone,
	Proof              *old_file,
	Proof              *new_file,
	Seen               *old,
	Seen               *new,
	struct stat        *new_st,
	AxisMusicFixEnd    *end
){
	g_auto(GStrv) parts = recycle_parts(s);
	struct stat st;

	if (parts == NULL) {
		*end = wait_for(s, "names_changed");
		return FALSE;
	}
	s->old_fd = lease(w, s, undone ? s->parts : parts, s->inode, &st, end);
	if (s->old_fd < 0)
		return FALSE;
	s->new_fd = lease(w, s, undone ? parts : s->parts, s->temp_inode, new_st, end);
	if (s->new_fd < 0)
		return FALSE;
	*old_file = prove(w, s->old_fd, s->source_size, s->source_sum, "original", old);
	*new_file = prove(w, s->new_fd, s->written_size, s->written_sum, "written", new);
	if (*old_file == PROOF_BROKEN || *new_file == PROOF_BROKEN) {
		*end = wait_for(s, "kept_open");
		return FALSE;
	}
	return TRUE;
}

/* Whether the original can take its song's place: both files, by their leases,
 * are the ones that Axis knows, byte for byte.  When not, and it is not for
 * later (*@end), *@code says why. */
static gboolean
prove_undo(
	AxisMusicFixWriter  *w,
	AxisMusicFixSong    *s,
	Proof               *new_file,
	Seen                *old,
	Seen                *new,
	const gchar        **code,
	AxisMusicFixEnd     *end,
	GError             **error
){
	g_autoptr(GError) local = NULL;
	Proof old_file = PROOF_SAME;
	struct stat new_st;
	gboolean database = FALSE;
	Names names;

	*code = NULL;
	*end = AXIS_MUSIC_FIX_END_FAILED;
	*new_file = PROOF_SAME;
	if (!look_names(w, s, &names, &database, &local)) {
		if (!database)
			*end = disk_failed(s, "disk_error", local);
		else
			g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	if (names.song != WRITTEN) {
		*code = "song_replaced";
		return FALSE;
	}
	if (names.recycled != ORIGINAL) {
		*code = "original_gone";
		return FALSE;
	}
	if (!prove_both(w, s, FALSE, &old_file, new_file, old, new, &new_st, end))
		return FALSE;
	/* Nothing is put over a song that a program changed, and nothing but the
	 * original takes its place. */
	if (old_file == PROOF_UNREADABLE || *new_file == PROOF_UNREADABLE)
		*code = "read_error";
	else if (*new_file != PROOF_SAME && !(old_file == PROOF_SAME && damaged(s, &new_st, s->placed_ctime, rebooted(w, s))))
		*code = "changed_since";
	else if (old_file != PROOF_SAME)
		*code = "original_changed";
	return *code == NULL;
}

AxisMusicFixEnd
axis_music_fix_song_undo_prove(
	AxisMusicFixWriter  *w,
	AxisMusicFixSong    *s,
	const gchar        **code,
	GError             **error
){
	AxisMusicFixEnd end = AXIS_MUSIC_FIX_END_FAILED;
	Proof new_file = PROOF_SAME;
	Seen old = { 0, 0, 0, 0 };
	Seen new = { 0, 0, 0, 0 };
	gboolean can;

	can = prove_undo(w, s, &new_file, &old, &new, code, &end, error);
	close_files(s);
	if (*code != NULL)
		say(s, *code, NULL);
	return can || *code != NULL ? AXIS_MUSIC_FIX_END_WRITTEN : end;
}

AxisMusicFixEnd
axis_music_fix_song_leave(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	const gchar        *code,
	GError            **error
){
	return stuck(w, s, code, error);
}

AxisMusicFixEnd
axis_music_fix_song_put_back(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	GError            **error
){
	AxisMusicFixEnd end = AXIS_MUSIC_FIX_END_FAILED;
	Proof new_file = PROOF_SAME;
	Seen old = { 0, 0, 0, 0 };
	Seen new = { 0, 0, 0, 0 };
	const gchar *code = NULL;

	if (!prove_undo(w, s, &new_file, &old, &new, &code, &end, error)) {
		close_files(s);
		return code != NULL ? stays(w, s, code, error) : end;
	}
	if (new_file != PROOF_SAME)
		say(s, "damaged", NULL);
	/* (Both were read whole now, whatever a restart of the system did.) */
	if (new_file == PROOF_SAME)
		set_text(&s->proof_boot, w->boot);
	s->back = TRUE;
	if (!record(w, w->conn, s, AXIS_MUSIC_FIX_STEP_UNDOING, error) || !axis_music_fix_point(w->self, "undoing", error))
		goto out;
	if (!unchanged(s->new_fd, &new) || !unchanged(s->old_fd, &old)) {
		end = stays(w, s, !axis_volume_lease_held(s->new_fd) || !axis_volume_lease_held(s->old_fd) ? "kept_open" :
			"changed_since", error);
		goto out;
	}
	if (!exchange_with_recycled(w, s, s->inode, s->temp_inode, &end, error))
		goto out;
	end = AXIS_MUSIC_FIX_END_FAILED;
	if (!axis_music_fix_point(w->self, "undone-exchanged", error))
		goto out;
	/* A program opened the song while it was Axis's file, or emptied it: it
	 * gets it. */
	if (!note_after(s->new_fd, &new, new.names)) {
		if (exchange_with_recycled(w, s, s->temp_inode, s->inode, &end, error))
			end = stays(w, s, "opened_during", error);
		goto out;
	}
	end = make_record(w, s, FALSE, FALSE, note_after(s->old_fd, &old, old.names), error);
	/* (Replaced by a program a moment after.) */
	if (end == AXIS_MUSIC_FIX_END_AGAIN)
		end = stuck(w, s, "song_replaced", error);

out:
	close_files(s);
	return end;
}

/* The original, whose bytes are not those that Axis noted, lost them with the
 * power: a program's write would have given it another modification time. */
static gboolean
lost_bytes(
	const AxisMusicFixWriter *w,
	const AxisMusicFixSong   *s,
	const struct stat        *st
){
	return rebooted(w, s) && ns_of(st->st_mtim) == s->source_mtime;
}

/* An undo that was cut short: before its exchange, or after it. */
static AxisMusicFixEnd
recover_undoing(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	GError            **error
){
	g_autoptr(GError) local = NULL;
	AxisMusicFixEnd end = AXIS_MUSIC_FIX_END_FAILED;
	Proof old_file = PROOF_SAME;
	Proof new_file = PROOF_SAME;
	Seen old = { 0, 0, 0, 0 };
	Seen new = { 0, 0, 0, 0 };
	struct stat new_st;
	struct stat old_st = { 0 };
	gboolean database = FALSE;
	Names names;

	if (!look_names(w, s, &names, &database, &local)) {
		if (!database)
			return disk_failed(s, "disk_error", local);
		g_propagate_error(error, g_steal_pointer(&local));
		return AXIS_MUSIC_FIX_END_FAILED;
	}
	if (names.song == WRITTEN && names.recycled == ORIGINAL)
		return axis_music_fix_song_put_back(w, s, error);
	if (names.song != ORIGINAL || names.recycled == ORIGINAL)
		return stuck(w, s, names.song == OTHER || names.song == NOTHING ? "song_replaced" : "names_changed", error);
	if (names.recycled == NOTHING) {
		/* (Somebody took Axis's file away: nothing can take the original's
		 * place, but whether it is whole is said.) */
		s->old_fd = lease(w, s, s->parts, s->inode, &old_st, &end);
		if (s->old_fd < 0)
			return end;
		old_file = prove(w, s->old_fd, s->source_size, s->source_sum, "original", &old);
		close_files(s);
		if (old_file == PROOF_BROKEN)
			return wait_for(s, "kept_open");
		if (old_file == PROOF_UNREADABLE)
			return stuck(w, s, "read_error", error);
		if (old_file == PROOF_DIFFERS)
			say(s, lost_bytes(w, s, &old_st) ? "original_damaged" : "written_since", NULL);
		end = make_record(w, s, FALSE, TRUE, old_file == PROOF_SAME, error);
		return end == AXIS_MUSIC_FIX_END_AGAIN ? stuck(w, s, "song_replaced", error) : end;
	}
	if (!prove_both(w, s, TRUE, &old_file, &new_file, &old, &new, &new_st, &end)) {
		close_files(s);
		return end;
	}
	if (old_file == PROOF_UNREADABLE || new_file == PROOF_UNREADABLE)
		end = stuck(w, s, "read_error", error);
	else if (new_file == PROOF_DIFFERS && old_file == PROOF_DIFFERS)
		end = stuck(w, s, "both_changed", error);
	/* (The undo's exchange came after the one that Axis noted: the original's
	 * change time is of the same one.) */
	else if (new_file == PROOF_DIFFERS &&
	         !damaged(s, &new_st, MAX(s->placed_ctime, old.ctime + ONE_EXCHANGE_NS), rebooted(w, s))) {
		/* A program wrote into Axis's file, which was the song when it opened
		 * it: that is the song. */
		if (exchange_with_recycled(w, s, s->temp_inode, s->inode, &end, error))
			end = stays(w, s, "opened_during", error);
	} else if (old_file == PROOF_DIFFERS && fstat(s->old_fd, &old_st) == 0 && lost_bytes(w, s, &old_st)) {
		/* The disk lost bytes of the original with the power, and Axis's file
		 * is the one good copy: it is the song again. */
		if (exchange_with_recycled(w, s, s->temp_inode, s->inode, &end, error))
			end = stays(w, s, "original_damaged", error);
	} else {
		/* (A program wrote into the original once it was the song: it is the
		 * song, and not the file that it was.) */
		if (old_file == PROOF_DIFFERS) {
			/* (Unless it is not that song any more: then Axis's file is the
			 * good copy, and has no end.) */
			const Proof same = same_audio(w, s->old_fd, old_st.st_size, s->new_fd, s->written_size);

			if (same == PROOF_BROKEN) {
				close_files(s);
				return wait_for(s, "kept_open");
			}
			s->keep_new = same != PROOF_SAME;
			say(s, "written_since", NULL);
		} else if (new_file == PROOF_DIFFERS) {
			say(s, "damaged", NULL);
		}
		end = make_record(w, s, FALSE, FALSE, old_file == PROOF_SAME, error);
		if (end == AXIS_MUSIC_FIX_END_AGAIN)
			end = stuck(w, s, "song_replaced", error);
	}
	close_files(s);
	return end;
}

const gchar *
axis_music_fix_song_undo_look(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s
){
	const gchar *code = NULL;
	Holds song = NOTHING;
	Holds kept = NOTHING;
	struct stat song_st;
	struct stat kept_st;

	if (s->root_path == NULL)
		code = "root_removed";
	else if (s->step != AXIS_MUSIC_FIX_STEP_SETTLED)
		code = "names_changed";
	else if (w->guard == NULL || !open_folder(w, s, NULL) || !look(s, s->dir, s->name, &song, &song_st, NULL) ||
	         !look_kept(w, s, &kept, &kept_st, NULL))
		code = "not_there_now";
	else if (song != WRITTEN || (gint64)song_st.st_size != s->written_size)
		code = "changed_since";
	else if (kept == NOTHING)
		code = "original_gone";
	else if (kept != ORIGINAL || (gint64)kept_st.st_size != s->source_size)
		code = "original_changed";
	if (code != NULL)
		say(s, code, NULL);
	return code;
}

/* The song's undo is to be made again.  Its original is held as before, and
 * the place in the recycle folder is no other file's. */
static gboolean
undo_again_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Record *r = data;
	AxisMusicFixSong *s = r->s;
	g_autofree gchar *id = int_text(s->recycle_id);
	g_autofree gchar *ino = int_text((gint64)s->temp_inode);
	const gchar *params[3] = { id, ino, s->recycle_path };

	s->back = TRUE;
	return axis_db_conn_exec(conn, "UPDATE import_recycle w SET state = 'gone', removed_at = coalesce(w.removed_at, now()), remove_after = NULL,"
			" note = 'Its disk lost the exchange of its names when the power went.' FROM import_recycle o"
			" WHERE o.id = $1::bigint AND w.volume_id = o.volume_id AND w.recycle_path = $3 AND w.inode = $2::bigint"
			" AND w.how = 'moved' AND w.state IN ('kept', 'changed')", 3, params, NULL, error) &&
		axis_db_conn_exec(conn, "UPDATE import_recycle SET state = 'kept', restored_at = NULL, remove_after = NULL"
			" WHERE id = $1::bigint", 1, params, NULL, error) &&
		record(r->w, conn, s, AXIS_MUSIC_FIX_STEP_UNDOING, error);
}

gboolean
axis_music_fix_song_undone_look(
	AxisMusicFixWriter *w,
	AxisMusicFixSong   *s,
	gboolean           *lost,
	GError            **error
){
	Record r = { w, s, FALSE, { 0 }, NULL, NULL, FALSE };
	Holds song = NOTHING;
	Holds kept = NOTHING;
	struct stat song_st;
	struct stat kept_st;

	*lost = FALSE;
	if (s->step != AXIS_MUSIC_FIX_STEP_UNDONE || !rebooted(w, s))
		return TRUE;
	if (!open_folder(w, s, NULL) || !look(s, s->dir, s->name, &song, &song_st, NULL) ||
	    !look_kept(w, s, &kept, &kept_st, NULL))
		return TRUE;
	if (song == WRITTEN && kept == ORIGINAL && s->recycle_id != 0) {
		*lost = TRUE;
		g_message("music: a disk lost the undo of a song when the power went; it is made again");
		return axis_db_conn_transact(w->conn, "taking up a song's undo again", undo_again_work, &r, error);
	}
	/* (Looked at once after each start: a file that is undone is read by
	 * nothing any more.) */
	set_text(&s->proof_boot, w->boot);
	return record(w, w->conn, s, s->step, error);
}

/* ── A disk that does not come back ─────────────────────────────── */

gboolean
axis_music_fix_songs_leave(
	AxisDbConn  *conn,
	gint64       tag_album,
	guint       *left,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *album = int_text(tag_album);
	const gchar *params[1] = { album };
	guint i;

	*left = 0;
	if (!axis_db_conn_exec(conn, "SELECT f.id, f.rel_path, f.temp_name, f.recycle_path, coalesce(r.rel_path, ''), f.step"
	        " FROM music_tag_file f LEFT JOIN library_root r ON r.id = f.root_id WHERE f.tag_album_id = $1::bigint"
	        " AND f.step IS NOT NULL AND f.step <> 'given_up' ORDER BY f.rel_path, f.id", 1, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		const gchar *step = axis_db_result_get_text(rows, i, 5);
		const gchar *stored = axis_db_result_get_text(rows, i, 1);
		const gchar *root = axis_db_result_get_text(rows, i, 4);
		const gchar *slash = strrchr(stored, '/');
		g_autofree gchar *place = root[0] != '\0' ? g_strconcat(root, "/", NULL) : g_strdup("");
		g_autofree gchar *shown = axis_library_name_display(stored);
		g_autofree gchar *folder = slash != NULL ? g_strndup(stored, (gsize)(slash - stored) + 1) : g_strdup("");
		g_autofree gchar *shown_folder = axis_library_name_display(folder);
		g_autofree gchar *recycled = axis_db_result_get_text(rows, i, 3) != NULL ?
			axis_library_name_display(axis_db_result_get_text(rows, i, 3)) : NULL;
		g_autofree gchar *said = NULL;
		const gchar *row[2] = { axis_db_result_get_text(rows, i, 0), NULL };

		/* (One that is undone may still have its temporary name.) */
		if (strcmp(step, "undone") != 0)
			++*left;
		if (strcmp(step, "settled") == 0 || strcmp(step, "stuck") == 0)
			continue;
		said = g_strdup_printf("%s: %s. Once it is there again, look at %s%s and at %s%s%s%s%s, which Axis left as they are.",
			strrchr(shown, '/') != NULL ? strrchr(shown, '/') + 1 : shown, axis_music_fix_file_reason_words("not_reached"), place, shown,
			place, shown_folder, axis_db_result_get_text(rows, i, 2), recycled != NULL ? ", and at " : "",
			recycled != NULL ? recycled : "");
		row[1] = said;
		if (!axis_db_conn_exec(conn, "UPDATE music_tag_file SET step = 'stuck', outcome = 'not_reached',"
		        " said = left($2, 2000) WHERE id = $1::bigint", 2, row, NULL, error))
			return FALSE;
	}
	return TRUE;
}

/* ── The media servers ──────────────────────────────────────────── */

void
axis_music_fix_tell(
	const AxisMusicFixWriter *w,
	GPtrArray                *songs
){
	g_autoptr(GHashTable) told = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autoptr(AxisVolumeInfo) info = axis_storage_get_volume(w->self->storage, w->volume);
	guint i;

	for (i = 0; info != NULL && i < songs->len; i++) {
		const AxisMusicFixSong *s = g_ptr_array_index(songs, i);
		g_autoptr(GError) local = NULL;
		gchar *folder;

		if (s->step == AXIS_MUSIC_FIX_STEP_NONE || s->folder == NULL)
			continue;
		folder = g_build_filename(info->path, s->folder, NULL);
		if (!g_hash_table_add(told, folder))
			continue;
		if (!axis_compat_notify_record(w->self->pool, w->self->settings, folder, AXIS_COMPAT_CHANGE_MODIFIED, &local))
			g_warning("music: the media servers could not be told which folder changed (they find it when they scan): %s",
				local != NULL ? local->message : "unknown");
	}
}

gboolean
axis_music_fix_notice_waits(
	const AxisMusicFixWriter  *w,
	const gchar               *folder,
	gboolean                  *waits,
	GError                   **error
){
	g_autoptr(AxisVolumeInfo) info = axis_storage_get_volume(w->self->storage, w->volume);
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *whole = info != NULL ? g_build_filename(info->path, folder, NULL) : NULL;
	g_autofree gchar *clean = whole != NULL ? axis_compat_path_normalize(whole, NULL) : NULL;
	g_autofree gchar *quiet = NULL;
	const gchar *params[2] = { clean, NULL };

	*waits = FALSE;
	if (clean == NULL)
		return TRUE;
	quiet = int_text(axis_settings_lookup(w->self->settings, AXIS_COMPAT_SETTING_NOTIFY_QUIET, NULL) != NULL ?
		axis_settings_get_duration(w->self->settings, AXIS_COMPAT_SETTING_NOTIFY_QUIET) : 30);
	params[1] = quiet;
	/* (A disc's folder has a notice of its own.  One that was dropped, or that
	 * no server is to have, ended.) */
	if (!axis_db_conn_exec(w->conn, "SELECT 1 FROM compat_notify WHERE (folder = $1 OR left(folder, length($1) + 1) = $1 || '/')"
	        " AND (state = 'pending' OR (state = 'sent' AND done_at > now() - $2::bigint * interval '1 second')) LIMIT 1", 2,
	        params, &row, error))
		return FALSE;
	*waits = axis_db_result_get_n_rows(row) > 0;
	return TRUE;
}
