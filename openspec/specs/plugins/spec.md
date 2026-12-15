# plugins Specification

## Purpose
TBD - created by archiving change add-plugin-system. Update Purpose after archive.
## Requirements
### Requirement: A fault in a plugin's own code does not end the daemon
A fault SHALL end the call only, when every frame between it and the call is the plugin's own code, but for functions of the C library that only read or write memory. A fault below a frame of any other library, `abort()`, a fault in Axis's code, a signal another process sent, a fault in a forked child, and damage to memory that the C library reports SHALL end the process as they did before, with the crash report.

#### Scenario: A plugin writes through a null pointer
- **WHEN** a plugin's code writes to address 0
- **THEN** the call ends, the daemon's other threads continue, and the thread's signal mask is as it was

#### Scenario: A fault in a library
- **WHEN** a plugin gives GLib a bad string while GLib holds a lock
- **THEN** the process ends at once, and does not go on with that lock held

#### Scenario: Another plugin's signal mask
- **WHEN** a plugin returns with the signals blocked, and another faults on the same thread
- **THEN** the second call ends, and the first plugin is taken out of service

#### Scenario: A double free
- **WHEN** the C library reports a double free in a plugin's call
- **THEN** the process ends with the crash report and does not continue with a lock held

#### Scenario: Axis faults while a plugin calls it
- **WHEN** Axis's own code faults in a call that a plugin made
- **THEN** the process ends with the crash report

#### Scenario: Axis faults in a plugin's calls again and again
- **WHEN** Axis's own code ends the process during a call of the same plugin three starts in a row, with no clean run between
- **THEN** the plugin is in quarantine at the next start, and its page says why

#### Scenario: Where recovery is not proved
- **WHEN** the C library has no `_dl_find_object()`, or the processor is not x86-64
- **THEN** the daemon starts with no plugin loaded, holds what one that is switched on guards, and says why

### Requirement: A plugin's call has a deadline
A plugin's code SHALL run on threads of its own, never in a thread that holds a lock or a database connection of Axis. A call that passes its deadline SHALL be abandoned and never interrupted. A thread that faulted SHALL NOT be used again. When 32 threads have been lost, further calls SHALL be refused. A plugin that is taken out of service SHALL have its other calls refused and its scripts ended. What a call does to the handlers of SIGTERM, SIGINT, SIGHUP, SIGPIPE and SIGCHLD SHALL be undone by putting back Axis's own, and only a call that ran alone SHALL be blamed for it. A change Axis makes to those handlers itself SHALL NOT be blamed on a plugin or undone.

#### Scenario: An endless loop
- **WHEN** a plugin's call does not return
- **THEN** the caller continues at the deadline, what the call owns is kept until it returns, and other plugins' calls run

#### Scenario: A fault while another call runs a script
- **WHEN** one call of a plugin faults while another of its calls runs a script
- **THEN** the script is ended, and the other call is refused what it asks of Axis from then on

#### Scenario: Two calls and a signal handler
- **WHEN** one call replaces SIGTERM's handler and another begins before the first returns
- **THEN** Axis's own handler is what is there after both, and the second call is not blamed

#### Scenario: Axis changes a handler while a call runs
- **WHEN** Axis is stopped by SIGTERM while a plugin's call is still running, and GLib's handler of SIGTERM goes with the signal's source
- **THEN** no plugin is blamed for it, and the handler Axis now has is the one put back after a later call that replaces it

#### Scenario: A fault that left a lock of the C library held
- **WHEN** the probe after a fault does not return in 5 seconds
- **THEN** the process ends, and the journal names the plugin

### Requirement: The journal names the plugin that ended the daemon
The daemon SHALL record which plugin's call runs, in a way that outlives the process. A call whose fault ended the process SHALL be marked. A call that ran when the process was killed from outside, and a forked child's fault, SHALL NOT be.

#### Scenario: The daemon is killed during a call
- **WHEN** the process gets SIGKILL while a plugin's call runs
- **THEN** the next start reads that plugin's name, not marked

### Requirement: Plugins are off twice
No plugin SHALL be loaded unless `AXIS_PLUGINS_ENABLED` (or `plugins.enabled` in the configuration file) is set, and none that an administrator has not approved. Neither SHALL be possible to set from a web page in place of the other. `axisd --no-plugins` SHALL load none.

#### Scenario: The default
- **WHEN** the daemon starts with its default configuration, with plugins in its folders that are marked as on in the database
- **THEN** nothing of them is mapped into the process

