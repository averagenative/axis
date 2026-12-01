## ADDED Requirements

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

## MODIFIED Requirements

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
