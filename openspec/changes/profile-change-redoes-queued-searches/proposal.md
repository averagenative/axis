# A new quality profile redoes the searches queued with the old one

## Why

A person adds a series under one quality profile. Its season searches run at once, find season packs, and the profile refuses them, so each season falls back to one search for each episode. Seconds later the person changes the series to a profile that would take those packs. The change searched again only for what was not queued already, and every episode was: nothing was planned, the queued episode searches ran with the new profile and grabbed the season episode by episode, and the old profile's verdict on the packs stood. The history then said "Nothing of it is wanted under it now, so nothing is searched for", and the notice that nothing of the series is wanted, although every episode was.

## What changes

- A change of a series' quality profile withdraws the series' searches that are queued and not running, and that are not a person's own: every search Axis queued itself (on add, by the scheduler, after a failed grab, after an earlier change of profile). It cancels them as the job queue cancels a queued job, and then plans the series afresh under the new profile, so a season with enough wanted episodes gets its season search first (the pack threshold decides, as before).
- A person's own queued search (Search now of an episode, a season or the series; a manual search's list) stays queued and runs with the new profile. The narrower searches that a person's season or series search queued when it took no pack are withdrawn, and that person's search is queued again in their place, with their cause and name, so it passes a held series' hold as theirs did. A narrower search's job records the search it follows (`from_scope` and `from_item` in its payload; no migration).
- A search that is running when the profile changes finishes. When it ends with a verdict that the profile made (none acceptable, waiting, every accepted release blocklisted, or a profile that could not be used) and the series has another profile by then, its episodes are set back as the change sets them, and it searches once more at once with the new one, with the cause "profile" (or the person's own cause and name), in place of its narrower searches. Its last look at the profile and the queueing of its narrower searches are one transaction that holds the series' row. It searches again once for each job, whatever attempt (its payload says so); a later change while it runs is told that it does not search again. A search that does not search again after a change queues no narrower search, so that a season is not searched for episode by episode under the newest profile: its episodes are left due for the scheduler, which searches a season whole. Only a person's search of a held series, which nothing else searches, still queues them.
- A narrower search that a person's search queued stays queued while that search is still running: it cannot be asked for again then, and on a held series nothing else would search.
- A series that cannot be searched at the change (its destination offline) has its searches withdrawn all the same, none of Axis's own queued, and no person's search queued again, since it would fail at once and put its episodes off by the floor; the history and the notice say why, and that Axis searches for it once it can be. On a held series, which nothing searches by itself, they say that the person has to search again then.
- The history and the notice tell these cases apart: searches queued with the new profile (and how many queued with the old one they replace); no new search, because searches for the series are queued or running already (how many, and what each does with the new profile); the series held, or not searchable now, and why; and nothing queued at all, which keeps the existing texts (held, held apart, nothing wanted). They never say that nothing is wanted while searches for the series are queued or running.

## What does not change

- What the plan queues: the scheduler's grouping, the pack threshold, the whole series first when several whole seasons are wanted and none has a file, and the holds of a migrated series and of an episode held apart.
- A change of destination alone, which searches for nothing.
- A running search is never cancelled, and what it grabbed with the old profile stays grabbed.
- Movies, whose change of profile already says that a queued search runs with the new profile.

## Impact

- Capability: `tv` (the requirement "A new quality profile searches again").
- Code: `src/modules/tv/axis-tv.c` (the change and its history), `axis-tv-follow.c` (`axis_tv_withdraw_searches()`, the narrower searches' origin), `axis-tv-store.c` (`axis_tv_store_enqueue_narrower()`), `axis-tv-search.c` (the search again with the new profile), `axis-tv-web.c` (the notices `profile_waiting`, `profile_again` and `profile_later`, and the held variants), `axis-tv.h`, `axis-tv-private.h`, `axis-tv-web.h`; `src/acquire/axis-acquire.h` and `axis-acquire-search.c` (the report says which profile judged).
- Tests: `tests/test-tv.c`, `tests/test-web-tv.c`, and the fake Prowlarr (`tests/axis-test-prowlarr.c`), which can hold a search's answer.
- Docs: `docs/07-add-a-series.md`.
- No migration.
