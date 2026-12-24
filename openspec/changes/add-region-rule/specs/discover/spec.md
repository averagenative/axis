## ADDED Requirements

### Requirement: Discover shows the installation's languages first
The setting "Languages Discover shows first" (`discover.languages`, two-letter codes, following the installation's wanted languages while it is not set by hand) SHALL be the default original languages of Discover's lists when it is not empty, and the language box SHALL name it as this installation's choice; when it is empty, the default SHALL be the languages of the viewer's browser as before. "Every language" and each language of the stored list SHALL still be offered. The request portal SHALL keep filtering by its viewer's browser.

#### Scenario: The installation's choice
- **WHEN** the wanted languages are English and a viewer whose browser asks for French opens Discover's popular movies
- **THEN** the list shows the titles whose original language is English, and the box says "English (this Axis's choice)"

#### Scenario: No language wanted
- **WHEN** no language is wanted and `discover.languages` is not set, and a viewer whose browser asks for French opens the list
- **THEN** the list shows the titles in French, as before
