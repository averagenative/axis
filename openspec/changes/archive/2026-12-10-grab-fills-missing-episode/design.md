## The rule

The one test of whether a release may replace a file by itself stays `axis_library_release_may_replace()`: kept by hand, brought over, or any file while Better releases is "Never" says no. Before this change the one-click grab (`axis_acquire_grab_stored()` without `by_hand` or `force`) refused a release as soon as one file it would replace said no. Now it asks one more question first: does the release fill a part with no file at all? The module answers it in its `hand_preview()` (`AxisAcquireHandPreview.n_holes`). When it does, the files that say no are collected instead of refused, and the grab goes on; when it does not, the refusal and its sentence are what they were. A film's module sets no holes, so a film is refused as before.

A grab that goes on this way replaces nothing at all (the owner's decision after the review): not the protected files, and not the others the release's episodes have either, protected or not, recorded or not, linked before the grab or after it. That is what makes the sentence "nothing is replaced" true in every case, and it closes three holes the review found: an ordinary file in the same pack would otherwise have been replaced under the profile while the page said nothing was; a file beyond those the grab read, or one linked after the grab, would have been replaced under "Never" by the waiver a grab with the profile set aside has; and a file of the download that also named an episode the grab did not claim would have reached a recorded file through "import anyway".

The module reads at most 200 of the files the release's episodes have (`replaced_files()` reads 201 and sets `AxisAcquireHandPreview.replaces_more`). When there are more, and the grab would go on this way (a protected file among those read, or a protected episode by the episodes' own facts), the one-click grab is refused: "What it holds has more than 200 files in the library, more than one click looks at, so no single click takes it. Use Manual search: Grab this one shows what it replaces. Nothing was sent". A grab over more files with nothing protected is unchanged.

"Fills" means an episode the release holds that has no present video file. Whether it is monitored or wanted does not matter: the person clicked for it.

## Where the record lives

The grab records each file that stays as `{"keep": <library file id>}` in `series_grab.replaces_files`, the column that already records what a person decided about the files a grab would replace. Three other places were weighed:

- A new column (`keeps_files`) is the plainest form, but needs a migration, and other unmerged branches hold numbers too. The entries are read in two places only.
- No record at all, the import keeping every protected file of a grab with the profile set aside: simpler, but the page promises "S01E63 keeps its file", and a file whose protection a person lifted between the grab and the import would then be replaced, against what the page said. With the record, the grab is known at import for one that replaces nothing, whatever happens to the marks meanwhile.
- `import_file.replaces` (migration 0094) records what an import's decision replaces. It is the import's, written when it decides; the grab comes first. It still plays its part: a kept file is never in a unit's existing files, so it is never recorded as replaced, and a run taken up again retires nothing it did not record.

The readers of the ticks (`resolve()` of both modules) take `x->>'f'` and join it to the title's files; an entry without `f` joins nothing. So a kept file can never be read as ticked, by this daemon or an older one, which would then block the import as before instead of replacing anything.

## The import

