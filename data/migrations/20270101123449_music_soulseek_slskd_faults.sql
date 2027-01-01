-- 20270101123449_music_soulseek_slskd_faults.sql - what slskd itself failed of
-- Soulseek's fetches is counted for the source, and not for the album; and what
-- a folder's files were found to be at their import
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, design.md section 15, "Whose fault it is".)  A fetch that
-- slskd failed, or that Axis's own setup did, writes no row in
-- music_soulseek_strike.  What bounds such fetches instead is kept here.
--
--   music_soulseek_source  fetch_failures: the fetches in a row that slskd
--                          itself failed.  fetch_failing_until: none is made
--                          before this, and fetch_fault why: "failing" (slskd
--                          failed three in a row) or "setup" (slskd is set up
--                          so that it cannot take Axis's downloads).
--
--   music_soulseek_fetch   fault: whose the end of this fetch was, also when it
--                          was no one's that is held to it; a folder that slskd
--                          failed twice within a day is passed over by it.
--                          use_id: its row of the budget, which counts for
--                          nothing when no one was asked for the folder.
--                          found_format, found_kbps: what its files were, when
--                          the import refused them for being less than the
--                          folder was taken for: the folder is ranked as that
--                          from then on, by the latest row of its folder_key.
--                          found_kbps is the mean of a lossy one, NULL when it
--                          is not known.
--
-- Safe on a live database.  The columns are added without a rewrite (each is
-- NULL or has a constant default).  Both tables are small: one row, and a row
-- for each fetch of the last year.  The locks are those of ALTER TABLE, for
-- milliseconds.

ALTER TABLE music_soulseek_source
	ADD COLUMN fetch_failures integer NOT NULL DEFAULT 0,
	ADD COLUMN fetch_failing_until timestamptz,
	ADD COLUMN fetch_fault text,
	ADD CONSTRAINT music_soulseek_source_fetches CHECK (fetch_failures >= 0
		AND (fetch_failing_until IS NULL) = (fetch_fault IS NULL)
		AND (fetch_fault IS NULL OR fetch_fault IN ('failing', 'setup')));

ALTER TABLE music_soulseek_fetch
	ADD COLUMN fault text,
	ADD COLUMN use_id bigint REFERENCES music_soulseek_use (id) ON DELETE SET NULL,
	ADD COLUMN found_format text,
	ADD COLUMN found_kbps integer,
	ADD CONSTRAINT music_soulseek_fetch_found CHECK (
		(found_format IS NULL OR found_format ~ '^[a-z0-9_]{1,40}$')
		AND (found_kbps IS NULL OR (found_format IS NOT NULL AND found_kbps > 0))),
	ADD CONSTRAINT music_soulseek_fetch_fault CHECK (fault IS NULL
		OR (ended_at IS NOT NULL AND fault IN ('banned', 'limit', 'peer', 'slskd', 'no_one', 'folder')));
CREATE INDEX music_soulseek_fetch_use ON music_soulseek_fetch (use_id) WHERE use_id IS NOT NULL;
CREATE INDEX music_soulseek_fetch_slskd ON music_soulseek_fetch (folder_key, ended_at) WHERE fault = 'slskd';
CREATE INDEX music_soulseek_fetch_found ON music_soulseek_fetch (folder_key, id) WHERE found_format IS NOT NULL;
