-- 20261230150000_music_tag_release.sql - the room that a run of Fix tags found
-- on each disk, and what its release pass looks for
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 6, task 8.8; design.md section 13, Room on the disk,
-- and Fix tags' originals, and their release.)
--
--  - music_tag_run_disk: a disk that a run writes on.  room: the bytes free on
--    it beyond what imports leave free, when the run first came to it, with
--    what Fix tags itself held there counted as free.  The run keeps a share of
--    that in originals.  paused: the run begins no album there now, since
--    something else took the room that was left to it.
--  - An index for the originals whose period may be over.
--  - music_tag_original: an original of which Fix tags' records say more than
--    music_tag_file does.  reason: the look at its song, made before it is let
--    go, found that it must be kept, and why (a code; since when, and when it
--    was looked at last).  No original with a reason has an end of its period.
--    album_id and until: its album was removed from Axis, with its rows of
--    music_tag_file.  What the look needs of them is here, and it is made once
--    until is past.  (The number of an album that is gone, so that it refers
--    to nothing.)  label: the name that the album had, for the page on which a
--    person ends a hold.
--  - import_recycle.stands_*: another file of the same disk that made the
--    recycled one needless: its path from the top of the disk, its inode, size
--    and times, as they were when the recycled file was given its end.  The
--    cleanup removes the recycled file only while that other file is still the
--    same, and else takes the end away.  Empty for every other recycled file.
--  - music_tag_album.turned_at: when a look after the album's end found a song
--    that was not as the run left it, and the album's state became another for
--    it.
--  - The originals that an earlier version wrote for have two days from this
--    update on, since that version said that nothing removes them.
--
-- On a live database: two new tables, columns without a default (five of them
-- on import_recycle, with a check that every row meets), and an index
-- over the files that a run wrote (one row a file), built while music_tag_file
-- takes no writes.  The rows of the originals of finished albums are written
-- once.

CREATE TABLE music_tag_run_disk (
	run_id    bigint  NOT NULL REFERENCES music_tag_run (id) ON DELETE CASCADE,
	volume_id bigint  NOT NULL REFERENCES volume (id) ON DELETE CASCADE,
	room      bigint  NOT NULL,
	paused    boolean NOT NULL DEFAULT false,

	PRIMARY KEY (run_id, volume_id),
	CONSTRAINT music_tag_run_disk_room CHECK (room >= 0)
);

CREATE INDEX music_tag_run_disk_volume ON music_tag_run_disk (volume_id);

CREATE INDEX music_tag_file_original ON music_tag_file (original_until) WHERE original_until IS NOT NULL;

ALTER TABLE music_tag_album ADD COLUMN turned_at timestamptz;

CREATE TABLE music_tag_original (
	recycle_id       bigint      PRIMARY KEY REFERENCES import_recycle (id) ON DELETE CASCADE,
	reason           text,
	since            timestamptz NOT NULL DEFAULT now(),
	looked_at        timestamptz,
	-- Of a removed album.
	album_id         bigint,
	until            timestamptz,
	label            text,
	-- As music_tag_file has them.
	library_file_id  bigint      REFERENCES library_file (id) ON DELETE SET NULL,
	root_id          bigint      REFERENCES library_root (id) ON DELETE SET NULL,
	rel_path         text        COLLATE "C",
	audio            text,
	inode            bigint,
	temp_inode       bigint,
	temp_name        text,
	source_sum       text,
	source_size      bigint,
	settled_ctime_ns bigint,
	written_sum      text,
	written_size     bigint,
	written_mtime_ns bigint,
	placed_ctime_ns  bigint,
	step_boot        text,
	proof_boot       text,

	CONSTRAINT music_tag_original_reason CHECK (reason ~ '^[a-z0-9_]{1,40}$'),
	CONSTRAINT music_tag_original_album CHECK ((album_id IS NULL) = (until IS NULL)
		AND (album_id IS NULL OR (rel_path IS NOT NULL AND inode IS NOT NULL AND temp_name IS NOT NULL)))
);

CREATE INDEX music_tag_original_album ON music_tag_original (album_id) WHERE album_id IS NOT NULL;
CREATE INDEX music_tag_original_file ON music_tag_original (library_file_id) WHERE library_file_id IS NOT NULL;
CREATE INDEX music_tag_original_root ON music_tag_original (root_id) WHERE root_id IS NOT NULL;

ALTER TABLE import_recycle
	ADD COLUMN stands_path     text COLLATE "C",
	ADD COLUMN stands_inode    bigint,
	ADD COLUMN stands_size     bigint,
	ADD COLUMN stands_mtime_ns bigint,
	ADD COLUMN stands_ctime_ns bigint,
	ADD CONSTRAINT import_recycle_stands CHECK (num_nulls(stands_path, stands_inode, stands_size, stands_mtime_ns,
		stands_ctime_ns) IN (0, 5));

UPDATE music_tag_file SET original_until = greatest(original_until, now() + interval '2 days')
	WHERE original_until IS NOT NULL;
