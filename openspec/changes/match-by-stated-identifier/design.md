## Where the rule is

The search reads every release in `read_releases()` (`src/acquire/axis-acquire-search.c`), the code movies and series share. Right after the name matcher (`axis_release_match()`) has read a release against the titles from `prepare()`, `axis_acquire_stated()` (`src/acquire/axis-acquire-ids.c`, pure) says what the release's stated identifiers say about titles[0], the title asked for, and the search applies it before the module's `judge()` and `unmatched()`. Automatic and manual searches run through the same function, so both get the rule; nothing in a module decides it. The films' own `judge()`, which ruled out a release whose indexer stated another film's IMDb or TMDb identifier, is gone: the shared rule does it for both modules.

The name matcher stays as it is. It reads names only, and the identify and import code use it with no release in hand.

## The name first

The identifier breaks a tie and nothing more:

| The name reads as | The indexer states | Then |
|---|---|---|
| more than one title, the title asked for among them | one of the title's own, and none that differs | this title; the reason is the matcher's, then "its indexer says it is this movie (IMDb tt0900001), and that decided it" |
| this title, or more than one title | one that differs from the title's own of that kind | another title: "its indexer says it is TMDb 7012, which is 'The Tin Meridian' (2026), another movie than this one (TMDb 7011)" |
| a series alone, with the series' year in the name | one that differs from the series' own of that kind | this series: the reason is the matcher's, then "its indexer says it is TheTVDB 345678, which is 'Harbour Lights' (1998), another series than this one (TheTVDB 360002), but its name and year are this series'" |
| another title | anything | another title, as before |
| no title | anything | no title, as before; the module's `unmatched()` (an anime series' bare number) is not asked when the identifier is another title's |
| anything | nothing, or only kinds the title has none of | as before |

"The title asked for among them" is checked by matching the name against titles[0] alone (`axis_release_match()` with one candidate is not "no match"): the name fits it by the existing rules, a year one off or no year known included. A name ambiguous between two other titles is not settled by the identifier.

After the tie is settled the release is judged as any release of the title: a series' `judge()` reads the episodes it holds, and the profile, the fixed rules and the blocklist decide as for any other.

## Conflicts

- One identifier of the title's and one that differs (the IMDb identifier the film's, the TMDb identifier another's): the one that differs rules the release out. An indexer that states two titles' identifiers cannot be trusted to break a tie.
- An identifier that is the title's, and another of a kind the title has none of but another compared title has (the TMDb identifier the film's, the IMDb identifier the other film's while the film has none known): decides nothing. The release stays as the name reads it.

## Normalised

Every identifier is read as a number before it is compared. An IMDb identifier with or without "tt", in either case, with any leading zeros ("tt0900001", "tt00900001" and "0900001" are one); a TMDb or TheTVDB identifier as digits. Anything else (other characters, an empty value, 0, more than 16 digits, a number above 999,999,999,999, a negative number) is not an identifier and is not compared, on either side. The parsers already normalise what they store; the comparison does not rely on it. The reasons write the numbers in one form ("IMDb tt0900001", "TMDb 7011", "TheTVDB 360002").

## Asked by identifier alone does not count

A search asks an indexer by the title's identifier where the indexer says it can, and by the title and year otherwise. A result does not say which request it answered: an indexer may ignore a parameter it does not support and answer the words alone, or its latest releases. A search of an anime series makes several requests, some by words, and a release that two requests return is listed once. So only an identifier on the release itself counts, as the owner's default asked.

## Series

A series is compared by the identifiers its record holds: TheTVDB's and IMDb's from TMDb's external identifiers, TMDb's as its own. Newznab indexers state `tvdbid` on TV results, and an `imdb` attribute that Sonarr reads as the series' identifier; the rule reads them the same way. An indexer may state an episode's IMDb identifier instead, so for a series an IMDb identifier that differs rules nothing out (decided by the main session after the first version, which ruled such releases out and would have cost every release of that indexer); the series' own IMDb identifier still decides an ambiguous name, and a TheTVDB or TMDb identifier that differs still rules a release out, except on a name that fits the series alone and states its year. An indexer may file a new series under an older one of its name (a check of anime searches against a real indexer found a new series' releases stated with the older series' TheTVDB identifier), so such a name decides (asked for by the main session after that check); a series of that name and year that Axis does not know is then taken by its name.

TMDb numbers films and series apart. A search compares a release with titles of its own kind, so a film's TMDb identifier is compared with films' and a series' with series'. An indexer that stated a series' TMDb number on a release that a film search found could be taken for the film's own only when the name also fits the film.

## Stored releases

A stored release keeps the verdict its search gave it. Trying another profile on what a search found (`considered_of()`) reads the stored match and does not match again. A new search judges anew.

## The manual search page

The "Ruled out" group is a disclosure, closed when it holds more than 20 releases, so that hundreds of them do not push the others down. On the owner's page all 87 releases were ruled out: the page showed three empty groups and one closed disclosure, and "Sort: Indexer" or "Kind: Usenet" reloaded it closed again, so that the sort and the filter seemed to do nothing. The group is now also open when it is all the page lists (there is nothing for it to push down), and when the list is filtered by indexer or by kind (the person looks for those rows in every group). The sort and the filters already worked in every group; this makes it seen.

An indexer's name in the filter was accepted only up to 100 bytes, while a stored name is cut to 100 characters: an indexer named in another script could not be filtered by. It is read as up to 100 characters now.

The "Found at" column already shows the indexer and the kind (Usenet, or Torrent with its seeders), and its heading sorts by indexer. No column is added.
