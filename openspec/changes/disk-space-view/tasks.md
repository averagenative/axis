# Tasks

## 1. The bar of how full a disk is

- [x] 1.1 `axis_web_storage_fullness_bar()` and `axis_web_storage_used_percent()` in `axis-web-storage-view.c`, moved from the dashboard, which calls them
- [x] 1.2 `axis_web_storage_space_block()`: the words in a span and the bar after them for a disk that is online or mounted read-only with a known size; the words alone otherwise; so the list, the disk's page and the live fragment draw it
- [x] 1.3 `axis.css`: the bar's width and spacing in a disk's space
- [x] 1.4 Test: the list with one disk online (bar, its label) and one offline (last known words, no bar), the online disk's page, the offline disk's page (`/web/storage/fullness-bars`); the dashboard's bar unchanged (`/web/storage/dashboard-space`)

## 2. The reads

- [x] 2.1 `axis_storage_get_settings()`, for `tv.air_delay`
- [x] 2.2 `axis-web-storage-disk.c`: the modules' switches read on the main loop; on the page's worker thread, one transaction under a 5-second statement timeout: the series that can still add (LIMIT 20, totals by window), the movies (one row), the largest files (LIMIT 25, named after the limit), the runs not over that reach the disk (LIMIT 4), the latest Space savings figures for it (LIMIT 6); a failure kept for the cards
- [x] 2.3 The placement rule written down (design.md): a title's new files go to the volume of the library folder it is set to

## 3. The cards

- [x] 3.1 **Save space on this disk** (administrators, conversions on): the folders, the plan's link, the runs in hand, the figures; no folder, no video folder, offline or not recognised, read-only mount, no marker, read-only storage
- [x] 3.2 **What will add to this disk**: the series' table in order, the cap and the rest counted, the totals, the movies with a link to Wanted, the limits in words, the modules off, the disk offline
- [x] 3.3 **Largest files on this disk**: size, title linked, file name, pinned and why; read-only, the sentence on moving
- [x] 3.4 The volume page shows the three cards after its library folders; a refused change of path shows none

## 4. The plan from a disk

- [x] 4.1 `GET /conversions/runs/new?volume=<id>`: the volume's movie, TV and other folders ticked, "The library folders ticked below" chosen, a notice; a disk with no such folder ticks nothing and says so; anything else is ignored
- [x] 4.2 `axis_web_storage_checkbox_full()`: a checkbox ticked when the page opens
- [x] 4.3 Tests: the disk's card with its two folders and the link, a viewer without it, the plan with both ticked, a run planned and named on the card, a disk with none (card and plan), a volume that is not one (`/web/conversion-runs/plan-from-disk`); the figures from the latest snapshot only, none yet, the disk offline (`/web/conversion-runs/save-space-figures`)

## 5. What will add, and the largest files: tests

- [x] 5.1 A series on this disk (with a file, aired without, to air, no date), one set to the other disk with a file on this one, one with nothing monitored missing, twenty-one more past the cap, one with only an episode to air; movies monitored with and without a file and not monitored; the other disk's page (`/web/storage/disk/coming`)
- [x] 5.2 The modules off (`/web/storage/disk/coming-modules-off`)
- [x] 5.3 The largest files: a movie's, an unlinked one, a pinned double episode, thirty small files past the cap, a download and another disk's file left out (`/web/storage/disk/largest`)

## 6. Documents

- [x] 6.1 `docs/02-add-disks-and-library-folders.md`: the bar, and acting on a disk that is filling up
- [x] 6.2 `docs/10-convert-a-whole-library.md`: planning a run from a disk's page
- [x] 6.3 `openspec/project.md`: the roadmap's Placement, the known limits
- [x] 6.4 The spec deltas for `storage-volumes` and `conversion-runs`

## 7. Verification

- [x] 7.1 `tests/test-web-storage.c` and `tests/test-web-conversion-runs.c` under the sanitizers
- [x] 7.2 `make check-made-up`
- [ ] 7.3 The four gates on the final code (left to the merge)
