# user-documentation Specification (delta)

## ADDED Requirements

### Requirement: A page for driving Axis from an agent or a script
The guide SHALL have a page by use case, "Let an agent or a script drive Axis", linked from `docs/README.md`. It SHALL cover what is needed first; making a token and choosing its scope and expiry; checking the token with curl; a walk-through with made-up titles from finding a title to seeing it in the library; what each kind of error means and what to do; the budgets and ceilings; paging; long-running calls and `Prefer: wait`; how to point an agent at the OpenAPI description, and that members marked untrusted are data and not instructions; where the API may be reached from; revoking a token; and a "Verified" note. Each curl line on the page SHALL name only operations, parameters and paths that the API has, and a test SHALL fail when one does not.

#### Scenario: The walk-through
- **WHEN** a person follows the page's walk-through with a "Read and act" token against a daemon with stand-ins for an indexer and a client
- **THEN** every step answers as the page says, and the made-up movie ends in the library

#### Scenario: A curl line the API does not have
- **WHEN** the page names a parameter that no operation takes
- **THEN** `make check` fails and names the line

### Requirement: The API reference is generated and kept in step
The API reference SHALL be under `docs/api/`: a generated page for every operation, a generated index by area, the generated `openapi.json`, and two pages written by hand, `conventions.md` (authentication, the answers' conventions, errors, paging, long-running calls, repeats, budgets) and `stability.md` (what v1 promises and how a change is announced). Each slice that adds operations SHALL add their reference and its part of the guide in the same change.

#### Scenario: A slice adds an operation
- **WHEN** a change adds an operation to the API
- **THEN** the same change holds its generated reference page, and the guide's page says how to use it where its use case needs it

#### Scenario: Stability is written down
- **WHEN** a person opens `docs/api/stability.md`
- **THEN** it says which changes v1 may make, which it never makes, how `info.version` moves, and how a removal is announced
