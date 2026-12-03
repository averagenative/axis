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

## 5. Documents

- [x] 5.1 The workflow's header, the Makefile's header, `README.md` ("The checks on GitHub"), `openspec/project.md`.

## 6. Proof

- [x] 6.1 On a developer's machine, `make check TEST_SHARD=K/4` for K from 1 to 4, one after another: every program ran in exactly one shard, and only its own programs were linked.
- [x] 6.2 `make check-without-tests` from an empty `build/fuzz`.
- [x] 6.3 `make check-shards` fails on a `tests/shard.sh` changed to drop a program or to run one in two shards.
- [ ] 6.4 Scenario "One shard fails" and the time of each job: the first run of the pull request on GitHub.
- [ ] 6.5 Scenario "A run is cancelled": not tried; it follows from `if: always()` and the test of both results.
- [x] 6.6 `openspec validate checks-in-shards --strict`.
