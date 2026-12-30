# portal-sign-in Specification (delta)

## ADDED Requirements

### Requirement: The ways to sign in are set up by an administrator
The daemon SHALL offer sign-in with Google, Apple, Discord, Microsoft, one generic OpenID Connect provider and passkeys, each off until an administrator switches it on. The page of the ways SHALL show for each provider the exact return address to register, a link to where the provider gives out its client, and a trial that runs a whole sign-in and changes nothing. Client secrets and Apple's key SHALL be secret settings that can also be given as files, and SHALL never be shown, logged or passed to the portal. Microsoft SHALL be set up for personal accounts or for one tenant, never for every tenant.

#### Scenario: Only what is on
- **WHEN** Google and passkeys are on
- **THEN** the login page and the page to join offer these two, and `flow_start` for Discord is refused

#### Scenario: A secret stays with the daemon
- **WHEN** a client secret is saved and every operation of the portal API and every page is then read
- **THEN** none holds it, and no log line does

#### Scenario: A trial
- **WHEN** an administrator runs the trial of a provider with an identity that has no account
- **THEN** the page says whether every step worked, and no account, identity or session was made

#### Scenario: Every tenant is refused
- **WHEN** `common` or `organizations` is typed as Microsoft's tenant
- **THEN** it is refused with a sentence that says why

#### Scenario: A provider is switched off
- **WHEN** an administrator switches a provider off that is the only way of two people, and chooses to end its sessions
- **THEN** the confirmation names both people, no sign-in with it works from then on, and every session opened with it has ended

### Requirement: An identity is its issuer and its subject
The daemon SHALL bind a provider's identity to an account by the exact issuer and the exact subject, unique over all accounts, and by nothing else. It SHALL request no e-mail address, name or picture, and SHALL read, store and log none when a provider sends them all the same. It SHALL never link an identity to an account by itself.

#### Scenario: The same address at two providers
- **WHEN** a person with an account by Google signs in with a Microsoft identity whose token carries the same e-mail address
- **THEN** they are not signed in, and no identity is added

#### Scenario: Claims that were not asked for
- **WHEN** an ID token carries `email`, `email_verified`, `name` and `picture`
- **THEN** none of the values is in the database, a log line, a page or an answer

#### Scenario: The same subject at two issuers
- **WHEN** two providers give the same subject
- **THEN** they are two identities, and each opens only the account it is bound to

### Requirement: A sign-in belongs to the browser that began it and works once
A sign-in with a provider SHALL use the authorization code grant with PKCE (S256), a random state and, where the provider gives an ID token, a random nonce. What belongs to a sign-in SHALL be sealed by the daemon and kept in the browser's cookie, so that the portal can neither read nor change it and the daemon stores nothing for a sign-in that has only begun. The daemon SHALL accept the return only with the sealed value of the same sign-in, within 10 minutes, once. The return address SHALL be built from `portal.public_url` and SHALL be different for each provider. A sign-in that ends well SHALL give a session proof made at that moment, SHALL end the session that the browser had, and SHALL lead to a path of the portal.

#### Scenario: An attacker's return address
- **WHEN** an attacker completes a sign-in at the provider and has a victim's browser open the return address with the attacker's code and state
- **THEN** the victim is not signed in and the code is not exchanged

#### Scenario: Used twice
- **WHEN** the same return address with the same cookie is sent a second time
- **THEN** it is refused, and no request goes to the provider

#### Scenario: Too late
- **WHEN** the provider sends the browser back after 11 minutes
- **THEN** the person is asked to begin again, and no request goes to the provider

#### Scenario: A changed cookie
- **WHEN** any byte of the sealed value is changed
- **THEN** the return is refused

#### Scenario: Another provider's return address
- **WHEN** a code and state of a sign-in with one provider arrive at the return address of another
- **THEN** it is refused and no code is sent to either provider

