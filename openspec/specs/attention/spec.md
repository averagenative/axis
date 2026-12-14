# attention Specification

## Purpose
Define the notices that tell an administrator what needs a person: worked out from the state that exists and never stored, in three levels, shown by a bell in the header, on the "Needs attention" page and on the dashboard, and dismissed by each user until the thing happens again.
## Requirements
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

### Requirement: A notice says what waits, why, and where to deal with it
Each notice SHALL be one sentence in plain words that says what is waiting and why, SHALL say since when where that is known, and SHALL link to the page where a person deals with it, naming that page. Many things of one kind MAY be one notice with their number. A count of one SHALL read in the singular.

#### Scenario: A disk
- **WHEN** the disk named Attic has been offline for 25 minutes because its path is not mounted
- **THEN** its notice says the disk Attic has been offline for 25 minutes and that its path is not mounted, and links to that disk's page

#### Scenario: Several of a kind
- **WHEN** three imports are blocked
- **THEN** one notice says 3 imports are blocked and links to the Imports page

#### Scenario: One of a kind
- **WHEN** one import is blocked
- **THEN** the notice reads "1 import is blocked" with the rest of its sentence in the singular

### Requirement: Three levels, the most serious first
Every notice SHALL have one of three levels, named on the page in plain words: "Not working" (something is broken and media cannot arrive or be stored until it is mended), "Waiting for you" (Axis stopped where only a person can decide), and "Worth a look" (something is degraded and the rest still works). The page SHALL list the notices by level in that order, and within a level the newest first.

#### Scenario: Order
- **WHEN** a download client is not working, two imports are blocked and one of three indexers is failing
- **THEN** the page lists the client under "Not working", then the imports under "Waiting for you", then the indexer under "Worth a look"

#### Scenario: A level can rise
- **WHEN** the only switched-on indexer that still worked fails as well
- **THEN** the indexers' notices are listed under "Not working"

### Requirement: No notice for what mends itself or is only progress
A state SHALL become a notice only when a person can do something about it, when Axis is not about to mend it, and when its cause has no notice of its own. A state that only a person ends SHALL be a notice at once. A state Axis keeps retrying SHALL be a notice only after its wait: a disk offline for 10 minutes; a download client not answering or failing for 30 minutes; an indexer not answering or failing for 30 minutes, and on a contact made at least 30 minutes after the first one that found it so; the time alone SHALL NOT make an indexer's notice. A wait SHALL count from when the thing stopped working, not from the last change of why (a client that stops answering and then answers with errors is one outage); it SHALL begin again when a client or an indexer is switched on; and a disk SHALL be judged only once the running daemon has checked it. A state that ends by a timer of its own (an indexer asked to wait, an allowance used up, a back-off, a stalled download) SHALL NOT be a notice; files that were not found are the one exception (see "The further notices"). Work that is running, queued or done SHALL NOT be a notice.

#### Scenario: A short outage
- **WHEN** a disk is offline for 3 minutes and then found again
- **THEN** no notice was shown for it and the count did not change

#### Scenario: The reason changes
- **WHEN** a download client has not answered for 25 minutes and then answers with errors for 10 more
- **THEN** its notice is shown, and says 35 minutes

#### Scenario: A disk the daemon has not checked
- **WHEN** the daemon starts and a disk's record says it has been offline for three hours
- **THEN** there is no notice about it until the daemon's own check has found it offline

#### Scenario: Switched on again
- **WHEN** an indexer that was failing is switched off for a day and switched on
- **THEN** it has no notice until a contact made at least 30 minutes after it was switched on finds it failing

#### Scenario: One search during a restart
- **WHEN** the contacts of one search find an indexer not answering while its container restarts, and nothing else contacts it for 40 minutes
- **THEN** it has no notice

#### Scenario: Still not answering when asked again
- **WHEN** an indexer is found not answering, and Axis asks it again 40 minutes later and it still does not answer
- **THEN** its notice is shown, and says 40 minutes

#### Scenario: A refused key
- **WHEN** a download client refuses the password Axis has
- **THEN** its notice is shown at the next reading, without a wait

#### Scenario: An allowance used up
- **WHEN** an indexer's daily allowance is used up
- **THEN** there is no notice: the allowance comes back by itself

#### Scenario: A consequence
- **WHEN** ten movies cannot be searched for because no indexer works, and the indexer has its notice
- **THEN** those ten movies are not counted in the notice about movies that need attention

### Requirement: The first notices
The page SHALL have notices for: a disk offline or not recognised at its path; imports blocked or partly done; movies that need attention and series that need attention, counted for the reasons a person must act on (every acceptable release failed, the profile rejected what was found, no destination, a profile that cannot be used, a download left at its client, a record that could not be read); a download client not working; an indexer not working; a details provider that refused its key; and movies or series migrated from Radarr or Sonarr that Axis would search for once searching is started: a monitored movie without a file, a series with a monitored episode without a file. A migrated title that has its file SHALL NOT be counted. A notice of a module that is switched off SHALL NOT be shown.

