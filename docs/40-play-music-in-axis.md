# Play music in Axis

This page shows you how to play the songs of an album from its page in
Axis, what to do with a song that your browser can't play, how to play a
whole album in another player such as VLC, and what happens when a song
ends. Allow about 5 minutes.

Axis plays a song straight from the disk, as the file is. It converts
nothing, so whether a song plays depends on the browser and on the format
of the file.

## Before you begin

You need:

- An administrator account. Only administrators can play songs in Axis in
  this version. Anyone who can sign in sees which songs of an album are in
  the library, and nothing more.
- The Music module on, and an album with at least one song in the library.
  [Find and download music](39-find-and-download-music.md) shows you how
  to get one.

## Play a song

1. Open **Media**, **Music**, and then the album.
2. Find the **Songs** card. Its last column, **In the library**, holds a
   player for each song that Axis has a file for. A song with no file says
   **Not in the library**.
3. Select the play button of a song.

A page of twenty songs loads no audio until you select a play button, so
the page opens quickly and a download doesn't start until you ask.

Axis sends the file with byte ranges, so you can move to any point of a
song without waiting for the rest of it to load.

## What plays in which browser

Axis doesn't ask which browser you use, and it didn't try any browser
(see [Known limits](#known-limits)). It says what the browsers' own
documents say. The table shows what most browsers are believed to play.

| Format | Chrome and Edge | Firefox | Safari on a Mac | Safari on an iPhone or iPad |
| --- | --- | --- | --- | --- |
| MP3 | Yes | Yes | Yes | Yes |
| AAC in M4A | Yes | Yes, through the system | Yes | Yes |
| ALAC in M4A | No | No | Yes | Not stated |
| FLAC | Yes | Yes | Yes | The documents disagree |
| Opus in Ogg | Yes | Yes | From version 18.4 | From version 18.4 |
| Vorbis in Ogg | Yes | Yes | From version 18.4 | From version 18.4 |
| WMA, APE, WavPack, DSD | No | No | No | No |

## A song that your browser can't play

A song of a format that most browsers can't play says so in words on its
row, and has a button, **Make a link for a media player**, instead of a
player:

- WMA, APE, WavPack and DSD files, in every browser.
- ALAC files, in every browser but Safari. An ALAC song keeps its player,
  because Safari plays it, and says that other browsers may not.

Select **Make a link for a media player**. The page that opens shows an
address that you open in VLC, mpv or another player. It plays that one
song, with no login, for 4 hours.

A browser that has no player at all shows a line in the place of the
player, with a link to open the song in a media player.

## One song after another

When a song ends, its player asks Axis for the next song's player. The
next song is the next one that has a file Axis offers a player for. Axis
puts that player in the place of the next song's player on the page, and
starts it.

Whether the next song starts by itself depends on your browser. Some
browsers refuse to start sound that a page didn't start in answer to a
press. When yours does, the next song's player appears with the play
button ready, and you select it. The last song of the album has nothing
after it.

Axis has no script of its own for this: the page asks for the next player
with htmx, which it loads already.

## Play an album in another player

Use this to play a whole album in VLC, mpv or another player that reads a
playlist.

1. Open the album's page.
2. On the **Songs** card, select **Play in another player**.
3. Open the file that your browser downloads (`Copperfen Nights.m3u`, for
   example) in the player.

The list holds a link for each song that has a file, in the album's
order. Each link works for 4 hours, without a login, for that one song.
Anyone who has the list can play those songs until then, so keep it to
your own devices. Restarting Axis ends every link. Axis doesn't keep the
list: select the button again for a new one.

The addresses in the list begin with the address you opened Axis at. If you
opened it at an address that can't be written into a link, the page says
so: open Axis at its usual address and try again. When Axis is behind a
reverse proxy, see [Run behind a reverse proxy](13-run-behind-a-reverse-proxy.md).

## How many songs play at once

The players share the limit of streams that the preview of movies and
episodes has: 8 files at a time. When all 8 are in use, a player's request
is answered with "busy" and a wait of a few seconds. Select play again.

## Known limits

- **No browser was tried.** The project that wrote this page had no
  browser. The routes and the markup are tested, and the table above is
  what the browsers' own documents say. Chrome, Firefox and Safari were not
  tried. In particular, it is not confirmed that htmx hears the song's
  `ended` event in each browser, nor that each browser starts a player
  that arrived after you pressed play on another. Where a browser doesn't,
  you select play on the next song yourself.
- No transcoding. Axis never converts a song to play it, so a song of a
  format that your browser doesn't play needs another player.
- Only administrators can play songs in Axis.
- A short copy that a worker converts, as a conversion's trial is played,
  is not offered for a song.
- Songs are played from the library only. A song that Axis has not filed
  yet isn't played.

## Troubleshooting

| What you see | Why | What to do |
| --- | --- | --- |
| No player on a song, and a note about its sound | The song's format is one that most browsers can't play. | Select **Make a link for a media player**, and open the address in VLC or mpv. |
| A play button that does nothing, or an error in the player | This browser doesn't play that format, or the file is damaged. | Use a link for a media player. Check the file under **Library**. |
| The next song doesn't start by itself | Your browser doesn't start sound that you didn't start yourself. | Select play on the next song. Its player is ready. |
| The page of an album shows **In the library** and no player | You aren't an administrator. | Ask an administrator. |
| "Busy" or a wait on a player | 8 files are being sent already. | Wait a few seconds and select play again. |
| "This link has ended" | The link is older than 4 hours, or Axis restarted. | Select **Play in another player** again. |
| "None of this album's songs has a file in the library yet" | No song of the album is filed. | Wait for the import, or see [Find and download music](39-find-and-download-music.md#when-a-download-waits-for-you). |
| "The address you opened Axis at cannot be written into a link" | You opened Axis at a name that Axis can't write into an address. | Open Axis at its usual address and try again. |

## Verified

- The album page's players (a source of each file's play address and
  type, no audio loaded until play, a song without a file), the part that
  asks for the next player (with `autoplay` and the way to the one after),
  a played file's bytes and a range of them, the songs of formats that
  browsers can't play (APE, WavPack) and the ALAC song that keeps its
  player, the `.m3u` list with its headers, its links playing without a
  session and ending after 4 hours, the album with no file, and the pages
  of someone who isn't an administrator are covered by the test suite on
  2026-12-25 (`tests/test-web-music.c`, `/web/music/player`).
- No browser was tried: Chrome, Firefox and Safari were not run against
  these pages, and what each does with the next song, and what plays in
  each, is from the browsers' documents and not from a trial.
- The limit of streams at once is the preview's, which
  `tests/test-web-preview.c` covers, and the songs go through its
  handler.
