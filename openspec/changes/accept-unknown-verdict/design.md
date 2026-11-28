# Design

## What is accepted: the key

The verdict a replacement reads is the root's: `axis_compat_report_root_verdict()` takes every media server library that maps to the file's library folder (of every kind of server), and the worst of their verdicts for the profile. Each library's verdict is worked out for one media server library (`compat_library`: its kind of server and its key) and one target, the profile's current version. A root that no library maps to is unknown, with nothing behind it.

The acceptance is kept for the same key, in `compat_verdict_acceptance`: `(server_kind, library_key, profile_id)`, with the version it was given for (`revision_id`), who and when, and how many devices were unknown then. So what is accepted is exactly what the gate reads, library by library:

- The report reads the acceptances in the same transaction as the evidence and puts each on its library's verdict for the profile (`AxisCompatTargetVerdict.accepted_by` and friends). It counts (`accepted`) only when the verdict is unknown and the version judged is the version accepted.
- `axis_compat_report_root_verdict_accepted()` gives the root's verdict as before, and, when that verdict is unknown and every library behind the root whose verdict is unknown has an acceptance that counts, who accepted and when ("alice on 2026-11-28", several joined with "and", at most three named). A library that is safe needs nothing. One library that is unknown and not accepted, or any library that is risky, gives nothing. A root no library maps to gives nothing: there is no verdict to accept.
- Library folders follow the path map: an acceptance is of a media server library, so a folder that the library maps to later is covered by it too, and a folder that two libraries map to needs both accepted when both are unknown.

## The gate

`AxisConversionVerdictFunc` gets an out parameter, the acceptance's words. `axis_conversion_verdict()` drops them for any verdict but unknown, whatever the function said, and `AxisConversionInputs` carries them to the gates. Condition 10 (`verdict` in `axis_conversion_gates()`):

| Verdict | Acceptance | Current version | Holds | Words |
| --- | --- | --- | --- | --- |
| safe | any | yes | yes | none |
| unknown | counts | yes | yes | "The verdict is unknown; accepted by NAME on DATE." |
| unknown | none | yes | no | "... a replacement needs safe, or the unknown verdict accepted by an administrator on Player compatibility, Playback verdicts." |
| risky | any | yes | no | "... risky is never accepted. Player compatibility, Playback verdicts, names the device." |
| any | any | no | no | as before |

The gate reads the acceptance only for unknown, a second time after `axis_conversion_verdict()`. The request records the words with a replacement (`conversion.verdict_accepted`), and a check of the table refuses a row that has them with any verdict but unknown: three places refuse risky, so a fault in one does not delete an original. The gates run at the request, when a worker takes the work and immediately before placement, each time with the acceptance read again, so an acceptance withdrawn while a conversion waits refuses it when a worker takes it, and one withdrawn during the encode rejects it at check 10.

## What ends an acceptance, and what does not

- **Withdrawn**: an administrator's **Withdraw the acceptance** deletes the row. Accepting again replaces it, with the new person, time and count.
- **A new version of the profile becomes current**: the row names the version it was given for, and counts only while that version is current. A new version can make a different file (another codec, bit depth or container), so the devices would be asked to play something nobody accepted. The page says so and offers the form again. Nothing is lost by this: a conversion run of the old version cannot replace once a new version is current anyway.
- **The library goes**: the row has a foreign key to `compat_library` with `ON DELETE CASCADE`. A library the server no longer lists, and the records of a server that was replaced by another, take their acceptances with them.
- **Risky**: the acceptance never counts while the verdict is risky. A device seen having the media server convert the codec makes the verdict risky, replacements stop, and a run that replaces originals pauses itself, as before. The row is kept, and the page says that it does not count. If the verdict becomes unknown again (the device stops counting: it played nothing of the library within the look-back window, it was unpinned, or its records were removed), the acceptance counts again. The alternative, ending it the first time the verdict is seen risky, would need the report (which stores nothing it derives, so that nothing can be stale) to write, or a job to watch; and the risky device that went away is no longer a player of the library. The page shows the acceptance with its date, so an administrator who wants a fresh look withdraws it.
- **The unknown devices change**: kept. The acceptance is of the unknown state: some devices may not play what the profile makes. That a different device, or one more, is unknown is the same state. The row keeps how many were unknown when it was given, and the page shows it beside today's counts.
- **Safe**: the acceptance is not needed and the page says so; it counts again if the verdict becomes unknown.

## The page

On **Playback verdicts**, each profile's block in a library's card has an id derived from the library's handle and the profile's slug (a digest, so that nothing of the server reaches an address), and the forms come back to it. The form is shown only when the verdict is unknown, no acceptance counts, and the profile has a stored version. It says how many of the library's devices are unknown (or that no device played the library), what happens to a file that a player cannot play (the media server converts it while it plays, which loads its machine, or, on some players such as a phone's web browser, it cannot be played at all, and the remedy is to download the title again because the original is gone), what the recycle folder keeps, and what ends the acceptance. The box must be ticked; the handler refuses without it (400), and `axis_compat_accept_unknown()` works the verdict out again and refuses anything but unknown, a version other than the one shown, or no person (409). Both forms are administrators' only and carry the CSRF token, as every form of these pages. The audit log names who accepted or withdrew, the library's key, the profile and the version.

## What the other pages show

- The confirmation of a single replacement: **Playback verdict** says "Unknown, accepted by NAME on DATE"; the condition's words say the same. Refused for the verdict, a link to Playback verdicts follows the refusal.
- A conversion's page: **Playback verdict when asked** says "Unknown, accepted by NAME on DATE" from `conversion.verdict_accepted`. Older conversions have NULL there and read as before.
- A conversion run that paused itself for the verdict: the gate's words, and a link to Playback verdicts.
- Space savings, a profile's page: the verdict stays **Unknown**, with "Accepted for replacements" under it (no name: these pages show no person). The recommendation cards and the Space savings overview keep their counts, and unknown is never recommended.
