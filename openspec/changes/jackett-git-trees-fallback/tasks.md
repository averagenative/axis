# Tasks

## 1. The fallback

- [x] 1.1 `axis_jackett_parse_tree()` reads the git tree at a commit: the folder's own files, other folders' entries skipped, a truncated or unmarked tree refused.
- [x] 1.2 `axis_indexers_jackett_refresh()` reads the tree when the contents answer was at the limit, and stores the list only from a complete read.

## 2. Tests

- [x] 2.1 `/web/jackett/listing` (under the limit: two requests, unchanged), `/web/jackett/listing-at-the-limit` (three requests, 1,200 files, other folders' files left out), `/web/jackett/listing-at-the-limit-truncated` (refused, list kept), `/web/jackett/tree-answers` (the reader), and the fuzz target.

## 3. Documents

- [x] 3.1 The user guide (`docs/18-fetch-site-definitions-from-jackett.md`), the indexers spec, `openspec/project.md`.
