# web-auth Specification (delta)

The requirement modified here is one of the change `add-request-portal`, which is archived before this one.

## ADDED Requirements

### Requirement: An account without a password
Only an account whose role is requester SHALL be able to have no password, and the database SHALL refuse any other. An account without a password SHALL NOT be able to log in with one anywhere, and its state SHALL NOT be visible in the answer to a login. An administrator or an ordinary user SHALL sign in with a password only: no provider identity and no passkey SHALL open the engine's interface.

#### Scenario: An administrator always has a password
- **WHEN** a statement tries to store an administrator or an ordinary user with no password hash
- **THEN** the database refuses it

#### Scenario: At the engine's login
- **WHEN** the username of a requester without a password is submitted to the engine's login page
- **THEN** the response is that of a wrong password, after one password hash

#### Scenario: A provider identity opens no page of the engine
- **WHEN** a session made by a provider sign-in is presented to the engine's interface
- **THEN** it is treated as no session

## MODIFIED Requirements

### Requirement: The requester role
There SHALL be a third role, requester, below the ordinary user. A requester SHALL have no access to the engine's interface at all: no session of the engine's interface SHALL exist for a requester, and every route of the main listener that is not public SHALL refuse one, whatever the route's own class. An administrator SHALL create a requester on the Users page, or invite one (capability `portal-invites`), and SHALL be able to change an account's role among the three. A change of an account's role SHALL end every session and every portal session proof of that account at once. A requester's password is typed into the portal, so a change of a requester to another role SHALL set a new password in the same step, held to the rule of the new role and not the password the account has; without one the change SHALL be refused. The change SHALL delete the account's provider identities and passkeys, which the engine's interface does not accept, and SHALL revoke an open new way in for it. The rule that an enabled administrator always exists SHALL be unchanged.

#### Scenario: Created by an administrator
- **WHEN** an administrator creates the account `robin` with the role requester
- **THEN** the account exists with that role, with a password, and with its automatic-approval switches as the installation sets them for new accounts

#### Scenario: No session for a requester
- **WHEN** a session row exists for an account whose role is requester (written from outside, or left from before a role change)
- **THEN** a request that presents its cookie is treated as unauthenticated on every route

#### Scenario: A role change ends sessions
- **WHEN** an administrator makes a logged-in ordinary user a requester
- **THEN** that user's next request to the engine's interface is sent to the login page, and logging in there is refused

#### Scenario: A requester given another role
- **WHEN** an administrator makes the requester `vic` an ordinary user
- **THEN** the change is refused without a new password or with the one `vic` has, and once it is made with a new one, the password `vic` typed into the portal fails at the engine's login

#### Scenario: The last administrator
- **WHEN** an attempt is made to make the only enabled administrator a requester
- **THEN** it is refused

#### Scenario: A requester without a password given another role
- **WHEN** an administrator makes a requester who signs in with a passkey an ordinary user, with a new password
- **THEN** the account logs in to the engine's interface with that password, its passkey is deleted, and without a new password the change is refused