#### Scenario: A migration that waits
- **WHEN** a migration from Radarr brought 12 monitored movies that have no file and "Start searching" was not selected
- **THEN** a notice under "Waiting for you" says 12 movies migrated from Radarr have no file and that Axis does not search for them until searching is started, and links to that migration's page

#### Scenario: Migrated titles that have their files
- **WHEN** a migration from Radarr brought movies that all have their files, which are kept, and "Start searching" was not selected
- **THEN** there is no notice about the migration: starting searching would change nothing for them

#### Scenario: A release only a person can grab
- **WHEN** the only release found for an episode is one no search takes by itself, so the episode needs attention because the profile rejected what was found
- **THEN** its series is counted in the notice about releases that wait for a person (see "Releases that wait for a person have their own notice"), which links to TV's Wanted page, and not among the series that need attention

#### Scenario: A module switched off
- **WHEN** the TV module is switched off
- **THEN** no notice about series is shown or counted

### Requirement: The further notices
Beside the first notices, the page SHALL have notices for: a disk with less free space than the setting says (a share of its size; 0 for never), a disk mounted read-only while Axis may write, and a disk whose marker could not be written; imports that wait because Read-only storage is on; finished downloads that cannot be imported, whatever the cause; files left in the download folders and never imported; an indexer Axis holds because its pages changed or it answers with a browser challenge; movies and series folders found in the library that wait for a person to say which title they are, and links Axis made by itself and is no longer sure of; files Axis could not read, files that were not found, and library folders of which a scan has ended and none ever ended complete; a media server whose connection checks fail; workers paused after a crash, refused for their version, or not heard from; conversion runs that are paused, or ready and not started; jobs of work that failed for good and are still kept as failed; YouTube downloads that failed; and movies and episodes with more than one file. Each SHALL follow the rule against noise: at once when only a person ends it; after its wait when Axis keeps trying or the state usually ends by itself (a media server unreached for 30 minutes and on a second failed check; a worker not heard from for 10 minutes beyond the Workers page's own rule, and for no more than a day; a finished download that cannot be imported, 10 minutes after it finished; a conversion run that is ready, 10 minutes after its list was finished); and not at all for what is only a consequence of another notice. Files that were not found SHALL be a notice at once, although the index drops them by itself after its keeping time, so that a person can act while they are still listed. The imports that wait for Read-only storage SHALL be one thing however many wait, so that a dismissal of it holds while more arrive. The notice about finished downloads SHALL name no cause and SHALL link to the page that shows each download's reason. The notice about failed jobs SHALL count exactly the jobs its link lists. A notice about an indexer Axis holds SHALL last until a contact with the indexer works, and SHALL be "Not working" when no other switched-on indexer can be searched.

#### Scenario: A disk that is almost full
- **WHEN** the setting is 5 and the disk Attic has less than 5 percent of its size free
- **THEN** a notice under "Worth a look" says the disk Attic is almost full, with its free space and its size, and links to that disk's page

#### Scenario: Never told
- **WHEN** the setting is 0
- **THEN** no disk has a notice for being almost full

#### Scenario: Imports that wait for Read-only storage
- **WHEN** Read-only storage is on and two imports wait for it
- **THEN** one notice under "Waiting for you" says 2 imports wait because Read-only storage is on, and links to the storage settings

#### Scenario: Dismissed while more arrive
- **WHEN** an administrator dismisses that notice and a third import waits for Read-only storage
- **THEN** the notice stays dismissed

#### Scenario: Finished downloads that cannot be imported
- **WHEN** a download finished at the client Harbor 11 minutes ago and Axis cannot find it where the client says it is
- **THEN** a notice under "Waiting for you" says 1 finished download at Harbor cannot be imported yet, names no title, no path and no cause, and links to the Downloads page

#### Scenario: A client still moving the file
- **WHEN** a download finished at the client 3 minutes ago and cannot be found yet
- **THEN** it has no notice

#### Scenario: A disk is away
- **WHEN** such a download has a notice, an administrator dismissed it, and a disk goes offline and comes back
- **THEN** the notice is as it was throughout, and is still dismissed when the disk is back

#### Scenario: An indexer Axis holds
- **WHEN** the pages of an indexer run from a site definition no longer look as the definition expects, and another indexer answers
- **THEN** a notice under "Worth a look" says so at the next reading, without a wait or a second contact, and the indexer has no notice for failing beside it

#### Scenario: Nothing else can be searched
- **WHEN** an indexer is held and every other switched-on indexer is held, not answering, refused or failing
- **THEN** its notice is under "Not working" and says nothing can be searched for

#### Scenario: The hold's time has passed
- **WHEN** an indexer was held for a browser challenge, its notice was dismissed, and the hold's hour passes before the next search asks the indexer and holds it again
- **THEN** the notice is there throughout, and stays dismissed

#### Scenario: A contact works
- **WHEN** a held indexer answers a search properly
- **THEN** its notice is gone at the next reading

#### Scenario: A worker that restarts
- **WHEN** a worker is not heard from for two minutes and then registers again
- **THEN** no notice was shown for it

#### Scenario: A silent worker
- **WHEN** the worker garage was last heard from 36 minutes ago and Axis has been running for more than 10 minutes
- **THEN** a notice under "Worth a look" says the worker garage has not been heard from for 36 minutes

#### Scenario: Axis has just started
- **WHEN** Axis started less than 10 minutes ago and a worker was last heard from before the start
- **THEN** the worker has no notice yet, and a notice about silent workers that was dismissed before the start is still dismissed

#### Scenario: A worker switched off
- **WHEN** a worker was last heard from two days ago
- **THEN** it has no notice

#### Scenario: A refused worker
- **WHEN** a worker is refused for its version and was last heard from 36 minutes ago
- **THEN** it has the notice about refused workers and is not counted among the silent ones

#### Scenario: A run just planned
- **WHEN** a conversion run's list was finished 2 minutes ago and the run was not started
- **THEN** it has no notice; 10 minutes after its list was finished it has one under "Worth a look"

#### Scenario: Old failures
- **WHEN** three jobs of work are failed for good, one of them for nine days
- **THEN** the notice says 3 jobs, and the list its link opens has those 3 jobs

#### Scenario: A folder Axis is only now reading
- **WHEN** a library folder was added and its first scan has not ended
- **THEN** it has no notice

#### Scenario: A folder on a disk that is away
- **WHEN** a library folder was never completely scanned and its disk is offline
- **THEN** the folder has no notice of its own

#### Scenario: Scanned again
- **WHEN** a library folder has the notice, an administrator dismissed it, and a scan of the folder runs and ends incomplete again
- **THEN** the notice is as it was throughout, and is still dismissed

### Requirement: Releases that wait for a person have their own notice
A release that no search takes by itself and that a person may take with "Grab this one" (numbered beyond the series' data in part, in the place of a file kept by hand, an anime release whose absolute number is read too weakly, or one that was downloaded before without a file for an episode) SHALL be counted where its search is stored, unless it was left first because it does not hold what was searched for (another episode, nothing that is wanted): a person who took it would not fill the episode. The series that have an episode needing attention because its last search found such a release SHALL have a notice of their own under "Waiting for you", which says what to do, and such an episode SHALL NOT also count its series among the series that need attention. An episode's last search SHALL be the last finished search of that episode alone: a release found by a search of a season or of the whole series does not bring its series into this notice. The notice SHALL link to a list of exactly those episodes. The notice SHALL end when the episode is grabbed, imported or no longer wanted; when a person's grab of the release fails, the episode SHALL stay in the notice until it is searched again.

#### Scenario: A release for another episode
- **WHEN** a search for S01E03 finds only a release that holds S01E04 and an episode the series' data does not have
- **THEN** the release is not counted as one that waits for a person, and S01E03's series is not in that notice for it

#### Scenario: The list behind the notice
- **WHEN** one series has an episode that waits for "Grab this one" and another series' episode needs attention for another reason
- **THEN** the notice's link opens TV's Wanted page listing the first episode and not the second

#### Scenario: Only a person can take it
- **WHEN** the last search of an episode found one release, which holds the place of a file kept by hand, so that no search grabs it
- **THEN** a notice says 1 series has an episode that only a person can take, and the series is not counted in the notice about series that need attention

#### Scenario: Beside the others
- **WHEN** one series has such an episode and another series' releases were all rejected by its profile
- **THEN** there are two notices, one for each, and the count is 2

#### Scenario: Grabbed
- **WHEN** a person grabs the release
- **THEN** the notice about releases only a person can take is gone at the next count of the series

### Requirement: Who sees a notice
Every notice SHALL be an administrator's, because each one is ended by an action only an administrator has, and an administrator SHALL see every notice. A user who is not an administrator SHALL see no notice and no count of them: the page `/attention`, the control's own request (`/attention/bell`) and the posts that dismiss a notice or show it again SHALL refuse them with 403, and the control's own request SHALL answer them with an empty body, so that a page left open by a user whose role was taken away loses its control and shows no error in its place.

#### Scenario: An ordinary user
- **WHEN** a disk is offline, imports are blocked, and a user who is not an administrator opens any page and then `/attention`
- **THEN** the header shows them no attention control, `/attention` refuses them (403), and nothing they are sent names a disk, an import, a title or a path

#### Scenario: The control's own request
- **WHEN** a user who is not an administrator requests `/attention/bell`
- **THEN** the answer is 403 with nothing in it

#### Scenario: An administrator
- **WHEN** an administrator opens the same pages
- **THEN** they see both notices and a count of 2

#### Scenario: A role taken away
- **WHEN** an administrator is made an ordinary user
- **THEN** their next page shows no attention control

### Requirement: A person may dismiss a notice
A person SHALL be able to dismiss a notice without ending its cause. A dismissal SHALL belong to the user who made it and SHALL apply to what that user was shown: the notice SHALL stay out of their count and their list while its level is no higher, its number is no higher, and nothing of it happened again since. It SHALL come back when the thing happens again, when there are more of them, or when its level rises, and SHALL NOT come back only because time passed. A dismissal SHALL last only while its notice lasts: when a whole reading finds the notice gone (its cause has ended), every user's dismissal of it SHALL end, so that the next time the thing happens it is shown whatever its number is then; a number that drops without reaching nothing SHALL keep the dismissal. A reading that cannot tell whether a notice still holds (a disk Axis has not checked since it started, a count that is not finished, a download whose disk is away, a folder that is being scanned) SHALL NOT count as finding it gone: the notice SHALL stay as it was last known, and every dismissal of it SHALL be kept, across a restart of Axis as well. A details provider's refused key is known only to the running daemon, so after a restart of Axis its notice SHALL count as happening again and SHALL be shown once more while the key is still refused. Dismissed notices SHALL stay listed on the page apart from the others, each with a way to show it again. A dismissal SHALL change nothing but the notice's place for that user.

#### Scenario: Dismissed for one user
- **WHEN** one of two administrators dismisses the notice about a disk that is offline
- **THEN** it leaves that administrator's count and moves to their dismissed list, the other administrator still sees and counts it, and the disk's state, checks and page are unchanged

#### Scenario: It happens again
- **WHEN** the disk comes back, its notice ends, and the disk later goes offline again for 10 minutes
- **THEN** the administrator who dismissed the first is shown the new notice and it is counted

#### Scenario: More of them
- **WHEN** an administrator dismisses "3 imports are blocked" and a fourth import is blocked
- **THEN** the notice is back in their list and count

#### Scenario: Fewer of them
- **WHEN** an administrator dismisses "3 imports are blocked" and one of the three is decided
- **THEN** the notice stays dismissed

#### Scenario: Other things of the same kind, later
- **WHEN** an administrator dismisses "12 movies need attention", all twelve are mended so that the notice is gone, and later twelve other movies need attention
- **THEN** the notice is shown and counted again, to that administrator and to everyone

#### Scenario: Dismissed before a restart
- **WHEN** an administrator dismissed the notice about a disk that is offline, Axis is restarted, and the disk is still offline at Axis's first check of it
- **THEN** the notice is still dismissed for that administrator

#### Scenario: A count that is not finished
- **WHEN** an administrator dismissed "3,000 series need attention", Axis is restarted, and its first count of the series takes several readings
- **THEN** the dismissal is kept while the count runs, and the notice is dismissed when the count is done

#### Scenario: Show again
- **WHEN** the administrator selects "Show again" on a dismissed notice
- **THEN** it is back in their list and count

#### Scenario: A forged form
- **WHEN** a dismissal is posted without the session's CSRF token
- **THEN** it is refused and nothing is dismissed

### Requirement: The count costs a page view nothing
Drawing the attention control for a page, a fragment or the control's own request SHALL run no database statement. The notices SHALL be read in the background: again within 10 seconds of something that can change them, no more often than once in 10 seconds, and once a minute whatever happened. A reading SHALL be bounded: each source's statement SHALL be under a deadline, none SHALL read the index of files as a whole (a count over a partial index that holds only the rows counted, such as the files whose probe failed, is not that), and a source that cannot be read SHALL keep the notices it last gave. A number that is too much to work out in a reading (the duplicates) SHALL be left by a job and read from where it was left, and its notice SHALL say so. The counts of movies and of series SHALL be made at the next reading after a person's own change that can alter them is done (a title's monitoring, its quality profile or library folder, a title added or removed, a blocklist cleared, a grab by hand, a download given up, an import dismissed or resolved), whatever the time since the count before, but two counts that such changes cause SHALL be at least 10 seconds apart; a count of the series that is under way over several readings SHALL begin again at such a change rather than be finished first and followed by another. Otherwise they SHALL be made only after a job that can change them ended (a search, an import), never sooner than 5 minutes after the count before, and every 10 minutes when none ended; a job that runs every minute whatever happened SHALL NOT cause a count, and a post that is refused SHALL NOT cause one. A stop of Axis SHALL NOT wait for the database to answer a reading: a reading in flight SHALL be called off, and what it gave SHALL be thrown away.

#### Scenario: Many page views
- **WHEN** a hundred pages are requested while nothing changes
- **THEN** no statement was run for the control on any of them

#### Scenario: A burst of changes
- **WHEN** fifty jobs end within a second
- **THEN** the notices are read once for them

#### Scenario: The job that follows the downloads
- **WHEN** the job that follows the movies' downloads ends, as it does every minute
- **THEN** the movies are not counted again for it

#### Scenario: A person stops monitoring a title
- **WHEN** an administrator removes a movie that needs attention, or stops monitoring an episode that needs attention, a minute after the count
- **THEN** the count at the next reading, within about 10 seconds, no longer includes it

#### Scenario: Clicks in a burst
- **WHEN** an administrator makes two such changes within a few seconds
- **THEN** the first is counted at the next reading, and the second at the first reading at least 10 seconds after that count, still within the 5 minutes

#### Scenario: A change while the series are being counted
- **WHEN** a person removes a series that the count under way already went through
- **THEN** the count begins again from the first series, and the first count it finishes does not include the removed series

#### Scenario: A source that fails
- **WHEN** the statement of one source fails during a reading
- **THEN** the other sources' notices are fresh, that source's last notices are still shown, and the page says since when they are unchanged

#### Scenario: A stop while the database does not answer
- **WHEN** Axis is asked to stop while a reading waits on a database that answers nothing
- **THEN** the reading is called off and Axis stops within a second for it, whatever deadline the statement had

### Requirement: What a person must still give or decide has a notice
Beside the first and the further notices, the page SHALL have notices for: an indexer that is switched on, of a kind that is sent a key, with no key, whose last contact did not work; a Newznab or Torznab indexer whose capabilities Axis read and could not make out, so that it is searched by words only; a details provider's key missing while a title Axis keeps current needs it (TMDb, while a managed movie or series, a linked library folder or a request refers to one of its titles; TheTVDB, while a series follows its numbering); a release a person chose with Grab this one whose download failed, stalled, vanished or was not taken, while that grab is the latest word for its movie or episode; YouTube switched on and held back by the outbound binding, or unable to find yt-dlp, or with yt-dlp's folders not as Axis keeps them; conversion work held after a restart while a job of it or a started conversion run waits; the current version of a video conversion profile that is not proven and has enough passed trials on different files and none rejected against it; such a version with a trial rejected by a check of the converted file that counts against it; the outbound interface missing, down or without an address; a reverse proxy that should be trusted, as the forwarding hint says; and a library folder whose last scan ended incomplete, for a reason a person can act on, after a scan of it ended complete.

Each SHALL follow the rule against noise: at once when only a person ends it; the outbound interface after it has not been up for 10 minutes, counted from the first read that did not find it up whatever the reason became since; and not at all for what ends by itself (YouTube paused after it refused the server, a scan cancelled, cut short by a stop or waiting for another scan of its disk) or is only a consequence of another notice. An indexer without its key SHALL NOT also have the notice of an indexer that refused its key, and an indexer whose contacts the outbound binding refused while its interface is not up SHALL NOT have a notice of its own while the interface's lasts. A grab by hand that failed SHALL end with a later grab of its movie or of its episode, or with an automatic search of the movie, of the episode, of its season or of the series that finished after the grab closed; a person's manual search SHALL NOT end it, and a grab of another episode SHALL NOT end it. A source SHALL read no disk and no network: the outbound interface, the forwarding hint, the hold of conversion work and YouTube's program and folders SHALL be read from what the daemon last found, and while that is not known since the start (YouTube's program and folders before the first look, the forwarding hint before enough forwarded requests came) the notice SHALL count as not known, so that a dismissal made before the start is kept.

