/*
 * test-meta-musicbrainz.c - the MusicBrainz provider of music: its reading
 * of MusicBrainz's answers, the reference release, and the calls through the
 * metadata layer against a stand-in MusicBrainz and Cover Art Archive
 * (add-music-module, stage 1a)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The answers are the hand-made fixtures of tests/fixtures/musicbrainz/,
 * with made-up artists, albums and ids.  The tests that go through the
 * metadata layer need a database (tests/with-postgres.sh) and are skipped
 * without one.  Most raise the provider's rate in their copy of its table,
 * so that a list of three pages does not take three seconds; the tests of
 * the pace use the real table.
 */

#include <glib.h>
#include <stdlib.h>
#include <string.h>

#include "axis-version.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-jobs.h"
#include "axis-test-meta-fixture.h"
#include "axis-test-plex.h"
#include "axis-test-storage.h"
#include "core/axis-http.h"
#include "meta/axis-meta.h"
#include "meta/axis-meta-music.h"
#include "meta/axis-meta-musicbrainz.h"

#define WAIT 5000

/* @call, which sets `error` when it fails, succeeded (its error shown when
 * it did not). */
#define ASSERT_OK(call) \
	G_STMT_START { \
		gboolean ok_ = (call); \
		g_assert_no_error(error); \
		g_assert_true(ok_); \
	} G_STMT_END

#define DIR "tests/fixtures/musicbrainz/"
#define CONTACT "music@example.org"
#define REPOSITORY "https://github.com/averagenative/axis"

/* The fixtures' ids. */
#define A1 "a1000000-0000-4000-8000-000000000001"	/* Bo Sample, the folk singer */
#define A2 "a1000000-0000-4000-8000-000000000002"	/* Bo Sample, the synth duo */
#define A3 "a1000000-0000-4000-8000-000000000003"	/* The Placeholders */
#define B1 "b1000000-0000-4000-8000-000000000001"	/* Copperfen Nights */
#define B2 "b1000000-0000-4000-8000-000000000002"	/* Tidewater Almanac */
#define B9 "b1000000-0000-4000-8000-000000000009"	/* Copperfen Nights, entered twice */
#define C1 "c1000000-0000-4000-8000-000000000001"	/* its standard edition, 12 tracks */
#define C2 "c1000000-0000-4000-8000-000000000002"	/* its deluxe edition, 15 tracks */
#define C3 "c1000000-0000-4000-8000-000000000003"	/* an earlier release with a DVD */
#define C4 "c1000000-0000-4000-8000-000000000004"
#define C5 "c1000000-0000-4000-8000-000000000005"

static gchar *
read_fixture(
	const gchar *name,
	gsize       *length
){
	g_autofree gchar *path = g_strconcat(DIR, name, NULL);
	g_autoptr(GError) error = NULL;
	gchar *text = NULL;

	if (!g_file_get_contents(path, &text, length, &error))
		g_error("cannot read %s: %s", path, error->message);
	return text;
}

static GPtrArray *
fixture_releases(const gchar *name)
{
	gsize length = 0;
	g_autofree gchar *text = read_fixture(name, &length);
	g_autoptr(GError) error = NULL;
	AxisMetaMusicbrainzPage page;
	GPtrArray *releases = NULL;

	axis_meta_musicbrainz_page_init(&page);
	ASSERT_OK(axis_meta_musicbrainz_parse_releases(text, length, &releases, &page, &error));
	axis_meta_musicbrainz_page_clear(&page);
	return releases;
}

static gint
index_of(
	const GPtrArray *releases,
	const gchar     *mbid
){
	guint i;

	for (i = 0; i < releases->len; i++) {
		if (strcmp(((const AxisMetaMusicRelease *)g_ptr_array_index(releases, i))->mbid, mbid) == 0)
			return (gint)i;
	}
	return -1;
}

/* ── Reading the answers ────────────────────────────────────────── */

/* A search of artists: the two of one name, each with what tells them
 * apart; the entry whose id is not a UUID left out, with its reason. */
static void
test_parse_artists(void)
{
	gsize length = 0;
	g_autofree gchar *text = read_fixture("artist-search.json", &length);
	g_autoptr(GPtrArray) artists = NULL;
	g_autoptr(GError) error = NULL;
	AxisMetaMusicbrainzPage page;
	const AxisMetaMusicArtist *one;
	const AxisMetaMusicArtist *two;

	axis_meta_musicbrainz_page_init(&page);
	ASSERT_OK(axis_meta_musicbrainz_parse_artists(text, length, &artists, &page, &error));
	g_assert_cmpuint(artists->len, ==, 2);
	g_assert_cmpint(page.count, ==, 3);
	g_assert_cmpuint(page.listed, ==, 3);
	g_assert_cmpuint(page.left_out, ==, 1);
	g_assert_nonnull(page.why);
	one = g_ptr_array_index(artists, 0);
	two = g_ptr_array_index(artists, 1);
	g_assert_cmpstr(one->mbid, ==, A1);
	g_assert_cmpstr(one->name, ==, "Bo Sample");
	g_assert_cmpstr(one->sort_name, ==, "Sample, Bo");
	g_assert_cmpstr(one->disambiguation, ==, "folk singer from Example Bay");
	g_assert_cmpstr(one->type, ==, "person");
	g_assert_cmpstr(one->country, ==, "GB");
	g_assert_cmpint(one->score, ==, 100);
	g_assert_cmpstr(two->mbid, ==, A2);
	g_assert_cmpstr(two->name, ==, "Bo Sample");
	g_assert_cmpstr(two->disambiguation, ==, "made-up synth duo");
	g_assert_cmpstr(two->type, ==, "group");
	g_assert_null(two->country);
	g_assert_true(axis_meta_music_artist_check(one, NULL));
	g_assert_true(axis_meta_music_artist_check(two, NULL));
	axis_meta_musicbrainz_page_clear(&page);
}

/* A browse's page: release groups with their types, dates at their
 * precision, and credits; the count of the whole list. */
static void
test_parse_groups(void)
{
	gsize length = 0;
	g_autofree gchar *first = read_fixture("groups-a1-0.json", &length);
	g_autofree gchar *last = NULL;
	g_autoptr(GPtrArray) titles = NULL;
	g_autoptr(GError) error = NULL;
	AxisMetaMusicbrainzPage page;
	const AxisMetaTitle *album;
	const AxisMetaMusicCredit *credit;
	guint i;

	axis_meta_musicbrainz_page_init(&page);
	ASSERT_OK(axis_meta_musicbrainz_parse_groups(first, length, TRUE, &titles, &page, &error));
	g_assert_cmpint(page.count, ==, 7);
	g_assert_cmpint(page.offset, ==, 0);
	g_assert_cmpuint(page.listed, ==, 3);
	g_assert_cmpuint(page.left_out, ==, 0);
	g_assert_cmpuint(titles->len, ==, 3);
	for (i = 0; i < titles->len; i++)
		g_assert_true(axis_meta_title_check(g_ptr_array_index(titles, i), AXIS_META_MUSICBRAINZ_NAME, NULL));
	album = g_ptr_array_index(titles, 0);
	g_assert_cmpint(album->kind, ==, AXIS_META_KIND_ALBUM);
	g_assert_cmpstr(album->provider_id, ==, B1);
	g_assert_cmpstr(album->title, ==, "Copperfen Nights");
	g_assert_cmpstr(album->release_date, ==, "2019-04-12");
	g_assert_cmpint(album->year, ==, 2019);
	g_assert_cmpstr(album->poster_ref, ==, "/release-group/" B1);
	g_assert_cmpstr(album->album->primary_type, ==, "album");
	g_assert_cmpuint(album->album->secondary_types->len, ==, 0);
	g_assert_cmpint(album->album->precision, ==, AXIS_META_DATE_DAY);
	credit = g_ptr_array_index(album->album->credits, 0);
	g_assert_cmpstr(credit->artist_mbid, ==, A1);
	g_assert_cmpstr(credit->artist_name, ==, "Bo Sample");
	/* Credited by the artist's own name: nothing more is kept. */
	g_assert_null(credit->credited);
	/* A year only, and a month: their first day, at their precision. */
	album = g_ptr_array_index(titles, 1);
	g_assert_cmpstr(album->release_date, ==, "2021-01-01");
	g_assert_cmpint(album->album->precision, ==, AXIS_META_DATE_YEAR);
	album = g_ptr_array_index(titles, 2);
	g_assert_cmpstr(album->album->primary_type, ==, "ep");
	g_assert_cmpstr(album->release_date, ==, "2018-06-01");
	g_assert_cmpint(album->album->precision, ==, AXIS_META_DATE_MONTH);
	axis_meta_musicbrainz_page_clear(&page);
	g_clear_pointer(&titles, g_ptr_array_unref);

	/* The last page: an album of two artists, with its join phrase. */
	last = read_fixture("groups-a1-6.json", &length);
	axis_meta_musicbrainz_page_init(&page);
	ASSERT_OK(axis_meta_musicbrainz_parse_groups(last, length, TRUE, &titles, &page, &error));
	g_assert_cmpint(page.offset, ==, 6);
	album = g_ptr_array_index(titles, 0);
	g_assert_cmpuint(album->album->credits->len, ==, 2);
	g_assert_cmpstr(((const AxisMetaMusicCredit *)g_ptr_array_index(album->album->credits, 0))->join, ==, " & ");
	g_assert_cmpstr(((const AxisMetaMusicCredit *)g_ptr_array_index(album->album->credits, 1))->artist_mbid, ==, A3);
	{
		g_autofree gchar *line = axis_meta_music_credit_line(album->album->credits);

		g_assert_cmpstr(line, ==, "Bo Sample & The Placeholders");
	}
	axis_meta_musicbrainz_page_clear(&page);
}

/* A release with its release group, its media, tracks, recordings, ISRCs,
 * label and barcode. */
