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
#include "meta/axis-meta-private.h"
#include "probe/axis-probe-json.h"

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
#define C6 "c1000000-0000-4000-8000-000000000006"	/* bootlegs of Copperfen Nights, made here */
#define C7 "c1000000-0000-4000-8000-000000000007"
#define C8 "c1000000-0000-4000-8000-000000000008"	/* a release of two tracks, made here */
#define A8 "a1000000-0000-4000-8000-000000000008"	/* artists merged into others, made here */
#define A9 "a1000000-0000-4000-8000-000000000009"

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

/* The shape the real MusicBrainz answered a search of artists with (task
 * 1.6's session of 2026-12-25), its values made up: every artist is read,
 * none left out, its score a number, a disambiguation it has not none, and
 * the members Axis does not read (areas, aliases, tags) no reason to leave
 * one out. */
static void
test_parse_recorded_artists(void)
{
	gsize length = 0;
	g_autofree gchar *text = read_fixture("recorded/artist-search.json", &length);
	g_autoptr(GPtrArray) artists = NULL;
	g_autoptr(GError) error = NULL;
	AxisMetaMusicbrainzPage page;
	const AxisMetaMusicArtist *first;
	const AxisMetaMusicArtist *last;

	axis_meta_musicbrainz_page_init(&page);
	ASSERT_OK(axis_meta_musicbrainz_parse_artists(text, length, &artists, &page, &error));
	g_assert_cmpuint(artists->len, ==, 3);
	g_assert_cmpint(page.count, ==, 3);
	g_assert_cmpint(page.offset, ==, 0);
	g_assert_cmpuint(page.listed, ==, 3);
	g_assert_cmpuint(page.left_out, ==, 0);
	g_assert_null(page.why);
	first = g_ptr_array_index(artists, 0);
	last = g_ptr_array_index(artists, 2);
	g_assert_cmpstr(first->name, ==, "Bo Sample");
	g_assert_cmpstr(first->type, ==, "person");
	g_assert_cmpstr(first->country, ==, "GB");
	g_assert_cmpint(first->score, ==, 100);
	g_assert_null(first->disambiguation);
	g_assert_cmpstr(last->type, ==, "group");
	g_assert_null(last->country);
	g_assert_cmpint(last->score, ==, 79);
	axis_meta_musicbrainz_page_clear(&page);
}

/* The ids of the recorded shapes (recorded/README.md). */
#define RA1 "a7000000-0000-4000-8000-000000000011"
#define RA2 "a7000000-0000-4000-8000-000000000012"
#define RB1 "b7000000-0000-4000-8000-000000000001"
#define RC1 "c7000000-0000-4000-8000-000000000001"
#define RC2 "c7000000-0000-4000-8000-000000000002"

/* The look-up of an artist as the real service answered it (the session of
 * 2026-12-25, its values made up), asked with inc=aliases (A42): an empty
 * disambiguation is none, and the members Axis does not read (aliases with
 * "begin", "end" and "ended", areas, life-span, ipis) leave it whole. */
static void
test_parse_recorded_artist(void)
{
	gsize length = 0;
	g_autofree gchar *text = read_fixture("recorded/artist.json", &length);
	g_autoptr(AxisMetaMusicArtist) artist = NULL;
	g_autoptr(GError) error = NULL;

	ASSERT_OK(axis_meta_musicbrainz_parse_artist(text, length, &artist, &error));
	g_assert_cmpstr(artist->mbid, ==, RA1);
	g_assert_cmpstr(artist->name, ==, "The Saltmere Lights");
	g_assert_cmpstr(artist->sort_name, ==, "Saltmere Lights, The");
	g_assert_cmpstr(artist->type, ==, "group");
	g_assert_cmpstr(artist->country, ==, "GB");
	g_assert_null(artist->disambiguation);
	g_assert_true(artist->detail);
}

/* A browse of an artist's release groups as the real service answered it,
 * asked with no type (A2) and inc=artist-credits: the count and the offset
 * by the names of A3; a group with no type and an empty first release date,
 * which the real browse gave, is read with neither, not left out; a group
 * whose credit names the browsed artist second is listed under it (A4). */
static void
test_parse_recorded_groups(void)
{
	gsize length = 0;
	g_autofree gchar *text = read_fixture("recorded/groups-browse.json", &length);
	g_autoptr(GPtrArray) titles = NULL;
	g_autoptr(GError) error = NULL;
	AxisMetaMusicbrainzPage page;
	const AxisMetaTitle *album;
	const AxisMetaMusicCredit *credit;
	guint i;

	axis_meta_musicbrainz_page_init(&page);
	ASSERT_OK(axis_meta_musicbrainz_parse_groups(text, length, TRUE, &titles, &page, &error));
	g_assert_cmpint(page.count, ==, 7);
	g_assert_cmpint(page.offset, ==, 0);
	g_assert_cmpuint(page.listed, ==, 4);
	g_assert_cmpuint(page.left_out, ==, 0);
	g_assert_null(page.why);
	g_assert_cmpuint(titles->len, ==, 4);
	for (i = 0; i < titles->len; i++)
		g_assert_true(axis_meta_title_check(g_ptr_array_index(titles, i), AXIS_META_MUSICBRAINZ_NAME, NULL));
	album = g_ptr_array_index(titles, 0);
	g_assert_cmpstr(album->provider_id, ==, RB1);
	g_assert_cmpstr(album->album->primary_type, ==, "album");
	g_assert_null(album->album->disambiguation);
	/* The browsed artist second in a credit of two. */
	album = g_ptr_array_index(titles, 1);
	g_assert_cmpstr(album->album->primary_type, ==, "single");
	g_assert_cmpuint(album->album->secondary_types->len, ==, 1);
	g_assert_cmpuint(album->album->credits->len, ==, 2);
	credit = g_ptr_array_index(album->album->credits, 0);
	g_assert_cmpstr(credit->artist_mbid, ==, RA2);
	g_assert_cmpstr(credit->join, ==, " vs. ");
	credit = g_ptr_array_index(album->album->credits, 1);
	g_assert_cmpstr(credit->artist_mbid, ==, RA1);
	g_assert_cmpint(album->album->precision, ==, AXIS_META_DATE_MONTH);
	/* No type, and no date: neither, and the group kept. */
	album = g_ptr_array_index(titles, 2);
	g_assert_null(album->album->primary_type);
	g_assert_null(album->release_date);
	g_assert_cmpint(album->album->precision, ==, AXIS_META_DATE_UNKNOWN);
	g_assert_cmpstr(album->album->disambiguation, ==, "made-up note");
	album = g_ptr_array_index(titles, 3);
	g_assert_cmpuint(album->album->secondary_types->len, ==, 2);
	g_assert_cmpint(album->album->precision, ==, AXIS_META_DATE_YEAR);
	axis_meta_musicbrainz_page_clear(&page);
}

/* A page of a browse of a group's releases as the real service answered
 * it, with recordings, media, credits and labels: fewer releases than the
 * count and fewer than asked for (the real page held 31 of 39 at a limit of
 * 100, the tracks it lists being capped), so that the next offset is the
 * releases given; an empty barcode and a medium's empty title are none; a
 * vinyl's track numbers as printed; a track's title and length its own,
 * not its recording's; a release with no country and an event with no
 * area. */
static void
test_parse_recorded_releases(void)
{
	gsize length = 0;
	g_autofree gchar *text = read_fixture("recorded/releases-browse.json", &length);
	g_autoptr(GPtrArray) releases = NULL;
	g_autoptr(GError) error = NULL;
	AxisMetaMusicbrainzPage page;
	const AxisMetaMusicRelease *release;
	const AxisMetaMusicMedium *medium;
	const AxisMetaMusicTrack *track;

	axis_meta_musicbrainz_page_init(&page);
	ASSERT_OK(axis_meta_musicbrainz_parse_releases(text, length, &releases, &page, &error));
	g_assert_cmpint(page.count, ==, 3);
	g_assert_cmpint(page.offset, ==, 0);
	g_assert_cmpuint(page.listed, ==, 2);
	g_assert_cmpuint(page.left_out, ==, 0);
	g_assert_cmpuint(releases->len, ==, 2);
	release = g_ptr_array_index(releases, 0);
	g_assert_true(axis_meta_music_release_check(release, NULL));
	g_assert_cmpstr(release->mbid, ==, RC1);
	g_assert_cmpstr(release->status, ==, "official");
	g_assert_cmpstr(release->country, ==, "GB");
	g_assert_null(release->barcode);
	g_assert_null(release->disambiguation);
	g_assert_cmpstr(release->label, ==, "Example Records");
	g_assert_cmpstr(release->catalogue, ==, "EXR-001");
	g_assert_true(release->has_front);
	g_assert_true(axis_meta_music_release_audio_only(release));
	medium = g_ptr_array_index(release->media, 0);
	g_assert_cmpstr(medium->format, ==, "CD");
	g_assert_null(medium->name);
	g_assert_cmpint(medium->track_count, ==, 3);
	track = g_ptr_array_index(medium->tracks, 0);
	g_assert_cmpstr(track->number, ==, "1");
	g_assert_cmpint(track->length_ms, ==, 242000);
	g_assert_cmpint(track->recording_length_ms, ==, 241000);
	release = g_ptr_array_index(releases, 1);
	g_assert_true(axis_meta_music_release_check(release, NULL));
	g_assert_cmpstr(release->mbid, ==, RC2);
	g_assert_null(release->country);
	g_assert_null(release->barcode);
	g_assert_false(release->has_front);
	medium = g_ptr_array_index(release->media, 0);
	g_assert_cmpstr(medium->format, ==, "12\" Vinyl");
	track = g_ptr_array_index(medium->tracks, 2);
	g_assert_cmpint(track->position, ==, 3);
	g_assert_cmpstr(track->number, ==, "B1");
	g_assert_cmpstr(track->title, ==, "Saltmere Road (edit)");
	g_assert_cmpstr(track->recording_title, ==, "Saltmere Road");
	axis_meta_musicbrainz_page_clear(&page);
}

/* The look-up of one release as the real service answered it, with its
 * release group and each recording's ISRCs (two or three in the real
 * answer). */
