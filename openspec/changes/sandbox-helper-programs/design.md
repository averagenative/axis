# Design

## What the helpers need

Every helper goes through one function, `axis_probe_run()` (`src/probe/axis-probe-run.c`), in the daemon and in `axis-worker`. Nothing else in `src/` or `clients/` starts a process (no `GSubprocess`, `posix_spawn`, `fork` or `exec` elsewhere). The callers, and what their child needs:

| Caller | Program | Reads | Writes | Network | Devices |
| --- | --- | --- | --- | --- | --- |
| `axis-probe.c`, `axis-probe-describe.c` (daemon and worker) | ffprobe, and `-version` | the file as descriptor 3 | its pipes | none | none |
| `axis-estimate-sample.c` (daemon), `axis-worker-work.c` sample (worker) | ffmpeg encoding excerpts | the file as descriptor 3 | its pipes; its working directory is a private scratch folder | none | a hardware encoder when the plan names one |
| `axis-conversion-verify.c`, `axis-verify-measure.c` | ffmpeg and ffprobe measuring | descriptors 3 and 4 | its pipes | none | `-hwaccel` when a check decodes on the GPU |
| `axis-convert-caps.c` (daemon and worker) | ffmpeg listing, and test encodes | descriptor 3, the test clip | descriptor 4, the test output | none | each hardware encoder, when measured |
| `axis-worker-work.c` encode (worker) | ffmpeg | the source as descriptor 3 | the output as descriptor 4; the job's scratch folder | none | NVENC or VA-API, `-hwaccel` with `decode_on_gpu` |
| `axis-youtube.c` (version, look), `axis-youtube-fetch.c` (fetch) | yt-dlp, which starts ffmpeg, ffprobe and node or deno | its program, Python's and Node's files, `/etc` (name lookups, certificates) | the fetch's folder (its working directory, by descriptor), its cache | YouTube over HTTPS, or the proxy, and DNS | none |

The limits that existed already stay: an argument vector and never a shell, the program by its path, `--` and `fd:` where they apply, a minimal environment (PATH, `LC_ALL=C`, what the caller names), standard input from `/dev/null`, every other descriptor closed but 3 and 4, a process group of its own killed whole at a time limit, a cancellation or an output cap, the lowest CPU and I/O priority, `PR_SET_PDEATHSIG`, and limits on address space, descriptors (64), file size, CPU time and core dumps (1 byte, which systemd-coredump honours as none).

None of them names a media file by path: media reach every tool as descriptors Axis opened through the volume write guard. That is what makes a tight file system rule possible.

## Where: between fork and exec, not a launcher

The sandbox is applied by `axis_probe_run()`'s existing `child_setup`, in the forked child just before exec. A launcher (`axis-sandbox PROFILE -- program`) was the other choice. In-process wins here because:

- There is already exactly one place, used by both programs; a launcher would be a fourth binary to build, install beside `axisd` and `axis-worker`, find at run time and keep in step with them (an old launcher beside a new daemon), and its own failure would have to be told apart from the tool's through an exit code the tool could also use.
- Everything that can fail in an ordinary way (opening each path for a rule, making the ruleset, building the filter) happens in the parent, before the fork, with real error reporting and allocation. The child then makes system calls only (`prctl`, `open`, `landlock_add_rule`, `landlock_restrict_self`, `write`, `_exit`), which are safe between fork and exec in a threaded program and under the sanitizers.
- GLib runs `child_setup` after it has marked every descriptor close-on-exec but before exec, so the ruleset descriptor and a status pipe made in the parent are still open in the child, and gone in the tool. They are moved to descriptor 16 or above so that the child's own 3 and 4, which GLib puts in place first, never land on them.
- It is as testable: `tests/test-sandbox.c` runs a helper through `axis_probe_run()` exactly as ffprobe is run.

A failure in the child is written to the status pipe (which step, which error) before `_exit(127)`; the parent reads it after reaping the child and reports the run as `AXIS_PROBE_RUN_SPAWN_FAILED` with `sandbox_refused` and the reason. The tool closes the pipe by exec, so it cannot write it. A refusal in the parent (enforce with a required layer missing; a folder the profile must write that cannot be given) starts nothing and reads the same way. "Could not be started" is the right reading for every caller: the probe job, for one, then reports a tool problem and does not mark the file as failed.

The one thing only the child knows is its own process id: the rule for `/proc/self` is added in the child, on the ruleset the parent made (the ruleset object is shared by the descriptor; the parent closes its copy right after the spawn and never uses it again).

