## 1. Orders and letters
- [x] 1.1 One shared cut of a list in the database: order, counts of the states, letters, page (`src/meta/axis-meta-list.c`)
- [x] 1.2 One shared sort control and row of letters (`src/web/axis-web-titles.c`), styled in axis.css
- [x] 1.3 Movies, TV, Books and Music use them
- [x] 1.4 The order is remembered beside the view (migration `list_sort`)
- [x] 1.5 Release date by the full date, and Oldest release
- [x] 1.6 "In your library only" on the results of a search (`src/web/axis-web-search.c`, a finder of each module)
- [x] 1.7 Filters by genre, decade, author, series and artist (one set of conditions in `src/meta/axis-meta-list.c`, one form in `src/web/axis-web-titles.c`)

## 2. Proof
- [x] 2.1 One set of checks run for each of the four pages, and the states worked out in the database held against the derived ones
- [x] 2.2 The guide pages
- [x] 2.4 The switch against stand-in providers, which receive no request
- [ ] 2.3 Look at the four pages in a browser and on a phone
