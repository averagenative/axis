# Plugin events and decisions

This page lists everything that a plugin, or a script of the plugin **Run
scripts**, can be told of or asked about. [Use plugins](24-use-plugins.md)
says what plugins are. A test compares this page with Axis's own tables
(`tests/test-plugin-events.c`), so a name that is here exists, and one that
exists is here.

## How events are delivered

- An event is written to the database by the change that it tells of, in the
  same transaction. A change that is rolled back tells nothing. Nothing is
  written while no plugin that is on listens for the event.
- An event is delivered **at least once**. Axis can be stopped after a plugin
  dealt with an event and before that was recorded, and the event is then
  delivered again with the same id. Do not do twice what must be done once:
  remember the id.
- Events of one thing (one download, one import) are delivered to a plugin in
  order. Events of different things may be delivered at once.
- A plugin that does not deal with an event is given it again after 10
  seconds, 40 seconds, and so on, six times in about an hour. After that the
  event is given up and shown under **Plugins**, with a button to deliver it
  again. Later events of the same thing wait until then.
- A call's `attempt` (`AXIS_ATTEMPT`) is 1 the first time and one more at
  each try after it. **Deliver again** begins at 1 again. A call that a stop
  of Axis or of the plugin cut short is made again with the same number. So
  a plugin can tell a try of Axis's own (2 and more) from the first one and
  from an administrator's **Deliver again** (1).
- What was delivered is kept for 24 hours, and with it what the event
  carried (titles, paths, names, the address of a login). Scripts' runs, with
  what they wrote, are kept for 7 days. At most 100,000 events wait for one
  plugin; the oldest go first.
- Nothing is told of what a migration changes when Axis is upgraded.
- A plugin is told the events it declares; one with settings that name events
  (`EVENTS`) is told only those its settings name now, so that one which
  declares every event and picks a few is not sent the rest.
- A statement that changes many films, series, requests, settings, imports,
  conversions, files of a run or identities writes all their events at once,
  in the order of the rows' ids.
- If writing an event fails, the change it tells of goes on, and the database's
  log has a warning. Plugins never stop Axis from doing its work this way.
- The two events of **Needs attention** are not written by a change. Axis
  reads its notices in the background, and the reading after the one that
  found a change writes them, in the transaction that records what was told.
  The reading that writes the first comes at least 10 seconds and at most
  60 seconds after the reading that changed the bell. If that
  fails, the next reading tries again.

## How decisions are asked for

- A decision is asked for before Axis does something, and Axis waits for the
  answer: two seconds, unless the plugin asks for more (at most 30).
- Every plugin that takes part is asked, by priority. The first **no** or
  **later** ends it.
- A plugin can only make Axis more careful. None can make it take a release
  that its rules rejected, skip a check, or write where it may not.
- Each decision below says what happens **when a plugin cannot answer**: it
  crashed, took too long, is in quarantine, its file changed or is gone, or
  it said that it cannot say. **Held** means that Axis does not do it, and
  shows it under **Plugins**, **Held for you**, until a person releases it.
  Switching the plugin off releases everything it held.

Not every way a person changes something by hand is asked about: a file that
is renamed, restored from the recycle folder, or removed as a duplicate by a
person is not.

## Variables of a script

A script gets these, and nothing else of Axis's environment. Every one is
always set; one that does not apply is empty.

