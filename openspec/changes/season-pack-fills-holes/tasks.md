# Tasks

## 1. The rule and the setting

- [x] 1.1 `tv.pack_fill_threshold` (`AXIS_TV_SETTING_PACK_FILL`): an integer from 0 to 100, default 25, 0 off, on the TV settings page with its label and help.
- [x] 1.2 `axis_tv_fills()`: a file on disk, at least two holes, holes at least the share of the aired monitored episodes, nothing in the way; `axis_tv_fill_text()`: what a fill fills and keeps, in words.

## 2. The search

- [x] 2.1 `judge()`: a search of a season (the pack of that season) or of the series (any pack) that meets the rule takes the pack as a fill, though files it holds are kept by hand, brought over, at the cutoff or not replaced under "Never"; decided against nothing; its match says what it fills and keeps. Still refused: an episode in flight, an episode with no file that is held, monitored or not, a monitored episode with no file not aired (the reason names it), an anime batch that is not whole seasons, and what a season search does not take. An anime range of absolute numbers that is exactly whole seasons is a season pack, and can be a fill.
- [x] 2.2 `claimed()`: a search's grab of a fill records that it is a fill and the episodes it fills (`{"fill": [ids]}`), then every present video file of its episodes as staying (`{"keep": id}`), in `series_grab.replaces_files`, read under the claim's locks.
- [x] 2.3 `load()`: the releases a grab left an episode without a file for are read for every series, not only an anime series, so that no search takes a fill's pack again for the same hole (`had_before`).

## 3. The import

- [x] 3.1 `ImportData.fill`: a grab whose `replaces_files` has the fill entry, not bound; it replaces nothing, with or without keep entries.
- [x] 3.2 `keep_beside()`: a fill's file that holds an episode with a file is left in the download, a double episode's file that also holds a hole included, with a reason of its own; the words of a file that holds only episodes with files say that a search took it.
- [x] 3.3 `finished()`: a fill that left an episode it fills without a file, still monitored and not held, records it on the grab (`AXIS_TV_GRAB_LEFT_HOLES`) and in the history, in a fill's words, an anime range's included.

## 4. Planning

- [x] 4.1 `plan_one_series()`: a season that meets the rule over its due episodes, with nothing of it in flight, no episode with no file held, monitored or not, and no monitored episode with no file unaired, gets a season search first; the scheduler, Search for every wanted episode, a person's Search now of the series and the plan after a change of profile read the setting. The pacing and the fallback to episodes are a season search's.

## 5. Tests

- [x] 5.1 Eight episodes, five with files, Better releases never: the scheduler plans the season; the pack is grabbed as a fill with five keep entries and the words in its reason and the history; the import places the three, each kept file keeps its path and inode, the pack's five copies are left with their reason, nothing is recycled, the download is removed (`/tv/fill/season`).
- [x] 5.2 One hole of four: no fill, the episode searched by itself (`/tv/fill/one-hole`). Two holes of ten: no fill at 25, a fill at 20 (`/tv/fill/share`). Off at 0, and which profile would take it agrees with the search both ways (`/tv/fill/off`).
- [x] 5.3 A file kept by hand, a brought-over file kept and one let go, every file below the cutoff under "profile": all stay, links and marks unchanged (`/tv/fill/keeps-every-file`).
- [x] 5.4 A held episode, an unaired episode, an episode in flight: the pack refused, the episodes searched by themselves (`/tv/fill/refused`).
- [x] 5.5 A double episode's file over a kept episode and a hole: left with its reason, the hole recorded, the same pack refused again, the episode searched by itself (`/tv/fill/double-episode`).
- [x] 5.6 No pack found: the episodes at once, the season's search paced and then planned again (`/tv/fill/falls-back`).
- [x] 5.7 A change of profile and a person's Search now of the series plan the season; Search now of the season takes the fill (`/tv/fill/person-and-profile`).
- [x] 5.8 The rule's bounds and words (`/tv/unit/fill-words`); the settings page's field and its bounds (`/web/tv/fill-setting`).
- [x] 5.9 The tests of refusals and of one click from before fills turn fills off, so that they still see the pack refused (`fills_off()`).
- [x] 5.10 Each part seen failing with it switched off: the fill in `judge()`, the planning, the keep entries, the double episode's refusal, the hole's record, the record read for every series, the episodes that stop a fill, the two-hole minimum, the setting, the words, 0 as off, and the import's knowledge of a fill.

## 6. Docs

