## ADDED Requirements

### Requirement: An encode that would not have been smaller is an outcome
A conversion whose encode was stopped because its output reached the file's size SHALL be rejected by check 9 with plain words that say so and how much of the file was read, not failed. Its output SHALL be removed and the original SHALL be left as it was. Its job SHALL succeed, with no retry offered and no notice sent. The file SHALL be remembered for the revision, so that a later request of it with that revision is refused saying why; a new revision MAY try it again. The figures (what was read of the file and what was written) SHALL be recorded. An encode stopped for its size with nothing written SHALL be a failure, as before. The same SHALL hold for a single conversion, a run's conversion and the conversions of this server's own worker.

#### Scenario: Stopped at the size of the file
- **WHEN** the encoder writes its output until the size limit stops it
- **THEN** the conversion is rejected by check 9 saying that the result would not have been smaller than the file, its job succeeds, nothing failed, the file is remembered, its output is gone and the original is unchanged

#### Scenario: Asked for again
- **WHEN** the same file is asked for again with the same revision
- **THEN** the request is refused, saying that an earlier conversion with this version would not have been smaller

#### Scenario: Nothing written
- **WHEN** the encoder is stopped for its size before it wrote anything
- **THEN** the conversion fails as before

### Requirement: A failed encode ends its conversion at once
A worker's report that an encode failed for good, or was cancelled, SHALL end its conversion in the same transaction as its job, failed or cancelled with the reason the worker gave, so that a run settles the file at its next step. A conversion that has moved on SHALL be left as it is. An encode whose worker went away SHALL still be ended by the tidy job.

#### Scenario: The report ends it
- **WHEN** a worker reports that the encode of a conversion failed for good
- **THEN** the conversion is failed, saying "The encode failed:" and the worker's reason, when its job is, before any tidy job runs

#### Scenario: A run asks for the next file
- **WHEN** a run with one worker asked for a file whose encode then failed for good, and the next file's encode would not have been smaller
- **THEN** the run's next step after each result settles that file (failed, then skipped as not smaller) and, after the failure, asks for the next file, with no tidy job run
