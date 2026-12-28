-- 20261228145728_music_tags.sql - what Fix tags compared: the plans of albums'
-- tags, and the fields a person keeps
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 6, task 8.3; design.md section 13, The record.)
-- A comparison reads the tags of an album's files, writes no file, and keeps
-- here what a write would change.  A person reads it as the album's plan.
-- The comparison of an album (axis-music-fix-compare.c, task 8.4) fills them.
--
--  - music_tag_plan: one comparison: what it covers (an album, an artist, a
--    library folder, or every album in scope), who asked for it, and the
--    groups of fields kept for every album when it was made.  Its counts are
--    not stored: they are counted from the rows below.
--  - music_tag_album: an album of it: its place, its release, by which rule
--    that release is certain (certain_by; NULL: it is not), the releases its
--    files may be (candidates) and whether those are all
--    (candidates_whole), and the groups kept.  'to_compare' until its files
--    are read, so that a comparison cut short goes on where it was.  A disk
--    that does not read, or another fault of the system, leaves it so, with
--    what was wrong (error), how often it was tried (tries) and when it is
--    tried again (try_at); after the last try it is 'failed'.  begun_at is
--    set while its files are read: one still set when the comparison's job
--    starts again is of an album in which Axis ended, which counts as a try.
--  - music_tag_file: a file of it: the song and the track, the path, the
--    file's identity as it was read (inode, size, times, links, mode, owner,
--    group), the SHA-256 of its tag region, its kind and its old tags, its
--    length and its track's, the fields kept, the values a run would write
--    (fields: from the comparison, never read again from MusicBrainz), or the
--    code of the reason it is left as it is.
--  - music_tag_change: one frame or comment of a file: the field, its group
--    and its key, what a write does to it, the value now (before, NULL when it
--    cannot be decoded) with its bytes, and the value after.  A text holds no
--    NUL: whoever writes a row puts something else between a list's values.
--  - music_album.tags_keep: the groups kept for the album ("Keep as it is");
--    tags_skipped: it is left out of every run ("Skip this album").
--  - music_event.kind: 'tags_written', 'tags_put_back', 'tags_undone' and
--    'files_replaced', added to the kinds the check has.
--
-- A music_file, track, library_file or release that is deleted leaves its
-- column empty in a plan.  Such a row is never current, also when the song has
-- no track now either: whoever reads it takes an empty one as changed.
--
-- What a run records of its writes is not here: the columns and the states of
-- a run come with it (task 8.7).
--
-- On a live database: the file runs in one transaction.  The new tables'
-- foreign keys hold writes (SHARE ROW EXCLUSIVE) to music_album, music_file,
-- library_file, library_root, meta_music_artist, meta_music_release and
-- meta_music_track until the commit; the new tables are empty, so nothing is
-- read for them.  The change of music_album holds ACCESS EXCLUSIVE on it: its
-- columns have constant defaults, so nothing is rewritten, and the check reads
-- one row for each album.  The history's rows are read twice: for the kinds
-- they hold, and to check them against the new list.  Axis runs its migrations
-- at its start, before it serves or imports, so only another program reading
-- these tables waits.

-- ── What a person keeps ──────────────────────────────────────────────

ALTER TABLE music_album
	ADD COLUMN tags_keep    text[]  NOT NULL DEFAULT '{}',
	ADD COLUMN tags_skipped boolean NOT NULL DEFAULT false,
	ADD CONSTRAINT music_album_tags_keep CHECK (tags_keep <@ ARRAY['title', 'artist', 'album_artist', 'album',
		'track', 'disc', 'date', 'original_date', 'release', 'compilation'] AND cardinality(tags_keep) <= 10);

-- ── A comparison, and its albums ─────────────────────────────────────

