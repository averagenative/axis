# helper-sandbox Specification

## Purpose
TBD - created by archiving change sandbox-helper-programs. Update Purpose after archive.
## Requirements
### Requirement: Every helper runs in a sandbox of its kind
Axis SHALL run ffprobe, ffmpeg and yt-dlp, in the daemon and on a worker, inside a sandbox applied between fork and exec, with no package, helper program or privilege: no new privileges; Landlock file system rules; and a system-call filter. Each run SHALL have one of five profiles. **Probe** (ffprobe, and every ffmpeg that measures, lists or assembles a DVD title) SHALL read the descriptors it is given, the system's programs and libraries and its own `/proc` entry, and SHALL write nothing by name and make no socket; a DVD title's assembly SHALL also read its scratch folder. The files of the descriptors a helper is given beyond 3 and 4 (a DVD's parts) SHALL be readable again through `/proc/self/fd`, by a rule made from each descriptor, and nothing beside them. **Convert** (an encode) SHALL in addition write its working directory, and, only when its arguments name a hardware encoder or decoder, open the GPU's render nodes (never its card nodes) and NVIDIA device nodes and read the GPUs' own folders of `/sys` and what the drivers read of `/proc` and `/sys`, never `/proc` or `/sys` whole; it SHALL make no socket, except, on the GPU, a local one that it cannot connect. **YouTube** (yt-dlp, and what it starts) SHALL write only its working directory and its cache, read the name lookup files and certificates of `/etc` and `/proc`, make only TCP and UDP sockets over IP (and routing netlink and `socketpair`), and connect by TCP only to its ports (443 and 80, or the proxy's alone when a proxy is set) and to DNS, and send UDP only to DNS, where the kernel's Landlock can restrict ports. **Compile** (the C compiler, compiling a plugin's source) SHALL do what the probe may, and SHALL in addition write its working directory, a private folder that holds the source and where its object and its temporary files are written, and read the folders it is given (the plugin header); it SHALL make no socket. **Script** (a script that a plugin starts) SHALL do what the probe may, and SHALL in addition write its working directory (its private home) and read and write the folders it is given, read the name lookup files and certificates of `/etc` and `/proc`, and make TCP and UDP sockets over IP to any port; a run of it SHALL have no layer at all only where the deployment allows unconfined scripts and the plugin asks for one. A trial load of a plugin before Axis loads it SHALL run under the probe profile, given the object alone. In every profile the filter SHALL refuse tracing another process, mounting, kernel modules, keys, BPF, performance counters, userfaultfd, io_uring, new namespaces, opening by handle, truncating by name or by opening to read, changing a file's mode, owner, extended attributes, times or inode flags, changing the limits or scheduling of any process but the helper's own, leaving the process group, signalling the process that started the helper, its group or everyone (and, but for yt-dlp, any other process), making a memory file that could be run, a personality but plain Linux, and any system call newer than the filter knows ("not here").

#### Scenario: The probe profile
- **WHEN** a helper under the probe profile tries to read a file it was not given, write a file, run a program from outside the system's folders, read the daemon's environment in `/proc`, make a socket, truncate a file by name, or signal the daemon
- **THEN** each is refused, and reading the system's libraries and its own `/proc` entry is not

#### Scenario: Descriptors given beyond 3 and 4
- **WHEN** a helper is given a file as descriptor 5 and opens `/proc/self/fd/5` to read, directly and through a link in a folder it may read, then to write, then opens its descriptor 3 again, and reads the file beside the given one
- **THEN** the two readings of descriptor 5 are allowed and the rest refused

#### Scenario: The convert profile
- **WHEN** an encode writes a file in its working directory, and then outside it
- **THEN** the first is allowed and the second refused, and without a hardware encoder it reads nothing of `/sys` but the processors

#### Scenario: The YouTube profile
- **WHEN** yt-dlp connects to a TCP port it was not given, on a kernel whose Landlock is version 4 or later
- **THEN** the connection is refused, and one to a port it was given is not

#### Scenario: A file's mode, owner, attributes and times
- **WHEN** a helper changes the mode, owner, an extended attribute, the times or the inode flags of a file of the daemon's user, by path or by a descriptor it was given, a change that works without the sandbox
- **THEN** it is refused with EPERM, in every profile

#### Scenario: Another process's limits and scheduling
- **WHEN** a helper changes a resource limit, the niceness, the I/O priority, the scheduling or the processors of the process that started it, or the niceness of every process of a user
- **THEN** it is refused, and the same change to its own process is not

#### Scenario: Signals, with Landlock's scope out of the way
- **WHEN** a helper signals the process that started it by any call, its process group, or every process
- **THEN** it is refused, and signals to itself, its own threads and its own group are not; ffprobe and ffmpeg are refused any other process too

#### Scenario: yt-dlp's name lookups
- **WHEN** yt-dlp sends a datagram to port 53, on a kernel whose Landlock rules UDP (version 10)
- **THEN** it is let, with the bind to an ephemeral port that comes with it, and a datagram to another port is refused

#### Scenario: yt-dlp's sockets
- **WHEN** yt-dlp makes an MPTCP, SCTP, UDP-Lite, ping, raw, packet or local socket
- **THEN** it is refused, and TCP and UDP over IPv4 and IPv6 are not

