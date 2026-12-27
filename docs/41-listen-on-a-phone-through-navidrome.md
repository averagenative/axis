# Listen on a phone through Navidrome

This page shows you how to connect Navidrome to Axis, so that an album that
Axis files in your Music folder shows up in Navidrome, and in the phone apps
that play from it, without a scan of your whole collection. Allow about 15
minutes.

Navidrome is a server for music. Axis does not play music and is not a
music player. Navidrome plays it, to a browser or to a phone app. Axis
finds, downloads and files the albums, and then tells Navidrome which one
folder changed.

Axis does nothing else with Navidrome:

- It does not create, change or delete libraries, users or settings on
  Navidrome.
- It does not change an artist, an album, a play count or a star.
- It asks Navidrome for its list of music libraries when you test the
  connection, and, after it files an album, to scan the one folder of that
  album. It does not ask for a scan of a whole library.
- Navidrome gives Axis no evidence of which devices play which files. The
  playback verdicts that [Use Plex or Jellyfin beside
  Axis](21-use-plex-or-jellyfin-beside-axis.md) describes come from Plex and
  Jellyfin only, and the **Player compatibility** pages have no Navidrome
  card.

## Before you begin

You need:

- The Music module switched on, and a Music library folder
  ([Find and download music](39-find-and-download-music.md)).
- Navidrome 0.59.0 or later, on a server that can read the same disks. It
  can run in another container and see the disks under other paths. An
  older Navidrome scans every library when it is asked to scan one folder,
  so Axis does not ask it, and the test of the connection says which version
  you need.
- The address that Axis can reach Navidrome at, with its port, such as
  `http://navidrome.example.com:4533`. The address has no path after the
  port.
- An administrator account in Axis, and an administrator account in
  Navidrome to make a user for Axis.

## Make a user for Axis in Navidrome

Navidrome lets only an administrator ask for a scan. Make a user that is
for Axis alone, so that you can remove it without touching your own account.

1. Sign in to Navidrome as an administrator and open **Users**.
2. Add a user named `axis`, and give it a password.
3. Turn on the user's **Administrator** switch.

