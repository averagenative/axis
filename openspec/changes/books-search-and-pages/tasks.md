# Tasks: What a person has first in the search, and a book's page that reads well

Tests use made-up titles and names only.

## 1. The description

- [x] 1.1 `src/web/axis-web-description.c`: marks of bold and emphasis read into elements, the text only ever set as text; the fold; whether a heading holds the subtitle.
- [x] 1.2 The title page of a book and the book's page in Books: the description first in the card, the subtitle only when the heading lacks it. The search card's overview of a book reads the marks too.

## 2. The library in the search

- [x] 2.1 `axis_web_add_title_actions_full()`: a module says which titles the person has and which page is its own, from the figures it has read for the cards.
- [x] 2.2 The search page: "In your library" first in each kind, also a title that was beyond the first page of cards; the card opens the module's own page, with the way back.
- [x] 2.3 The button on the title page (`axis_web_library_piece_new()`), for Books and Music; Music has a part on cards and title pages for the first time.
- [x] 2.4 "Back to the search results" on a book's and an album's page.

- [x] 2.5 A series that Axis manages or has on disk: its card opens its page in TV, with the way back, and the title page has the one button to it.

## 3. Tests and documents

- [x] 3.1 `tests/test-web-description.c`: Marks of emphasis; A hostile description; A long description; A subtitle in the heading.
- [x] 3.2 `/web/books/search-in-library` and `/web/books/description`; `/web/books/three-media-types` expects a label on the card.
- [x] 3.3 `/web/music/search-in-library`.
- [x] 3.4 Guide pages 04, 29 and 39.
- [x] 3.5 `/web/tv/search-in-library` and `/web/tv/disk/search-in-library`; guide pages 04, 07 and 16.

## 4. Open

- [ ] 4.1 Covers for results without one: verify a source first (an edition's image at Hardcover, or Open Library by ISBN within its limit).
