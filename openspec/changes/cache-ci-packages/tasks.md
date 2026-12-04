# Tasks

## 1. The packages, once

- [x] 1.1 `tests/ci-packages.sh install JOB` and `list JOB`: the lists of the five jobs that install packages, the archive folder, the retry and timeout options
- [x] 1.2 The workflow calls it, with a restore step before and a save step (on `main` only) after, and a step limit of 10 minutes
- [x] 1.3 The header of the workflow says what is cached, the key, and why only `main` saves

## 2. Proof

- [x] 2.1 The script under `sh` with a stub for apt and sudo: the right options and lists for each job; an unknown job fails
- [x] 2.2 The script against real apt in a container: the first run downloads, the second downloads nothing
- [x] 2.3 `make check-documents`, `make check-shards`, and `tests/documents-only.sh` on the two paths
- [ ] 2.4 First run on GitHub after the merge: each job misses the cache, installs normally and saves it (on `main`)
- [ ] 2.5 Second run: each job hits the cache, and the step downloads nothing
