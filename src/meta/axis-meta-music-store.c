/*
 * axis-meta-music-store.c - the music catalogue in the metadata store:
 * artists, an album's own facts and credit, its releases with their media,
 * tracks and recordings, and its reference release
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 1a; migration music_catalogue.)  Every write
 * takes the store's title lock (AXIS_META_TITLE_LOCK) in its transaction, as
 * a title's does, so that two answers about one album or one artist are
 * stored one after the other.
 */

#include "meta/axis-meta-private.h"

#include <string.h>

#include "db/axis-db-result.h"
#include "meta/axis-meta-music.h"

#define EPOCH_US(column) "coalesce((extract(epoch FROM " column ") * 1000000)::bigint, 0)"

/* The most former ids an artist keeps (the check meta_music_artist_former). */
#define MAX_FORMER 16

static gint64
result_int(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	if (!axis_db_result_get_int64(result, row, column, &value))
		return 0;
	return value;
}

static gchar *
result_text(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	const gchar *text = axis_db_result_get_text(result, row, column);

	return text != NULL ? g_strdup(text) : NULL;
}

static gboolean
result_bool(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gboolean value = FALSE;

	axis_db_result_get_boolean(result, row, column, &value);
	return value;
}

static gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

/* A length of milliseconds, %NULL for unknown. */
static gchar *
length_text(gint64 length_ms)
{
	return length_ms > 0 ? int_text(length_ms) : NULL;
}

static gboolean
lock(
	AxisDbConn  *conn,
	GError     **error
){
	g_autofree gchar *key = int_text(AXIS_META_TITLE_LOCK);
	const gchar *params[1];

	params[0] = key;
	return axis_db_conn_exec(conn, "SELECT pg_advisory_xact_lock($1::bigint)", 1, params, NULL, error);
}

/* Runs @body in a transaction of its own. */
static gboolean
in_transaction(
	AxisDbConn  *conn,
	gboolean   (*body)(AxisDbConn *conn, gpointer data, GError **error),
	gpointer     data,
	GError     **error
){
	if (!axis_db_conn_begin(conn, error))
		return FALSE;
	if (!lock(conn, error) || !body(conn, data, error)) {
		axis_db_conn_rollback(conn, NULL);
		return FALSE;
	}
	return axis_db_conn_commit(conn, error);
}

/* ── Artists ────────────────────────────────────────────────────── */

/* The stored artist of @mbid (its own or a former id), or 0. */
static gboolean
artist_find(
	AxisDbConn   *conn,
	const gchar  *mbid,
	gint64       *id,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[1];

	*id = 0;
	params[0] = mbid;
	/* Containment, which the index meta_music_artist_former answers. */
	if (!axis_db_conn_exec(conn, "SELECT id FROM meta_music_artist WHERE mbid = $1 OR former_mbids @> ARRAY[$1::text]"
	        " ORDER BY mbid = $1 DESC, id LIMIT 1", 1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) > 0)
		*id = result_int(result, 0, 0);
	return TRUE;
}

/* The artist of a credit, as a credit names it: added, or its name brought
 * up to date. */
static gboolean
credit_artist(
	AxisDbConn                 *conn,
	const AxisMetaMusicCredit  *credit,
	gint64                     *id,
	GError                    **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id_text = NULL;
	const gchar *params[5];

	if (!artist_find(conn, credit->artist_mbid, id, error))
		return FALSE;
	params[0] = credit->artist_mbid;
	params[1] = credit->artist_name;
	params[2] = credit->artist_sort_name;
	params[3] = credit->artist_disambiguation;
	if (*id != 0) {
		id_text = int_text(*id);
		params[0] = id_text;
		return axis_db_conn_exec(conn, "UPDATE meta_music_artist SET name = $2, sort_name = coalesce($3, sort_name),"
			" disambiguation = coalesce($4, disambiguation) WHERE id = $1::bigint", 4, params, NULL, error);
	}
	if (!axis_db_conn_exec(conn, "INSERT INTO meta_music_artist (mbid, name, sort_name, disambiguation)"
	        " VALUES ($1, $2, $3, $4) RETURNING id", 4, params, &result, error))
		return FALSE;
	*id = result_int(result, 0, 0);
	return TRUE;
}

/* @credits as the credit of the one owner @column = @owner: those stored
 * replaced. */
static gboolean
store_credits(
	AxisDbConn       *conn,
	const gchar      *column,
	const gchar      *owner,
	const GPtrArray  *credits,
	GError          **error
){
	g_autofree gchar *drop = g_strdup_printf("DELETE FROM meta_music_credit WHERE %s = $1::bigint", column);
	g_autofree gchar *add = g_strdup_printf("INSERT INTO meta_music_credit (%s, position, artist_id, credited,"
		" join_phrase) VALUES ($1::bigint, $2::integer, $3::bigint, $4, $5)", column);
	const gchar *params[5];
	guint i;

	params[0] = owner;
	if (!axis_db_conn_exec(conn, drop, 1, params, NULL, error))
		return FALSE;
	for (i = 0; credits != NULL && i < credits->len; i++) {
		const AxisMetaMusicCredit *credit = g_ptr_array_index(credits, i);
		g_autofree gchar *position = int_text(i);
		g_autofree gchar *artist = NULL;
		gint64 artist_id = 0;

		if (!credit_artist(conn, credit, &artist_id, error))
			return FALSE;
		artist = int_text(artist_id);
		params[1] = position;
		params[2] = artist;
		params[3] = credit->credited;
		params[4] = credit->join;
		if (!axis_db_conn_exec(conn, add, 5, params, NULL, error))
			return FALSE;
	}
	return TRUE;
}

