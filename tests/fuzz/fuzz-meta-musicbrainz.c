/*
 * fuzz-meta-musicbrainz.c - libFuzzer target for the MusicBrainz provider's
 * reading of MusicBrainz's answers (meta/axis-meta-musicbrainz-parse.h), and
 * the rules of the music part that take what it reads
 * (meta/axis-meta-music.h): the reference release and the search words
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The first byte chooses what is read ('0' a search of artists, '1' an
 * artist, '2' a browse of release groups, '3' a search of them, '4' one
 * release group, '5' a browse of releases, '6' one release with its group,
 * '7' a search of recordings, '8' text for the dates, the search words and
 * the ISRCs); the rest is the input.  Whatever it is, the parser returns
 * without crashing or allocating without bound, and what it returns passes
 * the checks the store applies before anything is kept: an artist's, a
 * title's (an album's part with it), a release's.  A failure is always an
 * %AXIS_META_ERROR_UNREADABLE and returns nothing; a page never says more
 * were left out than it listed.  The reference release is one of the
 * releases read, or none; the search words fit the bytes they are given.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "meta/axis-meta-musicbrainz-parse.h"
#include "meta/axis-meta-musicbrainz.h"
#include "meta/axis-meta-provider.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void
check_failure(GError *error)
{
	if (error == NULL || error->domain != AXIS_META_ERROR || error->code != AXIS_META_ERROR_UNREADABLE)
		abort();
	g_error_free(error);
}

static void
check_page(const AxisMetaMusicbrainzPage *page)
{
	if (page->left_out > page->listed || (page->left_out > 0) != (page->why != NULL) || page->count < -1 ||
	    page->offset < -1)
		abort();
	if (page->why != NULL && !g_utf8_validate(page->why, -1, NULL))
		abort();
}

static void
check_album(
	const AxisMetaTitle *title,
	gboolean             detail
){
	if (title == NULL || title->kind != AXIS_META_KIND_ALBUM || title->album == NULL || title->detail != detail ||
	    !axis_meta_title_check(title, AXIS_META_MUSICBRAINZ_NAME, NULL) || !axis_meta_mbid_valid(title->provider_id))
		abort();
	if (title->poster_ref != NULL && !g_str_has_prefix(title->poster_ref, "/release-group/"))
		abort();
}

static void
check_artists(
	const gchar *text,
	gsize        length
){
	AxisMetaMusicbrainzPage page;
	GPtrArray *artists = NULL;
	GError *error = NULL;
	guint i;

	axis_meta_musicbrainz_page_init(&page);
	if (!axis_meta_musicbrainz_parse_artists(text, length, &artists, &page, &error)) {
		if (artists != NULL)
			abort();
		check_failure(error);
	} else {
		if (error != NULL || artists == NULL || artists->len + page.left_out != page.listed)
			abort();
		check_page(&page);
		for (i = 0; i < artists->len; i++) {
			if (!axis_meta_music_artist_check(g_ptr_array_index(artists, i), NULL))
				abort();
		}
		g_ptr_array_unref(artists);
	}
	axis_meta_musicbrainz_page_clear(&page);
}

static void
check_artist(
	const gchar *text,
	gsize        length
){
	AxisMetaMusicArtist *artist = NULL;
	GError *error = NULL;

	if (!axis_meta_musicbrainz_parse_artist(text, length, &artist, &error)) {
		if (artist != NULL)
			abort();
		check_failure(error);
		return;
	}
	if (error != NULL || artist == NULL || !artist->detail || !axis_meta_music_artist_check(artist, NULL))
		abort();
	axis_meta_music_artist_free(artist);
}

static void
check_groups(
	const gchar *text,
	gsize        length,
	gboolean     browse
){
	AxisMetaMusicbrainzPage page;
	GPtrArray *titles = NULL;
	GError *error = NULL;
	guint i;

	axis_meta_musicbrainz_page_init(&page);
	if (!axis_meta_musicbrainz_parse_groups(text, length, browse, &titles, &page, &error)) {
		if (titles != NULL)
			abort();
		check_failure(error);
	} else {
		if (error != NULL || titles == NULL || titles->len + page.left_out != page.listed)
			abort();
		check_page(&page);
		for (i = 0; i < titles->len; i++)
			check_album(g_ptr_array_index(titles, i), FALSE);
		g_ptr_array_unref(titles);
	}
	axis_meta_musicbrainz_page_clear(&page);
}

static void
check_group(
	const gchar *text,
	gsize        length
){
	AxisMetaTitle *title = NULL;
	GError *error = NULL;

	if (!axis_meta_musicbrainz_parse_group(text, length, &title, &error)) {
		if (title != NULL)
			abort();
		check_failure(error);
		return;
	}
	check_album(title, TRUE);
	axis_meta_title_free(title);
}

/* What the store keeps of releases, and the reference among them. */
static void
check_release_list(const GPtrArray *releases)
{
	gboolean official = FALSE;
	gint reference;
	guint i;

	for (i = 0; i < releases->len; i++) {
		const AxisMetaMusicRelease *release = g_ptr_array_index(releases, i);

		if (!axis_meta_music_release_check(release, NULL) || axis_meta_music_release_tracks(release) < 0 ||
		    axis_meta_music_release_tracks(release) > AXIS_META_MUSIC_MAX_TRACKS)
			abort();
	}
	reference = axis_meta_music_reference(releases, "GB", &official);
	if (reference < -1 || reference >= (gint)releases->len || (reference == -1 && releases->len > 0))
		abort();
	if (reference >= 0 && official &&
	    g_strcmp0(((const AxisMetaMusicRelease *)g_ptr_array_index(releases, (guint)reference))->status,
	              "official") != 0)
		abort();
}

