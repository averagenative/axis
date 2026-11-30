## ADDED Requirements

### Requirement: The settling of a converted file is recorded before it is made
Before the daemon settles a converted file (gives it the original's owner, mode and modification time), it SHALL record the stamp settling gives it as far as it is known before (its inode and size, and the original's modification time), as intended, with the whole SHA-256 of the file whose checks passed: the one the checks have, or, for a file checked on this server, read whole then, except where "Where converted files are checked" is "Only on a worker". It SHALL NOT settle the file until that record is known to be made. After settling, it SHALL record the stamp the file has. A finish job after a stop, or a lost record, between settling and that second record SHALL know the settled file by the intent, and place it without measuring or binding anything again, only when the intent was recorded with a SHA-256, the file read whole on the server has it, and the checks are not "Only on a worker"; any other such file SHALL be checked from the start.

#### Scenario: The settled stamp lost
- **WHEN** a replacement whose checks were measured on this server is settled and the record of its stamp is lost each time it is made
- **THEN** the finish job stops with the file settled and its intent recorded, and the next finish job places that file without a decode or a picture comparison

#### Scenario: An intent without its digest
- **WHEN** a settled file whose stamp was lost has an intent recorded without a whole-file SHA-256
- **THEN** the next finish job checks it from the start, measuring it again

#### Scenario: Only on a worker
- **WHEN** a settled file whose stamp was lost is found while "Where converted files are checked" is "Only on a worker"
- **THEN** the server does not read it whole: the file is checked from the start, measured by a worker, and nothing is placed meanwhile

#### Scenario: The settled stamp's answer lost
- **WHEN** the record of a settled file's stamp commits and its answer is lost
- **THEN** the record is read, taken for made, and the file is placed in the same turn

#### Scenario: The intent lost
- **WHEN** the record of the settling's intent is lost each time it is made
- **THEN** nothing is settled, the file keeps the times its checks saw, and the next finish job settles and places it without measuring again

### Requirement: A conversion's end is recorded before its output is removed
When a conversion ends without its output placed because a check failed, because the output was not judged, because its checks could not be measured or bound, or because settling it was refused the original's owner and group, the daemon SHALL record that end (its state, its reason, the rules it was judged by, and for a file not worth it the memory that keeps it from being offered again) in one transaction before it removes the output. When the record cannot be made, nothing SHALL be removed and a later finish job SHALL judge the file again. An output whose removal fails after the record SHALL be left for the tidy job, which removes it after its grace time.

#### Scenario: A rejection whose record is lost
- **WHEN** a trial is rejected by check 9 and the record of the rejection is lost each time it is made
- **THEN** the converted file is still in the work area, the conversion is still being checked, and the next finish job rejects it by check 9, remembers that it was not worth it and removes the file

#### Scenario: Settling refused the owner, its record lost
- **WHEN** settling a converted file is refused the original's owner and group, and the record of the rejection is lost each time it is made
- **THEN** the converted file is still in the work area, and the next finish job records the rejection, saying why, and only then removes the file

## MODIFIED Requirements

### Requirement: Checks that passed are not judged again
When every check of a converted file has passed, the daemon SHALL record that file (its stamp and a digest of samples of its content, and the whole file's digest when a worker's measurements were bound by it) before anything changes it. A finish job tried again after that (a scan held the volume, a database error, a daemon that stopped) SHALL place that same file after checking again only that it is the file asked for, that the original is unchanged, that it is worth it and that the gates hold, without measuring or binding anything again, whether the checks were measured on this server or on a worker, and also while conversion work is held after a restart. The file SHALL be taken for the same one only when its inode, size and samples are those recorded and its times are those recorded when its checks passed, those Axis recorded after settling it, or, after a stop between settling and that record, the original's modification time with a change time not earlier than when its checks passed, as the intent recorded before settling names it (with its whole-file digest, and not under "Only on a worker") or (for measurements a worker made) as settling gives it, and, when recorded, the same whole-file digest. Any other file SHALL be checked from the start.

#### Scenario: A scan holds the volume after the checks passed
- **WHEN** the checks of a replacement measured on a worker passed, the output was settled, and the placement could not start because a scan held the volume
- **THEN** the next finish job places that file, its checks 5 to 8 as the worker's measurements found them, and does not reject it

