# A batch of small changes the owner approved

## Why

The owner approved a list of small changes after 1.0.0. Each is one commit of this change.

1. TV, Wanted has no way to find the episodes of a series by its name. A drop-down of every series was removed before because it made a large library's page too heavy.

## What changes

- **1. A series search box on TV, Wanted.** A GET form under the tabs with one text box, **Series**, the button **Filter** and the link **Clear**. From 2 characters, the list holds only the episodes of the series whose name contains what was typed, case ignored. The series are chosen by one statement before the counting statements, which are given those series alone, so the tabs, the reasons, the pages and **Stop monitoring all N that need attention for this reason** respect the search. The tabs, the reasons, the pages and the redirect after a post keep `q`.
- No migration.

## What does not change

- The series filter (`series=<id>`) from a series' page, and the button that stops every one of a reason, at most 500.
- The page's budget in `tests/test-web-tv-scale.c`.

## Impact

- Capabilities: `tv`.
- Code: `src/modules/tv/axis-tv-web-view.c`.
- Tests: `tests/test-web-attention.c`, `tests/test-web-tv-scale.c`.
- Documents: `docs/07-add-a-series.md`.
