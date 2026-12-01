## The rule

The one test of whether a release may replace a file by itself stays `axis_library_release_may_replace()`: kept by hand, brought over, or any file while Better releases is "Never" says no. Before this change the one-click grab (`axis_acquire_grab_stored()` without `by_hand` or `force`) refused a release as soon as one file it would replace said no. Now it asks one more question first: does the release fill a part with no file at all? The module answers it in its `hand_preview()` (`AxisAcquireHandPreview.n_holes`). When it does, the files that say no are collected instead of refused, and the grab goes on; when it does not, the refusal and its sentence are what they were. A film's module sets no holes, so a film is refused as before.

"Fills" means an episode the release holds that has no present video file. Whether it is monitored or wanted does not matter: the person clicked for it.

## Where the record lives

The grab records each file that stays as `{"keep": <library file id>}` in `series_grab.replaces_files`, the column that already records what a person decided about the files a grab would replace. Three other places were weighed:

- A new column (`keeps_files`) is the plainest form, but needs a migration, and other unmerged branches hold numbers too. The entries are read in two places only.
- No record at all, the import keeping every protected file of a grab with the profile set aside: simpler, but the page promises "S01E63 keeps its file", and a file whose protection a person lifted between the grab and the import would then be replaced, against what the page said. With the record, the file named stays whatever happens to its mark meanwhile.
- `import_file.replaces` (migration 0094) records what an import's decision replaces. It is the import's, written when it decides; the grab comes first. It still plays its part: a kept file is never in a unit's existing files, so it is never recorded as replaced, and a run taken up again retires nothing it did not record.

The readers of the ticks (`resolve()` of both modules) take `x->>'f'` and join it to the title's files; an entry without `f` joins nothing. So a kept file can never be read as ticked, by this daemon or an older one, which would then block the import as before instead of replacing anything.

## The import

