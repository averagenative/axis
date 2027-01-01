/*
 * test-music-soulseek-folder.c - what the people on Soulseek offer, read as
 * releases of one album (task 10.11 and the pure part of 10.12); no database
 * and no slskd
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Each case writes an answer as slskd gives it and reads it by slskd's own
 * parser, so that what reaches the folders is what reaches them in Axis.
 * Every artist, title and user name is made up.
 */

#include <glib.h>
#include <string.h>

#include "modules/music/axis-music-soulseek-folder.h"

#define DIR "Music\\\\Bo Sample\\\\Copperfen Nights"

/* ── The album ──────────────────────────────────────────────────── */

#define N_SONGS 12

static const gchar *const titles[N_SONGS] = { "Lanternfall", "Saltmere Road", "Example Light", "Copper Rain",
	"Winter Jetty", "Harbor Song", "Northern Kiln", "Paper Orchard", "Slow Meridian", "Quarry Birds",
	"Glass Ferry", "Last Tram Home" };

typedef struct
{
	AxisMusicTrackFacts      tracks[N_SONGS];
	AxisMusicTrackFacts      discs[N_SONGS];
	gboolean                 had[N_SONGS];
	AxisMusicSoulseekRelease releases[3];
	AxisMusicSoulseekWanted  wanted;
	AxisMusicRules           rules;
	AxisMusicJudge           judge;
} Album;

/* Twelve songs of 225 seconds each, 2,700 in all: a release on one medium, one
 * on two of six, and a single of its first song. */
static void
album_init(Album *a)
{
	guint i;

	memset(a, 0, sizeof(*a));
	for (i = 0; i < N_SONGS; i++) {
		a->tracks[i].medium = 1;
		a->tracks[i].position = (gint)i + 1;
		a->tracks[i].index = (gint)i + 1;
		a->tracks[i].length_ms = 225000;
		a->tracks[i].title = titles[i];
		a->discs[i] = a->tracks[i];
		a->discs[i].medium = i < 6 ? 1 : 2;
		a->discs[i].position = (gint)(i % 6) + 1;
	}
	for (i = 0; i < 3; i++) {
		AxisMusicReleaseFacts *facts = &a->releases[i].facts;

		facts->title = facts->group_title = "Copperfen Nights";
		facts->artist = "Bo Sample";
		facts->year = facts->first_year = 2011;
		facts->media = i == 1 ? 2 : 1;
		facts->tracks = i == 1 ? a->discs : a->tracks;
		facts->n_tracks = i == 2 ? 1 : N_SONGS;
	}
	a->wanted.releases = a->releases;
	a->wanted.n_releases = 2;
	a->wanted.artist = "Bo Sample";
	a->rules.name = "MP3 first";
	a->rules.n_formats = 4;
	a->rules.formats[0] = AXIS_MUSIC_FORMAT_MP3_V0;
	a->rules.formats[1] = AXIS_MUSIC_FORMAT_MP3_320;
	a->rules.formats[2] = AXIS_MUSIC_FORMAT_FLAC;
	a->rules.formats[3] = AXIS_MUSIC_FORMAT_MP3_V2;
	a->rules.preferred = 2;
	a->judge.rules = &a->rules;
	a->judge.length_ms = 2700000;
	a->judge.discs = 1;
	a->judge.now_us = G_USEC_PER_SEC;
}

/* ── An answer ──────────────────────────────────────────────────── */

static void
add_file(
	GString     *files,
	const gchar *name,	/* as it stands in JSON */
	gint64       size,
	const gchar *claims	/* nullable: more members */
){
	g_string_append_printf(files, "%s{\"filename\":\"%s\",\"size\":%" G_GINT64_FORMAT "%s%s}", files->len > 0 ? "," : "",
		name, size, claims != NULL ? "," : "", claims != NULL ? claims : "");
}

/* The album's songs from @from to @to, "01 - Lanternfall.mp3" and so on. */
static void
add_songs(
	GString     *files,
	const gchar *dir,
	guint        from,
	guint        to,
	guint        first_number,
	const gchar *ext,
	gint64       size,
	const gchar *claims
){
	guint i;

	for (i = from; i < to; i++) {
		g_autofree gchar *name = g_strdup_printf("%s\\\\%02u - %s.%s", dir, first_number + i - from, titles[i], ext);

		add_file(files, name, size, claims);
	}
}

static gchar *
peer_json(
	const gchar *user,
	const gchar *files,
	const gchar *locked,	/* nullable */
	const gchar *more	/* nullable */
){
	return g_strdup_printf("{\"username\":\"%s\",\"hasFreeUploadSlot\":true,\"queueLength\":0,\"uploadSpeed\":1000%s%s,"
		"\"files\":[%s],\"lockedFiles\":[%s]}", user, more != NULL ? "," : "", more != NULL ? more : "", files,
		locked != NULL ? locked : "");
}

static AxisSlskdAnswers *
answers_of(const gchar *peers)
{
	g_autofree gchar *json = g_strdup_printf("[%s]", peers);
	AxisSlskdAnswers *answers = axis_slskd_parse_answers(json, strlen(json));

	g_assert_nonnull(answers);
	return answers;
}

static GPtrArray *
folders_of(const gchar *files)
{
	g_autofree gchar *peer = peer_json("ann_example", files, NULL, NULL);
	g_autoptr(AxisSlskdAnswers) answers = answers_of(peer);

	g_assert_cmpuint(answers->peers->len, ==, 1);
	return axis_music_soulseek_folders(g_ptr_array_index(answers->peers, 0));
}

/* The one folder of @files, fitted to the album. */
static AxisMusicSoulseekFolder *
fitted(
	const Album *album,
	const gchar *files
){
	g_autoptr(GPtrArray) folders = folders_of(files);
	AxisMusicSoulseekFolder *folder;

	g_assert_cmpuint(folders->len, ==, 1);
	folder = g_ptr_array_steal_index(folders, 0);
	axis_music_soulseek_folder_fit(folder, &album->wanted);
	return folder;
}

static void
assert_refused(
	const Album *album,
	const gchar *files,
	const gchar *code
){
	g_autoptr(AxisMusicSoulseekFolder) folder = fitted(album, files);

	g_assert_cmpstr(folder->code, ==, code);
	g_assert_nonnull(folder->refused);
}

static gboolean
judged(
	const Album                   *album,
	const AxisMusicSoulseekFolder *folder,
	AxisMusicJudged               *out,
	gchar                        **text
){
	g_autoptr(AxisQualityVerdict) verdict = axis_quality_verdict_new();

	axis_music_soulseek_folder_judge(folder, &album->judge, verdict, out);
	if (text != NULL)
		*text = verdict->reasons->len > 0 ? g_strdup(((const AxisQualityReason *)g_ptr_array_index(verdict->reasons,
			0))->text) : NULL;
	return verdict->accepted;
}

