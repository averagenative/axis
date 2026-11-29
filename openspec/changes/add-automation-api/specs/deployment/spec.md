# deployment Specification (delta)

## ADDED Requirements

### Requirement: The API listener is off in the examples
The Compose, Kubernetes and Quadlet examples SHALL leave the API listener off, and each SHALL show, commented, how to switch it on and publish its port to the home network only. The Kubernetes example SHALL have a Service for the API's port and a NetworkPolicy that admits only a namespace a person names. `tests/check-examples.sh` SHALL switch the listener on in one example and run the user guide's walk-through against it, with stand-ins for an indexer and a download client.

#### Scenario: Left out by default
- **WHEN** an example is brought up as it is published
- **THEN** no API listener runs

#### Scenario: The walk-through in a container
- **WHEN** the check switches the API on in the Compose example and runs the guide's curl walk-through with made-up titles
- **THEN** each step answers as the guide says, and the movie ends in the library

### Requirement: The guide says where the API may be reached from
`deploy/README.md` SHALL have a section "The API" that says how to switch the listener on, that its port is for the home network, and what a reverse proxy in front of it must do: route to the API's port and to nothing else of Axis, on a host name of its own; terminate TLS and send HSTS; limit the request size to 16 KiB, the time for a request's head and body, and the connections from one address; allow at least 75 seconds for an answer; pass `X-Forwarded-For`; and be listed in `server.trusted_proxies`. Until the API's independent security review has passed, the section and every document that tells how to reach the API SHALL say that it is for the home network or a VPN only. After it, the section SHALL offer a VPN first and such a proxy second, and SHALL say what the review covered and what it left.

#### Scenario: Before the review
- **WHEN** a person reads `deploy/README.md` or the guide's page for the API before the review has passed
- **THEN** each says that the API is for the home network or a VPN only, and neither shows a proxy that publishes it

#### Scenario: Never through the main port's route
- **WHEN** a person reads the section's proxy example
- **THEN** its route reaches the API's port only, and the main listener is not behind it
