## When the fallback is taken

`axis_jackett_parse_listing()` already says `cut` when the answer holds `AXIS_JACKETT_LISTING_CAP` (1,000) entries or more, or when more than `AXIS_JACKETT_MAX_ENTRIES` are read. That is the signal. GitHub's contents answer has no truncation flag, so the count is the only one.

## Why the whole tree

The trees API takes a tree or a commit, and a folder's own tree id is not known without walking from the root. One request for the commit's tree with `recursive=1` gives every path, at the commit that the list is read at, so a file fetched later is still the one listed. The answer is some hundreds of kilobytes for Jackett's repository, and is held to the same 8 MiB cap as the contents answer, so a larger one is refused as too large. GitHub cuts a recursive tree at 100,000 entries or about 7 MB and says so in `truncated`; `axis_jackett_parse_tree()` refuses then, and when the field is missing.

## What is refused and what is kept

The list is replaced only after a complete read (`store_listing()` runs after the tree is parsed). Any failure of the second request, or of reading its answer, ends the refresh with an error and writes nothing, so the list kept and the definitions installed stay as they were. A refusal for the rate limit reads as it does for the first request.

## Left out

Entries of the tree that are not directly in the folder are not counted as left out: they are not entries of the folder. A tree entry directly in the folder that is a folder or has a name Axis does not take is counted, as in the contents answer.
