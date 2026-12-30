# Design: invites and sign-in ways for the request portal

This document builds on `openspec/changes/add-request-portal/design.md`, called "the portal's design" below. What that document decides still holds unless this one names it. Read section 7, the threat model, first if you read one section only.

"The daemon" is `axisd`. "The portal" is `axis-portal`. A "way" is one means by which a person signs in to one account: a provider's identity, a passkey, or a password. A "flow" is one trip through a provider or a passkey, from the press of a button to its end.

Points marked **[V1]** to **[V22]** are believed and not confirmed. They are listed under "To verify before building".

## Context

What exists, read from the code on 2026-12-29:

- **The portal has no way out.** Its networks are internal, so its container reaches the daemon's portal listener and nothing else. It holds its token and no other secret.
- **The portal API** is a closed list of eleven operations with strict readers on both sides. A person is taken from a session proof and from nothing else.
- **Accounts.** `app_user.password_hash` is `NOT NULL` and must be an argon2id hash. A requester's change to another role needs a new password. `auth_epoch` ends every session, and every remembered browser, when it moves.
- **Automatic approval** is three switches for each person (movies, series, books), with an installation default for accounts made from then on (`requests.new_auto_*`, off).
- **Limits on requests:** 5 movies, 5 seasons and 5 books a week for a person unless changed, 3 seasons in one automatic approval, 30 a day through the portal, and a third of that for one person.
- **Mail.** `src/mail/` sends one message to one recipient, over TLS always. The message builder makes one kind of message, a book as an attachment. The settings are the Books module's (`books.smtp_*`, `books.mail_from`), and Books sends only to domains on a list.
- **OAuth.** `src/meta/axis-meta-signin.c` signs Axis itself in to Hardcover by the device grant. Its answer parser is bounded and fuzzed. It is not a sign-in of people, and nothing of it but the parser's manner is reused.
- **Outbound connections** go through `src/core/axis-http.c`, which follows no redirect of a POST and asks `src/core/axis-outbound.c` whether to bind to the VPN's interface, by kind of traffic.
- **Cryptography in the image.** In the released image 1.1.0 (Debian 13.7), `axisd` loads `libcrypto.so.3` (OpenSSL 3.5) through `libpq`. `axis-portal` loads libsodium and no OpenSSL.

## Goals and non-goals

Goals:

- A person with an invite has a working account in a minute, with no password.
- A person without an invite or an account gets nothing, and learns nothing.
- A leaked link, a hostile guest, a bad provider or a portal in the wrong hands does bounded damage, and this document says what the bound is.
- An installation that does not switch this on has no new behavior.
- A phone app can use the same accounts later.

Non-goals are in the proposal under "What stays out".

## What is reversed, and why

| # | What the portal's design decided | Its reason | Why the reason no longer holds, or what answers it |
|---|---|---|---|
| R1 | No self-registration and no invitations. "A write to accounts that the scope does not have, for the convenience of not sending a password. For a household it is not worth a slice." | The scope could write to no account. The gain was small. | The gain is larger: the people are friends and family elsewhere, and there is no password at all. The write is narrow: one operation path makes an account, only with an invite that an administrator made, only as a requester, and only after a completed sign-in. Without an invite, the scope still cannot make an account. |
| R2 | If ever wanted, an invitation "only sets a password on an account that already exists". | No account could then appear through the portal. | Kept for people who are locked out (section 1, "A new way in"). For new people it would make the administrator create each account first, which is the work the owner wants gone. The bound is the same: an account appears only if an administrator decided so, one at a time, in advance. |
| R3 | No single sign-on. | Not argued. It would add an outside party that can say who someone is. | The outside party says only "this is the same subject as last time". It cannot make an account, choose a role or raise a limit. A provider that lies can enter the accounts bound to it, which can do what a requester can. |
| R4 | No login without a password. | The password was the only proof there was. | A provider's signed statement and a passkey are both stronger than a password that a person picks. There is no guess to throttle and nothing reusable for a held portal to read. |
| R5 | "An administrator creates each requester." The username is "the administrator's own choice", so nothing a stranger types reaches an administrator's page. | It removed a channel for markup and persuasion. | An invited person may choose the username. The channel is 2 to 32 characters of `a-z`, `0-9`, `.`, `_` and `-`, with no spaces, and names that look like an administrator's are refused (section 1). The administrator can fix the name in the invite instead. |
| R6 | Decision 12: approval is required by default, so "what a stolen requester password can fetch" is nothing. | A password could be stolen. | The owner decided that an invited person's requests go straight through. What a stolen session can fetch is therefore no longer nothing. It is the person's quota (5 movies, 5 seasons and 5 books a week by default), at most 10 in one day through the portal, and at most 30 in one day for everybody together. The administrator can ask for approval again, for one invite or for all. |
| R7 | Decision 8: eleven operations. | A list can be tested as a list. | Still a list, of twenty. The new ones have the same strict readers and the same test that walks the route table. |
| R8 | The pages have no script (`default-src 'none'`, no `script-src`). | The smallest surface. | WebAuthn has no form of its own in HTML. Three pages allow one file by its full address, and nothing inline (section 4). Every other page stays without. |
| R9 | No password change through the portal, open question 3 there. | It would be the first operation that writes to an account. | R1 already needs such writes. A person can set or change a password only while the fallback is on, and only after a fresh sign-in. |

What is **not** reversed: no account import, no login by a proxy's header, no administrator or ordinary user at the portal, a portal that stores nothing and holds only its token, a portal token that alone acts as no one, and no free text in a request.

## Decisions

| # | Decision | Reason |
|---|---|---|
| 1 | The daemon runs every flow: it makes the state, talks to the provider and checks the answer. The portal passes bounded values between the browser and the daemon. | The portal has no way out and no secret, and keeps both properties. |
| 2 | An identity is the pair (issuer, subject). Axis requests no e-mail address and compares none. | Every known attack by a false or recycled e-mail address then has nothing to work on. |
| 3 | An invite's e-mail address is where the link is sent. It is not a condition on who may use the link. | Apple's relay addresses, Discord and passkeys could never meet such a condition (open question 2). |
| 4 | An account is made in the same transaction that spends the invite, and only when a sign-in has succeeded. | A visit, a scanner or an abandoned try spends nothing and leaves nothing. |
| 5 | The daemon keeps nothing about a flow that has only begun. The flow is sealed by the daemon and carried in a cookie. | A stranger who starts flows without end fills no table. |
| 6 | An ID token's signature is checked although it came straight from the provider over TLS. | It is a second barrier, and the same code serves an app that gets its token from the phone. |
| 7 | Passkeys ask for no attestation and are read without CBOR. | The largest parser that this change could bring is then not there. |
| 8 | Whoever invites is an administrator. The new account is always a requester. | A leaked link can then never be worth more than a requester's account. |
| 9 | "Sign out everywhere" moves the account's epoch. | Sessions, remembered browsers and flows under way all end by one number. |

## 1. Invites

