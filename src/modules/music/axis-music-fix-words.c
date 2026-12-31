/*
 * axis-music-fix-words.c - Fix tags: what the codes of a plan mean, in words
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 6, task 8.5; design.md section 13.)  A comparison
 * stores codes: why an album is left out, why a file is left as it is, why a
 * value is kept or goes, and which field a value is of.  The pages say them
 * in the words below and never show a code alone.  tests/test-music-fix.c
 * goes through every code that the comparison and the tag writer have.
 */

#include "modules/music/axis-music.h"
#include "modules/music/axis-music-private.h"

#include <string.h>

typedef struct
{
	const gchar *code;
	const gchar *words;
} Words;

/* Why an album is left out: a sentence, with what a person can do. */
static const Words album_reasons[] = {
	{ "no_songs", "It has no song in your library." },
	{ "import_running", "An import of it was running. Compare it again once the import is done." },
	{ AXIS_MUSIC_REPLACING_CODE, "Its files are being replaced with those of a download. Compare it again once that import has "
	  "ended, or once you dismissed it." },
	/* (Of a comparison by an earlier version, which read no file then.) */
	{ "storage_read_only", "Read-only storage was on, and Axis read no file of it. Compare it again." },
	{ "folder_not_sure", "Axis is not sure that its folder holds this album. Music on disk asks you which album it "
	  "is." },
	{ "several_releases", "Its songs are matched to more than one release." },
	{ "no_track", "None of its songs is matched to a track of a release." },
	{ "changed_since_scan", "A file of it changed since the last scan. Scan its library folder, and then compare the "
	  "album again." },
	{ "chosen_not_matched", "Its songs are matched to another release than the one chosen for it." },
	/* (What the pages work out of a comparison, and no row stores.) */
	{ "skipped", "A person skips it." },
	{ "was_skipped", "A person skipped it when it was compared, and does not now. Compare it again." },
	{ "file_left", "It has a file that Axis cannot write. A run writes a whole album or none of it, so that a player does "
	  "not show the album as two." },
	/* (What a run says of an album that it did not write.) */
	{ "compared_again", "It was compared again before the run came to it. The newer comparison says what a run would "
	  "write now." },
	{ "changed_since_plan", "It changed since its plan. Compare it again." },
	{ "renamed_in_part", "Rename albums could give its files only some of their names. Once each file has a name of its own "
		"again, compare it again." },
	{ "track_not_sure", "Nothing in one of its files says by itself that the file is the track that Axis takes it for, and "
	  "the write would give it that track's title or number." },
	{ "compared_before", "An earlier version of Axis compared it, which did not record what a write needs. Compare it "
	  "again." },
	{ "several_disks", "Its files are on more than one disk." },
	{ "root_removed", "Its library folder was removed from Axis." },
	{ "never_fits", "There is not room on its disk to write this album beside its originals." },
	{ "share_full", "The originals that Fix tags keeps took up its share of the room on the disk, and too many of them have no "
	  "end to their time, because their albums are written only in part or wait for your answer, or because a song is not as it should be. Nothing of the album was "
	  "written. Decide about those albums, or about the originals that Axis keeps, which Tag plans leads to, or raise the "
	  "share in Music settings, and compare it again." },
	{ "not_reached", "Its disk or its folder could not be reached after the run was stopped. Some of its files may have the "
	  "new tags, and some may be the originals." },
	{ "nothing_left", "Nothing of the fields that you ticked would change in it." },
	{ "switched_off", "Fix tags was switched off while the album was written." },
	{ "undo_in_part", "Its undo came to a file that could not go back." },
	{ "keep_changed", "What a person keeps in it changed since it was compared. Compare it again." },
	/* (Of an undo by the values, and why there is none.) */
	{ "undo_not_written", "The run has not written it, or its undo is made already." },
	{ "undo_running", "An undo of it goes on. Wait until it is done." },
	{ "undo_later_run", "A later run wrote it again. Undo that one first." },
	{ "undo_held", "Axis still keeps an original of it, and writes old values only once it keeps none. The undo of the "
	  "run puts originals back." },
	{ "undo_nothing_left", "None of the songs that the run wrote is there any more with the new tags." },
	{ "undo_skipped", "A person skips it. Take that back on the page of its tags first." },
	{ NULL, NULL }
};

