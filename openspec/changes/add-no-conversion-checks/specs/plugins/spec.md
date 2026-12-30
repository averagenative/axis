## ADDED Requirements

### Requirement: A file a standing run leaves out is told
When a standing run leaves out a file it picks up, `conversion.skipped` SHALL be written with the run, the file's id, path, size and library, and the reason's id. A run's first list SHALL write none. Every `conversion.skipped` SHALL carry `file_id`.

#### Scenario: Left out at pick-up
- **WHEN** a standing run picks up a new file and leaves it out as `hdr_uncertain`
- **THEN** `conversion.skipped` is written with `file_id` and `reason` `hdr_uncertain`

#### Scenario: A first list
- **WHEN** a run's first list leaves a file out
- **THEN** no event is written
