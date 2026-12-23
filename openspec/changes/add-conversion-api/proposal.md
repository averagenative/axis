# Drive conversions through the API, and accept the verdict of a folder no media server maps

## Why

The owner of one installation (the contributor of this change, not Axis's owner) asked on 2026-12-20 to set up conversion profiles, trials, proving, standing runs and the resumption of conversion work through the API, so that an agent can do for them what today takes a long walk through the pages. `add-automation-api` leaves conversions out of its first slice and says that starting one, proving a profile and replacing an original need "a change of its own and a review": this is that change.

Setting it up on a real installation found a gap that is not the API's: a library folder that no media server library maps has an unknown playback verdict with nothing behind it, and nothing to accept. No replacement can ever run there, by page or by API. A household that uses no media server, or whose media server reads copies of the library kept in other folders, can never replace an original. That installation's owner chose (2026-12-20) to let an administrator accept that unknown verdict for the folder itself. It was not Axis's owner's decision. Since the project's rule had been that a profile must be safe for the players, not unknown, and the per-library acceptance (0087_verdict_acceptance) relaxed it once already, this second relaxation waits for Axis's owner's decision (see "Decisions for Axis's owner" below).

## What Changes

- **Twenty operations** in the API's one table, in the area "Conversions", each calling the engine function its page calls, as `<maker> via API (<token>)`:
  `list_profiles`, `get_profile` (with where proving its current version stands), `copy_profile`, `edit_profile` (the whole definition, read by the profile form's own strict parser), `list_trials`, `prove_profile`, `list_library_folders`, `accept_folder_verdict`, `withdraw_folder_verdict`, `plan_conversion_run`, `get_conversion_run`, `start_conversion_run`, `pause_conversion_run`, `cancel_conversion_run`, `list_conversion_run_units`, `list_conversion_run_files`, `take_out_of_conversion_run`, `resume_conversion_work`, `list_conversion_settings`, `set_conversion_setting` (five settings that tune the work only; see "What the API may set").
- **The scope replace**: a third scope of API token, "Read, act and replace originals", never implied by act (as `add-automation-api`'s design promised for what removes). `prove_profile` and `accept_folder_verdict` need it, `start_conversion_run` needs it to replace (a standing run starts only replacing), and `resume_conversion_work` needs it while work that replaces originals waits. A "Read and act" token can do everything else here and is refused with 403 `scope`. The migration `api_token_replace_scope` widens `api_token_scopes_known`.
- **What the API may set**: `set_conversion_setting` changes only `convert.software_preset`, `convert.encoder_order`, `convert.on_this_server_threads`, `convert.check_threads` and `convert.trial_retention`. Every other conversion setting is answered 403 `page-only` and changed on the Settings page only: the ffmpeg and ffprobe paths (no input of the API names a path), and every setting that guards an original, holds work for a person or says what a conversion may lose. `list_conversion_settings` says which are `settable`. A test fails on a conversion setting that is on neither list.
- **What a page asks a person to tick, a call must send as true**: `played_them` to prove a profile (a person played the trial files), `accept_unknown` to accept a verdict, `confirm_replace` to replace originals. Each description tells an agent to ask first.
- **The acceptance of a folder's unknown verdict**: kept for a library folder and a profile, given for the profile's current version (`compat_folder_acceptance`), on the profile's pairing card ("Assign conversion profiles to library folders") and through the API. The gate of a replacement (condition 10) counts it only while no media server library maps the folder; once one does, the libraries' verdicts decide as before. Whether a library maps the folder is read from the stored libraries and path maps, in both states of Player compatibility: with the module off, or with a library that maps the folder only in part (and so gives no verdict for it), a mapped folder cannot be accepted and its acceptance does not count. It never passes risky (a folder no library maps cannot be risky), and never another version.
- **A new kind of parameter**, `DOCUMENT`: an object that an engine reads by strict rules of its own (a profile's definition), passed whole, at most 8 KiB, with no member twice at any depth.

- **Convert by size alone**: a setting, `convert.any_picture`, off by default, under which Dolby Vision is converted to its base layer, HDR10+ to HDR10, unclassified HDR by its transfer, and a scan type not known as progressive. Dolby Vision profile 5, HDR that cannot be told, interlaced pictures and hard-linked files stay left out. With the setting off, nothing changes.

- **Vorbis audio**: a fourth audio choice of a video profile, re-encoding every kept track to Vorbis at quality 4 (`-q:a 4`), as common re-encoding scripts do. No built-in profile has it.

- **Quick checks only** (`convert.quick_checks`, off by default, on the Settings page only): checks 4 to 8, which read or decode the whole of both files, are recorded with the result `not_made` (migration `conversion_check_not_made`), and a trial passes on checks 1 to 3, 9 and 10. Such a trial is marked quick-checked on its page and in `list_trials`, and never counts toward proving (Axis's owner, 2026-12-23): a version is proven with the full checks, and quick checks may then speed up the work that follows. The proof trigger of `0036_conversion_copied_tracks`, which counts passed checks only, holds it too. For an installation that wants a plain transcode and trusts ffmpeg as a script would.

- **Leave out cover pictures** (`convert.drop_covers`, off by default): a cover picture (an embedded poster) is left out of a Matroska output instead of refusing the file, since ffmpeg writes it into Matroska as a video track. Fonts and other attachments are kept.

- **The worker's memory for an encode** (`encode_memory`, `AXIS_WORKER_ENCODE_MEMORY`, 1 to 256 GiB, default 8, as before): a 4K x265 encode reserves more than 8 GiB.

- **Fixes found on a real installation**: an encode of hours is no longer stopped once its progress output passes 4 MB (the first 4 MB are kept); check 4 copies only the picture's first frames, where it failed every HDR10 file with more than 256 MiB of picture; `start_conversion_run` resumes a paused run with the outcome it started with; the estimator loads the Dolby Vision base layer it reads.

## Decisions of Axis's owner

The project's rule is that a change that moves these lines needs the owner's decision first (docs/AGENTS-contributing.md). Each is opt-in, off by default, and changed on the Settings page only. Axis's owner decided on 2026-12-23, in the review of PR 171:

- **Quick checks only**, which lets a replacement run without checks 4 to 8: accepted as a setting, off by default, on the Settings page only and never through the API. A quick-checked trial never proves a version.
- **The acceptance of a folder's unknown verdict**, for a folder no media server maps: accepted.
- **The scope replace**: accepted as built.
- **Convert by size alone** (with replacing, it destroys the Dolby Vision and HDR10+ data of the originals) and **Vorbis audio** (it re-encodes lossless audio to a lossy codec): accepted, opt-in and off by default.

## What changes for every installation

These are not behind a setting:

- Check 4 copies only the first 8 frames of the picture to read its HDR values, where it copied the whole stream under a 256 MiB limit and so failed every HDR10 file with more picture than that.
- An encode's progress output past 4 MB is no longer a failure: the first 4 MB are kept and the rest dropped.
- The main listener answers every path under `/api/` with 404 `other-listener`.
- A new System page, API access, where tokens can be made even while the API's listener is off.
- A new card on a profile's pairing page: the acceptance of a folder's unknown verdict.

What stays out: deleting anything, settings other than the five above, workers, assigning profiles, setting a trial aside (a person writes why), choosing single files for a run other than by taking the rest out, and listing a library's files.

## Capabilities

### Modified Capabilities

- `automation-api`: the conversions' operations.
- `client-compatibility`: an acceptance of a folder that no media server library maps.
- `conversion-execution`: condition 10 counts that acceptance.

## Impact

- **Database.** `20261223151121_folder_verdict_acceptance`: one new table. `20261223202816_api_token_replace_scope` and `20261223203646_conversion_check_not_made`: a constraint widened each. Safe on a live database.
- **Daemon.** `src/api/axis-api-conversions.c` and `axis-api-ops-conversions.inc`; `src/compat/axis-compat-folder.c`; `axis_web_conversions_compat_verdict()`; the pairing card in `src/web/axis-web-profiles-pages.c`; the conversion settings in `src/transcode/axis-conversion.c`, the plan (`axis-convert-plan.c`), the picture's HDR (`axis-convert-picture.c`), the checks (`axis-conversion-verify.c`), the estimator; the worker's `encode_memory`.
- **Behaviour without the new settings.** Every new setting is off by default, the Vorbis choice is in no built-in profile, and `encode_memory` defaults to the 8 GiB it was; what changes regardless is in "What changes for every installation".
- **Docs.** The reference (generated), `docs/35-drive-axis-from-an-agent-or-script.md`, `docs/10-convert-a-whole-library.md`.
- **Review.** It deletes originals: by the rule of the project, it is reviewed by someone who did not write it before it is merged. Written by an agent, Claude Opus 5.5; not reviewed by a person yet.
- **Run on a real installation** (2026-12-21 to 12-23): trials of a 4K Dolby Vision profile 7 film (converted to HDR10, Vorbis audio, 31 streams and 20 chapters kept), a 1080p TV episode, and replacements of three films (one 1080p H.264, two 4K HEVC, one with a cover picture), with `convert.any_picture`, `convert.quick_checks` and `convert.drop_covers` on, driven through the API before the scope replace and the list of settable settings existed; each trial file was played by a person.
- **Depends on** `add-automation-api` slice A1 (tokens, the listener, the table), built on the same branch.
