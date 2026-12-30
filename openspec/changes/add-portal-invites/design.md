# Design: invites and sign-in ways for the request portal

This document builds on `openspec/changes/add-request-portal/design.md`, called "the portal's design" below. What that document decides still holds unless this one names it. Read section 7, the threat model, first if you read one section only.

"The daemon" is `axisd`. "The portal" is `axis-portal`. A "way" is one means by which a person signs in to one account: a provider's identity, a passkey, or a password. A "flow" is one trip through a provider or a passkey, from the press of a button to its end.

Points marked **[V1]** to **[V24]** were beliefs when they were first written. The security review checked most of them. "Checked facts" has the results with their sources, and "To verify before building" has what is still open, with the experiment that settles each point and the slice that waits for it.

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
| R5 | "An administrator creates each requester." The username is "the administrator's own choice", so nothing a stranger types reaches an administrator's page. | It removed a channel for markup and persuasion. | An invited person may choose the username. The channel is 2 to 32 characters of `a-z`, `0-9`, `.`, `_` and `-`, with no spaces, and names that look like an administrator's or begin with a reserved word are refused (section 1). The administrator can fix the name in the invite instead. |
| R6 | Decision 12: approval is required by default, so "what a stolen requester password can fetch" is nothing. | A password could be stolen. | The owner decided that an invited person's requests go straight through. What a stolen session can fetch is therefore no longer nothing. It is the person's quota (5 movies, 5 seasons and 5 books a week by default), at most 10 in one day through the portal, and at most 30 in one day for everybody together. The administrator can ask for approval again, for one invite or for all. |
| R7 | Decision 8: eleven operations. | A list can be tested as a list. | Still a list, of twenty. The new ones have the same strict readers and the same test that walks the route table. |
| R8 | The pages have no script (`default-src 'none'`, no `script-src`). | The smallest surface. | WebAuthn has no form of its own in HTML. Three pages allow one file by its full address, and nothing inline (section 4). Every other page stays without. |
| R9 | No password change through the portal, open question 3 there. | It would be the first operation that writes to an account. | R1 already needs such writes. A person can set or change a password only while the fallback is on, and only within 10 minutes of a sign-in (section 5, "Passwords as a fallback"). |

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
| 9 | Everything that takes access away moves the account's epoch: signing out everywhere, removing a way, switching a provider off with its sessions, a new password. | Sessions, remembered browsers and sign-ins under way all end by one number. Ending sessions by a list misses the one that is being made. |
| 10 | Each way records through which way it was added. | A way that an intruder left behind can then be found from the way they came in by. |
| 11 | An invite's link carries a mark that the portal can check by itself. | Made-up links never reach the daemon, so no budget exists that a stranger could use up to keep invited people out. |
| 12 | Each slice contains every protection that its own features need. | An administrator can stop updating after any slice. |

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

- The link is `https://requests.example.org/join/<secret>`. Its last part holds 40 bytes in base64url, 54 characters: 32 random bytes, which are the secret, and 8 bytes of *check mark*, a keyed BLAKE2b of the secret. The host is always `portal.public_url` and never a request's `Host`.
- **The check mark is not a credential.** The daemon makes its key once, keeps it as a secret setting, and gives it to the portal in `hello`. The portal compares the mark in constant time and answers a link with a wrong one by itself, with the page for an invite that cannot be used. A person who has the key can make marks, and with them only cause look-ups; they still have to guess 256 bits. If a mark does not fit, the portal asks `hello` for the key again, at most once a minute, so that a new key arrives.
- The database holds the SHA-256 of the secret, under a unique index, and never the secret. A random value of 256 bits needs no slow hash. The lookup is by the hash, so no comparison leaks how much of a guess was right.
- The link is shown once, on the page that follows **Make the invite**. If it is lost, **Make a new link** replaces the secret, and the old link stops working.
- An invite is named in pages, logs and addresses by another random identifier, which opens nothing.

**The secret is in the path, and therefore in places we do not control:** the reverse proxy's log, the browser's history and the chat it was sent in. The alternative is to put it after a `#`, which no server sees. That needs a script to read it, and the page to join must work without one. What answers the exposure:

- The portal answers `GET /join/<secret>` with a redirect to `/join` and moves the secret into the cookie `__Host-axis_portal_link` (`HttpOnly`, `Secure`, `SameSite=Lax`, 30 minutes). It checks the form and the check mark, and asks the daemon nothing. The address with the secret is therefore on screen for an instant and is the referrer of nothing. (`Strict` does not work: the visit starts from a mail or a chat, and the redirect after it would not carry the cookie **[V1]**.)
- The portal's own `access.log` writes `/join/[hidden]`, by the function that hides a media link in the daemon today. The portal does not use that function yet (it sets no `secret_prefixes`); S1 makes it do so.
- The guide shows how to leave the path out of Traefik's log.
- A used or ended link is worth nothing, which is the state of nearly every link in a log.

### Opening a link changes nothing

`GET` and `HEAD` of a link ask the daemon nothing. The page `/join` asks it only whether the invite can be used. Nothing is counted against the invite's uses, reserved or marked as seen. Mail scanners, chat previews and a browser's prefetch can therefore open a link any number of times.

Another site can put a link into a picture's address, and each visitor's browser then fetches it. When a request for `/join/<secret>`, `/join` or a return address has a `Sec-Fetch-Dest` header that is not `document`, the portal refuses it, sets no cookie and asks nothing.

The page has the title "You are invited" and the portal's name. It does not say who invited whom, or the invite's e-mail address. It carries `X-Robots-Tag: noindex`, and has no preview tags. It says "If a button does not work, open this link in your browser", because chat applications often open links in a window of their own, where Google refuses to sign anyone in **[V19]** and Android has no passkeys **[V14]**.

An account needs a `POST` with the form's token, and then a completed sign-in at a provider, a passkey, or a password while the fallback is on. A scanner that presses buttons gets as far as a provider's login page. **A program written for the purpose can finish a join by itself with a passkey or a password.** Axis asks for no attestation, so a program can make a P-256 key and say that a person was verified. Such a program needs a valid link, so it is "someone with a leaked invite" (section 7) and not a scanner. Only a provider asks more of it: an account there.

### Using an invite

1. The person opens the link and sees the page: what this is, the name field (or the fixed name), what others can see (below), and one button for each way that is on.
2. They press a button. The flow runs (sections 3 and 4).
3. The daemon has a proven identity. In one transaction it takes a place of the invite (`uses < uses_max`, not revoked, not ended), makes the account, binds the identity, and records the use. If any part fails, nothing is kept.
4. The browser gets a session proof made at that moment, and the portal's first page.

Special cases:

- **The identity has an account already.** The person is signed in to it, and the invite is not used.
- **The name is taken or not allowed.** With a provider, the person has proven an identity, so the daemon answers with a sealed *ticket* and the page asks for another name. See "The ticket for another name".
- **A fixed name was taken in the meantime.** The person chooses another name in the same way. The notice that they joined says which name the invite had and which one they took.
- **The browser is signed in to the portal already.** The page says as whom, and offers **Sign out and use the invite**. An invite is never applied to the account of a session.
- **Two people press at once on an invite for one.** The condition in step 3 lets one through. The other gets the page for an invite that cannot be used.
- **One person uses a link for several people more than once.** With two providers or two passkeys they get two accounts. Axis cannot see that they are one person, and the form for such a link says so.

**One answer for an invite that cannot be used.** Unknown, malformed, used, ended and revoked get the same status (404) and the same page: "This invitation can't be used. It may have been used already, have ended, or been withdrawn. If you have joined already, sign in. Otherwise, ask the person who invited you for a new one."

**Names.** 2 to 32 characters, in the form that usernames have today. For the comparison, `.`, `_` and `-` are taken out of both sides. The daemon refuses with one sentence, "Choose another name":

- A name that is taken.
- A name that begins with a reserved word: `admin`, `axis`, `moderator`, `owner`, `root`, `support` or `system`. This covers `axis-support` and `administrator`. It also refuses a few harmless names, such as `rooter`.
- A name that equals an administrator's or an ordinary user's.

One sentence for all three means that a guest cannot tell an administrator's username from a reserved word. A guest can learn that some name is refused, with a valid invite. How often is bounded per invite, in the invite's row, so that neither a restart nor a new sign-in starts the count again:

| Way | When the name is judged | Tries |
|---|---|---|
| A provider | After the sign-in is complete | 5 for one ticket |
| A passkey | Before the passkey is made, because the device stores the name with it | 5 in an hour for one invite |
| A password | With the form | 5 in an hour for one invite |
| All of them together | | 20 refused names for one invite. After that the invite takes no name for 24 hours, and its entry in the administrator's list says so. |

**The ticket for another name** is a credential, because it stands for a proven identity. It is sealed like a flow, carried in the cookie `__Host-axis_portal_ticket`, and good for 10 minutes. The daemon, not the ticket, counts:

- It keeps the tries under the flow's id in the table of finished flows (section 3). An old copy of the ticket has the same id and gets no new tries.
- A ticket works for one success. After that, or after five tries, it is spent.
- `join_name` checks everything again in its transaction: the invite, that the provider is still on with the same settings, and that the identity has no account. If the identity has one by now, the ticket is refused. It never signs anybody in to an account that exists.

**What the person is told before they join:** that the administrator sees their name, what they ask for, and when and from which address they sign in. While `requests.show_who_asked` is on, also that other people here see who asked for a title.

### Approval of accounts

Off by default, and part of S1, because it is the protection that this document recommends for a link that travels an untrusted way. When it is asked for, the account is made with the state `waiting`. The person can sign in, sees "Your account waits for the administrator", and can sign out. The daemon answers every operation but `whoami`, `logout`, `logout_all` and `ways` with one refusal. A notice links to the account, where **Approve** and **Turn down** are. Turning down deletes the account and its ways, and does not give the place back.

### A new way in

A person who has lost their only way in cannot prove who they are to Axis. The administrator, who knows them, can. On the account's row, **Send a new way in** makes an invite that is bound to the account:

