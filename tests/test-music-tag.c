/*
 * test-music-tag.c - the tag writer of the Music module with ffmpeg
 * (add-music-module, stage 1c, tasks 3.2, 3.43, 3.70, 3.72 to 3.74): what
 * it writes into each container, the commands it builds from hostile words,
 * how it reads ffprobe's answers, its proof, and what it does with files it
 * must not write, under the sandbox where this machine has it
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (music): An album is tagged; An M4A album; The audio
 * changed; ffmpeg cannot run.  (helper-sandbox): What the writer may do; A
 * hostile file; Hostile words.
 *
 * The audio is silence made at test time by tests/tools/make-music-album.sh
 * and ffmpeg; the tests that run ffmpeg skip without it.  Every title, name
 * and id is made up.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <gio/gio.h>

#include "axis-test-sandbox.h"
#include "modules/music/axis-music-tag.h"
#include "probe/axis-sandbox.h"

#define RELEASE "c1000000-0000-4000-8000-000000000001"
#define GROUP "b1000000-0000-4000-8000-000000000001"
#define RECORDING "e1000000-0000-4000-8000-000000000004"
#define TRACK_ID "d1000000-0000-4000-8000-000000000004"
#define ARTIST_ID "a1000000-0000-4000-8000-000000000001"

/* Whether the sandbox is enforced on this machine (main()). */
static gboolean enforced;

/* ── Values and commands ────────────────────────────────────────── */

static void
test_clean(void)
{
	static const gchar bad_utf8[] = { 'O', 'k', (gchar)0xc3, '(', 0 };
	g_autofree gchar *controls = axis_music_tag_clean("Lantern\nWeather\t\r\x1b[31m\x7f");
	g_autofree gchar *bidi = axis_music_tag_clean("\xe2\x80\xaeLow Fen\xe2\x81\xa6 Light\xe2\x80\x8f");
	g_autofree gchar *c1 = axis_music_tag_clean("Harbour\xc2\x85 Clerk");
	g_autofree gchar *blank = axis_music_tag_clean("  \n\t ");
	g_autofree gchar *dash = axis_music_tag_clean("-i /etc/passwd");
	g_autofree gchar *equals = axis_music_tag_clean("a=b;c=d");
	g_autoptr(GString) long_text = g_string_new(NULL);
	g_autofree gchar *cut = NULL;
	guint i;

	g_assert_cmpstr(controls, ==, "LanternWeather[31m");
	g_assert_cmpstr(bidi, ==, "Low Fen Light");
	g_assert_cmpstr(c1, ==, "Harbour Clerk");
	g_assert_null(blank);
	g_assert_null(axis_music_tag_clean(NULL));
	g_assert_null(axis_music_tag_clean(bad_utf8));
	/* A dash or an equals sign is a word like another: it is never an
	 * option (it follows "key=" in one argument). */
	g_assert_cmpstr(dash, ==, "-i /etc/passwd");
	g_assert_cmpstr(equals, ==, "a=b;c=d");
	/* Cut at the cap, never inside a character. */
	for (i = 0; i < 600; i++)
		g_string_append(long_text, "\xc3\xa9");
	cut = axis_music_tag_clean(long_text->str);
	g_assert_cmpuint(strlen(cut), <=, AXIS_MUSIC_TAG_VALUE_MAX);
	g_assert_cmpuint(strlen(cut), >=, AXIS_MUSIC_TAG_VALUE_MAX - 1);
	g_assert_true(g_utf8_validate(cut, -1, NULL));
}

static void
test_validators(void)
{
	g_assert_true(axis_music_tag_uuid_valid(RELEASE));
	g_assert_false(axis_music_tag_uuid_valid("C1000000-0000-4000-8000-000000000001"));
	g_assert_false(axis_music_tag_uuid_valid("c1000000-0000-4000-8000-00000000000"));
	g_assert_false(axis_music_tag_uuid_valid("c1000000-0000-4000-8000-0000000000012"));
	g_assert_false(axis_music_tag_uuid_valid("c1000000x0000-4000-8000-000000000001"));
	g_assert_false(axis_music_tag_uuid_valid(NULL));
	g_assert_true(axis_music_tag_date_valid("2019"));
	g_assert_true(axis_music_tag_date_valid("2019-03"));
	g_assert_true(axis_music_tag_date_valid("2019-03-21"));
	g_assert_false(axis_music_tag_date_valid("0999"));
	g_assert_false(axis_music_tag_date_valid("2019-13"));
	g_assert_false(axis_music_tag_date_valid("2019-03-32"));
	g_assert_false(axis_music_tag_date_valid("2019-3-1"));
	g_assert_false(axis_music_tag_date_valid("-2019"));
	g_assert_false(axis_music_tag_date_valid(NULL));
}

/* Made-up fields, every one set. */
static void
fields_fill(AxisMusicTagFields *f)
{
	memset(f, 0, sizeof(*f));
	f->title = g_strdup("A Quiet Orchard");
	f->artist = g_strdup("Bo Sample");
	f->album_artist = g_strdup("Bo Sample");
	f->album = g_strdup("Copperfen Nights");
	f->track = 4;
	f->track_total = 12;
	f->disc = 1;
	f->disc_total = 2;
	f->date = g_strdup("2019-03");
	f->original_date = g_strdup("2018-11-02");
	f->release_id = g_strdup(RELEASE);
	f->group_id = g_strdup(GROUP);
	f->recording_id = g_strdup(RECORDING);
	f->release_track_id = g_strdup(TRACK_ID);
	f->artist_id = g_strdup(ARTIST_ID);
	f->album_artist_id = g_strdup(ARTIST_ID);
	f->release_type = g_strdup("Album");
	f->release_status = g_strdup("Official");
	f->media = g_strdup("CD");
	f->barcode = g_strdup("0000000000017");
	f->catalogue = g_strdup("EX-001");
	f->label = g_strdup("Example Records");
	f->compilation = FALSE;
}

static const gchar *
pair_value(
	GPtrArray   *pairs,
	const gchar *key,
	gboolean    *found
){
	guint i;

	*found = FALSE;
	for (i = 0; i < pairs->len; i++) {
		const AxisMusicTagPair *pair = g_ptr_array_index(pairs, i);

		if (strcmp(pair->key, key) == 0) {
			*found = TRUE;
			return pair->value;
		}
	}
	return NULL;
}

static void
test_pairs(void)
{
	AxisMusicTagFields f;
	g_autoptr(GPtrArray) mp3 = NULL;
	g_autoptr(GPtrArray) flac = NULL;
	g_autoptr(GPtrArray) m4a = NULL;
	g_autoptr(GPtrArray) none = NULL;
	gboolean found;

	fields_fill(&f);
	mp3 = axis_music_tag_pairs(AXIS_MUSIC_TAG_MP3, &f);
	g_assert_cmpstr(pair_value(mp3, "track", &found), ==, "4/12");
	g_assert_cmpstr(pair_value(mp3, "disc", &found), ==, "1/2");
	/* ID3v2.3 has no month alone: the year. */
	g_assert_cmpstr(pair_value(mp3, "date", &found), ==, "2019");
	g_assert_cmpstr(pair_value(mp3, "TORY", &found), ==, "2018");
	g_assert_null(pair_value(mp3, "TDOR", &found));
	g_assert_true(found);
	g_assert_cmpstr(pair_value(mp3, "MusicBrainz Track Id", &found), ==, RECORDING);
	g_assert_cmpstr(pair_value(mp3, "MusicBrainz Release Track Id", &found), ==, TRACK_ID);
	g_assert_cmpstr(pair_value(mp3, "publisher", &found), ==, "Example Records");
	flac = axis_music_tag_pairs(AXIS_MUSIC_TAG_FLAC, &f);
	g_assert_cmpstr(pair_value(flac, "track", &found), ==, "4");
	g_assert_cmpstr(pair_value(flac, "TRACKTOTAL", &found), ==, "12");
	g_assert_cmpstr(pair_value(flac, "TOTALDISCS", &found), ==, "2");
	g_assert_cmpstr(pair_value(flac, "date", &found), ==, "2019-03");
	g_assert_cmpstr(pair_value(flac, "ORIGINALDATE", &found), ==, "2018-11-02");
	g_assert_cmpstr(pair_value(flac, "MUSICBRAINZ_ALBUMID", &found), ==, RELEASE);
	/* Not a compilation: the key is cleared. */
	g_assert_null(pair_value(flac, "COMPILATION", &found));
	g_assert_true(found);
	m4a = axis_music_tag_pairs(AXIS_MUSIC_TAG_M4A, &f);
	/* ffmpeg writes no freeform atom: no MusicBrainz id in an M4A. */
	g_assert_null(pair_value(m4a, "MusicBrainz Album Id", &found));
	g_assert_false(found);
	g_assert_cmpstr(pair_value(m4a, "track", &found), ==, "4/12");
	none = axis_music_tag_pairs(AXIS_MUSIC_TAG_NONE, &f);
	g_assert_cmpuint(none->len, ==, 0);

	/* An id that is not one, a number out of range, a date that is not
	 * one: an id is cleared, the others are left as the file has them. */
	g_free(f.release_id);
	f.release_id = g_strdup("not-an-id; rm -rf /");
	f.track = 1000;
	g_free(f.date);
	f.date = g_strdup("someday");
	f.compilation = TRUE;
	g_clear_pointer(&flac, g_ptr_array_unref);
	flac = axis_music_tag_pairs(AXIS_MUSIC_TAG_FLAC, &f);
	g_assert_null(pair_value(flac, "MUSICBRAINZ_ALBUMID", &found));
	g_assert_true(found);
	g_assert_null(pair_value(flac, "track", &found));
	g_assert_false(found);
	g_assert_null(pair_value(flac, "TRACKTOTAL", &found));
	g_assert_false(found);
	g_assert_null(pair_value(flac, "date", &found));
	g_assert_false(found);
	g_assert_cmpstr(pair_value(flac, "COMPILATION", &found), ==, "1");
	axis_music_tag_fields_clear(&f);
}

/* The keys a command may set: those of the tables. */
static gboolean
known_key(const gchar *key)
{
	static const gchar *const keys[] = { "title", "artist", "album_artist", "album", "track", "disc", "date", "TORY",
		"TDOR", "MusicBrainz Album Id", "MusicBrainz Release Group Id", "MusicBrainz Track Id",
		"MusicBrainz Release Track Id", "MusicBrainz Artist Id", "MusicBrainz Album Artist Id",
		"MusicBrainz Album Type", "MusicBrainz Album Status", "TMED", "BARCODE", "CATALOGNUMBER", "publisher",
		"TRACKTOTAL", "TOTALTRACKS", "DISCTOTAL", "TOTALDISCS", "ORIGINALDATE", "MUSICBRAINZ_ALBUMID",
		"MUSICBRAINZ_RELEASEGROUPID", "MUSICBRAINZ_TRACKID", "MUSICBRAINZ_RELEASETRACKID", "MUSICBRAINZ_ARTISTID",
		"MUSICBRAINZ_ALBUMARTISTID", "RELEASETYPE", "RELEASESTATUS", "MEDIA", "LABEL", "COMPILATION",
		"compilation", NULL };
	guint i;

	for (i = 0; keys[i] != NULL; i++) {
		if (strcmp(keys[i], key) == 0)
			return TRUE;
	}
	return FALSE;
}

/*
 * Spec (helper-sandbox): Hostile words.  Fields of option words, shell
 * words, newlines, controls, a NUL cut, bidi marks and 100 KB: each command
 * has its fixed words, then one "key=value" after each -metadata, every key
 * of the tables, every value clean and at most the cap, and the output is
 * descriptor 4 at the end.
 */
static void
test_args_hostile(void)
{
	static const gchar *const ffmpeg[] = { "/usr/bin/ffmpeg", NULL };
	static const gchar *const hostile[] = { "-i", "-f lavfi -i /etc/passwd", "$(touch /tmp/x)", "`id`", "; rm -rf ~",
		"a\nb", "x\r\n-y", "\x1b]0;t\x07", "\xe2\x80\xae" "evil", "--", "-", "=", "title=other", "%s%s%n", "" };
	static const AxisMusicTagKind kinds[] = { AXIS_MUSIC_TAG_MP3, AXIS_MUSIC_TAG_FLAC, AXIS_MUSIC_TAG_OGG,
		AXIS_MUSIC_TAG_M4A };
	g_autofree gchar *big = g_strnfill(100000, 'x');
	guint h;
	guint k;

	for (h = 0; h <= G_N_ELEMENTS(hostile); h++) {
		const gchar *word = h < G_N_ELEMENTS(hostile) ? hostile[h] : big;

		for (k = 0; k < G_N_ELEMENTS(kinds); k++) {
			AxisMusicTagFields f;
			g_autoptr(GPtrArray) pairs = NULL;
			g_auto(GStrv) argv = NULL;
			guint n;
			guint i;

			memset(&f, 0, sizeof(f));
			f.title = g_strdup(word);
			f.artist = g_strdup(word);
			f.album_artist = g_strdup(word);
			f.album = g_strdup(word);
			f.release_id = g_strdup(word);
			f.release_type = g_strdup(word);
			f.media = g_strdup(word);
			f.label = g_strdup(word);
			f.date = g_strdup(word);
			f.track = 3;
			pairs = axis_music_tag_pairs(kinds[k], &f);
			argv = axis_music_tag_write_argv(ffmpeg, kinds[k], TRUE, FALSE, pairs);
			n = g_strv_length(argv);
			g_assert_cmpstr(argv[0], ==, "/usr/bin/ffmpeg");
			g_assert_cmpstr(argv[n - 1], ==, "fd:");
			g_assert_cmpstr(argv[n - 2], ==, "4");
			g_assert_cmpstr(argv[n - 3], ==, "-fd");
			for (i = 1; i < n; i++) {
				const gchar *eq;
				g_autofree gchar *key = NULL;

				if (strcmp(argv[i], "-metadata") != 0 && strcmp(argv[i], "-metadata:s:a:0") != 0)
					continue;
				g_assert_cmpuint(i + 1, <, n);
				eq = strchr(argv[i + 1], '=');
				g_assert_nonnull(eq);
				key = g_strndup(argv[i + 1], (gsize)(eq - argv[i + 1]));
				g_assert_true(known_key(key));
				g_assert_cmpuint(strlen(eq + 1), <=, AXIS_MUSIC_TAG_VALUE_MAX);
				g_assert_true(g_utf8_validate(eq + 1, -1, NULL));
				g_assert_null(strpbrk(eq + 1, "\n\r\t\x1b\x07"));
				g_assert_null(strstr(eq + 1, "\xe2\x80\xae"));
				/* (Ogg's go to its audio stream.) */
				g_assert_true((kinds[k] == AXIS_MUSIC_TAG_OGG) == (strcmp(argv[i], "-metadata:s:a:0") == 0));
				i++;
			}
			/* The input is descriptor 3 by the fd protocol alone. */
			for (i = 1; i + 1 < n; i++) {
				if (strcmp(argv[i], "-protocol_whitelist") == 0)
					g_assert_cmpstr(argv[i + 1], ==, "fd");
				if (strcmp(argv[i], "-format_whitelist") == 0)
					g_assert_cmpstr(argv[i + 1], ==, "mp3,flac,ogg,mov");
				if (strcmp(argv[i], "-i") == 0)
					g_assert_cmpstr(argv[i + 1], ==, "fd:");
			}
			axis_music_tag_fields_clear(&f);
		}
	}
}

