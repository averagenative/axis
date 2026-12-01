/*
 * test-web-preview-unit.c - what playing a file reads: the Range header,
 * If-Range, the text of a link for a media player, the content type of a
 * container, and what a browser probably plays
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios of file-preview (the parts with no server):
 *   One range / A suffix / Beyond the end / An empty file / Several ranges /
 *   Not a range / A number too large; If-Range; the link's text; the
 *   container's type; what is said of a file a browser cannot play.
 */

#include <glib.h>
#include <string.h>

#include "web/axis-web-preview-parse.h"

/* ── Range ──────────────────────────────────────────────────────── */

typedef struct
{
	const gchar      *header;
	guint64           size;
	AxisPreviewRange  expected;
	guint64           first;
	guint64           last;
} RangeCase;

static const RangeCase range_cases[] = {
	/* No header, or one that is not read: the whole file. */
	{ NULL, 100, AXIS_PREVIEW_RANGE_WHOLE, 0, 0 },
	{ "", 100, AXIS_PREVIEW_RANGE_WHOLE, 0, 0 },
	{ "bytes=", 100, AXIS_PREVIEW_RANGE_WHOLE, 0, 0 },
	{ "bytes=,", 100, AXIS_PREVIEW_RANGE_WHOLE, 0, 0 },
	{ "items=0-10", 100, AXIS_PREVIEW_RANGE_WHOLE, 0, 0 },
	{ "bytes 0-10", 100, AXIS_PREVIEW_RANGE_WHOLE, 0, 0 },
	{ "bytes = 0-10", 100, AXIS_PREVIEW_RANGE_WHOLE, 0, 0 },
	{ "bytes=10", 100, AXIS_PREVIEW_RANGE_WHOLE, 0, 0 },
	{ "bytes=-", 100, AXIS_PREVIEW_RANGE_WHOLE, 0, 0 },
	{ "bytes=a-10", 100, AXIS_PREVIEW_RANGE_WHOLE, 0, 0 },
	{ "bytes=0-1x", 100, AXIS_PREVIEW_RANGE_WHOLE, 0, 0 },
	{ "bytes=0--1", 100, AXIS_PREVIEW_RANGE_WHOLE, 0, 0 },
	{ "bytes=+1-2", 100, AXIS_PREVIEW_RANGE_WHOLE, 0, 0 },
	{ "bytes=0x10-20", 100, AXIS_PREVIEW_RANGE_WHOLE, 0, 0 },
	{ "bytes=1-2;x", 100, AXIS_PREVIEW_RANGE_WHOLE, 0, 0 },
	/* A last position before the first is not a range. */
	{ "bytes=20-10", 100, AXIS_PREVIEW_RANGE_WHOLE, 0, 0 },
	/* Several ranges: the whole file, never a multipart body. */
	{ "bytes=0-10,20-30", 100, AXIS_PREVIEW_RANGE_WHOLE, 0, 0 },
	{ "bytes=0-10, -5", 100, AXIS_PREVIEW_RANGE_WHOLE, 0, 0 },
	{ "bytes=500-600,700-800", 100, AXIS_PREVIEW_RANGE_WHOLE, 0, 0 },
	/* One range. */
	{ "bytes=0-10", 100, AXIS_PREVIEW_RANGE_PART, 0, 10 },
	{ "bytes=0-0", 100, AXIS_PREVIEW_RANGE_PART, 0, 0 },
	{ "bytes=99-99", 100, AXIS_PREVIEW_RANGE_PART, 99, 99 },
	{ "bytes=10-", 100, AXIS_PREVIEW_RANGE_PART, 10, 99 },
	{ "bytes=0-", 100, AXIS_PREVIEW_RANGE_PART, 0, 99 },
	{ "BYTES=5-6", 100, AXIS_PREVIEW_RANGE_PART, 5, 6 },
	{ "Bytes=5-6", 100, AXIS_PREVIEW_RANGE_PART, 5, 6 },
	{ "  bytes=5-6  ", 100, AXIS_PREVIEW_RANGE_PART, 5, 6 },
	{ "bytes= 5-6 ", 100, AXIS_PREVIEW_RANGE_PART, 5, 6 },
	{ "bytes=\t5-6", 100, AXIS_PREVIEW_RANGE_PART, 5, 6 },
	/* Empty elements of the list are ignored. */
	{ "bytes=,5-6", 100, AXIS_PREVIEW_RANGE_PART, 5, 6 },
	{ "bytes=5-6,", 100, AXIS_PREVIEW_RANGE_PART, 5, 6 },
	{ "bytes=5-6, ,", 100, AXIS_PREVIEW_RANGE_PART, 5, 6 },
	/* The last position beyond the end reaches the end. */
	{ "bytes=90-200", 100, AXIS_PREVIEW_RANGE_PART, 90, 99 },
	{ "bytes=0-99", 100, AXIS_PREVIEW_RANGE_PART, 0, 99 },
	{ "bytes=0-100", 100, AXIS_PREVIEW_RANGE_PART, 0, 99 },
	/* Suffixes: the last n bytes; longer than the file is the whole file. */
	{ "bytes=-10", 100, AXIS_PREVIEW_RANGE_PART, 90, 99 },
	{ "bytes=-1", 100, AXIS_PREVIEW_RANGE_PART, 99, 99 },
	{ "bytes=-100", 100, AXIS_PREVIEW_RANGE_PART, 0, 99 },
	{ "bytes=-500", 100, AXIS_PREVIEW_RANGE_PART, 0, 99 },
	{ "bytes=-5", 1, AXIS_PREVIEW_RANGE_PART, 0, 0 },
	/* No byte of it in the file. */
	{ "bytes=100-", 100, AXIS_PREVIEW_RANGE_UNSATISFIABLE, 0, 0 },
	{ "bytes=100-200", 100, AXIS_PREVIEW_RANGE_UNSATISFIABLE, 0, 0 },
	{ "bytes=500-", 100, AXIS_PREVIEW_RANGE_UNSATISFIABLE, 0, 0 },
	{ "bytes=-0", 100, AXIS_PREVIEW_RANGE_UNSATISFIABLE, 0, 0 },
	/* An empty file has no byte to send. */
	{ "bytes=0-", 0, AXIS_PREVIEW_RANGE_UNSATISFIABLE, 0, 0 },
	{ "bytes=0-0", 0, AXIS_PREVIEW_RANGE_UNSATISFIABLE, 0, 0 },
	{ "bytes=-1", 0, AXIS_PREVIEW_RANGE_UNSATISFIABLE, 0, 0 },
	{ NULL, 0, AXIS_PREVIEW_RANGE_WHOLE, 0, 0 },
	/* Numbers beyond 64 bits: beyond the end of any file. */
	{ "bytes=99999999999999999999-", 100, AXIS_PREVIEW_RANGE_UNSATISFIABLE, 0, 0 },
	{ "bytes=18446744073709551615-", 100, AXIS_PREVIEW_RANGE_UNSATISFIABLE, 0, 0 },
	{ "bytes=18446744073709551616-18446744073709551617", 100, AXIS_PREVIEW_RANGE_UNSATISFIABLE, 0, 0 },
	{ "bytes=0-99999999999999999999999999", 100, AXIS_PREVIEW_RANGE_PART, 0, 99 },
	{ "bytes=-99999999999999999999999999", 100, AXIS_PREVIEW_RANGE_PART, 0, 99 },
	{ "bytes=-18446744073709551615", 100, AXIS_PREVIEW_RANGE_PART, 0, 99 },
	/* A very large file. */
	{ "bytes=9223372036854775806-", G_GUINT64_CONSTANT(9223372036854775807), AXIS_PREVIEW_RANGE_PART,
	  G_GUINT64_CONSTANT(9223372036854775806), G_GUINT64_CONSTANT(9223372036854775806) },
	{ "bytes=-2", G_GUINT64_CONSTANT(9223372036854775807), AXIS_PREVIEW_RANGE_PART,
	  G_GUINT64_CONSTANT(9223372036854775805), G_GUINT64_CONSTANT(9223372036854775806) },
};

