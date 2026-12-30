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
 *    the share leaves sends no more than it and stores nothing.  It adds from
 *    the list it just read, nothing else.
 *  - An album a person said no to (removed from Axis, or left unticked on the
 *    list of a follow of all albums) is in music_follow_skip, by its
 *    MusicBrainz ids, for each artist credited on it (axis_music_refuse_on()),
 *    whatever follow there is or is made later.  No read adds it again, nor a
 *    release group that is the same album under another id (the same title as
 *    compared, type group and year), nor such a second group of an album that
 *    Axis manages or adds in the same read.
 *  - A read that fails for its artist counts against its follow, which goes to
 *    the back of the line, and the run goes on to the next.  MusicBrainz asking
 *    to be left alone, not asked at all, or not answering the reads of several
 *    follows in a row stops the run and counts against none of them.
 *  - Stop following ends the row; the albums it added stay.  The second
 *    way also removes, of those its confirmation listed, the ones that have
 *    no file and no download under way, as a person removes an album.  No
 *    file is touched by either.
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

/* The most albums of one artist weighed against those it has: as many as a
 * list of an artist keeps, and some. */
#define MAX_KNOWN 10000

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

/* "{1,2,3}": @ids as an array of PostgreSQL. */
static gchar *
id_array(const GArray *ids)
{
	GString *text = g_string_new("{");
	guint i;

	for (i = 0; ids != NULL && i < ids->len; i++)
		g_string_append_printf(text, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(ids, gint64, i));
	g_string_append_c(text, '}');
	return g_string_free(text, FALSE);
}

static gboolean
has_id(
	const GArray *ids,
	gint64        id
){
	guint i;

	for (i = 0; ids != NULL && i < ids->len; i++) {
		if (g_array_index(ids, gint64, i) == id)
			return TRUE;
	}
	return FALSE;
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

/* ── One album, as the same album ───────────────────────────────── */

/* An album as a follow weighs it against those a person said no to or that
 * Axis has: its title as compared, its type group, the year of its first
 * release (0: not known, which any year matches).  Two release groups that
 * agree on all three are one album: MusicBrainz's duplicate of it, or the
 * group it was merged into, before Axis has seen the merge. */
typedef struct
{
	gchar  *key;
	guint   group;
	gint    year;
	gchar  *how;	/* a refusal's: "removed" or "unticked"; else %NULL */
} Same;

static void
same_clear(gpointer data)
{
	Same *same = data;

	g_clear_pointer(&same->key, g_free);
	g_clear_pointer(&same->how, g_free);
}

static GArray *
same_list_new(void)
{
	GArray *list = g_array_new(FALSE, TRUE, sizeof(Same));

	g_array_set_clear_func(list, same_clear);
	return list;
}

static gboolean
same_album(
	const Same *a,
	const Same *b
){
	return a->key[0] != '\0' && strcmp(a->key, b->key) == 0 && a->group == b->group &&
		(a->year == 0 || b->year == 0 || a->year == b->year);
}

/* The first of @list that is the same album as @same, %NULL for none. */
static const Same *
same_in(
	const GArray *list,
	const Same   *same
){
	guint i;

	for (i = 0; i < list->len; i++) {
		const Same *other = &g_array_index(list, Same, i);

		if (same_album(other, same))
			return other;
	}
	return NULL;
}

static AxisMusicGroup
group_of_title(const AxisMetaTitle *title)
{
	const AxisMetaAlbum *album = title->album;

	return axis_music_group_of(album != NULL ? album->primary_type : NULL, album != NULL ? album->secondary_types : NULL);
}

static void
same_of_title(
	const AxisMetaTitle *title,
	Same                *same
){
	memset(same, 0, sizeof(*same));
	same->key = axis_music_album_key(title->title);
	same->group = (guint)group_of_title(title);
	same->year = title->year > 0 ? title->year : 0;
}

/* The secondary types the store gives joined by \x1f, as a list. */
static GPtrArray *
types_of(const gchar *joined)
{
	GPtrArray *types = g_ptr_array_new_with_free_func(g_free);
	g_auto(GStrv) parts = NULL;
	guint i;

	if (joined == NULL || joined[0] == '\0')
		return types;
	parts = g_strsplit(joined, "\x1f", -1);
	for (i = 0; parts[i] != NULL; i++)
		g_ptr_array_add(types, g_steal_pointer(&parts[i]));
	return types;
}

/* The albums the artist @artist_id refused (its music_follow_skip), onto
 * @out. */
static gboolean
refused_albums(
	AxisDbConn  *conn,
	gint64       artist_id,
	GArray      *out,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, artist_id);
	const gchar *params[1];
	guint i;

	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT name_key, album_group, coalesce(first_year, 0), how FROM music_follow_skip"
	        " WHERE artist_id = $1::bigint ORDER BY how = 'removed' DESC, skipped_at LIMIT " G_STRINGIFY(MAX_KNOWN), 1,
	        params, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		Same same;

		same.key = text_of(result, i, 0);
		same.group = (guint)int_of(result, i, 1);
		same.year = (gint)int_of(result, i, 2);
		same.how = text_of(result, i, 3);
		g_array_append_val(out, same);
	}
	return TRUE;
}