static void
test_parse_release(void)
{
	gsize length = 0;
	g_autofree gchar *text = read_fixture("release-c1.json", &length);
	g_autoptr(AxisMetaMusicRelease) release = NULL;
	g_autoptr(AxisMetaTitle) group = NULL;
	g_autoptr(GError) error = NULL;
	const AxisMetaMusicMedium *medium;
	const AxisMetaMusicTrack *track;

	ASSERT_OK(axis_meta_musicbrainz_parse_release(text, length, &release, &group, &error));
	g_assert_true(axis_meta_music_release_check(release, NULL));
	g_assert_cmpstr(release->mbid, ==, C1);
	g_assert_cmpstr(release->group_mbid, ==, B1);
	g_assert_cmpstr(release->status, ==, "official");
	g_assert_cmpstr(release->date, ==, "2019-04-12");
	g_assert_cmpstr(release->country, ==, "GB");
	g_assert_cmpstr(release->barcode, ==, "0000000000017");
	g_assert_cmpstr(release->label, ==, "Example Records");
	g_assert_cmpstr(release->catalogue, ==, "EXA 001");
	g_assert_true(release->has_front);
	g_assert_cmpuint(release->media->len, ==, 1);
	g_assert_cmpint(axis_meta_music_release_tracks(release), ==, 12);
	g_assert_true(axis_meta_music_release_audio_only(release));
	medium = g_ptr_array_index(release->media, 0);
	g_assert_cmpstr(medium->format, ==, "CD");
	track = g_ptr_array_index(medium->tracks, 4);
	g_assert_cmpint(track->position, ==, 5);
	g_assert_cmpstr(track->title, ==, "Harbour Clerk");
	g_assert_cmpint(track->length_ms, ==, 185000);
	g_assert_cmpstr(track->recording_mbid, ==, "e1000000-0000-4000-8000-000000000005");
	g_assert_cmpuint(track->isrcs->len, ==, 1);
	g_assert_cmpstr(g_ptr_array_index(track->isrcs, 0), ==, "XXA001900005");
	g_assert_nonnull(group);
	g_assert_cmpstr(group->provider_id, ==, B1);
	g_assert_true(axis_meta_title_check(group, AXIS_META_MUSICBRAINZ_NAME, NULL));
}

/* An entry of another shape is left out and the others are kept; an
 * answer whose frame is not MusicBrainz's is not read at all. */
