<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# list_library_folders

List the library folders.

`GET /api/v1/library-folders`

| | |
|---|---|
| Scope | `read` |
| Area | Conversions |
| Effects | reads |
| Destructive | no |
| Success | 200 |

Every library folder with what it holds, how many media server libraries map it, and its acceptances of an unknown playback verdict. No answer names a place on a disk.

## Example

```sh
curl -sS -H "Authorization: Bearer $AXIS_TOKEN" \
  "http://axis.example.com:7802/api/v1/library-folders"
```

## Answer

200, The library folders.

- `items` (list of objects): The library folders, by name.
  - `id` (identifier): The library folder's number.
  - `name` (text): Its name.
  - `kind` (word): What it holds: movies, tv, other, books, ...
  - `media_server_libraries` (integer): How many media server libraries map it. With none, its playback verdict is unknown and only an acceptance of the folder lets replacements run.
  - `accepted_verdicts` (list of objects): Its acceptances of the unknown verdict.
    - `profile` (text): The profile's slug.
    - `version` (integer): The version it was given for.
    - `counts` (boolean): It counts now: that version is still current, and no media server library maps the folder.
    - `accepted_by` (text): Who accepted it.
    - `accepted_at` (time, or null): When.

```json
{
  "items" : [
    {
      "id" : 1,
      "name" : "Movies",
      "kind" : "movies",
      "media_server_libraries" : 0,
      "accepted_verdicts" : []
    }
  ]
}
```

## Errors

Every error has the members `error`, `message`, `field`, `wait` and `id` ([conventions](conventions.md)).

| Status | `error` | When |
|---|---|---|
| 400 | `token-in-address` | The request's address holds an API token. That token is revoked. |
| 401 | `token-expired` | The token's time is over. |
| 401 | `unauthorized` | No token, a token that is not an API token, a revoked one, or one whose maker may not act now. |
| 403 | `browser` | The request carries what a browser sends (Cookie, Origin or Sec-Fetch-Site). |
| 403 | `portal-address` | The request comes from, or for, one of the request portal's addresses. |
| 404 | `not-found` | No such operation, or no such object. |
| 405 | `method` | A method the path does not take. |
| 429 | `throttled` | Too many wrong tokens from this address. |
| 429 | `token-limit` | The token's budget for a minute is spent. |
| 500 | `internal` | A fault of Axis; the log has it. |
| 503 | `busy` | The daemon does not hold its database, or the API's queue is full. |

## Next

accept_folder_verdict for a folder no media server maps.
