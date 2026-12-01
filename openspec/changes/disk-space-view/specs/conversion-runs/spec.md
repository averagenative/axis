## ADDED Requirements

### Requirement: A run planned from a volume's page
The plan of a conversion run SHALL accept a volume (`volume=<id>` in its address, from a volume's page): it SHALL open with that volume's movie, TV and other library folders ticked and the choice of the library folders ticked, and say so. A volume with no such folder, or with more than a run takes (64), SHALL tick nothing and say so; anything that is not a known volume SHALL leave the plan as it is without it. The form SHALL be posted and decided on the server as any plan, and a run planned from it SHALL be a run of those library folders.

#### Scenario: A volume with two library folders
- **WHEN** an administrator opens the plan for a volume with a movie and a TV library folder
- **THEN** both folders are ticked, "The library folders ticked below" is chosen and "Every movie library folder" is not, and the page says the volume's folders are ticked

#### Scenario: A volume with none
- **WHEN** an administrator opens the plan for a volume without library folders
- **THEN** the page says that nothing is ticked for it, and "Every movie library folder" is chosen as without a volume

#### Scenario: Not a volume
- **WHEN** the plan is opened with a volume that is not a number, or one Axis does not know
- **THEN** it is the plan as without a volume
