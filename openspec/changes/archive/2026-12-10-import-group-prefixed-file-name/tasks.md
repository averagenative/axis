# Tasks

## 1. The name read again

- [x] 1.1 `without_group()` (`src/import/axis-import-decide.c`): a file's name without the grabbed release's group and a hyphen in front, compared without case; nothing when no grab, no group, or another first word.
- [x] 1.2 `check_name()`: a film's file whose name is not the title's is read once more without the group; what is left must state a title and a year and pass `film_name_is_title()` (the grab's own title, or the owner's `name_matches()`); otherwise the reason from the whole name stands.
- [x] 1.3 `match_file()`, from `plan_file()`: a series' file that `match()` refuses is read once more without the group, and `match()` is asked again with that reading (and the name without the group, for an anime series' reading); only a reading that states a title counts.

## 2. Tests

- [x] 2.1 `/import/decide/group-prefix`: the defect's name imported; the group in either case; another group, a group that is only the start of the first word, no grab, a grabbed name with no group, another film's name after the group, a title with a hyphen of its own that is not the group (all blocked as before); a title with a hyphen of its own imported whole; a runtime far off still blocks. Seen to fail with the rule switched off.
- [x] 2.2 `/import/group-prefixed-name`: with the movies module's own match on a real database, another group and another year blocked with nothing written, then the group in another case imported and named. Seen to fail with the rule switched off.
- [x] 2.3 `/tv/import/group-prefixed`: a series' download whose episode file begins with the grabbed release's group is imported, and a file of a wanted episode with another group in front is left as unmatched. Seen to fail with the rule switched off.

## 3. Documents

- [x] 3.1 The user guide (`docs/05-imports-leftovers-and-cleanup-jobs.md`), the import spec.
