# Tasks

## 1. The sandbox

- [x] 1.1 `src/probe/axis-sandbox.c` and `.h`: the modes, the profiles, what the machine offers (the Landlock ABI, and a trial of each layer in a child that exits at once), the log line, the layers' names and words, the refusals counted, a test hook that takes layers away
- [x] 1.2 The Landlock ruleset, made in the parent: every right of the kernel's ABI handled; the system's folders, a few files of `/etc`, `/dev` and `/proc`, the command's own files; each profile's folders, devices, `/etc` files and ports; the child's own `/proc` entry added in the child
- [x] 1.3 The seccomp filter, written as BPF: the architecture, x32, the refused calls, `clone3` and `clone`'s namespaces, `TIOCSTI` and `TIOCLINUX`, signals to the process that started the helper, and sockets by profile
- [x] 1.4 `axis_probe_run()`: the sandbox made before the fork, applied last in `child_setup`, a refusal or a failure in the child read as a spawn failure with `sandbox_refused` and the reason
- [x] 1.5 Every caller gives its profile: ffprobe and its version (probe), the sample measurement and the worker's encodes and samples (convert, the GPU by the arguments), the checks' measurements (probe, or convert with the GPU when they decode there), the capability check (convert for a test encode, probe for the rest), yt-dlp's version, look and fetch (YouTube)

## 2. Settings, pages and notices

- [x] 2.1 The setting `sandbox.mode` (web module), applied as it changes, a log line when it does; a value never set leaves the process's mode
- [x] 2.2 The log line at start in `axisd` and `axis-worker`, a warning when a required layer is missing
- [x] 2.3 The page Helper programs under System: the mode, the machine, each layer, what each helper may do, the refused runs
- [x] 2.4 The notices `sandbox.refused` ("Not working") and `sandbox.partial` ("Worth a look")

## 3. yt-dlp

- [x] 3.1 Its home and settings folder read, its cache written, a test's records written (`AxisYoutubeTuning.sandbox_write`)
- [x] 3.2 `TMPDIR` is its cache
- [x] 3.3 The proxy's port, from its address or its scheme, the only TCP port besides DNS

## 4. The worker

- [x] 4.1 `sandbox` / `AXIS_WORKER_SANDBOX`, refused when it is not a mode, in the configuration's log line
- [x] 4.2 Worker protocol 4: register's `sandbox`, written and read strictly
- [x] 4.3 Migration 0098: the worker's sandbox mode, Landlock version and layers; kept at register; `make schema-manifest`
- [x] 4.4 The Workers page: "Sandbox of its ffmpeg"

## 5. Tests

- [x] 5.1 `tests/helpers/axis-sandbox-try.c`, a plain program, built without the sanitizers and GLib
- [x] 5.2 `tests/test-sandbox.c`: each profile's refusals and permissions by layer, the limits, the command's files, enforce refusing a run with a layer taken away, best effort and off
- [x] 5.3 `tests/axis-test-sandbox.c`: the tests that run helpers enforce the sandbox where the machine allows, and so do the workers they start; the stand-ins' needs made explicit (the command's files, `AxisYoutubeTuning.sandbox_write`, `AxisConversionTuning.sandbox_write`); `test-worker-load`'s workers run without the sandbox, and say why
- [x] 5.4 `test-worker-proto`: register's sandbox, and its refusals; the protocol's version in the hand-written messages
- [x] 5.5 `test-worker-api`: a worker's sandbox kept and on the Workers page
- [x] 5.6 `test-web-attention`: the notices; `test-web-settings`: the page and the setting
- [x] 5.7 `test-youtube-unit`: `TMPDIR` and the proxy's port
- [x] 5.8 The fuzz targets that read the worker protocol: the dictionary's words and a protocol 4 register in the corpus

## 6. Documents

- [x] 6.1 `deploy/README.md`: the sandbox, the setting, the kernel and the container runtime's filter, how to read the page and what to do
- [x] 6.2 `docs/11-run-conversions-on-a-worker.md`, `docs/19-see-what-needs-your-attention.md`, `docs/23-troubleshoot-by-symptom.md`, `data/axis-worker.conf.example`, the Kubernetes manifests' note beside `RuntimeDefault`
- [x] 6.3 `openspec/project.md`: the roadmap, the 1.0 table's "Later", the layout, the known limits

## 7. Verification

