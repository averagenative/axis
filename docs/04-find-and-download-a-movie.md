# Find and download a movie

This page shows you how to add a movie, watch Axis search for it, read why
it chose one release, and follow the download into your library. The
example is a film called "The Lantern Keepers". Allow about 15 minutes of
your time. The download itself takes as long as your client takes.

## Before you begin

You need:

- A TMDb token, an indexer that is **Working**, a download client that is
  **Working** with its path mapped, and a **Movies** library folder on an
  online disk
  ([Connect indexers and download clients](03-connect-indexers-and-download-clients.md),
  [Add disks and library folders](02-add-disks-and-library-folders.md)).
- **Read-only storage** switched off. Open **System**, then **General**, then
  **Settings**, and find **Read-only storage** in the **Disks** card. While it
  is on, the
  download arrives at the client but Axis imports nothing, and the import's
  page says "Read-only storage is on (Settings, Storage; storage.read_only)".
  The Setup guide step **Letting Axis write** explains what changes when you
  switch it off, and what Axis never does. Do one disk at a time, and have a
  backup.
- A default quality profile. The setup step **What to download** shows the
  choice. Each profile ranks the qualities it accepts and the sizes it
  allows.

## Add the movie

1. In the box at the top of any page, leave **Search in** on its default,
   type `The Lantern Keepers` in the search box (its hint says "Search
   titles"), and press Enter. Results appear in tabs: **All**, **Movies**
   and **TV**.
2. Open the result with the right year. The title page shows its
   **Details**: original title, runtime, genres and the rest.

   ![The title page of The Lantern Keepers with the Add to Movies form: quality profile, destination, Search from, Monitored and Search now](images/04-title-lantern.png)

3. In the add form, read the lead line: "Not among your movies. Add it, and
   Axis looks for a release the quality profile accepts and sends it to a
   download client." Then choose:

   - **Quality profile**: which releases are acceptable.
   - **Destination**: the **Movies** library folder the file goes to.
   - **Search from**: when Axis may first search. A movie that is not out
     yet waits until its availability, as the setting **Search a new
     movie from** says. With **Released**, the default,
     Axis searches from the day the movie comes out to buy, rent or
     stream. See [Know when a movie counts as released](#know-when-a-movie-counts-as-released).
   - **Monitored**: Axis keeps looking for it and, if Better releases allows, for upgrades.
   - **Search now**: search as soon as you add it.

4. Select **Add to Movies**. Axis shows "The movie was added." and, with
   **Search now** ticked, "A search is queued: this page shows what it found
   once it has run."

If the form says "There is no library folder for movies on a disk that is
online, so there is nowhere for it to go," add a **Movies** root first.

### Read the search results

The search box asks each kind of title at once, so a search takes as long as
the slowest service it asks, not the sum of them. Movies and TV come from
TMDb. Books, when the Books module is on, come from Hardcover or Open
Library, which can be slower. Music, when the Music module is on, shows the
artists and albums that Axis has stored, and asks MusicBrainz for artists
only when an administrator presses Enter or chooses **All** or **Music**:
it is never asked in the background, nor while you type. See
[Find and download music](39-find-and-download-music.md).

- **Movies**, **TV** or **Books** in **Search in**, or the matching tab:
  Axis waits for that kind alone and shows it as soon as it answers. It
  also asks the other kinds in the background, so the tab you select next
  is ready. Until Axis knows how many titles a kind has, its tab shows the
  name without a number.
- **All**: the **Movies** and **TV** sections appear first. While Axis
  waits for the books, the page shows "Looking for books." in the place
  where the **Books** section goes, and the section replaces it when the
  answer comes. If the books don't come, select **Open the tab**.
- Each kind's results start with **In your library**: the titles you have a
  file of. The others follow under a heading such as **Other movies**. When
  you have none of them, neither heading is there. The card of a book or an
  album that Axis manages opens its page in **Books** or **Music**. The card of
  a series that Axis manages, or lists because its episodes are on disk, opens
  its page in **TV**. Those pages link back to the results. Any other card,
  including every movie's, opens the title page.
- If a service doesn't answer in time, its section says so, and shows the
  results Axis saved earlier, with the date. The other sections are not
  held back.
- Without htmx (a browser with scripts switched off), **All** waits for
  every kind and shows them together. The kinds are still asked at once.

#### Search your library only

To see only the titles that you have a file of, select **In your library
only** under the tabs. It works in **All** and in the tab of each kind:
movies, series, books, and albums with their artists.

With the switch on, Axis asks no other service, so nothing outside your
server can slow the search down or make it fail. It also finds titles while
no TMDb token is set.

- The tabs and the search box keep the switch until you select it again, or
  until you search from another page. A new search starts with it off.
- The page's address holds the switch, so you can bookmark a search of your
  library.
- Each kind lists the first 60 titles that match. When there are more, a
  link below them opens the kind's own page with the same words in its name
  filter.
- A title that you follow, but have no file of, is not shown. To find it, use
  the name filter of the kind's page.

### Add several movies from a list

The search results and the **Discover** pages have an **Add to Movies**
button on each card. To add several movies in a row:

1. Above the list, in the bar that reads **New movies go to**, choose the
   **Movies** folder and, after **with**, the quality profile. A folder on a
   disk that Axis cannot write to now is listed but cannot be chosen.
2. Select **Add to Movies** on each card you want. Each card's **Add with
   options** line shows the folder and profile its **Add to Movies** uses.

Your choice applies at once to every card on the page. Axis keeps it for
your account, so the next visit uses it too. To add one movie another way,
select **Add with options** on its card: its page opens with your choice selected,
and what you choose there is used for that movie only. Without a browser
that runs scripts, select **Save as my defaults** after you choose.

A folder on a disk that is offline or mounted read-only is listed with the
reason and cannot be chosen, in the bar or on a title page. If the folder you
chose becomes one of these, the bar says so and **Add to Movies** uses the
default folder until you choose again.

After **Add to Movies** or **Hide from Discover**, the page comes back to the same list,
with the same tab and filters, at the card you used. The notice there names
the movie, for example "Added The Lantern Keepers (2023) to Movies." The
title page you open from a card has a link back to the list at that card.
On a phone, the bar stays just under the search box while you scroll.

### Find a movie that is out to buy or stream

The **Discover** page for movies has these lists: **Popular**, **Trending
this week**, **Released**, **In cinemas**, **Coming soon**, **Top rated** and
**Recommended for you**. A movie that is in cinemas or coming soon often has
no release to download yet. To find one that you can download now:

1. Open **Media**, then **Discover**.
2. Select **Released**. It lists the movies that came out to buy, rent or
   stream in the last four months, in the TMDb region set in **Settings**,
   under **Movie and TV details**, the most popular first.

**Released** leaves out a movie that was first released more than two years
ago, so that a new disc of an older movie does not fill the list. The TV page
has no **Released** list: TMDb does not record when a series comes out to buy
or stream.

**Released** is TMDb's list, made from TMDb's release dates for your region.
Axis decides by its own rule when it searches for a movie (see [Know when a
movie counts as released](#know-when-a-movie-counts-as-released)). The rule
uses the same kind of date, so a movie on **Released** is usually one that
Axis searches for at once. In rare cases the two differ, and the movie's page
says **Not available yet**:

- TMDb used a date to buy or stream for the list, but the movie's own record
  in Axis does not have one yet. Axis then assumes 90 days after the first
  release, and the line under the state says so. Axis reads the movie's
  record again within a day, and the state changes when the date arrives.
- The movie's own record has other dates than the ones TMDb used for the
  list.

To search for such a movie now, open its page and, under **Settings for this
movie**, set **Search from** to **In cinemas**.

### Choose the languages of a Discover list

TMDb ranks **Popular** and the other lists by popularity in the whole world,
so a film that is a hit in one country can stand near the top for people who
will never watch it. Axis therefore shows each list of TMDb in the languages
that your installation wants first, as **Region and language** says
([Choose your region and languages](01-install-and-look-read-only.md#choose-your-region-and-languages)).
When it wants none, Axis shows the languages that your browser asks for. A
title counts by its original language, not by the language of the title that
you read.

1. Open **Media**, then **Discover**, and select a list such as **Popular**.
2. Read the **Original language** box in the filters. It is set to the
   installation's languages, for example **English (this Axis's choice)**.
   An installation that wants no language shows your browser's languages
   instead, for example **English (your browser's)**, or **English, French
   (your browser's)** for a browser that asks for English, then French.
3. To see other titles, choose **Every language** or one language by its name,
   and select **Apply the filters**. The box offers the languages that the
   stored list holds, so a language that has no title on the list is not
   there.

The list tabs, the page links and the way back after **Add to Movies** or
**Hide from Discover** keep your choice. Axis does not remember it for your
next visit: the box starts again at the installation's languages, or your
browser's. To show Discover in other languages than **Region and language**
by default, set **Languages Discover shows first** in the **Discover** card
of **Settings**. The request portal is not changed by these settings: its
lists show the languages that its viewer's browser asks for. The line
"Showing 1 to 20 of 45 movies." counts the titles that are shown. A title
whose original language TMDb does not give is always shown.

The filter applies to the lists that TMDb gives: **Popular**, **Trending this
week**, **Released**, **In cinemas** (**On the air** for series), **Coming
soon** and **Top rated**. It does not apply to **Recommended for you**, to
search, or to a title's own page.

If your browser asks for no language that Axis can use, there is no filter and
the box offers **Every language** only. If the filter leaves a list empty, the
page says which language it filtered by and offers **Show every language**.

Axis keeps five pages of each list, 100 titles, because the filter leaves
fewer. Open **Settings** and find **Pages kept of each Discover list** to
change that. An installation that changed the number keeps its own. Each page
costs one request to TMDb each time Axis fetches a list, and Axis fetches a
list again once it is 12 hours old by default.

### Get lists for your country

Two settings decide what the lists hold for you. Both follow **Region and
language** until you set them on their own
([Choose your region and languages](01-install-and-look-read-only.md#choose-your-region-and-languages)):

- **Region (TMDb)**, in **Settings** under **Movie and TV details**, names the
  country. It is two capital letters, and `US` by default. Axis sends it with
  the movie lists, except **Trending this week**: it decides what is in
  cinemas, what is coming soon and what came out to buy, rent or stream in
  that country. The lists of series have no country.
- **Language (TMDb)**, in the same card, is the language that titles and
  summaries are written in, `en-US` by default. It does not choose which
  titles are listed.

Popularity itself is worldwide: TMDb has no list of what is popular in one
country. That is why Axis filters the lists by the original language of each
title, as the previous section says. Together, the region and the language
give a feed for a viewer in one country.

### Know when a movie counts as released

With **Search from** set to **Released**, the default, Axis searches for a
movie from the day it comes out to buy, rent or stream:

- Axis uses the first digital or disc release date that TMDb gives for your
  region (set in **Settings**, under **Movie and TV details**). If TMDb has
  none for your region, Axis uses the first one in any country, because a
  release from another country's shop can be downloaded as well. The title
  page shows this date as **Out to buy or stream**.
- If TMDb gives no such date, Axis assumes 90 days after the movie's first
  release, which is usually in cinemas. The movie's **Settings for this
  movie** card says so, for example "Not known: Axis assumes 90 days after
  the cinema, 2031-05-17".
- Axis never waits longer than those 90 days. If the date to buy or stream
  is later, Axis searches from the 90 days.

While a movie waits, its state is **Not available yet**, and the line under
it says which date counts, for example:

- "Not searched for before 2031-03-04: it is out to buy or stream then
  (TMDb)."
- "Not searched for before 2031-05-17: no date to buy or stream it is known,
  so Axis assumes 90 days after the cinema."

TMDb can add a date to buy or stream at any time, often shortly before that
day. For the first 90 days after a movie's first release, Axis reads its
record every day until such a date has come, so a new date counts within a
day. To change the 90 days, open **Settings** and change **A
movie counts as released this long after its first release date**. With
**Search from** set to **In cinemas** or **Announced**, the date to buy or
stream does not matter.

### Find more movies like one you have

To go from a movie you like to others like it, open the movie's page and
find the **More like this** card. It lists up to 12 movies that TMDb
recommends for that movie, as cards like those of **Discover**. A movie you
already have shows its state, and its card opens its page. On the others,
**Add to Movies** adds the movie in one step and comes back to the card, and
**Add with options** opens its page. The first time you open a movie's page,
the card says "Axis is asking TMDb what is like this movie." and the movies
appear a moment later. Axis keeps them for a week, so later visits ask TMDb
nothing. The card works even when **Recommended for you** is turned off in
Settings. If TMDb recommends nothing for the movie, the card says so.

## Read what Axis decided

On the movie's page, a state badge says where the movie stands. The states
are **Not available yet**, **Wanted**, **Searching**, **Downloading**, **To
import**, **In library**, **Upgrade wanted** and **Needs attention**. A
line under it says why, for example "Searching the indexers." or "Downloading
at Torrents."

The **Releases found by the last search** card keeps every release Axis
considered:

1. Read the line above the table: "Last search ..., on adding. 18 found; 3
   accepted". It names who asked for the search and how many releases
   passed.
2. In the table, each row is one release with its **Quality**, **Size**,
   **Found at** (the indexer, and the number of seeders or the age) and a
   **Verdict**:

   | Verdict | Meaning |
   | --- | --- |
   | **Grabbed** | Axis sent this release to the download client. |
   | **Accepted, rank 1** | The profile accepts it. The number is its rank. The lowest rank is the best. |
   | **Rejected** | The profile does not accept it. The reasons are listed under the release name. |
   | **Ruled out** | A safety rule excludes it, whatever the profile says. |
   | **Blocklisted** | A download of it failed earlier, a person blocked it, or its download held a program, so Axis does not try it again. |

   The profile ranks accepted releases by its order of qualities first.
   The exception is a torrent whose indexer reports 0 seeders: it ranks
   after every other accepted release, whatever its quality, so Axis takes
   it only when nothing above it can be downloaded. A torrent whose seeders
   are not known is ranked as usual.

3. For a release you disagree with, select **Grab** on an accepted one, or
   **Grab it anyway** on a rejected one. **Grab it anyway** sends it as a
   grab by hand. Axis records the choice.

   An indexer gives a release only for fifteen minutes after its search.
   After that, the card shows no **Grab** or **Grab it anyway**: it says
   when the search ran and that its releases can no longer be grabbed, and
   offers **Search again now**. Grab from the new list. If you select a
   button on a page you left open past that time, Axis sends nothing and
   brings you back to the releases with "Not grabbed: the search that found
   it has expired."

Use these controls on the same page:

- **Search for this movie** searches again. After a search that found
  nothing, the button reads **Search again now**, and the line under the state
  says when Axis searches again by itself.
- **Give up on this download** puts the release on the blocklist, removes it
  from the download client, and looks for the next best. Select **Yes, give
  up on this download** to confirm. The client deletes the download's files,
  with one exception: when a torrent's client says that the torrent is in a
  library folder (someone moved it there in the client), Axis removes the
  torrent from the client and leaves its files. The **Downloads** page then
  says "Files left at the download client: ..." for that download. The same
  applies to **Block and search again**, to a download that fails, to
  **Remove** on the **Downloads** page, and to a torrent that Axis removes
  from its client after its import.
- The **Blocklist of this movie** card lists what Axis does not try again,
  and how each release got there. **Fake release** marks a release whose
  download held a program: Axis blocked it by itself (see [Fake
  releases](05-imports-leftovers-and-cleanup-jobs.md#fake-releases)).
  Select **Unblock** for one entry, or **Clear the blocklist**. To add a
  release yourself, see
  [Block a release you do not want](#block-a-release-you-do-not-want).
- The **Settings for this movie** card holds the **Quality profile**,
  **Destination**, **Search from** and **Monitored**. Select **Save** to keep
  a change. **Remove this movie** is last, apart from the other controls.
  It opens the page that removes the movie, with or without its files (see
  [Remove a movie](#remove-a-movie)), as **Remove** does at the end of the
  row of buttons under the movie's state.
  **Movie settings**, the first button of that row, leads to the card.

When you change the quality profile, Axis searches for a monitored movie
again at once with the new profile, if the movie is still wanted under it.
The notice after **Save** says so, or says why nothing was searched for. A
change of destination alone searches for nothing.

### Put right a movie that needs attention

When a movie needs attention, the line under its state says why, and a link
beside it leads to what you can do. The **What you can do** box sits under
the state. It offers what fits the reason:

- Every release was rejected by the profile: select **Grab it anyway** to
  take the release (when there is only one), or choose a profile under **Use
  another quality profile for this movie**. Each profile is marked with what
  it makes of the releases found: "accepts this release", or "rejects it"
  with the reason. The first other profile that accepts is chosen. Select
  **Use this profile and search again**. Axis saves the profile, searches
  again, and comes back with a notice that names the new profile. To change
  the limits of the profile itself, follow the link to its page.
- Every acceptable release failed before: take one off the blocklist, or
  clear it, and search again.
- No indexer or no download client: follow the link to the **Indexers** or
  **Download clients** page, then select **Search for this movie**.
- No destination, or the profile cannot be used: choose another in
  **Settings for this movie**.

On the **Movies** list and on **Wanted**, the reason of a movie that needs
attention is a link to that box. The dashboard names the most common reason
after the count.

### Stop monitoring many movies at once

Sometimes you no longer want Axis to look for movies that need attention,
for example several old movies that no indexer has. You can stop
monitoring them from **Wanted** instead of opening each one. An
administrator does this:

1. Open **Media**, **Movies**, **Wanted**, and select the **Needs
   attention** tab.
2. To see the movies of one reason only, select the reason in the row under
   the tabs, such as **Every acceptable release failed**. Each reason shows
   how many movies it has.
3. Tick the movies you want to stop, and select **Stop monitoring the
   selected**. To tick or untick every movie on the page at once, use the
   box in the **Movie** heading or the links **Select all** and **Select
   none** above the list. When you chose a reason, you can select **Stop monitoring
   all N that need attention for this reason** instead. N is the number of
   movies the page listed, at most 500.

Axis checks each movie again when you post the form. It changes only a
movie that still needs attention, and with the second button only one that
still needs attention for the same reason. The change is the same as
clearing **Monitored** in **Settings for this movie**: the movie's history
says "Changed by *your name*: not monitored." Axis comes back to the list
with a notice that says how many movies it changed, how many it left, and
why. For example: "2 movies are no longer monitored: Axis does not search
for them by itself. Each change is in its history with your name. 1 was left
as it was: 1 needs attention for another reason now." The count on **Needs
attention** follows within seconds.

A movie that is not monitored no longer needs attention for a reason about
finding it: no destination, a quality profile that cannot be used, or what
its last search found. It is listed as **Wanted** with "Not monitored".
What is in flight still needs attention, because only a person can end it:
an import that is blocked, or a download left at its client. Those rows
have no tick box. To look for a movie again, select **Monitored** in
**Settings for this movie**.

A user who is not an administrator sees the list without the tick boxes and
the buttons.

### Search by hand and choose a release

A manual search asks every indexer now and lists everything it finds. It
grabs nothing by itself: you choose. It does not change the movie's state or
when Axis searches by itself, and it runs even when the movie is not out yet
or is in the library already.

1. On the movie's page, select **Manual search**, beside **Search for this movie**.
   Axis opens the movie's **Manual search** page. While the search runs, the
   page says so and shows the results when they are in. If the page does not
   change by itself, select **Reload this page**.
2. Read the releases. They are in four groups:

   | Group | What it holds |
   | --- | --- |
   | **Acceptable under the profile** | Releases the profile accepts, best first. A torrent with no seeders comes last. |
   | **Rejected by the profile** | Releases the profile rejects, each with its reasons. |
   | **Not what this search asked for** | Releases of this movie that the automatic rules do not take. |
   | **Ruled out** | Another movie, not certainly this one, a sample, an archive, or a release on the blocklist. **Grab this one** does not take these. Where the rule is only about the name, you can grab the release by force (see the next section). |

3. To change the order, select a link after **Sort**: **Size**, **Age**,
   **Quality**, **Indexer** or **Seeders**. To show the releases of one
   indexer or one kind, select its link after **Indexer** or **Kind**. For
   example, to pick a Usenet release, select **Usenet** after **Kind**. The
   **Found at** column names the indexer and the kind (**Usenet**, or
   **Torrent** with its seeders), and its heading sorts by indexer. The order
   and the filter apply in every group. **Ruled out** is folded when it holds
   more than 20 releases and another group lists a release. It is open when
   it is all that the page lists, and when you choose an indexer or a kind.
4. Select **Grab this one** on the release you want. A confirmation page
   says in one sentence what happens, for example "Grab ... (WEB-DL 1080p)
   by hand for the movie, with the quality profile Small 1080p set aside."
   It also names any file in the library that the release replaces, and
   says whether that is an upgrade or a downgrade.
5. If the release is not better than the file in the library, tick
   **Replace ..., which this release is not better than**. Without the tick,
   Axis sends nothing.
6. Select **Grab this one by hand**. Axis sends the release and records that
   you chose it by hand.

The import of a release you grab by hand does not refuse it for the
profile's rules. It still checks that the file is this movie, and it
replaces a better file only when you ticked the box for that file. A
release the profile accepts, grabbed with **Grab**, is imported by the
profile's rules as before. An indexer gives a
release only for a while after its search, about fifteen minutes. After
that, select **Manual search again** before you grab one.

Only an administrator can search by hand and grab. Other accounts see the
list and the reasons. The movie's **Releases found by the last search** card keeps the last automatic
search, and its link **The last manual search**
leads to this page.

### Replace a download in flight

Axis downloads one release of a movie at a time. When a release of the movie
is downloading and you find a better one on the **Manual search** page, you
can replace the download with the release you chose.

1. Select **Grab this one** on the release you want (or **Grab it by
   force**, for a release that Axis cannot match by its name). The
   confirmation page has a card, **A download is in flight**. It names the
   release that is downloading, its download client and how far it is.
2. Tick **Replace the download in flight with this one**.
3. Tick any other box that the page asks for, then select **Grab this one by
   hand** (or **Grab it by force**).

Axis then does the following, in this order:

1. It makes every check of the new grab that it can make first. If one
   fails, for example a box that is not ticked or a destination disk that is
   offline, nothing changes and the download continues.
2. It ends the download in flight and asks the download client to remove it
   with its data. The movie's history says who replaced it, and with which
   release.
3. When nothing of the old download is left at the client, it sends the
   release you chose.

The release you replaced is not put on the blocklist, so a later search can
take it again. Replacing starts no search.

The page does not offer the replace in these cases, and says why:

| What the page says | What to do |
| --- | --- |
| "... has arrived and waits for its import. Resolve the import first." | Select **Open its import**. A download that has completed is not replaced. To get rid of it, use **Block this release and delete its files** or **Delete its files only** on the import's page (see [Imports, leftovers, and cleanup jobs](05-imports-leftovers-and-cleanup-jobs.md)). |
| "A release ... is being sent to the client right now. Try again in a moment." | Open the confirmation again after a few seconds. |
| "Axis is still removing an earlier download ... from the client. Nothing is grabbed until it is gone." | Wait. Axis asks the client again every minute. If it does not go, remove it in the client. |
| "This very release is the one in flight" | Nothing: the release you chose is the one that is downloading. |
| "This release is the same torrent as the one in flight ..." | Nothing: another indexer lists the torrent that is downloading. |
| "... and another download of the movie is still at a download client ..." | Select **Open the Downloads page** and remove that other download first. Axis grabs nothing for the movie while it is there, so a replace would end your download and send nothing. |
| "It is on the blocklist ..." or "A fixed rule rules it out ..." | That rule still applies. A release that Axis does not let you grab is not offered as a replacement. |

After you confirm, one of these can happen instead of the replace:

| What the page says | What happened | What to do |
| --- | --- | --- |
| "The download in flight changed after you opened this page ..." | The download arrived, or another grab took its place, while the page was open. Nothing was ended and nothing was sent. | Read the page again. It shows what is true now. |
| "... is not replaced. Its client could not be asked where it is: ..." | The download is a torrent, and its client did not answer, or part of the client's list could not be read. Nothing was ended and nothing was sent. The download continues. | Try again when the client answers. |
| "... is not replaced. Axis does not ask the client to delete it: ..." | The download is a torrent, and its client says that its files are in a library folder, or in a place that none of the client's path mappings reaches. Nothing was ended. | Remove the torrent in the client yourself, or add a path mapping for the folder the client downloads to, on the client's page. |
| "... was ended, but it is still at its client. ... Nothing was sent." | The client answered at first, then did not remove the old download. Axis keeps asking it every minute, and grabs nothing else for the movie until the download is gone. | When it is gone, grab the release again from the manual search, or leave the movie to the next search. |
| "The download in flight ... was removed, but this release could not be sent: ..." | The old download is gone, and the indexer or the client did not give or take the new release. Nothing is downloading for the movie now. | Choose another release. If the movie is monitored, the next scheduled search also looks for it. If it is not monitored, nothing searches for it until you do. |
| "... was removed, and a search grabbed ... for the movie in the same moment." | A scheduled search took a release between the two steps. Only that one download was sent. | Replace that download from the manual search if you want another release. |

For a torrent, Axis asks the client where the torrent's files are before it
asks the client to delete them. A torrent that someone moved into a library
folder in the client is never deleted through this page.

If the old download could not be removed at first, and it then finishes at
the client in a library folder, Axis stops asking the client and leaves the
download there. Axis does not import it. The **Downloads** page shows it
under **Finished lately** with "Left at the download client: It was to be replaced,
could not be removed ...", and the movie's history says the same. Remove the
torrent in the client. The movie is no longer in flight, so it can be
grabbed again.

Only an administrator can replace a download.

### Block a release you do not want

To keep Axis from taking a release, put it on the movie's blocklist
yourself. Only an administrator can block.

- On the **Manual search** page, select **Block this release** on the
  release's row. The page comes back at that row, which now reads "On the
  blocklist (blocked by ...)" with your name. Nothing is downloaded or
  deleted.
- For a download you do not want, select **Block and search again** on its
  row of the **Downloads** page. A page says what happens before anything
  changes. Tick the box and select **Block and search again**. Axis blocks
  the release, asks the download client to remove the download with its
  files, and looks for the next best release. After a release you chose by
  hand, you choose the next one too.
- For a download whose import is blocked or waiting, the import's page says
  whether the release is on the blocklist. **Block this release and delete
  its files** does what **Block and search again** does, and deletes the
  download's files. **Delete its files only** does not block the release.
  See [Imports, leftovers, and cleanup
  jobs](05-imports-leftovers-and-cleanup-jobs.md#delete-a-download-you-do-not-want).
- For a file that is in the library already, select **Block this release**
  on the file's row of the movie's page. Axis only blocks the release for
  the future. The file, its link to the movie and everything else stay as
  they are. To replace the file, search for the movie afterwards.

A release you block is blocked by its name from every indexer, and by its
hash when it is a torrent. A release that failed is blocked only from the
indexer it came from. A fake release, whose download held a program, is
blocked like a release you block. The **Blocklist of this movie** card says
how each entry got there: **Failed**, **Blocked by** a person, **Download
given up on by** a person, or **Fake release**. To undo a block, select
**Unblock** on its entry.

### How Axis tells two movies of the same name apart

Axis reads a release's name to decide whether it is your movie. It compares
the name with your movie and with every other movie of that name that Axis
knows, including the movies that a title search showed you. Two movies of the
same name and year, for example two films called *The Tin Meridian* (2026) in
different languages, fit the same release name.

Many indexers also state the movie's IMDb or TMDb identifier on each
release. Axis uses that identifier as follows:

| What the indexer states | What Axis decides |
| --- | --- |
| Your movie's identifier, on a name that fits more than one movie | The release is your movie. Its line says, for example, "its indexer says it is this movie (IMDb tt0900001), and that decided it". |
| Another identifier of the same kind | The release is another movie. Its reason names the identifier, the other movie when Axis knows it, and your movie's identifier. |
| No identifier, or only a kind that your movie has none of | Axis decides by the name alone, as before. |

Axis reads the name first. An identifier never makes a release whose name
reads as another movie, or as no movie, into yours, and every other rule
still applies: a sample, an archive, a program, the blocklist, and the
quality profile. Only an identifier on the release counts. That Axis asked
the indexer by the identifier does not, because an indexer can ignore a
parameter that it does not support. A release that a search stored keeps the
verdict it got; search again to have it judged anew.

### Grab a release that Axis cannot match by its name

Sometimes the right release is under **Ruled out**. When its name fits more
than one movie that Axis knows and the indexer states no identifier of your
movie, when the name reads as another title or another year, or when no
title can be read from it, Axis does not guess, and no search takes the
release. If you have checked the release yourself, you can grab it by
force.

1. On the movie's **Manual search** page, find the release under
   **Ruled out**. A release you can force says "Ruled out by a fixed rule
   about its name: Axis cannot tell that it is this movie."
2. Select **Grab it by force**. The confirmation page has four parts:

   | Part | What it says |
   | --- | --- |
   | **The rule you are setting aside** | The rule in Axis's own words, for example "it could be more than one title (2 titles fit ...)". |
   | **What it is grabbed for** | The movie, and nothing else. |
   | **What happens when it has downloaded** | The file is imported as this movie without judging its name again. |
   | **What it replaces** | Each file of the movie in the library, with its quality and whether the release is better. |

3. To replace a file in the library, tick **Replace ...** for that file.
   A forced release replaces nothing that you did not tick, even when it is
   better. Without the tick for a file that would be replaced, Axis sends
   nothing.
4. Tick **I have checked that this release is ...**.
5. Select **Grab it by force**. Axis sends the release and records the rule
   you set aside, with your name, in the movie's history.

If something changed after you opened the confirmation page (a file of the
movie arrived, or another grab was made), Axis sends nothing and shows the
page again as it is now. Check it and confirm again.

Some releases cannot be forced by anyone: a sample, a password-protected
release, a name that ends in an archive's or a program's extension, and one
part of a multi-part Usenet post. Axis could not import what they deliver.
A release on the blocklist must be taken off the blocklist first.

The import of a forced release still checks that the file is a video that
can be read and that its runtime is close to the movie's. If a check fails,
the import is blocked and you decide on the **Imports** page.

### A file that is kept by hand

A file is kept by hand when you or Axis, at your request, marked it so: the
file of a forced release, a file that you linked by hand, or a file where you
selected **Keep it by hand**. A file that was brought over from Radarr or
Sonarr is not kept by hand. It says "Brought over: not upgraded
automatically", and a conversion treats it as any file. See
[Migrate from Radarr and Sonarr](16-migrate-from-radarr-and-sonarr.md#what-happens-to-your-files-later).

The file of a forced release is kept by hand. On the movie's page, the
**Files of this movie** card says "From a release grabbed by force by ..."
and "Kept by hand", and the movie's state says who keeps it. Axis does not
upgrade a file that is kept by hand: neither the scheduled search nor
**Search for this movie** grabs a replacement. You forced the release
because Axis could not tell which releases are this movie, so Axis does not
choose its replacement either.

- To let go of the file, select **Let Axis upgrade it again** beside it, or,
  while **Better releases** is **Never replace a file Axis has with another
  release**, **Stop keeping it by hand**. Axis then upgrades the file by
  the profile's rules only while **Better releases** is **As each quality
  profile says**.
- To keep it by hand again, select **Keep it by hand**.
- To replace a kept file yourself, use **Manual search** and grab a release
  by hand. Its confirmation names the file that it replaces.

Only an administrator can grab by force and change whether a file is kept.

### Say by hand which files are a movie's

Sometimes a file on disk is linked to the wrong movie, or to none because
Axis could not match its name. An administrator can put that right on the
movie's links page. Only the link changes. Changing a link never moves,
renames, or deletes the file on disk. To rename the file afterwards, see
[Give a linked file the import's name](#give-a-linked-file-the-imports-name).

1. Open the movie's page and select **Files and links**.
2. Find the file. The page lists every video file that is linked to the
   movie, with how its link was made, and the video files in the movie's
   folder that have no link.
3. If the file is somewhere else in the library, open it on the **Library**
   page and note the number at the end of its address, for example `123` in
   `/library/file/123`. Enter that number under **A file from elsewhere in
   the library** and select **Show this file**.
4. Say what the file is:
   - To link a file to the movie, select **Link to this movie**. A file that
     is linked to another movie leaves that movie.
   - To remove a link, select **Unlink**.
   - To leave a file as it is, leave its row empty.
5. Select **Review the change**. The review shows, for every file and every
   movie that the change touches, what is linked before and after. It also
   says whether a movie that is left without a file is searched for again.
6. Select **Change the links**.

You can also start from the file. On the **Identify** page, a file that Axis
could not match has the link **Link to a movie or episode by hand**, and the
file's page in the **Library** has the same link. It shows the file's name,
folder, and size, and a form to search the movies you manage (or the series,
for a file in a TV library folder) by name. Select a result to open that
movie's or series' links page with the file already listed. Nothing changes
until you confirm there. A file that is not a video, or is not in a library
folder for movies or TV, gets no form.

When you link a file to a movie that already has a file, both files stay
linked. Axis never replaces the movie's present file by itself. The review
says that the movie then has two files, and offers a tick box for each
present file to unlink it instead. After you tick, select **Show the review
with these ticks**, check the result, and then select **Change the links**.
A movie with more than one file is judged for upgrades by its best file.

A link that you make this way is marked as made by hand and kept by hand.
Identification and imports do not move, remove, or replace it, and Axis does
not search for an upgrade. A file that you unlink stays unlinked:
identification does not link it again. The links page lists it as unlinked by
hand.

To hand a file back, select **Let Axis manage this file again** under
**Linked, kept or unlinked by hand** on the links page. A page says what
follows before anything changes:

- For a file that you unlinked, identification links it again at its next
  run if it reads the file as a movie that Axis manages.
- For a file that identification also reads as this movie, the link stays
  and Axis upgrades the file by the ordinary rules again.
- For a file that identification reads as another movie, or as none, there
  is nothing to hand back. The link stays as you made it. To give it up,
  unlink the file.

### Give a linked file the import's name

A file that you link by hand keeps the name it had, so a media server may
still read it by that name. You can give it the name that an import gives a
file of the movie.

1. On the movie's links page, under **Linked, kept or unlinked by hand**,
   select **Rename it to match its link** beside the file.
2. Read the page. It writes nothing. It shows each name and the name it
   gets: the file's, and the name of each subtitle beside it whose name
   begins with the file's name.
3. Select **Rename the file** (or **Rename the file and its subtitles**).

Only the names change. The file stays in its folder, on its disk, and keeps
its link. The new name follows **File naming** under **Settings**,
**Imports**, from the movie, the quality and release name that the link
records, and what the analysis read of the file. A name that is taken in the
folder is never replaced: the page says so and renames nothing. The page
renames nothing either while **Rename imported files** is off, while an import of the
movie is open, while a conversion of the file is under way, or when the file
has another name on its disk. The movie's history says what was renamed.

You cannot change links while an import of the movie is open or a download
for it is in progress. The review says which one to wait for.

To ask "why did it grab nothing?", read the line under the state badge and
the reasons under each release. Typical reasons are a quality the profile
does not accept, a size outside the allowed range, a release too old for
your Usenet provider's retention, or a name that does not match the movie.

## Wait for a better quality, then settle

By default Axis keeps the first file it gets for a movie (see
[Choose whether Axis replaces a file with a better release](#choose-whether-axis-replaces-a-file-with-a-better-release)).
A profile that accepts both 2160p and 1080p takes 1080p on the first day if
no 2160p release is up yet, and the movie stays 1080p. To give the better
quality time to appear, a quality profile can wait before it takes a lower
one. For example, take 2160p at once, 1080p after 14 days, and 720p after
45 days.

To add waits to a profile:

1. Open **Library**, then **Quality profiles**, and open the profile closest
   to what you want, for example **Any quality**, which accepts every
   quality best first. A built-in profile cannot be changed, so give the
   copy a name, such as `4K, then less`, and select **Copy this profile**.
2. On the copy's page, select **Edit this profile**. In **Qualities, best
   first**, each place in the order after the first has **accepted after**
   a number of **days**. The first place is taken at once.
3. Type the days: `0` for the 2160p places, `14` for the 1080p places, and
   `45` for 720p and everything below it. A place lower in the order can't
   wait fewer days than the place above it; the editor says so beside the
   place if one does. A wait goes with its place: if you move, join,
   split or remove places, each keeps its own days. When a move would put a
   place before one that waits longer, the editor raises that place to the
   longer wait and says so at the top of the form. It never reorders the
   places for you.
4. Select **Save this quality profile**, then choose the profile for the
   movie in **Settings for this movie**.

The days count from the later of two moments: when the movie became wanted
(you added it, or switched **Monitored** on again), and when it is out (the
day **Search from** lets Axis search it). A movie that you add a year
before its release starts to wait on its release day. A movie with no
release date waits from when it became wanted.

Days are counted in UTC. A wait that ends during a day lifts at 00:00 UTC
of the next day, so the day that Axis names ("accepted from 2026-12-14")
is the first day the quality is taken, for all of that day.

When you save a profile with other waits, the movies that are waiting
under it are searched again soon, and then by the new waits.

While a movie waits:

- Its state line says what it waits for, and from which day it takes each
  lower quality, for example "Waiting for 2160p: 1080p is accepted from
  2026-12-14, 720p from 2027-01-13." **Wanted movies** says the same.
- A search takes a release of a quality that it no longer waits for.
  Releases of the qualities that still wait are rejected with a reason
  such as "accepted from 2026-12-14: this profile waits 14 days for 2160p
  first". When those are all it found, the search ends **waiting**, and the
  movie stays **Wanted**: it is not one that needs attention. That holds
  even when a release that the profile takes now has failed or is on the
  blocklist: the movie takes a release from a later step, if nothing better
  comes, and no one needs to clear the blocklist.
- Axis searches for the movie again on each of those days, even if its
  searches had been spaced out to once a week.
- **Manual search** lists the waiting releases under **Rejected by the
  profile**, with that reason. To take one now, select **Grab this one**,
  as for any release that the profile rejects.

Waiting has a cost: when no better release comes, the movie arrives later.
While **Better releases** is **Never replace a file Axis has with another
release** (the default), the release that a movie settles for stays, even
when a 2160p release appears the next day. With **As each quality profile
says**, the profile's upgrade rules decide what happens after that; the
waits apply to the first release only.

If you don't want to wait, two built-in profiles settle at once:

| Profile | What it takes |
| --- | --- |
| **Any quality** | Every quality but cinema recordings, best first, then releases of unknown quality and disc images. For what is hard to find. Before 2026-11 it was called **Anything**. |
| **Small preferred** | Small 1080p releases from streaming services first, HEVC preferred, as **Small 1080p** takes. When there is none, any other 1080p or 720p release of a modest size, rather than nothing. Among releases of the same quality and score, the smaller one comes first, whatever its seeders or age, but a torrent with no seeders still comes last. A release below the profile's minimum size for its quality is never taken. Not upgraded once a file is there. |

**Small preferred** takes the smaller release first because its profile has
the option **Within a place, take the smaller release first**, in **Cutoff
and limits** on the profile's edit page. You can switch it on for a copy of
any profile. It needs the movie's runtime, so that the minimum size per
minute can keep out a release too small to be real. Without a runtime, or
for a release of unknown quality, seeders or age decide first, as usual.

## Choose whether Axis replaces a file with a better release

The setting **Better releases** decides whether Axis ever replaces a file it
has with another release. Open **Settings**, find **Quality profiles**, and
choose one of two values:

| Value | What it means |
| --- | --- |
| **Never replace a file Axis has with another release** (default) | Once a movie or an episode has a file, Axis does not search for, grab, or import another release of it by itself. This holds whatever the quality profile says, and for a proper or a repack too. |
| **As each quality profile says** | A quality profile that upgrades replaces a file below its cutoff with a better release. |

The default is **Never** for a new installation and for an installation that
you upgraded, because the setting has no stored value until you change it.
If you relied on profile upgrades, set it to **As each quality profile
says**.

While the setting is **Never**:

- A title without a file is searched for as before.
- No scheduled search, **Search now**, search after you approve a request or
  change a profile, one-click **Grab** or **Grab it anyway**, and no import
  of a grab that Axis made takes another release for a title that has a
  file. Axis has no RSS feature, so no other path exists.
- No movie or episode shows **Upgrade wanted**.
- The quality profile editor says that the upgrade rules are switched off,
  with a link, **Better releases in Settings**.
- You can still replace a file yourself. **Manual search** lists the
  releases as rejected, with the reason that Axis never replaces a file it
  has. **Grab this one** takes the release you choose, with the profile set
  aside, and its confirmation names the file that it replaces. After the
  download, the import replaces the file.

A file that is kept by hand or brought over from Radarr or Sonarr is
protected further: replacing it needs the tick that names the file. See
[A file that is kept by hand](#a-file-that-is-kept-by-hand).

## Hold a file whose audio is not in your language

A release name does not always say that a release holds only a dub. With
**Hold an import whose audio is in none of these languages** on (the
default of a new installation), Axis reads the languages of each audio
stream of the movie's file when it imports it. The file is imported when one
stream is in a language you want, or in the movie's original language (as
TMDb gives it), or when no stream says its language. Otherwise the import
waits for you with the reason, such as "Its audio is German only; you want
English.", and you decide on its page
([An import that waits for its audio](05-imports-leftovers-and-cleanup-jobs.md#an-import-that-waits-for-its-audio)).
Axis never deletes or replaces a file for this.

A quality profile can say otherwise for its titles:

1. Open **Library**, then **Quality profiles**, and open a profile of your
   own. A built-in profile cannot be changed: give a copy a name and select
   **Copy this profile** first.
2. Select **Edit this profile**, and find **Audio language at import** in
   the **Cutoff and limits** box:

   - **As Region and language says (Settings)**: the default. The languages
     you want, and the check on or off, are the installation's.
   - **Do not check**: a file of this profile's titles is imported whatever
     its audio is.
   - **Check against these languages**: choose the profile's own languages by
     name in **Languages for this profile's check**, such as **Japanese**
     in **First language** and **English** in **Second language**. They
     count whatever **Region and language** says, also when its check is off.

3. Select **Save this quality profile**. The profile's page says which it
   is under **Audio language at import**.

## Follow it to the library

The movie's page says what is happening to it under its state: a search
that is running or waiting for its turn (since when, and how many searches
are ahead of it), its download at the download client (how far it is), or, for
fifteen minutes after a search ends, what that search found. The line
changes by itself while the page is open.

**Search for this movie** cannot be selected while a search of the movie is in hand,
and reads **Searching** or **Waiting for its turn**. For a minute after a
search ends it reads **Searched a moment ago**, and the notice says when you
can ask again. **Manual search** leads to the manual search in hand
instead. After any action on the page, it comes back to the card you used,
with the notice there.

The **Activity** tab lists in plain words everything Axis is doing now, the
downloads, the work waiting for its turn, and what ended in the last hour.
The header says how many things are running and what kind they are.

1. Open **Activity**, then **Downloads**. A download shows under **In
   progress** with its **Progress**, **Speed** and **State**. When it is
   finished it moves to **Finished lately**.
2. Open **Activity**, then **Imports**. The import shows under **Waiting imports**
   or **Recent imports**. A state badge says **Importing**, **Imported**,
   **Waiting**, **Blocked**, **Dismissed** or **Files gone**. What an
   import does with the files is in
   [Imports, leftovers and your own cleanup jobs](05-imports-leftovers-and-cleanup-jobs.md).
3. When the import ends, the movie's state is **In library**. Its **Files of
   this movie** card shows the file, its library folder, its quality, and
   **How it got there**: **Moved**, **Hardlinked** or **Copied**.
4. **History** (under **Movies**) lists every step with its time: searched,
   grabbed, arrived, imported.

An administrator can take a download out of its download client on the
**Downloads** page:

1. Select **Remove** in the download's row. A page says what happens before
   anything changes.
2. To have the client delete the download's files too, tick **Also delete
   its files at the client**.
3. Tick the box that names the client, and select **Remove this download**.

When a torrent's client says that the torrent is in a library folder
(someone moved it there in the client), the page says so and does not offer
to delete the files. Axis removes the torrent from the client and leaves
its files where they are. The notice says so, and the download's line under
**Finished lately** reads "Files left at the download client: ..." with the
reason. A torrent in the client's own download folder, and one at a place
that no path mapping of the client reaches, is deleted by the client when
you tick the box.

If you use Plex or Jellyfin, Axis can ask it to rescan the one folder the
import changed. The Setup guide step **Media servers (Plex, Jellyfin, Navidrome)** connects one.

## Sort a list and jump to a letter

Open **Media**, then **Movies**, then **All**. The list starts in order of
title. The pages **All** of **TV**, **Books** and **Music** work the same way.

To change the order, select a link after **Sort**, in the row of the views:

| Order | What comes first |
| --- | --- |
| **Title** | A to Z. A leading "The" or "A" counts, so "The Amber Quay" is under T. |
| **Artist** (**Music** only) | A to Z by artist, then by year, then by title. An artist is where the **Artists** page has it. |
| **Author** (**Books** only) | A to Z by author, then by year, then by title. A book is under its first author's name as Axis shows it, first name first. |
| **Recently added** | What came into your library last, not what you followed last. What has no file yet comes at the end. |
| **Release date** | The newest, to the day: a movie or an album by its release date, a series by the day its first episode aired, and a book by its publication date. When Axis has only the year, the title counts as released on January 1. What has neither comes at the end. |
| **Oldest release** | The same dates, oldest first. What has no date comes at the end here too. |
| **Size** | What takes the most space on your disks. |

In order of title, artist or author, a row of letters stands above the list.
Select a letter to open the page where it begins. A letter with nothing under
it is dimmed and can't be selected. **#** opens the first entry that begins
with a digit, a sign or a letter of another alphabet. A letter with an accent
counts as the plain letter.

The letters follow the tab and the filters you are in: they cover only
what the list shows. In long lists the server's own rules of order decide
where accented letters and other alphabets go, so some of those entries can
stand further down than their letter's page.

The page's address holds the order, the view, the tab, the filters and the
page, so you can bookmark it. Axis also remembers the last order and view you
chose, for your account and for each of the four lists.

"Recently added" goes by when Axis first recognized or filed a file that is
there now. When you replace every file of a title, it counts as added
again. For a book in a Calibre library, the date is when Axis first saw the
book's files there or last saw them grow. The **Added** column of the movie
and TV tables is another date: when the title was added to the list.

## Filter a list

Above each of the four lists stands a row of filters. Fill in one or more,
then select **Filter**. A title has to fit all of them.

| Filter | Where | What it finds |
| --- | --- | --- |
| **Filter by name** | All four | Titles with these letters in their name. In **Books** and **Music**, the author's or artist's name counts too. |
| **Any genre** | **Movies** and **TV** | Titles of the genre you choose, as TMDb or TheTVDB names it. |
| **Author** | **Books** | Books with an author whose name contains what you type. |
| **Series** | **Books** | Books of a series whose name contains what you type. |
| **Artist** | **Music** | Albums credited to an artist whose name contains what you type. |
| **Any decade** | All four | Titles whose year, as their card shows it, is in that decade. |

For example, to see the dramas of the 1990s that you have, open **Movies**,
select the tab **In library**, choose **Drama** and **1990s**, and select
**Filter**.

- A line under the filters says what the list is filtered by. To go back to
  the whole list, select **Clear filters** there. The tab, the order and the
  view stay.
- The tabs count the titles that fit the filters.
- The orders, the letters, the views and the pages keep the filters. The
  address holds them, so you can bookmark a filtered list. Axis doesn't
  remember them: the list you open from the menu is whole.
- **Books** and **Music** have no genres, because Axis doesn't store any for
  them. The genre of a movie or a series appears once Axis has read its
  details.
- The **Wanted** pages of **Books** and **Music** have the name filter only.

## Where the movie's file goes

When Axis imports a movie's file, it puts the file in the movie's own folder
on disk. Axis makes a folder of its own name, such as `Hearth (1995)
{tmdb-6001}`, only for a movie that has no folder yet. A movie that you
brought over in a folder of another name keeps getting its files in that
folder, so its subtitles, pictures and `.nfo` files stay beside its video.

For example, if your **Movies** library folder holds
`Hearth 1995 Remastered/Hearth.1995.WEB-DL.1080p.mkv` and a better release is
imported, the new file goes to:

```text
Movies/Hearth 1995 Remastered/Hearth (1995) {tmdb-6001} [BluRay 1080p][DTS-HD MA 5.1][x264]-GRP.mkv
```

The old file goes to the recycle folder of its disk, as for any replacement.

Axis finds the movie's own folder as follows:

- If the movie has a file on disk, the folder that holds it. If its files are
  in several folders, the folder that holds the most of them. If two folders
  hold as many, Axis prefers a folder whose name is not the one Axis gives
  the movie, then the folder that holds the most recently changed file, then
  the folder in the library folder that you added first, and then the first
  name in byte order.
- If the movie has no file on disk, the folder that held its last file. That
  is the file that you deleted with **Delete this file** or **Delete and
  search for a replacement**, the file that an import replaced, or the file
  that a scan found missing, whichever was last.
- If Axis knows of no last file, the folder that identification linked to
  the movie.
- The file always gets the name Axis gives it. Only the folder is the
  movie's own.

Axis replaces no file because of this. It only decides where a file that is
imported anyway goes. See
[Choose whether Axis replaces a file with a better release](#choose-whether-axis-replaces-a-file-with-a-better-release).

Axis does not use the movie's folder in the following cases, and puts the
file in the folder that Axis names instead:

- The movie's file lies directly in the library folder, in no folder of its
  own.
- The folder is inside another folder of the library folder, such as
  `Collection/Hearth 1995`.
- The folder also holds a file of another movie or of a series, or
  identification linked it or something in it to another title.
- The folder's name carries the identifier of another title, such as
  `{tmdb-6002}` for a movie whose TMDb number is another.
- The folder's name is not valid UTF-8, or Axis cannot write it exactly.
- The folder is in a library folder that is not for movies.
- The folder is gone from the disk, or is a symbolic link now. Axis does not
  make a folder again that was removed.

The movie's folder can be in another **Movies** library folder than the one
the movie's **Destination** names, on another disk. Axis uses it only when
that disk can take the file now: it is online and not mounted read-only, and
it has room for a copy of the download with **Free space to keep when
copying** to spare. Axis also does not copy a file to that disk when the
download is on the disk of the movie's **Destination**, where the import
would rename or hardlink it instead. In each of these cases, the file goes to
the folder that Axis names, in the movie's **Destination**.

Once an import has placed the file, a later run of the same import finishes
in the same folder, even if the movie's files point to another folder by
then. If that disk cannot take the file, for example because it is mounted
read-only, the import waits until it can.

The import's page says where the file went and why, in one sentence, and so
does the movie's history. For example:

- "Imported into the movie's own folder Hearth 1995 Remastered, the folder of
  its file on disk."
- "Imported into the movie's own folder Hearth 1995 Remastered, where its
  last file was before it went into the recycle folder."
- "Imported into Axis's own folder for the movie, Hearth (1995) {tmdb-6001}:
  its file lies directly in the library folder, in no folder of its own."

The page says nothing about the folder when the movie had no folder, or when
its folder is the one that Axis names.

Axis moves no file that is already in the library. A movie whose files are
in two folders stays in two folders.

## Remove a movie

Only an administrator can do this. Removing a movie deletes none of its
files unless you press the button that says so.

1. On the movie's page, select **Remove**, the last button under its state.
2. Read the page. It writes nothing. It has three cards, in this order:
   **What is deleted: N files (size) in folder**, with the files that go if
   you delete them; **Remove this movie**, with the confirmation and the
   buttons; and **What stays**, with the files that stay and why and the
   other files in the same folder.
3. Select **Yes, remove this movie**.
4. Select one of the two buttons. Each one says what it does:
   - **Remove, and keep its files**: Axis forgets the movie, its searches,
     its blocklist and its monitoring, and touches no file. While its file
     is on disk and identification recognises it, the movie stays in
     **Movies** as **In library**, not managed.
   - **Remove, and delete its N files**: Axis forgets the movie in the same
     way and deletes the files that the page lists. This button is red. It
     is missing when Axis cannot delete the files now, and the page says
     why.

With the files, Axis removes the movie at once and starts a job that moves
the files. The list of movies opens with a notice: "Hearth (1995) was
removed. Its 2 files are being deleted (they wait in the recycle folder for
2 days)." The notice links to the job, which shows how far it is. The
job's page says in words what was asked and, once the job ends, what was
done: see
[The deletion's job page](07-add-a-series.md#the-deletions-job-page). The
history, under **History**, also says which files went and which stayed.

Without the files, the notice says that the files were not touched, and how
to delete one of them later: open the file from **Library**, then select
**Delete this file**.

What goes, what stays, and when Axis refuses are the same as for a series:
see
[Remove a series, or delete the files of a season](07-add-a-series.md#remove-a-series-or-delete-the-files-of-a-season).
In short:

- Each video file that Axis links to the movie goes, with the subtitle
  files beside it whose names start with the video's name. Other files,
  such as an `.nfo` file or a poster, stay.
- The files move into `.axis-recycle` at the top of their own disk, for
  the time set in **Keep files replaced by an upgrade for** (two days by
  default). Until then an administrator can put each back from
  **Duplicates**, then **Recycled duplicates**, as a file of no title,
  because the movie is gone.
- The movie's folder goes when the job ends, only if it is empty then.
- A file with a second name on its disk (a hard link), a symbolic link, a
  file in a downloads folder, and a file that is also another title's stay.
- Axis refuses while **Read-only storage** is on, a disk of the files is
  offline or read-only, an import of the movie is open, or a conversion of
  its file is under way. A download in progress is left with its client.

Removing a movie with its files does not change how Axis keeps one copy of
each movie, and Axis still never replaces a file with a better release by
itself.

## What can go wrong

| What you see | What to do |
| --- | --- |
| **Needs attention**: "Its destination library folder was removed: choose another under Settings for this movie." | Change **Destination** in **Settings for this movie**, and select **Save**. |
| **Needs attention**: "Its destination ... is on ..., which is offline: nothing is searched for or sent until it is back." | Bring the volume back. |
| The state stays **Not available yet**: "Not searched for before ..." | The line says which date counts: the day the movie is out to buy or stream, or 90 days after its first release when no such day is known. See [Know when a movie counts as released](#know-when-a-movie-counts-as-released). Wait for the date, or change **Search from** in **Settings for this movie**. |
| A search finds releases and every one is **Rejected** | Read **What you can do** under the state. Choose a profile marked "accepts this release" and select **Use this profile and search again**, or use **Grab it anyway** on a release you accept. To see every release and choose one, use **Manual search**. |
| **Grab this one** says "the search that found it has expired: search again" | Select **Manual search again**, then grab the release from the new list. |
| **Grab this one** shows **A download is in flight** | Another release of the movie is downloading. To take the release you chose instead, see [Replace a download in flight](#replace-a-download-in-flight). |
| A movie with a file is never searched for a better release, and no movie says **Upgrade wanted** | **Better releases** is **Never replace a file Axis has with another release**, the default. Set it to **As each quality profile says**, or replace the file from **Manual search**. See [Choose whether Axis replaces a file with a better release](#choose-whether-axis-replaces-a-file-with-a-better-release). |
| **Wanted** forever, last search found nothing | Check that an indexer is **Working** and that it covers movies. |
| Ticking the box in the **Movie** heading does not tick the movies' boxes | The page could not load its script library, or Axis did not answer. Select **Select all** or **Select none** above the list: each loads the page again with every box ticked or none. On a phone the heading is not shown, and these links do the same. |
| **Stop monitoring the selected** leaves a movie with "needs attention for another reason now" or "no longer needed attention" | The movie changed after the page was shown, and Axis changed nothing. Load the page again and choose again. |
| A movie that needs attention has no tick box on **Wanted** | Its import is blocked or a download of it is left at its client. Stopping the monitoring does not end that: follow the reason's link and deal with the import or the download. |
| **Wanted** with "Waiting for 2160p: ...", and releases rejected with "accepted from ..." | The quality profile waits for a better quality. Wait for the day it names, grab a release now with **Grab this one** from **Manual search**, or shorten the waits in the profile. See [Wait for a better quality, then settle](#wait-for-a-better-quality-then-settle). |
| Every release is under **Ruled out** with "it could be more than one title (2 titles fit ...)" | Another movie of the same name and year is known to Axis, and the indexers state no identifier of your movie on those releases. Use an indexer that states the IMDb or TMDb identifier, or check a release and use **Grab it by force**. See [How Axis tells two movies of the same name apart](#how-axis-tells-two-movies-of-the-same-name-apart). |
| A release is under **Ruled out** with "its indexer says it is ..., another movie than this one" | The indexer states another movie's identifier on it. If you have checked that the release is your movie, use **Grab it by force**. |
| A search job is **Failed** on the **Jobs** page | Open the job and select **Retry job**. Axis runs that same job again, with its attempts counted from the start, and lists how the earlier run ended under **Earlier runs of this job**. If another job is already searching for the movie, **Retry job** names that job and runs nothing; follow that job instead. If you do not want the job to run again, select **Dismiss**: the job stays, but **Failed** no longer lists it and the notice about failed jobs no longer counts it. See [Jobs that failed for good](19-see-what-needs-your-attention.md#jobs-that-failed-for-good). |
| The import is **Blocked** with "Its audio is ... only; you want ..." | The file holds no audio in a language you want. Open the import and select **Import anyway** to keep it as it is, or **Block this release and delete its files** to search again. See [An import that waits for its audio](05-imports-leftovers-and-cleanup-jobs.md#an-import-that-waits-for-its-audio). |
| The download is done and the import is **Blocked** | Open the import. The **What resolves it** card offers **Import anyway** (tick "I checked: it is this movie"), **Import this file**, **Assign to it** for another movie, or **Dismiss (leave the download where it is)**. |
| The import is **Waiting**: its path does not map | Add a path mapping on the client's page. |
| A new file went into a folder that Axis named, beside the movie's own folder | Read the import's page: its sentence says why Axis did not use the movie's own folder. For a disk that was read-only, offline or full, put the disk right; the next import of the movie goes to its own folder again. See [Where the movie's file goes](#where-the-movies-file-goes). |
| A movie's files are in two folders | This is expected for a movie that was split before: Axis puts each new file in the folder that holds the most of the movie's files, and does not move or merge the files that are already there. |
| "Its files cannot be deleted now:" on the page that removes a movie | Read the reason, put it right (for example, wait for the import, or turn off **Read-only storage**), then open the page again. You can still remove the movie without its files. |
| A file of the movie stays after **Also delete its files** | The page and the history name the file and the reason. To delete it anyway, use its own page, or delete it yourself. |

## Verified

- The orders of the four lists, the row of letters and the order that is
  remembered have run in the tests only, with made-up titles. They have not
  been seen in a browser or on a phone yet.
- The filters of the four lists have run in the tests only, with made-up
  titles.
- The switch **In your library only** has run in the tests, with made-up
  titles and stand-ins for the outside services, which received no request.
  It has not been used on a running installation yet.
- The language filter of the **Discover** lists, its box **Original language**,
  and the five pages kept by default have run in the tests only, with made-up
  titles and a stand-in for TMDb. They have not been seen in a browser yet, and
  the lists have not been asked of the real TMDb with them.
- Discover's first languages from **Region and language**, the audio check at
  import and the profile's **Audio language at import** (the change
  `add-region-rule`) have run in the tests only, with made-up titles, a
  stand-in for TMDb and a script that stands in for ffprobe. No real file's
  audio has been read for the check, and no real dubbed release has been
  held. The languages of the profile's own check are chosen by name in
  rows; that form was looked at in the tests only.
- The search that asks each kind at once, a search of one kind that does not
  wait for the others, and the **Books** section of **All** that arrives
  after the movies and TV have run in the tests only, with made-up titles
  and a stand-in book provider that answers slowly. They have not been seen
  in a browser yet.

- Removing a movie with the two buttons, **Remove, and keep its files** and
  **Remove, and delete its N files**, and the notice on the list of movies
  after it, have run in the tests only, with made-up movies. They have not
  been seen in a browser yet.
- The deletion's job page in words has run in the tests only, with a
  made-up series. It has not been seen in a browser yet.
- Stopping the monitoring of many movies at once from **Wanted** has run in
  the tests only, with made-up movies. It has not been seen in a browser
  yet. The box in the **Movie** heading, **Select all** and **Select
  none** have run in the tests and in a headless Chrome on the demo
  instance, with made-up movies. They have not run on a real library yet.
- One movie has been taken end to end on a real server: search, SABnzbd,
  a hardlinked import, and Plex.
- Where the movie's file goes, in its own folder or in the folder that Axis
  names, has run in the tests only, with made-up movies, on scratch folders
  and on small disks that the tests mount. It has not run on a real library
  yet.
- Imports that move the files (the default now) have run on a real server
  for one Usenet download and one torrent, on the same disk. The cross-disk
  copy path has not run on real hardware.
- qBittorrent has not run against a real client. Torznab feeds have run
  against test doubles only.
- Searching and the release verdicts have run against real indexers, as
  [the previous page](03-connect-indexers-and-download-clients.md) says.
- The waits of a quality profile, their search on the day a wait ends, and
  the built-in profiles **Any quality** and **Small preferred** have run
  in the tests only, with made-up movies and release names. The built-in
  profiles are reasoning, never compared with real indexer results.
- **Retry job** and **Dismiss** on the **Jobs** page and the queue searches
  run on have run in the tests only, with test jobs, not on a real server.
- The **What you can do** box, the profiles marked by what they accept, and
  the search after a new quality profile are checked by the tests with a
  made-up movie; they have not been seen in a browser yet.
- **Manual search**, its groups, sorting and filtering, **Grab this one**
  with its confirmation, and the import of a release grabbed by hand have
  run in the tests only, with made-up movies and test doubles for the
  indexer and the download client. They have not run against a real
  indexer or been seen in a browser yet.
- The identifier that an indexer states, used to tell two movies of the same
  name apart, has run in the tests only, with made-up movies, a test double
  of TMDb and a test double of a Newznab indexer. The defect it fixes was
  seen on a real search.
- **Replace the download in flight with this one** has run in the tests
  only, with made-up movies and test doubles for the indexer and the download
  client (a Usenet client and a torrent client). It has not run against a
  real download client or been seen in a browser yet. What qBittorrent and
  Deluge report as the place of an unfinished torrent has not been checked
  against a real client.
- The movie's line of what is happening, the buttons that say a search is in
  hand, the answer to a search asked twice, the return to the card you used,
  and the **Activity** tab have run in the tests only, with a made-up movie;
  they have not been seen in a browser yet.
- Adding several movies from a list (the bar above it, the return to the
  card, the link back from a title page) has run in the tests and in
  screenshots of the demo at phone width only. That the bar's change is
  saved without a reload has been checked as far as the server's answer.
- A torrent with no seeders ranked last has run in the tests only, with
  made-up movies and test doubles for the indexer and the download client.
  The defect it fixes was seen on a real search (issue 39).
- The **Released** list has run in the tests only, against a test double of
  TMDb with made-up movies. Its question to TMDb is written from TMDb's API
  reference and has not been sent to TMDb yet, so the movies that TMDb
  returns for it have not been seen.
