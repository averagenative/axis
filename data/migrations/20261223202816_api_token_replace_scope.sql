-- 20261223202816_api_token_replace_scope.sql - a third scope of API token,
-- replace, which act never implies
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-conversion-api, design.md section "The scope replace".)  A token of
-- the scope act could prove a conversion profile, accept a folder's unknown
-- playback verdict and start a run that replaces originals, and so delete
-- them, which the design of the API promised a scope of its own.  A token
-- made with "Read, act and replace originals" has the scopes
-- {read,act,replace}; one of {read} or {read,act} is as it was, and may no
-- longer do those three things.
--
-- The constraint is checked again on every row of api_token, a table of at
-- most a few dozen rows (16 active, the rest kept 90 days after revocation):
-- the ACCESS EXCLUSIVE lock is held for milliseconds.  Safe on a live
-- database.

ALTER TABLE api_token DROP CONSTRAINT api_token_scopes_known;
ALTER TABLE api_token ADD CONSTRAINT api_token_scopes_known
	CHECK (scopes = ARRAY['read']::text[] OR scopes = ARRAY['read', 'act']::text[] OR
	       scopes = ARRAY['read', 'act', 'replace']::text[]);
