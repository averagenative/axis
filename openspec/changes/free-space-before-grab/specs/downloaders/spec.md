## ADDED Requirements

### Requirement: A client's own free space is read with its list
The daemon SHALL keep the free space a client reports about itself, with when it was read, without a request of its own where the client's list already carries it, and with at most one small request a minute otherwise. SABnzbd's SHALL be read from its queue answer: the smaller of the free space of its download folder and of its complete folder, and whether the two are one disk, which they are when SABnzbd states the same total size for both. Deluge's SHALL be read with `core.get_free_space` for its download folder, at most once a minute. qBittorrent SHALL NOT be asked for its free space. A figure that is missing or cannot be read SHALL leave the client's figure as it was, and SHALL NOT fail the poll or change any download.

#### Scenario: SABnzbd's folders on one disk
- **WHEN** SABnzbd's queue answer states 412.31 GB free and 931.51 GB in all for both its folders
- **THEN** the client's figure is 412.31 GiB, its folders are one disk, and no request was made for it beyond the queue

#### Scenario: SABnzbd's folders on two disks
- **WHEN** the queue answer states 412.31 GB free of 931.51 GB for the download folder and 90.00 GB free of 3725.29 GB for the complete folder
- **THEN** the client's figure is 90.00 GiB and its folders are not one disk

#### Scenario: Deluge, once a minute
- **WHEN** a Deluge client with downloads in progress is polled twice within a minute
- **THEN** `core.get_free_space` is asked once

#### Scenario: A figure that cannot be read
- **WHEN** Deluge answers -1 to `core.get_free_space`
- **THEN** the client's figure is not changed, the poll succeeds, and its downloads are followed as before

#### Scenario: qBittorrent
- **WHEN** a qBittorrent client is polled
- **THEN** nothing is asked of it about its free space

### Requirement: A release is sent only where there is room for it
Before a release is recorded for sending, the daemon SHALL check, under one lock shared by every send, that each place the release needs room in and that can be judged has room for it: the client's own figure; the disk where the client's downloads land (the one disk its path mappings lead to, else the disk of its latest download that was found); and, when that disk is not the title's library disk and imports copy between disks, the library disk. A place SHALL have room when its free space, less what is on its way there, is at least what the release needs there and the free space to keep (`downloads.free_space_floor`, 20 GiB by default). What is on its way SHALL be what the downloads Axis sent and that are not finished have still to write there, and on a library disk also the size of each download not yet imported that will be copied onto it. A release SHALL need its size, and twice its size where a SABnzbd whose two folders are one disk downloads it. A release that does not fit SHALL NOT be recorded or sent, and the refusal SHALL name the place, its free space, what is on its way there and what the release needs. A figure older than 10 minutes, a disk that is not online, a release whose size is not stated, and a client whose figure and download disk are both not known SHALL leave that place unjudged. When no place can be judged the release SHALL be sent as before, and the result SHALL say that the space could not be checked. A person's grab that was ticked to go without room SHALL be sent. Every release sent SHALL count as on its way for the sends after it from the moment it is recorded.

#### Scenario: Room
- **WHEN** the disk Attic has 300 GiB free and nothing on its way, and a torrent of 120 GiB is sent to the client Quay, whose path mappings lead to Attic
- **THEN** it is recorded and sent

#### Scenario: No room
- **WHEN** Attic has 130 GiB free and the torrent is 120 GiB
- **THEN** nothing is recorded or sent, and the refusal names Attic, 130 GiB free, and 140 GiB needed

#### Scenario: Two sends close together
- **WHEN** two torrents of 120 GiB are sent to Quay at the same moment and Attic has 200 GiB free
- **THEN** one is sent and the other is refused, because the first is on its way

#### Scenario: Part written already
- **WHEN** a download of 100 GiB on Attic has written 80 GiB, Attic has 160 GiB free, and a torrent of 120 GiB is sent
- **THEN** it is sent: 20 GiB are on their way, and 140 GiB are left

#### Scenario: Twice for a Usenet release
- **WHEN** the client Harbor is a SABnzbd whose folders are one disk, its downloads land on Attic, Attic has 300 GiB free, and a Usenet release of 150 GiB is sent
- **THEN** it is not sent: it needs 320 GiB there

#### Scenario: The client's own figure
- **WHEN** Harbor's own figure is 90 GiB, Attic has 900 GiB free, and a Usenet release of 80 GiB is sent
- **THEN** it is not sent, and the refusal names Harbor and its 90 GiB

#### Scenario: The library disk
- **WHEN** Quay's downloads land on Cellar, the title's library folder is on Attic, imports copy between disks, Cellar has room, and Attic has 100 GiB free for a torrent of 90 GiB
- **THEN** it is not sent, and the refusal names Attic

#### Scenario: A copy still to come
- **WHEN** a completed download of 60 GiB on Cellar waits to be imported into Attic, Attic has 120 GiB free, and a torrent of 50 GiB for a title on Attic is sent to Quay, whose downloads land on Cellar
- **THEN** it is not sent: 60 GiB are on their way to Attic

#### Scenario: Not known
- **WHEN** the client reports no free space and no path mapping of it leads to a disk
- **THEN** the release is sent, and the result says that the space could not be checked

#### Scenario: An old figure
- **WHEN** Attic was last checked 11 minutes ago and Quay reports nothing
- **THEN** Attic is not judged, and the release is sent with the space not checked

#### Scenario: A person's tick
- **WHEN** a person's grab ticked to go without room is sent to Attic with too little free space
- **THEN** it is sent, and the next release for Attic counts it as on its way

### Requirement: A download keeps the size and library disk it was sent with
The daemon SHALL record, when it records a send, the release's size and the disk of the title's library folder, and SHALL keep that size while the client states none.

#### Scenario: A magnet with no size yet
- **WHEN** a magnet link for a release of 40 GiB is sent and the client lists it without a size
- **THEN** the download keeps 40 GiB as its size until the client states one

### Requirement: A client's page says how Axis judges its room
A client's page SHALL show its own free space and how old the figure is, or that it reports none; whether SABnzbd's two folders are one disk; the disk where its downloads land and how Axis knows it (its path mappings, or its latest download), or that Axis does not know it and why; what is on its way at the client; and the titles that wait for room at it, each linked, with its release, its size and since when, at most 20 and the rest counted. The page SHALL ask the client nothing to show it.

#### Scenario: qBittorrent
- **WHEN** an administrator opens the page of a qBittorrent client whose path mapping leads to Attic
- **THEN** it says the client does not report its free space and that Axis judges its room by Attic

#### Scenario: No mapping
- **WHEN** the client has no path mapping and reports nothing
- **THEN** the page says that Axis cannot judge its room until a path mapping is added, and that its grabs go ahead unchecked

### Requirement: The free space to keep when grabbing is a setting
The downloads' settings SHALL have "Free space to keep when grabbing" (`downloads.free_space_floor`), a size, 20 GiB by default, 0 for nothing beside the release, whose help says what it keeps free, where it is checked, and how it differs from the share at which a disk is told almost full. A change SHALL apply to the next check without a restart.

#### Scenario: Lowered
- **WHEN** an administrator lowers the setting to 5 GiB while a title waits for 15 GiB more on Attic
- **THEN** the next check finds room for it
