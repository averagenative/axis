/*
 * axis-import-album.c - the run of an album: the audio files of a download,
 * and its owner's decision on them, as plans of the files to file
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 1c.)  An owner with album_decide() (the Music
 * module) imports a download of an album as a whole: the run walks it as
 * every run does (axis-import-walk.c: no link is followed, no archive is
 * unpacked, at most AXIS_IMPORT_WALK_DEPTH levels and AXIS_IMPORT_MAX_FILES
 * files), gives every file whose name is an audio file's the kind
 * AXIS_IMPORT_FILE_AUDIO, probes those, and asks the owner what becomes of
 * the download.  The owner matches the files to a release of the album and
 * answers with the files to file, each with the folders and the name it
 * goes to (made from the album's metadata, never from the download), or a
 * hold for a person, or a refusal.  The files it takes are then placed file
 * by file as a series' episodes are (run_units() in axis-import-run.c),
 * through the volume write layer and never over a file.
 *
 * What blocks, and whether a person may import it anyway:
 *
 *  - a hold (the owner's code, "music_part", "music_near"): yes, and the
 *    owner is asked again with the code among the overrides.
 *  - nothing_wanted (the album has every song the download holds): no.
 *  - a refusal ends the import dismissed with the reason "refused": the
 *    follow-up of the acquisition layer puts the release on the album's
 *    blocklist and looks for the next best (axis-acquire-follow.c).
 */

#include "import/axis-import-private.h"

#include <string.h>

/* The extensions of the audio files the run of an album reads. */
static const gchar *const audio_extensions[] = {
	".flac", ".mp3", ".m4a", ".aac", ".alac", ".ogg", ".oga", ".opus", ".wav", ".wv", ".ape", ".aif", ".aiff",
	".wma", ".mka", NULL
};

gboolean
axis_import_audio_extension(
	const gchar *name,
	gsize        length
){
	g_autofree gchar *ext = NULL;
	guint i;

	if (name == NULL)
		return FALSE;
	ext = axis_import_extension(name, length);
	if (ext == NULL)
		return FALSE;
	for (i = 0; audio_extensions[i] != NULL; i++) {
		if (strcmp(ext, audio_extensions[i]) == 0)
			return TRUE;
	}
	return FALSE;
}

void
axis_import_album_track_free(AxisImportAlbumTrack *track)
{
	if (track == NULL)
		return;
	axis_import_unit_free(track->unit);
	g_free(track->quality_text);
	g_free(track);
}

void
axis_import_album_verdict_init(AxisImportAlbumVerdict *verdict)
{
	memset(verdict, 0, sizeof(*verdict));
	verdict->tracks = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_album_track_free);
}

void
axis_import_album_verdict_clear(AxisImportAlbumVerdict *verdict)
{
	if (verdict == NULL)
		return;
	g_clear_pointer(&verdict->tracks, g_ptr_array_unref);
	g_clear_pointer(&verdict->text, g_free);
	g_clear_pointer(&verdict->record, g_free);
	memset(verdict, 0, sizeof(*verdict));
}

void
axis_import_album_kinds(GPtrArray *found)
{
	guint i;

	for (i = 0; i < found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(found, i);

		if (f->type == AXIS_IMPORT_FOUND_FILE && f->kind == AXIS_IMPORT_FILE_OTHER && f->name != NULL &&
		    axis_import_audio_extension(f->name, strlen(f->name)))
			f->kind = AXIS_IMPORT_FILE_AUDIO;
	}
}

static AxisImportFound *
found_at(
	GPtrArray *found,
	gint       position
){
	guint i;

	for (i = 0; i < found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(found, i);

		if (f->position == position)
			return f;
	}
	return NULL;
}

/* Every audio file not taken gets @code's reason (none for a file taken). */
static void
mark_audio(
	GPtrArray   *found,
	const gchar *code,
	gboolean     overridable,
	const gchar *text
){
	guint i;

	for (i = 0; i < found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(found, i);

		if (f->kind != AXIS_IMPORT_FILE_AUDIO || f->accepted)
			continue;
		axis_import_found_reason(f, code, overridable, "%s", text);
	}
}

