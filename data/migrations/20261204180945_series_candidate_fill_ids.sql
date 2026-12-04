-- 20261204180945_series_candidate_fill_ids.sql - a stored release says
-- whether its search took it to fill a season (season-pack-fills-holes)
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- A search may take a season pack to fill the episodes of a season that
-- have no file, beside files that all stay.  A person's one click on such a
-- release (Grab, or Grab it anyway when the profile makes it wait) is a fill
-- too: it keeps every file and places files only on the episodes with none.
-- The release said so only in its words until now; it says so here:
--
--   series_candidate.fill_ids  the episodes its search found it to fill,
--     when its search judged it a fill; NULL when it did not.  The one
--     click reads whether it is NULL, and fills what a fill fills when it
--     is made; the releases page compares the list with the season as it is
--     now, and says when the season changed since.  An empty list is a fill
--     whose episodes were not recorded.
--
-- A row from before is NULL, an ordinary release, as its words were, with
-- one exception: a row whose words say it was taken to fill a season (a
-- build of this change before the column, which no release had) is an empty
-- list.  A one click on it keeps every file, as its words said.
--
-- Safe on a live database: the column has no default, so adding it rewrites
-- no row.  The update reads the stored releases once, in this transaction,
-- and writes only those few rows.  The check is added NOT VALID and then
-- validated, which reads the table without blocking writes.

ALTER TABLE series_candidate ADD COLUMN fill_ids bigint[];

UPDATE series_candidate SET fill_ids = '{}' WHERE match_text LIKE '%; it is taken to fill %';

ALTER TABLE series_candidate ADD CONSTRAINT series_candidate_fill_ids
	CHECK (fill_ids IS NULL OR cardinality(fill_ids) <= 2000) NOT VALID;
ALTER TABLE series_candidate VALIDATE CONSTRAINT series_candidate_fill_ids;
