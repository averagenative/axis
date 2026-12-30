-- 20261230160000_music_tag_undo.sql - the undo of an album, or of a run, of
-- Fix tags
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 6, task 8.9; design.md section 13, Undo.)
--
--  - music_tag_undo: one confirmation, of the albums that one run wrote, or of
--    one of them (tag_album_id).  At most one goes on, and none beside a run:
--    whoever confirms either looks for the other under one lock.  partial:
--    "Put back the files that can be", in an album with a file that cannot.
--    albums: how many were confirmed; an undo that is stopped gives back those
--    that it did not come to.
--  - music_tag_album: its undo.  undo_over is empty while the undo still has to
--    come to the album, or is at it; undo_left: why a file of it was not put
--    back.  Its new state 'undone': every file that the run wrote is the
--    original again, as a person asked.  While its files change their names it
--    is 'putting_back', as when a run puts them back.
--
-- On a live database: a new table, three columns without a default, an index
-- over the few albums that have an undo, and the check of the states made anew
-- under ACCESS EXCLUSIVE on music_tag_album, which reads its rows once.  Every
-- row meets it, since it allows more than the one before.

CREATE TABLE music_tag_undo (
	id           bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	run_id       bigint      NOT NULL REFERENCES music_tag_run (id) ON DELETE CASCADE,
	tag_album_id bigint      REFERENCES music_tag_album (id) ON DELETE CASCADE,
	state        text        NOT NULL DEFAULT 'waiting',
	partial      boolean     NOT NULL DEFAULT false,
	albums       integer     NOT NULL,
	confirmed_by text        NOT NULL,
	confirmed_at timestamptz NOT NULL DEFAULT now(),
	stop_asked   boolean     NOT NULL DEFAULT false,
	waits_for    text,
	waits_until  timestamptz,
	ended_at     timestamptz,

	CONSTRAINT music_tag_undo_state CHECK (state IN ('waiting', 'running', 'stopped', 'done')
		AND (state IN ('stopped', 'done')) = (ended_at IS NOT NULL)),
	CONSTRAINT music_tag_undo_albums CHECK (albums > 0),
	CONSTRAINT music_tag_undo_texts CHECK (char_length(confirmed_by) BETWEEN 1 AND 200
		AND (waits_for IS NULL OR waits_for ~ '^[a-z0-9_]{1,40}$'))
);

CREATE INDEX music_tag_undo_run ON music_tag_undo (run_id);
CREATE INDEX music_tag_undo_album ON music_tag_undo (tag_album_id) WHERE tag_album_id IS NOT NULL;
CREATE UNIQUE INDEX music_tag_undo_one ON music_tag_undo ((true)) WHERE state IN ('waiting', 'running');

ALTER TABLE music_tag_album
	ADD COLUMN undo_id   bigint REFERENCES music_tag_undo (id) ON DELETE SET NULL,
	ADD COLUMN undo_over timestamptz,
	ADD COLUMN undo_left text,
	DROP CONSTRAINT music_tag_album_state,
	ADD CONSTRAINT music_tag_album_state CHECK (state IN ('to_compare', 'planned', 'left', 'skipped', 'failed',
		'writing', 'putting_back', 'written', 'put_back', 'not_written', 'part_written', 'undone')
		AND (state IN ('to_compare', 'failed')) = (compared_at IS NULL)
		AND (state = 'putting_back' OR (state IN ('left', 'put_back', 'not_written', 'part_written'))
			= (reason IS NOT NULL))
		AND (reason IS NULL OR reason ~ '^[a-z0-9_]{1,40}$')),
	ADD CONSTRAINT music_tag_album_undo CHECK (undo_left IS NULL OR undo_left ~ '^[a-z0-9_]{1,40}$');

CREATE INDEX music_tag_album_undo ON music_tag_album (undo_id, place) WHERE undo_id IS NOT NULL;
