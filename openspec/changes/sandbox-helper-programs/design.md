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

The one thing only the child knows is its own process id: the rule for `/proc/self` is added in the child, on the ruleset the parent made (the ruleset object is shared by the descriptor; the parent closes its copy right after the spawn and never uses it again), and the child writes its id into its run's copy of the filter (the instructions that compare a process argument with the helper's own id, or minus it for its process group), with stores only, before installing it.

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
| `convert` | its working directory (the scratch folder) to read and write. With `devices`: every `/dev/dri/renderD*` (never a card node) and every `/dev/nvidia*` to read, write and send control calls to, and `/dev/dri` itself to list; to read, the folder of `/sys` of each GPU (the PCI device of each render node, and each device the `nvidia` driver holds, by the real path the links lead to), `/proc/driver/nvidia`, `/proc/devices`, `/proc/modules`, `/proc/sys/vm/mmap_min_addr`, `/sys/devices/system/memory`, `/sys/bus/pci`, `/sys/class/drm`, `/sys/module/nvidia*`, and `/etc/nvidia`, `/etc/OpenCL`, `/etc/vulkan`, `/etc/glvnd`, `/etc/egl`, `/etc/drirc`, `/etc/libva.conf`. |
| `youtube` | its working directory (the fetch's folder) and the folders it is given (its cache) to read and write; its home and settings folder to read; `/etc`'s name lookup files, `/etc/ssl`, `/etc/ca-certificates`, `/etc/pki`, `/etc/crypto-policies`, `/etc/alternatives`, `/etc/python3*`, `/etc/passwd`, `/etc/group`, `/etc/mime.types`, `/etc/os-release`, `/etc/timezone` to read; `/proc` to read; TCP connections to its ports (443 and 80, or the proxy's port alone when a proxy is set) and to 53, and UDP to 53; with the UDP rules (ABI 10), the bind to port 0 too, which is the ephemeral port the kernel binds an unbound UDP socket to on its first `connect()` or send (the C library's resolver connects its socket; without that rule every name lookup fails). No other `bind`. |

"Read and write" is read, list, write, truncate, make files and folders, remove them, and move within the tree (REFER); never run. A path that does not exist is left out, except a working directory a profile writes, whose absence refuses the run.

Why yt-dlp reads `/proc`: it starts ffmpeg and node, new processes whose own `/proc` entries the child's rule does not cover, and the C library and the runtimes read their own (`/proc/self/maps` for a thread's stack, among others). Landlock keeps what matters behind its own rule: a sandboxed process may not look into a process outside its sandbox (`ptrace_may_access`), which guards another process's `environ`, `mem`, `maps` and descriptors. `tests/test-sandbox.c` asserts that the daemon's `environ` stays refused in that profile. What another process shows everyone (its command line, its status) stays visible, as it is to any local user.

What Landlock does not restrict, and what covers it:

- `stat`, `readlink` and walking through folders on the way to a file: only opening is ruled, which is enough for content.
- A file's mode, owner, extended attributes, times and inode flags (`chmod`, `chown`, `setxattr`, `utime` and their forms, `file_setattr`, and the `FS_IOC_SETFLAGS`, `FS_IOC_FSSETXATTR` and `FS_IOC_ENABLE_VERITY` control calls): the kernel's header says so of the first four. By path they reach every file the daemon's user owns (the library's folders, the secret files), by descriptor the media a helper is given. The filter refuses all of them in every profile.
- Truncation before ABI 3: `truncate()` by name, and `open()` with `O_TRUNC` to read, which ABI 1 and 2 check only as a read. The filter refuses both in every profile, and `openat2()`, whose flags it cannot see, is "not here" on such a kernel.
- A file on the kernel's internal mount, which Landlock never rules: a memory file that can be run would get past the rule that a helper runs nothing from outside the system's folders. The filter makes `memfd_create()` "not here" unless the file is sealed against running (see below).
- A pathname socket before ABI 9: only yt-dlp's filter lets a socket be made, and not a local one; a GPU encode's local socket cannot be connected.
- Signals before ABI 6: the filter refuses those outside the helper's own process, as far as it can tell (see below).
- Another process's limits and scheduling (`prlimit64`, `setpriority`, `ioprio_set`, `sched_set*`): Landlock has no hook for them; the filter allows them on the helper's own process only.

