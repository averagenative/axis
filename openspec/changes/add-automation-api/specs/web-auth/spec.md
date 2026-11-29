# web-auth Specification (delta)

## MODIFIED Requirements

### Requirement: Roles
The daemon SHALL restrict administrative routes to administrators and SHALL always keep at least one enabled administrator. Disabling, demoting or deleting an administrator SHALL also revoke every API token that account made, in memory before the change is written and in the same transaction as the change, and enabling the account again SHALL NOT bring the tokens back.

#### Scenario: Non-admin refused
- **WHEN** a non-administrator requests an administrative route
- **THEN** the response is 403

#### Scenario: Last administrator is protected
- **WHEN** an attempt is made to disable, delete or demote the only enabled administrator
- **THEN** it is refused

#### Scenario: Disabling a user ends their sessions
- **WHEN** an administrator disables a user
- **THEN** that user's sessions stop working immediately

#### Scenario: Disabling an administrator revokes their API tokens
- **WHEN** an administrator disables another administrator who made an API token
- **THEN** that token is refused from the next request on, and stays revoked when the account is enabled again

#### Scenario: Demoting or deleting an administrator revokes their API tokens
- **WHEN** an administrator who made an API token is made an ordinary user, or the account is deleted
- **THEN** that token is refused from the next request on, and the page "API access" says why

## ADDED Requirements

### Requirement: API token credential class
API tokens SHALL be a credential class of their own. They SHALL be looked at only by the API listener's gate and by "Try it" on the API's reference pages, which also needs the token's maker's session. No route of the main listener SHALL accept an API token in place of a session, and the API listener SHALL accept no session, worker token, portal token or metrics token. On the main listener, every path under `/api/` that is not the worker API's or the portal API's SHALL be answered 404 in JSON with the error `other-listener`, before any cookie or `Authorization` header is read.

#### Scenario: An API token on a page
- **WHEN** a request to `/films` on the main listener carries a valid API token as a bearer token and no session
- **THEN** it is treated as a request without a session

#### Scenario: The API's path on the main listener
- **WHEN** `/api/v1/movies` is requested on the main listener, with or without a session cookie or a token
- **THEN** the answer is 404 in JSON with the error `other-listener`, and no redirect to the login page

#### Scenario: A session on the API listener
- **WHEN** a request to the API listener carries only an administrator's valid session cookie
- **THEN** it is refused, and nothing is read or changed
