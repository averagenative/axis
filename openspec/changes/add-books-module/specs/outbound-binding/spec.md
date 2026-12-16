# outbound-binding Specification (delta)

## ADDED Requirements

### Requirement: A book source's connections are bound as an indexer's traffic is
The connections of the Books module's direct sources SHALL be of a traffic kind of their own: the HTTPS requests of a source's definition, the IRC source's connection to its network, and each DCC transfer. The "internet" scope SHALL bind that kind to the outbound interface as it binds an indexer's traffic, also for a connection that the HTTP client does not make, which SHALL be bound on its socket before it connects. When the interface is missing, down or without an address, such a connection SHALL NOT be made, the source's row on Book sources SHALL say so, and nothing SHALL be sent another way. The Outbound network page SHALL list the kind with whether it is bound.

#### Scenario: A direct source while the interface is down
- **WHEN** `outbound.bind` names an interface that is down and a book's search asks a direct source
- **THEN** no request is sent to the source, and its row on Book sources says that the outbound interface is down

#### Scenario: IRC while the interface is down
- **WHEN** the IRC source is on, `outbound.bind` names tun0, and tun0 goes down
- **THEN** no connection to the network and no DCC transfer is made while it is down, nothing leaves by the default route, and the connection is made again through tun0 when it is up
