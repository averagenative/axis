<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# start_conversion_run

Start or resume a conversion run.

`POST /api/v1/conversion-runs/{run_id}/start`

| | |
|---|---|
| Scope | `act` |
| Area | Conversions |
| Effects | changes conversion runs; may delete originals |
| Destructive | yes |
| Success | 200 |

Starts a ready run, or resumes a paused one, with trials or replacing originals, as the run's page does. Replacing deletes each original once its conversion passed every check: it needs a proven version and confirm_replace. A standing run is started replacing. An agent asks before it replaces.

## Parameters

| Name | In | Type | Required | Description |
|---|---|---|---|---|
| `run_id` | path | identifier | yes | The run, ready or paused. |
| `outcome` | body | word | yes | trial: each file is converted, checked and kept aside to be played, the library untouched. replace: each original is replaced once its conversion passes every check; needs a proven version. One of `trial`, `replace`. |
| `confirm_replace` | body | boolean | no | With replace: true says you understand that originals are deleted. An agent must not send it without asking. |

## Example

```sh
curl -sS -X POST -H "Authorization: Bearer $AXIS_TOKEN" \
  -H "Content-Type: application/json" \
  --data '{"outcome": "replace", "confirm_replace": true}' \
  "http://axis.example.com:7802/api/v1/conversion-runs/5/start"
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
    "state" : "running",
    "outcome" : "replace",
    "standing" : true,
    "units" : 31,
    "files" : 31,
    "waiting" : 31,
    "list_text" : null,
    "pause_text" : null,
    "wait_text" : null,
    "created_at" : "2031-03-02T09:05:00Z",
    "started_at" : "2031-03-02T09:10:00Z",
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

get_conversion_run, and resume_conversion_work if the work is held.
