-- 20261216194913_books_handover.sql - a Books folder's mode, a book handed
-- to an ingest folder, and the hand-over's place in its import's run
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-books-module, stage 2.)  A Books library folder is either one that
-- Axis keeps (each book filed as Author/Title) or an ingest folder that a
-- library application such as Calibre-Web-Automated watches and empties:
-- the import then writes the checked file into the work area of the
-- folder's volume and renames it into the folder's top in one step
-- (src/import/axis-import-run.c, "Handing a book over";
-- src/modules/books/axis-books-handover.c).
--
--  - library_root.mode: 'keep' (every folder, as before) or 'handover' (an
--    ingest folder).  A column of the folder's own row rather than a table
--    of the module (the plan's book_root): the scanner, the storage pages
--    and the import, which know nothing of books, read it.  Only a Books
--    folder below its volume's top may be an ingest folder, so that the
--    volume's marker, recycle folder and work area are never inside the
--    folder the application watches.
--  - import_handover: where an import's run is in handing its file over
--    (the folder, the download's file it copies (its path in the download
--    and inode), the work file's name and inode in the work area, the name
--    it gets in the folder, its size and SHA-256, and the step), so that a
--    run taken up after a crash finishes the hand-over or removes the work
--    file.  The core's own table; one row an import.
--  - book_handover: one hand-over of a book, which the module watches until
--    the application takes the file (by its name, size and inode): the
--    book, the import, the folder (its id while it is one, and its volume,
--    place and name as they were, so that it can be looked at and taken back
--    whatever becomes of the folder's row), the name written, its format,
--    size, inode and SHA-256, the release, when it was handed over, when
--    Axis looked last and looks next, when it was seen taken, and when and
--    by whom it was taken back.  A book has at most one open (handed or not
--    taken) hand-over.
--  - book_event: the kinds the hand-over writes into a book's history.
--
-- On a live database: the migration runs in one transaction, and a lock a
-- statement takes is held until it commits.  The new column has a constant
-- default, so adding it rewrites nothing; its checks read library_root (a
-- few rows) under an exclusive lock.  The change of book_event's check
-- holds an exclusive lock on book_event (no reads, no writes) from the
-- change to the commit, about the length of one scan of it.  The new
-- tables' references hold writes to the tables they name (import, book,
-- library_root) until then too.

ALTER TABLE library_root ADD COLUMN mode text NOT NULL DEFAULT 'keep';
ALTER TABLE library_root ADD CONSTRAINT library_root_mode CHECK (mode IN ('keep', 'handover'));
ALTER TABLE library_root ADD CONSTRAINT library_root_ingest CHECK (mode = 'keep'
	OR (media_type = 'books' AND rel_path <> ''));

CREATE TABLE import_handover (
	import_id    bigint      PRIMARY KEY REFERENCES import (id) ON DELETE CASCADE,
	root_id      bigint      NOT NULL,
	volume_id    bigint      NOT NULL,
	folder       text        COLLATE "C" NOT NULL,
	source_path  text        COLLATE "C" NOT NULL,
	source_inode bigint      NOT NULL,
	work_name    text        COLLATE "C" NOT NULL,
	work_inode   bigint,
	dest_name    text        COLLATE "C" NOT NULL,
	dest_inode   bigint,
	size_bytes   bigint      NOT NULL,
	sha256       text,
	step         text        NOT NULL,
	updated_at   timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT import_handover_form CHECK (
		step IN ('copying', 'copied', 'removing', 'handed', 'recorded')
		AND work_name ~ '^\.axis-partial-[0-9]{1,20}$'
		AND folder <> '' AND octet_length(folder) <= 1024
		AND octet_length(source_path) <= 4096
		AND char_length(dest_name) BETWEEN 1 AND 1024
		AND size_bytes >= 0
		AND (sha256 IS NULL OR sha256 ~ '^[0-9a-f]{64}$')
		AND (step IN ('copying', 'removing') OR (work_inode IS NOT NULL AND sha256 IS NOT NULL))
		AND (step NOT IN ('handed', 'recorded') OR dest_inode IS NOT NULL))
);

CREATE TABLE book_handover (
	id           bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	book_id      bigint      NOT NULL REFERENCES book (id) ON DELETE CASCADE,
	import_id    bigint      REFERENCES import (id) ON DELETE SET NULL,
	root_id      bigint      REFERENCES library_root (id) ON DELETE SET NULL,
	volume_id    bigint      NOT NULL,
	folder       text        COLLATE "C" NOT NULL,
	folder_name  text        NOT NULL,
	name         text        COLLATE "C" NOT NULL,
	format       text        NOT NULL,
	size_bytes   bigint      NOT NULL,
	inode        bigint      NOT NULL,
	sha256       text        NOT NULL,
	release_name text,
	state        text        NOT NULL DEFAULT 'handed',
	handed_at    timestamptz NOT NULL DEFAULT now(),
	looked_at    timestamptz,
	next_look_at timestamptz NOT NULL DEFAULT now() + interval '1 minute',
	taken_at     timestamptz,
	back_at      timestamptz,
	back_by      text,

	CONSTRAINT book_handover_import UNIQUE (import_id),
	CONSTRAINT book_handover_form CHECK (
		state IN ('handed', 'not_taken', 'taken', 'taken_back')
		AND format IN ('epub', 'kepub', 'azw3', 'azw', 'mobi', 'pdf')
		AND folder <> '' AND octet_length(folder) <= 1024
		AND char_length(folder_name) BETWEEN 1 AND 64
		AND char_length(name) BETWEEN 1 AND 1024
		AND size_bytes >= 0
		AND sha256 ~ '^[0-9a-f]{64}$'
		AND (release_name IS NULL OR char_length(release_name) BETWEEN 1 AND 300)
		AND (state = 'taken') = (taken_at IS NOT NULL)
		AND (state = 'taken_back') = (back_at IS NOT NULL)
		AND (back_by IS NULL OR char_length(back_by) BETWEEN 1 AND 200))
);

CREATE INDEX book_handover_book ON book_handover (book_id);
CREATE INDEX book_handover_root ON book_handover (root_id) WHERE root_id IS NOT NULL;
-- The watch's turn: the open hand-overs, the next due first.
CREATE INDEX book_handover_due ON book_handover (next_look_at) WHERE state IN ('handed', 'not_taken');
-- A book has one open hand-over at most.
CREATE UNIQUE INDEX book_handover_one_open ON book_handover (book_id) WHERE state IN ('handed', 'not_taken');

ALTER TABLE book_event DROP CONSTRAINT book_event_kind;
ALTER TABLE book_event ADD CONSTRAINT book_event_kind CHECK (kind IN ('added', 'removed', 'changed', 'searched',
	'skipped', 'grabbed', 'not_sent', 'failed', 'blocklisted', 'unblocked', 'removal', 'completed', 'abandoned',
	'attention', 'imported', 'import_blocked', 'import_waiting', 'import_action', 'upgraded', 'hand_link',
	'handed_over', 'handover_taken', 'handover_not_taken', 'taken_back')) NOT VALID;
ALTER TABLE book_event VALIDATE CONSTRAINT book_event_kind;
