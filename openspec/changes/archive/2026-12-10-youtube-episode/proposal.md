# A YouTube video for an episode

Item 23 of the 1.0 list: slice Y2 of the YouTube scope (`scope-youtube-source`).

## Why

Some series publish episodes on YouTube that no indexer carries: a season of uploads named by year, a web series, an episode only the channel has. The YouTube downloader of slice Y1 fetches one video into a YouTube library folder of its own, apart from the series. A person who wants such a video as an episode's file had to download it there, move it into the series' folder by hand, name it as the series' other episodes are named, and link it on the series' links page.

## What changes

- **Pick a YouTube video for an episode.** An episode's row on the series' page offers "Pick a YouTube video for S01E02" to an administrator, while YouTube is switched on, for an episode with no file and nothing in flight. Its page (`/series/:id/youtube?episode=N`) shows the episode and takes a video's address; the YouTube downloader's look says what the video is (title, channel, length, upload date, what would be taken), shown beside the episode; nothing is fetched before a person confirms. A page that cannot offer it says why, as the YouTube pages do (YouTube switched off, paused, held back by the outbound binding, yt-dlp missing; the episode gone, with a file, in flight; the series with no library folder).
- **A grab by hand bound to the episode.** Confirmed, the pick is a grab of the series with the protocol `youtube`, made by hand and bound to the episode as a grab by force is (set aside "hand", bound): claimed as every grab (the series' row locked, the episode locked and checked in flight), then sent to the built-in client "YouTube (yt-dlp)". From the claim on the episode is in flight: no search grabs a release of it from the indexers, and the episode is not picked twice. The grab's reason and the series' history say who picked which video (its id, title and channel), for which episode, and when.
- **Fetched beside the series, imported as any grab's download.** The fetch works in the series' TV library folder (`.axis-youtube/<video id>-<job>`, Axis's own folder that both media servers and the scans pass by), and leaves the one file there: that folder is its download's place. The download completes like any client's, and the series' follow-up and import take it: the import's naming names the file under the series' numbering, its source in the release group's place (`... [WEB-DL 1080p]...-YouTube.mkv`), the move into the series' folder is one rename with the import's own records of each step, and the file is linked as a grab by force's file is (by the person who picked it, kept by hand).
- **One record and one place for each video.** A video that is being fetched, is in the YouTube library with its file there, waits for an episode's import, or is an episode's file in the library is not fetched again, for an episode or for the YouTube library; the page says where it is.
- **A failed fetch.** It goes on no blocklist (nothing a search finds is that video), no search follows it (the next one is a person's choice), and the series' history says so in its own words. Removed on the Downloads page before its import, the folder it was left in goes at once.

## What does not change

- Better releases: a picked video's file is kept by hand, and Axis never replaces it by itself; only a person's manual search does, with its tick.
- The YouTube library and its pages, except that a video fetched for an episode says so there and is not downloaded again into the library.
- The import's rules for every other download: only a YouTube download in Axis's own folder for it is taken from inside a library folder, and is always moved.
- Out of scope (later slices): a series' YouTube source (a channel or playlist paired with episodes), followed playlists and channels, subtitles and thumbnails, moving a video already in the YouTube library into a series.

## Impact

- Schema: `0092_youtube_episode.sql` (the protocol `youtube` on `series_grab` and `import`; `youtube_video.target` and `target_label`).
- Code: `src/youtube/axis-youtube.c`, `axis-youtube-fetch.c` (the target, the place, the hand-over, the sweep); `src/download/` (a built-in kind's finished download that waits for its import; the asking module on the release); `src/acquire/axis-acquire-search.c` (`axis_acquire_grab_address()`), `axis-acquire-follow.c` (no blocklist and its own words for a YouTube grab); `src/import/axis-import-run.c` (Axis's own folder in the root, always moved, nothing to ask of the client); `src/modules/tv/axis-tv-youtube.c` and `axis-tv-web-youtube.c` (new), `axis-tv-search.c`, `axis-tv-store.c`, `axis-tv-web-view.c`; `src/web/axis-web-youtube.c`; `src/axisd/main.c`.
- Specs: youtube, tv, downloaders, import.
- Documents: `docs/17-download-from-youtube.md`, `docs/07-add-a-series.md`, `openspec/project.md`.
