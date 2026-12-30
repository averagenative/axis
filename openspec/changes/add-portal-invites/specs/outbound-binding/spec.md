# outbound-binding Specification (delta)

## ADDED Requirements

### Requirement: Sign-in traffic is bound as a metadata provider's traffic is
The daemon's connections to sign-in providers SHALL be a kind of traffic of their own, bound as a metadata provider's is: to the configured interface when the address is public under the scope "internet", and always under the scope "all". While the interface is not there, no such connection SHALL be made. The providers that Axis knows by name SHALL be reached at public addresses only. The generic provider SHALL be able to be on the local network.

#### Scenario: The interface is down
- **WHEN** the outbound interface is down and a person signs in with Google
- **THEN** nothing is sent, the person is told that the sign-in does not work now, and a way that needs no provider still signs in

#### Scenario: A provider at home
- **WHEN** the generic provider has a private address and the scope is "internet"
- **THEN** it is reached directly

#### Scenario: A named provider at a private address
- **WHEN** the name of Google's token endpoint resolves to a private address
- **THEN** no connection is made