/* ── 10.11: folders ─────────────────────────────────────────────── */

static void
test_folder_plain(void)
{
	g_autoptr(GString) files = g_string_new(NULL);
	g_autoptr(AxisMusicSoulseekFolder) folder = NULL;
	g_autofree gchar *name = NULL;
	Album album;

	album_init(&album);
	add_songs(files, DIR, 0, N_SONGS, 1, "flac", 30000000, "\"length\":225,\"bitDepth\":16");
	/* (Its cover is neither counted nor fetched, whatever it is called.) */
	add_file(files, DIR "\\\\cover.jpg", 400000, NULL);
	add_file(files, DIR "\\\\" "a\\u0007b.jpg", 400000, NULL);
	folder = fitted(&album, files->str);
	g_assert_null(folder->code);
	g_assert_cmpuint(folder->files->len, ==, N_SONGS);
	g_assert_cmpstr(folder->folder, ==, "Music\\Bo Sample\\Copperfen Nights");
	g_assert_cmpint(folder->size, ==, 12 * G_GINT64_CONSTANT(30000000));
	g_assert_true(folder->whole);
	g_assert_true(folder->claims);
	g_assert_cmpint(folder->format, ==, AXIS_MUSIC_FORMAT_FLAC);
	g_assert_cmpint(((const AxisMusicSoulseekFile *)g_ptr_array_index(folder->files, 4))->track, ==, 5);
	name = axis_music_soulseek_folder_name(folder);
	g_assert_cmpstr(name, ==, "ann_example:Music\\Bo Sample\\Copperfen Nights");
	g_assert_cmpstr(axis_music_soulseek_own_name(folder->folder), ==, "Copperfen Nights");
	g_assert_true(g_str_has_prefix(folder->key, "soulseek:"));
	g_assert_cmpuint(strlen(folder->key), ==, 9 + 64);
}

/* The key tells one user's folder from another's, wherever the two meet. */
static void
test_folder_key(void)
{
	g_autofree gchar *a = axis_music_soulseek_folder_key("ab", "c");
	g_autofree gchar *b = axis_music_soulseek_folder_key("a", "bc");
	g_autofree gchar *again = axis_music_soulseek_folder_key("ab", "c");

	g_assert_cmpstr(a, !=, b);
	g_assert_cmpstr(a, ==, again);
}

static void
test_folder_discs(void)
{
	g_autoptr(GString) files = g_string_new(NULL);
	g_autoptr(AxisMusicSoulseekFolder) folder = NULL;
	const AxisMusicSoulseekPart *part;
	Album album;

	album_init(&album);
	add_songs(files, DIR "\\\\Disc 2", 6, 12, 1, "mp3", 7240000, "\"length\":225,\"bitRate\":256");
	add_songs(files, DIR "\\\\CD1", 0, 6, 1, "mp3", 7240000, "\"length\":225,\"bitRate\":256");
	add_file(files, DIR "\\\\Artwork\\\\front.jpg", 1000, NULL);
	{
		g_autoptr(GPtrArray) folders = folders_of(files->str);

		/* (The release, and the folder of covers.) */
		g_assert_cmpuint(folders->len, ==, 2);
		g_assert_cmpstr(((const AxisMusicSoulseekFolder *)g_ptr_array_index(folders, 1))->code, ==, "no_audio");
		folder = g_ptr_array_steal_index(folders, 0);
	}
	axis_music_soulseek_folder_fit(folder, &album.wanted);
	g_assert_null(folder->code);
	g_assert_cmpstr(folder->folder, ==, "Music\\Bo Sample\\Copperfen Nights");
	g_assert_cmpuint(folder->parts->len, ==, 2);
	part = g_ptr_array_index(folder->parts, 0);
	g_assert_cmpint(part->disc, ==, 1);
	g_assert_cmpstr(part->folder, ==, "Music\\Bo Sample\\Copperfen Nights\\CD1");
	part = g_ptr_array_index(folder->parts, 1);
	g_assert_cmpint(part->disc, ==, 2);
	g_assert_true(folder->whole);
	g_assert_cmpuint(folder->files->len, ==, N_SONGS);
}

static void
test_folder_discs_refused(void)
{
	g_autoptr(GString) twice = g_string_new(NULL);
	g_autoptr(GString) beside = g_string_new(NULL);
	g_autoptr(GString) seven = g_string_new(NULL);
	Album album;
	guint i;

	album_init(&album);
	add_songs(twice, DIR "\\\\CD1", 0, 6, 1, "mp3", 7240000, NULL);
	add_songs(twice, DIR "\\\\CD 1 (Bonus)", 6, 12, 1, "mp3", 7240000, NULL);
	assert_refused(&album, twice->str, "discs");
	add_songs(beside, DIR "\\\\CD1", 0, 6, 1, "mp3", 7240000, NULL);
	add_songs(beside, DIR, 6, 12, 1, "mp3", 7240000, NULL);
	assert_refused(&album, beside->str, "beside");
	for (i = 0; i < 7; i++) {
		g_autofree gchar *dir = g_strdup_printf(DIR "\\\\CD%u", i + 1);

		add_songs(seven, dir, i, i + 1, 1, "mp3", 7240000, NULL);
	}
	assert_refused(&album, seven->str, "discs");
}

/* A song whose name fails, beside the discs' folders, refuses them as any song
 * there does. */
static void
test_folder_hostile_beside(void)
{
	g_autoptr(GString) files = g_string_new(NULL);
	Album album;

	album_init(&album);
	add_songs(files, DIR "\\\\CD1", 0, 6, 1, "mp3", 7240000, NULL);
	add_songs(files, DIR "\\\\CD2", 6, 12, 1, "mp3", 7240000, NULL);
	add_file(files, DIR "\\\\bad\\u0001.mp3", 7240000, NULL);
	assert_refused(&album, files->str, "beside");
}

/* "CD 10 Hits" is an album's own name when it is alone in its folder, and a disc
 * beside another. */
