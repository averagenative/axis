-- 0094_import_replaces.sql - an import records, when it decides, which files
-- of the library it replaces (hunt-disk-safety, finding 2)
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- A run taken up again after an import's file was placed (the film given its
-- name, an episode's file published or linked) retired every file linked to
-- the title by then, as it read them anew: a file a person linked since, one
-- a migration brought over or a scan identified, was retired with no decision
-- about it, past "kept by hand", "never" and the ticks.  The import now
-- records, on the row of the file that replaces them, the library files its
-- decision replaces, before that file is placed:
--
--   replaces   the ids of the library files the decision replaces (empty:
--              none); NULL: not recorded (a row written before this
--              migration, or a file not placed yet)
--
-- A run taken up again retires only those, and only while each is still the
-- title's and not kept by hand without a tick; a file linked since stays.  A
-- row with NULL, decided before this migration, retires nothing when its import
-- is taken up again, and the import says that a duplicate may remain (the
-- Duplicates page lists it).
--
-- Safe on a live database: import_file holds a row for each file of each
-- import; the new column is nullable with no default (no rewrite), and the
-- new check is added NOT VALID and validated over it (every row is NULL).  An
-- older daemon neither reads nor writes the column.

ALTER TABLE import_file
	ADD COLUMN replaces bigint[],
	ADD CONSTRAINT import_file_replaces CHECK (replaces IS NULL OR cardinality(replaces) <= 1000) NOT VALID;

ALTER TABLE import_file VALIDATE CONSTRAINT import_file_replaces;
