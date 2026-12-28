/*
 * fuzz-music-tag.c - libFuzzer target for Axis's own tag writer of MP3 and
 * FLAC files: its reader, the second reading of where the audio begins, the
 * new tag region and the proof, checked by the tests' own reader
 * (add-music-module, stage 1c, tasks 3.79 and 3.80)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input is split at its first NUL byte: the part before it gives a
 * song's fields, one per line, as MusicBrainz might send them (title,
 * artist, album artist, album, date, original date, release id, recording
 * id, label, catalogue number, medium, then the track, its total, the disc
 * and its total as numbers, "1" for a compilation, then the artists' ids
 * and the release's types, each a list separated by ","); the part after it
 * (or the whole input, when it has no NUL) is the download's file.
 * Whatever the bytes are, nothing may crash, read past them or take long,
 * and when the reader takes the file, the second reading finds its audio
 * where the reader did, and the writer makes its region:
 *
 *  - every value planned is valid UTF-8 of at most the cap, without a
 *    control character or a bidirectional mark (each of a list's values);
 *  - the written file (the region, then the file's bytes after its own) is
 *    read back by the same reader, its region where it was written, and its
 *    bytes after the region the download's;
 *  - the proof passes: everything not owned the same bytes in the same
 *    order, each owned value read back as planned, nothing else;
 *  - by the tests' own reader (tests/axis-test-tags.c), written apart from
 *    Axis's and with its own list of what Axis may own: every frame or
 *    comment it does not own the same bytes in the same order, every FLAC
 *    block but the padding and the comments the same, the vendor kept, the
 *    bytes after the tag region the download's, and every padding block
 *    the download had, which is not kept, all zeros (what the third review
 *    found Axis's own proof could not see);
 *  - writing the written file again with the same values gives the same
 *    region, byte for byte;
 *  - what Fix tags' comparison is told (stage 6), with a mask of fields to
 *    keep made of the input's own bytes: every key listed is one that the plan
 *    owns, none of a field kept; the file written with what is the same kept
 *    as well lists the same changes; and the written file, compared again,
 *    has none.  These are the writer's functions that the comparison calls;
 *    the comparison's own code (axis-music-fix-compare.c, axis-music-fix-file.c)
 *    is not reached from here, and only tests/test-music-fix.c tests it.
 *
 * Seeds of more than 64 KiB, and tests/fuzz/fuzz-music-tag.options, take it
 * to inputs of that size.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "axis-test-tags.h"
#include "modules/music/axis-music-tag.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define FAIL(why) do { fprintf(stderr, "fuzz-music-tag: %s\n", why); abort(); } while (0)

/* The most bytes of a file read (the cap of a region, and some audio). */
#define MAX_FILE (AXIS_MUSIC_TAG_REGION_CAP + 256 * 1024)

typedef struct
{
	const guint8 *data;
	gsize         size;
} Memory;

static gboolean
mem_read(
	gpointer  data,
	guint64   offset,
	guint8   *buffer,
	gsize     length
){
	const Memory *m = data;

	if (offset > m->size || length > m->size - offset)
		FAIL("the reader asked for bytes past the file");
	memcpy(buffer, m->data + offset, length);
	return TRUE;
}

static gboolean
bad_char(gunichar c)
{
	return c < 0x20 || c == 0x7f || (c >= 0x80 && c <= 0x9f) || c == 0x061c || c == 0x200e || c == 0x200f ||
		(c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069);
}

/* @value of @length bytes: ID3v2.4's several values separated by NUL, each
 * checked. */
static void
check_value(
	const gchar *value,
	gsize        length,
	gboolean     list
){
	const gchar *p;
	const gchar *end = value + length;

	if (length == 0 || length > AXIS_MUSIC_TAG_VALUE_MAX || value[length] != '\0')
		FAIL("a value empty, longer than the cap or not ended");
	for (p = value; p < end; p = p + strlen(p) + 1) {
		const gchar *c;

		if (p != value && !list)
			FAIL("a NUL inside a value that is no list");
		if (strlen(p) == 0 || !g_utf8_validate(p, -1, NULL))
			FAIL("a value empty or not UTF-8");
		for (c = p; *c != '\0'; c = g_utf8_next_char(c)) {
			if (bad_char(g_utf8_get_char(c)))
				FAIL("a value with a control character or a bidirectional mark");
		}
	}
}

