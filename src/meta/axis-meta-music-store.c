/*
 * axis-meta-music-store.c - the music catalogue in the metadata store:
 * artists, an album's own facts and credit, its releases with their media,
 * tracks and recordings, and its reference release
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 1a; migration music_catalogue.)  Every write
 * takes the store's title lock (AXIS_META_TITLE_LOCK) in its transaction, as
 * a title's does, so that two answers about one album or one artist are
 * stored one after the other.  An album's releases are stored a group at a
 * time, a transaction each, so that the lock is never held for long, and
 * each kind of row of a release (its media, recordings, tracks, credits) in
 * one statement.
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

/* The stored artist of @mbid (its own or a former id), or 0; @former
 * (nullable): whether @mbid is only one of its former ids. */
static gboolean
artist_find(
	AxisDbConn   *conn,
	const gchar  *mbid,
	gint64       *id,
	gboolean     *former,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[1];

	*id = 0;
	if (former != NULL)
		*former = FALSE;
	params[0] = mbid;
	/* Containment, which the index meta_music_artist_former answers. */
	if (!axis_db_conn_exec(conn, "SELECT id, mbid <> $1 FROM meta_music_artist WHERE mbid = $1"
	        " OR former_mbids @> ARRAY[$1::text] ORDER BY mbid = $1 DESC, id LIMIT 1", 1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) > 0) {
		*id = result_int(result, 0, 0);
		if (former != NULL)
			*former = result_bool(result, 0, 1);
	}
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
	gboolean former = FALSE;

	if (!artist_find(conn, credit->artist_mbid, id, &former, error))
		return FALSE;
	/* A credit that names the artist by an id MusicBrainz merged away (an
	 * answer of a search whose index lags) is of an older record: the
	 * artist is as it was (task 1.77). */
	if (former)
		return TRUE;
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

/* The artists the credits of one transaction name, each found or added once
 * (credit_artist()): MusicBrainz id (borrowed from the answer) -> store id
 * (boxed).  Never kept past its transaction, whose title lock keeps the
 * rows it names from being merged away meanwhile. */
static GHashTable *
artist_ids_new(void)
{
	return g_hash_table_new_full(g_str_hash, g_str_equal, NULL, g_free);
}

static gboolean
artist_id_of(
	AxisDbConn                 *conn,
	GHashTable                 *artists,
	const AxisMetaMusicCredit  *credit,
	gint64                     *id,
	GError                    **error
){
	const gint64 *known = g_hash_table_lookup(artists, credit->artist_mbid);
	gint64 *boxed;

	if (known != NULL) {
		*id = *known;
		return TRUE;
	}
	if (!credit_artist(conn, credit, id, error))
		return FALSE;
	boxed = g_new(gint64, 1);
	*boxed = *id;
	g_hash_table_insert(artists, credit->artist_mbid, boxed);
	return TRUE;
}

/* @credits as the credit of the one owner @column = @owner, in one
 * statement: those stored replaced.  @artists: the transaction's artists
 * (nullable: this call's own). */
static gboolean
store_credits(
	AxisDbConn       *conn,
	GHashTable       *artists,
	const gchar      *column,
	const gchar      *owner,
	const GPtrArray  *credits,
	GError          **error
){
	g_autofree gchar *drop = g_strdup_printf("DELETE FROM meta_music_credit WHERE %s = $1::bigint", column);
	g_autofree gchar *add = g_strdup_printf("INSERT INTO meta_music_credit (%s, position, artist_id, credited,"
		" join_phrase) SELECT $1::bigint, u.n - 1, u.artist, u.credited, u.join_phrase"
		" FROM unnest($2::bigint[], $3::text[], $4::text[]) WITH ORDINALITY AS u(artist, credited, join_phrase, n)",
		column);
	g_autoptr(GHashTable) own = artists == NULL ? artist_ids_new() : NULL;
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GPtrArray) credited = g_ptr_array_new();
	g_autoptr(GPtrArray) joins = g_ptr_array_new();
	g_autofree gchar *id_array = NULL;
	g_autofree gchar *credited_array = NULL;
	g_autofree gchar *join_array = NULL;
	const gchar *params[4];
	guint i;

	params[0] = owner;
	if (!axis_db_conn_exec(conn, drop, 1, params, NULL, error))
		return FALSE;
	if (credits == NULL || credits->len == 0)
		return TRUE;
	for (i = 0; i < credits->len; i++) {
		const AxisMetaMusicCredit *credit = g_ptr_array_index(credits, i);
		gint64 artist_id = 0;

		if (!artist_id_of(conn, artists != NULL ? artists : own, credit, &artist_id, error))
			return FALSE;
		g_array_append_val(ids, artist_id);
		g_ptr_array_add(credited, credit->credited);
		g_ptr_array_add(joins, credit->join);
	}
	id_array = axis_meta_sql_int_array(ids);
	credited_array = axis_meta_sql_text_array(credited);
	join_array = axis_meta_sql_text_array(joins);
	params[1] = id_array;
	params[2] = credited_array;
	params[3] = join_array;
	return axis_db_conn_exec(conn, add, 4, params, NULL, error);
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
	gboolean former = FALSE;

	if (!artist_find(conn, artist->mbid, &store->id, &former, error))
		return FALSE;
	/* An answer that names the artist by an id MusicBrainz merged away (a
	 * search's, while its index lags): the artist keeps its newer id, its
	 * former ids and what it has, and nothing is taken from the older
	 * record (task 1.77).  A merge is never undone, so a former id is
	 * never the artist's again. */
	if (former && (store->asked == NULL || strcmp(store->asked, artist->mbid) == 0))
		return TRUE;
	/* Asked for an id MusicBrainz merged into this one: the artist stored
	 * under the old id is this one, and keeps it among its former ids. */
	if (store->asked != NULL && strcmp(store->asked, artist->mbid) != 0) {
		if (!artist_find(conn, store->asked, &asked_id, NULL, error))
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
	 * of them.  The other row goes after the one kept names its id among
	 * them, so that what a module keeps of an artist can follow it to the
	 * row kept when it goes (the Music module's follows, by a trigger). */
	if (!axis_db_conn_exec(conn, "UPDATE meta_music_artist k SET mbid = $1, name = $2, sort_name = $3,"
	        " disambiguation = $4, type = coalesce($5, type), country = coalesce($6, country), fetched_at = now(),"
	        " detail_fetched_at = CASE WHEN $7::boolean THEN now() ELSE detail_fetched_at END,"
	        " former_mbids = ARRAY(SELECT f.m FROM (SELECT u.m, min(u.n) AS n FROM unnest(k.former_mbids"
	        "  || ARRAY[k.mbid] || coalesce((SELECT o.former_mbids || o.mbid FROM meta_music_artist o"
	        "   WHERE o.id = $10::bigint AND o.id <> $9::bigint), '{}'::text[])"
	        "  || ARRAY[$8::text])"
	        "  WITH ORDINALITY AS u(m, n) WHERE u.m IS NOT NULL AND u.m <> $1 GROUP BY u.m"
	        "  ORDER BY min(u.n) DESC LIMIT " G_STRINGIFY(MAX_FORMER) ") f ORDER BY f.n)"
	        " WHERE id = $9::bigint", 10, params, NULL, error))
		return FALSE;
	if (other != NULL && !axis_db_conn_exec(conn, "DELETE FROM meta_music_artist WHERE id = $2::bigint"
	        " AND id <> $1::bigint", 2, params + 8, NULL, error))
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

/* @words as a pattern of ILIKE that finds them anywhere: its own % and _
 * and the escape character escaped. */
static gchar *
contains_pattern(const gchar *words)
{
	GString *pattern = g_string_new("%");
	const gchar *p;

	for (p = words; *p != '\0'; p++) {
		if (*p == '%' || *p == '_' || *p == '\\')
			g_string_append_c(pattern, '\\');
		g_string_append_c(pattern, *p);
	}
	g_string_append_c(pattern, '%');
	return g_string_free(pattern, FALSE);
}

/* The first column of @result's rows, as ids. */
static GArray *
ids_of(AxisDbResult *result)
{
	GArray *ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	guint i;

	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		gint64 id = result_int(result, i, 0);

		g_array_append_val(ids, id);
	}
	return ids;
}

gboolean
axis_meta_music_store_find_artists(
	AxisDbConn   *conn,
	const gchar  *words,
	guint         most,
	GArray      **artist_ids,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *pattern = contains_pattern(words);
	g_autofree gchar *limit = int_text(most);
	const gchar *params[3];

	*artist_ids = NULL;
	params[0] = pattern;
	params[1] = words;
	params[2] = limit;
	if (!axis_db_conn_exec(conn, "SELECT id FROM meta_music_artist WHERE name ILIKE $1 ESCAPE '\\'"
	        " OR sort_name ILIKE $1 ESCAPE '\\' ORDER BY lower(name) = lower($2) DESC, name, id LIMIT $3::integer", 3,
	        params, &result, error))
		return FALSE;
	*artist_ids = ids_of(result);
	return TRUE;
}

gboolean
axis_meta_music_store_find_albums(
	AxisDbConn   *conn,
	const gchar  *words,
	guint         most,
	GArray      **title_ids,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *pattern = contains_pattern(words);
	g_autofree gchar *limit = int_text(most);
	const gchar *params[3];

	*title_ids = NULL;
	params[0] = pattern;
	params[1] = words;
	params[2] = limit;
	if (!axis_db_conn_exec(conn, "SELECT t.id FROM meta_title t WHERE t.kind = 'album' AND (t.title ILIKE $1 ESCAPE '\\'"
	        " OR EXISTS (SELECT 1 FROM meta_music_credit c JOIN meta_music_artist a ON a.id = c.artist_id"
	        "  WHERE c.title_id = t.id AND (a.name ILIKE $1 ESCAPE '\\' OR c.credited ILIKE $1 ESCAPE '\\')))"
	        " ORDER BY lower(t.title) = lower($2) DESC, t.release_date DESC NULLS LAST, t.title, t.id"
	        " LIMIT $3::integer", 3, params, &result, error))
		return FALSE;
	*title_ids = ids_of(result);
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
		if (album->credits != NULL && !store_credits(conn, NULL, "title_id", id_text, album->credits, error))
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

/* An album's releases are stored a group at a time, each group in a
 * transaction of its own that holds the title lock for as long as its
 * statements take: a movie's, a series' or a book's record waits for one
 * group at most, not for an album of a thousand releases.  A group ends at
 * this many releases or tracks, whichever comes first; a release of more
 * tracks is a group of its own. */
#define GROUP_RELEASES 20
#define GROUP_TRACKS   500

/* Whether two credits name the same artists in the same order, each as
 * credited and joined alike: the same words for two artists of one name
 * are two credits. */
static gboolean
same_credit(
	const GPtrArray *a,
	const GPtrArray *b
){
	guint n = a != NULL ? a->len : 0;
	guint i;

	if (n != (b != NULL ? b->len : 0))
		return FALSE;
	for (i = 0; i < n; i++) {
		const AxisMetaMusicCredit *one = g_ptr_array_index(a, i);
		const AxisMetaMusicCredit *two = g_ptr_array_index(b, i);

		if (g_strcmp0(one->artist_mbid, two->artist_mbid) != 0 ||
		    g_strcmp0(one->credited != NULL ? one->credited : one->artist_name,
		              two->credited != NULL ? two->credited : two->artist_name) != 0 ||
		    g_strcmp0(one->join, two->join) != 0)
			return FALSE;
	}
	return TRUE;
}

/* The tracks of @release as listed, each medium's in order. */
static guint
listed_tracks(const AxisMetaMusicRelease *release)
{
	guint n = 0;
	guint i;

	for (i = 0; i < release->media->len; i++) {
		const AxisMetaMusicMedium *medium = g_ptr_array_index(release->media, i);

		n += medium->tracks != NULL ? medium->tracks->len : 0;
	}
	return n;
}

/* The release's media in one statement; a medium no longer listed goes,
 * with its tracks. */
static gboolean
store_media(
	AxisDbConn                  *conn,
	const gchar                 *release_id,
	const AxisMetaMusicRelease  *release,
	GError                     **error
){
	g_autoptr(GPtrArray) positions = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) formats = g_ptr_array_new();
	g_autoptr(GPtrArray) names = g_ptr_array_new();
	g_autoptr(GPtrArray) counts = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) data = g_ptr_array_new();
	g_autofree gchar *position_array = NULL;
	g_autofree gchar *format_array = NULL;
	g_autofree gchar *name_array = NULL;
	g_autofree gchar *count_array = NULL;
	g_autofree gchar *data_array = NULL;
	const gchar *params[6];
	guint i;

	for (i = 0; i < release->media->len; i++) {
		const AxisMetaMusicMedium *medium = g_ptr_array_index(release->media, i);

		g_ptr_array_add(positions, int_text(medium->position));
		g_ptr_array_add(formats, medium->format);
		g_ptr_array_add(names, medium->name);
		g_ptr_array_add(counts, int_text(medium->tracks != NULL ? (gint)medium->tracks->len : medium->track_count));
		g_ptr_array_add(data, (gpointer)(medium->data_tracks ? "true" : "false"));
	}
	position_array = axis_meta_sql_text_array(positions);
	format_array = axis_meta_sql_text_array(formats);
	name_array = axis_meta_sql_text_array(names);
	count_array = axis_meta_sql_text_array(counts);
	data_array = axis_meta_sql_text_array(data);
	params[0] = release_id;
	params[1] = position_array;
	params[2] = format_array;
	params[3] = name_array;
	params[4] = count_array;
	params[5] = data_array;
	if (release->media->len > 0 && !axis_db_conn_exec(conn, "INSERT INTO meta_music_medium (release_id, position,"
	        " format, name, track_count, data_tracks) SELECT $1::bigint, u.position, u.format, u.name, u.track_count,"
	        " u.data_tracks FROM unnest($2::integer[], $3::text[], $4::text[], $5::integer[], $6::boolean[])"
	        " AS u(position, format, name, track_count, data_tracks)"
	        " ON CONFLICT (release_id, position) DO UPDATE SET format = EXCLUDED.format, name = EXCLUDED.name,"
	        " track_count = EXCLUDED.track_count, data_tracks = EXCLUDED.data_tracks", 6, params, NULL, error))
		return FALSE;
	return axis_db_conn_exec(conn, "DELETE FROM meta_music_medium WHERE release_id = $1::bigint"
		" AND position <> ALL ($2::integer[])", 2, params, NULL, error);
}

/* "GBAAA2400001,GBAAA2400002" for the stored array, %NULL when the answer
 * did not say (the stored ones are kept).  An ISRC holds no comma
 * (axis_meta_music_isrc_valid()). */
static gchar *
isrc_list(const GPtrArray *isrcs)
{
	GString *text;
	guint i;

	if (isrcs == NULL)
		return NULL;
	text = g_string_new(NULL);
	for (i = 0; i < isrcs->len; i++)
		g_string_append_printf(text, "%s%s", i > 0 ? "," : "", (const gchar *)g_ptr_array_index(isrcs, i));
	return g_string_free(text, FALSE);
}

/* The columns of the rows one release's tracks make, for unnest(). */
typedef struct
{
	GPtrArray *recording_mbids;
	GPtrArray *recording_titles;
	GPtrArray *recording_lengths;	/* owned */
	GPtrArray *recording_isrcs;	/* owned */
	GPtrArray *mbids;
	GPtrArray *media;		/* owned */
	GPtrArray *positions;		/* owned */
	GPtrArray *numbers;
	GPtrArray *titles;
	GPtrArray *lengths;		/* owned */
	GPtrArray *recordings;
	GPtrArray *credit_tracks;
	GPtrArray *credit_positions;	/* owned */
	GPtrArray *credit_artists;	/* owned */
	GPtrArray *credit_names;
	GPtrArray *credit_joins;
} TrackRows;

static void
track_rows_init(TrackRows *rows)
{
	rows->recording_mbids = g_ptr_array_new();
	rows->recording_titles = g_ptr_array_new();
	rows->recording_lengths = g_ptr_array_new_with_free_func(g_free);
	rows->recording_isrcs = g_ptr_array_new_with_free_func(g_free);
	rows->mbids = g_ptr_array_new();
	rows->media = g_ptr_array_new_with_free_func(g_free);
	rows->positions = g_ptr_array_new_with_free_func(g_free);
	rows->numbers = g_ptr_array_new();
	rows->titles = g_ptr_array_new();
	rows->lengths = g_ptr_array_new_with_free_func(g_free);
	rows->recordings = g_ptr_array_new();
	rows->credit_tracks = g_ptr_array_new();
	rows->credit_positions = g_ptr_array_new_with_free_func(g_free);
	rows->credit_artists = g_ptr_array_new_with_free_func(g_free);
	rows->credit_names = g_ptr_array_new();
	rows->credit_joins = g_ptr_array_new();
}

static void
track_rows_clear(TrackRows *rows)
{
	g_ptr_array_unref(rows->recording_mbids);
	g_ptr_array_unref(rows->recording_titles);
	g_ptr_array_unref(rows->recording_lengths);
	g_ptr_array_unref(rows->recording_isrcs);
	g_ptr_array_unref(rows->mbids);
	g_ptr_array_unref(rows->media);
	g_ptr_array_unref(rows->positions);
	g_ptr_array_unref(rows->numbers);
	g_ptr_array_unref(rows->titles);
	g_ptr_array_unref(rows->lengths);
	g_ptr_array_unref(rows->recordings);
	g_ptr_array_unref(rows->credit_tracks);
	g_ptr_array_unref(rows->credit_positions);
	g_ptr_array_unref(rows->credit_artists);
	g_ptr_array_unref(rows->credit_names);
	g_ptr_array_unref(rows->credit_joins);
}

/* The rows of @release's tracks: each recording once (two tracks of one
 * recording are one), each track once; a track's credit when it is not the
 * release's. */
static gboolean
track_rows_fill(
	TrackRows                   *rows,
	AxisDbConn                  *conn,
	GHashTable                  *artists,
	const AxisMetaMusicRelease  *release,
	GError                     **error
){
	g_autoptr(GHashTable) recordings = g_hash_table_new(g_str_hash, g_str_equal);
	g_autoptr(GHashTable) tracks = g_hash_table_new(g_str_hash, g_str_equal);
	guint i;
	guint j;
	guint k;

	for (i = 0; i < release->media->len; i++) {
		const AxisMetaMusicMedium *medium = g_ptr_array_index(release->media, i);

		for (j = 0; medium->tracks != NULL && j < medium->tracks->len; j++) {
			const AxisMetaMusicTrack *track = g_ptr_array_index(medium->tracks, j);

			if (!g_hash_table_add(tracks, track->mbid))
				continue;
			if (g_hash_table_add(recordings, track->recording_mbid)) {
				g_ptr_array_add(rows->recording_mbids, track->recording_mbid);
				g_ptr_array_add(rows->recording_titles, track->recording_title);
				g_ptr_array_add(rows->recording_lengths, length_text(track->recording_length_ms));
				g_ptr_array_add(rows->recording_isrcs, isrc_list(track->isrcs));
			}
			g_ptr_array_add(rows->mbids, track->mbid);
			g_ptr_array_add(rows->media, int_text(medium->position));
			g_ptr_array_add(rows->positions, int_text(track->position));
			g_ptr_array_add(rows->numbers, track->number);
			g_ptr_array_add(rows->titles, track->title);
			g_ptr_array_add(rows->lengths, length_text(track->length_ms));
			g_ptr_array_add(rows->recordings, track->recording_mbid);
			if (track->credits == NULL || same_credit(track->credits, release->credits))
				continue;
			for (k = 0; k < track->credits->len; k++) {
				const AxisMetaMusicCredit *credit = g_ptr_array_index(track->credits, k);
				gint64 artist_id = 0;

				if (!artist_id_of(conn, artists, credit, &artist_id, error))
					return FALSE;
				g_ptr_array_add(rows->credit_tracks, track->mbid);
				g_ptr_array_add(rows->credit_positions, int_text(k));
				g_ptr_array_add(rows->credit_artists, int_text(artist_id));
				g_ptr_array_add(rows->credit_names, credit->credited);
				g_ptr_array_add(rows->credit_joins, credit->join);
			}
		}
	}
	return TRUE;
}

/* Runs @sql with @release_id (nullable: none) as $1 and the arrays of
 * @columns (NULL-ended) after it. */
static gboolean
exec_arrays(
	AxisDbConn   *conn,
	const gchar  *sql,
	const gchar  *release_id,
	GPtrArray   **columns,
	GError      **error
){
	g_autoptr(GPtrArray) texts = g_ptr_array_new_with_free_func(g_free);
	const gchar *params[10];
	guint n = 0;

	if (release_id != NULL)
		params[n++] = release_id;
	for (; *columns != NULL && n < G_N_ELEMENTS(params); columns++) {
		gchar *text = axis_meta_sql_text_array(*columns);

		g_ptr_array_add(texts, text);
		params[n++] = text;
	}
	return axis_db_conn_exec(conn, sql, (gint)n, params, NULL, error);
}

/* The release's tracks and their recordings and credits, a statement for
 * each kind of row; a track no longer listed goes. */
static gboolean
store_tracks(
	AxisDbConn                  *conn,
	GHashTable                  *artists,
	const gchar                 *release_id,
	const AxisMetaMusicRelease  *release,
	GError                     **error
){
	TrackRows rows;
	gboolean ok;

	track_rows_init(&rows);
	ok = track_rows_fill(&rows, conn, artists, release, error);
	if (ok && rows.mbids->len > 0) {
		GPtrArray *recordings[] = { rows.recording_mbids, rows.recording_titles, rows.recording_lengths,
			rows.recording_isrcs, NULL };
		GPtrArray *tracks[] = { rows.mbids, rows.media, rows.positions, rows.numbers, rows.titles, rows.lengths,
			rows.recordings, NULL };

		/* Recordings are written under the title lock alone, so an update
		 * and then an insert of those it did not find is the whole of an
		 * upsert that keeps the stored ISRCs when the answer gave none. */
		ok = exec_arrays(conn, "WITH u AS (SELECT * FROM unnest($1::text[], $2::text[], $3::integer[], $4::text[])"
		        " AS u(mbid, title, length_ms, isrcs)),"
		        " up AS (UPDATE meta_music_recording r SET title = u.title,"
		        "  length_ms = coalesce(u.length_ms, r.length_ms),"
		        "  isrcs = coalesce(string_to_array(u.isrcs, ','), r.isrcs), fetched_at = now()"
		        "  FROM u WHERE r.mbid = u.mbid RETURNING r.mbid)"
		        " INSERT INTO meta_music_recording (mbid, title, length_ms, isrcs)"
		        " SELECT u.mbid, u.title, u.length_ms, coalesce(string_to_array(u.isrcs, ','), '{}'::text[]) FROM u"
		        " WHERE NOT EXISTS (SELECT 1 FROM up WHERE up.mbid = u.mbid)"
		        " ON CONFLICT (mbid) DO NOTHING", NULL, recordings, error) &&
		     exec_arrays(conn, "INSERT INTO meta_music_track (mbid, release_id, medium, position, number, title,"
		        " length_ms, recording_id) SELECT u.mbid, $1::bigint, u.medium, u.position, u.number, u.title,"
		        " u.length_ms, c.id FROM unnest($2::text[], $3::integer[], $4::integer[], $5::text[], $6::text[],"
		        " $7::integer[], $8::text[]) AS u(mbid, medium, position, number, title, length_ms, recording)"
		        " JOIN meta_music_recording c ON c.mbid = u.recording"
		        " ON CONFLICT (mbid) DO UPDATE SET release_id = EXCLUDED.release_id, medium = EXCLUDED.medium,"
		        " position = EXCLUDED.position, number = EXCLUDED.number, title = EXCLUDED.title,"
		        " length_ms = EXCLUDED.length_ms, recording_id = EXCLUDED.recording_id", release_id, tracks, error);
	}
	if (ok) {
		GPtrArray *listed[] = { rows.mbids, NULL };

		ok = exec_arrays(conn, "DELETE FROM meta_music_track WHERE release_id = $1::bigint"
		        " AND mbid <> ALL ($2::text[])", release_id, listed, error) &&
		     exec_arrays(conn, "DELETE FROM meta_music_credit c USING meta_music_track t WHERE c.track_id = t.id"
		        " AND t.release_id = $1::bigint", release_id, listed + 1, error);
	}
	if (ok && rows.credit_tracks->len > 0) {
		GPtrArray *credits[] = { rows.credit_tracks, rows.credit_positions, rows.credit_artists, rows.credit_names,
			rows.credit_joins, NULL };

		ok = exec_arrays(conn, "INSERT INTO meta_music_credit (track_id, position, artist_id, credited, join_phrase)"
		        " SELECT t.id, u.position, u.artist, u.credited, u.join_phrase"
		        " FROM unnest($2::text[], $3::integer[], $4::bigint[], $5::text[], $6::text[])"
		        " AS u(track, position, artist, credited, join_phrase)"
		        " JOIN meta_music_track t ON t.mbid = u.track AND t.release_id = $1::bigint", release_id, credits, error);
	}
	track_rows_clear(&rows);
	return ok;
}

static gboolean
store_release(
	AxisDbConn                  *conn,
	GHashTable                  *artists,
	const gchar                 *title_id,
	const AxisMetaMusicRelease  *release,
	GError                     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *release_id = NULL;
	g_autofree gchar *media = int_text(release->media->len);
	g_autofree gchar *tracks = int_text(axis_meta_music_release_tracks(release));
	const gchar *params[15];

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
	if (release->credits != NULL && !store_credits(conn, artists, "release_id", release_id, release->credits, error))
		return FALSE;
	/* Its media, then their tracks. */
	return store_media(conn, release_id, release, error) && store_tracks(conn, artists, release_id, release, error);
}

/* An entry of load_releases()'s map of media: the release's id and the
 * medium's place (1 to 999, the check meta_music_medium_position) as one
 * number. */
static gint64
medium_key(
	gint64 release_id,
	gint   position
){
	return release_id * 1000 + position;
}

static AxisMetaMusicRelease *
release_from_row(
	AxisDbResult *releases,
	guint         i
){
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
	return release;
}

static AxisMetaMusicTrack *
track_from_row(
	AxisDbResult *rows,
	guint         i
){
	AxisMetaMusicTrack *track = axis_meta_music_track_new();
	const gchar *codes;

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
	return track;
}

/* The stored releases of the album @title_id, the reference release first
 * and then the earliest, with their media (and, with @tracks, their tracks
 * and credits); each row is put in its place by maps of the releases,
 * media and tracks by id. */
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
	g_autoptr(GHashTable) by_id = g_hash_table_new(g_int64_hash, g_int64_equal);
	g_autoptr(GHashTable) by_medium = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	g_autoptr(GHashTable) by_track = g_hash_table_new(g_int64_hash, g_int64_equal);
	const gchar *params[1];
	guint i;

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
		AxisMetaMusicRelease *release = release_from_row(releases, i);

		g_ptr_array_add(result, release);
		g_hash_table_insert(by_id, &release->id, release);
	}
	for (i = 0; i < axis_db_result_get_n_rows(media); i++) {
		gint64 release_id = result_int(media, i, 0);
		AxisMetaMusicRelease *release = g_hash_table_lookup(by_id, &release_id);
		AxisMetaMusicMedium *medium;
		gint64 *key;

		if (release == NULL)
			continue;
		medium = axis_meta_music_medium_new();
		medium->position = (gint)result_int(media, i, 1);
		medium->format = result_text(media, i, 2);
		medium->name = result_text(media, i, 3);
		medium->track_count = (gint)result_int(media, i, 4);
		medium->data_tracks = result_bool(media, i, 5);
		g_ptr_array_add(release->media, medium);
		key = g_new(gint64, 1);
		*key = medium_key(release_id, medium->position);
		g_hash_table_insert(by_medium, key, medium);
	}
	if (!tracks) {
		*out = g_steal_pointer(&result);
		return TRUE;
	}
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
		gint64 key = medium_key(result_int(rows, i, 0), (gint)result_int(rows, i, 1));
		AxisMetaMusicMedium *medium = g_hash_table_lookup(by_medium, &key);
		AxisMetaMusicTrack *track;

		if (medium == NULL)
			continue;
		if (medium->tracks == NULL)
			medium->tracks = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_music_track_free);
		track = track_from_row(rows, i);
		g_ptr_array_add(medium->tracks, track);
		g_hash_table_insert(by_track, &track->id, track);
	}
	for (i = 0; i < axis_db_result_get_n_rows(credits); i++) {
		gint64 release_id = result_int(credits, i, 0);
		AxisMetaMusicRelease *release = g_hash_table_lookup(by_id, &release_id);
		AxisMetaMusicCredit *credit;
		GPtrArray **owner;

		if (release == NULL)
			continue;
		owner = &release->credits;
		if (!axis_db_result_is_null(credits, i, 1)) {
			gint64 track_id = result_int(credits, i, 1);
			AxisMetaMusicTrack *track = g_hash_table_lookup(by_track, &track_id);

			if (track == NULL)
				continue;
			owner = &track->credits;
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

/* One group of an album's releases: @releases[@from] to before [@to]. */
typedef struct
{
	const gchar     *title_id;
	const GPtrArray *releases;
	guint            from;
	guint            to;
} ReleaseGroup;

static gboolean
store_group_body(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	ReleaseGroup *group = data;
	g_autoptr(GHashTable) artists = artist_ids_new();
	guint i;

	for (i = group->from; i < group->to; i++) {
		if (!store_release(conn, artists, group->title_id, g_ptr_array_index(group->releases, i), error))
			return FALSE;
	}
	return TRUE;
}

typedef struct
{
	const gchar     *title_id;
	const GPtrArray *releases;
	guint            stored;	/* the first so many of them */
	gboolean         whole;
	gboolean         listing;
	const gchar     *region;
} ReleasesStore;

/* After the groups: what the list says of the releases it did not name, of
 * when it was read, and the reference release. */
static gboolean
store_releases_end(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	ReleasesStore *store = data;
	g_autoptr(GPtrArray) mbids = g_ptr_array_new();
	g_autofree gchar *mbid_array = NULL;
	const gchar *params[3];
	guint i;

	/* A list that names no release of an album that has some stored is not
	 * taken as whole: MusicBrainz keeps no album without a release, so it
	 * is an answer cut short, and marks nothing gone. */
	if (store->listing && store->whole && store->releases->len == 0) {
		g_autoptr(AxisDbResult) result = NULL;

		params[0] = store->title_id;
		if (!axis_db_conn_exec(conn, "SELECT EXISTS (SELECT 1 FROM meta_music_release WHERE title_id = $1::bigint"
		        " AND NOT gone)", 1, params, &result, error))
			return FALSE;
		if (result_bool(result, 0, 0))
			store->whole = FALSE;
	}
	for (i = 0; i < store->stored; i++)
		g_ptr_array_add(mbids, ((const AxisMetaMusicRelease *)g_ptr_array_index(store->releases, i))->mbid);
	mbid_array = axis_meta_sql_text_array(mbids);
	params[0] = store->title_id;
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
	return store_reference(conn, store->title_id, store->region, error);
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
	guint            *left_out,
	GError          **error
){
	g_autofree gchar *id_text = int_text(title_id);
	ReleasesStore store;
	ReleaseGroup group;
	guint total = 0;
	guint next = 0;

	if (taken_whole != NULL)
		*taken_whole = FALSE;
	if (left_out != NULL)
		*left_out = 0;
	group.title_id = id_text;
	group.releases = releases;
	/* A group at a time, each in its own transaction, until the most
	 * tracks Axis keeps of one album: the releases past them are left out,
	 * and the list is then not whole. */
	while (next < releases->len) {
		guint tracks = 0;
		guint end = next;

		while (end < releases->len && end - next < GROUP_RELEASES) {
			guint n = listed_tracks(g_ptr_array_index(releases, end));

			if (total + n > AXIS_META_MUSIC_MAX_ALBUM_TRACKS || (end > next && tracks + n > GROUP_TRACKS))
				break;
			tracks += n;
			total += n;
			end++;
		}
		if (end == next)
			break;
		group.from = next;
		group.to = end;
		if (!in_transaction(conn, store_group_body, &group, error))
			return FALSE;
		next = end;
	}
	if (left_out != NULL)
		*left_out = releases->len - next;
	store.title_id = id_text;
	store.releases = releases;
	store.stored = next;
	store.whole = whole && listing && next == releases->len;
	store.listing = listing;
	store.region = region;
	if (!in_transaction(conn, store_releases_end, &store, error))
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