- [x] 7.1 Under the sanitizers on Linux 7.2 (Landlock ABI 10, seccomp): `test-sandbox`, `test-probe-run`, `test-worker-proto`, `test-youtube-unit`, and against the database `test-db-schema`, `test-worker-api`, `test-web-attention`, `test-web-settings`, `test-probe-job`, `test-import`, `test-import-mounts`, `test-tv`, `test-tv-numbering`, `test-web-imports`, `test-estimate-sample`, `test-convert-caps`, `test-convert-real`, `test-web-youtube`, `test-web-tv-youtube`, `test-worker-process`, `test-worker-sample`, `test-worker-stuck`, `test-worker-hung`, `test-worker-daemon`, `test-worker-load`, `test-daemon-stop`, `test-conversion`; `fuzz-worker-request` and `fuzz-worker-response` built with clang, the first run for 20 seconds; with the Landlock step and then the filter switched off in the child, `test-sandbox` fails; `make check-made-up check-portal-review`
- [ ] 7.2 Not done here: the four gates, the image build (`make test` inside it runs the tests under the build's own seccomp profile), `make check-container`, `make check-examples`
- [ ] 7.3 Not done: a real yt-dlp fetch from YouTube under the sandbox (only the stand-in ran); Docker's and Kubernetes' default seccomp profiles; a kernel without Landlock or older than ABI 4, 5 or 6; ARM64. (NVENC and VA-API test encodes ran under it after the review, 8.8.)

## 8. From the security review (2026-11-30)

- [x] 8.1 The filter refuses a file's mode, owner, extended attributes, times and inode flags (21 calls, three control calls and fs-verity) in every profile, with the newer calls' numbers written where the headers lack them
- [x] 8.2 yt-dlp's name lookups: the bind to an ephemeral UDP port, where Landlock rules UDP
- [x] 8.3 Sockets by kind: yt-dlp's TCP and UDP over IP, routing netlink and `socketpair` only; none for ffprobe and a software encode; a local socket that cannot be connected for a GPU encode (NVIDIA's library needs it)
- [x] 8.4 Limits and scheduling on the helper's own process only; never every process of a user
- [x] 8.5 Signals: the helper's own process, threads and group; never the daemon, its group or everyone; no other process for ffprobe and ffmpeg; the child writes its id into its copy of the filter
- [x] 8.6 yt-dlp never runs without the file system rules (the "YouTube cannot run" notice says why); `axisd` and `axis-worker` are not dumpable unless `AXIS_CORE_DUMPS=1`; the reasons name the error, and ENOSYS under a filter is not taken for the kernel's
- [x] 8.7 ENOSYS above the highest call the filter knows; personality; memory files that could be run; `O_TRUNC` to read and `openat2` below ABI 3
- [x] 8.8 The GPU's devices and files by trace: render nodes, NVIDIA nodes, the GPUs' own folders of `/sys`, the drivers' entries of `/proc` and `/sys`; NVENC and VA-API test encodes run enforced
- [x] 8.9 `setsid` tried in a child; an attempt for each rule, run without the sandbox first; the filter's program run on calls no test makes; each attempt seen to go through with its rule taken out
- [x] 8.10 Migration 0098's header says it comes after 0097 of dvd-disc-folders (renumbered at the rebase onto main)

## 9. On main with dvd-disc-folders (2026-12-01)

- [x] 9.1 Rebased onto main: migration 0098 after 0097 of dvd-disc-folders, the schema manifest written again; the worker protocol is still 4 (main's is 3)
- [x] 9.2 The DVD assembly's tools in the probe profile (`axis-disc-assemble.c`): the scratch folder to read, the output descriptor written; the files of the descriptors beyond 3 and 4 readable again through `/proc/self/fd` by a rule made from each descriptor (`axis_sandbox_run_prepare()`'s `given`); the sandbox's own descriptors at 32 and above, clear of the extra ones (5 to 20); the placeholder `AxisDiscTools.sandbox` removed
- [x] 9.3 `/sandbox/given-files`; `test-import-disc` runs its assemblies enforced; `test-disc`
- [x] 9.3a `test-disc-assemble` runs enforced (missed at the merge, found by the gate): its stand-in for the DVD reader writes its notes, chapters and file in the scratch directory, which it declares (`AxisDiscTools.sandbox_write`, passed to the assembly, ffprobe's reading and the decode); no production change
- [x] 9.4 A device control call (`ioctl-dev`, RNDGETENTCNT on `/dev/urandom`) refused where Landlock rules them (ABI 5), which the review found untested
- [ ] 9.5 Not done: the DVD reader's way under the sandbox with an ffmpeg that has it (the image's 7.1); this machine's ffmpeg 8.1 has no `dvdvideo`, so the tests assemble from the cells
