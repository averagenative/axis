-- 20261226090000_music_tags_at_import.sql - a song's tags written at its
-- import, and why a song was filed without them
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 1c's tags.)  While "Write tags at import" is on,
-- the import's copy of an MP3 or FLAC song is the file that Axis's own tag
-- writer wrote (design.md section 8): it reads the download's file and
-- writes the song's temporary name in the album's folder, and the file it
-- wrote takes the song's name once it is proven (its audio and every tag it
-- does not own the download's bytes) and read back from the disk with the
-- SHA-256 of what was proven.  So:
--
--  - import_file.tagged: the file placed is the one written with tags (its
--    row's mode is then 'copy' or 'move_copy', and its checksum that of the
--    written file), so that a run taken up again records it as tagged.
--  - import_file.untagged: why a song whose tags were asked for was placed
--    as it came (Axis does not write its format or its tags, or the written
--    file did not pass the proof or the reading back), in a sentence.
--  - import_file.dest_size: the size of the file placed, when it is not the
--    download's file's (a written file): the deletion of the download's file
--    after a move looks for the library's file of this size.
--  - music_file.tags_note: why a song was filed without Axis's tags (its
--    tags 'own'), for the album's page; NULL when the setting was off or the
--    file came otherwise.
--
-- On a live database: ADD COLUMN holds an ACCESS EXCLUSIVE lock (no reads,
-- no writes) on import_file and on music_file until the commit.  Nothing is
-- rewritten: the one default (false) is a constant, which PostgreSQL keeps
-- without rewriting the table.  The check of a new column may read its
-- table once while the lock is held (every row has it NULL), which for
-- import_file grows with the imports Axis has kept.  Axis runs its
-- migrations at its start, before it serves or imports.

ALTER TABLE import_file ADD COLUMN tagged boolean NOT NULL DEFAULT false;
ALTER TABLE import_file ADD COLUMN untagged text CONSTRAINT import_file_untagged CHECK (untagged IS NULL
	OR char_length(untagged) BETWEEN 1 AND 1000);
ALTER TABLE import_file ADD COLUMN dest_size bigint CONSTRAINT import_file_dest_size CHECK (dest_size IS NULL
	OR dest_size >= 0);

ALTER TABLE music_file ADD COLUMN tags_note text CONSTRAINT music_file_tags_note CHECK (tags_note IS NULL
	OR char_length(tags_note) BETWEEN 1 AND 1000);