### What an invite carries

| Member | Default | Notes |
|---|---|---|
| A note for administrators | Empty | At most 200 characters. The person who is invited never sees it. |
| Username | Empty: the person chooses | If given, the page shows it and the person cannot change it. |
| Uses | 1 | At most 10. An invite for more than one use has no username and no e-mail address, and lasts at most 7 days. |
| Ends after | 7 days (`portal.invite_days`) | 1 hour to 30 days. |
| Requests need approval | `portal.invite_requests_wait` (off) | Sets the new account's three switches of automatic approval. |
| The account needs approval | `portal.invite_accounts_wait` (off) | See "Approval of accounts". |
| Limits | The installation's | Movies, seasons and books in each window, as on the People page. |
| E-mail address | None | Where to mail the link (section 6). |
| For an existing account | No | "A new way in", below. |

There is no role to choose. The page says "Makes a Requester account".

At most 50 invites can be open at once. An invite holds a copy of the settings when it is made. When it is used, the stricter of the copy and the installation's setting counts, so that switching approval on also covers the links that are already out.

### The secret

- The link is `https://requests.example.org/join/<secret>`. The secret is 32 random bytes in base64url, 43 characters. The host is always `portal.public_url` and never a request's `Host`.
- The database holds the SHA-256 of the secret, under a unique index, and never the secret. A random value of 256 bits needs no slow hash. The lookup is by the hash, so no comparison leaks how much of a guess was right.
- The link is shown once, on the page that follows **Make the invite**. If it is lost, **Make a new link** replaces the secret, and the old link stops working.
- An invite is named in pages, logs and addresses by another random identifier, which opens nothing.

**The secret is in the path, and therefore in places we do not control:** the reverse proxy's log, the browser's history and the chat it was sent in. The alternative is to put it after a `#`, which no server sees. That needs a script to read it, and the page to join must work without one. What answers the exposure:

- The portal answers `GET /join/<secret>` with a redirect to `/join` and moves the secret into a cookie (`HttpOnly`, `Secure`, `SameSite=Lax`, 30 minutes). The address with the secret is therefore on screen for an instant and is the referrer of nothing. (`Strict` does not work: the visit starts from a mail or a chat, and the redirect after it would not carry the cookie **[V1]**.)
- The portal's own `access.log` writes `/join/[hidden]`, by the function that hides a media link today.
- The guide shows how to leave the path out of Traefik's log.
- A used or ended link is worth nothing, which is the state of nearly every link in a log.

### Opening a link changes nothing

`GET` and `HEAD` of a link ask the daemon only whether the invite can be used. Nothing is counted against it, reserved or marked as seen. Mail scanners, chat previews and a browser's prefetch can therefore open a link any number of times.

The page has the title "You are invited" and the portal's name. It does not say who invited whom, or the invite's e-mail address. It carries `X-Robots-Tag: noindex`, and has no preview tags.

An account needs a `POST` with the form's token, and then a completed sign-in at a provider, or a passkey made with a person's gesture. A scanner that presses buttons gets as far as a provider's login page. With the password fallback on, a program written for the purpose could complete the form. That program is then "someone with a leaked invite" (section 7), not a scanner.

### Using an invite

1. The person opens the link and sees the page: what this is, the name field (or the fixed name), what others can see (below), and one button for each way that is on.
2. They press a button. The flow runs (sections 3 and 4).
3. The daemon has a proven identity. In one transaction it takes a place of the invite (`uses < uses_max`, not revoked, not ended), makes the account, binds the identity, and records the use. If any part fails, nothing is kept.
4. The browser gets a session proof made at that moment, and the portal's first page.

Special cases:

- **The identity has an account already.** The person is signed in to it, and the invite is not used.
- **The name is taken or not allowed.** The person has proven an identity, so the daemon answers with a sealed ticket, good for 10 minutes and five tries, and the page asks for another name.
- **The browser is signed in to the portal already.** The page says as whom, and offers **Sign out and use the invite**. An invite is never applied to the account of a session.
- **Two people press at once on an invite for one.** The condition in step 3 lets one through. The other gets the page for an invite that cannot be used.

**One answer for an invite that cannot be used.** Unknown, malformed, used, ended and revoked get the same status (404) and the same page: "This invitation can't be used. It may have been used already, have ended, or been withdrawn. If you have joined already, sign in. Otherwise, ask the person who invited you for a new one."

**Names.** 2 to 32 characters, in the form that usernames have today. The daemon refuses with one sentence, "Choose another name", a name that is taken, a name on a short fixed list (`admin`, `administrator`, `axis`, `owner`, `root`, `support`, `system`), and a name that equals an administrator's or an ordinary user's once `.`, `_` and `-` are taken out. One sentence for all three means that a guest cannot tell an administrator's username from a reserved word. A guest can learn that some name is taken, after proving an identity and with a valid invite, five tries at a time. A person who joins with a password proves no identity, so there the tries count against the invite: five in an hour. That is accepted.

**What the person is told before they join:** that the administrator sees their name, what they ask for, and when and from which address they sign in. While `requests.show_who_asked` is on, also that other people here see who asked for a title.

### Approval of accounts

Off by default. When it is asked for, the account is made with the state `waiting`. The person can sign in, sees "Your account waits for the administrator", and can sign out. The daemon answers every operation but `whoami`, `logout`, `logout_all` and `ways` with one refusal. A notice links to the account, where **Approve** and **Turn down** are. Turning down deletes the account and its identity, and does not give the place back.

### A new way in

A person who has lost their only way in cannot prove who they are to Axis. The administrator, who knows them, can. On the account's row, **Send a new way in** makes an invite that is bound to the account:

- One use, 24 hours, no other choice. Making one revokes an earlier one for the same account.
- Using it adds the new way to that account and signs the person in. It also moves the epoch, so every older session ends.
- The confirmation page asks whether the old ways stay or go, and says what each means. **Send and remove the old ways** is a button of its own, for a stolen phone or a taken-over provider account. The old ways go when the link is used, not before.
- It works for a disabled account only after an administrator has enabled it.

There is no recovery by e-mail and no "forgot" form. A page that offered one would be a way in for whoever controls a mailbox, and would have to avoid saying who has an account.

### The administrator's pages

**System**, **Access and network**, **Request portal**, with a new page **Invites** (`/admin/portal/invites`):

- **Make an invite:** the form of the table above, with approval, limits and name under "More". It warns when a kind has no default folder or profile, because requests of that kind wait whatever the invite says.
- **The list:** note, made by and when, ends, used "1 of 1", who joined by it with links to the accounts, whether it was mailed, and its state. The row's actions follow the action-rows rule: **Make a new link**, **Mail it again**, and **Revoke** last and apart.
- **Revoke** goes to a confirmation page that says that the link stops working at once and that accounts made with it stay. When there are such accounts, the page names them.
- The **Users** page shows for each requester how they joined, their ways (kind, added, last used), **Sign out everywhere**, **Send a new way in**, **Remove this way**, **Disable** and **Delete**.
- **Delete** names every open invite that the person could join by again, and offers **Delete and revoke those invites**. It offers **Delete and forget the name**, which also replaces the name on old requests with "someone who left".

