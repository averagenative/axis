# automation-api Specification (delta)

## ADDED Requirements

### Requirement: The API listens on a port of its own, off by default
The daemon SHALL answer the API on a listener of its own, only when `server.api_listen_port` (`AXIS_API_LISTEN_PORT`) is set, on `server.api_listen_host` or the main listener's host when that is not set. The port SHALL differ from the main listener's and the portal listener's, and the daemon SHALL refuse to start with a message that names the setting when it does not. The listener SHALL answer the API's operations and nothing else: no page, static file, login form, worker or portal route, probe or metrics. Every other path SHALL be answered 404 in JSON.

#### Scenario: Off by default
- **WHEN** the daemon starts without `server.api_listen_port`
- **THEN** it opens no listener for the API, and the page "API access" says that the API is off and which setting turns it on

#### Scenario: Only the API there
- **WHEN** `/`, `/login`, `/healthz`, `/static/axis.css`, `/api/v1/worker/claim` and `/api/v1/portal/hello` are requested on the API's port with a valid token
- **THEN** each is answered 404 with a JSON error body, and no page is served

#### Scenario: A port of its own
- **WHEN** `server.api_listen_port` is the main listener's port or the portal listener's
- **THEN** the daemon does not start, and its message names `server.api_listen_port` and the port

### Requirement: API tokens are made, shown once and stored as a hash
An administrator SHALL make API tokens on the page "API access" under System, with a name (1 to 32 characters of `a-z`, `0-9` and `-`, starting with a letter, unique among active tokens), a scope ("Read", preselected, or "Read and act"), and an expiry (30 days, 90 days preselected, one year, or "Never"). A token SHALL be `axisapi_` followed by 43 characters of URL-safe base64 from 32 random bytes. It SHALL be shown once, when it is made, and never again; only its SHA-256 SHALL be stored. The page SHALL list each token with its name, its maker, its scope, when it was made, when it ends, when and from what address it was last used, its calls in the last 24 hours and its last 50 acting calls with their outcomes, and for a revoked token when, by whom and why. A token's maker or any administrator SHALL be able to revoke it, and "Revoke all of mine" SHALL revoke every token of the logged-in administrator. A revoked token SHALL match nothing from the moment the revocation is made. At most 16 tokens SHALL be active at once.

#### Scenario: Shown once
- **WHEN** an administrator makes the token `home-agent` and then loads the page again
- **THEN** the token was on the first answer, with a curl line that calls `get_token`, and is on no later answer

#### Scenario: Only the hash is kept
- **WHEN** a token has been made
- **THEN** the database holds its SHA-256 and not the token, and the log holds neither

#### Scenario: Revoked
- **WHEN** an administrator revokes a token and a request presents it at once
- **THEN** the request is refused with 401, and the page shows who revoked it and when

#### Scenario: Ended by its time
- **WHEN** a token whose time has passed is presented
- **THEN** the request is refused with 401 and the error `token-expired`, and the address is not counted for a wrong token

#### Scenario: Sixteen at most
- **WHEN** 16 tokens are active and an administrator makes another
- **THEN** it is refused with a message that says to revoke one first, and no token is made

#### Scenario: A name of the narrow alphabet
- **WHEN** an administrator gives a token the name `Home Agent!`
- **THEN** the form is refused with the rule for names, and no token is made

### Requirement: A token acts as the administrator who made it
A token SHALL act as its maker, with the maker's rights limited by the token's scope, and SHALL be usable only while the maker is an enabled administrator. The engine SHALL be told the actor `<username> via API (<token name>)`, so that a title's history says who acted and through what. Disabling, demoting or deleting the maker's account SHALL revoke the maker's tokens, and enabling the account again SHALL NOT bring them back. A change of the maker's password SHALL NOT end a token, and the account page SHALL say so after a change.

#### Scenario: The history says who
- **WHEN** a token named `home-agent` made by `alice` adds the movie "The Quiet Orchard"
- **THEN** the movie's history says it was added by `alice via API (home-agent)`

