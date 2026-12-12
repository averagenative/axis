-- 20261212165421_discover_released_list.sql - the Discover list of released
-- movies
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (released-list.)  Discover keeps one more list of movies, "released": the
-- movies that came out to buy, rent or stream in the region lately, asked of
-- TMDb's discover search (src/meta/axis-meta-tmdb-parse.h).  It is kept as
-- every other list is, one row of discover_list for each provider and kind,
-- so the only change is the name the rule discover_list_name allows.
--
-- Safe on a live database: the rule is dropped and added again NOT VALID,
-- then validated, which reads discover_list (one row for each list, and one
-- for each title whose recommendations are kept) without blocking writes.

ALTER TABLE discover_list DROP CONSTRAINT discover_list_name;
ALTER TABLE discover_list ADD CONSTRAINT discover_list_name CHECK (list IN ('popular', 'trending', 'released', 'now',
	'upcoming', 'top_rated', 'recommended')) NOT VALID;
ALTER TABLE discover_list VALIDATE CONSTRAINT discover_list_name;
