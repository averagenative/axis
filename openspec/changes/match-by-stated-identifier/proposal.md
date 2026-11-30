# An identifier the indexer states on a release settles its title

## Why

On the owner's instance a wanted movie had nothing to grab. The movie, called *The Tin Meridian* (2026) here, has a TMDb and an IMDb identifier. The owner had also typed its name into the title search, which kept every film of that name that TMDb lists, among them another *The Tin Meridian* (2026) in another language, known to Axis by its TMDb identifier alone. A manual search found 87 releases and ruled out every one: "it could be more than one title (2 titles fit: 'The Tin Meridian' (2026), 'The Tin Meridian' (2026))". Yet 66 of them carried the movie's own IMDb identifier, as the indexers stated it (Newznab's and Torznab's `imdb` attribute), and several indexers had been asked by that identifier. The matcher read the name only. Whether a movie could be had depended on what an unrelated title search had happened to keep.

## What changes

- The identifiers an indexer states on a release (IMDb, TMDb, TheTVDB: what `indexer_release` keeps) take part in matching, in the shared code, for movies and for series alike, in every search that reads releases: automatic searches and manual searches. Axis has no RSS feed watching; a feed would be read by the same code.
  - An identifier that is one of the title's own settles a name that more than one title fits, the title asked for among them by its name alone. The reason says that the indexer's identifier decided it. The name is read first: a name that matches another title, or no title, stays as it was, and every other rule (a sample, an archive, a program, the blocklist, the profile) applies unchanged.
  - An identifier that differs from the title's own of the same kind rules the release out as another title, with a reason that names the identifier, the title's own, and the other title when it is one of those compared.
  - No identifier, or one of a kind the title has none of: as before.
- Whether an indexer was asked by an identifier counts for nothing: only an identifier on the release itself does.
- The films' own check (an identifier of another film rules a release out) is now the shared rule, so it also applies to a name that more than one film fits, and to series.
- The manual search page: the "Ruled out" group is open when it is all that the page lists, and when the list is filtered by indexer or by kind, so that a sort or a filter is seen in it. An indexer's name in a filter is read in characters, as the stored name is cut, not in bytes.

## What does not change

- The database. There is no migration.
- A stored release keeps the verdict it was stored with; a new search judges anew.
- The name matcher (`axis_release_match()`), the fixed rules, the blocklist and the profiles.

## Impact

- Code: `src/acquire/axis-acquire-ids.c` (new), `src/acquire/axis-acquire-search.c`, `src/acquire/axis-acquire.h`, `src/modules/movies/axis-movies-search.c`, `src/web/axis-web-manual.c`.
- Behaviour: a release that was ruled out as ambiguous is taken when its indexer states the title's own identifier. A series' release whose indexer states another series' identifier is now ruled out, as a film's was; an indexer that states wrong identifiers costs releases, and a person can still take one with "Grab it by force".
- Specs: release-parsing, tv.
