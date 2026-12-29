-- 20261229190500_music_tag_choices.sql - Fix tags: who left an album out, and
-- which values of a song of another length a person lets Axis write
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 6, task 8.5; design.md section 13, An album's
-- plan.)  A person's choices about an album's plan.  They write no file.
--
--  - music_album.tags_skipped_by, tags_skipped_at: who pressed "Skip this
--    album", and when.  Empty for an album that is not skipped, and for one
--    that was marked before these columns were there.
--  - music_tag_let: a value of a song's own identity (its title, its artist or
--    an id) that a person lets Axis write although the file's length is not
--    its track's.  It is of the track and of the length that the person was
--    shown (-1: not known), and counts only while the song has both: another
--    match, or another recording in the file's place, needs a new yes.
--
-- Safe on a live database: the new columns have no default, so no row is
-- written again, and the check reads one row for each album; the new table is
-- empty.  Its foreign keys hold writes to music_file and meta_music_track, and
-- the columns ACCESS EXCLUSIVE on music_album, until the commit.
ALTER TABLE music_album
	ADD COLUMN tags_skipped_by text,
	ADD COLUMN tags_skipped_at timestamptz,
	ADD CONSTRAINT music_album_tags_skipped CHECK ((tags_skipped OR (tags_skipped_by IS NULL
		AND tags_skipped_at IS NULL)) AND char_length(tags_skipped_by) BETWEEN 1 AND 200);

CREATE TABLE music_tag_let (
	music_file_id bigint      NOT NULL REFERENCES music_file (id) ON DELETE CASCADE,
	field         text        NOT NULL,
	track_id      bigint      NOT NULL REFERENCES meta_music_track (id) ON DELETE CASCADE,
	length_ms     integer     NOT NULL,
	by_user       text        NOT NULL,
	created_at    timestamptz NOT NULL DEFAULT now(),

	PRIMARY KEY (music_file_id, field),
	CONSTRAINT music_tag_let_field CHECK (field IN ('title', 'artist', 'artist_id', 'recording_id',
		'release_track_id')),
	CONSTRAINT music_tag_let_values CHECK (length_ms BETWEEN -1 AND 86399999
		AND char_length(by_user) BETWEEN 1 AND 200)
);

CREATE INDEX music_tag_let_track ON music_tag_let (track_id);
