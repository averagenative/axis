-- 20261226035609_music_follow.sql - a followed artist, and the albums that
-- a person said no to, which no follow adds again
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
--    adds, the day it was made (the date in UTC: an album is new when its
--    first release is after it), who followed, and what the refresh made of
--    it: when its list was last read (read_at), when it was last tried
--    (tried_at) with how many requests that cost MusicBrainz
--    (tried_requests, which the share of MusicBrainz's requests in an hour
--    is counted from, so that a restart does not forget it), when a read of
--    its own last failed (failed_at: its place at the back of the line, and
--    its retry), the failures in a row that count against it, the first of
--    them (failing_since, which a notice is dated by) and the last one's
--    reason.
--  - music_follow_skip: an album that a person said no to, by removing it
--    from Axis (however it was added) or by leaving it unticked on the list
--    of a follow of all albums; no follow ever adds it again.  It is kept by
--    the release group's MusicBrainz id, for each artist credited on the
--    album, and not by a follow or by Axis's record of the album: it
--    outlives Stop following, a follow made again keeps to it, and when two
--    records of the album merge, the record kept holds every MusicBrainz id
--    of both (axis-meta-store.c), so the id still names it.  Its title key,
--    type group and year hold back a release group that MusicBrainz made of
--    the same album under a new id (a duplicate, or the one it was merged
--    into before Axis has seen the merge).
--  - music_album.follow_id (a column since stage 1a) becomes a foreign key:
--    the follow that added the album, none once the follow ends.
--  - music_event: the kinds 'followed' and 'unfollowed', which name an artist
--    and no album.
--  - meta_music_group.secondary_types takes 'unknown': a secondary type that
--    MusicBrainz gives and Axis does not know, so that an album of it is not
--    taken for a plain studio album (it is among the others).
--  - When two artists turn out to be one (axis_meta_music_store_artist()),
--    the row that goes is deleted after the one kept names its id among its
--    former ids: before it goes, its follow and its skips are the kept
--    artist's (when both are followed, the kept follow takes the albums the
--    other added), whether or not any credit names it.
--
-- On a live database: music_follow and music_follow_skip are new, so their
-- foreign keys hold writes to meta_music_artist, music_profile and
-- library_root until the commit, and the trigger holds writes to
-- meta_music_artist as well.  The foreign key on music_album.follow_id, the
-- changed check of music_event and the changed check of meta_music_group
-- each hold an ACCESS EXCLUSIVE lock (no reads, no writes) on their table
-- from the first statement on it to the commit; each VALIDATE reads the
-- whole table while the lock is held (NOT VALID before VALIDATE does not
-- shorten that: both are in this one transaction).  music_event has a row
-- for each thing Axis did for an album, music_album one for each album, and
-- meta_music_group one for each album Axis has stored, so the locks last
-- about as long as reading them.  Nothing is rewritten.  Axis runs its
-- migrations at its start, before it serves or reads a follow.

-- ── A followed artist ───────────────────────────────────────────────

CREATE TABLE music_follow (
	id             bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	artist_id      bigint      NOT NULL REFERENCES meta_music_artist (id) ON DELETE CASCADE,
	mode           text        NOT NULL,
	types          integer     NOT NULL DEFAULT 3,
	profile_id     bigint      NOT NULL REFERENCES music_profile (id) ON DELETE RESTRICT,
	root_id        bigint      REFERENCES library_root (id) ON DELETE SET NULL,
	since          date        NOT NULL DEFAULT (now() AT TIME ZONE 'UTC')::date,
	by_user        text,
	started_at     timestamptz NOT NULL DEFAULT now(),
	read_at        timestamptz,
	tried_at       timestamptz,
	tried_requests integer     NOT NULL DEFAULT 0,
	failed_at      timestamptz,
	failures       integer     NOT NULL DEFAULT 0,
	failing_since  timestamptz,
	failed_why     text,

	CONSTRAINT music_follow_artist_unique UNIQUE (artist_id),
	CONSTRAINT music_follow_mode CHECK (mode IN ('all', 'new')),
	CONSTRAINT music_follow_types CHECK (types BETWEEN 1 AND 511),
	CONSTRAINT music_follow_by_user CHECK (by_user IS NULL OR char_length(by_user) BETWEEN 1 AND 200),
	CONSTRAINT music_follow_counts CHECK (tried_requests >= 0 AND failures >= 0),
	CONSTRAINT music_follow_failing CHECK ((failures = 0) = (failing_since IS NULL)),
	CONSTRAINT music_follow_why CHECK (failed_why IS NULL OR char_length(failed_why) BETWEEN 1 AND 1000)
);

CREATE INDEX music_follow_profile ON music_follow (profile_id);
CREATE INDEX music_follow_root ON music_follow (root_id) WHERE root_id IS NOT NULL;
-- The refresh reads first the follows read least recently (a read of its
-- own that failed counts as a turn), and counts the requests of the last
-- hour.
CREATE INDEX music_follow_turn ON music_follow ((greatest(read_at, failed_at)) NULLS FIRST, id);
CREATE INDEX music_follow_tried ON music_follow (tried_at) WHERE tried_at IS NOT NULL;