static void
test_range(void)
{
	guint i;

	for (i = 0; i < G_N_ELEMENTS(range_cases); i++) {
		const RangeCase *c = &range_cases[i];
		guint64 first = 7;
		guint64 last = 7;
		AxisPreviewRange got = axis_preview_range_parse(c->header, c->size, &first, &last);

		if (got != c->expected || first != c->first || last != c->last)
			g_error("Range '%s' of %" G_GUINT64_FORMAT " bytes: expected %d %" G_GUINT64_FORMAT "-%" G_GUINT64_FORMAT
				", got %d %" G_GUINT64_FORMAT "-%" G_GUINT64_FORMAT, c->header != NULL ? c->header : "(none)",
				c->size, c->expected, c->first, c->last, got, first, last);
	}
}

/* A header longer than the limit is not read; one at it is. */
static void
test_range_long_header(void)
{
	GString *header = g_string_new("bytes=");
	guint64 first = 0;
	guint64 last = 0;

	while (header->len < AXIS_PREVIEW_RANGE_HEADER_MAX - 3)
		g_string_append_c(header, ' ');
	g_string_append(header, "1-2");
	g_assert_cmpuint(header->len, ==, AXIS_PREVIEW_RANGE_HEADER_MAX);
	g_assert_cmpint(axis_preview_range_parse(header->str, 100, &first, &last), ==, AXIS_PREVIEW_RANGE_PART);
	g_assert_cmpuint(first, ==, 1);
	g_assert_cmpuint(last, ==, 2);
	g_string_insert_c(header, 6, ' ');
	g_assert_cmpint(axis_preview_range_parse(header->str, 100, &first, &last), ==, AXIS_PREVIEW_RANGE_WHOLE);
	g_string_free(header, TRUE);
}

