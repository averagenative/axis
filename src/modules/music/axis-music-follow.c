/*
 * axis-music-follow.c - following an artist: the follow, Stop following, and
 * the job that reads the followed artists' albums again
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 5, design.md section 12.)  A follow is a row of
 * music_follow, made by a person for one artist and kept until a person ends
 * it.  It is not Lidarr's monitored flag: all it does is add albums, each
 * with its own switch on, that the artist's list at MusicBrainz shows after
 * the day of the follow, of the types the person chose.
 *
 *  - Nothing here, and no page of a follow, asks MusicBrainz: starting a
 *    follow stores a row and adds the albums a person ticked from the list
 *    that is stored; the work that needs MusicBrainz is the job
 *    (axis_music_run_refresh_follows()), in its background lane.
 *  - The job reads each follow about once a day, a day's share of them at
 *    each hourly run, the least recently read first.  What it asked in the
 *    last hour is the sum of music_follow.tried_requests of the follows tried
 *    in it, so that a restart keeps the share, and a read that needs more than
 *    the share leaves sends no more than it and stores nothing.
 *  - An album a person removed is in music_follow_skip (axis-music.c records
 *    it as the album goes), and no read adds it again.
 *  - Stop following ends the row; the albums it added stay.  The second
 *    way also removes those that have no file and no download under way.
 *    No file is touched by either.
 */

#include "modules/music/axis-music-private.h"

#include <string.h>

#include "jobs/axis-job-error.h"

#define FOLLOW_COLUMNS \
	"f.id, f.artist_id, ar.name, f.mode, f.types, f.profile_id, coalesce(p.name, ''), coalesce(f.root_id, 0)," \
	" f.since::text, f.by_user, coalesce(floor(extract(epoch FROM f.started_at) * 1000000), 0)::bigint," \
	" coalesce(floor(extract(epoch FROM f.read_at) * 1000000), 0)::bigint," \
	" coalesce(floor(extract(epoch FROM f.tried_at) * 1000000), 0)::bigint, f.failures, f.failed_why," \
	" (SELECT count(*) FROM music_album a WHERE a.follow_id = f.id)"

static gint64
int_of(
	AxisDbResult  *result,
	guint          row,
	guint          column
){
	gint64 value = 0;

	axis_db_result_get_int64(result, row, column, &value);
	return value;
}

static gchar *
text_of(
	AxisDbResult  *result,
	guint          row,
	guint          column
){
	return g_strdup(axis_db_result_get_text(result, row, column));
}

static gboolean
invalid(
	GError      **error,
	const gchar  *message
){
	g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_INVALID, message);
	return FALSE;
}

static const gchar *
user_of(const gchar *user)
{
	return user != NULL && user[0] != '\0' && strlen(user) <= 200 && g_utf8_validate(user, -1, NULL) ? user : NULL;
}

/* ── The types a follow takes ───────────────────────────────────── */

guint
axis_music_follow_default_types(void)
{
	guint types = 0;
	guint g;

	for (g = 0; g < AXIS_MUSIC_N_GROUPS; g++)
		if (axis_music_group_ticked((AxisMusicGroup)g))
			types |= 1u << g;
	return types;
}

gchar *
axis_music_follow_types_text(guint types)
{
	g_autoptr(GString) text = g_string_new(NULL);
	guint g;

	for (g = 0; g < AXIS_MUSIC_N_GROUPS; g++) {
		if ((types & (1u << g)) == 0)
			continue;
		if (text->len > 0)
			g_string_append(text, ", ");
		g_string_append(text, axis_music_group_label((AxisMusicGroup)g));
	}
	return g_string_free(g_steal_pointer(&text), FALSE);
}

/* ── A follow, read ─────────────────────────────────────────────── */

void
axis_music_follow_free(AxisMusicFollow *follow)
{
	if (follow == NULL)
		return;
	g_free(follow->artist_name);
	g_free(follow->profile_name);
	g_free(follow->since);
	g_free(follow->by_user);
	g_free(follow->failed_why);
	g_free(follow);
}

