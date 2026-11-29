-- 0090_by_hand.sql - a recycled duplicate put back, and a file renamed to
-- match its link made by hand: their records of intent (by-hand)
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- A duplicate removed on the Duplicates page is in the recycle folder of its
-- disk until import.recycle_retention has passed (0065_recycled_duplicates.sql).
-- A person can put it back now.  Its row says, from the removal on, what it
-- was a file of, so that it is linked to that again:
--
--   owner_module  the module whose title it was a file of ("movies", "tv")
--   owner_id      that title (a movie, a series); no reference: a title
--                 removed since leaves the file to go back unlinked
--   owner_items   what of the title it held: the episodes' ids (a double
--                 episode's file holds two); empty for a movie
--   link_quality  its quality as its link recorded it (axis_quality_name())
--   link_release  the release name its link recorded
--
-- The put back has its own two states:
--
--   restoring     its record of intent, made before the file is moved: the
--                 cleanup deletes only a row that is 'kept', so nothing deletes
--                 the file while it is on its way, and the cleanup finishes a
--                 row left 'restoring' by where the file is (at its place: the
--                 record is made; still in the recycle folder: 'kept' again)
--   restored      it is at its place again, in the index, and linked
--
--   restored_by, restored_at  who put it back, and when
--
-- A file renamed to match a link made by hand (on the links pages) is given
-- its new name in its own folder.  library_rename holds the record of intent
-- of each name being changed (the video file's, and each subtitle's beside
-- it), made before the rename and deleted with the record that follows it,
-- in one transaction with the index row's new path.  A row that is still
-- there after a few minutes is one whose record was cut short (the daemon
-- died, or lost the database, between the rename and its record): the
-- cleanup finishes it by where the inode is (at the new name: the index row
-- takes the new path; at the old one: the row is forgotten), and a scan
-- would find the move by the inode too.
--
--   root_id     the library folder the file is in
--   file_id     its index row; NULL for a subtitle that is not indexed
--   dir_path    its folder, in the library folder (stored form; '' for the
--               library folder's top)
--   from_name, to_name  its name, and the one it gets (stored form)
--   inode       the file's
--   by_user     who asked
--
-- Safe on a live database: import_recycle holds one row for each file
-- retired by an import or removed by hand, a small table, and the new state
-- check is validated over it within the migration's transaction; the new
-- table is empty.  An older daemon neither reads nor writes the new columns,
-- and a row it writes has none of them (it goes back unlinked).

ALTER TABLE import_recycle
	ADD COLUMN owner_module text,
	ADD COLUMN owner_id     bigint,
	ADD COLUMN owner_items  bigint[],
	ADD COLUMN link_quality text,
	ADD COLUMN link_release text,
	ADD COLUMN restored_by  text,
	ADD COLUMN restored_at  timestamptz,
	DROP CONSTRAINT import_recycle_state,
	ADD CONSTRAINT import_recycle_state CHECK (state IN ('moving', 'kept', 'removed', 'gone', 'changed', 'restoring',
		'restored')),
	ADD CONSTRAINT import_recycle_owner CHECK ((owner_module IS NULL AND owner_id IS NULL AND owner_items IS NULL)
		OR (owner_module ~ '^[a-z][a-z0-9_]{0,31}$' AND owner_id > 0 AND owner_items IS NOT NULL
			AND cardinality(owner_items) <= 64)),
	ADD CONSTRAINT import_recycle_link CHECK ((link_quality IS NULL OR char_length(link_quality) BETWEEN 1 AND 64)
		AND (link_release IS NULL OR char_length(link_release) BETWEEN 1 AND 300)
		AND (restored_by IS NULL OR char_length(restored_by) BETWEEN 1 AND 200));

CREATE TABLE library_rename (
	id         bigint      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
	root_id    bigint      NOT NULL REFERENCES library_root (id) ON DELETE CASCADE,
	file_id    bigint      REFERENCES library_file (id) ON DELETE CASCADE,
	dir_path   text        COLLATE "C" NOT NULL,
	from_name  text        COLLATE "C" NOT NULL,
	to_name    text        COLLATE "C" NOT NULL,
	inode      bigint      NOT NULL,
	by_user    text,
	created_at timestamptz NOT NULL DEFAULT now(),

	CONSTRAINT library_rename_form CHECK (
		dir_path !~ '(^/|/$|//)' AND char_length(dir_path) <= 4096
		AND from_name <> '' AND from_name !~ '/' AND from_name NOT IN ('.', '..') AND char_length(from_name) <= 1024
		AND to_name <> '' AND to_name !~ '/' AND to_name NOT IN ('.', '..') AND char_length(to_name) <= 1024
		AND from_name <> to_name AND inode > 0
		AND (by_user IS NULL OR char_length(by_user) BETWEEN 1 AND 200))
);

CREATE INDEX library_rename_root ON library_rename (root_id);
CREATE INDEX library_rename_file ON library_rename (file_id);
CREATE INDEX library_rename_created ON library_rename (created_at);
