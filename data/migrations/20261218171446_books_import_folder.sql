-- 20261218171446_books_import_folder.sql - the import folder of Books: a
-- folder that a person puts book files into, and that Axis files them from
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-books-module, stage 3, design.md section 7, "The import folder".)
-- The owner asked on 2026-12-17 for "an 'import' directory that we can dump
-- folders/files into that will just process them and bring them into axis".
-- This is that folder for Books; Movies and TV get one later, on the same
-- watch (src/import/axis-import-watch.c), in a change of their own.  The rest
-- of stage 3 (identification of the books already in a library folder, a
-- Calibre library) has its own migration, books_identify.
--
--  - library_root.mode: a fourth value, 'import'.  Like an ingest folder, an
--    import folder holds Books and is below its volume's top
--    (library_root_ingest, unchanged); the scanner reads folders of the mode
--    'keep' only, so it never reads an import folder as a library.
--  - book_import_folder: an import folder's settings: where its books are
--    filed (a Books folder Axis keeps itself; none until one is chosen,
--    and nothing is moved meanwhile), the format profile of the books it
--    adds (none: the built-in "Ebook, any format"), whether it adds the books
--    that Books does not have yet, and what the last look found (how many
--    files settle, the other files left, whether a read lease could be asked
--    for, where the next look goes on).
--  - book_import_item: one row for each file that the watch has seen at a
--    path of an import folder (the state table of section 7): its five
--    values (device, inode, size, modification and change time to the
--    nanosecond), its SHA-256 once read, its state, the reason a person is
--    asked, what it says of itself, the book, and while it is moved the
--    run's token, the name it was claimed under in its volume's work area and
--    the names it goes to.  At most one row of a path is open (not done, gone
--    or dismissed; a row held, below, is not open either).  A row that is done,
--    gone or dismissed is removed after import.recycle_retention, never while
--    it names a claimed file.  A claimed file whose first name was taken
--    meanwhile, so that Axis could not name it back, keeps its row in the
--    state 'held' with the name it has in the work area, until it leaves the
--    work area; a new file at its first name is a new row.  A copy verified
--    whole in a Books folder, whose claimed file is gone and whose name could
--    not be given, is held the same way, by its temporary name.  A look that
--    finds more than three new book files groups their rows
--    (notice_group), so that the files of one drop that wait for a person
--    are one notice.
--  - book_file.came: 'import_folder', a file filed from an import folder
--    (the plugins' file.linked follows from the trigger plugin_book_file,
--    which fires for any way but 'import').
--  - book.added_how: 'import_folder', a book that an import folder added.
--
-- On a live database: the migration runs in one transaction.  The changes
-- of the checks of library_root (a few rows), book (one scan) and book_file
-- (one scan) hold an exclusive lock on each from the change to the commit.
-- The new tables' references hold writes to the tables they name (book,
-- book_file, book_profile, import, library_root) until then too.

ALTER TABLE library_root DROP CONSTRAINT library_root_mode;
ALTER TABLE library_root ADD CONSTRAINT library_root_mode CHECK (mode IN ('keep', 'handover', 'import'));

ALTER TABLE book DROP CONSTRAINT book_added_how;
ALTER TABLE book ADD CONSTRAINT book_added_how CHECK (added_how IN ('hand', 'series', 'author', 'request',
	'import_folder')) NOT VALID;
ALTER TABLE book VALIDATE CONSTRAINT book_added_how;

ALTER TABLE book_file DROP CONSTRAINT book_file_form;
ALTER TABLE book_file ADD CONSTRAINT book_file_form CHECK (
	format IN ('epub', 'kepub', 'azw3', 'azw', 'mobi', 'pdf')
	AND came IN ('import', 'identification', 'hand', 'import_folder')
	AND size_bytes >= 0
	AND (sha256 IS NULL OR sha256 ~ '^[0-9a-f]{64}$')
	AND (language IS NULL OR char_length(language) BETWEEN 1 AND 40)
	AND (said_title IS NULL OR char_length(said_title) BETWEEN 1 AND 1000)
	AND (said_authors IS NULL OR char_length(said_authors) BETWEEN 1 AND 2000)
	AND (said_language IS NULL OR char_length(said_language) BETWEEN 1 AND 1000)
	AND (said_isbn IS NULL OR said_isbn ~ '^97[89][0-9]{10}$')
	AND (release_name IS NULL OR char_length(release_name) BETWEEN 1 AND 300)) NOT VALID;