/* ── If-Range ───────────────────────────────────────────────────── */

static void
test_if_range(void)
{
	const gchar *etag = "\"1f-64-5f-0\"";
	const gchar *date = "Sat, 28 Nov 2026 10:00:00 GMT";

	g_assert_true(axis_preview_if_range_holds(NULL, etag));
	g_assert_true(axis_preview_if_range_holds(etag, etag));
	g_assert_true(axis_preview_if_range_holds(" \"1f-64-5f-0\" ", etag));
	/* Another file, or one changed since. */
	g_assert_false(axis_preview_if_range_holds("\"1f-64-60-0\"", etag));
	/* A date never holds, the file's own included: a replacement is given
	 * the original's modification time. */
	g_assert_false(axis_preview_if_range_holds(date, etag));
	g_assert_false(axis_preview_if_range_holds("Sat, 28 Nov 2026 10:00:01 GMT", etag));
	/* A weak tag never matches for If-Range. */
	g_assert_false(axis_preview_if_range_holds("W/\"1f-64-5f-0\"", etag));
	g_assert_false(axis_preview_if_range_holds("", etag));
	g_assert_false(axis_preview_if_range_holds("*", etag));
	g_assert_false(axis_preview_if_range_holds("\"1f-64-5f-0\"", NULL));
}

/* ── The text of a link ─────────────────────────────────────────── */

#define MAC "abcdefghijklmnopqrstuvwxyzABCDEFGHIJK-_0123"

