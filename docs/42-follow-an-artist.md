# Follow an artist

This page shows you how to follow an artist, so that Axis adds each new
album of theirs as MusicBrainz lists it. You can take only new albums, or
first review all of the artist's albums and choose which ones Axis adds. It
also shows you what a follow adds and leaves out, when Axis looks for new
albums, what to do when it can't, and how to stop following. The example
artist is Bo Sample. Allow about 10 minutes.

Following adds albums to **Music** as **Add these albums** does, each with
the follow's format profile and library folder and with its switch on. Axis
then searches for each album, as for any album that you add. Following
never changes an album that Axis already manages, and never touches a
file.

Movies and TV have no artists to follow. To follow an author of books
instead, see [Follow an author](36-follow-an-author.md).

## Before you begin

You need:

- An administrator account. Only administrators can follow an artist or stop
  following. Everyone who can see **Music** can see **Artists**, which marks
  the artists that you follow.
- The Music module switched on, with a library folder for Music. See
  [Find and download music](39-find-and-download-music.md).
- An artist that Axis knows: one that you found on **Add music**, or one of
  an album in **Music**.

## Choose only new albums or all albums

When you follow an artist, you choose one of these:

- **Only new albums**: Axis adds nothing now. It adds each album of the
  types that you choose that MusicBrainz lists with a first release after
  today. Today is the date in UTC, not in your time zone.
- **All albums, from a list I review**: Axis first lists the artist's albums
  that it has stored, with the types that you chose ticked. It adds the
  albums that you leave ticked. After that, it adds each new album, as
  **Only new albums** does.

You also choose:

- **Album types to take.** The studio albums and the EPs are ticked. A
  single, a live album, a compilation, a soundtrack, a remix, a demo or
  another kind is left out unless you tick it.
- **Format profile** and **Library folder** of the albums that the follow
  adds. If there is exactly one Music folder, Axis chooses it for you.

## Follow an artist with only new albums

1. Open **Media**, then **Music**, then **Artists**, then the artist, such
   as "Bo Sample". You can also open the artist from a search result on
   **Add music**.
2. In the card **Follow this artist**, select **Follow**.
3. On the page **Follow Bo Sample**, select **Only new albums**.
4. Tick the album types to take, choose the **Format profile** and the
   **Library folder**, and select **Follow**.

Axis keeps the follow with today's date in UTC and adds no album. The
artist's page now shows the card **Followed**, which says since when, which
types, and how many albums the follow has added.

Nothing on these pages asks MusicBrainz for anything. Axis asks MusicBrainz
in the background, once a day, as the next section says.

## Follow an artist with all albums

1. Open the page **Follow Bo Sample**, as in steps 1 and 2 above.
2. Select **All albums, from a list I review**, tick the types, choose the
   profile and the folder, and select **Follow**.

   Axis lists the artist's albums that it has stored, by type. Nothing is
   followed or added yet. The albums of the types you chose are ticked,
   except an album that you said no to before, which is unticked and says
   why. An album that Axis manages already shows its state and can't be
   ticked. For example:

   | Add | Album | Type |
   | --- | --- | --- |
   | Ticked | Copperfen Nights (2019) | Albums |
   | Ticked | Tidewater Almanac (2021) | Albums |
   | Ticked | Saltmere EP (2018) | EPs |
   | Unticked | Harbour Clerk (2019) | Singles |
   | Unticked | Live at the Example Hall (2022) | Live |

3. Tick or untick the albums as you want.
4. Select **Follow and add these albums**.

Axis keeps the follow, then adds the ticked albums as the artist's page does
with **Add these albums**. After this, the follow adds only albums whose
first release is after the day that you followed.

An album that you leave unticked is your no to it: no follow adds it later,
whatever its date. That includes an album of a type that you didn't choose,
which the list shows unticked. To get such an album later, tick it on the
list of a follow, or add it from the artist's page.

If the list says "Axis has no album of this artist stored", open the
artist's page first. The page reads the artist's albums from MusicBrainz
when you open it as an administrator and it has never read them.

## What the follow adds

Once a day, Axis reads the artist's albums at MusicBrainz again. It adds
each album that:

- is of a type that you chose,
- has a first release date after the day you followed,
- Axis doesn't manage already, and
- you haven't removed from Axis.