#### Scenario: A memory file that could be run
- **WHEN** a helper makes a memory file that is not sealed against running
- **THEN** it is told the call is not here, and one sealed against running is made

#### Scenario: The GPU's devices
- **WHEN** an encode on the GPU reads another process's command line, a card node, another PCI device's folder of `/sys`, or connects a local socket
- **THEN** each is refused, and the render nodes, the GPU's own folder of `/sys` and making a local socket are not

#### Scenario: The resource limits
- **WHEN** a sandboxed helper goes over its memory, descriptor or file size limit
- **THEN** it is refused as it was without the sandbox

### Requirement: The sandbox's mode
The setting `sandbox.mode` (and a worker's `AXIS_WORKER_SANDBOX`) SHALL be `best_effort` by default, `enforce`, or `off`. Best effort SHALL apply every layer the machine offers and run the helper whatever is missing, except yt-dlp, which SHALL NOT be run without the file system rules in any mode but off. Enforce SHALL NOT run a helper while a required layer (no new privileges, the file system rules, the system-call filter) is missing. Off SHALL apply none of them and keep the limits, the minimal environment, the closed descriptors and the process group. In every mode but off, a run whose profile needs a folder that cannot be given SHALL NOT be started. A helper that is not run SHALL read as one that could not be started, with the reason, and SHALL NOT be counted against the file it was for.

#### Scenario: Enforce refuses a helper when a required layer is missing
- **WHEN** the sandbox is enforced and the machine lacks the file system rules
- **THEN** no helper is started, each run says that its sandbox could not be set up and which layer is missing, and the refusal is counted

#### Scenario: Best effort with a layer missing
- **WHEN** the sandbox is best effort and the machine lacks the file system rules
- **THEN** the helper runs with the other layers, and the log, the Helper programs page and a notice say what is missing

#### Scenario: yt-dlp without the file system rules
- **WHEN** the sandbox is best effort and the machine lacks the file system rules
- **THEN** yt-dlp is not run, with the reason, while ffprobe and ffmpeg are; with the sandbox off it is run

#### Scenario: Off
- **WHEN** the sandbox is off
- **THEN** no layer is applied and the limits are

### Requirement: What the sandbox applies is said
The daemon and each worker SHALL read once, at start, what the machine offers, by trying each layer in a child: the kernel's Landlock version, and whether no new privileges and the filter can be set; a layer that the kernel or a filter around Axis refuses SHALL count as missing, with the reason and the error's name, and an error that a container runtime's seccomp profile may give as a kernel without the call would (ENOSYS) SHALL NOT be said to be the kernel's unless Axis can tell. Each SHALL say in its log at start what it applies and what is missing, as a warning when a required layer is missing. A page under System, **Helper programs**, SHALL show the mode, the Landlock version, each layer applied or missing with its reason, and what each kind of helper may do, including what a hardware encode reads of `/proc` and `/sys`, and SHALL show off as a warning. It SHALL NOT claim a layer the machine lacks.

#### Scenario: The page on a machine with every layer
- **WHEN** an administrator opens Helper programs on a machine whose Landlock is version 10
- **THEN** every layer is shown applied, with the version

#### Scenario: A machine without Landlock
- **WHEN** the kernel has no Landlock, or a container's filter refuses its calls
- **THEN** the log at start warns that the file system rules are missing and why, and the page shows them missing

### Requirement: The sandbox's notices
Under Needs attention, a "Not working" notice SHALL be shown while the sandbox is enforced and a required layer is missing, saying that no helper is run and what to change, or while a run was refused in the last hour for another reason, with that reason. A "Worth a look" notice SHALL be shown while the sandbox is best effort and a required layer is missing. No notice SHALL be shown while it is off. Each SHALL link to Helper programs.

#### Scenario: Enforced without a layer
- **WHEN** the sandbox is enforced and the file system rules are missing
- **THEN** a "Not working" notice says that no helper program is run, which layer is missing and why

#### Scenario: A refused run
- **WHEN** a run is refused because the folder it must write cannot be given
- **THEN** a "Not working" notice gives the reason for an hour

#### Scenario: Off
- **WHEN** the sandbox is off
- **THEN** it is no notice

### Requirement: The daemon and the worker are not dumpable
`axisd` and `axis-worker` SHALL make themselves not dumpable when they start, so that no other process of their user, a helper among them, can trace them or read their memory, environment or descriptors in `/proc`, unless `AXIS_CORE_DUMPS` is 1, which keeps them dumpable for core dumps and SHALL be said in the log.

#### Scenario: The worker's environment
- **WHEN** another process of the worker's user reads the worker's `/proc/<pid>/environ`
- **THEN** it is refused, and with `AXIS_CORE_DUMPS=1` it is not

#### Scenario: The crash report
- **WHEN** a process that made itself not dumpable dies of a fatal signal
- **THEN** its report still names the files and offsets of its frames

#### Scenario: The compile profile
- **WHEN** the compiler writes its object in its working directory, and then a file outside it, or makes a socket
- **THEN** the first is allowed and the others refused

#### Scenario: The script profile
- **WHEN** a script writes its home and a folder it is given, connects to a TCP port, reads a file it was not given, and writes outside its folders
- **THEN** the first three are allowed and the others refused

