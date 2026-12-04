# Tasks

## 1. The rule and the setting

- [x] 1.1 `tv.pack_fill_threshold` (`AXIS_TV_SETTING_PACK_FILL`): an integer from 0 to 100, default 25, 0 off, on the TV settings page with its label and help.
- [x] 1.2 `axis_tv_fills()`: a file on disk, at least two holes, holes at least the share of the aired monitored episodes, nothing in the way; `axis_tv_fill_text()`: what a fill fills and keeps, in words.

## 2. The search

- [x] 2.1 `judge()`: a search of a season (the pack of that season) or of the series (any pack) that meets the rule takes the pack as a fill, though files it holds are kept by hand, brought over, at the cutoff or not replaced under "Never"; decided against nothing; its match says what it fills and keeps. Still refused: an episode in flight, a monitored episode with no file not aired or held (the reason names it), an anime batch, and what a season search does not take.
- [x] 2.2 `claimed()`: a search's grab of a fill records every present video file of its episodes as staying (`{"keep": id}` in `series_grab.replaces_files`), read under the claim's locks.
- [x] 2.3 `load()`: the releases a grab left an episode without a file for are read for every series, not only an anime series, so that no search takes a fill's pack again for the same hole (`had_before`).

## 3. The import

- [x] 3.1 `ImportData.fill`: a grab that recorded files as staying and is not a person's.
- [x] 3.2 `keep_beside()`: a fill's file that holds an episode with a file is left in the download, a double episode's file that also holds a hole included, with a reason of its own; the words of a file that holds only episodes with files say that a search took it.
- [x] 3.3 `finished()`: a fill that left a monitored episode it was taken for without a file records it on the grab (`AXIS_TV_GRAB_LEFT_HOLES`) and in the history.

## 4. Planning

- [x] 4.1 `plan_one_series()`: a season that meets the rule over its due episodes, with nothing of it in flight and no monitored episode with no file unaired or held, gets a season search first; the scheduler, Search for every wanted episode, a person's Search now of the series and the plan after a change of profile read the setting. The pacing and the fallback to episodes are a season search's.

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
