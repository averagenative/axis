## MODIFIED Requirements

### Requirement: Notices are worked out from the state that exists
A notice SHALL be worked out from the state Axis already keeps for the thing it is about (a disk's state, an import's state, a client's state), and Axis SHALL NOT store notices to show them. A notice SHALL be gone, with no action on the notice itself, once the state behind it has ended, and SHALL be listed on the page "Needs attention" (`/attention`) while it lasts. While plugins are on, Axis SHALL record which notices it told outside Axis (see "A notice is told outside Axis"), each with the level, number and sentence it was last seen with, until it has told that the notice ended; that record SHALL NOT change what the bell, the page or the dashboard show.

#### Scenario: Dealt with on its own page
- **WHEN** an administrator decides the one blocked import on the Imports page
- **THEN** the notice about blocked imports is gone from `/attention` and from the count without anyone touching the notice

#### Scenario: Mends itself
- **WHEN** a disk that had a notice for being offline is mounted again and its next check finds it
- **THEN** its notice is gone

#### Scenario: Nothing waits
- **WHEN** no state has a notice
- **THEN** `/attention` says "Nothing needs attention." and lists nothing

#### Scenario: What was told is not shown
- **WHEN** a disk's notice was told outside Axis and the disk is back
- **THEN** the notice is gone from `/attention` and from the count at once, while its end is told only after five minutes

## ADDED Requirements

### Requirement: A notice is told outside Axis
While plugins are on, Axis SHALL write the plugin event `attention.raised` when a notice appears under Needs attention and again when its level rises, and the event `attention.ended` when a notice has been gone for five minutes. Only a reading in which every source was read SHALL find a notice gone, and a notice whose source cannot yet tell whether it holds SHALL NOT be gone. Each event SHALL carry the notice's kind (`notice`), its subject (`subject`), its sentence (`text`), the path of the page where it is dealt with (`link`), its number (`count`), when it began (`since`) where that is known, its level (`state`: `not-working`, `waiting-for-you` or `worth-a-look`, and `ended` for `attention.ended`) and the level before (`old_state`: none when it is first raised, and the level it had when it ended). The events SHALL be written in the transaction that records what was told, and delivered as every other event is: at least once, with the same id at each delivery, and in order for one notice. A number, a "newest" or a sentence that changes SHALL tell nothing, and a level that drops SHALL tell nothing. A dismissal SHALL change nothing of what is told.

#### Scenario: Raised once
- **WHEN** the disk Attic, with id 3, has been offline for 10 minutes and an active plugin listens for `attention.raised`
- **THEN** one `attention.raised` is written with `notice` `volume.offline`, `subject` `3`, the notice's sentence, `link` `/storage/volumes/3`, `count` `1` and `state` `not-working`, and the readings after it write none while the disk stays offline

#### Scenario: More of them
- **WHEN** "3 imports are blocked" was told and a fourth import is blocked
- **THEN** no event is written

#### Scenario: A level that rises
- **WHEN** the indexers' notice was told at `worth-a-look` and the last indexer that worked fails as well
- **THEN** `attention.raised` is written with `state` `not-working` and `old_state` `worth-a-look`

#### Scenario: Ended after five quiet minutes
- **WHEN** the disk Attic is back and its notice stays gone for five minutes
- **THEN** one `attention.ended` is written, with `state` `ended`, `old_state` `not-working` and the sentence it was last seen with

#### Scenario: Back within five minutes
- **WHEN** the disk Attic is back for three minutes, and then its notice is there again
- **THEN** no event is written

#### Scenario: Dismissed
- **WHEN** every administrator dismissed the disk's notice, and the disk is back for five minutes
- **THEN** `attention.ended` is written for it

#### Scenario: A source that cannot be read
- **WHEN** the disk is back while the source of the disks' notices cannot be read
- **THEN** no `attention.ended` is written until readings in which every source was read have found the notice gone for five minutes

#### Scenario: Not known yet
- **WHEN** a download's notice was told and the download's disk goes away, so that its source cannot tell
- **THEN** no `attention.ended` is written for it

#### Scenario: Nobody listens
- **WHEN** a notice appears and no active plugin listens for `attention.raised`
- **THEN** no event is written, and the notice is recorded as told

### Requirement: What was told outlasts a restart
Axis SHALL NOT tell a notice again because the daemon started again. A notice told before a start SHALL NOT be told ended until the daemon has served for an hour. A details provider's refused key, which only the running daemon knows, SHALL count as not known after a start until that provider has answered a request; its notice SHALL then be shown again while the key is still refused, as before. Nothing SHALL be recorded or told while plugins are off, nor while the daemon has lost its database lock.

#### Scenario: Still offline after a restart
- **WHEN** a disk's notice was told, Axis is restarted, and the disk is still offline at Axis's first check of it
- **THEN** no event is written for it

#### Scenario: Ended while Axis was stopped
- **WHEN** a disk's notice was told, Axis is stopped, the disk comes back, and Axis is started
- **THEN** `attention.ended` is written for it an hour after the start, and not before

#### Scenario: A wait that begins again
- **WHEN** the outbound interface's notice was told, Axis is restarted, and the interface is still down
- **THEN** no event is written for it, and its notice is under Needs attention again after its 10 minutes

#### Scenario: A refused key across a restart
- **WHEN** TheTVDB's refused key was told, Axis is restarted, and nothing asks TheTVDB for an hour and a half
- **THEN** no event is written for it, and when TheTVDB refuses the key again none is either

#### Scenario: Plugins off
- **WHEN** Axis runs with `AXIS_PLUGINS_ENABLED` not true and a disk goes offline for 10 minutes
- **THEN** nothing is recorded and no event is written

#### Scenario: The lock lost
- **WHEN** the daemon has lost its database lock and a notice appears meanwhile
- **THEN** nothing is told until the lock is held again, and then the notice is told once

### Requirement: Notices outside Axis are set up on one page
The daemon SHALL provide a page "Notices" for administrators, in System's group General, whose first paragraph says what it is for and that the plugin Webhook notifier sends what it sets up. The page SHALL list the Webhook notifier's destinations, each with its name, its service, the events it gets and what it last answered and when, and SHALL let an administrator add, change and remove a destination and send a test to one. A new destination SHALL start with these events chosen: `attention.raised`, `attention.ended`, `download.failed`, `import.needs-review` and `import.finished`. A destination's address and token SHALL never be shown. A token that a form asks to remove SHALL be removed before the rest of the form is saved, so that it never reaches an address the same form sets. A form with a mistake SHALL be answered with the mistake, and nothing else of it saved; when the token was removed before the mistake was found, the answer SHALL say so. A form drawn for a destination that was removed since SHALL change nothing, also when another destination holds its place now. When plugins are off, the page SHALL say how to turn them on and nothing else; when the Webhook notifier is not on, the page SHALL say what is to be done and link to the plugin's page. The page SHALL change the plugin's own settings, and the plugin's page SHALL go on showing and changing the same.

#### Scenario: Not an administrator
- **WHEN** a user who is not an administrator requests the page or posts to it
- **THEN** the response is 403

#### Scenario: Plugins off
- **WHEN** an administrator opens the page and `AXIS_PLUGINS_ENABLED` is not true
- **THEN** the page says that plugins are off and that `AXIS_PLUGINS_ENABLED=true` and a new start turn them on, and shows no destination and no form

#### Scenario: Not switched on
- **WHEN** an administrator opens the page while the Webhook notifier is off
- **THEN** the page says that nothing is sent until it is switched on, links to its page, and lists the destinations

#### Scenario: Add a destination
- **WHEN** an administrator adds a destination named Phone, of the service ntfy, with the address `https://ntfy.example.com/axis` and the events left as they were offered
- **THEN** Phone is listed with ntfy and five events, and the plugin's page shows its settings as destination 2

#### Scenario: A mistake
- **WHEN** an administrator adds a destination whose address is `ntfy.example.com/axis`
- **THEN** the page says that the address must begin with `https://` or `http://`, and no setting of the plugin changed

#### Scenario: A form opened before a removal
- **WHEN** an administrator opens Phone's form, removes Phone and adds Watch in another tab, so that Watch takes Phone's place, and then saves Phone's form with a new address
- **THEN** the page says that the destination was changed or removed in the meantime, Watch's settings are as they were, and Watch's token is not sent to that address

#### Scenario: Remove the token, with a new address
- **WHEN** an administrator ticks "Remove the token" on Phone's form and gives Phone a new address
- **THEN** the token is removed before the new address is saved, and nothing is sent to the new address with it

#### Scenario: Secrets are not shown
- **WHEN** an administrator opens the page and a destination's form after its address and token were set
- **THEN** neither the page nor the form holds the address or the token, and each field says that it is set

#### Scenario: Send a test
- **WHEN** an administrator sends a test to Phone while another destination is in use
- **THEN** only Phone's server is sent a request, and the page and Phone's line show what it answered and when

#### Scenario: Remove
- **WHEN** an administrator removes Phone and confirms
- **THEN** Phone is no longer listed, its address and token are cleared, and what it last answered is gone

#### Scenario: Five at most
- **WHEN** five destinations are in use
- **THEN** the page offers no way to add another, and says that five is the most

#### Scenario: A forged form
- **WHEN** a change of a destination is posted without the session's CSRF token
- **THEN** it is refused and nothing changes
