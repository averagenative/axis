/*
 * axis-meta-musicbrainz.c - MusicBrainz as the details provider of music
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "meta/axis-meta-musicbrainz.h"
#include "meta/axis-meta-musicbrainz-assumed.h"
#include "meta/axis-meta-private.h"

#include <string.h>

#include "probe/axis-probe-json.h"

/* An answer as large as the most read, at the density of an honest one (at
 * least 10 bytes a value), stays within the JSON reader's most values
 * (task 1.74): an answer is refused for its size before its values run
 * out.  Written as a product, so that no division rounds it true. */
G_STATIC_ASSERT(AXIS_META_MUSICBRAINZ_MAX_ANSWER_BYTES <= 10 * AXIS_JSON_MAX_NODES);

/* Where a cover of coverartarchive.org is redirected to: the Internet
 * Archive's download host, then one of its storage hosts (A7). */
static const gchar *const image_hosts[] = {
	AXIS_META_COVERART_REDIRECT_HOST, AXIS_META_COVERART_REDIRECT_SUBDOMAINS, NULL
};

/* ── Requests ───────────────────────────────────────────────────── */

gboolean
axis_meta_musicbrainz_is_busy(
	guint        status,
	gint64       wait_s,
	const gchar *zone
){
	if (status != 503 || wait_s < 0 || wait_s > AXIS_META_MUSICBRAINZ_BUSY_WAIT_S)
		return FALSE;
	return zone == NULL || zone[0] == '\0' || strcmp(zone, "global") == 0 || strcmp(zone, "search") == 0;
}

/* Whether @fetch's end came before the request got its turn: it is there, or
 * nothing but the pace (or a busy service's second) held the request. */
static gboolean
ended(AxisMetaFetch *fetch)
{
	AxisMetaLimitStatus status;
	gint64 soon = g_get_real_time() + (gint64)AXIS_META_MUSICBRAINZ_BUSY_WAIT_S * G_USEC_PER_SEC;
	gboolean held;

	if (fetch->end_us == 0)
		return FALSE;
	if (g_get_monotonic_time() >= fetch->end_us)
		return TRUE;
	memset(&status, 0, sizeof(status));
	axis_meta_limiter_get_status(fetch->provider->limiter, &status);
	held = MAX(status.paused_until_us, status.backoff_until_us) > soon;
	axis_meta_limit_status_clear(&status);
	return !held;
}

/*
 * One GET, sent again when MusicBrainz turns it away (spec: "Busy", "Asked to
 * slow down"); the limiter holds every request for the wait asked for, and
 * keeps the pace.
 *
 *  - Busy (axis_meta_musicbrainz_is_busy()): again and again until the time
 *    the caller gave (busy_until_us); without one, a person's request
 *    AXIS_META_MUSICBRAINZ_PERSON_TRIES times in all, within
 *    AXIS_META_MUSICBRAINZ_PERSON_BUSY_MS of when it was first sent, the
 *    background's twice.
 *  - Any other wait asked for (this address's): once more when the wait ends
 *    within the caller's time.
 *
 * A busy answer is an answer: it ends the failures in a row that hold
 * MusicBrainz back, as any answer does (the wait it asks for is kept).  No
 * request starts at the caller's end (end_us) or later.
 *
 * A person waits for no more than their turn's time, the limit for opening a
 * connection and one answer's, however many requests it comes to: the wait
 * for another request that is out, each handshake and the busy repeats are
 * all within the first two (connect_by_us).
 */
