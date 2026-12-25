## ADDED Requirements

### Requirement: Each kept track starts and lasts as in the original
Check 6 SHALL, besides comparing the streams' stated durations and the picture's packet count, read every packet of both files in one bounded ffprobe run each (the check's time limit, an output cap and the standard error cap; a run stopped by a limit, or a list Axis does not read whole, fails the check), and SHALL judge each stream the conversion keeps (the picture, every sound track, copied or made anew, and every copied subtitle) against the same stream of the original by its own packets. Its start, counted from the file's first picture packet, SHALL differ from the original's by no more than two ticks of the coarsest of the track's and the picture's clocks in both files, plus, where the picture is made anew, one frame of the original's picture, plus, for a track made anew, its largest packet's duration; never more than 49 ms. Its length, from its first packet's start to its last packet's end, SHALL differ from the original's by no more than two such ticks for a copied track, two ticks and two of its largest packets for a sound track made anew (never more than 49 ms), and two ticks and, where the picture is made anew, one frame of the original's picture for the picture. A frame of the original's picture SHALL be the duration most of its packets have or, where they carry none, the mean step from its first start to its latest; the converted file's durations SHALL NOT widen a tolerance. A copied subtitle SHALL be judged by its last packet's start against its first's, within two ticks, never more than 49 ms. For a copied track, a last packet at the track's common duration where the original's last packet is shorter SHALL NOT count against its length. A packet without a presentation time SHALL be placed at its decoding time plus the stream's reordering delay in common durations. A stream with times in one file and none in the other, or a picture without times, SHALL fail the check, and so SHALL the picture or a stream judged whose figures do not lie as a listing gives them (first start, latest start and largest end in that order, the last and common durations no longer than the largest, the last packet starting at or after the first), each relation within a tick of the stream's clock and at least 2 ns, since each figure is rounded to the nanosecond on its own. Subtitles made anew, attachments, attached pictures, data streams and the original's streams that the conversion does not keep are not judged, and their figures SHALL fail nothing. The file's own start (its first picture packet's time) SHALL NOT be compared, since honest conversions move it by the original's start; the starts against the picture show that every track moved alike. The check's sentence SHALL name the stream, both files' figures and the tolerance.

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
- **WHEN** the profiles' plans convert generated clips from Matroska, MP4, MPEG-TS, AVI and MPEG-PS with sound at 32 kHz or more, with ffmpeg 7.1 or 9
- **THEN** check 6 passes, with room of at least 13 ms on every start, and says how far apart the streams kept are

#### Scenario: Half a frame off the grid
- **WHEN** the picture is made anew and its first frame lands half a frame from where the original's was, as on ffmpeg 7.1 with AAC 21 ms before the picture at 23.976 frames a second
- **THEN** a copied sound track 21 ms apart passes, against 43 ms allowed, and one moved by 45 ms or 100 ms is rejected

#### Scenario: A converted picture that says its frames last longer
- **WHEN** the converted picture's packets carry durations longer than the original's
- **THEN** its length and the other tracks' starts are judged with the original's frame

#### Scenario: Figures rounded on their own
- **WHEN** an original has a stream the conversion does not keep, one packet on a clock of 1/1024 whose last packet starts 1 ns before its first once each figure is rounded
- **THEN** check 6 judges as without that stream, here and on a worker, and the daemon does not refuse the worker's figures

#### Scenario: Every track moved alike
- **WHEN** a conversion moves every stream by the same amount, as an MPEG-TS original whose clock starts at 101.4 s is written into Matroska from 0
- **THEN** check 6 passes: the file's own start is not compared

#### Scenario: A clock that jumps
- **WHEN** an MPEG-TS original's clock jumps by 10 s or more and ffmpeg removes the jump
- **THEN** check 6 rejects the file by the picture's length, and the original is kept

#### Scenario: Measured by a worker of an earlier release
- **WHEN** a worker's check result has no spans
- **THEN** check 6 is judged by the stated durations and the picture's packet count as before, and says that each track's start and length were not measured and that the pass counts as one by version 2 of the checks' rules

### Requirement: A copied track's short last packet
In check 5's second look (A copied track damaged in the original), the last packet's duration of a copied track SHALL NOT count as a difference when both lists hold as many packets, the converted file's last packet has the converted track's common duration (the duration most of its other packets have) and the original's last packet is shorter. Every other packet's duration, and every packet's size, CRC and timestamps, SHALL be compared as before.

#### Scenario: A Matroska file ending on a short sound packet
- **WHEN** a damaged E-AC-3 track whose last packet is shorter than the others is copied and written with that packet at the track's common duration
- **THEN** check 5 passes by its second look

#### Scenario: Any other duration
- **WHEN** the converted last packet is longer than the common duration, or the original's is the longer, or a packet before the last differs
- **THEN** the difference counts as before

### Requirement: Check 6 found too lenient before version 3
The checks' rules SHALL be version 3, and the build SHALL mark check 6 too lenient before version 3 (Rejections and passes by a rule found wrong since): a trial that passed every check judged before version 3 SHALL count no more towards proving its revision, and a conversion whose checks all passed before version 3 and that was not placed SHALL be checked from the start. A pass whose check 6 was judged without each track's figures (measured by a worker of an earlier release, or stored before the upgrade) SHALL be recorded as version 2, the version of the rule that judged it, so that the same holds for it; a rejection SHALL be recorded as version 3 whatever measured it. The build SHALL NOT mark check 5 wrongly strict for its last-packet rule.

#### Scenario: A pass by version 2 waiting to be placed
- **WHEN** a replacement whose checks passed by version 2 is finished by this build
- **THEN** it is measured and checked again from the start before it is placed

#### Scenario: A trial passed by version 2
- **WHEN** a trial passed every check judged by version 2
- **THEN** it is no trial towards proving its revision, its page says check 6 was found too lenient and why, and a proof already recorded stays

#### Scenario: A mixed fleet
- **WHEN** a worker of an earlier release measures the checks of a replacement and of a trial for this daemon
- **THEN** both pass by version 2's check 6 and are recorded as version 2: the replacement is placed in the same turn, or checked again from the start in a later one, and the trial proves nothing
