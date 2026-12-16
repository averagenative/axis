## ADDED Requirements

### Requirement: The documents say what the adversarial review covered
The deployment guide SHALL say, under one heading, which parts of Axis were attacked on purpose by someone who did not write them, what was attacked in each, and what was left. Each part SHALL have a report among the repository's documents that lists its findings with made-up values only. The guide SHALL NOT call a part reviewed that has no report.

#### Scenario: A part has been attacked
- **WHEN** the review of a part ends
- **THEN** its report is among the documents and the deployment guide names the part, what was covered and what was left

#### Scenario: A part has not been attacked
- **WHEN** a person reads the deployment guide before a part's review
- **THEN** the guide lists the part as not yet reviewed
