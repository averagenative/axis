-- 20261222063247_books_sources.sql - the direct sources of Books: a site
-- that Axis searches and fetches a file from itself
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-books-module, stage 6, design.md section 5, "Direct sources".)  A
-- direct source is a definition that an administrator installs, read as data
-- (src/indexer/def/axis-def-source.h), and off until they switch it on.  A
-- release of it has a protocol of its own, "direct", and is fetched by a
-- built-in download client, as a YouTube video is.
--
--  - book_source: an installed source: its definition as it was installed,
--    whether it is on, who switched it on and when, the host when the
--    definition leaves it to a setting, the key when it takes one (a secret:
--    never selected for a page), its limits where an administrator set them
--    lower than the definition's, the quota last read and when, and why and
--    until when it rests (a browser challenge, an answer that is not the
--    source's, no answer, a wait it asked for, its quota spent, its key
--    refused).  Its revision goes up when its host or its definition's text
--    changes: what was found or failed before is then no longer its.
--  - book_source_use: one row for each search and each fetch, so that a
--    limit a minute and a day is counted from rows and survives a restart.
--    Rows older than eight days are removed as new ones are written.
--  - book_source_release: what a search found, kept for a day: what the book's
--    search shows and a grab refers to.  "fields" is what the source gave of
--    the file, which its fetch steps use; "file_key" is what tells the file
--    from another at every search (a checksum that the source states, or a
--    checksum of its own lasting name of the file).
--  - book_source_fetch: one fetch of a file, which the built-in client
--    lists: its state and progress, what the file must be, the volume whose
--    work area it is written into (.axis-work/direct-<id>), and, when it
--    failed, whether the release, the source or Axis itself is at fault, and
--    whether the failure counts against the release.
--  - book_source_way: how each way to the file that a fetch took failed (a
--    source that takes its MD5, then the source that listed it).  The third
--    failure of a file at a source that counts, within seven days, is the
--    release's; a way that failed by the release's fault is not taken again
--    for that file for seven days.
--  - download.protocol, import.protocol, book_grab.protocol and
--    book_candidate.protocol gain 'direct'.
--  - download.failure gains 'source': a file of a direct source that was not
--    fetched for a reason that is not the release's (the source rests, its
--    quota is spent, it did not answer; Axis's own disk failed).  Such a
--    release goes on no blocklist, and plugin_grab_facts() says so of a
--    book's grab ("blocklist").
--
-- Safe on a live database: the five tables are new and empty.  Each check
-- that changes is dropped and added again NOT VALID, then validated: it
-- allows everything the old one did, so no row can fail it.  The migration
-- runs in one transaction, so download, import, book_grab and
-- book_candidate are each locked from the drop until the commit, for one
-- read of each.  The new tables' references hold writes to volume until then
-- too.  One function is replaced in place.

ALTER TABLE download DROP CONSTRAINT download_protocol;
ALTER TABLE download ADD CONSTRAINT download_protocol
	CHECK (protocol IN ('usenet', 'torrent', 'youtube', 'direct')) NOT VALID;
ALTER TABLE download VALIDATE CONSTRAINT download_protocol;

ALTER TABLE download DROP CONSTRAINT download_failure;
ALTER TABLE download ADD CONSTRAINT download_failure CHECK (failure IS NULL OR failure IN ('incomplete', 'retention',
	'repair', 'password', 'unpack', 'space', 'refused', 'aborted', 'fetch', 'files', 'source', 'other')) NOT VALID;
ALTER TABLE download VALIDATE CONSTRAINT download_failure;

ALTER TABLE import DROP CONSTRAINT import_protocol;
ALTER TABLE import ADD CONSTRAINT import_protocol
	CHECK (protocol IS NULL OR protocol IN ('usenet', 'torrent', 'youtube', 'direct')) NOT VALID;
ALTER TABLE import VALIDATE CONSTRAINT import_protocol;

