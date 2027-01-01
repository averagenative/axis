<!-- SPDX-License-Identifier: AGPL-3.0-or-later -->

# Running Axis in containers

Containers are the primary way to run Axis (`axisd`), its PostgreSQL
database and its workers (`axis-worker`). Pick the example that matches how
you run containers, copy its directory, and change the lines marked `EDIT`.

| Example | For | Files |
| --- | --- | --- |
| [Run commands](examples/run/README.md) | `docker run` / `podman run`, no Compose | commands in the README |
| [Compose, minimal](examples/compose/README.md) | Axis and PostgreSQL (and a worker), media read-only | `compose.yaml` |
| [Compose, full stack](examples/compose-full/README.md) | Axis, PostgreSQL, Prowlarr, SABnzbd and Deluge on one data mount, so imports are renames, not copies | `compose.yaml` |
| [Traefik](examples/traefik/README.md) | TLS and a host name in front of Axis, Compose or Kubernetes; optionally the request portal | `compose.yaml`, `ingressroute.yaml`, `compose.portal.yaml` |
| [Kubernetes](examples/kubernetes/README.md) | Deployment, claims, Service, Ingress, workers with optional GPU, NetworkPolicy; optionally the request portal | `kustomization.yaml` and nine manifests |
| [Podman Quadlet](examples/quadlet/README.md) | Containers as systemd services; optionally the request portal | five unit files, and two for the portal |
| [A worker on another machine](examples/remote-worker/README.md) | Axis on a server, the conversions on another machine (an NVIDIA GPU, an Intel or AMD GPU, or the CPU only): the worker over https, the disks through NFS, sshfs or SMB | `run`, `axis-worker.container`, `compose.yaml` |

Every example keeps the same rules: Axis never runs as root, its root
filesystem is read-only, it has no Linux capabilities, secrets come from
files, and the database is reachable from Axis only.

The rest of this page is what the examples share.

## The image

