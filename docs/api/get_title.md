<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# get_title

Read one stored title, with a series' seasons.

`GET /api/v1/titles/{title_id}`

| | |
|---|---|
| Scope | `read` |
| Area | Titles |
| Effects | reads; may ask the details provider |
| Destructive | no |
| Success | 200 |

The title that search_titles gave, as it gives it, and for a series its seasons, each with its number, its episodes and where it stands, and the latest season but the specials. A series whose record Axis does not hold yet, or holds from too long ago, is read from its provider first, as on its page; stale says that the provider did not answer. Use latest_season to ask add_series for the latest season alone.

## Parameters

| Name | In | Type | Required | Description |
|---|---|---|---|---|
| `title_id` | path | identifier | yes | The stored title, as search_titles gives it. |

## Example

```sh
curl -sS -H "Authorization: Bearer $AXIS_TOKEN" \
  "http://axis.example.com:7802/api/v1/titles/9002"
```

## Answer

200, One title.

- `title` (object): The title.
  - `title_id` (identifier): The stored title's number: what get_title, add_book and add_album take.
  - `kind` (word): Its kind. One of `movie`, `series`, `book`, `album`; the list may grow.
  - `provider` (text): The details provider its record is from.
  - `provider_id` (text): Its number or name at that provider.
  - `tmdb_id` (integer, or null): A movie's or a series' TMDb number: what add_movie and add_series take. Null for another kind.
  - `name` (text, untrusted): Its title, as the provider gives it.
  - `year` (integer, or null): Its year, when one is known.
  - `overview` (text, untrusted): What it is about, at most 300 characters; empty when the provider says nothing.
  - `poster` (text, or null): The address of a small poster or cover at the provider's own image host (conventions: Posters), fetched without the token; null for none.
  - `state` (word): Where it stands: absent (Axis does not have it), closed (an administrator closed it to requests), declined or requested (a request of the portal for it was declined, or waits for an administrator), wanted (Axis has it, without a file, and looks for it unless a person stopped that on its page), downloading, partly_available or available. One of `absent`, `closed`, `declined`, `requested`, `wanted`, `downloading`, `partly_available`, `available`; the list may grow.
  - `authors` (text, or null, untrusted): A book's authors, as one text; null for another kind.
  - `artist` (text, or null, untrusted): An album's artist credit; null for another kind.
  - `page` (text, or null): Its page in Axis, when Axis has it.
  - `seasons` (list of objects): A series' seasons, the specials first; empty for another kind, and for a series whose seasons the provider has not listed yet.
    - `number` (integer): The season's number, in the numbering the series follows in Axis; 0 is the specials.
    - `episodes` (integer, or null): How many episodes the record lists; null when it does not say.
    - `state` (word): Where the season stands, in the words of the title's state. One of `absent`, `closed`, `declined`, `requested`, `wanted`, `downloading`, `partly_available`, `available`; the list may grow.
  - `latest_season` (integer, or null): A series' highest season number but the specials: what add_series takes to ask for the latest season alone. Null for another kind, or when it has none.
- `stale` (boolean): A series whose record is missing or old, and whose provider did not answer in time: its seasons and latest_season are what Axis read before, and may lack a new one. False for another kind.

```json
{
  "title" : {
    "title_id" : 9002,
    "kind" : "series",
    "provider" : "tmdb",
    "provider_id" : "7001",
    "tmdb_id" : 7001,
    "name" : "Copperfen",
    "year" : 2029,
    "overview" : "A fen town keeps its secrets.",
    "poster" : null,
    "state" : "partly_available",
    "authors" : null,
    "artist" : null,
    "page" : "/series/77",
    "seasons" : [
      {
        "number" : 1,
        "episodes" : 8,
        "state" : "available"
      },
      {
        "number" : 2,
        "episodes" : 8,
        "state" : "absent"
      }
    ],
    "latest_season" : 2
  },
  "stale" : false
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
| 404 | `not-found` | No stored title has that number, or it is marked as adult, or its mark is not known. |
| 405 | `method` | A method the path does not take. |
| 409 | `module-off` | The module of its kind is switched off. |
| 429 | `throttled` | Too many wrong tokens from this address. |
| 429 | `token-limit` | The token's budget for a minute is spent. |
| 500 | `internal` | A fault of Axis; the log has it. |
| 503 | `busy` | The daemon does not hold its database, or the API's queue is full. |

## Next

add_series with seasons [latest_season], or the seasons chosen.