static void
test_parse_recorded_release(void)
{
	gsize length = 0;
	g_autofree gchar *text = read_fixture("recorded/release.json", &length);
	g_autoptr(AxisMetaMusicRelease) release = NULL;
	g_autoptr(AxisMetaTitle) group = NULL;
	g_autoptr(GError) error = NULL;
	const AxisMetaMusicTrack *track;

	ASSERT_OK(axis_meta_musicbrainz_parse_release(text, length, &release, &group, &error));
	g_assert_true(axis_meta_music_release_check(release, NULL));
	g_assert_cmpstr(release->mbid, ==, RC1);
	g_assert_cmpstr(release->group_mbid, ==, RB1);
	track = g_ptr_array_index(((const AxisMetaMusicMedium *)g_ptr_array_index(release->media, 0))->tracks, 1);
	g_assert_cmpuint(track->isrcs->len, ==, 2);
	g_assert_cmpstr(g_ptr_array_index(track->isrcs, 1), ==, "XX0000001002");
	g_assert_nonnull(group);
	g_assert_cmpstr(group->provider_id, ==, RB1);
	g_assert_cmpstr(group->album->primary_type, ==, "album");
	g_assert_true(axis_meta_title_check(group, AXIS_META_MUSICBRAINZ_NAME, NULL));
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

/* A page of @n made-up entries of @list, from the @first: artists,
 * release groups, releases or recordings, each of the shape Axis reads. */
static gchar *
made_up_page(
	const gchar *list,
	guint        first,
	guint        n,
	gint64       count
){
	GString *json = g_string_new("{");
	guint i;

	if (count >= 0)
		g_string_append_printf(json, "\"count\": %" G_GINT64_FORMAT ", \"release-count\": %" G_GINT64_FORMAT ","
			" \"release-group-count\": %" G_GINT64_FORMAT ", \"release-offset\": %u, ", count, count, count, first - 1);
	g_string_append_printf(json, "\"%s\": [", list);
	for (i = first; i < first + n; i++) {
		if (i > first)
			g_string_append(json, ", ");
		if (strcmp(list, "artists") == 0)
			g_string_append_printf(json, "{\"id\": \"a2000000-0000-4000-8000-%012u\", \"name\": \"Made-up Artist %u\","
				" \"score\": 90}", i, i);
		else if (strcmp(list, "release-groups") == 0)
			g_string_append_printf(json, "{\"id\": \"b2000000-0000-4000-8000-%012u\", \"title\": \"Made-up Album %u\"}",
				i, i);
		else if (strcmp(list, "releases") == 0)
			g_string_append_printf(json, "{\"id\": \"c2000000-0000-4000-8000-%012u\", \"title\": \"Copperfen Nights\","
				" \"media\": []}", i);
		else
			g_string_append_printf(json, "{\"id\": \"e2000000-0000-4000-8000-%012u\", \"title\": \"Made-up Song %u\","
				" \"score\": 90}", i, i);
	}
	g_string_append(json, "]}");
	return g_string_free(json, FALSE);
}

/* A page that lists more than Axis keeps of one: the rest is left out, with
 * the reason, so that what the page kept and left out is what it listed,
 * and the page is not read as whole. */
static void
test_parse_past_the_cap(void)
{
	g_autofree gchar *artists_text = made_up_page("artists", 1, 60, 60);
	g_autofree gchar *groups_text = made_up_page("release-groups", 1, AXIS_META_MUSIC_MAX_GROUPS + 3, -1);
	g_autofree gchar *releases_text = made_up_page("releases", 1, AXIS_META_MUSIC_MAX_RELEASES + 1, -1);
	g_autofree gchar *recordings_text = made_up_page("recordings", 1, 60, 60);
	g_autoptr(GPtrArray) items = NULL;
	g_autoptr(GError) error = NULL;
	AxisMetaMusicbrainzPage page;

	axis_meta_musicbrainz_page_init(&page);
	ASSERT_OK(axis_meta_musicbrainz_parse_artists(artists_text, strlen(artists_text), &items, &page, &error));
	g_assert_cmpuint(items->len, ==, 50);
	g_assert_cmpuint(page.listed, ==, 60);
	g_assert_cmpuint(page.left_out, ==, 10);
	g_assert_cmpuint(items->len + page.left_out, ==, page.listed);
	g_assert_nonnull(strstr(page.why, "at most 50 artists"));
	axis_meta_musicbrainz_page_clear(&page);
	g_clear_pointer(&items, g_ptr_array_unref);

	axis_meta_musicbrainz_page_init(&page);
	ASSERT_OK(axis_meta_musicbrainz_parse_groups(groups_text, strlen(groups_text), TRUE, &items, &page, &error));
	g_assert_cmpuint(items->len, ==, AXIS_META_MUSIC_MAX_GROUPS);
	g_assert_cmpuint(page.left_out, ==, 3);
	g_assert_cmpuint(items->len + page.left_out, ==, page.listed);
	g_assert_nonnull(page.why);
	axis_meta_musicbrainz_page_clear(&page);
	g_clear_pointer(&items, g_ptr_array_unref);

	axis_meta_musicbrainz_page_init(&page);
	ASSERT_OK(axis_meta_musicbrainz_parse_releases(releases_text, strlen(releases_text), &items, &page, &error));
	g_assert_cmpuint(items->len, ==, AXIS_META_MUSIC_MAX_RELEASES);
	g_assert_cmpuint(page.left_out, ==, 1);
	g_assert_cmpuint(items->len + page.left_out, ==, page.listed);
	g_assert_nonnull(page.why);
	axis_meta_musicbrainz_page_clear(&page);
	g_clear_pointer(&items, g_ptr_array_unref);

	axis_meta_musicbrainz_page_init(&page);
	ASSERT_OK(axis_meta_musicbrainz_parse_recordings(recordings_text, strlen(recordings_text), &items, &page, &error));
	g_assert_cmpuint(items->len, ==, 50);
	g_assert_cmpuint(page.left_out, ==, 10);
	g_assert_cmpuint(items->len + page.left_out, ==, page.listed);
	axis_meta_musicbrainz_page_clear(&page);

	/* An entry of another shape among them counts once, not twice. */
	{
		g_autoptr(GString) mixed = g_string_new(artists_text);
		g_autoptr(GPtrArray) artists = NULL;

		g_string_replace(mixed, "\"id\": \"a2000000-0000-4000-8000-000000000003\"", "\"id\": \"three\"", 1);
		axis_meta_musicbrainz_page_init(&page);
		ASSERT_OK(axis_meta_musicbrainz_parse_artists(mixed->str, mixed->len, &artists, &page, &error));
		g_assert_cmpuint(artists->len, ==, 50);
		g_assert_cmpuint(page.left_out, ==, 10);
		g_assert_cmpuint(artists->len + page.left_out, ==, page.listed);
		/* The first reason is the entry's own. */
		g_assert_nonnull(strstr(page.why, "\"three\""));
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

	/* What a tag writes with signs, in a phrase: each sign escaped, and the
	 * ellipsis as it is. */
	{
		g_autofree gchar *signs = axis_meta_musicbrainz_query("releasegroup", "Lamp // Dust: Pt. 1...", "Hall & Smith");
		g_autofree gchar *ellipsis = axis_meta_musicbrainz_query("releasegroup", "In Search Of\342\200\246", NULL);

		g_assert_cmpstr(signs, ==, "releasegroup:\"Lamp \\/\\/ Dust\\: Pt. 1...\" AND artist:\"Hall \\& Smith\"");
		g_assert_cmpstr(ellipsis, ==, "releasegroup:\"In Search Of\342\200\246\"");
	}

	/* The words in any order: one or several of each, in lower case, never
	 * cut in two, and at most 200 bytes. */
	{
		static const gchar *const albums[] = { "Harbour NOT", "a:b c", NULL };
		static const gchar *const artists[] = { "bo sample", NULL };
		static const gchar *const none[] = { " ", NULL };
		const gchar *longs[] = { long_text->str, "short", NULL };
		g_autoptr(GString) words = g_string_new("first");
		const gchar *many[] = { NULL, "second", NULL };
		g_autofree gchar *two = axis_meta_musicbrainz_words_query("releasegroup", albums, artists);
		g_autofree gchar *cut = NULL;
		g_autofree gchar *long_one = axis_meta_musicbrainz_words_query("releasegroup", longs, longs);

		g_assert_cmpstr(two, ==, "releasegroup:((harbour AND not) OR (a\\:b AND c)) AND artist:(bo AND sample)");
		/* (An abbreviation with its full stops is a phrase.) */
		{
			static const gchar *const stops[] = { "q.u.i.l. band", NULL };
			g_autofree gchar *phrase = axis_meta_musicbrainz_words_query("releasegroup", artists, stops);

			g_assert_cmpstr(phrase, ==, "releasegroup:(bo AND sample) AND artist:(\"q.u.i.l.\" AND band)");
		}
		g_assert_null(axis_meta_musicbrainz_words_query("releasegroup", none, artists));
		g_assert_null(axis_meta_musicbrainz_words_query("releasegroup", albums, none));
		g_assert_nonnull(long_one);
		g_assert_cmpuint(strlen(long_one), <=, AXIS_META_MUSIC_QUERY_MAX_BYTES);
		for (i = 0; i < 60; i++)
			g_string_append(words, " example");
		many[0] = words->str;
		cut = axis_meta_musicbrainz_words_query("releasegroup", many, artists);
		g_assert_cmpuint(strlen(cut), <=, AXIS_META_MUSIC_QUERY_MAX_BYTES);
		g_assert_true(g_str_has_prefix(cut, "releasegroup:(first AND example AND "));
		g_assert_true(g_str_has_suffix(cut, " AND example) AND artist:(bo AND sample)"));
	}

	/* Any of the words, among the albums of one artist by its id. */
	{
		const gchar *mbid = "a1000000-0000-4000-8000-000000000001";
		g_autofree gchar *any = axis_meta_musicbrainz_artist_words_query("releasegroup", "All harbour OR l.a. x:y", mbid);
		g_autofree gchar *cut = axis_meta_musicbrainz_artist_words_query("releasegroup", long_text->str, mbid);

		g_assert_cmpstr(any, ==, "releasegroup:(all OR harbour OR or OR \"l.a.\" OR x\\:y) AND "
			"arid:a1000000-0000-4000-8000-000000000001");
		g_assert_null(axis_meta_musicbrainz_artist_words_query("releasegroup", " ", mbid));
		g_assert_nonnull(cut);
		g_assert_cmpuint(strlen(cut), <=, AXIS_META_MUSIC_QUERY_MAX_BYTES);
		g_assert_true(g_str_has_suffix(cut, ") AND arid:a1000000-0000-4000-8000-000000000001"));
	}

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

/* The provider's table: albums only, one request every 1.25 seconds at most, the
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
	/* One request every 1.25 seconds, under MusicBrainz's one a second. */
	g_assert_cmpfloat(info->default_rate, ==, 0.8);
	g_assert_cmpfloat(info->max_rate, ==, 0.8);
	g_assert_cmpfloat(info->max_rate, <, 1.0);
	g_assert_cmpstr(info->contact_setting, ==, "music.contact");
	g_assert_cmpstr(info->contact_default, ==, REPOSITORY);
	g_assert_true(info->contact_spaced);
	g_assert_cmpuint(info->max_answer_bytes, ==, 4 * 1000 * 1000);
	g_assert_true(info->contact_web);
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
	AxisTestSlowWay        *relay;	/* HANDSHAKES: the slow way to @api */
	gchar                *api_origin;
	gchar                *image_origin;
	/* What the stand-in answers next (atomic). */
	gint                  busy;		/* 503s with Retry-After: 5 */
	gint                  busy_bare;	/* 503s without Retry-After */
	gint                  unreadable;	/* answers that cannot be read */
	gint                  oversize;		/* an answer of this many bytes */
	gint                  merged;		/* B9 was merged into B1 */
	GMutex                lock;
	GQueue                queued;		/* (lock) Queued answers, first asked first */
	/* B1's releases are held until the gate opens. */
	gboolean              gated;		/* (lock) */
	gint                  gate_waiting;	/* atomic: requests held */
	GCond                 gate;		/* (lock) */
} Fixture;

/* An answer the stand-in gives to the next request for @path, before any
 * other. */
typedef struct
{
	gchar  *path;
	guint   status;
	gchar  *retry_after;	/* (nullable) */
	gchar  *zone;		/* (nullable) its X-RateLimit-Zone, with @retry_after */
	gchar  *body;
} Queued;

static void
queued_free(gpointer data)
{
	Queued *queued = data;

	g_free(queued->path);
	g_free(queued->retry_after);
	g_free(queued->zone);
	g_free(queued->body);
	g_free(queued);
}

/* @body (taken) is the answer to the next request for @path. */
static void
queue_refusal(
	Fixture     *fx,
	const gchar *path,
	guint        status,
	const gchar *retry_after,
	const gchar *zone,
	gchar       *body
){
	Queued *queued = g_new0(Queued, 1);

	queued->path = g_strdup(path);
	queued->status = status;
	queued->retry_after = g_strdup(retry_after);
	queued->zone = g_strdup(zone);
	queued->body = body;
	g_mutex_lock(&fx->lock);
	g_queue_push_tail(&fx->queued, queued);
	g_mutex_unlock(&fx->lock);
}

static void
queue_answer(
	Fixture     *fx,
	const gchar *path,
	guint        status,
	const gchar *retry_after,
	gchar       *body
){
	queue_refusal(fx, path, status, retry_after, NULL, body);
}

/* The real pace (one request every 1.25 seconds), for the tests of it. */
#define REAL_RATE GINT_TO_POINTER(1)
/* MusicBrainz over TLS, five requests a second with no burst, its first
 * handshake done after 1.2 seconds and any later one after 0.8. */
#define HANDSHAKES GINT_TO_POINTER(2)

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

	/* Held, while the gate is shut. */
	if (strcmp(path, "/ws/2/release") == 0 && strstr(query, "release-group=" B1) != NULL) {
		g_mutex_lock(&fx->lock);
		if (fx->gated) {
			g_atomic_int_inc(&fx->gate_waiting);
			while (fx->gated)
				g_cond_wait(&fx->gate, &fx->lock);
		}
		g_mutex_unlock(&fx->lock);
	}
	/* The 503 of the real service's shape (recorded/), with Retry-After or
	 * without it. */
	/* An answer queued for the path. */
	{
		Queued *queued = NULL;
		GList *link;

		g_mutex_lock(&fx->lock);
		for (link = fx->queued.head; link != NULL; link = link->next) {
			if (strcmp(((Queued *)link->data)->path, path) == 0) {
				queued = link->data;
				g_queue_delete_link(&fx->queued, link);
				break;
			}
		}
		g_mutex_unlock(&fx->lock);
		if (queued != NULL) {
			gsize length = strlen(queued->body);

			answer_text(answer, queued->status, g_steal_pointer(&queued->body), length);
			if (queued->retry_after != NULL) {
				answer->headers = g_new0(gchar *, 5);
				answer->headers[0] = g_strdup("Retry-After");
				answer->headers[1] = g_strdup(queued->retry_after);
				if (queued->zone != NULL) {
					answer->headers[2] = g_strdup("X-RateLimit-Zone");
					answer->headers[3] = g_strdup(queued->zone);
				}
			}
			queued_free(queued);
			return;
		}
	}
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
	g_mutex_init(&fx->lock);
	g_cond_init(&fx->gate);
	g_queue_init(&fx->queued);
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

	if (data == HANDSHAKES) {
		g_autofree gchar *anchors = g_canonicalize_filename("tests/fixtures/compat/tls/cert.pem", NULL);

		fx->api = axis_test_plex_new_tls("tests/fixtures/compat/tls/cert.pem", "tests/fixtures/compat/tls/key.pem");
		g_assert_nonnull(fx->api);
		fx->anchors = g_tls_file_database_new(anchors, &error);
		g_assert_no_error(error);
		axis_http_set_offsite_testing(TRUE, fx->anchors);
		fx->relay = axis_test_slow_way_new(axis_test_plex_port(fx->api), 1200, 800);
		fx->api_origin = g_strdup_printf("https://127.0.0.1:%u", axis_test_slow_way_port(fx->relay));
	} else {
		fx->api = axis_test_plex_new();
		fx->api_origin = axis_test_plex_base(fx->api);
	}
	fx->images = axis_test_plex_new();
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
	if (data == HANDSHAKES) {
		fx->info.default_rate = 5.0;
		fx->info.max_rate = 5.0;
		fx->info.burst = 1;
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
	axis_test_slow_way_free(fx->relay);
	axis_test_plex_free(fx->api);
	axis_test_plex_free(fx->images);
	axis_test_plex_free(fx->site);
	g_queue_clear_full(&fx->queued, queued_free);
	g_mutex_clear(&fx->lock);
	g_cond_clear(&fx->gate);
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

		ASSERT_OK(axis_meta_music_fetch_release(fx->meta, C1, TRUE, NULL, &title_id, NULL, &error));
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

/*
 * Review of pull request 190, finding 4: one fetch of an album's releases
 * at a time.  A second, asked while the first is under way, waits for it
 * and shares its outcome, asking nothing itself; one whose cancellable is
 * cancelled stops waiting; and no list of the album is stored between
 * another's groups.
 */
typedef struct
{
	Fixture      *fx;
	gint64        title;
	GCancellable *cancellable;
	gboolean      ok;
	GError       *error;
} ReleasesAsk;

static gpointer
releases_ask(gpointer data)
{
	ReleasesAsk *ask = data;
	AxisMetaMusicRead read;

	memset(&read, 0, sizeof(read));
	ask->ok = axis_meta_music_fetch_releases(ask->fx->meta, ask->title, FALSE, ask->cancellable, &read, &ask->error);
	if (ask->ok)
		g_assert_true(read.whole);
	axis_meta_music_read_clear(&read);
	return NULL;
}

static void
wait_for(
	gboolean   (*done)(gpointer data),
	gpointer     data
){
	gint64 deadline = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;

	while (!done(data)) {
		if (g_get_monotonic_time() > deadline)
			g_error("waited 10 s in vain");
		g_usleep(5 * 1000);
	}
}

static gboolean
one_held(gpointer data)
{
	return g_atomic_int_get(&((Fixture *)data)->gate_waiting) == 1;
}

static gboolean
one_waits(gpointer data)
{
	ReleasesAsk *ask = data;

	return axis_meta_music_release_waiters(ask->fx->meta, ask->title) == 1;
}

static void
test_one_fetch_an_album(Fixture *fx, gconstpointer data)
{
	g_autoptr(GCancellable) cancel = g_cancellable_new();
	ReleasesAsk first;
	ReleasesAsk quitter;
	ReleasesAsk second;
	GThread *threads[3];
	gint64 title = add_album(fx, B1);
	guint before = requests_with(fx, "GET /ws/2/release?");

	memset(&first, 0, sizeof(first));
	first.fx = fx;
	first.title = title;
	quitter = first;
	quitter.cancellable = cancel;
	second = first;

	g_mutex_lock(&fx->lock);
	fx->gated = TRUE;
	g_mutex_unlock(&fx->lock);
	threads[0] = g_thread_new("first", releases_ask, &first);
	wait_for(one_held, fx);
	/* One that gives up: its wait ends, the first's fetch goes on. */
	threads[1] = g_thread_new("quitter", releases_ask, &quitter);
	wait_for(one_waits, &quitter);
	g_cancellable_cancel(cancel);
	g_thread_join(threads[1]);
	g_assert_false(quitter.ok);
	g_assert_error(quitter.error, AXIS_META_ERROR, AXIS_META_ERROR_CANCELLED);
	g_clear_error(&quitter.error);
	/* One that waits, and shares the first's outcome. */
	threads[2] = g_thread_new("second", releases_ask, &second);
	wait_for(one_waits, &second);
	g_mutex_lock(&fx->lock);
	fx->gated = FALSE;
	g_cond_broadcast(&fx->gate);
	g_mutex_unlock(&fx->lock);
	g_thread_join(threads[0]);
	g_thread_join(threads[2]);
	g_assert_no_error(first.error);
	g_assert_no_error(second.error);
	g_assert_true(first.ok);
	g_assert_true(second.ok);
	/* One request of the releases, not one each. */
	g_assert_cmpuint(requests_with(fx, "GET /ws/2/release?"), ==, before + 1);
	g_assert_cmpuint(axis_meta_music_release_waiters(fx->meta, title), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_release WHERE NOT gone"), ==, 3);
	/* Over: the next fetch asks again. */
	(void)releases_ask(&second);
	g_assert_no_error(second.error);
	g_assert_cmpuint(requests_with(fx, "GET /ws/2/release?"), ==, before + 2);
}

/* Spec (metadata): A burst of look-ups.  Ten asked within a second are
 * sent one every 1.25 seconds; a person's, asked while the background's
 * wait, goes next, at the next free turn. */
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

		/* 1.25 seconds apart, less the scheduler's slack: never under
		 * MusicBrainz's one a second. */
		if (gap < 1150 * 1000)
			g_error("requests %u and %u were %" G_GINT64_FORMAT " ms apart", i - 1, i, gap / 1000);
	}
	for (i = 0; i < requests->len; i++) {
		if (g_str_has_prefix(g_ptr_array_index(requests, i), "GET /ws/2/artist?"))
			person = i;
	}
	/* Asked at 1.5 s, while seven waited: sent at the next turn (2.5 s),
	 * third. */
	g_assert_cmpuint(person, ==, 2);
	g_assert_cmpint(g_array_index(times, gint64, person) - asks[G_N_ELEMENTS(asks) - 1].asked_us, <, 1300 * 1000);
}

/* Spec (metadata): Without a contact.  The User-Agent names Axis, its
 * version and the project's address; with music.contact set, that contact.
 * Either way the pace stays one request every 1.25 seconds, whatever the
 * setting. */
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
	g_assert_cmpfloat(status.limit.rate, ==, AXIS_META_MUSICBRAINZ_RATE);
	axis_meta_provider_status_clear(&status);

	g_assert_true(axis_settings_set(fx->settings, "music.contact", CONTACT, &error));
	g_assert_no_error(error);
	ASSERT_OK(axis_meta_music_fetch_artist(fx->meta, A1, TRUE, NULL, &id, &error));
	g_free(agent);
	agent = axis_test_plex_last_header(fx->api, "/ws/2/artist/" A1, "User-Agent");
	g_assert_cmpstr(agent, ==, "Axis/" AXIS_VERSION " ( " CONTACT " )");
	axis_meta_provider_status(fx->meta, 0, &status);
	g_assert_cmpfloat(status.limit.rate, ==, AXIS_META_MUSICBRAINZ_RATE);
	axis_meta_provider_status_clear(&status);

	/* No faster for a setting.  (The setting's own maximum is the table's,
	 * which the metadata layer makes once a process for a set of providers:
	 * here the first fixture's, so the limit is checked where it is applied.) */
	(void)axis_settings_set(fx->settings, AXIS_META_MODULE_ID ".musicbrainz_rate", "5", &error);
	g_clear_error(&error);
	ASSERT_OK(axis_meta_music_fetch_artist(fx->meta, A1, TRUE, NULL, &id, &error));
	axis_meta_provider_status(fx->meta, 0, &status);
	g_assert_cmpfloat(status.limit.rate, ==, AXIS_META_MUSICBRAINZ_RATE);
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
	/* A person's look-up does not wait out the five seconds on the page's
	 * thread: it fails at once, and nothing is sent (task 1.73). */
	{
		gint64 before = g_get_monotonic_time();

		g_assert_false(axis_meta_music_fetch_artist(fx->meta, A1, TRUE, NULL, &id, &error));
		g_assert_nonnull(error);
		g_clear_error(&error);
		g_assert_cmpint(g_get_monotonic_time() - before, <, 1000 * 1000);
		g_assert_cmpuint(axis_test_plex_n_requests(fx->api), ==, 2);
	}
	/* The background's waits for it. */
	ASSERT_OK(axis_meta_music_fetch_artist(fx->meta, A1, FALSE, NULL, &id, &error));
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

/* Spec (metadata): Too large.  An answer over 4 MB is not read, and the
 * look-up says so; one of 3 MiB (more than other providers may send) is. */
static void
test_too_large(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 id = add_album(fx, B1);

	g_atomic_int_set(&fx->oversize, AXIS_META_MUSICBRAINZ_MAX_ANSWER_BYTES + 1);
	g_assert_false(axis_meta_music_fetch_releases(fx->meta, id, FALSE, NULL, NULL, &error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE);
	g_assert_nonnull(strstr(error->message, "larger than the limit"));
	g_clear_error(&error);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_release"), ==, 0);

	g_atomic_int_set(&fx->oversize, 3 * 1024 * 1024);
	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, id, FALSE, NULL, NULL, &error));
}

/* An answer just within the size limit whose values are as dense as an
 * honest answer's can be (12 bytes each) is read: the JSON reader's most
 * values (AXIS_JSON_MAX_NODES) are not reached first (task 1.74). */
static void
test_dense_answer(Fixture *fx, gconstpointer data)
{
	static const gchar head[] = "{\"release-count\": 0, \"release-offset\": 0, \"releases\": [], \"pad\": [";
	static const gchar value[] = "\"xxxxxxxxx\",";
	g_autoptr(GError) error = NULL;
	gint64 id = add_album(fx, B1);
	gsize most = AXIS_META_MUSICBRAINZ_MAX_ANSWER_BYTES;
	GString *body = g_string_sized_new(most);
	guint values = 0;

	g_string_append(body, head);
	while (body->len + strlen(value) + 16 < most) {
		g_string_append(body, value);
		values++;
	}
	g_string_append(body, "0]}");
	g_assert_cmpuint(body->len, <=, most);
	g_assert_cmpuint(values, >, AXIS_JSON_MAX_NODES / 2);
	queue_answer(fx, "/ws/2/release", 200, NULL, g_string_free(body, FALSE));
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
	AxisMetaProviderInfo bad[8];
	g_autoptr(GError) error = NULL;
	AxisMetaMusicPart part;
	AxisMetaMusicPart no_words;
	AxisMetaMusicPart no_artist_words;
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
	no_words = *fx->info.music;
	no_words.groups_of_words = NULL;
	bad[6].music = &no_words;
	no_artist_words = *fx->info.music;
	no_artist_words.artist_groups_of_words = NULL;
	bad[7].music = &no_artist_words;
	for (i = 0; i < G_N_ELEMENTS(bad); i++) {
		if (axis_meta_add_provider(fx->meta, &bad[i], &error))
			g_error("provider table %u was taken", i);
		g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID);
		g_clear_error(&error);
	}
}

