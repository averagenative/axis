-- 20261224014541_region_rule.sql - Region and language: the setup guide's
-- step, and an installation that was in use before keeps behaving as it did
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
-- (add-region-rule.)  The installation's one choice of a region and of the
-- languages it wants is three settings of the module "region"
-- (src/core/axis-region.c), which the release-name languages of movies and
-- series, Discover's first languages, TMDb's language and region, TheTVDB's
-- language and the languages of a book format profile follow while they are
-- not set by hand.  Their defaults (English, and the check of a file's audio
-- at import on) are for a new installation.
--
-- An installation that was in use before (it has an account: a new one has
-- none while its migrations run, its first administrator is made after)
-- gets, only where it stored no value of its own, no language wanted and the
-- audio check off, so that an upgrade changes nothing that behaves: with no
-- language wanted every follower that is not set by hand behaves as before
-- (no release-name check, TMDb en-US and US, TheTVDB eng, Discover by the
-- browser, a book profile that takes any language), and no import waits for
-- its audio.  No other value is written or changed.
--
-- The setup guide's record of choices names its steps (0030_setup_guide.sql):
-- the new step "region" joins them.
--
-- Safe on a live database: setup_step holds at most one row for each step,
-- so checking its constraint again is immediate; the two rows of setting are
-- written with ON CONFLICT DO NOTHING under the table's row locks only.

ALTER TABLE setup_step DROP CONSTRAINT setup_step_known;
ALTER TABLE setup_step ADD CONSTRAINT setup_step_known CHECK (step IN ('titles', 'library', 'indexers', 'clients',
	'quality', 'region', 'players', 'writing', 'existing')) NOT VALID;
ALTER TABLE setup_step VALIDATE CONSTRAINT setup_step_known;

INSERT INTO setting (key, value)
SELECT k, v::jsonb FROM (VALUES ('region.languages', '[]'), ('region.audio_check', 'false')) AS t (k, v)
WHERE EXISTS (SELECT 1 FROM app_user)
ON CONFLICT (key) DO NOTHING;