static AxisMusicFollow *
follow_at(
	AxisDbResult  *result,
	guint          row
){
	AxisMusicFollow *follow = g_new0(AxisMusicFollow, 1);

	follow->id = int_of(result, row, 0);
	follow->artist_id = int_of(result, row, 1);
	follow->artist_name = text_of(result, row, 2);
	follow->all = g_strcmp0(axis_db_result_get_text(result, row, 3), "all") == 0;
	follow->types = (guint)int_of(result, row, 4);
	follow->profile_id = int_of(result, row, 5);
	follow->profile_name = text_of(result, row, 6);
	follow->root_id = int_of(result, row, 7);
	follow->since = text_of(result, row, 8);
	follow->by_user = text_of(result, row, 9);
	follow->started_us = int_of(result, row, 10);
	follow->read_us = int_of(result, row, 11);
	follow->tried_us = int_of(result, row, 12);
	follow->failures = (guint)int_of(result, row, 13);
	follow->failed_why = text_of(result, row, 14);
	follow->albums = (guint)int_of(result, row, 15);
	return follow;
}

gboolean
axis_music_follow_get(
	AxisMusic         *self,
	gint64             artist_id,
	AxisMusicFollow  **follow,
	GError           **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, artist_id);
	const gchar *params[1];

	g_return_val_if_fail(self != NULL && follow != NULL, FALSE);

	*follow = NULL;
	params[0] = id;
	if (!axis_db_pool_exec(self->pool, "SELECT " FOLLOW_COLUMNS " FROM music_follow f"
	        " JOIN meta_music_artist ar ON ar.id = f.artist_id LEFT JOIN music_profile p ON p.id = f.profile_id"
	        " WHERE f.artist_id = $1::bigint", 1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) > 0)
		*follow = follow_at(result, 0);
	return TRUE;
}

/* ── Following ──────────────────────────────────────────────────── */

typedef struct
{
	const AxisMusicFollowSpec *spec;
	const gchar               *user;
	gint64                     follow_id;
	guint                      added;
} StartWork;

static gboolean
start_on(
	AxisMusic   *self,
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	StartWork *work = data;
	const AxisMusicFollowSpec *spec = work->spec;
	g_autoptr(AxisDbResult) artist = NULL;
	g_autoptr(AxisDbResult) made = NULL;
	g_autofree gchar *artist_id = g_strdup_printf("%" G_GINT64_FORMAT, spec->artist_id);
	g_autofree gchar *types_text = NULL;
	g_autofree gchar *profile_text = NULL;
	g_autofree gchar *root_text = g_strdup_printf("%" G_GINT64_FORMAT, spec->root_id);
	g_autofree gchar *types_list = NULL;
	g_autofree gchar *words = NULL;
	g_autofree gchar *name = NULL;
	const gchar *params[7];
	gint64 profile_id = spec->profile_id;
	guint types = spec->types != 0 ? spec->types : axis_music_follow_default_types();
	guint added = 0;

	if (types >= (1u << AXIS_MUSIC_N_GROUPS))
		return invalid(error, "choose the album types to take from the list");
	params[0] = artist_id;
	if (!axis_db_conn_exec(conn, "SELECT name, mbid FROM meta_music_artist WHERE id = $1::bigint FOR SHARE", 1, params,
	        &artist, error))
		return FALSE;
	if (axis_db_result_get_n_rows(artist) == 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "there is no such artist");
		return FALSE;
	}
	if (g_strcmp0(axis_db_result_get_text(artist, 0, 1), AXIS_META_MUSIC_VARIOUS_ARTISTS) == 0)
		return invalid(error, "Various Artists is not an artist to follow: choose the artist of an album");
	name = text_of(artist, 0, 0);
	if (!axis_music_check_choices(self, conn, &profile_id, spec->root_id, error))
		return FALSE;
	types_text = g_strdup_printf("%u", types);
	profile_text = g_strdup_printf("%" G_GINT64_FORMAT, profile_id);
	params[1] = spec->all ? "all" : "new";
	params[2] = types_text;
	params[3] = profile_text;
	params[4] = root_text;
	params[5] = user_of(work->user);
	if (!axis_db_conn_exec(conn, "INSERT INTO music_follow (artist_id, mode, types, profile_id, root_id, by_user)"
	        " VALUES ($1::bigint, $2, $3::integer, $4::bigint, nullif($5::bigint, 0), $6)"
	        " ON CONFLICT (artist_id) DO NOTHING RETURNING id", 6, params, &made, error))
		return FALSE;
	if (axis_db_result_get_n_rows(made) == 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXISTS, "Axis follows that artist already");
		return FALSE;
	}
	work->follow_id = int_of(made, 0, 0);
	if (spec->all && spec->picks != NULL && spec->picks->len > 0 &&
	    !axis_music_add_picks_on(self, conn, spec->artist_id, spec->picks, profile_id, spec->root_id, "follow",
	        work->follow_id, work->user, &added, error))
		return FALSE;
	work->added = added;
	types_list = axis_music_follow_types_text(types);
	words = spec->all ?
		g_strdup_printf("Followed. %u albums from the list were added now. From now on Axis adds the %s that "
			"MusicBrainz lists with a first release after today, when its daily read finds them.", added, types_list) :
		g_strdup_printf("Followed, for new albums only. Axis adds the %s that MusicBrainz lists with a first release "
			"after today, when its daily read finds them.", types_list);
	return axis_music_store_event(conn, 0, 0, name, "followed", words, work->user, 0, 0, error);
}

