# Tasks

## 1. The change of profile

- [x] 1.1 `axis_tv_withdraw_searches()`: the series' queued searches, locked, a manual search's list never among them; Axis's own cancelled with `axis_job_cancel()`; a person's own kept; a person's narrower ones cancelled and that person's broader search queued again, once (the series' own holds every season's).
- [x] 1.2 `axis_tv_store_enqueue_narrower()`: the narrower searches of `axis_tv_queue_narrower()` record the search they follow in their job's payload.
- [x] 1.3 `search_with_new_profile()`: withdraws, then plans with at most 50 searches or as many as were withdrawn; counts the series' searches queued and running after it (`AxisTvEdited.withdrawn`, `waiting`, `running`).
- [x] 1.4 The history: queued, with what they replace; no new search, with what is queued or running and what each does; the existing texts only when nothing is queued or running.
- [x] 1.5 The notice `profile_waiting`.

## 2. A search running at the change

- [x] 2.1 `AxisAcquireSearchReport.profile_id`: the profile the search judged by.
- [x] 2.2 `axis_tv_run_search()`: a verdict of the profile while the series has another one now searches once more with it, before the narrower searches, or after them when the change came while they were queued.

## 3. Tests

- [x] 3.1 Searches queued with the old profile: four episode searches after a refused pack withdrawn, the season queued whole with the cause "profile", the history counts them, and that search takes the pack (`/tv/profile-change/season-again`).
- [x] 3.2 A person's own searches: their episode search kept, their season search's narrower ones withdrawn and the season queued again as theirs; back again, nothing new, and the history says two are queued already (`/tv/profile-change/person`).
- [x] 3.3 A search running: nothing new, the history says it searches again; it ends refused, searches again with the new profile and takes the pack, no episode searched by itself (`/tv/profile-change/running`).
- [x] 3.4 The notice: a series whose one wanted episode has root's search queued; a new profile queues nothing new, the notice says searches were queued already and not that nothing is wanted, and the history says the search runs with it (`/web/tv/attention`).
- [x] 3.5 Seen failing with the withdrawal switched off (3.1, 3.2) and with the search again switched off (3.3).

## 4. Docs

- [x] 4.1 `docs/07-add-a-series.md`: what a change of profile does to queued and running searches; the Verified note.

## 5. After the review

- [x] 5.1 A search that searches again sets its episodes back first (next search due, the base floor), so the old profile's verdict earns no wait (`/tv/profile-change/again-once`).
- [x] 5.2 The last look at the profile and the narrower searches in one transaction that holds the series' row (`FOR SHARE`), so a change sees the narrower searches or the search sees the change; `openspec/project.md` says what window remains.
- [x] 5.3 A person's narrower search stays queued while that person's search is running (`/tv/profile-change/held-running`).
- [x] 5.4 A series that cannot be searched at the change: its searches withdrawn, none of Axis's own queued, the history and the notice (`profile_later`) say why and when Axis searches (`/tv/profile-change/offline`, `/web/tv/attention`).
- [x] 5.5 The notices on a held series say that the hold is why Axis queued none of its own searches, and what was searched again (`/web/tv/attention`).
- [x] 5.6 A search searches again once for each job (its payload's `searched_again`); a second change's history and notice (`profile_again`) say that it does not search a third time, and its episodes are set back (`/tv/profile-change/again-once`, `/web/tv/attention`).
- [x] 5.7 The fake Prowlarr holds a search's answer until the test lets it go, in place of a five-second delay (`/tv/profile-change/running`).
- [x] 5.8 Seen failing with each of 5.1, 5.3, 5.4 and 5.6 switched off.

## 6. After the second review

- [x] 6.1 A search that does not search again after a change of profile queues no narrower search: its episodes, set back, are left due for the scheduler, which plans a season whole; a person's search of a held series still queues them, since nothing else searches it (`/tv/profile-change/second-change`, `/tv/profile-change/second-change-held`).
- [x] 6.2 A series that cannot be searched at the change: a person's narrower searches withdrawn and that person's search not queued again (`AxisTvEdited.not_asked`); on a held series the history and the notice (`profile_later`) say that the person has to search again once it can be searched (`/tv/profile-change/offline-person`, `/tv/profile-change/offline-held`, `/web/tv/attention`).
- [x] 6.3 The history and the notice `profile_again` say that the search searched again already and does not search again, which is true in a later attempt of its job too; the marker stays for every attempt and after a person's Retry, so a job searches again once at most (`/tv/profile-change/again-once`, `/web/tv/attention`).
- [x] 6.4 The set-back still covers the search's whole season or series: written in Known limits.
- [x] 6.5 Seen failing with each of 6.1 (both parts), 6.2 and 6.3 switched off.
