## ADDED Requirements

### Requirement: make check runs in shards on GitHub
`make check TEST_SHARD=K/N` SHALL build and run the test programs of shard K of N only, and `make check-without-tests` SHALL run everything else that `make check` runs. The Makefile SHALL make the split, the same every time, with every test program in exactly one shard and a new program in one without being named anywhere; `make check` SHALL check that the shards together run every program once. Without `TEST_SHARD`, `make check` SHALL run every test program. On GitHub, each shard and the rest SHALL run in jobs of their own that do not stop each other, and the job named `make check` SHALL pass only when all of them passed: it SHALL run whatever happened to them, and SHALL fail when one of them failed, was cancelled or did not run.

#### Scenario: One shard fails
- **WHEN** a test program of shard 2 fails on GitHub
- **THEN** the other shards and the rest run to their end, the job named `make check` fails, and the failed program's log is in the log of the job of shard 2

#### Scenario: A run is cancelled
- **WHEN** a run is cancelled while the shards run
- **THEN** the job named `make check` fails or is cancelled, and is not skipped

#### Scenario: A new test program
- **WHEN** a test program is added and not named in `tests/test-times.txt`
- **THEN** it runs in exactly one shard, and `make check-shards` passes

#### Scenario: The same shard on a developer's machine
- **WHEN** a developer runs `make check TEST_SHARD=3/4`
- **THEN** exactly the test programs of the job **check 3/4** run

### Requirement: A change of documents alone skips the heavy checks on GitHub
The checks on GitHub SHALL decide from the files a change touches whether it holds documents only: for a pull request, the pull request merged into `main` against `main`; for a push to `main`, `main` after the push against `main` before it; a file moved SHALL count as both its paths. One list, `tests/documents-only.sh`, SHALL say what is a document, and SHALL leave out every file that a build, a test program, the image or the examples read. For a change of documents only, the test programs, the fuzz targets, the image and the examples SHALL be skipped, and the checks that read the documents and build nothing (`make check-documents`) SHALL run. Each of the four gates SHALL count a job as passed only when it passed, or was skipped because the decision said documents only. When the decision fails, every check SHALL run. `make check` SHALL fail when a page that a test program reads would count as a document.

#### Scenario: A page of the guide
- **WHEN** a pull request changes `docs/03-connect-indexers-and-download-clients.md` alone
- **THEN** the shards, the fuzz targets, the image and the examples are skipped, **check the documents** runs, and the four gates pass when it passed

#### Scenario: A page and a source file
- **WHEN** a pull request changes a page of the guide and a file under `src/`
- **THEN** every check runs

#### Scenario: A page that a test program reads
- **WHEN** a pull request changes `docs/28-write-a-plugin.md`, whose samples `tests/test-plugin-docs.c` compiles
- **THEN** every check runs

#### Scenario: A file moved into docs
- **WHEN** a pull request moves a file from `src/` to `docs/`
- **THEN** every check runs

#### Scenario: The decision fails
- **WHEN** the job **decide which checks run** fails
- **THEN** every check runs, and the gates pass only when those jobs passed

#### Scenario: A job skipped for another reason
- **WHEN** a job that a gate waits for is skipped, and the decision did not say documents only
- **THEN** that gate fails

### Requirement: A newer push to a pull request cancels the older run
The runs of one pull request SHALL form one group in which a new run cancels the run before it. A run on `main`, or one started by hand, SHALL never be cancelled or replaced by another run. The gates of a cancelled run SHALL fail or be cancelled, and SHALL never pass or be skipped.

#### Scenario: Two pushes to a pull request
- **WHEN** a second commit is pushed to a pull request while the run of the first still runs
- **THEN** the run of the first is cancelled, its four gates fail or are cancelled, and the run of the second decides whether the pull request can be merged

#### Scenario: Two merges in a row
- **WHEN** two pull requests are merged into `main` one minute apart
- **THEN** both runs on `main` run to their end
