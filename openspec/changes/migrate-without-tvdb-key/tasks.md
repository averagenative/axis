# Tasks

## 1. The strict check

- [x] 1.1 `axis_arr_series_tvdb()` in place of `axis_arr_series_ready()`; the reading of a Sonarr is no longer refused without a key, and the error `AXIS_ARR_ERROR_NO_TVDB_KEY` and the skip "No TheTVDB key in Axis" are gone.
- [x] 1.2 The reading without a key: a series matched by its title, then TMDb's full record and the episodes of each season (`read_own_episodes()`), within `AXIS_ARR_SEASONS_MAX` and `AXIS_ARR_SEASONS_A_SERIES`.
- [x] 1.3 `axis_arr_numbering_check()` and `axis_arr_fault_text()` (`src/arr/axis-arr-numbering.c`): the seven rules of design.md in one statement.
- [x] 1.4 The preview: the skip `AXIS_ARR_SKIP_NUMBERING` with the episode at fault, "Not looked up yet" for what was not read or for a plan read under the other numbering, the numbering in the choices' digest, and the faulted series in the digest.
- [x] 1.5 The run: the series under its provider's own numbering, no TheTVDB ids handed to the TV module, the check made again in the series' transaction.
- [x] 1.6 A later run under TMDb's numbering (relink_batch(), the decision's source).
- [x] 1.7 No absolute numbers compared under a numbering that is not TheTVDB's (`axis_tv_bring()`, the preview).
- [x] 1.8 The pages: the connection's note, the preview's notice and words, and the words of a run under TMDb's numbering.

## 2. The links

- [x] 2.1 `axis_web_arr_migrate_offered()` and `axis_web_arr_migrate_hint()`.
- [x] 2.2 The setup guide's step about what is already on disk.
- [x] 2.3 The empty Movies list and the empty TV list.

## 3. The held titles of a forgotten connection

- [x] 3.1 `axis_arr_forgotten_review()` and `axis_arr_forgotten_start()`.
- [x] 3.2 The card on the Migrate page and `/migrate/held`, registered before the routes with a connection's number.
- [x] 3.3 The two notices of Needs attention.
- [x] 3.4 The words of "Forget this connection".

## 4. Records

- [x] 4.1 Tests: `tests/test-web-sonarr-strict.c`, and `/web-sonarr/reading/no-tvdb-key`, `/web-sonarr-run/run/renumbered`, `/web-arr/run/forgotten-held`, `/web-arr/links/empty-list`, `/web/tv/empty-list`, `/web/setup/migrate-link`, `/web-attention/source/migration`.
- [x] 4.2 Spec deltas (arr-migration, tv, attention), `openspec/project.md`, the user guide.
