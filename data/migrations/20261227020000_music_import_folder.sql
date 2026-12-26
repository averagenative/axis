-- 20261227020000_music_import_folder.sql - the import folder of Music, what
-- was put into it, and the copies of an album a person keeps both of
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 4's second part; design.md section 11.)  A
-- library folder for Music may be an import folder now: Axis takes each
-- album folder put into it once it stops changing, recognizes it, and files
-- it through the import of a download (src/modules/music/
-- axis-music-import-folder.c).  Recorded here:
--
--  - library_root: the kind 'import' is allowed for a folder of Music, as
--    it is for one of Books (a folder below the disk's top, never the whole
--    disk).
--  - import.kind: 'folder', an import of what a person put into an import
--    folder of Music: its files are moved, as a download's are.
--  - music_import_folder: the choices of each import folder of Music: the
--    Music folder it files into, the profile of an album it adds, whether it
--    adds an album that is not in Axis yet, and whether it cleans up after
--    filing.
--  - music_drop: one name at the top of an import folder (an album's folder,
--    or a file on its own), by the import folder and its stored name: what
--    Axis saw of it last (a SHA-256 of its files' names and values, which
--    the module makes, so its form needs no migration), since when it is
--    still, its state (settling, waiting, importing, filed, left), why it
--    waits in a code and a sentence, how many files and audio files it has
--    and their size, the album it was recognized as and the candidates a
--    person is asked between, a person's answer, the import that files it,
--    a person's answer to filing among their own songs with the token of
--    the question it answers, how many times in a row it could not be
--    looked up, and when it was filed and cleaned up after.
--  - music_copies_kept: an album whose copies a person chose to keep (Keep
--    both, on Duplicates), with the names of the copies they kept: a new
--    copy lists the album again.
--  - music_event.kind: 'copy_deleted' (a copy of an album sent to the
--    recycle folder from Duplicates) and 'copies_kept', added to the kinds
--    the check has, whatever another migration added before this one.
--
-- On a live database: the file runs in one transaction, so every lock a
-- statement takes is held until it commits, and migrations run with
-- lock_timeout off.  The change of the checks of library_root and import
-- holds an ACCESS EXCLUSIVE lock on each until the commit, and each
-- VALIDATE reads its table while that lock is held: a few rows of
-- library_root, and one row for each import, which a library of 100,000
-- imports reads in well under a second.  The new tables' foreign keys hold
-- writes to library_root, music_profile, meta_title, music_album and import
-- until the commit (SHARE ROW EXCLUSIVE).  The kinds of the history are
-- read once from its rows.  Axis runs its migrations at its start, before
-- it serves or imports, so only another program reading these tables
-- waits.

-- ── An import folder of Music ───────────────────────────────────────

ALTER TABLE library_root DROP CONSTRAINT library_root_ingest;
ALTER TABLE library_root ADD CONSTRAINT library_root_ingest CHECK (mode = 'keep'
	OR (media_type = 'books' AND (rel_path <> '' OR mode = 'calibre'))
	OR (media_type = 'music' AND mode = 'import' AND rel_path <> '')) NOT VALID;
ALTER TABLE library_root VALIDATE CONSTRAINT library_root_ingest;

ALTER TABLE import DROP CONSTRAINT import_kind;
ALTER TABLE import ADD CONSTRAINT import_kind CHECK (kind IN ('auto', 'manual', 'folder')) NOT VALID;
ALTER TABLE import VALIDATE CONSTRAINT import_kind;

CREATE TABLE music_import_folder (
	root_id      bigint      PRIMARY KEY REFERENCES library_root (id) ON DELETE CASCADE,
	-- The Music folder it files into; a removed one leaves it without, which
	-- its page says.
	dest_root_id bigint      REFERENCES library_root (id) ON DELETE SET NULL,
	profile_id   bigint      REFERENCES music_profile (id) ON DELETE SET NULL,
	add_albums   boolean     NOT NULL DEFAULT true,
	cleanup      boolean     NOT NULL DEFAULT false,
	updated_by   text,
	updated_at   timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT music_import_folder_by CHECK (updated_by IS NULL OR char_length(updated_by) BETWEEN 1 AND 200),
	CONSTRAINT music_import_folder_other CHECK (dest_root_id IS NULL OR dest_root_id <> root_id)
);

CREATE INDEX music_import_folder_dest ON music_import_folder (dest_root_id);
CREATE INDEX music_import_folder_profile ON music_import_folder (profile_id);

-- ── What was put into it ─────────────────────────────────────────────