typedef struct
{
	const AxisMetaMusicArtist *artist;
	const gchar               *asked;
	gint64                     id;
} ArtistStore;

static gboolean
store_artist_body(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	ArtistStore *store = data;
	const AxisMetaMusicArtist *artist = store->artist;
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id_text = NULL;
	g_autofree gchar *other = NULL;
	const gchar *params[10];
	gint64 asked_id = 0;

	if (!artist_find(conn, artist->mbid, &store->id, error))
		return FALSE;
	/* Asked for an id MusicBrainz merged into this one: the artist stored
	 * under the old id is this one, and keeps it among its former ids. */
	if (store->asked != NULL && strcmp(store->asked, artist->mbid) != 0) {
		if (!artist_find(conn, store->asked, &asked_id, error))
			return FALSE;
		if (store->id == 0)
			store->id = asked_id;
	}
	params[0] = artist->mbid;
	params[1] = artist->name;
	params[2] = artist->sort_name;
	params[3] = artist->disambiguation;
	params[4] = artist->type;
	params[5] = artist->country;
	params[6] = artist->detail ? "true" : "false";
	params[7] = store->asked != NULL && strcmp(store->asked, artist->mbid) != 0 ? store->asked : NULL;
	if (store->id == 0) {
		if (!axis_db_conn_exec(conn, "INSERT INTO meta_music_artist (mbid, name, sort_name, disambiguation, type,"
		        " country, detail_fetched_at, former_mbids) VALUES ($1, $2, $3, $4, $5, $6,"
		        " CASE WHEN $7::boolean THEN now() END, CASE WHEN $8::text IS NULL THEN '{}'::text[] ELSE ARRAY[$8] END)"
		        " RETURNING id", 8, params, &result, error))
			return FALSE;
		store->id = result_int(result, 0, 0);
		return TRUE;
	}
	id_text = int_text(store->id);
	params[8] = id_text;
	/* Two rows that turn out to be one artist: the other's credits are this
	 * one's, and it goes, its ids among this one's former ids. */
	if (asked_id != 0 && asked_id != store->id) {
		other = int_text(asked_id);
		params[9] = other;
		if (!axis_db_conn_exec(conn, "UPDATE meta_music_credit SET artist_id = $1::bigint WHERE artist_id = $2::bigint",
		        2, params + 8, NULL, error))
			return FALSE;
	} else {
		params[9] = "0";
	}
	/* A search's answer gives no less than a look-up's, but a look-up says
	 * the artist was looked at.  The former ids by one rule: those kept,
	 * the id the row had (when the answer names it by another), then the
	 * other row's former ids and its own, then the id asked for, each once
	 * where it first comes and never the artist's own; the last MAX_FORMER
	 * of them. */
	if (!axis_db_conn_exec(conn, "WITH other AS (DELETE FROM meta_music_artist WHERE id = $10::bigint"
	        "  AND id <> $9::bigint RETURNING mbid, former_mbids)"
	        " UPDATE meta_music_artist k SET mbid = $1, name = $2, sort_name = $3,"
	        " disambiguation = $4, type = coalesce($5, type), country = coalesce($6, country), fetched_at = now(),"
	        " detail_fetched_at = CASE WHEN $7::boolean THEN now() ELSE detail_fetched_at END,"
	        " former_mbids = ARRAY(SELECT f.m FROM (SELECT u.m, min(u.n) AS n FROM unnest(k.former_mbids"
	        "  || ARRAY[k.mbid] || coalesce((SELECT o.former_mbids || o.mbid FROM other o), '{}'::text[])"
	        "  || ARRAY[$8::text])"
	        "  WITH ORDINALITY AS u(m, n) WHERE u.m IS NOT NULL AND u.m <> $1 GROUP BY u.m"
	        "  ORDER BY min(u.n) DESC LIMIT " G_STRINGIFY(MAX_FORMER) ") f ORDER BY f.n)"
	        " WHERE id = $9::bigint", 10, params, NULL, error))
		return FALSE;
	return TRUE;
}

gboolean
axis_meta_music_store_artist(
	AxisDbConn                 *conn,
	const AxisMetaMusicArtist  *artist,
	const gchar                *asked,
	gint64                     *id,
	GError                    **error
){
	ArtistStore store;

	store.artist = artist;
	store.asked = asked;
	store.id = 0;
	if (!in_transaction(conn, store_artist_body, &store, error))
		return FALSE;
	if (id != NULL)
		*id = store.id;
	return TRUE;
}

gboolean
axis_meta_music_store_artist_groups(
	AxisDbConn   *conn,
	gint64        artist_id,
	gboolean      whole,
	GError      **error
){
	g_autofree gchar *id_text = int_text(artist_id);
	const gchar *params[2];

	params[0] = id_text;
	params[1] = whole ? "true" : "false";
	return axis_db_conn_exec(conn, "UPDATE meta_music_artist SET groups_fetched_at = now(), groups_whole = $2::boolean"
		" WHERE id = $1::bigint", 2, params, NULL, error);
}

