-- 20261226035609_music_follow.sql - a followed artist, and the albums a
-- person removed that the follow must not add again
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 5, design.md section 12.)  Following an artist is
-- a person's choice for each artist, as following an author is in Books; it
-- is not Lidarr's monitored flag:
--
--  - music_follow: one row for each followed artist (a row of
--    meta_music_artist): its mode ('all' adds what a person ticked in the
--    artist's list when it was made, 'new' adds nothing then; after that
--    both add the same), the album types it takes (a bit set over the nine
--    groups of an artist's page, in their order: bit 0 the studio albums,
--    bit 1 the EPs, ... bit 8 the others; 3, the studio albums and the EPs,
--    by default), the format profile and Music folder of the albums it
--    adds, the day it was made (an album is new when its first release is
--    after it), who followed, and what the refresh made of it: when its list
--    was last read (read_at), when it was last tried (tried_at) with how
--    many requests that cost MusicBrainz (tried_requests, which the share of
--    MusicBrainz's requests in an hour is counted from, so that a restart
--    does not forget it), the failures in a row and the last one's reason.
--  - music_follow_skip: an album that a person removed from Axis, for each
--    follow of an artist credited on it; that follow never adds it again.
--  - music_album.follow_id (a column since stage 1a) becomes a foreign key:
--    the follow that added the album, none once the follow ends.
--  - music_event: the kinds 'followed' and 'unfollowed', which name an artist
--    and no album.
--
-- On a live database: music_follow and music_follow_skip are new, so their
-- foreign keys hold writes to meta_music_artist, music_profile,
-- library_root, meta_title and music_follow until the commit.  The foreign
-- key on music_album.follow_id and the changed check of music_event hold an
-- ACCESS EXCLUSIVE lock (no reads, no writes) on that table from the first
-- statement on it to the commit; each VALIDATE reads the whole table while
-- the lock is held (NOT VALID before VALIDATE does not shorten that: both
-- are in this one transaction).  music_event has a row for each thing Axis
-- did for an album, so the lock lasts about as long as reading it twice;
-- music_album has a row for each album.  Nothing is rewritten.  Axis runs
-- its migrations at its start, before it serves or reads a follow.

-- ── A followed artist ───────────────────────────────────────────────

CREATE TABLE music_follow (
	id             bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	artist_id      bigint      NOT NULL REFERENCES meta_music_artist (id) ON DELETE CASCADE,
	mode           text        NOT NULL,
	types          integer     NOT NULL DEFAULT 3,
	profile_id     bigint      NOT NULL REFERENCES music_profile (id) ON DELETE RESTRICT,
	root_id        bigint      REFERENCES library_root (id) ON DELETE SET NULL,
	since          date        NOT NULL DEFAULT current_date,
	by_user        text,
	started_at     timestamptz NOT NULL DEFAULT now(),
	read_at        timestamptz,
	tried_at       timestamptz,
	tried_requests integer     NOT NULL DEFAULT 0,
	failures       integer     NOT NULL DEFAULT 0,
	failed_why     text,

	CONSTRAINT music_follow_artist_unique UNIQUE (artist_id),
	CONSTRAINT music_follow_mode CHECK (mode IN ('all', 'new')),
	CONSTRAINT music_follow_types CHECK (types BETWEEN 1 AND 511),
	CONSTRAINT music_follow_by_user CHECK (by_user IS NULL OR char_length(by_user) BETWEEN 1 AND 200),
	CONSTRAINT music_follow_counts CHECK (tried_requests >= 0 AND failures >= 0),
	CONSTRAINT music_follow_why CHECK (failed_why IS NULL OR char_length(failed_why) BETWEEN 1 AND 1000)
);

CREATE INDEX music_follow_profile ON music_follow (profile_id);
CREATE INDEX music_follow_root ON music_follow (root_id) WHERE root_id IS NOT NULL;
-- The refresh reads the follows least recently read first, and counts the
-- requests of the last hour.
CREATE INDEX music_follow_read ON music_follow (read_at NULLS FIRST, id);
CREATE INDEX music_follow_tried ON music_follow (tried_at) WHERE tried_at IS NOT NULL;

CREATE TABLE music_follow_skip (
	follow_id  bigint      NOT NULL REFERENCES music_follow (id) ON DELETE CASCADE,
	title_id   bigint      NOT NULL REFERENCES meta_title (id) ON DELETE CASCADE,
	skipped_at timestamptz NOT NULL DEFAULT now(),

	PRIMARY KEY (follow_id, title_id)
);

CREATE INDEX music_follow_skip_title ON music_follow_skip (title_id);

-- A MusicBrainz merge of two artists moves the credits of one to the other
-- (axis_meta_music_store_artist()): the follow goes with them, unless the
-- other is followed already.
CREATE FUNCTION music_follow_artist_merge() RETURNS trigger
	LANGUAGE plpgsql AS $$
BEGIN
	IF OLD.artist_id <> NEW.artist_id
	   AND NOT EXISTS (SELECT 1 FROM music_follow WHERE artist_id = NEW.artist_id) THEN
		UPDATE music_follow SET artist_id = NEW.artist_id WHERE artist_id = OLD.artist_id;
	END IF;
	RETURN NULL;
END $$;

CREATE TRIGGER music_follow_follows_merge AFTER UPDATE OF artist_id ON meta_music_credit
	FOR EACH ROW EXECUTE FUNCTION music_follow_artist_merge();

-- ── The albums a follow added ───────────────────────────────────────

ALTER TABLE music_album ADD CONSTRAINT music_album_follow FOREIGN KEY (follow_id)
	REFERENCES music_follow (id) ON DELETE SET NULL NOT VALID;
ALTER TABLE music_album VALIDATE CONSTRAINT music_album_follow;
CREATE INDEX music_album_follow_id ON music_album (follow_id) WHERE follow_id IS NOT NULL;

-- ── The history ─────────────────────────────────────────────────────

ALTER TABLE music_event DROP CONSTRAINT music_event_kind;
ALTER TABLE music_event ADD CONSTRAINT music_event_kind CHECK (kind IN ('added', 'removed', 'changed',
	'release_chosen', 'searched', 'skipped', 'grabbed', 'not_sent', 'failed', 'blocklisted', 'unblocked', 'removal',
	'completed', 'abandoned', 'attention', 'imported', 'upgraded', 'import_blocked', 'import_waiting',
	'import_action', 'followed', 'unfollowed')) NOT VALID;
ALTER TABLE music_event VALIDATE CONSTRAINT music_event_kind;
