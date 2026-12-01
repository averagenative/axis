# Design

## Where a title's new files go

"What will add to this disk" must count a title on the disk its next file will be written to, not on the disk its files are on now. A series brought over from Sonarr, or found by a scan, can have seasons on two disks; a movie can have an old file on one disk and be set to a folder on another.

The rule is the importer's:

- The owner of a download fills the import's target with the title's library folder: `target->root_id = d->series->root_id` for a series (`resolve()` in `src/modules/tv/axis-tv-import.c`), `movie.root_id` for a movie (`resolve()` in `src/modules/movies/axis-movies-import.c`).
- The import refuses to run without it ("The title has no destination root: choose one on its page", `no_root`, in `axis_import_run()` of `src/import/axis-import-run.c`), opens that folder on its volume, and places each file under the title's own folder built from its name, year and identifier (`Show (Year) {tvdb-N}/Season 01/...`, `axis_import_names_for()`; `place_unit()` makes the series' and season's folders when needed).
- Nothing in the import looks at where the title's other files are. An upgrade of an episode whose old file is on another disk writes the new file to the series' folder and retires the old one into the recycle folder of its own disk.

So a title's next file goes to the volume of `library_root` of `series.root_id` (or `movie.root_id`). The card counts a series or movie on that volume, and only there. A series whose `root_id` is NULL (its library folder was removed) is on no disk's card: the import would block it, and the series' page says so.

The card says it in one sentence, for the reader who sees a series on this disk whose files are elsewhere.

## What will add

### Which episodes

An episode counts when it is monitored (`series_episode.monitored`), not gone (`gone_at IS NULL`), and has no file in the library: no `series_file_episode` row whose `series_file` and `library_file` exist with `state = 'present'`. That is the TV module's own "has a file" (`episodes_select` and `classes_select` in `axis-tv-store.c`). An episode in a grab or downloading still counts: its file has not arrived.

It has aired when its air date is after 1970-01-01 (a date on or before is a placeholder, as `axis_tv_episode_aired()` reads it) and on or before the last aired day. The last aired day is today in UTC less `tv.air_delay` (one hour by default), the TV module's rule: the setting is read through the storage's settings store (`axis_storage_get_settings()`, new), and the default is used when the TV module is not registered. Every other counted episode is "still to air", those with no air date included. The next air date is the earliest air date after the last aired day.

### Which movies

A movie counts when it is monitored and has no `movie_file` whose `library_file` is present, the movies module's own test (`axis-movies-brought.c`). The card gives the number and links to Wanted; it does not split released and not released, which is the movies module's availability rule and would need its facts.

### The order

The series most likely to add soonest come first:

1. A series with an aired episode missing, before one with none: those are being searched for now, and can arrive today; an episode to air cannot arrive before its air date.
2. Among those, the one whose latest missing episode aired most recently first: a release of a recent episode is found sooner than one of an old gap, which may never be found.
3. Then the series with only episodes to air, by their next air date, the soonest first; those with no date known last.
4. Ties by title, then id, so the same data gives the same order.

Twenty series at most (`SERIES_CAP`); the number of series beyond them is given ("And 3 more series."), and the sentence over the table gives the totals over all of them.

### The modules

The card reads the switches of the TV and Movies modules on the main loop (`axis_web_storage_disk_new()`): with TV off, no series are read and no series' page is linked (its routes answer 404); with Movies off, no movies. With both off, the card says that Axis downloads nothing to the disk.

## Save space on this disk

### The plan

A library folder is on one volume (`library_root.volume_id`), so "this disk" is a run of scope `roots` with the disk's movie, TV and other folders (the kinds a run looks at). The card links to `/conversions/runs/new?volume=<id>`. `handle_new()` reads `volume` (digits only; anything else is no disk), `plan_run()` reads the volume as storage knows it (no I/O), and `plan_done()` ticks the folders of that volume and chooses **The library folders ticked below**, with a notice that says so. A disk with no video folder ticks nothing and says so; an unknown disk is ignored. The form is posted as before and decided again on the server; a run planned from it is exactly a run of those folders, and a second click is the same run as before (`axis_conversion_runs_create_full()`).

