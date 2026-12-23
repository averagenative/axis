<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# list_conversion_run_units

List a conversion run's movies and series.

`GET /api/v1/conversion-runs/{run_id}/units`

| | |
|---|---|
| Scope | `read` |
| Area | Conversions |
| Effects | reads |
| Destructive | no |
| Success | 200 |

The run's list a page at a time, as its page shows it: each movie or series with its position, its files, and what became of them. Movies and series taken out stay listed, marked.

## Parameters

| Name | In | Type | Required | Description |
|---|---|---|---|---|
| `run_id` | path | identifier | yes | The run's number. |
| `after` | query | integer (0 to 2147483647) | no | The position the page starts after; 0 unless given. |
| `limit` | query | integer (1 to 500) | no | Units at most; 100 unless given. |

## Example

```sh
curl -sS -H "Authorization: Bearer $AXIS_TOKEN" \
  "http://axis.example.com:7802/api/v1/conversion-runs/5/units?after=0&limit=100"
```

## Answer

200, A page of a run's list.

- `items` (list of objects): Units in list order, after the position given.
  - `position` (integer): Its place in the run's list: what take_out_of_conversion_run's units and keep_units take, and list_conversion_run_files' path.
  - `kind` (word): What the unit is: a movie, a series, or a file of no title.
  - `title` (text, or null, untrusted): The movie's or series' title, when the unit is one, from the details provider.
  - `year` (integer, or null): Its year, when known.
  - `library_folder` (text, or null): The library folder's name.
  - `path` (text, or null, untrusted): Its folder or file within the library folder; names come from releases.
  - `files` (integer): Its files in the list.
  - `size` (integer): Their size in bytes.
  - `estimate` (integer): Their estimated size after, in bytes.
  - `taken_out` (boolean): It was taken out of the run.
  - `beyond_cap` (boolean): It is past the run's limits.
  - `waiting` (integer): Its files that wait: only those can be taken out.
  - `asked` (integer): Its files being converted.
  - `done` (integer): Its files converted.
  - `skipped` (integer): Its files skipped.
  - `failed` (integer): Its files that failed.
- `more` (boolean): Others follow: ask again with after set to the last position.

```json
{
  "items" : [
    {
      "position" : 1,
      "kind" : "movie",
      "title" : "Copper Road",
      "year" : 2002,
      "library_folder" : "Movies",
      "path" : "Copper Road (2002)",
      "files" : 1,
      "size" : 19000000000,
      "estimate" : 2400000000,
      "taken_out" : false,
      "beyond_cap" : false,
      "waiting" : 1,
      "asked" : 0,
      "done" : 0,
      "skipped" : 0,
      "failed" : 0
    }
  ],
  "more" : false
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
| 404 | `not-found` | No such operation, or no such object. |
| 404 | `not-found` | No such run or profile. |
| 405 | `method` | A method the path does not take. |
| 409 | `busy-later` | Axis is busy with the run or its list; ask again later. |
| 409 | `exists` | The same run is planned already; id names it. |
| 409 | `refused` | A rule refuses it, such as a standing run with a version that is not proven. |
| 409 | `state` | The run is not in a state that allows it. |
| 429 | `throttled` | Too many wrong tokens from this address. |
| 429 | `token-limit` | The token's budget for a minute is spent. |
| 500 | `internal` | A fault of Axis; the log has it. |
| 503 | `busy` | The daemon does not hold its database, or the API's queue is full. |

## Next

list_conversion_run_files for a series' episodes; take_out_of_conversion_run.
