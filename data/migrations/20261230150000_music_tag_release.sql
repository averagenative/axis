-- 20261230150000_music_tag_release.sql - the room that a run of Fix tags found
-- on each disk, and what its release pass looks for
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 6, task 8.8; design.md section 13, Room on the disk,
-- and Fix tags' originals, and their release.)
--
--  - music_tag_run_disk: a disk that a run writes on.  room: the bytes free on
--    it beyond what imports leave free, when the run first came to it, with
--    what Fix tags itself held there counted as free.  The run keeps a share of
--    that in originals.  paused: the run begins no album there now, since
--    something else took the room that was left to it.
--  - An index for the originals whose period may be over.
--
-- On a live database: a new table, and an index over the files that a run
-- wrote (one row a file), built while music_tag_file takes no writes.

CREATE TABLE music_tag_run_disk (
	run_id    bigint  NOT NULL REFERENCES music_tag_run (id) ON DELETE CASCADE,
	volume_id bigint  NOT NULL REFERENCES volume (id) ON DELETE CASCADE,
	room      bigint  NOT NULL,
	paused    boolean NOT NULL DEFAULT false,

	PRIMARY KEY (run_id, volume_id),
	CONSTRAINT music_tag_run_disk_room CHECK (room >= 0)
);

CREATE INDEX music_tag_run_disk_volume ON music_tag_run_disk (volume_id);

CREATE INDEX music_tag_file_original ON music_tag_file (original_until) WHERE original_until IS NOT NULL;
