# Axis: a single C media engine

This document is the project record: what Axis is, the decisions behind it, its architecture, its conventions, what is built, what is planned, and the limits that are known today. Behaviour is specified in `openspec/specs/`, one specification per capability. New work is proposed as a change under `openspec/changes/`.

## What Axis is

Axis is one long-lived daemon, written in C, that looks after a media collection on a server you run yourself. It does the work that is usually spread over several separate managers and glue scripts:

- **Find and download.** You search for a movie or a series, Axis asks your indexers for releases, chooses one by your quality profile (or you choose one by hand), and sends it to a download client you already run.
- **Import.** A finished download is matched, moved or linked into the library, and named the way Plex and Jellyfin read it. The media server is told which folder changed.
- **Know the library.** Axis indexes the disks, reads each file with ffprobe, identifies the movies and series that are already there, and shows usage, duplicates and what does not play directly on your devices.
- **Save space.** Axis estimates what converting would save, proves a conversion profile with trials, and then converts a library on one or more workers, replacing an original only after strict checks.

Finding and downloading is the primary function. Analysis, storage and conversion are administration features for looking after the collection afterwards, and the web interface puts media first and administration second.

Media types are modules that an administrator switches on or off. Movies and TV are built. Music, books, audiobooks and games are planned.

Axis is designed to run in a container, with Compose or Kubernetes, beside the indexers, download clients and media servers you have. It is not a seedbox: by default a torrent is removed from its client after import and the library keeps one copy of a title.

## Decisions

| Topic | Decision |
|---|---|
| Language and libraries | C (`-std=gnu89`) with GLib, GObject, GIO, libsoup 3, json-glib, libpq and libsodium. GNU Make. |
| Database | PostgreSQL only, version 15 or later. No other database is supported and none is planned. |
| Frontend | Server-rendered HTML through `htmx-glib` (`deps/htmx-glib`, a git submodule, linked statically). No Node, no JavaScript build, no hand-written frontend JavaScript. The only scripts served are the vendored `htmx.min.js` and its server-sent events extension. |
| Licence | AGPL-3.0-or-later. Every source file carries the SPDX identifier. |
| arr API compatibility | None. Axis does not serve the Radarr or Sonarr APIs and does not read their database files. To move from them, Axis reads their own HTTP APIs with an address and a key, read-only (see the `arr-migration` capability). |
| Downloads | Driven through existing clients: SABnzbd, Deluge and qBittorrent. Axis has no Usenet or BitTorrent client of its own. The one built-in client runs yt-dlp as a contained subprocess. |
| Outside tools | ffmpeg, ffprobe and yt-dlp run as subprocesses and are never linked. A crash in one cannot take the daemon down, and a worker can use whichever ffmpeg build has the right hardware encoders. Each runs in a sandbox that Axis applies itself between fork and exec (no new privileges, Landlock, a seccomp filter written by hand), best effort by default (`sandbox.mode`). |
| Media servers | Plex and Jellyfin through one server-neutral interface. Axis reads devices and sessions for compatibility evidence, and makes one kind of write: a request to rescan the folder an import changed. More than one server can be connected. |
| Details providers | Axis talks to the providers directly, with each administrator's own key. TMDb is required for movies and series. TheTVDB is optional, for series whose releases follow its numbering. No key is shipped. |
| Indexers | Newznab and Torznab indexers are asked by Axis itself. Prowlarr is an optional source. Some public sites are built in, and other sites run through installed definition files in the community format. |
| Modules | Compiled in and registered in a static table (id, migrations, routes, job handlers, navigation, settings). Switched on and off in the database from the web interface. Plugins, which are not modules, are loaded when the daemon starts; they are off until `AXIS_PLUGINS_ENABLED` is set and each is off until an administrator approves its exact file. They run inside the daemon, are not confined, and reach it only through a versioned table of functions (`add-plugin-system`, which replaced "No loadable plugins"). |
| Conversions run elsewhere | The daemon never encodes in its own process. `axis-worker` is a separate process that talks to the daemon over the worker API only and never to the database: this server's own, which `axisd` starts and watches itself (on by default, off by `convert.on_this_server` or under `convert.checks_where` `worker_only`, not started while conversion work is held after a start; decided 2026-12-01, `built-in-worker`), or one a person starts on the same machine or another, to which this server's own leaves a job it could take for 30 seconds. |
| One daemon per database | A second daemon on the same database waits as a standby and takes over when the first stops. |
| Kind of source | The preference between Usenet and torrents is a tie-break between two releases the quality profile ranks equal. Axis never takes a lesser copy, or waits, because of where a release comes from. |
| After import | Imports move a download's files by default. A torrent is removed from its client after import unless `import.torrents_after` is `seed`. A replaced file goes to a recycle folder on its own volume and is kept two days by default. |
| Better releases | `quality.upgrades` is `never` by default, for new and upgraded installations: once a film or an episode has a file, Axis does not search for, grab or import another release for it, whatever the quality profile says. A person can still replace it from a manual search. `profile` lets each quality profile decide. Whatever the setting, a person's one click (Grab, Grab it anyway) takes a release that holds an episode with no file beside one whose file only a manual search may replace, for the episodes with no file, and then replaces nothing at all: every episode it holds that has a file keeps it, and one that a file of the release also holds with a missing episode has two files then, which the Duplicates page lists (`grab-fills-missing-episode`). A release that fills nothing new is not taken by one click. |
| Waiting for a better quality | Since a title keeps its first file by default, a quality profile may wait before it takes a lower quality: each place of its order waits a number of days (0 at once; the first place at once; never fewer than the place above), counted from the later of when the title became wanted in Axis and its release. A release below a step that is not over is rejected with the day it is accepted from, and the title is searched again when each step is over. The wait governs the first grab only. No built-in profile waits. |
| Deployment | Containers first. The image runs as any non-root user, takes secrets as files, and has separate liveness and readiness probes. Examples for run commands, Compose, Traefik, Kubernetes and Quadlet are in `deploy/examples/`. |

## Architecture

### Binaries

- `axisd`: the daemon. It has one GLib main loop, and all shared state lives on that loop. Blocking work (disk, database, subprocesses) goes to tasks, thread pools, or htmx-glib's deferred responses. `axisd --healthcheck`, `axisd --check-definition` and `axisd --check-database` are modes of the same binary.
- `axis-worker`: the conversion worker. It claims a job, runs ffmpeg, reports progress and sends heartbeats over the worker API. It reaches media through a local path or a network mount, with a path map for each worker. `axisd` starts one itself, this server's own worker (`src/api/axis-worker-builtin.c`): the `axis-worker` beside it, over loopback, on the daemon's disks at the daemon's paths, with a token it makes at each start and hands over by a pipe, at the lowest priority, started again with a growing delay when it stops.
- `axis-portal`: the request portal (`clients/portal/`). It serves its own few pages to people who only ask for titles, and talks to the daemon through the portal API only. It is linked without the database client and holds no database connection, no media and no provider's key. It is in the image, run with another entry point as the worker is, and it is an optional service of the Traefik, Kubernetes and Quadlet examples. It had a security review on 2026-11-28, by automated reviewers and not by a person (see "The request portal" and "The request portal in containers" under "Known limits").

There is no command-line client.

### Source layout

```
src/axisd/      the daemon's main program and the single-daemon lock
src/core/       configuration, logging, errors, the HTTP client, outbound binding
src/db/         libpq wrapper: connection pool, queries, migration runner
src/check/      axisd --check-database: the records against each other and the disks, read only
src/jobs/       PostgreSQL-backed job queue, schedules, retries, leases
src/storage/    volumes, library folders, guards, the volume write layer
src/library/    scanner, file index, browser queries, analysis, links made by hand
src/probe/      ffprobe output read into a stream model; the runner of every helper program and its sandbox
src/identify/   matching movies and series on disk to titles
src/meta/       details providers (TMDb, TheTVDB), the title store, artwork
src/release/    release-name parser
src/quality/    quality profiles and the upgrade decision
src/indexer/    Newznab, Torznab, Prowlarr, built-in sites; def/ is the definition engine
src/download/   download clients (SABnzbd, Deluge, qBittorrent, the built-in kind)
src/acquire/    search, grab, follow-up and blocklist code shared by Movies and TV
src/import/     the import pipeline, leftovers, duplicates
src/modules/    movies/ and tv/
src/requests/   requests by people who are not administrators: quotas, followers, decisions
src/discover/   Discover lists and recommendations
src/arr/        migration from Radarr and Sonarr
src/youtube/    the YouTube downloader
src/compat/     media servers: devices, sessions, verdicts, rescan requests
src/transcode/  conversion profiles, ffmpeg arguments, estimates, checks, runs
src/api/        the worker API: tokens, claim, heartbeat, report; this server's own worker
src/plugin/     plugins: the fault guard, loading, events, decisions, the public header
src/web/        pages, the event hub, accounts and sessions, the attention notices
clients/worker/ axis-worker
clients/portal/ axis-portal: the request portal's pages; no database, the portal API only
data/migrations/NNNN_name.sql
data/web/       htmx, the stylesheet, icons
data/definitions/  the built-in site definitions
deps/htmx-glib  git submodule
deps/crispy     git submodule: compiling plugins, and the cache
plugins/        the plugins Axis brings, one file each
examples/plugins/  plugins to start from
tests/          GLib test programs, fixtures/, fuzz/, tools/, helpers/ (plain programs the tests run)
deploy/         Containerfile, images.sh, examples/
docs/           the user guide; docs/REPORTING.md is how a person or an agent reports a problem
.github/        workflows/, and ISSUE_TEMPLATE/ (the agent and bug report forms, whose headings docs/REPORTING.md repeats)
AGENTS.md       short pointers for agents that work on an installation or in this repository
```

### The job queue

Jobs are rows in PostgreSQL, claimed with `FOR UPDATE SKIP LOCKED` and announced with `LISTEN` and `NOTIFY`. A job has a lease that its handler renews. A result reported by a holder whose lease was lost is discarded. Schedules, retries with back-off, de-duplication keys and named queues with their own concurrency are part of the queue.

### Storage model

- A volume is identified by its filesystem and a marker file, never by its path. A disk added while mounted read-only is recognised by its filesystem's own identifier until Axis can write the marker. Any doubt makes the volume offline.
- An offline volume freezes its rows. A missing mount is never read as deleted files, and no job targets it.
- A file row carries the volume, the relative path, the size, the modification time, the inode and the link count. A file with more than one link, or under a download client's folder, is pinned: it is not converted or moved in place.
- Every change to a file goes through the volume write layer under a write guard, which proves the volume before it changes anything. A library file is never removed except by retiring it into the recycle folder of its own volume.
- Downloads and library should be reached through one mount, so that an import is a rename or a hardlink and not a copy. The examples are built that way.
- `storage.read_only` stops every write to media. Axis starts that way in the minimal example, so you can look before anything changes.

### Conversions

A conversion profile is a target (codec, quality rule, audio and subtitle handling, container) with the conditions under which a file is eligible. Built-in families are Space saver, Balanced and Maximum compatibility. A profile revision cannot replace originals until trials of it have passed.

A conversion is safe even if two workers end up on the same file: each attempt writes to its own uniquely named temporary file, a worker that learns its lease is lost stops its encoder, and the final step (checks, swap, retiring the original) runs only on the daemon side, under a lock for the file, after it has confirmed that the reporting attempt still holds the lease and that the source is unchanged. The heavy measurements of the checks can run on a worker; the daemon always judges them.

A conversion run applies one profile revision to a selection (libraries or one series) as a list made by a job: what would be converted, ranked by estimated saving, and every other file with the one reason it is left out. A run can be paused, resumed and cancelled, survives restarts, and pauses itself after repeated failures.

Guard rails that are on by default: files that are already efficient are skipped; Dolby Vision and HDR10+ are skipped; HDR10 keeps 10 bits and its mastering metadata; audio and subtitles are copied unless a profile says otherwise; pinned files are skipped; a result that is not smaller by the minimum saving is discarded and the file is not tried again with that revision.

### Web interface

The interface is built with htmx-glib's router, element builder and forms. Axis adds local accounts with argon2id password hashes, sessions stored in PostgreSQL, CSRF tokens on every post, default-deny routing, request limits, an event hub over server-sent events for live updates, and its own handler for static files and artwork. Artwork is downloaded once and served by Axis, because the content security policy forbids loading anything from a third party.

### Outbound traffic

Every outbound connection is made by `src/core/axis-http.c`. A connection to an indexer or a download client goes only to that service's configured origin, and an off-origin redirect is not followed, with one documented exception for an indexer's download redirect. `AXIS_OUTBOUND_BIND` ties outbound traffic to one network interface, such as a VPN's, and refuses it while that interface is down.

## Conventions

### Code

- C with `-std=gnu89`, GLib and GObject. Tabs for indentation.
- Names are prefixed `Axis`, `axis_` and `AXIS_`.
- Ownership is expressed with `g_autoptr`, `g_autofree` and `g_steal_pointer`.
- The build is GNU Make with three files: `Makefile`, `config.mk` and `rules.mk`. `DEBUG`, `ASAN` and `UBSAN` are switches.
- Input from outside (an indexer, a provider, a download client, a media server, ffprobe, yt-dlp, a definition file, a release name) is untrusted. It is read by bounded readers with size, depth and time limits.
- Secrets are never logged. Keys in addresses are blanked in every message.

### Build prerequisites

gcc, GNU Make, pkg-config, and the development packages for glib2, libsoup3, json-glib, libpq, libsodium and libxml2. clang for the fuzz targets. The sanitizer runtimes (`libasan`, `libubsan`) for `make check`. ffmpeg and ffprobe at run time. Podman for the database tests and the container checks.

### Database migrations

- Migrations are `data/migrations/NNNN_name.sql`, numbered without gaps.
- A migration is never edited once it is released. A correction is a new migration.
- Migrations are applied in order, each in a transaction, and their checksums are recorded. A database that a newer build migrated is refused.
- A migration must be safe on a live database of realistic size.
- A migration is committed with `data/schema-manifest.txt` written again by `make schema-manifest`: the schema check at start compares the database with it, and `/db/schema/manifest` fails until it is current.
- A new foreign key gets an index that leads with its columns, or an entry with its reason in the exemptions of `tests/test-db-schema.c`; `/db/schema/foreign-keys-indexed` fails otherwise.

### Tests and the four gates

Tests use the GLib test framework and run under AddressSanitizer and UndefinedBehaviorSanitizer. Database tests run against a throwaway PostgreSQL container started by `tests/with-postgres.sh`. Every parser of outside input has a fuzz target under `tests/fuzz/`.

A change is ready to merge when the four gates pass on its final code:

| Gate | What it runs |
|---|---|
| `make check` | `make check-made-up` first, then every test program under the sanitizers. |
| `make fuzz` | Every fuzz target for a fixed time. |
| `make check-container` | Builds the image and checks it: secrets from files, an arbitrary user id, readiness, the first administrator. |
| `make check-examples` | Runs the Compose, full-stack, Traefik and Quadlet examples for real, including the documented backup and restore. |

Run the gates one at a time and alone on the machine. Two test runs that share the build directory disturb each other, and the gates can take longer than ten minutes. A longer fuzz run has found defects that a short one missed, so do not shorten the fuzz gate.

`make check` and `make fuzz` run in parallel: `make -j16 check` and `make -j16 fuzz`. The `-j` is for the compilers. The test programs run `TEST_JOBS` at a time and the fuzz targets `FUZZ_JOBS` at a time, by default one for each processor and at most 16, each with a log of its own under `build/`; every program runs whatever the others did, and the failures are reported at the end. A value of 1 runs them one after another on the terminal and stops at the first failure. A fuzz target still gets its whole `FUZZ_SECONDS` on a processor of its own, so do not set `FUZZ_JOBS` above the number of processors. A test program must not depend on running alone: its own database, its own scratch directories, ports from `axis_test_free_port()`, and no deadline that only an idle machine meets. The throwaway PostgreSQL keeps its data in memory (`AXIS_TEST_PG_ON_DISK=1` puts it on disk).

Every push to `main` also runs the four gates on GitHub's standard runners, each in a job of its own (`.github/workflows/checks.yml`). A run with four green jobs is the sign that a commit can be deployed. Since 2026-11-30 the workflow also runs on every pull request to `main`, and the branch is protected: a change reaches `main` through a pull request, which can be merged only when the four jobs have passed. A run for a pull request from someone who is not a collaborator waits for a maintainer's approval. The repository's owner can still push to `main` directly (the protection is not enforced for administrators), which is how the gated commits of the deploy script arrive.

Other checks are outside the gates because they need hardware or more time: `make check-scale` (large generated libraries), `make check-hwenc` (hardware encoders), `make check-jellyfin` (a real Jellyfin in a container), and `make test RELEASE=1 AXIS_SKIP_DB_TESTS=1` (the release build, as the image build runs it).

### Made-up titles only

The repository holds made-up titles, release names, identifiers, hosts and addresses only, in tests, fixtures, fuzz seeds, documents and code. Nothing of any person's own setup or library belongs in it. `make check-made-up` (`tests/tools/check-made-up.py`) fails on an info-hash, a provider identifier, a host name, an e-mail address, a private address or a home directory that is not of a made-up form. It cannot judge titles: review those by eye, and run the check with `--titles` to list them. A recorded answer from a real service keeps its shape only, with every value made up or generic, and never real values moved by an offset (`tests/fixtures/README.md`); `tests/tools/scrub-fixture.py` helps to make one, and TheTVDB's recordings are written whole by `tests/tools/make-tvdb-recordings.py`. Every daemon a test starts is kept off the network (`tests/axis-test-offline.h`).

### Safety promises

A safety promise is written as a scenario in a specification, and each scenario has a test. Examples: an offline volume never loses rows; an original is retired only after every check of its conversion passes; a pinned file is not touched; deleting a download never touches a library folder. Where it can be done, the test is seen to fail with its check switched off before the change is merged.

### Independent review

A change that writes or deletes media, or that touches security (accounts, sessions, outbound requests, secrets, the worker API), is reviewed by someone who did not write it before it is merged. The reviewer reads the diff and tries to break it: the unhappy paths, a crash at each step, two things at once, outside input, and what the specification promises against what the code does. Findings are fixed, each with a test, before the merge.

Between larger pieces of work, each area is also read as a whole for one class of fault at a time: data loss, the wrong file touched, a state that never recovers, races, leaks, trusted input, and a promise in a specification that has no test. A finding states what happens, the steps that show it, how sure the finder is (shown by a test, read in the code, or suspected), and how bad it is.

### Documentation

The user guide is in `docs/`, organised by what a person wants to do. Deployment detail is in `deploy/README.md` and `deploy/examples/`. Documents follow the Google developer documentation style guide and are plain ASCII. A page says what has been run against a real service and what has only run in tests.

### Planning with OpenSpec

- There is one specification per capability in `openspec/specs/`. A specification describes observable behaviour only.
- A change is one small slice under `openspec/changes/<name>/`, with a proposal, a design when one is needed, spec deltas and tasks. It is archived as soon as it lands, which merges its deltas into the specifications.
- When a change is built in slices and only some are built, only the built requirements go into the specifications.
- This document holds what a specification cannot: decisions, the roadmap and the known limits. When a change adds a limit, it adds it here.

## Capabilities

The table lists each capability in `openspec/specs/` and what is planned beyond them. "Built" means the code and its tests are in the tree. Whether a capability has run against the real service is a separate question; see "Known limits".

