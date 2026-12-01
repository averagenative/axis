## ADDED Requirements

### Requirement: A disc in a download is one thing
An import SHALL recognise a DVD disc folder (a folder holding `VIDEO_TS.IFO` and its title sets, named `VIDEO_TS` or not, any case), a Blu-ray disc folder (`BDMV/index.bdmv`) and a disc image (`.iso`, `.img`). A disc's files SHALL be listed under it and SHALL NOT be judged as films of their own: no VOB SHALL be probed, offered as the file to import, or taken as the film, and a VOB a person chooses as the film SHALL be refused. A Blu-ray folder and a disc image SHALL block an import that has no other film, with a sentence that says Axis cannot make one file of them. A DVD's titles SHALL be read from its information files (their backups when one cannot be read) by a reader that trusts no length or pointer of them: each title's playing time, the parts it plays, its chapters, and its audio and subtitle streams with their languages. A DVD whose title VOBs' packs are marked scrambled SHALL be refused: Axis does not decrypt discs.

#### Scenario: A download of VOB files
- **WHEN** a movie's download is a DVD disc folder whose title set has three VOB parts
- **THEN** the import does not say that several files could be the movie, lists the disc as one line with its title's length, parts and languages, and probes no VOB

#### Scenario: An encrypted disc
- **WHEN** a DVD's title VOBs are marked scrambled
- **THEN** the import is blocked saying that the disc is encrypted and Axis does not decrypt discs, and nothing is assembled

#### Scenario: A Blu-ray folder or an image
- **WHEN** a download is a Blu-ray disc folder, or a disc image
- **THEN** the import is blocked with the sentence for it, and nothing else is done

### Requirement: The title that is the film
For a movie, the DVD title SHALL be chosen by a person when they chose one; otherwise the title that fits the film's runtime by the import's runtime rule (when the runtime is not known: a title that is not too short beside the disc's longest) SHALL be the film when exactly one does. When several fit or none, the import SHALL be blocked, and its page SHALL list the titles with their lengths, parts, chapters and languages for a person to choose one. A title with several angles, of several program chains, or whose cells are interleaved with another's SHALL NOT be assembled, and the reason SHALL be said. For a series, the import SHALL be blocked and its page SHALL let a person choose the titles to assemble; once they are assembled, the files SHALL be assigned to episodes by hand, never guessed.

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
A DVD title SHALL be assembled into one Matroska file without re-encoding (LPCM audio stored losslessly as FLAC): on a worker that proved the download's disk, or on this server only when a person asks for it there and "Where converted files are checked" is not "Only on a worker". With no such worker, the import SHALL say which disk to mount on a worker, and offer this server when it is allowed. Before the file is used, it SHALL pass six numbered checks, judged by this server on what was measured: it was made to its end; its length is the title's within 2 seconds or 0.2 percent; it decodes whole; its picture, audio and subtitle streams are the title's with their languages; its chapters are the title's; its size is plausible against the title's VOB data. A file that fails a check SHALL NOT be imported: the import SHALL be blocked with the check's number and sentence, the file SHALL be removed from the work area, and a retry SHALL assemble the title again. A file that passed SHALL be moved into the download beside the disc folder, never into the disc folder, and the import SHALL take it as the film, as DVD, named by the normal naming. The disc folder SHALL NOT be changed; it SHALL be removed with the download as any imported download's files are.

#### Scenario: Assembled on this server
- **WHEN** no worker reads the download's disk, a person asks for the title on this server, and the setting allows it
- **THEN** the title is assembled, passes its checks, and the import places it in the library as DVD; the disc folder's files are exactly as they were

#### Scenario: A check fails
- **WHEN** the assembled file runs six seconds and the title's information file says 95 minutes
- **THEN** nothing is imported, the import is blocked with "failed check 2", and the assembled file is removed from the work area

#### Scenario: Only on a worker
- **WHEN** "Where converted files are checked" is "Only on a worker" and no worker reads the download's disk
- **THEN** the import is blocked saying which disk to mount on a worker, and this server is not offered
