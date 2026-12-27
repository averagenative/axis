-- 20261227013000_music_recognize_far_again.sql - recognition's album
-- folders whose files carry a recording id checked again under the rule of
-- a stale recording id
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 4; design.md section 11, "As built after the
-- first folders of a real collection".)  A file's recording id that is not
-- the one MusicBrainz now gives its track (MusicBrainz merges recordings
-- and points tracks at others, so ids in tags go stale) no longer counts
-- against the file when its title, its disc and number and its length say
-- it is that track: before, it weighed 10 of the pair's 16, and one such
-- file made a folder far off and not recognized.  So a folder asked about,
-- or not recognized, whose files carry recording ids may come out
-- otherwise:
--
--  - music_disk_unit: every album folder that waits for a person (asked) or
--    was not recognized, for one of the reasons the rule can change (extra,
--    far, near, release_other, tags_other, two_groups), that no person
--    answered or searched for, that the index has, and a file of which
--    carries a recording id (music_disk_file.recording_id), is pending
--    again, with nothing of its last outcome kept: recognition checks it
--    again on its next pass.  What its files said stays (files_read): they
--    are not read again.  Looking again asks MusicBrainz again: one look-up
--    of the release for a folder whose tags name one, a search for one
--    whose tags do not; the releases of an album Axis holds already are not
--    fetched again.  A person's answer or search (decided_by,
--    answer_title_id, search_album) is never undone: such a folder is left
--    as it is.  A folder whose files carry no recording id, and a folder
--    Axis is sure of, are left as they are.
--
-- Locks: the UPDATE takes ROW EXCLUSIVE on music_disk_unit and locks the
-- rows it changes, and reads music_disk_file.  Nothing is rewritten.  Axis
-- runs its migrations at its start, before it serves or recognizes, so only
-- another program reading these tables waits.

-- ── The folders checked again ───────────────────────────────────────

UPDATE music_disk_unit u SET state = 'pending', code = NULL, reason = NULL, candidates = '{}', title_id = NULL,
	release_id = NULL, album_id = NULL, distance = NULL, worst = NULL, asked_at = NULL, looked_at = NULL,
	retry_after = NULL, attempts = 0, problem = NULL, others = 0
WHERE u.kind = 'album'
	AND u.state IN ('asked', 'not_recognized')
	AND u.code COLLATE "C" IN ('extra', 'far', 'near', 'release_other', 'tags_other', 'two_groups')
	AND u.decided_by IS NULL
	AND u.answer_title_id IS NULL
	AND u.search_album IS NULL
	AND u.gone_at IS NULL
	AND EXISTS (SELECT 1 FROM music_disk_file m WHERE m.file_id = ANY (u.file_ids) AND m.recording_id IS NOT NULL);
