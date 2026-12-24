## ADDED Requirements

### Requirement: An import held for its audio is a notice for its title
An import of a movie or a series that is blocked by the audio check alone SHALL be one notice for its title, at the level "waiting", that names the title and says the reason, and links to the import's page. Up to five such imports SHALL be named one by one; more SHALL be one notice with their number, linking to the Imports page. Such an import SHALL not be counted again in the notice of blocked imports.

#### Scenario: One import
- **WHEN** an import of "Example Movie (2019)" is blocked because its audio is German only, with English wanted
- **THEN** the bell has one notice that names "Example Movie (2019)", says why, and links to the import's page, and the count of blocked imports does not include it
