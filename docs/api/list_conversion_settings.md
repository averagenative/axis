<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# list_conversion_settings

List the conversion settings.

`GET /api/v1/conversion-settings`

| | |
|---|---|
| Scope | `read` |
| Area | Conversions |
| Effects | reads |
| Destructive | no |
| Success | 200 |

Every conversion setting (convert.*) with its value, its default and what it takes, as the Settings page shows them. Secrets are never listed.

## Example

```sh
curl -sS -H "Authorization: Bearer $AXIS_TOKEN" \
  "http://axis.example.com:7802/api/v1/conversion-settings"
```

## Answer

200, The conversion settings (convert.*).

- `items` (list of objects): The conversion settings.
  - `key` (text): The setting's key, such as convert.prove_trials.
  - `label` (text): Its name on the Settings page.
  - `help` (text, or null): What it does.
  - `type` (word): What kind of value it takes. One of `boolean`, `integer`, `decimal`, `text`, `choice`, `list`, `duration`, `byte-size`; the list may grow.
  - `value` (text): The value in effect, written as the Settings page takes it.
  - `default` (text): Its default, written the same way.
  - `set` (boolean): A value is stored; false: the default is in effect.
  - `settable` (boolean): set_conversion_setting may change it; false: the Settings page only.
  - `choices` (list): For a choice, the values it takes; empty otherwise.

```json
{
  "items" : [
    {
      "key" : "convert.prove_trials",
      "label" : "Passed trials needed to prove a conversion profile version",
      "help" : null,
      "type" : "integer",
      "value" : "3",
      "default" : "3",
      "set" : false,
      "settable" : false,
      "choices" : []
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

set_conversion_setting.