static void
test_folder_titled_disc(void)
{
	static const gchar *const plain[] = { "CD 10", "CD 1 (Bonus)", "Disc 2 - Live" };
	g_autoptr(GString) alone = g_string_new(NULL);
	g_autoptr(GString) two = g_string_new(NULL);
	g_autoptr(AxisMusicSoulseekFolder) album_folder = NULL;
	g_autoptr(AxisMusicSoulseekFolder) discs = NULL;
	Album album;
	guint i;

	album_init(&album);
	add_songs(alone, "Music\\\\CD 10 Hits", 0, N_SONGS, 1, "mp3", 7240000, NULL);
	album_folder = fitted(&album, alone->str);
	g_assert_null(album_folder->code);
	g_assert_cmpstr(album_folder->folder, ==, "Music\\CD 10 Hits");
	g_assert_cmpuint(album_folder->parts->len, ==, 1);
	g_assert_cmpint(((const AxisMusicSoulseekPart *)g_ptr_array_index(album_folder->parts, 0))->disc, ==, 0);
	add_songs(two, DIR "\\\\CD 1 Lights", 0, 6, 1, "mp3", 7240000, NULL);
	add_songs(two, DIR "\\\\CD 2 Shadows", 6, 12, 1, "mp3", 7240000, NULL);
	discs = fitted(&album, two->str);
	g_assert_null(discs->code);
	g_assert_cmpuint(discs->parts->len, ==, 2);
	for (i = 0; i < G_N_ELEMENTS(plain); i++) {
		g_autoptr(GString) files = g_string_new(NULL);
		g_autofree gchar *dir = g_strdup_printf("Music\\\\%s", plain[i]);
		g_autoptr(GPtrArray) folders = NULL;

		add_songs(files, dir, 0, N_SONGS, 1, "mp3", 7240000, NULL);
		folders = folders_of(files->str);
		g_assert_cmpstr(((const AxisMusicSoulseekFolder *)g_ptr_array_index(folders, 0))->folder, ==, "Music");
	}
}

/* No part of a folder is fetched around a file that is not what it seems. */
static void
test_folder_refused(void)
{
	static const struct {
		const gchar *name;
		gint64       size;
		const gchar *code;
	} rows[] = {
		{ DIR "\\\\12 - \\u202egnp.mp3", 7240000, "name" },
		{ DIR "\\\\12 - a\\u0000b.mp3", 7240000, "name" },
		{ DIR "\\\\12 - a\\nb.mp3", 7240000, "name" },
		{ DIR "\\\\12 - a/../b.mp3", 7240000, "name" },
		{ DIR "\\\\12 - Last Tram Home.mp3", 0, "empty" },
		{ DIR "\\\\12 - Last Tram Home.mp3", G_GINT64_CONSTANT(2147483649), "large" },
		{ DIR "\\\\12 - Last Tram Home.flac", 7240000, "mixed" },
		{ DIR "\\\\01 - Lanternfall.mp3", 7240000, "same_name" },
		{ DIR "\\\\01 - LANTERNFALL.MP3", 7240000, "same_name" },
	};
	g_autoptr(GString) base = g_string_new(NULL);
	g_autoptr(GString) nfc = g_string_new(NULL);
	g_autoptr(GString) wma = g_string_new(NULL);
	Album album;
	guint i;

	album_init(&album);
	add_songs(base, DIR, 0, 11, 1, "mp3", 7240000, NULL);
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autoptr(GString) files = g_string_new(base->str);

		add_file(files, rows[i].name, rows[i].size, NULL);
		assert_refused(&album, files->str, rows[i].code);
	}
	/* One name in two forms of Unicode. */
	add_file(nfc, DIR "\\\\Caf\\u00e9.mp3", 7240000, NULL);
	add_file(nfc, DIR "\\\\Cafe\\u0301.mp3", 7240000, NULL);
	assert_refused(&album, nfc->str, "same_name");
	add_songs(wma, DIR, 0, N_SONGS, 1, "wma", 7240000, NULL);
	assert_refused(&album, wma->str, "format");
}

/* A name too long to be told from audio counts as audio; one in another folder
 * refuses that folder alone. */
static void
test_folder_hostile_elsewhere(void)
{
	g_autoptr(GString) files = g_string_new(NULL);
	g_autoptr(GString) longer = g_string_new(NULL);
	g_autofree gchar *many = g_strnfill(1100, 'x');
	g_autofree gchar *name = g_strdup_printf(DIR "\\\\%s", many);
	g_autoptr(GPtrArray) folders = NULL;
	Album album;

	album_init(&album);
	add_songs(files, DIR, 0, N_SONGS, 1, "mp3", 7240000, NULL);
	add_file(files, "Music\\\\Other\\\\bad\\u0001.mp3", 7240000, NULL);
	add_file(files, DIR "\\\\..\\\\up.mp3", 7240000, NULL);
	folders = folders_of(files->str);
	g_assert_cmpuint(folders->len, ==, 2);
	g_assert_null(((const AxisMusicSoulseekFolder *)g_ptr_array_index(folders, 0))->code);
	g_assert_cmpstr(((const AxisMusicSoulseekFolder *)g_ptr_array_index(folders, 1))->code, ==, "name");
	add_songs(longer, DIR, 0, N_SONGS, 1, "mp3", 7240000, NULL);
	add_file(longer, name, 7240000, NULL);
	assert_refused(&album, longer->str, "name");
}

static void
test_folder_locked(void)
{
	g_autoptr(GString) files = g_string_new(NULL);
	g_autoptr(GString) locked = g_string_new(NULL);
	g_autofree gchar *peer = NULL;
	g_autoptr(AxisSlskdAnswers) answers = NULL;
	g_autoptr(GPtrArray) folders = NULL;

	add_songs(files, DIR, 0, 11, 1, "mp3", 7240000, NULL);
	add_songs(locked, DIR, 11, 12, 12, "mp3", 7240000, NULL);
	peer = peer_json("ann_example", files->str, locked->str, NULL);
	answers = answers_of(peer);
	folders = axis_music_soulseek_folders(g_ptr_array_index(answers->peers, 0));
	g_assert_cmpuint(folders->len, ==, 1);
	g_assert_cmpstr(((const AxisMusicSoulseekFolder *)g_ptr_array_index(folders, 0))->code, ==, "locked");
}

