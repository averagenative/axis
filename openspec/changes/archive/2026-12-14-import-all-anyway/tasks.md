# Tasks: import all blocked imports anyway at once

One slice. Tests use the real shell on a loopback port, a real database and made-up imports only (Lantern Orchard, Quiet Meridian, Harbour Lights, Thornbury Gate, Copper Valley, Harbour of Glass).

## 1. The page and the post

- [x] 1.1 `src/web/axis-web-imports-pages.c`: `anyway_offered()`, the rule for the button on an import's page, used by that page and by the Imports page.
- [x] 1.2 The card **Blocked imports** gets an id (`imports-blocked`), the notice of what was done, and for an administrator the form when at least one import is offered: its paragraph, the ids, the required tick and **Import all N anyway**.
- [x] 1.3 `POST /imports/anyway` (administrator, CSRF): refused without the tick or with ids that are not numbers; reads what is blocked, calls `axis_import_act()` for each offered import whose id the form carried, counts the rest by why, writes an audit line for each import and one for the whole, and answers 303 to `/imports` at the card with the counts.

## 2. Tests

- [x] 2.1 `tests/test-web-imports.c`, `/web/imports/anyway-all`: no form with nothing to override and for a viewer; the form's count and ids; refused without the token, for a viewer, without the tick and with bad ids, with nothing changed; after the list changed, the offered imports queued with the override recorded with the user, the others as they were, the redirect's counts, the notice in the card, and the button for the one blocked since; the notice's words for one and for a refusal, and a count that is not a number.

## 3. Documentation

- [x] 3.1 `docs/05-imports-leftovers-and-cleanup-jobs.md`: "Import a blocked import anyway" with "Import every blocked import that you checked", two rows of "What can go wrong", and the **Verified** note.
- [x] 3.2 `docs/23-troubleshoot-by-symptom.md`: the row of a blocked import names the button.
