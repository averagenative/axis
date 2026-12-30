# Tasks: invites and sign-in ways for the request portal

Every new scenario in the spec deltas has a task for its test. The paths are the plan's: a task names another when it is built. See each test of a security check fail once with the check switched off. The four gates pass on GitHub for the final code of each slice. The scenarios of `add-request-portal` that the modified requirements keep must still pass.

Test programs: `tests/test-portal-invites.c` and `tests/test-signin.c` (the model and the flows, with a database and a stand-in provider), `tests/test-signin-unit.c` (the readers and checks, without a database), `tests/test-web-portal-invites.c` (the engine's pages), and the portal's three programs of today (`tests/test-portal-api.c`, `tests/test-portal.c`, `tests/test-portal-process.c`).

The order is S0, S1, S2a, S2b. After S2b, the slices S3 to S7 can come in any order, then S8 and S9. No slice may let an administrator switch on what a later slice protects (`design.md`, section 13).

## 0. S0: "End portal sessions" ends them all

This slice needs no decision of this change and is merged first, by itself.

Build:

- [ ] 0.1 Put the reviewer's failing test into `tests/test-portal-api.c`: the case `/portal/api/end-sessions/is-the-end` of the file `review-264-end-portal-sessions-test.diff`, which the review of this design left. See it fail before 0.2 for three reasons: the login that was under way, the browser that is still remembered, and the epoch that did not move.
- [ ] 0.2 A function of `src/web/axis-user-store.c` that, in one transaction, moves `app_user.auth_epoch` and deletes the account's portal rows of `web_session`, and returns the new epoch. `handle_end_portal_sessions()` (`src/web/axis-web-account.c`) calls it on a worker, then `apply_new_epoch()` with no session kept, and answers after that. No migration.
- [ ] 0.3 The comment above the handler, and the comment in `clients/portal/axis-portal-app.h` that says "It writes no file".
- [ ] 0.4 The specification of `add-request-portal`: the scenario of the Users page's button says that a login under way and remembered browsers end too, and "Created by an administrator" says that the switches start as `requests.new_auto_*` say.
- [ ] 0.5 `openspec/project.md`, "The portal API": the sentences that no program speaks to it but the tests and that nobody reviewed it.
- [ ] 0.6 `openspec archive add-request-portal`. Its open readings 1.90, 2.90, 3.90 and 4.90 go on as 9.1 here, and its open tests 1.15 and 2.80 as known limits. Then check that the changes that modify its requirements (`home-release-date`, `portal-post-redirect` and this one) still validate.

Tests, `portal-sign-in` specification:

- [ ] 0.10 `/signin/everywhere/by-an-administrator`: By an administrator.
- [ ] 0.11 `/portal/api/end-sessions/is-the-end`: A sign-in that was under way.
- [ ] 0.12 `/portal/api/end-sessions/is-the-end`, its second half: A remembered browser.
- [ ] 0.13 `/portal/api/end-sessions/killed-at-that-moment`: Killed at that moment.

Review:

- [ ] 0.90 Independent review of S0: the order of the database and the memory, and a daemon that is killed in between. Record it in `design.md`.

## 1. S1: accounts without a password, and invites

Waits for the owner's open question 2.

Build:

- [ ] 1.1 `portal.public_url` (an https origin with no path), `portal.name`, `portal.joining`, `portal.invite_days`, `portal.invite_requests_wait`, `portal.invite_accounts_wait`, `portal.invite_passwords`, `portal.password_login`, with their checks. The key of the check marks, made once as a secret setting.
- [ ] 1.2 Migration: `app_user.password_hash` may be NULL for a requester only, `password_set_at`, `password_used_at`, `approval`, `portal_invite` with the count of refused names, `portal_invite_use`. Tested in `tests/test-db-migrate.c` on a database with accounts.
- [ ] 1.3 "Sign out everywhere" as the button's new name, and the person's own with `logout_all`, on the function of S0.
- [ ] 1.4 `src/requests/axis-invites.c`: making, the check mark, looking, the transaction that spends an invite, revoking, one answer for all that cannot be used.
- [ ] 1.5 The names: the form, the reserved words by how a name begins, the comparison without separators, 5 an hour and 20 a day for an invite, counted in its row.
- [ ] 1.6 `invite_look`, `join_password`, `password_set`, `logout_all` in `src/api/axis-portal-*`, and `sign_in` in `hello`, with the token's second budget. The list of operations in every test and comment says how many there are.
- [ ] 1.7 `password_set`: refused for a session whose login or join is older than 10 minutes, the epoch moved, a new proof in the answer.
- [ ] 1.8 What a waiting account can reach, decided in one place before every operation.
- [ ] 1.9 The portal: `/join/<secret>` that asks nothing, `/join`, `/account` with "Sign out everywhere" and the password, the cookie `__Host-axis_portal_link`, the check of `Sec-Fetch-Dest`, the budget for links with its shares and the memory of links that are over, the hidden path in `access.log` by `secret_prefixes`.
- [ ] 1.10 The pages: **Invites**, the invite on the Users page, **Approve** and **Turn down**, the confirmations, the open invites of an administrator, by the action-rows rule.
- [ ] 1.11 Fuzz targets: `fuzz-portal-body`, `fuzz-portal-form` and `fuzz-portal-answer` reach the new members, the link's form and the join form.
- [ ] 1.12 `check-portal-review.py` learns the second statement ("joining by invite is not reviewed").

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
- [ ] 1.33 `/portal/join/open/a-picture-on-another-site`: A picture on another site.
- [ ] 1.34 `/portal/invites/use/two-at-once`: Two at once.
- [ ] 1.35 `/portal/invites/use/a-failure-in-between`: A failure in between.
- [ ] 1.36 `/portal/invites/use/signed-in-as-someone`: Signed in as someone.
- [ ] 1.37 `/portal/invites/one-answer/the-same-page`: The same page.
- [ ] 1.38 `/portal/invites/one-answer/guessing`: Guessing.
- [ ] 1.39 `/portal/invites/one-answer/a-used-link-sent-again-and-again`: A used link sent again and again.
- [ ] 1.40 `/portal/invites/one-answer/one-link-cannot-hold-up-another`: One link cannot hold up another.
- [ ] 1.41 `/portal/invites/name/one-sentence-for-every-refusal`: One sentence for every refusal.
- [ ] 1.42 `/portal/invites/name/names-tried-with-a-password`: Names tried with a password.
- [ ] 1.43 `/portal/invites/name/names-tried-over-many-sign-ins`: Names tried over many sign-ins.
- [ ] 1.44 `/portal/invites/name/a-fixed-name`: A fixed name.
- [ ] 1.45 `/portal/invites/name/a-fixed-name-that-was-taken-meanwhile`: A fixed name that was taken meanwhile.
- [ ] 1.46 `/portal/invites/approval/live-at-once`: Live at once.
- [ ] 1.47 `/portal/invites/approval/it-waits`: It waits.
- [ ] 1.48 `/portal/invites/approval/switched-on-after-the-invite-was-made`: Switched on after the invite was made.
- [ ] 1.49 `/portal/invites/approval/turned-down`: Turned down.
- [ ] 1.50 `/web/portal-invites/pages/who-joined-by-which`: Who joined by which.
- [ ] 1.51 `/web/portal-invites/pages/revoking-keeps-the-accounts`: Revoking keeps the accounts.
- [ ] 1.52 `/web/portal-invites/pages/deleted-and-back-again`: Deleted and back again.
- [ ] 1.53 `/web/portal-invites/pages/an-administrators-open-invites`: An administrator's open invites.
- [ ] 1.54 `/portal/invites/kept/told-before-joining`: Told before joining.

Tests, `portal-sign-in` specification:

- [ ] 1.55 `/signin/password/off-by-default`: Off by default.
- [ ] 1.56 `/signin/password/the-fallback-is-on`: The fallback is on.
- [ ] 1.57 `/signin/password/off-and-on-again`: Off and on again.
- [ ] 1.58 `/signin/password/an-old-session-sets-no-password`: An old session sets no password.
- [ ] 1.59 `/signin/password/a-new-password`: A new password.

Tests, `portal` specification:

- [ ] 1.60 `/portal/api/hello-sign-in/a-portal-from-before`: A portal from before.
- [ ] 1.61 `/portal/api/hello-sign-in/a-daemon-from-before`: A daemon from before.
- [ ] 1.62 `/portal/api/login/an-account-without-a-password`: An account without a password.
- [ ] 1.63 `/portal/api/login/passwords-switched-off`: Passwords switched off.
- [ ] 1.64 `/portal/api/limits/joining-and-signing-in-spend-their-own-budget`: Joining and signing in spend their own budget.
- [ ] 1.65 `/portal/session/cookies/a-cookie-planted-by-a-sister-site`: A cookie planted by a sister site.

Tests, `web-auth` specification:

- [ ] 1.66 `/web/auth/no-password/an-administrator-always-has-a-password`: An administrator always has a password.
- [ ] 1.67 `/web/auth/no-password/at-the-engines-login`: At the engine's login.

Tests, `requests` specification:

- [ ] 1.68 `/requests/invited/straight-through`: Straight through.
- [ ] 1.69 `/requests/invited/approval-by-the-invite`: Approval by the invite.
- [ ] 1.70 `/requests/invited/approval-by-the-setting`: Approval by the setting.
- [ ] 1.71 `/requests/invited/the-limits-hold`: The limits hold.
- [ ] 1.72 `/requests/invited/accounts-that-an-administrator-makes`: Accounts that an administrator makes.

Tests, `attention` specification:

- [ ] 1.73 `/attention/portal/someone-joined`: Someone joined.
- [ ] 1.74 `/attention/portal/an-account-waits`: An account waits.

Tests, `deployment` specification:

- [ ] 1.75 `tests/tools/check-portal-review.py`, with its self-test: Before the review.

Documentation:

- [ ] 1.76 `docs/20-let-other-people-ask-for-titles.md`: invite a person, what they see, revoke, approval of accounts and requests. `docs/12-themes-and-accounts.md`: an account without a password, sign out everywhere.
- [ ] 1.77 `docs/13-run-behind-a-reverse-proxy.md` and the Traefik example: keep the path of an invite out of the proxy's log.
- [ ] 1.78 The deployment guide's "If the portal is taken over": the accounts and invites from that time.
- [ ] 1.79 The known limits of the slice in `openspec/project.md`.

Review:

- [ ] 1.90 Independent review of S1: the transaction, the one answer, that a GET changes nothing and asks nothing, the names and their counts, the budgets, an old session, what a waiting account reaches, the operations that need no proof. Record it in `design.md`; fix each finding with a test.

## 2a. S2a: the flow and the generic provider, for a trial only

Build:

- [ ] 2a.1 Run the experiment of V2 first, and write the result into `design.md`.
- [ ] 2a.2 `libcrypto` in `config.mk` and the build image for `axisd` alone; `check-portal-link.sh` and `check-worker-link.sh` refuse it. `docs/CONTRIBUTING-dependencies.md` names it.
- [ ] 2a.3 `src/signin/`: the sealed flow, the table of finished flows, the reader of a JWS and its checks, the reader of a key set, the discovery document with origins and the `iss` promise, the token answer, the key cache, a generic provider that was installed anew.
- [ ] 2a.4 The one form post of `src/core/axis-http.c` for a token endpoint, and the traffic kind "sign-in".
- [ ] 2a.5 The exchange on threads of its own, with the places, the queues and the budgets for each provider and group.
- [ ] 2a.6 `flow_start` and `flow_finish` with the purpose `trial` and no other; the link of a trial in the daemon's memory.
- [ ] 2a.7 The portal: the page that goes on to the provider, the check of its address, `/login/return/<provider>` with `iss`, the cookie `__Host-axis_portal_flow`, the budget of strangers' sign-ins with its shares for IPv6 networks. The return's query is longer than the 2,048 bytes of today: measure what the providers send, and set the bound for this one path.
- [ ] 2a.8 The page **Sign-in ways** with the generic provider, **Try it** and its result, and the confirmation of the origins. Secrets from files. There is no switch to turn the provider on yet.
- [ ] 2a.9 A stand-in provider for the tests (`tests/axis-test-oidc.c`), with keys made for each run.
- [ ] 2a.10 Fuzz targets: `fuzz-signin-token` (the whole ID token to the verdict, with a known key), `fuzz-signin-ecdsa` (64 bytes to DER), `fuzz-signin-jwks` (with the building of the key), `fuzz-signin-base64url`, `fuzz-signin-discovery`, `fuzz-signin-token-answer`, `fuzz-signin-cache-control`, `fuzz-signin-flow` (the opened flow), the return query in `fuzz-portal-form`, and the new answers in `fuzz-portal-answer`.
- [ ] 2a.11 Known answers in `tests/test-signin-unit.c`: RFC 7515, appendix A, and Wycheproof's cases for RSA and ECDSA P-256.

Tests, `portal-sign-in` specification:

- [ ] 2a.20 `/signin/settings/a-secret-stays-with-the-daemon`: A secret stays with the daemon.
- [ ] 2a.21 `/signin/settings/a-trial`: A trial.
- [ ] 2a.22 `/signin/settings/a-trials-link-in-other-hands`: A trial's link in other hands.
- [ ] 2a.23 `/signin/flow/used-twice`: Used twice.
- [ ] 2a.24 `/signin/flow/too-late`: Too late.
- [ ] 2a.25 `/signin/flow/a-changed-cookie`: A changed cookie.
- [ ] 2a.26 `/signin/flow/another-providers-return-address`: Another provider's return address.
- [ ] 2a.27 `/signin/flow/begun-and-never-finished`: Begun and never finished.
- [ ] 2a.28 `/signin/flow/an-answer-without-its-issuer`: An answer without its issuer.
- [ ] 2a.29 `/portal/flow/an-address-that-is-no-address`: An address that is no address.

Tests, `portal-sign-in` specification:

- [ ] 2a.30 `/signin/token/each-check-by-itself`: Each check by itself.
- [ ] 2a.31 `/signin/token/algorithms-that-are-not-allowed`: Algorithms that are not allowed.
- [ ] 2a.32 `/signin/token/a-key-inside-the-token`: A key inside the token.
- [ ] 2a.33 `/signin/token/a-clock-that-is-wrong`: A clock that is wrong.
- [ ] 2a.34 `/signin/keys/another-issuer-in-the-document`: Another issuer in the document.
- [ ] 2a.35 `/signin/keys/an-endpoint-moves`: An endpoint moves.
- [ ] 2a.36 `/signin/keys/a-new-key`: A new key.
- [ ] 2a.37 `/signin/keys/made-up-keys`: Made-up keys.
- [ ] 2a.38 `/signin/keys/a-redirect`: A redirect.
- [ ] 2a.39 `/signin/keys/a-provider-installed-anew`: A provider installed anew.

Tests, `portal` specification:

- [ ] 2a.40 `/portal/process/not-a-way-to-a-provider`: Not a way to a provider.

Tests, `attention` specification:

- [ ] 2a.41 `/attention/portal/a-provider-refuses-axis`: A provider refuses Axis.

Tests, `outbound-binding` specification:

- [ ] 2a.42 `/outbound/sign-in/the-interface-is-down`: The interface is down.
- [ ] 2a.43 `/outbound/sign-in/a-provider-at-home`: A provider at home.

Documentation:

- [ ] 2a.44 `docs/22-send-axis-traffic-through-a-vpn.md`: the new kind of traffic, and that signing in with a provider stops with the VPN. `docs/23-troubleshoot-by-symptom.md`: a wrong clock, a wrong return address.
- [ ] 2a.45 The known limits of the slice.

Review:

- [ ] 2a.90 Independent review of S2a: every check of the token by switching it off, `iss`, the binding to the browser, the budgets, what a trial can do, where a secret can go. Record it in `design.md`; fix each finding with a test.

## 2b. S2b: joining and signing in with a provider, the ways of an account, and after a break-in

Build:

- [ ] 2b.1 Migration: `account_way`, `account_identity`, `app_user.password_set_through`, `web_session.way`.
- [ ] 2b.2 The purposes `sign_in`, `join`, `add` and `confirm`; the group of a flow in its seal, with `device` checked by the daemon.
- [ ] 2b.3 How a session is made: the epoch read with the identity, compared with the account and the provider's stamp on the main loop. One function moves an epoch and ends the rest; each line of "What ends when" uses it and has a test.
- [ ] 2b.4 `join_name` and the ticket, with the tries in the table of finished flows, and `fuzz-signin-flow` for the opened ticket.
- [ ] 2b.5 `ways`, `way_remove`; confirming, strong and weak; `max_age` and `auth_time`; through which way a way was added; usable ways.
- [ ] 2b.6 The portal: the providers' buttons, the ways on `/account`, the cookie `__Host-axis_portal_ticket`, the second seal of the device cookie with its share for an account, the memory of values that the daemon does not remember.
- [ ] 2b.7 The Users page: the ways of each requester and through which way each was added, **Remove this way** with those added through it.
- [ ] 2b.8 **Send a new way in**, with or without the old ways, its page with the account's name, and its end when the account is disabled, deleted or given another role.
- [ ] 2b.9 **After a break-in** on the page "Request portal", in one transaction, with the refusal while an older token is valid and the list of people without a way.
- [ ] 2b.10 The switch that turns a provider on, and **Switch off and end the sessions opened with it**. This comes last: a test holds that no provider can be switched on before 2b.9 is there.
- [ ] 2b.11 Run a trial and a join by hand against Authentik or Keycloak, and write into the guide what was run.

Tests, `portal-invites` specification:

- [ ] 2b.20 `/portal/invites/joining/joining-is-switched-off-again`: Joining is switched off again.
- [ ] 2b.21 `/portal/invites/joining/no-invite-no-account`: No invite, no account.
- [ ] 2b.22 `/portal/invites/use/joining`: Joining.
- [ ] 2b.23 `/portal/invites/use/abandoned-at-the-provider`: Abandoned at the provider.
- [ ] 2b.24 `/portal/invites/use/already-a-member`: Already a member.
- [ ] 2b.25 `/portal/invites/one-answer/revoked-during-the-sign-in`: Revoked during the sign-in.
- [ ] 2b.26 `/portal/invites/name/not-before-the-sign-in`: Not before the sign-in.
- [ ] 2b.27 `/portal/invites/name/five-tries`: Five tries.
- [ ] 2b.28 `/portal/invites/name/a-ticket-that-has-worked`: A ticket that has worked.
- [ ] 2b.29 `/portal/invites/name/an-invite-revoked-before-the-second-name`: An invite revoked before the second name.
- [ ] 2b.30 `/portal/invites/way-in/a-lost-phone`: A lost phone.
- [ ] 2b.31 `/portal/invites/way-in/the-old-ways-go`: The old ways go.
- [ ] 2b.32 `/portal/invites/way-in/a-disabled-account`: A disabled account.
- [ ] 2b.33 `/portal/invites/way-in/an-account-that-became-an-administrator`: An account that became an administrator.
- [ ] 2b.34 `/portal/invites/way-in/somebody-elses-link`: Somebody else's link.
- [ ] 2b.35 `/portal/invites/way-in/an-identity-of-someone-else`: An identity of someone else.

Tests, `portal-sign-in` specification:

- [ ] 2b.36 `/signin/settings/only-what-is-on`: Only what is on.
- [ ] 2b.37 `/signin/settings/a-provider-is-switched-off`: A provider is switched off.
- [ ] 2b.38 `/signin/settings/what-an-intruder-left-behind`: What an intruder left behind.
- [ ] 2b.39 `/signin/settings/switched-off-during-a-sign-in`: Switched off during a sign-in.
- [ ] 2b.40 `/signin/identity/the-same-address-at-two-providers`: The same address at two providers.
- [ ] 2b.41 `/signin/identity/claims-that-were-not-asked-for`: Claims that were not asked for.
- [ ] 2b.42 `/signin/identity/the-same-subject-at-two-issuers`: The same subject at two issuers.
- [ ] 2b.43 `/signin/flow/an-attackers-return-address`: An attacker's return address.
- [ ] 2b.44 `/signin/flow/a-session-planted-before`: A session planted before.
- [ ] 2b.45 `/signin/flow/where-it-leads`: Where it leads.
- [ ] 2b.46 `/signin/unknown/unknown-and-disabled`: Unknown and disabled.
- [ ] 2b.47 `/signin/ways/an-old-session`: An old session.
- [ ] 2b.48 `/signin/ways/a-provider-that-asked-nobody`: A provider that asked nobody.
- [ ] 2b.49 `/signin/ways/a-login-that-was-not-fresh`: A login that was not fresh.
- [ ] 2b.50 `/signin/ways/a-way-that-was-added-through-another`: A way that was added through another.
- [ ] 2b.51 `/signin/ways/removed-during-its-own-sign-in`: Removed during its own sign-in.
- [ ] 2b.52 `/signin/ways/confirmed-as-someone-else`: Confirmed as someone else.
- [ ] 2b.53 `/signin/ways/an-attackers-identity`: An attacker's identity.
- [ ] 2b.54 `/signin/ways/the-last-way`: The last way.
- [ ] 2b.55 `/signin/ways/a-way-that-is-switched-off-does-not-count`: A way that is switched off does not count.
- [ ] 2b.56 `/signin/ways/bound-elsewhere`: Bound elsewhere.
- [ ] 2b.57 `/signin/limits/a-flood-of-bad-codes`: A flood of bad codes.
- [ ] 2b.58 `/signin/limits/a-slow-provider`: A slow provider.
- [ ] 2b.59 `/signin/limits/joining-during-a-flood`: Joining during a flood.
- [ ] 2b.60 `/signin/limits/a-removed-persons-cookie`: A removed person's cookie.
- [ ] 2b.61 `/web/portal-break-in/after-a-break-in`: After a break-in.
- [ ] 2b.62 `/web/portal-break-in/the-old-token-still-works`: The old token still works.
- [ ] 2b.63 `/web/portal-break-in/a-password-that-an-intruder-set`: A password that an intruder set.
- [ ] 2b.64 `/web/portal-break-in/left-without-a-way`: Left without a way.
- [ ] 2b.65 `/web/portal-break-in/nothing-secret-in-the-audit-log`: Nothing secret in the audit log.

Tests, `web-auth` specification:

- [ ] 2b.66 `/web/auth/no-password/a-provider-identity-opens-no-page-of-the-engine`: A provider identity opens no page of the engine.

Tests, `attention` specification:

- [ ] 2b.67 `/attention/portal/a-way-was-added`: A way was added.

Tests, `deployment` specification:

- [ ] 2b.68 the `traefik` part of `tests/check-examples.sh`: A sign-in with the example's networks.
- [ ] 2b.69 `tests/check-examples.sh`: The portal's environment.

Documentation:

- [ ] 2b.70 A guide page "Let people sign in without a password", linked from the docs index, with the generic provider, "I lost my only way in", "After a break-in", and what a person sees.
- [ ] 2b.71 The deployment guide's "If the portal is taken over", with the additions of section 7 and the order: container, token, then the page.
- [ ] 2b.72 The known limits of the slice.

Review:

- [ ] 2b.90 Independent review of S2b: linking and confirming, fixation, "What ends when" line by line, the ticket, the budgets, what the break-in page misses. Record it in `design.md`; fix each finding with a test.

## 3. S3: Google and Microsoft

Build:

- [ ] 3.1 Run the experiments of V4 (Microsoft), V5, V23 and V24 first, and write the results into `design.md`.
- [ ] 3.2 The two providers' constants (whether `iss` is promised and whether a fresh login can be asked for among them), cards and links (and their hosts in `NAMED_HOSTS` of `tests/tools/made_up.py`), and the tenant choice of Microsoft with its warning about a new client.
- [ ] 3.3 Run the trial and a join by hand against each, and write into the guide what was run.

Tests, `portal-sign-in` specification:

- [ ] 3.20 `/signin/settings/every-tenant-is-refused`: Every tenant is refused.
- [ ] 3.21 `/signin/token/a-key-of-another-tenant`: A key of another tenant.

Tests, `outbound-binding` specification:

- [ ] 3.22 `/outbound/sign-in/a-named-provider-at-a-private-address`: A named provider at a private address.

Documentation:

- [ ] 3.23 The guide's steps for Google and Microsoft, with the links to where each client is made. Do not ask for test users at Google.

Review:

- [ ] 3.90 Independent review of S3: the issuers, the tenant choice, that no token of another client or tenant passes. Record it in `design.md`; fix each finding with a test.

## 4. S4: Apple

Build:

- [ ] 4.1 Run the experiments of V4 (Apple) and V10 first, and write the results into `design.md`. If V10 fails, build the return path for a cross-site post as section 3 describes, with scenarios of its own in the specification.
- [ ] 4.2 Apple's constants, with its host in `NAMED_HOSTS`. The signed client secret, made for each exchange and sent by `client_secret_post`; the key as a secret setting and from a file.
- [ ] 4.3 `/signin/apple/client-secret`: the header, the claims, the signature and the 5 minutes, and that a wrong key is refused when it is saved.
- [ ] 4.4 `/signin/apple/return`: a return without the flow's cookie signs nobody in.
- [ ] 4.5 Run the trial and a join by hand, and write into the guide what was run.

Documentation:

- [ ] 4.10 The guide's steps for Apple, with the cost of a developer account in the first line, and what a move to another developer team does.

Review:

- [ ] 4.90 Independent review of S4: the signing, the key at rest, the return. Record it in `design.md`; fix each finding with a test.

## 5. S5: Discord

Build:

- [ ] 5.1 Discord's constants, with its host in `NAMED_HOSTS`. The exchange with PKCE, the one question for the user, the revocation, `iss` required.
- [ ] 5.2 Run the experiment of V12 beside it and write the result into `design.md`. This slice does not wait for it and does not use an ID token.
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

Waits for the owner's open question 1.

Build:

- [ ] 6.1 Run the experiment of V18 first, and write the result into `design.md`.
- [ ] 6.2 Migration: `account_passkey`, `app_user.passkey_handle`.
- [ ] 6.3 The reader of the client data and of the authenticator data with its two templates and the rule for extensions; the checks of both ceremonies; the user handle in the seal; the name judged before the passkey is made.
- [ ] 6.4 `clients/portal/passkey.js`, its place in the binary, the policy of the three pages, and the check of its size and words.
- [ ] 6.5 The exception for this script in the conventions of `openspec/project.md`, `openspec/config.yaml` and `docs/AGENTS-contributing.md`.
- [ ] 6.6 The passkeys on `/account` with labels, a passkey as the only confirmation where there is one, and the warning when the host changes.
- [ ] 6.7 Fuzz targets: `fuzz-signin-client-data`, `fuzz-signin-authenticator-data` with both templates. Known answers: the test vectors of WebAuthn Level 3, section 16.
- [ ] 6.8 By hand: join, sign in and add a second passkey on an iPhone, an Android phone, Windows Hello and a security key, and write into the guide what was run.
- [ ] 6.9 The page **After a break-in** and the switch-off of a provider list and remove passkeys; the tests of 2b run once more with a passkey as the added way.

Tests, `portal-sign-in` specification:

- [ ] 6.20 `/signin/unknown/the-passkey-page-names-nobody`: The passkey page names nobody.
- [ ] 6.21 `/signin/passkey/joining-and-signing-in`: Joining and signing in.
- [ ] 6.22 `/signin/passkey/each-check-by-itself`: Each check by itself.
- [ ] 6.23 `/signin/passkey/each-check-of-a-registration-by-itself`: Each check of a registration by itself.
- [ ] 6.24 `/signin/passkey/one-ceremonys-answer-for-the-other`: One ceremony's answer for the other.
- [ ] 6.25 `/signin/passkey/extensions-after-the-key`: Extensions after the key.
- [ ] 6.26 `/signin/passkey/a-challenge-used-twice`: A challenge used twice.
- [ ] 6.27 `/signin/passkey/a-key-in-another-form`: A key in another form.
- [ ] 6.28 `/signin/passkey/the-counter-goes-backwards`: The counter goes backwards.
- [ ] 6.29 `/signin/passkey/the-host-changes`: The host changes.
- [ ] 6.30 `/portal/script/the-policies`: The policies.
- [ ] 6.31 `/portal/script/the-scripts-bounds`: The script's bounds.
- [ ] 6.32 `/portal/script/without-script`: Without script.
- [ ] 6.33 `/signin/ways/a-second-way`: A second way.
- [ ] 6.34 `/signin/ways/only-the-passkey-confirms`: Only the passkey confirms.

Tests, `web-auth` specification:

- [ ] 6.35 `/web/auth/requester/a-requester-without-a-password-given-another-role`: A requester without a password given another role.

Documentation:

- [ ] 6.36 The guide's part on passkeys: choose the host name first, add a second way, and that a program with a leaked link can join by one.

Review:

- [ ] 6.90 Independent review of S6: both ceremonies, the script line by line, the policy on every page. Record it in `design.md`; fix each finding with a test.

## 7. S7: invites by e-mail

Build:

- [ ] 7.1 Migration and code: the mail server's settings move to `mail.*` with a page of their own; Books reads them from there; the variables for the password keep their names. The tests of Send to Kindle pass unchanged but for the names.
- [ ] 7.2 A plain-text message in `src/mail/axis-mail-message.c`.
- [ ] 7.3 Migration: the address and the mail state of an invite. The job that makes the secret after the recipient was accepted, the states of a mail, the limits from rows.
- [ ] 7.4 The address in the form of an invite, **Mail it** and **Mail it again** with the sentence about the copied link, and the page's words.
- [ ] 7.5 The daily removal of addresses, 30 days after an invite is over.

Tests, `portal-invites` specification:

- [ ] 7.20 `/portal/invites/mail/what-the-mail-holds`: What the mail holds.
- [ ] 7.21 `/portal/invites/mail/not-in-the-queue`: Not in the queue.
- [ ] 7.22 `/portal/invites/mail/the-outcome-is-not-known`: The outcome is not known.
- [ ] 7.23 `/portal/invites/mail/a-name-that-ends-a-line`: A name that ends a line.
- [ ] 7.24 `/portal/invites/mail/the-days-limit`: The day's limit.
- [ ] 7.25 `/portal/invites/kept/the-address-goes`: The address goes.

Tests, `attention` specification:

- [ ] 7.26 `/attention/portal/a-mail-that-was-refused`: A mail that was refused.

Documentation:

- [ ] 7.27 `docs/31-read-or-download-a-book.md` and the guide's part on invites: the page **Mail server**, the Gmail app password, bounces.

Review:

- [ ] 7.90 Independent review of S7: that nothing typed reaches a header, where the secret is at each moment, the limits. Record it in `design.md`; fix each finding with a test.

## 8. S8: what is kept, and moving to invites only

Build:

- [ ] 8.1 The daily removal of old invites and of the records of removed ways, and **Delete and forget the name**.
- [ ] 8.2 The list "People who can only sign in with a password", with a new way in for each.

Tests, `portal-invites` specification:

- [ ] 8.20 `/portal/invites/kept/deleted-and-forgotten`: Deleted and forgotten.

Documentation:

- [ ] 8.21 The guide: "Move to invites only", and what Axis keeps about a person.

Review:

- [ ] 8.90 Independent review of S8: what stays of a person who was forgotten. Record it in `design.md`; fix each finding with a test.

## 9. S9: the independent security review of the whole

The review:

- [ ] 9.1 A reading of the code of S0 to S8 by someone who wrote none of it, with the open readings 1.90 to 4.90 of `add-request-portal`.
- [ ] 9.2 A live attack with the portal's address and one invite: each line of the first five parts of section 7 of `design.md`.
- [ ] 9.3 A live attack with the portal's container and its token: each "can" and each "cannot" of "Someone who holds the portal", and then the page **After a break-in** on what it left.
- [ ] 9.4 Fix each finding with a test, and record the reviewer, the findings and what was left in `design.md`.
- [ ] 9.5 Change the statements of "not reviewed" to what was reviewed.

Tests, `deployment` specification:

- [ ] 9.20 `tests/tools/check-portal-review.py`, with its self-test: After the review.

Documentation:

- [ ] 9.21 The guides and the deployment guide after the review; every "not verified" that still stands.
