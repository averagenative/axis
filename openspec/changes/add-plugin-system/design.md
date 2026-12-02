# Design

## What the fault guard recovers, and what it must not

The guard (`src/plugin/axis-fault-guard.c`) is adapted from gowl's. Four rules differ, each from something that was tried or read:

- **Damage the C library reports is not recovered.** glibc reports a double free while it holds the arena's lock. A prototype unwound it, and the next allocation that used the arena waited for ever. "Disable the plugin and restart cleanly" does not work either, because a clean stop allocates. The process ends with the crash report. `/fault-guard/fatal/double-free` keeps it so.
- **Only the plugin's own frames are unwound.** The first version unwound any fault and probed a few locks afterwards. The review froze the daemon three ways with locks that were not probed. The handler now walks the stack, and unwinds only when nothing but the plugin (and leaf functions of the C library) is on it. The probe stays as a second net.
- **Nothing unwinds a call that runs too long.** gowl's watchdog signal lands on any instruction. Here the thread is abandoned.
- **A fault inside Axis is Axis's.** When a plugin has called the host, a lock may be held, and the fault goes to the crash report.

A forked child, and a signal that another process sent, are never unwound.

## Believed and not confirmed

- The walk of the stack relies on the unwind tables. Code without them, or built by hand without frames, is not unwound, and its faults end the process. Run with glibc 2.41 and GCC 14 only.
- aarch64 has not been run. musl has not been built.

## Where it differs from what was planned

- **Triggers instead of calls.** About forty places in the code change a state that plugins hear of, several with set-based statements. Triggers see all of them, cannot be forgotten by the next one, and are rolled back with the change. Each body ends in an exception block: an event that cannot be written is lost with a warning, and never fails the change.
- **Delivery threads instead of a job queue.** A script may run for an hour, and would hold a worker of the queue.
- **Damage to the heap ends the process.** The plan was to quarantine and restart cleanly. A clean stop allocates, and cannot.
- **Run scripts** deals with four events at once. A rule has no order or concurrency of its own.
- **A delayed grab** is passed over until the next search. It is not kept for the moment the delay ends.
- **A preferred release** is preferred among those of one quality only.
- **`metadata.title`** may change the description and nothing else. A title or a year that changed would be matched against.
- **Page blocks** are on the dashboard and on a plugin's own page.
- **No timers** in the host's functions.
- **`convert.before`** may refuse or delay and not change options: a conversion is made of a profile that was proved, and one with other options was not.

## What was run

After the review, at `fa21d31`, whose program code is what the branch ends with (what came after is one test and these pages), on the machine and in the container named below:

- `make check`: 167 of 169 programs passed. `test-db-scale` and `test-portal-process` failed.
- The release build's tests: 166 of 169. `test-db-scale`, `test-web-arr` and `test-web-tv-youtube` failed.
- All four fail on `main` too. `test-db-scale` in a full run, with the same message. `test-web-arr` alone in 3 runs of 4 (4 of 4 on the branch) and `test-web-tv-youtube` in 3 of 8 (4 of 8), with the same messages. `test-portal-process` when its random token begins with `h`, since `-h` is the help: in none of 20 runs on either, and shown by hand with the program of `main`.
- `make check-release`: passed. `make fuzz`: 67 targets, nothing found.
- The test that was added afterwards: 25 runs under load, and the whole of `test-plugin-manager` three times, passed.
- 62 changes that undo one fix or safety rule each were made one at a time: 60 made a test fail, one of them only after a test was added for it. Two did not, because a second layer still holds: a guard that stays armed, and public pages counted together with the administrator's while their own lower limit stands. With that limit gone as well, a test fails. For the first there is no such proof.
- ThreadSanitizer, `make check-examples` and the suite with a plugin listening for every event were not run again after the review's fixes.

Before the review:

On one x86-64 machine, in a Debian 13 container (gcc, glibc 2.41), with a throwaway PostgreSQL 17, on 2026-12-01:

- `make check` (AddressSanitizer and UndefinedBehaviorSanitizer), three times near the end. Once, some commits before the last, all 169 programs passed. At the last code change, 166 of 169: `test-db-scale`, `test-web-arr` and `test-web-tv-youtube` failed. Each fails on `main` too on this machine: the first in a full run, the second in 3 runs of 3 alone, the third in 8 runs of 25 alone (8 of 25 on the branch). **So `make check` does not pass reliably here, with the change or without it.**
- `make fuzz`: every target, the six new ones among them. Nothing was found.
- `make check-release`: passed.
- The release build's tests at the last code change: 166 of 169, the same three failing. `test-portal-process` `/refuses-to-start` fails now and then as well, when its random token begins with a letter that is an option; its code and its program are unchanged.
- `make check-container`: passed, with Axis's own plugins in the image and no compiler. Afterwards code was changed in tests and in three places of `axis-plugin-manager.c` (reads of a plugin's state under its lock); the image was not built again.
- `make check-examples`: the part `compose` only (43 passed). The parts `full`, `traefik`, `quadlet` and `worker` were not run: no file of theirs was changed, and the machine serves other things.
- `make container-plugins`, and by hand, in throwaway containers: plugins off by default; Axis's own listed; a source refused without a compiler; two sources compiled by crispy and run; a script on an event and at the start; a plugin crashed with the pages answering meanwhile; a clean stop.
- ThreadSanitizer: the guard, the threads and the journal clean. The manager's 90 cases, the one with sixteen threads among them: no report but in GLib's own logging, which is not instrumented; two cases lacked their plugin in that build.
- Twenty-two changes that break a safety rule (a hold, a hash, a route, a hook, the order of a deletion) were made one at a time, and each made a test fail. Four did not at first, and tests were added or mended.
- The suite with a plugin listening for every event (164 of 166 programs; the other two are named above or had the same row twice): no event failed to be written.

Not run: arm64, musl, a real server, the real Discord, ntfy and Gotify, a phone.

## Independent review

On 2026-12-01, at 730d1e5, five automated reviewers who had not written the code and did not see each other's work read it and attacked it: trust and compiling; the guard and threads; holds, imports, conversions and triggers; pages, scripts and secrets; a running instance. **No person has reviewed it.** The reviewers are likely of the same kind as the author, and may share what it does not see.

They found, with much overlap, 4 blockers, 18 high, and 76 lesser things. The worst: a crash reported as contained could freeze the daemon; guards let files go while they were restarted, after the stop, and when an approval could not be stored; "Import anyway" set aside more than was shown; the Keep list did not know titles where files are deleted; an object compiled from an approved source was loaded unchecked.

What they found is changed, but for what is listed below. While the tests were mended one more thing was found that no reviewer had: a plugin's file that was cut short was mapped beyond its end, and whatever looked through what is loaded died of it.

**The changes have not been reviewed by anybody else.** Undoing them one at a time is reported under "What was run".

Without a test of their own: that a request of a plugin and the stop do not meet (a lock), and that a start that fails keeps the pool for a call that was abandoned. Loading under SELinux was not tried: the machine has it disabled.

Not changed, on purpose:

- A plugin that was switched on and never loaded guards nothing (the guide says so).
- `.incbin` in a source is not refused: it is in what was approved, and what it names may change.
- A trigger is cancelled with its statement when the database's own timeout cancels that.
- A script can read what Axis's user can, its environment included (the guide says so now).
- A plugin that closes Axis's descriptors stops it serving: no promise covers it.
