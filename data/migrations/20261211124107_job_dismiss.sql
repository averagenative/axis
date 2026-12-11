-- 20261211124107_job_dismiss.sql - a person dismisses a failed or cancelled
-- job (job-dismiss)
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- job.dismissed_at, job.dismissed_by: when an administrator dismissed the
-- job on the Jobs page, and who (the account's name).  A dismissed job is
-- not listed under the state filters Failed and Cancelled, nor counted by
-- the notice about failed jobs; the filter Dismissed lists it.  Its state
-- does not change, and it is kept and removed as before.  Both are set
-- together (job_dismissed_complete), and only on a job that is failed or
-- cancelled (job_dismissed_if_ended): a person's retry, the one way out of
-- those states (axis_job_retry()), clears both in the statement that queues
-- the job again.  Every job before this migration has neither.
--
-- job_dismissed_idx: the dismissed jobs, in the order of job_list_idx
-- (0081_scale_lists.sql), so that the filter Dismissed finds its page
-- without stepping over every failed and cancelled job that is not
-- dismissed.  It holds no row until a person dismisses one.
--
-- Safe on a live database: the columns have no default (no rewrite); each
-- constraint is checked by one read of the job table, and the index is
-- built by another, under a lock that blocks writes to the table (reads go
-- on) until the migration commits: a few seconds at two million jobs.  The
-- daemon runs migrations before it starts anything that writes.

ALTER TABLE job
	ADD COLUMN dismissed_at timestamptz,
	ADD COLUMN dismissed_by text,
	ADD CONSTRAINT job_dismissed_complete CHECK ((dismissed_at IS NULL) = (dismissed_by IS NULL)),
	ADD CONSTRAINT job_dismissed_if_ended CHECK (dismissed_at IS NULL OR state IN ('failed', 'cancelled'));

CREATE INDEX job_dismissed_idx ON job (kind, queue, state, id) WHERE dismissed_at IS NOT NULL;