`ghcr.io/averagenative/axis` holds `axisd` (the entry point),
`axis-worker`, `axis-portal`, `ffmpeg` and `ffprobe` on Debian stable, for
`linux/amd64` and `linux/arm64`. `axis-portal` is in images from
0.1.0-rc3 on; see [The request portal](#the-request-portal).

### Published images

Images are built and pushed by the GitHub Actions workflow
`.github/workflows/images.yml`, when a version tag is pushed and once a
night. A release
candidate (a tag with a suffix, such as `v1.1.0-rc1`) and a final release
(such as `v1.1.0`) get different tags:

| Tag | Published by | Moves? | Use it when |
| --- | --- | --- | --- |
| `1.1.0-rc1` | a release candidate | never | you want exactly this release candidate |
| `rc` | a release candidate | to each new release candidate | you want to try what the next release will be |
| `1.1.0` | a final release | never | you want exactly this build (recommended for a server) |
| `1.1` | a final release | to each new `1.1.x` | you want fixes without changes in behaviour |
| `latest` | a final release | to every final release | trying things out |
| `nightly` | the nightly build of the main branch | every night that main has a new commit | trying a change before it is released; never for a server you rely on |

A release candidate never moves `1.1` or `latest`. A workflow run that
someone starts by hand at a commit without a version tag publishes
`sha-<commit>` only.

The first published image is from the tag `v0.1.0-rc2` (`v0.1.0-rc1` has no
image: its build failed). The first final release is `1.0.0`: it exists
under that name. The newest is `1.1.0`: it is also `1.1` and `latest`, and
the examples name it.
The release candidates of `1.0.0` were numbered `0.1.0-rc1` to `0.1.0-rc7`, and the tag
`rc` stays at the last of them until a later version has a candidate.
Before a tag's run finishes, or to run your own build, build the
image where you run it, or for both architectures on machines of your own
([below](#building-the-images-yourself)).

Each image's labels name the commit it was built from
(`org.opencontainers.image.revision`), its version and its source; `axisd
--version` in the image prints the version and commit too, and for a release
candidate the version includes the suffix (`axisd 1.1.0-rc1`). Images are
signed with cosign, keyless, by the workflow's identity:

```sh
cosign verify ghcr.io/averagenative/axis:1.1.0 \
    --certificate-identity-regexp '^https://github.com/averagenative/axis/' \
    --certificate-oidc-issuer https://token.actions.githubusercontent.com
```

### Building the images yourself

You need Podman or Docker, `git`, GNU Make and the `deps/htmx-glib`
submodule (`git submodule update --init`). You don't need a compiler or the
C development packages on the host: the image is compiled inside a
container. Everything below runs on your own machines; none of it needs CI.

**This machine's architecture.** From the repository root:

```sh
make container
```

This builds `deploy/Containerfile` and tags the result
`localhost/axis:<version>` and `localhost/axis:latest`. Point an example at it
with `AXIS_IMAGE=localhost/axis:latest` (Compose) or by changing its `image`
line. To build a release candidate, add its suffix: `make container
VERSION_SUFFIX=-rc1` builds `localhost/axis:<version>-rc1`, and the programs
in it report that version.

The footer of every page in the web interface has a **Source** link, and the
image has an `org.opencontainers.image.source` label. Both name the address
in `SOURCE_URL` (`config.mk`), which is this repository by default. If you
change Axis and let other people use your build over a network, the licence
(AGPL, section 13) asks you to offer them your changed source: publish it,
and build with its address, for example
`make container SOURCE_URL=https://git.example.org/you/axis`.

**arm64, on an arm64 machine.** Give the SSH destination of an arm64 Linux
machine (a `Host` in `~/.ssh/config`, or `user@host`), such as a Raspberry Pi
with a 64-bit system, where `ssh` works without a password prompt and your
user runs `docker` or `podman` without `sudo`:

```sh
make container-arm64 ARM_BUILDER=mypi
```

`deploy/images.sh` writes the build context `make container` uses (this
directory less `.containerignore`, the submodule included; the runtime
itself applies the ignore file) as a tar, sends it and the Containerfile to
`~/axis-build` on the builder, and builds there natively: the build stage
compiles and runs the unit tests on arm64. It then copies the image back
(`save` there, `load` here) as `localhost/axis:<version>-arm64`, and removes
`~/axis-build` and the image from the builder (`ARM_BUILDER_KEEP=1` leaves
the image there, to run it on that machine). The builder's own build cache
keeps the base image and the package layers, so a second build of the same
sources is quick; `docker builder prune` there clears it. Nothing is
installed or configured on the builder. On a Raspberry Pi with 4 cores and
8 GB, a first full build took 18 minutes (nearly all of it compiling, one
file at a time; the unit tests took under half a minute), and copying the
552 MB image back under a minute. `ARM_BUILDER_DIR`
and `ARM_BUILDER_IMAGE` change the work directory and the image's name
there. Without an arm64 machine, `ARM_EMULATE=1` builds it here under QEMU
instead, when qemu-user-static is registered for aarch64: expect it to take
many times longer, since the whole compile and test stage is emulated (this
way has not been run to the end).

**Both, as one multi-architecture image.** On an amd64 machine with Podman:

```sh
make container-multiarch ARM_BUILDER=mypi
```

builds `localhost/axis:<version>-amd64` here and the arm64 image as above,
and joins them in the manifest list `localhost/axis-multiarch:<version>`.
Nothing is pushed unless you ask:

```sh
podman login ghcr.io
make container-multiarch ARM_BUILDER=mypi PUSH=1 REGISTRY=ghcr.io/you/axis
```

The login is yours, done beforehand; nothing in the repository holds a
secret. A push needs a committed working tree, and uses the workflow's tag
policy: at a commit tagged `vX.Y.Z` (which must be `config.mk`'s version)
`X.Y.Z`, `X.Y` and `latest`; at a commit tagged as a release candidate, such
as `v1.1.0-rc1` (build it with `VERSION_SUFFIX=-rc1`), `1.1.0-rc1` and `rc`;
at any other commit `sha-<commit>` only (`bash deploy/images.sh tags` prints
them). Images pushed this way are not signed; the workflow's are.

**The GitHub workflow, if you want it.** `.github/workflows/images.yml`
builds both architectures with Buildx, pushes them to ghcr.io and signs them
with cosign. It runs only when a version tag is pushed or when someone starts
it by hand from the Actions tab, never on a branch push or a pull request.
On a public repository GitHub's runners cost nothing; on a private one each
run uses the account's included Actions minutes, and is billed beyond them.
Each architecture is built and tested in a job of its own, on a runner of
that architecture, so nothing is emulated. The two do not wait for each
other: when one fails, the image is published with the other alone and the
run is marked failed, and **Re-run failed jobs** on that run adds the missing
one. Started by hand, the workflow can build one architecture only.

Without `make`:

```sh
podman build -f deploy/Containerfile --build-arg GIT_SHA=$(git rev-parse --short HEAD) \
    -t localhost/axis:latest .
```

The build has two stages. The first installs a compiler and the `-dev`
packages, builds the hardened release (`make release`), runs the unit tests
that need no database, and installs into a staging directory. The second
installs only run-time libraries, `ffmpeg`, GIO's TLS backend
(`glib-networking`) and the system trust store (`ca-certificates`), and
copies the binaries in: no compiler and no `-dev` package. It also holds
`yt-dlp`, the program the YouTube downloader runs, with `python3` and
`nodejs` from Debian for it. A stage of its own fetches the newest yt-dlp
release when the image is built, over https from yt-dlp's release location on
GitHub, checks the file against the checksum list published with it, and
records its version in `/usr/share/axis/yt-dlp.version`; the build prints the
version. So a build needs that location as well as the base image and
Debian's archive, and two builds of one commit can hold two yt-dlp versions.
A builder keeps a layer for as long as its command and arguments stay the
same, so `make container`, `deploy/images.sh` and the workflow pass today's
date (UTC) as `--build-arg YTDLP_REFRESH=<date>`: the stage runs again on a
new day, and uses its cached layer within one day. A build by hand without
that argument can reuse an old layer; pass it, or `--no-cache`. The two
architectures of one release can differ by a yt-dlp release when they are
built on different days, or on one day that yt-dlp publishes a release (the
arm64 image on the Raspberry Pi and the amd64 image here are two builds). To
build with one release everywhere, pin it: `make container
YTDLP_VERSION=<tag>` or `make container-multiarch YTDLP_VERSION=<tag>` (a
tag is a date, as yt-dlp names its releases, such as `2025.01.15`), or
`--build-arg YTDLP_VERSION=<tag>` by hand; the workflow has no such input and
always takes the newest. `podman run --rm --entrypoint cat <image>
/usr/share/axis/yt-dlp.version` prints what an image holds. Axis never
updates yt-dlp by itself: a newer one comes with a newer image, or from the
setting "yt-dlp program" pointing at a copy you mount. `make
container-debug` writes the split-off symbols (`axisd.debug`,
`axis-worker.debug`, `axis-portal.debug`) to `build/container-debug/` for
reading crash reports (see "When a program crashes").

`Containerfile` names Debian 13 (slim) by digest: the digest of the image
index, which holds every architecture of one Debian build, so each build
takes its own from it. Renovate proposes the newer build of that Debian
release once a month, as a pull request; see
[Keep what Axis is built on current](../docs/CONTRIBUTING-dependencies.md).
To move to a newer base by hand, pull the tag, read its digest with `podman
image inspect --format '{{.Digest}}' docker.io/library/debian:trixie-slim`,
check that `podman manifest inspect docker.io/library/debian@sha256:<it>`
lists both `linux/amd64` and `linux/arm64` (one architecture's image cannot
build the other), paste it into `Containerfile` and
`tests/convert/Containerfile.check`, and run `make check-container`.

The image's `ffmpeg` (Debian's) has the NVENC, VA-API, Quick Sync, Vulkan and
V4L2 encoders compiled in; using one needs the device given to the
container (the worker examples show how, commented out). `make
check-container` prints the list.

## Configuration

Axis reads its bootstrap settings from the environment (or a file given with
`--config`, see `data/axis.conf.example`); everything else is set in the web
interface and kept in the database.

| Variable | Default | What it is |
| --- | --- | --- |
| `AXIS_DATABASE_URL` / `_FILE` | none (required) | The PostgreSQL URL, password included. Use the `_FILE` form. |
| `AXIS_DATABASE_WAIT` | `forever` | How long start-up keeps trying to reach the database (seconds; `0` tries once) |
| `AXIS_DATABASE_STATEMENT_TIMEOUT` | `60` | Seconds a database statement may run before PostgreSQL cancels it (`0`: no limit) |
| `AXIS_DATABASE_LOCK_TIMEOUT` | `15` | Seconds a statement may wait for a lock; shorter than the statement timeout (`0`: no limit) |
| `AXIS_DATABASE_SCHEMA_CHECK` | `strict` | `warn`: a difference the schema check at start finds is logged and shown, and Axis reports ready all the same ([The schema check](#the-schema-check)) |
| `AXIS_ADMIN_USERNAME` | none | The first administrator, created while no account exists |
| `AXIS_ADMIN_PASSWORD` / `_FILE` | none | Its password (at least 10 characters). Use the `_FILE` form. |
| `AXIS_TRUSTED_PROXIES` | empty | Reverse proxies (addresses, CIDR ranges, host names) whose forwarded headers are believed ([Behind a proxy](#behind-a-proxy)) |
| `AXIS_SECURE_COOKIES` | `auto` | `always` marks cookies Secure whatever the request says |
| `AXIS_METRICS_TOKEN` / `_FILE` | none | Turns on `/metrics` ([Metrics](#metrics)) |
| `AXIS_TMDB_KEY` / `_FILE` | none | TMDb's API Read Access Token, instead of setting it in the web interface. Use the `_FILE` form ([Provider keys](#provider-keys)). |
| `AXIS_TVDB_KEY` / `_FILE` | none | TheTVDB's API key, instead of setting it in the web interface. Use the `_FILE` form. |
| `AXIS_TVDB_PIN` / `_FILE` | none | TheTVDB's subscriber PIN, only for a user-supported key. Use the `_FILE` form. |
| `AXIS_LOG_LEVEL` | `info` | `debug`, `info`, `warning` or `error` |
| `AXIS_LOG_FORMAT` | `text` | `json`: one JSON object per line ([Logs](#logs)), in the log files too |
| `AXIS_LOG_FILES` | `true` | `false`: Axis writes no log files, only standard error ([Log files](#log-files)) |
| `AXIS_LOG_DIR` | `logs` in the data directory | The folder of the log files, an absolute path |
| `AXIS_LOG_MAX_SIZE` | `10MiB` | The size at which a log file is rotated (`64KiB` to `1GiB`) |
| `AXIS_LOG_KEEP` | `10` | Rotated files kept of each log (`0` to `1000`) |
| `AXIS_LOG_KEEP_AUDIT` | `20` | Rotated files kept of `audit.log` (`0` to `1000`) |
| `AXIS_LOG_MAX_TOTAL` | `500MiB` | The most the log files may take together; the oldest rotated files go first (`1MiB` to `1TiB`) |
| `AXIS_LOG_ACCESS_ROUTINE` | `false` | `true`: `access.log` has a line for static files, icons and successful probes too, and `api.log` for a worker's requests for work that were given nothing |
| `AXIS_CORE_DUMPS` | not set | `1`: `axisd` (and an `axis-worker` given it) stays dumpable, so that the kernel can write a core dump of it ([When a program crashes](#when-a-program-crashes)). Without it, no other process of its user can read its memory. |
| `AXIS_LISTEN_HOST`, `AXIS_LISTEN_PORT` | `0.0.0.0`, `7800` in the image | Where it listens. This server's own worker reaches it over loopback, so it must listen on `0.0.0.0` or a loopback address ([This server's own worker](#this-servers-own-worker)) |
| `AXIS_CONVERT_ON_THIS_SERVER` | not set | `off` or `on`: whether this server converts files itself, instead of the setting **Convert on this server** ([This server's own worker](#this-servers-own-worker)). Not set, the setting decides; it is on by default. |
| `AXIS_DATA_DIR` | `/var/lib/axis` | Its data directory ([below](#the-data-directory)) |
| `AXIS_PLUGINS_ENABLED` | `false` | Whether plugins may be loaded at all ([Use plugins](../docs/24-use-plugins.md)) |
| `AXIS_PLUGINS_DIR` | none | A folder of plugins and scripts of your own, mounted read-only |
| `AXIS_PLUGINS_SCRIPTS_UNCONFINED` | `false` | Whether a plugin's script may run outside the sandbox when the plugin asks (Run scripts' "unconfined") |
| `AXIS_OUTBOUND_BIND` | none | The interface (`tun0`, `wg0`) or local address Axis's outbound connections are tied to ([VPN](#sending-axiss-traffic-through-a-vpn)) |
| `AXIS_OUTBOUND_BIND_SCOPE` | `internet` | `all` ties the download clients' and media servers' connections too |
| `AXIS_HEAD_TIMEOUT` | `30` | Seconds a client has to send a request's whole head ([Request limits](#request-limits)) |
| `AXIS_BODY_TIMEOUT` | `60` | Seconds a client then has to send the request's body |
| `AXIS_IDLE_TIMEOUT` | `60` | Seconds a kept-alive connection may wait for its next request |
| `AXIS_MAX_CONNECTIONS` | `512` | Connections open at once, in all |
| `AXIS_MAX_CONNECTIONS_PER_ADDRESS` | `64` | Connections from one address (behind a trusted proxy: requests in flight from one client) |
| `AXIS_DATABASE_POOL_SIZE`, `AXIS_JOBS_CONCURRENCY`, `AXIS_JOBS_GRACE_PERIOD`, `AXIS_WORKER_LEASE` | | See `data/axis.conf.example` |

### Database timeouts and keep-alives

Each database session runs with the statement timeout and the lock timeout above. A statement that waits for a lock longer than the lock timeout fails as a lock wait. Axis runs the work that can meet other work (a worker's report, the end of a job, a cancel, the record of an import, a decision on a request, the deletes of old history) again, up to three times in about 30 to 60 seconds, and logs one warning naming the operation when it still fails. Schema migrations run with neither timeout.

Axis also gives up on a statement whose server stops answering without closing the connection, once the statement timeout and 30 seconds more have passed (90 seconds by default), and opens a new connection. Every connection asks for TCP keep-alives (after 30 seconds idle, then every 10 seconds, given up after 3) and a TCP user timeout of 60 seconds, so that a database host or a network that is gone is noticed within about a minute. To use other values, set libpq's `keepalives_idle`, `keepalives_interval`, `keepalives_count` or `tcp_user_timeout` in the database URL: the URL's own values are kept. Set them in the URL itself: a `pg_service.conf` service that sets them is overridden by Axis's values.

### Secrets from files

Each secret (`AXIS_DATABASE_URL`, `AXIS_ADMIN_PASSWORD`,
`AXIS_METRICS_TOKEN`, `AXIS_TMDB_KEY`, `AXIS_TVDB_KEY`, `AXIS_TVDB_PIN`) can
be given as a file instead: set the variable with `_FILE` added to the
file's path. That is what Docker and Podman secrets and
Kubernetes Secrets mounted as files are for: the value is then not in the
environment, so not in `docker inspect`, `podman inspect` or `kubectl
describe`. The file holds the value as plain text (UTF-8 or ASCII); white
space around it (the newline an editor adds) is removed. A file with a NUL
byte, as a value saved as UTF-16 has, or with bytes that are not UTF-8, stops
the daemon at start, naming the variable and the reason. Setting both forms
of one secret stops the daemon at start, naming both. No message ever
contains a secret or what a file holds, and a configuration file that cannot
be read is named by its line and group, never quoted. Axis reads a file
once, when it starts: after you replace a secret, restart Axis.

### Provider keys

TMDb's and TheTVDB's keys can be set in the web interface (Settings, Movie
and TV details), which keeps them in the database, or given to the container
like the other secrets: `AXIS_TMDB_KEY_FILE` and `AXIS_TVDB_KEY_FILE` (or
`AXIS_TMDB_KEY` and `AXIS_TVDB_KEY`, or `tmdb_key` and `tvdb_key` in the
`[metadata]` group of the configuration file). Both are optional. TheTVDB's
subscriber PIN, which only a user-supported key needs, is given the same way
(`AXIS_TVDB_PIN_FILE`, `AXIS_TVDB_PIN`, or `tvdb_pin`), with the same rules.
The password of the mail server that sends books to a Kindle is given the
same way too (`AXIS_BOOKS_SMTP_PASSWORD_FILE`, `AXIS_BOOKS_SMTP_PASSWORD`, or
`smtp_password` in the `[books]` group), as 1 to 255 printable ASCII
characters with no space: a Gmail app password is given without its spaces.
The guide recommends the file, which keeps the password out of the database
and its backups ([Set up sending books to a
Kindle](../docs/31-read-or-download-a-book.md#set-up-sending-books-to-a-kindle)).

A key given so wins over one stored in the web interface. The deployment
then decides which key Axis uses: a person with the administrator's password
cannot replace a key you manage as a secret, and a key you rotate in your
secret store takes effect at the next restart, whatever the page held. The
Settings page and the Movie and TV details page name the variable that gives
the key, never the key, and offer no way to change it. A key stored on the
page before stays stored, unused, until you remove it there or stop giving
one. A key that the provider's own rule refuses (TMDb's short API key instead
of its read access token, say) stops Axis at start, naming the variable and
never the value. `axisd --check-database` uses no key: it neither reads their
files nor checks them, so a key file it cannot read does not stop it.

For Compose, create `secrets/axis_tmdb_key` and `secrets/axis_tvdb_key` as
the other secret files, then uncomment the lines that name them in
`compose.yaml`. For Kubernetes, add `tmdb-key` and `tvdb-key` to the
`axis-secrets` Secret and uncomment their lines in `axisd.yaml`.

### The first administrator

With no account in the database, Axis needs a first administrator. Two ways:

- **The setup token.** Axis prints a one-time token in its log at warning
  level; open `/setup`, enter it, and create the account. Keep
  `AXIS_LOG_LEVEL` at `warning` or below until then.
- **From the configuration.** Set `AXIS_ADMIN_USERNAME` and
  `AXIS_ADMIN_PASSWORD_FILE` before the first start. Axis creates that
  administrator (same rules as the setup page: a username of letters,
  digits, `.`, `_` and `-`; a password of at least 10 characters) and prints
  no token. A username or password that breaks the rules stops the start,
  saying which rule; the password is never logged. Once any account exists,
  the two settings are not used (Axis says so in its log), so you can remove
  them.

## Start-up and probes

Axis listens as soon as it starts, then connects to its database, retrying
with back-off (1, 2, 4 ... up to 30 seconds between tries, logging each
failure) for as long as `AXIS_DATABASE_WAIT` allows: forever by default, so
the start order does not matter. Until the database is connected, held by
this daemon ([One daemon per database](#one-daemon-per-database)) and
migrated, and every module has started, it answers only the probes and `503`
for everything else.

| Path | Answers 200 when | Use it for |
| --- | --- | --- |
| `/livez` | the process is serving (always, once listening) | Kubernetes liveness and startup probes |
| `/readyz` | this daemon holds the database lock, the database answers, its schema is the version this build expects, and the schema check at start found nothing missing or different ([The schema check](#the-schema-check)) | Kubernetes readiness probe |
| `/healthz` | the database answers | `axisd --healthcheck`, the Compose and Quadlet health checks |

None of them needs a session, and their answers say only `alive`, `ready`,
`not ready`, `not ready: schema check`, `ok`, `degraded`, `starting`, `held
by another daemon` or `database lock lost`. `/healthz` also says the version and the database's
state (`"database":"ok"` or `"unreachable"`) to a request that has a session
or carries the metrics token as a bearer token; a wrong token counts against
the address as it does at `/metrics`. To a client on the same machine (a
loopback address), a probe's answer also names the process that answered,
in an `X-Axis-Process` header, so that a health check or a test can tell
its own daemon from another one on a reused port. A URL that cannot be read at all, or a
PostgreSQL older than 15, stops the start at once: no amount of waiting fixes
those.

The probes cannot be used to tire the database. Each database question
(the ping of `/healthz`, the schema check of `/readyz`) is asked by one
thread at a time; every probe that arrives meanwhile waits for that answer,
and the answer is reused for one second. However many probes arrive, they
hold at most two of the pool's connections.

### The schema check

At each start, after the migrations, Axis compares its database with what
its migrations make: every table, column (type, `NULL` or not, default,
identity), primary key, unique, check and foreign key constraint (with its
`ON DELETE`), index (with its condition and whether it is valid), trigger,
the functions the triggers run, view, enumerated type, sequence, and the
`pg_trgm` extension. It reads only the schema Axis works in, in one
read-only statement that runs in about 60 ms in the database at the current
schema; it waits at most 2 seconds for a lock that another session holds
(a `VACUUM FULL`, an `ALTER TABLE`), and then gives up, says so, and holds
nothing back.

Each object that is missing or differs is one warning in the log, which
says what is missing or how it differs, followed by one line that counts
them:

```text
schema check: the index movie_search_movie of table movie_search is missing
schema check: 1 difference from what the migrations make (2944 objects checked in 334 ms). Axis serves and works, but /readyz answers "not ready: schema check" until the schema is mended and Axis restarted, or until database.schema_check is warn (AXIS_DATABASE_SCHEMA_CHECK=warn)
```

While there is a difference, `/readyz` answers `503` and `{"status":"not
ready: schema check"}`, so Kubernetes sends the daemon no traffic. Axis
still serves and runs its jobs, `/livez` and `/healthz` still answer `200`,
so a liveness probe or a Compose health check does not restart it for this,
and an administrator who logs in sees a notice under **Needs attention**
that leads to the page **Database schema** with the list. The check runs at
start only: mend the schema (restore a backup taken before the change, or
make the object again as its migration in `data/migrations` makes it), then
restart Axis.

Objects that Axis does not make are left alone and logged at info level: a
table, a view or a function of your own, a plain index you added, and a
column you added to one of Axis's tables that allows `NULL` or has a
default. What can refuse or change what Axis writes to its own tables is a
difference: a unique index, a constraint or a trigger you added there, or a
`NOT NULL` column without a default.

If you changed the schema knowingly, set `schema_check = warn` in the
`[database]` section of the configuration file, or
`AXIS_DATABASE_SCHEMA_CHECK=warn`, and restart: Axis then logs and shows the
differences and reports ready all the same. The default is `strict`.

### Request limits

These limits hold from the moment Axis listens, in every state: while it
waits for its database, while it stands by for another daemon's lock, while
it serves, and while it takes its lock back.

- **Request bodies.** At most 1 MiB (a worker's request, 256 KiB). A body
  that is too long, or of unknown length, is answered `413` and the
  connection is closed. Nothing of it is kept: libsoup reads it to its end
  and drops it as it arrives, within the body deadline. Until Axis serves,
  and while it has lost its lock, nothing takes a body: a request with one
  is answered at once with what the start-up page says (`503`,
  `Retry-After`), and no byte of the body is read.
- **Deadlines.** A new connection has `AXIS_HEAD_TIMEOUT` (30 s) to send its
  request's whole head. A request with a body then has `AXIS_BODY_TIMEOUT`
  (60 s) for the body. After a response, a kept-alive connection has
  `AXIS_IDLE_TIMEOUT` (60 s) until its next request starts, and that request
  has the head deadline again. A connection that misses a deadline is
  closed. An event stream (a page that updates live) is not cut by these
  once its head has arrived; the hub's own limits hold it (16 streams per
  account, 8 per session, 256 in all of which 64 are kept for
  administrators, and a client that stops reading is dropped). A remote
  worker's connection is not closed for being idle.
- **Connections.** At most `AXIS_MAX_CONNECTIONS` (512) at once, and at most
  `AXIS_MAX_CONNECTIONS_PER_ADDRESS` (64) from one public address. An IPv6
  address counts by its `/64`, which is what one subscriber is usually
  given. A loopback, private (`10.0.0.0/8`, `172.16.0.0/12`,
  `192.168.0.0/16`, `fc00::/7`) or link-local address is held to the total
  only, because that is where reverse proxies and container gateways
  connect from.
- **Over a cap.** A connection over a cap is let in, up to 32 at once, with
  two seconds to send its head. It is then answered `503` with
  `Retry-After`, except a probe (`/livez`, `/readyz`, `/healthz`) from a
  loopback or private address, which is served however full Axis is, so
  that the platform's health checks do not restart a busy daemon. Beyond
  those 32, a connection is closed as soon as Axis sees it. The log says
  what was refused (once a minute at most), and so do the Settings and
  Reverse proxies pages, with what to do.
- **Behind a trusted proxy.** The proxy's address is not held to the
  per-address cap, since every client comes through it. Instead each client
  it forwards (by `X-Forwarded-For`, under the same rule as the login
  throttle) may have at most `AXIS_MAX_CONNECTIONS_PER_ADDRESS` requests in
  flight at once; more are answered `429` with `Retry-After`. Event streams
  are not counted there (the hub's limits hold them), and neither is a
  request that carries a worker's valid token.

Configure the trusted proxies even though a private proxy is not held to
the per-address cap. Without them every client shares the proxy's address:
the login throttle counts every visitor's wrong passwords together, the
cap on requests in flight per visitor does not apply, and one visitor can
use connections up to the total.

What Axis cannot do from inside, and what to have the reverse proxy do
instead when Axis is reachable from the internet:

- Axis sees a connection only once it has accepted it, so a connection over
  a cap still costs an accept and a close, and the kernel's queue of
  connections not yet accepted is not Axis's to limit. Limit the rate of new
  connections per client at the proxy (Traefik's `inFlightReq` and
  `rateLimit` middlewares, nginx's `limit_conn` and `limit_req`).
- Nothing times how fast a client reads a response, so a client that reads
  slowly holds its connection until the response is written. Set the
  proxy's response timeouts (nginx's `send_timeout`, Traefik's
  `respondingTimeouts.writeTimeout`), leaving event streams out of them or
  giving them hours.
- How long a page takes to answer is not limited (a page waiting for the
  database waits). Set the proxy's upstream read timeout above the slowest
  page you expect.
- Behind a proxy that is not in `AXIS_TRUSTED_PROXIES`, every client has the
  proxy's address, so they share one login throttle. When every request
  with `X-Forwarded-For` comes from one private address and no proxy is
  trusted, Axis says so once in its log and on the Settings and Reverse
  proxies pages: add the proxy to `AXIS_TRUSTED_PROXIES`.

`SIGTERM` stops Axis cleanly whenever it comes: while it waits for the
database, at once; while it serves, after giving running jobs
`AXIS_JOBS_GRACE_PERIOD` (30 s) to finish and handing the rest back. Give the
container a stop timeout above that (the examples use 45 s).

### Playing files through a proxy

A file played from Axis (the **Play** cards, and the links for a media
player) is one long answer under `/library/file/<id>/play`,
`/conversions/<id>/play` or `/play/`. A player keeps it open while the
film plays, and asks for parts of the file with `Range` headers. Axis sends
at most 8 such answers at once.

- Pass the `Range` and `If-Range` headers through, and do not compress
  these answers. Traefik and nginx do both by default (nginx compresses
  only `text/html` unless `gzip_types` says more).
- Leave these paths out of a response write timeout, or give them hours,
  as for `/events`.
- A link for a media player is in the request's path (`/play/file/...` or
  `/play/trial/...`), so a reverse proxy's access log records it. Leave
  `/play/` out of the access logs, or treat those logs as holding secrets
  that stay valid for 4 hours.
- With nginx, set `proxy_buffering off;` for these paths. Otherwise nginx
  reads the file ahead into a temporary file of up to 1 GiB, and a seek
  waits for it. Traefik does not buffer by default.

## One daemon per database

Only one Axis daemon uses a database at a time. After `axisd` connects, and before it applies any migration, it takes a lock in PostgreSQL (a session advisory lock on a connection of its own) and holds it until it stops. Another `axisd` that you point at the same database finds the lock taken and waits as a standby.

A standby does the following:

- It answers `/livez` with `{"status":"alive"}`, and `/readyz` and `/healthz` with `503` and `{"status":"held by another daemon"}`.
- It answers every other path with `503` and "Axis is waiting: another Axis daemon is using this database."
- It runs no job, applies no migration, and changes nothing.
- It logs a warning that names the daemon that holds the database, again when that changes, and every 10 minutes. The name gives that daemon's instance (new at each start), version, process ID, and host:

  ```
  the database is in use by another Axis daemon: session 4242 (axisd 1f0c9a3b5d7e2468 1.0.0 pid 1 on media-box) from 10.0.2.15, connected since 2026-11-17 09:12:44 UTC. This daemon serves only the probes and runs no job until that one stops, then takes over; ...
  ```

- It tries again every 2 seconds and takes over when the other daemon stops, within `AXIS_DATABASE_WAIT`. With the default, `forever`, it waits as long as it takes. With `0`, it exits at once with status 1 and names the daemon that holds the database.

The following list says how the lock meets the usual ways of running Axis:

- **Compose.** `docker compose up -d` with a new image and `docker compose restart` stop the old container before they start the new one, so the two never overlap. If you start a second container by mistake (`docker compose up --scale axis=2`, or the quick start's `docker run` beside the stack), it waits and says why in its log. Stop it.
- **Kubernetes.** The example runs one replica with `strategy: Recreate`: Kubernetes deletes the old pod before it creates the new one, and the new pod takes the lock when the old process has ended. Keep that strategy. With `RollingUpdate`, the new pod waits for the old one and never becomes ready, so the rollout never finishes, while the old pod goes on serving. More replicas give you standbys, not more capacity.
- **A host that vanishes.** If the host of the daemon that holds the lock loses power or its network, PostgreSQL ends that daemon's session after about a minute without an answer, and a waiting daemon then takes over. Axis asks the server for TCP keep-alives and a TCP user timeout on the lock's connection, so the server notices whether the connection was idle or had data in flight. By then, the cut-off daemon has already stopped its jobs.

### If the daemon loses its lock

The lock lasts as long as its connection. Axis checks the lock every 5 seconds. A slow answer alone doesn't count as a loss: when the lock's connection doesn't answer within 5 seconds, Axis asks the server on another connection, and goes on working if the server confirms the lock. Axis counts the lock as lost in any of the following cases:

- The connection ends, for example because PostgreSQL restarts or someone ends the session.
- The server says that the lock is no longer held.
- The server hasn't confirmed the lock for 20 seconds, on any connection.

Another daemon may then take the database, so Axis stops working at once:

1. Every path except the probes and `/metrics` answers `503` with "Axis has lost its hold on its database and is taking it back." `/readyz` answers `{"status":"database lock lost"}`.
2. Axis claims no job, renews no lease, fires no schedule, and tells every running job to stop. A job that stops is handed back, and the stop does not count as one of its attempts.
3. If a job has not stopped after 25 seconds, Axis ends its own process with status 3, so that the job can never run beside a daemon that takes over. Your container runtime starts Axis again.
4. Axis takes the lock again, trying every few seconds. When it holds the lock again, it goes on without a restart. If another daemon took the lock meanwhile, Axis stops with status 1, and your container runtime starts it again as a standby.

After a PostgreSQL restart, Axis is usually back within seconds, and the jobs that were running start again. If you end the lock's session by hand (`pg_terminate_backend()`), the running jobs are interrupted in the same way.

A daemon that takes over waits 50 seconds after it starts before it takes back the jobs that an earlier daemon left running. That is longer than the 45 seconds that a daemon can take to notice a loss and stop its jobs.

A daemon frozen for longer than these bounds (a paused container or a suspended virtual machine) can go on with a step that it had started until it notices the loss. Job leases have the same limit.

### Connect directly to PostgreSQL

The lock needs one server session for the daemon's whole life, and so do the job notifications (`LISTEN`). Point `AXIS_DATABASE_URL` at PostgreSQL itself, or at a pooler in session mode (PgBouncer's `pool_mode = session`). A pooler in transaction or statement mode isn't supported: it hands each statement to whichever server connection is free, so the lock stays on a connection that other clients then use. When the check that Axis makes every 5 seconds finds another server session behind the lock's connection, Axis counts the lock as lost. The check can't detect every pooler in transaction mode, so don't rely on it.

## User and group

The image runs as 1000:1000 by default and works as any numeric user and
group, with no root phase and no chown at start:

- **Compose and run commands:** `user: "${PUID}:${PGID}"` (or `--user`).
  Pick the ids that own your media, so Axis can read them (and, in the full
  stack, write the library as the download clients do).
- **An arbitrary user id with group 0** (OpenShift): the image's
  `/var/lib/axis` belongs to group 0 with mode 0770, and a new named volume
  copies that, so the daemon can use it.
- **Kubernetes `fsGroup`:** the volume is given to that group, and Axis
  accepts it.

The rule Axis applies to its data directory: it must belong to the daemon's
user, or to one of its groups with write permission for that group, and must
not be writable by everyone. A volume made earlier for another user and
group is refused, naming the directory and its owner; give it to the new
ones once:

```sh
docker run --rm --user 0 -v PROJECT_axis-data:/var/lib/axis \
    --entrypoint /bin/chown localhost/axis:latest -R 1500:1500 /var/lib/axis
```

(`podman run` takes the same options.) The secret files must be readable by
the user too. With rootless Podman the ids are inside a user namespace, so a
host file shows up as owned by `root` unless you use `--userns keep-id`.

### The data directory

Axis keeps the artwork of movies and TV series (which it serves to your
browser itself) in its data directory, `/var/lib/axis`, and the key that
signs remembered browsers with the record of them (`device-key` and
`devices`, mode 0600). The examples keep it in a named volume, so the root
filesystem stays read-only and the files survive a restart. Everything in
it can be fetched or made again, so it needs no backup: without those two
files, Axis makes a new key and every browser logs in once as a stranger
before it is remembered again. Its size
is capped (Settings, Movie and TV details, "Artwork kept, at most"). Axis creates the
directory if it is missing (its parent must exist). This server's own worker
keeps its scratch and state folders in `this-server/` there (mode 0700): a
conversion's short-lived files and the measurement of its encoders. Axis
writes its log files in `logs/` there (mode 0750), 500 MiB at most by
default ([Log files](#log-files)).

## Your disks

Mount each disk whole, at a path of its own under `/media`, and read-only
(`:ro`) to start with. Then, in Axis, open **Disks and library folders**, enter the disk's path
inside the container (for example `/media/disk1`), and select **Look at this
directory**. Axis shows what is there and what adding it does. Nothing is
written until you confirm.

Axis recognises each disk by a small marker file, `.axis-volume`, at its
top, not by the path it is mounted at. So a disk that is not mounted shows
as offline, never as empty, and another disk mounted at the same path is
never taken for it.

A disk that is mounted read-only has no marker yet, and Axis cannot write
one. Axis adds it anyway and recognises it by what it can read without
writing: the filesystem's identifier, its UUID where the kernel gives one,
its type and size, and the directory itself. If any of these is different at
a check, or the directory is empty, Axis shows the disk as offline instead
of guessing. You can scan and browse the disk, but Axis writes nothing to it,
and no conversion worker is given work on it, because a worker recognises a
disk only by its marker.

The first time Axis finds the disk mounted read-write (you take `:ro` off and
start the container again), it writes the marker, even while
**Read-only storage** is on. That marker is the only file Axis writes while
**Read-only storage** is on. From then on Axis recognises the disk by the
marker, and you can make the disk read-only again.

Some disks cannot be recognised without a marker, and the page that shows
the disk says so. For these, mount the disk read-write once, add it so that
Axis writes the marker, and mount it read-only again:

- An empty directory. It looks like a disk that is not mounted.
- A network, FUSE or layered filesystem: NFS, SMB, sshfs, mergerfs, ntfs-3g,
  and the file sharing of Docker Desktop on macOS and Windows.
- A filesystem that reports only the number of the device it is on: xfs,
  exFAT, FAT and f2fs, unless the host's kernel gives the filesystem's UUID
  (Linux 6.10 and later do for some filesystems). A device number changes
  when disks are found in another order.

ext4, btrfs, NTFS (the in-kernel `ntfs3` driver), ZFS and JFS report an
identifier of their own and can be added read-only. Two disks that are
byte-for-byte copies of each other look the same to Axis, with or without a
marker. If a disk without a marker changes (it is resized or reformatted, or
its UUID is changed), Axis no longer recognises it: remove the disk and
add it again.

## The one layout rule

For imports to be renames (or, for a torrent left seeding, hardlinks) rather
than copies, downloads and library must be on one disk, reached through one
mount, at the same path in every container that touches them
(`/data/downloads` and `/data/media` under one `/data`). Separate mounts of
the same disk make every import a full copy (with the default, the
download's copy is deleted afterwards, so the space is used twice only while
it is copied).
[The full-stack example](examples/compose-full/README.md#the-one-layout-rule)
shows the layout and the common wrong one; the Kubernetes example uses one
claim the same way.

## Download folders and a cleanup job of your own

By default an import moves the files it takes out of the download folder
(Settings, Imports, "Files taken from a download": "Move into the library"; "Always hardlink" keeps
the old way). A torrent's client is asked to let go of the torrent first,
without its files; a torrent left seeding is hardlinked. Then Axis deletes
what the import did not take with the download's folder, but only inside the
client's folder for Axis (SABnzbd's category folder, Deluge's label "Move
completed to" folder, qBittorrent's category save path), and only by strict
rules. Whatever is still in such a folder was not imported; Downloads,
Leftovers in the download folders lists it, and deletes an entry only when you confirm.

So a folder of Axis's own is safe to clean by age with a job of your own (for
example a cron job that deletes every folder in the client's completed folder
older than a day). Axis expects it: a download deleted before its import ends
as "files gone" and its movie or episode is searched for again; a folder
deleted after its import is recorded as gone; a seeding torrent's files
deleted are said to be gone on the import's page, and the library's hardlink
is unaffected. Give Axis's category or label a folder of its own at the
client, so that its downloads are not mixed with other managers'.

Axis writes nothing to your media until you allow it: the minimal examples
mount media read-only, and the **Read-only storage** setting in Axis
(Settings, Storage) is a second lock. Both must allow a write for one to
happen. The one exception is the marker file at the top of a disk that is
mounted read-write ([Your disks](#your-disks)). Before making a disk
writable: anything running as the container's user can then change every
file on it that user may change, so do one disk at a time and have a backup.

## Behind a proxy

Behind a reverse proxy every request comes from the proxy's address over
plain HTTP, so Axis reads the client's address, the scheme and the public
host from `X-Forwarded-For`, `X-Forwarded-Proto` and `X-Forwarded-Host`,
but only when the request comes straight from a proxy listed in
`AXIS_TRUSTED_PROXIES` (comma-separated addresses, CIDR ranges and host
names; empty by default, so no proxy is believed). From any other address
the headers are ignored. The client is the rightmost `X-Forwarded-For`
address that is not itself a listed proxy, so several proxies in a row work;
malformed values are ignored. That address goes in the audit lines, on the
Your account page and into the login and worker-token throttles; the scheme
decides whether cookies are `Secure` (and take the `__Host-` prefix); the
host is what the cross-site check compares a form's `Origin` with.

Believing these headers from everywhere would let anyone choose their own
address (and slip past the login throttle) and claim HTTPS. List exactly the
proxy. Set HSTS at the proxy; Axis sends none.

Not listing a proxy that is there has a cost too: every client then has the
proxy's address, so they share one login throttle ([Request
limits](#request-limits)), and one stranger's wrong passwords slow down
everyone. A browser that has logged in to an account before is remembered
(a signed cookie, recorded with the account: at most 20 browsers per
account, the oldest forgotten) and held to a count of failures of its own,
so its owner is not locked out by others. All of an account's remembered
browsers together are held to a second count (ten free failures), so that
browsers cannot multiply guesses. A password change, or disabling the
account, ends every remembered browser of it. When every request with
`X-Forwarded-For` comes from one private address and no proxy is listed,
Axis says so once in its log and on the Settings and Reverse proxies pages.

### Naming the proxy

In Compose, Docker gives a container a new address each time it is created,
so a fixed list of addresses breaks whenever the proxy is recreated. Name the
proxy's service instead:

```yaml
AXIS_TRUSTED_PROXIES: traefik
```

Axis looks the name up through the system's resolver (in a container, Docker's
or Kubernetes' DNS) and trusts every address it gets, IPv4 and IPv6. A name
can sit beside addresses and ranges: `traefik, 192.0.2.0/24`. Names use
letters, digits, `-`, `_` and `.`. Axis refuses to start, and says which
entry, if one is not an address, a range or a name.

How Axis keeps the addresses current:

- **When it looks.** At start, every 30 seconds, and at once (but at most
  every 5 seconds) when a request arrives from an address that is not
  trusted while the list has a name. A proxy that is recreated at a new
  address is believed again within seconds, after the first request from
  it. That first request is treated as from an untrusted address: its
  headers are ignored, so the visitor's address in it is the proxy's.
- **It never waits.** Lookups run in the background. No request waits for
  one.
- **A name that does not resolve trusts nothing.** Until the first lookup
  works, and after the grace below, no address is trusted for the name. Axis
  logs each change once (at warning level for a failure).
- **A short grace for a DNS blip.** When a lookup that worked starts
  failing, Axis keeps the earlier addresses for 30 seconds, one lookup
  period, so a blip does not make every visitor look like the proxy. Then it
  drops them.
- **A cap.** A name is trusted for at most 16 addresses (the lowest, IPv4
  first). If a name has more, Axis logs and shows it.

The **Reverse proxies** page (System, Access and network, `/admin/proxies`,
administrators) lists each entry with the addresses it stands for now, when
they were last looked up, or why a name does not resolve.

#### When to use a name, an address or a range

A name is only as trustworthy as the resolver that answers for it. In
Docker, a container on the same network can take over a name only if it is
started with that name or network alias, which needs control of the Docker
host or its API; whoever has that can already read the secrets anyway. On
Kubernetes, a Service name resolves to a cluster address that is not the
address the proxy's pods connect from, so use a headless Service (which
resolves to the pods) or a range.

Use a fixed address or a range when:

- the proxy has a stable address (a fixed `ipv4_address`, a host address, or
  a load balancer), because there is then no resolver to trust;
- the name comes from a DNS server you do not control, or a shared network
  where other people can register names;
- the proxy runs on the host or outside any DNS you control.

Never trust a wide range, such as the whole Docker network, to avoid naming
the proxy: every container in it could then claim any visitor's address.
[The Traefik example](examples/traefik/README.md) names the `traefik`
service.

## Sending Axis's traffic through a VPN

Axis downloads nothing itself: the download clients do, and their traffic is
theirs to route. Axis does make connections of its own: searches and release
files to indexers (and to an indexer's own site after a redirect), details
and artwork to TMDb, and API calls to the download clients and media servers
(Plex, Jellyfin). There are two ways to send them through a VPN. The first
covers more; use the second where the first does not fit, or with it.

**1. Run Axis in the VPN container's network.** With Compose, give Axis
`network_mode: "service:gluetun"` (or whatever your VPN container is called)
and no `networks:` of its own. Axis then has no network but the VPN
container's: every connection it makes, name lookups (DNS) included, goes
where that container sends it, and its kill switch (gluetun's firewall)
decides what happens when the tunnel is down. Nothing in Axis is involved,
so nothing in Axis can leak. While the tunnel is down, a name may still be
answered from the VPN container's own DNS cache: nothing goes out for it,
and the connection that follows fails. What follows from it:

- Axis's published port moves to the VPN container (`ports:
  ["127.0.0.1:7800:7800"]` under it), and Axis's health check still works
  (it asks `127.0.0.1` in the shared network).
- The database, Prowlarr and the download clients are reached through the VPN
  container's networks: attach it to them (`private` and `apps` in the
  full-stack example). A network that the VPN container is attached to
  needs nothing more with gluetun, which allows its own subnets. For a
  network that it is not attached to, allow the subnet through its firewall
  (gluetun: `FIREWALL_OUTBOUND_SUBNETS`, such as `172.16.0.0/12`). The VPN
  container's DNS may not know other containers' names; if `postgres` does not
  resolve, give the database URL an address, or see your VPN container's
  documentation on local names.
- When the VPN container is recreated, Axis loses its network and must be
  restarted too.

**2. Tie Axis's connections to the VPN's interface.** Set
`AXIS_OUTBOUND_BIND` to the interface (`tun0`, `wg0`) or to an address it
holds (`10.8.0.2`). Axis only sees interfaces in its own network namespace:
on the host (Axis installed directly, or `network_mode: host`), in a
Kubernetes pod with a VPN sidecar, or inside the VPN container's network as
above. A container on a bridge network does not see the host's `wg0`.

As each connection is about to be made, Axis reads the interface's state and
ties the socket to the interface itself (`SO_BINDTODEVICE`) and to its
address. The kernel then sends that connection out of that interface only,
whatever the routing table says, and not at all once the interface goes
down or away. When the interface is missing, down (or without carrier) or
has no address, the connection is not made: the request fails at once with
the reason ("the outbound interface tun0 is down"), and nothing is sent by
another route. A VPN that reconnects with a new address is picked up at the
next connection; no connection outlives the request it was made for.

| Value | Each bound connection is tied to | Guarantee |
| --- | --- | --- |
| `tun0` (an interface) | that interface, and its IPv4 address or its IPv6 address (not link-local), whichever the connection's family | Leaves by `tun0` only, from its address; refused while `tun0` is missing, down or without an address |
| `10.8.0.2` (an address) | the interface that holds that address at that moment, and that address | The same, for that address's family only: a server's addresses of the other family are not used |

Why the interface and not only the address: Linux routes a packet by its
destination, so a socket bound only to the VPN's address can still leave by
the default route, from that address (`tests/test-outbound.c` shows it
happening, `/outbound/namespace/kernel`). Tying the socket to the device is
what keeps it in the tunnel. That needs Linux 5.7 or later for a process
without privileges (all capabilities dropped, as in the examples); on an
older kernel the kernel refuses, and so every bound connection is refused,
which the page says. IPv6 connections need an IPv6 route through the VPN
(the VPN adds one when it carries IPv6); without one they fail, and nothing
leaves by another interface.

What is tied depends on `AXIS_OUTBOUND_BIND_SCOPE`:

| Traffic | `internet` (default) | `all` |
| --- | --- | --- |
| Indexer searches, release files, an indexer's site after a redirect | tied, to public addresses | tied |
| Details and artwork (TMDb) | tied, to public addresses | tied |
| Download clients, media servers, a Radarr read by **Migrate** | not tied | tied |
| Anything at a local address (a Prowlarr beside Axis, `10.x`, `192.168.x`) | not tied | tied |
| Anything on this machine (`127.0.0.1`, `::1`) | never | never |
| The database | never | never |
| Name lookups (DNS) | never | never |

Name lookups are made by the system's resolver, through the DNS server the
host or container is given, so whoever runs that server sees which names
Axis looks up (an indexer's, TMDb's). The setting cannot change that; the
first way can. Neither way covers the download clients' own traffic, or a
Prowlarr's: put those behind the VPN where they run.

The state is on **System, Access and network, Outbound network**, read when the page is opened,
with the table above for the scope in effect. The log has one line at start
and one at each change (checked every ten seconds), never one per request.
Start-up does not wait for the interface and `/readyz` does not look at it:
a VPN that comes up later is used from then on.

## A worker

`axis-worker` does encoding work for Axis, and can measure the checks of a
converted file. It reads media, writes only its own output in a disk's work
area (`.axis-work/`, never the library), and needs no database.

### This server's own worker

You do not need a second container to convert: by default, `axisd` starts
the image's `axis-worker` itself, as its own child process, and watches it.
The Conversion workers page lists it first, as **This server**. Nothing is
converted until a person starts a conversion, a trial, a run or a sample
measurement.

After every start of Axis, conversion work waits until someone selects
**Resume conversion work** on the Conversions page (**Conversion work waits
after a restart**, on by default). Until then, Axis does not start its own
worker at all, so it runs no ffmpeg, not even to measure its encoders. The
first time it starts, and again when its ffmpeg changes or its sandbox is
turned off or on, the worker measures its encoders with a few one-second test
encodes of a generated picture before it takes work. It keeps the result in
the data directory, so a restart of Axis does not measure again.

What it does:

- It reads the disks Axis has, at Axis's own paths, so it checks every file
  as strictly as Axis does. Mount the disks read-write and switch
  **Read-only storage** off before it can convert, as for any worker.
- It runs at the lowest CPU and I/O priority, one file at a time, with each
  of ffmpeg's decoder, filters and software encoder capped at about half the
  processors Axis may use. A CPU limit on the container (its cgroup's
  `cpu.max`) counts: with a limit of 2 processors, the cap is 1.
  **Threads for conversions on this server**
  (`convert.on_this_server_threads`) sets the cap.
- When memory runs out, the kernel stops the worker or its ffmpeg before
  `axisd`: Axis gives them the highest OOM score (`oom_score_adj` 1000).
  An ffmpeg that the kernel kills pauses the worker as an encoder crash does,
  and the reason says "killed: often for memory, such as a container's
  limit". Raise the container's memory limit, then select **Resume this
  worker**.
- It leaves a file to a worker you attached: when a worker is connected that
  has proved the file's disk and could take the file, this server takes the
  file only if no such worker took it within 30 seconds.
- It never assembles a DVD title. That keeps its own way, on a worker or on
  this server when a person asks.
- It uses a GPU the container was given, as any worker does: give the
  `axis` service the render node, or the NVIDIA device with the NVIDIA
  Container Toolkit, as the worker examples show. The worker's own variables
  reach it from the `axis` service's environment:
  `AXIS_WORKER_ENCODER_FAMILIES`, `AXIS_WORKER_DECODE_ON_GPU`,
  `AXIS_WORKER_FFMPEG` and `AXIS_WORKER_FFPROBE`, and `PATH`. No other
  variable of Axis's environment reaches it. If you give the container a GPU
  after the worker measured its encoders, the kept measurement does not
  know the GPU: select **Measure this worker's encoders again** on the
  **This server** card.
- Its token is made by Axis at each start and handed to it through a pipe.
  It is never shown, logged or stored. Axis accepts it only from a process
  on this machine that connects to Axis directly: from a loopback address,
  and without a forwarding header (`X-Forwarded-For`, `Forwarded`), so a
  proxy on the same machine, trusted or not, cannot pass it on. Loopback is
  shared by every container in a Kubernetes pod, and by every process on the
  host with host networking: do not give such a neighbour the `NET_RAW`
  capability, with which it could read Axis's loopback traffic. The
  examples drop every capability.
- It needs nothing more of the container: no capability, no writable path
  but the data directory, no tmpfs. Its scratch and state are in
  `this-server/` in the data directory.
- A new disk, a new thread cap or a new `sandbox.mode` starts it again, but
  not in the middle of a file: it takes no new job, and Axis starts it again
  once the job it holds ends. The **This server** card says so meanwhile.

On a server that must do no heavy work, turn it off: set
`AXIS_CONVERT_ON_THIS_SERVER` to `off` (or `[convert] on_this_server = off`),
which the Settings page then shows and cannot change, or set **Convert on
this server** to off in **Settings**. It is never started while **Where
converted files are checked** is **Only on a worker: this server does no
heavy work**. A worker that is still measuring its encoders when you turn it
off is stopped at once.

If it stops, Axis starts it again after 5 seconds, then after twice as long
each time it stops again, at most 5 minutes. If `axis-worker` is not beside
`axisd`, cannot be run, stops three times in a row before it registers, or
has not registered 2 minutes after it started (it cannot reach Axis, for
example), Axis carries on, the Conversion workers page says why, and a
notice under **Needs attention** says so until the worker registers. If its
encoder crashes, the worker is paused until you select **Resume this
worker**: Axis's own restarts of it, a restart of Axis included, do not end
the pause.

When Axis stops, it answers only the worker API, tells its own jobs to
stop, and stops its own worker, which gives its file back unspent. It waits
10 seconds for the worker, then kills it. All this happens within the job
queue's 30-second grace period, so the whole stop fits in the 45 seconds
that the examples give the container.

Only the daemon that holds the database's lock runs its own worker
([One daemon per database](#one-daemon-per-database)); a standby starts one
when it takes over. Both daemons use the one **This server** row: its disks
and encoders are those of the daemon that serves, written again when its
worker registers. If two daemons on different machines share one data
directory, they share the kept measurement of encoders too: after a
takeover onto a machine with other GPUs, select **Measure this worker's
encoders again**.

#### Processes in the container

The worker and its ffmpeg are children of `axisd`. A worker that is killed
(by Axis after the 10 seconds above, or by the kernel for memory) while
ffmpeg runs leaves ffmpeg to end by its parent-death signal. Its parent is
then the container's first process. When that is `axisd`, which reaps only
the processes it started, the ended ffmpeg stays as a zombie entry, which
holds no memory, until `axisd` exits. So the Compose example sets
`init: true` on the `axis` service: a small init process is then the first
process and reaps them. With `docker run` or `podman run`, add `--init`.

Kubernetes has no such option for a container. There, such zombies stay
until the pod's `axisd` exits; they are rare, as they need a worker to be
killed during an encode. Do not set `shareProcessNamespace` for this: it
would let the pod's other containers see and signal Axis's processes.

#### Outside a container, under systemd

No unit ships with Axis. In a unit of your own for `axisd`, set
`KillMode=mixed` and a `TimeoutStopSec` of at least 45 seconds. With the
default `KillMode=control-group`, systemd sends SIGTERM to every process of
the unit at once, ffmpeg included. The worker may then take its ffmpeg's
end for a failure and report the job failed, which spends one of the job's
attempts, instead of giving the job back. With `mixed`, only `axisd` gets
SIGTERM, and it stops its worker itself.

### A worker beside Axis or on another machine

A worker you start yourself converts on a machine with a better CPU or GPU,
or with other limits than Axis's own container. When one is connected and
can take a file, Axis's own worker leaves the file to it for 30 seconds.

For a worker on another machine, or one you start with `docker run`,
`podman run`, a `compose.yaml` of its own or a Quadlet unit, select
**Attach a worker** on the **Conversion workers** page: the guide asks what
the machine is and which disks it reaches, gives you the text that starts
the worker there, and shows when the worker has registered
([Run conversions on a worker](../docs/11-run-conversions-on-a-worker.md)).
For the worker of the Compose or Kubernetes example, do it by hand:

1. In Axis, open **Conversion workers**. In **Add a worker without the
   guide**, add one, and copy the token it shows once (Axis keeps only its
   hash).
2. Give it to the worker as a file: the `axis_worker_token` secret in the
   Compose example, `axis-worker-token` in Kubernetes.
3. Start it (`--profile worker` in Compose; `worker.yaml` in Kubernetes). It
   measures its encoders, registers, and proves each disk by the volume
   marker on it. A disk that has no marker yet (it was added while mounted
   read-only) is not offered to any worker until Axis writes its marker
   ([Your disks](#your-disks)); the Conversion workers page names such disks.

Beside Axis it shares Axis's network namespace and talks to
`http://127.0.0.1:7800`. Elsewhere it talks to Axis through a reverse proxy
over `https` (it refuses to send its token over plain HTTP to anything but
loopback, unless `AXIS_WORKER_ALLOW_INSECURE_HTTP` is set); list the proxy
in `AXIS_TRUSTED_PROXIES` so that the throttle on wrong tokens counts per
worker. A GPU: add `nvenc` or `vaapi` to `AXIS_WORKER_ENCODER_FAMILIES` and
give the container the device (commented lines in the examples).

Two options keep an encode from taking the whole machine; neither changes
what Axis makes, and with neither set the worker runs exactly the command
Axis sends:

- `AXIS_WORKER_FFMPEG_THREADS` (`ffmpeg_threads`), 1 to 64: at most that
  many threads for each of ffmpeg's decoder, its filters and a software
  encoder, in conversions and in the checks the worker measures. Unset by
  default, which leaves ffmpeg its own choice (about one thread per
  processor for each). It caps each part, not the container: for that, give
  the container a CPU limit as well.
- `AXIS_WORKER_DECODE_ON_GPU` (`decode_on_gpu`), `true` or `false`
  (default): a conversion with a GPU encoder decodes the source on that GPU
  too. ffmpeg decodes a stream it cannot decode there on the processor, and
  when ffmpeg fails while the GPU decodes, the worker converts the file again
  at once with the processor decoding. A crash pauses the worker as before.
- `AXIS_WORKER_ENCODE_MEMORY` (`encode_memory`), 1 to 256: the memory, in
  GiB, each ffmpeg that encodes may reserve (its address space). 8 by
  default, too little for a 4K encode with x265 on many threads, which then
  fails with "memory allocation failure". The worker that Axis runs on its
  own server takes it from the environment of `axisd`.

Which encoder families a conversion tries first is a setting of Axis, not
of the worker: **Order of encoder families** (`convert.encoder_order`),
such as `nvenc, vaapi, software`. Empty, the default, keeps each conversion
profile's own order, in which every built-in profile tries software first.
With the order set, a worker can be allowed `nvenc,software` and use its GPU
first ([Choose which encoders a conversion tries
first](../docs/11-run-conversions-on-a-worker.md#choose-which-encoders-a-conversion-tries-first)).

On another machine it reaches the disks through a mount of them, at paths
of its own (it finds each disk by its marker). NFS keeps file identities
(the server's inode numbers and times to the nanosecond), so the worker
checks every file as strictly as Axis does. sshfs and SMB/CIFS do not: list
those disks in `AXIS_WORKER_VOLUMES_WITHOUT_FILE_IDENTITY`, and the worker
checks a file there by its size, its time to the second and samples of its
content instead; Axis's own checks on the server do not change. [A worker on
another machine](examples/remote-worker/README.md) is a worked example with
a desktop GPU and rootless Podman: mounts, the token, the proxy, what working
looks like and the messages you may meet.

An encoder that crashes (dies of a signal, rather than giving up on its
input) fails its conversion and pauses its worker: it takes no more work
until you select Resume this worker on the Conversion workers page or restart it. The worker and
Axis must be the same version; a worker of another one is refused and says
so in its log and on the Conversion workers page.

Axis checks every converted file before it places it. By default, the
server makes every measurement of those checks, including a full decode and
a picture comparison, which is heavy work for a small server. To have a
worker make the heavy measurements, set **Where converted files are
checked** (`convert.checks_where`) in **Settings**:

- "On this server" (`server`, default): the server measures, with at most
  `convert.check_threads` threads per decoder and filter (default 2), at the
  lowest CPU and I/O priority.
- "On a worker when one is connected, else on this server" (`worker`): a
  connected worker that has proved the file's disk measures.
  If none is connected, the server measures.
- "Only on a worker: this server does no heavy work" (`worker_only`): only a
  worker measures. If none is connected, the
  conversion waits. This server's own worker does not run at all.

In every mode, the server runs the light checks and decides every check
from the figures. Before it uses a worker's figures, it confirms that they
describe the files on its own disk, by default by reading the whole
converted file once (`convert.confirm_whole_file`). Choosing a worker
trusts it with the figures it measures. [A worker on another
machine](examples/remote-worker/README.md) explains each mode and the trust
it takes.

After every start, Axis holds conversion work (encodes, checks, and sample
measurements, on the server and on workers) until an administrator clicks
**Resume conversion work** on the Conversions or Conversion workers page. This keeps a
server that stopped under the load of a conversion from starting that load
again by itself. Downloads, imports, and scans go on. To turn the hold off,
set `convert.wait_after_start` to off.

### Upgrade order

When you update Axis, update the server first, then its workers. A server
reads what a worker of an earlier release reports. A worker of a later
release can report what an earlier server does not read, and that server
refuses the whole result. For example, a worker that counts the frames of
a DVD title that have the same timestamp as the frame before sends a
result that an earlier server refuses. The worker removes the file it made,
and the title fails when the job's lease runs out, not with the check
that would explain it. The worker's log says that the server may be of an
earlier release. This server's own worker is always of the server's
release.

## The helper programs' sandbox

Axis runs ffprobe on every file it finds, ffmpeg for checks and
conversions, and yt-dlp for YouTube: programs that read files and addresses
someone else made. Each runs in a sandbox that Axis sets up itself, between
starting the program and running it, with no package, helper program,
capability or user namespace:

- no new privileges for the program;
- file system rules (Landlock, a Linux security module): the program opens
  the system's programs and libraries, a few files of `/etc` and `/dev`, and
  what its kind needs, and nothing else. Media reach it as files Axis opened
  (a DVD's VOB files too, which the DVD reader may open again, and nothing
  beside them). ffprobe writes nothing; an encode writes its own scratch
  folder; the assembly of a DVD title writes only the file Axis opened for
  it; yt-dlp writes the video's folder and its cache;
- a system-call filter (seccomp): no debugging of other processes, no mounts,
  kernel modules, keys, BPF or io_uring, no new namespaces, no change to a
  file's mode, owner, extended attributes, times or inode flags, no change to
  the limits or priority of another process, no leaving its process group,
  no signal to Axis (ffprobe and ffmpeg signal nothing but themselves), no
  memory file that could be run, no system call newer than the filter, and
  no socket at all except for yt-dlp, which makes only TCP and UDP sockets
  over IP;
- where the kernel's Landlock is new enough: yt-dlp connects only to ports
  443 and 80, or to its proxy's port alone, and to DNS (Landlock 4 for TCP,
  10 for UDP), device control calls only to the GPU (5), and no signal or
  abstract socket outside the sandbox (6).

The limits on time, memory, files and output that Axis always set stay.

What plugins start runs in the same sandbox, with profiles of their own: a
plugin's trial load as ffprobe does; the C compiler of the image for plugin
authors writing only a private folder, with no network; and a script of **Run
scripts** writing its home and the folders an administrator lists, reading
the system's files, and making TCP and UDP sockets to any address and port.
A script can be set **unconfined** on the plugin's page: then it has no
sandbox at all, whatever the setting below, and its runs say so
([Run scripts on events](../docs/25-run-scripts-on-events.md#what-a-script-can-reach)).

**The setting.** **Sandbox for helper programs** (`sandbox.mode`) in
**Settings**:

- **Best effort** (`best_effort`, the default): every layer the machine
  offers, and the program runs whatever is missing. The one exception is
  yt-dlp: it reaches the network and runs YouTube's JavaScript, so Axis does
  not run it without the file system rules. YouTube is then held, with a
  notice that says why, until the machine has them or the setting is off.
- **Enforce** (`enforce`): a program is not run while a required layer (no
  new privileges, the file system rules, the system-call filter) is
  missing. Nothing is probed, converted or fetched from YouTube until the
  machine has them; a notice under **Needs attention** says so.
- **Off** (`off`): no sandbox, only the limits. yt-dlp runs too. The
  **Helper programs** page shows this as a warning.

A worker has its own: `AXIS_WORKER_SANDBOX` (`sandbox` in its file), with the
same three values and the same default. The **Conversion workers** page
shows what each worker applies.

**What you need.** Linux 5.13 or later with Landlock switched on, which
every current distribution's kernel is (`cat /sys/kernel/security/lsm` lists
`landlock`), and a container runtime whose seccomp profile allows the three
Landlock calls (`landlock_create_ruleset`, `landlock_add_rule`,
`landlock_restrict_self`). Recent Docker, containerd and Podman profiles
allow them. The filter itself needs nothing: every runtime's default profile
lets a process add its own. Landlock needs no capability, so it works with
`--cap-drop=ALL`, a read-only root, rootless Podman and Kubernetes'
`RuntimeDefault` profile, provided that profile allows the three calls.

**How to check.** At start, Axis and each worker log one line, a warning
when a required layer is missing:

```
helper programs' sandbox: best effort (Landlock ABI 6); applied: no new privileges, the file system rules (Landlock), ...
```

**System, Health, Helper programs** shows the same, layer by layer, with
the reason for each one missing, and what each program may do.

**When a layer is missing.** The page and the log say why:

- "not in this kernel (ENOSYS ...)": the kernel is older than 5.13 or
  built without Landlock. Upgrade the kernel, or run Axis on a machine that
  has it.
- "switched off when it started (EOPNOTSUPP ...)": add `landlock` to the
  kernel's `lsm=` boot parameter (keep the others it lists).
- "refused by the container's seccomp profile", with the error (ENOSYS or
  EPERM): the container runtime's seccomp profile does not know the Landlock
  calls. Some runtimes answer an unknown call ENOSYS, as a kernel without it
  would, so when Axis cannot tell the two apart (it runs under a filter and
  cannot read `/sys/kernel/security/lsm`), it says "refused by the
  container's seccomp profile or not in this kernel". Run `cat
  /sys/kernel/security/lsm` on the host: if it lists `landlock`, the
  profile is the cause. Upgrade the runtime, or give the container a profile
  that allows the calls (Docker and Podman: `--security-opt
  seccomp=PROFILE.json`, the runtime's own default with the three calls
  added; Kubernetes: a `Localhost` seccomp profile). Do not use
  `seccomp=unconfined` for this: it removes the runtime's own filter.

Until then, best effort runs ffprobe and ffmpeg with what there is, and
says so, and holds YouTube. Enforce runs none of them.

**A GPU.** An encode with NVENC or VA-API may also open the render nodes
of `/dev/dri` (not the card nodes) and the NVIDIA device nodes, and read
what the drivers read: the GPU's own folder of `/sys`, NVIDIA's entries of
`/proc` and `/sys`, and the lists of devices, modules and PCI devices. It
may make a local socket, which NVIDIA's library needs to look for its MPS
server, but not connect it. Nothing else changes for it: not `/proc` or
`/sys` whole, no network. A software encode never sees the GPU. If a
hardware encoder stops working under the sandbox, the worker's capability
check, which runs under the same sandbox, finds it not usable and the
**Conversion workers** page says why; `AXIS_WORKER_SANDBOX=off` on that
worker shows whether the sandbox is the cause. Report what the driver
needed. NVIDIA's MPS server is not reachable from the sandbox, so a CUDA
client cannot use it.

**What the sandbox does not stop.** A program that a crafted file or page
takes over can still do these things:

- yt-dlp may connect to ports 443 and 80 (or the proxy's port) and to DNS
  on any address: the internet, your own network, a reverse proxy, and in a
  cloud Kubernetes cluster the metadata address 169.254.169.254. Set
  **Proxy for YouTube**, and give Axis an egress NetworkPolicy that blocks
  the metadata address. Where Landlock is older than version 4, yt-dlp may
  connect to any TCP port, and older than 10, to any UDP port.
- yt-dlp's cache is written by each run and read by the next, so a run that
  was taken over can leave code there for the next one. The next run is
  sandboxed the same way.
- yt-dlp and a GPU encode read parts of `/proc`: yt-dlp sees the process
  list, the command lines and the network tables. No helper reads another
  process's memory or environment.
- Where Landlock is older than version 6, yt-dlp may signal programs of
  Axis's user other than Axis itself, and reach abstract sockets; older than
  9, it is the filter alone that keeps it from local sockets.
- A system call that a kernel adds later is refused as "not here" until the
  filter knows it, which a program takes as an older kernel.
- A program may still use as much processor time and memory as its limits
  allow, and fill its own scratch folder.

**Not dumpable.** `axisd` and `axis-worker` make themselves not dumpable
when they start, as `axis-portal` does: no other process of their user,
a helper program among them, can trace them or read their memory,
environment or descriptors in `/proc`. That also means the kernel writes no
core dump of them. To keep core dumps, see
[When a program crashes](#when-a-program-crashes).

What has run: the sandbox's own tests and every test that runs a helper,
with the sandbox enforced, on Linux 7.2 (Landlock 10) outside a container,
including NVENC and VA-API test encodes (`make check-hwenc`). Not run: a real
YouTube fetch, Docker's and Kubernetes' default profiles, an older kernel
and ARM64.

## The API

Axis has an API for agents and scripts, off by default. It is served on a
listener of its own and nowhere else:

- `api_listen_port` in `[server]`, or `AXIS_API_LISTEN_PORT`: its port.
  0, the default, starts no API listener. It must differ from the main
  listener's port and the request portal's.
- `api_listen_host`, or `AXIS_API_LISTEN_HOST`: the address it binds.
  Unset, the main listener's.

The main listener answers every other path under `/api/` with 404
`other-listener`, so a token is never accepted on it. Tokens are made on
**System**, **API access**, by an administrator, and act as that
administrator; the steps are in
[Let an agent or a script drive Axis](../docs/35-drive-axis-from-an-agent-or-script.md).

The API has had no independent security review. Publish its port to your
home network or a VPN only, never to the internet, and do not put it behind
the proxy that serves the request portal.


The request portal (`axis-portal`) is a separate program for people who are
not administrators. They log in to it, look for a title, ask for it, and see
what became of the request. It is optional. An example that you start as it
is published runs no portal, and the daemon has no portal listener.

The portal, the portal API and the requester role had a security review.
Automated reviewers made it, and no person or firm outside the project has
reviewed it. [The security review](#the-security-review) says what it
covered and what it left. Put the portal behind a reverse proxy with HTTPS,
keep its token secret, and keep Axis's main port off the internet.

[Let other people ask for titles](../docs/20-let-other-people-ask-for-titles.md#set-up-the-request-portal-administrators)
has the steps in order, from the requester account to the login page.

### What runs where

| Piece | Where it runs | What it holds |
| --- | --- | --- |
| `axisd` | The daemon's container, as before | Everything: the accounts, the requests, the library |
| The portal API | A second listener of `axisd`, off by default | Eleven operations for a portal, and nothing else: no page, no login form, no other API |
| `axis-portal` | A container of its own, from the same image with another entry point | Its token. No database address, no media, no volume |
| The reverse proxy | In front of the portal | The TLS certificate |

To switch the portal API on, set these three settings of the daemon and
restart Axis:

| Setting | What it is |
| --- | --- |
| `AXIS_PORTAL_LISTEN_PORT` | The port of the portal API. The examples use 7801. The main port never answers the portal API. |
| `AXIS_PORTAL_LISTEN_HOST` | The address that Axis has on the network it shares with the portal, so that nothing else reaches that port. |
| `AXIS_PORTAL_PEERS` | The portal's addresses: IP addresses and CIDR ranges, separated by commas. Host names are not accepted. |

`AXIS_PORTAL_PEERS` (`portal_peers` in the `[server]` section of the
configuration file) means two things at the same time:

- The portal API answers a connection from one of these addresses, and from
  no other. From any other address the answer is 403, before Axis looks at
  the token. While the list is empty, the portal API answers 503 to
  everyone. Axis says so in its log when it starts, and the **Request
  portal** page says so too.
- Nobody logs in to Axis itself from one of these addresses. Axis refuses
  the login when the connection comes from a listed address, when a trusted
  proxy names a listed address as the client, and when `X-Forwarded-For`
  names a listed address anywhere, whoever sent the header. The answer is
  the one for a wrong password. See
  [If the portal is taken over](#if-the-portal-is-taken-over).

Axis reads every address in `X-Forwarded-For` for this rule, not only the
client that its trusted proxies arrive at. A sender can add addresses in
front of the one that its proxy writes, and can remove none. So a login
that the portal's container sends through a proxy carries the portal's
address whatever else it carries, also through a proxy that adds to the
header instead of replacing it. The only login that an invented address can
stop is the sender's own.

The rule reads `X-Forwarded-For` and no other header, and in it only an
entry that is an address by itself. An entry with a port
(`172.30.2.3:51234`, `[2001:db8::7]:443`) says nothing to the rule, and the
`Forwarded` header (RFC 7239) is not read at all. The proxies of the
examples write bare addresses in `X-Forwarded-For`. If your proxy writes
ports, or sends `Forwarded` only, the rule sees the address of the
connection and nothing else: set the proxy to write `X-Forwarded-For` with
bare addresses.

Two more refusals belong to the same rule. Both apply only while
`AXIS_PORTAL_PEERS` is set:

- A login that came from, or by way of, an IPv6 link-local address
  (`fe80::/10`) is refused. An interface gives itself such an address, the
  portal's container has one unless IPv6 is switched off in it, and no list
  can name it. A link-local address is never the browser of an
  administrator who reaches Axis through a proxy from elsewhere. If you
  reach Axis directly over a link-local address, use another address.
- While a host name in `AXIS_TRUSTED_PROXIES` has no address (Axis has not
  looked it up yet, or the lookup fails), a login that arrives with
  `X-Forwarded-For` from an address that is not a trusted proxy is refused.
  That address can be the proxy, and Axis cannot check whom it forwards
  for. After a start this lasts until the first lookup is done, usually
  less than a second. A login without the header, directly to Axis, is not
  affected. If the name never gets an address, every login through the
  proxy is refused for as long as that lasts: write the proxy's address in
  `AXIS_TRUSTED_PROXIES` in place of its name, and restart Axis.

Write the portal's own addresses, on every network that the portal has, and
nothing wider:

- A range is as wide as you write it. One IPv6 address is one address, not
  its /64. An IPv4-mapped IPv6 address counts as its IPv4 address. If the
  portal has an IPv4 and an IPv6 address, list both.
- An IPv6 link-local address cannot be listed in a useful way, because the
  portal gets a new one with each new interface. Switch IPv6 off in the
  portal's container instead, as the Compose and Quadlet examples do
  (`net.ipv6.conf.all.disable_ipv6=1` and
  `net.ipv6.conf.default.disable_ipv6=1`), and give the portal's networks no
  IPv6 subnet. On a dual-stack Kubernetes cluster, the portal's pods need a
  range of their own in each family, and both ranges belong in the list.
- Never list an address that is also in `AXIS_TRUSTED_PROXIES`. A login that
  arrives from an address in both lists is refused, whoever it is forwarded
  for. Axis warns about the overlap in its log when it starts, if the
  trusted proxies are written as addresses. If they are written as host
  names, Axis cannot know at the start, and says it under **Needs
  attention** once the names have their addresses.
- Nothing is learned and nothing expires. The list holds until you change
  the setting and restart Axis.

The portal's own settings all begin with `AXIS_PORTAL_`:

| Setting | What it is |
| --- | --- |
| `AXIS_PORTAL_URL` | The daemon's portal listener, such as `http://axis:7801` |
| `AXIS_PORTAL_TOKEN_FILE` | The file that holds the portal's token |
| `AXIS_PORTAL_TRUSTED_PROXIES` | The reverse proxy in front of the portal |
| `AXIS_PORTAL_WEB_LISTEN_HOST`, `AXIS_PORTAL_WEB_LISTEN_PORT` | Where the portal serves its pages (`127.0.0.1` and 7802; `0.0.0.0` in a container) |
| `AXIS_PORTAL_ALLOW_INSECURE_HTTP` | Allows plain HTTP to a daemon that is not on the same machine |
| `AXIS_PORTAL_CA_FILE` | Certificate authorities for an `https` daemon address |
| `AXIS_PORTAL_LOG_DIR` | A folder for the portal's own log files; not set by default, and then the portal writes no file ([The request portal's log files](#the-request-portals-log-files)) |
| `AXIS_PORTAL_LOG_MAX_SIZE`, `AXIS_PORTAL_LOG_KEEP`, `AXIS_PORTAL_LOG_MAX_TOTAL`, `AXIS_PORTAL_LOG_ACCESS_ROUTINE` | The rotation and what `access.log` leaves out, as the daemon's `AXIS_LOG_MAX_SIZE`, `AXIS_LOG_KEEP`, `AXIS_LOG_MAX_TOTAL` and `AXIS_LOG_ACCESS_ROUTINE` |

The portal refuses to start with a setting it does not know, and names it.
`/usr/share/axis/axis-portal.conf.example` in the image lists every setting.
`AXIS_PORTAL_LISTEN_PORT` and `AXIS_PORTAL_LISTEN_HOST` are the daemon's
settings: the portal refuses to start when it finds them in its own
environment. `AXIS_PORTAL_PEERS` is the daemon's setting too: give it to the
daemon only.

### The networks

Each example that has the portal builds the same layout:

- The reverse proxy reaches the portal and, on another network, Axis. The
  portal is the only Axis service that the proxy for the portal's host name
  reaches.
- The portal and the daemon share a network that holds those two alone.
- The portal is not on PostgreSQL's network or on any download client's
  network, and it has no media mount.
- In the Compose and Quadlet examples, the portal's networks are internal:
  they have no way out. Leaving a container off a network is not enough. A
  container on an ordinary network can reach the other networks of the same
  host by address, even when no name resolves. With Podman, a portal on
  ordinary networks can open PostgreSQL's port that way. Do not remove
  `internal` from the portal's networks.
- The daemon's main port stays where it was. It is not published through the
  portal's host name.

The portal sends its token and every requester's password to the daemon over
plain HTTP on that shared network. That is why the network holds only those
two. If the portal and the daemon are on different machines, give
`AXIS_PORTAL_URL` an `https` address. The portal verifies the certificate,
and refuses plain HTTP to another machine unless you set
`AXIS_PORTAL_ALLOW_INSECURE_HTTP`.

What the portal's container can reach differs by example:

| Example | The portal reaches | How |
| --- | --- | --- |
| [Traefik, Compose](examples/traefik/README.md#the-request-portal) | The daemon's portal port, and Traefik's ports, where every request from the portal's address gets 403 | The portal's two networks are internal, and the portal has a fixed address on each. The portal API listens on the daemon's address on the shared network. The main port listens on the daemon's address on Traefik's network, so nothing answers it on a network that the portal is on. The portal shares a network with Traefik, and Traefik routes to Axis: a router refuses the portal's address whatever it asks for, and `AXIS_PORTAL_PEERS` holds the portal's address on both networks, so Axis refuses a login that Traefik forwards for the portal. |
| [Kubernetes](examples/kubernetes/README.md#the-request-portal) | The daemon's portal port and the cluster's DNS only, if your network plugin enforces NetworkPolicy | A NetworkPolicy allows that port and nothing else. `AXIS_PORTAL_PEERS` is the range that the portal's pods have addresses in, which your network plugin must give them. Without enforced policies, the portal's pod reaches every pod: Axis still refuses a login from the portal's range directly, and through the ingress controller where the controller sees the pod's own address (not through the controller's Service, whose cluster address kube-proxy rewrites to the node's: see the example's README). |
| [Podman Quadlet](examples/quadlet/README.md#the-request-portal) | The daemon's portal port and its main port | The shared network is internal, so the portal reaches the daemon and nothing else. The portal API listens on the daemon's address on that network. The main port listens on every address, so the portal's container can open the login page, the static files and the probes of Axis. `AXIS_PORTAL_PEERS` holds the portal's address, so a login from it is refused. This example cannot close the main port to the portal: see its README. |

The minimal and full-stack Compose examples and the run commands have no
reverse proxy with TLS, so they have no portal. Use the Traefik example.

In every layout, check one more path: **a reverse proxy that reaches both the
portal and Axis.** A proxy routes by host name, not by where a request comes
from. If the portal's container can open a connection to the proxy that
serves Axis, it can ask that proxy for the host name of Axis. Close that path
at the proxy, as the Traefik example does, and list in `AXIS_PORTAL_PEERS`
the address that the proxy sees the portal at. Or use a second proxy for the
portal that has no route to Axis.

### The token

1. In Axis, open **System**, then **Access and network**, then **Request
   portal**, and select **Make a token**. Axis shows the token once.
2. Put the token in a file that only the portal's user can read, and give
   the file to the portal as a container secret. Each example says where.
   Never put the token in a command line, a compose file or an address.

To replace a token, make a second one, restart the portal with it, and then
select **Revoke this token** on the first. Up to four tokens can be active.
A revoked token is refused from the portal's next request. When the portal
starts with a new token, everyone who is logged in to the portal logs in
again.

### The proxy in front of the portal

Publish the portal only through a reverse proxy that terminates TLS. The
portal serves a login only when it knows that the request came over HTTPS.
The proxy must do what the portal cannot:

- Redirect plain HTTP to HTTPS.
- Send HSTS (`Strict-Transport-Security`). The portal sends it too, but only
  on answers that it gives itself.
- Limit the size of a request before it is read. The portal takes at most
  64 KiB.
- Limit the time for a request's head and body. The portal cannot time a
  slow sender.
- Limit the connections and the requests of one address.
- Send `X-Forwarded-For`, `X-Forwarded-Proto` and `X-Forwarded-Host`, and
  discard the ones a client sent.

Give the portal a host name of its own. Do not publish it as a path under
the host name of Axis, and do not let the proxy decide by the path.

List the proxy in `AXIS_PORTAL_TRUSTED_PROXIES`. The rules are those of
`AXIS_TRUSTED_PROXIES` ([Behind a proxy](#behind-a-proxy)): addresses,
ranges and host names, and never a whole network. If the proxy is not
listed:

- Nobody can log in. The portal does not know that a request came over
  HTTPS, so it serves a page that says "This portal answers over HTTPS only"
  and no login form.
- Every client has the proxy's address, so all of them share one login
  throttle.
- The portal's log says once that forwarded headers came from an address
  that is not trusted, and names the address. If that address is your proxy,
  list it.

### Hardening

Run the portal as each example does:

- A read-only root filesystem, no volume and no writable directory. The
  portal writes no file, unless you give it a folder for its own log files
  ([The request portal's log files](#the-request-portals-log-files)): then
  that one volume, and nothing else, is writable.
- No Linux capability, no new privileges, a user that is not root (any user
  id works), and a limit on processes and memory.
- One secret, the token, as a file.

At start, the portal also sets no-new-privileges for itself and makes itself
not dumpable, so it leaves no core file and another process of the same user
cannot read its memory.

The image is the same one that runs `axisd`. The portal's container
therefore also holds `ffmpeg`, Python, Node.js and `yt-dlp`, which the
portal never runs. There is no smaller image for the portal.

### The request portal's log files

By default the portal writes no file: its log goes to standard error, which
the container runtime keeps. To keep its log in files of its own, as `axisd`
does ([Log files](#log-files)), set `AXIS_PORTAL_LOG_DIR` to a folder and
give the container a volume there. Each example has the lines to uncomment:

| Example | The lines |
| --- | --- |
| [Traefik, Compose](examples/traefik/compose.portal.yaml) | `volumes: - portal-logs:/var/log/axis-portal` on the service `portal`, `AXIS_PORTAL_LOG_DIR: /var/log/axis-portal`, and the volume `portal-logs` at the end of the file |
| [Kubernetes](examples/kubernetes/portal.yaml) | The variable `AXIS_PORTAL_LOG_DIR`, the volume mount `logs` and the volume `logs` (an `emptyDir`; use a PersistentVolumeClaim to keep the files) |
| [Podman Quadlet](examples/quadlet/axis-portal.container) | `Environment=AXIS_PORTAL_LOG_DIR=/var/log/axis-portal` and `Volume=axis-portal-logs:/var/log/axis-portal:U` |

The image has `/var/log/axis-portal`, owned by user 1000 and group 0 with
mode 0770, so a new named volume mounted there can be written by the
portal's user. The portal writes two files there and rotates them itself:

| File | What it holds |
| --- | --- |
| `axis.log` | Every line of the portal's log, in the same format as standard error |
| `access.log` | One line for each request to the portal |

A line of the portal's `access.log` has the fields of the daemon's
`access.log`:

    2026-11-18T11:06:40.123Z made-up-requester 192.0.2.10 GET /search 200 5120 12

The user is the account that is logged in, by the name the daemon gave for
the session, and `-` before the daemon has said who it is (a visit without a
session, or a login that failed). The client's address is the one your
proxy forwards for when the proxy is in `AXIS_PORTAL_TRUSTED_PROXIES`, and
the connection's otherwise. A line never holds a password, the token, a
cookie, a CSRF token, a header, a form or a query string: a search is
written as `/search`, without what was searched for. By default the
stylesheet and the probe `/healthz` are left out while they succeed;
`AXIS_PORTAL_LOG_ACCESS_ROUTINE=true` logs them too.

`AXIS_PORTAL_LOG_MAX_SIZE`, `AXIS_PORTAL_LOG_KEEP` and
`AXIS_PORTAL_LOG_MAX_TOTAL` work as the daemon's settings without `PORTAL_`
do, with the same defaults (10 MiB, 10 rotated files, 500 MiB in all). The
portal makes the folder when it is missing (mode 0750), refuses one that
every user may write, and never writes through a symbolic link at a log
file's name. If the folder can't be written, the portal says so once on
standard error and goes on without the files.

The folder is the portal's alone. The daemon does not read it, and the
**Log files** page of Axis does not list these files: read them where the
portal writes them, for example `docker compose exec portal tail -f
/var/log/axis-portal/access.log`. Before you share them, read them: they
name the requesters who logged in and the addresses they came from.

### If the portal is taken over

Someone who controls the portal's container holds its token and sees every
password and session that passes through it from then on.

That person can:

- Act as each requester who logs in or uses the portal while it is held,
  within that requester's limits.
- Try passwords of requester accounts, at the daemon's pace: five free
  failures for a username, and 30 failures an hour over all names.
- Ask for titles for those requesters, up to each person's quota and up to
  the daily limit for the portal (30 by default). Each request waits for an
  administrator unless that person is approved automatically.
- Search for titles, up to 30 searches a minute. Searches for books are held
  to less: the part of the details provider's questions that all people who
  are not administrators share.
- Show requesters false pages, and stop the portal.

That person cannot:

- Read the database, the media, the configuration or any key of an indexer,
  a download client or a provider. None of them is in the container.
- Act as an administrator or an ordinary user, or open any page of Axis
  through the portal API.
- Read, download or send a book, or learn that Axis holds a file of one, its
  format or where it came from. The portal API has no operation for it, for
  any account.
- Approve a request, choose a folder or a quality profile, or change or
  delete a file, a title, a download, an account or a setting.
- Act for a requester who does not use the portal while it is held. The
  token by itself acts as no one.

Two rules follow for you:

- **Never type an administrator's password into the portal.** The portal's
  login accepts requesters only.
- **Nobody logs in to Axis from the portal's addresses.** Axis refuses a
  login at its own login page, and the first setup, when the connection
  comes from an address in `AXIS_PORTAL_PEERS`, or `X-Forwarded-For` names
  such an address anywhere. It answers as it answers a wrong password,
  checks no password, and counts no failure. A session that exists is not
  affected. So an administrator's password that reached a portal in the
  wrong hands cannot be used from where the portal is. The rule does not
  depend on what the portal does, and a restart of Axis does not end it.

The answer is that of a wrong password, but the portal's holder can still
tell that the address is refused: a refused login is answered sooner than a
checked one, because no password is checked, and a refused setup never turns
into "Too many failed attempts" as wrong setup tokens do. Neither says
anything about a password or a token.

#### If Axis refuses your own login after you set the portal up

If your browser reaches Axis from an address in `AXIS_PORTAL_PEERS`, Axis
refuses your login too, with the message for a wrong password. This happens
when the list is wider than the portal, or when the portal and your browser
reach Axis from the same address, for example through one gateway. The same
answer has two more causes, both described under
[What runs where](#what-runs-where): your login reached Axis from or by way
of an IPv6 link-local address, or it arrived through a reverse proxy whose
host name in `AXIS_TRUSTED_PROXIES` has no address at the moment.

To find out, look at the log of Axis for a line that begins with
`audit: login refused:`. The line says which of these it was, and names the
address and the setting. Axis writes one such line, and then one a minute at
most. The **Request portal** page shows when Axis last refused a login for
one of these reasons, if you still have a session.

To get back in, do one of these:

- Reach Axis from an address that is not in the list, and not over a
  link-local address.
- If the log names the proxy's host name, wait a few seconds and try again.
  If the name still has no address (the service was renamed, the runtime's
  name server fails, a headless Service has no endpoints), write the
  proxy's address in `AXIS_TRUSTED_PROXIES` in place of its name, and
  restart Axis. That works in every example. Where Axis publishes a port of
  its own, you can also log in there, without the proxy. In the Traefik
  example Axis publishes no port, so there is no such way.
- Correct `AXIS_PORTAL_PEERS` (or `portal_peers` in the configuration file)
  so that it holds the portal's own addresses only, and restart Axis. The
  setting is in the configuration, so you never need to change the database.

If you think the portal was taken over: revoke its token on the **Request
portal** page, set new passwords for the requesters, and look at the
**Requests** page for requests that nobody made.

Under **Needs attention**, Axis shows a notice when the portal reached its
limit of failed logins in an hour or its limit of requests in a day. The
**Request portal** page shows where both limits stand.

### What was run, and what was not

- `make check-container` starts the portal from the image, read-only,
  without a capability, a volume or a tmpfs, as a user id that the image
  does not know, and logs in and asks for a title through it.
- `make check-examples` starts the Traefik example with the portal, logs in
  through Traefik over HTTPS, asks for a title, and tries the database and
  the daemon's main port from the portal's container, by name and by
  address. From the portal's container it also posts the administrator's
  correct password to Traefik with the host name of Axis: Traefik answers
  403 and no session is made. It tries the same by way of the host's
  address on each of the portal's networks, at four starts of Traefik: no
  connection is made. A login that Traefik does forward, for an
  address that the check adds to `AXIS_PORTAL_PEERS`, is refused by Axis.
  The portal's container has no IPv6 address but loopback's, and cannot
  make an IPv6 connection to Traefik. With the portal's container stopped,
  Traefik still refuses the portal's address.
- Before IPv6 was switched off in the portal's container, the same check
  showed the reason: over an IPv6 link-local address, from the portal's
  container, the administrator's password opened a session through Traefik,
  and Axis recorded Traefik's own address as the client. With IPv6 left on
  and the other two barriers in place, Traefik answered that connection 403.
  That the daemon refuses such a login is shown by its tests only.
- It starts the Quadlet example with the portal too, without a reverse
  proxy: it sends one request as the proxy would, and tries the database
  from the portal's container. From the portal's container it posts the
  administrator's correct password to the daemon's main port, which is open
  there: Axis answers as for a wrong password, makes no session, and writes
  the reason to its log. The portal's container has no IPv6 address there
  either.
- These checks ran with rootless Podman. With rootless Podman, a request
  through a published port arrives in the container from one of the
  container's own addresses, and to that same address. For a container on
  two networks, Podman picks the address each time the container starts
  (measured with Podman 5.8: either address, in two and three starts of
  five), and no setting in a Compose file or a Quadlet unit chooses it. Two
  things follow. The Quadlet example cannot bind the daemon's main port to
  one address, because connections through the published port are then
  reset when Podman picks the other. And in the Traefik example, the portal
  answers 503 to every visit through the published port when Podman picks
  Traefik's address on the portal's network, until the Traefik container
  starts again: the portal is then told that the visitor is its own proxy.
  So do not run the Traefik example's portal for other people with rootless
  Podman and published ports. A system-wide Podman was not tried. Docker 29
  was tried once, by hand, for the portal's ways to Traefik only (the
  Traefik example's README, "What the address rule covers").
- The Kubernetes example, with the portal, was applied once, by hand, to a
  kind cluster of one node with Calico 3.33.1 and Traefik 3.6 (rootless
  Podman, 2026-11-28; the example's README, "What was run, and what was
  not"). Every pod became ready, and a requester logged in at the portal
  through Traefik. The NetworkPolicies held: from the portal's pod, only the
  daemon's port 7801 and the cluster's DNS answered, and the daemon's main
  port, PostgreSQL, Traefik, the node and the internet did not; from other
  namespaces, nothing of Axis answered but what the ingress controller's
  namespace may reach. Calico's pool annotation was tried. The
  administrator's password, from a pod in the portal's range, was refused
  at the daemon and through Traefik's pod address, and was taken through
  Traefik's Service, whose cluster address kube-proxy rewrites to the
  node's. Over IPv6 link-local, the portal's pod reached the kubelet and the
  API server on its node. After the run, the daemon's two Services are
  headless (through a cluster address the daemon saw the node and answered
  the portal 403), and the README gives Calico's pool and says what the
  namespace's Pod Security level refuses. Not run: more than one node,
  Cilium, another ingress controller, a dual-stack cluster, and the worker.
- Docker has not been run for any example. A certificate from a real
  certificate authority has not been used: the checks use Traefik's own
  default certificate.
- Nobody outside the project has reviewed the portal. See
  [The security review](#the-security-review).

### The security review

The request portal, the portal API and the requester role had a security
review. It was made in two halves, both on 2026-11-28, by automated
reviewers: AI agent sessions that wrote none of the code, and were given only
what an attacker or an operator would have. No outside person or firm has
reviewed it. Read the result for what it is: a careful search by reviewers
who did not write the code, not a guarantee.

#### What the review covered

- A reading of the portal's code, the portal API and the requester role.
  It found six problems: one that blocked the review, two that should be
  fixed, and three minor ones. All six are fixed, each with tests.
- A live attack on a running stack, with a requester account: the login,
  sessions, forms, the quotas, and the pages and what they show to a
  requester. It found nothing.
- A live attack with the portal's container and its token: the portal API,
  its scope and its budgets. It found nothing.
- Every row of the table in
  [If the portal is taken over](#if-the-portal-is-taken-over), tried in
  both directions: what a taken-over portal can do held to the table, and
  what the table says it cannot do, it could not.
- The Kubernetes NetworkPolicies, exercised on a one-node kind cluster.

#### What the review left

- The background fetch of a poster from a details provider was not watched
  leaving the daemon, because none was configured. The ways to aim it were
  closed, and the code was read.
- The real clocks were not waited out: the 30 minutes of a login form, and
  the 30 days of idle time and the 90 days of a remembered browser. The
  time binding of the form's token was checked by altering the time.
- A poster served from the art page was not tried, because the test
  library had no artwork.
- The portal program's own budget of 240 calls a minute was not measured.
  The daemon's budget for each person was.
- IPv6 and link-local addresses, and a reverse proxy that is set up wrongly.
- Browser headers beyond `Origin`, `Cookie` and `Sec-Fetch-Site`.
- A cluster of more than one node, other network plugins and other
  ingress controllers.
- Denial of service by volume, beyond the budgets that were tested.
- The review of a person.

#### Changed since the review

- The answers of the portal API carry two more members, `looks_from` and
  `looks_by` (`home-release-date`): on the answer of `title` for a movie,
  and on an approved movie's request. They say from which day Axis looks for
  a movie that is not out yet, and why that day. They carry a date and one
  word of a fixed list, nothing of the library. The portal reads them as
  strictly as the other members: both or neither, a day of the calendar,
  and only where they belong. A portal from before this change refuses an
  answer that holds them, so run the portal from the same image as Axis.
- The portal answers a request and a withdrawal that Axis made with a
  redirect (`303`), to the title's page or to **My requests**, and no
  longer with a page (`portal-post-redirect`). A browser that loads that
  page again later, as a phone does when it reopens a tab that it unloaded
  in the background, no longer sends the post again. To show what Axis
  answered on that page, the portal keeps the answer in memory for the
  session that posted it, by title, for at most five minutes and at most
  1,024 answers, and the page shows it once. A logout, or a session that
  Axis no longer knows, drops what its posts answered. The redirect's
  address holds the title's number and nothing else. A refusal still
  answers the post with its own page.

- The portal and its API know books, while the Books module is on
  (`add-books-module`, stage 7). No operation was added: there are eleven, and
  none reads or gives out a book. The members `books`, `subtitle`, `authors`,
  `series` and `holds` are new, and the kind `book`. `books` is what a portal
  sends to say that it knows books, and in the answers of `whoami` and
  `request` it is the person's limit for them. The others describe a book:
  its subtitle, its authors, its first series with its place in it, and
  whether it holds several books or is a part of one, each a text of at most
  200 characters. `looks_from` of a book can be a month or a year. An answer
  never says an ISBN, an edition, a language, a publisher, a provider, a
  format, a folder, a file, a release, a source, or why a request waits. The
  portal reads these members as strictly as the others, refuses a text that
  is longer than Axis cuts it to, and shows each as text. A portal from before
  this change keeps working with a newer Axis, and shows no books; so does
  this portal with an older Axis.
- A search for books, and the page of a book, ask the details provider in the
  name of the person who is logged in, within the part of its questions that
  people who are not administrators share. A cover is asked for by the title's
  number alone. For the portal, Axis fetches a cover only from the image host
  that it has for the provider, follows no redirect, and sends no key.
- A search that a limit refuses is answered with the search page, which keeps
  what the person typed and says when to try again, and no longer with a page
  of its own.
- An automated reviewer, an AI agent session that wrote none of the code,
  reviewed books in the portal on 2026-12-23, by reading and by tests of its
  own against a copy of the daemon and the portal. No person has reviewed
  them. The review did not cover fuzzing, a container build, another
  compiler, a real browser or a real provider. It found nothing by which
  somebody without an account reaches a book, and six smaller things. Five
  are mended, and the last point of this list describes the sixth: at most two of the API's four threads wait
  for a book's record at once, so one person's reloads cannot make others
  wait; a page of a book that a person who is not an administrator opens no
  longer makes the refresh job ask a provider about it; a title that an
  answer may not name is a 404 at once, as a number never given is; a search
  of books that the share refuses no longer uses up the portal's searches for
  movies; and a refusal keeps what was typed.
- After Books is switched off, the portal may still give out a cover that it
  holds, for up to 10 minutes, to a person who is logged in, as it does for a
  movie's poster. The daemon itself answers 404 at once.

#### What still holds

- Put the portal behind a reverse proxy with HTTPS, as
  [The proxy in front of the portal](#the-proxy-in-front-of-the-portal)
  describes.
- Keep the portal's token secret. Whoever has it can do what the table in
  [If the portal is taken over](#if-the-portal-is-taken-over) says.
- Keep Axis's main port off the internet. Only the portal's address
  reaches the portal API's port.
- Keep the advice in [Hardening](#hardening). The review did not replace
  any of it.

## Metrics

Off unless `AXIS_METRICS_TOKEN_FILE` (or `AXIS_METRICS_TOKEN`) names a token
of at least 24 printable characters (`openssl rand -hex 32`). Then
`/metrics` answers in the Prometheus text format, only to a request with
`Authorization: Bearer <token>`, and `401` to every other; without a token
it does not exist (`404`). Each wrong token (a bearer token of the token's
form that is not the token) counts against the client's address, an IPv6
address by its `/64`: after ten, the address waits (2 seconds, doubling up
to 15 minutes) and its wrong tokens are answered `429` with `Retry-After`.
The right token always works, so a scanner beside Prometheus cannot lock it
out, and other addresses are not affected. Any other `Authorization`
header (another scheme, or a forward-auth proxy's own bearer token) is not
counted. Wrong tokens are logged at most once a minute. It reports requests by
status class and their durations, jobs waiting and running by queue,
downloads and imports by state (counts only: no titles, paths or names),
whether the database answered, the database pool's use, and the version.
The pool's use is `axis_database_connections{state="in_use"}` and
`{state="idle"}`, `axis_database_connections_max` (the pool's size),
`axis_database_waiting` (callers waiting for a connection now) and
`axis_database_wait_timeouts_total` (waits for a connection that ran out
since the daemon started). If the pool is often full or waits run out, raise
`AXIS_DATABASE_POOL_SIZE`. The token is the only
protection: keep `/metrics` behind the same TLS as the pages if it crosses
a network, and give Prometheus the token from a file:

```yaml
scrape_configs:
  - job_name: axis
    authorization:
      credentials_file: /etc/prometheus/axis-metrics-token
    static_configs:
      - targets: ["axis:7800"]
```

## Logs

Axis logs to standard error, one line per event, which every container
runtime collects. Each line starts with the time in UTC with milliseconds
(for example `2026-11-27T17:54:06.123Z`), then the level, the domain and the
message. `AXIS_LOG_FORMAT=json` writes each line as a JSON object
with exactly four members, `time`, `level`, `domain` and `message`; the
message is the same text as in the plain format, so the same redaction
applies (database URLs with their password replaced by `****`, tokens and
passwords never written at all).

`AXIS_LOG_LEVEL` sets the level at start. To change the daemon's level while
it runs, for example to debug a problem without a restart, open **Settings**,
find **Log level** under Web interface settings, and choose a level. The change
takes effect at once, and one line in the log says so. Choose **As the
configuration says** to go back to `AXIS_LOG_LEVEL`. The setting applies to
`axisd` only: `axis-worker` and `axis-portal` take their level from their own
configuration.

### Log files

Beside standard error, `axisd` writes its log into files of its own and
rotates them itself, the same under Compose, Kubernetes, Quadlet or a bare
install. The files are in `logs/` in the data directory
(`/var/lib/axis/logs` in the image), or in the folder `AXIS_LOG_DIR` names:

| File | What it holds |
| --- | --- |
| `axis.log` | Every line standard error gets, in the same format |
| `access.log` | One line for each request to the web interface |
| `api.log` | One line for each request of a worker (the worker API) or of the request portal (the portal API) |
| `audit.log` | The lines that begin `audit:`: sign-ins, accounts and settings changed, and what else an account did. They are in `axis.log` too. |

A file that would grow past `AXIS_LOG_MAX_SIZE` (10 MiB) is renamed to
`access.log.1`, the one before to `access.log.2` and so on, and a new file is
begun. Of each log the newest `AXIS_LOG_KEEP` (10) rotated files are kept, of
`audit.log` `AXIS_LOG_KEEP_AUDIT` (20). Then, while the log files add up to
more than `AXIS_LOG_MAX_TOTAL` (500 MiB), the oldest rotated file is removed.
Axis counts and removes only these names and their numbered files, never
another file in the folder.

A line of `access.log` has these fields, separated by one space, `-` for one
that is empty:

    2026-11-18T11:06:40.123Z made-up-admin 192.0.2.10 GET /movies/12 200 5120 12

That is the time the request ended (UTC, milliseconds), the account signed in,
the client's address (the client a [trusted proxy](#behind-a-proxy) forwards
for, else the connection's), the method, the path, the status, the bytes of
the response body and the milliseconds the request took. A line of `api.log`
has one more field after the time, who called: `worker:` and the worker's
name, or `portal:` and the number of the portal's token. A request the client
gave up on before Axis answered has the status `0`. An event stream (the live
updates of the pages) is one line, when it ends, with how long it was open.

With `AXIS_LOG_FORMAT=json` each line is one JSON object with the members
`time`, `caller` (`api.log` only), `user`, `client`, `method`, `path`,
`status`, `bytes` and `ms`, `null` for a field that is empty:

    {"time":"2026-11-18T11:06:40.123Z","user":"made-up-admin","client":"192.0.2.10","method":"GET","path":"/movies/12","status":200,"bytes":5120,"ms":12}

What the lines never hold: a password, a cookie, a CSRF token, an API key or
token, a header, a form or any other request body, or a query string (the
path is written without it). A path that carries a secret, the link a media
player gets (`/play/file/...`), has that part written as `[hidden]`. A
control character, a space, a quote or a backslash in a field is written as
`\xHH`, so a request can't add a line or a field of its own; a field longer
than 1024 bytes (a path) or 128 bytes (a name) is cut and ends with `...`.

By default `access.log` leaves out the requests that would fill it with
nothing to read: static files, the icons a browser asks for, and the probes
`/livez`, `/readyz` and `/healthz`, while they succeed. One of them that
fails is logged. `api.log` leaves out a worker's request for work that was
given nothing to do, which each worker makes every few seconds; one that is
given a job, or fails, is logged. `AXIS_LOG_ACCESS_ROUTINE=true` logs them all.

To read the files, open **System**, **Health**, **Log files** in the web
interface: it lists each file with its size and when it was last written, and
an administrator can download each one. In a container you can also read
them where they are, for example `docker compose exec axis tail -f
/var/lib/axis/logs/access.log`.

Writing a line never waits for the disk: lines are queued in memory and
written by a thread of their own, without an `fsync`. If the folder can't
be created or written, Axis says so once on standard error and under
**Needs attention**, and goes on without the files; its log still goes to
standard error. If the folder is removed while Axis runs, Axis creates it
again. Axis does not write through a symbolic link at a log file's name, and
refuses a folder that every user may write. A crash report goes to standard
error only.

`axis-worker` writes no log files; its log goes to standard error, which the
container runtime keeps. `axis-portal` writes none either unless you give it
a folder: see
[The request portal's log files](#the-request-portals-log-files). The
**Log files** page lists the daemon's files only. The Compose examples cap
what Docker or Podman keeps of each container's standard error with
`logging: driver: json-file` and `max-size`/`max-file`; on Kubernetes the
kubelet rotates it (`containerLogMaxSize`, 10 MiB by default).

### When a program crashes

When `axisd`, `axis-worker` or `axis-portal` dies of a fault (a segmentation
fault, a bus error, an illegal instruction, an arithmetic fault or an abort),
it first writes a report to its log, in the log's format: one line with the
signal, the address, the thread and the build, then one line for each frame
of that thread's stack, as a file and an offset in it:

    ERROR axis: crashed: signal 11 (SIGSEGV) at address 0x10 (nothing is mapped there), in thread pool-7 (id 41); build axisd 1.0.0 (abc1234). ...
    ERROR axis: crash: frame 0: /usr/bin/axisd+0x1a2b3c (the instruction that faulted)
    ERROR axis: crash: frame 1: /usr/lib/x86_64-linux-gnu/libglib-2.0.so.0+0x7dd52

The program then ends as it would have, and a restart policy starts it again.
To turn the offsets in an Axis program into functions and lines, take the
debug files of the same build (`make container-debug` at that commit writes
`axisd.debug`, `axis-worker.debug` and `axis-portal.debug` to
`build/container-debug/`) and run `eu-addr2line -f -i -e axisd.debug
0x1a2b3c`. A thread whose own stack overflowed leaves no report.

The report shows where the program died, not what was in its memory. For
that you need a core dump, and the kernel writes those, not Axis: where they
go is one setting of the host (`kernel.core_pattern`), shared by every
container. To keep core dumps of Axis:

1. On the host, set a pattern that is a path, for example `sysctl -w
   kernel.core_pattern=/var/crash/core.%e.%p.%t`. The kernel opens that path
   inside the container that crashed. A pattern that starts with `|` (apport,
   systemd-coredump) hands the dump to a program on the host instead, and
   what that program does with a container's dump is its own business;
   Ubuntu's apport drops it.
2. Mount a writable directory of the host at that path in the container (the
   examples run with a read-only root, so nothing can be written elsewhere),
   owned by the user Axis runs as.
3. Leave the core size limit unlimited (`ulimits: core: -1` in Compose;
   Docker's default already is, Podman's may not be).
4. Set `AXIS_CORE_DUMPS=1` in the environment of `axisd` and `axis-worker`.
   Without it, each makes itself not dumpable when it starts, so that no
   other process of its user can read its memory, and the kernel writes no
   core dump of a process that is not dumpable. With it, the log says so at
   start. `axis-portal` never writes one.

A core dump holds everything the program had in memory: session secrets, API
keys, the database password. Keep that directory as private as the secrets
directory, and remove dumps when you are done with them. One dump of `axisd`
is some hundreds of megabytes. `gdb /usr/bin/axisd core.axisd.1.1764266045`
with `axisd.debug` beside it reads one.

## Upgrading

Take a [backup](#backing-up-the-database) first, and keep it until the
upgrade has proved itself. Axis applies database migrations when it starts,
and an older Axis refuses to start on a database a newer one has migrated
(its `/readyz` would say not ready), so going back means restoring the backup
into a newly created empty database, as above, and starting the older image. Migration 0057 (seasons and episodes kept per source of numbering) is one-way: it changes the keys of the metadata tables, so an image from before it can't store a season on a database it has migrated. To go back past 0057, restore the backup you took before the upgrade. With a published image: change the tag (or
pull the moving one) and recreate the container. With your own build: `git
pull --recurse-submodules`, `make container`, then recreate. Watch the log
for `applied migration` lines, the `schema check:` line, and `listening on`. A
new PostgreSQL major version needs a dump and restore, not a restart.

Migration 0088 (`schema-check-and-key-indexes`) builds sixteen indexes on
the tables of imports, downloads, conversions, conversion runs, YouTube
videos and requests. Each build blocks writes to its table, not reads, and
the migration holds those locks until its last index is built: about a fifth
of a second in all at 300,000 imports, before Axis starts anything that
writes. Another program that writes to those tables waits as long.

Migration 0095 (plugins) adds eight tables, and triggers on tables that were there. While plugins are off, a trigger reads one small table and does nothing. An image from before it refuses to start on a database that has it.

From migration `20261203162159_migration_names_by_time` on, a migration is named by the UTC time it was made, not by a number. The log and the **Database** page show the schema version as the newest migration's number or time, such as `0101` or `20261203162159`. That first migration changes only the table where Axis records the migrations it applied, so that it can hold a time, and keeps every row as it was. It takes a moment. An image from before it refuses to start on a database that has it, as for any migration: to go back, restore the backup you took before the upgrade.

Recreate the container rather than start the new one beside the old one. A new Axis that starts while the old one runs waits for it, and migrates nothing until it holds the database ([One daemon per database](#one-daemon-per-database)). A daemon built before the single-daemon lock doesn't take the lock, so a newer one does not wait for it: stop it first.

At each start Axis brings its background schedules to what the new version declares (how often each runs, and what it is given), disables a schedule the new version no longer has (it is kept, not deleted, and the log says so), and moves jobs queued by the older version to the queue the new version runs them from. A version can add a job queue: searches for movies and episodes have a queue of their own since `fix-jobs-hunt-findings`, and the EPUB copies of MOBI, AZW and AZW3 books have one (`books.convert`) since the Books module's MOBI converter, the files fetched from a direct source of books have one (`books.fetch`) since the Books module's direct sources, the visits to an IRC channel have one (`books.irc`) since IRC is a source of books, the sends to a Kindle have one (`books.mail`), the comparison of albums' tags and the writing of them have one each (`music.tags_compare` and `music.tags`) since the Music module's Fix tags, and the searches of Soulseek have one (`music.soulseek`); each needs one more database connection, whether you use it or not. If you don't set `pool_size` or `AXIS_DATABASE_POOL_SIZE`, Axis sizes the pool itself: the queues' concurrency added up, plus 2 for the queue itself, plus 4 for the pages, the health checks and the worker API (23 with the defaults). If you set it, it must be at least the concurrency added up plus 2, and 4 more is recommended. A pool set for an earlier version can be too small: Axis then stops at start, before it applies any migration, and says how many connections it needs ("the database pool has 13 connections, but the job queue needs 14"), so the previous image still starts on the same database. Raise the setting, or remove it.

## Backing up the database

Everything Axis keeps is in PostgreSQL (the data volume holds only artwork
that can be fetched again). A dump while the stack runs is consistent:

```sh
docker compose exec -T postgres pg_dump --username axis --format custom axis > axis-$(date +%F).dump
```

Restore only into a database you have just created empty, with Axis stopped:

```sh
docker compose stop axis
docker compose exec postgres dropdb --username axis --force axis
docker compose exec postgres createdb --username axis --owner axis axis
docker compose exec -T postgres pg_restore --username axis --dbname axis --exit-on-error < axis-2026-11-12.dump
docker compose start axis
```

Do not restore with `pg_restore --clean` into the database Axis has used. If
a newer Axis migrated that database after the backup, `--clean` cannot drop
the tables that newer tables refer to, ignores those errors, and leaves the
later data in them. The older Axis then starts on a mixture of the backup and
the later data, without any warning. A database created empty has nothing to
mix with, and `--exit-on-error` stops at the first error instead of going
on.

Copy the dump off the machine. A named volume is not a backup: `down -v`
deletes it. [Back up, restore, and repair the
database](../docs/14-back-up-restore-and-repair-the-database.md) has the full
procedure and what to check afterwards.

### Data checksums

The examples create the database with data checksums
(`POSTGRES_INITDB_ARGS=--data-checksums`), so PostgreSQL notices a page that
the disk damaged instead of reading it. The setting applies only when the
database is first created: an existing install keeps what it has. Check with:

```sh
docker compose exec postgres psql --username axis --dbname axis --command "SHOW data_checksums"
```

If the answer is `off`, you have two options. Dump the database, create a new
one with the new settings, and restore into it (the procedure above). Or stop
PostgreSQL and run `pg_checksums --enable` on its data directory; this has
not been tested for Axis. Checksums catch a damaged page when it is read;
they do not replace a backup. Point-in-time recovery needs WAL archiving,
which the examples do not set up; PostgreSQL's documentation describes it.

## Checking the database

`axisd --check-database` checks that the database and the disks agree:
jobs that no daemon holds or that name a record that is gone, files in a
recycle folder or temporary files in a library folder that no row records,
rows that point at nothing, and disks without their marker. It is read only:
it changes no row and no file, repairs nothing, takes no lock, listens on
nothing, and writes nothing to the container's filesystem, so it runs beside
the daemon that serves and with a read-only root filesystem. Run it in the
daemon's own container, so that it reads the same configuration (the
environment, the configuration file, the secrets from files) and sees the
disks at the same paths:

```sh
docker compose exec axis axisd --check-database          # Compose
kubectl -n axis exec deploy/axisd -- axisd --check-database   # Kubernetes
podman exec axis axisd --check-database                  # Quadlet and the run examples
```

The report goes to standard output, one line for each finding, and the log
to standard error. The exit status says what it found:

| Status | Meaning |
| --- | --- |
| `0` | It looked at everything and found nothing. |
| `1` | It found something; the report lists each finding. |
| `2` | It could not check: no database URL, a database it cannot reach or at another schema version, or a part it could not look at (a disk not mounted, a disk that did not answer within 5 minutes) while the rest held nothing. |

Each statement runs in a read-only transaction of its own and gives up
after 2 seconds behind another session's lock, so a check during a backup or
a `VACUUM FULL` reports that part as not read instead of waiting. A disk is
read only when its marker shows it is the volume, and never through a
symbolic link or into another filesystem. [Check the
database](../docs/14-back-up-restore-and-repair-the-database.md#check-the-database)
lists each kind of finding and what to do about it. The **Database** page
under **System**, **Health** shows the database's health, its server, Axis's
connections and its longest open transaction.

## SELinux

On a host with SELinux enforcing (Fedora, for instance), a bind mount from
your disks is not readable by the container unless it is labelled. Do not
use `:z` on whole disks (it relabels every file on them); add
`label=disable` to the `security_opt` of every service instead.

The secret files are bind mounts too, so the rule is not only for the
services that mount disks. The examples carry a commented
`# - label=disable` under `security_opt` in each service. Uncomment it in
every service, or the service that you miss fails to read its secrets: the
usual sign is `postgres` restarting with `Permission denied` for
`/run/secrets/axis_db_password` in its log, while `axis` stays in the
`Created` state because it waits for a healthy database. Compose has no
option to relabel a secret's mount (`:Z` and `:z` work only on a
`volumes:` entry), so `label=disable` is the one form that fits every
secret.

## The checks

- `make check` runs the unit and daemon tests under the sanitizers.
- `make check-container` (a few minutes, needs Podman and `yq`) builds the
  image, reads `examples/compose/compose.yaml` with `yq` and starts its
  settings as `podman run` options, and checks the hardening, the probes,
  secrets from files, a restart on the same volumes, the worker, another
  user id, and an arbitrary user id with group 0 started before its
  database that becomes ready by itself and creates the first
  administrator from a secret file, and the request portal beside that
  daemon, hardened, with a requester who logs in and asks through it. It
  names everything it creates
  `axis-check-*` and removes it at the end. It does not run a Compose front
  end, so a mistake Compose rejects but `yq` reads would pass it: start an
  example with your own front end once before you rely on it.
- `make check-examples` (`tests/check-examples.sh`; not part of the two above)
  runs the Compose, full-stack, Traefik and Quadlet examples for real with
  Podman, a Compose front end and user systemd, using the local image. In
  each one it adds the first disk and a library folder through the web
  interface, as the examples mount the disk, and scans it. In the Compose
  example it then takes `:ro` off and checks that the marker is written.
  In the Traefik and Quadlet examples it then adds the request portal as
  their READMEs say ([The request portal](#the-request-portal)).
- It pulls public images, names everything `axis-xtest-*`, removes it at the
  end, and skips with a stated reason any part whose prerequisite is missing.
  It does not run the worker of
  [the remote-worker example](examples/remote-worker/README.md), which needs
  two machines and, for two of its three encoders, a GPU. Its `worker` part
  checks what one machine without a GPU can: the `run` script is valid
  shell, `compose config` accepts `compose.yaml` for each encoder, and
  Quadlet's generator accepts `axis-worker.container` in a dry run.
- Every pull request to `main` and every push to it runs these checks and
  `make fuzz` on GitHub (`.github/workflows/checks.yml`), each in a job of
  its own, unless the change holds documents only. There, a part
  of `make check-examples` that is skipped fails the job, because the
  workflow installs every prerequisite.
