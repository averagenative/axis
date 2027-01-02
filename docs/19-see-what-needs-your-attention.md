# See what needs your attention

This page shows you how to find out, from any page, that something in Axis
is waiting for a person, and how to deal with it. Allow about two minutes.

Axis stops in a few places where only a person can decide, and some things
break in ways that Axis cannot mend. Each of these is shown on its own page.
The bell in the header gathers them, so that you do not have to look on
every page.

## Before you begin

You need an administrator account. Every notice that Axis has today is
dealt with by an action that only an administrator has, so only
administrators see the bell. Other accounts see no bell, and the page behind
it refuses them.

## Read the bell

The bell is at the top of every page, to the right of the search box. On a
phone it is in the same line as the search box and stays at the top of the
screen when you scroll.

| What you see | What it means |
| --- | --- |
| A muted bell with no number | Nothing needs attention. |
| A bell with a number | That many notices are waiting. One notice can stand for many things, for example "3 imports are blocked". |
| A number in the warning color | Something waits for you, or is worth a look. |
| A number in the danger color | At least one notice is **Not working**. |
| **99+** | There are more than 99 notices. |

The number changes while the page is open. You do not need to reload.

## Open the page

1. Select the bell. The **Needs attention** page opens.
2. Read the notices. They are in up to three groups, the most serious
   first:

   - **Not working**: something is broken, and media cannot arrive or be
     stored until it is mended. Example: "The disk Attic has been offline
     for 25 minutes."
   - **Waiting for you**: Axis stopped at a point where only a person can
     decide. Example: "3 imports are blocked: each needs a person to decide
     what to do with its files."
   - **Worth a look**: something is degraded, and the rest still works.
     Example: "The indexer Lanternfish refused its API key." while another
     indexer still answers.

   ![The Needs attention page with one made-up notice in each of the three groups, Not working, Waiting for you and Worth a look, and the bell in the header showing 3](images/19-attention.png)

3. Select the link under a notice, for example **Open the disk** or **Open
   Imports**. The page where you deal with it opens.
4. Deal with the cause there. The notice goes away by itself. You do not
   mark it as done.

## What Axis tells you about

