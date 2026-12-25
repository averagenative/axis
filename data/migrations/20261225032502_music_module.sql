-- 20261225032502_music_module.sql - the Music module's own tables: its
-- format profiles, the artists and albums a person manages, and its history
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 1a.)  The catalogue (music_catalogue) is the
-- metadata layer's; what a person manages is here.
--
-- music_profile is a format profile: its formats in order, each listed one
-- accepted, the leading `preferred` of them preferred, each kept as fetched
-- until stage 7 converts; the wait in days before a format that is not
-- preferred is taken; whether a release that names no format is accepted;
-- and the words a release's name must not hold.  The two built-in profiles
-- of design.md section 4 are inserted.  Their checks at search come in
-- stage 1b.
--
-- music_artist is an artist that has albums in Axis, with who added it and
-- the profile and folder its new albums take by default.
-- music_artist_folder is the artist's folder in a Music library folder,
-- once Axis files into it or finds it (stages 1c and 4).
--
-- music_album is an album a person manages: one release group (meta_title
-- of the kind 'album'), at most once.  get_missing is its one switch ("Get
-- the missing songs", "Get this album", "Stop looking"); there is no
-- monitored flag.  chosen_release_id is the release a person chose, and
-- matched_release_id the one its files were matched to (stage 1c); the
-- release its songs are counted against is the chosen one, else the matched
-- one, else the reference release (axis_meta_music_counted_release()).  A
-- release is never deleted while its album is stored (it is marked gone),
-- so a chosen release that MusicBrainz no longer lists stays named, and the
-- album needs attention.  The search's schedule (stage 1b) and the wait for
-- a preferred format are columns already, so that 1b adds no column.
--
-- music_event is what Axis did for an album, for its page and History.
--
-- When two records of an album merge (src/meta/axis-meta-store.c), the
-- album of the record that goes follows its ids to the one kept, as a book
-- does; when both are albums Axis manages, the merge is refused
-- (music_album_title_unique): two albums that turn out to be one need a
-- person.  When two artists turn out to be one
-- (axis_meta_music_store_artist()), the credits move first: a music_artist
-- of the artist that goes moves with them, unless the one kept has its own,
-- and the delete of the other row removes what is left.
--
-- Safe on a live database: new tables and two triggers on tables of the
-- metadata layer, which take a SHARE ROW EXCLUSIVE lock on meta_external_id
-- and meta_music_credit for the moment the triggers are created.  The new
-- tables' foreign keys take the same lock on the tables they reference: on
-- meta_title (music_album and music_event), meta_music_artist
-- (music_artist), meta_music_release (music_album's chosen and matched
-- releases) and library_root (music_artist, music_artist_folder and
-- music_album).  Each of these locks blocks writes to its table, not reads,
-- and is held until the migration's one transaction commits, a moment: the
-- tables are new, so no row is checked.

CREATE TABLE music_profile (
	id            bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	name          text        NOT NULL,
	formats       text[]      NOT NULL,
	preferred     integer     NOT NULL,
	kept_as       text[]      NOT NULL,
	wait_days     integer     NOT NULL DEFAULT 0,
	unstated_ok   boolean     NOT NULL DEFAULT false,
	refused_words text[]      NOT NULL DEFAULT '{}',
	built_in      boolean     NOT NULL DEFAULT false,
	created_at    timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT music_profile_name_unique UNIQUE (name),
	CONSTRAINT music_profile_name CHECK (char_length(name) BETWEEN 1 AND 100),
	CONSTRAINT music_profile_formats CHECK (cardinality(formats) BETWEEN 1 AND 16
		AND formats <@ ARRAY['FLAC', 'FLAC 24-bit', 'ALAC', 'ALAC 24-bit', 'WavPack', 'APE', 'WAV', 'MP3 320',
		'MP3 V0', 'MP3 V2', 'MP3 256', 'MP3 192', 'AAC', 'Opus', 'Vorbis']::text[]),
	CONSTRAINT music_profile_preferred CHECK (preferred BETWEEN 1 AND cardinality(formats)),
	CONSTRAINT music_profile_kept_as CHECK (cardinality(kept_as) = cardinality(formats)
		AND kept_as <@ ARRAY['fetched']::text[]),
	CONSTRAINT music_profile_wait CHECK (wait_days BETWEEN 0 AND 365),
	CONSTRAINT music_profile_words CHECK (cardinality(refused_words) <= 50)
);

INSERT INTO music_profile (name, formats, preferred, kept_as, wait_days, built_in) VALUES
	('Lossless', ARRAY['FLAC', 'FLAC 24-bit', 'ALAC', 'ALAC 24-bit', 'MP3 320', 'MP3 V0'], 4,
	 ARRAY['fetched', 'fetched', 'fetched', 'fetched', 'fetched', 'fetched'], 7, true),
	('MP3 for players', ARRAY['MP3 320', 'MP3 V0', 'MP3 V2'], 3, ARRAY['fetched', 'fetched', 'fetched'], 0, true);

CREATE TABLE music_artist (
	id         bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	artist_id  bigint      NOT NULL REFERENCES meta_music_artist (id) ON DELETE CASCADE,
	profile_id bigint      REFERENCES music_profile (id) ON DELETE SET NULL,
	root_id    bigint      REFERENCES library_root (id) ON DELETE SET NULL,
	added_by   text,
	added_at   timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT music_artist_unique UNIQUE (artist_id),
	CONSTRAINT music_artist_added_by CHECK (added_by IS NULL OR char_length(added_by) BETWEEN 1 AND 200)
);

CREATE INDEX music_artist_profile ON music_artist (profile_id);
CREATE INDEX music_artist_root ON music_artist (root_id);

CREATE TABLE music_artist_folder (
	id         bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	artist_id  bigint      NOT NULL REFERENCES music_artist (id) ON DELETE CASCADE,
	root_id    bigint      NOT NULL REFERENCES library_root (id) ON DELETE CASCADE,
	folder     text        NOT NULL,
	created_at timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT music_artist_folder_unique UNIQUE (artist_id, root_id),
	CONSTRAINT music_artist_folder_name CHECK (octet_length(folder) BETWEEN 1 AND 255 AND folder !~ '[/\x01-\x1f]'
		AND folder NOT IN ('.', '..'))
);

CREATE INDEX music_artist_folder_root ON music_artist_folder (root_id);

CREATE TABLE music_album (
	id                 bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	title_id           bigint      NOT NULL REFERENCES meta_title (id) ON DELETE RESTRICT,
	profile_id         bigint      NOT NULL REFERENCES music_profile (id) ON DELETE RESTRICT,
	-- Where it goes when it is imported; a removed folder leaves the album
	-- without one, which its page says.
	root_id            bigint      REFERENCES library_root (id) ON DELETE SET NULL,
	get_missing        boolean     NOT NULL DEFAULT true,
	chosen_release_id  bigint      REFERENCES meta_music_release (id) ON DELETE SET NULL,
	matched_release_id bigint      REFERENCES meta_music_release (id) ON DELETE SET NULL,
	-- How it came: by hand, from an artist's list, by a follow (stage 5), by
	-- a request, or for a song (stage 9); stage 4 adds on_disk and
	-- import_folder.
	added_how          text        NOT NULL DEFAULT 'by_hand',
	follow_id          bigint,
	added_by           text,
	added_at           timestamptz NOT NULL DEFAULT now(),
	updated_at         timestamptz NOT NULL DEFAULT now(),
	-- The pacing of automatic searches (stage 1b), as a book's.
	last_search_at     timestamptz,
	next_search_at     timestamptz,
	search_floor_s     integer     NOT NULL DEFAULT 21600,
	searches_unfound   integer     NOT NULL DEFAULT 0,
	-- Since when a release of a format that is not preferred waits for the
	-- profile's wait (stage 1b).
	waiting_since      timestamptz,

	CONSTRAINT music_album_title_unique UNIQUE (title_id),
	CONSTRAINT music_album_added_how CHECK (added_how IN ('by_hand', 'artist_list', 'follow', 'request', 'song')),
	CONSTRAINT music_album_added_by CHECK (added_by IS NULL OR char_length(added_by) BETWEEN 1 AND 200),
	CONSTRAINT music_album_floor CHECK (search_floor_s BETWEEN 60 AND 31536000),
	CONSTRAINT music_album_unfound CHECK (searches_unfound >= 0)
);

CREATE INDEX music_album_profile ON music_album (profile_id);
CREATE INDEX music_album_root ON music_album (root_id);
CREATE INDEX music_album_chosen ON music_album (chosen_release_id) WHERE chosen_release_id IS NOT NULL;
CREATE INDEX music_album_matched ON music_album (matched_release_id) WHERE matched_release_id IS NOT NULL;

-- What Axis did for an album, for its page and History.
CREATE TABLE music_event (
	id          bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	album_id    bigint      REFERENCES music_album (id) ON DELETE SET NULL,
	title_id    bigint      REFERENCES meta_title (id) ON DELETE SET NULL,
	title_label text        NOT NULL,
	kind        text        NOT NULL,
	text        text        NOT NULL,
	by_user     text,
	created_at  timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT music_event_kind CHECK (kind IN ('added', 'removed', 'changed', 'release_chosen')),
	CONSTRAINT music_event_texts CHECK (char_length(title_label) BETWEEN 1 AND 600
		AND char_length(text) BETWEEN 1 AND 4000
		AND (by_user IS NULL OR char_length(by_user) BETWEEN 1 AND 200))
);

CREATE INDEX music_event_album ON music_event (album_id, id DESC);
CREATE INDEX music_event_title ON music_event (title_id);
CREATE INDEX music_event_created ON music_event (created_at DESC);

CREATE FUNCTION music_album_title_merge() RETURNS trigger
	LANGUAGE plpgsql AS $$
BEGIN
	IF OLD.title_id <> NEW.title_id
	   AND NOT EXISTS (SELECT 1 FROM meta_external_id WHERE title_id = OLD.title_id) THEN
		UPDATE music_album SET title_id = NEW.title_id, updated_at = now() WHERE title_id = OLD.title_id;
	END IF;
	RETURN NULL;
END $$;

CREATE TRIGGER music_album_follows_title_merge AFTER UPDATE OF title_id ON meta_external_id
	FOR EACH ROW EXECUTE FUNCTION music_album_title_merge();

CREATE FUNCTION music_artist_merge() RETURNS trigger
	LANGUAGE plpgsql AS $$
BEGIN
	IF OLD.artist_id <> NEW.artist_id
	   AND NOT EXISTS (SELECT 1 FROM music_artist WHERE artist_id = NEW.artist_id) THEN
		UPDATE music_artist SET artist_id = NEW.artist_id WHERE artist_id = OLD.artist_id;
	END IF;
	RETURN NULL;
END $$;

CREATE TRIGGER music_artist_follows_merge AFTER UPDATE OF artist_id ON meta_music_credit
	FOR EACH ROW EXECUTE FUNCTION music_artist_merge();
