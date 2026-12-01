# Design

## Decisions made before the design

The owner's lead decided these on 2026-12-01; the design follows them and does not reopen them.

1. **A built-in worker, not encoding in the daemon.** `axisd` starts and supervises `axis-worker` as a child process: the same binary and the same protocol, so the daemon still takes no worker's word, the helpers' sandbox applies, and nothing about the checks changes. It talks to the daemon over loopback with a token `axisd` makes and keeps itself (never shown, never logged, not in the environment of other helpers, handed over by a pipe or an inherited descriptor, never by `argv` or a file others can read), and it uses the daemon's own disks at the daemon's own paths, so file identities hold and no sshfs-style relaxation is needed.
2. **On by default**, since nothing converts unless a person starts a conversion, a trial, a run or a sample measurement. **Never started while `convert.checks_where` is `worker_only`** ("this server does no heavy work"). A new setting, `convert.on_this_server`, turns it off by itself. Changing either setting while Axis runs starts or stops it, and a stop lets the current job be given back, as a worker's stop does.
3. **Gentle by default**: the lowest CPU and I/O priority, and a thread cap of about half the processors through the worker's existing `ffmpeg_threads`, settable. A remote worker that proved the file's disk and is connected is preferred over the built-in one: the simplest correct way with the existing claim, or, if true preference is costly, a cheap rule such as the built-in worker waiting some seconds before it claims.
4. **Hardware encoders**: the built-in worker uses what the container was given (a render node or an NVIDIA device), exactly as a worker does; no new option beyond what workers already read.
5. The Conversion workers page shows it as this server's own ("This server"); it cannot be revoked there (the setting turns it off, and the page says so). Run and conversion pages that say "waiting for a worker" say the true reason when the built-in one is off or paused after an encoder crash.
6. The DVD assembly's "on this server" path (`dvd-disc-folders`) is not routed through the built-in worker now, though that could simplify it: later. Another change works in that area (`disc_no_worker`, `import.disc`, `tests/test-import-disc.c`).
7. If `axis-worker` is missing from the image or cannot start, `axisd` carries on, raises a Needs attention notice, and says why on the workers page.

## The pieces

| Piece | Where | Does |
| --- | --- | --- |
| The supervisor | `src/api/axis-worker-builtin.c` (new) | decides whether the child should run, starts it, hands it its token, relays its log, restarts it with back-off, stops it, says its state |
| The worker API | `src/api/axis-worker-api.c` | knows which worker is the built-in one: loopback only, no DVD assembly, the preference rule in its claims |
| The claim | `src/jobs/axis-job-lifecycle.c` | the preference rule as a condition of the remote claim (`AxisJobRemoteFilter.defer_s`) |
| The worker table | `src/api/axis-worker-store.c`, migration 0099 | the one built-in row (`worker.built_in`), never revoked |
| The worker | `clients/worker/axis-worker-config.c` | a fourth source of the token: a descriptor (`AXIS_WORKER_TOKEN_FD`) |
| The pages | `src/web/axis-web-workers.c`, `src/web/axis-web-conversions.c`, `src/transcode/axis-conversion-run-step.c` | the "This server" card, the notice, the true reason of a wait |
| The settings | `src/transcode/axis-conversion.c`, `src/core/axis-config.c`, `src/core/axis-settings.c` | `convert.on_this_server`, `convert.on_this_server_threads`, `AXIS_CONVERT_ON_THIS_SERVER` |
| The wiring | `src/axisd/main.c` | made after the worker API, started once the daemon serves, stopped before the listener closes |

## The child

### Which program

`axis-worker` in the same folder as the running `axisd` (the folder of `/proc/self/exe`): `/usr/bin/axis-worker` in the image and in a package, `build/<variant>/axis-worker` in a build tree. `PATH` is never searched, so a folder earlier on the path cannot put another program there. A program that is missing or cannot be run is not started; the state says which path was looked for and why.

### How it is started

From the main loop with `g_spawn_async_with_pipes_and_fds()`, no shell, `argv` of the program alone. In the child, before exec:

- its own process group (a signal to `axisd`'s group, a terminal's Ctrl-C for one, does not reach it; the supervisor signals it alone);
- `PR_SET_PDEATHSIG` with `SIGTERM`, and a check that its parent is still `axisd`: a child whose daemon was killed gives its work back and exits rather than run on;
- the lowest CPU priority (nice 19) and the idle I/O class. Every program it starts inherits both, and the probe runner sets them again for each helper.

GLib closes every descriptor in the child but 0, 1, 2 and the ones it is given: none of the daemon's sockets, database connections or files reach it. Standard input is `/dev/null`, standard output is discarded, and standard error is a pipe the supervisor reads.

