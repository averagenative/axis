-- 0100_disc_equal_dts.sql - a DVD title's frames with the timestamp of the
-- one before, kept with the library file it was imported as
-- (dvd-disc-folders, "Equal timestamps at a join")
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
--   library_file.equal_dts  how many times the decode of check 3 said that a
--     decoded frame has the timestamp of the one before it, for a file the
--     import placed from a DVD title Axis assembled (the count its check 3
--     allowed, from the title's evidence).  NULL for every other file, and
--     for one whose content changed since (a scan that sees another size,
--     time or inode, a conversion that replaced it).  A conversion's check 5
--     allows no such frame, so such a file is not eligible for conversion
--     (the estimator's reason "repeated_timestamps") until Axis can join a
--     title's pieces without them.  The import that links a file at a path
--     sets it, or clears it for a file that is no such title.
--
-- A nullable column without a default: nothing is rewritten (the check
-- reads the table once, under the migration's lock).
--
-- Comes after 0099_built_in_worker.sql of the change built-in-worker.

ALTER TABLE library_file
	ADD COLUMN equal_dts integer,
	ADD CONSTRAINT library_file_equal_dts CHECK (equal_dts IS NULL OR equal_dts > 0);