#### Scenario: Axis's own plugins
- **WHEN** plugins are turned on for the first time
- **THEN** each of Axis's own is off

### Requirement: What is approved is an exact file
A plugin SHALL be loaded only when the SHA-256 of its file is the one an administrator approved. The bytes that were hashed SHALL be the bytes that are loaded or compiled, and an object made of them SHALL be loaded only when it is the one that was made. A source SHALL NOT include what is neither the system's nor Axis's. A folder or a file that another user could change, or a link that leads out of the plugin folder, SHALL be refused; a plugin that only the daemon's own user or group can change SHALL be taken, and a script, which is run as it is, SHALL be refused when its group can write it or a folder on the way to it. An object that loads a library by a path, names folders of its own to find them in, or names a library to be loaded in its place or beside it (a filter, an auxiliary or an auditor) SHALL be refused, and so SHALL one whose table of what it loads cannot be read where the loader reads it. The web interface SHALL accept no code. Axis's own plugins in the file this build of Axis brought SHALL be approved again when the one before was, by what the loader loads of the file, so that a stripped file is approved too.

#### Scenario: The file changes
- **WHEN** an approved plugin's file is another one at the next start
- **THEN** it is not loaded, and waits for approval

#### Scenario: The file is exchanged between the check and the load
- **WHEN** a file is exchanged after it was hashed
- **THEN** what is loaded is what was hashed

#### Scenario: An old page
- **WHEN** an administrator approves from a page that shows another SHA-256 than the file now has
- **THEN** nothing is approved

#### Scenario: A library by its path
- **WHEN** a plugin's object names a library by a path, has RPATH, RUNPATH, a filter or an auxiliary library, or two tables of what it loads
- **THEN** it is not loaded, and its page says why

#### Scenario: A script its group can write
- **WHEN** a script, or its folder, is writable by its group, whichever group
- **THEN** it is not run, and its run says why

#### Scenario: An update of Axis
- **WHEN** one of Axis's own plugins was approved, and Axis is updated with a new file of it
- **THEN** it runs, approved as Axis's own; any other file of that name waits for approval

#### Scenario: Kubernetes
- **WHEN** the plugin folder is a ConfigMap, with its links and the pod's group
- **THEN** its files are read; a link that leads out of the folder is refused

#### Scenario: Who may
- **WHEN** a user who is not an administrator, or a request without the form's token, asks for any plugin page or action
- **THEN** it is refused, and nothing changes

### Requirement: Loading is tried in a child
Before an object is loaded into the daemon it SHALL be loaded in a child process. One that crashes or does not return there SHALL NOT be loaded.

#### Scenario: A constructor that crashes
- **WHEN** a plugin's constructor writes to address 0
- **THEN** the daemon goes on, and the plugin is not loaded

### Requirement: A plugin that failed stays out of use
A plugin that faulted, passed its deadline, or was being called when the process ended by a fault SHALL NOT be called again, at this start or a later one, until an administrator says so.

#### Scenario: A restart after a fault
- **WHEN** the daemon is restarted after a plugin faulted
- **THEN** the plugin is not loaded and its page says why

### Requirement: Events are told once they are true
An event SHALL be recorded in the transaction that made it true, only while an active plugin listens for it, and delivered at least once with the same id. A failure to record it SHALL NOT fail the change. Events of one thing SHALL be delivered to a plugin in order.

#### Scenario: A change that is rolled back
- **WHEN** a transaction that finished a download is rolled back
- **THEN** no event is recorded

#### Scenario: Nobody listens
- **WHEN** no active plugin listens for an event
- **THEN** no row is written

#### Scenario: The daemon is killed while it delivers
- **WHEN** the daemon is killed before a delivery is recorded as done
- **THEN** the event is delivered again with the same id

#### Scenario: A plugin that cannot take it
- **WHEN** a plugin does not deal with an event six times
- **THEN** it is parked, shown, and can be delivered again

### Requirement: A plugin makes Axis more careful, never less
A decision SHALL be asked for after Axis's own checks, with no database connection held. No answer of a plugin SHALL make Axis take what its own rules refused. A plugin's "yes" SHALL be no opinion: only an approval of `request.decide`, where an administrator lets plugins approve (off by default), SHALL approve a request. "Later" for a grab SHALL take no release below the one held back.

#### Scenario: A plugin that says yes to a request
- **WHEN** a plugin says yes, or approves while plugins may not approve
- **THEN** the request waits for a person as the account's switch says

#### Scenario: Later
- **WHEN** a plugin says later to the best release
- **THEN** nothing is grabbed, the title waits and needs no person, and it is searched again then

