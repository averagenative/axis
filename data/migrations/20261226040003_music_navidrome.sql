-- 20261226040003_music_navidrome.sql - the libraries of a Navidrome, and which
-- one holds each Music folder
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 3.)  Navidrome is a third kind of media server
-- beside Plex and Jellyfin (src/compat/axis-compat-notify-navidrome.c).  Its
-- rows in the tables that are keyed by server_kind need no change (the kind
-- is any lower-case word, 0013), but what it tells Axis about its libraries
-- is another shape from Plex's and Jellyfin's, which say where each library
-- lives: getMusicFolders gives an id and a name and no folder.  So:
--
--  - navidrome_library: the libraries Navidrome listed at the last test of
--    the connection (its id, as the scan's target names it, and its name),
--    kept so that the form can offer them without a request to a server that
--    may be slow or down.  A test of the connection replaces the list.
--  - navidrome_root: the Navidrome library that holds one Music folder of
--    Axis's (library_root of media type music), chosen on the Media servers
--    page.  Where Navidrome sees the folder is a path map entry of the kind
--    navidrome, as for the others.  A folder with no row is never sent to
--    Navidrome (it is shown as not mapped).  The row goes with its folder,
--    and when a later test finds the library gone.
--
-- Two small new tables and nothing changed in an old one: no lock on any
-- existing table, and nothing to rewrite.

CREATE TABLE navidrome_library (
	library_id text        PRIMARY KEY,
	name       text        NOT NULL,
	seen_at    timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT navidrome_library_id CHECK (library_id ~ '^[A-Za-z0-9_-]{1,64}$'),
	CONSTRAINT navidrome_library_name CHECK (char_length(name) BETWEEN 1 AND 128 AND name !~ '[\x01-\x1f\x7f]')
);

CREATE TABLE navidrome_root (
	root_id    bigint      PRIMARY KEY REFERENCES library_root (id) ON DELETE CASCADE,
	library_id text        NOT NULL,
	created_at timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT navidrome_root_id CHECK (library_id ~ '^[A-Za-z0-9_-]{1,64}$')
);
