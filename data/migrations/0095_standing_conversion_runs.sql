-- 0095_standing_conversion_runs.sql - conversion runs that stand: a run
-- that does not end when its list is done, and takes the files that arrive
-- in its scope afterwards (standing-conversion-runs)
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
--   conversion_run.standing
--                    chosen when the run is planned, with a proven profile
--                    version: the run takes the files that arrive in its
--                    scope after its list was made, and a run that is done
--                    with its list is idle, not finished.  Switched off by a
--                    person, it ends when its list is done.  Never switched
--                    on afterwards.  A standing run replaces originals once
--                    it is started (conversion_run_standing below).
--   standing_media   the kinds of library folder its scope reaches
--                    ('movies', 'tv', 'other'), set when it is planned
--                    standing: a live standing run claims each, and at most
--                    one live standing run claims a kind (the three unique
--                    indexes below), so that two standing runs never both
--                    take a file.  Kept when standing is switched off or the
--                    run ends (the indexes then pass it by).
--   standing_off_by, standing_off_at
--                    who switched standing off, and when; NULL when it was
--                    not.
--   standing_after   every library file whose id is at most this was looked
--                    at by the run (in its list, left out, or out of its
--                    scope then): the next look reads only the files after
--                    it.  It is held below a file that waits (to settle, see
--                    design.md), and never passes a file younger than an
--                    hour, so that a file whose transaction commits late is
--                    not passed by.
--   looked_at, looked_added, looked_quiet, looked_held, quiet_until
--                    the last look for new files: when, how many files it
--                    added, how many wait for their quiet period after they
--                    were linked, how many wait for something else (an
--                    import or a step by hand still open, a file it replaced
--                    still in the recycle folder, its probe, identification,
--                    another conversion of it), and when the first of those
--                    in their quiet period may be taken.
--   state 'idle'     a standing run with nothing to convert: it asks for
--                    nothing, and goes back to running when files are added
--                    to its list and no other run is running.
--   conversion_run_entry.added_at
--                    when a standing run added the file to its list after
--                    the list was made; NULL for every other entry.
--
-- Safe on a live database with runs in progress: conversion_run gains
-- columns with constant defaults or none (no rewrite) and checks over its few
-- rows; every run there was is not standing and keeps its state.
-- conversion_run_entry gains one nullable column (no rewrite, no check).  The
-- state check is dropped and made again with 'idle' in the same transaction.

ALTER TABLE conversion_run
	ADD COLUMN standing        boolean NOT NULL DEFAULT false,
	ADD COLUMN standing_media  text[],
	ADD COLUMN standing_off_by text,
	ADD COLUMN standing_off_at timestamptz,
	ADD COLUMN standing_after  bigint,
	ADD COLUMN looked_at       timestamptz,
	ADD COLUMN looked_added    integer NOT NULL DEFAULT 0,
	ADD COLUMN looked_quiet    integer NOT NULL DEFAULT 0,
	ADD COLUMN looked_held     integer NOT NULL DEFAULT 0,
	ADD COLUMN quiet_until     timestamptz,
	DROP CONSTRAINT conversion_run_state,
	ADD CONSTRAINT conversion_run_state CHECK (state IN ('listing', 'ready', 'running', 'idle', 'paused', 'finished',
		'cancelled', 'failed')),
	ADD CONSTRAINT conversion_run_standing CHECK (
		(NOT standing OR (standing_media IS NOT NULL AND cardinality(standing_media) BETWEEN 1 AND 3
			AND standing_media <@ ARRAY['movies', 'tv', 'other']::text[]))
		AND (NOT standing OR outcome = 'replace' OR state IN ('listing', 'ready', 'cancelled', 'failed'))
		AND (state <> 'idle' OR standing)
		AND (standing_off_by IS NULL) = (standing_off_at IS NULL)
		AND (standing_off_by IS NULL OR (NOT standing AND char_length(standing_off_by) BETWEEN 1 AND 200))
		AND (standing_after IS NULL OR standing_after >= 0)
		AND looked_added >= 0 AND looked_quiet >= 0 AND looked_held >= 0);

ALTER TABLE conversion_run_entry
	ADD COLUMN added_at timestamptz;

-- One live standing run for each kind of library folder.  A run is live
-- from its planning until it finishes, is cancelled or its list fails.
CREATE UNIQUE INDEX conversion_run_standing_movies ON conversion_run ((true))
	WHERE standing AND state IN ('listing', 'ready', 'running', 'idle', 'paused') AND 'movies' = ANY (standing_media);
CREATE UNIQUE INDEX conversion_run_standing_tv ON conversion_run ((true))
	WHERE standing AND state IN ('listing', 'ready', 'running', 'idle', 'paused') AND 'tv' = ANY (standing_media);
CREATE UNIQUE INDEX conversion_run_standing_other ON conversion_run ((true))
	WHERE standing AND state IN ('listing', 'ready', 'running', 'idle', 'paused') AND 'other' = ANY (standing_media);