gboolean
axis_music_follow_start(
	AxisMusic                  *self,
	const AxisMusicFollowSpec  *spec,
	const gchar                *user,
	gint64                     *follow_id,
	guint                      *added,
	GError                    **error
){
	StartWork work;
	gboolean ok;

	g_return_val_if_fail(self != NULL && spec != NULL, FALSE);

	memset(&work, 0, sizeof(work));
	work.spec = spec;
	work.user = user;
	ok = axis_music_in_transaction(self, start_on, &work, error);
	if (follow_id != NULL)
		*follow_id = ok ? work.follow_id : 0;
	if (added != NULL)
		*added = ok ? work.added : 0;
	if (ok)
		g_message("music: artist %" G_GINT64_FORMAT " followed by %s", spec->artist_id,
			user_of(user) != NULL ? user : "Axis");
	return ok;
}

/* ── What stopping does ─────────────────────────────────────────── */

void
axis_music_follow_album_free(AxisMusicFollowAlbum *album)
{
	if (album == NULL)
		return;
	g_free(album->label);
	g_free(album);
}

void
axis_music_follow_plan_free(AxisMusicFollowPlan *plan)
{
	if (plan == NULL)
		return;
	axis_music_follow_free(plan->follow);
	g_clear_pointer(&plan->removable, g_ptr_array_unref);
	g_free(plan);
}

/* The albums of @follow_id read in the open connection: *@removable gets
 * those with no file and no download under way (each with its title id, in
 * @titles, parallel), *@with_files and *@downloading count the others. */
static gboolean
read_albums(
	AxisDbConn  *conn,
	gint64       follow_id,
	GPtrArray   *removable,
	GArray      *titles,
	guint       *with_files,
	guint       *downloading,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, follow_id);
	const gchar *params[1];
	guint i;

	params[0] = id;
	*with_files = 0;
	*downloading = 0;
	if (!axis_db_conn_exec(conn, "SELECT a.id, a.title_id, EXISTS (SELECT 1 FROM music_file f WHERE f.album_id = a.id),"
	        " EXISTS (SELECT 1 FROM music_grab g WHERE g.album_id = a.id AND g.closed_at IS NULL)"
	        " FROM music_album a WHERE a.follow_id = $1::bigint ORDER BY a.id LIMIT 5000", 1, params, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisMusicFollowAlbum *album;
		gboolean files = FALSE;
		gboolean flight = FALSE;
		gint64 title_id = int_of(result, i, 1);

		axis_db_result_get_boolean(result, i, 2, &files);
		axis_db_result_get_boolean(result, i, 3, &flight);
		if (files) {
			(*with_files)++;
			continue;
		}
		if (flight) {
			(*downloading)++;
			continue;
		}
		album = g_new0(AxisMusicFollowAlbum, 1);
		album->album_id = int_of(result, i, 0);
		album->label = axis_music_label_of(conn, title_id, error);
		if (album->label == NULL) {
			axis_music_follow_album_free(album);
			return FALSE;
		}
		g_ptr_array_add(removable, album);
		if (titles != NULL)
			g_array_append_val(titles, title_id);
	}
	return TRUE;
}