static void
test_parse_other_shape(void)
{
	static const gchar *const frames[] = {
		"",
		"not json",
		"[]",
		"{\"release-count\": 2}",
		"{\"releases\": {}}",
		"{\"releases\": \"two\"}",
	};
	gsize length = 0;
	g_autofree gchar *text = read_fixture("releases-b2-0.json", &length);
	g_autoptr(GPtrArray) releases = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GString) long_title = g_string_new("{\"releases\": [{\"id\": \"" C4 "\", \"title\": \"");
	AxisMetaMusicbrainzPage page;
	guint i;

	axis_meta_musicbrainz_page_init(&page);
	ASSERT_OK(axis_meta_musicbrainz_parse_releases(text, length, &releases, &page, &error));
	g_assert_cmpuint(releases->len, ==, 2);
	g_assert_cmpuint(page.listed, ==, 3);
	g_assert_cmpuint(page.left_out, ==, 1);
	g_assert_nonnull(page.why);
	g_assert_cmpstr(((const AxisMetaMusicRelease *)g_ptr_array_index(releases, 0))->mbid, ==, C4);
	g_assert_cmpstr(((const AxisMetaMusicRelease *)g_ptr_array_index(releases, 1))->mbid, ==, C5);
	axis_meta_musicbrainz_page_clear(&page);
	g_clear_pointer(&releases, g_ptr_array_unref);

	for (i = 0; i < G_N_ELEMENTS(frames); i++) {
		axis_meta_musicbrainz_page_init(&page);
		g_assert_false(axis_meta_musicbrainz_parse_releases(frames[i], strlen(frames[i]), &releases, &page,
			&error));
		g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE);
		g_assert_null(releases);
		g_clear_error(&error);
		axis_meta_musicbrainz_page_clear(&page);
	}

	/* A text longer than 1,000 bytes leaves its entry out. */
	for (i = 0; i < 1001; i++)
		g_string_append_c(long_title, 'x');
	g_string_append(long_title, "\", \"status\": \"Official\", \"media\": []}]}");
	axis_meta_musicbrainz_page_init(&page);
	ASSERT_OK(axis_meta_musicbrainz_parse_releases(long_title->str, long_title->len, &releases, &page, &error));
	g_assert_cmpuint(releases->len, ==, 0);
	g_assert_cmpuint(page.left_out, ==, 1);
	axis_meta_musicbrainz_page_clear(&page);
	g_clear_pointer(&releases, g_ptr_array_unref);

	/* A control or bidirectional character is not kept (the text is
	 * cleaned as every provider's is, axis_meta_clean_text()). */
	{
		static const gchar control[] = "{\"releases\": [{\"id\": \"" C4 "\", \"title\": \"Tide\\u0007wa\\u202eter\","
			" \"media\": []}]}";
		const gchar *title;

		axis_meta_musicbrainz_page_init(&page);
		g_assert_true(axis_meta_musicbrainz_parse_releases(control, strlen(control), &releases, &page, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(releases->len, ==, 1);
		title = ((const AxisMetaMusicRelease *)g_ptr_array_index(releases, 0))->title;
		g_assert_null(strchr(title, '\a'));
		g_assert_null(strstr(title, "\342\200\256"));
		g_assert_true(g_utf8_validate(title, -1, NULL));
		axis_meta_musicbrainz_page_clear(&page);
	}
}

static void
test_dates(void)
{
	static const struct {
		const gchar           *text;
		const gchar           *date;
		AxisMetaDatePrecision  precision;
	} good[] = {
		{ "2019", "2019-01-01", AXIS_META_DATE_YEAR },
		{ "2019-04", "2019-04-01", AXIS_META_DATE_MONTH },
		{ "2019-04-12", "2019-04-12", AXIS_META_DATE_DAY },
	};
	static const gchar *const bad[] = { "19", "2019-13", "2019-02-30", "2019-4-1", "2019-04-12T00:00", "x" };
	g_autofree gchar *none = NULL;
	AxisMetaDatePrecision unknown = AXIS_META_DATE_DAY;
	guint i;

	/* MusicBrainz writes no date as "": no date, and no reason to leave the
	 * entry out. */
	g_assert_true(axis_meta_musicbrainz_date("", &none, &unknown));
	g_assert_null(none);
	g_assert_cmpint(unknown, ==, AXIS_META_DATE_UNKNOWN);

	for (i = 0; i < G_N_ELEMENTS(good); i++) {
		g_autofree gchar *date = NULL;
		AxisMetaDatePrecision precision = AXIS_META_DATE_UNKNOWN;

		g_assert_true(axis_meta_musicbrainz_date(good[i].text, &date, &precision));
		g_assert_cmpstr(date, ==, good[i].date);
		g_assert_cmpint(precision, ==, good[i].precision);
	}
	for (i = 0; i < G_N_ELEMENTS(bad); i++) {
		g_autofree gchar *date = NULL;
		AxisMetaDatePrecision precision = AXIS_META_DATE_UNKNOWN;

		g_assert_false(axis_meta_musicbrainz_date(bad[i], &date, &precision));
		g_assert_null(date);
	}
}

/* Spec (metadata): Syntax in the words, its first half: every character
 * of the search syntax is escaped, the words are cut at a character's
 * boundary and never between a backslash and what it escapes, and the
 * whole query is at most 200 bytes. */
static void
test_query_words(void)
{
	g_autofree gchar *escaped = axis_meta_music_query_words("a+b-c&d|e!f(g)h{i}j[k]l^m\"n~o*p?q:r\\s/t", 200);
	g_autofree gchar *nothing = axis_meta_music_query_words("   ", 200);
	g_autoptr(GString) long_text = g_string_new("Bo Sample AND \"Copperfen ");
	g_autofree gchar *query = NULL;
	g_autofree gchar *with_artist = NULL;
	guint i;

	g_assert_cmpstr(escaped, ==, "a\\+b\\-c\\&d\\|e\\!f\\(g\\)h\\{i\\}j\\[k\\]l\\^m\\\"n\\~o\\*p\\?q\\:r\\\\s\\/t");
	g_assert_null(nothing);
	/* Never cut between a backslash and its character. */
	for (i = 1; i < 12; i++) {
		g_autofree gchar *cut = axis_meta_music_query_words("\"\"\"\"\"\"", i);

		g_assert_cmpuint(strlen(cut != NULL ? cut : ""), <=, i);
		g_assert_cmpuint(strlen(cut != NULL ? cut : "") % 2, ==, 0);
	}
	/* Nor inside a character of two bytes. */
	{
		g_autofree gchar *cut = axis_meta_music_query_words("\303\251\303\251\303\251", 5);

		g_assert_cmpstr(cut, ==, "\303\251\303\251");
	}
	for (i = 0; i < 300; i++)
		g_string_append_c(long_text, 'a' + (gchar)(i % 26));
	query = axis_meta_musicbrainz_query("releasegroup", long_text->str, NULL);
	g_assert_cmpuint(strlen(query), <=, AXIS_META_MUSIC_QUERY_MAX_BYTES);
	g_assert_true(g_str_has_prefix(query, "releasegroup:\"Bo Sample AND \\\"Copperfen "));
	g_assert_true(g_str_has_suffix(query, "\""));
	with_artist = axis_meta_musicbrainz_query("releasegroup", long_text->str, long_text->str);
	g_assert_cmpuint(strlen(with_artist), <=, AXIS_META_MUSIC_QUERY_MAX_BYTES);
	g_assert_nonnull(strstr(with_artist, "\" AND artist:\"Bo Sample AND \\\"Copperfen"));

	/* "Artist - Album" is both. */
	{
		g_autofree gchar *artist = NULL;
		g_autofree gchar *album = NULL;

		axis_meta_music_split_query("Bo Sample - Copperfen Nights", &artist, &album);
		g_assert_cmpstr(artist, ==, "Bo Sample");
		g_assert_cmpstr(album, ==, "Copperfen Nights");
	}
}

/* Spec (metadata): A standard and a deluxe edition.  Both official, of one
 * date: the one of 12 tracks.  And the rule's other steps. */
static void
test_reference_standard(void)
{
	g_autoptr(GPtrArray) releases = fixture_releases("releases-b1-0.json");
	AxisMetaMusicRelease *standard;
	AxisMetaMusicRelease *deluxe;
	gboolean official = FALSE;

	g_assert_cmpuint(releases->len, ==, 3);
	g_assert_cmpint(axis_meta_music_reference(releases, NULL, &official), ==, index_of(releases, C1));
	g_assert_true(official);
	standard = g_ptr_array_index(releases, (guint)index_of(releases, C1));
	deluxe = g_ptr_array_index(releases, (guint)index_of(releases, C2));
	g_assert_cmpint(axis_meta_music_release_tracks(standard), ==, 12);
	g_assert_cmpint(axis_meta_music_release_tracks(deluxe), ==, 15);

	/* An earlier date goes first, whatever the tracks. */
	g_free(deluxe->date);
	deluxe->date = g_strdup("2019-04-11");
	g_assert_cmpint(axis_meta_music_reference(releases, NULL, NULL), ==, index_of(releases, C2));
	/* A month counts from its first day. */
	g_free(standard->date);
	standard->date = g_strdup("2019-04-01");
	standard->precision = AXIS_META_DATE_MONTH;
	g_assert_cmpint(axis_meta_music_reference(releases, NULL, NULL), ==, index_of(releases, C1));
	/* An undated release after every dated one. */
	g_clear_pointer(&standard->date, g_free);
	standard->precision = AXIS_META_DATE_UNKNOWN;
	g_assert_cmpint(axis_meta_music_reference(releases, NULL, NULL), ==, index_of(releases, C2));
	/* A release no longer listed is never the reference. */
	deluxe->gone = TRUE;
	g_assert_cmpint(axis_meta_music_reference(releases, NULL, NULL), ==, index_of(releases, C1));
	deluxe->gone = FALSE;

	/* Of one date and as many tracks: Digital Media before CD, then the
	 * region's country. */
	g_free(standard->date);
	standard->date = g_strdup("2019-04-11");
	standard->precision = AXIS_META_DATE_DAY;
	g_ptr_array_set_size(((AxisMetaMusicMedium *)g_ptr_array_index(deluxe->media, 0))->tracks, 12);
	((AxisMetaMusicMedium *)g_ptr_array_index(deluxe->media, 0))->track_count = 12;
	g_assert_cmpint(axis_meta_music_release_tracks(deluxe), ==, 12);
	g_assert_cmpint(axis_meta_music_reference(releases, NULL, NULL), ==, index_of(releases, C1));
	g_free(((AxisMetaMusicMedium *)g_ptr_array_index(deluxe->media, 0))->format);
	((AxisMetaMusicMedium *)g_ptr_array_index(deluxe->media, 0))->format = g_strdup("Digital Media");
	g_assert_cmpint(axis_meta_music_reference(releases, NULL, NULL), ==, index_of(releases, C2));
	g_free(((AxisMetaMusicMedium *)g_ptr_array_index(deluxe->media, 0))->format);
	((AxisMetaMusicMedium *)g_ptr_array_index(deluxe->media, 0))->format = g_strdup("CD");
	g_free(deluxe->country);
	deluxe->country = g_strdup("NZ");
	g_assert_cmpint(axis_meta_music_reference(releases, "NZ", NULL), ==, index_of(releases, C2));
	g_assert_cmpint(axis_meta_music_reference(releases, "GB", NULL), ==, index_of(releases, C1));

	/* An album with no official release takes the others, and says so. */
	g_free(standard->status);
	standard->status = g_strdup("promotion");
	g_free(deluxe->status);
	deluxe->status = g_strdup("bootleg");
	g_free(((AxisMetaMusicRelease *)g_ptr_array_index(releases, (guint)index_of(releases, C3)))->status);
	((AxisMetaMusicRelease *)g_ptr_array_index(releases, (guint)index_of(releases, C3)))->status = NULL;
	g_assert_cmpint(axis_meta_music_reference(releases, "GB", &official), ==, index_of(releases, C1));
	g_assert_false(official);
	g_ptr_array_set_size(releases, 0);
	g_assert_cmpint(axis_meta_music_reference(releases, NULL, &official), ==, -1);

	/* The release counted against: a person's choice, else the one matched,
	 * else the reference. */
	g_assert_cmpint(axis_meta_music_counted_release(7, 8, 9), ==, 7);
	g_assert_cmpint(axis_meta_music_counted_release(0, 8, 9), ==, 8);
	g_assert_cmpint(axis_meta_music_counted_release(0, 0, 9), ==, 9);
	g_assert_cmpint(axis_meta_music_counted_release(0, 0, 0), ==, 0);
}

/* Spec (metadata): A release on video.  The earliest release has a DVD
 * among its media: it is not the reference while a release of sound is. */
static void
test_reference_not_video(void)
{
	g_autoptr(GPtrArray) releases = fixture_releases("releases-b1-0.json");
	AxisMetaMusicRelease *video = g_ptr_array_index(releases, (guint)index_of(releases, C3));
	AxisMetaMusicRelease *standard = g_ptr_array_index(releases, (guint)index_of(releases, C1));
	gboolean official = FALSE;

	g_assert_false(axis_meta_music_release_audio_only(video));
	g_assert_cmpstr(video->date, ==, "2019-03-01");
	g_assert_cmpint(axis_meta_music_reference(releases, NULL, &official), ==, index_of(releases, C1));
	/* Even when the releases of sound are not official. */
	g_free(standard->status);
	standard->status = g_strdup("promotion");
	g_free(((AxisMetaMusicRelease *)g_ptr_array_index(releases, (guint)index_of(releases, C2)))->status);
	((AxisMetaMusicRelease *)g_ptr_array_index(releases, (guint)index_of(releases, C2)))->status =
		g_strdup("promotion");
	g_assert_cmpint(axis_meta_music_reference(releases, NULL, &official), ==, index_of(releases, C1));
	g_assert_false(official);

	/* What counts as video. */
	g_assert_true(axis_meta_music_format_is_video("DVD-Video"));
	g_assert_true(axis_meta_music_format_is_video("DVD"));
	g_assert_true(axis_meta_music_format_is_video("Blu-ray"));
	g_assert_true(axis_meta_music_format_is_video("VHS"));
	g_assert_false(axis_meta_music_format_is_video("DVD-Audio"));
	g_assert_false(axis_meta_music_format_is_video("CD"));
	g_assert_false(axis_meta_music_format_is_video("Digital Media"));
	g_assert_false(axis_meta_music_format_is_video(NULL));
}

/* The provider's table: albums only, one request a second at most, the
 * project's address as the contact it names unless one is set, its
 * covers' hosts, and the sizes of a cover. */
static void
test_declaration(void)
{
	const AxisMetaProviderInfo *info = axis_meta_musicbrainz_get_info();
	g_autofree gchar *small = axis_meta_musicbrainz_image_path("/release/" C1, AXIS_META_ART_POSTER_SMALL);
	g_autofree gchar *page = axis_meta_musicbrainz_image_path("/release-group/" B1, AXIS_META_ART_POSTER);
	g_autofree gchar *large = axis_meta_musicbrainz_image_path("/release/" C1, AXIS_META_ART_BACKDROP);
	g_autofree gchar *bad = axis_meta_musicbrainz_image_path("/release/../../x", AXIS_META_ART_POSTER);
	g_autofree gchar *artist = axis_meta_musicbrainz_page_url("artist", A1);
	g_autofree gchar *wrong = axis_meta_musicbrainz_page_url("label", A1);

	g_assert_cmpstr(info->name, ==, "musicbrainz");
	g_assert_cmpuint(info->kinds, ==, AXIS_META_KIND_BIT(AXIS_META_KIND_ALBUM));
	g_assert_cmpstr(info->api_origin, ==, "https://musicbrainz.org");
	g_assert_cmpstr(info->image_origin, ==, "https://coverartarchive.org");
	g_assert_cmpfloat(info->default_rate, ==, 1.0);
	g_assert_cmpfloat(info->max_rate, ==, 1.0);
	g_assert_cmpstr(info->contact_setting, ==, "music.contact");
	g_assert_cmpstr(info->contact_default, ==, REPOSITORY);
	g_assert_true(info->contact_spaced);
	g_assert_cmpuint(info->max_answer_bytes, ==, 8 * 1024 * 1024);
	g_assert_nonnull(info->music);
	g_assert_null(info->season);
	g_assert_cmpstr(info->image_hosts[0], ==, "archive.org");
	g_assert_cmpstr(info->image_hosts[1], ==, ".archive.org");
	g_assert_null(info->image_hosts[2]);
	g_assert_cmpstr(small, ==, "/release/" C1 "/front-250");
	g_assert_cmpstr(page, ==, "/release-group/" B1 "/front-500");
	g_assert_cmpstr(large, ==, "/release/" C1 "/front-1200");
	g_assert_null(bad);
	g_assert_cmpstr(artist, ==, "https://musicbrainz.org/artist/" A1);
	g_assert_null(wrong);
	g_assert_true(axis_meta_id_valid(AXIS_META_MUSICBRAINZ_SCHEME, A1));
	g_assert_false(axis_meta_id_valid(AXIS_META_MUSICBRAINZ_SCHEME, "A1000000-0000-4000-8000-000000000001"));
	g_assert_false(axis_meta_id_valid(AXIS_META_MUSICBRAINZ_SCHEME, "a10000000000-4000-8000-000000000001"));
	g_assert_cmpstr(axis_meta_kind_to_string(AXIS_META_KIND_ALBUM), ==, "album");
}

/* ── Through the metadata layer ─────────────────────────────────── */

typedef struct
{
	AxisTestDb           *db;
	AxisDbPool           *pool;
	AxisSettings         *settings;
	gchar                *dir;
	gchar                *data_path;
	AxisDataDir          *data;
	AxisMeta             *meta;
	AxisMetaProviderInfo  info;	/* the real one, pointed at the stand-ins */
	const gchar          *image_hosts[2];
	AxisTestPlex         *api;
	AxisTestPlex         *images;
	AxisTestPlex         *site;	/* the hosts a cover is redirected to (TLS) */
	GTlsDatabase         *anchors;
	gchar                *api_origin;
	gchar                *image_origin;
	/* What the stand-in answers next (atomic). */
	gint                  busy;		/* 503s with Retry-After: 5 */
	gint                  busy_bare;	/* 503s without Retry-After */
	gint                  unreadable;	/* answers that cannot be read */
	gint                  oversize;		/* an answer of this many bytes */
	gint                  merged;		/* B9 was merged into B1 */
} Fixture;

/* The real pace (one a second), for the tests of it. */
#define REAL_RATE GINT_TO_POINTER(1)

/* The Music module's contact setting, as this test registers it (the
 * module itself comes in a later part of stage 1a). */
static const AxisSettingInfo contact_table[] = {
	{ "music.contact", AXIS_SETTING_STRING, "Contact for MusicBrainz", "An address.", 0, "", 0, 100, 0, 0, NULL },
	{ NULL, 0, NULL, NULL, 0, NULL, 0, 0, 0, 0, NULL }
};

static gboolean
take_one(gint *counter)
{
	gint left;

	do {
		left = g_atomic_int_get(counter);
		if (left <= 0)
			return FALSE;
	} while (!g_atomic_int_compare_and_exchange(counter, left, left - 1));
	return TRUE;
}

static void
answer_text(
	AxisTestPlexAnswer *answer,
	guint               status,
	gchar              *text,
	gsize               length
){
	answer->status = status;
	answer->content_type = g_strdup("application/json");
	answer->body = g_bytes_new_take(text, length);
}

static void
answer_fixture(
	AxisTestPlexAnswer *answer,
	const gchar        *name
){
	gsize length = 0;
	gchar *text = read_fixture(name, &length);

	answer_text(answer, 200, text, length);
}

/* The stand-in MusicBrainz: each call of design.md section 2 by its path
 * and query, answered from the fixtures. */
static void
handle(
	const AxisTestPlexRequest *request,
	AxisTestPlexAnswer        *answer,
	gpointer                   user_data
){
	Fixture *fx = user_data;
	const gchar *path = request->path;
	const gchar *query = request->query != NULL ? request->query : "";
	gboolean retry;
	gint oversize;

	/* The 503 of the real service's shape (recorded/), with Retry-After or
	 * without it. */
	retry = take_one(&fx->busy);
	if (retry || take_one(&fx->busy_bare)) {
		gsize length = 0;
		gchar *text = read_fixture("recorded/artist-search-503.json", &length);

		answer_text(answer, 503, text, length);
		if (retry) {
			answer->headers = g_new0(gchar *, 3);
			answer->headers[0] = g_strdup("Retry-After");
			answer->headers[1] = g_strdup("5");
		}
		return;
	}
	if (take_one(&fx->unreadable)) {
		answer_text(answer, 200, g_strdup("{\"id\": 5, \"name\": []}"), strlen("{\"id\": 5, \"name\": []}"));
		return;
	}
	oversize = g_atomic_int_get(&fx->oversize);
	if (oversize > 0) {
		static const gchar head[] = "{\"release-count\": 0, \"release-offset\": 0, \"releases\": [], \"pad\": \"";
		gsize length = (gsize)oversize;
		gchar *text = g_malloc(length);

		memset(text, 'x', length);
		memcpy(text, head, strlen(head));
		memcpy(text + length - 2, "\"}", 2);
		answer_text(answer, 200, text, length);
		return;
	}
	if (strcmp(path, "/ws/2/artist") == 0) {
		answer_fixture(answer, "artist-search.json");
	} else if (strcmp(path, "/ws/2/artist/" A1) == 0) {
		answer_fixture(answer, "artist-a1.json");
	} else if (strcmp(path, "/ws/2/release-group") == 0 && strstr(query, "artist=" A1) != NULL) {
		const gchar *offset = strstr(query, "&offset=");
		g_autofree gchar *name = g_strdup_printf("groups-a1-%d.json", offset != NULL ? atoi(offset + 8) : 0);

		answer_fixture(answer, name);
	} else if (strcmp(path, "/ws/2/release-group") == 0) {
		answer_fixture(answer, "group-search.json");
	} else if (strcmp(path, "/ws/2/release-group/" B1) == 0) {
		answer_fixture(answer, "group-b1.json");
	} else if (strcmp(path, "/ws/2/release-group/" B2) == 0) {
		answer_fixture(answer, "group-b2.json");
	} else if (strcmp(path, "/ws/2/release-group/" B9) == 0) {
		answer_fixture(answer, g_atomic_int_get(&fx->merged) ? "group-b1.json" : "group-b9.json");
	} else if (strcmp(path, "/ws/2/release") == 0 &&
	           (strstr(query, "release-group=" B1) != NULL || strstr(query, "release-group=" B9) != NULL)) {
		answer_fixture(answer, "releases-b1-0.json");
	} else if (strcmp(path, "/ws/2/release") == 0 && strstr(query, "release-group=" B2) != NULL) {
		answer_fixture(answer, "releases-b2-0.json");
	} else if (strcmp(path, "/ws/2/release") == 0) {
		static const gchar none[] = "{\"release-count\": 0, \"release-offset\": 0, \"releases\": []}";

		answer_text(answer, 200, g_strdup(none), strlen(none));
	} else if (strcmp(path, "/ws/2/release/" C1) == 0) {
		answer_fixture(answer, "release-c1.json");
	} else if (strcmp(path, "/ws/2/recording") == 0) {
		answer_fixture(answer, "recording-search.json");
	} else {
		answer_text(answer, 404, g_strdup("{\"error\": \"Not Found\"}"), strlen("{\"error\": \"Not Found\"}"));
	}
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisMetaTuning tuning;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	fx->dir = axis_test_storage_dir_new();
	fx->db = axis_test_db_new();
	if (fx->db == NULL)
		return;
	fx->pool = axis_test_jobs_pool(fx->db, 8);
	fx->data_path = g_build_filename(fx->dir, "data", NULL);
	fx->data = axis_data_dir_open(fx->data_path, &error);
	g_assert_no_error(error);
	fx->settings = axis_settings_new();
	fx->meta = axis_meta_new(fx->pool, fx->settings, fx->data, &error);
	g_assert_no_error(error);

	fx->api = axis_test_plex_new();
	fx->images = axis_test_plex_new();
	fx->api_origin = axis_test_plex_base(fx->api);
	fx->image_origin = axis_test_plex_base(fx->images);
	fx->info = *axis_meta_musicbrainz_get_info();
	fx->info.api_origin = fx->api_origin;
	fx->info.image_origin = fx->image_origin;
	/* The stand-in for the Internet Archive's hosts listens on loopback. */
	fx->image_hosts[0] = "127.0.0.1";
	fx->image_hosts[1] = NULL;
	fx->info.image_hosts = fx->image_hosts;
	if (data != REAL_RATE) {
		fx->info.default_rate = 50.0;
		fx->info.max_rate = 50.0;
		fx->info.burst = 5;
	}
	ASSERT_OK(axis_meta_add_provider(fx->meta, &fx->info, &error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_META_MODULE_ID, axis_meta_get_setting_table(fx->meta),
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, "music", contact_table, &error));
	g_assert_true(axis_settings_load(fx->settings, fx->pool, &error));
	g_assert_no_error(error);
	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 3000;
	tuning.background_ms = 8000;
	axis_meta_set_tuning(fx->meta, &tuning);
	axis_test_plex_set_handler(fx->api, handle, fx);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	if (fx->meta != NULL) {
		axis_meta_stop(fx->meta);
		axis_meta_unref(fx->meta);
	}
	if (fx->settings != NULL)
		axis_settings_unref(fx->settings);
	axis_http_set_offsite_testing(FALSE, NULL);
	axis_test_plex_free(fx->api);
	axis_test_plex_free(fx->images);
	axis_test_plex_free(fx->site);
	g_clear_object(&fx->anchors);
	g_free(fx->api_origin);
	g_free(fx->image_origin);
	if (fx->data != NULL)
		axis_data_dir_unref(fx->data);
	if (fx->pool != NULL)
		axis_db_pool_free(fx->pool);
	axis_test_db_free(fx->db);
	g_free(fx->data_path);
	axis_test_storage_dir_free(fx->dir);
	axis_test_log_reset();
	while (g_main_context_iteration(NULL, FALSE))
		;
}

AXIS_TEST_DB_CASES(Fixture, fx->db != NULL)

static gint64
query_int(
	Fixture     *fx,
	const gchar *sql
){
	g_autofree gchar *text = axis_test_db_query(fx->db, sql);

	return text != NULL ? g_ascii_strtoll(text, NULL, 10) : -1;
}

/* The album @mbid looked up and stored: its store id. */
static gint64
add_album(
	Fixture     *fx,
	const gchar *mbid
){
	AxisMetaTitleAnswer answer;
	g_autoptr(GError) error = NULL;
	gint64 id;

	ASSERT_OK(axis_meta_lookup(fx->meta, AXIS_META_MUSICBRAINZ_NAME, AXIS_META_KIND_ALBUM, mbid, WAIT, &answer,
		&error));
	g_assert_nonnull(answer.title);
	g_assert_cmpint(answer.title->kind, ==, AXIS_META_KIND_ALBUM);
	id = answer.title->id;
	axis_meta_title_answer_clear(&answer);
	return id;
}

/* Each request the stand-in got, as text, that starts with @prefix. */
static guint
requests_with(
	Fixture     *fx,
	const gchar *prefix
){
	g_autoptr(GPtrArray) requests = axis_test_plex_requests(fx->api);
	guint n = 0;
	guint i;

	for (i = 0; i < requests->len; i++)
		n += g_str_has_prefix(g_ptr_array_index(requests, i), prefix) ? 1 : 0;
	return n;
}

/* Spec (metadata): An artist's release groups.  The artist's list takes
 * three pages: each is asked for, every release group is stored with its
 * types, and the store lists them, an album of two artists under each. */
static void
test_artist_release_groups(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) artists = NULL;
	g_autoptr(GArray) ids = NULL;
	g_autoptr(GPtrArray) albums = NULL;
	g_autoptr(GPtrArray) together = NULL;
	g_autoptr(AxisMetaMusicArtist) placeholders = NULL;
	g_autoptr(AxisMetaMusicArtist) stored = NULL;
	g_autoptr(GError) error = NULL;
	AxisMetaMusicRead read;
	const AxisMetaTitle *first;
	gint64 artist_id = 0;

	memset(&read, 0, sizeof(read));
	ASSERT_OK(axis_meta_music_find_artists(fx->meta, "Bo Sample", TRUE, NULL, &artists, &read, &error));
	g_assert_cmpuint(artists->len, ==, 2);
	/* The entry of another shape was left out, and the answer says so. */
	g_assert_cmpuint(read.left_out, ==, 1);
	g_assert_nonnull(read.why);
	g_assert_false(read.whole);
	axis_meta_music_read_clear(&read);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_artist WHERE name = 'Bo Sample'"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_artist WHERE disambiguation ="
		" 'made-up synth duo'"), ==, 1);
	g_assert_cmpuint(requests_with(fx, "GET /ws/2/artist?query=artist%3A%22Bo%20Sample%22&limit=10&fmt=json"), ==, 1);

	ASSERT_OK(axis_meta_music_fetch_artist(fx->meta, A1, TRUE, NULL, &artist_id, &error));
	g_assert_cmpint(artist_id, ==, ((const AxisMetaMusicArtist *)g_ptr_array_index(artists, 0))->id);

	ASSERT_OK(axis_meta_music_fetch_artist_albums(fx->meta, artist_id, FALSE, NULL, &ids, &read, &error));
	g_assert_cmpuint(ids->len, ==, 7);
	g_assert_true(read.whole);
	g_assert_cmpuint(read.left_out, ==, 0);
	axis_meta_music_read_clear(&read);
	g_assert_cmpuint(axis_test_plex_count(fx->api, "/ws/2/release-group"), ==, 3);
	g_assert_cmpuint(requests_with(fx, "GET /ws/2/release-group?artist=" A1 "&inc=artist-credits&limit=100&offset=0&"),
		==, 1);
	g_assert_cmpuint(requests_with(fx, "GET /ws/2/release-group?artist=" A1 "&inc=artist-credits&limit=100&offset=3&"),
		==, 1);
	g_assert_cmpuint(requests_with(fx, "GET /ws/2/release-group?artist=" A1 "&inc=artist-credits&limit=100&offset=6&"),
		==, 1);

	/* Stored with their types. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_title WHERE kind = 'album'"), ==, 7);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_external_id WHERE kind = 'album'"
		" AND scheme = 'musicbrainz'"), ==, 7);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_group WHERE primary_type = 'album'"), ==, 5);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_group WHERE primary_type = 'ep'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_group WHERE primary_type = 'single'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_group WHERE 'live' = ANY (secondary_types)"), ==,
		1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_group WHERE 'compilation' = ANY"
		" (secondary_types)"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_title WHERE kind = 'album' AND date_precision = 'year'"
		" AND release_date = '2021-01-01'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_artist WHERE mbid = '" A1 "'"
		" AND groups_whole AND groups_fetched_at IS NOT NULL AND detail_fetched_at IS NOT NULL"), ==, 1);

	/* The store lists them, the first out first. */
	ASSERT_OK(axis_meta_music_load_artist(fx->meta, artist_id, NULL, &stored, &error));
	g_assert_cmpstr(stored->mbid, ==, A1);
	g_assert_true(stored->groups_whole);
	ASSERT_OK(axis_meta_music_load_artist_albums(fx->meta, artist_id, &albums, &error));
	g_assert_cmpuint(albums->len, ==, 7);
	first = g_ptr_array_index(albums, 0);
	g_assert_cmpstr(first->title, ==, "Saltmere EP");
	g_assert_nonnull(first->album);
	g_assert_cmpstr(first->album->primary_type, ==, "ep");
	g_assert_cmpstr(((const AxisMetaTitle *)g_ptr_array_index(albums, 6))->title, ==, "Orchard Lanterns");

	/* The album of two artists is each one's. */
	ASSERT_OK(axis_meta_music_load_artist(fx->meta, 0, A3, &placeholders, &error));
	g_assert_nonnull(placeholders);
	g_assert_cmpstr(placeholders->name, ==, "The Placeholders");
	ASSERT_OK(axis_meta_music_load_artist_albums(fx->meta, placeholders->id, &together, &error));
	g_assert_cmpuint(together->len, ==, 1);
	first = g_ptr_array_index(together, 0);
	g_assert_cmpstr(first->title, ==, "Orchard Lanterns");
	g_assert_cmpuint(first->album->credits->len, ==, 2);

	/* Asked again: the same seven, nothing twice. */
	g_clear_pointer(&ids, g_array_unref);
	ASSERT_OK(axis_meta_music_fetch_artist_albums(fx->meta, artist_id, FALSE, NULL, &ids, NULL, &error));
	g_assert_cmpuint(ids->len, ==, 7);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_title WHERE kind = 'album'"), ==, 7);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_credit WHERE title_id IS NOT NULL"), ==, 8);
}