/* The albums Axis manages whose credit names the artist @artist_id, onto
 * @out. */
static gboolean
managed_albums(
	AxisDbConn  *conn,
	gint64       artist_id,
	GArray      *out,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, artist_id);
	const gchar *params[1];
	guint i;

	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT t.title, g.primary_type, array_to_string(g.secondary_types, E'\\x1f'),"
	        " coalesce(t.year, 0) FROM music_album a JOIN meta_title t ON t.id = a.title_id"
	        " LEFT JOIN meta_music_group g ON g.title_id = t.id WHERE EXISTS (SELECT 1 FROM meta_music_credit c"
	        "  WHERE c.title_id = a.title_id AND c.artist_id = $1::bigint) ORDER BY a.id LIMIT " G_STRINGIFY(MAX_KNOWN),
	        1, params, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		g_autoptr(GPtrArray) types = types_of(axis_db_result_get_text(result, i, 2));
		gint year = (gint)int_of(result, i, 3);
		Same same;

		memset(&same, 0, sizeof(same));
		same.key = axis_music_album_key(axis_db_result_get_text(result, i, 0));
		same.group = (guint)axis_music_group_of(axis_db_result_get_text(result, i, 1), types);
		same.year = year > 0 ? year : 0;
		g_array_append_val(out, same);
	}
	return TRUE;
}

/* Of @title_ids, those refused by one of their MusicBrainz ids, whoever's
 * refusal it is, into @refused (title id -> "removed" or "unticked"). */
static gboolean
refused_by_id(
	AxisDbConn    *conn,
	const GArray  *title_ids,
	GHashTable    *refused,
	GError       **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *ids = id_array(title_ids);
	const gchar *params[1];
	guint i;

	if (title_ids->len == 0)
		return TRUE;
	params[0] = ids;
	if (!axis_db_conn_exec(conn, "SELECT e.title_id, bool_or(s.how = 'removed') FROM meta_external_id e"
	        " JOIN music_follow_skip s ON s.mbid = e.value WHERE e.title_id = ANY($1::bigint[]) AND e.kind = 'album'"
	        " AND e.scheme = '" AXIS_META_MUSICBRAINZ_SCHEME "' GROUP BY e.title_id", 1, params, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		gint64 *id = g_new(gint64, 1);
		gboolean removed = FALSE;

		*id = int_of(result, i, 0);
		axis_db_result_get_boolean(result, i, 1, &removed);
		g_hash_table_insert(refused, id, (gpointer)(removed ? "removed" : "unticked"));
	}
	return TRUE;
}

/* What axis_music_follow_refused() says, in the open connection. */
static gboolean
refused_of(
	AxisDbConn        *conn,
	gint64             artist_id,
	const GPtrArray   *titles,
	GHashTable        *refused,
	GError           **error
){
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GArray) said = same_list_new();
	guint i;

	for (i = 0; i < titles->len; i++)
		g_array_append_val(ids, ((const AxisMetaTitle *)g_ptr_array_index(titles, i))->id);
	if (!refused_by_id(conn, ids, refused, error) || !refused_albums(conn, artist_id, said, error))
		return FALSE;
	for (i = 0; i < titles->len && said->len > 0; i++) {
		const AxisMetaTitle *title = g_ptr_array_index(titles, i);
		const Same *found;
		Same same;

		if (g_hash_table_contains(refused, &title->id))
			continue;
		same_of_title(title, &same);
		found = same_in(said, &same);
		if (found != NULL) {
			gint64 *id = g_new(gint64, 1);

			*id = title->id;
			g_hash_table_insert(refused, id, (gpointer)(g_strcmp0(found->how, "removed") == 0 ? "removed" :
				"unticked"));
		}
		same_clear(&same);
	}
	return TRUE;
}