gboolean
axis_music_follow_plan(
	AxisMusic             *self,
	gint64                 artist_id,
	AxisMusicFollowPlan  **plan,
	GError               **error
){
	g_autoptr(AxisMusicFollow) follow = NULL;
	g_autoptr(AxisMusicFollowPlan) made = NULL;
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && plan != NULL, FALSE);

	*plan = NULL;
	if (!axis_music_follow_get(self, artist_id, &follow, error))
		return FALSE;
	if (follow == NULL)
		return TRUE;
	made = g_new0(AxisMusicFollowPlan, 1);
	made->removable = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_follow_album_free);
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = read_albums(conn, follow->id, made->removable, NULL, &made->with_files, &made->downloading, error);
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		return FALSE;
	made->follow = g_steal_pointer(&follow);
	*plan = g_steal_pointer(&made);
	return TRUE;
}

typedef struct
{
	gint64        artist_id;
	gboolean      remove;
	gint          expect;
	const gchar  *user;
	guint         removed;
} StopWork;

static gboolean
stop_on(
	AxisMusic   *self,
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	StopWork *work = data;
	g_autoptr(AxisDbResult) found = NULL;
	g_autoptr(GPtrArray) removable = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_follow_album_free);
	g_autoptr(GArray) titles = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autofree gchar *artist_id = g_strdup_printf("%" G_GINT64_FORMAT, work->artist_id);
	g_autofree gchar *follow_text = NULL;
	g_autofree gchar *name = NULL;
	g_autofree gchar *words = NULL;
	const gchar *params[1];
	gint64 follow_id;
	guint with_files = 0;
	guint downloading = 0;
	guint i;

	params[0] = artist_id;
	if (!axis_db_conn_exec(conn, "SELECT f.id, ar.name FROM music_follow f JOIN meta_music_artist ar"
	        " ON ar.id = f.artist_id WHERE f.artist_id = $1::bigint FOR UPDATE OF f", 1, params, &found, error))
		return FALSE;
	if (axis_db_result_get_n_rows(found) == 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "Axis does not follow that artist");
		return FALSE;
	}
	follow_id = int_of(found, 0, 0);
	name = text_of(found, 0, 1);
	follow_text = g_strdup_printf("%" G_GINT64_FORMAT, follow_id);
	if (work->remove) {
		if (!read_albums(conn, follow_id, removable, titles, &with_files, &downloading, error))
			return FALSE;
		if (work->expect >= 0 && (guint)work->expect != removable->len) {
			g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED, "the albums without files "
				"changed since the confirmation listed them: open it again to see them");
			return FALSE;
		}
		for (i = 0; i < removable->len; i++) {
			const AxisMusicFollowAlbum *album = g_ptr_array_index(removable, i);
			g_autofree gchar *album_id = g_strdup_printf("%" G_GINT64_FORMAT, album->album_id);
			g_autofree gchar *text = g_strdup_printf("Removed when the follow of %s ended: it had no file.", name);
			const gchar *delete[1];

			delete[0] = album_id;
			if (!axis_db_conn_exec(conn, "DELETE FROM music_album WHERE id = $1::bigint", 1, delete, NULL, error) ||
			    !axis_music_store_event(conn, 0, g_array_index(titles, gint64, i), album->label, "removed", text,
			        work->user, 0, 0, error))
				return FALSE;
		}
		work->removed = removable->len;
	}
	params[0] = follow_text;
	if (!axis_db_conn_exec(conn, "DELETE FROM music_follow WHERE id = $1::bigint", 1, params, NULL, error) ||
	    !axis_music_artists_settle(conn, error))
		return FALSE;
	words = work->remove ?
		g_strdup_printf("No longer followed. The %u albums it added that had no file were removed; no file was "
			"touched.", work->removed) :
		g_strdup("No longer followed. The albums it added stay; no file was touched.");
	return axis_music_store_event(conn, 0, 0, name, "unfollowed", words, work->user, 0, 0, error);
}

gboolean
axis_music_follow_stop(
	AxisMusic    *self,
	gint64        artist_id,
	gboolean      remove,
	gint          expect,
	const gchar  *user,
	guint        *removed,
	GError      **error
){
	StopWork work;
	gboolean ok;

	g_return_val_if_fail(self != NULL, FALSE);

	memset(&work, 0, sizeof(work));
	work.artist_id = artist_id;
	work.remove = remove;
	work.expect = expect;
	work.user = user;
	ok = axis_music_in_transaction(self, stop_on, &work, error);
	if (removed != NULL)
		*removed = ok ? work.removed : 0;
	if (ok)
		g_message("music: artist %" G_GINT64_FORMAT " no longer followed (%u albums removed)", artist_id,
			work.removed);
	return ok;
}

/* ── The refresh ────────────────────────────────────────────────── */