static void
test_folder_many(void)
{
	g_autoptr(GString) files = g_string_new(NULL);
	g_autoptr(GString) more = g_string_new(NULL);
	g_autoptr(GString) peer_files = g_string_new(NULL);
	g_autofree gchar *peer = NULL;
	g_autoptr(AxisSlskdAnswers) answers = NULL;
	Album album;
	guint i;

	album_init(&album);
	for (i = 0; i < 201; i++) {
		g_autofree gchar *name = g_strdup_printf(DIR "\\\\%03u.mp3", i);

		add_file(files, name, 7240000, NULL);
	}
	assert_refused(&album, files->str, "many");
	add_songs(more, DIR, 0, N_SONGS, 1, "mp3", 7240000, NULL);
	add_file(more, DIR "\\\\13 - Hidden Song.mp3", 7240000, NULL);
	assert_refused(&album, more->str, "more_songs");
	/* A peer that lists over 2,000 files is left out whole. */
	for (i = 0; i < 2001; i++) {
		g_autofree gchar *name = g_strdup_printf("Music\\\\%u\\\\1.mp3", i);

		add_file(peer_files, name, 7240000, NULL);
	}
	peer = peer_json("ann_example", peer_files->str, NULL, NULL);
	answers = answers_of(peer);
	g_assert_cmpuint(answers->peers->len, ==, 0);
	g_assert_cmpuint(answers->n_left_out, ==, 1);
}

static void
test_folder_slashes(void)
{
	g_autoptr(GString) files = g_string_new(NULL);
	g_autoptr(AxisMusicSoulseekFolder) folder = NULL;
	g_autoptr(GBytes) bytes = NULL;
	Album album;
	guint i;

	album_init(&album);
	for (i = 0; i < N_SONGS; i++) {
		g_autofree gchar *name = g_strdup_printf("music/Copperfen Nights/%02u %s.mp3", i + 1, titles[i]);

		add_file(files, name, 7240000, NULL);
	}
	folder = fitted(&album, files->str);
	g_assert_null(folder->code);
	g_assert_cmpstr(folder->folder, ==, "music/Copperfen Nights");
	bytes = axis_music_soulseek_folder_description(folder, NULL);
	g_assert_nonnull(strstr(g_bytes_get_data(bytes, NULL), "music\\/Copperfen Nights\\/01 Lanternfall.mp3") != NULL ?
		"" : strstr(g_bytes_get_data(bytes, NULL), "music/Copperfen Nights/01 Lanternfall.mp3"));
}

/* ── The fit ────────────────────────────────────────────────────── */

static void
test_fit_part_and_had(void)
{
	g_autoptr(GString) files = g_string_new(NULL);
	g_autoptr(AxisMusicSoulseekFolder) part = NULL;
	g_autoptr(AxisMusicSoulseekFolder) rest = NULL;
	Album album;
	guint i;

	album_init(&album);
	add_songs(files, DIR, 0, 4, 1, "mp3", 7240000, "\"length\":225");
	part = fitted(&album, files->str);
	g_assert_null(part->code);
	g_assert_false(part->whole);
	/* The same four are the whole of what an album lacks that has the rest. */
	for (i = 4; i < N_SONGS; i++)
		album.had[i] = TRUE;
	album.releases[0].had = album.releases[1].had = album.had;
	rest = fitted(&album, files->str);
	g_assert_null(rest->code);
	g_assert_true(rest->whole);
}

static void
test_fit_other_album(void)
{
	g_autoptr(GString) lengths = g_string_new(NULL);
	g_autoptr(GString) names = g_string_new(NULL);
	Album album;
	guint i;

	album_init(&album);
	/* The album's names over songs of other lengths. */
	add_songs(lengths, DIR, 0, N_SONGS, 1, "mp3", 7240000, "\"length\":400");
	assert_refused(&album, lengths->str, "no_fit");
	for (i = 0; i < N_SONGS; i++) {
		g_autofree gchar *name = g_strdup_printf(DIR "\\\\%02u - Nothing Like It %c.mp3", i + 1, 'A' + (gint)i);

		add_file(names, name, 7240000, "\"length\":100");
	}
	assert_refused(&album, names->str, "no_fit");
}

/* One song over among eleven of the album's: the fit leaves no file over. */
static void
test_fit_one_over(void)
{
	g_autoptr(GString) files = g_string_new(NULL);
	Album album;

	album_init(&album);
	add_songs(files, DIR, 0, N_SONGS - 1, 1, "mp3", 7240000, "\"length\":225");
	add_file(files, DIR "\\\\Another Evening Entirely.mp3", 24000000, "\"length\":900");
	assert_refused(&album, files->str, "no_fit");
}

/* ── The rate ───────────────────────────────────────────────────── */

/* The worked examples of design.md section 15: twelve files of 2,700 seconds. */
static void
test_rate_examples(void)
{
	static const struct {
		gint64           total;
		const gchar     *claims;
		gdouble          size;
		gdouble          rate;
		AxisMusicFormat  format;
		gboolean         accepted;
		gboolean         preferred;
	} rows[] = {
		/* V0 at a mean of 256, its tags 40 KB a file. */
		{ 86880000, "\"bitRate\":256,\"length\":225", 257.4, 256.0, AXIS_MUSIC_FORMAT_MP3_V0, TRUE, TRUE },
		{ 86880000, "\"length\":225", 257.4, 257.4, AXIS_MUSIC_FORMAT_MP3_V0, TRUE, TRUE },
		{ 86880000, "\"bitRate\":128", 257.4, 257.4, AXIS_MUSIC_FORMAT_MP3_V0, TRUE, TRUE },
		{ 86880000, "\"bitRate\":320", 257.4, 257.4, AXIS_MUSIC_FORMAT_MP3_V0, TRUE, TRUE },
		/* 128 kbit/s that says it is 320. */
		{ 43680000, "\"bitRate\":320", 129.4, 129.4, AXIS_MUSIC_FORMAT_MP3, FALSE, FALSE },
		/* V2 with a cover of a megabyte in each file. */
		{ 76125000, "\"bitRate\":190,\"isVariableBitRate\":true", 225.6, 190.0, AXIS_MUSIC_FORMAT_MP3, TRUE, FALSE },
		{ 76125000, NULL, 225.6, 225.6, AXIS_MUSIC_FORMAT_MP3_V0, TRUE, TRUE },
		/* 320, and one that is stated variable. */
		{ 108500000, "\"bitRate\":320,\"isVariableBitRate\":false", 321.5, 320.0, AXIS_MUSIC_FORMAT_MP3_320, TRUE, TRUE },
		{ 108500000, "\"bitRate\":320,\"isVariableBitRate\":true", 321.5, 320.0, AXIS_MUSIC_FORMAT_MP3_V0, TRUE, TRUE },
	};
	Album album;
	guint i;

	album_init(&album);
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autoptr(GString) files = g_string_new(NULL);
		g_autoptr(AxisMusicSoulseekFolder) folder = NULL;
		g_autofree gchar *text = NULL;
		AxisMusicJudged out;

		add_songs(files, DIR, 0, N_SONGS, 1, "mp3", rows[i].total / N_SONGS, rows[i].claims);
		folder = fitted(&album, files->str);
		g_assert_null(folder->code);
		g_assert_cmpfloat_with_epsilon(folder->rate_size, rows[i].size, 0.06);
		g_assert_cmpfloat_with_epsilon(folder->rate, rows[i].rate, 0.06);
		g_assert_cmpint(folder->format, ==, rows[i].format);
		g_assert_cmpint(judged(&album, folder, &out, &text), ==, rows[i].accepted);
		g_assert_cmpint(out.preferred, ==, rows[i].preferred);
		if (!rows[i].accepted)
			g_assert_cmpstr(text, ==, "its size gives 129 kbit/s; its peer says 320");
	}
}

