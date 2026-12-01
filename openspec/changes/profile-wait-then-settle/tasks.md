# Tasks

## 1. The model

- [x] 1.1 `AxisQualityProfile.wait_days` by tier, the optional member `wait` of the definition (written only when a tier waits), its checks by place (`wait.N`), and the profile in words (`/quality/wait/format`, `/quality/wait/steps`).
- [x] 1.2 `AxisQualityWaits`: the days of a quality, the next step ahead, and the waits in words for the pages (`/quality/wait/steps`, `/quality/wait/words`).
- [x] 1.3 The decision: `AxisQualityContext.wait_since_us`, the reason `wait` with its day, `AxisQualityVerdict.wait_until_us`; not with a file on disk; noted with no start (`/quality/wait/decision`, seen failing with the check switched off).
- [x] 1.4 The fuzz target generates waits and a start, and checks that nothing is accepted before its wait and that a day goes with every wait.

## 2. The built-ins

- [x] 2.1 Anything is called Best available, its slug kept (`/quality/builtin/best-available`, `/quality-db/builtins`).
- [x] 2.2 Small preferred, against Small 1080p on the same names (`/quality/builtin/small-preferred`).

## 3. The database

- [x] 3.1 Migration 0096 (provisional number): `movie.wanted_at`, `series_episode.wanted_at`, the trigger that stamps them when monitoring is switched on, and the outcome "waiting"; the schema manifest (`/db/migrate/profile-wait-on-rows`: rows from before keep NULL and read as added; a row written after has it; on again when on stamps nothing).

## 4. The search

- [x] 4.1 The start of a film's wait (`axis_movie_wait_since()`, `/movies/unit/wait-since`) and of an episode's (`axis_tv_episode_wait_since()`, `/tv/unit/wait-since`); a pack waits for the latest of the episodes it fills.
- [x] 4.2 The outcome "waiting", wanted and not needing attention (`/movies/wait/then-settle`, `/tv/wait/episode`).
- [x] 4.3 The pacing: no later than the next step, never sooner than the floor (`axis_acquire_pace_steps()`; `/movies/wait/then-settle`, seen failing with the cap switched off; `/tv/wait/episode`).
- [x] 4.4 Monitoring switched off and on starts the wait again (`/movies/wait/start`, `/tv/wait/episode`).
- [x] 4.5 A manual search lists a waiting release with its reason; a grab by hand sets the profile aside (`/movies/wait/by-hand`).

## 5. Pages

- [x] 5.1 A film's and an episode's reason say what they wait for and from when (`/movies/unit/wait-since`, `/tv/unit/wait-since`, the Wanted lists through the same reasons).
- [x] 5.2 The editor: "accepted after N days" for each place, its checks beside the place, a place added or removed, the help on the trade-off and on Better releases (`/web/quality/waits`).
- [x] 5.3 The activity's words for "waiting".

## 6. After the review

- [x] 6.1 Small preferred takes the smaller release first within a place: the profile option `small` (`/quality/builtin/small-first`, seen failing with the key off; `/web/quality/small-first`; the fuzz invariants).
- [x] 6.2 "Waiting" outranks "exhausted", in the cascade and in `try_grabs()` (`/movies/wait/outranks-exhausted`, seen failing).
- [x] 6.3 A step lifts at 00:00 UTC of the next day (`/quality/wait/lift-is-a-day-start`, seen failing; the existing waits' expectations moved by the rounding).
- [x] 6.4 The editor keeps each place's wait with the place and repairs a wait that would break the rules, with a note (`/web/quality/wait-places`, seen failing).
- [x] 6.5 "Which profile would take them" counts the tried profile's waits (`/movies/wait/tried-profile`, `/movies/unit/wait-since`, `/tv/unit/wait-since`, seen failing).
- [x] 6.6 A profile saved with other waits, and an air date that moves, bring the next search of what waits forward (`/movies/wait/repaced`, `/tv/wait/repaced`, seen failing).
- [x] 6.7 One clock: the search reads the database's; a step's next search is at least an hour on (not tested: the database's clock cannot be moved in a test).
- [x] 6.8 The profile page says what Better releases means for a release taken (`/web/quality/small-first` reads the page; the wording is in `waits_words()`).

## 7. Records

- [x] 7.1 The guide: "Wait for a better quality, then settle" on the movie and series pages.
- [x] 7.2 `openspec/project.md`: the decision, the built-ins, the limits.
