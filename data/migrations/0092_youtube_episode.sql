-- 0092_youtube_episode.sql - a YouTube video picked for one episode of a
-- series (youtube-episode)
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- An administrator picks a YouTube video for one episode.  The pick is a grab
-- of the series made by hand and bound to that episode (set_aside 'hand',
-- bound), whose download is the built-in client's fetch of the video; the
-- series' import takes the fetched file into the series' folder as it takes
-- any grab's download.
--
--   series_grab.protocol  gains 'youtube'.
--   import.protocol       gains 'youtube': the import of that download.
--
--   youtube_video.target  what a fetch is for: 'library' (a YouTube library
--                         folder, the file placed there by the fetch, as
--                         before) or 'episode' (the file is left in the folder
--                         yt-dlp worked in, which is the download's place,
--                         for the series' import to take).
--   youtube_video.target_label  what an 'episode' fetch is for, in words
--                         ("Moon Kettle (2019) S2021E05"), for the pages; a
--                         text, so that it stays readable when the series
--                         goes.
--   youtube_video.sent_name  the name the fetch's release was sent to the
--                         built-in client under (an episode's is its grab's),
--                         which a download left 'sending' is adopted by.
--
-- Safe on a live database: series_grab's form check and import's protocol
-- check are dropped and added again NOT VALID, then validated (each allows
-- everything the old one did, so no row can fail it).  The migration runs in
-- one transaction, so each of the two tables is locked against reads and
-- writes from the drop until the commit; that is brief, since the validation
-- is one read of the table.  youtube_video gains a column with a constant
-- default (no rewrite), two nullable ones, and a check added NOT VALID and
-- validated over a table of one row for each video ever looked at.

ALTER TABLE series_grab DROP CONSTRAINT series_grab_form;
ALTER TABLE series_grab ADD CONSTRAINT series_grab_form CHECK (
	char_length(release_name) BETWEEN 1 AND 300
	AND protocol IN ('usenet', 'torrent', 'youtube')
	AND (info_hash IS NULL OR info_hash ~ '^[0-9a-f]{40}$')
	AND char_length(name_key) BETWEEN 1 AND 400
	AND (grabbed_by IS NULL OR char_length(grabbed_by) BETWEEN 1 AND 200)
	AND (why IS NULL OR char_length(why) <= 2000)
	AND (close_text IS NULL OR char_length(close_text) <= 1000)
	AND (removal_text IS NULL OR char_length(removal_text) <= 1000)
	AND (holds IS NULL OR char_length(holds) <= 200)
	AND (job_key IS NULL OR char_length(job_key) <= 100)) NOT VALID;
ALTER TABLE series_grab VALIDATE CONSTRAINT series_grab_form;

ALTER TABLE import DROP CONSTRAINT import_protocol;
ALTER TABLE import ADD CONSTRAINT import_protocol
	CHECK (protocol IS NULL OR protocol IN ('usenet', 'torrent', 'youtube')) NOT VALID;
ALTER TABLE import VALIDATE CONSTRAINT import_protocol;

ALTER TABLE youtube_video
	ADD COLUMN target       text NOT NULL DEFAULT 'library',
	ADD COLUMN target_label text,
	ADD COLUMN sent_name    text,
	ADD CONSTRAINT youtube_video_target CHECK (target IN ('library', 'episode')
		AND (target_label IS NULL OR (char_length(target_label) BETWEEN 1 AND 300
			AND target_label !~ '[\x01-\x1f\x7f]'))) NOT VALID;
ALTER TABLE youtube_video VALIDATE CONSTRAINT youtube_video_target;