/* One quiet song changes nothing, and a song of no known length gives no
 * class. */
static void
test_rate_album(void)
{
	g_autoptr(GString) files = g_string_new(NULL);
	g_autoptr(AxisMusicSoulseekFolder) folder = NULL;
	g_autoptr(AxisMusicSoulseekFolder) unknown = NULL;
	AxisMusicJudged out;
	Album album;

	album_init(&album);
	add_songs(files, DIR, 0, 1, 1, "mp3", 5765625, "\"bitRate\":205");
	add_songs(files, DIR, 1, N_SONGS, 2, "mp3", 7330000, "\"bitRate\":260");
	folder = fitted(&album, files->str);
	g_assert_cmpint(folder->format, ==, AXIS_MUSIC_FORMAT_MP3_V0);
	album.tracks[3].length_ms = album.discs[3].length_ms = -1;
	unknown = fitted(&album, files->str);
	g_assert_null(unknown->code);
	g_assert_cmpfloat(unknown->rate_size, ==, 0);
	g_assert_cmpint(unknown->format, ==, AXIS_MUSIC_FORMAT_MP3);
	album.judge.length_ms = 0;
	g_assert_true(judged(&album, unknown, &out, NULL));
	g_assert_false(out.preferred);
}

static void
test_rate_lossless(void)
{
	static const struct {
		const gchar     *ext;
		const gchar     *claims;
		gint64           size;
		AxisMusicFormat  format;
	} rows[] = {
		{ "flac", "\"bitDepth\":24", 30000000, AXIS_MUSIC_FORMAT_FLAC_24 },
		{ "flac", "\"bitDepth\":16", 30000000, AXIS_MUSIC_FORMAT_FLAC },
		{ "flac", NULL, 30000000, AXIS_MUSIC_FORMAT_FLAC },
		{ "flac", NULL, 45000000, AXIS_MUSIC_FORMAT_FLAC_24 },	/* 1,600 kbit/s */
		{ "m4a", "\"bitDepth\":16", 30000000, AXIS_MUSIC_FORMAT_ALAC },
		{ "m4a", "\"bitDepth\":24", 30000000, AXIS_MUSIC_FORMAT_ALAC_24 },
		{ "m4a", "\"bitRate\":256", 7240000, AXIS_MUSIC_FORMAT_AAC },
		{ "ogg", NULL, 7240000, AXIS_MUSIC_FORMAT_VORBIS },
		{ "opus", NULL, 3800000, AXIS_MUSIC_FORMAT_OPUS },
		{ "wv", NULL, 30000000, AXIS_MUSIC_FORMAT_WAVPACK },
		{ "ape", NULL, 30000000, AXIS_MUSIC_FORMAT_APE },
		{ "wav", NULL, 39700000, AXIS_MUSIC_FORMAT_WAV },
	};
	Album album;
	guint i;

	album_init(&album);
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autoptr(GString) files = g_string_new(NULL);
		g_autoptr(AxisMusicSoulseekFolder) folder = NULL;
		AxisMusicJudged out;

		add_songs(files, DIR, 0, N_SONGS, 1, rows[i].ext, rows[i].size, rows[i].claims);
		folder = fitted(&album, files->str);
		g_assert_null(folder->code);
		g_assert_cmpint(folder->format, ==, rows[i].format);
		/* (The judge reads the format that the folder has.) */
		(void)judged(&album, folder, &out, NULL);
		g_assert_cmpint(out.format, ==, rows[i].format);
	}
}

/* ── The profile's words ────────────────────────────────────────── */

static void
test_words(void)
{
	g_autoptr(GPtrArray) words = g_ptr_array_new();
	g_autoptr(GString) above = g_string_new(NULL);
	g_autoptr(GString) own = g_string_new(NULL);
	g_autoptr(AxisMusicSoulseekFolder) a = NULL;
	g_autoptr(AxisMusicSoulseekFolder) b = NULL;
	AxisMusicJudged out;
	Album album;

	album_init(&album);
	g_ptr_array_add(words, (gpointer)"live");
	g_ptr_array_add(words, (gpointer)"ann example");
	album.rules.refused_words = words;
	add_songs(above, "Live Bootlegs\\\\Copperfen Nights", 0, N_SONGS, 1, "mp3", 7240000, NULL);
	a = fitted(&album, above->str);
	g_assert_true(judged(&album, a, &out, NULL));
	add_songs(own, "Music\\\\Copperfen Nights Live", 0, N_SONGS, 1, "mp3", 7240000, NULL);
	b = fitted(&album, own->str);
	g_assert_false(judged(&album, b, &out, NULL));
}

/* ── 10.12: the order ───────────────────────────────────────────── */

static void
test_order(void)
{
	static const AxisMusicSoulseekBy keys[] = { AXIS_MUSIC_SOULSEEK_BY_SPEED, AXIS_MUSIC_SOULSEEK_BY_QUEUE,
		AXIS_MUSIC_SOULSEEK_BY_SLOT, AXIS_MUSIC_SOULSEEK_BY_CLAIMS, AXIS_MUSIC_SOULSEEK_BY_FIT,
		AXIS_MUSIC_SOULSEEK_BY_WHOLE };
	AxisMusicSoulseekFolder a;
	AxisMusicSoulseekFolder b;
	AxisMusicSoulseekBy by;
	guint i;

	memset(&a, 0, sizeof(a));
	a.key = (gchar *)"b";
	b = a;
	b.key = (gchar *)"a";
	g_assert_cmpint(axis_music_soulseek_folder_compare(&a, &b, &by), >, 0);
	g_assert_cmpint(by, ==, AXIS_MUSIC_SOULSEEK_BY_NOTHING);
	/* Each key outweighs every one before it: @a and @b win by turns. */
	for (i = 0; i < G_N_ELEMENTS(keys); i++) {
		AxisMusicSoulseekFolder *best = i % 2 == 0 ? &a : &b;
		AxisMusicSoulseekFolder *other = i % 2 == 0 ? &b : &a;

		switch (keys[i]) {
		case AXIS_MUSIC_SOULSEEK_BY_SPEED: best->speed = 9; break;
		case AXIS_MUSIC_SOULSEEK_BY_QUEUE: other->queue_length = 3; break;
		case AXIS_MUSIC_SOULSEEK_BY_SLOT: best->free_slot = TRUE; break;
		case AXIS_MUSIC_SOULSEEK_BY_CLAIMS: best->claims = TRUE; break;
		case AXIS_MUSIC_SOULSEEK_BY_FIT: other->fit = 0.1; break;
		default: best->whole = TRUE; break;
		}
		g_assert_cmpint(axis_music_soulseek_folder_compare(best, other, &by), <, 0);
		g_assert_cmpint(by, ==, keys[i]);
		g_assert_cmpint(axis_music_soulseek_folder_compare(other, best, NULL), >, 0);
	}
}