#### Scenario: A session planted before
- **WHEN** a browser carries a session cookie that an attacker planted and its user signs in
- **THEN** the proof is a new one, the planted session has ended, and the attacker's copy opens nothing

#### Scenario: Begun and never finished
- **WHEN** 100,000 sign-ins are begun and none is finished
- **THEN** the daemon holds no more memory for them than before, and a sign-in works

#### Scenario: Where it leads
- **WHEN** a sign-in was begun with a `next` that is an absolute address
- **THEN** the person arrives at `/`

### Requirement: An ID token is checked in full
The daemon SHALL accept an ID token only when its signature verifies with a key of the provider under an algorithm that Axis allows for that provider, its issuer is exactly the provider's, its audience is Axis's client, it has not ended and is not older than 10 minutes with 2 minutes of tolerance for clocks, its nonce is that of the sign-in, and its subject is 1 to 255 printable ASCII characters. A token without a signature, with a keyed-hash algorithm, or with a critical header member SHALL be refused, and a key or an address inside the token SHALL never be used. A refusal SHALL look the same to the person whatever the rule was. The log SHALL name the rule and nothing of the token.

#### Scenario: Each check by itself
- **WHEN** tokens that are right but for one of signature, issuer, audience, authorized party, end, age, nonce and subject are presented
- **THEN** each is refused, the person sees the same page each time, and the log names the rule

#### Scenario: Algorithms that are not allowed
- **WHEN** a token says `none`, or says HS256 and is signed with the provider's public key as the secret
- **THEN** it is refused

#### Scenario: A key inside the token
- **WHEN** a token's header carries `jwk` or `jku` with a key that verifies it
- **THEN** it is refused, and nothing is fetched

#### Scenario: A clock that is wrong
- **WHEN** a token is refused because its times and the server's clock differ by more than the tolerance
- **THEN** the log says by how many seconds, and that a clock is wrong

### Requirement: A provider's keys and endpoints
The daemon SHALL fetch a provider's keys and endpoints itself, over https with the certificate checked, with a bound on size and time and with no redirect followed. The generic provider's discovery document SHALL name exactly the issuer that was typed, and an administrator SHALL confirm the hosts of its endpoints. When an endpoint moves to another host, sign-in with that provider SHALL stop until an administrator has confirmed it. Keys SHALL be kept for at most 24 hours. An unknown key SHALL cause at most one fetch in 5 minutes.

#### Scenario: Another issuer in the document
- **WHEN** the document at the typed issuer names another issuer
- **THEN** the page refuses to save and says so

#### Scenario: An endpoint moves
- **WHEN** the token endpoint in the document is later at another host
- **THEN** the client secret is not sent there, sign-in with that provider stops, and a notice links to the page

#### Scenario: A new key
- **WHEN** the provider begins to sign with a key that was not in the set
- **THEN** the set is fetched once and the sign-in succeeds

#### Scenario: Made-up keys
- **WHEN** a hundred tokens with a hundred unknown key identifiers arrive within a minute
- **THEN** the key set was fetched at most once

#### Scenario: A redirect
- **WHEN** the token endpoint answers with a redirect
- **THEN** it is not followed and the sign-in fails

### Requirement: Discord is asked who the person is
For a provider that gives no ID token, the daemon SHALL exchange the code itself, SHALL ask the provider once for the user's identifier with the access token, SHALL accept only an identifier of 1 to 20 digits, and SHALL revoke and forget the access token. It SHALL never accept an access token from a browser, the portal or an app.

#### Scenario: Signing in with Discord
- **WHEN** a person whose Discord identity is bound signs in with it
- **THEN** they are signed in, the access token was revoked, and it is in no table and no log

#### Scenario: A token from outside
- **WHEN** a caller sends an access token in place of a code
- **THEN** it is refused with 422

