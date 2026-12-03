# Tasks

## 1. Measure

- [x] 1.1 Read the logs of two passing runs of the job `make check` (2026-12-03): 4 minutes to install and compile, 40 and 54 for the test programs four at a time, 18 and 28 for the fuzz targets' compile; and of one run of `make fuzz`: 14 minutes to compile, 6 to run.

## 2. The fuzz targets' compile

- [x] 2.1 `FUZZ_LIB_OBJECTS`: each parser of `FUZZ_LIB_SOURCES` compiled once under `build/fuzz/obj`, with the targets' flags, and linked into every target.
- [x] 2.2 `make -jN check fuzz` and `make -jN check-without-tests fuzz`: those objects wait for the `check` that compiles them, as the targets do.
- [x] 2.3 Proof: two targets built both ways have the same machine code and the same coverage on their seed corpus.

## 3. Shards

- [x] 3.1 `tests/shard.sh`: shard K of N, the longest first; `--check N`.
- [x] 3.2 `tests/test-times.txt`: the times of the runs of 1.1, with how to write it again.
- [x] 3.3 `TEST_SHARD=K/N` in the Makefile: `make test` builds and runs the programs of that shard only; `make check` runs only them; a wrong value stops make.
- [x] 3.4 `make check-without-tests`, and `make check-shards` in it and in `make check`.
- [x] 3.5 Without `TEST_SHARD`, `make test` gives the same commands as before.

## 4. The workflow

- [x] 4.1 The jobs **check 1/4** to **check 4/4** (a matrix that does not stop on the first failure), **check, all but the tests**, and **make check**, which needs them, runs always and fails unless all passed.
- [x] 4.2 Each shard checks that the matrix lists the shards 1 to N in order, names the tests that skipped themselves, and keeps its logs as `check-K-logs` when it fails.
- [x] 4.3 The timeouts sized for the new times; the times of the fuzz job written again.

## 5. Documents only, and superseded runs

- [x] 5.1 What reads the documents at build or test time: `tests/test-plugin-docs.c` (the plugin pages, `docs/README.md`, and every file those pages link to), `tests/test-plugin-events.c` (`docs/PLUGIN-EVENTS.md`), `make check-portal-review` (the README files of `deploy/` and one page), `make check-made-up` (every tracked file). Not read: the README files of `deploy/` by `make check-examples` (it carries their commands as copies of its own), anything by the image's build, the web interface (it leaves `README.md` and `LICENSE*` out), and man pages (none).
- [x] 5.2 `tests/documents-only.sh`: the allow list, and why each part of it is safe.
- [x] 5.3 `tests/gate.sh`: whether a gate passed, from the decision and the results of its jobs.
- [x] 5.4 `tests/check-documents-only.sh` (`make check-documents-only`, in `make check`): both scripts on made-up input, and no page a test program reads on the list; it fails when one such page is put on the list.
- [x] 5.5 `make check-documents`, and the targets of it in `NO_HOST_BUILD_GOALS`: it runs with no `-dev` package installed.
- [x] 5.6 The jobs **decide which checks run** and **check the documents**; the heavy jobs skipped for documents alone and run when the decision fails; the four gates run `tests/gate.sh`; the `concurrency` group.
- [x] 5.7 The decision's step on a made-up repository: a page, a source file, a file moved into `docs/`, a push of two commits, a push with no commit before it, a commit before it that cannot be fetched, a run started by hand.

## 6. Documents

- [x] 6.1 The workflow's header, the Makefile's header, `README.md` ("The checks on GitHub"), `openspec/project.md`.

## 7. Proof

- [x] 7.1 On a developer's machine, `make check TEST_SHARD=K/4` for K from 1 to 4, one after another: every program ran in exactly one shard, and only its own programs were linked.
- [x] 7.2 `make check-without-tests` from an empty `build/fuzz`.
- [x] 7.3 `make check-shards` fails on a `tests/shard.sh` changed to drop a program or to run one in two shards.
- [ ] 7.4 Scenario "One shard fails" and the time of each job: the first run of the pull request on GitHub.
- [ ] 7.5 Scenario "A page of the guide": a pull request of documents only on GitHub; the time it takes.
- [ ] 7.6 Scenarios "A run is cancelled" and "Two pushes to a pull request": a second push to a pull request while its first run runs; that the cancelled run's gates fail or are cancelled.
- [x] 7.7 `openspec validate checks-in-shards --strict`.
