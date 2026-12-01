## MODIFIED Requirements

### Requirement: The run pauses itself for a person
A running run SHALL pause itself, saying why, when the encoder of a worker crashed on one of its files (the worker paused itself), when the player check stops saying safe for a library or the revision cannot replace any more, and, with trials, when the revision was proven meanwhile; the file it was asking for SHALL stay in the list. A standing run that waits for new files SHALL pause itself, saying why, when its revision cannot replace any more: not proven any more, not its profile's current version, or its profile archived. A run paused because its revision cannot replace any more SHALL be said under Needs attention as one that resuming does not help, and for which a new run with the current version is made.

#### Scenario: An encoder crash pauses the run
- **WHEN** a worker paused itself after its encoder crashed on a file of the run
- **THEN** the run pauses, naming the worker, the file and what the worker said, and asks for nothing more

#### Scenario: The player check stops saying safe
- **WHEN** a run replacing originals asks for a file of a library whose verdict is no longer safe
- **THEN** the request is refused by that gate, the run pauses with the gate's words, and the file waits in the list

#### Scenario: A standing run's version cannot replace any more
- **WHEN** a standing run waits for new files and its revision is no longer proven, a new version of its profile is made, or its profile is archived
- **THEN** it pauses itself saying to cancel it (or switch its standing off) and then make a new standing run with the current version, and Needs attention says that resuming does not help

