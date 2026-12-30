-- 20261230140000_music_tag_run.sql - what a run of Fix tags records, and what
-- put a song on its track
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 6, task 8.7; design.md section 13, A run, and one
-- file's write.)  A run writes the tags of albums that a person confirmed.
-- This file makes the rows that it records them in; it writes none.
--
--  - music_file.track_by: on what the song is on its track.  'recording_id'
--    and 'title': the file itself said so before Axis wrote its tags (its own
--    recording id, or a title that is the track's exactly and may be no other
--    track's of the release).  'title_length': its title without harmless
--    notes, with its length.  'earlier' and 'stays': an earlier match alone.
--    Empty: not known (recognition, an import, and every song from before
--    this column).  It is not worked out for older rows: what a file said is
--    in the file, and the next comparison reads it there.  Whoever writes
--    track_id writes this with it.
--  - music_tag_file.track_by: the same as the comparison found it, only
--    'recording_id' or 'title', and empty for anything weaker.  track_writes:
--    whether the write puts a value of the track into the file.  Such a file
--    is written only with a track_by.  Empty in a plan from before this
--    column, which no run writes: the album is compared again.
--  - music_tag_run: one confirmation, of at most 100 albums of a plan: the
--    groups of fields ticked, its limits, who confirmed it, and its state.
--    One run at most is 'waiting' or 'running'.
--  - music_tag_album: its run, and what came of it: 'written', 'put_back'
--    (each of its files is the original again), 'not_written' (nothing of it
--    was begun) or 'part_written', with a reason but for the first.
--  - music_tag_file: how far the write of the file is.  step is the last act
--    recorded, each before or after it as axis-music-fix-write.c says;
--    direction is the only part of the record that decides what is done after
--    a crash.  The original's sum (source_sum) and the new file's
--    (written_sum) say which file is which; the times are of the change
--    (ctime), in nanoseconds since 1970.
--
-- On a live database: one transaction.  The new columns have no default that
-- is worked out, so no row is written again.  ACCESS EXCLUSIVE is held on
-- music_file, music_tag_album and music_tag_file until the commit, and each
-- is read once for its checks.

ALTER TABLE music_file
	ADD COLUMN track_by text,
	ADD CONSTRAINT music_file_track_by CHECK (track_by IN ('recording_id', 'title', 'title_length', 'earlier',
		'stays'));

CREATE TABLE music_tag_run (
	id           bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	plan_id      bigint      NOT NULL REFERENCES music_tag_plan (id) ON DELETE CASCADE,
	state        text        NOT NULL DEFAULT 'waiting',
	-- The groups of fields that it writes; any other is kept.
	field_groups text[]      NOT NULL,
	-- "Write the files Axis can": an album with a file that cannot be written.
	partial      boolean     NOT NULL DEFAULT false,
	-- "Keep each file's date".
	keep_date    boolean     NOT NULL DEFAULT false,
	-- Minutes after midnight, local time; both empty: at any time.
	window_start integer,
	window_end   integer,
	rate_mb      integer     NOT NULL DEFAULT 40,
	room_share   integer     NOT NULL,
	confirmed_by text        NOT NULL,
	confirmed_at timestamptz NOT NULL DEFAULT now(),
	stop_asked   boolean     NOT NULL DEFAULT false,
	-- Why nothing of it is done now, and until when.
	waits_for    text,
	waits_until  timestamptz,
	ended_at     timestamptz,

	CONSTRAINT music_tag_run_state CHECK (state IN ('waiting', 'running', 'stopped', 'done')
		AND (state IN ('stopped', 'done')) = (ended_at IS NOT NULL)),
	CONSTRAINT music_tag_run_groups CHECK (field_groups <@ ARRAY['title', 'artist', 'album_artist', 'album', 'track', 'disc',
		'date', 'original_date', 'release', 'compilation'] AND cardinality(field_groups) BETWEEN 1 AND 10),
	CONSTRAINT music_tag_run_limits CHECK ((window_start IS NULL) = (window_end IS NULL)
		AND window_start BETWEEN 0 AND 1439 AND window_end BETWEEN 0 AND 1439 AND window_start <> window_end
		AND rate_mb BETWEEN 1 AND 10000 AND room_share BETWEEN 10 AND 90),
	CONSTRAINT music_tag_run_texts CHECK (char_length(confirmed_by) BETWEEN 1 AND 200
		AND (waits_for IS NULL OR waits_for ~ '^[a-z0-9_]{1,40}$'))
);

CREATE INDEX music_tag_run_plan ON music_tag_run (plan_id);
CREATE UNIQUE INDEX music_tag_run_one ON music_tag_run ((true)) WHERE state IN ('waiting', 'running');

ALTER TABLE music_tag_album
	ADD COLUMN run_id     bigint REFERENCES music_tag_run (id) ON DELETE SET NULL,
	ADD COLUMN run_tries  integer NOT NULL DEFAULT 0,
	ADD COLUMN run_try_at timestamptz,
	-- What stopped it, in words, with the file's name.
	ADD COLUMN said       text,
	ADD COLUMN ended_at   timestamptz,
	DROP CONSTRAINT music_tag_album_state,
	ADD CONSTRAINT music_tag_album_state CHECK (state IN ('to_compare', 'planned', 'left', 'skipped', 'failed',
		'writing', 'putting_back', 'written', 'put_back', 'not_written', 'part_written')
		AND (state IN ('to_compare', 'failed')) = (compared_at IS NULL)
		AND (state = 'putting_back' OR (state IN ('left', 'put_back', 'not_written', 'part_written'))
			= (reason IS NOT NULL))
		AND (reason IS NULL OR reason ~ '^[a-z0-9_]{1,40}$')),
	ADD CONSTRAINT music_tag_album_run CHECK (run_tries >= 0 AND char_length(said) BETWEEN 1 AND 1000);

CREATE INDEX music_tag_album_run ON music_tag_album (run_id, place) WHERE run_id IS NOT NULL;
CREATE INDEX music_tag_album_in_hand ON music_tag_album (id) WHERE state IN ('writing', 'putting_back');

ALTER TABLE music_tag_file
	ADD COLUMN track_by          text,
	ADD COLUMN track_writes      boolean,
	ADD COLUMN step              text,
	ADD COLUMN direction         text,
	ADD COLUMN step_boot         text,
	ADD COLUMN proof_boot        text,
	ADD COLUMN temp_name         text,
	ADD COLUMN temp_inode        bigint,
	ADD COLUMN source_sum        text,
	ADD COLUMN source_size       bigint,
	ADD COLUMN source_mtime_ns   bigint,
	ADD COLUMN source_ctime_ns   bigint,
	ADD COLUMN linked_ctime_ns   bigint,
	ADD COLUMN swapped_ctime_ns  bigint,
	ADD COLUMN settled_ctime_ns  bigint,
	ADD COLUMN written_sum       text,
	ADD COLUMN written_size      bigint,
	ADD COLUMN written_mtime_ns  bigint,
	ADD COLUMN ready_ctime_ns    bigint,
	ADD COLUMN placed_ctime_ns   bigint,
	ADD COLUMN recycle_id        bigint REFERENCES import_recycle (id) ON DELETE SET NULL,
	ADD COLUMN recycle_path      text COLLATE "C",
	-- What music_file had before the record, for a put-back.
	ADD COLUMN recorded          boolean NOT NULL DEFAULT false,
	ADD COLUMN was_sha256        text,
	ADD COLUMN was_tags          text,
	ADD COLUMN was_track_by      text,
	ADD COLUMN original_until    timestamptz,
	ADD COLUMN outcome           text,
	ADD COLUMN said              text,
	ADD CONSTRAINT music_tag_file_track_by CHECK (track_by IN ('recording_id', 'title')),
	ADD CONSTRAINT music_tag_file_step CHECK (step IN ('writing', 'written', 'ready', 'linking', 'linked',
		'exchanging', 'exchanged', 'placed', 'done', 'settling', 'settled', 'undoing', 'undone', 'given_up', 'stuck')
		AND direction IN ('forward', 'back') AND (step IS NULL) = (direction IS NULL)
		AND (step IS NULL OR (step_boot IS NOT NULL AND temp_name IS NOT NULL))),
	ADD CONSTRAINT music_tag_file_temp CHECK (temp_name ~ '^\.axis-partial-2[0-9]{18}$'),
	ADD CONSTRAINT music_tag_file_sums CHECK (source_sum ~ '^[0-9a-f]{64}$' AND written_sum ~ '^[0-9a-f]{64}$'
		AND source_size >= 0 AND written_size >= 0),
	ADD CONSTRAINT music_tag_file_said CHECK (outcome ~ '^[a-z0-9_]{1,40}$' AND char_length(said) BETWEEN 1 AND 2000);

CREATE INDEX music_tag_file_recycle ON music_tag_file (recycle_id) WHERE recycle_id IS NOT NULL;
CREATE INDEX music_tag_file_step ON music_tag_file (id) WHERE step IS NOT NULL AND step NOT IN ('settled', 'undone',
	'given_up');
