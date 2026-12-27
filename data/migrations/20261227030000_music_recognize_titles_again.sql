-- 20261227030000_music_recognize_titles_again.sql - recognition's album
-- folders checked again under the rule of a title close to its track's
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 4; design.md section 11, "As built after the
-- first folders of a real collection", rule 4.)  A file's title tag that
-- differs slightly from MusicBrainz's title of its track (a space more or
-- less, one letter mistyped) is now taken as the track's when the file's
-- number (on its disc, when it states one) and its length within the plain
-- grace are the track's; the multiplication sign is read as the letter x;
-- MusicBrainz's titles of a track whose title is not known ("[untitled]",
-- "[unknown]", "[no title]") are one title; and a title of signs alone is
-- the same as the same text.  Before, one or two such files made a folder
-- asked about, and three made it not recognized.  So a folder asked about,
-- or not recognized, may come out otherwise, whether its files carry
-- recording ids or not:
--
--  - music_disk_unit: every album folder that waits for a person (asked) or
--    was not recognized, for one of the reasons the rule can change (extra,
--    far, near, release_other, tags_other), that no person answered or
--    searched for and that the index has, is pending again, with nothing of
--    its last outcome kept: recognition checks it again on its next pass.
--    What its files said stays (files_read): they are not read again.
--    Looking again asks MusicBrainz again: one look-up of the release for a
--    folder whose tags name one, a search for one whose tags do not; the
--    releases of an album Axis holds already are not fetched again.  A
--    person's answer or search (decided_by, answer_title_id, search_album)
--    is never undone: such a folder is left as it is.  A folder Axis is sure
--    of, and one asked about two albums alike (two_groups), which a title
--    does not settle, are left as they are.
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
	AND u.state IN ('asked', 'not_recognized')
	AND u.code COLLATE "C" IN ('extra', 'far', 'near', 'release_other', 'tags_other')
	AND u.decided_by IS NULL
	AND u.answer_title_id IS NULL
	AND u.search_album IS NULL
	AND u.gone_at IS NULL;
