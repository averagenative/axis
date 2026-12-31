-- 20261231063951_music_tag_go_on.sql - a run of Fix tags that goes on after it
-- was stopped
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 6, task 8.17; design.md section 13, A run, and one
-- file's write.)  A run that goes on is the same row of music_tag_run, so that
-- its undo is still one undo.
--
--  - music_tag_run.gone_on, gone_on_by, gone_on_at: how often a person had it go
--    on, who did last, and when.
--  - music_tag_run.left_albums: how many albums it had not come to when it
--    ended; empty for a run that ended before this migration, of which nobody
--    knows it, so that it does not go on.  left_out: how many of those were not
--    taken up again when it went on, since they had changed.
--  - music_tag_album.left_by: the run that ended before it came to the album.
--    The album is not confirmed any more (its run_id is empty), and the next
--    confirmation that takes it, of that run or of another, empties this.
--
-- On a live database: columns that no row is written again for (each is empty,
-- or has a constant default), under ACCESS EXCLUSIVE on music_tag_run and
-- music_tag_album, and an index of the few albums that a run left.

ALTER TABLE music_tag_run
	ADD COLUMN gone_on     integer NOT NULL DEFAULT 0,
	ADD COLUMN gone_on_by  text,
	ADD COLUMN gone_on_at  timestamptz,
	ADD COLUMN left_albums integer,
	ADD COLUMN left_out    integer NOT NULL DEFAULT 0,
	ADD CONSTRAINT music_tag_run_gone_on CHECK (gone_on >= 0 AND left_albums >= 0 AND left_out >= 0
		AND (gone_on = 0) = (gone_on_at IS NULL) AND (gone_on = 0) = (gone_on_by IS NULL)
		AND char_length(gone_on_by) BETWEEN 1 AND 200);

-- (Not in one step: the runs that are there keep it empty.)
ALTER TABLE music_tag_run ALTER COLUMN left_albums SET DEFAULT 0;

ALTER TABLE music_tag_album
	ADD COLUMN left_by bigint REFERENCES music_tag_run (id) ON DELETE SET NULL,
	ADD CONSTRAINT music_tag_album_left_by CHECK (left_by IS NULL OR run_id IS NULL);

CREATE INDEX music_tag_album_left_by ON music_tag_album (left_by) WHERE left_by IS NOT NULL;
