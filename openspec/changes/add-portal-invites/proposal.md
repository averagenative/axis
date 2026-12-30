# Invite people to the request portal, and let them sign in without a password

## Why

The request portal works for a household whose administrator types a username and a password for each person and passes both on. The owner wants to invite friends and family with a link, and wants them to sign in with an account they have already (Google, Apple, Discord, Microsoft, or a provider of the administrator's own) or with a passkey, not with one more password. A password can be guessed, reused and typed into the wrong page, and somebody has to deal with the failed attempts. A phone app is intended later, so the accounts and the sign-in must be ones that an app can use too.

This is the part of Axis that faces the internet. The security design is the point of this change, as it was the point of `add-request-portal`.

## What this change reverses

The proposal of `add-request-portal` says: "No self-registration, no account import, no single sign-on, no login by a proxy's header and no login without a password. An administrator creates each requester. Invitations are not planned." This change reverses parts of that on purpose. `design.md`, "What is reversed, and why", takes each decision in turn. In short:

| Then | Now |
|---|---|
| An administrator creates each requester. | An administrator can also invite a person, who makes the account by using the invite. Nobody else can: there is still no open sign-up. |
| No single sign-on. | Sign-in by OpenID Connect or OAuth 2, for an identity that is bound to an account. An unknown identity opens nothing. |
| No login without a password. | A passkey or a provider's identity is enough. An account can have no password. |
| Approval is required by default. | It is not, for a person who joins by invite. Quotas, the cap on seasons and the daily ceilings still hold. |
| The portal's pages have no script. | One script of at most 4 KiB, for passkeys, on the three pages that need it. |

These stay as they are: no account import, no login by a proxy's header, no login of an administrator or an ordinary user at the portal, and no text typed by a requester in a request.

## What Changes

- **Invites.** On a new page, an administrator makes an invite, copies its link or has Axis mail it, sees who joined by it, and revokes it. An invite is for one person and seven days unless the administrator says otherwise. Opening the link changes nothing: an account exists only after the person has completed a sign-in.
- **Sign-in ways.** An account can have several: Google, Apple, Discord, Microsoft, one generic OpenID Connect provider, and passkeys. An identity is the provider's issuer and its subject. Axis asks no provider for an e-mail address, a name or a picture, and never compares e-mail addresses.
- **No password by default.** A person who joins by invite sets no password, unless an administrator switches that fallback on. Requesters who have a password keep it and it keeps working.
- **Requests go straight through.** The requests of a person who joins by invite are approved automatically within the limits. Settings, and each invite, can ask for approval of the account, of the requests, or both.
- **A way back in.** For a person who has lost their only way to sign in, an administrator makes a link that adds a new one to the same account.
- **A way to clean up.** Taking a way or a provider away ends every session of the accounts concerned and shows what was added through it. After a break-in at the portal, one page removes what was left behind. It comes with the first slice in which a provider can be switched on.
- **The daemon does the work.** The daemon holds the providers' secrets, talks to the providers and decides. The portal still holds no secret but its token and still has no route to the internet. It is told one more value, the key by which it refuses made-up links, which opens nothing.

Nothing changes on an installation until an administrator switches joining by invite on.

## What stays out

- Open sign-up, a waiting list, and "ask for an invite".
- Invites made by requesters.
- An invite for an administrator or an ordinary user. An invite makes a requester.
- Sign-in with a provider or a passkey at Axis's own interface.
- SAML, and more than one generic provider.
- Anything read from a provider but the identity: no e-mail address, name, picture, contacts or groups.
- The phone app and the interface it needs. `design.md` says how it signs in, so that nothing here stands in its way.

## Capabilities

### New Capabilities

- `portal-invites`: what an invite is, how it is made, mailed, used, revoked and forgotten, and the approval of new accounts.
- `portal-sign-in`: the ways to sign in, the bond between an identity and an account, the flows with providers, passkeys, the password fallback, and signing out everywhere.

### Modified Capabilities

- `portal`: the closed list of operations grows from eleven to twenty, the portal gets the pages to join, to sign in and to manage one's sign-in ways, and joining and signing in get budgets of their own.
- `web-auth`: an account that has no password, and a requester who joined by invite.
- `requests`: which requests of an invited person are approved automatically.
- `attention`: notices for a person who joined, a way that was added, an account that waits, an invite that could not be mailed, and a provider that refuses Axis.
- `outbound-binding`: the connections to providers.
- `deployment`: what the guides must say until the review has passed, and the provider secrets as files.

The requirements of the capability `portal`, and the requester role in `web-auth`, are still in the change `add-request-portal`, which is not archived. The first slice, S0, archives that change. S0 also repairs a fault of the portal as it runs today: "End portal sessions" misses a login that is under way and leaves browsers remembered. It can be built and merged before the rest of this change is decided.

## Impact

- **Database.** Migrations add the tables for invites, their uses, identities and passkeys, let the password of a requester be absent, and add columns to `app_user` and `web_session`. Each comes with the slice that needs it. Rows that exist are not changed.
- **Daemon.** New code in `src/signin/` (flows, tokens, keys, passkeys) and `src/requests/` (invites), nine new operations in `src/api/axis-portal-*`, new pages under **Request portal**, and a new kind of outbound traffic.
- **Portal.** New pages and one script in `clients/portal/`. No new library and no new secret.
- **One new direct dependency of `axisd`:** OpenSSL's `libcrypto`, which its process already loads through the PostgreSQL client library. No JWT library and no CBOR library (`design.md`, section 9).
- **A convention gets its one exception.** The project has no hand-written frontend JavaScript. WebAuthn cannot be used without some. `openspec/project.md` records the exception, and a test holds its size and its place.
- **Mail.** The mail server's settings move from the Books module to a place of their own, so that invites can be mailed while Books is off.
- **Review.** A security review of this design was made on 2026-12-29 by an automated reviewer, and `design.md`, "Review of 2026-12-30", answers each finding. Every slice is reviewed by someone who did not write it. The last slice is an independent security review of the whole. Until it has passed, the pages and the guides say that joining by invite is not reviewed for the internet.
