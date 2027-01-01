# Add a movie or a series through the API, for a service that decides requests of its own

## Why

Many installations already run a request service beside their media server, such as Jellyseerr or Overseerr: people sign in with their Jellyfin or Plex account, ask for a movie or for seasons of a series, and the service approves the request by its own rules (auto-approval, quotas, an administrator). Those services hand an approved request to Radarr and Sonarr. Axis replaces Radarr and Sonarr, but its API cannot add a title, so an approved request goes nowhere, and an administrator types it into Axis again.

## What Changes

- **add_movie** (`POST /api/v1/movies`) and **add_series** (`POST /api/v1/series`), in a new area "Movies and series". Each takes the title's TMDb number, which every such service has; add_series also takes the season numbers to monitor, 1 to 100 of them (left out, for a series Axis does not have: every season but the specials).
- **A scope of their own**, `add` ("Read and add titles" on the page API access). A token of that scope may call every GET operation and these two, and nothing else. No other scope has them: a token that exists keeps exactly what it could do.
- The title is looked up with the details provider as the Radarr and Sonarr reading does, and placed as an approval of one of Axis's own requests places it, by one new engine function, `axis_requests_add_decided()`, under the same lock of the title: the library folder and quality profile set for requested titles (the Defaults card of Media, Requests), the film monitored and searched for, the series added with the given seasons monitored and searched for.
- **A series is added whole or not at all.** The row, its seasons switched on and their searches are one transaction. The seasons are checked against the numbering that the series follows in Axis (TMDb's, or TheTVDB's by the setting for new series). A season it lacks refuses the whole call with 400 `invalid`.
- **Repeats are safe.** A title Axis has already is answered 200 with `added` false and keeps its folder, its profile and its monitoring. For a series, a season named for the first time is switched on when it is off. A season that an earlier call named is left as it is, so nothing is searched for twice and what a person switched off stays off. With `seasons` left out, nothing is switched on.
- **A ceiling for 24 hours**, for each token and counted from stored rows: titles added (`api.adds_a_day`, 100) and searches started (`api.searches_a_day`, 400), two settings of a new card "API settings" on the Settings page. 0 allows none. A call over one is answered 429 `daily-limit` with `wait` and `Retry-After`, and adds nothing; where waiting does not help (the setting is 0, or the call alone asks for more), without the two. The searches counted are those of the numbering the series follows in Axis.
- **A title closed to requests** is refused with 409 `closed`, whether Axis has it or not.
- **The Requests module** must be on: the defaults for requested titles are its. Off, both operations answer 409 `module-off`, as they do with the Movies or the TV module off.
- No request row is made: nobody in Axis asked for the title, and the service keeps its own record of who did.
- Without the defaults for requested titles, a title Axis does not have is refused with 409 `needs-placement`, and nothing is added. Without a key for the details provider, the answer is 409 `needs-provider-key`, which a retry does not change; while the provider does not answer, or TheTVDB for a series that follows its numbering, it is 503 `busy` with `Retry-After`.
- A season that a series Axis has does not have yet is looked for once more, in the record that the call read and in TheTVDB's order when the series follows it, before it is refused.
- The record of a token's calls is deleted after 90 days by the clean-up of history too, so that the rows of a revoked or unused token go.
- The API's version becomes 1.2. `docs/api/stability.md` says that the closed list of scopes grew by one word in it.

## Decisions of Axis's owner

Made on 2027-01-01, after an independent review of the first version:

- **The scope** is one of its own, not `act`: every `act` token that exists was made when `act` meant conversions. The list of scopes, which was not to grow in v1, grows by this one.
- **The ceiling** is part of this change, as two settings. The defaults, 100 titles and 400 searches, are proposed by this change for the owner to confirm; the older design (`add-automation-api`) had 25 and 100.
- **A title closed to requests** is refused.
- **200 with `added` false** is the answer for a title Axis has, in place of the 409 `exists` of the older design. `add-automation-api` is changed to say the same.

## What changes for every installation

Nothing until a token of the new scope is made, but that the hourly clean-up of history deletes the record of API calls of more than 90 days ago. The API's description gains two operations, one area and one scope, and the Settings page one card.

## Impact

- Specs: automation-api.
- Code: `src/api/axis-api-ops-titles.inc`, `src/api/axis-api-titles.c`, `src/api/axis-api-limits.c`, `src/api/axis-api.[ch]`, `src/api/axis-api-ops.[ch]`, `src/api/axis-api-tokens.[ch]`, `src/api/axis-api-doc.c`, `src/api/axis-api-private.h`, `src/web/axis-web-api-access.c`, `src/requests/axis-requests.h`, `src/requests/axis-requests-decide.c`, `src/modules/tv/axis-tv.[ch]`, `src/modules/tv/axis-tv-web.c`, `src/jobs/axis-history.[ch]`, `src/axisd/main.c`.
- One migration, `20270101041915_api_add_titles`: the scope, the two counts of `api_token_use` and its index by time, and `series_season.asked_at`.
- Docs: `docs/35-drive-axis-from-an-agent-or-script.md`, `docs/20-let-other-people-ask-for-titles.md`, `docs/api/` (the reference written from the table; `conventions.md` and `stability.md` by hand).
