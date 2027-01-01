# Use plugins

This page shows you how to turn plugins on, switch one on, set it up, and get
out of trouble when one misbehaves. Allow about 10 minutes.

A plugin is a small program that runs inside Axis. It can hear about what
happens (a download finished, a conversion failed), be asked before something
happens (before a release is grabbed, before a file is deleted), show
something on the dashboard, and bring a kind of indexer, download client or
details provider. [Plugin events and decisions](PLUGIN-EVENTS.md) lists all
of it. The events of grabs, downloads and imports, and the decisions about
them, cover books as well as movies and series. For music:

- **Decisions**: a plugin is asked about an album's searches, releases, grabs
  and imports as it is about a movie's. It is also asked before an import
  replaces a song's file, and before a song's file is deleted from the recycle
  folder.
- **Events**: the events of downloads and imports are made for albums too. A
  grab of an album makes no event. An event of an album's download has no link
  to a page.

Axis brings five plugins. Each is off until you switch it on:

| Plugin | What it does | Page |
| --- | --- | --- |
| **Run scripts** | Runs your scripts when something happens, or to decide whether it may | [Run scripts on events](25-run-scripts-on-events.md) |
| **Webhook notifier** | Tells Discord, ntfy, Gotify, a Matrix room or your own server | [Get notices outside Axis](26-get-notices-outside-axis.md) |
| **Release rules** | Refuses or prefers releases by rules of your own | [Filter, delay and protect](27-filter-delay-and-protect.md) |
| **Quiet hours** | Holds back grabs and conversions at certain hours | [Filter, delay and protect](27-filter-delay-and-protect.md) |
| **Keep list** | Files that are never replaced, converted or deleted | [Filter, delay and protect](27-filter-delay-and-protect.md) |

## Before you begin

Read what a plugin can reach, because it is everything:

- A plugin runs inside Axis **with all that Axis has**: your media, the
  database, the passwords and keys stored in it, and the network.
- When a plugin crashes in its own code (a bad pointer, a call through a bad
  function pointer, one of the C library's plain string and memory functions,
  such as `strlen()` or `memcpy()`, given a bad pointer; guide 28 lists them),
  Axis takes it out of service and goes on. When it crashes anywhere else (in
  GLib or another library, in one of Axis's functions it called, in a thread
  of its own), calls `abort()`, or damages the heap, Axis ends, is started
  again by your container or service, and leaves the plugin out. Neither is a
  wall around it. A plugin that means harm can do harm, and a plugin with a
  bug can damage Axis's memory in a way that nothing notices.
- A plugin that does not answer in time is taken out of service too, and
  what it asks of Axis afterwards is refused. Its thread cannot be ended:
  each plugin may tie up at most twelve of Axis's threads this way, and its
  page says how many it holds.
- Switch on only what you trust, as you would a program you install.