void
axis_music_set_provider_hour(
	AxisMusic *self,
	guint      requests
){
	g_return_if_fail(self != NULL);
	self->provider_hour = requests;
}

/* The requests the refresh may send in an hour: music.provider_share (in
 * percent, 50 by default) of MusicBrainz's. */
static guint
hour_allowed(AxisMusic *self)
{
	guint hour = self->provider_hour != 0 ? self->provider_hour : AXIS_MUSIC_PROVIDER_HOUR;
	gint64 share = 50;

	if (self->settings != NULL && axis_settings_lookup(self->settings, AXIS_MUSIC_SETTING_PROVIDER_SHARE, NULL) != NULL)
		share = axis_settings_get_integer(self->settings, AXIS_MUSIC_SETTING_PROVIDER_SHARE);
	share = CLAMP(share, 1, 100);
	return MAX(1, (guint)((guint64)hour * (guint64)share / 100));
}

typedef struct
{
	gint64   id;
	gint64   artist_id;
	guint    types;
	gint64   profile_id;
	gint64   root_id;
	gchar   *since;
} Due;

static void
due_free(Due *due)
{
	g_free(due->since);
	g_free(due);
}

/* What a read came to, for the follow's row. */
typedef enum
{
	TRIED_READ,	/* its list was read and its albums added */
	TRIED_FAILED,	/* the read failed for this artist */
	TRIED_USED	/* requests were sent and nothing is held against the follow */
} Tried;

static gboolean
note_try(
	AxisDbConn   *conn,
	gint64        follow_id,
	guint         requests,
	Tried         tried,
	const gchar  *why,
	GError      **error
){
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, follow_id);
	g_autofree gchar *count = g_strdup_printf("%u", requests);
	g_autofree gchar *said = why != NULL ? g_utf8_substring(why, 0, MIN(g_utf8_strlen(why, -1), 900)) : NULL;
	const gchar *params[4];

	params[0] = id;
	params[1] = count;
	params[2] = tried == TRIED_READ ? "read" : tried == TRIED_FAILED ? "failed" : "used";
	params[3] = said;
	/* What was sent in the last hour adds up (a second try in it adds to
	 * the first); older, it starts again. */
	return axis_db_conn_exec(conn, "UPDATE music_follow SET"
		" tried_requests = CASE WHEN tried_at > now() - interval '1 hour' THEN tried_requests + $2::integer"
		"  ELSE $2::integer END, tried_at = now(),"
		" read_at = CASE WHEN $3 = 'read' THEN now() ELSE read_at END,"
		" failures = CASE WHEN $3 = 'read' THEN 0 WHEN $3 = 'failed' THEN failures + 1 ELSE failures END,"
		" failed_why = CASE WHEN $3 = 'read' THEN NULL WHEN $3 = 'failed' THEN coalesce($4, 'it did not answer')"
		"  ELSE failed_why END WHERE id = $1::bigint", 4, params, NULL, error);
}

typedef struct
{
	const Due     *due;
	GArray        *candidates;	/* title ids of the types taken */
	guint          requests;
	guint          added;
} AddWork;

/* The albums of the artist's list that the follow adds, in one transaction
 * with the note that it was read: of a chosen type (the candidates), first
 * released after the follow's day (a date given only to the month or the
 * year counts from its first day), not managed, not skipped. */
