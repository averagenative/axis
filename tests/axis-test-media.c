/*
 * axis-test-media.c - test support: small media files made with ffmpeg
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "axis-test-media.h"

#include <stdlib.h>
#include <string.h>

#include "axis-test-storage.h"

static gchar *cache_dir;
static gint state;	/* 0 not tried, 1 ready, -1 unavailable */

static const struct
{
	const gchar *name;
	const gchar *args;
} clips[] = {
	{ "cover.png", "-f lavfi -i testsrc2=size=64x64:rate=1 -frames:v 1" },
	{ "sdr.mkv", "-f lavfi -i testsrc2=size=160x120:rate=24:duration=1 -f lavfi -i sine=frequency=440:duration=1"
	              " -c:v libx264 -pix_fmt yuv420p -c:a aac -b:a 48k" },
	{ "multi.mkv", "-f lavfi -i testsrc2=size=160x120:rate=24:duration=1 -f lavfi -i sine=frequency=440:duration=1"
	               " -f lavfi -i sine=frequency=880:duration=1 -i @CACHE@/en.srt -i @CACHE@/fr.srt"
	               " -map 0 -map 1 -map 2 -map 3 -map 4 -c:v libx264 -pix_fmt yuv420p -c:a aac -b:a 48k -c:s srt"
	               " -metadata:s:a:0 language=eng -metadata:s:a:1 language=fra"
	               " -metadata:s:s:0 language=eng -metadata:s:s:1 language=fra" },
	{ "hdr10.mkv", "-f lavfi -i testsrc2=size=320x240:rate=24:duration=1 -vf format=yuv420p10le -c:v libx265"
	               " -x265-params 'colorprim=bt2020:transfer=smpte2084:colormatrix=bt2020nc:"
	               "master-display=G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(10000000,1):"
	               "max-cll=1000,400:hdr10=1:repeat-headers=1:log-level=error'" },
	{ "pq-bare.mkv", "-f lavfi -i testsrc2=size=320x240:rate=24:duration=1 -vf format=yuv420p10le -c:v libx265"
	                 " -x265-params 'colorprim=bt2020:transfer=smpte2084:colormatrix=bt2020nc:"
	                 "repeat-headers=1:log-level=error'" },
	{ "unsig10.mkv", "-f lavfi -i testsrc2=size=320x240:rate=24:duration=1 -vf format=yuv420p10le -c:v libx265"
	                 " -x265-params log-level=error" },
	{ "tone1.flac", "-f lavfi -i sine=frequency=440:duration=1 -i @CACHE@/cover.png -map 0 -map 1 -c:a flac"
	                " -c:v copy -disposition:v attached_pic -metadata title='Track One' -metadata artist='The Band'"
	                " -metadata album='The Album' -metadata track=1/2 -metadata disc=1/1"
	                " -metadata 'REPLAYGAIN_TRACK_GAIN=-6.5 dB'" },
	{ "tone2.flac", "-f lavfi -i sine=frequency=550:duration=1 -c:a flac -metadata title='Track Two'"
	                " -metadata artist='The Band' -metadata album='The Album' -metadata track=2/2" },
	{ "tone.mp3", "-f lavfi -i sine=frequency=660:duration=1 -c:a libmp3lame -b:a 128k -metadata title=Song" },
	{ "short.mp4", "-f lavfi -i testsrc2=size=160x120:rate=24:duration=1 -c:v libx264 -pix_fmt yuv420p" },
	{ "other.ts", "-f lavfi -i sine=frequency=1234:duration=1 -ar 12000 -c:a aac" },
	/* Without a tag of their own, for axis_test_media_write_id3v2(). */
	{ "bare320.mp3", "-f lavfi -i sine=frequency=330:duration=3 -ac 2 -c:a libmp3lame -b:a 320k -id3v2_version 0" },
	{ "bare192.mp3", "-f lavfi -i sine=frequency=440:duration=3 -c:a libmp3lame -b:a 192k -id3v2_version 0" },
	{ "tone.aac", "-f lavfi -i sine=frequency=440:duration=1 -c:a aac -b:a 64k" }
};

static void
cleanup(void)
{
	if (cache_dir != NULL)
		axis_test_storage_dir_free(cache_dir);
	cache_dir = NULL;
}