static gboolean
get(
	AxisMetaFetch  *fetch,
	const gchar    *path,
	GBytes        **body,
	const gchar   **data,
	gsize          *length,
	GError        **error
){
	const gint64 turn = fetch->deadline_us;
	const gint64 deadline = fetch->end_us != 0 ? MIN(turn, fetch->end_us) : turn;
	const gboolean person = fetch->first && fetch->busy_until_us == 0;
	const guint person_busy_ms = fetch->meta->tuning.person_busy_ms != 0 ? fetch->meta->tuning.person_busy_ms :
		AXIS_META_MUSICBRAINZ_PERSON_BUSY_MS;
	gint64 until = fetch->busy_until_us;
	const guint tries = fetch->busy_until_us != 0 ? G_MAXUINT : fetch->first ? AXIS_META_MUSICBRAINZ_PERSON_TRIES : 2;
	gboolean repeated = FALSE;
	guint busy = 0;
	gboolean ok;

	fetch->busy = FALSE;
	fetch->late = FALSE;
	fetch->unconnected = FALSE;
	if (fetch->end_us != 0 && g_get_monotonic_time() >= fetch->end_us) {
		fetch->late = TRUE;
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_RATE_LIMITED, "there was no time left to ask "
			"MusicBrainz");
		return FALSE;
	}
	fetch->deadline_us = deadline;
	fetch->connect_by_us = person ? deadline + (gint64)axis_meta_fetch_connect_ms(fetch) * 1000 : 0;
	fetch->free_by_us = fetch->connect_by_us;
	for (;;) {
		g_autoptr(GError) local = NULL;
		const guint before = fetch->requests;

		ok = axis_meta_fetch_get(fetch, path, body, &local);
		if (ok || g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND))
			fetch->answered++;
		if (ok)
			break;
		if (!g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_RATE_LIMITED)) {
			fetch->busy = FALSE;
			g_propagate_error(error, g_steal_pointer(&local));
			break;
		}
		if (fetch->requests > before && axis_meta_musicbrainz_is_busy(fetch->failed_status, fetch->failed_wait_s,
		        fetch->failed_zone)) {
			axis_meta_limiter_answered(fetch->provider->limiter);
			fetch->turned_away++;
			fetch->busy = TRUE;
			/* (From when it was sent: opening the connection can take
			 * longer than all the tries.) */
			if (person && until == 0)
				until = MIN(fetch->sent_us + (gint64)person_busy_ms * 1000, fetch->connect_by_us);
			fetch->free_by_us = 0;
			if (++busy < tries && (until == 0 || g_get_monotonic_time() < until)) {
				/* (The repeat's turn comes before then, or it is not sent.) */
				if (until != 0)
					fetch->deadline_us = until;
				continue;
			}
		} else if (fetch->requests > before) {
			fetch->busy = FALSE;
			if (AXIS_META_MUSICBRAINZ_RETRIES_AFTER_WAIT && !repeated) {
				repeated = TRUE;
				fetch->deadline_us = deadline;
				continue;
			}
		}
		if (!fetch->busy && fetch->requests == before)
			fetch->late = ended(fetch);
		/* (No turn left for a repeat: what turned the last one away.) */
		if (!fetch->busy)
			g_propagate_error(error, g_steal_pointer(&local));
		else if (busy > 1)
			g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_RATE_LIMITED,
				"MusicBrainz is busy, and Axis asked again by itself, %u times in all", busy);
		else
			g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_RATE_LIMITED,
				"MusicBrainz is busy, and there was no time to ask it again");
		break;
	}
	fetch->deadline_us = turn;
	if (ok) {
		fetch->busy = FALSE;
		*data = g_bytes_get_data(*body, length);
	}
	return ok;
}

static gboolean
not_albums(
	AxisMetaKind   kind,
	GError       **error
){
	if (kind == AXIS_META_KIND_ALBUM)
		return FALSE;
	g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "MusicBrainz knows about music only");
	return TRUE;
}

static gboolean
not_an_id(
	const gchar  *mbid,
	GError      **error
){
	if (axis_meta_mbid_valid(mbid))
		return FALSE;
	g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "that is not a MusicBrainz id");
	return TRUE;
}

/* Words the search finds nothing for. */
static gboolean
no_words(
	GPtrArray **results,
	GError    **error
){
	*results = g_ptr_array_new();
	return TRUE;
}

