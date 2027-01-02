## ADDED Requirements

### Requirement: Conversion runs on the dashboard
While at least one conversion run is not finished (its list is being made, or it is ready to start, running, paused or waiting), the dashboard SHALL show administrators a card "Conversion runs" with at most three such runs, the running one first, then the paused, then those that wait, then those set up and not started; when there are more, the card SHALL say how many and link to the list of runs. For each run the card SHALL show its name as a link to its page; its state, and for a paused or waiting run why and, where known, since when; the files it looks at, its conversion profile and version, and whether it replaces originals or makes trials; its limits where set; its files settled of its total and how many are done and waiting, and how many were skipped or failed when any was; what it saved so far with the size before and after, and the estimated saving; and the file converted now with its progress, or how many when there are several. The card SHALL offer no action but opening the run. The card and the run's page SHALL make these words by the same functions. Without such a run, and for a user who is not an administrator, there SHALL be no card. The card SHALL cost a fixed number of statements for each run shown, whatever the length of its list.

#### Scenario: No run
- **WHEN** no run exists, or every run is finished, cancelled or failed
- **THEN** the dashboard has no card of conversion runs

#### Scenario: Set up and not started
- **WHEN** a run's list is made and nobody started it
- **THEN** the card shows it as ready to start, with the files it looks at, its profile and version, that trials or replacements are chosen when it is started, and its estimated saving

#### Scenario: Running
- **WHEN** a run that replaces originals has files done, skipped and failed, and one in flight
- **THEN** the card shows each count, the files settled of the total with the percent, the space saved from what size to what size, and the name of the file in flight with its percent

#### Scenario: Paused
- **WHEN** a run is paused
- **THEN** the card says why and since when

#### Scenario: More than three
- **WHEN** five runs are not finished
- **THEN** the card shows three of them, the running one first, and "and 2 more", a link to the list of runs

#### Scenario: Not an administrator
- **WHEN** a user who is not an administrator opens the dashboard while a run runs
- **THEN** the page has no card of conversion runs and names nothing of the run

## MODIFIED Requirements

### Requirement: Conversion run pages
Administrators SHALL have, under Library: the list of runs; planning a run (its scope and profile); a run's page (what it does, where it is and why it is paused or waiting, its progress, what was saved against the estimate, its files in flight linked to their conversions, the volumes whose files wait, its list a page of units at a time, what is not in it by reason, the last files settled and why, the start, pause, resume, cancel, replacing and limits); a unit's page with its files; and the files left out for a reason. Where the run is SHALL refresh by itself while it is listed or runs. A conversion's page SHALL name the run that asked for it. The Dashboard SHALL show the runs that are not finished (Conversion runs on the dashboard), and a paused run as something to look at. The Conversions page SHALL link to the runs that are not finished. Every page SHALL be an administrator's, every action SHALL need the CSRF token and SHALL be decided again on the server, and no JavaScript beyond the vendored htmx SHALL be used.

#### Scenario: Planning a run; the review; starting; where it is
- **WHEN** an administrator plans a run, reviews its list and starts it with trials
- **THEN** the review shows the list ranked, what is left out and why, and no replacing while the revision is locked; the running run shows its file in flight linked to an ordinary conversion page that names the run; a viewer is refused and a form without its token is refused

#### Scenario: Pause, resume, cancel; trials to replacing; the dashboard
- **WHEN** a run is paused
- **THEN** the Dashboard shows it and lists it as something to look at, and once its revision is proven its page offers replacing originals with the single replacement's sentence and box, refusing it without the box

#### Scenario: A series with its episodes
- **WHEN** a run of one series is reviewed
- **THEN** its page shows "0 of 3 episodes done" and the series' page lists S01E01, S01E02 and S01E03 in order