/* A made-up bootleg of Copperfen Nights, with one medium of 12 tracks. */
#define BOOTLEG(mbid) \
	"{\"id\": \"" mbid "\", \"title\": \"Copperfen Nights\", \"status\": \"Bootleg\", \"date\": \"2019-05-01\"," \
	" \"media\": [{\"position\": 1, \"format\": \"CD\", \"track-count\": 12}]}"

static gint64
album_count(
	Fixture     *fx,
	gint64       id,
	const gchar *where
){
	g_autofree gchar *sql = g_strdup_printf("SELECT count(*) FROM meta_music_release WHERE title_id = %" G_GINT64_FORMAT
		" AND %s", id, where);

	return query_int(fx, sql);
}

/* The mbid of the album's reference release. */
static gchar *
reference_of(
	Fixture *fx,
	gint64   id
){
	g_autofree gchar *sql = g_strdup_printf("SELECT r.mbid FROM meta_music_group g JOIN meta_music_release r"
		" ON r.id = g.reference_release_id WHERE g.title_id = %" G_GINT64_FORMAT, id);

	return axis_test_db_query(fx->db, sql);
}

/* A page that brings nothing before the count is reached ends the list,
 * which is then not whole: nothing is marked gone and the reference release
 * stays.  Neither is an empty first page of an album with releases stored,
 * with a count of none or without a count.  A list that does reach its
 * count marks the releases it does not name gone. */