You need access to Axis's environment or its configuration file, a way to
restart it, and an administrator's account. You also need an x86-64 machine:
on ARM64, Axis loads no plugin for now and says why (see
[What can go wrong](#what-can-go-wrong)).

## Turn plugins on

1. Set `AXIS_PLUGINS_ENABLED` to `true`. In the configuration file it is
   `enabled` in the `[plugins]` section. This cannot be done on a page.
2. For plugins or scripts of your own, make a folder and name it in
   `AXIS_PLUGINS_DIR` (`dir` in the configuration file). The plugins Axis
   brings need no folder; **Run scripts** needs one with `scripts` inside it.

   ```text
   plugins/
     hello.so
     scripts/
       on-finished.sh
   ```

   The folder, everything in it, and every folder on the way to it must
   belong to root or to the user Axis runs as, and must not be writable by
   anybody else: a plugin by its group only when Axis's user is in that group
   (a plugin runs only as the file you approved). A script, and every folder
   on the way to it, must not be writable by its group at all, whichever
   group: a script is run as it is, so a member of a group Axis's user shares
   could change what Axis runs. A symbolic link is followed only when it stays
   inside the folder. Axis refuses what is not so, and says why.
3. In a container, mount the folder read-only:

   ```yaml
   environment:
     AXIS_PLUGINS_ENABLED: "true"
     AXIS_PLUGINS_DIR: /plugins
   volumes:
     - /path/to/plugins:/plugins:ro
   ```

   In Kubernetes, a ConfigMap volume cannot hold scripts, and might not hold
   plugins either. Every file and folder in a ConfigMap volume is a symbolic
   link into a hidden folder of the ConfigMap's own. To put a file under
   `scripts/`, you name it in `items[].path`, and the `scripts` folder is
   then a link. Axis refuses a link among the folders on the way to a script,
   so put scripts on another kind of volume, one whose folders are real
   folders, such as a persistent volume. For plugins, keep `defaultMode` at
   `0644` so that the files are not writable by their group; with `fsGroup`
   they belong to the pod's group.

   ```yaml
   securityContext:
     fsGroup: 1000
   volumes:
     - name: plugins
       configMap:
         name: axis-plugins
         defaultMode: 0644
   ```

   This recipe has not been tried in a Kubernetes cluster. The folder that
   the kubelet makes for a ConfigMap might be writable by other users, which
   Axis refuses for plugins too. If Axis refuses the folder, it says why; use
   another kind of volume then.

4. Restart Axis.

## Switch a plugin on

1. Go to **System**, then **General**, then **Plugins**. The table lists every plugin found.
2. Open the plugin. For one that was never loaded, Axis knows nothing but its
   file: it does not run a plugin to find out what it is. (Of its own five it
   knows.)

   ![The Plugins page: five plugins, two of them on](images/24-plugins.png)

3. Read the notice, and choose **Approve this file and switch it on**.
   What you approve is that exact file, by its SHA-256. The page shows it, so
   you can compare it with the one the author published.

   ![The card This plugin of Release rules: its file, where it comes from, its SHA-256, the notice, and the button Approve this file and switch it on](images/24-plugin.png)

## Set it up

After it was switched on, the plugin's page has the card **Settings**. Change
them and save. Axis stops the plugin and starts it with the new settings. A
plugin that does not accept them says why.

A password or a token is never shown again after you saved it. Leave the box
empty to keep it. To remove it, use the button under the settings.

Plugins that hear events have **Send a test event**. It sends a made-up event
to that plugin now. Axis touches nothing of your library. What the plugin
does with it is the plugin's business: a script that deletes things deletes
them, unless it looks at `AXIS_IS_TEST`.

## Read a plugin's state

| State | What it means | What to do |
| --- | --- | --- |
| **On** | It runs. | |
| **Off** | It is not loaded. | |
| **Not started** | It did not accept its settings, or another plugin it needs is not on. | Read the reason on its page. |
| **Faulted** | It crashed or did not return, and was taken out of service. | Read **Last fault**. Tell its author. Select **Try the plugin again**. |
| **In quarantine** | It crashed, or Axis ended while it was being called, and it is not loaded at a start. | The same. |
| **File changed** | Its file is not the one you approved. | If you changed it, **Approve the changed file**. If you did not, find out who did. Its page shows the name, events and decisions of the file approved before: Axis runs none of the new file's code until you approve it. |
| **Cannot be loaded** | It is not a plugin, or for another version of Axis. | Read the reason on its page. |
| **File gone** | It is switched on and its file is not there. | Put it back, or switch it off. |

A plugin that is switched on and does not run is under **Needs attention**.

## Release what is held

Some plugins may say no before a file is replaced, converted, imported or
deleted. If such a plugin is switched on and cannot answer, Axis does not
guess: it does nothing, and lists it under **Plugins**, **Held for you**.

- **Release** lets that one thing go on, past that one plugin. It holds for
  seven days.
- To let everything go on, repair the plugin, or switch it off. What it held is
  then held no more.
- Turning plugins off altogether (`AXIS_PLUGINS_ENABLED`) does not let it go on:
  what a plugin that is switched on guards stays held, and **Plugins** lets you
  switch that plugin off.
- A plugin that was switched on and could never be loaded guards nothing: Axis
  does not know yet what it would guard.
- Axis's own plugins are another file after an update of Axis. One you had
  switched on is approved again by itself when its file is the one that
  version of Axis brought (Axis knows their SHA-256); **Approved by** says so.
  Any other file of the same name is **File changed** until you approve it.

## Start Axis without plugins

If Axis does not start, or ends again and again, start it once with
`--no-plugins`. No plugin is loaded, and **Plugins** still lets you switch
one off. What a plugin guards is held meanwhile.

You rarely need this. A plugin that was being called when Axis ended is in
quarantine at the next start.

## What can go wrong

| What you see | Why |
| --- | --- |
| **Plugins are off** | `AXIS_PLUGINS_ENABLED` is not `true` where Axis was started. |
| The plugin you put there is not listed | Its name must end in `.so`, begin with a letter, and have only lower-case letters, digits and `-`. Choose **Read the folders again**. A `.c` file can be switched on only where there is a compiler ([Write a plugin](28-write-a-plugin.md)). |
| "writable by others", "a group that Axis's user is not in", or a wrong owner | See [Turn plugins on](#turn-plugins-on), step 2. A folder that is a symbolic link is refused as well, and so is a link that leads out of the folder. |
| "loads the library ... by its path", or "RPATH or RUNPATH" | The plugin would load a file that is not part of what you approved. Build it against libraries by their names (`-lname`), without `-rpath`. |
| "Plugins are on, but cannot run on this machine" | The C library has no `_dl_find_object()` (glibc older than 2.35), or the processor is not x86-64 (on aarch64 the recovery of a plugin's faults is not proved yet). Axis starts as with `--no-plugins`: it loads no plugin, and holds what one that is switched on has a say in. The log and the Plugins page say why. |
| Axis ended and started again by itself | A plugin damaged Axis's memory, called `abort()`, or crashed inside a library, where a lock may be held for ever. Axis does not go on after that: it ends, your container or service starts it again, and the plugin is in quarantine. |
| "plugins rest until Axis is restarted" | Too many calls of plugins crashed or did not return (32 of Axis's threads), or this plugin's did (12). Each leaves a thread behind that only a restart gives back. |
| A plugin's indexer or client is not offered | Axis takes these when it starts. Restart it after you switch the plugin on. |

## Verified

- The states, the approval, the settings, the holds and who may use the pages
  are covered by the test suite, with real plugins, a real database and real
  requests (`tests/test-plugin-manager.c`, `tests/test-web-plugins.c`).
- Crashes of every kind, endless loops and damaged memory are covered in the
  debug build, the release build and with the sanitizers
  (`tests/test-fault-guard.c`, `tests/test-plugin-quarantine.c`).
- The whole daemon was started with plugins off, on, crashing, hanging and
  with `--no-plugins` (`tests/test-daemon.c`).
- Links inside the folder and plugins of the daemon's own group were tried as
  Kubernetes lays them out, and group-writable scripts refused, in the tests
  (`tests/test-plugin-trust.c`); not in a cluster.
- An earlier version ran on one home server for some hours, with no plugin
  switched on; not looked at in a browser on a phone. Three automated
  reviewers read the change; no person has.
