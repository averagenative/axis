-- 20261225101744_music_search.sql - an album's searches, the releases they
-- found, its grabs and its blocklist, and the music categories of each
-- indexer source
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 1b.)  An album is searched for and grabbed
-- through the same acquisition layer as a film and a book (src/acquire/),
-- with tables of the books' shape (20261216032715_books_search.sql and what
-- changed them since):
--
--  - music_search: one search of an album, its cause, outcome and counts.
--  - music_candidate: each release a search considered, with its verdict
--    and reasons; quality holds the format the name states, as a format
--    profile names it ("FLAC", "MP3 V0"), "lossless", "MP3" or "other" when
--    it says less, or "none" when it states none.
--  - music_grab: a release handed to a download client for an album, from
--    the claim to its close; at most one open for an album.  A completed
--    grab stays open until the import of music (stage 1c) files it: the
--    album is "To import" meanwhile, and its download stays where the client
--    put it.
--  - music_blocklist: the releases an album's searches pass over.
--  - music_event: the kinds the acquisition layer writes, and the search and
--    the grab an event is about (as book_event has them).
--  - music_profile.kept_as: the conversion targets of design.md section 4
--    besides "fetched" (stage 7 converts; nothing does yet).
--  - music_profile.new_albums and the built-in profile "MP3 first" (the
--    owner's decision of 2026-12-25): MP3 V0 and MP3 320 preferred, FLAC
--    and FLAC 24-bit, then MP3 V2, taken only after its wait of 1 day
--    without a preferred one (the owner set it on the same day: "wait 1
--    day for flac").  New albums take it when the setting
--    music.default_profile names no profile; "Lossless" stays a choice.
--  - indexer_source.music_categories: the categories an album is asked in
--    at a native indexer whose capabilities cannot be read (3000, 3010 and
--    3040); the capabilities' own music categories are used when they can
--    be.
--  - indexer_source.caps_modes: also the music search and its fields (128,
--    256, 512, 1024), so up to 2047.
--
-- An album needs attention after 20 automatic searches in a row without an
-- acceptable release: music_album.searches_unfound (migration music_module)
-- says so, and the album's state reads it; no column is added.
--
-- Safe on a live database, though not without locks.  The file runs in one
-- transaction (src/db/axis-db-migrate.c), so every lock below is held until
-- it commits, and migrations run with lock_timeout off: a lock waits behind
-- any longer transaction that holds the table.  ADD COLUMN, DROP CONSTRAINT
-- and ADD CONSTRAINT take an ACCESS EXCLUSIVE lock on indexer_source,
-- music_profile and music_event (adding a check NOT VALID and validating it
-- after saves nothing here, since the stronger lock is held to the end
-- anyway).  The new tables' foreign keys take a SHARE ROW EXCLUSIVE lock on
-- music_album and download, and the index of the profile new albums take a
-- SHARE lock on music_profile.  Nothing is rewritten: the new column's
-- default is a constant, kept in the catalogue.  The tables are small
-- (indexer_source and music_profile hold a few rows, and music_event only
-- what the Music module wrote since stage 1a), so the locks are held for
-- moments.

-- ── Indexers ────────────────────────────────────────────────────────

ALTER TABLE indexer_source ADD COLUMN music_categories integer[] NOT NULL DEFAULT '{3000,3010,3040}';
ALTER TABLE indexer_source ADD CONSTRAINT indexer_source_music_categories CHECK (
	cardinality(music_categories) BETWEEN 0 AND 16) NOT VALID;
ALTER TABLE indexer_source VALIDATE CONSTRAINT indexer_source_music_categories;

ALTER TABLE indexer_source DROP CONSTRAINT indexer_source_native_form;
ALTER TABLE indexer_source ADD CONSTRAINT indexer_source_native_form CHECK (
	priority BETWEEN 1 AND 50
	AND cardinality(movie_categories) BETWEEN 0 AND 16
	AND cardinality(tv_categories) BETWEEN 0 AND 16
	AND (files_origin IS NULL OR (char_length(files_origin) BETWEEN 8 AND 255
	     AND files_origin ~ '^https?://[^/?#@\s]+$'))
	AND (files_origin_seen IS NULL OR (char_length(files_origin_seen) BETWEEN 8 AND 255
	     AND files_origin_seen ~ '^https?://[^/?#@\s]+$'))
	AND (caps_problem IS NULL OR (char_length(caps_problem) BETWEEN 1 AND 300
	     AND caps_problem !~ '[\x01-\x1f\x7f]'))
	AND caps_modes BETWEEN 0 AND 2047 AND caps_movie_ids BETWEEN 0 AND 7 AND caps_tv_ids BETWEEN 0 AND 7
	AND (caps_limit_max IS NULL OR caps_limit_max BETWEEN 1 AND 100000)
	AND (caps_limit_default IS NULL OR caps_limit_default BETWEEN 1 AND 100000)
	AND cardinality(caps_categories) <= 100
	AND (api_used IS NULL OR api_used >= 0) AND (api_max IS NULL OR api_max >= 0)
	AND (grab_used IS NULL OR grab_used >= 0) AND (grab_max IS NULL OR grab_max >= 0)
	AND (hold_message IS NULL OR (char_length(hold_message) BETWEEN 1 AND 300
	     AND hold_message !~ '[\x01-\x1f\x7f]'))) NOT VALID;
ALTER TABLE indexer_source VALIDATE CONSTRAINT indexer_source_native_form;

-- ── What a format is kept as ────────────────────────────────────────

ALTER TABLE music_profile DROP CONSTRAINT music_profile_kept_as;
ALTER TABLE music_profile ADD CONSTRAINT music_profile_kept_as CHECK (cardinality(kept_as) = cardinality(formats)
	AND kept_as <@ ARRAY['fetched', 'MP3 V0', 'MP3 320', 'Opus 128', 'FLAC 16-bit']::text[]) NOT VALID;
ALTER TABLE music_profile VALIDATE CONSTRAINT music_profile_kept_as;

-- ── The built-in profile new albums take ────────────────────────────

-- At most one profile is the one new albums take when the setting names
-- none (axis_music_default_profile()).
ALTER TABLE music_profile ADD COLUMN new_albums boolean NOT NULL DEFAULT false;
CREATE UNIQUE INDEX music_profile_new_albums ON music_profile (new_albums) WHERE new_albums;

-- MP3 needs no converting to play everywhere (the owner, 2026-12-25: "I
-- prefer mp3 v0/320 now, so we don't have to convert").  A lossless release
-- is taken only when no preferred MP3 comes within the wait, and MP3 V2
-- after it, as "MP3 for players" places it.
INSERT INTO music_profile (name, formats, preferred, kept_as, wait_days, built_in, new_albums) VALUES
	('MP3 first', ARRAY['MP3 V0', 'MP3 320', 'FLAC', 'FLAC 24-bit', 'MP3 V2'], 2,
	 ARRAY['fetched', 'fetched', 'fetched', 'fetched', 'fetched'], 1, true, true);

-- ── An album's searches ─────────────────────────────────────────────

CREATE TABLE music_search (
	id           bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	album_id     bigint      NOT NULL REFERENCES music_album (id) ON DELETE CASCADE,
	cause        text        NOT NULL,
	requested_by text,
	started_at   timestamptz NOT NULL DEFAULT now(),
	finished_at  timestamptz,
	outcome      text,
	outcome_text text,
	how          text,
	n_sources    integer     NOT NULL DEFAULT 0,
	n_found      integer     NOT NULL DEFAULT 0,
	n_accepted   integer     NOT NULL DEFAULT 0,
	n_compared   integer     NOT NULL DEFAULT 0,

	CONSTRAINT music_search_cause CHECK (cause IN ('added', 'manual', 'scheduled', 'retry', 'profile', 'list',
		'arrived')),
	CONSTRAINT music_search_outcome CHECK (outcome IS NULL OR outcome IN ('grabbed', 'nothing_found',
		'none_acceptable', 'exhausted', 'no_indexer', 'indexer_error', 'no_client', 'client_error', 'root_offline',
		'profile_unusable', 'metadata_missing', 'in_flight', 'failed', 'listed', 'waiting')),
	CONSTRAINT music_search_finished CHECK ((finished_at IS NULL) = (outcome IS NULL)),
	CONSTRAINT music_search_counts CHECK (n_sources >= 0 AND n_found >= 0 AND n_accepted >= 0 AND n_compared >= 0),
	CONSTRAINT music_search_texts CHECK (
		(requested_by IS NULL OR char_length(requested_by) BETWEEN 1 AND 200)
		AND (outcome_text IS NULL OR char_length(outcome_text) <= 2000)
		AND (how IS NULL OR char_length(how) <= 1000))
);

CREATE INDEX music_search_album ON music_search (album_id, id DESC);
CREATE INDEX music_search_unfinished ON music_search (started_at) WHERE finished_at IS NULL;

CREATE TABLE music_candidate (
	id           bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	search_id    bigint      NOT NULL REFERENCES music_search (id) ON DELETE CASCADE,
	position     integer     NOT NULL,
	release_id   bigint      NOT NULL,
	source_id    bigint      NOT NULL,
	name         text        NOT NULL,
	protocol     text        NOT NULL,
	size_bytes   bigint,
	published_at timestamptz,
	seeders      integer,
	indexer      text,
	indexer_id   bigint      NOT NULL DEFAULT 0,
	info_hash    text,
	name_key     text        NOT NULL,
	quality      text        NOT NULL,
	match        text        NOT NULL,
	match_text   text,
	accepted     boolean     NOT NULL,
	safety       boolean     NOT NULL,
	blocklisted  boolean     NOT NULL DEFAULT false,
	rank         integer     NOT NULL DEFAULT 0,
	score        integer     NOT NULL DEFAULT 0,
	reasons      jsonb       NOT NULL DEFAULT '[]',
	note         text,

	CONSTRAINT music_candidate_position UNIQUE (search_id, position),
	CONSTRAINT music_candidate_form CHECK (
		char_length(name) BETWEEN 1 AND 300 AND name !~ '[\x01-\x1f\x7f]'
		AND protocol IN ('usenet', 'torrent')
		AND match IN ('match', 'none', 'ambiguous')
		AND (info_hash IS NULL OR info_hash ~ '^[0-9a-f]{40}$')
		AND char_length(name_key) BETWEEN 1 AND 400
		AND (indexer IS NULL OR char_length(indexer) <= 100)
		AND (match_text IS NULL OR char_length(match_text) <= 1000)
		AND (note IS NULL OR char_length(note) <= 1000)
		AND jsonb_typeof(reasons) = 'array'
		AND rank >= 0
		AND (size_bytes IS NULL OR size_bytes >= 0)
		AND (seeders IS NULL OR seeders >= 0)),
	CONSTRAINT music_candidate_quality CHECK (quality IN ('none', 'FLAC', 'FLAC 24-bit', 'ALAC', 'ALAC 24-bit',
		'WavPack', 'APE', 'WAV', 'MP3 320', 'MP3 V0', 'MP3 V2', 'MP3 256', 'MP3 192', 'AAC', 'Opus', 'Vorbis',
		'lossless', 'MP3', 'other'))
);

CREATE TABLE music_grab (
	id             bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	album_id       bigint      NOT NULL REFERENCES music_album (id) ON DELETE CASCADE,
	search_id      bigint      REFERENCES music_search (id) ON DELETE SET NULL,
	candidate_id   bigint      REFERENCES music_candidate (id) ON DELETE SET NULL,
	release_name   text        NOT NULL,
	protocol       text        NOT NULL,
	source_id      bigint,
	indexer        text,
	indexer_id     bigint      NOT NULL DEFAULT 0,
	size_bytes     bigint,
	quality        text,
	name_key       text        NOT NULL,
	info_hash      text,
	why            text,
	manual         boolean     NOT NULL DEFAULT false,
	grabbed_by     text,
	download_id    bigint      REFERENCES download (id) ON DELETE SET NULL,
	created_at     timestamptz NOT NULL DEFAULT now(),
	sent_at        timestamptz,
	completed_at   timestamptz,
	closed_at      timestamptz,
	close_reason   text,
	close_text     text,
	removal        text,
	removal_text   text,
	retry_at       timestamptz,
	set_aside      text,
	replaces_files jsonb       NOT NULL DEFAULT '[]',
	numbering_ok   boolean     NOT NULL DEFAULT false,
	forced         jsonb       NOT NULL DEFAULT '[]',
	bound          boolean     NOT NULL DEFAULT false,

	CONSTRAINT music_grab_close CHECK ((closed_at IS NULL) = (close_reason IS NULL)),
	CONSTRAINT music_grab_close_reason CHECK (close_reason IS NULL OR close_reason IN ('not_sent', 'failed',
		'stalled', 'gone', 'not_taken', 'removed', 'abandoned', 'given_up', 'imported', 'dismissed', 'files_gone',
		'not_imported', 'deleted', 'replaced', 'fake')),
	CONSTRAINT music_grab_removal CHECK (removal IS NULL OR removal IN ('pending', 'done', 'failed', 'kept')),
	CONSTRAINT music_grab_set_aside CHECK ((set_aside IS NULL OR set_aside IN ('anyway', 'hand'))
		AND jsonb_typeof(replaces_files) = 'array'),
	CONSTRAINT music_grab_forced CHECK ((jsonb_typeof(forced) = 'array' AND jsonb_array_length(forced) = 0)
		OR (set_aside = 'hand' AND bound)),
	CONSTRAINT music_grab_form CHECK (
		char_length(release_name) BETWEEN 1 AND 300
		AND protocol IN ('usenet', 'torrent')
		AND (info_hash IS NULL OR info_hash ~ '^[0-9a-f]{40}$')
		AND char_length(name_key) BETWEEN 1 AND 400
		AND (grabbed_by IS NULL OR char_length(grabbed_by) BETWEEN 1 AND 200)
		AND (why IS NULL OR char_length(why) <= 2000)
		AND (close_text IS NULL OR char_length(close_text) <= 1000)
		AND (removal_text IS NULL OR char_length(removal_text) <= 1000))
);

CREATE UNIQUE INDEX music_grab_one_open ON music_grab (album_id) WHERE closed_at IS NULL;
CREATE INDEX music_grab_album ON music_grab (album_id, id DESC);
CREATE INDEX music_grab_download ON music_grab (download_id) WHERE download_id IS NOT NULL;
CREATE INDEX music_grab_search ON music_grab (search_id) WHERE search_id IS NOT NULL;
CREATE INDEX music_grab_candidate ON music_grab (candidate_id) WHERE candidate_id IS NOT NULL;
CREATE INDEX music_grab_age ON music_grab (closed_at, id) WHERE closed_at IS NOT NULL;
CREATE INDEX music_grab_hand_failed ON music_grab (album_id, id)
	WHERE set_aside = 'hand' AND close_reason IN ('failed', 'stalled', 'gone', 'not_taken', 'fake');

CREATE TABLE music_blocklist (
	id           bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	album_id     bigint      NOT NULL REFERENCES music_album (id) ON DELETE CASCADE,
	key          text        NOT NULL,
	name_key     text        NOT NULL,
	info_hash    text,
	release_name text        NOT NULL,
	indexer      text,
	reason       text        NOT NULL,
	reason_text  text,
	grab_id      bigint      REFERENCES music_grab (id) ON DELETE SET NULL,
	created_by   text,
	created_at   timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT music_blocklist_unique UNIQUE (album_id, key),
	CONSTRAINT music_blocklist_form CHECK (
		(key ~ '^hash:[0-9a-f]{40}$' OR (key LIKE 'name:%' AND char_length(key) <= 410))
		AND char_length(name_key) BETWEEN 1 AND 400
		AND (info_hash IS NULL OR info_hash ~ '^[0-9a-f]{40}$')
		AND char_length(release_name) BETWEEN 1 AND 300
		AND reason IN ('failed', 'stalled', 'gone', 'not_taken', 'unfetchable', 'refused', 'given_up', 'blocked',
			'fake')
		AND (reason_text IS NULL OR char_length(reason_text) <= 1000)
		AND (created_by IS NULL OR char_length(created_by) BETWEEN 1 AND 200))
);

CREATE INDEX music_blocklist_grab ON music_blocklist (grab_id) WHERE grab_id IS NOT NULL;

-- ── The album's history ─────────────────────────────────────────────

ALTER TABLE music_event ADD COLUMN search_id bigint;
ALTER TABLE music_event ADD COLUMN grab_id bigint;
ALTER TABLE music_event DROP CONSTRAINT music_event_kind;
ALTER TABLE music_event ADD CONSTRAINT music_event_kind CHECK (kind IN ('added', 'removed', 'changed',
	'release_chosen', 'searched', 'skipped', 'grabbed', 'not_sent', 'failed', 'blocklisted', 'unblocked', 'removal',
	'completed', 'abandoned', 'attention')) NOT VALID;
ALTER TABLE music_event VALIDATE CONSTRAINT music_event_kind;

CREATE INDEX music_event_grab ON music_event (grab_id) WHERE grab_id IS NOT NULL;
