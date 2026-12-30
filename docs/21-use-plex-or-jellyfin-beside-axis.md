# Use Plex or Jellyfin beside Axis

This page shows you how to run Plex or Jellyfin beside Axis: point the
media server at the folders that Axis fills, connect it to Axis, and map its
paths to Axis's. Allow about 20 minutes.

Axis does not need a media server. It finds, downloads and imports without
one. A media server is useful to Axis in two ways:

- **Playback verdicts.** Axis reads which devices play what, and whether
  each device plays a file directly or the server converts it while it
  plays. From that, Axis judges whether a conversion profile is safe for a
  library ([See what converting would save](08-see-what-converting-would-save.md)).
  A conversion that replaces an original needs a safe verdict.
- **Rescan requests.** After an import, an upgrade or a removal, Axis asks
  the server to scan the one folder that changed, so that the new file shows
  up without a scan of the whole library.

Axis does nothing else with a media server:

- It does not create, change or delete libraries on the server. You add the
  libraries yourself.
- It does not change metadata, watched state, collections, users or
  settings on the server.
- It does not sign in to Plex for you. You give it the server's token.
- To Plex, Axis sends read requests (GET) only. A rescan request to Plex is
  a read request too. To Jellyfin, Axis sends read requests and one other
  request: "media updated", for a rescan.

Navidrome, a server for music, is connected the same way and is told of
albums only. [Listen on a phone through
Navidrome](41-listen-on-a-phone-through-navidrome.md) shows how. It gives
Axis no playback verdicts.

## Before you begin

You need:

- Axis with its library folders
  ([Add disks and library folders](02-add-disks-and-library-folders.md)).
- A Plex Media Server or a Jellyfin server that can read the same disks.
  It can run in another container and see the disks under other paths.
- For Plex, the server's address and its token (`X-Plex-Token`). For
  Jellyfin, the server's address and an API key.
- An administrator account in Axis.

## Point the media server at Axis's library folders