#define ARTIST_COLUMNS \
	"id, mbid, name, sort_name, disambiguation, type, country, " EPOCH_US("fetched_at") ", " \
	EPOCH_US("groups_fetched_at") ", groups_whole, detail_fetched_at IS NOT NULL"

static AxisMetaMusicArtist *
artist_from_row(
	AxisDbResult *result,
	guint         row
){
	AxisMetaMusicArtist *artist = axis_meta_music_artist_new();

	artist->id = result_int(result, row, 0);
	artist->mbid = result_text(result, row, 1);
	artist->name = result_text(result, row, 2);
	artist->sort_name = result_text(result, row, 3);
	artist->disambiguation = result_text(result, row, 4);
	artist->type = result_text(result, row, 5);
	artist->country = result_text(result, row, 6);
	artist->fetched_us = result_int(result, row, 7);
	artist->groups_fetched_us = result_int(result, row, 8);
	artist->groups_whole = result_bool(result, row, 9);
	artist->detail = result_bool(result, row, 10);
	return artist;
}

gboolean
axis_meta_music_store_load_artist(
	AxisDbConn            *conn,
	gint64                 id,
	const gchar           *mbid,
	AxisMetaMusicArtist  **artist,
	GError               **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id_text = int_text(id);
	const gchar *params[2];

	*artist = NULL;
	params[0] = id_text;
	params[1] = mbid;
	if (!axis_db_conn_exec(conn, "SELECT " ARTIST_COLUMNS " FROM meta_music_artist WHERE id = $1::bigint"
	        " OR mbid = $2 OR former_mbids @> ARRAY[$2::text] ORDER BY id = $1::bigint DESC, mbid = $2 DESC LIMIT 1", 2,
	        params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) > 0)
		*artist = artist_from_row(result, 0);
	return TRUE;
}

gboolean
axis_meta_music_store_load_artists(
	AxisDbConn  *conn,
	GArray      *ids,
	GPtrArray  **artists,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *array = axis_meta_sql_int_array(ids);
	const gchar *params[1];
	GPtrArray *ordered = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_music_artist_free);
	guint i;
	guint j;

	*artists = NULL;
	params[0] = array;
	if (!axis_db_conn_exec(conn, "SELECT " ARTIST_COLUMNS " FROM meta_music_artist WHERE id = ANY ($1::bigint[])", 1,
	        params, &result, error)) {
		g_ptr_array_unref(ordered);
		return FALSE;
	}
	for (i = 0; ids != NULL && i < ids->len; i++) {
		for (j = 0; j < axis_db_result_get_n_rows(result); j++) {
			if (result_int(result, j, 0) == g_array_index(ids, gint64, i)) {
				g_ptr_array_add(ordered, artist_from_row(result, j));
				break;
			}
		}
	}
	*artists = ordered;
	return TRUE;
}

gboolean
axis_meta_music_store_artist_albums(
	AxisDbConn  *conn,
	gint64       artist_id,
	GArray     **title_ids,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id_text = int_text(artist_id);
	const gchar *params[1];
	GArray *ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	guint i;

	*title_ids = NULL;
	params[0] = id_text;
	/* Every album whose credit names the artist (A4), the first out
	 * first. */
	if (!axis_db_conn_exec(conn, "SELECT DISTINCT t.id, t.release_date, t.title FROM meta_music_credit c"
	        " JOIN meta_title t ON t.id = c.title_id WHERE c.artist_id = $1::bigint AND t.kind = 'album'"
	        " ORDER BY t.release_date NULLS LAST, t.title, t.id LIMIT 2000", 1, params, &result, error)) {
		g_array_unref(ids);
		return FALSE;
	}
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		gint64 id = result_int(result, i, 0);

		g_array_append_val(ids, id);
	}
	*title_ids = ids;
	return TRUE;
}

/* ── An album's part ────────────────────────────────────────────── */

/* The album's cover: its reference release's front when the Cover Art
 * Archive holds one, else the release group's. */
static gboolean
store_cover(
	AxisDbConn   *conn,
	const gchar  *id_text,
	GError      **error
){
	const gchar *params[1];

	params[0] = id_text;
	return axis_db_conn_exec(conn, "UPDATE meta_title t SET poster_ref = coalesce((SELECT '/release/' || r.mbid"
		" FROM meta_music_group g JOIN meta_music_release r ON r.id = g.reference_release_id"
		" WHERE g.title_id = t.id AND r.has_front AND NOT r.gone), '/release-group/' || t.provider_id)"
		" WHERE t.id = $1::bigint AND t.kind = 'album'", 1, params, NULL, error);
}

