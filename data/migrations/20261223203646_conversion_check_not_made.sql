-- 20261223203646_conversion_check_not_made.sql - the check result not_made,
-- for quick checks
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-conversion-api, proposal.md, "Quick checks only".)  With the
-- setting convert.quick_checks on, checks 4 to 8 of a conversion are not
-- made, and were recorded as passed, so that such a trial counted as one
-- whose checks all passed.  They are recorded as not_made: a trial with a
-- check not made counts towards proving only while quick checks are on
-- (axis_conversion_passed_trial_sql()), and its pages and the API say that
-- it was quick-checked.  Rows written before as passed are left as they
-- are: which of them were not made cannot be told from the row.
--
-- The constraint is checked again on every row of conversion_check, ten
-- rows for each conversion: under the ACCESS EXCLUSIVE lock a scan of
-- seconds on a library of tens of thousands of conversions, which only
-- the conversion workers write to.  Safe on a live database.

ALTER TABLE conversion_check DROP CONSTRAINT conversion_check_form;
ALTER TABLE conversion_check ADD CONSTRAINT conversion_check_form CHECK (number BETWEEN 1 AND 10
	AND result IN ('passed', 'failed', 'skipped', 'not_made') AND char_length(detail) <= 2000);