Axis adds the album with its switch **Get the missing songs** on, with the
follow's format profile and library folder, and an album that
MusicBrainz lists before its date is **Not out yet**. The album's history
says "Added by the follow of its artist, to get the whole album." An album
that a follow adds is in the history and never a notice.

An album whose date is only a year or a month counts from the first day of
that year or month. If that day isn't after the day you followed, the album
isn't added, because Axis can't tell that it came out after the follow. For
example, an album dated "2021" isn't new to a follow made on 2021-06-01. An
album with no date isn't added until MusicBrainz gives it one.

### What no follow adds

An album that you said no to is never added by a follow. You say no to an
album when you remove it from **Music**, however it was added, or when you
leave it unticked on the list of a follow of all albums. This holds:

- after you stop following, and if you follow the artist again,
- for every artist credited on the album, so a follow of the other artist
  of a shared album doesn't add it either, and
- when MusicBrainz names the album by another id, because Axis keeps every
  id that it learned for the album.

To get such an album after all, add it from the artist's page or from **Add
music**, or tick it on the list of a follow of all albums.

A follow also doesn't add a second copy of an album. If MusicBrainz lists
one album twice, as two release groups, the follow adds it once. Axis takes
two release groups of one artist with the same title, the same type and the
same year as one album. The title is compared without case and punctuation,
and an album with no year matches any year.

### Known limits

- An old album that MusicBrainz lists for the first time with only a recent
  release, such as a reissue, has that release's date as its first
  release. A follow takes it for a new album and adds it. Remove it if you
  don't want it; no follow adds it again.
- Two different albums of one artist with the same title, type and year are
  taken as one, so a follow adds only one of them. Add the other from the
  artist's page.
- A read takes at most 2,000 albums of the artist, in the order that
  MusicBrainz lists them. For an artist with more, a new album can be past
  that point, and the follow doesn't see it.
- The follow's day is the date in UTC. Near midnight it can differ from the
  date where you are by a day.

## When Axis looks for new albums

The job **Looking for new albums of followed artists** runs every hour and
reads a day's share of the follows, the one read least recently first. An
artist is read again about once a day. To see it, open **Activity**, then
**Jobs**.

The job keeps to a share of the requests that MusicBrainz allows Axis, so
that your searches and the recognition of your music go on while it reads.
Axis asks MusicBrainz at most once every 1.25 seconds, under the one request
a second that MusicBrainz allows. The setting **Share of MusicBrainz's
requests for followed artists**, in the **Music settings** card under
**System**, then **General**, then **Settings**, is the share in percent of
the 2,880 requests of an hour. The default is 50. Reading one
artist takes one request for each 100 albums that MusicBrainz lists for them.

Axis counts what the job asked in the last hour in its database, so that a
restart doesn't let it ask more. When the share is used up, the follows left
wait for the next run. A read that the share cuts short stores nothing, and
isn't a failure.

An album appears when MusicBrainz lists it. If MusicBrainz lists an album
late, so does Axis.

## When a read fails

A read can fail for one artist. MusicBrainz might answer that it has no such
artist any more (404), refuse the question for that artist (another 4xx),
answer with an error of its own (5xx), not answer in time, or answer with
something that Axis can't read. The failure counts against that artist's
follow, and the job goes on to the next follow. The artist's card says, for
example, **The last 2 reads of its albums failed**, with the reason. The
follow goes to the back of the line, and Axis tries it again after 6 hours.

After three failed reads in a row, **Needs attention** has one notice for
that artist, which links to the card. If you dismiss the notice, it stays
dismissed while the same failures go on. A read that works ends the
notice. If reads fail three times again after that, the notice comes back.

When MusicBrainz fails as a whole, no follow is held to blame. The job stops
for that run and tries again at the next, an hour later. Axis takes these
as MusicBrainz's failure:

- MusicBrainz asks Axis to wait (429, or 503 with a time to wait).
- The reads of two follows in a row get no answer, or an error of
  MusicBrainz's own (5xx).
- Axis holds back its requests to MusicBrainz after earlier failures, or
  MusicBrainz is switched off.

When a 5xx or a time-out is the last read of a run, Axis has no next read
to tell it from MusicBrainz's failure. It counts against that follow. If you
follow only one artist, a long outage of MusicBrainz can then make the
notice.

