# Add a movie or a series through the API, for a service that decides requests of its own

## Why

Many installations already run a request service beside their media server, such as Jellyseerr or Overseerr: people sign in with their Jellyfin or Plex account, ask for a movie or for seasons of a series, and the service approves the request by its own rules (auto-approval, quotas, an administrator). Those services hand an approved request to Radarr and Sonarr. Axis replaces Radarr and Sonarr, but its API cannot add a title, so an approved request goes nowhere, and an administrator types it into Axis again.

## What Changes

- **add_movie** (`POST /api/v1/movies`) and **add_series** (`POST /api/v1/series`), in a new area "Movies and series", in the scope act. Each takes the title's TMDb number, which every such service has; add_series also takes the season numbers to monitor (left out: every season but the specials).
- The title is looked up with the details provider as the Radarr and Sonarr reading does, and placed as an approval of one of Axis's own requests places it, by one new engine function, `axis_requests_add_decided()`, under the same lock of the title: the library folder and quality profile set for requested titles (the Defaults card of Media, Requests), the film monitored and searched for, the series added with nothing monitored and then the given seasons switched on and searched for.
- A title Axis has already keeps its folder, its profile and its monitoring; a series' seasons are only ever switched on. Calling either operation twice is safe, and the answer's `added` says whether Axis added the title now.
- No request row is made: nobody in Axis asked for the title, and the service keeps its own record of who did.
- Without the defaults for requested titles, a title Axis does not have is refused with 409 `needs-placement`, and nothing is added. A season the series' record does not have refuses the whole call with 400 `invalid`.
- The API's version becomes 1.2.

## Decisions of Axis's owner

- **The scope**: adding a title and searching for it starts downloads but removes, narrows and replaces nothing, so both operations are in the scope act, not in a scope of their own. To be confirmed by Axis's owner.

## What changes for every installation

Nothing until a token calls the new operations. The API's description gains two operations and one area.

## Impact

- Specs: automation-api.
- Code: `src/api/axis-api-ops-titles.inc`, `src/api/axis-api-titles.c`, `src/api/axis-api-ops.[ch]`, `src/api/axis-api.h`, `src/api/axis-api-private.h`, `src/requests/axis-requests.h`, `src/requests/axis-requests-decide.c`, `src/axisd/main.c`.
- No migration.
- Docs: `docs/35-drive-axis-from-an-agent-or-script.md`, `docs/20-let-other-people-ask-for-titles.md`, `docs/api/` (written from the table).
