## MODIFIED Requirements

### Requirement: A series' page says what is happening
A series' page SHALL show, for the series, each season and each episode, one line of what is happening to it: its own search in hand (running since when and what it says, or waiting for its turn and how many are ahead), the download of an episode at its client (how far, how much), else for fifteen minutes what its last search found (found and sent one to a client, found nothing, none acceptable, did not finish and why), else a wider search in hand, for information. A season's line and its episodes' lines SHALL be drawn with the season's rows, that is when the season is open or once it was opened. The lines SHALL follow the hub: the page follows its series' search topic and its title's topic, and fetches its lines out of band in one request after the last of a burst of changes; while anything is in hand also every 30 seconds; without the stream the page SHALL be right as loaded. The request SHALL name the seasons whose rows the page has, and the answer SHALL read and draw the lines of those seasons alone, besides the series' line. Anyone logged in SHALL see the lines; only an administrator the buttons.

#### Scenario: A download at its client
- **WHEN** someone opens the page of a series whose S01E03 downloads at 40%, with season 1 open
- **THEN** S01E03's line says it downloads at its client, with how far and how much

#### Scenario: The live fragment
- **WHEN** the page's probe asks for its lines, from a page where season 1 is open and season 2 was opened
- **THEN** the answer holds the series' line and every line of seasons 1 and 2 and their episodes (and for an administrator every search button) marked to replace its namesake, reads the episodes of those two seasons alone, and holds no page around them

#### Scenario: No season open
- **WHEN** the probe of a page with no season open asks for its lines
- **THEN** the answer holds the series' line and no line of a season or an episode

## ADDED Requirements

### Requirement: A series' page reads the season it shows
A series' page SHALL read the episodes of the one season it opens, and no others. Its header, its state and reason, each season's heading (monitored or not, how many episodes in the library and wanted), the count of gone, held and downloading episodes and of those a change of numbering kept SHALL be counted by the database, by season, and SHALL be the same as the ones derived from every episode's facts. The page SHALL open the season `?season=N` names (none when the series has no such season); else the season that holds `?episode=ID`, or the row a post came back to; else the latest season, never the specials. A closed season SHALL hold no row: the first time a person opens it, its body (its line, its buttons and its rows) SHALL be fetched from `GET /series/<id>/season/<n>` by htmx attributes alone, and a closed season SHALL hold a link to the page with it open ("Show the episodes of season N", "Show the specials"), for a browser without scripts. That route SHALL answer the season's body to htmx, the page with that season open to any other request, and 404 for a series or a season that is not there; it SHALL draw buttons for an administrator only. Of the episodes that need attention the page SHALL read the facts of at most 100, the first by season and number, and SHALL state the exact count of all of them, the ones not read counted in its "more" line with its link.

#### Scenario: The first view of a long series
- **WHEN** someone opens the page of a series of 26 seasons of 60 episodes and 10 specials
- **THEN** the page holds the 60 rows of season 26 and no other row, every season's heading with its counts, a link to each closed season, and reads no more episodes' facts than season 26's and those of the episodes that need attention that it names

#### Scenario: Opening a season
- **WHEN** a person opens the closed season 1
- **THEN** htmx fetches `GET /series/<id>/season/1`, whose answer is season 1's body with its 60 rows alone, and it takes the place of the link in that season

#### Scenario: Without scripts
- **WHEN** a browser without scripts follows "Show the episodes of season 1", or asks for `GET /series/<id>/season/1` itself
- **THEN** it gets the page with season 1 open

#### Scenario: A season that is not there
- **WHEN** someone asks for `GET /series/<id>/season/27` of a series of 26 seasons
- **THEN** the answer is 404

#### Scenario: A link to an episode
- **WHEN** someone opens `/series/<id>?episode=<ID of S07E02>`
- **THEN** season 7 is open and S07E02's row is on the page

#### Scenario: More episodes need attention than are read
- **WHEN** 102 episodes of a series need attention
- **THEN** its page says "102 episodes need attention.", names the reasons of the 100 it read, and counts the other 2 in its "more" line with the link to every episode that needs attention