static void
make_clip(
	const gchar *name,
	const gchar *args
){
	g_autofree gchar *expanded = NULL;
	g_autofree gchar *out = g_build_filename(cache_dir, name, NULL);
	g_autofree gchar *command = NULL;
	g_autofree gchar *standard_error = NULL;
	g_auto(GStrv) parts = g_strsplit(args, "@CACHE@", -1);
	g_auto(GStrv) argv = NULL;
	g_autoptr(GError) error = NULL;
	gint status = 0;

	expanded = g_strjoinv(cache_dir, parts);
	command = g_strdup_printf("ffmpeg -v error -y %s %s", expanded, out);
	g_assert_true(g_shell_parse_argv(command, NULL, &argv, &error));
	g_assert_true(g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL, NULL, NULL,
		NULL, &standard_error, &status, &error));
	if (!g_spawn_check_wait_status(status, NULL))
		g_error("ffmpeg could not make %s: %s", name, standard_error != NULL ? standard_error : "?");
}

gboolean
axis_test_media_available(void)
{
	g_autofree gchar *ffmpeg = NULL;
	g_autofree gchar *ffprobe = NULL;
	g_autofree gchar *en = NULL;
	g_autofree gchar *fr = NULL;
	guint i;

	if (state != 0)
		return state > 0;
	ffmpeg = g_find_program_in_path("ffmpeg");
	ffprobe = g_find_program_in_path("ffprobe");
	if (ffmpeg == NULL || ffprobe == NULL) {
		state = -1;
		return FALSE;
	}

	cache_dir = axis_test_storage_dir_new();
	atexit(cleanup);
	en = g_build_filename(cache_dir, "en.srt", NULL);
	fr = g_build_filename(cache_dir, "fr.srt", NULL);
	axis_test_storage_write(en, "1\n00:00:00,000 --> 00:00:01,000\nHello\n");
	axis_test_storage_write(fr, "1\n00:00:00,000 --> 00:00:01,000\nBonjour\n");
	for (i = 0; i < G_N_ELEMENTS(clips); i++)
		make_clip(clips[i].name, clips[i].args);
	state = 1;
	return TRUE;
}

gchar *
axis_test_media_path(const gchar *name)
{
	g_return_val_if_fail(cache_dir != NULL, NULL);

	return g_build_filename(cache_dir, name, NULL);
}

gboolean
axis_test_media_damage(
	const gchar *path,
	const gchar *stream,
	guint        first,
	guint        count,
	guint        seed
){
	const gchar *argv[] = {
		"ffprobe", "-v", "error", "-select_streams", stream, "-show_entries", "packet=size,pos", "-of", "csv=p=0", path,
		NULL
	};
	g_autofree gchar *standard_output = NULL;
	g_autofree gchar *data = NULL;
	g_auto(GStrv) lines = NULL;
	gsize length = 0;
	gint status = 0;
	guint damaged = 0;
	guint n = 0;
	guint i;

	g_return_val_if_fail(path != NULL && stream != NULL, FALSE);

	if (!g_spawn_sync(NULL, (gchar **)argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL,
	                  &standard_output, NULL, &status, NULL) || !g_spawn_check_wait_status(status, NULL))
		return FALSE;
	if (!g_file_get_contents(path, &data, &length, NULL))
		return FALSE;
	lines = g_strsplit(standard_output, "\n", -1);
	for (i = 0; lines[i] != NULL; i++) {
		guint64 size;
		guint64 pos;
		gchar *end = NULL;
		guint64 k;

		/* "size,pos", sometimes with a comma after. */
		if (lines[i][0] == '\0')
			continue;
		size = g_ascii_strtoull(lines[i], &end, 10);
		if (end == lines[i] || *end != ',')
			return FALSE;
		pos = g_ascii_strtoull(end + 1, NULL, 10);
		if (n++ < first || damaged >= count)
			continue;
		/* The packet's inside: its first and last bytes kept, so that
		 * the container still reads it as a packet of its size. */
		if (size <= 40 || pos + size > length)
			return FALSE;
		for (k = pos + 20; k < pos + size - 20; k++)
			data[k] = (gchar)((k * 37 + 11 + seed * 101) & 0xff);
		damaged++;
	}
	if (damaged < count)
		return FALSE;
	return g_file_set_contents(path, data, (gssize)length, NULL);
}

/* An ID3v2.3 frame: its name, its size (not syncsafe in 2.3), no flags. */
static void
id3v23_frame(
	GByteArray   *tag,
	const gchar  *name,
	const guint8 *body,
	gsize         length
){
	guint8 head[10];

	memcpy(head, name, 4);
	head[4] = (guint8)(length >> 24);
	head[5] = (guint8)(length >> 16);
	head[6] = (guint8)(length >> 8);
	head[7] = (guint8)length;
	head[8] = 0;
	head[9] = 0;
	g_byte_array_append(tag, head, sizeof(head));
	g_byte_array_append(tag, body, (guint)length);
}

