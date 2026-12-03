## ADDED Requirements

### Requirement: Titles that wait for room have a notice for each disk or client
The titles that have waited for room for 30 minutes SHALL be one notice under "Waiting for you" for each place they wait for: a disk, or a download client by its own figure. The notice SHALL say how many titles wait there, the place's free space and the smallest room one of them needs, and SHALL link to the disk's page or the client's page. Titles of a switched-off module SHALL NOT be counted. A disk's notice for being almost full SHALL stay beside it. The notice SHALL end once no title waits for that place.

#### Scenario: Two titles on one disk
- **WHEN** Hearth (1995) has waited 40 minutes for 100 GiB on the disk Attic and Lantern Bay (2019) 35 minutes for 432 GiB, and Attic has 90 GiB free
- **THEN** one notice under "Waiting for you" says 2 titles wait for room on the disk Attic, that it has 90 GiB free and the smallest of them needs 100 GiB, and links to Attic's page

#### Scenario: A short wait
- **WHEN** a title has waited 20 minutes for room
- **THEN** there is no notice for it

#### Scenario: At a client
- **WHEN** a title has waited 40 minutes for room at the download client Harbor, by Harbor's own figure
- **THEN** its notice names Harbor and links to Harbor's page

#### Scenario: A module switched off
- **WHEN** the only title waiting on Attic is a series and the TV module is switched off
- **THEN** there is no notice about Attic's room

#### Scenario: Room again
- **WHEN** Attic has room for every title that waited there and the follow-up has run
- **THEN** the notice is gone at the next reading