## The layers

### No new privileges

Set in the child. Landlock and seccomp need it (or CAP_SYS_ADMIN, which helpers do not have). It also means no setuid program a helper runs gains anything. The image's examples already set it for the whole container; it is set again for each helper so that a bare installation gets it too.

### Landlock

The kernel's ABI is read once (`landlock_create_ruleset(NULL, 0, LANDLOCK_CREATE_RULESET_VERSION)`). The ruleset handles every file system right of that ABI (ABI 1's thirteen, REFER from 2, TRUNCATE from 3, IOCTL_DEV from 5, RESOLVE_UNIX from 9), the TCP rights from ABI 4 and the UDP rights from 10, and the two scopes (abstract sockets, signals) from 6. The constants are written in `axis-sandbox.c`: they are the kernel's stable interface, and Debian stable's headers are older than the kernels Axis runs on. The ruleset's size given to the kernel is the part of the structure that ABI knows.

What every profile may do by path:

- read and run: `/usr`, `/bin`, `/sbin`, `/lib`, `/lib64`, `/lib32`, `/libx32` (those that exist), the program (argv[0]) and each absolute path that is a regular file among the words of the command before the tool's own arguments (a configured `/bin/sh stand-in.sh` prefix, say);
- read: `/etc/ld.so.cache`, `/etc/ld.so.preload`, `/etc/localtime`, `/dev/zero`, `/dev/urandom`, `/dev/random`, `/proc/cpuinfo`, `/proc/meminfo`, `/proc/stat`, `/sys/devices/system/cpu` and `/sys/devices/system/node` (how many processors and NUMA nodes there are: x265 and the C library ask), and the child's own `/proc/<pid>`;
- read and write: `/dev/null`.

Then each profile:

