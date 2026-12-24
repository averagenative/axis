## ADDED Requirements

### Requirement: An encode that would not have been smaller is an outcome
A conversion whose encode was stopped because its output reached the file's size, or because, after at least a quarter of the file was read, its output was at least 1.1 times what was read, SHALL be rejected by check 9 with plain words that say so and where it was stopped, not failed. Its output SHALL be removed and the original SHALL be left as it was. Its job SHALL succeed, with no retry offered and no notice sent. The file SHALL be remembered for the revision, so that a later request of it with that revision is refused saying why; a new revision MAY try it again. The figures (what was read of the file and what was written) SHALL be recorded. An encode stopped for its size with nothing written SHALL be a failure, as before. The same SHALL hold for a single conversion, a run's conversion and the conversions of this server's own worker.

#### Scenario: Stopped at the size of the file
- **WHEN** the encoder writes its output until the size limit stops it
- **THEN** the conversion is rejected by check 9 saying that the result would not have been smaller than the file, its job succeeds, nothing failed, the file is remembered, its output is gone and the original is unchanged

#### Scenario: Stopped early
- **WHEN** after half of the file was read the output is already 1.2 times what was read
- **THEN** the encode is stopped there and the conversion is rejected the same way, its words saying how much of the file was read and where the output was heading

#### Scenario: Asked for again
- **WHEN** the same file is asked for again with the same revision
- **THEN** the request is refused, saying that an earlier conversion with this version would not have been smaller

#### Scenario: Nothing written
- **WHEN** the encoder is stopped for its size before it wrote anything
- **THEN** the conversion fails as before
