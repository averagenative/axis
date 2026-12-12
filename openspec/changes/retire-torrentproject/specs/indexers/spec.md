## MODIFIED Requirements

### Requirement: Built-in site definitions
The daemon SHALL ship site definitions it maintains and tests for LimeTorrents, TheRARBG and Torrents-CSV, compiled into it, with ids beginning with `axis-`. Each SHALL be offered on the Indexers page with one sentence saying what the site is and what it can be searched by, and SHALL be added with no file to install and no key; nothing SHALL be asked of a site until an administrator adds it. At every start each built-in definition's stored copy SHALL be made the one this daemon ships.

#### Scenario: Offered
- **WHEN** the Indexers page is opened on a fresh installation
- **THEN** LimeTorrents, TheRARBG and Torrents-CSV are offered to add, and no request is made to any of them

#### Scenario: An older copy after a restore
- **WHEN** the daemon starts on a database whose built-in definition is an older copy
- **THEN** the stored copy is replaced by the one this daemon ships, and the indexers that run it run that one

#### Scenario: The RARBG mirror
- **WHEN** an indexer runs TheRARBG at `rarbg.torrentsbay.org` and the site answers with a browser challenge
- **THEN** the indexer is shown as failing with the words that the site answers with a browser challenge Axis cannot pass

#### Scenario: A movie known only by its identifier
- **WHEN** a movie with an IMDb identifier and no title is searched for at a definition-driven indexer that is not searched by that identifier
- **THEN** nothing is asked of the site, and the search says it is searched by words and this search has none

## ADDED Requirements

### Requirement: A built-in definition no longer shipped
The daemon SHALL keep a list of the built-in definitions it shipped once and no longer ships, each with why; TorrentProject SHALL be on it, because its site is gone. Nothing of such a definition SHALL run: neither the copy a database holds nor an override. A search, a test, a check or a fetch of an indexer that runs one SHALL be refused before any request, in one sentence that says Axis no longer ships the definition and why, that the indexer asks nothing, and that it can be deleted; a search of every indexer SHALL pass it over and say why, and none of this SHALL mark it as failing. At every start the daemon SHALL switch off each indexer that runs one, keep the indexer with its name, address and settings, and say so in the log; once no indexer runs it, the start SHALL remove its stored rows, its override's too. The indexer's page and its row SHALL show the sentence, and the definition SHALL be listed as no longer shipped and not usable, saying what to do; no indexer SHALL be added from it.

#### Scenario: An indexer made from TorrentProject by an earlier version
- **WHEN** the daemon starts on a database where an indexer runs TorrentProject's definition
- **THEN** the indexer is switched off and kept, the log says so, and its page says "Axis no longer ships the TorrentProject site definition because the site is gone, so this indexer asks nothing and you can delete it."

#### Scenario: Switched on again
- **WHEN** an administrator switches that indexer on, then searches it or tests it
- **THEN** nothing is asked of any site, and the search or test is refused with the same sentence

#### Scenario: Deleted
- **WHEN** the administrator deletes the indexer and the daemon starts again
- **THEN** TorrentProject's stored definition and its override are removed, and the log says so

#### Scenario: Never added
- **WHEN** the daemon starts on a database that holds TorrentProject's definition and no indexer runs it
- **THEN** its stored rows are removed, and TorrentProject is not offered or listed
