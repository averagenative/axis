<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# add_series

Add a series, or seasons of one, by its TMDb number, and search for them.

`POST /api/v1/series`

| | |
|---|---|
| Scope | `act` |
| Area | Movies and series |
| Effects | adds a series and searches for its seasons |
| Destructive | no |
| Success | 200 |

For a service that takes and approves requests of its own, such as Jellyseerr: Axis adds the series as an approval of one of its own requests does, with the library folder and quality profile set for requested series and nothing monitored, then monitors the seasons given and queues their searches. A series Axis has already keeps its folder, profile and monitoring: the seasons given are switched on, never off. Calling it again is safe.

## Parameters

| Name | In | Type | Required | Description |
|---|---|---|---|---|
| `tmdb_id` | body | integer (1 to 2147483647) | yes | The series' TMDb number, as themoviedb.org's address of it has it. |
| `seasons` | body | list (0 to 100 items) | no | The season numbers to monitor and search for, each one the series' record has (0 is the specials). Left out: every season but the specials. |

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
  - `seasons` (list): A series: the seasons now monitored and searched for because of this call (switched on, never off). A movie: empty.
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
| 400 | `invalid` | A season the series' record does not have. |
| 400 | `invalid` | A value of the wrong type, out of its bounds, missing, or given twice. |
| 400 | `token-in-address` | The request's address holds an API token. That token is revoked. |
| 400 | `unknown-member` | A parameter or member this operation does not define. |
| 401 | `token-expired` | The token's time is over. |
| 401 | `unauthorized` | No token, a token that is not an API token, a revoked one, or one whose maker may not act now. |
| 403 | `browser` | The request carries what a browser sends (Cookie, Origin or Sec-Fetch-Site). |
| 403 | `portal-address` | The request comes from, or for, one of the request portal's addresses. |
| 403 | `scope` | The token may read only, or this operation replaces originals and the token may not. |
| 404 | `not-found` | No such operation, or no such object. |
| 404 | `not-found` | The details provider has no title of that kind with that number. |
| 405 | `method` | A method the path does not take. |
| 409 | `module-off` | The Movies or TV module is switched off. |
| 409 | `needs-placement` | Axis does not have the title yet, and no library folder and quality profile are set for requested titles of its kind (Requests, Where approved titles go). |
| 409 | `refused` | The Movies or TV module refused to add it; the message says why. |
| 413 | `too-large` | The body is over 16 KiB. |
| 415 | `content-type` | The body is not application/json. |
| 429 | `throttled` | Too many wrong tokens from this address. |
| 429 | `token-limit` | The token's budget for a minute is spent. |
| 500 | `internal` | A fault of Axis; the log has it. |
| 503 | `busy` | The daemon does not hold its database, or the API's queue is full. |

## Next

Nothing: Axis searches, downloads and imports the seasons by itself.
