# A batch of small changes the owner approved

## Why

The owner approved a list of small changes after 1.0.0. Each is one commit of this change.

1. TV, Wanted has no way to find the episodes of a series by its name. A drop-down of every series was removed before because it made a large library's page too heavy.
2. The daemon writes `access.log` and its other log files (`log-files`), and the request portal writes none: who opened which page of the portal is nowhere once the container's log is rotated.
3. The runtime check blocks many right episode imports: a special, a finale or an extended episode runs longer than the runtime the provider gives, and a file 25 percent longer is held for a person.
4. On Users, the New account form asks for the password twice, but Set password and a requester's change of role take it once: a typing slip sets a password nobody knows.
5. The portal's error page offers only the main page: a requester whose search led to an error must search again.
6. Leftovers in the download folders is reached only from a line on Downloads that shows while something is left, so an administrator who wants to look cannot find it.
7. Automatic approval needs the default folder and profile of its kind; when one is missing, the requests wait, and only the People page's general warning and a notice under Worth a look say so, neither naming what is missing, and the Users page says nothing.
8. A card of Axis's own search results and Discover lists for a movie in the library shows two marks of one meaning, "In library" from the Movies module and "Available" from the Requests module ("Downloading" twice while it downloads). The request portal's cards (Discover, Released, My requests, a title's page) draw one state each and have no such pair.

## What changes

- **1. A series search box on TV, Wanted.** A GET form under the tabs with one text box, **Series**, the button **Filter** and the link **Clear**. From 2 characters, the list holds only the episodes of the series whose name contains what was typed, case ignored. The series are chosen by one statement before the counting statements, which are given those series alone, so the tabs, the reasons, the pages and **Stop monitoring all N that need attention for this reason** respect the search. The tabs, the reasons, the pages and the redirect after a post keep `q`.
- **2. The request portal's own log files.** `axis-portal` gets `log_dir` (`AXIS_PORTAL_LOG_DIR`) and the rotation keys `log_max_size`, `log_keep`, `log_max_total` and `log_access_routine`, read as the daemon's `log.*` keys. With `log_dir` set it opens the daemon's log files code (`core/axis-log-files.c`, already linked into the portal) in that folder, so its `axis.log` has every line of its log, and installs the daemon's access log (`web/axis-access-log.c`, already shared) on its listener, so `access.log` has a line for each request in the daemon's format. The portal notes the client it decided (the trusted proxy's word only) and the account the daemon gave for the session, or the account that logged in. The stylesheet and the probe are routine. Without `log_dir` the portal writes no file, as before. The image makes `/var/log/axis-portal` (user 1000, group 0, mode 0770) for a volume there; the examples have the lines to uncomment; the daemon's Log files page says where the portal's files are.
- **3. The runtime check of an episode's longer file.** `axis_import_runtime_judge()` (`import/axis-import.h`) is the one rule: a movie's file either way, and an episode's shorter file, by `import.runtime_tolerance` and at least 10 minutes, as before; an episode's longer file only when it is also more than 3 times as long. A longer episode file let through gets a note on its line of the import's page (the reason `runtime_long`, not overridable, not a blocker). The decision, Assign by hand's runtime tick and the YouTube pick's warning use it. The setting's help and guides 05, 07 and 17 say the rule.
- **4. Password again on the accounts table.** Set password and a requester's change of role each get a second box, **Password again**, and are refused with "The two passwords do not match." as the New account form is. Both forms keep the class of every form of a table's actions, which wraps its controls on a narrow screen.
- **5. A way back from the portal's error page.** `axis_portal_form_came_from()` reads the Referer once per request: the request's own scheme, its host and port, no credentials, and a path that `axis_portal_form_safe_next()` takes. The message page then has **Back to the page you came from**, escaped, above the link to the main page. No redirect; the strict content security policy and the `same-origin` referrer policy are as they were.
- **6. A fixed place for the leftovers.** The Imports module's navigation gets **Download leftovers** (administrators only) under Activity, after Imports and before Jobs, to `/downloads/leftovers`. The line on Downloads stays.
- **7. A missing default named where automatic approval is on.** The defaults read says which of the four defaults exists. People who ask warns on the row of a person whose switch is on and in the New accounts card; the User accounts page asks the Requests module, off the main loop and only while it is on, and warns with the number of accounts (not an administrator's, not a disabled one). Each warning names the missing defaults and links to Set the defaults (`/requests#defaults`).
- **8. One mark of where a title is.** On a card (search results, Discover), the Requests module's piece leaves out its mark for Available and Downloading, which the Movies or TV module's mark says; it keeps its other states, the line after a request and the form, and shows nothing when nothing is left. A title's page keeps both.
- No migration.

## What does not change

- The series filter (`series=<id>`) from a series' page, and the button that stops every one of a reason, at most 500.
- The page's budget in `tests/test-web-tv-scale.c`.
- By default the portal writes no file, and each example as published still gives it no volume: the example checks that say so still hold.

## Impact

- Capabilities: `tv`, `deployment`, `import`, `web-auth`, `portal`, `web-shell`, `requests`.
- Code: `src/modules/tv/axis-tv-web-view.c`; `clients/portal/axis-portal-config.c` and `.h`, `clients/portal/axis-portal-app.c` and `.h`, `clients/portal/main.c`, `src/web/axis-web-logs-page.c`, `Makefile` (`core/axis-setting-units.c` shared with the portal), `deploy/Containerfile`; `src/import/axis-import.h`, `axis-import-private.h`, `axis-import-decide.c`, `axis-import-assign.c`, `axis-import.c`, `src/modules/tv/axis-tv-youtube.c`; `src/web/axis-web-account.c`; `clients/portal/axis-portal-form.c` and `.h`, `clients/portal/axis-portal-view.c` and `.h`, `clients/portal/axis-portal-app.c`; `src/web/axis-web-imports.c`; `src/requests/axis-requests.h`, `src/requests/axis-requests-read.c`, `src/web/axis-web-requests.c`, `src/web/axis-web-auth-private.h`, `src/web/axis-web-account.c`.
- Tests: `tests/test-web-attention.c`, `tests/test-web-tv-scale.c`, `tests/test-portal.c`, `tests/test-portal-process.c`, `tests/test-log-files.c`, `tests/test-import.c`, `tests/test-tv.c`, `tests/test-web-auth.c`, `tests/test-portal-api.c`, `tests/test-web-imports.c`, `tests/test-web-requests.c`.
- Documents: `docs/07-add-a-series.md`, `docs/20-let-other-people-ask-for-titles.md`, `docs/23-troubleshoot-by-symptom.md`, `deploy/README.md`, `deploy/examples/traefik/compose.portal.yaml`, `deploy/examples/kubernetes/portal.yaml`, `deploy/examples/quadlet/axis-portal.container`, `data/axis-portal.conf.example`, `openspec/project.md`, `docs/05-imports-leftovers-and-cleanup-jobs.md`, `docs/17-download-from-youtube.md`, `docs/12-themes-and-accounts.md`.
