-- 20261219052349_books_identify.sql - the books already on disk: the files of
-- a Books folder that Axis keeps, identified; a Calibre library, read and
-- never written; and the ingest folder's Calibre library
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-books-module, stage 3, design.md section 7, tasks 5.1 to 5.3.)  The
-- import folder came first, in books_import_folder; this is the rest of
-- stage 3.
--
--  - library_root.mode: a fourth value, 'calibre', the fourth kind of Books
--    folder, "A Calibre library that Axis only reads".  Like an ingest folder
--    and an import folder it holds Books, and the scanner, which reads folders
--    of the mode 'keep' only, never reads it as a library; unlike them it may
--    be the top of its volume (library_root_ingest), since Axis writes
--    nothing in it and a library is often mounted read-only on its own.
--  - book_file.identity_id: the unit of identification (library_identity) a
--    file linked by identification ('identification' of book_file.came) came
--    from; the row goes with the unit, as movie_file's does.
--  - book_disk_file: what a book file in a Books folder that Axis keeps says
--    of itself, read once for each of its sizes and names (identification
--    reads it again when its scope changes): its format, whether it could be
--    read and why not, its title, authors, language and first ISBN, and the
--    keys Duplicates compares (its title folded without a subtitle and
--    without a leading article, its subtitle folded, its first author folded
--    in the order "First Last").
--  - book_calibre_library: one row for each Calibre library: when it was
--    read, when a person asked for a read, what the last read found, where a
--    read that goes on over several runs is, and the folders it could not
--    read or was cut at (a read that missed any removes nothing).
--  - book_calibre_book: one row for each book folder of a Calibre library
--    (`Author/Title (id)`): what its metadata.opf (or, without one, its book
--    file) says, its book files, when it last gained a book file, and the
--    work it was matched to and how (a person's choice among them); a match
--    is kept while the folder, read again, is matched again.
--  - book_ingest_calibre: the Calibre library that an ingest folder's
--    application fills, so that a hand-over is confirmed and a book already
--    there is not handed over.
--  - book_handover.found_at: when a read of the ingest folder's Calibre
--    library found the book a hand-over gave it (confirmed: imported).
--  - book_event.kind: 'identified' (a file on disk linked to the book),
--    'unlinked' (that link undone), 'in_calibre' (found in a Calibre
--    library) and 'handover_imported' (a hand-over confirmed).
--
-- On a live database: the migration runs in one transaction.  The changes
-- of the checks of library_root (a few rows) and book_event (one scan) hold
-- an exclusive lock on each from the change to the commit.  The new
-- column of book_file is null and its check is validated by one scan.

ALTER TABLE library_root DROP CONSTRAINT library_root_mode;
ALTER TABLE library_root ADD CONSTRAINT library_root_mode CHECK (mode IN ('keep', 'handover', 'import', 'calibre'));
ALTER TABLE library_root DROP CONSTRAINT library_root_ingest;
ALTER TABLE library_root ADD CONSTRAINT library_root_ingest CHECK (mode = 'keep'
	OR (media_type = 'books' AND (rel_path <> '' OR mode = 'calibre')));

ALTER TABLE book_file ADD COLUMN identity_id bigint REFERENCES library_identity (id) ON DELETE CASCADE;
ALTER TABLE book_file ADD CONSTRAINT book_file_identity CHECK (identity_id IS NULL OR came = 'identification')
	NOT VALID;
ALTER TABLE book_file VALIDATE CONSTRAINT book_file_identity;
CREATE INDEX book_file_identity_idx ON book_file (identity_id) WHERE identity_id IS NOT NULL;

ALTER TABLE book_handover ADD COLUMN found_at timestamptz;

ALTER TABLE book_event DROP CONSTRAINT book_event_kind;
ALTER TABLE book_event ADD CONSTRAINT book_event_kind CHECK (kind IN ('added', 'removed', 'changed', 'searched',
	'skipped', 'grabbed', 'not_sent', 'failed', 'blocklisted', 'unblocked', 'removal', 'completed', 'abandoned',
	'attention', 'imported', 'import_blocked', 'import_waiting', 'import_action', 'upgraded', 'hand_link',
	'handed_over', 'handover_taken', 'handover_not_taken', 'taken_back', 'converted', 'convert_failed',
	'identified', 'unlinked', 'in_calibre', 'handover_imported')) NOT VALID;
ALTER TABLE book_event VALIDATE CONSTRAINT book_event_kind;

-- What a book file of a Books folder that Axis keeps says of itself.
CREATE TABLE book_disk_file (
	file_id       bigint      PRIMARY KEY REFERENCES library_file (id) ON DELETE CASCADE,
	format        text        NOT NULL,
	size_bytes    bigint      NOT NULL,
	state         text        NOT NULL,
	problem       text,
	said_title    text,
	said_authors  text,
	said_language text,
	said_isbn     text,
	title_key     text,
	subtitle_key  text,
	author_key    text,
	read_at       timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT book_disk_file_form CHECK (
		format IN ('epub', 'kepub', 'azw3', 'azw', 'mobi', 'pdf')
		AND state IN ('ok', 'locked', 'not_format', 'unreadable')
		AND size_bytes >= 0
		AND (problem IS NULL OR char_length(problem) BETWEEN 1 AND 1000)
		AND (said_title IS NULL OR char_length(said_title) BETWEEN 1 AND 1000)
		AND (said_authors IS NULL OR char_length(said_authors) BETWEEN 1 AND 2000)
		AND (said_language IS NULL OR char_length(said_language) BETWEEN 1 AND 1000)
		AND (said_isbn IS NULL OR said_isbn ~ '^97[89][0-9]{10}$')
		AND (title_key IS NULL OR char_length(title_key) BETWEEN 1 AND 1000)
		AND (subtitle_key IS NULL OR (title_key IS NOT NULL AND char_length(subtitle_key) BETWEEN 1 AND 1000))
		AND (author_key IS NULL OR char_length(author_key) BETWEEN 1 AND 1000))
);

CREATE INDEX book_disk_file_isbn ON book_disk_file (said_isbn) WHERE said_isbn IS NOT NULL;
CREATE INDEX book_disk_file_key ON book_disk_file (title_key, author_key) WHERE title_key IS NOT NULL;

-- A Calibre library: what its reads found.
CREATE TABLE book_calibre_library (
	root_id      bigint      PRIMARY KEY REFERENCES library_root (id) ON DELETE CASCADE,
	read_at      timestamptz,
	read_text    text,
	asked_at     timestamptz,
	asked_by     text,
	books        integer     NOT NULL DEFAULT 0,
	matched      integer     NOT NULL DEFAULT 0,
	pending      integer     NOT NULL DEFAULT 0,
	retry_at     timestamptz,
	problem      text,
	-- A read that did not finish in one run: when it began (a book folder
	-- it did not see since is gone) and the last author folder it read (the
	-- stored form of library_file.rel_path).
	started_at   timestamptz,
	cursor       text        COLLATE "C",
	-- What this read could not see: the folders it could not open or list
	-- (the first of them, with why), and the first folder that held more
	-- entries than a read reads of one (10,000).  A read that missed any, or
	-- was cut, removes no book folder from the list.
	missed       integer     NOT NULL DEFAULT 0,
	missed_text  text,
	cut_text     text,

	CONSTRAINT book_calibre_library_form CHECK (
		books >= 0 AND matched >= 0 AND pending >= 0
		AND (cursor IS NULL OR (started_at IS NOT NULL AND cursor <> '' AND octet_length(cursor) <= 1024))
		AND (read_text IS NULL OR char_length(read_text) BETWEEN 1 AND 1000)
		AND (asked_by IS NULL OR char_length(asked_by) BETWEEN 1 AND 200)
		AND (problem IS NULL OR char_length(problem) BETWEEN 1 AND 1000)
		AND missed >= 0 AND (missed_text IS NULL OR char_length(missed_text) BETWEEN 1 AND 1000)
		AND (cut_text IS NULL OR char_length(cut_text) BETWEEN 1 AND 1000))
);

-- A book folder of a Calibre library, as its last read found it.
CREATE TABLE book_calibre_book (
	id            bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	root_id       bigint      NOT NULL REFERENCES library_root (id) ON DELETE CASCADE,
	-- Its path within the library, in the stored form of library_file.rel_path.
	path          text        COLLATE "C" NOT NULL,
	calibre_id    integer,
	from_opf      boolean     NOT NULL,
	state         text        NOT NULL,
	problem       text,
	said_title    text,
	said_authors  text,
	said_language text,
	said_isbn     text,
	isbns         text[]      NOT NULL DEFAULT '{}',
	identifiers   jsonb       NOT NULL DEFAULT '{}',
	files         jsonb       NOT NULL DEFAULT '[]',
	title_key     text,
	subtitle_key  text,
	author_key    text,
	fingerprint   text        NOT NULL,
	-- The newest modification time of the book files it gained when it was
	-- first read or last gained one: a hand-over is confirmed only by a book
	-- folder that appeared or gained a file after it was handed over.
	grown_at      timestamptz,
	title_id      bigint      REFERENCES meta_title (id) ON DELETE SET NULL,
	matched_how   text,
	match_state   text        NOT NULL DEFAULT 'pending',
	match_text    text,
	-- Read again since its match: matched again, the match kept meanwhile.
	rematch       boolean     NOT NULL DEFAULT false,
	retry_at      timestamptz,
	tries         smallint    NOT NULL DEFAULT 0,
	seen_at       timestamptz NOT NULL DEFAULT now(),
	read_at       timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT book_calibre_book_form CHECK (
		path <> '' AND octet_length(path) <= 2048 AND path !~ '(^/|/$|//)'
		AND (calibre_id IS NULL OR calibre_id > 0)
		AND state IN ('ok', 'locked', 'not_format', 'unreadable', 'no_book')
		AND (problem IS NULL OR char_length(problem) BETWEEN 1 AND 1000)
		AND (said_title IS NULL OR char_length(said_title) BETWEEN 1 AND 1000)
		AND (said_authors IS NULL OR char_length(said_authors) BETWEEN 1 AND 2000)
		AND (said_language IS NULL OR char_length(said_language) BETWEEN 1 AND 1000)
		AND (said_isbn IS NULL OR said_isbn ~ '^97[89][0-9]{10}$')
		AND cardinality(isbns) <= 20
		AND jsonb_typeof(identifiers) = 'object' AND jsonb_typeof(files) = 'array'
		AND (title_key IS NULL OR char_length(title_key) BETWEEN 1 AND 1000)
		AND (subtitle_key IS NULL OR (title_key IS NOT NULL AND char_length(subtitle_key) BETWEEN 1 AND 1000))
		AND (author_key IS NULL OR char_length(author_key) BETWEEN 1 AND 1000)
		AND fingerprint ~ '^[0-9a-f]{32}$'
		AND match_state IN ('pending', 'matched', 'none', 'unsure', 'waiting')
		AND (matched_how IS NULL OR matched_how IN ('isbn', 'identifier', 'title', 'person'))
		-- (A matched work that the store let go is null: the next read
		-- matches the book again.)
		AND (title_id IS NULL OR match_state = 'matched')
		AND ((match_state = 'matched') = (matched_how IS NOT NULL))
		AND (NOT rematch OR (match_state = 'matched' AND matched_how <> 'person'))
		AND (match_text IS NULL OR char_length(match_text) BETWEEN 1 AND 1000)
		AND tries >= 0)
);

CREATE UNIQUE INDEX book_calibre_book_path ON book_calibre_book (root_id, path);
CREATE INDEX book_calibre_book_title ON book_calibre_book (title_id) WHERE title_id IS NOT NULL;
CREATE INDEX book_calibre_book_pending ON book_calibre_book (root_id, retry_at)
	WHERE match_state IN ('pending', 'waiting') OR rematch;
CREATE INDEX book_calibre_book_isbn ON book_calibre_book (said_isbn) WHERE said_isbn IS NOT NULL;
CREATE INDEX book_calibre_book_key ON book_calibre_book (title_key, author_key) WHERE title_key IS NOT NULL;

-- The Calibre library that an ingest folder's application fills.
CREATE TABLE book_ingest_calibre (
	ingest_root_id  bigint      PRIMARY KEY REFERENCES library_root (id) ON DELETE CASCADE,
	calibre_root_id bigint      NOT NULL REFERENCES library_root (id) ON DELETE CASCADE,
	set_by          text,
	set_at          timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT book_ingest_calibre_form CHECK (ingest_root_id <> calibre_root_id
		AND (set_by IS NULL OR char_length(set_by) BETWEEN 1 AND 200))
);

CREATE INDEX book_ingest_calibre_library ON book_ingest_calibre (calibre_root_id);
