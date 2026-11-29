## ADDED Requirements

### Requirement: The database check runs in the daemon's container
`axisd --check-database` SHALL run in the daemon's own container, beside the daemon that serves there, with the configuration the daemon has (the environment, a configuration file, secrets from files) and the disks at the paths the daemon sees them at: it SHALL need no other setting, SHALL take no lock and listen on nothing, and SHALL write nothing to the container's filesystem, so that it works with a read-only root filesystem. The deployment guide SHALL say how to run it under Compose, Kubernetes and Quadlet and what its exit statuses mean.

#### Scenario: Beside the daemon
- **WHEN** a daemon serves and `axisd --check-database` runs with the same configuration
- **THEN** it reports with exit status 0 on a database and disks that agree, and the daemon stays ready throughout

#### Scenario: No database named
- **WHEN** it runs without a database URL
- **THEN** it says that a database URL is required and exits with status 2