gboolean
axis_meta_music_store_album(
	AxisDbConn           *conn,
	const gchar          *id_text,
	const AxisMetaTitle  *title,
	gboolean              record,
	GError              **error
){
	const AxisMetaAlbum *album = title->album;

	if (album != NULL && record) {
		g_autofree gchar *secondary = album->secondary_types != NULL ?
			axis_meta_sql_text_array(album->secondary_types) : NULL;
		const gchar *params[5];

		params[0] = id_text;
		params[1] = album->primary_type;
		params[2] = secondary;
		params[3] = album->disambiguation;
		params[4] = title->release_date != NULL ? axis_meta_date_precision_to_string(album->precision) : NULL;
		if (!axis_db_conn_exec(conn, "INSERT INTO meta_music_group (title_id, primary_type, secondary_types,"
		        " disambiguation) VALUES ($1::bigint, $2, coalesce($3::text[], '{}'), $4)"
		        " ON CONFLICT (title_id) DO UPDATE SET primary_type = EXCLUDED.primary_type,"
		        " secondary_types = coalesce($3::text[], meta_music_group.secondary_types),"
		        " disambiguation = EXCLUDED.disambiguation", 4, params, NULL, error))
			return FALSE;
		/* The precision goes with the date: taken where the title's update
		 * took this answer's date (a full record's, or any while no full
		 * record was stored), else left as it is. */
		if (params[4] != NULL) {
			const gchar *precision[3];

			precision[0] = id_text;
			precision[1] = params[4];
			precision[2] = title->detail ? "true" : "false";
			if (!axis_db_conn_exec(conn, "UPDATE meta_title SET date_precision = $2"
			        " WHERE id = $1::bigint AND release_date IS NOT NULL"
			        " AND ($3::boolean OR detail_fetched_at IS NULL)", 3, precision, NULL, error))
				return FALSE;
		}
		if (album->credits != NULL && !store_credits(conn, "title_id", id_text, album->credits, error))
			return FALSE;
	} else {
		const gchar *params[1];

		params[0] = id_text;
		if (!axis_db_conn_exec(conn, "INSERT INTO meta_music_group (title_id) VALUES ($1::bigint)"
		        " ON CONFLICT (title_id) DO NOTHING", 1, params, NULL, error))
			return FALSE;
	}
	return store_cover(conn, id_text, error);
}

/* ── Releases ───────────────────────────────────────────────────── */

static gboolean
store_recording(
	AxisDbConn                *conn,
	const AxisMetaMusicTrack  *track,
	gint64                    *id,
	GError                   **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *length = length_text(track->recording_length_ms);
	g_autofree gchar *isrcs = track->isrcs != NULL ? axis_meta_sql_text_array(track->isrcs) : NULL;
	const gchar *params[4];

	params[0] = track->recording_mbid;
	params[1] = track->recording_title;
	params[2] = length;
	params[3] = isrcs;
	if (!axis_db_conn_exec(conn, "INSERT INTO meta_music_recording (mbid, title, length_ms, isrcs)"
	        " VALUES ($1, $2, $3::integer, coalesce($4::text[], '{}'))"
	        " ON CONFLICT (mbid) DO UPDATE SET title = EXCLUDED.title,"
	        " length_ms = coalesce(EXCLUDED.length_ms, meta_music_recording.length_ms),"
	        " isrcs = coalesce($4::text[], meta_music_recording.isrcs), fetched_at = now() RETURNING id", 4, params,
	        &result, error))
		return FALSE;
	*id = result_int(result, 0, 0);
	return TRUE;
}

/* Whether two credits read the same. */
static gboolean
same_credit(
	const GPtrArray *a,
	const GPtrArray *b
){
	g_autofree gchar *one = axis_meta_music_credit_line(a);
	g_autofree gchar *two = axis_meta_music_credit_line(b);

	return g_strcmp0(one, two) == 0;
}

