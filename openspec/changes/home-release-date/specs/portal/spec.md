## ADDED Requirements

### Requirement: A movie that is not out says from when Axis looks for it
The answer of `title` for a movie that is neither on disk nor in flight and that is not out yet by its "Search from" (a managed movie's own; else the one an approval gives, `movies.default_min_availability`) SHALL carry `looks_from` and `looks_by`; so SHALL an approved movie's request that is not out yet. `looks_by` SHALL be one of `home` (from the day it comes out to buy, rent or stream, as TMDb gives it), `cinema` (a while after it was in cinemas, the Movies module's `movies.released_after`), `release` (from its release date, "In cinemas") and `none` (no date is known). `looks_from` SHALL be that day as `YYYY-MM-DD`, or "" with `none`. No other answer SHALL carry them, and a movie that is out, a series and a request in any other state SHALL carry neither. The portal SHALL read them as it reads every member: both or neither, a word of the list, a day of the calendar or "" with `none` alone, and only where they belong; an answer that breaks a rule SHALL be refused whole. The title's page in the portal SHALL say in one sentence, before anyone asks, that the movie is not out and from when Axis looks for it, for example "Not out to buy or stream yet. Axis looks for it from 2031-03-04, the day it comes out to buy or stream."; **My requests** SHALL say of such an approved request "Axis looks for it when it is released, expected 2031-05-17." or, with no date, "Axis looks for it when it is released; no date is known yet.". The protocol number SHALL stay 1: a portal of this change reads an answer without them.

#### Scenario: Before anyone asks
- **WHEN** a requester opens a movie that is not had, whose home release date is 2031-03-04, still ahead
- **THEN** the answer of `title` carries `"looks_from":"2031-03-04"` and `"looks_by":"home"`, and the page says "Not out to buy or stream yet. Axis looks for it from 2031-03-04, the day it comes out to buy or stream."

#### Scenario: An approved request
- **WHEN** the requester's request for a movie with no home release date, in cinemas on 2031-02-20, is approved
- **THEN** `requests` carries `"looks_from":"2031-05-21"` and `"looks_by":"cinema"` for it, and **My requests** says "Axis looks for it when it is released, expected 2031-05-21."

#### Scenario: Out of place
- **WHEN** an answer carries `looks_by` without `looks_from`, a day that is not one, a word not of the list, or the two on a series, on a list's title or on a request that waits
- **THEN** the portal refuses the answer

## MODIFIED Requirements

### Requirement: Answers carry a fixed set of fields
Each operation SHALL answer with the members listed here and no others. A title SHALL be `id`, `kind`, `name`, `year`, `overview` (at most 600 characters), `has_poster`, `state` (one of `available`, `partly_available`, `downloading`, `approved`, `requested`, `declined`, `closed`, `open`), `asked_by` (a name, present only while `requests.show_who_asked` is on, and only when the account that asked is a requester) and, from `title` for a series, `seasons` (each `number`, `episodes`, `aired` and `state`), and, from `title` for a movie that is not out yet, `looks_from` and `looks_by` (see "A movie that is not out says from when Axis looks for it"). A request SHALL be `id`, the title's `id`, `kind`, `name` and `year`, `seasons`, `state` (one of `waiting`, `approved`, `downloading`, `partly_available`, `available`, `declined`, `withdrawn`, `failed`), `have` and `of` (episode counts, for a series), `cause` (one of the fixed causes, when failed), `reason` (when declined), `mine` (made or followed), `asked_at` and `changed_at`, and, for an approved movie that is not out yet, `looks_from` and `looks_by`; for a request the caller follows, `asked_at` SHALL be when they began to follow it and `changed_at` SHALL be no earlier. `whoami` SHALL be the person's name and, for each kind, the limit, what is left and when the window ends. No answer SHALL carry a file name, a path, a release name, an indexer, a download client, a quality profile, a library folder, a disk, a size on disk, a job, a setting, the daemon's version, an account's role or an account other than as `asked_by`.

#### Scenario: A search result's members
- **WHEN** `search` answers
- **THEN** each result has exactly the members of a title, and the answer's other members are `page`, `more` and `stale`

#### Scenario: Nothing of the library's inner workings
- **WHEN** a library holds files, releases, grabs and imports for the titles in an answer of `search`, `browse`, `title` or `requests`
- **THEN** the answer's text holds none of their file names, paths, release names, indexer names, client names, profile names or folder names

#### Scenario: Who asked follows the setting
- **WHEN** `requests.show_who_asked` is off
- **THEN** no answer of any operation carries `asked_by`, and none carries a name other than the caller's own

#### Scenario: Only a requester's name
- **WHEN** `requests.show_who_asked` is on and the request for a title was made by an ordinary user or an administrator
- **THEN** the title's state says that it is requested, and the answer carries no `asked_by` and no name of that account

#### Scenario: Only the caller's requests
- **WHEN** `requests` is called with `robin`'s proof
- **THEN** it lists the requests `robin` made and follows, and no other

#### Scenario: A follower's times
- **WHEN** `robin` follows `sam`'s waiting request two hours after `sam` made it, and calls `requests`
- **THEN** the request's `asked_at` and `changed_at` are when `robin` began to follow it, and the answer holds no time of `sam`'s

#### Scenario: A movie not out
- **WHEN** `title` answers for a movie that is not out yet, and `requests` lists an approved request of it
- **THEN** both carry `looks_from` and `looks_by`, and a result of `search` or `browse` for the same movie carries neither

