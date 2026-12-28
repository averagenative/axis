-- 20261228115242_list_sort.sql - each account's choice of order for each list
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- The Movies, TV, Books and Music pages offer the same orders ("title",
-- "recent", "year", "size", and "artist" or "author"), and the one an account
-- last chose is kept beside the view it last chose for that list
-- (user_list_view, 0029_title_lists.sql).  Null: none chosen, the list's
-- default (by title).
--
-- Safe on a live database: the column has no default, so no row is written
-- again; the table has a few rows an account, and its lock is held for the
-- moment the two rules are checked.
ALTER TABLE user_list_view ADD COLUMN sort text;
ALTER TABLE user_list_view ADD CONSTRAINT user_list_view_sort CHECK (sort ~ '^[a-z]{1,16}$');
