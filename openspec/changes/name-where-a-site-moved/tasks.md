# Tasks

## 1. The default

- [x] 1.1 YTS's default address is its API's (`src/indexer/axis-indexer-sites.h`, `tests/fixtures/sites/README.md`); its form's help says it is its API's address.

## 2. The message

- [x] 2.1 `axis_indexer_moved_to()` reads a redirect's untrusted Location into "scheme://host", or nothing; the connection keeps it in the reply of a redirect it did not follow.
- [x] 2.2 A site's and a definition's site's redirect message names it when there is one.

## 3. Tests

- [x] 3.1 `tests/test-indexer-sites.c`: `/sites/moved-to` (what is named and what is not: paths, queries, users, ports, other schemes, hosts that are not plain, %-encoding, IPv6, lengths); a moved YTS's state message names where it points.
- [x] 3.2 `tests/test-indexer-cardigann.c`: a definition's site that redirects its search to another host is named; one at a port that is not its scheme's is not.

## 4. Documents

- [x] 4.1 `docs/03-connect-indexers-and-download-clients.md` (What can go wrong), `tests/fixtures/sites/README.md`.
