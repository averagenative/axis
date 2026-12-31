-- 20261231110035_music_replace.sql - an album's files replaced with a download
-- by hand: what a person confirmed
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 6, task 8.15; design.md section 13, Replacing an
-- album's files by hand.)  A row of music_replace is a person's yes to
-- "Replace this album's files with these" for one ended import of a grab by
-- hand.  Nothing else makes one, and the import replaces a file of an album
-- only while it has one, so nothing replaces a file by itself.
--
--  - music_replace.digest: everything the confirmation page said, as a hash.
--    The import works it out again before it replaces the first file, and
--    replaces nothing when it differs.
--  - music_replace.retention_s: how long the page said that the replaced files
--    are kept.
--  - music_replace_file: one row for each song: the download's file (position,
--    of import_file), the song's row (music_file, which stays and names the new
--    file after), the file it has now, as library_file recorded it, and what is
--    filed in its place, where.  file_id has no foreign key: the row it names
--    goes when the file is in the recycle folder, and this one stays until the
--    whole album is done, so that an import that was cut off can finish it.
--
-- The rows go when the import ends: every song replaced, or none.
--
-- On a live database: two new tables, and nothing of any other is read or
-- written.

CREATE TABLE music_replace (
	id          bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	album_id    bigint      NOT NULL REFERENCES music_album (id) ON DELETE CASCADE,
	download_id bigint      NOT NULL REFERENCES download (id) ON DELETE CASCADE,
	import_id   bigint      NOT NULL REFERENCES import (id) ON DELETE CASCADE,
	digest      text        NOT NULL,
	retention_s bigint      NOT NULL,
	agreed_by   text        NOT NULL,
	agreed_at   timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT music_replace_once UNIQUE (album_id, download_id),
	CONSTRAINT music_replace_digest CHECK (digest ~ '^[0-9a-f]{64}$'),
	CONSTRAINT music_replace_retention CHECK (retention_s > 0),
	CONSTRAINT music_replace_by CHECK (char_length(agreed_by) BETWEEN 1 AND 200)
);

CREATE INDEX music_replace_download ON music_replace (download_id);
CREATE INDEX music_replace_import ON music_replace (import_id);

CREATE TABLE music_replace_file (
	replace_id    bigint  NOT NULL REFERENCES music_replace (id) ON DELETE CASCADE,
	position      integer NOT NULL,
	music_file_id bigint  NOT NULL REFERENCES music_file (id) ON DELETE CASCADE,
	file_id       bigint  NOT NULL,
	inode         bigint  NOT NULL,
	size          bigint  NOT NULL,
	track_id      bigint  NOT NULL,
	recording_id  bigint  NOT NULL,
	release_id    bigint  NOT NULL,
	artist_dir    text    NOT NULL,
	album_dir     text    NOT NULL,
	disc_dir      text,
	name          text    NOT NULL,
	label         text    NOT NULL,

	PRIMARY KEY (replace_id, position),
	CONSTRAINT music_replace_file_song UNIQUE (replace_id, music_file_id),
	CONSTRAINT music_replace_file_form CHECK (position >= 0 AND size >= 0
		AND char_length(artist_dir) BETWEEN 1 AND 4096 AND char_length(album_dir) BETWEEN 1 AND 1024
		AND char_length(disc_dir) BETWEEN 1 AND 1024 AND char_length(name) BETWEEN 1 AND 1024
		AND char_length(label) BETWEEN 1 AND 2000)
);

CREATE INDEX music_replace_file_music ON music_replace_file (music_file_id);