| Area | Capability | State |
|---|---|---|
| Foundation | `daemon-core`, `database`, `job-queue`, `job-ui`, `settings`, `module-management` | Built |
| Web | `web-shell`, `web-auth`, `web-live`, `setup` | Built |
| Web | `attention` (the bell and the "Needs attention" page) | Partly built: notices for administrators; no notices outside Axis |
| Storage | `storage-volumes`, `library-scan`, `media-probe`, `library-browser`, `library-analysis` | Built |
| Identification | `library-identification` | Built for movies and series |
| Details | `metadata`, `title-search`, `discover` | Built with TMDb; TheTVDB partly built (see the roadmap) |
| Indexers | `indexers`, `release-parsing`, `quality-profiles` | Built; site definitions that need a login are not |
| Downloads | `downloaders`, `import`, `outbound-binding` | Built; a DVD disc folder in a download is assembled into one file (`dvd-disc-folders`); Blu-ray folders and disc images are recognised, not assembled |
| Media | `movies`, `tv` | Built; anime support in `tv` is partly built |
| Media | `youtube` | Partly built: one video at a time, into a YouTube library folder or for one episode of a series |
| Migration | `arr-migration` (from Radarr and Sonarr) | Built; without a TheTVDB key a series comes over only through the strict check |
| Players | `client-compatibility` | Built for Plex and Jellyfin |
| Conversion | `space-estimate`, `conversion-profiles`, `conversion-arguments`, `conversion-execution`, `conversion-runs`, `worker-protocol` | Built for video, with this server's own worker (`built-in-worker`); see the roadmap for what a run does not do yet |
| Extension | `plugins` | Built; not reviewed, and not run on a real server |
| Operations | `deployment`, `user-documentation` | Built; the guide has 28 pages and 24 images |
| Safety | `helper-sandbox` (ffprobe, ffmpeg and yt-dlp in a sandbox) | Built; NVENC and VA-API test encodes run in it; not run in a container or with a real yt-dlp |
| Planned | Music, books, audiobooks, games, a request portal, placement between disks, audio conversion, file preview | Not built |

## The 1.0 release

What 1.0 holds, decided with the owner on 2026-11-28. "In" is built before the release; "Later" stays on the roadmap. The sizes are estimates made before any design: small is one change of a few days, medium one change with a review, large several changes. Each item is described under "Roadmap". The order is the order of work.

### In

| # | Item | Size | Notes |
|---|---|---|---|
| 1 | Request portal: the independent security review (section 5 of `add-request-portal`) and its fixes | Medium | Done 2026-11-28: code reading (six findings, all fixed with tests) and live attack (none), by automated reviewers; no person has reviewed it. |
| 2 | The Kubernetes example applied to a real cluster (task 4.16 of `add-request-portal`) | Small | Done 2026-11-28: applied to a one-node kind cluster, NetworkPolicies exercised. |
| 3 | The crash of 2026-11-27 (a segmentation fault in a pool thread, no report): found and fixed, or shown not to come back | Unknown | Crash reports are in the log since `decb8fb`. Hunted on 2026-11-28 by reading and under the sanitizers: not found; it waits for a report or a core dump. |
| 4 | Logging: the level changed while Axis runs (a setting), milliseconds in the time stamp | Small | Debug lines are added area by area as each is touched. |
| 5 | Database resilience 1: timeouts and retries | Medium | Built and reviewed 2026-11-28 (`timeouts-and-retries`). |
| 6 | Database resilience 2: disk steps that survive a lost commit | Medium | Built and reviewed 2026-11-29 (`disk-steps-survive-lost-commits`). |
| 7 | Database resilience 3: a schema check at start | Small | Built 2026-11-29 (`schema-check-and-key-indexes`). |
| 8 | Database resilience 4: foreign-key indexes, retention for search history | Small | Built 2026-11-29 (`schema-check-and-key-indexes`). |
| 9 | Database resilience 5: `axisd --check-database` | Medium | Built 2026-11-29 (`check-database-and-database-page`). |
| 10 | Database resilience 6: a Database page under System | Small | Built 2026-11-29 (`check-database-and-database-page`). |
| 11 | File preview: play a file or a trial in the browser, with byte ranges and no script | Medium | Asked for by the owner; it ends the search for trial files on a disk. Built 2026-11-28 (`add-file-preview`); not yet tried in a real browser. |
| 12 | Worker load limits: decode on the GPU or cap ffmpeg's threads; the order of encoder families as a setting | Small | Built 2026-11-29 (`worker-load-limits`); no GPU has decoded a file for Axis yet. |
| 13 | Needs attention: the ten missing sources of notices | Medium | Built 2026-11-29 (`attention-missing-sources`). Telling a person outside Axis (webhook, push, e-mail) is Later. |
| 14 | Migration: the strict check for a Sonarr without a TheTVDB key, the links to the Migrate page, starting held titles | Medium | Built 2026-11-29 (`migrate-without-tvdb-key`); not yet run against a real Sonarr without a key. |
| 15 | Downloads page: the stray-download check for series | Small | Built 2026-11-29 (`series-stray-download-check`). |
| 16 | By hand: manual import for series, "Assign by hand" on a partly imported download, renaming to match a link, restoring a recycled duplicate | Medium | Built 2026-11-29 (`by-hand`); not yet tried in a browser or on a real server. |
| 17 | Conversion runs: the space projection for each volume, other orderings, estimates corrected from results | Medium | Built 2026-11-30 (`run-projection-orderings-estimates`); not run on a real library or looked at in a browser. With standing runs (number 20). A read limit for each physical disk is Later: one worker converts one file at a time today. |
| 18 | Site definitions: the git trees fallback for the Jackett fetch | Small | Built 2026-11-29 (`jackett-git-trees-fallback`). Logins are Later: the owner uses no site that asks for one. |
| 19 | User guide: the missing pages, screenshots from the demo instance | Medium | Done 2026-11-30: the pages for Plex and Jellyfin, a VPN interface and troubleshooting by symptom (21 to 23), a Verified note on every page, and 21 images from the demo instance, taken again with `make guide-images`. Taken last; pages that change after it need their images taken again. |
| 20 | Conversion runs: standing runs that pick up newly imported files | Medium | Built 2026-11-30 (`standing-conversion-runs`); not run on a real library or looked at in a browser. To be used only when the first replacement runs on the owner's library have gone well. |
| 21 | TheTVDB, in part: provider keys from the environment or a file, and TheTVDB as a default source for new series | Medium | Built 2026-11-30 (`tvdb-keys-and-default-source`), after a session against the real API with the owner's key on the same day (25 requests; what each assumption came to is in `src/meta/axis-meta-tvdb-assumed.h`). Adding a series under TheTVDB's order has run in the tests only, not against the real API through the daemon or in a browser. |
| 22 | Anime: find an indexer that carries anime and that the owner can use, then confirm the searches against it | Small | The research is the first step; the owner has no such indexer today. |
| 23 | YouTube: a video picked for one episode of a series, imported under the series' numbering | Medium | Built 2026-11-30 (`youtube-episode`); not run against YouTube or in a browser. |
| 24 | Before the tag: the known flakes (`/web/tv-scale/pages`), the workflow actions pinned to commits, a first run by a stranger, an adversarial bug hunt | Medium | The workflow actions are pinned (each `uses:` names a commit, with the tag it was read from beside it). `/web/tv-scale/pages` is settled (2026-11-30): its failure (200 where 204 was expected, no reading between) came from the dashboard's "Coming in" card, whose "arrived 12 seconds ago" was counted to the drawing, so two drawings of the same figures that straddled a second differed; the age is now counted to the reading, as its "As of" says. A pause of 1.1 s between the two requests failed the test every time before and never after; `/web-downloads/dashboard/same-until-read` holds it. The time bounds were not the cause: with four copies at once and two busy cores the list pages took 0.24 to 0.33 s of their 0.9 s, and 56 runs under that load passed (32 before the fix, 24 after). |

### Later

Not in 1.0: an API with tokens for agents and power users, with its reference documentation and a browsable page of the operations (asked for by the owner on 2026-11-28; the first item of 1.1; proposed in `add-automation-api`); TheTVDB's other episode orders, identification under both sources and the suggestion to change a series' numbering; the three anime rules (low numbers under another name, mixed forms, a corrected number); a whole series from a YouTube channel or playlist, followed playlists and channels, subtitles and thumbnails (wanted by the owner, after 1.0); logins for site definitions and the browser-challenge helper; a read limit for each physical disk; canary sets and the watch on the media server; audio conversion; the other space levers (dropping tracks, lossless surround to lossy); sandboxing of ffprobe, ffmpeg and yt-dlp (the first item after 1.0; built 2026-11-30 by `sandbox-helper-programs`, not run in a container or on a GPU yet); placement between disks; refetching a lost volume; music, books, audiobooks and games; the smaller items (more of Discover, subtitles); notices sent outside Axis; replication and high availability, which are not goals at all.

## Roadmap

Nothing here is built. Each item becomes one or more changes under `openspec/changes/` when its turn comes. The order within a group may change.

### The remainder of what is partly built

- **Needs attention.** The ten sources of notices that were missing are built (`attention-missing-sources`): an indexer without a key or with capabilities that cannot be read, a details provider's key missing while titles need it, a grab by hand that failed, YouTube that cannot run, conversion work held, a profile version waiting to be proved, a rejected trial, the outbound interface, a proxy that should be trusted, and a library scan that ended incomplete. Notices for users who are not administrators would show only what they can act on. Telling a person outside Axis (a webhook, a push or an e-mail, chosen by each user) is planned and not designed.
- **Migration from Radarr and Sonarr.** Built (`migrate-without-tvdb-key`): without a TheTVDB key a Sonarr is read, and the strict check brings a series under TMDb's numbering only when every monitored or file-bearing episode agrees in season, number and air date and TMDb has no aired episode Sonarr lacks in a season Axis would monitor, and skips the rest with the episode at fault; the setup guide and the empty Movies and TV lists lead to the Migrate page; and one step starts the held titles of a connection that was forgotten. What remains is in the known limits.
- **TheTVDB.** Built (`tvdb-keys-and-default-source`): the client was run against the real API on 2026-11-30, its assumptions settled one by one, and its answers kept as made-up recordings; TMDb's and TheTVDB's keys may come from the environment or a file, and win over the Settings page; a setting gives new series TheTVDB's aired order while its key works, the Add form says which numbering a series takes and offers the other for one series, and a series whose TheTVDB order cannot be had is not added. Later: TheTVDB's other episode orders with a warning; identification of folder tags and year-less folders under both sources, recording the source that the files fit; a suggestion to change a series' numbering, shown with its evidence and never applied by itself; the PIN from the environment.
- **Anime.** Confirm the searches against real indexers. Then decide whether to loosen the rule that leaves low numbers under another name to a person, whether to read mixed forms such as `S2 - 05`, and whether a person may correct a number that TheTVDB has wrong. Further out: an anime details provider, and preferences for audio, subtitles and groups.
- **YouTube.** Built (`youtube-episode`): a YouTube video picked by an administrator for one episode of a series, looked up and shown beside the episode before anything is fetched, grabbed by hand and bound to the episode as a grab by force is, fetched into the series' library folder and imported by the series' import under its numbering, with "YouTube" in the file's name and the video in the history. Next: a series' YouTube source (a channel or playlist) listed and paired with episodes by title and date, where only a confident or confirmed pairing is fetched; a video already in the YouTube library moved into a series rather than refused; playlists and channels followed into the YouTube library, with retention; subtitles and thumbnails. The principles hold for every slice: off until switched on, nothing re-encoded or cut, no cookies by default, one record and one place for each video, and failing closed under the outbound binding.
- **Site definitions.** Logins (form, cookie and key) with the session kept in memory and a hard back-off after a refusal, so that an account is not locked by retries. Then an optional browser-challenge helper that an administrator configures; Axis never embeds a browser. The git trees fallback for the Jackett fetch, for a folder of more than 1,000 files, is built (`jackett-git-trees-fallback`): a list at that limit is read again from the repository's git tree, and a tree that GitHub cut is refused with the list kept.
- **Conversion runs.** Built (`run-projection-orderings-estimates`): the space on each volume before and during a run (size, used and free now, what the run saved and has still to save there, and the free space when it is done), the order of the list chosen when a run is planned (the largest saving first, the fullest volume first, or the largest first), and estimates corrected from the results of files of the same kind already converted with the same profile version. Built (`standing-conversion-runs`): a run planned standing, with a proven version and replacing originals, waits for new files when its list is done and takes each file that arrives in the library folders it was planned with once it has settled (its import and any step by hand over, no replaced file still in the recycle folder, probed and identified, and a quiet period of two days after it was linked, checked again when its turn comes), holds for a person a look that finds more than 100 files at once, never holds the place of a person's run, and is one standing run for each kind of library folder. Next: a read limit for each physical disk.
- **By hand.** Built (`by-hand`): a manual import page for series, "Assign by hand" on a series' import that ended imported while the files it left are where they were, renaming a file linked by hand to the name an import would give it (in its folder, with its subtitles), and putting a removed duplicate back from the recycle folder, linked again as a link made by hand. What remains is in the known limits.
- **User guide.** The missing pages, and screenshots from the demo instance.
- **Disc folders.** Built (`dvd-disc-folders`): a download that is a DVD disc folder is read from its information files, its files folded into one line, its title chosen by the film's runtime or by a person (several for a series, then assigned by hand), assembled into one Matroska file without re-encoding on a worker that proved the download's disk (or on this server, by itself, when no such worker is connected and the setting allows it), checked by six numbered checks, and imported as DVD; encrypted discs are refused; Blu-ray folders and disc images get a message. Next: a disc folder already in a library folder shown as one item on the title's page and in Identify, then assembled into a file that replaces the folder after the same checks, through the recorded disk steps; later perhaps Blu-ray folders.

### Database resilience

A review of the database layer led to these planned changes, in order:

1. Timeouts and retries: a `lock_timeout` below the statement timeout, an error code of its own for a deadlock, a serialization failure and a lock wait that ran out, a bounded retry for transactions that change several rows, one lock order (the job's row before the module's own row), TCP keep-alives and a client-side deadline, and the pool's use in `/metrics`. Built by the change `timeouts-and-retries`.
2. Disk steps that survive a lost commit: a conversion records its settled stamp before it settles; a failed retire transaction is retried; a session lock whose unlock fails closes its connection. Built by the change `disk-steps-survive-lost-commits`.
3. A schema check at start: the catalog is compared with what the migrations create, each missing or different object is logged, and the daemon does not report ready. Built by the change `schema-check-and-key-indexes`.
4. Indexes for the foreign keys that bulk deletes follow, a test that fails on a new unindexed foreign key, and retention for search history. Built by the change `schema-check-and-key-indexes`.
5. `axisd --check-database`, read-only: orphaned jobs, recycle and partial files that no row records, rows that point at nothing, volumes without a marker. Repairs come later, one at a time, each with a test. Built by the change `check-database-and-database-page`.
6. A Database page under System: server version, checksums, size, pool use, the longest open transaction, and health messages that tell "refused", "no answer" and "disk full" apart. Built by the change `check-database-and-database-page`.

Replication, high availability and point-in-time recovery are not goals.

### Conversion

- **Worker load limits.** Decode on the GPU as well, or cap ffmpeg's threads, so that an encode does not saturate a weak CPU. Make the order of encoder families a setting. Built by the change `worker-load-limits`: a worker's `ffmpeg_threads` and `decode_on_gpu`, and the setting `convert.encoder_order`.
- **Canary and watch.** A small sample set for each new target (SDR 1080p, HDR10 4K, a file with several audio tracks, one with image subtitles) that you play on your real devices before the profile is unlocked, and a watch on the media server for a rise in server-side conversions of files Axis made.
- **Audio conversion.** Music and audiobooks through the same profiles, runs and checks. An album converts as a unit. Tags, cover art and gapless information are carried over and compared. Lossy to lossy is never the default. Built-in families: keep lossless, space saver (Opus), maximum compatibility (MP3 or AAC), and audiobooks.
- **File preview.** A file handler with byte ranges, to play a file or a trial in the browser. It needs no script. A playback module could grow from it; replacing a media server is not a goal.
- **Other space levers.** Dropping audio tracks and subtitles in languages you do not want, and converting lossless surround to a lossy codec that your players support. Off by default, because it cannot be undone.
- **This server's own worker.** Built by the change `built-in-worker` (2026-12-01): `axisd` starts `axis-worker` itself so that one container converts, on by default, never under `worker_only` and not while conversion work is held after a start; a worker of a person is preferred by a deferral of 30 seconds; a restart for a new disk or setting waits until it holds no job; its pause after an encoder crash ends only by a person's Resume. Put right from its review (2026-12-01). Next: route the DVD assembly "on this server" (`dvd-disc-folders`) through it, which would drop the daemon's own assembly path; left out while another change works in that area.
- **Sandboxing.** Built by the change `sandbox-helper-programs`: every helper runs with no new privileges, Landlock file system, port and scope rules, and a seccomp filter written by hand, in a profile for its kind (probe, convert, YouTube); `sandbox.mode` is best effort, enforce or off (yt-dlp never runs without the file system rules, in best effort too), and the page Helper programs and the Workers page say what is applied; `axisd` and `axis-worker` are not dumpable unless `AXIS_CORE_DUMPS=1`. Put right from its security review (2026-11-30): file metadata calls, other processes' limits and scheduling, signals outside the helper's own process, socket types, memory files that could run, personalities and calls newer than the filter are refused; yt-dlp's DNS over UDP works on Landlock 10; a GPU encode reads only what NVENC and VA-API were traced reading. Next: run it in the image, on the owner's GPU worker and with a real yt-dlp.

### Storage

- **Placement.** A planner that proposes moves between volumes as a list you review: bring a split series together, relieve a disk that is nearly full, keep downloads and their library on one disk. Moves run as copy, verify and rename jobs. A disk's page already shows, read-only, its largest files and the titles that will add to it, and plans a conversion run of its library folders (`disk-space-view`); it moves nothing.
- **Refetch a lost volume.** When a disk is declared gone for good, everything that was on it goes back on the wanted list and is fetched again onto the remaining disks, at the quality it had.

### New modules

- **Music.** Low priority. Albums first, and single songs. MusicBrainz and the Cover Art Archive for details (no key; one request a second and a contact string from a setting). Quality profiles for music that say which formats are accepted and preferred. Sources in an order you set: Usenet, torrents, Soulseek through slskd, then YouTube. Axis may rename, retag and move an existing music library; that is for music only. Playlists may come later as a module of their own. Lidarr's model of artists, albums, releases and tracks is the reference to survey first.
- **Books and audiobooks.** Books are identified mostly from embedded metadata and identifiers, less from file names; one work has many editions and formats. Audiobooks come as one file or dozens, carry chapters, and are matched by author, title and narrator; many come from trackers that require seeding indefinitely, so their imports must never disturb the seeded files. Axis finds, downloads and files the book, and hands it to the library application you already run through a connector for each (an ingest folder, or a library folder and a scan request). First connectors: Calibre-Web-Automated and Audiobookshelf. Providers are chosen when the work starts; each needs its terms and rate limits checked first.
- **Games.** A module that supplies games and never runs them. One track places console ROMs, identified by checksum against catalogues that the administrator installs (No-Intro and Redump publish them; Axis ships none), into the folders that RomM reads, and asks RomM to scan through its API. The other keeps PC releases as downloaded file sets, with IGDB for details. The principles: nothing is installed, run, patched or emulated; no archive is extracted to disk; imported files carry no execute permission; no game site is switched on or given an address by Axis, because imitations of such sites serve malware; and RomM's database is never written.
- **Requests.** A request portal with roles, where a person finds a title in Discover and asks for it. This is the piece most likely to face the internet, so it comes after the account system has had time to harden. The change `add-request-portal` plans it in five slices. Four are built: requests inside Axis's own pages, the portal API with the requester role, the `axis-portal` program, and the portal in the image and the deployment examples with its hardening (see "Requests", "The portal API", "The request portal" and "The request portal in containers" under "Known limits"). The independent security review of the whole was made on 2026-11-28, by automated reviewers that wrote none of the code, and not by a person: its reading of the code found one blocker and five more findings, which are fixed and wait for a reading of their diff, and its live attack found nothing. Every document that tells how to run the portal points to the deployment guide's "The security review", which says what it covered and what it left (`tests/tools/check-portal-review.py` holds them to it).

### Smaller items

- Discover: collections, people and similar titles, language and certification filters, exclusions for each person.
- Subtitles.
- When a third kind of source can supply the same title, the one preferred kind of source becomes an ordered list, with the same strength as today: a tie-break.
- A scene-numbering mapping is not planned. Following TheTVDB's order for a series is the supported way.

## Known limits

This section collects what is known to be unverified, weak or missing in what is built. None of it is hidden behind a flag. Read the part for an area before you rely on it or change it. When you remove a limit, remove its entry.

Three phrases are used with a fixed meaning:

- **Not run against the real service:** the code is tested against a stand-in whose answers were written by hand from the service's documentation. Expect corrections on first contact.
- **Believed:** a detail of an outside service that the code depends on and that nobody has confirmed. The README beside each fixture set under `tests/fixtures/` lists these in full.
- **No test:** a scenario in a specification that no test covers yet.

