## ADDED Requirements

### Requirement: Each track's packets in a check result
A worker SHALL measure check 6's packet lists of both files with the shared measurement code and report them, where both files' lists were read, as an optional member of its check result, `"spans": {"source": [SPAN, ...], "output": [SPAN, ...]}`, one SPAN per stream that has packets. SPAN is an array of eleven integers: the stream's index, its packets, its packets with a time, its clock's numerator and denominator (both 0 for none), and, in nanoseconds, its first packet's start, its latest start, its largest end, its last packet's duration, its common duration and its largest. The member SHALL be written only where the lists were read, and SHALL be added without a new protocol version. The daemon SHALL refuse it as malformed when a member is missing, not its own or out of range, an entry has other than eleven integers, or the member is present without both packet counts, and SHALL refuse the result when the spans do not fit each other or the plan (Nothing a worker says is trusted): an index twice, more packets with a time than packets, times out of order, or a picture's packets other than its reported count. A worker whose result with the member is refused as malformed SHALL report it again without the member, once, before it drops the second look at a decode, and SHALL log that the daemon is to be updated first. A worker of an earlier release SHALL be served as before.

#### Scenario: Written and read back
- **WHEN** a worker reports a result with the spans
- **THEN** the daemon reads them back the same and judges check 6 as it would have had it measured itself

#### Scenario: Not of the right form
- **WHEN** a span has ten numbers, a fraction or a member of its own, or the spans come without the packet counts
- **THEN** the result is refused

#### Scenario: A daemon of an earlier release
- **WHEN** a daemon refuses a result with the spans
- **THEN** the worker reports the result without them, and that daemon judges check 6 as it always did