/* The words of each command (none from outside). */
static void
test_args_fixed(void)
{
	static const gchar *const ffmpeg[] = { "/opt/made-up/ffmpeg", NULL };
	static const gchar *const ffprobe[] = { "/opt/made-up/ffprobe", NULL };
	g_auto(GStrv) mp3 = axis_music_tag_write_argv(ffmpeg, AXIS_MUSIC_TAG_MP3, TRUE, FALSE, NULL);
	g_auto(GStrv) mp3_v1 = axis_music_tag_write_argv(ffmpeg, AXIS_MUSIC_TAG_MP3, FALSE, TRUE, NULL);
	g_auto(GStrv) ogg = axis_music_tag_write_argv(ffmpeg, AXIS_MUSIC_TAG_OGG, FALSE, FALSE, NULL);
	g_auto(GStrv) probe = axis_music_tag_probe_argv(ffprobe);
	g_auto(GStrv) hash = axis_music_tag_hash_argv(ffmpeg, TRUE);
	g_autofree gchar *mp3_line = g_strjoinv(" ", mp3);
	g_autofree gchar *mp3_v1_line = g_strjoinv(" ", mp3_v1);
	g_autofree gchar *ogg_line = g_strjoinv(" ", ogg);
	g_autofree gchar *probe_line = g_strjoinv(" ", probe);
	g_autofree gchar *hash_line = g_strjoinv(" ", hash);

	g_assert_cmpstr(mp3_line, ==, "/opt/made-up/ffmpeg -nostdin -hide_banner -v error -nostats -protocol_whitelist fd"
		" -format_whitelist mp3,flac,ogg,mov -fd 3 -i fd: -map 0 -c copy -map_metadata 0 -map_chapters 0"
		" -id3v2_version 3 -write_id3v1 0 -write_xing 0 -f mp3 -protocol_whitelist fd -fd 4 fd:");
	/* A download that ends with an ID3v1 tag: so does the written file. */
	g_assert_true(g_str_has_suffix(mp3_v1_line, " -id3v2_version 3 -write_id3v1 1 -f mp3 -protocol_whitelist fd"
		" -fd 4 fd:"));
	g_assert_nonnull(strstr(ogg_line, " -map 0:a -c copy "));
	g_assert_true(g_str_has_suffix(ogg_line, " -f ogg -protocol_whitelist fd -fd 4 fd:"));
	g_assert_null(strstr(ogg_line, "id3v2"));
	g_assert_true(g_str_has_prefix(probe_line, "/opt/made-up/ffprobe -v error -hide_banner -protocol_whitelist fd"
		" -format_whitelist mp3,flac,ogg,mov -fd 3 -i fd: -count_packets -show_data_hash sha256 -show_entries "));
	g_assert_true(g_str_has_suffix(probe_line, " -of json"));
	g_assert_cmpstr(hash_line, ==, "/opt/made-up/ffmpeg -nostdin -hide_banner -v error -nostats -xerror"
		" -protocol_whitelist fd -format_whitelist mp3,flac,ogg,mov -fd 3 -i fd: -map 0:a -f null -"
		" -map 0 -c copy -copyinkf -f streamhash -hash sha256 -");
}

/* ── ffprobe's answers ──────────────────────────────────────────── */

#define HASH_A "0000000000000000000000000000000000000000000000000000000000000000"
#define HASH_B "1111111111111111111111111111111111111111111111111111111111111111"

static const gchar answer[] =
	"{ \"streams\": [ { \"index\": 0, \"codec_name\": \"flac\", \"codec_type\": \"audio\","
	" \"sample_rate\": \"8000\", \"channels\": 1, \"start_time\": \"0.000000\", \"duration\": \"3.000000\","
	" \"nb_read_packets\": \"6\", \"extradata_hash\": \"SHA256:" HASH_A "\", \"disposition\": { \"attached_pic\": 0 }"
	" }, { \"index\": 1, \"codec_name\": \"png\", \"codec_type\": \"video\", \"nb_read_packets\": \"1\","
	" \"disposition\": { \"attached_pic\": 1 }, \"tags\": { \"comment\": \"Cover (front)\" } } ],"
	" \"chapters\": [ ], \"format\": { \"format_name\": \"flac\", \"tags\": { \"TITLE\": \"Tidewater\","
	" \"REPLAYGAIN_TRACK_GAIN\": \"-6.50 dB\", \"encoder\": \"Lavf\" } } }";

static void
test_read(void)
{
	g_autoptr(AxisMusicTagProbe) probe = NULL;
	g_autofree gchar *problem = NULL;
	g_autofree gchar *why = NULL;
	g_auto(GStrv) hashes = NULL;
	const AxisMusicTagStream *audio;
	const AxisMusicTagStream *picture;
	AxisMusicTagKind kind;

	probe = axis_music_tag_probe_read(answer, sizeof(answer) - 1, &problem);
	g_assert_null(problem);
	g_assert_nonnull(probe);
	g_assert_cmpstr(probe->format, ==, "flac");
	g_assert_cmpuint(probe->streams->len, ==, 2);
	audio = g_ptr_array_index(probe->streams, 0);
	picture = g_ptr_array_index(probe->streams, 1);
	g_assert_cmpint(audio->sample_rate, ==, 8000);
	g_assert_cmpint(audio->packets, ==, 6);
	g_assert_true(audio->has_start);
	g_assert_cmpstr(audio->header_hash, ==, "SHA256:" HASH_A);
	g_assert_true(picture->picture);
	g_assert_false(audio->picture);
	/* Keys in lower case. */
	g_assert_cmpstr(g_hash_table_lookup(probe->tags, "title"), ==, "Tidewater");
	kind = axis_music_tag_kind(probe, &why);
	g_assert_null(why);
	g_assert_cmpint(kind, ==, AXIS_MUSIC_TAG_FLAC);

	hashes = axis_music_tag_hashes_read("0,a,SHA256=" HASH_A "\n1,v,SHA256=" HASH_B "\n", 152, 2);
	g_assert_nonnull(hashes);
	g_assert_cmpstr(hashes[1], ==, HASH_B);
}

static void
test_read_hostile(void)
{
	static const gchar *const answers[] = {
		"", "[]", "{}", "{\"streams\": {}, \"format\": {\"format_name\": \"flac\"}}",
		"{\"streams\": [], \"format\": {}}",
		"{\"streams\": [{\"index\": 1, \"codec_type\": \"audio\"}], \"format\": {\"format_name\": \"flac\"}}",
		"{\"streams\": [{\"index\": 0}], \"format\": {\"format_name\": \"flac\"}}",
		"{\"streams\": [{\"index\": 0, \"codec_type\": \"audio\", \"tags\": {\"a\": 1}}], \"format\": "
		"{\"format_name\": \"flac\"}}",
		"{\"streams\": [{\"index\": 0, \"codec_type\": \"audio\", \"disposition\": 3}], \"format\": "
		"{\"format_name\": \"flac\"}}",
		"{\"streams\": [{\"index\": 0, \"codec_type\": \"audio\"}], \"chapters\": 1, \"format\": "
		"{\"format_name\": \"flac\"}}",
		"{\"streams\": [{\"index\": 0, \"codec_type\": \"audio\"}], \"format\": {\"format_name\": \"flac\", "
		"\"tags\": []}}",
	};
	static const gchar *const lines[] = { "", "0,a,SHA256=" HASH_A "\n0,a,SHA256=" HASH_A, "1,a,SHA256=" HASH_A,
		"0,a,SHA256=" HASH_A "0", "0,a,SHA256=xyz", "0,a,MD5=" HASH_A, "-1,a,SHA256=" HASH_A,
		"0,a,SHA256=" HASH_A "\n2,a,SHA256=" HASH_A, "0,,SHA256=" HASH_A };
	g_autoptr(GString) many = g_string_new("{\"streams\": [");
	g_autoptr(AxisMusicTagProbe) too_many = NULL;
	g_autofree gchar *why = NULL;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(answers); i++) {
		g_autofree gchar *problem = NULL;
		g_autoptr(AxisMusicTagProbe) probe = axis_music_tag_probe_read(answers[i], strlen(answers[i]), &problem);

		g_assert_null(probe);
		g_assert_nonnull(problem);
	}
	for (i = 0; i < G_N_ELEMENTS(lines); i++) {
		gchar **hashes = axis_music_tag_hashes_read(lines[i], strlen(lines[i]), 1);

		g_assert_null(hashes);
	}
	g_assert_null(axis_music_tag_hashes_read("0,a,SHA256=" HASH_A, 75, 0));
	g_assert_null(axis_music_tag_hashes_read("0,a\0,SHA256=" HASH_A, 76, 1));
	for (i = 0; i <= AXIS_MUSIC_TAG_MAX_STREAMS; i++)
		g_string_append_printf(many, "%s{\"index\": %u, \"codec_type\": \"audio\"}", i > 0 ? "," : "", i);
	g_string_append(many, "], \"format\": {\"format_name\": \"flac\"}}");
	too_many = axis_music_tag_probe_read(many->str, many->len, &why);
	g_assert_null(too_many);
	g_assert_nonnull(strstr(why, "streams"));
}

/* The proof from answers: the same is the same; a lost tag, other packets,
 * another start, another stream are each refused. */
static void
test_compare(void)
{
	g_autoptr(AxisMusicTagProbe) before = axis_music_tag_probe_read(answer, sizeof(answer) - 1, NULL);
	g_autoptr(AxisMusicTagProbe) after = axis_music_tag_probe_read(answer, sizeof(answer) - 1, NULL);
	g_autoptr(GPtrArray) pairs = g_ptr_array_new();
	gchar *same[] = { (gchar *)HASH_A, (gchar *)HASH_B, NULL };
	gchar *other[] = { (gchar *)HASH_B, (gchar *)HASH_B, NULL };
	AxisMusicTagPair title = { "title", (gchar *)"Low Fen Light" };
	AxisMusicTagStream *audio;
	gchar *why;

	why = axis_music_tag_compare(AXIS_MUSIC_TAG_FLAC, before, same, after, same, NULL);
	g_assert_null(why);
	why = axis_music_tag_compare(AXIS_MUSIC_TAG_FLAC, before, same, after, other, NULL);
	g_assert_nonnull(strstr(why, "packets differ"));
	g_free(why);
	/* The title asked for and not written. */
	g_ptr_array_add(pairs, &title);
	why = axis_music_tag_compare(AXIS_MUSIC_TAG_FLAC, before, same, after, same, pairs);
	g_assert_nonnull(strstr(why, "not as written (title)"));
	g_free(why);
	g_hash_table_insert(after->tags, g_strdup("title"), g_strdup("Low Fen Light"));
	why = axis_music_tag_compare(AXIS_MUSIC_TAG_FLAC, before, same, after, same, pairs);
	g_assert_null(why);
	/* A tag ffmpeg lost. */
	g_hash_table_remove(after->tags, "replaygain_track_gain");
	why = axis_music_tag_compare(AXIS_MUSIC_TAG_FLAC, before, same, after, same, pairs);
	g_assert_nonnull(strstr(why, "would lose tags"));
	g_assert_nonnull(strstr(why, "replaygain_track_gain"));
	g_free(why);
	g_hash_table_insert(after->tags, g_strdup("replaygain_track_gain"), g_strdup("-6.50 dB"));
	/* The writer's own tag may change. */
	g_hash_table_insert(after->tags, g_strdup("encoder"), g_strdup("Lavf62"));
	why = axis_music_tag_compare(AXIS_MUSIC_TAG_FLAC, before, same, after, same, pairs);
	g_assert_null(why);
	/* Audio that would start later. */
	audio = g_ptr_array_index(after->streams, 0);
	audio->start = 0.012;
	why = axis_music_tag_compare(AXIS_MUSIC_TAG_FLAC, before, same, after, same, pairs);
	g_assert_nonnull(strstr(why, "start"));
	g_free(why);
	audio->start = 0;
	audio->packets = 7;
	why = axis_music_tag_compare(AXIS_MUSIC_TAG_FLAC, before, same, after, same, pairs);
	g_assert_nonnull(strstr(why, "packets"));
	g_free(why);
	audio->packets = 6;
	g_free(audio->header_hash);
	audio->header_hash = g_strdup("SHA256:" HASH_B);
	why = axis_music_tag_compare(AXIS_MUSIC_TAG_FLAC, before, same, after, same, pairs);
	g_assert_nonnull(strstr(why, "codec header"));
	g_free(why);
	g_ptr_array_remove_index(after->streams, 1);
	why = axis_music_tag_compare(AXIS_MUSIC_TAG_FLAC, before, same, after, same, pairs);
	g_assert_nonnull(strstr(why, "streams"));
	g_free(why);
}

/* ── Axis's own reader of tags (axis_music_tag_survey()) ────────── */

static gboolean
mem_read(
	gpointer  data,
	guint64   offset,
	guint8   *buffer,
	gsize     length
){
	GByteArray *bytes = data;

	g_assert_cmpuint(offset, <=, bytes->len);
	g_assert_cmpuint(length, <=, bytes->len - offset);
	memcpy(buffer, bytes->data + offset, length);
	return TRUE;
}

