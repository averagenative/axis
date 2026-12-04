# Design

## What exists

### Where a grab is sent

Every grab goes through one path. A search tries its acceptable releases in rank order (`try_grabs()`, `src/acquire/axis-acquire-search.c:1827`). For each, `grab_release()` (`:520-616`) writes the claim (`claim()`, `:292`, the owner's row locked), fetches the release file from its indexer (`:550`), and hands it to `axis_downloads_add()` (`:582`). That chooses the client (`choose_client()`, `src/download/axis-download-send.c:47-123`: the first switched-on client of the release's protocol, by id), writes the download's row in state `sending` (`record_sending()`, `:178-230`), and only then sends. A person's Grab, Grab it anyway, Grab this one and Grab it by force reach the same `grab_release()` through `axis_acquire_grab_stored()` (`:2410`, called from `:2316` and `src/acquire/axis-acquire-hand.c:358`, `:543`). A YouTube video picked for an episode goes to `axis_downloads_add()` from `axis_acquire_grab_address()` (`axis-acquire-search.c:2384`). The size a release is chosen with is its indexer's (`spec.size_bytes`, `:1906`); the claim stores it on the grab (`movie_grab.size_bytes`, `0023_movies.sql`).

Nothing on that path looks at free space today. The download's row gets its size only from the client's list later (`src/download/axis-download-track.c:280`), and a list that states no size writes none (`:407`).

### What each kind of client can tell

| Kind | What it can tell about its free space | Read today | Cost to read |
| --- | --- | --- | --- |
| SABnzbd | The queue answer (`mode=queue`) carries `diskspace1` and `diskspace2`, the free space of its download folder and of its complete folder, and `diskspacetotal1` and `diskspacetotal2`, their sizes, as text in GiB with two decimals (`tests/fixtures/sabnzbd/queue.json:7-12`, believed). | No. The list reads the queue (`src/download/axis-download-sabnzbd.c:712-714`) and the parser takes only its slots (`axis-download-sabnzbd-parse.c:699-743`). | None: it is in an answer Axis already reads at every poll. |
| Deluge | `core.get_free_space` with no folder answers the free bytes of its download folder (`download_location`), and -1 when it cannot read it (believed). | No. Axis asks `core.get_torrents_status` (`src/download/axis-download-deluge.c:749`) and, for a removal, `core.get_config_values` (`:1021`). | One small call. |
| qBittorrent | Only `GET /api/v2/sync/maindata`, whose `server_state.free_space_on_disk` is the free space of the default save path (believed). Its first answer lists every torrent of every category. | No. Axis asks `/torrents/info` (`src/download/axis-download-qbittorrent.c:901-902`) and `/app/defaultSavePath` (`:1114`). | One answer as large as the client's whole list, about a folder that may not be Axis's. |
| The built-in kind (YouTube) | Nothing: it writes into a library folder on Axis's own disk, and a video's size is not known before it is fetched. | No. | None. |

A kind has no function for free space (`src/download/axis-download-kind.h:312-341`). What a kind tells the layer beside its list goes through the connection, as `axis_download_conn_set_list_partial()` does (`:185-192`).

The tracking job polls each client every 5 seconds while it has downloads in progress and every 60 seconds otherwise (`src/download/axis-download-track.c:862-865`), and records each contact on the client's row (`axis_download_store_client_state()`, `src/download/axis-download-store.c:208-216`).

### What Axis knows of its disks

The storage check runs every 60 seconds (`AXIS_STORAGE_CHECK_INTERVAL_SECONDS`, `src/storage/axis-storage.h:68-69`). For each disk it takes `fstatvfs()` of the disk's directory: free and available bytes (`src/storage/axis-storage-fs.c:298-312`; available is what a process that is not root may use). It stores them on the volume with `space_checked_at` (`src/storage/axis-storage.c:1277-1281`, `src/storage/axis-volume.c:1145`). The low-space share (`storage.low_space_percent`, 5 by default, `src/storage/axis-storage.c:469-478`) makes a disk with less free space than that share of its size a notice, "almost full", under "Worth a look" (`volume.low_space`, `src/web/axis-web-storage.c:172-185`).

### How a client's paths reach Axis's disks

A client names its files by its own paths, which are its container's. An administrator maps prefixes of them to a disk and a folder on it (`download_path_map`, `data/migrations/0019_downloads.sql`; `src/download/axis-download-path.h:1-16`). A completed download is accepted only where a mapping leads to a known disk, and its row then records that disk (`download.volume_id`). Without a mapping nothing of the client's is ever imported.

