-- 20261216014351_books_search_pages.sql - every page of a search of books,
-- and how many results the provider counts
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-books-module, stage 1a, found in first use.)  The Add a book page
-- showed the first 20 results of a search and no more.  It now pages to the
-- end of what the provider has, and says how many results the provider
-- counts:
--
--  - meta_search.lookup takes "search2" to "search100": page n of a search
--    is kept as a lookup of its own, as the second page of a film's search
--    has been since 0052 ("search" stays the first page).  Only books are
--    asked past their second page (axis-meta.c).
--  - meta_search.total: how many results the provider counts for the whole
--    search, every page; NULL when it does not say (every lookup but a
--    search of books).
--  - meta_search.more: the provider has a page after this one.
--
-- The searches of books kept before this are deleted: they have no count and
-- no "more", so their first page would offer no page after it until they
-- went stale.  They are a cache: the next search asks again.
--
-- Safe on a live database: two columns without a volatile default (the
-- boolean's constant default is kept in the catalogue, no rewrite), checks
-- added NOT VALID and then validated (a read of the table under a lock that
-- lets reads and writes go on), and a delete of the books' searches, which
-- are few: the Books module is new.

ALTER TABLE meta_search ADD COLUMN total integer;
ALTER TABLE meta_search ADD COLUMN more boolean NOT NULL DEFAULT false;

ALTER TABLE meta_search DROP CONSTRAINT meta_search_lookup;
ALTER TABLE meta_search ADD CONSTRAINT meta_search_lookup CHECK (lookup IN ('search', 'find', 'title')
	OR lookup ~ '^search([2-9]|[1-9][0-9]|100)$') NOT VALID;
ALTER TABLE meta_search VALIDATE CONSTRAINT meta_search_lookup;

ALTER TABLE meta_search ADD CONSTRAINT meta_search_total CHECK (total IS NULL
	OR total BETWEEN 0 AND 1000000000) NOT VALID;
ALTER TABLE meta_search VALIDATE CONSTRAINT meta_search_total;

DELETE FROM meta_search WHERE kind = 'book' AND lookup LIKE 'search%';
