# Design: wait for a better quality, then settle

## The model

A profile's order is a list of tiers (a tier holds qualities that are equals). The wait is one number of days for each tier, `AxisQualityProfile.wait_days[tier]`:

- the first tier waits 0 days: it is taken at once (a profile that took nothing for a while would be a profile that searches in vain);
- no tier waits fewer days than the tier above it, so a lower quality is never accepted sooner than a better one;
- each wait is 0 to 365 days; a tier past the last has none;
- a release of unknown quality, when the profile allows it, waits as the last tier: it ranks after it.

A step is a run of tiers with the same number of days. "2160p at once, 1080p after 14 days, 720p after 45" is three steps.

The wait is by tier, not by quality, because the qualities of a tier are equals: ranking them the same and waiting for them differently would contradict each other. In the editor the wait stays with its place in the order when qualities move, so the waits stay in order; a place added takes the wait of the last one; a place that goes takes its wait with it.

A single line ("the qualities above it at once, those below after N days") was the first idea. The owner asked for a title to step down as days pass, which one line cannot say; the steps say it, and one line is a profile with two steps.

### Stored

The waits are an optional member of the definition, `"wait": [0, 14, 45]`, one number for each tier. The canonical form writes it only when a tier waits, and the reader refuses an array that waits nowhere (it is no canonical form). So every definition stored before reads as no wait and is still canonical, the format stays 1, and the profiles need no migration. A definition with `"wait"` is refused whole by a build from before this change, as any member it does not know; a database a newer build migrated is refused by an older one anyway.

### The checks

`axis_quality_profile_check()` refuses, each about its place (`wait.N`): a wait outside 0 to 365, a first tier that waits, a tier that waits less than the one above; and (about `wait`) a wait past the last tier. The canonical writer writes such a wait as one the reader refuses, as it does for every broken profile.

## When the wait starts

The days count from the later of:

