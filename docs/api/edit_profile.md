<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# edit_profile

Edit a conversion profile's definition.

`POST /api/v1/profiles/{profile_id}/edit`

| | |
|---|---|
| Scope | `act` |
| Area | Conversions |
| Effects | changes conversion profiles |
| Destructive | no |
| Success | 200 |

Saves a new version of a profile that is not built in, read by the profile form's own strict rules. A version whose definition changed is locked until proven again, unless its proof carries; one that changes nothing makes no version.

## Parameters

| Name | In | Type | Required | Description |
|---|---|---|---|---|
| `profile_id` | path | identifier | yes | The profile to edit; not a built-in one. |
| `version` | body | integer (1 to 100000) | yes | The version the edit was made from, as get_profile gave it: an edit made from an older version is refused. |
| `definition` | body | object | yes | The whole definition, as get_profile gives it, changed. It is read by the profile form's own strict rules. Its rules: docs/09-prove-a-profile-with-trials.md and the profile form: the members the page's form has |
| `name` | body | text (1 to 80 characters) | no | A new name; the old one stays unless given. |
| `note` | body | text (0 to 500 characters) | no | Why it was changed, for the version's history. |

## Example

```sh
curl -sS -X POST -H "Authorization: Bearer $AXIS_TOKEN" \
  -H "Content-Type: application/json" \
  --data '{"version": 1, "definition": {"kind": "video", "codec": "hevc", "bit_depth": 10, "container": "mkv"}, "note": "CRF by size"}' \
  "http://axis.example.com:7802/api/v1/profiles/8/edit"
```

## Answer

200, One conversion profile.

- `profile` (object): The profile.
  - `id` (identifier): The profile's number, used in paths.
  - `slug` (text): The profile's short name, as its page's address has it.
  - `name` (text): Its name.
  - `kind` (word): What it converts. One of `video`, `audio`.
  - `built_in` (boolean): A built-in profile is copied, never edited.
  - `archived` (boolean): An archived profile is offered nowhere.
  - `copied_from` (text, or null): The slug it was copied from.
  - `version` (integer): The number of its current version. Each edit that changes the definition makes a new version, which must be proven again unless its proof carries.
  - `proven` (boolean): The current version is proven: a run with it may replace originals.
  - `proof_method` (text, or null): How it was proven: trials, carried or canary.
  - `definition` (object, or null): The current version's definition, as edit_profile takes it.
  - `unusable` (text, or null): Why the stored definition cannot be used, when it cannot.
  - `page` (text): The profile's page in Axis.
- `proving` (object, or null): For a video profile, where proving its current version stands; null for an audio profile.
  - `passed` (integer): Trials of the current version that passed every check, on different files.
  - `against` (integer): Trials rejected by a check of the converted file, which keep the version from being proven.
  - `set_aside` (integer): Rejected trials an administrator set aside.
  - `proven` (boolean): The version is proven.
  - `page` (text): The page where a person proves the version by hand.

```json
{
  "profile" : {
    "id" : 8,
    "slug" : "movies-hevc",
    "name" : "Movies HEVC",
    "kind" : "video",
    "built_in" : false,
    "archived" : false,
    "copied_from" : "space_saver",
    "version" : 2,
    "proven" : false,
    "proof_method" : null,
    "definition" : {
      "kind" : "video"
    },
    "unusable" : null,
    "page" : "/profiles/movies-hevc"
  },
  "proving" : {
    "passed" : 0,
    "against" : 0,
    "set_aside" : 0,
    "proven" : false,
    "page" : "/conversions/prove/42"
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
| 404 | `not-found` | No such profile. |
| 405 | `method` | A method the path does not take. |
| 409 | `conflict` | The profile changed since the version given. |
| 409 | `refused` | A built-in profile, or an archived one. |
| 413 | `too-large` | The body is over 16 KiB. |
| 415 | `content-type` | The body is not application/json. |
| 429 | `throttled` | Too many wrong tokens from this address. |
| 429 | `token-limit` | The token's budget for a minute is spent. |
| 500 | `internal` | A fault of Axis; the log has it. |
| 503 | `busy` | The daemon does not hold its database, or the API's queue is full. |

## Next

plan_conversion_run with the outcome trial, to make trials of the new version.
