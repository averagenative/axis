/*
 * fuzz-music-soulseek.c - libFuzzer target for the releases that are read from
 * what people on Soulseek offer (modules/music/axis-music-soulseek-folder.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The first byte chooses what is read: '0' a search's answers, as slskd gives
 * them; '1' a peer's own listing of a folder that it offered; '2' a folder as
 * it is stored, its parts and its files on a line each.  Whatever it is,
 * nothing crashes, and a folder that is not refused is one that the slskd kind
 * takes: its description is read back, with the same files, each of a name that
 * passes the rules, no two of one name.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "modules/music/axis-music-soulseek-folder.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define MUST(condition) \
	do { \
		if (!(condition)) \
			abort(); \
	} while (0)

static const gchar *const titles[] = { "Lanternfall", "Saltmere Road", "Example Light", "Copper Rain" };

static void
check_folder(const AxisMusicSoulseekFolder *folder)
{
	g_autofree gchar *name = axis_music_soulseek_folder_name(folder);

	MUST(g_utf8_validate(name, -1, NULL) && g_utf8_strlen(name, -1) <= AXIS_MUSIC_SOULSEEK_NAME_CHARS);
	MUST((folder->code == NULL) == (folder->refused == NULL));
	MUST(g_str_has_prefix(folder->key, "soulseek:"));
}

/* A folder that may be asked for, all the way to what is sent for it. */
static void
check_taken(const AxisMusicSoulseekFolder *folder)
{
	g_autofree gchar *parts = axis_music_soulseek_parts_json(folder);
	g_autofree gchar *files = axis_music_soulseek_files_json(folder);
	g_autoptr(AxisMusicSoulseekFolder) again = axis_music_soulseek_folder_read(folder->user, folder->folder, parts, files);
	g_autoptr(GBytes) bytes = NULL;
	g_autoptr(AxisSlskdDescription) description = NULL;
	g_autofree gchar *problem = NULL;
	const gchar *data;
	gsize length;
	guint n = 0;
	guint i;
	guint k;

	check_folder(folder);
	MUST(folder->parts->len >= 1 && folder->parts->len <= AXIS_SLSKD_MAX_PARTS);
	MUST(folder->files->len >= 1 && folder->files->len <= AXIS_SLSKD_MAX_BATCH_FILES);
	MUST(again != NULL && again->files->len == folder->files->len && again->size == folder->size);
	for (i = 0; i < folder->files->len; i++) {
		const AxisMusicSoulseekFile *file = g_ptr_array_index(folder->files, i);
		g_autofree gchar *folded = g_utf8_casefold(file->name, -1);

		MUST(strpbrk(file->name, "/\\") == NULL && strcmp(file->name, "..") != 0 && strcmp(file->name, ".") != 0);
		MUST(file->size > 0 && file->size <= AXIS_SLSKD_FILE_BYTES_MAX);
		for (k = 0; k < i; k++) {
			const AxisMusicSoulseekFile *other = g_ptr_array_index(folder->files, k);
			g_autofree gchar *too = g_utf8_casefold(other->name, -1);

			MUST(other->part != file->part || strcmp(folded, too) != 0);
		}
	}
	bytes = axis_music_soulseek_folder_description(again, NULL);
	data = g_bytes_get_data(bytes, &length);
	description = axis_slskd_description_parse(data, length, &problem);
	MUST(description != NULL);
	for (i = 0; i < description->parts->len; i++)
		n += ((const AxisSlskdPart *)g_ptr_array_index(description->parts, i))->names->len;
	MUST(n == folder->files->len);
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	g_autofree gchar *text = NULL;
	AxisMusicTrackFacts tracks[G_N_ELEMENTS(titles)];
	AxisMusicSoulseekRelease release;
	AxisMusicSoulseekWanted wanted = { &release, 1, "Bo Sample" };
	AxisMusicRules rules;
	AxisMusicJudge judge;
	gsize length;
	guint i;

	if (size == 0)
		return 0;
	length = size - 1;
	text = g_strndup((const gchar *)data + 1, length);
	memset(tracks, 0, sizeof(tracks));
	memset(&release, 0, sizeof(release));
	memset(&rules, 0, sizeof(rules));
	memset(&judge, 0, sizeof(judge));
	for (i = 0; i < G_N_ELEMENTS(titles); i++) {
		tracks[i].medium = 1;
		tracks[i].position = tracks[i].index = (gint)i + 1;
		tracks[i].length_ms = 225000;
		tracks[i].title = titles[i];
	}
	release.facts.title = release.facts.group_title = "Copperfen Nights";
	release.facts.artist = "Bo Sample";
	release.facts.media = 1;
	release.facts.tracks = tracks;
	release.facts.n_tracks = G_N_ELEMENTS(tracks);
	rules.formats[rules.n_formats++] = AXIS_MUSIC_FORMAT_FLAC;
	rules.formats[rules.n_formats++] = AXIS_MUSIC_FORMAT_MP3_V0;
	rules.preferred = 1;
	judge.rules = &rules;
	judge.length_ms = 900000;
	judge.discs = 1;
	judge.now_us = G_USEC_PER_SEC;

	switch (data[0]) {
	case '0': {
		g_autoptr(AxisSlskdAnswers) answers = axis_slskd_parse_answers(text, length);
		g_autoptr(GPtrArray) chosen = NULL;

		if (answers == NULL)
			break;
		for (i = 0; i < answers->peers->len; i++) {
			g_autoptr(GPtrArray) folders = axis_music_soulseek_folders(g_ptr_array_index(answers->peers, i));

			g_ptr_array_foreach(folders, (GFunc)(void (*)(void))check_folder, NULL);
		}
		chosen = axis_music_soulseek_folders_choose(answers, &wanted, &judge, NULL);
		MUST(chosen->len <= AXIS_MUSIC_SOULSEEK_MAX_FOLDERS);
		for (i = 0; i < chosen->len; i++) {
			MUST(((const AxisMusicSoulseekFolder *)g_ptr_array_index(chosen, i))->code == NULL);
			check_taken(g_ptr_array_index(chosen, i));
		}
		break;
	}
	case '1': {
		g_autoptr(GPtrArray) listings = axis_slskd_parse_listing(text, length);
		g_autoptr(AxisMusicSoulseekFolder) offered = axis_music_soulseek_folder_read("ann_example",
			"Music\\Bo Sample\\Copperfen Nights",
			"[{\"disc\":0,\"folder\":\"Music\\\\Bo Sample\\\\Copperfen Nights\",\"separator\":\"\\\\\"}]",
			"[{\"name\":\"01 - Lanternfall.mp3\",\"part\":0,\"size\":7240000}]");
		g_autoptr(AxisMusicSoulseekFolder) listed = NULL;

		MUST(offered != NULL);
		if (listings == NULL)
			break;
		listed = axis_music_soulseek_folder_listed(offered, listings, &wanted);
		check_folder(listed);
		if (listed->code == NULL)
			check_taken(listed);
		break;
	}
	default: {
		g_auto(GStrv) lines = g_strsplit(text, "\n", 2);
		g_autoptr(AxisMusicSoulseekFolder) stored = NULL;

		if (lines[0] == NULL || lines[1] == NULL)
			break;
		stored = axis_music_soulseek_folder_read("ann_example", "Music\\Copperfen Nights", lines[0], lines[1]);
		if (stored != NULL) {
			g_autoptr(GBytes) bytes = axis_music_soulseek_folder_description(stored, NULL);

			MUST(bytes != NULL);
		}
		break;
	}
	}
	return 0;
}
