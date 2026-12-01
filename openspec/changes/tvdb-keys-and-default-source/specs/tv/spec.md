# tv Specification (delta)

## MODIFIED Requirements

### Requirement: A series follows one source of episode numbering
Each managed series SHALL follow one source of numbering at a time: TMDb, or TheTVDB's aired order. Its seasons, episodes, air dates, runtimes, monitoring, wanted state, searches, the numbers sent to indexers, release matching, pack decisions, size checks and imports SHALL use that source alone, and its pages SHALL name it. A series added from its title page, from Discover or by a request SHALL follow the numbering of the requirement "A new series takes the default numbering, or the one chosen for it"; a series SHALL never change its numbering by itself. The source SHALL NOT make a release that states only an absolute number, or numbering across seasons, acceptable for a series that is not marked as anime.

#### Scenario: A release numbered as TheTVDB numbers it
- **WHEN** a series follows TheTVDB's aired order, whose season 2 holds half-hour episodes, and a release named S02E03 of a half-hour's size is found
- **THEN** it is matched to that season 2 episode 3 and judged against its runtime, not refused by size

#### Scenario: A date the other source lacks
- **WHEN** an episode has no air date at TMDb, the series follows TheTVDB's aired order, and TheTVDB gives it a date that has passed
- **THEN** the episode is wanted and searched for automatically

#### Scenario: An absolute number
- **WHEN** a series that is not marked as anime follows TheTVDB and a release states only an absolute episode number
- **THEN** it is rejected with that reason, as before

## ADDED Requirements

### Requirement: A new series takes the default numbering, or the one chosen for it
A setting SHALL say whose seasons and numbering a new series takes: TMDb's, the default, or TheTVDB's aired order. TheTVDB's SHALL be the default in effect only while Axis has a TheTVDB key that TheTVDB has not refused; otherwise a new series SHALL take TMDb's, and the add form SHALL say why. The add form SHALL show the numbering the series will take and, while TheTVDB's key works, SHALL let an administrator choose the other one for that series alone. A series whose files identification has linked on disk SHALL keep the numbering they were read under, whether TheTVDB's is the default or named for it; a request that names TheTVDB's for it SHALL be refused, pointing at the change of numbering. A series added under TheTVDB's aired order SHALL take TheTVDB's episodes from the start, and its history SHALL say so. TheTVDB's whole order, every page of it, SHALL have a wait of its own, longer than a page's wait for one answer. When TheTVDB's order of the series cannot be had at that moment (no key that works, TMDb's record not read in time, no TheTVDB series named by TMDb's record, TheTVDB not answering in time, or no episode listed), the series SHALL NOT be added, the reason SHALL be said (a wait that ended SHALL be said as such, never as a record that names nothing), and the add form's answer SHALL offer to try again and to add it under TMDb's numbering; Axis SHALL NOT take TMDb's numbering in its place by itself. An approved request whose series could not be added so SHALL record the reason, and the Requests page SHALL offer the same two ways out beside it. A series already added SHALL keep its numbering when the setting changes. A series migrated from Sonarr, and an anime series added with no numbering chosen while TMDb's is the default, SHALL follow the numbering their own requirements give.

#### Scenario: TheTVDB by default
- **WHEN** the setting says TheTVDB's aired order, Axis has a TheTVDB key that works, and an administrator adds *Tenkuu Rangers*, which TheTVDB lists
- **THEN** the add form showed "TheTVDB's aired order (the default for new series)" with TMDb's offered for this series, the series follows TheTVDB's aired order with TheTVDB's episodes, and its history says it is numbered as TheTVDB's aired order numbers it

#### Scenario: No key that works
- **WHEN** the setting says TheTVDB's aired order and Axis has no TheTVDB key
- **THEN** the add form says that this series follows TMDb because Axis has no TheTVDB key that TheTVDB accepts, offers no other numbering, and the series is added under TMDb's numbering

#### Scenario: TheTVDB cannot give the order
- **WHEN** a series is to follow TheTVDB's aired order and TheTVDB refuses every request, or lists no episode of it, or TMDb names no TheTVDB series for it
- **THEN** the series is not added, the page says "Not added" with the reason and offers "Try again" and "Add it with TMDb's numbering", and using the second adds it under TMDb's numbering

#### Scenario: TheTVDB slower than the wait
- **WHEN** a series is to follow TheTVDB's aired order and TheTVDB's pages come after the order's wait
- **THEN** the page says that TheTVDB did not answer within that time and offers "Try again", and trying again once the pages have come adds the series under TheTVDB's aired order

#### Scenario: A long order within its wait
- **WHEN** TheTVDB's order of a series is three pages that together take longer than a page's wait for one answer, and less than the order's
- **THEN** the series is added under TheTVDB's aired order with the episodes of every page

#### Scenario: TMDb's record not had in time
- **WHEN** a series known only from a search is to follow TheTVDB's aired order and TMDb does not answer for its record, which would name its TheTVDB series
- **THEN** the page says that TMDb's record could not be read just now and offers "Try again", and does not say that TMDb names no TheTVDB series

#### Scenario: TheTVDB's named for a series on disk
- **WHEN** a request to add a series whose files are linked on disk names TheTVDB's aired order
- **THEN** the series is not added, and the answer says that its files were read under TMDb's numbering and points at "Change the episode numbering"

#### Scenario: An approved request whose order cannot be had
- **WHEN** the default is TheTVDB's aired order and TheTVDB refuses every request when a series request is approved
- **THEN** the request is approved and its series not added, the Requests page says why and offers "Try again" and "Add it with TMDb's numbering", Needs attention counts it, trying again once TheTVDB answers adds it under TheTVDB's aired order, and the other way adds it under TMDb's numbering

#### Scenario: The other for one series
- **WHEN** the default is TMDb's, Axis has a TheTVDB key that works, and an administrator chooses "TheTVDB's aired order, for this series only"
- **THEN** that series follows TheTVDB's aired order and the next series added follows TMDb's

#### Scenario: Series added before
- **WHEN** the setting changes from TMDb's to TheTVDB's aired order
- **THEN** every series added before keeps its numbering