| Variable | What it holds |
| --- | --- |
| `AXIS_EVENT` | the name, such as `download.finished` |
| `AXIS_EVENT_ID` | the event's id; the same each time it is delivered |
| `AXIS_EVENT_TIME` | when it happened, in seconds since 1970 |
| `AXIS_ATTEMPT` | 1 the first time, and after **Deliver again** |
| `AXIS_IS_TEST` | `1` for a made-up event, `0` otherwise |
| `AXIS_JSON` | a file with the whole event as JSON |
| `AXIS_CLIENT` | the download client's name |
| `AXIS_STATE` | the state it is in now |
| `AXIS_OLD_STATE` | the state it was in before |
| `AXIS_ERROR` | what went wrong, in words |
| `AXIS_CONVERSION_ID` | the conversion's id |
| `AXIS_RUN_ID` | the conversion run's id |
| `AXIS_FILE_ID` | the file's id |
| `AXIS_FILE_PATH` | the file |
| `AXIS_OLD_PATH` | the file before |
| `AXIS_LIBRARY` | the library folder's name |
| `AXIS_PROFILE` | the conversion profile |
| `AXIS_ENCODER` | the encoder |
| `AXIS_WORKER` | the worker's name |
| `AXIS_OUTCOME` | what is to become of the original |
| `AXIS_SIZE_BEFORE` | bytes before |
| `AXIS_SIZE_AFTER` | bytes after |
| `AXIS_DURATION_S` | seconds it took |
| `AXIS_USER` | who did it, empty for Axis itself |
| `AXIS_REASON` | a short word for why |
| `AXIS_SIZE_BYTES` | a size in bytes |
| `AXIS_DISK` | the disk's name |
| `AXIS_FREE_BYTES` | bytes free |
| `AXIS_TITLE` | the title's name |
| `AXIS_TITLE_ID` | its id in Axis |
| `AXIS_TITLE_KIND` | `movie`, `series`, `book` or `album`; an album's downloads and imports make events, and its grabs don't |
| `AXIS_YEAR` | its year |
| `AXIS_TMDB_ID` | its TMDb id |
| `AXIS_TVDB_ID` | its TheTVDB id |
| `AXIS_IMDB_ID` | its IMDb id (`tt...`) |
| `AXIS_AUTHORS` | a book's authors, in one line, such as `Ann Example, Bo Sample` |
| `AXIS_DOWNLOAD_ID` | the download's id |
| `AXIS_RELEASE` | the release's name |
| `AXIS_CLIENT_REF` | what the client calls the download |
| `AXIS_PROTOCOL` | `usenet`, `torrent`, `youtube` (a video that Axis fetches), `direct` (a book that Axis fetches from a direct source, IRC among them) or `soulseek` (an album from Soulseek, through slskd) |
| `AXIS_DONE_BYTES` | bytes done |
| `AXIS_PERCENT` | percent done |
| `AXIS_DOWNLOAD_PATH` | where the download is |
| `AXIS_IMPORT_ID` | the import's id |
| `AXIS_QUALITY` | its quality, such as `web_1080p` |
| `AXIS_RECYCLE_PATH` | where it lies in the recycle folder |
| `AXIS_GRAB_ID` | the grab's id |
| `AXIS_INDEXER` | the indexer's name |
| `AXIS_SEASON` | a season's number |
| `AXIS_MANUAL` | `true` when a person chose it |
| `AXIS_MODE` | how the file was taken in |
| `AXIS_JOB_ID` | the job's id |
| `AXIS_JOB` | the job's kind |
| `AXIS_JOB_ATTEMPTS` | how often it was tried |
| `AXIS_SCAN_ID` | the scan's id |
| `AXIS_FILES` | files seen |
| `AXIS_NEW_FILES` | files that are new |
| `AXIS_CHANGED_FILES` | files that changed |
| `AXIS_REMOVED_FILES` | files that are gone |
| `AXIS_REQUEST_ID` | the request's id |
| `AXIS_DECIDED_BY` | who decided |
| `AXIS_SETTING` | the setting's name, never its value |
| `AXIS_ADDRESS` | the address they came from |
| `AXIS_VIA` | how they logged in |
| `AXIS_VERSION` | Axis's version |
| `AXIS_ITEM_ID` | the movie's or series' id |
| `AXIS_MONITORED` | `true` or `false` |
| `AXIS_EPISODES` | episode numbers |
| `AXIS_EPISODE_COUNT` | how many episodes it holds |
| `AXIS_BY_HAND` | `true` when a person asked for it, `false` when Axis did it on its own ([What counts as by hand](#what-counts-as-by-hand)) |
| `AXIS_FAILURE` | what kind of failure it was, such as `incomplete` ([Why a download failed](#why-a-download-failed)) |
| `AXIS_BLOCKLIST` | `true` when Axis puts the release on the blocklist |
| `AXIS_RETRY` | `true` when Axis looks for another release |
| `AXIS_MISSING` | how many of the series' aired, monitored episodes have no file |
| `AXIS_VIDEO_ID` | the video's id |
| `AXIS_FOLDER` | the folder's name |
| `AXIS_NAME` | the name |
| `AXIS_OVERVIEW` | the description |
| `AXIS_PROVIDER` | the details provider |
| `AXIS_PAGE` | the page that is drawn |
| `AXIS_AGE_DAYS` | days since it was published |
| `AXIS_GROUP` | the release group |
| `AXIS_SEEDERS` | seeders |
| `AXIS_BY` | what replaces it: `import` or `conversion` |
| `AXIS_SEASONS` | the seasons asked for |
| `AXIS_QUERY` | the words searched for |
| `AXIS_NOTICE` | the notice's kind, such as `volume.offline` |
| `AXIS_SUBJECT` | the id of the one thing it is about, empty for a count of many |
| `AXIS_TEXT` | the notice's sentence, as the bell shows it |
| `AXIS_LINK` | the page in Axis where it is dealt with, such as `/storage/volumes/3` |
| `AXIS_COUNT` | how many things it stands for |
| `AXIS_SINCE` | when it began, in seconds since 1970, empty when not known |
| `AXIS_REASON_STANDS_ALONE` | `true` when the reason names what the notice was about, `false` otherwise |

`PATH` is `/usr/local/bin:/usr/bin:/bin`. `HOME`, `TMPDIR` and the working
directory are a folder of this run's own, empty at the start and removed at
the end. `PYTHONSAFEPATH` and `PYTHONNOUSERSITE` are `1`.

The JSON has `event`, `id`, `time`, `attempt`, `test` and `fields`:

```json
{"event": "download.finished", "id": "1042", "time": 1964995200, "attempt": 1,
 "test": false, "fields": {"title": "The Lantern Keepers", "year": "2031"}}
```

## Events: needs attention

These two tell what the bell in the header shows, also when nobody looks at
Axis. [See what needs your attention](19-see-what-needs-your-attention.md)
lists the notices. `state` is the notice's level: `not-working`,
`waiting-for-you` or `worth-a-look`.

- A notice is told raised once while it lasts, also across restarts of
  Axis, and again when its level rises. A number that grows, a level that
  drops and a sentence that changes are not told.
- It is told ended when it has been gone for five minutes. A notice that
  comes back within five minutes tells nothing. After a start, a notice told
  before it is told ended no sooner than an hour later, since some waits
  begin again with Axis.
- A notice is gone only when Axis could read every source of notices. A
  notice whose source cannot tell yet, such as a disk that Axis has not
  checked since it started, is not gone.
- Dismissing a notice changes nothing of what is told.
- Nothing is told while plugins are off, or while Axis has lost its database
  lock. A notice that stood meanwhile is told raised when it is on again.

### `attention.ended`

A notice is gone, and has stayed gone for five minutes. `state` is `ended`,
`old_state` the level it had, and `text` the sentence Axis last recorded for
it. Axis records the sentences when what needs attention changes, not at
every reading, so a disk's "offline for 11 minutes" can stay so.

`reason` says why the notice ended, in one sentence about what is true now
that names what the notice was about, such as "The disk Attic is online
again, after 25 minutes offline." or "The indexer Gull was deleted.". Axis
works it out when it tells the end, from the kind of the notice and from
what it can read at that moment: whether the thing is still there, its name,
and its state. A thing that is gone is named by the name the notice had.

- How long the problem lasted is in the sentence only where the notice
  itself said how long, such as a disk offline or a worker not heard from.
  Axis counts it from `since` to the reading that found the notice gone, less
  a minute, and rounds it down, so it is never longer than the problem was.
  It is left out when Axis does not know when the problem began, or when it
  lasted less than a minute.
- A notice that counted things says how many there were, such as "No import
  is blocked or partly done now, down from 3.".
- When Axis cannot tell which of several causes ended a notice, the sentence
  says what is true for all of them, such as "Axis no longer counts the disk
  Attic as offline for 10 minutes or more.".
- When the module of the notice is switched off, it says what Axis no longer
  does, such as "Axis no longer counts the series that need attention: its
  module is switched off.".

`reason_stands_alone` is `true` when `reason` names what the notice was about,
so that `text` adds nothing for a person who reads it. It is `false` when Axis
can no longer name the thing, such as "The disk was removed from Axis." for a
disk removed after an earlier version of Axis told its notice; for a kind of
notice that this version of Axis does not know ("This no longer applies.");
and when `reason` is empty. Show `text` after a reason that does not stand
alone, as the Webhook notifier does after "Earlier:".

`reason` is empty when Axis could not read the notices that were ending.

Fields: `notice`, `subject`, `text`, `link`, `count`, `since`, `state`, `old_state`, `reason`, `reason_stands_alone`

### `attention.raised`

A notice appeared under **Needs attention**, or its level rose. `old_state`
is empty when it first appears, and the level before when it rose.

Fields: `notice`, `subject`, `text`, `link`, `count`, `since`, `state`, `old_state`

## What a notice names

The events of grabs, of downloads (but `download.progress`), of imports and
`file.linked` carry what a notice of them names and where it links:

- `episodes`: the episodes it holds, in words such as `S05E03`,
  `S05E03-E04` or `S05`, and `episode_count`: how many. A series only.
- `season`: the season of its episodes when they are all of one. A grab
  carries it only for a grab of a whole season, as before.
- `link`: the page in Axis where a person acts on it. For a grab or a
  download of a series, the releases of its episode or its season. For an
  import of a series, the series at that season. For a movie, the movie. For
  a book, the book. For `import.needs-review` and `import.waiting`, the
  import.
- `by_hand`: `true` when a person asked for it.
- `authors`: the authors of a book, in one line, such as `Ann Example, Bo
  Sample`. A book only: its `title_kind` is `book`, and it has no `tmdb_id`,
  `tvdb_id` or `imdb_id`.

An album's downloads carry no `link`, `by_hand`, `blocklist` or `retry`, and its
imports always link to the import.

`download.failed` and `download.gone` also carry what Axis does next:
`blocklist` is `true` when Axis puts the release on the blocklist, and
`retry` is `true` when it looks for another release. For a series, `missing`
is how many of its aired, monitored episodes have no file. `download.failed`
carries `failure` too.

### What counts as by hand

An event counts as by hand (`by_hand` is `true`) when it is about one of the
following:

- A release that a person chose: **Grab this one**, **Grab it anyway**, a
  grab by force, or a YouTube video picked for an episode.
- A release of a search that a person started: a manual search, or **Search
  now** of a movie or of one episode. **Search now** of a season or of a
  whole series is work for Axis on many episodes, and does not count.
- A release of the search that Axis makes when a person adds a movie, for 15
  minutes after it was added. A movie added for a request of the request
  portal counts too. The search that Axis makes when a person adds a series
  does not count, even right after: it is work for Axis on many episodes.
- An import that a person started, allowed with **Import anyway**, or whose
  files they assigned.

The webhook plugin sends an event that counts as by hand at once, and groups
the others ([Get notices outside Axis](26-get-notices-outside-axis.md#group-repeated-events)).

### Why a download failed

`error` says why in Axis's own words, the same that the **Downloads** page
shows, without the client's links to its help. `failure` is one word for the
kind:

| `failure` | What happened |
| --- | --- |
| `incomplete` | The posting is incomplete on the Usenet servers, or not on them |
| `retention` | It is older than the Usenet servers keep posts |
| `repair` | It could not be repaired |
| `password` | Its archive asks for a password, or is encrypted |
| `unpack` | It could not be unpacked |
| `space` | The client could not write its files, or a file is too large |
| `refused` | The client refused it |
| `aborted` | The client stopped working on it |
| `fetch` | The client could not fetch the release file |
| `files` | The client lost its files |
| `source` | The file of a direct source of books was not fetched for a reason that is not the release's: the source rests, its quota is spent or it did not answer, or Axis could not write the file to its disk. The release goes on no blocklist |
| `other` | Any other reason, or none. `error` has the client's own words |

## Events: grabs

### `grab.decided`

A release was chosen. It was not sent yet.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `grab_id`, `release`, `quality`, `size_bytes`, `indexer`, `protocol`, `download_id`, `season`, `reason`, `error`, `user`, `manual`, `episodes`, `episode_count`, `link`, `by_hand`

### `grab.failed`

A grab failed.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `grab_id`, `release`, `quality`, `size_bytes`, `indexer`, `protocol`, `download_id`, `season`, `reason`, `error`, `user`, `manual`, `episodes`, `episode_count`, `link`, `by_hand`

### `grab.replaced`

A grab was replaced by another.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `grab_id`, `release`, `quality`, `size_bytes`, `indexer`, `protocol`, `download_id`, `season`, `reason`, `error`, `user`, `manual`, `episodes`, `episode_count`, `link`, `by_hand`

### `grab.sent`

A release was sent to a download client.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `grab_id`, `release`, `quality`, `size_bytes`, `indexer`, `protocol`, `download_id`, `season`, `reason`, `error`, `user`, `manual`, `episodes`, `episode_count`, `link`, `by_hand`

## Downloads

### `download.failed`

A download failed.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `download_id`, `release`, `client`, `client_ref`, `protocol`, `size_bytes`, `done_bytes`, `percent`, `download_path`, `state`, `old_state`, `error`, `failure`, `season`, `blocklist`, `retry`, `missing`, `episodes`, `episode_count`, `link`, `by_hand`

### `download.finished`

A download finished. The client has it whole. It is not in the library yet: `import.finished` says that.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `download_id`, `release`, `client`, `client_ref`, `protocol`, `size_bytes`, `done_bytes`, `percent`, `download_path`, `state`, `old_state`, `error`, `failure`, `season`, `blocklist`, `retry`, `missing`, `episodes`, `episode_count`, `link`, `by_hand`

### `download.gone`

A download is gone from its client.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `download_id`, `release`, `client`, `client_ref`, `protocol`, `size_bytes`, `done_bytes`, `percent`, `download_path`, `state`, `old_state`, `error`, `failure`, `season`, `blocklist`, `retry`, `missing`, `episodes`, `episode_count`, `link`, `by_hand`

### `download.progress`

A download passed another tenth. At each tenth of it. Only for a plugin that names it: `*` does not include it.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `download_id`, `release`, `client`, `client_ref`, `protocol`, `size_bytes`, `done_bytes`, `percent`, `download_path`, `state`, `old_state`, `error`, `failure`, `season`, `blocklist`, `retry`, `missing`, `episodes`, `episode_count`, `link`, `by_hand`

### `download.removed`

A download was removed.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `download_id`, `release`, `client`, `client_ref`, `protocol`, `size_bytes`, `done_bytes`, `percent`, `download_path`, `state`, `old_state`, `error`, `failure`, `season`, `blocklist`, `retry`, `missing`, `episodes`, `episode_count`, `link`, `by_hand`

### `download.stalled`

A download stalled.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `download_id`, `release`, `client`, `client_ref`, `protocol`, `size_bytes`, `done_bytes`, `percent`, `download_path`, `state`, `old_state`, `error`, `failure`, `season`, `blocklist`, `retry`, `missing`, `episodes`, `episode_count`, `link`, `by_hand`

### `download.started`

A download started.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `download_id`, `release`, `client`, `client_ref`, `protocol`, `size_bytes`, `done_bytes`, `percent`, `download_path`, `state`, `old_state`, `error`, `failure`, `season`, `blocklist`, `retry`, `missing`, `episodes`, `episode_count`, `link`, `by_hand`

## Imports

### `import.dismissed`

An import was dismissed.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `import_id`, `download_id`, `release`, `quality`, `protocol`, `library`, `download_path`, `file_path`, `mode`, `state`, `old_state`, `reason`, `error`, `user`, `season`, `episodes`, `episode_count`, `link`, `by_hand`

### `import.finished`

An import finished.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `import_id`, `download_id`, `release`, `quality`, `protocol`, `library`, `download_path`, `file_path`, `mode`, `state`, `old_state`, `reason`, `error`, `user`, `season`, `episodes`, `episode_count`, `link`, `by_hand`

### `import.needs-review`

An import needs a person.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `import_id`, `download_id`, `release`, `quality`, `protocol`, `library`, `download_path`, `file_path`, `mode`, `state`, `old_state`, `reason`, `error`, `user`, `season`, `episodes`, `episode_count`, `link`, `by_hand`

### `import.partial`

An import took some of the files.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `import_id`, `download_id`, `release`, `quality`, `protocol`, `library`, `download_path`, `file_path`, `mode`, `state`, `old_state`, `reason`, `error`, `user`, `season`, `episodes`, `episode_count`, `link`, `by_hand`

### `import.started`

An import started.

For a series or a movie, `library` is the title's library folder at the start, even when the file then goes into the title's own folder in another library folder.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `import_id`, `download_id`, `release`, `quality`, `protocol`, `library`, `download_path`, `file_path`, `mode`, `state`, `old_state`, `reason`, `error`, `user`, `season`, `episodes`, `episode_count`, `link`, `by_hand`

### `import.upgraded`

An import replaced a file with a better one.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `import_id`, `download_id`, `release`, `quality`, `protocol`, `library`, `download_path`, `file_path`, `mode`, `state`, `old_state`, `reason`, `error`, `user`, `season`, `episodes`, `episode_count`, `link`, `by_hand`

### `import.waiting`

An import waits.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `import_id`, `download_id`, `release`, `quality`, `protocol`, `library`, `download_path`, `file_path`, `mode`, `state`, `old_state`, `reason`, `error`, `user`, `season`, `episodes`, `episode_count`, `link`, `by_hand`

## Files

### `file.linked`

A file was taken into the library.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `import_id`, `download_id`, `release`, `quality`, `size_bytes`, `library`, `file_id`, `file_path`, `season`, `episodes`, `episode_count`, `link`, `by_hand`

### `file.purged`

A file was deleted from the recycle folder. It is gone from the disk.

Fields: `import_id`, `file_path`, `recycle_path`, `title`, `quality`, `release`, `size_bytes`, `user`, `state`

### `file.recycled`

A file was moved to the recycle folder.

Fields: `import_id`, `file_path`, `recycle_path`, `title`, `quality`, `release`, `size_bytes`, `user`, `state`

### `file.renamed`

A file was renamed.

Fields: `file_id`, `library`, `file_path`, `old_path`, `user`

### `file.restored`

A file was restored from the recycle folder.

Fields: `import_id`, `file_path`, `recycle_path`, `title`, `quality`, `release`, `size_bytes`, `user`, `state`

## Conversions

### `conversion.encoded`

A conversion was encoded and is being checked. The worker is done. The result is not in the library yet: `conversion.finished` says that.

Fields: `conversion_id`, `run_id`, `file_id`, `file_path`, `old_path`, `library`, `profile`, `encoder`, `worker`, `outcome`, `size_before`, `size_after`, `duration_s`, `state`, `old_state`, `error`, `user`

### `conversion.failed`

A conversion failed or was cancelled.

Fields: `conversion_id`, `run_id`, `file_id`, `file_path`, `old_path`, `library`, `profile`, `encoder`, `worker`, `outcome`, `size_before`, `size_after`, `duration_s`, `state`, `old_state`, `error`, `user`

### `conversion.finished`

A conversion finished.

Fields: `conversion_id`, `run_id`, `file_id`, `file_path`, `old_path`, `library`, `profile`, `encoder`, `worker`, `outcome`, `size_before`, `size_after`, `duration_s`, `state`, `old_state`, `error`, `user`

### `conversion.queued`

A conversion was asked for.

Fields: `conversion_id`, `run_id`, `file_id`, `file_path`, `old_path`, `library`, `profile`, `encoder`, `worker`, `outcome`, `size_before`, `size_after`, `duration_s`, `state`, `old_state`, `error`, `user`

### `conversion.rejected`

A conversion was rejected by a check.

Fields: `conversion_id`, `run_id`, `file_id`, `file_path`, `old_path`, `library`, `profile`, `encoder`, `worker`, `outcome`, `size_before`, `size_after`, `duration_s`, `state`, `old_state`, `error`, `user`

### `conversion.run-finished`

A conversion run ended.

Fields: `run_id`, `state`, `old_state`, `outcome`, `reason`, `error`, `user`, `profile`

### `conversion.run-paused`

A conversion run was paused.

Fields: `run_id`, `state`, `old_state`, `outcome`, `reason`, `error`, `user`, `profile`

### `conversion.run-started`

A conversion run started. A standing run that waits for new files (idle) and wakes, and one resumed after a pause, is not started again. A DVD title's assembly is a part of its import, told by the import's events.

Fields: `run_id`, `state`, `old_state`, `outcome`, `reason`, `error`, `user`, `profile`

### `conversion.skipped`

A conversion run skipped a file: a file of its list, at its turn, or a file
that arrived later, which a standing run left out when it picked it up.
`reason` is always an id, for a plugin to act on; `error` is Axis's words for
a file skipped at its turn, and empty for one left out at pick-up.

What a standing run leaves out at pick-up has one of these ids:

- Not converted while it stays so: `pinned` (other hard links, or under a
  downloads folder; the run looks at the file again when its links drop),
  `kept` (a person keeps it), `in_flight` (another conversion of it is under
  way), `offline` (its disk is offline).
- Already decided for the profile's version: `converted`, `not_smaller` (a
  conversion of it was not smaller), `not_worth_it`.
- What the file is: `not_applicable`, `not_present`, `repeated_timestamps`,
  `probe_failed`, `hdr_uncertain`, `dolby_vision`, `hdr10plus`, `hdr_to_sdr`,
  `interlaced`, `field_order_unknown`, `layout`, `codec_unknown`,
  `lossy_source`, `facts_missing`, `facts_inconsistent`, `better_codec`,
  `already_efficient`, `album`, `would_not_shrink`.

With **Convert every file by size alone, with no checks before converting**
on, only `pinned`, `kept`, `in_flight`, `offline`, the decided ones,
`not_applicable`, `not_present`, `repeated_timestamps`, `probe_failed`,
`hdr_to_sdr`, `layout` and, for audio, `lossy_source` remain. A file a
standing run left out at pick-up for one of the others is looked at again
once the setting is switched on, so a skip before that is not final.

**Convert files Axis is not sure of** does the same for four of them only:
`hdr_uncertain`, `field_order_unknown`, `facts_missing` and
`facts_inconsistent`. With it on, a file with one of those is converted, or
gets the id of another reason that still holds, such as `already_efficient`,
`interlaced`, `dolby_vision` or `hdr10plus`. (`hdr10plus` then also stands for
dynamic HDR metadata of a kind Axis does not know.)

Fields: `run_id`, `file_id`, `file_path`, `size_bytes`, `library`, `reason`, `error`

### `conversion.started`

A worker started a conversion.

Fields: `conversion_id`, `run_id`, `file_id`, `file_path`, `old_path`, `library`, `profile`, `encoder`, `worker`, `outcome`, `size_before`, `size_after`, `duration_s`, `state`, `old_state`, `error`, `user`

## Titles

### `title.added`

A movie or series was added.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `item_id`, `library`, `monitored`, `user`

### `title.edited`

A movie or series was changed.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `item_id`, `library`, `monitored`, `user`

### `title.episodes`

Episodes were added to a series.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `item_id`, `season`, `episodes`

### `title.monitored`

A season or episodes were set to monitored or not.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `item_id`, `season`, `episodes`, `monitored`

### `title.removed`

A movie or series was removed from Axis.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `item_id`, `library`, `monitored`, `user`

## Requests

### `request.approved`

A request was approved.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `request_id`, `user`, `decided_by`, `state`, `reason`, `error`

### `request.declined`

A request was declined.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `request_id`, `user`, `decided_by`, `state`, `reason`, `error`

### `request.made`

A person asked for a title.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `request_id`, `user`, `decided_by`, `state`, `reason`, `error`

### `request.placed`

A requested title was added.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `request_id`, `user`, `decided_by`, `state`, `reason`, `error`

### `request.removed`

A requested title was removed again.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `request_id`, `user`, `decided_by`, `state`, `reason`, `error`

### `request.withdrawn`

A request was withdrawn.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `request_id`, `user`, `decided_by`, `state`, `reason`, `error`

## Libraries

### `library.identified`

A file or folder was matched to a title.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `library`, `file_path`, `state`, `reason`, `user`

### `library.needs-review`

A match needs a person.

Fields: `title`, `title_id`, `title_kind`, `year`, `tmdb_id`, `tvdb_id`, `imdb_id`, `authors`, `library`, `file_path`, `state`, `reason`, `user`

### `library.scan-finished`

A library scan finished.

Fields: `scan_id`, `library`, `file_path`, `files`, `new_files`, `changed_files`, `removed_files`, `state`, `reason`, `error`

### `library.scan-incomplete`

A library scan ended incomplete.

Fields: `scan_id`, `library`, `file_path`, `files`, `new_files`, `changed_files`, `removed_files`, `state`, `reason`, `error`

### `library.scan-started`

A library scan started.

Fields: `scan_id`, `library`, `file_path`, `files`, `new_files`, `changed_files`, `removed_files`, `state`, `reason`, `error`

## Health

### `client.failing`

A download client stopped working.

Fields: `client`, `state`, `old_state`, `error`

### `client.recovered`

A download client works again.

Fields: `client`, `state`, `old_state`, `error`

### `disk.back`

A disk is back.

Fields: `disk`, `file_path`, `state`, `old_state`, `reason`, `size_bytes`, `free_bytes`

### `disk.low`

A disk has less than 5% free. Told once each time it falls below.

Fields: `disk`, `file_path`, `state`, `old_state`, `reason`, `size_bytes`, `free_bytes`

### `disk.offline`

A disk went offline.

Fields: `disk`, `file_path`, `state`, `old_state`, `reason`, `size_bytes`, `free_bytes`

### `indexer.failing`

An indexer stopped working.

Fields: `indexer`, `state`, `old_state`, `error`

### `indexer.recovered`

An indexer works again.

Fields: `indexer`, `state`, `old_state`, `error`

### `job.failed`

A job failed.

Fields: `job_id`, `job`, `job_attempts`, `error`

## YouTube

### `youtube.failed`

A YouTube download failed.

Fields: `title`, `video_id`, `file_path`, `size_bytes`, `state`, `old_state`, `error`, `user`

### `youtube.fetched`

A YouTube video was downloaded.

Fields: `title`, `video_id`, `file_path`, `size_bytes`, `state`, `old_state`, `error`, `user`

### `youtube.wanted`

A YouTube video was asked for.

Fields: `title`, `video_id`, `file_path`, `size_bytes`, `state`, `old_state`, `error`, `user`

## System

### `settings.changed`

A setting was changed. The name of the setting only. Its value, which may be a password, is in no event.

Fields: `setting`

### `system.login`

A person logged in.

Fields: `user`, `address`, `via`

### `system.login-failed`

A login failed. Kept in memory until it is written, so one at the moment Axis is killed can be lost.

Fields: `user`, `address`

### `system.started`

Axis started. Told when Axis begins to serve.

Fields: `version`

### `system.stopping`

Axis is stopping. Told while Axis stops, with two seconds to do it in. Best effort.

Fields: `version`

### `worker.registered`

A conversion worker registered.

Fields: `worker`

## Decisions

### `convert.before`

A conversion is asked for, or a run takes the next file. **No** refuses it (a run skips the file); **later** makes a run wait; a request by hand is refused with the reason.

When a plugin cannot answer: held.

Fields: `file_id`, `file_path`, `library`, `title`, `profile`, `outcome`, `size_bytes`, `user`

### `grab.before`

A release was chosen. **No** passes it over: it is neither claimed nor blocklisted, the next release in rank is tried, and the next search may choose this one again. **Later** passes over it and every release below it, since Axis never upgrades and a worse one taken now would stay: the title waits (not one that needs attention) and is searched again when the plugin said, an hour from now at the soonest. A release that a person chose from a list, or gave by its address, is asked about too, with `manual` `true`, and there **later** is **no**. A video of the YouTube library is asked about when its fetch is queued, with `title_kind` `youtube`, `protocol` `youtube` and `manual` `true` (only a person asks for one); **later** queues the fetch for then. A YouTube video for an episode is asked about once, as the series' grab, with `manual` `true`.

When a plugin cannot answer: as if it said yes.

Fields: `title`, `title_kind`, `item_id`, `release`, `quality`, `size_bytes`, `indexer`, `protocol`, `manual`, `user`

### `import.decide`

An import is about to begin. **No** puts it before a person, who may import it anyway. An import that has begun to place files is not asked about again. A video of the YouTube library is asked about before it is downloaded (`title_kind` `youtube`): **no**, or no answer, leaves it out of the library without downloading it, and it is listed as failed with the reason. A YouTube episode is imported as any download is.

When a plugin cannot answer: held.

Fields: `title`, `title_id`, `title_kind`, `import_id`, `download_id`, `release`, `quality`, `download_path`, `library`

### `import.name`

A movie's file is about to be named. Set `name`: the name without its folder or its ending. A name that is not a plain file name is left out. The first answer is kept, so that a retry gives the same name. `folder` is the folder the file goes into: the movie's own folder on disk when Axis uses it, else the folder Axis names.

When a plugin cannot answer: the name the naming rules give.

Fields: `title`, `title_kind`, `import_id`, `release`, `quality`, `folder`, `name`

### `metadata.title`

A title's details came from a provider. Set `overview` to change the description; nothing else can be changed.

When a plugin cannot answer: the details as they came.

Fields: `title`, `title_kind`, `year`, `overview`, `provider`

### `page.block`

The dashboard, or the plugin's own page `/plugins/ID`, is drawn. Answer with blocks: text, a fact, or a link within Axis.

When a plugin cannot answer: the plugin's blocks are left out.

Fields: `page`, `user`

### `purge.before`

A file in the recycle folder is due. **No** keeps it; it is asked about again at the next cleanup. It holds up no other file.

When a plugin cannot answer: held.

Fields: `file_path`, `recycle_path`, `title`, `size_bytes`

### `release.judge`

A release is considered, after Axis's own rules took it. **No** rejects it, with the reason shown. Set `rank`, from -1000 to 1000, to prefer it among releases of the same quality. A torrent with no seeders stays after the others whatever its `rank`. What Axis rejected is never asked about.

When a plugin cannot answer: as if it said nothing.

Fields: `title`, `title_kind`, `release`, `size_bytes`, `age_days`, `indexer`, `protocol`, `group`, `seeders`, `quality`

### `replace.before`

An import or a conversion is about to put a file in the place of another. **No** stops it: an import then waits for a person, a conversion is rejected, and the original stays.

When a plugin cannot answer: held.

Fields: `file_id`, `file_path`, `library`, `title`, `size_bytes`, `by`

### `request.decide`

A person asks for a title: a movie, a series or, while the Books module is on, a book (`title_kind` is `book`). **No** refuses it; nothing said, and **yes**, leave it to the rules. **Approve** (`AXIS_PLUGIN_APPROVE`) approves it, but only where an administrator switched on **Let plugins approve requests** (**System**, then **General**, then **Settings**, Requests; off by default). The person's limits hold whatever is said, a book that always waits for an administrator waits all the same, and adult titles are not asked about.

When a plugin cannot answer: left to the rules and to a person.

Fields: `title`, `title_id`, `title_kind`, `year`, `user`, `seasons`

### `search.query`

Words are about to be searched for. Set `query` to search for others. What comes back is matched to the title by Axis's rules all the same.

When a plugin cannot answer: the words as they are.

Fields: `title`, `title_kind`, `query`

### `search.sources`

One indexer is about to be asked. **No** leaves it out of this search.

When a plugin cannot answer: it is asked.

Fields: `indexer`, `title_kind`, `query`

## What makes no event

A send of a book to a Kindle (add-books-module, stage 2b) makes no event
of its own, and no decision is asked of a plugin for it: the book's page
follows it for its person. The notice of the mail server for books is an
event of **Needs attention** like any notice (`kind` is `books.mail`), and
names the server, never an address of a device or the mail password.

## Verified

- Each event was fired by the change that it tells of, and not by a change
  that is rolled back or changes nothing, on a real database
  (`tests/test-plugin-events.c`).
- The two events of **Needs attention** were written by the readings of the
  notices, with real disks taken away and back, a second start on the same
  database, and the readings' clock moved (`tests/test-web-attention.c`).
- The test suite's runs of imports, movies, series, conversions, requests and
  libraries were repeated with a plugin listening for every event. No event
  failed to be written.
- The decisions were asked for by the real code for releases, searches, grabs,
  imports, replacements, deletions, conversions, requests and details, with a
  plugin that says no, crashes, hangs or is missing (`tests/test-import.c`,
  `tests/test-movies.c`, `tests/test-conversion.c`, `tests/test-requests.c`).
- Not run on a real server.
