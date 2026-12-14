## ADDED Requirements

### Requirement: Wanted can be filtered by part of a series' name
TV, Wanted (`GET /series/wanted`) SHALL have, under its tabs, one plain GET form with a text box labelled "Series" (`q`, at most 100 characters), the button "Filter", and while the box holds something the link "Clear", which SHALL go to the same list without the search. The form SHALL keep the tab, the reason and the series the address names, and SHALL start again from the first page. With at least 2 characters, the list SHALL hold only the episodes of the series whose name contains what was typed, case ignored, a `%` or `_` matched as itself; the series SHALL be chosen in the statement that counts the episodes, before the list is cut to its page, so that the tabs' counts, the reasons' counts, the pages and the button "Stop monitoring all N that need attention for this reason" hold only those series' episodes. The tabs, the reasons, the pages, "Show every series" and the redirect after "Stop monitoring" SHALL keep the search. With fewer than 2 characters the list SHALL not be filtered, and the page SHALL say "Type at least 2 characters of the name: until then, every series is listed." A search that finds no episode SHALL say so with the way back. The page SHALL not grow beyond the form: a page of a hundred episodes stays within its budget.

#### Scenario: Part of the name, any case
- **WHEN** a person types `hARBOUR` in the box on Needs attention, where "Harbour Watch" has three episodes that need attention and "The Morning Tide Report" one
- **THEN** only the three episodes of "Harbour Watch" are listed, Needs attention counts 3, and the links of the tabs and the reasons carry `q=hARBOUR`

#### Scenario: Every one of a reason within a search
- **WHEN** an administrator opens Needs attention for the reason "No destination" with the search `tide`, and selects Stop monitoring all 1 that need attention for this reason
- **THEN** only the episode of "The Morning Tide Report" is no longer monitored, and the redirect comes back to the same reason with `q=tide`

#### Scenario: Too short
- **WHEN** a person types one character
- **THEN** every series' episodes are listed and the page says "Type at least 2 characters of the name: until then, every series is listed."
