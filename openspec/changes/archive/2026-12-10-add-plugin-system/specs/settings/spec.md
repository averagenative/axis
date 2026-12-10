## ADDED Requirements

### Requirement: A plugin's settings are kept apart
A plugin's settings SHALL be declared by the plugin, kept with it and checked against its declaration, and SHALL NOT be settings of Axis. A secret one SHALL be write-only, as Axis's are, and SHALL be in no page, log, error or event.

#### Scenario: A secret of a plugin
- **WHEN** an administrator saves a secret of a plugin
- **THEN** no page, log line, event or recorded run holds it, and saving again with the field empty keeps it

#### Scenario: The plugin's file is gone
- **WHEN** a plugin's file is removed and put back
- **THEN** its settings are as they were
