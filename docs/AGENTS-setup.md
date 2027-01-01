# Set up Axis for a person: notes for agents

This page is for an AI agent that installs, configures or looks after Axis on a
person's server. It says what order to work in, what to check, and what is the
person's decision and not yours. It does not repeat the guide: it points to the
page that has each step.

If you run Claude Code in a copy of this repository, the `axis-setup` skill
(`.claude/skills/axis-setup/SKILL.md`) walks through this page a step at a
time, with the questions to ask and what to check before each next step.

The `matrix-server-setup` skill (`.claude/skills/matrix-server-setup/SKILL.md`)
does the same for a person who wants a Matrix server of their own for Axis's
notices, following [Run your own Matrix server for notices](32-run-your-own-matrix-server.md).

If you change the code or the documents of Axis, read
[Work in this repository](AGENTS-contributing.md) instead.

## Rules that hold throughout

- **Look before you write.** Start with the media mounted read-only. Axis can
  then scan and show the library and cannot change a byte of it.
- **The person decides what changes their files and their other services.** Ask
  before any of these, each time, and say what you will do:
  - mounting a disk so that Axis can write to it, and switching off read-only
    storage in Axis;
  - deleting or moving a file in the library, by Axis or by a command of yours;
  - stopping, removing or reconfiguring another service, such as Radarr, Sonarr,
    a download client, a media server or a reverse proxy;
  - making anything reachable from the internet.
- **Secrets stay out of the conversation.** Do not print a password, a token or
  an API key, and do not put one in a command line or a compose file. Write it
  to a file that only its user can read, from standard input. When the person
  must choose a password, give them the command to run themselves.
- **Keep notes about the person's install out of the repository.** If you
  keep notes for later sittings, such as host names, paths and which services
  run, write them to `CLAUDE.md` at the top of the checkout, which git
  ignores, or outside the checkout. Never write them to a tracked file, and
  never put a secret in them.
- **Report what you checked and what you did not.** Each page of the guide ends
  with a **Verified** note that says what ran on a real server. Read it before
  you rely on the page, and tell the person when you follow a step that the note
  marks as not run.
- **Do not guess a setting.** Every setting is in
  [the deployment guide](../deploy/README.md). A setting that is not there does
  not exist.

## Choose how to run it

Axis runs in a container, beside PostgreSQL. Choose one example and follow its
own README:

| The person has | Use |
| --- | --- |
| Docker or Podman, and wants to look first | [The Compose example](../deploy/examples/compose/README.md) |
| Nothing yet, and wants indexers and download clients too | [The full-stack example](../deploy/examples/compose-full/README.md) |
| Traefik, or wants HTTPS and a host name | [The Traefik example](../deploy/examples/traefik/README.md) |
| Kubernetes | [The Kubernetes example](../deploy/examples/kubernetes/README.md) |
| Podman with systemd | [The Quadlet example](../deploy/examples/quadlet/README.md) |

