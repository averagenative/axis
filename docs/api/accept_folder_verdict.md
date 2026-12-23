<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# accept_folder_verdict

Accept the unknown playback verdict of a folder no media server maps.

`POST /api/v1/library-folders/{root_id}/accept-verdict`

| | |
|---|---|
| Scope | `replace` |
| Area | Conversions |
| Effects | changes playback verdicts |
| Destructive | no |
| Success | 200 |

A replacement needs the folder's playback verdict safe, or unknown and accepted. A folder that no media server library maps is unknown with nothing behind it; this accepts that, for the profile's current version, as the profile's pairing page does. It counts only while no media server library maps the folder, and never for risky. An agent asks first, and sends accept_unknown only when told so.

## Parameters

| Name | In | Type | Required | Description |
|---|---|---|---|---|
| `root_id` | path | identifier | yes | The library folder. |
| `profile_id` | body | identifier | yes | The profile. |
| `version` | body | integer (1 to 100000) | yes | The profile's current version, which the acceptance is for. |
| `accept_unknown` | body | boolean | yes | true: you accept that nothing is known of this folder's players, so replacements may delete originals some devices cannot play. An agent must not send it without asking. |

## Example

```sh
curl -sS -X POST -H "Authorization: Bearer $AXIS_TOKEN" \
  -H "Content-Type: application/json" \
  --data '{"profile_id": 8, "version": 2, "accept_unknown": true}' \
  "http://axis.example.com:7802/api/v1/library-folders/1/accept-verdict"
```

## Answer

200, One library folder.

- `library_folder` (object): The library folder as it is now.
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
  "library_folder" : {
    "id" : 1,
    "name" : "Movies",
    "kind" : "movies",
    "media_server_libraries" : 0,
    "accepted_verdicts" : [
      {
        "profile" : "movies-hevc",
        "version" : 2,
        "counts" : true,
        "accepted_by" : "alice via API (home-agent)",
        "accepted_at" : "2031-03-02T09:00:00Z"
      }
    ]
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
| 404 | `not-found` | No such library folder or profile, or the profile does not apply to the folder. |
| 405 | `method` | A method the path does not take. |
| 409 | `refused` | A media server library maps the folder, or the version given is not the current one. |
| 413 | `too-large` | The body is over 16 KiB. |
| 415 | `content-type` | The body is not application/json. |
| 429 | `throttled` | Too many wrong tokens from this address. |
| 429 | `token-limit` | The token's budget for a minute is spent. |
| 500 | `internal` | A fault of Axis; the log has it. |
| 503 | `busy` | The daemon does not hold its database, or the API's queue is full. |

## Next

plan_conversion_run.
