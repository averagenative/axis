# The git trees fallback for the Jackett fetch

## Why

Axis lists Jackett's definition files through GitHub's contents API, which gives at most 1,000 files of a folder. Jackett's definitions folder is near that number and grows. A list of exactly 1,000 files may be a part of the folder, and until now Axis kept it, with a warning that some definitions may be missing, so a person could not fetch the ones that were cut.

## What changes

- When the contents answer holds 1,000 entries or more, Axis asks GitHub for the repository's git tree at the same commit (`/git/trees/<commit>?recursive=1`) and takes the folder's own files from it. A folder under the limit costs the same two requests as before.
- Only entries directly in the folder are taken: files of other folders, of folders below it and of look-alike folder names are not entries of the list. A folder, or a file with a name Axis does not take, is counted as left out, as in the contents answer.
- A tree that GitHub says it cut, that does not say whether it is whole, that is not a tree, or that holds more files of the folder than Axis reads, is refused with a sentence that says so, and "Nothing was changed.". The list kept before stays. A partial list is never taken for the whole one, and a list read through the trees is never marked as cut.
- Nothing else about the requests changes: the same host, GET only, no credentials, the answer's size cap, the timeouts and the outbound binding.

## What does not change

- The database. There is no migration.
- Logins and the browser-challenge helper for site definitions: they are Later.
- A file is still fetched at the commit of the list, and its bytes must have the blob id the list gave.

## Impact

- Code: `src/indexer/axis-indexer-jackett.c`, `src/indexer/axis-indexer-jackett-parse.c`, `.h`.
- Tests: `tests/test-web-jackett.c`, `tests/fuzz/fuzz-indexer-jackett.c`.
- Docs: `docs/18-fetch-site-definitions-from-jackett.md`, `openspec/project.md`.
- Specs: indexers.