/* The fields of @text, one per line (see above). */
static void
fields_of(
	const gchar        *text,
	AxisMusicTagFields *f
){
	gchar **lines = g_strsplit(text, "\n", 19);
	guint n = g_strv_length(lines);
	gchar **texts[] = { &f->title, &f->artist, &f->album_artist, &f->album, &f->date, &f->original_date,
		&f->release_id, &f->recording_id, &f->label, &f->catalogue, &f->media };
	gint *numbers[] = { &f->track, &f->track_total, &f->disc, &f->disc_total };
	guint i;

	memset(f, 0, sizeof(*f));
	for (i = 0; i < G_N_ELEMENTS(texts) && i < n; i++)
		*texts[i] = g_strdup(lines[i]);
	for (i = 0; i < G_N_ELEMENTS(numbers) && G_N_ELEMENTS(texts) + i < n; i++)
		*numbers[i] = (gint)g_ascii_strtoll(lines[G_N_ELEMENTS(texts) + i], NULL, 10);
	if (n > 15)
		f->compilation = g_strcmp0(lines[15], "1") == 0;
	if (n > 16 && lines[16][0] != '\0') {
		f->artist_ids = g_strsplit(lines[16], ",", 40);
		f->album_artist_ids = g_strsplit(lines[16], ",", 40);
	}
	if (n > 17 && lines[17][0] != '\0')
		f->release_types = g_strsplit(lines[17], ",", 12);
	g_strfreev(lines);
}

/* What a write would change in @file with the fields of @mask kept, as the
 * comparison of a library's files asks it, and the write itself. */
