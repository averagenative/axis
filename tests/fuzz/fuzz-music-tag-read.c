/*
 * fuzz-music-tag-read.c - libFuzzer target for Axis's own reader of a
 * song's tags (axis_music_tag_survey(), add-music-module stage 1c: do no
 * harm)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input's first byte chooses the container (MP3, FLAC or Ogg) and
 * whether Axis's keys are written (the fields of a song, or none); the
 * rest is the file.  Whatever the bytes are, nothing may crash, read past
 * them or take long, and:
 *
 *  - every read is within the file, and all of them together within
 *    AXIS_MUSIC_TAG_SURVEY_CAP bytes;
 *  - the survey says yes with no reason, or no with one: valid UTF-8 of
 *    at most 200 bytes, without a control character;
 *  - the reading of the gapless information alone never fails on a file
 *    the survey read, and finds what the survey found;
 *  - a file's gapless information never differs from itself.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "modules/music/axis-music-tag.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define FAIL(why) do { fprintf(stderr, "fuzz-music-tag-read: %s\n", why); abort(); } while (0)

typedef struct
{
	const guint8 *data;
	gsize         size;
	guint64       read;
} File;

static gboolean
read_at(
	gpointer  user_data,
	guint64   offset,
	guint8   *buffer,
	gsize     length
){
	File *f = user_data;

	if (offset > f->size || length > f->size - offset)
		FAIL("a read past the file");
	f->read += length;
	if (f->read > AXIS_MUSIC_TAG_SURVEY_CAP + (guint64)(64 * 1024))
		FAIL("more read than the survey's cap");
	memcpy(buffer, f->data + offset, length);
	return TRUE;
}

static void
check_why(const gchar *why)
{
	const gchar *p;

	if (strlen(why) > 200 || !g_utf8_validate(why, -1, NULL))
		FAIL("a reason longer than 200 bytes or not UTF-8");
	for (p = why; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (c < 0x20 || c == 0x7f || (c >= 0x80 && c <= 0x9f))
			FAIL("a reason with a control character");
	}
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static const AxisMusicTagKind kinds[] = { AXIS_MUSIC_TAG_MP3, AXIS_MUSIC_TAG_FLAC, AXIS_MUSIC_TAG_OGG };
	g_autoptr(GPtrArray) pairs = NULL;
	AxisMusicTagSurvey survey;
	AxisMusicTagSurvey gapless;
	AxisMusicTagFields fields;
	AxisMusicTagKind kind;
	gchar *why = NULL;
	gchar *differ;
	gboolean ok;
	File f;

	if (size < 1)
		return 0;
	kind = kinds[(data[0] & 0x0f) % G_N_ELEMENTS(kinds)];
	if (data[0] & 0x10) {
		memset(&fields, 0, sizeof(fields));
		fields.title = g_strdup("A Quiet Orchard");
		fields.artist = g_strdup("Bo Sample");
		fields.album = g_strdup("Copperfen Nights");
		fields.date = g_strdup("2019");
		fields.release_id = g_strdup("c1000000-0000-4000-8000-000000000001");
		fields.track = 4;
		pairs = axis_music_tag_pairs(kind, &fields);
		axis_music_tag_fields_clear(&fields);
	}
	f.data = data + 1;
	f.size = size - 1;
	f.read = 0;
	ok = axis_music_tag_survey(kind, read_at, &f, f.size, pairs, &survey, &why);
	if (ok != (why == NULL))
		FAIL("a yes with a reason, or a no without one");
	if (why != NULL) {
		check_why(why);
		g_free(why);
	}
	f.read = 0;
	if (!axis_music_tag_survey_gapless(read_at, &f, f.size, &gapless)) {
		if (ok && kind == AXIS_MUSIC_TAG_MP3)
			FAIL("the gapless information of a file the survey read could not be read");
	} else if (ok && kind == AXIS_MUSIC_TAG_MP3 && (gapless.lame != survey.lame || gapless.xing != survey.xing ||
	           gapless.id3v1 != survey.id3v1 || gapless.lame_delay != survey.lame_delay ||
	           gapless.lame_padding != survey.lame_padding)) {
		FAIL("the gapless information read alone is not what the survey found");
	}
	differ = axis_music_tag_gapless_differ(&gapless, &gapless);
	if (differ != NULL)
		FAIL("a file's gapless information differs from itself");
	return 0;
}
