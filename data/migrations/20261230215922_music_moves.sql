-- 20261230215922_music_moves.sql - albums moved to the names of the naming choice:
-- the plans, a person's yes to them, and the journal of each move
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 8, task 8.12; design.md section 13, Names and
-- folders.)  Nothing here is made but by a person: a plan at their asking, a
-- run at their yes to what the plan's page showed.
--
--  - music_move_plan: what one plan covers (an album, an artist, a library
--    folder, or every album), the naming choice it was made by, and who asked.
--  - music_move_run: one yes: the albums of a plan to move, or (undo) of a run
--    to move back.  One at a time in the whole of Axis.
--  - music_move_album: an album of a plan or of an undo: its folder now and
--    after, and what came of it.  'to_look' until its folder was read; 'same':
--    it has its names; 'left': it is left as it is, for the reason; 'planned';
--    then, in a run, 'moving', 'putting_back' (an error: each move back),
--    'tidying' (its new names are recorded; emptied folders go and the media
--    servers are told), and at its end 'moved', 'put_back', 'not_moved'
--    (nothing of it was touched) or 'part_moved'.  folder_stays says why its
--    folder is not moved while its files get their names in it.
--  - music_move_file: a thing of the album: a folder or a file, which the plan
--    lists and the run moves.  A folder: the 'artist' folder an album is in,
--    the 'album' folder, a 'disc' folder in it.  A file: a 'song', a 'lyrics'
--    file named as one, or one 'beside' them, which has no move of its own.
--    Each is in another thing (in_from before, in_to after; NULL: the library
--    folder itself), so that a file's path follows its folder's.  name_from and
--    name_to are as library_file has names (escaped where not UTF-8); an
--    'artist' folder's may be a path, and so may that of a file beside the songs,
--    in a folder that no song is in.
--
--    The journal is the row itself: at_name says at which of its names the
--    thing is, going is written before each rename and says to which it goes,
--    and is empty again after.  Which name a thing has after a crash is read
--    from the disk, by inode, size and modification time.  The temporary name
--    is the row's own number, 3 x 10^18 above it (AXIS_MUSIC_MOVE_TEMP_BASE),
--    so that no other thing ever has it.
--    made: the run makes this folder ('none' until it exists).  empties: the
--    run takes everything out of this folder, which then goes if it holds
--    nothing ('gone').
--  - music_event.kind: 'renamed' and 'rename_undone', added to the kinds that
--    the check has.
--
-- On a live database: the file runs in one transaction.  The new tables'
-- foreign keys hold writes (SHARE ROW EXCLUSIVE) to music_album, music_file,
-- library_file, library_root, volume and meta_music_artist until the commit;
-- the new tables are empty, so nothing is read for them.  The history's rows
-- are read twice: for the kinds they hold, and to check them against the new
-- list.  Axis runs its migrations at its start, before it serves or imports.

CREATE TABLE music_move_plan (
	id        bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	scope     text        NOT NULL,
	album_id  bigint      REFERENCES music_album (id) ON DELETE CASCADE,
	artist_id bigint      REFERENCES meta_music_artist (id) ON DELETE SET NULL,
	root_id   bigint      REFERENCES library_root (id) ON DELETE SET NULL,
	label     text        NOT NULL,
	naming    text        NOT NULL,
	state     text        NOT NULL DEFAULT 'making',
	made_by   text        NOT NULL,
	made_at   timestamptz NOT NULL DEFAULT now(),
	ready_at  timestamptz,

	CONSTRAINT music_move_plan_scope CHECK (scope IN ('album', 'artist', 'folder', 'all')
		AND (scope = 'album') = (album_id IS NOT NULL)
		AND (scope = 'artist' OR artist_id IS NULL)
		AND (scope = 'folder' OR root_id IS NULL)),
	CONSTRAINT music_move_plan_naming CHECK (naming IN ('album-year', 'artist-year-album', 'year-album', 'album')),
	CONSTRAINT music_move_plan_state CHECK (state IN ('making', 'ready') AND (state = 'ready') = (ready_at IS NOT NULL)),
	CONSTRAINT music_move_plan_texts CHECK (char_length(label) BETWEEN 1 AND 600
		AND char_length(made_by) BETWEEN 1 AND 200)
);

CREATE INDEX music_move_plan_album ON music_move_plan (album_id) WHERE album_id IS NOT NULL;
CREATE INDEX music_move_plan_artist ON music_move_plan (artist_id) WHERE artist_id IS NOT NULL;
CREATE INDEX music_move_plan_root ON music_move_plan (root_id) WHERE root_id IS NOT NULL;
CREATE INDEX music_move_plan_making ON music_move_plan (id) WHERE state = 'making';

