# attention Specification (delta)

## ADDED Requirements

### Requirement: New series that are to follow TheTVDB without a key that works have a notice
While the setting for new series says TheTVDB's aired order and Axis has no TheTVDB key that TheTVDB accepts (none set, or one it refused), the page SHALL have a notice under "Worth a look" saying that new series follow TMDb until a key is set, linking to the Movie and TV details page. It SHALL end when a key that works is set or the setting says TMDb's. It SHALL be read from memory only. The notice of TheTVDB's missing key while a series follows its numbering SHALL stay as it is.

#### Scenario: The setting without a key
- **WHEN** the setting for new series says TheTVDB's aired order and no TheTVDB key is set
- **THEN** a notice under "Worth a look" says "New series are to follow TheTVDB's aired order, but Axis has no TheTVDB key that TheTVDB accepts: they follow TMDb until one is set."

#### Scenario: A key set
- **WHEN** a TheTVDB key is set and TheTVDB has not refused it
- **THEN** the notice is gone at the next reading
