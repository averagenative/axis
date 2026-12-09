# Matrix rooms from within Axis

## Why

A Matrix destination on the Notices page needs three things typed by hand: the homeserver's address, a room id that begins with `!`, and the access token of an account. A person finds the token and the room id in the advanced settings of a Matrix client, if the client shows them at all. The owner asked for a way to choose, from within Axis, where the notices go: "a user browser for the matrix server or channel setup", because "otherwise matrix will be hard for most users".

## What changes

- **Sign in from the Notices page.** **Add a Matrix room** (on the Notices page and on the form of a new destination) and **Choose the room by signing in** (on a Matrix destination's form) open a page that signs in to a homeserver with a user name and a password. Axis asks the homeserver for an access token (`POST /_matrix/client/v3/login`, with the device name "Axis notices") and keeps the token alone. The password is never stored, logged or shown. When the homeserver offers no password login, such as a server with single sign-on only, the page says so and points to the other way in: an access token typed by hand, which Axis checks with `GET /account/whoami`.
- **Choose a room.** The page lists the rooms the account is in and the rooms it is invited to, by name (the room's name, else its alias, else its id) with the id beside each, from one filtered `GET /sync`. It lists at most 100 rooms and says how many more there are. An encrypted room is listed and cannot be chosen, since Axis sends plain text. Choosing an invitation joins the room first.
- **Create a room and invite a person.** A room name and the Matrix id of one person: Axis creates a private room without encryption, invites the person, and gives them the same power as the account. The person can be found in the homeserver's user directory, or typed as `@name:server` when the directory is off or empty.
- **Nothing is saved until a room is chosen.** The token waits in the daemon's memory for the administrator who signed in, for 15 minutes after its last use. Choosing or creating a room saves the destination whole, with the same checks as the destination's form. The Webhook notifier keeps running meanwhile, and the plugin does not change.
- **The same way out as the notices.** Every call to the homeserver goes out through the plugin host's HTTP, the function that sends the Webhook notifier's messages: the same outbound binding, origin rule, redirects, size cap and timeout.
- **The guide.** The Matrix part of page 26 begins with signing in and choosing or creating a room. Typing the address, the room id and the token stays as the other way.

## Left out

- Finding the homeserver from a server name through `.well-known`.
- Signing in with single sign-on. A person whose server has only that gets a token from a Matrix client and types it.
- Choosing another room for a saved destination with its saved token. A plugin's secret is never read back out of the plugin's settings, so a person signs in again.
- Logging out a token that a sign-in made and that expired unused. **Start again** logs it out; an expired one stays in the account's list of sessions.
- Inviting more than one person, and encrypted rooms.

## Impact

- Capabilities: `attention`, which holds the Notices page's requirement since `notices-outside-axis`. That change is not archived yet: archive it before this one.
- Code: `src/plugin/axis-plugin-host.c` and `axis-plugin-manager.h` (`axis_plugin_http_send()`, the plugins' own request for Axis's page); new `src/web/axis-matrix.c` and `.h` (the calls to a homeserver) and `src/web/axis-matrix-parse.c` and `.h` (its answers, the checks of an address and an id, and the cleaning of names); `src/web/axis-web-notify.c` (the pages, and the sign-ins that wait).
- Tests: a new `tests/test-web-notify-matrix.c` with a stand-in homeserver; a new fuzz target `tests/fuzz/fuzz-matrix-parse.c`.
- Documentation: `docs/26-get-notices-outside-axis.md`, `openspec/project.md` ("Known limits", "Notices outside Axis").
- No migration. The Webhook notifier, its settings and its contract with the page do not change.
- Review: the change touches outbound requests and secrets (a password and a token), so someone who did not write it reviews it before it is merged.