### What has run against real services

| Service or environment | State |
|---|---|
| TMDb | Search, title details, seasons, find by identifier and artwork have been used against the real service through the pages. The fixtures are hand-written, not recorded. Discover's lists have not been asked of the real service. |
| TheTVDB | On 2026-11-30 Axis's own client (`axis-meta-tvdb.c` through the metadata layer, its limiter, login and token) ran against api4.thetvdb.com with the owner's key, given by `AXIS_TVDB_KEY_FILE`: 25 requests at under one a second (four logins, the key test, a search by name, five series' records, the aired order of three series, one of them over three pages, a DVD order, a series that does not exist, the lookups by IMDb and by TMDb identifier, a refused key, a token that is not good). Its answers are kept as recordings of their shape only, every value made up by `tests/tools/make-tvdb-recordings.py`, in `tests/fixtures/tvdb/recorded/`. What each assumption came to is in `src/meta/axis-meta-tvdb-assumed.h`. Not run live: a 429, a 403, an upcoming series, an order other than aired and DVD, artwork, a language other than English, and the daemon's own add of a series under TheTVDB's order (tests only). |
| Prowlarr | Run once, read-only, against Prowlarr 3.0.1. Its answers are kept as scrubbed recordings in `tests/fixtures/prowlarr/recorded`. |
| Newznab and Torznab indexers asked directly | Newznab searches were run against real Usenet indexers. Torznab was not run against a real indexer. The tests use hand-written answers. |
| Built-in sites (YTS, EZTV, The Pirate Bay) | Searches were run against the real sites. The tests use saved and hand-written answers. |
| Built-in site definitions | Each was checked with `axisd --check-definition` against answers its site gave on 2026-11-18. The daemon has not searched the live sites. |
| Installed site definitions | Requests were built for the usable public definitions; none was sent. |
| Jackett's repository on GitHub | The assumptions of the definition fetch were confirmed against GitHub on 2026-11-21. |
| SABnzbd, Deluge | Each has taken a real download through to its import. |
| qBittorrent | Not run against a real qBittorrent (4.x or 5.x). |
| Plex | Not run against a real Plex, for the compatibility report or for the rescan request. |
| Jellyfin | Run against a real Jellyfin 10.11.8 in a container (`make check-jellyfin`), for sessions and for the rescan request. |
| Radarr, Sonarr | The shapes of their answers were confirmed against Radarr 6.4.4 and Sonarr 4.0.20. See "Migration from Radarr and Sonarr". |
| YouTube | Not run against the real service. |
| Imports on a real server | A Usenet download and a torrent have each been moved into a library on the same disk. The copy across disks has not run on real hardware. |
| Conversions on a real server | Trial conversions of real movies have passed all ten checks, encoded by a hardware encoder on a worker on another machine through an sshfs mount. No conversion run has replaced a real library. |
| A VPN | Outbound binding was proven in a network namespace only, not with a real VPN or in a container. |
| Docker | Not run. The examples and checks were run with Podman and podman-compose only. |
| Kubernetes | The manifests were applied once to a kind cluster. |
| Browsers | Pages were checked in headless Chrome. Firefox, Safari and a real phone were not tried. |
| The image workflow | `.github/workflows/images.yml` ran once, for `v0.1.0-rc1`, and failed in the arm64 half, which was then built under emulation. Since then each architecture has a job of its own on a runner of that architecture; that form published `0.1.0-rc2` for both architectures in about eight minutes, and `0.1.0-rc3` after it. |

### Web interface

- At 1024 pixels wide, the Jobs table, a file's stream tables and one Savings table scroll sideways inside their cards. On a phone, wide tables scroll sideways inside their cards; on the episode tables the state column is out of view until you scroll.
- The top row fits on one line from 77rem wide. Below that the tabs take a row of their own. One line at 1024 pixels is not reachable without cutting the search box, the tabs or the user name.
- The touch icon, the pinned-tab icon, the install prompt and the maskable icon were not tried on a device. The contrast test covers colour pairs, not layouts.
- The oxblood, midnight and contrast themes all have near-black page colours and differ in surfaces and accents.
- libsoup answers a path that contains an encoded slash or NUL with a bare 400 before any Axis code runs, so that response carries no security headers. Nothing is served.
- The shell keeps its own copy of htmx-glib's route-matching rules to tell 404 from 405.
- libsoup does not let Axis refuse a connection before it is accepted, time a slow reader, or limit a handler. `deploy/README.md` says what a reverse proxy must do instead. The request limits were not tried behind a real proxy.
- A search page can take up to about 8 seconds when a provider is slow. A manual grab runs inside its web request: up to 60 seconds for the indexer and 15 seconds for the client.
- Live pages (Jobs, activity lines, the library browser, Analysis) were checked by tests that read the markup and the event stream, not in a browser. Events are delivered through one `LISTEN` connection, so events are missed while it reconnects; pages fetch again on reconnect and job state is never lost.
- The dashboard's "Coming in" section and the "Needs attention" card are drawn when the page is loaded and do not follow the event hub.
- The Compatibility entry in the navigation is shown to every user and answers 403 to one who is not an administrator.
- Sizes on the acquisition pages are binary. The conversion Profiles pages and the estimator's sentences write decimal GB.
- Known gaps in htmx-glib that Axis works around: attribute values are escaped only for `"` and `&`; there is no request-size limit (Axis refuses bodies over 1 MiB itself); the cookie parser accepts duplicate names; the router has no hook for unmatched requests; no doctype is emitted.
- Two request-parsing weaknesses were found in htmx-glib before 1.0 (its form reader hashed field names without a seed and had no limit on the number of fields, and its multipart reader searched a body naively for a boundary of any length) and reported to its author, who fixed both: the bundled library (from its commit `728baca`) hashes with a key of the process, reads at most 10,240 fields and parts, takes a boundary of 1 to 70 bytes and searches with `memmem()`. Axis keeps its own refusals, made before the library reads a request, as a second check that does not depend on the library's version: more than 10,240 fields in a form get a 413, and a multipart boundary over 70 bytes gets a 400 (`axis-web-limits.c`, on libsoup's `request-read` signal).

### Accounts and sessions

- Logout and session revocation take effect in memory at once but are written to the database asynchronously. If the database is unreachable across a shutdown, a logged-out session could be accepted again after the restart. Disabling an account and changing a password are transactional and are not affected.
- The login throttle is bounded in memory, so a large distributed flood degrades to 503 for everyone.
- The cross-site check compares `Origin` with `Host`, or with `X-Forwarded-Host` when the request comes from a listed trusted proxy. Behind a proxy that is not listed, `Host` must be passed through unchanged.
- Over plain HTTP the cookies lack the `__Host-` prefix, so a sibling subdomain could plant a cookie before login. Serve Axis over HTTPS when it is reachable beyond the local network, and set HSTS at the proxy; Axis sends none.
- The setup token is logged at warning level and is not shown when `log.level` is `error`.
- Accounts changed in the database from outside the daemon are not seen until it restarts.
- Request bodies are wiped by htmx-glib when a request finishes. What neither it nor Axis can reach remains: libsoup's socket buffers and the TLS layer.
- A user demoted from administrator has their event streams closed. Every action checks the role again.

### Settings, modules and the setup guide

- Secret settings, download-client secrets, an indexer's fetch address (it holds the indexer's key) and a magnet link (it may hold a passkey) are stored in the database unencrypted. The database credentials sit beside the database in the configuration, so a key on the same host would add nothing. Fetch addresses and magnet links expire with their search.
- A module's `start` hook that blocks stalls the main loop when the module is switched on. A module must be registered after the modules it depends on.
- There is no "reset to default" control for a setting.
- The setup guide's outbound links to other projects' documentation, and to pages of the services you configured, were written from memory and not opened.
- A setup step is done by its layer's own check, which is stricter than the dashboard's checklist in three places, so the dashboard's card can be gone while the guide still asks for a test.
- "Not now" and "I don't use this" in the setup guide belong to the installation, not to an account.

### Database and job queue

