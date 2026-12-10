## The representation

A link (`movie_file`, `series_file`) keeps its columns `kept` and `kept_how`. A file is brought over when `kept` is set, `kept_how` is `brought` and `hand_how` is `brought`. A file is kept by hand when `kept` is set and it is not brought over. `src/library/axis-library-keep.h` holds the definitions once: `AXIS_LIBRARY_SQL_BROUGHT`, `AXIS_LIBRARY_SQL_KEPT_BY_HAND` and `AXIS_LIBRARY_SQL_FILE_KEPT_BY_HAND`.

A new column was the other choice, and it was rejected. The protection against another release reads `kept` in many places. If a brought-over file stopped setting `kept`, every one of those places would need a second test, and one missed place would let a search replace a file that the migration promised not to touch. With `kept` unchanged, no path that refused another release before can stop refusing. Only the conversion side changes its question, from "is it kept" to "is it kept by hand", and it asks through one SQL definition. This also needs no migration.

## The two helpers

`axis_library_conversion_may_replace(kept_by_hand, convert_kept)` answers whether a conversion may replace a file. A file that is not kept by hand may always be replaced. A file kept by hand may be replaced only with the choice (`convert_kept`). It is asked by the conversion gate G11b, by a run's list, and by the single request's confirmation.

`axis_library_release_may_replace(upgrades_never, kept, brought)` answers whether another release may replace a file by itself. It returns MAY, NEVER, BROUGHT or KEPT. The setting is read first, so the marks can only bind more, never less. `axis_library_release_needs_tick()` is true for KEPT and BROUGHT: a manual grab then needs the tick that names the file. NEVER needs no tick, because the person's own grab is the point of the setting. `axis_library_release_said()` is for the words only: while the setting is never, a brought-over file is named as any file Axis has, since "not upgraded automatically" says nothing then; the tick it needs is still that of the refusal itself. `axis_library_upgrades_never(settings)` is the one reader of the setting. It is asked by:

- a film's search `load()`, a series' judgement of a release, and its wanted episodes (`axis_tv_episode_upgradable()` takes the rules);
- the one-click grab, and an import's check of a file it would replace;
- the quality decision, which gives the reason `upgrades_never` (a proper or a repack included, waived by a person's grab with the profile set aside);
- the films list and the series' schedule, which show no "Upgrade wanted" while the setting is never.

## The setting, its order and its default

`quality.upgrades` is declared by the Quality profiles module, with the values `never` and `profile`. The default is `never`. An existing database has no stored value, so it reads the default, and so a migration is not needed. This changes behavior for an upgraded installation by design: the owner decided that Axis never replaces a file it has unless a person asks. The profile rules are the second question, asked only when the setting says `profile`. Axis has no RSS feature, so no feed path exists that could skip the setting.

## Existing runs

A run stores its left-out counts when its list is made. Those counts are history: they say what the run did when it was planned. Working them out again would change what the run shows after the fact, and would move files into a list that a person confirmed. So a run planned before this change keeps its counts. It shows brought-over files under "Kept by hand", and its list names each one "Brought over: not kept any more, a new run would list it". "Add these N files to the run" still adds them, and they are listed then as ordinary files.

## The bulk switch

"Let Axis upgrade these files" on a connection (`/migrate/<id>/release`) shows a confirmation with the count and only clears the marks. It searches nothing at once. The scheduler then finds the upgrades at its ordinary pace, so the search budget is unchanged. The switch and the per-title "Let Axis upgrade it again" are offered only while the setting is `profile`, because with `never` clearing the marks changes nothing. The bulk switch is per connection, and it disappears with a forgotten connection (a known limit, unchanged).

## Where another release is refused, and the test of each

| Path | Test |
| --- | --- |
| Film: its state (no "Upgrade wanted"), and so the scheduler and the search after a change of profile | `/movies/unit/upgrades-never` |
| Film: scheduled search and Search now (the same `load()` a request's approval queues) | `/web/movies/upgrades-never` |
| Film page and list: no "Upgrade wanted", manual search rejection, Grab this one | `/web/movies/upgrades-never` |
| Episode: search, wanted episodes, due list, a pack holding an episode with a file | `/tv/unit/upgrades-never`, `/tv/brought-and-never` |
| Quality decision, the reason `upgrades_never`, a proper or a repack | the never block in `/quality/upgrades` |
| Import of a grab Axis made over a file; "import anyway" and a person's set-aside grab pass | `/import/upgrade-never` |
| One-click grab (Grab, Grab it anyway) | `/web/movies/upgrades-never`, `/tv/brought-and-never` |

Conversion side: `/conversion-runs/list/kept` (both kinds in one database, and the history of an old run) and the gate-kept test in `tests/test-conversion.c`. The fixtures of the database tests set `quality.upgrades` to `profile`, because those tests check the profiles' rules.

## Known limits

- The per-file control on an episode decides by whether every kept file of the episode is brought over, so an episode with one file of each kind offers "Stop keeping it by hand".
- No bulk switch exists after a connection is forgotten.