## Stop following an artist

The card **Followed** has two buttons:

- **Stop following**: Axis stops looking for new albums. The albums that the
  follow added stay in **Music**, with their downloads and files. The
  confirmation page says how many they are.
- **Stop following and remove its albums without files**: Axis stops
  looking and removes the albums that the follow added that have no file and
  no download under way. The confirmation page lists them by name, and
  says how many albums stay because they have files or a download.

Axis removes only the albums that the confirmation page listed, and only
those that still have no file and no download when you confirm. An album
that got a file or a download after you opened the page stays. The page
after the confirmation lists each album that wasn't removed, and why. An
album that the follow added after you opened the page isn't removed.

An album removed this way counts as an album that you removed: no follow
adds it again. See [What no follow adds](#what-no-follow-adds).

Neither way touches a file of an album. If Fix tags keeps originals of an album
that it removes, the confirmation page says how many, and Axis keeps them. A
removed album keeps its details and its
history.

To follow the artist again, select **Follow** again. The new follow starts
from its own day, and keeps to every album that you said no to before.

## Troubleshooting

| Symptom | Cause and fix |
| --- | --- |
| **Follow** isn't on the artist's page | You need an administrator account. |
| "Axis follows that artist already" | The artist has a follow. Open the artist's page and see the card **Followed**. |
| The follow added nothing | MusicBrainz lists no album of the chosen types with a first release after the day you followed, or the job hasn't read the artist yet. The card says when it last did. |
| The follow added an album that I removed | Check that it's the same album. A follow never adds an album that you removed, under any of its ids, or one with the same title, type and year. An album with another title, such as a deluxe edition entered as its own release group, is a different album to Axis. Remove it too. |
| The follow added an old album | MusicBrainz lists it with only a recent release. See [Known limits](#known-limits). |
| A new album is missing | MusicBrainz doesn't list it yet, lists it with another type than the ones you chose, or it has the same title, type and year as an album that you removed or left unticked. Open the artist's page for the type that MusicBrainz gives it, and add the album from there. |
| After **Stop following and remove its albums without files**, some albums are still there | They got a file or a download after you opened the confirmation page, or the follow added them after that. The page after the confirmation lists each one that stayed. Remove them from their own pages if you want. |
| A notice says that a followed artist can't be read | See [When a read fails](#when-a-read-fails). |

## Verified

Ran only in tests, with a made-up artist and a stand-in MusicBrainz
(`tests/test-web-music.c`, `/music/follow/`), never against the real
MusicBrainz and not in a browser:

- The form, the review and the follow itself cause no request to MusicBrainz.
- A follow of all albums adds the albums left ticked and no other, and is
  kept with its day and its types. An album left unticked and dated after
  that day isn't added by the next read, by a follow made again, or by a
  follow of the other artist credited on it.
- A follow of new albums adds, after its day, the albums of the chosen types
  and no older one, no single or live album unless chosen, and none twice. A
  follow day inside a date of only a year or a month, and an album with no
  date, add nothing.
- An album removed is not added again by the next read, by a follow made
  again after Stop following, or under another id of its record. Two release
  groups of one album are added once, and neither comes back after the one
  added is removed. An album of a secondary type that Axis doesn't know is
  among the others, not a studio album.
- The job asks for at most its share of an hour, also when a run starts
  with part of the hour used, keeps that count in the database across a
  restart, and reads the follow that waited when the hour has passed.
- Three failed reads (404) in a row make one notice, which stays dismissed
  while the failures go on, and which a good read ends. A 400 counts at once
  and the run goes on; a 500 counts once the next follow's read works; the
  reads of two follows failing, or a 429, stop the run and count against no
  follow.
- A follow stopped while its list is read adds nothing from it.
- When MusicBrainz merges two stored artists, the follow and the refusals of
  the one that goes are the kept artist's.
- Both confirmations say what they do. Stopping keeps the albums. The second
  way removes only the albums that the page listed and that still have no
  file and no download, says which stayed and why, refuses each album that
  it removes for every artist credited on it, and touches no file.

Not run: the daily job on a real installation, a real artist with hundreds
of albums, and a follow of more than a few artists.
