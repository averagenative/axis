## MODIFIED Requirements

### Requirement: A notice is told outside Axis
While plugins are on, Axis SHALL write the plugin event `attention.raised` when a notice appears under Needs attention and again when its level rises, and the event `attention.ended` when a notice has been gone for five minutes. Only a reading in which every source was read SHALL find a notice gone, and a notice whose source cannot yet tell whether it holds SHALL NOT be gone. Each event SHALL carry the notice's kind (`notice`), its subject (`subject`), its sentence (`text`), the path of the page where it is dealt with (`link`), its number (`count`), when it began (`since`) where that is known, its level (`state`: `not-working`, `waiting-for-you` or `worth-a-look`, and `ended` for `attention.ended`) and the level before (`old_state`: none when it is first raised, and the level it had when it ended); `attention.ended` SHALL also carry why the notice ended (`reason`) and whether that reason stands alone (`reason_stands_alone`), and `attention.raised` SHALL carry neither. The events SHALL be written in the transaction that records what was told, and delivered as every other event is: at least once, with the same id at each delivery, and in order for one notice. A number, a "newest" or a sentence that changes SHALL tell nothing, and a level that drops SHALL tell nothing. A dismissal SHALL change nothing of what is told.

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
- **THEN** one `attention.ended` is written, with `state` `ended`, `old_state` `not-working`, the sentence it was last seen with, `reason` "The disk Attic is online again, after 10 minutes offline." and `reason_stands_alone` `true`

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

## ADDED Requirements

### Requirement: An ended notice says why it ended
The `reason` of `attention.ended` SHALL be one sentence, in the words of the notices and their pages, short, active and in the present tense, that says what is true when the end is told. Axis SHALL work it out when it tells the end, from the kind of the notice and from what it can read then: whether the notice's subject is still in Axis, its name and its state; whether the module of the notice's source is switched off; and whether the kind's notices went from one each to one for many, or back. A reason SHALL NOT claim a cause that Axis did not read: when Axis cannot tell which of several causes ended a notice, the reason SHALL say what is true for all of them. Every kind of notice that Axis gives SHALL have a sentence of its own, and a kind without one SHALL end with "This no longer applies.". When the rows about to end cannot be read, `reason` SHALL be empty. Working out the reasons SHALL NOT change when a notice is told ended.

#### Scenario: Back again
- **WHEN** the indexer Tern's notice that it is not working ends, and Tern works again
- **THEN** `reason` begins "The indexer Tern works again"

#### Scenario: Deleted
- **WHEN** the indexer Gull's notice that it is not working ends because Gull was deleted
- **THEN** `reason` is "The indexer Gull was deleted.", and does not say that it works again

#### Scenario: Not known which
- **WHEN** the disk Attic's notice that it is offline ends, and Attic is still offline (the notice ended for a reason that Axis does not read)
- **THEN** `reason` is "Axis no longer counts the disk Attic as offline for 10 minutes or more."

#### Scenario: Switched off
- **WHEN** a series' notice ends because the TV module was switched off
- **THEN** `reason` is "Axis no longer counts the series that need attention: its module is switched off."

#### Scenario: Counted into one
- **WHEN** a sixth indexer fails, so that the five notices of one indexer each end and one notice for all of them appears, and one of the five, Tern, works again meanwhile
- **THEN** Tern's ended notice has a `reason` that begins "The indexer Tern works again", and each of the other four says that the indexer, by its name, no longer has a notice of its own: more than five indexers are not working, and one notice counts them all

#### Scenario: A worker back again
- **WHEN** the notice "The worker attic-gpu has not been heard from for 13 minutes." ends, attic-gpu was heard from in the last two minutes, and it was silent for 25 minutes
- **THEN** `reason` is "The worker attic-gpu is back, after 25 minutes of silence."

#### Scenario: Every kind has its own
- **WHEN** a source of notices gives a kind that has no sentence of its own
- **THEN** a test fails, and a notice of that kind that ends meanwhile has `reason` "This no longer applies."

### Requirement: An ended notice's reason names what it was about
The `reason` of `attention.ended` SHALL name what the notice was about, so that a person who does not remember the notice understands it: the thing by its name (a disk, a download client, an indexer, a media server, a conversion run or profile version, a worker, a migration's connection, a details provider), or what the notice counted. It SHALL name a thing by the name Axis reads when it tells the end, or else by the name the notice named it by when it was last told, which Axis SHALL keep with what it records of a told notice, so that a thing that is gone can still be named. A notice that counted things SHALL say how many it counted when that was more than one ("down from 3"). Where the notice said how long its problem lasted, the reason SHALL say it too, counted from when the notice says the problem began to the reading that found the notice gone, less one reading, in minutes, hours or days rounded down, so that it is never longer than the problem lasted; it SHALL be left out when Axis does not know when the problem began, or when it lasted less than a minute. Axis SHALL NOT read a number out of a notice's sentence. Every kind SHALL declare whether its reason always stands alone or stands alone when the name of its thing is known. `reason_stands_alone` SHALL be `true` when the reason names what the notice was about, and `false` when it cannot (the name of its thing is not known), for the fallback, and when `reason` is empty.

#### Scenario: A disk back after some time
- **WHEN** the disk Attic's notice that it is offline ends because Attic is online again, after 31 minutes away, and the reading that found the notice gone came six minutes before it is told ended
- **THEN** `reason` is "The disk Attic is online again, after 24 minutes offline." and `reason_stands_alone` is `true`

#### Scenario: No word of when it began
- **WHEN** the disk Attic's notice ends because Attic is online again, and its notice had no `since`
- **THEN** `reason` is "The disk Attic is online again."

#### Scenario: A thing gone that Axis can still name
- **WHEN** the notice of the disk Cellar ends because Cellar was removed from Axis, and the notice was told with its name
- **THEN** `reason` is "The disk Cellar was removed from Axis." and `reason_stands_alone` is `true`

#### Scenario: A thing Axis cannot name
- **WHEN** a disk's notice told by an earlier version of Axis, which kept no names, ends because the disk was removed
- **THEN** `reason` is "The disk was removed from Axis." and `reason_stands_alone` is `false`

#### Scenario: A count
- **WHEN** the notice "3 imports are blocked" ends because none is
- **THEN** `reason` is "No import is blocked or partly done now, down from 3." and `reason_stands_alone` is `true`

#### Scenario: A kind with no sentence of its own
- **WHEN** a notice of a kind that is not in the catalogue ends
- **THEN** `reason` is "This no longer applies." and `reason_stands_alone` is `false`

#### Scenario: Every kind declares its form
- **WHEN** a kind in the catalogue does not declare whether its reason stands alone, or one that always stands alone has a sentence that does not
- **THEN** a test fails
