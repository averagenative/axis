-- 20261213194955_notice_grouping.sql - why a download failed, as a kind;
-- what a notice of a title's grab, download or import names and links to;
-- and the webhook destinations in use group repeated events by title
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (notice-grouping.)  download.failure: the kind of a failed download's
-- reason, one of AXIS_DOWNLOAD_FAILURE_KINDS, as axis_download_failure_words()
-- (src/download/axis-download-words.h) gives it when the downloads layer
-- records the failure, with the reason itself in Axis's plain words in
-- download.message; NULL in any other state, and for a failure recorded
-- before.
--
-- The events of grabs, of downloads (but download.progress), of imports and
-- file.linked carry what a notice of them names and where it links
-- (docs/PLUGIN-EVENTS.md): the episodes ("episodes" in words such as S05E03,
-- "episode_count", and "season" when they are of one season), the page in
-- Axis where a person acts on it ("link": an episode's or a season's
-- releases for a grab and a download of a series, the series at the season
-- for an import of one, the movie for a movie, and the import for one that
-- needs a person or waits), and whether a person asked for it ("by_hand").
-- download.failed and download.gone carry what Axis does about it
-- ("blocklist", "retry") and, for a series, how many of its aired, monitored
-- episodes still have no file ("missing"); download.failed its "failure".
--
-- By hand: a release a person chose (Grab this one, Grab it anyway, a grab by
-- force, a YouTube video picked: the grab's manual), one of a search a
-- person started (a manual search, cause 'list'; Search now of a movie or of
-- one episode, cause 'manual'), one of the search Axis makes when a person
-- adds a movie (cause 'added') for 15 minutes after it was added (a movie
-- placed for a portal request has the person who decided it, or the
-- requester, as added_by), and an import a person asked for, allowed (Import
-- anyway) or assigned.  Search now of a season or a whole series is not, nor
-- a search of a series that adding it starts: both are work for Axis on many
-- episodes, the case the grouping is for.  The webhook plugin sends what is
-- by hand at once, and groups the rest by title (plugins/webhook.c), the
-- first event of a kind for a title at once too.
--
-- The webhook plugin's destinations in use (with an address) get "group"
-- (and "group_2" to "group_5") "By title" where it is not set: the setting's
-- default, written so that it is there to see.
--
-- Safe on a live database: the column, with no default, is added to the
-- catalogue only, under a brief ACCESS EXCLUSIVE lock on download, and its
-- check reads every row once (each is NULL); the trigger functions are
-- replaced in place, their triggers left as they are; one row of plugin is
-- written.

ALTER TABLE download ADD COLUMN failure text;
ALTER TABLE download ADD CONSTRAINT download_failure CHECK (failure IS NULL OR failure IN ('incomplete', 'retention',
	'repair', 'password', 'unpack', 'space', 'refused', 'aborted', 'fetch', 'files', 'other'));

-- How many of a series' episodes that have aired and are monitored have no
-- file in the library.
CREATE FUNCTION plugin_series_missing(p_series bigint) RETURNS bigint
	LANGUAGE sql STABLE AS $$
	SELECT count(*) FROM series_episode e WHERE e.series_id = p_series AND e.gone_at IS NULL AND e.monitored
		AND e.air_date > DATE '1970-01-01' AND e.air_date <= current_date
		AND NOT EXISTS (SELECT 1 FROM series_file_episode fe JOIN library_file f ON f.id = fe.file_id
			AND f.state = 'present' WHERE fe.episode_id = e.id)
$$;

-- What a notice of a grab of p_module ('movies' or 'tv') names and where it
-- links, at p_at; with p_failed, what Axis does about its download's failure
-- too.  NULL when there is no such grab.
CREATE FUNCTION plugin_grab_facts(p_module text, p_grab bigint, p_at timestamptz, p_failed boolean) RETURNS jsonb
	LANGUAGE sql STABLE AS $$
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
	END
$$;

-- What a notice of import p_import (of the event p_event) names and where it
-- links, at p_at: its grab's episodes, the title's page (an import that needs
-- a person or waits, its own), and whether a person asked for it.
CREATE FUNCTION plugin_import_facts(p_event text, p_import bigint, p_at timestamptz) RETURNS jsonb
	LANGUAGE sql STABLE AS $$
	SELECT (coalesce(f.v, '{}') - 'link' - 'blocklist' - 'retry' - 'missing') || jsonb_build_object(
		'link', CASE WHEN p_event IN ('import.needs-review', 'import.waiting') OR i.owner_id IS NULL
			OR i.module NOT IN ('movies', 'tv') THEN '/imports/' || i.id
			WHEN i.module = 'movies' THEN '/films/' || i.owner_id
			ELSE '/series/' || i.owner_id || coalesce('?season=' || (f.v ->> 'season'), '') END,
		'by_hand', i.requested_by IS NOT NULL OR i.override_by IS NOT NULL
			OR EXISTS (SELECT 1 FROM import_assignment a WHERE a.import_id = i.id)
			OR coalesce((f.v ->> 'by_hand')::boolean, false))
	FROM import i CROSS JOIN LATERAL (SELECT CASE WHEN i.grab_id IS NOT NULL
		THEN plugin_grab_facts(i.module, i.grab_id, p_at, false) END AS v) f
	WHERE i.id = p_import
$$;

-- As 0101_plugins.sql, with the grab's facts.  Its own fields go first, a
-- null one too: "season" stays the season of a grab of a whole season alone.
CREATE OR REPLACE FUNCTION plugin_on_grab() RETURNS trigger
	LANGUAGE plpgsql AS $$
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
		ELSE
			SELECT title_id INTO v_title FROM series WHERE id = (n->>'series_id')::bigint;
		END IF;
		IF cardinality(v_events) > 0 THEN
			v_facts := coalesce(plugin_grab_facts(CASE TG_TABLE_NAME WHEN 'movie_grab' THEN 'movies' ELSE 'tv' END, NEW.id,
				now(), false), '{}');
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

-- As 0101_plugins.sql, with the facts of the download's grab (its own fields
-- first), and the kind of its failure.
CREATE OR REPLACE FUNCTION plugin_on_download() RETURNS trigger
	LANGUAGE plpgsql AS $$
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

