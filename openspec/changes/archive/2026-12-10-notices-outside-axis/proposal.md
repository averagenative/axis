# Notices outside Axis

## Why

The bell tells an administrator what needs a person, but only while they look at Axis. A disk that went offline at night, or a download client that stopped answering, waits until someone opens a page. The roadmap had "telling a person outside Axis" as planned and not designed.

The plugins already deliver events to the outside: the Webhook notifier sends one line to Discord, ntfy or Gotify, or the whole event to a server of yours. It has three gaps for this use. The bell's notices are not events, so nothing tells a plugin that something needs attention. The notifier has one address, so a household that wants a phone and a chat room picks one. And it has no Matrix.

The owner decided on 2026-12-03:

- Notices outside Axis are in 1.0, on the plugin route. They need plugins on (`AXIS_PLUGINS_ENABLED`) and the Webhook notifier switched on. There is no separate sender built into Axis.
- No e-mail, at all.
- Notices chosen by each user, requesters included, are Later.

## What changes

- **Two new events from the bell.** `attention.raised` is told when a notice appears under Needs attention, and again when its level rises. `attention.ended` is told when it has been gone for five minutes. Each carries the notice's kind, its subject, its sentence, the path of its page, its number and its level. They are written by the database in the transaction that records what was told, and go through the same outbox as every other event: at least once, with the same id, in order for one notice.
- **What was told is remembered.** A notice is told once while it lasts, across restarts of Axis too. A notice that ends and comes back within five minutes tells nothing. After a start, a notice told before it is not told ended for an hour, so that a wait that began again with the daemon is not taken for an end. A dismissal changes nothing of what is told. Nothing is recorded while plugins are off, or while the daemon has lost its database lock.
- **Several destinations in the Webhook notifier.** Up to five, each with a name, a kind, an address, a token, a header and its own choice of events. The settings that exist today are the first destination: nothing is migrated and nothing changes for an installation that uses one. An event that one destination took and another did not is sent again to the other alone. What each destination last answered, and when, is kept.
- **Matrix as a fifth kind.** A homeserver's address, a room id and an access token. The message is the same line as for Discord, as plain text.
- **`PUT` for plugins.** Matrix's send-message call is a `PUT`. The plugin host takes `PUT` besides `GET` and `POST`, only for plugins. The interface's version stays 1.
- **Values of a plugin that expire.** A value a plugin keeps under a key that begins with `tmp:` is removed by Axis seven days after it was last written. The Webhook notifier keeps what each destination took of an event there.
- **A page "Notices"** under System, General, after Plugins. It lists the destinations, adds, changes and removes them, sends a test to one, shows what each last answered and when, and which events each gets. A new destination starts with a chosen set: something needs attention, it no longer does, a download failed, an import needs a person, an import finished. When plugins are off, or the Webhook notifier is not on, the page says what to do and links to where. It is for administrators only. It writes the plugin's own settings, and the plugin's page keeps working.
- **A details provider's refused key** is not known after a start until the provider answers again. Its notice is then neither shown nor taken as ended. Today it ends at every start and comes back at the first use.
- **The guide.** Page 26 becomes "Get notices outside Axis", built around the Notices page, with Matrix. Page 19 points to it. The events page lists the two events.

## Left out

- E-mail. Shelved for about a year, and only if someone asks.
- Notices chosen by each user, requesters included. Later.
- A built-in sender that works with plugins off.
- A formatted body for Matrix, a room alias in place of a room id, joining a room, and encrypted rooms.
- A priority or a title for ntfy and Gotify that follows the notice's level.
- Sending what already stands when a destination is added.

## Impact

- Capabilities: `attention` (the two events, what was told, the Notices page), `plugins` (`PUT`, values that expire, the Webhook notifier's destinations and Matrix), `web-shell` (Notices and Plugins in General). The deltas of `plugins` and `web-shell` modify requirements that `add-plugin-system` and `system-menu-groups` add. Those two changes are merged and not archived: archive them before this one.
- Code: a migration with the next free number (`attention_told`, `attention_tell()`); `src/web/axis-web-attention.c` and `.h` (the board tells at its next reading); `src/axisd/main.c` (telling on with plugins, off while the lock is lost); `src/web/axis-web-meta.c` (the refused key not known until answered); `src/plugin/axis-plugin-catalogue.c` (two events, six fields); `src/plugin/axis-plugin-deliver.c` (made-up values, a test to one destination); `src/plugin/axis-plugin-host.c` (`PUT`, the time a value was written); `src/plugin/include/axis-plugin.h` (comments only); `src/core/axis-http.c` and `.h` (`axis_http_session_put()`); a second migration (`plugin_data.written_at`); `plugins/webhook.c`; a new `src/web/axis-web-notify.c`, registered by the Plugins pages' module (`axis-web-notice.h` is taken by the line a page draws after an action).
- Tests: `tests/test-plugin-events.c`, `tests/test-web-attention.c`, `tests/test-http.c`, `tests/test-plugin-builtins.c`, `tests/test-plugin-manager.c`, `tests/test-plugin-docs.c`, a new `tests/test-web-notify.c`, `tests/test-web.c` (General's pages), `tests/test-db-migrate.c`.
- Documentation: `docs/26` renamed and rewritten, `docs/19`, `docs/24`, `docs/README.md`, `docs/PLUGIN-EVENTS.md`, `docs/PLUGIN-API.md`, `openspec/project.md`.
- Behavior that differs: with plugins on, Axis records which notices it told and writes the two events when a plugin listens for them. The Webhook notifier's page has five destinations' settings, and its call may take up to 150 seconds instead of 40. A details provider's refused key does not end its notice at a start.
- Upgrade: two migrations. An installation with one destination keeps it as it is, approved and with its secrets. Axis's own plugins stay approved in a newer Axis, so the Webhook notifier is not approved again.
- Review: the change touches outbound requests (`PUT`) and secrets (the destinations'), so it is reviewed by someone who did not write it before it is merged.
