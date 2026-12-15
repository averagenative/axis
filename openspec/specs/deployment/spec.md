# deployment Specification

## Purpose
How Axis is packaged and run: a reproducible image that runs without root on a read-only filesystem, a compose example with PostgreSQL where media is mounted read-only, and a check that proves it.
## Requirements
### Requirement: Reproducible image
The project SHALL provide a container build that produces an image containing the daemon, `ffmpeg` and `ffprobe` from a pinned base, with no compiler or development packages in the final image. The image SHALL contain Axis's own plugins, owned by root and writable by nobody else. A second target of the same file SHALL add a compiler for people who write plugins; it SHALL NOT be what a plain build produces. The image SHALL also contain yt-dlp with the Python and JavaScript (Node.js) runtimes it needs, both from the distribution's packages. yt-dlp SHALL be the newest release at the time of the build, or the release the build argument `YTDLP_VERSION` names, fetched over https from yt-dlp's own release location and checked against the checksum list published with that release, and its version SHALL be recorded in the image. That part of the image is not reproducible: two builds of one commit can hold different yt-dlp releases unless `YTDLP_VERSION` pins one.

#### Scenario: Image builds from a clean checkout
- **WHEN** the container build is run on a fresh clone with submodules
- **THEN** it completes without network access beyond the base image, distribution packages and yt-dlp's release location, and the image starts the daemon

#### Scenario: No build tools shipped
- **WHEN** the final image is inspected
- **THEN** it contains no C compiler and no development packages

#### Scenario: The yt-dlp that was taken
- **WHEN** the image is built
- **THEN** the yt-dlp file's SHA-256 is one the release's checksum list names, the build prints its version, and the image holds that version in `/usr/share/axis/yt-dlp.version`

#### Scenario: The target with a compiler
- **WHEN** `make container-plugins` is run
- **THEN** an image of its own name has the compiler and the plugin header, and the usual image still has neither

### Requirement: Unprivileged, read-only operation
The image SHALL run the daemon as a non-root user, SHALL work under an arbitrary user id supplied at run time, and SHALL work with a read-only root filesystem and all capabilities dropped.

#### Scenario: Not root
- **WHEN** the example is started
- **THEN** the daemon process's user id is not 0

#### Scenario: Read-only root
- **WHEN** the container runs with a read-only root filesystem and no added capabilities
- **THEN** the daemon starts and reports healthy

#### Scenario: Different user id
- **WHEN** the container is started with another user id
- **THEN** the daemon starts and reports healthy

### Requirement: Compose example
The project SHALL provide a compose example that starts the daemon and PostgreSQL, keeps database data in a named volume, does not publish the database port, takes the database password from a secret, and mounts media read-only.

#### Scenario: Starts healthy
- **WHEN** the example is started on a machine with a container runtime
- **THEN** both services become healthy and the web interface answers

#### Scenario: Media cannot be written
- **WHEN** the example is running unmodified
- **THEN** a write to any media mount from inside the container fails

#### Scenario: Data survives restart
- **WHEN** the example is stopped and started again
- **THEN** the database contents are unchanged

### Requirement: Clean stop
The container SHALL exit with status 0 within the daemon's grace period when asked to stop.

#### Scenario: Stop
- **WHEN** the runtime stops the container
- **THEN** the daemon shuts down in order and the container exits 0 before the runtime's kill timeout

### Requirement: A volume for the data directory
The compose example SHALL give the daemon's data directory a named volume, with the root filesystem still read-only.

#### Scenario: Read-only root with data
- **WHEN** the example runs with a read-only root filesystem
- **THEN** the daemon starts, and files it stores survive a restart

### Requirement: The guide says how to send Axis's traffic through a VPN
The deployment guide SHALL present two ways to send Axis's traffic through a VPN: running Axis in the VPN container's network (which covers name lookups too), with what that means for the published port, the database and the download clients; and `AXIS_OUTBOUND_BIND`, with the guarantee of each form (an interface, an address), the kernel it needs, what each scope covers, and that name lookups and the database are never covered by it. The full-stack Compose example SHALL carry both, commented out.

