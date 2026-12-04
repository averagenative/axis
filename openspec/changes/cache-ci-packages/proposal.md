# Cache the packages of the checks on GitHub

## Why

In one run, the step "Install the packages" of a job took 21 minutes instead of about 1: the Ubuntu mirror the runner used served a few hundred kilobytes a minute and ignored two requests for the ffmpeg package. Every job of `.github/workflows/checks.yml` fetches its packages from that mirror, and a stalled one held a runner for the time of the job's whole limit.

## What changes

- `tests/ci-packages.sh` holds the package list of each job, once. The jobs call `sh tests/ci-packages.sh install JOB`; the workflow names no package.
- The downloaded `.deb` files are kept in one folder and cached with `actions/cache` (pinned by commit SHA). The key is the runner image, the job, the hash of `tests/ci-packages.sh` and the ISO week; a run with no cache of its key restores the newest one of an older week. apt uses the folder as its archive (`Dir::Cache::Archives`), so a warm cache downloads nothing, or only the files that changed, and `autoclean` drops the files a newer version replaced. `apt-get update` still runs.
- apt retries a download three times and gives up on a silent connection after 30 seconds, and the step stops after 10 minutes, so a bad mirror fails the job early with its messages in the log.
- Only runs of `main` save a cache. A pull request restores the caches of `main`; a cache that a pull request saves is seen by that pull request alone, and would only use the repository's 10 GB.
- The job "check the documents" keeps its install of `make` and `python3` for a day when the runner lacks them: it installs nothing on a normal day. The pip install of podman-compose in the examples job is not cached.

## Impact

`tests/ci-packages.sh` is a program, not a document, so a change of it gets every check (`tests/documents-only.sh` lists `tests/` as code). No migration.
