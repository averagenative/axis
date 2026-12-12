# The request portal answers a post with a redirect

## Why

The request portal answered a request post with the title's page itself, and a withdrawal with **My requests** itself, in the answer to the post. The owner asked for a title on a phone. Later the phone's browser reopened the tab, which it had unloaded in the background, and sent the post again. The portal rightly refused that post, because the browser said that it did not come from the portal's own page (`Sec-Fetch-Site`), and the owner saw "Request refused" on a title that he had already asked for. With a page that answers a post, any reload sends the post again; the project record listed this as a known limit.

## What changes

- **Post, redirect, get.** A request post that the daemon made is answered `303` to the title's page, `/title/<id>`, and a withdrawal that the daemon made is answered `303` to `/requests`. A browser that loads either page again asks for that page and sends no post.
- **The notice, once.** The page that the redirect leads to says what the daemon answered, as the answer to the post said it before: for a request, its outcome, the seasons left out and the link to **My requests**, with what is left of the quota as the answer said; for a withdrawal, "The request is withdrawn.". Loading the page again shows the plain page.
- **Where the notice waits.** In the portal's memory, for the session that posted it (the hash of its proof, as the other tables of the portal are keyed), by title: at most five minutes (`AXIS_PORTAL_TOLD_SECONDS`) and at most 1,024 answers (`AXIS_PORTAL_TOLD_MAX_KEPT`). When the table is full, what has run out goes, then what runs out first, as with the sessions the daemon confirmed; that page is then the plain one. The page takes the notice when it is drawn, so a page that the daemon failed leaves it for the next try. A logout, a session the daemon no longer knows and another login in the same browser drop the session's notices, as they drop what `whoami` said.
- **Why memory and not the address.** The notice holds what the daemon answered (the outcome, the seasons left out, what is left), which an address cannot carry without letting a stranger write it into a link. A fixed marker in the address, such as `/requests?done=withdrawn`, would say "The request is withdrawn." to anyone who opens that link, and again at every reload. So the redirect's address is the page's own and holds nothing more, for the withdrawal too, and the notice is taken out once.
- **What stays.** The log lines ("request: NAME asked for title N: made", "request: NAME withdrew a request"), the session's count of request posts, what `whoami` said and the sessions the daemon confirmed are kept as before. Every refusal (404, 409, 400, 429, 503, a session the daemon no longer knows) still answers the post with its own page or redirect to `/login`, and keeps nothing.

## What does not change

- The portal API and the daemon. The daemon is asked for exactly what it was asked for before: the request or the withdrawal, then, for the page after the redirect, the title or `whoami` and the requests.
- The content security policy, the CSRF token and the cross-site check of a post. The portal has no script.

## Impact

- Capability: `portal` ("The portal keeps nothing, and a change at the daemon takes effect at once" is given here in full, with the notices added to what the portal holds; the requirement exists only in the change `add-request-portal` as yet), and a new requirement for the redirect.
- Code: `clients/portal/axis-portal-app.h` and `.c`.
- Tests: `tests/test-portal.c` (`/portal/pages/answer-after-redirect`, and the tests that posted a request or a withdrawal), `tests/test-portal-process.c` (`/portal/process/nothing-writable`), `tests/check-portal-client.py` with `tests/check-container.sh` and `tests/check-examples.sh` (the requester's request is `ask=303 made`).
- Documentation: `docs/20-let-other-people-ask-for-titles.md`, `deploy/README.md` ("Changed since the review"), `openspec/project.md` ("Known limits").
- No migration.
- Not run: a phone's browser that reopens a tab; `tests/check-container.sh` and `tests/check-examples.sh`, which build and start containers.