#### Scenario: A plugin that allows everything
- **WHEN** a quality profile rejects a release and a plugin says yes to every release
- **THEN** the release is not taken

#### Scenario: A name for a file
- **WHEN** a plugin gives a name that leads out of the folder, is empty, or has characters a name may not have
- **THEN** it is left out, and the naming rules' name is used

### Requirement: What guards a file holds
When a plugin that takes part in `import.decide`, `replace.before`, `purge.before` or `convert.before` is switched on and cannot answer, the action SHALL NOT be done, and SHALL be shown to a person, who can release it. A plugin with settings that name decision hooks SHALL take part in those alone of the ones it declares. A plugin that let a file be replaced SHALL NOT be asked again for that file in the same run, once the new file is in place. That SHALL hold while the plugin is being started anew, after Axis began to stop, and when plugins are not allowed at all. It SHALL be asked again right before the file is touched. A release, and a no that a person sets aside, SHALL be of one plugin and one thing. A release SHALL last a week. What is answered, or whose plugin is switched off, SHALL be held no more. Any other decision SHALL go on as if the plugin were not there.

#### Scenario: A replacement
- **WHEN** a plugin with `replace.before` crashes, hangs, answers what is no answer, or its file is gone
- **THEN** the original is the same file with the same bytes, nothing is in the recycle folder, and what waits is shown

#### Scenario: Protected while a copy or a check runs
- **WHEN** a plugin begins to say no after an import or a conversion began, before the file is replaced
- **THEN** the original is the same file

#### Scenario: Its settings are saved
- **WHEN** a plugin that says no is started anew while it is asked
- **THEN** the answer is never yes

#### Scenario: A change that cannot be stored
- **WHEN** the database refuses an approval, or a switching off
- **THEN** what the plugin guards stays guarded

#### Scenario: A deletion that is due
- **WHEN** thousands of files are held
- **THEN** one behind them that is not is deleted when it is due

#### Scenario: Run scripts for notifications alone
- **WHEN** Run scripts names no decision for a script, and cannot start
- **THEN** no import, conversion, replacement or purge waits for it

#### Scenario: A yes, then a no once the new file is in place
- **WHEN** a plugin lets an old file be replaced, and would say no after the new file is placed
- **THEN** the old file is retired, and one copy is in the library

#### Scenario: A plugin that judges releases
- **WHEN** it crashes
- **THEN** the search goes on without it

### Requirement: Scripts are contained
A script SHALL be a file of the scripts folder, chosen by name. It SHALL be run without a shell reading its arguments, in an empty folder of its own, with an environment of exactly the documented variables, a deadline after which it and everything it started are ended, and a cap on what it writes that is kept. Values of titles and releases SHALL NOT be part of any command.

#### Scenario: A title that is a command
- **WHEN** a title holds quotation marks, `$(...)`, line ends and a leading hyphen
- **THEN** the script gets it as it is, and nothing of it is run

#### Scenario: A child that stays behind
- **WHEN** a script starts a process in a session of its own and passes its deadline
- **THEN** that process is ended too

### Requirement: Kinds that plugins bring
A plugin MAY bring a kind of indexer, download client or details provider. What it answers SHALL be checked as what comes from outside is. A list that cannot be read SHALL take no download for gone. A plugin that fell silent on being given a release SHALL be taken to may have sent it, and the release SHALL NOT be sent again.

#### Scenario: A crash while a release is handed over
- **WHEN** the plugin crashes in `add`
- **THEN** the download's record stays, to be matched, and the same release is not sent a second time

#### Scenario: An address for an answer
- **WHEN** an indexer of a plugin answers with an address and no magnet link or file
- **THEN** nothing is fetched from it

### Requirement: The worker and the portal have nothing of it
`axis-worker` and `axis-portal` SHALL hold no symbol of plugins or of crispy.

#### Scenario: The link check
- **WHEN** `make check` runs
- **THEN** it fails if either program has such a symbol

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

### Requirement: What plugins start is confined
A script and a compile that plugins start SHALL run in the helper programs' sandbox with a profile of their own, and a trial load of a plugin under the probe profile. A script SHALL write only its home and the folders an administrator listed, and SHALL run with none only where the deployment allows unconfined scripts (`AXIS_PLUGINS_SCRIPTS_UNCONFINED`) and the plugin asks for it, which its runs SHALL say; where the deployment does not allow it, such a script SHALL NOT be run. What it may read and write by path SHALL hold only where the kernel has Landlock, and the page of the helper programs SHALL say whether it does.