Levels: "Not working" for an indexer without its key while no other switched-on indexer works, TMDb's missing key, YouTube that cannot run and the outbound interface; "Waiting for you" for a grab by hand that failed, held conversion work, a version that waits to be proved and a rejected trial; "Worth a look" for the rest.

#### Scenario: An indexer without its key
- **WHEN** the only indexer is a Prowlarr saved without its key
- **THEN** a notice under "Not working" says the indexer has no API key, which an indexer of its kind needs, and links to that indexer's page; once its contacts are refused it has no notice saying it refused its key

#### Scenario: The key added
- **WHEN** the key is saved
- **THEN** the notice about its key is gone at the next reading

#### Scenario: A key it does not need
- **WHEN** a Torznab indexer without a key answers its contacts
- **THEN** it has no notice

#### Scenario: Capabilities that cannot be read
- **WHEN** a Newznab indexer says it has no capabilities function
- **THEN** a notice under "Worth a look" says Axis could not read what the indexer can be searched by and searches it by words only; a reading of its capabilities that works ends it

#### Scenario: TMDb's key missing while titles need it
- **WHEN** no TMDb key is set and Axis manages a movie
- **THEN** a notice under "Not working" says no TMDb key is set, that details are not refreshed and no title can be looked up, and links to the Settings page of Movie and TV details; with no title that Axis keeps current there is no notice

