# Drive conversions through the API, and accept the verdict of a folder no media server maps

## Why

An owner asked on 2026-12-20 to set up conversion profiles, trials, proving, standing runs and the resumption of conversion work through the API, so that an agent can do for them what today takes a long walk through the pages. `add-automation-api` leaves conversions out of its first slice and says that starting one, proving a profile and replacing an original need "a change of its own and a review": this is that change.

Setting it up on a real installation found a gap that is not the API's: a library folder that no media server library maps has an unknown playback verdict with nothing behind it, and nothing to accept. No replacement can ever run there, by page or by API. A household that uses no media server, or whose media server reads copies of the library kept in other folders, can never replace an original. The owner chose (2026-12-20) to let an administrator accept that unknown verdict for the folder itself.

## What Changes

- **Thirteen operations** in the API's one table, in the area "Conversions", each calling the engine function its page calls, as `<maker> via API (<token>)`:
  `list_profiles`, `get_profile` (with where proving its current version stands), `copy_profile`, `edit_profile` (the whole definition, read by the profile form's own strict parser), `list_trials`, `prove_profile`, `list_library_folders`, `accept_folder_verdict`, `withdraw_folder_verdict`, `plan_conversion_run`, `get_conversion_run`, `start_conversion_run`, `resume_conversion_work`.
- **What a page asks a person to tick, a call must send as true**: `played_them` to prove a profile (a person played the trial files), `accept_unknown` to accept a verdict, `confirm_replace` to replace originals. Each description tells an agent to ask first.
- **The acceptance of a folder's unknown verdict**: kept for a library folder and a profile, given for the profile's current version (`compat_folder_acceptance`), on the profile's pairing card ("Assign conversion profiles to library folders") and through the API. The gate of a replacement (condition 10) counts it only while no media server library maps the folder; once one does, the libraries' verdicts decide as before. It never passes risky (a folder no library maps cannot be risky), and never another version.
- **A new kind of parameter**, `DOCUMENT`: an object that an engine reads by strict rules of its own (a profile's definition), passed whole, at most 8 KiB, with no member twice at any depth.

- **Convert by size alone** (the owner's request, 2026-12-20): a setting, `convert.any_picture`, off by default, under which Dolby Vision is converted to its base layer, HDR10+ to HDR10, unclassified HDR by its transfer, and a scan type not known as progressive. Dolby Vision profile 5, HDR that cannot be told, interlaced pictures and hard-linked files stay left out. With the setting off, nothing changes.

- **Vorbis audio** (the owner's request, 2026-12-20): a fourth audio choice of a video profile, re-encoding every kept track to Vorbis at quality 4 as `compress_video` does. No built-in profile has it.

What stays out: deleting anything, changing settings or workers, assigning profiles, the per-run limits, cancelling or pausing a run, setting a trial aside, single-file conversions, and listing a library's files.

## Capabilities

### Modified Capabilities

- `automation-api`: the conversions' operations.
- `client-compatibility`: an acceptance of a folder that no media server library maps.
- `conversion-execution`: condition 10 counts that acceptance.

## Impact

- **Database.** `20261220221541_folder_verdict_acceptance`: one new table. Safe on a live database.
- **Daemon.** `src/api/axis-api-conversions.c` and `axis-api-ops-conversions.inc`; `src/compat/axis-compat-folder.c`; `axis_web_conversions_compat_verdict()`; the pairing card in `src/web/axis-web-profiles-pages.c`.
- **Docs.** The reference (generated), `docs/35-drive-axis-from-an-agent-or-script.md`, `docs/10-convert-a-whole-library.md`.
- **Review.** It deletes originals: by the rule of the project, it is reviewed by someone who did not write it before it is merged. Written by an agent, Claude Opus 5.5; not reviewed by a person yet.
- **Depends on** `add-automation-api` slice A1 (tokens, the listener, the table), built on the same branch.
