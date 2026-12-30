# deployment Specification (delta)

## ADDED Requirements

### Requirement: Joining by invite is not called reviewed before its review
Until the independent security review of this change has passed, the page that switches joining on, the guide and every deployment example that names it SHALL say that joining by invite and the ways to sign in have not been reviewed for the internet. After it, the deployment guide SHALL say what the review covered and what it left. A check SHALL hold this, as it does for the portal.

#### Scenario: Before the review
- **WHEN** the check runs while the review is not recorded and one of the places lacks the statement
- **THEN** the check fails and names the place

#### Scenario: After the review
- **WHEN** the review is recorded and a place still says that there was none
- **THEN** the check fails and names the place

### Requirement: The portal's container still has no way out
The deployment examples SHALL keep the portal on networks without a route to the internet, SHALL give the portal no secret but its token, and SHALL show the providers' secrets as optional secret files of the daemon. The guides SHALL say how to keep the path of an invite out of the reverse proxy's log.

#### Scenario: A sign-in with the example's networks
- **WHEN** the Traefik example runs with a stand-in provider that only the daemon and the browser can reach
- **THEN** a person joins and signs in, and the portal's container can still not reach the provider

#### Scenario: The portal's environment
- **WHEN** the examples are read
- **THEN** no variable, file or secret of a provider is given to the portal's service