gboolean
axis_music_follow_refused(
	AxisMusic         *self,
	gint64             artist_id,
	const GPtrArray   *titles,
	GHashTable       **refused,
	GError           **error
){
	g_autoptr(GHashTable) made = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && titles != NULL && refused != NULL, FALSE);

	*refused = NULL;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = refused_of(conn, artist_id, titles, made, error);
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		return FALSE;
	*refused = g_steal_pointer(&made);
	return TRUE;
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
	guint                      refused;
} StartWork;

/* The albums the list offered and the person left unticked: refused, so
 * that no follow adds them later, whatever their date.  Each must be an
 * album of the artist, as a pick must. */
static gboolean
refuse_unticked(
	AxisDbConn                 *conn,
	const AxisMusicFollowSpec  *spec,
	const gchar                *user,
	guint                      *refused,
	GError                    **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GArray) unticked = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autofree gchar *artist = g_strdup_printf("%" G_GINT64_FORMAT, spec->artist_id);
	g_autofree gchar *ids = NULL;
	const gchar *params[2];
	gint64 found = 0;
	gint64 asked = 0;
	guint i;

	*refused = 0;
	for (i = 0; spec->offered != NULL && i < spec->offered->len; i++) {
		gint64 id = g_array_index(spec->offered, gint64, i);

		if (!has_id(spec->picks, id) && !has_id(unticked, id))
			g_array_append_val(unticked, id);
	}
	if (unticked->len == 0)
		return TRUE;
	ids = id_array(unticked);
	params[0] = artist;
	params[1] = ids;
	if (!axis_db_conn_exec(conn, "SELECT (SELECT count(DISTINCT c.title_id) FROM meta_music_credit c"
	        "  JOIN meta_title t ON t.id = c.title_id"
	        "  WHERE c.artist_id = $1::bigint AND t.kind = 'album' AND c.title_id = ANY($2::bigint[])),"
	        " (SELECT count(DISTINCT x) FROM unnest($2::bigint[]) x)", 2, params, &result, error))
		return FALSE;
	axis_db_result_get_int64(result, 0, 0, &found);
	axis_db_result_get_int64(result, 0, 1, &asked);
	if (found != asked)
		return invalid(error, "an album the list offered is not one of this artist's");
	for (i = 0; i < unticked->len; i++) {
		if (!axis_music_refuse_on(conn, g_array_index(unticked, gint64, i), "unticked", user, error))
			return FALSE;
	}
	*refused = unticked->len;
	return TRUE;
}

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
	if (spec->all && !refuse_unticked(conn, spec, work->user, &work->refused, error))
		return FALSE;
	work->added = added;
	types_list = axis_music_follow_types_text(types);
	words = spec->all ?
		g_strdup_printf("Followed. %u albums from the list were added now, and the %u left unticked are never added "
			"by a follow. From now on Axis adds the %s that MusicBrainz lists with a first release after today (in "
			"UTC), when its daily read finds them.", added, work->refused, types_list) :
		g_strdup_printf("Followed, for new albums only. Axis adds the %s that MusicBrainz lists with a first release "
			"after today (in UTC), when its daily read finds them.", types_list);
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
	g_free(album->why);
	g_free(album);
}

void
axis_music_follow_plan_free(AxisMusicFollowPlan *plan)
{
	if (plan == NULL)
		return;
	axis_music_follow_free(plan->follow);
	g_clear_pointer(&plan->removable, g_ptr_array_unref);
	g_free(plan->originals);
	g_free(plan);
}

/* The albums of @follow_id read in the open connection, for the
 * confirmation: *@removable gets those with no file and no download under
 * way, *@with_files and *@downloading count the others. */
static gboolean
read_albums(
	AxisDbConn  *conn,
	gint64       follow_id,
	GPtrArray   *removable,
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
		album->label = axis_music_label_of(conn, int_of(result, i, 1), error);
		if (album->label == NULL) {
			axis_music_follow_album_free(album);
			return FALSE;
		}
		g_ptr_array_add(removable, album);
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
	ok = read_albums(conn, follow->id, made->removable, &made->with_files, &made->downloading, error);
	if (ok) {
		g_autoptr(GString) ids = g_string_new("{");
		AxisMusicFixOriginals originals;
		guint i;

		for (i = 0; i < made->removable->len; i++)
			g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "",
				((const AxisMusicFollowAlbum *)g_ptr_array_index(made->removable, i))->album_id);
		g_string_append_c(ids, '}');
		ok = axis_music_fix_originals_of(conn, ids->str, &originals, error);
		if (ok)
			made->originals = axis_music_fix_originals_say(&originals, FALSE, axis_music_recycle_retention(self));
	}
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		return FALSE;
	made->follow = g_steal_pointer(&follow);
	*plan = g_steal_pointer(&made);
	return TRUE;
}

