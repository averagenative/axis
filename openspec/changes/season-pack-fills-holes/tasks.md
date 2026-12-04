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
