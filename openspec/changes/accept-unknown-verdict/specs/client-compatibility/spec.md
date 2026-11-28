## ADDED Requirements

### Requirement: An administrator may accept an unknown verdict
An administrator SHALL be able to accept the unknown verdict of one conversion profile for one media server library, so that replacements may run in the library folders it maps to although devices are unknown. The verdicts page SHALL offer it only for a verdict that is unknown, with no acceptance in force, as a form that says in plain words how many of the library's devices are unknown (or that none played it), that a player that cannot play a converted file either has the media server convert it while it plays (load on the media server's machine) or, on some players, cannot play it at all, that the remedy then is to download the title again because the original is deleted after a replacement, what the recycle folder keeps, and what ends the acceptance; and it SHALL need a box ticked. The daemon SHALL work the verdict out again when the form is sent and SHALL refuse it, changing nothing, without the tick, for a verdict that is safe or risky, for a profile version other than the one the page showed, and for a request that is not an administrator's with the CSRF token. An acceptance SHALL be stored with who gave it, when, the profile version it was given for and how many devices were unknown then; accepting again SHALL replace it; an administrator SHALL be able to withdraw it. It SHALL count only while the verdict is unknown and only for the version it was given for: it SHALL never make a risky verdict pass, it SHALL count again if the verdict becomes unknown again, it SHALL stay in force when the devices that are unknown change, and it SHALL end when it is withdrawn, when a new version of the profile becomes current, or when the media server no longer lists the library. The verdict itself SHALL stay unknown on every page; a page that shows an acceptance in force SHALL say who accepted it and when, and the Space savings page of a profile SHALL say only that it is accepted for replacements.

#### Scenario: Offered only for unknown
- **WHEN** an administrator opens the verdicts page and a profile's verdict for a library is safe, and another's is unknown
- **THEN** the form to accept is shown for the unknown one only, saying how many devices are unknown and what accepting means

#### Scenario: Refused without the tick
- **WHEN** the form is sent without its box ticked
- **THEN** nothing is stored and the answer says to tick the box

#### Scenario: Accepted
- **WHEN** an administrator ticks the box and accepts the unknown verdict of a profile for a library
- **THEN** the acceptance is stored with the person, the time, the version and the number of unknown devices; the page comes back to that verdict, says who accepted it and when, and offers to withdraw it; the verdict is still shown as unknown

#### Scenario: Risky is never accepted
- **WHEN** a device that plays the library is seen having the media server convert what the profile makes, after the unknown verdict was accepted
- **THEN** the verdict is risky, the acceptance does not count and the page says so, a replacement is refused, and the form to accept is not offered and is refused if sent

#### Scenario: More devices unknown
- **WHEN** another device that has never been seen with the profile's combination starts playing the library after the acceptance
- **THEN** the acceptance still counts

#### Scenario: A new version
- **WHEN** a new version of the profile becomes current after the acceptance
- **THEN** the acceptance does not count, the page says for which version it was given, and the form is offered again

#### Scenario: Two libraries, one folder
- **WHEN** two media server libraries map to one library folder, both unknown, and only one is accepted
- **THEN** a replacement in that folder is refused until the other is accepted too

#### Scenario: Withdrawn
- **WHEN** an administrator withdraws the acceptance
- **THEN** it is removed, a replacement needs a safe verdict again, and the form is offered again

#### Scenario: The library goes
- **WHEN** the media server no longer lists the library
- **THEN** its acceptances are removed with it

#### Scenario: Not an administrator
- **WHEN** a user who is not an administrator, or a request without the CSRF token, sends the form to accept or to withdraw
- **THEN** the response is 403 and nothing changes
