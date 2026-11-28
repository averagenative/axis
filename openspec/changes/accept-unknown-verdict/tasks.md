# Tasks

## 1. The acceptance, stored

- [x] 1.1 Migration `0087_verdict_acceptance.sql`: `compat_verdict_acceptance` keyed by the media server library and the profile, with the version, the devices unknown then, who and when; foreign keys that remove it with its library or its version; `conversion.verdict_accepted`, with a check that it goes with an unknown verdict only.
- [x] 1.2 `axis_compat_accept_unknown()`: the verdict worked out again; refused for safe, risky, another version than shown, no person, a library or profile without a verdict; written only while the version is current and the library listed; accepting again replaces.
- [x] 1.3 `axis_compat_withdraw_acceptance()`.
- [x] 1.4 The report reads the acceptances in its transaction and puts each on its verdict; it counts only for unknown and the version accepted.
- [x] 1.5 `axis_compat_report_root_verdict_accepted()`: every unknown library behind the root accepted, or nothing; never for risky or a root no library maps to.

## 2. The gate

- [x] 2.1 `AxisConversionVerdictFunc` gives the acceptance's words; `axis_conversion_verdict()` drops them for any verdict but unknown; `AxisConversionInputs` carries them.
- [x] 2.2 Condition 10 holds for unknown with an acceptance, says by whom, and points at Playback verdicts when it refuses; risky and a version that is not current never pass.
- [x] 2.3 The request records the acceptance with a replacement; the record reads it.

## 3. Pages

- [x] 3.1 Playback verdicts: the form for an unknown verdict, its words, its box; who and when once accepted, with a button to withdraw; what an acceptance that does not count is waiting for; the notice back at the verdict.
- [x] 3.2 The POST handlers, administrators' only with the CSRF token as every form of these pages; 400 without the tick, 409 when refused, 404 for nothing to withdraw; audit lines.
- [x] 3.3 The confirmation of a replacement: "Unknown, accepted by ..." beside the verdict; a link to Playback verdicts under a refusal by the verdict.
- [x] 3.4 A conversion's page: **Playback verdict when asked** says unknown, accepted by whom.
- [x] 3.5 A run that paused itself for the verdict: a link to Playback verdicts.
- [x] 3.6 Space savings, a profile's page: "Accepted for replacements" under the verdict, which stays unknown.

## 4. Tests

- [x] 4.1 The store and the report: refused for safe, another version, no person, no verdict, a profile that does not apply; accepted with who, when and the count; another profile not accepted; more devices unknown, still in force; risky, not in force and refused; unknown again, in force again; a new version, not in force, accepted again; withdrawn, twice not found; two libraries for one folder, both needed; a library no longer listed takes its acceptance (`/compat-db/verdicts/accepted`).
- [x] 4.2 The page: the form only for unknown; refused for safe, without the tick, for another version, for a library that is not one; not an administrator and no token refused; accepted, back at the verdict, the page and the audit log say who, the gate's verdict says accepted, Space savings says accepted and names no one; risky, the acceptance does not count and the page says so; withdrawn, the form again; twice is not found (`/web/compat/verdicts/accept`, `/web/compat/access`).
- [x] 4.3 The gate: unknown refused, pointing at the verdicts; risky refused with an acceptance; unknown accepted holds and says by whom; recorded with the replacement and on the record; withdrawn before a worker takes it, refused then; a trial records nothing; a version that is not current refused (`/conversion/gate-verdict-accepted`). Seen failing with the risky guard switched off in the gate and in `axis_conversion_verdict()` (the table's check then refused the row).
- [x] 4.4 A run: replaces while accepted, recording it; pauses on risky with the acceptance there; resumed, goes on; pauses when withdrawn, the files waiting (`/conversion-runs/pause/verdict-accepted`, `/conversion-runs/pause/verdict`).
- [x] 4.5 The confirmation and the conversion's page (`/web/conversions/verdict-accepted`); the run's page links to the verdicts when it paused for them (`/web/conversion-runs/actions`).

## 5. Docs

- [x] 5.1 `docs/08`: accepting an unknown verdict, what it means and what ends it; `docs/09` and `docs/10`: the refusal and the pause point at it.
- [x] 5.2 `openspec/project.md`, Known limits: a run pauses itself on a verdict that no longer lets a replacement through; what an acceptance covers.

## 6. Not done here

- [ ] 6.1 Accepting an unknown verdict on a real library, and the form looked at in a browser in every theme.
- [ ] 6.2 Assigning a profile to a library folder still asks for its own confirmation when the verdict is not safe; it does not read the acceptance.