#### Scenario: Reading the guide
- **WHEN** a person reads "Sending Axis's traffic through a VPN" in `deploy/README.md`
- **THEN** it says that name lookups are not covered by `AXIS_OUTBOUND_BIND` and that running Axis in the VPN container's network covers them

#### Scenario: The example still runs
- **WHEN** the full-stack example is started unchanged
- **THEN** it behaves as before: the VPN lines are comments

### Requirement: The arm64 image is built on an arm64 machine of one's own
`make container-arm64` SHALL build the arm64 image natively on the machine `ARM_BUILDER` names over SSH, with Docker or Podman there and without sudo, from the same build context `make container` uses, and SHALL bring the image back as `localhost/axis:<version>-arm64`. It SHALL install and configure nothing on the builder and SHALL remove its work directory there afterwards. Without `ARM_BUILDER` (and without `ARM_EMULATE=1`) it SHALL stop and say what to set.

#### Scenario: A builder is named
- **WHEN** `make container-arm64 ARM_BUILDER=mypi` runs and mypi is an arm64 machine with Docker
- **THEN** `localhost/axis:<version>-arm64` exists here, its architecture is arm64, and no `axis-build` directory is left on mypi

#### Scenario: No builder
- **WHEN** `make container-arm64` runs without `ARM_BUILDER`
- **THEN** it builds nothing and says to set `ARM_BUILDER` (or `ARM_EMULATE=1`)

#### Scenario: The builder needs sudo
- **WHEN** the builder's Docker refuses the user
- **THEN** it stops, saying that sudo or the docker group is needed there, and never runs sudo

### Requirement: Both architectures, pushed only when asked
`make container-multiarch` SHALL build the amd64 and arm64 images and a manifest list of both. It SHALL push nothing unless `PUSH=1` and `REGISTRY` are given; a push SHALL require a committed working tree and SHALL use the image workflow's tag policy (at a commit tagged `vX.Y.Z`: `X.Y.Z`, `X.Y` and `latest`; at a commit tagged as a pre-release, `vX.Y.Z-NAME`: `X.Y.Z-NAME` and `rc`; otherwise `sha-<commit>` only). No file in the repository SHALL hold a registry secret.

#### Scenario: Not asked to push
- **WHEN** `make container-multiarch ARM_BUILDER=mypi` runs
- **THEN** the manifest list exists locally, nothing is pushed, and it says which tags `PUSH=1` would push

#### Scenario: An untagged commit
- **WHEN** the tags are computed at a commit with no version tag
- **THEN** the only tag is `sha-<commit>`

### Requirement: The base image is pinned for every architecture
The Containerfile SHALL pin its base image by the digest of the image index (every architecture of one build), so that the amd64 and arm64 builds each take their own architecture's image of the same build.

#### Scenario: The arm64 build's base
- **WHEN** the image is built on an arm64 machine
- **THEN** its build stage runs arm64 programs from the base, and its unit tests pass there

### Requirement: The first disk can be added as the examples mount it
A newcomer who follows an example as written (media mounted read-only) SHALL be able to add the first disk as a volume and a library root on it, and scan it, without changing the mount; the documents SHALL say to mount the media read-only and that Axis writes its marker later, the first time the disk is mounted read-write. The example checks SHALL do this through the web interface in every example they run.

#### Scenario: The minimal example as written
- **WHEN** the Compose example is started as its README says and its disk, mounted read-only, is added on the Disks page with a library root, and scanned
- **THEN** the volume is online, read-only, the scan finds the film, and nothing is written to the disk

#### Scenario: Made writable later
- **WHEN** `:ro` is taken off the disk's line and the example is started again
- **THEN** Axis writes the disk's marker and recognises the disk by it

### Requirement: A tested backup and restore
The deployment guide SHALL document a backup taken while Axis runs and a restore into a database created empty, and a check SHALL run the documented commands with the examples' images: back up, change data, restore, start Axis, and compare. The guide SHALL NOT tell a person to restore over a database that Axis has used.

