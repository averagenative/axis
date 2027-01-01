## Why
The search box has no way to empty it but deleting the text, which is slow on
a phone. The style sheet turns off the browser's own look, so no browser draws
a clear button in it.

## What Changes
- A round **x** at the right end of the search box, named "Clear", hidden
  while the box is empty, with no script of Axis's own.
- It is a reset button, except on a page that came with a query, where it is a
  link to the search page without one.

## Impact
- Code: `src/web/axis-web-search.c`, `data/web/axis.css`.
- No migration, no new request, no change to what a search does.
