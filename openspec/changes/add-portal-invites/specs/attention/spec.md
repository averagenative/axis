# attention Specification (delta)

## ADDED Requirements

### Requirement: Notices about people who join
There SHALL be a notice, each naming its one thing and linking to the page where it can be acted on, for: a person who joined by an invite, every way added to an account that exists, a password that a person set, a new way in that was used, an account that waits for approval, an invite that could not be mailed or whose mail has an unknown outcome, a provider that refuses Axis's settings or whose endpoints or keys changed so that sign-in with it stopped, and a passkey whose counter went backwards. A notice SHALL hold no link of an invite, no e-mail address and no subject.

#### Scenario: Someone joined
- **WHEN** a person joins by an invite
- **THEN** a notice under "Worth a look" names the username, the kind of way and the invite, and links to the account

#### Scenario: A way was added
- **WHEN** a person who joined five minutes ago adds a second way
- **THEN** a notice names the account and the kind of way, and links to the account

#### Scenario: An account waits
- **WHEN** an account needs approval
- **THEN** a notice links to the account's row with **Approve** and **Turn down**, and ends when either was chosen

#### Scenario: A mail that was refused
- **WHEN** the mail server refuses the address of an invite
- **THEN** a notice links to that invite and does not hold the address

#### Scenario: A provider refuses Axis
- **WHEN** a provider answers an exchange with `invalid_client`
- **THEN** one notice names the provider and links to its card, and ends after a sign-in with it succeeds
