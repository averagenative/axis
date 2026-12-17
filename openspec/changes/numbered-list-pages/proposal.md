# Number the pages of lists, with a Last link

## Why

Lists said "Next page" and nothing else. A person looking for something deep in a long list could not jump to it or see how long the list was.

## What changes

- One pager under every list that has one: First, Previous, the page numbers (the current page and two either side, the first and the last, and a gap between), Next, Last, and "Page 6 of 22". Every item is a plain link; the current page and an end that leads nowhere are not links. On a narrow screen only the current page and its neighbours stay among the numbers.
- Numbered where the number of pages is known: Movies, TV, Wanted episodes, Books, the book search (the smaller of the provider's count and the 100 pages Axis asks for), Discover and Hidden from Discover, the migrated lists of a Radarr or Sonarr connection, and a title's files with no link.
- A list that pages by a cursor or over rows that are not counted (the library's folders and files, histories, jobs, conversion runs, the review lists) has the same row with First, Previous and Next only.
- Movies, TV, Wanted and Books take `page=N`. The `after` and `before` addresses still answer, and show the cursor row.

## What does not change

- No migration. No new count over a large table.
