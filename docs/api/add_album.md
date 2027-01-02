<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# add_album

Add an album by its stored title, and get it.

`POST /api/v1/albums`

| | |
|---|---|
| Scope | `add` |
| Area | Titles |
| Effects | adds an album and searches for it |
| Destructive | no |
| Success | 200 |

For a client that offers a window to ask for titles: Axis adds the album that search_titles found to Music, with the Music folder and format profile set for albums added through the API (Media, Requests, Defaults) and Get this album on, so that Music searches for it. An album Music has already is left as it is, and added is false, so calling it again is safe. It counts one title and one search against the token's ceilings (Settings, API).

## Parameters

| Name | In | Type | Required | Description |
|---|---|---|---|---|
| `title_id` | body | identifier | yes | The stored title, as search_titles or get_title gives it. |
| `for` | body | text (1 to 100 characters) | no | (Since 1.3.) Who the title is added for, such as the chat account of the person the client acts for: at most 100 characters, without control characters or characters that change the direction of text. It is added to the actor ("alice via API (lattice) for @sam:matrix.example.com") in the title's history and in who added it, as its page shows, and goes with the actor to every plugin that takes title.added; for an album it is also kept as who added the album's artist, when that is new, and written to Axis's log. The whole text is at most 200 bytes, and a longer one is cut at the end of for, never in the token's name: for always keeps its first 88 characters when they are ASCII, and at least its first 22 otherwise. It is not an account of Axis's. |

## Example

```sh
curl -sS -X POST -H "Authorization: Bearer $AXIS_TOKEN" \
  -H "Content-Type: application/json" \
  --data '{"title_id": 9004}' \
  "http://axis.example.com:7802/api/v1/albums"
```

## Answer

200, An album that Axis now looks after.

- `album` (object): The album.
  - `kind` (word): What was added. One of `album`.
  - `id` (identifier): The album's number in Axis.
  - `title_id` (identifier): The stored title's number.
  - `name` (text, untrusted): Its title, as the provider gives it.
  - `year` (integer, or null): Its year, when one is known.
  - `added` (boolean): Axis added it now. False: Music had it already, and it was left as it is, Get this album on or off.
  - `page` (text): Its page in Axis.

```json
{
  "album" : {
    "kind" : "album",
    "id" : 12,
    "title_id" : 9004,
    "name" : "Lanterns Over Copperfen",
    "year" : 2028,
    "added" : true,
    "page" : "/music/albums/12"
  }
}
```

## Errors

Every error has the members `error`, `message`, `field`, `wait` and `id` ([conventions](conventions.md)).

| Status | `error` | When |
|---|---|---|
| 400 | `invalid` | A value of the wrong type, out of its bounds, missing, or given twice. |
| 400 | `token-in-address` | The request's address holds an API token. That token is revoked. |
| 400 | `unknown-member` | A parameter or member this operation does not define. |
| 401 | `token-expired` | The token's time is over. |
| 401 | `unauthorized` | No token, a token that is not an API token, a revoked one, or one whose maker may not act now. |
| 403 | `browser` | The request carries what a browser sends (Cookie, Origin or Sec-Fetch-Site). |
| 403 | `portal-address` | The request comes from, or for, one of the request portal's addresses. |
| 403 | `scope` | The token's scope is not the one this operation needs. |
| 404 | `not-found` | No such operation, or no such object. |
| 404 | `not-found` | No stored title has that number. |
| 405 | `method` | A method the path does not take. |
| 409 | `module-off` | The Requests module, or the Music module, is switched off; the message says which. |
| 409 | `needs-placement` | Music does not have it, and no Music folder and format profile are set for albums added through the API (Media, Requests, Defaults). |
| 409 | `not-an-album` | The stored title is not an album. |
| 409 | `refused` | The Music module refused to add it; Axis's log says why. |
| 413 | `too-large` | The body is over 16 KiB. |
| 415 | `content-type` | The body is not application/json. |
| 429 | `daily-limit` | The token added as many titles, or started as many searches, as the settings under API allow in 24 hours, as for add_movie. |
| 429 | `throttled` | Too many wrong tokens from this address. |
| 429 | `token-limit` | The token's budget for a minute is spent. |
| 500 | `internal` | A fault of Axis; the log has it. |
| 503 | `busy` | The daemon does not hold its database, or the API's queue is full. |

## Next

Nothing: Music searches for it, downloads and imports it by itself.