static void
test_choose(void)
{
	g_autoptr(GString) peers = g_string_new(NULL);
	g_autoptr(GHashTable) counts = g_hash_table_new(g_str_hash, g_str_equal);
	g_autoptr(AxisSlskdAnswers) answers = NULL;
	g_autoptr(GPtrArray) chosen = NULL;
	Album album;
	guint i;

	album_init(&album);
	for (i = 0; i < 13; i++) {
		g_autoptr(GString) files = g_string_new(NULL);
		g_autofree gchar *user = g_strdup_printf("user%02u", i);
		g_autofree gchar *speed = g_strdup_printf("\"extra\":1,\"uploadSpeed\":%u", i);
		g_autofree gchar *peer = NULL;

		/* (A second folder of each, of a format that comes later.) */
		add_songs(files, "Lossless\\\\Copperfen Nights", 0, N_SONGS, 1, "flac", 30000000, NULL);
		if (i != 12)
			add_songs(files, DIR, 0, N_SONGS, 1, "mp3", i == 11 ? 3640000 : 7240000, NULL);
		add_file(files, "Talks\\\\1.mp3", 7240000, NULL);
		add_file(files, "Talks\\\\2\\u0001.mp3", 7240000, NULL);
		peer = peer_json(user, files->str, NULL, NULL);
		g_string_append_printf(peers, "%s%s", i > 0 ? "," : "", peer);
	}
	answers = answers_of(peers->str);
	chosen = axis_music_soulseek_folders_choose(answers, &album.wanted, &album.judge, counts);
	g_assert_cmpuint(chosen->len, ==, AXIS_MUSIC_SOULSEEK_MAX_FOLDERS);
	for (i = 0; i < chosen->len; i++) {
		const AxisMusicSoulseekFolder *folder = g_ptr_array_index(chosen, i);
		guint k;

		/* (A peer whose MP3s are too small is taken for its FLACs, and comes
		 * after every preferred folder: none of the two is among ten.) */
		g_assert_cmpint(folder->format, ==, AXIS_MUSIC_FORMAT_MP3_V0);
		for (k = 0; k < i; k++)
			g_assert_cmpstr(folder->user, !=, ((const AxisMusicSoulseekFolder *)g_ptr_array_index(chosen, k))->user);
	}
	g_assert_cmpuint(GPOINTER_TO_UINT(g_hash_table_lookup(counts, "name")), ==, 13);
}

/* One that only the profile refuses is listed, after those it takes. */
static void
test_choose_refused_last(void)
{
	g_autoptr(GString) small = g_string_new(NULL);
	g_autoptr(GString) good = g_string_new(NULL);
	g_autofree gchar *a = NULL;
	g_autofree gchar *b = NULL;
	g_autofree gchar *both = NULL;
	g_autoptr(AxisSlskdAnswers) answers = NULL;
	g_autoptr(GPtrArray) chosen = NULL;
	Album album;

	album_init(&album);
	add_songs(small, DIR, 0, N_SONGS, 1, "mp3", 3640000, "\"bitRate\":320");
	add_songs(good, DIR, 0, N_SONGS, 1, "flac", 30000000, NULL);
	a = peer_json("user1", small->str, NULL, NULL);
	b = peer_json("user2", good->str, NULL, NULL);
	both = g_strdup_printf("%s,%s", a, b);
	answers = answers_of(both);
	chosen = axis_music_soulseek_folders_choose(answers, &album.wanted, &album.judge, NULL);
	g_assert_cmpuint(chosen->len, ==, 2);
	g_assert_cmpstr(((const AxisMusicSoulseekFolder *)g_ptr_array_index(chosen, 0))->user, ==, "user2");
	g_assert_cmpstr(((const AxisMusicSoulseekFolder *)g_ptr_array_index(chosen, 1))->user, ==, "user1");
}

/* And so does one of a better format that has a refused word. */
static void
test_choose_refused_better(void)
{
	g_autoptr(GPtrArray) words = g_ptr_array_new();
	g_autoptr(GString) live = g_string_new(NULL);
	g_autoptr(GString) good = g_string_new(NULL);
	g_autofree gchar *a = NULL;
	g_autofree gchar *b = NULL;
	g_autofree gchar *both = NULL;
	g_autoptr(AxisSlskdAnswers) answers = NULL;
	g_autoptr(GPtrArray) chosen = NULL;
	Album album;

	album_init(&album);
	g_ptr_array_add(words, (gpointer)"live");
	album.rules.refused_words = words;
	add_songs(live, "Music\\\\Copperfen Nights Live", 0, N_SONGS, 1, "mp3", 7240000, NULL);
	add_songs(good, DIR, 0, N_SONGS, 1, "flac", 30000000, NULL);
	a = peer_json("user1", live->str, NULL, NULL);
	b = peer_json("user2", good->str, NULL, NULL);
	both = g_strdup_printf("%s,%s", a, b);
	answers = answers_of(both);
	chosen = axis_music_soulseek_folders_choose(answers, &album.wanted, &album.judge, NULL);
	g_assert_cmpuint(chosen->len, ==, 2);
	g_assert_cmpstr(((const AxisMusicSoulseekFolder *)g_ptr_array_index(chosen, 0))->user, ==, "user2");
}

