-- 20261227010000_music_recognize_again.sql - recognition's album folders
-- checked again under the new rule of lengths, the files it could not read
-- as audio read again, and a song's length that differs from its track's
-- recorded on its link
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 4; design.md section 11, "As built after the
-- first folders of a real collection".)  Recognition now takes a file's
-- length as fitting its track up to the long grace (10 s) when the file's
-- title and its disc and number are the track's, takes a few files whose
-- length alone is farther off when every file is a track by its title and
-- by its disc and number, and chooses among an album's releases by the files
-- that fit only in part before the tracks the tags count.  So a folder it
-- asked about, or did not recognize, may come out otherwise:
--
--  - music_disk_unit: every album folder that waits for a person (asked) or
--    was not recognized, for one of the reasons the new rule can change
--    (extra, far, near, release_other, tags_other, two_groups), and that no
--    person answered or searched for, is pending again, with nothing of its
--    last outcome kept: recognition checks it again on its next pass.  What
--    its files said stays (files_read): they are not read again.  Looking
--    again asks MusicBrainz again: one look-up of the release for a folder
--    whose tags name one, a search for one whose tags do not; the releases
--    of an album Axis holds already are not fetched again.  A person's
--    answer or search (decided_by, answer_title_id, search_album) is never
--    undone: such a folder is left as it is.  A folder Axis is sure of is
--    left as it is too, but for the files below.
--  - music_disk_file and music_disk_unit, the files recognition could not
--    read as audio (ok false, with no problem of opening them: an MP3 whose
--    tags the probe could not read before migration
--    20261226221014_probe_tagged_audio_again): each is read again on the
--    next pass (its modification time as read is forgotten, so it no longer
--    matches the file's), and every album folder that holds one, in any
--    state, and that no person answered or searched for, is pending again
--    with its files to be read, as a folder whose files changed is: an
--    album it was recognized as is kept for it, and nothing else of its
--    outcome.  A person's folder keeps its answer, and its files are not
--    read again.
--  - music_file.length_off_ms: for a song that recognition linked although
--    its length is farther from its track's than the long grace (its title
--    and its disc and number say it is that track), the file's length minus
--    the track's on MusicBrainz, in milliseconds; NULL for every other
--    song.  Later stages read it (a conversion that bounds a song by its
--    track's length, the count of an album's missing songs).
--
-- Locks: the UPDATEs take ROW EXCLUSIVE on music_disk_unit and
-- music_disk_file and lock the rows they change; the ALTER TABLE takes
-- ACCESS EXCLUSIVE on music_file briefly.  Nothing is rewritten: the new
-- column has no default.  Axis runs
-- its migrations at its start, before it serves or recognizes, so only
-- another program reading these tables waits.

-- ── A song's length that differs from its track's ───────────────────

ALTER TABLE music_file ADD COLUMN length_off_ms integer;
ALTER TABLE music_file ADD CONSTRAINT music_file_length_off CHECK (length_off_ms IS NULL
	OR length_off_ms BETWEEN -86399999 AND 86399999);

-- ── The folders checked again ───────────────────────────────────────

UPDATE music_disk_unit SET state = 'pending', code = NULL, reason = NULL, candidates = '{}', title_id = NULL,
	release_id = NULL, album_id = NULL, distance = NULL, worst = NULL, asked_at = NULL, looked_at = NULL,
	retry_after = NULL, attempts = 0, problem = NULL, others = 0
WHERE kind = 'album'
	AND state IN ('asked', 'not_recognized')
	AND code COLLATE "C" IN ('extra', 'far', 'near', 'release_other', 'tags_other', 'two_groups')
	AND decided_by IS NULL
	AND answer_title_id IS NULL
	AND search_album IS NULL
	AND gone_at IS NULL;

-- ── The files that could not be read as audio, read again ───────────

-- (Set as the scan sets a folder whose files changed: see store_group() in
-- src/modules/music/axis-music-identify.c.)
WITH again AS (
	UPDATE music_disk_unit u SET state = 'pending', files_read = false, has_release_id = false, code = NULL,
		reason = NULL, candidates = '{}', title_id = CASE WHEN u.state = 'sure' THEN u.title_id END,
		asked_at = NULL, retry_after = NULL, attempts = 0, problem = NULL
	WHERE u.kind = 'album'
		AND u.decided_by IS NULL
		AND u.answer_title_id IS NULL
		AND u.search_album IS NULL
		AND u.gone_at IS NULL
		AND EXISTS (SELECT 1 FROM music_disk_file m WHERE m.file_id = ANY (u.file_ids) AND NOT m.ok
			AND m.problem IS NULL)
	RETURNING u.file_ids
)
UPDATE music_disk_file m SET mtime_sec = NULL
FROM again
WHERE m.file_id = ANY (again.file_ids)
	AND NOT m.ok
	AND m.problem IS NULL;