/* Why the survey says no to @bytes, or %NULL when it says yes. */
static gchar *
survey_of(
	AxisMusicTagKind    kind,
	GByteArray         *bytes,
	GPtrArray          *pairs,
	AxisMusicTagSurvey *survey
){
	AxisMusicTagSurvey local;
	gchar *why = NULL;
	gboolean ok = axis_music_tag_survey(kind, mem_read, bytes, bytes->len, pairs, survey != NULL ? survey : &local,
		&why);

	g_assert_true(ok == (why == NULL));
	return why;
}

static void
put32(
	GByteArray *b,
	guint32     v
){
	guint8 p[4] = { (guint8)(v >> 24), (guint8)(v >> 16), (guint8)(v >> 8), (guint8)v };

	g_byte_array_append(b, p, 4);
}

static void
put32le(
	GByteArray *b,
	guint32     v
){
	guint8 p[4] = { (guint8)v, (guint8)(v >> 8), (guint8)(v >> 16), (guint8)(v >> 24) };

	g_byte_array_append(b, p, 4);
}

static void
put_safe(
	GByteArray *b,
	guint32     v
){
	guint8 p[4] = { (guint8)((v >> 21) & 0x7f), (guint8)((v >> 14) & 0x7f), (guint8)((v >> 7) & 0x7f),
		(guint8)(v & 0x7f) };

	g_byte_array_append(b, p, 4);
}

/* An ID3v2 frame of @version (2, 3 or 4) into @b: @id, @data of @n bytes,
 * the format flags @flags (2.4's second flag byte, 2.3's). */
static void
frame(
	GByteArray   *b,
	guint         version,
	const gchar  *id,
	const void   *data,
	gsize         n,
	guint8        flags
){
	if (version == 2) {
		guint8 h[3] = { (guint8)(n >> 16), (guint8)(n >> 8), (guint8)n };

		g_byte_array_append(b, (const guint8 *)id, 3);
		g_byte_array_append(b, h, 3);
	} else {
		guint8 f[2] = { 0, flags };

		g_byte_array_append(b, (const guint8 *)id, 4);
		if (version == 4)
			put_safe(b, (guint32)n);
		else
			put32(b, (guint32)n);
		g_byte_array_append(b, f, 2);
	}
	g_byte_array_append(b, data, (guint)n);
}

/* A text frame: ISO-8859-1, @text (with its NULs, @n bytes). */
static void
text_frame(
	GByteArray  *b,
	guint        version,
	const gchar *id,
	const gchar *text,
	gsize        n
){
	g_autoptr(GByteArray) d = g_byte_array_new();
	guint8 enc = 0;

	g_byte_array_append(d, &enc, 1);
	g_byte_array_append(d, (const guint8 *)text, (guint)n);
	frame(b, version, id, d->data, d->len, 0);
}

#define TEXT(b, v, id, s) text_frame(b, v, id, s, sizeof(s) - 1)

/* A whole MP3 of @frames (the tag's body) in an ID3v2 tag of @version,
 * with @flags, and an MP3 frame of silence after it. */
static GByteArray *
mp3_of(
	guint       version,
	guint8      flags,
	GByteArray *frames
){
	static const guint8 audio[] = { 0xff, 0xfb, 0x90, 0x64, 0, 0, 0, 0 };
	GByteArray *b = g_byte_array_new();
	guint8 h[6] = { 'I', 'D', '3', (guint8)version, 0, flags };

	g_byte_array_append(b, h, 6);
	put_safe(b, frames->len + 16);
	g_byte_array_append(b, frames->data, frames->len);
	g_byte_array_set_size(b, b->len + 16);
	memset(b->data + b->len - 16, 0, 16);
	g_byte_array_append(b, audio, sizeof(audio));
	return b;
}

/* Pairs of the keys Axis writes into an MP3. */
static GPtrArray *
mp3_pairs(void)
{
	AxisMusicTagFields f;
	GPtrArray *pairs;

	fields_fill(&f);
	pairs = axis_music_tag_pairs(AXIS_MUSIC_TAG_MP3, &f);
	axis_music_tag_fields_clear(&f);
	return pairs;
}

/*
 * Do no harm: the ID3v2 frames that ffmpeg keeps as they are (measured,
 * design.md section 8) pass, Axis's own frames pass whatever they hold,
 * and every frame that ffmpeg drops or turns into another is refused by
 * its name, in each of ID3v2.2, 2.3 and 2.4.
 */
static void
test_survey_id3(void)
{
	static const gchar *const lost[] = { "UFID", "POPM", "WXXX", "WOAR", "WCOM", "WOAF", "GEOB", "RVA2", "SYLT",
		"TSOP", "TSOA", "TSOT", "TSO2", "TSOC", "TCMP", "COMM", "USLT", "TIT1", "PCNT", "MCDI", "ETCO", "TIPL",
		"TMCL", "TDEN", "TDTG", "TMOO", "TSST", "IPLS", "GRP1", "MVNM", "XYZ1", NULL };
	g_autoptr(GPtrArray) pairs = mp3_pairs();
	guint version;
	guint i;

	for (version = 3; version <= 4; version++) {
		g_autoptr(GByteArray) frames = g_byte_array_new();
		g_autoptr(GByteArray) file = NULL;
		static const guint8 apic[] = { 0, 'i', 'm', 'a', 'g', 'e', '/', 'p', 'n', 'g', 0, 3, 0, 0x89, 'P', 'N', 'G' };
		static const guint8 priv1[] = { 'w', 'w', 'w', '.', 'e', 'x', 'a', 'm', 'p', 'l', 'e', 0, 1, 2 };
		static const guint8 priv2[] = { 'o', 't', 'h', 'e', 'r', 0, 9 };
		static const guint8 txxx[] = { 0, 'R', 'E', 'P', 'L', 'A', 'Y', 'G', 'A', 'I', 'N', '_', 'T', 'R', 'A', 'C',
			'K', '_', 'G', 'A', 'I', 'N', 0, '-', '6', ' ', 'd', 'B' };
		static const guint8 mbid[] = { 0, 'M', 'u', 's', 'i', 'c', 'B', 'r', 'a', 'i', 'n', 'z', ' ', 'A', 'l', 'b',
			'u', 'm', ' ', 'I', 'd', 0, 'x' };
		g_autofree gchar *why = NULL;

		TEXT(frames, version, "TBPM", "120");
		TEXT(frames, version, "TCOM", "An Example Composer");
		TEXT(frames, version, "TCON", "Ambient");
		TEXT(frames, version, "TSRC", "XX0000000001");
		TEXT(frames, version, "TSSE", "Lavf");
		frame(frames, version, "TXXX", txxx, sizeof(txxx), 0);
		frame(frames, version, "TXXX", mbid, sizeof(mbid), 0);
		frame(frames, version, "APIC", apic, sizeof(apic), 0);
		frame(frames, version, "APIC", apic, sizeof(apic), 0);
		frame(frames, version, "PRIV", priv1, sizeof(priv1), 0);
		frame(frames, version, "PRIV", priv2, sizeof(priv2), 0);
		/* Axis's own: written over, whatever they hold, twice too. */
		TEXT(frames, version, "TIT2", "Old\0Title");
		TEXT(frames, version, "TIT2", "Again");
		TEXT(frames, version, "TPUB", "Old Label");
		if (version == 3) {
			TEXT(frames, version, "TYER", "2019");
			TEXT(frames, version, "TDAT", "0403");
			TEXT(frames, version, "TIME", "1200");
		} else {
			TEXT(frames, version, "TDRC", "2019-03");
		}
		file = mp3_of(version, 0, frames);
		why = survey_of(AXIS_MUSIC_TAG_MP3, file, pairs, NULL);
		g_assert_cmpstr(why, ==, NULL);
		/* (Without Axis's date the dates are judged as any frame:
		 * /music-tag/survey/values.) */
		for (i = 0; lost[i] != NULL; i++) {
			g_autoptr(GByteArray) more = g_byte_array_new();
			g_autoptr(GByteArray) bad = NULL;
			g_autofree gchar *said = NULL;

			g_byte_array_append(more, frames->data, frames->len);
			TEXT(more, version, lost[i], "x");
			bad = mp3_of(version, 0, more);
			said = survey_of(AXIS_MUSIC_TAG_MP3, bad, pairs, NULL);
			g_assert_nonnull(said);
			g_assert_nonnull(strstr(said, lost[i]));
		}
	}
	/* ID3v2.2. */
	{
		g_autoptr(GByteArray) frames = g_byte_array_new();
		g_autoptr(GByteArray) file = NULL;
		g_autofree gchar *why = NULL;
		static const gchar *const lost22[] = { "COM", "UFI", "ULT", "WXX", "POP", "TCM", "TCP", "TPA", "TBP", "TT1",
			NULL };

		TEXT(frames, 2, "TT2", "Old Title");
		TEXT(frames, 2, "TCO", "Ambient");
		TEXT(frames, 2, "TEN", "An Encoder");
		file = mp3_of(2, 0, frames);
		why = survey_of(AXIS_MUSIC_TAG_MP3, file, pairs, NULL);
		g_assert_cmpstr(why, ==, NULL);
		for (i = 0; lost22[i] != NULL; i++) {
			g_autoptr(GByteArray) more = g_byte_array_new();
			g_autoptr(GByteArray) bad = NULL;
			g_autofree gchar *said = NULL;

			g_byte_array_append(more, frames->data, frames->len);
			TEXT(more, 2, lost22[i], "x");
			bad = mp3_of(2, 0, more);
			said = survey_of(AXIS_MUSIC_TAG_MP3, bad, pairs, NULL);
			g_assert_nonnull(strstr(said, lost22[i]));
		}
	}
}

/* A tag of @frames plus @extra frame, its reason (or %NULL). */
static gchar *
with_frame(
	guint        version,
	GPtrArray   *pairs,
	const gchar *id,
	const void  *data,
	gsize        n
){
	g_autoptr(GByteArray) frames = g_byte_array_new();
	g_autoptr(GByteArray) file = NULL;

	TEXT(frames, version, "TBPM", "120");
	frame(frames, version, id, data, n, 0);
	file = mp3_of(version, 0, frames);
	return survey_of(AXIS_MUSIC_TAG_MP3, file, pairs, NULL);
}

/*
 * Values ffmpeg would cut or merge: a text frame of several values (2.4's
 * NUL between them, or a NUL in 2.3), a frame twice, two TXXX frames of
 * one name (in any case), two PRIV frames of one owner, a TXXX frame named
 * as one of ffmpeg's own keys or a frame, a date of 2.4 with a month only.
 */
static void
test_survey_values(void)
{
	g_autoptr(GPtrArray) pairs = mp3_pairs();
	static const guint8 two[] = { 0, 'R', 'o', 'c', 'k', 0, 'P', 'o', 'p' };
	static const guint8 two16[] = { 1, 0xff, 0xfe, 'A', 0, 0, 0, 0xff, 0xfe, 'B', 0 };
	static const guint8 one16[] = { 1, 0xff, 0xfe, 'A', 0, 'B', 0, 0, 0 };
	static const guint8 nobom[] = { 1, 'A', 0, 0, 0 };
	static const guint8 badenc[] = { 7, 'A' };
	static const guint8 composer[] = { 0, 'c', 'o', 'm', 'p', 'o', 's', 'e', 'r', 0, 'X' };
	static const guint8 tbpm[] = { 0, 'T', 'B', 'P', 'M', 0, '9' };
	static const guint8 multi[] = { 0, 'A', 'R', 'T', 'I', 'S', 'T', 'S', 0, 'A', 0, 'B' };
	static const guint8 asin[] = { 0, 'A', 'S', 'I', 'N', 0, 'B', '0', '0', '0' };
	static const gchar *const names[] = { "comment", "Compilation", "album-sort", "lyrics-eng", "TSOP", NULL };
	gchar *why;
	guint i;

	why = with_frame(4, pairs, "TCON", two, sizeof(two));
	g_assert_nonnull(strstr(why, "TCON holds several values"));
	g_free(why);
	why = with_frame(3, pairs, "TCOM", two, sizeof(two));
	g_assert_nonnull(strstr(why, "TCOM holds several values"));
	g_free(why);
	why = with_frame(4, pairs, "TCOM", two16, sizeof(two16));
	g_assert_nonnull(strstr(why, "several values"));
	g_free(why);
	why = with_frame(4, pairs, "TCOM", one16, sizeof(one16));
	g_assert_null(why);
	why = with_frame(3, pairs, "TCOM", nobom, sizeof(nobom));
	g_assert_nonnull(strstr(why, "encoding"));
	g_free(why);
	why = with_frame(3, pairs, "TCOM", badenc, sizeof(badenc));
	g_assert_nonnull(strstr(why, "encoding"));
	g_free(why);
	why = with_frame(3, pairs, "TXXX", composer, sizeof(composer));
	g_assert_nonnull(strstr(why, "composer"));
	g_free(why);
	why = with_frame(3, pairs, "TXXX", tbpm, sizeof(tbpm));
	g_assert_nonnull(strstr(why, "named TBPM"));
	g_free(why);
	why = with_frame(3, pairs, "TXXX", asin, sizeof(asin));
	g_assert_null(why);
	why = with_frame(4, pairs, "TXXX", multi, sizeof(multi));
	g_assert_nonnull(strstr(why, "ARTISTS holds several values"));
	g_free(why);
	for (i = 0; names[i] != NULL; i++) {
		g_autoptr(GByteArray) d = g_byte_array_new();
		guint8 z = 0;

		g_byte_array_append(d, &z, 1);
		g_byte_array_append(d, (const guint8 *)names[i], (guint)strlen(names[i]));
		g_byte_array_append(d, &z, 1);
		g_byte_array_append(d, (const guint8 *)"x", 1);
		why = with_frame(3, pairs, "TXXX", d->data, d->len);
		g_assert_nonnull(why);
		g_assert_nonnull(strstr(why, "as another frame"));
		g_free(why);
	}
	/* Twice. */
	{
		g_autoptr(GByteArray) frames = g_byte_array_new();
		g_autoptr(GByteArray) file = NULL;
		static const guint8 a[] = { 0, 'M', 'o', 'o', 'd', 0, 'c', 'a', 'l', 'm' };
		static const guint8 b[] = { 0, 'm', 'O', 'O', 'D', 0, 'w', 'a', 'r', 'm' };
		static const guint8 p[] = { 'o', 'n', 'e', 0, 1 };

		TEXT(frames, 3, "TCOM", "One");
		TEXT(frames, 3, "TCOM", "Two");
		file = mp3_of(3, 0, frames);
		why = survey_of(AXIS_MUSIC_TAG_MP3, file, pairs, NULL);
		g_assert_nonnull(strstr(why, "two ID3v2 frames TCOM"));
		g_free(why);
		g_byte_array_set_size(frames, 0);
		frame(frames, 3, "TXXX", a, sizeof(a), 0);
		frame(frames, 3, "TXXX", b, sizeof(b), 0);
		g_byte_array_unref(file);
		file = mp3_of(3, 0, frames);
		why = survey_of(AXIS_MUSIC_TAG_MP3, file, pairs, NULL);
		g_assert_nonnull(strstr(why, "two ID3v2 frames TXXX"));
		g_free(why);
		g_byte_array_set_size(frames, 0);
		frame(frames, 4, "PRIV", p, sizeof(p), 0);
		frame(frames, 4, "PRIV", p, sizeof(p), 0);
		g_byte_array_unref(file);
		file = mp3_of(4, 0, frames);
		why = survey_of(AXIS_MUSIC_TAG_MP3, file, pairs, NULL);
		g_assert_nonnull(strstr(why, "two ID3v2 frames PRIV of one"));
		g_free(why);
	}
	/* 2.4's dates, not Axis's: a year and a day pass, a month alone and a
	 * time do not. */
	why = with_frame(4, NULL, "TDRC", "\0002019", 5);
	g_assert_null(why);
	why = with_frame(4, NULL, "TDRC", "\0002019-03-04", 11);
	g_assert_null(why);
	why = with_frame(4, NULL, "TDRC", "\0002019-03", 8);
	g_assert_nonnull(strstr(why, "TDRC"));
	g_free(why);
	why = with_frame(4, NULL, "TDRC", "\0002019-03-04T10:00", 17);
	g_assert_nonnull(strstr(why, "TDRC"));
	g_free(why);
	/* ID3v2.3's TIME alone, not Axis's: merged into the date. */
	why = with_frame(3, NULL, "TIME", "\0001200", 5);
	g_assert_nonnull(strstr(why, "TIME"));
	g_free(why);
}

