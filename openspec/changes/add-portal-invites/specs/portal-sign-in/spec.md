# portal-sign-in Specification (delta)

## ADDED Requirements

### Requirement: The ways to sign in are set up by an administrator
The daemon SHALL offer sign-in with Google, Apple, Discord, Microsoft, one generic OpenID Connect provider and passkeys, each off until an administrator switches it on. The page of the ways SHALL show for each provider the exact return address to register, a link to where the provider gives out its client, and a trial. Client secrets and Apple's key SHALL be secret settings that can also be given as files, and SHALL never be shown, logged or passed to the portal. Microsoft SHALL be set up for personal accounts or for one tenant, never for every tenant.

A trial SHALL run a whole sign-in through the portal and change nothing. It SHALL work while the provider and joining are off. It SHALL begin with a link of one use that ends after 10 minutes and with the administrator's session, SHALL show in the portal only that it is over, and SHALL show its result only to that administrator, in the engine's interface.

Switching a provider off SHALL refuse every sign-in with it, one under way included. The administrator SHALL be able to end, in the same step, every session of every account that has an identity there, by moving the epoch of those accounts. The confirmation SHALL name the people who are left without a usable way, SHALL list the ways that were added through that provider, and SHALL offer to remove them.

#### Scenario: Only what is on
- **WHEN** Google and passkeys are on
- **THEN** the login page and the page to join offer these two, and `flow_start` for Discord is refused

#### Scenario: A secret stays with the daemon
- **WHEN** a client secret is saved and every operation of the portal API and every page is then read
- **THEN** none holds it, and no log line does

#### Scenario: A trial
- **WHEN** an administrator runs the trial of a provider that is off, while joining is off, with an identity that has no account
- **THEN** the portal says only that it is over, the card in the engine's interface says whether every step worked, and no account, identity or session was made

#### Scenario: A trial's link in other hands
- **WHEN** somebody else opens the link of a trial and completes it, and sends it a second time
- **THEN** they are signed in nowhere and are told nothing but that it is over, and the second time is refused

#### Scenario: Every tenant is refused
- **WHEN** `common` or `organizations` is typed as Microsoft's tenant
- **THEN** it is refused with a sentence that says why

#### Scenario: A provider is switched off
- **WHEN** an administrator switches a provider off that is the only way of two people, and chooses to end its sessions
- **THEN** the confirmation names both people, no sign-in with it works from then on, and every session of the accounts that have an identity there has ended

#### Scenario: What an intruder left behind
- **WHEN** somebody signs in as `robin` by a provider that was broken into, adds a passkey, and the administrator switches the provider off with its sessions
- **THEN** the confirmation names the passkey as added through that provider, with the time, and with the button that also removes it the passkey opens nothing

#### Scenario: Switched off during a sign-in
- **WHEN** a provider is switched off after a sign-in with it was checked and before its session was made
- **THEN** the session is not accepted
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
A sign-in with a provider SHALL use the authorization code grant with PKCE (S256), a random state and, where the provider gives an ID token, a random nonce. What belongs to a sign-in SHALL be sealed by the daemon and kept in the browser's cookie, so that the portal can neither read nor change it and the daemon stores nothing for a sign-in that has only begun. The daemon SHALL accept the return only with the sealed value of the same sign-in, within 10 minutes, once. The return SHALL be refused, before anything else in it is used, when the provider promises the member `iss` in its answers and it is missing, or when an `iss` that is there is not exactly the issuer of that provider. The return address SHALL be built from `portal.public_url` and SHALL be different for each provider. A return without the cookie of a sign-in with that provider SHALL be answered 404 without a question to the daemon. The portal SHALL send the browser only to an `https` address of printable characters. A sign-in that ends well SHALL give a session proof made at that moment, SHALL end the session that the browser had, and SHALL lead to a path of the portal.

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

#### Scenario: An answer without its issuer
- **WHEN** a provider that promises `iss` in its answers is on, and a return arrives without it, with that of another provider, or with an error and without it
- **THEN** each is refused, and no request goes to the provider

