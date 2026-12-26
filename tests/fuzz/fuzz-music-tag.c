/*
 * fuzz-music-tag.c - libFuzzer target for the tag writer's commands and its
 * reading of ffprobe's and ffmpeg's answers (add-music-module, stage 1c,
 * task 3.73)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input is split at its first two NUL bytes: the first part is read as
 * ffprobe's answer of a file, the second as ffmpeg's lines of hashes, and
 * the third (or the whole input, when it has no NUL) gives the words of a
 * song's fields, one per line, as MusicBrainz might send them.  Whatever
 * the bytes are, nothing may crash, read past them or take long, and:
 *
 *  - every command has its fixed words first and descriptor 4 last; after
 *    each -metadata comes one argument "key=value" whose key is one of the
 *    container's table, and whose value is valid UTF-8 of at most the cap,
 *    without a control character or a bidirectional mark;
 *  - a value cleaned twice is the value cleaned once;
 *  - an answer that is read has at most the streams allowed, stream i at
 *    index i, and a container named; its tags' keys are in lower case;
 *  - hashes that are read are n of 64 lower-case hex digits;
 *  - an answer compared with itself, with the same hashes and no tags
 *    asked for, is the same.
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

#define FAIL(why) do { fprintf(stderr, "fuzz-music-tag: %s\n", why); abort(); } while (0)

/* The input's largest part read. */
#define MAX_PART (256 * 1024)

static gboolean
bad_char(gunichar c)
{
	return c < 0x20 || c == 0x7f || (c >= 0x80 && c <= 0x9f) || c == 0x061c || c == 0x200e || c == 0x200f ||
		(c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069);
}

static void
check_value(const gchar *value)
{
	const gchar *p;

	if (strlen(value) > AXIS_MUSIC_TAG_VALUE_MAX || !g_utf8_validate(value, -1, NULL))
		FAIL("a value longer than the cap or not UTF-8");
	for (p = value; *p != '\0'; p = g_utf8_next_char(p)) {
		if (bad_char(g_utf8_get_char(p)))
			FAIL("a value with a control character or a bidirectional mark");
	}
}

static void
check_argv(
	gchar           **argv,
	AxisMusicTagKind  kind,
	GPtrArray        *pairs
){
	guint n = g_strv_length(argv);
	guint metadata = 0;
	guint i;

	if (n < 8 || strcmp(argv[0], "/usr/bin/ffmpeg") != 0 || strcmp(argv[n - 1], "fd:") != 0 ||
	    strcmp(argv[n - 2], "4") != 0 || strcmp(argv[n - 3], "-fd") != 0)
		FAIL("a command without its fixed words");
	for (i = 1; i < n; i++) {
		const gchar *eq;
		guint j;
		gboolean known = FALSE;

		if (strcmp(argv[i], "-metadata") != 0 && strcmp(argv[i], "-metadata:s:a:0") != 0)
			continue;
		if (i + 1 >= n || (eq = strchr(argv[i + 1], '=')) == NULL)
			FAIL("-metadata without its key=value");
		for (j = 0; j < pairs->len; j++) {
			const AxisMusicTagPair *pair = g_ptr_array_index(pairs, j);
			gsize k = strlen(pair->key);

			if (k == (gsize)(eq - argv[i + 1]) && strncmp(pair->key, argv[i + 1], k) == 0)
				known = TRUE;
		}
		if (!known)
			FAIL("a key that is not one of the table's");
		check_value(eq + 1);
		if ((kind == AXIS_MUSIC_TAG_OGG) != (strcmp(argv[i], "-metadata:s:a:0") == 0))
			FAIL("an Ogg file's tags not on its stream, or another file's on one");
		metadata++;
		i++;
	}
	if (metadata != pairs->len)
		FAIL("not one -metadata for each pair");
}

static void
fields_from(
	const gchar        *text,
	gsize               length,
	AxisMusicTagFields *f
){
	g_autofree gchar *copy = g_strndup(text, length);
	g_auto(GStrv) lines = g_strsplit(copy, "\n", 24);
	gchar **slots[] = { &f->title, &f->artist, &f->album_artist, &f->album, &f->date, &f->original_date,
		&f->release_id, &f->group_id, &f->recording_id, &f->release_track_id, &f->artist_id, &f->album_artist_id,
		&f->release_type, &f->release_status, &f->media, &f->barcode, &f->catalogue, &f->label };
	guint i;

	memset(f, 0, sizeof(*f));
	for (i = 0; lines[i] != NULL && i < G_N_ELEMENTS(slots); i++)
		*slots[i] = g_strdup(lines[i]);
	f->track = length > 0 ? (gint)(guchar)text[0] - 8 : 0;
	f->track_total = length > 1 ? (gint)(guchar)text[1] * 4 : 0;
	f->disc = length > 2 ? (gint)(guchar)text[2] % 20 : 0;
	f->disc_total = length > 3 ? (gint)(guchar)text[3] % 20 : 0;
	f->compilation = length > 4 && (text[4] & 1) != 0;
}

