# Tasks

## 1. The engine

- [x] 1.1 `axis_requests_add_decided()`: a title decided elsewhere placed as an approval places one, under the placing lock of the title, with the defaults for requested titles; a title Axis has keeps its own; seasons only switched on.
- [x] 1.2 A series and its seasons in one transaction (`AxisTvSpec.take`, `axis_tv_take_seasons()`): the seasons checked against the series' own numbering, switched on once (`series_season.asked_at`) and searched for, or nothing at all.
- [x] 1.3 A title closed to requests refused; the Requests module's switch.

## 2. The operations

- [x] 2.1 `add_movie` and `add_series` in the table (`src/api/axis-api-ops-titles.inc`), with their errors and examples.
- [x] 2.2 The handlers (`src/api/axis-api-titles.c`): the TMDb number looked up with the details provider, the modules' sentences logged and not answered, the title named in the record of the call before the lookup.
- [x] 2.3 The engine gets the requests layer and the metadata layer (`src/axisd/main.c`); the tests name their own provider (`title_provider`).
- [x] 2.4 The API's version 1.2; `docs/api/` written again.
- [x] 2.5 Tests: `tests/test-api-titles.c`.

## 3. The guides

- [x] 3.1 `docs/35-drive-axis-from-an-agent-or-script.md`: hand Axis what a request service approved.
- [x] 3.2 `docs/20-let-other-people-ask-for-titles.md`: a pointer for installations that use such a service.

## 4. After the review

- [x] 4.1 The scope `add`: the migration, the store, the gate, the page API access, `get_token`, the description, `docs/api/conventions.md` and `docs/api/stability.md`.
- [x] 4.2 The ceilings (`src/api/axis-api-limits.c`): counted from `api_token_use`, taken before the engine is called and corrected after it; the settings `api.adds_a_day` and `api.searches_a_day` in the module "API".
- [x] 4.3 `add-automation-api` says the same of these two operations, their scope and the ceilings.
- [x] 4.4 The known limits in `openspec/project.md`.
- [x] 4.6 After the second review: the searches counted in the numbering the series follows; a season new at the provider taken at once; 503 while TheTVDB does not answer; a season of an earlier numbering refused; no `wait` where waiting does not help; the record of a token's calls pruned by the clean-up of history; tests that fail without the ceiling's row lock.
- [ ] 4.5 The owner confirms the two defaults (100 and 400).