static gboolean
add_new_on(
	AxisMusic   *self,
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	AddWork *work = data;
	g_autoptr(AxisDbResult) locked = NULL;
	g_autoptr(AxisDbResult) found = NULL;
	g_autoptr(GString) ids = g_string_new("{");
	g_autofree gchar *follow = g_strdup_printf("%" G_GINT64_FORMAT, work->due->id);
	const gchar *params[3];
	guint i;

	params[0] = follow;
	/* A follow that ended while it was read adds nothing. */
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_follow WHERE id = $1::bigint FOR UPDATE", 1, params, &locked,
	        error))
		return FALSE;
	if (axis_db_result_get_n_rows(locked) == 0)
		return TRUE;
	for (i = 0; i < work->candidates->len; i++)
		g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "",
			g_array_index(work->candidates, gint64, i));
	g_string_append_c(ids, '}');
	params[1] = ids->str;
	params[2] = work->due->since;
	if (!axis_db_conn_exec(conn, "SELECT t.id FROM meta_title t WHERE t.id = ANY($2::bigint[]) AND t.kind = 'album'"
	        " AND t.release_date > $3::date"
	        " AND NOT EXISTS (SELECT 1 FROM music_album a WHERE a.title_id = t.id)"
	        " AND NOT EXISTS (SELECT 1 FROM music_follow_skip s WHERE s.follow_id = $1::bigint AND s.title_id = t.id)"
	        " ORDER BY t.release_date, t.id", 3, params, &found, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(found); i++) {
		g_autoptr(GError) local = NULL;
		AxisMusicAdd add;
		gint64 album_id = 0;

		memset(&add, 0, sizeof(add));
		add.title_id = int_of(found, i, 0);
		add.profile_id = work->due->profile_id;
		add.root_id = work->due->root_id;
		add.how = "follow";
		add.follow_id = work->due->id;
		if (axis_music_add_on(self, conn, &add, NULL, &album_id, &local)) {
			work->added++;
			continue;
		}
		if (g_error_matches(local, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXISTS))
			continue;
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	return axis_music_artists_settle(conn, error) && note_try(conn, work->due->id, work->requests, TRIED_READ, NULL, error);
}

/* The title ids of the artist's albums whose type @types takes. */
static gboolean
candidates_of(
	AxisMusic  *self,
	gint64      artist_id,
	guint       types,
	GArray    **ids,
	GError    **error
){
	g_autoptr(GPtrArray) titles = NULL;
	guint i;

	*ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	if (!axis_meta_music_load_artist_albums(self->meta, artist_id, &titles, error))
		return FALSE;
	for (i = 0; i < titles->len; i++) {
		const AxisMetaTitle *title = g_ptr_array_index(titles, i);
		const AxisMetaAlbum *album = title->album;
		AxisMusicGroup group = axis_music_group_of(album != NULL ? album->primary_type : NULL,
			album != NULL ? album->secondary_types : NULL);

		if ((types & (1u << group)) != 0)
			g_array_append_val(*ids, title->id);
	}
	return TRUE;
}

/* The follows to read now: those whose day has come (or whose retry after a
 * failure), the least recently read first, a day's share of all of them. */
static gboolean
due_follows(
	AxisMusic   *self,
	guint       *following,
	GPtrArray  **due,
	GError     **error
){
	g_autoptr(AxisDbResult) count = NULL;
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *limit = NULL;
	const gchar *params[1];
	gint64 total = 0;
	guint i;

	if (!axis_db_pool_exec(self->pool, "SELECT count(*) FROM music_follow", 0, NULL, &count, error))
		return FALSE;
	total = int_of(count, 0, 0);
	*following = (guint)total;
	/* An hourly run reads a day's share (the 24th, rounded up) of the
	 * follows, so that a hundred of them are not all asked at one hour. */
	limit = g_strdup_printf("%" G_GINT64_FORMAT, MAX(1, (total + 23) / 24));
	params[0] = limit;
	if (!axis_db_pool_exec(self->pool, "SELECT id, artist_id, types, profile_id, coalesce(root_id, 0), since::text"
	        " FROM music_follow WHERE (failures = 0 AND (read_at IS NULL"
	        "  OR read_at <= now() - make_interval(secs => " G_STRINGIFY(AXIS_MUSIC_FOLLOW_READ_EVERY_S) ")))"
	        " OR (failures > 0 AND (tried_at IS NULL"
	        "  OR tried_at <= now() - make_interval(secs => " G_STRINGIFY(AXIS_MUSIC_FOLLOW_RETRY_AFTER_S) ")))"
	        " ORDER BY read_at NULLS FIRST, id LIMIT $1::bigint", 1, params, &result, error))
		return FALSE;
	*due = g_ptr_array_new_with_free_func((GDestroyNotify)due_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		Due *item = g_new0(Due, 1);

		item->id = int_of(result, i, 0);
		item->artist_id = int_of(result, i, 1);
		item->types = (guint)int_of(result, i, 2);
		item->profile_id = int_of(result, i, 3);
		item->root_id = int_of(result, i, 4);
		item->since = text_of(result, i, 5);
		g_ptr_array_add(*due, item);
	}
	return TRUE;
}

/* A failure that is MusicBrainz's for every follow, not this artist's. */
static gboolean
failure_is_the_providers(const GError *error)
{
	return g_error_matches(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE) ||
		g_error_matches(error, AXIS_META_ERROR, AXIS_META_ERROR_RATE_LIMITED) ||
		g_error_matches(error, AXIS_META_ERROR, AXIS_META_ERROR_NO_KEY) ||
		g_error_matches(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID);
}

/* The requests the follows sent in the last hour. */
static gboolean
used_in_the_hour(
	AxisMusic  *self,
	guint      *used,
	GError    **error
){
	g_autoptr(AxisDbResult) result = NULL;

	if (!axis_db_pool_exec(self->pool, "SELECT coalesce(sum(tried_requests), 0) FROM music_follow"
	        " WHERE tried_at > now() - interval '1 hour'", 0, NULL, &result, error))
		return FALSE;
	*used = (guint)MIN(int_of(result, 0, 0), (gint64)G_MAXUINT);
	return TRUE;
}

static gboolean
note_try_alone(
	AxisMusic     *self,
	gint64         follow_id,
	guint          requests,
	Tried          tried,
	const gchar   *why,
	GError       **error
){
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	ok = note_try(conn, follow_id, requests, tried, why, error);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_music_run_refresh_follows(
	AxisMusic               *self,
	GCancellable            *cancellable,
	AxisMusicRefreshReport  *report,
	GError                 **error
){
	g_autoptr(GPtrArray) due = NULL;
	gint64 begun = g_get_monotonic_time();
	guint allowed = hour_allowed(self);
	guint used = 0;
	guint i;

	g_return_val_if_fail(self != NULL && report != NULL, FALSE);

	memset(report, 0, sizeof(*report));
	if (!due_follows(self, &report->following, &due, error) || !used_in_the_hour(self, &used, error))
		return FALSE;
	report->due = due->len;
	for (i = 0; i < due->len; i++) {
		const Due *item = g_ptr_array_index(due, i);
		g_autoptr(GArray) read_ids = NULL;
		g_autoptr(GArray) candidates = NULL;
		g_autoptr(GError) local = NULL;
		AxisMetaMusicRead read;
		AddWork work;
		guint requests;
		gboolean ok;

		if (cancellable != NULL && g_cancellable_is_cancelled(cancellable)) {
			g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_CANCELLED, "the daemon is stopping");
			return FALSE;
		}
		if (used >= allowed || g_get_monotonic_time() - begun > (gint64)AXIS_MUSIC_REFRESH_RUN_BUDGET_S * G_USEC_PER_SEC) {
			report->cut = due->len - i;
			break;
		}
		memset(&read, 0, sizeof(read));
		ok = axis_meta_music_fetch_artist_albums_within(self->meta, item->artist_id, cancellable, allowed - used,
			&read_ids, &read, &local);
		requests = read.requests;
		axis_meta_music_read_clear(&read);
		used += requests;
		report->requests += requests;
		if (!ok) {
			g_autofree gchar *why = NULL;

			if (g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_CANCELLED)) {
				(void)note_try_alone(self, item->id, requests, TRIED_USED, NULL, NULL);
				g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_CANCELLED, "the daemon is stopping");
				return FALSE;
			}
			/* The share used up, or MusicBrainz down or asking to be left
			 * alone: nothing is held against the follow, and nothing more is
			 * asked in this run. */
			if (g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_SHARE) || failure_is_the_providers(local)) {
				if (!note_try_alone(self, item->id, requests, TRIED_USED, NULL, error))
					return FALSE;
				if (g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_SHARE))
					report->cut = due->len - i;
				else
					report->stopped = TRUE;
				break;
			}
			why = g_strdup_printf("%s%s", local->message, g_str_has_suffix(local->message, ".") ? "" : ".");
			g_message("music: the albums of followed artist %" G_GINT64_FORMAT " were not read: %s",
				item->artist_id, local->message);
			if (!note_try_alone(self, item->id, requests, TRIED_FAILED, why, error))
				return FALSE;
			report->failed++;
			continue;
		}
		if (!candidates_of(self, item->artist_id, item->types, &candidates, error))
			return FALSE;
		memset(&work, 0, sizeof(work));
		work.due = item;
		work.candidates = candidates;
		work.requests = requests;
		if (!axis_music_in_transaction(self, add_new_on, &work, error))
			return FALSE;
		report->read++;
		report->added += work.added;
		if (work.added > 0)
			g_message("music: %u albums added by the follow of artist %" G_GINT64_FORMAT, work.added,
				item->artist_id);
	}
	return TRUE;
}