ALTER TABLE book_candidate DROP CONSTRAINT book_candidate_form;
ALTER TABLE book_candidate ADD CONSTRAINT book_candidate_form CHECK (
	char_length(name) BETWEEN 1 AND 300 AND name !~ '[\x01-\x1f\x7f]'
	AND protocol IN ('usenet', 'torrent', 'direct')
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
ALTER TABLE book_candidate VALIDATE CONSTRAINT book_candidate_form;

ALTER TABLE book_grab DROP CONSTRAINT book_grab_form;
ALTER TABLE book_grab ADD CONSTRAINT book_grab_form CHECK (
	char_length(release_name) BETWEEN 1 AND 300
	AND protocol IN ('usenet', 'torrent', 'direct')
	AND (info_hash IS NULL OR info_hash ~ '^[0-9a-f]{40}$')
	AND char_length(name_key) BETWEEN 1 AND 400
	AND (grabbed_by IS NULL OR char_length(grabbed_by) BETWEEN 1 AND 200)
	AND (why IS NULL OR char_length(why) <= 2000)
	AND (close_text IS NULL OR char_length(close_text) <= 1000)
	AND (removal_text IS NULL OR char_length(removal_text) <= 1000)) NOT VALID;
ALTER TABLE book_grab VALIDATE CONSTRAINT book_grab_form;

CREATE TABLE book_source (
	id               bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	-- The definition's own id, and what it said when it was installed.
	definition_id    text        NOT NULL,
	name             text        NOT NULL,
	version          integer     NOT NULL DEFAULT 0,
	definition       text        NOT NULL,
	enabled          boolean     NOT NULL DEFAULT false,
	enabled_by       text,
	enabled_at       timestamptz,
	-- The host when the definition leaves it to a setting, and the key when
	-- it takes one: a secret.
	host             text,
	secret           text,
	-- Up by one when its host or its definition's text changes.
	revision         integer     NOT NULL DEFAULT 1,
	-- Its limits where an administrator set them (the lower of the two holds).
	searches_minute  integer,
	searches_day     integer,
	fetches_minute   integer,
	fetches_day      integer,
	wait_s           integer,
	-- The quota that an answer last gave.
	quota_left       integer,
	quota_day        integer,
	quota_read_at    timestamptz,
	-- Before when no request is sent to it: the wait between two.
	next_request_at  timestamptz,
	-- Why it is not asked, and until when ('infinity': until a person acts).
	rest_reason      text,
	rest_until       timestamptz,
	-- Its last refusal, in words, and when.
	refusal          text,
	refused_at       timestamptz,
	installed_by     text,
	installed_at     timestamptz NOT NULL DEFAULT now(),
	updated_at       timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT book_source_definition_unique UNIQUE (definition_id),
	CONSTRAINT book_source_form CHECK (
		definition_id ~ '^[A-Za-z0-9._-]{1,64}$'
		AND char_length(name) BETWEEN 1 AND 60 AND name !~ '[\x01-\x1f\x7f]'
		AND version BETWEEN 0 AND 1000000
		AND revision > 0
		AND octet_length(definition) BETWEEN 1 AND 262144
		AND (enabled_by IS NULL OR char_length(enabled_by) BETWEEN 1 AND 200)
		AND (installed_by IS NULL OR char_length(installed_by) BETWEEN 1 AND 200)
		AND (host IS NULL OR host ~ '^[a-z0-9][a-z0-9.-]{0,199}(:[0-9]{1,5})?$')
		AND (secret IS NULL OR char_length(secret) BETWEEN 1 AND 1024)
		AND (refusal IS NULL OR char_length(refusal) BETWEEN 1 AND 500)),
	CONSTRAINT book_source_limits CHECK (
		(searches_minute IS NULL OR searches_minute BETWEEN 1 AND 60)
		AND (searches_day IS NULL OR searches_day BETWEEN 1 AND 10000)
		AND (fetches_minute IS NULL OR fetches_minute BETWEEN 1 AND 60)
		AND (fetches_day IS NULL OR fetches_day BETWEEN 1 AND 10000)
		AND (wait_s IS NULL OR wait_s BETWEEN 0 AND 60)
		AND (quota_left IS NULL OR quota_left >= 0)
		AND (quota_day IS NULL OR quota_day >= 0)),
	CONSTRAINT book_source_rest CHECK ((rest_reason IS NULL) = (rest_until IS NULL)
		AND (rest_reason IS NULL OR rest_reason IN ('challenge', 'not_itself', 'no_answer', 'asked', 'quota', 'key'))),
	CONSTRAINT book_source_switched CHECK (NOT enabled OR enabled_at IS NOT NULL)
);

CREATE TABLE book_source_use (
	id         bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	source_id  bigint      NOT NULL REFERENCES book_source (id) ON DELETE CASCADE,
	kind       text        NOT NULL,
	-- The book it was for: a number and no reference, since the row is a count.
	book_id    bigint,
	used_at    timestamptz NOT NULL DEFAULT now(),
	-- A search that was answered (what it found is kept for a while).
	answered   boolean     NOT NULL DEFAULT false,

	CONSTRAINT book_source_use_kind CHECK (kind IN ('search', 'fetch'))
);

CREATE INDEX book_source_use_counted ON book_source_use (source_id, kind, used_at);
CREATE INDEX book_source_use_age ON book_source_use (used_at);

CREATE TABLE book_source_release (
	id          bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	source_id   bigint      NOT NULL REFERENCES book_source (id) ON DELETE CASCADE,
	use_id      bigint      NOT NULL REFERENCES book_source_use (id) ON DELETE CASCADE,
	name        text        NOT NULL,
	title       text        NOT NULL,
	authors     text,
	year        integer,
	language    text,
	format      text,
	size_bytes  bigint,
	md5         text,
	sha1        text,
	sha256      text,
	isbn        text,
	file_key    text        NOT NULL,
	fields      jsonb       NOT NULL DEFAULT '{}',
	found_at    timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT book_source_release_form CHECK (
		char_length(name) BETWEEN 1 AND 300 AND name !~ '[\x01-\x1f\x7f]'
		AND char_length(title) BETWEEN 1 AND 300
		AND (authors IS NULL OR char_length(authors) BETWEEN 1 AND 300)
		AND (language IS NULL OR char_length(language) BETWEEN 1 AND 40)
		AND (format IS NULL OR format IN ('epub', 'kepub', 'azw3', 'azw', 'mobi', 'pdf'))
		AND (size_bytes IS NULL OR size_bytes >= 0)
		AND (md5 IS NULL OR md5 ~ '^[0-9a-f]{32}$')
		AND (sha1 IS NULL OR sha1 ~ '^[0-9a-f]{40}$')
		AND (sha256 IS NULL OR sha256 ~ '^[0-9a-f]{64}$')
		AND (isbn IS NULL OR isbn ~ '^97[89][0-9]{10}$')
		AND file_key ~ '^(md5|sha1|sha256|id):[0-9a-f]{32,64}$'
		AND jsonb_typeof(fields) = 'object')
);

CREATE INDEX book_source_release_source ON book_source_release (source_id);
CREATE INDEX book_source_release_use ON book_source_release (use_id);
CREATE INDEX book_source_release_age ON book_source_release (found_at);

CREATE TABLE book_source_fetch (
	id           bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	-- The source, and its name for a page once it is removed.
	source_id    bigint      REFERENCES book_source (id) ON DELETE SET NULL,
	source_name  text        NOT NULL,
	-- The source's revision when it listed the release.
	revision     integer     NOT NULL,
	release_name text        NOT NULL,
	file_key     text        NOT NULL,
	-- What the file must be.
	format       text,
	size_bytes   bigint,
	max_bytes    bigint      NOT NULL,
	md5          text,
	sha1         text,
	sha256       text,
	fields       jsonb       NOT NULL DEFAULT '{}',
	state        text        NOT NULL DEFAULT 'queued',
	job_id       bigint,
	-- The volume whose work area it is written into, and there the folder
	-- "direct-<id>" while it is there.
	volume_id    bigint      REFERENCES volume (id) ON DELETE SET NULL,
	folder       boolean     NOT NULL DEFAULT false,
	done_bytes   bigint,
	-- Why it failed, in words, whose fault it is ('here': Axis's own disk or
	-- outbound interface), and whether the source's counts against the release.
	message      text,
	fault        text,
	counted      boolean     NOT NULL DEFAULT false,
	created_at   timestamptz NOT NULL DEFAULT now(),
	updated_at   timestamptz NOT NULL DEFAULT now(),
	finished_at  timestamptz,

	CONSTRAINT book_source_fetch_state CHECK (state IN ('queued', 'fetching', 'fetched', 'failed', 'removed')),
	CONSTRAINT book_source_fetch_form CHECK (
		char_length(source_name) BETWEEN 1 AND 60
		AND char_length(release_name) BETWEEN 1 AND 300 AND release_name !~ '[\x01-\x1f\x7f]'
		AND (format IS NULL OR format IN ('epub', 'kepub', 'azw3', 'azw', 'mobi', 'pdf'))
		AND (size_bytes IS NULL OR size_bytes >= 0)
		AND max_bytes > 0
		AND revision > 0
		AND file_key ~ '^(md5|sha1|sha256|id):[0-9a-f]{32,64}$'
		AND (md5 IS NULL OR md5 ~ '^[0-9a-f]{32}$')
		AND (sha1 IS NULL OR sha1 ~ '^[0-9a-f]{40}$')
		AND (sha256 IS NULL OR sha256 ~ '^[0-9a-f]{64}$')
		AND jsonb_typeof(fields) = 'object'
		AND (done_bytes IS NULL OR done_bytes >= 0)
		AND (message IS NULL OR char_length(message) BETWEEN 1 AND 300)
		AND (fault IS NULL OR fault IN ('release', 'source', 'here'))
		AND ((state = 'failed') = (fault IS NOT NULL))
		AND (NOT counted OR fault IS NOT DISTINCT FROM 'source'))
);

-- (With the file's key: the last fetch of a release that is listed again.)
CREATE INDEX book_source_fetch_source ON book_source_fetch (source_id, file_key, finished_at) WHERE source_id IS NOT NULL;
CREATE INDEX book_source_fetch_volume ON book_source_fetch (volume_id) WHERE volume_id IS NOT NULL;
CREATE INDEX book_source_fetch_open ON book_source_fetch (updated_at) WHERE state IN ('queued', 'fetching') OR folder;
CREATE INDEX book_source_fetch_age ON book_source_fetch (updated_at);

CREATE TABLE book_source_way (
	id         bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	fetch_id   bigint      NOT NULL REFERENCES book_source_fetch (id) ON DELETE CASCADE,
	-- The source that was asked, and its revision then.
	source_id  bigint      NOT NULL REFERENCES book_source (id) ON DELETE CASCADE,
	revision   integer     NOT NULL,
	file_key   text        NOT NULL,
	fault      text        NOT NULL,
	counted    boolean     NOT NULL DEFAULT false,
	message    text        NOT NULL,
	ended_at   timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT book_source_way_form CHECK (
		revision > 0
		AND file_key ~ '^(md5|sha1|sha256|id):[0-9a-f]{32,64}$'
		AND fault IN ('release', 'source')
		AND (NOT counted OR fault = 'source')
		AND char_length(message) BETWEEN 1 AND 300)
);

CREATE INDEX book_source_way_fetch ON book_source_way (fetch_id);
CREATE INDEX book_source_way_file ON book_source_way (source_id, file_key, ended_at);

-- As 20261216154032_books_import.sql: of a book's download that failed for
-- a reason that is not the release's, no blocklist.
CREATE OR REPLACE FUNCTION plugin_grab_facts(p_module text, p_grab bigint, p_at timestamptz, p_failed boolean)
	RETURNS jsonb
	LANGUAGE sql STABLE SET search_path FROM CURRENT AS $$
	SELECT CASE WHEN p_module = 'movies' THEN (
		SELECT jsonb_build_object('link', '/films/' || g.movie_id,
			'by_hand', g.manual OR coalesce(s.cause IN ('manual', 'list'), false)
				OR coalesce(s.cause = 'added' AND m.added_by IS NOT NULL AND p_at < m.added_at + interval '15 minutes', false),
			'blocklist', CASE WHEN p_failed THEN g.protocol <> 'youtube' END,
			'retry', CASE WHEN p_failed THEN g.set_aside IS DISTINCT FROM 'hand' END)
		FROM movie_grab g JOIN movie m ON m.id = g.movie_id LEFT JOIN movie_search s ON s.id = g.search_id
		WHERE g.id = p_grab)
	WHEN p_module = 'tv' THEN (
		SELECT jsonb_build_object('episodes', g.holds, 'episode_count', nullif(ep.n, 0), 'season', ep.season,
			'link', '/series/' || g.series_id || '/releases' || CASE WHEN g.episode_id IS NOT NULL AND ep.n <= 1
				THEN '?episode=' || g.episode_id WHEN ep.season IS NOT NULL THEN '?season=' || ep.season ELSE '' END,
			'by_hand', g.manual OR coalesce(s.cause = 'list' OR (s.cause = 'manual' AND s.scope = 'episode'), false),
			'blocklist', CASE WHEN p_failed THEN g.protocol <> 'youtube' END,
			'retry', CASE WHEN p_failed THEN g.set_aside IS DISTINCT FROM 'hand' END,
			'missing', CASE WHEN p_failed THEN plugin_series_missing(g.series_id) END)
		FROM series_grab g LEFT JOIN series_search s ON s.id = g.search_id
		CROSS JOIN LATERAL (SELECT count(*) AS n, CASE WHEN min(e.season_number) = max(e.season_number)
			THEN min(e.season_number) ELSE g.season_number END AS season
			FROM series_grab_episode ge JOIN series_episode e ON e.id = ge.episode_id WHERE ge.grab_id = g.id) ep
		WHERE g.id = p_grab)
	WHEN p_module = 'books' THEN (
		SELECT jsonb_build_object('link', '/books/' || g.book_id,
			'by_hand', g.manual OR coalesce(s.cause IN ('manual', 'list'), false)
				OR coalesce(s.cause = 'added' AND b.added_by IS NOT NULL AND p_at < b.added_at + interval '15 minutes', false),
			'blocklist', CASE WHEN p_failed THEN NOT EXISTS (SELECT 1 FROM download d WHERE d.id = g.download_id
				AND d.failure = 'source') END,
			'retry', CASE WHEN p_failed THEN g.set_aside IS DISTINCT FROM 'hand' END)
		FROM book_grab g JOIN book b ON b.id = g.book_id LEFT JOIN book_search s ON s.id = g.search_id
		WHERE g.id = p_grab)
	END
$$;