The import reads the record as one fact (`ImportData.replaces_nothing`: the grab has a `{"keep"}` entry); which files it names no longer matters there. `keep_beside()` in `axis-tv-import.c` runs in `match()` for every file of the download, whatever episodes the grab claimed, when the grab recorded keeps and is not a grab by force or an assignment (only a person's one-click grab writes keeps). It empties `unit->existing`: every file the unit's episodes have now stays. Everything downstream works on `existing` and so never sees them:

- the decision (`plan_units()` in `axis-import-decide.c`): no "kept_by_hand" objection, no "not better than the file on disk", no Better releases "never", since the worst file it is judged against is one of the others, or none;
- `plan->upgrade`, the retirement (`retire_list()`), the record of what is replaced (`record_replaces()`), and a run taken up again (`retirable()`, `resumed_retires()`);
- "import anyway", which overrides objections about `existing`, so it can no longer reach any file of such a grab.

The file is then placed only when it holds an episode with no file now (the series' present video files, read by the import's `resolve()`). One that holds only episodes with files is left in the download with its reason ("it holds S01E01, and that episode has a file already: this download was grabbed with one click for the episodes that had no file, and it replaces nothing, so a file that holds only episodes that have files is not placed"). That is the pack's case: a season pack whose files are one an episode would otherwise put a second copy beside every file, and the owner's rule is one copy of a title. A double episode cannot be split, so its file is placed and linked to both episodes, beside the old file of one of them.

A file linked after the grab, or one that became protected after it, stays like the others. An assignment by hand is the person naming files, with its own ticks, and is unchanged.

`AxisImportUnit.beside` carries the episodes, in words, whose files stay. The core says it on the file's reason ("S01E63 keeps its file too, which this file does not replace: it has two files then.") and, once at the end of the run, in the import's text, which is also the series' history: "S01E63 keeps its file beside the new one, as the grab said when it took this release for the episodes that had none: its file was not replaced, so it has two files now. The Duplicates page lists both, to remove one by hand if you want." The note speaks only of the episodes it names. A pack of many doubles names ten episodes and counts the rest.

## The page and the grab read alike

`axis_tv_keeps_read()` in `axis-tv-state.c` takes the episodes a release holds and the setting, and counts the holes, the episodes whose files may not be replaced by one click (`axis_library_release_may_replace()` on the episode's own facts, `n_files`, `kept_by`, `kept_brought`), and every episode that has a file. The first two decide (a hole and a protected file: taken, replacing nothing; a protected file and no hole: refused); the sentence names every episode that has a file, since each keeps it. `hand_preview()` uses it for the grab's `n_holes` and its sentence, and the releases page (`releases_keeps()`) for every candidate it lists, from the episodes it already has and the episode ids the candidate stored (`series_candidate.episode_ids`, read by `releases_read()`). The grab's refusal itself is still per file (`preview->replaces`); a file is protected by the same marks as its episode, so the two agree.

What the page does with a release the profile rejected, or one it accepted:

| The release holds | Button | Beside it |
| --- | --- | --- |
| No file that only a person replaces | Grab it anyway (Grab) | nothing new |
| Such files, and an episode without a file | Grab it anyway (Grab) | "With Grab it anyway, it is taken for S01E62, and nothing is replaced: S01E63 keeps its file, and will then have two files if one file of the release holds both." |
| Such files, and no episode without a file | none: "Only by a manual search", a link | "No single click takes it: S01E63 has a file that only Grab this one replaces, and it holds no episode without a file. To replace it, use Manual search, then Grab this one, which shows what it replaces." |

The box "What you can do" counts only releases one click can take. One such release gets its button and sentence; one that no click takes gets the line with the link; several that no click takes get one line for all.

Grab this one asks for a tick only for a file kept by hand or brought over, and for a file the release is not better than; under "Never" an ordinary file is replaced without one. So the words say only that it shows what it replaces.

The sentence cannot know how the release's files are cut, so it says "if one file of the release holds both". For a pack it says that each episode with a file will then have two files where one file of the release holds it with an episode that has none, and that a file holding only such episodes is left in the download. Lists name six episodes and count the rest.

## The Duplicates page for the pair

S01E63 then has two present video files: the old one and the new double file. The page lists S01E63 with both. The new file "also holds S01E62" and, while it is the only file of S01E62, is held: "it is the only file of S01E62 that is on a disk Axis can read now", never offered, and a forged removal is refused ("cannot be removed here: it is the only file of S01E62"). This is the protection the page already had (`dup_list()`'s `held`, `dup_guard()`); the test of this change checks it for this pair. The old file is offered as any duplicate; one brought over or kept by hand has no tick set beforehand. Removing it also needs the new file to be one S01E63 can be left with (read by the analysis as it is now), which it is once the analysis has read it. The page does not recommend the new file because a grab left the pair (the owner's decision): what it recommends is its own rule.

## Tests

| What | Test |
| --- | --- |
| The owner's case end to end: no search takes it (a scheduled one included); the click grabs and records the keep; the import links both episodes, keeps the old file (the very file, linked, not in the recycle folder), says so on the file, in the import and in the history; the Duplicates page holds the new file | `/tv/anyway/fills-missing-episode` |
| A release that fills nothing new is refused with its sentence and sends nothing | `/tv/anyway/fills-nothing-new` |
| A pack with missing and protected episodes: the kept-only file left, the double placed beside, nothing retired | `/tv/anyway/pack` |
| Better releases "As each quality profile says", no mark: a release the profile rejects is left by the search, taken with Grab it anyway with nothing recorded, and its import retires the old file as before | `/tv/anyway/profile-unchanged` |
| An accepted release taken with Grab after its file became kept: the old file stays, by its id still S01E04's and kept | `/tv/anyway/accepted-then-kept` |
| More than 200 files: refused with its sentence, nothing sent; with 200, taken and each recorded | `/tv/anyway/more-files-than-read` |
| A file linked after the grab stays, and the pack's file for its episode is left in the download | `/tv/anyway/file-arrives-after-grab` |
| Under the profile, an ordinary file in the pack: named in the words, and not replaced | `/tv/anyway/profile-keeps-every-file` |
| A file of the download that also names an episode the grab did not claim, with "import anyway": the recorded file stays | `/tv/anyway/unclaimed-episode` |
| The words, bounded, under either setting, naming every episode with a file | `/tv/unit/keeps-words` |
| The page: the sentence beside both buttons; no button and the link for a release that fills nothing new; a forged post refused; the click recorded; a viewer | `/web/tv/anyway-fills-missing` |
| A film's one click over a kept file is refused with its sentence, and its page has no button | `/web/movies/kept-grab-anyway` |

Seen to fail with the check switched off: `/tv/anyway/fills-missing-episode` with `keep_beside()` off (the import blocks on the brought-over file; and with "import anyway" forced, the old file is retired and the test fails on it), and `/tv/anyway/fills-nothing-new` with the grab's hole test off (the release is sent). After the review: `/tv/anyway/more-files-than-read` with the refusal off (the release is sent), and `/tv/anyway/file-arrives-after-grab`, `/tv/anyway/profile-keeps-every-file` and `/tv/anyway/unclaimed-episode` with the import of the first version of this change (the file that arrived, the ordinary file and the recorded file are retired; the words name only the protected file).

## Known limits

- The grab reads at most 200 of the files the release's episodes have: a release whose episodes have more is not taken by one click when it would leave files in place, and the person uses the manual search. The releases page does not know the count and still offers the button; the click says why it was refused.
- A one-click grab that recorded keeps upgrades nothing, even an ordinary file the profile would have replaced: a person who wants that uses Grab this one.
- The notice after the click is the ordinary "grab asked for"; the sentence is on the page before the click and in the history after it.
- Not seen in a browser; run with the test doubles only.

## Decided by the owner

- A pack's file that holds only episodes that already have files is left in the download, and goes with the download after the import. It is not placed as a second copy.
- The Duplicates page does not recommend the new double file because of the grab.