static gboolean
store_release(
	AxisDbConn                  *conn,
	const gchar                 *title_id,
	const AxisMetaMusicRelease  *release,
	GError                     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GPtrArray) positions = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) track_ids = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *release_id = NULL;
	g_autofree gchar *media = int_text(release->media->len);
	g_autofree gchar *tracks = int_text(axis_meta_music_release_tracks(release));
	g_autofree gchar *position_array = NULL;
	g_autofree gchar *track_array = NULL;
	const gchar *params[17];
	guint i;
	guint j;

	params[0] = release->mbid;
	params[1] = title_id;
	params[2] = release->title;
	params[3] = release->status;
	params[4] = release->date;
	params[5] = release->date != NULL ? axis_meta_date_precision_to_string(release->precision) : NULL;
	params[6] = release->country;
	params[7] = release->barcode;
	params[8] = release->label;
	params[9] = release->catalogue;
	params[10] = release->disambiguation;
	params[11] = media;
	params[12] = tracks;
	params[13] = axis_meta_music_release_audio_only(release) ? "true" : "false";
	params[14] = release->has_front ? "true" : "false";
	if (!axis_db_conn_exec(conn, "INSERT INTO meta_music_release (mbid, title_id, title, status, release_date,"
	        " date_precision, country, barcode, label, catalogue, disambiguation, media_count, track_count, audio_only,"
	        " has_front) VALUES ($1, $2::bigint, $3, $4, $5::date, $6, $7, $8, $9, $10, $11, $12::integer, $13::integer,"
	        " $14::boolean, $15::boolean)"
	        " ON CONFLICT (mbid) DO UPDATE SET title_id = EXCLUDED.title_id, title = EXCLUDED.title,"
	        " status = EXCLUDED.status, release_date = EXCLUDED.release_date, date_precision = EXCLUDED.date_precision,"
	        " country = EXCLUDED.country, barcode = EXCLUDED.barcode, label = EXCLUDED.label,"
	        " catalogue = EXCLUDED.catalogue, disambiguation = EXCLUDED.disambiguation,"
	        " media_count = EXCLUDED.media_count, track_count = EXCLUDED.track_count,"
	        " audio_only = EXCLUDED.audio_only, has_front = EXCLUDED.has_front, gone = false, fetched_at = now()"
	        " RETURNING id", 15, params, &result, error))
		return FALSE;
	release_id = int_text(result_int(result, 0, 0));
	if (release->credits != NULL && !store_credits(conn, "release_id", release_id, release->credits, error))
		return FALSE;

	/* Its media, then their tracks; a medium or a track no longer listed
	 * goes. */
	for (i = 0; i < release->media->len; i++) {
		const AxisMetaMusicMedium *medium = g_ptr_array_index(release->media, i);
		g_autofree gchar *position = int_text(medium->position);
		g_autofree gchar *count = int_text(medium->tracks != NULL ? (gint)medium->tracks->len : medium->track_count);

		params[0] = release_id;
		params[1] = position;
		params[2] = medium->format;
		params[3] = medium->name;
		params[4] = count;
		params[5] = medium->data_tracks ? "true" : "false";
		if (!axis_db_conn_exec(conn, "INSERT INTO meta_music_medium (release_id, position, format, name, track_count,"
		        " data_tracks) VALUES ($1::bigint, $2::integer, $3, $4, $5::integer, $6::boolean)"
		        " ON CONFLICT (release_id, position) DO UPDATE SET format = EXCLUDED.format, name = EXCLUDED.name,"
		        " track_count = EXCLUDED.track_count, data_tracks = EXCLUDED.data_tracks", 6, params, NULL, error))
			return FALSE;
		g_ptr_array_add(positions, g_steal_pointer(&position));
	}
	position_array = axis_meta_sql_text_array(positions);
	params[0] = release_id;
	params[1] = position_array;
	if (!axis_db_conn_exec(conn, "DELETE FROM meta_music_medium WHERE release_id = $1::bigint"
	        " AND position <> ALL ($2::integer[])", 2, params, NULL, error))
		return FALSE;
	for (i = 0; i < release->media->len; i++) {
		const AxisMetaMusicMedium *medium = g_ptr_array_index(release->media, i);
		g_autofree gchar *medium_position = int_text(medium->position);

		for (j = 0; medium->tracks != NULL && j < medium->tracks->len; j++) {
			const AxisMetaMusicTrack *track = g_ptr_array_index(medium->tracks, j);
			g_autoptr(AxisDbResult) stored = NULL;
			g_autofree gchar *recording = NULL;
			g_autofree gchar *position = int_text(track->position);
			g_autofree gchar *length = length_text(track->length_ms);
			g_autofree gchar *track_id = NULL;
			gint64 recording_id = 0;

			if (!store_recording(conn, track, &recording_id, error))
				return FALSE;
			recording = int_text(recording_id);
			params[0] = track->mbid;
			params[1] = release_id;
			params[2] = medium_position;
			params[3] = position;
			params[4] = track->number;
			params[5] = track->title;
			params[6] = length;
			params[7] = recording;
			if (!axis_db_conn_exec(conn, "INSERT INTO meta_music_track (mbid, release_id, medium, position, number, title,"
			        " length_ms, recording_id) VALUES ($1, $2::bigint, $3::integer, $4::integer, $5, $6, $7::integer,"
			        " $8::bigint) ON CONFLICT (mbid) DO UPDATE SET release_id = EXCLUDED.release_id,"
			        " medium = EXCLUDED.medium, position = EXCLUDED.position, number = EXCLUDED.number,"
			        " title = EXCLUDED.title, length_ms = EXCLUDED.length_ms, recording_id = EXCLUDED.recording_id"
			        " RETURNING id", 8, params, &stored, error))
				return FALSE;
			track_id = int_text(result_int(stored, 0, 0));
			/* A track's credit is stored when it is not the release's. */
			if (track->credits != NULL && !same_credit(track->credits, release->credits)) {
				if (!store_credits(conn, "track_id", track_id, track->credits, error))
					return FALSE;
			} else if (!store_credits(conn, "track_id", track_id, NULL, error)) {
				return FALSE;
			}
			g_ptr_array_add(track_ids, g_steal_pointer(&track_id));
		}
	}
	track_array = axis_meta_sql_text_array(track_ids);
	params[0] = release_id;
	params[1] = track_array;
	return axis_db_conn_exec(conn, "DELETE FROM meta_music_track WHERE release_id = $1::bigint"
		" AND id <> ALL ($2::bigint[])", 2, params, NULL, error);
}

/* The stored releases of the album @title_id, the reference release first
 * and then the earliest, with their media (and, with @tracks, their tracks
 * and credits). */
