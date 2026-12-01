# Tasks

## 1. The worker

- [ ] 1.1 `token_fd` / `AXIS_WORKER_TOKEN_FD`: a fourth source of the token, a descriptor of 3 or more read once to its end and closed, refused with another source; never logged

## 2. The table and the API

- [ ] 2.1 Migration 0099: `worker.built_in`, at most one; `make schema-manifest`
- [ ] 2.2 `axis_worker_store_ensure_built_in()`: the row made at start (`this-server`, or the next free `this-server-N`), a random hash nobody knows; revoke refuses it; the list says which row it is
- [ ] 2.3 `axis_worker_api_set_built_in()`: loopback only, no `disc.assemble`, the deferral in its claims (`AxisJobRemoteFilter.defer_s` and its floor), `axis_worker_api_note_resumed()` for the floor
- [ ] 2.4 The claim's SQL: a job passed over while it is fresh and another connected worker could take it

## 3. The supervisor

- [ ] 3.1 `src/api/axis-worker-builtin.c`: the program beside `axisd`, the address from the listener, the disks with a marker, the folders in the data directory, the environment built from nothing, the options passed on
- [ ] 3.2 The start: a token per start into a pipe at descriptor 3, its hash in memory, revoked in memory while no child runs; process group, parent-death signal, lowest priorities
- [ ] 3.3 The log relayed line by line into `axisd`'s log
- [ ] 3.4 The settings followed: `convert.on_this_server`, `convert.checks_where`, `convert.on_this_server_threads`, `sandbox.mode`; the disks followed
- [ ] 3.5 Back-off (5 s doubling to 5 min, reset after 10 min), the state and its words, thread-safe for the pages and notices
- [ ] 3.6 The stop: SIGTERM when turned off; at the daemon's stop, first, while the API answers, at most 20 s, then SIGKILL

## 4. Settings

- [ ] 4.1 `convert.on_this_server` (on) and `convert.on_this_server_threads` (0: half the processors)
- [ ] 4.2 `AXIS_SETTING_DEPLOYMENT`: a setting that `axis_settings_give()` may give though it is no secret; the Settings page shows a given value
- [ ] 4.3 `[convert] on_this_server` / `AXIS_CONVERT_ON_THIS_SERVER` in the configuration, given at start

## 5. Pages and notices

- [ ] 5.1 The Workers page: "This server" first, its state, no Revoke, the setting named; the route refuses it; the introduction
- [ ] 5.2 The notice `worker.built_in`; `worker.silent` leaves the built-in row out
- [ ] 5.3 The run's words for no worker, and a conversion's progress while it waits, say why this server's own worker takes no work (`axis_conversions_set_this_server()`)

## 6. The daemon

- [ ] 6.1 `axisd`: the row ensured, the supervisor made after the worker API, started once the daemon serves, told of the registration and of the resume, stopped before the listener closes

## 7. Tests

- [ ] 7.1 `tests/test-worker-builtin.c`: converts, off by the setting, worker_only, restart with back-off, missing program, the token hidden, loopback only, the preference, the token from a descriptor, the page
- [ ] 7.2 `axis-test-offline.c`: every test's `axisd` has `AXIS_CONVERT_ON_THIS_SERVER=false` unless the test sets it
- [ ] 7.3 `test-config`: the new key; `test-settings`: a given setting that is no secret

## 8. Documents

- [ ] 8.1 `docs/10-convert-a-whole-library.md`, `docs/11-run-conversions-on-a-worker.md`, `docs/01-install-and-look-read-only.md`
- [ ] 8.2 `deploy/README.md`, the Compose and Kubernetes examples' notes, `data/axis.conf.example`
- [ ] 8.3 `openspec/project.md`: the decision, the binaries, the capability, the known limits