gchar *
axis_meta_musicbrainz_query(
	const gchar *field,
	const gchar *words,
	const gchar *artist
){
	static const gchar and_artist[] = " AND artist:\"\"";
	g_autofree gchar *own = NULL;
	g_autofree gchar *by = NULL;
	gsize room;

	/* The whole query fits: field:"" and, with an artist, AND artist:"". */
	room = AXIS_META_MUSIC_QUERY_MAX_BYTES - strlen(field) - 3;
	if (artist != NULL)
		by = axis_meta_music_query_words(artist, (room - (sizeof(and_artist) - 1)) / 2);
	if (by != NULL)
		room -= (sizeof(and_artist) - 1) + strlen(by);
	own = axis_meta_music_query_words(words, room);
	if (own == NULL)
		return NULL;
	if (by == NULL)
		return g_strdup_printf("%s:\"%s\"", field, own);
	return g_strdup_printf("%s:\"%s\" AND artist:\"%s\"", field, own, by);
}

/* The words of @text joined with " AND " in at most @room bytes, or %NULL;
 * *@all: whether every word fitted. */
static gchar *
words_joined(
	const gchar *text,
	gsize        room,
	gboolean    *all
){
	g_auto(GStrv) words = g_strsplit(text, " ", -1);
	GString *out = g_string_new(NULL);
	guint i;

	*all = TRUE;
	for (i = 0; words[i] != NULL; i++) {
		g_autofree gchar *lower = NULL;
		g_autofree gchar *word = NULL;

		if (words[i][0] == '\0' || !g_utf8_validate(words[i], -1, NULL))
			continue;
		lower = g_utf8_strdown(words[i], -1);
		/* (Its own room is twice its bytes, so that it is escaped whole.) */
		word = axis_meta_music_query_words(lower, 2 * strlen(lower));
		if (word == NULL)
			continue;
		if (out->len + (out->len > 0 ? 5 : 0) + strlen(word) > room) {
			*all = FALSE;
			break;
		}
		if (out->len > 0)
			g_string_append(out, " AND ");
		g_string_append(out, word);
	}
	return g_string_free(out, out->len == 0);
}

/* "(a AND b)", or of several "((a AND b) OR (c))", in at most @room bytes. */
static gchar *
any_of(
	const gchar *const *texts,
	gsize               room
){
	g_autoptr(GString) out = g_string_new(NULL);
	guint n = 0;
	guint i;

	for (i = 0; texts != NULL && texts[i] != NULL; i++) {
		/* (Its own brackets, " OR " before it, and those about them all.) */
		gsize taken = out->len + (n > 0 ? 4 : 0) + 4;
		g_autofree gchar *joined = NULL;
		gboolean all = FALSE;

		if (taken >= room)
			break;
		joined = words_joined(texts[i], room - taken, &all);
		if (joined == NULL || (n > 0 && !all))
			continue;
		g_string_append_printf(out, "%s(%s)", n > 0 ? " OR " : "", joined);
		n++;
	}
	if (n == 0)
		return NULL;
	return n == 1 ? g_strdup(out->str) : g_strdup_printf("(%s)", out->str);
}

gchar *
axis_meta_musicbrainz_words_query(
	const gchar        *field,
	const gchar *const *words,
	const gchar *const *artists
){
	/* field:... AND artist:... */
	const gsize room = AXIS_META_MUSIC_QUERY_MAX_BYTES - strlen(field) - 1 - strlen(" AND artist:");
	g_autofree gchar *by = any_of(artists, room / 2);
	g_autofree gchar *own = by != NULL ? any_of(words, room - strlen(by)) : NULL;

	if (own == NULL)
		return NULL;
	return g_strdup_printf("%s:%s AND artist:%s", field, own, by);
}

/* The query parameter's value: the query escaped for the address. */
static gchar *
query_param(const gchar *query)
{
	return g_uri_escape_string(query, NULL, FALSE);
}

/* One page of answers left some entries out: a search is partly read, and
 * a list not whole; the first reason is kept for the page either way. */
