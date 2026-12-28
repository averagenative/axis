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
--    'only_fit' (no file names another, and it is the only release of the
--    album that the files fit strictly: every title the track's, every length
--    within 3 seconds, the totals and the year they state the release's) or
--    'best_fit' (anything else).  NULL: not recorded yet, or not recognized;
--    whoever reads it takes that as 'best_fit'.
--  - music_disk_unit.release_fits: the album's releases (meta_music_release
--    ids) that the files name or fit strictly, at most 50.  No foreign key
--    holds an array's ids: a reader joins them, and takes one that is gone as
--    none.
--
-- Every folder recognized before has both empty.  Recognition's job fills
-- them, 25 folders a run at most, in runs that have nothing to read or match,
-- from what it stored; it asks MusicBrainz, in its background lane, only for
-- the releases of an album that were never fetched.  No state, album, release
-- or song of a folder changes.
--
-- Locks: the ALTER TABLE takes ACCESS EXCLUSIVE on music_disk_unit, and the
-- check reads the table once while it is held: one row for each album folder,
-- well under a second for 10,000.  Nothing is rewritten: one column has no
-- default, the other a constant one.  Axis runs its migrations at its start,
-- before it serves or recognizes, so only another program reading this table
-- waits.

ALTER TABLE music_disk_unit
	ADD COLUMN release_how  text,
	ADD COLUMN release_fits bigint[] NOT NULL DEFAULT '{}',
	ADD CONSTRAINT music_disk_unit_release_how CHECK ((release_how IS NULL
		OR release_how IN ('release_id', 'only_fit', 'best_fit'))
		AND cardinality(release_fits) <= 50);
