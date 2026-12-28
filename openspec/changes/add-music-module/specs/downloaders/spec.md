# downloaders Specification (delta)

## ADDED Requirements

### Requirement: slskd client
The daemon SHALL support slskd from 0.26.0, below 1.0.0, as a download client of the kind `slskd` for the protocol `soulseek`, configured with its address (with a base path when slskd is served under one), an API key kept as the client's secret, slskd's downloads folder as slskd sees it, Axis's folder in it (the client's category, `axis-slskd` unless changed) and path mappings. Testing it SHALL ask, and only ask, whether slskd's authentication is on, its version, whether it runs as a relay agent (by asking a search of a fresh id, which a relay agent answers 403), whether it is logged in to Soulseek, and whether the path mapping leads to slskd's downloads folder, by an empty file that Axis writes into its folder, looks for in slskd's listing of that folder, and removes. A version below 0.26.0, a development build's `0.0.0`, another major version, or a version that cannot be read SHALL be a setup fault that names the version Axis needs. A relay agent SHALL be a setup fault. A 403 to any call SHALL be a setup fault of the client, never taken as a refusal of the network. slskd that is not logged in to Soulseek SHALL NOT fail the test. No call of the test SHALL reach the Soulseek network.

#### Scenario: A supported version, logged out
- **WHEN** an administrator tests an slskd 0.26.2 that is not logged in to Soulseek and whose downloads folder is mapped
- **THEN** the test passes, and the client's row says "Working, not logged in to Soulseek" with the version

#### Scenario: Too old
- **WHEN** an administrator tests an slskd 0.25.1
- **THEN** the client is shown as "Setup needed", saying that Axis needs slskd 0.26.0 or later

#### Scenario: A relay agent
- **WHEN** an administrator tests an slskd that answers 403 to a search of a fresh id
- **THEN** the client is shown as "Setup needed", saying that a relay agent takes no searches or downloads

#### Scenario: A 403 later
- **WHEN** the stand-in slskd answers 403 to a batch of a client that passed its test
- **THEN** the client is shown as "Setup needed", the existing notice of a failing client is made, and the Soulseek source is not stopped

#### Scenario: The mapping leads elsewhere
- **WHEN** the file that Axis writes through the path mapping is not in slskd's listing of Axis's folder
- **THEN** the client is shown as "Setup needed", naming the place on the volume that Axis wrote to, and Axis's file is removed

#### Scenario: Authentication off
- **WHEN** slskd says that its authentication is off
- **THEN** the test's result says that slskd takes any request without a key, and the test goes on

### Requirement: The slskd key is sent in a header only
The slskd client's key SHALL be sent only in the header `X-API-Key`, to the client's own address. It SHALL NOT be put in an address, a log line, a notice, a job row, a page or an error's text. The client's form SHALL link to slskd's page about its API keys and recommend a key made for Axis with the role `readonly` and its address range (`cidr`) limited to the one address that slskd sees Axis from. The form SHALL say that any slskd key, a read-only one too, can send messages and speak in rooms under the person's Soulseek account, read their conversations and cancel their transfers, that the address range is the real limit, and that behind a reverse proxy or a VPN container's network slskd sees that address. It SHALL say, when the address is plain HTTP, that a key sent over it can be read on the network. Axis SHALL make no call of slskd other than those that `design.md` section 15 lists.

#### Scenario: Every request
- **WHEN** Axis tests slskd, searches through it, fetches through it and removes a download from it
- **THEN** every request the stand-in slskd records carries the key in `X-API-Key` and nowhere else, every method and path it records is one of section 15's list, and no log line, job row or page holds the key

#### Scenario: An error that quotes the key
- **WHEN** slskd answers with an error whose text holds the key
- **THEN** the message Axis records and shows does not hold it

#### Scenario: The form's words
- **WHEN** an administrator opens the form of an slskd client
- **THEN** it recommends a key of the role `readonly` limited by `cidr` to Axis's address, and says what any slskd key can do under the account

### Requirement: An slskd download is a set of batches that Axis names
A release for slskd SHALL be a description that Axis writes: one peer, one folder, and for each of its disc folders (at most 6) its files, each with its size. The kind SHALL queue each disc folder as one batch, whose id Axis makes and records with the download before anything is sent, sent at least 30 seconds after the last, and whose destination Axis writes inside Axis's folder from the client's category and the first batch's id, with no text from the peer. The request that queues a batch SHALL have a time limit of 120 seconds. A batch that slskd answers already exists SHALL NOT be sent again. After any 409 or 500, or no answer, Axis SHALL read the batch by its id before deciding: it SHALL follow a batch that holds as many transfers as were sent, SHALL cancel and remove one that holds fewer and fail the download, and SHALL take one that holds none, or no batch, as a peer that could not be reached, with nothing held against the peer or the folder. A batch with no transfer SHALL NOT be followed and SHALL never be complete. A 400 SHALL put the folder on the album's blocklist with no end, and nothing SHALL be sent again for it. For this kind the reconciliation SHALL match a record by the ids recorded with it and never by a name, and SHALL count a batch as not found only 10 minutes after the record or after Axis's start, whichever is later; a download none of whose batches slskd has then SHALL be failed and SHALL NOT be sent again, and for a day a batch of it that slskd makes later SHALL be cancelled and removed as Axis's own, with Axis's folder of the download. A description of another shape, of more than 6 parts or 200 files, with two files of one name, or with a file's name that fails the music module's rules of names SHALL be refused, and nothing sent.

#### Scenario: A crash after the record
- **WHEN** the daemon stops after recording a download with its batch ids and before slskd answered
- **THEN** after the restart the kind reads each batch by its id no sooner than 10 minutes after the start, follows the download when slskd has every batch with all its transfers, cancels and removes what is there when it has only some, and fails the download without sending it again when it has none

