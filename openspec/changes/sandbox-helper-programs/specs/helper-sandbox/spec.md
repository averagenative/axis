## ADDED Requirements

### Requirement: Every helper runs in a sandbox of its kind
Axis SHALL run ffprobe, ffmpeg and yt-dlp, in the daemon and on a worker, inside a sandbox applied between fork and exec, with no package, helper program or privilege: no new privileges; Landlock file system rules; and a system-call filter. Each run SHALL have one of three profiles. **Probe** (ffprobe, and every ffmpeg that measures or lists) SHALL read the descriptors it is given, the system's programs and libraries and its own `/proc` entry, and SHALL write nothing by name and make no socket. **Convert** (an encode) SHALL in addition write its working directory, and, only when its arguments name a hardware encoder or decoder, open the GPU's devices and read `/proc` and `/sys`; it SHALL make no socket. **YouTube** (yt-dlp, and what it starts) SHALL write only its working directory and its cache, read the name lookup files and certificates of `/etc` and `/proc`, and connect by TCP only to its ports (443 and 80, or the proxy's alone when a proxy is set) and to DNS, where the kernel's Landlock can restrict ports. In every profile the filter SHALL refuse tracing another process, mounting, kernel modules, keys, BPF, performance counters, userfaultfd, io_uring, new namespaces, opening by handle, truncating by name, leaving the process group, and signalling the process that started the helper.

#### Scenario: The probe profile
- **WHEN** a helper under the probe profile tries to read a file it was not given, write a file, run a program from outside the system's folders, read the daemon's environment in `/proc`, make a socket, truncate a file by name, or signal the daemon
- **THEN** each is refused, and reading the system's libraries and its own `/proc` entry is not

#### Scenario: The convert profile
- **WHEN** an encode writes a file in its working directory, and then outside it
- **THEN** the first is allowed and the second refused, and without a hardware encoder it reads nothing of `/sys` but the processors

#### Scenario: The YouTube profile
- **WHEN** yt-dlp connects to a TCP port it was not given, on a kernel whose Landlock is version 4 or later
- **THEN** the connection is refused, and one to a port it was given is not

#### Scenario: The resource limits
- **WHEN** a sandboxed helper goes over its memory, descriptor or file size limit
- **THEN** it is refused as it was without the sandbox

### Requirement: The sandbox's mode
The setting `sandbox.mode` (and a worker's `AXIS_WORKER_SANDBOX`) SHALL be `best_effort` by default, `enforce`, or `off`. Best effort SHALL apply every layer the machine offers and run the helper whatever is missing. Enforce SHALL NOT run a helper while a required layer (no new privileges, the file system rules, the system-call filter) is missing. Off SHALL apply none of them and keep the limits, the minimal environment, the closed descriptors and the process group. In every mode but off, a run whose profile needs a folder that cannot be given SHALL NOT be started. A helper that is not run SHALL read as one that could not be started, with the reason, and SHALL NOT be counted against the file it was for.

#### Scenario: Enforce refuses a helper when a required layer is missing
- **WHEN** the sandbox is enforced and the machine lacks the file system rules
- **THEN** no helper is started, each run says that its sandbox could not be set up and which layer is missing, and the refusal is counted

#### Scenario: Best effort with a layer missing
- **WHEN** the sandbox is best effort and the machine lacks the file system rules
- **THEN** the helper runs with the other layers, and the log, the Helper programs page and a notice say what is missing

#### Scenario: Off
- **WHEN** the sandbox is off
- **THEN** no layer is applied and the limits are

### Requirement: What the sandbox applies is said
The daemon and each worker SHALL read once, at start, what the machine offers, by trying each layer in a child: the kernel's Landlock version, and whether no new privileges and the filter can be set; a layer that the kernel or a filter around Axis refuses SHALL count as missing, with the reason. Each SHALL say in its log at start what it applies and what is missing, as a warning when a required layer is missing. A page under System, **Helper programs**, SHALL show the mode, the Landlock version, each layer applied or missing with its reason, and what each kind of helper may do, including that a hardware encode reads `/proc` and `/sys` whole. It SHALL NOT claim a layer the machine lacks.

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
