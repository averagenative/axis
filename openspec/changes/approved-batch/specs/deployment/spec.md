## ADDED Requirements

### Requirement: The request portal can keep its own log files
`axis-portal` SHALL write no file unless its `log_dir` (`AXIS_PORTAL_LOG_DIR`) is set. With it set, the portal SHALL write, by the daemon's own code and rules for log files (rotation, the counts kept, the folder's cap, mode 0750 and 0640, no symbolic link followed, a folder every user may write refused, a folder that can't be written said once on standard error while the portal goes on), `axis.log` (every line of its standard error) and `access.log` (one line for each request, in the daemon's `access.log` format) in that folder, and nothing else anywhere. `log_max_size`, `log_keep`, `log_max_total` and `log_access_routine` (`AXIS_PORTAL_LOG_*`) SHALL mean what the daemon's `log.*` keys of those names mean, with the same defaults and bounds. A line SHALL name as its user the account the daemon gave for the session (at a login, the account that logged in), and `-` before the daemon has said who it is; its client SHALL be the address the portal decided, the one a proxy in `trusted_proxies` forwarded for, else the connection's. No line SHALL hold a query string, a header, a cookie, a CSRF token, the token, a password or a body. The stylesheet and the probe SHALL be left out while they succeed, unless `log_access_routine` is true. The image SHALL have `/var/log/axis-portal`, owned by user 1000 and group 0 with mode 0770, and the Compose, Kubernetes and Quadlet examples SHALL show, as lines to uncomment, the variable and a volume there. The daemon's page Log files SHALL say that the portal's files are in the portal's own folder, which it does not read, and SHALL not list them.

#### Scenario: A requester's visit
- **WHEN** the portal runs with `AXIS_PORTAL_LOG_DIR` behind its trusted proxy, and a requester logs in, opens the home page and searches for a title
- **THEN** `access.log` has `robin 203.0.113.5 POST /login 303`, `robin 203.0.113.5 GET / 200` and `robin 203.0.113.5 GET /search 200`, no line holds what was searched for, the password, the session cookie or the token, and `axis.log` has the portal's own lines from its start

#### Scenario: Routine requests
- **WHEN** the stylesheet and the probe are asked for and answered 200
- **THEN** `access.log` has no line for them, unless `AXIS_PORTAL_LOG_ACCESS_ROUTINE` is true

#### Scenario: Not set
- **WHEN** the portal runs without `AXIS_PORTAL_LOG_DIR`, where it can write nothing
- **THEN** it serves every page and writes no file