### What an import needs

On the same disk an import is a rename or a hardlink and takes no room (`src/import/axis-import-run.c:5237-5244`). Across disks it is a verified copy, which needs the files' size again on the library disk, or is blocked when "Download and library on different disks" says never to copy (`:5245-5251`). Before a copy the import checks that the library disk has room for it and "Free space to keep when copying" (100 MiB, `src/import/axis-import.c:357-359`), and otherwise waits and looks again every 10 minutes (`axis-import-run.c:5252-5271`). A file that an import replaces goes to the recycle folder of its own disk and is kept two days by default, so a replacement frees nothing for two days.

### How a title waits today

A search's outcome is stored with its sentence, which the title's page and the Wanted lists show. "waiting" is the profile's wait: nothing is taken yet, nothing needs a person, and the next search is paced with the floor doubled (`src/acquire/axis-acquire.c:1242-1253`). A plugin that says "later" for a release stops the search at that release: "a release ranked below this one is not taken in its place, since Axis never upgrades" (`axis-acquire-search.c:1880-1891`, outcome at `:1959-1963`). This change follows that precedent.

## The places a release needs room

For a release of size S, sent to client C (the one `choose_client()` would choose) for a title whose library folder is on disk L:

1. **The client's own figure**, when C reports one. This is the folder the client writes into while it downloads, seen from its own container. It may be a folder Axis cannot see at all (a fast disk for SABnzbd's unfinished jobs).
2. **C's download disk** D, when known: the disk where C's downloads land, as Axis sees it. It is the one disk all of C's path mappings lead to; when they lead to more than one, the disk of C's latest download that Axis found; otherwise not known.
3. **The library disk L**, only when D is known, D is not L, and imports copy between disks. When D is L the import is a rename or a hardlink and needs nothing more. When imports never copy, such an import is blocked anyway, and that is not this change's concern.

A place is judged only when its figure is known and fresh: a client's figure read in the last 10 minutes; a disk that is online (or mounted read-only) and was checked in the last 10 minutes. The figures are read from the database (`download_client`, `volume`), so the check is one statement and the tests can set them.

## The rule

A place has room for the release when

    figure(place) - on its way(place) >= need(place) + floor

