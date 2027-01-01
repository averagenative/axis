<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# list_request_kinds

Say which kinds of title can be searched for and added now.

`GET /api/v1/titles/kinds`

| | |
|---|---|
| Scope | `read` |
| Area | Titles |
| Effects | reads |
| Destructive | no |
| Success | 200 |

For a client that offers a window to ask for titles: one entry for each kind, movie, series, book and album, in that order. Each says whether search_titles answers for it, whether an add of a title Axis does not have would work now and, if not, why, the details provider it is searched with, and the operation that adds it. Show a kind's tab only when it is searchable. No provider is asked.

## Example

```sh
curl -sS -H "Authorization: Bearer $AXIS_TOKEN" \
  "http://axis.example.com:7802/api/v1/titles/kinds"
```

## Answer

200, The kinds of title, and which can be added now.

- `kinds` (list of objects): Every kind, in the order movie, series, book, album.
  - `kind` (word): The kind of title. One of `movie`, `series`, `book`, `album`; the list may grow.
  - `ready` (boolean): An add of a title of this kind that Axis does not have would work now. A search works whenever the kind's module is on.
  - `reason` (word, or null): Why not, when ready is false: module-off (the kind's module is switched off), requests-off (the Requests module is), needs-placement (no library folder and profile are set for the kind: Media, Requests, Defaults) or needs-provider-key (the details provider it is searched with has no key: Settings, Metadata). One of `module-off`, `requests-off`, `needs-placement`, `needs-provider-key`; the list may grow.
  - `searchable` (boolean): search_titles answers for this kind now: its module is on and a details provider serves it.
  - `provider` (text, or null): The details provider the kind is searched with ("tmdb", "hardcover", "musicbrainz"); null when none can answer.
  - `add` (text): The operation that adds a title of this kind.

```json
{
  "kinds" : [
    {
      "kind" : "movie",
      "ready" : true,
      "reason" : null,
      "searchable" : true,
      "provider" : "tmdb",
      "add" : "add_movie"
    },
    {
      "kind" : "series",
      "ready" : true,
      "reason" : null,
      "searchable" : true,
      "provider" : "tmdb",
      "add" : "add_series"
    },
    {
      "kind" : "book",
      "ready" : false,
      "reason" : "needs-placement",
      "searchable" : true,
      "provider" : "hardcover",
      "add" : "add_book"
    },
    {
      "kind" : "album",
      "ready" : false,
      "reason" : "module-off",
      "searchable" : false,
      "provider" : null,
      "add" : "add_album"
    }
  ]
}
```

## Errors

Every error has the members `error`, `message`, `field`, `wait` and `id` ([conventions](conventions.md)).

| Status | `error` | When |
|---|---|---|
| 400 | `token-in-address` | The request's address holds an API token. That token is revoked. |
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

search_titles, for a kind that is searchable.
