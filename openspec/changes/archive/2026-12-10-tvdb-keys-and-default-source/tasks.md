# Tasks

## 1. The session against the real API

- [x] 1.1 The client run against api4.thetvdb.com with the owner's key (design.md section 1): 25 requests, the key never printed or kept, every kept answer checked for the key and the token.
- [x] 1.2 `src/meta/axis-meta-tvdb-assumed.h`: each assumption confirmed, wrong or still assumed, and the absolute numbers' finding added.
- [x] 1.3 TheTVDB's placeholder for a missing poster is no poster (`AXIS_META_TVDB_MISSING_IMAGE`).
- [x] 1.4 `tests/tools/scrub-fixture.py --tvdb` (`tests/tools/scrub_tvdb.py`, with a self-test), safe on its own; the recordings in `tests/fixtures/tvdb/recorded/` keep TheTVDB's shape only and are written by `tests/tools/make-tvdb-recordings.py` from made-up series (`make check-made-up` runs it with `--check`), with their README; `check-made-up.py` refuses a TheTVDB identifier outside the made-up range in TheTVDB's own path forms.
- [x] 1.5 The hand-written episode pages and the stand-in's empty page in TheTVDB's real shape (the series' record in `data`).

## 2. Provider keys from the environment or a file

- [x] 2.1 `[metadata] tmdb_key`, `tvdb_key` and `tvdb_pin`, `AXIS_TMDB_KEY(_FILE)`, `AXIS_TVDB_KEY(_FILE)` and `AXIS_TVDB_PIN(_FILE)` in `axis-config.c`, with where each came from; `axis_config_get_provider_key()`, `axis_config_forget_provider_keys()`, `axis_config_ignore_provider_secrets()` for `--check-database`.
- [x] 2.1a A secret's file that is not text (a NUL byte, bytes that are not UTF-8) stops the start; GKeyFile's messages, which quote the line or the value, are never passed on.
- [x] 2.2 `axis_settings_give()` and `axis_settings_given_by()`: a secret given from outside the database, in effect, not writable, the stored one kept.
- [x] 2.3 The keys given at start (`give_provider_keys()` in `src/axisd/main.c`); a key the provider's rule refuses stops the start.
- [x] 2.4 The provider's state says what gives its key (`AxisMetaProviderStatus.key_given_by`); the refusal's words name it.
- [x] 2.5 The Settings page: a given secret named, no field, the stored one said to be unused; the Movie and TV details page: where each key comes from.
- [x] 2.6 `data/axis.conf.example`, `deploy/README.md` ("Provider keys"), the Compose and Kubernetes examples.

## 3. TheTVDB as a default source for new series

- [x] 3.1 The setting `tv.new_series_source` and `axis_tv_new_source()`.
- [x] 3.2 `numbering()` in `axis_tv_add()`: the form's choice, the default, the anime rule, a series on disk; TheTVDB's order fetched and required (`AXIS_TV_ERROR_NO_ORDER`).
- [x] 3.3 The Add form's "Seasons and numbering", and the handler's `numbering` field.
- [x] 3.4 The "Not added" page with "Try again" and "Add it with TMDb's numbering"; TheTVDB's whole order with a wait of its own (`AXIS_TV_TVDB_ORDER_WAIT_MS`), a record not had in time said as such; a numbering named as TheTVDB's refused for a series on disk.
- [x] 3.4a The Requests page offers the same two ways out for an approved request whose series could not follow TheTVDB (`axis_requests_try_again_numbered()`, `AxisRequestInfo.no_tvdb_order`).
- [x] 3.5 The series' history line, and the followed sources told at once.

## 4. Needs attention

- [x] 4.1 The notice for new series that are to follow TheTVDB without a key that works.

## 5. Records

- [x] 5.1 Tests: `/meta/tvdb/recorded/search`, `/meta/tvdb/recorded/series`, `/meta/tvdb/recorded/episodes`, `/meta/tvdb/recorded/page-loop`, `/meta/tvdb/recorded/remote-and-errors`, `/meta/tvdb/forms/image-refs`; `/config/secrets/provider-keys`, `/config/secrets/both-set`, `/config/secrets/not-text`, `/config/secrets/provider-ignored`, `/config/file/messages-quote-nothing`, `/config/secrets/environ-without`; `/settings/secrets/given`; `/web-settings/settings/secrets-given`; `/web-meta/tvdb/key-given`, `/web-meta/tvdb/pin-given`; `/daemon/setup/provider-keys-given`, `/daemon/database/check-database`; `/web/tv/default-source`, `/web/tv/default-source-waits`, `/web/tv/default-source-on-disk`, `/web/tv/anime-add`; `/web/requests/tvdb-order-missing`; `/web-attention/n3/provider-key-missing`; `make check-made-up` (the scrubber's self-test and the recordings' generator).
- [x] 5.3 Every daemon a test starts is kept off the network (`tests/axis-test-offline.h`).
- [x] 5.2 Spec deltas (metadata, deployment, tv, attention), `openspec/project.md`, the user guide (pages 03 and 07).