static void
check_compare(
	const Memory             *in,
	const AxisMusicTagFile   *file,
	const AxisMusicTagFields *fields,
	guint32                   mask
){
	const guint32 all = AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_N_FIELDS) - 1;
	AxisMusicTagKeep keep = { mask & all, TRUE };
	g_autoptr(GPtrArray) ids = axis_music_tag_file_release_ids(file);
	g_autoptr(AxisMusicTagPlan) plan = axis_music_tag_plan_for_file(file, fields, &keep);
	g_autoptr(AxisMusicTagPlan) last = NULL;
	g_autoptr(AxisMusicTagPlan) after_plan = NULL;
	g_autoptr(AxisMusicTagChanges) changes = NULL;
	g_autoptr(AxisMusicTagChanges) again = NULL;
	g_autoptr(AxisMusicTagChanges) none = NULL;
	g_autoptr(AxisMusicTagFile) after = NULL;
	g_autofree guint8 *region = NULL;
	g_autofree guint8 *out = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *again_why = NULL;
	g_autofree gchar *region_why = NULL;
	g_autofree gchar *after_why = NULL;
	g_autofree gchar *none_why = NULL;
	AxisMusicTagRefusal refusal;
	Memory written;
	gsize length = 0;
	gsize tail;
	guint i;
	guint k;

	if (ids->len > AXIS_MUSIC_TAG_ITEMS)
		FAIL("more release ids than items");
	changes = axis_music_tag_would_change(file, plan, &refusal, &why);
	if (changes == NULL) {
		if (refusal == AXIS_MUSIC_TAG_REFUSAL_NONE || why == NULL)
			FAIL("no changes without a reason");
		return;
	}
	if ((changes->changed & changes->same) != 0 || ((changes->changed | changes->same) & keep.fields) != 0)
		FAIL("a field both changed and the same, or one that is kept");
	for (i = 0; i < changes->keys->len; i++) {
		const AxisMusicTagChange *change = g_ptr_array_index(changes->keys, i);

		if (file->kind == AXIS_MUSIC_TAG_MP3 ? !axis_music_tag_plan_owns_frame(plan, change->id, change->desc) :
		    !axis_music_tag_plan_owns_comment(plan, change->id))
			FAIL("a key listed that the plan does not own");
		for (k = 0; k < change->before->len; k++) {
			const AxisMusicTagHeld *held = g_ptr_array_index(change->before, k);

			if (g_bytes_get_size(held->bytes) == 0 || (held->value != NULL && held->value[held->length] != '\0'))
				FAIL("an item without its bytes, or a value that is not ended");
		}
	}
	/* As the comparison stores it, and as a run then writes it. */
	keep.fields |= changes->same;
	last = axis_music_tag_plan_for_file(file, fields, &keep);
	again = axis_music_tag_would_change(file, last, &refusal, &again_why);
	if (again == NULL)
		return;
	if (again->changed != changes->changed)
		FAIL("other changes once what is the same is kept");
	region = axis_music_tag_region_new(file, last, &length, &region_why);
	if (region == NULL) {
		if (again->changed != 0)
			FAIL("changes listed that the writer refuses");
		return;
	}
	tail = in->size - (gsize)file->audio;
	out = g_malloc(length + tail + 1);
	memcpy(out, region, length);
	memcpy(out + length, in->data + file->audio, tail);
	written.data = out;
	written.size = length + tail;
	after = axis_music_tag_file_read(mem_read, &written, written.size, &after_why);
	if (after == NULL)
		FAIL("the file written with fields kept does not read back");
	after_plan = axis_music_tag_plan_for_file(after, fields, &keep);
	none = axis_music_tag_would_change(after, after_plan, &refusal, &none_why);
	if (none == NULL || none->changed != 0)
		FAIL("the file written has changes left");
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const guint8 *nul = size > 0 ? memchr(data, 0, size) : NULL;
	g_autofree gchar *fields_text = NULL;
	g_autoptr(AxisMusicTagFile) file = NULL;
	g_autoptr(AxisMusicTagFile) after = NULL;
	g_autoptr(AxisMusicTagPlan) plan = NULL;
	g_autoptr(AxisMusicTagPlan) again_plan = NULL;
	g_autofree guint8 *region = NULL;
	g_autofree guint8 *again = NULL;
	g_autofree guint8 *out = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *after_why = NULL;
	g_autofree gchar *again_why = NULL;
	g_autofree gchar *proof = NULL;
	AxisMusicTagFields fields;
	Memory in;
	Memory written;
	gsize length = 0;
	gsize again_length = 0;
	gsize tail;
	guint i;

	if (nul != NULL) {
		fields_text = g_strndup((const gchar *)data, (gsize)(nul - data));
		in.data = nul + 1;
		in.size = size - (gsize)(nul - data) - 1;
	} else {
		fields_text = g_strdup("A Quiet Orchard\nBo Sample\nBo Sample\nCopperfen Nights\n2019-03\n2018\n"
			"c1000000-0000-4000-8000-000000000001\ne1000000-0000-4000-8000-000000000004\nExample Records\n"
			"EX-001\nCD\n4\n12\n1\n2\n0\na1000000-0000-4000-8000-000000000001,a1000000-0000-4000-8000-000000000002\n"
			"album,live");
		in.data = data;
		in.size = size;
	}
	if (in.size > MAX_FILE)
		return 0;
	fields_of(fields_text, &fields);

	file = axis_music_tag_file_read(mem_read, &in, in.size, &why);
	if (file == NULL) {
		if (why == NULL || !g_utf8_validate(why, -1, NULL))
			FAIL("a refusal without a reason in UTF-8");
		axis_music_tag_fields_clear(&fields);
		return 0;
	}
	if (file->kind != AXIS_MUSIC_TAG_MP3 && file->kind != AXIS_MUSIC_TAG_FLAC)
		FAIL("a file read of no kind");
	if (file->audio > in.size)
		FAIL("a region longer than the file");
	/* The writer refuses what its second reading of where the audio begins
	 * does not take. */
	if (!axis_music_tag_audio_begins(mem_read, &in, in.size, file)) {
		axis_music_tag_fields_clear(&fields);
		return 0;
	}
	{
		/* (A sum of the input's bytes, so that it is the same for the same
		 * input: every field kept in turn, and none.) */
		guint32 mask = 0;
		gsize at;

		for (at = 0; at < in.size && at < 4096; at++)
			mask = mask * 31u + in.data[at];
		check_compare(&in, file, &fields, 0);
		check_compare(&in, file, &fields, mask);
	}
	plan = axis_music_tag_plan_new(file->kind, file->version, &fields,
		!axis_music_tag_file_of_release(file, fields.release_id));
	for (i = 0; i < plan->values->len; i++) {
		const AxisMusicTagValue *v = g_ptr_array_index(plan->values, i);

		check_value(v->value, v->length, plan->kind == AXIS_MUSIC_TAG_MP3 && plan->version == 4);
	}
	region = axis_music_tag_region_new(file, plan, &length, &why);
	if (region == NULL) {
		if (why == NULL)
			FAIL("no region without a reason");
		axis_music_tag_fields_clear(&fields);
		return 0;
	}
	if (length > AXIS_MUSIC_TAG_REGION_CAP)
		FAIL("a region over the cap");

	/* The written file, read back. */
	tail = in.size - (gsize)file->audio;
	out = g_malloc(length + tail + 1);
	memcpy(out, region, length);
	memcpy(out + length, in.data + file->audio, tail);
	written.data = out;
	written.size = length + tail;
	after = axis_music_tag_file_read(mem_read, &written, written.size, &after_why);
	if (after == NULL) {
		fprintf(stderr, "fuzz-music-tag: %s\n", after_why);
		FAIL("the written file does not read back");
	}
	if (after->audio != length)
		FAIL("the written file's region is not where it was written");
	if (memcmp(out + after->audio, in.data + file->audio, tail) != 0)
		FAIL("the written file's bytes after its region are not the download's");
	proof = axis_music_tag_prove(file, after, plan);
	if (proof != NULL) {
		fprintf(stderr, "fuzz-music-tag: %s\n", proof);
		FAIL("the proof refuses what the writer wrote");
	}
	/* By the tests' own reader (it aborts on any difference). */
	axis_test_tags_assert_kept(in.data, in.size, out, written.size, fields.compilation);

	/* Written again, the same region. */
	again_plan = axis_music_tag_plan_new(after->kind, after->version, &fields,
		!axis_music_tag_file_of_release(after, fields.release_id));
	again = axis_music_tag_region_new(after, again_plan, &again_length, &again_why);
	if (again == NULL || again_length != length || memcmp(again, region, length) != 0)
		FAIL("the written file written again is not the same");
	axis_music_tag_fields_clear(&fields);
	return 0;
}