static void
note_page(
	AxisMetaFetch                 *fetch,
	const AxisMetaMusicbrainzPage *page,
	gboolean                       search
){
	if (page->left_out == 0)
		return;
	axis_meta_fetch_note_partly(fetch, page->left_out, page->why);
	if (!search)
		axis_meta_fetch_note_left_out(fetch, page->left_out);
}

/* ── The table's calls: albums ──────────────────────────────────── */

/* One page of the release groups that @query finds. */
static gboolean
search_groups(
	AxisMetaFetch  *fetch,
	const gchar    *query,
	guint           page,
	GPtrArray     **results,
	GError        **error
){
	const guint offset = (page - 1) * AXIS_META_MUSICBRAINZ_GROUP_RESULTS;
	g_autofree gchar *param = query_param(query);
	g_autofree gchar *path = g_strdup_printf("/ws/2/release-group?query=%s&limit=%d&offset=%u&fmt=json", param,
		AXIS_META_MUSICBRAINZ_GROUP_RESULTS, offset);
	g_autoptr(GBytes) body = NULL;
	AxisMetaMusicbrainzPage found;
	const gchar *data = NULL;
	gsize length = 0;

	if (!get(fetch, path, &body, &data, &length, error) ||
	    !axis_meta_musicbrainz_parse_groups(data, length, FALSE, results, &found, error))
		return FALSE;
	note_page(fetch, &found, TRUE);
	axis_meta_fetch_set_found(fetch, found.count, found.count > (gint64)(offset + found.listed));
	axis_meta_musicbrainz_page_clear(&found);
	return TRUE;
}

static gboolean
mb_search(
	const AxisMetaProviderInfo  *info,
	AxisMetaFetch               *fetch,
	AxisMetaKind                 kind,
	const gchar                 *text,
	gint                         year,
	guint                        page,
	GPtrArray                  **results,
	GError                     **error
){
	g_autofree gchar *artist = NULL;
	g_autofree gchar *album = NULL;
	g_autofree gchar *query = NULL;
	guint i;

	*results = NULL;
	if (not_albums(kind, error))
		return FALSE;
	/* "Bo Sample - Copperfen Nights" is an artist and an album. */
	axis_meta_music_split_query(text, &artist, &album);
	query = axis_meta_musicbrainz_query("releasegroup", album, artist);
	if (query == NULL)
		return no_words(results, error);
	if (!search_groups(fetch, query, MAX(page, 1), results, error))
		return FALSE;
	/* A year narrows the results to albums first out then. */
	for (i = (*results)->len; year != 0 && i > 0; i--) {
		const AxisMetaTitle *title = g_ptr_array_index(*results, i - 1);

		if (title->year != 0 && title->year != year)
			g_ptr_array_remove_index(*results, i - 1);
	}
	return TRUE;
}

/* A release group's full record.  Asked for an id that MusicBrainz merged
 * into another, it answers with that one (A5): the album part then names
 * the id asked for, so that the stored album takes the new id and keeps the
 * old one beside it. */
static gboolean
mb_title(
	const AxisMetaProviderInfo  *info,
	AxisMetaFetch               *fetch,
	AxisMetaKind                 kind,
	const gchar                 *id,
	AxisMetaTitle              **title,
	GError                     **error
){
	g_autofree gchar *path = NULL;
	g_autoptr(GBytes) body = NULL;
	const gchar *data = NULL;
	gsize length = 0;

	*title = NULL;
	if (not_albums(kind, error) || not_an_id(id, error))
		return FALSE;
	path = g_strdup_printf("/ws/2/release-group/%s?inc=artist-credits&fmt=json", id);
	if (!get(fetch, path, &body, &data, &length, error) ||
	    !axis_meta_musicbrainz_parse_group(data, length, title, error))
		return FALSE;
	if (strcmp((*title)->provider_id, id) != 0)
		(*title)->album->merged_from = g_strdup(id);
	return TRUE;
}

/* An album by its MusicBrainz id: the group, or nothing for one MusicBrainz
 * does not know. */
