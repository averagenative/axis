# client-compatibility Specification (delta)

## ADDED Requirements

### Requirement: Navidrome is told which music folder changed
Axis SHALL offer Navidrome as a third kind of media server, beside Plex and Jellyfin, through the same notify layer: an address with its base path, the credential of a Navidrome administrator (an API key where Navidrome offers OpenSubsonic's API key extension, otherwise a user name and a password for Subsonic's token sign-in), and for each Music library folder of Axis's the Navidrome library that holds it and where Navidrome sees it. After Axis files, tags, renames, converts or removes music, it SHALL record the folder that changed and, once the folder is quiet, ask Navidrome to scan that folder. A request SHALL be sent as a form body where Navidrome offers OpenSubsonic's `formPost` extension. The credential SHALL be a secret setting, SHALL be sent only to the server's own address, and SHALL NOT be in a log line, a page, a notice or a stored job. Navidrome SHALL give no evidence of devices.

#### Scenario: An album filed
- **WHEN** Axis files an album into a Music library folder that a connected Navidrome holds
- **THEN** once the folder is quiet, Navidrome is asked once to scan the album's folder, as Navidrome sees it

#### Scenario: Several changes to one folder
- **WHEN** Axis tags and then renames the files of one album within the quiet period
- **THEN** one request is sent for that folder

#### Scenario: Navidrome down
- **WHEN** Navidrome does not answer
- **THEN** the import is not affected, the request is tried again as for Plex and Jellyfin, and after the last try one notice links to its row on Media servers

#### Scenario: The credential is never shown
- **WHEN** a request to Navidrome fails and its error is logged and shown
- **THEN** neither the key nor the password nor the token is in the log line, the page or the notice

### Requirement: The Navidrome form says where its credential is got
The form of a Navidrome server SHALL say where a Navidrome administrator makes an API key, or that the user name and the password of an administrator are needed, SHALL link to Navidrome's page about it, and SHALL recommend a Navidrome user made for Axis. "Test the connection" SHALL say in one sentence what came back.

#### Scenario: The form
- **WHEN** an administrator adds a Navidrome server
- **THEN** the credential's field links to Navidrome's page about it and recommends a user made for Axis

#### Scenario: Testing the connection
- **WHEN** an administrator tests a connection whose credential Navidrome refuses
- **THEN** the page says that Navidrome refused the credential, and nothing else is changed
