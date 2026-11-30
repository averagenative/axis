## MODIFIED Requirements

### Requirement: The run pauses itself for a person
A running run SHALL pause itself, saying why, when the encoder of a worker crashed on one of its files (the worker paused itself), when the player check stops saying safe for a library or the revision cannot replace any more, and, with trials, when the revision was proven meanwhile; the file it was asking for SHALL stay in the list. A standing run that waits for new files SHALL pause itself, saying why, when its revision cannot replace any more. A run paused because its revision cannot replace any more SHALL be said under Needs attention as one that a new run with the current version takes over, not one to resume.

#### Scenario: An encoder crash pauses the run
- **WHEN** a worker paused itself after its encoder crashed on a file of the run
- **THEN** the run pauses, naming the worker, the file and what the worker said, and asks for nothing more

#### Scenario: The player check stops saying safe
- **WHEN** a run replacing originals asks for a file of a library whose verdict is no longer safe
- **THEN** the request is refused by that gate, the run pauses with the gate's words, and the file waits in the list

#### Scenario: A standing run's version stops being proven
- **WHEN** a standing run waits for new files and its revision is no longer proven
- **THEN** it pauses itself saying to make a new standing run with the current version, and Needs attention says that a new run takes over

### Requirement: The run waits by itself
A running run SHALL ask for nothing and SHALL say why while conversion work is held after the daemon started, while storage is read-only, while no suitable worker is connected (heard from in the last minute, not paused, not revoked, of the daemon's protocol, with a volume proved), and outside its hours; it SHALL go on by itself when the condition clears. It SHALL never have this server convert or check in a worker's place. The files of a run in flight SHALL be recorded as they end while it waits. While conversion work is held, a standing run that waits for new files SHALL count among the work that waits, and a file added to it SHALL be asked for only once a person resumed conversion work.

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
- **THEN** the notice of held work counts the run, the run is running and waits saying why, and asks for the file once a person resumes conversion work

## ADDED Requirements

### Requirement: A standing run takes the files that arrive later
A person SHALL be able to plan a run standing, off by default, only with a profile revision that is proven and its profile's current one; any other SHALL be refused, saying why. A standing run SHALL be started replacing originals only. It SHALL be listed, reviewed and started as any run; when every file of its list within its caps is settled, it SHALL wait for new files (idle) instead of finishing, asking for nothing; and the files that arrive in its scope afterwards, imported or found by a scan, SHALL be added to its list once each has settled, decided by the code that made the list (its reasons, its estimates corrected from results, its minimum saving), and asked for through the same request and gates as any file. The daemon SHALL look for them every 15 minutes and when an import has placed files, never inside an import's transaction. A file SHALL be decided once: a file listed, left out with a reason, or taken out by a person SHALL not be looked at again; a file remembered as converted or not worth it with the revision SHALL be left out for that. A file kept by hand SHALL be left out of the files added later, whatever the run's choice about kept files. When files are added to an idle run and no other run is running, the run SHALL go on by itself; otherwise it SHALL wait until none is. A standing run SHALL respect its files at once, its caps (which count the files added later), its time budget and its hours as any run, and SHALL finish when a cap is reached or its time budget is used up. Pausing, resuming and cancelling SHALL work as for any run. A person SHALL be able to switch standing off on a run that is not over; the run SHALL then take no new file and end when its list is done (at once when it waits for new files). Standing SHALL never be switched on afterwards. Every run made before standing runs SHALL not stand.

#### Scenario: A movie that arrives later is converted
- **WHEN** a standing run of the movie folders has converted its list, and a movie is found a day and more after it arrived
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

#### Scenario: Switched off while it waits
- **WHEN** standing is switched off on a run that waits for new files
- **THEN** it finishes, saying who switched it off, and takes no new file

### Requirement: New files settle first
A file that arrived in a standing run's scope SHALL NOT be decided while its import is open (waiting, running or blocked), while another open import's decision replaces it, while a file its import replaced is in the recycle folder, while a rename of it by hand is not recorded, while another conversion of it is in flight, before it is probed (or while its probe is stale), before identification has looked at it when it is in a TV folder, or sooner than the setting "Before a standing run takes a new file, wait" (a day by default) after it was indexed, its content last changed, or it was linked; it SHALL be counted as waiting, and decided when that is over. An import that ended partly imported SHALL be over for the files it placed.

#### Scenario: The quiet period
- **WHEN** a movie is found 23 hours after a standing run was started, and again 25 hours after
- **THEN** the first look counts it as waiting for its quiet period and says when it may be taken, and the second adds it

#### Scenario: An open import and a recycled duplicate
- **WHEN** four files past their quiet period wait for their running import, for a replaced file in the recycle folder, for a rename by hand, and for a waiting import that would replace it
- **THEN** none is added, the run says four wait for something else, and each is added once that is over

#### Scenario: A TV file before identification
- **WHEN** an episode arrives in a TV folder of a standing TV run and identification has not looked at it
- **THEN** it waits, and once linked to a series of the list it is added to that series

### Requirement: Where a new file goes
A file added to a standing run SHALL take the place after every file of the list. A file of a series in the list SHALL join that series, after its files, and SHALL be taken out with it when the series was taken out; the other files SHALL make new movies and series after those of the list, ranked among themselves in the run's order, ties broken by the unit's key. The places SHALL be stored, so that the order holds across a restart. Each file added later SHALL say when it was added.

#### Scenario: After every file
- **WHEN** four movies arrive and settle in a standing run whose list held one
- **THEN** they come after it, the largest saving first, and the run asks for them in that order

### Requirement: One standing run for each kind of library folder
A standing run SHALL claim the kinds of library folder its scope reaches (movie for the movie folders, TV for the TV folders or a series, the kinds of the folders chosen), and at most one standing run that is not over (being listed, ready, running, waiting for new files or paused) SHALL claim each kind; another SHALL be refused, naming the run that holds the kind, and the database SHALL refuse such a run whatever writes it. A run that finished, was cancelled, or whose standing was switched off SHALL claim nothing. An ordinary run SHALL be allowed beside a standing run.

#### Scenario: Overlapping standing runs
- **WHEN** a standing run of every movie folder exists and a standing run of the movie folder chosen, or of both folders, is planned
- **THEN** each is refused, and a standing run of the TV folders and an ordinary run of the movie folders are made

#### Scenario: The database holds it
- **WHEN** a second live standing run claiming movies is written to the database directly
- **THEN** the database refuses it

### Requirement: A standing run's page
A standing run's page SHALL say that it stands and what that means, with the quiet period; once it is waiting for new files, that it waits and asks for nothing, or that its new files wait for another run; when it last looked for new files, how many it added, how many wait for their quiet period (and when the first may be taken) and how many for something else; and how many files it took since its list was made and how many of those were converted. A run whose standing was switched off SHALL say who switched it off and when. A standing run ready to start SHALL offer replacing originals only, and SHALL offer switching standing off. The list of runs SHALL mark standing runs. These SHALL be read by the statements the page reads anyway.

#### Scenario: Waiting for new files
- **WHEN** a standing run has converted its list and a movie that arrived waits for its quiet period
- **THEN** its page says it waits for new files, when it last looked, that none was added and one waits for its quiet period with the time the first can be taken, and the page costs at most 16 statements
