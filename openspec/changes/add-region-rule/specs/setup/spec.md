## ADDED Requirements

### Requirement: The guide asks the region and the languages
The setup guide SHALL have a step "Region and language", after "What to download", that shows the real form of the region, the languages wanted and the audio check, posting to the Settings page's handler and coming back to the step. The step SHALL be done when at least one language is wanted, and its sentence SHALL say whether that is Axis's starting choice or one saved. While it is not done, the form SHALL be filled with United States, English and the audio check on, and the step SHALL say that nothing changes until it is saved.

#### Scenario: A new installation
- **WHEN** an administrator of a new installation opens the step
- **THEN** it is done with Axis's starting choice, United States and English, and its form shows them

#### Scenario: An existing installation after the upgrade
- **WHEN** an administrator of an upgraded installation with no language wanted opens the step and saves its form as it is filled
- **THEN** English is wanted, the audio check is on, and the step is done
