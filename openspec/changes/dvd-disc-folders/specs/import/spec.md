## ADDED Requirements

### Requirement: A disc in a download is one thing
An import SHALL recognise a DVD disc folder (a folder holding `VIDEO_TS.IFO` or its backup `VIDEO_TS.BUP` and its title sets, named `VIDEO_TS` or not, any case), a Blu-ray disc folder (`BDMV/index.bdmv`) and a disc image (`.iso`, `.img`). A disc's files SHALL be listed under it and SHALL NOT be judged as films of their own: no VOB SHALL be probed, offered as the file to import, or taken as the film, and a VOB a person chooses as the film SHALL be refused. A Blu-ray folder and a disc image SHALL block an import that has no other film, with a sentence that says Axis cannot make one file of them. At most 16 DVD folders of one download SHALL be read; a download with more SHALL be blocked as having too many disc folders, with their number, and the VOBs of every one of them SHALL still be the disc's, never a film's. A DVD's titles SHALL be read from its information files (their backups when one cannot be read) by a reader that trusts no length or pointer of them, reads a title table whose last byte is 0 as libdvdread does, and reads the picture's size from its attributes' picture size bits: each title's playing time, the parts it plays, its chapters, and its audio and subtitle streams with their languages. A disc folder in which a file named as one of the disc's is a symbolic link or not a plain file SHALL NOT be read. A title whose plan the job's reader would refuse (a length of nothing or more than a day, a chapter at or past its end, too many chapters) SHALL be refused when the disc is read, not picked. A DVD whose title VOBs' packs are marked scrambled SHALL be refused: Axis does not decrypt discs.

#### Scenario: A download of VOB files
- **WHEN** a movie's download is a DVD disc folder whose title set has three VOB parts
- **THEN** the import does not say that several files could be the movie, lists the disc as one line with its title's length, parts and languages, and probes no VOB

#### Scenario: An encrypted disc
- **WHEN** a DVD's title VOBs are marked scrambled
- **THEN** the import is blocked saying that the disc is encrypted and Axis does not decrypt discs, and nothing is assembled

#### Scenario: A Blu-ray folder or an image
- **WHEN** a download is a Blu-ray disc folder, or a disc image
- **THEN** the import is blocked with the sentence for it, and nothing else is done

#### Scenario: Seventeen disc folders
- **WHEN** a download holds 17 DVD disc folders
- **THEN** the import is blocked as having too many disc folders, says 17 and the limit of 16, and no VOB of any of them is a candidate

#### Scenario: A link among the disc's files
- **WHEN** a disc folder's `VTS_01_2.VOB` is a symbolic link to a file elsewhere
- **THEN** the disc is not read, and the import says which file is a link

### Requirement: The title that is the film
For a movie, the DVD title SHALL be chosen by a person when they chose one (a choice made again replaces the one before, a title already moved into the download included: that file SHALL be left alone, known by its name as Axis's); otherwise the title that fits the film's runtime by the import's runtime rule (when the runtime is not known: a title that is not too short beside the disc's longest) SHALL be the film when exactly one does. When several fit or none, the import SHALL be blocked, and its page SHALL list the titles with their lengths, parts, chapters and languages for a person to choose one. A title with several angles, of several program chains, or whose cells are interleaved with another's SHALL NOT be assembled, and the reason SHALL be said. For a series, the import SHALL be blocked and its page SHALL let a person choose the titles to assemble; once they are assembled, the files SHALL be assigned to episodes by hand, never guessed.

#### Scenario: One title fits
- **WHEN** a disc's titles run 3, 118 and 25 minutes and the film runs 120
- **THEN** the 118-minute title is assembled

#### Scenario: Two cuts
- **WHEN** two titles fit the film's runtime
- **THEN** the import is blocked, the page lists the titles, and the title a person chooses is assembled

#### Scenario: A series' disc
- **WHEN** a series' download is a DVD disc folder
- **THEN** the import is blocked saying that Axis does not guess which title is which episode, and offers the titles to assemble

### Requirement: A DVD title assembled into one file
A DVD title SHALL be assembled into one Matroska file without re-encoding (LPCM audio stored losslessly as FLAC, its samples kept in step across every cut): on a worker that proved the download's disk, is connected, is not held paused and listed the kind in its last claim, or, with no such worker, on this server by itself (no click) when "Where converted files are checked" is not "Only on a worker", the import waiting on it and saying on its page that the title is being assembled on this server. Where it is "Only on a worker" and no such worker is connected, the import SHALL say which disk to mount on a worker; a title handed to the workers that none takes for half an hour while none that would is connected SHALL be given up the same way (assembled on this server when that is allowed, blocked when not). A file a worker made SHALL be taken only once this server has bound the file in the work area, by the name it gave the job, to the worker's digests of it (samples, and the whole file's SHA-256 unless "convert.confirm_whole_file" is off), and has measured it itself: ffprobe's reading always, the whole decode on this server when "Where converted files are checked" keeps checks here (else the worker's, bound by the digests). Before the file is used, it SHALL pass six numbered checks, judged by this server on what this server measured: it was made to its end; its length is the title's within 2 seconds or 0.2 percent; it decodes whole (for a file Axis made from the cells of a title of two cells or more, a decode that ended well and said nothing but that a decoded frame has the timestamp of the one before it, as where two cells are joined, at most 16 times for each join and each decoded stream and at most 64 times in all, decodes whole, and the check's sentence SHALL say how many times and the bound; the same said of a timestamp that goes back, anything else said, more such lines than the bound, any such line in a file ffmpeg's DVD reader made or in a title of one cell, standard error longer than Axis keeps, or standard error not read to its end SHALL fail it); its picture, audio and subtitle streams are the title's with their languages (for a file ffmpeg's DVD reader made, as that reader presents them); its chapters are the title's (as that reader counts them, for its file); its size is plausible against the title's VOB data. A file that fails a check SHALL NOT be imported: the import SHALL be blocked with the check's number and sentence, the file SHALL be removed from the work area, and a retry SHALL assemble the title again. A file that passed SHALL be moved into the download beside the disc folder, never into the disc folder, under a name of its own ("DVD title NN from import I (assembled by Axis, R).mkv"), never over a file, and the import SHALL take it as the film, as DVD, named by the normal naming; when it cannot be moved, it SHALL stay checked in the work area for a retry to move. The disc folder SHALL NOT be changed; it SHALL be removed with the download as any imported download's files are. When check 3 allowed frames with the timestamp of the one before, the import SHALL keep that count with the library file it links (kept through a scan that finds the file again, at its path or moved, and dropped when other content is at its path), the file SHALL NOT be eligible for conversion while it has the count (the eligibility reason "Repeated timestamps from a DVD"), and the import's page SHALL NOT suggest converting it but say why. Dismissing an import, assigning it to another title or deleting its download SHALL stop its titles: their jobs cancelled, the titles failed, their outputs removed.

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

#### Scenario: A timestamp that goes back
- **WHEN** the whole decode also says that a frame's timestamp is before the one before it, or says the same of one frame more than the bound (49 for a title of two cells, a picture and two sound tracks; 65 for a title of many cells)
- **THEN** check 3 fails, its sentence quotes that line or gives the count and the bound, and nothing is imported

#### Scenario: Not where the cells are joined
- **WHEN** the decode of a file ffmpeg's DVD reader made, or of a title of one cell, says once that a decoded frame has the same timestamp as the one before it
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
