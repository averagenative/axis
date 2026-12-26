-- 20261226100000_music_identify.sql - the music already in a Music folder,
-- recognized folder by folder, and what each of its audio files said
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 4; design.md section 11.)  The Music module's
-- recognition (src/modules/music/axis-music-identify.c) reads the audio
-- files of each Music library folder of the mode Keep through a read guard,
-- writes nothing on disk, and records here what it found:
--
--  - music_disk_unit: one album folder (with its disc folders joined) or one
--    folder's songs on their own, by its library folder and its path there
--    (the stored form; '' for the songs at the top), with the folder in
--    words for the pages, what the folder's names say (artist, album, year),
--    how many audio files it has and which, the stamp of their names, sizes,
--    inodes and modification times (a change makes it pending again; the
--    stamp is text the module makes, so its form needs no migration),
--    whether they were read
--    and whether a file names a release id (those go first), its state
--    (pending, sure, asked, not_recognized), why in a code and a sentence,
--    what its files' tags said of their album, the candidates a person is
--    asked between (meta_title ids, at most 5), the album and the release it
--    was recognized as, its distances, a person's answer or search for the
--    job to act on, when it was looked at and may be looked at again, how
--    many times in a row it could not be read or looked up and the last
--    problem (a growing wait, then not recognized with that reason), and
--    since when the index no longer has it (a folder a person answered is
--    kept a while, so that a scan that missed it loses no answer).
--  - music_disk_file: what one audio file said when it was read (its tags,
--    length and format), by the library file, with the size, inode and
--    modification time it was read at: a file of the same name, size, inode
--    and time is not read again.  A file that could not be opened has its
--    problem instead, and is tried again with the folder.
--  - music_disk_root: the scan of each Music folder whose index the folders
--    were last grouped from.
--  - music_beside: a person's answer to an album's import that asked before
--    it filed among the person's own songs (beside them, or in a folder of
--    the album's own), with the token of the question it answered: the
--    import files so only while what it would ask is that question.
--  - music_album.missing_folders, missing_by, missing_at: the folders a
--    confirmed "Get the missing songs" named for the album (its own first),
--    by whom and when, which stand for that answer while they are the
--    album's folders.
--  - music_album.added_how: 'on_disk' (recognized) and 'import_folder' (the
--    import folder, stage 4's second part); music_file.came: 'identify' and
--    'import_folder'; music_event.kind: 'identified', added to the kinds the
--    check has, whatever another migration added to it before this one
--    (stage 5 adds 'followed' and 'unfollowed'), so that none is dropped.
--  - music_artist_folder.folder: a path of one name or more
--    ("Rock/Bo Sample"), since recognition records the artist's folder
--    where the albums really are, under a genre or a letter as well.
--
-- On a live database: the file runs in one transaction, so every lock a
-- statement takes is held until it commits, and migrations run with
-- lock_timeout off.  The new tables' foreign keys hold writes to
-- library_root, library_file, meta_title, meta_music_release, download and
-- music_album until the commit (SHARE ROW EXCLUSIVE).  The new columns and
-- the changes of the checks hold an ACCESS EXCLUSIVE lock (no reads, no
-- writes) on music_album, music_file, music_event and music_artist_folder
-- from the first statement on each table to the commit, and each VALIDATE
-- reads its table while that lock is held: tables of one row for each album, each song's file, each
-- event of the Music module and each artist's folder, which a library of
-- 10,000 albums reads in well under a second; the kinds of the history are
-- read once more from its rows, as long again.  The new columns have no
-- default, so nothing is rewritten.  Axis runs its migrations at its
-- start, before it serves or imports, so only another program reading these
-- tables waits.

-- ── The folders ─────────────────────────────────────────────────────

CREATE TABLE music_disk_unit (
	id              bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	root_id         bigint      NOT NULL REFERENCES library_root (id) ON DELETE CASCADE,
	kind            text        NOT NULL,
	path            text        COLLATE "C" NOT NULL,
	shown           text        NOT NULL,
	name_artist     text,
	name_album      text,
	name_year       integer,
	files           integer     NOT NULL DEFAULT 0,
	-- Its audio files (library_file ids) for an album of at most 200; none
	-- for songs on their own or a folder of more.
	file_ids        bigint[]    NOT NULL DEFAULT '{}',
	stamp           text        NOT NULL,
	-- Every file of it was read at its stamp (music_disk_file), and whether
	-- one names a release.
	files_read      boolean     NOT NULL DEFAULT false,
	has_release_id  boolean     NOT NULL DEFAULT false,
	state           text        NOT NULL DEFAULT 'pending',
	code            text,
	reason          text,
	read_artist     text,
	read_album      text,
	read_year       integer,
	read_release_id text,
	read_group_id   text,
	candidates      bigint[]    NOT NULL DEFAULT '{}',
	title_id        bigint      REFERENCES meta_title (id) ON DELETE SET NULL,
	release_id      bigint      REFERENCES meta_music_release (id) ON DELETE SET NULL,
	album_id        bigint      REFERENCES music_album (id) ON DELETE SET NULL,
	distance        real,
	worst           real,
	-- A person's answer ("It is ...") or search ("Search for its album"),
	-- for the job to act on, and when and by whom.
	answer_title_id bigint      REFERENCES meta_title (id) ON DELETE SET NULL,
	search_artist   text,
	search_album    text,
	asked_at        timestamptz,
	decided_by      text,
	looked_at       timestamptz,
	retry_after     timestamptz,
	-- Tries in a row that failed (a file that could not be opened, a look-up
	-- MusicBrainz could not answer), and the last problem.
	attempts        integer     NOT NULL DEFAULT 0,
	problem         text,
	-- Since when the index no longer has the folder (only one a person
	-- answered is kept so).
	gone_at         timestamptz,
	-- Recognized: how many of its files are tagged as songs of another
	-- album, which no folder of the album's own holds.
	others          integer     NOT NULL DEFAULT 0,
	created_at      timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT music_disk_unit_place UNIQUE (root_id, path),
	CONSTRAINT music_disk_unit_kind CHECK (kind IN ('album', 'songs')),
	CONSTRAINT music_disk_unit_state CHECK (state IN ('pending', 'sure', 'asked', 'not_recognized')),
	CONSTRAINT music_disk_unit_form CHECK (
		octet_length(path) <= 4096 AND path !~ '^/'
		AND char_length(shown) BETWEEN 1 AND 1100
		AND (name_artist IS NULL OR char_length(name_artist) BETWEEN 1 AND 500)
		AND (name_album IS NULL OR char_length(name_album) BETWEEN 1 AND 500)
		AND (name_year IS NULL OR name_year BETWEEN 1000 AND 9999)
		AND files >= 0
		AND cardinality(file_ids) <= 200
		AND stamp ~ '^[0-9a-f]{64}$'
		AND (code IS NULL OR code ~ '^[a-z_]{1,40}$')
		AND (reason IS NULL OR char_length(reason) BETWEEN 1 AND 2000)
		AND (read_artist IS NULL OR char_length(read_artist) BETWEEN 1 AND 1000)
		AND (read_album IS NULL OR char_length(read_album) BETWEEN 1 AND 1000)
		AND (read_year IS NULL OR read_year BETWEEN 1000 AND 9999)
		AND (read_release_id IS NULL OR read_release_id ~ '^[0-9a-f-]{36}$')
		AND (read_group_id IS NULL OR read_group_id ~ '^[0-9a-f-]{36}$')
		AND cardinality(candidates) <= 5
		AND (search_artist IS NULL OR char_length(search_artist) BETWEEN 1 AND 500)
		AND (search_album IS NULL OR char_length(search_album) BETWEEN 1 AND 500)
		AND (decided_by IS NULL OR char_length(decided_by) BETWEEN 1 AND 200)
		AND attempts BETWEEN 0 AND 1000
		AND (problem IS NULL OR char_length(problem) BETWEEN 1 AND 2000)
		AND others >= 0)
);

-- The job's order: what a person asked for, then the folders whose files
-- name a release, then by path.
CREATE INDEX music_disk_unit_pending ON music_disk_unit ((asked_at IS NULL), files_read, has_release_id DESC, path)
	WHERE state = 'pending';
CREATE INDEX music_disk_unit_state ON music_disk_unit (state, id);
CREATE INDEX music_disk_unit_title ON music_disk_unit (title_id) WHERE title_id IS NOT NULL;
CREATE INDEX music_disk_unit_release ON music_disk_unit (release_id) WHERE release_id IS NOT NULL;
CREATE INDEX music_disk_unit_album ON music_disk_unit (album_id) WHERE album_id IS NOT NULL;
CREATE INDEX music_disk_unit_answer ON music_disk_unit (answer_title_id) WHERE answer_title_id IS NOT NULL;
CREATE INDEX music_disk_unit_group ON music_disk_unit (read_group_id) WHERE read_group_id IS NOT NULL;

CREATE TABLE music_disk_file (
	file_id          bigint      PRIMARY KEY REFERENCES library_file (id) ON DELETE CASCADE,
	size             bigint      NOT NULL,
	inode            bigint      NOT NULL,
	ok               boolean     NOT NULL,
	duration_ms      integer,
	codec            text,
	lossless         boolean,
	bit_depth        integer,
	sample_rate      integer,
	bitrate          bigint,
	track            integer,
	track_total      integer,
	disc             integer,
	disc_total       integer,
	title            text,
	artist           text,
	album_artist     text,
	album            text,
	date             text,
	release_id       text,
	release_group_id text,
	recording_id     text,
	-- The modification time it was read at, and why it could not be opened
	-- (then nothing else is known of it).
	mtime_sec        bigint,
	mtime_nsec       integer,
	problem          text,
	read_at          timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT music_disk_file_form CHECK (
		size >= 0
		AND (duration_ms IS NULL OR duration_ms BETWEEN 0 AND 86399999)
		AND (codec IS NULL OR char_length(codec) BETWEEN 1 AND 40)
		AND (bit_depth IS NULL OR bit_depth BETWEEN 1 AND 64)
		AND (sample_rate IS NULL OR sample_rate BETWEEN 1 AND 1536000)
		AND (bitrate IS NULL OR bitrate >= 0)
		AND (track IS NULL OR track BETWEEN 1 AND 999)
		AND (track_total IS NULL OR track_total BETWEEN 1 AND 999)
		AND (disc IS NULL OR disc BETWEEN 1 AND 999)
		AND (disc_total IS NULL OR disc_total BETWEEN 1 AND 999)
		AND (title IS NULL OR octet_length(title) BETWEEN 1 AND 1000)
		AND (artist IS NULL OR octet_length(artist) BETWEEN 1 AND 1000)
		AND (album_artist IS NULL OR octet_length(album_artist) BETWEEN 1 AND 1000)
		AND (album IS NULL OR octet_length(album) BETWEEN 1 AND 1000)
		AND (date IS NULL OR octet_length(date) BETWEEN 1 AND 1000)
		AND (release_id IS NULL OR release_id ~ '^[0-9a-f-]{36}$')
		AND (release_group_id IS NULL OR release_group_id ~ '^[0-9a-f-]{36}$')
		AND (recording_id IS NULL OR recording_id ~ '^[0-9a-f-]{36}$')
		AND (mtime_nsec IS NULL OR mtime_nsec BETWEEN 0 AND 999999999)
		AND (problem IS NULL OR char_length(problem) BETWEEN 1 AND 500))
);

CREATE TABLE music_disk_root (
	root_id         bigint      PRIMARY KEY REFERENCES library_root (id) ON DELETE CASCADE,
	grouped_scan_id bigint      NOT NULL,
	grouped_at      timestamptz NOT NULL DEFAULT now()
);

-- ── A person's answer to filing among their own songs ─────────────

CREATE TABLE music_beside (
	album_id    bigint      NOT NULL REFERENCES music_album (id) ON DELETE CASCADE,
	download_id bigint      NOT NULL REFERENCES download (id) ON DELETE CASCADE,
	how         text        NOT NULL,
	question    text        NOT NULL,
	agreed_by   text,
	agreed_at   timestamptz NOT NULL DEFAULT now(),

	PRIMARY KEY (album_id, download_id),
	CONSTRAINT music_beside_how CHECK (how IN ('beside', 'own')),
	CONSTRAINT music_beside_question CHECK (question ~ '^[0-9a-f]{32}$'),
	CONSTRAINT music_beside_by CHECK (agreed_by IS NULL OR char_length(agreed_by) BETWEEN 1 AND 200)
);

CREATE INDEX music_beside_download ON music_beside (download_id);

ALTER TABLE music_album ADD COLUMN missing_folders text[];
ALTER TABLE music_album ADD COLUMN missing_by text;
ALTER TABLE music_album ADD COLUMN missing_at timestamptz;
ALTER TABLE music_album ADD CONSTRAINT music_album_missing CHECK (missing_folders IS NULL
	OR (cardinality(missing_folders) BETWEEN 1 AND 50 AND array_position(missing_folders, NULL) IS NULL))
	NOT VALID;
ALTER TABLE music_album VALIDATE CONSTRAINT music_album_missing;
ALTER TABLE music_album ADD CONSTRAINT music_album_missing_by CHECK (missing_by IS NULL
	OR char_length(missing_by) BETWEEN 1 AND 200) NOT VALID;
ALTER TABLE music_album VALIDATE CONSTRAINT music_album_missing_by;

-- ── The checks that name how an album and a file came ──────────────

ALTER TABLE music_album DROP CONSTRAINT music_album_added_how;
ALTER TABLE music_album ADD CONSTRAINT music_album_added_how CHECK (added_how IN ('by_hand', 'artist_list', 'follow',
	'request', 'song', 'on_disk', 'import_folder')) NOT VALID;
ALTER TABLE music_album VALIDATE CONSTRAINT music_album_added_how;

ALTER TABLE music_file DROP CONSTRAINT music_file_form;
ALTER TABLE music_file ADD CONSTRAINT music_file_form CHECK (
	char_length(format) BETWEEN 1 AND 20
	AND (codec IS NULL OR char_length(codec) BETWEEN 1 AND 40)
	AND (bit_depth IS NULL OR bit_depth BETWEEN 1 AND 64)
	AND (sample_rate IS NULL OR sample_rate BETWEEN 1 AND 1536000)
	AND (bitrate IS NULL OR bitrate >= 0)
	AND (length_ms IS NULL OR length_ms BETWEEN 0 AND 86399999)
	AND (sha256 IS NULL OR sha256 ~ '^[0-9a-f]{64}$')
	AND tags IN ('pending', 'axis', 'own')
	AND came IN ('import', 'by_hand', 'identify', 'import_folder')
	AND (release_name IS NULL OR char_length(release_name) BETWEEN 1 AND 300)) NOT VALID;
ALTER TABLE music_file VALIDATE CONSTRAINT music_file_form;

-- The history's kinds: those the check has now and those its rows hold,
-- with 'identified', in one order, so that a kind another migration added
-- before this one (stage 5's 'followed' and 'unfollowed') stays, and the
-- check reads the same whichever of the two ran first.  Each quoted
-- literal of the check is a kind, whatever its characters (a digit, a
-- capital, a quote written twice): read whole and written again as it is.
DO $$
DECLARE
	kinds text;
BEGIN
	SELECT string_agg(quote_literal(k), ', ' ORDER BY k COLLATE "C") INTO kinds FROM (
		SELECT replace((regexp_matches(pg_get_constraintdef(c.oid), '''((?:[^'']|'''')*)''', 'g'))[1], '''''', '''')
			AS k
		FROM pg_constraint c WHERE c.conrelid = 'music_event'::regclass AND c.conname = 'music_event_kind'
		UNION SELECT DISTINCT kind FROM music_event
		UNION SELECT 'identified') x;
	ALTER TABLE music_event DROP CONSTRAINT music_event_kind;
	EXECUTE 'ALTER TABLE music_event ADD CONSTRAINT music_event_kind CHECK (kind IN (' || kinds || ')) NOT VALID';
END
$$;
ALTER TABLE music_event VALIDATE CONSTRAINT music_event_kind;

-- ── The artist's folder, at any depth ──────────────────────────────

ALTER TABLE music_artist_folder DROP CONSTRAINT music_artist_folder_name;
ALTER TABLE music_artist_folder ADD CONSTRAINT music_artist_folder_name CHECK (octet_length(folder) BETWEEN 1 AND 1024
	AND folder !~ '[\x01-\x1f]' AND folder !~ '^/' AND folder !~ '/$' AND folder !~ '//'
	AND folder !~ '(^|/)\.\.?(/|$)') NOT VALID;
ALTER TABLE music_artist_folder VALIDATE CONSTRAINT music_artist_folder_name;
