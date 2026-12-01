-- 0096_profile_wait.sql - when a film or an episode became wanted, for a
-- quality profile's waits; and the search outcome "waiting"
-- (profile-wait-then-settle)
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- The number is provisional: another branch that is not merged yet holds
-- 0096 too.  Whichever merges second takes the next number (the file renamed
-- and `make schema-manifest` run again).  Nothing here relies on that
-- branch's objects.
--
-- A quality profile may wait before it takes a lower quality: 2160p at once,
-- 1080p after 14 days, 720p after 45.  The days count from the later of
-- when the title became wanted in Axis and its release.  The first is
-- written here:
--
--   movie.wanted_at, series_episode.wanted_at  when the film or the episode
--     became wanted: when its row was written, and again each time its
--     monitoring is switched on (by the trigger below, so that every way of
--     switching it, one at a time or a season or a series at once, stamps
--     it).  Rows from before keep NULL, which reads as added_at: when they
--     were added is all that is known.  Adding the columns with no default
--     and setting the default after rewrites no row.
--
-- A search that found releases accepted only once the profile's wait is
-- over, and none accepted now, ends "waiting": the title is wanted, not one
-- that needs attention.  The outcome checks are dropped and added again NOT
-- VALID, then validated, which reads the tables without blocking writes.

ALTER TABLE movie ADD COLUMN wanted_at timestamptz;
ALTER TABLE movie ALTER COLUMN wanted_at SET DEFAULT now();
ALTER TABLE series_episode ADD COLUMN wanted_at timestamptz;
ALTER TABLE series_episode ALTER COLUMN wanted_at SET DEFAULT now();

CREATE FUNCTION stamp_wanted_at() RETURNS trigger
	LANGUAGE plpgsql AS $$
BEGIN
	NEW.wanted_at := now();
	RETURN NEW;
END $$;

CREATE TRIGGER movie_stamps_wanted_at BEFORE UPDATE OF monitored ON movie
	FOR EACH ROW WHEN (NEW.monitored AND NOT OLD.monitored) EXECUTE FUNCTION stamp_wanted_at();
CREATE TRIGGER series_episode_stamps_wanted_at BEFORE UPDATE OF monitored ON series_episode
	FOR EACH ROW WHEN (NEW.monitored AND NOT OLD.monitored) EXECUTE FUNCTION stamp_wanted_at();

ALTER TABLE movie_search DROP CONSTRAINT movie_search_outcome;
ALTER TABLE movie_search ADD CONSTRAINT movie_search_outcome CHECK (outcome IS NULL OR outcome IN ('grabbed',
	'nothing_found', 'none_acceptable', 'exhausted', 'no_indexer', 'indexer_error', 'no_client', 'client_error',
	'root_offline', 'profile_unusable', 'metadata_missing', 'in_flight', 'failed', 'listed', 'waiting')) NOT VALID;
ALTER TABLE movie_search VALIDATE CONSTRAINT movie_search_outcome;

ALTER TABLE series_search DROP CONSTRAINT series_search_outcome;
ALTER TABLE series_search ADD CONSTRAINT series_search_outcome CHECK (outcome IS NULL OR outcome IN ('grabbed',
	'nothing_found', 'none_acceptable', 'exhausted', 'no_indexer', 'indexer_error', 'no_client', 'client_error',
	'root_offline', 'profile_unusable', 'metadata_missing', 'in_flight', 'failed', 'listed', 'waiting')) NOT VALID;
ALTER TABLE series_search VALIDATE CONSTRAINT series_search_outcome;
