# Axis no longer ships the TorrentProject definition

## Why

The built-in definition `axis-torrentproject` asks TorrentProject's site at the one address it names. On 2026-12-11 that address answered with a parked domain's page, so an indexer made from it is put on hold for pages that no longer look as expected and finds nothing. A built-in definition that cannot work should not be offered on a fresh installation (issue 73). The owner decided to take it out of the built-in definitions.

## What changes

- `data/definitions/axis-torrentproject.yml` is removed, with its fixtures and fuzz seeds. Axis ships three built-in definitions: LimeTorrents, TheRARBG and Torrents-CSV.
- Axis keeps a list of the built-in definitions it no longer ships, each with its name and why (`axis_indexer_shipped_retired()`): TorrentProject, because the site is gone. Its id is never shipped again.
- In an installation that ran an earlier Axis, the definition's row (its last copy) and an override may be stored, and indexers may run it. Nothing of it runs, neither the stored copy nor the override: a search, a test, a check and a fetch of such an indexer are refused without a request, in one sentence: "Axis no longer ships the TorrentProject site definition because the site is gone, so this indexer asks nothing and you can delete it." A search of every indexer passes it over with the reason "Axis no longer ships its site definition".
- At every start, Axis switches off each indexer that runs a definition it no longer ships, keeping the indexer with its name and address, and says so in the log. Once no indexer runs it, the start removes the definition's row and its override, and says so in the log.
- The indexer's page and its row on the Indexers page show the sentence. The definition is listed as "No longer shipped", "Built into an earlier version of Axis", not usable, with "Axis no longer ships this site definition because the site is gone: delete the indexers that run it, then remove it." No form adds an indexer from it.
- `axisd --check-definition axis-torrentproject` says that Axis no longer ships the built-in definition of that id, and why.

## What does not change

- An indexer is never deleted by Axis, and its row keeps its name, address and settings.
- No migration, table, column or setting.

## Impact

- Code: `src/indexer/axis-indexer-shipped.c` and `.h` (the list), `src/indexer/axis-indexer-definitions.c` (`axis_indexer_definition_in_use()`, `info_of()`, `retire()` at start), `src/indexer/axis-indexer-store.c` and `src/indexer/axis-indexer.h` (`definition_gone` of a source, `retired` of a definition), `src/indexer/axis-indexer-conn.c` (the refusal), `src/indexer/axis-indexer-fanout.c` (passed over), `src/indexer/axis-indexer-def-check.c`, `src/web/axis-web-indexers-pages.c`, `src/web/axis-web-indexers-definitions.c`.
- Tests: `tests/test-indexer-builtin.c` (`/builtin/no-longer-shipped`; the drift and check tests read LimeTorrents), `tests/test-web-definitions.c` (`/web/definitions/no-longer-shipped`; the check page reads LimeTorrents), `tests/test-web-indexers.c`.
- Docs: `docs/03-connect-indexers-and-download-clients.md`, `docs/CONTRIBUTING-definitions.md`, `tests/fixtures/builtin/README.md`.
- Specs: indexers.
