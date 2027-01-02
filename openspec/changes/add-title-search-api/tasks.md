# Tasks

## 1. The engine

- [x] 1.1 `axis_requests_add_decided()` takes a book: its whole record read first, then one transaction under the title's lock: closed, managed, the defaults for requested books, the look-alike check with nothing shown (`AXIS_REQUESTS_ERROR_SAME_BOOK` with `alike_title_id`), and `axis_books_add_on()`.
- [x] 1.2 `axis_requests_add_album_decided()`: an album added to Music with the defaults for albums added through the API, Get this album on, under the placing lock of the title; an album Music has is left as it is.
- [x] 1.3 The defaults `requests.music_root` and `requests.music_profile` (settings of the Requests module, no migration), read and stored with the others (`keep_music`), and their row on the Defaults card while the Music module is on.
- [x] 1.4 `axis_requests_set_music()` and `axis_requests_music_on()`; the daemon gives the layer its Music module.

## 2. The operations

- [x] 2.1 `list_request_kinds`, `search_titles` and `get_title` in the table (`src/api/axis-api-ops-titles.inc`), with their schemas, errors and examples; the area "Titles".
- [x] 2.2 `add_book` and `add_album`, scope `add`, by `title_id`, with answers of their own (`AddedBook`, `AddedAlbum`) so that the closed `kind` of `AddedTitle` does not grow.
- [x] 2.3 `for` on every add: bounded text added to the actor in the title's history.
- [x] 2.4 The reads (`src/api/axis-api-search.c`): the providers chosen as add_movie's and the engine's own search choose them, the share of book look-ups of the token's maker, the album search from the store and from MusicBrainz behind the call, the adult filter, the state with what Axis manages and what is closed, the authors, the artist credit, the poster addresses (none of Hardcover's), and a series' seasons read from its full record.
- [x] 2.5 The engine gets the Music module (`AxisApiEngine.music`).
- [x] 2.6 The API's version 1.3; the scope's words on the token page and in `get_token`; `docs/api/` written again; `docs/api/conventions.md` says where posters come from and what free text is taken.
- [x] 2.7 Tests: `tests/test-api-search.c`; the tables of adding operations in `tests/test-api-unit.c` and `tests/test-api-titles.c`.
- [x] 2.8 Tests of the Defaults card's row for albums (`tests/test-web-requests.c`).

- [x] 2.9 The budget of title searches of a minute, which add-automation-api planned (its task 2.7): 30 for a token and 60 in all, in memory (`api/axis-api-limits.c`), taken by the gate and given back for a search that asked no provider; an album's ask of MusicBrainz after every other (`axis_meta_music_ask_last()`), and at most two calls waiting for it at once.
- [x] 2.10 `for` cut so that who added a title is at most 200 bytes, and refused with a character that changes the direction of text.
- [x] 2.11 get_title reads a series' record again by the rule of staleness of its page, says `stale`, and looks at the adult mark after the read.
- [x] 2.12 Two look-alike books added at the same moment: the second is refused. A repeat at the token's limit is answered with `added` false. An import folder of Music is no folder for albums.
- [x] 2.13 Tests of 2.9 to 2.12 (`tests/test-api-search.c`, `tests/test-api-unit.c`, `tests/test-meta-unit.c`, `tests/test-web-requests.c`).

## 3. The guides

- [x] 3.1 `docs/35-drive-axis-from-an-agent-or-script.md`: offer a window to ask for titles; the errors; the Verified note.
- [x] 3.2 `docs/20-let-other-people-ask-for-titles.md`: the Defaults card's row for albums, and a pointer to the API.
- [x] 3.3 `add-automation-api`: `search_titles` and `get_title` are built (task 2.6, in part).

## 4. For the owner

- [ ] 4.1 The owner decides whether the scope `add` covers books and albums.
- [ ] 4.2 The owner decides on `for`.
- [ ] 4.3 The owner decides on the defaults for albums added through the API.
