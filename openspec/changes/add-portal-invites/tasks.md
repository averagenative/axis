# Tasks: invites and sign-in ways for the request portal

Every new scenario in the spec deltas has a task for its test. The paths are the plan's: a task names another when it is built. See each test of a security check fail once with the check switched off. The four gates pass on GitHub for the final code of each slice. The scenarios of `add-request-portal` that the modified requirements keep must still pass.

Test programs: `tests/test-portal-invites.c` and `tests/test-signin.c` (the model and the flows, with a database and a stand-in provider), `tests/test-signin-unit.c` (the readers and checks, without a database), `tests/test-web-portal-invites.c` (the engine's pages), and the portal's three programs of today (`tests/test-portal-api.c`, `tests/test-portal.c`, `tests/test-portal-process.c`).

Before S1: archive `add-request-portal`, whose requirements this change modifies.

## 1. S1: accounts without a password, and invites

Build:

- [ ] 1.1 `portal.public_url` (an https origin with no path), `portal.name`, `portal.joining`, `portal.invite_days`, `portal.invite_requests_wait`, `portal.invite_passwords`, `portal.password_login`, with their checks.
- [ ] 1.2 Migration: `app_user.password_hash` may be NULL for a requester only, `portal_invite`, `portal_invite_use`. Tested in `tests/test-db-migrate.c` on a database with accounts.
- [ ] 1.3 "Sign out everywhere": the epoch and the sessions in one transaction, in place of `axis_session_store_revoke_kind()` on the Users page.
- [ ] 1.4 `src/requests/axis-invites.c`: making, looking, the transaction that spends an invite, revoking, one answer for all that cannot be used.
- [ ] 1.5 The names: the form, the fixed list, the comparison without separators.
- [ ] 1.6 `invite_look`, `join_password`, `password_set`, `logout_all` in `src/api/axis-portal-*`, and `sign_in` in `hello`. The list of operations in every test and comment says how many there are.
- [ ] 1.7 The portal: `/join/<secret>`, `/join`, `/account` with "Sign out everywhere", the invite's cookie, the hidden path in `access.log`.
- [ ] 1.8 The pages: **Invites**, the ways and the invite on the Users page, the confirmations, by the action-rows rule.
- [ ] 1.9 Fuzz targets: `fuzz-portal-body` and `fuzz-portal-form` reach the new members and the join form.
- [ ] 1.10 `check-portal-review.py` learns the second statement ("joining by invite is not reviewed").

Tests, `portal-invites` specification:

- [ ] 1.20 `/portal/invites/joining/off-by-default`: Off by default.
- [ ] 1.21 `/portal/invites/joining/always-a-requester`: Always a requester.
- [ ] 1.22 `/web/portal-invites/make/the-defaults`: The defaults.
- [ ] 1.23 `/web/portal-invites/make/several-uses`: Several uses.
- [ ] 1.24 `/web/portal-invites/make/not-for-a-requester`: Not for a requester.
- [ ] 1.25 `/portal/invites/secret/stored-as-a-hash`: Stored as a hash.
- [ ] 1.26 `/portal/invites/secret/shown-once`: Shown once.
- [ ] 1.27 `/portal/invites/secret/a-forged-host`: A forged Host.
- [ ] 1.28 `/portal/invites/secret/not-in-the-portals-log`: Not in the portal's log.
- [ ] 1.29 `/portal/invites/secret/not-left-in-the-address`: Not left in the address.
- [ ] 1.30 `/portal/join/open/a-mail-scanner`: A mail scanner.
- [ ] 1.31 `/portal/join/open/a-chat-preview`: A chat preview.
- [ ] 1.32 `/portal/join/open/a-post-without-the-forms-token`: A post without the form's token.
- [ ] 1.33 `/portal/invites/use/two-at-once`: Two at once.
- [ ] 1.34 `/portal/invites/use/a-failure-in-between`: A failure in between.
- [ ] 1.35 `/portal/invites/use/signed-in-as-someone`: Signed in as someone.
- [ ] 1.36 `/portal/invites/one-answer/the-same-page`: The same page.
- [ ] 1.37 `/portal/invites/one-answer/guessing`: Guessing.
- [ ] 1.38 `/portal/invites/name/one-sentence-for-every-refusal`: One sentence for every refusal.
- [ ] 1.39 `/portal/invites/name/names-tried-with-a-password`: Names tried with a password.
- [ ] 1.40 `/portal/invites/name/a-fixed-name`: A fixed name.
- [ ] 1.41 `/portal/invites/approval/live-at-once`: Live at once.
- [ ] 1.42 `/web/portal-invites/pages/who-joined-by-which`: Who joined by which.
- [ ] 1.43 `/web/portal-invites/pages/revoking-keeps-the-accounts`: Revoking keeps the accounts.
- [ ] 1.44 `/web/portal-invites/pages/deleted-and-back-again`: Deleted and back again.
- [ ] 1.45 `/portal/invites/kept/told-before-joining`: Told before joining.

Tests, `portal-sign-in` specification:

- [ ] 1.46 `/signin/password/off-by-default`: Off by default.
- [ ] 1.47 `/signin/password/the-fallback-is-on`: The fallback is on.
- [ ] 1.48 `/signin/password/off-and-on-again`: Off and on again.
- [ ] 1.49 `/signin/everywhere/by-an-administrator`: By an administrator.
- [ ] 1.50 `/signin/everywhere/a-remembered-browser`: A remembered browser.

Tests, `portal` specification:

- [ ] 1.51 `/portal/api/hello-sign-in/a-portal-from-before`: A portal from before.
- [ ] 1.52 `/portal/api/hello-sign-in/a-daemon-from-before`: A daemon from before.
- [ ] 1.53 `/portal/api/login/an-account-without-a-password`: An account without a password.
- [ ] 1.54 `/portal/api/login/passwords-switched-off`: Passwords switched off.

Tests, `web-auth` specification:

- [ ] 1.55 `/web/auth/no-password/an-administrator-always-has-a-password`: An administrator always has a password.
- [ ] 1.56 `/web/auth/no-password/at-the-engines-login`: At the engine's login.

Tests, `requests` specification:

- [ ] 1.57 `/requests/invited/straight-through`: Straight through.
- [ ] 1.58 `/requests/invited/approval-by-the-invite`: Approval by the invite.
- [ ] 1.59 `/requests/invited/approval-by-the-setting`: Approval by the setting.
- [ ] 1.60 `/requests/invited/the-limits-hold`: The limits hold.
- [ ] 1.61 `/requests/invited/accounts-that-an-administrator-makes`: Accounts that an administrator makes.

Tests, `attention` specification:

- [ ] 1.62 `/attention/portal/someone-joined`: Someone joined.

Tests, `deployment` specification:

- [ ] 1.63 `tests/tools/check-portal-review.py`, with its self-test: Before the review.

Documentation:

- [ ] 1.64 `docs/20-let-other-people-ask-for-titles.md`: invite a person, what they see, revoke, approval of requests. `docs/12-themes-and-accounts.md`: an account without a password, sign out everywhere.
- [ ] 1.65 `docs/13-run-behind-a-reverse-proxy.md` and the Traefik example: keep the path of an invite out of the proxy's log.
- [ ] 1.66 The known limits of the slice in `openspec/project.md`, and its stale sentences under "The portal API".

Review:

- [ ] 1.90 Independent review of S1: the transaction, the one answer, that a GET changes nothing, the names, the operations that need no proof. Record it in `design.md`; fix each finding with a test.

## 2. S2: the flow, the generic provider, and the ways of an account

Build:

- [ ] 2.1 Verify V1, V2, V3, V16, V17 and V22 first, and write the results into `design.md`.
- [ ] 2.2 `libcrypto` in `config.mk` and the build image for `axisd` alone; `check-portal-link.sh` and `check-worker-link.sh` refuse it. `docs/CONTRIBUTING-dependencies.md` names it.
- [ ] 2.3 Migration: `account_identity`, `web_session.way`.
- [ ] 2.4 `src/signin/`: the sealed flow, the reader of a JWS and its checks, the reader of a key set, the discovery document, the token answer, the key cache.
- [ ] 2.5 The one form post of `src/core/axis-http.c` for a token endpoint, and the traffic kind "sign-in".
- [ ] 2.6 The exchange on threads of its own, its budgets and its queue.
- [ ] 2.7 `flow_start`, `flow_finish`, `join_name`, `ways`, `way_remove`.
- [ ] 2.8 The portal: the page that goes on to the provider, `/login/return/<provider>`, the flow's cookie with the mark of a remembered browser, the second seal of the device cookie, the ways on `/account`.
- [ ] 2.9 The page **Sign-in ways** with the generic provider, its trial, and the confirmation of its hosts. Secrets from files.
- [ ] 2.10 **Send a new way in**, with or without the old ways.
- [ ] 2.11 A stand-in provider for the tests (`tests/axis-test-oidc.c`), with keys made for each run.
- [ ] 2.12 Fuzz targets: `fuzz-signin-jws`, `fuzz-signin-jwks`, `fuzz-signin-discovery`, `fuzz-signin-token-answer`, `fuzz-signin-flow` (the opened content), and the return query in `fuzz-portal-form`.

Tests, `portal-invites` specification:

- [ ] 2.20 `/portal/invites/joining/no-invite-no-account`: No invite, no account.
- [ ] 2.21 `/portal/invites/use/joining`: Joining.
- [ ] 2.22 `/portal/invites/use/abandoned-at-the-provider`: Abandoned at the provider.
- [ ] 2.23 `/portal/invites/use/already-a-member`: Already a member.
- [ ] 2.24 `/portal/invites/one-answer/revoked-during-the-sign-in`: Revoked during the sign-in.
- [ ] 2.25 `/portal/invites/name/not-before-the-sign-in`: Not before the sign-in.
- [ ] 2.26 `/portal/invites/name/five-tries`: Five tries.
- [ ] 2.27 `/portal/invites/way-in/a-lost-phone`: A lost phone.
- [ ] 2.28 `/portal/invites/way-in/the-old-ways-go`: The old ways go.
- [ ] 2.29 `/portal/invites/way-in/a-disabled-account`: A disabled account.
- [ ] 2.30 `/portal/invites/way-in/an-identity-of-someone-else`: An identity of someone else.

Tests, `portal-sign-in` specification:

- [ ] 2.31 `/signin/settings/only-what-is-on`: Only what is on.
- [ ] 2.32 `/signin/settings/a-secret-stays-with-the-daemon`: A secret stays with the daemon.
- [ ] 2.33 `/signin/settings/a-trial`: A trial.
- [ ] 2.34 `/signin/settings/a-provider-is-switched-off`: A provider is switched off.
- [ ] 2.35 `/signin/identity/the-same-address-at-two-providers`: The same address at two providers.
- [ ] 2.36 `/signin/identity/claims-that-were-not-asked-for`: Claims that were not asked for.
- [ ] 2.37 `/signin/identity/the-same-subject-at-two-issuers`: The same subject at two issuers.
- [ ] 2.38 `/signin/flow/an-attackers-return-address`: An attacker's return address.
- [ ] 2.39 `/signin/flow/used-twice`: Used twice.
- [ ] 2.40 `/signin/flow/too-late`: Too late.
- [ ] 2.41 `/signin/flow/a-changed-cookie`: A changed cookie.
- [ ] 2.42 `/signin/flow/another-providers-return-address`: Another provider's return address.
- [ ] 2.43 `/signin/flow/a-session-planted-before`: A session planted before.
- [ ] 2.44 `/signin/flow/begun-and-never-finished`: Begun and never finished.
- [ ] 2.45 `/signin/flow/where-it-leads`: Where it leads.
- [ ] 2.46 `/signin/token/each-check-by-itself`: Each check by itself.
- [ ] 2.47 `/signin/token/algorithms-that-are-not-allowed`: Algorithms that are not allowed.
- [ ] 2.48 `/signin/token/a-key-inside-the-token`: A key inside the token.
- [ ] 2.49 `/signin/token/a-clock-that-is-wrong`: A clock that is wrong.
- [ ] 2.50 `/signin/keys/another-issuer-in-the-document`: Another issuer in the document.
- [ ] 2.51 `/signin/keys/an-endpoint-moves`: An endpoint moves.
- [ ] 2.52 `/signin/keys/a-new-key`: A new key.
- [ ] 2.53 `/signin/keys/made-up-keys`: Made-up keys.
- [ ] 2.54 `/signin/keys/a-redirect`: A redirect.
- [ ] 2.55 `/signin/unknown/unknown-and-disabled`: Unknown and disabled.
- [ ] 2.56 `/signin/ways/an-old-session`: An old session.
- [ ] 2.57 `/signin/ways/confirmed-as-someone-else`: Confirmed as someone else.
- [ ] 2.58 `/signin/ways/an-attackers-identity`: An attacker's identity.
- [ ] 2.59 `/signin/ways/the-last-way`: The last way.
- [ ] 2.60 `/signin/ways/bound-elsewhere`: Bound elsewhere.
- [ ] 2.61 `/signin/everywhere/a-sign-in-that-was-under-way`: A sign-in that was under way.
- [ ] 2.62 `/signin/limits/a-flood-of-bad-codes`: A flood of bad codes.
- [ ] 2.63 `/signin/limits/a-slow-provider`: A slow provider.
- [ ] 2.64 `/web/portal-break-in/nothing-secret-in-the-audit-log`: Nothing secret in the audit log.

Tests, `portal` specification:

- [ ] 2.65 `/portal/process/not-a-way-to-a-provider`: Not a way to a provider.

Tests, `web-auth` specification:

- [ ] 2.66 `/web/auth/no-password/a-provider-identity-opens-no-page-of-the-engine`: A provider identity opens no page of the engine.

Tests, `attention` specification:

- [ ] 2.67 `/attention/portal/a-provider-refuses-axis`: A provider refuses Axis.

Tests, `outbound-binding` specification:

- [ ] 2.68 `/outbound/sign-in/the-interface-is-down`: The interface is down.
- [ ] 2.69 `/outbound/sign-in/a-provider-at-home`: A provider at home.

Tests, `deployment` specification:

- [ ] 2.70 the `traefik` part of `tests/check-examples.sh`: A sign-in with the example's networks.
- [ ] 2.71 `tests/check-examples.sh`: The portal's environment.

Documentation:

- [ ] 2.72 A guide page "Let people sign in without a password", linked from the docs index, with the generic provider, "I lost my only way in", and what a person sees. `docs/22-send-axis-traffic-through-a-vpn.md`: the new kind of traffic. `docs/23-troubleshoot-by-symptom.md`: a wrong clock, a wrong return address.
- [ ] 2.73 The deployment guide's "If the portal is taken over", with the additions of section 7.
- [ ] 2.74 The known limits of the slice.

Review:

- [ ] 2.90 Independent review of S2: every check of the token by switching it off, the binding to the browser, linking and confirming, fixation, the budgets, where a secret can go. Record it in `design.md`; fix each finding with a test.

## 3. S3: Google and Microsoft

Build:

- [ ] 3.1 Verify V4, V5, V6, V7 and V8 first, and write the results into `design.md`.
- [ ] 3.2 The two providers' constants, cards and links (and their hosts in `NAMED_HOSTS` of `tests/tools/made_up.py`), and the tenant choice of Microsoft with its warning about a new client.
- [ ] 3.3 Run the trial and a join by hand against each, and write into the guide what was run.

Tests, `portal-sign-in` specification:

- [ ] 3.20 `/signin/settings/every-tenant-is-refused`: Every tenant is refused.

Tests, `outbound-binding` specification:

- [ ] 3.21 `/outbound/sign-in/a-named-provider-at-a-private-address`: A named provider at a private address.

Documentation:

- [ ] 3.22 The guide's steps for Google and Microsoft, with the links to where each client is made.

Review:

- [ ] 3.90 Independent review of S3: the issuers, the tenant choice, that no token of another client or tenant passes. Record it in `design.md`; fix each finding with a test.

## 4. S4: Apple

Build:

- [ ] 4.1 Verify V9, V10 and V11 first, and write the results into `design.md`. If V10 is wrong, build the return path for a cross-site post as section 3 describes, with scenarios of its own in the specification.
- [ ] 4.2 Apple's constants, with its host in `NAMED_HOSTS`. The signed client secret, made for each exchange; the key as a secret setting and from a file.
- [ ] 4.3 `/signin/apple/client-secret`: the header, the claims, the signature and the 5 minutes, and that a wrong key is refused when it is saved.
- [ ] 4.4 `/signin/apple/return`: a return without the flow's cookie signs nobody in.
- [ ] 4.5 Run the trial and a join by hand, and write into the guide what was run.

Documentation:

- [ ] 4.10 The guide's steps for Apple, with the cost of a developer account in the first line.

Review:

- [ ] 4.90 Independent review of S4: the signing, the key at rest, the return. Record it in `design.md`; fix each finding with a test.

## 5. S5: Discord

Build:

- [ ] 5.1 Verify V12 first, and write the result into `design.md`. If Discord offers OpenID Connect with an ID token, use it in place of this slice's own way.
- [ ] 5.2 Discord's constants, with its host in `NAMED_HOSTS`. The exchange, the one question for the user, the revocation.
- [ ] 5.3 Fuzz target: `fuzz-signin-discord-user`.
- [ ] 5.4 Run the trial and a join by hand, and write into the guide what was run.

Tests, `portal-sign-in` specification:

- [ ] 5.20 `/signin/discord/signing-in-with-discord`: Signing in with Discord.
- [ ] 5.21 `/signin/discord/a-token-from-outside`: A token from outside.

Documentation:

- [ ] 5.22 The guide's steps for Discord.

Review:

- [ ] 5.90 Independent review of S5: a sign-in without an ID token, what is done with the access token. Record it in `design.md`; fix each finding with a test.

## 6. S6: passkeys

Build:

- [ ] 6.1 Verify V13, V14, V15 and V18 first, and write the results into `design.md`.
- [ ] 6.2 Migration: `account_passkey`, `app_user.passkey_handle`.
- [ ] 6.3 The reader of the client data and of the authenticator data with its two templates; the checks of both ceremonies.
- [ ] 6.4 `clients/portal/passkey.js`, its place in the binary, the policy of the three pages, and the check of its size and words.
- [ ] 6.5 The exception for this script in the conventions of `openspec/project.md`, `openspec/config.yaml` and `docs/AGENTS-contributing.md`.
- [ ] 6.6 The passkeys on `/account` with labels, and the warning when the host changes.
- [ ] 6.7 Fuzz targets: `fuzz-signin-client-data`, `fuzz-signin-authenticator-data`.
- [ ] 6.8 By hand: join, sign in and add a second passkey on an iPhone, an Android phone, Windows Hello and a security key, and write into the guide what was run.

Tests, `portal-sign-in` specification:

- [ ] 6.20 `/signin/unknown/the-passkey-page-names-nobody`: The passkey page names nobody.
- [ ] 6.21 `/signin/passkey/joining-and-signing-in`: Joining and signing in.
- [ ] 6.22 `/signin/passkey/each-check-by-itself`: Each check by itself.
- [ ] 6.23 `/signin/passkey/a-challenge-used-twice`: A challenge used twice.
- [ ] 6.24 `/signin/passkey/a-key-in-another-form`: A key in another form.
- [ ] 6.25 `/signin/passkey/the-counter-goes-backwards`: The counter goes backwards.
- [ ] 6.26 `/signin/passkey/the-host-changes`: The host changes.
- [ ] 6.27 `/portal/script/the-policies`: The policies.
- [ ] 6.28 `/portal/script/the-scripts-bounds`: The script's bounds.
- [ ] 6.29 `/portal/script/without-script`: Without script.
- [ ] 6.30 `/signin/ways/a-second-way`: A second way.

Tests, `web-auth` specification:

- [ ] 6.31 `/web/auth/requester/a-requester-without-a-password-given-another-role`: A requester without a password given another role.

Documentation:

- [ ] 6.32 The guide's part on passkeys: choose the host name first, add a second way.

Review:

- [ ] 6.90 Independent review of S6: both ceremonies, the script line by line, the policy on every page. Record it in `design.md`; fix each finding with a test.

## 7. S7: invites by e-mail

Build:

- [ ] 7.1 Migration and code: the mail server's settings move to `mail.*` with a page of their own; Books reads them from there; the variables for the password keep their names. The tests of Send to Kindle pass unchanged but for the names.
- [ ] 7.2 A plain-text message in `src/mail/axis-mail-message.c`.
- [ ] 7.3 The job that makes the secret after the recipient was accepted, the states of a mail, the limits from rows.
- [ ] 7.4 The address in the form of an invite, **Mail it again**, and the page's words.

Tests, `portal-invites` specification:

- [ ] 7.20 `/portal/invites/mail/what-the-mail-holds`: What the mail holds.
- [ ] 7.21 `/portal/invites/mail/not-in-the-queue`: Not in the queue.
- [ ] 7.22 `/portal/invites/mail/the-outcome-is-not-known`: The outcome is not known.
- [ ] 7.23 `/portal/invites/mail/a-name-that-ends-a-line`: A name that ends a line.
- [ ] 7.24 `/portal/invites/mail/the-days-limit`: The day's limit.

Tests, `attention` specification:

- [ ] 7.25 `/attention/portal/a-mail-that-was-refused`: A mail that was refused.

Documentation:

- [ ] 7.26 `docs/31-read-or-download-a-book.md` and the guide's part on invites: the page **Mail server**, the Gmail app password, bounces.

Review:

- [ ] 7.90 Independent review of S7: that nothing typed reaches a header, where the secret is at each moment, the limits. Record it in `design.md`; fix each finding with a test.

## 8. S8: approval of accounts, after a break-in, and what is kept

Build:

- [ ] 8.1 Migration: `app_user.approval`. `portal.invite_accounts_wait`.
- [ ] 8.2 What a waiting account can reach, decided in one place before every operation.
- [ ] 8.3 **After a break-in** on the page "Request portal".
- [ ] 8.4 The daily clean-up of addresses and old invites, and **Delete and forget the name**.
- [ ] 8.5 The list "People who can only sign in with a password", with a new way in for each.

Tests, `portal-invites` specification:

- [ ] 8.20 `/portal/invites/approval/it-waits`: It waits.
- [ ] 8.21 `/portal/invites/approval/switched-on-after-the-invite-was-made`: Switched on after the invite was made.
- [ ] 8.22 `/portal/invites/approval/turned-down`: Turned down.
- [ ] 8.23 `/portal/invites/kept/the-address-goes`: The address goes.
- [ ] 8.24 `/portal/invites/kept/deleted-and-forgotten`: Deleted and forgotten.

Tests, `portal-sign-in` specification:

- [ ] 8.25 `/web/portal-break-in/after-a-break-in`: After a break-in.

Tests, `attention` specification:

- [ ] 8.26 `/attention/portal/an-account-waits`: An account waits.

Documentation:

- [ ] 8.27 The guide: approval of accounts, "Move to invites only", "After a break-in", and what Axis keeps about a person.

Review:

- [ ] 8.90 Independent review of S8: what a waiting account reaches, what the break-in page misses. Record it in `design.md`; fix each finding with a test.

## 9. S9: the independent security review of the whole

The review:

- [ ] 9.1 A reading of the code of S1 to S8 by someone who wrote none of it, with the open readings 1.90 to 4.90 of `add-request-portal`.
- [ ] 9.2 A live attack with the portal's address and one invite: each line of the first five parts of section 7 of `design.md`.
- [ ] 9.3 A live attack with the portal's container and its token: each "can" and each "cannot" of "Someone who holds the portal".
- [ ] 9.4 Fix each finding with a test, and record the reviewer, the findings and what was left in `design.md`.
- [ ] 9.5 Change the statements of "not reviewed" to what was reviewed.

Tests, `deployment` specification:

- [ ] 9.20 `tests/tools/check-portal-review.py`, with its self-test: After the review.

Documentation:

- [ ] 9.21 The guides and the deployment guide after the review; every "not verified" that still stands.
