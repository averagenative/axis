# indexers Specification (delta)

## MODIFIED Requirements

### Requirement: Results that are not video are left out
A result whose site category maps only to software, music, books or games SHALL be left out of every search for a film or an episode. A search for a book SHALL keep a result whose site category maps to books (7000 and its children, without magazines and comics) and SHALL leave out every other result whose category is known. A search for an album SHALL keep a result whose site category maps to music (3000 and its children, without 3020, music videos, and 3030, audiobooks) and SHALL leave out every other result whose category is known. A search for a film, an episode or a book SHALL leave music out.

#### Scenario: Music in a feed
- **WHEN** a site's answer lists a result in its Music category
- **THEN** that result is not among the releases

#### Scenario: Books in a film's search
- **WHEN** a site answers a film's search with a result in its E-books category
- **THEN** that result is not among the releases

#### Scenario: A book's search
- **WHEN** a site answers a book's search with one result in its E-books category and one in its Movies category
- **THEN** only the E-books result is among the releases

#### Scenario: An album's search
- **WHEN** a site answers an album's search with one result in its Lossless category, one in its Audiobooks category and one in its Movies category
- **THEN** only the Lossless result is among the releases

## ADDED Requirements

### Requirement: Indexers are asked for an album by artist and album
Each Newznab, Torznab and Prowlarr source SHALL have music categories beside its movie, TV and book categories: the children of 3000 that its capabilities list, without 3020 and 3030, or 3000, 3010 and 3040 when its capabilities cannot be read. Axis SHALL read a music search from the capabilities under either name, `music-search` or `audio-search`. An album's search SHALL ask a source with `t=music`, `artist` and `album` when its capabilities list a music search that takes both; otherwise with `t=search` and the words of the artist and the album; and Prowlarr with its `music` type. A compilation of Various Artists SHALL be asked by its album's title alone. Every music search SHALL be limited to the source's music categories. A site definition whose only search mode is a music search SHALL be usable for music only.

#### Scenario: A music search offered
- **WHEN** a Newznab indexer's capabilities list `music-search` with `q,artist,album` and the album "Copperfen Nights" by Bo Sample is searched
- **THEN** the indexer is asked with `t=music`, `artist=Bo Sample` and `album=Copperfen Nights`, in its music categories

#### Scenario: The other name of the capability
- **WHEN** a Torznab indexer's capabilities list `audio-search` with `q,artist,album`
- **THEN** it is asked with `t=music` as for `music-search`

#### Scenario: No music search
- **WHEN** a Newznab indexer's capabilities list no music search
- **THEN** it is asked with `t=search` and "Bo Sample Copperfen Nights" in its music categories

#### Scenario: Music categories that cannot be read
- **WHEN** an indexer's capabilities cannot be read
- **THEN** an album's search asks it in 3000, 3010 and 3040

#### Scenario: A compilation
- **WHEN** a compilation of Various Artists, "Sample Harbour Vol 3", is searched at an indexer that offers a music search
- **THEN** it is asked with the album's title and no artist