/* Long names of many songs: what is stored stays within its bound. */
static void
test_choose_text_bound(void)
{
	enum { MANY = 100 };
	g_autofree AxisMusicTrackFacts *tracks = g_new0(AxisMusicTrackFacts, MANY);
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GString) peers = g_string_new(NULL);
	g_autoptr(AxisSlskdAnswers) answers = NULL;
	g_autoptr(GPtrArray) chosen = NULL;
	gsize text = 0;
	Album album;
	guint i;
	guint k;

	album_init(&album);
	for (i = 0; i < MANY; i++) {
		g_autofree gchar *long_name = g_strnfill(150, 'a' + (gchar)(i % 26));

		g_ptr_array_add(names, g_strdup_printf("Song %u %s", i + 1, long_name));
		tracks[i].medium = 1;
		tracks[i].position = tracks[i].index = (gint)i + 1;
		tracks[i].length_ms = 225000;
		tracks[i].title = g_ptr_array_index(names, i);
	}
	album.releases[0].facts.tracks = tracks;
	album.releases[0].facts.n_tracks = MANY;
	album.wanted.n_releases = 1;
	album.judge.length_ms = MANY * 225000;
	for (k = 0; k < 9; k++) {
		g_autoptr(GString) files = g_string_new(NULL);
		g_autofree gchar *user = g_strdup_printf("user%u", k);
		g_autofree gchar *peer = NULL;

		for (i = 0; i < MANY; i++) {
			g_autofree gchar *name = g_strdup_printf(DIR "\\\\%02u - %s.mp3", i + 1, (const gchar *)g_ptr_array_index(names, i));

			add_file(files, name, 7240000, NULL);
		}
		peer = peer_json(user, files->str, NULL, NULL);
		g_string_append_printf(peers, "%s%s", k > 0 ? "," : "", peer);
	}
	answers = answers_of(peers->str);
	g_assert_cmpuint(answers->peers->len, ==, 9);
	chosen = axis_music_soulseek_folders_choose(answers, &album.wanted, &album.judge, NULL);
	for (i = 0; i < chosen->len; i++) {
		g_autofree gchar *parts = axis_music_soulseek_parts_json(g_ptr_array_index(chosen, i));
		g_autofree gchar *files = axis_music_soulseek_files_json(g_ptr_array_index(chosen, i));

		text += strlen(parts) + strlen(files);
	}
	g_test_message("%u folders, %" G_GSIZE_FORMAT " bytes", chosen->len, text);
	g_assert_cmpuint(chosen->len, >, 0);
	g_assert_cmpuint(chosen->len, <, 9);
	g_assert_cmpuint(text, <=, AXIS_MUSIC_SOULSEEK_MAX_TEXT);
}

/* ── The listing, and what is stored and sent ───────────────────── */

static GPtrArray *
listing_of(
	const gchar *folder,
	const gchar *files
){
	g_autofree gchar *json = g_strdup_printf("[{\"name\":\"%s\",\"files\":[%s]}]", folder, files);
	GPtrArray *listings = axis_slskd_parse_listing(json, strlen(json));

	g_assert_nonnull(listings);
	return listings;
}

static void
add_own(
	GString *files,
	guint    from,
	guint    to
){
	guint i;

	for (i = from; i < to; i++) {
		g_autofree gchar *name = g_strdup_printf("%02u - %s.mp3", i + 1, titles[i]);

		add_file(files, name, 7240000, NULL);
	}
}

static void
test_listed(void)
{
	g_autoptr(GString) four = g_string_new(NULL);
	g_autoptr(GString) all = g_string_new(NULL);
	g_autoptr(GString) few = g_string_new(NULL);
	g_autoptr(GString) bad = g_string_new(NULL);
	g_autoptr(AxisMusicSoulseekFolder) folder = NULL;
	g_autoptr(AxisMusicSoulseekFolder) whole = NULL;
	g_autoptr(AxisMusicSoulseekFolder) part = NULL;
	g_autoptr(AxisMusicSoulseekFolder) other = NULL;
	g_autoptr(AxisMusicSoulseekFolder) hostile = NULL;
	g_autoptr(GPtrArray) a = NULL;
	g_autoptr(GPtrArray) b = NULL;
	g_autoptr(GPtrArray) c = NULL;
	g_autoptr(GPtrArray) d = NULL;
	Album album;

	album_init(&album);
	add_songs(four, DIR, 0, 4, 1, "mp3", 7240000, NULL);
	folder = fitted(&album, four->str);
	folder->id = 7;
	add_own(all, 0, N_SONGS);
	a = listing_of(DIR, all->str);
	whole = axis_music_soulseek_folder_listed(folder, a, &album.wanted);
	g_assert_null(whole->code);
	g_assert_true(whole->whole);
	g_assert_cmpint(whole->id, ==, 7);
	g_assert_cmpstr(whole->key, ==, folder->key);
	add_own(few, 0, 5);
	b = listing_of(DIR, few->str);
	part = axis_music_soulseek_folder_listed(folder, b, &album.wanted);
	g_assert_cmpstr(part->code, ==, "part");
	c = listing_of("Music\\\\Elsewhere", all->str);
	other = axis_music_soulseek_folder_listed(folder, c, &album.wanted);
	g_assert_cmpstr(other->code, ==, "other_folder");
	g_string_append(bad, all->str);
	add_file(bad, "..\\\\..\\\\x.mp3", 7240000, NULL);
	d = listing_of(DIR, bad->str);
	hostile = axis_music_soulseek_folder_listed(folder, d, &album.wanted);
	g_assert_cmpstr(hostile->code, ==, "name");
}

