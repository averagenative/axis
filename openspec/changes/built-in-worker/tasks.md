# Tasks

## 1. The worker

- [x] 1.1 `token_fd` / `AXIS_WORKER_TOKEN_FD`: a fourth source of the token, a descriptor of 3 or more read once to its end and closed, refused with another source; never logged

## 2. The table and the API

- [x] 2.1 Migration 0099: `worker.built_in`, at most one; `make schema-manifest`
- [x] 2.2 `axis_worker_store_ensure_built_in()`: the row made at start (`this-server`, or the next free `this-server-N`), a random hash nobody knows; revoke refuses it; the list says which row it is
- [x] 2.3 `axis_worker_api_set_built_in()`: loopback only, no `disc.assemble`, the deferral in its claims (`AxisJobRemoteFilter.defer_s` and its floor), `axis_worker_api_note_resumed()` for the floor
- [x] 2.4 The claim's SQL: a job passed over while it is fresh and another connected worker could take it

## 3. The supervisor

- [x] 3.1 `src/api/axis-worker-builtin.c`: the program beside `axisd`, the address from the listener, the disks with a marker, the folders in the data directory, the environment built from nothing, the options passed on
- [x] 3.2 The start: a token per start into a pipe at descriptor 3, its hash in memory, revoked in memory while no child runs; process group, parent-death signal, lowest priorities
- [x] 3.3 The log relayed line by line into `axisd`'s log
- [x] 3.4 The settings followed: `convert.on_this_server`, `convert.checks_where`, `convert.on_this_server_threads`, `sandbox.mode`; the disks followed
- [x] 3.5 Back-off (5 s doubling to 5 min, reset after 10 min), the state and its words, thread-safe for the pages and notices
- [x] 3.6 The stop: SIGTERM when turned off; at the daemon's stop, first, while the API answers, at most 20 s, then SIGKILL

## 4. Settings

- [x] 4.1 `convert.on_this_server` (on) and `convert.on_this_server_threads` (0: half the processors)
- [x] 4.2 `AXIS_SETTING_DEPLOYMENT`: a setting that `axis_settings_give()` may give though it is no secret; the Settings page shows a given value
- [x] 4.3 `[convert] on_this_server` / `AXIS_CONVERT_ON_THIS_SERVER` in the configuration, given at start

## 5. Pages and notices

- [x] 5.1 The Workers page: "This server" first, its state, no Revoke, the setting named; the route refuses it; the introduction
- [x] 5.2 The notice `worker.built_in`; `worker.silent` leaves the built-in row out
- [x] 5.3 The run's words for no worker, and a conversion's progress while it waits, say why this server's own worker takes no work (`axis_conversions_set_this_server()`)

## 6. The daemon

- [x] 6.1 `axisd`: the row ensured, the supervisor made after the worker API, started once the daemon serves, told of the registration and of the resume, stopped before the listener closes

## 7. Tests

- [x] 7.1 `tests/test-worker-builtin.c`: converts, off by the setting, worker_only, restart with back-off, missing program, the token hidden, loopback only, the preference, the token from a descriptor, the page
- [x] 7.2 `axis-test-offline.c`: every test's `axisd` has `AXIS_CONVERT_ON_THIS_SERVER=off` unless the test sets it
- [x] 7.3 The new key and its giving in `test-worker-builtin` (`/worker/builtin/given`); a given setting that is no secret on the page in `test-web-settings`; a run's words in `test-conversion-runs`

## 8. Documents

- [x] 8.1 `docs/10-convert-a-whole-library.md`, `docs/11-run-conversions-on-a-worker.md`, `docs/01-install-and-look-read-only.md`
- [x] 8.2 `deploy/README.md`, the Compose and Kubernetes examples' notes, `data/axis.conf.example`
- [x] 8.3 `openspec/project.md`: the decision, the binaries, the capability, the known limits

## 9. Put right from the review (2026-12-01)

- [x] 9.1 Its registration keeps the row's pause; only a person's Resume ends it; its words (`AXIS_WORKER_BUILT_IN`) and the card's say so
- [x] 9.2 No child while conversion work is held after a start, not even to measure; a resume starts it; a child that has not registered is killed at once when turned off or when the daemon stops
- [x] 9.3 The daemon's stop: the gate serves only the worker API, the job queue's stop begins (`axis_job_queue_stop_begin()`), then the child (10 s, then SIGKILL), all within the job queue's grace
- [x] 9.4 The token only from a loopback peer with no forwarding header
- [x] 9.5 A restart for a new disk, thread cap or sandbox mode waits until it holds no job (the API's leases, its claims held meanwhile); the disks compared as a set
- [x] 9.6 A loopback listen address used as it is; the notice when a child has not registered in 2 minutes
- [x] 9.7 The notice for exits in a row kept, with its time, until a registration
- [x] 9.8 The worker not dumpable before it reads its token
- [x] 9.9 `oom_score_adj` 1000 for the child and its ffmpeg; a SIGKILL's reason names memory
- [x] 9.10 systemd's `KillMode=mixed` in the deployment notes
- [x] 9.11 The default thread cap from the cgroup's CPU quota
- [x] 9.12 The deferral's floor as an age, by the database's clock
- [x] 9.13 The standby pair: only the lock holder runs one; written down
- [x] 9.14 `on_resume` cleared at stop; the daemon's `PATH` passed on; the kept measurement keyed by the sandbox on or off
- [x] 9.15 `init: true` on the Compose example's `axis` service; Kubernetes' zombies written down (no `shareProcessNamespace`)
- [x] 9.16 Tests: held, paused-kept, disk-added, register-overdue, kill-after-wait, cgroup-cpus, daemon-stops-mid-job, parent-death; local proxies in loopback-only; the API's deferral in preference; the notice through restarts; the URL of a loopback address
- [x] 9.17 The untrue sentences of the documents and this design