/* The unsynchronisation of @in (0x00 after each 0xFF). */
static GByteArray *
unsync(GByteArray *in)
{
	GByteArray *out = g_byte_array_new();
	guint i;

	for (i = 0; i < in->len; i++) {
		guint8 z = 0;

		g_byte_array_append(out, in->data + i, 1);
		if (in->data[i] == 0xff)
			g_byte_array_append(out, &z, 1);
	}
	return out;
}

/*
 * The tag's own forms: ID3v2.3's whole-tag unsynchronisation (a frame size
 * of 255 unsynchronised), the extended headers of 2.3 and 2.4, a 2.4 frame
 * unsynchronised with its data length, all read through to a frame that
 * is refused after them; a compressed or encrypted frame, a second tag.
 */
static void
test_survey_forms(void)
{
	g_autoptr(GPtrArray) pairs = mp3_pairs();
	g_autofree gchar *long_text = g_strnfill(254, 'a');
	gchar *why;

	/* 2.3, unsynchronised: TCOM of 255 bytes (its size 00 00 00 FF). */
	{
		g_autoptr(GByteArray) frames = g_byte_array_new();
		g_autoptr(GByteArray) synced = NULL;
		g_autoptr(GByteArray) file = NULL;

		text_frame(frames, 3, "TCOM", long_text, 254);
		synced = unsync(frames);
		file = mp3_of(3, 0x80, synced);
		why = survey_of(AXIS_MUSIC_TAG_MP3, file, pairs, NULL);
		g_assert_null(why);
		TEXT(frames, 3, "COMM", "x");
		g_byte_array_unref(synced);
		synced = unsync(frames);
		g_byte_array_unref(file);
		file = mp3_of(3, 0x80, synced);
		why = survey_of(AXIS_MUSIC_TAG_MP3, file, pairs, NULL);
		g_assert_nonnull(strstr(why, "COMM"));
		g_free(why);
	}
	/* Extended headers. */
	{
		g_autoptr(GByteArray) body = g_byte_array_new();
		g_autoptr(GByteArray) file = NULL;
		static const guint8 ext23[] = { 0, 0, 0, 6, 0, 0, 0, 0, 0, 0 };
		static const guint8 ext24[] = { 0, 0, 0, 6, 1, 0 };

		g_byte_array_append(body, ext23, sizeof(ext23));
		TEXT(body, 3, "TBPM", "120");
		TEXT(body, 3, "USLT", "x");
		file = mp3_of(3, 0x40, body);
		why = survey_of(AXIS_MUSIC_TAG_MP3, file, pairs, NULL);
		g_assert_nonnull(strstr(why, "USLT"));
		g_free(why);
		g_byte_array_set_size(body, 0);
		g_byte_array_append(body, ext24, sizeof(ext24));
		TEXT(body, 4, "TBPM", "120");
		TEXT(body, 4, "USLT", "x");
		g_byte_array_unref(file);
		file = mp3_of(4, 0x40, body);
		why = survey_of(AXIS_MUSIC_TAG_MP3, file, pairs, NULL);
		g_assert_nonnull(strstr(why, "USLT"));
		g_free(why);
	}
	/* 2.4: a frame unsynchronised, with its data length; one compressed;
	 * one encrypted. */
	{
		g_autoptr(GByteArray) frames = g_byte_array_new();
		g_autoptr(GByteArray) file = NULL;
		static const guint8 data[] = { 0, 0, 0, 5, 0, 'R', 'o', 0xff, 0, 'k' };

		frame(frames, 4, "TCOM", data, sizeof(data), 0x03);
		TEXT(frames, 4, "WOAR", "x");
		file = mp3_of(4, 0, frames);
		why = survey_of(AXIS_MUSIC_TAG_MP3, file, pairs, NULL);
		g_assert_nonnull(strstr(why, "WOAR"));
		g_free(why);
		g_byte_array_set_size(frames, 0);
		frame(frames, 4, "TCOM", data, sizeof(data), 0x09);
		g_byte_array_unref(file);
		file = mp3_of(4, 0, frames);
		why = survey_of(AXIS_MUSIC_TAG_MP3, file, pairs, NULL);
		g_assert_nonnull(strstr(why, "compressed or encrypted"));
		g_free(why);
		g_byte_array_set_size(frames, 0);
		frame(frames, 3, "TCOM", data, sizeof(data), 0x40);
		g_byte_array_unref(file);
		file = mp3_of(3, 0, frames);
		why = survey_of(AXIS_MUSIC_TAG_MP3, file, pairs, NULL);
		g_assert_nonnull(strstr(why, "compressed or encrypted"));
		g_free(why);
	}
	/* A second tag after the first. */
	{
		g_autoptr(GByteArray) frames = g_byte_array_new();
		g_autoptr(GByteArray) first = NULL;
		g_autoptr(GByteArray) second = NULL;
		g_autoptr(GByteArray) both = g_byte_array_new();

		TEXT(frames, 3, "TBPM", "120");
		first = mp3_of(3, 0, frames);
		second = mp3_of(3, 0, frames);
		g_byte_array_append(both, first->data, first->len - 8);
		g_byte_array_append(both, second->data, second->len);
		why = survey_of(AXIS_MUSIC_TAG_MP3, both, pairs, NULL);
		g_assert_nonnull(strstr(why, "second ID3v2 tag"));
		g_free(why);
	}
	/* Chapters: a title and a subtitle inside pass; a link does not; one
	 * without a title does not; a table of contents with frames inside
	 * does not. */
	{
		g_autoptr(GByteArray) chap = g_byte_array_new();
		g_autoptr(GByteArray) sub = g_byte_array_new();
		static const guint8 times[16] = { 0 };
		static const guint8 ctoc[] = { 't', 'o', 'c', 0, 3, 1, 'c', 'h', '1', 0 };

		g_byte_array_append(chap, (const guint8 *)"ch1", 4);
		g_byte_array_append(chap, times, 16);
		TEXT(sub, 4, "TIT2", "Part One");
		TEXT(sub, 4, "TIT3", "Sub");
		g_byte_array_append(chap, sub->data, sub->len);
		why = with_frame(4, pairs, "CHAP", chap->data, chap->len);
		g_assert_null(why);
		why = with_frame(4, pairs, "CTOC", ctoc, sizeof(ctoc));
		g_assert_null(why);
		g_byte_array_set_size(sub, 0);
		TEXT(sub, 4, "WXXX", "x");
		g_byte_array_append(chap, sub->data, sub->len);
		why = with_frame(4, pairs, "CHAP", chap->data, chap->len);
		g_assert_nonnull(strstr(why, "WXXX inside its chapter"));
		g_free(why);
		g_byte_array_set_size(chap, 0);
		g_byte_array_append(chap, (const guint8 *)"ch1", 4);
		g_byte_array_append(chap, times, 16);
		why = with_frame(4, pairs, "CHAP", chap->data, chap->len);
		g_assert_nonnull(strstr(why, "no title"));
		g_free(why);
		g_byte_array_set_size(chap, 0);
		g_byte_array_append(chap, ctoc, sizeof(ctoc));
		TEXT(chap, 4, "TIT2", "Contents");
		why = with_frame(4, pairs, "CTOC", chap->data, chap->len);
		g_assert_nonnull(strstr(why, "CTOC"));
		g_free(why);
	}
}

/* A FLAC file: its marker, a STREAMINFO block, @blocks (each with its
 * header but its last flag), the last flag set on the last. */
static GByteArray *
flac_of(GPtrArray *blocks)
{
	GByteArray *b = g_byte_array_new();
	guint8 info[38] = { 0, 0, 0, 34 };
	guint i;

	g_byte_array_append(b, (const guint8 *)"fLaC", 4);
	if (blocks->len == 0)
		info[0] |= 0x80;
	g_byte_array_append(b, info, sizeof(info));
	for (i = 0; i < blocks->len; i++) {
		GByteArray *block = g_ptr_array_index(blocks, i);
		guint at = b->len;

		g_byte_array_append(b, block->data, block->len);
		if (i + 1 == blocks->len)
			b->data[at] |= 0x80;
	}
	return b;
}

/* A block of @type holding @data. */
static GByteArray *
block_of(
	guint8      type,
	GByteArray *data
){
	GByteArray *b = g_byte_array_new();
	guint8 h[4] = { type, (guint8)(data->len >> 16), (guint8)(data->len >> 8), (guint8)data->len };

	g_byte_array_append(b, h, 4);
	g_byte_array_append(b, data->data, data->len);
	return b;
}

/* Vorbis comments of @entries ("NAME=value"), ended by %NULL. */
static GByteArray *
comments_of(const gchar *const *entries)
{
	GByteArray *b = g_byte_array_new();
	guint n = entries != NULL ? g_strv_length((gchar **)entries) : 0;
	guint i;

	put32le(b, 7);
	g_byte_array_append(b, (const guint8 *)"Example", 7);
	put32le(b, n);
	for (i = 0; i < n; i++) {
		put32le(b, (guint32)strlen(entries[i]));
		g_byte_array_append(b, (const guint8 *)entries[i], (guint)strlen(entries[i]));
	}
	return b;
}

static gchar *
flac_comments(
	const gchar *const *entries,
	GPtrArray          *pairs
){
	g_autoptr(GPtrArray) blocks = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);
	g_autoptr(GByteArray) c = comments_of(entries);
	g_autoptr(GByteArray) file = NULL;

	g_ptr_array_add(blocks, block_of(4, c));
	file = flac_of(blocks);
	return survey_of(AXIS_MUSIC_TAG_FLAC, file, pairs, NULL);
}

/* An Ogg page of @serial holding @packet whole (@first: it begins the
 * stream), into @b. */
static void
ogg_page(
	GByteArray   *b,
	guint32       serial,
	guint32       sequence,
	gboolean      first,
	const guint8 *packet,
	gsize         n
){
	guint8 h[27] = { 'O', 'g', 'g', 'S', 0, (guint8)(first ? 2 : 0) };
	g_autoptr(GByteArray) lacing = g_byte_array_new();
	gsize left = n;

	h[14] = (guint8)serial;
	h[15] = (guint8)(serial >> 8);
	h[16] = (guint8)(serial >> 16);
	h[17] = (guint8)(serial >> 24);
	h[18] = (guint8)sequence;
	for (;;) {
		guint8 l = (guint8)MIN(left, 255);

		g_byte_array_append(lacing, &l, 1);
		if (left < 255)
			break;
		left -= 255;
	}
	g_assert_cmpuint(lacing->len, <=, 255);
	h[26] = (guint8)lacing->len;
	g_byte_array_append(b, h, 27);
	g_byte_array_append(b, lacing->data, lacing->len);
	g_byte_array_append(b, packet, (guint)n);
}

static gchar *
ogg_comments(
	gboolean            opus,
	const gchar *const *entries,
	GPtrArray          *pairs
){
	g_autoptr(GByteArray) file = g_byte_array_new();
	g_autoptr(GByteArray) head = g_byte_array_new();
	g_autoptr(GByteArray) tags = g_byte_array_new();
	g_autoptr(GByteArray) c = comments_of(entries);
	static const guint8 zeros[22] = { 0 };

	g_byte_array_append(head, (const guint8 *)(opus ? "OpusHead" : "\001vorbis"), opus ? 8 : 7);
	g_byte_array_append(head, zeros, sizeof(zeros));
	g_byte_array_append(tags, (const guint8 *)(opus ? "OpusTags" : "\003vorbis"), opus ? 8 : 7);
	g_byte_array_append(tags, c->data, c->len);
	ogg_page(file, 77, 0, TRUE, head->data, head->len);
	ogg_page(file, 77, 1, FALSE, tags->data, tags->len);
	return survey_of(AXIS_MUSIC_TAG_OGG, file, pairs, NULL);
}

/*
 * Vorbis comments, of FLAC and of Ogg Vorbis and Opus: a name twice (in
 * any case) is refused unless Axis writes it; so are COMMENT (renamed),
 * a picture in a comment, a comment without a name or '='; a FLAC file's
 * APPLICATION and CUESHEET blocks, two blocks of comments, and a tag before
 * its marker.  Pictures, padding and the seek table pass.
 */