`keep_beside()` in `axis-tv-import.c` runs in `match()` for a file whose every episode the grab claimed (`grabbed_ids()`), when the grab recorded keeps and is not a grab by force or an assignment (only a person's one-click grab writes keeps). It takes the recorded files out of `unit->existing`. Everything downstream works on `existing` and so never sees them:

- the decision (`plan_units()` in `axis-import-decide.c`): no "kept_by_hand" objection, no "not better than the file on disk", no Better releases "never", since the worst file it is judged against is one of the others, or none;
- `plan->upgrade`, the retirement (`retire_list()`), the record of what is replaced (`record_replaces()`), and a run taken up again (`retirable()`, `resumed_retires()`);
- "import anyway", which overrides objections about `existing`, so it can no longer reach a kept file.

The file is then placed only when it holds an episode with no file now (the series' present video files, read by the import's `resolve()`). One that holds only episodes with files is left in the download with its reason. That is the pack's case: a season pack whose files are one an episode would otherwise put a second copy beside every kept file, and the owner's rule is one copy of a title. A double episode cannot be split, so its file is placed and linked to both episodes, beside the old file of one of them.

A file that became protected after the grab, and so was not recorded, is not kept by this rule: the import blocks for it as before ("import it anyway to replace it, or dismiss this import"). That is the existing path, unchanged.

`AxisImportUnit.beside` carries the episodes, in words, whose files stay. The core says it on the file's reason ("S01E63 keeps its file too, which this file does not replace: it has two files then.") and, once at the end of the run, in the import's text, which is also the series' history: "S01E63 keeps its file beside the new one, as the grab said when it took this release for the episodes that had none: nothing was replaced, so it has two files now. The Duplicates page lists both, to remove one by hand if you want." A pack of many doubles names ten episodes and counts the rest.

## The page and the grab read alike

`axis_tv_keeps_read()` in `axis-tv-state.c` takes the episodes a release holds and the setting, and counts the holes and the episodes whose files may not be replaced by one click (`axis_library_release_may_replace()` on the episode's own facts, `n_files`, `kept_by`, `kept_brought`). `hand_preview()` uses it for the grab's `n_holes` and its sentence, and the releases page (`releases_keeps()`) for every candidate it lists, from the episodes it already has and the episode ids the candidate stored (`series_candidate.episode_ids`, read by `releases_read()`). The grab's refusal itself is still per file (`preview->replaces`); a file is protected by the same marks as its episode, so the two agree.

What the page does with a release the profile rejected, or one it accepted:

| The release holds | Button | Beside it |
| --- | --- | --- |
| No file that only a person replaces | Grab it anyway (Grab) | nothing new |
| Such files, and an episode without a file | Grab it anyway (Grab) | "With Grab it anyway, it is taken for S01E62, and nothing is replaced: S01E63 keeps its file, and will then have two files if one file of the release holds both." |
| Such files, and no episode without a file | none: "Only by a manual search", a link | "No single click takes it: S01E63 has a file that only Grab this one replaces, and it holds no episode without a file. To replace it, use Manual search, then Grab this one with the tick that names the file." |

The box "What you can do" counts only releases one click can take. One such release gets its button and sentence; one that no click takes gets the line with the link; several that no click takes get one line for all.

The sentence cannot know how the release's files are cut, so it says "if one file of the release holds both". For a pack it says that each kept episode will then have two files where one file of the release holds it with an episode that has none, and that a file holding only such episodes is left in the download. Lists name six episodes and count the rest.

## The Duplicates page for the pair

S01E63 then has two present video files: the old one (brought over, or kept by hand) and the new double file. The page lists S01E63 with both. The new file "also holds S01E62" and, while it is the only file of S01E62, is held: "it is the only file of S01E62 that is on a disk Axis can read now", never offered, and a forged removal is refused ("cannot be removed here: it is the only file of S01E62"). This is the protection the page already had (`dup_list()`'s `held`, `dup_guard()`); the test of this change checks it for this pair. The old file is offered, with no tick set beforehand because it is brought over or kept by hand; removing it also needs the new file to be one S01E63 can be left with (read by the analysis as it is now), which it is once the analysis has read it.

## Tests

| What | Test |
| --- | --- |
| The owner's case end to end: no search takes it (a scheduled one included); the click grabs and records the keep; the import links both episodes, keeps the old file (the very file, linked, not in the recycle folder), says so on the file, in the import and in the history; the Duplicates page holds the new file | `/tv/anyway/fills-missing-episode` |
| A release that fills nothing new is refused with its sentence and sends nothing | `/tv/anyway/fills-nothing-new` |
| A pack with missing and protected episodes: the kept-only file left, the double placed beside, nothing retired | `/tv/anyway/pack` |
| Better releases "As each quality profile says", no mark: unchanged, the old file retired | `/tv/anyway/profile-unchanged` |
| An accepted release taken with Grab after its file became kept | `/tv/anyway/accepted-then-kept` |
| The words, bounded, under either setting | `/tv/unit/keeps-words` |
| The page: the sentence beside both buttons; no button and the link for a release that fills nothing new; a forged post refused; the click recorded; a viewer | `/web/tv/anyway-fills-missing` |
| A film's one click over a kept file is refused with its sentence, and its page has no button | `/web/movies/kept-grab-anyway` |

Seen to fail with the check switched off: `/tv/anyway/fills-missing-episode` with `keep_beside()` off (the import blocks on the brought-over file; and with "import anyway" forced, the old file is retired and the test fails on it), and `/tv/anyway/fills-nothing-new` with the grab's hole test off (the release is sent).

## Known limits

- The files a grab would replace are read 200 at a time (`replaced_files()`): a protected file beyond them is not recorded, and the import blocks for it.
- A file that became protected after the grab is not kept by this rule: its import blocks for it, and "import anyway" replaces it, as before.
- The notice after the click is the ordinary "grab asked for"; the sentence is on the page before the click and in the history after it.
- Not seen in a browser; run with the test doubles only.

## Open questions for the owner

- A pack's file that holds only episodes that keep their files is left in the download, and goes with the download after the import. Should it be placed as a second copy instead, for the person to choose on the Duplicates page?
- Should the Duplicates page recommend keeping the new double file when it is the better one, and say why the old one stays offered with no tick?