CREATE TABLE music_tag_plan (
	id          bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	scope       text        NOT NULL,
	album_id    bigint      REFERENCES music_album (id) ON DELETE CASCADE,
	artist_id   bigint      REFERENCES meta_music_artist (id) ON DELETE SET NULL,
	root_id     bigint      REFERENCES library_root (id) ON DELETE SET NULL,
	-- What it covers, as its page says it: the artist or the folder may be
	-- gone later.
	label       text        NOT NULL,
	state       text        NOT NULL DEFAULT 'comparing',
	keep        text[]      NOT NULL DEFAULT '{}',
	made_by     text        NOT NULL,
	made_at     timestamptz NOT NULL DEFAULT now(),
	compared_at timestamptz,

	CONSTRAINT music_tag_plan_scope CHECK (scope IN ('album', 'artist', 'folder', 'all')
		AND (scope = 'album') = (album_id IS NOT NULL)
		AND (scope = 'artist' OR artist_id IS NULL)
		AND (scope = 'folder' OR root_id IS NULL)),
	CONSTRAINT music_tag_plan_state CHECK (state IN ('comparing', 'ready', 'superseded')
		AND (state <> 'ready' OR compared_at IS NOT NULL)
		AND (state <> 'comparing' OR compared_at IS NULL)),
	CONSTRAINT music_tag_plan_keep CHECK (keep <@ ARRAY['title', 'artist', 'album_artist', 'album', 'track', 'disc',
		'date', 'original_date', 'release', 'compilation'] AND cardinality(keep) <= 10),
	CONSTRAINT music_tag_plan_texts CHECK (char_length(label) BETWEEN 1 AND 600
		AND char_length(made_by) BETWEEN 1 AND 200)
);

CREATE INDEX music_tag_plan_album ON music_tag_plan (album_id) WHERE album_id IS NOT NULL;
CREATE INDEX music_tag_plan_artist ON music_tag_plan (artist_id) WHERE artist_id IS NOT NULL;
CREATE INDEX music_tag_plan_root ON music_tag_plan (root_id) WHERE root_id IS NOT NULL;

