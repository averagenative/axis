-- 0099_built_in_worker.sql - this server's own worker, which axisd starts
-- and watches itself (built-in-worker)
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- One row of worker may be the built-in one: axisd makes it at start when
-- there is none (named this-server, or this-server-N when a person took
-- that name), with a token hash of random bytes nobody knows; the token its
-- child uses is made at each start and kept in memory only.  It is never
-- revoked.  A column with a constant default and a partial unique index on
-- a table of a few rows: nothing is rewritten.
--
-- Comes after 0098_worker_sandbox.sql of the change sandbox-helper-programs.

ALTER TABLE worker
	ADD COLUMN built_in boolean NOT NULL DEFAULT false,
	ADD CONSTRAINT worker_built_in_not_revoked
		CHECK (NOT built_in OR revoked_at IS NULL);

CREATE UNIQUE INDEX worker_one_built_in ON worker (built_in) WHERE built_in;
