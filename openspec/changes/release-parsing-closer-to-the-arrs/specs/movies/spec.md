## ADDED Requirements

### Requirement: A release a film's search is not sure of is held, and a person asked
A search of a film that may grab (any search but a manual search's list) SHALL keep a release as a question for a person when all of these hold: the search accepted nothing and nothing waits for the profile's wait; the film is wanted, has no file and has no grab in flight; and the release would have been taken but for exactly one doubt. The doubts SHALL be only these: the name fits this film and another title, or fits this film alone and the film's year is not known; or the indexer's identifier is another title's while the name fits this film alone. Any other reason, alone or beside a doubt, SHALL refuse the release as before and SHALL NOT make a question. No search SHALL take a release because it is a question, and a question SHALL NOT stop, delay or add a search or a request to an indexer. At most three questions SHALL stand for one film, and one for one release. A question SHALL end when the film is grabbed, gets a file or is no longer wanted, when its release is blocked, and 14 days after a search last found its release, and each end SHALL leave a line in the film's history.

#### Scenario: A name that fits two films
- **WHEN** Copper Heron (1995) and Copper Heron (2011) are both in the store, Copper Heron (1995) is wanted, and its scheduled search finds only `Copper.Heron.1080p.BluRay.x264-GROUP`, which the profile accepts
- **THEN** nothing is grabbed, and the film's page asks whether to take it for Copper Heron (1995)

#### Scenario: Both films ask
- **WHEN** both films are wanted, each search asks about that release, and an administrator answers yes for Copper Heron (1995)
- **THEN** the release is taken for Copper Heron (1995), and the question of Copper Heron (2011) about it ends

#### Scenario: A release that states the year
- **WHEN** the same search finds `Copper.Heron.1995.1080p.BluRay.x264-GROUP` as well
- **THEN** that release is grabbed, and nothing is asked

#### Scenario: A film with a file
- **WHEN** Copper Heron (1995) has a file below its profile's cutoff and the only release found fits two films
- **THEN** nothing is asked

#### Scenario: Not this film
- **WHEN** the only release found names Copper Heron (2011) by its year
- **THEN** it is refused as another title, as before, and nothing is asked

### Requirement: A film's question is answered with one click
The film's page SHALL show an administrator a card "Needs your answer" while a question stands, with one row for each: the release's name, its doubt in one sentence, what a yes does, the indexer, the size, the quality, when it was published and last found, and the buttons "Yes, take this one" and "No, never this one". Movies' Wanted page SHALL have a tab "Needs your answer" with every standing question, grouped by film. A yes SHALL be a person's grab by hand with the rules of "Grab this one" and only the question's doubt set aside: for this film and no other, checked as any grab against the blocklist, a grab in flight, the destination, a client and the plugins, recorded with the person's name and the doubt set aside, and refused with nothing sent when what the card showed has changed. A failed download of it SHALL be followed by no automatic search, as for any grab by hand. When the search that found the release has expired, the yes SHALL be kept, a search of the film SHALL start at once, and a search that finds the same release (by its info-hash, or by its folded name and protocol) while the yes stands SHALL take it before any other release, as that person's grab; "Forget this answer" SHALL make a kept yes a question again. A yes for this film SHALL end every other title's question about the same release. A no SHALL put the release on the film's blocklist as a person's block, which "Unblock" undoes, and SHALL NOT block other releases of its group. Only an administrator SHALL see a question or answer one. Every answer SHALL be a post that carries the session's CSRF token, and no answer SHALL be taken from a GET, a notice, a plugin or the API.

#### Scenario: Yes while the search lives
- **WHEN** an administrator answers yes to the question about `Copper.Heron.1080p.BluRay.x264-GROUP` five minutes after the search that found it
- **THEN** it is sent for Copper Heron (1995), and the history says that person chose it with "it could be more than one title" set aside

#### Scenario: Yes after the search expired
- **WHEN** the administrator answers yes two days later, and the search that starts finds the same release from another indexer
- **THEN** it is grabbed as that person's choice

#### Scenario: No
- **WHEN** an administrator answers no
- **THEN** the release is on the film's blocklist as a block by that person, no search takes it from any indexer, and "Unblock" removes it

#### Scenario: Not an administrator
- **WHEN** a user who is not an administrator opens the film's page and posts a yes
- **THEN** they see no card, and the post is refused with nothing sent
