# requests Specification (delta)

## ADDED Requirements

### Requirement: Requests of an invited person go straight through unless approval is asked for
An account made by an invite SHALL start with automatic approval on for every kind that can be asked for, unless the invite or `portal.invite_requests_wait` asks for approval when it is used; then it SHALL start with it off. This SHALL count in place of the installation's switches for new accounts, which stay the rule for accounts that an administrator makes. The person's limits, the most seasons in one automatic approval, the portal's daily ceiling and one person's share of it SHALL hold as for anyone. An administrator SHALL be able to change the switches of the account afterwards.

#### Scenario: Straight through
- **WHEN** a person who joined with the default settings asks for a movie, and a default folder and profile are set
- **THEN** the request is approved and the search begins without an administrator

#### Scenario: Approval by the invite
- **WHEN** the invite asked for approval of requests
- **THEN** the person's request waits for an administrator

#### Scenario: Approval by the setting
- **WHEN** `portal.invite_requests_wait` is switched on after the invite was made and before it is used
- **THEN** the person's request waits for an administrator

#### Scenario: The limits hold
- **WHEN** an invited person asks for a series with six seasons, and then for more than their weekly limit
- **THEN** the first waits for an administrator, or is refused when it is more than the limit, and the second is refused

#### Scenario: Accounts that an administrator makes
- **WHEN** an administrator makes a requester on the Users page while `requests.new_auto_movies` is off
- **THEN** that account's requests wait, whatever the settings for invites say
