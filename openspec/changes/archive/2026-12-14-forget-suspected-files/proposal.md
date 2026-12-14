# I removed these: forget them now

## Why

A person who removes files from a disk themselves sees them listed as "Not found by the last scan" until a second complete scan, an hour or more later, marks them missing, and the Needs attention line about them stays as long. The record of a missing file can be removed at once from its own page (Remove this record now), one file at a time and only once it is missing. A person who removed a season's worth of files wants to say so once.

## What changes

- **All files, Scan state "Not found by the last scan (suspected)"**: for an administrator the list is one plain form, with a tick box on each such file, the button "I removed these: forget them now", and a button for every file of the list: "I removed all N files of this list: forget them now" (N at most 500; when the list holds more or its count is not known, "I removed all the files of this list: forget the first 500 now").
- **A library folder's page** links an administrator to that list for the folder and the folders below it ("Files here and below that the last scan did not find").
- **The post** (`POST /library/files/forget`, an administrator's, with the CSRF check) names the ticked files (`pick_<id>`, at most 500) or, for the second button, takes what the list's filter (carried in the form) holds when it is posted, at most 500, and refuses with 409 when a complete scan finished after the list was shown (`since`). For each file, `axis_library_forget_suspected()` looks on its disk first, read only, through its volume's guard as a scan does: a file that is not there, while the guard's check after the look still passes, is marked missing as the scan's second look would mark it, and its record is removed by the scan's own statement (`axis_library_index_remove_missing()`, which `axis_library_forget_missing()` uses), its links going with it, under the lock the scan's conclusions are made with; a file that is there after all is left as it is, not marked present, for the next scan to find; a file whose disk is away or does not answer, or that cannot be looked at, is left too. The answer is a redirect back to the list with the counts, and the list says what became of the files.

## What does not change

- Nothing on any disk is changed. Remove this record now on a missing file's page stays as it is.
- The scans' own conclusions and the retention of missing files.
- No hand-written script: tick boxes and buttons of a plain form.

## Impact

- Capability: `library-browser` (added: "Files a person removed are forgotten at once").
- Code: `src/library/axis-library-forget.c` (new), `src/library/axis-library.h`, `src/web/axis-web-browser-actions.c` (the post), `src/web/axis-web-browser-pages.c` (the form, the notice, the link from a folder's page; the list's address read without the notice's parts), `src/web/axis-web-browser-view.c` and `axis-web-browser-private.h` (the table with tick boxes).
- Tests: `tests/test-web-browser.c`, `/web/browser/actions/forget-suspected` (seen to fail when a file that is there after all is forgotten).
- Documentation: `docs/05-imports-leftovers-and-cleanup-jobs.md`.
- No migration.
- Not run: a real server, a real library and a browser.
