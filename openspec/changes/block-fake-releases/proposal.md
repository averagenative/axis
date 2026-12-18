# Block fake releases

## Why

A torrent finished with two files: `Some.Show.S04E10.1080p.WEB.h264-GRP.exe` (1.1 GiB) and `readme/readme.mkv`. Axis imported neither and left the import blocked, "No file in the download holds a wanted episode of this series", waiting for a person. The person then used Block and search again. Fakes carry a program, the "install this codec" lure, and Axis can tell this by itself and do what the person did. A program alone is not proof, though: many genuine releases carry a small harmless one beside the real files, the best known being the dummy `RARBG_DO_NOT_MIRROR.exe` of a few hundred kilobytes that RARBG put in its torrents (still widely seeded, and successor sites carry them). A rule that deleted every download with a program would delete good downloads. The owner put it as "This should just be blocked it has an exe".

## What changes

- **What counts as a program.** A file whose last extension is a program's, a script's or a shortcut's, without regard to case and after any dots and spaces at the end of the name. The list is kept in one place (`src/import/axis-import-name.c`, `axis_import_program_kind()`), and each extension says why it is there: exe, com, scr, pif, cpl; msi, msp, msix, msixbundle, appx, appxbundle; bat, cmd, vbs, vbe, js, jse, wsf, wsh, hta, ps1, psm1; lnk, scf, reg; jar; apk, dmg, pkg, appimage. A double extension (`.mkv.exe`) counts, because the last extension is what runs. A file in a folder of the download counts. Nothing that a real release of any module carries is on the list: not .txt, .nfo, the subtitles, .sfv, .jpg, .url, the book formats (.epub, .kepub, .mobi, .azw, .azw3, .pdf, .cbz, .cbr) or the disc images (.iso, .img, .bin).
- **When a program makes a download a fake.** A download is a fake release only when it holds a program, a script or a shortcut AND at least one of these holds:
  1. No file in the download would be imported for the title it was grabbed for. This is known after the decision: the import is blocked as `nothing_wanted`, `no_video`, `no_book`, `format_not_taken` or `archive`, and nothing was assigned or chosen by hand. It applies only to a download that a grab of Axis's sent. (The case that was seen: a 1.1 GiB `Some.Show.S04E10.1080p.WEB.h264-GRP.exe` beside a five-minute `readme/readme.mkv`, which the import refuses.)
  2. The program is large: more than 16 MiB (`AXIS_IMPORT_PROGRAM_LARGE`, one named constant, in `axis-import-name.h`). No marker or dummy file is that big, and the fakes carry a full-size payload.
  3. The program's name carries the release's name, or the title's name as the import reads it (`Some.Show.S04E10....exe`, `Some Movie 2020.exe`). The name, without its extension and without a video's, subtitle's, archive's or book's extension before it, is read as a release name and compared as the import compares names: `axis_release_parse()` and `axis_release_title_key()` against the grabbed release's title and the title's own, the year within one when both are known. A name that merely ends in a web address (`www.example.com`) reads as the title "www example", so it carries nothing by itself; `.com` stays on the list.
- **When it does not.** A small program whose name has nothing of the release, beside files that would be imported, is left alone: the media is imported as usual, the program is never imported, and the import's page says so on the program's row ("RARBG_DO_NOT_MIRROR.exe: a program, not imported"). The download is then handled as any finished download: it is not blocked, and its files are not deleted because of the program.
- **At the import, for every module that imports downloads (Movies, TV, Books).** Rules 2 and 3 are checked right after the download's files are listed, and rule 1 right after the decision, before anything is recorded as decided. When the download is a fake, nothing of it is imported. Every file is recorded with why, and the reason names the rule that held. The import ends dismissed with the reason `fake_release` ("Fake release"), in one statement that requires the import to be running and nothing of it to be placed. Nobody is asked.
- **The follow-up, as Block and search again does, by Axis.** The module's follow-up finds the open grab whose download's latest import ended so, and gives it up through the failure path that a failed download takes:
  - The release goes on the title's blocklist with the reason `fake`, by its info-hash when one is known and by its name. The words name the program: "Fake release: the download held a program: NAME. Axis imported nothing from it."
  - A `fake` entry matches the same name from any indexer, as a person's entry does, because a fake is posted under one name to many.
  - The grab is closed `fake`.
  - The download is removed from its client with its files. A removal that the client does not do is asked again, as after a failed download.
  - The next best release is looked for, as after a failed download. That search follows the removal.
  - The title's history says "Blocklisted", with the program and what was asked of the client.
- **A release chosen by hand.** The same, except that no search follows. The history says that the next release is chosen by hand too, as after a failed download chosen by hand, and the grab counts among the grabs by hand that failed. Its text under Needs attention names it as a fake release ("was a fake release: its download held a program"), not as an ordinary failure; mixed with failures, the text says how many were fakes.
- **Nothing to give up on.** A folder a person chose, a download that no grab of Axis's sent, or a download that an earlier run already placed files of, and a rule 2 or 3 program in it: the import is blocked for a person, saying which program it holds and which rule held. Rule 1 is not applied there: the decision's own block says why nothing is imported.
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
