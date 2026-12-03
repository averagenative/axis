## ADDED Requirements

### Requirement: A volume's page lists the titles that wait for room on it
A volume's page SHALL list, under "Waiting for room on this disk", the titles of switched-on modules whose grab waits for room on the volume: each linked to its page, with the release that did not fit, its size and since when it waits, the longest wait first, at most 20 and the rest counted. The list SHALL ask no download client anything. A volume with none SHALL show no list.

#### Scenario: Two titles
- **WHEN** Hearth (1995) and Lantern Bay (2019) wait for room on the disk Attic
- **THEN** Attic's page lists both, each linked, with its release, its size and since when

#### Scenario: Nothing waits
- **WHEN** no title waits for room on the disk Cellar
- **THEN** Cellar's page shows no such list
