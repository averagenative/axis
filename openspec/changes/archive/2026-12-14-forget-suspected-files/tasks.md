# Tasks: I removed these: forget them now

One slice. Tests use the real shell on a loopback port, a real database, a scratch folder as the disk and made-up file names only (Alder, Brannock, notes.txt).

## 1. The library

- [x] 1.1 `axis_library_forget_suspected()`: the files read in one statement, each disk looked at once through its volume's guard, an absence concluded only after the guard's check, then for each absent file the scan's second look and its removal in one transaction under the volume's shared lock and its root's conclusions lock.

## 2. The pages

- [x] 2.1 All files: the tick boxes, the two buttons and the help, for an administrator, on the files the last scan did not find; the notice of a post; the address read without the notice's parts.
- [x] 2.2 `POST /library/files/forget`: the ticked, or the list's filter as it is when posted (at most 500, refused after a newer complete scan); back to the list with the counts.
- [x] 2.3 A library folder's page: the link to its files that the last scan did not find.

## 3. Tests

- [x] 3.1 `/web/browser/actions/forget-suspected`: a viewer, the form, the folder's link, the refusals (a viewer's post, none ticked, 501 ticked, a filter that is not one), the ticked (one forgotten, one there after all, one not in the index), the disk away, the second button refused after a scan and then taking the list, and the next scan keeping the one that was there.

## 4. Documentation

- [x] 4.1 `docs/05-imports-leftovers-and-cleanup-jobs.md`: the section, two rows of What can go wrong, Verified.
