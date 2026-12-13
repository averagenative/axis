# The plugin interface

This page is the reference for people who write plugins. [Write a
plugin](28-write-a-plugin.md) is where to start. The header,
`src/plugin/include/axis-plugin.h`, is the authority on types.

## The object

A plugin is a shared object with one symbol, `axis_plugin`, made by
`AXIS_PLUGIN_DEFINE()`. Its first two members are the interface's version and
the size of the description; `AXIS_PLUGIN_HEAD` writes both.

The interface's version is 1. It is raised when anything changes other than
by appending. A plugin of another version is refused.

The interface grows by appending, both ways:

- A description longer than this Axis knows (a plugin built against a later
  header) is loaded, and what this Axis does not know of it is not read. A
  shorter one than the first version had is refused.
- Functions are appended to the host table: a plugin that uses one that came
  later checks `AXIS_PLUGIN_HOST_HAS(host, name)` first.
- `AxisPluginScript`, `AxisPluginScriptResult` and `AxisPluginRequest` begin
  with their `size`. Make each with `AXIS_PLUGIN_INIT()`, which zeroes it and
  sets the size: a field the other side does not know is not read, and one it
  lacks counts as zero. A result is written only as far as its size goes.
- An object that loads a library by a path, or names folders to look for them
  in (`RPATH`, `RUNPATH`), is refused: that library is not a part of what was
  approved.

| Member | What it is |
| --- | --- |
| `id` | lower-case letters, digits and `-`, beginning with a letter, at most 40. The same as the file's name |
| `name`, `version`, `licence`, `description` | what the page shows; control characters are removed |
| `settings` | at most 100, the last with a `NULL` key |
| `events` | names, `NULL` at the end. `*` is all of them but `download.progress` |
| `hooks` | decisions it takes part in |
| `depends` | ids of plugins that must be on. They are started before it |
| `conflicts` | ids of plugins that must not be |
| `priority` | who is asked first: the lower. 0 unless set |
| `activate` | it is about to be used. `FALSE` with a reason keeps it off. 10 seconds |
| `deactivate` | it is no longer used. 10 seconds |
| `event` | an event. `FALSE` with a reason: try again later |
| `decide` | a decision |
| `providers`, `provide` | kinds it brings |
| `event_timeout_s` | 30 unless set, at most 3700 |
| `decide_timeout_s` | 2 unless set, at most 30. Axis waits for it |
| `parallel` | how many events at once, of different things. 1 unless set, at most 8 |
| `tick` | work done at intervals, such as sending what the plugin held back. Called about every 30 seconds while the plugin is on, and once soon after Axis starts, with the name `tick`, the time of the call and no fields; one at a time, within `event_timeout_s`. `FALSE` with a reason is written in the log, and the next tick comes as ever. Added after the first version: a plugin built before has none, and is not called |

Axis never unloads a plugin. After **Settings** are saved, `deactivate()` and
`activate()` are called on the same object, and its `static` variables are as
they were. A changed file that was approved is loaded beside the old one.

`activate()`, `event()`, `decide()` and `tick()` of one plugin can run at the
same time, and a call that was left behind because it took too long can still be
running when the next begins.