static void
test_empty_page_early(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *reference = NULL;
	AxisMetaMusicRead read;
	gint64 id = add_album(fx, B1);

	memset(&read, 0, sizeof(read));
	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, id, FALSE, NULL, NULL, &error));
	reference = reference_of(fx, id);
	g_assert_cmpstr(reference, ==, C1);

	/* Page 0: a count of three and two releases; page 1: none. */
	queue_answer(fx, "/ws/2/release", 200, NULL, g_strdup("{\"release-count\": 3, \"release-offset\": 0,"
		" \"releases\": [" BOOTLEG(C6) ", " BOOTLEG(C7) "]}"));
	queue_answer(fx, "/ws/2/release", 200, NULL, g_strdup("{\"release-count\": 3, \"release-offset\": 2,"
		" \"releases\": []}"));
	axis_test_plex_reset_requests(fx->api);
	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, id, FALSE, NULL, &read, &error));
	g_assert_false(read.whole);
	g_assert_cmpuint(read.left_out, ==, 0);
	axis_meta_music_read_clear(&read);
	g_assert_cmpuint(requests_with(fx, "GET /ws/2/release?release-group=" B1), ==, 2);
	g_assert_cmpuint(requests_with(fx, "GET /ws/2/release?release-group=" B1
		"&inc=recordings+media+artist-credits+labels&limit=100&offset=2&"), ==, 1);
	g_assert_cmpint(album_count(fx, id, "true"), ==, 5);
	g_assert_cmpint(album_count(fx, id, "gone"), ==, 0);
	g_free(reference);
	reference = reference_of(fx, id);
	g_assert_cmpstr(reference, ==, C1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_group WHERE NOT releases_whole"), ==, 1);

	/* An empty first page, with a count of none and without a count. */
	queue_answer(fx, "/ws/2/release", 200, NULL, g_strdup("{\"release-count\": 0, \"release-offset\": 0,"
		" \"releases\": []}"));
	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, id, FALSE, NULL, &read, &error));
	g_assert_false(read.whole);
	axis_meta_music_read_clear(&read);
	queue_answer(fx, "/ws/2/release", 200, NULL, g_strdup("{\"releases\": []}"));
	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, id, FALSE, NULL, &read, &error));
	g_assert_false(read.whole);
	axis_meta_music_read_clear(&read);
	g_assert_cmpint(album_count(fx, id, "gone"), ==, 0);
	g_free(reference);
	reference = reference_of(fx, id);
	g_assert_cmpstr(reference, ==, C1);

	/* The whole list, of two: the three it does not name are gone, and the
	 * reference is one of the two. */
	queue_answer(fx, "/ws/2/release", 200, NULL, g_strdup("{\"release-count\": 2, \"release-offset\": 0,"
		" \"releases\": [" BOOTLEG(C6) ", " BOOTLEG(C7) "]}"));
	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, id, FALSE, NULL, &read, &error));
	g_assert_true(read.whole);
	axis_meta_music_read_clear(&read);
	g_assert_cmpint(album_count(fx, id, "gone"), ==, 3);
	g_assert_cmpint(album_count(fx, id, "gone AND mbid IN ('" C1 "', '" C2 "', '" C3 "')"), ==, 3);
	g_free(reference);
	reference = reference_of(fx, id);
	g_assert_true(g_strcmp0(reference, C6) == 0 || g_strcmp0(reference, C7) == 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_group WHERE releases_whole"), ==, 1);
}

/* A page of more releases than Axis keeps of one album, of a list that
 * says it holds as many: the rest is left out, and the list is not whole,
 * so the releases stored before that it does not name are not gone. */
static void
test_releases_past_the_page_cap(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisMetaMusicRead read;
	gint64 id = add_album(fx, B1);

	memset(&read, 0, sizeof(read));
	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, id, FALSE, NULL, NULL, &error));
	g_assert_cmpint(album_count(fx, id, "true"), ==, 3);

	queue_answer(fx, "/ws/2/release", 200, NULL, made_up_page("releases", 1, AXIS_META_MUSIC_MAX_RELEASES + 1,
		AXIS_META_MUSIC_MAX_RELEASES + 1));
	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, id, FALSE, NULL, &read, &error));
	g_assert_cmpuint(read.left_out, ==, 1);
	g_assert_nonnull(read.why);
	g_assert_false(read.whole);
	axis_meta_music_read_clear(&read);
	g_assert_cmpint(album_count(fx, id, "mbid LIKE 'c2%'"), ==, AXIS_META_MUSIC_MAX_RELEASES);
	g_assert_cmpint(album_count(fx, id, "gone"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_group WHERE NOT releases_whole"), ==, 1);
}

/* Pages of fewer releases than the most Axis keeps of one album, but more
 * in all: the pages stop at the most, none past it is stored, and the list
 * is not whole. */
static void
test_releases_past_the_list_cap(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisMetaMusicRead read;
	gint64 id = add_album(fx, B1);

	memset(&read, 0, sizeof(read));
	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, id, FALSE, NULL, NULL, &error));
	g_assert_cmpint(album_count(fx, id, "true"), ==, 3);

	/* Two pages of 600, of a list of 1,200. */
	queue_answer(fx, "/ws/2/release", 200, NULL, made_up_page("releases", 1, 600, 1200));
	queue_answer(fx, "/ws/2/release", 200, NULL, made_up_page("releases", 601, 600, 1200));
	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, id, FALSE, NULL, &read, &error));
	g_assert_cmpuint(read.left_out, ==, 0);
	g_assert_false(read.whole);
	axis_meta_music_read_clear(&read);
	g_assert_cmpint(album_count(fx, id, "mbid LIKE 'c2%'"), ==, AXIS_META_MUSIC_MAX_RELEASES);
	g_assert_cmpint(album_count(fx, id, "gone"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_group WHERE NOT releases_whole"), ==, 1);
}

/* A search of artists that lists more than Axis keeps: the rest is left
 * out, and the answer is not whole. */
static void
test_artists_past_the_cap(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) artists = NULL;
	g_autoptr(GError) error = NULL;
	AxisMetaMusicRead read;

	memset(&read, 0, sizeof(read));
	queue_answer(fx, "/ws/2/artist", 200, NULL, made_up_page("artists", 1, 60, 60));
	ASSERT_OK(axis_meta_music_find_artists(fx->meta, "Made-up Artist", TRUE, NULL, &artists, &read, &error));
	g_assert_cmpuint(artists->len, ==, 50);
	g_assert_cmpuint(read.left_out, ==, 10);
	g_assert_nonnull(read.why);
	g_assert_false(read.whole);
	axis_meta_music_read_clear(&read);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_artist WHERE mbid LIKE 'a2%'"), ==, 50);
}

/* The answer MusicBrainz gives for an artist merged into @mbid. */
static gchar *
artist_answer(const gchar *mbid)
{
	return g_strdup_printf("{\"id\": \"%s\", \"name\": \"Bo Sample\", \"sort-name\": \"Sample, Bo\","
		" \"type\": \"Person\", \"country\": \"GB\", \"disambiguation\": \"folk singer from Example Bay\"}", mbid);
}

static gchar *
former_ids(
	Fixture     *fx,
	const gchar *mbid
){
	g_autofree gchar *sql = g_strdup_printf("SELECT array_to_string(former_mbids, ',') FROM meta_music_artist"
		" WHERE mbid = '%s'", mbid);

	return axis_test_db_query(fx->db, sql);
}

/* Two stored artists that MusicBrainz merged: looking up the old id gives
 * the new one, whose row takes the other's credits, keeps the old id among
 * its former ids once, and the other row goes.  The former ids keep the
 * last sixteen, each once, by one rule. */