static gboolean
mb_find(
	const AxisMetaProviderInfo  *info,
	AxisMetaFetch               *fetch,
	AxisMetaKind                 kind,
	const gchar                 *scheme,
	const gchar                 *value,
	GPtrArray                  **results,
	GError                     **error
){
	g_autoptr(GPtrArray) out = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
	g_autoptr(GError) local = NULL;
	AxisMetaTitle *title = NULL;

	*results = NULL;
	if (not_albums(kind, error))
		return FALSE;
	if (strcmp(scheme, AXIS_META_MUSICBRAINZ_SCHEME) != 0 || !axis_meta_mbid_valid(value)) {
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "MusicBrainz cannot look an album up by a %s "
			"identifier", scheme);
		return FALSE;
	}
	if (!mb_title(info, fetch, kind, value, &title, &local)) {
		if (!g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND)) {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
	} else {
		g_ptr_array_add(out, title);
	}
	*results = g_steal_pointer(&out);
	return TRUE;
}

gchar *
axis_meta_musicbrainz_image_path(
	const gchar     *ref,
	AxisMetaArtSize  size
){
	const gchar *id;
	const gchar *front;

	if (ref == NULL)
		return NULL;
	if (g_str_has_prefix(ref, "/release-group/"))
		id = ref + strlen("/release-group/");
	else if (g_str_has_prefix(ref, "/release/"))
		id = ref + strlen("/release/");
	else
		return NULL;
	if (!axis_meta_mbid_valid(id))
		return NULL;
	switch (size) {
	case AXIS_META_ART_POSTER_SMALL:
		front = "front-250";
		break;
	case AXIS_META_ART_POSTER:
		front = "front-500";
		break;
	case AXIS_META_ART_BACKDROP:
		/* The largest: what the import embeds (stage 1c). */
		front = "front-1200";
		break;
	default:
		return NULL;
	}
	return g_strdup_printf("%s/%s", ref, front);
}

static gchar *
mb_image_path(
	const AxisMetaProviderInfo *info,
	const gchar                *ref,
	AxisMetaArtSize             size
){
	return axis_meta_musicbrainz_image_path(ref, size);
}

gchar *
axis_meta_musicbrainz_page_url(
	const gchar *type,
	const gchar *mbid
){
	if (!axis_meta_mbid_valid(mbid) || (g_strcmp0(type, "artist") != 0 && g_strcmp0(type, "release-group") != 0 &&
	    g_strcmp0(type, "release") != 0 && g_strcmp0(type, "recording") != 0))
		return NULL;
	return g_strdup_printf("%s/%s/%s", AXIS_META_MUSICBRAINZ_API_ORIGIN, type, mbid);
}

/* ── The music part ─────────────────────────────────────────────── */

static gboolean
mb_artists(
	const AxisMetaProviderInfo  *info,
	AxisMetaFetch               *fetch,
	const gchar                 *name,
	GPtrArray                  **artists,
	GError                     **error
){
	g_autofree gchar *query = axis_meta_musicbrainz_query("artist", name, NULL);
	g_autofree gchar *param = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(GBytes) body = NULL;
	AxisMetaMusicbrainzPage found;
	const gchar *data = NULL;
	gsize length = 0;
	gboolean ok;

	*artists = NULL;
	if (query == NULL)
		return no_words(artists, error);
	param = query_param(query);
	path = g_strdup_printf("/ws/2/artist?query=%s&limit=%d&fmt=json", param, AXIS_META_MUSICBRAINZ_ARTIST_RESULTS);
	if (!get(fetch, path, &body, &data, &length, error))
		return FALSE;
	ok = axis_meta_musicbrainz_parse_artists(data, length, artists, &found, error);
	if (ok)
		note_page(fetch, &found, TRUE);
	axis_meta_musicbrainz_page_clear(&found);
	return ok;
}

