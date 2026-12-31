# Tasks

## 1. The engine

- [x] 1.1 `axis_requests_add_decided()`: a title decided elsewhere placed as an approval places one, under the placing lock of the title, with the defaults for requested titles; a title Axis has keeps its own; seasons only switched on.

## 2. The operations

- [x] 2.1 `add_movie` and `add_series` in the table (`src/api/axis-api-ops-titles.inc`), in the scope act, with their errors and examples.
- [x] 2.2 The handlers (`src/api/axis-api-titles.c`): the TMDb number looked up with the details provider, seasons checked against the record, the modules' sentences logged and not answered.
- [x] 2.3 The engine gets the requests layer and the metadata layer (`src/axisd/main.c`); the tests name their own provider (`title_provider`).
- [x] 2.4 The API's version 1.2; `docs/api/` written again.
- [x] 2.5 Tests: `tests/test-api-titles.c`.

## 3. The guides

- [x] 3.1 `docs/35-drive-axis-from-an-agent-or-script.md`: hand Axis what a request service approved.
- [x] 3.2 `docs/20-let-other-people-ask-for-titles.md`: a pointer for installations that use such a service.
