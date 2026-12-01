# TheTVDB, in part: a session against the real API, provider keys from the environment or a file, and TheTVDB as a default source for new series

## Why

Item 21 of the 1.0 list. Three things kept TheTVDB from being usable as more than a second source of episodes.

- Axis's TheTVDB client had never talked to TheTVDB. Its fixtures were written from the documentation, and everything the documentation left unsaid was a guess, collected in `src/meta/axis-meta-tvdb-assumed.h`. Nothing about TheTVDB could be built on until a session with a real key settled them.
- A provider's key could be set only on the Settings page, which keeps it in the database. Containers keep their secrets in files (Docker and Podman secrets, Kubernetes Secrets), and Axis already reads its database URL, the first administrator's password and the metrics token that way. The providers' keys did not follow.
- A new series always followed TMDb's numbering, unless it came from Sonarr with a key or was marked as anime. Release names follow TheTVDB's aired order more often, so an owner whose indexers number that way had to change each series' numbering after adding it.

## What changes

- **The session.** Axis's own client (the provider compiled with a capture hook, through the real metadata layer, its limiter, its login and its token) ran against api4.thetvdb.com with the owner's key on 2026-11-30: 25 requests at under one a second. Each assumption is now confirmed, corrected, or still assumed, in `axis-meta-tvdb-assumed.h` and in design.md. One fix in the code: TheTVDB's placeholder picture for "no poster" is taken as no poster. TheTVDB's answers are kept as recordings of their shape only (`tests/fixtures/tvdb/recorded/`), every value made up by `tests/tools/make-tvdb-recordings.py`; a new TheTVDB mode of `tests/tools/scrub-fixture.py` makes a new answer safe to study; and the hand-written episode pages take the shape TheTVDB really gives.
- **Keys from the environment or a file.** `AXIS_TMDB_KEY_FILE` and `AXIS_TVDB_KEY_FILE` name a file holding the key; `AXIS_TMDB_KEY` and `AXIS_TVDB_KEY` give it; `tmdb_key` and `tvdb_key` in a new `[metadata]` group of the configuration file give it too. TheTVDB's subscriber PIN comes the same ways (`AXIS_TVDB_PIN_FILE`, `AXIS_TVDB_PIN`, `tvdb_pin`). A secret's file must be text, and no message about the configuration file quotes a line of it. The naming and the rules are those of the other secrets: the environment wins over the file, a variable and its `_FILE` form together stop the start, a file is read once at start. A key given so wins over a key stored on the Settings page. The Settings page and the Movie and TV details page name the variable that gives the key, never the key, and offer no way to change it. The examples show the keys as optional secrets.
- **The default source for new series.** A TV setting, "Seasons and numbering of a new series", chooses TMDb's numbering (the default) or TheTVDB's aired order. TheTVDB's is used only while Axis has a TheTVDB key that TheTVDB has not refused. The Add form says which numbering the series takes and, with a working key, offers the other one for this series alone. A series added under TheTVDB's order takes TheTVDB's aired order as its episodes from the start, and everything downstream follows it as it does for a series migrated from Sonarr. When TheTVDB's order cannot be had at add time (it has a wait of its own, since a long series has several pages), the series is not added: the page says why and offers "Try again" and TMDb's numbering for it, and the Requests page offers the same for an approved request. Needs attention has a notice when the setting asks for TheTVDB and its key does not work.

## What does not change

- The database. No migration: the setting is a row of `setting`, and a series' numbering is `series.episode_source`, as before.
- A series already added keeps its numbering, whatever the setting becomes. Changing a series' numbering, TheTVDB's other orders, and identification under both sources stay Later.
- A series managed where its files are keeps the numbering that its files were read under.
- A series migrated from Sonarr follows the numbering migration gives it.
- TheTVDB stays a secondary provider: it never makes a title, and is not searched by name or used by identification. Its artwork is still never shown.
- No key or PIN is shipped.

## Impact

- Code: `src/core/axis-config.c` (the `[metadata]` keys and PIN and their variables, secret files as text, GKeyFile's messages), `src/core/axis-settings.c` (a secret given from outside the database), `src/axisd/main.c` (the keys given at start; `--check-database` ignores them), `src/meta/` (the key's and the PIN's origin in the provider's state, the refusal's words, the placeholder poster, the assumptions file), `src/web/axis-web-settings-page.c` and `src/web/axis-web-meta.c` (where a key comes from), `src/modules/tv/axis-tv.c` and `axis-tv-web.c` (the setting, the numbering of a new series, the order's wait, the Add form, the "Not added" page, the notice), `src/requests/` and `src/web/axis-web-requests.c` (the ways out on the Requests page).
- Tests: `tests/test-meta-tvdb.c` (`/meta/tvdb/recorded/*`), `tests/test-config.c`, `tests/test-settings.c`, `tests/test-web-settings.c`, `tests/test-web-meta.c`, `tests/test-daemon.c`, `tests/test-web-tv.c`, `tests/test-web-requests.c`, `tests/test-web-attention.c`; every daemon a test starts kept off the network (`tests/axis-test-offline.h`); the recordings' generator and the scrubber's self-test in `make check-made-up`.
- Specs: metadata, deployment, tv, attention.
- Documents: `deploy/README.md`, the Compose and Kubernetes examples, `data/axis.conf.example`, the user guide (pages 03 and 07), `openspec/project.md`.
