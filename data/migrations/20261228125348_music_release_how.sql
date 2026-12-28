-- 20261228125348_music_release_how.sql - how recognition chose the release
-- of each album folder, and which releases of the album its files fit
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-music-module, stage 4, task 6.11; design.md section 13, R9.)
-- Recognition is sure of a folder's album, and takes the best of the album's
-- releases for it.  Fix tags (stage 6) may write a release's facts into files
-- only where the release is certain too, so that is recorded here:
--
--  - music_disk_unit.release_how: 'release_id' (every file that names a
--    release names this one, and it fits them as recognition judges),
--    'only_fit' (no file names another, the files fit it strictly: every
--    title the track's, every length within 3 seconds, the totals and the year
--    they state the release's; and something contradicts every other release
--    of the album) or 'best_fit' (anything else).  NULL: not recorded yet, or
--    not recognized; whoever reads it takes that as 'best_fit'.
--  - music_disk_unit.release_fits: the album's releases (meta_music_release
--    ids) that the files name or that nothing contradicts, at most 50: one
--    that lacks a date, a length or its tracks is among them.  No foreign key
--    holds an array's ids: a reader joins them, and takes one that is gone as
--    none.
--  - music_disk_unit.release_fits_whole: those are all that the files may be.
--    False when there were more than 50, when Axis does not have the album's
--    whole list of releases, or when a file was not read.
--  - music_disk_unit.release_apart: for 'only_fit' alone, the weakest of what
--    tells another release apart: 'year' (the year in the tags, and nothing
--    else), 'length' (a length 3 to 10 seconds off), 'tags' (the totals and
--    the like), 'tracks' (another title or number of songs, or a length more
--    than 10 seconds off), or 'alone' (the album has no other release).
--
-- A record holds only while state is 'sure': a folder that is to be matched
-- again keeps it until then.  release_id beside it may be empty (its release
-- was deleted).
--
-- Every folder recognized before has them empty.  Recognition's job fills
-- them, 25 folders a run at most, in runs that have nothing to read or match,
-- from what it stored; it asks MusicBrainz, in its background lane, only for
-- the releases of an album that were never fetched.  No state, album, release
-- or song of a folder changes.
--
-- Locks: the ALTER TABLE takes ACCESS EXCLUSIVE on music_disk_unit, and the
-- check reads the table once while it is held: one row for each album folder,
-- well under a second for 10,000.  Nothing is rewritten: a column has no
-- default, or a constant one.  Axis runs its migrations at its start, before
-- it serves or recognizes, so only another program reading this table waits.

ALTER TABLE music_disk_unit
	ADD COLUMN release_how        text,
	ADD COLUMN release_fits       bigint[] NOT NULL DEFAULT '{}',
	ADD COLUMN release_fits_whole boolean  NOT NULL DEFAULT false,
	ADD COLUMN release_apart      text,
	ADD CONSTRAINT music_disk_unit_release_how CHECK ((release_how IS NULL
		OR release_how IN ('release_id', 'only_fit', 'best_fit'))
		AND cardinality(release_fits) <= 50
		AND (release_how IS NOT NULL OR (release_fits = '{}' AND NOT release_fits_whole))
		AND (release_apart IS NOT NULL) = (release_how IS NOT DISTINCT FROM 'only_fit')
		AND (release_apart IS NULL OR release_apart IN ('year', 'length', 'tags', 'tracks', 'alone')));
