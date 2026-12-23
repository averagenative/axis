<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# resume_conversion_work

Resume conversion work.

`POST /api/v1/conversion-work/resume`

| | |
|---|---|
| Scope | `act` |
| Area | Conversions |
| Effects | changes conversion work |
| Destructive | no |
| Success | 200 |

Conversion work waits after every restart of Axis (unless the setting says otherwise) until a person resumes it, as the button on the page Conversion workers does. This resumes it. When work that replaces originals waits (a replacing conversion, or a replacing run that runs or waits for new files), it needs a token of the scope replace.

## Example

```sh
curl -sS -X POST -H "Authorization: Bearer $AXIS_TOKEN" \
  -H "Content-Type: application/json" \
  --data '{}' \
  "http://axis.example.com:7802/api/v1/conversion-work/resume"
```

## Answer

200, Conversion work goes on.

- `was_held` (boolean): The work was held (after a restart, or paused by hand) until now.

```json
{
  "was_held" : true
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
| 403 | `scope` | The token may read only, or this operation replaces originals and the token may not. |
| 404 | `not-found` | No such operation, or no such object. |
| 405 | `method` | A method the path does not take. |
| 409 | `refused` | The work cannot be resumed now. |
| 413 | `too-large` | The body is over 16 KiB. |
| 415 | `content-type` | The body is not application/json. |
| 429 | `throttled` | Too many wrong tokens from this address. |
| 429 | `token-limit` | The token's budget for a minute is spent. |
| 500 | `internal` | A fault of Axis; the log has it. |
| 503 | `busy` | The daemon does not hold its database, or the API's queue is full. |

## Next

get_conversion_run, to watch a run.
