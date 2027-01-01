/*
 * axis-music-soulseek-store.c - the folders of Soulseek's answers that are kept
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, task 10.12; design.md section 15, "From answers to
 * releases".)  The folders that became releases of an album are stored with
 * the search that found them, and stand for each search of the album until
 * the profile's wait and a day are over, or its next answer replaces them.
 * Whether one can be fetched now is read each time: its peer may have banned
 * Axis, rest, or be at a long queue, its own listing may have refused it, and
 * the day's fetches may be used.
 */

#include "modules/music/axis-music-soulseek-private.h"
#include "modules/music/axis-music-words.h"

#include <string.h>

/* ── The album as a folder is fitted to it ──────────────────────── */

void
axis_music_soulseek_album_free(AxisMusicSoulseekAlbum *album)
{
	if (album == NULL)
		return;
	g_clear_pointer(&album->profile, axis_music_profile_free);
	g_clear_pointer(&album->releases, g_array_unref);
	g_clear_pointer(&album->wanted.found, g_hash_table_unref);
	g_clear_pointer(&album->memory, g_ptr_array_unref);
	g_free(album);
}

/* @text, kept as long as @album is. */
static const gchar *
keep(
	AxisMusicSoulseekAlbum *album,
	const gchar            *text
){
	gchar *kept = g_strdup(text);

	if (kept != NULL)
		g_ptr_array_add(album->memory, kept);
	return kept;
}

/* The releases that the import compares a download with (its load_releases()
 * and decide_files()): the group's official ones of audio only, or the one a
 * person chose, alone.  Of more than it compares, the one the album's songs are
 * counted against first. */
