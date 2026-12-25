/*
 * fuzz-release-music.c - libFuzzer target for the reader of a music
 * release's name, and the format a profile reads from it
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input is the name, as bytes.  Whatever they are, the reader must not
 * crash, read past them or take long, and:
 *
 *  - it returns within a fixed time (the name is capped, and each step is
 *    linear in it);
 *  - bytes that are not valid UTF-8, contain a NUL or a control character,
 *    or are longer than the limit are refused, nothing else is reported,
 *    and the format of every category is none;
 *  - every text it reports (artist, album, the album whole, the tail, the
 *    edition, the catalogue, the group, the words not understood) is valid
 *    UTF-8 without a control character, no longer than the input (the
 *    artist "Various Artists" aside), with no space at either end and no two
 *    spaces together;
 *  - a codec, a source and a format are in range; a codec is reported only
 *    when its word, a bitrate or a LAME quality is in the input; a year is
 *    in range and a range's last year after its first; a depth is 16, 24 or
 *    32, a rate one of the rates, discs 2 to 50, a LAME quality 0 to 9; the
 *    marks of the title are among the marks; a discography has no album;
 *    the album whole is set only with an album;
 *  - reading the same bytes twice gives the same reading, and so does
 *    reading them for an artist, as to whether the name is refused.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "modules/music/axis-music-format.h"
#include "release/axis-release.h"
#include "release/axis-release-music.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define BOUND_US (250 * 1000)

#define FAIL(why) do { fprintf(stderr, "fuzz-release-music: %s\n", why); abort(); } while (0)

static void
check_text(
	const gchar *text,
	size_t       size
){
	const gchar *p;
	size_t length;

	if (text == NULL)
		return;
	length = strlen(text);
	if (length == 0 || length > size || !g_utf8_validate(text, -1, NULL))
		FAIL("a text that is empty, longer than the input or not UTF-8");
	if (text[0] == ' ' || text[length - 1] == ' ' || strstr(text, "  ") != NULL)
		FAIL("a text with stray spaces");
	for (p = text; *p != '\0'; p = g_utf8_next_char(p)) {
		if (g_unichar_iscntrl(g_utf8_get_char(p)))
			FAIL("a text with a control character");
	}
}

/* Whether @word occurs in @data, in any case. */
static gboolean
stated(
	const gchar *data,
	size_t       size,
	const gchar *word
){
	size_t length = strlen(word);
	size_t i;

	for (i = 0; length > 0 && i + length <= size; i++) {
		if (g_ascii_strncasecmp(data + i, word, length) == 0)
			return TRUE;
	}
	return FALSE;
}

static gboolean
same(
	const AxisReleaseMusic *a,
	const AxisReleaseMusic *b
){
	guint i;

	if (g_strcmp0(a->refused, b->refused) != 0 || g_strcmp0(a->artist, b->artist) != 0 ||
	    g_strcmp0(a->album, b->album) != 0 || g_strcmp0(a->album_whole, b->album_whole) != 0 ||
	    g_strcmp0(a->title_tail, b->title_tail) != 0 || a->joined != b->joined ||
	    g_strcmp0(a->edition, b->edition) != 0 || a->year != b->year || a->year_last != b->year_last ||
	    g_strcmp0(a->date, b->date) != 0 || a->discs != b->discs || a->codec != b->codec ||
	    a->bitrate != b->bitrate || a->lame != b->lame || a->bit_depth != b->bit_depth ||
	    a->sample_rate != b->sample_rate || a->source != b->source || a->marks != b->marks ||
	    a->title_marks != b->title_marks || a->image_cue != b->image_cue ||
	    g_strcmp0(a->catalogue, b->catalogue) != 0 || g_strcmp0(a->fix, b->fix) != 0 ||
	    g_strcmp0(a->language, b->language) != 0 || g_strcmp0(a->group, b->group) != 0 || a->scene != b->scene ||
	    a->unknown->len != b->unknown->len)
		return FALSE;
	for (i = 0; i < a->unknown->len; i++) {
		if (g_strcmp0(g_ptr_array_index(a->unknown, i), g_ptr_array_index(b->unknown, i)) != 0)
			return FALSE;
	}
	return TRUE;
}

