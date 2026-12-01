# Wait for a better quality, then settle

## Why

A person who runs Axis asked for two things: to fall back to a lower quality when, after some days, no 4K release can be found, so that a title steps down as days pass; and built-in profiles for "best available" and for "space saver preferred, otherwise what is available".

By default Axis never replaces a file once a title has one (Better releases, `quality.upgrades = never`). So "take 1080p today and upgrade later" is not available: a profile that accepts 2160p and 1080p takes 1080p on the first day when no 2160p is up, and the title stays 1080p. What is missing is waiting: prefer the better qualities for a while, then settle for less.

## What changes

- A quality profile may give each place in its order a wait in days: the qualities of that place are accepted only once the title has waited that long. The first place is taken at once (0 days), and no place waits less than the one above it, so a lower quality is never accepted sooner than a better one. For example: 2160p at once, 1080p after 14 days, 720p after 45. No wait anywhere (every existing profile) is today's behaviour.
- The wait counts from the later of when the title became wanted in Axis and its release: for a film, the day it is searched from by its minimum availability; for an episode, when it aired. A film or an episode that becomes wanted again (monitoring switched on) starts its wait again.
- A release of a quality whose wait is not over is rejected with a reason of its own that says when it is accepted: "accepted from 2026-12-14: this profile waits 14 days for 2160p first". It is the profile's kind of rejection, so a manual search lists it with that reason, and an administrator may grab it by hand as any release the profile rejects.
- The wait governs the first grab only. With a file on disk the upgrade rules decide, unchanged.
- A search that found releases held only by the wait, and nothing it takes now, ends "waiting". The title is wanted, not one that needs attention.
- Its next automatic search is no later than the moment the next step of the wait is over, however far the back-off had pushed it, and never sooner than the pacing would make it otherwise. So the title is searched again when each step lifts.
- A film's page, an episode's row and the Wanted lists say, while a title waits, what it waits for and from when each lower quality is accepted: "Waiting for 2160p: 1080p is accepted from 2026-12-14, 720p from 2027-01-13."
- The profile editor has "accepted after N days" beside each place of the order, with help on the trade-off and on what it means while Better releases is "never".
- The built-in Anything is called Best available (its slug, `anything`, is kept, so stored references hold). A new built-in, Small preferred (`small_preferred`), takes small streaming 1080p first, HEVC preferred, and otherwise any other 1080p or 720p of a modest size rather than nothing; it is not upgraded. No built-in waits; the guide shows how to add a wait to a copy.

## What does not change

- What the existing built-ins accept, and every stored profile: the waits are an optional member of the stored definition, absent in every profile stored before.
- The upgrade rules, the Better releases setting, and what a person may grab by hand.
- Needs attention: a title that waits is not on it.

## Impact

- Code: `src/quality/` (the waits, the reason "wait", the two built-ins), `src/acquire/` (the start of the wait, the outcome "waiting", the pacing), the movies and TV modules (the start, the reasons), the profile editor and the activity words.
- Database: migration 0096 (provisional number: another unmerged branch also holds 0096; the one merged second is renumbered) adds `movie.wanted_at` and `series_episode.wanted_at`, stamped by a trigger when monitoring is switched on, and the outcome "waiting" to both search tables' checks.
- Specs: quality-profiles, movies, tv.
- The user guide's pages on finding a movie and adding a series, and `openspec/project.md`.
