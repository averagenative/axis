# Tasks

## 1. Asking again

- [x] 1.1 `axis_indexer_source_recheck_due()`: switched on, not answering or failing, not held, and the wait (as long as it had then been not working, one to ten minutes) over.
- [x] 1.2 `axis_indexers_recheck()` tests each one that is due, and the job `indexers.recheck` runs it every minute.

## 2. The notice

- [x] 2.1 The indexer's notice needs a failed contact at least 30 minutes after the first one.

## 3. Tests

- [x] 3.1 `/indexer/recheck/due` (the waits, and what is not asked), `/indexer/source/asked-again` (a stand-in Prowlarr that stops and starts answering), `/web/indexers/expiry-job` (the job and its schedule).
- [x] 3.2 `/web-attention/recheck/indexer-asked-again` (one search during a restart, then the contact 40 minutes on), `/web-attention/review/switched-on-again`, `/web-attention/n2review/indexer-held-past-its-hour` (the job leaves Axis's hold alone).

## 4. Documents

- [x] 4.1 The user guides (`docs/03-connect-indexers-and-download-clients.md`, `docs/19-see-what-needs-your-attention.md`), the attention and indexers specs, `openspec/project.md`.
