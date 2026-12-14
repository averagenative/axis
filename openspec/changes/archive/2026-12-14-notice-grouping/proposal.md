# Notices that say what failed, grouped by title

## Why

A Matrix room filled with lines such as "Download failed: The Lantern Keepers (2031). Aborted, cannot be completed - https://sabnzbd.org/not-complete", 15 in a row for one series. Each line named the series but not the episode or the release, gave the download client's words and its link to its help, said nothing of what Axis does about it, and linked to no page where a person could act. And a burst of automatic work on one title became a wall of messages.

## What changes

- **A failure says what failed, why, and what Axis does.** The download layer records why a download failed in Axis's plain words, with the kind of the reason (`incomplete`, `repair`, `password` and so on), and without the client's web addresses (`download.failure`, migration `20261213194955_notice_grouping.sql`). The Downloads page and the title's history show the same words. A text that Axis does not know is kept, without its addresses.
- **What a notice names.** The events of grabs, downloads (but `download.progress`), imports and `file.linked` carry the episodes (`episodes` such as `S05E03`, `episode_count`, `season`), the page where a person acts on it (`link`), and whether a person asked for it (`by_hand`). `download.failed` and `download.gone` carry what Axis does (`blocklist`, `retry`) and, for a series, how many aired, monitored episodes still have no file (`missing`); `download.failed` carries `failure`. The Webhook notifier's line names the episodes and the release, says why, says what Axis does only when the event says so, and ends with the absolute link.
- **Group repeated events.** Each Webhook notifier destination has **Group repeated events** (**Off** or **By title**, default **By title**), **Quiet time** (5 minutes) and **Longest wait** (30 minutes). With **By title**, the first automatic event of a kind for a title is sent at once, and the next ones of that kind are held and sent as one summary when the title has been quiet for the quiet time, or at the longest wait. A summary of one event is that event's own line. What a person asked for, the two events of **Needs attention**, `import.needs-review`, `import.partial` and a test are never held. The upgrade sets **By title** on every destination in use.
- **A tick for plugins.** `AxisPluginInfo` gets a `tick` member, appended: Axis calls it about every 30 seconds and once soon after it starts, so a plugin can send what it held without waiting for an event. A plugin built before has none.
- **The Notices page** shows the three settings on a destination's form, checks them in plain words, and says in the destinations' table how each destination groups.
- **A JSON destination** gets a summary as one event named `summary`, whose fields say what it stands for. A single event keeps its fields.

## What does not change

- The plugin **Quiet hours** holds back automatic grabs and conversions, not notices.
- The events and fields that a plugin had before, and the wording of the two events of **Needs attention**.
- When a download is blocklisted or searched for again.

## Impact

- Capabilities: `plugins` (three new requirements), `downloaders` (one new requirement).
- Code: `src/download/axis-download-words.[ch]` (new), `src/download/axis-download-track.c`, `src/acquire/axis-acquire-follow.c`, `src/web/axis-web-downloads-pages.c`, `src/plugin/include/axis-plugin.h`, `src/plugin/axis-plugin-deliver.c`, `src/plugin/axis-plugin-manager.[ch]`, `src/plugin/axis-plugin-private.h`, `src/plugin/axis-plugin-catalogue.c`, `plugins/webhook.c`, `src/web/axis-web-notify.c`; the other built-in plugins and the examples set the new member.
- Migration: `20261213194955_notice_grouping.sql`.
- Tests: `tests/test-download-words.c` (new), `tests/test-plugin-builtins.c`, `tests/test-plugin-events.c`, `tests/test-web-notify.c`, `tests/test-db-migrate.c`, `tests/test-download-sabnzbd.c`, `tests/fuzz/fuzz-download-sabnzbd.c`, `tests/plugins/test-all.c`.
- Documentation: `docs/26-get-notices-outside-axis.md`, `docs/PLUGIN-EVENTS.md`, `docs/PLUGIN-API.md`, `docs/28-write-a-plugin.md`, `openspec/project.md`.
- Not run: a real service, a real library, a browser.
