-- 20261229190256_books_cover_ask.sql - what was asked for the cover of a book whose record has none
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- A book that Axis holds or looks for and whose record has no cover is
-- looked up at Open Library by its ISBNs, a few of them, by the job
-- books.covers.  A row says what was asked for one work, so that neither the
-- next run nor a restart asks the same again: asked are the ISBNs of the
-- round that were answered without a cover, failures how many times in a row
-- the provider did not answer, and next_at when the work may be asked for
-- again.  A work never asked for has no row, and a work's row goes when its
-- cover comes.
--
-- Safe on a live database: a new table, and nothing is written.
CREATE TABLE book_cover_ask (
	title_id bigint      PRIMARY KEY REFERENCES meta_title (id) ON DELETE CASCADE,
	asked    text[]      NOT NULL DEFAULT '{}',
	failures integer     NOT NULL DEFAULT 0,
	next_at  timestamptz NOT NULL,

	CONSTRAINT book_cover_ask_asked CHECK (cardinality(asked) <= 10),
	CONSTRAINT book_cover_ask_failures CHECK (failures BETWEEN 0 AND 1000)
);