### Requirement: A sign-in that is not known says nothing
An identity or a passkey that no account has, and one whose account is disabled, SHALL be answered with the same status and the same page, which tells a person who was invited to open their invitation. No page, status or message of the portal SHALL say whether an account exists for a person, and no page SHALL ask for an e-mail address.

#### Scenario: Unknown and disabled
- **WHEN** a person signs in with an identity that no account has, and another with the identity of a disabled account
- **THEN** both get the same status and the same body, and no session is made

#### Scenario: The passkey page names nobody
- **WHEN** a stranger opens the login page and begins a passkey sign-in
- **THEN** the options hold no credential identifier and no name

### Requirement: Passkeys
The daemon SHALL register a passkey with a random challenge used once, no attestation, a discoverable credential, user verification, and the host of `portal.public_url` as the relying party. It SHALL accept a passkey sign-in only when the challenge, the type, the exact origin, the relying party, the flags for presence and verification, the user handle and the signature all hold. An account SHALL have at most 10. A counter that goes backwards SHALL be logged and raise a notice, and SHALL NOT refuse the sign-in. A change of the host in `portal.public_url` SHALL first say how many passkeys stop working and who has no other way.

#### Scenario: Joining and signing in
- **WHEN** a person joins with a passkey, signs out and signs in with it
- **THEN** they are in the same account, and no password and no provider was involved

#### Scenario: Each check by itself
- **WHEN** answers of an authenticator are presented that are right but for one of challenge, type, origin, relying party, presence, verification, user handle and signature
- **THEN** each is refused

#### Scenario: A challenge used twice
- **WHEN** a right answer is sent a second time
- **THEN** it is refused

#### Scenario: A key in another form
- **WHEN** a registration carries a key of another algorithm, another curve or another encoding than the two that are known
- **THEN** it is refused, and nothing is stored

#### Scenario: The counter goes backwards
- **WHEN** a passkey whose counter was 41 signs in with 12
- **THEN** the person is signed in, and a notice names the account

#### Scenario: The host changes
- **WHEN** an administrator changes `portal.public_url` to another host while four passkeys exist and two people have nothing else
- **THEN** the page says so with both names before anything is saved

### Requirement: One script, on three pages
The portal SHALL serve one script, of at most 4 KiB, from its own address. The content security policy of `/login`, `/join` and `/account` SHALL allow that one file by its full address and nothing else: no inline script, no other file and no connection. Every other page SHALL allow no script. The script SHALL make no request and SHALL write no markup. Without script, every way but passkeys SHALL work.

#### Scenario: The policies
- **WHEN** every page of the portal is fetched
- **THEN** the policy of three pages names the script's full address, and that of every other page allows no script

#### Scenario: The script's bounds
- **WHEN** the script is measured and read by a check
- **THEN** it has at most 4,096 bytes and none of `fetch`, `XMLHttpRequest`, `WebSocket`, `eval`, `innerHTML` and `document.write`

#### Scenario: Without script
- **WHEN** a browser without script opens the login page
- **THEN** no passkey button is shown, and the providers' buttons work

### Requirement: Adding and removing ways
A signed-in person SHALL be able to see, add and remove the ways of their own account. Adding and removing SHALL need a session that was confirmed by a sign-in within the last 10 minutes. A way that is being added SHALL be bound only in the session that began it. An identity of another account SHALL be refused. The last way of an account SHALL NOT be removed by the person. Removing a way SHALL end the sessions opened with it. An administrator SHALL be able to remove any way after a confirmation that says when the person is left with none.

#### Scenario: A second way
- **WHEN** a person who joined with Google adds a passkey
- **THEN** both open the same account

#### Scenario: An old session
- **WHEN** a session whose last sign-in was a day ago asks to add or to remove a way
- **THEN** the person first signs in again with a way of the account, and nothing is changed until then

#### Scenario: Confirmed as someone else
- **WHEN** the confirmation is made with an identity of another account
- **THEN** the session is not confirmed and stays the session it was

