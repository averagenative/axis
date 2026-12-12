## ADDED Requirements

### Requirement: An approved movie that is not out says when Axis looks for it
An approved request of a movie that is neither on disk nor in flight, and that is not out yet by the movie's own "Search from", SHALL read "Approved: Axis looks for it when it is released, expected 2031-05-17" (with "Approved automatically" when it was approved so), the day being the one the movie is first searched for, and "Approved: Axis looks for it when it is released; no date is known yet" when no date is known; it SHALL NOT read "Axis is looking for it". A movie that is out SHALL read as before. A title's state SHALL carry, for a movie neither on disk nor in flight that is not out yet, the day Axis looks for it and why: by the movie's own "Search from" when Axis manages it, and else by the one an approval gives (`movies.default_min_availability`). It SHALL be worked out when it is read, from the stored records, in one more statement for a page of titles, and nothing of it SHALL be stored. The message after a request that was approved at once SHALL read "Requested and approved. Axis looks for it as soon as it is out."

#### Scenario: Not out
- **WHEN** an administrator approves a movie whose home release date is 2031-03-04, still ahead
- **THEN** the request reads "Approved: Axis looks for it when it is released, expected 2031-03-04" on the Requests page and on the request's own page

#### Scenario: No date known
- **WHEN** the approved movie has neither a release date nor a home release date and is not released
- **THEN** the request reads "Approved: Axis looks for it when it is released; no date is known yet"

#### Scenario: Out
- **WHEN** the approved movie came out to buy or stream before today and nothing of it is in flight
- **THEN** the request reads "Approved: Axis is looking for it"

#### Scenario: Before anyone asks
- **WHEN** nobody asked for a movie that is not had, and its home release date is ahead
- **THEN** its title's state says that it is not out and from which day Axis would look for it
