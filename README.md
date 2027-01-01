# Axis

[![checks](https://github.com/averagenative/axis/actions/workflows/checks.yml/badge.svg?branch=main)](https://github.com/averagenative/axis/actions/workflows/checks.yml)

Axis is one media engine, written in C, that looks after a media collection on
a server you run yourself. It does the work that is usually spread over
several separate managers (Radarr, Sonarr and the scripts around them): it
finds movies and series, has them downloaded, imports them under names that
Plex and Jellyfin read, and looks after the library afterwards.

What Axis is not:

- **Not a download client.** Axis downloads nothing itself. It drives the
  programs you already run: SABnzbd, Deluge and qBittorrent, and yt-dlp for
  YouTube. It searches your Usenet indexers and torrent sites itself, or
  through Prowlarr if you run it.
- **Not a media server.** Plex and Jellyfin stay your players. Axis tells
  them which folder changed.
- **Young.** Axis is early software. Version 1.0.0 is its first release.
  Start read-only and keep backups. See [Status](#status).

Axis is a single daemon, `axisd`, with a PostgreSQL database and a
server-rendered web interface built with
[htmx-glib](https://git.podbielniak.com/zachpodbielniak/htmx-glib) and htmx.
There is no Node and no JavaScript build. Axis is designed to run in a
container, with Compose or Kubernetes.

## What it looks like

The movies in the library and the ones Axis is still looking for:

![The Movies page, with a poster for each movie marked Wanted or In library](docs/images/readme-movies.png)

One movie's page, with its files and what the last search found:

![The page of one movie that is in the library](docs/images/readme-movie.png)

The same Movies page on a phone:

<img src="docs/images/readme-movies-phone.png" alt="The Movies page on a phone" width="320">

The screenshots come from a throwaway installation that holds only
public-domain and freely licensed films, with placeholder files. Posters and
details are from TMDb.

## What you can do today

Each item links to its page in the [user guide](docs/README.md).

- **Find and download movies and series.** You add a title. Axis asks your
  indexers, picks the best release that your quality profile accepts, sends
  it to your download client, and imports the result. It keeps every release
  it considered, with the reasons.
  ([Movies](docs/04-find-and-download-a-movie.md),
  [series](docs/07-add-a-series.md))
- **Take over when you know better.** Search by hand and grab a release
  yourself, grab one by force, block a release, replace a download in
  flight, or delete a download whose import is blocked.
  ([By hand](docs/04-find-and-download-a-movie.md#search-by-hand-and-choose-a-release),
  [delete a download](docs/05-imports-leftovers-and-cleanup-jobs.md#delete-a-download-you-do-not-want))
- **Follow anime.** Mark a series as anime, and Axis matches releases that
  are numbered 1, 2, 3 across seasons to seasons and episodes. This needs a
  TheTVDB key and is partly built.
  ([Anime series](docs/07-add-a-series.md#anime-series))
- **Discover something to watch.** The Discover pages list what is popular,
  trending, released to buy or stream, in cinemas or on the air, coming soon
  and top rated on TMDb, and recommendations from what you have. You add a
  title in one step, and a title's page has a **More like this** card.
  ([Add from a list](docs/04-find-and-download-a-movie.md#add-several-movies-from-a-list),
  [a movie that is out](docs/04-find-and-download-a-movie.md#find-a-movie-that-is-out-to-buy-or-stream))
- **Migrate from Radarr and Sonarr.** Axis reads their APIs, read-only, and
  takes over your titles and the files you have, where they are. It moves
  and renames nothing, and searches for nothing until you start it. Without
  a TheTVDB key, a series from Sonarr comes over only when TMDb numbers it
  as Sonarr does.
  ([Migrate](docs/16-migrate-from-radarr-and-sonarr.md))
- **Download a video from YouTube.** One video at a time, through yt-dlp,
  into a library folder of its own. Playlists and channels are planned.
  ([YouTube](docs/17-download-from-youtube.md))
- **Add more torrent sites.** Axis runs site definitions in the community
  format for public sites that need no login, and can fetch them from
  Jackett's repository to your server. Sites that need a login are planned.
  ([Indexers and clients](docs/03-connect-indexers-and-download-clients.md),
  [fetch definitions](docs/18-fetch-site-definitions-from-jackett.md))
- **Know the library and what is on its disks.** Axis indexes many
  independent disks, recognizes a disk by a marker file and never by its
  path, and shows where the space goes, with duplicates and leftovers. It
  matches the movies and series already there to their titles, and holds
  its doubts for you to review.
  ([Disks](docs/02-add-disks-and-library-folders.md),
  [identify](docs/06-identify-movies-and-series-on-disk.md),
  [leftovers](docs/05-imports-leftovers-and-cleanup-jobs.md))
- **Save space with checked conversions.** Axis estimates what re-encoding
  would save, has you prove a profile with trials, and then converts a
  library one file at a time. A separate worker encodes, on the same machine
  or on another one with a GPU. An original is replaced only after every
  check of the new file passes.
  ([Estimate](docs/08-see-what-converting-would-save.md),
  [trials](docs/09-prove-a-profile-with-trials.md),
  [whole library](docs/10-convert-a-whole-library.md),
  [worker](docs/11-run-conversions-on-a-worker.md))
- **See what needs attention.** A bell on every page gathers what waits for
  a person, such as a blocked import or a disk that is away. Today it is for
  administrators only.
  ([Needs attention](docs/19-see-what-needs-your-attention.md))

- **Let other people ask for titles.** People who are not administrators ask
  for a movie, for seasons of a series or for a book, and an administrator
  approves or declines. They ask in Axis's own pages, or in the request
  portal, a separate small site for people who see nothing else of Axis.
  ([Requests](docs/20-let-other-people-ask-for-titles.md))

- **Extend it.** Plugins written in C hear what happens, have a say in what
  Axis does, and bring kinds of indexer, download client and details provider.
  Axis brings five: run scripts on events, send notifications, and filter,
  delay and protect. All of it is off until you turn it on, and a plugin that
  crashes is switched off.
  ([Use plugins](docs/24-use-plugins.md),
  [run scripts](docs/25-run-scripts-on-events.md),
  [write one](docs/28-write-a-plugin.md))

- **Download books.** The Books module, off until you switch it on, finds
  an ebook by its title, its author or an ISBN in Open Library or
  Hardcover, searches your indexers for it, downloads it, checks the file
  from inside, and files it in a library folder as Author/Title, or hands
  it to the ingest folder of Calibre-Web-Automated. Axis can also search a
  site, or ask an IRC channel, for books and fetch them itself, once an
  administrator switches that source on. A file locked by DRM is
  refused. A book can be read in the browser, an EPUB or a KEPUB rebuilt
  from a fixed list of elements, mailed as it is to a person's own Kindle
  through an SMTP server over TLS, and downloaded as it is, by an
  administrator or a user allowed to.
  ([Find and download a book](docs/29-find-and-download-a-book.md),
  [hand books to Calibre-Web-Automated](docs/30-hand-books-to-calibre-web-automated.md),
  [get books from a direct source](docs/37-get-books-from-a-direct-source.md),
  [get books from IRC](docs/38-get-books-from-irc.md),
  [read a book, download it, or send it to a Kindle](docs/31-read-or-download-a-book.md))

- **Keep a list of music.** The Music module, off until you switch it on,
  finds an artist or an album in MusicBrainz, adds an album or the albums
  of an artist that you tick, with its cover from the Cover Art Archive,
  counts its songs against the release you choose, searches your indexers
  for the albums a few at a time, and downloads the best release that the
  album's format profile accepts. It can also ask Soulseek for an album
  through an slskd that you run, once an administrator switches that on.
  Its import checks every audio file from
  inside, matches the files to a release of the album, and files only the
  songs the album lacks in its Music folder, as Artist/Album/NN - Title; a
  download that brings part of an album waits for you. It writes
  MusicBrainz's facts into the tags of the MP3 and FLAC songs that it
  files. For the songs that you already have, it shows what it would
  change, and writes only what you confirm; that is off until you switch it
  on, and can be undone while the originals are kept.
  ([Find and download music](docs/39-find-and-download-music.md),
  [get music from Soulseek](docs/45-get-music-from-soulseek.md),
  [Fix the tags of files in your library](docs/39-find-and-download-music.md#fix-the-tags-of-files-in-your-library))

Planned and not built: renaming music files, the rest of books, audiobooks,
games, moving files between disks, audio conversion and subtitles. The roadmap is in
[`openspec/project.md`](openspec/project.md).

## Status

Axis is early software. Start with your media mounted read-only, and keep
backups before you let it write to a library you care about. The
code and its tests are in the tree, but many parts have run only against test
doubles (hand-written stand-ins for a real service) or on one installation,
so expect corrections when a part first meets the real thing. Build progress
is documented in `openspec/project.md`:
[What has run against real services](openspec/project.md#what-has-run-against-real-services)
says what has been run for real, and
[Known limits](openspec/project.md#known-limits) lists everything known to be
unverified, weak or missing. Each guide page also ends with a **Verified**
note. Axis writes nothing to a library while **Read-only storage** is on.

Version 1.1.0 is the current release. It adds Books (find, download, file,
read and send ebooks), an automation API, remote conversion workers and
standing conversion runs to 1.0.1, which was 1.0.0 with fixes and small
improvements to its pages. Version 1.0.0 is the first release. It holds everything planned for 1.0
([the list](openspec/project.md#the-10-release)), and more that its first
real installation asked for. Its release candidates were numbered
0.1.0-rc1 to 0.1.0-rc7; from 0.1.0-rc3 on they ran on that installation with a real library, against the
services it talks to, and the defects that run found are fixed in it. That
is still one installation in daily use, and the newest features have run
there for hours, not weeks, so keep backups.

## Quick start

This starts Axis and its database from the Compose example in
`deploy/examples/compose`, with your media mounted read-only, so Axis can
look and cannot change anything.

You need Linux, `git`, and Docker with the Compose plugin or Podman with
`podman compose`.

The image is `ghcr.io/averagenative/axis`. The release is published under
the tag `1.1.0` and under the moving tags `1.1` and `latest`, for amd64 and
arm64.
The tag `nightly` is the main branch as it was last night, for trying a
change before it is released.

1. Get the source, which holds the example files:

   ```sh
   git clone --recurse-submodules https://github.com/averagenative/axis.git
   cd axis
   ```

2. Get the image, in one of two ways:

   - **Pull the release.** The example already names this tag, so
     there is nothing to change:

     ```sh
     docker pull ghcr.io/averagenative/axis:1.1.0    # or: podman pull
     ```

   - **Build the image yourself.** This also needs GNU Make. It doesn't need
     a compiler or the C development packages on your machine, because the
     image is compiled inside a container. The image is tagged
     `localhost/axis:latest`:

     ```sh
     make container
     ```

     Then create a file named `.env` in `deploy/examples/compose` that holds
     the line `AXIS_IMAGE=localhost/axis:latest`.

3. Go to the example, and edit the lines marked `EDIT` in `compose.yaml`:
   one line for each disk, mounted whole, with `:ro` kept at the end.

   ```sh
   cd deploy/examples/compose
   ```

4. Make the three secret files with the commands in step 1 of the
   [example's README](deploy/examples/compose/README.md#steps). That README
   also has the notes for Podman and for a host with SELinux.
5. Start Axis, and find the one-time setup token in its log:

   ```sh
   docker compose up -d        # or: podman compose up -d
   docker compose logs --no-color --no-log-prefix axis | grep "one-time setup token" | tail -n 1
   ```

6. Open `http://127.0.0.1:7800/setup` and enter the token, which is the last
   word of that line. This creates the first administrator.

Where to go next:

- [Install and look read-only](docs/01-install-and-look-read-only.md) and
  [Add disks and library folders](docs/02-add-disks-and-library-folders.md)
  take you through the first run.
- To let Axis download and import, use the
  [full-stack example](deploy/examples/compose-full/README.md).
- For Kubernetes, Podman Quadlet, plain run commands, Traefik, a worker on
  another machine, every setting and backups, see
  [`deploy/README.md`](deploy/README.md).

## Build from source

You need Linux, GCC, GNU Make, pkg-config, and the development packages for
GLib, libsoup 3, json-glib, libpq and libsodium. The checks also need Clang
(for the fuzz targets), the sanitizer runtimes (`libasan`, `libubsan`) and
Python 3. Axis runs `ffmpeg`, `ffprobe` and `yt-dlp` as separate programs at
run time. The database is PostgreSQL 15 or later.

Clone with `git clone --recurse-submodules`, as in the quick start, and then:

```sh
make                              # builds axisd and axis-worker
make DEBUG=1 ASAN=1 UBSAN=1       # a debug build under both sanitizers
make release                      # the hardened build
```

A change is ready when four gates pass. Run them one at a time, and alone on
the machine. A gate can take longer than ten minutes.

The first two gates run in parallel. Give `make` a `-j` for the compilers:

```sh
make -j16 check
make -j16 fuzz
```

The test programs and the fuzz targets run several at a time by themselves:
one for each processor, and at most 16. To choose the number, set
`TEST_JOBS` or `FUZZ_JOBS`. Each program writes to a log of its own under
`build/`. The terminal shows one line for each program, with the time it
took. At the end, the terminal shows the whole log of each program that
failed, the ten slowest programs, and the names of the programs that failed.
With `TEST_JOBS=1` or `FUZZ_JOBS=1`, the programs run one after another,
write to the terminal, and stop at the first failure.

| Gate | What it runs | What it needs |
| --- | --- | --- |
| `make check` | `make check-made-up`, then every test under AddressSanitizer and UndefinedBehaviorSanitizer | Podman or Docker, for a throwaway PostgreSQL container |
| `make fuzz` | Every fuzz target for a fixed time | Clang |
| `make check-container` | Builds the image and checks its hardening, probes and secrets | Podman and `yq` |
| `make check-examples` | Runs the Compose, full-stack, Traefik and Quadlet examples for real | Podman, a Compose front end and user systemd |

The throwaway PostgreSQL keeps its data in memory, about 1 GB while 16 test
programs run. To keep the data on disk, set `AXIS_TEST_PG_ON_DISK=1`, and
expect the tests to wait for the disk. To test against a PostgreSQL server
of your own, set `AXIS_TEST_DATABASE_URL`. `make check` never touches a GPU: `make
check-hwenc` runs the hardware encoder tests when you ask for them.

### The checks on GitHub

Every push to `main` and every pull request to `main` runs the same four
gates on GitHub, each in a job named after it, by the workflow
[`.github/workflows/checks.yml`](.github/workflows/checks.yml). The badge at
the top of this page shows the result for the newest commit on `main`. A
commit whose four gates are green is ready to deploy.

On GitHub, `make check` runs on five machines at once. Four jobs, **check
1/4** to **check 4/4**, each run a quarter of the test programs, and one,
**check, all but the tests**, runs the rest. The job **make check** passes
only when all five have passed. To run one quarter on your own machine, give
the same command as its job, for example:

```sh
make -j16 check TEST_SHARD=3/4
```

The Makefile makes the quarters from how long each program took on GitHub
(`tests/test-times.txt`), and a new test program joins one by itself.

A change of documents alone does not wait for the long checks. The first
job, **decide which checks run**, compares the files that the change touches
with `main`. When every one is a document (under `openspec/` or `docs/`, a
`.md` file, `LICENSE` or `COPYRIGHT`), the test programs, the fuzz targets,
the image and the examples are skipped. **check the documents** runs
`make check-documents` for every change, and the four gates pass when it
passes. The pages of `docs/` that test programs read,
such as the plugin pages, and the files they link to are not on the list.
`tests/documents-only.sh` holds the list and says why each part of it is
safe. To see what your branch would get:

```sh
git diff --no-renames --name-only main...HEAD | sh tests/documents-only.sh
```

It prints the files that are not documents. When you push again to a pull
request, the run of the commit before is cancelled. Runs on `main` are
never cancelled.

Changes reach `main` through a pull request, and a pull request can be
merged only when all four gates have passed. A pull request from a fork is
code that nobody has read yet, so its run waits until a maintainer approves
it. The run takes a while; to find a failure sooner, run the same four
commands yourself first:

```sh
make -j16 check
make -j16 fuzz FUZZ_SECONDS=20
make check-container
make container && make check-examples
```

`make check-examples` uses the image that `make container` builds.

## How the project is organized

- `src/`: the daemon, `axisd`, one directory for each layer (the source
  layout is listed in `openspec/project.md`). `clients/worker/`:
  `axis-worker`. `clients/portal/`: `axis-portal`, the request portal. `tests/`:
  tests, fixtures and fuzz targets. `deploy/`: the
  image and the examples. `docs/`: the user guide.
- [`openspec/specs/`](openspec/specs/): what Axis does, one requirement
  specification for each capability.
- [`openspec/project.md`](openspec/project.md): decisions, architecture,
  conventions, the roadmap and the known limits.
- [`openspec/changes/`](openspec/changes/README.md): where new work is
  proposed, as a proposal, spec deltas and tasks.

Two rules matter most:

- **Made-up titles only.** Tests, fixtures and documents hold invented
  titles, release names, identifiers and hosts, and nothing from anyone's
  own library. `make check-made-up` checks what it can, and titles are
  reviewed by eye.
- **Safety for anything that deletes or moves media.** Every change to a
  file goes through one write layer that proves the disk first. Each safety
  promise is a scenario in a specification, with a test, and such a change
  is reviewed by someone who did not write it.

## Contributing

Axis is a small project. Issues and pull requests are welcome. A change
needs tests, the four gates, and a spec delta under `openspec/changes/` when
it changes behavior. To repair a site definition, see
[How to repair an indexer definition](docs/CONTRIBUTING-definitions.md).

### How we work

- **Every change is a branch and a pull request to `main`.** Nobody pushes
  to `main` directly.
- **A pull request is merged when its four gates are green.** A red gate is
  fixed or explained, not passed over. If a gate fails on a test that your
  change does not touch, say so in the pull request, so that the test gets
  fixed too.
- **Keep a pull request to one subject.** A change that is built in slices
  is one pull request for each slice.
- **Update your branch to `main` before you ask for a merge** when `main`
  has moved under it, above all when both add a migration.
- **A change that writes or deletes media, or that touches security, is
  reviewed by someone who did not write it** before it is merged. The
  findings are fixed, each with a test.
- **Say what was not run.** A pull request and a guide page state what ran
  against a real service and what ran only in tests.
- **Much of the code is written and reviewed with coding agents.** A commit
  names the agent as a co-author. A person decides what is built and
  answers for what is merged.

To report a problem that you found on a running installation, see
[How to report a problem](docs/REPORTING.md).

### Add a migration

A migration is named by the UTC time you make it, so that two branches never
want the same name:

```sh
make new-migration NAME=series_names
```

This writes `data/migrations/<time>_series_names.sql`, such as
`20261205093000_series_names.sql`, with a header to fill in, and adds its name
to the end of `data/migration-order.txt`. Write the SQL, run
`make schema-manifest`, and commit the three files together. The migrations
`0001` to `0103` are from before timed names and keep their numbers; the build
refuses a new numbered name. The rules for what a migration may do are under
"Database migrations" in
[`openspec/project.md`](openspec/project.md).

A new installation applies the migrations in the order of their names, and an
upgraded one in the order they reached `main`. The two orders must be the
same, so a migration that reaches `main` must sort after every migration
already there. `data/migration-order.txt` records the order they reached
`main`, and `make check-migration-order` (part of `make check`) refuses a
migration that breaks the rule.

When another migration reaches `main` before yours, git reports a conflict in
`data/migration-order.txt` when you bring your branch up to date. To resolve
it:

1. Keep `main`'s lines as they are, and put your line after them.
2. Run `make check-migration-order`. If it passes, you are done.
3. If it says that your migration does not sort after the line before it,
   give it a later time: run `make new-migration` with the same name, move
   your SQL into the new file, delete the old file and its line in
   `data/migration-order.txt`, and run `make schema-manifest` again.

A database that applied your migration under its old name, such as your own
test database, is refused by the new build. Make that database again.

To report a problem, a person or an agent that looks after an installation
follows [Report a problem](docs/REPORTING.md): it says what to gather, how to
redact it, and how to file it with the issue forms. A suspected vulnerability
goes to GitHub's private vulnerability reporting, not to a public issue.
Agents read [`AGENTS.md`](AGENTS.md), which points to one page for setting up
Axis for a person and one for working in this repository.

## License and credits

Axis is Copyright (C) 2026 The Axis authors, and is licensed under the GNU
Affero General Public License, version 3 or later (AGPL-3.0-or-later). See
[`COPYRIGHT`](COPYRIGHT) and [`LICENSE`](LICENSE). The footer of every page
in the web interface has a **Source** link to where the source of that build
is offered. If you run a changed Axis for other people, build it with
`SOURCE_URL` set to where your source is.

- The web interface is built with
  [htmx-glib](https://git.podbielniak.com/zachpodbielniak/htmx-glib) and
  [htmx](https://htmx.org). They keep their own notices under `deps/` and
  `data/web/vendor/`.
- Plugins are compiled and cached with
  [crispy](https://git.podbielniak.com/zachpodbielniak/crispy), and what
  catches their crashes follows
  [gowl](https://git.podbielniak.com/zachpodbielniak/gowl). crispy keeps its
  own notices under `deps/`.
- Movie and series details come from TMDb. This product uses the TMDb API
  but is not endorsed or certified by TMDb.
- For series that follow TheTVDB's numbering: Metadata provided by TheTVDB.
  Please consider adding missing information or subscribing.

The web interface shows both notices in its footer. Axis ships no key for
either service: you use your own.

## History

Development before the first public commit happened in a private repository.
That history is not published: this repository starts from one commit that
holds the tree as it stood at that point.
