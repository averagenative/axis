# Tasks

## 1. The rows

- [x] 1.1 `src/core/axis-module.h`: the names of System's groups (`AXIS_NAV_SYSTEM_GENERAL`, `_SOURCES`, `_ACCESS`, `_HEALTH`), and `AxisNavEntry.section` documented for the System tab.
- [x] 1.2 Each System entry names its group and its order within it: `axis-web-settings.c` (Settings, Modules, Outbound network, Helper programs), `axis-web-imports.c` (File naming), `axis-web-indexers.c`, `axis-web-downloads.c`, `axis-web-meta.c`, `axis-web-youtube.c`, `axis-web-arr.c`, `axis-web-setup.c`, `src/requests/axis-requests.c` (Request portal), and the shell's own (Users, Reverse proxies, Database).
- [x] 1.3 `src/web/axis-web-page.c`: the tabs with sections (Media, System) and their second row's label; System's entries sorted by group, then order, then label; Media's section and page rows drawn for System, with a group that keeps its third row and is never marked as the page, and a System tab that is never marked as the page.
- [x] 1.4 `axis_web_page_check_nav()`, called by `axis_web_new()`: a warning for each System entry of a registered module that names no group of System; the entry shown as a group of its own, after the four.
- [x] 1.5 `data/web/axis.css`: comments only; the rows use Media's classes and theme variables.

## 2. Tests

- [x] 2.1 Scenarios "The groups and their order", "A group leads to its first page", "Orders do not move the groups", "A System page names its group" (daemon-core) and the markup of "On a phone": `/web/nav/system/groups`.
- [x] 2.2 Scenario "A page below a page", and the marks of the tab, the group and the page: `/web/nav/system/current`.
- [x] 2.3 Scenario "Not an administrator": `/web/nav/system/not-admin`.
- [x] 2.4 Scenarios "A group with nothing to show" and "A module switched off": `/web/nav/system/module-off`.
- [x] 2.5 Scenarios "A System page in no group" (web-shell) and "A System page names no group" (daemon-core): `/web/nav/system/loose-page`, whose fixture expects the warning.
- [x] 2.6 Scenario "Every System page in one group", and "The page's name" (metadata): `/web/nav/system/every-page`, over the navigation tables of every module `src/axisd/main.c` registers (`axis_web_meta_get_module(NULL)` gives the meta module's without settings) and the shell's own.
- [x] 2.7 "Default group" (daemon-core): `/web/nav/tab-order`, whose System page that states no tab now names its group of System.
- [x] 2.8 `tests/test-web-settings.c` and `tests/test-web-setup.c`: the System rows they read (General on Settings, Access and network on Outbound network, Health with Setup guide), and the fake modules' System entries name a group.

## 3. Text that says where a page is

- [x] 3.1 The sentences inside Axis that send a reader to a System page name its group: `axis-indexer-fanout.c`, `axis-tv-web-youtube.c`, `axis-web-identify.c`, `axis-web-identify-pages.c`, `axis-web-settings.c`, `axis-web-youtube.c`, `axis-youtube.c`.
- [x] 3.2 The user guide (`docs/01`, `03` to `06`, `12` to `23`, `CONTRIBUTING-definitions.md`, `REPORTING.md`), `deploy/README.md`, the Kubernetes, Quadlet and Traefik guides, `deploy/examples/kubernetes/axisd.yaml` and `data/axis.conf.example`: "System, then <group>, then <page>"; the phone page says what System's strip starts with.
- [x] 3.3 Screenshots: none of the guide's images shows the header of a System page (they show the page below the header, or one card), so none is out of date.

## 4. Not done here

- [ ] 4.1 A look in a browser at 390 and 1280 pixels in every theme. The rows reuse Media's markup and CSS, which were measured; the System rows were checked by the markup tests only.
- [ ] 4.2 The planned pages: Notices in General (order 40) and API tokens in Access and network (order 35), each with one more name in the table of `/web/nav/system/every-page` (design.md, "Room for the planned pages"). `add-automation-api` still says "API access, under System".