typedef struct
{
	gint64         artist_id;
	gboolean       remove;
	const GArray  *listed;
	const gchar   *user;
	guint          removed;
	GPtrArray     *kept;	/* AxisMusicFollowAlbum, with why */
} StopWork;

/* Of the albums @listed, each that is still one the follow @follow_id added
 * with no file and no download under way, removed as a person removes an
 * album; the others into work->kept with why.  Every listed row is locked
 * first, in the order of its id (the follow's row is locked already), so
 * that a file or a download that comes for it waits for the end of this
 * transaction, and is weighed only then. */
static gboolean
remove_listed(
	AxisMusic    *self,
	AxisDbConn   *conn,
	StopWork     *work,
	gint64        follow_id,
	const gchar  *name,
	GError      **error
){
	g_autoptr(AxisDbResult) locked = NULL;
	g_autoptr(AxisDbResult) states = NULL;
	g_autoptr(GArray) sorted = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autofree gchar *ids = NULL;
	g_autofree gchar *follow = g_strdup_printf("%" G_GINT64_FORMAT, follow_id);
	g_autofree gchar *text = g_strdup_printf("Removed when the follow of %s ended: it had no file.", name);
	const gchar *params[2];
	guint i;

	for (i = 0; work->listed != NULL && i < work->listed->len; i++) {
		gint64 id = g_array_index(work->listed, gint64, i);

		if (!has_id(sorted, id))
			g_array_append_val(sorted, id);
	}
	if (sorted->len == 0)
		return TRUE;
	ids = id_array(sorted);
	params[0] = ids;
	params[1] = follow;
	if (!axis_db_conn_exec(conn, "SELECT id FROM music_album WHERE id = ANY($1::bigint[]) ORDER BY id FOR UPDATE", 1,
	        params, &locked, error))
		return FALSE;
	/* Weighed after the locks, each statement seeing what committed
	 * before it began. */
	if (!axis_db_conn_exec(conn, "SELECT u.id, a.id IS NOT NULL, coalesce(a.title_id, 0),"
	        " coalesce(a.follow_id = $2::bigint, false),"
	        " EXISTS (SELECT 1 FROM music_file f WHERE f.album_id = u.id),"
	        " EXISTS (SELECT 1 FROM music_grab g WHERE g.album_id = u.id AND g.closed_at IS NULL)"
	        " FROM unnest($1::bigint[]) WITH ORDINALITY AS u (id, n) LEFT JOIN music_album a ON a.id = u.id"
	        " ORDER BY u.n", 2, params, &states, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(states); i++) {
		g_autofree gchar *label = NULL;
		AxisMusicFollowAlbum *kept;
		gboolean there = FALSE;
		gboolean its = FALSE;
		gboolean files = FALSE;
		gboolean flight = FALSE;
		gint64 album_id = int_of(states, i, 0);
		gint64 title_id = int_of(states, i, 2);
		const gchar *why;

		axis_db_result_get_boolean(states, i, 1, &there);
		axis_db_result_get_boolean(states, i, 3, &its);
		axis_db_result_get_boolean(states, i, 4, &files);
		axis_db_result_get_boolean(states, i, 5, &flight);
		/* Gone already: nothing to remove, and nothing to say of it. */
		if (!there)
			continue;
		label = axis_music_label_of(conn, title_id, error);
		if (label == NULL)
			return FALSE;
		why = files ? "it has a file now, so it stays" :
			flight ? "a download of it is under way now, so it stays" :
			!its ? "it is no longer an album this follow added, so it stays" : NULL;
		if (why == NULL) {
			if (!axis_music_remove_on(self, conn, album_id, title_id, label, text, work->user, error))
				return FALSE;
			work->removed++;
			continue;
		}
		kept = g_new0(AxisMusicFollowAlbum, 1);
		kept->album_id = album_id;
		kept->label = g_steal_pointer(&label);
		kept->why = g_strdup(why);
		g_ptr_array_add(work->kept, kept);
	}
	return TRUE;
}

static gboolean
stop_on(
	AxisMusic   *self,
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	StopWork *work = data;
	g_autoptr(AxisDbResult) found = NULL;
	g_autofree gchar *artist_id = g_strdup_printf("%" G_GINT64_FORMAT, work->artist_id);
	g_autofree gchar *follow_text = NULL;
	g_autofree gchar *name = NULL;
	g_autofree gchar *words = NULL;
	const gchar *params[1];
	gint64 follow_id;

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
	if (work->remove && !remove_listed(self, conn, work, follow_id, name, error))
		return FALSE;
	params[0] = follow_text;
	if (!axis_db_conn_exec(conn, "DELETE FROM music_follow WHERE id = $1::bigint", 1, params, NULL, error) ||
	    !axis_music_artists_settle(conn, error))
		return FALSE;
	if (!work->remove)
		words = g_strdup("No longer followed. The albums it added stay; no file was touched.");
	else if (work->kept->len == 0)
		words = g_strdup_printf("No longer followed. The %u albums it added that had no file were removed; no file "
			"was touched.", work->removed);
	else
		words = g_strdup_printf("No longer followed. %u of the albums it added that had no file were removed; %u "
			"that the confirmation listed stay, as they have a file or a download now; no file was touched.",
			work->removed, work->kept->len);
	return axis_music_store_event(conn, 0, 0, name, "unfollowed", words, work->user, 0, 0, error);
}

gboolean
axis_music_follow_stop(
	AxisMusic     *self,
	gint64         artist_id,
	gboolean       remove,
	const GArray  *listed,
	const gchar   *user,
	guint         *removed,
	GPtrArray    **kept,
	GError       **error
){
	g_autoptr(GPtrArray) stayed = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_follow_album_free);
	StopWork work;
	gboolean ok;

	g_return_val_if_fail(self != NULL, FALSE);

	if (removed != NULL)
		*removed = 0;
	if (kept != NULL)
		*kept = NULL;
	memset(&work, 0, sizeof(work));
	work.artist_id = artist_id;
	work.remove = remove;
	work.listed = listed;
	work.user = user;
	work.kept = stayed;
	ok = axis_music_in_transaction(self, stop_on, &work, error);
	if (!ok)
		return FALSE;
	if (removed != NULL)
		*removed = work.removed;
	if (kept != NULL)
		*kept = g_steal_pointer(&stayed);
	g_message("music: artist %" G_GINT64_FORMAT " no longer followed (%u albums removed, %u listed kept)", artist_id,
		work.removed, work.kept->len);
	return TRUE;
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

void
axis_music_set_follow_hook(
	AxisMusic            *self,
	AxisMusicFollowHook   hook,
	gpointer              data
){
	g_return_if_fail(self != NULL);
	self->follow_hook = hook;
	self->follow_hook_data = data;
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
	TRIED_FAILED,	/* the read failed for this artist: it counts */
	TRIED_TURN,	/* it failed with MusicBrainz not answering: its turn is
			 * taken, and whether it counts is known later */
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
	static const gchar *const words[] = { "read", "failed", "turn", "used" };
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, follow_id);
	g_autofree gchar *count = g_strdup_printf("%u", requests);
	g_autofree gchar *said = why != NULL ? g_utf8_substring(why, 0, MIN(g_utf8_strlen(why, -1), 900)) : NULL;
	const gchar *params[4];

	params[0] = id;
	params[1] = count;
	params[2] = words[tried];
	params[3] = said;
	/* What was sent in the last hour adds up (a second try in it adds to
	 * the first); older, it starts again.  A read of its own that failed
	 * is its turn: it goes to the back of the line, and is tried again
	 * after a while.  The failures in a row date from the first. */
	return axis_db_conn_exec(conn, "UPDATE music_follow SET"
		" tried_requests = CASE WHEN tried_at > now() - interval '1 hour' THEN tried_requests + $2::integer"
		"  ELSE $2::integer END, tried_at = now(),"
		" read_at = CASE WHEN $3 = 'read' THEN now() ELSE read_at END,"
		" failed_at = CASE WHEN $3 = 'read' THEN NULL WHEN $3 IN ('failed', 'turn') THEN now() ELSE failed_at END,"
		" failures = CASE WHEN $3 = 'read' THEN 0 WHEN $3 = 'failed' THEN failures + 1 ELSE failures END,"
		" failing_since = CASE WHEN $3 = 'read' THEN NULL WHEN $3 = 'failed' THEN coalesce(failing_since, now())"
		"  ELSE failing_since END,"
		" failed_why = CASE WHEN $3 = 'read' THEN NULL WHEN $3 = 'failed' THEN coalesce($4, 'it did not answer')"
		"  ELSE failed_why END WHERE id = $1::bigint", 4, params, NULL, error);
}

