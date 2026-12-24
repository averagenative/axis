# Tasks

## 1. The folder's acceptance

- [x] 1.1 Migration `20261223151121_folder_verdict_acceptance`: `compat_folder_acceptance` keyed by the library folder and the profile, with the version, who and when; it goes with its folder or its profile.
- [x] 1.2 `axis_compat_accept_folder()`: refused without a person, for another version than shown, for a profile that does not apply to the folder, for a folder that does not exist, and for a folder a media server library maps; accepting again replaces.
- [x] 1.3 `axis_compat_withdraw_folder()`, `axis_compat_folder_accepted()`, `axis_compat_folder_acceptances()`, `axis_compat_folder_mapped()`.
- [x] 1.4 `axis_web_conversions_compat_verdict()`: with no media server library behind the folder (or Player compatibility off), unknown, with the folder's acceptance for the current version as its words; with one, the libraries' verdicts alone.
- [x] 1.5 The pairing card: what accepting means, its box, the button; who and when once accepted, with a button to withdraw; the notices; audit lines.
- [x] 1.6 Tests: `tests/test-compat-folder.c` (accepted, refused, another version, mapped, removed).

## 2. The operations

- [x] 2.1 The schemas, parameters, errors and entries in `src/api/axis-api-ops-conversions.inc`.
- [x] 2.2 The handlers in `src/api/axis-api-conversions.c`, each calling its page's engine function, with the engine's errors mapped to the API's words.
- [x] 2.3 The `DOCUMENT` parameter kind in the reader, the writer's check and the generated reference.
- [x] 2.4 The reference regenerated (`make api-docs`).
- [ ] 2.5 Tests of each operation against a test daemon with conversions (today: the table's rules, the examples against their schemas, and the operations called by hand against a copy of one installation's database).

## 2b. Convert by size alone

- [x] 2b.1 The setting `convert.any_picture` (off by default): with it off, nothing changes.
- [x] 2b.2 `axis_convert_picture_hdr()`: Dolby Vision to its base layer by its compatibility id (profile 5 stays refused), HDR10+ to HDR10, unclassified HDR by its transfer.
- [x] 2b.3 The eligibility and the plan take a picture's HDR so with it on, and a scan type not known as progressive; interlaced is still refused. The plan carries the HDR it makes, so the checks expect it.
- [x] 2b.4 `-dolbyvision 0` for x265 with a Dolby Vision source, and the arguments' validator takes that value only.
- [x] 2b.5 Tests: `/estimate/any-picture`, `/convert/any-picture`.
- [x] 2b.6 A real Dolby Vision file converted, checked and played (a 4K profile 7 film to HDR10, 2026-12-22; played by a person).

## 2c. Vorbis audio

- [x] 2c.1 A fourth audio choice of a video profile, `vorbis`: every kept track re-encoded to Vorbis at quality 4 with its channels (more than eight: copied); Matroska only; no built-in profile has it, so nothing changes unless a profile chooses it.
- [x] 2c.2 The estimate (each kept track at about 56 kbit/s a channel), the plan (`-c libvorbis -q 4`), the validator (that quality only), the verifier's words, the profile form.
- [x] 2c.3 Tests: `/profile/vorbis-audio`, `/convert/vorbis`.
- [x] 2c.4 A real file converted with it, checked and played (the same film, and a TV episode; played by a person).

## 2d. Runs and settings

- [x] 2d.1 `pause_conversion_run`, `cancel_conversion_run`: the run page's engine functions.
- [x] 2d.2 `list_conversion_settings`, `set_conversion_setting`: the conversion settings (`convert.*`) only, never a secret, checked by the setting's own rules (`axis_settings_set()`); an audit line. A list setting cannot be given (a value is one line).
- [x] 2d.3 Tests: `/api/conversions/settings`; the reference regenerated.
- [x] 2d.4 `list_conversion_run_units`, `list_conversion_run_files`, `take_out_of_conversion_run`: a run's list read a page at a time, and movies, series or single episodes taken out with the run page's own engine functions; `keep_units` keeps only those named, and a position not in the list takes out nothing.
- [x] 2d.5 Tests: `/web/conversion-runs/api-take-out`; the reference regenerated.