ALTER TABLE book_file VALIDATE CONSTRAINT book_file_form;

CREATE TABLE book_import_folder (
	root_id       bigint      PRIMARY KEY REFERENCES library_root (id) ON DELETE CASCADE,
	dest_root_id  bigint      REFERENCES library_root (id) ON DELETE SET NULL,
	profile_id    bigint      REFERENCES book_profile (id) ON DELETE SET NULL,
	add_books     boolean     NOT NULL DEFAULT true,
	-- What the last look found.
	looked_at     timestamptz,
	look_cursor   text        COLLATE "C" NOT NULL DEFAULT '',
	look_pass     bigint      NOT NULL DEFAULT 0,
	pass_clean    boolean     NOT NULL DEFAULT true,
	lease_ok      boolean,
	settling      integer     NOT NULL DEFAULT 0,
	others        integer     NOT NULL DEFAULT 0,
	look_problem  text,
	updated_at    timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT book_import_folder_form CHECK (
		dest_root_id IS DISTINCT FROM root_id
		AND octet_length(look_cursor) <= 4096
		AND look_pass >= 0 AND settling >= 0 AND others >= 0
		AND (look_problem IS NULL OR char_length(look_problem) <= 1000))
);

CREATE INDEX book_import_folder_dest ON book_import_folder (dest_root_id);
CREATE INDEX book_import_folder_profile ON book_import_folder (profile_id);

