# The guide's screenshots

The images in `docs/images/` come from a demo instance of Axis filled with
made-up titles, taken in the default theme (Midnight) at 1280 by 800
pixels. This page says what each image shows, what the demo does to show
it, and how to take them all again.

The three images named `readme-*.png` are the exception. They are the
README's, and they show posters, which made-up titles do not have. They come
from a throwaway installation that holds only public-domain and freely
licensed films (for example "Sintel" and "Metropolis"), each with a
20-second placeholder file, and never from a real library. To take them
again, start Axis with an empty database and a TMDb token, add such films,
and run `tests/tools/axis-screenshots.py` with `--widths 1280x800,phone
--tiles 1` on **Movies** and on one movie's page.

Rules for every other image:

- Made-up titles, host names and paths only, such as the film "The Lantern
  Keepers", the series "Harbour Lights", the host `axis.example.com` and the
  disk `/media/disk1`. Never a real library.
- Generated posters only: flat colors with the title drawn on them.
- Sized for the web: PNG reduced to 256 colors, under 200 KB each.
- Taken again with the command below whenever a page changes, so that they
  do not go stale.

## Take the images again

From the top of the repository, run:

```sh
make guide-images
```

The target builds the demo (`tests/tools/axis-demo.c`) and runs
`tests/tools/axis-guide-images.sh`, which writes `docs/images/`. If
`deps/htmx-glib` is not checked out in your tree, add
`HTMX_DIR=` and the path of a checkout that is.

You need Podman or Docker (for a throwaway PostgreSQL), Google Chrome, and
Python's PIL (`python3-pillow`). The script runs the demo three times, once
for each scene: `setup` (no account yet), `empty` (no indexer, three
made-up notices), and `full`. Each run has its own database and its own port
on `127.0.0.1`, and stops everything it started. The work happens in
`build/guide-images`, which is removed at the end; set `AXIS_GUIDE_KEEP=1`
to keep it.

Where the kernel allows it, the demo and Chrome run in a user and mount
namespace of their own, so that the pages show the disks at `/media/disk1`,
`/media/disk2` and `/media/disk3`, an empty mount point at `/media/disk4`
for the **Add a disk** page, and a reverse proxy named `traefik` that
resolves. Nothing outside that namespace sees these. Without it the demo runs
as before, and its pages show scratch paths. The images of plugins are taken
without it: inside it, the folders on the way to a plugin belong to nobody,
and Axis reads no plugin from such a place.

To look at every page of the demo, not only the guide's, run
`tests/tools/axis-demo-shots.sh OUTDIR [full|empty|setup]`: it captures
each page at a phone's width and at a computer's, with a report of pages
that scroll sideways.

## What each image shows

The demo names each image `guide-NN-name` in its page list (the function
`pages_of()` in `tests/tools/axis-demo.c`); the file is `NN-name.png`. Each
entry also says which part of the page the image holds: the page below the
header, one card by its heading, or one element.

