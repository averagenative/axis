# Open Library fixtures

These files are written by hand, with made-up works, authors, editions,
cover ids and ISBNs. Nothing in them came from Open Library.

Their shape is Open Library's public API as its documentation describes
it, and as five answers showed it on 2026-12-15 (one each of `/isbn/<ISBN>.json`,
which redirects to `/books/<key>.json` on the same host, a work's
`/works/<key>.json`, a work's `/works/<key>/editions.json`, a search of
`/search.json`, and a search by a work's key, `q=key:/works/<key>`). Those
answers were read for their members and types and not kept.

| File | Holds |
|---|---|
| `search-works.json` | A search: two works with their authors, an edition among the results, a work twice, a work with a key that is not an author's and a cover id of -1, and a work with no title. |
| `work-OL9000001W.json` | A work with a subtitle, a description as an object, covers that start with -1, and a first publication date of a month. |
| `people-OL9000001W.json` | The search by that work's key: its author's name and key, and its first year. |
| `editions-OL9000001W.json` | Its editions: a paperback with ISBN-13 and ISBN-10, an e-book with an ISBN-10 only, an audio edition without an ISBN, an entry with neither a key nor an ISBN, and an edition twice. |
| `edition-OL9000101M.json` | The paperback, as the lookup of its ISBN answers. |

The ISBNs start with 978-0-00-00000 and have valid check digits. The keys
are `OL9000001W` and on for works, `OL9000001A` and on for authors, and
`OL9000101M` and on for editions. Task 1.5 of `add-books-module` adds
recordings of a scripted session against the real service, of their shape
only, under `recorded/`.
