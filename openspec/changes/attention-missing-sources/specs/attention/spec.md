# attention Specification (delta)

## ADDED Requirements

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
