## ADDED Requirements

### Requirement: An episode's longer file is blocked only past 3 times its runtime
The runtime check of an import SHALL block a movie's file that runs further than `import.runtime_tolerance` percent from the movie's runtime, shorter or longer, and an episode's file that runs that much shorter than its episodes (their runtimes summed, the series' runtime for an episode with none), the difference allowed being at least 10 minutes either way, as before. An episode's file that runs longer SHALL be blocked only when it is also more than 3 times as long as its episodes; one that is longer than the setting allows but at most 3 times as long SHALL be imported, and the import's page SHALL say beside the file, as a note and not as a blocker, how long it runs and how long the episodes run. The rule SHALL never block a file that the setting alone would let through. The review of Assign by hand SHALL ask for the runtime tick of an episode's file by the same rule, and the confirmation of a YouTube video picked for an episode SHALL warn by it. The setting's help SHALL say the rule.

#### Scenario: A longer episode file
- **WHEN** a file that runs 45 minutes is imported for an episode of 20 minutes, with the setting at 25 percent
- **THEN** the import ends imported, and the file's line on the import's page says "Longer than expected: the file runs 45 min and S01E01 runs 20 min. A longer episode file is blocked only when it runs more than 3 times as long, so it was not held for this."

#### Scenario: More than 3 times as long
- **WHEN** a file that runs 45 minutes is imported for an episode of 10 minutes
- **THEN** the import is blocked with the runtime reason "The file runs 45 min; S01E02 runs 10 min: more than 3 times as long. A longer episode file is blocked only then (Settings, Imports, "Runtime difference that blocks an import").", which Import anyway overrides

#### Scenario: A shorter episode file, and a movie
- **WHEN** a file that runs 45 minutes is imported for an episode of 90 minutes, or a file that runs 151 minutes for a movie of 120
- **THEN** the import is blocked with the runtime reason, as before