CREATE TABLE music_tag_album (
	id               bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	plan_id          bigint      NOT NULL REFERENCES music_tag_plan (id) ON DELETE CASCADE,
	album_id         bigint      NOT NULL REFERENCES music_album (id) ON DELETE CASCADE,
	place            integer     NOT NULL,
	state            text        NOT NULL DEFAULT 'to_compare',
	reason           text,
	release_id       bigint      REFERENCES meta_music_release (id) ON DELETE SET NULL,
	certain_by       text,
	candidates       bigint[]    NOT NULL DEFAULT '{}',
	candidates_whole boolean     NOT NULL DEFAULT false,
	keep             text[]      NOT NULL DEFAULT '{}',
	compared_at      timestamptz,
	tries            integer     NOT NULL DEFAULT 0,
	try_at           timestamptz,
	error            text,
	begun_at         timestamptz,

	CONSTRAINT music_tag_album_unique UNIQUE (plan_id, album_id),
	CONSTRAINT music_tag_album_place UNIQUE (plan_id, place),
	CONSTRAINT music_tag_album_state CHECK (state IN ('to_compare', 'planned', 'left', 'skipped', 'failed')
		AND (state IN ('to_compare', 'failed')) = (compared_at IS NULL)
		AND (state = 'left') = (reason IS NOT NULL)
		AND (reason IS NULL OR reason ~ '^[a-z0-9_]{1,40}$')),
	CONSTRAINT music_tag_album_tries CHECK (tries >= 0 AND (error IS NULL OR char_length(error) BETWEEN 1 AND 1000)
		AND (state = 'to_compare' OR (try_at IS NULL AND begun_at IS NULL))
		AND (state = 'to_compare' OR (state = 'failed') = (error IS NOT NULL))),
	-- 'person' (chosen on the album's page), 'files' (their release id),
	-- 'only_fit' (nothing else fits them) or 'edition_other' (taken as
	-- another edition than the one their tags name).
	CONSTRAINT music_tag_album_certain CHECK (certain_by IS NULL OR certain_by IN ('person', 'files', 'only_fit',
		'edition_other')),
	-- (At most 50 that recognition recorded, and the matched one.)
	CONSTRAINT music_tag_album_candidates CHECK (cardinality(candidates) <= 51
		AND array_position(candidates, NULL) IS NULL),
	CONSTRAINT music_tag_album_keep CHECK (keep <@ ARRAY['title', 'artist', 'album_artist', 'album', 'track', 'disc',
		'date', 'original_date', 'release', 'compilation'] AND cardinality(keep) <= 10)
);

-- (The next album of a comparison: the place of those compared is not read.)
CREATE INDEX music_tag_album_next ON music_tag_album (plan_id, place) WHERE state = 'to_compare';
CREATE INDEX music_tag_album_album ON music_tag_album (album_id);
CREATE INDEX music_tag_album_release ON music_tag_album (release_id) WHERE release_id IS NOT NULL;

-- ── Its files ────────────────────────────────────────────────────────

CREATE TABLE music_tag_file (
	id              bigint  GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	tag_album_id    bigint  NOT NULL REFERENCES music_tag_album (id) ON DELETE CASCADE,
	music_file_id   bigint  REFERENCES music_file (id) ON DELETE SET NULL,
	track_id        bigint  REFERENCES meta_music_track (id) ON DELETE SET NULL,
	library_file_id bigint  REFERENCES library_file (id) ON DELETE SET NULL,
	root_id         bigint  REFERENCES library_root (id) ON DELETE SET NULL,
	-- As library_file has it: a name that is not UTF-8 is escaped.
	rel_path        text    COLLATE "C" NOT NULL,
	-- 'changes' (a write would change a field), 'matches' (none) or 'left'
	-- (as it is, for the reason).
	verdict         text    NOT NULL,
	reason          text,
	-- As it was read; empty for a file that could not be looked at.  The
	-- inode is a signed 64-bit number of the same bits, as library_file's.
	inode           bigint,
	size            bigint,
	mtime_sec       bigint,
	mtime_nsec      integer,
	ctime_sec       bigint,
	ctime_nsec      integer,
	nlink           bigint,
	mode            integer,
	uid             bigint,
	gid             bigint,
	region_sum      text,
	audio           text,
	id3_version     text,
	id3v1           boolean NOT NULL DEFAULT false,
	apev2           boolean NOT NULL DEFAULT false,
	apev2_keys      text[]  NOT NULL DEFAULT '{}',
	selinux         text,
	selinux_differs boolean NOT NULL DEFAULT false,
	length_ms       integer,
	track_length_ms integer,
	outlier         boolean NOT NULL DEFAULT false,
	kept            text[]  NOT NULL DEFAULT '{}',
	fields          jsonb,

	CONSTRAINT music_tag_file_unique UNIQUE (tag_album_id, music_file_id),
	CONSTRAINT music_tag_file_path CHECK (octet_length(rel_path) BETWEEN 1 AND 16384),
	CONSTRAINT music_tag_file_verdict CHECK (verdict IN ('changes', 'matches', 'left')
		AND (verdict = 'left') = (reason IS NOT NULL)
		AND (reason IS NULL OR reason ~ '^[a-z0-9_]{1,40}$')),
	-- A file to write has all that a run checks it by.
	CONSTRAINT music_tag_file_read CHECK (verdict = 'left' OR (inode IS NOT NULL AND size IS NOT NULL
		AND mtime_sec IS NOT NULL AND mtime_nsec IS NOT NULL AND ctime_sec IS NOT NULL AND ctime_nsec IS NOT NULL
		AND nlink IS NOT NULL AND mode IS NOT NULL AND uid IS NOT NULL AND gid IS NOT NULL
		AND region_sum IS NOT NULL AND audio IS NOT NULL AND fields IS NOT NULL)),
	CONSTRAINT music_tag_file_stat CHECK (size >= 0 AND nlink >= 0 AND mtime_nsec BETWEEN 0 AND 999999999
		AND ctime_nsec BETWEEN 0 AND 999999999 AND mode BETWEEN 0 AND 4095 AND uid BETWEEN 0 AND 4294967295
		AND gid BETWEEN 0 AND 4294967295),
	CONSTRAINT music_tag_file_region CHECK (region_sum ~ '^[0-9a-f]{64}$'),
	CONSTRAINT music_tag_file_kind CHECK ((audio IS NULL OR audio IN ('mp3', 'flac'))
		AND (id3_version IS NULL OR (audio IS NOT DISTINCT FROM 'mp3'
			AND id3_version IN ('none', '2.2', '2.3', '2.4')))
		AND (apev2 OR apev2_keys = '{}') AND cardinality(apev2_keys) <= 100),
	CONSTRAINT music_tag_file_selinux CHECK (char_length(selinux) BETWEEN 1 AND 1000),
	CONSTRAINT music_tag_file_lengths CHECK (length_ms BETWEEN 0 AND 86399999 AND track_length_ms >= 0),
	CONSTRAINT music_tag_file_kept CHECK (cardinality(kept) <= 64 AND array_position(kept, NULL) IS NULL),
	CONSTRAINT music_tag_file_fields CHECK (jsonb_typeof(fields) = 'object' AND octet_length(fields::text) <= 262144)
);

CREATE INDEX music_tag_file_song ON music_tag_file (music_file_id) WHERE music_file_id IS NOT NULL;
CREATE INDEX music_tag_file_track ON music_tag_file (track_id) WHERE track_id IS NOT NULL;
CREATE INDEX music_tag_file_file ON music_tag_file (library_file_id) WHERE library_file_id IS NOT NULL;
CREATE INDEX music_tag_file_root ON music_tag_file (root_id) WHERE root_id IS NOT NULL;

-- ── What a write changes in a file ───────────────────────────────────

CREATE TABLE music_tag_change (
	id           bigint  GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	tag_file_id  bigint  NOT NULL REFERENCES music_tag_file (id) ON DELETE CASCADE,
	field        text    NOT NULL,
	field_group  text    NOT NULL,
	-- The frame or comment as the writer names it ("TIT2", "TXXX:" and its
	-- description, "TITLE"), and which of those of one key it is.
	key          text    NOT NULL,
	place        integer NOT NULL DEFAULT 0,
	-- 'style': changed in style only.  'same': left as it is.
	action       text    NOT NULL,
	why          text,
	before       text,
	before_bytes bytea,
	after        text,

	CONSTRAINT music_tag_change_unique UNIQUE (tag_file_id, key, place),
	CONSTRAINT music_tag_change_names CHECK (field ~ '^[a-z_]{1,40}$' AND char_length(key) BETWEEN 1 AND 200
		AND place >= 0 AND (why IS NULL OR why ~ '^[a-z0-9_]{1,40}$')),
	CONSTRAINT music_tag_change_group CHECK (field_group IN ('title', 'artist', 'album_artist', 'album', 'track',
		'disc', 'date', 'original_date', 'release', 'compilation')),
	-- What a write takes out or replaces has its bytes, also where it cannot
	-- be decoded: an undo reads them.  A value with no old one at its place
	-- is 'added', not 'changed', and an old one with no value after it is
	-- 'removed'.
	CONSTRAINT music_tag_change_action CHECK (CASE action
		WHEN 'added' THEN before IS NULL AND before_bytes IS NULL AND after IS NOT NULL
		WHEN 'removed' THEN before_bytes IS NOT NULL AND after IS NULL
		WHEN 'changed' THEN before_bytes IS NOT NULL AND after IS NOT NULL
		WHEN 'style' THEN before IS NOT NULL AND before_bytes IS NOT NULL AND after IS NOT NULL
		WHEN 'kept' THEN true
		WHEN 'same' THEN true
		ELSE false END),
	CONSTRAINT music_tag_change_sizes CHECK (octet_length(before) <= 65536 AND octet_length(before_bytes) <= 16384
		AND octet_length(after) <= 65536)
);

-- ── The album's history ──────────────────────────────────────────────

-- (The kinds the check has now and those its rows hold, with the new ones, as
-- 20261227020000_music_import_folder.sql does it.)
DO $$
DECLARE
	kinds text;
BEGIN
	SELECT string_agg(quote_literal(k), ', ' ORDER BY k COLLATE "C") INTO kinds FROM (
		SELECT replace((regexp_matches(pg_get_constraintdef(c.oid), '''((?:[^'']|'''')*)''', 'g'))[1], '''''', '''')
			AS k
		FROM pg_constraint c WHERE c.conrelid = 'music_event'::regclass AND c.conname = 'music_event_kind'
		UNION SELECT DISTINCT kind FROM music_event
		UNION SELECT unnest(ARRAY['tags_written', 'tags_put_back', 'tags_undone', 'files_replaced'])) x;
	ALTER TABLE music_event DROP CONSTRAINT music_event_kind;
	EXECUTE 'ALTER TABLE music_event ADD CONSTRAINT music_event_kind CHECK (kind IN (' || kinds || ')) NOT VALID';
END
$$;
ALTER TABLE music_event VALIDATE CONSTRAINT music_event_kind;
