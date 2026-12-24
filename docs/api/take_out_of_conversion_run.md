<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# take_out_of_conversion_run

Take movies, series or files out of a conversion run.

`POST /api/v1/conversion-runs/{run_id}/take-out`

| | |
|---|---|
| Scope | `act` |
| Area | Conversions |
| Effects | changes conversion runs |
| Destructive | no |
| Success | 200 |

As Take out of the run on the run's page: what is taken out is never converted by this run. Name units or file_ids to take out, or keep_units to keep only those and take out every other. Only files that wait can be taken out; what is being converted or done stays.

## Parameters

| Name | In | Type | Required | Description |
|---|---|---|---|---|
| `run_id` | path | identifier | yes | The run: ready, running, idle or paused. |
| `units` | body | list (1 to 1000 items) | no | Positions of movies or series to take out: every file of each that waits. |
| `file_ids` | body | list of identifiers (1 to 1000 items) | no | Files to take out, such as single episodes: each must still wait. |
| `keep_units` | body | list (1 to 1000 items) | no | Positions of the only movies or series to keep: every other one is taken out. Not with units. Each must be in the list, or nothing is taken out. |

## Example

```sh
curl -sS -X POST -H "Authorization: Bearer $AXIS_TOKEN" \
  -H "Content-Type: application/json" \
  --data '{"keep_units": [3, 7]}' \
  "http://axis.example.com:7802/api/v1/conversion-runs/5/take-out"
```

## Answer

200, One conversion run.

- `run` (object): The run as it is now.
  - `id` (identifier): The run's number.
  - `profile` (text, or null): The profile's slug.
  - `version` (integer): The profile version it converts with.
  - `proven` (boolean): That version is proven.
  - `scope` (word): Which files: movies, tv, roots or series.
  - `state` (word): listing, ready, running, idle (a standing run waiting for new files), paused, finished, cancelled or failed.
  - `outcome` (word, or null): trial or replace, once started.
  - `standing` (boolean): It takes the files that arrive later too.
  - `units` (integer): Movies and series in its list.
  - `files` (integer): Files in its list.
  - `waiting` (integer): Files that wait to be converted.
  - `list_text` (text, or null): What the making of its list said.
  - `pause_text` (text, or null): Why it is paused, in Axis's words.
  - `wait_text` (text, or null): What it waits for, in Axis's words.
  - `created_at` (time, or null): When it was planned.
  - `started_at` (time, or null): When it was started.
  - `finished_at` (time, or null): When it ended.
  - `page` (text): Its page in Axis.

```json
{
  "run" : {
    "id" : 5,
    "profile" : "movies-hevc",
    "version" : 2,
    "proven" : true,
    "scope" : "movies",
    "state" : "ready",
    "outcome" : null,
    "standing" : false,
    "units" : 2,
    "files" : 2,
    "waiting" : 2,
    "list_text" : null,
    "pause_text" : null,
    "wait_text" : null,
    "created_at" : "2031-03-02T09:05:00Z",
    "started_at" : null,
    "finished_at" : null,
    "page" : "/conversions/runs/5"
  }
}
```

## Errors

Every error has the members `error`, `message`, `field`, `wait` and `id` ([conventions](conventions.md)).

| Status | `error` | When |
|---|---|---|
| 400 | `invalid` | Nothing named, or units with keep_units. |
| 400 | `invalid` | A value of the wrong type, out of its bounds, missing, or given twice. |
| 400 | `token-in-address` | The request's address holds an API token. That token is revoked. |
| 400 | `unknown-member` | A parameter or member this operation does not define. |
| 401 | `token-expired` | The token's time is over. |
| 401 | `unauthorized` | No token, a token that is not an API token, a revoked one, or one whose maker may not act now. |
| 403 | `browser` | The request carries what a browser sends (Cookie, Origin or Sec-Fetch-Site). |
| 403 | `portal-address` | The request comes from, or for, one of the request portal's addresses. |
| 403 | `scope` | The token may read only, or this operation replaces originals and the token may not. |
| 404 | `not-found` | No such operation, or no such object. |
| 404 | `not-found` | No such run, movie, series or file in it. |
| 405 | `method` | A method the path does not take. |
| 409 | `busy-later` | Axis is busy with the run or its list; ask again later. |
| 409 | `state` | The run is not in a state that allows it, or a file named no longer waits. |
| 413 | `too-large` | The body is over 16 KiB. |
| 415 | `content-type` | The body is not application/json. |
| 429 | `throttled` | Too many wrong tokens from this address. |
| 429 | `token-limit` | The token's budget for a minute is spent. |
| 500 | `internal` | A fault of Axis; the log has it. |
| 503 | `busy` | The daemon does not hold its database, or the API's queue is full. |

## Next

list_conversion_run_units to see what is left, then start_conversion_run.