static void
test_artist_merge(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisMetaMusicArtist) found = NULL;
	g_autofree gchar *formers = NULL;
	g_autofree gchar *sql = NULL;
	g_autoptr(GString) many = g_string_new(NULL);
	g_autoptr(GString) expected = g_string_new(NULL);
	gint64 album = add_album(fx, B1);
	gint64 credits;
	gint64 id = 0;
	gint64 new_id;
	guint i;

	/* A1's credits: the album's and its three releases'. */
	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, album, FALSE, NULL, NULL, &error));
	credits = query_int(fx, "SELECT count(*) FROM meta_music_credit c JOIN meta_music_artist a ON a.id = c.artist_id"
		" WHERE a.mbid = '" A1 "'");
	g_assert_cmpint(credits, ==, 4);
	axis_test_db_exec(fx->db, "INSERT INTO meta_music_artist (mbid, name) VALUES ('" A9 "', 'Bo Sample')");
	new_id = query_int(fx, "SELECT id FROM meta_music_artist WHERE mbid = '" A9 "'");

	queue_answer(fx, "/ws/2/artist/" A1, 200, NULL, artist_answer(A9));
	ASSERT_OK(axis_meta_music_fetch_artist(fx->meta, A1, TRUE, NULL, &id, &error));
	g_assert_cmpint(id, ==, new_id);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_artist WHERE mbid = '" A1 "'"), ==, 0);
	formers = former_ids(fx, A9);
	g_assert_cmpstr(formers, ==, A1);
	sql = g_strdup_printf("SELECT count(*) FROM meta_music_credit WHERE artist_id = %" G_GINT64_FORMAT, new_id);
	g_assert_cmpint(query_int(fx, sql), ==, credits);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_credit"), ==, credits);
	ASSERT_OK(axis_meta_music_load_artist(fx->meta, 0, A1, &found, &error));
	g_assert_nonnull(found);
	g_assert_cmpint(found->id, ==, new_id);
	g_assert_cmpstr(found->mbid, ==, A9);
	g_assert_true(found->detail);

	/* A row with fifteen former ids takes another with two: the last
	 * sixteen of the fifteen, the two, and the id asked for. */
	for (i = 1; i <= 15; i++)
		g_string_append_printf(many, "%s'a9000000-0000-4000-8000-%012u'", i > 1 ? ", " : "", i);
	g_clear_pointer(&sql, g_free);
	sql = g_strdup_printf("INSERT INTO meta_music_artist (mbid, name, former_mbids) VALUES ('" A8 "', 'Bo Sample',"
		" ARRAY[%s])", many->str);
	axis_test_db_exec(fx->db, sql);
	axis_test_db_exec(fx->db, "INSERT INTO meta_music_artist (mbid, name, former_mbids) VALUES ('" A2 "',"
		" 'Bo Sample', ARRAY['a9000000-0000-4000-8000-000000000101', 'a9000000-0000-4000-8000-000000000102'])");
	queue_answer(fx, "/ws/2/artist/" A2, 200, NULL, artist_answer(A8));
	ASSERT_OK(axis_meta_music_fetch_artist(fx->meta, A2, TRUE, NULL, &id, &error));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_artist WHERE mbid = '" A2 "'"), ==, 0);
	for (i = 3; i <= 15; i++)
		g_string_append_printf(expected, "a9000000-0000-4000-8000-%012u,", i);
	g_string_append(expected, "a9000000-0000-4000-8000-000000000101,a9000000-0000-4000-8000-000000000102," A2);
	g_free(formers);
	formers = former_ids(fx, A8);
	g_assert_cmpstr(formers, ==, expected->str);

	/* Looked up again: nothing changes, nothing twice. */
	queue_answer(fx, "/ws/2/artist/" A2, 200, NULL, artist_answer(A8));
	ASSERT_OK(axis_meta_music_fetch_artist(fx->meta, A2, TRUE, NULL, &id, &error));
	g_free(formers);
	formers = former_ids(fx, A8);
	g_assert_cmpstr(formers, ==, expected->str);
}

/* The look-up of an artist by a former id uses the index of former ids
 * (meta_music_artist_former), with sequential scans turned off so that
 * the plan for a few rows shows it. */
static void
test_former_ids_indexed(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisMetaMusicArtist) artist = axis_meta_music_artist_new();
	g_autoptr(AxisMetaMusicArtist) found = NULL;
	g_autoptr(GError) error = NULL;
	gint64 version = query_int(fx, "SELECT current_setting('server_version_num')::integer");
	gint64 before;
	gint64 id = 0;
	AxisDbConn *conn;

	/* pg_stat_force_next_flush() is of PostgreSQL 15. */
	if (version < 150000) {
		g_test_skip("PostgreSQL 15 or later is needed to read the index's use");
		return;
	}
	axis_test_db_exec(fx->db, "INSERT INTO meta_music_artist (mbid, name, former_mbids) VALUES ('" A9 "', 'Bo Sample',"
		" ARRAY['" A1 "'])");
	conn = axis_db_pool_acquire(fx->pool, &error);
	g_assert_no_error(error);
	ASSERT_OK(axis_db_conn_exec(conn, "SET enable_seqscan = off", 0, NULL, NULL, &error));
	ASSERT_OK(axis_db_conn_exec(conn, "SELECT pg_stat_force_next_flush()", 0, NULL, NULL, &error));
	before = query_int(fx, "SELECT idx_scan FROM pg_stat_user_indexes WHERE indexrelname = 'meta_music_artist_former'");

	/* Loaded by a former id. */
	ASSERT_OK(axis_meta_music_store_load_artist(conn, 0, A1, &found, &error));
	g_assert_nonnull(found);
	g_assert_cmpstr(found->mbid, ==, A9);
	ASSERT_OK(axis_db_conn_exec(conn, "SELECT pg_stat_force_next_flush()", 0, NULL, NULL, &error));
	g_assert_cmpint(query_int(fx, "SELECT idx_scan FROM pg_stat_user_indexes"
		" WHERE indexrelname = 'meta_music_artist_former'"), >, before);
	before = query_int(fx, "SELECT idx_scan FROM pg_stat_user_indexes WHERE indexrelname = 'meta_music_artist_former'");

	/* Stored as found by a former id: an answer that names the artist by
	 * it (a search's, say) is the artist, which keeps its newer id and its
	 * former ids (task 1.77). */
	artist->mbid = g_strdup(A1);
	artist->name = g_strdup("Bo Sample");
	ASSERT_OK(axis_meta_music_store_artist(conn, artist, NULL, &id, &error));
	g_assert_cmpint(id, ==, found->id);
	ASSERT_OK(axis_db_conn_exec(conn, "SELECT pg_stat_force_next_flush()", 0, NULL, NULL, &error));
	g_assert_cmpint(query_int(fx, "SELECT idx_scan FROM pg_stat_user_indexes"
		" WHERE indexrelname = 'meta_music_artist_former'"), >, before);
	ASSERT_OK(axis_db_conn_exec(conn, "RESET enable_seqscan", 0, NULL, NULL, &error));
	axis_db_pool_release(fx->pool, conn);
	{
		g_autofree gchar *formers = former_ids(fx, A9);

		g_assert_cmpstr(formers, ==, A1);
	}
}

/* Task 1.77: an answer that names an artist by an id MusicBrainz merged
 * away (a search's, while its index lags) is that artist, and changes
 * nothing of it: it keeps its newer id, its former ids, its name and its
 * look-up, and no second row is made; a credit that names the old id is
 * the artist's too, and does not change its name. */
static void
test_former_id_stays_former(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) artists = NULL;
	g_autoptr(AxisMetaMusicArtist) found = NULL;
	g_autofree gchar *formers = NULL;
	g_autofree gchar *sql = NULL;
	AxisMetaMusicRead read;
	gint64 album;
	gint64 id = 0;
	guint i;
	gboolean seen = FALSE;

	/* MusicBrainz merged A1 into A9: its look-up says so. */
	queue_answer(fx, "/ws/2/artist/" A1, 200, NULL, g_strdup_printf("{\"id\": \"%s\", \"name\": \"Bo Sample\","
		" \"sort-name\": \"Sample, Bo\", \"type\": \"Person\", \"disambiguation\": \"folk singer from Example Bay\"}",
		A9));
	ASSERT_OK(axis_meta_music_fetch_artist(fx->meta, A1, TRUE, NULL, &id, &error));
	formers = former_ids(fx, A9);
	g_assert_cmpstr(formers, ==, A1);
	axis_test_db_exec(fx->db, "UPDATE meta_music_artist SET name = 'Bo Sample (newer)' WHERE mbid = '" A9 "'");

	/* The search's index lags: its answer names A1 (artist-search.json). */
	memset(&read, 0, sizeof(read));
	ASSERT_OK(axis_meta_music_find_artists(fx->meta, "Bo Sample", TRUE, NULL, &artists, &read, &error));
	axis_meta_music_read_clear(&read);
	for (i = 0; i < artists->len; i++) {
		const AxisMetaMusicArtist *artist = g_ptr_array_index(artists, i);

		if (g_strcmp0(artist->mbid, A1) == 0) {
			g_assert_cmpint(artist->id, ==, id);
			seen = TRUE;
		}
	}
	g_assert_true(seen);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_artist WHERE mbid = '" A1 "'"), ==, 0);
	g_free(formers);
	formers = former_ids(fx, A9);
	g_assert_cmpstr(formers, ==, A1);
	ASSERT_OK(axis_meta_music_load_artist(fx->meta, id, NULL, &found, &error));
	g_assert_nonnull(found);
	g_assert_cmpstr(found->mbid, ==, A9);
	g_assert_cmpstr(found->name, ==, "Bo Sample (newer)");
	g_assert_true(found->detail);

	/* Credits that name A1 (the album's and its releases'): the artist's. */
	album = add_album(fx, B1);
	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, album, FALSE, NULL, NULL, &error));
	sql = g_strdup_printf("SELECT count(*) FROM meta_music_credit WHERE artist_id = %" G_GINT64_FORMAT, id);
	g_assert_cmpint(query_int(fx, sql), ==, 4);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_artist WHERE mbid = '" A1 "'"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_artist WHERE mbid = '" A9 "'"
		" AND name = 'Bo Sample (newer)'"), ==, 1);
}

/* A search's answer, a brief record, gives Copperfen Nights' year alone:
 * the full record's date stands, and so does its precision.  An album no
 * full record was stored for takes both from the brief one. */
static void
test_date_precision(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *date = NULL;
	g_autofree gchar *precision = NULL;
	AxisMetaSearchAnswer answer;

	(void)add_album(fx, B1);
	queue_answer(fx, "/ws/2/release-group", 200, NULL, g_strdup("{\"count\": 2, \"offset\": 0, \"release-groups\": ["
		"{\"id\": \"" B1 "\", \"title\": \"Copperfen Nights\", \"primary-type\": \"Album\","
		" \"first-release-date\": \"2019\", \"score\": 100},"
		" {\"id\": \"b1000000-0000-4000-8000-000000000008\", \"title\": \"Copperfen Nights\","
		" \"primary-type\": \"Album\", \"first-release-date\": \"2020-03\", \"score\": 80}]}"));
	ASSERT_OK(axis_meta_search(fx->meta, AXIS_META_MUSICBRAINZ_NAME, AXIS_META_KIND_ALBUM, "Copperfen Nights", 0, WAIT,
		&answer, &error));
	g_assert_cmpuint(answer.titles->len, ==, 2);
	axis_meta_search_answer_clear(&answer);
	date = axis_test_db_query(fx->db, "SELECT release_date::text FROM meta_title WHERE provider_id = '" B1 "'");
	precision = axis_test_db_query(fx->db, "SELECT date_precision FROM meta_title WHERE provider_id = '" B1 "'");
	g_assert_cmpstr(date, ==, "2019-04-12");
	g_assert_cmpstr(precision, ==, "day");
	g_free(date);
	g_free(precision);
	date = axis_test_db_query(fx->db, "SELECT release_date::text FROM meta_title"
		" WHERE provider_id = 'b1000000-0000-4000-8000-000000000008'");
	precision = axis_test_db_query(fx->db, "SELECT date_precision FROM meta_title"
		" WHERE provider_id = 'b1000000-0000-4000-8000-000000000008'");
	g_assert_cmpstr(date, ==, "2020-03-01");
	g_assert_cmpstr(precision, ==, "month");
}

