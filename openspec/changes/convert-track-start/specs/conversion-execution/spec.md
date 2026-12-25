## ADDED Requirements

### Requirement: Each kept track starts and lasts as in the original
Check 6 SHALL, besides comparing the streams' stated durations and the picture's packet count, read every packet of both files in one bounded ffprobe run each (the check's time limit, an output cap and the standard error cap; a run stopped by a limit, or a list Axis does not read whole, fails the check), and SHALL judge each stream the conversion keeps (the picture, every sound track, copied or made anew, and every copied subtitle) against the same stream of the original by its own packets. Its start, counted from the file's first picture packet, SHALL differ from the original's by no more than two ticks of the coarsest of the track's and the picture's clocks in both files, plus, where the picture is made anew, half of the longer of the two pictures' common packet durations, plus, for a track made anew, its largest packet's duration; never more than 49 ms. Its length, from its first packet's start to its last packet's end, SHALL differ from the original's by no more than two such ticks for a copied track, two ticks and two of its largest packets for a sound track made anew (never more than 49 ms), and two ticks and, where the picture is made anew, one frame for the picture. A copied subtitle SHALL be judged by its last packet's start against its first's, within two ticks, never more than 49 ms. For a copied track, a last packet at the track's common duration where the original's last packet is shorter SHALL NOT count against its length. A packet without a presentation time SHALL be placed at its decoding time plus the stream's reordering delay in common durations. A stream with times in one file and none in the other, or a picture without times, SHALL fail the check. Subtitles made anew, attachments, attached pictures and data streams are not judged. The check's sentence SHALL name the stream, both files' figures and the tolerance.

#### Scenario: A copied sound track moved as a whole
- **WHEN** a conversion copies a sound track and its packets are written 100 ms later, or 3 s later, against the picture, from a clean original or one whose copied track is damaged
- **THEN** check 6 rejects it, saying the copied sound track starts that much later against the picture than in the original, and the original is unchanged

#### Scenario: A sound track made anew moved
- **WHEN** a sound track made anew starts 100 ms earlier or later than in the original
- **THEN** check 6 rejects it

#### Scenario: A copied track cut short
- **WHEN** the last packets of a copied track are missing and the file's stated duration is the original's
- **THEN** check 6 rejects it by the track's own length

#### Scenario: Honest conversions
- **WHEN** the profiles' plans convert generated clips from Matroska, MP4, MPEG-TS, AVI and MPEG-PS with sound at 32 kHz or more
- **THEN** check 6 passes and says how far apart the streams kept are

#### Scenario: Measured by a worker of an earlier release
- **WHEN** a worker's check result has no spans
- **THEN** check 6 is judged by the stated durations and the picture's packet count as before, and says that each track's start and length were not measured

### Requirement: A copied track's short last packet
In check 5's second look (A copied track damaged in the original), the last packet's duration of a copied track SHALL NOT count as a difference when both lists hold as many packets, the converted file's last packet has the converted track's common duration (the duration most of its other packets have) and the original's last packet is shorter. Every other packet's duration, and every packet's size, CRC and timestamps, SHALL be compared as before.

#### Scenario: A Matroska file ending on a short sound packet
- **WHEN** a damaged E-AC-3 track whose last packet is shorter than the others is copied and written with that packet at the track's common duration
- **THEN** check 5 passes by its second look

#### Scenario: Any other duration
- **WHEN** the converted last packet is longer than the common duration, or the original's is the longer, or a packet before the last differs
- **THEN** the difference counts as before

### Requirement: Check 6 found too lenient before version 3
The checks' rules SHALL be version 3, and the build SHALL mark check 6 too lenient before version 3 (Rejections and passes by a rule found wrong since): a trial that passed every check judged before version 3 SHALL count no more towards proving its revision, and a conversion whose checks all passed before version 3 and that was not placed SHALL be checked from the start. The build SHALL NOT mark check 5 wrongly strict for its last-packet rule.

#### Scenario: A pass by version 2 waiting to be placed
- **WHEN** a replacement whose checks passed by version 2 is finished by this build
- **THEN** it is measured and checked again from the start before it is placed

#### Scenario: A trial passed by version 2
- **WHEN** a trial passed every check judged by version 2
- **THEN** it is no trial towards proving its revision, its page says check 6 was found too lenient and why, and a proof already recorded stays
