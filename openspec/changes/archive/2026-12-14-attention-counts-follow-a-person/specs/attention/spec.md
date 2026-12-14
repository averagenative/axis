## MODIFIED Requirements

### Requirement: The count costs a page view nothing
Drawing the attention control for a page, a fragment or the control's own request SHALL run no database statement. The notices SHALL be read in the background: again within 10 seconds of something that can change them, no more often than once in 10 seconds, and once a minute whatever happened. A reading SHALL be bounded: each source's statement SHALL be under a deadline, none SHALL read the index of files as a whole (a count over a partial index that holds only the rows counted, such as the files whose probe failed, is not that), and a source that cannot be read SHALL keep the notices it last gave. A number that is too much to work out in a reading (the duplicates) SHALL be left by a job and read from where it was left, and its notice SHALL say so. The counts of movies and of series SHALL be made at the next reading after a person's own change that can alter them is done (a title's monitoring, its quality profile or library folder, a title added or removed, a blocklist cleared, a grab by hand, a download given up, an import dismissed or resolved), whatever the time since the count before, but two counts that such changes cause SHALL be at least 10 seconds apart; a count of the series that is under way over several readings SHALL begin again at such a change rather than be finished first and followed by another. Otherwise they SHALL be made only after a job that can change them ended (a search, an import), never sooner than 5 minutes after the count before, and every 10 minutes when none ended; a job that runs every minute whatever happened SHALL NOT cause a count, and a post that is refused SHALL NOT cause one. A stop of Axis SHALL NOT wait for the database to answer a reading: a reading in flight SHALL be called off, and what it gave SHALL be thrown away.

#### Scenario: Many page views
- **WHEN** a hundred pages are requested while nothing changes
- **THEN** no statement was run for the control on any of them

#### Scenario: A burst of changes
- **WHEN** fifty jobs end within a second
- **THEN** the notices are read once for them

#### Scenario: The job that follows the downloads
- **WHEN** the job that follows the movies' downloads ends, as it does every minute
- **THEN** the movies are not counted again for it

#### Scenario: A person stops monitoring a title
- **WHEN** an administrator removes a movie that needs attention, or stops monitoring an episode that needs attention, a minute after the count
- **THEN** the count at the next reading, within about 10 seconds, no longer includes it

#### Scenario: Clicks in a burst
- **WHEN** an administrator makes two such changes within a few seconds
- **THEN** the first is counted at the next reading, and the second at the first reading at least 10 seconds after that count, still within the 5 minutes

#### Scenario: A change while the series are being counted
- **WHEN** a person removes a series that the count under way already went through
- **THEN** the count begins again from the first series, and the first count it finishes does not include the removed series

#### Scenario: A source that fails
- **WHEN** the statement of one source fails during a reading
- **THEN** the other sources' notices are fresh, that source's last notices are still shown, and the page says since when they are unchanged

#### Scenario: A stop while the database does not answer
- **WHEN** Axis is asked to stop while a reading waits on a database that answers nothing
- **THEN** the reading is called off and Axis stops within a second for it, whatever deadline the statement had
