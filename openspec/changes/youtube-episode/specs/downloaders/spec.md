## MODIFIED Requirements

### Requirement: A built-in client is driven like any other
The downloads layer SHALL allow a kind of client that is a part of Axis itself (the YouTube kind, which runs yt-dlp): it has no address, no secret and no path mapping, takes a protocol of its own (`youtube`) whose release is an address, and has one client that Axis makes on first use. A download of it SHALL be recorded before it is handed over, followed by tracking and removed through the kind, as any download is; the kind SHALL be told which module asked. Tracking SHALL follow the built-in client only while it has a download in progress. A path it reports for a finished download SHALL be Axis's own (a volume and a path on it) and SHALL be checked through the volume guard like a mapped client path. Its finished download SHALL be recorded as imported at once when its file is already in the library, and the manual import SHALL NOT offer it; one its kind says waits in its own folder for an import (a YouTube video fetched for an episode) SHALL be recorded as completed, as any client's, for the import of the grab it was sent for. Its client SHALL NOT be among the clients an administrator configures: it is not listed, counted, changed or deleted with them, and no other client SHALL be saved under its name. No indexer result SHALL be taken for a release of this protocol.

#### Scenario: Sent and followed
- **WHEN** a video's address is added with protocol `youtube`
- **THEN** a download of the built-in client is recorded, its kind queues the fetch, tracking carries its state, progress and location into the record, and the finished download is recorded as imported

#### Scenario: Not a configured client
- **WHEN** the built-in client exists and no other client is set up
- **THEN** the Download clients page lists no client, and the count of configured clients is 0

#### Scenario: An address for another protocol
- **WHEN** a Usenet or torrent release is added with an address, or a `youtube` release with a file or a magnet link
- **THEN** it is refused, and nothing is recorded

#### Scenario: Fetched for an episode
- **WHEN** the series module adds a video's address with protocol `youtube` for a grab of an episode, and the fetch finishes
- **THEN** the download is recorded as completed at the folder its file was left in, and not as imported