### The environment

Built from nothing, not inherited: the daemon's environment can hold the database URL, the first administrator's password, the metrics token and the providers' keys, and none of them is the worker's business. The child gets:

| Variable | Value |
| --- | --- |
| `PATH` | `/usr/local/bin:/usr/bin:/bin` |
| `HOME`, `LC_ALL` | its state folder, `C` |
| `AXIS_WORKER_URL` | `http://127.0.0.1:PORT` (or `[::1]`), see below |
| `AXIS_WORKER_TOKEN_FD` | `3` |
| `AXIS_WORKER_VOLUMES` | the daemon's disks, see below |
| `AXIS_WORKER_SCRATCH`, `AXIS_WORKER_STATE` | `<data>/this-server/scratch`, `<data>/this-server/state` |
| `AXIS_WORKER_MAX_JOBS` | `1` |
| `AXIS_WORKER_FFMPEG_THREADS` | the setting, or half the processors (at least 1) |
| `AXIS_WORKER_SANDBOX` | the daemon's `sandbox.mode` |
| `AXIS_WORKER_LOG_LEVEL` | the daemon's log level |
| passed on when `axisd` has them | `AXIS_WORKER_ENCODER_FAMILIES`, `AXIS_WORKER_DECODE_ON_GPU`, `AXIS_WORKER_FFMPEG`, `AXIS_WORKER_FFPROBE`, `AXIS_CORE_DUMPS`, and the sanitizers' `ASAN_OPTIONS`, `UBSAN_OPTIONS`, `LSAN_OPTIONS` |