Use a released image tag, not `latest` or `nightly`, unless the person asks for
one of those. The quick start in [the README](../README.md#quick-start) names
the current tag.

## The order to work in

1. **Install and look.** Follow
   [Install and look read-only](01-install-and-look-read-only.md). The first
   administrator is made with a one-time setup token from the log of Axis. The
   person opens the setup page and chooses the password; you do not.
2. **Check that it runs.** The container reports healthy, the login page
   answers, and the log has a line that begins `schema check: the database has
   every object the migrations make`. Read the log for lines marked `ERROR` or
   `WARNING` and explain each one to the person.
3. **Add the disks and library folders.** Follow
   [Add disks and library folders](02-add-disks-and-library-folders.md), and
   wait for the first complete scan.
4. **Let Axis recognize what is on disk.** Follow
   [Recognize movies and series on disk](06-identify-movies-and-series-on-disk.md).
   A doubt that Axis raises is the person's to confirm.
5. **Connect indexers and download clients.** Follow
   [Connect indexers and download clients](03-connect-indexers-and-download-clients.md).
   Each has a test: run it and read the sentence it gives.
6. **Only then let Axis write.** Mount the disks read-write and switch off
   read-only storage when the person says so. Try one movie from start to end
   with [Find and download a movie](04-find-and-download-a-movie.md) before
   anything larger.

After that, each of these is optional and has its own page:

| The person wants to | Page |
| --- | --- |
| Find and download ebooks, hand them to Calibre-Web-Automated, or read them in the browser | [Find and download a book](29-find-and-download-a-book.md), [Hand books to Calibre-Web-Automated](30-hand-books-to-calibre-web-automated.md), [Read or download a book](31-read-or-download-a-book.md) |
| Have Axis add every book of a series, or each new book of an author | [Follow a book series](35-follow-a-book-series.md), [Follow an author](36-follow-an-author.md); both need Axis signed in to Hardcover |
| Have Axis add an artist's new albums | [Follow an artist](42-follow-an-artist.md); needs the Music module, and no account of MusicBrainz |
| Have Axis search a site for ebooks (Project Gutenberg, Standard Ebooks or Library Genesis), and fetch them from it itself | [Get books from a direct source](37-get-books-from-a-direct-source.md); the person gives the address of the Library Genesis site, or a contact address for Project Gutenberg, and switches the source on themselves |
| Have Axis mail ebooks to a Kindle | [Read a book, download it, or send it to a Kindle](31-read-or-download-a-book.md#set-up-sending-books-to-a-kindle); the person makes the Gmail account and its app password, which an agent never types for them, and each person approves their Kindle's address at Amazon |
| Play the albums in a browser, or in VLC from a list of links | [Play music in Axis](40-play-music-in-axis.md); only an administrator can play, and no browser was tried, so say that the next song may not start by itself |
| Keep a list of the albums the person wants, found in MusicBrainz, downloaded and filed into a Music folder | [Find and download music](39-find-and-download-music.md); the person chooses the naming, and may give an email address or a web page of their own as the contact for MusicBrainz |
| Have Axis recognize the albums already in the person's Music folder | [Recognize the music you already have](43-recognize-the-music-you-already-have.md); it changes no file, and adds each album with its switch off; the person answers the folders that wait and decides which albums to get whole |
| Have Axis file the album folders that the person copies into a folder | [Put music into an import folder](44-put-music-into-an-import-folder.md); it moves files, so the person chooses the Music folder it files into, whether it adds albums and whether it cleans up after filing (both off by default), and answers what waits |
| Have Axis ask Soulseek for albums | [Get music from Soulseek](45-get-music-from-soulseek.md); the person runs slskd with their own Soulseek account, reads the network's rules, confirms the account on its page and switches the searches on; never do those steps for them, and leave the schedule's switch off unless they ask for it |
| Have Axis ask an IRC channel for ebooks | [Get books from IRC](38-get-books-from-irc.md); the person chooses the nickname, switches it on, and decides about each server that Axis doesn't know |
| Move from Radarr and Sonarr | [Migrate from Radarr and Sonarr](16-migrate-from-radarr-and-sonarr.md) |
| Let other people ask for titles, with or without the request portal | [Let other people ask for titles](20-let-other-people-ask-for-titles.md) |
| Get notices in Matrix, Discord, ntfy or Gotify | [Get notices outside Axis](26-get-notices-outside-axis.md) |
| Run a Matrix server of their own for the notices | [Run your own Matrix server for notices](32-run-your-own-matrix-server.md), with the `matrix-server-setup` skill |
| Have Plex or Jellyfin see what Axis imports | [Use Plex or Jellyfin beside Axis](21-use-plex-or-jellyfin-beside-axis.md) |
| Have Navidrome see the albums that Axis files | [Listen on a phone through Navidrome](41-listen-on-a-phone-through-navidrome.md) |
| Convert files to save space, on this server or a worker | [Convert a whole library](10-convert-a-whole-library.md), [Run conversions on a worker](11-run-conversions-on-a-worker.md) |
| Reach Axis through a reverse proxy | [Run behind a reverse proxy](13-run-behind-a-reverse-proxy.md) |
| Back up and restore the database | [Back up, restore and repair the database](14-back-up-restore-and-repair-the-database.md) |

## Things that are easy to get wrong

- **Radarr and Sonarr beside Axis.** While both manage the same library, both
  download and import. Axis reads them through their own APIs and changes
  nothing in them. Do not stop or remove them unless the person asks.
- **Books are a module that is off.** Ask the person whether they want books,
  then switch the Books module on with them. Axis does not read Readarr.
  People can then ask for a book as for a movie, in Axis's own pages and in
  the request portal. Following a series or an author needs Axis
  signed in to Hardcover, which the person approves.
  [The modules](README.md#modules) lists what each module does not do.
- **A direct source of books is the person's decision.** Don't install one or
  switch one on because it would find more. What its terms and the law allow
  is the person's to answer for. Axis has no address of Library Genesis:
  don't look for one or suggest one. The person gives it. The source's card
  links to a page that shows which addresses answer, for the person to open.
  Project Gutenberg gets an email address of the person's with each search:
  ask which one to use, say who gets it, and never make one up.
- **IRC is the person's decision, and more so.** Everyone in the channel sees
  the nickname and the titles, and programs have been banned there. Don't choose
  the nickname, switch IRC on, or trust a server for the person. Others in the
  channel may see the person's internet address, or a part of it, and the bot
  that gives a file always sees it: say so before it's switched on. When Axis
  was removed or banned, don't select **Try the connection**, which is all that
  ends the stop: tell the person, who asks the channel's operators.
- **Requests need defaults.** A request is approved automatically only when a
  default library folder and quality profile are set for its kind. Until then
  every request waits for an administrator. Set the defaults before the first
  account for another person is made.
- **The request portal.** It is a second container with a host name of its own.
  An administrator's password is never typed into it. Its two networks are
  internal; with rootful Podman and firewalld they need the step in
  [the Traefik example](../deploy/examples/traefik/README.md#the-request-portal).
- **A movie in cinemas is not searched for at once.** A movie is searched from
  the day it is out to buy, rent or stream (90 days after the cinema when TMDb
  gives no such day) unless its **Search from** setting says otherwise. Its
  page says "Not available yet", the date and which of the two it is. That is
  not a fault.
- **Axis keeps the first file.** By default Axis never replaces a file with a
  better release by itself. Do not switch that on unless the person asks.
- **An upgrade.** Change the image tag and start the container again. Axis
  applies its migrations when it starts. Back up the database first, as
  [Back up, restore and repair the database](14-back-up-restore-and-repair-the-database.md)
  describes.

## When something goes wrong

1. Read the sentence Axis shows. Most say what to do.
2. Search [Troubleshoot by symptom](23-troubleshoot-by-symptom.md) for its
   words.
3. Read the **What can go wrong** table on the page for the part you use.
4. Read the log around the time it happened: standard error of the `axis`
   container, or Axis's own files in `logs/` in its data directory
   (`/var/lib/axis/logs` in the image). `axis.log` has the same lines as
   standard error; `access.log` has a line for each request with its status,
   so a page that failed shows there; `api.log` has a worker's and the
   request portal's requests ([Log files](../deploy/README.md#log-files)).
5. If it is a fault in Axis, follow [Report a problem](REPORTING.md). File a
   report only when the person asked for it or approved it, show them the
   finished report first, and redact it as that page says.
