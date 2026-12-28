-- 20261227060000_music_recognize_editions_again.sql - recognition's album
-- folders checked again under the rule of another edition of the same album
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 4; design.md section 11, "As built after the
-- first folders of a real collection", rule 5, the owner's decision of
-- 2026-12-27.)  A folder whose tags name a release its files do not fit
-- cleanly (one track 11 to 20 seconds off, or one file that is no track of
-- it) while another release of the same album fits every file cleanly is
-- now sure for that release, with the code edition_other and a sentence
-- that names the edition the tags name.  Before, it was asked about with
-- the code release_other.  So:
--
--  - music_disk_unit: every album folder that waits for a person (asked)
--    with the code release_other, that no person answered or searched for
--    and that the index has, is pending again, with nothing of its last
--    outcome kept: recognition checks it again on its next pass.  What its
--    files said stays (files_read): they are not read again.  Looking again
--    asks MusicBrainz again: one look-up of the release its tags name; the
--    releases of an album Axis holds already are not fetched again.  A
--    person's answer or search (decided_by, answer_title_id, search_album)
--    is never undone: such a folder is left as it is.  A folder whose files
--    fit no edition cleanly, or another album, is asked about again as
--    before.  Every other folder is left as it is.
--
-- No column and no check changes: the code edition_other is of the form
-- that the check music_disk_unit_form takes already (lower-case letters
-- and underscores), and only recognition writes it.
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
	AND u.state = 'asked'
	AND u.code COLLATE "C" = 'release_other'
	AND u.decided_by IS NULL
	AND u.answer_title_id IS NULL
	AND u.search_album IS NULL
	AND u.gone_at IS NULL;