/* Spec (metadata): A release group's releases.  An album's releases are
 * stored with their media, tracks, lengths, recordings and credits, and
 * read back from the store, the reference release first. */
static void
test_group_releases(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) releases = NULL;
	g_autoptr(GError) error = NULL;
	AxisMetaTitleAnswer answer;
	AxisMetaMusicRead read;
	const AxisMetaMusicRelease *reference;
	const AxisMetaMusicMedium *medium;
	const AxisMetaMusicTrack *track;
	g_autofree gchar *reference_sql = NULL;
	gint64 id = add_album(fx, B1);

	memset(&read, 0, sizeof(read));
	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, id, TRUE, NULL, &read, &error));
	g_assert_true(read.whole);
	g_assert_cmpuint(read.left_out, ==, 0);
	axis_meta_music_read_clear(&read);
	g_assert_cmpuint(requests_with(fx, "GET /ws/2/release?release-group=" B1
		"&inc=recordings+media+artist-credits+labels&limit=100&offset=0&fmt=json"), ==, 1);

	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_release"), ==, 3);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_medium"), ==, 4);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_track"), ==, 39);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_recording"), ==, 17);
	g_assert_cmpint(query_int(fx, "SELECT length_ms FROM meta_music_recording"
		" WHERE mbid = 'e1000000-0000-4000-8000-000000000005'"), ==, 185000);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_release WHERE mbid = '" C3 "' AND NOT audio_only"
		" AND media_count = 2 AND track_count = 12"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_release WHERE mbid = '" C2 "'"
		" AND disambiguation = 'deluxe edition' AND status = 'official' AND date_precision = 'day'"), ==, 1);
	/* The credits: the album's and each release's; the tracks' are their
	 * release's, so none of their own. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_credit WHERE release_id IS NOT NULL"), ==, 3);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_credit WHERE title_id IS NOT NULL"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_credit WHERE track_id IS NOT NULL"), ==, 0);
	/* The reference release, and its cover the album's. */
	reference_sql = g_strdup_printf("SELECT count(*) FROM meta_music_group g JOIN meta_music_release r"
		" ON r.id = g.reference_release_id WHERE g.title_id = %" G_GINT64_FORMAT " AND r.mbid = '" C1 "'"
		" AND g.reference_official AND g.releases_whole AND g.releases_fetched_at IS NOT NULL", id);
	g_assert_cmpint(query_int(fx, reference_sql), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_title WHERE poster_ref = '/release/" C1 "'"), ==, 1);

	ASSERT_OK(axis_meta_music_load_releases(fx->meta, id, TRUE, &releases, &error));
	g_assert_cmpuint(releases->len, ==, 3);
	reference = g_ptr_array_index(releases, 0);
	g_assert_cmpstr(reference->mbid, ==, C1);
	g_assert_cmpstr(reference->label, ==, "Example Records");
	g_assert_cmpuint(reference->credits->len, ==, 1);
	g_assert_cmpstr(((const AxisMetaMusicCredit *)g_ptr_array_index(reference->credits, 0))->artist_mbid, ==, A1);
	medium = g_ptr_array_index(reference->media, 0);
	g_assert_cmpstr(medium->format, ==, "CD");
	g_assert_cmpuint(medium->tracks->len, ==, 12);
	track = g_ptr_array_index(medium->tracks, 4);
	g_assert_cmpint(track->position, ==, 5);
	g_assert_cmpstr(track->title, ==, "Harbour Clerk");
	g_assert_cmpint(track->length_ms, ==, 185000);
	g_assert_cmpstr(track->recording_mbid, ==, "e1000000-0000-4000-8000-000000000005");

	ASSERT_OK(axis_meta_get_title(fx->meta, id, WAIT, &answer, &error));
	g_assert_cmpint(answer.title->album->reference_release_id, ==, reference->id);
	g_assert_true(answer.title->album->releases_whole);
	g_assert_cmpstr(answer.title->poster_ref, ==, "/release/" C1);
	axis_meta_title_answer_clear(&answer);

	/* Asked again: nothing twice. */
	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, id, FALSE, NULL, NULL, &error));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_release"), ==, 3);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_track"), ==, 39);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_credit"), ==, 4);

	/* One release looked up by its id: its album, and its ISRCs. */
	{
		gint64 title_id = 0;

		ASSERT_OK(axis_meta_music_fetch_release(fx->meta, C1, TRUE, NULL, &title_id, &error));
		g_assert_cmpint(title_id, ==, id);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_release"), ==, 3);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_recording WHERE isrcs = '{XXA001900005}'"), ==,
			1);
	}
}

