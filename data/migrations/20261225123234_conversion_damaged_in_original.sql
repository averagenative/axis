-- 20261225123234_conversion_damaged_in_original.sql - the note of a conversion
-- whose copied track is damaged in the original too
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (convert-source-already-damaged.)  Check 5 ("The converted file decodes
-- whole") passes a converted file whose only fault is in a track the
-- conversion copied, when the same track of the original fails the same way
-- and the copied track is the original's bit for bit.  The conversion then
-- goes on like any other, and keeps what was found:
--
--  - conversion.damaged_in_original: the note of those tracks ("Sound track
--    2 (E-AC-3) has the same decode errors in the original; it was copied
--    unchanged."), set when every check passed with it, cleared with that
--    pass.  The conversion's page shows it, and a conversion run settles the
--    file done with the reason code damaged_in_original and this text, so
--    that the run's page lists the files converted so.  NULL for every other
--    conversion.
--
-- Safe on a live database: the column has no default, so adding it rewrites
-- nothing; the check scans conversion once under its ACCESS EXCLUSIVE lock
-- (every row passes: the column is empty), a scan of seconds on a library of
-- tens of thousands of conversions, written to only by the conversion jobs.

ALTER TABLE conversion ADD COLUMN damaged_in_original text;
ALTER TABLE conversion ADD CONSTRAINT conversion_damaged_in_original CHECK (damaged_in_original IS NULL
	OR char_length(damaged_in_original) BETWEEN 1 AND 2000);
