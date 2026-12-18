-- 20261217221205_books_convert.sql - the EPUB copies that Axis makes of the
-- books' files of the MOBI family
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-books-module, stage 2c: design.md section 6e, "What is stored".)
--
--  - book_conversion: one row for each conversion of a book's file of the
--    MOBI family into an EPUB copy, which Axis keeps in .axis-converted at
--    the top of the file's volume, named <book_file id>-<conversion id>.epub.
--    The copy is not a file of the book: it can be removed and made again.
--    Its states: queued, running (a run under the token in lease), placing
--    (its new file's SHA-256, size and name recorded, the rename not yet
--    known to be on the disk), ready, failed (a result of the book, or
--    source_changed) and superseded.  At most one open (queued, running or
--    placing) and one ready for each file.  The run records the stage it is
--    in and the versions that run it (Axis's, the converter's, libmobi's and
--    the normaliser's), so that a failed row is tried again only when a
--    version that its stage depends on differs (rule 4 of "The outcome of a
--    run").  A wait (wait_reason, retry_at, waits) is never final and never
--    a strike; strikes count to 3, the third final.  The SHA-256 sums are
--    text of 64 lower-case hexadecimal digits, the form of book_file.sha256,
--    so the two are compared as they are.  A row failed as source_changed
--    keeps in source_sha256 the SHA-256 that its run read from the file and
--    in record_sha256 the one that book_file recorded then, so that a new
--    conversion is made only when the record has changed since.  volume_id
--    is the copy's volume: a placing or ready row needs it, so the row goes
--    with the volume (ON DELETE CASCADE).
--  - The trigger book_file_conversion_source: an update of a book_file row
--    that changes its book, its format or a SHA-256 that was set makes the
--    file's open and ready conversions superseded (source_changed).  Its one
--    statement sets exactly the state, the reason, lease, wait_reason,
--    retry_at and ended_at, which every row it touches allows, so that it
--    never fails the writer's transaction (an import's).
--  - book_converted_leftover: the names in a volume's .axis-converted that
--    are not of a copy's form, which Axis never removes, as books.convert-check
--    last listed them, for the disk's page.
--  - book_place.conversion_id: the copy a place was kept in, so that a
--    place in another copy starts again.
--  - book_event's kinds converted and convert_failed.
--
-- On a live database: one transaction.  The new table is empty; the trigger
-- and the new column (no default) rewrite nothing.  book_file and
-- book_place are locked for writes until the commit (a few statements);
-- book_event's check is replaced as NOT VALID and validated after, which
-- reads the table once under a lock that lets writes in.

CREATE TABLE book_conversion (
	id                 bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	book_file_id       bigint      NOT NULL REFERENCES book_file (id) ON DELETE CASCADE,
	state              text        NOT NULL DEFAULT 'queued',
	lease              uuid,
	job_id             bigint      REFERENCES job (id) ON DELETE SET NULL,
	stage              text,
	reason             text,
	rule               text,
	wait_reason        text,
	wait_detail        text,
	retry_at           timestamptz,
	waits              integer     NOT NULL DEFAULT 0,
	exit_code          smallint,
	signal_name        text,
	takes              integer     NOT NULL DEFAULT 0,
	strikes            integer     NOT NULL DEFAULT 0,
	source_sha256      text,
	record_sha256      text,
	source_device      bigint,
	source_inode       bigint,
	source_size        bigint,
	source_ctime_ns    bigint,
	source_mtime_ns    bigint,
	sha256             text,
	size_bytes         bigint,
	file_name          text,
	volume_id          bigint      REFERENCES volume (id) ON DELETE CASCADE,
	axis_version       text,
	converter_version  integer,
	libmobi_version    text,
	normaliser_version integer,
	mends              integer,
	parts              integer,
	images_dropped     integer,
	created_at         timestamptz NOT NULL DEFAULT now(),
	started_at         timestamptz,
	ended_at           timestamptz,

	CONSTRAINT book_conversion_state CHECK (
		state IN ('queued', 'running', 'placing', 'ready', 'failed', 'superseded')),
	-- A lease while a run holds it: running and placing, and only then.
	CONSTRAINT book_conversion_lease CHECK ((state IN ('running', 'placing')) = (lease IS NOT NULL)),
	CONSTRAINT book_conversion_stage CHECK (
		(stage IS NULL OR stage IN ('copy', 'convert', 'normalise', 'check', 'place'))
		AND (state NOT IN ('running', 'placing', 'ready', 'failed') OR stage IS NOT NULL)),
	-- The reason of an end, and only of an end.
	CONSTRAINT book_conversion_reason CHECK (
		(state IN ('failed', 'superseded')) = (reason IS NOT NULL)
		AND (state <> 'failed' OR reason IN ('locked', 'not_convertible', 'unreadable', 'too_large', 'not_epub',
			'cannot_normalise', 'crashed', 'too_slow', 'killed', 'interrupted', 'source_changed'))
		AND (state <> 'superseded' OR reason IN ('source_changed', 'newer', 'gone'))),
	CONSTRAINT book_conversion_rule CHECK (
		(rule IS NULL OR rule IN ('part_refused', 'text_changed', 'not_whole', 'past_bound'))
		AND (rule IS NULL OR reason = 'cannot_normalise')
		AND (state <> 'failed' OR reason <> 'cannot_normalise' OR rule IS NOT NULL)),
	-- A wait, only of a conversion that is to run again.
	CONSTRAINT book_conversion_wait CHECK (
		(wait_reason IS NULL OR wait_reason IN ('no_room', 'read_only', 'io_error', 'converter_fault', 'not_started',
			'source_unavailable'))
		AND (wait_reason IS NULL OR state IN ('queued', 'placing'))
		AND (wait_detail IS NULL OR char_length(wait_detail) BETWEEN 1 AND 200)
		AND waits >= 0),
	CONSTRAINT book_conversion_counts CHECK (
		takes >= 0 AND strikes BETWEEN 0 AND 3
		AND (signal_name IS NULL OR char_length(signal_name) BETWEEN 1 AND 16)
		AND (mends IS NULL OR mends >= 0) AND (parts IS NULL OR parts >= 0)
		AND (images_dropped IS NULL OR images_dropped >= 0)),
	CONSTRAINT book_conversion_source CHECK (
		(source_sha256 IS NULL OR source_sha256 ~ '^[0-9a-f]{64}$')
		AND (record_sha256 IS NULL OR record_sha256 ~ '^[0-9a-f]{64}$')
		AND (source_size IS NULL OR source_size >= 0)),
	-- The copy: its SHA-256, size, name and volume from placing on.
	CONSTRAINT book_conversion_copy CHECK (
		(sha256 IS NULL OR sha256 ~ '^[0-9a-f]{64}$')
		AND (size_bytes IS NULL OR size_bytes >= 0)
		AND (file_name IS NULL OR file_name ~ '^[1-9][0-9]{0,18}-[1-9][0-9]{0,18}\.epub$')
		AND (state NOT IN ('placing', 'ready') OR (sha256 IS NOT NULL AND size_bytes IS NOT NULL
			AND file_name IS NOT NULL AND volume_id IS NOT NULL AND source_sha256 IS NOT NULL))),
	-- The versions, from the take on; a failed row keeps all four.
	CONSTRAINT book_conversion_versions CHECK (
		(axis_version IS NULL OR char_length(axis_version) BETWEEN 1 AND 80)
		AND (libmobi_version IS NULL OR char_length(libmobi_version) BETWEEN 1 AND 200)
		AND (converter_version IS NULL OR converter_version >= 0)
		AND (normaliser_version IS NULL OR normaliser_version >= 0)
		AND (state NOT IN ('running', 'placing', 'ready', 'failed') OR (axis_version IS NOT NULL
			AND libmobi_version IS NOT NULL AND converter_version IS NOT NULL AND normaliser_version IS NOT NULL)))
);

-- One open and one ready conversion of a file, at most.
CREATE UNIQUE INDEX book_conversion_one_open ON book_conversion (book_file_id)
	WHERE state IN ('queued', 'running', 'placing');
CREATE UNIQUE INDEX book_conversion_one_ready ON book_conversion (book_file_id) WHERE state = 'ready';
CREATE INDEX book_conversion_file_idx ON book_conversion (book_file_id);
CREATE INDEX book_conversion_job_idx ON book_conversion (job_id);
CREATE INDEX book_conversion_volume_idx ON book_conversion (volume_id);
-- The check job's turn.
CREATE INDEX book_conversion_due ON book_conversion (state, retry_at);

CREATE FUNCTION book_file_conversion_source() RETURNS trigger
	LANGUAGE plpgsql AS $$
BEGIN
	IF NEW.book_id IS DISTINCT FROM OLD.book_id OR NEW.format IS DISTINCT FROM OLD.format
	   OR (OLD.sha256 IS NOT NULL AND NEW.sha256 IS DISTINCT FROM OLD.sha256) THEN
		UPDATE book_conversion SET state = 'superseded', reason = 'source_changed', lease = NULL,
			wait_reason = NULL, retry_at = NULL, ended_at = now()
			WHERE book_file_id = NEW.id AND state IN ('queued', 'running', 'placing', 'ready');
	END IF;
	RETURN NULL;
END $$;

CREATE TRIGGER book_file_conversion_source AFTER UPDATE ON book_file
	FOR EACH ROW EXECUTE FUNCTION book_file_conversion_source();

CREATE TABLE book_converted_leftover (
	volume_id     bigint      NOT NULL REFERENCES volume (id) ON DELETE CASCADE,
	name          text        COLLATE "C" NOT NULL,
	size          bigint      NOT NULL,
	first_seen_at timestamptz NOT NULL DEFAULT now(),
	last_seen_at  timestamptz NOT NULL DEFAULT now(),

	PRIMARY KEY (volume_id, name),
	CONSTRAINT book_converted_leftover_form CHECK (octet_length(name) BETWEEN 1 AND 1020 AND size >= 0)
);

ALTER TABLE book_place ADD COLUMN conversion_id bigint REFERENCES book_conversion (id) ON DELETE SET NULL;
CREATE INDEX book_place_conversion_idx ON book_place (conversion_id);

ALTER TABLE book_event DROP CONSTRAINT book_event_kind;
ALTER TABLE book_event ADD CONSTRAINT book_event_kind CHECK (kind IN ('added', 'removed', 'changed', 'searched',
	'skipped', 'grabbed', 'not_sent', 'failed', 'blocklisted', 'unblocked', 'removal', 'completed', 'abandoned',
	'attention', 'imported', 'import_blocked', 'import_waiting', 'import_action', 'upgraded', 'hand_link',
	'handed_over', 'handover_taken', 'handover_not_taken', 'taken_back', 'converted', 'convert_failed')) NOT VALID;
ALTER TABLE book_event VALIDATE CONSTRAINT book_event_kind;