#### Scenario: TheTVDB's key missing
- **WHEN** a series follows TheTVDB's numbering and no TheTVDB key is set
- **THEN** a notice under "Worth a look" says so

#### Scenario: A grab by hand failed
- **WHEN** a person chose a release for the movie Gullwing Ferry with Grab this one and its download failed
- **THEN** a notice under "Waiting for you" says the release chosen by hand for 1 movie failed to download and that no search follows it, names no title, and links to the movie's page

#### Scenario: Looked at again
- **WHEN** a person opens the movie's manual search and grabs nothing
- **THEN** the notice is still there; an automatic search of the movie that finishes, or any grab of it, ends it

#### Scenario: Another episode grabbed
- **WHEN** the grab by hand of one episode failed and another episode of the series is grabbed
- **THEN** the series is still counted

#### Scenario: YouTube held back by the binding
- **WHEN** YouTube is switched on, outbound.bind is set, and no proxy for YouTube is set
- **THEN** a notice under "Not working" says Axis does not run yt-dlp and why, and links to the YouTube downloader page; setting the proxy ends it

#### Scenario: YouTube paused
- **WHEN** YouTube refused the server and its work is paused for an hour
- **THEN** there is no notice about it

#### Scenario: Conversion work held
- **WHEN** Axis started with convert.wait_after_start on and a conversion waits to be encoded
- **THEN** a notice under "Waiting for you" says conversion work has been paused since Axis started and 1 conversion job waits, and links to the Conversions page; Resume conversion work ends it

