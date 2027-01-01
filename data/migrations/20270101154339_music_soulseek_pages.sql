-- 20270101154339_music_soulseek_pages.sql - what the clean-up of Soulseek's downloads
-- claims, and how often slskd was too busy for a folder of several discs
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, design.md section 15, "The removal" and "When slskd
-- fails"; the third review of stage 8's grab.)
--
--   download              removing_at: since when Axis deletes this download of
--                         Soulseek's, whose album was removed.  Within the hour
--                         after it, no import of the download is opened.  NULL
--                         for every other download, always.
--
--   music_soulseek_fetch  part_tries: how often slskd took the first disc of
--                         this folder and was then too busy for the next.
--
-- Safe on a live database.  Both columns are added without a rewrite (NULL, and
-- a constant default).  The check on download is added NOT VALID and then
-- validated, which reads the table once; the migration holds its lock until the
-- commit.  Records of downloads are never removed, so a busy installation may
-- have 100,000 of them: on a made-up table of that size the check took about 13
-- milliseconds.

ALTER TABLE download
	ADD COLUMN removing_at timestamptz,
	ADD CONSTRAINT download_removing CHECK (removing_at IS NULL OR protocol = 'soulseek') NOT VALID;
ALTER TABLE download VALIDATE CONSTRAINT download_removing;

ALTER TABLE music_soulseek_fetch
	ADD COLUMN part_tries integer NOT NULL DEFAULT 0,
	ADD CONSTRAINT music_soulseek_fetch_parts CHECK (part_tries >= 0);