- **need** is S on the library disk. On the client's figure and on D it is S for a torrent, and for a Usenet release S, or 2S when SABnzbd's two folders are one disk. SABnzbd writes the packed parts into its download folder and unpacks them into its complete folder, and deletes the parts only after the unpack: on one disk the release takes twice its size until it is finished. The two folders are taken as one disk when SABnzbd states the same total size for both.
- **floor** is the setting `downloads.free_space_floor`, "Free space to keep when grabbing", a size, 20 GiB by default, 0 to keep nothing beside the release.
- **on its way** is what Axis has sent and expects to be written there, and is not yet:
  - at a client: for each of its downloads that is `sending`, `queued`, `downloading` or `paused`, its need less what it has written (`done_bytes`), never below 0;
  - on a disk V: the same, over the downloads of every client whose download disk is V; and, for each download not yet imported (those states and `completed`) whose library disk is V and that lands on another disk (its own `volume_id` once found, else its client's download disk), its size: the copy still to come.

The size of a download is the size it was sent with until the client states its own. To have it, the send records the release's size and the title's library disk on the download's row (`size_bytes`, and a new `dest_volume_id`), and tracking keeps the size it has while the client states none.

The check names the first place without room, in the order above, and gives the words: the release, its size, the place, its free space, what is on its way there, what is needed. "Lantern.Bay.S01-S04.2160p.WEB-DL (412 GiB) needs 432 GiB free on the disk Attic (its size and the 20 GiB to keep free). Attic has 300 GiB free, of which 60 GiB are taken by 2 downloads not finished."

Nothing is counted as coming back. A file that the grab would replace stays in the recycle folder for two days; a download that a move will take off the disk later is still there now.

### The floor and the low-space share

The low-space share says when a disk is almost full. At its default of 5 percent a 16 TB disk is told almost full below about 800 GB free. The floor says how much a grab must leave free. They stay separate settings: the notice comes first and asks a person to act; the wait comes last and protects the client. A share would hold back hundreds of GiB on a large disk, and a client's own figure comes without the disk's size, so the floor is a size.

20 GiB covers what the check cannot see: the files other programs write, a client's own working files, indexers' sizes that are a few percent off, and what was written in the minute between a figure and the last poll (the next sections).

## Several grabs close together

Searches of movies and series and a person's grabs from the pages can send at the same moment, to one client or to two clients on one disk. The check is therefore made where the send is recorded: `record_sending()` takes one advisory lock of its transaction for every send (`pg_advisory_xact_lock(hashtext('axis.download.room'), 0)`), computes the room, and writes the `sending` row with its size and library disk in the same transaction. A second send waits for the first to commit and then counts it as on its way. One lock serves every client, because two clients can write to one disk.

A search also checks before its claim, without the lock, so that a release that cannot be sent costs no fetch from its indexer (a grab counts against an indexer's daily limits). When the check at the send then refuses (room taken in between), the grab is closed as not sent, nothing goes on the blocklist, and the search ends as if the first check had refused.

A grab sent while the space is not known, and a person's grab ticked to go without room, take the lock too and record their size, so they count for the sends after them.

## When there is no room

### The search

`try_grabs()` checks each release before its claim. The first release it would send that does not fit stops the search: nothing is sent, and no release ranked below it is tried. A smaller release would stay: by default Axis never replaces a file once a title has one (`quality.upgrades` `never`). The search ends with a new outcome, `no_room`, and the sentence above, followed by "It is grabbed when there is room."

- The title is wanted. It is not counted among the titles that need attention, because its place has a notice of its own. Its page and the Wanted lists say "Waiting for room", link to the disk's or the client's page, and offer the manual search.
- Its next automatic search is paced as for a search that found nothing acceptable: the floor, doubled each time up to its maximum. It is brought forward when there is room (below), so the doubling only spares the indexers while nothing changes.

### What is remembered

A new table, `grab_wait`, holds one row for each title that waits:

| Column | What it holds |
| --- | --- |
| `module`, `owner_id` | the module and its title (a movie, a series); the primary key |
| `pace_ids` | the rows whose next search is brought forward (the movie; the episodes the search was for) |
| `release_name`, `protocol`, `size_bytes` | the release that did not fit |
| `need_bytes` | what it needs at its place, without the floor |
| `volume_id` or `client_id` | its place: a disk, or a client by its own figure; exactly one; each removed with its disk or client |
| `since` | when it began to wait |

A title waits once, for the last release that did not fit: a second search of the same series that waits replaces the row, its `pace_ids` joined to the first. The row is written in the transaction that finishes the search. It is deleted by a search of the title that ends otherwise, by any claim of a grab of the title (in the claim's transaction), and by the follow-up when its title is gone.

### Going ahead

Each module's follow-up job runs every minute (`axis_acquire_run_follow()`, `src/acquire/axis-acquire-follow.c:1112`). It reads its module's waits, groups them by place, and computes each place's room once. In the order they began to wait, a wait whose need and the floor fit in what is left of the room has its `pace_ids` made due now (`next_search_at = now()`) and its row deleted, and its need is taken off what is left. A place that can no longer be judged (its figure is old, its disk is offline, the client was switched off) ends its waits the same way: the next search goes ahead as when nothing is known. The scheduler then queues the searches at its usual pace (every 15 minutes, at most `movies.searches_per_run` at a time). So a title is searched again within about a quarter of an hour of the room being there, and a search that finds room grabs.

### Series and packs

A search of a season or a whole series whose pack does not fit waits for room. It does not fall back to its episodes in the same search: a season's episodes need about the same room together. The episodes' own searches go on as their pacing says, and each takes its own best release when that fits. A season of a running series is sought episode by episode anyway (a pack is taken only when every monitored episode it holds is wanted).

## A person's grab

A person who chooses a release by hand has looked at it, may be about to free space, and may know that the figure is wrong (a filesystem that compresses, another program's files about to go). So a person's grab is warned and allowed, never held:

- The manual search page computes the room once for each protocol from the stored figures (no client is asked) and marks each release that does not fit: "Does not fit: needs 432 GiB on Attic, 300 GiB free."
- Grab and Grab it anyway are not offered for such a release, and a post to them sends nothing and says why, with a link to Grab this one. This follows the rule for a kept file (`openspec/specs/movies/spec.md:422`): a one-click grab does not take what needs a decision.
- The confirmation of Grab this one and of Grab it by force gains a sentence that says where the room is short, and a tick: "Send it although there is not enough room". Without the tick the grab is refused with `NEEDS_TICK`, as for a file it would replace. With it the send skips the check, takes the lock and records its size; the history says it was sent without room, with the figures and the person's name.
- When the space could not be checked, the page and the confirmation say so in one line, and nothing needs a tick.

## When the space is not known

When no place can be judged (a release with no stated size; a client that reports nothing whose download disk is not known; a disk not checked for 10 minutes or offline, with no client figure), the grab goes ahead as today. The search's sentence ends "The free space for it could not be checked: " and the reason. A place that can be judged is judged even when another cannot; the sentence says nothing then. An installation that has a client with no path mapping keeps sending as before, and the client's page says why Axis cannot judge its room.

## Notices and pages

- **Needs attention.** Two kinds, `grab.room_disk` (subject: the disk's id) and `grab.room_client` (subject: the client's id), under "Waiting for you", from a source in `src/web/axis-web-downloads.c`. One notice for each place where a title has waited 30 minutes: "2 titles wait for room on the disk Attic: it has 300 GiB free, and the smallest of them needs 432 GiB." It links to the disk's page or the client's page. The 30 minutes follow the rule against noise: Axis looks again every minute, and a wait behind downloads in flight can end by itself. Titles of a switched-off module are not counted. A disk's "almost full" notice stays beside it. With the notices change built, both are told outside Axis as every notice is.
- **A disk's page** (`/storage/volumes/<id>`) gets a card "Waiting for room on this disk": each title linked, its release, its size and since when, at most 20, the rest counted.
- **A client's page** (`/downloads/clients/<id>`) shows its free space and how old the figure is ("412 GiB free, as SABnzbd said 1 minute ago"), whether SABnzbd's folders are one disk, its download disk and how Axis knows it (its path mappings, or its latest download), what is on its way there, and the card of titles that wait at the client. For qBittorrent it says that the client does not report its free space and that Axis judges by its download disk, or that it cannot judge it without a path mapping.

## The clients' figures

- The connection gets two functions: `axis_download_conn_space_wanted()`, true on a poll when the client's stored figure is a minute old or more (the layer sets it from `space_read_at`), and `axis_download_conn_set_space(conn, free_bytes, one_disk)`. The layer stores what was set on the client's row in the statement that records the contact, and leaves the row's figure as it was when nothing was set.
- **SABnzbd** sets it from every queue answer it reads: the smaller of `diskspace1` and `diskspace2`, as GiB times 2^30, and one disk when `diskspacetotal1` equals `diskspacetotal2`. A field that is missing, not a number, or negative sets nothing. The figure is the same whatever category the queue is filtered by (believed).
- **Deluge** asks `core.get_free_space` with no argument when the layer wants a figure, after its list, with the same retry rule as the list. An answer that is not a non-negative integer sets nothing. A failure of that call does not fail the poll.
- **qBittorrent** sets nothing. Its one source lists every torrent the client has and is about the default save path, not Axis's category. Axis's own check of the download disk stands for it.
- The figure is believed: what the client says is the free space as its container sees it. It is never used for anything but this check and the client's page.

## Cost and freshness

- No client is asked anything when a search looks at its releases, or when a page marks them. The check reads the stored figures and the unfinished downloads in one statement. A search runs it once for each release it is about to send (at most one, since the first that does not fit stops it), and once more at the send.
- SABnzbd's figure is as old as the last poll: 5 seconds while it has downloads in progress, 60 seconds otherwise. Deluge's is at most a minute and a poll old, for one call a minute. A disk's is at most 60 seconds old. A figure older than 10 minutes (a client that stopped answering, a check that stalls) is not used.
- What Axis sent after a figure was read counts as on its way, so the age of a figure does not let two sends share it. What a download wrote after the figure was read and before its last poll is in neither the figure nor what is on its way: the room looks larger by at most about a minute of downloading, which the floor covers.

## Containers

Compose and Kubernetes are the usual way to run Axis, with each client in a container of its own.

- In the examples Axis and the clients reach the downloads and the library through one mount (`/data`). The client's figure and Axis's disk figure are then the same filesystem, and the import is a rename: one place is judged, with both figures.
- A client's figure is its own container's view and needs no path mapping. A folder only the client sees (SABnzbd's unfinished jobs on a pod's own volume) is judged by it alone.
- A client on another machine, whose finished files reach Axis through a mount its mapping names, is judged by its own figure for where it downloads and by Axis's disk for where the files arrive.
- Free space is what the filesystem reports to `statvfs()` in Axis's container (a PersistentVolumeClaim's filesystem, an NFS or SMB server's answer). A quota the filesystem does not report is not seen.

## Migrations

Three, one with each of the first three slices of `tasks.md`, each numbered when it is built (a change that names migrations by time is in progress), each with `data/schema-manifest.txt` written again:

1. `download_client`: `space_free_bytes bigint` (at least 0), `space_one_disk boolean NOT NULL DEFAULT false`, `space_read_at timestamptz`. No index.
2. `download`: `dest_volume_id bigint REFERENCES volume (id) ON DELETE SET NULL`, with an index that leads with it. Existing rows keep none: a download in flight at the upgrade is not counted as a copy to come.
3. `grab_wait` as above, with indexes on `volume_id` and `client_id` (`ON DELETE CASCADE` for both), a check that exactly one is set, `need_bytes` and `size_bytes` at least 0, `module` of the form of `download.module`, and at most 10,000 `pace_ids`. `no_room` is added to `movie_search_outcome` and `series_search_outcome`, dropped and added `NOT VALID` and then validated, as `0096_profile_wait.sql` does.

## Tests

The tests use the test doubles that exist: the `fixture` and `fixturenzb` kinds and their fake client (`tests/axis-test-download.h`), the SABnzbd and Deluge doubles in their test programs, and qBittorrent's stand-in (`tests/axis-test-qbittorrent.c`). They set the figures in the database (`UPDATE volume SET available_bytes`, `space_checked_at`; the client's columns), as `tests/test-conversion-runs.c` does, and set `since` and `space_read_at` in the past instead of waiting. Two sends at once are ordered by a test fault point that parks the first inside its transaction (`AxisTestGate`), not by timing. Every title and release is made up: Hearth (1995), Lantern Bay (2019), the disks Attic and Cellar, the clients Harbor and Quay.

## Known limits

These go into `openspec/project.md` with the slices that make them true:

- The clients' fields are believed, not seen: SABnzbd's `diskspace` fields (GiB as text, the same under a category filter), Deluge's `core.get_free_space` (bytes, -1 for a folder it cannot read).
- qBittorrent's own figure is not read. A qBittorrent whose download folder no path mapping leads to cannot be judged at all, and its grabs go ahead unchecked.
- A Usenet release on a SABnzbd whose folders are one disk counts twice its size, also when it is not packed and needs it once. Two disks of the same size are taken as one.
- Downloads that another program or a person added at a client are not counted as on their way. Their written bytes are in the figures; what they have still to write is not.
- A torrent client that allocates a whole torrent when it adds it has its free space fall at once, and Axis still counts what it has to write: the room is counted twice for such a torrent, and a grab may wait with room for it.
- Nothing is counted as coming back: not a replaced file in the recycle folder, not a download a move will take to another disk.
- A download in flight at the upgrade has no library disk recorded and is not counted as a copy to come.
- A title waits for the last release that did not fit. A larger release of a higher rank that appears meanwhile is judged by the next search.
- A search that finds room is queued by the scheduler, up to 15 minutes after the room is there.
- The free space is what `statvfs()` reports. A quota it does not report, and space that compression or deduplication would save, are not seen.

## Open questions

1. **Should a search take the best release that fits when the best one does not?** (a) Wait for room, as designed. (b) Take the best acceptable release that fits, so a nearly full disk still gets a copy now. With (b) a disk that is short of room quietly lowers the quality of every title grabbed while it is short, and since Axis does not replace a file by default (`quality.upgrades` `never`), the lower copy stays. **Recommendation: (a).** A person who wants a smaller copy now takes it with Grab this one from the manual search, which marks what fits.
2. **A person's grab: warned and allowed, or held until there is room?** Holding would keep a chosen release and send it later, which needs a record of a grab that is not sent and a send that no person watches. **Recommendation: warned and allowed**, with the tick on the confirmations of Grab this one and Grab it by force, and no one-click grab of a release that does not fit.
3. **The floor: a size of its own, or the low-space share?** The low-space share (5 percent) would hold back 800 GB on a 16 TB disk and cannot be applied to a client's figure, which comes without the disk's size. **Recommendation: a size of its own, 20 GiB by default**, with the low-space share left as the notice that comes first.

## Left out

- Taking a smaller release, or splitting a pack, to fit.
- Holding a person's grab until there is room.
- Placement: choosing another disk for a title, or moving files to make room (the planned Placement).
- Reading qBittorrent's figure.
- Room for the YouTube downloader.
- Telling a client to pause when its disk is short. SABnzbd's own "minimum free space" setting does that, and is left to the person.
