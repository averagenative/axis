# A season pack fills a season that is partly on disk

## Why

A season of eight episodes had five on disk and three missing. Three of eight is below the pack threshold (`tv.pack_threshold`, 50 percent), so the scheduler searched each missing episode by itself. The indexers had only season packs of it. Each episode search refused them as other episodes, and a season search would have refused them too: a season search refuses a pack when any episode it holds has a file that no search may replace (Better releases "Never", a file kept by hand, a file brought over from Sonarr, or a file at its profile's cutoff). The three episodes stayed missing, although one pack had them all.

A person could already take such a pack with one click, which replaces nothing (`grab-fills-missing-episode`). No search could.

## What changes

- A new setting, `tv.pack_fill_threshold` ("Fill a season that is partly on disk with a season pack when this share of it is missing, in percent"): default 25, from 0 to 100; 0 turns fills off, as 0 means off in other settings.
- A search of a season, or of the whole series, takes a whole-season pack as a fill when the season has a file, at least two of the pack's monitored aired episodes have no file and are wanted, and they are at least that percentage of its aired monitored episodes. It takes the pack although the pack holds episodes whose files no search may replace. Nothing is replaced: the grab records that it is a fill and the episodes it fills (`{"fill": [ids]}` in `series_grab.replaces_files`), and every present video file of the pack's episodes as staying (`{"keep": id}`), as a one-click grab does, so its import places only the files of the episodes it fills. An unmonitored episode with no file gets no file from a fill. An anime range of absolute numbers that is exactly whole seasons is a season pack, and can fill too. Under Better releases "As each quality profile says", a file below its cutoff stays too: a fill never upgrades.
- Still refused: a pack that holds an episode in flight, an episode with no file that is held after migration, monitored or not, or a monitored episode with no file that has not aired. The reason then names that episode. What a season search does not take (another season, several seasons, an anime batch that is not whole seasons, a release numbered beyond the series' data) is unchanged.
- The import of a fill leaves in the download every file of the pack that holds an episode with a file, one that also holds an episode with no file (a double episode) included, with its reason: a fill never gives an episode a second copy. It also leaves the file of an episode it does not fill, or that is no longer monitored, or held, or whose file a scan did not see lately. An episode the pack fills that got no file is recorded on the grab and in the history, and no search takes the same pack again for it while it is monitored and has no file (the record that anime batches already use, `had_before`; Grab it anyway still takes it), so the scheduler searches it by itself.
- A person's Grab of a pack that a search accepted as a fill is a fill too: it keeps every file in every Better releases mode, as its words say, and sends nothing when what it was found to fill has files.
- Planning: the scheduler, a person's Search now of the whole series, Search for every wanted episode, and the plan after a change of quality profile plan one search of a season that meets the same rule over its due episodes, instead of one search for each episode. When that search takes no pack, it falls back to the episodes at once and waits as any search that found nothing (the floor, doubled), so it neither runs every round nor holds the episode searches up.
- Words: the release's match, the grab's reason and the series' history say "it is taken to fill 3 episodes with no file (S01E06, S01E07 and S01E08), and nothing is replaced: 5 files are kept, those of S01E01, ...". The settings page shows the new setting with its help.

## What does not change

- `tv.pack_threshold` and the season search it plans.
- A person's one-click grab of any other release (Grab it anyway on a refused pack included), and its import, which places a double episode's file beside the kept one as before.
- A search of one episode, which never takes a pack as a fill.
- Holds: a series or an episode held after migration is not searched, and a held episode is not filled.
- Movies.

## Impact

- Capability: `tv` (a new requirement "A season search fills a season that is partly on disk"; "Episodes are searched for when they air and until found", "Episode files are linked to the episodes Sonarr names, and kept", "An episode's file kept by hand is not upgraded by itself" and "One click takes a release for the episodes that have no file, and replaces nothing" modified) and `import` (a new requirement for the import of a fill).
- This change builds on `grab-fills-missing-episode`, which is not archived yet: the two requirements of `tv` it modifies are written here as that change leaves them, so this change is archived after it.
- Code: `src/modules/tv/axis-tv-search.c` (`judge()`, `claimed()`, `load()`, `hand_preview()`), `axis-tv-follow.c` (`plan_one_series()`), `axis-tv-import.c` (`resolve()`, `keep_beside()`, `finished()`), `axis-tv-state.c` (`axis_tv_fills()`, `axis_tv_fill_text()`, `axis_tv_judged_fill()`, `axis_tv_fill_hole()`), `axis-tv-web-view.c` (the words beside Grab), `axis-tv.c` (the setting), `axis-tv.h`, `axis-tv-private.h`; `src/acquire/axis-acquire-search.c` and `axis-acquire.h` (a one-click grab that keeps every file).
- Tests: `tests/test-tv.c` (`/tv/fill/...`), `tests/test-web-tv.c` (the setting on the settings page).
- Docs: `docs/07-add-a-series.md`, `openspec/project.md`.
- No migration: `series_grab.replaces_files` exists and takes any array, and a setting needs no table. A grab from before this change has no fill entry and behaves as before.
