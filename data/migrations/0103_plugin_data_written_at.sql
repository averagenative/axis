-- 0103_plugin_data_written_at.sql - when a value of a plugin was last written
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (notices-outside-axis, slice 3.)  plugin_data.written_at is set by
-- data_set() on every write of a value (src/plugin/axis-plugin-host.c).  Axis
-- removes the values whose key begins "tmp:" seven days after they were last
-- written (axis_plugin_deliver_prune()), so that what a plugin leaves behind
-- does not fill the 10,000 values it may keep.
--
-- A value that exists when this migration runs is taken to be written now,
-- which gives a "tmp:" value of an earlier plugin seven days more, not less.
--
-- Safe on a live database: one column added with a default that is not
-- volatile (now() is stable: the value is worked out once, kept in the
-- catalog, and the table is not written again).  An older daemon never names
-- the column, and a row it writes gets the default.

ALTER TABLE plugin_data ADD COLUMN written_at timestamptz NOT NULL DEFAULT now();
