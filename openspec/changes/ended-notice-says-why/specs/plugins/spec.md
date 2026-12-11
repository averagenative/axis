## MODIFIED Requirements

### Requirement: The Webhook notifier sends to several destinations
The Webhook notifier SHALL send to up to five destinations. Each SHALL have a name, a service (JSON, Discord, ntfy, Gotify or Matrix), an address, a token, the header the token is sent in, and its own choice of events, and SHALL be in use while its address is set. The settings it had before this change SHALL be its first destination, unchanged. A destination SHALL be sent only the events it names. A test SHALL go to the destination it names, or to every destination in use when it names none. When Axis tries an event again by itself, a destination that took it, or that gave an answer that will not change, SHALL NOT be sent it again. When an administrator delivers an event again, every destination that did not take it SHALL be sent it, those that gave it up included, and none that took it SHALL be. What each destination last answered, and when, SHALL be kept until it is removed. Its addresses and tokens SHALL never be shown. A destination in use that cannot be used as set SHALL keep the plugin from starting, with a reason that names it. For the events of Needs attention, Discord, ntfy, Gotify and Matrix SHALL be sent the level and the sentence, and the link when the address of this Axis is set; for `attention.ended`, they SHALL be sent "Resolved: " and the event's `reason` when `reason_stands_alone` is `true`, "Resolved: ", the reason, " Earlier: " and the sentence when it is not (or when the event does not have it), and the link, or "No longer needs attention: ", the sentence and the link when the reason is empty. A JSON destination SHALL be sent the reason and `reason_stands_alone` as fields of the event. An address of this Axis with a user name, a password, a query or a fragment SHALL keep the plugin from starting, with a reason that says what is wrong.

#### Scenario: The settings of before
- **WHEN** an Axis whose Webhook notifier had one address, a token and three events is upgraded
- **THEN** it sends those three events to that address with that token as before, and the Notices page lists it as one destination

#### Scenario: One of two is down
- **WHEN** an event is for two destinations, the first answers 200 and the second does not answer
- **THEN** the event is tried again later, and only the second is sent it

#### Scenario: An answer that will not change
- **WHEN** an event is for two destinations, the first answers 404 and the second answers 200
- **THEN** the event is not tried again, and the reason says that the first gave it up

#### Scenario: Given up, then delivered again
- **WHEN** an event is for two destinations, the first answers 404 and the second does not answer, and after the event is given up the first's address is corrected and an administrator delivers it again
- **THEN** Axis's own retries do not send it to the first, the reason says that the first gave it up at an earlier attempt, and delivering it again sends it to both

#### Scenario: Each its own events
- **WHEN** the first destination names `download.failed` and the second `import.finished`, and a download fails
- **THEN** only the first is sent a request

#### Scenario: A test to one
- **WHEN** a test names the second destination
- **THEN** only the second is sent a request, and what it answered is kept as its last answer with the time

#### Scenario: A destination that cannot be used
- **WHEN** the third destination's address is `ntfy.example.com/axis`
- **THEN** the plugin does not start, and its reason names the third destination

#### Scenario: An address for links with a password
- **WHEN** the address of this Axis is `https://admin:hunter7@axis.example.com`
- **THEN** the plugin does not start, and its reason says that the address must not hold a user name or a password

#### Scenario: A notice on Discord
- **WHEN** a Discord destination names `attention.raised`, the address of this Axis is `https://axis.example.com`, and the disk Attic, with id 3, has been offline for 10 minutes
- **THEN** Discord is sent one line that begins "Not working: ", holds the notice's sentence and ends with `https://axis.example.com/storage/volumes/3`

#### Scenario: An ended notice on a phone or in a room
- **WHEN** an ntfy, Gotify, Discord or Matrix destination names `attention.ended`, the address of this Axis is `https://axis.example.com`, and the disk Attic, with id 3, is online again after its notice "The disk Attic has been offline for 25 minutes.", with the reason "The disk Attic is online again, after 25 minutes offline." that stands alone
- **THEN** it is sent the line "Resolved: The disk Attic is online again, after 25 minutes offline. https://axis.example.com/storage/volumes/3", with Discord's Markdown escaped

#### Scenario: A reason that does not stand alone
- **WHEN** such a destination is sent an `attention.ended` of that notice whose reason is "The disk was removed from Axis." and does not stand alone
- **THEN** the line is "Resolved: The disk was removed from Axis. Earlier: The disk Attic has been offline for 25 minutes. https://axis.example.com/storage/volumes/3"

#### Scenario: An ended notice without a reason
- **WHEN** such a destination is sent an `attention.ended` whose `reason` is empty
- **THEN** the line is "No longer needs attention: ", the sentence and the link, as before
