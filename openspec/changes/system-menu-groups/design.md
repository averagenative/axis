# Design

## One pattern, Media's

Media already has a second row of sections (Movies, TV, Discover) and a third row of the open section's pages. A navigation entry names its section in `AxisNavEntry.section`. The shell draws the sections as `nav.page-nav.section-nav` and the open section's pages as `nav.page-nav.type-nav`, marks the open section `aria-current="true"` and the open page `aria-current="page"`, and on a phone joins the two rows into one strip with a thin divider. System uses all of it as it is:

- The entries of the System tab name their group in the same field, `section`. The group names are macros in `src/core/axis-module.h` (`AXIS_NAV_SYSTEM_GENERAL`, `AXIS_NAV_SYSTEM_SOURCES`, `AXIS_NAV_SYSTEM_ACCESS`, `AXIS_NAV_SYSTEM_HEALTH`), so that a module and the shell cannot spell a group two ways.
- The table of primary tabs in `src/web/axis-web-page.c` says which tabs have sections (Media and System) and what their second row is called for a screen reader: "Media sections" and "System groups". Media's code path (`build_section_row()`, `build_page_row()`) draws both. The third row is called "<group> pages", as Media's is "<type> pages".
- No CSS rule is added or changed. The rows use the classes Media's rows use, and through them the theme variables (`--text-muted`, `--text`, `--link`, `--border`, `--control-border`, `--surface-alt`), so every theme draws them as it draws Media's. Only comments in `data/web/axis.css` that said "in Media" now say "in Media and System".

## The groups and where each page goes

| Group | What it holds | Pages, in this order | Order numbers |
| --- | --- | --- | --- |
| General | How this Axis behaves | Settings, Modules, File naming | 10, 20, 30 |
| Sources | Where titles, details and files come from | Indexers, Download clients, Movie and TV details, YouTube downloader, Migrate | 10, 20, 30, 40, 50 |
| Access and network | Who and what reaches Axis, and what Axis reaches | Users, Reverse proxies, Request portal, Outbound network | 10, 20, 30, 40 |
| Health | Whether the parts underneath are well | Database, Helper programs, Setup guide | 10, 20, 90 |

The owner chose the groups and the order of the pages. Every route that had an entry in the System tab is in the table, and no System page was left over:

- The modules' entries: Settings, Modules, Outbound network and Helper programs (`axis-web-settings.c`), File naming (`axis-web-imports.c`), Indexers, Download clients, Movie and TV details, YouTube downloader, Migrate, Request portal (`src/requests/axis-requests.c`) and Setup guide.
- The shell's own entries: Users, Reverse proxies and Database.
- Pages below an entry (for example `/indexers/<id>`, `/admin/settings/<module>` and `/migrate/<id>`) belong to that entry, as before, and mark it. File naming (`/imports/naming`) is below Imports in Activity, and its own entry, the longer path, wins, as before.
- **Database schema** (`/admin/schema`) has no entry, on purpose: its notice under Needs attention leads to it (`axis-web-schema.h`). It would belong to Health. It stays out of the rows, and opening it still marks no tab.

## The groups keep their order

Media's types come in the order of their first pages, so a module that gives a page a low number can move a type forward. System's groups are a fixed list instead: the shell sorts System's entries by their group's place in that list, then by order number, then by label (`system_entry_compare()`). A page's order number places it within its group only. The numbers go up in tens, which leaves room for a page between any two.

## A group is never a page

In Media, a type with one page is that page: the type's link is marked as the page, and there is no third row (YouTube, Requests and Duplicates are types of one page, named after the page). A group's name is never a page's name, so a group of one page keeps its third row. The group is marked `aria-current="true"` and the page is marked `aria-current="page"`. With the same rule, the System tab itself is never marked as the page. Only Sources can have a single page, for an administrator who switched off the modules behind its other pages. The other groups always hold two pages or more from the shell and the settings module.

The tab and each group lead to their first page that the viewer can see. A group with no such page is not in the row at all. All of today's System pages are for administrators, so a user who is not an administrator sees no System tab, as before. The rule still matters for a page that a module offers to everyone.

## A System page with no group

A module that adds a System page without a group must not break the header, and must not get through unnoticed:

- At start, `axis_web_new()` calls `axis_web_page_check_nav()`. That function logs a warning for each System entry of a registered module that names none of the four groups ("the System page 'X' (/x) of the module 'm' is in no group of System: it is shown as a group of its own").
- The page is still reachable. Like a Media entry with no type, it is a section of its own, named by its label, and it sorts after the four groups.
- The test framework makes a warning fatal. So the web tests of the module that brings the page fail at their fixture's start, and so does any test that registers it.
- `/web/nav/system/every-page` in `tests/test-web.c` registers the navigation tables of every module that `src/axisd/main.c` registers, without their routes, jobs or settings. It checks that every System entry names one of the groups, opens each group from its link, and compares the group's pages with the table above, in order, each page in one group only. A page added with a group fails it until the table in the test says so.

The list of modules in that test is written out by hand from `src/axisd/main.c`. A module added to the daemon and not to the list is still caught by the warning in its own tests, but its grouped pages are not compared with the table.

## Room for the planned pages

Two pages are planned, and both fit without moving another page:

- **Notices** (sending notices outside Axis, by webhook, push or e-mail): in General, after File naming, at order 40.
- **API tokens**: in Access and network, between Request portal and Outbound network, at order 35. The change `add-automation-api` calls this page "API access" at `/admin/api`, "under System". When that change is built, its entry names `AXIS_NAV_SYSTEM_ACCESS`, and the owner settles the page's name.

Each page adds one name to its group's line in the table of `/web/nav/system/every-page`, and the user guide's steps say "System, then General, then Notices" and "System, then Access and network, then API tokens".

## Text that says where a page is

A reader who was told "System, then Indexers" now has a group to choose first. So every text that gives the way to a System page names the group. The guide's numbered steps say "Open **System**, then **Sources**, then **Indexers**". Table cells, in-app sentences and comments in the examples say "System, Sources, Indexers". A link that goes straight to a page keeps its words, such as "Open Indexers" in a notice, "Back to Indexers", or a step of the Setup guide: it names the page, not the way to it. `docs/REPORTING.md` named "the System page" as a place that shows the version. No System page shows it, so the sentence now names the footer only.

## Phones, keyboards and screen readers

- On a phone, the strip under the top line reads the groups, a thin divider, then the open group's pages, and opens scrolled to the open page (`scroll-initial-target`), as Media's does. The tabs stay in the bar at the foot of the screen. The header's height does not change, because Media's three rows already use this layout.
- Each row is a `nav` landmark with a label ("Main", "System groups", "Sources pages"). Every link is a plain link in the order the rows are read. Nothing opens or closes, so the header needs no script and no focus handling.

## Review

The change hides or shows links only. Every System route still refuses a user who is not an administrator (`AXIS_WEB_ROUTE_ADMIN`). Nothing in it decides who may open a page, so it had no independent security review.
