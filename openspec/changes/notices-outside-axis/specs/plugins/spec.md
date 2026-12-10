## MODIFIED Requirements

### Requirement: A plugin's own requests are told apart
What a plugin sends through the daemon SHALL have a purpose and a traffic of its own in the HTTP client. A plugin SHALL be able to ask for a `GET`, a `POST` or a `PUT`, and any other method SHALL be refused. Only download code and the plugins' host SHALL be able to make a `POST`, and only the plugins' host a `PUT`. Its redirects SHALL NOT be followed to another origin, those of a `POST` or a `PUT` not at all, and its address, header and answer SHALL be in no log.

#### Scenario: A webhook that redirects
- **WHEN** a webhook's server redirects to another host
- **THEN** nothing is sent there

#### Scenario: A PUT
- **WHEN** a plugin sends a `PUT` with a body and a token in a header
- **THEN** the server is sent a `PUT` with that body and that header, and the plugin is given its status

#### Scenario: A PUT that is not a plugin's
- **WHEN** a session of a media server or a download client asks for a `PUT`
- **THEN** nothing is sent, and it fails

#### Scenario: Another method
- **WHEN** a plugin asks for a `DELETE`
- **THEN** nothing is sent, and the plugin is given 0 and the reason

## ADDED Requirements

### Requirement: A plugin's passing values expire
A value that a plugin keeps under a key that begins with `tmp:` SHALL be removed seven days after it was last written. Every other value SHALL be kept until the plugin removes it. A value that exists SHALL be changeable when the plugin holds as many values as it may, and a new one SHALL then be refused.

#### Scenario: A passing value
- **WHEN** a plugin wrote a value under `tmp:settled:1042` eight days ago and has not written it since
- **THEN** the next cleanup removes it

#### Scenario: A value of its own
- **WHEN** a plugin wrote a value under `last-title` eight days ago
- **THEN** it is kept

#### Scenario: At the most it may hold
- **WHEN** a plugin holds 10,000 values and writes one of them again, and then a new one
- **THEN** the first is changed and the second is refused

### Requirement: The Webhook notifier sends to several destinations
The Webhook notifier SHALL send to up to five destinations. Each SHALL have a name, a service (JSON, Discord, ntfy, Gotify or Matrix), an address, a token, the header the token is sent in, and its own choice of events, and SHALL be in use while its address is set. The settings it had before this change SHALL be its first destination, unchanged. A destination SHALL be sent only the events it names. A test SHALL go to the destination it names, or to every destination in use when it names none. When Axis tries an event again by itself, a destination that took it, or that gave an answer that will not change, SHALL NOT be sent it again. When an administrator delivers an event again, every destination that did not take it SHALL be sent it, those that gave it up included, and none that took it SHALL be. What each destination last answered, and when, SHALL be kept until it is removed. Its addresses and tokens SHALL never be shown. A destination in use that cannot be used as set SHALL keep the plugin from starting, with a reason that names it. For the events of Needs attention, Discord, ntfy, Gotify and Matrix SHALL be sent the level and the sentence, and the link when the address of this Axis is set. An address of this Axis with a user name, a password, a query or a fragment SHALL keep the plugin from starting, with a reason that says what is wrong.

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

### Requirement: The Webhook notifier sends to a Matrix room
For a Matrix destination, the Webhook notifier SHALL send a `PUT` to the homeserver's call that sends a message to a room, for the room id set, with the access token as a bearer token, a transaction id made of the event's id and the destination's number, and a plain text body with the same line as for Discord and no mentions. An event tried again SHALL be sent with the same transaction id. When the homeserver answers the send with 403, the plugin SHALL try once to join the room (a `POST` of `{}` to the homeserver's join call, with the same token), send again with the same transaction id if the join is answered 2xx, and keep nothing stored about it. A 403 that stays SHALL be reported as the account not being in the room and not being able to join it, not as a refused token; a 401 SHALL keep meaning that the token was refused. A room id SHALL begin with `!` and hold no space and no `/`.

#### Scenario: The request
- **WHEN** an event with id 1042 is for the second destination, of the service Matrix, with the address `https://matrix.example.com` and the room `!lantern:example.com`
- **THEN** a `PUT` is sent to `https://matrix.example.com/_matrix/client/v3/rooms/%21lantern%3Aexample.com/send/m.room.message/axis-1042-2` with the token in `Authorization` after `Bearer `, and a body whose `msgtype` is `m.text` and whose `m.mentions` is empty

#### Scenario: Tried again
- **WHEN** the homeserver did not answer and the event is tried again
- **THEN** the second request has the same transaction id as the first

#### Scenario: The account is not in the room
- **WHEN** the homeserver answers the send with 403, and the join is answered 200
- **THEN** the plugin sends again with the same transaction id, and the destination's answer says that the account joined the room

#### Scenario: The account cannot join the room
- **WHEN** the homeserver answers the send with 403, and the join is answered 403, or the second send is answered 403 again
- **THEN** the destination's answer says that the account is not in the room and could not join it, and does not say that the token was refused

#### Scenario: A refused token
- **WHEN** the homeserver answers the send with 401
- **THEN** no join is tried, and the answer says that the token was refused

#### Scenario: A room that is not a room id
- **WHEN** a Matrix destination's room is `#lantern:example.com`
- **THEN** the plugin does not start, and its reason names the destination and says that a room id begins with `!`