### The system-call filter

Written as classic BPF in `axis-sandbox.c` (about 330 instructions): libseccomp is not a dependency of Axis, is not in the image, and a deny list with a few argument checks is small enough to write and test by hand. It is built once per process (it holds the daemon's own id) for three kinds of helper (no socket; a GPU encode; yt-dlp), each for a kernel whose Landlock rules truncation (ABI 3) or not. Each run takes a copy, into which the child writes its own process id. The numbers of the calls from 424 on, which are the same on every architecture, are written in the code where the build's headers lack them (Debian's are older than the kernels Axis runs on), so that a newer call is never dropped from the list by an older header.

- Another architecture's calls kill the process; on x86-64 the x32 calls (the same numbers with bit 30 set) are refused with ENOSYS.
- A call above the highest the filter knows (471, `rseq_slice_yield`, Linux 7.2) is refused with ENOSYS, as an older kernel would: a call added later is refused until someone has looked at it, and a program falls back as it does on such a kernel.
- Refused with EPERM: `ptrace`, `process_vm_readv`, `process_vm_writev`, `process_madvise`, `kcmp`, `pidfd_getfd`, `pidfd_send_signal` (its process is a descriptor, which a filter cannot look into), `migrate_pages`, `move_pages`; `mount`, `umount2`, `pivot_root`, `chroot`, the new mount API (`move_mount`, `open_tree`, `open_tree_attr`, `fsopen`, `fsconfig`, `fsmount`, `fspick`, `mount_setattr`, `listmount`, `statmount`), `listns`, `unshare`, `setns`; `init_module`, `finit_module`, `delete_module`, `kexec_load`, `kexec_file_load`, `bpf`, `perf_event_open`, `userfaultfd`, the three `io_uring` calls, `keyctl`, `add_key`, `request_key`, `iopl`, `ioperm`, `modify_ldt`, `uselib`, `quotactl`, `quotactl_fd`, `swapon`, `swapoff`, `reboot`, `acct`, `syslog`, `vhangup`, `sethostname`, `setdomainname`, `settimeofday`, `clock_settime`, `lookup_dcookie`, `nfsservctl`, `_sysctl`, `fanotify_init`; `open_by_handle_at` and `name_to_handle_at` (a handle opens a file without its path); `truncate`; a file's mode, owner, attributes and times: `chmod`, `fchmod`, `fchmodat`, `fchmodat2`, `chown`, `fchown`, `lchown`, `fchownat`, `setxattr`, `lsetxattr`, `fsetxattr`, `setxattrat`, `removexattr`, `lremovexattr`, `fremovexattr`, `removexattrat`, `utime`, `utimes`, `utimensat`, `futimesat`, `file_setattr`; `setsid` and `setpgid` (the helper already has its own group, made before the filter, and must not leave it, so that a time limit kills everything it started). Each only where the architecture has it: ARM64 has no `chmod`, `chown`, `lchown`, `utime`, `utimes` or `futimesat`, and its C library uses the `*at` forms. No helper needs these: yt-dlp is run with `--no-mtime`, and where it still sets a mode (`write_json_file()` of its cache, inside `contextlib.suppress(OSError)`) or a time (`try_utime()` after a merge, a warning, which `--no-warnings` hides), it carries on.
- `clone3` is refused with ENOSYS, because its flags are in memory where a filter cannot look; the C library then uses `clone`, whose flags are checked: any `CLONE_NEW*` is refused.
- `ioctl` with `TIOCSTI` or `TIOCLINUX` (pushing input into a terminal), `FS_IOC_SETFLAGS` (both sizes), `FS_IOC_FSSETXATTR` or `FS_IOC_ENABLE_VERITY` (a file's inode flags, and fs-verity, which would make a file of the library unchangeable) is refused, comparing the low 32 bits, which is what the kernel uses.
- `personality` is allowed only to ask (0xffffffff) or to set plain Linux (0): no switching off address randomisation for what the helper runs.
- `memfd_create` is allowed only with `MFD_NOEXEC_SEAL` (Linux 6.3); without it, ENOSYS. A memory file lives on the kernel's internal mount, which Landlock never rules, so running one (by `fexecve()`, or by its `/proc/self/fd` path, which the C library falls back to) would get past the rule that a helper runs nothing from outside the system's folders. Refusing `execveat()` with `AT_EMPTY_PATH` instead would not close that: the `/proc/self/fd` path runs the same file. ENOSYS rather than EPERM, so that a program takes the path it takes on a kernel without memory files: CPython uses them only for `os.memfd_create()`, libffi and Mesa fall back to a temporary file, and ffmpeg, NVIDIA's and Intel's drivers did not call it in the traces below.
- `open` and `openat` with `O_TRUNC` and only read access are refused with EPERM (Landlock before ABI 3 lets them truncate a file it lets the helper read); `openat2`, whose flags are in memory, is ENOSYS where Landlock does not rule truncation. No helper opens to read with `O_TRUNC`, and none uses `openat2`.
- `prlimit64`, `sched_setscheduler`, `sched_setparam`, `sched_setattr` and `sched_setaffinity` only on the helper's own process: 0, or its own id (NVIDIA's library sets its main thread's niceness by its id). `setpriority` and `ioprio_set` only on its own process or its own group, never on all of a user's processes. A filter cannot match `getpid()` at run time, so the child writes its id in. A thread's own id is refused (`pthread_setaffinity_np()` on another thread), with EPERM, which a program without the privilege meets anyway.
- Signals: `kill` to itself, to its own group (0, or minus its id: the helper is its group's leader and no process in it may leave), `tkill` to its own main thread, `tgkill`, `rt_sigqueueinfo` and `rt_tgsigqueueinfo` to its own process. Never to everyone (-1), or to another group. ffprobe and ffmpeg signal no other process. A filter cannot tell which process is a child of yt-dlp: yt-dlp signals the programs it starts (Python's `Popen.kill()`), and Node, Deno and ffmpeg, which it starts, signal their own threads by their own ids, so yt-dlp's filter also lets any other positive id through but the daemon's. Landlock's signal scope (ABI 6) is what keeps yt-dlp from the rest; below it, yt-dlp could signal another process of Axis's user (by a thread id, the daemon's other threads too, through `kill`). In a container the daemon is process 1.
- `socket` and `socketpair`: refused with EACCES in the probe profile and a software encode. A GPU encode may make a local stream or sequenced socket and never connect it (`connect` is EACCES): NVIDIA's library makes one to look for its MPS server at `/run/nvidia-mps/control`, and takes a refused `socket()` for a broken system (`cuInit` fails with `CUDA_ERROR_OPERATING_SYSTEM`), while it goes on without the server when `connect()` is refused; both were tried outside the sandbox with `strace` fault injection. yt-dlp's may make TCP and UDP sockets over IPv4 and IPv6 (type stream or datagram, protocol 0, TCP or UDP: Landlock's port rules cover those two and nothing else, not MPTCP, SCTP, UDP-Lite, ping or raw sockets) and routing-table netlink sockets (the C library reads the routing table for name lookups), and `socketpair` (Python's asyncio and Node's child processes use it; it joins two ends of its own and reaches nothing). No local socket: the C library's name service falls back without nscd and systemd-resolved's socket, to `/etc/resolv.conf`.

Everything else is allowed. This is a deny list on purpose: the helpers are large programs (ffmpeg with its libraries and drivers, Python, Node) whose system calls change with every version and driver, and an allow list would break them in ways no test here would see. What it denies is what a compromised helper would use to leave its process, reach another or attack the kernel.

### Resource limits

As before, applied first in the child. The address space limit stays where it was (4 GiB for ffprobe, the callers' own for ffmpeg; none for a hardware encoder, whose driver reserves large mappings). No limit on the number of processes: `RLIMIT_NPROC` counts every process and thread of the user, the daemon's included, so it would make spawning depend on the daemon's own thread count; a fork bomb is bounded by the time limit, which kills the group, and by the container's process limit.

## Modes, and the default

`sandbox.mode` is a setting of the web module (the one that holds the other daemon-wide settings), with three values:

- `best_effort`: apply every layer the machine offers, and run the helper whatever is missing;
- `enforce`: refuse to run a helper while a required layer (no new privileges, the file system rules, the system-call filter) is missing; the others add to them where the kernel has them;
- `off`: no layer; the limits, the environment, the descriptors and the process group stay.

A rule a profile needs and cannot get (its working directory) refuses the run in both `best_effort` and `enforce`: running a helper that cannot write where it must only fails later and less clearly. An unexpected failure to make the ruleset refuses the run too, for the same reason; the trial at start makes it rare.

The default is `best_effort`. Finding and downloading is Axis's first job, and every import probes its files: a default that stopped ffprobe on a machine without one layer would stop imports after an upgrade, on the owner's daemon among others (Docker, an older kernel). That reason is about ffprobe and ffmpeg, not yt-dlp, which reaches the network and runs a site's JavaScript: the YouTube profile is never run without the file system rules, in best effort too. YouTube is then held, as the outbound binding holds it, with the "YouTube cannot run" notice saying why (`AXIS_YOUTUBE_NO_SANDBOX`, from `axis_sandbox_youtube_problem()`), and its version is not asked; `off` runs it, and the Helper programs page shows off as a warning. On any kernel since 5.13 with Landlock switched on, which is every current distribution's, and in any container whose runtime's filter knows the Landlock calls, `best_effort` applies every required layer and is the same as `enforce`. It never claims what it lacks: the log line at start is a warning that names each missing layer and why, the Helper programs page shows each layer, and a "Worth a look" notice stays until the machine has them or the setting is changed. `enforce` is for an administrator who prefers a stopped helper to an unsandboxed one, and is what the tests run under where the machine allows.

Setting the value applies it to the next helper started; a value that was never set leaves the process's mode as it is (best effort). Refusals are counted from the last change of mode.

## What the machine offers

Read once, the first time anything asks (at start in both programs): the Landlock ABI from the kernel, then a trial in a child that exits at once: no new privileges, `landlock_restrict_self` with an empty ruleset, and the real filter installed. What a container runtime's own filter refuses counts as missing, with the reason and the error's name. A runtime's seccomp profile that does not know a call answers EPERM (Docker's, older ones) or ENOSYS (Podman's containers-common), the second as a kernel without the call would, so ENOSYS is told apart by the kernel's list of security modules (`/sys/kernel/security/lsm`, seldom mounted in a container) and by whether Axis itself runs under a filter (`PR_GET_SECCOMP`). The reasons said:

- ENOSYS, and the list names Landlock: "refused by the container's seccomp profile (ENOSYS; the kernel has Landlock)";
- ENOSYS, the list cannot be read, and Axis runs under a filter: "refused by the container's seccomp profile or not in this kernel (ENOSYS)";
- ENOSYS otherwise: "not in this kernel (ENOSYS; Landlock needs Linux 5.13 or later, built with it)";
- EOPNOTSUPP: "in this kernel but switched off when it started (EOPNOTSUPP; landlock is not in its lsm= list)";
- EPERM or EACCES: "refused by the container's seccomp profile or another system-call filter around Axis (EPERM)";
- E2BIG: sixteen Landlock sandboxes already around Axis;
- the filter: not in the kernel (EINVAL, no `CONFIG_SECCOMP_FILTER`), refused by the container's seccomp profile (EPERM, or ENOSYS with "or not in this kernel"), or not written for this architecture (only x86-64 and ARM64 have one).

A test hook (`axis_sandbox_test_hide()`) takes layers away, so that a test can see what a machine without them does.

## Not dumpable

`axisd` and `axis-worker` call `prctl(PR_SET_DUMPABLE, 0)` early in `main()` (`axis_crash_set_not_dumpable()`), as `axis-portal` does. A process that is not dumpable cannot be traced by another of the same user, and its `/proc` entries that are not world-readable (`environ`, `mem`, `fd`, `auxv`) belong to root: a helper that lacks Landlock (best effort without it) cannot read the daemon's environment and memory through them. Checked against what reads them:

- The crash report reads only `/proc/self/maps`, which stays readable (it is world-readable; `tests/test-crash.c` crashes a process that is not dumpable and finds its frames). `/proc/self/fd` (GLib's closing of descriptors in a child, and yt-dlp's working directory, `/proc/self/fd/N`) stays the process's own.
- A helper is dumpable again once it runs its program (exec resets it), so `tests/test-probe-run.c` and the others that read a helper's `/proc/<pid>/stat` are not affected; `stat` is world-readable anyway.
- `test-daemon-stop` traces `axisd` with `strace`, which starts it: a tracer attached before stays.
- `test-conversion`'s worker cut off from the daemon reads the worker's descriptors in `/proc`: that worker runs with `AXIS_CORE_DUMPS=1`.
- A build with AddressSanitizer becomes dumpable again as it exits (`atexit`), so that the leak checker, which stops the threads with `ptrace`, still runs.

Core dumps: the kernel writes none of a process that is not dumpable. The deployment guide's way to keep them (`kernel.core_pattern`, a mounted folder, an unlimited core size) gains a step: `AXIS_CORE_DUMPS=1` keeps `axisd` and `axis-worker` dumpable, and the log says so at start. The core size limit is not taken for that wish: Docker's default is unlimited, so it would keep every Docker installation dumpable.

## Hardware encoders

What the code and the image expose: the plan names `/dev/dri/renderD128` (or the device a worker is configured with) for VA-API through `-vaapi_device`, NVENC through its encoder names and `-hwaccel cuda`, and the image ships Debian's ffmpeg, which loads `libcuda`, `libnvidia-encode` and the VA-API drivers at run time from the standard library folders (where the NVIDIA container toolkit and CDI put the driver's libraries: under `/usr` or `/lib`, which every profile reads). The device nodes come from the runtime (`--device /dev/dri`, `--gpus`, CDI's `nvidia.com/gpu=all`).

The drivers read more than their device nodes. One NVENC encode (driver 615, `h264_nvenc`) and one VA-API encode (Intel's iHD, `h264_vaapi` on `renderD128`) were traced with `strace -f` outside the sandbox on a machine with both GPUs, and opened:

- NVENC: `/dev/nvidiactl`, `/dev/nvidia0`, `/dev/nvidia-uvm` (also through their `/dev/char/195:*` and `507:*` links), `/proc/driver/nvidia/params`, `/proc/devices`, `/proc/sys/vm/mmap_min_addr`, `/proc/self/*` (its own, and its threads' `comm`, written to name them, which the sandbox refuses and nothing minds), `/sys/devices/system/memory/block_size_bytes`, `/sys/bus/pci/devices/<the GPU>/numa_node`, `/sys/module/nvidia/initstate`, `/sys/devices/system/cpu` and `node`, `/etc/nvidia/*` and `/usr/share/nvidia/*`; `/dev/shm/cuda_injection_path_shm` and `~/.nv` (absent); and a local socket for its MPS server (see the filter).
- VA-API: `/dev/dri` (listed) and `/dev/dri/renderD128`, never a card node; through the links `/sys/dev/char/226:*`, the attribute files of each GPU's PCI device (`vendor`, `device`, `revision`, `subsystem_*`, `irq`, `resource`, `uevent`, under `/sys/devices/pci*/`, both GPUs', because libdrm lists every node); `/etc/libva.conf`, `/etc/igfx_user_feature*.txt` and `/dev/shm/GFX_MEDIA_TRACE` (absent).

The convert profile with `devices` gives exactly those, by tree: the render nodes (not the card nodes, which can take a display) and every NVIDIA node; each GPU's own folder of `/sys` (the real path that `/sys/class/drm/renderD*/device` and `/sys/bus/pci/drivers/nvidia/*` lead to: Landlock checks the path a link leads to); `/proc/driver/nvidia`, `/proc/devices`, `/proc/modules` (some versions of the NVIDIA library look for `nvidia_uvm` there), `/proc/sys/vm/mmap_min_addr`, `/sys/devices/system/memory`, `/sys/bus/pci`, `/sys/class/drm`, `/sys/module/nvidia*`; and the driver's files of `/etc`. Not `/proc` or `/sys` whole: another process's command line, another PCI device, the kernel's settings stay closed (`tests/test-sandbox.c`, `/sandbox/gpu-profile`). A driver of another version that needs more fails its capability check, which runs under the same sandbox.

`devices` is set only for a run whose arguments name a hardware encoder or decoder (`axis_sandbox_argv_uses_gpu()`: an NVENC, VA-API, QSV or CUVID name, `-hwaccel`, a VA-API or hardware device option, `hwupload`). A software encode never sees the GPU.

The capability check runs under the same sandbox as the encodes. If the sandbox kept an encoder from working on a machine, the check finds it not usable and the worker's encoders say so, rather than conversions failing one by one.

Run here: `make check-hwenc`'s test encodes (`test-convert-real`, NVENC and VA-API, 8-bit and 10-bit, HDR10) under the enforced sandbox: both families usable, every encode made its file. Before the GPU's filter let NVIDIA's library make its local socket, NVENC failed its capability check with `CUDA_ERROR_OPERATING_SYSTEM`; VA-API did not need it. CUDA's kernel cache (`~/.nv/ComputeCache`) cannot be written in the sandbox; it is a cache, and the plans use no CUDA filter that would need it. NVIDIA's MPS server cannot be reached from the sandbox.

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

- Docker's and containerd's default seccomp profile and Podman's (containers-common) allow `seccomp()` and `prctl(PR_SET_SECCOMP)` with no new privileges, so a helper's filter stacks on the runtime's. Whether a runtime's profile allows the three Landlock calls depends on its version; one that does not answers EPERM or ENOSYS, which the trial reads as "refused by the container's seccomp profile" (see "What the machine offers"). Then either update the runtime, or give the container a profile that allows `landlock_create_ruleset`, `landlock_add_rule` and `landlock_restrict_self` (Kubernetes: a `Localhost` seccomp profile), or accept best effort without the file system rules, and with it no YouTube. `deploy/README.md` says how to read which.
- Landlock needs no capability and no user namespace, so it works in a rootless Podman container and under `--cap-drop=ALL` with a read-only root.
- A container that runs Axis inside an AppArmor or SELinux confinement keeps it; Landlock stacks with both.

Not verified here: any container (the image build and `make check-container` are the main session's), Docker's profile on the owner's older kernel, Kubernetes' RuntimeDefault, an ARM64 machine, a kernel older than this one (Linux 7.2, Landlock ABI 10).

## What the sandbox does not stop

In plain words, for a user. A helper that a crafted file or page takes over can still:

- (yt-dlp) connect to ports 443 and 80, or to the proxy's port, and to DNS over TCP and UDP, on any address: the internet, the local network, a reverse proxy, and, in a cloud Kubernetes cluster, the metadata address 169.254.169.254. Below Landlock 4 any TCP port, below 10 any UDP port. Set a proxy for YouTube, and an egress NetworkPolicy that blocks the metadata address.
- (yt-dlp) leave code in its cache (cached player and solver scripts), which the next run reads. The next run is sandboxed the same way.
- (yt-dlp, and a GPU encode in part) read `/proc` entries that every user may read: the process list and command lines (yt-dlp), the network tables (yt-dlp). Never another process's memory, environment or descriptors.
- (yt-dlp, below Landlock 6) signal another process of Axis's user, though not Axis itself, and reach abstract sockets; below 9, only the filter keeps it from local sockets.
- (every helper, below Landlock 3) nothing more than the filter allows: truncation by `open()` is refused there by the filter, and `openat2()` is "not here".
- (every helper) use processor time, memory and its own scratch folder up to its limits, and `stat` or read a link anywhere.
- (every helper) use a system call that a kernel adds later only after the filter knows it: until then it is "not here".
- (a GPU encode) send control calls to the GPU, which is what an encode does; a driver's bug is the driver's.

Best effort runs ffprobe and ffmpeg on every kernel, with whichever of these layers it has, and says which are missing; it never runs yt-dlp without the file system rules. A real yt-dlp fetch has not run in the sandbox: the first one is the test.

## Tests

- `tests/test-sandbox.c`: the helper tries, under each profile, to read and write outside what it is given, run a program from outside, read another process's environment, make sockets of each kind, connect to a port it is not given, send UDP, truncate by name, signal the process that started it, leave its group, push terminal input, trace, make a user namespace (by `unshare` and by `clone`), and go over the memory, descriptor and file size limits; and reports no new privileges and the filter in place. Each attempt a layer stops is expected refused where the machine has the layer and let where it has not, so the detection is checked against what is applied; where something else on a machine may refuse the same attempt (user namespaces switched off, `ptrace` limited), only the layer's refusal is asserted. Enforce with a layer taken away refuses the run, starts nothing, gives the reason and counts it; best effort with it taken away runs and says what is missing; off applies nothing.
- `tests/test-sandbox.c`, the rules added after the review (`check_attempts()`): each attempt is run twice, first with the sandbox off, where it must work (so that its refusal is the sandbox's, not the machine's; the few a machine may lack, such as user attributes on its file system or a ping socket, say so and prove nothing there), then under the profile, where the exact error is asserted. Each changes a thing to what it already is (a mode, an owner, a limit, a niceness, an affinity), or sends signal 0, so that the run without the sandbox changes nothing. File metadata (24 calls and control calls, by path on a file the helper is not given and by descriptor on one it is, in the profiles with and without the network); another process's limits and scheduling (the test's own: 7 calls, and the helper's own by its id, let; every process of a user, on a user with no process, where the kernel says ESRCH and the filter EPERM); signals with Landlock's scope taken away (to the process that started it by 8 calls, its group, everyone, a thread of the test, a child of its own; itself, its own thread and group let; yt-dlp's filter lets the thread and the child through, and the scope refuses the thread); yt-dlp's sockets (MPTCP, ping and local refused, TCP, UDP, netlink and `socketpair` made; SCTP and UDP-Lite only under the sandbox, with an error a kernel without them does not give, so that no test loads their modules); UDP on ABI 10 (to 53 sent and connected, the ephemeral bind let; to another port refused also from a socket bound beforehand, so that the port rule is told from the bind; a chosen port's bind refused); a GPU encode (the render node and its GPU's folder of `/sys` read, a card node, another process's command line and environment, another PCI device and `/sys/kernel` refused; a local socket made and its connect refused with Landlock's local socket rule taken away; no node of the NVIDIA driver is opened by the test, which would wake the card); a memory file run by its `/proc/self/fd` path, a personality, `setsid` in a child of the helper (a group leader could never make a session, so the attempt before the review proved nothing), and with Landlock taken away, `O_TRUNC` to read and `openat2`. With each rule taken out of the code in turn, every one of these attempts was seen to go through (and the UDP bind's removal to break the lookups); the code was then put back.
- `/sandbox/filter-program` runs the filter's program, as the kernel would, on calls a test cannot make for real: another architecture (killed), a call above 471 and an x32 call (ENOSYS), every process of a user, an id with its upper 32 bits set, and the socket, signal, memory file and truncation rules of each kind of helper.
- `/sandbox/youtube-needs-files`: in best effort with the file system rules taken away, yt-dlp's profile is refused with the reason and ffprobe's still runs; off runs it. `test-web-youtube`: the "YouTube cannot run" notice and the downloader's page say why, and off takes the notice away.
- `test-crash`: a process that is not dumpable still finds its frames in its maps; `AXIS_CORE_DUMPS=1` keeps it dumpable and says so. `test-worker-process`: the worker's environment cannot be read by the test, and can with `AXIS_CORE_DUMPS=1`.
- `make check-hwenc` (not part of `make check`): NVENC and VA-API test encodes under the enforced sandbox.
- The tests that run helpers (`test-probe-run`, `test-probe-job`, `test-import`, `test-import-mounts`, `test-tv`, `test-tv-numbering`, `test-web-imports`, `test-estimate-sample`, `test-convert-caps`, `test-convert-real`, `test-web-youtube`, `test-web-tv-youtube`, `test-worker-process`, `test-worker-sample`, `test-worker-stuck`, `test-worker-hung`, `test-worker-daemon`, `test-conversion`: every test that starts an `axis-worker`) run with the sandbox enforced where the machine has the required layers (`tests/axis-test-sandbox.c`). Their stand-ins say what they need: the probe run's fake tool is named in its command; the yt-dlp stand-in writes its records in a folder the test declares writable (`AxisYoutubeTuning.sandbox_write`), and so do the stand-ins for the checks' ffmpeg in `test-conversion` (`AxisConversionTuning.sandbox_write`, passed to the measurements through `AxisVerifyTools`); `test-daemon-stop`'s fake ffprobe is one file. One test runs its workers with the sandbox off, and says why: `test-worker-load`, whose stand-in encoder writes down each command in a file of the test's, outside the job's folder; what it tests is the command the worker gives the encoder.
- `test-web-attention`: the two notices, and none when off. `test-worker-proto`: register's sandbox written and read, and refused when wrong. `test-worker-api`: a worker's sandbox kept and shown. `test-youtube-unit`: `TMPDIR` and the proxy's port.
