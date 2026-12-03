# Run make check on GitHub in shards

## Why

On a GitHub runner the job `make check` took 59 to 88 minutes, while the other three gates took 12 to 35. A pull request waited an hour or more for it. Where the time went, from the logs of two passing runs of 2026-12-03:

| Part | Minutes |
| --- | --- |
| Install the packages and compile, under both sanitizers | 4 |
| The 174 test programs, four at a time on four processors | 40 and 54 |
| The fuzz targets' compile | 18 and 28 |

The test programs already ran four at a time and kept the four processors busy: their times add up to four times the wall time. More of them at once on the same runner would only make each slower. The fuzz targets' compile was waste: each of the 69 targets compiled all of the 105 parsers it is linked with, so every parser was compiled 69 times. The job `make fuzz` did the same, in 11 to 28 of its 22 to 35 minutes.

## What changes

- The fuzz targets compile each parser once, under `build/fuzz/obj`, and link the same object into every target. The targets are the same programs: on a developer's machine, two of them had byte-identical machine code and the same coverage on their seed corpus before and after. The compile of all of them took 12 seconds on 6 processors, against 28 seconds for one target before.
- `make check TEST_SHARD=K/N` builds and runs only the test programs of shard K of N, the longest first, and nothing else. `tests/shard.sh` splits the programs: from the longest to the shortest, each to the shard with the least time so far. The times are those of a runner, in `tests/test-times.txt`; a program it does not name counts as 30 seconds. The split is the same every time, every program is in exactly one shard, and a new program joins one without being named anywhere.
- `make check-without-tests` runs everything else that `make check` does: the checks of the source, the check of the shards, and the fuzz targets' compile.
- `make check-shards` checks that the shards together run every test program exactly once, for every N from 1 to 8. `make check` runs it.
- Without `TEST_SHARD`, `make check` and `make test` run every program in the order of their names, as before.
- On GitHub, `make check` becomes six jobs: **check 1/4** to **check 4/4** run the four shards, each on a runner of its own; **check, all but the tests** runs `make check-without-tests`; and the job **make check** waits for the five and passes only when all five passed. It runs whatever happened to them, so that it fails, and is not skipped, when one of them failed, was cancelled or did not run. The branch's protection keeps asking for the four gates by their names.

## Measured, and expected

On a developer's machine with 16 processors, six programs at a time, the four shards ran one after another from an empty build directory: 528, 330, 212 and 245 seconds, every one of the 174 programs in exactly one shard, and each shard linked only its own programs. `test-conversion` alone took 484 of the first shard's 528 seconds. `make check-without-tests` took 22 seconds, the fuzz targets' compile included.

Not yet measured on GitHub; the first run of the pull request measures it. A shard has about a quarter of the tests' time (10 to 13 minutes) and the compile of its own programs, but no less than its longest program: `test-conversion` took 12 to 16 minutes on a runner. So `make check` should take 17 to 21 minutes, and `make fuzz` about 10. Splitting `test-conversion` is the next step for anyone who wants less. `make fuzz` stays one job: in two it would still end before `make check`.

A run now has nine jobs instead of four, but uses fewer runner minutes than before (about 100 to 115 instead of 110 to 150), because the fuzz targets compile in a minute. Several runs at once may wait for a free runner sooner, as GitHub limits how many jobs of an account run at a time.

## Impact

- Capabilities: `deployment` (how the gates run on GitHub).
- Build: `Makefile`, `rules.mk`, `tests/shard.sh` (new), `tests/test-times.txt` (new).
- Workflow: `.github/workflows/checks.yml`.
- Documents: `README.md`, `openspec/project.md`.
- Behavior that differs: none in Axis.
