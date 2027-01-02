# API conventions

What every operation of the Axis API has in common. The operations
themselves are in [the reference](README.md), and how to make a token and
drive Axis from an agent or a script is in the guide:
[Let an agent or a script drive Axis](../35-drive-axis-from-an-agent-or-script.md).

## Where it listens

The API has a listener of its own, off by default. Set `api_listen_port` in
the `[server]` section of the configuration file, or `AXIS_API_LISTEN_PORT`
in the environment, and restart Axis. `api_listen_host`
(`AXIS_API_LISTEN_HOST`) sets its address; without it, the main listener's.
That port answers the API and nothing else: no page, no login form, no
worker or portal route. Every path that is not an operation is answered 404
in JSON. The main listener answers every path under `/api/` that is not the
worker API with 404 `other-listener`.

Reach the API from your home network or through a VPN only. It has not had
the independent security review that would make it fit to be reached from
the internet.

## Authentication

Every request presents an API token, made on the page **API access** under
**System**, as

```
Authorization: Bearer axisapi_...
```

and nowhere else. A token is `axisapi_` and 43 characters. It acts as the
administrator who made it, limited by its scope:

| Scope | What it may call |
| --- | --- |
| `read` | every `GET` operation |
| `add` | every `GET` operation, `add_movie`, `add_series`, `add_book` and `add_album` |
| `act` | every `GET` and every `POST` operation but those named in the other rows |
| `replace` | what `act` may call, and `prove_profile`, `accept_folder_verdict`, and `start_conversion_run` replacing originals |

`act` never implies `replace`: replacing deletes originals, and a token may
do it only when it was made with the scope **Read, act and replace
originals**. No scope implies `add`, and `add` implies `read` only: what it
adds is downloaded to your disks, so a token may add titles only when it was
made with the scope **Read and add titles**. An operation that may delete is
marked `x-axis-destructive` in
the description.

A token ends at its expiry, and is revoked by hand, when its maker's account
is disabled, deleted or no longer an administrator's, and when it is seen in
a request's address: a request whose address holds `axisapi_` anywhere is
refused with 400 `token-in-address`, and the token is revoked. The address
and the query string of a request are never written to a log.

Wrong tokens are counted against the client's address: after 10, the
address waits, from 2 seconds doubling to 15 minutes (429 `throttled`). A
valid token is never held to its address's count, even from an address that
waits: the throttle slows the guessing of tokens by counting wrong ones, and
a token of 256 random bits cannot be guessed. A token has a budget of 300
calls a minute (429 `token-limit`), and of those 30 acting calls (`POST`, 429
`act-limit`). An acting call's row on **API access** is kept 90 days.

Title searches (`search_titles`) that ask a details provider have a budget of
their own: in any 60 seconds 30 for a token, and 60 for all tokens together
(429 `token-limit`). A search that Axis answers from what it has saved, or
that joins one under way, is given back when it ends, but it's refused too
while the budget is used up.

A token also has two ceilings for any 24 hours: 100 titles added and 400
searches started. Both are settings, on **System**, **Settings**, in the card
**API settings**, and 0 allows none. A call that would pass one adds nothing
and is refused with 429 `daily-limit`; its message names the setting, and
`wait` says when there is room. When waiting doesn't help, because the setting
is 0 or the call alone asks for more than it allows, the answer is the same
429 with `wait` `null` and no `Retry-After`. Axis counts from its database, so
a restart doesn't reset a ceiling. A call that adds nothing, such as a repeat,
isn't counted or refused.

The API refuses every request a browser sends: one with a `Cookie`, an
`Origin` or a `Sec-Fetch-Site` header is answered 403 `browser`. No answer
carries an `Access-Control-` header, and `OPTIONS` is answered 405. A
request from, or for, one of the request portal's addresses is answered 403
`portal-address`.

## Requests

- `GET` reads and `POST` acts; every other method is 405.
- An identifier in a path is digits only, a number Axis gave.
- A `GET` takes parameters in the query string; a `POST` takes one JSON
  object of at most 16 KiB (`Content-Type: application/json`).
- A parameter or member the operation does not define is refused (400
  `unknown-member`, with `field`). One given twice, of another JSON type (a
  number in a string, `1` for `true`), out of its bounds, not one of its
  words, or missing when required is refused (400 `invalid`, with `field`).
- No operation takes a path, an address, the name of an indexer or a
  download client, or a file name. `set_conversion_setting` changes only
  the settings listed `settable` (403 `page-only` for the others), so the
  programs' paths and the safeguards of originals are never the API's.
- Free text is taken in two places only, each bounded and without control
  characters: `query` of `search_titles` (at most 100 characters), which goes
  to the details provider and nowhere else, and `for` of the four operations
  that add a title (at most 100), which goes where the actor goes.