- One use, 24 hours, no other choice. Making one revokes an earlier one for the same account.
- Using it adds the new way to that account and signs the person in. It also moves the epoch, so every older session ends.
- The confirmation page asks whether the old ways stay or go, and says what each means. **Send and remove the old ways** is a button of its own, for a stolen phone or a taken-over provider account. The old ways go when the link is used, not before.
- **It ends when the account changes.** Disabling, deleting or giving the account another role revokes its open link in the same transaction. Enabling the account later does not bring the link back. The transaction that uses a link locks the account's row and checks that it is an enabled requester.
- **The page names the account.** Its title is "Add a way to sign in to the account robin", not "You are invited", and it says "Continue only if this is your account." A person who is sent somebody else's link would otherwise bind their own Google identity to a stranger's account, and their requests would go there.

There is no recovery by e-mail and no "forgot" form. A page that offered one would be a way in for whoever controls a mailbox, and would have to avoid saying who has an account.

### The administrator's pages

**System**, **Access and network**, **Request portal**, with a new page **Invites** (`/admin/portal/invites`):

- **Make an invite:** the form of the table above, with approval, limits and name under "More". It warns when a kind has no default folder or profile, because requests of that kind wait whatever the invite says.
- **The list:** note, made by and when, ends, used "1 of 1", who joined by it with links to the accounts, whether it was mailed, how many names were refused, and its state. The row's actions follow the action-rows rule: **Make a new link**, **Mail it** or **Mail it again**, and **Revoke** last and apart. Beside both **Mail it** and **Make a new link** the page says "The link that you copied before stops working."
- **Revoke** goes to a confirmation page that says that the link stops working at once and that accounts made with it stay. When there are such accounts, the page names them.
- The **Users** page shows for each requester how they joined, their ways (kind, added, last used), **Sign out everywhere**, **Send a new way in**, **Remove this way**, **Disable** and **Delete**.
- **Delete** names every open invite that the person could join by again, and offers **Delete and revoke those invites**. It offers **Delete and forget the name**, which also replaces the name on old requests with "someone who left".
- **An administrator's own invites.** The pages that change an administrator's password, disable the account, delete it or give it another role name the open invites that this account made, and offer to revoke them. Someone who used that administrator's session could have made links that outlive it.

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

**Adding a way** needs a signed-in session that was *confirmed* in the last 10 minutes. The flow to add is sealed with the account, its epoch and the session, and only that session can finish it. So a link that an attacker plants cannot bind the attacker's identity to someone else's account. Every added way raises a notice that names the account and the kind of way.

**What confirms a session.** A provider can answer without a question to the person, so a sign-in there may prove only that this browser is still signed in. On an unlocked phone that proves nothing about who holds it. Therefore:

| The account has | What confirms | Strength |
|---|---|---|
| A usable passkey | That passkey, or another one of the account, and nothing else. A sign-in by a provider or a password does not count. | Strong: the device verified the person |
| No passkey, and a password while passwords are taken | Signing in with the password | Strong |
| No passkey, and a provider that can be asked for a fresh login | The flow asks with `max_age=0`. The token must carry `auth_time`, not earlier than the start of the flow less 2 minutes. | Strong |
| Only providers that cannot be asked | A sign-in there in the last 10 minutes | Weak |

- When a way is added after a *weak* confirmation, the account's epoch moves, so that every other session ends and the person notices.
- Whether a provider can be asked is a constant for each named one **[V23]**. For the generic one, the trial finds out and stores it. Until V23 is run, every named provider counts as weak.
- The page says which way it asks for, and why.

A person who has lost the only passkey but still has Google cannot remove the lost passkey by themselves. They ask the administrator for a new way in. That is the price of the first row.

**Through which way a way was added.** Each way records the way that opened the session it was added from, and the way that confirmed that session. "Added through Google" is true when either is that Google identity, and it is followed on: a way added through a way that was added through Google counts too. The record stays when the older way is removed.

**A usable way** is one that would open the account now: the provider is on, the passkey belongs to the present host name, or the password exists and `portal.password_login` is on. Every rule about "the last way" counts usable ways only.

**Removing a way** needs a confirmed session too, and is refused if no usable way would be left: "This is your only way to sign in. Add another one first." Two removals at once are held apart by a lock on the account's row. The confirmation page lists the ways that were added through this one, with when, and offers to remove them too: **Remove this way** and **Remove these 3 ways**. Removing moves the account's epoch in the same transaction. The section "What ends when" says what that ends.

**An administrator can** disable, enable, delete, sign out everywhere, remove one way or a way with those added through it, and send a new way in. An administrator may remove the last usable way. The confirmation page then says that the person cannot sign in until they use a new link. An administrator cannot add a way to an account, and cannot see a provider's subject; the page shows that a way exists and through which way it was added.

**Another role.** Giving a requester another role needs a new password today, which also covers an account that has none. The change deletes the account's identities and passkeys, because Axis's own interface does not accept them, and revokes its open new way in.

**Data model.**

| Table or column | Slice | Holds |
|---|---|---|
| `portal_invite` | S1 | public id, kind (`join`, `way_in`), secret hash, account (for `way_in`), note, username, uses, uses_max, the approval flags, three limits, refused names and since when, made by and when, ends, revoked by and when; with S7 the e-mail address and the mail state |
| `portal_invite_use` | S1 | invite, account, username, when, the kind of way |
| `app_user.password_hash` | S1 | may be NULL, for a requester only (a check constraint) |
| `app_user.password_set_at`, `password_used_at` | S1 | when the password was set, and last signed in with; NULL for one from before |
| `app_user.approval` | S1 | `approved` or `waiting`; existing rows are `approved` |
| `account_way` | S2b | a number that is never used again, account, kind, added, last used, the ways that opened and confirmed the session it was added from, and when and by whom it was removed |
| `account_identity` | S2b | way, provider key, issuer, subject; unique (issuer, subject) |
| `app_user.password_set_through` | S2b | the same two ways, for a password |
| `web_session.way` | S2b | the way that the session was opened by |
| `account_passkey` | S6 | way, credential id (unique), public key, algorithm, counter, backed-up flag, the person's label |
| `app_user.passkey_handle` | S6 | 32 random bytes, for WebAuthn's user handle; never the account's number |

When a way is removed, its identity or its passkey is deleted at once. The row in `account_way` stays for 90 days without them, so that the pages can say "Google, removed on 12 January". The audit log cannot serve for that: it is lines of a log and not a table.

A NULL password hash makes the password login compute its dummy hash, as for an unknown name.

## 3. Flows with a provider

Every provider uses the authorization code grant as a confidential client, and Axis sends PKCE (S256) to each. There is no implicit grant, no hybrid grant, and no refresh token.

