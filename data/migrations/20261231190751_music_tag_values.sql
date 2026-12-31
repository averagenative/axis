-- 20261231190751_music_tag_values.sql - the undo of Fix tags by the values:
-- a comparison whose write puts the old values of a run back
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 6, task 8.9; design.md section 13, Undo.)  Once
-- the originals of a run are gone, their old values are written into the
-- files as they are then.  That is a plan like any other, compared, confirmed
-- and written the same way; these columns say of what it is the undo.
--
--  - music_tag_plan.undoes: the run whose old values the plan writes, empty
--    for any other plan.  Its new scope 'run' is such a plan of every album
--    of a run that can be undone so; of one album the scope is 'album'.
--  - music_tag_album.undoes: the album as that run wrote it, whose rows of
--    music_tag_change have the old values.
--  - music_tag_change.after_bytes: the frame or comment that such a plan
--    writes, byte for byte as it was before the run.  Its text (after) is
--    empty where it cannot be decoded.  The before_bytes of a row that is
--    'same' are stored too from now on where another key of its field
--    changes, since the write makes that frame anew; a row from before has
--    its text alone.
--  - music_tag_file.audio_sum: the SHA-256 of the audio of the file that a run
--    wrote: what is behind its tags, without an ID3v1, an APEv2 and a
--    Lyrics3v2 tag at its end.  By it an undo tells another recording that was put under the same
--    name.  Empty for a file that was not written, and for every write from
--    before this migration, of which the length alone tells.
--  - music_tag_back: a field that changed since the run is kept as it is now,
--    unless a person says here that the old value goes back too.  back: false
--    once the person took that back, or an undo wrote the old value, which
--    stays with its time, so that the page can say that a plan is from before.  seen: the SHA-256 of what the
--    field held when the person was shown it; another value since then needs a
--    new yes.  tag_file_id: the file as the run wrote it.
--
-- On a live database: the new columns have no default, so no row is written
-- again.  Three checks are made anew under ACCESS EXCLUSIVE on music_tag_plan
-- and music_tag_change, and one is new on music_tag_file, which reads the rows
-- of each once; every row meets them, since they allow more than the ones
-- before, and the new one is of an empty column.  The indexes are of the
-- few rows with the new columns.  Axis runs its migrations at its start,
-- before it serves, so only another program reading these tables waits.

ALTER TABLE music_tag_plan
	ADD COLUMN undoes bigint REFERENCES music_tag_run (id) ON DELETE CASCADE,
	DROP CONSTRAINT music_tag_plan_scope,
	ADD CONSTRAINT music_tag_plan_scope CHECK (scope IN ('album', 'artist', 'folder', 'all', 'run')
		AND (scope = 'album') = (album_id IS NOT NULL)
		AND (scope = 'artist' OR artist_id IS NULL)
		AND (scope = 'folder' OR root_id IS NULL)
		AND (scope <> 'run' OR undoes IS NOT NULL)
		AND (undoes IS NULL OR scope IN ('album', 'run')));

CREATE INDEX music_tag_plan_undoes ON music_tag_plan (undoes) WHERE undoes IS NOT NULL;

ALTER TABLE music_tag_album
	ADD COLUMN undoes bigint REFERENCES music_tag_album (id) ON DELETE CASCADE;

CREATE INDEX music_tag_album_undoes ON music_tag_album (undoes) WHERE undoes IS NOT NULL;

ALTER TABLE music_tag_change
	ADD COLUMN after_bytes bytea,
	DROP CONSTRAINT music_tag_change_action,
	ADD CONSTRAINT music_tag_change_action CHECK (CASE action
		WHEN 'added' THEN before IS NULL AND before_bytes IS NULL AND (after IS NOT NULL OR after_bytes IS NOT NULL)
		WHEN 'removed' THEN before_bytes IS NOT NULL AND after IS NULL AND after_bytes IS NULL
		WHEN 'changed' THEN before_bytes IS NOT NULL AND (after IS NOT NULL OR after_bytes IS NOT NULL)
		WHEN 'style' THEN before IS NOT NULL AND before_bytes IS NOT NULL AND after IS NOT NULL
		WHEN 'kept' THEN true
		WHEN 'same' THEN true
		ELSE false END),
	DROP CONSTRAINT music_tag_change_sizes,
	ADD CONSTRAINT music_tag_change_sizes CHECK (octet_length(before) <= 65536 AND octet_length(before_bytes) <= 16384
		AND octet_length(after) <= 65536 AND octet_length(after_bytes) <= 16384);

ALTER TABLE music_tag_file
	ADD COLUMN audio_sum text,
	ADD CONSTRAINT music_tag_file_audio_sum CHECK (audio_sum ~ '^[0-9a-f]{64}$');

CREATE TABLE music_tag_back (
	tag_file_id bigint      NOT NULL REFERENCES music_tag_file (id) ON DELETE CASCADE,
	field       text        NOT NULL,
	back        boolean     NOT NULL,
	seen        text        NOT NULL,
	by_user     text        NOT NULL,
	created_at  timestamptz NOT NULL DEFAULT now(),

	PRIMARY KEY (tag_file_id, field),
	CONSTRAINT music_tag_back_field CHECK (field ~ '^[a-z_]{1,40}$'),
	CONSTRAINT music_tag_back_seen CHECK (seen ~ '^[0-9a-f]{64}$'),
	CONSTRAINT music_tag_back_user CHECK (char_length(by_user) BETWEEN 1 AND 200)
);