The four worker options passed on are what decision 4 means by "what workers already read": the GPU reaches the child as it reaches `axisd` (the container's devices), the worker measures its encoders at start and uses what works, and a person who wants it on the GPU only, or decoding there too, says so with the worker's own variables on the `axis` service. The worker's ffmpeg gets its own minimal environment from the probe runner, as on any worker.

### The token

At each start the supervisor makes a new token (`axis_random_token()`, 32 random bytes), puts its SHA-256 in the in-memory token store under the built-in worker's id, writes the token into a pipe made close-on-exec, closes the pipe's write end, wipes the token from its memory, and gives the read end to the child as descriptor 3. The pipe holds 43 bytes, far below its capacity, so nothing blocks. The child reads it to its end (`AXIS_WORKER_TOKEN_FD`), closes it, and checks its form as for any token. Then:

- it is on no command line (`/proc/<pid>/cmdline` is the program alone), in no environment (`AXIS_WORKER_TOKEN_FD=3` names a descriptor, not a secret), in no file, and in no log line (the worker never logs its token; the relayed lines go through `axisd`'s log as any other);
- the descriptor is closed once read, and every other helper (`axisd`'s ffprobe and yt-dlp, the worker's ffmpeg) is started with descriptors closed anyway; the pipe is close-on-exec in `axisd` from the moment it is made, so a helper `axisd` starts on another thread at that moment does not get it;
- the database never holds it: the built-in row's `token_hash` is the hash of random bytes nobody knows, made once, and the store's entry is replaced in memory at each start;
- while the child does not run (off, stopped, between restarts) its entry is marked revoked in memory, so a token of a child that ended is refused at once;
- the worker API refuses a request with it from an address that is not loopback (`403`, "this server's own worker answers on this machine only"): the client address is the one the auth middleware works out, so a request forwarded by a trusted proxy is judged by the address it was forwarded for.

Both programs are not dumpable unless `AXIS_CORE_DUMPS=1`, so another process of the same user (a helper without Landlock among them) cannot read the token from either one's memory.

Considered and not taken: a file in the data directory (it would exist on disk, however briefly, and a crash between write and unlink would leave it); `argv` or the environment (readable by the user's other processes, and copied into crash reports and `ps`); a socket pair carrying the whole API (the worker's HTTP client would need a transport of its own, a second code path for one worker).

### The address

The child reaches the daemon's own listener: `127.0.0.1` when `axisd` listens on `0.0.0.0` or a loopback address, `[::1]` for `::` or `::1`, `localhost` as given. When `axisd` listens only on another address (`AXIS_LISTEN_HOST=192.0.2.10`), loopback does not reach it, and the child would need plain http to an address that is not loopback: it is not started, and the state says to listen on `0.0.0.0` or a loopback address too. The image listens on `0.0.0.0`.

### The disks

`AXIS_WORKER_VOLUMES` is the path of every disk the daemon knows that has a marker, whatever its state now: a disk that is offline is not proved, and the worker proves it again at each check (every minute), so one that comes back is used without a restart. A disk without a marker yet is left out (no worker can prove it). A path with a comma in it (the variable's separator) is left out and logged. The worker proves each path by its marker as any worker does, so the built-in one is offered only the disks it proved, at the daemon's paths, with the daemon's file identities.

When a disk is added, removed or moved, or gets its marker, the set of paths changes, and the supervisor restarts the child: it gives back what it was converting (unspent) and registers again with the new list.

### Scratch and state

`<data>/this-server/scratch` and `<data>/this-server/state`, folders the daemon makes with mode 0700 and the child checks as any worker checks its own. In the data directory, not in `/tmp`: the image's examples run read-only with a small `/tmp` tmpfs (64 MiB for `axis`), the data directory is already a writable volume, and the state (the capability measurement, kept by ffmpeg's version) then survives a restart, so the child does not measure its encoders at every start. The scratch folder holds a job's scratch files (a sample measurement's excerpts, a capability test encode); a conversion's output goes to `.axis-work` on its disk, as for any worker. The worker empties the scratch folder when it starts.

### Log

The child's standard error is a pipe the supervisor reads on the main loop, a line at a time (at most 4096 bytes a line; a longer line is cut and says so), each line logged by `axisd` as "this server's worker: ..." at the level the worker gave it (a line that starts with a level word keeps it; others are messages). So its lines take `axisd`'s format (text or JSON) and its level, and land in the same place. A child that writes faster than the main loop reads is slowed by the pipe, not buffered without bound.

## Supervision

| State | When | Child |
| --- | --- | --- |
| Off by the setting | `convert.on_this_server` is off (or given off) | none |
| Off: no heavy work | `convert.checks_where` is `worker_only` | none |
| Cannot start | no program beside `axisd`, it cannot be run, the listen address is not reachable, or its folders cannot be made | none; tried again when a setting changes |
| Starting | spawned, not registered yet | runs |
| Running | registered | runs |
| Stopping | asked to stop (a setting, a new disk list, a new thread cap or sandbox mode, the daemon's stop) | SIGTERM sent; it gives its jobs back and exits |
| Waiting to start again | it exited by itself | none; started again after the back-off |

It runs only in the daemon that serves: `axisd` makes the supervisor once its database is ready and holds the lock, and a standby daemon starts none until it takes over. While the daemon has lost its lock for a moment, the child keeps running and its requests are refused (503) as any worker's are.

**Back-off.** A child that exits by itself (any status, any signal) is started again after 5 seconds, then 10, 20 and so on to 5 minutes; one that ran for 10 minutes since its last start resets the delay. A start that fails before a child exists (no program, the address, its folder, the spawn itself) is "Cannot start", said once in the log and tried again when a setting or a disk changes, not on a timer. Each restart is logged with the status and the delay.

**The notice.** "This server's own worker cannot run" (`worker.built_in`, Worth a look), at once when it cannot start at all (no program, the address), and after 3 exits in a row without a registration in between (it starts and dies, as a broken ffmpeg or a scratch folder it may not write make it do). It names the reason the Workers page gives, and links there. It ends when the child registers, or when a setting turns it off. It is a source of its own in the workers' notices, read from the supervisor's state under a lock (the notices are read on a thread).

**Stopping.** A setting that turns it off sends SIGTERM and does not wait: the worker kills its encoder, gives its job back unspent (a `fail` with "stopping") and exits. When the daemon stops, the supervisor stops the child first, while the listener and the worker API still answer, so that the give-back is heard, and waits for it for at most 20 seconds, then kills it (its lease then lapses and the job is taken back by the sweep). The examples give `axisd` 45 seconds to stop, of which the job queue's grace takes 30.

**An encoder crash.** The worker pauses itself as any worker does, and the daemon holds it paused; the card says so and offers **Resume this worker**. A restart of the child also ends the pause (the pause lives in the worker's process), as it does for any worker restarted by a person: turning the setting off and on is such a restart.

## The worker API

`axis_worker_api_set_built_in(api, id)` names the built-in worker's row once it is known. For that worker:

- **Loopback only.** A request from an address that is not loopback is refused (403) before it is read.
- **No DVD assembly.** `disc.assemble` is removed from its claim's kinds (decision 6), and from the kinds it is written down as taking (`worker.kinds`), which an import of a DVD counts to know whether a worker would assemble its title: an import never waits for this server's own worker.
- **Preference** (below).

Everything else is as for any worker: it registers, its capabilities are stored under `worker-<name>`, its claims are filtered by its encoders and proved disks, its leases are renewed by heartbeats, a crash pauses it, and its results go through the same checks.

### Preference: the cheap rule

The built-in worker does not take a job while a connected worker of a person could take it, until the job has been ready for `AXIS_WORKER_BUILT_IN_DEFER_S` (30) seconds. In the claim's SQL, for the built-in worker only (`AxisJobRemoteFilter.defer_s > 0`), a job is passed over when both hold:

- it has been ready for less than 30 seconds: `greatest(run_at, floor) > now() - 30 s`, where `floor` is the moment conversion work was last resumed after a restart (the hold), passed in by the API, since jobs held since the start become ready all at once then though their `run_at` is old;
- some other worker could take it: not the built-in one, not revoked, not paused, of the daemon's protocol, registered, heard from in the last 60 seconds, listed the job's kind in its last claim (or has not claimed yet), has registered every disk the job needs, is not turned away by the job's `requires.worker` or a current `requires.prefer_not`, and has the encoder the job needs usable (with 10 bits where needed).

A worker of a person polls every 5 seconds, so a free one takes the job within the 30 seconds; a busy one leaves it to the built-in worker after them. Preference, not exclusion: with a run of two files at once on one remote worker and the built-in one, each takes a file.

True preference, considered: the daemon would offer the job to the built-in worker only when no connected remote worker has a free place and could take it now. That needs each remote worker's free places (in memory, in the API) and the disks it proved in its last claim (sent with each claim, kept nowhere), and a remote worker whose own filter disagrees with the daemon's copy of it (a disk it stopped proving, a kind it does not claim) would keep the built-in worker idle for good. Recording the proofs and the kinds of each claim and reasoning about who had a chance since a job became ready is more code than the gain is worth: the cheap rule costs a job at most 30 seconds, and cannot starve.

## Settings

| Setting | Default | |
| --- | --- | --- |
| **Convert on this server** (`convert.on_this_server`) | on | Off: the built-in worker is not started (and is stopped). `AXIS_CONVERT_ON_THIS_SERVER` or `[convert] on_this_server` in the configuration file give it from the deployment, and the page then shows it as given and does not change it. |
| **Threads for conversions on this server** (`convert.on_this_server_threads`) | 0 | Each of ffmpeg's decoder, filters and software encoder uses at most this many threads in the built-in worker's conversions and checks; 0 is about half the processors. A change restarts the child. |

`axis_settings_give()` gave secrets only (the providers' keys). A setting may now be flagged `AXIS_SETTING_DEPLOYMENT` to be given too; the Settings page shows such a given value (On or Off) and that it cannot be changed there, as it does a given secret. `convert.on_this_server` is the only such setting so far. A deployment that must never convert on the server sets `AXIS_CONVERT_ON_THIS_SERVER=false`, or `convert.checks_where` to `worker_only`, which also keeps the checks off it.

`sandbox.mode` changing restarts the child too (the worker takes its mode at start).

## The table

Migration 0099 adds `worker.built_in boolean NOT NULL DEFAULT false` and a unique index on it where it is true: at most one built-in row. A column with a constant default is a change of the catalogue only, safe on a live database. At each start `axisd` makes the row if there is none, named `this-server`, or `this-server-2` and so on when a person named a worker so before this change, with a `token_hash` of random bytes and `created_by` "Axis". The row is never revoked (`axis_worker_store_revoke()` refuses it) and is shown as **This server**; its name appears as a detail and in job holders (`worker:this-server`) and capabilities (`worker-this-server`), as any worker's.

## The pages

**Conversion workers.** The built-in card comes first, titled "This server", with a sentence on what it is and its state from the supervisor: on and running, starting, off by the setting (naming it, or the variable that gives it), off because this server does no heavy work, waiting to start again (when), cannot start (why). It has no Revoke button; it says that the setting turns it off. Resume and Measure again work on it. The page's introduction no longer says that a worker is always a separate machine. The worker's silent notice leaves the built-in row out: its own notice covers it.

**A run that waits for a worker.** The run step's words for "no connected worker" add, from the supervisor and the table, why this server's own worker is not among them: off by the setting, off because this server does no heavy work, paused after an encoder crash (resume it), starting, waiting to start again, or cannot start (why). The sentence "this server never converts in a worker's place" goes; with the built-in worker on, a run has a worker.

**A conversion that waits for a worker.** Its progress block, while the stage is "Waiting for a worker", says the same reason when the built-in worker is not taking work.

The reason comes through `axis_conversions_set_this_server()`: a function the daemon gives the conversions, which asks the supervisor (thread-safe, any thread) and the table (paused). Tests without the daemon give none, and the words are as before.

## Containers

The image already holds `axis-worker` beside `axisd`, and ffmpeg. With the built-in worker on, the single `axis` container converts:

- **Read-only root, tmpfs.** Nothing new: the child writes its scratch and state in the data directory, a writable volume already, and conversions write `.axis-work` on the disks, which must then be mounted read-write (as for any worker). `/tmp` stays as it is.
- **Processes.** The child and its ffmpeg are within the service's `pids_limit` (512 in the examples).
- **CPU.** The child runs at the lowest priority with half the processors' threads; a CPU limit on the container caps the whole, as for a worker container.
- **GPU.** Give the `axis` service the render node or the NVIDIA device as the worker examples do; the child measures and uses it.
- **Stop.** `stop_grace_period: 45s` covers the child's give-back (it is told first) and the job queue's 30 seconds.
- **The separate worker service** in the Compose example stays (a profile): it is still the way to convert on the same machine as another user, with other limits, or with a GPU given to the worker alone. With both, the separate one is preferred.

`axisd` is the container's first process (exec form). A worker that is killed (by the supervisor after 20 seconds at stop, or by the kernel) while ffmpeg runs leaves ffmpeg to die by its parent-death signal, and its exit is then reported to `axisd` as the first process, which reaps only the processes it started: the ended ffmpeg stays as a zombie entry until `axisd` exits. Known limit; `init: true` in Compose (or `--init`) adds a process that reaps them.

## Not changed

- The DVD assembly on this server (`dvd-disc-folders`): it keeps its own path, and the built-in worker does not claim `disc.assemble`. Routing it through the built-in worker would let the assembly run under the worker's supervision and priorities and drop the daemon's own assembly code; later, once the other change in that area has landed.
- The checks' place: `convert.checks_where` still decides where a converted file's measurements are made; the built-in worker counts as a worker for `worker` (a connected worker that proved the disk measures), which on one machine is the same machine.
- The daemon never encodes in its own process.

## Tests

`tests/test-worker-builtin.c` (new), with a real `axis-worker` and the in-process worker API of `axis-test-worker.h`, and the real `axisd` for the process-level cases:

| Case | Shows |
| --- | --- |
| `/worker/builtin/converts` | a conversion completes with no worker of a person: the supervisor starts the child, it registers as `this-server` with the disk proved, encodes, and the daemon checks and places the result |
| `/worker/builtin/off-by-setting` | off: no child; turned on: it starts and registers; turned off during a job: the job is given back unspent and the child exits |
| `/worker/builtin/worker-only` | with `worker_only` the child is never started, the setting on; turned back to `server`, it starts |
| `/worker/builtin/restart-backoff` | the child killed with SIGKILL is started again after the back-off, the delay doubles, and three exits without a registration raise the notice, which ends when it registers |
| `/worker/builtin/missing` | no `axis-worker` beside the program: not started, the reason on the Workers page and in the notice |
| `/worker/builtin/token-hidden` | the real `axisd` with the built-in worker on: no token-shaped string in the child's `cmdline` or `environ`, in either log, or in the data directory works as a token (the search itself shown to find a token); the command line is the program alone and the environment holds a descriptor's number and none of axisd's secrets; stopped, axisd stops its worker first |
| `/worker/builtin/loopback-only` | the built-in worker's token from an address that is not loopback (a trusted proxy's forwarded address) is refused |
| `/worker/builtin/preference` | with a connected worker of a person that proved the disk, the built-in worker's claim passes a fresh job over and takes it once the job has waited; with that worker busy or gone, the built-in one takes it; never `disc.assemble` |
| `/worker/builtin/token-fd` | the worker reads its token from a descriptor and closes it (its peer sees the end), refuses it given twice, a descriptor that is not open, and one that holds no token |
| `/worker/builtin/page` | the Workers page shows "This server" first with its state and no Revoke button, and revoking it by its route is refused |
| `/worker/builtin/url` | the loopback address for each listen address, and none for another address |
| `/worker/builtin/given` | `AXIS_CONVERT_ON_THIS_SERVER` read and refused, and given to the setting, which then cannot be set |

Beside it: `/conversion-runs/wait/no-worker-says-why` (`test-conversion-runs`), a run waiting for a worker that says this server's own is off, and then that it is paused; `/settings/deployment-given` (`test-web-settings`), a setting the deployment gives shown with its value, without a field, a submission refused.

Every other test's `axisd` gets `AXIS_CONVERT_ON_THIS_SERVER=off` from `axis-test-offline.c` unless the test sets it, so that no test daemon starts a worker it did not ask for. The test's waits (the back-off, the deferral) are shortened through the supervisor's and the API's timing, as the leases are.
