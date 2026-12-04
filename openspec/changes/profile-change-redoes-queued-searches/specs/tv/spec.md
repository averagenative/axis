## MODIFIED Requirements

### Requirement: A new quality profile searches again
When an administrator changes a series' quality profile, from any form, every episode the series monitors that is wanted under the new profile (missing and aired, or in the library below its cutoff) SHALL be searched for again at once, grouped as the scheduler groups searches, with the cause "profile", their waits set back; the history and the notice SHALL say so. Before that plan, the series' searches that are queued and not running SHALL be withdrawn, except a person's own (Search now, a manual search's list), which SHALL stay queued and run with the new profile; a narrower search that a person's season or series search queued when it took no pack SHALL be withdrawn and that person's search queued again in its place, with their cause and name, unless that person's search is still running while the series can be searched, and then the narrower search SHALL stay queued. A series that cannot be searched at the change (its destination offline or gone, or its profile unusable) SHALL have its searches withdrawn all the same, a person's narrower searches among them, and SHALL have none of Axis's own queued and no person's search queued again, its episodes left due for the scheduler; the history and the notice SHALL say why and that Axis searches for its wanted episodes once it can be searched, and on a held series, which nothing searches by itself, that the searches someone asked for were not queued again and that they have to search again then. A search that is running SHALL finish; when it ends with a verdict of the profile it began with (none acceptable, waiting, every accepted release on the blocklist, or a profile that cannot be used) and the series has another profile by then, its episodes SHALL be set back as the change sets them, so that the old verdict earns no wait, and it SHALL search once more at once with the new one, with the cause "profile" or the person's own, in place of its narrower searches. It SHALL do that at most once for each job, whatever attempt of the job runs. A search that does not search again after such a change SHALL set its episodes back all the same and SHALL queue no narrower search, its episodes left due for the scheduler, except a person's search of a held series, whose narrower searches SHALL follow. The history of a change made while such a search runs SHALL say that it searched again already and does not search again. Its last look at the profile and the queueing of its narrower searches SHALL be one transaction that holds the series' row. The history and the notice SHALL tell apart searches queued with the new profile, searches for the series that were queued or running already, and nothing queued (nothing wanted, held, or not searchable now), and SHALL NOT say that nothing is wanted while a search for the series is queued or running; on a held series they SHALL say that the hold is why Axis queued none of its own searches. A change of destination alone SHALL search for nothing, and a series that monitors nothing wanted SHALL search for nothing.

#### Scenario: A destination alone
- **WHEN** an administrator changes only the destination
- **THEN** no search is queued and the notice says the settings were saved

#### Scenario: Nothing monitored
- **WHEN** the profile of a series that monitors nothing is changed
- **THEN** no search is queued, the notice says nothing was searched for, and the history says why

#### Scenario: Searches queued with the old profile
- **WHEN** a series' search of season 1, after it was added under 4K, found a 1080p pack that 4K refuses and queued its four episodes one by one, and root changes the profile to Balanced before they run
- **THEN** the four episode searches are withdrawn, one search of season 1 is queued with the cause "profile", the history says "1 search is queued for its wanted episodes with it, in place of 4 queued with the old one.", and that search takes the pack

#### Scenario: A person's own searches
- **WHEN** root's Search now of season 1 found that pack refused and queued the four episodes one by one, root's Search now of S02E01 is queued, and root changes the profile to Balanced
- **THEN** the four episode searches are withdrawn, root's search of season 1 is queued again with the cause "manual" and root's name, the search of S02E01 stays queued, and the history says "1 search for it was queued already, and runs with it."

#### Scenario: A search running
- **WHEN** the search of season 1 is running with 4K and root changes the profile to Balanced
- **THEN** nothing new is queued, the history says "No new search is queued. 1 search for it is running, begun with the old profile; it searches again with the new one if the old one accepts nothing it found.", and when 4K refuses the pack the search runs again at once with Balanced, takes the pack, and no episode is searched for by itself

#### Scenario: A person's search still running
- **WHEN** root's Search now of season 1 of a held series found that pack refused and queued the four episodes one by one, its job is still running, and root changes the profile to Balanced
- **THEN** the four episode searches stay queued and nothing is withdrawn, and the history says "The series was migrated and is held, so Axis queues no search of its own. 4 searches for it were queued already, and run with it."

#### Scenario: The destination offline
- **WHEN** the four episode searches that 4K queued for season 1 are queued, the series' destination is offline, and root changes the profile to Balanced
- **THEN** the four are withdrawn, nothing is queued, the history says that the destination is not online and that Axis searches for the series' wanted episodes once it is back, and once it is back the scheduler queues one search of season 1

#### Scenario: Both profiles refuse
- **WHEN** a search of S01E01 began with 4K, the profile became Small 1080p while it ran, and both refuse what it found
- **THEN** it searches once more with Small 1080p, and S01E01's next search is one base floor after its last, with the floor doubled once, as after the change's own search

#### Scenario: A second change while it searches again
- **WHEN** root changes the profile to Balanced while a search of S01E01 searches again already after an earlier change
- **THEN** the history says "1 search for it searched again already, after an earlier change of profile, and does not search again.", it does not, and S01E01 is due at once

#### Scenario: A second change while a season's search searches again
- **WHEN** the search of season 1 searches again with 4K after an earlier change, and root changes the profile to Balanced while it does
- **THEN** it does not search again, no episode search is queued when it ends, the four episodes are due at once, and the scheduler queues one search of season 1

#### Scenario: A second change on a held series
- **WHEN** root's search of season 1 of a held series searches again after an earlier change, and root changes the profile to Balanced while it does
- **THEN** it does not search again, and when it ends the four episode searches are queued with root's cause and name

#### Scenario: A person's search with the destination offline
- **WHEN** root's Search now of season 1 found that pack refused and queued the four episodes one by one, the series' destination is offline, and root changes the profile to Balanced
- **THEN** the four are withdrawn, root's search of season 1 is not queued again, the four episodes stay due, and once the destination is back the scheduler queues one search of season 1

#### Scenario: A held series with the destination offline
- **WHEN** the same happens on a held series
- **THEN** the four are withdrawn, nothing is queued, the history says that the hold is why Axis queues no search of its own, that the destination is not online, so 1 search that someone asked for is not queued again, and "search again once the destination is back.", and the notice says the same