| Image | Page | Scene | What it shows | How the demo gets there |
| --- | --- | --- | --- | --- |
| `01-setup.png` | [01](01-install-and-look-read-only.md) | setup | The **Set up Axis** page with a made-up token, the username `admin` and the password fields filled in | No account exists; the tool types the values. |
| `01-disk-usage.png` | [01](01-install-and-look-read-only.md) | full | The top of the **Disk usage** overview: what the figures could not see, the size of the library, the space on three disks | About 75 generated files on three disks, one offline. The disks' sizes are made up by the demo, not the machine's. |
| `02-add-disk.png` | [02](02-add-disks-and-library-folders.md) | full | The **Add a disk** page for `/media/disk4`: a mount point, empty, no marker, with **Write the marker and add the disk** | An empty memory filesystem mounted in the demo's namespace. It shows as `tmpfs`. |
| `03-indexers.png` | [03](03-connect-indexers-and-download-clients.md) | empty | The **Indexers** page with no indexer and the **Add an indexer** card | No indexer added. |
| `03-download-clients.png` | [03](03-connect-indexers-and-download-clients.md) | full | The **Your download clients** card: SABnzbd and qBittorrent, each **Working** | The tests' stand-in clients, under the real kinds' names, tested by the demo. Their addresses are on `127.0.0.1`. |
| `04-title-lantern.png` | [04](04-find-and-download-a-movie.md) | full | The title card of "The Lantern Keepers" with the **Add to Movies** form | A stand-in for TMDb answers with the title and its generated poster. |
| `05-imports.png` | [05](05-imports-leftovers-and-cleanup-jobs.md) | full | The **Imports** page: two blocked imports, one waiting, three moved | Generated downloads, imported or blocked by the real import. |
| `05-delete-download.png` | [05](05-imports-leftovers-and-cleanup-jobs.md) | full | **Delete this download?** for a blocked Usenet import: place, one file, size, who deletes it, the blocklist box | The download records what was at its place when it completed, as tracking does. |
| `05-duplicates.png` | [05](05-imports-leftovers-and-cleanup-jobs.md) | full | **Duplicates** with one movie that has a 1080p file and a 720p file | A second file of the movie beside the imported one. |
| `05-leftovers.png` | [05](05-imports-leftovers-and-cleanup-jobs.md) | full | **Leftovers in the download folders**: nothing at qBittorrent, a folder and a file at SABnzbd | Made-up leftovers in the stand-in client's folder for Axis. |
| `06-identify-tv.png` | [06](06-identify-movies-and-series-on-disk.md) | full | **Identify** for the **TV** library folder: progress, one likely series, one unknown folder, the folders linked lately | Five series folders: three linked, one likely, one unknown. |
| `07-series.png` | [07](07-add-a-series.md) | full | "Harbour Lights": season 3 with episodes **In library**, **Downloading**, **Wanted** and **Not aired** | Three seasons; one episode downloading at the stand-in SABnzbd. |
| `08-savings.png` | [08](08-see-what-converting-would-save.md) | full | The **Space savings** overview with the three video profiles side by side | Estimates refreshed from the generated files, **Informed guess**. |
| `09-file-convert.png` | [09](09-prove-a-profile-with-trials.md) | full | The **Convert this file** card with **Space saver (locked: trials only)** | Every built-in profile version is locked until proven. |
| `09-conversion.png` | [09](09-prove-a-profile-with-trials.md) | full | The card **The ten checks of the converted file**, each **Passed** | A trial written as a finished conversion would leave it, on the worker `desk`. Its file is not made. |
| `10-run-list.png` | [10](10-convert-a-whole-library.md) | full | **Movies and series in this run**: twelve movies and series, ranked by saving | A run over three library folders with the built-in Space saver, its list made and **Ready to start**. |
| `10-run-space.png` | [10](10-convert-a-whole-library.md) | full | **Space on each disk** of that run: Disk one has room, Disk two is too full to convert on | The same run; Disk two's made-up figures leave less free than a file and the 5 percent Axis keeps. |
| `11-workers.png` | [11](11-run-conversions-on-a-worker.md) | full | **Conversion workers** with `desk` **Connected**, its encoders and the two disks it reaches | A worker as it would be after it registered; the demo keeps it heard from. |
| `12-account.png` | [12](12-themes-and-accounts.md) | full | The **Theme** card with **Use the default** selected, currently **Midnight** | Any account. |
| `13-proxies.png` | [13](13-run-behind-a-reverse-proxy.md) | full | **Reverse proxies** with `traefik` **Resolved** | The demo trusts `traefik`, which its namespace resolves to a made-up address. |
| `19-attention.png` | [19](19-see-what-needs-your-attention.md) | empty | **Needs attention** with one notice in each group, and the bell showing 3 | Three made-up notices (the demo's `--attention 3`). |
| `24-plugins.png` | [24](24-use-plugins.md) | full, without the namespace | The **Plugins** page with the five plugins that Axis brings, **Keep list** and **Run scripts** on | The tool switches the two on. |
| `24-plugin.png` | [24](24-use-plugins.md) | full, without the namespace | The card **This plugin** of **Release rules**, which is off, with the notice and the button | Nothing is done to it. |
| `25-script-ran.png` | [25](25-run-scripts-on-events.md) | full, without the namespace | The card **Scripts that ran** with one run of `on-finished.sh` | The tool writes the script and sends a test event. |

## Not taken

Some places could hold an image and do not:

- The README's screenshots of the Movies and TV lists and of a conversion
  run in progress. The demo has these pages (`films`, `series`), and they
  are not placed yet.
- Pages 14 to 18, 20, 21, 22 and 23 have no image. Their pages either need
  a service that the demo does not stand in for (YouTube, Radarr and Sonarr,
  Plex and Jellyfin, a VPN interface, the request portal, the Database
  page), or are a table of messages.
