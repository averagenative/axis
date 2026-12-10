## MODIFIED Requirements

### Requirement: Which traffic is bound
With scope `internet`, the binding SHALL cover the indexers' connections (searches, release files, an indexer's own site after a redirect) and the metadata providers' (data and artwork), and what plugins send through the daemon, to public addresses; with scope `all`, every connection of the daemon's HTTP client, the download clients' and media servers' included, to any address. What a plugin or a script sends by itself is not covered by any scope. No scope SHALL cover a connection to a loopback address, the database's connections or name lookups.

#### Scenario: A Prowlarr on the same network
- **WHEN** the scope is `internet` and the indexer is at 192.168.77.50
- **THEN** its searches are not tied to the interface and are made while it is down

#### Scenario: Scope all
- **WHEN** the scope is `all`
- **THEN** a download client's connection leaves by the interface, and is refused while it is down

#### Scenario: A notification while the VPN is down
- **WHEN** a plugin asks the daemon to send a request to a public address and the interface is down
- **THEN** the request is refused, and the plugin is told so