| Notice | When it appears | Where you deal with it |
| --- | --- | --- |
| A disk is offline | After the disk has been offline for 10 minutes | The disk's page under **Library**, **Disks** |
| A disk is not recognized at its path | At once | The disk's page |
| Imports are blocked or partly done. A book's import isn't counted here: the book's own notice names it. Nor is an album's: its own notice names it. An import that waits only for its audio isn't counted either: it has a notice of its own, in the next row. | At once | **Activity**, **Imports** |
| A movie's or a series' import waits because its audio is in none of the languages you want. One notice for each title, which names it and gives the reason; more than five are one notice with their number. See [An import that waits for its audio](05-imports-leftovers-and-cleanup-jobs.md#an-import-that-waits-for-its-audio). | At once | The import's page (**Open the import**), or **Activity**, **Imports** for more than five |
| Movies need attention | At once | **Media**, **Movies**, **Wanted** |
| Series need attention | At once | **Media**, **TV**, **Wanted** |
| A book needs you: its import is blocked, or 20 searches found no release its format profile accepts. One notice for each book, which names it. | At once | The book's page, which links to its import. See [Find and download a book](29-find-and-download-a-book.md#how-axis-checks-and-files-a-book). |
| A book's file waits in an ingest folder, and the library application hasn't taken it. One notice for each book, which names it. | After **Notice when a book handed over is not taken after** (1 hour) | The book's page, which offers **Take it back**. See [Hand books to Calibre-Web-Automated](30-hand-books-to-calibre-web-automated.md#when-calibre-web-automated-doesnt-take-a-file). |
| A file that you put into an import folder waits for you: Axis found no book for it, more than one fits, its book already has a file, or Axis refused it. One notice for each file, which names it. Archives and links make none. | At once. A file that waits because the details provider doesn't answer: after a day. | The file's row on the **Import folder** page. See [Put books into an import folder](33-put-books-into-an-import-folder.md#what-stays-in-the-folder). |
| A followed series or author could not be read at Hardcover three times in a row, so Axis adds nothing new of it. One notice for each follow, which names it and says what Hardcover answered. A failure that is Hardcover's for every follow, such as Axis signed out, isn't counted. It ends at the next good read. | After the third failed read in a row that is the follow's own | The follow's own page, which offers **Read it again now**. See [When a read fails](35-follow-a-book-series.md#when-a-read-fails). |
| A followed artist could not be read at MusicBrainz three times in a row, so Axis adds no new album of it. One notice for each follow, which names the artist and says why. A failure that is MusicBrainz's for every follow, such as MusicBrainz not answering the reads of two follows in a row, isn't counted. Dismissed, it stays dismissed while the same failures go on. It ends at the next good read. | After the third failed read in a row that is the follow's own | The artist's page, at its card **Followed**. See [When a read fails](42-follow-an-artist.md#when-a-read-fails). |
| A direct source of books that is on refused its key, answered with a browser challenge, or has a host that doesn't answer as the source does. One notice for each source, which names it. It ends when the source answers again, or when you change it, switch it off or remove it. | At once | The source's card on **Book sources**. See [Get books from a direct source](37-get-books-from-a-direct-source.md#troubleshooting). |
| A direct source of books has given all its files or searches of the day, or has no downloads left, and a book waits for it. The notice says how many books wait, and from when Axis asks the source again. It ends by itself. | At once, and only while a book waits | The source's card on **Book sources** |
| IRC, as a source of books, has stopped until you act: Axis was removed from the channel, banned or refused, or a server has a certificate that Axis doesn't know. | At once | The **IRC** card on **Book sources**. See [Get books from IRC](38-get-books-from-irc.md#troubleshooting). |
| The IRC network was not reached for an hour, and a book waits for it. The notice says why, and how many books wait. It ends when Axis reaches the network, or when nothing waits. | After an hour, and only while a book waits | The **IRC** card on **Book sources** |
| Hardcover refused Axis's sign-in, or the sign-in was lost. Open Library gives the details of books meanwhile. | At once | **Book details**, the **Hardcover** card. See [Sign Axis in to Hardcover](29-find-and-download-a-book.md#sign-axis-in-to-hardcover). |
| Hardcover's answers can't be read, so Axis shows the details it stored before. The notice gives the reason, and says that a newer version of Axis may be needed only when Axis's question no longer fits Hardcover. It ends at the next answer that Axis can read. | After three answers in a row that Axis can't read. An answer with one book left out, or an error of Hardcover's own such as a timeout, doesn't count. | **Book details**, the **Hardcover** card, which says when Hardcover last gave an answer that Axis could read. See [When Axis can't read Hardcover's answers](29-find-and-download-a-book.md#when-axis-cant-read-hardcovers-answers). |
| An album needs you: MusicBrainz no longer lists the release chosen for it, or lists it under another album now, or 20 searches in a row found no release that its format profile accepts. One notice for each album and reason, which names it. Its weekly searches don't make it again, and a grab of the album ends it. | At once | The album's page. See [Find and download music](39-find-and-download-music.md#search-for-an-album-and-download-it). |
| An album's download waits for you: it brings part of the songs the album lacks, fits the album only in part, or can't be filed as it is. One notice for each album, which names it. A download that Axis refuses by itself makes none. It ends when you file the songs or refuse the download. | At once | The question on the album's page. See [When a download waits for you](39-find-and-download-music.md#when-a-download-waits-for-you). |
| A folder in a Music folder waits for you: Axis isn't sure which album it is. One notice for each folder, which names it; more than five make one notice that counts them, which stays one notice until three or fewer wait. A folder that Axis doesn't recognize makes none. It ends when you answer, when the folder changes and Axis looks at it again, or when a scan no longer finds the folder. | At once, after Axis looks at the folder | The folder's row on **Music on disk**, or its **Waiting for you** tab. See [Answer a folder that waits](43-recognize-the-music-you-already-have.md#answer-a-folder-that-waits). |
| A folder or a file that you put into an import folder of Music waits for you: Axis isn't sure which album it is, the album isn't in Axis, your folders have songs of it, the album has every song already, or it isn't one album's folder. One notice for each, which names it; more than five make one notice that counts them, which stays one notice until three or fewer wait. A folder that settles, or that MusicBrainz doesn't answer for yet, makes none. It ends when you answer, when you select **Leave it there**, when the folder changes and Axis looks at it again, or when you take it out of the import folder. | At once, after Axis looks at the folder | The folder's card on the **Import folder** page under **Music**. See [What waits for you](44-put-music-into-an-import-folder.md#what-waits-for-you). |
| A run of Fix tags ended. One notice for the last run, which says how many albums it wrote, put back, didn't write or left in part, and names the album when there is one. A run that you stop before it writes anything makes none, and neither does one that only left albums in part. It ends after a week, or when another run starts. | At once | The page of the run. See [Follow or stop a run](39-find-and-download-music.md#follow-or-stop-a-run). |
| A run of Fix tags is paused: a disk needs its room for imports, or **Keep replaced files** is less than a day. One notice for the run, which names the disk. A run that waits until its own originals are removed makes none. It ends when the run goes on or is over. | At once | The page of the run, or the setting. See [Room for the originals](39-find-and-download-music.md#room-for-the-originals). |
| A run of Fix tags left albums written in part: some of their files have the new tags, and some are the originals. One notice for each run, which names an album and says how many others there are. It ends when a later run writes the albums, or when you remove them from Axis. | When the run ends | The page of the album's tags, or of the run when there is more than one. See [Write the tags](39-find-and-download-music.md#write-the-tags). |
| Axis renamed an album only in part, because it could neither finish nor put every old name back. One notice for each album, which names it, its folder, and up to three of its files with the names that they have. The run's page lists them all. It ends when Axis gave each file a name of its own back or when the album is renamed again with all its files. If only a song is missing that had its own name, it also ends 30 days after. | When the album's turn in the run is over | The page of the run. See [If an album is renamed only in part](39-find-and-download-music.md#if-an-album-is-renamed-only-in-part) |
| A song of an album isn't as Fix tags left it, found when Axis looked before it removed the originals. It is missing, damaged, another file or in a folder that Axis can't open, or something changed its original. One notice for each run, which names an album and says how many others there are. It ends after a week, when the song is as it should be, when you [let the originals go](39-find-and-download-music.md#let-originals-go-that-axis-keeps), or when you remove the album from Axis. If Axis put originals back, it ends when a later run writes the album. | At the hourly check | The page of the album's tags, or of the run when there is more than one. See [How long Axis keeps the originals](39-find-and-download-music.md#how-long-axis-keeps-the-originals). |
| Soulseek is stopped: slskd wasn't logged in to it or didn't answer for longer than an hour, lost its login twice within a day or after each of three requests, three people banned the account, or nobody answered Axis's searches. One notice, which says what was seen and since when. While slskd doesn't answer, the notice of its download client stands instead. It ends when you switch Soulseek on again on the page of the stop, or switch **Search Soulseek** off. | At once, when Axis stops | The page of the stop, from **Music settings**. See [When Axis stops](45-get-music-from-soulseek.md#when-axis-stops). |
| MusicBrainz's answers can't be read, so Axis shows the details of artists and albums that it stored before. The notice gives the reason. It ends at the next answer that Axis can read. | After three answers in a row that Axis can't read | **Music settings**, the **MusicBrainz** card. See [When Axis can't read MusicBrainz's answers](39-find-and-download-music.md#when-axis-cant-read-musicbrainzs-answers). |
| A download client refused the password or key | At once | The client's page under **System**, **Sources**, **Download clients** |
| A download client cannot take Axis's downloads as it is set up, for example Deluge with its Label plugin off. The notice says what to change. It goes away at the client's next check after you change it. | At once | The client's page |
| A download client does not answer, or fails | After 30 minutes | The client's page |
| An indexer refused its API key | At once | The indexer's page under **System**, **Sources**, **Indexers** |
| An indexer does not answer, or fails | After 30 minutes, and only when a contact at least 30 minutes after the first failed one also failed. Axis asks the indexer again by itself, so the notice appears 30 to about 45 minutes after the indexer stopped working. | The indexer's page |
| A details provider refused its key | At once | **System**, **Sources**, **Movie and TV details** |
| Monitored movies migrated from Radarr have no file, or series migrated from Sonarr have monitored episodes without a file, and Axis does not search for them until you select **Start searching**. Migrated movies and series that have their files give no notice. | At once | The migration's page under **System**, **Sources**, **Migrate** |
| The same, for titles migrated through a connection that you have forgotten since. | At once | **Start the held titles**, under **System**, **Sources**, **Migrate** |

Axis also tells you about the following. Each notice ends with a link that
names the page where you deal with it, for example **Open Identify**. The
table gives the words of that link.

| Notice | Group | When it appears | Link on the notice |
| --- | --- | --- | --- |
| A disk is almost full | Worth a look | At once, when its free space is under the share that you set. See [Choose when a disk counts as almost full](#choose-when-a-disk-counts-as-almost-full). | **Open the disk** |
| A plugin that is switched on does not run | Not working | At once | **Open Plugins** |
| Actions are held, because a plugin that has a say in them could not answer | Not working | At once | **Open Plugins** |
| Events could not be delivered to a plugin | Worth a look | When the last of six tries failed, for seven days | **Open Plugins** |
| A disk is mounted read-only | Worth a look | At once, while **Read-only storage** is off | **Open the disk** |
| Axis could not write its marker file on a disk | Worth a look | At once | **Open the disk** |
| Imports wait because **Read-only storage** is on | Waiting for you | At once | **Open Settings, Storage** |
| Finished downloads cannot be imported yet | Waiting for you | 10 minutes after the download finished. The notice gives no reason. The **Downloads** page shows the reason for each download. | **Open Downloads** |
| Files and folders are left in the download folders | Worth a look | After the hourly count finds them | **Open Leftovers in the download folders** |
| Axis does not ask an indexer, because its pages changed or it answers with a browser challenge | Worth a look, or Not working when no other indexer can be searched | At once. The notice stays until the indexer answers a search or a test properly. | **Open the indexer** |
| Movies or series folders in the library wait for you to say which title they are | Waiting for you | At once | **Open Identify** |
| Movies or series folders that Axis linked by itself no longer look like their titles. One folder is named in the notice | Worth a look | At once | **Open it in Identify** for one folder, which opens that folder; **Open them in Identify** for several in one library folder, which opens their list; otherwise **Open Identify** |
| Files could not be read, or took too long to read | Worth a look | At once | **Open the files** |
| Files were not found by the last complete scan, or are missing | Worth a look | At once | **Open the files** |
| Library folders were never completely scanned | Worth a look | When a scan of the folder ended and no scan of it ever ended complete. Not shown for a folder whose first scan is still waiting or running, or whose disk is offline. | **Open Library** |
| Axis has not reached a media server | Worth a look | After 30 minutes without a good check, and at least two failed checks | **Open Player compatibility** |
| Workers are paused after their encoders crashed | Waiting for you | At once | **Open Conversion workers** |
| Workers were refused because they run another version of Axis | Worth a look | At once | **Open Conversion workers** |
| Workers have not been heard from | Worth a look | After about 10 minutes of silence, and not before Axis has been running for 10 minutes. A worker that is silent for more than a day is no longer shown. This server's own worker is never counted. | **Open Conversion workers** |
| This server's own worker cannot run: its program is missing, Axis's address cannot be reached over loopback, it stopped three times in a row before it registered, or it has not registered 2 minutes after it started | Worth a look | At once. It stays while Axis starts it again, and ends when the worker registers, or when **Convert on this server** is turned off. | **Open Conversion workers** |
| A conversion run paused itself | Waiting for you | At once | **Open the conversion run** |
| A conversion run is paused by a person | Worth a look | At once | **Open the conversion run** |
| A conversion run is ready and was not started | Worth a look | 10 minutes after Axis finished the run's list | **Open the conversion run** |
| Jobs failed for good | Worth a look | At once, for every failed job that the **Jobs** page still lists under **Failed**. Background upkeep jobs and jobs that you dismissed are not counted. See [Jobs that failed for good](#jobs-that-failed-for-good). | **Open Jobs** |
| Downloads of YouTube videos failed | Worth a look | At once | **Open YouTube** |
| Movies or episodes have more than one file | Worth a look | After the hourly count finds them | **Open Duplicates** |
| Series have episodes that only a person can take | Waiting for you | When the series are counted | **Open TV, Wanted** |
| Requests for movies or series wait for approval | Waiting for you | At once. The notice gives their number and how long the oldest has waited, and names no person and no title. It goes when none waits. A request that was approved automatically never appears. See [Let other people ask for titles](20-let-other-people-ask-for-titles.md). | **Open Requests** |
| Books cannot be sent to a Kindle through the mail server | Waiting for you | At once, while sending books is on, when the mail server refused the sign-in, its certificate did not check, it offered no TLS or no sign-in that Axis uses, or it refused the address Axis sends from. The notice names the server. It ends when a send is taken or **Check the server** passes. A person's own send that failed makes no notice: its book's page says why. See [Read a book, download it, or send it to a Kindle](31-read-or-download-a-book.md#set-up-sending-books-to-a-kindle). | **Open Sending books** |
| A request for a book waits for approval | Waiting for you | At once, while the Books module is on. Each request has its own notice, which names the book, its author and the person who asked. More than five are one notice with their number, which opens the **Requests** page. | **Open the request** |
| The defaults for requested titles are missing | Worth a look | At once, when an account that is not an administrator's exists and no default library folder and profile are set for requested movies, for requested series or, while the Books module is on, for requested books. Until you set them, every request of that kind waits for you, also from a person whose requests are approved automatically. | **Set the defaults** |
| Approved requests could not be added | Waiting for you | At once, until you try again on the **Requests** page | **Open Requests** |
| An indexer has no API key | Worth a look, or Not working when no other indexer works | At once, for a Newznab, Torznab or Prowlarr indexer whose last contact did not work. An indexer that works without a key gets no notice. | **Open the indexer** |
| Axis could not read what an indexer can be searched by | Worth a look | At once. Axis searches the indexer by words only until a reading of its capabilities works. | **Open the indexer** |
| No TMDb key is set, and Axis has titles from TMDb | Not working | At once, when a movie or a series that Axis manages, a linked library folder or a request needs the key. Before that, the dashboard's **Still needed** card tells you. | **Open Settings, Movie and TV details** |
| No TheTVDB key is set, and series follow TheTVDB's numbering | Worth a look | At once | **Open Settings, Movie and TV details** |
| A release that you chose with **Grab this one** failed to download | Waiting for you | At once. No search follows such a release, so you choose the next one too. The notice goes when the title or the episode is grabbed again, or when Axis searches for it again. A manual search does not end it. | **Open the movie** or **Open the series**; for more than one, **Open Movies, History** or **Open TV, History** |
| YouTube is switched on and cannot run | Not working | At once, while the outbound binding holds it back, the machine lacks the file system rules of the helper programs' sandbox (Axis never runs yt-dlp without them unless the sandbox is off), yt-dlp is not installed where its setting says, or the folders Axis keeps for yt-dlp are not as Axis keeps them | **Open YouTube downloader** |
| Conversion work has been paused since Axis started | Waiting for you | At once, while a conversion job or a conversion run waits for it. Axis pauses conversion work at each start so that a server that stopped under the load of a conversion does not start it again by itself. See [Convert a whole library](10-convert-a-whole-library.md). | **Open Conversions** |
| A conversion profile version waits for you to prove it | Waiting for you | At once, when enough of its trials on different files passed every check and none was rejected | **Open the proving page** |
| A conversion profile version has a trial rejected by a check of the converted file | Waiting for you | At once, until you set the trial aside or change the profile | **Open the trial**, or **Open Conversions** for more than one |
| The outbound interface is not up | Not working | After 10 minutes | **Open Outbound network and VPN** |
| A reverse proxy should be trusted | Worth a look | When 10 requests with an X-Forwarded-For header have all come from one private address, and no proxy is trusted | **Open Reverse proxies** |
| The last scan of a library folder ended incomplete | Worth a look | At once, after an earlier scan of the folder ended complete, when the scan ended because of read errors, a missing, replaced or empty folder, a filesystem that stopped answering, or a failure | **Open the library folder**, or **Open Library** for more than one |
| No helper program is run: the sandbox is enforced, and this machine lacks a required layer | Not working | At once, while **Sandbox for helper programs** is **Enforce** and the kernel or the container runtime does not offer the layer. Nothing is probed, converted or fetched from YouTube. | **Open Helper programs** |
| A helper program was not run in the last hour | Not working | At once, for an hour after the sandbox refused a run, with the reason | **Open Helper programs** |
| The helper programs run without a required layer | Worth a look | At once, while the sandbox is **Best effort** and a required layer is missing on this machine | **Open Helper programs** |

### Releases that only you can take

Sometimes Axis finds a release for an episode and no search grabs it by
itself. This happens for a release that is numbered differently from the
series' data, for a release that would replace a file that you keep by
hand, and for some releases of anime series. Axis gives these series a
notice of their own: "2 series have episodes that only a person can take".

To take such a release:

1. Select **Open TV, Wanted** on the notice. The **Wanted episodes** page
   opens on the tab **Waiting for Grab this one**, which lists only these
   episodes.
2. Select the reason beside an episode. The episode's releases open.
3. Find the release, read the reason beside it, and select **Grab this
   one**.

A series that is counted in this notice for an episode is not counted for
the same episode in "series need attention". When you grab the release,
the notice goes away the next time Axis counts the series.

Axis counts a release here only when taking it would fill the episode that
Axis searched for. A release that holds a different episode is not counted,
even when it is also numbered differently from the series' data.

### Jobs that failed for good

A job that used up its attempts stays on the **Jobs** page as **Failed**
until Axis removes it after the keeping time for failed jobs. The notice
"3 jobs failed for good and were not retried" counts them. Background
upkeep jobs are not counted, because Axis runs them again by itself.

To deal with a failed job:

1. Select **Open Jobs** on the notice. The **Jobs** page opens with
   **State** set to **Failed**.
2. Read the job's error. To see all of it, open the job.
3. Select one of these:

   - **Retry job**: Axis runs the same job again, with its attempts counted
     from the start.
   - **Dismiss**: you have seen the failure and do not want the job to run
     again.

When you dismiss a job:

- The job stays on the **Jobs** page, with its state and its error as they
  were. Its page says who dismissed it and when. Only administrators see
  who dismissed it.
- **State** set to **Failed** or **Cancelled** no longer lists it, and the
  notice and the dashboard no longer count it. Set **State** to
  **Dismissed** to list the jobs that you dismissed. With **State** set to
  **All**, the job is listed with the mark **Dismissed**.
- Nothing else changes. The job does not run, and what it was working on
  is as it was.
- You can still retry it. **Retry job** runs it again and ends the
  dismissal.
- Axis removes it after the keeping time for failed jobs, as any other.

You can dismiss a cancelled job the same way. Only administrators see
**Retry job** and **Dismiss**. You dismiss one job at a time: there is no
button that dismisses every failed job at once.

### Choose when a disk counts as almost full

1. Open **Settings**, and go to the **Storage** settings.
2. In **Tell me when a disk has less free space than (percent)**, enter a
   whole number from 0 to 100. The default is 5, which tells you about a
   disk that is more than 95 percent full.
3. Save the settings.

To never be told about a full disk, enter 0.

### Imports that wait for Read-only storage

While **Read-only storage** is on, Axis imports nothing, and every finished
download waits. Axis shows one notice for all of them. If you keep
**Read-only storage** on for a reason, dismiss the notice once. It stays
dismissed while more downloads arrive.

Axis waits before it tells you about a disk, a download client, an
indexer, a media server, a silent worker, a finished download that cannot
be imported, or the outbound interface, because these usually come right
by themselves within minutes. A refused key or a missing key never comes
right by itself, so Axis tells you at once.

Axis does not tell you about things that end by themselves, such as an
indexer that asked Axis to wait, a daily allowance that is used up, a
download that is stalled, YouTube work that is paused after YouTube refused
the server, a library scan that ended because Axis was stopping, or a fake
release whose download held a program, which Axis blocks and searches past
by itself ([Fake
releases](05-imports-leftovers-and-cleanup-jobs.md#fake-releases)). A fake
release that you chose by hand from a manual search is counted with the
releases chosen by hand whose download failed, because no search follows
it. It also
does not count a movie or a series whose only problem is the consequence of
another notice. For example, when no indexer works, the indexer has a
notice and the movies that could not be searched for do not. In the same
way, an indexer without its key has the notice about its key and no notice
for being refused, and while the outbound interface is down, an indexer
that Axis could not reach through it has no notice of its own.

Axis counts each wait from when the thing stopped working. A download
client that stops answering and later answers with errors is one outage.
When you switch a download client or an indexer off and on again, its wait
begins again.

The movies and series are counted again within about 10 seconds when you
change one of them yourself: when you stop or start monitoring a movie, an
episode, a season, or a series, change the quality profile or the library
folder of a title, add or remove a title, clear a blocklist, grab a release by hand,
give up on a download, or dismiss or resolve an import. Two counts that your
changes cause are at least 10 seconds apart, so a burst of clicks is one
count. After a search or an import ends, they are counted again at most once
in 5 minutes, and every 10 minutes when nothing ended. The other notices are
read again within about 10 seconds of a change, and every minute.

## Dismiss a notice

To take a notice out of your count without dealing with its cause, select
**Dismiss** beside it.

- The notice moves to **Dismissed** at the bottom of the page. The bell no
  longer counts it for you.
- A dismissal is yours alone. Other administrators still see the notice.
- A dismissal changes nothing else. The disk is still offline, and the
  imports are still blocked.
- The notice comes back when the same thing happens again, when there are
  more of them, or when it becomes more serious. For example, you dismiss
  "3 imports are blocked" and a fourth import is blocked: the notice is
  back. When one of the three is decided, the notice stays dismissed.
- A dismissed notice does not come back only because time passed.
- A dismissal lasts only while its notice lasts. When the cause is dealt
  with and the notice goes away, the dismissal ends for everyone. The next
  time the same kind of thing happens, the notice is shown again. For
  example, you dismiss "12 movies need attention", all twelve are mended,
  and later other movies need attention: the notice is back, whatever
  their number.
- A dismissal is kept while Axis cannot tell whether the notice still
  holds. For example, you dismiss a notice about a disk and restart Axis.
  The notice is still dismissed after Axis has checked the disk again. The
  same is true while Axis counts the series for the first time after a
  start, while a library folder is scanned, and while a disk is offline
  for a notice that depends on that disk.

To put a dismissed notice back in the list, open **Dismissed** and select
**Show again**.

## Get notices outside Axis

To be told on your phone or in a chat room when a notice appears or ends,
see [Get notices outside Axis](26-get-notices-outside-axis.md). A dismissal
changes nothing of it: Axis tells every destination when a notice appears,
and when it has been gone for five minutes, whatever anyone dismissed.

## The card on the dashboard

The dashboard has a card that is also named **Needs attention**. The card
is the top of the same list as the page:

- It shows your five most serious notices. Each line starts with its
  group, for example **Not working**, and the sentence is a link to the
  page where you deal with it.
- When you have more than five notices, the card ends with a link such as
  **All 7 on the Needs attention page**.
- A notice that you dismissed is not on your card.
- The card follows the same times as the page. A disk that went offline two
  minutes ago is not on the card yet. The **Disk space** card beside it
  marks the disk as offline at once.

To dismiss a notice, open the page. The card has no **Dismiss** button.

The card is drawn when you load the dashboard. It does not change while the
dashboard is open; the bell does.

Only administrators see this card.

A conversion run that is not finished has a card of its own on the dashboard,
**Conversion runs**, also when it needs nothing from you. See
[Find a run again, and what it converts](10-convert-a-whole-library.md#find-a-run-again-and-what-it-converts).

## What can go wrong

| What you see | What to do |
| --- | --- |
| There is no bell in the header | You are not an administrator. Ask one, or log in as one. |
| "Axis has not looked yet since it started." | Axis was started less than a minute ago. Wait, or reload the page. |
| "Axis could not read the imports at its last look." | Axis could not reach its database for that group of notices. The page shows what it last knew and says since when. It tries again every minute. If the message stays, check the database. See [Back up, restore, and repair the database](14-back-up-restore-and-repair-the-database.md). |
| A notice about a details provider's key is back after you dismissed it | Axis was restarted. Axis keeps that refusal in memory only, so after a restart it counts as new. Change the key to end it. |
| A movie or a series that you just fixed is still counted | When you fixed it yourself, the number follows within about 10 seconds; reload the page if your browser has no live connection. When a search or an import fixed it, the movies and series are counted at most once in 5 minutes. Wait, and the number follows. |
| The series' number stays the same while you change one series after another | Counting the series takes several readings on a large library, and each change you make begins the count again. The number follows when you pause for about half a minute. |
| A disk that is offline has no notice just after Axis starts | Axis judges a disk only after its own first check of it, which runs as Axis starts. The notice appears at the next look. |
| An indexer that fails has no notice | Axis asks an indexer that does not answer, or fails, again by itself: one minute after the failed contact, then after longer waits, up to 10 minutes apart. The notice appears only when a contact at least 30 minutes after the first failed one also fails, which can take about 45 minutes. To check now, open the indexer's page and select **Test**. |
| An indexer that stopped answering for a moment, for example while its container restarted, is back to **Working**, and you did not test it | Axis asked it again by itself, and it answered. No notice appears for a short outage. |
| The number does not change until you reload | Your browser did not open the live connection. The count is right each time a page loads. |
| The dashboard has no **Needs attention** card | You are not an administrator. |
| The dashboard no longer says "downloads failed today" | Axis tries the next release by itself after a download fails. When no release is left, the movie or the series needs attention, and that has a notice. |
| A finished download that cannot be imported has no notice | The download finished less than 10 minutes ago, or a disk went offline before the notice appeared. While a disk is offline, Axis leaves this notice as it was, because the offline disk can be the cause. The notice follows when every disk is found again. |
| A notice still shows figures from before a disk went offline | While a disk is offline, Axis cannot tell whether the disk is almost full, or whether downloads can be imported. Axis keeps those notices as it last knew them until the disk is found again. |
| A series is counted in "series have episodes that only a person can take" after you grabbed the release and the grab failed | The notice follows the episode's last search. It goes away when Axis searches for the episode again. |
| A release that waits for **Grab this one** has no notice | The release was found by a search of a whole season or a whole series. Axis counts only releases found by a search of one episode. Open the series' manual search to take it. |
| The notice about duplicates, or about leftovers, is still there after you removed them | Axis counts these once an hour. The notice follows at the next count. |
| There is no notice about duplicates just after an update | The first hourly count after the update writes the number. |
| A worker that you switch off every night has a notice every evening | A worker that is not heard from for about 10 minutes has a notice. The notice goes away after a day of silence. Dismiss it, or revoke the worker while it is not in use. |
| The notice about failed jobs counts jobs that failed weeks ago | The notice counts every failed job that the **Jobs** page lists under **Failed**. Retry the jobs or dismiss them on the **Jobs** page, or dismiss the notice. Axis removes a failed job after the keeping time for failed jobs. |
| The notice that yt-dlp is not installed stays after you installed it | Axis looks for yt-dlp when a YouTube page opens, when it looks a video up or downloads one, and when it starts. It does not look for the notice itself. Open the **YouTube** page, and the notice goes at the next look. |
| An indexer that refuses Axis has the notice "has no API key" instead of "refused its API key" | The indexer has no key, so its refusal is expected. Add the key in the indexer's settings. |
| There is no notice about a reverse proxy just after a restart | Axis counts the forwarded requests again after each start. The notice appears after 10 of them. A notice that you dismissed before the restart stays dismissed. |
| The notice about a release that you chose with **Grab this one** stays after you looked at the manual search again | A look changes nothing. Choose another release, or wait for Axis's next search of the title. |
| A conversion profile version that passed its trials has no notice | One of its trials was rejected by a check of the converted file, so it has the notice about that trial instead. Set the trial aside if the profile is not to blame, or change the profile. |

## Verified

- The bell, the page, every notice in the first table, the waits,
  dismissing, and who can see what are covered by the test suite, with a
  real database and made-up titles (`tests/test-web-attention.c`). The
  notice of an import that waits for its audio is covered by
  `tests/test-web-imports.c`, on made-up imports; it has not been seen on a
  real server.
- Of the second table, these are covered by the test suite: a disk that is
  almost full, imports that wait for **Read-only storage**, finished
  downloads that cannot be imported, leftovers, an indexer that Axis does
  not ask, what waits in **Identify**, files that could not be read or
  were not found, library folders never scanned, a media server that is not
  reached, a paused, refused, or silent worker, a conversion run that is
  paused by a person or is ready, failed jobs, failed YouTube downloads,
  duplicates, series with episodes that only a person can take, an indexer
  without its key or whose capabilities could not be read, a missing TMDb
  or TheTVDB key, a release chosen with **Grab this one** that failed, for
  movies and series, YouTube that cannot run, paused conversion work, a
  conversion profile version that waits to be proved or has a rejected
  trial, the outbound interface, a reverse proxy that should be trusted,
  and a library scan that ended incomplete (`tests/test-web-attention.c`,
  `tests/test-web-youtube.c`, `tests/test-web-conversion-runs.c`,
  `tests/test-web-browser.c`).
- A dismissal that is kept across a restart, during the first count of the
  series, and while a disk is offline is covered by the test suite.
- The counts that follow your own change at once, at most every 10 seconds,
  and the count of the series that begins again after your change are
  covered by the test suite (`tests/test-web-attention.c`). They have not
  been tried on a real server.
- **Dismiss** on the **Jobs** page, the **Dismissed** filter, and a retry
  of a dismissed job are covered by the test suite with test jobs
  (`tests/test-web-jobs.c`, `tests/test-job-lifecycle.c`). They have not
  been tried in a browser or on a real server.
- An indexer that Axis asks again by itself, and its notice, which needs a
  failed contact at least 30 minutes after the first one, are covered by the
  test suite against a stand-in Prowlarr and an address that does not
  answer (`tests/test-indexer.c`, `tests/test-web-attention.c`). This has
  not yet run against a real indexer whose container restarts.
- The three notices of plugins are covered by the test suite
  (`tests/test-web-plugins.c`).
- Not covered by a test: a disk mounted read-only, a marker file that
  cannot be written, and a conversion run that paused itself.
- The card on the dashboard is covered by the test suite. It was not looked
  at in a browser.
- The header was measured in headless Chrome at 360, 390, 768, 1024, 1233
  and 1280 pixels, with the bell at nothing, 3 and **99+**. Nothing
  overlaps, the search box keeps its place, and no page scrolls sideways.
- Not tried on a real server, on a real phone, or in Safari. The notices
  have only been seen on a demo instance filled with made-up titles.
