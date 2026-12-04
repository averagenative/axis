## MODIFIED Requirements

### Requirement: A new quality profile searches again
When an administrator changes a series' quality profile, from any form, every episode the series monitors that is wanted under the new profile (missing and aired, or in the library below its cutoff) SHALL be searched for again at once, grouped as the scheduler groups searches, with the cause "profile", their waits set back; the history and the notice SHALL say so. Before that plan, the series' searches that are queued and not running SHALL be withdrawn, except a person's own (Search now, a manual search's list), which SHALL stay queued and run with the new profile; a narrower search that a person's season or series search queued when it took no pack SHALL be withdrawn and that person's search queued again in its place, with their cause and name. A search that is running SHALL finish; when it ends with a verdict of the profile it began with (none acceptable, waiting, every accepted release on the blocklist, or a profile that cannot be used) and the series has another profile by then, it SHALL search once more at once with the new one, with the cause "profile" or the person's own, before or in place of its narrower searches. The history and the notice SHALL tell apart searches queued with the new profile, searches for the series that were queued or running already, and nothing queued (nothing wanted, or held), and SHALL NOT say that nothing is wanted while a search for the series is queued or running. A change of destination alone SHALL search for nothing, and a series that monitors nothing wanted SHALL search for nothing.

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