## 2. Accounts and identities

**One account, many ways.** An account has any number of provider identities (at most 10), passkeys (at most 10), and at most one password.

**The bond is (issuer, subject).** The issuer is the exact text of the `iss` that the provider's token carries. The subject is the exact `sub`, 1 to 255 printable ASCII characters, compared byte by byte. The pair is unique over all accounts. An identity of another account is never moved: "This sign-in belongs to another account here."

**What Axis asks a provider for:** the scope `openid`, and `identify` at Discord. It does not ask for `email` or `profile`. If a token carries such claims all the same, they are not read, logged or stored. This settles most of the known attacks at once:

| Attack or trap | Why it does not work here |
|---|---|
| A provider that does not verify addresses, or lets a tenant set the `email` claim to anything (Microsoft's multi-tenant trap) | No address is read. |
| The same address at two providers | They are two identities. They meet in one account only if the person adds the second while signed in with the first. |
| An address that was given up and registered by someone else | The subject is another one. |
| Apple's private relay addresses, which match nothing | Nothing is matched. |
| Automatic linking ("we found an account with your address") | There is none. |

The price: Axis cannot show which Google account is bound, only "Google, added on 12 January, last used today". A person with two Google accounts can pick the wrong one, and gets the answer for an unknown identity.

**Adding a way** needs a signed-in session that was *confirmed* in the last 10 minutes. A sign-in counts as a confirmation. An older session first runs a flow with a way the account has already. The flow to add is sealed with the account, its epoch and the session, and only that session can finish it. So a link that an attacker plants cannot bind the attacker's identity to someone else's account.

A confirmation by a provider proves that this browser is still signed in there, which can pass without a question to the person. A confirmation by a passkey proves the person. The page does not claim more.

**Removing a way** needs a confirmed session, and is refused for the last way of the account: "This is your only way to sign in. Add another one first." Two removals at once are held apart by a lock on the account's row. Removing a way ends the sessions that were opened by it.

**An administrator can** disable, enable, delete, sign out everywhere, remove one way, and send a new way in. An administrator may remove the last way. The confirmation page then says that the person cannot sign in until they use a new link. An administrator cannot add a way to an account, and cannot see a provider's subject; the page shows that a way exists.

**Another role.** Giving a requester another role needs a new password today, which also covers an account that has none. The change deletes the account's identities and passkeys, because Axis's own interface does not accept them.

**Data model.**

| Table or column | Holds |
|---|---|
| `portal_invite` | public id, kind (`join`, `way_in`), secret hash, account (for `way_in`), note, username, uses, uses_max, the approval flags, three limits, e-mail address and mail state, made by and when, ends, revoked by and when |
| `portal_invite_use` | invite, account, username, when, the kind of way |
| `account_identity` | account, provider key, issuer, subject, added, last used; unique (issuer, subject) |
| `account_passkey` | account, credential id (unique), public key, algorithm, counter, backed-up flag, the person's label, added, last used |
| `app_user.password_hash` | may be NULL, for a requester only (a check constraint) |
| `app_user.approval` | `approved` or `waiting`; existing rows are `approved` |
| `app_user.passkey_handle` | 32 random bytes, for WebAuthn's user handle; never the account's number |
| `web_session.way` | the way that the session was opened by |

A NULL password hash makes the password login compute its dummy hash, as for an unknown name.

## 3. Flows with a provider

Every provider uses the authorization code grant with PKCE (S256), as a confidential client. There is no implicit grant, no hybrid grant, and no refresh token.

### The steps

1. **Start.** The person presses **Continue with Google**. The form is posted to the portal, with the form's token. The portal calls `flow_start`. The daemon makes a random `state`, `nonce` and PKCE verifier, and answers with the provider's address to open and a *sealed flow*.
2. **Leave.** The portal sets the sealed flow as a cookie and answers with a page that goes on to the provider. (Not with a redirect: Chromium holds a redirect after a form post to the page's `form-action`, which stays `'self'` **[V2]**. The page has the link "Continue to Google" and a `Refresh` header.)
3. **Return.** The provider sends the browser to `/login/return/<provider>` with `code` and `state`. The portal checks their form, takes the cookie, deletes it in the answer, and calls `flow_finish`.
4. **Exchange.** The daemon opens the seal, compares `state` in constant time, checks that this flow was not used before, and posts the code, the verifier and its client secret to the token endpoint. It checks the ID token, and acts: sign in, join, add or confirm.
5. **Arrive.** The portal sets the session cookie and redirects to `/`, so that the code does not stay in the address.

### The sealed flow

The sealed flow is an authenticated encryption (XChaCha20-Poly1305 of libsodium) under a key that the daemon makes at start and keeps in memory. It holds: a version, a random flow id, the time, the purpose, the provider and a stamp of its settings, `state`, `nonce`, the verifier, and for a join the invite's id with the hash of its secret and the name, or for adding and confirming the account, its epoch and the session's hash. It is good for 10 minutes. The portal cannot read or change it.

- **The browser is bound by the cookie alone.** `__Host-axis_portal_flow` is `HttpOnly`, `Secure` and `SameSite=Lax`. Whoever finishes a flow must hold the sealed flow whose `state` came back. This stops login CSRF: an attacker who sends a victim the address of their own finished flow fails, because the victim's browser has no such flow.
- **Used once.** The daemon keeps the ids of finished flows until they would have ended. Only a flow with a good seal gets in, and finishes are limited (section 8), so the table is bounded at 4,096. A full table refuses, and does not forget.
- **A restart** of the daemon ends the flows under way. The person presses the button again.
- **One flow for each browser.** A second one replaces the first.

### Return addresses

Each provider has a return address of its own, `<portal.public_url>/login/return/<provider>`, and the pages show it with a copy button. The address in `flow_start` and in the exchange is built from the setting, never from a request. Separate addresses also stop a mix-up, where one provider's code is sent to another: the sealed flow names the provider, and the path must agree. If the answer carries `iss`, it must agree too (RFC 9207 **[V3]**).

An `error` from the provider is mapped to two sentences of the portal's own: "You cancelled the sign-in" and "The sign-in did not work". The provider's text is never shown.

### Checking an ID token

The daemon refuses the token unless all of this holds:

1. It is at most 16 KiB, of three base64url parts, and the first two are JSON objects in the bounds of Axis's reader, with no member twice.
2. The header's `alg` is one that the provider's settings allow: RS256 for the named ones, RS256 or ES256 for the generic one. `none` and every HMAC are not in the code at all. A `crit` member is refused. `jku`, `jwk`, `x5u` and `x5c` are never read.
3. The signature verifies with a key from that provider's key set, chosen by `kid`, whose type fits `alg`. A token without `kid` is accepted only if the set has one fitting key.
4. `iss` is exactly the provider's issuer.
5. `aud` is the client id, or a list that holds it. With more than one audience, `azp` must be the client id. If `azp` is there, it must be the client id.
6. `exp` is in the future, and `iat` is not more than 10 minutes old, each with 2 minutes of slack for clocks. `nbf`, if there, has passed.
7. `nonce` is the flow's.
8. `sub` has its form.

The log names the rule that failed, and nothing of the token. A clock that is wrong shows up here first, so a failure of rule 6 says "the clock of this server and the provider's differ by N seconds".

### Keys and endpoints

- **The named providers** have their issuer and endpoints as constants in the code, checked against the provider's discovery document while building **[V4]**.
- **The generic provider** is set by its issuer. The daemon reads `<issuer>/.well-known/openid-configuration` when an administrator saves the page, requires that the document's `issuer` is exactly what was typed, and shows the hosts of the authorization, token and key endpoints for a yes. It reads the document again once a day. If an endpoint moves to another *host*, sign-in with that provider stops and a notice asks the administrator to look. A provider that is taken over can thus not quietly send Axis's client secret elsewhere.
- **Key sets** are fetched at most 64 KiB large, with at most 32 keys: RSA of 2,048 to 4,096 bits and EC on P-256. Others are passed over. A set is kept for the time its `Cache-Control` says, held between 5 minutes and 24 hours. An unknown `kid` causes one new fetch, at most once in 5 minutes, so a made-up `kid` cannot make Axis hammer a provider. If a fetch fails, the old set serves until it is 24 hours old, and then nobody signs in with that provider.
- **Every connection** goes through `src/core/axis-http.c`, as a new kind of traffic, "sign-in": https only, the certificate always checked, no redirect followed, 64 KiB at most, 10 seconds in all. It is bound as a details provider's is: to the VPN's interface when that is configured and the address is public. While the interface is down, no provider sign-in works, and passkeys do. The HTTP client gains one fixed form post for the token endpoint, as Navidrome's was added; there is no general way to post.
- **Local addresses.** The named providers must be at a public address. The generic one may be on the local network, because Authentik or Keycloak at home is a normal case. An administrator typed and confirmed it.

### Each provider

The issuers and endpoints are not written out here, because this document must not be the source that somebody copies them from. The slice that builds a provider reads them from its discovery document **[V4]** and writes them down as constants.

| Provider | Issuer | What is special |
|---|---|---|
| Google | One fixed text | The documentation has long said that `iss` may lack `https://` in front. Axis accepts only the full form **[V5]**. While the project's consent screen is in "testing", only listed test users get in **[V6]**. |
| Microsoft | One text for each tenant, with the tenant's id in it | See below. |
| Apple | One fixed text | See below. Needs a paid developer account. |
| Discord | None: Axis stores a constant of its own | See below. |
| Generic | As typed | Client authentication is `client_secret_basic`, or `client_secret_post` if the document offers only that. |

**Microsoft.** The addresses `common` and `organizations` accept every tenant in the world, and the issuer then differs by tenant. A check that only compares a pattern, or skips the issuer, is the classic mistake. Axis does not offer them. The administrator picks **Personal accounts** (the tenant `9188040d-6c67-4c5b-b112-36a304b66dad` **[V7]**) or gives one organization's tenant id. The issuer is then one fixed text. Microsoft's `sub` is different for each client id **[V8]**, so a new client registration orphans every Microsoft identity. The page says so, with the number of people.

**Apple.**

- *The client secret is a JWT* that the client signs: ES256, with the `.p8` key, the key id, the team id and the Services ID, for at most six months **[V9]**. Axis signs a new one for each exchange, good for 5 minutes. Only the key is stored, so nothing expires unnoticed.
- *`form_post`.* Apple insists on answering by a cross-site POST when a name or an e-mail address is requested, and a cross-site POST carries no `Lax` cookie. Axis requests neither, so it can ask for `response_mode=query` **[V10]**, and Apple is like the others. If V10 turns out wrong, the portal gets one more path that takes that POST. It checks the form of `code` and `state`, ignores everything else, asks the daemon nothing, and redirects to the ordinary return address. The browser then makes a top-level GET, which carries the cookie **[V1]**. No cookie is ever set `SameSite=None`.
- *The subject* belongs to the developer team, so an app of the same team sees the same one **[V11]**.
- Apple's return addresses need a real domain with https.

**Discord** speaks OAuth 2 and, as far as this design relies on it, gives no ID token **[V12]**. The daemon exchanges the code, asks once with the access token who the user is, takes the numeric identifier, revokes the access token and forgets it. The identity is stored under a constant that stands for Discord. There is no signature and no nonce. What stands in for them is that the daemon itself fetched the answer over TLS, with a code that is bound to its client secret and to this flow's `state`. PKCE is sent, and does harm to nobody if Discord ignores it **[V12]**.

### Provider settings

One page, **Request portal**, **Sign-in ways**, with a card for each provider: on or off, the client id, the secret, the return address to copy, a link to the page where the provider gives out the client (Google Cloud console, Apple's developer account, Discord's developer portal, Microsoft Entra), the few steps there, and **Try it**, which runs a flow to its end and reports without binding or signing in anybody.

- Secrets (client secrets, Apple's key) are secret settings: never shown again, never logged. Each can come from a file instead (`AXIS_SIGNIN_GOOGLE_SECRET_FILE` and so on). In the database they are not encrypted, as every other key of Axis is not. The threat model of the portal's design already counts the database as an asset for that reason.
- **Switching a provider off** works at once. The confirmation page names the people who would have no way left, and offers a new way in for each. The same page has **Switch off and end the sessions opened with it**, for a provider that was broken into.

## 4. Passkeys

**The relying-party id** is the host of `portal.public_url`, exactly. It is not the parent domain: another site under `example.org` could then ask for these passkeys.

**When the portal's host name changes, every passkey is lost.** There is no migration. Return addresses at the providers must change too, but identities survive. The page that changes `portal.public_url` says how many passkeys there are and which people have nothing else, before it saves (open question 1).

**Registration** (`navigator.credentials.create()`): a challenge of 32 random bytes in the sealed flow; attestation `none`; a discoverable credential required; user verification required; ES256 and RS256 (Windows Hello may offer only the second **[V13]**); the account's existing credentials excluded; the user handle random, and the name the username. An attestation statement is ignored: Axis has no list of trusted devices, and a statement would tell it the device's model.

**Signing in** (`navigator.credentials.get()`): no list of allowed credentials, so the answer to "who are you" comes from the device, and the page says nothing about who has an account. The daemon checks:

1. The client data is JSON with the right `type`, the challenge of this flow, the origin exactly `portal.public_url`, and no cross-origin flag.
2. The authenticator data starts with the SHA-256 of the relying-party id, and has the flags for user present and user verified.
3. The credential id is known, and the user handle is its account's.
4. The signature verifies with the stored key.
5. The flow was not used before.

**The counter** is stored. Synced passkeys always send 0. If a counter goes backwards, the sign-in succeeds, the log and a notice say that a key may have been copied, and the administrator decides. Refusing would lock out a person for a fault of their device, to guard an account that can ask for five movies a week.

**No CBOR.** The attestation object is CBOR, and a general CBOR reader for outside input is what WebAuthn usually brings. Browsers offer the parts without it: `getAuthenticatorData()` **[V14]**. That is a fixed layout: 32 bytes, flags, counter, 16 bytes, a length, the credential id, and then the key, which is CBOR but, for these two algorithms, always the same bytes around the key's own numbers **[V15]**. The daemon compares those bytes with two templates and copies the numbers out. Anything else is refused. That is a fixed-offset reader of about 150 lines, and it gets a fuzz target.

**The script.** `/static/passkey.js`, compiled into `axis-portal` and served by it, at most 4 KiB as written, not minified. It does this and nothing else: reads the options from hidden fields, calls `create()` or `get()`, writes the result as base64url into hidden fields, and submits the form. It makes no request, so `connect-src` stays closed. It writes no markup.

The content security policy of the three pages with it (`/login`, `/join`, `/account`) is the portal's own plus:

```
script-src https://requests.example.org/static/passkey.js; require-trusted-types-for 'script'; trusted-types 'none'
```

The full address is allowed, not `'self'`, and there is no `'unsafe-inline'` and no nonce. Every other page keeps the policy without a script. Without script the passkey button is not shown, and the other ways work.

**Several passkeys** for each account, each with a label the person types (at most 40 characters, shown only to that person and to administrators, as text). After joining with a passkey, the page suggests adding a second way.

## 5. Passwords, sessions and forms

### Passwords as a fallback

What exists stays: argon2id in the daemon with one hashing place for the portal, a queue of 8, five free failures for a name and then a doubling delay, 30 failures an hour in all, and the portal's own budgets.

Two settings:

- `portal.invite_passwords`, **off**: whether a person who joins may choose a password instead of the other ways, and whether a signed-in person may add or change one. It follows the requester's rule: at least 12 characters, not containing the username, typed twice.
- `portal.password_login`, **on**: whether the portal takes passwords at all. It is on because requesters of today have them. When it is off, the login page has no password form, and `login` answers its uniform refusal without computing a hash. Guessing and flooding are then gone, not only slowed.

The first cannot be on while the second is off.

What the fallback adds to the risk: a password can be guessed, reused and phished; a held portal reads it; and a program can complete a join with a leaked link without any provider. The settings page says so in one sentence.

### Sessions

- A sign-in by any way makes the same session proof as today: a random value, stored as a hash, of the kind `portal`, under the account's epoch, for 30 days idle and 90 in all. The portal seals it in the same cookie.
- **Fixation.** A proof is always made at the moment of success. No value that a browser held before becomes a session. A session that the browser carried before is ended. This holds at sign-in, at a join, at a new way in and at a confirmation, which only marks the session as confirmed in the daemon's memory.
- **Remembered browsers.** The device cookie is `Strict`, so it is not sent on the return from a provider. The portal therefore looks at it when the flow starts, and marks the flow's cookie, under its own seal, as a remembered browser's. The device cookie gets a second seal over the device value alone, because a provider sign-in has no username to bind. An older cookie simply counts as a stranger's until the next sign-in.
- **CSRF.** Every new POST carries a token: the session's for a signed-in person, the pre-login form's for `/login` and `/join`. `Sec-Fetch-Site` and `Origin` are checked as today. The return from a provider is a cross-site GET by nature. Its protection is the sealed flow and its `state`.
- **Signing out** ends the session, as today. It does not sign the person out at Google, and the page says so.
- **Sign out everywhere** (the person's own button and the administrator's) moves the account's epoch in one transaction. Sessions, remembered browsers, open flows and a session that is being made at that moment all end.

## 6. Invites by e-mail

**The mail server's settings move** from Books to a page of their own, **System**, **Mail server** (`mail.*`), by a migration that copies the stored values. The variables for the password keep their names. Books and the portal then each have only their own switch. The alternative, to read `books.smtp_*` from the portal, would make invites depend on a module for books, and hide the settings when it is off. The guide shows the Gmail app password, which works with these settings today.

**The message** is plain text in UTF-8, one recipient, no attachment, no HTML, no picture, no tracking address:

```
Subject: Your invitation

You are invited to Harbour House, where you can ask for movies and series.

Open this link to join. It works once, until 14 February 2031:

https://requests.example.org/join/...

If you did not expect this, you can ignore it. Nothing happens unless you
open the link and sign in.
```

"Harbour House" is `portal.name`, a setting of at most 40 characters. No text of the administrator's is in the mail but that name, so an administrator's session cannot be used to send a stranger a message of one's own. The name goes in the body only, never in a header.

**The secret is not in the queue.** The job holds the invite's number. When the mail server has accepted the recipient, the job makes a new secret, stores its hash and then sends the message. No table and no log holds a link. The end of the message is written at most once, by the rule that Send to Kindle has. If it is not known whether the mail went out, the page says so, and **Mail it again** makes a new link.

**Failure and bounces.** Axis receives no mail. The page says "The mail server took it", never "delivered". A bounce goes to the mailbox that Axis sends from, and the page says that. A refusal by the server is shown with the invite, and raises a notice.

**Limits.** Only an administrator can send. One address for each invite, by the address rule of `src/mail/`. 20 invite mails in 24 hours for the installation, and 3 to one address in 7 days, counted from rows. There is no "mail everybody" and no import of addresses.

**What the mail's path adds.** Every server on the way can read the link. It is one use, for one requester's account. The page recommends an account approval for an address that the administrator does not know well.

## 7. Threat model

The assets and trust boundaries of the portal's design hold. New assets: open invites, the bond between identities and accounts, the providers' client secrets, Apple's signing key, and the fact that a given person uses this portal.

### A stranger on the internet

| They try | What happens |
|---|---|
| To make an account without an invite | No operation does it. A completed provider sign-in with an unknown identity gets "This sign-in is not known here. If you were invited, open your invitation link", with the status of every failed sign-in. Nothing is stored. |
| To guess an invite | 256 random bits. A value of the wrong form is refused by the portal alone. A wrong one of the right form costs one lookup and counts against the address. |
| To find out who has an account | An unknown identity and a disabled account get the same answer. The passkey page names nobody. No form takes an e-mail address. The password form is uniform, as today, or absent. |
| To fill the daemon's memory with flows | A flow that has begun is stored nowhere. |
| To make Axis attack a provider with bad codes | 30 exchanges a minute in all for browsers that are not remembered. One unknown `kid` in 5 minutes causes a fetch. |
| To keep others from signing in | Partly possible, and it is today: enough addresses can spend the budget of browsers that never signed in. Remembered browsers have a budget of their own, and people who are signed in are not affected. |
| To log a victim in to the attacker's account (login CSRF) | The victim's browser does not hold the attacker's sealed flow. |
| To use the return address as an open redirect | It leads to `/` only. A `next` is a path of the portal, inside the sealed flow. |
| To replay a code or an address from a log | The flow's id is spent, and the cookie is another browser's. |

### Someone with a leaked invite

| They try | What happens |
|---|---|
| To join before the invited person does | **This works.** The link is the credential. They get one requester's account. The invited person then finds the link used and says so. The administrator had a notice that someone joined, with the name and the kind of way, and can delete the account. |
| To join with a bot | Needs a real account at a provider, or an authenticator. With the password fallback on, a program suffices. |
| To get more than a requester's account | The invite has no role. |
| To use a link after the invited person | It is spent. |
| To use a leaked "new way in" | **This works too**, within 24 hours and once, and gives them that person's account. The person's own sessions end at that moment and a notice is raised, so it does not pass unseen. |
| To use a link for ten | They get the places that are left. Such a link belongs in a private group for a day, and the form says so. |

What bounds the damage: 5 movies, 5 seasons and 5 books a week, 10 of anything in one day, and an administrator who is told. An administrator who sends links over a channel they do not trust asks for account approval on the invite.

### An invited person who turns hostile

| They try | What happens |
|---|---|
| To fill the disk or spend the indexers' allowances | Their quota, 3 seasons in one automatic approval, a third of the portal's day. Several together: 30 a day. |
| To keep access after being removed | Disabling and deleting move or end everything at once. Their identity has no account. Deletion names the open invites they could use again. |
| To invite others | No operation. They can hand on an unused place of a link for several people, which is why one use is the default. |
| To share the account | They can add a friend's Google account as a way to their own. It stays one account with one quota. The administrator sees the number of ways. |
| To take over someone else's account | Every operation acts on the account of the proof. An identity that is bound elsewhere cannot be bound again. |
| To persuade the administrator by a name (`axis-support`) | The alphabet and the list of names bound it. Pages show accounts that joined by invite as such. |
| To read what others ask for | As today: who asked is shown while `requests.show_who_asked` is on (open question 4). |

### A malicious or compromised provider

| It tries | What happens |
|---|---|
| To sign in as one of its people | **This works**, for accounts bound to that provider and no others. That is what trusting a provider means. The administrator can switch it off and end its sessions. |
| To sign in as a person of another provider | The issuer is part of the identity, and is compared with the provider the flow was begun for. |
| To make an account, or an administrator | It takes an invite. No claim is read for a role. |
| To claim someone's e-mail address | Not read. |
| To attack the token reader or the key reader | Bounded, strict and fuzzed. The algorithms are fixed by Axis, not by the token. |
| To send Axis to an inside address (SSRF) | Endpoints of the named ones are constants. The generic one's hosts are confirmed by an administrator, and a new host stops it. No redirect is followed. |
| To learn about people | It learns that a person signs in to this portal, when, and the portal's address. This cannot be avoided, and the join page says it. Passkeys tell nobody. |

### A person in the middle of the mail

They can read the link and use it first: "someone with a leaked invite". They cannot change what an invite gives. They can replace the mail by one of their own that leads to a false portal. A false portal can collect passwords but no passkeys, which are bound to the true host, and cannot finish a sign-in at a provider, whose return address is the true portal. This is one more reason for no passwords.

### Someone who holds the portal

This attacker is the reason for the shape of the portal's design. In addition to that document's list, they **can**:

- Read every invite link that is opened while they hold the portal, and use its places themselves. They can make accounts in this way, at most as many as there are such places.
- Bind a way of their own to the account of anyone who signs in meanwhile. **Such a way outlasts the portal's repair**: a new token and new sessions do not remove it.
- For people whose requests are approved automatically, cause downloads up to those people's quotas, at most 10 a day for one person and 30 a day in all. Before this change that was nothing by default.
- Send people to false pages that imitate a provider's login, at the portal's own address.

They **cannot**:

- Make an invite, list the invites, or approve anything.
- Make an account without an invite that they saw.
- Get at a provider's secret or Apple's key. None is in the portal.
- Use a provider's code themselves. It is bound to the daemon's secret and to a verifier that the portal never sees in the clear.
- Read or change a sealed flow, or finish one for a browser that does not take part.
- Act as a person who does not use the portal in that time.
- Reach a provider, or anything else. The portal's networks stay internal.

**The answer to a way that outlasts the repair** is a card on the page "Request portal", **After a break-in**. The administrator gives the time since when the portal may have been in the wrong hands. The next page lists every account, way and session made since then and every open invite. **Remove all of these** ends all portal sessions, removes those ways and accounts, and revokes the invites. Every added way also raises a notice.

### What an administrator's stolen session can do

It can already do everything. New is that it could mail strangers. The text is fixed, and 20 mails a day is the limit.

## 8. Abuse, limits, logs and privacy

**Limits.** The portal's three budgets toward the daemon stay as they are, so that their sum stays under the token's 600 calls a minute. The new calls that need no session spend the budget of logins, and those of a flow marked as a remembered browser's spend that budget.

| What | The portal | The daemon |
|---|---|---|
| Calls without a session, from one address | 10 a minute, as today | Only as a hint |
| Links of the right form that are wrong, from one address | 20 free, then a doubling delay | 60 an hour in all, then one a minute |
| Exchanges with providers | - | 30 a minute, and 30 more for remembered browsers; 2 at a time and 8 waiting, on threads of their own |
| Tries for a name | - | 5 for each ticket; with a password, 5 an hour for each invite |
| Adding and removing ways | 10 a minute for a session | 20 a day for an account |
| Open invites, invite mails | - | 50; 20 in 24 hours |

The daemon's exchanges have their own threads, so that a slow provider holds neither the API's four threads nor the engine's pages.

**Logs.** The daemon's audit log has a line for: an invite made, mailed, revoked, used; a sign-in with the account, the kind of way and the reported address; a refused sign-in with the provider and the rule, and no identity; a way added or removed; a settings change by its name. No log at any level holds an invite's secret, a code, a state, a nonce, a verifier, a token, a client secret, a subject, a credential id or an e-mail address. The query of a return address is not logged, as no query is.

**What Axis keeps of an invited person:**

| Kept | Until |
|---|---|
| Username, how and when they joined | The account is deleted |
| Issuer and subject of each identity, passkey public keys and labels | The way is removed, or the account is deleted |
| Sessions with address and browser, as today | The session ends |
| The e-mail address an invite was sent to | 30 days after the invite was used, ended or was revoked |
| The invite itself, with its note | 90 days after that |
| Requests with the username | As today; **Delete and forget the name** replaces it |

Axis keeps no real name, e-mail address, picture or token from a provider.

## 9. Libraries

What is needed: RSA (PKCS #1 v1.5 with SHA-256) and ECDSA P-256 verification, one ECDSA P-256 signature for Apple, a reader for a JWS, a reader for a key set, and the passkey reader of section 4. libsodium has neither RSA nor P-256.

| Choice | For | Against |
|---|---|---|
| **`libcrypto` for the arithmetic, our own readers (recommended)** | `axisd` loads it already, through `libpq`. It is maintained by Debian with security updates. Our readers handle one form each, on top of Axis's bounded JSON reader. | We write security code: about 250 lines for a JWS and its checks, 200 for a key set, 150 for a passkey, and 150 around `libcrypto`. (Estimates.) |
| A JWT library (libjwt, cjose or jose) | Less code of ours. | A second JSON library comes with it. It supports many algorithms and options that Axis must then switch off, which is where JWT mistakes come from. The checks of `iss`, `aud`, `nonce` and `kid` stay ours. |
| libfido2 with libcbor, for passkeys | A known verifier. | A library for talking to USB keys, and a full CBOR reader, to read two fixed layouts. |
| GnuTLS, which GLib's TLS uses in Debian | Also in the image. | Not better for this, and one more direct dependency all the same. |

I believe that Debian 13 has libjwt, cjose, jose, libfido2 and libcbor as packages **[V16]**. The recommendation does not depend on it.

The license of OpenSSL 3 (Apache 2.0) is compatible with AGPL-3.0-or-later **[V17]**. `axis-portal` and `axis-worker` do not link it, and their link checks say so. The readers are in `src/signin/` and use GLib only, so that each has a fuzz target: the JWS and claims, the key set, the discovery document, the token endpoint's answer, Discord's user answer, the client data, the authenticator data, the opened flow, and the portal's return query and join form.

## 10. The portal API

Nine operations join the eleven. An older portal must not meet members it does not know, because its reader refuses them. A portal therefore says that it knows this change with the member `sign_in: true` in `hello`, as it does for books, and only then gets the ways, the public address and the portal's name.

| Operation | Takes | Answers |
|---|---|---|
| `invite_look` | `invite` | Whether it can be used, its kind, the fixed username, the ways offered |
| `flow_start` | `way`, `purpose` (`sign_in`, `join`, `add`, `confirm`), and by purpose `invite`, `username`, `proof`; `next` | The sealed `flow`, and the address to open or the passkey options |
| `flow_finish` | `flow`, and `state` with `code` or `error`, or the passkey's members; `proof` for `add` and `confirm`; `client_address`, `user_agent` | `proof`, `name`, `expires_in`, `device`; or a name ticket; or done; or one refusal |
| `join_name` | `ticket`, `username`, `client_address`, `user_agent` | As a finished join |
| `join_password` | `invite`, `username`, `password`, `client_address`, `user_agent` | As a finished join |
| `ways` | `proof` | The account's ways: an identifier, kind, label, added, last used |
| `way_remove` | `proof`, `way` | Nothing |
| `password_set` | `proof`, `password` | Nothing |
| `logout_all` | `proof` | Nothing |

No operation names an account. `flow_start` with the purpose `join` for a "new way in" gives no hint of the account beyond the username. The largest body, 16 KiB, is enough for every one **[V18]**.

The portal gets the pages `/join`, `/join/<secret>`, `/login/return/<provider>`, `/account` (the ways, a label, **Sign out everywhere**) and `/static/passkey.js`. `/account` follows the action-rows rule: one filled button in a card, and the destructive one last and apart.

## 11. The phone app, later

The app is out of scope. This is how it signs in, and what in this change keeps that possible.

1. The app opens the portal's own login page in the system's browser session (`ASWebAuthenticationSession` on iOS, Custom Tabs on Android), with a PKCE challenge of the app's, as RFC 8252 describes.
2. The person signs in there by any way, passkeys included, because the page is the portal's own. The app needs no code for any provider. Google refuses embedded web views, and this is not one **[V19]**.
3. The portal sends the browser back to the app with a one-time code. The app trades the code and its verifier for a session proof.
4. The app calls a small JSON interface on the portal's host with the proof in the `Authorization` header. There are no cookies there, and so no CSRF. The portal passes the calls to the same twenty operations. The person sees the app among their sessions, and "Sign out everywhere" ends it.

What this change does for that: accounts, ways and proofs do not depend on a cookie; an identity from Apple is the team's, so that the platform's own "Sign in with Apple" could present an ID token for the same subject **[V11]**; and the token check takes its list of audiences from the settings.

A limit worth knowing now: a passkey used *inside* an app, without the browser, needs the site and the app to name each other (associated domains on iOS, asset links on Android). An app in a store has a fixed list of sites, so it cannot name every self-hosted portal **[V20]**. The browser session has no such limit, which is why it is the main road. An app built for one portal can add the direct one.

Apple's rules for the store may demand "Sign in with Apple" beside other providers, and a way to delete the account inside the app **[V21]**. The app's change must settle both. This change offers the first, and leaves the second to an administrator.

## 12. Installations of today

- After the update nothing is different. `portal.joining` is off, no provider is set, and `portal.password_login` is on. No page has a script, and `hello` tells the portal of no way.
- Existing requesters keep their password. When an administrator switches a way on, they can add it on `/account` after a sign-in with the password.
- To move to invites only: set `portal.public_url`; set up at least one way and try it; switch joining on; ask people to add a way, or send each a "new way in"; watch the list "People who can only sign in with a password" on the page; then switch `portal.password_login` off. The confirmation page names who is still on that list. Their accounts stay, and so do their password hashes, so switching it on again restores them.
- Administrators can still create a requester by hand, with a password while the portal takes passwords.
- A rollback of the image past a migration does not run, as for every migration.
- The portal and the daemon come from one image. If the portal is older, it works as before without the new ways. If the daemon is older, the new portal asks `hello` again without `sign_in`.

## 13. Slices

Each slice is one pull request or a few, has its tests and fuzz targets, and is reviewed by someone who did not write it. `portal.joining` stays off by default in all of them.

| Slice | What it builds | Fuzz targets | The review looks at |
|---|---|---|---|
| S1 | `portal.public_url`, accounts without a password, the epoch for "sign out everywhere", invites with their pages, joining with the password fallback, requests' approval by invite | the join form; the new operations' bodies | The spending of an invite, one answer for all bad ones, GET changes nothing, names |
| S2 | The flow with the sealed cookie, the token and key readers, the generic provider, the outbound kind, `/account`, adding and removing ways, "a new way in" | JWS, claims, key set, discovery, token answer, return query, opened flow | Every check of section 3, CSRF and fixation, linking, the budgets |
| S3 | Google and Microsoft | none new | Issuers, the tenant choice |
| S4 | Apple | none new | The signed client secret, the return |
| S5 | Discord | Discord's user answer | A sign-in without an ID token |
| S6 | Passkeys, the script, the policy | client data, authenticator data | The ceremonies, the script line by line, the policy on every page |
| S7 | The mail settings' move, invites by e-mail | the message's headers through the existing builder's tests | That nothing typed reaches a header, the limits, where the secret is |
| S8 | Approval of accounts, "After a break-in", the clean-up of personal data, the migration help | none | What a waiting account can reach, what the break-in page removes |
| S9 | An independent security review of the whole, its fixes with tests, and the guides | - | Section 7, line by line, in both directions: first with an invite and the portal's address, then with the portal's container and token |

S1 alone is useful only with the fallback on, which is not what the owner wants to offer. It comes first because everything else rests on it. The first slice worth switching on is S2. S2 is the largest, and is best made as two pull requests with a review each: first the readers, the flow, joining and signing in; then the ways of an account, confirming, and a new way in.

## Where it is hard

- **The first write to accounts from the internet's side.** S1 opens it. Its transaction is small, and its review comes before any provider is added.
- **A provider sign-in cannot be tested in CI against the real provider.** The tests run a stand-in provider with made-up keys. "Try it" is the real test, by hand, once for each provider, and the guide says what was tried.
- **Clocks.** A server with a wrong clock breaks every provider sign-in at once. The message says so.
- **The script is the first one.** It must stay the only one. The test holds the size, the address and the policy.
- **A cookie of about 1 KiB for a flow.** Within every limit that is known here **[V22]**, and it lives for 10 minutes.
- **Losing the only way in** will be the most frequent question. The pages push a second way, and the administrator's answer is one button.

## Independent review

Not made yet. Each slice's review is recorded here with its reviewer and its findings.

## Found in the existing portal while writing this

1. **"End portal sessions" does not move the account's epoch** (`handle_end_portal_sessions()` calls `axis_session_store_revoke_kind()` alone). Remembered browsers stay remembered, and a login that is being checked at that moment can still make a session. The guide's "at once" holds for existing sessions. S1 replaces it.
2. **The switches of automatic approval are not always off for a new account.** The specification's scenario "Created by an administrator" says that both are off. Since `requests.new_auto_*` they follow the installation's setting, and there are three. This change states the rule anew.
3. **The requirements of the portal are not in `openspec/specs/portal/`.** `add-request-portal` is not archived, and tasks 1.90, 2.90, 3.90 and 4.90 (the readings of fixes) are open. This change rests on code whose fixes have not been read again. S9 should cover them.
4. **The portal's text says that it writes no file and keeps nothing.** Since then it has optional log files and keeps an answer for five minutes. The path of an invite must be hidden in those files, which the portal does not do for any path today.
5. **`openspec/project.md` still says** under "The portal API" that no program speaks to it but the tests, and that it has not been reviewed.

## Open questions for the owner

1. **Which host name does the portal keep for good?** Recommended: a name of its own on a domain you will keep, such as `requests.example.org`, decided before the first passkey. *If it changes later,* every passkey is lost and each such person needs a new way in; provider sign-ins only need new return addresses. *If you do not want to decide now,* passkeys wait and the providers can go first.
2. **May an invite be used by whoever holds the link, or only with the invited e-mail address?** Recommended: whoever holds the link. *If so,* a leaked link lets one stranger in as a requester, you get a notice, and you can delete them. *If it must match,* Axis has to ask providers for addresses; Apple's hidden addresses, Discord and passkeys cannot be used with such an invite; and the traps of section 2 come back.
3. **Does "requests go straight through" include a whole long series?** Recommended: keep the limit of three seasons in one automatic approval; a longer request waits for you. *If you want more to go through,* raise two settings together: the seasons in one automatic approval, and the person's weekly limit, which is five seasons and refuses a longer request whatever the first setting says. One press can then fetch ten seasons.
4. **Should friends see who asked for a title?** It is on today, for a household. Recommended: switch it off when you invite people who do not know each other. *If on,* the join page tells people so. *If off,* a title only says that it was asked for. The switch exists; this change does not alter its default.

## To verify before building

| # | Believed | Where to verify |
|---|---|---|
| V1 | A `SameSite=Lax` cookie is sent on the GET after a redirect that a cross-site navigation, or a cross-site POST, led to. A `Strict` one is not. | RFC 6265bis; by hand in Chrome, Firefox and Safari |
| V2 | Chromium applies `form-action` to redirects after a form post, and not to a `Refresh` header or a link. | Content Security Policy Level 3; by hand in the three browsers |
| V3 | Which providers send `iss` in the authorization answer. | RFC 9207; each provider's discovery document |
| V4 | The exact endpoints, key addresses, algorithms, client authentication and PKCE support of Google, Microsoft and Apple. | Each provider's `/.well-known/openid-configuration` and its documentation |
| V5 | Google's `iss` has the form with `https://` in the code flow. | Google's OpenID Connect documentation; a real token |
| V6 | What "testing" limits at Google, and that the scope `openid` alone needs no review of the app. | Google Cloud console help, OAuth consent screen |
| V7 | The tenant id of Microsoft's personal accounts, and that `/consumers` issues tokens with it. | Microsoft identity platform documentation; the discovery document of `consumers` |
| V8 | Microsoft's `sub` is different for each client id. | Microsoft identity platform, ID token claims |
| V9 | The claims and the longest life of Apple's client secret. | Apple's "Creating a client secret" |
| V10 | Apple allows `response_mode=query` with `response_type=code` when no scope is requested, and still gives an ID token with `sub` and `nonce`. | Apple's "Request an authorization to the Sign in with Apple server"; a real flow |
| V11 | Apple's `sub` is the same for the Services ID and the apps of one team. | Apple's documentation on grouping apps and services |
| V12 | Discord: whether it offers OpenID Connect, whether it honors PKCE, the scope `identify`, the addresses for the user and for revoking a token. | Discord's developer documentation, OAuth2 |
| V13 | Windows Hello may offer RS256 only. | WebAuthn's registry of algorithms; Microsoft's documentation; by hand |
| V14 | `getAuthenticatorData()` is in every browser that matters. If one lacks it, the script must cut the data out of the attestation object. | MDN's compatibility table; WebAuthn Level 2 |
| V15 | The key in the authenticator data has one canonical encoding for ES256 and for RS256 with 2,048 bits, and what may follow it (extensions). | CTAP 2, canonical CBOR; RFC 9053 and RFC 8230; WebAuthn, "Attested credential data" |
| V16 | Which of the libraries of section 9 are in Debian 13, and in which version. | packages.debian.org |
| V17 | Apache 2.0 code can be linked into an AGPL-3.0-or-later program. | The FSF's list of licenses |
| V18 | The largest passkey answer with an RSA key fits in 16 KiB of JSON, and in the portal's form. | By measuring |
| V19 | Google refuses embedded web views and accepts the system browser session. | Google's OAuth policies for native apps |
| V20 | An app must list the domains of its passkeys when it is built. | Apple's "Associated domains"; Android's "Digital Asset Links" |
| V21 | What the App Store demands beside third-party sign-in, and on deleting an account. | App Store Review Guidelines 4.8 and 5.1.1 |
| V22 | Browsers and the usual proxies take cookies of 1 KiB beside the others. | RFC 6265, section 6.1; Traefik's and nginx's header limits |