static gboolean
mb_artist(
	const AxisMetaProviderInfo  *info,
	AxisMetaFetch               *fetch,
	const gchar                 *mbid,
	AxisMetaMusicArtist        **artist,
	GError                     **error
){
	g_autofree gchar *path = NULL;
	g_autoptr(GBytes) body = NULL;
	const gchar *data = NULL;
	gsize length = 0;

	*artist = NULL;
	if (not_an_id(mbid, error))
		return FALSE;
	path = g_strdup_printf("/ws/2/artist/%s?fmt=json", mbid);
	return get(fetch, path, &body, &data, &length, error) &&
		axis_meta_musicbrainz_parse_artist(data, length, artist, error);
}

static gboolean
mb_artist_groups(
	const AxisMetaProviderInfo  *info,
	AxisMetaFetch               *fetch,
	const gchar                 *artist_mbid,
	guint                        offset,
	GPtrArray                  **titles,
	gint64                      *count,
	guint                       *listed,
	GError                     **error
){
	g_autofree gchar *path = NULL;
	g_autoptr(GBytes) body = NULL;
	AxisMetaMusicbrainzPage page;
	const gchar *data = NULL;
	gsize length = 0;
	gboolean ok;

	*titles = NULL;
	*count = -1;
	*listed = 0;
	if (not_an_id(artist_mbid, error))
		return FALSE;
	/* Every type: the reviewed list shows singles and live albums unticked
	 * (A2); with each group's credit, so that an album of two artists is
	 * known to be each one's (A4). */
	path = g_strdup_printf("/ws/2/release-group?artist=%s&inc=" AXIS_META_MUSICBRAINZ_BROWSE_INC "&limit=%d&offset=%u"
		"&fmt=json", artist_mbid, AXIS_META_MUSICBRAINZ_PAGE, offset);
	if (!get(fetch, path, &body, &data, &length, error))
		return FALSE;
	ok = axis_meta_musicbrainz_parse_groups(data, length, TRUE, titles, &page, error);
	if (ok) {
		note_page(fetch, &page, FALSE);
		*count = page.count;
		*listed = page.listed;
	}
	axis_meta_musicbrainz_page_clear(&page);
	return ok;
}

static gboolean
mb_group_releases(
	const AxisMetaProviderInfo  *info,
	AxisMetaFetch               *fetch,
	const gchar                 *group_mbid,
	guint                        offset,
	GPtrArray                  **releases,
	gint64                      *count,
	guint                       *listed,
	GError                     **error
){
	g_autofree gchar *path = NULL;
	g_autoptr(GBytes) body = NULL;
	AxisMetaMusicbrainzPage page;
	const gchar *data = NULL;
	gsize length = 0;
	gboolean ok;

	*releases = NULL;
	*count = -1;
	*listed = 0;
	if (not_an_id(group_mbid, error))
		return FALSE;
	path = g_strdup_printf("/ws/2/release?release-group=%s&inc=recordings+media+artist-credits+labels&limit=%d"
		"&offset=%u&fmt=json", group_mbid, AXIS_META_MUSICBRAINZ_PAGE, offset);
	if (!get(fetch, path, &body, &data, &length, error))
		return FALSE;
	ok = axis_meta_musicbrainz_parse_releases(data, length, releases, &page, error);
	if (ok) {
		note_page(fetch, &page, FALSE);
		*count = page.count;
		*listed = page.listed;
	}
	axis_meta_musicbrainz_page_clear(&page);
	return ok;
}

static gboolean
mb_release(
	const AxisMetaProviderInfo  *info,
	AxisMetaFetch               *fetch,
	const gchar                 *mbid,
	AxisMetaMusicRelease       **release,
	AxisMetaTitle              **group,
	GError                     **error
){
	g_autofree gchar *path = NULL;
	g_autoptr(GBytes) body = NULL;
	const gchar *data = NULL;
	gsize length = 0;

	*release = NULL;
	if (group != NULL)
		*group = NULL;
	if (not_an_id(mbid, error))
		return FALSE;
	path = g_strdup_printf("/ws/2/release/%s?inc=recordings+artist-credits+release-groups+media+isrcs+labels"
		"&fmt=json", mbid);
	return get(fetch, path, &body, &data, &length, error) &&
		axis_meta_musicbrainz_parse_release(data, length, release, group, error);
}