CREATE TABLE music_drop (
	id              bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	root_id         bigint      NOT NULL REFERENCES library_root (id) ON DELETE CASCADE,
	name            text        COLLATE "C" NOT NULL,
	is_folder       boolean     NOT NULL,
	signature       text        COLLATE "C" NOT NULL,
	still_since     timestamptz NOT NULL DEFAULT now(),
	looks_still     integer     NOT NULL DEFAULT 1,
	state           text        NOT NULL DEFAULT 'settling',
	code            text,
	reason          text,
	files           integer     NOT NULL DEFAULT 0,
	songs           integer     NOT NULL DEFAULT 0,
	size            bigint      NOT NULL DEFAULT 0,
	title_id        bigint      REFERENCES meta_title (id) ON DELETE SET NULL,
	album_id        bigint      REFERENCES music_album (id) ON DELETE SET NULL,
	candidates      bigint[]    NOT NULL DEFAULT '{}',
	answer_title_id bigint      REFERENCES meta_title (id) ON DELETE SET NULL,
	answered_by     text,
	import_id       bigint      REFERENCES import (id) ON DELETE SET NULL,
	agreed_how      text,
	agreed_question text,
	agreed_by       text,
	attempts        integer     NOT NULL DEFAULT 0,
	retry_after     timestamptz,
	seen_at         timestamptz NOT NULL DEFAULT now(),
	waiting_since   timestamptz,
	filed_at        timestamptz,
	cleaned_at      timestamptz,
	created_at      timestamptz NOT NULL DEFAULT now(),
	updated_at      timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT music_drop_unique UNIQUE (root_id, name),
	CONSTRAINT music_drop_name CHECK (octet_length(name) BETWEEN 1 AND 1024 AND name !~ '/'
		AND name NOT IN ('.', '..')),
	CONSTRAINT music_drop_signature CHECK (signature ~ '^[0-9a-f]{64}$'),
	CONSTRAINT music_drop_state CHECK (state IN ('settling', 'waiting', 'importing', 'filed', 'left')),
	CONSTRAINT music_drop_code CHECK ((state = 'waiting') = (code IS NOT NULL)
		AND (code IS NULL OR code ~ '^[a-z_]{1,40}$')),
	CONSTRAINT music_drop_reason CHECK (reason IS NULL OR char_length(reason) BETWEEN 1 AND 4000),
	CONSTRAINT music_drop_counts CHECK (files >= 0 AND songs BETWEEN 0 AND files AND size >= 0
		AND looks_still >= 0 AND attempts >= 0),
	CONSTRAINT music_drop_candidates CHECK (cardinality(candidates) <= 5
		AND array_position(candidates, NULL) IS NULL),
	CONSTRAINT music_drop_how CHECK ((agreed_how IS NULL) = (agreed_question IS NULL)
		AND (agreed_how IS NULL OR agreed_how IN ('beside', 'own'))
		AND (agreed_question IS NULL OR agreed_question ~ '^[0-9a-f]{32}$')),
	CONSTRAINT music_drop_by CHECK ((answered_by IS NULL OR char_length(answered_by) BETWEEN 1 AND 200)
		AND (agreed_by IS NULL OR char_length(agreed_by) BETWEEN 1 AND 200))
);

CREATE INDEX music_drop_title ON music_drop (title_id) WHERE title_id IS NOT NULL;
CREATE INDEX music_drop_album ON music_drop (album_id) WHERE album_id IS NOT NULL;
CREATE INDEX music_drop_answer ON music_drop (answer_title_id) WHERE answer_title_id IS NOT NULL;
CREATE INDEX music_drop_import ON music_drop (import_id) WHERE import_id IS NOT NULL;
CREATE INDEX music_drop_waiting ON music_drop (root_id) WHERE state = 'waiting';

-- ── Copies a person keeps both of ────────────────────────────────────

CREATE TABLE music_copies_kept (
	album_id bigint      PRIMARY KEY REFERENCES music_album (id) ON DELETE CASCADE,
	copies   text        COLLATE "C" NOT NULL,
	kept_by  text        NOT NULL,
	kept_at  timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT music_copies_kept_copies CHECK (copies ~ '^[0-9a-f]{64}$'),
	CONSTRAINT music_copies_kept_by CHECK (char_length(kept_by) BETWEEN 1 AND 200)
);

-- The history's kinds: those the check has now and those its rows hold,
-- with 'copy_deleted' and 'copies_kept', in one order (the C collation's),
-- so that a kind another migration added before this one stays.  Each
-- quoted literal of the check is a kind, whatever its characters: read
-- whole and written again as it is.
DO $$
DECLARE
	kinds text;
BEGIN
	SELECT string_agg(quote_literal(k), ', ' ORDER BY k COLLATE "C") INTO kinds FROM (
		SELECT replace((regexp_matches(pg_get_constraintdef(c.oid), '''((?:[^'']|'''')*)''', 'g'))[1], '''''', '''')
			AS k
		FROM pg_constraint c WHERE c.conrelid = 'music_event'::regclass AND c.conname = 'music_event_kind'
		UNION SELECT DISTINCT kind FROM music_event
		UNION SELECT 'copy_deleted'
		UNION SELECT 'copies_kept') x;
	ALTER TABLE music_event DROP CONSTRAINT music_event_kind;
	EXECUTE 'ALTER TABLE music_event ADD CONSTRAINT music_event_kind CHECK (kind IN (' || kinds || ')) NOT VALID';
END
$$;
ALTER TABLE music_event VALIDATE CONSTRAINT music_event_kind;