/* A 429 with Retry-After: 1 is a pause, and the request is sent once more
 * after it; one without Retry-After pauses for the default minute, past the
 * look-up's time: it fails, and is not sent again. */
static void
test_answer_429(Fixture *fx, gconstpointer data)
{
	g_autoptr(GArray) times = NULL;
	g_autoptr(GError) error = NULL;
	AxisMetaProviderStatus status;
	gint64 id = 0;
	gint64 gap;

	queue_answer(fx, "/ws/2/artist/" A1, 429, "1", g_strdup("{\"error\": \"Too many requests\"}"));
	ASSERT_OK(axis_meta_music_fetch_artist(fx->meta, A1, FALSE, NULL, &id, &error));
	g_assert_cmpint(id, >, 0);
	times = axis_test_plex_request_times(fx->api);
	g_assert_cmpuint(times->len, ==, 2);
	gap = g_array_index(times, gint64, 1) - g_array_index(times, gint64, 0);
	if (gap < 900 * 1000)
		g_error("the request was sent again after %" G_GINT64_FORMAT " ms", gap / 1000);

	axis_test_plex_reset_requests(fx->api);
	queue_answer(fx, "/ws/2/artist/" A1, 429, NULL, g_strdup("{\"error\": \"Too many requests\"}"));
	g_assert_false(axis_meta_music_fetch_artist(fx->meta, A1, FALSE, NULL, &id, &error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_RATE_LIMITED);
	g_clear_error(&error);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->api), ==, 1);
	axis_meta_provider_status(fx->meta, 0, &status);
	g_assert_cmpint(status.limit.paused_until_us - g_get_real_time(), >, 50 * G_USEC_PER_SEC);
	g_assert_cmpint(status.limit.paused_until_us - g_get_real_time(), <=, 60 * G_USEC_PER_SEC);
	axis_meta_provider_status_clear(&status);
}

/* A Retry-After of a day pauses MusicBrainz for the most a pause lasts,
 * an hour, and the request is not sent again within the look-up's time. */
static void
test_retry_after_ceiling(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisMetaProviderStatus status;
	gint64 id = 0;
	gint64 left;

	queue_answer(fx, "/ws/2/artist/" A1, 503, "86400", read_fixture("recorded/artist-search-503.json", NULL));
	g_assert_false(axis_meta_music_fetch_artist(fx->meta, A1, FALSE, NULL, &id, &error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_RATE_LIMITED);
	g_clear_error(&error);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->api), ==, 1);
	axis_meta_provider_status(fx->meta, 0, &status);
	left = status.limit.paused_until_us - g_get_real_time();
	g_assert_cmpint(left, >, (gint64)3500 * G_USEC_PER_SEC);
	g_assert_cmpint(left, <=, (gint64)3600 * G_USEC_PER_SEC);
	axis_meta_provider_status_clear(&status);
}

/* A request sent once more after a 503 that gets a second 503 is not sent a
 * third time: the look-up fails. */
static void
test_second_503(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	queue_answer(fx, "/ws/2/artist/" A1, 503, "1", read_fixture("recorded/artist-search-503.json", NULL));
	queue_answer(fx, "/ws/2/artist/" A1, 503, "1", read_fixture("recorded/artist-search-503.json", NULL));
	g_assert_false(axis_meta_music_fetch_artist(fx->meta, A1, FALSE, NULL, &id, &error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_RATE_LIMITED);
	g_clear_error(&error);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->api), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_artist"), ==, 0);
}

/* Which answers say that MusicBrainz is busy, and which that this address
 * asks too much (axis_meta_musicbrainz_is_busy()). */
static void
test_is_busy(void)
{
	g_assert_true(axis_meta_musicbrainz_is_busy(503, 1, "global"));
	g_assert_true(axis_meta_musicbrainz_is_busy(503, 0, "global"));
	/* (Its search servers shedding load, and a 503 that names no limit.) */
	g_assert_true(axis_meta_musicbrainz_is_busy(503, 1, "search"));
	g_assert_true(axis_meta_musicbrainz_is_busy(503, AXIS_META_MUSICBRAINZ_BUSY_WAIT_S, ""));
	g_assert_true(axis_meta_musicbrainz_is_busy(503, 1, NULL));
	/* This address's: another zone, one that cannot be read, a long wait
	 * whatever the zone, a 429; and a 503 that asks for no wait is a
	 * failure. */
	g_assert_false(axis_meta_musicbrainz_is_busy(503, 1, "a-made-up-address"));
	g_assert_false(axis_meta_musicbrainz_is_busy(503, 1, "?"));
	g_assert_false(axis_meta_musicbrainz_is_busy(503, AXIS_META_MUSICBRAINZ_BUSY_WAIT_S + 1, "global"));
	g_assert_false(axis_meta_musicbrainz_is_busy(503, 3600, ""));
	g_assert_false(axis_meta_musicbrainz_is_busy(429, 1, "global"));
	g_assert_false(axis_meta_musicbrainz_is_busy(503, -1, "global"));
	g_assert_false(axis_meta_musicbrainz_is_busy(500, 1, "global"));
}

#define BUSY_BODY read_fixture("recorded/artist-search-503.json", NULL)

/* Spec (metadata): A person's search while MusicBrainz is busy.  Turned away
 * five times, the sixth answered: the result.  Turned away every time: six
 * tries, then what the page says, within its time. */
static void
test_person_busy(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) artists = NULL;
	g_autoptr(GError) error = NULL;
	AxisMetaMusicRead read;
	gint64 before;
	guint i;

	memset(&read, 0, sizeof(read));
	/* (The zone in any case of letters.) */
	for (i = 0; i < 5; i++)
		queue_refusal(fx, "/ws/2/artist", 503, "0", i % 2 == 0 ? "global" : "Global", BUSY_BODY);
	ASSERT_OK(axis_meta_music_find_artists(fx->meta, "Bo Sample", TRUE, NULL, &artists, &read, &error));
	g_assert_cmpuint(artists->len, >, 0);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->api), ==, 6);
	g_assert_cmpuint(read.answered, ==, 1);
	g_assert_cmpuint(read.turned_away, ==, 5);
	g_assert_false(read.busy);
	axis_meta_music_read_clear(&read);
	g_clear_pointer(&artists, g_ptr_array_unref);

	axis_test_plex_reset_requests(fx->api);
	for (i = 0; i < 20; i++)
		queue_refusal(fx, "/ws/2/artist", 503, "0", "global", BUSY_BODY);
	before = g_get_monotonic_time();
	g_assert_false(axis_meta_music_find_artists(fx->meta, "Bo Sample", TRUE, NULL, &artists, &read, &error));
	g_assert_cmpint(g_get_monotonic_time() - before, <, (gint64)AXIS_META_MUSICBRAINZ_PERSON_BUSY_MS * 1000);
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_RATE_LIMITED);
	g_assert_cmpstr(error->message, ==, "MusicBrainz is busy, and Axis asked again by itself, 6 times in all");
	g_clear_error(&error);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->api), ==, AXIS_META_MUSICBRAINZ_PERSON_TRIES);
	g_assert_true(read.busy);
	axis_meta_music_read_clear(&read);
}

/* A person's search that waited for a handshake longer than all its tries
 * may take, and then met a busy MusicBrainz: it is asked again, since the
 * tries count from when it was first sent. */
static void
test_person_busy_after_handshake(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) artists = NULL;
	g_autoptr(GError) error = NULL;
	AxisMetaTuning tuning;

	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 3000;
	tuning.background_ms = 8000;
	tuning.person_busy_ms = 900;
	axis_meta_set_tuning(fx->meta, &tuning);
	queue_refusal(fx, "/ws/2/artist", 503, "0", "global", BUSY_BODY);
	ASSERT_OK(axis_meta_music_find_artists(fx->meta, "Bo Sample", TRUE, NULL, &artists, NULL, &error));
	g_assert_cmpuint(axis_test_plex_n_requests(fx->api), ==, 2);
}

static gpointer
fetch_in_background(gpointer data)
{
	Fixture *fx = data;
	gint64 id = 0;

	return GINT_TO_POINTER(axis_meta_music_fetch_artist(fx->meta, A1, FALSE, NULL, &id, NULL));
}

/* A person's search while the background's request opens the connection: it
 * waits for that one, and is sent an interval after it, never at the same
 * moment (each on a connection of its own, both would go out as their
 * handshakes end). */
static void
test_two_during_a_handshake(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) artists = NULL;
	g_autoptr(GArray) times = NULL;
	g_autoptr(GError) error = NULL;
	GThread *thread = g_thread_new("background", fetch_in_background, fx);

	g_usleep(400000);
	ASSERT_OK(axis_meta_music_find_artists(fx->meta, "Bo Sample", TRUE, NULL, &artists, NULL, &error));
	g_assert_true(GPOINTER_TO_INT(g_thread_join(thread)));
	times = axis_test_plex_request_times(fx->api);
	g_assert_cmpuint(times->len, ==, 2);
	/* (Between their arrivals: a little less than between the sends.) */
	g_assert_cmpint(g_array_index(times, gint64, 1) - g_array_index(times, gint64, 0), >=, 180000);
	g_assert_cmpuint(axis_test_plex_n_connections(fx->api), ==, 1);
}

/* A limit that names this address: sent again once, as before, whoever
 * asks and however long the caller would ask a busy one. */
static void
test_address_refused(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) artists = NULL;
	g_autoptr(GError) error = NULL;
	AxisMetaMusicRead read;
	guint i;

	for (i = 0; i < 20; i++)
		queue_refusal(fx, "/ws/2/artist", 503, "0", "a-made-up-address", BUSY_BODY);
	memset(&read, 0, sizeof(read));
	read.busy_until_us = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;
	g_assert_false(axis_meta_music_find_artists(fx->meta, "Bo Sample", FALSE, NULL, &artists, &read, &error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_RATE_LIMITED);
	g_assert_nonnull(strstr(error->message, "asked Axis to wait"));
	g_clear_error(&error);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->api), ==, 2);
	g_assert_false(read.busy);
	g_assert_cmpuint(read.turned_away, ==, 0);
	axis_meta_music_read_clear(&read);
	g_assert_false(axis_meta_music_find_artists(fx->meta, "Bo Sample", TRUE, NULL, &artists, NULL, &error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_RATE_LIMITED);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->api), ==, 4);
}

#define BO_SAMPLE \
	"{\"name\": \"Bo Sample\", \"joinphrase\": \"%s\", \"artist\": {\"id\": \"" A1 "\", \"name\": \"Bo Sample\"," \
	" \"sort-name\": \"Sample, Bo\"}}"
#define PLACEHOLDERS \
	"{\"name\": \"The Placeholders\", \"joinphrase\": \"\", \"artist\": {\"id\": \"" A3 "\"," \
	" \"name\": \"The Placeholders\"}}"
