<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# get_token

Read the token this request presents.

`GET /api/v1/token`

| | |
|---|---|
| Scope | `read` |
| Area | The API itself |
| Effects | reads |
| Destructive | no |
| Success | 200 |

Says which token the request presents, what it may do, whom it acts as and when it ends. Call it first to check that a token works. It reads nothing but the token.

## Example

```sh
curl -sS -H "Authorization: Bearer $AXIS_TOKEN" \
  "http://axis.example.com:7802/api/v1/token"
```

## Answer

200, The answer of get_token.

- `token` (object): The token.
  - `id` (identifier): The token's number.
  - `name` (text): The name its maker gave it.
  - `scope` (word): "read": GET operations only. "act": GET and POST operations, except those that replace originals or add titles. "replace": what act may call, and also proving a profile, accepting a folder's verdict and starting a run that replaces originals. "add" (since 1.2): GET operations, add_movie and add_series, and since 1.3 add_book and add_album, and nothing else. One of `read`, `act`, `replace`, `add`.
  - `maker` (text): The administrator the token acts as.
  - `actor` (text): What histories and the audit log say acted: "<maker> via API (<name>)".
  - `created_at` (time): When it was made.
  - `expires_at` (time, or null): When it ends; null when it does not.
  - `calls_a_minute` (integer): How many calls a minute the token may make.

```json
{
  "token" : {
    "id" : 3,
    "name" : "home-agent",
    "scope" : "act",
    "maker" : "alice",
    "actor" : "alice via API (home-agent)",
    "created_at" : "2031-03-01T09:30:00Z",
    "expires_at" : "2031-05-30T09:30:00Z",
    "calls_a_minute" : 300
  }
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

get_openapi, to learn every operation.