static void
test_link_text(void)
{
	static const gchar *const refused[] = {
		"", ".", "..", "12.1795521600", "12.1795521600.", "12.1795521600." MAC "4", "12.1795521600." MAC "=",
		"012.1795521600." MAC, "12.01795521600." MAC, "0.1795521600." MAC, "12.0." MAC, "-12.1795521600." MAC,
		"12.-1795521600." MAC, "+12.1795521600." MAC, "12..1795521600." MAC, "12.1795521600.." MAC,
		"1234567890123456789.1795521600." MAC, "12.1234567890123456789." MAC, " 12.1795521600." MAC,
		"12.1795521600." MAC " ", "12/1795521600." MAC, "12.1795521600/" MAC,
		/* A signature one short, or with a character not of its alphabet. */
		"12.1795521600.abcdefghijklmnopqrstuvwxyzABCDEFGHIJK-_012",
		"12.1795521600.abcdefghijklmnopqrstuvwxyzABCDEFGHIJK-_012/",
		"12.1795521600.abcdefghijklmnopqrstuvwxyzABCDEFGHIJK-_012.",
		"12.1795521600.abcdefghijklmnopqrstuvwxyzABCDEFGHIJK+/0123", NULL
	};
	const gchar *mac = NULL;
	gint64 id = 0;
	gint64 until = 0;
	guint i;

	g_assert_true(axis_preview_link_parse("12.1795521600." MAC, &id, &until, &mac));
	g_assert_cmpint(id, ==, 12);
	g_assert_cmpint(until, ==, G_GINT64_CONSTANT(1795521600));
	g_assert_cmpstr(mac, ==, MAC);
	g_assert_true(axis_preview_link_parse("123456789012345678.123456789012345678." MAC, &id, &until, &mac));
	g_assert_cmpint(id, ==, G_GINT64_CONSTANT(123456789012345678));
	g_assert_cmpint(until, ==, G_GINT64_CONSTANT(123456789012345678));

	g_assert_false(axis_preview_link_parse(NULL, &id, &until, &mac));
	for (i = 0; refused[i] != NULL; i++) {
		id = 5;
		until = 5;
		mac = "x";
		if (axis_preview_link_parse(refused[i], &id, &until, &mac))
			g_error("'%s' was read as a link", refused[i]);
		g_assert_cmpint(id, ==, 0);
		g_assert_cmpint(until, ==, 0);
		g_assert_null(mac);
	}
}

/* ── Content types ──────────────────────────────────────────────── */

static void
test_content_type(void)
{
	static const struct
	{
		const gchar *container;
		const gchar *name;
		gboolean     video;
		const gchar *expected;
	} cases[] = {
		{ "matroska,webm", "Films/Paper Kiln (2011).mkv", TRUE, "video/x-matroska" },
		{ "matroska,webm", "clip.webm", TRUE, "video/webm" },
		{ "matroska,webm", "clip.WEBM", FALSE, "audio/webm" },
		{ "matroska,webm", "song.mka", FALSE, "audio/x-matroska" },
		{ "mov,mp4,m4a,3gp,3g2,mj2", "Films/Tin Compass.mp4", TRUE, "video/mp4" },
		{ "mov,mp4,m4a,3gp,3g2,mj2", "Films/Tin Compass.m4v", TRUE, "video/mp4" },
		{ "mov,mp4,m4a,3gp,3g2,mj2", "clip.mov", TRUE, "video/quicktime" },
		{ "mov,mp4,m4a,3gp,3g2,mj2", "Music/01 One.m4a", FALSE, "audio/mp4" },
		{ "mov,mp4,m4a,3gp,3g2,mj2", "trial-12.mp4", FALSE, "audio/mp4" },
		{ "mpegts", "clip.ts", TRUE, "video/mp2t" },
		{ "avi", "clip.avi", TRUE, "video/x-msvideo" },
		{ "ogg", "song.ogg", FALSE, "audio/ogg" },
		{ "ogg", "clip.ogv", TRUE, "video/ogg" },
		{ "flac", "01 One.flac", FALSE, "audio/flac" },
		{ "mp3", "01 One.mp3", FALSE, "audio/mpeg" },
		{ "wav", "tone.wav", FALSE, "audio/wav" },
		{ "asf", "clip.wmv", TRUE, "video/x-ms-asf" },
		/* Not probed: by the extension. */
		{ NULL, "Films/Quarry Bells.mkv", TRUE, "video/x-matroska" },
		{ NULL, "Films/Quarry Bells.MP4", TRUE, "video/mp4" },
		{ "", "song.flac", FALSE, "audio/flac" },
		{ "something-new", "clip.mkv", TRUE, "video/x-matroska" },
		/* Anything else. */
		{ NULL, "Films/Quarry Bells", TRUE, "application/octet-stream" },
		{ NULL, "notes.mkv.txt", FALSE, "application/octet-stream" },
		{ NULL, "folder.mkv/clip", TRUE, "application/octet-stream" },
		{ NULL, NULL, TRUE, "application/octet-stream" },
		{ "something-new", "clip", TRUE, "application/octet-stream" },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		const gchar *got = axis_preview_content_type(cases[i].container, cases[i].name, cases[i].video);

		if (strcmp(got, cases[i].expected) != 0)
			g_error("%s, %s: expected %s, got %s", cases[i].container != NULL ? cases[i].container : "(none)",
				cases[i].name != NULL ? cases[i].name : "(none)", cases[i].expected, got);
	}
}

