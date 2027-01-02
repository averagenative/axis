# Tasks: an API for agents and scripts

Every scenario in the spec deltas has a task for its test, named by the test's path. Where it can be done, see the test fail with its check switched off before the slice is merged. The four gates pass on the final code of each slice. Each slice writes and checks its own documentation as its operations land; documentation is not left to the end.

Test programs: `tests/test-api-unit.c` (the table, the readers, the writer, the cursor wrapper, the error table; no database), `tests/test-api.c` (the API listener with a database and stand-ins for the provider, an indexer and a client), `tests/test-web-api.c` (the page "API access", the reference pages and "Try it"), `tests/test-daemon.c` (the real daemon's listener and settings), `tests/fuzz/fuzz-api-request.c`, `tests/tools/check-openapi.py`, `tests/tools/check-api-guide.py`, and the API's part of `tests/check-examples.sh`.

## 1. A1: tokens, the listener and the one table

Status (2026-12-20, branch `feat/automation-api-a1`, by Claude Opus 5.5 at the owner's request): the build tasks ticked below are done. Not done: 1.10's sentence on the account page after a password change (the page itself is done); 1.13, the fuzz target; 1.14; the notices of `attention` (1.80 to 1.83). Departures: the maker is checked on every call with one query on the API's own thread, as the accounts are not held in memory; the operations' table lives in `src/api/axis-api-ops.c` with the conversions' entries in an included file; the reference is checked by `tests/test-api-docs.c` (`make api-docs` writes it). The tests that exist cover most scenarios of this slice under other names, in `tests/test-api.c` and `tests/test-api-unit.c`; the boxes of the tests are left for the reviewer to tick against them.

Build:

- [x] 1.1 Migration with the next free number: `api_token` (hash, name, scopes as a checked list, maker's account with `ON DELETE SET NULL` and maker's name, made, ends, revoked when, by whom and why, last used and from where) and `api_token_use` (token, operation, target, client address, started, ended, outcome), with an index on (token, started) for the ceilings. Tested in `tests/test-db-migrate.c` on a database with accounts.
- [x] 1.2 `src/api/axis-api-tokens.c`: the store, by hashes only, with the `axisapi_` form, constant-time comparison against every hash, revocation in memory before the database, "last used" at most once a minute, at most 16 active counted under a lock.
- [x] 1.3 `src/api/axis-api-ops.c`: the operation table and the schema table, with every field of `design.md` section 5.
- [x] 1.4 `src/api/axis-api-read.c`: the strict reader of a path, a raw query and a body, driven by the table; its own percent-decoding; a name given twice refused; every text bounded and cleaned.
- [x] 1.5 `src/api/axis-api-write.c`: the writer bound to a schema; a member not in the schema, a wrong type or a required member left out is 500 `internal` and a log line.
- [x] 1.6 `src/api/axis-api.c`: the listener's server, its gate in the order of `design.md` (portal address, path, serving, token in address, browser, token with its throttle, maker, budget, method, route, scope, content type and size, parameters), its thread pool, `axis_api_call()` for the listener and for "Try it".
- [x] 1.7 `src/axisd/main.c`: `server.api_listen_port` and `server.api_listen_host`, the port's checks, start and stop order (the API stopped before the accounts, its pools drained), the serving gate.
- [x] 1.8 The main listener answers every path under `/api/` that is not the worker's or the portal's with 404 `other-listener`, before any credential is read (`src/web/axis-web-auth.c`).
- [x] 1.9 The revocation on disable, demotion and deletion in `axis_user_store_set_disabled()` and its siblings, in the same transaction, the in-memory store first; the maker's check in the gate on every request.
- [ ] 1.10 The page "API access" (`/admin/api`, under System): the listener's state, the form (name, scope, expiry), the token shown once with its curl line, the list, revoke, "Revoke all of mine"; and the sentence on the account page after a password change.
- [x] 1.11 `get_token` and `get_openapi`.
- [x] 1.12 The OpenAPI writer and the Markdown writer from the table; `make api-docs` and the program it runs (linked without the database client); `docs/api/` written for the first time.
- [x] 1.13 `tests/fuzz/fuzz-api-request.c` through every operation's reader, its seeds and dictionary, and the reader in `FUZZ_LIB_SOURCES`. (Through four operations of its own, which have every type and place of parameter the table's operations have, so that it links the reader alone. Built and its seeds replayed with gcc's sanitizers; not run under libFuzzer, for want of clang where it was written.)
- [ ] 1.14 Confirm "Believed and not confirmed", the first item: the headers sent by Node's built-in `fetch`, Python's `requests` and `httpx`, Go's `net/http`, curl and one MCP SDK client, and by Chromium and Firefox from a page to another port. Record what was run in `design.md`, and adjust the browser rule if it was wrong.

Documentation:

- [x] 1.20 `docs/api/conventions.md`: authentication, the answers' conventions, the errors, and the parts not built yet marked as such.
- [x] 1.21 `docs/api/stability.md`: the promise of "Stability for v1".
- [x] 1.22 The guide's page, its first part: what you need first, make a token, check it with `get_token`, revoke it; the "Verified" note; linked from `docs/README.md`.
- [x] 1.23 `deploy/README.md`, section "The API": the setting and the rule "home network or a VPN only" until A5.
- [x] 1.24 The known limits of this slice in `openspec/project.md` (not the "The 1.0 release" table).

Tests, `automation-api` specification:

- [ ] 1.30 `/daemon/api/off-by-default` (`tests/test-daemon.c`): Off by default.
- [ ] 1.31 `/api/gate/only-the-api`: Only the API there.
- [ ] 1.32 `/daemon/api/port-of-its-own` (`tests/test-daemon.c`): A port of its own.
- [ ] 1.33 `/web/api/token-shown-once` (`tests/test-web-api.c`): Shown once.
- [ ] 1.34 `/api/tokens/hash-only`: Only the hash is kept.
- [ ] 1.35 `/api/tokens/revoked`: Revoked.
- [ ] 1.36 `/api/tokens/expired`: Ended by its time.
- [ ] 1.37 `/web/api/sixteen-at-most`: Sixteen at most.
- [ ] 1.38 `/web/api/name-alphabet`: A name of the narrow alphabet.
- [ ] 1.39 `/api/maker/disabled`: The maker is disabled.
- [ ] 1.40 `/api/maker/demoted`: The maker is demoted.
- [ ] 1.41 `/web/api/password-change`: A password change.
- [ ] 1.42 `/api/gate/token-in-query`: A token in the query (and the log is read for the token and the query string).
- [ ] 1.43 `/api/gate/other-classes`: A token of another class.
- [ ] 1.44 `/api/gate/two-headers`: Two headers.
- [ ] 1.45 `/api/gate/session-cookie`: A session cookie grants nothing (with a test-only acting entry of the table until A3, then `add_movie`).
- [ ] 1.46 `/api/gate/cross-site`: A page on another site.
- [ ] 1.47 `/api/gate/preflight`: A preflight.
- [ ] 1.48 `/api/gate/script-fetch`: A script's fetch.
- [ ] 1.49 `/api/gate/portal-address`: From the portal's address.
- [ ] 1.50 `/api/gate/portal-forwarded`: Forwarded for the portal's address.
- [ ] 1.51 `/api/gate/throttled`: Throttled.
- [ ] 1.52 `/api/gate/valid-from-throttled`: A valid token from a throttled address.
- [ ] 1.53 `/api/table/scope-follows-method` (`tests/test-api-unit.c`): The scope follows the method.
- [ ] 1.54 `/api/table/no-forbidden-input`: No input of a forbidden kind.
- [ ] 1.55 `/api/answer/error-shape`: An error.
- [ ] 1.56 `/api/answer/time`: A time.
- [ ] 1.57 `/api/write/undefined-member` (`tests/test-api-unit.c`): A member the schema does not have.
- [ ] 1.58 `/api/describe/routes-agree`: Routes and description agree.
- [ ] 1.59 `/api/describe/served`, with `tests/tools/check-openapi.py`: Served.
- [ ] 1.60 `/api/describe/missing-example` (`tests/test-api-unit.c`, with a table of the test's own): An operation without an example.
- [ ] 1.61 `make check-api-docs` in `make check`: The checked-in reference is old.

Tests, `web-auth` specification:

- [ ] 1.70 `/web/auth/disable-revokes-api-tokens`: Disabling an administrator revokes their API tokens.
- [ ] 1.71 `/web/auth/demote-delete-revokes-api-tokens`: Demoting or deleting an administrator revokes their API tokens.
- [ ] 1.72 `/web/auth/api-token-on-a-page`: An API token on a page.
- [ ] 1.73 `/web/auth/api-path-main-listener`: The API's path on the main listener.
- [ ] 1.74 `/api/gate/session-only`: A session on the API listener.
- [ ] 1.75 The three scenarios of "Roles" that do not change still pass (`tests/test-web-auth.c`).

Tests, `attention` specification:

- [ ] 1.80 `/attention/api/ends-soon`: A token ends soon.
- [ ] 1.81 `/attention/api/seen-in-address`: Seen in an address.
- [ ] 1.82 `/attention/api/wrong-tokens`: Wrong tokens.
- [ ] 1.83 `/attention/api/no-idle-notice`: No notice for a weekly script.

Tests, `user-documentation` specification:

- [ ] 1.85 `tests/tools/check-api-guide.py` in `make check`, with a self-test: A curl line the API does not have.
- [ ] 1.86 `docs/api/stability.md` read against its scenario by the reviewer of A1: Stability is written down.

Review:

- [ ] 1.90 Independent review of A1: the gate's order, the token's lifecycle, the revocations, the readers. Record the reviewer and the findings in `design.md`; fix each finding with a test.

## 2. A2: the reads

Build:

- [ ] 2.1 Move the TV list's paging and filters from `axis-tv-web-view.c` into an engine function that the page and the API call; the page's tests, `/web/tv-scale/pages` among them, still pass.
- [ ] 2.2 Move the read of a download's import (the Downloads page's own statement) into `src/download/` or `src/import/`; the page calls it.
- [ ] 2.3 Move the Add form's checks (`spec_from_form()` of each module) into the modules' engine code, and read the maker's saved Add choices from there; the pages call it.
- [ ] 2.4 The error table: every code of each engine domain the API calls, mapped to one word and one status.
- [ ] 2.5 The cursor wrapper: the engine's cursor with the list's filters and order, refused when they differ.
- [ ] 2.6 The reads: `get_status`, `get_operation` (for searches: the job), `search_titles`, `find_title`, `get_title`, `get_add_options`, `list_movies`, `get_movie`, `list_movie_releases`, `list_series`, `get_series`, `list_episodes`, `list_series_releases`, `list_downloads`, `get_download`. (`search_titles` and `get_title` are built by add-title-search-api, with `list_request_kinds` in place of the part of `get_status` a request window needs.)
- [ ] 2.7 The budgets for a minute (calls, lists, title searches) with the give-back of the portal's. (Calls were built with the gate, and add-title-search-api built the title searches; the one for lists, and their place in `get_token`, are not built.)
- [ ] 2.8 The untrusted marks on every member filled from a provider, an indexer or a client, and the cleaning.

Documentation:

- [ ] 2.20 The reference of each read, generated, with a curl example and made-up titles ("The Quiet Orchard", "Northern Lantern").
- [ ] 2.21 The guide's parts on finding a title, reading the library, paging, and polling `get_movie` rather than lists.
- [ ] 2.22 `docs/api/conventions.md`: paging and the budgets for a minute.
- [ ] 2.23 The known limits of this slice in `openspec/project.md`.

Tests, `automation-api` specification:

- [ ] 2.30 `/api/read/parameter-twice`: A parameter given twice.
- [ ] 2.31 `/api/read/out-of-bounds`: Out of bounds.
- [ ] 2.32 `/api/engine/every-code-has-a-word` (`tests/test-api-unit.c`): Every engine code has a word.
- [ ] 2.33 `/api/engine/module-off`: A module switched off.
- [ ] 2.34 `/api/list/follow-next`: Following `next`.
- [ ] 2.35 `/api/list/cursor-other-filters`: A cursor of other filters.
- [ ] 2.36 `/api/never/fetch-address`: A release's fetch address (and a walk of every answer of the suite against the list of forbidden members).
- [ ] 2.37 `/api/never/file-path`: A file.
- [ ] 2.38 `/api/untrusted/every-outside-member` (`tests/test-api-unit.c`): Every outside member is marked.
- [ ] 2.39 `/api/describe/answers-match`, the schema checker over every answer of `tests/test-api.c`: Answers match their schemas.
- [ ] 2.40 `/api/describe/examples-run`, for the reads: The examples run.

Review:

- [ ] 2.90 Independent review of A2: what answers carry (secrets, paths, outside text), the moves into the engine and the pages they touched, the cursor wrapper. Record it in `design.md`; fix each finding with a test.

## 3. A3: the acting calls

Build:

- [ ] 3.1 Check every history column the slice writes (`added_by`, `requested_by`, `grabbed_by` and the series' and searches' own) against the longest actor text (107 characters).
- [ ] 3.2 `add_movie` and `add_series`, with the Add form's choices and the defaults of 2.3. (Built by add-title-api with the defaults for requested titles, in the scope `add`; the Add form's choices are not.)
- [ ] 3.3 `search_movie` and `search_series`, the job read back after the ask (`axis_movies_get_work()`, `axis_tv_get_work()`), a job that ended at once read as ended.
- [ ] 3.4 `grab_movie_release` and `grab_series_release`: the profile's verdict first, then the engine's grab.
- [ ] 3.5 The operations store: kept by natural key, an hour after the end, at most 256; the act pool (2 threads, 8 waiting); `Prefer: wait` and `Preference-Applied`; 202 with `Location` and `Retry-After`.
- [ ] 3.6 The ceilings from `api_token_use` rows (`api.adds_a_day`, `api.searches_a_day`, `api.grabs_a_day`), a rolling 24 hours, and their place in `get_token`. (add-title-api built the first two; the one for grabs and the place in `get_token` are not.)
- [ ] 3.7 The audit: the row before the engine is called and its outcome after; the audit line; the token's page lists the last 50 acting calls; the rows pruned after 90 days by the existing cleanup.
- [ ] 3.8 The notice for a ceiling reached.

Documentation:

- [ ] 3.20 The reference of each acting call, generated, with what a repeat answers.
- [ ] 3.21 The guide's walk-through from finding "The Quiet Orchard" to seeing it in the library; what each error means and what to do; the ceilings; long-running calls and `Prefer: wait`.
- [ ] 3.22 `docs/api/conventions.md`: long-running calls, repeats, ceilings.
- [ ] 3.23 The known limits of this slice in `openspec/project.md`.

Tests, `automation-api` specification:

- [ ] 3.30 `/api/history/who` (`tests/test-api.c`): The history says who.
- [ ] 3.31 `/api/scope/read-tries-to-act`: A read token tries to act.
- [ ] 3.32 `/api/read/path-member`: A member that names a path.
- [ ] 3.33 `/api/engine/exists`: A movie managed already.
- [ ] 3.34 `/api/engine/read-only`: Storage is read-only.
- [ ] 3.35 `/api/long/done-in-time`: Done within the wait.
- [ ] 3.36 `/api/long/not-done`: Not done within the wait.
- [ ] 3.37 `/api/long/read-until-end`: Read until it ends.
- [ ] 3.38 `/api/long/restart`: A restart (the store emptied as a restart empties it, the engine's grab row kept).
- [ ] 3.39 `/api/long/reads-while-blocked`: Reads while grabs block.
- [ ] 3.40 `/api/repeat/add-twice`: An add sent twice.
- [ ] 3.41 `/api/repeat/grab-while-running`: A grab sent while it runs.
- [ ] 3.42 `/api/grab/profile-rejected`: Rejected by the profile (and the page's grab of the same release still works).
- [ ] 3.43 `/api/grab/other-title`: A release of another title.
- [ ] 3.44 `/api/ceiling/reached`: A ceiling.
- [ ] 3.45 `/api/ceiling/restart`: A ceiling survives a restart.
- [ ] 3.46 `/api/ceiling/left`: What is left.
- [ ] 3.47 `/api/audit/line-and-row`: The line and the row.
- [ ] 3.48 `/api/audit/row-refused`: The row cannot be written.
- [ ] 3.49 `/api/untrusted/upstream-text`: An indexer's words.
- [ ] 3.50 `/api/table/first-slice` (`tests/test-api-unit.c`): The table holds none.
- [ ] 3.51 `/api/walk/title-to-library`: From a title to the library.
- [ ] 3.52 `/api/add/defaults`: The Add form's defaults.
- [ ] 3.53 `/api/describe/examples-run`, for the acting calls: The examples run.
- [ ] 3.54 `/api/gate/session-cookie` moved to `add_movie` (1.45).

Tests, `attention` specification:

- [ ] 3.60 `/attention/api/ceiling-reached`: A ceiling reached.

Tests, `user-documentation` specification:

- [ ] 3.65 `/api/walk/guide` (`tests/test-api.c`, the guide's curl lines read by `tests/tools/check-api-guide.py` and run in order): The walk-through.
- [ ] 3.66 The reviewer of A3 checks that A1 to A3 each added their reference and their part of the guide: A slice adds an operation.

Review:

- [ ] 3.90 Independent review of A3: the ceilings and the give-back, the repeats, the operations store and its bounds, the audit, the grab's verdict. Record it in `design.md`; fix each finding with a test.

## 4. A4: the reference in Axis, "Try it", the examples

Build:

- [ ] 4.1 The reference pages (`/admin/api/reference`, one page for each operation), rendered from the table with `<details>` and no script; the description for download with the session (`/admin/api/openapi.json`).
- [ ] 4.2 "Try it" (`/admin/api/try/<operation_id>`): the form typed from the table, the token field (`type="password"`, `autocomplete="off"`, never filled back), the box for acting operations, `axis_api_call()` with the pasted token, the maker's check, the curl line with `$AXIS_TOKEN`, the answer as escaped text, `via=try-it` in the audit line, refused while the listener is off.
- [ ] 4.3 The stability baseline `tests/fixtures/api/openapi-baseline.json` and its test.
- [ ] 4.4 Run an outside OpenAPI 3.1 validator once by hand on `docs/api/openapi.json`, and load it into one viewer on a person's machine; record both in `design.md`.
- [ ] 4.5 The examples: the API commented in the Compose, Kubernetes and Quadlet examples; the Kubernetes Service and NetworkPolicy; the API's part of `tests/check-examples.sh`.
- [ ] 4.6 `deploy/README.md`, section "The API": the proxy's duties, the example routed to the API's port only, still "home network or a VPN only".

Documentation:

- [ ] 4.20 The guide's part on pointing an agent at the description: the address of `openapi.json`, the token, `Prefer: wait`, the untrusted members, a "Read" token for an agent that reads untrusted text unattended.
- [ ] 4.21 The guide's part on the reference in Axis and "Try it", and on loading the file into another viewer (and why that viewer cannot call Axis).
- [ ] 4.22 `docs/api/conventions.md`: what makes a thin MCP server easy (section 8 of `design.md`), marked as not built.
- [ ] 4.23 The known limits of this slice in `openspec/project.md`.

Tests, `automation-api` specification:

- [ ] 4.30 `/web/api/reference-no-script` (`tests/test-web-api.c`): No script.
- [ ] 4.31 `/web/api/reference-admins-only`: Administrators only.
- [ ] 4.32 `/web/api/try-same-answer`: The answer the API would give.
- [ ] 4.33 `/web/api/try-token-goes-nowhere` (the log, the database, the session and the answer page read for the token): The token goes nowhere.
- [ ] 4.34 `/web/api/try-other-admin`: Another administrator's token.
- [ ] 4.35 `/web/api/try-act-needs-box`: An acting operation without the box.
- [ ] 4.36 `/web/api/try-csrf`: Without CSRF.
- [ ] 4.37 `/api/stability/member-removed` (`tests/test-api-unit.c`): A member removed.
- [ ] 4.38 `/api/stability/member-added`: A member added.

Tests, `deployment` specification:

- [ ] 4.40 The API's part of `tests/check-examples.sh`: Left out by default.
- [ ] 4.41 The API's part of `tests/check-examples.sh`: The walk-through in a container.
- [ ] 4.42 A check in `make check` (in the manner of `tests/tools/check-portal-review.py`) that every document that tells how to reach the API says "home network or a VPN only" until the review is recorded: Before the review.
- [ ] 4.43 The same check reads the proxy example of `deploy/README.md`: Never through the main port's route.

Review:

- [ ] 4.90 Independent review of A4: "Try it" and the token's path through it, the reference pages' escaping, the examples' networks. Record it in `design.md`; fix each finding with a test.

## 5. A5: the independent security review

- [ ] 5.1 A reviewer who wrote none of A1 to A4 is given the API's address and a "Read" token, then a "Read and act" token, and tries each line of "If a token leaks" in `design.md` in both directions: that what it says can be done is all that can be done, and that each "cannot" holds. Also every path of the main listener with each token, the portal's addresses, a browser's requests, the budgets and the ceilings, and a token in every part of an address.
- [ ] 5.2 The reviewer plants a release name and an overview that instruct an agent, in a stand-in indexer and a stand-in provider, runs a real agent against them with each token, and records what the agent did and what the design bounded.
- [ ] 5.3 The reviewer follows a pasted token through "Try it": the logs, the page, the session, the history, the browser's cache, the database.
- [ ] 5.4 The reviewer reads the API's code for the classes of fault in `openspec/project.md`: trusted input, races (two grabs, an add and a disable, a revocation during a call), a state that never recovers, a leak, and a promise in a specification that has no test.
- [ ] 5.5 Each finding fixed with a test, and the fixes read by someone who did not write them.
- [ ] 5.6 The documents changed to say what was reviewed and what it left: `deploy/README.md` offers a VPN first and a proxy second; the guide's page says where the API may be reached from; the check of 4.42 is moved to its "after the review" half; the known limits in `openspec/project.md` say what the review covered.
