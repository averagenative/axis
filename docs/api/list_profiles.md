<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# list_profiles

List the conversion profiles.

`GET /api/v1/profiles`

| | |
|---|---|
| Scope | `read` |
| Area | Conversions |
| Effects | reads |
| Destructive | no |
| Success | 200 |

Every conversion profile at its current version, with its definition and whether that version is proven. Built-in profiles cannot be edited: copy one with copy_profile and edit the copy.

## Parameters

| Name | In | Type | Required | Description |
|---|---|---|---|---|
| `archived` | query | boolean | no | Include archived profiles. false unless given. |

## Example

```sh
curl -sS -H "Authorization: Bearer $AXIS_TOKEN" \
  "http://axis.example.com:7802/api/v1/profiles?archived=false"
```

## Answer

200, The conversion profiles.

- `items` (list of objects): The profiles, built-in ones first.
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

```json
{
  "items" : [
    {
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
        "kind" : "video",
        "codec" : "hevc"
      },
      "unusable" : null,
      "page" : "/profiles/movies-hevc"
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
| 405 | `method` | A method the path does not take. |
| 429 | `throttled` | Too many wrong tokens from this address. |
| 429 | `token-limit` | The token's budget for a minute is spent. |
| 500 | `internal` | A fault of Axis; the log has it. |
| 503 | `busy` | The daemon does not hold its database, or the API's queue is full. |

## Next

get_profile for where proving stands.
