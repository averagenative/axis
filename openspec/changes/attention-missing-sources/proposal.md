# Needs attention: the ten missing sources of notices

## Why

The page "Needs attention" gathers what waits for a person, so that nobody has to look on every page. Ten states that wait for a person were still told only on their own pages, or not at all: an indexer without its key or whose capabilities could not be read, a details provider's key missing while titles need it, a release chosen by hand that failed, YouTube switched on and unable to run, conversion work held after a restart, a conversion profile version that waits to be proved, a rejected trial, the outbound interface down, a reverse proxy that should be trusted, and a library scan that ended incomplete after one had ended complete. Each of them stops something until a person acts, and each was found only by opening the right page.

This is item 13 of the 1.0 list in `openspec/project.md`.

## What changes

Ten sources of notices, each worked out from state Axis already keeps, each ended by its cause and never by a dismissal, each linking to the page where it is dealt with:

- **Indexers** (`indexer.no_key`, `indexer.caps`). A Newznab, Torznab or Prowlarr indexer that is switched on, has no key and whose last contact did not work: at once, "Worth a look" while another indexer works, "Not working" when none does; its refusal is no longer the indexer's own notice. A Newznab or Torznab indexer whose capabilities Axis read and could not make out, so that it is searched by words only: at once, "Worth a look".
- **A details provider's key** (`meta.no_key`). TMDb's key missing while a movie, a series, a linked library folder or a request refers to one of its titles: "Not working". TheTVDB's key missing while a series follows its numbering: "Worth a look". Before any title needs the key, the dashboard's "Still needed" card says so, as before.
- **A release chosen by hand that failed** (`movies.hand_failed`, `tv.hand_failed`). A grab made with Grab this one whose download failed, stalled, vanished or was not taken: no search follows it, so it is "Waiting for you" at once, while it is the latest word for its movie or episode (no later grab, no later automatic search). One line for each module, with the number of titles.
- **YouTube that cannot run** (`youtube.blocked`). YouTube switched on and held back by the outbound binding, or yt-dlp not where its setting says, or its folders not as Axis keeps them: "Not working". The pause after YouTube refuses the server is still none: it ends by itself.
- **Conversion work held** (`conversion.held`). While convert.wait_after_start holds the work and a job of conversion work or a started conversion run waits for it: "Waiting for you".
- **A profile version waiting to be proved** (`conversion.provable`). The current version of a video profile with enough passed trials on different files and none rejected against it, not proven yet: "Waiting for you", linking to its proving page.
- **A rejected trial** (`conversion.trial_rejected`). The current version of a video profile, not proven, with a trial rejected by a check of the converted file that counts against it: "Waiting for you", until it is set aside or the profile changes.
- **The outbound interface** (`outbound.down`). outbound.bind set and its interface missing, down or without an address for 10 minutes: "Not working". An indexer whose contacts the binding refused meanwhile is its consequence and has no notice of its own.
- **A reverse proxy that should be trusted** (`web.proxy`). No proxy trusted and every forwarded request, at least ten, from one private address: "Worth a look".
- **A library scan that ended incomplete** (`library.incomplete`). A library folder whose last scan ended incomplete after one had ended complete, for reading errors, the folder missing, replaced or empty, a filesystem that stopped answering, or a failure: "Worth a look". Not for a scan cancelled, cut short by a stop or waiting for another scan of its disk.

Every source runs at most one small statement, under the reading's deadline, or none: the outbound interface, the proxy, the hold and the YouTube program and folders are read from memory. No source touches a disk or the network. The grabs by hand that failed are read through two new partial indexes (migration 0089), which hold only those grabs.

## Impact

- Capabilities: `attention` (the ten notices, their levels, waits and ends).
- Code: `src/web/axis-web-indexers.c`, `src/web/axis-web-meta.c`, `src/modules/movies/axis-movies-web.c`, `src/modules/tv/axis-tv-web.c`, `src/acquire/axis-acquire.h`, `src/web/axis-web-youtube.c`, `src/youtube/axis-youtube.c`, `axis-youtube-fetch.c`, `axis-youtube.h`, `axis-youtube-private.h`, `src/web/axis-web-conversions.c`, `src/transcode/axis-conversion.c` and `.h`, `src/web/axis-web-outbound-page.c`, `src/core/axis-outbound.c` and `.h`, `src/web/axis-web-auth-proxies.c`, `axis-web-auth-device.c`, `axis-web-auth-private.h`, `src/web/axis-web-browser-dashboard.c`, `src/web/axis-web-attention.h` (one wait).
- Schema: `data/migrations/0089_hand_grab_failures.sql` (two partial indexes), `data/schema-manifest.txt` generated again.
- Tests: `tests/test-web-attention.c` (`/web-attention/n3/*`), `tests/test-web-youtube.c` (`/web-youtube/cannot-run`), `tests/test-web-conversion-runs.c` (`/web/conversion-runs/attention/*`), `tests/test-web-browser.c` (`/web/browser/last-scan-incomplete`).
- Documentation: `docs/19-see-what-needs-your-attention.md`, `docs/03-connect-indexers-and-download-clients.md`, `openspec/project.md`.
- Behaviour that differs: an indexer without its key whose contacts are refused has the notice about its key instead of "refused its API key"; an indexer refused by the outbound binding while its interface is down has no notice of its own. YouTube's look at yt-dlp's program and folders is made whatever else holds the work back.
- Upgrade: the migration builds two indexes over the grabs' tables; nothing else to do.
