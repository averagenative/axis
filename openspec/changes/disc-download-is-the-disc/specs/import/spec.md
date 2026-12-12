## MODIFIED Requirements

### Requirement: A DVD title assembled into one file
A DVD title SHALL be assembled into one Matroska file without re-encoding (LPCM audio stored losslessly as FLAC, its samples kept in step across every cut): on a worker that proved the download's disk, is connected, is not held paused and listed the kind in its last claim, or, with no such worker, on this server by itself (no click) when "Where converted files are checked" is not "Only on a worker", the import waiting on it and saying on its page that the title is being assembled on this server. Where it is "Only on a worker" and no such worker is connected, the import SHALL say which disk to mount on a worker; a title handed to the workers that none takes for half an hour while none that would is connected SHALL be given up the same way (assembled on this server when that is allowed, blocked when not). A file a worker made SHALL be taken only once this server has bound the file in the work area, by the name it gave the job, to the worker's digests of it (samples, and the whole file's SHA-256 unless "convert.confirm_whole_file" is off), and has measured it itself: ffprobe's reading always, the whole decode on this server when "Where converted files are checked" keeps checks here (else the worker's, bound by the digests). Before the file is used, it SHALL pass six numbered checks, judged by this server on what this server measured: it was made to its end; its length is the title's within 2 seconds or 0.2 percent; it decodes whole (for a file Axis made from the cells of a title of two cells or more, a decode that ended well and said nothing but that a decoded frame has the timestamp of the one before it, or a timestamp one step before that one (the null muxer's line whose first number is exactly one more than its second), as where two cells are joined, at most 16 times for each join and each decoded stream and at most 64 times in all, the two kinds counted together, decodes whole, and the check's sentence SHALL say how many times and the bound; the same said of a timestamp that goes back by two steps or more, or that goes forward, anything else said, more such lines than the bound, any such line in a file ffmpeg's DVD reader made or in a title of one cell, standard error longer than Axis keeps, or standard error not read to its end SHALL fail it); its picture, audio and subtitle streams are the title's with their languages (for a file ffmpeg's DVD reader made, as that reader presents them); its chapters are the title's (as that reader counts them, for its file); its size is plausible against the title's VOB data. A file that fails a check SHALL NOT be imported: the import SHALL be blocked with the check's number and sentence, the file SHALL be removed from the work area, and a retry SHALL assemble the title again. A file that passed SHALL be moved into the download beside the disc folder, never into the disc folder, under a name of its own ("DVD title NN from import I (assembled by Axis, R).mkv"), never over a file, and the import SHALL take it as the film, as DVD, named by the normal naming; when it cannot be moved, it SHALL stay checked in the work area for a retry to move. When the download is the disc folder itself (its information files at the download's top, so that no folder in the download holds the disc folder), nothing SHALL be written into the download: the file that passed SHALL stay in the work area of the download's disk under the name `disc-<title>-<attempt>.mkv` (its output's name with `.mkv`), given there without replacing a file, and the import SHALL take it from there as it takes a video of the download, through the same write guard and with the same rules (read-only storage, the mode chosen, never a copy where only hardlinks are allowed, the rename that never replaces a name, room for a copy above the free-space floor); a run that stopped SHALL find it again under either name, and an import blocked because such a download could not be placed, whose checked file waits in the work area, SHALL take that file when it is retried; neither SHALL assemble the title again. The import's page and the title's history SHALL then say in one sentence that the file came from the work area of that disk, assembled from the disc folder that is the download itself, and the disc's card SHALL say where the title's file is and why. The disc folder SHALL NOT be changed; it SHALL be removed with the download as any imported download's files are. When check 3 allowed frames with the timestamp of the one before, or one step before it, the import SHALL keep that count with the library file it links (kept through a scan that finds the file again, at its path or moved, and dropped when other content is at its path), the file SHALL NOT be eligible for conversion while it has the count (the eligibility reason "Repeated timestamps from a DVD"), and the import's page SHALL NOT suggest converting it but say why. Dismissing an import, assigning it to another title or deleting its download SHALL stop its titles: their jobs cancelled, the titles failed, their outputs removed.

#### Scenario: Assembled on this server
- **WHEN** no worker reads the download's disk and the setting allows this server to assemble (nobody selects anything)
- **THEN** the title is assembled, passes its checks, and the import places it in the library as DVD; the disc folder's files are exactly as they were

#### Scenario: A check fails
- **WHEN** the assembled file runs six seconds and the title's information file says 95 minutes
- **THEN** nothing is imported, the import is blocked with "failed check 2", and the assembled file is removed from the work area

#### Scenario: Only on a worker
- **WHEN** "Where converted files are checked" is "Only on a worker" and no worker reads the download's disk
- **THEN** the import is blocked saying which disk to mount on a worker, and this server does not assemble it

#### Scenario: Frames with the timestamp of the one before
- **WHEN** the whole decode of an assembled title ends well and says nothing but, three times, that a decoded frame has the same timestamp as the one before it
- **THEN** check 3 passes, its sentence says three times, and the title is imported

#### Scenario: A timestamp one step back
- **WHEN** the whole decode of an assembled title ends well and says nothing but, three times, that a decoded frame has the same timestamp as the one before it and, once, that a frame's timestamp is one step before the one before it (such as `stream 0: 40 >= 39`)
- **THEN** check 3 passes, its sentence says four times and the bound, the title is imported, and its library file keeps the count of four

#### Scenario: A timestamp two steps back
- **WHEN** the whole decode also says that a frame's timestamp is two steps before the one before it (such as `stream 0: 41 >= 39`), or that it is after it (such as `stream 0: 39 >= 40`)
- **THEN** check 3 fails, its sentence quotes that line and counts the others, and nothing is imported

#### Scenario: More than the bound
- **WHEN** the whole decode says the same timestamp, or one step back, of one frame more than the bound, the two kinds together (49 for a title of two cells, a picture and two sound tracks; 65 for a title of many cells)
- **THEN** check 3 fails, its sentence gives the count and the bound, and nothing is imported

#### Scenario: Not where the cells are joined
- **WHEN** the decode of a file ffmpeg's DVD reader made, or of a title of one cell, says once that a decoded frame has the same timestamp as the one before it, or one step before it
- **THEN** check 3 fails, its sentence quotes the line and says why such a line is not allowed there, and nothing is imported

#### Scenario: Not converted afterwards
- **WHEN** a title whose check 3 allowed three such frames is imported, and a conversion run of its library folder is planned
- **THEN** the library file keeps the count, the run leaves it out with the reason "Repeated timestamps from a DVD", a conversion of it asked for by hand is refused with that reason, and the import's page does not suggest converting it

#### Scenario: A worker's word
- **WHEN** a worker reports the title's measurements for a file in the work area that is not the title, with that file's digests
- **THEN** this server's own reading of the file fails check 2, nothing is imported, and the file is removed

#### Scenario: Digests that are not the file's
- **WHEN** the digests a worker reports are not those of the file in the work area
- **THEN** nothing the worker measured is taken, the title fails, and the file is removed

#### Scenario: Workers that would never take it
- **WHEN** the only workers that proved the download's disk are of an earlier release, held paused, or not connected
- **THEN** the import is blocked at once saying which disk to mount, and does not wait

#### Scenario: Dismissed while assembling
- **WHEN** a person dismisses an import whose title a worker is assembling
- **THEN** the job is cancelled, the title fails, and a result the worker sends afterwards is let go

#### Scenario: Two disc folders side by side
- **WHEN** titles of `Box/Disc 1` and `Box/Disc 2` are both assembled, and a file in `Box` has a name Axis would give
- **THEN** each title's file has a name of its own, and no file is written over

#### Scenario: The download is the disc folder itself
- **WHEN** a movie's download has the DVD's files at its top (`VIDEO_TS.IFO` in the download's own folder), and its title is assembled and passes its checks
- **THEN** the file stays in the work area of the download's disk as `disc-<title>-<attempt>.mkv`, the import takes it from there as DVD by the import's mode, the download's files are exactly as they were with nothing added beside them, and the import's page and the film's history say that the file came from the work area of that disk

#### Scenario: Taken up again after the file got its name
- **WHEN** a run stopped after such a checked file got its `.mkv` name in the work area, before that was recorded
- **THEN** the next run finds that very file, imports it, and assembles nothing again

#### Scenario: Retried after the earlier refusal
- **WHEN** an import was blocked saying that the download is the disc folder itself, its checked file waits in the work area, and a person selects Retry
- **THEN** the import takes that file from the work area, and nothing is assembled again

#### Scenario: Read-only storage while it waits
- **WHEN** storage is read-only while such a title waits checked in the work area
- **THEN** the import waits, nothing is renamed or written, and once storage can be written again the file is imported

#### Scenario: A disc in a folder of its own
- **WHEN** the disc folder is in a folder of the download (such as `Hearth.1995.PAL.DVDR-GRP/VIDEO_TS`)
- **THEN** its title's file is moved beside the disc folder, as before, and every sentence about it is as before