#### Scenario: The maker is disabled
- **WHEN** an administrator disables the account `alice`, which made two tokens, and one of them is presented at once
- **THEN** the request is refused with 401, both tokens show as revoked because their maker was disabled, and enabling `alice` again leaves them revoked

#### Scenario: The maker is demoted
- **WHEN** `alice` is made an ordinary user
- **THEN** her tokens are revoked, and the page says why

#### Scenario: A password change
- **WHEN** `alice` changes her password
- **THEN** her tokens keep working, and her account page says that they do and where to revoke them

### Requirement: A token is presented in the Authorization header only
The API SHALL take a token from `Authorization: Bearer <token>` and from nothing else. A request whose address, after percent-decoding, holds `axisapi_` anywhere SHALL be refused with 400 and the error `token-in-address` before any other check of the token, and when the text after the prefix is a valid token, that token SHALL be revoked as seen in an address. The API SHALL never write a request's query string to the log. A request with two `Authorization` headers, a scheme other than `Bearer`, or a token of another class (a worker's, a portal's, the metrics token, a session cookie's value) SHALL be refused with 401.

#### Scenario: A token in the query
- **WHEN** a request is sent to `/api/v1/token?access_token=` followed by a valid token
- **THEN** it is refused with 400 `token-in-address`, the token is revoked, the page says it was seen in an address, and the log holds neither the token nor the query string

#### Scenario: A token of another class
- **WHEN** a worker's token, a portal token, the metrics token or a session cookie's value is presented as a bearer token
- **THEN** each is refused with 401 and counted as a wrong token for the address

#### Scenario: Two headers
- **WHEN** a request carries two `Authorization` headers, one of them a valid token
- **THEN** it is refused with 401

### Requirement: The API takes no request a browser sends
The API SHALL refuse with 403 and the error `browser`, before its token is looked at, every request that carries a `Cookie`, an `Origin` or a `Sec-Fetch-Site` header, a valid session cookie included. No answer SHALL carry an `Access-Control-` header, and `OPTIONS` SHALL be answered 405. A request that carries `Sec-Fetch-Mode` without any of the three SHALL be judged as any other.

#### Scenario: A session cookie grants nothing
- **WHEN** a POST to `add_movie` carries a valid token and an administrator's valid session cookie
- **THEN** it is refused with 403 `browser`, and nothing is added

#### Scenario: A page on another site
- **WHEN** a request with `Origin: https://news.example.com` and `Sec-Fetch-Site: cross-site` reaches the API with a valid token
- **THEN** it is refused with 403 `browser`, and the answer carries no `Access-Control-Allow-Origin`

#### Scenario: A preflight
- **WHEN** an `OPTIONS` request with `Access-Control-Request-Method: POST` reaches the API
- **THEN** it is answered 405, with no `Access-Control-` header

#### Scenario: A script's fetch
- **WHEN** a request with a valid token carries `Sec-Fetch-Mode: cors` and no `Cookie`, `Origin` or `Sec-Fetch-Site`
- **THEN** it is answered as any request with that token

### Requirement: The portal's addresses never reach the API
The API SHALL refuse with 403 and the error `portal-address`, before its token is looked at and with nothing counted, a request from an address in `server.portal_peers`, a request that a trusted proxy forwards for such an address, and a request whose `X-Forwarded-For` names such an address from any sender.

#### Scenario: From the portal's address
- **WHEN** a request with a valid token comes from an address in `server.portal_peers`
- **THEN** it is refused with 403 `portal-address`, the token's "last used" does not move, and no budget is spent

#### Scenario: Forwarded for the portal's address
- **WHEN** a trusted proxy forwards a request with a valid token for an address in `server.portal_peers`
- **THEN** it is refused with 403 `portal-address`

### Requirement: Wrong tokens are throttled by address
Each wrong token SHALL count against the client's address (taken from `X-Forwarded-For` only from a trusted proxy, an IPv6 address by its /64). After 10 wrong tokens an address SHALL wait, from 2 seconds doubling to 15 minutes, and its requests without a valid token SHALL be answered 429 `throttled` with `Retry-After` and SHALL NOT be counted again. A valid token SHALL never be held to its address's count, and other addresses SHALL NOT be affected.

