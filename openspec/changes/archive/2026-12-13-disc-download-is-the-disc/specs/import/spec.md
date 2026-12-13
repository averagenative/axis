## MODIFIED Requirements

### Requirement: A DVD title assembled into one file
A DVD title SHALL be assembled into one Matroska file without re-encoding (LPCM audio stored losslessly as FLAC, its samples kept in step across every cut): on a worker that proved the download's disk, is connected, is not held paused and listed the kind in its last claim, or, with no such worker, on this server by itself (no click) when "Where converted files are checked" is not "Only on a worker", the import waiting on it and saying on its page that the title is being assembled on this server. Where it is "Only on a worker" and no such worker is connected, the import SHALL say which disk to mount on a worker; a title handed to the workers that none takes for half an hour while none that would is connected SHALL be given up the same way (assembled on this server when that is allowed, blocked when not). A file a worker made SHALL be taken only once this server has bound the file in the work area, by the name it gave the job, to the worker's digests of it (samples, and the whole file's SHA-256 unless "convert.confirm_whole_file" is off), and has measured it itself: ffprobe's reading always, the whole decode on this server when "Where converted files are checked" keeps checks here (else the worker's, bound by the digests). Before the file is used, it SHALL pass six numbered checks, judged by this server on what this server measured: it was made to its end; its length is the title's within 2 seconds or 0.2 percent; it decodes whole (for a file Axis made from the cells of a title of two cells or more, a decode that ended well and said nothing but that a decoded frame has the timestamp of the one before it, or a timestamp one step before that one (the null muxer's line whose first number is exactly one more than its second), as where two cells are joined, at most 16 times for each join and each decoded stream and at most 64 times in all, the two kinds counted together, decodes whole, and the check's sentence SHALL say how many times and the bound; the same said of a timestamp that goes back by two steps or more, or that goes forward, anything else said, more such lines than the bound, any such line in a file ffmpeg's DVD reader made or in a title of one cell, standard error longer than Axis keeps, or standard error not read to its end SHALL fail it); its picture, audio and subtitle streams are the title's with their languages (for a file ffmpeg's DVD reader made, as that reader presents them); its chapters are the title's (as that reader counts them, for its file); its size is plausible against the title's VOB data. A file that fails a check SHALL NOT be imported: the import SHALL be blocked with the check's number and sentence, the file SHALL be removed from the work area, and a retry SHALL assemble the title again. A file that passed SHALL be moved into the download beside the disc folder, never into the disc folder, under a name of its own ("DVD title NN from import I (assembled by Axis, R).mkv"), never over a file, and the import SHALL take it as the film, as DVD, named by the normal naming; when it cannot be moved, it SHALL stay checked in the work area for a retry to move. When the download is the disc folder itself (its information files at the download's top, so that no folder in the download holds the disc folder), nothing SHALL be written into the download: the file that passed SHALL stay in the work area of the download's disk under the name `disc-<title>-<attempt>.mkv` (its output's name with `.mkv`), given there without replacing a file, and the import SHALL take it from there as it takes a video of the download, through the same write guard and with the same rules (read-only storage, the mode chosen, never a copy where only hardlinks are allowed, the rename that never replaces a name, room for a copy above the free-space floor); a run that stopped SHALL find it again under either name, and an import blocked because such a download could not be placed, whose checked file waits in the work area, SHALL take that file when it is retried; neither SHALL assemble the title again. The import's page and the title's history SHALL then say in one sentence that the file came from the work area of that disk, assembled from the disc folder that is the download itself, and the disc's card SHALL say where the title's file is and why. The disc folder SHALL NOT be changed; it SHALL be removed with the download as any imported download's files are, when the import took every title chosen from it, after a move too and when the download is the disc folder itself (see "After a move, the folder is told by what the move left" and "A Usenet download's leftover folder is removed after its import"); the reason a disc's file carries SHALL say in a sentence which disc folder it is part of, "the download, which is a DVD disc folder" when the download is the disc folder itself. When check 3 allowed frames with the timestamp of the one before, or one step before it, the import SHALL keep that count with the library file it links (kept through a scan that finds the file again, at its path or moved, and dropped when other content is at its path), the file SHALL NOT be eligible for conversion while it has the count (the eligibility reason "Repeated timestamps from a DVD"), and the import's page SHALL NOT suggest converting it but say why. Dismissing an import, assigning it to another title or deleting its download SHALL stop its titles: their jobs cancelled, the titles failed, their outputs removed.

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

#### Scenario: The disc folder removed with the download
- **WHEN** a Usenet download that is the disc folder itself, or that holds the disc folder, is imported by a move, and the client removes the job
- **THEN** the download's folder is deleted with the disc folder, and the library's file stays

### Requirement: A Usenet download's leftover folder is removed after its import
After a Usenet download's import is recorded and its client has removed the job, the daemon SHALL delete the job's folder that the client left, with everything in it, and SHALL do so only when all of these hold: the path the client reported for the download when it completed is a full path with no "." or ".." part; it lies strictly inside the folder the client keeps Axis's category in, as the client says now, and is not that folder; the path mapping that reaches it also holds that folder; through the mapping it is the place the download was recorded at, on a known volume, and the import took its files from it or, for a file the client reported inside a job's folder, from that job's folder; it is not the volume's top or a folder of Axis's own; it is not inside a library root other than a downloads root, and is neither a root nor holds one; no other download still at its client and no import still open is in it or around it; it is reached without a symbolic link or another filesystem, is a folder, and is still the folder imported from: it still holds a file the import took from it, by name and inode (a file of a DVD disc folder in it whose every chosen title the import took counts as one, so that a download that is the disc folder itself, whose title's file was taken from the work area of its disk, is told as the folder imported from by the disc's own files), or, when the import moved its files, it passes the check of a folder a move left (see "After a move, the folder is told by what the move left"). When the client reported the download's file rather than its folder (as SABnzbd reports a job of one file), the folder deleted SHALL be the job's folder that holds the file, the first part beneath the category's folder on the way to it, and the rules about the place SHALL apply to that folder; a file the client put straight into the category's folder SHALL be deleted alone, by its inode, and the category's folder never. The library's files SHALL keep their own names. A torrent's files SHALL be removed this way only when its client no longer has the torrent, as the requirement on a torrent gone from its client says, or let go of it before the import moved its files. A folder that a rule refuses SHALL be left, and the import SHALL say which rule.

#### Scenario: Removed
- **WHEN** a Usenet download completed in its own folder inside the category's folder is imported and the client removes the job but keeps its folder
- **THEN** the folder is deleted with every file in it, the library's file is intact, and the import says the folder was deleted

#### Scenario: Removed after a move
- **WHEN** the import moved the download's files and the client removes the job
- **THEN** the folder is deleted with what the import did not take (an .nfo, a sample, par2 files), and the import says so

#### Scenario: The client reported the file
- **WHEN** the client reported the download as its one file inside the job's folder, or deeper in it
- **THEN** the job's folder is deleted with everything in it, and the import names that folder

#### Scenario: A file straight in the category's folder
- **WHEN** the client reported the download as a file directly in the category's folder
- **THEN** only that file is deleted, the category's folder and what else is in it stay, and the import says so

#### Scenario: The reported file replaced
- **WHEN** another file is at the reported file's place than the one imported
- **THEN** nothing is deleted and the import says why

#### Scenario: The category's folder itself
- **WHEN** the client reported the job's files in the category's folder itself, with no job folder
- **THEN** nothing is deleted and the import says the folder is the category's

#### Scenario: Outside the category
- **WHEN** the reported folder is not inside the client's folder for Axis's category, or the client keeps the category in no folder of its own
- **THEN** nothing is deleted and the import says why

#### Scenario: Inside the library
- **WHEN** the folder is inside a library root that holds media, or holds a root
- **THEN** nothing is deleted and the import names the root

#### Scenario: A symbolic link
- **WHEN** a symbolic link is at the folder's place or on the way to it
- **THEN** it is not followed, nothing is deleted, and the import says so

#### Scenario: Not the folder imported from
- **WHEN** the file the import took from the folder is no longer in it, and the import did not move it
- **THEN** nothing is deleted

#### Scenario: Imported from the job's folder
- **WHEN** the import took its files from the job's folder around the file the client reported
- **THEN** the job's folder is deleted, the import's files being looked for in it as they were recorded

#### Scenario: Torrent
- **WHEN** a torrent's files are imported by hardlink and its client removes the torrent
- **THEN** Axis removes no folder of it, and what happens to the torrent is still the setting's

#### Scenario: A download that is a DVD disc folder, hardlinked
- **WHEN** a Usenet download is a DVD disc folder itself, its title's file was taken from the work area of its disk by a hardlink, and the client removes the job
- **THEN** the folder is told as the one imported from by the disc's own files at their places with their inodes, and it is deleted with the disc folder

### Requirement: After a move, the folder is told by what the move left
For an import that moved its files, the identity check of its leftover folder SHALL be, besides the rules of the place: no file of the import is kept (a move across volumes that kept the download's file leaves the folder, naming the file and why); the folder at the place has the inode the import recorded for it when it walked it, before anything was moved out; every video the import moved is in the library where it was placed, a regular file with the inode recorded; and nothing in the folder, within the removal's bounds, is a file of feature size (a quarter of the smallest video moved, and at most 1 GiB) that does not go with it: a video the import looked at and did not take, a file that is not media (a disc image, an archive), or anything the import did not record. What the import classified as a sample or an extra it does not import, a file of a DVD disc folder of the download whose every chosen title the import placed and took (the disc's own files by their names, straight in the folder that holds its `VIDEO_TS.IFO`, which is the folder the titles were chosen from; the download's top when the download is the disc folder itself), and every smaller file, SHALL go with the folder. A disc's file of feature size that does not go (a DVD disc folder no title was taken from, such as a second disc folder; one with a chosen title not placed, or placed and not taken; a Blu-ray disc folder; a disc image) SHALL leave the folder, the import naming the file and saying, in words of a disc, that the import took no title, or not every chosen title, from that disc, or that it is a Blu-ray disc folder or a disc image Axis does not import. Every download Axis follows at the client that is not finally closed SHALL count among the downloads that keep a folder in or around them, by what the client says of it now (its place, in progress too; or its name), and a torrent left seeding by its place; the client SHALL be asked once per run of the folder step, after whether the target is already gone is decided. When what the client has cannot be fully known (it cannot be asked, its list is not whole or holds what Axis could not read), the folder SHALL wait. A download the client keeps loose in its folder for Axis SHALL make a file straight in that folder wait, and SHALL NOT keep a job's own folder (proven by the rules below). A folder that fails any of these SHALL be left, the import naming why (and a file that keeps it, by name); a folder already gone SHALL be "gone", not an error.

#### Scenario: Another video in it
- **WHEN** a feature-size video the import knows nothing of is in the folder
- **THEN** the folder is left and the import names the video

#### Scenario: A video the import did not take
- **WHEN** the import looked at a video of feature size in the folder and did not take it (too short to be the film and not named as an extra)
- **THEN** the folder is left and the import names it

#### Scenario: A disc image
- **WHEN** a large file that is not media is in the folder
- **THEN** the folder is left and the import names it

#### Scenario: A download's file kept
- **WHEN** a move across volumes kept a download's file because its copy was not in the library
- **THEN** the folder is left, naming the file and why

#### Scenario: A download in progress in it
- **WHEN** the client says a download Axis follows, still in progress, has its files in the folder
- **THEN** the folder is left

#### Scenario: A download kept loose
- **WHEN** the client keeps a torrent loose in its folder for Axis, and an import's own job folder is to be removed
- **THEN** the job's folder is removed; and a job's file moved out of that folder is recorded as gone

#### Scenario: Another folder of its name
- **WHEN** the folder was deleted and another made at its name
- **THEN** it is left: it is not the folder the import walked

#### Scenario: The moved file not in the library
- **WHEN** the file the import moved is not in the library as it was placed
- **THEN** the folder is left, saying so

#### Scenario: Gone already
- **WHEN** something else deleted the folder after the import
- **THEN** it is recorded as gone

#### Scenario: A DVD disc folder whose title the import took
- **WHEN** the import moved the file of the title assembled from the download's DVD disc folder (beside the disc folder in the download, or from the work area when the download is the disc folder itself), and the disc's VOB files are of feature size
- **THEN** the folder is deleted with the disc folder, and the import says so

#### Scenario: A disc the import took no title from
- **WHEN** the folder also holds a second DVD disc folder from which no title was taken, a Blu-ray disc folder or a disc image, or the title chosen from the DVD disc folder is not placed or was not taken
- **THEN** the folder is left, and the import names a file of that disc and says that the import took no title, or not every chosen title, from it, or that it is a Blu-ray disc folder or a disc image, never that it is a video the import looked at and did not take
