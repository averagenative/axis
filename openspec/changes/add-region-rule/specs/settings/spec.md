## ADDED Requirements

### Requirement: A setting may follow another
A module SHALL be able to declare that one of its settings follows a value worked out from other settings, with the name of what it follows. Such a setting SHALL read, while no value is stored for it, as the value it follows when that value is valid for it, else as its default; a stored value SHALL win. A write of the value already in use SHALL store nothing, so that saving a form without changing a follower keeps it following. The Settings page SHALL say of each follower either that it follows, with what and the value it gives, or that it is set here, with what following would give; and beside one that is set it SHALL offer a button that removes the stored value, so that it follows again. Each item of a list SHALL be checked by the setting's own check, when it has one.

#### Scenario: Follows
- **WHEN** an administrator opens the Settings page and `movies.languages` has no stored value while the wanted languages are English
- **THEN** the field shows `en` and says "Follows Region and language: English"

#### Scenario: Saved unchanged
- **WHEN** the Movies card is saved without changing its languages
- **THEN** no value is stored for `movies.languages`, and it still follows

#### Scenario: Set, then followed again
- **WHEN** an administrator stores `fr` for `movies.languages`, then presses "Follow Region and language again" beside it
- **THEN** the page first says it is set here, then the stored value is removed and the field follows again
