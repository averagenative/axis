# Migrating from Sonarr without a TheTVDB key, the links to Migrate, and the held titles of a forgotten connection

## Why

Item 14 of the 1.0 list. Three things kept migration from being finished.

- Without a TheTVDB key, Axis refused to read a Sonarr at all. Sonarr numbers its series as TheTVDB's aired order does, and Axis could only follow that order with a key. Most people who move from Sonarr have no TheTVDB key, so for them migration did not exist.
- Nothing led a person to the Migrate page. A person who already runs Radarr or Sonarr opens Axis, finds an empty Movies or TV list and a setup guide that speaks of recognising files on disk, and does not learn that Axis can migrate what the old app has.
- "Forget this connection" deletes what the connection brought, and leaves the titles held. After that, the held titles could only be started one at a time, on each title's page.

## What changes

- **The strict check.** Without a TheTVDB key a Sonarr is read, and each series that Sonarr has comes under TMDb's numbering only when the two agree wherever it matters: every episode Sonarr monitors or has a file for, the specials included, is at the same season and number in TMDb with the same air date, and TMDb has no aired episode, in a season Axis would monitor, that Sonarr does not list. Any other series is skipped as "TMDb's numbering does not agree with Sonarr's", with the episode at fault named. A series whose TMDb episodes could not be read is "Not looked up yet". The run makes the check again in each series' transaction. With a TheTVDB key nothing changes: every series follows TheTVDB's aired order, as before.
- **The links.** The setup guide's step about what is already on disk has a card that leads to Migrate. The empty Movies list and the empty TV list say, to an administrator, that Axis can migrate from Radarr or Sonarr, with a link. Both appear only while the Migrate module is on.
- **Start the held titles.** The Migrate page shows a card while movies or series that no connection names any more are held, and leads to one confirmation that starts them all. Needs attention has a notice for them.

## What does not change

- The database. No migration: the strict check reads the plan and the metadata store, and the held titles of a forgotten connection are the held titles that no row of `arr_brought` names.
- A file brought over is still brought over, not kept by hand (brought-over-not-kept), whatever numbering its series follows.
- Nothing is upgraded automatically: starting the held titles searches only for what has no file, at the scheduler's pace, and Better releases still decides upgrades.
- Migration never moves, renames or deletes a file, and only reads from Radarr and Sonarr.
- With a TheTVDB key, a Sonarr is migrated exactly as before.

## Impact

- Code: `src/arr/` (the reading, the preview, the run, a new `axis-arr-numbering.c` with the check, the held titles of forgotten connections), `src/web/axis-web-arr*.c` (the pages and the notice), the setup guide's step, the Movies and TV lists, and one condition in `src/modules/tv/axis-tv-brought.c` (no absolute numbers are compared under a numbering that is not TheTVDB's).
- Behavior: a Sonarr without a TheTVDB key is read and migrated in part, where it was refused before. A plan read under one numbering is "Not looked up yet" under the other until it is read again.
- Specs: arr-migration, tv, attention.
