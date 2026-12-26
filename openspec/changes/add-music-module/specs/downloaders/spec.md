# downloaders Specification (delta)

## ADDED Requirements

### Requirement: slskd client
The daemon SHALL support slskd from 0.26.0, below 1.0.0, as a download client of the kind `slskd` for the protocol `soulseek`, configured with its address (with a base path when slskd is served under one), an API key kept as the client's secret, slskd's downloads folder as slskd sees it, Axis's folder in it (the client's category, `axis` unless changed) and path mappings. Testing it SHALL ask, and only ask, whether slskd's authentication is on, its version, whether it is logged in to Soulseek, and whether the path mapping leads to slskd's downloads folder, by an empty file that Axis writes into its folder, looks for in slskd's listing of that folder, and removes. A version below 0.26.0, a development build's `0.0.0`, another major version, or a version that cannot be read SHALL be a setup fault that names the version Axis needs. slskd that is not logged in to Soulseek SHALL NOT fail the test.

#### Scenario: A supported version, logged out
- **WHEN** an administrator tests an slskd 0.26.2 that is not logged in to Soulseek and whose downloads folder is mapped
- **THEN** the test passes, and the client's row says "Working, not logged in to Soulseek" with the version

#### Scenario: Too old
- **WHEN** an administrator tests an slskd 0.25.1
- **THEN** the client is shown as "Setup needed", saying that Axis needs slskd 0.26.0 or later

#### Scenario: The mapping leads elsewhere
- **WHEN** the file that Axis writes through the path mapping is not in slskd's listing of Axis's folder
- **THEN** the client is shown as "Setup needed", naming the place on the volume that Axis wrote to, and Axis's file is removed

#### Scenario: Authentication off
- **WHEN** slskd says that its authentication is off
- **THEN** the test's result says that slskd takes any request without a key, and the test goes on

### Requirement: The slskd key is sent in a header only
The slskd client's key SHALL be sent only in the header `X-API-Key`, to the client's own address. It SHALL NOT be put in an address, a log line, a notice, a job row, a page or an error's text. The client's form SHALL link to slskd's page about its API keys, recommend a key made for Axis with the role `readwrite` and limited to Axis's address, and say, when the address is plain HTTP, that a key sent over it can be read on the network.

#### Scenario: Every request
- **WHEN** Axis tests slskd, searches through it, fetches through it and removes a download from it
- **THEN** every request the stand-in slskd records carries the key in `X-API-Key` and nowhere else, and no log line, job row or page holds it

#### Scenario: An error that quotes the key
- **WHEN** slskd answers with an error whose text holds the key
- **THEN** the message Axis records and shows does not hold it

### Requirement: An slskd download is a set of batches that Axis names
A release for slskd SHALL be a description that Axis writes: one peer, one folder, and for each of its disc folders (at most 6) its files, each with its size. The kind SHALL queue each disc folder as one batch, whose id Axis makes and records with the download before anything is sent, and whose destination Axis writes inside Axis's folder from the client's category and the first batch's id, with no text from the peer. A batch that slskd answers already exists SHALL be read and followed, and SHALL NOT be sent again. A download none of whose batches slskd has after the reconciliation time SHALL be failed and SHALL NOT be sent again. A description of another shape, of more than 6 parts or 200 files, or with a file's name that fails the music module's rules of names SHALL be refused, and nothing sent.

#### Scenario: A crash after the record
- **WHEN** the daemon stops after recording a download with its batch ids and before slskd answered
- **THEN** after the restart the kind reads each batch by its id, follows those slskd has, and fails the download without sending it again when slskd has none

#### Scenario: Two discs
- **WHEN** a release of one peer's folder with the disc folders "CD1" and "CD2" is sent
- **THEN** slskd is asked for two batches, whose destinations are `axis/<first batch id>/CD1` and `axis/<first batch id>/CD2`

#### Scenario: A hostile name in a description
- **WHEN** the kind is given a description with a file named with a `..` segment
- **THEN** it is refused, and slskd is not asked

### Requirement: Axis follows only its own batches at slskd
Tracking SHALL read each of Axis's batches at an slskd client by its id, and SHALL NOT read slskd's list of every transfer, its events, its options or its shares. An slskd download SHALL be complete only when every transfer of its batches has succeeded and slskd's listing of each batch's destination holds a file of each transfer's size. Axis SHALL make no call of slskd other than those that `design.md` section 15 lists.

#### Scenario: Another program's transfers
- **WHEN** slskd holds transfers that another program queued
- **THEN** Axis neither reads nor changes them, and the stand-in records no request for slskd's list of every transfer or for its events

#### Scenario: Succeeded before the file is moved
- **WHEN** every transfer of a batch has succeeded and slskd's listing of its destination lacks one file
- **THEN** the download stays in progress, and fails as slskd's after an hour if the file does not come

### Requirement: A fetch ended by slskd's restart is slskd's failure
When every failed transfer of an slskd download carries the exception by which slskd marks its own restart, the download SHALL fail as the client's, with nothing held against the peer or the folder. The kind SHALL then cancel and remove the transfers that slskd made again for Axis's files after its restart: those of the same peer and the same files as Axis's transfers, with no batch, requested after Axis's transfer ended, and not finished.

#### Scenario: slskd restarts during a fetch
- **WHEN** slskd restarts while a batch of Axis's is queued at a peer, fails it with "Application shut down", and queues the same files again with no batch
- **THEN** the download fails as slskd's, slskd's new transfers of those files are cancelled and removed, and the folder is not on the album's blocklist

### Requirement: An slskd download's folder is removed by Axis
After the import of an slskd download, the kind SHALL remove each of its transfers from slskd's list, and Axis SHALL remove the download's folder in Axis's folder through the volume write layer, following no link. No file outside the download's folder SHALL be removed, and slskd's own removal of files SHALL NOT be used.

#### Scenario: After the import
- **WHEN** an slskd download has been imported
- **THEN** its transfers are removed from slskd's list, its folder in Axis's folder is gone, and every other folder in slskd's downloads folder is as it was
