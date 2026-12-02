# System's pages in groups

## Why

The System tab has grown to fifteen pages in one flat row: Settings, Users, Reverse proxies, Request portal, Modules, Outbound network, Database, Helper programs, Download clients, Indexers, File naming, Migrate, YouTube downloader, Movie and TV details and Setup guide. At desktop widths the row takes two lines; on a phone it is the longest strip to swipe, and the page a person wants is rarely in view. The order followed numbers chosen one page at a time, so related pages (Indexers and Download clients, Users and Reverse proxies) were not next to each other. Two more pages are planned: one for notices sent outside Axis, and one for API tokens.

Media already solves the same problem: its second row lists the media types, and a third row lists the open type's pages.

## What changes

- **Four groups under System, in the way Media has its types.** Under System the second row lists the groups and the third row lists the open group's pages, with the same markup, classes and marks as Media's rows:

  | Group | Pages, in this order |
  | --- | --- |
  | General | Settings, Modules, File naming |
  | Sources | Indexers, Download clients, Movie and TV details, YouTube downloader, Migrate |
  | Access and network | Users, Reverse proxies, Request portal, Outbound network |
  | Health | Database, Helper programs, Setup guide |

  The System tab leads to the first page the viewer can see, as before (Settings). A group leads to its own first such page. The groups keep this order whatever the pages' order numbers are. The current group and the current page are marked (`aria-current`). A group with no page that the viewer can see is not shown. A group always keeps its third row, even with one page. Pages that show only when their module is on keep that rule, and every System page stays for administrators only.
- **Every System page names its group.** A navigation entry of the System tab names one of the four groups, in the field Media's entries use for their media type. At start, the daemon logs a warning for an entry that names none, and shows that entry as a group of its own after the four. A test fails when a page is added to System without a group, or in a group the table above does not list.
- **Text that says where a System page is names the group.** The user guide, the deployment guide, the examples' guides, the example configuration and the sentences inside Axis that send a reader to a System page now give the way through the group: "System, then Sources, then Indexers" in the guide's steps, and "System, Sources, Indexers" in table cells and in Axis.
- Nothing else changes. No URL, no redirect, and no page's content or permissions change.

## Impact

- Capabilities: `web-shell` (System's rows), `daemon-core` (a System entry names its group), `metadata` (where the Movie and TV details page is listed).
- Code: `src/core/axis-module.h` (the group names, `AXIS_NAV_SYSTEM_*`), `src/web/axis-web-page.c` (the rows, the order, the warning), `src/web/axis-web.c`, `src/web/axis-web-private.h`, and the navigation tables of `src/web/axis-web-settings.c`, `axis-web-imports.c`, `axis-web-indexers.c`, `axis-web-downloads.c`, `axis-web-meta.c` (also `axis_web_meta_get_module(NULL)` for the test), `axis-web-youtube.c`, `axis-web-arr.c`, `axis-web-setup.c` and `src/requests/axis-requests.c`. The in-app sentences: `src/indexer/axis-indexer-fanout.c`, `src/modules/tv/axis-tv-web-youtube.c`, `src/web/axis-web-identify.c`, `axis-web-identify-pages.c`, `axis-web-settings.c`, `axis-web-youtube.c` and `src/youtube/axis-youtube.c`. The CSS changes in comments only (`data/web/axis.css`).
- Tests: `tests/test-web.c` (`/web/nav/system/*`, and `/web/nav/tab-order` for a System page that names no tab), `tests/test-web-settings.c` and `tests/test-web-setup.c` (the rows they read on System pages).
- Documentation: `docs/01`, `03` to `06`, `12` to `23`, `docs/CONTRIBUTING-definitions.md`, `docs/REPORTING.md`, `deploy/README.md`, the Kubernetes, Quadlet and Traefik example guides, `deploy/examples/kubernetes/axisd.yaml` and `data/axis.conf.example`. No screenshot of the guide shows the header of a System page, so none is out of date.
- Behavior that differs: on a System page, the second row lists four groups, not fifteen pages, and a third row lists the open group's pages. A System page is one more tap away from another System page in a different group.
- Upgrade: nothing to do. There is no migration and no setting.