#### Scenario: Throttled
- **WHEN** an address presents 11 wrong tokens in a row
- **THEN** its next request without a valid token is answered 429 `throttled` with `Retry-After`

#### Scenario: A valid token from a throttled address
- **WHEN** a valid token is presented from an address that is throttled
- **THEN** the request is answered as any request with that token

### Requirement: Scopes
Every operation SHALL be in exactly one scope: every `GET` in "read", `add_movie` and `add_series` in "add" (add-title-api), and every other `POST` in "act" or, where a later change says so, in a scope that "act" never implies. A token with the scope "Read" SHALL be refused every `POST` operation with 403 `scope`, and nothing SHALL be done. A token with the scope "Read and act" SHALL be allowed the operations of "read" and "act", and SHALL be refused `add_movie` and `add_series`. The scope of each operation SHALL be stated in its description and in its reference.

#### Scenario: A read token tries to act
- **WHEN** a "Read" token posts to `add_movie`
- **THEN** it is refused with 403 `scope`, nothing is added, and no ceiling is counted

#### Scenario: The scope follows the method
- **WHEN** the operation table is walked
- **THEN** every `GET` operation has the scope "read", `add_movie` and `add_series` have "add", and no `POST` operation has "read"

### Requirement: Strict input, and no input names a path or an address
The API SHALL read the path, the query and a POST's body by each operation's table of parameters. It SHALL refuse with 400 `unknown-member` and the field's name a parameter or member the operation does not define, SHALL refuse a parameter given twice, and SHALL refuse with 400 `invalid` and the field's name a value of the wrong type, out of its bounds, or missing. A POST's body SHALL be one JSON object of at most 16 KiB (413 `too-large` beyond, 415 `content-type` for another type). No operation SHALL take a path, an address, the name or identifier of an indexer or a download client, or a file name; every input SHALL be an identifier Axis gave, a number, a boolean, a word from a fixed list, the title query of `search_titles` (at most 100 characters, no control characters), which goes to the details provider only, or the `for` of an operation that adds a title (at most 100 characters, no control or direction characters), which goes where the actor goes.

#### Scenario: A member that names a path
- **WHEN** a POST to `add_movie` carries a `path` member beside a valid title
- **THEN** it is refused with 400 `unknown-member` naming `path`, and nothing is added

#### Scenario: A parameter given twice
- **WHEN** `list_movies` is called with `limit=10&limit=500`
- **THEN** it is refused with 400 `invalid` naming `limit`

#### Scenario: Out of bounds
- **WHEN** `list_movies` is called with `limit=201`
- **THEN** it is refused with 400 `invalid` naming `limit`

#### Scenario: No input of a forbidden kind
- **WHEN** the operation table is walked
- **THEN** no parameter or member is a path, an address, an indexer, a download client or a file name

### Requirement: The API calls what the pages call
Each operation SHALL call the engine function that the page for the same act or read calls, and SHALL be held to every check that function makes. Where a page makes a read or a check in its own code, that read or check SHALL be in an engine function that the page and the API both call. A refusal by the engine SHALL be answered with the error word that the API's table gives for the engine's code. An operation of a module that is switched off SHALL be answered 409 `module-off`.

#### Scenario: A movie managed already
- **WHEN** `add_movie` is called for a title that Axis manages already
- **THEN** it is answered 200 with the movie and `added` false, nothing is added, and the movie keeps its library folder, its profile and its monitoring

#### Scenario: Storage is read-only
- **WHEN** `storage.read_only` is on and `grab_movie_release` is called
- **THEN** it is refused as the page's grab is, with the error the table gives

#### Scenario: Every engine code has a word
- **WHEN** the codes of each engine error domain the API calls are walked
- **THEN** each has a word in the API's table

#### Scenario: A module switched off
- **WHEN** the TV module is switched off and `list_series` is called
- **THEN** it is answered 409 `module-off`

