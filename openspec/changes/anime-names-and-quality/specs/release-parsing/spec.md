## ADDED Requirements

### Requirement: A Blu-ray mark joined to a resolution is read as both
A word of `BD` followed at once by a resolution of 480, 576, 720, 1080 or 2160, with or without a trailing `p` (`BD1080`, `BD720p`), SHALL be read as the source BluRay and that resolution. `BD25`, `BD50`, `BD66` and `BD100` SHALL stay the marks of a disc image. Any other number after `BD` SHALL be read as before.

#### Scenario: A pack in a fansub's form
- **WHEN** `The Lantern Keepers S1 [BD1080][Dual-Audio][Group]` is read
- **THEN** the title is "The Lantern Keepers", the season 1 whole, the source BluRay and the resolution 1080p

#### Scenario: With the p
- **WHEN** `[Group] The Lantern Keepers - 05 [BD720p]` is read
- **THEN** the source is BluRay and the resolution 720p

#### Scenario: A disc's size
- **WHEN** `The.Lantern.Keepers.2026.BD50` is read
- **THEN** the source is a disc image, as before
