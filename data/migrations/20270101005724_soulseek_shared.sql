-- 20270101005724_soulseek_shared.sql - what the shared tables need for
-- Soulseek through slskd: its protocol, slskd's downloads folder, and an end
-- for an entry of an album's blocklist
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 8, task 10.19; design.md section 15, Changes to
-- shared code.)  Nothing here talks to slskd and no row is written: the kind
-- of download client and the search come in later migrations.
--
--  - download.protocol, import.protocol, music_grab.protocol and
--    music_candidate.protocol gain 'soulseek'.  A film's, a series' and a
--    book's tables do not: Soulseek is a source of Music only.
--  - download_client.downloads_folder: the client's downloads folder, as the
--    client itself sees it, for a kind that Axis cannot ask for it (slskd).
--    NULL for every other kind, and for every client that exists now.
--  - download.folder_removal_since: since when Axis tries to delete the folder
--    of a download whose client deletes no files (the disk was away or
--    read-only); NULL when it does not.
--  - music_blocklist.expires_at: when an entry stops counting, NULL for never,
--    as every entry is now.  A person's own block has no end.  Its index is for
--    the hourly clean-up of history, which deletes old ended entries.
--  - music_blocklist.key gains a form, 'soulseek:' and 64 hexadecimal digits:
--    the SHA-256 of a peer's name and folder, so that no stranger's text is a
--    key.
--
-- Safe on a live database: the new columns are NULL with no default, so no row
-- is rewritten, and the new index is empty.  Each check that changes is
-- dropped and added again NOT VALID, then validated: it allows everything that
-- the old one did, so no row can fail it.  The migration runs in one transaction, so download, import,
-- music_grab, music_candidate, music_blocklist and download_client are each
-- locked from their first change until the commit, for one read of each of
-- the first five.

ALTER TABLE download DROP CONSTRAINT download_protocol;
ALTER TABLE download ADD CONSTRAINT download_protocol
	CHECK (protocol IN ('usenet', 'torrent', 'youtube', 'direct', 'soulseek')) NOT VALID;
ALTER TABLE download VALIDATE CONSTRAINT download_protocol;

ALTER TABLE import DROP CONSTRAINT import_protocol;
ALTER TABLE import ADD CONSTRAINT import_protocol
	CHECK (protocol IS NULL OR protocol IN ('usenet', 'torrent', 'youtube', 'direct', 'soulseek')) NOT VALID;
ALTER TABLE import VALIDATE CONSTRAINT import_protocol;

ALTER TABLE music_candidate DROP CONSTRAINT music_candidate_form;
ALTER TABLE music_candidate ADD CONSTRAINT music_candidate_form CHECK (
	char_length(name) BETWEEN 1 AND 300 AND name !~ '[\x01-\x1f\x7f]'
	AND protocol IN ('usenet', 'torrent', 'soulseek')
	AND match IN ('match', 'none', 'ambiguous')
	AND (info_hash IS NULL OR info_hash ~ '^[0-9a-f]{40}$')
	AND char_length(name_key) BETWEEN 1 AND 400
	AND (indexer IS NULL OR char_length(indexer) <= 100)
	AND (match_text IS NULL OR char_length(match_text) <= 1000)
	AND (note IS NULL OR char_length(note) <= 1000)
	AND jsonb_typeof(reasons) = 'array'
	AND rank >= 0
	AND (size_bytes IS NULL OR size_bytes >= 0)
	AND (seeders IS NULL OR seeders >= 0)) NOT VALID;
ALTER TABLE music_candidate VALIDATE CONSTRAINT music_candidate_form;

ALTER TABLE music_grab DROP CONSTRAINT music_grab_form;
ALTER TABLE music_grab ADD CONSTRAINT music_grab_form CHECK (
	char_length(release_name) BETWEEN 1 AND 300
	AND protocol IN ('usenet', 'torrent', 'soulseek')
	AND (info_hash IS NULL OR info_hash ~ '^[0-9a-f]{40}$')
	AND char_length(name_key) BETWEEN 1 AND 400
	AND (grabbed_by IS NULL OR char_length(grabbed_by) BETWEEN 1 AND 200)
	AND (why IS NULL OR char_length(why) <= 2000)
	AND (close_text IS NULL OR char_length(close_text) <= 1000)
	AND (removal_text IS NULL OR char_length(removal_text) <= 1000)) NOT VALID;
ALTER TABLE music_grab VALIDATE CONSTRAINT music_grab_form;

-- As a mapping's prefix: absolute, no slash at its end, no control character.
ALTER TABLE download_client
	ADD COLUMN downloads_folder text,
	ADD CONSTRAINT download_client_downloads_folder CHECK (downloads_folder IS NULL
		OR (char_length(downloads_folder) BETWEEN 2 AND 1024 AND downloads_folder ~ '^/' AND downloads_folder !~ '/$'
			AND downloads_folder !~ '[\x01-\x1f\x7f]'));

ALTER TABLE download ADD COLUMN folder_removal_since timestamptz;

ALTER TABLE music_blocklist ADD COLUMN expires_at timestamptz;
CREATE INDEX music_blocklist_ended ON music_blocklist (expires_at, id) WHERE expires_at IS NOT NULL;

ALTER TABLE music_blocklist DROP CONSTRAINT music_blocklist_form;
ALTER TABLE music_blocklist ADD CONSTRAINT music_blocklist_form CHECK (
	(key ~ '^hash:[0-9a-f]{40}$' OR key ~ '^soulseek:[0-9a-f]{64}$'
		OR (key LIKE 'name:%' AND char_length(key) <= 410))
	AND char_length(name_key) BETWEEN 1 AND 400
	AND (info_hash IS NULL OR info_hash ~ '^[0-9a-f]{40}$')
	AND char_length(release_name) BETWEEN 1 AND 300
	AND reason IN ('failed', 'stalled', 'gone', 'not_taken', 'unfetchable', 'refused', 'given_up', 'blocked',
		'fake')
	AND (reason_text IS NULL OR char_length(reason_text) <= 1000)
	AND (created_by IS NULL OR char_length(created_by) BETWEEN 1 AND 200)) NOT VALID;
ALTER TABLE music_blocklist VALIDATE CONSTRAINT music_blocklist_form;