/* ── What a browser plays ───────────────────────────────────────── */

static gchar *
note_for(
	gboolean     known,
	const gchar *container,
	const gchar *name,
	gboolean     video,
	const gchar *video_codec,
	gint         depth,
	const gchar *audio_codec
){
	AxisPreviewMedia media;

	memset(&media, 0, sizeof(media));
	media.known = known;
	media.container = container;
	media.name = name;
	media.has_video = video;
	media.video_codec = video_codec;
	media.bit_depth = depth;
	media.audio_codec = audio_codec;
	return axis_preview_playable_note(&media);
}

static void
assert_note(
	gchar       *note,
	const gchar *needle
){
	if (note == NULL || strstr(note, needle) == NULL)
		g_error("expected '%s' in the note '%s'", needle, note != NULL ? note : "(none)");
	/* Plain words: ASCII, no markup. */
	g_assert_null(strchr(note, '<'));
	g_assert_true(g_str_is_ascii(note));
	g_free(note);
}

/* An import's file has no link for a media player: the note says to open
 * the file in a player instead, and never mentions a link. */
static void
test_playable_note_no_link(void)
{
	AxisPreviewMedia media;
	g_autofree gchar *note = NULL;

	memset(&media, 0, sizeof(media));
	media.known = TRUE;
	media.name = "Some.Show.S01E01.1080p.x265.mkv";
	media.has_video = TRUE;
	media.video_codec = "hevc";
	media.no_link = TRUE;
	note = axis_preview_playable_note(&media);
	g_assert_nonnull(note);
	g_assert_nonnull(strstr(note, "Most browsers cannot play HEVC in Matroska."));
	g_assert_nonnull(strstr(note, "Open the file in a media player, such as VLC or mpv, from where it is on the disk."));
	g_assert_null(strstr(note, "link"));
	g_free(note);
	media.video_codec = "h264";
	note = axis_preview_playable_note(&media);
	g_assert_nonnull(note);
	g_assert_nonnull(strstr(note, "open the file in a media player"));
	g_assert_null(strstr(note, "link"));
}