- [x] 6.1 `docs/07-add-a-series.md`: "Fill a season that is partly on disk", the kept-by-hand and Better releases paragraphs, the double episode section, What can go wrong, Verified.
- [x] 6.2 `openspec/project.md`: the series notes and the known limits (the whole pack downloaded, mixed qualities, the kept episodes shown as downloading, the double episode known only at the import).

## 7. Fixes after the review

- [x] 7.1 An episode held after migration with no file stops a fill, monitored or not, in `judge()` and in the plan; the reason says so. A fill's grab names, and its import places files on, only the episodes it fills (`Held.fills`, `{"fill": [ids]}`); `keep_beside()` leaves the file of an episode not in that list, or no longer monitored, or held, with its reason (`/tv/fill/refused`, `/tv/fill/import-wanted`, `/tv/fill/double-episode`).
- [x] 7.2 A person's Grab of a release a search accepted as a fill is a fill: `hand_preview()` knows it by the fill words in the candidate's match (`axis_tv_judged_fill()`), keeps every file in every Better releases mode and gives the fill's words; `claimed()` records the fill for the claimed episodes that are still holes (`axis_tv_fill_hole()`), and the grab is refused when none is; the releases page shows the match, not the ordinary one-click sentence, beside Grab (`/tv/fill/one-click`, a file at its cutoff included).
- [x] 7.3 An anime range of whole seasons: the docs say it can be a fill; `finished()` uses a fill's words and records only the episodes it fills (`/tv/fill/anime-range`).
- [x] 7.4 The grab marks the fill itself; the import reads the mark strictly and needs no keep entry (`/tv/fill/marked`). No migration.
- [x] 7.5 A fill's import places no file on an episode with a linked video file in the state "suspected"; the existing rules decide afterwards (`/tv/fill/suspected`).
- [x] 7.6 The had-before query names only monitored episodes, and of a fill only the episodes it fills; the `had_before` refusal says that Grab it anyway takes it (`/tv/fill/double-episode`).
- [x] 7.7 Each new test seen failing with its fix switched off.

## 8. Fixes after the second review

- [x] 8.1 An episode whose linked video file a scan marked "suspected" is neither a hole nor a file kept, in `judge()`, `plan_one_series()` and `keep_beside()` (`AxisTvEpisode.file_suspected`, read with the episodes); `axis_tv_fill_hole()` says the same (`/tv/fill/suspected`, a round after the first fill included).
- [x] 8.2 Grab it anyway on a release its search judged a fill, which the profile rejected (a wait or another rule), is a fill in every Better releases mode: `grab_fills()` and `hand_preview()` treat `set_aside` "anyway" as Grab; the page, the reason and the history say the fill's words. Grab this one and Grab it by force are never fills; the confirmation of Grab this one on such a release says that it is not the fill (`/tv/fill/waiting`, `/tv/fill/waiting-never`, `/web/tv/fill-grab`). The `had_before` sentence says what Grab it anyway does, case by case.
- [x] 8.3 The releases page fills from the season as it is when drawn, and says "The season changed since this list was made" when that differs from what the search stored; with nothing left to fill it offers no button and says why (`/web/tv/fill-grab`).
- [x] 8.4 Whether a stored release is a fill is a column, `series_candidate.fill_ids` (migration `20261204180945_series_candidate_fill_ids`: NULL for any release from before, `'{}'` for a row whose words say it is a fill, a fill whose episodes were not recorded), written by `candidates_stored()` and read by `grab_fills()`, `hand_preview()` and the releases page; `axis_tv_judged_fill()` is gone and the words are words only (`/tv/fill/stored`, `/db/migrate/series-candidate-fill-ids`).
- [x] 8.5 The had-before record refuses a fill only when every episode it would fill now is one the record names (`/tv/fill/had-before-fills-now`).
- [x] 8.6 No search takes a release that holds an episode held after migration with no file, monitored or not, a fill or not, with a reason that names it and says what Grab it anyway and Grab this one do; `match()` leaves the file of a held episode in the download for any grab but one by hand. An unmonitored episode that is not held and has no file is still placed by an ordinary pack: that file is its only copy (`/tv/season-pack/held`, `/tv/fill/series-scope-held`).
- [x] 8.7 Each new test seen failing with its fix switched off.
- [x] 8.8 `docs/07-add-a-series.md`, `docs/16-migrate-from-radarr-and-sonarr.md`, `openspec/project.md`, the proposal and the tv and import deltas say so.
