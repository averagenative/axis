# Sort the four collection pages alike, and jump to a letter

## Why

Movies and TV could be sorted, each starting with what was added to the list last; Books and Music could not be sorted at all. In a long list of any of them the way to a title was page after page, or the filter.

## What changes

- Movies, TV, Books and Music offer the same orders in the row of the views: Title (the default), Recently added, Release date, Oldest release and Size; Music has Artist too, and Books Author.
- "Recently added" is by when a title came into the library, not by when it was followed: the first of its present files to be linked or recognized. The older name of the order in an address, `added`, means the same.
- "Release date" is the full date that is stored (a series: the day its first episode aired), newest first, and "Oldest release" is the other way round. Where only a year is stored it counts as January 1 of it; what has neither is last in both. `year`, in an address or remembered, means Release date.
- Each list can be narrowed by what is stored of its titles: a decade; for Movies and TV a genre; for Books an author and a series; for Music an artist. The filters are plain parameters of the address, fit together, and are kept by the orders, letters, tabs, views and pages. One line says what is filtered, with one "Clear filters".
- The results of a search have a switch, "In your library only" (`library=1` in the address): the modules look among what they have a file of, and no provider is asked for anything.
- In order of title, artist or author, a row of letters above the list (# and A to Z) links to the page each letter begins on, within the tab and the filter.
- The order is in the address, and the last one chosen is remembered beside the view, for each account and list.
- Orders, counts, letters and pages are cut in the database, sixty entries a page as before.

## Decisions

- Music starts by title: it listed albums by title before, and the four pages then agree. Artist is one press away and remembered.
- A leading article is not passed over: the movie list never did.
- The letter is that of the first character without its accent. # leads to the first entry of any other kind; where those stand is up to the database's collation.
- An author, a series and an artist are typed and found by the server, since a collection can have thousands; a genre and a decade are chosen from those the list has.
- Filters are not remembered for an account: a list that hides titles unasked is a surprise.
- The switch of the search is not remembered: no setting of a person fits it without a migration, and a search that hides the rest of the world unasked is a surprise. It starts off.
- The modules find the library's titles by name themselves, each with one statement, and the figures that mark a title as "in your library" on every card decide what is shown: the switch can show nothing that such a card would not say.
- No new index. With 30,000 titles a page took 0.1 to 0.3 seconds for Movies, Books and Music and 0.8 seconds for TV, whose states are worked out from its episodes as before; no list needs an index for its order at that size. With 40,000 titles (test build, in memory) every order took 0.15 to 0.35 seconds, 1.1 for TV, a filtered list no longer than a whole one, and a search of the library 0.01 to 0.17. `meta_title_by_year` serves no page any more and is left as it is.

## What does not change

- What the cards show, and the lists of what is wanted.
- No genre of a book or an album: Open Library, Hardcover and MusicBrainz are not read for any, so none is stored.
- The pages of what is wanted have the name filter alone.

## Impact

- One migration, `list_sort`: a column for the order in `user_list_view`.