#### Scenario: An address that is no address
- **WHEN** the daemon's answer to `flow_start` carries an address that is not `https`, or that holds a line break or a quotation mark
- **THEN** the portal shows its page for a failure and sends the browser nowhere
### Requirement: An ID token is checked in full
The daemon SHALL accept an ID token only when its signature verifies with a key of the provider under an algorithm that Axis allows for that provider, its issuer is exactly the provider's, its audience is Axis's client, it has not ended and is not older than 10 minutes with 2 minutes of tolerance for clocks, its nonce is that of the sign-in, and its subject is 1 to 255 printable ASCII characters. A key that names an issuer SHALL be used for tokens of that issuer only. A token without a signature, with a keyed-hash algorithm, or with a critical header member SHALL be refused, and a key or an address inside the token SHALL never be used. A refusal SHALL look the same to the person whatever the rule was. The log SHALL name the rule and nothing of the token.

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

#### Scenario: A key of another tenant
- **WHEN** a token of the configured Microsoft tenant is signed with a key whose `issuer` names another tenant
- **THEN** it is refused
### Requirement: A provider's keys and endpoints
The daemon SHALL fetch a provider's keys and endpoints itself, over https with the certificate checked, with a bound on size and time and with no redirect followed. The generic provider's discovery document SHALL name exactly the issuer that was typed, and an administrator SHALL confirm the origins (scheme, host and port) of its endpoints. When an endpoint moves to another origin, sign-in with that provider SHALL stop until an administrator has confirmed it. When the client of the generic provider changes, or none of its former keys is left, sign-in with it SHALL stop until an administrator says that it is the same provider or removes its identities. Keys SHALL be kept for at most 24 hours. An unknown key SHALL cause at most one fetch in 5 minutes.

#### Scenario: Another issuer in the document
- **WHEN** the document at the typed issuer names another issuer
- **THEN** the page refuses to save and says so

#### Scenario: An endpoint moves
- **WHEN** the token endpoint in the document is later at another host, or at another port of the same host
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

#### Scenario: A provider installed anew
- **WHEN** the generic provider answers at the same issuer with a key set that shares no key with the former one
- **THEN** nobody signs in with it, a notice links to the page, and the page offers to keep or to remove its identities
### Requirement: Discord is asked who the person is
Discord sign-in SHALL work without an ID token. The daemon SHALL exchange the code itself, SHALL ask the provider once for the user's identifier with the access token, SHALL accept only an identifier of 1 to 20 digits, and SHALL revoke and forget the access token. An ID token that comes all the same SHALL never replace that question. It SHALL never accept an access token from a browser, the portal or an app.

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
The daemon SHALL offer the registration of a passkey with a random challenge used once, no attestation, a discoverable credential, user verification, and the host of `portal.public_url` as the relying party. It SHALL store a passkey only when all of these hold: the type `webauthn.create`, the challenge, the exact origin, no cross-origin flag, the relying party, the flags for presence, verification and attested data, a key of one of the two offered algorithms in its one known form, and a credential identifier of 1 to 1,023 bytes that no account has. It SHALL accept a passkey sign-in only when the type `webauthn.get`, the challenge, the exact origin, no cross-origin flag, the relying party, the flags for presence and verification, the user handle and the signature all hold. Bytes after the known form SHALL be refused unless the authenticator says that extensions follow. An account SHALL have at most 10. A counter that goes backwards SHALL be logged and raise a notice, and SHALL NOT refuse the sign-in. A change of the host in `portal.public_url` SHALL first say how many passkeys stop working and who has no other way.

#### Scenario: Joining and signing in
- **WHEN** a person joins with a passkey, signs out and signs in with it
- **THEN** they are in the same account, and no password and no provider was involved

#### Scenario: Each check by itself
- **WHEN** answers of an authenticator are presented that are right but for one of challenge, type, origin, relying party, presence, verification, user handle and signature
- **THEN** each is refused

#### Scenario: Each check of a registration by itself
- **WHEN** registrations are presented that are right but for one of type, challenge, origin, cross-origin flag, relying party, presence, verification, algorithm, length of the credential identifier, and a credential identifier that another account has
- **THEN** each is refused, and nothing is stored

#### Scenario: One ceremony's answer for the other
- **WHEN** the answer of a sign-in is sent to register a passkey, or that of a registration to sign in
- **THEN** it is refused

#### Scenario: Extensions after the key
- **WHEN** a registration carries bytes after the key, once with the flag for extensions and once without it
- **THEN** the first is stored and the second is refused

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
A signed-in person SHALL be able to see, add and remove the ways of their own account. Adding and removing SHALL need a session that was confirmed within the last 10 minutes. If the account has a usable passkey, only a passkey of the account SHALL confirm. Otherwise a sign-in with a way of the account SHALL confirm, and the daemon SHALL ask a provider that can do so for a fresh login and SHALL check when that login was. When a way is added after a sign-in at a provider that did not prove a fresh login, every other session of the account SHALL end.