### Requirement: One shape for answers and errors
Every answer SHALL be one JSON object with `Cache-Control: no-store`, `X-Content-Type-Options: nosniff` and `Content-Security-Policy: default-src 'none'; frame-ancestors 'none'`, and SHALL never set a cookie or redirect. Every member SHALL be present, `null` when it has no value. Identifiers SHALL be JSON integers of at most 2^53 - 1, except an operation's, which SHALL be an opaque string. Times SHALL be RFC 3339 in UTC with whole seconds. An error SHALL be `error` (a word from the API's list), `message`, `field`, `wait` and `id`, with `Retry-After` when `wait` is set, and an `upstream` error SHALL add `upstream_text`. An error's `message` SHALL be Axis's own sentence and SHALL NOT quote input or text from outside Axis. A member of an answer that its schema does not define SHALL never be sent: the writer SHALL answer 500 `internal` instead.

#### Scenario: An error
- **WHEN** `get_movie` is called for a movie that does not exist
- **THEN** the answer is 404 with `error` `not-found`, a `message`, and `field`, `wait` and `id` all `null`

#### Scenario: A time
- **WHEN** an answer holds a time
- **THEN** it is written like `2026-11-28T14:03:07Z`

#### Scenario: A member the schema does not have
- **WHEN** a handler writes a member its answer's schema does not define
- **THEN** the answer is 500 `internal`, the log names the operation and the member, and the member is not sent

