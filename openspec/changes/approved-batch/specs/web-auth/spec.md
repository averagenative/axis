## ADDED Requirements

### Requirement: A password set on the accounts table is typed twice
On the User accounts page, the form of an account's row that sets its password (Set password), and the form that gives a requester another role with a new password (Change role to user, Change role to administrator), SHALL each have a second password box, Password again, as the New account form has, each box with a label for screen readers. A post whose two passwords differ, or that lacks the second, SHALL change nothing and SHALL be answered "The two passwords do not match.", after the password rules are checked as before. The boxes and the button SHALL wrap one under the other on a narrow screen.

#### Scenario: Two passwords that differ
- **WHEN** an administrator sets an account's password with two passwords that differ, or with one only
- **THEN** the page says "The two passwords do not match.", the password is as it was, and the account's sessions go on

#### Scenario: A requester made a user with two passwords that differ
- **WHEN** an administrator changes a requester's role to user with a new password and a Password again that differs
- **THEN** the change is refused and the account is still a requester