static gboolean
load_releases(
	AxisDbConn              *conn,
	const AxisAlbumFacts    *facts,
	AxisMusicSoulseekAlbum  *album,
	GError                 **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(AxisDbResult) tracks = NULL;
	g_autoptr(GString) ids = g_string_new("{");
	g_autoptr(GHashTable) places = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	g_autoptr(GPtrArray) lists = g_ptr_array_new_with_free_func((GDestroyNotify)g_array_unref);
	g_autoptr(GPtrArray) hads = g_ptr_array_new_with_free_func((GDestroyNotify)g_array_unref);
	g_autofree gchar *title = int_text(facts->title_id);
	g_autofree gchar *chosen = int_text(facts->chosen_elsewhere ? 0 : facts->chosen_release_id);
	g_autofree gchar *counted = int_text(axis_album_counted_release(facts));
	g_autofree gchar *most = int_text(AXIS_MUSIC_ASSIGN_MAX_CANDIDATES);
	g_autofree gchar *id = int_text(facts->id);
	const gchar *params[4] = { title, chosen, counted, most };
	gboolean various = axis_music_is_various(facts->artist);
	guint i;

	if (!axis_db_conn_exec(conn, "SELECT r.id, r.mbid, r.title, coalesce(extract(year FROM r.release_date)::integer, 0),"
	        " r.media_count FROM meta_music_release r WHERE r.title_id = $1::bigint AND NOT r.gone"
	        " AND CASE WHEN $2::bigint > 0 THEN r.id = $2::bigint"
	        "  ELSE r.audio_only AND (r.status IS NULL OR r.status = 'official') END"
	        " ORDER BY r.id = $3::bigint DESC, r.id LIMIT $4::bigint", 4, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisMusicSoulseekRelease release;
		gint64 *key = g_new(gint64, 1);

		memset(&release, 0, sizeof(release));
		*key = row_int(rows, i, 0);
		g_hash_table_insert(places, key, GUINT_TO_POINTER(i + 1));
		release.facts.release_id = keep(album, axis_db_result_get_text(rows, i, 1));
		release.facts.artist = album->wanted.artist;
		release.facts.various = various;
		release.facts.title = keep(album, axis_db_result_get_text(rows, i, 2));
		release.facts.group_title = keep(album, facts->title);
		release.facts.year = row_int(rows, i, 3) > 0 ? (gint)row_int(rows, i, 3) : -1;
		release.facts.first_year = facts->year > 0 ? facts->year : -1;
		release.facts.media = (gint)row_int(rows, i, 4);
		g_array_append_val(album->releases, release);
		g_ptr_array_add(lists, g_array_new(FALSE, TRUE, sizeof(AxisMusicTrackFacts)));
		g_ptr_array_add(hads, g_array_new(FALSE, TRUE, sizeof(gboolean)));
		g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", *key);
	}
	g_string_append_c(ids, '}');
	params[0] = ids->str;
	params[1] = id;
	if (!axis_db_conn_exec(conn, "SELECT t.release_id, t.medium, t.position, coalesce(t.length_ms, -1), t.title, rec.mbid,"
	        " EXISTS (SELECT 1 FROM music_file f JOIN library_file lf ON lf.id = f.file_id AND lf.state = 'present'"
	        "  WHERE f.album_id = $2::bigint AND f.recording_id = t.recording_id) FROM meta_music_track t"
	        " JOIN meta_music_recording rec ON rec.id = t.recording_id WHERE t.release_id = ANY ($1::bigint[])"
	        " ORDER BY t.release_id, t.medium, t.position", 2, params, &tracks, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(tracks); i++) {
		gint64 release_id = row_int(tracks, i, 0);
		guint place = GPOINTER_TO_UINT(g_hash_table_lookup(places, &release_id)) - 1;
		GArray *list = g_ptr_array_index(lists, place);
		gboolean had = row_bool(tracks, i, 6);
		AxisMusicTrackFacts track;

		if (list->len > AXIS_MUSIC_ASSIGN_MAX_TRACKS)
			continue;
		memset(&track, 0, sizeof(track));
		track.medium = (gint)row_int(tracks, i, 1);
		track.position = (gint)row_int(tracks, i, 2);
		track.index = (gint)list->len + 1;
		track.length_ms = row_int(tracks, i, 3);
		track.title = keep(album, axis_db_result_get_text(tracks, i, 4));
		track.recording_id = keep(album, axis_db_result_get_text(tracks, i, 5));
		g_array_append_val(list, track);
		g_array_append_val((GArray *)g_ptr_array_index(hads, place), had);
	}
	/* (One of no tracks, or of more than the import matches, is none.) */
	for (i = album->releases->len; i > 0; i--) {
		AxisMusicSoulseekRelease *release = &g_array_index(album->releases, AxisMusicSoulseekRelease, i - 1);
		GArray *list = g_ptr_array_index(lists, i - 1);
		GArray *had = g_ptr_array_index(hads, i - 1);

		if (list->len == 0 || list->len > AXIS_MUSIC_ASSIGN_MAX_TRACKS) {
			g_array_remove_index(album->releases, i - 1);
			continue;
		}
		release->facts.n_tracks = list->len;
		release->facts.tracks = g_memdup2(list->data, list->len * sizeof(AxisMusicTrackFacts));
		g_ptr_array_add(album->memory, (gpointer)release->facts.tracks);
		release->had = g_memdup2(had->data, had->len * sizeof(gboolean));
		g_ptr_array_add(album->memory, (gpointer)release->had);
	}
	return TRUE;
}

gboolean
axis_music_soulseek_album_load(
	AxisMusic               *self,
	gint64                   album_id,
	AxisMusicSoulseekAlbum **album_out,
	GError                 **error
){
	g_autoptr(AxisMusicSoulseekAlbum) album = NULL;
	g_autoptr(AxisAlbumFacts) facts = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) found = NULL;
	g_autofree gchar *problem = NULL;
	g_autofree gchar *counted = NULL;
	const gchar *params[1];
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	*album_out = NULL;
	if (!axis_music_get(self, album_id, &facts, error))
		return FALSE;
	if (facts == NULL)
		return TRUE;
	album = g_new0(AxisMusicSoulseekAlbum, 1);
	album->memory = g_ptr_array_new_with_free_func(g_free);
	album->releases = g_array_new(FALSE, TRUE, sizeof(AxisMusicSoulseekRelease));
	album->wanted.found = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	album->title_id = facts->title_id;
	album->wanted.artist = keep(album, facts->artist);
	if (!axis_music_profile_get(self, facts->profile_id, &album->profile, error))
		return FALSE;
	album->usable = album->profile != NULL && axis_music_rules_read(album->profile->formats, album->profile->kept_as,
		album->profile->preferred, album->profile->wait_days, &album->rules, &problem);
	if (album->usable) {
		album->rules.name = album->profile->name;
		album->rules.unstated_ok = album->profile->unstated_ok;
		album->rules.refused_words = album->profile->refused_words;
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	counted = int_text(axis_album_counted_release(facts));
	params[0] = counted;
	/* (One song of no known length: the album's is not known.) */
	ok = load_releases(conn, facts, album, error) &&
		axis_db_conn_exec(conn, "SELECT r.media_count, CASE WHEN count(t.id) > 0 AND bool_and(coalesce(nullif(t.length_ms,"
			" 0), c.length_ms, 0) > 0) THEN sum(coalesce(nullif(t.length_ms, 0), c.length_ms)) ELSE 0 END::bigint"
			" FROM meta_music_release r LEFT JOIN meta_music_track t ON t.release_id = r.id"
			" LEFT JOIN meta_music_recording c ON c.id = t.recording_id WHERE r.id = $1::bigint GROUP BY r.id", 1, params,
			&row, error) &&
		axis_db_conn_exec(conn, "SELECT DISTINCT ON (x.folder_key) x.folder_key, x.found_format, coalesce(x.found_kbps, 0)"
			" FROM music_soulseek_fetch x WHERE x.found_format IS NOT NULL ORDER BY x.folder_key, x.id DESC", 0, NULL, &found,
			error);
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		return FALSE;
	if (axis_db_result_get_n_rows(row) > 0) {
		album->discs = (gint)row_int(row, 0, 0);
		album->length_ms = row_int(row, 0, 1);
	}
	for (i = 0; i < axis_db_result_get_n_rows(found); i++) {
		AxisMusicSoulseekFound *one = g_new0(AxisMusicSoulseekFound, 1);

		one->format = axis_music_format_from_key(axis_db_result_get_text(found, i, 1));
		one->kbps = (gint)row_int(found, i, 2);
		g_hash_table_insert(album->wanted.found, g_strdup(axis_db_result_get_text(found, i, 0)), one);
	}
	album->wanted.releases = (const AxisMusicSoulseekRelease *)(gconstpointer)album->releases->data;
	album->wanted.n_releases = album->releases->len;
	*album_out = g_steal_pointer(&album);
	return TRUE;
}

void
axis_music_soulseek_album_judge(
	const AxisMusicSoulseekAlbum *album,
	gint64                        now,
	AxisMusicJudge               *judge
){
	memset(judge, 0, sizeof(*judge));
	judge->rules = &album->rules;
	judge->length_ms = album->length_ms;
	judge->discs = album->discs;
	judge->now_us = now;
}

/* ── Stored ─────────────────────────────────────────────────────── */

static gchar *
real_text(gdouble value)
{
	gchar buffer[G_ASCII_DTOSTR_BUF_SIZE];

	return g_strdup(g_ascii_formatd(buffer, sizeof(buffer), "%.4f", value));
}

gboolean
axis_music_soulseek_folders_store(
	AxisDbConn       *conn,
	const gchar      *search,
	const GPtrArray  *folders,
	const gchar      *refused,
	GError          **error
){
	const gchar *about[2] = { search, refused };
	guint i;

	if (!axis_db_conn_exec(conn, "DELETE FROM music_soulseek_folder f USING music_soulseek_search o, music_soulseek_search n"
	        " WHERE n.id = $1::bigint AND o.album_id = n.album_id AND o.id <> n.id AND f.search_id = o.id"
	        " AND NOT EXISTS (SELECT 1 FROM music_soulseek_fetch x WHERE x.folder_id = f.id AND x.ended_at IS NULL)", 1,
	        about, NULL, error) ||
	    /* (An answer that is replaced stands for no search any more.) */
	    !axis_db_conn_exec(conn, "UPDATE music_soulseek_search o SET kept_until = NULL FROM music_soulseek_search n"
	        " WHERE n.id = $1::bigint AND o.album_id = n.album_id AND o.id <> n.id AND o.kept_until IS NOT NULL", 1, about,
	        NULL, error) ||
	    !axis_db_conn_exec(conn, "UPDATE music_soulseek_search SET refused = $2::jsonb WHERE id = $1::bigint", 2, about, NULL,
	        error))
		return FALSE;
	for (i = 0; i < folders->len; i++) {
		const AxisMusicSoulseekFolder *folder = g_ptr_array_index(folders, i);
		g_autofree gchar *parts = axis_music_soulseek_parts_json(folder);
		g_autofree gchar *files = axis_music_soulseek_files_json(folder);
		g_autofree gchar *format = axis_music_format_key(folder->format);
		g_autofree gchar *rate_size = real_text(folder->rate_size);
		g_autofree gchar *rate = real_text(folder->rate);
		g_autofree gchar *fit = real_text(folder->fit);
		g_autofree gchar *queue = int_text(MAX(folder->queue_length, 0));
		g_autofree gchar *speed = int_text(MAX(folder->speed, 0));
		const gchar *params[14] = { search, folder->user, folder->folder, folder->key, parts, files, format, rate_size, rate,
			fit, folder->whole ? "true" : "false", folder->free_slot ? "true" : "false", queue, speed };

		if (!axis_db_conn_exec(conn, "INSERT INTO music_soulseek_folder (search_id, username, folder, key, discs, files,"
		        " format, rate_size, rate, fit, whole, free_slot, queue_length, speed, kept_until) SELECT s.id, $2, $3, $4,"
		        " $5::jsonb, $6::jsonb, $7, $8::real, $9::real, $10::real, $11::boolean, $12::boolean, $13::bigint,"
		        " $14::bigint, s.kept_until FROM music_soulseek_search s WHERE s.id = $1::bigint AND s.kept_until IS NOT NULL",
		        14, params, NULL, error))
			return FALSE;
	}
	return TRUE;
}

AxisMusicSoulseekFolder *
axis_music_soulseek_folder_from(
	AxisDbResult *row,
	guint         index,
	guint         column
){
	AxisMusicSoulseekFolder *folder = axis_music_soulseek_folder_read(axis_db_result_get_text(row, index, column + 1),
		axis_db_result_get_text(row, index, column + 2), axis_db_result_get_text(row, index, column + 3),
		axis_db_result_get_text(row, index, column + 4));
	const gchar *refused = axis_db_result_get_text(row, index, column + 13);
	const gchar *is = axis_db_result_get_text(row, index, column + 14);

	if (folder == NULL)
		return NULL;
	folder->id = row_int(row, index, column);
	folder->format = axis_music_format_from_key(axis_db_result_get_text(row, index, column + 5));
	folder->depth = folder->format == AXIS_MUSIC_FORMAT_FLAC_24 || folder->format == AXIS_MUSIC_FORMAT_ALAC_24 ? 24 : 0;
	folder->rate_size = g_ascii_strtod(axis_db_result_get_text(row, index, column + 6), NULL);
	folder->rate = g_ascii_strtod(axis_db_result_get_text(row, index, column + 7), NULL);
	folder->fit = g_ascii_strtod(axis_db_result_get_text(row, index, column + 8), NULL);
	folder->whole = row_bool(row, index, column + 9);
	folder->free_slot = row_bool(row, index, column + 10);
	folder->queue_length = row_int(row, index, column + 11);
	folder->speed = row_int(row, index, column + 12);
	axis_music_soulseek_folder_claims(folder);
	if (is != NULL) {
		AxisMusicSoulseekFound found;

		found.format = axis_music_format_from_key(is);
		found.kbps = axis_db_result_is_null(row, index, column + 15) ? 0 : (gint)row_int(row, index, column + 15);
		axis_music_soulseek_folder_found(folder, &found);
	}
	if (refused != NULL) {
		folder->code = "listing";
		folder->refused = g_strdup(refused);
	}
	return folder;
}

/* ── What is used ───────────────────────────────────────────────── */

gboolean
axis_music_soulseek_used(
	AxisMusic                *self,
	AxisDbConn               *conn,
	const AxisMusicSoulseek  *source,
	gboolean                  person,
	gint64                    now,
	AxisMusicSoulseekUsed    *used,
	GError                  **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *at = int_text(now);
	g_autofree gchar *from = int_text(source->half_until_us - (gint64)AXIS_MUSIC_SOULSEEK_HALF_S * SECOND);
	const gchar *params[2] = { at, from };
	gint64 most = axis_music_soulseek_limit(self, AXIS_MUSIC_SETTING_SOULSEEK_FETCHES, 10);
	gint64 midnight = axis_music_soulseek_midnight(now);
	gboolean half = source->half_until_us > now;
	gboolean day_used;

	memset(used, 0, sizeof(*used));
	/* (A use up to a day ahead was made before the clock was set back.) */
	if (!axis_db_conn_exec(conn, "WITH u AS (SELECT kind, person, at >= date_trunc('day', " AT("$1") ", 'UTC') AS day,"
	        " at >= " AT("$2") " AS half FROM music_soulseek_use WHERE kind IN ('fetch', 'listing') AND made"
	        "  AND at < " AT("$1") " + interval '1 day')"
	        " SELECT count(*) FILTER (WHERE kind = 'fetch' AND day), count(*) FILTER (WHERE kind = 'fetch' AND day AND NOT"
	        " person), count(*) FILTER (WHERE kind = 'fetch' AND half), count(*) FILTER (WHERE kind = 'fetch' AND half AND"
	        " NOT person), count(*) FILTER (WHERE kind = 'listing' AND day), count(*) FILTER (WHERE kind = 'listing' AND"
	        " half), count(*) FILTER (WHERE kind = 'listing' AND day AND NOT person), count(*) FILTER (WHERE kind = 'listing'"
	        " AND half AND NOT person) FROM u", 2, params, &row, error))
		return FALSE;
	day_used = row_int(row, 0, 0) >= most || (!person && row_int(row, 0, 1) >= most / 2);
	used->fetches = day_used || (half && (row_int(row, 0, 2) >= most / 2 || (!person && row_int(row, 0, 3) >= most / 4)));
	if (used->fetches)
		used->fetches_until_us = day_used ? midnight : source->half_until_us;
	/* (As of the fetches, the schedule has half of them: a person's fetch takes one
	 * too when its peer is offline.) */
	used->listings_left = AXIS_MUSIC_SOULSEEK_DAY_LISTINGS - row_int(row, 0, 4);
	if (!person)
		used->listings_left = MIN(used->listings_left, AXIS_MUSIC_SOULSEEK_DAY_LISTINGS / 2 - row_int(row, 0, 6));
	day_used = used->listings_left <= 0;
	if (half) {
		used->listings_left = MIN(used->listings_left, AXIS_MUSIC_SOULSEEK_DAY_LISTINGS / 2 - row_int(row, 0, 5));
		if (!person)
			used->listings_left = MIN(used->listings_left, AXIS_MUSIC_SOULSEEK_DAY_LISTINGS / 4 - row_int(row, 0, 7));
	}
	used->listings_left = MAX(used->listings_left, 0);
	used->listings = used->listings_left == 0;
	if (used->listings)
		used->listings_until_us = day_used ? midnight : source->half_until_us;
	return TRUE;
}

/* ── The kept answer ────────────────────────────────────────────── */

static void
kept_free(AxisMusicSoulseekKept *kept)
{
	axis_music_soulseek_folder_free(kept->folder);
	g_free(kept->why);
	g_free(kept);
}

static gint
compare_kept(
	gconstpointer a,
	gconstpointer b
){
	const AxisMusicSoulseekKept *first = *(AxisMusicSoulseekKept *const *)a;
	const AxisMusicSoulseekKept *second = *(AxisMusicSoulseekKept *const *)b;

	return axis_music_soulseek_folder_compare(first->folder, second->folder, NULL);
}

gboolean
axis_music_soulseek_kept_load(
	AxisMusic                *self,
	AxisDbConn               *conn,
	const AxisMusicSoulseek  *source,
	gint64                    album_id,
	gboolean                  by_hand,
	gint64                    now,
	GPtrArray               **kept_out,
	gboolean                 *answered,
	gchar                   **shut,
	GError                  **error
){
	g_autoptr(GPtrArray) kept = g_ptr_array_new_with_free_func((GDestroyNotify)kept_free);
	g_autoptr(AxisDbResult) about = NULL;
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *album = int_text(album_id);
	g_autofree gchar *at = int_text(now);
	g_autofree gchar *newest = NULL;
	const gchar *params[3] = { album, at, NULL };
	AxisMusicSoulseekUsed used;
	const gchar *closed = axis_music_soulseek_closed(source, now);
	gboolean person;
	guint i;

	*kept_out = NULL;
	*answered = FALSE;
	*shut = NULL;
	if (!axis_db_conn_exec(conn, "SELECT s.id, s.person, (SELECT count(*) FROM music_soulseek_strike k WHERE k.album_id ="
	        " s.album_id AND NOT k.person"
	        " AND k.fault IN ('banned', 'limit', 'peer', 'folder') AND k.at > " AT("$2") " - interval '365 days') FROM music_soulseek_search s"
	        " WHERE s.album_id = $1::bigint AND s.state = 'read' AND s.kept_until > " AT("$2") " ORDER BY s.id DESC LIMIT 1",
	        2, params, &about, error))
		return FALSE;
	if (axis_db_result_get_n_rows(about) == 0) {
		*kept_out = g_steal_pointer(&kept);
		return TRUE;
	}
	*answered = TRUE;
	params[2] = newest = int_text(row_int(about, 0, 0));
	person = by_hand || row_bool(about, 0, 1);
	if (!axis_music_soulseek_used(self, conn, source, person, now, &used, error))
		return FALSE;
	if (closed != NULL)
		*shut = g_strdup(closed);
	else if (source->seen != AXIS_MUSIC_SOULSEEK_LOGGED_IN)
		*shut = g_strdup(source->seen == AXIS_MUSIC_SOULSEEK_LOGGED_OUT ? "slskd is not logged in to Soulseek" :
			"slskd did not answer");
	else if (source->fetch_failing_until_us > now)
		*shut = g_strdup(g_strcmp0(source->fetch_fault, "setup") == 0 ?
			"slskd is set up so that it cannot take Axis's downloads" : "slskd failed the last folders it was asked for");
	else if (used.listings)
		*shut = g_strdup(AXIS_MUSIC_SOULSEEK_NO_LISTINGS);
	else if (used.fetches)
		*shut = g_strdup("the folders that may be fetched from it for now were fetched");
	else if (!person && row_int(about, 0, 2) >= AXIS_MUSIC_SOULSEEK_ALBUM_FETCHES)
		*shut = g_strdup_printf("%d folders that Axis took for this album by itself failed, which is the most",
			AXIS_MUSIC_SOULSEEK_ALBUM_FETCHES);
	if (!axis_db_conn_exec(conn, "SELECT " AXIS_MUSIC_SOULSEEK_FOLDER_COLUMNS ", f.search_id,"
	        " coalesce(" AXIS_MUSIC_SOULSEEK_BANNED ", false), coalesce(p.rests_until > " AT("$2") ", false),"
	        " coalesce(p.why, 'it rests'), (SELECT count(*) FROM music_soulseek_use u WHERE u.search_id = f.search_id"
	        "  AND u.kind = 'listing' AND u.made),"
	        " EXISTS (SELECT 1 FROM music_blocklist b WHERE b.album_id = s.album_id AND b.name_key = f.key"
	        "  AND (b.expires_at IS NULL OR b.expires_at > now())),"
	        " (SELECT sum(greatest(x.part_tries, 1)) FROM music_soulseek_fetch x WHERE x.folder_key = f.key AND x.fault = 'slskd'"
	        "  AND x.ended_at > " AT("$2") " - interval '24 hours')"
	        " FROM music_soulseek_folder f JOIN music_soulseek_search s ON s.id = f.search_id"
	        " LEFT JOIN music_soulseek_peer p ON p.username = f.username"
	        " WHERE s.album_id = $1::bigint AND s.id = $3::bigint AND f.kept_until > " AT("$2") " ORDER BY f.id", 3, params,
	        &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		const guint n = AXIS_MUSIC_SOULSEEK_N_FOLDER_COLUMNS;
		AxisMusicSoulseekFolder *folder = axis_music_soulseek_folder_from(rows, i, 0);
		AxisMusicSoulseekKept *one;

		if (folder == NULL)
			continue;
		one = g_new0(AxisMusicSoulseekKept, 1);
		one->folder = folder;
		one->search_id = row_int(rows, i, n);
		if (folder->refused != NULL) {
			one->never = TRUE;
			one->why = g_strdup_printf("its peer's own listing of it refused it: %s", folder->refused);
		} else if (row_bool(rows, i, n + 5)) {
			one->blocked = TRUE;
			one->why = g_strdup("it is on the album's blocklist");
		} else if (row_bool(rows, i, n + 1)) {
			one->never = TRUE;
			one->why = g_strdup("its peer banned Axis");
		} else if (row_bool(rows, i, n + 2)) {
			one->why = g_strdup_printf("its peer is asked for nothing for now: %s", axis_db_result_get_text(rows, i, n + 3));
		} else if (row_int(rows, i, n + 6) >= AXIS_MUSIC_SOULSEEK_SLSKD_FAILED) {
			one->chosen_ok = TRUE;
			one->why = g_strdup("slskd failed it twice within a day");
		} else if (folder->queue_length >= AXIS_MUSIC_SOULSEEK_QUEUE_MOST) {
			one->chosen_ok = TRUE;
			one->why = g_strdup_printf("its peer has a queue of %" G_GINT64_FORMAT " files", folder->queue_length);
		} else if (!folder->whole && row_int(rows, i, n + 4) >= AXIS_MUSIC_SOULSEEK_ANSWER_LISTINGS) {
			one->why = g_strdup_printf("its answer lists only some of its songs, and %d folders of that answer were listed "
				"already", AXIS_MUSIC_SOULSEEK_ANSWER_LISTINGS);
		} else if (!folder->whole && used.listings_left < (gint64)folder->parts->len) {
			one->why = g_strdup("its answer lists only some of its songs, and too few of the day's listings are left");
		}
		g_ptr_array_add(kept, one);
	}
	g_ptr_array_sort(kept, compare_kept);
	*kept_out = g_steal_pointer(&kept);
	return TRUE;
}

gboolean
axis_music_soulseek_kept_now(
	AxisMusic   *self,
	gint64       album_id,
	gboolean     by_hand,
	GPtrArray  **kept,
	gboolean    *answered,
	gchar      **shut,
	GError     **error
){
	g_autoptr(AxisMusicSoulseek) source = NULL;
	AxisDbConn *conn;
	gint64 now = 0;
	gboolean ok;

	if (!axis_music_soulseek_get(self, &source, error))
		return FALSE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_music_soulseek_now(self, conn, &now, error) &&
		axis_music_soulseek_kept_load(self, conn, source, album_id, by_hand, now, kept, answered, shut, error);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_music_soulseek_kept_preferred(
	const AxisMusicSoulseekAlbum *album,
	const GPtrArray              *kept,
	gint64                        now
){
	AxisMusicJudge judge;
	guint i;

	if (!album->usable)
		return FALSE;
	axis_music_soulseek_album_judge(album, now, &judge);
	for (i = 0; i < kept->len; i++) {
		const AxisMusicSoulseekKept *one = g_ptr_array_index(kept, i);
		g_autoptr(AxisQualityVerdict) verdict = NULL;
		AxisMusicJudged judged;

		if (one->why != NULL)
			continue;
		verdict = axis_quality_verdict_new();
		memset(&judged, 0, sizeof(judged));
		axis_music_soulseek_folder_judge(one->folder, &judge, verdict, &judged);
		if (verdict->accepted && judged.preferred)
			return TRUE;
	}
	return FALSE;
}
