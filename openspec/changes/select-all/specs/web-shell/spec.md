## ADDED Requirements

### Requirement: A list of tick boxes can tick every row or none
A list whose rows have tick boxes for one button (Blocked imports on the Imports page, Movies and TV Wanted under Needs attention, All files with the scan state suspected or missing) SHALL read `picks` from its own address: `all` SHALL tick the box of every row of the page that has one, `none` SHALL tick none, and any other value SHALL leave each box as the list ticks it by default (Blocked imports ticked, the others unticked). The heading of the boxes' column SHALL keep its words and SHALL have one box without a name, ticked when every row's box is, named for a screen reader "Select all <rows> on this page", whose htmx attributes ask for the same address with `picks` the other way and swap the list's table, by its id, for the table of the answer, so that the list's filter, tab, reason, search, order and page stay. Above the table the page SHALL have the plain links "Select all" and "Select none" to the same address with `picks=all` and `picks=none`, which SHALL work without any script and on a phone, where a table's headings are not drawn. Nothing SHALL be stored: a post SHALL take the ticked boxes it sends and refuse what it refused before, and no address the list writes, the redirect after a post included, SHALL carry `picks`. The page SHALL hold no script element and no inline handler.

#### Scenario: Every import ticked by default
- **WHEN** an administrator opens Imports with two blocked imports that "Import anyway" can override
- **THEN** both boxes are ticked, the box in the heading Include is ticked, and its htmx asks for `/imports?picks=none`

#### Scenario: None
- **WHEN** the administrator opens `/imports?picks=none`
- **THEN** no row's box is ticked, the heading's box is not ticked, and its htmx asks for `/imports?picks=all`

#### Scenario: A value that is neither
- **WHEN** a person opens `/films/wanted?state=attention&picks=everything`
- **THEN** the list is as it is without `picks`: no box ticked

#### Scenario: The filters are kept
- **WHEN** an administrator opens TV Wanted under Needs attention for one reason of one series, searched for "watch", on its second page, with `picks=all`
- **THEN** every episode of the page that has a box is ticked, and the heading's box asks for the same reason, series, search and page with `picks=none`

#### Scenario: Not a filter of All files
- **WHEN** an administrator opens `/library/files?state=suspected&picks=all`
- **THEN** the list is shown, not refused as a filter it does not know, with every box ticked

#### Scenario: The post after a picks page
- **WHEN** an administrator opened `/imports?picks=none`, ticked one import and selected Import the selected anyway
- **THEN** only that import is queued, and the page comes back at Blocked imports without `picks`, its boxes ticked again