#### Scenario: An attacker's identity
- **WHEN** an attacker has a signed-in victim's browser open the return address of a sign-in that the attacker began to add a way
- **THEN** nothing is bound to the victim's account

#### Scenario: The last way
- **WHEN** a person with two ways removes both at the same moment from two pages
- **THEN** one is removed and the other is refused

#### Scenario: Bound elsewhere
- **WHEN** a person adds an identity that another account has
- **THEN** it is refused, and stays bound to the other account

### Requirement: Passwords are a fallback
A person SHALL be able to join with a password, or to add or change one, only while `portal.invite_passwords` is on. It SHALL be off by default, and SHALL NOT be possible to switch on while `portal.password_login` is off. A password chosen in the portal SHALL follow the rule for requesters. Requesters who have a password SHALL keep it, and it SHALL work while `portal.password_login` is on, which is the default. Before an administrator switches `portal.password_login` off, the page SHALL name the people who have no other way. Switching it off SHALL delete no password.

#### Scenario: Off by default
- **WHEN** a person opens a link with the default settings
- **THEN** no password can be chosen, and `join_password` and `password_set` are refused

#### Scenario: The fallback is on
- **WHEN** a person joins with a password of 12 characters while the fallback is on
- **THEN** they can log in with it, and one of 11 characters or one that holds the username is refused with the rule

#### Scenario: Off and on again
- **WHEN** `portal.password_login` is switched off and later on
- **THEN** in between nobody signs in with a password, and afterwards the same passwords work

### Requirement: Signing out everywhere
A person SHALL be able to end every session of their own account, and an administrator SHALL be able to do it for any requester. It SHALL end, at once and together, every session, every remembered browser, every sign-in under way for the account and every session that is being made at that moment. It SHALL change no way to sign in.

#### Scenario: By an administrator
- **WHEN** an administrator signs `robin` out everywhere while `robin` has two sessions
- **THEN** the next request of each is sent to the login page, and `robin` can sign in again

#### Scenario: A sign-in that was under way
- **WHEN** an account is signed out everywhere between the check of a sign-in and the making of its session
- **THEN** the session that is made is not accepted

#### Scenario: A remembered browser
- **WHEN** an account is signed out everywhere
- **THEN** its remembered browsers are strangers until their next sign-in

### Requirement: Sign-ins cannot exhaust the daemon or a provider
The daemon SHALL make at most 30 exchanges with providers a minute for browsers that are not remembered and 30 for those that are, at most two at a time and eight waiting, on threads that neither the engine's pages nor the other operations use. The portal SHALL count the operations of this capability in the budgets that it has for calls without a session, for remembered browsers and for sessions. A refusal by a limit SHALL be 429 with the time to wait.

#### Scenario: A flood of bad codes
- **WHEN** a hundred returns with good cookies and made-up codes arrive within a minute from browsers that are not remembered
- **THEN** the provider was asked at most 30 times, and a remembered browser signs in

#### Scenario: A slow provider
- **WHEN** a provider answers nothing for the whole deadline and ten people sign in with it
- **THEN** searches in the portal and the engine's pages are answered as before

### Requirement: What a held portal added can be removed
An administrator SHALL be able to give a time and see every account, way and session made since then and every open invite. One confirmed action SHALL end every portal session, remove those accounts and ways, and revoke those invites. Every way that is added to an account SHALL be in the audit log with the account, the kind and the time.

#### Scenario: After a break-in
- **WHEN** an administrator gives a time after which one account joined, one way was added to an older account and two invites were made, and confirms
- **THEN** that account and that way are gone, the older account keeps its older way, both links are dead, and every session of the portal has ended

#### Scenario: Nothing secret in the audit log
- **WHEN** people join, sign in, fail to, add and remove ways with debug logging on
- **THEN** no line of any log holds a code, a state, a nonce, a verifier, a token, a secret, a subject, a credential identifier or an e-mail address
