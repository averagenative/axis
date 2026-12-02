-- 0101_plugins.sql - plugins: what each is allowed, and the events they are told
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- An event is written by a trigger, in the transaction of the change it tells
-- of: it is there exactly when the change is, however often a piece of work
-- is run again and whether the change was made by a statement over one row or
-- over thousands.  A trigger does nothing but look in plugin_subscription
-- (empty while no plugin is on) unless a plugin asked for that event.
--
-- A trigger never fails the change it watches.  All it does after that look is
-- inside a block of its own, and an error there is a warning in the server's log and
-- an event that is missing: that a film is imported matters more than that a
-- plugin hears of it.
--
-- Safe on a live database: new tables only, and triggers, whose creation
-- takes a SHARE ROW EXCLUSIVE lock on each table for a moment.  An older
-- daemon neither reads nor writes the tables; its changes are recorded for
-- the plugins subscribed, so switch plugins off before going back to one.

CREATE TABLE plugin (
	id            text        PRIMARY KEY,
	enabled       boolean     NOT NULL DEFAULT false,
	sha256        text,
	approved_by   text,
	approved_at   timestamptz,
	settings      jsonb       NOT NULL DEFAULT '{}',
	fault_text    text,
	fault_at      timestamptz,
	quarantined   boolean     NOT NULL DEFAULT false,
	unclean       integer     NOT NULL DEFAULT 0,
	-- The hooks it had when it was last loaded: what it guards is held while it
	-- is enabled and cannot be loaded.
	hooks         text[]      NOT NULL DEFAULT '{}',
	-- What it said of itself then: its name and its settings, so that it can
	-- be configured without running any of it.
	about         jsonb       NOT NULL DEFAULT '{}',

	CONSTRAINT plugin_id_form CHECK (id ~ '^[a-z][a-z0-9-]{0,39}$'),
	CONSTRAINT plugin_sha256_form CHECK (sha256 IS NULL OR sha256 ~ '^[0-9a-f]{64}$'),
	CONSTRAINT plugin_enabled_approved CHECK (NOT enabled OR sha256 IS NOT NULL),
	CONSTRAINT plugin_settings_size CHECK (jsonb_typeof(settings) = 'object' AND pg_column_size(settings) <= 262144),
	CONSTRAINT plugin_texts CHECK ((fault_text IS NULL OR char_length(fault_text) <= 500)
		AND (approved_by IS NULL OR char_length(approved_by) <= 200)),
	CONSTRAINT plugin_unclean_sane CHECK (unclean BETWEEN 0 AND 1000000)
);

CREATE TABLE plugin_data (
	plugin_id text NOT NULL REFERENCES plugin (id) ON DELETE CASCADE,
	key       text NOT NULL,
	value     text NOT NULL,

	PRIMARY KEY (plugin_id, key),
	CONSTRAINT plugin_data_key CHECK (char_length(key) BETWEEN 1 AND 200 AND key !~ '[\x01-\x1f\x7f]'),
	CONSTRAINT plugin_data_value CHECK (octet_length(value) <= 65536)
);

-- What the plugins that are on now asked for; written by the daemon.
CREATE TABLE plugin_subscription (
	event     text NOT NULL,
	plugin_id text NOT NULL REFERENCES plugin (id) ON DELETE CASCADE,

	PRIMARY KEY (event, plugin_id)
);

CREATE INDEX plugin_subscription_plugin ON plugin_subscription (plugin_id);

CREATE TABLE plugin_event (
	id         bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	event      text        NOT NULL,
	entity     text        NOT NULL,
	fields     jsonb       NOT NULL,
	created_at timestamptz NOT NULL DEFAULT clock_timestamp()
);

CREATE INDEX plugin_event_created ON plugin_event (created_at);

CREATE TABLE plugin_delivery (
	id          bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	event_id    bigint      NOT NULL REFERENCES plugin_event (id) ON DELETE CASCADE,
	plugin_id   text        NOT NULL REFERENCES plugin (id) ON DELETE CASCADE,
	entity      text        NOT NULL,
	state       text        NOT NULL DEFAULT 'waiting',
	attempts    integer     NOT NULL DEFAULT 0,
	run_at      timestamptz NOT NULL DEFAULT clock_timestamp(),
	finished_at timestamptz,
	result_text text,

	UNIQUE (event_id, plugin_id),
	CONSTRAINT plugin_delivery_state CHECK (state IN ('waiting', 'done', 'parked')),
	CONSTRAINT plugin_delivery_finished CHECK ((state = 'waiting') = (finished_at IS NULL)),
	CONSTRAINT plugin_delivery_text CHECK (result_text IS NULL OR char_length(result_text) <= 500)
);

CREATE INDEX plugin_delivery_waiting ON plugin_delivery (plugin_id, entity, id) WHERE state = 'waiting';
CREATE INDEX plugin_delivery_next ON plugin_delivery (plugin_id, id) WHERE state = 'waiting';
CREATE INDEX plugin_delivery_parked ON plugin_delivery (finished_at) WHERE state = 'parked';
CREATE INDEX plugin_delivery_plugin ON plugin_delivery (plugin_id, id);

