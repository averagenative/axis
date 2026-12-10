## MODIFIED Requirements

### Requirement: No notice for what mends itself or is only progress
A state SHALL become a notice only when a person can do something about it, when Axis is not about to mend it, and when its cause has no notice of its own. A state that only a person ends SHALL be a notice at once. A state Axis keeps retrying SHALL be a notice only after its wait: a disk offline for 10 minutes; a download client not answering or failing for 30 minutes; an indexer not answering or failing for 30 minutes, and on a contact made at least 30 minutes after the first one that found it so; the time alone SHALL NOT make an indexer's notice. A wait SHALL count from when the thing stopped working, not from the last change of why (a client that stops answering and then answers with errors is one outage); it SHALL begin again when a client or an indexer is switched on; and a disk SHALL be judged only once the running daemon has checked it. A state that ends by a timer of its own (an indexer asked to wait, an allowance used up, a back-off, a stalled download) SHALL NOT be a notice; files that were not found are the one exception (see "The further notices"). Work that is running, queued or done SHALL NOT be a notice.

#### Scenario: A short outage
- **WHEN** a disk is offline for 3 minutes and then found again
- **THEN** no notice was shown for it and the count did not change

#### Scenario: The reason changes
- **WHEN** a download client has not answered for 25 minutes and then answers with errors for 10 more
- **THEN** its notice is shown, and says 35 minutes

#### Scenario: A disk the daemon has not checked
- **WHEN** the daemon starts and a disk's record says it has been offline for three hours
- **THEN** there is no notice about it until the daemon's own check has found it offline

#### Scenario: Switched on again
- **WHEN** an indexer that was failing is switched off for a day and switched on
- **THEN** it has no notice until a contact made at least 30 minutes after it was switched on finds it failing

#### Scenario: One search during a restart
- **WHEN** the contacts of one search find an indexer not answering while its container restarts, and nothing else contacts it for 40 minutes
- **THEN** it has no notice

#### Scenario: Still not answering when asked again
- **WHEN** an indexer is found not answering, and Axis asks it again 40 minutes later and it still does not answer
- **THEN** its notice is shown, and says 40 minutes

#### Scenario: A refused key
- **WHEN** a download client refuses the password Axis has
- **THEN** its notice is shown at the next reading, without a wait

#### Scenario: An allowance used up
- **WHEN** an indexer's daily allowance is used up
- **THEN** there is no notice: the allowance comes back by itself

#### Scenario: A consequence
- **WHEN** ten movies cannot be searched for because no indexer works, and the indexer has its notice
- **THEN** those ten movies are not counted in the notice about movies that need attention