#### Scenario: Nothing waits for it
- **WHEN** conversion work is held and nothing of it waits
- **THEN** there is no notice

#### Scenario: A version waits to be proved
- **WHEN** convert.prove_trials is 2 and the current version of a video profile passed two trials on different files, none rejected
- **THEN** a notice under "Waiting for you" names the version and links to its proving page; proving it ends the notice

#### Scenario: A rejected trial
- **WHEN** a third trial of that version is rejected by a check of the converted file
- **THEN** the notice about proving it is gone and a notice under "Waiting for you" says the version has a trial rejected by such a check and cannot be proven, and links to the trial; setting the trial aside ends it

#### Scenario: The outbound interface is down
- **WHEN** outbound.bind names tun0 and tun0 has been missing for 11 minutes
- **THEN** a notice under "Not working" says the outbound interface has not been up for 11 minutes and why, and links to the page Outbound network and VPN; an indexer refused because of it has no notice of its own

#### Scenario: A VPN that reconnects
- **WHEN** the interface is down for 3 minutes and comes back
- **THEN** there was no notice

#### Scenario: A proxy that should be trusted
- **WHEN** no proxy is trusted and ten requests with X-Forwarded-For came from 127.0.0.1
- **THEN** a notice under "Worth a look" names 127.0.0.1, says every visitor would share one login throttle, and links to the Reverse proxies page; a forwarded request from another address ends it