#### Scenario: A confined script
- **WHEN** a script reads a file outside what it is given, writes there, or changes a file's times
- **THEN** it is refused, and it can reach the network

#### Scenario: An unconfined script
- **WHEN** the deployment allows unconfined scripts and the plugin asks for one
- **THEN** the script does what Axis's user may, and its run says unconfined

#### Scenario: Unconfined where the deployment does not allow it
- **WHEN** a plugin asks for an unconfined script and `AXIS_PLUGINS_SCRIPTS_UNCONFINED` is not true
- **THEN** the script is not run, and its run says why

### Requirement: A call that is given up acts no more
A call that passed its deadline, whose plugin was switched off or on since it began, or that runs while plugins are paused, SHALL be refused what it asks of Axis. Time a call waits for the database SHALL be given on top of its deadline, up to a limit, past which it SHALL be given up; it SHALL be taken out of service then unless it was waiting, at that moment, for one answer of the database that had taken 2 seconds or more.

#### Scenario: A call that writes late
- **WHEN** a call writes to its store after its deadline passed
- **THEN** nothing is written, and the log says so once

#### Scenario: A plugin that loops on the database
- **WHEN** a plugin asks the database again and again
- **THEN** it is taken out of service after its deadline and the database's allowance

#### Scenario: A database that stalls
- **WHEN** the database does not answer a plugin's request for longer than the call's deadline and allowance
- **THEN** the call is given up, and the plugin stays in service

### Requirement: A statement over many rows stays cheap
While a plugin listens, a statement that changes many rows SHALL write its events once for the statement, with no check of a key for each event, and nothing SHALL be written while a migration runs. A plugin SHALL be told only the events its settings name, where it has such settings.

#### Scenario: Fifty thousand films
- **WHEN** one plugin listens for title.edited and fifty thousand films are changed in one statement, on a connection whose first statement changed one film
- **THEN** it takes seconds, not minutes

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

### Requirement: A notice of a title's grab, download or import names its one thing
The events of grabs, of downloads other than `download.progress`, of imports and `file.linked` SHALL carry the episodes they are about in words such as `S05E03` and their count, the season when the episodes are of one, the path of the page in Axis where a person acts on the event, and whether a person asked for it. The page SHALL be the releases of the episode or of the season for a grab or a download of a series, the series at the season for an import of a series, the movie for a movie, and the import itself for an import that needs a person or waits. An event SHALL count as asked for by a person when it is of a release a person chose, of a manual search, of **Search now** of a movie or of one episode, of the search that adding a movie starts within 15 minutes of a person adding it (a movie placed for a request of the request portal included), or of an import a person asked for, overrode or assigned; **Search now** of a season or of a series SHALL NOT count, and neither SHALL the search that adding a series starts, whoever added it and however soon after. `download.failed` and `download.gone` SHALL say whether Axis puts the release on the blocklist and whether it looks for another, by the follow-up's own rules, and for a series how many aired, monitored episodes have no file; `download.failed` SHALL carry the kind of its reason. The Webhook notifier's line of such an event SHALL name the title, its year, the episodes, and for a grab or a download the release; SHALL say why in the plain words that the download layer recorded; SHALL say what Axis does about a failed download only when the event says so; and SHALL end with the absolute link when the address of Axis for links is set.

#### Scenario: An automatic download of one episode fails
- **WHEN** a download of S05E03 that Axis grabbed fails because the posting is incomplete
- **THEN** the line is "Download failed: The Lantern Keepers (2031) S05E03, The.Lantern.Keepers.S05E03.1080p.WEB-DL-GRP. The posting is incomplete on the Usenet servers: too many of its parts are missing, so it cannot be completed. Axis puts the release on the blocklist and looks for another one." and the link to the releases of that episode

#### Scenario: A release a person chose fails
- **WHEN** a download of a release that a person chose by hand fails
- **THEN** the line says that Axis puts the release on the blocklist and, as it was chosen by hand, does not look for another

#### Scenario: Search now of a season
- **WHEN** a release of **Search now** of a season fails
- **THEN** its event does not count as asked for by a person

#### Scenario: A person adds a movie or a series
- **WHEN** a release of the search that Axis starts when a person adds a movie fails within 15 minutes of the adding, and so does a release of the search that Axis starts when a person adds a series
- **THEN** the event of the movie counts as asked for by a person, and the event of the series does not

#### Scenario: An import of a season finishes
- **WHEN** an import of a series' season 5 finishes
- **THEN** its event links to the series at season 5, and an import of it that needs a person links to the import