- **when the title became wanted in Axis**: `movie.wanted_at`, `series_episode.wanted_at` (migration 0096). The row's default is the moment it is written; a trigger sets it again whenever its monitoring goes from off to on, whichever statement does it (a film's switch, a season's or a series' monitoring, a migration's). Rows from before have NULL, which reads as `added_at`.
- **its release**: for a film, the day `axis_movie_available()` searches it from: its release date for "in cinemas", its release date plus `movies.released_after` for "released", and its release date for "announced" too (which is searched before it: a film added a year before its release has not waited on its release day). For an episode, the moment it aired by `axis_tv_episode_aired()`: its air date (the day's start, UTC) plus `tv.air_delay`.

Both are worked out each time from the facts (`axis_movie_wait_since()`, `axis_tv_episode_wait_since()`); nothing of the wait is stored.

Edge cases:

- **No known date.** A film with no release date, or an episode with no air date, waits from when it became wanted. (Such a film is searched only when its provider says it is released; such an episode only by hand.)
- **A date that moves.** The start moves with it. A release date moved later than the start moves the wait later: a lower quality accepted yesterday may wait again today. A release date moved earlier shortens the wait. A title that took a release keeps it either way.
- **Monitoring switched off and on.** The title became wanted again, so its wait starts again: a person who switches a film back on is given the better qualities' time again. Switching on what is already on changes nothing.
- **A file.** A film or an episode with a file does not wait (the start is 0): the wait governs the first grab only.
- **A pack.** A release that fills several episodes waits for the latest start among the wanted episodes it fills that have no file: a pack below a step is taken only once every episode it fills has waited that step.
- **No title.** "Try a name" on the Quality page decides with no title and no start: the waits are not applied, and a note says so. An import decides with no start either: what was grabbed (by a search after its wait, or by a person) is not refused by the wait at import.

## The decision

`AxisQualityContext.wait_since_us` carries the start. With no file on disk, a release whose quality waits `d` days (its tier's), when `now < start + d days`, gets the reason `wait`, of the profile's kind, after every other reason of the profile's and before the file on disk's:

> accepted from 2026-12-14: this profile waits 14 days for 2160p first

The day is the day of `start + d days`, in UTC, written as the pages write a day (`YYYY-MM-DD`). What it waits for is every tier that waits fewer days, in words: a resolution that no other tier has is said as the resolution ("2160p"); one shared with a later tier is said quality by quality ("WEB-DL 1080p"). The verdict carries `wait_until_us`, the moment it is accepted from.

Because it is the profile's kind of reason:

- a manual search lists such a release under "Rejected by the profile", with the reason;
- an administrator may grab it by hand with the profile set aside, exactly as any other release the profile rejects. Nothing is added or taken away.

## The search

- The module gives the start: a film's `load()` sets `want->wait_since_us`; a series' `judge()` sets each release's (`AxisAcquireConsidered.wait_since_us`, decided each). Both name each paced row's start (`axis_acquire_want_add_wait()`).
- A search that accepted nothing and found at least one release rejected for the wait and nothing else (not on the blocklist, not left by the module) ends **waiting**: "2 releases were found, and none is taken yet: the profile Wait for 4K waits for a better quality first. From 2026-12-14 the first of the 2 releases it holds back is accepted, if nothing better comes. Of the 2 found: taken only after the profile's wait (2)." A title whose last search waited is wanted, not one that needs attention; a season's search that waited falls back to its episodes as one that found nothing acceptable does (single episodes of the better quality may be there when no pack is).
- **Pacing.** "waiting" paces as "none acceptable": wait the floor and double it, up to its maximum. Then, for every paced row with a step still ahead, `next_search_at` is the earlier of that and the moment the next step is over (`axis_acquire_pace_steps()`, `least()` in the one statement). So a title is searched again when each step lifts, however far the back-off had grown, and never sooner than the floor otherwise. A person's look (a manual search) moves no schedule, as before.
- **Releases seen before.** No release is kept to be taken later. When a step lifts, the search asks the indexer layer again, which answers from its stored searches while they are fresh by the existing rule (`indexers.cache_life`, fifteen minutes) and asks the indexers otherwise. As the floor is hours or days, a search at a step asks the indexers as usual.

## The pages

- A film's reason (its page's state line, and Wanted movies' "Why") and an episode's (its row, and Wanted episodes) begin, while it waits, with `axis_quality_waits_text()`: "Waiting for 2160p: 1080p is accepted from 2026-12-14, 720p from 2027-01-13." Only the steps still ahead are said; "Waiting for" names what is accepted now. Nothing is said once every step is over, for a title that is not monitored, not out yet, or has a file.
- The profile's page says its waits in words ("2160p at once; 1080p after 14 days; 720p after 45 days, ...").
- The editor puts "accepted after N days" beside the first quality of each place ("accepted at once" for the first, "accepted as the one above" for an equal), with help on the trade-off: waiting gives a better release time to appear, and the title arrives later when none does. While Better releases is "never" it says that a lower quality, once taken, stays.
- Needs attention gets nothing.

## The built-ins

Both are made of the existing machinery and are reasoning, never compared with real indexer results.

- **Best available** is the built-in Anything renamed (slug `anything` kept): every quality but recordings, best first, then unknown quality and disc images; upgraded until a 1080p WEB-DL. The start-up sync of the built-ins writes the new name.
- **Small preferred** (`small_preferred`): WEB-DL and WEBRip 1080p first (HEVC preferred by 100, as Small 1080p), then BluRay 1080p, HDTV 1080p, WEB-DL and WEBRip 720p, BluRay 720p, HDTV 720p. Sizes in MiB a minute: web 1080p 3 to 70 (6.6 GiB for a 97-minute film), BluRay 1080p 6 to 110, HDTV 1080p 4 to 70, 720p 2 to 40 (BluRay 3 to 50); at most 12 GiB. Not upgraded. The start-up sync writes it.

No built-in waits: a wait is a choice about a person's patience, and built-ins stay simple. The guide shows how to add one to a copy.

## Alternatives not taken

- **Store when the wait started.** It would freeze a moved release date, and would need writing on every change of profile and monitoring. Working it out each time from the facts needs only when the title became wanted.
- **A new outcome only on pages.** Telling "waiting" from "none acceptable" by reading the releases of a search on every page would read a dozen rows per title; the outcome is one word on the search's row.
- **Keep the releases seen and grab one when the step lifts, without asking.** The stored releases are hours or days old by then, and the indexer layer already decides when a stored answer is fresh enough.