#### Scenario: Going back after an upgrade
- **WHEN** a backup taken before an upgrade is restored as the guide says, after the newer Axis migrated the database
- **THEN** the database holds exactly the backup's data and the older Axis starts on it

#### Scenario: The restore fails part-way
- **WHEN** a restore as the guide says meets an error
- **THEN** it stops at that error and says so, instead of finishing with errors ignored

### Requirement: New databases have data checksums
The examples SHALL create their PostgreSQL database with data checksums, and the guide SHALL say how to check an existing database and how to turn checksums on for it.

#### Scenario: An example started on an empty volume
- **WHEN** an example stack starts with an empty database volume
- **THEN** `SHOW data_checksums` in its database answers `on`

### Requirement: A worked example of a worker on another machine
The repository SHALL include an example of Axis on a server and `axis-worker` on another machine with a GPU, `deploy/examples/remote-worker/`, that says how to give the worker its token in a file only its user can read, reach Axis through a reverse proxy over https with the proxy in `AXIS_TRUSTED_PROXIES`, mount the server's disks at the paths the worker is told (NFS first, sshfs or SMB with `volumes_without_file_identity`) writable for the work area, run the worker with rootless Podman and the GPU, limit its encoders and its CPU share, and recognise it working and the failures a reader will meet. It SHALL use placeholders for every host, domain, user and path. `deploy/README.md` SHALL link it, and `make check-examples` SHALL say that it does not run it and why.

#### Scenario: Reading the example
- **WHEN** a person reads `deploy/examples/remote-worker/README.md`
- **THEN** it says what to do when a conversion fails with "source changed" through an sshfs mount

#### Scenario: The examples' check
- **WHEN** `make check-examples` runs
- **THEN** the remote-worker example is not started, and the script's header says it needs two machines and a GPU