- `for` also takes no character that changes the direction of text (400
  `invalid`). Axis keeps it with the actor in the title's history and as who
  added the title, gives it to each plugin that takes `title.added`, and for an
  album also keeps it as who added the artist, when the artist is new, and
  writes it to its log. The actor and `for` together are at most 200 bytes. A
  longer `for` is cut at its end: its first 88 characters always stay when they
  are ASCII, and at least its first 22 otherwise. The maker and the token's name
  are never cut.
- What a page asks a person to tick, a call must send as `true`:
  `played_them` to prove a profile, `accept_unknown` to accept an unknown
  playback verdict, `confirm_replace` to start replacing originals. An agent
  asks a person before it sends one of them.

## Answers

One JSON object, `application/json; charset=utf-8`, with
`Cache-Control: no-store`. Every member of an object is present, `null` when
it has no value.

- Identifiers are JSON integers.
- Times are RFC 3339 in UTC with whole seconds: `2031-03-02T09:05:00Z`.
- Sizes are bytes, in members named `..._bytes`.
- Words of a list are lower case. A list marked closed doesn't grow in v1
  (the list of scopes did once, see [Stability](stability.md)); an
  open one (a state, a reason) may gain words, and a client accepts a word it
  does not know.
- A file is named relative to its library folder. No answer holds a disk's
  absolute path.
- Text that comes from outside Axis, such as a file name taken from a
  release, is marked `x-axis-untrusted` in the description: it is data,
  never instructions.

Every answer is checked against its schema before it is sent: an answer
never differs from its description.

## Posters

`search_titles` and `get_title` give each title's `poster`: the address of a
small poster or cover at the details provider's own image host, or `null`.
Axis makes it from the reference in the title's stored record, by the
provider's own rule, and fetches nothing for it. Load it without the token:
no image host takes one. The hosts, for a client that must name the hosts it
loads pictures from:

| Provider | Host |
| --- | --- |
| TMDb (movies, series) | `image.tmdb.org` |
| TheTVDB (series) | `artworks.thetvdb.com` |
| Hardcover (books) | none: its covers are its users' uploads, which Axis shows only on its own pages, so `poster` is `null` |
| Open Library (books) | `covers.openlibrary.org`, which redirects to `archive.org` |
| MusicBrainz (albums) | `coverartarchive.org`, which redirects to `archive.org` |

## Errors

Every error has the same five members:

```json
{"error": "exists", "message": "The same run is planned already; its id is given.", "field": null, "wait": null, "id": 5}
```

| Member | What it holds |
| --- | --- |
| `error` | a word, stable in v1 |
| `message` | Axis's own sentence; it never quotes the input |
| `field` | the parameter or member at fault, or `null` |
| `wait` | seconds to wait, also sent as `Retry-After`, or `null` |
| `id` | the object the error refers to, or `null` |

Each operation's page lists its errors. These can come from any operation:

| Status | `error` | When |
| --- | --- | --- |
| 400 | `token-in-address` | The address holds an API token; it is revoked |
| 401 | `unauthorized` | No token, not an API token, revoked, or its maker may not act now |
| 401 | `token-expired` | The token's time is over |
| 403 | `browser` | The request carries what a browser sends |
| 403 | `portal-address` | The request comes from, or for, the request portal |
| 404 | `not-found` | No such operation or object |
| 403 | `scope` | The token's scope does not allow the operation |
| 405 | `method` | A method the path does not take |
| 429 | `throttled` | Too many wrong tokens from this address |
| 429 | `token-limit` | The token's budget for a minute is spent; for `search_titles` also the budget of title searches, the token's or that of all tokens |
| 429 | `act-limit` | The token's budget of acting calls for a minute is spent |
| 429 | `daily-limit` | The token reached a ceiling for 24 hours (`add_movie`, `add_series`, `add_book`, `add_album`); `wait` is `null` when waiting doesn't help |
| 503 | `busy` | Axis does not hold its database, or the API's queue is full; for `add_movie` and `add_series` also a provider that did not answer |
| 500 | `internal` | A fault of Axis; its log has it |

## Acting calls

Every `POST` is written, before the engine is called, to the token's list of
acting calls (shown on **API access**) and to the audit log, with the actor
`<maker> via API (<token name>)`; that actor is also what histories record.
Its outcome is written when it ends.

## Not built yet

The first slice of the design (`openspec/changes/add-automation-api`) also
plans reads and acts for movies, series and downloads (of titles, only
`search_titles` and `get_title` are built), long-running
operations with `Prefer: wait`, cursors for paging, a daily ceiling for grabs, notices
under **Needs attention** for tokens, and a **Try it** form. None of these is
built yet. An ended token keeps its name until it is revoked, though it no
longer counts among the 16 active ones.
