# Accept an unknown playback verdict, so that replacements can run

## Why

A replacement deletes an original, so it needs the playback verdict of the file's library folder to be safe: every device that played the media server libraries mapped to the folder has been seen playing what the profile makes, directly. A device never seen with it makes the verdict unknown, and unknown blocks.

When the players of a library rarely meet a codec, the verdict stays unknown however long Axis waits: a device is seen with a combination only when it plays a file that has it, and the library has few or none until a replacement makes them. No replacement can ever run there: a conversion run that replaces originals pauses itself at its first file, and there is no way round it. So an administrator may now accept the unknown verdict, with open eyes.

## What changes

- **Player compatibility, Playback verdicts** has, for each media server library and conversion profile whose verdict is unknown, a small form: what accepting means in plain words, how many devices are unknown, a box that must be ticked, and **Accept the unknown verdict**. Once accepted, the same place says who accepted it and when, for which version of the profile, how many devices were unknown then, and has **Withdraw the acceptance**.
- The acceptance is stored for exactly what the verdict is worked out for: one media server library (its kind of server and its key) and one conversion profile, given for the profile's current version, with who and when (migration `0087_verdict_acceptance.sql`).
- The condition of a replacement on the playback verdict holds for safe, as before, and for unknown when every media server library behind the library folder whose verdict is unknown has an acceptance that counts. Its words then say so: "The verdict is unknown; accepted by alice on 2026-11-28." Risky never passes, with or without an acceptance. A profile version that is not the current one never passes. The condition is still worked out at the request, when a worker takes the work, and immediately before placement.
- What ends an acceptance: an administrator withdraws it; a new version of the profile becomes current; the media server no longer lists the library, or its records are of another server. It does not count while the verdict is risky, and counts again if the verdict becomes unknown again. It stays when the set of unknown devices changes.
- A conversion asked for while the verdict was unknown and accepted records who accepted it (`conversion.verdict_accepted`), and its page says **Unknown, accepted by alice on 2026-11-28** under **Playback verdict when asked**. The confirmation of a replacement says the same beside **Playback verdict**.
- Where this condition refuses, the page points at Player compatibility, Playback verdicts: the condition's own words, a link under the refusal on the confirmation of a replacement, and a link under "The run paused itself" on a conversion run's page.
- A profile's page under Space savings keeps the verdict **Unknown** and adds "Accepted for replacements" under it. Recommendations are unchanged: unknown is never recommended.

## What does not change

- The verdict itself. It is worked out from the evidence as before and stays unknown wherever it is shown; nothing derived is stored.
- Risky. Nothing accepts it, and a run that replaces originals pauses itself on it as before.
- Trials, which need no verdict.
- Every other condition, and the ten checks before placement.
- Assigning a profile to a library folder, which keeps its own confirmation for a verdict that is not safe.

## Impact

- Capabilities: `client-compatibility`, `conversion-execution`, `conversion-runs`.
- Code: `src/compat/axis-compat-accept.c` (new), `axis-compat-verdicts.c`, `axis-compat-report.h`; `src/transcode/axis-conversion-gates.c`, `axis-conversion.c`, `axis-conversion.h`, `axis-conversion-private.h`; `src/web/axis-web-compat-pages.c`, `axis-web-compat-savings.c`, `axis-web-conversions.c`, `axis-web-conversions.h`, `axis-web-conversion-runs.c`; `data/migrations/0087_verdict_acceptance.sql`.
- Tests: `tests/test-compat-db.c`, `tests/test-web-compat.c`, `tests/test-conversion.c`, `tests/test-conversion-runs.c`, `tests/test-web-conversions.c`, `tests/test-web-conversion-runs.c`.
- Docs: `docs/08`, `docs/09`, `docs/10`; `openspec/project.md` (known limits).
- Risk: this lets Axis delete originals that some household devices may not play. The one place an unknown verdict is passed is the condition on the verdict in `axis_conversion_gates()`, given an acceptance that the report found for every unknown library behind the folder; a risky verdict is refused there, again in `axis_conversion_verdict()`, and by a check of the `conversion` table.
