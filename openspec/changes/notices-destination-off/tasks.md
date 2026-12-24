# Tasks: A destination of notices can be switched off without removing it

Tests use made-up names and addresses only.

## 1. The plugin

- [x] 1.1 `plugins/webhook.c`: `is_off()` reads `off:N`; `event()` leaves an off destination out, and holds nothing for it; a test that names it is sent and says it is off; a test to every destination leaves it out and says so.
- [x] 1.2 `flush_destination()` drops what is held for an off destination, with a line in the log.
- [x] 1.3 The head of the file says what the page relies on: `off:N`.

## 2. The page

- [x] 2.1 `src/web/axis-web-notify.c`: the posts `/admin/notices/:n/off` and `/on` (administrator, token), writing and deleting `off:N`; the line says "Off since <time>, by <who>"; the buttons; the help line; the audit lines.
- [x] 2.2 Remove and Add delete `off:N`.

## 3. Tests

- [x] 3.1 `tests/test-plugin-builtins.c`: off sends nothing and another destination still gets the event; on again, only later events arrive; the test to an off destination; held events dropped.
- [x] 3.2 `tests/test-web-notify.c`: the buttons and the line, the audit lines, not an administrator, no token, no such destination, remove and add clear the state.

## 4. Documents

- [x] 4.1 `docs/26-get-notices-outside-axis.md`: how to switch a destination off and on, what is not sent meanwhile, the test; a row of What can go wrong; the Verified note.
