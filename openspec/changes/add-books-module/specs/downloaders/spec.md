# downloaders Specification (delta)

## ADDED Requirements

### Requirement: A direct source's file is fetched by a built-in client
The downloads layer SHALL have a second built-in kind of client, for direct sources, driven as the YouTube kind is: no address, no secret and no path mapping of its own, a protocol of its own (`direct`) whose release is the source's fetch (HTTPS requests, or, for the IRC source, the DCC transfer that the Books module accepted), one client that Axis makes on first use, and not among the clients an administrator configures. A download of it SHALL be recorded before the fetch starts, followed by tracking and removed through the kind, as any download is. The fetch SHALL write the file under a temporary name into the work area of the volume of a downloads folder, and SHALL give it its final name there only after its size, its first bytes and, when the source stated one, its checksum have passed; a file that fails SHALL be removed and the download recorded as failed with the reason in plain words. A fetch that the source did not give for a reason that is not the file's (it rests, its quota is spent, its key is refused, it did not answer) SHALL fail as the source's fault: the release SHALL NOT be put on the blocklist, and SHALL wait until the source is asked again; a file that broke off three times in a week is the release's fault. A finished download SHALL be recorded as completed at its folder, for the import of the grab it was sent for. The preferred kind of source of books SHALL become an ordered list of Usenet, torrent and direct, still only a tie-break between releases that the profile ranks equal. No indexer result SHALL be taken for a release of this protocol, and no release of this protocol SHALL be sent to another client.

#### Scenario: Fetched and checked
- **WHEN** a book's release from the made-up source "Public Shelf" is grabbed, and the file it answers is an EPUB of the size and checksum the source stated
- **THEN** a download of the built-in client is recorded, the file is written under a temporary name, named when the checks pass, and the download is completed for the book's import

#### Scenario: A checksum that differs
- **WHEN** the fetched file's checksum differs from the one the source stated
- **THEN** the file is removed, the download fails with "The file the source gave is not the one it listed.", and the release is put on the blocklist

#### Scenario: The source is at fault
- **WHEN** "Public Shelf" answers a fetch step with a browser challenge
- **THEN** the download fails saying so, the release is not on the blocklist, and the book's next search lists it as waiting for the source

#### Scenario: Not a configured client
- **WHEN** the direct client exists and no other client is set up
- **THEN** the Download clients page lists no client, and the count of configured clients is 0

#### Scenario: A torrent client is not a direct client
- **WHEN** the preferred kind of source is read with a torrent client and the built-in direct client set up
- **THEN** the direct client is not counted as a torrent client
