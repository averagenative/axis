# Tasks: the request portal answers a post with a redirect

One slice. Tests use the stand-in daemon of `tests/test-portal.c`, the real daemon of `tests/test-portal-process.c`, and made-up titles only (The Lantern Orchard, Harbour of Glass).

## 1. The portal

- [x] 1.1 `clients/portal/axis-portal-app.h`: `AXIS_PORTAL_TOLD_SECONDS` (five minutes) and `AXIS_PORTAL_TOLD_MAX_KEPT` (1,024); the header says what the portal holds and how a post is answered; `axis_portal_app_get_told_kept()` for the tests.
- [x] 1.2 `clients/portal/axis-portal-app.c`: a table of what a session's post answered, by session and title (`told_keep()`, `told_take()`, `told_drop()`), bounded as the confirmed sessions' table is.
- [x] 1.3 `step_asked()`: logs the request, keeps what is left and the confirmation as before, keeps the answer, and answers 303 to `/title/<id>`; `step_title()` takes the answer and shows it once.
- [x] 1.4 `step_withdrawn()`: logs the withdrawal, drops what `whoami` said, keeps the withdrawal, and answers 303 to `/requests`; `step_requests()` takes it and says "The request is withdrawn." once.
- [x] 1.5 A logout, a session the daemon no longer knows, and another login in the same browser drop the session's answers.

## 2. Tests

- [x] 2.1 `tests/test-portal.c`, `/portal/pages/answer-after-redirect`: the 303 and its address; another session's page says nothing; the page after the redirect says it with what is left as the answer said, once; one request asked; two titles each with their own; a refusal answers the post and keeps nothing; a withdrawal the same, and `/requests?done=withdrawn` says nothing; gone after five minutes, at a logout and when the daemon no longer knows the session (portal, "A request post and a withdrawal are answered with a redirect").
- [x] 2.2 `tests/test-portal.c`: `/portal/pages/headers`, `/portal/pages/state-and-form`, `/portal/pages/headers-not-passed-on`, `/portal/session/post-without-token`, `/portal/session/nothing-secret-in-an-address`, `/portal/limits/search-flood` and `/portal/log/secrets-absent` follow the 303.
- [x] 2.3 `tests/test-portal-process.c`, `/portal/process/nothing-writable`: against the real daemon, the request and the withdrawal are answered 303; the title's page after the request says it is made, and loaded again does not; My requests after the withdrawal says it is withdrawn.
- [x] 2.4 `tests/check-portal-client.py`: the requester's request expects the 303 to the title's page and finds the notice there; `tests/check-container.sh` and `tests/check-examples.sh` expect `ask=303 made`.

## 3. Documentation

- [x] 3.1 `docs/20-let-other-people-ask-for-titles.md`: what the requester sees after **Request** and **Withdraw**, "Request refused" under "What can go wrong", and the **Verified** note.
- [x] 3.2 `deploy/README.md`, "Changed since the review": the redirect and what the portal now keeps in memory.
- [x] 3.3 `openspec/project.md`, "Known limits": the limit that a reload posted again is replaced by what holds now.