Where your Navidrome offers API keys, a key made for that user does the same
job as the name and the password. Use a key if you can: Axis then keeps one
value and not a name and a password. See
[Navidrome's documentation](https://www.navidrome.org/docs/) for how your
version makes one.

Axis sends the password only as the token that the Subsonic API defines (a
hash of the password with a value that changes each time), never the
password itself. It sends a key only in the body of a request, never in an
address, where Navidrome's log or a proxy in front of it would keep it. A
Navidrome that does not take requests as a form gets no key from Axis: give
it the user name and the password. Every Navidrome from 0.59.0 that was tried
takes requests as a form.

## Connect Navidrome to Axis

1. Open **System**, then **Health**, then **Setup guide**, and open the step
   **Media servers (Plex, Jellyfin, Navidrome)**.
2. In the **Navidrome** card, enter the address.
3. To use a user, enter its name in **Media server user name (Navidrome)**
   and its password in **Media server API key or password (Navidrome)**. To
   use an API key, leave the name empty and enter the key.
4. Select **Save the Navidrome connection**.
5. Select **Test the Navidrome connection**. The step shows whether
   Navidrome answered, how many music libraries it has, and its version.
   The test fails, and says what to change, when the user is not an
   administrator in Navidrome or when Navidrome is older than 0.59.0.

You can set the same values under **System**, **General**, **Settings**, in
the **Player compatibility** card. Axis never shows the password or the key
again, and never writes it to a log, a notice or an error message. Over plain
`http`, it crosses the network unprotected, so use `https` where Navidrome
offers it. For a server with a self-signed certificate, switch on **Accept an
untrusted certificate (Navidrome)**.

To switch the connection off, clear the address or the password.

## Choose the library of each Music folder

Navidrome names its libraries by a number. Axis keeps the list that the
last test of the connection read, and offers it to you.

1. In the **Navidrome** card, find the form of each Music library folder.
2. In **Navidrome library that holds it**, choose the library of Navidrome
   that holds the folder.
3. In **Where Navidrome sees this folder**, enter the folder's path as
   Navidrome sees it, such as `/music`.
4. Select **Save this folder's library**.

To forget a choice, choose no library and save.

If you add a library to Navidrome later, test the connection again, and the
form offers it.

## See what Axis told Navidrome

After Axis files an album, it waits until the album's folder has been quiet
for the time that **Wait before telling the media servers about a folder**
sets (30 seconds by default), so that the files of one album are one request,
and then asks Navidrome to scan that album's folder. Navidrome ignores a
request for a scan while it is scanning, so Axis first asks whether a scan
is running and waits for it to end, and names all the folders that are
ready in one request. Open **Library**, then
**Player compatibility**, then **Rescan requests** to see the requests, as for
Plex and Jellyfin. Read **Recent rescan requests**.

A request ends in one of these states:

| State | What it means |
| --- | --- |
| **Sent** | Navidrome accepted the request. |
| **Waiting** | Axis has not sent it yet, or Navidrome did not answer, or refused. Axis tries again after 1, 2, 4, 8 and 16 minutes. When the note says that Navidrome was scanning, or that the time for one run was up, no try was counted, and Axis sends it a minute later. |
| **Not sent** | No library is chosen for the Music folder that holds the album, or no path reaches it. Axis asks nothing. The note says what to set. |
| **Dropped** | Six tries failed. The note says why. |

A slow or absent Navidrome never holds up an import. Axis files the album
first, and tells Navidrome after, on a short deadline. When Navidrome does
not answer, Axis stops after the first folder of a batch and tries the rest
at the next try. One run gives Navidrome at most 2 minutes, so a slow
Navidrome does not hold up what Axis asks of Plex and Jellyfin.

When Navidrome refuses one folder, that folder alone waits for its next try,
behind the folders that have not failed, and Axis sends the others. When
Navidrome refuses three folders in a row, Axis stops the run and counts
Navidrome as failing.

A notice under **Needs attention** says when Axis's requests to Navidrome
have failed for 30 minutes, counted from the first request that failed. It
links to the **Media servers** step, where the Navidrome card is.

## What can go wrong

| What you see | Why | What to do |
| --- | --- | --- |
| "Navidrome refused the credential." | The name, the password or the key is wrong, or the user was removed. | Enter it again in the **Navidrome** card and test the connection. |
| The test says that the user is not an administrator, or a request says "Navidrome says that this user may not do that." | The user, or the user that the key belongs to, is not an administrator. | Turn on the user's **Administrator** switch, then test the connection again. |
| The test says that Navidrome does not offer API keys | You entered a key and no user name, and your Navidrome does not accept keys. | Enter a user name and its password. |
| The test says that this Navidrome does not take requests as a form | You entered a key, and Axis sends a key only in a form. | Update Navidrome, or enter a user name and its password. |
| The test says that this Navidrome is an older version | Navidrome before 0.59.0 scans every library for a request of one folder. | Update Navidrome to 0.59.0 or later. |
| "Navidrome answered without its libraries." | Navidrome answered, but not with a list of libraries. Axis keeps the libraries and the choices it had. | Test the connection again later. |
| A request says that Navidrome has no library of the one chosen | The library was removed from Navidrome. | Test the connection, then choose the library of the Music folder again. |
| A request is **Not sent**, and the note says no library is chosen | The Music folder has no library in the **Navidrome** card. | Choose the library, as above. |
| An album shows in Navidrome with its old tags | Navidrome shows what the files say. Axis writes tags only into the MP3 and FLAC songs that it files from a download, when **Write tags at import** is on, and from an import folder whose **Tag what this folder brings in** is on. Songs filed before, songs filed as they came, songs filed from another import folder, and files that were in the Music folder already keep the tags that they have. | Open the album's page in Axis. Its line says why a song was filed without tags. Axis can't fix the tags of files in your library yet. |

## Known limits

- Axis tells Navidrome of an album when it files one, or restores or
  renames one. Axis writes tags only into a song as it files it, before it
  tells Navidrome, and doesn't remove files from the Music folder, so it
  tells Navidrome of nothing else.
- A Navidrome that sits behind a path, such as
  `https://example.com/navidrome`, is not supported: the address has no path.
- When a MusicBrainz album id is written into the files of an album that had
  none, Navidrome 0.66.0 gives the album a new id. Its star, its rating and
  its play count move to the new id, but a phone app or a playlist that keeps
  the old id no longer finds the album. Axis writes tags only into the songs
  that it files, never into files that are in the Music folder already. When
  Axis completes an album whose earlier songs have no MusicBrainz album id,
  the album has songs with the id and songs without it. How Navidrome groups
  those songs isn't verified.
- When Navidrome starts a scan of its own in the moment between Axis's
  question and Axis's request, Navidrome ignores Axis's request, and Axis
  does not know it. Navidrome's own watcher, when it is on, then finds the
  album.

## Verified

- The request, its retries, a server that is down, slow or wrong, and the
  rule that the password and the key appear in no page, log line, notice or
  stored row are covered by the test suite, with a real database and a
  stand-in Navidrome that answers as the documented Subsonic API does.
- Navidrome itself, version 0.66.0, on 2026-12-26: `make check-navidrome`
  starts it in a container with its watcher off and checks that it lists an
  album after Axis tells it of the folder, and not the album beside it; that
  Axis signs in with a user and a password and with an API key, and sends
  each as a form; that the test fails for a user who is not an
  administrator; and what writing a MusicBrainz album id does to the album's
  id. It passed. Navidrome 0.58.0 was tried by hand: it scans every library
  for a request of one folder.
- The link to Navidrome's documentation was not opened by a person.
