## ADDED Requirements

### Requirement: A dismissed job is not counted as failed
The notice about jobs of work that failed for good SHALL NOT count a job that a person dismissed on the Jobs page, and its link SHALL NOT list it, so that the notice still counts exactly the jobs its link lists. A dismissal of a job SHALL make the notice be counted again at once. The notice's sentence SHALL offer both ways out: retry the jobs, or dismiss them.

#### Scenario: Dismissed among the failed
- **WHEN** four jobs of work are failed for good and a person dismissed one of them
- **THEN** the notice says 3 jobs, "Retry them, or dismiss them.", and the list its link opens has those 3 jobs