static gboolean
mb_recordings(
	const AxisMetaProviderInfo  *info,
	AxisMetaFetch               *fetch,
	const gchar                 *title,
	const gchar                 *artist,
	GPtrArray                  **recordings,
	GError                     **error
){
	g_autofree gchar *query = axis_meta_musicbrainz_query("recording", title, artist);
	g_autofree gchar *param = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(GBytes) body = NULL;
	AxisMetaMusicbrainzPage found;
	const gchar *data = NULL;
	gsize length = 0;
	gboolean ok;

	*recordings = NULL;
	if (query == NULL)
		return no_words(recordings, error);
	param = query_param(query);
	path = g_strdup_printf("/ws/2/recording?query=%s&limit=%d&fmt=json", param, AXIS_META_MUSICBRAINZ_GROUP_RESULTS);
	if (!get(fetch, path, &body, &data, &length, error))
		return FALSE;
	ok = axis_meta_musicbrainz_parse_recordings(data, length, recordings, &found, error);
	if (ok)
		note_page(fetch, &found, TRUE);
	axis_meta_musicbrainz_page_clear(&found);
	return ok;
}

static gboolean
mb_groups_of_words(
	const AxisMetaProviderInfo  *info,
	AxisMetaFetch               *fetch,
	const gchar *const          *albums,
	const gchar *const          *artists,
	GPtrArray                  **results,
	GError                     **error
){
	g_autofree gchar *query = axis_meta_musicbrainz_words_query("releasegroup", albums, artists);

	*results = NULL;
	if (query == NULL)
		return no_words(results, error);
	return search_groups(fetch, query, 1, results, error);
}

/* ── The provider ───────────────────────────────────────────────── */

static const AxisMetaMusicPart music_part = {
	mb_artists,
	mb_artist,
	mb_artist_groups,
	mb_group_releases,
	mb_release,
	mb_recordings,
	mb_groups_of_words
};

static const AxisMetaProviderInfo musicbrainz_info = {
	AXIS_META_MUSICBRAINZ_NAME,
	AXIS_META_MUSICBRAINZ_LABEL,
	AXIS_META_KIND_BIT(AXIS_META_KIND_ALBUM),
	AXIS_META_MUSICBRAINZ_ATTRIBUTION,
	AXIS_META_MUSICBRAINZ_API_ORIGIN,
	AXIS_META_MUSICBRAINZ_IMAGE_ORIGIN,
	AXIS_META_MUSICBRAINZ_RATE,
	1,
	/* No key. */
	NULL,
	NULL,
	NULL,
	mb_search,
	mb_title,
	NULL,
	mb_find,
	mb_image_path,
	NULL,
	0,
	NULL,
	NULL,
	/* No lists, no genres. */
	NULL,
	NULL,
	0,
	0,
	FALSE,
	AXIS_META_MUSICBRAINZ_ATTRIBUTION_URL,
	NULL,
	NULL,
	NULL,
	NULL,
	NULL,
	image_hosts,
	AXIS_META_MUSICBRAINZ_CONTACT_SETTING,
	0.0,
	/* No sign-in. */
	NULL,
	/* No series' or authors' works. */
	NULL,
	NULL,
	FALSE,
	&music_part,
	AXIS_META_MUSICBRAINZ_CONTACT_DEFAULT,
	TRUE,
	AXIS_META_MUSICBRAINZ_RATE,
	AXIS_META_MUSICBRAINZ_MAX_ANSWER_BYTES,
	/* MusicBrainz takes a web address as the contact too. */
	TRUE,
	/* One connection, kept. */
	TRUE
};

const AxisMetaProviderInfo *
axis_meta_musicbrainz_get_info(void)
{
	return &musicbrainz_info;
}