#### Scenario: A scan that ended incomplete
- **WHEN** a library folder was scanned completely, and its last scan ended incomplete because the folder was empty while Axis had files on record in it
- **THEN** a notice under "Worth a look" says the last scan of 1 library folder ended incomplete, with the reason, and links to that folder's page; a scan that ends complete ends it

#### Scenario: A scan cut short by a stop
- **WHEN** the last scan of a folder ended incomplete because Axis was shutting down
- **THEN** there is no notice

### Requirement: This server's own worker cannot run
While this server's own worker should run and cannot (its program is not installed beside the daemon or cannot be run, the daemon's listener cannot be reached over loopback, it exited 3 times in a row without registering, or it has not registered 2 minutes after its start), a notice under "Worth a look" SHALL say so with the reason and link to the Conversion workers page. It SHALL stay, with its time, while the worker is started again, and SHALL end when the worker registers, or when it should no longer run. No notice SHALL be raised while it waits for conversion work to be resumed after a start (that hold has its own). The notice that a worker was not heard from SHALL NOT count this server's own worker.

#### Scenario: The program is missing
- **WHEN** `axis-worker` is not beside `axisd` and `convert.on_this_server` is on
- **THEN** a notice says that this server's own worker cannot run because the program is missing, and links to the Conversion workers page

#### Scenario: Turned off
- **WHEN** that setting is then turned off
- **THEN** the notice ends, and no notice says that a worker was not heard from