Axis fills its library folders and names every file it imports in a way
that both servers read
([The names Axis writes](#the-names-axis-writes)). The server only needs to
look in the same folders.

1. In Plex or Jellyfin, add one library for each of Axis's library folders:
   a movies library for each **Movies** library folder, and a shows library
   for each **TV** library folder. Choose the folder as the server sees it.
   In a container, that can be another path than Axis's, such as
   `/data/movies` for Axis's `/media/disk1/Movies`.
2. Leave the server's own scanning on. Axis's rescan requests are an
   addition, and the server's own scan finds anything a request missed.
   Plex's automatic detection does not work on most network mounts, so on a
   network mount the rescan requests matter most.
3. Axis files no music yet, so a **Music** library folder needs nothing in
   the server for Axis's sake.
4. For a **Books** library folder that Axis keeps, add a library in the
   server only if your server has a library for books, such as Jellyfin's.
   Plex has no library for ebooks. Axis names a book's folder
   `<Author>/<Title>` ([The names Axis writes](#the-names-axis-writes)) and
   asks the server to scan that folder after an import, as it does for a
   movie. A book that Axis hands to an ingest folder is not in a library
   folder, and no request is sent for it. Axis's book requests were not
   tried against a real Plex or Jellyfin.
5. For a YouTube library folder, add a library of its own, with the
   settings that [Download a video from YouTube](17-download-from-youtube.md)
   gives. Axis does not add it for you.

## Connect the server to Axis

1. Open **System**, then **Health**, then **Setup guide**, and open the step
   **Media servers (Plex, Jellyfin, Navidrome)**. If the step says to switch Player
   compatibility on, open **System**, then **General**, then **Modules**, and
   switch on **Player compatibility**.
2. In the **Plex** card, enter the address that Axis can reach the server
   at, with its port, such as `http://plex.example.com:32400`. Enter the
   token. The card says where Plex shows it. Select **Save the Plex
   connection**.
3. In the **Jellyfin** card, enter the address, such as
   `http://jellyfin.example.com:8096`, and an API key. In Jellyfin, open the
   **Dashboard**, then **API Keys**, and add one named Axis. Select **Save
   the Jellyfin connection**.
4. Select **Test the Plex connection** or **Test the Jellyfin connection**.
   The step shows whether the server answered.

You can set the same values under **System**, **General**, **Settings**, in
the **Player compatibility** card: **Media server address (Plex)**, **Media
server token (Plex)**, **Media server address (Jellyfin)** and **Media
server API key (Jellyfin)**. Axis never shows a token or a key again, and
never writes one to a log. Over plain `http`, the token crosses the network
unprotected, so use `https` where the server offers it. For a server with a
self-signed certificate, switch on **Accept an untrusted certificate
(Plex)** or **Accept an untrusted certificate (Jellyfin)**.

To switch a connection off, clear its address or its token.

## Map the server's paths to Axis's

The server and Axis often see the same folder under two paths. A path map
tells Axis which of the server's folders is which of its own. Without it,
Axis cannot match what the server plays to its files, and cannot tell the
server which folder changed.

1. Open **Library**, then **Player compatibility**, then **Media server
   libraries and paths**.
2. Read **The media server's libraries**. Each library of the server is
   listed with its folders as the server sees them, and one of these
   states:

   | State | What it means |
   | --- | --- |
   | **Mapped** | Every folder of the library, through the path map, is one of Axis's library folders, is inside one, or holds one. |
   | **Partly mapped** | Some of its folders are mapped and some are not. |
   | **Not mapped** | No path mapping reaches its folders. |

   A library that is not fully mapped gets no playback verdicts. Axis
   guesses nothing.

3. If Axis offers a suggestion, such as **Map this folder to
   /media/disk1/Movies**, and it is right, select it.
4. Otherwise, in the **Path map** card, choose the **Media server**, enter
   the **Media server path**, such as `/data/movies`, and the **Axis path**,
   such as `/media/disk1/Movies`, and select **Add to the path map**. The
   Axis path is a library folder, or a folder that holds library folders.
   When two mappings match a path, the longest one wins.

When you add or remove a mapping, Axis sends again the rescan requests of
the last seven days that no mapping reached and that the map reaches now.

## See what Axis told the server

1. Open **Library**, then **Player compatibility**, then **Rescan
   requests**.
2. Read **Folders the servers are told about**. Each of Axis's library
   folders has a state for each server:

   | State | What it means |
   | --- | --- |
   | **Told** | Axis sends this folder's changes to the server. |
   | **Not mapped to a Plex library** | The path map reaches the folder, but no Plex library holds it. Add a library for it in Plex. |
   | **No path mapping reaches it** | Add a path mapping for it. |

3. Read **Recent rescan requests**. Each request has the server, the folder,
   **What happened**, the number of **Tries**, the **Outcome** and a
   **Note**. To send a request that was not sent, select **Send this
   request again**.

A video that Axis downloads from YouTube is not sent. The server finds it
with its own scan.

Axis waits until a folder has been quiet for the time that **Wait before
telling the media servers about a folder** sets (30 seconds by default), so
that a movie with its subtitles is one request. A request that fails is tried
again a few times within the hour, then dropped. An import is never held up
by a server that does not answer.

To stop the requests, switch off **Tell Plex which folder changed** or
**Tell Jellyfin which folder changed** in **Settings**, in the **Player
compatibility** card. Both are on by default.

## The names Axis writes

Axis names the folder and the file of every movie, every episode and every
book it imports. With the default settings, the names of a movie and of an
episode look like this:

```text
Movies/The Lantern Keepers (2023) {tmdb-12345}/The Lantern Keepers (2023) {tmdb-12345} [WEB-DL 1080p][EAC3 5.1][x264]-DEMO.mkv
TV/Harbour Lights (2024) {tvdb-34567}/Season 03/Harbour Lights (2024) - S03E04 - Fog Bank [WEB-DL 1080p][EAC3 5.1][x264]-DEMO.mkv
```

A book's names don't follow these settings: its file is filed as
`Books/Ann Example/The Saltmere Ledger/The Saltmere Ledger - Ann Example.epub`
([Where the file goes](29-find-and-download-a-book.md#where-the-file-goes)).

Both Plex and Jellyfin read these names: the title and the year, and the
identifier in braces, which tells the server which title it is. A series'
folder carries its TheTVDB number when Axis has one, and its TMDb number
otherwise. A series that has a folder of its own on disk already, such as
`TV/Harbour Lights`, gets its episodes in that folder instead, under the
file names Axis gives them; see
[Where new episodes go](07-add-a-series.md#where-new-episodes-go). A movie
that has a folder of its own already, such as
`Movies/The Lantern Keepers 2023`, gets its new file in that folder too, so
that the server sees one folder for the movie; see
[Where the movie's file goes](04-find-and-download-a-movie.md#where-the-movies-file-goes). Axis hides
its own work files from the servers by their names, which start with a dot: `.axis-partial-` for a file that is not placed yet,
and the `.axis-recycle` folder at the top of each disk.

To change the names, open **System**, then **General**, then **Settings**,
and find the **Imports** card:

| Setting | What it does |
| --- | --- |
| **Rename imported files** | On by default. Off keeps the release's own file name, inside a folder that Axis names from the title. |
| **Identifier in folder and file names** | **For Plex and Jellyfin {tmdb-12345}** (the default), **For Jellyfin only [tmdbid-12345]**, or **None**. |
| **What follows the title in a file's name** | The edition, quality, HDR, audio, codec and release group that follow the title, as tokens such as `{[quality]}` and `{-group}`. |

A change names new imports only. Files that are already imported keep their
names. To see what a setting gives before you save it, open **Activity**,
then **Imports**, and select **File naming**.

Axis does not rename a file that it did not import, unless you ask it to.
Albums can be renamed through a plan that you confirm
([Rename albums to the naming choice](39-find-and-download-music.md#rename-albums-to-the-naming-choice)).
A file that you link by hand keeps its name until you select **Rename it to
match its link** on the title's links page
([Find and download a movie](04-find-and-download-a-movie.md)). Files
brought over from Radarr or Sonarr keep their names too.

## What can go wrong

| What you see | What to do |
| --- | --- |
| "The media server has listed no library yet." | Check the address and the token, then select the test on **Player compatibility**. |
| A library is **Not mapped** or **Partly mapped** | Add a path mapping for each of its folders, or select the suggestion. |
| A new movie does not show in Plex | Open **Rescan requests**. If the folder is **Not mapped to a Plex library**, add a Plex library for it. If it is **No path mapping reaches it**, add a mapping. Otherwise, read the request's **Note**. |
| "The connection failed:" and a reason | The address is wrong, the server is down, or the token or key was refused. The reason says which. |
| A request is dropped after its tries | The server did not answer for about half an hour. Select **Send this request again**, or let the server's own scan find the files. |
| No playback verdicts | See [What can go wrong](08-see-what-converting-would-save.md#what-can-go-wrong) on the savings page. |

## Verified

- Jellyfin: the connection, the sessions and the rescan request were run
  against a real Jellyfin 10.11.8 in a container (`make check-jellyfin`).
- Plex: the connection, the sessions, the play history and the rescan
  request were run against a real Plex Media Server 1.43.5 beside a real
  library: Plex's own log shows the request for the folder of an import,
  under the path the path map gives, answered 200. The playback verdicts
  were not checked against what the players did: the tests of the verdicts
  use answers written from Plex's documentation.
- The path map, the rescan requests and their retries are covered by the
  test suite with a real database and made-up libraries.
- That both servers read the names above, and ignore the names that start
  with a dot, follows from their documented rules. It was not checked
  against a running Plex or Jellyfin.
- The names were written by imports on a real server, for a Usenet download
  and a torrent.
