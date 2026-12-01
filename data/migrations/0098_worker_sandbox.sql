-- 0098_worker_sandbox.sql - what a worker's sandbox of ffmpeg and ffprobe
-- applies, as its last register said (sandbox-helper-programs)
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- The mode (AXIS_WORKER_SANDBOX), the Landlock version of the worker's
-- machine (0: none), and the layers each of its helpers gets, as the words
-- of the worker protocol, comma-separated, each known word at most once.
-- NULL until a worker of protocol 4 registers.  Three nullable columns on a
-- table of a few rows: nothing is rewritten.
--
-- Comes after 0097_disc_folders.sql of the change dvd-disc-folders.

ALTER TABLE worker
	ADD COLUMN sandbox_mode         text,
	ADD COLUMN sandbox_landlock_abi integer,
	ADD COLUMN sandbox_layers       text,
	ADD CONSTRAINT worker_sandbox_mode_known
		CHECK (sandbox_mode IS NULL OR sandbox_mode IN ('enforce', 'best_effort', 'off')),
	ADD CONSTRAINT worker_sandbox_landlock_range
		CHECK (sandbox_landlock_abi IS NULL OR sandbox_landlock_abi BETWEEN 0 AND 255),
	ADD CONSTRAINT worker_sandbox_layers_form
		CHECK (sandbox_layers IS NULL OR sandbox_layers ~ '^([a-z_]{1,32}(,[a-z_]{1,32}){0,15})?$'),
	ADD CONSTRAINT worker_sandbox_complete
		CHECK ((sandbox_mode IS NULL) = (sandbox_landlock_abi IS NULL)
			AND (sandbox_mode IS NULL) = (sandbox_layers IS NULL));