/* Spec (metadata): A merged id.  MusicBrainz answers the look-up of a
 * stored album's id with the album it was merged into: the stored album
 * takes the new id, keeps the old one beside it, and keeps its releases;
 * and when both were stored, they become one. */
static void
test_merged_id(Fixture *fx, gconstpointer data)
{
	AxisMetaRefreshReport report;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *sql = NULL;
	gint64 id = add_album(fx, B9);
	gint64 other;

	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, id, FALSE, NULL, NULL, &error));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_release"), ==, 3);

	/* Merged: the refresh finds it under the new id. */
	g_atomic_int_set(&fx->merged, 1);
	axis_test_db_exec(fx->db, "UPDATE meta_title SET detail_fetched_at = now() - interval '400 days',"
		" fetched_at = now() - interval '400 days', viewed_at = now()");
	ASSERT_OK(axis_meta_run_refresh(fx->meta, NULL, &report, &error));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_title WHERE kind = 'album'"), ==, 1);
	sql = g_strdup_printf("SELECT count(*) FROM meta_title WHERE id = %" G_GINT64_FORMAT " AND provider_id = '" B1
		"'", id);
	g_assert_cmpint(query_int(fx, sql), ==, 1);
	g_clear_pointer(&sql, g_free);
	sql = g_strdup_printf("SELECT count(*) FROM meta_external_id WHERE title_id = %" G_GINT64_FORMAT
		" AND scheme = 'musicbrainz' AND value IN ('" B1 "', '" B9 "')", id);
	g_assert_cmpint(query_int(fx, sql), ==, 2);
	g_clear_pointer(&sql, g_free);
	sql = g_strdup_printf("SELECT count(*) FROM meta_music_release WHERE title_id = %" G_GINT64_FORMAT, id);
	g_assert_cmpint(query_int(fx, sql), ==, 3);
	g_clear_pointer(&sql, g_free);
	/* The old id still finds it. */
	g_assert_cmpint(add_album(fx, B9), ==, id);
	g_assert_cmpint(add_album(fx, B1), ==, id);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_title WHERE kind = 'album'"), ==, 1);

	/* Both stored before MusicBrainz merged them: one album after. */
	axis_test_db_exec(fx->db, "DELETE FROM meta_title");
	g_atomic_int_set(&fx->merged, 0);
	other = add_album(fx, B1);
	id = add_album(fx, B9);
	g_assert_cmpint(other, !=, id);
	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, id, FALSE, NULL, NULL, &error));
	g_atomic_int_set(&fx->merged, 1);
	axis_test_db_exec(fx->db, "UPDATE meta_title SET detail_fetched_at = now() - interval '400 days',"
		" fetched_at = now() - interval '400 days', viewed_at = now()");
	ASSERT_OK(axis_meta_run_refresh(fx->meta, NULL, &report, &error));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_title WHERE kind = 'album'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_external_id WHERE kind = 'album'"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_release r JOIN meta_title t ON t.id = r.title_id"),
		==, 3);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_group g JOIN meta_music_release r"
		" ON r.id = g.reference_release_id WHERE r.mbid = '" C1 "'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_title WHERE poster_ref = '/release/" C1 "'"), ==, 1);
}

