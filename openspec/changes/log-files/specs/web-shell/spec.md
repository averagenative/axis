## ADDED Requirements

### Requirement: The page Log files
The shell SHALL have a page Log files under System, Health, for administrators only, that shows the log files' folder and the settings in force, or why no file is written, and lists each log file with its size and when it was last written, without reading the disk while the page is drawn. An administrator SHALL be able to download each file as a plain-text attachment. The download's address SHALL name a log file's name only, opened in the folder without following a symbolic link; any other name, a name with a path in it, and a link SHALL get no file. There SHALL be no viewer of the files in the page.

#### Scenario: An administrator downloads a log
- **WHEN** an administrator opens Log files and selects `axis.log`
- **THEN** the file comes as an attachment named `axis.log`, as it is on disk

#### Scenario: A viewer
- **WHEN** an account that is not an administrator asks for the page or a file
- **THEN** it gets 403 and no line of a log

#### Scenario: Another file
- **WHEN** an administrator asks for `..%2Foutside.txt`, `axis.log.0`, a file of another name in the folder, or a rotated name that is a symbolic link
- **THEN** no file's content is sent

## MODIFIED Requirements

### Requirement: System's pages in groups
Under System, the second row SHALL list System's groups in this order: General, Sources, Access and network, Health; and the third row SHALL list the pages of the open group, in the order their modules state within that group. The pages SHALL be in these groups, in this order: General: Settings, Modules, File naming, Plugins, Notices; Sources: Indexers, Download clients, Movie and TV details, YouTube downloader, Migrate; Access and network: Users, Reverse proxies, Request portal, Outbound network; Health: Database, Helper programs, Log files, Setup guide. Every System page SHALL be in exactly one group. The order of the groups SHALL NOT depend on the order numbers of their pages. The System tab and each group SHALL lead to their first page that the viewer may see, and a group with no page that the viewer may see SHALL NOT be shown. A group SHALL always show its third row, even when it has one page. The current group SHALL be marked as the section the page is in, and the current page as the page. The rows SHALL use the markup and marks of Media's rows, and SHALL be labelled for screen readers as "System groups" and "<group> pages". A System page that names no group SHALL make the daemon log a warning at start, and SHALL be shown as a group of its own after the others. No page's address, content or permissions SHALL change.

#### Scenario: The groups and their order
- **WHEN** an administrator opens Indexers with every module enabled
- **THEN** the second row reads General, Sources, Access and network, Health, with Sources marked, and the third row reads Indexers, Download clients, Movie and TV details, YouTube downloader, Migrate, with Indexers marked as the page

#### Scenario: General's pages
- **WHEN** an administrator opens Notices
- **THEN** the second row has General marked, and the third row reads Settings, Modules, File naming, Plugins, Notices, with Notices marked as the page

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