/* Why a file is left as it is. */
static const Words file_reasons[] = {
	{ "no_track", "It is not matched to a track of the album's release" },
	{ "another_track", "Its tags are those of another track of the album, so it may be matched to the wrong one" },
	{ "not_there", "It is not where the last scan saw it" },
	{ "library_mode", "Its library folder is not one that Axis keeps" },
	{ "downloads", "It is in a download client's folder" },
	{ "converting", "It is being converted" },
	{ "hard_link", "It has another hard link" },
	{ "disk_read_only", "Its disk is mounted read-only" },
	{ "filesystem", "Axis cannot keep other programs from writing into it during a write on this disk" },
	{ "folder_not_writable", "Axis may not write into its folder" },
	{ "read_only", "It is read-only" },
	{ "owner", "Axis could not give a new file its owner" },
	{ "no_lease", "Axis cannot hold a lease on it, which keeps other programs from it during a write" },
	{ "integrity", "It has an integrity record (IMA or EVM) that a new file cannot keep" },
	{ "unreadable", "Axis may not read it" },
	{ "format", "It is not an MP3 or FLAC file" },
	{ "changing", "It changed while Axis compared it" },
	{ "another_file", "It is not the file that the run wrote: it was replaced since, or its audio is another" },
	{ "another_album", "It is in another album of Axis now, and the undo of this album leaves it as it is" },
	{ "tag_version_changed", "Its tag is of another version of ID3v2 than when the run wrote it. Axis puts an old value back as "
	  "it was, and does not make it one of another version" },
	{ "old_values_unusable", "The old values that Axis recorded cannot be written into it" },
	{ "undo_too_large", "Its tags are larger than Axis keeps for an undo" },
	/* (The writer's refusals, axis_music_tag_refusal_name().) */
	{ "id3v22", "It has an ID3v2.2 tag" },
	{ "unsynchronised", "Its tag is unsynchronised" },
	{ "extended_header", "Its tag has an extended header" },
	{ "footer", "Its tag has a footer" },
	{ "tag_flags", "Its tag is marked as experimental, or in a way that Axis does not know" },
	{ "frame_flags", "A part of its tag is compressed, encrypted or packed in another way" },
	{ "plain_size_24", "Its ID3v2.4 tag gives frame sizes as ID3v2.3 does" },
	{ "aspi_seek", "It has an ASPI or SEEK frame" },
	{ "junk_before_audio", "There are bytes before its first audio frame" },
	{ "second_tag", "It has a second ID3v2 tag" },
	{ "tag_at_end", "It has an ID3v2 tag at its end" },
	{ "too_large", "Its tags are too large" },
	{ "too_many_items", "Its tags have too many entries" },
	{ "no_audio", "Axis found no audio after its tags" },
	{ "flac_id3_before", "It is a FLAC file with an ID3v2 tag before it" },
	{ "flac_padding", "Its FLAC padding is not all zeros" },
	{ "flac_blocks", "Its FLAC blocks are not as the format has them" },
	{ "not_mp3_or_flac", "Its bytes are not those of an MP3 or FLAC file" },
	{ "other", "Its tag is damaged, or not as its format has it" },
	{ "stopped", "Reading it was stopped" },
	{ "read_failed", "It could not be read" },
	{ "written_unreadable", "The new file could not be read back from its disk" },
	{ "write_failed", "A new file could not be written" },
	{ "region_changed", "Its tags changed after Axis compared it" },
	{ "proof_size", "A new file would not have the size that it must have" },
	{ "proof_audio_start", "Axis finds the start of its audio at two places" },
	{ "proof_source_region", "Its tags were not the same when they were read again" },
	{ "proof_items", "A new file would not keep every entry of its tags" },
	{ "proof_values", "A new file would not have the values that Axis writes" },
	{ "proof_audio", "A new file would not have the same audio" },
	/* (The volume layer's, axis_volume_written_refusal_name().) */
	{ "no_checksum", "A new file was not proven" },
	{ "readback_empty", "The new file was empty when it was read back from its disk" },
	{ "readback_changed", "The new file changed before it was read back from its disk" },
	{ "readback_differs", "The new file was not the same when it was read back from its disk" },
	/* (What a run says of a file that it did not write, or left.) */
	{ "stale", "It changed since it was compared" },
	{ "stale_song", "Its song or its place changed since it was compared" },
	{ "no_evidence", "Nothing in the file itself says that it is the track that Axis takes it for" },
	{ "kept_open", "Another program keeps it open for writing" },
	{ "opened_during", "Another program opened it for writing during the write" },
	{ "changed_during", "It changed during the write" },
	{ "link_during", "It got another hard link during the write" },
	{ "new_file_opened", "Another program opened Axis's new file during the write" },
	{ "attributes_not_kept", "Its attributes could not be kept" },
	{ "song_replaced", "Another program replaced the song during the write" },
	{ "original_written", "Another program wrote into its original during the write" },
	{ "both_changed", "The song and its original both changed during the write" },
	{ "damaged", "It was damaged when the power was cut" },
	{ "damaged_gone", "It was damaged when the power was cut, and its original is gone" },
	{ "original_gone", "Its original is no longer in the recycle folder" },
	{ "original_changed", "Its original in the recycle folder is not the file that Axis kept" },
	{ "original_damaged", "Its original lost some of its bytes when the power was cut" },
	{ "written_since", "Another program wrote into it as Axis put it back, so it is not quite the file that it was" },
	{ "changed_since", "It changed after Axis wrote it" },
	{ "temp_foreign", "Another file has the temporary name that Axis writes it under" },
	{ "names_changed", "Its names are not as Axis left them" },
	{ "read_error", "It could not be read whole. Its disk may have damaged sectors" },
	{ "disk_error", "Its disk refused the write" },
	{ "not_reached", "Its disk or its folder could not be reached after the run was stopped" },
	{ "root_removed", "Its library folder was removed from Axis" },
	{ "not_there_now", "Its disk or its folder cannot be read now" },
	{ "import_running", "An import of the album is running" },
	{ AXIS_MUSIC_REPLACING_CODE, "The album's files are being replaced with those of a download. Undo this once that import has ended, "
	  "or once you dismissed it" },
	{ "renamed_in_part", "Rename albums could give the album's files only some of their names" },
	{ "later_run", "A later run wrote the album again" },
	{ "no_space", "Its disk is full" },
	{ "flush_failed", "Its disk did not confirm the write" },
	/* (Why its original is kept, when the look before its removal found that the
	 * song is not as it should be.) */
	{ "song_gone", "The song is gone from its place" },
	{ "song_unknown", "Another file has the song's name, and no scan has seen it yet" },
	{ "song_changed", "The song is not the audio of its original where a player finds it. The song can be damaged, or "
	  "a program changed more than its tags, such as its volume" },
	{ "song_damaged", "The song is damaged, although no program wrote into it" },
	{ "song_elsewhere", "The song is on another disk now, or in no library folder" },
	{ "not_opened", "Axis cannot open the song, its folder or its original, although their disk answers. A symbolic link in the "
	  "path, the rights of the folder or a damaged part of the disk can be the cause" },
	{ "undone_changed", "The song that an undo put back no longer has its audio, so this file, which Axis wrote before the undo, can "
	  "be the only good copy" },
	{ "record_gone", "Axis no longer knows which song it is the original of" },
	{ "no_exchange", "Its disk cannot exchange the names of two files" },
	{ NULL, NULL }
};

