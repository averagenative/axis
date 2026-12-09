# Tasks: Matrix rooms from within Axis

One slice. Every scenario of the spec delta has a task for its test, named by the test's path. Where it can be done, see the test fail with its check switched off before the slice is committed.

## 1. The calls

- [ ] 1.1 `src/plugin/axis-plugin-host.c` and `axis-plugin-manager.h`: `axis_plugin_http_send()`, the checks and `do_http()` of `host->http()` for Axis's own page, without a plugin's call around it.
- [ ] 1.2 `src/web/axis-matrix-parse.c` and `.h`: the check of a homeserver's address, of a room id (the page's copy of `matrix_problem()`, moved here and used by the page), of a Matrix id and of a token; the cleaning of a name; the readers of the answers to `/login` (flows and sign-in), `/account/whoami`, `/sync`, `/joined_rooms`, `/createRoom` and `/user_directory/search`, with the bounds of `design.md`.
- [ ] 1.3 `src/web/axis-matrix.c` and `.h`: each call of `design.md`, "The calls", through `axis_plugin_http_send()`, with the token after `Bearer `, the password only in a body that is wiped, and each failure said in Axis's words from the status.
- [ ] 1.4 `tests/fuzz/fuzz-matrix-parse.c`, its seeds and dictionary, and `axis-matrix-parse.c` in `FUZZ_LIB_SOURCES`.

## 2. The pages

- [ ] 2.1 `src/web/axis-web-notify.c`: the sign-ins that wait (by administrator, a random id, 15 minutes, 8 at most, busy while a step runs, wiped at each end and at a stop).
- [ ] 2.2 The routes of `design.md`, "Routes and fields", registered before `/:n`; the Matrix steps on worker threads, at most 4 at once.
- [ ] 2.3 The start page: sign in with a password, or with a token; for a destination in use, its place's id in both forms; "Five destinations is the most." when no place is free.
- [ ] 2.4 Choose a room: the rooms and invitations, by name with the id, encrypted ones marked and not offered; a new destination's name and events; the room saved through `save()`, with an invitation joined first.
- [ ] 2.5 Create a room: the directory search, its results as links that fill the field, the room created, checked for encryption and saved.
- [ ] 2.6 Start again: the sign-in forgotten, its token logged out when Axis made it.
- [ ] 2.7 The links: **Add a Matrix room** on the Notices page and the form of a new destination, **Choose the room by signing in** on a Matrix destination's form.
- [ ] 2.8 The audit lines of `design.md`, without a secret.

## 3. Tests

A new `tests/test-web-notify-matrix.c`, with a stand-in homeserver on loopback that records each request and answers what the test sets:

- [ ] 3.1 `/web-notify-matrix/sign-in`: Sign in (the device name, the body's fields, the rooms of the account, no setting changed).
- [ ] 3.2 `/web-notify-matrix/wrong-password`: A wrong password.
- [ ] 3.3 `/web-notify-matrix/no-password-login`: No password login (no `POST /login` sent).
- [ ] 3.4 `/web-notify-matrix/token`: A token by hand, and a token the homeserver refuses.
- [ ] 3.5 `/web-notify-matrix/choose`: Choose a room (names, an alias, an id alone, an encrypted room, the destination saved, the plugin active, the token sent by a test afterwards); and for a destination in use, its room and token replaced, its name and events kept.
- [ ] 3.6 `/web-notify-matrix/more-rooms`: More rooms than are listed.
- [ ] 3.7 `/web-notify-matrix/invitation`: An invitation.
- [ ] 3.8 `/web-notify-matrix/create`: Create a room and invite a person; and a room the homeserver made encrypted, not used.
- [ ] 3.9 `/web-notify-matrix/find`: Find a person (people found, nobody found, a search refused).
- [ ] 3.10 `/web-notify-matrix/hostile`: What the homeserver says is text.
- [ ] 3.11 `/web-notify-matrix/secrets`: The password and the token are not shown, in pages, addresses and the log, across success and refusals.
- [ ] 3.12 `/web-notify-matrix/ended`: A sign-in that ended (replaced, expired, started again).
- [ ] 3.13 `/web-notify-matrix/stale`: A destination changed meanwhile.
- [ ] 3.14 `/web-notify-matrix/not-admin`: Not an administrator, and a forged form.
- [ ] 3.15 `test-web-notify`, `test-plugin-builtins` and `test-http` still pass.

## 4. Documentation

- [ ] 4.1 `docs/26-get-notices-outside-axis.md`: the Matrix part begins with signing in and choosing or creating a room; typing the address, room id and token is the other way; what can go wrong; Verified says what the tests cover and that it was not run against a real homeserver.
- [ ] 4.2 `openspec/project.md`, "Known limits", "Notices outside Axis": the sign-in's limits (memory only, an expired token not logged out, no single sign-on or `.well-known`).
- [ ] 4.3 A pass in the Google developer style over every page changed, plain ASCII, `make check-made-up`.
