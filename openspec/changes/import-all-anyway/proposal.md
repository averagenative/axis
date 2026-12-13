# Import all blocked imports anyway at once

## Why

"Import anyway" is offered on one import's page at a time. The owner had 18 imports that the runtime check blocked, had checked them, and had to open each one, tick its box and select its button 18 times. One action on the Imports page should do the same for all of them.

## What changes

- **One form on the card Blocked imports.** When at least one import in the card is one whose own page offers "Import anyway", the card ends with a paragraph that says how many, a required tick **I checked: these are the right files**, and a button **Import all N anyway** (**Import 1 anyway** for one). It is drawn for administrators only. Without such an import there is no form.
- **The same action, the same rules.** The page's own rule for the single button picks the imports (the import is blocked, it has a reason, "import anyway" can override every reason, and its reason is not one that has no file to import). The post reads what is blocked again and calls the single action, `axis_import_act()` with `import_anyway`, for each, which checks again under the import's lock and records the override with the user's name, in the import's actions and in the title's history, and queues the import, exactly as the single post does. No rule is written twice.
- **What the person saw, and nothing more.** The form carries the ids of the imports it was offered for. The post takes only those that are still blocked and can still be overridden. An import blocked after the page was drawn is left, because the person ticked that they checked the imports shown and not that one; one that is no longer blocked is left alone.
- **Post, redirect, get.** The post is answered 303 to `/imports`, at the card (`at=imports-blocked`), with the counts in the address as the folder's "read again" carries its count. The page says how many imports were queued and how many were left and why in brief: what "Import anyway" cannot override, blocked after the page was shown, refused by Axis when it looked again, and no longer blocked. A count that is not a number of at most six digits is read as none.
- **The same guards.** The route is an administrator's POST with the session's CSRF token, as `/imports/:id/act` is. A post without the tick is refused with 400 and changes nothing, as the single one is; so is a post whose ids are missing or are not numbers.

## What does not change

- What "import anyway" overrides and what it never overrides: a disk that is away or read-only, a copy that does not verify, a path outside a known disk.
- The single action on an import's page, its words and its answer.

## Impact

- Capability: `import` (a new requirement).
- Code: `src/web/axis-web-imports-pages.c` (the form, the notice, `POST /imports/anyway`, and `anyway_offered()`, the one rule for both buttons), `src/web/axis-web-imports.h` (the route).
- Tests: `tests/test-web-imports.c`, `/web/imports/anyway-all`.
- Documentation: `docs/05-imports-leftovers-and-cleanup-jobs.md` ("Import a blocked import anyway", "What can go wrong", "Verified"), `docs/23-troubleshoot-by-symptom.md`.
- No migration.
- Not run: a real server and a browser.
