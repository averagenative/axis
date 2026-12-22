# The lists of Discover and of the request portal show the viewer's languages

## Why

Discover's lists, and the request portal's, come from the details provider's worldwide popularity. A film that is a hit in one country stands near the top for people who will never watch it. The owner wants the lists to show the titles in the languages of the person who looks, as their browser asks for them. A feed for a viewer in the United States was also short once filtered: of 60 stored series on the air, 24 were in English.

## What changes

- **The filter.** A list of the provider (popular, trending, released, now, upcoming, top rated) shows by default the titles whose original language is one of the languages that the viewer's browser asks for: the primary parts of `Accept-Language`, without the region, best first by the header's weights, at most five (`en-US,en;q=0.9` is English). A title with no known original language is shown. A header that is missing, or has nothing usable, gives no filter. The filter is one more condition in the statement that reads a page of the stored snapshot, so the counts ("Showing 1 to 20 of 45 movies.") and the paging are of what is shown. Recommendations, search, a title's own page and everything outside these lists are not filtered.
- **The header's reader.** One function, `axis_accept_language_parse()` (`src/core/axis-accept-language.c`), reads it, for the daemon and for the portal alike: at most 512 bytes of printable ASCII (else nothing), at most 32 entries, a tag of letters and digits in groups of one to eight, a primary part of two or three letters, a weight of 0 to 1 with at most three decimals (an entry that is `*`, weighs 0, or is malformed is passed over), `nb` and `nn` read as `no` (the code TMDb gives Norwegian). The result is a vector of at most five codes of two or three lower-case letters. Nothing of the header is kept, logged or stored.
- **The choice on Discover.** The filters gain "Original language": the browser's own as the default, named ("English (your browser's)", or "French, English (your browser's)"); "Every language"; and each other language that the stored list has, by name. It is the query parameter `language` (`all`, or a code), kept by the list tabs, the paging links and the way back after Add or Hide from Discover, and not remembered between visits. Without a usable header the box offers "Every language" first and no "your browser's". When the filter leaves a list empty, the page says which language it filtered by and links "Show every language". The box is not shown on Recommended.
- **The choice in the portal.** A link without script: "Show every language" under the list (`/?language=all`), which the tabs and the paging keep, and "Show only my languages" back. An empty list under the filter says so and offers "Show every language". With no usable header the portal shows no link. Search and a title's page are not filtered.
- **The portal's wire.** The portal reads the header itself with the same reader and sends the daemon, in `browse` only, the optional member `languages`: one to five codes of two or three lower-case letters, each once. The daemon's reader checks the member again and refuses the whole body for a member that breaks that, as it refuses any member it does not define. A portal from before sends no such member and its lists are not filtered. Because the daemon refuses a member it does not define, a new portal with an older daemon is refused on `browse`: the portal and the daemon run from the same image, as the examples do. The protocol number stays 1.
- **More pages kept.** The default of `discover.pages` goes from 3 to 5, its maximum, because the filter leaves fewer titles of each page. An installation that set the number keeps its own. A refresh asks the provider for each list's pages: with five, 6 lists of movies and 4 of series make 50 requests, plus 2 for the genres, 52 in all, against 32 with three; the provider's own budget in Axis is 20 requests a second with a burst of 10 and no daily limit, so a refresh takes about three seconds of budget, once in 12 hours by default. Recommendations are still at most `discover.recommend_per_run` requests a run.
- **The guide.** Discover's language box, a part "Get lists for your country" (the setting "Region (TMDb)" under "Movie and TV details", which lists carry it, and that popularity itself is worldwide), and the portal's link.

## What does not change

- No migration: `meta_title.original_language` is stored already, from the provider's brief records.
- The request portal's protocol number, the other ten operations, and what the portal keeps in memory.
- Who may see what: the lists are read by anyone who may look, as before.

## Impact

- Capabilities: `discover` (the default of the pages, and the filters), `portal` (the languages).
- Code: `src/core/axis-accept-language.c` and `.h`, `src/discover/axis-discover.c`, `.h` and `axis-discover-read.c`, `src/web/axis-web-discover.c`, `src/web/axis-web-title.c` (the language names now come from `axis_meta_language_name()` in `src/meta/axis-meta-model.c`), `src/api/axis-portal-proto.c`, `.h` and `axis-portal-api.c`, `clients/portal/axis-portal-app.c`, `axis-portal-view.c` and `.h`, `axis-portal-wire.c` and `.h`, `Makefile`.
- Tests: `tests/test-accept-language.c` (new), `tests/test-discover.c`, `tests/test-web-discover.c`, `tests/test-portal.c`, `tests/test-portal-api.c`, and the fuzz target `fuzz-portal-form` with a new seed and dictionary entries.
- Documentation: `docs/04-find-and-download-a-movie.md`, `docs/20-let-other-people-ask-for-titles.md`.
- Not run: nothing here has run against the real TMDb or in a real browser; the lists were not asked of the real service with five pages.