- Only PostgreSQL 17 is tested. The schema check's manifest was generated once on PostgreSQL 15, 16 and 18 as well, and was the same file. TLS to the database and multi-host URLs are unverified.
- A statement on a pooled connection gives up on a server that stopped answering once its statement timeout and 30 s more have passed (90 s by default). A migration, and a session whose statement timeout was changed other than by `SET LOCAL statement_timeout` in a transaction, have no such client-side bound: TCP keep-alives notice a host or a network that is gone, not a server process that hangs. A commit given up that way may still have committed.
- A deadlock, a serialization failure and a lock wait past the lock timeout (15 s) are run again, at most three times in 30 to 60 s (a call that waits on two locks can take two waits of 15 s in one attempt), only where `timeouts-and-retries` applies the retry: a worker's report and the end of its job, an in-process job's result, the cancels of a conversion and a run, the record of an import, the decisions on requests, the deletes of old searches, history and jobs, and (`disk-steps-survive-lost-commits`) the records between an import's or a conversion's steps on a disk: a converted file's settling and stamp, a replacement, a conversion's end, a placement given up, a placed file's link, a file moved into the recycle folder. Elsewhere, a person's edit on a page among them, the error is reported and the work is not run again.
- Storage operations (adding or relocating a volume, restoring a marker, writing a late marker) hold the storage advisory lock while they probe or write on the disk. A second one at the same moment fails after the 15 s lock timeout with "lock not had in time", and so can a volume guard writing a late marker; it needs two at once on a slow disk.
- A transaction that sends a notification (a job's enqueue or cancel) takes the database-wide notification lock at commit. During a disk stall of more than 15 s, other notifying commits fail with a lock timeout and are rolled back; only the callers that run again are retried.
- The schema check runs at start only: a table dropped or changed outside Axis while the daemon runs goes unnoticed until the next start. It compares a view by its columns and the columns it reads, not by its text (PostgreSQL 15 writes that differently), a deparsed expression with its white space made single spaces, and a check constraint without its brackets (a database restored from pg_dump stores the ANDs of a check flat where the migration's BETWEEN nested them, so a check changed only in how its ANDs and ORs are grouped is not seen); storage options, owners, privileges and comments are not compared. When another session holds a lock it needs for more than 2 seconds, the check is not made, which the log says, and nothing is held back. A foreign key from a table of the administrator's to one of Axis's is noted with its table and not judged, although its action can refuse a delete of Axis's.
- Seventeen foreign keys have no index that leads with their columns, each for the reason that `tests/test-db-schema.c` gives: their parent rows are never deleted, their table stays small, or another index's first columns serve the look-up.
- Searches are kept a week by default (`history.keep_searches`). Beyond that, an episode's latest automatic search that grabbed nothing is kept for as long as the episode is, with every release it considered, and the five latest automatic and five latest manual searches of every title for as long as the title is: those grow with the library, not with time. The prune of searches runs in the follow-up of each module, so a module that is switched off keeps its searches.
- A full database disk is said ("Disk full" on the Database page) only once PostgreSQL refused one of Axis's statements or connections for it, and for 15 minutes after the last (a constant), whatever the server answers then. A PostgreSQL that stopped for a full disk before it refused anything of Axis's is said as "Refused". The page's other words follow the error the layer gives (`axis_db_error_trouble()`), which for a failed connection reads the layer's own message and libpq's.
- The Database page reads in one statement bounded at 5 s (a constant). PostgreSQL shows the times of another role's sessions only to a role that may read every statistic, so its longest open transaction is normally one of Axis's own role.
- There is no repair command. The runbook in `docs/` says what a person can do by hand, and marks the steps that were not run.
- `axisd --check-database` finds nine kinds of disagreement and repairs none. It was run in the tests only, on scratch directories and a database the tests filled, never on a real library; its time on millions of files is not measured. It walks library folders but not downloads folders, follows no symbolic link, enters no other filesystem, and reads at most 2,000,000 entries and 5 minutes for each disk and 64 folders deep. A disk added without a marker is a finding for as long as it has none, so a disk mounted read-only for good keeps the check from exiting 0. The jobs it judges by what their payload names are a table in `src/check/axis-database-check.c` that must follow any change to those payloads. A file looked at twice, before and after the records are read, is reported only when it is the same both times; a cleanup that recorded a removal before making it, in the instant between the second look and the removal, would be reported once. Not judged: a hand unlink of a module other than movies and series, and what the tidy job, a run's step, the next scan or the start already set right (design.md of the change).
- A commit lost with its connection is reported as "not recorded" although it may have committed, except for the records between an import's or a conversion's steps on a disk (above), whose transaction's outcome is read on another connection before they are made again or reported failed (one the server has not ended within the answer grace is reported failed).
- A file moved into the recycle folder by an upgrade whose record cannot be made even so stops its import, which its next run finishes from the disk. A recycled original whose removal's record is lost is recorded as gone instead of removed. A placement given up whose record stays lost is given up again by the next finish job for what it finds, which may be "the new file is gone" when it was the new file that changed. A recycle row written before a move, whose answer was lost after it was made, stays with an import that is then recorded, naming a file that is still at its place.
- The single-daemon lock needs a direct connection or session pooling; it does not work through a transaction pooler. It was tested with real daemons on one database, not under Kubernetes or Compose.
- The daemon refuses to start unless the connection pool is at least the total in-process job concurrency plus two. Raising a queue's concurrency needs a larger pool.
- A job handler that is still running after the shutdown grace period is abandoned and its job is handed back. A module that frees state in its stop hook must tolerate such a late handler.
- Several jobs share queues with a concurrency of one. Searches have a queue of their own, but imports and download tracking share the `downloads` queue, so a long copy across volumes delays tracking. The Analysis refresh (about 40 seconds at 2.6 million files) runs on the `maintenance` queue and delays the volume check, the schedulers and the follow-up of downloads that share it.
- Process-state checks in tests must look once and count the kernel's transitional dead state as gone.

### Volumes and the scanner

- A byte-for-byte copy of a disk, mounted at the volume's path, is accepted as the volume. Changed device and filesystem identifiers are logged, not refused.
- A volume added on a directory that is not a mount point (allowed after a second confirmation) loses the mount-point protection, so a stale copy of the marker there would read as online.
- Only a guard's own calls are safe against a disk that hangs. A job's own `readdir`, `openat` or `read` through a guard's descriptor can still block, and a thread stuck in the kernel cannot be killed and can delay the process's exit. The import's calls into the volume write layer are not on the storage layer's deadline helpers.
- Read intent is a convention; the descriptor itself permits writes. Reads through a guard's descriptors are not proved again.
- A deleted marker shows as a mismatch, and restoring it is refused while `storage.read_only` is true.
- Check timeouts and the 60-second check interval are constants.
- Paths with control characters, invalid UTF-8, or segments that begin or end with a space cannot be volumes.
- A disk added read-only without a marker is recognised by its filesystem's type, its own identifier, its UUID when the kernel gives one, its size and the directory's inode, and only while the directory is not empty. A resize or a new UUID before the marker is written makes the volume offline for good: remove it and add it again. The behaviour of xfs, exFAT, FAT, f2fs, NTFS and FUSE filesystems is taken from the kernel's sources and was not tried on such disks. It was tested with tmpfs disks in a user namespace and in rootless Podman, on one recent kernel only.
- Moves are recognised within one library folder only.
- A new file written at an existing path keeps the old record, marked changed, so later logic must compare inodes.
- A library folder that is genuinely emptied stays "incomplete" until it is removed and added again, because an empty folder with recorded files is refused as suspicious.
- A rescan that finds nothing changed still rewrites every row (about 80 seconds per million files), which adds vacuum load.
- Idle I/O priority has an effect only under the BFQ scheduler. The two-second "just modified" window can miss a change on a network filesystem with more clock skew than that.
- Inode reuse on ext4 and xfs, FUSE filesystems, and an I/O error in the middle of a directory are untested.
- At most 200 findings are kept per scan; the counts stay exact.
- A category folder inside a TV library folder (`TV/Children/<Series>`) is read as one series and is not supported.
- **A disk's page for a disk that is filling up** (`disk-space-view`). "What will add to this disk" is a count, never a size: Axis does not know a release's size before it is chosen. A title is counted on the disk of the library folder it is set to, where an import places its new files, whatever disk its files are on. The order of the series (an aired episode missing first, the most recently aired first, then by the next air date) is reasoning about what arrives soonest, not measured. Movies are counted whole, without the movies module's availability rule (one not released yet counts). The saving shown is the latest Space savings snapshot's figures for the disk, as old as that snapshot; a run of one series is not listed as reaching the disk. The largest files are the index's, a downloads folder left out, chosen from the files of the disk's own library folders (the work is the disk's file count, not the library's; a disk with only a downloads folder reads none); a held series, episode or movie is not counted and the card says how many were left out; the page's reads run each card under its own savepoint, each statement under a 5-second timeout and stop starting cards after 6 seconds, and a card that fails says so while the others show. The bar also shows on the Files page. Tested on generated data only; not seen on a real server or library.

### Probe

- Dolby Vision and HDR10+ classification is tested only against constructed fixtures, never real files. Check it against real samples before you let a conversion act on it.
- A Dolby Vision profile 8.2 file whose record ffprobe does not report cannot be told from 10-bit SDR HEVC and is classed SDR. Converting it would keep a valid picture and lose the Dolby Vision layer.
- HDR10+ is read from the first frame only.
- ffprobe, ffmpeg and yt-dlp run in a sandbox (`sandbox-helper-programs`; see "The helper programs' sandbox" below for what it does not cover).
- The fixtures were recorded with ffprobe 8.1. The image ships ffmpeg 7.1, whose JSON output has not been run through the mapper.
- Raw streams that need a file extension to be recognised are recorded as failed.

### Library browser and Analysis

- Folder totals describe the last complete scan, while file lists show the index as it is now. The pages say so.
- Name search needs three characters and the `pg_trgm` extension. Without the extension it scans until its deadline.
- Two list queries exceed the 200 ms target on two million rows: a size range sorted by name, and five filters at once.
- Empty folders are not listed. The file list counts only to 10,000.
- The duplicate matching in Analysis reads names with a deliberately small rule: a movie without a year is never compared, and a remake, an edition or a trailer can still be grouped. It shows evidence and acts on nothing. The Duplicates page under imports works from identified titles and is the one to act on.
- A small movie with "Sample" in its title can be flagged as a sample.

### Details providers and title search

- No test checks TMDb's alternative-title field names, release date types or status words against a live answer.
- Adult filtering applies to search and find results, not to a title fetched by its identifier.
- Image requests share a provider's rate budget with its data requests. Artwork is read whole into memory when served (at most 4 MiB each), and artwork files are created with mode 0600, so a later start under another user id cannot read them.
- After two providers' records merge, the row names the last writer as its provider. Two managed movies whose records later merge make the merge fail, because one title cannot be two movies.
- A title that no module refers to is refreshed only while it was recently viewed.
- A provider's default rate is that of the first instance created in a process.
- A movie shows one release date. "Released" is that date (its first release anywhere, as a rule a cinema's) plus `movies.released_after` (90 days), not a real digital or disc date.
- A key changed after a failure does not reset the provider's back-off.
- TheTVDB publishes no numeric rate limit, and no answer carries a rate-limit header (2026-11-30); the token of an ordinary key states 100,000,000 hits a day and a month. Axis keeps to four requests a second. Its licence requires attribution, which Axis shows as text in every page's footer without a logo, and it asks each administrator to register a key of their own. Whether per-installation free keys are what TheTVDB intends for open-source tools is not stated in its terms.

### Discover

- Filters choose among the stored snapshot (60 titles a list by default), so a narrow filter can show few titles or none. TMDb's own discover queries are not used.
- "What you have" is every title a module refers to, so a movie on a wanted list counts as had.
- "Not interested" belongs to the installation, not to a person.
- A refresh adds brief title records that nothing refers to, as searches do. Their artwork counts against the artwork cap.
- TMDb has no "coming soon" list for series.
- Recommendations fetched for a title you do not have are dropped by the next refresh, so opening that title's page again asks TMDb again, at most once an hour.
- For a series whose record is TheTVDB's, the recommended titles are TMDb's records. If the library holds one of them under a TheTVDB record of its own, its card does not carry the library's mark.
- The pages were read only by tests, never looked at in a browser.

### Release names

- The parser reads only what a name states. It does not infer a source from a bare resolution, a resolution from an SD source, or a remux from a disc codec. Tools that do infer these file some releases differently, by design.
- SDTV, PDTV and DSR are read as HDTV. There is no HD DVD source. `HDRip` and `1080p+` are not defined and are left as ambiguous.
- A group is read only after a hyphen or in brackets. Not read as a group: a trailing word after a dot or a space with no hyphen, a group with a dot in it, and a site's domain used as a group.
- `Complete` in a movie's name reads as a series pack. A bare episode number (`show.name.611`) is not read.
- A raw Usenet post subject with a part counter and a quoted file name is ruled out. Other decorations of raw subjects are still read into the title.
- One obfuscated form (a long jumble of letters with no digits) escapes the obfuscation test.
- Known weak forms: a title that ends in a plausible year with no release year after it, group names that contain hyphens, two-letter language codes, and episode ranges across seasons.
- The title key keeps articles, so a name without a leading article does not match. Abbreviations, translations and country forms match only through the other names the provider lists.
- The parser follows the numbering written in the name. There is no scene mapping: a release numbered for an episode the series' data does not have is ruled out and counted on the series' page, and such episodes are never found automatically. Following TheTVDB's numbering for the series is the way out.
- Input is limited to 512 bytes of valid UTF-8. The fuzz targets are slow because every word is looked up by scanning the whole table.
- An audit of the parser against a large private set of real names found agreement of about 95 percent for movie titles and 90 percent for episode titles against the recorded title alone, and 97 to 99 percent for resolution and source where stated. Most of the rest used another name of the title. The forms it found misread are fixed and kept as made-up regression lines in `tests/fixtures/release/`.

### Quality profiles

- The built-in profiles and every default size limit are reasoning, never compared with real indexer results. Space saver's limit per minute rejects most H.264 WEB-DL releases on purpose. Small preferred (added 2026-11) takes what Small 1080p rejects for its size, up to 70 MiB a minute for web 1080p, 110 for BluRay 1080p and 12 GiB in all, and within a place takes the smaller release first (the profile option `small`, after the HEVC preference, before seeders; off for a release of unknown quality or with no runtime known); those numbers are reasoning too. Any quality is the built-in once called Anything (its slug is still `anything`).
- A profile's waits are by place in its order, at most 365 days each. The days count from the later of when the title became wanted (its row written, or its monitoring last switched on: migration 0096; a title from before has when it was added) and its release (a film's day it is searched from, an episode's air date and delay), worked out each time: a release date that moves later can make a title wait again after a step was over. A wait is over at 00:00 UTC of the day after its days have passed, so the day a release is accepted from, written in UTC, is true for all of it. A season pack waits for the latest start among the episodes it fills.
- When a step of a wait is over, the search asks the indexers again: no release seen before is kept to be taken then, beyond the indexer layer's stored searches (fifteen minutes). A title whose next search was far off is brought back to the step's moment; one searched more often is not searched more often for the wait.
- An import does not apply the waits, nor does "Try a name": the first has no title's wait to count from (what was grabbed was taken after its wait or by a person), the second has no title.
- A search that found only releases held by the wait ends "waiting", which is not a state of its own: the title is wanted, and its reason says what it waits for. It outranks "exhausted": a release on the blocklist, or one that could not be had, does not make a title that a later step will settle need attention. A profile saved with other waits, and an air date that moves, bring the next search of what waits forward; the search reads the database's clock, and the next search after a step is at least an hour on, so a daemon clock that differs by minutes cannot cause a search at every run (the TV module still dates air dates by the daemon's clock). "Which profile would take them" counts the tried profile's own waits. The waits have run in the tests only, with made-up titles and release names.
- The ladder places DVD, Disc and the recordings (cam to workprint) by their source alone and needs a resolution for everything else. An HDTV name without a resolution is unknown, not SDTV. A DVD disc image that states no resolution is Disc, the top of the ladder. A remux below 1080p is placed as that resolution's Blu-ray.
- A torrent with no seeders is ranked last, not rejected.
- A profile stored by a very early build reads its size limits as mebibytes, so its limits are about 5 percent larger than they were written to be.
- A converted file whose source quality was not recorded is never upgraded. A file of unknown quality is never replaced automatically when its resolution is known.
- "Try a name" matches against no title, says so, and decides as Usenet with no age.
- The players preference considers every device seen playing within the compatibility report's window, with the video combination the name states and each audio codec, never a container.

### Indexers

- Prowlarr: not verified are the bytes of a Usenet release file behind an indexer's redirect, a 429 or 503, `indexerstatus` with a failing indexer, a base path, and `indexerIds` restricting a search. `tests/fixtures/prowlarr/README.md` lists what was verified.
- The address Prowlarr writes in a download link must name exactly the configured scheme, host, port and base path. Behind a TLS proxy every result may be dropped as "not this source's own address" until the configured address matches.
- "3 of 12 indexers did not answer" is built from the indexers Prowlarr reports as disabled (read at most every five minutes), because a search's own answer does not say which indexers failed.
- Following an indexer's download redirect is on by default and can be switched off for each source. It weakens "only the source's own address": a malicious indexer can make Axis fetch from any public https address it names. The fetch is https only, refuses private and reserved addresses at connect time, sends nothing of Axis's, and is never redirected again.
- Newznab and Torznab: written from the specifications. Whether real indexers state `total`, honour `offset` and cap a page below `limit` is not verified. A search reads at most 5 pages and 1,000 results. The API path is always `<base path>/api`; an API whose path does not end in `/api` cannot be reached. An address typed with a path that ends in `/api` is that API (the path before `/api` becomes the base path); one that ends in `/api/torznab` or `/api/newznab` is refused with the address ending in `/api` to enter instead, which works only for an indexer that answers there too. At most 48 indexers and sources in all.
- An indexer's key travels in the query, as the protocol requires. The HTTP client blanks it out of its messages.
- Automatic searches pass over an indexer with a tenth of its stated daily calls left; a person's searches use it until none is left. There is no reserve for grabs.
- A Usenet release is merged across indexers by exact name and size; one whose size is not stated is never merged.
- A Prowlarr indexer at the host of an indexer added directly is asked once, directly. This relies on a field of Prowlarr's answer that the recording does not hold.
- YTS, EZTV and The Pirate Bay: believed are the default addresses, the parameter and field names, and the categories. Axis never looks for a new address; a site that moved shows as failing. YTS gives no release names, so Axis builds one from the fields. EZTV is asked by IMDb identifier only. Not verified: that these sites do not answer a program with a challenge page.
- Site definitions run only for sites that need no login. Not supported: logins, a browser helper, POST searches, settings edited per indexer (they take their defaults), a definition's own certificates, and several rarely used keys of the format; a definition that needs one is listed as not usable, with the reason. Of 79 public no-login definitions surveyed in the community's set, 39 were usable.
- The definition format's regular expressions are written for .NET; the engine translates the common differences for PCRE2. Legacy text encodings named by a definition are read.
- Bounds of the definition engine: YAML 256 KiB; pages 8 MiB; three seconds of regular-expression matching an answer. An answer over a bound fails the search.
- The Jackett fetch lists a folder through GitHub's contents API, which is documented to return at most 1,000 files; the folder held 591 entries when confirmed. A list of 1,000 entries is marked on the page as possibly cut. GitHub allows about 60 requests an hour without an account, and a listing costs two. No token can be configured.
- The Jackett fetch runs inside the request that asked for it, for up to 120 seconds, with no progress line. A reverse proxy with a shorter timeout cuts the page off; the files already installed stay installed. The list is not paged, and ticks are not kept from one search of the list to the next. Only one earlier version of a definition is kept.
- Most of Jackett's definitions are of private sites that need a login. Axis installs them and marks them not usable.
- Jackett's definitions are published under GPL-2.0. Axis distributes none of them: an administrator downloads them to their own server, and Axis reads them as data. This is the project's reading and not legal advice. The fetch is withdrawn if the Jackett project objects; definitions already fetched stay.

### Download clients

- `tests/fixtures/sabnzbd/README.md`, `tests/fixtures/deluge/README.md` and `tests/fixtures/qbittorrent/README.md` list every detail believed about each client's API.
- Deluge: a torrent whose answer to the add was lost, or whose daemon stopped before its label was set, is unlabelled and so invisible to Axis. Axis cannot adopt it; the grab fails after the reconciliation wait while the torrent stays in Deluge.
- SABnzbd: a job whose status word Axis does not know keeps the last state Axis saw, which is lost on a restart. Its lists are read 500 at a time; a download beyond them is not seen (and never taken for gone) until earlier ones leave the list.
- qBittorrent: a wrong password is not retried for ten minutes and a ban for fifteen; each attempt counts toward qBittorrent's own ban of Axis's address. No save path is sent with an add. A torrent that is BitTorrent v2 only is listed under a hash Axis does not compute and is never matched. Queue priority is ignored. A torrent that qBittorrent moves to another category after the add is left alone.
- One tracking job polls the clients one after another, so an unreachable client delays the others by up to the 15-second request timeout.
- A Usenet download whose answer was lost is matched again by exact release name, so two identical names in flight at one client could be confused.
- A send whose answer was lost, and that the client turns out not to have, is put on the blocklist as "not taken". This errs towards losing a good release.
- Removal after import by ratio or by seeding time is not implemented. The choices are remove, or leave it to seed.
- A removal the client cannot do is retried by the hourly cleanup without end. A torrent a person already removed at the client shows "tried again every hour" for good.
- A torrent that Axis let go of before a move, whose placement then fails, is no longer at its client. Its files stay in its folder and are listed on the Leftovers page.
- The Leftovers page and a folder's removal ask every other client whose path mappings reach the folder. With one disk mapped whole, every client is every other's, and one that cannot be reached holds back the others' deletions.
- Only download-client connections may POST, besides the media servers' rescan request and the TheTVDB login. That is enforced at run time and by a test that scans the source, not by the compiler.
- A torrent's client downloads into a folder that is inside a library folder, or that is registered with a type other than downloads: every removal leaves the torrent's files there, after an import too, and says why. Register the client's folder as a downloads folder outside the library folders to have them removed.

### Movies

- A search judges each release against the best present file of the movie. The titles a release name is compared with are the movie, with its other names, and the movies of the same title that the provider's search returns. When the provider cannot answer, only the movie itself is compared, which weakens the rule that an ambiguous name is never a match; the search line says how many titles were compared.
- The identifiers an indexer states on a release (IMDb, TMDb, TheTVDB) are compared with the title's own, for movies and series alike (`match-by-stated-identifier`). One that differs from the title's of its kind rules the release out by a fixed rule, so an indexer that mislabels costs a good release; for a series an IMDb identifier that differs rules nothing out, since an indexer may state an episode's, and no identifier rules out a name that fits the series alone and states its year, since an indexer may file a new series under an older one of its name (a series of that name and year that Axis does not know is then taken by its name). A person can still take one with "Grab it by force".
- The title's own identifier settles a name that more than one title fits, and nothing else does: a release of a title with a namesake of the same year, from an indexer that states no identifiers, is never taken by a search, and whether it is ambiguous still depends on which titles of the name the store knows. That an indexer was asked by the identifier is not used, because an indexer may ignore the parameter. Stored releases keep the verdict they were stored with until the next search.
- The blocklist keys a failed release by its info-hash when known, and by source, indexer and folded name. The same name from another indexer is tried again. A person's block matches the name from every indexer.
- The scheduler runs every 15 minutes and queues at most `movies.searches_per_run` searches (5). There is no feed watching.
- A movie with any open grab (an import that waits or is blocked included), or a download of it still at a client, is not searched automatically; a person's own search still is. A search that ends "in flight", and a scheduled search that is skipped, wait the floor (6 hours, not doubled), so a refused movie is not due again at the next run. A movie held after a grab by force is left out of the scheduler's query. A file that arrives while the indexers are asked is not grabbed over: the claim reads the files again.
- Each scheduler run first brings back a next search time that lies further ahead than the floor's maximum (a database clock that read later for a while, as the job schedules already are), and the movies' scheduler compares the times with the database's clock. A grab claimed while that clock was ahead is settled by the same rule. The series' scheduler, and everything dated by the daemon (air dates, the wait after them), still compare with the daemon's clock, so a daemon whose clock differs from the database's by more than the floor (6 hours) queues a series' episodes at every run, or none.
- A failed download whose removal at the client did not work is asked again as a live one is, but with a wait that doubles from a minute to an hour (kept in memory: a restart asks once more). A day after its grab closed, Axis stops asking: the removal is recorded as kept, the download is marked as left at its client, and the Downloads page says so and offers Remove by hand.
- Failures, stalls and downloads that are gone are found by a job that runs every minute, so the next search can wait a minute plus whatever else runs on that queue.
- Removing a movie leaves any download of it with its client. Added again, the movie needs attention until that download is gone.
- The upgrade path (a file below the cutoff) is derived and unit-tested but has not been seen to search on a real library.

### Series

- An episode is the provider's own episode id. A provider that gives no ids leaves episodes known by season and number alone; renumbered, those read as other episodes.
- An air date is a date, not a time. An episode is searched from the start of its air date in UTC plus `tv.air_delay` (one hour), which is early for an evening broadcast in the Americas. The calendar's days are UTC days.
- The matcher never guesses. A dated release is matched only when exactly one episode aired that day. An absolute number alone, for a series that is not marked as anime, and an episode range across seasons are ruled out.
- A series' release is compared by the identifiers its indexer states as a film's is (see "Movies"). Indexers are believed to state a series' own IMDb identifier, not an episode's, as Sonarr reads it; this was not checked against a real indexer.
- A pack is taken only when every monitored episode it holds is wanted, so a season that is still airing is sought episode by episode. A search of a whole series is by name and takes only packs. A pack is decided against the worst file of the episodes it would replace.
- An import never retires a file that also holds an episode outside what this import places (a double episode's file, for a release of one of them): it stays beside the new file, and the import says so; the Duplicates page removes it by hand. A pack that places a file for each of its episodes retires it at the end of the run in which the last of them is placed, and not before. That is told from the numbers of the episodes the import's files hold, as decided. A search does not take a release for an episode whose file also holds an episode the release does not, but such an episode still reads as wanted for an upgrade on its page, and the scheduler still searches for it at its pace (each search rejects those releases).
- A standard season pack that lacks a file can be grabbed again for the hole.
- A one-click grab of a release that fills an episode without a file, beside episodes whose files only a manual search replaces (`grab-fills-missing-episode`), records those files as staying in `series_grab.replaces_files` (`{"keep": id}`). Its import, seeing any such entry, replaces nothing at all: every file the download's episodes have stays, recorded or not, protected or not, linked since the grab or not, whatever episodes the grab claimed and whatever "import anyway" says, and a file of the download is placed only when it holds an episode with no file. A file that holds only episodes with files is left in the download and goes with it; a pack is not placed as second copies. The grab reads at most 200 of the files the release's episodes have: when there are more, one click is refused and points to the manual search. The words before the click cannot know how a release's files are cut, so they say "if one file of the release holds both". The notice after the click is the ordinary one; the history says what was kept. Run with the test doubles only, not seen in a browser.
- The import reads each file's episodes from its own name only. Files named without a season and episode (`01.mkv`) are left for "Assign by hand", as are a series' extras. A subtitle goes with the video whose name it begins with.
- A partly imported download stays at its client and its grab stays open, so its episodes count as in flight until it is retried and completes, or is dismissed. One import of a series places at a time.
- Specials go to "Season 00".
- A series that was removed and added again while a download of it was live has a download that no grab follows: nothing is searched for it, and the claim would refuse every grab, until that download is gone from its client. Its page says so.
- A series' search has been seen to mark unaired episodes as searching, which makes the wanted count on a series' page larger than its aired count.
- The series list reads every series' episodes for its counts, order and pages, and sorts in memory. Measured with 1,500 series and 60,000 episode files under the sanitizers: 125 to 260 ms a page. A much larger library would want a stored summary for each series.
- The movies list, ordered by size or filtered by a state, reads every movie's facts, because size on disk and state are derived and not stored. The Wanted pages and the scheduler also read every movie's facts.

### Import

- Tested on scratch directories and on small tmpfs mounts in a private user namespace, with a script standing in for ffprobe. Never run over NFS or SMB.
- Names are checked and then used, in an open directory. Every step checks the inode again afterwards and puts back what it moved by mistake, but a process that swaps a file between the check and the call can still make one step act on the other file of that name.
- A movie split into parts is blocked; there is no stacking. An archive is never unpacked. An `.nfo` is never written. Only extras in the standard folders or with the standard suffixes are imported.
- A copied file is created 0644 less the umask, owned by the daemon's user. A hardlinked file keeps the download's owner and mode and shares its inode with the client's copy: a client that repairs or rewrites the file in place changes the library's.
- The free-space floor is checked before a copy starts, not during it. A copy is never resumed: one stopped by a shutdown is removed and made again from the start. A copy that makes no progress at all (a disk that hangs) is not stopped; its job is abandoned at the end of the grace period.
- A copy is read back after an fsync and a request to drop it from the page cache, which most filesystems honour. Where one does not, the read-back may come from the cache and not the disk.
- A decision records which library files it replaces (`import_file.replaces`, migration 0094) before its file is placed, and a run taken up after the file was placed retires only those, still the title's and not kept by hand since without a tick. A file linked to the title meanwhile stays beside the new one, and so does every file of an import decided before 0094 that is taken up again: the import says so, and the Duplicates page removes it by hand. An unplaced unit of a series' import taken up again is decided anew, against the files as they are then.
- A file moved into the recycle folder whose record was lost is looked for under every name the write layer could have given it (its own, then up to 999 numbered ones, a long name cut by the write layer's rule), by the next run of its import, the cleanup for a removed duplicate, and a conversion's finish job. Its record is forgotten only when that place is proven absent: one that cannot be looked at (an I/O error, access refused, a symbolic link in the way) keeps the record and stops the import, which looks again a few times and then waits for a person. A long name was tested for an import and a removed duplicate, not for a conversion. A conversion's finish step treats a recycle folder it cannot look at (any error but "not there") as a reason to wait and try again, not as the original being gone.
- An upgrade to the same name links the old file into `.axis-recycle` before the swap. If the import is then dismissed, or a placement fails after that link and is never retried, that recycled name has no removal time and stays until removed by hand. Nothing is lost: it is a second name of the old file.
- Waiting imports, and imports left running for ten minutes by a job that gave up, are queued again by the movies' follow-up job, so only while the Movies module is on.
- That media servers ignore the dot-names `.axis-partial-*` and `.axis-recycle` follows from their documented rules and was not checked against a running Plex or Jellyfin.
- The naming scheme is the one both Plex and Jellyfin read: `Title (Year) {tmdb-N}/Title (Year) {tmdb-N}.ext` for movies and `Show (Year) {tvdb-N}/Season 01/Show (Year) - S01E01 - Title.ext` for series. A file name carries an edition through the file format's `{edition}` token, written `{edition-Director's Cut}` after the folder's text, but a folder name never does. Jellyfin's `default` subtitle flag is not written.
- The stop during a copy was tested with a real daemon for a movie only. The test needs strace and unprivileged namespaces, or it is skipped.
- Notifications to media servers are recorded after an import is committed, so a crash between the two loses one. The servers' own scans are the backstop. Failures are retried five times over about half an hour and then dropped.
- **DVD disc folders** (`dvd-disc-folders`). Every disc in the tests is made up: the information files written by `tests/axis-test-dvd.c` the way libdvdread reads them, the VOBs made by ffmpeg's DVD muxer. No real disc was used. Not built: a disc folder in a library folder (it is still indexed file by file), Blu-ray folders and disc images (recognised and refused with a message), and a series' titles mapped to episodes on the disc's page (they are assigned by hand once assembled).
- The image's ffmpeg (Debian 7.1) has the DVD reader (`dvdvideo`); Fedora's 8.1 on the development machine does not, so the tests assemble from the title's cells. Against the image, the DVD reader read the made-up discs' information files but no packet (their navigation packs are ffmpeg's empty ones) and ended with status 0: such a result, a failure or a crash of the reader falls back to the cells. A made-up disc without menu tables crashed the image's ffprobe in libdvdnav. The DVD reader's way has therefore not assembled anything for real: it is given a private folder (copies of the information files Axis read, by SHA-256, and links to the parts' descriptors), and its file is taken only when its streams and chapters agree with Axis's model of that reader (subtitles in every presentation of a 16:9 picture, chapters as libdvdnav counts them, checked against the image's ffprobe 7.1.5 on made-up discs on 2026-12-01); on any disagreement the cells' way runs. The assembly's tools run in the helpers' sandbox (probe profile, the scratch directory to read, the parts' files reopened through `/proc/self/fd` by a rule made from each descriptor); the DVD reader's way has not run under it against the image's ffmpeg.
- From the cells, a stream that first appears after the first two minutes of the title is not found, and the assembly fails saying so; a cell whose clock starts again is joined by ffmpeg's timestamp correction, not by the disc's navigation (a jump within one clock leaves a gap as long as what was skipped, which the length check catches past its tolerance); subtitles carry no palette. At a jump between cells, and before a title ends inside the VOBs, a packet's audio fragment is taken out by its first-access-unit pointer for AC-3, DTS and LPCM (LPCM's counted past its three header bytes), and the frame begun before the jump is cut too; MPEG audio has no such pointer and is left as it is, which can fail the decode check. Only made-up LPCM, whose packets hold whole sample blocks, was assembled.
- The first real DVD folder (2026-12-01) was assembled from its cells and failed check 3: where the title's clock starts again, ffmpeg's timestamp correction puts a frame on the timestamp of the one before it, and the decode's null output says so. Check 3 excuses that line alone, read strictly, only in a file made from the cells of a title of two cells or more, up to 16 times for each join and decoded stream and 64 in all, and its sentence counts them; a timestamp that goes back still fails. The bound does not look at which cells' clocks start again (the plan does not carry that flag). A worker's decode is excused only when the worker and this server are both of that release: update this server first, then its workers (an earlier daemon refuses a worker's result that carries the count, and its title then fails with the lease's reason; the worker's log says why). From the cells, a title with two sound streams whose clock starts again is left with a gap as long as the jump, which the length check catches only past its slack (task 8.3 of `dvd-disc-folders`).
- A file imported with such frames keeps their count (`library_file.equal_dts`) and is not converted ("Repeated timestamps from a DVD"): a conversion's check 5 allows none, so the encode would be spent on a file it refuses. It stays so until task 8.3 makes the clock continuous and the title is assembled again. The count goes with the index's row: a file moved or renamed outside Axis keeps it when a scan pairs it by inode, size and time, and loses it when it is copied with a new time or other content is put at its path (a conversion is then tried, and its check 5 refuses it).
- Refused, not assembled: titles with several angles, of several program chains, or with interleaved cells. CSS is recognised by the packs' PES scrambling bits (four or more, and 5 percent of the video and audio packets sampled at three places of each set's first two parts); the information files say nothing of it.
- The quality of an assembled file is DVD, checked against the film's profile at the import: a profile that took a DVD-R release as Disc and does not include DVD blocks the import with its usual, overridable reason.
- An assembled file is moved beside the disc folder in the download as "DVD title NN from import I (assembled by Axis, R).mkv" (never over a file) and imported from there by the import's mode: with hardlinks (torrents left seeding, or `import.take_files` "hardlink") it stays in the download until the download is removed, and a client that removes a torrent with its data leaves it (the Leftovers page lists it). A download that is the disc folder itself is refused (nothing is written inside a disc folder). A title goes to a worker only when one that proved the download's disk is connected, not held paused, and listed `disc.assemble` in its last claim (a worker of an earlier release never does); one handed out and not taken for half an hour while none such is connected is given up, and the import says which disk to mount. A job that failed is noticed at the import's next run (at most ten minutes later). At most 16 DVD folders of a download are read; a download with more is blocked as having too many disc folders.
- A worker's file is not taken on the worker's word: this server binds it to the worker's digests (samples, and every byte unless `convert.confirm_whole_file` is off: a read of the whole file on this server, as for a converted file's checks) and reads it with ffprobe itself; the whole decode is this server's when "Where converted files are checked" is "On this server" (heavy work here), else the worker's, bound by the digests.
- The six checks' bounds (2 seconds or 0.2 percent for the length, 75 to 102 percent of the cells' bytes, 40 percent with LPCM, at most 16 lines about frames with the timestamp of the one before for each join and stream, and 64 in all, for the decode) are reasoning, checked against made-up discs and one real title only. Interlaced files (many DVDs) are not converted afterwards, because conversions do not deinterlace.

### Identification

- How often real names come out sure, likely or unknown has not been measured after the latest rules. The rules are tested against a stand-in provider with made-up titles.
- TMDb's search is fuzzy and returns 20 results a page. When no answer on a full first page has the name, the second is asked for; a movie beyond it stays unknown, never a wrong link.
- Titles of one name are judged by their full records, at most five read per folder. A year two off is likely, not sure. Three off and more is another title.
- The wider runtime band for the only movie of its name (25 percent, and 60 percent longer with an edition word such as Extended or Director's Cut) is reasoning, not measured.
- No run removes or changes a link. A link that a later look does not confirm stays and is listed as "Linked, now uncertain" until a person keeps, changes or undoes it; until then it counts as linked for upgrades.
- Movies linked under the first version of the rules are not looked at again for a new version, only when something in their folder changes.
- A folder left unknown is not looked at again when the provider comes to know its movie, until something in the folder changes or a person searches for it on its page.
- Parts (CD1, CD2) are linked as copies of one movie; the runtime check takes the longest, so they go to review.
- An identifier from an `.nfo` makes a folder sure only when one of its names reads as that title. No `tvshow.nfo` is read.
- A person's decision belongs to a folder's path. When a folder's grouping changes (a second movie put into a movie's folder), the decision is lost and the new units are looked at afresh.
- A series folder without a year is sure only when exactly one series of its name fits its episodes. A daily show without a year in its folder name waits for a person.
- At most 5,000 videos of one series folder are read.
- Episode files are placed by their own names. A season folder's number is never combined with a bare episode number (`Season 01/05.mkv` is held).
- Every run of a library folder aggregates all of that folder's videos twice before it looks at up to `identify.units_per_run` (25) of them; that cost grows with the folder and was measured only on test trees.
- Whether TMDb's movie search answers a regional release date when asked with a region is settled only by its documentation, which Axis follows by sending no region.

### Players and media servers

- Plex: a fully direct play, a converted video stream and a subtitle conversion were never observed, so their fixtures are constructed. Plex states no reason for a conversion, so the reason is inferred; a user's quality setting that forces a codec change counts against the device, which is the safe direction.
- Past plays carry no playback decision, so every verdict starts as unknown and improves only as sessions are observed.
- Over plain `http` the media server's token crosses the network in clear. The redirect check compares host names as text. A server, or someone spoofing it on the network, could feed false direct-play evidence.
- History import reads at most about 10,000 plays a run.
- Jellyfin: 7 of the 27 reasons it can state for a conversion were seen; the other 20 are mapped from their names. It lists a conversion only while it runs and has no play history for each device, so a device is considered for a library only once it is seen playing it.
- Plex is asked to rescan once for each folder, Jellyfin once for up to 32 folders. The Plex library section is chosen by the stored library locations, read hourly. Plex's automatic detection does not work on most network mounts, which is why the request matters there.

### Estimates and profiles

- Every number in the estimator's table of priors is reasoning about typical encoder behaviour, not a measurement. Estimates are labelled uncalibrated until real samples replace them. Run the sample measurement on real files before you trust a figure.
- The estimator learns from finished conversions in two ways, both limited. Every verified conversion is a calibration sample for the model, which records the measured bitrate of the output picture, by output cell. And conversion runs correct their own estimates from the real sizes of files of the same kind already converted by a run with the same profile version (conversion runs, below). The ratio of real size to estimate for each revision is also kept as a view (`conversion_estimate_seen`). Single conversions asked for from a file's page, and audio, are not results of a run, and nothing is fed back into the model's priors.
- The Maximum compatibility target converts almost nothing as configured, because "already efficient" reuses the Analysis threshold for H.264. That threshold needs its own value for this target.
- The compatibility verdict is stored when a profile is assigned and can go stale; a conversion computes it again.
- An administrator's acceptance of an unknown verdict is of a media server library and a profile version, not of devices: a device that starts playing the library later is covered by it. It does not count while the verdict is risky, but it is not ended by it: once the risky device stops counting, the acceptance counts again. Assigning a profile to a library folder does not read it and asks for its own confirmation.
- The test that no profile definition can reach a fixed rule compares the eligibility code with an oracle written by the same author, so a shared misreading of a rule would not be caught.
- In a large generated library the music Space saver profile converted no files. The cause was not confirmed; check on real music before building audio conversion.
- Lists filtered by a target or a profile are slow on very large libraries (seconds at 770,000 files in a sanitizer build), and some miss their deadline at 2.4 million files.

### Conversion arguments and encoders

- The hardware encoders (`hevc_nvenc`, `h264_nvenc`, `hevc_vaapi`, `h264_vaapi`) are run by the tests only on request (`make check-hwenc`). They have produced files with ffmpeg 8.1 on one-second clips, where both HEVC hardware encoders kept 10 bits, colour and exact HDR10 values. They have not run with ffmpeg 7.1 or inside the container image. Each worker's capability check decides what it offers.
- The hardware encoders' quality mappings are priors, never compared for picture quality.
- **Order of encoder families** (`convert.encoder_order`) changes which encoder a conversion uses, and so its file: the profile's quality level is the same, but each family's number for it is a prior. A conversion run with the order set has not run on real hardware. The estimates do not follow the setting; they assume the encoder of `estimate.encoder`.
- No encoder option states HDR10 values for the hardware encoders. They pass on what the source frames carry and write it at keyframes but not in the stream header; players read the container's values, which are present.
- Found by experiment and worth remembering: MP4 `+faststart` with output to a descriptor writes a corrupt file and still exits 0 (not used); the `-color_primaries` and `-color_trc` output options carry nothing (a filter on the frames does); x265 told that a file is HDR10 without light levels writes zeros.
- The image is about 560 MB, nearly all of it ffmpeg and its dependencies. Its ffmpeg has the NVENC encoders compiled in; using them needs GPU pass-through to a worker.

### Conversions

- The automated tests convert generated four-second clips on tmpfs with the software encoders, with a worker on the same machine as the same user. The first real replacements should be titles that could be downloaded again.
- The check of copied tracks compares every copied track and attachment bit for bit. Tracks that a plan makes anew (a stereo AAC track, a subtitle converted to another text format) are compared only by their streams, their length and a clean decode, so a silent stereo track or a subtitle whose words changed would pass.
- The checks decode both files in full, and one reads the original once more. For a 40 GiB original that is several minutes of one disk at idle I/O priority. Their cost on a feature-length movie was not measured in the tests.
- The picture comparison pairs frames by the nearest timestamp, which needs ffmpeg 6.1 or later, and ignores each window's first and last frame. Its floor of 0.85 was chosen on test clips. VMAF is not used.
- An AAC stream that the `aac_adtstoasc` filter refuses fails the check, which keeps the original.
- A "later" refusal when a worker takes the work (storage read-only, the volume away, too little space) uses one of the encode job's three attempts.
- That an attempt ended reaches the conversion only at the tidy job's next run (every 15 minutes, at start-up, and when a volume comes online). Until then the conversion reads "Being converted on a worker" while its job waits in the queue.
- A worker stopped by `SIGSTOP` leaves its encoder running in another process group. It goes on writing its own output in the work area until the worker continues and stops it.
- A worker that runs as another user than the daemon cannot write in the work area, which is the daemon's own with mode 0700.
- A conversion's finish job stopped by `SIGTERM` in a real daemon was not tested. Its placement is stopped at every step in-process.
- A file Axis made from an SDR source counts as SDR for the player verdicts only while its inode, size and modification time are those Axis settled. Eligibility and the Library pages still show such a file as HDR uncertain.
- A trial rejected for a reason that is not the profile's can be set aside by an administrator.
- A conversion that stops for a person because its records and the disk disagree removes nothing of the library. Its output still in the work area is a leftover from then on, removed after "Remove work-area leftovers after" (a day by default), and the conversion says so; an output already moved into the library's folder under its temporary name `.axis-partial-*` stays until removed by hand (the database check lists it).

### File preview

- An import's page plays a video file of its download (`preview-import-files`): `GET /imports/:id/files/:position/play` and `.../stream`, an administrator's, while the import's files are where it recorded them (blocked, waiting, partly imported, dismissed, or imported with files left). The file is named by the import's number and its position in the import's list; it is opened as the import opens it (read guard, `O_NOFOLLOW` on every part, a regular file with the recorded inode and size), so a symbolic link is refused, and the stream shares the library players' code and cap of 8. There is no link for a media player and no download link for these files. A file's modification time is checked only when the import recorded it (`source_mtime_ns`); otherwise the inode and size are the test. The browser note comes from the picture's codec and the file's name, because the import stores no container or sound codec. This ran in tests with an HTTP client only, not in a browser.
- Playing a file or a trial ran in the tests with an HTTP client only. No browser, VLC or mpv has played a file from Axis, and what the Play cards say a browser can play comes from the probe's record and general knowledge, not from trying browsers.
- A file being sent is not stopped when its administrator logs out or loses the role, and a link for a media player is not tied to the account that made it: it works for its 4 hours or until the daemon restarts. A standby that takes over does not accept the links of the daemon before it.
- Several ranges in one request are answered with the whole file, not with a multipart body.
- A core dump of the daemon holds the key that signs the links. Stopping waits for the openings on a thread with no deadline. A read that hangs keeps its thread after its place under the cap is given back.
- While an answer waits for the disk, libsoup does not watch its socket: a client that leaves then is noticed one or two pieces later. A read on a disk that hangs cannot be cancelled and holds its place under the cap of 8 until the disk answers.

### Conversion runs

- A run's list is a snapshot. A file that became eligible later is not added, and a file that is no longer eligible is skipped when reached. A standing run adds the files that arrive later, each decided once: a file it left out (an unreadable probe, kept by hand) is not looked at again when that changes, but for a file it left out as pinned, which it looks at again once a scan finds its other links gone.
- Not built: a read limit for each disk.
- A standing run takes files new to the index after its mark. A file already in the index that enters its scope later (an episode linked to the series by a person after a review, a file moved between folders, a file found again after it was missing) is not taken, and neither is a file an import replaced under the same name (the index row is kept). Plan a new standing run to list them.
- One standing run for each kind of library folder (movie, TV, other video): two standing runs on two series, or on two movie folders that share no file, are refused although they would not overlap.
- A standing run finds a file a scan found at its next look (every 15 minutes), and an import's files after the import; a new file waits for its quiet period (two days by default, as the import's recycle window) and for whatever else holds it, and the run's mark stays below the oldest file that waits, so a file held for good (an import left open, or a TV file while no details provider serves series) is read again at every look. The files of the last hour are read again at every look too.
- A standing run covers the library folders it was planned with: a folder of its kind added later is named on its page and needs a new run. A look that finds more files at once than `convert.run_pickup_limit` (100) holds the run until an administrator confirms them or takes them out; a paused standing run takes no new file until it is resumed.
- Files kept by hand are left out of a standing run's new files even with the choice to convert kept files. An import that ended partly imported is over for the files it placed.
- A standing run waiting for new files runs again only from the step, when no other run runs and it can convert now (its hours, a worker, a disk that can take a file); while another run runs, its new files wait. A person's start or resume takes the place of a standing run that converts nothing.
- The order is applied when the list is made. The fullest volume first ranks the volumes by the space available to a conversion then, and a started run is not ranked again as it frees space. A volume too full for the free-space check to pass for its files is still first, and its files wait: the check is unchanged, and the page says which volume it is (as the disks' last check found them). A run that has not started is not reordered either: it can be planned again in another order, which makes another run.
- Estimates are corrected only from files of runs listed since migration `0093` (earlier runs' files and single conversions carry no kind), once five files of a kind are done; the kinds have three wide classes of bitrate. The share of files that saved nothing is one for the whole profile version, not for each kind. The list's figures are corrected when it is made; only the table by disk is corrected again as results come in.
- The table by disk reads every entry of the run twice and the settled entries of every run of the revision twice (a partial index serves those): about 0.16 seconds for a run's page at 50,000 files beside a run of 50,000 in a sanitizer build. Free space is the figure each disk's last check stored; the Savings page shows the space the file system reports as free, the run's page the space a conversion may use, which is less by what the file system keeps back.
- One run asks for files at a time, at most 8 at once. The connected workers' capacity is the sum of their "jobs at once", whatever else they are doing.
- The step runs every minute on the `maintenance` queue, so the next file can wait a minute plus whatever runs there.
- The unit for TV is the series that identification linked. A TV folder that is no series is one unit. Two copies of one movie are two units.
- Hours are the server's local time. A time budget counts paused time.
- A run pauses itself after three failures in a row, twenty refusals in a row (a constant), an encoder crash, or a verdict that no longer lets a replacement through (not safe, and not unknown with an acceptance in force).
- Tested against generated libraries of up to 50,000 files and 1,500 series, with the tests standing in for the worker's results.

### Workers

- Wrong worker tokens are throttled by client address. Behind a reverse proxy that is not listed in `server.trusted_proxies`, every worker shares the proxy's address, and one misconfigured worker can get the others throttled for a time.
- A worker token is a bearer secret. Whoever holds it can claim work and read job descriptions (paths relative to a volume, stream facts), though not media. The daemon speaks plain HTTP, so across a network the token needs TLS at a reverse proxy. The worker refuses unencrypted addresses that are not loopback unless told otherwise.
- A worker reaches media through a mount that is checked by content. A mount that hangs when the worker starts does not block its registration, and a job whose thread does not end is abandoned safely. A worker pauses itself after an encoder crash.
- A worker's `ffmpeg_threads` caps each of ffmpeg's decoder, filters and software encoder, not the machine: an encode can keep about three times that many threads busy. A CPU limit on the container caps the whole. The sample measurement keeps its own four encoder threads and the capability measurement its two.
- `decode_on_gpu` has run only with a stand-in for ffmpeg: no GPU has decoded a file for Axis, with NVDEC or VA-API, and no fallback was caused by a real device that was missing. Believed, not run: ffmpeg decodes on the processor a stream whose codec or profile the GPU's decoder does not take, and an HDR10 source's static values survive a GPU decode (check 4 compares them). A software encoder's conversion never decodes on the GPU, and the decoded frames always come back to memory.
- When ffmpeg fails while the GPU decodes, the file is converted again with the processor decoding, with the encode's whole time limit, so a file whose GPU decode fails late takes up to twice as long. Only an exit with an error status is run again: a crash pauses the worker as before.
- The daemon is not told a worker's load limits (that would be a new member of the protocol): the Workers page does not show them, the attach guide does not offer them, and a conversion records the vector the daemon gave, not the load options the worker added. The worker writes them in its log at start.
- The Compose example's worker service has not been started by a Compose front end.

### This server's own worker

- Run only by the test suite, outside a container, with the real `axis-worker` and software encoders on a generated clip, in this process and from the real `axisd`. Not run: in the image, under Compose or Kubernetes, with a GPU, on a real library, as an arbitrary user id.
- The preference for a worker of a person is a deferral, not a placement: this server's own worker passes over a job that another connected worker could take (by the disks it registered, its encoders, the kinds it last claimed) for 30 seconds from when the job became ready, or from the last resume of conversion work. A worker of a person that is busy, or whose own claim turns the job down for a reason the daemon does not see (a disk it stopped proving since it registered), costs the job those 30 seconds and no more.
- A worker of a person that measures checks on `worker` is offered them as before; this server's own worker counts as a worker there too, so on one machine `worker` measures on the same machine, and confirming the whole file (`convert.confirm_whole_file`) reads it once more.
- Its scratch and state are in the data directory (`this-server/`). A sample measurement writes its excerpts there; on a data volume that is slow or small, that is where the room is taken.
- When `axisd` is a container's first process, a worker of its own that is killed while ffmpeg runs leaves ffmpeg's ended process as a zombie until `axisd` exits: `axisd` reaps only what it started. The Compose example sets `init: true`, which adds a process that reaps them; Kubernetes has no such option for a container, and `shareProcessNamespace` is not wanted (it shows Axis's processes to the pod's other containers), so there they stay until `axisd` exits. They need a worker killed during an encode, and hold no memory.
- Its log lines are relayed into `axisd`'s log a line at a time, cut at 4096 bytes; a crash report of the worker reads as warnings there.
- It needs `axisd` to listen on `0.0.0.0` or a loopback address: listening on another address only, it is not started and says why. Its token is accepted only from a loopback peer address with no forwarding header; any process that shares the loopback (a pod's other containers, the host's with host networking) and holds `NET_RAW` could read it on the wire.
- A change of its thread cap, of `sandbox.mode`, or of the set of the disks' paths starts it again once it holds no job (it is given none meanwhile); a job that never ends keeps the old settings until it does.
- Only the daemon that holds the database's lock runs one; a standby starts one when it takes over. The one row of `worker` is shared, so "This server" is whichever daemon serves, with that daemon's disks and encoders once its worker registered. The measurement of its encoders is kept in the data directory by ffmpeg build, families and sandbox (off or not), not by machine: two daemons on different machines that share a data directory share it, and after a takeover onto other GPUs a person selects **Measure this worker's encoders again**.
- It never assembles a DVD title (`disc.assemble` is left out of its claims and of the kinds it is written down as taking).
- Under systemd, a unit of a person's own needs `KillMode=mixed`: with the default, systemd's SIGTERM reaches ffmpeg too, and the worker may report its job failed (an attempt spent) instead of giving it back. No unit ships.
- The deferral's SQL is evaluated for each candidate job, with a subquery per connected worker: nothing with a few workers and tens of jobs, a scan every 5 seconds with thousands of fresh ones.
- Going back to a release before migration 0099 means restoring a backup: an older daemon refuses a database a newer one migrated.

### The helper programs' sandbox

- Run only on Linux 7.2 (Landlock ABI 10, seccomp), outside a container, by the test suite under the sanitizers, with the sandbox enforced. Not run: inside the image (the image build's `make test` runs under the build's seccomp profile, the first time there), Docker's, containerd's and Kubernetes' default seccomp profiles (whether each allows the three Landlock calls), Podman's on the owner's worker, a kernel without Landlock or with an ABI below 4, 5 or 6, and ARM64.
- NVENC (NVIDIA driver 615) and VA-API (Intel's iHD) test encodes ran in it, enforced, on one machine (`make check-hwenc`). The convert profile with the GPU opens the render nodes (not the card nodes) and `/dev/nvidia*`, and reads the GPUs' own folders of `/sys` and the entries of `/proc` and `/sys` those drivers were traced reading; another driver or version that needs more fails its capability check, and `AXIS_WORKER_SANDBOX=off` on that worker tells whether the sandbox is the cause. NVIDIA's library makes a local socket to look for its MPS server and fails when refused one, so the GPU's filter lets it make one but never connect it: an MPS server cannot be used from the sandbox.
- No real yt-dlp has run in it: only the stand-in. What Python, Node and yt-dlp's challenge solver read and write was worked out, not watched; the YouTube profile reads `/proc` and the name lookup and certificate files of `/etc`, and writes the fetch's folder and its cache (also `TMPDIR`).
- Ports, not addresses: with ABI 4 yt-dlp connects only to its ports, to any address (the metadata address of a cloud included). UDP is ruled from ABI 10; before it, yt-dlp may send UDP anywhere. The filter lets it make TCP and UDP sockets over IP and routing netlink only. The other profiles make no socket at all, but a GPU encode's local socket that it cannot connect.
- Without the scope rules (ABI 6) yt-dlp can still signal a process of the same user outside its sandbox, other than the daemon (the filter cannot tell the programs yt-dlp starts from other processes). ffprobe and ffmpeg signal only themselves and their own group: the child writes its own process id into its copy of the filter before installing it.
- Below ABI 3 Landlock does not rule truncation: the filter refuses opening to read with `O_TRUNC` and answers `openat2()` "not here" on such a kernel.
- yt-dlp's cache is written by each run and read by the next, so a run that was taken over can leave code there for the next one (equally sandboxed).
- Landlock rules opening files, not looking at them: a helper can still `stat` a path and read a symbolic link anywhere. `/proc` entries that every user may read (another process's command line and status) stay visible to yt-dlp and to a GPU encode; another process's environment, memory and descriptors do not.
- The filter is a list of what is refused, not of what is allowed, written for x86-64 and ARM64 only; on another architecture the filter is missing and best effort says so.
- A child-side failure (rare: the trial at start applies the same layers) is reported as a run that could not be started, and the helper does not run.
- A worker's sandbox is reported at register. A worker of an older protocol is refused as before; the Workers page says "Not reported" until a worker of protocol 4 registers.

### Deployment

- Not run anywhere: Docker and Docker Compose, the `docker run` form, a system-wide Quadlet install, a certificate from Let's Encrypt in the Traefik example, and any Compose front end but podman-compose.
- On a host with SELinux the examples need `label=disable`, and rootless Podman needs the data folders given to the container's ids. Both are documented beside the examples.
- Through rootless Podman's port forwarding every client reaches a container from the container network's own address, so the client address that a proxy reports is right only for clients on that network or with rootful networking.
- Kubernetes: applied once to a kind cluster of one node with Calico and Traefik, with the portal, and the NetworkPolicies exercised by test pods (task 4.16 of add-request-portal); the worker was not applied, and the Traefik IngressRoute is written from the documentation. Some provisioners make every volume writable by everyone, which the daemon refuses for its data directory; the example points the data directory at a subdirectory that the daemon makes.
- An arbitrary user id was run only within rootless Podman's subordinate range, not in OpenShift's range.
- The image workflow names its actions by major version, not by commit, and builds each architecture in a job of its own on a runner of that architecture. Images for amd64 and arm64 can also be built and pushed locally with `deploy/images.sh`.
- The first administrator's password, when given as `AXIS_ADMIN_PASSWORD`, stays in the process environment. The `_FILE` form avoids that.
- Logs, JSON or not, go to standard error.
- `/metrics` sees what the shell answers, not requests that libsoup refuses itself, and counts event streams without timing them.
- The documented restore goes into a database created empty. Never restore over a database Axis has used. The examples create the database with data checksums; an existing database needs `pg_checksums --enable` with PostgreSQL stopped. There is no point-in-time recovery in the examples.
- An older backup restored over disks that moved on loses no file, but titles are downloaded again, imports block, and recycle and partial files are orphaned. `axisd --check-database` lists those files and removes none.

### Outbound binding

- Name lookups are not bound; they use the system's resolver. The database, loopback and `axis-worker` are not bound either. Under the default scope only indexers and details providers at public addresses are bound, judged by the address connected to, so a name that resolves to a private address is reached directly.
- Before Linux 5.7 a process without `CAP_NET_RAW` cannot bind to a device, and then every bound connection is refused.
- IPv6 through the interface needs an IPv6 route out of it.
- The VPN container lines of the full-stack example are written from that container's documentation and were not run.

### Needs attention

- Every notice is an administrator's. A user who is not an administrator sees no bell, no page and no "Needs attention" card on the dashboard.
- The waits before a notice appears are constants: a disk 10 minutes, a download client or an indexer 30 minutes (an indexer also needs a second failed contact), a media server 30 minutes and two checks, a silent worker 10 minutes, the outbound interface 10 minutes. Only the low-space share (`storage.low_space_percent`) is a setting.
- The counts for movies and series, including the line for releases that wait for "Grab this one", are made only after a search or an import ended, at most every 5 minutes, and every 10 minutes otherwise. They can be up to 10 minutes late.
- The duplicates notice reads a number that the hourly import cleanup leaves, so it can be an hour behind the Duplicates page. The leftovers notice is as old as its hourly count.
- A dismissal lasts while its notice lasts. A count that drops without reaching nothing keeps its dismissal, so 12 dismissed, 5 left and then 12 again (others, with no higher id) stays hidden.
- A notice that is kept because a source could not tell is as old as the last reading that knew. A disk that is away keeps its last "almost full" notice and figures.
- A finished download that cannot be imported has a notice 10 minutes after it last grew. The notice names no cause. While any disk is away or its client is not working, that notice is neither made nor ended.
- A release that only a person can grab reaches its own line only when the last search of that one episode found it; a search of a season or of the whole series does not. The line stays after a person's grab fails until the episode is searched again.
- An indexer that is never contacted keeps its last state, and its notice, until a person tests it.
- A worker switched off on purpose is "not heard from" for a day, and is then taken as switched off.
- The failed-jobs notice counts every failed job that is still kept, however old.
- Files that were not found are a notice although they end by themselves.
- The notice for imports that wait for Read-only storage always has the number 1, so a dismissal holds while more arrive.
- A details provider's refused key is known in memory only, so its notice, once dismissed, is shown again after a restart while the key is still refused. After a start, whether a key that is set is refused is not known until the provider has answered a request.
- A reading has no overall deadline: against a database that does not answer it takes the sum of its sources' deadlines, about 14 seconds.
- An indexer without its key is a notice only while its last contact did not work, since a feed that answers without one needs none. While the outbound interface is down, only the indexers whose state's message names the interface are left out as its consequence; download clients and media servers under scope `all` still have their own notices after their waits.
- A details provider's missing key counts only the titles that modules refer to (managed movies and series, linked library folders, requests); a title only seen in a search or in Discover does not. TheTVDB's is told only while a series follows its numbering, or new series are to follow it by the setting (then whether the key is missing or refused).
- A release chosen with Grab this one that failed lasts while no later grab of its movie or episode exists and no automatic search of it finished since. A movie that has its file (a replacement chosen by hand) and that Axis does not search for keeps the notice until a person grabs again, or the history's keeping time removes the grab.
- What holds YouTube back is known from the last look at yt-dlp's program and folders (a YouTube page, a look, a download, a fetch, the start), not from the notice's reading: after yt-dlp is installed or a setting is changed, the notice follows the next look.
- The notice about a reverse proxy is known in memory only and is worked out again after each start, once ten forwarded requests came; until then it is not known and a dismissal is kept. The connection limits' refusals are no notice.
- A version that waits to be proved and a rejected trial are counted for the current version of each video profile that is not proven; a trial rejected after a proof is no notice. A run of trials that paused itself for a rejected trial has its own notice beside the trial's.
- While plugins are on, the notices are told to plugins as two events (`notices-outside-axis`, slice 1): `attention.raised` when a notice appears or its level rises, and `attention.ended` when it has been gone for 5 minutes. A number that grows, a level that drops, a new sentence and a dismissal tell nothing. The reading after the one that found a change writes the events, so the first comes up to about a minute and a quarter after the bell.
- Only a reading in which every source was read finds a notice gone. A notice whose source cannot tell yet (a disk not checked since the start, a download while a disk is away) is not gone, however long that lasts.
- A notice told before a start is told ended no sooner than an hour after the start, because some waits begin again with the daemon (the outbound interface, a silent worker). A notice that ended while Axis was stopped is therefore told ended an hour after the start.
- Axis keeps the sentence, the page and the level of each notice it told until it has told its end, in `attention_told`. The sentence kept is the one of the last reading that changed what the board says (its notices, levels, numbers and "newest"), so an end can say "offline for 11 minutes" of a disk that was offline for longer.
- Nothing is told or recorded while the daemon has lost its database lock, and what stands is told once when it holds the lock again. The board's side of that is tested; the daemon's turning it off and on (`on_lock_lost()` and `on_lock_regained()` in `src/axisd/main.c`) is not, since a test would need a real daemon to lose its lock while a notice appears, with minutes of real waiting.
- A library scan that ended incomplete is a notice only for read errors, a missing, replaced or empty folder, a filesystem that stopped answering and a failure, and only after a complete scan of the folder.
- No test: a disk not recognised at its path, a disk mounted read-only, a marker that cannot be written, a conversion run that paused itself, the cleanup step that writes the duplicates count, TheTVDB's missing key with titles of its own, yt-dlp's folders not as Axis keeps them, and the one notice with their number for more than five indexers, versions or trials of a kind.
- Measured under the sanitizers: the movies count takes 55 to 58 ms on 5,000 movies; the series count takes about 1.2 seconds over three readings on 1,500 series with no files, grabs or searches. A library whose episodes have them was not measured.

### Deleting and replacing downloads

- "Delete this download" exists only for an import that a download of Axis's brought. A folder that a person named for a manual import stays the Leftovers page's.
- A torrent that its client no longer has is deleted by Axis only when the client keeps Axis's label or category in a folder of its own. Without such a folder Axis deletes nothing itself, not even a single file.
- A torrent that its client still has is refused when the place the client reports is not named as the torrent is (a torrent with no folder of its own, or one renamed at the client), or when it was moved in the client after it completed. Remove it at the client.
- A few milliseconds pass between Axis's last look and the client's removal. A torrent moved in its client in that moment is deleted where it is. This applies to "Delete this download", to a replace and to "Give up on this download".
- What a client reports as a torrent's place is believed. What qBittorrent and Deluge report for an unfinished torrent, and for one with no folder of its own, is assumed and not observed.
- The place rule of a replace reads paths as text through the path mappings. A symbolic link on the way is not detected. A torrent client that downloads to a folder that no path mapping reaches gets every replace of a torrent refused until a mapping is added.
- Every removal of a torrent with its data passes one check in the downloads layer: "Give up on this download", "Block and search again", an ordinary failure, Remove on the Downloads page and the removal after an import remove a torrent without its data when its client says it is in a library folder or at the top of a disk. A place that cannot be judged (no mapping reaches it, or the client does not answer) is removed with its data.
- After a deletion, a search can grab the same release again unless the blocklist box was ticked.
- A replaced download that finishes where its client is not asked to delete it is left at the client, and stays there until someone removes it.
- A movie gets no offer to replace while another live download of its title that no grab follows is at a client. Series have no such check.
- The Downloads page reads at most 2,000 blocked or partly imported imports for its links to "Delete this download".
- No test: a disk mounted read-only at the deletion; a file under a temporary name at the moment of the deletion; a download that completes under the lock while a person confirms a replace; a new release that the indexer, and not the client, fails to deliver; two replace posts at once; for series, a replace by force, a download at a torrent client and the "left at the client" outcome.

### Anime

Anime support is for a well-known series that is found, downloaded and numbered by season as the media server numbers it. It is not a collector's workflow.

- A series is anime only when a person marks it, or when Sonarr said so at migration. Axis never marks one by itself. The one-step Add on Discover cards and search results always adds a standard series; use "Add with options" to mark a series as anime.
- Absolute numbers are TheTVDB's own, and are used only when each is on one episode and they run in order. A series must follow TheTVDB's aired order to have them. A series whose files are already on disk keeps its numbering when you mark it as anime; change its numbering afterwards.
- TheTVDB's `absoluteNumber` (on every episode, unique and rising among seasons 1 and up, 0 on most specials) was confirmed on three series, on 2026-11-30 the last.
- Not confirmed against real indexers: whether a text search for `Title 137` finds `[Group] Title - 137`, how the number should be padded, and whether the TV category already returns the anime category's releases. Each anime episode search makes up to three requests at an indexer, which matters on a small daily allowance.
- Under a name that is not the series' title or original title, the low-numbered releases of a series with several seasons are listed but never grabbed by a search. A person grabs them with "Grab this one".
- Some whole-series names are refused as part names: a name that contains a shorter name of the series followed by more words, and a romanised name that starts with a short other name. A season's own name that contains none of the series' names cannot be told from a whole-series name.
- Two ways past the name rules are known and stand. A sequel whose name differs from the series' title only by a hyphen, a colon, a comma, a dot or an underscore counts as the title. A part of the series that TheTVDB files as two seasons can have a high number mapped to the wrong season.
- Refused although some may be fine: a mixed form such as `S2 - 05` or `S01E137`; a name with a year before the number, even the series' own year; `Title 01-36 Complete`; an episode whose own title holds words such as "(Part 2)"; a half episode; specials and OVAs by number.
- A bare number or range after the title with no hyphen is a person's grab only.
- A download grabbed by absolute numbers is held to its claim whole. An extra video (a sample, a creditless opening) in a batch that also lacks an episode blocks the whole import, which then waits for "Assign by hand".
- A batch that lacks a file is imported, and that release, by its exact name, is not grabbed again while the episode has no file. The same release under another name can be.
- The comparison of Sonarr's absolute numbers with TheTVDB's is made only by the migration run that creates the series.
- Not in it: an anime details provider, dual-audio and subtitle preferences, preferred groups, absolute numbers under TMDb's numbering, a person's own correction of a number, and checking the CRC in a file's name.
- No test: a range pack through a real search and import; a word request that fails; a definition-driven site end to end; the scheduler's own run for an anime series; the pages in a browser.

### Migration from Radarr and Sonarr

- The answer shapes were confirmed against Radarr 6.4.4 and Sonarr 4.0.20. Sonarr 3 was never read.
- Still believed: a queue record's `movieId` in Radarr and `seriesId` in Sonarr, and whether a season pack is one record; addresses with a URL base; `tmdbId` and `tvdbId` where the app has none (0, null and absent are all taken as none); the `minimumAvailability` values `tba` and `preDB`; the series type `daily`; the `monitorNewItems` value `none`; quality names other than the ones seen; rate limits over thousands of requests in a row.
- Believed and central: that Sonarr's season and episode numbers and its episode identifier are TheTVDB's aired order and episode id. If that is wrong, a run links nothing and reports every file; it does not link files wrongly.
- Without a TheTVDB key a series comes over under TMDb's numbering only through the strict check (design.md of `migrate-without-tvdb-key`), which errs toward skipping: air dates must be equal, so a series that TMDb and TheTVDB date a day apart is skipped though its numbering may be the same; a monitored episode dated on one side only skips its series, also when it is only announced; an episode with a file that neither side dates skips it. The check compares places and dates, not titles. A TheTVDB key migrates every series under TheTVDB's aired order instead.
- Without a key a reading asks TMDb for every season of every matched series that is not fresh in the store (at most 20,000 seasons a reading): a library of 500 series with five seasons each is about 2,500 requests more, at TMDb's pace.
- An anime series migrated under TMDb's numbering has no absolute numbers: a release named by an absolute number is not matched to it, and nothing is compared.
- A plan read with the key is "Not looked up yet" once the key is gone, and the reverse, until it is read again.
- The strict check has run against the stand-ins only: no real Sonarr has been migrated without a key.
- When a download queue's answer does not say which titles it is for, "Start searching" holds nothing back and only warns. A run ticked to start its own searches then starts nothing; that path has no test.
- A file brought over is not "kept": it carries the mark that keeps another release from replacing it, but a conversion treats it as any file. Only a file kept by hand is left out of a run, and only a conversion with the choice replaces it. A run planned before that decision keeps its stored left-out counts, which name brought-over files as kept.
- The per-file control on an episode under Better releases "Never" decides by whether every kept file of the episode is brought over, so an episode with one file of each kind offers "Stop keeping it by hand".
- A reading and a run can be in progress for one connection at once. A reading that completes replaces the plan, and the run then stops, keeping what it migrated.
- After "Forget" on a connection, its held titles are started together with Start the held titles on the Migrate page (or one at a time), which cannot ask Radarr or Sonarr what they are downloading or still monitor, so it needs the person's statement. The bulk action that lets Axis upgrade its brought-over files is gone (each file still has its own), and Axis no longer remembers which titles a person removed.
- The TV list has no "Held" mark. The connection's page has no cancel or continue button: cancel is on the Jobs page, and to continue you confirm again.
- The preview does not say before the run how many episodes will not match.
- An app that uses Windows paths gets "Path cannot be mapped".
- A movie that Radarr lists without its file record is reported as having no path or size; the separate request for it is not made.
- Daily shows are migrated as any series; matching them by air date under TheTVDB's order is not proven.
- A reading holds the details worker for up to one hour. Limits of a reading: 250 records a page, 400 pages, 5,000 series, 4 requests a second.
- Not migrated, by design: the blocklist, download clients, indexers, custom formats, tags, lists, history, and anything of Lidarr, Readarr or Prowlarr.
- No test: the links pages and the Duplicates page with thousands of migrated links; handing back a migrated movie file; a daemon restart in the middle of a run; a series that Sonarr does not monitor.

### Grab by force, Assign by hand, links by hand and Duplicates

- A forced grab teaches the matcher nothing. The same release is ruled out again by later searches.
- A forced grab for a series is refused while any import of the series is open. A closed forced grab stays bound to its download.
- A series' download or folder is imported by hand on "Import a series by hand" (`by-hand`). Each file's episodes are read from its own name; the page cannot say before the import which file Axis reads as which episode, only that the import's page says it afterwards.
- "Assign by hand" on an import that ended imported is a series' only, and only while the files it left are where they were by its records (a folder imported by hand, a torrent left seeding or left at its client, a folder a rule left). A run that ends imported still removes its download by the ordinary rules, so in the default settings a Usenet job's folder and a torrent removed after its import are deleted with the files they held: a partly placed forced pack's file that says to assign it by hand is then gone, and nothing is offered. Keeping such a download for a person was left out: an imported import has no "Delete this download", so a kept torrent would seed until removed at its client.
- On "Assign by hand" you type episodes (`S01E03 S01E04`); you do not pick them from a list. A download that holds several movies cannot be assigned in one step. The review uses the last run's records and does not read the disk again.
- "Link to a movie or episode by hand" for a TV file opens the series' links page, which lists the file only when it is within that series' reach. A TV file outside every series' reach cannot be linked this way.
- The quality of a file that had no link before comes from identification's record only, not from its name. If identification never read it, its quality is unknown.
- The Identify page does not flag a link made by hand that disagrees with what identification reads. A folder can show as linked to one title while its file is linked by hand to another.
- A change of links renames nothing. "Rename it to match its link" (`by-hand`) gives a file linked by hand on a links page the import's name for it now, and its subtitles theirs, in its own folder: it never moves a file into the import's folder layout, and it is not offered for a file an import, identification or a migration linked. Its records cut short are finished only by the hourly cleanup (or found by the next scan as a move); until then the library lists the file under its old name.
- Duplicates: the subtitles of a removed file stay in place, and a recycle record whose file is in neither place is retried at every cleanup. At most 20 files are removed by one post.
- The pair a one-click grab leaves (`grab-fills-missing-episode`: an episode's old file kept beside the double episode's new file) is listed as any duplicate: the grab changes nothing in what the page recommends. The new file is held while it is the only file of the other episode. The old file can be removed only once the analysis has read the new file; nothing removes it by itself.
- A removed duplicate can be put back (`by-hand`) until two minutes before it is deleted. It is linked again with the standing it had when it was removed (migration 0091): an ordinary import's file comes back ordinary and not kept by hand, a file brought over comes back brought over, and a file linked or kept by hand comes back so with the hand facts it had, all with the quality and release name it had; a file removed before the standing was stored comes back ordinary, and the review says so. A file removed by an earlier version of Axis, or whose title or episodes are gone, goes back unlinked. A folder that is gone is not made again. Its record cut short is finished only by the hourly cleanup; until then the file is at its place but neither listed nor linked. The put back judges the title under its lock but links the file in a later transaction, so a change to the title in between is not seen (the file is linked all the same). A put back that stalls on its disk keeps a claim on its row, which the hourly cleanup respects, and a stalled one is not taken over; the index must list nothing at the file's place, or the put back is refused until a scan.
- A duplicate removal waits for the movie's lock, while the movie links page gives up at once and says to try again.
- A duplicate is not removed while a conversion of it is queued, encoded, checked or placed, as a rename is not. That is read under the title's lock, which a conversion does not take, so a conversion that starts placing between that look and the move is not seen; the conversion then never takes a file that a recycle row holds for its original (it records its original as not found instead), so the removed file stays for its retention time.
- No test: the 20-file limit; two sessions racing for the files that stay; a links change racing an identification run; several refusals (a pinned file, an open import or grab, read-only storage) were never seen to fail with their check switched off.
- No test (`by-hand`): a rename stopped part way (the file renamed and a subtitle's new name taken meanwhile); a put back whose folder is gone (only the cleanup's recovery of a folder removed from Axis is tested); a put back stalled on a disk for the whole of the two minutes' margin (no test can stall a disk); a rename or a put back on read-only storage through the pages (the write layer's refusal is tested); two people putting the same file back at once; the TV module switched off; the pages in a browser.

### TheTVDB and a series' numbering

- A series follows one numbering at a time: TMDb's, or TheTVDB's aired order. TheTVDB's other orders are not offered. A new series follows the setting "Seasons and numbering of a new series" (TMDb's by default), its own choice on the Add form, TheTVDB's when it was migrated from Sonarr while Axis had a TheTVDB key, or TheTVDB's when it was added as anime and TMDb's is the default; a series managed where its files are keeps the numbering they were read under whatever the setting says.
- With TheTVDB's order the default and no TheTVDB key that works (none, or one TheTVDB refused), a new series follows TMDb: the Add form and Needs attention say so, and the series' history does not. A request approved meanwhile adds its series under TMDb's numbering.
- A series that is to follow TheTVDB's order and whose order cannot be had when it is added (TheTVDB does not answer within the order's own wait of 30 seconds, TMDb's record is not had in time, TMDb names no TheTVDB series for it, or TheTVDB lists no episode of it) is not added. The Add form's answer offers "Try again" and TMDb's numbering for it; a request's approval says why and adds nothing, and the Requests page offers the same two ways out. Nothing tries again by itself: a person does, usually a minute later, since the order is still fetched after the page answers.
- A series managed where its files are is refused TheTVDB's order on the Add form too (a form drawn before Identify linked the files); it is added with TMDb's numbering and then changed with "Change the episode numbering".
- The default does not decide by the series: TheTVDB's order is taken for every new series while the setting says so, also for one whose seasons TMDb and TheTVDB number alike.
- TheTVDB is a secondary provider. It never makes a title of its own, so a series that TMDb does not know cannot be added through it. It is not searched by name and not used by identification.
- TheTVDB's artwork is never shown, because its terms grant no right to display images.
- That indexers and release names follow TheTVDB's aired order is inferred, not documented.
- When a series changes numbering, episodes are mapped by remembered identity, then by air date and title. An episode that the two providers date one day apart is not matched by its date, and titles in different languages do not match. Such rows are flagged or left unmapped on the confirmation page.
- Files are never renamed after a change of numbering. A file named in one numbering and linked under the other keeps its link until a person places it by its name. Files that Axis imported are left out of "Place all" and are placed one at a time.
- A change of numbering is refused while a grab, an import or a search of the series is open.
- The migration that keeps episodes for each source is one-way. To go back to a build from before it, restore the backup taken before the upgrade.
- TMDb's and TheTVDB's keys may come from the environment, a file it names or the configuration file, and then win over a key stored on the Settings page, which stays stored but unused. A file is read once, at start, as the other secrets' are: a new key takes a restart. TheTVDB's PIN can be set only on the Settings page.
- TheTVDB's token is a JWT valid 30 days whose payload carries the key and the PIN in clear: it is as secret as the key. Axis keeps it in memory only and renews it after 25 days.
- TheTVDB gives some specials an absolute number of the series' sequence, which the regular episodes skip (seen on two long series). Axis never counts a special's number, so a release numbered so matches no episode.
- A continuing series' last air date at TheTVDB can be a day to come (its last episode scheduled), and Axis stores it as TheTVDB gives it.
- A series that follows TheTVDB keeps working without the key, and says why it is not refreshed.

### YouTube

- Not run end to end against YouTube. Unchecked: a real fetch with its progress, the name of a merged file, a video served as one file, whether yt-dlp accepts the distribution's Node.js, whether the download that ffmpeg makes goes through a SOCKS proxy, and whether `/proc` is mounted where Axis runs. The options and the shape of a lookup's answer were checked against yt-dlp 2026.10.26 without a fetch.
- Failure reasons are told apart by matching yt-dlp's error text, so a new yt-dlp release can change them.
- When YouTube changes, yt-dlp breaks. There is no update button: the fix is a new image, or your own copy named in `youtube.ytdlp_path`.
- The image takes the newest yt-dlp at build time unless `YTDLP_VERSION` pins a release, so two builds can differ. The build checks yt-dlp against the checksum list of the same release; the release's signature is not checked.
- yt-dlp runs in the YouTube profile of the helpers' sandbox, never without its file system rules unless `sandbox.mode` is off (see "The helper programs' sandbox"). Plugin folders outside its home are not checked; its home and settings folder are read-only to it.
- CPU, memory, disk and time were not measured, so no memory limit is set on yt-dlp.
- One video at a time: no playlists, channels or following, no quality profile (only a height cap), and a fetch that was killed is not retried.
- A video picked for an episode (`youtube-episode`): its file's name carries "YouTube" in the release group's place, and only under a file format with `{-group}`; the video's id is in the grab's and the link's release name and in the history, not in the file's name. The release parser does not know YouTube as a streaming service, so a profile rule cannot prefer or avoid it. A pick is refused while any import of the series is open, as a grab by force is, and for an episode that has a file. A video in the YouTube library is refused for an episode, not moved into the series. The picked file's link is a grab by force's (`hand_how` "forced"): the episode's row says it came from YouTube, the Duplicates page and the library's link words say "grabbed by force". The empty folder the video was fetched into stays until the next start or the next fetch into that library folder. "Delete this download" on a blocked import of a picked video is refused (its folder is inside the series' library folder); removing the download on the Downloads page removes the folder, also after its import was dismissed (the download and its folder stay until then). A download names one fetch (`<video id>-<job>`), so removing an older failed download never touches a newer fetch of the video. A video that runs further from the episode's runtime than the import allows stops its import for "Import anyway"; the confirmation says so.
- No test (`youtube-episode`): two people picking for one episode at once (the claim's unique index decides), the daemon killed between the claim and the send (the follow-up settles a claim never handed over), a pick on read-only storage through the page, the pages in a browser.
- A video that needs an account (private, members-only, age-restricted) is not fetched. No cookies are used.
- The media server is not told to rescan after a fetch. The folder layout by channel and year was not confirmed in Plex or Jellyfin.
- A pause after YouTube refuses the server is shown only on the YouTube pages, not under "Needs attention": it ends by itself. The outbound binding holding YouTube back, yt-dlp not found and its folders not as Axis keeps them are a notice there (see "Needs attention" above for how up to date it is).
- With a `socks5://` proxy, YouTube's host names are looked up locally. Use `socks5h://` to keep lookups at the proxy.
- Whether fetching a video is allowed by the service's terms and by law where you live is the administrator's to answer.

### Requests

- Four slices of `add-request-portal` are built: requests inside Axis's own pages, the portal API with the requester role (see "The portal API" below), the portal program (see "The request portal" below), and the portal in the image and three deployment examples (see "The request portal in containers" below). A requester has somewhere to log in where an administrator switches the portal on; an ordinary user who asks in Axis's own pages still sees the other pages of Axis (file names, release names, downloads).
- Not reviewed by someone who did not write it. No request has been made in a real browser or against a real indexer, download client or library.
- An approval records the decision first and adds the title after. A daemon that stops in between leaves an approved request with no title; it reads as "could not be added" two minutes later, and an administrator selects "Try again". Nothing retries it by itself.
- A title's state costs up to 8 statements for a page of cards, and one of them lists the accounts whose limit is 0. It runs on the page's worker thread, not on the main loop.
- A placing of an approved title holds one connection of the pool for its lock while the movies or TV module adds the title on others, so several placings at once take one connection each beyond the modules' own.
- A series approval that fails part of the way leaves the series added with the seasons monitored so far (Axis never removes what an approval added); the request reads "could not be added", and "Try again" monitors the rest.
- A request whose title was added and then removed from Axis is closed as "Removed from Axis", and the title can be asked for again. A movie that an administrator stops monitoring and whose file is deleted is not handled: its request stays approved and reads "Approved: Axis is looking for it", and nobody can ask for the movie again until an administrator removes it or monitors it.
- A movie that Axis manages but does not monitor, and that has no file, gives a request that is approved at once ("existing") and reads "Axis is looking for it", while nothing looks.
- A title's adult mark is stored with its record from migration 0084 on, and a person who is not an administrator cannot ask for a marked title. A title stored before that migration, or from something that is not a provider's answer (an import, a list brought over), has no mark ("not known") until a provider's answer about it is stored: a search that finds it, a lookup, the refresh job for titles something refers to. Until then it is treated as marked for everyone who is not an administrator, so after the migration an ordinary user cannot ask for such a title, and a requester does not see it. Only TMDb's answers carry the mark; TheTVDB's records have no such member, so an answer of TheTVDB's says "not adult", and a series whose only records are TheTVDB's can never be marked. The mark is never cleared, so a title its provider marked by mistake stays marked until the row is changed by hand. With "Include adult titles in searches" on, an ordinary user sees marked titles in a search and on their pages, with a Request form that answers "Not found"; so it is for a title whose mark is not known.
- A request joined to another when two records of its title merge still counts against the quota of the person who made it.
- The Request button on a Discover card is drawn by the same code as on a search result's card, but no test opens a Discover page as a user.
- A series on disk that Axis does not manage does not read as available; a movie does.
- "Aired" is by the UTC date, without the TV module's delay after airing.
- A declined request for several seasons stays declined for the seasons that a later request does not list.
- When a request with followers is withdrawn, only the earliest follower is offered it.
- The limits count over a calendar window in the server's local time. The days of 23 and 25 hours are tested for one time zone, and only where the system has its data.
- Changing the four placement defaults is four separate writes of settings, not one.
- The people's switches and limits are on a page of the Requests module, not on the Users page, which links to it.

### The portal API

- The second slice of `add-request-portal`: the requester role, portal tokens, the portal listener and its eleven operations. No program speaks to it but the tests; `axis-portal` is a later slice. It has not been reviewed by someone who did not write it, and nothing says that it may be reached from the internet.
- The portal listener is on the main listener's host (`server.host`) unless `server.portal_listen_host` gives it one of its own; no test starts the real daemon on such an address. It speaks plain HTTP, as the main listener does: the token, the passwords and the proofs cross the network between the portal and the daemon unencrypted unless something in front adds TLS.
- The real daemon is started with a portal listener by one test, which has no portal token: there the gate is seen to answer 401 and 404. Every operation is tested against servers the test program makes itself.
- The portal listener believes no forwarding header: the client's address, for the wrong-token throttle and the token's "last used from", is the connection's own. A portal behind a proxy of its own is seen as that proxy.
- A refusal by the connection limits on the portal listener (too many connections) is plain text, not JSON; a body over 16 KiB is refused in JSON.
- The login throttles, the hourly ceiling, the operation budgets (600 a minute for a token, 240 for a person; a call the person's budget refuses costs the token's nothing), the search budget and the search memory are in memory: a restart of the daemon empties them. Quotas, the portal's daily ceiling and one person's share of it are counted from rows and survive.
- The operation budgets keep at most 4096 keys each. While every key is in use within its minute, a new key (another person, another token) is refused until one is whole again; with at most four active tokens and an administrator making every requester, that takes thousands of accounts active in one minute.
- The portal API's four threads are its own, so its operations never hold the threads the engine's pages use, but they share the database pool with everything else: four operations at once, each holding a connection or two while it runs. That the pool has four threads is not measured by a test.
- The hourly ceiling counts completed failures. Up to nine logins that are being checked or wait when it is reached are still checked.
- The hourly ceiling holds every login without a valid device value: every requester's first login, and every login after a cleared cookie. A stranger who keeps failing 30 times an hour, from any names, keeps all of those to one attempt a minute for as long as they go on, and nothing tells the administrator yet (a notice when the ceiling is reached is task 4.4's). Logins from remembered browsers are not held to it.
- The rows a requester's search stores (`meta_search`, one for each search that asks the provider, at most 30 a minute in all) are pruned by the metadata refresh once they are 30 days old, as the engine's own searches are; nothing prunes them sooner. The titles a search stores are kept, as for the engine's own.
- A login that presents a valid device value is held to the device's and the account's own counts and not to the hourly ceiling. A person who types a wrong password on a remembered browser is therefore not stopped by the ceiling, only by those counts.
- "An administrator logs in during a flood" is true by construction (portal logins use one of the two hashing threads) and the test shows the login succeeding while portal logins are queued; no test measures that it did not wait.
- A person's ten searches a minute count every search; the thirty a minute in all count the searches that ask the provider. A search without a kind asks for both kinds and counts two.
- A search that the provider failed is not kept in memory, so while the provider is down each search asks it again, within the budget.
- `browse` answers the provider's own lists from Discover's snapshot. "Recommended for you" is not offered: it is worked out from what the library holds.
- A title's `seasons` say how many episodes a season has from the title's stored record, and how many aired from the engine's own count; for a series Axis does not manage the aired count is 0.
- A request whose title was removed from Axis reads `failed` with the cause `removed` through the API; a request replaced or joined reads `withdrawn`.
- A token's "last used" is written at most once a minute, by the operations that read the database; a portal that only logs people in and out does not move it.
- A requester's password rule (12 characters, not the username) is checked when an administrator creates the account or sets its password. An account that is made a requester keeps the password it had, so that password is held to the rule only from its next change. A requester given another role gets a new password in the same step, held to that role's rule; that it differs from the old one is checked by one hash, and nothing else compares them.
- A change of an account's role ends every session of the account, an administrator's own included.
- The requester role's three barriers have one test between them for a session written from outside. Each was seen to hold alone by hand, with the others switched off in the source: with the session lookup's rule off the walk of every route still passed; with the check where a request's identity is read off too it still passed (the middleware forgets a requester's session on every path); with all three off it failed. The suite itself runs with all three on, so a later change that breaks one of them alone is not caught by it.
- Five other checks were switched off by hand, each to see its test fail: the adult refusal in the ask, the refusal of a member an operation does not define, the main listener's 404 for the portal API's paths, the role in the portal's login, and the refusal of what a browser sends. The other checks of the slice were not tried that way.
- Not tested: an expired proof (30 days idle, 90 days in all; it shares the engine sessions' code, which is tested); a proof when the account is deleted (it shares the code of a disable); the 64 sessions an account may have; two portal tokens made at the same moment; the gate while the daemon has lost its database lock; a module that is switched off while a portal operation runs.

### The request portal

- The third slice of `add-request-portal`: the program `axis-portal`. A first review by someone who did not write it found no blocker; its findings are fixed or listed here, and the fixes have not been reviewed. The security review's reading of the code found one blocker (one address could spend every login and every returning session) and five more findings; they are fixed (`design.md`, "After the security review's code reading"), and the fixes have not been read by someone who did not write them. The live attack of the review (2026-11-28) found nothing, and the program no longer says in its log that it is not reviewed. The deployment guide says what the review left; it still advises a reverse proxy with HTTPS. Since the fourth slice it is in the image and in three deployment examples ("The request portal in containers" below).
- No page of it has been opened in a real browser. Its pages are tested as text. That a browser accepts the `__Host-` cookies, sends them back, keeps `SameSite` as the tests assume, and lays the pages out as intended is not confirmed.
- Its own tests never run it behind a real reverse proxy or in a container: the test for "nothing writable" runs the real program with every write to every file system denied by Landlock, in a directory it cannot write to. The container and the proxy are the fourth slice's, in `tests/check-container.sh` and `tests/check-examples.sh` ("The request portal in containers" below). It has never been given a certificate of a real certificate authority.
- The portal's own listener speaks plain HTTP. It learns that a visit used HTTPS only from a reverse proxy listed in `AXIS_PORTAL_TRUSTED_PROXIES`, and without one it serves nothing but its stylesheet, its probe and a page that says it needs HTTPS. The override `insecure_browser_http` is for tests.
- libsoup undoes the escapes of a path before the portal sees it, and htmx-glib gives no way to turn that off. So `/title/7%2Frequest` arrives as `/title/7/request`. It is then that route with every check of that route, but a proxy in front must not decide anything by the path as written. A path that libsoup refuses itself (an escaped NUL, a `/../` part) is answered by libsoup with 400 and none of the portal's headers.
- The limits libsoup does not allow are the engine's own: a connection is seen only once it is accepted, the time a handler takes is not limited, and a client that reads slowly holds its connection. The proxy in front must cover them.
- A session cookie is the proof and a seal of it under a key derived from the portal's token, so a made-up cookie costs the daemon nothing. A new token for the portal logs everyone out of it. A sealed cookie the daemon no longer knows (one that was logged out, say) still costs one call: 20 of them from one address (an IPv6 address by its /64) are let through, then the delays of the login throttle. Sessions the daemon has not confirmed in the last 15 minutes share 60 calls a minute from every address together, which logins do not spend: a requester with cookies of ended sessions, at many addresses, can spend them, and delay everyone's first page after 15 minutes away, or after a restart of the portal, for as long as they keep at it; a stranger, who cannot seal a cookie, cannot.
- Logins without a remembered browser's device cookie share 120 calls a minute from every address together, and one address has 10 of them, whatever the daemon answers. So strangers at 12 addresses or more (any number of IPv6 /64s, a /48 holds 65,536) can still spend them, and a browser that never logged in, or that cleared its cookies, cannot log in for as long as they keep at it. Remembered browsers, and sessions, are not held to it: a login with a device cookie that this portal sealed for the username typed spends 60 calls a minute of its own, 5 for one username, and is held to no count of its address. Twelve requesters together can spend those 60. A device cookie set by a portal before the security review is not sealed, and counts for nothing: the browser is remembered again from its next login.
- While a throttle's table of 10,000 addresses is full, every address that is not in it shares one count, and a stranger can keep that count in its delay: a login without a remembered browser's cookie from a new address is refused for as long. Filling the login table takes 10,000 logins that the daemon answers, at most 120 a minute (84 minutes of the logins' whole budget, which is itself the limit above); a form that is no login is answered 400 and counted nowhere. Remembered browsers are not held to it.
- Each session has 240 calls a minute to the daemon (a poster the portal holds for a person the daemon knew within 30 seconds is none), and after the daemon refuses its person by their budget the session asks nothing for the time the daemon said. A person with two busy sessions shares the daemon's 240 between them, and the second is held off for a moment. The login form's token is good for 30 minutes after the form is given, from any address.
- What `whoami` said is kept for 30 seconds for the header of a page. A poster the portal already holds is served from memory to a person the daemon knew within those 30 seconds, without asking the daemon again; every page and every post asks the daemon. A poster is kept for ten minutes, so the poster of a title that was hidden in that time (marked as adult, or its kind switched off) can still be served for as long.
- Up to 64 calls to the daemon run at once, as many as the pages that may wait for one, and a poster's answer may be 4 MiB: 256 MiB in the worst case, for a logged-in person who asks for 64 large posters at the same moment. The memory limit of the container (a later slice) is what bounds it.
- Of every kind of refusal, of failed logins and of every kind of failure of the daemon, ten lines are written in a minute and the rest are counted in one line when the minute ends or the portal stops. The portal's own lines are flushed by a timer; the lines of its client of the daemon are counted until its next line of the same or another kind, or until it stops. A line holds a client address at most, and what a browser sent only as a host cut to 100 characters of a fixed alphabet.
- Kubernetes' service links are recognised for a Service called `axis-portal` only. Another Service whose name begins with `axis-portal` (an `axis-portal-api` for the daemon's listener, say) stops the portal, with a message that says to rename it or to set `enableServiceLinks: false`.
- A token given inline in the key file (`token = ...`) stays in GLib's key file reader, which is freed without being wiped. `token_file` is the way the documents give. A token in `AXIS_PORTAL_TOKEN` is overwritten where the process's environment holds it and taken out once read.
- Not reached by a test: the 64 calls to the daemon at once (and the slot of a call given back before its answer is handled); the limits' own 429 and 503 with the portal's headers (their 413 is tested); the request handler under the fuzzer, which reaches only the readers it calls.
- The portal's throttles, its limits for a session, the sessions the daemon confirmed and the key of its pre-login forms are in memory. A restart empties the counts, and a login form that was open must be loaded again. Nobody is logged out.
- The probe is answered to a loopback peer, with a loopback `Host`, that sends no forwarding header of any kind. No test connects from an address that is not loopback: a request that a proxy on the same machine forwards stands in for one. `--healthcheck` needs the listener on a loopback address or on all addresses.
- A request made through the portal is tested end to end once, against the real daemon, for a movie the test wrote into the database. There is no details provider there, so a search that finds something, a browse list with titles and a poster the daemon holds are tested against the stand-in daemon only. A series is asked for against the stand-in only.
- After a request or a withdrawal the answer is the page itself, not a redirect. A reload of that page posts again; the daemon answers that the request exists, or that it does not wait any more.
- Three checks were switched off by hand, each to see its test fail: the CSRF token of a post, the cross-site check, and the escaping of `<`. The other checks were not tried that way.
- Not tested: a `Host` header of a browser's choosing on a page (the probe's is); `log_format = json`; a `ca_file`; an `https` address of the daemon, and a certificate that is refused; a token the daemon does not know, from start to page; the poster cache at its 32 MiB; the 64 pages that may wait at once; trusted proxies given as host names; IPv6 for the portal's own listener. A full table of the portal's throttle of session cookies the daemon did not know is not tested in the portal itself (the shared count is tested on the throttle alone, and the login table full in the portal).

### The request portal in containers

- The fourth slice of `add-request-portal`: the portal in the image and in the Traefik, Kubernetes and Quadlet examples, its hardening, the address rule and the notice for its ceilings. It was reviewed twice by someone who did not write it, by reading; the findings of both were worked through (`design.md`, "After the review of P4" and, within it, "After the second review"), and the second pass has not been reviewed. The portal, the portal API and the requester role have since had their security review (see "The request portal" above), and every place that tells how to run the portal points to the deployment guide's account of it (`tests/tools/check-portal-review.py`, in `make check`).
- There is no smaller image for the portal. Its container holds everything the image holds: ffmpeg, Python, Node.js and yt-dlp, which the portal never runs and which someone who took the container over could. The image's own environment (the daemon's listen address and port, its data directory) is in the portal's environment too; none of it is a secret.
- Run by the author by hand, with rootless Podman 5.8 and podman-compose 1.6, an image built from the slice under a name of its own: the `traefik` and `quadlet` parts of `tests/check-examples.sh`, each alone (67 and 42 checks passed), and the portal's part of `tests/check-container.sh`, read out of the script and run against a daemon started by hand (28 checks passed). After the review the two parts of `tests/check-examples.sh` were run again the same way (78 and 50 checks passed). After the second review: the `traefik` part four times in a row (85 checks passed each time) and the `quadlet` part once (52), with an image of the final code, and the last two parts of `tests/check-container.sh`, read out of the script by its section marks and run with its own preamble (49 checks passed), which covers what the first review added there. The two gates as a whole (`make check-container`, `make check-examples`) were not run.
- A container reaches the addresses of the host's other Podman networks unless its own networks are internal: before the portal's networks were made internal, PostgreSQL's port and the daemon's main listener were open to the portal's container by address, though no name resolved. The portal's networks are internal in the Compose and Quadlet examples, and the checks try by address. The other services of the examples are as they were: Traefik's container, on an ordinary network, can still reach PostgreSQL's address on the network `private` of the same host under Podman. That is older than this slice and is not changed by it.
- Not run: Docker, for any example. That Docker keeps a container from the addresses of bridge networks it is not on, and that `internal` does there what it was seen to do under Podman, is believed and not confirmed. A certificate of a real certificate authority: the checks use Traefik's own default certificate, and the client does not verify it.
- An internal network gives the portal no way out at all: no time server, no name server but the runtime's own, no route to a daemon on another host. A portal that must reach its daemon across hosts needs another layout (an `https` address through a proxy), which no example has and nobody ran.
- The Kubernetes manifests with the portal were applied once, by hand, to a kind cluster of one node (Kubernetes 1.36.1, Calico 3.33.1 in iptables mode, kube-proxy in iptables mode, Traefik 3.6 in `kube-system`, rootless Podman; 2026-11-28), and the NetworkPolicies were exercised by test pods: what they allow answered, and what they forbid was dropped, the portal's ways to the daemon's main port, PostgreSQL, the ingress controller, the node and the internet among them. Not run: more than one node, Cilium, another ingress controller or kube-proxy mode, a dual-stack cluster, a node-local DNS cache, a load balancer in front of the controller, the worker. A network plugin that does not enforce NetworkPolicy leaves the portal able to reach the daemon's main port, the database's and the node (shown with the policies deleted).
- On Kubernetes the portal's pool lies outside kube-proxy's cluster CIDR, so kube-proxy rewrites the source of every connection from the portal's pods to a Service's cluster address to the node's address. The daemon's two Services are headless for that reason (through a cluster address the daemon saw the node and answered the portal 403). Through the ingress controller's own Service the rewrite stays: a login from a pod in the portal's range reached Axis as from the node and opened a session. Only the policy, which keeps the portal's pod from the controller, stands on that path; without enforcement nothing does.
- The Quadlet example cannot keep the portal's container from the daemon's main port: the main listener is on every address there. The portal's container can open the login page, the static files and the probes of Axis. A requester cannot log in there, and a login from the portal's address (`AXIS_PORTAL_PEERS`) is refused: that rule is the only thing between the portal's container and the login there. Binding the main listener to the daemon's address on its first network was tried after the review: with rootless Podman the published main port then answered "connection reset" in two runs of two, because a published port's traffic is delivered to one of the container's addresses and the daemon has two. Whether a system-wide install, or Docker, can close the port that way was not tried. The Quadlet example has no reverse proxy: the check plays the proxy for one request, and no proxy was run in front of it. With rootless Podman a request through the portal's published port arrives from the portal's own address, which the example lists as its trusted proxy; every program on that machine can therefore claim to be the proxy. What address a system-wide (rootful) install sees was not tried.
- Under Podman, a read-only Compose container gets Podman's own tmpfs on `/tmp`, `/run` and `/var/tmp`, and Compose has no key to refuse them. The portal in the Traefik example therefore has a writable `/tmp` under Podman, which it does not use. `tests/check-container.sh` and the Quadlet unit run it with none.
- The address rule is as good as the list an administrator writes (`server.portal_peers`). Nothing checks that the addresses in it are the portal's: a list that leaves out an address the portal has (a second network, the other address family) lets a login from that address be checked as anyone's, and a list wider than the portal refuses whoever else is in it, administrators included. Where the portal and an administrator reach the daemon from one address (a gateway, or both on the daemon's machine without containers), the address can be the portal's or the administrator's and not both: the administrator must log in from elsewhere. The overlap with `trusted_proxies` is warned of; no other mistake in the list is. A proxy listed by name is compared for the overlap only once its name has resolved, so the warning at start misses it and the notice has it.
- The login's rule reads every address in `X-Forwarded-For`, from any sender. Whoever can send a request to the login can therefore have their own login refused by naming a listed address, and nobody else's. An administrator behind a chain of proxies one of which shares an address with the portal (a gateway that both come through and that adds itself to the header) is refused, as an administrator at a listed address is. An entry that is no address (a host name, an address with a port, `unknown`) says nothing to the rule; a proxy that writes its client in such a form hides it from the rule, and no proxy the examples use does. The `Forwarded` header (RFC 7239) is not read at all, by the rule or by the daemon.
- While `portal_peers` is not empty, nobody logs in to Axis from or by way of an IPv6 link-local address, an administrator on the daemon's own link included: they must use another address. That the daemon refuses such a login was shown by tests, on the function and with a zoned entry in a forwarding header over an IPv4 connection. In a container it was not shown: with IPv6 off in the portal no such connection can be made, and with it left on (one run) Traefik's own rule answered first.
- While a host name in `trusted_proxies` stands for no address, and `portal_peers` is not empty, no login that carries `X-Forwarded-For` from an untrusted address is taken: after a start for as long as the first lookup takes, and for as long as a name fails past its grace (30 seconds). An administrator whose only way to Axis is that proxy cannot log in until the name resolves; the log says why, and a login without the header (directly to the daemon) is taken. "Could be the proxy" is every untrusted address, since the daemon cannot know the address a name will have.
- Through a reverse proxy that the portal's container can reach and that also routes to Axis, a login is judged by the addresses in the header the proxy sends. The Traefik example closes that path at Traefik and lists that address; another layout must do both by hand, and nothing checks it. Traefik's router that refuses the portal is among Traefik's own labels; someone who moves it back to the portal's service makes it depend on the portal's health again, and nothing checks that either.
- IPv6 is switched off in the portal's container in the Traefik and Quadlet examples and in `tests/check-container.sh`, by two sysctls. In the Kubernetes example they are commented out, because Kubernetes counts them as unsafe sysctls: a pod that asks for them starts only if the kubelet allows them and its namespace is at the `privileged` Pod Security level (tried on kind: the pod then had no IPv6 address). Without them the daemon's link-local rule is what stands for logins, and the portal's pod reaches what listens on its node over IPv6 link-local, where no policy applies (the kubelet, kube-proxy's health port and the API server answered it on kind with Calico, whose IPv6 support was off). That an unprivileged container cannot switch IPv6 on again rests on the kernel (it needs CAP_NET_ADMIN, and `/proc/sys` is read-only in the container) and was not tried. Traefik's own container keeps IPv6, and its addresses on the portal's network are still there for the portal to aim at; nothing in the portal's container can send to them.
- The portal's addresses in Kubernetes need a range of the portal's own from the network plugin, outside the trusted proxies' range (as shipped: `10.44.250.0/28` and `10.42.0.0/16`). A pool outside the cluster's pod network is what Calico's and Cilium's documentation describe, as remembered. Calico's annotation `ipv4pools` was tried (Calico 3.33.1), with a pool that needs `blockSize: 28` (the default block is refused for a /28) and `assignmentMode: Manual` (with the default, ordinary pods were given addresses in the range once the node's first block was full); Calico's `ipAddrs` and Cilium's annotation are from the documentation and were not tried. On a dual-stack cluster the annotations give an IPv4 pool only: the portal's IPv6 addresses are then whatever the plugin picks, and the list cannot hold them. On a cluster whose plugin can give neither a pool nor a fixed address, the example does not fit: the pod's address changes when the pod is replaced, and until the setting follows it the portal serves nobody.
- With rootless Podman, a request through a published port arrives in the container from one of the container's own addresses and to that same address, and for a container on two networks Podman picks it at each start of the container (measured with a container of the check's own: the internal network's address in two starts of five; a listener bound to one address had its connections reset in three starts of five; with the second network connected after the start, the first network's address six times of six, which a Compose file cannot say and a restart undoes). In the Traefik example with the portal, when it is Traefik's address on the portal's network, the portal is told of a visitor who is its own proxy and answers 503 to everyone who comes through the published port, until Traefik is started again. No configuration of the example was found that makes it stable, and none is believed to exist short of a published port that can be tied to one network. The check reaches the portal from a container instead and passes in both states (four runs in a row: 503 in three, 200 in one). The Traefik example with the portal is not to be run for other people under rootless Podman with published ports, and its README says so without a condition; Docker and rootful Podman, where the client's address is believed to arrive as it is, were not run.
- The `traefik` part failed twice by hand where the administrator makes a portal token, in the second after the daemon was started again: Traefik's own 404 for a host name it had routed a moment before. Traefik's debug log of a later run shows its provider making configurations without the router of Axis around the restart (the old container gone, the new one "unhealthy or starting") and one with it after the first health check, within two seconds, and Traefik applies the newest at most once in two seconds. The check now waits for the daemon's line about its proxy's name and for six answers on end. The failing runs themselves had no debug log: the mechanism is shown, and that it was the cause of those two runs is inferred from their timing. A real deployment sees the same: for up to two seconds after the container of Axis is recreated, Traefik may answer 404.
- The refusal of a login from the portal's addresses is written to the log once, then at most once a minute: between two lines the log has the number of refusals and not their addresses. The page "Request portal" shows when the last one was and how many since the daemon started; both are in memory and empty after a restart.
- The record of reached ceilings is in memory: the notice and the counts on the page "Request portal" are empty after a restart. A day that ends at exactly `requests.portal_per_day` with nobody refused is not "reached". A sustained flow of failed logins that keeps the hour full is recorded once an hour.
- A process that is not dumpable cannot be attached to by a debugger of its own user, and leaves no core file: a crash of the portal in production leaves its log and nothing else.
- Not tested: the portal's refusal to start when no-new-privileges or "not dumpable" cannot be set (no kernel the tests run on refuses them); the address rule over a real IPv6 connection to the daemon (the forms are tested on the list and on the rule's function, and an IPv4-mapped client and a zoned link-local one through a forwarding header; every connection of the tests is IPv4); a daemon whose main listener is on `::`, reached by the portal over a link-local IPv6 address (refused by the rule above, by its tests only); the notice after 24 hours have passed (the count's window is tested by the page only through the clock of the accounts, not of the requests layer).
- From `design.md`, "Where it is hard", still so after this slice: a held portal can impersonate every requester who uses it while it is held; the daemon's throttles and budgets are in memory; the client address a portal reports cannot be checked; libsoup sees a connection only after it is accepted and does not time a slow reader, which the proxy in front must cover.

### User guide

- The images are of a demo instance (`tests/tools/axis-demo.c`), at a computer's width only (1280 pixels), in the default theme. Some of what they show is written into the demo's database rather than made by Axis's own work: the disks' sizes, the worker `desk` and its encoders, and the trial whose ten checks passed. The stand-in download clients carry the real kinds' names. The pages render those rows as they would real ones.
- Nothing checks that the images are current: a page that changes keeps its old image until `make guide-images` is run again. The demo's namespace (its disks at `/media`) needs unprivileged user namespaces; without them the images would show scratch paths.
- No image on pages 14 to 18 and 20 to 23: the demo has no stand-in for YouTube, Radarr and Sonarr, the media servers, a VPN interface or the request portal, and no Database page. The README's screenshots of the Movies and TV lists are not placed.
- The pages for Plex and Jellyfin, a VPN interface and troubleshooting by symptom are written from the code. Each says in its Verified note what has run against the real service; Plex and the VPN have not.
- In the database runbook, the sections on backup, checksums and restore are tested by `make check-examples`. The sections on finding out what is wrong and on repair mark each step that was not run.

### Wording of the interface

- The interface's labels were renamed in one pass so that each says what it holds. The source was not swept afterwards for the old string of every rename, so a few may be missing. Known: the Files page's folder list still labels its row view "Overview" where the Movies and TV lists say "List", and the Space savings measurement status shows a profile's short name and a raw job state.
- The renamed pages were not checked in a browser, and the longer labels were not checked against the table column widths at phone width.
- Specifications use "volume", "root" and "revision" as concept words where the interface says "disk", "library folder" and "version".

### Plugins

- Two rounds of automated review (five reviewers, then three for the owner) read the change; what they found is fixed but for what the change's design.md lists as left. No person has reviewed it, and nobody but their author has reviewed the fixes. Plugins run code of other people inside the daemon.
- A crash below a function of a library that a plugin called, or of the host's table, ends the daemon, which is then started again without the plugin (a crash in the host's code is recorded as the daemon's).
- A plugin is not confined. It has the daemon's media, database, keys and network. Damage that it does to memory may be noticed by nothing. What it starts is: a script, a compile and a trial load run in the helper programs' sandbox, unless an administrator sets scripts unconfined.
- The fault guard runs only where the unwinder takes no lock (glibc 2.35 or later, `_dl_find_object()`), on x86-64. On aarch64 it refuses to be set up until its walk is fixed and the plugin tests have run on an arm64 machine. Where it cannot be set up, `axisd` starts as with `--no-plugins` and says why.
- Process-wide state that a call changes (the locale, the environment, the working directory, the umask, limits) is not put back; signal handlers of SIGTERM, SIGINT, SIGHUP, SIGPIPE, SIGCHLD and the fault signals are.
- A thread that a hung call holds is never given back: twelve a plugin, 32 in all, until a restart.
- What a call that crashed had allocated, and a lock of the plugin's own that it held, are lost until a restart.
- A fault on a thread that a plugin started itself ends the daemon.
- `replace.before` of an import is asked for while the volume guard is held: a slow plugin delays other writes to that volume by up to its deadline.
- Things a person does by hand (rename, restore, removing a duplicate) are not asked about.
- A plugin's indexer is not given the address and the key of its page, its details provider has no images, and its kinds are taken at start only.
- An event of a failed login is kept in memory until it is written, and can be lost when the daemon is killed.
- Page blocks are on the dashboard and on a plugin's own page, and on no title's page.
- The guard was run on x86-64 with glibc 2.41 and 2.42 only. Where glibc's `__abort_msg` is missing, every abort ends the daemon.
- A plugin's search request is refused for a title that is not due for a search, and is a scheduled search otherwise: it ends no hold. It has no test of its own.
- Kubernetes: links inside the plugin folder and the pod's group are taken (a ConfigMap with `fsGroup`), tried in the tests and not in a cluster.
