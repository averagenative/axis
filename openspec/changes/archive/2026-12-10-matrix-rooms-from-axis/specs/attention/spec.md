## ADDED Requirements

### Requirement: A Matrix destination is set up by signing in
The Notices page SHALL let an administrator set up a Matrix destination, new or in use, by signing in to a homeserver with a user name and a password, or with an access token typed by hand, and then choosing a room the account is in or is invited to, or creating a room with one person invited. Signing in SHALL ask the homeserver for an access token with the device name "Axis notices", and Axis SHALL keep only the token; the password SHALL NOT be stored, logged, or put into a page, an address or a message. The token SHALL wait in the daemon's memory alone, for the administrator who signed in, until a room is chosen, a newer sign-in of that administrator replaces it, it has not been used for 15 minutes, or the administrator starts again; and nothing of the destination SHALL be saved before a room is chosen. The rooms SHALL be listed by their names, else their aliases, else their ids, each with its id, at most 100 of them with the number of the rest; an encrypted room SHALL be marked and SHALL NOT be chosen. A created room SHALL be private, SHALL NOT be encrypted by Axis's request, and SHALL invite the person given, who MAY be found in the homeserver's user directory or typed as a Matrix id. Every request to the homeserver SHALL go out as the Webhook notifier's messages do. What the homeserver answers SHALL be shown as text only, and the token SHALL never be shown.

#### Scenario: Sign in
- **WHEN** an administrator signs in to `https://matrix.example.com` as `axis` with the right password
- **THEN** the homeserver is asked for a token with the device name "Axis notices", the page lists the rooms of `@axis:example.com`, and no setting of the Webhook notifier changed

#### Scenario: A wrong password
- **WHEN** the homeserver answers the sign-in with 403
- **THEN** the page says that the homeserver refused the user name or the password, shows the address and the user name again but not the password, and nothing is kept

#### Scenario: No password login
- **WHEN** the homeserver offers single sign-on and no password login
- **THEN** the page says that the homeserver does not take a password from Axis, points to the access token, and sends no password

#### Scenario: A token by hand
- **WHEN** an administrator gives the homeserver's address and an access token that the homeserver takes
- **THEN** the page lists the account's rooms

#### Scenario: Choose a room
- **WHEN** the account is in "The Lantern Keepers", in a room that has only an alias, in one that has neither, and in an encrypted one, and the administrator chooses "The Lantern Keepers"
- **THEN** the list showed the name, the alias and the id, each with the room's id, and the encrypted room could not be chosen; a new destination is saved with the homeserver's address, that room's id, the token and the events offered, and the Webhook notifier runs

#### Scenario: More rooms than are listed
- **WHEN** the account is in 130 rooms
- **THEN** 100 are listed, and the page says that 30 more are not

#### Scenario: An invitation
- **WHEN** the administrator chooses a room the account is invited to
- **THEN** the account joins it before the destination is saved

#### Scenario: Create a room and invite a person
- **WHEN** the administrator creates the room "Axis notices" with `@ann:example.com` invited
- **THEN** the homeserver is asked for a private room named "Axis notices" without encryption that invites `@ann:example.com`, and the destination is saved with its id

#### Scenario: Find a person
- **WHEN** the administrator searches the directory for "ann"
- **THEN** each person found is shown with their display name and their Matrix id, to be invited; when nobody is found or the homeserver refuses the search, the page says so and the Matrix id can be typed

#### Scenario: What the homeserver says is text
- **WHEN** a room's name or a person's display name holds markup, control characters or a thousand characters
- **THEN** it is shown as text, on one line, cut to 80 characters, and a room id that breaks the rule for a room id is not offered

#### Scenario: The password and the token are not shown
- **WHEN** an administrator signs in, chooses a room, and the homeserver refuses a step
- **THEN** no page, address, or line of the log holds the password or the token

#### Scenario: A sign-in that ended
- **WHEN** a room is chosen from a page whose sign-in expired or was replaced by a newer one
- **THEN** nothing is saved, and the page says to sign in again

#### Scenario: A destination changed meanwhile
- **WHEN** an administrator signs in to choose another room for Phone, and Phone is removed and another destination takes its place before the room is chosen
- **THEN** nothing is saved, and the page says that the destination was changed or removed in the meantime

#### Scenario: Not an administrator
- **WHEN** a user who is not an administrator requests one of these pages or posts to it
- **THEN** the response is 403, and no request is sent to a homeserver