/* Spec (metadata): A burst of look-ups.  Ten asked within a second are
 * sent one a second; a person's, asked while the background's wait, goes
 * next, after at most the next free second. */
typedef struct
{
	Fixture  *fx;
	gboolean  person;
	gint64    asked_us;
} Burst;

static gpointer
burst_ask(gpointer data)
{
	Burst *ask = data;
	g_autoptr(GError) error = NULL;

	ask->asked_us = g_get_monotonic_time();
	if (ask->person) {
		g_autoptr(GPtrArray) artists = NULL;

		g_assert_true(axis_meta_music_find_artists(ask->fx->meta, "Bo Sample", TRUE, NULL, &artists, NULL, &error));
	} else {
		gint64 id = 0;

		g_assert_true(axis_meta_music_fetch_artist(ask->fx->meta, A1, FALSE, NULL, &id, &error));
	}
	g_assert_no_error(error);
	return NULL;
}

static void
test_burst(Fixture *fx, gconstpointer data)
{
	Burst asks[10];
	GThread *threads[G_N_ELEMENTS(asks)];
	g_autoptr(GArray) times = NULL;
	g_autoptr(GPtrArray) requests = NULL;
	AxisMetaTuning tuning;
	guint person = G_MAXUINT;
	guint i;

	/* The background's last waits nine seconds. */
	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 3000;
	tuning.background_ms = 20000;
	axis_meta_set_tuning(fx->meta, &tuning);
	for (i = 0; i < G_N_ELEMENTS(asks); i++) {
		asks[i].fx = fx;
		asks[i].person = i == G_N_ELEMENTS(asks) - 1;
		asks[i].asked_us = 0;
		if (asks[i].person)
			g_usleep(1500 * 1000);
		threads[i] = g_thread_new("ask", burst_ask, &asks[i]);
	}
	for (i = 0; i < G_N_ELEMENTS(asks); i++)
		g_thread_join(threads[i]);

	times = axis_test_plex_request_times(fx->api);
	requests = axis_test_plex_requests(fx->api);
	g_assert_cmpuint(times->len, ==, G_N_ELEMENTS(asks));
	for (i = 1; i < times->len; i++) {
		gint64 gap = g_array_index(times, gint64, i) - g_array_index(times, gint64, i - 1);

		/* A second apart, less the scheduler's slack. */
		if (gap < 900 * 1000)
			g_error("requests %u and %u were %" G_GINT64_FORMAT " ms apart", i - 1, i, gap / 1000);
	}
	for (i = 0; i < requests->len; i++) {
		if (g_str_has_prefix(g_ptr_array_index(requests, i), "GET /ws/2/artist?"))
			person = i;
	}
	/* Asked at 1.5 s, while seven waited: sent at the next second, third. */
	g_assert_cmpuint(person, ==, 2);
	g_assert_cmpint(g_array_index(times, gint64, person) - asks[G_N_ELEMENTS(asks) - 1].asked_us, <, 1300 * 1000);
}

/* Spec (metadata): Without a contact.  The User-Agent names Axis, its
 * version and the project's address; with music.contact set, that contact.
 * Either way the pace stays one request a second, whatever the setting. */
static void
test_without_contact(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *agent = NULL;
	g_autoptr(GError) error = NULL;
	AxisMetaProviderStatus status;
	gint64 id = 0;

	ASSERT_OK(axis_meta_music_fetch_artist(fx->meta, A1, TRUE, NULL, &id, &error));
	agent = axis_test_plex_last_header(fx->api, "/ws/2/artist/" A1, "User-Agent");
	g_assert_cmpstr(agent, ==, "Axis/" AXIS_VERSION " ( " REPOSITORY " )");
	axis_meta_provider_status(fx->meta, 0, &status);
	g_assert_cmpfloat(status.limit.rate, ==, 1.0);
	axis_meta_provider_status_clear(&status);

	g_assert_true(axis_settings_set(fx->settings, "music.contact", CONTACT, &error));
	g_assert_no_error(error);
	ASSERT_OK(axis_meta_music_fetch_artist(fx->meta, A1, TRUE, NULL, &id, &error));
	g_free(agent);
	agent = axis_test_plex_last_header(fx->api, "/ws/2/artist/" A1, "User-Agent");
	g_assert_cmpstr(agent, ==, "Axis/" AXIS_VERSION " ( " CONTACT " )");
	axis_meta_provider_status(fx->meta, 0, &status);
	g_assert_cmpfloat(status.limit.rate, ==, 1.0);
	axis_meta_provider_status_clear(&status);

	/* No faster for a setting.  (The setting's own maximum is the table's,
	 * which the metadata layer makes once a process for a set of providers:
	 * here the first fixture's, so the limit is checked where it is applied.) */
	(void)axis_settings_set(fx->settings, AXIS_META_MODULE_ID ".musicbrainz_rate", "5", &error);
	g_clear_error(&error);
	ASSERT_OK(axis_meta_music_fetch_artist(fx->meta, A1, TRUE, NULL, &id, &error));
	axis_meta_provider_status(fx->meta, 0, &status);
	g_assert_cmpfloat(status.limit.rate, ==, 1.0);
	axis_meta_provider_status_clear(&status);
}

/* Spec (metadata): Asked to slow down.  A 503 with Retry-After: 5: nothing
 * is sent for five seconds, and then the request again.  A 503 without it
 * fails the look-up and holds MusicBrainz back for a while. */
