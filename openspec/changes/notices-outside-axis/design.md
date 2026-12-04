# Design

## Decided by the owner

On 2026-12-03 the owner decided that notices outside Axis are in 1.0, on the plugin route: they need plugins on and the Webhook notifier switched on, and there is no sender built into Axis. E-mail is left out. Notices chosen by each user, requesters included, are Later.

## Where a notice is noticed

The bell's notices are not read when a page is loaded. The daemon reads them itself, in the background, from `axis_web_attention_start()` in `src/axisd/main.c` on: once a minute whatever happened, and within 10 seconds of anything that can change them (a job ended, a disk's state changed, a person posted a form). A reading runs every source of a switched-on module on a worker thread, and `reading_done()` merges what they gave into the board on the main loop. A page view draws from the board and runs no statement. So a notice is noticed with nobody looking already, and nothing new is needed for that. Telling the outside rides on the same readings.

## How the events are written

Two ways exist to write an event. The triggers of `0101_plugins.sql` call `plugin_emit()` in the transaction of the change they tell of. And `axis_plugin_note()` (`src/plugin/axis-plugin-deliver.c`) queues an event in memory, which the delivery thread writes with `plugin_emit()` later; `system.started`, `system.stopping` and `system.login-failed` use it, and one that is queued when Axis is killed is lost.

A notice is not a row, so no trigger can see it. A note in memory would be lost on a kill, and could not be tied to a record of what was told. So the events are written by one SQL function, `attention_tell()`, in a new migration. It compares the board with a table of what was told (`attention_told`), changes the table, and calls `plugin_emit()` for each notice raised or ended, in one statement and so in one transaction: the record and the event are both there, or neither is.

- **Who runs it.** `reading_done()` builds the payload after it has merged the board: every item on the board (kind, subject, level, number, since, sentence, path), what the sources said they could not know yet (`axis_attention_not_known()`), and whether the reading was whole. The next reading's thread runs the statement first, before its sources, as it deletes the rows of ended dismissals today. A payload that waits marks the board stale, so that the next reading is within 10 seconds.
- **When it runs.** When the board's signature (`board_signature()`: kinds, subjects, levels, numbers and "newest") changed since the last statement that worked; when the last one left notices waiting to be told ended; at the first reading after a start; and after one that failed. A board that does not change costs no statement.
- **The outbox.** `plugin_emit()` writes the event and one delivery for each plugin that listens, as for every other event: at least once, with the same id at each delivery. The entity is `attention:<kind>/<subject>`, so that the events of one notice reach a plugin in order. While no plugin listens, no event is written, and the record is kept all the same.
- **A stop.** A reading that a stop calls off may not run its statement. The table is the truth, and the first reading after the next start compares with it again.
- **As built (slice 1), two points differ.** Only a payload made because what is told changed marks the board stale. One made because notices wait to be told ended, or because the last statement failed, waits for the next reading, at the latest the period's minute: otherwise a notice gone for its five quiet minutes, a notice told before a start and gone for the hour after it, or a database that refuses the statement would have the board read every 10 seconds all that time. "Ended" is told up to a minute later for it. And what is judged a change is the board's signature together with what the sources could not know yet and whether the reading was whole: a disk that came back while Axis was stopped is on the board neither before nor after its first check, and only the "not known" that ends with that check makes the statement run that finds it gone.

## What is remembered

`attention_told` has one row for each notice that was told raised and not yet told ended:

| Column | What it holds |
| --- | --- |
| `kind`, `subject` | the notice, as the bell knows it; the primary key |
| `severity` | the level it was last told with, 1 to 3 |
| `count` | its number when it was last seen |
| `text` | its sentence when it was last seen, at most 1,000 characters |
| `link` | the path of its page, at most 300 characters |
| `since` | when it began (seconds since 1970), or none |
| `told_at` | when it was last told raised |
| `gone_since` | when a whole reading first found it gone; none while it is on the board |

`attention_dismissal` holds no sentence, no name and no path, on purpose. This table holds the sentence because "ended" must say what ended, also after a restart, when the board has nothing of the notice. The sentence names a disk, a client or a title, as the plugins' events already do for 24 hours. The row goes when its end is told. The attention specification's "Axis SHALL NOT store notices" is changed to say so.

## When "raised" is told

- A notice on the board with no row is told `attention.raised`, and its row is written.
- A notice whose level rises is told `attention.raised` again, with the level it had in `old_state`.
- A level that drops, a number that changes, a later "newest" and a new sentence change the row and tell nothing. "3 imports are blocked" that becomes 4 is told by the plugins' own `import.needs-review`; telling each count again would repeat it.

## When "ended" is told