CREATE TABLE plugin_run (
	id          bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	plugin_id   text        NOT NULL REFERENCES plugin (id) ON DELETE CASCADE,
	event_id    text        NOT NULL,
	event       text        NOT NULL,
	what        text        NOT NULL,
	started_at  timestamptz NOT NULL DEFAULT now(),
	elapsed_ms  bigint      NOT NULL,
	result      text        NOT NULL,
	exit_status integer     NOT NULL,
	output      text        NOT NULL,

	CONSTRAINT plugin_run_texts CHECK (char_length(what) <= 300 AND char_length(result) <= 300
		AND octet_length(output) <= 65536)
);

CREATE INDEX plugin_run_plugin ON plugin_run (plugin_id, id);
CREATE INDEX plugin_run_started ON plugin_run (started_at);

-- What was not done because the plugin that had a say in it could not say.
-- It stays held until a person lets it go on (released_at).
CREATE TABLE plugin_hold (
	id          bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	hook        text        NOT NULL,
	entity      text        NOT NULL,
	plugin_id   text        NOT NULL,
	label       text        NOT NULL,
	reason      text        NOT NULL,
	created_at  timestamptz NOT NULL DEFAULT now(),
	released_at timestamptz,
	released_by text,

	UNIQUE (hook, entity),
	CONSTRAINT plugin_hold_texts CHECK (char_length(label) <= 1000 AND char_length(reason) <= 500
		AND char_length(entity) <= 200)
);

-- The name a plugin gave an import's film, asked for once: a run that is taken
-- up again must find the same.
CREATE TABLE plugin_name (
	import_id bigint PRIMARY KEY REFERENCES import (id) ON DELETE CASCADE,
	name      text   NOT NULL,

	CONSTRAINT plugin_name_form CHECK (octet_length(name) BETWEEN 1 AND 240)
);

-- ── Writing an event ────────────────────────────────────────────────

CREATE FUNCTION plugin_wants(p_events text[]) RETURNS boolean
	LANGUAGE sql STABLE AS $$
	SELECT EXISTS (SELECT 1 FROM plugin_subscription WHERE event = ANY (p_events))
$$;

CREATE FUNCTION plugin_emit(p_event text, p_entity text, p_title bigint, p_fields jsonb) RETURNS void
	LANGUAGE plpgsql AS $$
DECLARE
	v_id     bigint;
	v_fields jsonb := p_fields;
BEGIN
	IF NOT EXISTS (SELECT 1 FROM plugin_subscription WHERE event = p_event) THEN
		RETURN;
	END IF;
	BEGIN
		IF p_title IS NOT NULL THEN
			v_fields := coalesce((SELECT jsonb_build_object('title', t.title, 'title_id', t.id,
				'title_kind', CASE t.kind WHEN 'film' THEN 'movie' ELSE t.kind END, 'year', t.year,
				'tmdb_id', (SELECT min(value) FROM meta_external_id x WHERE x.title_id = t.id AND x.scheme = 'tmdb'),
				'tvdb_id', (SELECT min(value) FROM meta_external_id x WHERE x.title_id = t.id AND x.scheme = 'tvdb'),
				'imdb_id', (SELECT min(value) FROM meta_external_id x WHERE x.title_id = t.id AND x.scheme = 'imdb'))
				FROM meta_title t WHERE t.id = p_title), '{}') || v_fields;
		END IF;
		INSERT INTO plugin_event (event, entity, fields) VALUES (p_event, p_entity, jsonb_strip_nulls(v_fields))
			RETURNING id INTO v_id;
		INSERT INTO plugin_delivery (event_id, plugin_id, entity)
			SELECT v_id, plugin_id, p_entity FROM plugin_subscription WHERE event = p_event;
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: the event % was not recorded for the plugins: %', p_event, SQLERRM;
	END;
END $$;

-- The full path of a place on a volume, or NULL.
CREATE FUNCTION plugin_path(p_volume bigint, p_rel text) RETURNS text
	LANGUAGE sql STABLE AS $$
	SELECT CASE WHEN p_rel = '' THEN path ELSE path || '/' || p_rel END FROM volume WHERE id = p_volume AND p_rel IS NOT NULL
$$;

CREATE FUNCTION plugin_root_path(p_root bigint, p_rel text) RETURNS text
	LANGUAGE sql STABLE AS $$
	SELECT plugin_path(volume_id, CASE WHEN rel_path = '' THEN p_rel ELSE rel_path || '/' || p_rel END)
	FROM library_root WHERE id = p_root
$$;

-- ── Grabs ───────────────────────────────────────────────────────────

CREATE FUNCTION plugin_on_grab() RETURNS trigger
	LANGUAGE plpgsql AS $$
