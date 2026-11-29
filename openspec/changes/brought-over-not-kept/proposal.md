# Files brought over are not kept, and Better releases

## Why

After a migration nearly every file carried the kept mark, and Axis called all of them "kept". That word means a person decided to keep the file. A file brought over from Radarr or Sonarr is something else: nobody chose it, and Axis only does not upgrade it by itself, so that a migration does not start a wave of downloads. Calling it kept also hid it from conversions, which re-encode the file in place after ten checks, so on a migrated library a run found almost nothing.

A second decision, made the same day, is about upgrades in general. Many people want Axis never to replace a file it has with another release unless they ask. That needs one setting, read before any profile.

## What changes

- A file brought over is "Brought over: not upgraded automatically" (short form "Brought over"). Only a file a person keeps by hand is "kept". Film and series pages, the links pages, the Migrate pages, duplicates and imports say so.
- Conversions treat a brought-over file as any file: the gate "The file is not kept by hand", a run's list, its left-out reason "Kept by hand: Axis does not replace this file" and the run pages read kept by hand only. The tick "Also convert files Axis keeps" stays, for files kept by hand.
- A new setting, Better releases (`quality.upgrades`): `never` (the default) or `profile`. With `never`, once a film or episode has a file, no search, grab or import of a grab Axis made takes another release for it, a proper or repack included, whatever the profile says. No title is "Upgrade wanted". A person can still replace the file from a manual search with Grab this one.
- "Let Axis upgrade it again" and "Let Axis upgrade these files" are offered only while the setting is `profile`. With `never`, a brought-over file offers "Keep it by hand".
- The quality profile editor and a profile's page say when the setting switches the upgrade rules off.

## What does not change

- The database. A link keeps its columns `kept` and `kept_how`; a brought-over file is kept with `kept_how` and `hand_how` equal to `brought`. There is no migration.
- Everything that refused another release for a kept file still refuses it for a brought-over file.
- The convert-kept-files change, for files kept by hand.
- The stored left-out counts of runs planned before this change.

## Impact

- Code: `src/library/axis-library-keep.h` (SQL macros and two helpers), `src/quality/axis-quality-store.c` (the setting), and the movies, TV, import, quality, conversion and web modules.
- Behavior: a new installation and an upgraded one both start with Better releases at "Never". An installation that relied on profile upgrades sets "As each quality profile says".
- Specs: arr-migration, movies, tv, quality-profiles, conversion-runs, conversion-execution.
