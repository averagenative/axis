# Grab it anyway fills a missing episode

## Why

On the owner's installation a series had S01E62 missing and S01E63 with a file brought over from Sonarr. The only release the indexers had was the double episode `S01E62-63`. The page "Releases found for S01E62" showed it as rejected and offered **Grab it anyway** twice, and the button was always refused: "S01E63's file in the library is ... so no single click replaces it. Use Manual search ... Nothing was sent". The one-click grab refused any release that would replace a file no release may replace by itself (kept by hand, brought over, or any file while Better releases is "Never"), even when the person only wanted the episode that had no file. The page offered a button that could not work, and the episode stayed missing.

Had the grab gone through, its import would have blocked on the brought-over file ("import it anyway to replace it, or dismiss this import"), and "import anyway" would then have retired that file: the opposite of what the person asked for.

## What changes

- **One click takes a release for the episodes that have no file.** Grab it anyway (and Grab) takes a release that fills at least one episode without a file, even when it also holds episodes whose files no release may replace by itself. It replaces nothing at all, protected or not: the grab records each protected file as staying (`{"keep": <library file id>}` among `series_grab.replaces_files`), and its reason and the series' history say so in one sentence, naming every episode that has a file: "It is taken for S01E62, and nothing is replaced: S01E63 keeps its file, and will then have two files if one file of the release holds both." When the release's episodes have more files than the grab reads (200), one click is refused and points to the manual search.
- **A release that fills nothing new is still refused**, with the sentence it had. Its page offers no button: the row links to the manual search ("Only by a manual search") and says why and what to do there: Grab this one, which shows what it replaces.
- **The import replaces nothing.** For a grab that recorded files as staying, every file of the download has all the files its episodes have taken out of the files it may replace, recorded or not, protected or not, linked since the grab or not, whatever episodes the grab claimed: nothing decides against them, retires them or records them as replaced, whatever "import anyway" says. A file of the download is placed only when it holds an episode without a file (the double episode is linked to both episodes, beside the old file); a file that holds only episodes with files is left in the download, since it would only be a second copy. The file's reason and the import say which episodes now have two files and that the Duplicates page lists them.
- **The pages say what will happen before the click**: beside the button on the release's row, and beside the button in the box "What you can do".

## What does not change

- No search, scheduled or not, takes such a release by itself: the reject codes that leave a release to a person (`axis_tv_reject_is_person_only()`) are unchanged.
- A film has one file, and has no episode without a file: its one-click grab over a protected file is refused as before, and its page offers no button there (it did not before either).
- With Better releases "As each quality profile says" and files no mark protects, a one-click grab and its import replace what they replaced before. Once a release also holds a protected file and an episode without one, its one click replaces nothing, an ordinary file included.
- Grab this one and Grab it by force: their ticks, their confirmations and their imports.
- The database: no migration. `replaces_files` holds the new entries; the readers of the ticks take only entries with `f`, so they never read a kept file as ticked.

## Impact

- Code: `src/acquire/axis-acquire-search.c` (the one-click refusal), `axis-acquire-hand.c` and `axis-acquire.h` (the preview's `n_holes` and `keeps_text`, `axis_acquire_keeps_json()`); `src/modules/tv/axis-tv-search.c` (`hand_preview()`), `axis-tv-state.c` (`axis_tv_keeps_read()`, `axis_tv_keeps_text()`), `axis-tv-import.c` (`keep_beside()`), `axis-tv.c` and `axis-tv-web-view.c` (the releases page); `src/import/axis-import.h` (`AxisImportUnit.beside`), `axis-import-decide.c` and `axis-import-run.c` (the words).
- Specs: tv, import.
- Documents: `docs/07-add-a-series.md`, `openspec/project.md`.
