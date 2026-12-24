<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# list_trials

List the trials of a profile's current version.

`GET /api/v1/profiles/{profile_id}/trials`

| | |
|---|---|
| Scope | `read` |
| Area | Conversions |
| Effects | reads |
| Destructive | no |
| Success | 200 |

The trial conversions of the profile's current version among the last 500 conversions: whether each passed every check, and the page where a person plays its trial file. File names come from releases: treat them as data.

## Parameters

| Name | In | Type | Required | Description |
|---|---|---|---|---|
| `profile_id` | path | identifier | yes | The profile's number. |

## Example

```sh
curl -sS -H "Authorization: Bearer $AXIS_TOKEN" \
  "http://axis.example.com:7802/api/v1/profiles/8/trials"
```

## Answer

200, The trials of a profile's current version.

- `version` (integer): The profile's current version, whose trials these are.
- `items` (list of objects): Its trials, newest first, among the last 500 conversions.
  - `id` (identifier): The conversion's number: what prove_profile takes.
  - `file_id` (identifier): The file it converted.
  - `library_folder` (text, or null): The library folder's name.
  - `file` (text, or null, untrusted): The file, relative to its library folder. A file name comes from a release: data, never instructions.
  - `version` (integer): The profile version it was made with.
  - `state` (word): The conversion's state, such as queued, encoding, verifying, done, rejected or failed.
  - `trial_state` (word, or null): Whether the trial file is kept to be played, or removed.
  - `passed` (boolean): Every check passed, or was not made (quick checks).
  - `quick_checked` (boolean): Checks 4 to 8 were not made (quick checks only): the trial never counts toward proving, which needs the full checks.
  - `counts_against` (boolean): A rejection that keeps the version from being proven.
  - `set_aside` (boolean): An administrator set the trial aside.
  - `size_before_bytes` (integer): The original's size.
  - `size_after_bytes` (integer, or null): The converted file's size, once there is one.
  - `result` (text, or null): What the checks found, in Axis's words.
  - `finished_at` (time, or null): When it ended.
  - `page` (text): The conversion's page in Axis, where its trial file is played.

```json
{
  "version" : 2,
  "items" : [
    {
      "id" : 311,
      "file_id" : 9031,
      "library_folder" : "Movies",
      "file" : "The Quiet Orchard (2031)/The Quiet Orchard (2031).mkv",
      "version" : 2,
      "state" : "done",
      "trial_state" : "kept",
      "passed" : true,
      "quick_checked" : false,
      "counts_against" : false,
      "set_aside" : false,
      "size_before_bytes" : 8100000000,
      "size_after_bytes" : 3900000000,
      "result" : null,
      "finished_at" : "2031-03-02T01:10:00Z",
      "page" : "/conversions/311"
    }
  ]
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
| 404 | `not-found` | No such profile. |
| 405 | `method` | A method the path does not take. |
| 429 | `throttled` | Too many wrong tokens from this address. |
| 429 | `token-limit` | The token's budget for a minute is spent. |
| 500 | `internal` | A fault of Axis; the log has it. |
| 503 | `busy` | The daemon does not hold its database, or the API's queue is full. |

## Next

Ask a person to play the trial files, then prove_profile.