/* Why a value is kept, or goes: after "Kept: " or "Removed: ". */
static const Words whys[] = {
	{ "person", "you keep this field" },
	{ "outlier", "its length is not its track's; it may be another version" },
	{ "several_values", "the file names several artists" },
	{ "more_precise", "the file's date says as much, or more" },
	{ "too_long", "Axis does not have the whole value" },
	{ "no_total", "Axis does not know the total" },
	{ "editions_differ", "the editions differ" },
	{ "not_sure", "Axis is not sure of the edition" },
	{ "written_once", "a file needs this once, and this one has it more than once" },
	{ "other_release", "it is another release's" },
	/* (Of an undo by the values.) */
	{ "changed_since", "it changed after the run wrote it" },
	{ "later_run", "a later run wrote it; undo that one first" },
	{ "not_stored", "that run did not record all of the old value, and the file does not have it any more" },
	{ "now_too_large", "it holds more now than Axis keeps for an undo" },
	{ "not_before", "the song did not have it before the run" },
	{ NULL, NULL }
};

static const Words fields[] = {
	{ "title", "Title" },
	{ "artist", "Artist" },
	{ "album_artist", "Album artist" },
	{ "album", "Album" },
	{ "track", "Track number" },
	{ "track_total", "Number of tracks" },
	{ "disc", "Disc number" },
	{ "disc_total", "Number of discs" },
	{ "date", "Date" },
	{ "original_date", "Original date" },
	{ "release_id", "MusicBrainz id of the release" },
	{ "group_id", "MusicBrainz id of the album" },
	{ "recording_id", "MusicBrainz id of the recording" },
	{ "release_track_id", "MusicBrainz id of the track" },
	{ "artist_id", "MusicBrainz ids of the artist" },
	{ "album_artist_id", "MusicBrainz ids of the album artist" },
	{ "release_type", "Release type" },
	{ "release_status", "Release status" },
	{ "media", "Medium" },
	{ "barcode", "Barcode" },
	{ "catalogue", "Catalogue number" },
	{ "label", "Label" },
	{ "compilation", "Compilation" },
	{ "release_country", "Release country" },
	{ "asin", "ASIN" },
	{ "script", "Script" },
	{ "disc_id", "Disc id" },
	{ NULL, NULL }
};

static const gchar *
words_of(
	const Words *list,
	const gchar *code
){
	for (; code != NULL && list->code != NULL; list++) {
		if (strcmp(list->code, code) == 0)
			return list->words;
	}
	return NULL;
}

const gchar *
axis_music_fix_album_reason_words(const gchar *code)
{
	return words_of(album_reasons, code);
}

const gchar *
axis_music_fix_file_reason_words(const gchar *code)
{
	return words_of(file_reasons, code);
}

const gchar *
axis_music_fix_why_words(const gchar *code)
{
	return words_of(whys, code);
}

const gchar *
axis_music_fix_field_words(const gchar *name)
{
	return words_of(fields, name);
}