static void
check_probe(
	const gchar *data,
	gsize        length,
	const gchar *hashes_text,
	gsize        hashes_length
){
	g_autofree gchar *problem = NULL;
	g_autoptr(AxisMusicTagProbe) probe = axis_music_tag_probe_read(data, length, &problem);
	g_auto(GStrv) hashes = NULL;
	g_autofree gchar *why = NULL;
	GHashTableIter iter;
	gpointer key;
	guint i;

	if (probe == NULL) {
		if (problem == NULL)
			FAIL("an answer refused without why");
		return;
	}
	if (probe->format == NULL || probe->streams->len > AXIS_MUSIC_TAG_MAX_STREAMS)
		FAIL("an answer read without its container, or with too many streams");
	for (i = 0; i < probe->streams->len; i++) {
		const AxisMusicTagStream *s = g_ptr_array_index(probe->streams, i);

		if (s->index != (gint64)i || s->type == NULL || s->tags == NULL)
			FAIL("a stream read out of order or without its type");
	}
	g_hash_table_iter_init(&iter, probe->tags);
	while (g_hash_table_iter_next(&iter, &key, NULL)) {
		g_autofree gchar *lower = g_utf8_strdown(key, -1);

		if (strcmp(lower, key) != 0)
			FAIL("a key not in lower case");
	}
	(void)axis_music_tag_kind(probe, &why);
	if (probe->streams->len == 0)
		return;
	hashes = axis_music_tag_hashes_read(hashes_text, hashes_length, probe->streams->len);
	if (hashes != NULL) {
		g_autofree gchar *same = NULL;

		for (i = 0; i < probe->streams->len; i++) {
			guint j;

			if (strlen(hashes[i]) != 64)
				FAIL("a hash not of 64 digits");
			for (j = 0; j < 64; j++) {
				if (!g_ascii_isxdigit(hashes[i][j]) || g_ascii_isupper(hashes[i][j]))
					FAIL("a hash not of lower-case hex digits");
			}
		}
		same = axis_music_tag_compare(AXIS_MUSIC_TAG_FLAC, probe, hashes, probe, hashes, NULL);
		/* (Packets not counted make the same file refused: only a file
		 * whose streams were all counted can be the same.) */
		if (same != NULL && strstr(same, "packets") == NULL && strstr(same, "start") == NULL &&
		    strstr(same, "last as long") == NULL)
			FAIL("an answer not the same as itself");
	}
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static const gchar *const ffmpeg[] = { "/usr/bin/ffmpeg", NULL };
	static const AxisMusicTagKind kinds[] = { AXIS_MUSIC_TAG_MP3, AXIS_MUSIC_TAG_FLAC, AXIS_MUSIC_TAG_OGG,
		AXIS_MUSIC_TAG_M4A };
	const gchar *text = (const gchar *)data;
	const gchar *first;
	const gchar *second = NULL;
	AxisMusicTagFields f;
	gsize words_at = 0;
	guint k;

	if (size > MAX_PART)
		return 0;
	first = memchr(text, '\0', size);
	if (first != NULL) {
		gsize a = (gsize)(first - text);

		second = memchr(first + 1, '\0', size - a - 1);
		if (second != NULL) {
			gsize b = (gsize)(second - (first + 1));

			check_probe(text, a, first + 1, b);
			words_at = (gsize)(second + 1 - text);
		} else {
			check_probe(text, a, first + 1, size - a - 1);
			words_at = size;
		}
	}
	fields_from(text + words_at, size - words_at, &f);
	{
		g_autofree gchar *once = axis_music_tag_clean(f.title);
		g_autofree gchar *twice = axis_music_tag_clean(once);

		if (g_strcmp0(once, twice) != 0)
			FAIL("a value cleaned twice is not the value cleaned once");
		if (once != NULL)
			check_value(once);
	}
	for (k = 0; k < G_N_ELEMENTS(kinds); k++) {
		g_autoptr(GPtrArray) pairs = axis_music_tag_pairs(kinds[k], &f);
		g_auto(GStrv) argv = axis_music_tag_write_argv(ffmpeg, kinds[k], (size & 1) != 0, (size & 2) != 0, pairs);

		check_argv(argv, kinds[k], pairs);
	}
	axis_music_tag_fields_clear(&f);
	return 0;
}
