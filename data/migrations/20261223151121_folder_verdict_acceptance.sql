-- 20261220221541_folder_verdict_acceptance.sql - an administrator's
-- acceptance of the unknown playback verdict of a library folder that no
-- media server library maps, for one conversion profile
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-conversion-api, design.md section "A folder no media server maps".)
--
-- A replacement needs the playback verdict of the file's library folder to
-- be safe, or unknown and accepted (0087_verdict_acceptance).  The verdict
-- is worked out from the media server libraries mapped to the folder, and an
-- acceptance is kept for one of those libraries.  A folder that no media
-- server library maps has nothing behind its verdict: it is unknown, and
-- there was nothing to accept, so no replacement could ever run there: a
-- household without a media server that Axis can read, or whose media
-- server reads copies of the library kept elsewhere, could never replace an
-- original.  An administrator may now accept, with open eyes, that nothing
-- is known about the players of such a folder, for one profile.
--
--   compat_folder_acceptance
--                    One row per library folder (root_id) and conversion
--                    profile.  revision_id: the profile version it was given
--                    for; it counts only while that version is the
--                    profile's current one, so a new version needs a new
--                    acceptance.  It counts only while no media server
--                    library maps the folder: once one does, the verdicts of
--                    the libraries decide, and theirs must be accepted.
--                    accepted_by, accepted_at: who and when.  Accepting
--                    again replaces the row; withdrawing deletes it; a
--                    folder or a profile that is removed takes its rows.
--                    Risky is never accepted: nothing here is read for a
--                    folder with a verdict of its libraries.
--
-- A new table: safe on a live database.

CREATE TABLE compat_folder_acceptance (
	root_id         bigint      NOT NULL REFERENCES library_root (id) ON DELETE CASCADE,
	profile_id      bigint      NOT NULL REFERENCES conversion_profile (id) ON DELETE CASCADE,
	revision_id     bigint      NOT NULL,
	accepted_by     text        NOT NULL,
	accepted_at     timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT compat_folder_acceptance_pkey PRIMARY KEY (root_id, profile_id),
	CONSTRAINT compat_folder_acceptance_revision FOREIGN KEY (revision_id, profile_id)
		REFERENCES conversion_profile_revision (id, profile_id) ON DELETE RESTRICT,
	CONSTRAINT compat_folder_acceptance_form CHECK (char_length(accepted_by) BETWEEN 1 AND 200
		AND accepted_by !~ '[\x01-\x1f\x7f]')
);