static void
test_stored_and_sent(void)
{
	g_autoptr(GString) files = g_string_new(NULL);
	g_autoptr(AxisMusicSoulseekFolder) folder = NULL;
	g_autoptr(AxisMusicSoulseekFolder) again = NULL;
	g_autoptr(AxisMusicSoulseekFolder) one = NULL;
	g_autoptr(AxisSlskdDescription) description = NULL;
	g_autoptr(GBytes) bytes = NULL;
	g_autofree gchar *parts = NULL;
	g_autofree gchar *stored = NULL;
	g_autofree gchar *back = NULL;
	g_autofree gchar *ref = NULL;
	g_autofree gchar *problem = NULL;
	const AxisSlskdPart *part;
	gsize length;
	const gchar *data;
	Album album;

	album_init(&album);
	add_songs(files, DIR "\\\\CD1", 0, 6, 1, "mp3", 7240000, "\"bitRate\":256,\"length\":225,\"isVariableBitRate\":true");
	add_songs(files, DIR "\\\\CD2", 6, 12, 1, "mp3", 7240000, NULL);
	folder = fitted(&album, files->str);
	g_assert_null(folder->code);
	parts = axis_music_soulseek_parts_json(folder);
	stored = axis_music_soulseek_files_json(folder);
	again = axis_music_soulseek_folder_read(folder->user, folder->folder, parts, stored);
	g_assert_nonnull(again);
	back = axis_music_soulseek_files_json(again);
	g_assert_cmpstr(back, ==, stored);
	g_assert_cmpint(again->size, ==, folder->size);
	/* What does not hold to the rules is no folder. */
	g_assert_null(axis_music_soulseek_folder_read("a/b", folder->folder, parts, stored));
	g_assert_null(axis_music_soulseek_folder_read(folder->user, "a\\..\\b", parts, stored));
	g_assert_null(axis_music_soulseek_folder_read(folder->user, folder->folder, parts,
		"[{\"name\":\"..\",\"part\":0,\"size\":1}]"));
	g_assert_null(axis_music_soulseek_folder_read(folder->user, folder->folder, parts,
		"[{\"name\":\"a\\u0001.mp3\",\"part\":0,\"size\":1}]"));
	g_assert_nonnull(one = axis_music_soulseek_folder_read(folder->user, folder->folder, parts,
		"[{\"name\":\"a.mp3\",\"part\":0,\"size\":1}]"));
	g_assert_null(axis_music_soulseek_folder_read(folder->user, folder->folder,
		"[{\"disc\":1,\"folder\":\"a\",\"separator\":\"/\"},{\"disc\":2,\"folder\":\"a\\\\..\\\\b\",\"separator\":\"/\"}]",
		"[{\"name\":\"a.mp3\",\"part\":0,\"size\":1}]"));
	g_assert_null(axis_music_soulseek_folder_read(folder->user, folder->folder, parts,
		"[{\"name\":\"a\\\\b.mp3\",\"part\":0,\"size\":1}]"));
	g_assert_null(axis_music_soulseek_folder_read(folder->user, folder->folder, parts,
		"[{\"name\":\"a.mp3\",\"part\":2,\"size\":1}]"));
	g_assert_null(axis_music_soulseek_folder_read(folder->user, folder->folder, parts,
		"[{\"name\":\"a.mp3\",\"part\":0,\"size\":0}]"));
	bytes = axis_music_soulseek_folder_description(again, NULL);
	data = g_bytes_get_data(bytes, &length);
	description = axis_slskd_description_parse(data, length, &problem);
	g_assert_cmpstr(problem, ==, NULL);
	g_assert_nonnull(description);
	g_assert_cmpstr(description->user, ==, "ann_example");
	g_assert_cmpuint(description->parts->len, ==, 2);
	part = g_ptr_array_index(description->parts, 1);
	g_assert_cmpuint(part->disc, ==, 2);
	g_assert_cmpuint(part->names->len, ==, 6);
	g_assert_cmpstr(g_ptr_array_index(part->names, 0), ==,
		"Music\\Bo Sample\\Copperfen Nights\\CD2\\01 - Northern Kiln.mp3");
	ref = axis_slskd_description_ref(description);
	g_assert_cmpuint(strlen(ref), <=, 255);
}

static void
test_name_cut(void)
{
	AxisMusicSoulseekFolder folder;
	g_autofree gchar *above = g_strnfill(190, 'a');
	g_autofree gchar *path = g_strdup_printf("%s\\%s\\Copperfen Nights", above, above);
	g_autofree gchar *name = NULL;

	memset(&folder, 0, sizeof(folder));
	folder.user = (gchar *)"ann_example";
	folder.folder = path;
	name = axis_music_soulseek_folder_name(&folder);
	g_assert_cmpint(g_utf8_strlen(name, -1), ==, AXIS_MUSIC_SOULSEEK_NAME_CHARS);
	g_assert_true(g_str_has_prefix(name, "ann_example:..."));
	g_assert_true(g_str_has_suffix(name, "\\Copperfen Nights"));
}

static void
test_format_keys(void)
{
	guint i;

	for (i = AXIS_MUSIC_FORMAT_NONE + 1; i < AXIS_MUSIC_N_FORMATS; i++) {
		g_autofree gchar *key = axis_music_format_key((AxisMusicFormat)i);

		g_assert_true(g_regex_match_simple("^[a-z0-9_]{1,40}$", key, 0, 0));
		g_assert_cmpint(axis_music_format_from_key(key), ==, i);
	}
	g_assert_cmpint(axis_music_format_from_key("none"), ==, AXIS_MUSIC_FORMAT_NONE);
	g_assert_cmpint(axis_music_format_from_key(NULL), ==, AXIS_MUSIC_FORMAT_NONE);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/music/soulseek-folder/plain", test_folder_plain);
	g_test_add_func("/music/soulseek-folder/key", test_folder_key);
	g_test_add_func("/music/soulseek-folder/discs", test_folder_discs);
	g_test_add_func("/music/soulseek-folder/discs-refused", test_folder_discs_refused);
	g_test_add_func("/music/soulseek-folder/hostile-beside", test_folder_hostile_beside);
	g_test_add_func("/music/soulseek-folder/titled-disc", test_folder_titled_disc);
	g_test_add_func("/music/soulseek-folder/refused", test_folder_refused);
	g_test_add_func("/music/soulseek-folder/hostile-elsewhere", test_folder_hostile_elsewhere);
	g_test_add_func("/music/soulseek-folder/locked", test_folder_locked);
	g_test_add_func("/music/soulseek-folder/many", test_folder_many);
	g_test_add_func("/music/soulseek-folder/slashes", test_folder_slashes);
	g_test_add_func("/music/soulseek-folder/part-and-had", test_fit_part_and_had);
	g_test_add_func("/music/soulseek-folder/other-album", test_fit_other_album);
	g_test_add_func("/music/soulseek-folder/one-over", test_fit_one_over);
	g_test_add_func("/music/soulseek-folder/choose-refused-better", test_choose_refused_better);
	g_test_add_func("/music/soulseek-folder/choose-text-bound", test_choose_text_bound);
	g_test_add_func("/music/soulseek-folder/rate-examples", test_rate_examples);
	g_test_add_func("/music/soulseek-folder/rate-album", test_rate_album);
	g_test_add_func("/music/soulseek-folder/formats", test_rate_lossless);
	g_test_add_func("/music/soulseek-folder/words", test_words);
	g_test_add_func("/music/soulseek-folder/order", test_order);
	g_test_add_func("/music/soulseek-folder/choose", test_choose);
	g_test_add_func("/music/soulseek-folder/choose-refused-last", test_choose_refused_last);
	g_test_add_func("/music/soulseek-folder/listed", test_listed);
	g_test_add_func("/music/soulseek-folder/stored-and-sent", test_stored_and_sent);
	g_test_add_func("/music/soulseek-folder/name-cut", test_name_cut);
	g_test_add_func("/music/soulseek-folder/format-keys", test_format_keys);
	return g_test_run();
}