#### Scenario: A stop at every step with the checks on a worker
- **WHEN** a replacement whose checks a worker measured stops before or after any step of settling and placing, with the same name or another container
- **THEN** the next run finishes it and the new file is under the library name

#### Scenario: Nothing heavy again on the server
- **WHEN** every check passed on this server and the placement could not start
- **THEN** the next finish job places the file without decoding it or comparing its pictures again

#### Scenario: Settled, its stamp not recorded
- **WHEN** every check passed on this server, the file was settled and the record of its stamp was lost
- **THEN** the next finish job places the file without decoding it or comparing its pictures again

#### Scenario: The file changed after the checks passed
- **WHEN** the converted file is touched after its checks passed and before it was placed
- **THEN** it is checked from the start, and measurements a worker made are not used for it

#### Scenario: The file changed while conversion work is held
- **WHEN** conversion work is held after a restart and the finish job of a conversion whose checks passed finds that its file is not that file any more
- **THEN** nothing is measured or handed out: the conversion waits, saying that conversion work is paused, and is checked from the start once conversion work is resumed

### Requirement: Replacement is atomic or recoverable
A replacement SHALL be performed only by the daemon, by one job at a time per conversion, holding a write guard and the shared form of the scan's volume lock, and proving the volume again before each change. At every instant the library SHALL hold either the complete original or the complete verified output under the file's name, and never a partial file. The original SHALL be retired into the volume's recycle folder and removed from it only after the replacement is in place, verified and recorded, and only after its retention (`convert.keep_original`, default zero). An interruption at any point SHALL leave a state from which the daemon completes or abandons the replacement from its own records without losing both files; when the records and the disk do not agree, nothing of the library or its recycle folder SHALL be removed and the conversion SHALL stop for a person, saying where each file is; its output still in the work area is then accounted for by nothing, SHALL be listed as a leftover and removed after the leftover time, and the conversion SHALL say so. The record of a replacement, and of a placement given up, SHALL be made again after a deadlock, and when its answer was lost SHALL be read before the finish job reports it failed; a record that is not made SHALL be made by the next finish job from what the disk holds.

#### Scenario: Same extension
- **WHEN** the output has the source's extension
- **THEN** it takes the source's name in one atomic step, and the original is then only in the recycle folder

#### Scenario: Different extension
- **WHEN** the output has a different extension
- **THEN** the new file is in place and durable before the source is retired, and if the new name already exists the replacement is refused

#### Scenario: Original removed after recording
- **WHEN** a replacement completes with a retention of zero
- **THEN** the original is removed from the recycle folder only after the conversion is recorded as done

#### Scenario: Interrupted placement
- **WHEN** the daemon stops at any point during placement and starts again
- **THEN** exactly one complete file is under the library name once recovery finishes, and the records agree with the disk

#### Scenario: Volume goes away
- **WHEN** the volume becomes unavailable during a conversion
- **THEN** nothing is concluded, and the conversion is completed or abandoned when the volume is provably back

#### Scenario: The records and the disk disagree before the output left the work area
- **WHEN** a replacement is taken up again before its output was moved out of the work area, and the original is no longer under its name
- **THEN** the conversion stops for a person and removes nothing of the library, and says that its output is still in the work area, listed as a leftover and removed after the leftover time

#### Scenario: A removed duplicate is never taken for the original
- **WHEN** a replacement into another container is taken up again after its new file was published, and meanwhile the original was removed as a duplicate (it is in the recycle folder, held by its recycle row)
- **THEN** the conversion does not take that file for its original, nor delete it: it stays in the recycle folder for its retention time and can be put back, and the conversion records its original as not found

#### Scenario: The replacement's record answered and the answer lost
- **WHEN** the record of a replacement commits and its answer is lost
- **THEN** the record is read, taken for made, and the original is removed from the recycle folder in the same turn

#### Scenario: The replacement's record not made
- **WHEN** the connection under the record of a replacement is lost before its COMMIT
- **THEN** the finish job stops with the new file under the library name, and the next records the replacement

#### Scenario: A placement given up whose record is lost
- **WHEN** a placement is given up because the original changed just before it, and its record's answer is lost, or the record is not made
- **THEN** the original is under its name as it was changed and the new file is gone; a record made is taken for made, and one not made is made by the next finish job, for the same reason