static void
test_retry_after(Fixture *fx, gconstpointer data)
{
	g_autoptr(GArray) times = NULL;
	g_autoptr(GError) error = NULL;
	AxisMetaProviderStatus status;
	gint64 id = 0;
	gint64 gap;
	guint i;

	g_atomic_int_set(&fx->busy, 1);
	ASSERT_OK(axis_meta_music_fetch_artist(fx->meta, A1, FALSE, NULL, &id, &error));
	g_assert_cmpint(id, >, 0);
	times = axis_test_plex_request_times(fx->api);
	g_assert_cmpuint(times->len, ==, 2);
	gap = g_array_index(times, gint64, 1) - g_array_index(times, gint64, 0);
	if (gap < 4900 * 1000)
		g_error("the request was sent again after %" G_GINT64_FORMAT " ms", gap / 1000);

	/* Two in a row without it: MusicBrainz is left alone for a while (five
	 * seconds, the first time), and the next look-up waits for it. */
	axis_test_plex_reset_requests(fx->api);
	g_atomic_int_set(&fx->busy_bare, 2);
	for (i = 0; i < 2; i++) {
		g_assert_false(axis_meta_music_fetch_artist(fx->meta, A1, FALSE, NULL, &id, &error));
		g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE);
		g_clear_error(&error);
	}
	g_assert_cmpuint(axis_test_plex_n_requests(fx->api), ==, 2);
	axis_meta_provider_status(fx->meta, 0, &status);
	g_assert_cmpint(status.limit.backoff_until_us, >, 0);
	axis_meta_provider_status_clear(&status);
	ASSERT_OK(axis_meta_music_fetch_artist(fx->meta, A1, TRUE, NULL, &id, &error));
	g_clear_pointer(&times, g_array_unref);
	times = axis_test_plex_request_times(fx->api);
	g_assert_cmpuint(times->len, ==, 3);
	gap = g_array_index(times, gint64, 2) - g_array_index(times, gint64, 1);
	if (gap < 4900 * 1000)
		g_error("the request after the back-off was sent after %" G_GINT64_FORMAT " ms", gap / 1000);
}

/* Spec (metadata): Syntax in the words.  The query sent holds the words
 * escaped and is at most 200 bytes, and it finds what the words find. */
static void
test_query_escaped(Fixture *fx, gconstpointer data)
{
	g_autoptr(GString) text = g_string_new("Bo Sample AND \"Copperfen");
	g_autoptr(GPtrArray) requests = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *query = NULL;
	AxisMetaSearchAnswer answer;
	const gchar *line;
	const gchar *start;
	const gchar *end;
	guint i;

	for (i = 0; i < 300; i++)
		g_string_append_c(text, 'a' + (gchar)(i % 26));
	ASSERT_OK(axis_meta_search(fx->meta, AXIS_META_MUSICBRAINZ_NAME, AXIS_META_KIND_ALBUM, text->str, 0, WAIT,
		&answer, &error));
	g_assert_cmpuint(answer.titles->len, ==, 2);
	g_assert_cmpstr(((const AxisMetaTitle *)g_ptr_array_index(answer.titles, 0))->provider_id, ==, B1);
	axis_meta_search_answer_clear(&answer);

	requests = axis_test_plex_requests(fx->api);
	g_assert_cmpuint(requests->len, ==, 1);
	line = g_ptr_array_index(requests, 0);
	g_assert_true(g_str_has_prefix(line, "GET /ws/2/release-group?query="));
	start = strstr(line, "query=") + strlen("query=");
	end = strchr(start, '&');
	g_assert_nonnull(end);
	{
		g_autofree gchar *escaped = g_strndup(start, (gsize)(end - start));

		query = g_uri_unescape_string(escaped, NULL);
	}
	g_assert_nonnull(query);
	g_assert_cmpuint(strlen(query), <=, 200);
	g_assert_true(g_str_has_prefix(query, "releasegroup:\"Bo Sample AND \\\"Copperfenabc"));
	g_assert_true(g_str_has_suffix(query, "\""));
	/* No quote but the two around the words goes unescaped. */
	for (i = 1; query[i + 1] != '\0'; i++)
		g_assert_true(query[i] != '"' || query[i - 1] == '\\' || i == strlen("releasegroup:"));
}

/* Spec (metadata): An answer of another shape.  A release whose id is not a
 * UUID is left out and the two well formed are stored; the list is not
 * taken as whole. */
static void
test_other_shape(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) releases = NULL;
	g_autoptr(GError) error = NULL;
	AxisMetaMusicRead read;
	gint64 id = add_album(fx, B2);

	memset(&read, 0, sizeof(read));
	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, id, TRUE, NULL, &read, &error));
	g_assert_cmpuint(read.left_out, ==, 1);
	g_assert_nonnull(read.why);
	g_assert_false(read.whole);
	axis_meta_music_read_clear(&read);
	ASSERT_OK(axis_meta_music_load_releases(fx->meta, id, FALSE, &releases, &error));
	g_assert_cmpuint(releases->len, ==, 2);
	g_assert_cmpint(index_of(releases, C4), >=, 0);
	g_assert_cmpint(index_of(releases, C5), >=, 0);
	/* The official one on Digital Media is the reference. */
	g_assert_cmpstr(((const AxisMetaMusicRelease *)g_ptr_array_index(releases, 0))->mbid, ==, C4);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_group WHERE NOT releases_whole"), ==, 1);
	/* An answer read in part is not an answer that cannot be read. */
	{
		AxisMetaProviderStatus status;

		axis_meta_provider_status(fx->meta, 0, &status);
		g_assert_cmpuint(status.unreadable_runs, ==, 0);
		axis_meta_provider_status_clear(&status);
	}
}

/* Spec (metadata): Too large.  An answer over 8 MiB is not read, and the
 * look-up says so; one of 6 MiB (more than other providers may send) is. */
static void
test_too_large(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 id = add_album(fx, B1);

	g_atomic_int_set(&fx->oversize, 8 * 1024 * 1024 + 1);
	g_assert_false(axis_meta_music_fetch_releases(fx->meta, id, FALSE, NULL, NULL, &error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE);
	g_assert_nonnull(strstr(error->message, "larger than the limit"));
	g_clear_error(&error);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_release"), ==, 0);

	g_atomic_int_set(&fx->oversize, 6 * 1024 * 1024);
	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, id, FALSE, NULL, NULL, &error));
}

/* Spec (metadata): Three answers that cannot be read.  The provider's
 * status counts them, with the last one's reason (Music settings shows it,
 * and the notice comes with the module, later in stage 1a); an answer read
 * after them ends the run. */
static void
test_three_unreadable(Fixture *fx, gconstpointer data)
{
	AxisMetaProviderStatus status;
	g_autoptr(GError) error = NULL;
	gint64 id = 0;
	guint i;

	g_atomic_int_set(&fx->unreadable, 3);
	for (i = 0; i < 3; i++) {
		g_assert_false(axis_meta_music_fetch_artist(fx->meta, A1, FALSE, NULL, &id, &error));
		g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE);
		g_clear_error(&error);
	}
	axis_meta_provider_status(fx->meta, 0, &status);
	g_assert_cmpuint(status.unreadable_runs, ==, 3);
	g_assert_nonnull(status.unreadable_why);
	g_assert_cmpint(status.unreadable_us, >, 0);
	axis_meta_provider_status_clear(&status);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_artist"), ==, 0);

	ASSERT_OK(axis_meta_music_fetch_artist(fx->meta, A1, FALSE, NULL, &id, &error));
	axis_meta_provider_status(fx->meta, 0, &status);
	g_assert_cmpuint(status.unreadable_runs, ==, 0);
	axis_meta_provider_status_clear(&status);
}

/* While the Music module is off, MusicBrainz is not asked. */
static void
test_switched_off(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	axis_meta_set_kind_enabled(fx->meta, AXIS_META_KIND_ALBUM, FALSE);
	g_assert_false(axis_meta_music_fetch_artist(fx->meta, A1, TRUE, NULL, &id, &error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE);
	g_clear_error(&error);
	{
		AxisMetaSearchAnswer answer;

		g_assert_false(axis_meta_search(fx->meta, AXIS_META_MUSICBRAINZ_NAME, AXIS_META_KIND_ALBUM, "copperfen", 0,
			WAIT, &answer, &error));
		g_assert_nonnull(strstr(error->message, "Music module is off"));
		g_clear_error(&error);
	}
	g_assert_cmpuint(axis_test_plex_n_requests(fx->api), ==, 0);
	axis_meta_set_kind_enabled(fx->meta, AXIS_META_KIND_ALBUM, TRUE);
	ASSERT_OK(axis_meta_music_fetch_artist(fx->meta, A1, TRUE, NULL, &id, &error));
}

/* What the layer takes as a provider of music: albums alone with every
 * call of the music part, no seasons, and a rate within its maximum; the
 * music part on no other provider. */
static void
test_provider_rules(Fixture *fx, gconstpointer data)
{
	AxisMetaProviderInfo bad[6];
	g_autoptr(GError) error = NULL;
	AxisMetaMusicPart part;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(bad); i++) {
		bad[i] = fx->info;
		bad[i].name = "musicfixture";
	}
	bad[0].music = NULL;
	bad[1].kinds = AXIS_META_KIND_BIT(AXIS_META_KIND_ALBUM) | AXIS_META_KIND_BIT(AXIS_META_KIND_FILM);
	bad[2].kinds = AXIS_META_KIND_BIT(AXIS_META_KIND_BOOK);
	part = *fx->info.music;
	part.recordings = NULL;
	bad[3].music = &part;
	bad[4].max_rate = 1.0;
	bad[4].default_rate = 2.0;
	bad[5].contact_setting = NULL;
	for (i = 0; i < G_N_ELEMENTS(bad); i++) {
		if (axis_meta_add_provider(fx->meta, &bad[i], &error))
			g_error("provider table %u was taken", i);
		g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID);
		g_clear_error(&error);
	}
}

/* ── Covers ─────────────────────────────────────────────────────── */

#define FRONT "/release/" C1 "/front-500"

/* The stand-in for the Internet Archive's hosts, over TLS; FALSE (and the
 * test skipped) when it cannot start. */
