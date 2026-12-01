-- 0097_disc_folders.sql - DVD disc folders in a download: what the import
-- read of them, and the titles assembled into one file each
-- (dvd-disc-folders)
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- THE NUMBER IS PROVISIONAL.  This change was written on a base whose last
-- migration is 0096, while another unmerged branch holds 0097; the build
-- refuses gaps, so it is 0097 here.  The change wants 0098: renumber it (and
-- write data/schema-manifest.txt again) when it is merged after that branch.
-- Nothing here depends on that branch.
--
--   import.discs  what the last run read of the download's disc folders
--     (DVD folders, Blu-ray folders, disc images): each folder's place in
--     the download, what it is, and a DVD's titles with their times, parts,
--     chapters and streams, as JSON written by the daemon, for the import's
--     page.  NULL: the download holds none (or was not read since).
--
--   import_disc_title  one row for each title of a DVD folder that is to be
--     made into one file (assembled): the title that fits the film, or the
--     ones a person chose.  It goes wanted -> queued (a job assembles it,
--     on a worker or on this server) -> assembled (the file is in the work
--     area of the download's disk, with what was measured of it) -> placed
--     (its checks passed, and it is in the download's folder beside the
--     disc folder, where the import takes it as any other video), or failed
--     (a check failed, or the job did: the reason says which).  The disc
--     folder itself is never changed.  A file being moved out of the work
--     area records its names and inode first (placing_name, placing_temp,
--     output_inode), so that a run that dies in the middle finds it again.

ALTER TABLE import ADD COLUMN discs jsonb;

CREATE TABLE import_disc_title (
	id            bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	import_id     bigint      NOT NULL REFERENCES import (id) ON DELETE CASCADE,
	-- The disc folder: its place in the download (stored form, relative to
	-- the import's source; '' when the download is that folder), and the
	-- disc's title number.
	folder        text        NOT NULL COLLATE "C",
	title         integer     NOT NULL,
	-- Who chose it; NULL when the import chose it by the film's runtime.
	chosen_by     text,
	state         text        NOT NULL DEFAULT 'wanted',
	-- A person asked for it to be assembled on this server (allowed only
	-- when convert.checks_where is not worker_only).
	here          boolean     NOT NULL DEFAULT false,
	-- The job that assembles it, where, and on which worker.
	job_id        bigint,
	where_run     text,
	worker        text,
	attempt       integer     NOT NULL DEFAULT 0,
	-- The download's disk, whose work area holds the output.
	volume_id     bigint      REFERENCES volume (id) ON DELETE SET NULL,
	output        text,
	output_inode  bigint,
	output_size   bigint,
	-- What was asked (the plan), what was measured, and the checks.
	plan          jsonb,
	evidence      jsonb,
	checks        jsonb,
	reason        text,
	-- Its move into the download's folder, recorded before it is made.
	placing_name  text        COLLATE "C",
	placing_temp  text,
	placed_name   text        COLLATE "C",
	placed_inode  bigint,
	created_at    timestamptz NOT NULL DEFAULT now(),
	updated_at    timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT import_disc_title_unique UNIQUE (import_id, folder, title),
	CONSTRAINT import_disc_title_number CHECK (title BETWEEN 1 AND 99),
	CONSTRAINT import_disc_title_state CHECK (state IN ('wanted', 'queued', 'assembled', 'placed', 'failed')),
	CONSTRAINT import_disc_title_where CHECK (where_run IS NULL OR where_run IN ('worker', 'server')),
	CONSTRAINT import_disc_title_output_form CHECK (output IS NULL OR output ~ '^disc-[1-9][0-9]{0,18}-[1-9][0-9]{0,2}\.tmp$'),
	CONSTRAINT import_disc_title_temp_form CHECK (placing_temp IS NULL OR placing_temp ~ '^\.axis-partial-[0-9]{1,20}$'),
	CONSTRAINT import_disc_title_texts CHECK (char_length(folder) <= 4096 AND char_length(coalesce(reason, '')) <= 4000
		AND char_length(coalesce(chosen_by, '')) <= 200 AND char_length(coalesce(worker, '')) <= 64)
);

CREATE INDEX import_disc_title_volume ON import_disc_title (volume_id);

-- What a person did about a disc, recorded with the import's other actions:
-- disc_title (chose the title that is the film, or the titles of a series'
-- disc to assemble) and disc_here (asked for the assembly on this server).
ALTER TABLE import_action DROP CONSTRAINT import_action_kind;
ALTER TABLE import_action ADD CONSTRAINT import_action_kind CHECK (action IN ('import_anyway', 'choose_file', 'assign',
	'dismiss', 'retry', 'manual', 'assign_files', 'delete_download', 'disc_title', 'disc_here'));