void
axis_test_media_write_id3v2(
	const gchar  *out,
	gsize         tag_length,
	const guint8 *audio,
	gsize         audio_length
){
	static const guint8 title[] = "\0Made-Up Song";
	static const guint8 picture_head[] = "\0image/png\0\3";
	/* Encoding, MIME type, file name, description. */
	static const guint8 object_head[] = "\0application/octet-stream\0booklet.bin\0Booklet";
	g_autoptr(GByteArray) tag = g_byte_array_new();
	g_autoptr(GByteArray) body = g_byte_array_new();
	g_autoptr(GRand) rand = g_rand_new_with_seed(20261226);
	g_autofree gchar *png_path = axis_test_media_path("cover.png");
	g_autofree gchar *png = NULL;
	gsize png_length = 0;
	gsize size;
	gsize room;
	gsize i;

	g_assert_cmpuint(tag_length, >=, 1024);
	g_assert_cmpuint(tag_length - 10, <, (gsize)1 << 28);
	g_assert_true(g_file_get_contents(png_path, &png, &png_length, NULL));

	id3v23_frame(body, "TIT2", title, sizeof(title) - 1);
	/* The front cover: no description, ended by its NUL. */
	{
		g_autoptr(GByteArray) apic = g_byte_array_new();
		static const guint8 nul = 0;

		g_byte_array_append(apic, picture_head, sizeof(picture_head) - 1);
		g_byte_array_append(apic, &nul, 1);
		g_byte_array_append(apic, (const guint8 *)png, (guint)png_length);
		id3v23_frame(body, "APIC", apic->data, apic->len);
	}
	/* The rest, but for 64 bytes of padding: the bulk of a large cover
	 * picture, bytes that look like nothing in particular, as an
	 * encapsulated object, of which ffmpeg reports nothing.  (A private
	 * frame (PRIV) would not do: ffprobe prints its bytes as text, four
	 * characters each, past the probe's cap on its output.) */
	g_assert_cmpuint(tag_length - 10, >, body->len + 10 + sizeof(object_head) + 64);
	room = tag_length - 10 - body->len - 10 - sizeof(object_head) - 64;
	{
		g_autoptr(GByteArray) object = g_byte_array_sized_new((guint)(sizeof(object_head) + room));

		g_byte_array_append(object, object_head, sizeof(object_head));
		for (i = 0; i < room; i++) {
			guint8 byte = (guint8)g_rand_int_range(rand, 0, 256);

			g_byte_array_append(object, &byte, 1);
		}
		id3v23_frame(body, "GEOB", object->data, object->len);
	}
	while (body->len < tag_length - 10) {
		static const guint8 zero = 0;

		g_byte_array_append(body, &zero, 1);
	}

	size = body->len;
	g_byte_array_append(tag, (const guint8 *)"ID3\3\0\0", 6);
	{
		guint8 syncsafe[4];

		syncsafe[0] = (guint8)((size >> 21) & 0x7f);
		syncsafe[1] = (guint8)((size >> 14) & 0x7f);
		syncsafe[2] = (guint8)((size >> 7) & 0x7f);
		syncsafe[3] = (guint8)(size & 0x7f);
		g_byte_array_append(tag, syncsafe, 4);
	}
	g_byte_array_append(tag, body->data, body->len);
	g_assert_cmpuint(tag->len, ==, tag_length);
	g_byte_array_append(tag, audio, (guint)audio_length);
	g_assert_true(g_file_set_contents(out, (const gchar *)tag->data, (gssize)tag->len, NULL));
}

void
axis_test_media_plant_h263(
	guint8 *mp3,
	gsize   length
){
	gsize at = 400;
	guint k;

	g_assert_cmpuint(length, >, 2088);
	/* MPEG-1 Layer III at 320 kbit/s: a first frame of 1044 bytes. */
	g_assert_cmphex(mp3[0], ==, 0xff);
	g_assert_cmphex(mp3[1] & 0xfe, ==, 0xfa);
	g_assert_cmphex(mp3[2] & 0xf0, ==, 0xe0);
	for (k = 1; k <= 40; k++, at += 8) {
		gsize i;

		for (i = 0; i < 8; i++)
			g_assert_cmphex(mp3[at + i], ==, 0);
		/* 22 bits of start code, the picture's number k, the marker
		 * bits, source format 2. */
		mp3[at + 2] = 0x80;
		mp3[at + 3] = (guint8)((k << 2) | 0x02);
		mp3[at + 4] = 0x08;
	}
	g_assert_cmpuint(at, <, 1044);
}