static gboolean
codec_stated(
	const AxisReleaseMusic *music,
	const gchar            *name,
	size_t                  size
){
	static const struct { AxisMusicCodec codec; const gchar *words[3]; } words[] = {
		{ AXIS_MUSIC_CODEC_FLAC, { "flac", NULL, NULL } },
		{ AXIS_MUSIC_CODEC_ALAC, { "alac", NULL, NULL } },
		{ AXIS_MUSIC_CODEC_APE, { "ape", "monkey's", NULL } },
		{ AXIS_MUSIC_CODEC_WAVPACK, { "wavpack", "wv", NULL } },
		{ AXIS_MUSIC_CODEC_WAV, { "wav", NULL, NULL } },
		{ AXIS_MUSIC_CODEC_AAC, { "aac", NULL, NULL } },
		{ AXIS_MUSIC_CODEC_OPUS, { "opus", NULL, NULL } },
		{ AXIS_MUSIC_CODEC_VORBIS, { "vorbis", "ogg", NULL } },
		{ AXIS_MUSIC_CODEC_WMA, { "wma", NULL, NULL } },
		{ AXIS_MUSIC_CODEC_LOSSLESS, { "lossless", NULL, NULL } },
	};
	guint i;
	guint k;

	if (music->codec == AXIS_MUSIC_CODEC_MP3)
		return stated(name, size, "mp3") || music->bitrate > 0 || music->lame >= 0;
	for (i = 0; i < G_N_ELEMENTS(words); i++) {
		if (words[i].codec != music->codec)
			continue;
		for (k = 0; k < G_N_ELEMENTS(words[i].words) && words[i].words[k] != NULL; k++) {
			if (stated(name, size, words[i].words[k]))
				return TRUE;
		}
		return FALSE;
	}
	return FALSE;
}

