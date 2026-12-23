-- 20261223024431_books_force_import.sql - a person's Force import: which
-- files of a book a file of the Books import folder is filed in place of
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-books-module, stage 3, design.md section 7, "Force import".)
-- Axis never replaces a book's file by itself.  A second copy of a book that
-- has a file, of a better format or not, waits on the Import folder page,
-- and a person can have Axis file it in place of the book's files there:
-- for that one file, and for the files that the page showed.
--
--  - book_import_replace: the person's word, one row for each file of the
--    book that is replaced: the library's file (no reference: its row goes
--    with the file), where it is, its format, and its inode, size and times
--    as the page showed them.  Its state: 'asked' until Axis has dealt with
--    the file, then 'recycled' (in the recycle folder of its disk, which
--    recycle_id's row says where) or 'left' (it stays where it is, and note
--    says why: it changed, or it was gone).  recycle_id is set, and
--    committed, before the file is moved or given a second name there, so
--    that a stop between any two steps is finished or undone by the next run.
--    The rows go with the item.
--  - The trigger book_import_item_word: the word is the item's only while the
--    item is on its way to its place.  An item that stops for a person, is
--    dismissed, settles again, goes or is held, or whose book becomes another
--    one, has none any more, whatever statement did it.
--
-- On a live database: one transaction.  The table is new and empty; its
-- references hold writes to book_import_item and import_recycle until the
-- commit, and the trigger holds writes to book_import_item, each for an
-- instant.

CREATE TABLE book_import_replace (
	id          bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	item_id     bigint      NOT NULL REFERENCES book_import_item (id) ON DELETE CASCADE,
	-- The library_file, the library folder and the disk it is in, and its
	-- path within the folder (the stored form).
	file_id     bigint      NOT NULL,
	root_id     bigint      NOT NULL,
	volume_id   bigint      NOT NULL,
	rel_path    text        COLLATE "C" NOT NULL,
	format      text        NOT NULL,
	-- As the page showed it.
	inode       bigint      NOT NULL,
	size_bytes  bigint      NOT NULL,
	mtime_ns    bigint      NOT NULL,
	ctime_ns    bigint      NOT NULL,
	by_user     text        NOT NULL,
	state       text        NOT NULL DEFAULT 'asked',
	recycle_id  bigint      REFERENCES import_recycle (id) ON DELETE SET NULL,
	note        text,
	created_at  timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT book_import_replace_once UNIQUE (item_id, file_id),
	CONSTRAINT book_import_replace_form CHECK (
		state IN ('asked', 'recycled', 'left')
		AND format IN ('epub', 'kepub', 'azw3', 'azw', 'mobi', 'pdf')
		AND rel_path <> '' AND octet_length(rel_path) <= 16384 AND rel_path !~ '(^/|/$|//)'
		AND inode > 0 AND size_bytes >= 0
		AND char_length(by_user) BETWEEN 1 AND 200
		AND (note IS NULL OR char_length(note) BETWEEN 1 AND 1000))
);

CREATE INDEX book_import_replace_recycle ON book_import_replace (recycle_id) WHERE recycle_id IS NOT NULL;
-- What Axis has still to deal with.
CREATE INDEX book_import_replace_asked ON book_import_replace (item_id) WHERE state = 'asked';

CREATE FUNCTION book_import_item_word() RETURNS trigger
	LANGUAGE plpgsql AS $$
BEGIN
	DELETE FROM book_import_replace WHERE item_id = NEW.id AND state = 'asked';
	RETURN NULL;
END $$;

CREATE TRIGGER book_import_item_word AFTER UPDATE OF state, book_id ON book_import_item
	FOR EACH ROW WHEN (NEW.state NOT IN ('identifying', 'placing', 'done')
		OR NEW.book_id IS DISTINCT FROM OLD.book_id)
	EXECUTE FUNCTION book_import_item_word();
