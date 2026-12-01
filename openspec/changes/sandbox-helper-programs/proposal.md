# Sandbox the helper programs

## Why

Axis runs three programs on input that someone else made: ffprobe on every file it finds in the library or a download, ffmpeg for the checks, the estimates and the conversions, and yt-dlp for YouTube (which starts ffmpeg and a JavaScript runtime itself). They were contained by their arguments (the file given as a descriptor, the `fd` protocol only, a list of allowed formats), a minimal environment, closed descriptors, a process group of their own and resource limits, but not sandboxed: a memory-safety bug in an allowed demuxer ran with the daemon's user's access to every file it can read (the configuration, the media, the data directory) and to the network. `openspec/project.md` names sandboxing as the first item after 1.0 and lists the gap under "Probe" in the known limits.

## What changes

- Every helper is started through `axis_probe_run()`, in the daemon and in `axis-worker` alike. Between fork and exec it now also applies, with no package, no setuid helper and no privilege:
  - no new privileges (`PR_SET_NO_NEW_PRIVS`);
  - Landlock file system rules: the system's programs and libraries (read and run), a few files of `/etc` and `/dev`, the helper's own `/proc` entry, and what its profile adds; and, where the kernel's Landlock has them, TCP and UDP port rules, device control rules, signal and abstract socket scoping and pathname socket rules;
  - a seccomp filter written as BPF by hand (no libseccomp), which refuses ptrace and the other ways into another process, mounts, kernel modules, keys, BPF, performance counters, userfaultfd, io_uring, new namespaces, handles that bypass paths, `truncate()` by name, leaving the process group, signalling the process that started it, and, for every profile but yt-dlp's, making a socket.
- Three profiles: `probe` (ffprobe, and every ffmpeg that measures or lists: reads the descriptors it is given, writes only its pipes, no network), `convert` (an encode: writes its scratch folder; with a hardware encoder or decoder, the GPU's devices and `/proc` and `/sys` to read), and `youtube` (yt-dlp: writes the fetch's folder and its cache, reads the network settings of `/etc` and `/proc`, connects to ports 443 and 80, or to the proxy's port alone, and to DNS).
- A setting, **Sandbox for helper programs** (`sandbox.mode`): `best_effort` (the default: every layer the kernel offers, and the helper runs whatever is missing), `enforce` (a helper is not run while a required layer is missing; a notice under Needs attention says so), `off` (no layer; the limits stay). The worker takes its own: `sandbox` / `AXIS_WORKER_SANDBOX`.
- A page under System, **Helper programs**, shows the mode, this machine's Landlock version, each layer applied or missing with the reason, and what each helper may do. Two notices: "Not working" while the sandbox is enforced and a required layer is missing, or while a run was refused in the last hour; "Worth a look" while it is best effort and a required layer is missing.
- The daemon and the worker say at start, in one log line, what they apply and what is missing (a warning when a required layer is missing).
- The worker protocol goes to version 4: register carries the worker's sandbox (its mode, its Landlock version, its layers), the daemon keeps it (migration 0098) and the Workers page shows it.
- yt-dlp's temporary files go to its cache (`TMPDIR`), which its sandbox lets it write; its home and settings folder become read-only to it.

## Impact

- Capabilities: a new `helper-sandbox`; `worker-protocol` (register's sandbox, protocol 4); `youtube` (yt-dlp's sandbox and `TMPDIR`); `media-probe` (no change of behaviour; its known limit goes).
- Code: `src/probe/axis-sandbox.c` and `.h` (new), `src/probe/axis-probe-run.c` and `.h`, every caller of `axis_probe_run()` (`src/probe/axis-probe.c`, `axis-probe-describe.c`, `src/transcode/axis-estimate-sample.c`, `axis-conversion-verify.c`, `axis-verify-measure.c`, `axis-convert-caps.c`, `src/youtube/axis-youtube.c`, `axis-youtube-fetch.c`, `clients/worker/axis-worker-work.c`), `src/web/axis-web-sandbox-page.c` (new), `src/web/axis-web-settings.c`, `src/web/axis-web-workers.c`, `src/api/axis-worker-proto.c`, `axis-worker-api.c`, `axis-worker-store.c`, `clients/worker/axis-worker-config.c`, `axis-worker-run.c`, `main.c`, `src/axisd/main.c`, `data/migrations/0098_worker_sandbox.sql`.
- Tests: `tests/test-sandbox.c` with the plain helper `tests/helpers/axis-sandbox-try.c` (new); `tests/axis-test-sandbox.c` (new), which the tests that run helpers call to run them enforced where the machine allows; `test-probe-run`, `test-worker-proto`, `test-worker-api`, `test-web-attention`, `test-youtube-unit`, `test-web-youtube`, `test-web-tv-youtube` changed.
- Documents: `deploy/README.md`, `docs/11-run-conversions-on-a-worker.md`, `docs/19-see-what-needs-your-attention.md`, `docs/23-troubleshoot-by-symptom.md`, `data/axis-worker.conf.example`, `deploy/examples/kubernetes/axisd.yaml` and `worker.yaml` (a note beside `RuntimeDefault`), `openspec/project.md`.
- Migration 0098 follows 0096 of `profile-wait-then-settle` and 0097 of `dvd-disc-folders`, both merged.
