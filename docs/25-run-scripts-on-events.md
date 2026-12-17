# Run scripts on events

This page shows you how to have Axis run a script of yours when something
happens, such as a download that finished or a conversion that failed, and
how to let a script decide whether something may happen. Allow about 15
minutes.

## Before you begin

You need plugins turned on and a plugin folder ([Use
plugins](24-use-plugins.md)), and a script that bash can run.

Things to know:

- A script is a file in `scripts` inside the plugin folder. You choose it
  by its name. A command cannot be typed on a page.
- Axis runs it with bash, as the user Axis runs as, inside Axis's container
  if there is one. It sees the paths that Axis sees. It need not be
  executable, and its first line does not matter.
- The image has bash and the usual small programs. It has no `jq` and no
  `curl`. It has `python3`.
- A script's network connections are its own. `AXIS_OUTBOUND_BIND` does not
  tie them ([Send Axis's connections through a VPN](22-send-axis-traffic-through-a-vpn.md)).
- It gets none of Axis's environment, and by default it runs in a sandbox:
  see "What a script can reach" below.

## Run a script when a download has finished

1. Put this in `scripts/on-finished.sh`:

   ```bash
   # sample: on-finished.sh
   set -eu
   printf '%s: %s (%s bytes) from %s is in %s\n' \
       "$AXIS_EVENT" "$AXIS_RELEASE" "$AXIS_SIZE_BYTES" "$AXIS_CLIENT" "$AXIS_DOWNLOAD_PATH"
   ```

   Put every variable in quotation marks. A title can hold anything: spaces,
   quotation marks, `$(...)`. Axis passes them as they are, and bash leaves
   them alone as long as they are in quotation marks.
2. Go to **System**, then **General**, then **Plugins**, **Run scripts**, and switch it on.
3. Under **Rule 1: when**, choose **A download finished**. Under **Rule 1:
   script**, type `on-finished.sh`. Save.
4. Choose **Send a test event**. The card **Scripts that ran** shows what the
   script wrote, its exit status and how long it took.

   ![The card Scripts that ran: on-finished.sh, download.finished, exit status 0, and what it wrote](images/25-script-ran.png)

There are four rules. One event can be for several; they run one after
another.

## Choose which events a rule is for

Each rule can be narrowed. An empty box is for everything.

- **only these library folders**, **only these qualities**, **only these
  download clients**: one name a line.
- **only titles with**: a part of the title, without regard to case.

An event that has no library folder, for example, does not fit a rule that
names one. A test event fits every rule.

## Know what the script is given

[Plugin events and decisions](PLUGIN-EVENTS.md#variables-of-a-script) lists
every variable. All of them are always set, and those that do not apply are
empty, so `set -u` is safe.

For a book, `AXIS_TITLE_KIND` is `book` and `AXIS_AUTHORS` holds its
authors.

`AXIS_JSON` is the name of a file with the whole event as JSON. It can be
read once:

```bash
# sample: with-json.sh
set -eu
python3 -c 'import json, sys
event = json.load(open(sys.argv[1]))
print(event["fields"].get("release", ""))' "$AXIS_JSON"
```

**arguments** are words given to the script. Quotation marks keep words
together. Nothing else in them is special: `$(date)` is the seven characters
it looks like.

## Give a script the time it needs

- **seconds it may take** is 300 unless you change it, and at most 3600. A
  script that takes longer is ended, with everything it started, also what it
  put in the background or in a session of its own. The rules of one event
  have an hour together.
- Four events of different things are dealt with at once. Two events of the
  same download are dealt with in order.
- Axis keeps the first 8,000 characters of what the script writes to each of
  standard output and standard error, and drops the rest.
- It begins in an empty folder of its own, which is also its `HOME` and is
  removed when it ends.
- When you switch **Run scripts** off, or save its settings, a script that runs
  is ended.
- If Axis is stopped while a script runs, the script is ended, and run again
  at the next start.

## Try again when it fails

A script has failed when its exit status is not 0. Usually that is the end of
it. With **run it again when it fails**, it is run up to six times, after 10
seconds, 40 seconds and so on, in about an hour. After that the event is
given up, and the plugin's page has **Deliver again**.

An event can come twice, even without that: Axis can be stopped just before
it wrote down that the script was done. `AXIS_EVENT_ID` is then the same. A
script that must not do something twice remembers it:

```bash
# sample: once.sh
set -eu
done_file="${STATE_DIR:-/config/axis-scripts}/done-events"
: >> "$done_file"
if grep -qxF "$AXIS_EVENT_ID" "$done_file"; then
    exit 0
fi
printf 'telling the neighbours about %s\n' "$AXIS_TITLE"
printf '%s\n' "$AXIS_EVENT_ID" >> "$done_file"
```

Make the folder first, somewhere that stays and that only Axis's user can write
to. Not in `/tmp`: every user can put things there. Then add it to **Folders
scripts may write** on the plugin's page: a confined script writes nothing else
(see "What a script can reach" below).

## What a script can reach

**Sandbox** on the plugin's page has two choices.

- **confined**, the default. The script reads the system's files (programs,
  libraries, `/etc`'s network settings and certificates), writes its own home
  folder (`$HOME`, emptied after each run) and the folders listed under
  **Folders scripts may write**, and connects to any address and port. It
  cannot read the media, Axis's data folder or anything else, cannot signal
  Axis, and cannot change a file's mode, owner or times (`chmod`, `chown`,
  `touch` of a file that exists): the sandbox cannot limit those to the
  folders you list, so it refuses them everywhere. All of this holds only
  where the kernel has the sandbox's layers: the file rules are Landlock's
  (Linux 5.13 and later, when it is switched on). On a kernel without
  Landlock a "confined" script reads and writes whatever Axis's user may,
  as an unconfined one. **System**, then **Health**, then **Helper
  programs** says which layers this machine has; the sandbox is applied as
  the helper programs' is (best effort, or enforced when that is enforced,
  and then a script is not run where a layer is missing).
- **unconfined**. The script does whatever Axis's user may: it reads and
  changes the media, reads Axis's data folder and its keys, and its
  passwords if they are in files. Choose it only for scripts you trust with
  all of that, such as the `chmod` below. It is allowed only where whoever
  runs Axis set `AXIS_PLUGINS_SCRIPTS_UNCONFINED=true` (or
  `scripts_unconfined = true` under `[plugins]` in the configuration file);
  elsewhere such a script is not run, and its history says why.

Each run says which it had in its history.

## Some scripts

Let a group read what was imported (**An import finished**):

```bash
# sample: group-read.sh
set -eu
if [ -n "$AXIS_FILE_PATH" ] && [ -f "$AXIS_FILE_PATH" ]; then
    chmod g+r -- "$AXIS_FILE_PATH"
fi
```

This needs **Sandbox** set to **unconfined**, and a mount that Axis may write
to. For an imported file that is a hard link, it changes the download's file
too, because they are one file.

Keep a list of what conversions saved (**A conversion finished**):

```bash
# sample: saved.sh
set -eu
saved=$(( ${AXIS_SIZE_BEFORE:-0} - ${AXIS_SIZE_AFTER:-0} ))
printf '%s\t%s\t%s\n' "$(date -u +%F)" "$saved" "$AXIS_FILE_PATH" >> "${STATE_DIR:-/config/axis-scripts}/saved.tsv"
```

Do one thing for several events:

```bash
# sample: by-event.sh
set -eu
case "$AXIS_EVENT" in
download.started)    echo "started: $AXIS_RELEASE" ;;
download.finished)   echo "finished: $AXIS_RELEASE" ;;
conversion.started)  echo "converting: $AXIS_FILE_PATH on $AXIS_WORKER" ;;
conversion.finished) echo "converted: $AXIS_FILE_PATH in $AXIS_DURATION_S seconds" ;;
*.failed)            echo "failed: ${AXIS_ERROR:-no reason given}" >&2 ;;
esac
```

## Let a script decide

**Decision script** is asked before something happens. Under **Decisions to
ask a script for**, write which, one a line, such as `purge.before`. The
decisions it can be asked for are `convert.before`, `grab.before`,
`import.decide`, `purge.before`, `release.judge`, `replace.before`,
`request.decide` and `search.sources`. Axis asks Run scripts at these alone,
and when it cannot answer (it is not running, or a rule's arguments are
wrong) holds these alone: with none written, Run scripts holds nothing. Naming
decisions without choosing a **Decision script** keeps Run scripts from
starting, and the page says why.

| Exit status | What it says |
| --- | --- |
| 0 | No objection: Axis does what it would without the script. |
| 10 | No. The first line it writes says why. |
| 11 | Later. The first line it writes is in how many seconds. Only for `convert.before` and `grab.before`. |
| 20 | Approve. Only for `request.decide`, and only when **Let plugins approve requests** is on (**System**, then **General**, then **Settings**, Requests). Elsewhere, and while it is off, it counts as 0. |
| anything else, or no answer in time | It could not say. Axis does what [the decision](PLUGIN-EVENTS.md) says for that: what could lose a file is held for you, and everything else goes on. |

This one keeps every file bigger than 40 GiB from being deleted or replaced:

```bash
# sample: gate.sh
set -eu
if [ "${AXIS_SIZE_BYTES:-0}" -gt $((40 * 1024 * 1024 * 1024)) ]; then
    echo "It is bigger than 40 GiB."
    exit 10
fi
exit 0
```

Axis waits for it. Keep it short: five seconds unless you change **Decision
script: seconds it may take**, and `release.judge` is asked for every release
of every search.

## What can go wrong

| What you see | Why |
| --- | --- |
| "No plugin folder is set" | `AXIS_PLUGINS_DIR` is not set where Axis was started. |
| "which this Axis does not allow" | **Sandbox** is **unconfined**, and `AXIS_PLUGINS_SCRIPTS_UNCONFINED` is not `true`. |
| "can be written by its group" | The script, or a folder on the way to it, is writable by its group. Scripts are run as they are, so no group may write them: `chmod g-w`. |
| The script is not found, or "writable by others" | It must be in `scripts` in the plugin folder, with a name of letters, digits, `-`, `_` and `.`, owned by root or Axis's user, and not writable by others. A symbolic link is refused. |
| `$'\r': command not found` | The file has Windows line ends. |
| It works in a terminal and not in Axis | It has another user, another `PATH`, and the paths of Axis's container. Let it write `id` and `ls -l` of the path. |
| "No rule is for this event, or the rule has no script." | The test event is not one that a rule is for. |
| The script was stopped | It took longer than its seconds, or it wrote more than fits. |
| "Permission denied" or "Operation not permitted" for a path | The script is confined. List the folder under **Folders scripts may write**, or, for `chmod`, `chown` and `touch` of a file that exists, choose **unconfined**. |
| "It was not run, because its sandbox could not be set up" | The sandbox is enforced and this machine lacks a layer, or a folder listed is not there. **System**, then **Health**, then **Helper programs** says which. |

## Verified

- Every sample on this page is taken from this page and run by the test suite
  (`tests/test-plugin-docs.c`).
- Titles with quotation marks, `$()`, line ends, a leading `-` and bytes that
  are no text, the variables, exit statuses, timeouts, children that stay
  behind, retries and a stop in the middle are covered by the test suite
  (`tests/test-plugin-builtins.c`).
- Not run on a real server.
