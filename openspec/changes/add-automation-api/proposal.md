# Let an agent or a script drive Axis through an API

## Why

The owner asked on 2026-11-28: "I want searches and etc other features to be API callable via token to support direct agent or power user interaction." Two kinds of caller are meant:

- An AI agent that acts for an administrator: a coding agent with an HTTP tool, or an MCP server put in front of Axis later.
- A power user with curl or a script.

Today every feature is a server-rendered page behind a session cookie and a CSRF token. A script has to scrape HTML, and an agent has nothing it can discover. The two APIs that exist do not help: the worker API serves `axis-worker` only, and the portal API serves `axis-portal` only, for requesters.

The API is the first item of release 1.1, not of 1.0. The 1.0 list in `openspec/project.md` does not change.

The owner also asked for API documentation as a deliverable of its own, and for "a swagger-like site". Both are part of this change from its first slice, not an afterthought.

## What Changes

The change is built in five slices. Nothing listens until a person sets a port. No document says that the API may be reached from outside a home network until the fifth slice, an independent security review, has passed.

- **Tokens and the listener (A1).** A new credential class, the API token. An administrator makes one on a new page, "API access", under System: a name, a scope ("Read" or "Read and act"), and an expiry (90 days unless the person picks another, or none). The token is shown once and stored as a SHA-256 hash. It acts as the administrator who made it, and it is revoked when that account is disabled, demoted or deleted. It is accepted only as `Authorization: Bearer`, never in an address: a token found in an address is refused and revoked. The API has a listener of its own, off by default, with a router that holds the API's operations and nothing else. It refuses every request a browser sends (a cookie, an `Origin`, a `Sec-Fetch-Site`), so no CSRF surface appears, and it sends no CORS headers. It refuses the request portal's addresses before it looks at a token. One read operation (`get_token`) lands with the slice, and with it the one table in C from which the routes, the OpenAPI description and the reference pages are all made.
- **Reads (A2).** Look a title up (by text, or by a provider's identifier), the choices of the Add form, the movies and the series with their episodes, a title's releases from its last release search, the downloads, the state of a long-running call, and the system's status. Lists are paged with the cursors the pages already use at scale.
- **Acting calls (A3).** Add a movie or a series with the choices of the Add form, start a search (the automatic one, or a release search that lists and grabs nothing), and grab a listed release that the title's quality profile accepts. A call that takes longer than a few seconds answers with an operation to read later, in one shape for every such call. Every acting call has a natural key, so repeating it is safe. Each token has budgets for a minute and for a day. Every acting call is written to the audit log and to the token's own list of what it did.
- **The reference and the site (A4).** The OpenAPI 3.1 description is served at `/api/v1/openapi.json`. The API reference is generated from the same table: Markdown pages under `docs/api/` in the repository, and readable pages served by Axis under "API access" without script, with a "Try it" form that the server carries out with a token the person pastes and that is never stored or logged.
- **An independent security review (A5).** A gate, in the manner of the portal's P5. Until it passes, the guide and the examples say that the API is for the home network or a VPN only.

Documentation is written and checked in every slice as its operations land:

- **The API reference.** A page for every operation: its method, path, scope, parameters, answers, errors and a curl example with made-up titles. It is generated from the table that registers the routes, so it cannot drift, and a test fails when an operation lacks any part of its documentation.
- **A use-case page in the user guide**, "Let an agent or a script drive Axis": make a token, a walk-through from finding a title to seeing it imported, errors and limits, paging, long-running calls, and how to point an agent at the OpenAPI description.
- **A short page on stability and versioning.**

The first slice of operations for 1.1 (23 operations, 6 of them acting):

| Area | Operations |
|---|---|
| The API itself | `get_token`, `get_status`, `get_operation`, `get_openapi` |
| Titles | `search_titles`, `find_title`, `get_title`, `get_add_options` |
| Movies | `list_movies`, `get_movie`, `list_movie_releases`; acting: `add_movie`, `search_movie`, `grab_movie_release` |
| Series | `list_series`, `get_series`, `list_episodes`, `list_series_releases`; acting: `add_series`, `search_series`, `grab_series_release` |
| Downloads | `list_downloads`, `get_download` |

What stays out of 1.1, and why, is in `design.md` under "What waits". In short: requests and their decisions, monitoring changes, removing a download, Needs attention items, jobs, history, conversions and runs wait for a later slice. Nothing that deletes (a file, a library folder, a download's data), and nothing that changes settings, users, tokens, indexers, download clients, quality profiles, storage or conversions, is in the API in 1.1. No operation takes a path, an address, an indexer or a download client.

What else stays out:

- No MCP server in this change. The design says what makes a thin one easy, and the OpenAPI description is written for it.
- No event stream and no webhooks. A caller reads the state of a title or of an operation.
- No tokens for users who are not administrators, and no token that can make another token.
- No CORS, and no way for a browser page to call the API.

## Capabilities

### New Capabilities

- `automation-api`: the API token, the API's listener and gate, its operations, the shape of its answers, its budgets and audit, its OpenAPI description, the generated reference, the "API access" page and its "Try it" form.

### Modified Capabilities

- `web-auth`: the API token as a fourth credential class; a token is revoked when its maker is disabled, demoted or deleted; the main listener answers API paths as belonging to another listener.
- `attention`: notices for a token that expires soon, a token revoked because it was seen in an address, a token that reached a daily ceiling, and wrong API tokens from one address.
- `deployment`: the API listener is off in every example; the guide says how an agent may reach the API, and from where.
- `user-documentation`: the API reference is generated and complete, and the guide has a page for driving Axis from an agent or a script.

## Impact

- **Database.** One migration with the next free number when A1 is built: `api_token` (the hash, the name, the scopes, the maker's account and name, the times, the revocation and why) and `api_token_use` (one row for each acting call: the token, the operation, the target, the outcome, the time, the client's address). It only adds tables and is safe on a live database.
- **Daemon.** New code in `src/api/` (`axis-api-*.c`: the operation table, the gate, the strict readers, the schema-bound writers, the operations store, the handlers), `src/web/` (the page "API access", the reference pages, "Try it"), and a third listener in `src/axisd/main.c`. Some reads and checks that live in page code today move into engine functions first, so that the page and the API call one function (see `design.md`, "Where it is hard").
- **Tools.** A program that writes the OpenAPI description and the Markdown reference from the table (`make api-docs`), and a test in `make check` that fails when `docs/api/` differs from what it writes. A fuzz target for the API's readers.
- **Settings.** `server.api_listen_port` (`AXIS_API_LISTEN_PORT`, 0: off), `server.api_listen_host`, and the daily ceilings `api.adds_a_day`, `api.searches_a_day`, `api.grabs_a_day`.
- **Review.** The change adds a credential class and a network-facing API, so every slice is reviewed by someone who did not write it, and A5 is a review of the whole.
- **Known limits.** Each slice adds its limits to `openspec/project.md`. The ones known before any code is written are in `design.md`.

## Decisions for the owner

Each answer changes the design. The recommendation is what `design.md` and the specifications assume.

1. **How large is the first slice?** Recommended: the 23 operations above, so that an agent can find a title, add it, search, grab, watch the download and see it imported. The smaller choice is 19 operations, without the release lists and grabs: an agent then adds a title and asks for the automatic search, and Axis's quality profile chooses. Cost of the recommendation: six acting operations instead of four, and about two more days of building and review.
2. **May an acting call grab a release?** Recommended: yes, but only a release that the title's quality profile accepts, which is stricter than the page (a person may grab a rejected release there). The other choices: no grab at all (the automatic search only), or the page's rule. Cost: an agent cannot take a release the profile rejected; a person still can, on the page.
3. **Do tokens expire by default?** Recommended: yes, 90 days preselected on the form, with 30 days, one year and "Never" offered, and a notice under "Needs attention" seven days before the end. Cost: an agent stops working after 90 days unless someone makes a new token.
4. **May the API be reached from outside the home network in 1.1?** Recommended: not until the security review (A5) has passed; after it, the guide offers a VPN first, and a reverse proxy with TLS on a host name of its own, routed to the API's port only, second. Cost: until then, the colleague who is the first outside user reaches the API through a VPN or not at all.
5. **What kind of API site?** Three choices: (a) pages rendered by Axis without script, in its own look, with "Try it" as a form that Axis carries out with a pasted token; (b) the prebuilt Swagger UI, or a lighter viewer, vendored as static files behind a strict content security policy and off by default; (c) both (a) and an OpenAPI file good enough to load into any viewer a person runs, with no CORS. Recommended: (c), without CORS. Cost: (a) is about a week of C for the pages and the form, and its own review; with no CORS, another viewer can read the file but cannot call Axis from a browser. (b) is rejected in `design.md`: it breaks the project's rule that no script but htmx is served, and its "Try it out" would need the API to accept what a browser sends.