#define T1 "d8000000-0000-4000-8000-000000000001"
#define T2 "d8000000-0000-4000-8000-000000000002"

/* The list of one release of Tidewater Almanac, C8, of two tracks: the
 * first in place @first, the second in place @second and, with @feat,
 * credited to Bo Sample feat. The Placeholders. */
static gchar *
two_tracks(
	guint    first,
	guint    second,
	gboolean feat
){
	g_autofree gchar *bo = g_strdup_printf(BO_SAMPLE, "");
	g_autofree gchar *bo_feat = g_strdup_printf(BO_SAMPLE, " feat. ");
	g_autofree gchar *second_credit = feat ? g_strdup_printf("[%s, " PLACEHOLDERS "]", bo_feat) :
		g_strdup_printf("[%s]", bo);

	return g_strdup_printf("{\"release-count\": 1, \"release-offset\": 0, \"releases\": [{\"id\": \"" C8 "\","
		" \"title\": \"Tidewater Almanac\", \"status\": \"Official\", \"date\": \"2020-03-01\", \"artist-credit\": [%s],"
		" \"media\": [{\"position\": 1, \"format\": \"Digital Media\", \"track-count\": 2, \"tracks\": ["
		"{\"id\": \"" T1 "\", \"position\": %u, \"number\": \"%u\", \"title\": \"Saltmere Road\", \"length\": 200000,"
		" \"artist-credit\": [%s], \"recording\": {\"id\": \"e8000000-0000-4000-8000-000000000001\","
		" \"title\": \"Saltmere Road\", \"length\": 200000}},"
		" {\"id\": \"" T2 "\", \"position\": %u, \"number\": \"%u\", \"title\": \"Lantern Weather\", \"length\": 210000,"
		" \"artist-credit\": %s, \"recording\": {\"id\": \"e8000000-0000-4000-8000-000000000002\","
		" \"title\": \"Lantern Weather\", \"length\": 210000}}]}]}]}", bo, first, first, bo, second, second,
		second_credit);
}

/* Tracks that change places on a refresh are stored in their new places,
 * the same tracks. */
static void
test_tracks_change_places(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 id = add_album(fx, B2);
	gint64 first;
	gint64 second;

	queue_answer(fx, "/ws/2/release", 200, NULL, two_tracks(1, 2, FALSE));
	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, id, FALSE, NULL, NULL, &error));
	first = query_int(fx, "SELECT id FROM meta_music_track WHERE mbid = '" T1 "' AND position = 1 AND number = '1'");
	second = query_int(fx, "SELECT id FROM meta_music_track WHERE mbid = '" T2 "' AND position = 2 AND number = '2'");
	g_assert_cmpint(first, >, 0);
	g_assert_cmpint(second, >, 0);

	queue_answer(fx, "/ws/2/release", 200, NULL, two_tracks(2, 1, FALSE));
	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, id, FALSE, NULL, NULL, &error));
	g_assert_cmpint(query_int(fx, "SELECT id FROM meta_music_track WHERE mbid = '" T1 "' AND position = 2"
		" AND number = '2'"), ==, first);
	g_assert_cmpint(query_int(fx, "SELECT id FROM meta_music_track WHERE mbid = '" T2 "' AND position = 1"
		" AND number = '1'"), ==, second);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_track"), ==, 2);
}

/* A track whose credit is not its release's keeps its own, read back with
 * it; when it is its release's again, it has none of its own. */
static void
test_track_credit(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) releases = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *line = NULL;
	const AxisMetaMusicRelease *release;
	const AxisMetaMusicMedium *medium;
	const AxisMetaMusicTrack *track;
	gint64 id = add_album(fx, B2);

	queue_answer(fx, "/ws/2/release", 200, NULL, two_tracks(1, 2, TRUE));
	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, id, FALSE, NULL, NULL, &error));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_credit c JOIN meta_music_track t ON t.id = c.track_id"
		" WHERE t.mbid = '" T2 "'"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_credit WHERE track_id IS NOT NULL"), ==, 2);

	ASSERT_OK(axis_meta_music_load_releases(fx->meta, id, TRUE, &releases, &error));
	g_assert_cmpuint(releases->len, ==, 1);
	release = g_ptr_array_index(releases, 0);
	g_assert_cmpstr(release->mbid, ==, C8);
	g_assert_cmpuint(release->credits->len, ==, 1);
	medium = g_ptr_array_index(release->media, 0);
	g_assert_cmpuint(medium->tracks->len, ==, 2);
	track = g_ptr_array_index(medium->tracks, 0);
	g_assert_cmpstr(track->mbid, ==, T1);
	g_assert_null(track->credits);
	track = g_ptr_array_index(medium->tracks, 1);
	g_assert_cmpstr(track->mbid, ==, T2);
	g_assert_nonnull(track->credits);
	line = axis_meta_music_credit_line(track->credits);
	g_assert_cmpstr(line, ==, "Bo Sample feat. The Placeholders");
	g_assert_cmpstr(((const AxisMetaMusicCredit *)g_ptr_array_index(track->credits, 1))->artist_mbid, ==, A3);

	queue_answer(fx, "/ws/2/release", 200, NULL, two_tracks(1, 2, FALSE));
	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, id, FALSE, NULL, NULL, &error));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_credit WHERE track_id IS NOT NULL"), ==, 0);
}

/* A track credited to another artist of the same name as its release's
 * (the synth duo Bo Sample on a record of the singer Bo Sample) keeps a
 * credit of its own: credits are told apart by their artists' ids, not by
 * their words (task 1.72). */
static void
test_track_credit_same_name(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *bo = g_strdup_printf(BO_SAMPLE, "");
	g_autofree gchar *duo = g_strdup("[{\"name\": \"Bo Sample\", \"joinphrase\": \"\", \"artist\": {\"id\": \"" A2 "\","
		" \"name\": \"Bo Sample\", \"disambiguation\": \"made-up synth duo\"}}]");
	gint64 id = add_album(fx, B2);

	queue_answer(fx, "/ws/2/release", 200, NULL, g_strdup_printf("{\"release-count\": 1, \"release-offset\": 0,"
		" \"releases\": [{\"id\": \"" C8 "\", \"title\": \"Tidewater Almanac\", \"status\": \"Official\","
		" \"date\": \"2020-03-01\", \"artist-credit\": [%s], \"media\": [{\"position\": 1, \"format\": \"Digital Media\","
		" \"track-count\": 2, \"tracks\": [{\"id\": \"" T1 "\", \"position\": 1, \"number\": \"1\","
		" \"title\": \"Saltmere Road\", \"length\": 200000, \"artist-credit\": [%s], \"recording\": {\"id\":"
		" \"e8000000-0000-4000-8000-000000000001\", \"title\": \"Saltmere Road\", \"length\": 200000}},"
		" {\"id\": \"" T2 "\", \"position\": 2, \"number\": \"2\", \"title\": \"Lantern Weather\", \"length\": 210000,"
		" \"artist-credit\": %s, \"recording\": {\"id\": \"e8000000-0000-4000-8000-000000000002\","
		" \"title\": \"Lantern Weather\", \"length\": 210000}}]}]}]}", bo, bo, duo));
	ASSERT_OK(axis_meta_music_fetch_releases(fx->meta, id, FALSE, NULL, NULL, &error));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_credit WHERE track_id IS NOT NULL"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_credit c JOIN meta_music_track t ON t.id = c.track_id"
		" JOIN meta_music_artist a ON a.id = c.artist_id WHERE t.mbid = '" T2 "' AND a.mbid = '" A2 "'"), ==, 1);
}

/* A person's look-up that MusicBrainz asks to wait six seconds for is not
 * held on the page's thread for them: it fails within a second, and the
 * request is not sent again (task 1.73). */
static void
test_person_short_wait(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) artists = NULL;
	g_autoptr(GError) error = NULL;
	gint64 before;

	queue_answer(fx, "/ws/2/artist", 503, "6", read_fixture("recorded/artist-search-503.json", NULL));
	before = g_get_monotonic_time();
	g_assert_false(axis_meta_music_find_artists(fx->meta, "Bo Sample", TRUE, NULL, &artists, NULL, &error));
	g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_RATE_LIMITED);
	g_assert_cmpint(g_get_monotonic_time() - before, <, 1500 * 1000);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->api), ==, 1);
	g_assert_null(artists);
}

/* A person who is not an administrator is held to their share of
 * MusicBrainz, for artists and for albums: nine requests at once, then
 * "Axis cannot look up more music for you right now"; an administrator is
 * not held by it (task 1.73). */
static void
test_person_share(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisMetaSearchAnswer answer;
	guint i;

	axis_meta_share_set_clock(fx->meta, (gint64)1800000000 * G_USEC_PER_SEC);
	for (i = 0; i < AXIS_META_SHARE_PERSON_AT_ONCE; i++) {
		g_autoptr(GPtrArray) artists = NULL;
		g_autofree gchar *words = g_strdup_printf("Bo Sample %u", i);

		ASSERT_OK(axis_meta_music_find_artists_for(fx->meta, 7, words, NULL, &artists, NULL, &error));
	}
	{
		g_autoptr(GPtrArray) artists = NULL;

		g_assert_false(axis_meta_music_find_artists_for(fx->meta, 7, "Bo Sample", NULL, &artists, NULL, &error));
		g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_SHARE);
		g_assert_nonnull(strstr(error->message, "more music for you"));
		g_clear_error(&error);
	}
	/* A search of albums answers from the store, held. */
	ASSERT_OK(axis_meta_search_page_for(fx->meta, 7, AXIS_META_MUSICBRAINZ_NAME, AXIS_META_KIND_ALBUM,
		"Copperfen Nights", 0, 1, WAIT, &answer, &error));
	g_assert_true(answer.held);
	g_assert_nonnull(strstr(answer.problem, "more music for you"));
	axis_meta_search_answer_clear(&answer);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->api), ==, AXIS_META_SHARE_PERSON_AT_ONCE);
	{
		g_autoptr(GPtrArray) artists = NULL;
		g_autoptr(GPtrArray) again = NULL;

		/* An administrator is not held to it; another person is, by
		 * everyone's share together (nine at once too). */
		ASSERT_OK(axis_meta_music_find_artists_for(fx->meta, 0, "Bo Sample", NULL, &artists, NULL, &error));
		g_assert_false(axis_meta_music_find_artists_for(fx->meta, 8, "Bo Sample", NULL, &again, NULL, &error));
		g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_SHARE);
		g_clear_error(&error);
	}
	g_assert_cmpuint(axis_test_plex_n_requests(fx->api), ==, AXIS_META_SHARE_PERSON_AT_ONCE + 1);
}

/* A web address set as music.contact is named in the User-Agent, as
 * MusicBrainz's rules allow; one that is not a web address is not (task
 * 1.75). */
static void
test_web_contact(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *agent = NULL;
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	g_assert_true(axis_meta_contact_web_valid("https://music.example.org/axis"));
	g_assert_false(axis_meta_contact_web_valid("https://"));
	g_assert_false(axis_meta_contact_web_valid("https://music.example.org/a b"));
	g_assert_false(axis_meta_contact_web_valid("ftp://music.example.org"));
	g_assert_false(axis_meta_contact_web_valid("https://music.example.org/(axis)"));

	g_assert_true(axis_settings_set(fx->settings, "music.contact", "https://music.example.org/axis", &error));
	g_assert_no_error(error);
	ASSERT_OK(axis_meta_music_fetch_artist(fx->meta, A1, FALSE, NULL, &id, &error));
	agent = axis_test_plex_last_header(fx->api, "/ws/2/artist/" A1, "User-Agent");
	g_assert_cmpstr(agent, ==, "Axis/" AXIS_VERSION " ( https://music.example.org/axis )");

	g_assert_true(axis_settings_set(fx->settings, "music.contact", "music.example.org/axis", &error));
	g_assert_no_error(error);
	ASSERT_OK(axis_meta_music_fetch_artist(fx->meta, A1, FALSE, NULL, &id, &error));
	g_free(agent);
	agent = axis_test_plex_last_header(fx->api, "/ws/2/artist/" A1, "User-Agent");
	g_assert_cmpstr(agent, ==, "Axis/" AXIS_VERSION " ( " REPOSITORY " )");
}

