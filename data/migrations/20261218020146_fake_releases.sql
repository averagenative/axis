-- 20261218020146_fake_releases.sql - a release whose download held a program
-- is blocked, and its grab closed, as a fake (block-fake-releases)
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- An import that finds a program, a script or a shortcut in a download (an
-- .exe beside a lure video, the "install this codec" trick) imports nothing
-- and ends dismissed with the reason fake_release (import.reason is free
-- text: no change).  The module's follow-up then does what Block and search
-- again does, as Axis (src/acquire/axis-acquire-follow.c, handle_fakes()):
--
--   movie_blocklist.reason,
--   series_blocklist.reason,
--   book_blocklist.reason     "fake": the release's download held a program.
--                             Matched by its info-hash, and by its folded name
--                             from any indexer, as a person's "blocked" entry
--                             is; reason_text names the program
--
--   movie_grab.close_reason,
--   series_grab.close_reason,
--   book_grab.close_reason    "fake": the grab given up on for it; the
--                             download is removed from its client with its
--                             files, and the next best is looked for as after
--                             a failed download (none for a grab a person
--                             chose by hand from a manual search)
--
-- The partial indexes of the grabs by hand that failed (0089 and
-- books_search) take "fake" too, as the notice "Needs attention" about such
-- grabs does (AXIS_ACQUIRE_HAND_FAILED_SQL): a release chosen by hand that
-- was a fake is followed by no search, like one whose download failed.
--
-- Safe on a live database: six check constraints replaced by wider ones,
-- each checked against the rows in the migration's transaction (every row
-- the old one allowed is allowed), and three small partial indexes made
-- again over the grabs' tables, under a lock that blocks writes to them
-- while they build (reads go on).  The daemon runs migrations before it
-- starts anything that writes.  No column, and no row, is changed.

ALTER TABLE movie_blocklist DROP CONSTRAINT movie_blocklist_form;
ALTER TABLE movie_blocklist ADD CONSTRAINT movie_blocklist_form CHECK (
	(key ~ '^hash:[0-9a-f]{40}$' OR (key LIKE 'name:%' AND char_length(key) <= 410))
	AND char_length(name_key) BETWEEN 1 AND 400
	AND (info_hash IS NULL OR info_hash ~ '^[0-9a-f]{40}$')
	AND char_length(release_name) BETWEEN 1 AND 300
	AND reason IN ('failed', 'stalled', 'gone', 'not_taken', 'unfetchable', 'refused', 'given_up', 'blocked', 'fake')
	AND (reason_text IS NULL OR char_length(reason_text) <= 1000)
	AND (created_by IS NULL OR char_length(created_by) BETWEEN 1 AND 200));

ALTER TABLE series_blocklist DROP CONSTRAINT series_blocklist_form;
ALTER TABLE series_blocklist ADD CONSTRAINT series_blocklist_form CHECK (
	(key ~ '^hash:[0-9a-f]{40}$' OR (key LIKE 'name:%' AND char_length(key) <= 410))
	AND char_length(name_key) BETWEEN 1 AND 400
	AND (info_hash IS NULL OR info_hash ~ '^[0-9a-f]{40}$')
	AND char_length(release_name) BETWEEN 1 AND 300
	AND reason IN ('failed', 'stalled', 'gone', 'not_taken', 'unfetchable', 'refused', 'given_up', 'blocked', 'fake')
	AND (reason_text IS NULL OR char_length(reason_text) <= 1000)
	AND (created_by IS NULL OR char_length(created_by) BETWEEN 1 AND 200));

ALTER TABLE book_blocklist DROP CONSTRAINT book_blocklist_form;
ALTER TABLE book_blocklist ADD CONSTRAINT book_blocklist_form CHECK (
	(key ~ '^hash:[0-9a-f]{40}$' OR (key LIKE 'name:%' AND char_length(key) <= 410))
	AND char_length(name_key) BETWEEN 1 AND 400
	AND (info_hash IS NULL OR info_hash ~ '^[0-9a-f]{40}$')
	AND char_length(release_name) BETWEEN 1 AND 300
	AND reason IN ('failed', 'stalled', 'gone', 'not_taken', 'unfetchable', 'refused', 'given_up', 'blocked', 'fake')
	AND (reason_text IS NULL OR char_length(reason_text) <= 1000)
	AND (created_by IS NULL OR char_length(created_by) BETWEEN 1 AND 200));

ALTER TABLE movie_grab DROP CONSTRAINT movie_grab_close_reason;
ALTER TABLE movie_grab ADD CONSTRAINT movie_grab_close_reason CHECK (close_reason IS NULL OR close_reason IN
	('not_sent', 'failed', 'stalled', 'gone', 'not_taken', 'removed', 'abandoned', 'given_up', 'imported',
	'dismissed', 'files_gone', 'not_imported', 'deleted', 'replaced', 'fake'));

ALTER TABLE series_grab DROP CONSTRAINT series_grab_close_reason;
ALTER TABLE series_grab ADD CONSTRAINT series_grab_close_reason CHECK (close_reason IS NULL OR close_reason IN
	('not_sent', 'failed', 'stalled', 'gone', 'not_taken', 'removed', 'abandoned', 'given_up', 'imported',
	'dismissed', 'files_gone', 'not_imported', 'deleted', 'replaced', 'fake'));

ALTER TABLE book_grab DROP CONSTRAINT book_grab_close_reason;
ALTER TABLE book_grab ADD CONSTRAINT book_grab_close_reason CHECK (close_reason IS NULL OR close_reason IN
	('not_sent', 'failed', 'stalled', 'gone', 'not_taken', 'removed', 'abandoned', 'given_up', 'imported',
	'dismissed', 'files_gone', 'not_imported', 'deleted', 'replaced', 'fake'));

DROP INDEX movie_grab_hand_failed;
CREATE INDEX movie_grab_hand_failed ON movie_grab (movie_id, id)
	WHERE set_aside = 'hand' AND close_reason IN ('failed', 'stalled', 'gone', 'not_taken', 'fake');
DROP INDEX series_grab_hand_failed;
CREATE INDEX series_grab_hand_failed ON series_grab (series_id, id)
	WHERE set_aside = 'hand' AND close_reason IN ('failed', 'stalled', 'gone', 'not_taken', 'fake');
DROP INDEX book_grab_hand_failed;
CREATE INDEX book_grab_hand_failed ON book_grab (book_id, id)
	WHERE set_aside = 'hand' AND close_reason IN ('failed', 'stalled', 'gone', 'not_taken', 'fake');