### Requirement: A Matrix destination is set up by signing in
The Notices page SHALL let an administrator set up a Matrix destination, new or in use, by signing in to a homeserver with a user name and a password, or with an access token typed by hand, and then choosing a room the account is in or is invited to, or creating a room with one person invited. Signing in SHALL ask the homeserver for an access token with the device name "Axis notices", and Axis SHALL keep only the token; the password SHALL NOT be stored, logged, or put into a page, an address or a message. The token SHALL wait in the daemon's memory alone, for the administrator who signed in, until a room is chosen, a newer sign-in of that administrator replaces it, it has not been used for 15 minutes, or the administrator starts again; and nothing of the destination SHALL be saved before a room is chosen. The rooms SHALL be listed by their names, else their aliases, else their ids, each with its id, at most 100 of them with the number of the rest; an encrypted room SHALL be marked and SHALL NOT be chosen. A created room SHALL be private, SHALL NOT be encrypted by Axis's request, and SHALL invite the person given, who MAY be found in the homeserver's user directory or typed as a Matrix id. Every request to the homeserver SHALL go out as the Webhook notifier's messages do. What the homeserver answers SHALL be shown as text only, and the token SHALL never be shown.

#### Scenario: Sign in
- **WHEN** an administrator signs in to `https://matrix.example.com` as `axis` with the right password
- **THEN** the homeserver is asked for a token with the device name "Axis notices", the page lists the rooms of `@axis:example.com`, and no setting of the Webhook notifier changed

#### Scenario: A wrong password
- **WHEN** the homeserver answers the sign-in with 403
- **THEN** the page says that the homeserver refused the user name or the password, shows the address and the user name again but not the password, and nothing is kept

#### Scenario: No password login
- **WHEN** the homeserver offers single sign-on and no password login
- **THEN** the page says that the homeserver does not take a password from Axis, points to the access token, and sends no password

#### Scenario: A token by hand
- **WHEN** an administrator gives the homeserver's address and an access token that the homeserver takes
- **THEN** the page lists the account's rooms

#### Scenario: Choose a room
- **WHEN** the account is in "The Lantern Keepers", in a room that has only an alias, in one that has neither, and in an encrypted one, and the administrator chooses "The Lantern Keepers"
- **THEN** the list showed the name, the alias and the id, each with the room's id, and the encrypted room could not be chosen; a new destination is saved with the homeserver's address, that room's id, the token and the events offered, and the Webhook notifier runs

#### Scenario: More rooms than are listed
- **WHEN** the account is in 130 rooms
- **THEN** 100 are listed, and the page says that 30 more are not

#### Scenario: An invitation
- **WHEN** the administrator chooses a room the account is invited to
- **THEN** the account joins it before the destination is saved

#### Scenario: Create a room and invite a person
- **WHEN** the administrator creates the room "Axis notices" with `@ann:example.com` invited
- **THEN** the homeserver is asked for a private room named "Axis notices" without encryption that invites `@ann:example.com`, and the destination is saved with its id

#### Scenario: Find a person
- **WHEN** the administrator searches the directory for "ann"
- **THEN** each person found is shown with their display name and their Matrix id, to be invited; when nobody is found or the homeserver refuses the search, the page says so and the Matrix id can be typed

#### Scenario: What the homeserver says is text
- **WHEN** a room's name or a person's display name holds markup, control characters or a thousand characters
- **THEN** it is shown as text, on one line, cut to 80 characters, and a room id that breaks the rule for a room id is not offered

#### Scenario: The password and the token are not shown
- **WHEN** an administrator signs in, chooses a room, and the homeserver refuses a step
- **THEN** no page, address, or line of the log holds the password or the token

#### Scenario: A sign-in that ended
- **WHEN** a room is chosen from a page whose sign-in expired or was replaced by a newer one
- **THEN** nothing is saved, and the page says to sign in again

#### Scenario: A destination changed meanwhile
- **WHEN** an administrator signs in to choose another room for Phone, and Phone is removed and another destination takes its place before the room is chosen
- **THEN** nothing is saved, and the page says that the destination was changed or removed in the meantime

#### Scenario: Not an administrator
- **WHEN** a user who is not an administrator requests one of these pages or posts to it
- **THEN** the response is 403, and no request is sent to a homeserver

### Requirement: The held titles of a forgotten connection have a notice
While movies, or series, that were migrated through a connection that was forgotten since are held as brought or as downloading, and some of them are missing something monitored (a monitored movie without a file, a series with a monitored episode without a file), the page SHALL have one notice for the movies and one for the series under "Waiting for you", counted as a connection's notice is, linked to the step that starts them on the Migrate page. A title held because the app had a file Axis does not see SHALL NOT be counted, nor one that has its file.

#### Scenario: Forgotten with movies waiting
- **WHEN** a Radarr connection with 7 held monitored movies without a file is forgotten
- **THEN** a notice says 7 movies migrated from Radarr through a connection that was forgotten have no file and that Axis does not search for them until they are started, and links to "Start the held titles"; the connection's own notice is gone

#### Scenario: Started
- **WHEN** the held titles are started
- **THEN** the notice is gone at the next reading

