# Design

Every source follows the rules the attention capability already has: a notice is worked out from state Axis keeps and is never stored; it ends when that state ends; a state only a person ends is a notice at once, one Axis keeps retrying after its wait, one that ends by a timer of its own never; a consequence of another notice is not counted again; a source runs at most one small statement under the reading's deadline (`AXIS_ATTENTION_DEADLINE_MS`) and touches neither a disk nor the network. The sources are read in the background (`AxisAttentionSourceFunc`); no page view runs one.

## The ten sources

| Kind | Source (file) | Raised when | Level | Wait | Link | Ends when |
| --- | --- | --- | --- | --- | --- | --- |
| `indexer.no_key` | `keys_source()` (`axis-web-indexers.c`) | an enabled indexer of a kind that is sent a key (Newznab, Torznab, Prowlarr) has no key, and its last contact did not work | Worth a look; Not working when no other enabled indexer works | none | the indexer's page | a key is saved, the indexer works without one, or it is switched off or removed |
| `indexer.caps` | same | an enabled Newznab or Torznab indexer has `caps_at` and `caps_problem` (Axis read its capabilities and could not make them out) | Worth a look | none | the indexer's page | a reading works, or the address or key changes (both clear the capabilities) |
| `meta.no_key` | `keys_source()` (`axis-web-meta.c`) | a provider that takes a key has none, and: Axis relies on it (TMDb) and a title of its is referred to by a module (`axis_meta_referenced_sql()`); or it is secondary (TheTVDB) and a series follows its numbering | Not working (TMDb), Worth a look (TheTVDB) | none | Settings, Movie and TV details | the key is set, or nothing needs it |
| `movies.hand_failed` | `hand_source()` (`axis-movies-web.c`) | a movie's grab with `set_aside = 'hand'` closed `failed`, `stalled`, `gone` or `not_taken`, with no later grab of the movie and no automatic search of it finished after it closed | Waiting for you | none | the movie (one), Movies, History (more) | a grab, an automatic search, the movie removed, the grab's record pruned |
| `tv.hand_failed` | `hand_source()` (`axis-tv-web.c`) | the same for a series' grab, for an episode of it that is still the series': no later grab of that episode, no automatic search of the episode, its season or the series finished after it | Waiting for you | none | the series (one), TV, History (more) | as for movies, by episode |
| `youtube.blocked` | `blocked_source()` (`axis-web-youtube.c`) | YouTube switched on, and the outbound binding holds it back, or yt-dlp was not found, or its folders were not as Axis keeps them | Not working | none | YouTube downloader | a proxy or the word that the whole network is bound, yt-dlp found at the next look, YouTube switched off |
| `conversion.held` | `held_source()` (`axis-web-conversions.c`) | conversion work is held after a restart (`axis_conversions_is_held()`), and a job of a held kind is queued or a conversion run is `running` | Waiting for you | none | Conversions | Resume conversion work, or nothing waits any more |
| `conversion.provable` | `versions_source()` (same) | the current version of a video profile that is not archived, not proven, with at least `convert.prove_trials` passed trials on different files and none rejected against it | Waiting for you | none | its proving page | it is proven, a trial is rejected, the profile gets a new version |
| `conversion.trial_rejected` | same | the same kind of version with a trial rejected by a check of the converted file that counts against it (`axis_conversion_bad_trial_sql()`) | Waiting for you | none | the trial (one), Conversions (more) | the trial is set aside, the profile gets a new version |
| `outbound.down` | `attention_source()` (`axis-web-outbound-page.c`) | outbound.bind is set and the last read of its interface found it missing, down or without an address | Not working | 10 minutes (`AXIS_ATTENTION_OUTBOUND_WAIT_S`) | Outbound network and VPN | a read finds it up, or the binding is taken away |
| `web.proxy` | `attention_source()` (`axis-web-auth-proxies.c`) | no proxy is trusted, and the forwarding hint holds: at least ten requests with X-Forwarded-For, all from one private address | Worth a look | none | Reverse proxies | a forwarded request from another address; a restart with the proxy trusted |
| `library.incomplete` | `incomplete_source()` (`axis-web-browser-dashboard.c`) | a library folder whose last scan ended `incomplete` for `io_errors`, `root_missing`, `root_changed`, `root_empty`, `stalled` or `failed`, after a scan of it had ended complete | Worth a look | none | the folder (one), Library (more) | a scan of it ends complete |

## Decisions

### Indexers

The list's Problem column already says both ("No API key is set", "What it can search by could not be read"). A key is needed by a kind whose `AxisIndexerKindInfo` names `key_header` or `key_param`: Newznab, Torznab and Prowlarr; the public sites and the site definitions take none. A Torznab feed that answers without a key is not unusual (some self-hosted feeds ask for none), so an indexer whose last contact worked is not told to add one. An indexer without its key that is refused would also have had "refused its API key", which is wrong (it has none): that indexer is skipped by the failing source, as a consequence of this notice.

The capabilities notice does not come with a wait: the reading is scheduled once a day and a problem it records is an answer the indexer gave, not a contact's bad luck (a contact that fails is no problem of capabilities; `read_caps()` records a problem only for an answer it could not use). `newest` is 0 for both, because the daily reading rewrites `caps_at` and that is not a new occurrence.

### A details provider's key