### Requirement: The Webhook notifier groups repeated events by title
Each Webhook notifier destination SHALL have **Group repeated events**, **Off** or **By title**, with **By title** by default for a new destination and set by the upgrade on every destination in use, and a quiet time (5 minutes by default, 1 to 120) and a longest wait (30 minutes by default, 1 to 1440). With **By title**, the first event of a kind for a title that no person asked for, of a grab, a download, an import or `file.linked`, SHALL be sent at once, and the next ones of that kind for that title SHALL be held back and counted as taken. What is held SHALL be sent as one summary when no event of that kind came for the title for the quiet time, or at the longest wait after the first one held, also when no further event comes. A summary of one event SHALL be that event as it would have been sent. What is held SHALL be kept in the plugin's store and SHALL be sent after a restart. A destination SHALL hold the events of at most 100 titles and kinds at a time. What a person asked for, `attention.raised`, `attention.ended`, `import.needs-review`, `import.partial` and a test SHALL never be held. With **Off**, every event SHALL be sent at once, and what was held SHALL be sent at the next look. A summary SHALL say how many events of the kind came and for how many different episodes: an episode SHALL count once however many events name it, a run such as `S05E03-E04` SHALL count as its episodes and a season pack as the episodes of its season, and when the count cannot be told the summary SHALL leave it out rather than give a number that could be wrong; a window saved before the count existed SHALL still load, with the count unknown. The list of episodes SHALL name at most 10, then say truly how many more ("and N more"), or "and more than N more" when there were more than the summary keeps. A JSON destination SHALL get a summary as one event named `summary`, whose fields say which event it stands for, the title, how many, when the first and the last came, the kinds of failure, the episodes, `episode_count` (the count of different episodes, left out when it is not known), the season, the episodes still missing, the title's page and the line; a single event SHALL keep its fields. The Notices page SHALL show the three settings on a destination's form, refuse a value out of bounds in plain words with nothing saved, and say how each destination groups.

#### Scenario: Fifteen failures of one series
- **WHEN** fifteen automatic downloads of one series fail within a few minutes, for a destination that groups by title
- **THEN** the first is sent at once, the others are held, and once the series has been quiet for the quiet time one summary says how many more failed, for which reasons, what Axis does, which episodes, and how many still have no file, with a link to the series at the season

#### Scenario: A person adds series with many episodes
- **WHEN** a person adds five series with hundreds of episodes, and the downloads of Axis's searches for them fail one after the other, for a destination that groups by title
- **THEN** the first failure of each series is sent at once and the others of that series are held and sent as summaries

#### Scenario: A title that is never quiet
- **WHEN** failures of one series keep coming every four minutes with a quiet time of five
- **THEN** the summary is sent at the longest wait after the first one held

#### Scenario: One held event
- **WHEN** a window holds one event when it is due
- **THEN** that event is sent as its own line

#### Scenario: A person's grab
- **WHEN** several releases that a person chose fail for one title
- **THEN** each is sent at once, on its own

#### Scenario: A restart
- **WHEN** Axis stops while events are held, and starts again after the quiet time
- **THEN** the summary is sent soon after the start

#### Scenario: Off
- **WHEN** a destination is set to **Off**
- **THEN** every event is sent to it at once, and what it held is sent at the next look

#### Scenario: Needs attention
- **WHEN** a notice of one title appears, ends and appears again, and an import of it needs a person
- **THEN** each is sent at once

#### Scenario: Many failures of few episodes
- **WHEN** 75 automatic downloads of 10 episodes of one series fail, for a destination that groups by title
- **THEN** the summary says "74 more downloads failed for 10 episodes", and a JSON destination gets `episode_count` 10

### Requirement: A plugin can do work at intervals
A plugin's description SHALL be able to name a `tick` function, appended to the interface without raising its version. Axis SHALL call it about every 30 seconds while the plugin is active, and once soon after it starts, with the time of the call, one at a time for each plugin and within its event deadline, and SHALL NOT call it while plugins are paused or Axis stops. A plugin built before it SHALL have none and SHALL not be called. A tick that returns `FALSE` SHALL be written in the log, and the next SHALL come as ever.

#### Scenario: A plugin built before
- **WHEN** a plugin built against the header before `tick` is loaded
- **THEN** it is loaded as before and no tick is called for it

#### Scenario: Held events with no further event
- **WHEN** the Webhook notifier holds events and no further event comes
- **THEN** its tick sends them when they are due

