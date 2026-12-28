# Keep what Axis is built on current

This page lists everything that Axis is built on or names, says how each
thing is kept current, and shows what a maintainer does about it. Read it
when you review a pull request from Renovate, when you plan a release, or
when you add a dependency.

Axis has few dependencies on purpose: C, the libraries that Debian ships,
three Git submodules, and the programs in its image. Nothing is downloaded
from a package registry when Axis is built. Even so, each of these things
gets older every week, and something old is harder to move than something
that moved a little at a time.

## How it works

[Renovate](https://docs.renovatebot.com/) reads the repository once a week
and compares what the files name with what exists. For each thing that is
behind, it opens a pull request that changes the one line. The pull request
runs the same checks as any other, and a person merges it. Renovate merges
nothing.

Renovate also keeps one issue, the dependency dashboard, titled
"Dependencies: what is behind, and what waits for a decision". The issue
lists every update that is open, every update that waits for its day, and
every new major version, which waits there until a person selects its
checkbox. That issue is the place to look when you plan work.

The rules are in `renovate.json` at the top of the repository. Each rule
has a description that says why it is there.

## What is watched, and how it moves

| What | Where it is named | How it moves |
| --- | --- | --- |
| The Debian image that Axis is built on and runs on | `deploy/Containerfile` and `tests/convert/Containerfile.check`, by release name and digest | Renovate proposes the newer build of the same Debian release on the first day of each month, both files in one pull request. |
| GitHub Actions | `.github/workflows/`, each by commit | Renovate proposes a newer release once it is a week old, all actions in one pull request. |
| The runner images of the checks | `runs-on` in `.github/workflows/` | Renovate proposes a newer runner image. A newer release of the runner's system is a major version, and waits on the dashboard. |
| `deps/htmx-glib` and `deps/crispy` | `.gitmodules`, each at a commit | Renovate proposes their newer commits weekly, both in one pull request. |
| The images of other programs in the examples and the guide (PostgreSQL, Traefik, Synapse, Tuwunel) | `deploy/examples/` and the compose examples in the pages under `docs/` | Renovate proposes newer minor and patch versions in one pull request. A new major version waits on the dashboard. When a guide page's image moves, read the page's steps against the new version before you merge. |

## What Renovate does not move

These things have no line that a tool can change safely. A maintainer
looks at them at each release of Axis, and at least twice a year.

| What | Why a person moves it | What to do |
| --- | --- | --- |
| The Debian release (13 now) | The image tag names the release, so that the next Debian release does not arrive as a routine change. A new release brings new major versions of GLib, libsoup, PostgreSQL's client library and ffmpeg at once. | When Debian makes a new stable release, open a change that names it in both container files, run every gate, run the conversion checks against the new ffmpeg, and release it in a minor version of Axis with a line in the release notes. The [Debian releases page](https://www.debian.org/releases/) says how long the present release gets security updates. |
| The packages from Debian (GLib, libsoup, json-glib, libpq, libsodium, zlib, ffmpeg and the others) | They are installed from Debian's repository when an image is built, at the versions of that day. | Nothing for the nightly image, which is built again every night. A released image keeps the packages of the day it was built: see [Released images](#released-images). |
| `deps/libmobi` | It is one release, checked file by file (`deps/libmobi.pin`) and patched (`deps/patches/`). | When libmobi makes a release, read its changes, move the submodule, make the pin again, and apply the patches again or drop the ones that the release holds. |
| yt-dlp | The image takes the newest release each time it is built, because a pinned one stops working within weeks. | Nothing. The build prints the version it took. |
| The PostgreSQL major version that the examples name (17) | A major version is a planned change for everyone who runs Axis: their data needs an upgrade. | Renovate lists the newer major version on the dashboard. Select it there only together with a guide page on how to move the data, and test the migrations and the schema check against it first. The [PostgreSQL versioning page](https://www.postgresql.org/support/versioning/) gives the last day of each version. |
| The version of the C language and of the compiler | The compiler is Debian's. | It moves with the Debian release. |

## Review a pull request from Renovate

1. Read what changed. Renovate links the release notes or the commits.
1. For a GitHub Action, check that the new commit is the one that the
   action's release names. Renovate writes the version beside the commit.
1. For the Debian image, check that the checks named "check the image" and
   "make check-container" passed: they build the image from the new base.
1. For a submodule, read its commits. A change to `deps/htmx-glib` can
   change every page of Axis.
1. Merge when every check has passed. Do not merge past a failed check: fix
   what the update broke in the same pull request, or close it and write on
   the dashboard why.

A pull request from Renovate changes no behavior of Axis by itself, so it
needs no spec delta under `openspec/changes/`. If the update forces a change
to Axis's code, that change needs what any change needs.

## Released images

A released image, such as `1.1.0`, is built once. Its Debian packages are
those of that day, and it does not get Debian's later security updates. The
nightly image does, because it is built again every night.

Until released images are built again on a schedule, the way to get current
packages is a new release of Axis. Plan a patch release at least every two
months, even when Axis itself has changed little, and say in its notes that
it brings the newer base.

## Add a dependency

Axis keeps its dependencies few. Before you add one, ask in an issue
whether the project wants it. If you do add one:

- Name it by an exact version or commit, never by a moving name such as
  `latest` or a branch.
- Check that Renovate sees it: after the next weekly run, it appears on the
  dashboard under "Detected dependencies". If it does not, add a rule to
  `renovate.json`, or add a row to "What Renovate does not move" on this
  page.
- Add a row to one of the two tables on this page.

## Set up Renovate for a copy of the repository

The owner of the repository installs the
[Renovate app](https://github.com/apps/renovate) for the repository, once.
The app reads `renovate.json` and opens the dashboard issue within an hour.
If the file has a mistake, Renovate opens an issue that names it and does
nothing else.

The app needs write access to the repository to open its pull requests.
The checks protect the main branch from them as from any other pull
request: nothing from Renovate reaches the main branch without a person.