typedef struct
{
	const Due        *due;
	const GPtrArray  *candidates;	/* AxisMetaTitle of the list read, of the types taken */
	guint             requests;
	guint             added;
	guint             held;		/* the same album as one refused or had */
	gboolean          gone;		/* the follow ended while it was read */
} AddWork;

/* The albums of the list just read that the follow adds, in one transaction
 * with the note that it was read: of a chosen type (the candidates), first
 * released after the follow's day (a date given only to the month or the
 * year counts from its first day), not managed, not refused by one of their
 * ids, and not the same album as one the artist refused, one Axis manages
 * of the artist, or one added before it in this read (a second release
 * group of one album). */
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
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GArray) known = same_list_new();
	g_autoptr(GHashTable) titles = g_hash_table_new(g_int64_hash, g_int64_equal);
	g_autoptr(GHashTable) refused = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	g_autofree gchar *follow = g_strdup_printf("%" G_GINT64_FORMAT, work->due->id);
	g_autofree gchar *id_list = NULL;
	const gchar *params[2];
	guint i;

	params[0] = follow;
	/* A follow that ended while it was read adds nothing. */
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_follow WHERE id = $1::bigint FOR UPDATE", 1, params, &locked,
	        error))
		return FALSE;
	if (axis_db_result_get_n_rows(locked) == 0) {
		work->gone = TRUE;
		return TRUE;
	}
	for (i = 0; i < work->candidates->len; i++) {
		AxisMetaTitle *title = g_ptr_array_index(work->candidates, i);

		g_array_append_val(ids, title->id);
		g_hash_table_insert(titles, &title->id, title);
	}
	id_list = id_array(ids);
	params[0] = id_list;
	params[1] = work->due->since;
	if (!axis_db_conn_exec(conn, "SELECT t.id FROM meta_title t WHERE t.id = ANY($1::bigint[]) AND t.kind = 'album'"
	        " AND t.release_date > $2::date"
	        " AND NOT EXISTS (SELECT 1 FROM music_album a WHERE a.title_id = t.id)"
	        " ORDER BY t.release_date, t.id", 2, params, &found, error) ||
	    !refused_by_id(conn, ids, refused, error) || !refused_albums(conn, work->due->artist_id, known, error) ||
	    !managed_albums(conn, work->due->artist_id, known, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(found); i++) {
		g_autoptr(GError) local = NULL;
		gint64 title_id = int_of(found, i, 0);
		const AxisMetaTitle *title = g_hash_table_lookup(titles, &title_id);
		AxisMusicAdd add;
		gint64 album_id = 0;
		Same same;

		if (title == NULL || g_hash_table_contains(refused, &title_id))
			continue;
		same_of_title(title, &same);
		if (same_in(known, &same) != NULL) {
			work->held++;
			same_clear(&same);
			continue;
		}
		memset(&add, 0, sizeof(add));
		add.title_id = title_id;
		add.profile_id = work->due->profile_id;
		add.root_id = work->due->root_id;
		add.how = "follow";
		add.follow_id = work->due->id;
		if (axis_music_add_on(self, conn, &add, NULL, &album_id, &local)) {
			work->added++;
			/* A second group of the same album, later in this read, is held. */
			g_array_append_val(known, same);
			continue;
		}
		same_clear(&same);
		if (g_error_matches(local, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXISTS))
			continue;
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	return axis_music_artists_settle(conn, error) && note_try(conn, work->due->id, work->requests, TRIED_READ, NULL, error);
}

/* Of the list just read (@read_ids), the stored albums whose type @types
 * takes. */
static gboolean
candidates_of(
	AxisMusic     *self,
	const GArray  *read_ids,
	guint          types,
	GPtrArray    **candidates,
	GError       **error
){
	g_autoptr(GPtrArray) titles = NULL;
	guint i;

	*candidates = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
	if (!axis_meta_load_titles(self->meta, (GArray *)read_ids, &titles, error))
		return FALSE;
	for (i = 0; i < titles->len; i++) {
		AxisMetaTitle *title = g_ptr_array_index(titles, i);

		if (title->kind == AXIS_META_KIND_ALBUM && (types & (1u << group_of_title(title))) != 0)
			g_ptr_array_add(*candidates, g_ptr_array_steal_index(titles, i--));
	}
	return TRUE;
}

/* The follows to read now: those whose day has come (or whose retry after a
 * failure of their own), the least recently read first, a read that failed
 * counting as a turn.  *@share: a day's share of all of them; *@due may hold
 * AXIS_MUSIC_FOLLOW_PROVIDER_DOWN_AFTER more, the next in line, which are
 * read only to tell whether a failure was MusicBrainz's. */
static gboolean
due_follows(
	AxisMusic   *self,
	guint       *following,
	guint       *share,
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
	*share = (guint)MAX(1, (total + 23) / 24);
	limit = g_strdup_printf("%u", *share + AXIS_MUSIC_FOLLOW_PROVIDER_DOWN_AFTER);
	params[0] = limit;
	if (!axis_db_pool_exec(self->pool, "SELECT id, artist_id, types, profile_id, coalesce(root_id, 0), since::text"
	        " FROM music_follow WHERE (failed_at IS NULL AND (read_at IS NULL"
	        "  OR read_at <= now() - make_interval(secs => " G_STRINGIFY(AXIS_MUSIC_FOLLOW_READ_EVERY_S) ")))"
	        " OR failed_at <= now() - make_interval(secs => " G_STRINGIFY(AXIS_MUSIC_FOLLOW_RETRY_AFTER_S) ")"
	        " ORDER BY greatest(read_at, failed_at) NULLS FIRST, id LIMIT $1::bigint", 1, params, &result, error))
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

/* What a failed read says of whom it is. */
typedef enum
{
	BLAME_ARTIST,	/* MusicBrainz answered, and not for this artist: it counts */
	BLAME_UNSURE,	/* MusicBrainz did not answer this artist's request */
	BLAME_PROVIDER	/* MusicBrainz asked to be left alone, or was not asked */
} Blame;

static Blame
blame_of(
	const GError *error,
	guint         requests,
	guint         status
){
	/* No such artist, at MusicBrainz or (stopped meanwhile) in the store. */
	if (g_error_matches(error, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND))
		return BLAME_ARTIST;
	/* MusicBrainz paused, off or held back after its failures, the
	 * provider not there, or a key refused: nothing of this artist reached
	 * it, or nothing would. */
	if (requests == 0 || status == 401 || status == 403 ||
	    g_error_matches(error, AXIS_META_ERROR, AXIS_META_ERROR_RATE_LIMITED) ||
	    g_error_matches(error, AXIS_META_ERROR, AXIS_META_ERROR_NO_KEY) ||
	    g_error_matches(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID))
		return BLAME_PROVIDER;
	if (g_error_matches(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE)) {
		/* It answered, and refused this question (a 400): this artist's. */
		if (status >= 400 && status < 500)
			return BLAME_ARTIST;
		/* A 5xx, a time-out, a refused connection: this artist's, unless
		 * the next follow fails the same way. */
		return BLAME_UNSURE;
	}
	/* An answer that cannot be read, the store. */
	return BLAME_ARTIST;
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

/* A read that failed with MusicBrainz not answering, whose blame waits for
 * the next read. */
typedef struct
{
	gint64  follow_id;
	gint64  artist_id;
	gchar  *why;
} Unsure;

static void
unsure_clear(gpointer data)
{
	Unsure *unsure = data;

	g_clear_pointer(&unsure->why, g_free);
}

/* The unsure failures, now known: as their artists' (each counts against
 * its follow), or as MusicBrainz's (none counts; their turns stay taken). */
static gboolean
settle_unsure(
	AxisMusic               *self,
	GArray                  *unsure,
	gboolean                 theirs,
	AxisMusicRefreshReport  *report,
	GError                 **error
){
	guint i;

	for (i = 0; theirs && i < unsure->len; i++) {
		const Unsure *one = &g_array_index(unsure, Unsure, i);

		g_message("music: the albums of followed artist %" G_GINT64_FORMAT " were not read: %s", one->artist_id,
			one->why);
		if (!note_try_alone(self, one->follow_id, 0, TRIED_FAILED, one->why, error))
			return FALSE;
		report->failed++;
	}
	g_array_set_size(unsure, 0);
	return TRUE;
}

gboolean
axis_music_run_refresh_follows(
	AxisMusic               *self,
	GCancellable            *cancellable,
	AxisMusicRefreshReport  *report,
	GError                 **error
){
	g_autoptr(GPtrArray) due = NULL;
	g_autoptr(GArray) unsure = g_array_new(FALSE, TRUE, sizeof(Unsure));
	gint64 begun = g_get_monotonic_time();
	guint allowed = hour_allowed(self);
	guint share = 0;
	guint used = 0;
	guint i;

	g_return_val_if_fail(self != NULL && report != NULL, FALSE);

	g_array_set_clear_func(unsure, unsure_clear);
	memset(report, 0, sizeof(*report));
	if (!due_follows(self, &report->following, &share, &due, error) || !used_in_the_hour(self, &used, error))
		return FALSE;
	report->due = MIN(due->len, share);
	for (i = 0; i < due->len; i++) {
		const Due *item = g_ptr_array_index(due, i);
		g_autoptr(GArray) read_ids = NULL;
		g_autoptr(GPtrArray) candidates = NULL;
		g_autoptr(GError) local = NULL;
		AxisMetaMusicRead read;
		AddWork work;
		guint requests;
		guint status;
		gboolean ok;

		/* Past the day's share, a follow is read only to tell whether the
		 * failure before it was MusicBrainz's. */
		if (i >= share && unsure->len == 0)
			break;
		if (cancellable != NULL && g_cancellable_is_cancelled(cancellable)) {
			g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_CANCELLED, "the daemon is stopping");
			return FALSE;
		}
		if (used >= allowed || g_get_monotonic_time() - begun > (gint64)AXIS_MUSIC_REFRESH_RUN_BUDGET_S * G_USEC_PER_SEC) {
			report->cut = i < report->due ? report->due - i : 0;
			break;
		}
		memset(&read, 0, sizeof(read));
		ok = axis_meta_music_fetch_artist_albums_within(self->meta, item->artist_id, cancellable, allowed - used,
			&read_ids, &read, &local);
		requests = read.requests;
		status = read.status;
		axis_meta_music_read_clear(&read);
		used += requests;
		report->requests += requests;
		if (!ok) {
			g_autofree gchar *why = NULL;
			Blame blame;

			if (g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_CANCELLED)) {
				(void)note_try_alone(self, item->id, requests, TRIED_USED, NULL, NULL);
				g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_CANCELLED, "the daemon is stopping");
				return FALSE;
			}
			/* The share used up: nothing is held against the follow, which
			 * keeps its place, and nothing more is asked in this run. */
			if (g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_SHARE)) {
				if (!note_try_alone(self, item->id, requests, TRIED_USED, NULL, error))
					return FALSE;
				report->cut = i < report->due ? report->due - i : 0;
				break;
			}
			why = g_strdup_printf("%s%s", local->message, g_str_has_suffix(local->message, ".") ? "" : ".");
			blame = blame_of(local, requests, status);
			/* MusicBrainz asking to be left alone, or not asked: the run
			 * stops, and the reads before that did not answer were its
			 * failures too. */
			if (blame == BLAME_PROVIDER) {
				if (!note_try_alone(self, item->id, requests, TRIED_USED, NULL, error) ||
				    !settle_unsure(self, unsure, FALSE, report, error))
					return FALSE;
				report->stopped = TRUE;
				break;
			}
			if (blame == BLAME_UNSURE) {
				Unsure one;

				if (!note_try_alone(self, item->id, requests, TRIED_TURN, NULL, error))
					return FALSE;
				one.follow_id = item->id;
				one.artist_id = item->artist_id;
				one.why = g_steal_pointer(&why);
				g_array_append_val(unsure, one);
				/* Several follows in a row: MusicBrainz's, not theirs. */
				if (unsure->len >= AXIS_MUSIC_FOLLOW_PROVIDER_DOWN_AFTER) {
					g_message("music: MusicBrainz did not answer the reads of %u followed artists in a row; the "
						"refresh stops until its next run", unsure->len);
					if (!settle_unsure(self, unsure, FALSE, report, error))
						return FALSE;
					report->stopped = TRUE;
					break;
				}
				continue;
			}
			/* It answered, and not for this artist: the reads before that
			 * did not answer were their artists' failures.  (The store
			 * failing says nothing of MusicBrainz.) */
			g_message("music: the albums of followed artist %" G_GINT64_FORMAT " were not read: %s",
				item->artist_id, local->message);
			if (!note_try_alone(self, item->id, requests, TRIED_FAILED, why, error))
				return FALSE;
			report->failed++;
			if (!g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_FAILED) &&
			    !settle_unsure(self, unsure, TRUE, report, error))
				return FALSE;
			continue;
		}
		/* MusicBrainz answered this one: the failures before it were their
		 * artists'. */
		if (!settle_unsure(self, unsure, TRUE, report, error) ||
		    !candidates_of(self, read_ids, item->types, &candidates, error))
			return FALSE;
		if (self->follow_hook != NULL)
			self->follow_hook(self, item->id, self->follow_hook_data);
		memset(&work, 0, sizeof(work));
		work.due = item;
		work.candidates = candidates;
		work.requests = requests;
		if (!axis_music_in_transaction(self, add_new_on, &work, error))
			return FALSE;
		if (work.gone)
			continue;
		report->read++;
		report->added += work.added;
		if (work.added > 0 || work.held > 0)
			g_message("music: %u albums added by the follow of artist %" G_GINT64_FORMAT ", %u held back as the same "
				"album as one refused or had", work.added, item->artist_id, work.held);
	}
	/* Unsure at the end, with no read after them to tell: their artists'. */
	return settle_unsure(self, unsure, TRUE, report, error);
}