#### Scenario: A batch made late
- **WHEN** a download was failed as not sent and the stand-in slskd then makes its batch
- **THEN** within the day the kind cancels and removes that batch's transfers and Axis removes the download's folder

#### Scenario: Two discs
- **WHEN** a release of one peer's folder with the disc folders "CD1" and "CD2" is sent
- **THEN** slskd is asked for two batches, whose destinations are `axis-slskd/<first batch id>/CD1` and `axis-slskd/<first batch id>/CD2`

#### Scenario: A hostile name in a description
- **WHEN** the kind is given a description with a file named with a `..` segment, or with two files of one name
- **THEN** it is refused, and slskd is not asked

#### Scenario: slskd refuses the batch
- **WHEN** the stand-in slskd answers 400 to a batch
- **THEN** the folder is on the album's blocklist with no end, the peer does not rest, and the stand-in records no second request for that folder

#### Scenario: A 500, and the batch is whole
- **WHEN** the stand-in slskd answers 500 to a batch and has it with every transfer that was sent
- **THEN** the kind reads the batch by its id and follows it

#### Scenario: A 500, and the batch is empty
- **WHEN** the stand-in slskd makes a batch, cannot connect to the peer and answers 500, so that the batch has no transfer
- **THEN** the download fails as a peer that could not be reached, the next release may be grabbed at once, and the batch is never followed or shown as complete

#### Scenario: A 500, and the batch is short
- **WHEN** the stand-in slskd answers 500 to a batch of twelve files and has it with five transfers
- **THEN** the five are cancelled and removed, and the download fails as slskd's

### Requirement: Axis acts only on its own batches at slskd
Tracking SHALL read each of Axis's batches at an slskd client by its id, and SHALL NOT read slskd's list of every transfer, or of one peer's transfers, its events, its conversations, its rooms, its options or its shares. Axis SHALL cancel, remove, count, list and show only transfers that carry the id of one of its own batches, and only searches whose id it made. The kind's list SHALL be of Axis's own batches only. For tracking it SHALL be whole, so that a batch that slskd does not have is found missing; for the Leftovers page it SHALL be marked partial, so that the page reads nothing else of slskd's and offers nothing around it for deletion. A call that waits for a peer SHALL NOT keep the client's other calls waiting. An slskd download SHALL be complete only when its batches hold as many transfers as Axis sent files, every one has succeeded and slskd's listing of each batch's destination holds a file of each transfer's size.

#### Scenario: The person's own transfers
- **WHEN** slskd holds transfers with no batch, which a person or another program queued, among them transfers of the same files as Axis's
- **THEN** Axis neither reads, cancels, removes, counts nor lists them, and the stand-in records no request for slskd's list of every transfer, for one peer's transfers, or for its events

#### Scenario: The Leftovers page
- **WHEN** an administrator opens the Leftovers page with an slskd client
- **THEN** only Axis's own batches are read from slskd, and nothing outside Axis's download folders is offered for deletion on slskd's account

#### Scenario: A batch that slskd no longer has
- **WHEN** slskd answers 404 for a batch of a download that Axis was following, at as many checks in a row as mark any client's download gone
- **THEN** the download is marked gone

#### Scenario: Succeeded before the file is moved
- **WHEN** every transfer of a batch has succeeded and slskd's listing of its destination lacks one file
- **THEN** the download stays in progress, and fails as slskd's after an hour if the file does not come

### Requirement: A fetch ended by slskd's restart is slskd's failure
When every failed transfer of an slskd download carries the exception by which slskd marks its own restart, the download SHALL fail as the client's, with nothing held against the peer or the folder. The kind SHALL then remove its own failed transfers from slskd's list at once and read the batch until each shows removed. Transfers that slskd queued again by itself, which carry no batch, SHALL be left alone, and the album's History SHALL say that slskd may fetch those files again by itself, outside Axis's folder.

#### Scenario: slskd restarts during a fetch, and Axis removes first
- **WHEN** slskd restarts while a batch of Axis's is queued at a peer, fails it with "Application shut down", and Axis reads the batch before slskd logs in again
- **THEN** the download fails as slskd's, Axis's transfers of the batch are removed, at its login the stand-in slskd queues none of those files again, and the folder is not on the album's blocklist

#### Scenario: slskd restarts, and queues again first
- **WHEN** slskd restarts during a fetch and queues the same files again with no batch before Axis reads the batch
- **THEN** the download fails as slskd's, Axis's own transfers are removed, the stand-in records no request that cancels or removes the new transfers, and the album's History says that slskd may fetch those files by itself

### Requirement: An slskd download's folder is removed by Axis
After the import of an slskd download, and after any failure, the kind SHALL remove each transfer of its batches from slskd's list: a transfer not yet completed SHALL be cancelled first and removed by a second request once it reads completed, and the removal SHALL be done only when the batch shows each transfer removed. Axis SHALL remove the download's folder in Axis's folder through the volume write layer, following no link. No file outside the download's folder SHALL be removed, and slskd's own removal of files SHALL NOT be used.

#### Scenario: After the import
- **WHEN** an slskd download has been imported
- **THEN** its transfers show removed in its batches, its folder in Axis's folder is gone, and every other folder in slskd's downloads folder is as it was

#### Scenario: Cancelled, then removed
- **WHEN** a fetch fails while one of its transfers is still queued at the peer
- **THEN** Axis cancels it, the stand-in slskd keeps it in its list as cancelled, and Axis asks again once it reads completed, until the batch shows it removed
