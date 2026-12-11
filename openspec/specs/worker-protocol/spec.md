# worker-protocol Specification

## Purpose
How encoding work is done outside the daemon: the worker program, its token, the API it speaks, how it proves it sees the right disk, and the leases that keep a lost or late worker from mattering.
## Requirements
### Requirement: Work runs in a separate program
The project SHALL provide a worker program that performs encoding work outside the daemon, on the same machine or another, communicating with the daemon only through the worker API and never with the database.

#### Scenario: Worker failure does not affect the daemon
- **WHEN** a worker or its encoder crashes during a job
- **THEN** the daemon keeps running and the job is handed back after its lease lapses

### Requirement: Worker tokens
A worker SHALL authenticate with a token created by an administrator, shown once and stored only as a hash. A token SHALL be valid only for the worker API, SHALL be revocable with immediate effect, and SHALL NOT appear in any page, log line or error.

#### Scenario: Valid token
- **WHEN** a worker presents its token to the worker API
- **THEN** the request is accepted

#### Scenario: Revoked token
- **WHEN** a revoked token is presented
- **THEN** the request is refused

#### Scenario: Token elsewhere
- **WHEN** a worker token is presented to a route outside the worker API
- **THEN** it grants nothing

#### Scenario: Session on the worker API
- **WHEN** a request to the worker API carries a logged-in session and no worker token
- **THEN** it is refused

#### Scenario: Shown once
- **WHEN** an administrator creates a worker
- **THEN** the token is shown on that page once and cannot be retrieved again

### Requirement: Workers are offered only what they can do
A worker SHALL report the encoder capabilities it measured on its own machine, and the daemon SHALL offer it only work those capabilities cover.

#### Scenario: Missing encoder
- **WHEN** a job needs an encoder the worker has not shown it can run
- **THEN** that job is not offered to that worker

### Requirement: Volume paths are proved
A worker SHALL be given work on a volume only after it has read that volume's marker at its configured path and reported the matching identifier, and SHALL repeat that proof before and during each job. Job descriptions SHALL name a volume and a path relative to it, never an absolute path, and the worker SHALL refuse a relative path that leaves the volume or passes through a symbolic link.

#### Scenario: Wrong disk
- **WHEN** the directory a worker is configured with holds another volume's marker, or none
- **THEN** the mapping is refused and no work on that volume is offered

#### Scenario: Disk replaced during a job
- **WHEN** the marker at the worker's path no longer matches during a job
- **THEN** the worker stops the job and reports the volume unavailable

#### Scenario: Escaping path
- **WHEN** a job description's relative path contains a parent reference or reaches a symbolic link
- **THEN** the worker refuses the job without opening anything outside the volume

### Requirement: Leases and fencing
A remote job SHALL be held under a lease that only heartbeats extend. When the lease lapses the job SHALL be handed back, and a result presented with the old lease SHALL be refused and SHALL change nothing. A worker that cannot renew its lease in time, or is told to stop, SHALL kill its encoder, discard its output and report nothing further for that job. A report or a heartbeat that is not answered, or is answered 429 or a server error, or with anything but the worker API's own answer, SHALL be sent again with a growing delay until the lease's deadline; only the worker API's own refusal SHALL end the report, or fence the job.

#### Scenario: Silent worker
- **WHEN** a worker stops heartbeating
- **THEN** after the lease the job is available again

#### Scenario: Late result
- **WHEN** a worker reports completion with a lease that has been replaced
- **THEN** the response is a conflict and the job's state is unchanged

#### Scenario: Worker fences itself
- **WHEN** a worker cannot reach the daemon before its lease deadline
- **THEN** it kills its encoder and leaves no output behind

#### Scenario: Cancelled
- **WHEN** an administrator cancels a job a worker is running
- **THEN** the worker's next heartbeat is answered with stop, and the worker stops

#### Scenario: A busy proxy is not a refusal
- **WHEN** a worker's report of a finished job is answered 503 and then 429 in plain text, as a proxy or the daemon's connection limits would
- **THEN** the worker logs each answer, sends the report again, and the job succeeds