-- As 0101_plugins.sql, with the import's facts (its own fields first).
-- Once for each statement.
CREATE OR REPLACE FUNCTION plugin_on_import() RETURNS trigger
	LANGUAGE plpgsql SET enable_nestloop = off AS $$
DECLARE
	v jsonb;
BEGIN
	IF NOT plugin_wants('{import.started,import.finished,import.upgraded,import.partial,import.waiting,import.needs-review,import.dismissed}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		IF TG_OP = 'INSERT' THEN
			SELECT jsonb_agg(x.r ORDER BY x.o1, x.o2) INTO v FROM (
				SELECT jsonb_build_object('n', ev.name, 'e', 'import:' || n.id, 't', n.title_id, 'f',
					coalesce(plugin_import_facts(ev.name, n.id, now()), '{}') || jsonb_strip_nulls(jsonb_build_object(
					'import_id', n.id, 'download_id', n.download_id, 'release', n.release_name,
					'quality', n.quality, 'protocol', n.protocol, 'library', (SELECT name FROM library_root WHERE id = n.root_id),
					'download_path', plugin_path(n.source_volume_id, n.source_path),
					'file_path', plugin_path(n.dest_volume_id, n.dest_dir), 'mode', n.mode, 'state', n.state,
					'old_state', o.state, 'reason', n.reason, 'error', n.reason_text, 'user', n.requested_by))) AS r,
					coalesce(n.id, o.id) AS o1, ev.k AS o2
				FROM new_rows n LEFT JOIN import o ON false
				CROSS JOIN LATERAL (VALUES (CASE WHEN n.state = 'waiting' AND n.reason IS NOT NULL AND (TG_OP = 'INSERT' OR n.reason IS DISTINCT FROM o.reason) THEN 'import.waiting'
					WHEN n.state IS DISTINCT FROM o.state THEN CASE n.state WHEN 'running' THEN 'import.started'
					WHEN 'imported' THEN 'import.finished' WHEN 'partial' THEN 'import.partial'
					WHEN 'blocked' THEN 'import.needs-review' WHEN 'dismissed' THEN 'import.dismissed' END END, 0), (CASE WHEN n.state = 'imported' AND n.state IS DISTINCT FROM o.state AND n.upgrade THEN 'import.upgraded' END, 1)) ev(name, k)
				WHERE ev.name IS NOT NULL AND EXISTS (SELECT 1 FROM plugin_subscription s WHERE s.event = ev.name)
			) x;
		ELSIF TG_OP = 'UPDATE' THEN
			SELECT jsonb_agg(x.r ORDER BY x.o1, x.o2) INTO v FROM (
				SELECT jsonb_build_object('n', ev.name, 'e', 'import:' || n.id, 't', n.title_id, 'f',
					coalesce(plugin_import_facts(ev.name, n.id, now()), '{}') || jsonb_strip_nulls(jsonb_build_object(
					'import_id', n.id, 'download_id', n.download_id, 'release', n.release_name,
					'quality', n.quality, 'protocol', n.protocol, 'library', (SELECT name FROM library_root WHERE id = n.root_id),
					'download_path', plugin_path(n.source_volume_id, n.source_path),
					'file_path', plugin_path(n.dest_volume_id, n.dest_dir), 'mode', n.mode, 'state', n.state,
					'old_state', o.state, 'reason', n.reason, 'error', n.reason_text, 'user', n.requested_by))) AS r,
					coalesce(n.id, o.id) AS o1, ev.k AS o2
				FROM new_rows n JOIN old_rows o ON o.id = n.id
				CROSS JOIN LATERAL (VALUES (CASE WHEN n.state = 'waiting' AND n.reason IS NOT NULL AND (TG_OP = 'INSERT' OR n.reason IS DISTINCT FROM o.reason) THEN 'import.waiting'
					WHEN n.state IS DISTINCT FROM o.state THEN CASE n.state WHEN 'running' THEN 'import.started'
					WHEN 'imported' THEN 'import.finished' WHEN 'partial' THEN 'import.partial'
					WHEN 'blocked' THEN 'import.needs-review' WHEN 'dismissed' THEN 'import.dismissed' END END, 0), (CASE WHEN n.state = 'imported' AND n.state IS DISTINCT FROM o.state AND n.upgrade THEN 'import.upgraded' END, 1)) ev(name, k)
				WHERE ev.name IS NOT NULL AND EXISTS (SELECT 1 FROM plugin_subscription s WHERE s.event = ev.name)
			) x;
		END IF;
		IF v IS NOT NULL THEN
			PERFORM plugin_emit_rows(v);
		END IF;
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: events of imports were not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

-- As 0101_plugins.sql, with the import's facts (its own fields first).
CREATE OR REPLACE FUNCTION plugin_on_import_file() RETURNS trigger
	LANGUAGE plpgsql AS $$
BEGIN
	IF NOT plugin_wants('{file.linked}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		PERFORM plugin_emit('file.linked', 'import:' || i.id, i.title_id,
			coalesce(plugin_import_facts('file.linked', i.id, now()), '{}') || jsonb_strip_nulls(jsonb_build_object(
			'import_id', i.id, 'download_id', i.download_id, 'release', i.release_name, 'quality', i.quality,
			'size_bytes', NEW.size, 'library', r.name, 'file_id', f.id, 'file_path', plugin_root_path(f.root_id, f.rel_path))))
		FROM import i JOIN library_file f ON f.id = NEW.library_file_id LEFT JOIN library_root r ON r.id = f.root_id
		WHERE i.id = NEW.import_id;
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of import file was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

UPDATE plugin SET settings = settings || coalesce((SELECT jsonb_object_agg(k.grp, 'By title')
	FROM (SELECT CASE WHEN n = 1 THEN 'group' ELSE 'group_' || n END AS grp,
		CASE WHEN n = 1 THEN 'url' ELSE 'url_' || n END AS url FROM generate_series(1, 5) n) k
	WHERE coalesce(plugin.settings ->> k.url, '') <> '' AND plugin.settings -> k.grp IS NULL), '{}')
WHERE id = 'webhook';
