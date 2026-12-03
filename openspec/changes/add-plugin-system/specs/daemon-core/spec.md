## MODIFIED Requirements

### Requirement: Health-check mode
The daemon binary SHALL offer a mode that checks a running daemon's health endpoint using the same configuration and exits 0 when healthy and non-zero otherwise, without opening database connections, starting jobs or loading plugins.

#### Scenario: Healthy
- **WHEN** health-check mode runs while the daemon is healthy
- **THEN** it exits 0

#### Scenario: Unhealthy or absent
- **WHEN** health-check mode runs while the daemon reports unhealthy or is not listening
- **THEN** it exits non-zero within five seconds

#### Scenario: Plugins are on
- **WHEN** health-check mode, the database check or `--version` runs while plugins are enabled
- **THEN** no plugin is loaded