A way that is being added SHALL be bound only in the session that began it. An identity of another account SHALL be refused. Each way SHALL keep a record of when it was added and of the ways that opened and confirmed the session it was added from. Every way that is added to an account that exists, and every password that a person sets, SHALL raise a notice.

The last usable way of an account SHALL NOT be removed by the person. A way is usable when it would open the account now: a way that is switched off, a password while the portal takes none, and a passkey of a former host are not. Removing a way, by the person or by an administrator, SHALL move the account's epoch in the same transaction. The page that confirms it SHALL list the ways that were added through the one that goes, directly or through others, and SHALL offer to remove them too. An administrator SHALL be able to remove any way after a confirmation that says when the person is left with none.

#### Scenario: A second way
- **WHEN** a person who joined with Google adds a passkey
- **THEN** both open the same account

#### Scenario: An old session
- **WHEN** a session whose last sign-in was a day ago asks to add or to remove a way
- **THEN** the person first signs in again with a way of the account, and nothing is changed until then

#### Scenario: Only the passkey confirms
- **WHEN** an account has Google and a passkey, and a session that was opened with Google a minute ago asks to add a way
- **THEN** the person is asked for the passkey, and nothing is added without it

#### Scenario: A provider that asked nobody
- **WHEN** an account has one provider that cannot be asked for a fresh login, and its person adds a second way from one of two browsers
- **THEN** the way is added, the other browser is signed out, the first goes on with a new proof, and a notice names the account

#### Scenario: A login that was not fresh
- **WHEN** a provider that can be asked for a fresh login answers with an `auth_time` from an hour ago, or with none
- **THEN** the session is not confirmed

#### Scenario: A way that was added through another
- **WHEN** a session opened with Google adds a passkey, a session opened with that passkey adds Discord, and Google is then removed
- **THEN** the page lists the passkey and Discord as added through Google, with the times, and removes them too when that button is pressed

#### Scenario: Removed during its own sign-in
- **WHEN** a way is removed after a sign-in with it was checked and before the session was made
- **THEN** the session is not accepted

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

#### Scenario: A way that is switched off does not count
- **WHEN** a person has Google and a password, `portal.password_login` is off, and they remove Google
- **THEN** it is refused as their only way
### Requirement: Passwords are a fallback
A person SHALL be able to join with a password, or to add or change one, only while `portal.invite_passwords` is on. It SHALL be off by default, and SHALL NOT be possible to switch on while `portal.password_login` is off. Setting or changing a password SHALL need a session that was confirmed within the last 10 minutes, as adding a way does; where a password is the only way there is, a login or a join within that time confirms. It SHALL end every session of the account and SHALL answer with a new proof for the browser that asked. The time when a password was set and last used SHALL be stored. A password chosen in the portal SHALL follow the rule for requesters. Requesters who have a password SHALL keep it, and it SHALL work while `portal.password_login` is on, which is the default. Before an administrator switches `portal.password_login` off, the page SHALL name the people who have no other way. Switching it off SHALL delete no password.

#### Scenario: Off by default
- **WHEN** a person opens a link with the default settings
- **THEN** no password can be chosen, and `join_password` and `password_set` are refused

#### Scenario: The fallback is on
- **WHEN** a person joins with a password of 12 characters while the fallback is on
- **THEN** they can log in with it, and one of 11 characters or one that holds the username is refused with the rule

#### Scenario: Off and on again
- **WHEN** `portal.password_login` is switched off and later on
- **THEN** in between nobody signs in with a password, and afterwards the same passwords work

#### Scenario: An old session sets no password
- **WHEN** a session whose login was a day ago calls `password_set` while the fallback is on
- **THEN** it is refused, the password is unchanged, and after a new login within 10 minutes it works

#### Scenario: A new password
- **WHEN** a person with two browsers changes their password in one
- **THEN** that browser goes on with a new proof, the old proof opens nothing, and the other browser is signed out

### Requirement: Signing out everywhere
A person SHALL be able to end every session of their own account, and an administrator SHALL be able to do it for any requester. It SHALL end, at once and together, every session, every remembered browser, every sign-in under way for the account and every session that is being made at that moment. It SHALL do so by moving the account's epoch and deleting the rows of its sessions in one transaction, so that a daemon that is killed at that moment does not bring them back. Every sign-in, by any way, SHALL read the epoch in the statement that finds the account, and its session SHALL be valid under that epoch only. It SHALL change no way to sign in.

