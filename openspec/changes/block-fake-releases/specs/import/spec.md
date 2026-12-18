## ADDED Requirements

### Requirement: A download that holds a program is a fake release, and nothing of it is imported
When the import of a download for any module (Movies, TV, Books) lists the download's files and one of them is a program, a script or a shortcut, the import SHALL import nothing of it, whatever else it holds, and SHALL NOT wait for a person. A file SHALL count as one by its last extension, without regard to case and after any dots and spaces at the end of its name, from one list that says why each extension is on it, and wherever it is in the folders the import looks into. No extension that a real release of a movie, an episode or a book carries SHALL be on the list. The import SHALL record every file with why it was not taken, and SHALL end dismissed with the reason `fake_release`, saying which program the download held and what Axis does, in one statement that requires the import to be running and nothing of it to be placed or moved. An import with no grab of Axis's to give up on (a folder a person chose, a download no search of Axis's sent) or one that an earlier run placed files of SHALL be blocked for a person instead, saying which program it holds.

#### Scenario: A program beside an episode
- **WHEN** a download of Harbour Lights S02E02 holds `Harbour.Lights.S02E02.1080p.WEB.h264-GRP.exe`, `readme/readme.mkv` and an episode with its subtitle and its .nfo
- **THEN** no file is imported, the import ends "Fake release: the download held a program (Harbour.Lights.S02E02.1080p.WEB.h264-GRP.exe)", and nothing waits for a person

#### Scenario: A double extension and a folder
- **WHEN** a download of Marrowfield Lanterns (2011) holds the film and `Codec/Install.Player.exe`, or the film and `Marrowfield.Lanterns.2011.1080p.BluRay.x264-MADEUP.mkv.exe`
- **THEN** each import ends as a fake release, and names the program by its path in the download

#### Scenario: What real releases carry
- **WHEN** a download holds the film, a sample, subtitles, an .nfo, a text, an .sfv, a picture, a link to a site and an e-book
- **THEN** it is imported, and nothing is taken for a program

#### Scenario: A book's formats
- **WHEN** the download of The Saltmere Ledger holds its EPUB, the book in the Kobo, Kindle, MOBI, PDF, CBZ and CBR formats, a cover and its package document
- **THEN** the EPUB is imported, and nothing is taken for a program

#### Scenario: A book's fake
- **WHEN** the download of The Saltmere Ledger holds its EPUB and `The Saltmere Ledger.pdf.exe`
- **THEN** nothing is imported, and the import ends as a fake release

#### Scenario: A restart in the middle
- **WHEN** the daemon stops after the import recorded the files and before it ended, and the import runs again
- **THEN** the import ends as a fake release once, with each file recorded once

### Requirement: Axis gives up on a fake release by itself
The follow-up of the module that grabbed a release whose download's latest import ended as a fake release SHALL do what Block and search again does, as Axis, through the path of a failed download. It SHALL put the release on the title's blocklist with the reason `fake`, by its info-hash when one is known and by its name, with words that name the program. Such an entry SHALL match the same release name from any indexer. It SHALL close the grab as `fake`. It SHALL ask the download client to remove the download with its files, and ask again, as for a failed download, until the client has removed it. It SHALL look for the next best release as after a failed download, once the removal is done. It SHALL write the title's history once. For a release a person chose by hand from a manual search, no search SHALL follow, and the history SHALL say that the next release is chosen by hand too. The import's page, the list of imports and the title's blocklist SHALL say "Fake release".

#### Scenario: A torrent
- **WHEN** the import of a torrent of Marrowfield Lanterns (2011) with a known info-hash ended as a fake release
- **THEN** the release is on the movie's blocklist by its hash and its name, the program named, the grab is closed, the client is asked once to remove it with its files, one search for the next best is queued, and the history says it once

#### Scenario: From another indexer
- **WHEN** a later search of Harbour Lights S02E02 finds the same fake release from another indexer and another acceptable release
- **THEN** the fake is refused as on the blocklist, and the other is grabbed

#### Scenario: The client does not answer
- **WHEN** the client does not answer when its removal is first asked for
- **THEN** the release is blocked and the grab closed once, no search is queued yet, and once the removal's wait is over and the client removes it, one search is queued

#### Scenario: Chosen by hand
- **WHEN** the fake release was chosen by hand from a manual search
- **THEN** it is blocked and removed the same, no search follows, and the history says that the next release is chosen by hand too

#### Scenario: Pages
- **WHEN** an administrator opens the import
- **THEN** its badge reads "Fake release", with the import's words
