# Loadable plugins

## Why

Axis cannot be extended without changing and rebuilding it. A person who wants a script run when a download finishes, a release refused by a rule of their own, or a file never purged has to ask for a feature. The record of decisions says "No loadable plugins", for a good reason: "A crash in one cannot take the daemon down" is why ffmpeg and yt-dlp are subprocesses. This change proposes to replace that decision, and says what is given up.

## What changes

- Plugins written in C are loaded when the daemon starts. They are off until `AXIS_PLUGINS_ENABLED` is set, and each is off until an administrator enables the exact file (its SHA-256). Code arrives only as files in a directory; the web interface accepts none.
- A fault in a plugin's code is unwound to where Axis called it, and the plugin is disabled. A call that runs too long is abandoned, and the plugin is disabled.
- Events (a download finished, a conversion failed, and others) are recorded in the transaction that made them true and are delivered afterwards, at least once. Decision hooks are asked before a transaction begins.
- A decision hook that guards a file against deletion or replacement holds the action for a person when its plugin fails. Any other decision continues as if the plugin were not there.
- The normal image loads built plugins and has no compiler, as before. A second image has one and compiles C sources through crispy.
- The decision in `openspec/project.md` becomes "Compiled in, plus loadable plugins that are off by default".

## What is given up

- A plugin has all that the daemon has: media, database, saved credentials, network. It is not sandboxed, and it can bypass the outbound binding.
- Damage to memory is not undone. A plugin can corrupt memory in a way that no guard sees.
- The fault that the C library itself reports (a double free, a smashed stack) still ends the daemon: see `design.md`.

With plugins off, which is the default, no plugin code is loaded and no signal handler is added.

## Impact

- Capabilities: `plugins` (new); `module-management`, `settings`, `deployment`, `web-shell`, `user-documentation` (changed).
- Code: `src/plugin/`, `src/web/axis-web-plugins*.c`, `deps/crispy`, and the places that emit events or ask hooks.
- Migrations: 0101 (one, after main's 0100).
- Not run: the independent security review that a change to security needs. It is outstanding.
