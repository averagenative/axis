# Sort the four collection pages alike, and jump to a letter

## Why

Movies and TV could be sorted, each starting with what was added to the list last; Books and Music could not be sorted at all. In a long list of any of them the way to a title was page after page, or the filter.

## What changes

- Movies, TV, Books and Music offer the same orders in the row of the views: Title (the default), Recently added, Year and Size; Music has Artist too, and Books Author.
- "Recently added" is by when a title came into the library, not by when it was followed: the first of its present files to be linked or recognized. The older name of the order in an address, `added`, means the same.
- In order of title, artist or author, a row of letters above the list (# and A to Z) links to the page each letter begins on, within the tab and the filter.
- The order is in the address, and the last one chosen is remembered beside the view, for each account and list.
- Orders, counts, letters and pages are cut in the database, sixty entries a page as before.

## Decisions

- Music starts by title: it listed albums by title before, and the four pages then agree. Artist is one press away and remembered.
- A leading article is not passed over: the movie list never did.
- The letter is that of the first character without its accent. # leads to the first entry of any other kind; where those stand is up to the database's collation.
- No new index. With 30,000 titles a page took 0.1 to 0.3 seconds for Movies, Books and Music and 0.8 seconds for TV, whose states are worked out from its episodes as before; no list needs an index for its order at that size.

## What does not change

- What the cards show, and the lists of what is wanted.
- No filter by genre, decade, author, series or artist.

## Impact

- One migration, `list_sort`: a column for the order in `user_list_view`.
