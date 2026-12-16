# An adversarial review of every part of Axis

## Why

The request portal was attacked on purpose before it was let near the internet: a reading of its code by someone who did not write it, then a live attack on a running copy. That found six faults that the ordinary tests and reviews had not. No other part of Axis has had the same treatment. The other parts read text and files that Axis does not control (the answers of indexers, providers and download clients, the names of releases, the files of a download, a plugin's output), they hold the keys of a person's services, and they move and delete files in a person's library.

A review of a change reads that change. This review is different in kind: its reader wants Axis to do harm, takes one part at a time as it stands, and proves each finding with the input that produces it. The owner asked for it for the whole repository on 2026-12-16.

## What changes

- Each part of Axis is attacked once, in the order of the table in `tasks.md`: the parts that outside text and files reach first, and the parts that touch a person's files before the rest.
- The attacker is someone who wrote none of the code under attack. The work is done on a copy of the code and on a test installation with made-up titles, never on a person's library or against a real outside service.
- A finding counts when the input or the sequence of events that produces it is written down. It is closed by a test that fails before its fix and passes after, or it is recorded as a known limit with the owner's agreement.
- Each part ends in a short report in the repository's documents, with made-up values only: what was attacked and how, each finding, and what was not attacked.
- The fuzz targets of each part are checked too: that each reaches the code it names and asserts what the database and the file system need of a result, not only that nothing crashes.
- The request portal is not attacked again from the start. Only what changed in it since its review of 2026-11-28 is covered.
- The Books module has its own check, section 12 of `add-books-module`, which follows the same rules and is counted here as one part.
- The deployment guide gains a statement of what the review covered and what it left, and a check keeps that statement in step with the reports.

## Impact

- Capabilities: `user-documentation`.
- Files: reports among the documents, `deploy/README.md`, a check of the statement, and whatever each finding's fix and test touch.
- Behavior that differs: none until a finding is fixed. Each fix is a change of its own with its own tests.
- Cost: each part is one reading by one agent, and a live attack only where a part answers the network. The parts are done one at a time, and the owner chooses when each starts.
- Not covered: the security of the services beside Axis (a download client, an indexer manager, a media server, a reverse proxy), the host's own configuration, and an attacker who already has the administrator's password or a shell on the server.
