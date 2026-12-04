# Tasks: free space before a grab

The work is in six slices. Each is built, tested with its own test programs, and merged alone; the four gates run on each slice's final code before its merge. Every scenario in the spec deltas has a task for its test, named by the test's path. Where it can be done, see the test fail with its check switched off before the slice is committed.

Size says who can build a slice: **simple** is a slice a cheaper agent can build from this file and `design.md`; **hard** needs one that reads the code around it closely.

Order: 1, then 2, then 3. Slices 4 and 5 need 3 and not each other. Slice 6 comes last. A slice with a migration takes the next free number when it is built, and writes `data/schema-manifest.txt` again. Slices 2 and 3 are read by someone who did not write them before they are merged: the lock, the sums, two sends at once, and a stop at each step.

Tests use the doubles that exist (the `fixture` and `fixturenzb` kinds of `tests/axis-test-download.h`, the SABnzbd and Deluge doubles of their test programs, qBittorrent's stand-in `tests/axis-test-qbittorrent.c`), set figures and times in the database instead of waiting, and use made-up names only: Hearth (1995), Lantern Bay (2019), the disks Attic and Cellar, the clients Harbor (SABnzbd) and Quay (a torrent kind).

## 1. The clients' own figures (simple)

Build:

- [ ] 1.1 Migration: `download_client.space_free_bytes bigint` (NULL or at least 0), `space_one_disk boolean NOT NULL DEFAULT false`, `space_read_at timestamptz`.
- [ ] 1.2 `src/download/axis-download-kind.h` and `axis-download-conn.c`: `axis_download_conn_space_wanted()` (true when the client's `space_read_at` is NULL or a minute old or more, set by the layer before the poll) and `axis_download_conn_set_space(conn, free_bytes, one_disk)`.
- [ ] 1.3 `src/download/axis-download-track.c` and `axis-download-store.c`: the poll passes the wish to the connection, and `axis_download_store_client_state()` writes what was set (figure, one disk, `now()`) in the statement that records the contact; nothing set leaves the three columns as they were.
- [ ] 1.4 `src/download/axis-download-sabnzbd-parse.c` and `.h`: `axis_sabnzbd_parse_space()` reads `diskspace1`, `diskspace2`, `diskspacetotal1` and `diskspacetotal2` from the queue object (text or number, GiB with decimals, times 2^30, bounded); the figure is the smaller free space, one disk when the totals are equal; anything missing, negative or not a number gives none. `axis-download-sabnzbd.c` sets it from every queue answer the list reads.
- [ ] 1.5 `src/download/axis-download-deluge.c` and its parser: when the connection wants a figure, `core.get_free_space` with no argument after the list, with the list's retry rule; a non-negative integer sets it; -1, another type or an error sets nothing and does not fail the list.
- [ ] 1.6 qBittorrent: nothing. A comment in `axis-download-qbittorrent.c` says why (`design.md`, "The clients' figures").

Documentation:

- [ ] 1.10 `tests/fixtures/sabnzbd/README.md`: the four fields, their unit and that a category filter does not change them, under "Believed, not verified"; the new fixtures in the table.
- [ ] 1.11 `tests/fixtures/deluge/README.md`: `core.get_free_space`, its answer and -1, under "Believed, not verified"; the new fixtures in the table.
- [ ] 1.12 `openspec/project.md`, "Known limits", "Download clients": the fields believed, qBittorrent not read.

Tests:

- [ ] 1.20 Fixtures: `tests/fixtures/sabnzbd/queue-two-disks.json` (different totals), `queue-no-space.json` (the fields missing or of the wrong types); `tests/fixtures/deluge/free-space.json`, `free-space-minus-one.json`, `free-space-not-a-number.json`.
- [ ] 1.21 `/download/sabnzbd/parse/space`: `queue.json` gives 412.31 GiB and one disk; `queue-two-disks.json` the smaller and not one disk; `queue-no-space.json` none.
- [ ] 1.22 `/download/sabnzbd/space`: SABnzbd's folders on one disk; SABnzbd's folders on two disks (the double's queue, a poll, the columns, no request beyond the queue).
- [ ] 1.23 `/download/deluge/parse/free-space`: the three fixtures.
- [ ] 1.24 `/download/deluge/space-once-a-minute`: Deluge, once a minute (`space_read_at` set two minutes back: asked; polled again: not asked).
- [ ] 1.25 `/download/deluge/space-not-read`: A figure that cannot be read (-1, and an error answer: the poll succeeds, the figure is unchanged, the downloads are followed).
- [ ] 1.26 `/download/qbittorrent/v4/no-space-asked` and `/download/qbittorrent/v5/no-space-asked`: qBittorrent (the stand-in's requests hold no `/sync/maindata`).
- [ ] 1.27 `/download/space/kept`: the `fixture` kind sets a figure, then a poll that sets none leaves it; the migration's columns in `/db/schema/manifest`.

## 2. The room check at a send (hard)

Build:

- [ ] 2.1 Migration: `download.dest_volume_id bigint REFERENCES volume (id) ON DELETE SET NULL`, and an index that leads with it.
- [ ] 2.2 The setting `downloads.free_space_floor` in the downloads module's table: "Free space to keep when grabbing", a byte size, `20GiB`, at least 0, with help that says what it keeps free, the places it is checked, and how it differs from "Tell me when a disk has less free space than (percent)".
- [ ] 2.3 `src/download/axis-download.h`: `AxisDownloadRequest` gains `size_bytes` (-1 not known), `dest_volume_id` (0 none) and `room` (`AXIS_DOWNLOAD_ROOM_CHECK` or `AXIS_DOWNLOAD_ROOM_SKIP`, a person's tick); a new error `AXIS_DOWNLOAD_ERROR_NO_ROOM`; `AxisDownloadRoom` (the verdict: fits, no room, not known; the place, a disk's or a client's id and name; its free space; on its way; the need; the words) and its free function.
- [ ] 2.4 New `src/download/axis-download-room.c`: `axis_downloads_room(downloads, conn, protocol, size, dest_volume_id, room)`: the client `choose_client()` would choose (shared with `axis-download-send.c`, not copied), its download disk (one disk of its mappings, else its latest found download's), the places of `design.md`, "The places a release needs room", the figures that are fresh, and what is on its way, in one statement; the words of the verdict. Callable with the lock held (from the send) or without (a search, a page).
- [ ] 2.5 `src/download/axis-download-send.c`: `record_sending()` takes `pg_advisory_xact_lock(hashtext('axis.download.room'), 0)` first, runs the room check unless the request says to skip it, refuses `NO_ROOM` with the words and records nothing, and writes `size_bytes` and `dest_volume_id` with the row. A test fault point after the check parks the send on an `AxisTestGate`.
- [ ] 2.6 `src/download/axis-download-track.c`: the update keeps the row's size when the client states none (`coalesce`).
- [ ] 2.7 `axis_downloads_add()` returns the verdict to its caller, so that a grab sent with the space not known can say so.

Documentation:

- [ ] 2.10 `openspec/project.md`, "Known limits", "Download clients": what is on its way and what is not (another program's downloads, a torrent allocated at once, nothing coming back, downloads in flight at the upgrade), the Usenet rule and two disks of one size, `statvfs()` and quotas.

Tests, `tests/test-download.c` (the volumes' figures and the clients' columns set in the database):

- [ ] 2.20 `/download/room/fits`: Room.
- [ ] 2.21 `/download/room/short`: No room (nothing recorded, the double received nothing, the words).
- [ ] 2.22 `/download/room/at-once`: Two sends close together (the first parked on the gate after its check, the second started, the first released: one sent, one refused).
- [ ] 2.23 `/download/room/written`: Part written already.
- [ ] 2.24 `/download/room/usenet-twice`: Twice for a Usenet release (`fixturenzb`, one disk set); and once when the folders are not one disk.
- [ ] 2.25 `/download/room/client-figure`: The client's own figure.
- [ ] 2.26 `/download/room/library-disk`: The library disk; and not judged when imports never copy.
- [ ] 2.27 `/download/room/copy-to-come`: A copy still to come.
- [ ] 2.28 `/download/room/not-known`: Not known (no mapping, no figure; and a release with no size).
- [ ] 2.29 `/download/room/old-figure`: An old figure (`space_checked_at` 11 minutes back; a disk offline).
- [ ] 2.30 `/download/room/tick`: A person's tick (sent, then counted for the next).
- [ ] 2.31 `/download/room/download-disk`: the download disk from one mapping, from the latest found download when the mappings lead to two disks, and not known without either.
- [ ] 2.32 `/download/room/size-kept`: A magnet with no size yet.
- [ ] 2.33 `/download/room/floor`: Lowered (the setting at 5 GiB finds room the default did not).
- [ ] 2.34 `/download/room/cost`: the check asks no client anything (the double's request count is unchanged by a check without a send).

## 3. Searches wait for room (hard)

Build:

- [ ] 3.1 Migration: `grab_wait` (the columns of `design.md`, "What is remembered", with its checks and the indexes on `volume_id` and `client_id`); `no_room` in `movie_search_outcome` and `series_search_outcome`, dropped and added `NOT VALID`, then validated.
- [ ] 3.2 `src/acquire/axis-acquire-search.c`: `try_grabs()` runs `axis_downloads_room()` before each claim; the first release that does not fit ends the loop with the outcome `no_room` and its sentence ("It is grabbed when there is room."); a send refused `NO_ROOM` closes the grab as not sent with no blocklist and ends the same way (`AXIS_ACQUIRE_GRAB_NO_ROOM`); a grab sent with the space not known adds the sentence of `design.md`, "When the space is not known". The request carries the release's size and the want's library disk.
- [ ] 3.3 The search's finish writes the title's `grab_wait` row (pace ids joined to a row that is there) for `no_room`, and deletes it for any other outcome, in its transaction. `claim()` deletes it in the claim's transaction.
- [ ] 3.4 `src/acquire/axis-acquire.c`: `no_room` paced as `nothing_found` (the floor doubled); `attention_outcomes` gains it as a kind that is not the title's own, with the phrase "waiting for room".
- [ ] 3.5 `src/acquire/axis-acquire-follow.c`: the waits of the module, by place, the longest first while the room lasts, made due and deleted; a place that cannot be judged ends its waits; rows whose title is gone deleted.
- [ ] 3.6 The movies and TV modules: "Waiting for room" on the title's page, an episode's row and Wanted, with the link to the disk's or the client's page; a season's or the whole series' search that waits does not fall back to its episodes.

Documentation:

- [ ] 3.10 `openspec/project.md`, "Known limits", "Movies" and "Series": a title waits for the last release that did not fit; up to 15 minutes from room to search; a pack is not split to fit.

Tests, `tests/test-movies.c`:

- [ ] 3.20 `/movies/room/waits`: Waits (the 1080p is not grabbed; the `grab_wait` row; the pacing).
- [ ] 3.21 `/movies/room/wanted`: Wanted, not one that needs attention.
- [ ] 3.22 `/movies/room/again`: Room again (the figure raised, the follow-up run once, the film due, the next search grabs).
- [ ] 3.23 `/movies/room/one-of-two`: Room for one of two.
- [ ] 3.24 `/movies/room/not-checked`: Not checked.
- [ ] 3.25 `/movies/room/in-between`: The room went in between (the pre-check passes; the figure lowered by a fault point before the send; not on the blocklist).
- [ ] 3.26 `/movies/room/grab-ends`: A grab ends the wait.
- [ ] 3.27 `/movies/room/place-gone`: a disk that goes offline while a film waits ends the wait at the next follow-up.

Tests, `tests/test-tv.c`:

- [ ] 3.30 `/tv/room/pack`: A pack that does not fit (no episode search in the same search).
- [ ] 3.31 `/tv/room/episodes-later`: Episodes searched later.
- [ ] 3.32 `/tv/room/one-wait`: Two searches, one wait.
- [ ] 3.33 `/tv/room/again`: Room again.
- [ ] 3.34 `/tv/room/not-checked`: Not checked.

## 4. A person's grab (simple)

Build:

- [ ] 4.1 `src/acquire/axis-acquire.h` and `axis-acquire-hand.c`: `AxisAcquireHandPreview` gains the room's sentence and whether it is short; `AxisAcquireHandTicks` and `AxisAcquireForceTicks` gain `no_room`; Grab this one and Grab it by force refuse `NEEDS_TICK` without it, send with `AXIS_DOWNLOAD_ROOM_SKIP` with it, and write the figures and the person in the history; `axis_acquire_grab()` (Grab, Grab it anyway) refuses a release that does not fit and sends nothing.
- [ ] 4.2 The movies' and TV's manual search pages: the room for each protocol computed once from the stored figures; a release that does not fit marked, with no Grab and no Grab it anyway, and a link to Grab this one; a line when the space could not be checked.
- [ ] 4.3 The two confirmations: the sentence and the tick "Send it although there is not enough room".

Tests, `tests/test-web-movies.c`:

- [ ] 4.20 `/web/movies/room/marked`: Marked (no request to the client double).
- [ ] 4.21 `/web/movies/room/one-click`: One click.
- [ ] 4.22 `/web/movies/room/without-tick`: Without the tick.
- [ ] 4.23 `/web/movies/room/with-tick`: With the tick (the history's words).
- [ ] 4.24 `/web/movies/room/not-checked`: Not checked.

Tests, `tests/test-web-tv.c`:

- [ ] 4.30 `/web/tv/room/marked`: Marked.
- [ ] 4.31 `/web/tv/room/force`: By force.
- [ ] 4.32 `/web/tv/room/with-tick`: With the tick.

## 5. Notices and pages (simple)

Build:

- [ ] 5.1 `src/web/axis-web-downloads.c`: the source of `grab.room_disk` and `grab.room_client` (`design.md`, "Notices and pages"), "Waiting for you", after `AXIS_ATTENTION_ROOM_WAIT_S` (1,800) in `axis-web-attention.h`; only the modules switched on; "not known" for a place while its figure cannot be judged.
- [ ] 5.2 `src/web/axis-web-storage-disk.c`: the card "Waiting for room on this disk".
- [ ] 5.3 The client's page: its figure and age, one disk, its download disk and how it is known, what is on its way, and the card of titles that wait at it; the words for qBittorrent and for a client with no mapping.

Documentation:

- [ ] 5.10 `openspec/project.md`, "Known limits", "Needs attention": the wait of 30 minutes beside the others.

Tests:

- [ ] 5.20 `/web-attention/source/room-disk`: Two titles on one disk (`since` set 40 and 35 minutes back).
- [ ] 5.21 `/web-attention/source/room-short-wait`: A short wait.
- [ ] 5.22 `/web-attention/source/room-client`: At a client.
- [ ] 5.23 `/web-attention/source/room-module-off`: A module switched off.
- [ ] 5.24 `/web-attention/source/room-again`: Room again.
- [ ] 5.25 `/web/storage/disk/waiting-for-room`: Two titles; Nothing waits.
- [ ] 5.26 `/web-downloads/clients/room`: a SABnzbd's page with its figure, its age and one disk.
- [ ] 5.27 `/web-downloads/clients/room-qbittorrent`: qBittorrent.
- [ ] 5.28 `/web-downloads/clients/room-no-mapping`: No mapping.
- [ ] 5.29 `/web-downloads/clients/room-cost`: the page asks the client double nothing.

## 6. The guide (simple)

- [ ] 6.1 `docs/02-add-disks-and-library-folders.md`: the floor beside the low-space share, with the 16 TB example.
- [ ] 6.2 `docs/03-connect-indexers-and-download-clients.md`: what each client reports, that a path mapping lets Axis judge a client's room, SABnzbd's two folders and Usenet counted twice on one disk.
- [ ] 6.3 `docs/04-find-and-download-a-movie.md` and `docs/07-add-a-series.md`: "Waiting for room", what makes it go ahead, the mark on the manual search and the tick; packs.
- [ ] 6.4 `docs/19-see-what-needs-your-attention.md`: the two notices and their wait.
- [ ] 6.5 `docs/23-troubleshoot-by-symptom.md`: "A title says Waiting for room" and "The free space could not be checked".
- [ ] 6.6 `deploy/README.md`: in Compose and Kubernetes, map each client's download folder so that Axis can judge its room; a client's folder that only it sees is judged by its own figure.
- [ ] 6.7 Each page's Verified note: run in tests only, not against a real SABnzbd, Deluge or qBittorrent. The images of pages that changed taken again with `make guide-images` where the guide shows them.
- [ ] 6.8 `openspec/project.md`: a row "Free space before a grab" in Decisions; the change's limits checked against what was built.
