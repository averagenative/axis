-- 20261227080000_music_import_folder_tags.sql - an import folder of Music's
-- switch "Tag what this folder brings in", and the artists' folders that an
-- import recorded for another artist
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, task 6.7; design.md section 11, "As built: Tag what
-- this folder brings in".)  music_import_folder.tags: whether each song
-- that Axis files from the import folder is written with the album's facts
-- from MusicBrainz, as a download's song is at its import.  Off by default,
-- and off for every import folder there is: putting files there is a
-- person's leave to move them, not to retag them (owner, 2026-12-24,
-- decision 6).  The folder's settings page stores it, as it stores "Clean
-- up after filing", and the import of what was put into the folder reads
-- it when it begins.
--
-- On a live database: ADD COLUMN holds an ACCESS EXCLUSIVE lock (no reads,
-- no writes) on music_import_folder until the commit.  Nothing is
-- rewritten: the default (false) is a constant, which PostgreSQL keeps
-- without rewriting the table, and the table has one row an import folder.
-- Axis runs its migrations at its start, before it serves or imports.

ALTER TABLE music_import_folder ADD COLUMN tags boolean NOT NULL DEFAULT false;

-- ── The artists' folders recorded for another artist ────────────────

-- music_artist_folder.artist_id is the artist's row in Music
-- (music_artist.id).  Until now the import stored the id of the catalogue's
-- artist there (meta_music_artist.id), and read it back the same wrong way.
-- Where the number is the Music row of another artist, that artist's next
-- album would now be filed into a folder of the wrong name.
--
-- Such a row is told by what it says: its folder has the name of the
-- catalogue's artist of that number, and not the name of the artist that
-- the row belongs to.  Its folder is recorded for the artist it is named
-- after, when Music has that artist and no folder of theirs there, and the
-- row is deleted.  Every other row stays: a folder whose name is written
-- otherwise than the artist's (AC-DC for AC/DC) proves nothing.  Only what
-- Axis remembers changes, no file and no folder; an artist left with no row
-- gets one again at the next import or recognition.
--
-- Locks: ROW EXCLUSIVE on music_artist_folder, a table of a row an artist
-- and Music folder.

INSERT INTO music_artist_folder (artist_id, root_id, folder)
	SELECT right_one.id, f.root_id, f.folder FROM music_artist_folder f
	JOIN music_artist wrong_one ON wrong_one.id = f.artist_id
	JOIN meta_music_artist its ON its.id = wrong_one.artist_id
	JOIN meta_music_artist named ON named.id = f.artist_id AND named.id <> its.id
	JOIN music_artist right_one ON right_one.artist_id = named.id
	WHERE lower(regexp_replace(f.folder, '^.*/', '')) = lower(named.name)
	AND lower(regexp_replace(f.folder, '^.*/', '')) <> lower(its.name)
	ON CONFLICT (artist_id, root_id) DO NOTHING;

DELETE FROM music_artist_folder f USING music_artist wrong_one, meta_music_artist its, meta_music_artist named
	WHERE wrong_one.id = f.artist_id AND its.id = wrong_one.artist_id
	AND named.id = f.artist_id AND named.id <> its.id
	AND lower(regexp_replace(f.folder, '^.*/', '')) = lower(named.name)
	AND lower(regexp_replace(f.folder, '^.*/', '')) <> lower(its.name);
