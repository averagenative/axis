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
  today.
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

Axis keeps the follow with today's date and adds no album. The artist's page
now shows the card **Followed**, which says since when, which types, and how
many albums the follow has added.

Nothing on these pages asks MusicBrainz for anything. Axis asks MusicBrainz
in the background, once a day, as the next section says.

## Follow an artist with all albums

1. Open the page **Follow Bo Sample**, as in steps 1 and 2 above.
2. Select **All albums, from a list I review**, tick the types, choose the
   profile and the folder, and select **Follow**.

   Axis lists the artist's albums that it has stored, by type. Nothing is
   followed or added yet. The albums of the types you chose are ticked. An
   album that Axis manages already shows its state and can't be ticked. For
   example:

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
with **Add these albums**. An album that you left unticked isn't added later
because of its date: after this, the follow adds only albums whose first
release is after the day that you followed.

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

An album whose date is only a year or a month that includes the day you
followed isn't added, because Axis can't tell that it came out after that
day. Axis weighs it again at each read. An album with no date yet waits
the same way.

An album that you remove from **Music** is never added again by the follow,
whoever added it. This holds if you follow the artist again, unless you
tick the album on the list that you review.

## When Axis looks for new albums

The job **Looking for new albums of followed artists** runs every hour and
reads a day's share of the follows, the one read least recently first. An
artist is read again about once a day. To see it, open **Activity**, then
**Jobs**.

The job keeps to a share of the requests that MusicBrainz allows Axis, so
that your searches and the recognition of your music go on while it reads.
MusicBrainz allows one request a second. The setting **Share of MusicBrainz's
requests for followed artists**, in the **Music settings** card under
**System**, then **General**, then **Settings**, is the share in percent of
the 3,600 requests of an hour. The default is 50. Reading one
artist takes one request for each 100 albums that MusicBrainz lists for them.

Axis counts what the job asked in the last hour in its database, so that a
restart doesn't let it ask more. When the share is used up, the follows left
wait for the next run. A read that the share cuts short stores nothing, and
isn't a failure.

An album appears when MusicBrainz lists it. If MusicBrainz lists an album
late, so does Axis.

## When a read fails

A read that fails for one artist, because MusicBrainz has no such artist
any more or its answer can't be read, is said on the artist's card, **The
last 2 reads of its albums failed**, with the reason. Axis tries again after
6 hours. After three failed reads in a row, **Needs attention** has one
notice for that artist, which links to the card. A read that works ends it.

A failure that is MusicBrainz's for every follow, such as MusicBrainz not
answering or asking Axis to wait, isn't counted against any follow. The job
stops for that run and tries at the next.

## Stop following an artist

The card **Followed** has two buttons:

- **Stop following**: Axis stops looking for new albums. The albums that the
  follow added stay in **Music**, with their downloads and files. The
  confirmation page says how many they are.
- **Stop following and remove its albums without files**: Axis stops
  looking and removes the albums that the follow added that have no file and
  no download under way. The confirmation page lists them by name, and
  says how many albums stay because they have files or a download. Axis
  removes exactly the albums that the page listed. If the list changed since
  you opened the page, Axis does nothing and asks you to open it again.

Neither way touches a file. A removed album keeps its details and its
history.

To follow the artist again, select **Follow** again.

## Troubleshooting

| Symptom | Cause and fix |
| --- | --- |
| **Follow** isn't on the artist's page | You need an administrator account. |
| "Axis follows that artist already" | The artist has a follow. Open the artist's page and see the card **Followed**. |
| The follow added nothing | MusicBrainz lists no album of the chosen types with a first release after the day you followed, or the job hasn't read the artist yet. The card says when it last did. |
| The follow added an album that I removed | It didn't: a removed album is never added again by that follow. Check that the album isn't a different release group of the same title. |
| A new album is missing | MusicBrainz doesn't list it yet, or lists it with another type than the ones you chose. Open the artist's page for the type that MusicBrainz gives it. |
| "The albums without files changed since the confirmation listed them" | An album got a file or a download after you opened the page. Open the page again. |
| A notice says that a followed artist can't be read | See [When a read fails](#when-a-read-fails). |

## Verified

Ran only in tests, with a made-up artist and a stand-in MusicBrainz
(`tests/test-web-music.c`, `/music/follow/`), never against the real
MusicBrainz and not in a browser:

- The form, the review and the follow itself cause no request to MusicBrainz.
- A follow of all albums adds the albums left ticked and no other, and is
  kept with its day and its types.
- A follow of new albums adds, after its day, the albums of the chosen types
  and no older one, no single or live album unless chosen, and none twice.
- An album removed is not added again, although the next read lists it.
- The job asks for at most its share of an hour, keeps that count in the
  database across a restart, and reads the follow that waited when the hour
  has passed.
- Three failed reads in a row make one notice, which a good read ends, and a
  failure of MusicBrainz as a whole counts against no follow.
- Both confirmations say what they do. Stopping keeps the albums, and the
  second way removes only the albums without files and without a download
  under way, which the page listed, and touches no file.

Not run: the daily job on a real installation, a real artist with hundreds
of albums, and a follow of more than a few artists.
