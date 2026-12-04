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
