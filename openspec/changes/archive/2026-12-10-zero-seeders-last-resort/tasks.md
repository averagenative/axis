# Tasks

## 1. The ranking

- [x] 1.1 `AxisQualityKeys.last_resort` and `AXIS_QUALITY_KEY_LAST_RESORT` (`src/quality/axis-quality.h`); `fill_keys()` (`src/quality/axis-quality-decide.c`) sets it for a torrent whose seeders are exactly 0, never for seeders not known.
- [x] 1.2 `axis_quality_keys_compare()`: the key first, before the profile's order of qualities; the keys that follow order each half as before, so the order stays whole and the sort stays stable (the input position is still the last key).
- [x] 1.3 `axis_quality_explain_rank()`: "the other is a torrent with no seeders, which ranks after every other acceptable release, whatever its quality", which the grab's reason quotes ("Ranked 1 of 2 acceptable, above the next for ...").
- [x] 1.4 `ask_plugins()` (`src/acquire/axis-acquire-search.c`): a plugin's rank orders runs of one quality and one side of the key (`same_run()`), so it never lifts a torrent with no seeders.
- [x] 1.5 Checked, unchanged: the upgrade decision (`check_upgrade()` reads tiers, not the ranking), the imports and the Duplicates page (seeders not known), a grab by hand (the rank is only quoted), the search for the next best (a search like any other).

## 2. The words

- [x] 2.1 The manual search page's help of **Acceptable under the profile** (`src/web/axis-web-manual.c`).
- [x] 2.2 The quality profile form's help of **Within a place, take the smaller release first** (`src/web/axis-web-quality-form.c`).
- [x] 2.3 **Try a release name** and **Rules on the release name** (`src/web/axis-web-quality-pages.c`), and the profile's **Within a place** (`src/quality/axis-quality-profile.c`).

## 3. Tests

- [x] 3.1 `/quality/rank/no-seeders-last`: the issue's case, with the words; 1 seeder against none; seeders not known against none and against seeders; several with none; the only one accepted; Usenet of a lower quality under each protocol preference; a profile that takes the smaller first; the key itself. Seen to fail with the key switched off.
- [x] 3.2 `/movies/search/no-seeders-last-resort`: the automatic search grabs the WEB-DL with seeders and records why; when it fails, the search for the next best grabs the BluRay with none; a person grabs a torrent with no seeders by hand from a manual search. Seen to fail with the key switched off.
- [x] 3.3 `/movies/plugin/rank-no-seeders`: a plugin's rank moves a release with seeders up among its quality, and not a torrent with none.
- [x] 3.4 `fuzz-quality-profile`: a torrent with no seeders never ranks above another release; the key is set exactly for a torrent with 0 seeders; the check of the smaller first compares one side of the key only.

## 4. Documents

- [x] 4.1 The user guide (`docs/04-find-and-download-a-movie.md`, `docs/07-add-a-series.md`), `docs/PLUGIN-EVENTS.md`, the decision "Kind of source" in `openspec/project.md`, the quality-profiles spec.