static gboolean
cover_setup(Fixture *fx)
{
	g_autofree gchar *anchors = g_canonicalize_filename("tests/fixtures/compat/tls/cert.pem", NULL);
	g_autoptr(GError) error = NULL;

	/* libsoup's server says this of a connection the client ended (see
	 * tests/test-http.c, offsite_setup()). */
	axis_test_log_allow(G_LOG_LEVEL_CRITICAL, "soup_server_connection_disconnect: assertion*");
	fx->site = axis_test_plex_new_tls("tests/fixtures/compat/tls/cert.pem", "tests/fixtures/compat/tls/key.pem");
	if (fx->site == NULL) {
		g_test_skip("the TLS test server could not start");
		return FALSE;
	}
	fx->anchors = g_tls_file_database_new(anchors, &error);
	g_assert_no_error(error);
	axis_http_set_offsite_testing(TRUE, fx->anchors);
	return TRUE;
}

static gchar *
site_path(
	Fixture     *fx,
	const gchar *host,
	const gchar *path
){
	return g_strdup_printf("https://%s:%u%s", host, axis_test_plex_port(fx->site), path);
}

static gint64
stored_covers(Fixture *fx)
{
	return query_int(fx, "SELECT count(*) FROM meta_artwork WHERE provider = 'musicbrainz' AND sha256 IS NOT NULL");
}

/* Spec (metadata): A cover behind two redirects.  Fetched, stored, and
 * served from Axis's copy after; nothing of the installation is sent to the
 * hosts it was redirected to. */
static void
test_cover_two_redirects(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) png = axis_test_meta_png();
	g_autofree gchar *first = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *hash = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *transcript = NULL;
	g_autoptr(GError) error = NULL;

	if (!cover_setup(fx))
		return;
	g_assert_true(axis_settings_set(fx->settings, "music.contact", CONTACT, &error));
	g_assert_no_error(error);
	first = site_path(fx, "127.0.0.1", "/download/front.png");
	second = site_path(fx, "127.0.0.1", "/view/front.png");
	axis_test_plex_route(fx->images, FRONT, -1, AXIS_TEST_PLEX_REDIRECT, 307, first, 0);
	axis_test_plex_route(fx->site, "/download/front.png", -1, AXIS_TEST_PLEX_REDIRECT, 302, second, 0);
	axis_test_plex_route_full(fx->site, "/view/front.png", 200, "image/png", png, NULL);

	ASSERT_OK(axis_meta_artwork_fetch(fx->meta, AXIS_META_MUSICBRAINZ_NAME, "/release/" C1, AXIS_META_ART_POSTER,
		&hash, &error));
	g_assert_nonnull(hash);
	g_assert_cmpint(stored_covers(fx), ==, 1);
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/view/front.png"), ==, 1);
	/* Served from the copy: not asked again. */
	ASSERT_OK(axis_meta_artwork_fetch(fx->meta, AXIS_META_MUSICBRAINZ_NAME, "/release/" C1, AXIS_META_ART_POSTER,
		&again, &error));
	g_assert_cmpstr(again, ==, hash);
	g_assert_cmpuint(axis_test_plex_count(fx->images, FRONT), ==, 1);
	transcript = axis_test_plex_transcript(fx->site);
	g_assert_null(strstr(transcript, CONTACT));
	g_assert_null(strstr(transcript, "Authorization"));
	g_assert_null(strstr(transcript, "Cookie"));
}

/* Spec (metadata): A redirect to another host.  Not followed; no cover. */
static void
test_cover_other_host(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *elsewhere = NULL;
	g_autofree gchar *hash = NULL;
	g_autoptr(GBytes) png = axis_test_meta_png();
	g_autoptr(GError) error = NULL;

	if (!cover_setup(fx))
		return;
	elsewhere = site_path(fx, "localhost", "/view/front.png");
	axis_test_plex_route(fx->images, FRONT, -1, AXIS_TEST_PLEX_REDIRECT, 302, elsewhere, 0);
	axis_test_plex_route_full(fx->site, "/view/front.png", 200, "image/png", png, NULL);
	g_assert_false(axis_meta_artwork_fetch(fx->meta, AXIS_META_MUSICBRAINZ_NAME, "/release/" C1, AXIS_META_ART_POSTER,
		&hash, &error));
	g_assert_nonnull(error);
	g_assert_null(hash);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->site), ==, 0);
	g_assert_cmpint(stored_covers(fx), ==, 0);
}

/* Spec (metadata): A third redirect.  Not followed; no cover. */
static void
test_cover_third_redirect(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *one = NULL;
	g_autofree gchar *two = NULL;
	g_autofree gchar *three = NULL;
	g_autofree gchar *hash = NULL;
	g_autoptr(GBytes) png = axis_test_meta_png();
	g_autoptr(GError) error = NULL;

	if (!cover_setup(fx))
		return;
	one = site_path(fx, "127.0.0.1", "/one");
	two = site_path(fx, "127.0.0.1", "/two");
	three = site_path(fx, "127.0.0.1", "/three");
	axis_test_plex_route(fx->images, FRONT, -1, AXIS_TEST_PLEX_REDIRECT, 302, one, 0);
	axis_test_plex_route(fx->site, "/one", -1, AXIS_TEST_PLEX_REDIRECT, 302, two, 0);
	axis_test_plex_route(fx->site, "/two", -1, AXIS_TEST_PLEX_REDIRECT, 302, three, 0);
	axis_test_plex_route_full(fx->site, "/three", 200, "image/png", png, NULL);
	g_assert_false(axis_meta_artwork_fetch(fx->meta, AXIS_META_MUSICBRAINZ_NAME, "/release/" C1, AXIS_META_ART_POSTER,
		&hash, &error));
	g_assert_nonnull(error);
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/two"), ==, 1);
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/three"), ==, 0);
	g_assert_cmpint(stored_covers(fx), ==, 0);
}

/* Spec (metadata): Not an image.  What a cover's address gives is a page,
 * or more than 4 MiB: not stored. */
static void
test_cover_not_an_image(Fixture *fx, gconstpointer data)
{
	static const gchar page[] = "<html><body>A made-up page.</body></html>";
	g_autoptr(GBytes) html = g_bytes_new_static(page, strlen(page));
	g_autoptr(GBytes) huge = axis_test_meta_jpeg(1200, 1200, 4 * 1024 * 1024 + 1);
	g_autofree gchar *view = NULL;
	g_autofree gchar *big = NULL;
	g_autofree gchar *hash = NULL;
	g_autoptr(GError) error = NULL;

	if (!cover_setup(fx))
		return;
	view = site_path(fx, "127.0.0.1", "/view/front.png");
	big = site_path(fx, "127.0.0.1", "/view/front.jpg");
	axis_test_plex_route(fx->images, FRONT, -1, AXIS_TEST_PLEX_REDIRECT, 302, view, 0);
	axis_test_plex_route_full(fx->site, "/view/front.png", 200, "image/png", html, NULL);
	axis_test_plex_route(fx->images, "/release/" C1 "/front-1200", -1, AXIS_TEST_PLEX_REDIRECT, 302, big, 0);
	axis_test_plex_route_full(fx->site, "/view/front.jpg", 200, "image/jpeg", huge, NULL);

	g_assert_false(axis_meta_artwork_fetch(fx->meta, AXIS_META_MUSICBRAINZ_NAME, "/release/" C1, AXIS_META_ART_POSTER,
		&hash, &error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_REFUSED);
	g_clear_error(&error);
	g_assert_false(axis_meta_artwork_fetch(fx->meta, AXIS_META_MUSICBRAINZ_NAME, "/release/" C1,
		AXIS_META_ART_BACKDROP, &hash, &error));
	g_assert_nonnull(error);
	g_clear_error(&error);
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/view/front.png"), ==, 1);
	g_assert_cmpint(stored_covers(fx), ==, 0);
}

/* The stand-in's TLS server leaks the error of a failed handshake in
 * libsoup 3.6 (see tests/test-http.c): the library's, not Axis's. */
const char *
__lsan_default_suppressions(void);

const char *
__lsan_default_suppressions(void)
{
	return "leak:libgiognutls.so\n"
	       "leak:drain_after_disconnect\n";
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/meta/musicbrainz/parse/artists", test_parse_artists);
	g_test_add_func("/meta/musicbrainz/parse/groups", test_parse_groups);
	g_test_add_func("/meta/musicbrainz/parse/release", test_parse_release);
	g_test_add_func("/meta/musicbrainz/parse/other-shape", test_parse_other_shape);
	g_test_add_func("/meta/musicbrainz/dates", test_dates);
	g_test_add_func("/meta/musicbrainz/query-words", test_query_words);
	g_test_add_func("/meta/musicbrainz/reference-standard", test_reference_standard);
	g_test_add_func("/meta/musicbrainz/reference-not-video", test_reference_not_video);
	g_test_add_func("/meta/musicbrainz/declaration", test_declaration);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/artist-release-groups", Fixture, NULL, test_artist_release_groups);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/group-releases", Fixture, NULL, test_group_releases);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/merged-id", Fixture, NULL, test_merged_id);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/burst", Fixture, REAL_RATE, test_burst);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/without-contact", Fixture, REAL_RATE, test_without_contact);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/retry-after", Fixture, NULL, test_retry_after);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/query-escaped", Fixture, NULL, test_query_escaped);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/other-shape", Fixture, NULL, test_other_shape);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/too-large", Fixture, NULL, test_too_large);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/three-unreadable", Fixture, NULL, test_three_unreadable);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/switched-off", Fixture, NULL, test_switched_off);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/provider-rules", Fixture, NULL, test_provider_rules);
	AXIS_TEST_ADD_DB_CASE("/meta/coverart/two-redirects", Fixture, NULL, test_cover_two_redirects);
	AXIS_TEST_ADD_DB_CASE("/meta/coverart/other-host", Fixture, NULL, test_cover_other_host);
	AXIS_TEST_ADD_DB_CASE("/meta/coverart/third-redirect", Fixture, NULL, test_cover_third_redirect);
	AXIS_TEST_ADD_DB_CASE("/meta/coverart/not-an-image", Fixture, NULL, test_cover_not_an_image);
	return g_test_run();
}