### Requirement: Lists are paged by cursors
A list SHALL take `limit` (1 to 200, 50 by default) and `cursor`, and SHALL answer `items`, `next` (the next page's cursor, `null` on the last) and `matching` (how many items the filters match, `null` where the engine does not count them). A cursor SHALL carry the list's filters and order, and a cursor used with other filters, or one that this list did not make, SHALL be refused with 400 `cursor` and never read as the first page.

#### Scenario: Following `next`
- **WHEN** a library holds 120 movies and `list_movies` is followed from the first page with `limit=50`
- **THEN** three pages are answered with 50, 50 and 20 movies, no movie twice, and the last has `next` `null`

#### Scenario: A cursor of other filters
- **WHEN** a cursor from `list_movies?state=wanted` is given to `list_movies?state=in-library`
- **THEN** it is refused with 400 `cursor`

### Requirement: Long-running calls answer with an operation
An acting call SHALL wait for its work up to the seconds that `Prefer: wait=N` asks (0 to 60, 10 when not given). Done in time, it SHALL answer as a quick call, with `Preference-Applied`. Not done, it SHALL answer 202 with an operation (its `id`, `kind`, `state`, `started_at`, `ended_at`, `target`, `result` and `error`), `Location` naming it, and `Retry-After`. `get_operation` SHALL read it: `queued`, `running`, `succeeded` with the answer the call would have given as `result`, or `failed` with the error object as `error`. An operation for a search SHALL be read from the engine's job and SHALL survive a restart. An operation for work that blocks SHALL be kept for an hour after it ends; after a restart it SHALL be answered 404 `operation-unknown` with a message that says to read the title's state. Work that blocks SHALL run on a pool of its own, so that reads are answered while it runs.

#### Scenario: Done within the wait
- **WHEN** `search_movie` with `mode` `releases` is called with `Prefer: wait=30` and the search ends in 5 seconds
- **THEN** the answer is 200 with the releases, and `Preference-Applied: wait=30`

#### Scenario: Not done within the wait
- **WHEN** `grab_movie_release` is called with `Prefer: wait=0`
- **THEN** the answer is 202 with an operation whose state is `queued` or `running`, and `Location` names it

#### Scenario: Read until it ends
- **WHEN** `get_operation` is called for that operation after the grab was sent to the client
- **THEN** the state is `succeeded` and `result` is the grab, as a quick call would have answered

#### Scenario: A restart
- **WHEN** the daemon restarts while a grab's operation is running, and `get_operation` is called for it afterwards
- **THEN** the answer is 404 `operation-unknown`, and `get_movie` says whether the grab was made

#### Scenario: Reads while grabs block
- **WHEN** two grabs are blocked on a slow indexer
- **THEN** `get_movie` is still answered within a second

### Requirement: Acting calls are safe to repeat
Each acting call SHALL have a natural key, and a repeat SHALL NOT act twice. A repeat of a call whose operation runs SHALL be answered with that operation. `add_movie` or `add_series` for a managed title SHALL be answered 200 with the title and `added` false. A repeat of a search within the engine's time for a search again SHALL be answered with the last search's result and `asked` `recent`. A repeat of a grab while the title's grab is open SHALL be answered 409 `in-flight` with its `id`.

#### Scenario: An add sent twice
- **WHEN** `add_movie` is sent twice for "The Quiet Orchard", the second after the first answered
- **THEN** one movie exists, and the second answer is 200 with its `id` and `added` false

#### Scenario: A grab sent while it runs
- **WHEN** `grab_movie_release` is sent again while the first one's operation runs
- **THEN** the answer is that same operation, and one grab is made

### Requirement: A grab takes only a release the profile accepts
`grab_movie_release` and `grab_series_release` SHALL take the identifier of a release that a search of that same title listed, and SHALL grab it only when the title's quality profile accepts it. A release the profile rejects SHALL be refused with 409 `profile-rejected`, a release a fixed safety rule rejects with 409 `refused`, a release on the blocklist with 409 `blocklisted`, and a release of another title or no release with 404, each with nothing sent to an indexer or a client.

#### Scenario: Rejected by the profile
- **WHEN** a release of "The Quiet Orchard" that its profile rejects for its size is grabbed through the API
- **THEN** it is refused with 409 `profile-rejected`, nothing is sent to a client, and the same release can still be grabbed on the page

#### Scenario: A release of another title
- **WHEN** a release listed for "Northern Lantern" is grabbed through `grab_movie_release` of "The Quiet Orchard"
- **THEN** it is refused with 404, and nothing is sent

### Requirement: Budgets and ceilings for each token
Each token SHALL have budgets for a minute, kept in memory: 300 calls of any kind, 60 lists, 30 title searches that ask the provider (60 for all tokens together), and 30 acting calls. Each token SHALL have ceilings for a rolling 24 hours, counted from stored rows so that a restart does not reset them: titles added (`api.adds_a_day`, 100), searches started (`api.searches_a_day`, 400) and grabs (`api.grabs_a_day`, 25). A call refused by a budget SHALL be answered 429 `token-limit`, and by a ceiling 429 `daily-limit`, with `wait`, and SHALL do nothing; a call a later budget refuses SHALL give back what an earlier budget took. `get_token` SHALL say what is left of each and when it fills again.

#### Scenario: A ceiling
- **WHEN** a token has added 100 titles in the last 24 hours and calls `add_movie`
- **THEN** it is refused with 429 `daily-limit` and the seconds until the oldest add drops off, and nothing is added

#### Scenario: A ceiling survives a restart
- **WHEN** the daemon restarts after a token added 100 titles, and the token calls `add_movie`
- **THEN** it is refused with 429 `daily-limit`

#### Scenario: What is left
- **WHEN** a token that added 3 titles today calls `get_token`
- **THEN** the answer says 97 adds are left, with the time the oldest drops off

### Requirement: Every acting call is audited
Before the engine is called, every acting call SHALL write a row with the token, the operation, the target, the client's address and the time, and SHALL complete it with the outcome afterwards; a call whose row cannot be written SHALL be refused with 503 and do nothing. When the call ends, the daemon SHALL write an audit line with the operation, the target, the outcome, the token's identifier and name, the maker and the client's address. Reads SHALL be counted for the token's page and SHALL NOT be written to the audit log. The token SHALL never be written anywhere.

#### Scenario: The line and the row
- **WHEN** a token adds the movie "The Quiet Orchard"
- **THEN** the log has one audit line that names `add_movie`, the movie, the token's name and its maker, and the token's page lists the add

#### Scenario: The row cannot be written
- **WHEN** the database refuses the row of an acting call
- **THEN** the call is answered 503, and nothing is added

### Requirement: Text from outside Axis is marked and kept out of Axis's voice
Every member of an answer that carries text Axis got from outside (a title's names and overview, a release's name, an indexer's name, a download client's words) SHALL be marked `x-axis-untrusted: true` in the description and SHALL say so in its description. Such text SHALL be cleaned as the pages clean it (valid UTF-8, no control or direction characters, a bounded length), and SHALL appear only in members so marked, never in an error's `message`.

#### Scenario: An indexer's words
- **WHEN** a grab fails because the download client answered with an error text
- **THEN** the answer is 502 `upstream`, `message` is Axis's own sentence, and the client's words are in `upstream_text`, cleaned and at most 200 characters

#### Scenario: Every outside member is marked
- **WHEN** the schemas are walked
- **THEN** every member filled from a provider, an indexer or a download client is marked untrusted

### Requirement: What answers never carry
No answer SHALL carry an indexer's key or fetch address, a download client's address or password, a details provider's key, a token or its hash, a session, a password hash, a setting, a disk's absolute path, or the bytes of a file. A file SHALL be named relative to its library folder, with the folder's identifier and name.

#### Scenario: A release's fetch address
- **WHEN** `list_movie_releases` answers for a search whose releases' fetch addresses hold an indexer's key
- **THEN** no member of the answer holds the address or the key

#### Scenario: A file
- **WHEN** `get_movie` answers for a movie with a file
- **THEN** the file is named relative to its library folder, and no member holds the folder's path on the disk

### Requirement: What the API does not do in 1.1
The API SHALL have no operation that removes a title or deletes a file, a library folder, a download, a download's data or a recycled file, and none that changes settings, accounts, tokens, indexers, download clients, quality profiles, storage, conversions, workers or the portal, approves or declines a request, changes monitoring, or grabs by hand or by force.

#### Scenario: The table holds none
- **WHEN** the operation table is walked
- **THEN** it holds exactly the operations of the first slice, and none of the kinds above

### Requirement: The first operations
The API SHALL offer these operations in 1.1: `get_token`, `get_status`, `get_operation`, `get_openapi`, `search_titles`, `find_title`, `get_title`, `get_add_options`, `list_movies`, `get_movie`, `list_movie_releases`, `add_movie`, `search_movie`, `grab_movie_release`, `list_series`, `get_series`, `list_episodes`, `list_series_releases`, `add_series`, `search_series`, `grab_series_release`, `list_downloads` and `get_download`. `add_movie` and `add_series` SHALL take the choices of the Add form, and SHALL take the maker's saved Add choices, then the module's defaults, for a choice that is not given.

#### Scenario: From a title to the library
- **WHEN** a script finds "The Quiet Orchard" with `search_titles`, adds it with `add_movie` and a "Read and add titles" token, and then with a "Read and act" token runs `search_movie` with `mode` `releases`, reads `list_movie_releases`, grabs an accepted release with `grab_movie_release`, and reads `get_movie` while the stand-in client completes the download
- **THEN** `get_movie` reads in turn as downloading, importing and in the library, with the file named relative to its library folder

#### Scenario: The Add form's defaults
- **WHEN** `add_movie` is called with a title only, by a token whose maker saved a profile and a library folder on the Add form
- **THEN** the movie is added with that profile and that folder

### Requirement: The OpenAPI description is made from the table that registers the routes
The daemon SHALL serve an OpenAPI 3.1 description of the API at `/api/v1/openapi.json` to any valid token. The description, the API listener's routes, the strict readers and the answers' writers SHALL all be made from one table in the daemon's code. Each operation SHALL have an `operationId`, a summary, a description, a tag for its area, its parameters and body with their schemas and bounds, every answer with its schema and an example, its errors, and its scope as a role of the bearer security scheme and as `x-axis-scope`.

#### Scenario: Routes and description agree
- **WHEN** the API listener's routes and the description's operations are compared
- **THEN** they are the same set

#### Scenario: Answers match their schemas
- **WHEN** the API's tests run
- **THEN** every answer they receive matches its schema in the description

#### Scenario: Served
- **WHEN** a "Read" token requests `/api/v1/openapi.json`
- **THEN** the answer is the description, and it passes the structural check of OpenAPI 3.1

### Requirement: Every operation has its reference, generated
The reference SHALL be generated from the operation table: a Markdown page under `docs/api/` for every operation, with its method, path, scope, parameters, body, answers with their schemas and examples, errors, a curl example with a made-up title, and what to call next, and an index by area. `docs/api/openapi.json` SHALL be the served description. The build SHALL fail its tests when an operation lacks any of these parts, naming the operation and the part, and when `docs/api/` differs from what the generator writes now.

#### Scenario: An operation without an example
- **WHEN** an operation is added to the table without an example answer
- **THEN** `make check` fails and names the operation and the missing example

#### Scenario: The checked-in reference is old
- **WHEN** an operation's description changes in the table and `docs/api/` is not written again
- **THEN** `make check` fails and says to run `make api-docs`

#### Scenario: The examples run
- **WHEN** each operation's example request is sent to a test daemon
- **THEN** its answer matches its schema and the example's members

### Requirement: The reference pages in Axis need no script
The daemon SHALL serve the reference to administrators on the main listener, under "API access" (`/admin/api/reference`): an index of the operations by area, and a page for each operation whose parts open and close as `<details>` elements, rendered from the operation table with no script, in the pages' own look and themes. The page SHALL offer the description for download with the session.

#### Scenario: No script
- **WHEN** an administrator opens an operation's reference page
- **THEN** the page holds no script but the shell's, and its parameters, body, answers and examples are each in a `<details>` element

#### Scenario: Administrators only
- **WHEN** an ordinary user requests `/admin/api/reference`
- **THEN** the answer is 403

### Requirement: Try it
An operation's reference page SHALL have a "Try it" form with a field for each parameter and member, typed from the table, and a field for a token. The form SHALL post with the session and its CSRF token, and the daemon SHALL run the operation through the same function the API listener's handler uses, with the pasted token's lookup, maker, scope, budgets, ceilings and audit. The page SHALL show the call as a curl line with `$AXIS_TOKEN` in place of the token, the status and the answer as escaped text. A token whose maker is not the logged-in administrator SHALL be refused. An acting operation SHALL need a box ticked. The pasted token SHALL NOT be stored, logged, put in an address, or sent back on the page. "Try it" SHALL answer only while the API listener is on.

#### Scenario: The answer the API would give
- **WHEN** an administrator tries `get_movie` with one of her own tokens
- **THEN** the page shows the answer that the API listener gives for the same call with that token, and the audit line says `via=try-it`

#### Scenario: The token goes nowhere
- **WHEN** an administrator tries an operation with a token
- **THEN** the answer page's token field is empty, and neither the log, the database, the session nor the answer page holds the token

#### Scenario: Another administrator's token
- **WHEN** `alice` pastes a token that `bob` made
- **THEN** "Try it" refuses it, and nothing is run

#### Scenario: An acting operation without the box
- **WHEN** "Try it" for `add_movie` is posted without the box ticked
- **THEN** it is refused, and nothing is added

#### Scenario: Without CSRF
- **WHEN** a "Try it" post arrives without a valid CSRF token
- **THEN** it is refused, and nothing is run

### Requirement: Changes within v1 are additive
Within `/api/v1/`, an operation, a parameter, a member, an error code or a value of a closed list SHALL keep its name, its type and its meaning. New operations, new optional parameters, new members, new error codes and new values of open lists MAY be added. The description's `info.version` SHALL be `1.N` and SHALL move with each additive change. A test SHALL compare the description with the copy kept from the last release and SHALL fail on anything removed or changed.

#### Scenario: A member removed
- **WHEN** a member of `get_movie`'s answer is removed from the table
- **THEN** the baseline test fails and names the member

#### Scenario: A member added
- **WHEN** a member is added to `get_movie`'s answer and `info.version` is moved
- **THEN** the baseline test passes
