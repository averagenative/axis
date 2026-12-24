-- 20261224121610_conversion_not_smaller.sql - a conversion whose output would
-- not have been smaller than its file: what the worker saw, the memory of it
-- for the profile version, the index the run's rule for files alike reads,
-- and the evidence a file skipped by that rule was skipped on
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (run-projection-orderings-estimates, design.md, "Not smaller".)  A worker
-- reports an encode whose output reached the size of the file (the limit
-- the runner sets) as its own result, not as a failure, and the conversion
-- ends rejected by check 9 ("The saving is worth it") at once, with nothing
-- to check:
--
--  - conversion.not_smaller_read and not_smaller_written: how many bytes of
--    the file the encoder had read when it was stopped, and how many it had
--    written.  Both or neither; set only on such a conversion, which is how
--    a run tells it from one that was smaller, but not by the minimum.
--  - conversion_memory.reason 'not_smaller': the file is not offered again
--    with this profile version (a list, a later run, a standing run's look
--    leave it out with this reason, and gate 13 refuses it); a new version
--    may try it again.
--  - conversion_run_entry_not_smaller: the run entries skipped for it, by
--    their unit, which the step reads every minute to skip the waiting files
--    most like them (axis-conversion-run-step.c, skip_alike()).
--  - conversion_run_entry.alike_of: for a file skipped so, the conversions
--    of the files it was skipped on (at most 20, the newest first), which
--    the run's page of skipped files links to.  Set only by that rule.
--
-- Safe on a live database: the three columns have no default, so adding them
-- rewrites nothing; the new checks scan conversion, conversion_memory and
-- conversion_run_entry once under their ACCESS EXCLUSIVE locks (every row
-- passes: the columns are empty and every reason is one of the two before),
-- a scan of seconds on a library of tens of thousands of conversions and a
-- few runs of its files, written to only by the conversion and run jobs; the
-- partial index is built under a SHARE lock on conversion_run_entry, over no
-- row yet.

ALTER TABLE conversion ADD COLUMN not_smaller_read bigint, ADD COLUMN not_smaller_written bigint;
ALTER TABLE conversion ADD CONSTRAINT conversion_not_smaller CHECK ((not_smaller_read IS NULL) = (not_smaller_written IS NULL)
	AND (not_smaller_read IS NULL OR (not_smaller_read >= 0 AND not_smaller_written > 0
	AND not_smaller_written >= not_smaller_read)));

ALTER TABLE conversion_memory DROP CONSTRAINT conversion_memory_reason;
ALTER TABLE conversion_memory ADD CONSTRAINT conversion_memory_reason CHECK (reason IN ('not_worth_it', 'converted',
	'not_smaller'));

CREATE INDEX conversion_run_entry_not_smaller ON conversion_run_entry (unit_key)
	WHERE state = 'skipped' AND reason_code = 'not_smaller';

ALTER TABLE conversion_run_entry ADD COLUMN alike_of bigint[];
ALTER TABLE conversion_run_entry ADD CONSTRAINT conversion_run_entry_alike_of CHECK (alike_of IS NULL
	OR (cardinality(alike_of) BETWEEN 1 AND 20 AND array_position(alike_of, NULL) IS NULL));
