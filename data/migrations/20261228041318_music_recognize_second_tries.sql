-- 20261228041318_music_recognize_second_tries.sql - recognition's album
-- folders that no search found an album for, checked again with the second
-- tries
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 4; design.md section 11, rule 6.)  When the
-- searches for a folder's tags and names find nothing, Axis now makes up to
-- three others (without the edition, by the folders' names without theirs,
-- and for the words in any order), and it reads two more shapes of a
-- folder's name.  An album that has no official release of sound alone is
-- now compared by the releases it has, when no other album fits.
-- So:
--
--  - music_disk_unit: every album folder not recognized with the code
--    no_match, and every one not recognized because MusicBrainz listed no
--    tracks for the albums found (the code far with no distance, which no
--    other reason leaves), that no person answered or searched for and that
--    the index has, is pending again, with nothing of its last outcome
--    kept: recognition checks it again on its next pass, once.  What its
--    files said stays (files_read): they are not read again.  Looking again
--    asks MusicBrainz again, at most five searches for a folder that stays
--    not recognized.  A person's answer or search (decided_by,
--    answer_title_id, search_album) is never undone: such a folder is left
--    as it is.  Every other folder is left as it is.
--
-- No column and no check changes.
--
-- Locks: the UPDATE takes ROW EXCLUSIVE on music_disk_unit and locks the
-- rows it changes.  Nothing is rewritten.  Axis runs its migrations at its
-- start, before it serves or recognizes, so only another program reading
-- this table waits.

-- ── The folders checked again ───────────────────────────────────────

UPDATE music_disk_unit u SET state = 'pending', code = NULL, reason = NULL, candidates = '{}', title_id = NULL,
	release_id = NULL, album_id = NULL, distance = NULL, worst = NULL, asked_at = NULL, looked_at = NULL,
	retry_after = NULL, attempts = 0, problem = NULL, others = 0
WHERE u.kind = 'album'
	AND u.state = 'not_recognized'
	AND (u.code COLLATE "C" = 'no_match' OR (u.code COLLATE "C" = 'far' AND u.distance IS NULL))
	AND u.decided_by IS NULL
	AND u.answer_title_id IS NULL
	AND u.search_album IS NULL
	AND u.gone_at IS NULL;
