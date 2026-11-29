## ADDED Requirements

### Requirement: A file brought over is converted as any file
The condition "The file is not kept by hand" SHALL refuse only a file kept by hand. A file brought over from Radarr or Sonarr SHALL pass it, at the request, when a worker takes the work and in check 10, with no choice recorded. A conversion SHALL NOT write either mark: a converted brought-over file SHALL be brought over still, as a converted file kept by hand stays kept.

#### Scenario: Replacing a brought-over file
- **WHEN** an administrator requests a replacement of a brought-over file and every other condition holds
- **THEN** it is queued without the choice, passes the ten checks, and the file is brought over afterwards

#### Scenario: A file kept by hand
- **WHEN** a replacement of a file kept by hand is requested without the choice
- **THEN** it is refused, saying the file is kept by hand