"While titles exist" is read as "while a title from that provider is one Axis keeps current": the same references the refresh job follows (a managed movie or series, a library folder linked to a title, a request, a title closed to requests). A title only looked at in a search, or one Discover listed, needs no key. The statement is `EXISTS` over the references joined to `meta_title`, which stops at the first title, and it runs only while the key is missing. The secondary provider's case is read from memory (`axis_meta_provider_followed()`), as its footer notice is. The level follows the refused key's: TMDb missing stops lookups and refreshes ("Not working"); TheTVDB missing leaves the series their episodes ("Worth a look").

### A release chosen by hand that failed

Only Grab this one (`set_aside = 'hand'`) is followed by no search (`@retry` of `AxisAcquireOwnerInfo`): an ordinary grab from a manual search, or Grab it anyway, is followed by a search for the next best, which has its own outcome and its own notice when it needs one. The failure reasons are the follow-up's (failed, stalled, gone, not taken); a grab a person gave up on, replaced or deleted is none.

It lasts while the grab is the latest word. A later grab of the title (by a person or a search) ends it, and so does an automatic search that finished after the grab closed: that search's outcome is then what the title says, and the movies' and series' counts follow it. A person's manual search (cause `list`) is a look, and changes nothing. For a series the latest word is per episode: a grab of another episode does not end it.

The grabs are a table that grows with the history, so both statements start from a partial index that holds only the failed grabs by hand (`movie_grab_hand_failed`, `series_grab_hand_failed`, migration 0089), and look each up against the owner's later grabs and searches by the indexes those already have. The predicate is one macro, `AXIS_ACQUIRE_HAND_FAILED_SQL`, written in the migration the same way. Without the indexes each reading would read the whole table (257,000 grabs on the generated database of `tests/test-db-scale.c`).

### YouTube

`axis_youtube_blocked()` already says why YouTube work does not run, but it runs a program search and makes and reads folders, which a source may not. `axis_youtube_get_trouble()` reads the switch (one statement), the outbound binding and the settings (memory), and the program and folders as the last look found them. Every look (each status, so every YouTube page; a look; a download; a fetch; and the module's start, `axis_youtube_recover()`) records what it found, and the look is now made whatever else holds the work back, so that the record is never older than the latest look. Until the first look since the start the notice is "not known": a dismissal made before the start is kept, and nothing is shown.

The pause after YouTube refuses the server is not a notice: it ends by itself (an hour, up to a day), which is the rule for back-offs, and the YouTube pages say until when. Switched off is a person's choice.

### Conversion work held

A hold with nothing behind it is not a notice: a restart of a server whose conversions are idle would otherwise be told every time. "Behind it" is a queued job of the kinds the hold holds (`axis_conversion_held_kinds()`) or a conversion run that is `running` (a run asks for nothing while the work is held, so it has no queued job). `newest` is the second the hold began, so each start is a new occurrence.

### Profile versions

One statement over the current version of each video profile that is not archived and not proven, with its trials (`conversion_revision`), gives both notices: a version with enough passed trials and none against it waits to be proved; a version with a trial against it cannot be, and that trial is the notice. Only the current version: an older one is not used for new conversions. A proven version is not looked at: a proof is not withdrawn by a later trial (it was a person's decision after playing the files). A run of trials that paused itself for the rejected trial keeps its own notice: that one says the run waits for a resume, this one says the version waits for a person's judgement.

### The outbound interface

The daemon reads the interface every few seconds and at each covered connection (`axis_outbound_read()`). It now also keeps since when no read has found it up, one outage whatever the reason became (missing, then down), and `axis_outbound_get_last()` gives that without reading the system. A VPN that reconnects is usually back within a minute or two, so the notice waits 10 minutes. While the interface is down, every indexer contact the binding covers is refused with a message that names the interface; such an indexer, when its state's message says so, is the interface's consequence and is not counted by the indexers' source. Download clients and media servers under scope `all` are not filtered the same way (a known limit).

### A reverse proxy that should be trusted

The forwarding hint (`axis_web_auth_forwarding_hint()`) lives on the main loop. Its state is now also kept under a lock for the reading thread: the address while the hint holds, and whether it is settled (it holds, or a forwarded request came from another address or from one that is not private, and it never will in this run). Until it is settled the notice is "not known": the hint is worked out again after every start, and a dismissal from before the start is kept meanwhile. The connection limits' refusals, which the same pages show, are not a notice: a refusal is as likely to be a stranger's as a proxy's.

### A library scan that ended incomplete

`library.unscanned` already covers a folder that was never completely scanned. This covers the folder whose last scan ended incomplete after one ended complete: the index keeps what the complete scan found, no file is taken as gone, and what changed since is not known. Only the reasons a person can act on count; a scan cancelled by a person, cut short by a stop or a kill, or waiting for another scan of its disk is followed by the next scan by itself; a disk that is away has its own notice. As for `library.unscanned`, a folder being scanned again, or on a disk that is away, cannot be said of, and while those are the only ones the notice stays as it was. `newest` is the highest folder: the same folder ending incomplete again at every scan is not a new occurrence.

## What was left out

- Notices for users who are not administrators, and telling anyone outside Axis: outside this change.
- A details provider's notice for titles only seen in searches or Discover: no title Axis keeps needs the key then.
- Download clients and media servers refused by the outbound binding under scope `all` still get their own notices after their waits.
- The connection limits' refusals have no notice.
