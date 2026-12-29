# Convert every file by size alone, with no checks before converting; and tell plugins of a file a standing run leaves out

## Why

An installation that wants a plain transcode, as a script would make it, still has files that no setting lets through: a 10-bit picture with no colour signalling ("HDR uncertain"), Dolby Vision profile 5, an interlaced picture, a codec or facts the estimate has no figures for, and files the estimate judges already efficient, in a better codec or not worth it. Its owner wants every file converted and judged by what the conversion makes, and replaced only when the result is smaller. Axis's owner agreed that turning these checks off is fine as long as it is opt-in ("we can always replace the stuff").

A plugin that delivers a library's files elsewhere (copying each converted file, and each file Axis does not convert as it is) cannot tell when a standing run left a new file out: `conversion.skipped` is written only for a file of a run's list at its turn. It waits on a timer instead.

## What Changes

- **Convert every file by size alone, with no checks before converting** (`convert.no_checks`, off by default, on the Settings page only, never through the API). On:
  - The picture never keeps a file out. HDR is taken as `convert.any_picture` takes it, and what that leaves unclassified is taken too: Dolby Vision without a compatible base layer (profile 5) by its base layer's transfer (PQ: HDR10; HLG: HLG; else SDR), whose colours may be wrong; HDR that cannot be told at all as SDR. An interlaced picture is converted as it is, not deinterlaced. HDR10 metadata that is not whole is left out, and a colour value Axis does not know is not written.
  - The estimate never keeps a file out: a codec without figures, missing or inconsistent facts, a better codec, already efficient, would not shrink (also as corrected from a run's results). A file the estimate cannot size is counted at its own size.
  - Still refused: files with other hard links, what the output container or the profile's rules cannot carry (the layout), HDR a profile would have to tone-map to SDR, and files not probed, changed since their probe or offline. Every check after the encode is made as before, and check 9 keeps the original of a converted file that is not smaller by the profile's saving.
- **A standing run looks again at the new files it left out for a reason `convert.no_checks` lifts**, once the setting is on, as it does for a file it left out as pinned whose links dropped. Its first list is not looked at again.
- **`conversion.skipped` for a file a standing run leaves out when it picks it up** (migration `conversion_skipped_at_pickup`), with the reason's id and no error; none for a run's first list. Every `conversion.skipped` now carries `file_id`.

## Decisions of Axis's owner

- **Turning off the checks before converting**: accepted as opt-in, off by default (in conversation with this change's contributor, 2026-12-29).

## What changes for every installation

Nothing with the setting off. The event `conversion.skipped` is written in a new case, and carries a new field, for plugins that listen for it.

## Impact

- Specs: conversion-execution (a setting), plugins (an event).
- Code: `src/transcode/axis-convert-picture.[ch]`, `axis-estimate-eligibility.c`, `axis-convert-plan.c`, `axis-conversion.c`, `axis-conversion-gates.c`, `axis-conversion-run-list.c`, `axis-estimator.c`, `axis-estimate-target.[ch]`, `axis-convert.h`, `src/api/axis-api-conversions.c`, `src/plugin/axis-plugin-catalogue.c`.
- Migration: `20261229192757_conversion_skipped_at_pickup`.
- Docs: `docs/10-convert-a-whole-library.md`, `docs/PLUGIN-EVENTS.md`.
