# Tasks: notices outside Axis

The work is in seven slices. Each is built, tested with its own test programs, and committed alone; the four gates run on the change's final code before the merge. Every scenario in the spec deltas has a task for its test, named by the test's path. Where it can be done, see the test fail with its check switched off before the slice is committed.

Size says who can build a slice: **simple** is a slice a cheaper agent can build from this file and `design.md`; **hard** needs one that reads the code around it closely.

Order: slices 1, 2 and 3 do not depend on each other. Slice 4 needs 3. Slice 5 needs 2 and 4. Slice 6 needs 4, and shows Matrix's fields once 5 is built. Slice 7 comes last. A slice with a migration takes the next free number when it is built.

## 1. The bell tells (hard)

Build:

- [x] 1.1 Migration: `attention_told` (the columns of `design.md`, "What is remembered"; the kind's form and the subject's length as `attention_dismissal` has them; severity 1 to 3; the sentence at most 1,000 characters; the link at most 300 and beginning with `/`) and `attention_tell(p_items jsonb, p_unknown jsonb, p_whole boolean, p_now timestamptz, p_started timestamptz, p_quiet interval, p_settle interval) RETURNS integer`: raised for a notice with no row and for a level that rises; the row updated for every notice on the board; `gone_since` written by a whole reading for a row not on the board and not covered by `p_unknown`, and cleared for one that is; ended, and the row deleted, once `gone_since` is `p_quiet` old, and for a row told before `p_started` not before `p_started + p_settle`; `plugin_emit()` with the entity `attention:<kind>/<subject>`; returns the number of rows still gone. `data/schema-manifest.txt` written again.
- [x] 1.2 `src/plugin/axis-plugin-catalogue.c`: `attention.ended` and `attention.raised`, first in the sorted table, with `notice subject text link count since state old_state`; `made_up()` in `axis-plugin-deliver.c` gets the six new fields (a disk named "Example disk", offline for 10 minutes).
- [x] 1.3 `src/web/axis-web-attention.c` and `.h`: `reading_done()` builds the payload after the merge (every item, its sentence joined from text, name and tail; the not-known keys; whether the reading was whole); the next reading's thread runs `attention_tell()` before its sources; a waiting payload marks the board stale; it runs only when the signature changed since the last tell that worked, when the last left rows gone, at the first reading after a start, or after a failure; `p_now` is the reading's `now_us`, and `p_started` the start, both with the tuning's clock offset; `AXIS_ATTENTION_TOLD_QUIET_S` (300) and `AXIS_ATTENTION_TOLD_SETTLE_S` (3600) in the header, and `quiet_ms` and `settle_ms` in `AxisAttentionTuning`; `axis_web_attention_set_telling()`, off until it is called.
  As built, only a payload made because what is told changed marks the board stale; one made because notices wait to be told ended, or after a failure, waits for the next reading (at the latest the period's minute), and the change is judged with the not-known keys and the whole flag as well: see "As built (slice 1)" in `design.md`.
- [x] 1.4 `src/axisd/main.c`: telling on after `axis_web_attention_start()` when a plugin manager was made; off in `on_lock_lost()`, on again in `on_lock_regained()`.
- [x] 1.5 `src/web/axis-web-meta.c`: `meta.refused` answers "not known" for a provider that has not answered a request since the start; a field of `AxisMetaProviderStatus` says so if none does today.
- [x] 1.6 Read each source whose wait is measured in memory (the outbound interface, media servers, workers, reverse proxies): its notice must be back within the hour after a start, or it answers "not known" until it can tell. Write in `design.md` what was found and what was changed.

Documentation:

- [x] 1.10 `docs/PLUGIN-EVENTS.md`: a section "Needs attention" with the two events and their fields, the six new variables, and a line under "How events are delivered": these two are written by Axis's readings of the notices, not by a change, and the reading that writes the first comes at least 10 seconds and at most 60 seconds after the reading that changed the bell.
- [x] 1.11 `openspec/project.md`, "Known limits", "Needs attention": what is told and when, the five minutes, the hour after a start, that the sentence is kept while a notice lasts.

Tests, `tests/test-plugin-events.c` (calls of `attention_tell()` in the table of cases):

- [x] 1.20 `/plugin-events/catalogue` reads every migration, not `0101_plugins.sql` alone, and finds the two events written.
- [x] 1.21 `/plugin-events/attention-raised`: a notice with no row is raised, with every field; the same call again writes nothing.
- [x] 1.22 `/plugin-events/attention-level`: a rise is raised with `old_state`; a drop and a number that grows write nothing.
- [x] 1.23 `/plugin-events/attention-ended`: a notice gone for the quiet time is ended with its last sentence, and its row is gone; one gone for less writes nothing.
- [x] 1.24 `/plugin-events/attention-not-whole`: a reading that was not whole, and a kind that is not known, end nothing.
- [x] 1.25 `/plugin-events/attention-settle`: a row told before the start is not ended before the settle time, and is after it.
- [x] 1.26 `/plugin-events/document`: the two events and six variables in `docs/PLUGIN-EVENTS.md`.

Tests, `tests/test-web-attention.c` (the board, a plugin row that listens, the tuning's clock):

- [x] 1.30 `/web-attention/told/raised-once`: Raised once.
- [x] 1.31 `/web-attention/told/more-of-them`: More of them.
- [x] 1.32 `/web-attention/told/level-rises`: A level that rises.
- [x] 1.33 `/web-attention/told/ended-after-quiet`: Ended after five quiet minutes.
- [x] 1.34 `/web-attention/told/back-within-quiet`: Back within five minutes.
- [x] 1.35 `/web-attention/told/dismissed`: Dismissed.
- [x] 1.36 `/web-attention/told/source-cannot-be-read`: A source that cannot be read.
- [x] 1.37 `/web-attention/told/not-known`: Not known yet.
- [x] 1.38 `/web-attention/told/nobody-listens`: Nobody listens.
- [x] 1.39 `/web-attention/told/not-shown`: What was told is not shown.
- [x] 1.40 `/web-attention/told/restart-still-offline`: Still offline after a restart (a second board on the same database).
- [x] 1.41 `/web-attention/told/ended-while-stopped`: Ended while Axis was stopped.
- [x] 1.42 `/web-attention/told/wait-begins-again`: A wait that begins again, with the outbound interface's source.
- [x] 1.43 `/web-attention/told/refused-key-restart`: A refused key across a restart.
- [x] 1.44 `/web-attention/told/plugins-off`: Plugins off (telling never turned on: no row, no event).
- [x] 1.45 `/web-attention/told/telling-off`: The lock lost (telling off, then on: told once). If `tests/test-daemon-lock.c` can run its daemon with plugins on, `/daemon/lock/lost-tells-nothing` there covers `main.c`; otherwise the wiring is read in the review, and the gap is written in `project.md`.
  `tests/test-daemon-lock.c` cannot: its daemons would have to lose the lock while a notice appears and a reading runs, with minutes of real waiting (the board reads every 60 seconds and the readings' clock cannot be moved in a daemon). The board's side is tested here; `main.c`'s wiring is for the review, and the gap is written in `openspec/project.md`.
- [x] 1.46 `/web-attention/told/cost`: a board that does not change runs no statement of telling over ten readings.
- [x] 1.47 The existing `/web-attention/source/provider-refused` and the dismissal tests still pass with "not known" for the refused key.

## 2. `PUT` for plugins (simple)

Build:

- [x] 2.1 `src/core/axis-http.c` and `.h`: `axis_http_session_put()`, as `axis_http_session_post()`, for `AXIS_HTTP_PURPOSE_PLUGIN` only.
- [x] 2.2 `src/plugin/axis-plugin-host.c`: `host_http()` takes `PUT`; another method is answered "The method is not GET, POST or PUT."
- [x] 2.3 `src/plugin/include/axis-plugin.h`: the comment of `method`, and that `PUT` came after the first version. The interface's version stays 1.

Documentation:

- [x] 2.10 `docs/PLUGIN-API.md`: `http` is a `GET`, a `POST` or a `PUT`; `PUT` was added after the first version, and an older Axis answers it with 0 and a reason.

Tests:

- [x] 2.20 `/http/put/plugin` (`tests/test-http.c`): a `PUT` with its body and header reaches the server.
- [x] 2.21 `/http/put/not-a-plugin`: A PUT that is not a plugin's (a download client's and a media server's session; nothing is sent).
- [x] 2.22 `/http/put/redirect`: a `PUT` that is redirected is not followed, on the same host either.
- [x] 2.23 `/plugin-manager/http/put` (`tests/test-plugin-manager.c`): A PUT.
- [x] 2.24 `/plugin-manager/http/other-method`: Another method.

## 3. Values of a plugin that expire (simple)

Build:

- [x] 3.1 Migration: `plugin_data.written_at timestamptz NOT NULL DEFAULT now()` (a default that is not volatile, so the table is not written again). `data/schema-manifest.txt` written again.
- [x] 3.2 `src/plugin/axis-plugin-host.c`, `data_set()`: `written_at` set on every write; a key that exists may be written at the cap of 10,000, and only a new one is refused.
- [x] 3.3 `axis_plugin_deliver_prune()`: values under `tmp:` written more than seven days ago are deleted.

Documentation:

- [x] 3.10 `docs/PLUGIN-API.md`: `data_set`, the cap, and the rule of `tmp:`.

Tests:

- [x] 3.20 `/plugin-manager/data/tmp-expires`: A passing value.
- [x] 3.21 `/plugin-manager/data/own-kept`: A value of its own.
- [x] 3.22 `/plugin-manager/data/at-the-cap`: At the most it may hold. See it fail with the old statement.
- [x] 3.23 `tests/test-db-migrate.c`: the column on a database that holds values.

## 4. Five destinations in the Webhook notifier (hard)

Build:

- [x] 4.1 `plugins/webhook.c`: the 37 settings of `design.md`, "The settings", today's keys for the first destination; `event_timeout_s` 150.
  As built, the services are still JSON, Discord, ntfy and Gotify: `Matrix` joins them in slice 5 (task 5.2), and until then the five `room` settings say that these services do not use them. The plugin's description is unchanged, since Axis's catalogue holds the same words (`axis_plugin_catalogue_own()`).
- [x] 4.2 `event()`: each destination in turn as in "Each destination's delivery": its events, the list under `tmp:settled:<event id>` written after each destination settles, `TRUE` and the list removed when all are settled, `FALSE` otherwise; no list for a test; a test to the destination named by the field `destination`, or to every one in use.
  As built, the list is written after a destination settles only while another destination still wants the event: so an installation with one destination never writes one. After the review, the list keeps a destination that gave the event up apart from one that took it (`1,3:404`); Axis's own retries send to neither, and the first attempt, which "Deliver again" makes once more, sends to one that gave up too. See "As built (slice 4)" in `design.md`.
- [x] 4.3 `answer:<n>` after each attempt, in the form of "What each last answered"; the reason that names each destination, at most 500 characters.
  As built, the reason names each destination also when only one is in use ("Destination 1: The server answered 200."), and the parts share the 500 characters so that every name is in it: a short part is kept whole, and the longer ones share what it leaves.
- [x] 4.4 The line for `attention.raised` and `attention.ended` ("Not working: ", "Waiting for you: ", "Worth a look: ", "No longer needs attention: "), with the link when `axis_address` is set.
  As built, both events get the link, as the `plugins` delta says; a level that is not known reads "Needs attention: ".
- [x] 4.5 `activate()`: every destination in use and `axis_address` checked, a reason that names the destination.
  As built, `axis_address` is checked as `axis_http_origin_parse()` checks an address (no user name or password, no query or fragment, a plain host), but with a path of letters, digits, `-`, `.`, `_`, `~` and `/`; each mistake has a reason of its own. A destination's address is checked for its prefix alone, as before: see the open point at the end of "As built (slice 4)" in `design.md`.
- [x] 4.6 `src/plugin/axis-plugin-deliver.c` and `axis-plugin-manager.h`: `axis_plugin_manager_test_to()`, the Test button's call with one more field.
  As built, the made-up values of a test of `attention.raised` have the `state` `not-working`, and those of `attention.ended` the `state` `ended` and the `old_state` `not-working`, so that a test's line has a level; every other event's `state` is still empty.
- [x] 4.7 The head of `plugins/webhook.c`: the contract with the Notices page (`answer:<n>`, the settings' keys, the field `destination`).

Documentation:

- [x] 4.10 `docs/26`: the settings' new labels, enough for `/plugin-docs/labels`, which reads them without "Destination N: ". The page is rewritten in slice 7.
  As built, `tests/test-plugin-docs.c` removes "Destination 1: " to "Destination 5: " from a label before it looks for it in the page.

Tests, `tests/test-plugin-builtins.c` with its local server:

- [x] 4.20 `/plugin-builtins/webhook/settings-of-before`: The settings of before (today's keys alone, as `webhook_on()` sets them).
- [x] 4.21 `/plugin-builtins/webhook/one-of-two-down`: One of two is down. See it fail without the list.
  After the review, each destination has 2 seconds and the second's server takes 3, and the second attempt waits until that server is done with the first request, so that the first destination has room on a loaded runner.
- [x] 4.22 `/plugin-builtins/webhook/will-not-change`: An answer that will not change.
- [x] 4.23 `/plugin-builtins/webhook/own-events`: Each its own events; and the plugin's subscription is the union of the destinations' events.
- [x] 4.24 `/plugin-builtins/webhook/test-to-one`: A test to one.
- [x] 4.25 `/plugin-builtins/webhook/wrong-destination`: A destination that cannot be used.
- [x] 4.26 `/plugin-builtins/webhook/notice-on-discord`: A notice on Discord, and the end's line.
- [x] 4.27 `/plugin-builtins/webhook/given-up-keeps-list`: an event given up keeps its list, and "Deliver again" sends only to the destinations not settled.
- [x] 4.28 The existing `webhook/*` tests pass unchanged.
- [x] 4.29 `/plugin-builtins/webhook/given-up-then-again`: Given up, then delivered again; and a list read strictly, with a number alone read as one that took it. Seen to fail with a destination that gave up kept as one that took it, and with the first attempt not sending to one that gave up.
- [x] 4.30 `/plugin-builtins/webhook/address-for-links`: An address for links with a password, and the other mistakes, with made-up addresses. Seen to fail with the checks after the scheme switched off.
- [x] 4.31 `/plugin-builtins/webhook/reason-shares-room`: five destinations, and the part of one with a name of 60 characters keeps its end. Seen to fail with every part cut to an equal share.

## 5. Matrix (simple)

Build:

- [x] 5.1 First, read the Matrix client-server specification for each point of `design.md`, "Matrix": the call and its method, the body, `m.mentions`, the transaction id, the answers, the forms of a room id (room version 12 among them), the address. Correct `design.md` and the `plugins` delta where they are wrong, and write what was read and where.
  Note: read on 2026-12-04, v1.19 of the specification; what was read, with the section of each point, is in `design.md`, "Matrix", and what it changed is in "As built (slice 5)". The `plugins` delta needed no change. Not read: what a homeserver does with a message sent in the clear to an encrypted room (the specification does not say).
- [x] 5.2 `plugins/webhook.c`: `Matrix` among the services; the address and the room id percent-encoded into the call; the token after `Bearer ` in `Authorization`; the body; the transaction id; `activate()` checks the room id and that a token is set.
  Note: also the settings' choices and descriptions and the plugin's description name Matrix, in `plugins/webhook.c` and `src/plugin/axis-plugin-catalogue.c`. The address has its trailing `/` removed. The room id is also checked for a length of 2 to 255 bytes and for no control character. The test `PUT` has a transaction id with the time in microseconds, not seconds: see "As built (slice 5)".

Tests, `tests/test-plugin-builtins.c`:

- [x] 5.20 `/plugin-builtins/webhook/matrix/request`: The request.
- [x] 5.21 `/plugin-builtins/webhook/matrix/again`: Tried again.
- [x] 5.22 `/plugin-builtins/webhook/matrix/room`: A room that is not a room id.
- [x] 5.23 `/plugin-builtins/webhook/matrix/mentions`: a title with `@room` in it is in the body as it is, and `m.mentions` is empty.
  Note: the first three tests also hold what the rules ask: `request` has the token, the room and the destination's `header` setting out of every reason, answer and log line when nobody answers, `again` also a 403 (given up) and a 429 (tried again) and two tests with two ids, and `room` the room id of version 12 and a token that is not set. Seen to fail with the room not percent-encoded, with a transaction id that changes at each attempt, with no check of the room, and with no `m.mentions`.

## 6. The page "Notices" (hard)

Build:

- [x] 6.1 `src/web/axis-web-notify.c` and `.h`, registered by the Plugins pages' module: `/admin/notices`, the form of a new and of an existing destination, its posts, the page that confirms a removal, the test's post and the post of the settings for every destination; all `AXIS_WEB_ROUTE_ADMIN`; the work on worker threads, as the Plugins pages do it. The navigation entry "Notices", order 40, `AXIS_NAV_SYSTEM_GENERAL`.
  As built: `/:n` takes one digit from 1 to 5, and the fixed addresses are registered first. While plugins are off only `/admin/notices` answers, and the others 404, a removal without `confirm=yes` too, as the Plugins pages do. `axisd` tells the page whether plugins are off (`axis_web_plugins_set_plugins_off()`), and the manager says why a start loads none (`axis_plugin_manager_get_safe_text()`, new); see "As built (slice 6)".
- [x] 6.2 The first paragraph, and what the page says in each state of `design.md`, "The page Notices".
  As built: a Webhook notifier that never ran shows the state "off" and says to switch it on once, since Axis does not know its settings before; "did not start" has no link, the page itself mends it.
- [x] 6.3 The table of destinations, with what each last answered from the plugin's `answer:<n>`.
- [x] 6.4 The form: the fields, the events with the two of Needs attention first and the five chosen for a new destination, the secrets never shown ("Set. Leave empty to keep it.", "Remove the token"), and the checks of `activate()` made before anything is saved.
  As built: the labels, the help and the services are what the plugin declares, and the Room field is drawn while Matrix is a service. The Matrix checks follow `matrix_problem()` word for word; "Remove the token" on a Matrix destination is refused; the table shows a Matrix destination's room under its service. A new token together with "Remove the token" is a mistake. A refused address of this Axis is not shown again, whatever check refused it.
  After the review: the checks stay a copy (a plugin is one file that links nothing of Axis), the head of `plugins/webhook.c` names them among what the page relies on, and `/web-notify/checks-agree` holds the two to the same verdicts. Each form of a change carries the id of the destination it was drawn for (`place:<n>` in the plugin's store), and one drawn for a destination that was removed since changes nothing (409). "Remove the token" clears the token before the rest is saved; if the rest is then refused, the page and the log say that the token was removed and nothing else saved.
- [x] 6.5 Remove, after a page that asks once more: the destination's settings and secrets cleared, its `answer:<n>` deleted.
  As built: in place, never renumbered; the address first, then the token, then the other parts to their defaults, then `answer:<n>`. A new destination later in that place gets nothing of the old one: the page deletes the place's answer and its token before it writes every part.
  After the review: the destination's id goes first, so that the page that asks, left open, removes nothing once another holds the place; a step that fails after the address is said ("could not clear all of its settings") and logged as `removed in part`. A new destination's leftover token is cleared whatever the view read under the lock says.
- [x] 6.6 Send a test, through `axis_plugin_manager_test_to()`, shown only while the plugin is on.
  As built: a made-up `attention.raised`; a post while the plugin is not on answers 409.
  After the review: an answer that the destination did not take is shown in the notice for a problem, not in the green one; `axis_plugin_manager_test_to()` says whether the plugin took the event, and the Plugins page's Test button does the same (`/web-plugins/review/test-refused`).
- [x] 6.7 The settings for every destination: "Address of this Axis, for links", "Seconds each may take".
- [x] 6.8 A line in the log for each change, with no secret, as the Plugins page writes.

For the page, from the review of slice 4: Remove must clear the destination's settings in place and never renumber the others. An event that is tried again keeps its list of destination numbers (`tmp:settled:<event id>`), so numbers that moved would make a retry skip the wrong destinations. A slot that is removed and filled again while an event's list names it takes over what the list says of it for that event: if the destination before it took the event, the new one is skipped. And which destinations want an event is worked out afresh at each attempt: a destination added while an older event is being tried again is sent that event at the next attempt.

Tests, a new `tests/test-web-notify.c` (the plugins' test fixture, a local server):

- [x] 6.20 `/web-notify/not-admin`: Not an administrator.
- [x] 6.21 `/web-notify/plugins-off`: Plugins off.
- [x] 6.22 `/web-notify/not-switched-on`: Not switched on; and `/web-notify/states`: what the page says when the file changed, when the plugin did not start, and when it is out of service.
  As built: out of service is tested with the file gone (missing). Also `/web-notify/plugins-off/held` (plugins off with a manager that holds what plugins guard), `/web-notify/states/not-loaded` (`--no-plugins`) and `/web-notify/states/no-notifier`.
- [x] 6.23 `/web-notify/add`: Add a destination, and the plugin's page shows it as destination 2.
- [x] 6.24 `/web-notify/mistake`: A mistake. See it fail with the check off.
  As built: also that the page and `activate()` give the same words for every bad address of this Axis and every bad destination address tried, `/web-notify/mistake/matrix` (each bad room and a missing token, against the plugin's reasons; a destination that becomes Matrix; "Remove the token" on one) and `/web-notify/matrix` (the form's Matrix parts, a room saved without spaces, the room in the table, a token kept, and a test sent as a `PUT` with the token after "Bearer "). Seen to fail with the page's check of the address off, with its check of the address of this Axis off, with its check of the room off, with its check of the token off, with the room kept with its spaces, and with the room left out of the table.
- [x] 6.25 `/web-notify/secrets-not-shown`: Secrets are not shown.
  Seen to fail with a secret field filled again.
- [x] 6.26 `/web-notify/test-to-one`: Send a test.
- [x] 6.27 `/web-notify/remove`: Remove.
  Seen to fail with the answer kept, and with the next destination moved into the removed place. Also `/web-notify/add/takes-nothing`.
- [x] 6.28 `/web-notify/five-at-most`: Five at most.
  Seen to fail with a new destination given a place in use.
- [x] 6.29 `/web-notify/forged-form`: A forged form.
  Also `/web-notify/not-there` (numbers that are no destination) and `/web-notify/stored-answers` (what was last answered and names, as stored data, shown as text; seen to fail with the answer put in as HTML).
- [x] 6.30 `/web/nav/system/every-page` (`tests/test-web.c`): the Plugins pages' module is among the modules it registers, and General reads Settings, Modules, File naming, Plugins, Notices: Every System page in one group, and General's pages.

From the review of slice 6:

- [x] 6.31 `/web-notify/stale-form`: the form of Phone, opened before another tab removed Phone and added Watch in its place, changes nothing, and a test afterwards sends Watch's token to Watch's server and nothing to the address the form gave; a post without an id is refused while the place has one; a place set up on the plugin's page has none, its form saves, and is refused once the page has replaced it. And `/web-notify/stale-form/remove`: the page that asks, left open, removes nothing. Seen to fail with the id not compared. And `/web-notify/add/store-full`: with 10,000 values in the plugin's store, a new destination's id is not kept, and the destination is not added. Seen to fail with the store's cap not kept.
- [x] 6.32 `/web-notify/remove-token-first`: "Remove the token" with a new address, and the rest refused by the manager: the token is gone, the address is the old one, the page says "Axis removed the token, but saved nothing else:", the log `changed in part`; then the whole of it, and a test to the new address carries no token. Seen to fail with the token cleared after the save.
- [x] 6.33 `/web-notify/checks-agree`: the page's checks and `activate()`'s on a table of good and bad values, both run. Seen to fail with the page's `%` check off, with its check of a room's control character off, and with a rule added to the plugin alone.
- [x] 6.34 `/web-notify/mistake`: the reviewer's three addresses with a password and another mistake are not filled in again, nor any refused address. Seen to fail with the address cleared only when the reason names a password. `/web-notify/plugins-off`: a removal without `confirm=yes` answers 404. Seen to fail with the 400 first. `/web-notify/test-to-one`: a 500 in the notice for a problem. Seen to fail with every answer in the green notice.

## 7. The guide and the project record (simple)

- [x] 7.1 `docs/26-send-notifications-to-a-webhook.md` becomes `docs/26-get-notices-outside-axis.md`, "Get notices outside Axis", built around the Notices page: before you begin (plugins on, the Webhook notifier on, a VPN); add a destination, in steps ("Open **System**, then **General**, then **Notices**"); the services, Matrix among them; what you hear of (the two events, the waits, five minutes, an hour after a start, that a dismissal changes nothing); send a test; what is sent, and that names of disks and titles reach the service; when a service does not answer, destination by destination; Matrix's account, token and room, marked as written from the specification and not tried; the plugin's own page and its labels; what can go wrong; Verified. It says nothing of e-mail. It says to change a destination on one page at a time, the Notices page or the plugin's own: a form of one page drawn before a change on the other is not refused (`design.md`, "As built (slice 6)").
- [x] 7.2 The links to it: `docs/README.md`, `docs/24-use-plugins.md` (its table: Matrix too), and `tests/test-plugin-docs.c` (the list of pages and the page of `webhook`).
- [x] 7.3 `docs/19-see-what-needs-your-attention.md`: a section that points to page 26 for being told outside Axis, and says that a dismissal changes nothing of it.
- [x] 7.4 `openspec/project.md`: a row in the 1.0 table ("Notices outside Axis, through the Webhook notifier: the bell's two events, five destinations, Matrix, the Notices page", Medium, decided 2026-12-03); the note of row 13 corrected; the capabilities table's `attention` row; "Later" without "notices sent outside Axis", with notices chosen by each user (requesters included), and one line that e-mail is left out (shelved for about a year, and only if someone asks); the roadmap's "Needs attention" corrected; a section "Notices outside Axis" under "Known limits" (not run against the real services; Matrix from the specification; five at most; what stands is not sent to a new destination; a crash may send twice; the plugin's own page shows five groups of settings).
  The section was begun by the fixes after the review of slice 4, with what a destination that is down does to the others; add the rest to it.
- [x] 7.5 A pass in the Google developer style over every page changed, plain ASCII, `make check-made-up`.
- [x] 7.6 `/plugin-docs/links` and `/plugin-docs/labels` pass.

## 8. Review, and what is owed

- [x] 8.1 Archive `add-plugin-system` and `system-menu-groups` before this change: its deltas modify requirements they add.
- [ ] 8.2 An independent review of the whole by someone who did not write it: `PUT` and what may make one, the destinations' secrets on the page and in logs, the page's forms and their checks, the settled lists, and what is told after a restart. Each finding fixed with a test. Not done at the archive of 2026-12-10: no one who did not write it has reviewed the whole.
- [ ] 8.3 Owed, not run: Discord, ntfy, Gotify and a Matrix homeserver, each with a raised and an ended notice and a test; a restart with a notice standing; the Notices page in a browser at 390 and 1280 pixels; ntfy on a phone. Each guide page says what was not run. Run since on a real installation (2026-12-09 and 2026-12-10): Discord, ntfy, Gotify and a Matrix homeserver, each with a test, and a Matrix account that joins the room by itself. Still not run: ntfy and Gotify on a phone.