### Requirement: Nothing a worker says is trusted
The daemon SHALL validate every field of every worker request and SHALL re-check any fact a worker reports before acting on it, with one exception: the measurements of a check job (a decode's outcome, packet counts, track hashes, picture similarity), which it cannot re-check without making them again. Those it SHALL use only where `convert.checks_where` sends checks to workers, only when they fit the plan it sent and bind to the files on its own disk, and only as figures it judges itself; a worker SHALL never report a verdict.

#### Scenario: Malformed request
- **WHEN** a worker sends a request that is malformed, oversized or of the wrong content type
- **THEN** it is refused and nothing changes

#### Scenario: Implausible result
- **WHEN** a worker reports a measurement outside the plausible range
- **THEN** it is not recorded

#### Scenario: Measurements that do not fit the plan
- **WHEN** a worker reports a check job's measurements with another number of copied tracks or points than the plan it was given, or another output name or size
- **THEN** the report is refused, nothing is recorded, and the job is tried again when its lease runs out

### Requirement: Work that changes no file
Workers SHALL perform capability measurement, sample measurement and the measurements of a converted file's checks without creating, changing or removing any file on a volume; only a conversion's encode creates a file, its output in the work area.

#### Scenario: Sample measurement through a worker
- **WHEN** a sample measurement runs on a worker
- **THEN** calibration samples are recorded and no file on the volume is created, changed or removed

#### Scenario: Checks measured on a worker
- **WHEN** a worker measures a converted file's checks
- **THEN** no file on the volume is created, changed or removed, and a read-only mount is enough

### Requirement: Transport protection
The worker SHALL verify the daemon's certificate by default and SHALL refuse to send its token over unencrypted HTTP to an address that is not loopback unless explicitly configured to.

#### Scenario: Plain HTTP refused
- **WHEN** a worker is configured with an unencrypted non-loopback address and no override
- **THEN** it refuses to start and says why

### Requirement: Workers page
The daemon SHALL provide a page, for administrators, listing workers with their state, versions, capabilities, accepted volumes and current work, and allowing a worker to be created, revoked or asked to measure again. This server's own worker SHALL be listed first, as "This server", with its state (running, waiting until conversion work is resumed, starting, off by the setting or by the deployment, off because this server does no heavy work, waiting to start again, to be started again once its job ends, or why it cannot start); it SHALL NOT be revocable there, and its card SHALL say that `convert.on_this_server` turns it off. Its description of what workers do SHALL be true for the effective `convert.checks_where`: who encodes, and who checks converted files. It SHALL say when conversion work is held after a restart and offer to resume it.

#### Scenario: Non-administrator refused
- **WHEN** a non-administrator requests the page or an action
- **THEN** the response is 403

#### Scenario: Where checks run, said
- **WHEN** `convert.checks_where` is `worker_only`
- **THEN** the page says that workers encode and check converted files, and that this server does no heavy work

#### Scenario: Held after a restart
- **WHEN** conversion work is held after a restart
- **THEN** the page says so and offers to resume it

#### Scenario: This server's own worker
- **WHEN** an administrator opens the page while this server's own worker runs
- **THEN** it is listed first as "This server", running, with no Revoke button, and a request to revoke it is refused

### Requirement: Clean stop
When asked to stop, a worker SHALL stop its encoder, give its job back for retry, and exit.

#### Scenario: Stop during a job
- **WHEN** a worker receives a termination signal while encoding
- **THEN** the encoder is gone, the job is available again, and the worker exits successfully

### Requirement: Conversion work
A worker SHALL perform conversion work by proving the volume, checking the argument vector it was given (input and output as its two descriptors, nothing else), opening the source read-only beneath the volume without following links, confirming the source's recorded size, modification time, inode and link count (or, on a volume its configuration lists as seen through a mount that does not keep file identities, its size, its modification time to the second and its link count as the mount reports it), confirming that the digest of samples of the source's content it reads equals the one the daemon sent, writing its output exclusively in the work area under the name it was given, and reporting only the output's name and size. It SHALL remove its output and stop when told to, when its lease lapses, when the volume's marker stops matching, or when its encoder fails or writes more than the source's size. It SHALL recognise its own output for removal through a descriptor of it held open, never by an inode number read after the file was closed. The daemon SHALL accept a result only for the job's current lease and only with the name it chose for that attempt.

#### Scenario: Source changed before encoding
- **WHEN** the source does not match its recorded stamp when the worker opens it
- **THEN** the worker fails the job without encoding

#### Scenario: Stopped during encoding
- **WHEN** a worker is told to stop during a conversion
- **THEN** its encoder is gone and its output removed

#### Scenario: Lease lost
- **WHEN** a worker's lease runs out while it converts, or after its encode finished and before the daemon took the result
- **THEN** its encoder is gone, its output removed, it says nothing more about the job, and anything sent for the job under that lease is refused and changes nothing

#### Scenario: Read-only mount
- **WHEN** a worker's mount of the volume is read-only
- **THEN** it fails the job without creating anything

#### Scenario: Another name reported
- **WHEN** a worker reports an output name other than the one it was given
- **THEN** the conversion is rejected

#### Scenario: A mount without file identities, not listed
- **WHEN** the worker sees the source with another inode number or another time below a second than the daemon recorded, its size and time to the second equal, and the volume is not listed in `volumes_without_file_identity`
- **THEN** it fails the job without encoding, saying what differs and naming the setting

#### Scenario: A mount without file identities, listed
- **WHEN** the volume is listed, and the source has the recorded size, time to the second and one link, and its samples' digest equals the daemon's
- **THEN** the worker encodes it

#### Scenario: Other content of the same size and time
- **WHEN** the samples of the source the worker reads differ from the daemon's
- **THEN** it fails the job without encoding, saying that the content is not what the daemon read

### Requirement: A job whose thread does not end
When a job's thread has not returned a bounded time after the worker told its encoder to stop (a thread blocked in the kernel on a volume that stopped answering), the worker SHALL give the job up: it SHALL say nothing more about the job than a failure for another try (nothing if the job is fenced), SHALL keep the job's state until the thread really returns, and SHALL act on nothing the thread does after the give-up, except that it SHALL then remove a conversion's output the thread left in the work area, or leave it to the daemon's tidy job when the volume does not allow it. It SHALL offer the volumes that job reads no more work until a check proves them again, and SHALL keep running, taking other work and reconnecting to the daemon. It SHALL NOT keep more threads stuck than the number of jobs it runs at once: one more, and it SHALL give its other work back and exit with a failure status, saying which jobs' threads do not end.

#### Scenario: The daemon and the mount go away during an encode
- **WHEN** the daemon stops answering during an encode, the lease lapses, the encoder is stopped, the job's thread stays blocked, the disk goes away and the worker gives the job up
- **THEN** when the thread returns the worker keeps running, reports nothing about the job, and offers the volume again once the disk is back and proved

#### Scenario: A result found after the give-up
- **WHEN** a conversion's encode finished but its thread stayed blocked until after the job was given up
- **THEN** the result is not reported, and the output is removed from the work area when the thread returns

#### Scenario: Checks and sample measurements
- **WHEN** the thread of a converted file's checks or of a sample measurement stays blocked past its lease
- **THEN** the job is given up the same way and its measurements are not reported

#### Scenario: Stuck for good
- **WHEN** more job threads are stuck than the worker runs jobs at once
- **THEN** the worker gives its other work back, says which jobs' threads do not end, and exits with status 1

### Requirement: A volume without a marker is not offered to workers
Because a worker proves a disk by its marker, the daemon SHALL offer no work on a volume that has no marker yet, whatever a worker reports, and the Workers and Conversions pages SHALL name such volumes and say why no worker can use them until their marker is written.

#### Scenario: Not offered
- **WHEN** a job needs a volume added from a read-only disk that has no marker yet
- **THEN** no worker is given that job, and once the volume's marker is written it is offered as any other

#### Scenario: The pages say why
- **WHEN** a volume has no marker yet
- **THEN** the Workers and Conversions pages name it and say that a worker recognises a disk only by its marker

### Requirement: A volume that hangs
A worker SHALL NOT wait on a volume that does not answer, neither to register nor to check its other volumes. It SHALL prove and check each volume independently and with a time limit. Its first registration SHALL wait for the first proofs at most a short, fixed time and then go with the volumes proved so far, saying which volumes are not proven and why. A volume whose check exceeds the limit SHALL be offered no work and the jobs that read it SHALL be stopped. It SHALL register a volume again when the volume answers and is proved. It SHALL NOT start a new check or proof for a volume while the previous one has not returned.

#### Scenario: A mount hangs when the worker starts
- **WHEN** a worker starts while one of its volume paths is a mount that never answers
- **THEN** the worker registers with its other volumes within a few seconds, says that it registers without the hung volume and why, and takes work on the others; when the mount answers and the volume is proved, the worker registers again with it

#### Scenario: One volume hangs, another changes
- **WHEN** a volume's check does not return and another disk goes away and comes back
- **THEN** the worker drops the disk that went away at its next check, proves it and offers it again when it comes back, and drops the hung volume after the limit, all without waiting for the hung call

#### Scenario: A volume that hangs for good
- **WHEN** a volume's check never returns
- **THEN** no more than one thread of the worker is blocked on that volume, however many checks come due

### Requirement: Mounts that do not keep file identities
A worker SHALL check every volume strictly (inode and time to the nanosecond) unless the person running it lists the volume's path in `volumes_without_file_identity` (`AXIS_WORKER_VOLUMES_WITHOUT_FILE_IDENTITY`), which SHALL name only paths that are among its volume paths; nothing SHALL be inferred from the filesystem. The worker SHALL report at registration, per volume, whether its mount keeps file identities, and the daemon SHALL keep it with the volume's path. The sample measurement SHALL compare the size and the time to the second of a file on a listed volume, and the time to the nanosecond otherwise.

#### Scenario: Default
- **WHEN** a worker is configured with volumes and no `volumes_without_file_identity`
- **THEN** it reports every volume as keeping file identities and checks every source as strictly as before

#### Scenario: A path that is not a volume path
- **WHEN** `volumes_without_file_identity` names a path that is not one of the worker's volume paths
- **THEN** the worker refuses to start and names the path

### Requirement: Protocol versions are not mixed
Every message SHALL carry the protocol version, and each side SHALL accept only its own. The daemon SHALL refuse a request of another version before reading it, with an answer an older worker can read (in that worker's version when the daemon can write it, with an error word every version knows) naming both versions and what to do, and the Workers page SHALL say so; the worker SHALL read an older daemon's refusal and log that the two speak different versions. Neither side SHALL run or give work across versions. The capability measurement a worker keeps SHALL keep its own format number, independent of the protocol's.

#### Scenario: An older worker
- **WHEN** a worker of protocol 1 registers with a daemon of protocol 2
- **THEN** the request is refused with a protocol 1 answer saying "this daemon speaks worker protocol 2 and this axis-worker 1", nothing it said is recorded, and it is given no work

#### Scenario: An older daemon
- **WHEN** a worker of protocol 2 is pointed at a daemon of protocol 1
- **THEN** it logs that the daemon speaks protocol 1 and it speaks 2, takes no work and keeps trying

### Requirement: A crashed encoder pauses its worker
When a worker's encoder dies of a signal it was not sent by the worker (not the runner's own file size or CPU limit), the worker SHALL report the job failed as for any encoder failure and SHALL take no more work until an administrator resumes it on the Workers page or the worker process is restarted. It SHALL say so in each claim until a claim's answer says the daemon no longer holds it paused; the daemon SHALL give a paused worker no work, and a resume SHALL not be undone by the worker repeating the crash it was resumed from. An encoder that exits with a status SHALL NOT pause the worker. Other workers SHALL NOT be affected.

#### Scenario: Crash
- **WHEN** a worker's encoder dies of SIGSEGV during a conversion
- **THEN** the conversion fails, the worker takes no more work, and the Workers page shows it paused with the job and the signal

#### Scenario: Ordinary failure
- **WHEN** a worker's encoder exits with status 1 because it cannot read the input
- **THEN** the conversion fails and the worker takes the next job

#### Scenario: Another worker
- **WHEN** one worker is paused and work is queued
- **THEN** another worker that can do the work takes it

#### Scenario: Restarted
- **WHEN** a paused worker is stopped and started again
- **THEN** it registers and takes work

### Requirement: Check work
A worker of protocol 3 SHALL offer to run `convert.verify` jobs. For one, it SHALL prove the volume, open the original read-only beneath the volume without following links and confirm its recorded stamp and the digest of its samples as for a conversion (with the same rules for mounts that do not keep file identities), open the output read-only in the volume's work area as a plain file of the recorded size, and make the measurements the job's plan names with the shared measurement code: a full decode of the output with its copied tracks' hashes, the picture's packets in both files, the original's copied tracks' hashes, and the similarity of the pictures at each point; and the SHA-256 of the whole output, computed while it reads the output, and the digests of samples of the output and of the original. It SHALL prove the volume again afterwards and report the figures and how each tool run ended, never a verdict. A tool run that was cancelled, could not start or crashed SHALL NOT be reported as a measurement.

#### Scenario: Measured and reported
- **WHEN** a worker runs a check job on a good output
- **THEN** it reports every measurement of the plan, the output's digests and the original's, and the daemon accepts the output

#### Scenario: The original changed
- **WHEN** the original's samples the worker reads differ from the digest in the job
- **THEN** it reports no measurement and fails the job saying the source changed

### Requirement: A crashed check pauses its worker
When a tool of a check job dies of a signal it was not sent by the worker (not the runner's own file size or CPU limit), the worker SHALL fail the job for another try and SHALL take no more work until an administrator resumes it on the Workers page or the worker process is restarted, as for an encoder that crashed.

#### Scenario: Decoder crash while checking
- **WHEN** the ffmpeg of a check job dies of SIGSEGV
- **THEN** the job is tried again, and the worker is shown paused with the job and the signal

### Requirement: The check goes to another worker first
When another suitable worker than the one that encoded is connected as a check job is queued, the job SHALL be offered only to other workers for two minutes, then to any worker that can take it, the one that encoded included.

#### Scenario: Two workers
- **WHEN** a conversion encoded on worker A is ready to be checked and worker B is connected and has proved the volume
- **THEN** A's claim within two minutes does not get the check job and B's does

#### Scenario: One worker
- **WHEN** the worker that encoded is the only suitable worker
- **THEN** it gets the check job at once

### Requirement: Protocol 3
The check job's kind, description and result made the worker protocol version 3, and register's sandbox SHALL make it version 4. A daemon of protocol 4 SHALL refuse a request of protocol 3, 2 or 1 before reading it, in that version, with the word `malformed` and a sentence naming both versions and what to do, and the Workers page SHALL say so; a worker of protocol 4 SHALL read a refusal of a daemon of protocol 2 or 3 and log that the two speak different versions. Neither side SHALL run or give work across versions.

#### Scenario: A worker of protocol 2
- **WHEN** a worker of protocol 2 registers with a daemon of protocol 4
- **THEN** it is refused with a protocol 2 answer saying "this daemon speaks worker protocol 4 and this axis-worker 2", and it is given no work

#### Scenario: A daemon of protocol 2
- **WHEN** a worker of protocol 4 is pointed at a daemon of protocol 2
- **THEN** it logs that the daemon speaks protocol 2 and it speaks 4, takes no work and keeps trying

### Requirement: A job given up while the worker stops
A worker that gives a job up because its thread does not end SHALL report it as a failure, never as a job given back by a clean stop, also while the worker is stopping. When the job's thread had already failed before it stood still (a volume lost, an output name taken), the report SHALL carry that failure's own words, and a failure for good SHALL stay one; otherwise the job SHALL be reported failed for another try.

#### Scenario: Stopped while a thread does not end
- **WHEN** a worker is told to stop while a job's thread stays blocked, and gives the job up
- **THEN** it reports the job failed for another try and not given back, and exits with status 0

#### Scenario: Given up after failing for good
- **WHEN** a job's thread fails for good (its output name is taken) and then stays blocked, and the worker gives the job up
- **THEN** the worker reports that failure, in its own words, not for another try

### Requirement: A second crash on the same job
A resume SHALL be used up by the first claim that reports the crash the worker was resumed from; a later report of a crash on the same job SHALL pause the worker again until a person resumes it, also when that first claim brought the job back.

#### Scenario: The same job crashes again after a resume
- **WHEN** a worker resumed after its tool crashed on a job reports a crash on that same job again
- **THEN** the worker is paused again and given no work

### Requirement: This server's own worker
The daemon SHALL start the worker program itself, as a child process, and watch it: this server's own worker. It SHALL be the same program speaking the same worker API over loopback, so that everything a worker says is judged as any worker's is. It SHALL read the daemon's own disks (every disk with a marker) at the daemon's own paths, one job at a time, at the lowest CPU and I/O priority, with ffmpeg's threads capped by `convert.on_this_server_threads` (0: about half the processors the daemon may use, a cgroup CPU quota included), and first in line for the kernel when memory runs out. It SHALL run by default, SHALL NOT run while `convert.on_this_server` is off or `convert.checks_where` is `worker_only`, and a change of either while the daemon runs SHALL start or stop it; a stop SHALL give its job back unspent, and a program that has not registered (it holds no job) SHALL be stopped at once. It SHALL NOT be started, not even to measure its encoders, while conversion work is held after the daemon's start, and SHALL be started when a person resumes it. A new set of disk paths, thread cap or sandbox mode SHALL start it again once it holds no job, and it SHALL be given no new job meanwhile. It SHALL run only in the daemon that holds the database, and SHALL never assemble a DVD title.

#### Scenario: A conversion with no worker of a person
- **WHEN** no worker was attached and a person requests a trial conversion of a file on a disk with a marker
- **THEN** this server's own worker encodes it, the daemon checks the result as any worker's, and the trial passes

#### Scenario: Off by the setting
- **WHEN** `convert.on_this_server` is off
- **THEN** no worker program is started, and one that runs is stopped, its job given back unspent

#### Scenario: Never on a server that does no heavy work
- **WHEN** `convert.checks_where` is `worker_only`, whatever `convert.on_this_server` says
- **THEN** no worker program is started, and the Workers page says why

#### Scenario: A disk added
- **WHEN** a disk with a marker is added while this server's own worker holds a job
- **THEN** it takes no new job, the Workers page says it is started again once that job ends, and once the job ends it is started again with that disk among its own; the job is done once

#### Scenario: Conversion work held after a start
- **WHEN** the daemon starts with `convert.wait_after_start` on and no measurement of its worker's encoders is kept
- **THEN** no worker program and no ffmpeg runs until a person resumes conversion work, and the worker program starts then

#### Scenario: Turned off while it measures its encoders
- **WHEN** `convert.checks_where` becomes `worker_only` while this server's own worker measures its encoders before it registers
- **THEN** the program is stopped at once, its ffmpeg with it

### Requirement: Its token never leaves the daemon
This server's own worker SHALL authenticate with a token the daemon makes at each start of the program, never shown, never logged and never stored (its hash is kept in memory only), handed to the program through a descriptor it inherits and reads once, never through its command line, its environment or a file. The token SHALL be refused while that program does not run, unless the connection's own address is loopback, and from a request that carries a forwarding header (`X-Forwarded-For`, `Forwarded`), whoever sent it.

#### Scenario: Not on the command line or in the environment
- **WHEN** this server's own worker runs
- **THEN** its command line is the program alone, its environment holds no token, the descriptor it was given is closed, and neither program's log holds a string that works as a token

#### Scenario: From another machine
- **WHEN** a request carries this server's own worker's token from an address that is not loopback
- **THEN** it is refused

#### Scenario: Through a proxy on this machine
- **WHEN** a proxy on this machine, trusted or not, forwards a request that carries this server's own worker's token
- **THEN** it is refused

#### Scenario: After a restart of the program
- **WHEN** the program is started again
- **THEN** the token of its run before is refused

### Requirement: A worker of a person is preferred
This server's own worker SHALL NOT take a job that another connected worker could take (registered, not paused, of the daemon's protocol, heard from in the last minute, with every disk the job needs and the encoder it needs) until the job has been ready for 30 seconds, counted from when it was queued or from when conversion work was last resumed after a restart, whichever is later.

#### Scenario: A worker of a person is free
- **WHEN** a conversion is queued while a worker of a person that proved the file's disk is connected and free
- **THEN** that worker takes it, and this server's own worker does not

#### Scenario: The worker of a person is busy
- **WHEN** a second conversion is queued while that worker runs its one job
- **THEN** this server's own worker takes the second once it has waited 30 seconds

#### Scenario: No worker of a person
- **WHEN** no other worker is connected
- **THEN** this server's own worker takes the job at once

### Requirement: Its program is supervised
A worker program of this server that exits by itself SHALL be started again after 5 seconds, then after twice the delay each time it exits again, at most 5 minutes; a run of 10 minutes SHALL start the delay over. When the program is not installed beside the daemon, cannot be run, the daemon's listen address cannot be reached over loopback, the program exits 3 times in a row without registering, or it has not registered 2 minutes after its start, the daemon SHALL go on serving, SHALL raise a notice, and the Workers page SHALL say why; a notice for exits in a row SHALL stay, with its time, until a program registers. When the daemon stops, it SHALL serve only the worker API, stop starting jobs and tell its own jobs to stop, then stop its worker while the worker API still answers, and SHALL wait at most 10 seconds for it before it kills it, within the job queue's grace period. When its encoder crashes, it SHALL stay paused until a person resumes it: the daemon's own restarts of it SHALL NOT end the pause.

#### Scenario: Killed
- **WHEN** the program is killed
- **THEN** it is started again after the delay, and registers

#### Scenario: Not installed
- **WHEN** no `axis-worker` is beside `axisd`
- **THEN** the daemon serves, a notice says that this server's own worker cannot run because the program is missing, and the Workers page says the same

#### Scenario: The daemon stops during a conversion
- **WHEN** the daemon is stopped while its own worker encodes
- **THEN** the worker gives the job back before the daemon stops listening, and the job is queued again unspent

#### Scenario: It does not stop
- **WHEN** the daemon stops and its own worker does not exit within the stop's wait
- **THEN** it is killed

#### Scenario: The daemon is killed
- **WHEN** the daemon is killed with SIGKILL
- **THEN** its own worker exits

#### Scenario: Paused, and restarted by the daemon
- **WHEN** this server's own worker is paused after an encoder crash and the daemon starts it again (a new thread cap)
- **THEN** it registers and takes no job until a person resumes it

#### Scenario: Started and silent
- **WHEN** the program runs and has not registered 2 minutes after its start
- **THEN** a notice says so and names the address it should reach

### Requirement: The worker's token from a descriptor
A worker SHALL accept its token from an inherited descriptor named by `AXIS_WORKER_TOKEN_FD` (3 or more), read once to its end and closed, as one of the places a token may come from, exactly one of which SHALL be given.

#### Scenario: Read and closed
- **WHEN** a worker is started with its token in a pipe at descriptor 3 and `AXIS_WORKER_TOKEN_FD=3`
- **THEN** it registers with that token, and descriptor 3 is closed in it

#### Scenario: Given twice
- **WHEN** `AXIS_WORKER_TOKEN_FD` and `AXIS_WORKER_TOKEN_FILE` are both set
- **THEN** the worker refuses to start and names both

### Requirement: A worker's sandbox is reported
A worker's register (protocol 4) SHALL say its sandbox of ffmpeg and ffprobe: its mode, its machine's Landlock version (0 to 255) and the layers each of its helpers gets, each by its word at most once. The daemon SHALL refuse a register without it, with an unknown mode or layer, a layer named twice, a version out of range, or a layer while the mode is off, SHALL keep what an accepted register says, and SHALL show it on the Workers page: the mode, the Landlock version, the layers applied and those missing, saying which missing ones are required.

#### Scenario: Reported and shown
- **WHEN** a worker registers with the sandbox enforced, Landlock 5, and the required layers, the TCP port rules and the device control rules
- **THEN** the Workers page says so, and names the signal and abstract socket, local socket and UDP port rules as missing

#### Scenario: A required layer missing on a worker
- **WHEN** a worker registers with best effort and no Landlock
- **THEN** the Workers page says that the file system rules are missing and that they are required

#### Scenario: A sandbox that is not one
- **WHEN** a register names an unknown layer, a layer twice, or a layer while the sandbox is off
- **THEN** it is refused as malformed and nothing of it is kept

#### Scenario: Not reported
- **WHEN** a worker has not registered since the server was upgraded
- **THEN** the Workers page says that its sandbox is not reported

### Requirement: DVD title work
A worker that proved a download's volume SHALL be able to assemble a DVD title for an import (the kind `disc.assemble`). The description SHALL name the volume, the download's place on it, the disc folder below it, the output's name in the volume's work area (a name of its own each time the job is claimed again), and the plan (the title, its time, its cells' sectors, its title set's VOB parts with their stamps, the video manager's and the set's information files by name, size and SHA-256, its streams with their languages, what ffmpeg's DVD reader makes of its subtitles and chapters, its chapters and a time limit), each value checked by both sides, a part's name only a title VOB's, an information file's only the manager's or the set's. The worker SHALL prove the volume again and that it is mounted read-write, open the disc folder beneath it without following a link, take each part only with the stamp the daemon recorded, give ffmpeg's DVD reader only the information files whose SHA-256 is the plan's and the parts it opened (never the disc folder by name), make the output exclusively in the work area, and report the output's name, its size, its digests (samples, and the whole file's SHA-256) and what it measured of it (how it was made, how ffmpeg's runs ended, the file's length, streams, languages and chapters, and its full decode, with how many lines of what the decode said were the null muxer's about a timestamp equal to the one before or one step before it (`equal_dts`, both kinds in one count) and how many bytes the rest took, both only when there were such lines, which the daemon SHALL hold to what the bytes and the text can be); never a verdict. The daemon SHALL take none of it until it has bound the file it reads in the work area, by the name it gave, to those digests, SHALL measure the file itself, and SHALL judge the checks itself. A failure of ffmpeg to assemble the title SHALL be reported as a measurement, and no crash of a tool on a disc folder SHALL pause the worker. An output that the daemon does not take SHALL be removed by the worker. The kind SHALL be added without a new protocol version: a worker that does not list it in its claims is never given one, and the daemon SHALL write down the kinds of each worker's last claim so that an import counts only workers that would take it.

#### Scenario: Assembled on a worker
- **WHEN** a worker that proved the download's disk claims a DVD title
- **THEN** it assembles and measures it and reports it with its digests; the daemon binds the file to them, measures it, judges the checks, and imports the file when they pass

#### Scenario: Claimed again
- **WHEN** a worker died with a DVD title and the job is claimed again
- **THEN** the description names another output, so that the one left behind is not in the way

#### Scenario: A part that changed
- **WHEN** a VOB part's size, inode or time is not what the plan recorded
- **THEN** the worker assembles nothing and fails the job saying which part changed

#### Scenario: A count that does not fit
- **WHEN** a worker reports that its decode said 4 lines about equal timestamps in 384 bytes (shorter than such a line can be), or 2 (longer than such a line can be), or a count in standard error as long as Axis keeps, or a count with nothing else said whose text does not begin as such a line
- **THEN** the daemon refuses the result

#### Scenario: Lines one step back in the count
- **WHEN** a worker reports a decode that said three lines about a timestamp equal to the one before and one about a timestamp one step before it, with a count of 4 and nothing else
- **THEN** the daemon takes the count, and check 3 counts four such lines against its bound

#### Scenario: A daemon of an earlier release
- **WHEN** a worker reports a decode's count to a daemon of an earlier release, which refuses the result
- **THEN** the worker's log says that the daemon may be of an earlier release and is to be updated first, and the title fails at the daemon as an unreported job does

#### Scenario: A worker that does not know the kind
- **WHEN** a worker of an earlier release is the only one that proved the download's disk
- **THEN** it is never given a DVD title, and the import says at once which disk to mount (or offers this server) instead of waiting for it