void
axis_import_album_decide(
	const AxisImportExpect *expect,
	GPtrArray              *found,
	AxisImportUnitsVerdict *verdict
){
	g_autoptr(GArray) files = g_array_new(FALSE, TRUE, sizeof(AxisImportAlbumFile));
	g_autoptr(GPtrArray) shown = g_ptr_array_new_with_free_func(g_free);
	AxisImportAlbumVerdict said;
	guint i;

	memset(verdict, 0, sizeof(*verdict));
	verdict->plans = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_plan_free);
	verdict->blockers = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_reason_free);
	for (i = 0; i < found->len; i++) {
		AxisImportFound *f = g_ptr_array_index(found, i);
		AxisImportAlbumFile file;

		f->unit_of = -1;
		f->role = NULL;
		f->accepted = FALSE;
		g_clear_pointer(&f->reasons, g_ptr_array_unref);
		if (f->type != AXIS_IMPORT_FOUND_FILE || f->kind == AXIS_IMPORT_FILE_IGNORED)
			continue;
		memset(&file, 0, sizeof(file));
		file.position = f->position;
		file.kind = f->kind;
		/* (As text to read: the owner never builds a name from them.) */
		g_ptr_array_add(shown, g_utf8_make_valid(f->dir != NULL ? f->dir : "", -1));
		file.dir = g_ptr_array_index(shown, shown->len - 1);
		g_ptr_array_add(shown, g_utf8_make_valid(f->name != NULL ? f->name : "", -1));
		file.name = g_ptr_array_index(shown, shown->len - 1);
		file.size = f->size;
		file.probed = f->probed;
		file.probe_ok = f->probe_ok;
		file.probe_text = f->probe_text;
		file.media = f->media;
		g_array_append_val(files, file);
	}
	axis_import_album_verdict_init(&said);
	expect->owner->album_decide(expect->owner_data, expect->target, (const AxisImportAlbumFile *)(gpointer)files->data,
		files->len, expect->overrides, &said);
	verdict->left = said.left;
	verdict->record = g_steal_pointer(&said.record);
	if (said.outcome == AXIS_IMPORT_ALBUM_TAKE) {
		for (i = 0; i < said.tracks->len; i++) {
			AxisImportAlbumTrack *track = g_ptr_array_index(said.tracks, i);
			AxisImportFound *f = found_at(found, track->position);
			AxisImportPlan *plan;

			/* (Only an audio file, once, with every name it goes to.) */
			if (f == NULL || f->kind != AXIS_IMPORT_FILE_AUDIO || f->accepted || track->unit == NULL ||
			    track->unit->album_artist == NULL || track->unit->album_folder == NULL ||
			    track->unit->album_file == NULL)
				continue;
			f->role = "track";
			f->accepted = TRUE;
			plan = g_new0(AxisImportPlan, 1);
			plan->found = f;
			plan->unit = g_steal_pointer(&track->unit);
			plan->quality = AXIS_QUALITY_UNKNOWN;
			plan->quality_text = g_steal_pointer(&track->quality_text);
			g_ptr_array_add(verdict->plans, plan);
		}
		if (verdict->plans->len > 0) {
			mark_audio(found, "album_has", FALSE, "Left in the download: the album has this song already.");
			axis_import_album_verdict_clear(&said);
			return;
		}
		/* (An owner that took nothing: nothing to import.) */
		g_free(said.text);
		said.text = g_strdup("No file of the download is a song the album lacks.");
		said.outcome = AXIS_IMPORT_ALBUM_BLOCK;
		said.code = "nothing_wanted";
	}
	if (said.outcome == AXIS_IMPORT_ALBUM_REFUSE) {
		verdict->refused = TRUE;
		verdict->code = "refused";
		verdict->summary = g_strdup(said.text != NULL ? said.text : "The download is not this album.");
		mark_audio(found, "refused", FALSE, verdict->summary);
		axis_import_album_verdict_clear(&said);
		return;
	}
	verdict->blocked = TRUE;
	verdict->code = said.code != NULL ? said.code : "nothing_wanted";
	verdict->summary = g_strdup(said.text != NULL ? said.text : "No file of the download can be filed.");
	g_ptr_array_add(verdict->blockers, axis_import_reason_new(verdict->code, verdict->summary,
		said.outcome == AXIS_IMPORT_ALBUM_HOLD));
	mark_audio(found, verdict->code, said.outcome == AXIS_IMPORT_ALBUM_HOLD, verdict->summary);
	axis_import_album_verdict_clear(&said);
}
