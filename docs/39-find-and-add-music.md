# Find and add music

This page shows you how to switch the Music module on, choose how Axis
names albums, give MusicBrainz a contact, find an artist or an album, from
**Add music** or from the search box at the top of every page, and add
albums to the list of music that Axis looks after. It also shows you
how to read an album's page, choose the edition whose songs count, stop
looking for an album, and remove one. The example artist is Bo Sample and
the example album is "Copperfen Nights". Allow about 10 minutes.

This version of Axis finds and keeps the albums that you want. It doesn't
search your indexers for them, download them, or import their files yet:
a later version does. An album that you add now waits as **Wanted**, and
that version starts on it.

## Before you begin

You need:

- An administrator account. Only administrators can switch the module on,
  and add, change or remove an album. Everyone who can sign in can see the
  albums, the artists and their states.
- Axis able to reach `musicbrainz.org` and `coverartarchive.org`.
  MusicBrainz gives the details of artists and albums, and the Cover Art
  Archive gives their covers, which it keeps at the Internet Archive
  (`archive.org`). Neither needs an account or a key.

A library folder for Music is optional for now. An album can wait without
one.

## Switch the Music module on

1. Open **System**, then **General**, then **Modules**.
2. Switch **Music** on.

**Media** now has a **Music** section with the pages **All**, **Artists**,
**Wanted** and **History**, and **Add music**, **Format profiles** and
**Music settings** for administrators. The search box at the top of every
page gets a **Music** choice in **Search in**, and its results a **Music**
tab.

While the module is off, Axis asks MusicBrainz nothing, and the albums that
you added stay with their history until you switch it on again.

## Choose how albums are named

Choose the naming before Axis files any album, because a later change
applies only to what Axis files from then on.

1. Open **Media**, then **Music**, then **Music settings**.
2. In **How albums are named**, choose one of the four names. Each shows an
   example:

   | Name | Example |
   | --- | --- |
   | Artist/Album (Year)/NN - Title | `Bo Sample/Copperfen Nights (2019)/03 - Example Light.flac` |
   | Artist/Artist -Year- Album/NN - Title | `Bo Sample/Bo Sample -2019- Copperfen Nights/03 - Example Light.flac` |
   | Artist/Year - Album/NN - Title | `Bo Sample/2019 - Copperfen Nights/03 - Example Light.flac` |
   | Artist/Album/NN - Title | `Bo Sample/Copperfen Nights/03 - Example Light.flac` |

3. Select **Save the naming**.

Until you choose, Axis uses the first, and **All** reminds administrators
to choose. Axis never renames or moves a file that is already in a library
when you change the naming.

## Give MusicBrainz a contact

