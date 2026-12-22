# outbound-binding Specification (delta)

## ADDED Requirements

### Requirement: A book source's connections are bound as an indexer's traffic is
The connections of the Books module's direct sources SHALL be of a traffic kind of their own: the HTTPS requests of a source's definition, the IRC source's connection to its network, and each DCC transfer. The "internet" scope SHALL bind that kind to the outbound interface as it binds an indexer's traffic, also for a connection that the HTTP client does not make, which SHALL be bound on its socket before it connects. When the interface is missing, down or without an address, such a connection SHALL NOT be made, the source's row on Book sources SHALL say so, and nothing SHALL be sent another way. The Outbound network page SHALL list the kind with whether it is bound.

#### Scenario: A direct source while the interface is down
- **WHEN** `outbound.bind` names an interface that is down and a book's search asks a direct source
- **THEN** no request is sent to the source, and its row on Book sources says that the outbound interface is down

#### Scenario: IRC while the interface is down
- **WHEN** the IRC source is on with a search that waits, `outbound.bind` names tun0, and tun0 goes down
- **THEN** no connection to the network and no DCC transfer is made while it is down, nothing leaves by the default route, no release is put on the blocklist, and the search is sent through tun0 when it is up

### Requirement: Mail for books is bound as a metadata provider's traffic is
The connections that send books by mail SHALL be of a traffic kind of their own, made by the daemon only. The "internet" scope SHALL bind that kind to the outbound interface when the server's address is public, as it binds a metadata provider's traffic, and the "all" scope always. The traffic kinds that existed before SHALL be bound as before. The connection to an SMTP server, which the HTTP client does not make, SHALL be bound on its socket before it connects. When the interface is missing, down or without an address, such a connection SHALL NOT be made, the send SHALL wait as for a temporary failure, the book's page and Sending books SHALL say that the outbound interface is down, and nothing SHALL be sent another way. The Outbound network page SHALL list the kind with whether it is bound.

#### Scenario: Mail while the interface is down
- **WHEN** `outbound.bind` names tun0, tun0 is down, and a book is sent to a device through an SMTP server at a public address
- **THEN** no connection to the server is made, nothing leaves by the default route, and the send waits and is tried again

#### Scenario: A relay on the local network
- **WHEN** the scope is `internet` and the SMTP server set is at 192.168.1.20
- **THEN** the connection to it is not tied to the interface, and is made while the interface is down
