# Add a series and follow its episodes

This page shows you how to add a TV series, choose which episodes Axis
looks for, see how season packs work, and read the calendar. The example
series is "Harbour Lights". Allow about 15 minutes.

For a series that is already on your disks, see
[Recognize the movies and series already on your disks](06-identify-movies-and-series-on-disk.md).

## Before you begin

You need what the movie page needs: a TMDb token, a working indexer and
download client with a path mapping, and **Read-only storage** switched
off. You also need a **TV** library folder on an online disk
([Find and download a movie](04-find-and-download-a-movie.md)).

## Steps

1. Type `Harbour Lights` in the search box at the top of any page. Pick
   **TV** in **Search in**, or open the **TV** tab of the results. A search
   of **TV** doesn't wait for the other kinds. See [Read the search
   results](04-find-and-download-a-movie.md#read-the-search-results). To see
   only the series you have episodes of, select **In your library only**.
2. Open the right result. Its title page lists **Seasons and air dates**.
3. In the add form, read: "Not among your series. Add it with what to
   monitor, and Axis looks for each episode once it has aired and until it
   is found." Choose:

   - **Quality profile** and **Destination** (a **TV** root).
   - **What to monitor**: **Every episode**, **Future episodes only**, **The
     latest season**, **The first season** or **Nothing yet**. The setting
     **What to monitor in a new series** (**TV** card in **Settings**) sets
     the default.
   - **Specials too**: tick it to include season 0.
   - **Search now**: search as soon as you add the series.
   - **Seasons and numbering**: whose seasons and episode numbers the
     series follows, TMDb's or TheTVDB's aired order. The form shows the
     default and, when Axis has a TheTVDB key that works, offers the other
     one for this series. See
     [TMDb's or TheTVDB's numbering](#tmdbs-or-thetvdbs-numbering).
   - **Anime**: tick it for an anime series. Axis never ticks it for you.
     See [Anime series](#anime-series).

4. Select **Add to TV**. Open **Media**, then **TV**, then **All**, and
   open the series.

   ![The page of the series Harbour Lights: season 3 with episodes In library, Downloading, Wanted and Not aired, and seasons 2 and 1 folded](images/07-series.png)

To add several series from the search results or a **Discover** page,
choose in the bar above the list where they go: **New series go to** a
**TV** folder, **with** a quality profile, **monitoring** which episodes.
Then select **Add to TV** on each card. The choice is kept for your account,
and a series' own **Add with options** still choose for that series alone. The page
comes back to the card you used, with a notice that names the series.

To find more series from one you like, open the series. Both of its pages,
**Series overview** and the series' page in **TV**, have a **More like this**
card: up to 12 series that TMDb recommends for it. A series you already have
shows its state. On the others, **Add to TV** adds the series in one step and
comes back to the card. The first time you open the card, Axis asks TMDb and
the series appear a moment later; Axis keeps them for a week. If TMDb
recommends nothing, the card says so. A series that Axis has no TMDb ID for
has no card.

### TMDb's or TheTVDB's numbering

A series follows one numbering: TMDb's, or TheTVDB's aired order. The
numbering decides which episodes exist, which are wanted, what Axis searches
for, how it reads release names and how it names files. Release names follow
TheTVDB's aired order more often, so for a series whose seasons TMDb splits
differently, TheTVDB's order finds more releases.

To have new series follow TheTVDB's aired order:

1. Get a TheTVDB API key from your own TheTVDB account. Set it in
   **Settings**, **Movie and TV details**, or give it to the container with
   `AXIS_TVDB_KEY_FILE`
   ([Provider keys](../deploy/README.md#provider-keys)).
2. On **Movie and TV details**, select **Test TheTVDB key**, and check that
   TheTVDB accepted it.
3. In **Settings**, on the **TV** card, set **Seasons and numbering of a new
   series** to **TheTVDB's aired order**.

From then on the add form shows "TheTVDB's aired order (the default for new
series)", and offers "TMDb's, for this series only". With the default set to
TMDb, the form offers TheTVDB's aired order for one series in the same way.
The series' history says "Numbered as TheTVDB's aired order numbers it."

The setting changes only series that you add later. A series that you added
before keeps its numbering, and a series that you manage where its files are
keeps the numbering that its files were read under, even when you choose
TheTVDB's aired order on the add form: Axis then does not add it, and says to
add it with TMDb's numbering first. To change the numbering of one series,
use **Change the episode numbering** on its page, which shows how each file
would map before anything changes.

When a series is to follow TheTVDB's aired order, Axis gets TheTVDB's whole
order before it adds the series. A long series has several pages, so Axis
waits up to 30 seconds for them. If TheTVDB cannot give the series' episodes
in that time, Axis does not add the series and does not switch to TMDb by
itself. The page says "Not added", says why (for example, TheTVDB did not
answer within 30 seconds, TMDb's record of the series could not be read just
now, TMDb names no TheTVDB series for it, or TheTVDB lists no episode of it),
and offers two buttons:

- **Try adding it again** adds the series with the same choices. Axis keeps
  fetching TheTVDB's order after the page answers, so a second try a minute
  later usually works.
- **Add it with TMDb's numbering** adds the series under TMDb's numbering.
  Choose this only if TheTVDB does not list the series.

An approved request for such a series is not added either. The **Requests**
page shows the reason and the same two buttons beside the request, and
**Needs attention** counts it until it is added.

If the default says TheTVDB but Axis has no TheTVDB key that TheTVDB
accepts, new series follow TMDb, the add form says so, and **Needs
attention** shows a notice until you set a key or change the setting.

## What the screen shows

A series has two pages. **Series overview** shows TMDb's details and the
**Seasons and air dates** card. The series' page in **TV** shows its episodes
and downloads. Each page links to the other: on **Series overview**, select
**Open in your library**, or **Open in TV** when you have no episode of the
series yet. A series that Axis does not manage, but whose episodes are on
disk, also has a page in **TV**.

In the search results, the card of such a series opens its page in **TV**, and
**Back to the search results** there takes you back to the card.

The top of the series' page in **TV** says "Quality profile:" and the profile's name.
**Series settings**, the first button under it, leads to the **Settings for
this series** card. That card holds **Quality profile** and **Destination**, which
you change there and keep with **Save quality profile and destination**, and shows **What to monitor**, **New
seasons** ("Monitored when announced" or "Not monitored until chosen"),
**Details last updated** (when Axis last read the provider) and **Next
episode**. Its controls are in one row: **Search for every wanted episode**
searches for everything wanted; **Update details now** asks the provider for new
episodes right away (Axis does this on a schedule anyway: each series about
every six hours, however many series you have); **Remove this
series**, last and apart from the others, opens the page that removes the
series, with or without its files (see
[Remove a series, or delete the files of a season](#remove-a-series-or-delete-the-files-of-a-season)).
The same page opens from **Remove**, the last button under the series' name,
and from **Remove** on the **Series overview** page.

Under the series' name, a mark and a sentence say how the series stands.
The mark is the worst state of its episodes. A series reads **Not
monitored** only when nothing of it is monitored: no season, no episode, and
new seasons are not monitored either. Specials that you do not monitor, or a
season that you left out, do not make the series read **Not monitored**.
When every monitored episode that has aired is in the library, the series
reads **In library**, and the sentence says whether new seasons and episodes
are monitored as they are announced.

The **Monitoring** card, under the series' name, says what Axis monitors in
words, for example "12 of 13 seasons monitored; the specials are not
monitored; new seasons are monitored when they are announced." To change
the monitoring of the whole series without opening each season:

1. Under **Seasons**, select what to do with the seasons:
   - **Leave the seasons as they are** changes no season.
   - **Monitor every season** monitors every season and its episodes. The
     specials stay as they are unless you select **With every season,
     monitor the specials too**.
   - **Monitor the latest season only** monitors the latest season and stops
     monitoring every other season and the specials.
   - **Stop monitoring every season** stops monitoring every season and the
     specials.
1. Select or clear **Monitor new seasons and episodes as they are
   announced**. When it is selected, a season that the provider announces
   later is monitored from the day it is listed, so Axis searches for its
   episodes as they air. When it is cleared, a new season waits until you
   monitor it. A new episode of a season that Axis already knows is
   monitored as its season is, either way.
1. Select **Save monitoring of the whole series**.

The change affects only what Axis searches for. Axis does not delete, move
or unlink a file: an episode that has a file keeps it, whether you monitor
it or not. Axis searches for nothing at once. The next automatic search
takes the episodes that are wanted now. To search right away, select
**Search for every wanted episode**. The series' history records the change
with your user name.

A series that you migrated from Sonarr shows **As in Sonarr** under **What
to monitor** until you select something other than **Leave the seasons as
they are**. After that, it shows what you selected.

When you change the quality profile, Axis searches again at once for every
wanted episode the series monitors, with the new profile: a whole season
where enough of it is wanted or missing (see [Season packs](#season-packs)
and [Fill a season that is partly on disk](#fill-a-season-that-is-partly-on-disk)),
else each episode. A change of destination
alone searches for nothing.

Axis treats the series' searches that are queued or running when you
change the profile this way:

- Axis withdraws the searches it queued itself with the old profile and
  plans the series again with the new one. For example, when the old
  profile refused a season pack and Axis queued the season's episodes one by
  one, Axis searches the whole season again first, with the new profile.
- A search that you asked for yourself, such as **Search for S01E02**, stays
  in the queue and runs with the new profile. When your own search of a
  season or of the series found no pack and queued its episodes one by one,
  Axis withdraws those episode searches and queues your search again, under
  your name.
- A search that is already running finishes with the old profile. If the
  old profile accepted nothing that it found, it searches again at once with
  the new profile. A search does this only once, also when its job runs
  again after a failure. If you change the profile again after that, it
  does not search again, and the series' history says so. It then queues
  no episode searches: its episodes are due at once, and the next automatic
  search looks for them with the newest profile, a whole season at a time
  where enough of it is wanted.

If you migrated the series from Sonarr and Axis does not search for it yet,
Axis queues none of its own searches when you change the profile. Only the
searches that you or another administrator asked for are kept or queued
again, and they run with the new profile. If your running search of a
season does not search again after a change, it queues the season's
episodes one by one with the new profile, because nothing else searches the
series.

If the series' destination is offline when you change the profile, Axis
queues no search, because it would fail. Axis withdraws the searches that
it queued, and the episode searches that your own search of a season or of
the series queued, and does not queue your search again. The next automatic
search after the destination is back online searches for the series' wanted
episodes with the new profile. If you migrated the series from Sonarr and
Axis does not search for it yet, nothing searches for it by itself: the
notice and the series' history tell you to search again once the
destination is back.

The notice after **Save** names the new profile and says whether Axis
queued searches, found searches for the series already queued or running,
or queued none and why. The series' history counts the searches that Axis
queued, withdrew, or found waiting.

Each season, in the **Episodes by season** card, lists its episodes with
**Episode**, **Title**, **Air date**, **State** and **Quality**. The states
are **Not aired**, **Wanted**, **Searching**, **Downloading**, **To import**,
**In library**, **Upgrade wanted**, **Needs attention** and **Not
monitored**. For one episode, select **Search for** the episode, **Monitor**
it or **Stop monitoring** it, each named with the episode, for example
**Search for S01E02**. Select **Search for this season** to search for the
whole season, and **Releases found for season 3** (or the season's number) to
read what Axis found. After a search that found nothing, an episode's
button reads **Search again now**, and its line says when Axis searches
again by itself.

The page opens with the latest season unfolded and the other seasons
folded; the specials come last. A folded season's heading still says
whether the season is monitored and how many of its episodes are in the
library and wanted. Axis reads a season's episodes only when you unfold it,
so a series with many seasons opens quickly: the episodes appear a moment
after you select the season's heading. To open the page at another season,
add `?season=` and the season's number to the page's address, for example
`/series/12?season=1`; `?season=0` opens the specials. A link to one
episode, with `?episode=` and the episode's number in Axis, opens the season
that holds it. In a browser that does not run scripts, a folded season
shows a link, **Show the episodes of season 3** (**Show the specials** for
the specials), that opens the page with that season unfolded.

Your browser's find (Ctrl+F) searches only the seasons that are unfolded
or that you unfolded since the page opened, because the page does not
hold the episodes of a folded season. To find an episode by its title in
another season, unfold that season first.

### Anime series

Anime releases are often numbered 1, 2, 3 and on across seasons (an absolute
number), while Axis and media servers number episodes by season, for example
S06E12. To tell Axis that a series is anime, tick **Anime: its releases are
often numbered 1, 2, 3 and on across seasons**. The box is on the add form,
on the **Manage this series** form of a series on disk, and on the
**Settings for this series** card, where you keep it with **Save the kind of
series**. Only an administrator can change it.

Axis never marks a series as anime by itself. When the series' details say
that it is animation whose original language is Japanese, the add form says
"The details say this is animation from Japan." beside the box. The box
stays clear until you tick it. One-step **Add to TV** on a card adds a
standard series. To add an anime series, use **Add with options**. A series
you added with one step has no box on the card, but the **Settings for this
series** card on its page has it.

What the mark does today:

- **Numbering of a series that you add.** If Axis has a TheTVDB key and
  TheTVDB lists the series, the series follows TheTVDB's aired order from the
  start. That order carries absolute numbers. Otherwise the series follows
  the numbering of any new series, which has none. A numbering that you
  choose in **Seasons and numbering** wins over this. A series that you
  manage where its files are keeps the numbering that its files were read
  under.
- **The Anime numbering card.** The series' page in **TV** shows
  this card for an anime series. The card says which state the series'
  absolute numbers are in.
- **The Absolute column.** Each episode's row shows the absolute number that
  TheTVDB gives the episode. The cell is empty when TheTVDB gives none.
- **Names numbered absolutely are matched.** See
  [Releases and files named by absolute number](#releases-and-files-named-by-absolute-number).
- **Searches ask in more ways.** See
  [How Axis searches for an anime series](#how-axis-searches-for-an-anime-series).

Marking or unmarking a series changes no file, no link and no numbering.
The series' history records it.

| State on the card | What it means |
| --- | --- |
| "Absolute numbers come from TheTVDB's aired order, and this series is numbered as TMDb numbers it, which has none." | The series does not follow TheTVDB's aired order. With a TheTVDB key, select **Change the episode numbering**. Without one, set a TheTVDB key on the **Movie and TV details** page first. |
| "TheTVDB gives no absolute numbers for this series." | The series follows TheTVDB's aired order, and TheTVDB numbers none of its episodes. |
| "TheTVDB gives absolute numbers for N of M episodes." | Each number is on one episode, and the numbers rise with season and episode. The card also says whether the numbers equal a plain count of the episodes, or from which episode they differ. A difference is not an error: it is the place to look. |
| "TheTVDB gives two episodes of this series the same absolute number", or "are not in order" | Axis does not use the series' absolute numbers until TheTVDB's data is corrected. The card names the episodes. |

Axis takes absolute numbers from TheTVDB alone. Axis does not count
episodes to make a number, and does not take a number from a file's name, a
release or Sonarr. A special never counts. You cannot edit an absolute
number in Axis. Correct a wrong number at TheTVDB.

#### Releases and files named by absolute number

When a series is marked as anime and the card says that TheTVDB gives
absolute numbers for its episodes, Axis matches a name that states an
absolute number to the one aired episode that TheTVDB gives that number. Axis
looks the number up. It never counts episodes or works a season out from the
number. For a series that is not marked as anime, nothing changes: such a
name is ruled out, as before.

Axis reads these forms for an anime series:

| Name | What Axis reads |
| --- | --- |
| `[Group] Title - 137 [1080p]`, `Title.E137.1080p`, `Title - Episode 137` | Absolute number 137. |
| `[Group] Title 137 [1080p]`, `Title.137.1080p.WEB` | Absolute number 137, because the name begins with the series' title or one of its other names, exactly, and one number follows. Axis lists such a release and no search grabs it. See [A bare number after the title](#a-bare-number-after-the-title). |
| `Title - 12v2` | Absolute number 12. The `v2` is a revision, ranked as a PROPER is. |
| `Title - 137 [A1B2C3D4]` | Absolute number 137. The checksum in brackets is ignored. |
| `Title S06E12` | Season 6, episode 12, as for any series. |
| `Title - S06E12 - 137` | Season 6, episode 12, when 137 is that same episode. |
| `Title (01-24)`, `Title - 01-24`, `Title 001-024` | A whole season, when the range is exactly every episode of one or more seasons. |
| `Title - 01-12`, `Title (13-28)`, when the range is not whole seasons | A batch: exactly the episodes that have those numbers, in one season or in several. Only a search takes a batch. See [Batches](#batches). |

Axis does not read these, and each says why on the manual search page and
on the import's page:

| Name | Reason |
| --- | --- |
| `Title S2 - 05`, `Title S2 05`, `Title 2nd Season 05` | A season with a bare number. A group's season is often not TheTVDB's season. |
| `Title - 05 [2nd Season]`, `Title - 01-12 Second Season`, `Title - 01-12 [Season 1+2]`, `Title - 01-12 (Part 2)`, `Title - 05 Cour 2`, `Title - 01-12 [S2]` | A season or a part of the series stands after the number. The number can count from that part's first episode. |
| `Title - 01-13 OST`, `Title - 01-13 [Manga]`, `Title - 05 Trailer`, `Title - 05 Sample`, `Title - 05 Recap` | A word after the number says that the release is not an episode: a soundtrack, a book, a trailer, a sample or a recap. |
| `Title - 01-12v2`, `Title.E01-E12`, `Title.E01-12`, `Title - 01-12, 14` | A range in a form that Axis does not read whole. Axis does not take it for its first episode alone. |
| `Title 2nd Season - 05`, `Title II - 05`, `Zoku Title - 05`, when the series' other names include `Title 2nd Season`, `Title II` or `Zoku Title` | The number stands under the name of a part of the series, a season or a sequel. It counts that part's episodes, so it is not the series' absolute number. |
| `Title - 05 - 06`, `Title - 05 & 06`, `Title - 05 [06]`, `Title 10 [05]` | Two numbers follow the title. Axis cannot tell which one is the episode. |
| `Title - 3 - 05`, when the series' other names include `Title 3` | The name can be read two ways. |
| `Title 02 Complete`, `Title - 03 BD`, `Title 02 Batch`, `Title 02 Vol 3`, `Title - 02 Movie`, `Title - 05 of 12` | The word after the number says that the number is not one episode. |
| `Title 05 (2011)`, when the series is of 2023 | The year in the name is not the series' year. A year one off is accepted. |
| `Title 02`, when the lookup of the series' name also returns a title named `Title 2` | The number can be part of the other title's name. |
| `Title S01E137`, when season 1 has no episode 137 | No such episode. Axis does not read it as absolute number 137. |
| `Title - S06E12 - 138`, when 138 is another episode | The two numberings name different episodes. |
| `Title - 300`, when no episode has that number | No episode has the number. Axis does not pick the nearest one. |
| `Title - 140`, when that episode has not aired | The episode has not aired. |
| `Title 101`, when the series also has season 1, episode 1 | The number can be absolute number 101 or S01E01. `Title - 101` and `Title S01E01` are read. |
| `Title 2 - 05`, when the series is named `Title` | Two numbers follow the title. The release can belong to another series. |
| `Title 2`, `Title 2023`, `Title - 12.5`, `Title - 00` | A single digit with no hyphen, a year, half an episode, and zero are not episode numbers. |
| `Title - 01-12.mkv`, as the name of one file | A file that states a range of part of a season. Axis places a file on the episodes its name states, and does not place one file on a batch. Assign it by hand. |
| `Title - OVA 2`, `Title - NCOP 01`, `Title - Movie` | A special, an extra or a film named by a word. Assign it by hand. |

Where the match applies:

- **Manual search.** A release that maps to an episode is listed with what
  it holds and the number it came from, for example "it holds S06E12
  (absolute 137 is S06E12 by TheTVDB)". You can grab it as any release.
- **Scheduled searches and Search now.** Axis asks indexers by season and
  episode and also by the absolute number, and matches what comes back by
  the same rules. A search can grab a release that is named by absolute
  number, unless the rules below leave that release to you. See
  [How Axis searches for an anime series](#how-axis-searches-for-an-anime-series).
- **Imports.** Axis places a file that is named by absolute number on the
  episode that has the number, but only when the download was grabbed for
  that episode. When one file of a download is numbered absolutely and Axis
  cannot place it, Axis places none of the download's files that it read by
  an absolute number. Select **Assign by hand** on the import's page to say
  which episodes the files hold.
- **Place by its name.** If TheTVDB later moves a number to another episode,
  the page lists a file whose name states that number. Axis never moves the
  file's link by itself.

##### A bare number after the title

In `[Group] Title 137 [1080p]`, nothing marks 137 as an episode: no hyphen
and no `E` stands before it. The name of another title can look the same,
for example a sequel named `Title 2` that a group writes as `Title 02`, or a
film named `Title 13`. Axis reads such a name for an anime series, shows
what it holds, and leaves the decision to you:

- No search grabs the release, not a scheduled search and not **Search
  now**. The release's reason says "no search takes it".
- To take it, open the manual search and select **Grab this one**.
- A file with such a name inside a download is imported as before, when the
  download was grabbed for that episode.

`[Group] Title - 137 [1080p]` and `Title.E137.1080p` state the number
themselves. A search grabs those when the name is the series' title or
original title.

##### A low number under another name

A release often uses one of the series' other names, for example its
romanised name. A later season can have a name of its own among those other
names, and Axis cannot tell the two kinds of name apart. Under a name that
is not the series' title or original title, a low number can therefore be
the count within a later season.

- When the series has one season, a search grabs the release.
- When the number is higher than the number of episodes in every season
  after the first, a search grabs the release.
- Otherwise no search grabs it. The release's reason says so. To take it,
  open the manual search and select **Grab this one**.

For a series with three seasons of 12 episodes, a search does not grab
`Other Name - 05`, and does grab `Other Name - 17`.

Asking indexers by the romanised name does not change this rule. A search
finds `Other Name - 05` and lists it, and you grab it.

##### How Axis searches for an anime series

Anime releases are usually named by an absolute number and filed in an
anime category. Indexers have no field for an absolute number, so Axis asks
for it as words. For a series that is marked as anime, each search makes
these requests of every indexer:

| Search | What Axis asks |
| --- | --- |
| An episode that has an absolute number, when the series' numbers can be used | The request of any series: the identifier with season and episode, or the words `Title S06E12`. Then the words `Title 137`. Then the same words with one more name of the series, `Other Name 137`, when the series' details give a romanised name. |
| An episode, when the series' numbers cannot be used or the episode has none | The request of any series alone. |
| A season | The request of any series for the season. Then the series' title alone, which is how Axis finds a batch. |
| The whole series | The series' title alone, as for any series. |

- **The number is padded.** Axis writes the number with two digits, or with
  three digits when the series has an absolute number of 100 or more: `Title
  05`, or `Title 005`.
- **The other name.** Axis asks by one more name at most. That name is the
  series' original title when the original title is in Latin letters and is
  not the title again. Otherwise, it is the first other name, in
  alphabetical order, that the details mark as Japanese and that is in
  Latin letters. Axis does not ask by a name that holds the title with more
  words, such as `Title 2nd Season`. When the details give no such name,
  Axis asks by the title alone. A release under any other name of the
  series is still matched when an indexer returns it.
- **The category.** Every request for an anime series asks in the anime
  category (5070) as well as in the indexer's TV categories. A request for
  a series that is not marked as anime is exactly what it was.
- **The cost.** An episode search makes up to two more requests of each
  indexer than the search of a standard series makes. A season search
  makes one more. Each request counts against
  the indexer's own request limits, and Axis passes over an indexer that is
  paused or near its daily allowance, as for any search. Axis keeps each
  answer for a short time and reuses it, so searching several seasons asks
  for the series' title once.
- **An indexer that takes no words.** An indexer that is searched by
  identifier only is not asked for the words. The search's record says so.
- **The search's record.** The series' history and the releases page name
  the requests, for example: "Asked by season 6 episode 12, in TV and
  Anime: ... Asked by the words "Title 137", in TV and Anime: ...". When
  Axis does not ask by absolute number, the record says why.

Asking in more ways finds more releases. It does not change which releases
Axis takes: every rule in
[Releases and files named by absolute number](#releases-and-files-named-by-absolute-number)
applies to what comes back.

##### Batches

A batch is a release that holds a run of episodes by absolute number, for
example `[Group] Title - 01-12 [1080p]` or `[Group] Title - 13-28 [BD]`.

- **What a batch holds.** Axis looks up every number in the range. The
  batch holds exactly those episodes, in one season or across several. If
  one number is on no episode, or on an episode that has not aired, Axis
  rules the whole batch out and names the number. A range that is exactly
  every episode of one or more seasons is a season pack, as before.
- **When a search takes it.** A search takes a batch only when every
  monitored episode that it holds is wanted, none is being downloaded, and
  none has a file that is kept by hand. This is the rule for season packs.
  An episode search takes a batch that holds the episode. A season search
  takes a batch that holds a wanted episode of that season. A search of the
  whole series can take any batch.
- **What stays yours.** A batch that is named with the range right after
  the title and no hyphen, such as `Title 01-12`, is listed and no search
  grabs it. Neither does a search grab a batch under a name that is not the
  series' title or original title when its first number is low. See
  [A bare number after the title](#a-bare-number-after-the-title) and
  [A low number under another name](#a-low-number-under-another-name). To
  take one, open the manual search and select **Grab this one**.
- **The import.** Axis places each file of a batch by its own name, on the
  episode that the name states, in that episode's season folder. Axis
  places a file only on an episode that the batch was grabbed for. This
  holds for a file that is named by absolute number and for a file that is
  named by season and episode, and it holds for any release that Axis
  grabbed by an absolute number, not only for a batch.
- **Whole or not at all.** Axis places none of the download's files, and
  the import waits for you, in these cases:
  - One file's name states an episode that the download was not grabbed
    for, or a number that is on no episode.
  - The files' names do not account for every episode that the download
    was grabbed for, and one file, such as `05.mkv`, does not say which
    episode it is. That file can be the missing episode.

  Each file's reason is on the import's page. Select **Assign by hand** to
  say which episodes the files hold. The episodes stay with that download
  until you do, so Axis does not grab them again.
- **A batch that lacks a file.** If every file is placed and one episode
  that the batch was grabbed for got no file, the import ends as imported.
  The series' history names the episode. Axis searches for that episode
  again, and no search grabs the same release again for it. To take that
  release again all the same, open the manual search and select **Grab
  this one**.
- **Upgrades.** A file from a batch is an ordinary import. Axis can replace
  it with a better release later, as for any file.

Each time Axis uses an absolute number, the series' history names both
numbers and the day, for example "Read by its absolute number: 137 is
S06E12 by TheTVDB (TheTVDB's numbering as of 2026-11-21)."

To take a release that Axis rules out, see
[Grab a release that Axis cannot match by its name](#grab-a-release-that-axis-cannot-match-by-its-name).

For an anime series that you migrate from Sonarr while Axis has a TheTVDB
key, the card also shows how Sonarr's absolute numbers compare with
TheTVDB's. See
[Anime series](16-migrate-from-radarr-and-sonarr.md#anime-series).

### See what Axis is doing

The series, each season and each episode have a line that says what is
happening to them now:

- A search that is running or waiting for its turn, since when, and how
  many other searches are ahead of it. When only a search of the season
  or of the whole series is in hand, an episode's line says so. That search
  looks for whole-season packs only, so you can still search for the
  episode itself.
- An episode's download at its download client: how far it is, as a percentage and
  in gigabytes.
- For fifteen minutes after a search ends, what it found: for example "found
  6 releases and sent one to a download client", "found nothing", or "did
  not finish" and why.

The lines change by themselves while the page is open: the series' line,
and the lines of the seasons that are unfolded, or that you unfolded, and
of their episodes. A folded season's line waits until you unfold it. When
you reload the page, the lines show the state at that moment.

A search button that would only repeat a search in hand cannot be
selected. It reads **Searching** or **Waiting for its turn** while that same
search is in hand. It reads **Searched a moment ago** for a minute after that
same search ended, and becomes a button again by itself when the minute is
over. If you select a search while it is in hand anyway, for example from
another tab, Axis searches for nothing more and the notice says where the
search stands. If the scheduler had queued that search behind others, your
click moves it ahead of them. This keeps clicking from using up an
indexer's allowance.

After you select a search, **Monitor**, **Stop monitoring** or a **Save** button, the page
comes back to the episode, season or card you used, with that season
unfolded, and the notice is shown there instead of at the top of the page.

The **Activity** tab lists everything Axis is doing now, in plain words,
and what ended in the last hour. The header shows how many things are
running and what kind they are, and links to it.

### Episodes with no air date

Axis searches for an episode by itself only once its air date has passed.
When TMDb gives an episode no air date, it waits, and its line says
so. To look for it anyway:

1. Select **Search anyway** on its row.
2. To search for all such episodes of a season at once, select **Search all
   N with no air date** above the season's episodes. Axis queues one search
   for each.

### Put right an episode that needs attention

When a series needs attention, its title page and its own page say which
episodes need it and why, the most common reason first. Each episode is a
link to where you put it right: its releases, its import, or its row on the
series page. On the **TV** list and on **Wanted**, the reason is a link to
the same place, and the dashboard names the most common reason after the
count.

On an episode's releases, the **What you can do** box under the last
search's result offers what fits the reason:

- Every release was rejected by the profile: select **Grab it anyway** to
  take the release, or choose a profile under **Use another quality profile
  for this series**. Each profile is marked with what it makes of the
  releases found: "accepts this release", or "rejects it" with the reason.
  Select **Use this profile and search again**. Axis saves the profile for
  the whole series, searches again, and brings you back to the releases
  with a notice that names the new profile. To change the limits of the
  profile itself, follow the link to its page. When a release also holds an
  episode whose file Axis does not replace by itself, see
  [A double episode when one half is already there](#a-double-episode-when-one-half-is-already-there).
- Nothing was found: the box says when Axis searches again by itself. Select
  **Search again now** to search now.
- The search's releases have expired: an indexer gives a release only for
  fifteen minutes after its search, so the page offers no **Grab** or
  **Grab it anyway** for them. It says when the search ran and that its
  releases can no longer be grabbed. Select **Search again now**, then
  grab from the new list. If you select a button on a page you left open
  past that time, Axis sends nothing and brings you back to the release
  with "Not grabbed: the search that found it has expired."
- Every acceptable release failed before: select **Clear the blocklist**,
  then **Search again now**.
- No indexer or no download client: follow the link to the **Indexers** or
  **Download clients** page.
- The destination is offline, or the profile cannot be used: choose another
  in **Settings for this series**.

If you are not an administrator, you see why, and that an administrator can
act on it, but no buttons.

### Search by hand and choose a release

A manual search asks every indexer now and lists everything it finds, for
the whole series, one season or one episode. It grabs nothing by itself:
you choose. It does not change any episode's state or when Axis searches by
itself. It runs even for episodes with no air date, episodes you do not
monitor, and episodes already in the library.

1. On the series page, select one of these:

   - **Manual search of the whole series**, in **Settings for this series**.
   - **Manual search of the season**, above a season's episodes.
   - **Manual search**, on an episode's row.

   An episode's or a season's releases page has a **Manual search** button
   too. Axis opens that level's **Manual search** page. While the search
   runs, the page says so and shows the results when they are in. If the
   page does not change by itself, select **Reload this page**.
2. Read the releases. They are in four groups:

   | Group | What it holds |
   | --- | --- |
   | **Acceptable under the profile** | Releases the profile accepts, best first. A torrent with no seeders comes last. |
   | **Rejected by the profile** | Releases the profile rejects, each with its reasons. |
   | **Not what this search asked for** | Releases of this series that the automatic rules do not take here: single episodes on a season search, a whole season on an episode search, or episodes not wanted now. |
   | **Ruled out** | Another series, no episode named, a sample, or a release on the blocklist. No one can grab these. |

   The **Episodes** column says which episodes each release holds.
3. To change the order, select a link after **Sort**: **Size**, **Age**,
   **Quality**, **Indexer** or **Seeders**. To show the releases of one
   indexer or one kind, select its link after **Indexer** or **Kind**. The
   order and the filter apply in every group. **Ruled out** is folded when it
   holds more than 20 releases and another group lists a release. It is open
   when it is all that the page lists, and when you choose an indexer or a
   kind.
4. Select **Grab this one** on the release you want. A confirmation page
   says in one sentence what happens, for example "Grab ... (WEB-DL 1080p)
   by hand for S01E03 (no air date, not monitored), with the quality profile
   Balanced 1080p set aside." It names the episodes the release fills and any
   file in the library it replaces, and says whether each is an upgrade or a
   downgrade.
5. If the release is not better than a file in the library, tick
   **Replace ..., which this release is not better than**. Without the tick,
   Axis sends nothing.
6. Select **Grab this one by hand**. Axis sends the release and records that
   you chose it by hand.

A grab by hand claims exactly the episodes the release holds, with or
without an air date, monitored or not. Their monitoring does not change.

A release that also names an episode that TMDb's episode list does not have
numbers its episodes differently from that list. You can take it only with **Grab
this one**, never with the one-click **Grab it anyway**. Its confirmation
warns that files are placed by number and may land on the wrong episodes,
says what the import does with a file that holds a known and an unknown
number (placed and named for the known episode, the other number noted),
and needs a second tick.

The import of a release you grab by hand does not refuse its files for the
profile's rules or because their episodes were not wanted, but only for the
episodes you claimed. Any other file in the download is judged by the usual
rules. The import still checks that each file is an episode of this series,
and it replaces a better file only when you ticked the box for that file.
If the import can take no file at all, Axis frees the episodes and the
series' history says why. When the download of a grab by hand fails, Axis
does not search again by itself: use **Manual search again**, or wait for
the scheduled search.

An indexer gives a release only for a while after its search, about fifteen
minutes. After that, select **Manual search again** before you grab one.

Only an administrator can search by hand and grab. Other accounts see the
list and the reasons.

To keep Axis from taking a release, select **Block this release** on its
row. The release goes on the series' blocklist under your name, for every
episode, and the row reads "On the blocklist (blocked by ...)". Nothing is
downloaded or deleted. For a download you do not want, select **Block and
search again** on its row of the **Downloads** page: a page says what
happens, then Axis blocks the release, has the download removed, and looks
for the next best. For a file that is in the library already, select
**Block this release** on its row of the series' **Files and links** page.
Axis then only blocks the release for the future and leaves the file and its
link alone. The blocklist is at the bottom of an episode's or a season's
releases page. It says how each release got there, and **Unblock** takes one
off. A release you block is blocked by its name from every indexer. A
release that failed is blocked only from the indexer it came from. A release
whose download held a program reads **Fake release**: Axis blocked it by
itself, by its name from every indexer, and searched again (see [Fake
releases](05-imports-leftovers-and-cleanup-jobs.md#fake-releases)).

Adding a series can queue dozens of searches at once. They run one after
another on a queue of their own, the searches you asked for first, so they
never hold up Axis noticing that a download finished and importing it.

### Replace a download in flight

Axis downloads one release for an episode at a time. When a release that
holds an episode is downloading and you choose another release that holds
the same episode, the confirmation of **Grab this one** or **Grab it by
force** has a card, **A download is in flight**. It names the release that
is downloading, the episodes it holds, its download client and how far it
is.

1. Tick **Replace the download in flight with this one**.
2. If the download in flight holds episodes that the release you chose does
   not hold, the page names them. Tick the box that says they stop
   downloading too.
3. Select **Grab this one by hand** (or **Grab it by force**).

Axis makes every check of the new grab first, then ends the download in
flight and asks the download client to remove it with its data, and sends
the release you chose only when nothing of the old download is left at the
client. The release you replaced is not put on the blocklist, and replacing
starts no search.

A download is always ended whole. Axis never removes some files of a
download and keeps others. For example, when a pack of season 1 is
downloading and you replace it with a release of S01E03, the other episodes
of the pack stop downloading and go back to ordinary searching. The next
scheduled search looks for them again.

When more than one download is in the way, for example a pack that you chose
while two of its episodes are downloading as two releases, the page names
each download with its episodes and offers no replace. Give up on each of
them on the **Downloads** page first, then grab the pack.

A series has the same check as a movie for a download that no grab follows. If
another download of the series is still at a download client, and Axis no longer
follows it with a grab, the page does not offer the replace. It names that
download and says "another download of the series is still at a download client
...". A season pack is one download, however many episodes it holds, so it never
counts. Select **Open the Downloads page** and remove the other download first.
Axis grabs nothing for the series while it is there. If it is the only download
left, the page says so in the same way and offers nothing.

A download that has arrived is not replaced: the page says so and leads to
its import. What the page says when the client cannot be asked or cannot
remove the old download, when the new release cannot be sent, or when the
download is a torrent that someone moved into a library folder is the same
as for a movie:
see [Replace a download in flight](04-find-and-download-a-movie.md#replace-a-download-in-flight).

Only an administrator can replace a download.

### How Axis tells two series of the same name apart

Axis compares a release's name with your series and with every other series
of that name that Axis knows. When the name fits more than one series, the
identifier that the indexer states on the release decides, as for a movie
(see [How Axis tells two movies of the same name apart](04-find-and-download-a-movie.md#how-axis-tells-two-movies-of-the-same-name-apart)).
Newznab indexers usually state the series' TheTVDB identifier. When it is
your series' identifier, the release is your series, and its line says, for
example, "its indexer says it is this series (TheTVDB 360002), and that
decided it". Axis then judges it as any release of the series, by the
episodes that it holds. When the indexer states another identifier of the
same kind, the release is another series, and its reason names both
identifiers. The exception is a name that fits only your series and states
its year, such as `Harbour.Lights.2024.S01E02`: the name decides, because
indexers sometimes file a new series under an older series of the same
name. Its line then ends "but its name and year are this series'". An
identifier never makes a release whose name reads as another series into
yours.

### Grab a release that Axis cannot match by its name

Some releases are listed under **Ruled out** only because of their names: the
name reads as another series, more than one series fits and the indexer
states no identifier of your series, the name states no episode, or it states
a number that the series' episode list does not have. A release whose indexer
states another series' identifier is listed there too. Axis never guesses, so
no search takes such a release. When you have checked the release yourself,
you can grab it by force and say what it is.

1. Open a manual search of the series, a season, or an episode, and find the
   release under **Ruled out**. A release you can force says "Ruled out by a
   fixed rule about its name" and has a **Grab it by force** button.
2. Select **Grab it by force**. The confirmation page states each rule you
   are setting aside, then asks what the release is.
3. Under **What it is grabbed for**, tick the episodes the release holds.
   Tick two episodes for a double episode. For a pack, choose the season in
   **Or a whole season** instead. Axis proposes what the name and the search
   suggest: the episode you searched for, the season you searched, or the
   episodes the name gives when the episode list has them.
4. Select **Use what I named**. The page then shows what the import does and
   lists each file in the library that the release would replace.
5. Tick each file that you want replaced. A forced release replaces nothing
   that you did not tick, even when it is better.
6. Tick **I have checked that this release is ...**.
7. Select **Grab it by force**. Axis claims exactly the episodes you named,
   or every episode of the season, and records the rules you set aside under
   your name.

If anything the page showed changes before you confirm, Axis sends nothing
and shows the page again. This happens when a file arrives, another grab
claims an episode, or the series changes its numbering. Axis also refuses a
forced grab while an import of the series is open: finish or dismiss that
import first.

What the import does depends on what you named:

- **One episode.** When the download holds one video file, Axis imports it
  as that episode and does not read its name.
- **Several episodes.** Axis reads each file's own name for the episode it
  states among the episodes you named. When you tick **One video file of the
  download holds all of these episodes** and the download holds one video
  file, Axis imports that file as all of them without reading its name. Without
  that tick, a file whose name does not state the episodes stays in the
  download.
- **A whole season.** Axis reads each file's own name for its episode. The
  series' name in the file's name is not judged. A name that states a season
  the series has is read as it says, so a file of another season stays in the
  download. Only a name whose season the series does not have, or that
  states none, is read by its episode number within the season you chose, and
  never when another file of the download states that season itself.

A file whose name gives none of the episodes you named stays in the
download. The import lists it with the reason "assign it by hand", and Axis
guesses nothing for it. When no file can be placed at all, the import is
held with that reason: dismiss it and search again.

Some releases cannot be forced by anyone: a sample, a password-protected
release, an archive, a program, one part of a multi-part post, and a release
on the blocklist.

### An episode file that is kept by hand

The file of a forced release is kept by hand. The episode's row says "Kept by
hand by ...: not upgraded by itself", and that the file came from a release
grabbed by force. Axis does not upgrade such a file: no scheduled search and
no **Search** button grabs a replacement, and a season pack that would
replace it is rejected with the reason that the file is kept by hand. A
season pack that a search takes to fill the missing episodes of a season
leaves the kept file where it is: see
[Fill a season that is partly on disk](#fill-a-season-that-is-partly-on-disk).

To let go of the file, select **Let Axis upgrade S01E03 again** on the
episode's row, or, while **Better releases** is **Never replace a file Axis
has with another release**, **Stop keeping S01E03 by hand**. To keep it again, select **Keep S01E03 by hand**.
A file that was brought over from Sonarr is not kept by hand: see
[Migrate from Radarr and Sonarr](16-migrate-from-radarr-and-sonarr.md#upgrades-of-migrated-episode-files).

While the setting **Better releases** is **Never replace a file Axis has
with another release**, which is the default, Axis replaces no episode file
by itself, whether or not it is kept by hand. A season pack that would
replace an episode's file is rejected, and only **Grab this one** takes it.
A search can still take a season pack to fill the missing episodes of a
season, because such a pack replaces nothing. See
[Choose whether Axis replaces a file with a better release](04-find-and-download-a-movie.md#choose-whether-axis-replaces-a-file-with-a-better-release).

You can still replace a kept file yourself. **Grab this one** and **Grab it
by force** list the kept file on their confirmation with a tick box that
names it. Without that tick, Axis sends nothing. The one-click **Grab** and
**Grab it anyway** never replace a kept file. The same applies to a movie's
kept file.

### A double episode when one half is already there

Sometimes the only release of a missing episode is a double episode, for
example `S01E62-63`, and the other episode already has a file that Axis does
not replace by itself: a file kept by hand, a file brought over from Sonarr,
or any file while **Better releases** is **Never replace a file Axis has with
another release**.

On the missing episode's releases, **Grab it anyway** takes such a release
for the episode that has no file, and replaces nothing at all: no file of
any episode it holds, whether Axis protects that file or not. The sentence
beside the button says what happens, for example: "With Grab it anyway, it is
taken for S01E62, and nothing is replaced: S01E63 keeps its file, and will
then have two files if one file of the release holds both."

When the download is imported:

- The new file is linked to both episodes.
- The other episode's file stays where it is, linked as before. Axis does not
  move it to the recycle folder, even if you select **Import anyway**.
- The import and the series' history say that the other episode now has two
  files.

To keep one copy, open **Duplicates**. The episode is listed with both files.
The new file can't be removed there while it is the only file of the episode
that was missing. You can remove the old file once Axis has analysed the new
one.

A season pack works the same way: it is taken for the episodes that have no
file, and every episode that has a file keeps it, including a file that Axis
would otherwise upgrade. A file of the pack that holds only episodes that
already have files is left in the download. To upgrade those episodes too,
use **Grab this one** from a manual search instead.

When a release holds no episode without a file, no button is offered. The
row says **Only by a manual search** and links to the manual search, where
**Grab this one** shows what it replaces. No scheduled search takes such a
release by itself, except a season pack that fills a season that is partly
on disk (see
[Fill a season that is partly on disk](#fill-a-season-that-is-partly-on-disk)).

When the episodes of such a release have more than 200 files in your library,
**Grab it anyway** sends nothing and tells you to use the manual search.

### An episode file that runs longer than the episode

A special, a finale or an extended episode often runs longer than the
runtime that TMDb or TheTVDB gives. So the import's runtime check is lenient
on that side for an episode: a file that runs longer is imported unless it
runs more than 3 times as long as the episode. The import's page then notes
it beside the file:

> Longer than expected: the file runs 1 h 32 min and S02E10 runs 44 min. A
> longer episode file is blocked only when it runs more than 3 times as long,
> so it was not held for this.

A file that runs shorter than the episode is held to **Runtime difference
that blocks an import** (Settings, Imports), as a movie's file is either way.
For a file of a double episode, the runtime is that of both episodes. When
the provider gives no runtime for an episode, the series' runtime is used.
See [Import a blocked import anyway](05-imports-leftovers-and-cleanup-jobs.md#import-a-blocked-import-anyway).

### An episode file whose audio is not in your language

With the audio check of **Region and language** on, an episode's file whose
audio is in none of the languages you want, and not in the series' original
language, waits for you, as a movie's file does: "Its audio is German only;
you want English, or the series' original language, Japanese." Axis imports
the other episodes of the download and leaves that one's file where it is.
Its import's page offers **Import anyway** and **Block this release and
delete its files**. See
[An import that waits for its audio](05-imports-leftovers-and-cleanup-jobs.md#an-import-that-waits-for-its-audio).
The series' quality profile can switch the check off or name its own
languages, such as `ja, en` for a series you watch in Japanese.

### Use a YouTube video for an episode

When your indexers don't have an episode and it is on YouTube, select **Pick
a YouTube video for S01E03** on the episode's row, paste the video's address,
look at what Axis found beside the episode, and confirm. The link is there
while YouTube is switched on, for an episode with no file that is not being
downloaded. Axis downloads the video and imports it as the episode's file,
named like the series' other episodes with `-YouTube` where a release's group
usually is, and kept by hand, like the file of a release grabbed by force.
See [Use a YouTube video for an episode](17-download-from-youtube.md#use-a-youtube-video-for-an-episode).

### Say by hand which episode a file is

Sometimes a file is linked to the wrong episode, or to none. For example,
after a change of numbering a file can sit on one episode while its name says
another. An administrator can put that right on the series' links page.
Only the link changes. Changing a link never moves, renames, or deletes the
file on disk. To rename the file afterwards, see [Give a linked file the
import's name](#give-a-linked-file-the-imports-name).

1. Open the series' page and select **Files and links** in the **Seasons**
   card.
2. Find the file. The page lists every video file that is linked to the
   series, with how its link was made, and the video files in the series'
   folders that have no link.
3. Say what the file is:
   - To link a file or move its link, write its episode in the row's field,
     for example `S01E03`. For a file that holds two episodes, write both
     with a space between: `S01E03 S01E04`.
   - To swap two files, give each file the other's episode.
   - To remove a link, select **Unlink**.
   - To leave a file as it is, leave its row empty.
4. Select **Review the change**. The review shows, for every file and every
   episode that the change touches, what is linked before and after. It also
   says which episodes are left without a file and whether each of those is
   wanted and searched for again. An episode that you do not monitor is not
   wanted.
5. Read the notes. When a file's name says another episode than the one you
   give it, the review says so. A media server reads the file's name, so it
   may still show the file as the episode in its name.
6. Select **Change the links**.

When you give a file an episode that already has a file, both files stay
linked. The review says that the episode then has two files, and offers a
tick box to unlink the other file instead. After you tick, select **Show the
review with these ticks**. The review then lists every file that the ticks
touch, with what is linked before and after. A ticked file that is also on
other episodes keeps those, and is then kept by hand, so that nothing adds the
removed episode again. Select **Let Axis manage this file again** to undo
that. Afterwards, the links page lists each episode that has more than
one file under **Episodes with more than one file**.

The links page lists the files that have no link 100 at a time. Use **Earlier
files** and **Later files** to move between pages. It lists only files that
belong to the series: files linked to it, files in its folders, and files that
identification linked to it.

A link that you make this way is marked as made by hand and kept by hand.
Identification, **Place by its name**, a change of numbering, and imports do
not move, remove, or replace it. A change of numbering lists such links in a
group of their own on its confirmation page. A file that you unlink stays
unlinked: identification does not link it again. The links page lists it as
unlinked by hand.

To hand a file back, select **Let Axis manage this file again** under
**Linked, kept or unlinked by hand** on the links page. Axis then places the
file by its name, as identification does. A page shows what that does before
anything changes:

- For a file that you linked, the episodes that the name gives replace the
  episodes the file is on. The page lists the episodes the file is on
  afterwards, and each episode that is left without a file, and whether that
  episode is wanted and searched for again. Select **Let Axis manage this
  file** to confirm.
- If the name gives the file no episode of the series, the page says so and
  offers nothing to confirm. The link stays as it is, still marked by hand.
- For a file that an import linked, the link stays where it is and only your
  marks go.
- For a file that you unlinked, the page says which episodes the next run
  places it on, if any.

### Give a linked file the import's name

A file that you link to episodes by hand keeps the name it had, and a media
server reads the episode from the name. You can give the file the name that
an import gives a file of those episodes, for example `Harbour Lights (2024)
- S01E03 - High Water (1).mkv`.

1. On the series' links page, under **Linked, kept or unlinked by hand**,
   select **Rename it to match its link** beside the file.
2. Read the page. It writes nothing. It shows each name and the name it
   gets: the file's, and the name of each subtitle beside it whose name
   begins with the file's name.
3. Select **Rename the file** (or **Rename the file and its subtitles**).

Only the names change: the file stays in its folder and keeps its link. A
name that is taken in the folder is never replaced, and nothing is renamed.
The rest is as for a movie's file, in [Find and download a
movie](04-find-and-download-a-movie.md#give-a-linked-file-the-imports-name).

To import a series' download or folder by hand, see [Import a series by
hand](05-imports-leftovers-and-cleanup-jobs.md#import-a-series-by-hand).

The review is refused, and nothing changes, in these cases:

- An import of the series is open, including one that ended partly imported.
  The page names the import. Retry it or dismiss it on its page.
- A download is in flight for an episode that the change touches. Wait for it
  to be imported, or dismiss it on the **Downloads** page.
- The series changed after the review was made. The page shows the review
  again as it is now. Confirm it again if it is right.

### Where new episodes go

When Axis imports an episode, it puts the file in the series' own folder on
disk. Axis makes a folder of its own name, such as `Harbour Lights (2024)
{tvdb-34567}`, only for a series that has no folder yet. A series that you
brought over in a folder of another name keeps getting its episodes in that
folder.

For example, if your **TV** library folder holds
`Harbour Lights/Season 01/Harbour Lights - 1x01.mkv`, the next episode goes
to:

```text
TV/Harbour Lights/Season 02/Harbour Lights (2024) - S02E02 - Storm [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv
```

Axis finds the series' own folder from the series' episode files that are on
disk:

- The series' own folder is a folder directly in a **TV** library folder that
  holds episode files of the series.
- If the files are in several such folders, Axis uses the one that holds the
  most of them. If two folders hold as many, Axis prefers a folder whose name
  is not the one Axis gives the series, then the folder that holds the most
  recently changed file, then the folder in the library folder that you added
  first, and then the first name in byte order.
- In that folder, the episode goes into the folder of its season. Axis reads
  `Season 2`, `Season 02`, `S02` and `Series 2` as season 2, and `Specials`
  as season 0, when that folder holds files of the season. If no folder holds
  files of the season, Axis makes `Season 02` there.
- The file always gets the name Axis gives it. Only the folder is the series'
  own.

Axis does not use a folder in the following cases, and puts the episode in
the folder that Axis names instead:

- The folder also holds files of another series or of a movie, or
  identification linked something in it to another title.
- The folder's name carries the identifier of another title, such as
  `{tvdb-350001}` for a series whose TheTVDB number is another.
- The series' files lie directly in the library folder, in no folder of their
  own.
- The folder's name is not valid UTF-8, or Axis cannot write it exactly. Axis
  then uses the folder that comes next by the rules above, if there is one.
- The folder is gone from the disk, or is a symbolic link now. Axis does not
  make a folder again that was removed.

If the series' files are in the folder that Axis names, and that folder also
holds files of another title, the episode still goes there. The import's page
says so, and asks you to look at those files: they might be linked to the
wrong title.

The series' own folder can be in another **TV** library folder than the one
the series' **Destination** names, on another disk. Axis uses it only when
that disk can take the file now: it is online and not mounted read-only, and
it has room for a copy of the download with **Free space to keep when
copying** to spare. If the download client did not say how big the download
is, Axis measures its files. Axis also does not copy a file to that disk when
the download is on the disk of the series' **Destination**, where the import
would rename or hardlink it instead. In each of these cases, the episode goes
to the folder that Axis names, in the series' **Destination**. If the copy
finds no room on that disk after all, and no file of the import is there yet,
the episode goes to the folder that Axis names too.

Once an import has placed a file, the rest of its files go to the same
folder, even if the series' files point to another folder by then. If that
disk cannot take them, for example because it is mounted read-only, the
import waits until it can, and puts no file anywhere else.

The import's page says where the files went and why, in one sentence, and so
does the series' history. For example:

- "Imported into the series' own folder Harbour Lights, where its other
  episodes are."
- "Imported into the series' own folder Harbour Lights, which holds 2 of its
  3 episode files on disk; the others are in 1 other place."
- "Imported into Axis's own folder for the series, Harbour Lights (2024)
  {tvdb-34567}, in TV, not into the series' folder Harbour Lights in Old TV:
  disk Archive, where that folder is, is mounted read-only."

The page says nothing about the folder when the series had no files on disk,
or when no file was imported.

Axis moves no file that is already in the library. A series whose files are
in two folders stays in two folders: Axis puts each new episode in the
folder that holds the most files, and does not merge them.

### Season packs

When a season has at least two wanted aired episodes, and at least a set
share of its aired monitored episodes are wanted, Axis looks for the whole
season first, and then episode by episode. The setting **Search for a
whole season when this share of it is wanted, in percent** sets the share
(50 percent by default). A season that is partly on disk is also sought
whole when enough of it is missing: see
[Fill a season that is partly on disk](#fill-a-season-that-is-partly-on-disk).

A search takes no release that holds an episode held after a migration from
Sonarr, a season pack included, whether you monitor that episode or not.
Sonarr has a file for such an episode that Axis does not see, so a file from
the pack would be a second copy. The release's reason names the episode.
If a download that holds a held episode arrives anyway, for example a pack
grabbed before the episode was held, or one you took with **Grab it
anyway**, its import leaves that episode's file in the download and says
why. Only **Grab this one** from a manual search, **Grab it by force**, or
assigning the files by hand places a file on a held episode. A season pack
that is not taken to fill a season places a file on an episode that you do
not monitor and that is not held, when the episode has no file: that file is
its only copy.

A quality profile judges the size of a pack by the episodes it holds. The
sizes per minute count the runtime of every episode in the pack, and
**Largest release** applies once for each episode. The sizes per minute
still apply to the whole pack, so in practice they set the limit of a pack
whose runtime is known. For example, under **Balanced 1080p**, whose
**Largest release** is 24 GiB, a pack of a season with 10 episodes of 45
minutes at WEB-DL 1080p is limited by the largest size per minute of 130 MiB:
450 minutes at 130 MiB is about 57 GiB, well under the 240 GiB (10 times
24 GiB) that **Largest release** alone would allow. When no runtime is
known, only **Largest release** applies, and the same pack can be up to 240
GiB. A single episode can be up to 24 GiB, as before. The number of episodes comes from the series' episode list, not
from the files in the pack. When a pack is too large, its reason gives both
limits, for example "100 GiB is above this profile's limit for any release,
24 GiB for each episode: 96 GiB for the 4 episodes it holds".

On the release lists, the **Episodes** column says whether a release is an
episode or a season. A release that is numbered for an episode the
provider does not list is never grabbed or imported for a guessed episode.
The series page says how many releases it passed over for that reason.

A release whose name says that it is a part or a volume of a season, such
as `The.Lantern.Keepers.S02.Part.1.1080p.WEB-DL-GROUP` or
`The Lantern Keepers S04 Vol.1`, is not taken as the whole season. Its
name does not say which episodes it holds, so Axis refuses it with that
reason and searches for the season's wanted episodes one by one, as it
does when no pack is acceptable. If you know which episodes a part holds,
select **Manual search** of the season, select **Grab it by force** on the
release, and tick those episodes. Axis does not tick the whole season for
you.

A release whose name lists seasons, such as `S01 S02 S04`, or names two
seasons with no hyphen between them, such as `S01 S05`, is refused too: it
does not say that it holds the seasons between. A range of seasons holds
every season of the range, and the provider must list each of them. Axis
reads these forms as ranges: `S01-S06`, `S01 - S06`, `Season 01 - Season
06`, three or more seasons in a row such as `S02 S03 S04`, and two seasons
with "Complete" before or after them, such as `Complete Series S01 S05`.

### Fill a season that is partly on disk

When some episodes of a season are on disk and others are missing, a search
of the season, or of the whole series, can take a season pack for the
missing episodes only. It takes a pack this way when all of the following
are true:

- At least one episode of the season has a file.
- At least two of its aired monitored episodes have no file.
- Those episodes are at least a set share of its aired monitored episodes.

An episode whose file the last library scan did not see counts neither as
missing nor as on disk, because the file can still come back. Axis searches
for such an episode by itself.

The setting **Fill a season that is partly on disk with a season pack when
this share of it is missing, in percent** sets the share (25 percent by
default). To turn fills off, set it to 0.

Axis then searches for such a season as a whole first, even when less of it
is wanted than **Search for a whole season when this share of it is
wanted, in percent** asks for. A **Search now** of the whole series, a
search of every wanted episode, and a change of the series' quality profile
do the same.

The pack replaces nothing. Every file on disk stays where it is, including a
file kept by hand, a file brought over from Sonarr, and a file below its
profile's cutoff. The import places only the files of the missing episodes,
and leaves the pack's other files in the download. The grab's reason and the
series' history say what the pack fills and how many files are kept, for
example: "it is taken to fill 3 episodes with no file (S01E06, S01E07 and
S01E08), and nothing is replaced: 5 files are kept, those of S01E01, S01E02,
S01E03, S01E04 and S01E05".

A search does not take the pack when any of the following is true:

- An episode of the season is downloading.
- A monitored episode with no file has not aired yet.
- An episode with no file is held after a migration from Sonarr, whether it
  is monitored or not. Sonarr has a file for it that Axis does not see, and
  a search takes no release that holds it: see [Season packs](#season-packs).

The pack's reason names that episode.

A fill places files only on the episodes it was taken for. The import
leaves the pack's file of any other episode in the download, with its
reason:

- An episode that is not monitored gets no file from a fill.
- An episode that you stop monitoring, or that becomes held, while the pack
  downloads gets no file from it either.
- An episode whose file the last library scan did not see gets no second
  copy while that file can still come back. If a later scan sees the file,
  the episode keeps it. If Axis confirms that the file is gone, the episode
  is wanted again and Axis searches for it by itself.

When no pack is taken, Axis searches for each missing episode by itself at
once. It searches for the whole season again later, after the same wait as
any search that found nothing.

On the season's releases, a pack that a search takes to fill the season
says so in its match, with the same words as the grab's reason. Axis
remembers that the search took the pack to fill the season. **Grab** on it
does what those words say: it fills the episodes that still have no file
and replaces no file, whatever **Better releases** says. So does **Grab it
anyway** on such a pack that the quality profile rejected, for example
while the profile waits for a better quality: the page says what the click
fills and keeps beside the button, and the grab's reason and the history
say it too.

The click fills the season as it is when you select it. If the season
changed since the search, the page says "The season changed since this list
was made" and what the click fills now. If the episodes the pack was found
to fill have files by then, the page offers no button and nothing is sent:
search again. To replace files on disk with the pack's, use **Grab this
one** from the season's **Manual search**, which shows what it replaces.
**Grab this one** and **Grab it by force** do not take a pack to fill a
season: they replace what their confirmation names.

A file of the pack can hold an episode that has a file and an episode that
has none, such as a double episode `S01E05E06` when S01E05 has a file. The
import leaves such a file in the download, because a fill never gives an
episode a second copy. The series' history says which episode got no file,
no search takes the same pack again for it, and Axis searches for that
episode by itself. The pack's reason then says what **Grab it anyway** does
with it. If the pack would fill another episode later, for example one
whose file is gone, a search can take it again. To take the file anyway,
use **Grab it anyway** on the pack in that episode's releases: see
[A double episode when one half is already there](#a-double-episode-when-one-half-is-already-there).

Keep the following in mind:

- Axis downloads the whole pack, even when only part of the season is
  missing.
- A season can end up with mixed qualities: the files you had, and the
  pack's files for the episodes that were missing.
- While the pack downloads, the episodes that have files show as
  downloading too.

### Wait for a better quality, then settle

A series' quality profile can wait before it takes a lower quality, for
example 2160p at once, 1080p after 14 days and 720p after 45 days. Each
episode waits by itself. Its days count from the later of when it became
wanted (the series was added, or the episode's monitoring was switched on
again) and when it aired. A season pack waits for the latest of the
episodes it fills.

While an episode waits, its row and **Wanted** say what it waits for and
from which day each lower quality is accepted, for example "Waiting for
2160p: 1080p is accepted from 2026-12-14." A search that found only
releases that still wait ends **waiting**, and the episode stays wanted,
even when a release that the profile takes now has failed. Days are counted
in UTC, and a wait lifts at 00:00 UTC of the next day. Axis searches for the
episode again on each of those days, and again soon when you save the
profile with other waits or the episode's air date changes. To take a
waiting release now, use **Grab this one** from **Manual search**.

To add waits to a profile, and for what they cost while **Better
releases** is **Never**, see
[Wait for a better quality, then settle](04-find-and-download-a-movie.md#wait-for-a-better-quality-then-settle).

### Remove a series, or delete the files of a season

Only an administrator can do this. Removing a series deletes none of its
files unless you press the button that says so.

To remove a series:

1. On the series' page, select **Remove**, the last button under the series'
   name.
2. Read the page. It writes nothing. It has three cards, in this order:
   - **What is deleted: N files (size) in folder**: the files that go if
     you delete them, each named by its path below that folder, where they
     go, and the disks.
   - **Remove this series**: the confirmation and the buttons.
   - **What stays**: the files of the series that stay and why, and the
     other files in the same folders, which stay.
3. Select **Yes, remove this series**.
4. Select one of the two buttons. Each one says what it does:
   - **Remove, and keep its files**: Axis forgets the series, its searches,
     its blocklist and its monitoring, and touches no file. While its
     episodes are on disk and Identify recognises them, the series stays in
     **TV** as a series on disk that Axis does not manage.
   - **Remove, and delete its N files**: Axis forgets the series in the same
     way and deletes the files that the page lists. This button is red. It
     is missing when Axis cannot delete the files now, and the page says
     why.

A form that names both buttons, or neither, is refused, and nothing is
removed. So is a form from a page that an earlier version of Axis drew:
open the page again.

With the files, Axis removes the series at once and starts a job that moves
the files. The list of series opens with a notice: "Harbour Lights (2024)
was removed. Its 3 files are being deleted (they wait in the recycle folder
for 2 days)." The notice links to the job, which shows how far it is. When
it ends, the job's page says what was done (see
[The deletion's job page](#the-deletions-job-page)), and the series'
history, under **History**, says which files went and which stayed.

Without the files, the notice says that the files were not touched, and how
to delete them later.

To delete the files of one season and keep the series:

1. On the series' page, select **Delete this season's files** among the
   season's controls, or **Delete the files of the specials**. A season with
   at least one file has the link, folded or not.
2. Read the page. It writes nothing. Its cards are **What is deleted**,
   **Delete these files** and **What stays**, as for a series.
3. **Stop monitoring this season** is selected. Leave it selected unless you
   want new copies: otherwise Axis sees the season's episodes as missing once
   their files are gone, and downloads them again.
4. Select **Yes, delete these N files**, then **Delete the files**.

The series' page opens again at that season. Under the series' name, a
notice says how far the deletion is, with a link to its job, until an hour
after the job ends.

What goes:

- Each video file that Axis links to the series, or to an episode of that
  season, and the subtitle files beside it whose names start with the
  video's name. An `.nfo` file, a picture, and any other file that Axis does
  not link to the series stay.
- For a removed series, also each video file that Identify ties to the
  series but that holds none of its episodes: the files that the series'
  page lists under **Files on disk on no episode**, such as an extra or a
  file with a name that Axis cannot read. The page lists them under their
  own heading, "N files of the series that are on no episode". Before it
  moves one, the job checks that Identify still ties it to the series. A
  file that Identify ties to another title by then stays.
- A season's deletion leaves those files, because they belong to no season.
  Its page says how many the series has, and where they go: with the
  series, when you remove it with its files, or one at a time from each
  file's own page (**Delete this file**). On the series' page, each name
  under **Files on disk on no episode** opens the file's page.
- Each file moves into `.axis-recycle` at the top of its own disk, under its
  library path, the same way as a file removed on the **Duplicates** page.
  It stays there for the time set in **Keep files replaced by an upgrade
  for** (two days by default). Until then, an administrator can put it back
  from **Duplicates**, then **Recycled duplicates**. A season's file comes
  back linked to its episodes. A file of a removed series comes back as a
  file of no title, because the series is gone.
- If that setting is `0`, the page says that the files are deleted for good
  at the next clean-up. You cannot undo this.
- The library's index drops each file as it moves.
- A folder that the files leave goes when the job ends, only if it is empty
  then: the season's folder, and for a removed series the series' folder
  too. Axis removes no other folder, never a library folder itself, and
  nothing that is in a folder that stays.

What stays, and why. The page and the history name each file:

- A file that also holds an episode of another season, or that is also a
  file of another title.
- A file that has a second name on its disk (a hard link), such as a file
  that a torrent still seeds. Deleting one of its names frees no space, so
  Axis leaves it.
- A symbolic link, a file in a downloads folder, and a file that the last
  scan did not find.
- A subtitle whose video stays.

Axis refuses the request, and changes nothing, in these cases. The page
says which one applies:

- **Read-only storage** is on, or a disk that holds one of the files is
  offline, is not the disk that Axis recorded, or is mounted read-only.
- An import of the series is open, or a deletion of its files is under way.
  The page links to that import or that job.
- A conversion of one of its files is under way.
- For a season, a download for one of its episodes is on the way. Removing
  the series leaves a download in progress with its client, as removing it
  without its files does.
- More than 5000 files would go at once, or fewer with very long names. Delete
  them a season at a time.
- What would be deleted changed since the page was shown. The page shows
  how it is now: read it again, then confirm.

While the job runs:

- Before it moves a file, the job checks the file again: the same file on
  the disk, the same links, no import of the series open, and no conversion
  of it. A file that changed stays, and the history names it.
- If a disk goes offline or becomes read-only, or an import of the series
  opens, the job stops. The files that it moved are in the recycle folder
  and out of the index. The rest stay where they are, and the history says
  how many. No folder is removed. To take the rest, select **Retry job** on
  the job's page, or delete again from the series' page.

#### The deletion's job page

Only an administrator sees this. The page of a job that deletes a title's
files, under **Jobs**, says in words what the job was asked and what it
did, below the job's state and progress:

- **What was asked**: who asked, which title or season, why (the title was
  removed, or Axis does not manage the series), and how many files, how big.
  While the job waits or runs, the card names the files that it is to move,
  up to 50. The files that the page left on disk are named too.
- **What was done**, once the job ends:
  - How many files moved, how big, into the recycle folder of which disk,
    and when Axis deletes them for good, with the date.
  - The files that stayed on disk, each with why, up to 50.
  - The files that were gone already, the empty folders removed, and the
    folders that stay with what they still hold.
  - If the job stopped, why, and how many files it did not look at.
  - The files moved, up to 50.
- Links to the title's page and to **Recycled duplicates**, where each file
  can be put back until it is deleted for good.

The job's input, as the job was given it, is folded below under **Job
input (payload)**. Select it to open it.

A deletion that ran before Axis 1.0.1 does not say what it did on its page.
Its title's history does.

### Delete the files of a series that Axis does not manage

A series on disk that Axis does not manage has no **Remove**, because
nothing of it is in Axis. An administrator can still delete its files:

1. In **Media**, then **TV**, open the series on disk.
2. Select **Delete its files** under the series' name.
3. Read the page. It writes nothing. Its cards are **What is deleted**,
   **Delete these files** and **What stays**, as for a series that Axis
   manages. The files are every video that Identify ties to the series, and
   the subtitle files beside them.
4. Select **Yes, delete these N files**, then **Delete the files**.

The job's page opens. The files go into the recycle folder of their disk,
and every rule above applies: the job checks each file again, and leaves a
file that Identify no longer ties to the series, or that a series that Axis
now manages links to. Axis removes nothing else, and searches for nothing.

### Sort the list of series

Open **Media**, then **TV**, then **All**. Select a link after **Sort** to
order the list by **Title**, **Recently added**, **Release date** (the day the
first episode aired), **Oldest release** or **Size**. Select a
letter above the list to jump to it. For what each order means, see
[Sort a list and jump to a letter](04-find-and-download-a-movie.md#sort-a-list-and-jump-to-a-letter).

To see only one genre or decade, use the filters above the list. See
[Filter a list](04-find-and-download-a-movie.md#filter-a-list).

### The calendar

Open **Media**, **TV**, **Calendar**. The page is titled **TV calendar**. It lists the episodes of the series
Axis manages, from a week ago to two weeks ahead, by the day they air (in
UTC), each with its state. An episode that is in the library is not
listed.

### Wanted and history

**Wanted** (under **TV**) lists the aired episodes Axis is looking for,
with tabs **All**, **Needs attention** and **Upgrade wanted**. Axis searches
automatically, the episodes of the last week first. **History** lists what
happened to every series.

On **Needs attention**, a row under the tabs names each reason with how
many episodes it has, such as **No destination**. Select one to see only
its episodes. To see the episodes of one series, open the series' page and
select **Stop monitoring several of these at once**, which an administrator
sees while some of its episodes need attention. The list then says which
series it shows, with **Show every series** to go back. The address keeps
both filters, for example
`/series/wanted?state=attention&reason=no_root&series=12`.

To find the episodes of a series by its name, type part of the name in the
**Series** box under the tabs and select **Filter**. The list then holds
only the episodes of the series whose name contains what you typed, in
upper or lower case: `harbour` finds "Harbour Watch" and "The Harbourmaster".
Type at least 2 characters; with fewer, every series is listed. The tabs,
their counts, the reasons, the pages and the buttons that stop monitoring
keep the search, so **Stop monitoring all N that need attention for this
reason** takes only the episodes of the series that the search found.
Select **Clear** to see every series again. The address keeps the search
too, for example `/series/wanted?state=attention&q=harbour`.

### Stop monitoring many episodes at once

When you no longer want Axis to look for episodes that need attention, you
can stop monitoring them from **Wanted** instead of one row at a time on
each series' page. An administrator does this:

1. Open **Media**, **TV**, **Wanted**, and select **Needs attention**. The
   tab **Waiting for Grab this one**, which **Needs attention** links to,
   works the same way.
2. Choose a reason, a series, or both, if you want.
3. Tick the episodes you want to stop, and select **Stop monitoring the
   selected**. To tick or untick every episode on the page at once, use
   the box in the **Episode** heading or the links **Select all** and
   **Select none** above the list. When you chose a reason, or on **Waiting for Grab this one**,
   you can select **Stop monitoring all N that need attention for this
   reason** instead. That button takes every episode the filter lists, on
   every page of the list, at most 500.

A series' page that has episodes that need attention links to the same list
for that series alone: **Stop monitoring several of these at once**.

Axis checks each episode again when you post the form. It changes only an
episode that still needs attention, and with the second button only one
that still needs attention for the same reason. The change is the same as
clearing the episode's tick box on its series' page: the series' history
says "S01E02 not monitored by *your name*." Axis comes back to the list
with a notice that says how many episodes it changed, how many it left, and
why. The count on **Needs attention** follows within seconds.

An episode that is not monitored and has no file is **Not monitored**: Axis
does not search for it by itself. An episode whose import is blocked, or
whose download is left at its client, still needs attention and has no tick
box: follow the reason's link to deal with it.

## What can go wrong

| What you see | What to do |
| --- | --- |
| "There is no library folder for TV on a disk that is online, so there is nowhere for its episodes to go." | Add a **TV** library folder first. |
| A new episode went into a folder that Axis named, beside the series' own folder | Read the import's page: its sentence says why Axis did not use the series' own folder. For a disk that was read-only, offline or full, put the disk right; the next episode goes to the series' own folder again. See [Where new episodes go](#where-new-episodes-go). |
| A series' episodes are in two folders | This is expected for a series that was split before: Axis puts each new episode in the folder that holds the most of the series' files, and does not move or merge the files that are already there. |
| "TMDb gives no identifier for N of its episodes" | Those episodes are known by season and number alone. This is a notice, not an error. |
| "N releases found by its searches are numbered for episodes that TMDb's episode list does not have" | The release names follow another numbering. Read the reasons on the releases. Use **Grab it anyway** only when you know the episode. |
| A season search found single episodes and a pack, and rejected them all | Select **Manual search of the season**, then **Grab this one** on the release you want. |
| **Grab this one** says "the search that found it has expired: search again" | Select **Manual search again**, then grab the release from the new list. |
| **Grab this one** shows **A download is in flight** | Another release that holds one of its episodes is downloading. To take the release you chose instead, see [Replace a download in flight](#replace-a-download-in-flight). |
| **Needs attention** on an episode | Read the line beside it, and follow its link to what you can do: a missing destination, an offline disk or a search that ended badly. |
| Ticking the box in the **Episode** heading on **Wanted** does not tick the episodes' boxes | The page could not load its script library, or Axis did not answer. Select **Select all** or **Select none** above the list: each loads the page again with every box ticked or none. On a phone the heading is not shown, and these links do the same. |
| After **Stop monitoring the selected**, the notice says some episodes were left | An episode changed after the page was shown, or its import is blocked or its download is left at its client. Load the page again; deal with what is in flight from the reason's link. |
| "No air date is known for it." | Select **Search anyway**, or wait until the provider gives a date. |
| A folded season shows only **Show the episodes of season 3** when you unfold it | The page could not fetch the season's episodes: the browser does not run scripts, or Axis did not answer. Select the link; it opens the page with that season unfolded. |
| Your browser's find does not find an episode on the series' page | The episode is in a folded season, whose episodes the page does not hold. Unfold the season, then search again. |
| Season pack imported but some episodes missing | Open the series and read each episode's state. Axis searches for what is still wanted. |
| "Nothing new was queued: a search of season 1 ended a moment ago" | That search ran less than a minute ago. Read what it found on the season's line, or ask again at the time the notice gives. |
| A season search found no pack, and its episodes are searched one by one | This is expected: when no whole-season pack is acceptable, Axis searches for each wanted episode of the season by itself. |
| A season pack was grabbed although some episodes of the season have files | This is expected: the pack fills the missing episodes and replaces no file. See [Fill a season that is partly on disk](#fill-a-season-that-is-partly-on-disk). To turn this off, set the fill setting to 0. |
| "S01E06, which it was taken to fill, got no file from it" | The pack had no file for that episode alone, or the import left that file in the download: the import's page says why. Axis searches for the episode by itself. If the pack's file holds it with an episode that has a file, open that episode's releases and use **Grab it anyway** on the pack to take that file too. |
| **Grab** on a season pack sends nothing: "What it was found to fill has files now, or is not wanted" | The episodes the pack was found to fill have files now, or you stopped monitoring them. Search the season again. To replace files with the pack's, use **Grab this one** from a **Manual search**. |
| "The season changed since this list was made" beside **Grab** on a season pack | Episodes of the season got files, or lost them, since the search. The click fills what the sentence names now. To see the season as the search sees it now, search again. |
| A season pack is refused with "It holds S01E03, which has no file and is held after the migration from Sonarr" | Sonarr has a file for that episode that Axis does not see. Link that file, or select **Search now** for the episode, to end the hold. To take the pack all the same, **Grab it anyway** leaves that episode's file in the download; **Grab this one** from a **Manual search** places it. |
| A release is refused with "it is part 1 of season 2, and its name does not say which episodes that is" | Axis searches for the season's episodes one by one. If you know which episodes the part holds, use **Grab it by force** from the season's **Manual search** and tick them. See [Season packs](#season-packs). |
| A release is refused with "it names seasons 1, 2 and 4 and does not say it holds those between: a list of seasons is not matched" | Search each season. If you know what the release holds, use **Grab it by force** and tick its episodes, or choose a whole season. |
| Releases are under **Ruled out** with "its indexer says it is TheTVDB ..., another series than this one" | The indexer states another series' identifier on them. If you have checked that a release is your series, use **Grab it by force**. |
| **Not added**: "The series was not added: it was to follow TheTVDB's aired order, and ..." | Read the reason. If TheTVDB or TMDb did not answer in time, select **Try adding it again** a minute later. If TheTVDB does not list the series, select **Add it with TMDb's numbering**. The **Requests** page offers the same two buttons for an approved request. |
| **Not added**: "its episodes on disk were read under TMDb's numbering" | Add the series with TMDb's numbering. Then use **Change the episode numbering** on its page to move it to TheTVDB's aired order. |
| The add form says "The default for new series is TheTVDB's aired order, but Axis has no TheTVDB key that TheTVDB accepts" | Set a TheTVDB key and test it on **Movie and TV details**, or set the default back to TMDb. |
| "Its files cannot be deleted now:" on the page that removes a series, or a season's deletion page says "Nothing can be deleted now." | Read the reason, put it right (for example, wait for the import, or turn off **Read-only storage**), then open the page again. You can still remove the series without its files. |
| A file of the series stays after **Also delete its files** | The page and the series' history name the file and the reason. To delete it anyway, use its own page, or delete it yourself. |
| The deletion's job failed with "stopped: the disk ... cannot be written now" | Put the disk right, then select **Retry job** on the job's page. The files that went are in the recycle folder; the rest are where they were. |

## Verified

- An episode file held for its audio while the other episodes of a season
  pack are imported (the change `add-region-rule`) has run in tests only,
  with made-up episodes and no file read by ffprobe.
- Removing a series with the two buttons, **Remove, and keep its files**
  and **Remove, and delete its N files**, the notice on the list of series
  after it, and the order of the cards on the removal's page and on a
  season's page, have run in the tests only, with made-up series. They have
  not been seen in a browser yet.
- The files on no episode that go with a removed series, the job's check
  that Identify still ties each one to the series, the note on a season's
  page, and **Delete its files** for a series that Axis does not manage,
  have run in the tests only, with made-up series and files. They have not
  been seen in a browser or run on a real library yet.
- The deletion's job page in words, with the job's input folded, has run in
  the tests only, with a made-up series. It has not been seen in a browser
  yet.
- Stopping the monitoring of many episodes at once from **Wanted**, and the
  filters by reason and by series, have run in the tests only, with made-up
  series. They have not been seen in a browser yet. The box in the
  **Episode** heading, **Select all** and **Select none** have run in the
  tests and in a headless Chrome on the demo instance, with made-up
  series. They have not run on a real library yet.
- The runtime check of an episode's file, a longer file imported with a note
  and one more than 3 times as long blocked, has run in the tests only, with
  made-up files. It has not run on a real library yet.
- The **Series** box on **Wanted**, with the tabs, the reasons, the pages
  and the buttons that keep its search, has run in the tests only, with
  made-up series, and on a generated library of 1,500 series in the scale
  test. It has not been seen in a browser yet.
- Where new episodes go, in the series' own folder or in the folder that
  Axis names, has run in the tests only, with made-up series, on scratch
  folders and on small disks that the tests mount. It has not run on a real
  library yet.
- That a search, or **Grab** or **Grab it anyway** on a pack a search
  found, takes a season pack to fill a season that is partly on disk, keeps
  every file, and places files only on the episodes it fills, has run in the
  tests only, with a made-up series. So has a season pack that holds an
  episode held after a migration.
- The TV module has run against test doubles only: adding a series, its
  episodes, season packs, the calendar and its imports have not been run
  against a real indexer, client or series.
- The release parser has been audited against 21,154 real release names
  (episode titles agreed with the reference parsers in 89.8 percent of
  names).
- The pages that list series on disk have run on generated libraries only.
- That searches run on a queue of their own is checked by the tests; a
  real series with dozens of searches has not been added since.
- What needs attention, the **What you can do** box, **Search anyway** and
  the search after a new quality profile are checked by the tests with a
  made-up series; they have not been seen in a browser yet. That a new
  quality profile withdraws the searches the old one queued, that a
  running search searches again with it, and what happens on a held series
  or with the destination offline, have run in the tests only, with a test
  double for the indexer.
- **Grab it anyway** for a missing episode beside a file that Axis does not
  replace by itself, and its import, have run in the tests only, with a
  made-up series and test doubles for the indexer and the download client.
  They have not been seen in a browser yet.
- **Manual search** of a series, a season and an episode, its groups,
  sorting and filtering, **Grab this one** with its confirmation, and the
  import of a release grabbed by hand have run in the tests only, with a
  made-up series and test doubles for the indexer and the download client.
  They have not run against a real indexer or been seen in a browser yet.
- The identifier that an indexer states, used to tell two series of the same
  name apart, has run in the tests only, with made-up series and a test
  double of Prowlarr.
- TheTVDB's client ran against the real TheTVDB API on 2026-11-30: the key
  test, a search, five series, the aired order of three series (one over
  three pages), a DVD order and the lookup by IMDb identifier. Adding a series
  under TheTVDB's aired order, the default for new series and the **Not
  added** page have run in the tests only, with made-up series and a test
  double of TheTVDB.
- **Replace the download in flight with this one** has run in the tests
  only, with a made-up series and test doubles for the indexer and the
  download client. It has not run against a real download client or been
  seen in a browser yet.
- The lines of what is happening, the buttons that say their search is in
  hand, the answer to a search asked twice, the return to the row you used,
  and the **Activity** tab have run in the tests only, with a made-up series.
  That the lines change by themselves while the page is open is checked as
  far as the hub's event and the page's fragment; it has not been seen in a
  browser yet.
- That a series' page reads the episodes of the unfolded season only, and a
  folded season's when you unfold it, has run in the tests only, with a
  made-up series of 26 seasons and 1,570 episodes: the first view went from
  about 3 MB and 1,570 episode rows to about 140 KB and 60 rows. The headings'
  counts and the list of what needs attention were checked against the
  counts made from every episode, on a generated library. Unfolding a season
  in a browser, and the lines of an unfolded season changing by themselves,
  have not been seen in a browser yet.
- The waits of a quality profile for an episode, and its search on the day a
  wait ends, have run in the tests only, with a made-up series and release
  names.
- **Largest release** once for each episode of a pack or a double episode
  has run in the tests only, with a made-up series, release names and sizes.
