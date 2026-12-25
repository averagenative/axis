<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# list_conversion_run_files

List the files of a movie or series in a conversion run.

`GET /api/v1/conversion-runs/{run_id}/units/{position}/files`

| | |
|---|---|
| Scope | `read` |
| Area | Conversions |
| Effects | reads |
| Destructive | no |
| Success | 200 |

A unit's files a page at a time, such as a series' episodes, with what became of each.

## Parameters

| Name | In | Type | Required | Description |
|---|---|---|---|---|
| `run_id` | path | identifier | yes | The run's number. |
| `position` | path | identifier | yes | The unit's position. |
| `after` | query | integer (0 to 2147483647) | no | The file position the page starts after; 0 unless given. |
| `limit` | query | integer (1 to 500) | no | Files at most; 100 unless given. |

## Example

```sh
curl -sS -H "Authorization: Bearer $AXIS_TOKEN" \
  "http://axis.example.com:7802/api/v1/conversion-runs/5/units/2/files?after=0&limit=100"
```

## Answer

200, A page of a unit's files.

- `items` (list of objects): The unit's files in list order, after the position given.
  - `id` (identifier): The file's entry in the run: what take_out_of_conversion_run's file_ids take.
  - `position` (integer): Its place in the run's list.
  - `path` (text, untrusted): The file within its library folder; names come from releases.
  - `season` (integer, or null): An episode's season.
  - `episode` (integer, or null): An episode's number.
  - `size` (integer): Its size in bytes.
  - `estimate` (integer): Its estimated size after, in bytes.
  - `state` (word): waiting, asked, done, skipped, failed or removed (taken out).
  - `conversion_id` (identifier, or null): Its conversion, once asked for.
  - `reason` (text, or null): Why it was skipped, failed or taken out, in Axis's words. For a file done, null, or which track it copied is damaged in the original too (it was converted all the same).
- `more` (boolean): Others follow: ask again with after set to the last position.

```json
{
  "items" : [
    {
      "id" : 4012,
      "position" : 3,
      "path" : "Lanterns/Season 01/Lanterns - S01E04.mkv",
      "season" : 1,
      "episode" : 4,
      "size" : 480000000,
      "estimate" : 190000000,
      "state" : "waiting",
      "conversion_id" : null,
      "reason" : null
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

take_out_of_conversion_run with file_ids.
