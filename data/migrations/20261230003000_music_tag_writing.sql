-- 20261230003000_music_tag_writing.sql - an album whose files a run of Fix tags writes
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 6, task 8.6: I1 of design.md section 13.)  Two
-- states of music_tag_album more: 'writing', while a run of Fix tags writes
-- the album's files, and 'putting_back', while it puts back those it wrote.
-- An import of the album waits while either is there.  Nothing sets them yet:
-- the run comes with task 8.7, and with it the other states of a run.
--
-- On a live database: the check is made anew under ACCESS EXCLUSIVE on
-- music_tag_album, and reads its rows once, a row for each album of each
-- plan.  Every row meets it, since it allows more than the one before.
-- Nothing is rewritten.

ALTER TABLE music_tag_album DROP CONSTRAINT music_tag_album_state;
ALTER TABLE music_tag_album ADD CONSTRAINT music_tag_album_state CHECK (state IN ('to_compare', 'planned', 'left',
	'skipped', 'failed', 'writing', 'putting_back')
	AND (state IN ('to_compare', 'failed')) = (compared_at IS NULL)
	AND (state = 'left') = (reason IS NOT NULL)
	AND (reason IS NULL OR reason ~ '^[a-z0-9_]{1,40}$'));