static gboolean
load_releases(
	AxisDbConn   *conn,
	const gchar  *title_id,
	gboolean      tracks,
	GPtrArray   **out,
	GError      **error
){
	g_autoptr(AxisDbResult) releases = NULL;
	g_autoptr(AxisDbResult) media = NULL;
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(AxisDbResult) credits = NULL;
	g_autoptr(GPtrArray) result = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_music_release_free);
	const gchar *params[1];
	guint i;
	guint j;

	*out = NULL;
	params[0] = title_id;
	if (!axis_db_conn_exec(conn, "SELECT r.id, r.mbid, r.title, r.status, r.release_date::text, r.date_precision,"
	        " r.country, r.barcode, r.label, r.catalogue, r.disambiguation, r.has_front, r.gone"
	        " FROM meta_music_release r LEFT JOIN meta_music_group g ON g.title_id = r.title_id"
	        " WHERE r.title_id = $1::bigint ORDER BY r.id = g.reference_release_id DESC NULLS LAST,"
	        " r.release_date NULLS LAST, r.track_count, r.mbid", 1, params, &releases, error) ||
	    !axis_db_conn_exec(conn, "SELECT m.release_id, m.position, m.format, m.name, m.track_count, m.data_tracks"
	        " FROM meta_music_medium m JOIN meta_music_release r ON r.id = m.release_id WHERE r.title_id = $1::bigint"
	        " ORDER BY m.release_id, m.position", 1, params, &media, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(releases); i++) {
		AxisMetaMusicRelease *release = axis_meta_music_release_new();

		release->id = result_int(releases, i, 0);
		release->mbid = result_text(releases, i, 1);
		release->title = result_text(releases, i, 2);
		release->status = result_text(releases, i, 3);
		release->date = result_text(releases, i, 4);
		release->precision = axis_meta_date_precision_from_string(axis_db_result_get_text(releases, i, 5));
		release->country = result_text(releases, i, 6);
		release->barcode = result_text(releases, i, 7);
		release->label = result_text(releases, i, 8);
		release->catalogue = result_text(releases, i, 9);
		release->disambiguation = result_text(releases, i, 10);
		release->has_front = result_bool(releases, i, 11);
		release->gone = result_bool(releases, i, 12);
		g_ptr_array_add(result, release);
	}
	for (i = 0; i < axis_db_result_get_n_rows(media); i++) {
		gint64 release_id = result_int(media, i, 0);
		AxisMetaMusicMedium *medium;

		for (j = 0; j < result->len; j++) {
			if (((AxisMetaMusicRelease *)g_ptr_array_index(result, j))->id == release_id)
				break;
		}
		if (j == result->len)
			continue;
		medium = axis_meta_music_medium_new();
		medium->position = (gint)result_int(media, i, 1);
		medium->format = result_text(media, i, 2);
		medium->name = result_text(media, i, 3);
		medium->track_count = (gint)result_int(media, i, 4);
		medium->data_tracks = result_bool(media, i, 5);
		g_ptr_array_add(((AxisMetaMusicRelease *)g_ptr_array_index(result, j))->media, medium);
	}
	if (tracks) {
		if (!axis_db_conn_exec(conn, "SELECT t.release_id, t.medium, t.id, t.mbid, t.position, t.number, t.title,"
		        " coalesce(t.length_ms, 0), c.mbid, c.title, coalesce(c.length_ms, 0), array_to_string(c.isrcs, ',')"
		        " FROM meta_music_track t JOIN meta_music_release r ON r.id = t.release_id"
		        " JOIN meta_music_recording c ON c.id = t.recording_id WHERE r.title_id = $1::bigint"
		        " ORDER BY t.release_id, t.medium, t.position", 1, params, &rows, error) ||
		    !axis_db_conn_exec(conn, "SELECT coalesce(c.release_id, t.release_id), c.track_id, a.mbid, a.name,"
		        " a.sort_name, a.disambiguation, c.credited, c.join_phrase FROM meta_music_credit c"
		        " JOIN meta_music_artist a ON a.id = c.artist_id"
		        " LEFT JOIN meta_music_track t ON t.id = c.track_id"
		        " JOIN meta_music_release r ON r.id = coalesce(c.release_id, t.release_id)"
		        " WHERE r.title_id = $1::bigint ORDER BY c.release_id, c.track_id, c.position", 1, params, &credits,
		        error))
			return FALSE;
		for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
			gint64 release_id = result_int(rows, i, 0);
			gint medium_position = (gint)result_int(rows, i, 1);
			AxisMetaMusicRelease *release = NULL;
			AxisMetaMusicMedium *medium = NULL;
			AxisMetaMusicTrack *track;
			const gchar *codes;

			for (j = 0; j < result->len && release == NULL; j++) {
				if (((AxisMetaMusicRelease *)g_ptr_array_index(result, j))->id == release_id)
					release = g_ptr_array_index(result, j);
			}
			for (j = 0; release != NULL && j < release->media->len && medium == NULL; j++) {
				if (((AxisMetaMusicMedium *)g_ptr_array_index(release->media, j))->position == medium_position)
					medium = g_ptr_array_index(release->media, j);
			}
			if (medium == NULL)
				continue;
			if (medium->tracks == NULL)
				medium->tracks = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_music_track_free);
			track = axis_meta_music_track_new();
			track->id = result_int(rows, i, 2);
			track->mbid = result_text(rows, i, 3);
			track->position = (gint)result_int(rows, i, 4);
			track->number = result_text(rows, i, 5);
			track->title = result_text(rows, i, 6);
			track->length_ms = result_int(rows, i, 7);
			track->recording_mbid = result_text(rows, i, 8);
			track->recording_title = result_text(rows, i, 9);
			track->recording_length_ms = result_int(rows, i, 10);
			codes = axis_db_result_get_text(rows, i, 11);
			track->isrcs = g_ptr_array_new_with_free_func(g_free);
			if (codes != NULL && codes[0] != '\0') {
				g_auto(GStrv) parts = g_strsplit(codes, ",", -1);
				guint k;

				for (k = 0; parts[k] != NULL; k++)
					g_ptr_array_add(track->isrcs, g_strdup(parts[k]));
			}
			g_ptr_array_add(medium->tracks, track);
		}
		for (i = 0; i < axis_db_result_get_n_rows(credits); i++) {
			gint64 release_id = result_int(credits, i, 0);
			gboolean of_track = !axis_db_result_is_null(credits, i, 1);
			AxisMetaMusicRelease *release = NULL;
			AxisMetaMusicCredit *credit;
			GPtrArray **owner = NULL;

			for (j = 0; j < result->len && release == NULL; j++) {
				if (((AxisMetaMusicRelease *)g_ptr_array_index(result, j))->id == release_id)
					release = g_ptr_array_index(result, j);
			}
			if (release == NULL)
				continue;
			owner = &release->credits;
			if (of_track) {
				gint64 track_id = result_int(credits, i, 1);
				guint m;
				guint t;

				owner = NULL;
				for (m = 0; m < release->media->len && owner == NULL; m++) {
					const AxisMetaMusicMedium *medium = g_ptr_array_index(release->media, m);

					for (t = 0; medium->tracks != NULL && t < medium->tracks->len && owner == NULL; t++) {
						AxisMetaMusicTrack *track = g_ptr_array_index(medium->tracks, t);

						if (track->id == track_id)
							owner = &track->credits;
					}
				}
				if (owner == NULL)
					continue;
			}
			if (*owner == NULL)
				*owner = axis_meta_music_credits_new();
			credit = g_new0(AxisMetaMusicCredit, 1);
			credit->artist_mbid = result_text(credits, i, 2);
			credit->artist_name = result_text(credits, i, 3);
			credit->artist_sort_name = result_text(credits, i, 4);
			credit->artist_disambiguation = result_text(credits, i, 5);
			credit->credited = result_text(credits, i, 6);
			credit->join = result_text(credits, i, 7);
			g_ptr_array_add(*owner, credit);
		}
	}
	*out = g_steal_pointer(&result);
	return TRUE;
}

