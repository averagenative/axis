# Free space before a grab

## Why

Axis sends a release to a download client without asking whether there is room for it. A film of 80 GiB is rarely a problem. A season or a whole series is: the change for the largest-release limit makes the limit count for each episode a pack holds, so a pack of a series can now be several hundred GiB. Sent to a disk without room, it fills the disk: the client stops or fails the download, every other download on that disk stops with it, and an import that copies has nowhere to go. The review of that change found it (finding M1). The owner agreed to a free-space check before any grab, as a change of its own.

## What changes

- **Where a release needs room.** Each place it passes through: the client's own folder, by the free space the client reports itself; the disk where the client's downloads land, by Axis's own check of that disk; and the library disk, when the import will copy the files there from another disk. A place Axis cannot judge is left out.
- **The rule.** A place has room when its free space, less what Axis already sent there that is not written yet, is at least the release's size and the free space to keep. A Usenet release counts twice its size where SABnzbd downloads and unpacks on one disk. The free space to keep is a new setting, **Free space to keep when grabbing** (`downloads.free_space_floor`), 20 GiB by default.
- **Sends close together.** The check and the record of the send are made under one lock, and a send counts as soon as it is recorded. Two grabs a second apart do not both count the same free space.
- **When there is no room.** Nothing is sent. The search does not take a smaller release in its place. It ends "waiting for room", and the title's page says which release, how big, where, how much is free, and what is still on its way there. Within a minute of there being room, the title is searched again. Titles that have waited 30 minutes are one notice under Needs attention for each disk or client, which the notices change can send to a phone.
- **When the space cannot be checked.** A client that reports nothing, a folder no path mapping leads to, a release with no stated size: the grab goes ahead as today, and the search's sentence says that the space could not be checked. Nothing new fails on an existing installation.
- **A person's own grab.** The manual search page marks each release that does not fit, with the figures. Grab and Grab it anyway are not offered for it. The confirmations of Grab this one and Grab it by force say where the room is short and send the release only with a tick, which the history records.
- **The clients' own figures.** SABnzbd's comes with the queue answer that Axis already reads. Deluge's is one small request at most once a minute. qBittorrent's is not read: the only call that has it lists every torrent, and it is about the default save path only; Axis's disk stands for it. A client's page shows its figure and how old it is.
- **Pages.** A disk's page and a client's page list the titles that wait for room there.

## What does not change

- No release is replaced to make room, and no smaller release is taken by itself in place of the one that does not fit.
- The import's own check before a copy ("Free space to keep when copying") stays as it is. It is the last guard; this change is the first.
- The low-space notice and its share (`storage.low_space_percent`) are unchanged. They say a disk is almost full; the new floor is where grabs stop.
- YouTube videos: their size is not known before they are fetched, so they are not checked.
- No client is asked anything more when a search looks at its releases.

## Impact

- Capabilities: `downloaders` (the clients' figures, the room check at a send, the size and library disk kept with a download, the client's page), `movies` and `tv` (the search waits for room; a person's grab needs a tick), `attention` (the two notices), `storage-volumes` (the disk's page lists what waits).
- Code: `src/download/` (a new `axis-download-room.c`; `axis-download-send.c`, `-track.c`, `-store.c`, `-sabnzbd.c` and its parser, `-deluge.c` and its parser, `-conn.c`, `-kind.h`, `axis-download.h`); `src/acquire/` (`axis-acquire-search.c`, `-hand.c`, `-follow.c`, `axis-acquire.c`, `axis-acquire.h`); the movies and TV modules' pages; `src/web/axis-web-downloads.c`, `axis-web-storage-disk.c`; the settings table of the downloads module.
- Database: three migrations, one with each of the first three slices, each numbered when it is built: the client's figure (`download_client`), the size and library disk of a download (`download.dest_volume_id`), and the record of titles that wait (`grab_wait`) with the search outcome `no_room` in both search tables.
- Tests: `tests/test-download.c`, `test-download-sabnzbd.c`, `test-download-deluge.c`, `test-download-qbittorrent.c`, `test-movies.c`, `test-tv.c`, `test-web-movies.c`, `test-web-tv.c`, `test-web-downloads.c`, `test-web-storage.c`, `test-web-attention.c`, `test-db-migrate.c`; new fixtures for SABnzbd and Deluge.
- Documentation: `docs/02`, `docs/03`, `docs/04`, `docs/07`, `docs/19`, `docs/23`, `deploy/README.md`, the SABnzbd and Deluge fixture READMEs, `openspec/project.md`.
- Behaviour that differs: on a disk with less free space than a release and 20 GiB, an automatic grab waits where it was sent before, and a person's grab asks for a tick. A Usenet release on a SABnzbd whose two folders are one disk needs twice its size free there.
- Not run: no part of it has run against a real SABnzbd, Deluge or qBittorrent. The fields it reads are believed from their documentation and listed in the fixture READMEs.
