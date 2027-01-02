## MODIFIED Requirements

### Requirement: A dashboard worth landing on
The dashboard SHALL show, in this order where each exists: what is coming in (downloads, recent imports, wanted titles), the space on each volume with the collection's size, what is running, and, to administrators, the conversion runs that are not finished and what needs attention; each summary linking to the page behind it and stating when its figures were taken. A section with nothing to show for lack of the feature SHALL be absent. The dashboard SHALL NOT list the daemon's internal modules.

#### Scenario: Space
- **WHEN** the dashboard is opened
- **THEN** each volume is shown with how full it is and its free space, and a volume that is offline or mismatched is called out

#### Scenario: Acquisition not present
- **WHEN** no acquisition module is enabled
- **THEN** the dashboard has no section for what is coming in

#### Scenario: Figures agree
- **WHEN** the dashboard shows a figure
- **THEN** the page it links to shows the same figure

#### Scenario: Nothing needs attention
- **WHEN** nothing is failed, missing, offline or waiting
- **THEN** the attention summary says so and lists nothing

#### Scenario: Something needs attention
- **WHEN** a volume is offline
- **THEN** the dashboard says so and links to it
