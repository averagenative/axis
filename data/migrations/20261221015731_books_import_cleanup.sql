-- 20261221015731_books_import_cleanup.sql - the import folder of Books cleans
-- up after filing: second copies, what is left of a filed book, and folders
-- left empty go to the recycle folder of the disk
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-books-module, stage 3, design.md section 7, "The import folder".)
-- The owner asked on 2026-12-20: "Clean up the files when we import them"
-- and "I don't want to just leave hanging files in the import".  Until now
-- Axis removed nothing in an import folder (question E6).  Now, with the
-- folder's setting "Clean up after filing", which is on unless a person
-- turns it off:
--
--  - book_import_folder.cleanup: the setting, on for the import folders
--    there are already and for new ones.
--  - book_import_item.tidy: a file filed, or removed, whose folder Axis
--    still has to look at for what is left of the book (covers, .opf and
--    other small files, and folders left empty).  Set with the record of the
--    file; cleared once its folder is seen to, or after a day.
--  - book_import_item.copy_judged: a second copy judged by the rules of this
--    change while the folder's clean-up was on.  A row judged before (every
--    row of this migration, and one judged while the setting was off) is
--    identified again before its file is moved to the recycle folder.
--  - book_import_removal: each file that Axis moved out of an import folder
--    into the recycle folder of its disk: a second copy of a book that has a
--    file, a small file left beside a filed book (a companion), or a file a
--    person deleted on the Import folder page.  Each has its row of
--    import_recycle (written 'moving' before the move, and 'kept' with its
--    place in the recycle folder and when the hourly import.cleanup deletes
--    it after), so that a stop between the move and its record is finished
--    or forgotten by where the file's inode is on the next run, as a
--    duplicate removed by hand is.  An item removed is 'gone' with the
--    reason 'second_copy' or 'deleted'.
--  - book_event.kind: 'copy_removed', the history of a book whose second
--    copy was removed.
--
-- An import folder is not removed, and keeps its kind, while a removal of
-- it is under way (its import_recycle row 'moving'): its book_import_removal
-- rows go with the folder, and the record of the file in the recycle folder
-- would be lost (axis-library-root.c).
--
-- On a live database: the migration runs in one transaction.  The three
-- columns with a constant default change no row; the check of book_event
-- holds an exclusive lock on it for one scan.  The new table is empty, and
-- its references hold writes to library_root, book_import_item and
-- import_recycle until the commit.

ALTER TABLE book_import_folder ADD COLUMN cleanup boolean NOT NULL DEFAULT true;

ALTER TABLE book_import_item ADD COLUMN tidy boolean NOT NULL DEFAULT false;
ALTER TABLE book_import_item ADD COLUMN copy_judged boolean NOT NULL DEFAULT false;
CREATE INDEX book_import_item_tidy ON book_import_item (root_id) WHERE tidy;

CREATE TABLE book_import_removal (
	id          bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	root_id     bigint      NOT NULL REFERENCES library_root (id) ON DELETE CASCADE,
	item_id     bigint      REFERENCES book_import_item (id) ON DELETE SET NULL,
	recycle_id  bigint      NOT NULL REFERENCES import_recycle (id) ON DELETE CASCADE,
	-- second_copy, companion or person; its path within the import folder
	-- (the stored form); who deleted it, for a person's.
	kind        text        NOT NULL,
	path        text        COLLATE "C" NOT NULL,
	by_user     text,
	created_at  timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT book_import_removal_form CHECK (
		kind IN ('second_copy', 'companion', 'person')
		AND path <> '' AND octet_length(path) <= 4096 AND path !~ '(^/|/$|//)'
		AND (by_user IS NULL OR char_length(by_user) BETWEEN 1 AND 200)
		AND (kind = 'person' OR by_user IS NULL))
);

CREATE INDEX book_import_removal_root ON book_import_removal (root_id);
CREATE INDEX book_import_removal_item ON book_import_removal (item_id);
CREATE UNIQUE INDEX book_import_removal_recycle ON book_import_removal (recycle_id);

ALTER TABLE book_event DROP CONSTRAINT book_event_kind;
ALTER TABLE book_event ADD CONSTRAINT book_event_kind CHECK (kind IN ('added', 'removed', 'changed', 'searched',
	'skipped', 'grabbed', 'not_sent', 'failed', 'blocklisted', 'unblocked', 'removal', 'completed', 'abandoned',
	'attention', 'imported', 'import_blocked', 'import_waiting', 'import_action', 'upgraded', 'hand_link',
	'handed_over', 'handover_taken', 'handover_not_taken', 'taken_back', 'converted', 'convert_failed',
	'identified', 'unlinked', 'in_calibre', 'handover_imported', 'copy_removed')) NOT VALID;
ALTER TABLE book_event VALIDATE CONSTRAINT book_event_kind;
