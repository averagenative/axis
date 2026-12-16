-- 20261216154032_books_import.sql - a book's file in the library, the
-- book in the import's checks and the library's file kinds, and books in
-- the events for plugins
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-books-module, stage 1c.)  The import files a finished book's
-- download into the book's library folder (src/import, the run of a book;
-- src/modules/books/axis-books-import.c):
--
--  - book_file: a book's file, the library file it is (the index's row),
--    its format, the size and SHA-256 of what was checked, what the file
--    said of itself (title, authors, language, ISBN), and how it came (an
--    import; identification and a hand-over are later stages').  A library
--    file is one book's at most.
--  - import_file: the kind 'book' (a book file of a book's download) and
--    the role 'book' (the one file a book's import takes).
--  - library_file: the kind 'book' (epub, kepub, azw3, azw, mobi, pdf),
--    which a scan gives a file it indexed as 'other' before.
--  - book_event: the kinds the import writes into a book's history, and
--    the indexes history's retention reads (src/jobs/axis-history.c).
--  - The events for plugins: a book's grab (book_grab) and its download,
--    import and file name the book and link to its page; the title of a
--    book carries its authors ("authors"); a book file linked by anything
--    but an import (which has its own event) is file.linked.
--
-- On a live database: the migration runs in one transaction, and a lock a
-- statement takes is held until it commits.  The changes of the checks of
-- import_file, library_file and book_event hold an exclusive lock on each
-- of those tables (no reads, no writes) from the change to the commit,
-- about the length of one scan of each (VALIDATE reads the whole table, and
-- NOT VALID before it does not shorten the lock here); import_file and
-- library_file are the large ones.  The new table's references hold writes
-- to the tables they name until then too.  The functions are replaced in
-- place, each found by the search path 0101_plugins.sql set (SET
-- search_path FROM CURRENT), which CREATE OR REPLACE would otherwise drop.

CREATE TABLE book_file (
	id            bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	book_id       bigint      NOT NULL REFERENCES book (id) ON DELETE CASCADE,
	file_id       bigint      NOT NULL REFERENCES library_file (id) ON DELETE CASCADE,
	edition_id    bigint      REFERENCES meta_book_edition (id) ON DELETE SET NULL,
	format        text        NOT NULL,
	language      text,
	size_bytes    bigint      NOT NULL,
	sha256        text,
	said_title    text,
	said_authors  text,
	said_language text,
	said_isbn     text,
	came          text        NOT NULL DEFAULT 'import',
	import_id     bigint      REFERENCES import (id) ON DELETE SET NULL,
	release_name  text,
	linked_at     timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT book_file_unique UNIQUE (file_id),
	CONSTRAINT book_file_form CHECK (
		format IN ('epub', 'kepub', 'azw3', 'azw', 'mobi', 'pdf')
		AND came IN ('import', 'identification', 'hand')
		AND size_bytes >= 0
		AND (sha256 IS NULL OR sha256 ~ '^[0-9a-f]{64}$')
		AND (language IS NULL OR char_length(language) BETWEEN 1 AND 40)
		AND (said_title IS NULL OR char_length(said_title) BETWEEN 1 AND 1000)
		AND (said_authors IS NULL OR char_length(said_authors) BETWEEN 1 AND 2000)
		AND (said_language IS NULL OR char_length(said_language) BETWEEN 1 AND 1000)
		AND (said_isbn IS NULL OR said_isbn ~ '^97[89][0-9]{10}$')
		AND (release_name IS NULL OR char_length(release_name) BETWEEN 1 AND 300))
);

CREATE INDEX book_file_book ON book_file (book_id);
CREATE INDEX book_file_import ON book_file (import_id) WHERE import_id IS NOT NULL;
CREATE INDEX book_file_edition ON book_file (edition_id) WHERE edition_id IS NOT NULL;

ALTER TABLE import_file DROP CONSTRAINT import_file_kind;
ALTER TABLE import_file ADD CONSTRAINT import_file_kind CHECK (kind IN ('video', 'subtitle', 'archive', 'other', 'link',
	'special', 'book')) NOT VALID;
ALTER TABLE import_file VALIDATE CONSTRAINT import_file_kind;
ALTER TABLE import_file DROP CONSTRAINT import_file_role;
ALTER TABLE import_file ADD CONSTRAINT import_file_role CHECK (role IS NULL OR role IN ('film', 'subtitle', 'extra',
	'episode', 'book')) NOT VALID;
ALTER TABLE import_file VALIDATE CONSTRAINT import_file_role;

ALTER TABLE library_file DROP CONSTRAINT library_file_kind_known;
ALTER TABLE library_file ADD CONSTRAINT library_file_kind_known CHECK (kind IN ('video', 'audio', 'subtitle', 'image',
	'text', 'other', 'symlink', 'book')) NOT VALID;
ALTER TABLE library_file VALIDATE CONSTRAINT library_file_kind_known;

ALTER TABLE book_event DROP CONSTRAINT book_event_kind;
ALTER TABLE book_event ADD CONSTRAINT book_event_kind CHECK (kind IN ('added', 'removed', 'changed', 'searched',
	'skipped', 'grabbed', 'not_sent', 'failed', 'blocklisted', 'unblocked', 'removal', 'completed', 'abandoned',
	'attention', 'imported', 'import_blocked', 'import_waiting', 'import_action', 'upgraded', 'hand_link'))
	NOT VALID;
ALTER TABLE book_event VALIDATE CONSTRAINT book_event_kind;

-- Where history's retention finds a book's oldest events, and what names a
-- grab (src/jobs/axis-history.c; as 0082_history_retention.sql for films).
CREATE INDEX book_event_age ON book_event (created_at, id)
	WHERE kind NOT IN ('added', 'removed') AND by_user IS NULL;
CREATE INDEX book_event_grab ON book_event (grab_id) WHERE grab_id IS NOT NULL;

-- ── The events for plugins ──────────────────────────────────────────

-- As 0101_plugins.sql, with a book's authors.
CREATE OR REPLACE FUNCTION plugin_title_fields(p_title bigint) RETURNS jsonb
	LANGUAGE sql STABLE SET search_path FROM CURRENT AS $$
	SELECT coalesce((SELECT jsonb_build_object('title', t.title, 'title_id', t.id,
		'title_kind', CASE t.kind WHEN 'film' THEN 'movie' ELSE t.kind END, 'year', t.year,
		'tmdb_id', (SELECT min(value) FROM meta_external_id x WHERE x.title_id = t.id AND x.scheme = 'tmdb'),
		'tvdb_id', (SELECT min(value) FROM meta_external_id x WHERE x.title_id = t.id AND x.scheme = 'tvdb'),
		'imdb_id', (SELECT min(value) FROM meta_external_id x WHERE x.title_id = t.id AND x.scheme = 'imdb'),
		'authors', CASE WHEN t.kind = 'book' THEN (SELECT string_agg(a.name, ', ' ORDER BY c.position)
			FROM meta_book_credit c JOIN meta_book_author a ON a.id = c.author_id
			WHERE c.title_id = t.id AND c.role = 'author') END)
		FROM meta_title t WHERE t.id = p_title), '{}')
$$;

-- As 0101_plugins.sql, with a book's file.
CREATE OR REPLACE FUNCTION plugin_title_of_file(p_file bigint) RETURNS text
	LANGUAGE sql STABLE SET search_path FROM CURRENT AS $$
	SELECT t.title FROM meta_title t WHERE t.id = coalesce(
		(SELECT m.title_id FROM movie_file f JOIN movie m ON m.id = f.movie_id WHERE f.file_id = p_file),
		(SELECT s.title_id FROM series_file f JOIN series s ON s.id = f.series_id WHERE f.file_id = p_file),
		(SELECT b.title_id FROM book_file f JOIN book b ON b.id = f.book_id WHERE f.file_id = p_file))
$$;

-- As 20261213194955_notice_grouping.sql, with a book's grab: its book's
-- page, and whether a person asked for it as a film's.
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
			'blocklist', CASE WHEN p_failed THEN true END,
			'retry', CASE WHEN p_failed THEN g.set_aside IS DISTINCT FROM 'hand' END)
		FROM book_grab g JOIN book b ON b.id = g.book_id LEFT JOIN book_search s ON s.id = g.search_id
		WHERE g.id = p_grab)
	END
$$;

-- As 20261213194955_notice_grouping.sql: the import of a book links to the
-- book's page (one that needs a person or waits, to its own).
CREATE OR REPLACE FUNCTION plugin_import_facts(p_event text, p_import bigint, p_at timestamptz) RETURNS jsonb
	LANGUAGE sql STABLE SET search_path FROM CURRENT AS $$
	SELECT (coalesce(f.v, '{}') - 'link' - 'blocklist' - 'retry' - 'missing') || jsonb_build_object(
		'link', CASE WHEN p_event IN ('import.needs-review', 'import.waiting') OR i.owner_id IS NULL
			OR i.module NOT IN ('movies', 'tv', 'books') THEN '/imports/' || i.id
			WHEN i.module = 'movies' THEN '/films/' || i.owner_id
			WHEN i.module = 'books' THEN '/books/' || i.owner_id
			ELSE '/series/' || i.owner_id || coalesce('?season=' || (f.v ->> 'season'), '') END,
		'by_hand', i.requested_by IS NOT NULL OR i.override_by IS NOT NULL
			OR EXISTS (SELECT 1 FROM import_assignment a WHERE a.import_id = i.id)
			OR coalesce((f.v ->> 'by_hand')::boolean, false))
	FROM import i CROSS JOIN LATERAL (SELECT CASE WHEN i.grab_id IS NOT NULL
		THEN plugin_grab_facts(i.module, i.grab_id, p_at, false) END AS v) f
	WHERE i.id = p_import
$$;

-- As 20261213194955_notice_grouping.sql, with a book's grab.
CREATE OR REPLACE FUNCTION plugin_on_grab() RETURNS trigger
	LANGUAGE plpgsql SET search_path FROM CURRENT AS $$
DECLARE
	n        jsonb;
	v_events text[] := '{}';
	v_event  text;
	v_title  bigint;
	v_facts  jsonb;
BEGIN
	IF NOT plugin_wants('{grab.decided,grab.sent,grab.failed,grab.replaced}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		n := to_jsonb(NEW);
		IF TG_OP = 'INSERT' THEN
			v_events := v_events || 'grab.decided'::text;
		END IF;
		IF NEW.sent_at IS NOT NULL AND (TG_OP = 'INSERT' OR OLD.sent_at IS NULL) THEN
			v_events := v_events || 'grab.sent'::text;
		END IF;
		IF NEW.close_reason IS NOT NULL AND (TG_OP = 'INSERT' OR OLD.close_reason IS NULL) THEN
			IF NEW.close_reason = 'replaced' THEN
				v_events := v_events || 'grab.replaced'::text;
			ELSIF NEW.close_reason NOT IN ('imported', 'dismissed', 'removed', 'deleted') THEN
				v_events := v_events || 'grab.failed'::text;
			END IF;
		END IF;
		IF TG_TABLE_NAME = 'movie_grab' THEN
			SELECT title_id INTO v_title FROM movie WHERE id = (n->>'movie_id')::bigint;
		ELSIF TG_TABLE_NAME = 'book_grab' THEN
			SELECT title_id INTO v_title FROM book WHERE id = (n->>'book_id')::bigint;
		ELSE
			SELECT title_id INTO v_title FROM series WHERE id = (n->>'series_id')::bigint;
		END IF;
		IF cardinality(v_events) > 0 THEN
			v_facts := coalesce(plugin_grab_facts(CASE TG_TABLE_NAME WHEN 'movie_grab' THEN 'movies'
				WHEN 'book_grab' THEN 'books' ELSE 'tv' END, NEW.id, now(), false), '{}');
		END IF;
		FOREACH v_event IN ARRAY v_events LOOP
			PERFORM plugin_emit(v_event, TG_TABLE_NAME || ':' || NEW.id, v_title, v_facts || jsonb_build_object(
				'grab_id', NEW.id, 'release', NEW.release_name, 'quality', NEW.quality, 'size_bytes', NEW.size_bytes,
				'indexer', NEW.indexer, 'protocol', NEW.protocol, 'download_id', NEW.download_id,
				'season', n->'season_number', 'reason', NEW.close_reason, 'error', NEW.close_text, 'user', NEW.grabbed_by,
				'manual', NEW.manual));
		END LOOP;
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of grab was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_book_grab AFTER INSERT OR UPDATE OF sent_at, close_reason ON book_grab
	FOR EACH ROW EXECUTE FUNCTION plugin_on_grab();

-- As 20261213194955_notice_grouping.sql, with the grab of a book's
-- download.
CREATE OR REPLACE FUNCTION plugin_on_download() RETURNS trigger
	LANGUAGE plpgsql SET search_path FROM CURRENT AS $$
DECLARE
	v_old text;
	v_event text;
	v_tenth integer;
	v_grab bigint;
	v_facts jsonb := '{}';
BEGIN
	IF NOT plugin_wants('{download.started,download.progress,download.stalled,download.finished,download.failed,download.removed,download.gone}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		v_old := '';
		IF TG_OP = 'UPDATE' THEN v_old := OLD.state; END IF;
		IF NEW.state <> v_old THEN
			v_event := CASE NEW.state WHEN 'downloading' THEN CASE WHEN v_old = 'paused' THEN NULL ELSE 'download.started' END
				WHEN 'completed' THEN 'download.finished' WHEN 'failed' THEN 'download.failed'
				WHEN 'removed' THEN 'download.removed' WHEN 'gone' THEN 'download.gone' END;
		ELSIF NEW.stalled AND NOT OLD.stalled THEN
			v_event := 'download.stalled';
		ELSIF NEW.size_bytes > 0 AND NEW.state = 'downloading' THEN
			v_tenth := least(10, floor(10.0 * NEW.done_bytes / NEW.size_bytes));
			IF v_tenth > coalesce(least(10, floor(10.0 * OLD.done_bytes / NEW.size_bytes)), 0) THEN
				v_event := 'download.progress';
			END IF;
		END IF;
		IF v_event IS NOT NULL AND v_event <> 'download.progress' AND plugin_wants(ARRAY[v_event]) THEN
			IF NEW.module = 'movies' THEN
				SELECT max(id) INTO v_grab FROM movie_grab WHERE download_id = NEW.id;
			ELSIF NEW.module = 'tv' THEN
				SELECT max(id) INTO v_grab FROM series_grab WHERE download_id = NEW.id;
			ELSIF NEW.module = 'books' THEN
				SELECT max(id) INTO v_grab FROM book_grab WHERE download_id = NEW.id;
			END IF;
			IF v_grab IS NOT NULL THEN
				v_facts := coalesce(plugin_grab_facts(NEW.module, v_grab, now(),
					v_event IN ('download.failed', 'download.gone')), '{}');
			END IF;
		END IF;
		IF v_event IS NOT NULL THEN
			PERFORM plugin_emit(v_event, 'download:' || NEW.id, NEW.title_id, v_facts || jsonb_strip_nulls(jsonb_build_object(
				'download_id', NEW.id, 'release', NEW.release_name, 'client', NEW.client_name, 'client_ref', NEW.client_ref,
				'protocol', NEW.protocol, 'size_bytes', NEW.size_bytes, 'done_bytes', NEW.done_bytes,
				'percent', CASE WHEN NEW.size_bytes > 0 THEN least(100, floor(100.0 * NEW.done_bytes / NEW.size_bytes)) END,
				'download_path', coalesce(plugin_path(NEW.volume_id, NEW.rel_path), NEW.client_path),
				'state', NEW.state, 'old_state', nullif(v_old, ''), 'error', coalesce(NEW.problem, NEW.message),
				'failure', CASE WHEN v_event = 'download.failed' THEN NEW.failure END)));
		END IF;
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of download was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

-- A book's file linked by anything but an import (identification, a
-- person; later stages): file.linked, as an import's file is
-- (plugin_on_import_file()).
CREATE FUNCTION plugin_on_book_file() RETURNS trigger
	LANGUAGE plpgsql SET search_path FROM CURRENT AS $$
BEGIN
	IF NOT plugin_wants('{file.linked}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		PERFORM plugin_emit('file.linked', 'book_file:' || NEW.id, b.title_id, jsonb_build_object('link', '/books/' || b.id)
			|| jsonb_strip_nulls(jsonb_build_object('release', NEW.release_name, 'quality', NEW.format,
			'size_bytes', NEW.size_bytes, 'library', r.name, 'file_id', f.id,
			'file_path', plugin_root_path(f.root_id, f.rel_path))))
		FROM book b JOIN library_file f ON f.id = NEW.file_id LEFT JOIN library_root r ON r.id = f.root_id
		WHERE b.id = NEW.book_id;
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of a book file was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_book_file AFTER INSERT ON book_file
	FOR EACH ROW WHEN (NEW.came <> 'import') EXECUTE FUNCTION plugin_on_book_file();
