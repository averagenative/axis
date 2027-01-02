<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# search_titles

Search for titles of one kind by name, with where each stands in the library.

`GET /api/v1/titles`

| | |
|---|---|
| Scope | `read` |
| Area | Titles |
| Effects | reads; asks the details provider |
| Destructive | no |
| Success | 200 |

Asks the details provider of the kind, as Axis's own search does, and answers with at most 20 titles: each with its stored number, for a movie or a series its TMDb number, its name, year, a short overview, a poster address at the provider's image host and where it stands in the library. A search asked in the last minutes is answered from what Axis keeps, and a provider that does not answer in time leaves what Axis found before, marked stale. A search that asks the provider counts in a budget of a minute, 30 for a token and 60 for all tokens together. A search of books is held to the share of look-ups of the token's maker as well. An album is asked of MusicBrainz after everything else that Axis asks it. Titles marked as adult, or whose mark is not known, are never in an answer.

## Parameters

| Name | In | Type | Required | Description |
|---|---|---|---|---|
| `kind` | query | word | yes | The kind to look for: one a call. One of `movie`, `series`, `book`, `album`. |
| `query` | query | text (1 to 100 characters) | yes | What to look for: a title, or for a book its author too, as on Axis's own search. It goes to the details provider and nowhere else. |
| `year` | query | integer (1800 to 2200) | no | Only titles of that year, as far as the provider knows it. |
| `page` | query | integer (1 to 2) | no | 1 or 2; 1 unless given. |

## Example

```sh
curl -sS -H "Authorization: Bearer $AXIS_TOKEN" \
  "http://axis.example.com:7802/api/v1/titles?kind=movie&query=quiet+orchard"
```

## Answer

200, A page of titles found.

- `titles` (list of objects): At most 20, in the provider's order. Titles marked as adult, or whose mark is not known, are left out.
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
- `page` (integer): The page.
- `more` (boolean): There is another page.
- `stale` (boolean): The provider did not answer in time, or was not asked: the titles are what Axis found before, and may be none. That is no error: call again a few seconds later.

```json
{
  "titles" : [
    {
      "title_id" : 9001,
      "kind" : "movie",
      "provider" : "tmdb",
      "provider_id" : "6001",
      "tmdb_id" : 6001,
      "name" : "The Quiet Orchard",
      "year" : 2031,
      "overview" : "A keeper of an old orchard finds a door in the last tree.",
      "poster" : "https://image.tmdb.org/t/p/w185/quiet.jpg",
      "state" : "absent",
      "authors" : null,
      "artist" : null,
      "page" : null
    }
  ],
  "page" : 1,
  "more" : false,
  "stale" : false
}
```

## Errors

Every error has the members `error`, `message`, `field`, `wait` and `id` ([conventions](conventions.md)).

| Status | `error` | When |
|---|---|---|
| 400 | `invalid` | The query holds nothing to look for. |
| 400 | `invalid` | A value of the wrong type, out of its bounds, missing, or given twice. |
| 400 | `token-in-address` | The request's address holds an API token. That token is revoked. |
| 400 | `unknown-member` | A parameter or member this operation does not define. |
| 401 | `token-expired` | The token's time is over. |
| 401 | `unauthorized` | No token, a token that is not an API token, a revoked one, or one whose maker may not act now. |
| 403 | `browser` | The request carries what a browser sends (Cookie, Origin or Sec-Fetch-Site). |
| 403 | `portal-address` | The request comes from, or for, one of the request portal's addresses. |
| 404 | `not-found` | No such operation, or no such object. |
| 405 | `method` | A method the path does not take. |
| 409 | `module-off` | The module of the kind is switched off. |
| 409 | `needs-provider-key` | No details provider that serves the kind can answer: its key is not set (Settings, Metadata). |
| 429 | `books-limit` | The token's maker has used their share of look-ups of books: wait says for how long. |
| 429 | `throttled` | Too many wrong tokens from this address. |
| 429 | `token-limit` | The token's budget for a minute is spent. |
| 429 | `token-limit` | The token, or all tokens together, made as many title searches that ask the provider as fit in a minute (30 and 60), or the token its calls; the message says which, and wait for how long. |
| 500 | `internal` | A fault of Axis; the log has it. |
| 503 | `busy` | The daemon does not hold its database, or the API's queue is full. |

## Next

get_title for a series' seasons; add_movie, add_series, add_book or add_album to add one.
