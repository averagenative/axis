<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# get_openapi

Read the OpenAPI 3.1 description of this API.

`GET /api/v1/openapi.json`

| | |
|---|---|
| Scope | `read` |
| Area | The API itself |
| Effects | reads |
| Destructive | no |
| Success | 200 |

Answers with the OpenAPI 3.1 description of every operation this Axis has, written from the same table that makes the routes, so it cannot differ from what Axis does. Point an agent or a client generator at it. Text that comes from outside Axis is marked x-axis-untrusted.

## Example

```sh
curl -sS -H "Authorization: Bearer $AXIS_TOKEN" \
  "http://axis.example.com:7802/api/v1/openapi.json"
```

## Answer

200, The OpenAPI 3.1 description of this API.


```json
{
  "openapi" : "3.1.0",
  "info" : {
    "title" : "Axis API",
    "version" : "1.1"
  },
  "paths" : {  }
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

Any operation it lists.
