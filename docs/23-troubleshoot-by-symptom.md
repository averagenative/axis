# Troubleshoot by symptom

This page helps you find the cause of a problem from what you see, and
points you to the page or the setting that deals with it. Each row quotes
what Axis shows, so you can search this page for the words on your screen.

Start with three places that see the most:

- **Needs attention**: the bell in the header. It gathers what is broken
  and what waits for a person, and links to where you deal with it
  ([See what needs your attention](19-see-what-needs-your-attention.md)).
- **System**, then **Health**, then **Database**: whether the database
  answers, and how
  ([See how the database is doing](14-back-up-restore-and-repair-the-database.md#see-how-the-database-is-doing)).
- `axisd --check-database`: whether the database and your disks agree. It
  changes nothing
  ([Check the database](14-back-up-restore-and-repair-the-database.md#check-the-database)).

When a page or a worker misbehaves and the screen says too little, read the
log. **System**, then **Health**, then **Log files** lists Axis's own log
files, and an administrator can download each one: `axis.log` has every line
of the log, `access.log` a line for each request to the web interface with
its status and the account, `api.log` a line for each request of a worker or
the request portal, and `audit.log` what accounts did
([Log files](../deploy/README.md#log-files)). The same log goes to standard
error, which `docker compose logs axis` or `kubectl logs` shows. The request
portal keeps its own `axis.log` and `access.log` only when you give it a
folder (`AXIS_PORTAL_LOG_DIR`), and that page does not list them: read them
in the portal's folder
([The request portal's log files](../deploy/README.md#the-request-portals-log-files)).

If nothing here explains the problem, see [Report a problem](REPORTING.md)
for what to gather and how to file it, for a person or for an agent.

## A book doesn't arrive on a Kindle

The book's page says, in its **Send to Kindle** card, what became of each
send. "The mail server took it" is all that Axis knows: when the book
still doesn't arrive, Amazon may have refused it, and says so by mail to
the address that Axis sends from. See
[Read a book, download it, or send it to a Kindle](31-read-or-download-a-book.md#troubleshooting).

## Nothing is found for a title

The title's page says what the last search found, under its state. For a
book, see [Troubleshooting](29-find-and-download-a-book.md#troubleshooting)
on the books page: Axis asks only indexers that offer books, and the direct
sources that are switched on. When one of those doesn't answer, see
[Get books from a direct source](37-get-books-from-a-direct-source.md#troubleshooting),
or, for the IRC channel, [Get books from IRC](38-get-books-from-irc.md#troubleshooting).
For an album, Axis asks only indexers that offer music, and only for an
album that has a library folder: see
[Troubleshooting](39-find-and-download-music.md#troubleshooting) on the music
page. When Soulseek is switched on and finds or sends nothing, see
[Get music from Soulseek](45-get-music-from-soulseek.md#troubleshooting).

| What you see | Why | What to read |
| --- | --- | --- |
| "No indexer is set up and switched on: nothing was searched for. Add one under Indexers." | No indexer, and no Prowlarr, is set up, or every one is switched off. | [Connect indexers and download clients](03-connect-indexers-and-download-clients.md) |
| "The indexers could not be searched:" and a reason | Every indexer failed: it is down, it refused its key, or a VPN interface that Axis is tied to is down. | [Read an indexer's test result](03-connect-indexers-and-download-clients.md#read-an-indexers-test-result), [Send Axis's connections through a VPN](22-send-axis-traffic-through-a-vpn.md) |
| "No release was found." | The indexers answered, and had nothing for the title. | Use **Manual search** to see what each indexer returns ([Find and download a movie](04-find-and-download-a-movie.md)). |
| "No release was found. Results were left out because they named a download address that is not their indexer's own" | An indexer's results name their files on another address, and have no magnet link. Axis fetches nothing from an address that is not the indexer's own. | Test the indexer under **Indexers**, and accept its files' address if it is where its downloads come from ([Read an indexer's test result](03-connect-indexers-and-download-clients.md#read-an-indexers-test-result)). |
| "No release of it was found. The indexers answered with N releases of something else:" and what they were | The indexers answered only with other episodes, with single episodes for a season, or with other titles. Axis searches again by itself, as after any search that found nothing. | Use **Manual search** to see what each indexer returns ([Add a series](07-add-a-series.md)). |
| "N releases were found and the profile NAME rejected them all:" and the reasons | Releases exist, and the quality profile accepts none of them. | [Read what Axis decided](04-find-and-download-a-movie.md#read-what-axis-decided) |
| "Every acceptable release is on its blocklist" | Each release the profile accepts failed before, or a person blocked it. | [Read what Axis decided](04-find-and-download-a-movie.md#read-what-axis-decided) |
| "Every acceptable release that was tried could not be had" | The indexer would not give the release file, or the download client refused it. The parentheses say which. | [Read a download client's test result](03-connect-indexers-and-download-clients.md#read-a-download-clients-test-result) |
| "(Not every indexer answered: ...)" after another message | Some indexers failed. The search used the others. | [Read an indexer's test result](03-connect-indexers-and-download-clients.md#read-an-indexers-test-result) |
| An episode that only a person can take waits with **Grab this one** | The release was found by a search of a whole season or series. | [Add a series](07-add-a-series.md) |

## A download sits and is not imported

Open **Activity**, then **Imports**. An import that waits says why under
**Waiting imports**. One that needs a person is under **Blocked imports**.
A book's import is there too. Its reasons are in [How Axis checks and files a
book](29-find-and-download-a-book.md#how-axis-checks-and-files-a-book), and a
book that waits in an ingest folder is in [Hand books to
Calibre-Web-Automated](30-hand-books-to-calibre-web-automated.md#when-calibre-web-automated-doesnt-take-a-file).
A file that you put into an import folder isn't an import until Axis files
it: why it stays in the folder is on the **Import folder** page, and in
[What stays in the folder](33-put-books-into-an-import-folder.md#what-stays-in-the-folder).

| What you see | Why | What to read |
| --- | --- | --- |
| "Read-only storage is on (Settings, Storage; storage.read_only), and Axis writes nothing to any disk while it is." | Axis starts read-only. Nothing is imported until you allow it. **Needs attention** says "imports wait because Read-only storage is on". | The Setup guide step **Letting Axis write** ([Install and look read-only](01-install-and-look-read-only.md)) |
| An import under **Blocked imports**, with its reason, such as a runtime that does not match or a quality that the profile does not accept | Axis will not guess. A person decides. **Needs attention** says "imports are blocked: each needs a person to decide what to do with its files." When you checked many of them, tick the ones to import and select **Import the selected anyway**. | [Imports, leftovers and your own cleanup jobs](05-imports-leftovers-and-cleanup-jobs.md), [Import a blocked import anyway](05-imports-leftovers-and-cleanup-jobs.md#import-a-blocked-import-anyway) |
| "The download's place is not on a disk Axis knows." | The client reported a path that no path mapping of the client, and no disk, reaches. | [Add a download client](03-connect-indexers-and-download-clients.md#add-a-download-client), [Add disks and library folders](02-add-disks-and-library-folders.md) |
| "The download's disk, NAME, is offline:" or "Disk NAME, where FOLDER goes, is offline:" | A disk is not mounted, or not recognized at its path. The import waits for it. | [Add disks and library folders](02-add-disks-and-library-folders.md#what-can-go-wrong) |
| "Disk NAME, where FOLDER goes, is mounted read-only: nothing is written to it until it is mounted read-write." | The library's disk is mounted read-only. | Mount it read-write. |
| "Another import of the same title is open; this one waits for it." | Two downloads of one title arrived. | Let the first finish, or dismiss it on its page. |
| "Axis is changing something else of this album, which takes longer than usual" | Axis is deleting a copy of the album's files, for example, on a slow disk. Nothing is imported yet. | Nothing to do: Axis looks again in a minute. |
| An import ends as **Fake release**, and the download is gone from its client | The download held a program, a script or a shortcut that was large (over 16 MiB), or named like the release or the title, or the download held nothing that Axis imports. Axis imported nothing, put the release on the blocklist, asked the client to remove it with its files, and searches again by itself, as after a failed download. For a movie, a series or a book. | [Fake releases](05-imports-leftovers-and-cleanup-jobs.md#fake-releases) |
| **Needs attention** says "finished downloads at the download client NAME cannot be imported yet. The Downloads page says why for each." | The download finished, and no import could start. | **Activity**, then **Downloads** |
| A finished download that Axis did not grab, in the client's folder for Axis | It is a leftover. Axis lists it and deletes nothing by itself. | [Clear the leftovers](05-imports-leftovers-and-cleanup-jobs.md#clear-the-leftovers) |
| A download of VOB files (a `VIDEO_TS` folder) is blocked | It is a DVD disc folder. Axis makes one file of its title: it goes to a worker that has the download's disk mounted, or is assembled on this server by itself. It waits for you only to choose a title when more than one could be the movie, or when **Where converted files are checked** is **Only on a worker** and no worker has the disk. The import's page says which. | [Import a download that is a DVD disc folder](05-imports-leftovers-and-cleanup-jobs.md#import-a-download-that-is-a-dvd-disc-folder) |
| A DVD's import is blocked and says "The download is the disc folder itself" | An earlier release of Axis did not place the file of a disc whose files are at the download's top. This release keeps that file in the work area of the download's disk and imports it from there. Select **Retry this import**: Axis does not make the file again. | [When the download is the disc folder itself](05-imports-leftovers-and-cleanup-jobs.md#when-the-download-is-the-disc-folder-itself) |
| After a DVD's import, **Folder at the download client** says the folder was left because it holds a VOB file, "a video the import looked at and did not take" | An earlier release of Axis did not count a DVD's own files as the source of the title it imported, after a move. Axis does not look at that folder again by itself. Delete it on the **Leftovers in the download folders** page. | [The disc folder after the import](05-imports-leftovers-and-cleanup-jobs.md#the-disc-folder-after-the-import) |
| After a DVD's import, **Folder at the download client** says the folder was left because it holds part of a disc, and the import took no title from that disc, or not every title chosen | The download holds a disc that the import did not take: a second DVD disc folder, a title that was not imported, a Blu-ray folder or a disc image. It can be another film. Delete the folder yourself, or on the **Leftovers in the download folders** page, when you no longer need it. | [The disc folder after the import](05-imports-leftovers-and-cleanup-jobs.md#the-disc-folder-after-the-import) |
| A download of a `BDMV` folder or an `.iso` file is blocked | Axis recognises Blu-ray disc folders and disc images, and does not make files of them. | [What Axis does not do with discs](05-imports-leftovers-and-cleanup-jobs.md#what-axis-does-not-do-with-discs) |
| A DVD's import says **Too many disc folders** | The download holds more than 16 DVD disc folders, and Axis reads at most 16 in one download. Split the download, or move the discs you do not want out of it, then retry. | [What Axis does not do with discs](05-imports-leftovers-and-cleanup-jobs.md#what-axis-does-not-do-with-discs) |
| A DVD's import says **failed check 3**, and the check quotes lines that end in the same number twice (`X >= X`), or in two numbers one apart (such as `40 >= 39`), without counting them, or says that they were not counted | A worker of an earlier release than this server measured the title: it does not count those lines, or not all of them, so the check cannot allow them. Update the worker, then select **Retry this import**. | [The checks](05-imports-leftovers-and-cleanup-jobs.md#the-checks) |
| A DVD's import says **failed check 3**, with a decoded frame whose timestamp is the same as the one before it or one step earlier more times than allowed, or a line that ends in two numbers more than one apart (such as `41 >= 39`) or in a smaller number first (such as `39 >= 40`) | Where two pieces of the title are joined, the file Axis made has frames out of order, or too many frames on one timestamp or one step back. Axis does not import it, and a retry makes the same file. Report it with the check's sentence. | [The checks](05-imports-leftovers-and-cleanup-jobs.md#the-checks), [Report a problem](REPORTING.md) |
| A DVD title that a worker assembled fails with the job's lease or its attempts, and the worker's log says the daemon may be of an earlier release | The worker is of a later release than this server. This server refuses the worker's result, because it does not read the count of frames with the same timestamp. Update this server, then select **Retry this import**. | [Upgrade order](../deploy/README.md#upgrade-order) |
| A movie or an episode made from a DVD is not converted, with **Repeated timestamps from a DVD** | Where the disc's pieces were joined, some frames of the file have the same timestamp as the frame before, or one step earlier. A conversion's check refuses such a file, so Axis does not try. There is nothing to fix now. | [What Axis does not do with discs](05-imports-leftovers-and-cleanup-jobs.md#what-axis-does-not-do-with-discs) |
| A DVD's import says no worker took the title in the half hour it waited | The worker that has the download's disk mounted went away, is paused, or is of an earlier release. Axis then assembles the title on this server by itself, unless **Where converted files are checked** is **Only on a worker**. In that case, start or update the worker and retry. | [When Axis finds the title by itself](05-imports-leftovers-and-cleanup-jobs.md#when-axis-finds-the-title-by-itself) |

## The page says Axis is not ready

| What you see | Why | What to read |
| --- | --- | --- |
| Every page answers "Axis is starting: it is waiting for its database. Try again in a few seconds." | Axis has not reached its database since it started. It keeps trying. | [Find out what is wrong](14-back-up-restore-and-repair-the-database.md#find-out-what-is-wrong) |
| "Axis is waiting: another Axis daemon is using this database. This one takes over when that one stops." | Two daemons share one database. This one is a standby. | [Run one Axis per database](14-back-up-restore-and-repair-the-database.md#run-one-axis-per-database) |
| "Axis has lost its hold on its database and is taking it back; it serves nothing meanwhile." | The connection that holds Axis's lock ended. Axis takes the lock again by itself. | [Find out what is wrong](14-back-up-restore-and-repair-the-database.md#find-out-what-is-wrong) |
| `/readyz` answers "not ready: schema check", and **Needs attention** says "The database differs from what Axis's migrations make" | The database was changed outside Axis. | [Find out what is wrong](14-back-up-restore-and-repair-the-database.md#find-out-what-is-wrong) |
| The **Database** page says **Refused**, **No answer**, **Disk full** or **Failed** | The database has a problem of that kind. | [See how the database is doing](14-back-up-restore-and-repair-the-database.md#see-how-the-database-is-doing) |
| A page answers `503` with "Axis has too many connections open right now. Try again in a few seconds." | Axis reached its connection limit, often because a reverse proxy that it does not trust sends every request from one address. | [Run behind a reverse proxy](13-run-behind-a-reverse-proxy.md#what-can-go-wrong) |

## A conversion is rejected or does not start

| What you see | Why | What to read |
| --- | --- | --- |
| The state **Rejected by a check** | A check of the converted file failed. Axis removed the file and left the original as it was. The conversion's page says which check and what it found. | [Prove a profile with trials](09-prove-a-profile-with-trials.md#what-can-go-wrong) |
| The state **Refused: a condition did not hold** | A condition did not hold when the conversion was to start, often the playback verdict. | [Prove a profile with trials](09-prove-a-profile-with-trials.md#what-can-go-wrong) |
| "Conversion work has been paused since Axis started" | After every start, Axis holds conversion work until you select **Resume conversion work**. | [Prove a profile with trials](09-prove-a-profile-with-trials.md) |
| The state stays **Waiting for a worker** | No connected worker can make this conversion or reach its disk. The conversion's page says why this server's own worker does not take it, for example that **Convert on this server** is off. | [This server converts too](11-run-conversions-on-a-worker.md#this-server-converts-too) |
| A conversion run's disk says it is too full to convert on | The disk has less free space than the next file needs and the free space that Axis keeps. The run converts the other disks' files. | [Convert a whole library](10-convert-a-whole-library.md) |
| **No profile is safe yet** | No device has been seen playing what the profile makes. | [See what converting would save](08-see-what-converting-would-save.md) |

## The worker does not register

| What you see | Why | What to read |
| --- | --- | --- |
| Step 5 of **Attach a worker** says "The worker has not registered." | The worker did not reach Axis, or Axis refused its token. The page lists what to check. | [Run conversions on a worker](11-run-conversions-on-a-worker.md#what-can-go-wrong) |
| The worker has the badge **Never seen** | The worker has never called Axis with its token. | The worker's log on its machine |
| The worker has the badge **Not heard from** | The worker called before, and has not been heard from recently. | [Run conversions on a worker](11-run-conversions-on-a-worker.md#what-can-go-wrong) |
| The worker has the badge **Paused** | Its encoder crashed. It takes no more work until you select **Resume this worker**. | [Run conversions on a worker](11-run-conversions-on-a-worker.md#what-can-go-wrong) |
| The **This server** card has the badge **Cannot start** or **Starting again** | Axis cannot start its own worker, or it keeps stopping. The card says why. | [Run conversions on a worker](11-run-conversions-on-a-worker.md#what-can-go-wrong) |
| The **This server** card has the badge **Waiting** | Conversion work waits after a start; its worker starts when you select **Resume conversion work**. | [This server converts too](11-run-conversions-on-a-worker.md#this-server-converts-too) |
| A disk of the worker is **Not proved** | The worker did not find the disk's `.axis-volume` marker where it was told the disk is. | [Run conversions on a worker](11-run-conversions-on-a-worker.md#what-can-go-wrong) |

## YouTube cannot run

**Needs attention** says one of these under **Not working**:

| What you see | Why | What to read |
| --- | --- | --- |
| "YouTube is switched on, but Axis does not run yt-dlp: Axis's connections are bound to a network interface (outbound.bind)" | yt-dlp makes its own connections, which the binding does not cover. | Set **Proxy for YouTube**, or switch on **All of Axis's network goes through the VPN** ([Download a video from YouTube](17-download-from-youtube.md)) |
| "YouTube is switched on, but yt-dlp is not installed where the setting \"yt-dlp program\" (youtube.ytdlp_path) says" | yt-dlp is missing, or the setting names the wrong program. | [Download a video from YouTube](17-download-from-youtube.md) |
| "YouTube is switched on, but Axis does not run yt-dlp: the folders Axis keeps for it are not as Axis keeps them." | Something is in the folder that Axis keeps empty for yt-dlp. The **YouTube downloader** page says which folder. | [Download a video from YouTube](17-download-from-youtube.md#if-something-goes-wrong) |
| "YouTube is switched on, but Axis does not run yt-dlp: this machine lacks the file system rules (Landlock) of the helper programs' sandbox" | The kernel has no Landlock, or the container runtime's seccomp profile refuses its calls. yt-dlp reaches the network and runs YouTube's JavaScript, so Axis does not run it without those rules, even when the sandbox is best effort. | **System**, then **Health**, then **Helper programs** says why the rules are missing; [The helper programs' sandbox](../deploy/README.md#the-helper-programs-sandbox). Setting **Sandbox for helper programs** to **Off** runs yt-dlp with no sandbox at all. |

## Other symptoms

| What you see | Why | What to read |
| --- | --- | --- |
| A download client shows **Setup needed**, and **Needs attention** says "The download client NAME cannot take Axis's downloads as it is set up:" and what to change | The client is set up so that it takes nothing of Axis's, for example Deluge with its Label plugin off. Axis sends nothing to it, and puts no release on a blocklist because of it. The notice goes away at the client's next check after you change its setup. | [Read a download client's test result](03-connect-indexers-and-download-clients.md#read-a-download-clients-test-result) |
| A disk shows **Offline** | The disk is not mounted, or a different disk is mounted at its path. | [Add disks and library folders](02-add-disks-and-library-folders.md#what-can-go-wrong) |
| A new album does not show in Navidrome | No Navidrome library is chosen for the Music folder, or the user is not an administrator. | [See what Axis told Navidrome](41-listen-on-a-phone-through-navidrome.md#see-what-axis-told-navidrome) |
| A new movie does not show in Plex or Jellyfin | No path mapping reaches its folder, or no Plex library holds it. | [See what Axis told the server](21-use-plex-or-jellyfin-beside-axis.md#see-what-axis-told-the-server) |
| "The outbound interface has not been up for" a time | The VPN interface that Axis is tied to is down. Searches are refused, and nothing is sent another way. | [Send Axis's connections through a VPN](22-send-axis-traffic-through-a-vpn.md) |
| "1 plugin that is switched on does not run." | It crashed, its file changed or is gone, or it did not accept its settings. | [Read a plugin's state](24-use-plugins.md#read-a-plugins-state) |
| "The plugin NAME has a say in this and cannot answer. It waits for a person (System, General, Plugins)." | A plugin that guards files is switched on and does not work. Axis does nothing until you release it. | [Release what is held](24-use-plugins.md#release-what-is-held) |
| "The plugin NAME refuses it" beside a release, or "The plugin NAME says no" | A plugin decided it. Its page has its settings. | [Filter, delay and protect](27-filter-delay-and-protect.md) |
| Axis ends and starts again by itself, and the log names a plugin | A plugin crashed outside its own code, or damaged Axis's memory. It is in quarantine at the next start. "Axis ended by a fault of its own code during a call of this plugin" is Axis's crash, not the plugin's at first: the crash report has it. Three times in a row, the plugin is put in quarantine all the same, as what it gives Axis may be the cause. | [Start Axis without plugins](24-use-plugins.md#start-axis-without-plugins) |
| A script of Run scripts says "Permission denied" or "Operation not permitted" | The script is confined to its home, the folders listed, and the network. | [What a script can reach](25-run-scripts-on-events.md#what-a-script-can-reach) |
| "after a plugin's fault, a lock of the C library could not be proved free in time" | A plugin crashed holding a lock of the C library, or one could not be had for five seconds. Axis ended to be safe, and the plugin is in quarantine. | [Read a plugin's state](24-use-plugins.md#read-a-plugins-state) |
| Every session shows the proxy's address | Axis does not trust the reverse proxy. | [Run behind a reverse proxy](13-run-behind-a-reverse-proxy.md) |
| The Identify page holds a folder as **Likely** or **Unknown** | Axis is not sure what the folder holds. It waits for you. | [Recognize movies and series on disk](06-identify-movies-and-series-on-disk.md) |
| A file's page says **Could not be read**, or the file plays with errors | The file is damaged or cut short. Axis does not replace it by itself. | [Delete or replace one file](05-imports-leftovers-and-cleanup-jobs.md#delete-or-replace-one-file) |
| A file's page says "Complete scans no longer find this file on its disk" | The file is missing. Axis searches for a monitored title by itself, and removes the record after 30 days. | [Replace a missing file](05-imports-leftovers-and-cleanup-jobs.md#replace-a-missing-file) |
| "No helper program is run: the sandbox is enforced, and this machine lacks" a layer | **Sandbox for helper programs** is **Enforce**, and the kernel or the container runtime does not offer a required layer. Nothing is probed, converted or fetched from YouTube. | **System**, then **Health**, then **Helper programs**; [The helper programs' sandbox](../deploy/README.md#the-helper-programs-sandbox) |
| "The helper programs run without" a layer | The sandbox is best effort, and a required layer is missing on this machine. Axis works, with less protection. Without the file system rules, YouTube is held (see [YouTube cannot run](#youtube-cannot-run)). | **System**, then **Health**, then **Helper programs**; [The helper programs' sandbox](../deploy/README.md#the-helper-programs-sandbox) |
| "could not be started: it was not run, because its sandbox could not be set up:" and a reason | A probe, a conversion or a YouTube download was refused by the sandbox. The reason says which layer or folder. | **System**, then **Health**, then **Helper programs** |
| "Axis cannot write its log files:" or "Axis writes no log files since it started:" and a reason | The log folder can't be created or written: the data volume is full or read-only, the folder belongs to another user, every user may write it, or a symbolic link is at a log file's name. Axis goes on, and its log still goes to standard error. | **System**, then **Health**, then **Log files**; [Log files](../deploy/README.md#log-files) |
| A worker's request fails, and the worker's log says the daemon refused it | The worker's token is wrong, or the worker is of another release. `api.log` has one line for each of its requests, with the status Axis answered. | **System**, then **Health**, then **Log files**; [Run conversions on a worker](11-run-conversions-on-a-worker.md#what-can-go-wrong) |

## Verified

- Every message on this page is quoted from Axis's code, from the version
  that this guide describes. The pages that each row links to say what was
  run against a real service.
- The messages about the database were seen in the review's runs and in
  the test suite. The messages about imports, conversions, workers,
  YouTube, the helper programs' sandbox and the outbound interface are
  covered by the test suite, with
  stand-ins for the services. So are the messages about the log files. None of the rows was checked against every
  real service that can cause it.
