## ADDED Requirements

### Requirement: Download leftovers has a fixed place under Activity
The navigation SHALL list "Download leftovers" under Activity, after Imports and before Jobs, for administrators, linking to the page Leftovers in the download folders (`/downloads/leftovers`), whether or not anything is left; it SHALL be the marked entry while that page is open, and SHALL NOT be shown to an account the page is refused to. The Downloads page SHALL still link to it while something is left.

#### Scenario: An administrator on Imports
- **WHEN** an administrator opens Imports
- **THEN** the Activity row has Download leftovers after Imports and before Jobs

#### Scenario: A viewer
- **WHEN** an account that is not an administrator opens Imports
- **THEN** the navigation has no Download leftovers
