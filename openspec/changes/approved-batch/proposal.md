# A batch of small changes the owner approved

## Why

The owner approved a list of small changes after 1.0.0. Each is one commit of this change.

1. TV, Wanted has no way to find the episodes of a series by its name. A drop-down of every series was removed before because it made a large library's page too heavy.
2. The daemon writes `access.log` and its other log files (`log-files`), and the request portal writes none: who opened which page of the portal is nowhere once the container's log is rotated.

## What changes

- **1. A series search box on TV, Wanted.** A GET form under the tabs with one text box, **Series**, the button **Filter** and the link **Clear**. From 2 characters, the list holds only the episodes of the series whose name contains what was typed, case ignored. The series are chosen by one statement before the counting statements, which are given those series alone, so the tabs, the reasons, the pages and **Stop monitoring all N that need attention for this reason** respect the search. The tabs, the reasons, the pages and the redirect after a post keep `q`.
- **2. The request portal's own log files.** `axis-portal` gets `log_dir` (`AXIS_PORTAL_LOG_DIR`) and the rotation keys `log_max_size`, `log_keep`, `log_max_total` and `log_access_routine`, read as the daemon's `log.*` keys. With `log_dir` set it opens the daemon's log files code (`core/axis-log-files.c`, already linked into the portal) in that folder, so its `axis.log` has every line of its log, and installs the daemon's access log (`web/axis-access-log.c`, already shared) on its listener, so `access.log` has a line for each request in the daemon's format. The portal notes the client it decided (the trusted proxy's word only) and the account the daemon gave for the session, or the account that logged in. The stylesheet and the probe are routine. Without `log_dir` the portal writes no file, as before. The image makes `/var/log/axis-portal` (user 1000, group 0, mode 0770) for a volume there; the examples have the lines to uncomment; the daemon's Log files page says where the portal's files are.
- No migration.

## What does not change

- The series filter (`series=<id>`) from a series' page, and the button that stops every one of a reason, at most 500.
- The page's budget in `tests/test-web-tv-scale.c`.
- By default the portal writes no file, and each example as published still gives it no volume: the example checks that say so still hold.

## Impact

- Capabilities: `tv`, `deployment`.
- Code: `src/modules/tv/axis-tv-web-view.c`; `clients/portal/axis-portal-config.c` and `.h`, `clients/portal/axis-portal-app.c` and `.h`, `clients/portal/main.c`, `src/web/axis-web-logs-page.c`, `Makefile` (`core/axis-setting-units.c` shared with the portal), `deploy/Containerfile`.
- Tests: `tests/test-web-attention.c`, `tests/test-web-tv-scale.c`, `tests/test-portal.c`, `tests/test-portal-process.c`, `tests/test-log-files.c`.
- Documents: `docs/07-add-a-series.md`, `docs/20-let-other-people-ask-for-titles.md`, `docs/23-troubleshoot-by-symptom.md`, `deploy/README.md`, `deploy/examples/traefik/compose.portal.yaml`, `deploy/examples/kubernetes/portal.yaml`, `deploy/examples/quadlet/axis-portal.container`, `data/axis-portal.conf.example`, `openspec/project.md`.
