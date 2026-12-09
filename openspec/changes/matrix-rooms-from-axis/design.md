# Design

## Where the token waits between steps

Signing in gives a token, and the room is chosen on a later page. The token must survive between the two without being put into a page. Two ways were weighed.

- **Save the destination first, and choose its room after.** Rejected. A Matrix destination without a room is refused by the plugin's `activate()` (`matrix_problem()`), so saving one stops the plugin for every destination until a room is chosen. Making `activate()` take it changes the plugin's contract and the page's copy of its checks (`/web-notify/checks-agree`), and a setup left half done keeps a destination in use that fails every event.
- **A sign-in that waits in memory.** Chosen. Nothing is saved until the room is chosen, so the plugin keeps running as it was, and a setup that is left costs nothing but a token in memory.

How it holds:

- The Notices page keeps one waiting sign-in for each administrator, by user name, in the daemon's memory alone: the homeserver's address, the token, the account's Matrix id as the homeserver gave it, whether Axis made the token by signing in, the destination it is for (a new one, or place N with the id of the destination there when the setup began), and a random id. A restart forgets it.
- The forms of the later steps carry the random id (`setup`), never the token. A post whose id is not the waiting one changes nothing: the sign-in expired, or a newer one replaced it.
- The token is wiped (`axis_secret_free()`) when the sign-in ends: 15 minutes after its last use, when the same administrator signs in again, when a room is chosen or created (the token is then the destination's), on **Start again**, and when the daemon stops. At most 8 wait at once; a ninth pushes out the one used least recently.
- Only the main loop touches the table. A step copies what it needs into its work before the work goes to a worker thread, and marks the sign-in busy, so that a second click while the first runs is refused rather than adding two destinations or creating two rooms.
- The destination is then saved by the page's own `save()`, with the form's checks, the place's id and the writing lock: a destination that was removed or replaced meanwhile is not touched (the page says so, as for a form drawn before a change).

## Who makes the calls

Every call to a homeserver goes through `axis_plugin_http_send()`, which `src/plugin/axis-plugin-host.c` adds beside `host->http()`. Both run the same checks (method, address, header name and value, body size) and the same `do_http()`: a session of the plugins' purpose (`AXIS_HTTP_PURPOSE_PLUGIN`: `GET`, `POST` and `PUT` to the address's own origin), traffic `AXIS_OUTBOUND_TRAFFIC_PLUGIN` (bound as an indexer's when `AXIS_OUTBOUND_BIND` is set), a redirect followed only to the same origin and never for a `POST` or `PUT`, an answer of at most 1 MiB, and an error cleaned of the path, the host and the token. The timeout is the Webhook notifier's **Seconds each may take** (15 by default, at most 25), for each call. So a homeserver is reached during setup exactly as it is reached when a notice is sent, and there is no second HTTP path. The page itself never names the plugins' purpose, which only the plugin host may (`/http/only-download-code-may-post`).

The token goes in `Authorization` after `Bearer `, as the plugin sends it. The password goes only in the body of the login request, which no error message holds.

## The calls

| Step | Call | Notes |
| --- | --- | --- |
| Sign in | `GET /_matrix/client/v3/login`, then `POST /_matrix/client/v3/login` | The first says whether `m.login.password` is offered. The body is `{"type": "m.login.password", "identifier": {"type": "m.id.user", "user": ...}, "password": ..., "initial_device_display_name": "Axis notices"}`, written by hand into a buffer that is wiped after the call. |
| A token by hand | `GET /_matrix/client/v3/account/whoami` | Checks the token and gives the account's id. |
| List the rooms | `GET /_matrix/client/v3/sync` with a filter | See below. |
| Choose a room | `GET /_matrix/client/v3/joined_rooms`; for a room the account is not in, `POST /_matrix/client/v3/join/{roomId}`; then `GET .../rooms/{roomId}/state/m.room.encryption/` | Accepts an invitation, and refuses a room that is encrypted (one joined now, or one a form names although the list did not offer it). |
| Create a room | `POST /_matrix/client/v3/createRoom`, then `GET .../state/m.room.encryption/` | `{"name": ..., "topic": "Notices from Axis", "preset": "trusted_private_chat", "visibility": "private", "invite": [...]}`. |
| Find a person | `POST /_matrix/client/v3/user_directory/search` | `{"search_term": ..., "limit": 10}`. |
| Start again | `POST /_matrix/client/v3/logout` | Only for a token that Axis's own sign-in made. |

**One `/sync`, not one call per room.** `/joined_rooms` and then each room's name, alias and encryption state is two or three requests for each room, and every request of `axis-http.c` makes a connection of its own: a hundred rooms would be up to 300 connections and handshakes. One sync with a filter answers all of it in one request: the state events `m.room.name`, `m.room.canonical_alias` and `m.room.encryption` of every joined room (the timeline limited to those types and to 1 event), the stripped state of every invitation, and no presence, account data, receipts or typing. `set_presence=offline` keeps the sign-in from showing the account as online. The request carries a `timeout` under a second that differs from one request to the next: an initial sync returns at once whatever its timeout, and a homeserver that keeps a sync's answer for a while for the same request (Synapse does, two minutes by default) then answers anew. An answer over 1 MiB (an account in about a thousand rooms) is refused by the size cap, and the page says to type the room id by hand.

**A created room is checked for encryption.** A homeserver can turn on encryption for every new private room by its own setting (Synapse's `encryption_enabled_by_default_for_room_type`). Axis does not ask for encryption, reads the room's encryption state after creating it, and does not use a room that has it. The page names the room so that a person can remove it.

**`trusted_private_chat`** gives each person invited the same power as the creator. The account Axis signed in with is usually made for Axis, and the person invited can then manage the room (rename it, invite others) without it.

## What the homeserver says

Everything a homeserver answers is untrusted data. `src/web/axis-matrix-parse.c` reads it, and the fuzz target `fuzz-matrix-parse` holds its promises:

- A room id is taken only when it passes the plugin's own rule for a room (`room_problem()`, the copy of `matrix_problem()`); a Matrix id only when it begins with `@`, has a `:` and a server after it, has no space or control character, and has at most 255 bytes; a token only when it has 1 to 1,024 printable ASCII characters without a space. What fails is left out.
- A name, an alias and a display name are made valid UTF-8, each control, format and separator character becomes a space, and they are cut to 80 characters. The element builder escapes them on output. None is ever put in an address, a log line or a header.
- The page lists at most 100 rooms the account is in and 20 invitations, by name, and counts the rest; it reads at most 1,000 of each. A search shows at most 10 people.
- An error is said from the status alone, in Axis's own words ("The homeserver refused the user name or the password (it answered 403)."). The homeserver's own error text is not shown.

## Busy limits and the log

At most 4 Matrix steps run at once on the page, each on a worker thread, apart from the page's other work. Each step that changes something writes an audit line without a secret, a password, a token, an address or a Matrix id: `notices matrix signed in`, `notices matrix token taken`, `notices matrix room created` (each with ` refused` when the step did not work, a form's mistake included), `notices matrix sign-in ended`, and the page's own `notices added` and `notices changed` for the destination that is saved.

## Routes and fields

All are `AXIS_WEB_ROUTE_ADMIN`, with the session's CSRF token on every post, and answer 404 while plugins are off.

| Route | Fields |
| --- | --- |
| `GET /admin/notices/matrix` | `for` (1 to 5) to change that destination; none for a new one |
| `POST /admin/notices/matrix/sign-in` | `homeserver`, `user`, `password`, `for`, `place` |
| `POST /admin/notices/matrix/token` | `homeserver`, `token`, `for`, `place` |
| `GET /admin/notices/matrix/rooms` | none |
| `POST /admin/notices/matrix/rooms` | `setup`, `room`; for a new destination also `name`, `events:shown` and `events:<event>` |
| `GET /admin/notices/matrix/create` | `find` (a search of the user directory), `invite` (fills the field) |
| `POST /admin/notices/matrix/create` | `setup`, `room_name`, `invite`; for a new destination also `name` and the events |
| `POST /admin/notices/matrix/cancel` | `setup` |

A step that succeeds sends the browser to `/admin/notices` with `done=matrix-added` or `done=matrix-saved`.

## Left for later

- `.well-known` discovery, single sign-on, and several people to invite.
- Choosing another room with a destination's saved token: it needs a way to read a plugin's secret back inside the daemon, which nothing has today.
- Logging out a sign-in's token when it expires unused: it needs a worker thread at expiry. Until then, the guide says where to sign the session "Axis notices" out.
