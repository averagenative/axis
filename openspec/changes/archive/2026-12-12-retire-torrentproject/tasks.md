# Tasks

## 1. Taking it out

- [x] 1.1 Remove `data/definitions/axis-torrentproject.yml`, its fixtures in `tests/fixtures/builtin/` and its seeds in `tests/fuzz/corpus/fuzz-def-trace/`; `tests/fuzz/make-def-trace-corpus.sh` makes the seeds of the three left.
- [x] 1.2 The list of retired built-in definitions, with each one's name and why (`src/indexer/axis-indexer-shipped.c`).

## 2. An indexer an earlier Axis made from it

- [x] 2.1 Nothing of a retired definition runs (`axis_indexer_definition_in_use()`); a search, a test, a check and a fetch of its indexer are refused with the sentence before any request; a search of every indexer passes it over.
- [x] 2.2 At start: its indexers switched off, its rows removed once no indexer runs it, both said in the log.
- [x] 2.3 The pages: the sentence on the indexer's page and in its row; the definition listed as no longer shipped and not usable, with no form to add an indexer.
- [x] 2.4 `axisd --check-definition` names it as no longer shipped.

## 3. Tests

- [x] 3.1 `tests/test-indexer-builtin.c`: the three built-in definitions; `/builtin/no-longer-shipped` with the rows an earlier Axis leaves (its last copy, an override, an indexer): refused and passed over with no request, not made failing, switched off and kept at start and said once, listed as no longer shipped and not removed while run, no indexer added from it, its rows removed at the start after the indexer is deleted; the drift and check-command tests on LimeTorrents and a made-up site's release page.
- [x] 3.2 `tests/test-web-definitions.c`: `/web/definitions/no-longer-shipped` (the indexer's page, its row, the definition's row and page); the check page on LimeTorrents's feed.

## 4. Documents

- [x] 4.1 `docs/03-connect-indexers-and-download-clients.md` ("A built-in site that Axis no longer ships", the tables, Verified), `docs/CONTRIBUTING-definitions.md`, `tests/fixtures/builtin/README.md`.
