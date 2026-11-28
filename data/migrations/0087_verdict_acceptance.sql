-- 0087_verdict_acceptance.sql - an administrator's acceptance of an unknown
-- playback verdict, for one conversion profile in one media server library
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (accept-unknown-verdict.)
--
-- A replacement needs the playback verdict of the file's library folder to
-- be safe: every device that played the media server libraries mapped to it
-- has been seen playing the profile's combination directly.  A device never
-- seen with it makes the verdict unknown, and a household whose players
-- rarely meet a codec stays unknown however long it waits.  An administrator
-- may accept the unknown verdict, with open eyes, so that replacements may
-- run there anyway.  Risky (a device seen having the server convert the
-- codec) is never accepted, and nothing here is read for it.
--
--   compat_verdict_acceptance
--                    One row per media server library (server_kind,
--                    library_key: the key the verdict is worked out for) and
--                    conversion profile.  revision_id: the profile version it
--                    was given for; it counts only while that version is the
--                    profile's current one, so a new version needs a new
--                    acceptance.  unknown_devices: how many devices were
--                    unknown when it was given (shown; the acceptance counts
--                    whichever devices are unknown later).  accepted_by,
--                    accepted_at: who and when.  Accepting again replaces the
--                    row; withdrawing deletes it.  A library the server no
--                    longer lists, or the records of a server that was
--                    replaced, take their rows with them.
--
--   conversion       verdict_accepted: for a conversion asked for while the
--                    verdict was unknown and accepted, who accepted it and
--                    when ("alice on 2026-11-28"), as the request found it;
--                    NULL for every other conversion.
--
-- A new table and a column without a default: safe on a live database.
-- Every conversion there is keeps NULL, which is what it was asked for with.

CREATE TABLE compat_verdict_acceptance (
	server_kind     text        NOT NULL,
	library_key     text        NOT NULL,
	profile_id      bigint      NOT NULL REFERENCES conversion_profile (id) ON DELETE CASCADE,
	revision_id     bigint      NOT NULL,
	unknown_devices integer     NOT NULL,
	accepted_by     text        NOT NULL,
	accepted_at     timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT compat_verdict_acceptance_pkey PRIMARY KEY (server_kind, library_key, profile_id),
	CONSTRAINT compat_verdict_acceptance_library FOREIGN KEY (server_kind, library_key)
		REFERENCES compat_library (server_kind, key) ON DELETE CASCADE,
	CONSTRAINT compat_verdict_acceptance_revision FOREIGN KEY (revision_id, profile_id)
		REFERENCES conversion_profile_revision (id, profile_id) ON DELETE RESTRICT,
	CONSTRAINT compat_verdict_acceptance_form CHECK (unknown_devices >= 0
		AND char_length(accepted_by) BETWEEN 1 AND 200)
);

ALTER TABLE conversion
	ADD COLUMN verdict_accepted text,
	ADD CONSTRAINT conversion_verdict_accepted CHECK (verdict_accepted IS NULL
		OR (verdict = 'unknown' AND char_length(verdict_accepted) BETWEEN 1 AND 1000)) NOT VALID;

ALTER TABLE conversion VALIDATE CONSTRAINT conversion_verdict_accepted;
