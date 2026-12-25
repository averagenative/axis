## MODIFIED Requirements

### Requirement: Check work
A worker of protocol 3 SHALL offer to run `convert.verify` jobs. For one, it SHALL prove the volume, open the original read-only beneath the volume without following links and confirm its recorded stamp and the digest of its samples as for a conversion (with the same rules for mounts that do not keep file identities), open the output read-only in the volume's work area as a plain file of the recorded size, and make the measurements the job's plan names with the shared measurement code: a full decode of the output with its copied tracks' hashes, and, where that decode did not end cleanly, check 5's second look at the copied tracks (A copied track damaged in the original, conversion-execution), the picture's packets in both files, the original's copied tracks' hashes, and the similarity of the pictures at each point; and the SHA-256 of the whole output, computed while it reads the output, and the digests of samples of the output and of the original. It SHALL prove the volume again afterwards and report the figures and how each tool run ended, never a verdict. A tool run that was cancelled, could not start or crashed SHALL NOT be reported as a measurement.

#### Scenario: Measured and reported
- **WHEN** a worker runs a check job on a good output
- **THEN** it reports every measurement of the plan, the output's digests and the original's, and the daemon accepts the output

#### Scenario: The original changed
- **WHEN** the original's samples the worker reads differ from the digest in the job
- **THEN** it reports no measurement and fails the job saying the source changed

## ADDED Requirements

### Requirement: The second look at a decode in a check result
A worker SHALL report check 5's second look, where it made it, as an optional member of its check result, `"copied": {"rest": RUN, "decode": SHA-256 or null, "tracks": [{"output": ALONE or null, "source": ALONE or null, "times": TIMES or null, "first": ALONE or null}, ...]}`, one entry for each track the plan copies, in its order. `decode` is the signature of the full decode's standard error, with stream numbers kept. ALONE is `{"run": RUN, "dts": n, "other_bytes": n, "signature": SHA-256 or null, "packets": n or null, "time_base": [num, den] or null, "content": SHA-256 or null}`: how the track's decode alone ended, how many of its lines were the null muxer's complaint about a timestamp that did not increase, the bytes of its other lines, the signature of its standard error and, for a decode to the end whose packet list was read whole, the number of packets, the list's clock and the SHA-256 of the packets' sizes and CRCs (all three null otherwise). `output` and `source` are the decodes to the end; `first` is the converted file's track decoded up to its first error, signed as `decode` is. TIMES is `{"compared": bool, "largest_ns": n, "unmatched": n}`: whether the two lists' times were compared, the largest difference of a timestamp or a duration counted from each track's first packet, in nanoseconds, and how many values were known in one file and not in the other. Each member is null where the track was not decoded that way. The member SHALL be written only where the look was made, so that every other result reads as before, and SHALL be added without a new protocol version. The daemon SHALL refuse it as malformed when a member is missing, not its own or out of range, or a signature is not a SHA-256 in lower-case hexadecimal, and SHALL refuse the result when the look does not fit the plan or the decode (Nothing a worker says is trusted). A worker whose result with the member is refused as malformed SHALL report it again without the member, once, as workers of earlier releases reported it, and SHALL log that the daemon may be of an earlier release and is to be updated first. A worker of an earlier release SHALL be served as before.

#### Scenario: Written and read back
- **WHEN** a worker reports a result with the second look
- **THEN** the daemon reads it back the same and judges check 5 as it would have had it measured itself

#### Scenario: Not of the right form
- **WHEN** the look has a member it does not have, a negative count, a signature that is not a SHA-256 in hexadecimal, a clock of zero, a packet list without its count, times compared where a list is missing, or an original's track decoded where the converted file's was clean
- **THEN** the result is refused

#### Scenario: A daemon of an earlier release
- **WHEN** a daemon refuses a result with the second look
- **THEN** the worker reports the result without it, and that daemon rejects the file by check 5 as it always did