CREATE TABLE music_move_run (
	id           bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	plan_id      bigint      NOT NULL REFERENCES music_move_plan (id) ON DELETE CASCADE,
	undo         boolean     NOT NULL DEFAULT false,
	of_run       bigint      REFERENCES music_move_run (id) ON DELETE CASCADE,
	state        text        NOT NULL DEFAULT 'active',
	stop_asked   boolean     NOT NULL DEFAULT false,
	stop_by      text,
	confirmed_by text        NOT NULL,
	confirmed_at timestamptz NOT NULL DEFAULT now(),
	ended_at     timestamptz,
	-- What it waits for, in words, and until when.
	waits_for    text,
	wait_until   timestamptz,

	CONSTRAINT music_move_run_undo CHECK (undo = (of_run IS NOT NULL)),
	CONSTRAINT music_move_run_state CHECK (state IN ('active', 'stopped', 'done')
		AND (state = 'active') = (ended_at IS NULL)
		AND (state <> 'stopped' OR stop_asked)),
	CONSTRAINT music_move_run_texts CHECK (char_length(confirmed_by) BETWEEN 1 AND 200
		AND char_length(stop_by) BETWEEN 1 AND 200 AND char_length(waits_for) BETWEEN 1 AND 1000)
);

CREATE UNIQUE INDEX music_move_run_active ON music_move_run ((true)) WHERE state = 'active';
CREATE INDEX music_move_run_plan ON music_move_run (plan_id);
CREATE INDEX music_move_run_of ON music_move_run (of_run) WHERE of_run IS NOT NULL;

CREATE TABLE music_move_album (
	id           bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	plan_id      bigint      NOT NULL REFERENCES music_move_plan (id) ON DELETE CASCADE,
	run_id       bigint      REFERENCES music_move_run (id) ON DELETE CASCADE,
	-- An undo's: the album of the run that it takes back.
	undo_of      bigint      UNIQUE REFERENCES music_move_album (id) ON DELETE CASCADE,
	album_id     bigint      NOT NULL REFERENCES music_album (id) ON DELETE CASCADE,
	place        integer     NOT NULL,
	state        text        NOT NULL DEFAULT 'to_look',
	reason       text,
	said         text,
	root_id      bigint      REFERENCES library_root (id) ON DELETE SET NULL,
	volume_id    bigint      REFERENCES volume (id) ON DELETE SET NULL,
	folder_from  text        COLLATE "C",
	folder_to    text        COLLATE "C",
	folder_stays text,
	-- The choice that its folder's name follows now, where it follows one.
	follows      text,
	tries        integer     NOT NULL DEFAULT 0,
	try_at       timestamptz,
	-- The row of music_artist_folder that the run added, which an undo of it
	-- takes away again.
	artist_added boolean     NOT NULL DEFAULT false,
	looked_at    timestamptz,
	began_at     timestamptz,
	ended_at     timestamptz,

	CONSTRAINT music_move_album_state CHECK (state IN ('to_look', 'same', 'left', 'planned', 'moving', 'putting_back',
		'tidying', 'moved', 'put_back', 'not_moved', 'part_moved')
		AND (state NOT IN ('left', 'put_back', 'not_moved', 'part_moved', 'putting_back') OR reason IS NOT NULL)
		AND (reason IS NULL OR reason ~ '^[a-z0-9_]{1,40}$')
		AND (state NOT IN ('moving', 'putting_back', 'tidying', 'moved', 'put_back', 'not_moved', 'part_moved')
			OR run_id IS NOT NULL)
		AND (undo_of IS NULL OR run_id IS NOT NULL)),
	CONSTRAINT music_move_album_planned CHECK (state IN ('to_look', 'same', 'left', 'not_moved')
		OR (folder_from IS NOT NULL AND folder_to IS NOT NULL)),
	CONSTRAINT music_move_album_folders CHECK (octet_length(folder_from) BETWEEN 1 AND 16384
		AND octet_length(folder_to) BETWEEN 1 AND 16384
		AND (folder_stays IS NULL OR folder_stays ~ '^[a-z0-9_]{1,40}$')),
	CONSTRAINT music_move_album_texts CHECK (char_length(said) BETWEEN 1 AND 1000 AND tries >= 0
		AND (follows IS NULL OR follows IN ('album-year', 'artist-year-album', 'year-album', 'album')))
);

