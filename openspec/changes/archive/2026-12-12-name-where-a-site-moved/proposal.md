# Name where a site that moved points, and YTS's new default

## Why

On 2026-12-12 the default address Axis offered for a new YTS indexer answered with a permanent redirect to another domain, and so did YTS's other known domains. Axis does not follow a redirect from an indexer's address to another one, and says "YTS redirects to another address, which Axis does not follow: if the site has moved, change its address here". The message does not say where the site points, so a person has to find the new address elsewhere (issue 42). YTS's API, at the domain the redirect leads to, answers that its base address is moving to another host, which answers the same API.

## What changes

- The default address of a new YTS indexer is the host its API names as its base address (`AXIS_INDEXER_YTS_ADDRESS`; `tests/fixtures/sites/README.md` says what was seen). Axis asks its `/api/v2` there, as before.
- When a site, or a definition's site, redirects to another address and Axis does not follow, the message names where it points: the scheme and the host only (`https://new-home.example`), read from the redirect's Location, so that a person can copy it. The Location is untrusted: it is named only when it is plain printable ASCII of at most 4096 bytes, its scheme is http or https, its host is a DNS name or an IPv4 address of letters, digits, dots and hyphens (labels of 1 to 63 characters, 253 in all, lower-cased), and it names no port but its scheme's own. Otherwise the message is the one it was. No port, path, query, user or fragment is named.
- The page shows the message as text, as it shows every indexer message.

## What does not change

- Axis follows no redirect from an indexer's address to another one, and asks nothing there.
- An indexer's stored address is never rewritten: an indexer stored at the earlier default keeps it ("A stored address is kept when a kind's default changes").
- No migration, table, column or setting.

## Impact

- Code: `src/indexer/axis-indexer-sites.h` (the default), `src/indexer/axis-indexer-kind.h` and `src/indexer/axis-indexer-conn.c` (`axis_indexer_moved_to()`, `AxisIndexerReply.moved_to`), `src/indexer/axis-indexer-sites.c` and `src/indexer/axis-indexer-cardigann.c` (the messages).
- Tests: `tests/test-indexer-sites.c` (`/sites/moved-to`; the moved site's message), `tests/test-indexer-cardigann.c` (a definition's site that redirects).
- Docs: `docs/03-connect-indexers-and-download-clients.md` (What can go wrong), `tests/fixtures/sites/README.md`.
- Specs: indexers.
