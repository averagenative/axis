-- 20261216032715_books_search.sql - a book's searches, the releases they
-- found, its grabs and its blocklist, and the book categories of each
-- indexer source
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-books-module, stage 1b.)  A book is searched for and grabbed through
-- the same acquisition layer as a film (src/acquire/), with tables of the
-- films' shape (0023_movies.sql and what changed them since):
--
--  - book_search: one search of a book, its cause, outcome and counts.
--  - book_candidate: each release a search considered, with its verdict
--    and reasons; quality holds the format the name states ("epub", or
--    "none" when it states none), not a film's quality.
--  - book_grab: a release handed to a download client for a book, from the
--    claim to its close; at most one open for a book.  A completed grab
--    stays open until the import of books (stage 1c) files it.
--  - book_blocklist: the releases a book's searches pass over.
--  - book_event: the kinds the acquisition layer writes, and the search and
--    the grab an event is about (as movie_event has them).
--  - book: how many automatic searches in a row found nothing acceptable,
--    and since the twentieth, why the book needs attention.
--  - indexer_source.book_categories: the categories a book is asked in at a
--    native indexer whose capabilities cannot be read (7000 and 7020); the
--    capabilities' own book categories are used when they can be.
--  - indexer_source.caps_modes: also the book search and its fields (8, 16,
--    32, 64), so up to 127.
--  - indexer_release.isbn: an ISBN an indexer states for a release.
--
-- Safe on a live database: new tables; columns without a volatile default
-- (constant defaults are kept in the catalogue, no rewrite); checks dropped
-- and added NOT VALID, then validated (a read of each table under a lock
-- that lets reads and writes go on).

-- ── Indexers ────────────────────────────────────────────────────────

ALTER TABLE indexer_source ADD COLUMN book_categories integer[] NOT NULL DEFAULT '{7000,7020}';
ALTER TABLE indexer_source ADD CONSTRAINT indexer_source_book_categories CHECK (
	cardinality(book_categories) BETWEEN 0 AND 16) NOT VALID;
ALTER TABLE indexer_source VALIDATE CONSTRAINT indexer_source_book_categories;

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
	AND caps_modes BETWEEN 0 AND 127 AND caps_movie_ids BETWEEN 0 AND 7 AND caps_tv_ids BETWEEN 0 AND 7
	AND (caps_limit_max IS NULL OR caps_limit_max BETWEEN 1 AND 100000)
	AND (caps_limit_default IS NULL OR caps_limit_default BETWEEN 1 AND 100000)
	AND cardinality(caps_categories) <= 100
	AND (api_used IS NULL OR api_used >= 0) AND (api_max IS NULL OR api_max >= 0)
	AND (grab_used IS NULL OR grab_used >= 0) AND (grab_max IS NULL OR grab_max >= 0)
	AND (hold_message IS NULL OR (char_length(hold_message) BETWEEN 1 AND 300
	     AND hold_message !~ '[\x01-\x1f\x7f]'))) NOT VALID;
ALTER TABLE indexer_source VALIDATE CONSTRAINT indexer_source_native_form;

ALTER TABLE indexer_release ADD COLUMN isbn text;
ALTER TABLE indexer_release ADD CONSTRAINT indexer_release_isbn CHECK (
	isbn IS NULL OR isbn ~ '^97[89][0-9]{10}$') NOT VALID;
ALTER TABLE indexer_release VALIDATE CONSTRAINT indexer_release_isbn;

-- ── A book's searches ───────────────────────────────────────────────

CREATE TABLE book_search (
	id           bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	book_id      bigint      NOT NULL REFERENCES book (id) ON DELETE CASCADE,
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

	CONSTRAINT book_search_cause CHECK (cause IN ('added', 'manual', 'scheduled', 'retry', 'profile', 'list')),
	CONSTRAINT book_search_outcome CHECK (outcome IS NULL OR outcome IN ('grabbed', 'nothing_found',
		'none_acceptable', 'exhausted', 'no_indexer', 'indexer_error', 'no_client', 'client_error', 'root_offline',
		'profile_unusable', 'metadata_missing', 'in_flight', 'failed', 'listed', 'waiting')),
	CONSTRAINT book_search_finished CHECK ((finished_at IS NULL) = (outcome IS NULL)),
	CONSTRAINT book_search_counts CHECK (n_sources >= 0 AND n_found >= 0 AND n_accepted >= 0 AND n_compared >= 0),
	CONSTRAINT book_search_texts CHECK (
		(requested_by IS NULL OR char_length(requested_by) BETWEEN 1 AND 200)
		AND (outcome_text IS NULL OR char_length(outcome_text) <= 2000)
		AND (how IS NULL OR char_length(how) <= 1000))
);

CREATE INDEX book_search_book ON book_search (book_id, id DESC);
CREATE INDEX book_search_unfinished ON book_search (started_at) WHERE finished_at IS NULL;

