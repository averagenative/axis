# downloaders Specification (delta)

## ADDED Requirements

### Requirement: A direct source's file is fetched by a built-in client
The downloads layer SHALL have a second built-in kind of client, for direct sources, driven as the YouTube kind is: no address, no secret and no path mapping of its own, a protocol of its own (`direct`) whose release is the source's fetch (HTTPS requests, or, for the IRC source, the DCC transfer that the Books module accepted), one client that Axis makes on first use, and not among the clients an administrator configures. A download of it SHALL be recorded before the fetch starts, followed by tracking and removed through the kind, as any download is. The fetch SHALL write the file under a temporary name into the work area of the volume of a downloads folder, or, where the library folders have none, of the folder that the book is filed in, and SHALL give it its final name there only after its size, its first bytes and, when the source stated one, its checksum have passed; a file that fails SHALL be removed and the download recorded as failed with the reason in plain words. A fetch SHALL fail by one of three faults: the release's, the source's, or Axis's own (its disk, its outbound interface). For either of the last two the release SHALL NOT be put on the blocklist. A failure of the source that concerns the file (an error, an answer without its expected part, a page in place of the file, a file that broke off) SHALL count against the release, and the third that counts at one source within seven days SHALL be the release's fault; a rest, a quota, a key, a source that was not reached, switched off or changed SHALL NOT count. After a failure that counts the release SHALL wait a day, after another that was not its fault an hour, and after one of Axis's own every release of a direct source SHALL wait an hour unless a file was fetched since: a search SHALL list it as waiting with the reason and the time, and SHALL take the next best, while a person's grab SHALL be held by the source alone. When a file can be had from a source that takes its MD5 and from the source that listed it, the fetch SHALL fail by the release's fault only when each of them says so, SHALL NOT ask again within seven days one that did, and SHALL otherwise have the release wait for the one that could not be asked, which its message names. A finished download SHALL be recorded as completed at its folder, for the import of the grab it was sent for. The preferred kind of source of books SHALL become an ordered list of Usenet, torrent and direct, still only a tie-break between releases that the profile ranks equal. No indexer result SHALL be taken for a release of this protocol, and no release of this protocol SHALL be sent to another client.

#### Scenario: Fetched and checked
- **WHEN** a book's release from the made-up source "Public Shelf" is grabbed, and the file it answers is an EPUB of the size and checksum the source stated
- **THEN** a download of the built-in client is recorded, the file is written under a temporary name, named when the checks pass, and the download is completed for the book's import

#### Scenario: A checksum that differs
- **WHEN** the fetched file's checksum differs from the one the source stated
- **THEN** the file is removed, the download fails with "The file the source gave is not the one it listed.", and the release is put on the blocklist

#### Scenario: The source is at fault
- **WHEN** "Public Shelf" answers a fetch step with a browser challenge
- **THEN** the download fails saying so, the release is not on the blocklist, and the book's next search lists it as waiting for the source

#### Scenario: A file that fails again and again
- **WHEN** "Public Shelf" answers the fetch of one file with an error 500 on three days of one week, and lists another file of the book
- **THEN** after the first failure the next search takes the other file, and after the third the first file's release is on the blocklist, with the reason that it failed three times at "Public Shelf" within a week

#### Scenario: Axis is at fault
- **WHEN** the disk takes no file while a release is fetched
- **THEN** the download fails saying so, no release goes on the blocklist, and for an hour the book's searches list every release of a direct source as waiting

#### Scenario: Two ways to a file
- **WHEN** a source that takes an MD5 does not have a file, and the source that listed it has given its files of the day
- **THEN** the first is asked for that file once and not again, the release is not on the blocklist, and it waits for the source that listed it, which the message names

#### Scenario: Not a configured client
- **WHEN** the direct client exists and no other client is set up
- **THEN** the Download clients page lists no client, and the count of configured clients is 0

#### Scenario: A torrent client is not a direct client
- **WHEN** the preferred kind of source is read with a torrent client and the built-in direct client set up
- **THEN** the direct client is not counted as a torrent client
