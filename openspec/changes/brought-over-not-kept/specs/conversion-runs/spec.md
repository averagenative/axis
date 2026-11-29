## ADDED Requirements

### Requirement: A file brought over is listed as any file
A conversion run SHALL list a file brought over from Radarr or Sonarr as it lists any file that is not kept by hand, whether or not the choice to convert kept files is made. Only a file kept by hand SHALL be left out with the reason "kept", labelled "Kept by hand: Axis does not replace this file". The run pages SHALL read kept by hand only. A run planned before this rule SHALL keep its stored left-out counts and SHALL NOT have them worked out again; its list SHALL name each brought-over file left out as "Brought over: not kept any more, a new run would list it", and "Add these N files to the run" SHALL still add them, to be listed then as ordinary files.

#### Scenario: Both kinds
- **WHEN** a run is planned over a library with a brought-over file and a file kept by hand
- **THEN** the brought-over file is listed and only the file kept by hand is left out as kept

#### Scenario: An old run
- **WHEN** a run planned before this rule is shown
- **THEN** its counts are as stored, and the brought-over files it left out are named as not kept any more
