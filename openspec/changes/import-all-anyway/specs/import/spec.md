## ADDED Requirements

### Requirement: Every blocked import that a person checked can be imported anyway at once
The Imports page SHALL offer an administrator one form on the card of blocked imports, with a required tick and a button that names how many imports it takes, when at least one listed import is one whose own page offers "Import anyway", and SHALL offer no form otherwise. Its post SHALL require the session's CSRF token, an administrator and the tick, and SHALL change nothing without them. It SHALL apply to each import the single "import anyway" of that import's page, with its rules and its record of who overrode what, to every import that is blocked when the post is made, that the single action would be offered for, and that the form was offered for; it SHALL leave every other import as it is, among them one that "import anyway" cannot override, one blocked after the page was drawn, and one that the single action refuses. The post SHALL be answered with a redirect to the Imports page, which SHALL say how many imports were queued and how many were left, and why, in brief.

#### Scenario: Eighteen imports stopped by the runtime check
- **WHEN** 18 imports are blocked only by the runtime check, and an administrator ticks the box and selects **Import all 18 anyway**
- **THEN** each is queued again with the runtime check overridden in that administrator's name and recorded as on its own page, and the Imports page says that 18 imports were queued

#### Scenario: One that cannot be overridden
- **WHEN** one of the blocked imports waits on a disk that is away, and the others can be overridden
- **THEN** the button counts the others only, the post leaves that import blocked, and the page says that one was left because "Import anyway" cannot override it

#### Scenario: The list changed after the page was drawn
- **WHEN** another import is blocked, and one of those offered is retried by another person, between the page and the post
- **THEN** the new one is left blocked, the retried one is left as it is, the rest are queued, and the page counts each

#### Scenario: Without the tick
- **WHEN** the form is posted without its tick
- **THEN** the post is refused with 400 and no import changes

#### Scenario: Nothing to override
- **WHEN** no listed import can be imported anyway, or the person is not an administrator
- **THEN** the card has no such form