static void
test_survey_vorbis(void)
{
	static const gchar *const ok[] = { "TITLE=Old", "title=Older", "ARTIST=A", "ARTIST=B", "GENRE=Ambient",
		"REPLAYGAIN_TRACK_GAIN=-6 dB", "Made Up Key=x", "ENCODER=x", "ENCODER=y", NULL };
	static const gchar *const twice[] = { "GENRE=Ambient", "genre=Drone", NULL };
	static const gchar *const comment[] = { "COMMENT=A note", NULL };
	static const gchar *const picture[] = { "METADATA_BLOCK_PICTURE=AAAA", NULL };
	static const gchar *const no_eq[] = { "JUSTWORDS", NULL };
	static const gchar *const no_name[] = { "=value", NULL };
	AxisMusicTagFields f;
	g_autoptr(GPtrArray) pairs = NULL;
	gchar *why;
	guint opus;

	fields_fill(&f);
	pairs = axis_music_tag_pairs(AXIS_MUSIC_TAG_FLAC, &f);
	axis_music_tag_fields_clear(&f);
	why = flac_comments(ok, pairs);
	g_assert_null(why);
	why = flac_comments(twice, pairs);
	g_assert_nonnull(strstr(why, "genre appears more than once"));
	g_free(why);
	why = flac_comments(comment, pairs);
	g_assert_nonnull(strstr(why, "COMMENT"));
	g_free(why);
	why = flac_comments(picture, pairs);
	g_assert_nonnull(strstr(why, "METADATA_BLOCK_PICTURE"));
	g_free(why);
	why = flac_comments(no_eq, pairs);
	g_assert_nonnull(strstr(why, "NAME=value"));
	g_free(why);
	why = flac_comments(no_name, pairs);
	g_assert_nonnull(strstr(why, "NAME=value"));
	g_free(why);
	for (opus = 0; opus <= 1; opus++) {
		why = ogg_comments(opus, ok, pairs);
		g_assert_null(why);
		why = ogg_comments(opus, twice, pairs);
		g_assert_nonnull(strstr(why, "more than once"));
		g_free(why);
	}
	/* The blocks of a FLAC file. */
	{
		g_autoptr(GPtrArray) blocks = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);
		g_autoptr(GByteArray) c = comments_of(ok);
		g_autoptr(GByteArray) small = g_byte_array_new();
		g_autoptr(GByteArray) file = NULL;
		g_autoptr(GByteArray) tagged = g_byte_array_new();

		g_byte_array_set_size(small, 12);
		memset(small->data, 0, small->len);
		g_ptr_array_add(blocks, block_of(1, small));
		g_ptr_array_add(blocks, block_of(3, small));
		g_ptr_array_add(blocks, block_of(6, small));
		g_ptr_array_add(blocks, block_of(4, c));
		file = flac_of(blocks);
		why = survey_of(AXIS_MUSIC_TAG_FLAC, file, pairs, NULL);
		g_assert_null(why);
		g_ptr_array_add(blocks, block_of(2, small));
		g_byte_array_unref(file);
		file = flac_of(blocks);
		why = survey_of(AXIS_MUSIC_TAG_FLAC, file, pairs, NULL);
		g_assert_nonnull(strstr(why, "APPLICATION"));
		g_free(why);
		g_ptr_array_remove_index(blocks, blocks->len - 1);
		g_ptr_array_add(blocks, block_of(5, small));
		g_byte_array_unref(file);
		file = flac_of(blocks);
		why = survey_of(AXIS_MUSIC_TAG_FLAC, file, pairs, NULL);
		g_assert_nonnull(strstr(why, "CUESHEET"));
		g_free(why);
		g_ptr_array_remove_index(blocks, blocks->len - 1);
		g_ptr_array_add(blocks, block_of(4, c));
		g_byte_array_unref(file);
		file = flac_of(blocks);
		why = survey_of(AXIS_MUSIC_TAG_FLAC, file, pairs, NULL);
		g_assert_nonnull(strstr(why, "two blocks of comments"));
		g_free(why);
		g_ptr_array_remove_index(blocks, blocks->len - 1);
		g_ptr_array_add(blocks, block_of(9, small));
		g_byte_array_unref(file);
		file = flac_of(blocks);
		why = survey_of(AXIS_MUSIC_TAG_FLAC, file, pairs, NULL);
		g_assert_nonnull(strstr(why, "type 9"));
		g_free(why);
		/* An ID3v2 tag before the marker. */
		g_byte_array_append(tagged, (const guint8 *)"ID3\003\000\000\000\000\000\000", 10);
		g_byte_array_append(tagged, file->data, file->len);
		why = survey_of(AXIS_MUSIC_TAG_FLAC, tagged, pairs, NULL);
		g_assert_nonnull(strstr(why, "does not begin as a FLAC file"));
		g_free(why);
	}
}

/* An MPEG-1 layer III frame of @mono with a Xing (or Info) frame holding
 * LAME's tag of @delay and @padding, after @tag bytes of ID3v2; @id3v1:
 * an ID3v1 tag ends it. */
static GByteArray *
lame_of(
	gboolean mono,
	guint    delay,
	guint    padding,
	gboolean info,
	gboolean id3v1
){
	GByteArray *b = g_byte_array_new();
	guint8 h[4] = { 0xff, 0xfb, 0x90, (guint8)(mono ? 0xc4 : 0x64) };
	guint8 lame[36] = { 'L', 'A', 'M', 'E', '3', '.', '1', '0', '0' };
	guint side = mono ? 17 : 32;

	g_byte_array_append(b, (const guint8 *)"ID3\004\000\000\000\000\000\000", 10);
	g_byte_array_append(b, h, 4);
	g_byte_array_set_size(b, b->len + side);
	memset(b->data + b->len - side, 0, side);
	g_byte_array_append(b, (const guint8 *)(info ? "Info" : "Xing"), 4);
	put32(b, 0x01);
	put32(b, 100);
	lame[21] = (guint8)(delay >> 4);
	lame[22] = (guint8)(((delay & 0x0f) << 4) | ((padding >> 8) & 0x0f));
	lame[23] = (guint8)padding;
	g_byte_array_append(b, lame, sizeof(lame));
	g_byte_array_set_size(b, b->len + 400);
	memset(b->data + b->len - 400, 0, 400);
	if (id3v1) {
		guint8 v1[128] = { 'T', 'A', 'G' };

		g_byte_array_append(b, v1, sizeof(v1));
	}
	return b;
}

/*
 * LAME's delay and padding, read by Axis (the same with any ffmpeg):
 * mono and stereo, Xing and Info; a difference of padding alone is told;
 * an ID3v1 tag at the end is found.
 */
static void
test_survey_gapless(void)
{
	guint mono;

	for (mono = 0; mono <= 1; mono++) {
		g_autoptr(GByteArray) a = lame_of(mono, 576, 756, mono, FALSE);
		g_autoptr(GByteArray) b = lame_of(mono, 576, 856, !mono, TRUE);
		g_autoptr(GByteArray) c = lame_of(mono, 576, 756, !mono, TRUE);
		AxisMusicTagSurvey sa;
		AxisMusicTagSurvey sb;
		AxisMusicTagSurvey sc;
		g_autofree gchar *differ = NULL;
		g_autofree gchar *same = NULL;
		g_autofree gchar *why = NULL;

		g_assert_true(axis_music_tag_survey_gapless(mem_read, a, a->len, &sa));
		g_assert_true(axis_music_tag_survey_gapless(mem_read, b, b->len, &sb));
		g_assert_true(axis_music_tag_survey_gapless(mem_read, c, c->len, &sc));
		g_assert_true(sa.xing && sa.lame);
		g_assert_cmpuint(sa.lame_delay, ==, 576);
		g_assert_cmpuint(sa.lame_padding, ==, 756);
		g_assert_cmpuint(sb.lame_padding, ==, 856);
		g_assert_false(sa.id3v1);
		g_assert_true(sb.id3v1);
		differ = axis_music_tag_gapless_differ(&sa, &sb);
		g_assert_nonnull(strstr(differ, "gapless"));
		same = axis_music_tag_gapless_differ(&sa, &sc);
		g_assert_null(same);
		/* The survey of a whole file finds the same. */
		why = survey_of(AXIS_MUSIC_TAG_MP3, b, NULL, &sb);
		g_assert_null(why);
		g_assert_true(sb.lame && sb.id3v1);
		g_assert_cmpuint(sb.lame_padding, ==, 856);
	}
}

/*
 * Hostile bytes: every cut of a tag of each kind, sizes past the tag or
 * the file, sizes that are not synchsafe, more frames than the reader
 * reads, a frame larger than it reads: each is read without reading past
 * its bytes (mem_read asserts it), and none is said yes to unless whole.
 */
static void
test_survey_hostile(void)
{
	g_autoptr(GPtrArray) pairs = mp3_pairs();
	g_autoptr(GByteArray) frames = g_byte_array_new();
	g_autoptr(GByteArray) mp3 = NULL;
	g_autoptr(GByteArray) flac = NULL;
	g_autoptr(GByteArray) ogg = g_byte_array_new();
	g_autoptr(GPtrArray) blocks = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);
	static const gchar *const entries[] = { "GENRE=Ambient", "Made Up=x", NULL };
	g_autoptr(GByteArray) c = comments_of(entries);
	gchar *why;
	guint n;

	TEXT(frames, 4, "TBPM", "120");
	TEXT(frames, 4, "TCOM", "A Composer");
	mp3 = mp3_of(4, 0, frames);
	g_ptr_array_add(blocks, block_of(4, c));
	flac = flac_of(blocks);
	{
		g_autoptr(GByteArray) head = g_byte_array_new();
		g_autoptr(GByteArray) tags = g_byte_array_new();
		static const guint8 zeros[22] = { 0 };

		g_byte_array_append(head, (const guint8 *)"\001vorbis", 7);
		g_byte_array_append(head, zeros, sizeof(zeros));
		g_byte_array_append(tags, (const guint8 *)"\003vorbis", 7);
		g_byte_array_append(tags, c->data, c->len);
		ogg_page(ogg, 5, 0, TRUE, head->data, head->len);
		ogg_page(ogg, 5, 1, FALSE, tags->data, tags->len);
	}
	for (n = 0; n < flac->len; n++) {
		g_autoptr(GByteArray) cut = g_byte_array_new();

		g_byte_array_append(cut, flac->data, n);
		why = survey_of(AXIS_MUSIC_TAG_FLAC, cut, pairs, NULL);
		g_assert_nonnull(why);
		g_free(why);
	}
	for (n = 0; n < ogg->len; n++) {
		g_autoptr(GByteArray) cut = g_byte_array_new();

		g_byte_array_append(cut, ogg->data, n);
		why = survey_of(AXIS_MUSIC_TAG_OGG, cut, pairs, NULL);
		g_assert_nonnull(why);
		g_free(why);
	}
	/* (An MP3 cut inside its tag says no; past it, its audio is short.) */
	for (n = 0; n < mp3->len; n++) {
		g_autoptr(GByteArray) cut = g_byte_array_new();

		g_byte_array_append(cut, mp3->data, n);
		why = survey_of(AXIS_MUSIC_TAG_MP3, cut, pairs, NULL);
		if (n >= 10 && n < mp3->len - 8)
			g_assert_nonnull(why);
		g_free(why);
	}
	/* Every byte of each, changed to each of three values. */
	for (n = 0; n < mp3->len + flac->len + ogg->len; n++) {
		static const guint8 values[] = { 0x00, 0x7f, 0xff };
		guint v;

		for (v = 0; v < G_N_ELEMENTS(values); v++) {
			GByteArray *which = n < mp3->len ? mp3 : n < mp3->len + flac->len ? flac : ogg;
			AxisMusicTagKind kind = which == mp3 ? AXIS_MUSIC_TAG_MP3 : which == flac ? AXIS_MUSIC_TAG_FLAC :
				AXIS_MUSIC_TAG_OGG;
			guint at = which == mp3 ? n : which == flac ? n - mp3->len : n - mp3->len - flac->len;
			g_autoptr(GByteArray) bent = g_byte_array_new();

			g_byte_array_append(bent, which->data, which->len);
			bent->data[at] = values[v];
			g_free(survey_of(kind, bent, pairs, NULL));
		}
	}
	/* A frame size past the tag; a size not synchsafe; a tag past the
	 * file. */
	{
		g_autoptr(GByteArray) bad = g_byte_array_new();
		static const guint8 h[] = { 'I', 'D', '3', 4, 0, 0, 0, 0, 0, 20, 'T', 'B', 'P', 'M', 0, 0, 1, 0, 0, 0 };
		static const guint8 h2[] = { 'I', 'D', '3', 4, 0, 0, 0, 0, 0, 20, 'T', 'B', 'P', 'M', 0, 0, 0, 0x80, 0, 0 };
		static const guint8 h3[] = { 'I', 'D', '3', 3, 0, 0, 0, 0, 0x7f, 0x7f, 'T' };

		g_byte_array_append(bad, h, sizeof(h));
		g_byte_array_set_size(bad, 40);
		why = survey_of(AXIS_MUSIC_TAG_MP3, bad, pairs, NULL);
		g_assert_nonnull(strstr(why, "longer than its tag"));
		g_free(why);
		g_byte_array_set_size(bad, 0);
		g_byte_array_append(bad, h2, sizeof(h2));
		g_byte_array_set_size(bad, 40);
		why = survey_of(AXIS_MUSIC_TAG_MP3, bad, pairs, NULL);
		g_assert_nonnull(strstr(why, "cannot read"));
		g_free(why);
		g_byte_array_set_size(bad, 0);
		g_byte_array_append(bad, h3, sizeof(h3));
		why = survey_of(AXIS_MUSIC_TAG_MP3, bad, pairs, NULL);
		g_assert_nonnull(strstr(why, "longer than the file"));
		g_free(why);
	}
	/* More frames than are read; a frame of more than 1 MiB. */
	{
		g_autoptr(GByteArray) many = g_byte_array_new();
		g_autoptr(GByteArray) file = NULL;
		g_autofree gchar *big = g_strnfill(1024 * 1024 + 1, 'a');
		guint i;

		for (i = 0; i < AXIS_MUSIC_TAG_SURVEY_ITEMS + 1; i++)
			frame(many, 3, "APIC", "\0x\0\0", 4, 0);
		file = mp3_of(3, 0, many);
		why = survey_of(AXIS_MUSIC_TAG_MP3, file, pairs, NULL);
		g_assert_nonnull(strstr(why, "more than"));
		g_free(why);
		g_byte_array_set_size(many, 0);
		text_frame(many, 3, "TCOM", big, strlen(big));
		g_byte_array_unref(file);
		file = mp3_of(3, 0, many);
		why = survey_of(AXIS_MUSIC_TAG_MP3, file, pairs, NULL);
		g_assert_nonnull(strstr(why, "larger than 1 MiB"));
		g_free(why);
	}
}

