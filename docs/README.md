# The Axis user guide

This guide shows you how to use Axis by what you want to do. Each page is a
worked example, from what you need first to what can go wrong. Each page
ends with a **Verified** note that says what has run on a real server and
what has only run in tests. Read that note before you rely on a page.

Axis is early software. Do not point it at a library you care about until
you have read the note on the page you are following.

When something goes wrong, start at
[Troubleshoot by symptom](23-troubleshoot-by-symptom.md).

To install Axis, and for container, Kubernetes and Podman detail, see
[the deployment notes](../deploy/README.md). This guide links to them and
does not repeat them.

## Modules

Axis manages each kind of media in a module. An administrator switches a
module on or off under **System**, then **General**, then **Modules**. This
table lists each module, what it manages, the pages that cover it, and what
it does not do yet. A page that lists what Axis can do for "movies and
series" says what it does for books and music, and where it does nothing for
them.

| Module | What it manages | Guide pages | Not supported yet |
| --- | --- | --- | --- |
| Movies (`movies`) | Movies: finding, downloading, importing, and replacing nothing without your word | [Find and download a movie](04-find-and-download-a-movie.md) | None that the guide knows of. See each page's **Verified** note. |
| TV (`tv`) | Series, seasons and episodes, and the calendar | [Add a series](07-add-a-series.md) | None that the guide knows of. See the **Verified** note of that page. |
| Books (`books`) | Ebooks: finding by title, author or ISBN, downloading, filing in a folder that Axis keeps or handing to Calibre-Web-Automated, filing the ebook files that you put into an import folder, recognizing the books already in a Books folder or a Calibre library, following a series or an author so that Axis adds their books, searching a site for books and fetching them from it without an indexer (a direct source: Project Gutenberg, Standard Ebooks, Library Genesis, or one from a file), asking a channel of an IRC network for books, listing two files of one book on Duplicates, requests of other people for a book, in Axis's own pages and in the request portal, reading in the browser, sending a book to a Kindle by mail, also when it arrives or when a followed series or author has a new book, and an EPUB copy of each MOBI, AZW or AZW3 book for reading, downloading and sending, while the book's own file stays as it is | [Find and download a book](29-find-and-download-a-book.md), [Hand books to Calibre-Web-Automated](30-hand-books-to-calibre-web-automated.md), [Put books into an import folder](33-put-books-into-an-import-folder.md), [Recognize the books you already have](34-recognize-the-books-you-already-have.md), [Follow a book series](35-follow-a-book-series.md), [Follow an author](36-follow-an-author.md), [Get books from a direct source](37-get-books-from-a-direct-source.md), [Get books from IRC](38-get-books-from-irc.md), [Read a book, download it, or send it to a Kindle](31-read-or-download-a-book.md) | Reading, downloading or sending a book in the request portal, sending through a Gmail sign-in instead of an app password, sending to an address that is not a Kindle's, following a series or an author that only Open Library knows, reading or downloading a book from a Calibre library, converting PDF or other formats, and taking a book from an archive in an IRC channel |
| Music (`music`) | Albums: finding an artist or an album in MusicBrainz, also from the search box at the top of the page (artists, and the albums that Axis has stored), adding an album or the albums of an artist that you tick, following an artist so that Axis adds the artist's new albums, choosing the release whose songs count, searching the indexers for an album, by itself a few albums at a time or when you ask, with why each release was taken or refused, asking Soulseek for it through an slskd that you run (off by default), downloading the best release, importing it (checking each audio file, matching the files to a release, and filing the songs the album lacks into its Music folder, or holding a download that brings part of them for your answer), writing MusicBrainz's facts into the tags of the MP3 and FLAC songs it files (Write tags at import, and each import folder's own switch, off by default), the album's state, removing an album with its files kept or moved to the recycle folder, playing its songs in the browser, one after another, or in another player from a list of links (for administrators), recognizing the albums already in a Music folder without changing a file (Music on disk), getting the few songs that albums lack (Missing songs), filing the album folders that you put into an import folder, and listing two copies of an album on Duplicates, with Delete this copy and Keep both, and comparing the tags of the MP3 and FLAC files already in a Music folder with MusicBrainz and writing the changes that you confirm (Fix tags, off by default) | [Find and download music](39-find-and-download-music.md), [Fix the tags of files in your library](39-find-and-download-music.md#fix-the-tags-of-files-in-your-library), [Play music in Axis](40-play-music-in-axis.md), [Follow an artist](42-follow-an-artist.md), [Recognize the music you already have](43-recognize-the-music-you-already-have.md), [Put music into an import folder](44-put-music-into-an-import-folder.md) | Converting a song to play it, playing a song for someone who isn't an administrator, renaming files already in a library to fit their tags, writing tags into Ogg Vorbis, Opus or M4A files, recognizing songs on their own, requests for an album, finding an album by its title on MusicBrainz from the search box at the top of the page, changing which formats a format profile takes (its wait and the words it never accepts can be changed), and converting at import |
| YouTube | Single videos from YouTube, in a library folder of their own | [Download a video from YouTube](17-download-from-youtube.md) | |

Audiobooks and games are planned and have no module yet. A library folder
can already be added for **Audiobooks**, and Axis scans it, but it finds
and downloads nothing for it. A **Music** library folder is where albums go
once Axis imports them, and Axis scans it and recognizes the albums already
in it. Axis searches for and downloads an album only when it has a Music
folder.

## Start here

| I want to | Page |
| --- | --- |
| Install Axis beside my existing stack and look at my library without changing it | [Install and look read-only](01-install-and-look-read-only.md) |
| Tell Axis about my disks and my movie, TV and book folders | [Add disks and library folders](02-add-disks-and-library-folders.md) |
| Connect my indexers and download clients, and understand each test result | [Connect indexers and download clients](03-connect-indexers-and-download-clients.md) |

## Find, download and import

| I want to | Page |
| --- | --- |
| Add a movie, and read why Axis chose a release | [Find and download a movie](04-find-and-download-a-movie.md) |
| Search only what I have, without asking an outside service | [Search your library only](04-find-and-download-a-movie.md#search-your-library-only) |
| Show only one genre, decade, author, series or artist of my collection | [Filter a list](04-find-and-download-a-movie.md#filter-a-list) |
| Sort my movies, series, books or albums, and jump to a letter | [Sort a list and jump to a letter](04-find-and-download-a-movie.md#sort-a-list-and-jump-to-a-letter) |
| Understand how an import moves files, clear leftovers, and use my own cleanup job | [Imports, leftovers and your own cleanup jobs](05-imports-leftovers-and-cleanup-jobs.md) |
| Clean up a movie or an episode that has more than one file | [Clean up duplicates](05-imports-leftovers-and-cleanup-jobs.md#clean-up-duplicates) |
| Have Axis recognize what is already on my disks, and review its doubts | [Recognize movies and series on disk](06-identify-movies-and-series-on-disk.md) |
| Decide whether Axis ever replaces a file with a better release | [Choose whether Axis replaces a file with a better release](04-find-and-download-a-movie.md#choose-whether-axis-replaces-a-file-with-a-better-release) |
| Add a series, and use season packs and the calendar | [Add a series](07-add-a-series.md) |
| Add a movie or a series from my phone, and check on it later | [Use Axis from a phone](15-use-axis-from-a-phone.md) |
| Migrate my movies from Radarr and my series from Sonarr, with their profiles, folders and files | [Migrate from Radarr and Sonarr](16-migrate-from-radarr-and-sonarr.md) |
| Download one video from YouTube into a library folder of its own | [Download a video from YouTube](17-download-from-youtube.md) |
| Keep a list of the ebooks I want, found by title, author or ISBN, and have Axis download them and file them | [Find and download a book](29-find-and-download-a-book.md) |
| Find out why a downloaded book was not filed | [How Axis checks and files a book](29-find-and-download-a-book.md#how-axis-checks-and-files-a-book) |
| Read why Axis chose a release of a book | [Read why Axis chose a release](29-find-and-download-a-book.md#read-why-axis-chose-a-release) |
| See the series of my books and their order, from Hardcover | [Sign Axis in to Hardcover](29-find-and-download-a-book.md#sign-axis-in-to-hardcover) |
| Have Axis hand each book it downloads to Calibre-Web-Automated instead of keeping it | [Hand books to Calibre-Web-Automated](30-hand-books-to-calibre-web-automated.md) |
| Copy the ebook files I already have into a folder, and have Axis file each one as its book | [Put books into an import folder](33-put-books-into-an-import-folder.md) |
| Find out why a file in the import folder was not filed | [What stays in the folder](33-put-books-into-an-import-folder.md#what-stays-in-the-folder) |
| Have Axis recognize the ebooks already in my Books folder, or read my Calibre library, so that it doesn't download them again | [Recognize the books you already have](34-recognize-the-books-you-already-have.md) |
| See two files of one book, and delete the one I don't want | [See two files of one book on Duplicates](34-recognize-the-books-you-already-have.md#see-two-files-of-one-book-on-duplicates) |
| Follow a book series, so that Axis adds its books now and each new one as it comes out | [Follow a book series](35-follow-a-book-series.md) |
| Follow an author, and have Axis add only their new books, or the books I choose from a list of all of them | [Follow an author](36-follow-an-author.md) |
| Have Axis search Project Gutenberg, Standard Ebooks, Library Genesis or another site for my books, and fetch them from it itself | [Get books from a direct source](37-get-books-from-a-direct-source.md) |
| Have Axis ask a channel of an IRC network for my books | [Get books from IRC](38-get-books-from-irc.md) |
| Find out why Axis stopped asking the IRC channel, or decide about a server that it doesn't know | [Troubleshooting](38-get-books-from-irc.md#troubleshooting), [Trust a server](38-get-books-from-irc.md#trust-a-server) |
| Find out why a book source stopped answering | [Troubleshooting](37-get-books-from-a-direct-source.md#troubleshooting) |
| Find out whether Calibre-Web-Automated took a book, or take its file back | [What "Handed over" does and doesn't say](30-hand-books-to-calibre-web-automated.md#what-handed-over-does-and-doesnt-say) |
| Read a book in my browser, or download its file to read elsewhere | [Read a book, download it, or send it to a Kindle](31-read-or-download-a-book.md) |
| Send a book to my Kindle by mail, now or when it arrives | [Send a book to your Kindle](31-read-or-download-a-book.md#send-a-book-to-your-kindle) |
| Send books to a family member's Kindle from my own account | [Add a family member's Kindle to your account](31-read-or-download-a-book.md#add-a-family-members-kindle-to-your-account) |
| Set up the mail server that sends books to a Kindle | [Set up sending books to a Kindle](31-read-or-download-a-book.md#set-up-sending-books-to-a-kindle) |
| Let a user read and download books | [Let a user read and download books](31-read-or-download-a-book.md#let-a-user-read-and-download-books) |
| Keep a list of the albums I want, found by artist or title in MusicBrainz, or ticked on an artist's list, and have Axis download them into a Music folder | [Find and download music](39-find-and-download-music.md) |
| Have Axis add an artist's new albums, or all of its albums that I review first | [Follow an artist](42-follow-an-artist.md) |
| Play an album in my browser, or in VLC from a list of links | [Play music in Axis](40-play-music-in-axis.md) |
| Choose which edition of an album its songs are counted against | [Choose the release whose songs count](39-find-and-download-music.md#choose-the-release-whose-songs-count) |
| Have Axis recognize the albums already in my Music folder without changing a file, so that it doesn't download them again | [Recognize the music you already have](43-recognize-the-music-you-already-have.md) |
| Get the few songs that my albums lack | [Get the missing songs of albums that lack a few](43-recognize-the-music-you-already-have.md#get-the-missing-songs-of-albums-that-lack-a-few) |
| Copy the album folders I already have into a folder, and have Axis file each album into my Music folder | [Put music into an import folder](44-put-music-into-an-import-folder.md) |
| Have Axis ask Soulseek for an album through slskd, when my indexers don't have it in the format I prefer | [Get music from Soulseek](45-get-music-from-soulseek.md) |
| Find out why Axis stopped asking Soulseek | [When Axis stops](45-get-music-from-soulseek.md#when-axis-stops) |
| Find out why a folder in the music import folder was not filed | [What waits for you](44-put-music-into-an-import-folder.md#what-waits-for-you) |
| Delete one of two copies of an album, or keep both | [Two copies of an album](05-imports-leftovers-and-cleanup-jobs.md#two-copies-of-an-album) |
| Download an album, and see why Axis chose its release | [Search for an album and download it](39-find-and-download-music.md#search-for-an-album-and-download-it), [Read why Axis chose a release](39-find-and-download-music.md#read-why-axis-chose-a-release) |
| Replace the files of an album that I have with those of a release that I grabbed myself | [Replace an album's files with a download's](39-find-and-download-music.md#replace-an-albums-files-with-a-downloads) |
| Fix the tags of music that I already have, undo it, or let the originals go | [Fix the tags of files in your library](39-find-and-download-music.md#fix-the-tags-of-files-in-your-library) |
| Give the files and folders of my albums the names of the naming choice, and undo it | [Rename albums to the naming choice](39-find-and-download-music.md#rename-albums-to-the-naming-choice) |
| Fetch the definitions of other torrent sites from Jackett's repository, update them, and put an earlier version back | [Fetch site definitions from Jackett](18-fetch-site-definitions-from-jackett.md) |

## Save space

| I want to | Page |
| --- | --- |
| See what converting would save | [See what converting would save](08-see-what-converting-would-save.md) |
| Try a conversion and prove a profile | [Prove a profile with trials](09-prove-a-profile-with-trials.md) |
| Convert a whole library, one file at a time | [Convert a whole library](10-convert-a-whole-library.md) |
| Do the conversions on a faster machine with a GPU | [Run conversions on a worker](11-run-conversions-on-a-worker.md) |

## Run Axis

| I want to | Page |
| --- | --- |
| Find out from any page that something waits for me, and dismiss what I have seen | [See what needs your attention](19-see-what-needs-your-attention.md) |
| Pick a theme and manage accounts | [Themes and accounts](12-themes-and-accounts.md) |
| Let people who are not administrators ask for a movie or a series (not a book yet), and approve or decline what they ask for | [Let other people ask for titles](20-let-other-people-ask-for-titles.md) |
| Put Axis behind a reverse proxy | [Run behind a reverse proxy](13-run-behind-a-reverse-proxy.md) |
| Send Axis's own connections through a VPN, and know what stops while the VPN is down | [Send Axis's connections through a VPN](22-send-axis-traffic-through-a-vpn.md) |
| Let Plex or Jellyfin see what Axis imports, and map their paths to Axis's | [Use Plex or Jellyfin beside Axis](21-use-plex-or-jellyfin-beside-axis.md) |
| Have a phone app play my music from Navidrome, and tell Navidrome when Axis files an album | [Listen on a phone through Navidrome](41-listen-on-a-phone-through-navidrome.md) |
| Turn plugins on, and approve, set up and stop one | [Use plugins](24-use-plugins.md) |
| Let an agent or a script drive conversions with an API token: profiles, trials, proving and standing runs | [Let an agent or a script drive Axis](35-drive-axis-from-an-agent-or-script.md) |
| Run a script of mine when a download finishes or a conversion fails, or let it decide | [Run scripts on events](25-run-scripts-on-events.md) |
| Be told by Discord, ntfy, Gotify, a Matrix room, or a server of mine when something needs my attention | [Get notices outside Axis](26-get-notices-outside-axis.md) |
| Run a small Matrix server of my own, so that Axis's notices reach a Matrix app on my phone | [Run your own Matrix server for notices](32-run-your-own-matrix-server.md) |
| Refuse or prefer releases, keep quiet hours, and keep files from being replaced or deleted | [Filter, delay and protect](27-filter-delay-and-protect.md) |
| Find the cause of a problem from what I see | [Troubleshoot by symptom](23-troubleshoot-by-symptom.md) |
| Report a problem, myself or through an agent that looks after Axis, with the evidence and without private data | [Report a problem](REPORTING.md) |
| Have an AI agent install and set up Axis for me, and know what it must ask me first | [Set up Axis for a person: notes for agents](AGENTS-setup.md) |
| Have an AI agent change the code or the documents of Axis | [Work in this repository: notes for agents](AGENTS-contributing.md) |
| Back up and restore the database, check data checksums, and find out what is wrong when the database is the problem | [Back up, restore, and repair the database](14-back-up-restore-and-repair-the-database.md) |
| Choose how long Axis keeps the history of movies, series, downloads, and imports | [Choose how long Axis keeps history](14-back-up-restore-and-repair-the-database.md#choose-how-long-axis-keeps-history) |

## Contribute

| I want to | Page |
| --- | --- |
| Repair a site definition when a torrent site changes its pages, with a test | [How to repair an indexer definition](CONTRIBUTING-definitions.md) |
| Write or repair the definition of a direct source of books | [Definitions of direct sources](CONTRIBUTING-definitions.md#definitions-of-direct-sources) |
| Write a plugin in C | [Write a plugin](28-write-a-plugin.md) |
| Keep what Axis is built on current, or review a pull request from Renovate | [Keep what Axis is built on current](CONTRIBUTING-dependencies.md) |
| Look up a function of the plugin interface | [The plugin interface](PLUGIN-API.md) |
| Look up an event, a decision, or a variable of a script | [Plugin events and decisions](PLUGIN-EVENTS.md) |
| Change how plugins work inside Axis | [How plugins work inside](PLUGIN-INTERNALS.md) |

## How the pages are written

- Every example title, host name and path is made up. Example hosts use
  `example.com`.
- A label in **bold** is the text Axis shows on the page.
- The screenshots come from a demo instance filled with made-up titles,
  in the default theme. [`SCREENSHOTS.md`](SCREENSHOTS.md) says what each
  one shows and how to take them all again with one command.
