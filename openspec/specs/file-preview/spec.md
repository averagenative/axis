# file-preview Specification

## Purpose
TBD - created by archiving change preview-import-files. Update Purpose after archive.
## Requirements
### Requirement: A file of a download played from its import's page
An administrator SHALL be able to play a video file that an import lists, while the import's files are still where it recorded them: the import is blocked, waiting, partly imported or dismissed, or imported with its files left. The file SHALL be named by the import's number and the file's position in the import's own list, never by a path from the request. It SHALL be opened as the import opens it: through a read guard on the source's volume, with every folder under the source opened without following a symbolic link and the file opened read-only without following one, only a regular file on the volume's device with the inode and size the import recorded (and the modification time when it recorded one). A symbolic link in the file's place, in a folder of its path, or as the download's folder SHALL be refused. A file that is no longer there SHALL be answered with a page that says so; a file that is not the one the import read SHALL be refused and the page SHALL say that it changed. A file that is not a video, or is a part of a disc, SHALL not be played and SHALL show no Play link (a part of a disc says why). The bytes SHALL be sent by the same code as a library file's, under the same cap of answers at once, with the same headers. Nothing SHALL be written, locked or converted, and no link for a media player SHALL be made for these files.

#### Scenario: A blocked import's video file
- **WHEN** an administrator opens a blocked import
- **THEN** each of its video files has a Play link, and a subtitle has none

#### Scenario: The stream
- **WHEN** an administrator asks for the file's stream, with and without `Range: bytes=10-99`
- **THEN** the answer is 200 with every byte, or 206 with exactly those bytes, with `Accept-Ranges`, the content type of the file, `Cache-Control: no-store` and `X-Content-Type-Options: nosniff`

#### Scenario: Not an administrator
- **WHEN** a viewer, or nobody, asks for the page or the stream
- **THEN** the answer is 403 (or the login) and no byte of the file is sent; a viewer's import page shows no Play link

#### Scenario: Another import's file
- **WHEN** a position that the import does not have is asked for, or one of another import's files under this import's number
- **THEN** the answer is 404

#### Scenario: A file that changed
- **WHEN** the file is bigger than the import read, or has another inode, or has not the modification time the import recorded
- **THEN** the stream is 409 and the page says that the file has changed since the import read it

#### Scenario: A link in the download
- **WHEN** the file, a folder of its path, or the download's own folder is a symbolic link to somewhere else
- **THEN** the answer is 403 and nothing of what it points at is sent

#### Scenario: The file is gone
- **WHEN** the file was deleted from the disk
- **THEN** the page says the file is not where the import found it, with no player, and the stream is 404

#### Scenario: A part of a disc
- **WHEN** a video file of the import is a `.vob` or is in a `VIDEO_TS` folder
- **THEN** it has no Play link, and the import's page says that it is a part of a disc

#### Scenario: The cap is shared
- **WHEN** as many answers as the cap allows are being sent, some of them an import's files
- **THEN** a request for an import's file, or for a library file, is answered 503 with `Retry-After`

#### Scenario: The episode beside the file
- **WHEN** an administrator opens the page of a series' file
- **THEN** it shows the episodes Axis reads from the file's name and the runtime they should have, beside the file's