-- ── The albums a person said no to ──────────────────────────────────

CREATE TABLE music_follow_skip (
	artist_id   bigint      NOT NULL REFERENCES meta_music_artist (id) ON DELETE CASCADE,
	mbid        text        NOT NULL,
	-- The album's title as compared (axis_release_title_key()), its type
	-- group (a bit of music_follow.types) and the year of its first release.
	name_key    text        NOT NULL,
	album_group smallint    NOT NULL,
	first_year  integer,
	how         text        NOT NULL,
	by_user     text,
	skipped_at  timestamptz NOT NULL DEFAULT now(),

	PRIMARY KEY (artist_id, mbid),
	CONSTRAINT music_follow_skip_mbid CHECK (char_length(mbid) = 36),
	CONSTRAINT music_follow_skip_key CHECK (char_length(name_key) <= 1000),
	CONSTRAINT music_follow_skip_group CHECK (album_group BETWEEN 0 AND 8),
	CONSTRAINT music_follow_skip_how CHECK (how IN ('removed', 'unticked')),
	CONSTRAINT music_follow_skip_by_user CHECK (by_user IS NULL OR char_length(by_user) BETWEEN 1 AND 200)
);

-- A release group is weighed by each of its ids, whoever's skip it is.
CREATE INDEX music_follow_skip_mbid ON music_follow_skip (mbid);

-- A MusicBrainz merge of two artists deletes the row of the one that goes
-- once the one kept holds its id among its former ids
-- (axis_meta_music_store_artist()): its skips and its follow go to the one
-- kept first.  When both are followed, the kept follow stays as it is and
-- takes the albums the other added; the other ends with its row.
CREATE FUNCTION music_follow_artist_gone() RETURNS trigger
	LANGUAGE plpgsql AS $$
DECLARE
	kept_artist bigint;
	kept_follow bigint;
BEGIN
	SELECT id INTO kept_artist FROM meta_music_artist
		WHERE id <> OLD.id AND former_mbids @> ARRAY[OLD.mbid] ORDER BY id LIMIT 1;
	IF kept_artist IS NULL THEN
		RETURN OLD;
	END IF;
	INSERT INTO music_follow_skip (artist_id, mbid, name_key, album_group, first_year, how, by_user, skipped_at)
		SELECT kept_artist, mbid, name_key, album_group, first_year, how, by_user, skipped_at
		FROM music_follow_skip WHERE artist_id = OLD.id ON CONFLICT DO NOTHING;
	SELECT id INTO kept_follow FROM music_follow WHERE artist_id = kept_artist;
	IF kept_follow IS NULL THEN
		UPDATE music_follow SET artist_id = kept_artist WHERE artist_id = OLD.id;
	ELSE
		UPDATE music_album SET follow_id = kept_follow
			WHERE follow_id IN (SELECT id FROM music_follow WHERE artist_id = OLD.id);
	END IF;
	RETURN OLD;
END $$;

CREATE TRIGGER music_follow_artist_merge BEFORE DELETE ON meta_music_artist
	FOR EACH ROW EXECUTE FUNCTION music_follow_artist_gone();

-- ── The albums a follow added ───────────────────────────────────────

ALTER TABLE music_album ADD CONSTRAINT music_album_follow FOREIGN KEY (follow_id)
	REFERENCES music_follow (id) ON DELETE SET NULL NOT VALID;
ALTER TABLE music_album VALIDATE CONSTRAINT music_album_follow;
CREATE INDEX music_album_follow_id ON music_album (follow_id) WHERE follow_id IS NOT NULL;

-- ── A secondary type that Axis does not know ────────────────────────

ALTER TABLE meta_music_group DROP CONSTRAINT meta_music_group_secondary;
ALTER TABLE meta_music_group ADD CONSTRAINT meta_music_group_secondary CHECK (cardinality(secondary_types) <= 12
	AND secondary_types <@ ARRAY['compilation', 'soundtrack', 'spokenword', 'interview', 'audiobook',
	'audio drama', 'live', 'remix', 'dj-mix', 'mixtape/street', 'demo', 'field recording', 'unknown']::text[])
	NOT VALID;
ALTER TABLE meta_music_group VALIDATE CONSTRAINT meta_music_group_secondary;

-- ── The history ─────────────────────────────────────────────────────

ALTER TABLE music_event DROP CONSTRAINT music_event_kind;
ALTER TABLE music_event ADD CONSTRAINT music_event_kind CHECK (kind IN ('added', 'removed', 'changed',
	'release_chosen', 'searched', 'skipped', 'grabbed', 'not_sent', 'failed', 'blocklisted', 'unblocked', 'removal',
	'completed', 'abandoned', 'attention', 'imported', 'upgraded', 'import_blocked', 'import_waiting',
	'import_action', 'followed', 'unfollowed')) NOT VALID;
ALTER TABLE music_event VALIDATE CONSTRAINT music_event_kind;
