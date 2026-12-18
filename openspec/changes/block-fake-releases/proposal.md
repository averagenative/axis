# Block fake releases

## Why

A torrent finished with two files: `Some.Show.S04E10.1080p.WEB.h264-GRP.exe` (1.1 GiB) and `readme/readme.mkv`. Axis imported neither and left the import blocked, "No file in the download holds a wanted episode of this series", waiting for a person. The person then used Block and search again. No release of a movie, an episode or a book holds a program. A download that holds one is a fake, the "install this codec" lure. Axis can tell this by itself and do what the person did. The owner put it as "This should just be blocked it has an exe".

## What changes

- **What counts as a program.** A file whose last extension is a program's, a script's or a shortcut's, without regard to case and after any dots and spaces at the end of the name. The list is kept in one place (`src/import/axis-import-name.c`, `axis_import_program_kind()`), and each extension says why it is there: exe, com, scr, pif, cpl; msi, msp, msix, msixbundle, appx, appxbundle; bat, cmd, vbs, vbe, js, jse, wsf, wsh, hta, ps1, psm1; lnk, scf, reg; jar; apk, dmg, pkg, appimage. A double extension (`.mkv.exe`) counts, because the last extension is what runs. A file in a folder of the download counts. Nothing that a real release of any module carries is on the list: not .txt, .nfo, the subtitles, .sfv, .jpg, .url, the book formats (.epub, .kepub, .mobi, .azw, .azw3, .pdf, .cbz, .cbr) or the disc images (.iso, .img, .bin).
- **At the import, for every module that imports downloads (Movies, TV, Books).** Right after the download's files are listed, and before anything is probed or decided, a download that holds a program is taken for a fake. Nothing of it is imported. Every file is recorded with why. The import ends dismissed with the reason `fake_release` ("Fake release"), in one statement that requires the import to be running and nothing of it to be placed. Nobody is asked.
- **The follow-up, as Block and search again does, by Axis.** The module's follow-up finds the open grab whose download's latest import ended so, and gives it up through the failure path that a failed download takes:
  - The release goes on the title's blocklist with the reason `fake`, by its info-hash when one is known and by its name. The words name the program: "Fake release: the download held a program: NAME. Axis imported nothing from it."
  - A `fake` entry matches the same name from any indexer, as a person's entry does, because a fake is posted under one name to many.
  - The grab is closed `fake`.
  - The download is removed from its client with its files. A removal that the client does not do is asked again, as after a failed download.
  - The next best release is looked for, as after a failed download. That search follows the removal.
  - The title's history says "Blocklisted", with the program and what was asked of the client.
- **A release chosen by hand.** The same, except that no search follows. The history says that the next release is chosen by hand too, as after a failed download chosen by hand, and the grab counts among the grabs by hand that failed.
- **Nothing to give up on.** A folder a person chose, a download that no grab of Axis's sent, or a download that an earlier run already placed files of: the import is blocked for a person, saying which program it holds.
- **Pages.** The import's page and the list of imports show a "Fake release" badge and the import's words. The download's line under "Finished lately" on the Downloads page says the same, for every reader. The blocklist of a movie and a series shows the origin "Fake release". The book's blocklist shows the words. The grab's end on a blocked release's page reads "Its download held a program, so Axis took it for a fake release and imported nothing from it." A request whose last grab was a fake reads "A download failed. Axis is looking again."
- **Notices.** No new notice, and nothing in Needs attention, except the grabs by hand that failed (above). The events `import.dismissed` (reason `fake_release`) and `grab.failed` (reason `fake`) reach plugins and the notice destinations that chose them.

## What does not change

- **Archives.** Axis does not unpack archives. SABnzbd unpacks a Usenet download before it is complete, so the unpacked files are what the import lists and checks. A program inside an archive that nobody unpacked is not seen. Such a download is blocked for a person as before, because Axis does not unpack archives.
- **Folders the import leaves out.** Folders such as Sample, Proof and Screens, and hidden names, are not looked into, as before. A program there is never imported. It goes with the download unless a person keeps the download.
- **Before the import.** The download follower does not learn a torrent's file list. Deluge's list call asks for no `files`, and qBittorrent's file list is one more call for each torrent. Checking earlier would mean a new parser and a fuzz target for each client. It is not built. Usenet has no file list before the download.

## Impact

- Capabilities: `import` (the check, the end state, the follow-up, the pages) and `downloaders` (the download's line on the Downloads page).
- Code:
  - `src/import/axis-import-name.c` and `.h`: the list.
  - `src/import/axis-import-run.c`: the check and the end.
  - `src/acquire/axis-acquire-follow.c` and `axis-acquire.c` and `.h`: the follow-up, the removal asked again, the match from any indexer, the words.
  - The blocklists of the movies, TV and books pages.
  - `src/web/axis-web-imports-pages.c`, `axis-web-downloads-pages.c` and `axis-web-block.c`.
  - `src/requests/axis-requests-read.c`.
- Database: the migration `fake_releases` widens the check constraints of the three blocklists' reason and the three grabs' close reason, and makes the three partial indexes of the grabs by hand that failed again.
- Tests: `tests/test-import-name.c`, `test-import.c`, `test-tv.c`, `test-books.c`, `test-web-imports.c`.
- Documentation: the guide pages on blocked imports, failed downloads and the blocklist, and `openspec/project.md`, Known limits.
