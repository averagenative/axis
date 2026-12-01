# A disk's page for a disk that is filling up: save space on it, what will add to it, its largest files

## Why

When a disk fills up, its page (`/storage/volumes/<id>`) says how much is free and which library folders are on it, and nothing more. To act, an administrator has to know which folders are on that disk, go to Conversion runs, tick those folders by hand, and guess the rest: which series and movies will still download onto this disk, and which files on it are the large ones. The answers are in the database already; the page does not show them. The free space itself is a line of figures, while the dashboard draws a bar for each disk that reads at a glance.

## What changes

- **The bar of how full a disk is.** The dashboard's bar (`fullness_bar()`, an SVG of the share used, in the warning colour from 90 percent, labelled "N% used" for a screen reader) is drawn beside the space of every disk on **Disks and library folders** and in **State of this disk** on a disk's page, from the same function and styles. A disk that is offline, or whose size is not known, keeps its words and has no bar. The bar is part of the live fragment of a disk's space, so it follows the disk's checks.
- **Save space on this disk** (administrators, while conversions are switched on): a card that names the disk's movie, TV and other library folders and links to **Plan a conversion run** with those folders ticked (`/conversions/runs/new?volume=<id>`). The plan form honours `volume` by ticking the disk's video folders and choosing **The library folders ticked below**; the run is an ordinary run of scope `roots`, so nothing new is stored. The card lists the runs not over that already reach one of the disk's folders, each linked, and what the latest Space savings figures project for the disk, by profile (the existing `estimate_fact` rows of report `volume`). It says plainly when there is no library folder, no video folder, the disk is offline or not recognised (no plan offered), mounted read-only (no plan offered), has no marker, or read-only storage is on.
- **What will add to this disk** (everyone who can see the page): the series set to a library folder on the disk with monitored episodes that have no file, each with how many aired and how many are still to air, its next air date, linked to the series' page; the series with an aired episode missing first, the most recently aired first, then the others by their next air date; twenty at most, the rest counted. Under it, how many monitored movies set to the disk have no file, linked to Wanted. The card says that Axis does not know how big a file will be, so this is a count and not a size, and that a title's new files go to the library folder it is set to whatever disk its other files are on. A series or movie is counted on the disk of the library folder it is set to, because that is where an import places its new files (see design.md).
- **Largest files on this disk** (everyone who can see the page): the 25 largest files of the disk's library folders (not of a downloads folder), each with its size, the movie or series it belongs to (linked; a series' file with its episode), its file name beside it, never a path as its label, and whether it is pinned (more than one link, in a download folder, or both). Read-only.

Nothing is written by any of it. No migration: the plan's preselection is a query parameter of the existing form, and a run planned from it is a run of scope `roots`.

## Not in this change

- **Moving files between disks.** That is the planned **Placement** (a planner that proposes moves between volumes as a list you review, run as copy, verify and rename jobs). The largest files card has no action; it says in one sentence that Axis cannot move files to another disk yet.
- **The size of what will come.** Axis does not know how big a release is until it is chosen, and the card does not guess from a profile or from the series' other files.
- **A run that covers one series** is not listed as reaching the disk: it is about a series, wherever its files are.
- **A new estimate.** The saving shown is the Space savings figures as they are; when they are older than the files, the card says when they were made.

## Impact

- Capabilities: `storage-volumes`, `conversion-runs`.
- Code: `src/web/axis-web-storage-disk.c` (new), `axis-web-storage-pages.c`, `axis-web-storage-view.c`, `axis-web-storage-dashboard.c`, `axis-web-storage-private.h`, `axis-web-conversion-runs.c`; `src/storage/axis-storage.c`, `axis-storage.h` (`axis_storage_get_settings()`, to read `tv.air_delay`); `data/web/axis.css`.
- Database: none.
- Tests: `tests/test-web-storage.c` (`/web/storage/fullness-bars`, `/web/storage/disk/coming`, `/web/storage/disk/coming-modules-off`, `/web/storage/disk/largest`, `/web/storage/disk/coming-held`, `/web/storage/disk/coming-air-delay`, `/web/storage/disk/largest-names`, `/web/storage/disk/largest-downloads-only`, `/web/storage/disk/card-failure-alone`), `tests/test-web-conversion-runs.c` (`/web/conversion-runs/plan-from-disk`, `/web/conversion-runs/save-space-figures`).
- Documents: `docs/02-add-disks-and-library-folders.md`, `docs/10-convert-a-whole-library.md`, `openspec/project.md`.
- Not run: none of it has been seen on a real server or against a real library.