### Requirement: The run waits by itself
A running run SHALL ask for nothing and SHALL say why while conversion work is held after the daemon started, while storage is read-only, while no suitable worker is connected (heard from in the last minute, not paused, not revoked, of the daemon's protocol, with a volume proved), and outside its hours; it SHALL go on by itself when the condition clears. It SHALL never have this server convert or check in a worker's place. The files of a run in flight SHALL be recorded as they end while it waits. A standing run with nothing in flight that waits for any of these, for its disks, or for its files to settle SHALL wait idle, holding no place, and SHALL say why. While conversion work is held, a standing run with files to convert SHALL count among the work that waits, and one that waits for new files with nothing to convert SHALL NOT.

#### Scenario: No worker, no request
- **WHEN** no worker is connected, or the one connected is paused
- **THEN** the run asks for nothing and says that it waits for a worker, and asks once one is connected

#### Scenario: Read-only storage holds the run, by itself
- **WHEN** storage is read-only
- **THEN** the run waits and says so, and asks once it is not

#### Scenario: A restart holds the run
- **WHEN** the daemon starts again with a file of a running run in flight and conversion work held
- **THEN** the run asks for nothing and says why, records the file in flight when it ends, and goes on once a person resumes conversion work

#### Scenario: A restart holds a standing run
- **WHEN** the daemon starts again with conversion work held, a standing run waiting for new files, and a new file is added to its list
- **THEN** the notice of held work counts the run only once the file is added, the run stays idle and says why, and it runs and asks for the file once a person resumes conversion work

## ADDED Requirements

### Requirement: A standing run takes the files that arrive later
A person SHALL be able to plan a run standing, off by default, only with a profile revision that is proven and its profile's current one; any other SHALL be refused, saying why. A standing run SHALL be started replacing originals only. It SHALL be listed, reviewed and started as any run; when every file of its list within its caps is settled, it SHALL wait for new files (idle) instead of finishing, asking for nothing; and the files that arrive afterwards in the library folders it covers, imported or found by a scan, SHALL be added to its list once each has settled, decided by the code that made the list (its reasons, its estimates corrected from results, its minimum saving), and asked for through the same request and gates as any file. The daemon SHALL look for them every 15 minutes and when an import has placed files, never inside an import's transaction. A file SHALL be decided once: a file listed, left out with a reason, or taken out by a person SHALL not be looked at again, except a file the run left out as pinned after its list was made, which SHALL be looked at again once its other links are gone. A file remembered as converted or not worth it with the revision SHALL be left out for that. A file kept by hand SHALL be left out of the files added later, whatever the run's choice about kept files. A standing run SHALL respect its files at once, its caps (which count the files added later), its time budget and its hours as any run. It SHALL finish when a cap is reached and nothing within its caps waits or is in flight, or when its time budget is used up; it SHALL NOT finish while a file within its caps waits. Pausing, resuming and cancelling SHALL work as for any run; a paused standing run SHALL take no new file until it is resumed. A person SHALL be able to switch standing off on a run that is not over; the run SHALL then take no new file, convert the files that wait in its list within its caps, and end when its list is done (at once when it waits with nothing left). Standing SHALL never be switched on afterwards, and adding the files Axis keeps to a standing run that ended SHALL be refused, saying why. Every run made before standing runs SHALL not stand.

#### Scenario: A movie that arrives later is converted
- **WHEN** a standing run of the movie folders has converted its list, and a movie is found two days and more after it arrived
- **THEN** it is added after every file of the list, the run goes on and asks for it as a replacement, and then waits for new files again

#### Scenario: Idle costs almost nothing
- **WHEN** a standing run waits for new files and no file arrived
- **THEN** looking for new files is one statement, the step reads what it reads with no run at all, and nothing is asked of a worker

#### Scenario: Refused without a proven version
- **WHEN** a standing run is planned with a locked revision
- **THEN** it is refused, saying that only a run with a proven version can stand

#### Scenario: No trials
- **WHEN** a standing run that is ready is started with trials
- **THEN** it is refused, saying to start it replacing originals or to switch standing off

#### Scenario: Decided once
- **WHEN** files arrive that are remembered as converted with the revision, kept by hand, or added and then taken out by a person
- **THEN** the first two are left out for their reasons, the third stays taken out, and looking again adds none of them

#### Scenario: A pinned file is looked at again
- **WHEN** a new file with another hard link is probed and left out as pinned, and a scan later finds its other link gone
- **THEN** the next look takes it; a pinned file not probed yet waits for its probe instead of being left out

#### Scenario: Caps reached by files added later
- **WHEN** a standing run capped at two files waits beside another run, and a look adds two files and reaches its cap
- **THEN** later looks do not finish it while the file within its cap waits; once the other run stops it converts that file and then ends, saying its caps are reached

#### Scenario: Switched off with files waiting
- **WHEN** standing is switched off on a run that waits beside another run with a file in its list
- **THEN** it takes no new file, converts that file once it can, and ends with its list

#### Scenario: Switched off with nothing left
- **WHEN** standing is switched off on a run that waits for new files with nothing left within its caps
- **THEN** it finishes, saying who switched it off, and takes no new file

#### Scenario: An ended standing run stays ended
- **WHEN** a person adds the files Axis keeps to a standing run that ended by its caps, beside a standing run planned since
- **THEN** it is refused with a sentence, not the database's refusal, and the run stays finished

### Requirement: A standing run covers the library folders it was planned with
A standing run SHALL store the library folders its scope reached when it was planned, and its list and the files it takes later SHALL come from those folders only. A library folder of a kind it claims that was added afterwards SHALL NOT be read by it, and its page SHALL name such a folder as one it does not cover, saying that a new run is planned for it.

#### Scenario: A folder added later
- **WHEN** a movie library folder is added after a standing run of every movie folder was planned, and a movie arrives in it and one in the folder the run covers
- **THEN** only the second is added, the first is neither listed nor left out, and the run's page names the new folder as one it does not cover

### Requirement: Many files at once wait for a person
When one look of a standing run would add more files to its list than the setting "Hold new files for a person when more arrive at once than" (`convert.run_pickup_limit`, 100 by default, 0 for no limit), it SHALL add them and hold the run: the run SHALL be paused (code "added"), SHALL convert none of its files, SHALL take no further new file, and SHALL say "N new files were found at once; read the list before they are converted" on its page and under Needs attention. Its page SHALL list those files, each with Take out, and SHALL offer one button, an administrator's and sent with the form's token, that confirms them; resuming SHALL be refused. Once confirmed, or once every one of them is taken out, the run SHALL go on as a standing run that waits until it can convert them, and each confirmed file SHALL be replaced on that person's confirmation. A look that adds no more than the limit SHALL hold nothing.

#### Scenario: Held, then confirmed
- **WHEN** the limit is 2 and a look adds three files
- **THEN** the run is held, asks for nothing, refuses Resume and takes no new file; one taken out leaves it held; an administrator's confirmation lets it go on, and the files are asked for in the confirming person's name

#### Scenario: Every held file taken out
- **WHEN** a held run's files are all taken out
- **THEN** nothing is left to read, and the run goes on

#### Scenario: Not a viewer's
- **WHEN** a viewer, or a request without the form's token, confirms a held run's files
- **THEN** it is refused, and the run stays held

### Requirement: A standing run never holds a person's place
A standing run waiting for new files SHALL be made running by the step only when it can convert a file now: nothing holds conversion work, storage is not read-only, it is within its hours, a worker is connected, and a file that waits within its caps (and is not waiting to settle) is on a disk that is online, proved by a connected worker and above its free-space floor. Otherwise it SHALL stay idle and say why. A person's start or resume of another run SHALL take the place of a standing run that is running but has nothing in flight, which SHALL wait again, idle. A start that meets the step making a standing run running at the same moment SHALL be refused with a plain sentence, never the database's error.

#### Scenario: Outside its hours
- **WHEN** a standing run waits with a file added outside its hours
- **THEN** the step leaves it idle, never making it running, it says it waits for its hours, and a person starts another run meanwhile

#### Scenario: No worker, or its disk away
- **WHEN** a standing run waits with a file added and no worker is connected, or the file's disk is offline
- **THEN** the step leaves it idle and it says why

#### Scenario: A person's start takes the place
- **WHEN** a standing run is running with nothing in flight and a person starts another run
- **THEN** the other run starts, and the standing run waits again

#### Scenario: Started at the same moment
- **WHEN** the step makes a standing run running at the moment a person starts another run
- **THEN** the person is told plainly that another run started at the same moment, and the run they started stays ready

### Requirement: New files settle first
A file that arrived in a standing run's scope SHALL NOT be decided while its import is open (waiting, running or blocked), while another open import's decision replaces it, while a file its import replaced is in the recycle folder, while a rename of it by hand is not recorded, while another conversion of it is in flight, before it is probed (or while its probe is stale), before identification has looked at it when it is in a TV folder, or sooner than the setting "Before a standing run takes a new file, wait" (two days by default, as long as Axis keeps a file an import replaced, so that the two agree) after it was indexed, its content last changed, or it was linked; it SHALL be counted as waiting, and decided when that is over. A pinned file SHALL be judged once its probe is there. A run of one series SHALL count as waiting only the files identification has not looked at in that series' folders. An import that ended partly imported SHALL be over for the files it placed. The same rules SHALL be checked again in the transaction that hands a file of a run that stands, or stood, to a worker: a file added later that no longer passes, and a file of the first list for what happened to it since the list was made, SHALL go back to waiting, saying why, and SHALL be asked for again later.

#### Scenario: The quiet period
- **WHEN** a movie is found 47 hours after it arrived, and again 49 hours after
- **THEN** the first look counts it as waiting for its quiet period and says when it may be taken, and the second adds it

#### Scenario: An open import and a recycled duplicate
- **WHEN** four files past their quiet period wait for their running import, for a replaced file in the recycle folder, for a rename by hand, and for a waiting import that would replace it
- **THEN** none is added, the run says four wait for something else, and each is added once that is over

#### Scenario: A TV file before identification
- **WHEN** an episode arrives in a TV folder of a standing TV run and identification has not looked at it
- **THEN** it waits, and once linked to a series of the list it is added to that series

#### Scenario: Another series' episode
- **WHEN** a standing run of one series looks while an episode of another series and one of its own wait for identification
- **THEN** it counts only its own as waiting, and its mark is not held below the other

#### Scenario: Replaced before its turn
- **WHEN** a file the run added waits, and an import replaces it under the same name with the old file in the recycle folder before the run asks for it
- **THEN** the run does not ask for it: the file waits saying why, the run waits idle, and it is asked for once the old file has left the recycle folder and the quiet period is over

### Requirement: Where a new file goes
A file added to a standing run SHALL take the place after every file of the list. A file of a series in the list SHALL join that series, after its files, and SHALL be taken out with it when the series was taken out; a file of a movie a person took out of the list (its unit or a file of it) SHALL be taken out too; the other files SHALL make new movies and series after those of the list, ranked among themselves in the run's order, ties broken by the unit's key. The places SHALL be stored, so that the order holds across a restart. Each file added later SHALL say when it was added.

#### Scenario: After every file
- **WHEN** four movies arrive and settle in a standing run whose list held one
- **THEN** they come after it, the largest saving first, and the run asks for them in that order

#### Scenario: A movie taken out stays out
- **WHEN** a person took a movie out of a standing run's list, and another file of the same movie arrives later
- **THEN** it is added taken out, and the run asks for nothing

### Requirement: One standing run for each kind of library folder
A standing run SHALL claim the kinds of library folder its scope reaches (movie for the movie folders, TV for the TV folders or a series, the kinds of the folders chosen), and at most one standing run that is not over (being listed, ready, running, waiting for new files or paused) SHALL claim each kind; another SHALL be refused, naming the run that holds the kind, and the database SHALL refuse such a run whatever writes it. A standing run planned at the same moment as another SHALL be refused with a sentence. A run that finished, was cancelled, or whose standing was switched off SHALL claim nothing. An ordinary run SHALL be allowed beside a standing run.

#### Scenario: Overlapping standing runs
- **WHEN** a standing run of every movie folder exists and a standing run of the movie folder chosen, or of both folders, is planned
- **THEN** each is refused, and a standing run of the TV folders and an ordinary run of the movie folders are made

#### Scenario: The database holds it
- **WHEN** a second live standing run claiming movies is written to the database directly
- **THEN** the database refuses it

#### Scenario: Planned at the same moment
- **WHEN** another standing run of the movie folders is written between a plan's check and its own row
- **THEN** the plan is refused with a sentence, not the database's error

### Requirement: A standing run's page
A standing run's page SHALL say that it stands and what that means, with the quiet period; once it is waiting for new files, that it waits and asks for nothing; with files waiting, how many and why it does not convert them now (another run is running, or what it waits for); when it last looked for new files, how many it added, how many wait for their quiet period (and when the first may be taken) and how many for something else; how many files it took since its list was made and how many of those were converted; and the library folders of its kinds it does not cover. A file that waits to settle after its turn came SHALL say why and when it is asked for again. A run whose standing was switched off SHALL say who switched it off and when. A standing run ready to start SHALL offer replacing originals only, and SHALL offer switching standing off, saying that the files that wait in its list are still converted. The list of runs SHALL mark standing runs. These SHALL be read by the statements the page reads anyway, and the files of a held run by one more.

#### Scenario: Waiting for new files
- **WHEN** a standing run has converted its list and a movie that arrived waits for its quiet period
- **THEN** its page says it waits for new files, when it last looked, that none was added and one waits for its quiet period with the time the first can be taken, and the page costs at most 16 statements
