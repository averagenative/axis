## MODIFIED Requirements

### Requirement: Eligibility with a stated reason
For a file and a target, the engine SHALL decide whether the file is eligible for conversion and, when it is not, SHALL give exactly one reason: the first that applies in this fixed order: not applicable (the target is for another kind of file or library), not present, pinned, repeated timestamps (a DVD title Axis assembled whose import counted frames with the timestamp of the one before, kept with its library file), not probed, probe failed (or timed out), probe stale (changed since probed, a stamp that is not the index's, or an older probe version), HDR uncertain (uncertain or unclassified), Dolby Vision, HDR10+, HDR source for an SDR-only target, interlaced, field order unknown, stream layout or container the target cannot carry, codec without figures (or lossless not known), lossy source, facts missing, facts inconsistent, already in a more efficient codec, already efficient, album not eligible as a whole, would not shrink enough, volume away. The same decision SHALL be used by estimates, plans and conversions. A fact that is missing or unknown and matters SHALL make the file not eligible with a reason, never eligible.

#### Scenario: Pinned file
- **WHEN** a pinned file is evaluated
- **THEN** it is not eligible, with reason pinned

#### Scenario: A DVD title with repeated timestamps
- **WHEN** a file whose import counted three frames with the timestamp of the one before (a DVD title Axis assembled) is evaluated, probed or not
- **THEN** it is not eligible, with reason repeated timestamps, labelled "Repeated timestamps from a DVD", in run lists, standing runs, a conversion asked for by hand and the savings estimates alike

#### Scenario: Dolby Vision
- **WHEN** a file whose main video stream is Dolby Vision is evaluated against a video target
- **THEN** it is not eligible, with reason Dolby Vision

#### Scenario: Uncertain HDR
- **WHEN** a file flagged as HDR-uncertain, or whose picture has no HDR class, is evaluated against a video target
- **THEN** it is not eligible, with reason HDR uncertain

#### Scenario: Already efficient
- **WHEN** a file is already in the target codec at or below the efficiency threshold
- **THEN** it is not eligible, with reason already efficient

#### Scenario: Lossy audio source
- **WHEN** an audio file with a lossy codec is evaluated against a target that does not explicitly allow lossy sources
- **THEN** it is not eligible, with reason lossy source

#### Scenario: Several reasons apply
- **WHEN** more than one reason applies to a file
- **THEN** the reason reported is the first in the fixed order

#### Scenario: Unknown facts fail closed
- **WHEN** a fact the decision or the estimate needs (the field order, the codec, whether audio is lossless, the duration, the picture size, the frame rate, a bitrate) is unknown
- **THEN** the file is not eligible, with the reason that names what is unknown

#### Scenario: Probe describes older content
- **WHEN** a file changed after it was probed, or its probe record's size, times or inode differ from the index
- **THEN** it is not eligible, with reason probe stale

#### Scenario: Volume away
- **WHEN** a file that would otherwise be eligible is on a volume that is away
- **THEN** it is not eligible now, with reason volume away, and the reports count it as converting from the index as it last was, marked
