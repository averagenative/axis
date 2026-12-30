# Convert files Axis is not sure of

## Why

A run leaves a file out when Axis has a doubt about it: it is not known to be progressive, its HDR is uncertain, or the probe's facts are missing or do not add up. On a large library that can be most of what is left out, and most of those files are ordinary ones whose release did not say what they are. Films and episodes that were downloaded can be downloaded again, and every conversion is checked after the encode, so an owner can prefer converting such a file to leaving it.

`convert.no_checks` lifts these reasons, but every other one with them: on a library that is mostly HEVC already it would encode thousands of files again. A narrower setting is wanted beside it, for the doubts alone.

## What Changes

- **Convert files Axis is not sure of** (`convert.unsure`, off by default, on the Settings page only, never through the API). On:
  - A scan type that is not known is taken as progressive, as `convert.any_picture` takes it.
  - HDR that is uncertain is taken by the transfer (PQ: HDR10; HLG: HLG), and as SDR when it cannot be told at all, as `convert.no_checks` takes it. HDR10 metadata that is not whole is left out, and a colour value Axis does not know is not written.
  - A file whose facts are missing or do not add up is counted at its own size, and is not corrected from a run's results, nor are others corrected by it. One known to be in a better codec, or already efficient, is left out for that.
  - Still refused: Dolby Vision, whatever its base layer; HDR10+; dynamic HDR metadata of a kind Axis does not know, which counts as HDR10+; interlaced pictures; HDR a profile would have to tone-map to SDR; the layout; a codec without figures; a better codec; already efficient; would not shrink; other hard links; and files not probed, changed since their probe or offline. Every check after the encode is made as before.
- **With the neighbouring settings.** With `convert.any_picture` on too, Dolby Vision with a compatible base layer and HDR10+ are taken as that setting takes them. With `convert.no_checks` on, that setting decides alone.
- **A standing run looks again at the new files it left out for a reason this setting lifts**, once it is on, as it does for `convert.no_checks`. Its first list is not looked at again.

## Decisions of Axis's owner

- **A narrower setting beside `convert.no_checks`**, off by default, that prefers converting to refusing when Axis is unsure (2026-12-29). The checks after the encode stay.

## What changes for every installation

Nothing with the setting off.

## Impact

- Specs: conversion-execution (a setting).
- Code: `src/transcode/axis-convert-picture.[ch]`, `axis-estimate-eligibility.c`, `axis-estimate.h`, `axis-convert-plan.c`, `axis-convert.h`, `axis-conversion.c`, `axis-conversion-gates.c`, `axis-conversion-run-list.c`, `axis-estimator.c`, `axis-estimator-load.[ch]`, `axis-estimator-list.c`, `axis-estimate-target.[ch]`, `src/probe/axis-probe-hdr.c`, `axis-probe-model.h`, `axis-probe-store.c`, `src/api/axis-api-conversions.c`.
- No migration.
- Docs: `docs/10-convert-a-whole-library.md`, `docs/PLUGIN-EVENTS.md`.
