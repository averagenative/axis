<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# add_book

Add a book by its stored title, and search for it.

`POST /api/v1/books`

| | |
|---|---|
| Scope | `add` |
| Area | Titles |
| Effects | adds a book and searches for it |
| Destructive | no |
| Success | 200 |

For a client that offers a window to ask for titles: Axis adds the book that search_titles found as an approval of one of its own requests does, with the library folder and format profile set for requested books, monitored, and queues its search. A book Books has already is left as it is, whether or not a person stopped it, and added is false, so calling it again is safe. A book that looks like the same book as another one is refused and names the other: a person decides that on Axis's pages. It counts one title and one search against the token's ceilings (Settings, API).

## Parameters

| Name | In | Type | Required | Description |
|---|---|---|---|---|
| `title_id` | body | identifier | yes | The stored title, as search_titles or get_title gives it. |
| `for` | body | text (1 to 100 characters) | no | (Since 1.3.) Who the title is added for, such as the chat account of the person the client acts for: at most 100 characters, without control characters or characters that change the direction of text. It is added to the actor ("alice via API (lattice) for @sam:matrix.example.com") in the title's history and in who added it, as its page shows, and goes with the actor to every plugin that takes title.added; for an album it is also kept as who added the album's artist, when that is new, and written to Axis's log. The whole text is at most 200 bytes, and a longer one is cut at the end of for, never in the token's name: for always keeps its first 88 characters when they are ASCII, and at least its first 22 otherwise. It is not an account of Axis's. |

## Example

```sh
curl -sS -X POST -H "Authorization: Bearer $AXIS_TOKEN" \
  -H "Content-Type: application/json" \
  --data '{"title_id": 9003}' \
  "http://axis.example.com:7802/api/v1/books"
```

## Answer

200, A book that Axis now looks after.

- `book` (object): The book.
  - `kind` (word): What was added. One of `book`.
  - `id` (identifier): The book's number in Axis.
  - `title_id` (identifier): The stored title's number.
  - `name` (text, untrusted): Its title, as the provider gives it.
  - `year` (integer, or null): Its year, when one is known.
  - `added` (boolean): Axis added it now. False: Books had it already, and it was left as it is.
  - `page` (text): Its page in Axis.

```json
{
  "book" : {
    "kind" : "book",
    "id" : 31,
    "title_id" : 9003,
    "name" : "Saltmere Tide",
    "year" : 2030,
    "added" : true,
    "page" : "/books/31"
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
| 403 | `scope` | The token's scope is not the one this operation needs. |
| 404 | `not-found` | No such operation, or no such object. |
| 404 | `not-found` | No stored title has that number, or it is marked as adult, or its mark is not known. |
| 405 | `method` | A method the path does not take. |
| 409 | `closed` | An administrator closed the book to requests. |
| 409 | `looks-alike` | It looks like the same book as another that Books has, or that is asked for or closed to requests: id is that one's stored title. Only a person decides that, on Axis's pages. Nothing was added. |
| 409 | `module-off` | The Requests module, or the Books module, is switched off; the message says which. |
| 409 | `needs-placement` | Books does not have it, and no library folder and format profile are set for requested books (Media, Requests, Defaults). |
| 409 | `not-a-book` | The stored title is not a book. |
| 409 | `refused` | The Books module refused to add it; Axis's log says why. |
| 413 | `too-large` | The body is over 16 KiB. |
| 415 | `content-type` | The body is not application/json. |
| 429 | `daily-limit` | The token added as many titles, or started as many searches, as the settings under API allow in 24 hours, as for add_movie. |
| 429 | `throttled` | Too many wrong tokens from this address. |
| 429 | `token-limit` | The token's budget for a minute is spent. |
| 500 | `internal` | A fault of Axis; the log has it. |
| 503 | `busy` | The daemon does not hold its database, or the API's queue is full. |

## Next

Nothing: Axis searches, downloads and imports it by itself.