/* ── With ffmpeg ────────────────────────────────────────────────── */

typedef struct
{
	gchar *dir;
	gchar *ffmpeg;
	gchar *ffprobe;
	const gchar *ffmpeg_argv[2];
	const gchar *ffprobe_argv[2];
	AxisMusicTagTools tools;
} Fixture;

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	memset(fx, 0, sizeof(*fx));
	fx->ffmpeg = g_find_program_in_path("ffmpeg");
	fx->ffprobe = g_find_program_in_path("ffprobe");
	fx->dir = g_dir_make_tmp("axis-music-tag-XXXXXX", &error);
	g_assert_no_error(error);
	fx->ffmpeg_argv[0] = fx->ffmpeg;
	fx->ffprobe_argv[0] = fx->ffprobe;
	fx->tools.ffmpeg = fx->ffmpeg_argv;
	fx->tools.ffprobe = fx->ffprobe_argv;
}

static void
remove_tree(const gchar *path)
{
	GDir *dir = g_dir_open(path, 0, NULL);
	const gchar *name;

	while (dir != NULL && (name = g_dir_read_name(dir)) != NULL) {
		g_autofree gchar *child = g_build_filename(path, name, NULL);

		if (g_file_test(child, G_FILE_TEST_IS_DIR) && !g_file_test(child, G_FILE_TEST_IS_SYMLINK))
			remove_tree(child);
		else
			(void)g_unlink(child);
	}
	if (dir != NULL)
		g_dir_close(dir);
	(void)g_rmdir(path);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	(void)data;
	remove_tree(fx->dir);
	g_free(fx->dir);
	g_free(fx->ffmpeg);
	g_free(fx->ffprobe);
}

static gboolean
tools(Fixture *fx)
{
	if (fx->ffmpeg != NULL && fx->ffprobe != NULL)
		return TRUE;
	g_test_skip("ffmpeg and ffprobe are needed to make and read audio files");
	return FALSE;
}

/* Runs @argv; its output; fails the test when it fails. */
static gchar *
spawn(const gchar *const *argv)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *err = NULL;
	gchar *out = NULL;
	gint status = 0;

	g_assert_true(g_spawn_sync(NULL, (gchar **)argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, &out, &err, &status,
		&error));
	g_assert_no_error(error);
	if (!g_spawn_check_wait_status(status, NULL))
		g_error("%s failed: %s", argv[0], err);
	return out;
}

/* A track of 3 seconds in @format (make-music-album.sh's), with the
 * generator's tags, at @dir/03 - Example Light.<ext>: its path. */
static gchar *
make_track(
	Fixture     *fx,
	const gchar *format,
	const gchar *ext
){
	const gchar *argv[] = { "sh", "tests/tools/make-music-album.sh", "-f", format, "-a", "Bo Sample", "-A",
		"Copperfen Nights", "-g", GROUP, "-y", "2019", fx->dir, "3:3:Example Light", NULL };
	g_autofree gchar *name = g_strdup_printf("03 - Example Light.%s", ext);

	g_free(spawn(argv));
	return g_build_filename(fx->dir, name, NULL);
}

/* @path again as @to with @extra ffmpeg options of its output, every
 * stream copied (a picture of 16 by 16 pixels added with @picture). */
static gchar *
remux(
	Fixture            *fx,
	const gchar        *path,
	const gchar        *to,
	gboolean            picture,
	const gchar *const *extra
){
	g_autoptr(GPtrArray) argv = g_ptr_array_new();
	g_autofree gchar *out = g_build_filename(fx->dir, to, NULL);
	g_autofree gchar *png = g_build_filename(fx->dir, "front.png", NULL);
	guint i;

	g_ptr_array_add(argv, (gpointer)"ffmpeg");
	g_ptr_array_add(argv, (gpointer)"-v");
	g_ptr_array_add(argv, (gpointer)"error");
	g_ptr_array_add(argv, (gpointer)"-y");
	g_ptr_array_add(argv, (gpointer)"-i");
	g_ptr_array_add(argv, (gpointer)path);
	if (picture) {
		static const gchar *const words[] = { "-map", "0:a", "-map", "1:v", "-c:v", "copy", "-disposition:v:0",
			"attached_pic", NULL };

		/* (A picture made first: one made in the same run by lavfi left
		 * a FLAC file without its audio packets.) */
		if (!g_file_test(png, G_FILE_TEST_EXISTS)) {
			const gchar *make[] = { "ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i",
				"color=c=0x336699:s=16x16:d=1", "-frames:v", "1", png, NULL };

			g_free(spawn(make));
		}
		g_ptr_array_add(argv, (gpointer)"-i");
		g_ptr_array_add(argv, png);
		for (i = 0; words[i] != NULL; i++)
			g_ptr_array_add(argv, (gpointer)words[i]);
	} else {
		g_ptr_array_add(argv, (gpointer)"-map");
		g_ptr_array_add(argv, (gpointer)"0");
	}
	g_ptr_array_add(argv, (gpointer)"-c:a");
	g_ptr_array_add(argv, (gpointer)"copy");
	for (i = 0; extra != NULL && extra[i] != NULL; i++)
		g_ptr_array_add(argv, (gpointer)extra[i]);
	g_ptr_array_add(argv, out);
	g_ptr_array_add(argv, NULL);
	g_free(spawn((const gchar *const *)argv->pdata));
	return g_steal_pointer(&out);
}

/* What ffprobe says of @path, read as the writer reads it. */
static AxisMusicTagProbe *
probe_path(const gchar *path)
{
	const gchar *argv[] = { "ffprobe", "-v", "error", "-show_entries", "format=format_name:format_tags:stream=index,"
		"codec_type,codec_name,start_time:stream_disposition=attached_pic:stream_tags", "-of", "json", path, NULL };
	g_autofree gchar *out = spawn(argv);
	g_autofree gchar *problem = NULL;
	AxisMusicTagProbe *probe = axis_music_tag_probe_read(out, strlen(out), &problem);

	if (probe == NULL)
		g_error("ffprobe's answer of %s: %s", path, problem);
	return probe;
}

/* The SHA-256 of each audio packet of @path, in one text. */
static gchar *
audio_hash(const gchar *path)
{
	const gchar *argv[] = { "ffmpeg", "-v", "error", "-i", path, "-map", "0:a", "-c", "copy", "-f", "streamhash",
		"-hash", "sha256", "-", NULL };

	return spawn(argv);
}

/* Tags @source into @to with @fields: whether it was written, and why not. */
static gboolean
write_tags(
	Fixture                  *fx,
	const gchar              *source,
	const gchar              *to,
	const AxisMusicTagFields *fields,
	gchar                   **why
){
	g_autofree gchar *out = g_build_filename(fx->dir, to, NULL);
	gint in_fd = open(source, O_RDONLY | O_CLOEXEC);
	gint out_fd = open(out, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
	struct stat proven;
	struct stat st;
	gboolean ok;

	g_assert_cmpint(in_fd, >=, 0);
	g_assert_cmpint(out_fd, >=, 0);
	ok = axis_music_tag_write(&fx->tools, fields, in_fd, out_fd, &proven, why);
	close(in_fd);
	/* What was proven is the file as it is. */
	if (ok) {
		g_assert_cmpint(fstat(out_fd, &st), ==, 0);
		g_assert_cmpint(proven.st_size, >, 0);
		g_assert_cmpint(proven.st_size, ==, st.st_size);
		g_assert_cmpuint(proven.st_ino, ==, st.st_ino);
	}
	close(out_fd);
	if (!ok)
		g_test_message("%s not written: %s", source, *why);
	return ok;
}

/* Whether this ffmpeg has the encoder @name (make-music-album.sh needs
 * one for each format). */
static gboolean
has_encoder(
	Fixture     *fx,
	const gchar *name
){
	const gchar *argv[] = { fx->ffmpeg, "-hide_banner", "-encoders", NULL };
	g_autofree gchar *out = spawn(argv);
	g_autofree gchar *word = g_strdup_printf(" %s ", name);

	return strstr(out, word) != NULL;
}

static const gchar *
tag_of(
	GHashTable  *tags,
	const gchar *key
){
	g_autofree gchar *lower = g_ascii_strdown(key, -1);

	return g_hash_table_lookup(tags, lower);
}

/* The tags of the file: the format's, or an Ogg file's audio stream's. */
static GHashTable *
tags_of(AxisMusicTagProbe *probe)
{
	if (strcmp(probe->format, "ogg") == 0) {
		AxisMusicTagStream *audio = g_ptr_array_index(probe->streams, 0);

		return audio->tags;
	}
	return probe->tags;
}

static guint
pictures_of(AxisMusicTagProbe *probe)
{
	guint n = 0;
	guint i;

	for (i = 0; i < probe->streams->len; i++) {
		AxisMusicTagStream *s = g_ptr_array_index(probe->streams, i);

		n += s->picture ? 1 : 0;
	}
	return n;
}

/*
 * Spec (music): An album is tagged; An M4A album.  MP3 (with LAME's frame
 * and without one), FLAC, Ogg Vorbis, Ogg Opus and M4A: written, the audio
 * packets the same, the titles, numbers and dates Axis's, the ReplayGain
 * and the picture kept; MusicBrainz's ids in every container but M4A.
 */
static void
test_each_format(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *format;
		const gchar *ext;
		const gchar *encoder;
		gboolean     picture;
		gboolean     ids;
		const gchar *date;
	} cases[] = {
		{ "mp3", "mp3", "libmp3lame", TRUE, TRUE, "2019" },
		{ "flac", "flac", "flac", TRUE, TRUE, "2019-03" },
		{ "ogg", "ogg", "libvorbis", FALSE, TRUE, "2019-03" },
		{ "opus", "opus", "libopus", FALSE, TRUE, "2019-03" },
		{ "m4a", "m4a", "aac", TRUE, FALSE, "2019-03" },
	};
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		const gchar *rg[] = { "-metadata", "REPLAYGAIN_TRACK_GAIN=-6.50 dB", NULL };
		const gchar *rg_ogg[] = { "-metadata:s:a:0", "REPLAYGAIN_TRACK_GAIN=-6.50 dB", NULL };
		g_autofree gchar *made = make_track(fx, cases[i].format, cases[i].ext);
		g_autofree gchar *with_name = g_strdup_printf("source.%s", cases[i].ext);
		g_autofree gchar *out_name = g_strdup_printf("tagged.%s", cases[i].ext);
		g_autofree gchar *source = NULL;
		g_autofree gchar *out = NULL;
		g_autofree gchar *why = NULL;
		g_autofree gchar *before = NULL;
		g_autofree gchar *after = NULL;
		g_autoptr(AxisMusicTagProbe) probe = NULL;
		AxisMusicTagFields f;
		GHashTable *tags;

		/* (An ffmpeg built without the format's encoder cannot make the
		 * track: that format is left out, not failed.) */
		if (!has_encoder(fx, cases[i].encoder)) {
			g_test_message("%s left out: this ffmpeg has no encoder %s", cases[i].format, cases[i].encoder);
			continue;
		}
		g_test_message("%s", cases[i].format);
		source = remux(fx, made, with_name, cases[i].picture, strcmp(cases[i].ext, "ogg") == 0 ||
			strcmp(cases[i].ext, "opus") == 0 ? rg_ogg : rg);
		fields_fill(&f);
		g_assert_true(write_tags(fx, source, out_name, &f, &why));
		axis_music_tag_fields_clear(&f);
		out = g_build_filename(fx->dir, out_name, NULL);
		before = audio_hash(source);
		after = audio_hash(out);
		g_assert_cmpstr(before, ==, after);
		probe = probe_path(out);
		tags = tags_of(probe);
		g_assert_cmpstr(tag_of(tags, "title"), ==, "A Quiet Orchard");
		g_assert_cmpstr(tag_of(tags, "album"), ==, "Copperfen Nights");
		g_assert_cmpstr(tag_of(tags, "date"), ==, cases[i].date);
		g_assert_true(g_str_has_prefix(tag_of(tags, "track"), "4"));
		/* Kept: what Axis does not set. */
		/* (An M4A's ReplayGain is a freeform atom, which ffmpeg writes
		 * no more than it keeps: /music-tag/write/refused.) */
		if (cases[i].ids)
			g_assert_cmpstr(tag_of(tags, "replaygain_track_gain"), ==, "-6.50 dB");
		g_assert_cmpuint(pictures_of(probe), ==, cases[i].picture ? 1 : 0);
		if (cases[i].ids) {
			const gchar *key = strcmp(cases[i].format, "mp3") == 0 ? "MusicBrainz Album Id" : "MUSICBRAINZ_ALBUMID";
			const gchar *rec = strcmp(cases[i].format, "mp3") == 0 ? "MusicBrainz Track Id" : "MUSICBRAINZ_TRACKID";

			g_assert_cmpstr(tag_of(tags, key), ==, RELEASE);
			g_assert_cmpstr(tag_of(tags, rec), ==, RECORDING);
		} else {
			g_assert_null(tag_of(tags, "MusicBrainz Album Id"));
		}
	}
}

/*
 * MP3 gapless information: an MP3 with LAME's frame keeps its start (its
 * delay); one without it is not given one (-write_xing 0), so that its
 * audio starts at 0 as before.
 */