/* The album's reference release, from what is stored of its releases. */
static gboolean
store_reference(
	AxisDbConn   *conn,
	const gchar  *title_id,
	const gchar  *region,
	GError      **error
){
	g_autoptr(GPtrArray) releases = NULL;
	g_autofree gchar *chosen = NULL;
	gboolean official = FALSE;
	const gchar *params[3];
	gint best;

	if (!load_releases(conn, title_id, FALSE, &releases, error))
		return FALSE;
	best = axis_meta_music_reference(releases, region, &official);
	if (best >= 0)
		chosen = int_text(((const AxisMetaMusicRelease *)g_ptr_array_index(releases, (guint)best))->id);
	params[0] = title_id;
	params[1] = chosen;
	params[2] = official ? "true" : "false";
	if (!axis_db_conn_exec(conn, "INSERT INTO meta_music_group (title_id, reference_release_id, reference_official)"
	        " VALUES ($1::bigint, $2::bigint, $3::boolean) ON CONFLICT (title_id) DO UPDATE SET"
	        " reference_release_id = EXCLUDED.reference_release_id,"
	        " reference_official = EXCLUDED.reference_official", 3, params, NULL, error))
		return FALSE;
	return store_cover(conn, title_id, error);
}

typedef struct
{
	gint64           title_id;
	const GPtrArray *releases;
	gboolean         whole;
	gboolean         listing;
	const gchar     *region;
} ReleasesStore;

static gboolean
store_releases_body(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	ReleasesStore *store = data;
	g_autofree gchar *title_id = int_text(store->title_id);
	g_autoptr(GPtrArray) mbids = g_ptr_array_new();
	g_autofree gchar *mbid_array = NULL;
	const gchar *params[3];
	guint i;

	/* A list that names no release of an album that has some stored is not
	 * taken as whole: MusicBrainz keeps no album without a release, so it
	 * is an answer cut short, and marks nothing gone. */
	if (store->listing && store->whole && store->releases->len == 0) {
		g_autoptr(AxisDbResult) result = NULL;

		params[0] = title_id;
		if (!axis_db_conn_exec(conn, "SELECT EXISTS (SELECT 1 FROM meta_music_release WHERE title_id = $1::bigint"
		        " AND NOT gone)", 1, params, &result, error))
			return FALSE;
		if (result_bool(result, 0, 0))
			store->whole = FALSE;
	}
	for (i = 0; i < store->releases->len; i++) {
		const AxisMetaMusicRelease *release = g_ptr_array_index(store->releases, i);

		if (!store_release(conn, title_id, release, error))
			return FALSE;
		g_ptr_array_add(mbids, release->mbid);
	}
	mbid_array = axis_meta_sql_text_array(mbids);
	params[0] = title_id;
	params[1] = mbid_array;
	params[2] = store->whole ? "true" : "false";
	/* Only a whole list says a release is gone; one with an entry left out
	 * marks nothing (design.md section 2). */
	if (store->listing && store->whole && !axis_db_conn_exec(conn, "UPDATE meta_music_release SET gone = true"
	        " WHERE title_id = $1::bigint AND mbid <> ALL ($2::text[])", 2, params, NULL, error))
		return FALSE;
	params[1] = params[2];
	if (store->listing && !axis_db_conn_exec(conn, "INSERT INTO meta_music_group (title_id, releases_fetched_at,"
	        " releases_whole) VALUES ($1::bigint, now(), $2::boolean) ON CONFLICT (title_id) DO UPDATE SET"
	        " releases_fetched_at = now(), releases_whole = $2::boolean", 2, params, NULL, error))
		return FALSE;
	return store_reference(conn, title_id, store->region, error);
}

