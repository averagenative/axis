<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# plan_conversion_run

Plan a conversion run.

`POST /api/v1/conversion-runs`

| | |
|---|---|
| Scope | `act` |
| Area | Conversions |
| Effects | changes conversion runs |
| Destructive | no |
| Success | 201 |

Plans a run as the page "Plan a conversion run" does: its list is made by a job, so the run starts in the state listing. A standing run needs a proven version, and one standing run may exist for each kind of library folder. It converts nothing until started.

## Parameters

| Name | In | Type | Required | Description |
|---|---|---|---|---|
| `profile_id` | body | identifier | yes | The profile to convert with, at its current version. |
| `scope` | body | word | yes | Every movie library folder, every TV library folder, or the library folders of root_ids. One of `movies`, `tv`, `roots`. |
| `root_ids` | body | list of identifiers (1 to 50 items) | no | With the scope roots: the library folders. |
| `standing` | body | boolean | no | Keep the run standing: it takes the files that arrive later too. Needs a proven version. false unless given. |
| `order` | body | word | no | The order of its list; saving unless given. One of `saving`, `fullest_volume`, `size`. |

## Example

```sh
curl -sS -X POST -H "Authorization: Bearer $AXIS_TOKEN" \
  -H "Content-Type: application/json" \
  --data '{"profile_id": 8, "scope": "movies", "standing": true}' \
  "http://axis.example.com:7802/api/v1/conversion-runs"
```

## Answer

201, One conversion run.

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
    "state" : "listing",
    "outcome" : null,
    "standing" : true,
    "units" : 0,
    "files" : 0,
    "waiting" : 0,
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
| 400 | `invalid` | A value of the wrong type, out of its bounds, missing, or given twice. |
| 400 | `token-in-address` | The request's address holds an API token. That token is revoked. |
| 400 | `unknown-member` | A parameter or member this operation does not define. |
| 401 | `token-expired` | The token's time is over. |
| 401 | `unauthorized` | No token, a token that is not an API token, a revoked one, or one whose maker may not act now. |
| 403 | `browser` | The request carries what a browser sends (Cookie, Origin or Sec-Fetch-Site). |
| 403 | `portal-address` | The request comes from, or for, one of the request portal's addresses. |
| 403 | `scope` | The token may read only, or this operation replaces originals and the token may not. |
| 404 | `not-found` | No such operation, or no such object. |
| 404 | `not-found` | No such run or profile. |
| 405 | `method` | A method the path does not take. |
| 409 | `busy-later` | Axis is busy with the run or its list; ask again later. |
| 409 | `exists` | The same run is planned already; id names it. |
| 409 | `refused` | A rule refuses it, such as a standing run with a version that is not proven. |
| 409 | `state` | The run is not in a state that allows it. |
| 413 | `too-large` | The body is over 16 KiB. |
| 415 | `content-type` | The body is not application/json. |
| 429 | `throttled` | Too many wrong tokens from this address. |
| 429 | `token-limit` | The token's budget for a minute is spent. |
| 500 | `internal` | A fault of Axis; the log has it. |
| 503 | `busy` | The daemon does not hold its database, or the API's queue is full. |

## Next

get_conversion_run until its state is ready, then start_conversion_run.
