-- 0088_foreign_key_indexes.sql - an index for each foreign key that a delete
-- of many parent rows follows
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (schema-check-and-key-indexes.)
--
-- A foreign key with ON DELETE SET NULL or CASCADE makes the database look
-- for the referencing rows at every delete of a parent row.  Without an
-- index whose leading columns are the key's, that is a read of the whole
-- referencing table, once for each parent row deleted.  0080 and 0082 gave
-- an index to the keys that searches, titles, library files and history
-- follow.  These are the rest whose referencing table grows with the library
-- or its history and whose parent rows are deleted:
--
--   a volume and its library folders, when a person removes a disk: the
--   folders go with the volume (DELETE FROM library_root WHERE volume_id =),
--   and each folder and the volume itself then read every import, download,
--   conversion, run entry and run unit, YouTube video and request once;
--   a title merged into another (meta_title), for the units of conversion
--   runs; a download client and a quality profile a person removes, for the
--   downloads and the requests that name them.
--
-- Every key it leaves without an index is listed, with its reason, in
-- tests/test-db-schema.c (/db/schema/foreign-keys-indexed), which fails on a
-- new foreign key that no index serves and that the list does not name.
--
-- Where the column may be NULL the index is partial: the look-up
-- "column = value" implies "column IS NOT NULL", so the planner uses it all
-- the same, and the rows without one (most imports have no source volume
-- once the download is gone, few conversions keep a run entry) take no room.
--
-- Applying it: CREATE INDEX takes a SHARE lock on its table, which blocks
-- writes to it (reads go on) while the index builds, and the migration is
-- one transaction, so the locks are held until the last index is built.  The
-- daemon runs migrations before it starts anything that writes, so nothing
-- of its own waits; another program writing to these tables would.  At the
-- design scale of tests/test-db-scale.c (292,000 imports, 242,000 downloads)
-- each built in 52 ms or less, 212 ms in all (/db/scale/key-indexes prints
-- each one's time and size; design.md of schema-check-and-key-indexes has
-- the figures).

-- The volume a row is on.
CREATE INDEX download_volume ON download (volume_id) WHERE volume_id IS NOT NULL;
CREATE INDEX import_source_volume ON import (source_volume_id) WHERE source_volume_id IS NOT NULL;
CREATE INDEX import_dest_volume ON import (dest_volume_id) WHERE dest_volume_id IS NOT NULL;
CREATE INDEX import_recycle_volume ON import_recycle (volume_id);
CREATE INDEX conversion_volume ON conversion (volume_id) WHERE volume_id IS NOT NULL;
CREATE INDEX conversion_run_entry_volume ON conversion_run_entry (volume_id) WHERE volume_id IS NOT NULL;
CREATE INDEX youtube_video_volume ON youtube_video (volume_id) WHERE volume_id IS NOT NULL;

-- The library folder a row is in.
CREATE INDEX import_root ON import (root_id) WHERE root_id IS NOT NULL;
CREATE INDEX conversion_root ON conversion (root_id) WHERE root_id IS NOT NULL;
CREATE INDEX conversion_run_entry_root ON conversion_run_entry (root_id) WHERE root_id IS NOT NULL;
CREATE INDEX conversion_run_unit_root ON conversion_run_unit (root_id) WHERE root_id IS NOT NULL;
CREATE INDEX youtube_video_root ON youtube_video (root_id) WHERE root_id IS NOT NULL;
CREATE INDEX request_root ON request (root_id) WHERE root_id IS NOT NULL;

-- A title merged away, a download client and a quality profile removed.
CREATE INDEX conversion_run_unit_title ON conversion_run_unit (title_id) WHERE title_id IS NOT NULL;
CREATE INDEX download_client_id ON download (client_id) WHERE client_id IS NOT NULL;
CREATE INDEX request_quality_profile ON request (quality_profile_id) WHERE quality_profile_id IS NOT NULL;
