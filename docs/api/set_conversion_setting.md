<!-- Written by `make api-docs` from src/api/axis-api-ops.c. Do not edit. -->

# set_conversion_setting

Change a conversion setting.

`POST /api/v1/conversion-settings`

| | |
|---|---|
| Scope | `act` |
| Area | Conversions |
| Effects | changes settings |
| Destructive | no |
| Success | 200 |

Sets one of the conversion settings that tune the work (those listed with settable true: the software encoder's preset, the encoders' order, the threads of this server's worker and of the checks, and how long trial files are kept), checked by the setting's own rules as on the Settings page. Every other setting, such as those that guard originals, hold work for a person or name a program, is changed on the Settings page only.

## Parameters

| Name | In | Type | Required | Description |
|---|---|---|---|---|
| `key` | body | text (1 to 64 characters) | yes | A conversion setting's key (convert.*), as list_conversion_settings gives it. Any other key is refused. |
| `value` | body | text (0 to 500 characters) | yes | The new value, written as the Settings page takes it (true or false, a number, one of the choices). It is checked by the setting's own rules. |

## Example

```sh
curl -sS -X POST -H "Authorization: Bearer $AXIS_TOKEN" \
  -H "Content-Type: application/json" \
  --data '{"key": "convert.software_preset", "value": "slow"}' \
  "http://axis.example.com:7802/api/v1/conversion-settings"
```

## Answer

200, One conversion setting.

- `setting` (object): The setting as it is now.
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
  "setting" : {
    "key" : "convert.software_preset",
    "label" : "Software encoders' preset",
    "help" : null,
    "type" : "choice",
    "value" : "slow",
    "default" : "medium",
    "set" : true,
    "settable" : true,
    "choices" : [
      "fast",
      "medium",
      "slow"
    ]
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
| 403 | `page-only` | The setting guards originals, holds work for a person or names a program: the Settings page only. |
| 403 | `portal-address` | The request comes from, or for, one of the request portal's addresses. |
| 403 | `scope` | The token may read only, or this operation replaces originals and the token may not. |
| 404 | `not-found` | No such operation, or no such object. |
| 404 | `not-found` | No conversion setting of that key. |
| 405 | `method` | A method the path does not take. |
| 413 | `too-large` | The body is over 16 KiB. |
| 415 | `content-type` | The body is not application/json. |
| 429 | `throttled` | Too many wrong tokens from this address. |
| 429 | `token-limit` | The token's budget for a minute is spent. |
| 500 | `internal` | A fault of Axis; the log has it. |
| 503 | `busy` | The daemon does not hold its database, or the API's queue is full. |

## Next

list_conversion_settings.
