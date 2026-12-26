# Install Axis beside your existing stack and look at your library

This page shows you how to start Axis next to the programs you already run
(Radarr, Sonarr, Plex, Jellyfin) and look at your library without changing
it. Allow about 20 minutes.

Axis starts in read-only mode. In this mode it scans your disks and reports
what it finds, but it imports nothing and writes nothing to a library. It
makes one exception, which this page explains in step 6.

## Before you begin

You need:

- A Linux machine with Docker and the Compose plugin, or Podman with
  `podman compose`, and `git`.
- Your media disks mounted on that machine. Axis wants each disk mounted
  whole, so that it can recognize the disk later.
- A free TCP port. Axis listens on 7800 by default. Your existing programs
  keep their own ports, and Axis does not need them to stop.

Axis keeps its own PostgreSQL database in its own container. It does not
read or change the databases of Radarr, Sonarr or Plex.

## With Podman

The commands on this page use `docker compose`. With Podman, replace
`docker compose` with `podman compose`, and `docker pull` with `podman pull`.
Compose names the project after the directory that holds `compose.yaml`. To
choose another name, add the project-name flag before the command:
`podman compose -p axis-first-look up -d` (Docker Compose accepts the same
flag). Give every later `podman compose` command the same `-p` value, or it
looks at a different project. If SELinux is enforcing on your host (Fedora),
read the [SELinux note](../deploy/examples/compose/README.md#podman) before
you start the stack.

## Steps

1. Choose how you run Axis. For a first look, use the
   [minimal Compose example](../deploy/examples/compose/README.md). The
   steps to edit `compose.yaml`, make the secret files and start the stack
   are in that README and in the
   [quick start](../README.md#quick-start), so this page does not repeat
   them. Two choices matter for this use case:

   - If port 7800 is taken, set `AXIS_PORT` in the `.env` file beside
     `compose.yaml`.
   - Mount each disk whole, and keep the `:ro` at the end of the line. The
     container then cannot write to your disks at all. Step 6 explains what
     this means for the disk's marker file.

2. Start the stack, and check that it is ready:

   ```sh
   docker compose up -d
   curl -s http://127.0.0.1:7800/readyz
   ```

   When Axis is ready, the answer is `{"status":"ready"}`. Until the
   database is up, Axis answers `503` to every page except the probes and
   keeps trying. It does not exit.

3. Find the one-time setup token. Axis prints it in its log at warning
   level:

   ```sh
   docker compose logs --no-color --no-log-prefix axis | grep "one-time setup token" | tail -n 1
   ```

   The first start prints about a hundred lines at info level (one for each
   database migration and each default schedule). The token line is the only
   one that has `WARNING` after its time stamp, and it says "no account
   exists yet". The token is the last word of the line. The two options turn
   off the colour and the container-name prefix that Compose adds. Without
   them, a pipe can hand you a token that ends in a colour code, which
   `/setup` does not accept.

4. Open `http://127.0.0.1:7800/setup`. The page is titled **Set up Axis**.
   Enter the **Setup token**, choose a **Username** (letters, digits, `.`,
   `_` and `-`), and enter a **Password (at least 10 characters)** twice.
   Select **Create administrator**.

   ![The Set up Axis page with a made-up setup token, the username admin and both password fields filled in, above the Create administrator button](images/01-setup.png)

5. Look at the dashboard. Creating the administrator logs you in, so Axis
   opens the dashboard without asking for the password again. The dashboard
   has a **Still needed before Axis can download** card, which lists what is
   still needed before Axis can find, download and import a movie. The Books
   and Music modules are off until you switch them on ([Axis's
   modules](README.md#modules)). While Books is on, the Setup guide's library
   step names a **Books** library folder too. While Music is on, the card
   lists **A library folder for Music**, and the Setup guide's library step
   doesn't name it yet.

6. Confirm that storage is read-only. Open **System**, then **General**,
   then **Settings**, and find the **Disks settings** card. **Read-only
   storage** is on. While it is on, Axis changes nothing on any disk.

   There is one exception. Axis recognizes a disk by a small marker file,
   `.axis-volume`, at its top. The file holds a random identifier, the date
   and a short note, and nothing else. A disk that is mounted read-only has
   no marker yet, and Axis cannot write one. Axis adds the disk anyway and
   recognizes it by what it can read: the filesystem's identifier, its type
   and size, and the directory itself. The first time Axis finds the disk
   mounted read-write, it writes the marker, even while **Read-only
   storage** is on.

7. Add your disks and library folders. Follow
   [Add disks and library folders](02-add-disks-and-library-folders.md).

8. Look at what Axis found. Scans, file reading and identification all work on a
   disk without a marker. Some disks cannot be recognized without a marker
   (an empty directory, a network or FUSE filesystem, and filesystems such
   as xfs and exFAT that report only a device number). For those, mount the
   disk read-write once, add it so that Axis writes the marker, and mount it
   read-only again. See [Your disks](../deploy/README.md#your-disks).

9. Open **Library**:

   - **Files** shows each disk, its folders and its files, with what
     Axis learned by probing each video.
   - **Disk usage** shows where the space goes, by disk, library folder,
     media type, codec and resolution, with likely duplicates and the
     largest files.

   ![The Disk usage overview of a demo library: what the figures could not see, the size of the whole library, and the space on three disks, one of them offline](images/01-disk-usage.png)

## What the screen shows

Right after you add a disk, **Files** shows a scan in progress, for
example "Scanning: 1,240 files in 96 folders". A large disk takes a while.
The numbers on **Disk usage** fill in after the scan finishes and the file
details have been read.

The Setup guide (**System**, then **Health**, then **Setup guide**) lists
nine steps:
**Details from TMDb**, **Disks and library folders**, **Indexers**,
**Download clients**, **What to download**, **Region and language**,
**Media servers (Plex, Jellyfin, Navidrome)** (optional),
**Letting Axis write** and
**Identifying the movies already on disk** (optional). You do not need any
of them to look at your library. Identifying covers movies and series, not
books or music.

## Choose your region and languages

Axis works for one country and a list of languages, best first. A new
installation starts with **United States** and **English**. The Setup guide
step **Region and language** shows the three settings, and the
**Region and language** card, first on the **Settings** page, holds them
too:

- **Region**: the country whose release dates and Discover lists TMDb gives,
  such as **United States** or **Germany**.
- **Languages you want**: the languages, chosen by name in rows. **First
  language** is the one you want most, such as **English**, and **Second
  language** and the rows after it are the next ones, such as **German**.
  A row you leave at **None** is left out, and a language you choose twice
  counts once. The page shows one empty row more than you have chosen, up
  to eight rows.
- **Hold an import whose audio is in none of these languages**: **On** by
  default. See
  [An import that waits for its audio](05-imports-leftovers-and-cleanup-jobs.md#an-import-that-waits-for-its-audio).

To change them:

1. Open **System**, then **Health**, then **Setup guide**, and select
   **Region and language**.
2. Choose the **Region**, choose the **Languages you want** by name, and
   choose whether to hold an import whose audio is in none of them.
3. Select **Save region and languages**. The guide comes back to the step
   and says "Region and language has been saved".

These settings follow the choice until you set them on their own:

| Setting | Card on the Settings page | What it follows |
| --- | --- | --- |
| **Languages wanted in movie releases** | **Movies** | The languages you want |
| **Languages wanted in TV releases** | **TV** | The languages you want |
| **Languages Discover shows first** | **Discover** | The languages you want |
| **Language (TMDb)** | **Movie and TV details** | The first language and the region, such as `en-US` |
| **Region (TMDb)** | **Movie and TV details** | The region, such as `US` |
| **Language (TheTVDB)** | **Movie and TV details** | The first language, such as `eng` |
| The languages of a book format profile | **Books**, **Format profiles** | The languages you want |

TMDb's language is the first language and the region only when the region
is one of that language's own countries (English in the United States,
German in Germany). Otherwise it is the first language alone, such as `en`
for English in Germany.

Each of those settings says on its card what it is now: "Follows Region and
language: English", or "Set here, so Region and language does not change
it". To set one on its own, choose other languages in its rows, or type
another value in its field, and save its card. A card saved without a change keeps following. To follow the choice
again, select **Follow Region and language again** under the card.

An installation that was in use before this version keeps behaving as it
did. Its **Languages you want** is empty and the audio check is off, so no
release name and no file is checked that was not checked before, and the
step **Region and language** is not done: "No language is chosen yet: Axis
checks none, as before this version." The step's form is filled with
English and the check on. Nothing changes until you select **Save region
and languages**.

## Conversions on this server

Axis converts no file by itself. When you later start a conversion, a
trial or a conversion run, Axis does the encoding on this server by default,
with a worker program of its own, at the lowest priority
([This server converts too](11-run-conversions-on-a-worker.md#this-server-converts-too)).
After each start of Axis, that worker starts only when you select **Resume
conversion work** on the Conversions page. The first time it starts, it
tests its encoders with a few one-second encodes of a generated picture.
While **Read-only storage** is on, nothing is converted. If this machine
must never do heavy work, add `AXIS_CONVERT_ON_THIS_SERVER: "off"` to the
`axis` service's environment in `compose.yaml` (the line is there, commented
out), and restart the stack.

## What can go wrong

| What you see | What to do |
| --- | --- |
| Every page answers `503` | Axis is waiting for its database. Run `docker compose logs postgres`. A PostgreSQL older than 15 stops the start. |
| The log has no "setup token" line | The log level is above warning, or an account exists already. Set `AXIS_LOG_LEVEL` to `warning` or lower and restart (the setting **Log level** in Settings cannot help here, because it needs a login), or create the administrator from a secret file ([deployment notes](../deploy/README.md#the-first-administrator)). |
| "The setup token is not correct. Copy the newest one from the Axis log." | Restarting Axis prints a new token. Use the newest line. |
| "The filesystem is mounted read-only and has no marker yet." followed by a reason, and "Mount it read-write once so that Axis can write its marker; it may be read-only after that." | Axis cannot recognize this kind of disk without a marker. Take `:ro` off its line, restart, add the disk, and then put `:ro` back. |
| A container cannot read your files | The container user must be allowed to read your media. See [User and group](../deploy/README.md#user-and-group). On a host with SELinux enforcing, see [SELinux](../deploy/README.md#selinux). |
| "holds a language that is not in the list; choose a language from it" under **Languages you want** | A row holds a language that Axis has no name for, which a hand-made form can post. Choose a language from the list in each row. |
| "needs a language while the audio check is on: choose a first language, or switch the check off" | **First language** is empty and **Hold an import whose audio is in none of these languages** is **On**. Choose a first language, or switch the check to **Off**. |
| A setting still says "Set here" after you changed **Region and language** | It was set on its own and wins. Select **Follow Region and language again** under its card. |

## Verified

- The Compose, full-stack, Traefik, Quadlet and `podman run` examples run
  for real under Podman (`make check-examples`). The Kubernetes manifests
  run on kind.
- The image is published, and `docker pull ghcr.io/averagenative/axis:1.1.0`
  (or `podman pull`) works, so you don't need to build it from a checkout.
  A published image can be older than the source in the repository: a page
  or a message that this guide names can differ from the image you pull. If
  the two differ, build the image from your checkout with `make container`.
- Adding a disk that is mounted read-only (the change
  `add-volume-read-only`) is built and tested on generated data. It has not
  been seen on a real server. The example checks add a first disk through
  the web interface in every example they run.
- **Region and language** (the change `add-region-rule`): the step of the
  setup guide, the settings that follow it, **Follow Region and language
  again** and the migration that leaves an installation from before as it
  was have run in the tests only (`tests/test-region.c`,
  `tests/test-web-setup.c`, `tests/test-web-settings.c`). The step and the
  **Settings** page were looked at in a headless Chrome on the demo instance
  (`tests/tools/axis-demo.c`), with made-up titles. They have not run on a
  real server.
  The languages TMDb is asked in were checked against a stand-in for TMDb,
  not against the real service.
- The languages of **Region and language**, of **Languages wanted in movie
  releases**, **Languages wanted in TV releases** and **Languages Discover
  shows first** are chosen by name in rows, with no JavaScript (the change
  `add-region-rule`, `tests/test-region.c`, `tests/test-web-settings.c`,
  `tests/test-web-setup.c`). The step was looked at in a headless Chrome on
  the demo instance at 1400 and 400 pixels wide. It has not run on a real
  server, and the rows have not been used with a screen reader.