MusicBrainz asks every application that uses it to name a contact, so that
it can reach the person who runs it when something goes wrong. Its rules
are on its page
[Rate limiting](https://musicbrainz.org/doc/MusicBrainz_API/Rate_Limiting),
which **Music settings** links to.

1. Open **Music settings**.
2. In the **MusicBrainz** card, type an email address of yours, such as
   `music@example.org`, or the address of a web page of yours, such as
   `https://music.example.org`, in **Contact for MusicBrainz**.
3. Select **Save the contact**.

Without a contact, Axis names the Axis project's address, and the card
recommends that you set your own. Axis sends the contact to MusicBrainz and
to its Cover Art Archive, and to no one else: when the Cover Art Archive
sends Axis on to the Internet Archive for a cover, Axis names itself there
without the contact.

Axis asks MusicBrainz at most once a second for the whole installation, as
MusicBrainz's rules ask. A look-up that a person waits for goes before the
work that Axis does in the background. A person's look-up waits at most
four seconds for its turn, and then the page says that MusicBrainz didn't
answer. When MusicBrainz asks Axis to slow down, Axis waits as long as
MusicBrainz says before it asks again.

## Find and add an album

1. Open **Media**, then **Music**, then **Add music**.
2. In **Artist or album**, type the artist's name, the album's title, or
   both with a dash between them, such as `Bo Sample - Copperfen Nights`.
3. Select **Find**.

   The page lists the **Artists** of that name, each with the words that
   MusicBrainz uses to tell artists of one name apart, such as "folk singer
   from Example Bay". Below them, **Albums** shows each album with its type,
   its year and its artist.

4. Choose a **Format profile** and a **Library folder** for the album. Both
   apply to the album that you add from this page. When there is only one
   library folder for Music, it is chosen for you.
5. Select **Add** on the album's card.

The album's page opens at once and says "Added to Music." An album is the
album itself, whatever its edition: Axis stores every edition that
MusicBrainz lists, and you can choose one on the album's page.

Axis gets the album's releases from MusicBrainz after the page opens, in
the background, at most one request a second. Until they come, **Releases**
says "Getting its releases from MusicBrainz", and the page fills in by
itself when they come. You can also reload the page.

An album that Axis manages already shows its state on its card instead of
**Add**, and its card opens its page. Adding it again is refused, with a
link to its page.

## Find music from the search box

The search box at the top of every page finds artists and albums too, while
the Music module is on.

1. Type `Bo Sample` in the search box, and press Enter. To look for music
   only, choose **Music** in **Search in** first, or open the **Music** tab
   of the results.

   The **Music** section, or the **Music** tab, lists the **Artists** of
   that name, each with the words that tell artists of one name apart, and
   the **Albums** that Axis has stored whose title or artist matches, each
   with its type, its year and its artist.

2. Select an artist's name to open its page in Music, where you can add its
   albums, or an album to open its page.

MusicBrainz takes one request a second from the whole installation, so the
search box asks it little:

- When an administrator presses Enter, or chooses a tab or a kind, Axis
  asks MusicBrainz once, for the artists of that name. The albums are those
  that Axis has stored already. To look for an album by its title on
  MusicBrainz, select **Find "Bo Sample" on Add music** below the results.
- While you type, the results that appear after each pause ask MusicBrainz
  nothing: they show the artists and albums that Axis has stored, and an
  administrator sees "Press Enter to look for artists on MusicBrainz too."
- Someone who isn't an administrator sees what Axis has stored, and Axis
  asks MusicBrainz nothing for them.
- The **Music** results appear in **All** and in the **Music** tab only.
  Axis doesn't look for music while another tab is open.

When MusicBrainz doesn't answer, the results say "MusicBrainz did not
answer: ..." and show the artists that Axis has stored instead.

## Add an artist's albums

1. On **Add music**, select the artist's name.

   The artist's page lists the artist's albums from MusicBrainz, grouped by
   type: **Albums**, **EPs**, **Singles**, **Live**, **Compilations**,
   **Soundtracks**, **Remixes**, **Demos** and **Other**. The studio albums
   and the EPs are ticked. The others are listed and not ticked, each with
   why, such as "not ticked, as a single".

2. Tick the albums that you want, and untick the ones you don't.
3. Choose a **Format profile** and a **Library folder**.
4. Select **Add these albums**.

Axis adds only the albums that you left ticked, all at once, and gets their
releases afterwards in the background, as for one album: twelve albums take
about twelve seconds. It doesn't add a later album of the artist by itself:
to add one, open the artist's page again. An album that Axis manages
already shows its state, with a link to its page, and has no box to tick.
Only the artist's own albums can be added from its page.

The first time that an administrator opens an artist's page, Axis asks
MusicBrainz for the artist's albums. When someone who isn't an
administrator opens it, Axis shows what it has stored and asks MusicBrainz
nothing. The same holds for an album's page: only an administrator's visit
asks MusicBrainz, or queues the work that does.

When MusicBrainz didn't answer, the page says so and has a **Try again**
button. Axis doesn't ask again on each visit: it waits five minutes before
an administrator's visit asks again. **Try again** asks now.

**Artists** lists the artists that have albums in Axis, as MusicBrainz
credits the albums now. An artist whose last album you remove leaves the
list. When MusicBrainz credits an album to another artist, the list follows
it when Axis refreshes the album's details.

## Read an album's page

An album's page shows its cover, its title and its artist, and its state
with why. Its cards are:

- **About this album**: when it first came out, its type, the release that
  its songs are counted against, its switch, its format profile, its
  library folder, and who added it and how. Administrators also see its
  actions: **Album settings**, **Stop looking** or **Get this album**, and
  **Remove**.
- **Songs**: the songs of the release that they are counted against, disc
  by disc, with their lengths.
- **Releases**: every edition that MusicBrainz lists, with its date, its
  country, its media and its number of tracks.
- **Album settings**, for administrators: its format profile and its
  library folder.
- **History**: what Axis and people did with the album.

The page ends with "Details from MusicBrainz", which links to the album's
page at MusicBrainz, and "the cover from the Cover Art Archive" when it has
a cover.

An album's state is one of these in this version:

| State | What it means |
| --- | --- |
| **Wanted** | Axis is to get the album's songs. This version doesn't search for them yet. |
| **Not out yet** | The album comes out later. The page says when: Axis looks for it from then. |
| **Not wanted** | Its switch is off: Axis doesn't look for it. |
| **Needs attention** | MusicBrainz no longer lists the release that you chose for it, or lists it under another album now. Choose another, or use the reference release. |

The states **Searching**, **Downloading**, **To import**, **Waiting for
you**, **Partly in library** and **In library** come with the version that
downloads music.

## Choose the release whose songs count

An album often has several releases: the first pressing, a deluxe edition
with more songs, a version on another medium. Axis counts the album's songs
against one of them, the reference release: the earliest official release
with the fewest tracks. **Releases** marks it **Reference**.

To count against another:

1. On the album's page, find the release in **Releases**.
2. Select **Choose** on its row.

**Releases** marks it **Chosen**, and **Songs** lists its songs. When Axis
imports music, only files that match the chosen release are taken for the
album. To go back to the reference release, select **Use the reference
release**.

When MusicBrainz no longer lists the release that you chose, it's marked
**No longer listed**, and the album needs attention. When MusicBrainz moves
that release to another album, the album needs attention too, and its songs
are counted against the reference release until you choose. Choose another,
or use the reference release. A release of another album can't be chosen.

## Stop looking for an album

Each album has one switch. An album that you add starts with it on.

- To stop looking for it, select **Stop looking** on its page. Its state
  becomes **Not wanted**, and it leaves **Wanted**.
- To look for it again, select **Get this album**.

Both are recorded in its **History** with your name.

## Change or remove an album

To change its format profile or its library folder, select **Album
settings** on its page, change them, and select **Save**.

To remove it:

1. On its page, select **Remove**.
2. Read what removing does, then select **Remove**.

Axis stops looking after the album. In this version an album has no files
in a library, so nothing is deleted. Its details stay known, and
**History** keeps its name. You can add it again later.

## Format profiles

**Format profiles** lists what an album may be fetched as. Axis comes with
two:

- **Lossless**: FLAC, FLAC 24-bit, ALAC and ALAC 24-bit preferred, and
  MP3 320 or MP3 V0 accepted after a wait of 7 days. New albums take it.
- **MP3 for players**: MP3 320, MP3 V0 and MP3 V2, all preferred.

Each format of a profile has a place. A preferred format is taken as soon
as a search finds it. A format that the profile accepts but doesn't prefer
is taken only after the album has been searched for the profile's wait
without a preferred one. 16-bit comes before 24-bit, which is larger for
little gain. Axis never replaces a file that it has with a better release
by itself, so the wait is the one chance that a better format gets.

Each profile also says what its files are **Kept as**. In this version
both built-in profiles keep what is fetched. Converting at import, such as
a lossless release kept as MP3 V0, comes in a later version.

### Change a profile's wait and words

You can change two things of each profile: the wait, and the words that it
never accepts in a release's name. Which formats a profile takes, and in
what order, stay as they are.

1. Open **Media**, then **Music**, then **Format profiles**.
2. In the profile's card, set **Wait before one not preferred (days)**, from
   0 to 365. A profile whose formats are all preferred has no wait to set.
3. In **Words never accepted**, type one word or phrase on each line, such
   as `karaoke`. A release whose name holds one as a word of its own, in any
   case and whatever separates its words, is never taken. A profile can
   have up to 50, of up to 50 characters each.
4. Select **Save the profile**.

The next search of each album decides by the new rules. A release already
chosen stays chosen.

To give new albums the other profile, open **Music settings**, choose it in
**New albums**, and select **Save the profile**.

## The checklist on the dashboard

While the Music module is on and no library folder for Music exists, the
dashboard card **Still needed before Axis can download** has the item **A
library folder for Music**, which links to **Storage**. To add one, open
**Media management**, then **Storage**, open a disk, and add a library
folder whose **What it holds** is **Music**
([Add disks and library folders](02-add-disks-and-library-folders.md)).

## When Axis can't read MusicBrainz's answers

Axis reads each of MusicBrainz's answers strictly. An entry of another
shape, such as an album without an id, is left out, and Axis uses the rest
of the answer. When an answer as a whole has another shape, Axis keeps
what it stored before and shows that.

One such answer among good ones is no notice. After three answers in a row
that Axis can't read, **Needs attention** lists "MusicBrainz's answers
cannot be read" with the reason, and links to **Music settings**, whose
**MusicBrainz** card says it too. The next answer that Axis can read ends
it.

## What Axis doesn't do for music yet

- Search indexers for albums, download them, or import their files.
- Find an album by its title on MusicBrainz from the search box at the
  top of the page: the search box asks MusicBrainz for artists, and shows
  the albums that Axis has stored. Use **Add music** for the rest.
- Follow an artist, so that Axis adds its new albums.
- Change which formats a format profile takes, or make a new profile.
- Convert a lossless release to MP3 or Opus at import.
- Show a cover for a release that has none at the Cover Art Archive.
- Take a request for an album, in Axis's own pages or in the request
  portal.

## Troubleshooting

| What you see | Why | What to do |
| --- | --- | --- |
| **Music** is missing from **Media** | The Music module is off. | Switch it on under **System**, then **General**, then **Modules**. |
| The search box shows no album that you know exists | The search box shows only the albums that Axis has stored, and asks MusicBrainz for artists alone. | Select **Find "..." on Add music** below the results, or open the artist's page. |
| "Press Enter to look for artists on MusicBrainz too." | The results were the ones that appear as you type, which ask MusicBrainz nothing. | Press Enter. |
| "MusicBrainz did not answer: ..." | MusicBrainz didn't answer within its turn, asked Axis to slow down, or answered with an error. The reason says which. | Select **Try again** in a minute. Axis asks again by itself on an administrator's visit after five minutes. |
| "Getting its releases from MusicBrainz" on an album's page | Axis is getting the album's releases in the background. | Wait: the page fills in by itself. With many albums added at once, each takes about a second. |
| "MusicBrainz did not answer when Axis asked for its releases: ..." | MusicBrainz didn't answer the three times that Axis asked. | Select **Try again**. |
| "No provider of music details is set up, so nothing can be found." | The module was switched off while the page was open. | Switch it on, and open **Add music** again. |
| "Axis manages that album already." | The album is in Music. | Follow **Open the album**. |
| "MusicBrainz's list was not read to its end" on an artist's page | MusicBrainz didn't answer for a later page of the list, or the artist has more albums than Axis keeps of one list. | Open the page again later. |
| "Its songs are listed once MusicBrainz lists a release of it." | Axis has no release of the album yet. | When **Releases** says that its releases have not been asked of MusicBrainz yet, open the album's page as an administrator. When MusicBrainz lists none, Axis asks again when it refreshes the album's details. |
| A cover is missing | The album has no cover at the Cover Art Archive, or Axis couldn't fetch it yet. | Open the page again later. |
| "Busy" | Axis is answering many pages at once, or is stopping. | Try again in a few seconds. |
| "Not saved: the wait is a whole number of days from 0 to 365." | The wait typed on **Format profiles** is not a number of days, or is more than 365. | Type a whole number from 0 to 365, and select **Save the profile** again. |
| "Not saved: there are more than 50 words." | A profile can refuse up to 50 words. | Remove some lines, and save again. |

## Verified

- Switching the module on and off, the naming choices, the contact, adding
  an album from a search and from an artist's list, adding it twice,
  choosing a release, the switch, an album that isn't out yet, removing an
  album, the pages as an administrator and as someone who isn't one, the
  checklist item, and the notice of answers that can't be read are covered
  by the test suite on 2026-12-24 (`tests/test-web-music.c`), against a
  stand-in MusicBrainz that answers with made-up artists and albums.
- Getting the releases in the background, the part of the page that fills
  in, **Try again** and the five-minute wait, a chosen release that moves
  to another album, the **Artists** list after a removal and a new credit,
  an artist's page adding only its own albums, and the refused posts are
  covered by the same tests on 2026-12-25.
- The search box's **Music** results are covered by the same tests on
  2026-12-25: two artists of one name, the one request to MusicBrainz for
  an administrator's search that was sent, none while typing or for
  someone who isn't an administrator, the stored albums, MusicBrainz not
  answering, and the module off.
- Changing a format profile's wait and words, and the refusals, are covered
  by the same tests on 2026-12-25 (`/web/music/profiles-change`). How a
  profile decides on one release (its formats' order, the wait, a release
  that names no format, the words it refuses and the size checks) is
  covered by `tests/test-music-unit.c`, and how Axis reads a music
  release's name by `tests/test-release.c` and a fuzz target. No search
  uses them yet.
- How Axis reads MusicBrainz's answers, its pace, and the covers are covered
  by `tests/test-meta-musicbrainz.c` against the same kind of stand-in.
- Barely run against the real MusicBrainz, and not against the Cover Art
  Archive: two scripted sessions against MusicBrainz, on 2026-12-24 and
  2026-12-25, stopped early because MusicBrainz was busy and answered 503.
  The second got one answer, to a search of artists, and Axis read every
  artist in it. What Axis takes as given about MusicBrainz is listed in
  `src/meta/axis-meta-musicbrainz-assumed.h`.
- Not tried in a browser.
