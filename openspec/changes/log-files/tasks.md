# Tasks: Axis writes and rotates its own log files

One slice. Tests write small files (a file rotates at about a kilobyte), use made-up names, addresses and passwords only, and run the real shell on a loopback port and the real daemon against a database that does not answer.

## 1. The files

- [x] 1.1 `src/core/axis-log-files.{c,h}`: the queue and the writing thread, rotation between two lines, the counts kept, the folder's cap, the folder and the files checked before each batch, `O_NOFOLLOW` and `O_NONBLOCK`, modes 0640 and 0750, the problem said once, the lines of the start kept, the listing for the page.
- [x] 1.2 `src/core/axis-log.c`: every line of standard error to `axis.log`, an `audit:` line to `audit.log` too, a long message cut in the files only.
- [x] 1.3 `src/core/axis-config.{c,h}`: `log.files`, `log.dir`, `log.max_size`, `log.keep`, `log.keep_audit`, `log.max_total`, `log.access_routine`, with their variables, bounds and the start's description.
- [x] 1.4 `src/axisd/main.c`: the files opened once the data directory is there, a folder that can't be used said and passed over, the files flushed at the end.

## 2. The access lines

- [x] 2.1 `src/web/axis-access-log.{c,h}`: the observer, the line once at the request's end, its abort or its client's going, the stream by path.
- [x] 2.2 Who sent it: the shell's middleware (account, client, worker), the portal API (token number, person); a refusal of the limits before they take the connection.
- [x] 2.3 Routine requests and secret paths (`axis_web_auth_is_routine_request()`, `axis_web_auth_secret_path_prefixes()`); text and JSON forms with escapes and cuts.

## 3. The page

- [x] 3.1 `src/web/axis-web-logs-page.c`: System, Health, Log files; the settings in force and the files; the download, administrators only, a log's name only, no link followed.
- [x] 3.2 The notice `logs.unwritable` and its reason.

## 4. Tests

- [x] 4.1 `tests/test-log-files.c`: names; rotation at size, a count of 0, `audit.log`'s count, the folder's cap with another program's files untouched; 8 threads of 2,000 lines, none lost or torn; a full queue; the folder and a file removed and made again; a symbolic link not followed; folders that can't be used; text, escapes, cuts, JSON and masks; the log writer's lines in `axis.log` and `audit.log`, the start first.
- [x] 4.2 The shell: one line for each request with its status, user, client and bytes, no query string, a secret masked, routine requests left out; the worker API in `api.log` without its token; a login's password, form token and cookie in no file; an event stream once, when it ends, with its duration; a refusal of the limits; the page, the download, a viewer refused, names outside the logs and a planted link refused.
- [x] 4.3 The daemon: its files in the data directory, the start first, a refused request's line, the modes; a folder it can't make, and it answers all the same.
- [x] 4.4 `tests/test-config.c`, `tests/test-web-attention-reason.c`, `tests/test-worker-attach.c`, `tests/check-container.sh`.

## 5. Deployment and documentation

- [x] 5.1 The Compose examples and the compose file of Attach a worker: `logging` with `max-size` and `max-file`; notes in the Kubernetes and Quadlet examples.
- [x] 5.2 `deploy/README.md`: the settings, the section Log files; `data/axis.conf.example`.
- [x] 5.3 `docs/23-troubleshoot-by-symptom.md`, `docs/AGENTS-setup.md`, `docs/REPORTING.md`.