#### Scenario: By an administrator
- **WHEN** an administrator signs `robin` out everywhere while `robin` has two sessions
- **THEN** the next request of each is sent to the login page, and `robin` can sign in again

#### Scenario: A sign-in that was under way
- **WHEN** an account is signed out everywhere between the check of a sign-in and the making of its session
- **THEN** the session that is made is not accepted

#### Scenario: A remembered browser
- **WHEN** an account is signed out everywhere
- **THEN** its remembered browsers are strangers until their next sign-in

#### Scenario: Killed at that moment
- **WHEN** the daemon is killed right after the answer to the button and started again
- **THEN** no session from before is accepted
### Requirement: Sign-ins cannot exhaust the daemon or a provider
The daemon SHALL limit the exchanges with each provider by itself, so that no provider spends another's, and in three groups: strangers; sign-ins that carry an invite that works; and remembered browsers with people who are signed in. Each group SHALL have at most 60 exchanges a minute with one provider, of which one invite has at most 10 and one account at most 5. At most two exchanges with one provider SHALL run at a time, one of which strangers cannot hold, and at most four of each group SHALL wait, on threads that neither the engine's pages nor the other operations use. The daemon, and not the portal, SHALL decide whether a browser is remembered, when a sign-in begins.

The portal SHALL let strangers at one address begin and finish at most 3 sign-ins a minute, and SHALL count joining, sign-ins of strangers and sign-ins of remembered browsers in three budgets, apart from each other and from the budgets that it has for passwords and sessions. A refusal by a limit SHALL be 429 with the time to wait.

#### Scenario: A flood of bad codes
- **WHEN** a hundred returns with good cookies and made-up codes arrive within a minute from one address that is not remembered
- **THEN** the provider was asked at most 3 times, and a stranger at another address signs in

#### Scenario: Joining during a flood
- **WHEN** strangers at many addresses use up the exchanges of strangers with a provider for a minute
- **THEN** a person with a link that works joins with that provider, and a remembered browser signs in with it

#### Scenario: A removed person's cookie
- **WHEN** the browser of a deleted account sends its device cookie, whose seal is good, with a hundred sign-ins
- **THEN** the first is counted as a remembered browser's by the portal, the daemon says that it is not, and the others are a stranger's

#### Scenario: A slow provider
- **WHEN** a provider answers nothing for the whole deadline and ten people sign in with it
- **THEN** searches in the portal, the engine's pages and sign-ins with another provider are answered as before

### Requirement: What a held portal added can be removed
An administrator SHALL be able to give a time and see what happened in the portal since then: every account that joined, every way that was added and through which way, every way that was removed, every password that was set or used, every session, and every open invite and new way in. One confirmed action SHALL, in one transaction, end every portal session and every remembered browser by moving the epoch of every requester, delete those accounts, ways and passwords but the ones that the administrator left out, revoke those invites, and make a new key for the check marks of links. It SHALL be refused while a portal token that was made before the given time is valid. Afterwards the page SHALL name each person who has no usable way left and SHALL offer a new way in for each. Every way that is added to an account or removed SHALL be in the audit log with the account, the kind and the time. No provider SHALL be possible to switch on in a version that lacks this page.

#### Scenario: After a break-in
- **WHEN** an administrator gives a time after which one account joined, one way was added to an older account and two invites were made, and confirms
- **THEN** that account and that way are gone, the older account keeps its older way, both links are dead, and every session of the portal has ended

#### Scenario: The old token still works
- **WHEN** an administrator gives a time and a portal token that was made before it is valid
- **THEN** nothing is removed, and the page names the token and says to replace the portal and its token first

#### Scenario: A password that an intruder set
- **WHEN** a password was set through the portal after the given time, and another person logged in with theirs
- **THEN** the page lists both, and after the action neither password opens an account

#### Scenario: Left without a way
- **WHEN** an intruder removed a person's way and added one of their own
- **THEN** the page shows the removed way and the added one, and after the action it names the person with **Send a new way in**

#### Scenario: Nothing secret in the audit log
- **WHEN** people join, sign in, fail to, add and remove ways with debug logging on
- **THEN** no line of any log holds a code, a state, a nonce, a verifier, a token, a secret, a subject, a credential identifier or an e-mail address