Google and Discord say in their metadata that they support PKCE. Microsoft's and Apple's metadata do not mention it **[V4]**. A server that does not know PKCE ignores it. With such a provider, the nonce in the ID token ties the code to the flow, which [RFC 9700, section 2.1.1](https://www.rfc-editor.org/rfc/rfc9700.html#section-2.1.1) allows for a confidential client. The slice of each provider writes down which of the two holds.

### The steps

1. **Start.** The person presses **Continue with Google**. The form is posted to the portal, with the form's token. The portal calls `flow_start`. The daemon makes a random `state`, `nonce` and PKCE verifier, and answers with the provider's address to open and a *sealed flow*.
2. **Leave.** The portal sets the sealed flow as a cookie and answers with a page that goes on to the provider. (Not with a redirect: Chromium holds a redirect after a form post to the page's `form-action`, which stays `'self'` **[V2]**. The page has the link "Continue to Google" and a `Refresh` header.)
3. **Return.** The provider sends the browser to `/login/return/<provider>` with `code` and `state`. The portal checks their form, takes the cookie, deletes it in the answer, and calls `flow_finish`. Without a flow's cookie for that provider it answers 404 and asks the daemon nothing.
4. **Exchange.** The daemon opens the seal, compares `state` in constant time, checks `iss` (below), that this flow was not used before and that the provider is on with the same settings, and posts the code, the verifier and its client secret to the token endpoint. It checks the ID token, and acts: sign in, join, add, confirm, or report a trial.
5. **Arrive.** The portal sets the session cookie and redirects to `/`, so that the code does not stay in the address.

### The sealed flow

The sealed flow is an authenticated encryption (XChaCha20-Poly1305 of libsodium) under a key that the daemon makes at start and keeps in memory. It is good for 10 minutes. The portal cannot read or change it. It holds:

- A version, a random flow id, the time, the purpose, the provider and a stamp of its settings, `state`, `nonce` and the verifier.
- Which budget it spends: a stranger's, an invited person's or a remembered browser's (section 8).
- For a join: the invite's id, the hash of its secret and the name, and for a passkey the new account's user handle.
- For adding and confirming: the account, its epoch and the session's hash.
- For a trial: the trial's id.

What is fixed about it:

- **The browser is bound by the cookie alone.** `__Host-axis_portal_flow` is `HttpOnly`, `Secure` and `SameSite=Lax`. Whoever finishes a flow must hold the sealed flow whose `state` came back. This stops login CSRF: an attacker who sends a victim the address of their own finished flow fails, because the victim's browser has no such flow.
- **Used once.** The daemon keeps the ids of finished flows until they would have ended, with the tries of a ticket. Only a flow with a good seal gets in, and finishes are limited (section 8), so the table is bounded at 4,096. A full table refuses, and does not forget.
- **A restart** of the daemon ends the flows under way. The person presses the button again.
- **One flow for each browser.** A second one replaces the first.

### Return addresses

Each provider has a return address of its own, `<portal.public_url>/login/return/<provider>`, and the pages show it with a copy button. The address in `flow_start` and in the exchange is built from the setting, never from a request.

**The mix-up attack**, where one provider's code is sent to another, has two answers here:

- *`iss` in the answer* ([RFC 9207](https://www.rfc-editor.org/rfc/rfc9207.html#section-2.4)). Axis remembers for each provider whether it promises this member: a constant for the named ones (Google and Discord: yes; Microsoft and Apple: no, their metadata does not name it), and `authorization_response_iss_parameter_supported` of the discovery document for the generic one. From a provider that promises it, an answer without `iss` is refused, an answer with an error included. An `iss` that is there must equal the provider's issuer character by character, whether it was promised or not. This is checked before anything else in the answer is used.
- *Separate return addresses.* The sealed flow names the provider, and the path must agree. [RFC 9700, section 4.4.2](https://www.rfc-editor.org/rfc/rfc9700.html#section-4.4.2) treats this as the second choice, because a hostile provider can get around it by registering a client with that address at the honest one. For Microsoft and Apple it is what there is, together with the issuer, audience and nonce of the ID token.

An `error` from the provider is mapped to two sentences of the portal's own: "You cancelled the sign-in" and "The sign-in did not work". The provider's text is never shown.

### Checking an ID token

The daemon refuses the token unless all of this holds:

1. It is at most 16 KiB, of three base64url parts, and the first two are JSON objects in the bounds of Axis's reader, with no member twice.
2. The header's `alg` is one that the provider's settings allow: RS256 for the named ones, RS256 or ES256 for the generic one. `none` and every HMAC are not in the code at all. A `crit` member is refused. `jku`, `jwk`, `x5u` and `x5c` are never read.
3. The signature verifies with a key from that provider's key set, chosen by `kid`, whose type fits `alg`. A token without `kid` is accepted only if the set has one fitting key. If the key carries an `issuer` member, as Microsoft's do, it must be the token's issuer, or the template with `{tenantid}` that becomes the token's issuer when the configured tenant is put in.
4. `iss` is exactly the provider's issuer.
5. `aud` is the client id, or a list that holds it. With more than one audience, `azp` must be the client id. If `azp` is there, it must be the client id.
6. `exp` is in the future, and `iat` is not more than 10 minutes old, each with 2 minutes of slack for clocks. `nbf`, if there, has passed. (Microsoft's reference can be read as if `iat` were the time of the login there. If a real token shows that, the age of `iat` is not checked for Microsoft. The nonce already ties the token to a flow of at most 10 minutes **[V24]**.)
7. `nonce` is the flow's.
8. `sub` has its form.
9. If the flow asked for a fresh login, `auth_time` is there and is not earlier than the start of the flow less 2 minutes. If this rule alone fails, the identity is proven but the session is not confirmed.

The log names the rule that failed, and nothing of the token. A clock that is wrong shows up here first, so a failure of rule 6 says "the clock of this server and the provider's differ by N seconds".

### Keys and endpoints

- **The named providers** have their issuer and endpoints as constants in the code, taken from the provider's discovery document while building **[V4]**.
- **The generic provider** is set by its issuer, which must be an https address. The daemon reads `<issuer>/.well-known/openid-configuration` when an administrator saves the page, requires that the document's `issuer` is exactly what was typed, and shows the *origins* (scheme, host and port) of the authorization, token and key endpoints for a yes. It reads the document again once a day. If an endpoint moves to another origin, sign-in with that provider stops and a notice asks the administrator to look. A provider that is taken over can thus not quietly send Axis's client secret elsewhere, nor to another port of the same host.
- **A generic provider that was installed anew.** Subjects there can be small numbers or names, so "7" can be another person after a new installation at the same address. When the client id changes, or when no key of the old set is in the new one, sign-in with that provider stops. A notice asks the administrator: **It is the same provider**, or **Remove its identities**, which names the people who would have no usable way left.
- **Key sets** are fetched at most 64 KiB large, with at most 32 keys: RSA of 2,048 to 4,096 bits with an odd modulus and an odd exponent of at least 3, and EC on P-256. Others are passed over. A set is kept for the time its `Cache-Control` says, held between 5 minutes and 24 hours. (Apple says `no-store`, so the 5 minutes apply there.) An unknown `kid` causes one new fetch, at most once in 5 minutes, so a made-up `kid` cannot make Axis hammer a provider. If a fetch fails, the old set serves until it is 24 hours old, and then nobody signs in with that provider.
- **Every connection** goes through `src/core/axis-http.c`, as a new kind of traffic, "sign-in": https only, the certificate always checked, no redirect followed, 64 KiB at most, 10 seconds in all. It is bound as a details provider's is: to the VPN's interface when that is configured and the address is public. While the interface is down, no provider sign-in works, and passkeys do. The HTTP client gains one fixed form post for the token endpoint, as Navidrome's was added; there is no general way to post.
- **Local addresses.** The named providers must be at a public address. The generic one may be on the local network, because Authentik or Keycloak at home is a normal case. An administrator typed and confirmed it.
- **The address that the browser is sent to** goes into a `Refresh` header and a link. The daemon builds it, and the portal still refuses it unless it begins with `https://`, has at most 4,096 characters and holds only printable ASCII without spaces, quotation marks and angle brackets.

### Each provider

The endpoints are not written out here, because this document must not be the source that somebody copies them from. The slice that builds a provider reads them from its discovery document **[V4]** and writes them down as constants: [Google](https://accounts.google.com/.well-known/openid-configuration), [Microsoft, personal accounts](https://login.microsoftonline.com/consumers/v2.0/.well-known/openid-configuration), [Apple](https://appleid.apple.com/.well-known/openid-configuration), [Discord](https://discord.com/.well-known/openid-configuration). All four sign with RS256. Google and Microsoft take `client_secret_post` or `client_secret_basic`. Apple takes `client_secret_post` only.

| Provider | Issuer | What is special |
|---|---|---|
| Google | One fixed text | The documentation says that `iss` is with or without `https://` in front. The discovery document has the full form, and Axis accepts only that **[V5]**. An app in "testing" is no barrier: an app that asks only for `openid`, a name, an address or a profile is open to every Google user, listed or not ([Google Cloud help](https://support.google.com/cloud/answer/15549945)). The guide does not ask for test users, and nothing here relies on the list. |
| Microsoft | One text for each tenant, with the tenant's id in it | See below. |
| Apple | One fixed text | See below. Needs a paid developer account. |
| Discord | The constant `discord`, which is no address and can therefore not be typed as a generic provider's issuer | See below. |
| Generic | As typed | Client authentication is `client_secret_basic`, or `client_secret_post` if the document offers only that. |

**Microsoft.** The addresses `common` and `organizations` accept every tenant in the world, and the issuer then differs by tenant. A check that only compares a pattern, or skips the issuer, is the classic mistake. Axis does not offer them. The administrator picks **Personal accounts** (the tenant `9188040d-6c67-4c5b-b112-36a304b66dad`) or gives one organization's tenant id. The issuer is then one fixed text. Microsoft's `sub` is [different for each client id](https://learn.microsoft.com/en-us/entra/identity-platform/id-token-claims-reference), so a new client registration orphans every Microsoft identity. The page says so, with the number of people.

**Apple.**

- *The client secret is a JWT* that the client signs: ES256, with the `.p8` key, the key id, the team id and the Services ID, for at most 15,777,000 seconds, about six months ([Apple](https://developer.apple.com/documentation/accountorganizationaldatasharing/creating-a-client-secret)). Axis signs a new one for each exchange, good for 5 minutes. Only the key is stored, so nothing expires unnoticed.
- *`form_post`.* Apple insists on answering by a cross-site POST when a name or an e-mail address is requested, and a cross-site POST carries no `Lax` cookie. Axis requests neither, so it can ask for `response_mode=query`, which [Apple's documentation](https://developer.apple.com/documentation/signinwithapplerestapi/request-an-authorization-to-the-sign-in-with-apple-server.) allows without scopes, and Apple is like the others. Whether the ID token then carries the nonce needs a real flow **[V10]**. If it does not, or if `query` is refused, the portal gets one more path that takes that POST. It checks the form of `code` and `state`, ignores everything else, asks the daemon nothing, and redirects to the ordinary return address. The browser then makes a top-level GET, which carries the cookie **[V1]**. No cookie is ever set `SameSite=None`.
- *The subject* belongs to the [developer team](https://developer.apple.com/documentation/signinwithapple/transferring-your-apps-and-users-to-another-team), so an app of the same team sees the same one. If the client moves to another team, every Apple subject changes, and each such person needs a new way in. The card says so beside the team id.
- Apple's return addresses need a real domain with https.

**Discord** is used by OAuth 2 with the scope `identify`. [Its documentation](https://docs.discord.com/developers/topics/oauth2) covers that path: PKCE with S256 is honored, and every answer carries `iss`, which Axis requires. The daemon exchanges the code, asks once with the access token who the user is, takes the numeric identifier, revokes the access token and forgets it. The identity is stored under the constant `discord`. There is no signature. What stands in for it is that the daemon itself fetched the answer over TLS, with a code that is bound to its client secret, to the verifier and to this flow's `state`.

*An ID token is optional here.* Discord publishes a discovery document with keys, but does not say whether an ordinary client gets an ID token: the scope `openid` is documented only for its [Social SDK](https://docs.discord.com/developers/discord-social-sdk/core-concepts/oauth2-scopes) **[V12]**. S5 is therefore built on the path above and does not ask for `openid`. If the experiment shows that an ordinary client gets an ID token with a nonce, a later change can check it *as well*, and its subject must then equal the identifier. A missing ID token never fails a sign-in, and none ever replaces the question for the user.

### Provider settings

One page, **Request portal**, **Sign-in ways**, with a card for each provider: on or off, the client id, the secret, the return address to copy, a link to the page where the provider gives out the client (Google Cloud console, Apple's developer account, Discord's developer portal, Microsoft Entra), the few steps there, and **Try it**.

**Try it.** The administrator is on Axis's own host, but the provider returns to the portal's. So the trial goes through the portal, and works while the provider is still off and while joining is off:

1. **Try it** makes a link of the kind `trial`, in the form of an invite's link: one use, 10 minutes, kept in the daemon's memory, at most 4 at a time. It belongs to the administrator's session and ends with it. The administrator opens it from the page.
2. The portal's page says "This checks the sign-in with Google for the administrator of Axis. It gives you no access", with one button. The flow has the purpose `trial` and runs to its end, with a question for a fresh login.
3. The portal shows only "Done. Go back to Axis.", whatever happened.
4. The result is on the card in Axis, for that administrator: each step that worked, the rule that failed, whether `auth_time` came, and the difference between the clocks. No subject is shown.

Whoever gets hold of the link can run a trial with an account of their own and learns nothing. No account, identity or session is made or changed.

- Secrets (client secrets, Apple's key) are secret settings: never shown again, never logged. Each can come from a file instead (`AXIS_SIGNIN_GOOGLE_SECRET_FILE` and so on). In the database they are not encrypted, as every other key of Axis is not. The threat model of the portal's design already counts the database as an asset for that reason.
- **Switching a provider off** works at once, also for a sign-in under way: the stamp of its settings no longer fits, neither when the return arrives nor when the session is made. The confirmation page names the people who would have no usable way left, and offers a new way in for each.
- **Switch off and end the sessions opened with it** is a second button on the same page, for a provider that was broken into. It moves the epoch of every account that has an identity there. The page lists the ways that were added through that provider (section 2), for each account with when, and offers to remove them too. An intruder who came in by the provider and added a passkey is found here.
- **A sign-in depends on its way being on, never on `portal.joining`.** Switching joining off later stops new people only.

## 4. Passkeys

**The relying-party id** is the host of `portal.public_url`, exactly. It is not the parent domain: another site under `example.org` could then ask for these passkeys.

**When the portal's host name changes, every passkey is lost.** There is no migration. Return addresses at the providers must change too, but identities survive. The page that changes `portal.public_url` says how many passkeys there are and which people have nothing else, before it saves (open question 1).

**Registration** (`navigator.credentials.create()`): a challenge of 32 random bytes in the sealed flow; attestation `none`; a discoverable credential required; user verification required; ES256 and RS256 ([Windows authenticators need the second](https://chromium.googlesource.com/chromium/src/+/main/content/browser/webauth/pub_key_cred_params.md)); the account's existing credentials excluded; the user handle random, and the name the username. For a join, the account does not exist yet: the daemon makes the user handle in `flow_start` and seals it, and it judges the name there (section 1, "Names"), because the device keeps the name that it is given. If the name is taken in the seconds between, the person chooses another one with a ticket, and the page says that the device shows the first. An attestation statement is ignored: Axis has no list of trusted devices, and a statement would tell it the device's model.

Before a passkey is stored, the daemon checks ([WebAuthn, section 7.1](https://www.w3.org/TR/webauthn-3/#sctn-registering-a-new-credential)):

1. The client data is JSON with the type `webauthn.create`, the challenge of this flow, the origin exactly `portal.public_url`, and no cross-origin flag. The type matters: without this check, an answer of one ceremony can stand in for the other's.
2. The authenticator data starts with the SHA-256 of the relying-party id. The flags for user present, user verified and attested data are set, and "backed up" is not set without "can be backed up".
3. The credential id has 1 to 1,023 bytes, and no account has it.
4. The key's algorithm is one of the two that were offered, and the key has the form below.
5. The flow was not used before, and its purpose was to register.
**Signing in** (`navigator.credentials.get()`): no list of allowed credentials, so the answer to "who are you" comes from the device, and the page says nothing about who has an account. The daemon checks:

1. The client data is JSON with the type `webauthn.get`, the challenge of this flow, the origin exactly `portal.public_url`, and no cross-origin flag.
2. The authenticator data starts with the SHA-256 of the relying-party id, and has the flags for user present and user verified.
3. The credential id is known, and the user handle is its account's.
4. The signature verifies with the stored key.
5. The flow was not used before.

**The counter** is stored. Synced passkeys always send 0. If a counter goes backwards, the sign-in succeeds, the log and a notice say that a key may have been copied, and the administrator decides. Refusing would lock out a person for a fault of their device, to guard an account that can ask for five movies a week.

**No CBOR.** The attestation object is CBOR, and a general CBOR reader for outside input is what WebAuthn usually brings. Browsers offer the parts without it: `getAuthenticatorData()`, in [Chrome 85, Safari 16 and Firefox 119](https://github.com/mdn/browser-compat-data/blob/main/api/AuthenticatorAttestationResponse.json) and later. That is a fixed layout: 32 bytes, flags, counter, 16 bytes, a length, the credential id, and then the key, which is CBOR but, for these two algorithms, always the same bytes around the key's own numbers: [WebAuthn](https://www.w3.org/TR/webauthn-3/#sctn-encoded-credPubKey-examples) requires the canonical form and forbids optional members. The daemon compares those bytes with two templates and copies the numbers out. Any other key is refused. That is a fixed-offset reader of about 150 lines, and it gets a fuzz target.

*What may follow the key.* If the flag ED is set, the authenticator appends a CBOR map of extensions, even though Axis asks for none. The daemon then ignores what follows, up to 1,024 bytes, and logs that it did. If the flag is not set, one byte too many is a refusal. The same rule holds when signing in, where the data without extensions has exactly 37 bytes. There the signature covers all of it.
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
**Setting a password needs a confirmed session**, by the table in section 2. In S1, where a password is the only way, that is a login or a join within the last 10 minutes. An older session is sent to log in again first, so a borrowed phone or a copied cookie cannot set a password and keep the account. `password_set` moves the epoch, answers with a new proof for the browser that asked, and raises a notice.

What the fallback adds to the risk: a password can be guessed, reused and phished; a held portal reads it; and a program can complete a join with a leaked link without any provider. The settings page says so in one sentence.

### Sessions

- A sign-in by any way makes the same session proof as today: a random value, stored as a hash, of the kind `portal`, under the account's epoch, for 30 days idle and 90 in all. The portal seals it in the same cookie.
- **How a session is made**, for `sign_in`, `join`, `way_in`, a passkey and a password alike:
  1. A worker thread runs one transaction. One statement finds the identity together with its account's epoch, role and state. For a join, the same transaction makes the account.
  2. The main loop, where sessions and accounts are held, makes the session under *that* epoch. It refuses if the account's epoch has moved, the account is disabled or gone, or the provider's stamp is no longer the current one.
  3. Whatever moves an epoch commits it to the database together with the delete of the account's session rows, and only then tells the main loop. The button is answered after that. A session that was made in between ends in the same moment. If the daemon is killed in between, the next start loads only sessions under the current epoch.
- **Fixation.** A proof is always made at the moment of success. No value that a browser held before becomes a session. A session that the browser carried before is ended. This holds at sign-in, at a join and at a new way in. Where a person's own act moves the epoch, their browser gets a new proof and a new device value, so that a copy of the old cookie ends too. A confirmation alone only marks the session as confirmed, with the way, in the daemon's memory.
- **Remembered browsers.** The device cookie is `Strict`, so it is not sent on the return from a provider. The portal therefore sends its value with `flow_start`, which comes from the portal's own page. *The daemon* decides whether it is remembered: it checks its signature, its record and the account's epoch, as it does for a login, and writes the result into the sealed flow. It tells the portal, which marks the flow's cookie under its own seal so that the return spends the right budget.
  - The cookie gets a second seal over the device value alone, because a provider sign-in has no username to bind. The portal keeps the share of the budget by the account number with which every device value begins. It uses that text as the key of a count and for nothing else.
  - A person who was removed keeps a cookie with a good seal. The daemon answers that it is not remembered. The portal then deletes the cookie and treats that value as a stranger's for 24 hours, so the cookie buys one call.
  - A cookie from before this change counts as a stranger's until the next sign-in.
- **CSRF.** Every new POST carries a token: the session's for a signed-in person, the pre-login form's for `/login` and `/join`. `Sec-Fetch-Site` and `Origin` are checked as today. The return from a provider is a cross-site GET by nature. Its protection is the sealed flow and its `state`.
- **Signing out** ends the session, as today. It does not sign the person out at Google, and the page says so.
- **Sign out everywhere** is the person's own button and the administrator's. S0 repairs the administrator's, which is called "End portal sessions" today, and S1 gives it this name.

### What ends when

"All" means every session and remembered browser of the account, every sign-in under way for it, and every session that is being made at that moment. All of that hangs on the epoch.

| Event | Epoch | What ends | The browser that did it |
|---|---|---|---|
| Log out | Stays | That session | Signed out |
| Sign out everywhere, by either | Moves | All | Signed out |
| The person sets or changes their password | Moves | All | Goes on with a new proof |
| An administrator sets a password, disables, deletes, or changes the role | Moves, or the account is gone | All, and an open new way in, except after a new password | - |
| The person adds a way, strongly confirmed | Stays | Nothing | Goes on |
| The person adds a way, weakly confirmed | Moves | All | Goes on with a new proof |
| The person removes a way | Moves | All | Goes on with a new proof if the ways that opened and confirmed its session stay; else signs in again |
| An administrator removes a way | Moves | All | - |
| A new way in is used | Moves | All, and the old ways if so chosen | Gets a new session |
| A provider is switched off | Stays | Sign-ins with it that are under way | - |
| A provider is switched off with its sessions | Moves, for each account with an identity there | All of those accounts | - |
| `portal.password_login` is switched off | Stays | Password logins under way | - |
| The portal's host name changes | Stays | Passkeys stop working; the old host's cookies are not sent to the new one | - |
| After a break-in | Moves, for every requester | All, for everybody | - |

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

**The secret is not in the queue.** The job holds the invite's number. When the mail server has accepted the recipient, the job makes a new secret, stores its hash and then sends the message. No table and no log holds a link. A link that was copied before stops working at that moment, and the page says so beside **Mail it**. The end of the message is written at most once, by the rule that Send to Kindle has. If it is not known whether the mail went out, the page says so, and **Mail it again** makes a new link.

**Failure and bounces.** Axis receives no mail. The page says "The mail server took it", never "delivered". A bounce goes to the mailbox that Axis sends from, and the page says that. A refusal by the server is shown with the invite, and raises a notice.

**Limits.** Only an administrator can send. One address for each invite, by the address rule of `src/mail/`. 20 invite mails in 24 hours for the installation, and 3 to one address in 7 days, counted from rows. There is no "mail everybody" and no import of addresses.

**What the mail's path adds.** Every server on the way can read the link. It is one use, for one requester's account. The page recommends approval of the account for an address that the administrator does not know well.

## 7. Threat model

The assets and trust boundaries of the portal's design hold. New assets: open invites, the bond between identities and accounts, the providers' client secrets, Apple's signing key, and the fact that a given person uses this portal.

### A stranger on the internet

| They try | What happens |
|---|---|
| To make an account without an invite | No operation does it. A completed provider sign-in with an unknown identity gets "This sign-in is not known here. If you were invited, open your invitation link", with the status of every failed sign-in. Nothing is stored. |
| To guess an invite | 256 random bits. A link without the right check mark is refused by the portal alone and never reaches the daemon. |
| To keep invited people from joining, with made-up links | Made-up links spend nothing that a real link needs. Joining has a budget that only the holder of a link that works can spend. |
| To make visitors of another site open links (a picture's address) | Opening asks the daemon nothing, and a request that is not for a page is refused. |
| To find out who has an account | An unknown identity and a disabled account get the same answer. The passkey page names nobody. No form takes an e-mail address. The password form is uniform, as today, or absent. |
| To fill the daemon's memory with flows | A flow that has begun is stored nowhere. |
| To make Axis attack a provider with bad codes | 3 exchanges a minute from one address and 60 a minute for one provider, for browsers that are not remembered. One unknown `kid` in 5 minutes causes a fetch. |
| To keep others from signing in | **Partly possible**, with 20 IPv4 addresses or more at the same time: they can use up the sign-ins of browsers that never signed in. Joining, a new way in, remembered browsers and people who are signed in have budgets of their own and go on. See "Accepted limits". |
| To log a victim in to the attacker's account (login CSRF) | The victim's browser does not hold the attacker's sealed flow. |
| To use the return address as an open redirect | It leads to `/` only. A `next` is a path of the portal, inside the sealed flow. |
| To replay a code or an address from a log | The flow's id is spent, and the cookie is another browser's. |

### Someone with a leaked invite

| They try | What happens |
|---|---|
| To join before the invited person does | **This works.** The link is the credential. They get one requester's account. The invited person then finds the link used and says so. The administrator had a notice that someone joined, with the name and the kind of way, and can delete the account. |
| To join with a program | **This works** with a passkey, because Axis asks for no attestation, and with a password while the fallback is on. With a provider, the program needs an account there. |
| To get more than a requester's account | The invite has no role. |
| To use a link after the invited person | It is spent. |
| To use a leaked "new way in" | **This works too**, within 24 hours and once, and gives them that person's account. The person's own sessions end at that moment and a notice is raised, so it does not pass unseen. |
| To use a link for ten | They get the places that are left, and one program can take all of them: up to ten accounts, each with a quota of its own. The portal's 30 a day for everybody together still holds. Such a link belongs in a private group for a day, and the form says so and suggests approval of the accounts. |
| To find out usernames | 20 refused names for one invite in a day. |
| To keep the invited person out by using up the names | Possible for a day, for that one invite. The administrator's list shows the refused names' count, and a new invite is one press. |

What bounds the damage: 5 movies, 5 seasons and 5 books a week, 10 of anything in one day, and an administrator who is told. An administrator who sends links over a channel they do not trust asks for account approval on the invite.

### An invited person who turns hostile

| They try | What happens |
|---|---|
| To fill the disk or spend the indexers' allowances | Their quota, 3 seasons in one automatic approval, a third of the portal's day. Several together: 30 a day. |
| To keep access after being removed | Disabling and deleting move or end everything at once, an open new way in included. Their identity has no account. Deletion names the open invites they could use again. Their old device cookie buys one call. |
| To invite others | No operation. They can hand on an unused place of a link for several people, which is why one use is the default. |
| To share the account | They can add a friend's Google account as a way to their own. It stays one account with one quota. The administrator sees the number of ways. |
| To take over someone else's account | Every operation acts on the account of the proof. An identity that is bound elsewhere cannot be bound again. |
| To persuade the administrator by a name (`axis-support`) | Names that begin with a reserved word are refused, whatever separators they have, and the alphabet bounds the rest. Pages show accounts that joined by invite as such. |
| To read what others ask for | As today: who asked is shown while `requests.show_who_asked` is on (open question 4). |

### A malicious or compromised provider

| It tries | What happens |
|---|---|
| To sign in as one of its people | **This works**, for accounts bound to that provider and no others. That is what trusting a provider means. |
| To leave a way behind (a passkey of the intruder's) | Not in an account that has a passkey: only that confirms. Otherwise **this works**, within 10 minutes of the sign-in. The person's other sessions end when the confirmation was weak, and a notice is raised in any case. Switching the provider off with its sessions, or removing that identity, moves the epoch, lists every way that was added through it, and offers to remove them. |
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
- Bind a way of their own to the account of anyone who signs in meanwhile, remove that person's ways, and set their password while the fallback is on. **A way outlasts the portal's repair**: a new token and new sessions do not remove it.
- Finish the sign-in of anyone who takes part, and keep the session: the portal holds the code, the state and the sealed flow, and `flow_finish` answers it with the proof.
- For people whose requests are approved automatically, cause downloads up to those people's quotas, at most 10 a day for one person and 30 a day in all. Before this change that was nothing by default.
- Send people to false pages that imitate a provider's login, at the portal's own address.

They **cannot**:

- Make an invite, list the invites, or approve anything.
- Make an account without an invite that they saw.
- Get at a provider's secret or Apple's key. None is in the portal.
- Use a provider's code *at the provider*. It is bound to the daemon's secret and to a verifier that the portal never sees in the clear. They get a session at Axis from it, as said above, and nothing at Google.
- Read or change a sealed flow, or finish one for a browser that does not take part.
- Act as a person who does not use the portal in that time.
- Reach a provider or the internet. The portal's networks stay internal. They can reach what shares those networks: the daemon's portal listener and the reverse proxy.

**The answer to a way that outlasts the repair** is a card on the page "Request portal", **After a break-in**. S2b builds it, because S2b is the first slice in which a way can outlast a repair. It works in this order:

1. **The portal must be out of the wrong hands first**, or everything is bound again. The administrator gives the time since when the portal may have been held. While a portal token that was made before that time is still valid, the page refuses to go on, names the token, and leads to where a new one is made. It shows when each valid token was made and says: "If the portal was still in the wrong hands then, replace its container and make another token first."
2. **The page lists what happened since:** accounts that joined; ways that were added, and through which way; passwords that were set, and passwords that were used, because a held portal reads them; ways that were *removed*, which may have been the person's own; sessions; and every open invite and new way in. Each line is ticked and can be left out, for example for a person whom the administrator has spoken to.
3. **Remove all of these**, after a confirmation that names the accounts, does it in one transaction: it deletes those accounts and ways, deletes those passwords, revokes the invites, moves the epoch of every requester, and makes a new key for the check marks.
4. **The result** names each person who has no usable way left, with **Send a new way in** beside each.

### What an administrator's stolen session can do

It can already do everything. New is that it could mail strangers. The text is fixed, and 20 mails a day is the limit.

## 8. Abuse, limits, logs and privacy

**Limits.** Two rules order them. *What a stranger can spend is nothing that an invited, a remembered or a signed-in person needs.* And *one provider's trouble is not another's.*

Today the daemon gives a portal token 600 calls a minute, and the portal keeps three budgets under it. Those stay as they are, for the operations of today. The five new operations that can come without a session count in a token budget of their own, 300 a minute, so confirmed sessions lose nothing. Under it the portal keeps three new budgets:

| Budget of the portal, calls a minute | Who can spend it | In all | One spender |
|---|---|---|---|
| Links: looking, joining, a new way in, a trial | Whoever holds a link with a right check mark that the daemon has not called dead | 120 | 30 for one link, 30 for one address |
| Sign-ins of strangers | Anyone | 120 | 6 for one address, which is 3 sign-ins |
| Sign-ins of remembered browsers | A browser with a sealed device value | 60 | 10 for one account |

- When the daemon says that a link is over (used, ended, revoked or unknown), the portal remembers its hash for an hour, at most 1,024 of them, and answers it alone from then on. Such a link never becomes usable again, so this is safe. While joining is switched off, the daemon does not call a link over. Somebody with a used link can therefore not spend the budget for links.
- An address is an IPv4 address or an IPv6 `/64`. For strangers' sign-ins an IPv6 `/56` has 12 calls and a `/48` has 24, because one home connection can have 256 of the `/64`.
- No limit counts wrong links, and none delays an address because of them.
- Adding and confirming ways count in the session's 240 calls, as every call with a proof does.

**The daemon's own limits** hold whatever the portal does:

| What | Limit |
|---|---|
| Exchanges with one provider, for strangers | 60 a minute |
| Exchanges with one provider, for flows that carry an invite that works | 60 a minute, and 10 for one invite |
| Exchanges with one provider, for remembered browsers and signed-in people | 60 a minute, and 5 for one account |
| Exchanges at the same time | For each provider 2: one that anybody can hold, and one that strangers cannot |
| Exchanges waiting | For each provider and each of the three groups 4 |
| Names | 5 for a ticket; 5 an hour for an invite with a passkey or a password; 20 a day for an invite in all |
| Adding and removing ways | 20 a day for an account |
| Open invites, trials, invite mails | 50; 4; 20 in 24 hours |

Which group a flow is in stands in its seal. For an invite, `flow_start` has looked it up, so no stranger can make such a flow.

The exchanges have their own threads, so that a slow provider holds neither the API's four threads nor the engine's pages. A provider at home that does not answer holds its own two places for 10 seconds each, and Google's sign-ins do not notice.

**Logs.** The daemon's audit log has a line for: an invite made, mailed, revoked, used; a sign-in with the account, the kind of way and the reported address; a refused sign-in with the provider and the rule, and no identity; a way added or removed; a settings change by its name. No log at any level holds an invite's secret, a code, a state, a nonce, a verifier, a token, a client secret, a subject, a credential id or an e-mail address. The query of a return address is not logged, as no query is.

**What Axis keeps of an invited person:**

| Kept | Until |
|---|---|
| Username, how and when they joined | The account is deleted |
| Issuer and subject of each identity, passkey public keys and labels | The way is removed, or the account is deleted |
| That a way existed: its kind, when it was added and removed, and through which way | 90 days after its removal, or until the account is deleted |
| Sessions with address and browser, as today | The session ends |
| The e-mail address an invite was sent to | 30 days after the invite was used, ended or was revoked (built in S7, which first stores one) |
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

Debian 13 has [libjwt](https://packages.debian.org/source/trixie/libjwt) 1.17.2, cjose 0.6.2.3, jose 14, libfido2 1.15.0 and libcbor 0.10.2, and OpenSSL 3.5.10. The security review looked at this choice and agreed with it, on the conditions in the next two paragraphs.

The license of OpenSSL 3 (Apache 2.0) [can go into GPLv3 works](https://www.apache.org/licenses/GPL-compatibility.html). Section 13 of the AGPL-3.0 lets the two be combined, so we read it as compatible with AGPL-3.0-or-later **[V17]**. `axis-portal` and `axis-worker` do not link it, and their link checks say so.

**Fuzz targets.** The readers are in `src/signin/` and use GLib only, so that each has a target: the whole ID token from its bytes to the verdict, with a known key; the 64 bytes of an ES256 signature to DER; the key set, *including* the building of the key; base64url, which refuses padding and stray bits; the discovery document; the token endpoint's answer; Discord's user answer; the client data; the authenticator data with both templates; the opened flow and the opened ticket; `Cache-Control`; and the portal's return query and join form. `fuzz-portal-answer` learns the new answers, one of which is the address for the `Refresh` header.

**Known answers.** A fuzzer does not find a check that is missing. Beside the targets, the unit tests run [RFC 7515, appendix A](https://www.rfc-editor.org/rfc/rfc7515.html#appendix-A), the test vectors of [WebAuthn Level 3, section 16](https://www.w3.org/TR/webauthn-3/#sctn-test-vectors), and the RSA and ECDSA cases of [Wycheproof](https://github.com/C2SP/wycheproof).

## 10. The portal API

Nine operations join the eleven. An older portal must not meet members it does not know, because its reader refuses them. A portal therefore says that it knows this change with the member `sign_in: true` in `hello`, as it does for books, and only then gets the ways, the public address, the portal's name and the key of the check marks.

| Operation | Takes | Answers |
|---|---|---|
| `invite_look` | `invite` | Whether it can be used, its kind (`join`, `way_in`, `trial`), the fixed username or the account's, the ways offered |
| `flow_start` | `way`, `purpose` (`sign_in`, `join`, `add`, `confirm`, `trial`), and by purpose `invite`, `username`, `proof`; `device`; `next` | The sealed `flow`, whether the browser is `remembered`, and the address to open or the passkey options |
| `flow_finish` | `flow`, and `state` with `code` or `error`, and `iss`, or the passkey's members; `proof` for `add` and `confirm`; `client_address`, `user_agent` | `proof`, `name`, `expires_in`, `device`; or a name ticket; or done; or one refusal |
| `join_name` | `ticket`, `username`, `client_address`, `user_agent` | As a finished join |
| `join_password` | `invite`, `username`, `password`, `client_address`, `user_agent` | As a finished join |
| `ways` | `proof` | The account's ways: an identifier, kind, label, added, last used |
| `way_remove` | `proof`, `way`, and `added_through` (true to remove the ways that were added through it too) | A new `proof` and `device`, or that the session has ended |
| `password_set` | `proof`, `password` | A new `proof` and `device` |
| `logout_all` | `proof` | Nothing |

No operation names an account. A link for a new way in uses the purpose `join`: the invite says which account it is for, and the page shows its username and nothing else about it. A trial's link is an `invite` of the kind `trial`. The largest body, 16 KiB, is enough for every one by arithmetic: the authenticator data with a 2,048-bit key and the longest credential id is under 1.5 KiB, about 2 KiB in base64url **[V18]**.

The portal's cookies for this change are `__Host-axis_portal_link`, `__Host-axis_portal_flow` and `__Host-axis_portal_ticket`. The prefix keeps another site under the same parent domain from planting one. `portal.public_url` must be https, so there is no form of them without it.

The portal gets the pages `/join`, `/join/<secret>`, `/login/return/<provider>`, `/account` (the ways, a label, **Sign out everywhere**) and `/static/passkey.js`. `/account` follows the action-rows rule: one filled button in a card, and the destructive one last and apart.

## 11. The phone app, later

The app is out of scope. This is how it signs in, and what in this change keeps that possible.

1. The app opens the portal's own login page in the system's browser session (`ASWebAuthenticationSession` on iOS, Custom Tabs on Android), with a PKCE challenge of the app's, as RFC 8252 describes.
2. The person signs in there by any way, passkeys included, because the page is the portal's own. The app needs no code for any provider. [Google refuses embedded web views](https://developers.google.com/identity/protocols/oauth2/policies), and this is not one.
3. The portal sends the browser back to the app with a one-time code. The app trades the code and its verifier for a session proof.
4. The app calls a small JSON interface on the portal's host with the proof in the `Authorization` header. There are no cookies there, and so no CSRF. The portal passes the calls to the same twenty operations. The person sees the app among their sessions, and "Sign out everywhere" ends it.

What this change does for that: accounts, ways and proofs do not depend on a cookie; an identity from Apple is the team's, so that the platform's own "Sign in with Apple" could present an ID token for the same subject; and the token check takes its list of audiences from the settings.

A limit worth knowing now: a passkey used *inside* an app, without the browser, needs the site and the app to name each other ([associated domains](https://developer.apple.com/documentation/xcode/supporting-associated-domains) on iOS, [asset links](https://developer.android.com/identity/credential-manager/prerequisites) on Android). An app in a store has a fixed list of sites, so it cannot name every self-hosted portal. The browser session has no such limit, which is why it is the main road. An app built for one portal can add the direct one.

What the store asks for, from Apple's [review guidelines](https://developer.apple.com/app-store/review/guidelines/):

- *4.8:* an app that offers sign-in with a third party must also offer an option that is as private: it limits the data to a name and an address, lets people hide the address, and does not track them. That does **not** have to be Apple's own button. An app that uses only its own sign-in system is exempt. Whether a passkey at the portal, which gives no data to anyone, meets this is for the app's change to settle. "Sign in with Apple" would.
- *5.1.1 (v):* an app in which an account can be made must let people delete the account in the app. This change leaves deleting to an administrator, so the app's change must add it, or must not offer joining.

One more point is for the app's change: the one-time code of step 3 needs a short life, a single use and a binding to the app's return address.

## 12. Installations of today

- After the update nothing is different. `portal.joining` is off, no provider is set, and `portal.password_login` is on. No page has a script, and `hello` tells the portal of no way.
- Existing requesters keep their password. When an administrator switches a way on, they can add it on `/account` after a sign-in with the password.
- To move to invites only: set `portal.public_url`; set up at least one way, try it and switch it on; switch joining on; ask people to add a way, or send each a "new way in"; watch the list "People who can only sign in with a password" on the page; then switch `portal.password_login` off. The confirmation page names who is still on that list. Their accounts stay, and so do their password hashes, so switching it on again restores them.
- Administrators can still create a requester by hand, with a password while the portal takes passwords.
- A rollback of the image past a migration does not run, as for every migration.
- The portal and the daemon come from one image. If the portal is older, it works as before without the new ways. If the daemon is older, the new portal asks `hello` again without `sign_in`.

## 13. Slices

Each slice is one pull request or a few, has its tests and fuzz targets, and is reviewed by someone who did not write it. `portal.joining` stays off by default in all of them.

**"Safe to switch on alone"** means here: everything that the slice lets an administrator switch on has its protections, its limits and its repair in this slice or an earlier one. It does not mean "reviewed for the internet". Until S9 has passed, the pages and the guides say that it is not.

| Slice | What it builds | Can be switched on after it, alone |
|---|---|---|
| S0 | The repair of "End portal sessions" (the epoch), the archive of `add-request-portal`, and the stale sentences of `openspec/project.md` | Nothing to switch on. It mends what runs today and can be merged before anything else is decided. |
| S1 | `portal.public_url`, accounts without a password, invites with the check mark and their pages, joining with the password fallback, approval of requests *and of accounts*, `password_set` behind a recent login, the names' limits, the budget for links | Yes, for an administrator who accepts passwords. After a held portal, the guide's steps of today are enough: a new token, a new password for each requester, and the accounts and invites from that time, which their pages list. No other way exists that could outlast this. |
| S2a | The sealed flow, the token and key readers, the generic provider, the outbound kind, the exchange with its limits, the trial | Nothing to switch on. The only purpose that `flow_start` knows is `trial`, so no provider can sign anybody in. |
| S2b | Joining and signing in with the generic provider, the ticket, `/account`, confirming, adding and removing ways, through which way each was added, a new way in, **After a break-in** | Yes: the first slice worth switching on. |
| S3 | Google and Microsoft | Yes, after V4, V5, V23 and V24 were run |
| S4 | Apple | Yes, after V4 and V10 were run |
| S5 | Discord | Yes |
| S6 | Passkeys, the script, the policy | Yes, once the host name is decided (open question 1) and V18 was run. Ways, confirming and the break-in page treat a passkey as any way. |
| S7 | The mail settings' move, invites by e-mail, the removal of addresses after 30 days | Yes |
| S8 | **Delete and forget the name**, the removal of old invites, the help to move to invites only | Yes: it adds no way in. |
| S9 | An independent security review of the whole, its fixes with tests, and the guides | The statement "not reviewed for the internet" goes. |

What each review looks at:

| Slice | The review looks at |
|---|---|
| S0 | That a login under way, a remembered browser and a daemon killed at that moment all lose |
| S1 | The spending of an invite, one answer for all bad ones, GET changes nothing and asks nothing, names and their counts, what a waiting account reaches, an old session and `password_set` |
| S2a | Every check of section 3 by switching it off, `iss`, CSRF, what a trial can do, the limits for each provider |
| S2b | Fixation, linking, confirming, the table "What ends when" line by line, the ticket, what the break-in page misses |
| S3 | Issuers, the tenant choice, the issuer of Microsoft's keys |
| S4 | The signed client secret, the return |
| S5 | A sign-in without an ID token |
| S6 | Both ceremonies, the script line by line, the policy on every page |
| S7 | That nothing typed reaches a header, the limits, where the secret is |
| S8 | What stays of a person who was forgotten |
| S9 | Section 7, line by line, in both directions: first with an invite and the portal's address, then with the portal's container and token |

S3, S4, S5, S6 and S7 depend on S2b (S7 only on S1) and not on each other. S2b is the largest. It can be made as two pull requests, first joining and signing in, then the ways and the break-in page. In that case the first one keeps the provider's switch from being turned on, and a test holds that until the second.

## Where it is hard

- **The first write to accounts from the internet's side.** S1 opens it. Its transaction is small, and its review comes before any provider is added.
- **What ends when.** The table in section 5 has fourteen lines, and each is a place to forget the epoch. One function moves it and ends the rest, and every line has a test.
- **A provider sign-in cannot be tested in CI against the real provider.** The tests run a stand-in provider with made-up keys. "Try it" is the real test, by hand, once for each provider, and the guide says what was tried.
- **Clocks.** A server with a wrong clock breaks every provider sign-in at once. The message says so.
- **The script is the first one.** It must stay the only one. The test holds the size, the address and the policy.
- **A cookie of about 1 KiB for a flow.** Within every limit that is known here (4,096 bytes for a cookie in browsers, 8 KiB for a header line in [nginx](https://nginx.org/en/docs/http/ngx_http_core_module.html#large_client_header_buffers), 1 MiB in [Traefik](https://doc.traefik.io/traefik/routing/entrypoints/)), and it lives for 10 minutes.
- **Losing the only way in** will be the most frequent question. The pages push a second way, and the administrator's answer is one button.

## Independent review

The design was reviewed once, on 2026-12-29, at `d275cec9`, by an automated reviewer that did not write it, and not by a person. It was a reading: no sign-in was run against a provider, and no browser was used. Its verdict was "ready after named changes, not ready slice by slice as written". The next section answers it. The answers have not been read by the reviewer. Each slice's review is recorded here with its reviewer and its findings.

## Review of 2026-12-30

Each finding with what changed. "As asked" means the reviewer's own change. "Otherwise" says what we did in its place and why.

| Finding | What changed | Where |
|---|---|---|
| H1. A way that is left behind | As asked: each way records the ways it was added through; removing a way, and switching a provider off with its sessions, move the epoch; both pages list what was added through it and offer to remove that; every added way raises a notice, and `attention` says so too. Otherwise in one point: the person's own session goes on only if the ways that opened and confirmed it stay, so that removing the intruder's way never carries the intruder's session over. | 2, 3 "Provider settings", 5 "What ends when"; `portal-sign-in`, `attention` |
| H2. The repair comes six slices late | As asked: **After a break-in** is in S2b, passwords have times, it refuses to run while a token from before is valid, and people without a way are offered one. Added: passwords that were *used* in that time are listed too, because a held portal reads them. Otherwise: removed ways come from rows that are kept for 90 days, because the audit log is lines of a log and no page can read it. | 7, 13; `portal-sign-in` |
| M1. 60 made-up links stop everyone | The ceiling, the free failures and the delays are gone; opening a link asks nothing; looking has its own budget; `Sec-Fetch-Dest` is checked: as asked. Added: the check mark, because a budget for calls alone would still be one that strangers can fill. | 1, 8; `portal-invites`, `portal` |
| M2. Strangers stop sign-ins | As asked: a budget for flows with an invite, for remembered browsers and for each provider, and places that strangers cannot hold. One provider can hold only its own places. The rest is an accepted limit. | 8; `portal-sign-in` |
| M3. `password_set` and an old session | As asked, in S1, with a scenario and its test. | 5; `portal-sign-in` |
| M4. The ticket | As asked: the daemon counts under the flow's id, one success, everything checked again, 20 names a day for an invite, counted in its row. | 1 "Names"; `portal-invites` |
| M5. A new way in and a change of role | As asked. A link does not come back when the account is enabled again. | 1 "A new way in"; `portal-invites`, `web-auth` |
| M6. "Remembered" | As asked: `flow_start` takes `device` and the daemon decides. Otherwise: the portal's share is kept by the account number at the head of the device value and not by the value's hash, because one person can have several devices and would have several shares. | 5 "Sessions", 8; `portal-sign-in` |
| M7. A confirmation that confirms nothing | As asked, with the table of what confirms. Which named providers can be asked for a fresh login is V23. Until it is run they count as weak. | 2; `portal-sign-in` |
| M8. The trial | As asked: the purpose `trial`, a link for one use, and the result in Axis. Signing in hangs on the way, not on `portal.joining`. | 3 "Provider settings"; `portal-sign-in`, `portal-invites` |
| M9. Registering a passkey | As asked: the list of checks, the user handle in the seal, and the correction that a program can finish a join with a passkey. The name is judged before the passkey is made. | 1, 4, 7; `portal-sign-in` |
| M10. `iss` | As asked, by RFC 9207. Added: an `iss` that a provider did not promise must still be right. | 3 "Return addresses"; `portal-sign-in` |
| M11. What ends when | As asked: a table, a new proof from `password_set`, the epoch read with the identity and compared when the session is made, and usable ways. | 2, 5; `portal-sign-in`, `portal` |
| L1. Links that look like invitations | Fixed: the page names the account. | 1; `portal-invites` |
| L2. Microsoft's keys carry an issuer | Fixed: rule 3. | 3 |
| L3. `__Host-` | Fixed: all three cookies. | 10; `portal` |
| L4. A generic provider installed anew | Fixed: sign-in stops and the administrator is asked. | 3 "Keys and endpoints"; `portal-sign-in` |
| L5. The held portal | Fixed: the text says what it can do with a code and whom it can reach. | 7 |
| L6. Reserved names | Fixed: compared without separators, and by how a name begins. | 1; `portal-invites` |
| L7. An administrator's open invites | Fixed: four pages name them and offer to revoke them. | 1; `portal-invites` |
| L8. Mailing replaces the secret | Fixed: said beside the buttons. | 1, 6; `portal-invites` |
| L9. Host and origin, and the `Refresh` address | Fixed: origins are compared, and the portal checks the address. | 3; `portal-sign-in` |
| L10. A fixed name that was taken | Fixed: the person chooses another, and the notice says so. | 1; `portal-invites` |
| L11. Browsers inside chat applications | Fixed: a sentence on the page. | 1 |
| L12. The VPN rule | Not changed. See "Accepted limits". | 3 |

The reviewer also remarked that approval of accounts, which the owner asked for, came only in S8. It is in S1 now. The removal of e-mail addresses moved from S8 to S7, which first stores one.

## Accepted limits

What this design does not prevent, and why we accept it.

- **Many addresses can keep new browsers from signing in.** 20 IPv4 addresses or 5 IPv6 `/48` networks at once can use up the sign-ins of strangers for as long as they go on. A stranger with an account and a stranger without one look the same until the exchange is made, and each exchange costs the provider and Axis a call. Those who are signed in, those whose browser is remembered, and those who hold a link are not affected. An administrator can help anyone else with a new way in. The password login of today has the same limit, at 12 addresses.
- **A leaked link lets a stranger in, once, and a program can be that stranger.** The link is the credential. One use, an early end, a notice, and approval of accounts bound it. Attestation of passkeys would shut out honest devices and would not stop a person with a real one.
- **A sign-in at a provider can pass without a question** when the provider cannot be asked for a fresh login and the account has no passkey. The person's other sessions then end when a way is added, and a notice is raised. Refusing would mean that an account with Google alone could never get a second way.
- **A held portal acts for whoever uses it meanwhile.** The browser talks to nobody else. The design bounds what it reaches and how it is cleaned up after.
- **Signing in with a provider depends on the VPN** when Axis's outbound traffic is bound to one (L12). The person's own browser visits the provider directly, so the VPN hides nothing about the person. We keep the one rule all the same: an exception for a kind of traffic is where an address leaks, and an administrator who binds traffic to the VPN has asked for it to stop when the VPN does. Passkeys, passwords and sessions go on.
- **The username rules refuse some harmless names**, such as `rooter`. A list of exceptions would be longer than its use.
- **A guest can learn that a name is refused**, 20 times a day for one invite, and not why.
- **Flows, trials and tickets are lost when the daemon restarts.** They live for 10 minutes, and the person presses the button again.

## Found in the existing portal while writing this

1. **"End portal sessions" does not move the account's epoch** (`handle_end_portal_sessions()` calls `axis_session_store_revoke_kind()` alone). The review confirmed it with a test that fails: a login that is being checked at that moment still gets a session, and the browser stays remembered. The rows are deleted later by a thread, so a daemon that is killed first brings the sessions back. *Today this is minor:* disabling, a new password and a change of role do move the epoch, and someone who knows the password can log in again anyway. *With this change it would be serious,* because signing out everywhere is then the answer to a stolen phone. S0 repairs it: one transaction moves the epoch and deletes the account's portal rows, and `apply_new_epoch()` follows with no session kept.
2. **The switches of automatic approval are not always off for a new account.** The specification's scenario "Created by an administrator" says that both are off. Since `requests.new_auto_*` they follow the installation's setting, and there are three. The code does what its settings say; the document is out of date. S0 corrects the scenario before the archive.
3. **The requirements of the portal are not in `openspec/specs/portal/`**, which holds one requirement of another change. `add-request-portal` is not archived, and tasks 1.90, 2.90, 3.90 and 4.90 are open: the reviews were made, and the readings of their fixes were not. S0 archives the change and carries those four readings over to S9 of this one.
4. **`clients/portal/axis-portal-app.h` says that the portal writes no file.** Since then it has optional log files. S0 corrects the comment. The path of an invite must be hidden in those files, which the portal does not do for any path today; no path of today is secret, so nothing leaks now. S1 does that.
5. **`openspec/project.md` still says** under "The portal API" that no program speaks to it but the tests, and that nobody has reviewed it. Two other places in the same file say otherwise. S0 corrects it.

## Open questions for the owner

S0 and S2a wait for none of these.

1. **Which host name does the portal keep for good?** *Waits for it:* S6 (passkeys).
   - Recommended: a name of its own on a domain that you will keep, such as `requests.example.org`, decided before the first passkey.
   - If it changes later, every passkey is lost and each person with nothing else needs a new way in. Provider sign-ins only need new return addresses.
   - If you do not want to decide now, passkeys wait and the providers go first.
2. **May an invite be used by whoever holds the link, or only by the invited address?** *Waits for it:* S1, which builds the invite.
   - Recommended: whoever holds the link.
   - If so, a leaked link lets one stranger in as a requester. You get a notice and can delete them, and you can ask for approval of the account.
   - If the address must match, Axis has to ask the providers for addresses. Apple's hidden addresses, Discord, passkeys and passwords cannot be used with such an invite, and the traps of section 2 come back.
3. **Does "requests go straight through" include a whole long series?** *Waits for it:* nothing to build; the answer is wanted before you switch S1 on.
   - Recommended: keep today's cap of three seasons in one automatic approval. A longer request waits for you.
   - If you want more to go through, raise two settings together: the seasons in one automatic approval, and the person's weekly limit, which is five seasons and refuses a longer request whatever the first setting says. One press can then fetch ten seasons.
4. **Should invited people see who asked for a title?** *Waits for it:* nothing to build; the answer is wanted before you switch S1 on.
   - Recommended: switch it off when you invite people who do not know each other. It is on today, for a household.
   - If on, the join page tells people so.
   - If off, a title only says that it was asked for. The switch exists, and this change does not alter its default.

## To verify before building

The first task of a slice runs its experiments and writes the results here. A slice does not start before that.

| # | Open point | The experiment that settles it | Must not start before |
|---|---|---|---|
| V2 | A page that answers a form post can lead to another site by a `Refresh` header or a link while `form-action` is `'self'`. The [text of CSP 3](https://www.w3.org/TR/CSP3/) says so by implication, and no source says it of `Refresh`. | Two https test hosts. Host A serves a form under the portal's policy. Its post answers 200 with a `Lax` and a `Strict` cookie and `Refresh: 0; url=https://<host B>/`. Host B redirects back to host A. Do it in Chrome, Firefox and Safari, on a computer and on a phone. It passes if the browser arrives at B without a press, and comes back with the `Lax` cookie and without the `Strict` one (this also shows V1 by hand). If `Refresh` is held back, the page keeps its link alone, which the same run tests. | S2a |
| V4 | Apple and Microsoft honor PKCE. Their metadata does not mention it. | With a real client, run a sign-in with a `code_challenge`, and send a *wrong* verifier to the token endpoint. An error means that PKCE holds. A token means that it is ignored: then the design relies on the nonce there, and the provider's table says so. Run it once more with the right verifier, to see that it does no harm. | S3 for Microsoft, S4 for Apple |
| V5 | Google's `iss` has the form with `https://` in the code flow. Google's [page](https://developers.google.com/identity/openid-connect/openid-connect) names both forms. | Run one code flow with a real client and read the `iss` of the ID token. If it is the short form, accept exactly these two texts for Google and store the long one for both, so that nobody gets two identities. | S3 |
| V10 | Apple's ID token carries the nonce with `response_mode=query` and no scope. The mode itself is documented. | Run one code flow with a real Services ID, and look for `nonce` and `sub` in the token. If the nonce is missing or `query` is refused, build the return for a cross-site post (section 3). | S4 |
| V12 | An ordinary Discord client gets an ID token. | Ask for `openid identify` with an ordinary client, and look for `id_token` in the answer, its `nonce` and its `sub`. | None. S5 works without one. |
| V18 | The largest passkey answer fits in 16 KiB of JSON and in a form field of the portal, which holds 4,096 characters. | Build the authenticator data with a 2,048-bit key and a credential id of 1,023 bytes in a unit test, and measure each field and the body. Then measure a real Windows Hello registration. | S6 |
| V23 | Google and Microsoft can be asked for a fresh login, and prove it. OpenID Connect obliges a provider that is sent `max_age` to return `auth_time`. Microsoft lists the claim. Google gives it only when it is asked for in the `claims` parameter and enabled in its settings. Nothing was found for Apple. | Sign in at the provider, wait 15 minutes, and run a flow with `max_age=0` (for Google also with the `claims` parameter). It passes if the person is asked to log in *and* `auth_time` is the time of that login. Where it does not pass, the provider counts as weak. | S3 |
| V24 | Microsoft's `iat` is the time when the token was made, and not the time of the login there. | In the same run, sign in at Microsoft, wait 15 minutes, run a flow that asks no question, and compare `iat` with the clock. If it is the login's time, the age of `iat` is not checked for Microsoft. | S3 |

## Checked facts

What the security review found for the other points, on 2026-12-29. "By the text" means that a source says it and that no browser or provider was tried.

| # | Result | Source |
|---|---|---|
| V1 | Confirmed by the text. A `Lax` cookie is sent on a top-level navigation with a safe method, judged at the current hop, so also after a cross-site post that is redirected to a GET. A `Strict` one is not. V2's experiment shows it by hand. | [RFC 6265bis, draft 22](https://www.ietf.org/archive/id/draft-ietf-httpbis-rfc6265bis-22.txt), 5.6.7.1 |
| V3 | Settled. Google's and Discord's metadata promise `iss` in the answer. Microsoft's and Apple's do not name it. | [RFC 9207](https://www.rfc-editor.org/rfc/rfc9207.txt); the four discovery documents, linked in section 3 |
| V4 | Settled but for PKCE (above): all four sign with RS256; Apple takes `client_secret_post` only. | The same documents |
| V6 | **Was wrong.** "Testing" does not keep anybody out of an app that asks only for basic scopes. | [Google Cloud help](https://support.google.com/cloud/answer/15549945) |
| V7 | Confirmed. | [Discovery document of `consumers`](https://login.microsoftonline.com/consumers/v2.0/.well-known/openid-configuration) |
| V8 | Confirmed: "a pairwise identifier and is unique to an application ID". | [Claims reference](https://learn.microsoft.com/en-us/entra/identity-platform/id-token-claims-reference) |
| V9 | Confirmed from a sister page: ES256, at most 15,777,000 seconds. The page for Sign in with Apple itself could not be opened. V10's experiment also shows it. | [Apple](https://developer.apple.com/documentation/accountorganizationaldatasharing/creating-a-client-secret) |
| V11 | Confirmed. New: a move to another developer team changes every subject. | [Apple](https://developer.apple.com/documentation/signinwithapple/transferring-your-apps-and-users-to-another-team) |
| V12 | **Was partly wrong.** Discord honors PKCE with S256, and publishes an OpenID Connect discovery document. Only the ID token is open (above). | [Discord OAuth2](https://docs.discord.com/developers/topics/oauth2) |
| V13 | Confirmed in substance, by Chromium and not by Microsoft. | [Chromium](https://chromium.googlesource.com/chromium/src/+/main/content/browser/webauth/pub_key_cred_params.md) |
| V14 | Confirmed: Chrome 85, Safari 16, Firefox 119. Android's web view has no WebAuthn at all. | [MDN data](https://github.com/mdn/browser-compat-data/blob/main/api/AuthenticatorAttestationResponse.json) |
| V15 | **Was incomplete.** The key has one canonical form: uncompressed points with 32-byte coordinates for ES256, the fewest bytes for the RSA numbers. When the flag ED is set, a map of extensions follows it. | [WebAuthn 3](https://www.w3.org/TR/webauthn-3/), 5.8.5, 6.1 and 6.5.1; [RFC 8230](https://www.rfc-editor.org/rfc/rfc8230.txt), section 4 |
| V16 | Confirmed: the versions are in section 9. | [packages.debian.org](https://packages.debian.org/source/trixie/libjwt) |
| V17 | Supported. The FSF's page refused the reviewer's request. That the result carries over to the AGPL is a reading of the licenses and not legal advice. | [Apache Foundation](https://www.apache.org/licenses/GPL-compatibility.html) |
| V19 | Confirmed for the refusal of embedded web views. | [Google policies](https://developers.google.com/identity/protocols/oauth2/policies) |
| V20 | Confirmed. | [Apple](https://developer.apple.com/documentation/xcode/supporting-associated-domains), [Android](https://developer.android.com/identity/credential-manager/prerequisites) |
| V21 | **Was partly wrong.** The App Store asks for an equally private option, not for Apple's own button. | [App Review Guidelines](https://developer.apple.com/app-store/review/guidelines/), 4.8 and 5.1.1 (v) |
| V22 | Confirmed. | [RFC 6265bis, draft 22](https://www.ietf.org/archive/id/draft-ietf-httpbis-rfc6265bis-22.txt), 5.6; [nginx](https://nginx.org/en/docs/http/ngx_http_core_module.html#large_client_header_buffers); [Traefik](https://doc.traefik.io/traefik/routing/entrypoints/) |
