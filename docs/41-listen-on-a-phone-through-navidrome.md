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
- A Navidrome server that can read the same disks. It can run in another
  container and see the disks under other paths.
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
and then asks Navidrome to scan that album's folder. Open **Library**, then
**Player compatibility**, then **Rescan requests** to see the requests, as for
Plex and Jellyfin. Read **Recent rescan requests**.

A request ends in one of these states:

| State | What it means |
| --- | --- |
| **Sent** | Navidrome accepted the request. |
| **Waiting** | Axis has not sent it yet, or Navidrome did not answer, or refused. Axis tries again after 1, 2, 4, 8 and 16 minutes. |
| **Not sent** | No library is chosen for the Music folder that holds the album, or no path reaches it. Axis asks nothing. The note says what to set. |
| **Dropped** | Six tries failed. The note says why. |

A slow or absent Navidrome never holds up an import. Axis files the album
first, and tells Navidrome after, on a short deadline. When Navidrome does
not answer, Axis stops after the first folder of a batch and tries the rest
at the next try.

A notice under **Needs attention** says when Navidrome has not answered for a
while. It links to the **Media servers** step, where the Navidrome card is.

## What can go wrong

| What you see | Why | What to do |
| --- | --- | --- |
| "Navidrome refused the credential." | The name, the password or the key is wrong, or the user was removed. | Enter it again in the **Navidrome** card and test the connection. |
| "Navidrome says that this user may not do that." | The user is not an administrator. | Turn on the user's **Administrator** switch. |
| The test says that Navidrome does not offer API keys | You entered a key and no user name, and your Navidrome does not accept keys. | Enter a user name and its password. |
| A request is **Not sent**, and the note says no library is chosen | The Music folder has no library in the **Navidrome** card. | Choose the library, as above. |
| An album shows in Navidrome with its old tags | Axis does not write tags in this version. Navidrome shows what the files say. | None yet. |

## Known limits

- Axis tells Navidrome of an album when it files one, or restores or
  renames one. This version does not write tags into files, and does not
  remove files from the Music folder, so it tells Navidrome of nothing
  else.
- A Navidrome that sits behind a path, such as
  `https://example.com/navidrome`, is not supported: the address has no path.
- Whether Navidrome keeps an album's identity, its stars and its play
  counts, when the files in its folder change, was not tried.

## Verified

- The request, its retries, a server that is down, slow or wrong, and the
  rule that the password and the key appear in no page, log line, notice or
  stored row are covered by the test suite, with a real database and a
  stand-in Navidrome that answers as the documented Subsonic API does.
- Navidrome itself: not yet. `make check-navidrome` is written to start a
  real Navidrome in a container and check that it lists a new album after
  Axis tells it of the folder. It was not run. Until it is, the details of
  Navidrome's answers (the scan call with a folder, the form body, the
  extensions it offers) are the documented ones, and were not seen from a
  real server.
- The link to Navidrome's documentation was not opened by a person.
