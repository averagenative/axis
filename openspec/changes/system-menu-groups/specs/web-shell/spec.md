## MODIFIED Requirements

### Requirement: Two-level navigation, media first
The navigation SHALL have a row of primary tabs in this order: the dashboard, Media, activity, Library, system; and beneath it a second row listing the pages of the tab the current page belongs to. Inside Media the second row SHALL list the media types that are enabled (Movies, TV, and later others), in the order of their pages, and a third row, in the same thin style, the pages of the open type. Inside System the second row SHALL list System's groups and the third row, in the same style, the pages of the open group (see "System's pages in groups"). A tab with no visible page SHALL NOT be shown, and a tab with a single page SHALL show no second row; a media type with a single page SHALL show no third row. Within a tab pages SHALL be ordered as their modules state. The current tab, the current media type or group and the current page SHALL each be marked. The Media tab SHALL lead to the first enabled type's first page.

#### Scenario: Order of tabs
- **WHEN** a page is rendered with pages in every tab
- **THEN** the tabs appear in the order dashboard, Media, activity, Library, system

#### Scenario: Second row
- **WHEN** a page under Library is open
- **THEN** the second row lists the Library pages, with the open one marked, and Library is marked as the current tab

#### Scenario: Media types and their pages
- **WHEN** a page of TV is open with the movies and TV modules enabled
- **THEN** the second row reads Movies, TV with TV marked, and the third row lists TV's pages with the open one marked

#### Scenario: Empty tab
- **WHEN** no enabled module has a page in a tab
- **THEN** that tab is absent

#### Scenario: Module switched off
- **WHEN** a module is disabled
- **THEN** its pages are absent from the navigation, and its media type from Media's second row

#### Scenario: Only enabled types
- **WHEN** the movies and TV modules are enabled and no other media module is
- **THEN** Media's second row reads Movies, TV and nothing else

## ADDED Requirements

### Requirement: System's pages in groups
Under System, the second row SHALL list System's groups in this order: General, Sources, Access and network, Health; and the third row SHALL list the pages of the open group, in the order their modules state within that group. The pages SHALL be in these groups, in this order: General: Settings, Modules, File naming; Sources: Indexers, Download clients, Movie and TV details, YouTube downloader, Migrate; Access and network: Users, Reverse proxies, Request portal, Outbound network; Health: Database, Helper programs, Setup guide. Every System page SHALL be in exactly one group. The order of the groups SHALL NOT depend on the order numbers of their pages. The System tab and each group SHALL lead to their first page that the viewer may see, and a group with no page that the viewer may see SHALL NOT be shown. A group SHALL always show its third row, even when it has one page. The current group SHALL be marked as the section the page is in, and the current page as the page. The rows SHALL use the markup and marks of Media's rows, and SHALL be labelled for screen readers as "System groups" and "<group> pages". A System page that names no group SHALL make the daemon log a warning at start, and SHALL be shown as a group of its own after the others. No page's address, content or permissions SHALL change.

#### Scenario: The groups and their order
- **WHEN** an administrator opens Indexers with every module enabled
- **THEN** the second row reads General, Sources, Access and network, Health, with Sources marked, and the third row reads Indexers, Download clients, Movie and TV details, YouTube downloader, Migrate, with Indexers marked as the page

#### Scenario: A group leads to its first page
- **WHEN** an administrator selects Access and network
- **THEN** the Users page opens, and the third row reads Users, Reverse proxies, Request portal, Outbound network

#### Scenario: Orders do not move the groups
- **WHEN** a module gives a page in Health a lower order number than every page in General
- **THEN** the groups still read General, Sources, Access and network, Health

#### Scenario: A page below a page
- **WHEN** an administrator opens one indexer's page
- **THEN** Sources and Indexers are both marked as the section the page is in

#### Scenario: Not an administrator
- **WHEN** a user who is not an administrator opens a page with one System page offered to everyone in Health
- **THEN** the second row reads Health only, and the third row reads that page only, marked as the page; no page or group for administrators is shown

#### Scenario: A group with nothing to show
- **WHEN** every page of a group belongs to modules that are switched off
- **THEN** the group is absent from the second row, and comes back when one of those modules is switched on

#### Scenario: A module switched off
- **WHEN** the YouTube module is switched off
- **THEN** Sources reads Indexers, Download clients, Movie and TV details, Migrate

#### Scenario: Every System page in one group
- **WHEN** the daemon's modules and the shell's own pages are registered
- **THEN** each of their System pages is listed in exactly one group, in the groups and order above

#### Scenario: A System page in no group
- **WHEN** a module registers a System page that names no group
- **THEN** the daemon logs a warning naming the page and its module, and the page is shown as a group of its own, after Health

#### Scenario: On a phone
- **WHEN** an administrator opens Indexers at 390 pixels
- **THEN** the strip under the top line reads the groups, a divider, then Sources' pages, and the page does not scroll sideways
