## ADDED Requirements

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
What a plugin sends through the daemon SHALL have a purpose and a traffic of its own in the HTTP client. Only download code and the plugins' host SHALL be able to make a `POST`. Its redirects SHALL NOT be followed to another origin, and its address, header and answer SHALL be in no log.

#### Scenario: A webhook that redirects
- **WHEN** a webhook's server redirects to another host
- **THEN** nothing is sent there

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
