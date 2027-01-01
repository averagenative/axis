-- 20270101041915_api_add_titles.sql - a fourth scope of API token, add, the
-- count of what a token's call added and searched for, and the mark of a
-- season that add_series was asked for
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-title-api.)
--
--   api_token.scopes  gains {read,add}: a token made with "Read and add
--                     titles" may call every GET operation, add_movie and
--                     add_series, and nothing else.  No token that exists is
--                     changed: one of {read,act} or {read,act,replace} may not
--                     add a title.
--
--   api_token_use     titles_added and searches: how many titles the call
--                     added and how many searches it queued.  They are written
--                     before the engine is called and corrected afterwards, and
--                     the ceilings for 24 hours (api.adds_a_day,
--                     api.searches_a_day) are their sums for a token, by
--                     api_token_use_token_started_idx.  0 for every row that
--                     exists and for every operation that adds nothing.
--                     api_token_use_started_idx: the clean-up of history
--                     finds the calls of more than 90 days ago by it, also
--                     those of a token that was revoked or calls no more.
--
--   series_season     asked_at: when add_series first named the season of this
--                     series (NULL: never).  A later call that names it again
--                     is a repeat and changes nothing of it, so that a season
--                     that a person switched off after the first call stays off.
--
-- Safe on a live database.  The constraint is checked again on every row of
-- api_token, a table of at most a few dozen rows.  The new columns are
-- nullable or have a constant default, so no table is rewritten; the new
-- constraint of api_token_use and its new index each read that table once (it
-- holds the acting calls of an installation's tokens, mostly of 90 days).  Each ACCESS EXCLUSIVE lock is
-- held for milliseconds.

ALTER TABLE api_token DROP CONSTRAINT api_token_scopes_known;
ALTER TABLE api_token ADD CONSTRAINT api_token_scopes_known
	CHECK (scopes = ARRAY['read']::text[] OR scopes = ARRAY['read', 'act']::text[] OR
	       scopes = ARRAY['read', 'act', 'replace']::text[] OR scopes = ARRAY['read', 'add']::text[]);

ALTER TABLE api_token_use
	ADD COLUMN titles_added integer NOT NULL DEFAULT 0,
	ADD COLUMN searches     integer NOT NULL DEFAULT 0,
	ADD CONSTRAINT api_token_use_counts CHECK (titles_added >= 0 AND searches >= 0);

CREATE INDEX api_token_use_started_idx ON api_token_use (started_at, id);

ALTER TABLE series_season ADD COLUMN asked_at timestamptz;