- **Only a whole reading** says that a notice is gone, as for dismissals: every source was read, and what was dismissed was loaded. A source that could not be read says nothing of its notices.
- **What a source cannot know yet** (`axis_attention_not_known()`: a disk not checked since the start, a count that is not finished, a download whose disk is away, a silent worker before the daemon has been up for the worker's wait, a reverse proxy before ten forwarded requests) is not gone.
- **Five quiet minutes.** The first whole reading that finds a notice gone writes `gone_since`. A notice back before five minutes clears it and tells nothing. One gone for five minutes is told `attention.ended`, and its row is deleted. So a thing that flaps tells one pair at most for each time it stays away five minutes. The sources' own waits damp it further: a disk is a notice after 10 minutes offline, a client after 30.
- **An hour after a start.** A notice told before this start is not told ended until the daemon has served for an hour. Some waits are measured in memory and begin again with the daemon: the outbound interface (10 minutes), a media server (30 minutes and two checks), a worker. Without this, a disk that stays offline across a restart would be told ended and raised again. The waits of disks, download clients and indexers are kept in the database (`unusable_since`, `not_working_since`) and do not begin again. A notice that really ended while Axis was down is told up to an hour late.
- **A details provider's refused key** is known in memory only. After a start it is not known until the provider answers again, which can take longer than the hour when nothing is looked up. So its source (`attention_source()` in `src/web/axis-web-meta.c`) answers "not known" for a provider that has not answered since the start. The bell then shows it again at the first refusal, as before: a dismissal of it is kept until then, and the notice's "newest" is later, so it is shown.
- **A module switched off** has no notices, in the bell and here: they are told ended after the five minutes.

### The waits measured in memory, as read when slice 1 was built

Each source whose wait is measured in memory was read (task 1.6). A notice must be back within the hour after a start, or its source must answer "not known" until it can tell.

- **The outbound interface** (`attention_source()` in `src/web/axis-web-outbound-page.c`): the outage's start is in memory (`axis_outbound_get_last()`), and begins again when the daemon configures the binding at its start. Its notice is back 10 minutes after a start while the interface is still down, within the hour. Nothing was changed. `/web-attention/told/wait-begins-again` restarts it.
- **Media servers** (`src/web/axis-web-compat.c`): the wait is not in memory. The failures and the last check that worked are in `compat_state`, which a start does not reset. Nothing was changed.
- **Workers** (`src/web/axis-web-workers.c`): a silent worker is "not known" until the daemon has been up for the worker's wait (10 minutes). Paused and refused workers are read from `worker`. The built-in worker's notice is its supervisor's state in memory, set as soon as the worker cannot run. Nothing was changed.
- **A reverse proxy** (`src/web/axis-web-auth-proxies.c`): "not known" until ten forwarded requests came after the start. Nothing was changed.
- **A details provider's refused key**: changed as designed above. `AxisMetaProviderStatus` had no field that says whether the provider answered since the start, so `answered` was added (`src/meta/axis-meta.h`, from `axis_meta_limiter_answered()`, which every answer calls, a refusal of the key included).

## Dismissals

A dismissal changes nothing of what is told. It belongs to one user and to the bell. "Raised" is told when the notice appears, before anyone could dismiss it, and "ended" tells everyone who heard the first that it is over. Telling per user is Later.

## The waits, end to end

A notice reaches a destination after its own wait (none, 10 minutes or 30 minutes; see "The waits" in `axis-web-attention.h` and `docs/19`), then up to a minute for the reading that finds it, up to 10 seconds for the next reading that tells it, and up to 2 seconds for the delivery thread. "Ended" comes five minutes after the notice left the bell, and up to an hour late after a start.

## Telling on and off

- The board tells only while plugins are on: `main.c` calls `axis_web_attention_set_telling(web, TRUE)` when it made a plugin manager (`AXIS_PLUGINS_ENABLED` is true). A start that loads no plugin (`--no-plugins`, or a fault guard that cannot be set up) tells too, and no plugin listens. With plugins off, `attention_told` is not touched.
- It tells nothing while the daemon has lost its database lock: `on_lock_lost()` turns it off and `on_lock_regained()` on again. A standby daemon does not read the board at all.
- A notice that stood before telling was on is told raised at the first reading after it is on. It reaches a plugin only if one listens then. A destination added while a notice stands hears only of its end.

## The fields

| Field | Variable | What it holds |
| --- | --- | --- |
| `notice` | `AXIS_NOTICE` | the notice's kind, such as `volume.offline` |
| `subject` | `AXIS_SUBJECT` | the id of the one thing it is about, empty for a count of many |
| `text` | `AXIS_TEXT` | the sentence, as the bell shows it |
| `link` | `AXIS_LINK` | the page in Axis where it is dealt with, such as `/storage/volumes/3` |
| `count` | `AXIS_COUNT` | how many things it stands for |
| `since` | `AXIS_SINCE` | when it began, in seconds since 1970, empty when not known |
| `state` | `AXIS_STATE` | `not-working`, `waiting-for-you` or `worth-a-look`; `ended` for `attention.ended` |
| `old_state` | `AXIS_OLD_STATE` | the level before: empty when first raised, the level it had when it ended |

`state` and `old_state` exist already. The other six are new. The Test button's made-up values are a disk named "Example disk" that has been offline for 10 minutes.

## Notices about plugins

Three notices are about the plugins themselves: a plugin switched on that does not run, actions held, and events given up. They are told like the others. One about the Webhook notifier reaches a destination only once the notifier runs again. A number that changes tells nothing, so events given up do not tell of themselves in a loop.

## Several destinations

### What the settings model can express

A plugin's settings are flat: a key and a text value, of one of nine types. A secret is never shown again. A plugin's subscription is the union of all its `EVENTS` settings (`subscribe()` in `axis-plugin-manager.c`), so several such settings already work. A plugin has at most 100 settings. `AxisPluginSetting` has no size field, so a member cannot be added to it without changing the stride of the array: that would break every plugin.

### Three ways

1. **Fixed places in today's model.** Five destinations, each a group of ordinary settings (`url_2`, `token_2`, and so on), and the settings of today the first. No change to the plugin interface, to how settings are kept and checked, or to the Plugins pages. Secrets are ordinary `SECRET` settings, stored and hidden by the code that does it today. Nothing is migrated. The cost: at most five, and the plugin's own page shows all five groups.
2. **A list as a setting type.** `AXIS_PLUGIN_SETTING_LIST` appended to the enum, whose `choices` name the settings of one item and whose `maximum` is the number of items; host functions appended for the number of items, a value of one, and a stable id for each. Compatible, since all of it is appended. But the list is stored as JSON in one value, so the manager's checks, `subscribe()`, `view_of()`, `set_settings()`, `clear_secret()` and the Plugins page's form must all learn lists and hide secrets inside them, and a migration moves the settings of today into the list. Several times the work of the first, in the code that had three rounds of review.
3. **Several instances of one plugin.** Delivery, retries, "what it last answered" and the Test button would be each destination's for free. But `plugin.id` is the key of `plugin_data`, `plugin_subscription`, `plugin_run`, `plugin_hold` and the deliveries; approval, quarantine and the limits on threads and calls are per plugin; and instances share the object's static variables, so a plugin would have to opt in through a member appended to `AxisPluginInfo`. The largest change, in the most reviewed code.

**Recommendation: the first, for 1.0.** It needs no change to the interface or to reviewed code, and the Notices page hides the places. The second can come later, when a plugin of someone else needs a list; the Webhook notifier would then move to it with a migration. This is the first of the open questions.

### The settings

| Setting | Type | Label | Notes |
| --- | --- | --- | --- |
| `name`, `name_2` to `name_5` | text | Destination N: Name | shown on the Notices page; empty shows "Destination N" |
| `kind`, `kind_2` to `kind_5` | choice | Destination N: Service | `JSON`, `Discord`, `ntfy`, `Gotify`, `Matrix`; `JSON` by default |
| `url`, `url_2` to `url_5` | secret | Destination N: Address | for Matrix, the homeserver's address; a destination is in use while it is set |
| `room`, `room_2` to `room_5` | text | Destination N: Room | Matrix only: the room id |
| `token`, `token_2` to `token_5` | secret | Destination N: Token | for Matrix, the access token |
| `header`, `header_2` to `header_5` | text | Destination N: Header the token is sent in | not for Matrix |
| `events`, `events_2` to `events_5` | events | Destination N: Events | none by default |
| `timeout` | integer | Seconds each may take | 1 to 25, 15 by default, as today |
| `axis_address` | text | Address of this Axis, for links | empty: no link in the message |

That is 37 settings. `kind`, `url`, `token`, `header`, `events` and `timeout` are today's keys, so an installation that uses one destination keeps it, its secrets included. Only the labels change. The guide's test (`/plugin-docs/labels`) reads the labels without "Destination N: ".

### Each destination's delivery

`event()` goes through the destinations in order:

1. It skips one that is not in use, or whose events do not name this one. A test goes to the destination named by the call's field `destination`, or to every one in use when there is none.
2. It skips one that has the event already, or that gave it up at an attempt before. What has it, and what gave it up, is kept under `tmp:settled:<event id>`, a list of destination numbers.
3. It sends. A 2xx answer, or one that will not change (400, 401, 403, 404, 410), settles that destination, and it is added to the list at once, before the next is tried. Another answer, or none, does not.
4. It returns `TRUE` and removes the list when every destination that wants the event is settled. Otherwise it returns `FALSE`, and Axis tries again after 10 seconds, 40 seconds and so on. The next attempt sends only to the destinations that are not settled.

So each destination gets an event at least once, and the one that took it is not sent it again by a retry. A crash between a 2xx answer and the write of the list sends it twice to that destination; for Matrix the server then keeps one, since the transaction id is the same (see "Matrix"). An event given up after six attempts keeps its list, so that "Deliver again" on the plugin's page sends it to every destination that did not take it: those that gave it up too, since an administrator may have corrected them, and never one that took it. A test writes no list.

The list is a value of the plugin's own store, and Axis keeps at most 10,000 values for one plugin. Lists left behind (an event given up, the plugin switched off while it worked) would fill it. So a value whose key begins with `tmp:` is removed by Axis seven days after it was last written: `plugin_data.written_at`, set by `data_set()`, and a statement of `axis_plugin_deliver_prune()`. This is a rule of the interface for every plugin, written in `docs/PLUGIN-API.md`.

The cap has a fault of its own, found while reading `data_set()`: its `INSERT ... SELECT ... WHERE count < 10000 ... ON CONFLICT DO UPDATE` inserts nothing at the cap, so a value that exists cannot be changed either. It is corrected in this change: a key that exists may always be written.

### What each last answered

After each attempt, the plugin writes `answer:<n>`: `{"time": 1964995200, "event": "attention.raised", "test": false, "text": "The server answered 200."}`. The Notices page reads these rows of `plugin_data` for `webhook`. This is a contract between Axis's page and Axis's own plugin, written at the head of `plugins/webhook.c` and tested by the page's tests. Removing a destination deletes its answer.

The reason the plugin gives Axis for each event names each destination and what it answered ("Phone: The server answered 200. Discord: The server answered 404, given up."), at most 500 characters. The plugin's own page shows it for each delivery, as today.

### The message

Discord, ntfy, Gotify and Matrix get one line. For the two new events it is the level and the sentence, and the link when "Address of this Axis, for links" is set: "Not working: The disk Attic has been offline for 25 minutes. https://axis.example.com/storage/volumes/3". The end is "No longer needs attention: ", the sentence and the link. For Discord the link is added after the sentence's Markdown is escaped, so that it stays a link: it is the address an administrator set and a path of Axis. A test begins with "Test: ". Other events are as today. JSON gets the whole event, as today.

### Limits and checks

- The plugin's deadline for an event goes from 40 to 150 seconds: five destinations of at most 25 seconds each, and the writes between them.
- `activate()` checks every destination in use, as it checks the one address today: an `http` or `https` address, and for Matrix a room id and a token. One that is wrong keeps the plugin from starting, with a reason that names the destination. The Notices page checks the same before it saves, so a form with a mistake is answered with the mistake and nothing is saved, and no event is lost meanwhile.
- `axis_address` is empty, or an `http` or `https` address of a host, with no user name or password, query or fragment, since every reader of a notice sees it.

### A test to one destination

`axis_plugin_manager_test()` makes up a call from the event's fields. A new `axis_plugin_manager_test_to()` adds one field to it, `destination`, which is in no event's list of fields and comes only from Axis's own page. The plugin's page keeps its Test button, which sends to every destination in use.

### As built (slice 4)

Where this design left a point open, slice 4 decided it so:

- **The list.** It is written when a destination settles only while another destination still wants the event. Once every destination that wants it is settled, the event is done, and a list that was written is removed. So an installation with one destination writes no list, and a crash between its 2xx answer and Axis's record sends the event to it again, as before this change. The list is read at every attempt of an event, the first too: one that a stop cut short is made again with the same attempt number.
- **Took it, or gave it up.** The list keeps the two apart: `1,3:404` says that destination 1 took the event and that 3 gave it up when its server answered 404. It is read strictly: a part of neither form is left out, and its destination is sent the event again. A list of numbers alone, as slice 4 first wrote every list, says that each took it. Axis's own retries (attempt 2 and later) send to neither, and the reason says "Given up at an earlier attempt, when the server answered 404." for one that gave up. The first attempt sends to one that gave up too: the page's "Deliver again" sets `attempts` to 0, so its call is attempt 1 again, and the plugin needs nothing more from the host to tell it from a retry of Axis's own. A first attempt that a stop cut short is made again as attempt 1 as well, and then sends once more to a destination that gave up during it; that server refused the event, so nothing is sent twice. `docs/PLUGIN-EVENTS.md` and the header say what `attempt` is after "Deliver again" and after a stop. A destination that gave up and answers something that may change at "Deliver again" leaves the list, and Axis's retries send to it again.
- **The windows that send twice.** The plugin removes the list before Axis records the delivery as done. If that record fails (Axis only warns) or Axis stops between the two, the event is made again with no list, and every destination that wants it is sent it again; with one destination, as before this change, that one alone. And `data_get()` answers `NULL` both for a value that is not there and for a database that did not answer, so the plugin cannot tell a read that failed from no list: it sends to every destination that wants the event, also those that took it. Neither loses an event: delivery stays at least once.
- **The reason.** It names every destination that wants the event, also when only one is in use ("Destination 1: The server answered 200."), so that the plugin's page reads the same for one destination and for five. What the plugin host says of a failure ("the server answered 404") is written as a sentence after the name, and a destination that gave up has ", given up." at its end. A destination that took the event at an earlier attempt is "Done at an earlier attempt." The parts share the 500 characters, so that every name is in it: a part shorter than an equal share is kept whole, and the longer ones are cut to an equal share of what the short ones left.
- **What each last answered.** The text of `answer:<n>` is what the server answered, without "given up": the page shows the event and the time with it.
- **The link.** Both events of Needs attention get it, as the `plugins` delta says. It is the address of this Axis without a `/` at its end, then the event's `link`. It is added only when the `link` begins with `/` and holds no space and no character that would end a link in Discord's Markdown, such as `<`, `)` or `]`; a path of Axis has none. A level that is not known reads "Needs attention: ".
- **A test of a notice.** The Test button's made-up values gave every event an empty `state`. A test of `attention.raised` now has the `state` `not-working`, and one of `attention.ended` has `ended` with the `old_state` `not-working`, so that its line has a level. Every other event is made up as before.
- **A test to one destination** that is not in use answers "Destination 3 has no address." (or its name), and a number that is not 1 to 5 "There is no destination 6."; nothing is sent. A test of the JSON service carries the field `destination` among the event's fields, as it carries every field of the call.
- **`axis_address`**, when set, is checked as Axis's `axis_http_origin_parse()` checks an address, which a plugin cannot call (a plugin links nothing of Axis): `http` or `https`, a host of letters, digits, `.`, `-`, `_` and an IPv6 address's colons, no `%`, a port from 1 to 65535 or none, no user name or password, no `?` and no `#`. Unlike an origin it may have a path, of letters, digits, `-`, `.`, `_`, `~` and `/` alone, for an Axis behind a reverse proxy under a path; so it holds nothing that would end a link in Discord's Markdown either. Each mistake has a reason of its own ("The address of this Axis, for links, must not hold a user name or a password: every notice would show them.").
- **The subscription** is the union of the five `events` settings, as `subscribe()` in `axis-plugin-manager.c` makes it for any plugin: the events chosen for a destination without an address are written and delivered, and the plugin sends them nowhere. Leaving them out would teach the host's generic `subscribe()` which setting goes with which address of one plugin, so it is not done; the Notices page clears a destination's events when it removes it, and `docs/26` says to clear them by hand on the plugin's page.
- **One destination down delays the others.** Axis gives a plugin the deliveries of one entity in order, and holds a later one while an earlier one waits to be tried again (`take_one()` in `axis-plugin-deliver.c`). The plugin returns `FALSE` while any destination that wants the event is not settled. So while one destination does not answer, every later event of the same entity waits, for every destination, until the first is settled or given up, up to about an hour. For example: destination 1 chose `download.failed`, destination 2 chose `download.started` and is down; a download starts and fails; destination 1 hears of the failure only when Axis gives up the start, about an hour later. The same holds for `attention.ended` behind the `attention.raised` of the same notice. And each try of a destination that does not answer takes up to its timeout of one of the plugin's two slots (`parallel` 2), so a burst of events delays those that only working destinations want by minutes. Before this change, a single destination that was down delayed only itself. This is a cost of keeping the destinations in one plugin (alternative 3, several instances, would have given each its own queue); nothing inside the plugin removes the entity's order. It is said in `docs/26` and in `openspec/project.md`, "Known limits", and is the owner's to decide.
- **Matrix** comes in slice 5. Until then the services are the four of before, and the five `room` settings say that they are not used.
- **Open, for when the delta is archived: addresses that cannot be used.** `activate()` checks only that a destination's address begins with `https://` or `http://`. So `http://`, `http://user:password@host/` and a port of 99999 start the plugin, and fail at each send (status 0, tried again for an hour). The `plugins` delta says that a destination "that cannot be used as set SHALL keep the plugin from starting", while the existing test `/plugin-builtins/webhook/addresses` requires those addresses to start it, and task 4.28 keeps the existing tests unchanged. Slice 4 kept the behaviour of before. When the delta is archived, the owner decides whether the requirement's words are narrowed to what is checked, or `activate()` refuses those addresses and that test changes.

## Matrix

**Read against the Matrix specification, version 1.19, on 2026-12-04 (slice 5).** The points below are what was read, with the section of the specification it is in. What the specification says that differs from what this section first said is in "As built (slice 5)" after it. Nothing here has run against a homeserver.

- The call: `PUT <address>/_matrix/client/v3/rooms/<room id>/send/m.room.message/<transaction id>`, with the room id percent-encoded. (Client-Server API, "Room events", `PUT /rooms/{roomId}/send/{eventType}/{txnId}`: the body is the event's content, the answer is 200 with an `event_id`.)
- The token: `Authorization: Bearer <access token>`. ("Using access tokens": the `Authorization: Bearer` header; the query parameter `access_token` is deprecated since v1.11 because it reaches logs, and Axis does not use it.)
- The body: `{"msgtype": "m.text", "body": "<the line>", "m.mentions": {}}`. ("User and room mentions": a mention is made by `m.mentions` with `user_ids` or `room: true`, and "when the `m.mentions` field was introduced, those push rules were disabled if the `m.mentions` field was present"; the specification recommends an empty object when there is nothing to mention. The legacy rules that looked in the body for "@room" were removed in v1.17; a homeserver older than that still has them, which is why the empty object is sent.) The line has no `format` and no `formatted_body`, so what a title says is plain text. An event may be at most 65,536 bytes ("Size limits"); the line is cut to 700 characters, so it is far under.
- The transaction id: `axis-<event id>-<destination number>`, and for a test `axis-test-<time in microseconds>-<destination number>`. A second `PUT` with the same transaction id from the same device, to the same path, is answered with the original answer and sends nothing more ("Transaction identifiers": the scope is "a single device, and a single HTTP endpoint"; a repeat after the access token was refreshed is still a repeat). The specification asks a client to change the id for the next request once one has finished, so a test must not repeat an id, or the homeserver would answer a second test with the first's answer and send nothing: that is why a test's id has the time in microseconds.
- The answers: 200 with an `event_id`; 401 for a token that is wrong or missing (`M_UNKNOWN_TOKEN`, `M_MISSING_TOKEN`); 403 when the account is not in the room (`M_FORBIDDEN`); 429 (`M_LIMIT_EXCEEDED`) with a `Retry-After` header, and `retry_after_ms` in the body, which is deprecated since v1.10. Axis gives up on 400, 401, 403 and 404 for that destination, and tries 429 and 5xx again on its own back-off. It reads neither `Retry-After` nor `retry_after_ms`.
- The room id begins with `!` ("Identifier grammar", Room IDs). Since room version 12 (v1.16 of the specification) it has no `:server` part: it is `!` and a hash. In earlier versions it is `!localpart:domain`, and the localpart may hold any character but `:` and NUL, though the specification says to treat the id as opaque. A whole id is at most 255 bytes. So Axis checks the `!`, a length of 2 to 255 bytes, and no space, no control character and no `/`. A room alias (`#name:server`) is not taken.
- The address is the base of the client API, the one a Matrix client asks for as the homeserver. Axis does not read `.well-known`. ("Server discovery": the `base_url` that `.well-known/matrix/client` gives may end in a `/`, "consumers should be prepared to handle both cases", so Axis removes any `/` at the end of the address before it adds the call's path.)
- The account must have joined the room. Axis does not join or accept an invitation.
- An encrypted room gets the message unencrypted. The specification says nothing of what a homeserver does with an `m.room.message` that is sent in the clear to a room with `m.room.encryption`, nor of how clients show it; that was not read and is not known. The guide recommends a room without encryption.
- How to get an access token and a room id in a common client is written in the guide from memory and marked so.

No formatted body in 1.0.

### As built (slice 5)

- **What the specification changed.** The first draft of "Matrix" said "may have dropped" of the room id without a server part: the specification (v1.16) says that room version 12 does, so a room id of that form is taken. It named `retry_after_ms` for a 429: the specification deprecated it for the `Retry-After` header in v1.10; Axis reads neither. The transaction id's scope is "a single device and a single endpoint", not "the same access token": the `plugins` delta says nothing of that and needs no change, but the guide says that a second token of the same device is the same scope. The delta's "A room id SHALL begin with `!` and hold no space and no `/`" is kept, with a length of 2 to 255 bytes and no control character added, which the identifier grammar allows for and Axis can say plainly.
- **The room, and the token, as checked.** `activate()` checks a Matrix destination in use after its address: the room (reason: "The room must be a room id, which begins with !, such as !abc123:example.com.", with "A room alias, which begins with #, is not taken." for one that begins with `#`), then that a token is set ("A Matrix destination needs an access token."). Each reason begins with the destination's name. A Matrix destination that is not in use (no address) is not checked, as for the other services. The room is a `text` setting, not a secret: it is not a credential and the Notices page shows it. It is still in no log and no reason, since the host's scrub removes the whole request path from what it says of a failure.
- **The address.** It is trimmed, and any `/` at its end removed. A path in it stays, for a homeserver behind a reverse proxy under a path. The address is a secret setting, as for every destination, and is not in a reason.
- **The header setting is not used** for Matrix: the token is always sent as `Authorization: Bearer <token>`, also when "Header the token is sent in" is set. The setting's description says so.
- **What it sends.** A `PUT` with `Content-Type: application/json`. The line is the same as for Gotify and ntfy (the sentence, and the link after it when "Address of this Axis, for links" is set), with nothing escaped for markup, since it is plain text; Discord's escaping would show backslashes in a Matrix client.
- **The test's id.** A test is sent as `axis-test-<microseconds since 1970>-<n>`, so two tests a second apart are two messages.
- **Reach.** The `kind` setting's choices and the descriptions of the address, the room, the token and the header now name Matrix, and so does the plugin's description (in `plugins/webhook.c` and in `axis-plugin-catalogue.c`).

## `PUT`

- `axis_http_session_put()` in `src/core/axis-http.c`, as `axis_http_session_post()`: a body of at most `AXIS_HTTP_MAX_REQUEST_BYTES`, no redirect of any kind followed, the address, the header and the answer in no log. Only a session of `AXIS_HTTP_PURPOSE_PLUGIN` may make one. A `POST` stays for download clients and plugins.
- `host_http()` takes `PUT`. The header's comment says "GET", "POST" or "PUT", and that `PUT` came after the first version. Nothing in a structure changes, so the interface's version stays 1. An older Axis answers a `PUT` with 0 and "The method is not GET or POST.", so a plugin learns of it at its first request.
- Plugin traffic is bound as before (`AXIS_OUTBOUND_TRAFFIC_PLUGIN`).

## The page "Notices"

`/admin/notices`, in System, General, at order 40, after Plugins (33). For administrators only (`AXIS_WEB_ROUTE_ADMIN`). It is in `src/web/axis-web-notify.c` and registered by the Plugins pages' module, so it is there whenever they are, plugins on or off. Its work runs on worker threads and is answered from the main loop, as the Plugins pages do.

Its first paragraph (`axis_web_page_intro()`): "Axis can tell you when something needs you, also when you are not looking at it: on your phone through ntfy or Gotify, in a Discord channel or a Matrix room, or on a server of your own. Each place is a destination, and each destination gets the events you choose. The plugin Webhook notifier sends them."

What it says first, by the state of things:

| State | What the page says |
| --- | --- |
| Plugins off | "Plugins are off in this Axis, and notices outside Axis are sent by a plugin. To turn plugins on, set AXIS_PLUGINS_ENABLED=true where Axis runs, and start Axis again." Nothing else. |
| Plugins not loaded in this start | "Axis did not load plugins when it started:" and the manager's reason (`--no-plugins`, or the fault guard cannot be set up). |
| No Webhook notifier | "This Axis has no Webhook notifier. It comes with Axis's image." |
| Off | "Webhook notifier is off. Nothing is sent until you switch it on." and a link "Open Webhook notifier" to its page, where it is approved. |
| Its file changed | "Webhook notifier's file is not the one that was approved. Approve it again on its page." and the link. |
| It did not start | "Webhook notifier did not start:" and its reason, which names the destination. |
| Out of service (faulted, in quarantine, broken, missing) | "Webhook notifier is out of service:" and its state in the Plugins page's words, and the link. |
| On | Nothing above the destinations. |

In every state but the first three, the destinations are listed and can be changed: the plugin keeps its settings while it is off.

- **Destinations.** A table: the name, the service, the events (their number, and the list on its own line), what it last answered and when ("The server answered 200, 3 minutes ago, a test"; "Nothing sent yet"), and **Change**, **Send a test** and **Remove**. **Add a destination** opens an empty form; at five it is replaced by "Five destinations is the most."
- **The form.** Name; Service; Address; Room (with "Matrix only"); Token; Header the token is sent in (with "Not for Matrix"); Events, as the Plugins page draws an `EVENTS` setting, with the two events of Needs attention first. A new destination has Something needs your attention, Something no longer needs your attention, A download failed, An import needs a person and An import finished chosen. A secret is never shown: the field says "Set. Leave empty to keep it." and a box "Remove the token" clears it. The page has no script, so every field is shown, with what it is for.
- **Remove** asks once more on a page of its own. It clears the destination's settings and secrets, and deletes its answer.
- **Send a test** sends a made-up `attention.raised` to that destination alone, and shows what it answered on the page and in the table. It is shown only while the plugin is on.
- **For every destination**: "Address of this Axis, for links" and "Seconds each may take".

The page writes through `axis_plugin_manager_set_settings()` and `axis_plugin_manager_clear_secret()`, with the same checks as the Plugins page, and the plugin is started again with the new settings as there. Each change writes a line to the log, as the Plugins page's changes do, and no secret is in it. It is a front: the plugin's own page shows the same settings and keeps working.

### As built (slice 6)

Where this section left a point open, slice 6 decided it so:

- **Plugins off, and not loaded.** Plugins are off when Axis has no plugin manager, or when `AXIS_PLUGINS_ENABLED` is not true and the manager only holds what a plugin that is switched on has a say in; `axisd` tells the page (`axis_web_plugins_set_plugins_off()`). Plugins are not loaded in this start when the manager runs in safe mode; the reason is the manager's own (`axis_plugin_manager_get_safe_text()`, new), such as "Axis was started with --no-plugins.".
- **Where the page is.** It is there whenever the Plugins pages are, plugins on or off, as above: while plugins are off, `/admin/notices` answers with the first state's text and every other address of the page answers 404, a removal without `confirm=yes` too, as the Plugins pages do. While plugins are not loaded or there is no Webhook notifier, `/admin/notices` answers 200 with the state's text, and the other addresses answer 409 with the same page and change nothing.
- **A Webhook notifier that never ran.** Axis learns a plugin's settings when it loads it, so the page cannot draw the destinations of one that was never switched on. It says "Webhook notifier is off. Nothing is sent until you switch it on." with the link, and that the destinations can be set up here once it ran; no table and no form.
- **Out of service** reads "Webhook notifier is out of service: " and the Plugins page's word for the state, such as "File gone.". "Did not start" has no link: the reason says what to change, and the page changes it.
- **The fields come from the plugin.** The labels, the help and the services are what the plugin declares, without "Destination N: ". A destination is a place for which the plugin has `url`, `kind` and `events` settings, counted from 1 up to five. The Room field is drawn while Matrix is one of the services.
- **The checks before anything is saved**, as `activate()` makes them and word for word: a new destination needs an address; an address begins with `https://` or `http://`; a Matrix destination needs a room id (as `matrix_problem()` of slice 5) and a token, typed or kept; the address of this Axis, for links, as `address_problem()`. A new token typed together with "Remove the token" is a mistake too. The rest (the service, the seconds, the events) is the manager's check, and a save writes all of a form or nothing. If the plugin still does not start, the page says so in the state "did not start", with its reason.
- **The checks are a copy.** A plugin is one file that links nothing of Axis, and the plugin interface has no call that checks settings without starting the plugin, so the page cannot call `activate()`'s checks, and the plugin cannot include the page's. The page keeps a copy, and the head of `plugins/webhook.c` says that a check changed or added there is changed or added in the page too. `/web-notify/checks-agree` runs both, the page's post and the plugin started with the same value, on a table of good and bad addresses of this Axis, destination addresses, and Matrix rooms and tokens: the page must save exactly what `activate()` starts with, and refuse the rest in its words. A new rule of the plugin fails the test once the table has a value that the rule refuses.
- **A mistake** shows the form again with status 409 and what was typed, but for the secrets, which are never filled in again. A refused address of this Axis is not shown again either, whatever check refused it, since it may hold a password: the field shows what is saved. The form says "Axis checks what you enter before it saves anything, and tells you what to correct."
- **A new destination** takes the first place that is not in use when it is saved, one change at a time. The page then deletes the place's `answer:<n>` and the token left in it (one set on the plugin's page for a place with no address would go to the new server), gives the new destination an id (below), and writes every part of the place: what the form gives, else the setting's default. Nothing of what the place held before is kept. The token is cleared whether or not the settings read under the page's lock say that one is set, since the plugin's own page may have set one since; this costs one more start of the plugin while it is on. A save on the plugin's page that sets the place's address and token between that clear and the page's save is not covered: the page's lock is its own, and the manager has no call that clears a secret and sets other values in one change.
- **Which destination a form is for.** A number alone does not say it: a destination removed from place 2 and another added there have the same number. So each destination the page adds gets an id, a random UUID, kept in the plugin's store as `place:<n>`: not under `tmp:`, since Axis removes those seven days after they were last written. It is written with the store's rules (a key that is there may always be written, a new one while the plugin keeps fewer than 10,000 values; else the add is refused with "Webhook notifier already keeps as many values as a plugin may (10,000), so Axis did not add the destination." and none of its settings is written), before the settings, and deleted when the page removes the destination. The form of a change and the page that asks before a removal carry it in a hidden field `place`. A post whose id is not the one in that place now, read under the page's lock, answers 409 with the list as it is now and "This destination was changed or removed in the meantime, so Axis saved nothing. Open it again from the list." ("removed nothing" for a removal), changes nothing, and writes ` refused` in the log. A form drawn for Phone, after Phone was removed and Watch took its place, so can neither change Watch nor send Watch's token to the address it gives. A post that carries no id is one drawn for no id. Send a test carries none: it goes to the destination in that place now, with that destination's own address and token, so nothing goes where it should not.
- **A place set up on the plugin's page** has no id, and its form carries an empty one, so it keeps working; once the page removes it and adds another there, the place has an id and a form drawn before is refused. The plugin's page knows nothing of the id, and was left so: it is a page for any plugin, and its own forms carry no version either (the last save wins). So a destination removed or replaced on the plugin's page keeps the id it had, and a form of the Notices page drawn before that change is not refused. The guide (task 7.1) says to change a destination on one page at a time. `place:<n>` of a place emptied on the plugin's page stays until the Notices page adds a destination there or removes it; there are at most five.
- **A change** writes only the fields the form carries; an empty secret field keeps the secret. "Remove the token" clears the token before the rest is saved, so that with a new address the old token never goes there, not even between the two changes. If the manager then refuses the rest, the token stays removed, as asked, and the page answers 409 with "Axis removed the token, but saved nothing else:" and the manager's reason; the log says `notices changed in part`.
- **Remove** works on a destination in use; another number answers 404. It deletes the destination's id first, so that a form drawn for it is refused from then on, then clears the address, so that nothing is sent to the place from then on, then the token, then sets name, service, room, header and events to their defaults, then deletes `answer:<n>`. The plugin is started again after each of the three changes while it is on. No other destination moves. A post without `confirm=yes`, which the page that asks sends, answers 400. If a step after the address fails, the page answers 409 with "Axis sends nothing to this destination from now on, but it could not clear all of its settings:" and the reason, and the log says `notices removed in part`; the next destination added there clears what is left.
- **Send a test** is a form on each line while the plugin is on. A post while it is not on answers 409, "Webhook notifier is not on, so nothing can be sent.". The answer shows as a notice above the table, which is read again: a success in the notice for a success, and an answer that the destination did not take (a 500, or no answer) in the notice for a problem. `axis_plugin_manager_test_to()` says whether the plugin took the event (`took`), and its `destination` may be `NULL`; the Plugins page's Test button calls it so, and shows a test that its plugin did not take as a problem too.
- **What it last answered** is read as data that may be anything: each field must have its type, else the cell says "What it last answered cannot be read."; a time before 1970, or more than a minute ahead of the clock, reads "at a time that is not known"; the text is cut to 300 characters. A second line names the event by its catalogue label, when the event is one Axis has. All of it goes into the page as text.
- **Addresses.** `GET /admin/notices`, `GET` and `POST /admin/notices/new`, `POST /admin/notices/settings`, and `GET` and `POST /admin/notices/<n>`, `GET` and `POST /admin/notices/<n>/remove`, `POST /admin/notices/<n>/test`, where `<n>` is one digit from 1 to 5. After a change the browser goes to `/admin/notices?done=added` (or `saved`, `removed`, `common`), which carries no value.
- **The log.** `audit: notices added: destination=2 by=<user> client=<address>`, and `changed`, `removed`, `tested`, `saved` (the settings for every destination), with ` refused` after the word when nothing changed, and ` in part` when a step failed after another was done. No value of a setting is in it.
- **How much at once.** Eight requests of the page at a time, and two tests, which wait for their servers; more answer 503 "Axis is busy" with `Retry-After: 5`, as the Plugins page does. A stop of the Plugins pages waits for the page's work too.
- **Matrix**, built after slice 5 was merged. The page has no script, so the form of every destination shows every field with what it is for, in the plugin's words: Room says "Matrix only", and "Header the token is sent in" says "Not used for Matrix." The room is no secret: the form shows it, and the table shows it under the service of a Matrix destination. It is saved without spaces at its ends, as `matrix_problem()` reads it. The page checks a Matrix destination as `matrix_problem()` does and in its words (a room id that begins with `!`, not an alias, 2 to 255 bytes, no space, control character or `/`, valid UTF-8; then a token), for a new destination, for one that becomes Matrix, and for "Remove the token" on one, which is refused while it is Matrix. A header that is set stays set, and the plugin does not use it.

## Security

- The destinations' addresses and tokens are secrets: never shown again, in no log, and sent only by the plugin host, which keeps them out of errors.
- What is sent names disks, clients, indexers and titles to a service outside. The guide says so.
- The page is for administrators, and every post carries the session's CSRF token.
- The change adds a method to outbound requests and handles secrets, so it is reviewed by someone who did not write it before it is merged.

## What is not run

Nothing of this has run against the real Discord, ntfy, Gotify or Matrix, in a browser, or on a phone. The tests use a local server.

## Decided with the owner on 2026-12-03: each as recommended

1. **How several destinations are kept.** Recommended: five fixed places in today's settings model, as above. The alternatives are a list as a new setting type, or several instances of one plugin; both change reviewed code and are several times the work.
2. **How many destinations.** Recommended: five. Each one more is seven more settings, and a plugin may have 100.
3. **A dismissed notice.** Recommended: told all the same, raised and ended. A dismissal is one user's view of the bell.
4. **A level that rises, a number that grows.** Recommended: a rise is told as `attention.raised` again; a number that grows is not told.
5. **How quiet before "ended", and how long after a start.** Recommended: five minutes, and an hour after a start for notices told before it.
6. **What stands when a destination is added.** Recommended: not sent. **Send a test** shows that the line works, and Needs attention shows what stands.
7. **Links in the message.** Recommended: a setting of the plugin, "Address of this Axis, for links", empty by default. A setting of Axis itself could serve other features later; nothing else needs one in 1.0.
8. **Matrix's reach.** Recommended: a room id only, plain text, no encrypted rooms, and no `.well-known`.
9. **The guide's page 26.** Recommended: renamed `26-get-notices-outside-axis.md`, "Get notices outside Axis", with the links to it changed.
