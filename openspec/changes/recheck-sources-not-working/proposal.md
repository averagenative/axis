# Ask an indexer that is not working again

## Why

An indexer's state changed only when a search or a person's test used it. One failed contact, for example while the indexer's container restarted, left the indexer marked as not answering until someone searched or selected **Test**. The notice "The indexer NAME has not answered for 30 minutes" counted the time since that first failure, and any later contact, even one of the same search a second later, was taken as the second contact it needs. So a restart followed by a quiet half hour sent a notice for an indexer that had answered again within seconds (issue 35).

## What changes

- A new upkeep job, `indexers.recheck`, runs every minute on the maintenance queue. It tests each switched-on indexer that does not answer, or fails, as **Test** does, once its last contact is as long ago as it had then been not working: one minute at first, then longer, at most 10 minutes. An indexer that answers is working again.
- It leaves alone an indexer that refused its key, one that is switched off, one held because the site asked Axis to wait or its allowance is used up, and one Axis holds for its pages or a browser challenge (that hold has its own notice, and a test that only reaches the site must not end it).
- The indexer's notice needs a failed contact at least 30 minutes after the first one. The time alone, or several contacts of one search, are not enough.

## What does not change

- The database. There is no migration: `not_working_since` and `last_checked_at` already say what is needed.
- Download clients. The download tracking job already polls every followed client every minute, so a client that answers again is working again within a minute, and its notice counts from failed polls.
- A refused key is still a notice at once.

## Impact

- Code: `src/indexer/axis-indexer.c`, `axis-indexer-search.c`, `axis-indexer-store.c`, `axis-indexer.h`, `src/web/axis-web-indexers.c`, `src/web/axis-web-attention.h`.
- Tests: `tests/test-indexer.c`, `tests/test-web-attention.c`, `tests/test-web-indexers.c`.
- Docs: `docs/03-connect-indexers-and-download-clients.md`, `docs/19-see-what-needs-your-attention.md`, `openspec/project.md`.
- Specs: attention, indexers.