CREATE UNIQUE INDEX music_move_album_once ON music_move_album (plan_id, album_id) WHERE undo_of IS NULL;
CREATE INDEX music_move_album_place ON music_move_album (plan_id, place);
CREATE INDEX music_move_album_album ON music_move_album (album_id);
CREATE INDEX music_move_album_run ON music_move_album (run_id) WHERE run_id IS NOT NULL;
CREATE INDEX music_move_album_root ON music_move_album (root_id) WHERE root_id IS NOT NULL;
CREATE INDEX music_move_album_volume ON music_move_album (volume_id) WHERE volume_id IS NOT NULL;
CREATE INDEX music_move_album_hand ON music_move_album (id) WHERE state IN ('moving', 'putting_back', 'tidying',
	'part_moved');

CREATE TABLE music_move_file (
	id              bigint  GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	move_album_id   bigint  NOT NULL REFERENCES music_move_album (id) ON DELETE CASCADE,
	kind            text    NOT NULL,
	place           integer NOT NULL,
	in_from         bigint  REFERENCES music_move_file (id) ON DELETE CASCADE,
	in_to           bigint  REFERENCES music_move_file (id) ON DELETE CASCADE,
	name_from       text    COLLATE "C" NOT NULL,
	name_to         text    COLLATE "C" NOT NULL,
	library_file_id bigint  REFERENCES library_file (id) ON DELETE SET NULL,
	music_file_id   bigint  REFERENCES music_file (id) ON DELETE SET NULL,
	made            boolean NOT NULL DEFAULT false,
	empties         boolean NOT NULL DEFAULT false,
	-- It goes by way of its temporary name.
	by_temp         boolean NOT NULL DEFAULT false,
	temp_name       text    COLLATE "C" GENERATED ALWAYS AS ('.axis-partial-' ||
		(3000000000000000000 + id)::text) STORED,
	-- The inode is a signed 64-bit number of the same bits, as library_file's.
	inode           bigint,
	size            bigint,
	mtime_ns        bigint,
	at_name         text    NOT NULL DEFAULT 'from',
	going           text,
	-- What a person should know of it ("names_songs": a cue sheet or a
	-- playlist that names songs by their old names).
	note            text,

	CONSTRAINT music_move_file_place UNIQUE (move_album_id, place),
	CONSTRAINT music_move_file_kind CHECK (kind IN ('artist', 'album', 'disc', 'song', 'lyrics', 'beside')),
	CONSTRAINT music_move_file_names CHECK (octet_length(name_from) BETWEEN 1 AND 16384
		AND octet_length(name_to) BETWEEN 1 AND 16384
		AND (kind IN ('artist', 'beside') OR (name_from !~ '/' AND name_to !~ '/'))),
	CONSTRAINT music_move_file_folders CHECK (kind IN ('artist', 'album', 'disc') OR (NOT made AND NOT empties)),
	CONSTRAINT music_move_file_known CHECK ((made AND at_name IN ('none', 'gone')) OR inode IS NOT NULL),
	CONSTRAINT music_move_file_stat CHECK (size >= 0),
	CONSTRAINT music_move_file_at CHECK (at_name IN ('none', 'from', 'temp', 'to', 'lost', 'gone')
		AND (at_name <> 'none' OR made)
		AND (going IS NULL OR going IN ('from', 'temp', 'to'))),
	CONSTRAINT music_move_file_note CHECK (note ~ '^[a-z0-9_]{1,40}$')
);

CREATE INDEX music_move_file_in_from ON music_move_file (in_from) WHERE in_from IS NOT NULL;
CREATE INDEX music_move_file_in_to ON music_move_file (in_to) WHERE in_to IS NOT NULL;
CREATE INDEX music_move_file_library ON music_move_file (library_file_id) WHERE library_file_id IS NOT NULL;
CREATE INDEX music_move_file_song ON music_move_file (music_file_id) WHERE music_file_id IS NOT NULL;

-- ── The album's history ──────────────────────────────────────────────

-- (The kinds the check has now and those its rows hold, with the new ones, as
-- 20261228145728_music_tags.sql does it.)
DO $$
DECLARE
	kinds text;
BEGIN
	SELECT string_agg(quote_literal(k), ', ' ORDER BY k COLLATE "C") INTO kinds FROM (
		SELECT replace((regexp_matches(pg_get_constraintdef(c.oid), '''((?:[^'']|'''')*)''', 'g'))[1], '''''', '''')
			AS k
		FROM pg_constraint c WHERE c.conrelid = 'music_event'::regclass AND c.conname = 'music_event_kind'
		UNION SELECT DISTINCT kind FROM music_event
		UNION SELECT unnest(ARRAY['renamed', 'rename_undone'])) x;
	ALTER TABLE music_event DROP CONSTRAINT music_event_kind;
	EXECUTE 'ALTER TABLE music_event ADD CONSTRAINT music_event_kind CHECK (kind IN (' || kinds || ')) NOT VALID';
END
$$;
ALTER TABLE music_event VALIDATE CONSTRAINT music_event_kind;
