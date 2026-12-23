-- 20261223080124_books_import_cards.sql - what the card of a file of the
-- Books import folder tells besides: how long it is, and what is in it
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-books-module, section 20.)  The owner could not tell from the card of
-- a file that waited which book it was: several novels in one file, under the
-- name of one of them.
--
--  - book_import_item.pages: about how many pages the file has, rounded to
--    two figures, from the sizes that it states (axis_book_file_inside());
--    none when that cannot be told, as for a PDF.
--  - book_import_item.contents: the first twelve top entries of its contents,
--    an array of texts; empty when it has none that Axis reads, and NULL
--    while Axis has not looked, as for each file that waits at the time of
--    this migration.  Such a file is looked at when it is next identified
--    (a person tries its import again, or better rules match it once more).
--  - book_import_item.kind: 'not_book', a .prc file that is no Mobipocket
--    book by its first bytes: passed by, as an archive is.  One that is a
--    book is of the kind 'book' and the format mobi.
--
-- On a live database: one transaction.  The two columns have no default, and
-- rewrite no row; the two checks are added NOT VALID and then validated, one
-- scan of the table each (its rows are the files of the import folders and
-- those of the last days), while its writes wait.

ALTER TABLE book_import_item ADD COLUMN pages integer;
ALTER TABLE book_import_item ADD COLUMN contents jsonb;
ALTER TABLE book_import_item ADD CONSTRAINT book_import_item_inside CHECK (
	(pages IS NULL OR pages BETWEEN 10 AND 20000)
	AND (contents IS NULL OR (jsonb_typeof(contents) = 'array' AND jsonb_array_length(contents) <= 12
		AND octet_length(contents::text) <= 16384))) NOT VALID;
ALTER TABLE book_import_item VALIDATE CONSTRAINT book_import_item_inside;

ALTER TABLE book_import_item DROP CONSTRAINT book_import_item_form;
ALTER TABLE book_import_item ADD CONSTRAINT book_import_item_form CHECK (
	kind IN ('book', 'archive', 'not_book', 'link', 'not_file', 'too_deep', 'too_long')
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
	AND ((state IN ('done', 'dismissed', 'gone')) = (finished_at IS NOT NULL))) NOT VALID;
ALTER TABLE book_import_item VALIDATE CONSTRAINT book_import_item_form;
