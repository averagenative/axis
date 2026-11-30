# Tasks

## 1. Schema

- [x] 1.1 `0092_youtube_episode.sql`: the protocol `youtube` on `series_grab` and `import`; `youtube_video.target` and `target_label`; the schema manifest written again.

## 2. The YouTube downloader

- [x] 2.1 A video's record says what its fetch is for (`for_episode`, `target_label`); `axis_youtube_aim_episode()` makes a looked-at video ready for an episode in the series' TV library folder, with the root's checks of writes and room.
- [x] 2.2 `axis_youtube_place()`: one record and one place for each video, asked by the aim, by the library's own download and by the pick.
- [x] 2.3 The built-in kind's `add()` takes a record only for the asker it was made ready for (the release carries the asking module).
- [x] 2.4 The fetch for an episode works in the series' library folder and leaves the one file in its folder (`hand_over()`); the kind reports it completed there, waiting for its import (`AxisDownloadItem.awaits_import`).
- [x] 2.5 The sweep keeps a folder whose download waits for its import or is in it, and looks in TV library folders at the start; a download removed with its data before its import takes its folder (`axis_youtube_remove_handed()`).
- [x] 2.6 The YouTube page says what a video fetched for an episode is for.

## 3. The grab, the follow-up and the import

- [x] 3.1 `axis_acquire_grab_address()`: the shared claim of a grab by hand bound to what the module names, the send of an address to the built-in client, the outcome in the history, no blocklist when not sent.
- [x] 3.2 The follow-up puts a YouTube grab's release on no blocklist, and says in its own words that no search follows it.
- [x] 3.3 The import takes a YouTube download from Axis's own folder in the root, always moves it, and asks nothing of its client.

## 4. The series

- [x] 4.1 `axis_tv_grab_youtube()`: the series' `load()` for the episode, bound to it.
- [x] 4.2 `axis_tv_youtube_episode()`, `axis_tv_youtube_look()`, `axis_tv_youtube_confirm()`: what holds a pick back, the look, the length against the runtime, the release name, the digest, the pick judged again.
- [x] 4.3 The pages (`/series/:id/youtube`, `/look`, `/pick`); the row's link while YouTube is switched on; the row's words for a picked file (`from_youtube`); the notice after the pick.
- [x] 4.4 The daemon gives the series module the YouTube downloader.

## 5. Tests (`tests/test-web-tv-youtube.c`)

- [x] 5.1 `pick-to-import`: Picked for an episode and imported under the series' numbering; Nothing is fetched before a person confirms; A fetch for an episode waits for its import; Another episode's file; Imported from Axis's own folder.
- [x] 5.2 `switched-off`: Offered only while YouTube can run.
- [x] 5.3 `episode-with-file`: An episode that has a file. `bad-address-and-module-off`: a look's refusal keeps the box; the YouTube module switched off.
- [x] 5.4 `changed-digest`: What the confirmation showed has changed.
- [x] 5.5 `in-flight`: A pick in flight is not grabbed from the indexers; The same episode again.
- [x] 5.6 `failed-fetch`: A failed fetch for an episode.
- [x] 5.7 `in-youtube-library`: In the YouTube library.
- [x] 5.8 `removed-before-import`: Waiting for its import; Removed before its import.
- [x] 5.9 `length-note`: A length the import would stop for.
- [x] 5.10 (downloaders) Fetched for an episode: `pick-to-import` (the download completed, not imported). (import) Any other download inside the root: `tests/test-import.c` as before.
- [x] 5.11 Seen to fail with the check switched off: the sweep's keep rule, the import's exception, no blocklist.

## 6. Documents

- [x] 6.1 `docs/17-download-from-youtube.md` (Use a YouTube video for an episode, and the refusals), `docs/07-add-a-series.md`.
- [x] 6.2 `openspec/project.md`: item 23, the YouTube roadmap, the known limits.
