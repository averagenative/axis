# Tasks

## 1. A series search box on TV, Wanted

- [x] 1.1 `?q=` read from the address (at most 100 characters), filtering from 2; one statement for the series whose name contains it (`strpos(lower(title), lower($1))`), given to `axis_tv_store_overview()`.
- [x] 1.2 The form under the tabs (**Series**, **Filter**, **Clear**), keeping the tab, the reason and the series; the tabs, the reasons, the pages and the stop form keep `q`; the redirect after a post keeps it.
- [x] 1.3 Tests: `/web-attention/person/wanted-series-search`; the page's cost with a search in `/web/tv-scale/pages`.
- [x] 1.4 Guide 07.

## 2. The request portal's own log files

- [x] 2.1 The portal's keys `log_dir`, `log_max_size`, `log_keep`, `log_max_total`, `log_access_routine` (`AXIS_PORTAL_LOG_*`), with the daemon's defaults and bounds; `log_dir` an absolute path of plain parts.
- [x] 2.2 `main.c`: the lines of the start kept, the files opened in `log_dir` and installed, flushed at the end; a folder that can't be written said once.
- [x] 2.3 The access log on the portal's listener: the client the portal decided, the account the daemon gave (or the one that logged in); the stylesheet and the probe routine.
- [x] 2.4 The image makes `/var/log/axis-portal`; the three examples have the lines to uncomment; the Log files page says where the portal's files are.
- [x] 2.5 Tests: `/portal/config/log-files`, `/portal/process/log-files`, `/log-files/web/page`.
- [x] 2.6 Deployment guide, guides 20 and 23, the project record's known limits.

## 3. The runtime check of an episode's longer file

- [x] 3.1 `axis_import_runtime_judge()`: fits, off, or an episode's longer file let through (more than the setting, at most 3 times as long); never stricter than the setting.
- [x] 3.2 The decision: the shorter side's words as before, the words for more than 3 times as long, and the note `runtime_long` after "Holds ...: imported.".
- [x] 3.3 Assign by hand's runtime tick and the YouTube pick's warning by the same rule.
- [x] 3.4 The setting's help; guides 05, 07 and 17; the project record.
- [x] 3.5 Tests: `/import/runtime-rule`, `/tv/import/runtime-episode`.

## 4. Password again on the accounts table

- [x] 4.1 Set password and a requester's change of role: a second box, **Password again** (`password_confirm`), labelled for screen readers.
- [x] 4.2 Refused with "The two passwords do not match." after the password rules, as the New account form.
- [x] 4.3 Tests: `/web-auth/admin/manage-accounts` (two that differ, one only), the portal API's requester role refusals; the tests that post these forms send both.
- [x] 4.4 Guides 12 and 20.

## 5. A way back from the portal's error page

- [x] 5.1 `axis_portal_form_came_from()`: the Referer's path and query when it is this portal's own page, by scheme, host and port, without credentials.
- [x] 5.2 The message page's link **Back to the page you came from**, escaped; the visit's way back given to every message page, also one answered after the daemon.
- [x] 5.3 Tests: `/portal/form/came-from` (good, foreign, missing, malformed, credentials, ports, schemes, not a page, too long), `/portal/pages/way-back`.
- [x] 5.4 Guide 20.

## 6. A fixed place for the leftovers

- [x] 6.1 **Download leftovers** in the Imports module's navigation, under Activity after Imports, administrators only.
- [x] 6.2 Tests: `/web/imports/pages` (its place, not for a viewer), `/web/imports/leftovers` (marked while open).
- [x] 6.3 Guide 05's path to the page.

## 7. A missing default named where automatic approval is on

- [x] 7.1 The defaults read says which of the four exists.
- [x] 7.2 The warning on a person's row and in New accounts (People who ask).
- [x] 7.3 The warning on the User accounts page, through a hook the Requests module sets, read on a worker.
- [x] 7.4 Tests: `/web/requests/switches-and-limits`, `/web/requests/new-account-switches`, `/web/requests/users-warning`.
- [x] 7.5 Guides 12 and 20.

## 8. One mark of where a title is

- [x] 8.1 Looked at the portal's cards (Discover, Released, My requests, a title's page): one state each, nothing doubled.
- [x] 8.2 Axis's own cards: the request mark left out for Available and Downloading.
- [x] 8.3 Test: `/web/requests/states-of-a-search` (one mark on each card; "In library", no "Available").
- [x] 8.4 Guide 20.