static void
test_mp3_gapless(Fixture *fx, gconstpointer data)
{
	static const gchar *const no_xing[] = { "-write_xing", "0", NULL };
	g_autofree gchar *made = NULL;
	g_autofree gchar *plain = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *why2 = NULL;
	g_autofree gchar *out = NULL;
	g_autofree gchar *out_lame = NULL;
	g_autoptr(AxisMusicTagProbe) before = NULL;
	g_autoptr(AxisMusicTagProbe) after = NULL;
	g_autoptr(AxisMusicTagProbe) before_lame = NULL;
	g_autoptr(AxisMusicTagProbe) after_lame = NULL;
	AxisMusicTagFields f;
	AxisMusicTagStream *a;
	AxisMusicTagStream *b;

	(void)data;
	if (!tools(fx))
		return;
	made = make_track(fx, "mp3", "mp3");
	plain = remux(fx, made, "plain.mp3", FALSE, no_xing);
	fields_fill(&f);
	g_assert_true(write_tags(fx, plain, "plain-tagged.mp3", &f, &why));
	g_assert_true(write_tags(fx, made, "lame-tagged.mp3", &f, &why2));
	axis_music_tag_fields_clear(&f);
	out = g_build_filename(fx->dir, "plain-tagged.mp3", NULL);
	out_lame = g_build_filename(fx->dir, "lame-tagged.mp3", NULL);
	before = probe_path(plain);
	after = probe_path(out);
	before_lame = probe_path(made);
	after_lame = probe_path(out_lame);
	b = g_ptr_array_index(before->streams, 0);
	a = g_ptr_array_index(after->streams, 0);
	g_assert_true(a->has_start && b->has_start);
	g_assert_cmpfloat_with_epsilon(a->start, b->start, 0.0005);
	b = g_ptr_array_index(before_lame->streams, 0);
	a = g_ptr_array_index(after_lame->streams, 0);
	g_assert_cmpfloat_with_epsilon(a->start, b->start, 0.0005);
	/* (The LAME frame's delay is a start after 0.) */
	g_assert_cmpfloat(b->start, >, 0.0);
}

/*
 * Files the writer leaves as they came: an Ogg file with a picture (its
 * writer would drop it), an M4A with a tag ffmpeg cannot write back, and a
 * WAV (not a container of the list).  Each says why, and the output stays
 * as the writer found it for the caller to drop.
 */
static void
test_refused(Fixture *fx, gconstpointer data)
{
	/* A FLAC picture block of a 1-pixel "image/png" of no data: enough
	 * for the demuxer to show a picture stream. */
	static const guint8 block[] = { 0, 0, 0, 3, 0, 0, 0, 9, 'i', 'm', 'a', 'g', 'e', '/', 'p', 'n', 'g', 0, 0, 0, 0,
		0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 24, 0, 0, 0, 0, 0, 0, 0, 8, 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
	g_autofree gchar *b64 = g_base64_encode(block, sizeof(block));
	g_autofree gchar *pic = g_strdup_printf("METADATA_BLOCK_PICTURE=%s", b64);
	const gchar *ogg_extra[] = { "-metadata:s:a:0", pic, NULL };
	static const gchar *const m4a_extra[] = { "-movflags", "use_metadata_tags", "-metadata",
		"made_up_key=Example value", NULL };
	g_autofree gchar *ogg = NULL;
	g_autofree gchar *ogg_pic = NULL;
	g_autofree gchar *m4a = NULL;
	g_autofree gchar *m4a_free = NULL;
	g_autofree gchar *flac = NULL;
	g_autofree gchar *wav = NULL;
	g_autofree gchar *why = NULL;
	AxisMusicTagFields f;

	(void)data;
	if (!tools(fx))
		return;
	fields_fill(&f);
	ogg = make_track(fx, "ogg", "ogg");
	ogg_pic = remux(fx, ogg, "picture.ogg", FALSE, ogg_extra);
	{
		g_autoptr(AxisMusicTagProbe) probe = probe_path(ogg_pic);

		if (pictures_of(probe) == 1) {
			g_assert_false(write_tags(fx, ogg_pic, "picture-out.ogg", &f, &why));
			g_assert_nonnull(strstr(why, "picture inside an Ogg"));
			g_clear_pointer(&why, g_free);
		} else {
			g_test_message("this ffprobe shows no picture stream of an Ogg file's picture block");
		}
	}
	m4a = make_track(fx, "m4a", "m4a");
	m4a_free = remux(fx, m4a, "freeform.m4a", FALSE, m4a_extra);
	g_assert_false(write_tags(fx, m4a_free, "freeform-out.m4a", &f, &why));
	g_assert_nonnull(strstr(why, "would lose tags"));
	g_assert_nonnull(strstr(why, "made_up_key"));
	g_clear_pointer(&why, g_free);
	flac = make_track(fx, "flac", "flac");
	{
		static const gchar *const to_wav[] = { "-f", "wav", NULL };

		/* (remux() copies the audio: FLAC packets in WAV are refused by
		 * ffmpeg, so this one is decoded.) */
		const gchar *argv[] = { "ffmpeg", "-v", "error", "-y", "-i", flac, "-c:a", "pcm_s16le", NULL, NULL };
		g_autofree gchar *path = g_build_filename(fx->dir, "song.wav", NULL);

		(void)to_wav;
		argv[8] = path;
		g_free(spawn(argv));
		wav = g_steal_pointer(&path);
	}
	g_assert_false(write_tags(fx, wav, "song-out.wav", &f, &why));
	g_assert_nonnull(strstr(why, "ffprobe"));
	axis_music_tag_fields_clear(&f);
}

/* A stand-in ffmpeg: @body after "#!/bin/sh", at @dir/@name. */
static gchar *
stand_in(
	Fixture     *fx,
	const gchar *name,
	const gchar *body
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = g_build_filename(fx->dir, name, NULL);
	g_autofree gchar *text = g_strdup_printf("#!/bin/sh\n%s", body);

	g_assert_true(g_file_set_contents(path, text, -1, &error));
	g_assert_no_error(error);
	g_assert_cmpint(g_chmod(path, 0755), ==, 0);
	return g_steal_pointer(&path);
}

/*
 * Spec (music): The audio changed.  A stand-in ffmpeg that encodes the
 * audio again, with a tone added, when it is asked to write tags: the
 * proof refuses the file, saying its audio is not the download's.
 */
static void
test_audio_changed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *body = g_strdup_printf(
		"write=no\n"
		"for a; do [ \"$a\" = -metadata ] && write=yes; done\n"
		"prev=\n"
		"for a; do\n"
		"  shift\n"
		"  if [ $write = yes ] && [ \"$prev\" = -c ] && [ \"$a\" = copy ]; then\n"
		"    set -- \"$@\" flac -af 'aeval=val(0)+0.25*sin(2*PI*440*t)'\n"
		"  else\n"
		"    set -- \"$@\" \"$a\"\n"
		"  fi\n"
		"  prev=$a\n"
		"done\n"
		"exec '%s' \"$@\"\n", fx->ffmpeg != NULL ? fx->ffmpeg : "ffmpeg");
	g_autofree gchar *script = NULL;
	g_autofree gchar *source = NULL;
	g_autofree gchar *why = NULL;
	const gchar *argv[2] = { NULL, NULL };
	AxisMusicTagFields f;

	(void)data;
	if (!tools(fx))
		return;
	script = stand_in(fx, "ffmpeg-changes-audio", body);
	source = make_track(fx, "flac", "flac");
	argv[0] = script;
	fx->tools.ffmpeg = argv;
	fields_fill(&f);
	g_assert_false(write_tags(fx, source, "changed.flac", &f, &why));
	/* (Its codec header, which holds the audio's MD5, or its packets.) */
	g_assert_true(strstr(why, "is not the download's") != NULL);
	axis_music_tag_fields_clear(&f);
}

/*
 * Spec (helper-sandbox): A hostile file.  An ffmpeg that never ends is
 * stopped at the time limit, and one that writes past the limit of the
 * written file's size is stopped there; a program that is not installed is
 * said to be so.
 */
static void
test_limits(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *loop = NULL;
	g_autofree gchar *grow = NULL;
	g_autofree gchar *source = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *body = NULL;
	const gchar *argv[2] = { NULL, NULL };
	AxisMusicTagFields f;

	(void)data;
	if (!tools(fx))
		return;
	source = make_track(fx, "flac", "flac");
	fields_fill(&f);
	body = g_strdup_printf("for a; do [ \"$a\" = -metadata ] && exec sleep 30; done\nexec '%s' \"$@\"\n", fx->ffmpeg);
	loop = stand_in(fx, "ffmpeg-loops", body);
	argv[0] = loop;
	fx->tools.ffmpeg = argv;
	fx->tools.timeout_ms = 3000;
	g_assert_false(write_tags(fx, source, "loop.flac", &f, &why));
	g_assert_nonnull(strstr(why, "writing the tags"));
	g_clear_pointer(&why, g_free);
	g_free(body);
	/* 9 MiB more than the download's. */
	body = g_strdup_printf("for a; do [ \"$a\" = -metadata ] && exec head -c 20000000 /dev/zero >&4; done\n"
		"exec '%s' \"$@\"\n", fx->ffmpeg);
	grow = stand_in(fx, "ffmpeg-grows", body);
	argv[0] = grow;
	g_assert_false(write_tags(fx, source, "grow.flac", &f, &why));
	g_assert_nonnull(strstr(why, "more than 8 MiB larger"));
	g_clear_pointer(&why, g_free);
	fx->tools.ffmpeg = NULL;
	g_assert_false(write_tags(fx, source, "none.flac", &f, &why));
	g_assert_cmpstr(why, ==, "ffmpeg is not installed, or not where its setting says");
	axis_music_tag_fields_clear(&f);
}

/*
 * Spec (helper-sandbox): What the writer may do.  A stand-in ffmpeg that,
 * asked to write tags, first tries to read a file by its name, to make a
 * file by its name and to connect to a port on this machine, ending with
 * a status of its own for each that works, and then runs the real ffmpeg:
 * under the sandbox each is refused, and the song is written through its
 * descriptors.  Skipped where the sandbox cannot be enforced.
 */
static void
test_sandbox_allowed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GSocketListener) listener = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *secret = NULL;
	g_autofree gchar *escape = NULL;
	g_autofree gchar *body = NULL;
	g_autofree gchar *script = NULL;
	g_autofree gchar *source = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *python = g_find_program_in_path("python3");
	const gchar *argv[2] = { NULL, NULL };
	AxisMusicTagFields f;
	guint16 port;

	(void)data;
	if (!tools(fx))
		return;
	if (!enforced) {
		g_test_skip("the sandbox cannot be enforced on this machine");
		return;
	}
	listener = g_socket_listener_new();
	port = g_socket_listener_add_any_inet_port(listener, NULL, &error);
	g_assert_no_error(error);
	secret = g_build_filename(fx->dir, "library-song.flac", NULL);
	g_assert_true(g_file_set_contents(secret, "a song of the library", -1, &error));
	escape = g_build_filename(fx->dir, "escaped.flac", NULL);
	body = g_strdup_printf(
		"for a; do\n"
		"  if [ \"$a\" = -metadata ]; then\n"
		"    cat '%s' >/dev/null 2>&1 && exit 11\n"
		"    (: > '%s') 2>/dev/null && exit 12\n"
		"    if [ -n '%s' ]; then\n"
		"      '%s' -c 'import socket,sys; s=socket.socket(); s.settimeout(2); s.connect((\"127.0.0.1\", %u)); "
		"sys.exit(13)' 2>/dev/null; [ $? = 13 ] && exit 13\n"
		"    fi\n"
		"    break\n"
		"  fi\n"
		"done\n"
		"exec '%s' \"$@\"\n", secret, escape, python != NULL ? python : "", python != NULL ? python : "true",
		(guint)port, fx->ffmpeg);
	script = stand_in(fx, "ffmpeg-tries", body);
	source = make_track(fx, "flac", "flac");
	argv[0] = script;
	fx->tools.ffmpeg = argv;
	fields_fill(&f);
	g_assert_true(write_tags(fx, source, "allowed.flac", &f, &why));
	g_assert_false(g_file_test(escape, G_FILE_TEST_EXISTS));
	axis_music_tag_fields_clear(&f);
}

/* The size of @path. */
static goffset
size_of(const gchar *path)
{
	struct stat st;

	g_assert_cmpint(stat(path, &st), ==, 0);
	return st.st_size;
}

/*
 * Spec (music): The proof reads only.  A stand-in ffmpeg that, asked to
 * decode the written file (the proof's run, -xerror), runs the real ffmpeg
 * (whose hashes are right) and then cuts the file it was given to nothing,
 * through its descriptor 3 and again by reopening that descriptor for
 * writing: the proof is given the written file opened for reading only,
 * so the first cannot cut it, and the file must be as it was after the
 * proof, so the second is refused.  Whatever happens, no empty or changed
 * file is said to be written.
 */
static void
test_proof_read_only(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *python = g_find_program_in_path("python3");
	g_autofree gchar *by_fd = NULL;
	g_autofree gchar *by_name = NULL;
	g_autofree gchar *source = NULL;
	g_autofree gchar *before = NULL;
	const gchar *argv[2] = { NULL, NULL };
	AxisSandboxMode mode = axis_sandbox_get_mode();
	AxisMusicTagFields f;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	if (python == NULL) {
		g_test_skip("python3 is needed to cut a file through a descriptor");
		return;
	}
	by_fd = g_strdup_printf("cut=no\nfor a; do [ \"$a\" = -xerror ] && cut=yes; done\n"
		"'%s' \"$@\"; status=$?\n"
		"[ $cut = yes ] && '%s' -I -c 'import os\ntry:\n os.ftruncate(3, 0)\nexcept OSError:\n pass\n'\n"
		"exit $status\n", fx->ffmpeg, python);
	by_name = g_strdup_printf("cut=no\nfor a; do [ \"$a\" = -xerror ] && cut=yes; done\n"
		"'%s' \"$@\"; status=$?\n"
		"[ $cut = yes ] && (: 1<>/proc/self/fd/3; truncate -s 0 /proc/self/fd/3) 2>/dev/null\n"
		"exit $status\n", fx->ffmpeg);
	source = make_track(fx, "flac", "flac");
	before = audio_hash(source);
	fields_fill(&f);
	for (i = 0; i < 2; i++) {
		g_autofree gchar *script = stand_in(fx, i == 0 ? "ffmpeg-cuts-fd" : "ffmpeg-cuts-name", i == 0 ? by_fd : by_name);
		g_autofree gchar *to = g_strdup_printf("cut-%u.flac", i);
		g_autofree gchar *out = g_build_filename(fx->dir, to, NULL);
		g_autofree gchar *why = NULL;
		gboolean ok;

		argv[0] = script;
		fx->tools.ffmpeg = argv;
		/* (By its name: without the sandbox, which would refuse the
		 * reopening, as Axis runs where the kernel has none.) */
		if (i == 1)
			axis_sandbox_set_mode(AXIS_SANDBOX_OFF);
		ok = write_tags(fx, source, to, &f, &why);
		axis_sandbox_set_mode(mode);
		if (ok) {
			g_autofree gchar *after = audio_hash(out);

			g_assert_cmpint(size_of(out), >, 0);
			g_assert_cmpstr(after, ==, before);
		} else {
			g_assert_nonnull(strstr(why, "changed while it was proven"));
		}
		/* Through descriptor 3 the file cannot be cut at all. */
		if (i == 0)
			g_assert_true(ok);
		/* By its name, without a sandbox, it was: refused. */
		if (i == 1)
			g_assert_false(ok);
	}
	axis_music_tag_fields_clear(&f);
}

