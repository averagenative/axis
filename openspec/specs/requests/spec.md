# requests Specification

## Purpose
TBD - created by archiving change approved-batch. Update Purpose after archive.
## Requirements
### Requirement: A missing default is named where automatic approval is on
When automatic approval of a kind is on and a default that it needs (the library folder or the quality profile for requested movies, or for requested series) is not set or no longer exists, Axis SHALL say so, naming each missing default and linking to the Defaults card of the Requests page: on the person's row of People who ask, in the New accounts card when a switch for new accounts is on, and on the User accounts page with the number of accounts concerned. An administrator's account and a disabled account SHALL NOT be counted on the User accounts page. Nothing SHALL be said once the defaults that are needed are set.

#### Scenario: A person's movie switch without the movie defaults
- **WHEN** a person's movie requests are approved automatically and no default is set
- **THEN** that person's row says "Automatic approval is on for this person, but the library folder for requested movies and the quality profile for requested movies are missing, so their movie requests wait for you." with the link Set the defaults

#### Scenario: The User accounts page names what is missing
- **WHEN** one person's series requests are approved automatically and only the series' quality profile is missing
- **THEN** the User accounts page says "Automatic approval is on for 1 person, but the quality profile for requested series is missing, so their series requests wait for you." with the link Set the defaults

#### Scenario: The defaults are set
- **WHEN** every default is set
- **THEN** none of the three places says anything of it

### Requirement: A card has one mark of where a title is
On a card of Axis's own search results and Discover lists, the request's mark SHALL NOT be shown when the request state is Available or Downloading, because the Movies or TV module's mark on the same card already says where the title is (for example "In library"); the request's other states, the line after a request and the request form SHALL be shown as before. A title's own page SHALL keep both.

#### Scenario: A movie in the library
- **WHEN** a person searches and a result is a movie in the library
- **THEN** its card shows "In library" and no "Available"

#### Scenario: A movie that waits for approval
- **WHEN** a result is a movie whose request waits
- **THEN** its card shows the one mark "Requested"