gboolean
axis_meta_music_store_releases(
	AxisDbConn       *conn,
	gint64            title_id,
	const GPtrArray  *releases,
	gboolean          listing,
	gboolean          whole,
	const gchar      *region,
	gboolean         *taken_whole,
	GError          **error
){
	ReleasesStore store;

	if (taken_whole != NULL)
		*taken_whole = FALSE;
	store.title_id = title_id;
	store.releases = releases;
	store.whole = whole && listing;
	store.listing = listing;
	store.region = region;
	if (!in_transaction(conn, store_releases_body, &store, error))
		return FALSE;
	if (taken_whole != NULL)
		*taken_whole = store.whole;
	return TRUE;
}

gboolean
axis_meta_music_store_load_releases(
	AxisDbConn   *conn,
	gint64        title_id,
	gboolean      tracks,
	GPtrArray   **releases,
	GError      **error
){
	g_autofree gchar *id_text = int_text(title_id);

	return load_releases(conn, id_text, tracks, releases, error);
}

/* ── Loading an album's part ────────────────────────────────────── */

gboolean
axis_meta_music_store_load_albums(
	AxisDbConn  *conn,
	GPtrArray   *titles,
	GError     **error
){
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(AxisDbResult) groups = NULL;
	g_autoptr(AxisDbResult) credits = NULL;
	g_autofree gchar *array = NULL;
	const gchar *params[1];
	guint i;
	guint j;

	for (i = 0; i < titles->len; i++) {
		AxisMetaTitle *title = g_ptr_array_index(titles, i);

		if (title != NULL && title->kind == AXIS_META_KIND_ALBUM)
			g_array_append_val(ids, title->id);
	}
	if (ids->len == 0)
		return TRUE;
	array = axis_meta_sql_int_array(ids);
	params[0] = array;
	if (!axis_db_conn_exec(conn, "SELECT g.title_id, g.primary_type, array_to_string(g.secondary_types, E'\\x1f'),"
	        " g.disambiguation, coalesce(g.reference_release_id, 0), g.reference_official, "
	        EPOCH_US("g.releases_fetched_at") ", g.releases_whole, t.date_precision"
	        " FROM meta_music_group g JOIN meta_title t ON t.id = g.title_id WHERE g.title_id = ANY ($1::bigint[])", 1,
	        params, &groups, error) ||
	    !axis_db_conn_exec(conn, "SELECT c.title_id, a.mbid, a.name, a.sort_name, a.disambiguation, c.credited,"
	        " c.join_phrase FROM meta_music_credit c JOIN meta_music_artist a ON a.id = c.artist_id"
	        " WHERE c.title_id = ANY ($1::bigint[]) ORDER BY c.title_id, c.position", 1, params, &credits, error))
		return FALSE;
	for (i = 0; i < titles->len; i++) {
		AxisMetaTitle *title = g_ptr_array_index(titles, i);
		AxisMetaAlbum *album;

		if (title == NULL || title->kind != AXIS_META_KIND_ALBUM)
			continue;
		if (title->album == NULL)
			title->album = axis_meta_album_new();
		album = title->album;
		for (j = 0; j < axis_db_result_get_n_rows(groups); j++) {
			const gchar *secondary;

			if (result_int(groups, j, 0) != title->id)
				continue;
			g_free(album->primary_type);
			album->primary_type = result_text(groups, j, 1);
			if (album->secondary_types != NULL)
				g_ptr_array_unref(album->secondary_types);
			album->secondary_types = g_ptr_array_new_with_free_func(g_free);
			secondary = axis_db_result_get_text(groups, j, 2);
			if (secondary != NULL && secondary[0] != '\0') {
				g_auto(GStrv) parts = g_strsplit(secondary, "\x1f", -1);
				guint k;

				for (k = 0; parts[k] != NULL; k++)
					g_ptr_array_add(album->secondary_types, g_strdup(parts[k]));
			}
			g_free(album->disambiguation);
			album->disambiguation = result_text(groups, j, 3);
			album->reference_release_id = result_int(groups, j, 4);
			album->reference_official = result_bool(groups, j, 5);
			album->releases_fetched_us = result_int(groups, j, 6);
			album->releases_whole = result_bool(groups, j, 7);
			album->precision = axis_meta_date_precision_from_string(axis_db_result_get_text(groups, j, 8));
			break;
		}
		for (j = 0; j < axis_db_result_get_n_rows(credits); j++) {
			AxisMetaMusicCredit *credit;

			if (result_int(credits, j, 0) != title->id)
				continue;
			if (album->credits == NULL)
				album->credits = axis_meta_music_credits_new();
			credit = g_new0(AxisMetaMusicCredit, 1);
			credit->artist_mbid = result_text(credits, j, 1);
			credit->artist_name = result_text(credits, j, 2);
			credit->artist_sort_name = result_text(credits, j, 3);
			credit->artist_disambiguation = result_text(credits, j, 4);
			credit->credited = result_text(credits, j, 5);
			credit->join = result_text(credits, j, 6);
			g_ptr_array_add(album->credits, credit);
		}
	}
	return TRUE;
}