CREATE TABLE book_import_item (
	id             bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	root_id        bigint      NOT NULL REFERENCES library_root (id) ON DELETE CASCADE,
	volume_id      bigint      NOT NULL,
	-- Its path within the import folder, in the stored form of
	-- src/library/axis-library-name.h, and what it is by its name.
	path           text        COLLATE "C" NOT NULL,
	kind           text        NOT NULL,
	format         text,
	-- Its five values when last seen, and since when they are the same.
	dev            bigint      NOT NULL DEFAULT 0,
	inode          bigint      NOT NULL DEFAULT 0,
	size_bytes     bigint      NOT NULL DEFAULT 0,
	mtime_ns       bigint      NOT NULL DEFAULT 0,
	ctime_ns       bigint      NOT NULL DEFAULT 0,
	still_since    timestamptz NOT NULL DEFAULT now(),
	looks_still    integer     NOT NULL DEFAULT 1,
	seen_pass      bigint      NOT NULL DEFAULT 0,
	sha256         text,
	state          text        NOT NULL DEFAULT 'settling',
	reason         text,
	reason_text    text,
	-- A file that its checks found cut short: when, so that it is looked at
	-- again after the settle time.
	cut_at         timestamptz,
	-- What it says of itself (axis_book_file_stored()).
	said_title     text,
	said_authors   text,
	said_language  text,
	said_isbn      text,
	-- Its book, and whether this item added it; the works that fit when more
	-- than one did ([{"t": title id, "l": label}]).
	book_id        bigint      REFERENCES book (id) ON DELETE SET NULL,
	added_book     boolean     NOT NULL DEFAULT false,
	candidates     jsonb,
	-- The move: the run's token, the name it was claimed under in the work
	-- area of its volume, its destination (the folder, the folder below it
	-- and the name), the temporary name of a copy to another disk, and the
	-- step reached.
	token          uuid,
	claim_name     text,
	dest_root_id   bigint,
	dest_dir       text        COLLATE "C",
	dest_name      text        COLLATE "C",
	dest_temp      text,
	step           text,
	book_file_id   bigint      REFERENCES book_file (id) ON DELETE SET NULL,
	import_id      bigint      REFERENCES import (id) ON DELETE SET NULL,
	-- Identification again, when the provider did not answer.
	tries          integer     NOT NULL DEFAULT 0,
	next_try_at    timestamptz,
	waiting_since  timestamptz,
	-- The rows of the new book files of one look that found more than three:
	-- the id of the first, the one notice of those that wait for a person.
	notice_group   bigint,
	created_at     timestamptz NOT NULL DEFAULT now(),
	updated_at     timestamptz NOT NULL DEFAULT now(),
	finished_at    timestamptz,

	CONSTRAINT book_import_item_form CHECK (
		kind IN ('book', 'archive', 'link', 'not_file', 'too_deep', 'too_long')
		AND state IN ('settling', 'checking', 'identifying', 'waiting', 'duplicate', 'refused', 'placing', 'held',
			'done', 'dismissed', 'gone')
		AND (format IS NULL OR format IN ('epub', 'kepub', 'azw3', 'azw', 'mobi', 'pdf'))
		AND path <> '' AND octet_length(path) <= 4096 AND path !~ '(^/|/$|//)'
		AND size_bytes >= 0 AND looks_still >= 0 AND tries >= 0
		AND (sha256 IS NULL OR sha256 ~ '^[0-9a-f]{64}$')
		AND (reason IS NULL OR reason ~ '^[a-z_]{1,40}$')
		AND (reason_text IS NULL OR char_length(reason_text) <= 2000)
		AND (said_title IS NULL OR char_length(said_title) BETWEEN 1 AND 1000)
		AND (said_authors IS NULL OR char_length(said_authors) BETWEEN 1 AND 2000)
		AND (said_language IS NULL OR char_length(said_language) BETWEEN 1 AND 1000)
		AND (said_isbn IS NULL OR said_isbn ~ '^97[89][0-9]{10}$')
		AND (candidates IS NULL OR jsonb_typeof(candidates) = 'array')
		AND (claim_name IS NULL OR claim_name ~ '^\.axis-import-[1-9][0-9]{0,18}-[0-9a-f]{32}$')
		AND (dest_dir IS NULL OR (octet_length(dest_dir) <= 4096 AND dest_dir !~ '(^/|/$|//)'))
		AND (dest_name IS NULL OR (dest_name <> '' AND dest_name !~ '/' AND octet_length(dest_name) <= 1024))
		AND (dest_temp IS NULL OR dest_temp ~ '^\.axis-partial-[0-9]{1,20}$')
		AND (step IS NULL OR step IN ('claimed', 'copied', 'published'))
		AND (state <> 'placing' OR (token IS NOT NULL AND sha256 IS NOT NULL))
		-- A claimed file is named only while it is moved, held, or left
		-- behind by a copy to another disk; a held row always names one, or
		-- a copy verified whole at its temporary name in a Books folder (the
		-- claimed file of which is gone, and which could not be named).
		AND (claim_name IS NULL OR state IN ('placing', 'held', 'done'))
		AND (state <> 'held' OR claim_name IS NOT NULL OR dest_temp IS NOT NULL)
		AND (notice_group IS NULL OR notice_group > 0)
		AND ((state IN ('done', 'dismissed', 'gone')) = (finished_at IS NOT NULL)))
);

-- One open row a path; the latest row of a path; what waits; the work area's
-- claimed names; the groups of the notices; and an index for each reference.
CREATE UNIQUE INDEX book_import_item_open ON book_import_item (root_id, path)
	WHERE state NOT IN ('done', 'dismissed', 'gone', 'held');
CREATE INDEX book_import_item_path ON book_import_item (root_id, path, id);
CREATE INDEX book_import_item_state ON book_import_item (state, root_id);
CREATE INDEX book_import_item_claim ON book_import_item (volume_id, claim_name) WHERE claim_name IS NOT NULL;
CREATE INDEX book_import_item_finished ON book_import_item (finished_at) WHERE finished_at IS NOT NULL;
CREATE INDEX book_import_item_book ON book_import_item (book_id) WHERE book_id IS NOT NULL;
CREATE INDEX book_import_item_file ON book_import_item (book_file_id) WHERE book_file_id IS NOT NULL;
CREATE INDEX book_import_item_import ON book_import_item (import_id) WHERE import_id IS NOT NULL;
CREATE INDEX book_import_item_group ON book_import_item (notice_group) WHERE notice_group IS NOT NULL;
