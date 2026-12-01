## ADDED Requirements

### Requirement: One container converts
The image's `axisd` SHALL be able to convert with no other container: this server's own worker SHALL be the image's `axis-worker`, its scratch and state SHALL be in the data directory, and it SHALL need no capability, no writable path and no tmpfs beyond what the daemon has. The Compose example SHALL run the `axis` service with an init process (`init: true`), so that what a killed worker leaves is reaped; the deployment guide SHALL say that under Kubernetes such zombies stay until `axisd` exits, and what a systemd unit of one's own needs (`KillMode=mixed`). The daemon's whole stop, its worker's give-back included, SHALL fit in the 45 seconds the examples give it. The deployment guide SHALL say how to turn it off for a server that must do no heavy work (`AXIS_CONVERT_ON_THIS_SERVER=false`, or checks only on a worker) and how to give it a GPU.

#### Scenario: Read-only, one container
- **WHEN** the Compose example's `axis` service runs read-only with its disks mounted read-write and storage writable, and no worker service
- **THEN** a trial conversion is encoded by this server's own worker and passes

#### Scenario: A server that does no heavy work
- **WHEN** the `axis` service sets `AXIS_CONVERT_ON_THIS_SERVER=false`
- **THEN** no worker program runs in it, and the Settings page shows the setting as given and off