static void
check_releases(
	const gchar *text,
	gsize        length
){
	AxisMetaMusicbrainzPage page;
	GPtrArray *releases = NULL;
	GError *error = NULL;

	axis_meta_musicbrainz_page_init(&page);
	if (!axis_meta_musicbrainz_parse_releases(text, length, &releases, &page, &error)) {
		if (releases != NULL)
			abort();
		check_failure(error);
	} else {
		if (error != NULL || releases == NULL || releases->len + page.left_out != page.listed)
			abort();
		check_page(&page);
		check_release_list(releases);
		g_ptr_array_unref(releases);
	}
	axis_meta_musicbrainz_page_clear(&page);
}

static void
check_release(
	const gchar *text,
	gsize        length
){
	AxisMetaMusicRelease *release = NULL;
	AxisMetaTitle *group = NULL;
	GError *error = NULL;
	GPtrArray *one;

	if (!axis_meta_musicbrainz_parse_release(text, length, &release, &group, &error)) {
		if (release != NULL || group != NULL)
			abort();
		check_failure(error);
		return;
	}
	if (release == NULL)
		abort();
	if (group != NULL) {
		check_album(group, FALSE);
		if (g_strcmp0(group->provider_id, release->group_mbid) != 0)
			abort();
		axis_meta_title_free(group);
	}
	one = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_music_release_free);
	g_ptr_array_add(one, release);
	check_release_list(one);
	g_ptr_array_unref(one);
}

static void
check_recordings(
	const gchar *text,
	gsize        length
){
	AxisMetaMusicbrainzPage page;
	GPtrArray *recordings = NULL;
	GError *error = NULL;
	guint i;

	axis_meta_musicbrainz_page_init(&page);
	if (!axis_meta_musicbrainz_parse_recordings(text, length, &recordings, &page, &error)) {
		if (recordings != NULL)
			abort();
		check_failure(error);
	} else {
		if (error != NULL || recordings == NULL || recordings->len + page.left_out != page.listed)
			abort();
		check_page(&page);
		for (i = 0; i < recordings->len; i++) {
			const AxisMetaMusicRecording *recording = g_ptr_array_index(recordings, i);

			if (!axis_meta_mbid_valid(recording->mbid) || recording->title == NULL ||
			    !g_utf8_validate(recording->title, -1, NULL) || recording->length_ms < 0 ||
			    recording->length_ms > AXIS_META_MUSIC_LENGTH_MAX_MS ||
			    (recording->credits != NULL && !axis_meta_music_credits_check(recording->credits, NULL)))
				abort();
		}
		g_ptr_array_unref(recordings);
	}
	axis_meta_musicbrainz_page_clear(&page);
}

static void
check_text(
	const gchar *data,
	gsize        length
){
	gchar *text = g_strndup(data, length);
	gchar *date = NULL;
	gchar *artist = NULL;
	gchar *album = NULL;
	AxisMetaDatePrecision precision = AXIS_META_DATE_UNKNOWN;
	gsize budget;

	if (axis_meta_musicbrainz_date(text, &date, &precision)) {
		if (date != NULL && (!axis_meta_date_valid(date) || precision == AXIS_META_DATE_UNKNOWN ||
		    (precision == AXIS_META_DATE_MONTH && strcmp(date + 8, "01") != 0) ||
		    (precision == AXIS_META_DATE_YEAR && strcmp(date + 5, "01-01") != 0)))
			abort();
	} else if (date != NULL) {
		abort();
	}
	g_free(date);
	/* The search words fit, escaped, whatever the bytes given. */
	for (budget = 0; budget <= AXIS_META_MUSIC_QUERY_MAX_BYTES; budget += 37) {
		gchar *words = axis_meta_music_query_words(text, budget);

		if (words != NULL && (strlen(words) > budget || !g_utf8_validate(words, -1, NULL)))
			abort();
		g_free(words);
	}
	/* So does the query of the words alone. */
	{
		const gchar *any[] = { text, "made up", NULL };
		gchar *query = axis_meta_musicbrainz_words_query("releasegroup", any, any);

		if (query != NULL && (strlen(query) > AXIS_META_MUSIC_QUERY_MAX_BYTES || !g_utf8_validate(query, -1, NULL)))
			abort();
		g_free(query);
	}
	/* Split at " - ": text, cleaned before, stays text. */
	axis_meta_music_split_query(text, &artist, &album);
	if (g_utf8_validate(text, -1, NULL) && ((artist != NULL && !g_utf8_validate(artist, -1, NULL)) ||
	    (album != NULL && !g_utf8_validate(album, -1, NULL))))
		abort();
	g_free(artist);
	g_free(album);
	(void)axis_meta_music_isrc_valid(text);
	(void)axis_meta_music_format_is_video(text);
	g_free(text);
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const gchar *text;
	gsize length;

	if (size < 1 || size > 1 << 20)
		return 0;
	text = (const gchar *)data + 1;
	length = size - 1;
	switch (data[0]) {
	case '0':
		check_artists(text, length);
		break;
	case '1':
		check_artist(text, length);
		break;
	case '2':
		check_groups(text, length, TRUE);
		break;
	case '3':
		check_groups(text, length, FALSE);
		break;
	case '4':
		check_group(text, length);
		break;
	case '5':
		check_releases(text, length);
		break;
	case '6':
		check_release(text, length);
		break;
	case '7':
		check_recordings(text, length);
		break;
	case '8':
		check_text(text, length);
		break;
	default:
		break;
	}
	return 0;
}