/* ── Storing many releases ──────────────────────────────────────── */

/* A made-up id of the kind @letter ('c' a release, 'd' a track, 'e' a
 * recording): @a and @b in its first and last parts. */
static gchar *
made_up_id(
	gchar letter,
	guint a,
	guint b
){
	return g_strdup_printf("%c%07x-0000-4000-8000-%012x", letter, a, b);
}

/* Release @n of an album, of @tracks tracks on one medium, credited to Bo
 * Sample, each track a recording of its own. */
static AxisMetaMusicRelease *
made_up_release(
	guint n,
	guint tracks
){
	AxisMetaMusicRelease *release = axis_meta_music_release_new();
	AxisMetaMusicMedium *medium = axis_meta_music_medium_new();
	AxisMetaMusicCredit *credit = g_new0(AxisMetaMusicCredit, 1);
	guint i;

	release->mbid = made_up_id('c', n + 1, 0);
	release->title = g_strdup("Copperfen Nights");
	release->status = g_strdup("official");
	release->date = g_strdup_printf("%04u-01-01", 2019 + n % 5);
	release->precision = AXIS_META_DATE_DAY;
	credit->artist_mbid = g_strdup(A1);
	credit->artist_name = g_strdup("Bo Sample");
	release->credits = axis_meta_music_credits_new();
	g_ptr_array_add(release->credits, credit);
	medium->position = 1;
	medium->format = g_strdup("Digital Media");
	medium->track_count = (gint)tracks;
	medium->tracks = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_music_track_free);
	for (i = 0; i < tracks; i++) {
		AxisMetaMusicTrack *track = axis_meta_music_track_new();

		track->mbid = made_up_id('d', n + 1, i + 1);
		track->position = (gint)i + 1;
		track->number = g_strdup_printf("%u", i + 1);
		track->title = g_strdup_printf("Example Light %u", i + 1);
		track->length_ms = 200000 + i;
		track->recording_mbid = made_up_id('e', n + 1, i + 1);
		track->recording_title = g_strdup(track->title);
		track->recording_length_ms = track->length_ms;
		track->isrcs = g_ptr_array_new_with_free_func(g_free);
		g_ptr_array_add(medium->tracks, track);
	}
	g_ptr_array_add(release->media, medium);
	return release;
}

typedef struct
{
	Fixture  *fx;
	gint      done;		/* atomic */
	gint64    longest_us;
	guint     taken;
} LockWatch;

/* Takes the title lock in a transaction of its own, again and again, as a
 * movie's record would, and remembers the longest wait. */
static gpointer
watch_lock(gpointer data)
{
	LockWatch *watch = data;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *key = g_strdup_printf("%" G_GINT64_FORMAT, (gint64)AXIS_META_TITLE_LOCK);
	const gchar *params[1];
	AxisDbConn *conn = axis_db_pool_acquire(watch->fx->pool, &error);

	g_assert_no_error(error);
	params[0] = key;
	while (!g_atomic_int_get(&watch->done)) {
		gint64 before = g_get_monotonic_time();

		g_assert_true(axis_db_conn_begin(conn, &error));
		g_assert_true(axis_db_conn_exec(conn, "SELECT pg_advisory_xact_lock($1::bigint)", 1, params, NULL, &error));
		g_assert_true(axis_db_conn_commit(conn, &error));
		watch->longest_us = MAX(watch->longest_us, g_get_monotonic_time() - before);
		watch->taken++;
		g_usleep(5 * 1000);
	}
	axis_db_pool_release(watch->fx->pool, conn);
	return NULL;
}

/* An album of 100 releases of 100 tracks is stored whole, a group of
 * releases at a time: the title lock, which every movie's, series' and
 * book's record takes, is never held for the whole store (task 1.71; one
 * transaction held it for 4.8 seconds). */
static void
test_releases_in_groups(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) releases = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_music_release_free);
	g_autoptr(GError) error = NULL;
	gint64 id = add_album(fx, B1);
	gboolean whole = FALSE;
	guint left = 1;
	gint64 began;
	gint64 took;
	LockWatch watch;
	GThread *thread;
	AxisDbConn *conn;
	guint i;

	for (i = 0; i < 100; i++)
		g_ptr_array_add(releases, made_up_release(i, 100));
	memset(&watch, 0, sizeof(watch));
	watch.fx = fx;
	conn = axis_db_pool_acquire(fx->pool, &error);
	g_assert_no_error(error);
	thread = g_thread_new("lock", watch_lock, &watch);
	began = g_get_monotonic_time();
	ASSERT_OK(axis_meta_music_store_releases(conn, id, releases, TRUE, TRUE, "GB", &whole, &left, &error));
	took = g_get_monotonic_time() - began;
	g_atomic_int_set(&watch.done, 1);
	g_thread_join(thread);
	axis_db_pool_release(fx->pool, conn);
	g_test_message("stored in %" G_GINT64_FORMAT " ms; the lock was taken %u times meanwhile, waited for at most %"
		G_GINT64_FORMAT " ms", took / 1000, watch.taken, watch.longest_us / 1000);
	g_assert_true(whole);
	g_assert_cmpuint(left, ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_release WHERE NOT gone"), ==, 100);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_track"), ==, 10000);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_recording"), ==, 10000);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_credit WHERE release_id IS NOT NULL"), ==, 100);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_credit WHERE track_id IS NOT NULL"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_group WHERE reference_release_id IS NOT NULL"
		" AND releases_whole"), ==, 1);
	/* Others took the lock while it was stored, and none waited for more
	 * than a group. */
	g_assert_cmpuint(watch.taken, >, 1);
	g_assert_cmpint(watch.longest_us, <, 2 * G_USEC_PER_SEC);
	if (took > 4 * G_USEC_PER_SEC)
		g_assert_cmpint(watch.longest_us, <, took / 2);
}

/* Past the most tracks Axis keeps of one album, the releases are left out
 * and counted, and the list is not whole: nothing is marked gone (task
 * 1.71). */
static void
test_releases_past_the_track_cap(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) releases = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_music_release_free);
	g_autoptr(GError) error = NULL;
	gint64 id = add_album(fx, B1);
	guint per = AXIS_META_MUSIC_MAX_TRACKS;
	guint fit = AXIS_META_MUSIC_MAX_ALBUM_TRACKS / per;
	gboolean whole = TRUE;
	guint left = 0;
	AxisDbConn *conn;
	guint i;

	axis_test_db_exec(fx->db, "INSERT INTO meta_music_release (mbid, title_id, title)"
		" SELECT 'cf000000-0000-4000-8000-000000000001', id, 'Copperfen Nights' FROM meta_title"
		" WHERE provider_id = '" B1 "'");
	for (i = 0; i < fit + 1; i++)
		g_ptr_array_add(releases, made_up_release(i, per));
	conn = axis_db_pool_acquire(fx->pool, &error);
	g_assert_no_error(error);
	ASSERT_OK(axis_meta_music_store_releases(conn, id, releases, TRUE, TRUE, "GB", &whole, &left, &error));
	axis_db_pool_release(fx->pool, conn);
	g_assert_false(whole);
	g_assert_cmpuint(left, ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_release WHERE mbid LIKE 'c%'"
		" AND mbid <> 'cf000000-0000-4000-8000-000000000001'"), ==, fit);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_track"), ==, AXIS_META_MUSIC_MAX_ALBUM_TRACKS);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM meta_music_release WHERE gone"), ==, 0);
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
	g_test_add_func("/meta/musicbrainz/parse/recorded-artists", test_parse_recorded_artists);
	g_test_add_func("/meta/musicbrainz/parse/recorded-artist", test_parse_recorded_artist);
	g_test_add_func("/meta/musicbrainz/parse/recorded-groups", test_parse_recorded_groups);
	g_test_add_func("/meta/musicbrainz/parse/recorded-releases", test_parse_recorded_releases);
	g_test_add_func("/meta/musicbrainz/parse/recorded-release", test_parse_recorded_release);
	g_test_add_func("/meta/musicbrainz/parse/groups", test_parse_groups);
	g_test_add_func("/meta/musicbrainz/parse/release", test_parse_release);
	g_test_add_func("/meta/musicbrainz/parse/other-shape", test_parse_other_shape);
	g_test_add_func("/meta/musicbrainz/parse/past-the-cap", test_parse_past_the_cap);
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
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/empty-page-early", Fixture, NULL, test_empty_page_early);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/releases-past-the-page-cap", Fixture, NULL,
		test_releases_past_the_page_cap);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/releases-past-the-list-cap", Fixture, NULL,
		test_releases_past_the_list_cap);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/artists-past-the-cap", Fixture, NULL, test_artists_past_the_cap);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/artist-merge", Fixture, NULL, test_artist_merge);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/former-ids-indexed", Fixture, NULL, test_former_ids_indexed);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/former-id-stays-former", Fixture, NULL, test_former_id_stays_former);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/date-precision", Fixture, NULL, test_date_precision);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/answer-429", Fixture, NULL, test_answer_429);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/retry-after-ceiling", Fixture, NULL, test_retry_after_ceiling);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/second-503", Fixture, NULL, test_second_503);
	g_test_add_func("/meta/musicbrainz/is-busy", test_is_busy);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/person-busy", Fixture, NULL, test_person_busy);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/person-busy-after-handshake", Fixture, HANDSHAKES,
		test_person_busy_after_handshake);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/two-during-a-handshake", Fixture, HANDSHAKES,
		test_two_during_a_handshake);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/address-refused", Fixture, NULL, test_address_refused);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/tracks-change-places", Fixture, NULL, test_tracks_change_places);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/one-fetch-an-album", Fixture, NULL, test_one_fetch_an_album);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/track-credit", Fixture, NULL, test_track_credit);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/track-credit-same-name", Fixture, NULL, test_track_credit_same_name);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/dense-answer", Fixture, NULL, test_dense_answer);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/person-short-wait", Fixture, NULL, test_person_short_wait);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/person-share", Fixture, NULL, test_person_share);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/web-contact", Fixture, NULL, test_web_contact);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/releases-in-groups", Fixture, NULL, test_releases_in_groups);
	AXIS_TEST_ADD_DB_CASE("/meta/musicbrainz/releases-past-the-track-cap", Fixture, NULL,
		test_releases_past_the_track_cap);
	AXIS_TEST_ADD_DB_CASE("/meta/coverart/two-redirects", Fixture, NULL, test_cover_two_redirects);
	AXIS_TEST_ADD_DB_CASE("/meta/coverart/other-host", Fixture, NULL, test_cover_other_host);
	AXIS_TEST_ADD_DB_CASE("/meta/coverart/third-redirect", Fixture, NULL, test_cover_third_redirect);
	AXIS_TEST_ADD_DB_CASE("/meta/coverart/not-an-image", Fixture, NULL, test_cover_not_an_image);
	return g_test_run();
}