| Profile | Adds |
| --- | --- |
| `probe` | nothing. Its working directory, if it has one, is not even read. |
| `convert` | its working directory (the scratch folder) to read and write. With `devices`: `/dev/dri` and every `/dev/nvidia*` to read, write and send control calls to; `/proc` and `/sys` to read; `/etc/nvidia`, `/etc/OpenCL`, `/etc/vulkan`, `/etc/glvnd`, `/etc/egl`, `/etc/drirc`, `/etc/libva.conf` to read. |
| `youtube` | its working directory (the fetch's folder) and the folders it is given (its cache) to read and write; its home and settings folder to read; `/etc`'s name lookup files, `/etc/ssl`, `/etc/ca-certificates`, `/etc/pki`, `/etc/crypto-policies`, `/etc/alternatives`, `/etc/python3*`, `/etc/passwd`, `/etc/group`, `/etc/mime.types`, `/etc/os-release`, `/etc/timezone` to read; `/proc` to read; TCP connections to its ports (443 and 80, or the proxy's port alone when a proxy is set) and to 53, and UDP to 53. No `bind` of either. |

"Read and write" is read, list, write, truncate, make files and folders, remove them, and move within the tree (REFER); never run. A path that does not exist is left out, except a working directory a profile writes, whose absence refuses the run.

Why yt-dlp reads `/proc`: it starts ffmpeg and node, new processes whose own `/proc` entries the child's rule does not cover, and the C library and the runtimes read their own (`/proc/self/maps` for a thread's stack, among others). Landlock keeps what matters behind its own rule: a sandboxed process may not look into a process outside its sandbox (`ptrace_may_access`), which guards another process's `environ`, `mem`, `maps` and descriptors. `tests/test-sandbox.c` asserts that the daemon's `environ` stays refused in that profile. What another process shows everyone (its command line, its status) stays visible, as it is to any local user.

What Landlock does not restrict, and what covers it: `stat`, `readlink` and walking through folders on the way to a file (only opening is ruled, which is enough for content); `truncate()` by name before ABI 3, which the filter refuses in every profile; a pathname socket before ABI 9, which no profile but yt-dlp's can make (the filter refuses `socket()`); and signals before ABI 6, where the filter still refuses those to the process that started the helper and to its group.

### The system-call filter

Written as classic BPF in `axis-sandbox.c` (about 200 instructions): libseccomp is not a dependency of Axis, is not in the image, and a deny list with a few argument checks is small enough to write and test by hand. It is built once per process (it holds the process's own id) for two cases, with and without network.

- Another architecture's calls kill the process; on x86-64 the x32 calls (the same numbers with bit 30 set) are refused with ENOSYS.
- Refused with EPERM: `ptrace`, `process_vm_readv`, `process_vm_writev`, `process_madvise`, `kcmp`, `pidfd_getfd`, `pidfd_send_signal`, `migrate_pages`, `move_pages`; `mount`, `umount2`, `pivot_root`, `chroot`, the new mount API (`move_mount`, `open_tree`, `open_tree_attr`, `fsopen`, `fsconfig`, `fsmount`, `fspick`, `mount_setattr`, `listmount`, `statmount`), `unshare`, `setns`; `init_module`, `finit_module`, `delete_module`, `kexec_load`, `kexec_file_load`, `bpf`, `perf_event_open`, `userfaultfd`, the three `io_uring` calls, `keyctl`, `add_key`, `request_key`, `iopl`, `ioperm`, `modify_ldt`, `uselib`, `quotactl`, `quotactl_fd`, `swapon`, `swapoff`, `reboot`, `acct`, `syslog`, `vhangup`, `sethostname`, `setdomainname`, `settimeofday`, `clock_settime`, `lookup_dcookie`, `nfsservctl`, `_sysctl`, `fanotify_init`; `open_by_handle_at` and `name_to_handle_at` (a handle opens a file without its path); `truncate`; `setsid` and `setpgid` (the helper already has its own group, made before the filter, and must not leave it, so that a time limit kills everything it started). Each only where the architecture has it.
- `clone3` is refused with ENOSYS, because its flags are in memory where a filter cannot look; the C library then uses `clone`, whose flags are checked: any `CLONE_NEW*` is refused.
- `ioctl` with `TIOCSTI` or `TIOCLINUX` (pushing input into a terminal) is refused, comparing the low 32 bits, which is what the kernel uses.
- `kill`, `tkill`, `tgkill`, `rt_sigqueueinfo` and `rt_tgsigqueueinfo` to the process that started the helper, to its group, or to everyone (-1) are refused. In a container the daemon is process 1, so this also stops a helper from stopping it.
- `socket`: refused with EACCES in the probe and convert profiles. yt-dlp's may make local, IPv4, IPv6 and routing-table netlink sockets (the C library reads the routing table for name lookups); any other family is refused.

Everything else is allowed. This is a deny list on purpose: the helpers are large programs (ffmpeg with its libraries and drivers, Python, Node) whose system calls change with every version and driver, and an allow list would break them in ways no test here would see. What it denies is what a compromised helper would use to leave its process or attack the kernel.

### Resource limits

As before, applied first in the child. The address space limit stays where it was (4 GiB for ffprobe, the callers' own for ffmpeg; none for a hardware encoder, whose driver reserves large mappings). No limit on the number of processes: `RLIMIT_NPROC` counts every process and thread of the user, the daemon's included, so it would make spawning depend on the daemon's own thread count; a fork bomb is bounded by the time limit, which kills the group, and by the container's process limit.

## Modes, and the default

`sandbox.mode` is a setting of the web module (the one that holds the other daemon-wide settings), with three values:

- `best_effort`: apply every layer the machine offers, and run the helper whatever is missing;
- `enforce`: refuse to run a helper while a required layer (no new privileges, the file system rules, the system-call filter) is missing; the others add to them where the kernel has them;
- `off`: no layer; the limits, the environment, the descriptors and the process group stay.

A rule a profile needs and cannot get (its working directory) refuses the run in both `best_effort` and `enforce`: running a helper that cannot write where it must only fails later and less clearly. An unexpected failure to make the ruleset refuses the run too, for the same reason; the trial at start makes it rare.

The default is `best_effort`. Finding and downloading is Axis's first job, and every import probes its files: a default that stopped ffprobe on a machine without one layer would stop imports after an upgrade, on the owner's daemon among others (Docker, an older kernel). On any kernel since 5.13 with Landlock switched on, which is every current distribution's, and in any container whose runtime's filter knows the Landlock calls, `best_effort` applies every required layer and is the same as `enforce`. It never claims what it lacks: the log line at start is a warning that names each missing layer and why, the Helper programs page shows each layer, and a "Worth a look" notice stays until the machine has them or the setting is changed. `enforce` is for an administrator who prefers a stopped helper to an unsandboxed one, and is what the tests run under where the machine allows.

Setting the value applies it to the next helper started; a value that was never set leaves the process's mode as it is (best effort). Refusals are counted from the last change of mode.

## What the machine offers

Read once, the first time anything asks (at start in both programs): the Landlock ABI from the kernel, then a trial in a child that exits at once: no new privileges, `landlock_restrict_self` with an empty ruleset, and the real filter installed. What a container runtime's own filter refuses (EPERM) counts as missing, with the reason. The reasons said:

- ENOSYS: "not in this kernel (Landlock needs Linux 5.13 or later, built with it)";
- EOPNOTSUPP: "in this kernel but switched off when it started (landlock is not in its lsm= list)";
- EPERM or EACCES: "refused by a system-call filter around Axis (a container runtime's seccomp profile that does not know the Landlock calls)";
- E2BIG: sixteen Landlock sandboxes already around Axis;
- the filter: not in the kernel (no `CONFIG_SECCOMP_FILTER`), refused by a filter around Axis, or not written for this architecture (only x86-64 and ARM64 have one).

A test hook (`axis_sandbox_test_hide()`) takes layers away, so that a test can see what a machine without them does.

## Hardware encoders

What the code and the image expose: the plan names `/dev/dri/renderD128` (or the device a worker is configured with) for VA-API through `-vaapi_device`, NVENC through its encoder names and `-hwaccel cuda`, and the image ships Debian's ffmpeg, which loads `libcuda`, `libnvidia-encode` and the VA-API drivers at run time from the standard library folders (where the NVIDIA container toolkit and CDI put the driver's libraries: under `/usr` or `/lib`, which every profile reads). The device nodes come from the runtime (`--device /dev/dri`, `--gpus`, CDI's `nvidia.com/gpu=all`).

The drivers read more than their device nodes: libdrm reads `/sys/dev/char/226:*/device/*` to identify a render node; libcuda reads `/proc/driver/nvidia`, `/proc/devices` (to find the capabilities device), `/sys/bus/pci` and `/sys/module/nvidia`, and opens `/dev/nvidiactl`, `/dev/nvidia0` and up, `/dev/nvidia-uvm`, `/dev/nvidia-uvm-tools` and `/dev/nvidia-caps/*`; Mesa and the Intel driver read `/etc/drirc` and `/usr/share/drirc.d`. There is no exact list that holds across driver versions, so the convert profile with `devices` is loosened for exactly those trees: `/proc` and `/sys` are read whole (still behind Landlock's rule for other processes), the GPU's devices are opened and sent control calls (with ABI 5, only they), and nothing else changes: no network, no other writes. The Helper programs page says so plainly.

`devices` is set only for a run whose arguments name a hardware encoder or decoder (`axis_sandbox_argv_uses_gpu()`: an NVENC, VA-API, QSV or CUVID name, `-hwaccel`, a VA-API or hardware device option, `hwupload`). A software encode never sees the GPU.

The capability check runs under the same sandbox as the encodes. If the sandbox kept an encoder from working on a machine, the check finds it not usable and the worker's encoders say so, rather than conversions failing one by one.

Not run here: no NVIDIA or VA-API encode ran under the sandbox (the development machine's GPU is shared, and the tests leave it alone); `make check-hwenc` runs them where a GPU is free. CUDA's kernel cache (`~/.nv/ComputeCache`) cannot be written in the sandbox; it is a cache, and the plans use no CUDA filter that would need it.

## The worker

The worker takes its own mode: `sandbox` in its file, `AXIS_WORKER_SANDBOX` in its environment, `best_effort` by default, anything else refused at start. It logs the same line at start, and tells the daemon at register what each of its helpers gets. That is a new member of register, so the worker protocol goes to version 4 (unknown members are refused, so both sides move together, as with versions 2 and 3):

```
"sandbox": {"mode": "enforce" | "best_effort" | "off", "landlock_abi": 0..255, "layers": ["files", ...]}
```

Each layer is a word (`no_new_privs`, `files`, `system_calls`, `tcp`, `device_calls`, `scopes`, `unix_sockets`, `udp`), named at most once; an unknown word, and a layer while the mode is off, are refused. The daemon keeps the three in the worker's row (migration 0098: three nullable columns with checks, NULL until a worker of protocol 4 registers), and the Workers page says, for each worker, its mode, its Landlock version, the layers applied and those missing, required ones first.

The daemon's own mode does not reach the workers: each machine knows what its kernel offers.

## yt-dlp

yt-dlp's home and settings folder (which Axis keeps empty, because yt-dlp loads plugins from them) are read-only in its sandbox, so a compromised run cannot plant one for the next. Its temporary files go to its cache: `TMPDIR` is the cache folder, which it may write, and not `/tmp`, which it may not. With a proxy, the only TCP port it may connect to is the proxy's (from the address, or 80, 443 or 1080 by its scheme), besides DNS: a run that tried to go around the proxy is refused, where the kernel has ABI 4.

## Sanitizers

The daemon and the tests are built with AddressSanitizer and UBSan for `make check`; the helpers are not. The sandbox is applied in the forked child of an instrumented process, between fork and exec, where it makes system calls only and allocates nothing, so the sanitizer's runtime does not run there; after exec the tool has no sanitizer. The address space limit is set as before, in the child, and does not touch the parent's shadow memory.

The test helper `tests/helpers/axis-sandbox-try.c` is built without the sanitizers and without GLib (a rule of its own in the Makefile): LeakSanitizer stops threads with `ptrace` and the runtime reads `/proc/self/maps`, which its sandbox refuses or would hide, and the test must see what the sandbox refuses, not what an instrumented runtime does.

## Containers

- Docker's and containerd's default seccomp profile and Podman's (containers-common) allow `seccomp()` and `prctl(PR_SET_SECCOMP)` with no new privileges, so a helper's filter stacks on the runtime's. Whether a runtime's profile allows the three Landlock calls depends on its version; one that does not answers EPERM, which the trial reads as "refused by a system-call filter around Axis". Then either update the runtime, or give the container a profile that allows `landlock_create_ruleset`, `landlock_add_rule` and `landlock_restrict_self` (Kubernetes: a `Localhost` seccomp profile), or accept best effort without the file system rules. `deploy/README.md` says how to read which.
- Landlock needs no capability and no user namespace, so it works in a rootless Podman container and under `--cap-drop=ALL` with a read-only root.
- A container that runs Axis inside an AppArmor or SELinux confinement keeps it; Landlock stacks with both.

Not verified here: any container (the image build and `make check-container` are the main session's), Docker's profile on the owner's older kernel, Kubernetes' RuntimeDefault, an ARM64 machine, a kernel older than this one (Linux 7.2, Landlock ABI 10).

## Tests

- `tests/test-sandbox.c`: the helper tries, under each profile, to read and write outside what it is given, run a program from outside, read another process's environment, make sockets of each kind, connect to a port it is not given, send UDP, truncate by name, signal the process that started it, leave its group, push terminal input, trace, make a user namespace (by `unshare` and by `clone`), and go over the memory, descriptor and file size limits; and reports no new privileges and the filter in place. Each attempt a layer stops is expected refused where the machine has the layer and let where it has not, so the detection is checked against what is applied; where something else on a machine may refuse the same attempt (user namespaces switched off, `ptrace` limited), only the layer's refusal is asserted. Enforce with a layer taken away refuses the run, starts nothing, gives the reason and counts it; best effort with it taken away runs and says what is missing; off applies nothing.
- The tests that run helpers (`test-probe-run`, `test-probe-job`, `test-import`, `test-import-mounts`, `test-tv`, `test-tv-numbering`, `test-web-imports`, `test-estimate-sample`, `test-convert-caps`, `test-convert-real`, `test-web-youtube`, `test-web-tv-youtube`, `test-worker-process`, `test-worker-sample`, `test-worker-stuck`, `test-worker-hung`, `test-worker-daemon`, `test-conversion`: every test that starts an `axis-worker`) run with the sandbox enforced where the machine has the required layers (`tests/axis-test-sandbox.c`). Their stand-ins say what they need: the probe run's fake tool is named in its command; the yt-dlp stand-in writes its records in a folder the test declares writable (`AxisYoutubeTuning.sandbox_write`), and so do the stand-ins for the checks' ffmpeg in `test-conversion` (`AxisConversionTuning.sandbox_write`, passed to the measurements through `AxisVerifyTools`); `test-daemon-stop`'s fake ffprobe is one file. One test runs its workers with the sandbox off, and says why: `test-worker-load`, whose stand-in encoder writes down each command in a file of the test's, outside the job's folder; what it tests is the command the worker gives the encoder.
- `test-web-attention`: the two notices, and none when off. `test-worker-proto`: register's sandbox written and read, and refused when wrong. `test-worker-api`: a worker's sandbox kept and shown. `test-youtube-unit`: `TMPDIR` and the proxy's port.
