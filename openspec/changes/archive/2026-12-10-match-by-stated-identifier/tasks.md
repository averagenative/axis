# Tasks

## 1. The rule

- [x] 1.1 `axis_acquire_stated()` (`src/acquire/axis-acquire-ids.c`): the identifiers an indexer states on a release against the title asked for and the other titles compared, as numbers; this title, another title, or nothing.
- [x] 1.2 `read_releases()` applies it after the name matcher, before the module's `judge()` and `unmatched()`: a tie settled only for a name the title fits; another title's identifier rules the release out; the films' own identifier check removed.

## 2. The manual search page

- [x] 2.1 The ruled out group is open when it is all the page lists, and when the list is filtered.
- [x] 2.2 An indexer's name in the filter is read as up to 100 characters.

## 3. Tests

- [x] 3.1 `/acquire/unit/stated-ids`: this film's identifier in its forms, the other film's named, another, a conflict, a kind the film has none of, an identifier that is the other's, malformed and out-of-range values on both sides, a series by TheTVDB, nothing to compare with.
- [x] 3.2 `/movies/stated-identifier`: the defect, from the real TMDb provider against a fake TMDb and a native Newznab indexer, in a manual and an automatic search (grabbed); the other's identifier, another, none, another title's name, no title's name, a program and a quality the profile does not allow. Seen to fail with the rule switched off.
- [x] 3.3 `/tv/same-name-identifier`: two series of one name and year, by TheTVDB; with and without a year; another episode; the other series named; none; a value that is not a number; the 1998 series' name. `/tv/same-name` and `/movies/never-grabbed` state no identifier on their ambiguous release.
- [x] 3.4 `/web/movies/manual-sort` and `/web/tv/manual-sort`: the ruled out group open when filtered and when it is all the page lists. The tests of Paper Kite's releases (two films of one name and year) state no identifier.

## 4. Documents

- [x] 4.1 The user guide (`docs/04-find-and-download-a-movie.md`, `docs/07-add-a-series.md`), the release-parsing and tv specs, `openspec/project.md`.