static void
check(
	const AxisReleaseMusic *music,
	const gchar            *name,
	size_t                  size,
	gboolean                readable
){
	static const AxisMusicCategory categories[] = {
		AXIS_MUSIC_CATEGORY_ANY, AXIS_MUSIC_CATEGORY_MP3, AXIS_MUSIC_CATEGORY_LOSSLESS
	};
	guint k;

	if (!readable) {
		if (music->refused == NULL)
			FAIL("input that is not a name was read");
		if (music->artist != NULL || music->album != NULL || music->album_whole != NULL || music->title_tail != NULL ||
		    music->edition != NULL || music->year != 0 || music->date != NULL || music->discs != 0 ||
		    music->codec != AXIS_MUSIC_CODEC_NONE || music->bitrate != 0 || music->lame != -1 ||
		    music->bit_depth != 0 || music->sample_rate != 0 || music->source != AXIS_MUSIC_SOURCE_NONE ||
		    music->marks != 0 || music->image_cue || music->catalogue != NULL || music->fix != NULL ||
		    music->language != NULL || music->group != NULL || music->unknown->len != 0)
			FAIL("refused input reported a field");
		for (k = 0; k < G_N_ELEMENTS(categories); k++) {
			if (axis_music_format_of(music, categories[k], NULL) != AXIS_MUSIC_FORMAT_NONE)
				FAIL("refused input has a format");
		}
		return;
	}
	if (music->refused != NULL)
		FAIL("a name was refused");
	if (g_strcmp0(music->artist, "Various Artists") != 0)
		check_text(music->artist, size);
	check_text(music->album, size);
	check_text(music->album_whole, size);
	check_text(music->title_tail, size);
	check_text(music->edition, size);
	check_text(music->catalogue, size);
	check_text(music->group, size);
	for (k = 0; k < music->unknown->len; k++)
		check_text(g_ptr_array_index(music->unknown, k), size);
	if ((guint)music->codec >= AXIS_MUSIC_N_CODECS || (guint)music->source >= AXIS_MUSIC_N_SOURCES)
		FAIL("a codec or a source out of range");
	if (music->codec != AXIS_MUSIC_CODEC_NONE && !codec_stated(music, name, size))
		FAIL("a codec that is not stated");
	if (music->year != 0 && (music->year < 1900 || music->year > 2100))
		FAIL("a year out of range");
	if (music->year_last != 0 && (music->year_last < music->year || music->year_last > 2100))
		FAIL("a range of years out of order");
	if (music->bit_depth != 0 && music->bit_depth != 16 && music->bit_depth != 24 && music->bit_depth != 32)
		FAIL("a depth that is not one");
	if (music->sample_rate != 0 && (music->sample_rate < 44100 || music->sample_rate > 384000))
		FAIL("a rate that is not one");
	if (music->discs != 0 && (music->discs < 2 || music->discs > 50))
		FAIL("a number of discs out of range");
	if (music->lame < -1 || music->lame > 9 || music->bitrate < 0 || music->bitrate > 512)
		FAIL("a LAME quality or a bitrate out of range");
	if ((music->marks & ~AXIS_MUSIC_MARKS_ALL) != 0 || (music->title_marks & ~music->marks) != 0)
		FAIL("marks out of range");
	if ((music->marks & AXIS_MUSIC_MARK_DISCOGRAPHY) != 0 && music->album != NULL)
		FAIL("a discography with an album");
	if (music->album_whole != NULL && music->album == NULL)
		FAIL("the album whole without the album");
	if (music->joined && (music->album == NULL || music->artist != NULL))
		FAIL("a joined name with an artist part, or without an album");
	if (music->language != NULL && (strlen(music->language) != 2 || !g_ascii_islower(music->language[0]) ||
	    !g_ascii_islower(music->language[1])))
		FAIL("a language that is not a code");
	if (music->date != NULL && (strlen(music->date) != 10 || music->year == 0))
		FAIL("a date that is not one");
	for (k = 0; k < G_N_ELEMENTS(categories); k++) {
		const gchar *how = NULL;
		AxisMusicFormat format = axis_music_format_of(music, categories[k], &how);
		g_autofree gchar *words = axis_music_format_stated(music);

		if ((guint)format >= AXIS_MUSIC_N_FORMATS)
			FAIL("a format out of range");
		if (music->codec == AXIS_MUSIC_CODEC_NONE && !music->scene && music->source != AXIS_MUSIC_SOURCE_WEB &&
		    format != AXIS_MUSIC_FORMAT_NONE)
			FAIL("a format inferred from nothing");
		if (how != NULL && !g_utf8_validate(how, -1, NULL))
			FAIL("the words of a format are not text");
		if (words == NULL || !g_utf8_validate(words, -1, NULL))
			FAIL("the words of what is stated are not text");
	}
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	gchar *name = g_strndup((const gchar *)data, size);
	gboolean readable;
	gint64 start;
	AxisReleaseMusic *music;
	AxisReleaseMusic *again;
	const gchar *p;
	guint k;

	/* A NUL ends the name: what comes before it is read. */
	size = strlen(name);
	readable = size > 0 && size <= AXIS_RELEASE_NAME_MAX && g_utf8_validate(name, (gssize)size, NULL);
	for (p = name; readable && *p != '\0'; p = g_utf8_next_char(p)) {
		if (g_unichar_iscntrl(g_utf8_get_char(p)))
			readable = FALSE;
	}
	start = g_get_monotonic_time();
	music = axis_release_music_parse(name);
	if (g_get_monotonic_time() - start > BOUND_US)
		FAIL("reading took too long");
	check(music, name, size, readable);
	{
		gchar *said = axis_release_music_describe(music);

		if (said == NULL || !g_utf8_validate(said, -1, NULL))
			FAIL("the description is not text");
		g_free(said);
	}
	again = axis_release_music_parse(name);
	if (!same(music, again))
		FAIL("two readings of the same name differ");
	axis_release_music_free(again);
	/* As the search reads it, which knows the artist looked for: one that
	 * the name begins with, what comes before its first hyphen, and one of
	 * the made-up ones. */
	{
		const gchar *hyphen = strchr(name, '-');
		g_autofree gchar *first = hyphen != NULL ? g_strndup(name, (gsize)(hyphen - name)) : g_strdup("Bo Sample");
		g_autofree gchar *spaced = g_strdup(first);
		const gchar *artists[] = { "Bo Sample", "Kestrel-Example", first, spaced };

		g_strdelimit(spaced, "_.", ' ');
		for (k = 0; k < G_N_ELEMENTS(artists); k++) {
			AxisReleaseMusic *one;

			start = g_get_monotonic_time();
			one = axis_release_music_parse_for(name, artists[k]);
			if (g_get_monotonic_time() - start > BOUND_US)
				FAIL("reading for an artist took too long");
			if ((one->refused != NULL) != (music->refused != NULL))
				FAIL("a name is refused for one artist and not for another");
			check(one, name, size, readable);
			axis_release_music_free(one);
		}
	}
	axis_release_music_free(music);
	g_free(name);
	return 0;
}