### Requirement: The guides say what runs where
`deploy/examples/remote-worker/README.md` and `deploy/README.md` SHALL say, for each value of `convert.checks_where`, what runs on the server and what on a worker (encodes, the checks' measurements, the checks the server always runs), how to make a server do no heavy work, what holding conversion work after a restart does and how to resume it, and what choosing a worker trusts the worker with. The README's status table SHALL say the same in one line.

#### Scenario: A server that must not do heavy work
- **WHEN** a person reads the remote-worker example
- **THEN** it says to set `convert.checks_where` to `worker_only`, and what the server still reads in that mode

### Requirement: One daemon per database is documented
The deployment guide SHALL say that one daemon serves a database; what a second daemon answers and logs and when it takes over; how Compose, Kubernetes `Recreate` and a rolling update meet the lock; what happens when the daemon loses its lock; and that Axis needs a direct connection to PostgreSQL or a pooler in session mode, a pooler in transaction or statement mode being unsupported.

#### Scenario: A second container on one database
- **WHEN** a person reads the deployment guide's section on one daemon per database
- **THEN** it says what a second daemon answers and logs, when it takes over, which deployment strategies and connection poolers work, and what the daemon does when it loses its lock

### Requirement: The published tree holds made-up values only
The repository SHALL hold, in its tests, fixtures, fuzz seeds, documents and code, made-up titles, identifiers, hosts and addresses only, and nothing of any person's own setup (the host names and domains of their machines, a home directory, a LAN address, an account, a service's answer as it came), as the worked examples already use placeholders. `make check-made-up`, run first by `make check` and needing no network, SHALL fail, naming the file and line, on a tracked file that holds an info-hash, an IMDb identifier, a TMDb or TheTVDB identifier (also in TheTVDB's own path forms), a host name, an e-mail address, a private address of a host, a home directory or a word of the private list that is not of a made-up form, and SHALL keep the private list's words hashed. A recorded answer of a real service SHALL keep its shape only: every value SHALL be made up or generic, and where a test needs a relation between values (an order, a date to come) the values SHALL be generated to have it, never moved from the real ones by an offset; its README SHALL say how it was made. TheTVDB's recordings SHALL be written by a committed generator, and `make check-made-up` SHALL fail when a file differs from what it writes. The one real title the code needs (the token check asks the real metadata service) SHALL be named in one place only.

#### Scenario: A real value in a fixture
- **WHEN** a tracked fixture holds an info-hash that is not a repeated pattern, or a host name that is neither reserved for examples nor one the code must name
- **THEN** `make check-made-up` fails and names the file, the line and the kind of value

#### Scenario: Made-up values pass
- **WHEN** the tree holds only made-up forms (`e1e2e3e4...` hashes, `tt0600001`, `{tmdb-6001}`, `api.newsowl.example`, documentation addresses)
- **THEN** `make check-made-up` passes, and `make check` goes on to build and test

#### Scenario: The private words are not listed
- **WHEN** a person reads the check's rules
- **THEN** the host names of the machines Axis was built and run on do not appear in them, only their salted hashes

#### Scenario: Titles are left to a person
- **WHEN** `tests/tools/check-made-up.py --titles` runs
- **THEN** it lists every title-like string with its count and first place, and does not fail

#### Scenario: A recording changed by hand
- **WHEN** a file of `tests/fixtures/tvdb/recorded/` is not what `tests/tools/make-tvdb-recordings.py` writes
- **THEN** `make check-made-up` fails and names the file

#### Scenario: A TheTVDB identifier in TheTVDB's own path
- **WHEN** a tracked file holds `/banners/episodes/N/`, `/v4/series/N` or `"series-N"` with N outside the made-up range
- **THEN** `make check-made-up` fails and names the file and the line

### Requirement: Secrets can be supplied as files
Every secret bootstrap value (the database URL, the first administrator's password, the metrics token, TMDb's key, TheTVDB's key and TheTVDB's PIN) SHALL be acceptable as the path of a file holding it, named by the value's variable with `_FILE` added, as an alternative to the value itself; setting both SHALL stop the daemon at start with an error naming both, and no message SHALL contain a secret or a file's content. A secret's file SHALL hold text: a file with a NUL byte or with bytes that are not UTF-8 SHALL stop the daemon at start with an error naming the variable and the reason. A message about the configuration file SHALL name the file, the line, the group and the key and the reason, and SHALL NOT quote a line or a value of it. A file SHALL be read once, at start. `axisd --check-database` SHALL neither read nor check the providers' keys and PIN, which it does not use. The examples for Compose and Kubernetes SHALL show the providers' keys as optional secrets.

#### Scenario: Secret file
- **WHEN** the database address is given as a file path
- **THEN** the daemon reads the address from that file and starts

#### Scenario: Both forms set
- **WHEN** a secret and its `_FILE` form are both set
- **THEN** the daemon exits with a non-zero status and an error naming both variables, without the value

#### Scenario: A provider's key from a file
- **WHEN** `AXIS_TVDB_KEY_FILE` names a file holding TheTVDB's key and `AXIS_TMDB_KEY` gives TMDb's
- **THEN** the daemon starts, uses both keys, and its log names the two variables and holds neither key

#### Scenario: A secret's file that is not text
- **WHEN** `AXIS_TVDB_KEY_FILE` (or any other secret's `_FILE` variable) names a file that holds a NUL byte, as a key saved as UTF-16 does, or bytes that are not UTF-8
- **THEN** the daemon stops at start with an error naming the variable and the reason, and without the file's content

#### Scenario: A key that wrapped in the configuration file
- **WHEN** the configuration file holds `tvdb_key` with its value wrapped onto a second line, or a value that is not UTF-8
- **THEN** the daemon stops at start with an error that names the file, the line and the group, and quotes no part of the key

#### Scenario: The check of the database uses no key
- **WHEN** `axisd --check-database` runs with `AXIS_TVDB_KEY_FILE` naming a file it cannot read and `AXIS_TMDB_KEY` holding a key with a space
- **THEN** the check runs and reports as it would without them

### Requirement: The first administrator from the configuration
When no account exists, the daemon SHALL create the administrator named by its configuration, with the password from the environment or a secret file, instead of printing a setup token; the username and password SHALL pass the same rules as the setup page, and the password SHALL never be logged. When an account exists, the configured administrator SHALL NOT be created.

#### Scenario: First administrator from a secret
- **WHEN** the daemon starts on an empty database with a username and a password file configured
- **THEN** that administrator exists and can log in, no setup token is printed, and the password is in no log

#### Scenario: Rules broken
- **WHEN** the configured password is shorter than the setup page allows, or the username breaks the username rule
- **THEN** the daemon exits with a non-zero status, naming the setting and the rule but not the password, and creates nothing

#### Scenario: Accounts exist
- **WHEN** the daemon starts with a configured administrator and an account already exists
- **THEN** no account is created and the log says the setting was not used

### Requirement: Liveness and readiness are separate
The daemon SHALL report that it is alive separately from whether it is ready to serve, and SHALL be ready only when its database is reachable and at the expected schema version, and the schema check at start found nothing missing or different (unless that check is set to warn). Neither report SHALL need a session or say more than a status word. A difference the schema check found SHALL make readiness say "not ready: schema check", and SHALL change neither liveness nor the database's health, so that an orchestrator does not restart the daemon for it.

#### Scenario: Database not up yet
- **WHEN** the daemon starts before its database
- **THEN** it is alive, not ready, serves no page, keeps trying with back-off, and becomes ready when the database is

#### Scenario: Schema of another build
- **WHEN** the database records a schema version other than the one the running build expects
- **THEN** the daemon is alive and not ready

#### Scenario: Bounded wait
- **WHEN** a maximum wait for the database is configured and the database does not answer within it
- **THEN** the daemon exits with a non-zero status, saying it gave up waiting and never having served a page

#### Scenario: A schema changed outside Axis
- **WHEN** the daemon starts on a database from which an index that a migration made was dropped
- **THEN** `/readyz` answers 503 with `{"status":"not ready: schema check"}`, `/livez` and `/healthz` answer 200, the pages are served, and an administrator sees a notice that leads to the page that lists the difference

#### Scenario: The check set to warn
- **WHEN** the same daemon starts with `AXIS_DATABASE_SCHEMA_CHECK=warn`
- **THEN** it logs the difference and `/readyz` answers 200

### Requirement: The image runs as any user
The image SHALL run as whatever non-root user and group the platform assigns, without a root phase and without changing the ownership of anything at start.

#### Scenario: Arbitrary user
- **WHEN** the container is started with an arbitrary user id and group 0
- **THEN** the daemon starts and can write its data directory

### Requirement: Examples for Compose and Kubernetes
The project SHALL provide working examples for Docker or Podman Compose and for Kubernetes in which downloads and library are reached through one mount, so that imports are hardlinks.

#### Scenario: Kubernetes
- **WHEN** the example manifests are applied to a cluster
- **THEN** the daemon becomes ready

### Requirement: Worked examples for the common ways of running containers
The project SHALL provide tested examples for plain run commands, Compose (alone and with the download stack), Traefik in front, Kubernetes, and a systemd-managed container, each with instructions for what to edit and how to check it works.

#### Scenario: Full stack
- **WHEN** the full-stack Compose example is brought up
- **THEN** Axis, its database, an indexer manager and the download clients run with downloads and library on one mount

### Requirement: Forwarded headers are trusted only from listed proxies
The daemon SHALL take the public scheme, host and client address from forwarded headers only when the request comes from a proxy the administrator has listed, and SHALL ignore (not refuse) them otherwise. Behind several listed proxies the client SHALL be the rightmost forwarded address that is not itself listed; a malformed value SHALL be ignored.

#### Scenario: Through the proxy
- **WHEN** a request arrives through a listed proxy with forwarded headers
- **THEN** the daemon uses the forwarded scheme, host and client address

#### Scenario: Not from a proxy
- **WHEN** the same headers arrive from an address that is not a listed proxy
- **THEN** they are ignored

#### Scenario: Malformed values
- **WHEN** a listed proxy forwards a scheme other than http or https, or a host that is not a host name or address
- **THEN** that value is ignored and the request's own scheme or host stands

### Requirement: Published images
The project SHALL publish versioned images for amd64 and arm64, built and signed by its own pipeline on version tags, with the source revision in the image labels; that pipeline SHALL be the repository's only workflow. A release tag (`vX.Y.Z`) SHALL be published under the exact version, the minor line and `latest`. A pre-release tag (a version tag with a hyphen suffix, such as `v0.1.0-rc1`) SHALL be published under the exact version with its suffix and the moving tag `rc` only, and SHALL NOT move the minor line or `latest`. A version tag SHALL NOT publish a `sha-<commit>` tag; a run started by hand at a commit without a version tag SHALL publish `sha-<commit>` only. The programs in an image SHALL report the image's version, with a pre-release's suffix, and the build SHALL fail when they report another.

#### Scenario: A version tag
- **WHEN** a release tag such as `v0.1.2` is pushed
- **THEN** an image for both architectures is pushed under `0.1.2`, `0.1` and `latest`, and signed

#### Scenario: A release candidate
- **WHEN** the tag `v0.1.0-rc1` is pushed
- **THEN** an image for both architectures is pushed under `0.1.0-rc1` and `rc` only, and signed, and `axisd --version` in it reports `0.1.0-rc1`

#### Scenario: A tag the source was not moved to
- **WHEN** an image is built as version `0.2.0` from a source whose version is `0.1.0`
- **THEN** the build fails and nothing is pushed

### Requirement: Optional metrics
The daemon SHALL offer a Prometheus endpoint only when a metrics token is configured, SHALL answer it only to requests carrying that token, and SHALL report counts and timings without titles, paths or names.

#### Scenario: Off by default
- **WHEN** no metrics token is configured
- **THEN** the metrics path does not exist

#### Scenario: Token required
- **WHEN** the metrics path is requested without the token, or with another
- **THEN** the request is refused, and with the token it gets the metrics

### Requirement: Optional JSON logs
The daemon SHALL be able to write its log as one JSON object per line, carrying the same message text, with the same redaction, as the plain format.

#### Scenario: JSON logs
- **WHEN** the JSON log format is configured
- **THEN** every line the daemon writes is one JSON object, and no secret is in any of them

### Requirement: A stop leaves nothing partial
On SIGTERM the daemon SHALL finish or give back the work in flight within its grace period and exit with status 0. A copy into the library that the stop interrupts SHALL leave no partial file under a library name and nothing counted against its import, and the daemon started again SHALL complete the import once.

#### Scenario: Stopped during a copy
- **WHEN** the daemon receives SIGTERM while an import copies a file into the library
- **THEN** it exits within its grace period with status 0, no partial file is in the library, the download is as it was, and started again it imports the file once, its records agreeing with the disk

### Requirement: One container converts
The image's `axisd` SHALL be able to convert with no other container: this server's own worker SHALL be the image's `axis-worker`, its scratch and state SHALL be in the data directory, and it SHALL need no capability, no writable path and no tmpfs beyond what the daemon has. The Compose example SHALL run the `axis` service with an init process (`init: true`), so that what a killed worker leaves is reaped; the deployment guide SHALL say that under Kubernetes such zombies stay until `axisd` exits, and what a systemd unit of one's own needs (`KillMode=mixed`). The daemon's whole stop, its worker's give-back included, SHALL fit in the 45 seconds the examples give it. The deployment guide SHALL say how to turn it off for a server that must do no heavy work (`AXIS_CONVERT_ON_THIS_SERVER=false`, or checks only on a worker) and how to give it a GPU.

#### Scenario: Read-only, one container
- **WHEN** the Compose example's `axis` service runs read-only with its disks mounted read-write and storage writable, and no worker service
- **THEN** a trial conversion is encoded by this server's own worker and passes

#### Scenario: A server that does no heavy work
- **WHEN** the `axis` service sets `AXIS_CONVERT_ON_THIS_SERVER=false`
- **THEN** no worker program runs in it, and the Settings page shows the setting as given and off

### Requirement: The database check runs in the daemon's container
`axisd --check-database` SHALL run in the daemon's own container, beside the daemon that serves there, with the configuration the daemon has (the environment, a configuration file, secrets from files) and the disks at the paths the daemon sees them at: it SHALL need no other setting, SHALL take no lock and listen on nothing, and SHALL write nothing to the container's filesystem, so that it works with a read-only root filesystem. The deployment guide SHALL say how to run it under Compose, Kubernetes and Quadlet and what its exit statuses mean.

#### Scenario: Beside the daemon
- **WHEN** a daemon serves and `axisd --check-database` runs with the same configuration
- **THEN** it reports with exit status 0 on a database and disks that agree, and the daemon stays ready throughout

#### Scenario: No database named
- **WHEN** it runs without a database URL
- **THEN** it says that a database URL is required and exits with status 2

### Requirement: The metrics report the database pool's use
The metrics SHALL report, read from the pool without a question to the database, the connections in use and those open and idle, the most connections the pool holds, the callers waiting for a connection, and the waits for one that ran out since the daemon started.

#### Scenario: A pool in use
- **WHEN** one of a pool's three connections is held, the other two were open and given back, and one wait for a connection ran out, and the metrics are scraped
- **THEN** they report one connection in use, two idle, a maximum of three, nobody waiting and one wait that ran out

### Requirement: Log files written and rotated by Axis
Beside standard error, which SHALL stay as it is, the daemon SHALL write `axis.log` (every line of standard error, in its format), `access.log`, `api.log` and `audit.log` (the lines that begin `audit:`, also in `axis.log`) into one folder, `logs` in the data directory unless `log.dir` names another, and SHALL rotate them itself: a file that would pass `log.max_size` (default 10 MiB) SHALL be renamed `.1` between two lines, the newest `log.keep` (default 10) rotated files of each log and `log.keep_audit` (default 20) of `audit.log` SHALL be kept, and the folder's log files SHALL be held to `log.max_total` (default 500 MiB) by removing the oldest rotated files, never a file of another name. Writing SHALL never wait for the disk, SHALL lose no line and interleave none while the queue in memory has room, and SHALL say in `axis.log` how many lines a full queue dropped. Files SHALL be opened without following a symbolic link and created with mode 0640, the folder with 0750; a folder every user may write SHALL be refused. A folder removed while the daemon runs SHALL be created again. A folder that can't be created or written SHALL be said once on standard error and under Needs attention, and the daemon SHALL start and answer without the files. The crash report SHALL go to standard error only.

#### Scenario: A file rotates at its size
- **WHEN** lines are written past `log.max_size` with `log.keep` at 3
- **THEN** the log and three rotated files hold the newest lines in order, each file under the size and ended by a whole line, and no fourth rotated file is there

#### Scenario: The folder's cap
- **WHEN** the log files would add up to more than `log.max_total`
- **THEN** the oldest rotated files are removed until they don't, and a file of another name in the folder is neither counted nor touched

#### Scenario: Many threads
- **WHEN** eight threads write two thousand lines each at once
- **THEN** every line is in the files whole, each thread's in its order, none missing

#### Scenario: The folder is removed
- **WHEN** the folder is removed while the daemon runs and a line is written
- **THEN** the folder is there again with mode 0750 and the line is in `axis.log`

#### Scenario: A symbolic link at a log's name
- **WHEN** `access.log` is a symbolic link to a file elsewhere
- **THEN** nothing is written to that file, the link stays, the problem is kept for the page, and `axis.log` is written as before

#### Scenario: A folder the daemon can't make
- **WHEN** the daemon starts with a log folder whose parent is a file
- **THEN** it answers `/livez` and its pages as without the files

### Requirement: One line for each request, and what it never holds
The daemon SHALL write one line for each request to the web interface in `access.log`, and for each request of the worker API and the portal API in `api.log`, naming the worker or the portal's token number and never a key: the time it ended in UTC with milliseconds, the account, the client's address as the trusted-proxy rules give it, the method, the path, the status, the bytes of the body and the milliseconds it took, in a documented order, as text or as one JSON object when `log.format` is `json`. An event stream SHALL be one line, when it ends, with its duration; a refusal the request limits write themselves SHALL be logged. No line SHALL hold a query string, a header, a cookie, a CSRF token, an API key or token, a password or a body; the secret part of a media player's link SHALL be written `[hidden]`; a control character, a space, a quote or a backslash in a field SHALL be escaped so that a request can't add a line or a field. Static files, the icons and the probes SHALL be left out while they succeed, unless `log.access_routine` is true.

#### Scenario: A page and a login
- **WHEN** a person signs in with a password and opens a page with a query string
- **THEN** `access.log` has one line for each request with its status and the account, and no file holds the password, the form's token, the session's cookie or the query string

#### Scenario: A worker
- **WHEN** a worker calls the worker API with its token
- **THEN** `api.log` has one line naming `worker:` and its name, and no file holds the token

#### Scenario: A worker with nothing to do
- **WHEN** a worker asks for work, is given none, and `log.access_routine` is off
- **THEN** `api.log` has no line for that request, and it has one for a request for work that is given a job or that fails

#### Scenario: An event stream
- **WHEN** a browser holds an event stream open and closes it
- **THEN** `access.log` has no line for it while it is open and one line when it ends, with the milliseconds it was open

#### Scenario: A forged line
- **WHEN** a request's path holds a line break and the text of another line
- **THEN** its line in `access.log` is one line with the same fields, the line break written `\x0a`

### Requirement: The request portal can keep its own log files
`axis-portal` SHALL write no file unless its `log_dir` (`AXIS_PORTAL_LOG_DIR`) is set. With it set, the portal SHALL write, by the daemon's own code and rules for log files (rotation, the counts kept, the folder's cap, mode 0750 and 0640, no symbolic link followed, a folder every user may write refused, a folder that can't be written said once on standard error while the portal goes on), `axis.log` (every line of its standard error) and `access.log` (one line for each request, in the daemon's `access.log` format) in that folder, and nothing else anywhere. `log_max_size`, `log_keep`, `log_max_total` and `log_access_routine` (`AXIS_PORTAL_LOG_*`) SHALL mean what the daemon's `log.*` keys of those names mean, with the same defaults and bounds. A line SHALL name as its user the account the daemon gave for the session (at a login, the account that logged in), and `-` before the daemon has said who it is; its client SHALL be the address the portal decided, the one a proxy in `trusted_proxies` forwarded for, else the connection's. No line SHALL hold a query string, a header, a cookie, a CSRF token, the token, a password or a body. The stylesheet and the probe SHALL be left out while they succeed, unless `log_access_routine` is true. The image SHALL have `/var/log/axis-portal`, owned by user 1000 and group 0 with mode 0770, and the Compose, Kubernetes and Quadlet examples SHALL show, as lines to uncomment, the variable and a volume there. The daemon's page Log files SHALL say that the portal's files are in the portal's own folder, which it does not read, and SHALL not list them.

#### Scenario: A requester's visit
- **WHEN** the portal runs with `AXIS_PORTAL_LOG_DIR` behind its trusted proxy, and a requester logs in, opens the home page and searches for a title
- **THEN** `access.log` has `robin 203.0.113.5 POST /login 303`, `robin 203.0.113.5 GET / 200` and `robin 203.0.113.5 GET /search 200`, no line holds what was searched for, the password, the session cookie or the token, and `axis.log` has the portal's own lines from its start

#### Scenario: Routine requests
- **WHEN** the stylesheet and the probe are asked for and answered 200
- **THEN** `access.log` has no line for them, unless `AXIS_PORTAL_LOG_ACCESS_ROUTINE` is true

#### Scenario: Not set
- **WHEN** the portal runs without `AXIS_PORTAL_LOG_DIR`, where it can write nothing
- **THEN** it serves every page and writes no file