/* @path's ID3v2 frames as ffprobe shows them: the tag named @key. */
static gchar *
mp3_tag(
	const gchar *path,
	const gchar *key
){
	g_autoptr(AxisMusicTagProbe) probe = probe_path(path);
	const gchar *value = tag_of(probe->tags, key);

	return g_strdup(value);
}

/* @path's audio after a new ID3v2.3 tag of @frames, as @to: its path. */
static gchar *
with_id3(
	Fixture     *fx,
	const gchar *path,
	const gchar *to,
	GByteArray  *frames
){
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) file = NULL;
	g_autofree gchar *data = NULL;
	gchar *out = g_build_filename(fx->dir, to, NULL);
	gsize n = 0;
	gsize skip = 0;

	g_assert_true(g_file_get_contents(path, &data, &n, &error));
	g_assert_no_error(error);
	if (n >= 10 && memcmp(data, "ID3", 3) == 0)
		skip = 10 + (((gsize)data[6] & 0x7f) << 21 | ((gsize)data[7] & 0x7f) << 14 | ((gsize)data[8] & 0x7f) << 7 |
			((gsize)data[9] & 0x7f));
	g_assert_cmpuint(skip, <, n);
	file = mp3_of(3, 0, frames);
	/* (mp3_of()'s frame of silence is left out.) */
	g_byte_array_set_size(file, file->len - 8);
	g_byte_array_append(file, (const guint8 *)data + skip, (guint)(n - skip));
	g_assert_true(g_file_set_contents(out, (const gchar *)file->data, file->len, &error));
	g_assert_no_error(error);
	return out;
}

/*
 * Spec (music): Tags the write would lose.  An MP3 with a comment (COMM,
 * which ffmpeg turns into a TXXX frame), or with a TXXX frame named
 * "comment" (which ffmpeg would write as a COMM frame), is filed as it
 * came, the reason naming the frame; one with a tempo (TBPM, which ffmpeg
 * keeps) is written, the tempo kept.
 */
static void
test_tags_lost(Fixture *fx, gconstpointer data)
{
	static const gchar *const comment[] = { "-metadata", "comment=A note of the uploader", NULL };
	static const gchar *const tempo[] = { "-metadata", "TBPM=120", NULL };
	g_autofree gchar *made = NULL;
	g_autofree gchar *with_comment = NULL;
	g_autofree gchar *with_comm = NULL;
	g_autofree gchar *with_tempo = NULL;
	g_autofree gchar *out = NULL;
	g_autofree gchar *bpm = NULL;
	g_autofree gchar *why = NULL;
	AxisMusicTagFields f;

	(void)data;
	if (!tools(fx))
		return;
	if (!has_encoder(fx, "libmp3lame")) {
		g_test_skip("this ffmpeg has no MP3 encoder");
		return;
	}
	made = make_track(fx, "mp3", "mp3");
	with_comment = remux(fx, made, "comment.mp3", FALSE, comment);
	with_tempo = remux(fx, made, "tempo.mp3", FALSE, tempo);
	{
		g_autoptr(GByteArray) frames = g_byte_array_new();
		static const guint8 comm[] = { 0, 'e', 'n', 'g', 0, 'A', ' ', 'n', 'o', 't', 'e' };

		TEXT(frames, 3, "TIT2", "Old Title");
		frame(frames, 3, "COMM", comm, sizeof(comm), 0);
		with_comm = with_id3(fx, made, "comm.mp3", frames);
	}
	fields_fill(&f);
	g_assert_false(write_tags(fx, with_comm, "comm-out.mp3", &f, &why));
	g_assert_nonnull(strstr(why, "frame COMM"));
	g_clear_pointer(&why, g_free);
	g_assert_false(write_tags(fx, with_comment, "comment-out.mp3", &f, &why));
	g_assert_nonnull(strstr(why, "TXXX named comment"));
	g_clear_pointer(&why, g_free);
	g_assert_true(write_tags(fx, with_tempo, "tempo-out.mp3", &f, &why));
	out = g_build_filename(fx->dir, "tempo-out.mp3", NULL);
	bpm = mp3_tag(out, "TBPM");
	g_assert_cmpstr(bpm, ==, "120");
	axis_music_tag_fields_clear(&f);
}

/*
 * An MP3 of a constant bit rate without a Xing frame, ending with an
 * ID3v1 tag (ffprobe estimates its length from its size): written with an
 * ID3v1 tag too, so that the two lengths agree and the song is not
 * refused for a length that only the estimate changed.
 */
static void
test_mp3_id3v1(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;
	g_autofree gchar *out = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *tail = NULL;
	gsize n = 0;
	AxisMusicTagFields f;

	(void)data;
	if (!tools(fx))
		return;
	if (!has_encoder(fx, "libmp3lame")) {
		g_test_skip("this ffmpeg has no MP3 encoder");
		return;
	}
	path = g_build_filename(fx->dir, "cbr-v1.mp3", NULL);
	{
		const gchar *argv[] = { fx->ffmpeg, "-v", "error", "-y", "-f", "lavfi", "-i",
			"sine=frequency=440:duration=3:sample_rate=44100", "-c:a", "libmp3lame", "-b:a", "128k",
			"-write_xing", "0", "-write_id3v1", "1", "-id3v2_version", "3", "-metadata", "title=Old Title", path,
			NULL };

		g_free(spawn(argv));
	}
	fields_fill(&f);
	g_assert_true(write_tags(fx, path, "cbr-v1-out.mp3", &f, &why));
	axis_music_tag_fields_clear(&f);
	out = g_build_filename(fx->dir, "cbr-v1-out.mp3", NULL);
	before = audio_hash(path);
	after = audio_hash(out);
	g_assert_cmpstr(before, ==, after);
	g_assert_true(g_file_get_contents(out, &tail, &n, NULL));
	g_assert_cmpuint(n, >, 128);
	g_assert_cmpint(memcmp(tail + n - 128, "TAG", 3), ==, 0);
}

/*
 * Spec (music): MP3 padding.  A stand-in ffmpeg that writes the file and
 * then adds 100 samples to the padding in its LAME frame (2.3 ms, within
 * the slack of the length compared, and a length that an older ffprobe
 * does not change at all): the gapless information Axis reads itself
 * differs, so the file is refused, with any ffmpeg.
 */
static void
test_mp3_padding(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *python = g_find_program_in_path("python3");
	g_autofree gchar *body = NULL;
	g_autofree gchar *script = NULL;
	g_autofree gchar *made = NULL;
	g_autofree gchar *why = NULL;
	const gchar *argv[2] = { NULL, NULL };
	AxisMusicTagFields f;

	(void)data;
	if (!tools(fx))
		return;
	if (python == NULL || !has_encoder(fx, "libmp3lame")) {
		g_test_skip("python3 and an MP3 encoder are needed");
		return;
	}
	body = g_strdup_printf("write=no\nfor a; do [ \"$a\" = -metadata ] && write=yes; done\n"
		"'%s' \"$@\" || exit $?\n"
		"[ $write = yes ] || exit 0\n"
		"exec '%s' -I -c '\n"
		"import os\n"
		"d = bytearray(os.pread(4, 1 << 20, 0))\n"
		"i = 10 + ((d[6] << 21) | (d[7] << 14) | (d[8] << 7) | d[9]) if d[:3] == b\"ID3\" else 0\n"
		"while not (d[i] == 0xff and (d[i + 1] & 0xe0) == 0xe0): i += 1\n"
		"mono = (d[i + 3] >> 6) == 3\n"
		"v1 = ((d[i + 1] >> 3) & 3) == 3\n"
		"x = i + 4 + ((17 if mono else 32) if v1 else (9 if mono else 17))\n"
		"fl = int.from_bytes(d[x + 4:x + 8], \"big\")\n"
		"p = x + 8 + (4 if fl & 1 else 0) + (4 if fl & 2 else 0) + (100 if fl & 4 else 0) + (4 if fl & 8 else 0)\n"
		"pad = (((d[p + 22] & 15) << 8) | d[p + 23]) + 100\n"
		"os.pwrite(4, bytes([(d[p + 22] & 0xf0) | (pad >> 8), pad & 0xff]), p + 22)\n"
		"'\n", fx->ffmpeg, python);
	script = stand_in(fx, "ffmpeg-pads", body);
	/* (At 44.1 kHz, where 100 samples are 2.3 ms.) */
	made = g_build_filename(fx->dir, "lame-44k.mp3", NULL);
	{
		const gchar *make[] = { fx->ffmpeg, "-v", "error", "-y", "-f", "lavfi", "-i",
			"sine=frequency=440:duration=3:sample_rate=44100", "-c:a", "libmp3lame", "-q:a", "4", "-id3v2_version",
			"3", "-metadata", "title=Old Title", made, NULL };

		g_free(spawn(make));
	}
	argv[0] = script;
	fx->tools.ffmpeg = argv;
	fields_fill(&f);
	g_assert_false(write_tags(fx, made, "padded.mp3", &f, &why));
	g_assert_nonnull(strstr(why, "gapless"));
	axis_music_tag_fields_clear(&f);
}

static gboolean
cancel_later(gpointer data)
{
	g_cancellable_cancel(data);
	return G_SOURCE_REMOVE;
}

static gpointer
cancel_thread(gpointer data)
{
	g_usleep(300 * 1000);
	cancel_later(data);
	return NULL;
}

/*
 * Spec (music): Axis stops while a song is written.  An ffmpeg that would
 * take 30 seconds is stopped as soon as the writer's cancellable is
 * cancelled (Axis shutting down), long before its time limit.
 */
static void
test_cancelled(Fixture *fx, gconstpointer data)
{
	g_autoptr(GCancellable) cancellable = g_cancellable_new();
	g_autofree gchar *body = NULL;
	g_autofree gchar *script = NULL;
	g_autofree gchar *source = NULL;
	g_autofree gchar *why = NULL;
	const gchar *argv[2] = { NULL, NULL };
	AxisMusicTagFields f;
	GThread *thread;
	gint64 start;

	(void)data;
	if (!tools(fx))
		return;
	body = g_strdup_printf("for a; do [ \"$a\" = -metadata ] && exec sleep 30; done\nexec '%s' \"$@\"\n", fx->ffmpeg);
	script = stand_in(fx, "ffmpeg-sleeps", body);
	source = make_track(fx, "flac", "flac");
	argv[0] = script;
	fx->tools.ffmpeg = argv;
	fx->tools.timeout_ms = 60000;
	fx->tools.cancellable = cancellable;
	fields_fill(&f);
	start = g_get_monotonic_time();
	thread = g_thread_new("cancel", cancel_thread, cancellable);
	g_assert_false(write_tags(fx, source, "stopped.flac", &f, &why));
	g_thread_join(thread);
	g_assert_cmpint(g_get_monotonic_time() - start, <, 10 * G_USEC_PER_SEC);
	g_assert_nonnull(strstr(why, "writing the tags"));
	axis_music_tag_fields_clear(&f);
}

int
main(int argc, char *argv[])
{
	g_test_init(&argc, &argv, NULL);
	enforced = axis_test_sandbox_enforce();

	g_test_add_func("/music-tag/values/clean", test_clean);
	g_test_add_func("/music-tag/values/validators", test_validators);
	g_test_add_func("/music-tag/values/pairs", test_pairs);
	g_test_add_func("/music-tag/args/hostile", test_args_hostile);
	g_test_add_func("/music-tag/args/fixed", test_args_fixed);
	g_test_add_func("/music-tag/read/answer", test_read);
	g_test_add_func("/music-tag/read/hostile", test_read_hostile);
	g_test_add_func("/music-tag/read/compare", test_compare);
	g_test_add_func("/music-tag/survey/id3", test_survey_id3);
	g_test_add_func("/music-tag/survey/values", test_survey_values);
	g_test_add_func("/music-tag/survey/forms", test_survey_forms);
	g_test_add_func("/music-tag/survey/vorbis", test_survey_vorbis);
	g_test_add_func("/music-tag/survey/gapless", test_survey_gapless);
	g_test_add_func("/music-tag/survey/hostile", test_survey_hostile);
	g_test_add("/music-tag/write/each-format", Fixture, NULL, fixture_setup, test_each_format, fixture_teardown);
	g_test_add("/music-tag/write/mp3-gapless", Fixture, NULL, fixture_setup, test_mp3_gapless, fixture_teardown);
	g_test_add("/music-tag/write/refused", Fixture, NULL, fixture_setup, test_refused, fixture_teardown);
	g_test_add("/music-tag/write/audio-changed", Fixture, NULL, fixture_setup, test_audio_changed,
		fixture_teardown);
	g_test_add("/music-tag/hostile/limits", Fixture, NULL, fixture_setup, test_limits, fixture_teardown);
	g_test_add("/music-tag/sandbox/allowed", Fixture, NULL, fixture_setup, test_sandbox_allowed, fixture_teardown);
	g_test_add("/music-tag/write/proof-read-only", Fixture, NULL, fixture_setup, test_proof_read_only,
		fixture_teardown);
	g_test_add("/music-tag/write/tags-lost", Fixture, NULL, fixture_setup, test_tags_lost, fixture_teardown);
	g_test_add("/music-tag/write/mp3-id3v1", Fixture, NULL, fixture_setup, test_mp3_id3v1, fixture_teardown);
	g_test_add("/music-tag/write/mp3-padding", Fixture, NULL, fixture_setup, test_mp3_padding, fixture_teardown);
	g_test_add("/music-tag/write/cancelled", Fixture, NULL, fixture_setup, test_cancelled, fixture_teardown);
	return g_test_run();
}
