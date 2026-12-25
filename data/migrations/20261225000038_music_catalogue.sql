-- 20261225000038_music_catalogue.sql - the metadata kind album and the music
-- catalogue: artists, release groups' own facts, releases with their media
-- and tracks, recordings and artist credits
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 1a.)  An album is a title of the kind 'album' in
-- meta_title: one MusicBrainz release group, never a release.  Its first
-- release date is release_date, at the precision of date_precision (the
-- column books added).  Its MusicBrainz id is in meta_external_id under the
-- scheme 'musicbrainz', and an album MusicBrainz merged into another keeps
-- the id it had beside the new one there: the scheme's ids are UUIDs, which
-- the checks of meta_external_id and meta_id_claim now take for it alone.
--
-- What no column of meta_title holds of an album is meta_music_group: its
-- types, its disambiguation, its reference release and whether its list of
-- releases was whole when it was last fetched.  Its releases, an edition
-- each, are meta_music_release rows, evidence for matching only, with their
-- media (meta_music_medium) and tracks (meta_music_track), each track the
-- unit a file is matched to and naming its recording (meta_music_recording,
-- one song on several releases).  An artist is a row of meta_music_artist,
-- named by the credits (meta_music_credit) of albums, releases, tracks and
-- recordings, in order, with the name as credited and the phrase that joins
-- it to the next.  An artist MusicBrainz merged keeps its former ids.
--
-- What a person manages (music_artist, music_album, the format profiles and
-- the module's history) is the Music module's migration, with the module.
--
-- Safe on a live database: the five checks are dropped and added NOT VALID,
-- then validated by one read of each table.  The file is applied in one
-- transaction, so the ACCESS EXCLUSIVE lock that dropping and adding a
-- check takes is held through its validation until the migration commits:
-- reads and writes of meta_title, meta_external_id, meta_search and
-- meta_id_claim wait while each is read, which at the size of a metadata
-- store is short.  The daemon runs migrations before it starts anything
-- that writes.  Everything else is new.

ALTER TABLE meta_title DROP CONSTRAINT meta_title_kind;
ALTER TABLE meta_title ADD CONSTRAINT meta_title_kind CHECK (kind IN ('film', 'series', 'book', 'album')) NOT VALID;
ALTER TABLE meta_title VALIDATE CONSTRAINT meta_title_kind;
ALTER TABLE meta_external_id DROP CONSTRAINT meta_external_id_kind;
ALTER TABLE meta_external_id ADD CONSTRAINT meta_external_id_kind CHECK (kind IN ('film', 'series', 'book', 'album'))
	NOT VALID;
ALTER TABLE meta_external_id VALIDATE CONSTRAINT meta_external_id_kind;
ALTER TABLE meta_search DROP CONSTRAINT meta_search_kind;
ALTER TABLE meta_search ADD CONSTRAINT meta_search_kind CHECK (kind IN ('film', 'series', 'book', 'album')) NOT VALID;
ALTER TABLE meta_search VALIDATE CONSTRAINT meta_search_kind;

-- A MusicBrainz id is a UUID in lower case.
ALTER TABLE meta_external_id DROP CONSTRAINT meta_external_id_value;
ALTER TABLE meta_external_id ADD CONSTRAINT meta_external_id_value CHECK (value ~ '^[A-Za-z0-9]{1,24}$'
	OR (scheme = 'musicbrainz' AND value ~ '^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$')) NOT VALID;
ALTER TABLE meta_external_id VALIDATE CONSTRAINT meta_external_id_value;
ALTER TABLE meta_id_claim DROP CONSTRAINT meta_id_claim_form;
ALTER TABLE meta_id_claim ADD CONSTRAINT meta_id_claim_form CHECK (provider ~ '^[a-z][a-z0-9]{0,15}$'
	AND scheme ~ '^[a-z][a-z0-9]{1,15}$' AND (value ~ '^[A-Za-z0-9]{1,24}$'
	OR (scheme = 'musicbrainz' AND value ~ '^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$'))
	AND held_by <> title_id) NOT VALID;
ALTER TABLE meta_id_claim VALIDATE CONSTRAINT meta_id_claim_form;

-- One artist.
CREATE TABLE meta_music_artist (
	id                bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	mbid              text        NOT NULL UNIQUE,
	former_mbids      text[]      NOT NULL DEFAULT '{}',
	name              text        NOT NULL,
	sort_name         text,
	disambiguation    text,
	type              text,
	country           text,
	detail_fetched_at timestamptz,
	groups_fetched_at timestamptz,
	groups_whole      boolean     NOT NULL DEFAULT false,
	fetched_at        timestamptz NOT NULL DEFAULT now(),
	created_at        timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT meta_music_artist_mbid CHECK (mbid ~ '^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$'),
	CONSTRAINT meta_music_artist_former CHECK (cardinality(former_mbids) <= 16),
	CONSTRAINT meta_music_artist_texts CHECK (char_length(name) BETWEEN 1 AND 500
		AND (sort_name IS NULL OR char_length(sort_name) BETWEEN 1 AND 500)
		AND (disambiguation IS NULL OR char_length(disambiguation) BETWEEN 1 AND 500)),
	CONSTRAINT meta_music_artist_type CHECK (type IS NULL
		OR type IN ('person', 'group', 'orchestra', 'choir', 'character', 'other')),
	CONSTRAINT meta_music_artist_country CHECK (country IS NULL OR country ~ '^[A-Z]{2}$')
);

CREATE INDEX meta_music_artist_former ON meta_music_artist USING gin (former_mbids);

-- A release group's own facts, for each title of the kind album.
CREATE TABLE meta_music_group (
	title_id             bigint      PRIMARY KEY REFERENCES meta_title (id) ON DELETE CASCADE,
	primary_type         text,
	secondary_types      text[]      NOT NULL DEFAULT '{}',
	disambiguation       text,
	reference_release_id bigint,
	reference_official   boolean     NOT NULL DEFAULT false,
	releases_fetched_at  timestamptz,
	releases_whole       boolean     NOT NULL DEFAULT false,

	CONSTRAINT meta_music_group_primary CHECK (primary_type IS NULL
		OR primary_type IN ('album', 'single', 'ep', 'broadcast', 'other')),
	CONSTRAINT meta_music_group_secondary CHECK (cardinality(secondary_types) <= 12
		AND secondary_types <@ ARRAY['compilation', 'soundtrack', 'spokenword', 'interview', 'audiobook',
		'audio drama', 'live', 'remix', 'dj-mix', 'mixtape/street', 'demo', 'field recording']::text[]),
	CONSTRAINT meta_music_group_texts CHECK (disambiguation IS NULL OR char_length(disambiguation) BETWEEN 1 AND 500)
);

-- One release of an album.
CREATE TABLE meta_music_release (
	id             bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	mbid           text        NOT NULL UNIQUE,
	title_id       bigint      NOT NULL REFERENCES meta_title (id) ON DELETE CASCADE,
	title          text        NOT NULL,
	status         text,
	release_date   date,
	date_precision text,
	country        text,
	barcode        text,
	label          text,
	catalogue      text,
	disambiguation text,
	media_count    integer     NOT NULL DEFAULT 0,
	track_count    integer     NOT NULL DEFAULT 0,
	audio_only     boolean     NOT NULL DEFAULT true,
	has_front      boolean     NOT NULL DEFAULT false,
	gone           boolean     NOT NULL DEFAULT false,
	fetched_at     timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT meta_music_release_mbid CHECK (mbid ~ '^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$'),
	CONSTRAINT meta_music_release_status CHECK (status IS NULL OR status IN ('official', 'promotion', 'bootleg',
		'pseudo-release', 'withdrawn', 'expunged', 'cancelled')),
	CONSTRAINT meta_music_release_date CHECK ((release_date IS NULL) = (date_precision IS NULL)
		AND (date_precision IS NULL OR date_precision IN ('day', 'month', 'year'))),
	CONSTRAINT meta_music_release_country CHECK (country IS NULL OR country ~ '^[A-Z]{2}$'),
	CONSTRAINT meta_music_release_texts CHECK (char_length(title) BETWEEN 1 AND 500
		AND (barcode IS NULL OR char_length(barcode) BETWEEN 1 AND 64)
		AND (label IS NULL OR char_length(label) BETWEEN 1 AND 500)
		AND (catalogue IS NULL OR char_length(catalogue) BETWEEN 1 AND 64)
		AND (disambiguation IS NULL OR char_length(disambiguation) BETWEEN 1 AND 500)),
	CONSTRAINT meta_music_release_counts CHECK (media_count BETWEEN 0 AND 100 AND track_count BETWEEN 0 AND 1000)
);

CREATE INDEX meta_music_release_title ON meta_music_release (title_id);

ALTER TABLE meta_music_group ADD CONSTRAINT meta_music_group_reference FOREIGN KEY (reference_release_id)
	REFERENCES meta_music_release (id) ON DELETE SET NULL;

CREATE INDEX meta_music_group_reference ON meta_music_group (reference_release_id);

-- A medium of a release.
CREATE TABLE meta_music_medium (
	release_id  bigint  NOT NULL REFERENCES meta_music_release (id) ON DELETE CASCADE,
	position    integer NOT NULL,
	format      text,
	name        text,
	track_count integer NOT NULL DEFAULT 0,
	data_tracks boolean NOT NULL DEFAULT false,

	PRIMARY KEY (release_id, position),
	CONSTRAINT meta_music_medium_position CHECK (position BETWEEN 1 AND 999),
	CONSTRAINT meta_music_medium_texts CHECK ((format IS NULL OR char_length(format) BETWEEN 1 AND 64)
		AND (name IS NULL OR char_length(name) BETWEEN 1 AND 500)),
	CONSTRAINT meta_music_medium_tracks CHECK (track_count BETWEEN 0 AND 1000)
);

-- One recording: one song, on however many releases.
CREATE TABLE meta_music_recording (
	id             bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	mbid           text        NOT NULL UNIQUE,
	title          text        NOT NULL,
	length_ms      integer,
	disambiguation text,
	isrcs          text[]      NOT NULL DEFAULT '{}',
	fetched_at     timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT meta_music_recording_mbid CHECK (mbid ~ '^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$'),
	CONSTRAINT meta_music_recording_texts CHECK (char_length(title) BETWEEN 1 AND 500
		AND (disambiguation IS NULL OR char_length(disambiguation) BETWEEN 1 AND 500)),
	CONSTRAINT meta_music_recording_length CHECK (length_ms IS NULL OR length_ms BETWEEN 1 AND 86399999),
	CONSTRAINT meta_music_recording_isrcs CHECK (cardinality(isrcs) <= 16)
);

-- A track of a medium: what a file is matched to.  Its place is checked at
-- the end of the transaction that stores a release, so that tracks may
-- change places in it.
CREATE TABLE meta_music_track (
	id           bigint  GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	mbid         text    NOT NULL UNIQUE,
	release_id   bigint  NOT NULL,
	medium       integer NOT NULL,
	position     integer NOT NULL,
	number       text,
	title        text    NOT NULL,
	length_ms    integer,
	recording_id bigint  NOT NULL REFERENCES meta_music_recording (id),

	FOREIGN KEY (release_id, medium) REFERENCES meta_music_medium (release_id, position) ON DELETE CASCADE,
	CONSTRAINT meta_music_track_place UNIQUE (release_id, medium, position) DEFERRABLE INITIALLY DEFERRED,
	CONSTRAINT meta_music_track_mbid CHECK (mbid ~ '^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$'),
	CONSTRAINT meta_music_track_position CHECK (position BETWEEN 1 AND 1000),
	CONSTRAINT meta_music_track_texts CHECK (char_length(title) BETWEEN 1 AND 500
		AND (number IS NULL OR char_length(number) BETWEEN 1 AND 16)),
	CONSTRAINT meta_music_track_length CHECK (length_ms IS NULL OR length_ms BETWEEN 1 AND 86399999)
);

CREATE INDEX meta_music_track_recording ON meta_music_track (recording_id);

-- An artist credit, in order, of exactly one album, release, track or
-- recording.  A track whose credit is its release's has none of its own.
CREATE TABLE meta_music_credit (
	id           bigint  GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	title_id     bigint  REFERENCES meta_title (id) ON DELETE CASCADE,
	release_id   bigint  REFERENCES meta_music_release (id) ON DELETE CASCADE,
	track_id     bigint  REFERENCES meta_music_track (id) ON DELETE CASCADE,
	recording_id bigint  REFERENCES meta_music_recording (id) ON DELETE CASCADE,
	position     integer NOT NULL,
	artist_id    bigint  NOT NULL REFERENCES meta_music_artist (id) ON DELETE CASCADE,
	credited     text,
	join_phrase  text,

	CONSTRAINT meta_music_credit_owner CHECK (num_nonnulls(title_id, release_id, track_id, recording_id) = 1),
	CONSTRAINT meta_music_credit_position CHECK (position BETWEEN 0 AND 19),
	CONSTRAINT meta_music_credit_texts CHECK ((credited IS NULL OR char_length(credited) BETWEEN 1 AND 500)
		AND (join_phrase IS NULL OR octet_length(join_phrase) BETWEEN 1 AND 64))
);

CREATE UNIQUE INDEX meta_music_credit_of_title ON meta_music_credit (title_id, position) WHERE title_id IS NOT NULL;
CREATE UNIQUE INDEX meta_music_credit_of_release ON meta_music_credit (release_id, position)
	WHERE release_id IS NOT NULL;
CREATE UNIQUE INDEX meta_music_credit_of_track ON meta_music_credit (track_id, position) WHERE track_id IS NOT NULL;
CREATE UNIQUE INDEX meta_music_credit_of_recording ON meta_music_credit (recording_id, position)
	WHERE recording_id IS NOT NULL;
CREATE INDEX meta_music_credit_artist ON meta_music_credit (artist_id);
