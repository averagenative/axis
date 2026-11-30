-- 0091_restore_standing.sql - a recycled duplicate keeps the standing its link
-- had, so that it is put back as it was (by-hand, after the owner's decision)
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- 0090_by_hand.sql records what a duplicate removed on the Duplicates page was
-- a file of.  A file put back is linked again with the standing its link had
-- when it was removed, not as a link of the person who puts it back: an
-- ordinary import's file comes back ordinary (not kept by hand), one brought
-- over from Radarr or Sonarr comes back brought over, and one linked or kept
-- by hand comes back so, with the hand facts it had.  The removal stores them
-- on the row, from the link (movie_file, series_file):
--
--   link_kept       whether the link was kept; NULL: the standing was not
--                   stored (a row written before this migration, or one whose
--                   link could not be read), and the file comes back as an
--                   ordinary link
--   link_kept_how   NULL, or 'brought' (the link's kept_how)
--   link_hand_how   NULL, or how a person made the link ('forced', 'assigned',
--                   'linked') or that it was brought over ('brought')
--   link_hand_by    who
--   link_hand_at    when
--
-- Safe on a live database: import_recycle holds one row for each file retired
-- by an import or removed by hand, a small table; the new columns are nullable
-- with no default (no rewrite) and the new check is added NOT VALID and
-- validated over it.  An older daemon neither reads nor writes the new columns,
-- and a row it writes has none of them (the file comes back ordinary).

ALTER TABLE import_recycle
	ADD COLUMN link_kept     boolean,
	ADD COLUMN link_kept_how text,
	ADD COLUMN link_hand_how text,
	ADD COLUMN link_hand_by  text,
	ADD COLUMN link_hand_at  timestamptz,
	ADD CONSTRAINT import_recycle_standing CHECK ((link_kept_how IS NULL OR link_kept_how IN ('brought'))
		AND (link_hand_how IS NULL OR link_hand_how IN ('forced', 'assigned', 'linked', 'brought'))
		AND (link_hand_by IS NULL OR char_length(link_hand_by) BETWEEN 1 AND 200)
		AND (link_hand_how IS NULL) = (link_hand_at IS NULL)
		AND (link_kept IS NOT NULL OR (link_kept_how IS NULL AND link_hand_how IS NULL AND link_hand_by IS NULL))
		AND (link_kept_how IS NULL OR link_kept)) NOT VALID;
ALTER TABLE import_recycle VALIDATE CONSTRAINT import_recycle_standing;
