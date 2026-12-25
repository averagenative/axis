-- 20261225150140_music_import.sql - the files of an album's songs, the
-- album's folder, and the audio files and tracks of an import
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 1c.)  A finished download of an album is
-- imported by the import module's run of an album (src/import/axis-import-
-- album.c, with the Music module's owner in src/modules/music/axis-music-
-- import.c):
--
--  - music_file: one file of one song of an album, filed by an import: the
--    album, the track of the release it was matched to and that track's
--    recording (the song, which the album's songs are counted by), the
--    library file (the file index's row), its format as a format profile
--    names it, its codec, whether it is lossless, its bit depth, sample
--    rate, bitrate and length, the state of its tags ('pending' until Axis
--    writes them, stage 1c's second part; 'axis' once it has; 'own' for
--    tags Axis keeps as they are), how it came ('import'; stage 4 adds
--    'identify' and 'import_folder'), the grab and the import it came from,
--    the release's name, and when it was filed.  One row for each library
--    file; an album's track has one present file (music_file_track, and the
--    owner's link refuses a second copy of a song).
--  - music_album.folder: the album's own folder in its Music folder, as the
--    import recorded it (the stored form of "Artist/Album"): the songs it
--    lacks go there too, whatever the naming choice says now.
--  - import_file: 'audio' among the kinds of a download's files, and
--    'track' among the roles of the files an import takes.
--  - music_event: the kinds the import writes in an album's history.
--
-- A download held for a person (part of an album, a track that fits only
-- in part) is the import's own block, with its reason and its question in
-- the import's row, as a book's and a film's are: no table of its own
-- (design.md section 6 says so).
--
-- Safe on a live database, though not without locks.  The file runs in one
-- transaction, so every lock is held until it commits, and migrations run
-- with lock_timeout off.  The new table's foreign keys take a SHARE ROW
-- EXCLUSIVE lock on music_album, meta_music_track, meta_music_recording,
-- library_file, music_grab and import.  ADD COLUMN takes an ACCESS EXCLUSIVE
-- lock on music_album, and replacing a check one on import_file and
-- music_event; the checks are added NOT VALID and validated after, which
-- reads import_file once while the lock is held (as
-- 20261216154032_books_import.sql did).  Nothing is rewritten: the new
-- column has no default.  import_file holds a row for each file of each
-- import, so its scan takes as long as reading that table once.

-- ── An album's files ────────────────────────────────────────────────

CREATE TABLE music_file (
	id           bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	album_id     bigint      NOT NULL REFERENCES music_album (id) ON DELETE CASCADE,
	track_id     bigint      REFERENCES meta_music_track (id) ON DELETE SET NULL,
	recording_id bigint      REFERENCES meta_music_recording (id) ON DELETE SET NULL,
	file_id      bigint      NOT NULL REFERENCES library_file (id) ON DELETE CASCADE,
	format       text        NOT NULL,
	codec        text,
	lossless     boolean,
	bit_depth    integer,
	sample_rate  integer,
	bitrate      bigint,
	length_ms    integer,
	sha256       text,
	tags         text        NOT NULL DEFAULT 'pending',
	came         text        NOT NULL DEFAULT 'import',
	grab_id      bigint      REFERENCES music_grab (id) ON DELETE SET NULL,
	import_id    bigint      REFERENCES import (id) ON DELETE SET NULL,
	release_name text,
	filed_at     timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT music_file_unique UNIQUE (file_id),
	CONSTRAINT music_file_form CHECK (
		char_length(format) BETWEEN 1 AND 20
		AND (codec IS NULL OR char_length(codec) BETWEEN 1 AND 40)
		AND (bit_depth IS NULL OR bit_depth BETWEEN 1 AND 64)
		AND (sample_rate IS NULL OR sample_rate BETWEEN 1 AND 1536000)
		AND (bitrate IS NULL OR bitrate >= 0)
		AND (length_ms IS NULL OR length_ms BETWEEN 0 AND 86399999)
		AND (sha256 IS NULL OR sha256 ~ '^[0-9a-f]{64}$')
		AND tags IN ('pending', 'axis', 'own')
		AND came IN ('import', 'by_hand')
		AND (release_name IS NULL OR char_length(release_name) BETWEEN 1 AND 300))
);

CREATE UNIQUE INDEX music_file_track ON music_file (album_id, track_id) WHERE track_id IS NOT NULL;
CREATE INDEX music_file_recording ON music_file (album_id, recording_id);
-- (For a track or a recording of the catalogue deleted: SET NULL.)
CREATE INDEX music_file_track_id ON music_file (track_id);
CREATE INDEX music_file_recording_id ON music_file (recording_id);
CREATE INDEX music_file_grab ON music_file (grab_id) WHERE grab_id IS NOT NULL;
CREATE INDEX music_file_import ON music_file (import_id) WHERE import_id IS NOT NULL;

ALTER TABLE music_album ADD COLUMN folder text;
ALTER TABLE music_album ADD CONSTRAINT music_album_folder CHECK (folder IS NULL OR (octet_length(folder) BETWEEN 1 AND 1024
	AND folder !~ '[\x01-\x1f]' AND folder !~ '^/' AND folder !~ '(^|/)\.\.?(/|$)'));

-- ── The import's files ──────────────────────────────────────────────

ALTER TABLE import_file DROP CONSTRAINT import_file_kind;
ALTER TABLE import_file ADD CONSTRAINT import_file_kind CHECK (kind IN ('video', 'subtitle', 'archive', 'other', 'link',
	'special', 'book', 'audio')) NOT VALID;
ALTER TABLE import_file VALIDATE CONSTRAINT import_file_kind;
ALTER TABLE import_file DROP CONSTRAINT import_file_role;
ALTER TABLE import_file ADD CONSTRAINT import_file_role CHECK (role IS NULL OR role IN ('film', 'subtitle', 'extra',
	'episode', 'book', 'track')) NOT VALID;
ALTER TABLE import_file VALIDATE CONSTRAINT import_file_role;

-- ── The album's history ─────────────────────────────────────────────

ALTER TABLE music_event DROP CONSTRAINT music_event_kind;
ALTER TABLE music_event ADD CONSTRAINT music_event_kind CHECK (kind IN ('added', 'removed', 'changed',
	'release_chosen', 'searched', 'skipped', 'grabbed', 'not_sent', 'failed', 'blocklisted', 'unblocked', 'removal',
	'completed', 'abandoned', 'attention', 'imported', 'upgraded', 'import_blocked', 'import_waiting',
	'import_action')) NOT VALID;
ALTER TABLE music_event VALIDATE CONSTRAINT music_event_kind;