CREATE TABLE book_candidate (
	id           bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	search_id    bigint      NOT NULL REFERENCES book_search (id) ON DELETE CASCADE,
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

	CONSTRAINT book_candidate_position UNIQUE (search_id, position),
	CONSTRAINT book_candidate_form CHECK (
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
	CONSTRAINT book_candidate_quality CHECK (quality IN ('none', 'epub', 'kepub', 'azw3', 'azw', 'mobi', 'pdf'))
);

CREATE TABLE book_grab (
	id             bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	book_id        bigint      NOT NULL REFERENCES book (id) ON DELETE CASCADE,
	search_id      bigint      REFERENCES book_search (id) ON DELETE SET NULL,
	candidate_id   bigint      REFERENCES book_candidate (id) ON DELETE SET NULL,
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

	CONSTRAINT book_grab_close CHECK ((closed_at IS NULL) = (close_reason IS NULL)),
	CONSTRAINT book_grab_close_reason CHECK (close_reason IS NULL OR close_reason IN ('not_sent', 'failed', 'stalled',
		'gone', 'not_taken', 'removed', 'abandoned', 'given_up', 'imported', 'dismissed', 'files_gone',
		'not_imported', 'deleted', 'replaced')),
	CONSTRAINT book_grab_removal CHECK (removal IS NULL OR removal IN ('pending', 'done', 'failed', 'kept')),
	CONSTRAINT book_grab_set_aside CHECK ((set_aside IS NULL OR set_aside IN ('anyway', 'hand'))
		AND jsonb_typeof(replaces_files) = 'array'),
	CONSTRAINT book_grab_forced CHECK ((jsonb_typeof(forced) = 'array' AND jsonb_array_length(forced) = 0)
		OR (set_aside = 'hand' AND bound)),
	CONSTRAINT book_grab_form CHECK (
		char_length(release_name) BETWEEN 1 AND 300
		AND protocol IN ('usenet', 'torrent')
		AND (info_hash IS NULL OR info_hash ~ '^[0-9a-f]{40}$')
		AND char_length(name_key) BETWEEN 1 AND 400
		AND (grabbed_by IS NULL OR char_length(grabbed_by) BETWEEN 1 AND 200)
		AND (why IS NULL OR char_length(why) <= 2000)
		AND (close_text IS NULL OR char_length(close_text) <= 1000)
		AND (removal_text IS NULL OR char_length(removal_text) <= 1000))
);

CREATE UNIQUE INDEX book_grab_one_open ON book_grab (book_id) WHERE closed_at IS NULL;
CREATE INDEX book_grab_book ON book_grab (book_id, id DESC);
CREATE INDEX book_grab_download ON book_grab (download_id) WHERE download_id IS NOT NULL;
CREATE INDEX book_grab_search ON book_grab (search_id) WHERE search_id IS NOT NULL;
CREATE INDEX book_grab_candidate ON book_grab (candidate_id) WHERE candidate_id IS NOT NULL;
CREATE INDEX book_grab_age ON book_grab (closed_at, id) WHERE closed_at IS NOT NULL;
CREATE INDEX book_grab_hand_failed ON book_grab (book_id, id)
	WHERE set_aside = 'hand' AND close_reason IN ('failed', 'stalled', 'gone', 'not_taken');

CREATE TABLE book_blocklist (
	id           bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	book_id      bigint      NOT NULL REFERENCES book (id) ON DELETE CASCADE,
	key          text        NOT NULL,
	name_key     text        NOT NULL,
	info_hash    text,
	release_name text        NOT NULL,
	indexer      text,
	reason       text        NOT NULL,
	reason_text  text,
	grab_id      bigint      REFERENCES book_grab (id) ON DELETE SET NULL,
	created_by   text,
	created_at   timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT book_blocklist_unique UNIQUE (book_id, key),
	CONSTRAINT book_blocklist_form CHECK (
		(key ~ '^hash:[0-9a-f]{40}$' OR (key LIKE 'name:%' AND char_length(key) <= 410))
		AND char_length(name_key) BETWEEN 1 AND 400
		AND (info_hash IS NULL OR info_hash ~ '^[0-9a-f]{40}$')
		AND char_length(release_name) BETWEEN 1 AND 300
		AND reason IN ('failed', 'stalled', 'gone', 'not_taken', 'unfetchable', 'refused', 'given_up', 'blocked')
		AND (reason_text IS NULL OR char_length(reason_text) <= 1000)
		AND (created_by IS NULL OR char_length(created_by) BETWEEN 1 AND 200))
);

CREATE INDEX book_blocklist_grab ON book_blocklist (grab_id) WHERE grab_id IS NOT NULL;

-- ── The book and its history ────────────────────────────────────────

ALTER TABLE book ADD COLUMN searches_unfound integer NOT NULL DEFAULT 0;
ALTER TABLE book ADD COLUMN attention text;
ALTER TABLE book ADD CONSTRAINT book_attention CHECK (
	searches_unfound >= 0
	AND (attention IS NULL OR (char_length(attention) BETWEEN 1 AND 1000 AND attention !~ '[\x01-\x1f\x7f]')))
	NOT VALID;
ALTER TABLE book VALIDATE CONSTRAINT book_attention;

ALTER TABLE book_event ADD COLUMN search_id bigint;
ALTER TABLE book_event ADD COLUMN grab_id bigint;
ALTER TABLE book_event DROP CONSTRAINT book_event_kind;
ALTER TABLE book_event ADD CONSTRAINT book_event_kind CHECK (kind IN ('added', 'removed', 'changed', 'searched',
	'skipped', 'grabbed', 'not_sent', 'failed', 'blocklisted', 'unblocked', 'removal', 'completed', 'abandoned',
	'attention')) NOT VALID;
ALTER TABLE book_event VALIDATE CONSTRAINT book_event_kind;
