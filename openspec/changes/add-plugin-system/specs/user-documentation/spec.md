## MODIFIED Requirements

### Requirement: The guide is organised by use case
The project SHALL keep a user guide under `docs/`, linked from the root `README.md` and indexed by `docs/README.md`. Each page SHALL be one worked use case, a person's goal and not a feature or a screen, with what is needed first, numbered steps, what the screen shows and what can go wrong. Labels, menu paths, settings and messages SHALL be quoted as the interface renders them. Reference pages (the plugin interface, its events, how it works inside) are listed by the index beside the use cases. The samples of the plugin pages SHALL be taken from the pages and run by a test, and the page of events SHALL be compared with the code by one.

#### Scenario: A page is a use case
- **WHEN** a person opens a page of the guide
- **THEN** it starts from a goal, lists what they need first, gives numbered steps from start to finish, says what the screen shows, and says what can go wrong and what to do

#### Scenario: The index leads to every page
- **WHEN** a person opens `docs/README.md`
- **THEN** every page of the guide is listed by what the person wants to do, and each use case that has no page yet is listed as not written

#### Scenario: Deployment detail is linked
- **WHEN** a page needs container, orchestration or proxy detail
- **THEN** it links to `deploy/` and does not repeat it

#### Scenario: A sample that no longer works
- **WHEN** a script or a C source on a plugin page fails to run or to compile
- **THEN** a test fails