DECLARE
	n        jsonb;
	v_events text[] := '{}';
	v_event  text;
	v_title  bigint;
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
		FOREACH v_event IN ARRAY v_events LOOP
			PERFORM plugin_emit(v_event, TG_TABLE_NAME || ':' || NEW.id, v_title, jsonb_build_object(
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

CREATE TRIGGER plugin_movie_grab AFTER INSERT OR UPDATE OF sent_at, close_reason ON movie_grab
	FOR EACH ROW EXECUTE FUNCTION plugin_on_grab();
CREATE TRIGGER plugin_series_grab AFTER INSERT OR UPDATE OF sent_at, close_reason ON series_grab
	FOR EACH ROW EXECUTE FUNCTION plugin_on_grab();

-- ── Downloads ───────────────────────────────────────────────────────

CREATE FUNCTION plugin_on_download() RETURNS trigger
	LANGUAGE plpgsql AS $$
DECLARE
	v_old text;
	v_event text;
	v_tenth integer;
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
		IF v_event IS NOT NULL THEN
			PERFORM plugin_emit(v_event, 'download:' || NEW.id, NEW.title_id, jsonb_build_object(
				'download_id', NEW.id, 'release', NEW.release_name, 'client', NEW.client_name, 'client_ref', NEW.client_ref,
				'protocol', NEW.protocol, 'size_bytes', NEW.size_bytes, 'done_bytes', NEW.done_bytes,
				'percent', CASE WHEN NEW.size_bytes > 0 THEN least(100, floor(100.0 * NEW.done_bytes / NEW.size_bytes)) END,
				'download_path', coalesce(plugin_path(NEW.volume_id, NEW.rel_path), NEW.client_path),
				'state', NEW.state, 'old_state', nullif(v_old, ''), 'error', coalesce(NEW.problem, NEW.message)));
		END IF;
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of download was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_download_made AFTER INSERT ON download
	FOR EACH ROW EXECUTE FUNCTION plugin_on_download();
CREATE TRIGGER plugin_download_changed AFTER UPDATE ON download
	FOR EACH ROW WHEN (OLD.state IS DISTINCT FROM NEW.state OR OLD.stalled IS DISTINCT FROM NEW.stalled
		OR OLD.done_bytes IS DISTINCT FROM NEW.done_bytes)
	EXECUTE FUNCTION plugin_on_download();

-- ── Imports and files ───────────────────────────────────────────────

CREATE FUNCTION plugin_on_import() RETURNS trigger
	LANGUAGE plpgsql AS $$
DECLARE
	v_old text;
	v_fields jsonb;
	v_event  text;
BEGIN
	IF NOT plugin_wants('{import.started,import.finished,import.upgraded,import.partial,import.waiting,import.needs-review,import.dismissed}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		v_old := '';
		IF TG_OP = 'UPDATE' THEN v_old := OLD.state; END IF;
		v_event := CASE WHEN NEW.state <> v_old THEN CASE NEW.state WHEN 'running' THEN 'import.started'
				WHEN 'imported' THEN 'import.finished' WHEN 'partial' THEN 'import.partial'
				WHEN 'blocked' THEN 'import.needs-review' WHEN 'dismissed' THEN 'import.dismissed' END END;
		-- A wait is told when it has a reason, and again when the reason changes.
		IF NEW.state = 'waiting' AND NEW.reason IS NOT NULL AND (TG_OP = 'INSERT' OR NEW.reason IS DISTINCT FROM OLD.reason) THEN
			v_event := 'import.waiting';
		END IF;
		IF v_event IS NULL THEN RETURN NULL; END IF;
		v_fields := jsonb_build_object('import_id', NEW.id, 'download_id', NEW.download_id, 'release', NEW.release_name,
			'quality', NEW.quality, 'protocol', NEW.protocol, 'library', (SELECT name FROM library_root WHERE id = NEW.root_id),
			'download_path', plugin_path(NEW.source_volume_id, NEW.source_path),
			'file_path', plugin_path(NEW.dest_volume_id, NEW.dest_dir), 'mode', NEW.mode, 'state', NEW.state,
			'old_state', nullif(v_old, ''), 'reason', NEW.reason, 'error', NEW.reason_text, 'user', NEW.requested_by);
		PERFORM plugin_emit(v_event, 'import:' || NEW.id, NEW.title_id, v_fields);
		IF v_event = 'import.finished' AND NEW.upgrade THEN
			PERFORM plugin_emit('import.upgraded', 'import:' || NEW.id, NEW.title_id, v_fields);
		END IF;
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of import was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_import AFTER INSERT OR UPDATE OF state, reason ON import
	FOR EACH ROW EXECUTE FUNCTION plugin_on_import();

CREATE FUNCTION plugin_on_import_file() RETURNS trigger
	LANGUAGE plpgsql AS $$
BEGIN
	IF NOT plugin_wants('{file.linked}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		IF plugin_wants('{file.linked}') THEN
			PERFORM plugin_emit('file.linked', 'import:' || i.id, i.title_id, jsonb_build_object('import_id', i.id,
				'download_id', i.download_id, 'release', i.release_name, 'quality', i.quality, 'size_bytes', NEW.size,
				'library', r.name, 'file_id', f.id, 'file_path', plugin_root_path(f.root_id, f.rel_path)))
			FROM import i JOIN library_file f ON f.id = NEW.library_file_id LEFT JOIN library_root r ON r.id = f.root_id
			WHERE i.id = NEW.import_id;
		END IF;
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of import file was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_import_file AFTER UPDATE OF library_file_id ON import_file
	FOR EACH ROW WHEN (NEW.library_file_id IS NOT NULL AND OLD.library_file_id IS DISTINCT FROM NEW.library_file_id)
	EXECUTE FUNCTION plugin_on_import_file();

CREATE FUNCTION plugin_on_recycle() RETURNS trigger
	LANGUAGE plpgsql AS $$
DECLARE
	v_event text;
BEGIN
	IF NOT plugin_wants('{file.recycled,file.purged,file.restored}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		v_event := CASE NEW.state WHEN 'kept' THEN 'file.recycled' WHEN 'removed' THEN 'file.purged'
			WHEN 'restored' THEN 'file.restored' END;
		IF v_event IS NOT NULL AND plugin_wants(ARRAY[v_event]) THEN
			PERFORM plugin_emit(v_event, 'recycle:' || NEW.id, NULL, jsonb_build_object('import_id', NEW.import_id,
				'file_path', plugin_path(NEW.volume_id, NEW.original_path),
				'recycle_path', plugin_path(NEW.volume_id, NEW.recycle_path),
				'title', NEW.label, 'quality', NEW.link_quality, 'release', NEW.link_release, 'size_bytes', NEW.size,
				'user', coalesce(NEW.restored_by, NEW.by_user), 'state', NEW.state));
		END IF;
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of recycle was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_recycle_made AFTER INSERT ON import_recycle
	FOR EACH ROW EXECUTE FUNCTION plugin_on_recycle();
CREATE TRIGGER plugin_recycle_changed AFTER UPDATE OF state ON import_recycle
	FOR EACH ROW WHEN (OLD.state IS DISTINCT FROM NEW.state) EXECUTE FUNCTION plugin_on_recycle();

CREATE FUNCTION plugin_on_rename() RETURNS trigger
	LANGUAGE plpgsql AS $$
BEGIN
	IF NOT plugin_wants('{file.renamed}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		IF plugin_wants('{file.renamed}') THEN
			PERFORM plugin_emit('file.renamed', 'file:' || coalesce(NEW.file_id, 0), NULL, jsonb_build_object(
				'file_id', NEW.file_id, 'library', (SELECT name FROM library_root WHERE id = NEW.root_id),
				'file_path', plugin_root_path(NEW.root_id, concat_ws('/', nullif(NEW.dir_path, ''), NEW.to_name)),
				'old_path', plugin_root_path(NEW.root_id, concat_ws('/', nullif(NEW.dir_path, ''), NEW.from_name)),
				'user', NEW.by_user));
		END IF;
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of rename was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_rename AFTER INSERT ON library_rename
	FOR EACH ROW EXECUTE FUNCTION plugin_on_rename();

-- ── Conversions ─────────────────────────────────────────────────────

CREATE FUNCTION plugin_on_conversion() RETURNS trigger
	LANGUAGE plpgsql AS $$
DECLARE
	v_event text;
	v_old   text;
BEGIN
	IF NOT plugin_wants('{conversion.queued,conversion.started,conversion.encoded,conversion.finished,conversion.failed,conversion.rejected}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		v_event := CASE NEW.state WHEN 'queued' THEN 'conversion.queued' WHEN 'encoding' THEN 'conversion.started'
			WHEN 'verifying' THEN 'conversion.encoded' WHEN 'done' THEN 'conversion.finished'
			WHEN 'failed' THEN 'conversion.failed' WHEN 'cancelled' THEN 'conversion.failed'
			WHEN 'rejected' THEN 'conversion.rejected' WHEN 'refused' THEN 'conversion.rejected' END;
		IF v_event IS NULL OR NOT plugin_wants(ARRAY[v_event]) THEN RETURN NULL; END IF;
		IF TG_OP = 'UPDATE' THEN v_old := OLD.state; END IF;
		PERFORM plugin_emit(v_event, 'conversion:' || NEW.id, NULL, jsonb_build_object('conversion_id', NEW.id,
			'run_id', NEW.run_id, 'file_id', NEW.file_id,
			'file_path', plugin_path(NEW.volume_id, concat_ws('/', nullif(NEW.root_path, ''), coalesce(NEW.new_rel_path, NEW.rel_path))),
			'old_path', plugin_path(NEW.volume_id, concat_ws('/', nullif(NEW.root_path, ''), NEW.rel_path)),
			'library', (SELECT name FROM library_root WHERE id = NEW.root_id),
			'profile', (SELECT name FROM conversion_profile_revision WHERE id = NEW.revision_id),
			'encoder', NEW.encoder, 'worker', NEW.worker, 'outcome', NEW.outcome, 'size_before', NEW.src_size,
			'size_after', NEW.output_size,
			'duration_s', floor(extract(epoch FROM coalesce(NEW.finished_at, clock_timestamp()) - NEW.requested_at))::bigint,
			'state', NEW.state, 'old_state', v_old, 'error', NEW.result_text, 'user', NEW.requested_by));
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of conversion was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_conversion_made AFTER INSERT ON conversion
	FOR EACH ROW EXECUTE FUNCTION plugin_on_conversion();
CREATE TRIGGER plugin_conversion_changed AFTER UPDATE OF state ON conversion
	FOR EACH ROW WHEN (OLD.state IS DISTINCT FROM NEW.state) EXECUTE FUNCTION plugin_on_conversion();

CREATE FUNCTION plugin_on_conversion_run() RETURNS trigger
	LANGUAGE plpgsql AS $$
DECLARE
	v_event text;
BEGIN
	IF NOT plugin_wants('{conversion.run-started,conversion.run-paused,conversion.run-finished}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		v_event := CASE WHEN NEW.state = 'running' AND OLD.state <> 'paused' THEN 'conversion.run-started'
			WHEN NEW.state = 'paused' THEN 'conversion.run-paused'
			WHEN NEW.state IN ('finished', 'cancelled', 'failed') THEN 'conversion.run-finished' END;
		IF v_event IS NOT NULL THEN
			PERFORM plugin_emit(v_event, 'run:' || NEW.id, NULL, jsonb_build_object('run_id', NEW.id, 'state', NEW.state,
				'old_state', OLD.state, 'outcome', NEW.outcome, 'reason', NEW.pause_code,
				'error', coalesce(NEW.finish_text, NEW.pause_text), 'user', coalesce(NEW.started_by, NEW.created_by),
				'profile', (SELECT name FROM conversion_profile_revision WHERE id = NEW.revision_id)));
		END IF;
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of conversion run was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_conversion_run AFTER UPDATE OF state ON conversion_run
	FOR EACH ROW WHEN (OLD.state IS DISTINCT FROM NEW.state) EXECUTE FUNCTION plugin_on_conversion_run();

CREATE FUNCTION plugin_on_run_entry() RETURNS trigger
	LANGUAGE plpgsql AS $$
BEGIN
	IF NOT plugin_wants('{conversion.skipped}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		PERFORM plugin_emit('conversion.skipped', 'run:' || NEW.run_id, NULL, jsonb_build_object('run_id', NEW.run_id,
			'file_path', plugin_root_path(NEW.root_id, NEW.rel_path), 'size_bytes', NEW.size,
			'library', (SELECT name FROM library_root WHERE id = NEW.root_id),
			'reason', NEW.reason_code, 'error', NEW.reason_text));
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of run entry was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_run_entry AFTER UPDATE OF state ON conversion_run_entry
	FOR EACH ROW WHEN (OLD.state IS DISTINCT FROM NEW.state AND NEW.state = 'skipped')
	EXECUTE FUNCTION plugin_on_run_entry();

-- ── Titles ──────────────────────────────────────────────────────────

CREATE FUNCTION plugin_on_title() RETURNS trigger
	LANGUAGE plpgsql AS $$
DECLARE
	r       record;
	j       jsonb;
	v_event text;
BEGIN
	IF NOT plugin_wants('{title.added,title.removed,title.edited}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		v_event := CASE TG_OP WHEN 'INSERT' THEN 'title.added' WHEN 'DELETE' THEN 'title.removed' ELSE 'title.edited' END;
		IF NOT plugin_wants(ARRAY[v_event]) THEN RETURN NULL; END IF;
		IF TG_OP = 'DELETE' THEN r := OLD; ELSE r := NEW; END IF;
		j := to_jsonb(r);
		PERFORM plugin_emit(v_event, TG_TABLE_NAME || ':' || r.id, r.title_id, jsonb_build_object(
			'item_id', r.id, 'library', (SELECT name FROM library_root WHERE id = r.root_id),
			'monitored', j->'monitored', 'user', r.added_by));
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of title was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_movie AFTER INSERT OR DELETE OR UPDATE OF monitored, quality_profile_id, root_id, min_availability ON movie
	FOR EACH ROW EXECUTE FUNCTION plugin_on_title();
CREATE TRIGGER plugin_series AFTER INSERT OR DELETE OR UPDATE OF monitor_new, quality_profile_id, root_id, season_folders ON series
	FOR EACH ROW EXECUTE FUNCTION plugin_on_title();

CREATE FUNCTION plugin_on_season() RETURNS trigger
	LANGUAGE plpgsql AS $$
BEGIN
	IF NOT plugin_wants('{title.monitored}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		PERFORM plugin_emit('title.monitored', 'series:' || NEW.series_id, s.title_id, jsonb_build_object(
			'item_id', NEW.series_id, 'season', NEW.number, 'monitored', NEW.monitored))
		FROM series s WHERE s.id = NEW.series_id;
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of season was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_season AFTER UPDATE OF monitored ON series_season
	FOR EACH ROW WHEN (OLD.monitored IS DISTINCT FROM NEW.monitored) EXECUTE FUNCTION plugin_on_season();

-- Once for each statement and season, with the episodes' numbers: a season
-- is many rows.
CREATE FUNCTION plugin_on_episodes_added() RETURNS trigger
	LANGUAGE plpgsql AS $$
BEGIN
	IF NOT plugin_wants('{title.episodes}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		IF plugin_wants('{title.episodes}') THEN
			PERFORM plugin_emit('title.episodes', 'series:' || s.id, s.title_id, jsonb_build_object('item_id', s.id,
				'season', e.season_number, 'episodes', e.numbers))
			FROM (SELECT series_id, season_number, string_agg(number::text, ',' ORDER BY number) AS numbers
				FROM new_rows GROUP BY 1, 2) e JOIN series s ON s.id = e.series_id;
		END IF;
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of episodes added was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_episodes_added AFTER INSERT ON series_episode REFERENCING NEW TABLE AS new_rows
	FOR EACH STATEMENT EXECUTE FUNCTION plugin_on_episodes_added();

CREATE FUNCTION plugin_on_episodes_changed() RETURNS trigger
	LANGUAGE plpgsql AS $$
BEGIN
	IF NOT plugin_wants('{title.monitored}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		IF plugin_wants('{title.monitored}') THEN
			PERFORM plugin_emit('title.monitored', 'series:' || s.id, s.title_id, jsonb_build_object('item_id', s.id,
				'season', e.season_number, 'episodes', e.numbers, 'monitored', e.monitored))
			FROM (SELECT n.series_id, n.season_number, n.monitored, string_agg(n.number::text, ',' ORDER BY n.number) AS numbers
				FROM new_rows n JOIN old_rows o ON o.id = n.id AND o.monitored IS DISTINCT FROM n.monitored
				GROUP BY 1, 2, 3) e JOIN series s ON s.id = e.series_id;
		END IF;
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of episodes changed was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_episodes_changed AFTER UPDATE ON series_episode
	REFERENCING OLD TABLE AS old_rows NEW TABLE AS new_rows
	FOR EACH STATEMENT EXECUTE FUNCTION plugin_on_episodes_changed();

-- ── Requests ────────────────────────────────────────────────────────

CREATE FUNCTION plugin_on_request() RETURNS trigger
	LANGUAGE plpgsql AS $$
DECLARE
	v_events text[] := '{}';
	v_event  text;
BEGIN
	IF NOT plugin_wants('{request.made,request.approved,request.declined,request.withdrawn,request.placed,request.removed}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		IF TG_OP = 'INSERT' THEN v_events := v_events || 'request.made'::text; END IF;
		IF (TG_OP = 'INSERT' OR NEW.decision IS DISTINCT FROM OLD.decision)
				AND NEW.decision IN ('approved', 'declined', 'withdrawn', 'removed') THEN
			v_events := v_events || ('request.' || NEW.decision);
		END IF;
		IF NEW.added_at IS NOT NULL AND (TG_OP = 'INSERT' OR OLD.added_at IS NULL) THEN
			v_events := v_events || 'request.placed'::text;
		END IF;
		FOREACH v_event IN ARRAY v_events LOOP
			PERFORM plugin_emit(v_event, 'request:' || NEW.id, NEW.title_id, jsonb_build_object('request_id', NEW.public_id,
				'user', NEW.requested_name, 'decided_by', NEW.decided_by, 'state', NEW.decision,
				'reason', NEW.decline_reason, 'error', NEW.add_error));
		END LOOP;
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of request was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_request AFTER INSERT OR UPDATE ON request
	FOR EACH ROW EXECUTE FUNCTION plugin_on_request();

-- ── The library ─────────────────────────────────────────────────────

CREATE FUNCTION plugin_on_scan() RETURNS trigger
	LANGUAGE plpgsql AS $$
DECLARE
	v_event text;
BEGIN
	IF NOT plugin_wants('{library.scan-started,library.scan-finished,library.scan-incomplete}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		v_event := CASE NEW.status WHEN 'running' THEN 'library.scan-started' WHEN 'complete' THEN 'library.scan-finished'
			ELSE 'library.scan-incomplete' END;
		PERFORM plugin_emit(v_event, 'root:' || NEW.root_id, NULL, jsonb_build_object('scan_id', NEW.id,
			'library', (SELECT name FROM library_root WHERE id = NEW.root_id),
			'file_path', plugin_root_path(NEW.root_id, ''), 'files', NEW.files, 'new_files', NEW.new_files,
			'changed_files', NEW.changed_files, 'removed_files', NEW.removed, 'state', NEW.status, 'reason', NEW.reason,
			'error', NEW.message));
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of scan was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_scan_made AFTER INSERT ON library_scan
	FOR EACH ROW EXECUTE FUNCTION plugin_on_scan();
CREATE TRIGGER plugin_scan_changed AFTER UPDATE OF status ON library_scan
	FOR EACH ROW WHEN (OLD.status IS DISTINCT FROM NEW.status) EXECUTE FUNCTION plugin_on_scan();

CREATE FUNCTION plugin_on_identity() RETURNS trigger
	LANGUAGE plpgsql AS $$
DECLARE
	v_event text;
BEGIN
	IF NOT plugin_wants('{library.identified,library.needs-review}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		v_event := CASE NEW.state WHEN 'linked' THEN 'library.identified' ELSE 'library.needs-review' END;
		IF plugin_wants(ARRAY[v_event]) AND (TG_OP = 'INSERT' OR OLD.state IS DISTINCT FROM NEW.state
				OR OLD.title_id IS DISTINCT FROM NEW.title_id) THEN
			PERFORM plugin_emit(v_event, 'identity:' || NEW.id, NEW.title_id, jsonb_build_object(
				'library', (SELECT name FROM library_root WHERE id = NEW.root_id),
				'file_path', plugin_root_path(NEW.root_id, NEW.rel_path), 'state', NEW.state, 'reason', NEW.doubt,
				'user', NEW.decided_by));
		END IF;
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of identity was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_identity AFTER INSERT OR UPDATE OF state, title_id ON library_identity
	FOR EACH ROW WHEN (NEW.state IN ('linked', 'review')) EXECUTE FUNCTION plugin_on_identity();

-- ── What works and what does not ────────────────────────────────────

CREATE FUNCTION plugin_on_service() RETURNS trigger
	LANGUAGE plpgsql AS $$
BEGIN
	IF NOT plugin_wants('{indexer.failing,indexer.recovered,client.failing,client.recovered}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		PERFORM plugin_emit(CASE TG_TABLE_NAME WHEN 'indexer_source' THEN 'indexer' ELSE 'client' END
				|| CASE WHEN NEW.not_working_since IS NULL THEN '.recovered' ELSE '.failing' END,
			TG_TABLE_NAME || ':' || NEW.id, NULL,
			jsonb_build_object(CASE TG_TABLE_NAME WHEN 'indexer_source' THEN 'indexer' ELSE 'client' END, NEW.name,
				'state', NEW.state, 'old_state', OLD.state, 'error', NEW.state_message));
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of service was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_indexer_source AFTER UPDATE OF not_working_since ON indexer_source
	FOR EACH ROW WHEN ((OLD.not_working_since IS NULL) <> (NEW.not_working_since IS NULL))
	EXECUTE FUNCTION plugin_on_service();
CREATE TRIGGER plugin_download_client AFTER UPDATE OF not_working_since ON download_client
	FOR EACH ROW WHEN ((OLD.not_working_since IS NULL) <> (NEW.not_working_since IS NULL))
	EXECUTE FUNCTION plugin_on_service();

CREATE FUNCTION plugin_on_volume() RETURNS trigger
	LANGUAGE plpgsql AS $$
DECLARE
	v_fields jsonb;
BEGIN
	IF NOT plugin_wants('{disk.back,disk.offline,disk.low}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		v_fields := jsonb_build_object('disk', NEW.name, 'file_path', NEW.path, 'state', NEW.state,
			'old_state', OLD.state, 'reason', NEW.state_reason, 'size_bytes', NEW.total_bytes, 'free_bytes', NEW.available_bytes);
		IF (OLD.state IN ('online', 'read_only')) <> (NEW.state IN ('online', 'read_only')) THEN
			PERFORM plugin_emit(CASE WHEN NEW.state IN ('online', 'read_only') THEN 'disk.back' ELSE 'disk.offline' END,
				'volume:' || NEW.id, NULL, v_fields);
		END IF;
		IF NEW.total_bytes > 0 AND NEW.available_bytes < NEW.total_bytes / 20
				AND (OLD.available_bytes IS NULL OR OLD.total_bytes IS NULL OR OLD.available_bytes >= OLD.total_bytes / 20) THEN
			PERFORM plugin_emit('disk.low', 'volume:' || NEW.id, NULL, v_fields);
		END IF;
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of volume was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_volume AFTER UPDATE OF state, available_bytes, total_bytes ON volume
	FOR EACH ROW WHEN (OLD.state IS DISTINCT FROM NEW.state OR OLD.available_bytes IS DISTINCT FROM NEW.available_bytes
		OR OLD.total_bytes IS DISTINCT FROM NEW.total_bytes)
	EXECUTE FUNCTION plugin_on_volume();

CREATE FUNCTION plugin_on_job() RETURNS trigger
	LANGUAGE plpgsql AS $$
BEGIN
	IF NOT plugin_wants('{job.failed}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		PERFORM plugin_emit('job.failed', 'job:' || NEW.id, NULL, jsonb_build_object('job_id', NEW.id, 'job', NEW.kind,
			'job_attempts', NEW.attempts, 'error', NEW.last_error));
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of job was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_job AFTER UPDATE OF state ON job
	FOR EACH ROW WHEN (NEW.state = 'failed' AND OLD.state IS DISTINCT FROM 'failed') EXECUTE FUNCTION plugin_on_job();

CREATE FUNCTION plugin_on_worker() RETURNS trigger
	LANGUAGE plpgsql AS $$
BEGIN
	IF NOT plugin_wants('{worker.registered}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		PERFORM plugin_emit('worker.registered', 'worker:' || NEW.id, NULL, jsonb_build_object('worker', NEW.name));
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of worker was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_worker AFTER UPDATE OF registered_at ON worker
	FOR EACH ROW WHEN (NEW.registered_at IS NOT NULL AND OLD.registered_at IS NULL) EXECUTE FUNCTION plugin_on_worker();

CREATE FUNCTION plugin_on_youtube() RETURNS trigger
	LANGUAGE plpgsql AS $$
BEGIN
	IF NOT plugin_wants('{youtube.wanted,youtube.fetched,youtube.failed}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		PERFORM plugin_emit('youtube.' || NEW.state, 'youtube:' || NEW.video_id, NULL, jsonb_build_object(
			'title', NEW.title, 'video_id', NEW.video_id, 'file_path', plugin_path(NEW.volume_id, NEW.rel_path),
			'size_bytes', NEW.size_bytes, 'state', NEW.state, 'old_state', OLD.state, 'error', NEW.message,
			'user', NEW.asked_by));
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of youtube was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_youtube AFTER UPDATE OF state ON youtube_video
	FOR EACH ROW WHEN (OLD.state IS DISTINCT FROM NEW.state AND NEW.state IN ('wanted', 'fetched', 'failed'))
	EXECUTE FUNCTION plugin_on_youtube();

-- The key alone: a setting may be a secret.
CREATE FUNCTION plugin_on_setting() RETURNS trigger
	LANGUAGE plpgsql AS $$
BEGIN
	IF NOT plugin_wants('{settings.changed}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		PERFORM plugin_emit('settings.changed', 'settings', NULL, jsonb_build_object('setting',
			CASE TG_OP WHEN 'DELETE' THEN OLD.key ELSE NEW.key END));
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of setting was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_setting AFTER INSERT OR UPDATE OR DELETE ON setting
	FOR EACH ROW EXECUTE FUNCTION plugin_on_setting();

CREATE FUNCTION plugin_on_session() RETURNS trigger
	LANGUAGE plpgsql AS $$
BEGIN
	IF NOT plugin_wants('{system.login}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		PERFORM plugin_emit('system.login', 'login', NULL, jsonb_build_object('user',
			(SELECT username FROM app_user WHERE id = NEW.user_id), 'address', NEW.client_address, 'via', NEW.kind));
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of session was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

CREATE TRIGGER plugin_session AFTER INSERT ON web_session
	FOR EACH ROW EXECUTE FUNCTION plugin_on_session();

-- What is held is held by one plugin, and let go for that plugin.
ALTER TABLE plugin_hold DROP CONSTRAINT plugin_hold_hook_entity_key;
ALTER TABLE plugin_hold ADD CONSTRAINT plugin_hold_once UNIQUE (hook, entity, plugin_id);
ALTER TABLE plugin_hold ADD COLUMN seen_at timestamptz NOT NULL DEFAULT now();

CREATE INDEX plugin_hold_seen ON plugin_hold (seen_at);
CREATE INDEX plugin_hold_plugin ON plugin_hold (plugin_id);

-- The title a file of the library belongs to: plugins that keep titles look
-- for it, and a path need not have it.
CREATE FUNCTION plugin_title_of_file(p_file bigint) RETURNS text
	LANGUAGE sql STABLE AS $$
	SELECT t.title FROM meta_title t WHERE t.id = coalesce(
		(SELECT m.title_id FROM movie_file f JOIN movie m ON m.id = f.movie_id WHERE f.file_id = p_file),
		(SELECT s.title_id FROM series_file f JOIN series s ON s.id = f.series_id WHERE f.file_id = p_file))
$$;

CREATE FUNCTION plugin_title_of_import(p_import bigint) RETURNS text
	LANGUAGE sql STABLE AS $$
	SELECT coalesce(t.title, i.title_label) FROM import i LEFT JOIN meta_title t ON t.id = i.title_id WHERE i.id = p_import
$$;

-- A setting that is written as it was has not changed.
CREATE OR REPLACE FUNCTION plugin_on_setting() RETURNS trigger
	LANGUAGE plpgsql AS $$
BEGIN
	IF NOT plugin_wants('{settings.changed}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		IF TG_OP = 'UPDATE' AND to_jsonb(OLD) -> 'value' IS NOT DISTINCT FROM to_jsonb(NEW) -> 'value' THEN
			RETURN NULL;
		END IF;
		PERFORM plugin_emit('settings.changed', 'settings', NULL, jsonb_build_object('setting',
			CASE TG_OP WHEN 'DELETE' THEN OLD.key ELSE NEW.key END));
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of setting was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

-- Nor has a title.
CREATE OR REPLACE FUNCTION plugin_on_title() RETURNS trigger
	LANGUAGE plpgsql AS $$
DECLARE
	r       record;
	j       jsonb;
	v_event text;
BEGIN
	IF NOT plugin_wants('{title.added,title.removed,title.edited}') THEN
		RETURN NULL;
	END IF;
	BEGIN
		v_event := CASE TG_OP WHEN 'INSERT' THEN 'title.added' WHEN 'DELETE' THEN 'title.removed' ELSE 'title.edited' END;
		IF NOT plugin_wants(ARRAY[v_event]) THEN RETURN NULL; END IF;
		IF TG_OP = 'UPDATE' AND (SELECT bool_and(to_jsonb(OLD) -> k IS NOT DISTINCT FROM to_jsonb(NEW) -> k) FROM
			unnest(ARRAY['monitored', 'monitor_new', 'quality_profile_id', 'root_id', 'min_availability',
			'season_folders']) k) THEN
			RETURN NULL;
		END IF;
		IF TG_OP = 'DELETE' THEN r := OLD; ELSE r := NEW; END IF;
		j := to_jsonb(r);
		PERFORM plugin_emit(v_event, TG_TABLE_NAME || ':' || r.id, r.title_id, jsonb_build_object(
			'item_id', r.id, 'library', (SELECT name FROM library_root WHERE id = r.root_id),
			'monitored', j->'monitored', 'user', r.added_by));
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'axis: an event of title was not recorded for the plugins: %', SQLERRM;
	END;
	RETURN NULL;
END $$;

-- Found whatever the search path of who makes the change is.
DO $$
DECLARE
	f regprocedure;
BEGIN
	FOR f IN SELECT p.oid::regprocedure FROM pg_proc p JOIN pg_namespace n ON n.oid = p.pronamespace
		WHERE n.nspname = current_schema() AND p.proname LIKE 'plugin\_%' ORDER BY 1
	LOOP
		EXECUTE format('ALTER FUNCTION %s SET search_path FROM CURRENT', f);
	END LOOP;
END $$;
