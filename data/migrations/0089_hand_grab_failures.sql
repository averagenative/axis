-- 0089_hand_grab_failures.sql - what the notice about grabs by hand that
-- failed reads: two partial indexes
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (attention-missing-sources.)
--
-- A release a person chose with "Grab this one" from a manual search
-- (set_aside = 'hand') whose download then failed is followed by no search:
-- the next release is chosen by hand too (acquire/axis-acquire-follow.c).
-- The page "Needs attention" says so for the movies and the series whose
-- latest word is such a failure.  A reading of the notices runs one small
-- statement a source and none over a whole table, and the grabs are a table
-- that grows with the history (257,000 rows on the generated database of
-- tests/test-db-scale.c), so each module's statement starts from one of
-- these: only the grabs by hand that failed, a handful, with the owner and
-- the id that the statement's look for a later grab of the same owner
-- follows (movie_grab_movie and series_grab_series, (owner, id DESC)).
--
-- The reasons are the ones the follow-up closes a failed download with
-- (failed, stalled, gone, not_taken); a grab a person gave up on, replaced
-- or deleted is none of them.
--
-- Safe on a live database: each index is built over the grabs' table under a
-- lock that blocks writes to it while it builds (reads go on), and the
-- migration is one transaction.  The daemon runs migrations before it starts
-- anything that writes.  An older daemon neither reads nor needs them.

CREATE INDEX movie_grab_hand_failed ON movie_grab (movie_id, id)
	WHERE set_aside = 'hand' AND close_reason IN ('failed', 'stalled', 'gone', 'not_taken');
CREATE INDEX series_grab_hand_failed ON series_grab (series_id, id)
	WHERE set_aside = 'hand' AND close_reason IN ('failed', 'stalled', 'gone', 'not_taken');