## 2e. Found on a real installation

- [x] 2e.1 The worker's `encode_memory` (`AXIS_WORKER_ENCODE_MEMORY`), default 8 GiB as before; the daemon's own worker is given it.
- [x] 2e.2 `start_conversion_run` resumes a paused run with the outcome it started with.
- [x] 2e.3 An encode's progress output past 4 MB is dropped, not a failure. Test: the conversion test that writes 5 MB of it.
- [x] 2e.4 `convert.quick_checks` (off by default): checks 4 to 8 not made. Test: a trial with it on and off.
- [x] 2e.5 Check 4 copies only the picture's first frames (it failed every HDR10 file with more than 256 MiB of picture).
- [x] 2e.6 `convert.drop_covers` (off by default): a cover into Matroska left out. Test: `/convert/drop-covers`.
- [x] 2e.7 The branch's two migrations renamed to sort after main's (`20261223151021_api_tokens`, `20261223151121_folder_verdict_acceptance`).

## 2f. The first review (PR 171)

- [x] 2f.1 `set_conversion_setting` changes five tuning settings only, 403 `page-only` for every other; `settable` in the list. Tests: `/api/conversions/settings`, `/api/conversions/settings-lists`.
- [x] 2f.2 The scope `replace`, never implied by act, for `prove_profile`, `accept_folder_verdict` and replacing with `start_conversion_run`; migration `api_token_replace_scope`; the token form. Test: `/api/gate/replace-scope`.
- [x] 2f.3 A folder a stored library maps stays mapped with Player compatibility off. Test: `/compat/folder/mapped-module-off`.
- [x] 2f.4 Quick checks record `not_made`, not passed; such a trial never counts toward proving, and says so; migration `conversion_check_not_made`. Test: `/conversion/quick-checks`.
- [x] 2f.5 An acting budget of 30 calls a minute a token (429 `act-limit`); `api_token_use` rows older than 90 days pruned. Test: `/api/act/budget`.
- [x] 2f.6 Tests of the three refusals through the API, the main listener's `other-listener`, the page API access (administrators only, the three scopes) and the pairing card's acceptance and withdrawal.
- [x] 2f.7 The reader's fuzz target, `tests/fuzz/fuzz-api-request.c`, with seeds (A1 task 1.13). Built and its seeds replayed with gcc's sanitizers here; not run under libFuzzer (no clang).
- [x] 2f.8 `x-axis-untrusted` on a run's titles and paths; `x-axis-destructive` on what may delete; the folders' list computes the report once; `busy-later` in the error lists.
- [x] 2f.9 The decisions for Axis's owner, and what changes for every installation, in the proposal.

## 2g. The second review (PR 171)

- [x] 2g.1 A quick-checked trial never proves (the owner's decision): the passed-trial rule counts passed checks only again, the page, `list_trials` and the guides say so, and the prove page does not offer one. Test: `/conversion/quick-checks`.
- [x] 2g.2 A folder that a library maps only in part stays mapped with Player compatibility on, and its own acceptance does not count. Test: `/compat/folder/mapped-in-part`.
- [x] 2g.3 `openspec validate --strict`: the new requirements after the first one's scenarios, and the Gates block with every scenario of the current spec.
- [x] 2g.4 `resume_conversion_work` needs the scope replace while work that replaces originals waits. Test: `/web/conversion-runs/api-resume-replacing`.

## 3. Documentation

- [x] 3.1 `docs/35-drive-axis-from-an-agent-or-script.md`: the walk-through from a built-in profile to a standing run, with the Verified note.
- [x] 3.2 `docs/10-convert-a-whole-library.md`: replacing originals in a folder no media server maps.
- [x] 3.3 `openspec/project.md`: the known limits (under "Conversions").

## 4. Review

- [ ] 4.1 A review by someone who did not write it: the change deletes originals.