No new scope kind and no migration: a scope "volume" would have to say what happens to a folder added to the disk later and to a folder moved, which a list of folders already answers (a run covers the folders it was planned with; a standing run names the folders added after it).

### What it shows

- No library folder, or none of the kinds a run converts: the card says so, and offers no plan.
- Offline or not recognised: no plan ("Axis converts nothing on a disk that is not online: plan a run once it is back"). A run planned now would list the disk's files as last indexed and convert none until it is back; offering it would invite a list that waits.
- Mounted read-only: no plan; a replacement could not be written.
- No marker yet: the plan is offered, with the warning that no worker can work on the disk until the marker is written.
- Read-only storage on: the plan is offered, with the warning that nothing is replaced until it is off.
- Runs not over (`listing`, `ready`, `running`, `idle`, `paused`) that reach a folder of the disk: a run of chosen folders that shares one, a run of every movie folder when the disk has one, a run of every TV folder when it has one. The newest four, each linked with its state and what it looks at. The plan is still offered, as "Plan another conversion run for this disk", with the note that a new run skips the files a started run holds. A run of one series is not counted: it is about a series, wherever its files are.
- What converting would save: the rows of `estimate_fact` with report `volume` and the disk's id as dimension, in the latest snapshot (the snapshot the Space savings page opens with), by profile, the largest saving first, six at most: the saving's middle and range (size now less the estimate after, as the Savings page computes it) and the number of files, linked to that profile's Savings page, with when the figures were made. Shown only while the Space savings module is on. No estimate is made here.

The card is an administrator's: the plan and the runs are administrators' pages.

## Largest files

The 25 largest files (`LARGEST_CAP`) in the disk's library folders, a downloads folder excepted (it holds downloads, which go with their download, and the Leftovers page lists them). Chosen first, alone, ordered by size and id under a LIMIT (`library_file_size_idx` serves it, or a sort of the disk's rows), and only then joined to what names them, so the joins run on 25 rows:

- a movie's file: the movie's title and year, linked to its title page (`/title/<id>`, where the movies module puts its card);
- a series' file: the series' title and year with its first episode ("S01E01 and 1 more episode" for a double episode), linked to the series' page while TV is on, else to its title page;
- else the title its folder was identified as (`library_identity_file`, a `linked` identity);
- else "Not linked to a movie or series".

The file's name (the last part of its stored path) is shown beside the title, never as the label. Pinned is the index's own: more than one link (`pinned_links`), in a download client's folder (`pinned_downloads`), or both. Read-only; the card says what pinned means for space (deleting one name frees nothing) and that Axis cannot move files to another disk yet.

## The bar

`fullness_bar()` moves from `axis-web-storage-dashboard.c` to `axis-web-storage-view.c` as `axis_web_storage_fullness_bar()`, with `axis_web_storage_used_percent()`; the dashboard calls them and draws what it drew. `axis_web_storage_space_block()` (the list's Space column, the disk page's state card, and the live fragment the hub sends) draws the words in a span and the bar after them for a disk that is online or mounted read-only with a known size; any other keeps its words alone. The bar's length is an SVG attribute, which the content security policy allows; its `aria-label` says the share used. A rule of `axis.css` caps its width on the disk's page and spaces it from the words.

## Bounded reads

The page's worker thread reads, after the roots and the scan in hand, in one transaction with `SET LOCAL statement_timeout = '5s'`: the series (one statement, LIMIT 20, with window sums for the totals), the movies (one row), the largest files (one statement, LIMIT 25; two scalar subqueries per row of those 25), the runs (LIMIT 4) and the figures (LIMIT 6). Nothing is read a row at a time in C. A failure (a timeout, a lost connection) is kept: the three cards say it could not be read, and the rest of the page is shown. A change of path that is refused shows the page without the cards, as it read none of it.

## Words

Card titles name what the reader wants: **Save space on this disk**, **What will add to this disk**, **Largest files on this disk**. Columns: "Aired, no file", "Still to air", "Next air date"; "Movie or series", "File", "Pinned".