### Requirement: A destination's events are chosen in groups
A destination's form on the Notices page, and the steps that add a Matrix destination, SHALL show the events in groups, each a fieldset whose legend is the group's name and how many of its events are chosen as drawn ("2 of 13 chosen"), in this order: Needs attention (`attention.*`), Downloads (`grab.*`, `download.*`, `client.*`), Imports (`import.*`), Library and files (`title.*`, `library.*`, `file.*`), Conversions (`conversion.*`, `worker.*`), Indexers (`indexer.*`), Disks (`disk.*`), Requests (`request.*`), YouTube (`youtube.*`), and Axis itself (`system.*`, `settings.*`, `job.*`). An event in none of them SHALL be shown in a last group, Other, and no event SHALL be left out; a group with no event SHALL NOT be shown. Each event SHALL keep its own box, label and field. Each group SHALL have, first, a box for the whole group, labelled with the group's name, ticked when every event of the group is chosen. On save, a group's box that was ticked since it was drawn SHALL choose every event of the group, and one that was cleared SHALL choose none of them, whatever their own boxes say; a group's box left as it was drawn SHALL leave the choice to the events' own boxes. This SHALL work without script. What is stored SHALL NOT change: the destination's events, a line each in the catalogue's order, and a form that posts only the events' own boxes SHALL store what it stored before the groups.

#### Scenario: The groups and their order
- **WHEN** an administrator opens the form of a destination that gets `attention.raised`, `attention.ended`, `grab.sent` and `download.failed`
- **THEN** the events are shown in ten groups from Needs attention to Axis itself, with no Other; Needs attention reads "2 of 2 chosen" with its box ticked, Downloads reads "2 of 13 chosen" with its box not ticked, and `grab.sent`, `download.failed` and `client.failing` are in Downloads, each with its own box and label

#### Scenario: An event of no group
- **WHEN** the events to show include `podcast.fetched`, whose prefix is in no group
- **THEN** it is shown in a last group, Other

#### Scenario: A whole group ticked
- **WHEN** an administrator ticks "Every event in Downloads" on the form of a destination that gets `attention.raised` and `import.finished`, and saves
- **THEN** the destination gets the 13 events of Downloads and still `attention.raised` and `import.finished`, and no other event

#### Scenario: A whole group cleared
- **WHEN** an administrator clears "Every event in Downloads" on the form of a destination that gets every event of Downloads, and saves
- **THEN** the destination gets none of the events of Downloads, and its other events are kept

#### Scenario: One event of a whole group
- **WHEN** an administrator leaves "Every event in Downloads" ticked as it was drawn, clears `grab.sent`, and saves
- **THEN** the destination gets every event of Downloads but `grab.sent`, and the form shows "12 of 13 chosen" with the group's box not ticked

#### Scenario: The group's box decides
- **WHEN** an administrator ticks "Every event in Downloads", which was drawn not ticked, and clears `download.failed` in the same form, and saves
- **THEN** the destination gets every event of Downloads, `download.failed` among them

#### Scenario: The events one by one, as before
- **WHEN** a form posts `events:shown` and the boxes of `import.finished`, `attention.raised` and `disk.offline`, and no field of a group
- **THEN** the destination's events are stored as `attention.raised`, `disk.offline` and `import.finished`, a line each, as before the groups

### Requirement: New series that are to follow TheTVDB without a key that works have a notice
While the setting for new series says TheTVDB's aired order and Axis has no TheTVDB key that TheTVDB accepts (none set, or one it refused), the page SHALL have a notice under "Worth a look" saying that new series follow TMDb until a key is set, linking to the Movie and TV details page. It SHALL end when a key that works is set or the setting says TMDb's. It SHALL be read from memory only. The notice of TheTVDB's missing key while a series follows its numbering SHALL stay as it is.

#### Scenario: The setting without a key
- **WHEN** the setting for new series says TheTVDB's aired order and no TheTVDB key is set
- **THEN** a notice under "Worth a look" says "New series are to follow TheTVDB's aired order, but Axis has no TheTVDB key that TheTVDB accepts: they follow TMDb until one is set."

#### Scenario: A key set
- **WHEN** a TheTVDB key is set and TheTVDB has not refused it
- **THEN** the notice is gone at the next reading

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

### Requirement: A dismissed job is not counted as failed
The notice about jobs of work that failed for good SHALL NOT count a job that a person dismissed on the Jobs page, and its link SHALL NOT list it, so that the notice still counts exactly the jobs its link lists. A dismissal of a job SHALL make the notice be counted again at once. The notice's sentence SHALL offer both ways out: retry the jobs, or dismiss them.

#### Scenario: Dismissed among the failed
- **WHEN** four jobs of work are failed for good and a person dismissed one of them
- **THEN** the notice says 3 jobs, "Retry them, or dismiss them.", and the list its link opens has those 3 jobs

