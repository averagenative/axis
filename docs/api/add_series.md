<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# add_series

Add a series, or seasons of one, by its TMDb number, and search for them.

`POST /api/v1/series`

| | |
|---|---|
| Scope | `add` |
| Area | Titles |
| Effects | adds a series and searches for its seasons |
| Destructive | no |
| Success | 200 |

For a service that takes and approves requests of its own, such as Jellyseerr: Axis adds the series as an approval of one of its own requests does, with the library folder and quality profile set for requested series, monitors the seasons given and queues a search for each. It does all of it or nothing. A series Axis has already keeps its folder, profile and monitoring, and added is false: a season named for the first time is switched on when it is off, and a season that an earlier call named is left as it is, so calling it again is safe and never switches on what a person switched off. Each token may add only so many titles, and start only so many searches, in 24 hours (Settings, API).

## Parameters

| Name | In | Type | Required | Description |
|---|---|---|---|---|
| `tmdb_id` | body | integer (1 to 2147483647) | yes | The series' TMDb number, as themoviedb.org's address of it has it. |
| `seasons` | body | list (1 to 100 items) | no | The season numbers to monitor and search for (0 is the specials), each one that the series has in the numbering it follows in Axis. Left out, for a series Axis does not have: every season but the specials. Left out, for a series Axis has: none, and nothing changes. |
| `for` | body | text (1 to 100 characters) | no | (Since 1.3.) Who the title is added for, such as the chat account of the person the client acts for: at most 100 characters, without control characters or characters that change the direction of text. It is added to the actor ("alice via API (lattice) for @sam:matrix.example.com") in the title's history and in who added it, as its page shows, and goes with the actor to every plugin that takes title.added; for an album it is also kept as who added the album's artist, when that is new, and written to Axis's log. The whole text is at most 200 bytes, and a longer one is cut at the end of for, never in the token's name: for always keeps its first 88 characters when they are ASCII, and at least its first 22 otherwise. It is not an account of Axis's. |

## Example

```sh
curl -sS -X POST -H "Authorization: Bearer $AXIS_TOKEN" \
  -H "Content-Type: application/json" \
  --data '{"tmdb_id": 7001, "seasons": [1, 2]}' \
  "http://axis.example.com:7802/api/v1/series"
```

## Answer

200, A movie or a series that Axis now looks after.

- `title` (object): The title.
  - `kind` (word): What was added. One of `movie`, `series`.
  - `id` (identifier): The movie's or the series' number in Axis.
  - `title_id` (identifier): The stored title's number.
  - `tmdb_id` (integer): The TMDb number it was asked by.
  - `name` (text, untrusted): Its title, as the details provider gives it.
  - `year` (integer, or null): Its year, when one is known.
  - `added` (boolean): Axis added it now. False: Axis had it already, and kept its library folder and quality profile.
  - `seasons` (list): A series: the seasons that this call switched on and searches for; empty when it changed nothing. A movie: empty.
  - `page` (text): Its page in Axis.

```json
{
  "title" : {
    "kind" : "series",
    "id" : 77,
    "title_id" : 9002,
    "tmdb_id" : 7001,
    "name" : "Copperfen",
    "year" : 2029,
    "added" : true,
    "seasons" : [
      1,
      2
    ],
    "page" : "/series/77"
  }
}
```

## Errors

Every error has the members `error`, `message`, `field`, `wait` and `id` ([conventions](conventions.md)).

| Status | `error` | When |
|---|---|---|
| 400 | `invalid` | A season that the series does not have in the numbering it follows in Axis, also after Axis read its seasons again. |
| 400 | `invalid` | A value of the wrong type, out of its bounds, missing, or given twice. |
| 400 | `token-in-address` | The request's address holds an API token. That token is revoked. |
| 400 | `unknown-member` | A parameter or member this operation does not define. |
| 401 | `token-expired` | The token's time is over. |
| 401 | `unauthorized` | No token, a token that is not an API token, a revoked one, or one whose maker may not act now. |
| 403 | `browser` | The request carries what a browser sends (Cookie, Origin or Sec-Fetch-Site). |
| 403 | `portal-address` | The request comes from, or for, one of the request portal's addresses. |
| 403 | `scope` | The token's scope is not the one this operation needs. |
| 404 | `not-found` | No such operation, or no such object. |
| 404 | `not-found` | The details provider has no title of that kind with that number. |
| 405 | `method` | A method the path does not take. |
| 409 | `closed` | An administrator closed the title to requests, whether Axis has it or not. |
| 409 | `module-off` | The Requests module, or the Movies or TV module, is switched off; the message says which. |
| 409 | `needs-placement` | Axis does not have the title yet, and no library folder and quality profile are set for requested titles of its kind (Media, Requests, Defaults). |
| 409 | `needs-provider-key` | No key is set for the details provider (Settings, Metadata). |
| 409 | `refused` | The Movies or TV module refused to add it; Axis's log says why. |
| 413 | `too-large` | The body is over 16 KiB. |
| 415 | `content-type` | The body is not application/json. |
| 429 | `daily-limit` | The token added as many titles, or started as many searches, as the settings under API allow in 24 hours. The message names the setting, and wait says when there is room. wait is null, and there is no Retry-After, when waiting does not help: the setting is 0, or the call alone asks for more than it allows. |
| 429 | `throttled` | Too many wrong tokens from this address. |
| 429 | `token-limit` | The token's budget for a minute is spent. |
| 500 | `internal` | A fault of Axis; the log has it. |
| 503 | `busy` | The daemon does not hold its database, or the API's queue is full. |
| 503 | `busy` | The details provider, or TheTVDB for a series that follows its numbering, did not answer. Nothing was added: call again after wait seconds. |

## Next

Nothing: Axis searches, downloads and imports the seasons by itself.