Why `activate()` or `event()` returns `FALSE` is given with `host->reason()`,
which copies it. `*reason` works too, for a text that lives until the
function returns (a literal, or a buffer of the plugin's): Axis copies it and
never frees it, so one from `g_strdup()` given there is lost.

Nothing of a plugin may run on Axis's main loop: not `g_idle_add()`,
`g_timeout_add()` or `g_child_watch_add()`. GIO's asynchronous calls of a
plugin attach to a context of the call's own thread that nobody runs, and
never finish.

## Settings

| Type | Value | Note |
| --- | --- | --- |
| `TEXT` | one line | |
| `LINES` | several lines | |
| `SECRET` | one line | never shown again, kept out of the log and of errors |
| `BOOLEAN` | `true` or `false` | |
| `INTEGER` | a number from `minimum` to `maximum` | |
| `CHOICE` | one of `choices`, separated by `\|` | |
| `EVENTS` | names of events, one a line | drawn as a list to choose from; a plugin with such settings is told those events alone |
| `SCRIPT` | a name in the scripts folder | |
| `HOOKS` | names of decision hooks, one a line (`*`: all it declares) | added after the first version; a plugin with such settings is asked at, and held for when it cannot answer, those hooks alone of the ones it declares |

A value is at most 64 KiB. Values are kept while the plugin is off, and when
its file is gone. A value that a newer version of the plugin does not take
falls back to the default.

## The host

Every function may be called from any of the plugin's functions, on the
thread that it was called on. None may be called from a thread of the
plugin's own, and none after the plugin's function returned.

The host's functions are Axis's code. A crash there, for example because of a
pointer that is none, is Axis's crash, and ends Axis; it is recorded as
Axis's, and the plugin is not put in quarantine for it. A NULL where none may
be is refused instead: the function does nothing, or returns an empty text.

Of one plugin, ten calls run at a time at most; further ones are refused.

A call that was left behind (it took too long) may go on running, but
`data_get`, `data_set`, `http`, `run_script`, `request` and `query` refuse it
from then on, and so they do for a call that began before its plugin was
switched off or on again, and while plugins are paused (a daemon that lost its
lock on the database). The first refusal of a call is in the log. The time a
call waits for the database in `data_get`, `data_set` and `query` is given on
top of its deadline, up to 10 seconds; past that it is taken out of service
like any other.

| Function | What it does |
| --- | --- |
| `log` | writes to Axis's log, with the plugin's id before it. An error or a critical is written as a warning |
| `field` | a field of the call, `""` when it has none of that name. Not to be freed |
| `call_json` | the call as JSON. Free it |
| `setting` | a setting as text, its default when it is not set. Free it |
| `setting_boolean`, `setting_integer` | the same, read |
| `data_get` | a value the plugin kept, or `NULL`. Free it |
| `data_set` | keeps a value (at most 64 KiB, under a key of at most 200 characters), or with `NULL` removes it. In the database. A plugin keeps at most 10,000 values: one that holds that many can still change a value it has, and a new key is not kept. A value under a key that begins `tmp:` is passing: Axis removes it seven days after the plugin last wrote it, so a plugin that needs it longer writes it again |
| `http` | a `GET`, a `POST` or a `PUT`. `PUT` was added after the first version, and an older Axis answers it with 0 and the reason "The method is not GET or POST.", so a plugin learns of it at its first request. The status, or 0 with `*problem`. Certificates are checked, redirects are not followed to another host, and Axis's outbound binding holds. The address, the header's value and the reply are in no log |
| `run_script` | runs a script of the scripts folder with the call's fields as its environment, and records the run. `FALSE` when it did not run to its end. Free the result's texts. In the helper programs' sandbox: its home and the `folders` given, the network; `unconfined` none, which the plugin must let an administrator choose and show ([Run scripts on events](25-run-scripts-on-events.md#what-a-script-can-reach)) |
| `request` | asks for work that is done later: `scan` with a library folder's name, `search` with `movie:ID` or `series:ID`. A search is a scheduled one: it ends no hold, and a title that is not due for a search yet is refused (`FALSE`) |
| `query` | reads a `title`, `download`, `conversion` or `file` by its id. JSON, or `NULL`. Free it |
| `answer_reason` | why |
| `answer_set` | a field of the answer. A value of more than 64 KiB is left out |
| `answer_row` | the next row of a list; `answer_set` then sets its fields. At most 2000 rows |
| `answer_delay` | for `AXIS_PLUGIN_DELAY`: in how many seconds, from 60 to a week |
| `answer_block` | for `page.block`: at most 20 |
| `reason` | why `activate()` or `event()` returns `FALSE`, copied (added after the first version) |

There are no timers but `tick()`. A plugin that must do something at
intervals does it there, or when it hears an event. No tick comes while
plugins are paused or Axis stops, so a plugin keeps what it must still do in
its store (`data_set`), not in memory alone.

## Decisions

| Verdict | Meaning |
| --- | --- |
| `AXIS_PLUGIN_ABSTAIN` | nothing to say |
| `AXIS_PLUGIN_ALLOW` | no objection: the same as `AXIS_PLUGIN_ABSTAIN` |
| `AXIS_PLUGIN_APPROVE` | for `request.decide` only: approve, where **Let plugins approve requests** is on |
| `AXIS_PLUGIN_DENY` | no. The other plugins are not asked any more |
| `AXIS_PLUGIN_DELAY` | later. For `convert.before` and `grab.before` |
| `AXIS_PLUGIN_CANNOT_SAY` | as if the plugin were not there. Where a file could be lost, it is held |

A verdict that a decision does not have is taken as `AXIS_PLUGIN_CANNOT_SAY`.
What each decision lets a plugin set is in [Plugin events and
decisions](PLUGIN-EVENTS.md#decisions).

Blocks are a text (`text`), a name and a value (`fact`), or a link's words and
a path within Axis (`link`). A plugin writes no HTML: what it gives is text.

## Kinds

A plugin that lists `providers` has its `provide()` called with the
operation's name as `call->name`, and its fields. It answers with fields of
the first row, and lists with `answer_row()`. `FALSE`, with a reason, says
that it could not. An operation has 60 seconds.

Axis takes kinds when it starts. Everything that comes back is checked as
what comes from a server is, and what is not whole is left out.

### indexer

| Operation | Fields | Answer |
| --- | --- | --- |
| `test` | `kind` | `version` |
| `search` | `kind`, `query_kind` (`movie`, `season`, `episode`, `text`), `query`, `year`, `imdb_id`, `tmdb_id`, `tvdb_id`, `season`, `episode` | a row for each release: `name`, and `link` (a magnet link) or `id` (yours, at most 500 bytes), `size`, `published` (seconds since 1970), `seeders`, `leechers` |
| `fetch` | `kind`, `id`, `name` | `file` (the torrent or NZB file, in base64) or `link` (a magnet link) |

An address is never an answer: Axis fetches nothing that a plugin names. What
`fetch` gives is taken by its bytes, whatever the plugin says it is. The
address and the key on the **Indexers** page are Axis's own and are not given
to the plugin: keep what it needs in its settings.

### download-client

| Operation | Fields | Answer |
| --- | --- | --- |
| `test` | `kind`, `address`, `username`, `secret`, `category` | `version` |
| `add` | the same, `name`, `magnet`, `info_hash`, `file_name`, `file` (base64) | `ref`: what the client calls it, one line, at most 200 bytes |
| `list` | as `test` | a row for each download: `ref`, `state` (`queued`, `downloading`, `paused`, `completed`, `failed`), `name`, `category`, `size`, `done`, `rate`, `eta`, `path`, `message`, `info_hash` |
| `remove` | as `test`, `ref`, `delete_data` | nothing |

- `add` that returns `FALSE` says that the client did **not** take it, and Axis
  may send it again. If you do not know, return `TRUE` without a `ref`: Axis
  then looks for it in the list and never sends it twice. A crash or a call
  that took too long is taken so.
- `list` is everything there is in the category. A download that is missing
  from it is gone. If you cannot tell everything, return `FALSE`. A row without
  a `ref` or with another `state` makes the whole list no answer.

### metadata

| Operation | Fields | Answer |
| --- | --- | --- |
| `search` | `kind`, `title_kind` (`movie`, `series`), `query`, `year`, `page` | a row for each title: `id` (at most 24 characters), `title`, `original_title`, `year`, `overview`, `runtime` (minutes), `date` |
| `title` | `kind`, `title_kind`, `id` | the same, in the first row |
| `find` | `kind`, `title_kind`, `scheme` (`imdb`), `value` | as `search` |
| `season` | `kind`, `id`, `season` | a row for each episode: `episode`, `name`, `date`, `runtime` |

It is asked only where it is named, and never takes TMDb's place. It has no
images.

## Limits

A plugin cannot change how people log in, how forms are protected, what a disk
or a path may be written to, which Axis holds the database, or the database's
structure. Encoding is done by `axis-worker` and the request portal is
`axis-portal`; neither loads plugins.
