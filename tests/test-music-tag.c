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
			argv = axis_music_tag_write_argv(ffmpeg, kinds[k], TRUE, pairs);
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
	g_auto(GStrv) mp3 = axis_music_tag_write_argv(ffmpeg, AXIS_MUSIC_TAG_MP3, TRUE, NULL);
	g_auto(GStrv) ogg = axis_music_tag_write_argv(ffmpeg, AXIS_MUSIC_TAG_OGG, FALSE, NULL);
	g_auto(GStrv) probe = axis_music_tag_probe_argv(ffprobe);
	g_auto(GStrv) hash = axis_music_tag_hash_argv(ffmpeg, TRUE);
	g_autofree gchar *mp3_line = g_strjoinv(" ", mp3);
	g_autofree gchar *ogg_line = g_strjoinv(" ", ogg);
	g_autofree gchar *probe_line = g_strjoinv(" ", probe);
	g_autofree gchar *hash_line = g_strjoinv(" ", hash);

	g_assert_cmpstr(mp3_line, ==, "/opt/made-up/ffmpeg -nostdin -hide_banner -v error -nostats -protocol_whitelist fd"
		" -format_whitelist mp3,flac,ogg,mov -fd 3 -i fd: -map 0 -c copy -map_metadata 0 -map_chapters 0"
		" -id3v2_version 3 -write_id3v1 0 -write_xing 0 -f mp3 -protocol_whitelist fd -fd 4 fd:");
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
	gboolean ok;

	g_assert_cmpint(in_fd, >=, 0);
	g_assert_cmpint(out_fd, >=, 0);
	ok = axis_music_tag_write(&fx->tools, fields, in_fd, out_fd, why);
	close(in_fd);
	close(out_fd);
	if (!ok)
		g_test_message("%s not written: %s", source, *why);
	return ok;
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
		gboolean     picture;
		gboolean     ids;
		const gchar *date;
	} cases[] = {
		{ "mp3", "mp3", TRUE, TRUE, "2019" },
		{ "flac", "flac", TRUE, TRUE, "2019-03" },
		{ "ogg", "ogg", FALSE, TRUE, "2019-03" },
		{ "opus", "opus", FALSE, TRUE, "2019-03" },
		{ "m4a", "m4a", TRUE, FALSE, "2019-03" },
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
	g_test_add("/music-tag/write/each-format", Fixture, NULL, fixture_setup, test_each_format, fixture_teardown);
	g_test_add("/music-tag/write/mp3-gapless", Fixture, NULL, fixture_setup, test_mp3_gapless, fixture_teardown);
	g_test_add("/music-tag/write/refused", Fixture, NULL, fixture_setup, test_refused, fixture_teardown);
	g_test_add("/music-tag/write/audio-changed", Fixture, NULL, fixture_setup, test_audio_changed,
		fixture_teardown);
	g_test_add("/music-tag/hostile/limits", Fixture, NULL, fixture_setup, test_limits, fixture_teardown);
	g_test_add("/music-tag/sandbox/allowed", Fixture, NULL, fixture_setup, test_sandbox_allowed, fixture_teardown);
	return g_test_run();
}
