-- 20261231015435_music_move_waits.sql - what an album of Rename albums waits
-- for, beside why it goes back
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 8, task 8.12; design.md section 13, Names and
-- folders.)
--
--  - music_move_album.waits_for: in words, what the album waits for now (its
--    disk, a scan of it, another action).  Until this migration those words took
--    the place of said, which says what the album's reason is about: the song
--    that was lost was told nowhere once the album had to wait on its way back.
--    An album that is 'part_moved' and still waits was not reached since: Axis
--    puts it back when it can.
--
-- On a live database: one column without a default, and a check of it that
-- every row meets, both under ACCESS EXCLUSIVE on music_move_album.

ALTER TABLE music_move_album
	ADD COLUMN waits_for text,
	ADD CONSTRAINT music_move_album_waits_for CHECK (char_length(waits_for) BETWEEN 1 AND 1000);