static void
test_playable_note(void)
{
	/* What most browsers play: nothing to say. */
	g_assert_null(note_for(TRUE, "mov,mp4,m4a,3gp,3g2,mj2", "a.mp4", TRUE, "h264", 8, "aac"));
	g_assert_null(note_for(TRUE, "matroska,webm", "a.webm", TRUE, "vp9", 8, "opus"));
	g_assert_null(note_for(TRUE, "matroska,webm", "a.webm", TRUE, "av1", 10, "opus"));
	g_assert_null(note_for(TRUE, "mov,mp4,m4a,3gp,3g2,mj2", "a.mp4", TRUE, "h264", 0, NULL));
	g_assert_null(note_for(TRUE, "flac", "01 One.flac", FALSE, NULL, 0, "flac"));
	g_assert_null(note_for(TRUE, "mp3", "01 One.mp3", FALSE, NULL, 0, "mp3"));
	g_assert_null(note_for(TRUE, "wav", "tone.wav", FALSE, NULL, 0, "pcm_s16le"));
	g_assert_null(note_for(TRUE, "ogg", "song.ogg", FALSE, NULL, 0, "vorbis"));

	/* The owner's example: HEVC in Matroska. */
	assert_note(note_for(TRUE, "matroska,webm", "Films/Paper Kiln.mkv", TRUE, "hevc", 10, "aac"),
		"Most browsers cannot play HEVC in Matroska. Use a link for a media player");
	assert_note(note_for(TRUE, "mov,mp4,m4a,3gp,3g2,mj2", "a.mp4", TRUE, "hevc", 8, "aac"),
		"Many browsers cannot play HEVC");
	assert_note(note_for(TRUE, "matroska,webm", "a.mkv", TRUE, "h264", 8, "aac"),
		"Chrome and Edge on a computer can usually play Matroska (.mkv) files");
	assert_note(note_for(TRUE, "mov,mp4,m4a,3gp,3g2,mj2", "a.mp4", TRUE, "h264", 10, "aac"),
		"Browsers cannot play H.264 of more than 8 bits");
	assert_note(note_for(TRUE, "avi", "a.avi", TRUE, "mpeg4", 8, "mp3"), "Most browsers cannot play AVI files");
	assert_note(note_for(TRUE, "mpegts", "a.ts", TRUE, "h264", 8, "aac"),
		"Most browsers cannot play MPEG transport stream files.");
	assert_note(note_for(TRUE, "matroska,webm", "a.mkv", TRUE, "mpeg2video", 8, "ac3"),
		"Browsers cannot play this kind of picture (MPEG2VIDEO)");
	/* The sound, as well as the picture. */
	assert_note(note_for(TRUE, "mov,mp4,m4a,3gp,3g2,mj2", "a.mp4", TRUE, "h264", 8, "dts"),
		"Most browsers cannot play this file's sound (DTS), so the picture may play without it. Use a link");
	{
		gchar *note = note_for(TRUE, "matroska,webm", "a.mkv", TRUE, "hevc", 10, "truehd");

		g_assert_nonnull(note);
		g_assert_nonnull(strstr(note, "HEVC in Matroska"));
		g_assert_nonnull(strstr(note, "sound (TRUEHD)"));
		/* The link is pointed at once. */
		g_assert_null(strstr(strstr(note, "sound"), "Use a link"));
		g_free(note);
	}
	assert_note(note_for(TRUE, "matroska,webm", "a.mka", FALSE, NULL, 0, "dts"),
		"Browsers cannot play this kind of sound (DTS).");
	assert_note(note_for(TRUE, "mov,mp4,m4a,3gp,3g2,mj2", "a.m4a", FALSE, NULL, 0, "alac"),
		"Browsers cannot play this kind of sound (ALAC). Use a link");
	/* What Axis does not know. */
	assert_note(note_for(FALSE, NULL, "a.mkv", TRUE, NULL, 0, NULL), "Axis has not read what is inside this file");
	assert_note(note_for(TRUE, "mov,mp4,m4a,3gp,3g2,mj2", "a.mp4", TRUE, NULL, 0, "aac"),
		"Axis does not know this file's kind of picture");
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/web/preview/range", test_range);
	g_test_add_func("/web/preview/range-long-header", test_range_long_header);
	g_test_add_func("/web/preview/if-range", test_if_range);
	g_test_add_func("/web/preview/link-text", test_link_text);
	g_test_add_func("/web/preview/content-type", test_content_type);
	g_test_add_func("/web/preview/playable-note", test_playable_note);
	g_test_add_func("/web/preview/playable-note-no-link", test_playable_note_no_link);

	return g_test_run();
}
