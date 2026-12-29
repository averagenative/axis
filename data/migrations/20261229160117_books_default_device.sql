-- 20261229160117_books_default_device.sql - Send to Kindle: the device a person chose as their default
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- A person's default device is the one ticked when the Send to Kindle card is
-- drawn.  is_default marks the one they chose, one a person at most; with none
-- marked the default is the device added first (added_at, then id), so no row
-- needs a value now, and removing the marked device leaves the rule to say
-- which is next.
--
-- Safe on a live database: the column's default is a constant, so no row is
-- written again; the table has ten rows a person at most, and its lock is held
-- for the moment the index is built over rows none of which it takes.
ALTER TABLE book_device ADD COLUMN is_default boolean NOT NULL DEFAULT false;
CREATE UNIQUE INDEX book_device_default ON book_device (user_id) WHERE is_default;
