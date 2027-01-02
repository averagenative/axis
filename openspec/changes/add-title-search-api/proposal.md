# Search, read and add titles of every kind through the API, for a client that offers a "request a title" window

## Why

add-title-api lets a request service such as Jellyseerr hand Axis what it approved. A client that is its own request window cannot use the API yet. An example is a chat client's plugin: a person types a title and sees posters, each title's place in the library and a Request button. Such a client must search by name, read a title, for a series its seasons, and know which kinds can be asked for now. The token API has none of that. It also cannot add a book or an album.

The request portal can search, but it does not suit such a client. It answers only its configured peer addresses, every operation but two needs a person's session (so a client would handle an Axis password), and it has no music. This change extends the token API and leaves the portal as it is.

## What Changes

- **list_request_kinds** (`GET /api/v1/titles/kinds`, scope read). For each kind (`movie`, `series`, `book`, `album`) it says whether an add would work now, and if not, why: `module-off`, `requests-off`, `needs-placement` or `needs-provider-key`. It also names the details provider that the kind is searched with. It asks no provider.
- **search_titles** (`GET /api/v1/titles?kind&query&year&page`, scope read). One kind per call. The search is the engine's own (`axis_meta_search_page_for()`), held to the token maker's share of look-ups of books as the portal's is. It answers at most 20 titles a page, with `more` and `stale`. Each title has:
  - its stored number `title_id`;
  - `tmdb_id` for a movie or a series;
  - its name, year and an overview cut to 300 characters;
  - a poster address on the provider's own image host, or null;
  - its `state` in the library, an open list;
  - for a book its authors, and for an album its artist.

  Titles marked as adult, or whose mark is not known, are never in an answer, as in the portal. An album has no such mark.
- **get_title** (`GET /api/v1/titles/{title_id}`, scope read). One stored title, as search_titles gives it. For a series it adds its seasons (number, episodes, state) and `latest_season`, read from the provider's full record when the store has none or an old one, by the rule of the title's page, with `stale` when the provider did not answer.
- **add_book** (`POST /api/v1/books`) and **add_album** (`POST /api/v1/albums`), scope add, by the `title_id` that search_titles gives.
  - A book is placed with the defaults for requested books, monitored and searched for, as an approval of a request places it.
  - A book that looks like the same book as another that Axis has or that is asked for is refused with 409 `looks-alike`, naming that one's `title_id` in `id`. A person decides that on Axis's pages.
  - An album is added to Music with the new defaults for requested albums (a Music folder and a format profile), with Get this album on.
  - Each counts as one title and one search against the token's ceilings. A repeat answers 200 with `added` false and changes nothing.
  - They answer with schemas of their own (`{"book": ...}`, `{"album": ...}`), so the closed `kind` of add_movie's answer does not grow.
- **A budget for title searches**, as add-automation-api planned it: 30 in any minute for a token and 60 for all tokens together that ask the details provider, in memory, beyond it 429 `token-limit` with `wait`. What an album search asks MusicBrainz goes after everything else Axis asks it, Music's own background work too, and at most two album searches wait for it at once, for 1.5 seconds.
- **Who asked**: add_movie, add_series, add_book and add_album take an optional `for`, at most 100 characters of text, such as the chat account of the person the client acts for. It is added to the actor ("alice via API (lattice) for @sam:matrix.example.com") and goes where the actor goes: the title's history, who added the title (and an album's artist, when it is new), the `title.added` event that plugins take, and for an album Axis's log. The whole is at most 200 bytes, and a longer `for` is cut. It is not a request row.
- **Defaults for requested albums**: two settings of the Requests module, `requests.music_root` and `requests.music_profile`, set on the Defaults card of Media, Requests beside the others. Nothing else of Music changes, and Music's own request pages do not exist: an album is still never asked for on the portal.
- **Poster addresses** come from each provider's declared image origin: `image.tmdb.org` (TMDb), `artworks.thetvdb.com` (TheTVDB), `covers.openlibrary.org` and `coverartarchive.org`. The last two answer with a redirect to `archive.org`. Hardcover's covers are its users' uploads, which Axis shows only on its own pages, so a book whose cover is Hardcover's has no poster in an answer. No image is served by the API, and no token is sent to an image host.
- The API's version becomes 1.3.

## Decisions for Axis's owner

- **The scope `add` covers books and albums.** The page API access calls it "Read and add titles", which reads as any kind. A token of it that exists gains add_book and add_album. The alternative is a scope for each kind, which would make the list of scopes grow again.
- **`for`** is text from a client, written into a title's history as part of who added it. It is bounded and cleaned, and it is never a person's name from Axis. It is unproven, and it names a person's account outside Axis, in the history and to plugins.
- **Defaults for requested albums** on the Requests Defaults card, though Music has no requests of its own.

## What changes for every installation

Nothing until a token calls the new operations. The API's description gains five operations and one member on each of the two add operations that exist, and the Defaults card gains a row for albums while the Music module is on.

## Impact

- Specs: automation-api.
- Code: `src/api/axis-api-ops-titles.inc`, `src/api/axis-api-titles.c`, `src/api/axis-api-search.c` (new), `src/api/axis-api.[ch]`, `src/api/axis-api-ops.[ch]`, `src/api/axis-api-private.h`, `src/requests/axis-requests.h`, `src/requests/axis-requests-decide.c`, `src/requests/axis-requests.c`, `src/web/` (the Defaults card), `src/axisd/main.c`.
- No migration: the two defaults are settings.
