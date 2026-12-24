# Design

## Where an estimate comes from today

A run's list is made by the estimator's own loader and decision (`axis_estimate_eligibility()`), with the model the estimator holds (`axis_estimator_get_model()`). The model is a table of priors (bits per pixel for each output codec, encoder family, quality level and picture size, `axis-estimate-model.c`), corrected cell by cell from samples (`estimate_sample`): the measurement job's excerpts, and every verified conversion, which records the measured bitrate of its output picture (`record_sample()` in `axis-conversion-verify.c`, origin "converted"). A cell is blended with its samples below 20 and replaced by them at 20.

So the model already learns from conversions, but only the picture's bitrate, and only by output cell: an H.264 source and an MPEG-2 source of the same size land in the same cell. What a run needs is the whole file (picture, audio, subtitles, container) for the kind of file it is converting.

## The correction

### What a result is

A result is a file of a run, done (a trial or a replacement: the converted file is the same), with its real size after (`conversion_run_entry.result_size`, or `trial_size` for a trial whose run was switched to replacing: see below), its kind, and its uncalibrated estimate. Each file counts once, across every run of the same profile version, by its latest outcome (`AXIS_CONVERSION_RUN_LATEST_SQL_FOR()`): a file that failed in one run and was converted in a later one is one converted file; a file converted in one run and failed in a later one is one that saved nothing. A file is the library file; an entry whose file is gone (`file_id` NULL) is the file at its root and path, so two entries for it are one file. The share of files that saved nothing (below) reads the same files, so the results and the share count the same thing. Single conversions asked for from a file's page are not results: they carry no kind, and recording one there would touch the request, which a separate review guards. Results from other versions of the profile are not used: another version is another encode.

### The kind

`axis_estimate_video_kind()`: `<model version>/<encoder family>/<codec>/<size>/<bitrate>`, for example `1/software/h264/1080p/high`.

- **Encoder family**: the family the estimate assumes (the target's, from the setting `estimate.encoder` when the profile allows it): software, nvenc or vaapi. The priors differ by family (NVENC is 1.25 to 1.3 times software, VA-API 1.35 to 1.4), and a result is measured against the priors of the family the estimate assumed. Without the family in the kind, results measured with one setting would correct, on top of the other family's priors, the estimates made after the administrator changed the setting: about 30% off. With it, a changed setting starts from the model, and changing it back finds its results again.
- **Codec**: the main picture's codec as the probe gives it. The source codec decides much of what a conversion saves.
- **Size**: the nearest of the model's four picture sizes (sd, 720p, 1080p, 2160p), on the log scale the model interpolates on.
- **Bitrate**: the picture's bits per pixel counted in H.264 bits (the model's codec efficiency), against what is typical for its size (the model's reference): below 0.7 times, below 1.4 times, or more ("low", "typical", "high"). This is the ratio the model's complexity factor is made of, before it is damped. A factor of two in bitrate spans the middle class. It keeps a run that converts the largest savings first (high-bitrate files, often remuxes) from correcting the rest (web downloads) with ratios measured on the first.
- **Model version** (`AXIS_ESTIMATE_MODEL_VERSION`): results measured against other priors are another kind.

Three classes of bitrate rather than finer ones: each kind needs its own five results, and a finer class would leave most kinds of a library uncorrected for most of a run.

### The reference: the priors, not the calibrated estimate

A result's ratio could be measured against the estimate the list made (`mid`). But the model is calibrated from every verified conversion. A ratio measured against an estimate made before the calibration caught up would correct the same error again once it had: a run listed after the first one would be corrected twice. So each entry also keeps the model's uncalibrated middle (`prior_mid`: the same decision with a model that has no sample, `axis_estimate_model_new()`), and the ratio is the results' real sizes over their uncalibrated middles. Priors do not move; a change to them is a new model version, which is part of the kind.

A corrected estimate is the file's uncalibrated middle times that ratio. It replaces the model's estimate for that file: it is not applied on top of it. The model's figure is kept beside it (`model_mid`) and shown on the file's row.

### The ratio and the floor

- **Ratio of sums**: the sum of the results' real sizes over the sum of their uncalibrated middles. A large file weighs as much as its bytes; one odd small file does not swing it.
- **Of the size after, not of the saving**: the model's error is a factor on the output's bitrate, so the size after is what scales. A ratio of savings would also scale the part of the file that is not converted, and blows up when an estimated saving is small. Within one kind the two give nearly the same figures; the page shows savings.
- **Floor**: five results of the kind (`AXIS_CONVERSION_RUN_CORRECTION_FLOOR`). Below it, the estimate is the model's, whole: a hard floor, not a blend, so that "corrected from N results" and "from the model" each mean one thing. With five files the ratio is known to about 10 to 15% when files of a kind vary by 25 to 30%, which is already far closer than the priors' spread (a factor of 1.6 either way).
- **Eligibility follows the corrected figure**: a file whose corrected size after saves less than the profile's minimum (its percentage and its bytes, `axis_estimate_saving_enough()`, the test the eligibility applies to the model's figure) is left out of the list as "would not shrink enough", as it would be on the model's figure. Otherwise it would take a place under a cap on files and end as a check 9 skip. The other way (a file the model would not convert, which results say would shrink) is not listed: the model's decision is made first, and the correction only refines the files it lists.
- **Bounds**: a corrected size is never below 0 nor above the size now (a conversion that is not smaller is discarded). The low and high figures are scaled by the same ratio and kept in order (`axis_conversion_run_correct_range()`).

`axis_conversion_run_correct()` is pure and works on one file or on sums (the projection corrects each kind's sums on a volume).

### When it is applied

- **When the list is made**: each file's estimate is corrected from the results then, read in the list's own REPEATABLE READ transaction, so the list still describes one moment. The entry's `low`, `mid` and `high` are the corrected figures, so everything that reads them (the order, the units' totals, a cap by saving, "estimated" beside a done file's real size) uses them. `corrected_from` says from how many results.
- **On the run's page**: the projection's "still to come" is corrected again from the results there are when the page is shown, including the run's own. A long run's projection improves as it goes; its list's figures, places and caps do not move.

Not done: correcting a list again while it runs. The places are the run's promise of what comes next, a cap is decided on the figures it was set on, and a person reviewed the list as it was.

### Trials, and the switch to replacing

Switching a run of trials to replacing asks for each trial's file again as a replacement, and clears the entry's own result (`result_size`, `outcome`, `conversion_id`), which several readers rely on being NULL for a file that is not done. The trial's size and time are kept in `trial_size` and `trial_settled_at`, which nothing clears. The results and the share read `coalesce(result_size, trial_size)`, so a trial's result stays a result, for corrections and for the share, while its replacement is waiting (which can be long, when its disk is frozen). The same is done when a trial finishes after the run has moved on to replacing.

### Entries listed before 0093

They have no kind and no uncalibrated figure. They keep their estimate, from the model; none is a result, so the first corrections come from runs listed after this change. Their uncalibrated figure cannot be worked out afterwards: a replaced file's probe describes the new file.

### Files that save nothing

A file whose conversion failed, or was rejected by a check of the converted file, or was not smaller by the profile's minimum saving (check 9), saves nothing. Rather than mixing them into each kind's ratio (which would mix "how large is a converted file" with "how often does a conversion fail"), the projection takes one share for the run: of the files of the version that ran to their end in runs (done, failed, or check 9), the share that saved nothing, once there are at least five (`axis_conversion_run_nothing_share()`). The estimate of what is still to come is multiplied by one less that share (`axis_conversion_run_expected()`). It is applied to the files not converted yet only: a file that is done as a trial, or waits to be replaced after its trial, has a real saving (its size less the trial's size), which is counted whole and is not discounted by the share; that is what "known" is in the projection. A file skipped for its own matter (refused when asked, the source changed, a gate before placement, cancelled, taken out) did not run to its end and does not count. The share is shown with its numbers. The list's figures per file are "if it converts": they do not take the share off.

## Orders

`conversion_run.ordering`, chosen when the run is planned, `saving` by default; every run there was keeps `saving`, which is the order its list has. The order is applied by `rank_units()` when the units are made, in SQL, with the unit's key as the last tie-break (unique in a run), so the same files always give the same order. The places are stored (`conversion_run_unit.position`, `conversion_run_entry.position`), which is how the step has always worked, so the order holds across a restart with nothing more.

| Order | Key |
| --- | --- |
| `saving` | the unit's estimated saving, largest first |
| `fullest_volume` | the space available to a conversion on the unit's volume, least first (unknown last), then the volume, then the saving |
| `size` | the unit's size now, largest first |

- **A unit's volume** is the one that holds most of its bytes (the lowest volume id on a tie). A series split over two disks is converted whole, as always; it goes with the disk that holds most of it.
- **Free space** is `volume.available_bytes` (`f_bavail`: what a process other than root may use) as the volume's last check stored it, read in the list's transaction: the order describes the disks as they were when the list was made. It is the figure the free-space gate reads (gate 12), not `free_bytes` (`f_bfree`): a file system keeps a reserve (5% on ext4 by default), and a disk with 600 GB free of which none may be used is fuller than one with 300 GB free and 100 GB available. It is not worked out again as the run frees space: a disk relieved first stays first until its files are done. "Least free space" is in bytes, not as a share of the disk, because what runs out is bytes. **Free now** on a run's page is the same figure, and **Used** is the size less `free_bytes`, as on the Storage page; the Savings page still shows `free_bytes`.
- **The largest first** fell out of the data (the unit's size is stored). Others that fall out (the fewest bytes first, by title) were left out: none frees space sooner.

Each order is a fixed SQL text chosen by the enum; nothing a person sends reaches the statement.

### A started run cannot be reordered

A started run's places are what it asks for next, which series it is finishing, and where its caps end; changing them would change what a person reviewed. A run that has not started could be reordered in place, but that is more code for little: the run's page offers to plan the same files, profile and choice about kept files again in another order, which makes another run beside it (the same selection in another order is another run, as with the other choice about kept files). The person cancels the one not wanted.

### A list that grows

Files added to a list later (the files Axis keeps, `convert-kept-files`) make new units after the ones there are, ranked among themselves in the run's order, and the places there are do not move. A standing run (item 20) that adds newly imported files can do the same; for the fullest disk first, its new units would be ranked by the disks' free space when they are added. The projection reads whatever entries the run has, so it covers a list that grows.

## The space on each disk

`axis_conversion_runs_projection()`, five statements whatever the size of the list:

1. Each volume of the run's entries (taken out aside), with its state, size, free space and available space from the `volume` row, the replacements done on it and what they saved (`size - result_size`), and the originals of those still in the recycle folder (`conversion.recycle_state = 'kept'`, their `recycle_size`, the latest `recycle_remove_after`).
2. The results of the run's version by kind.
3. The files of the version that ran to their end, and those of them that saved nothing (the same files as 2).
4. What is still to come, by volume, kind and whether the file's trial result is known: the entries that wait, are in flight, or were converted as trials (they are asked for again as replacements when the run switches), within the caps, while the run is ready, running or paused. Each kind's sums are corrected again from the results now, else the list's figures are used; a file whose trial result is known is counted at its real saving.
5. The first file that waits on each volume (by the list's places), with its high estimate.

**Free when done** is free now (available), plus the originals still in the recycle folder (they are counted in what was saved, but their space is not back yet), plus what is still to come less the share that saves nothing. A disk that is not online or read-only, or whose space its checks have not read, shows "Not known" in every figure of space: an offline disk's last figures are not a guess Axis makes.

### A disk too full to convert on

The free-space gate (G12) refuses a conversion when the disk's available space is less than the output's high estimate plus the larger of **Free space to keep when converting** and its percentage of the disk. When it refuses, the step freezes that disk for the pass and converts other disks' files; the files on it wait, and nothing frees space on it, because freeing space on it is what the conversions are for. This is a safety rule and stays as it is, in every order. A disk fuller than that is therefore not converted first by "the fullest disk first": its files are first in the list, and wait. The pages say so rather than hide it: for each volume the projection works out the gate's need for the next file the run asks for there (its high estimate plus the floor, `axis_conversion_space_floor()`, which the gate uses too) and sets `blocked` when the disk's available space is less. The table's last column says "Too full to convert on: N free, the next file needs M" (and "Enough for the next file" otherwise) while the run can still ask for files; the order's help on the plan page, the table's note and the guide say that such a disk waits and the run converts the others. It is shown on the plan (a run that is ready) as much as on a run that is running, which is the list-time knowledge there is: the list does not carry it, because the free space changes between the plan and the start. Which files are converted does not change. The figure is as the disk's last check found it, so a disk the daemon has not looked at lately may have more or less.

### When the space comes back

A replaced original is moved to the recycle folder at the top of its disk (`.axis-recycle`). With **Keep replaced originals for** (`convert.keep_original`) at 0, the default for conversions, it is deleted as soon as the converted file is in place, checked and recorded, and its space comes back with each file. With a time, it stays that long and the conversions' tidy-up (every 15 minutes, at start-up, and when a disk comes online) deletes it: until then the disk holds both files, so its free space first goes down by the size of the new file. The page says which, shows the originals waiting on each disk with when the last goes, and counts them as removed in **Free when done**. An original the tidy-up finds changed is left there (`recycle_state = 'changed'`) and is counted as saved; that is rare and the conversion's page says it.

Also on the page: a run of trials frees nothing until it is switched to replacing, and each trial's file takes space in the work area for **Keep trial files for**; a file being converted holds its output in the work area until it is in place; and a conversion that would leave less than the free-space floor waits.

## Not smaller

Added 2026-12-24 (`not-smaller-not-failed`, migration `20261224121610_conversion_not_smaller`). A conversion whose output would not have been smaller than the file is an outcome of the file, not a failure. Before this, the encoder ran until the size limit (`RLIMIT_FSIZE`, the source's size) stopped it with `SIGXFSZ`, and the worker reported a failure: a Failed job with Retry, a run entry `failed`, one more in `failed_in_row`. A run of a kind of file that does not shrink (an SD H.264 web download at a low bitrate, for example) paused itself after a few such files (`convert.run_failures`), each after a full encode.

### What the worker reports

- **At the limit**: an encode stopped by `SIGXFSZ` with output written is reported as not smaller, with what was read of the source (the shared offset of the descriptor the encoder reads, at most the file's size) and what was written (the size of the output).
- **The result**: `{"output": name, "not_smaller": {"read": n, "written": n}}`, written only for such an encode, so an ordinary result reads as before. The daemon checks it as it checks every result: the written size more than 0 and at most the file's size, and what was read at most what was written; anything else is refused as malformed.
- **With nothing written**, a stop for the size is a failure, as before.

### What the daemon records

The conversion is rejected by check 9 (the saving), with plain words: "Not converted: the result would not have been smaller than the file.", then where its encode was stopped. The figures are kept (`conversion.not_smaller_read`, `not_smaller_written`), the output is removed, the original is not touched, and the file is remembered for the revision (`conversion_memory`, reason `not_smaller`). The job succeeds: there is no Retry, no Failed job and so no notice (a rejection by check 9 is not a bad trial). A later request of the file with the same revision is refused by gate 13 saying why; a new revision may try it again. A single conversion and the built-in worker follow the same path: the built-in worker is the same program, and a single conversion is the same request without a run.

Versions: a worker of an earlier release with this daemon reports the failure it reported before, and nothing changes. This worker with a daemon of an earlier release gets 400 for the new result; it then reports the failure the earlier workers reported, once, so the conversion fails as it did then, rather than waiting for its lease to end. Update the daemon first, then the workers.

### In a run

An entry whose conversion was stopped so is skipped with the reason code `not_smaller` and the conversion's words, its result the file's own size. It counts in neither `failed_in_row` nor `refused_in_row`: the pause after failures in a row (`convert.run_failures`, three by default) stays for real failures. The run's page counts the files skipped as it went by reason, with their size and what the reason means, each reason a link to a page of its files with why each was skipped. A later list with the revision leaves the file out as remembered ("Would not have been smaller with this version").

### Files alike

After files are stopped so, the waiting files most like them are skipped (`alike_not_smaller`), so that a run does not spend an encode on each of hundreds of files that end the same way. The rule:

- **At least two results** (`AXIS_CONVERSION_RUN_ALIKE_FLOOR`): two different files stopped as not smaller with the run's revision, in this run or an earlier one. One result is not enough: one file can be an odd one (a short clip, a file with a long static scene). Two in one season are rarely chance.
- **The same unit and season**: the same series and season, or the same TV folder and season. Files of one season are mostly from one source and release, so one season says much about the next episode and little about another season, which is often from another source. A movie is a unit of its own and is never skipped so; neither is a file of a library folder that is not a series.
- **The same kind** (`axis_estimate_video_kind()`): model version, encoder family, codec, picture size and bitrate class.
- **A bitrate not clearly higher**: each of the results has a bitrate (its size over its running time) of at least the waiting file's divided by 1.05 (`AXIS_CONVERSION_RUN_ALIKE_MARGIN`). A file of a higher bitrate has more to give and is still converted; 5% is about the spread of episodes of one release.
- **Not a file with a result of its own**: a file with a trial's result is not skipped.

Each file skipped so says the evidence: how many files of its season or folder, that they had the same kind of picture at about its bitrate or a higher one, and the last of them. It is not remembered: a person can convert it from its page, as any file. A later run of the same revision skips it the same way while the evidence stands; a new revision tries it. It is read once at each step of a running run, from a partial index of the not-smaller entries (`conversion_run_entry_not_smaller`), so a run without such files reads nothing more.

### They correct the estimates

A file stopped as not smaller is a result of its kind at its own size: its ratio to its uncalibrated estimate is at least 1. It is counted in the results (`AXIS_CONVERSION_RUN_RESULTS_SQL_FOR()`) and in the files that saved nothing, by its latest outcome, as a file done is. So at five results of a kind, a later list (a new run, or a standing run's next look) leaves out the rest of that kind as "would not shrink enough", and the projection of a running run is corrected from them. The model is not retuned in this change: these results now correct its figures, kind by kind, as the other results do. A check 9 skip (smaller, but not by the minimum) still has no size after and is not a result; `conversion_estimate_seen` ("Real savings beside the estimates") still counts finished conversions only.

### The skipped files, and why

The run's page counts the files skipped as it went by reason (one statement with the reasons files were left out of the list, so the page costs no more), each reason a link to a page of its files. Each file there has its name, its size and its words; a link to its conversion (its checks, and for a file that would not have been smaller what was read); for a file skipped as alike, links to the conversions it was skipped on, kept with it when it was skipped (`conversion_run_entry.alike_of`, the newest first, at most 20); and, for a file that is not remembered, a **Convert it anyway** button to the single conversion's own page with the run's version and outcome, which says what happens before anything is asked. A remembered file (not smaller, or not worth it) has no button: gate 13 refuses it with this version. No notice sums up a run's night, so there is none to link from.

### A failed encode ends its conversion at once

A worker's report that an encode failed for good ended its job, but not its conversion: the conversion stayed "encoding" until the tidy job (every 15 minutes, `AXIS_CONVERSION_TIDY_INTERVAL_S`) found its job failed, and the run's step (every minute) settled the file and asked for the next only after that. A run with free workers so waited up to about 16 minutes after each failure. The step's minute is by design; the tidy's wait was not. The report now ends the conversion in the same transaction as its job (`AxisWorkerConvertHooks.ended`, `axis_conversions_encode_ended()`), with the tidy's words, so the run asks for its next file within a minute. Nothing else held it: the report releases the job's lease, a failure for good has no retry delay, and no check runs after it. A result that would not have been smaller never waited: it comes through the `encoded` hook, which rejects the conversion in the same transaction, so the next step settles it. An encode whose worker went away (a lease that ran out) is still found by the tidy job.

### Left out

- Stopping an encode before its output reaches the file's size (from how far the encoder has read against what it has written, or from its progress). It was built and then dropped: an encode of a file of a low bitrate reaches the size limit soon, so an earlier stop saves little, and its margin could have stopped an encode that would have ended smaller.
- Skipping files alike across seasons, across movies, or on one result.
- Correcting the waiting files of a running run from the new results: the places and caps are the run's promise, as "When it is applied" says; the rule for files alike covers the files that would end the same way.

## Words

The table is "Space on each disk". Every figure that is estimated says "(estimate)" in its heading. A file's estimate says "corrected from N results (the model said X)" or "from the model"; the units' saving is an estimate and its heading says so; a movie or series says "corrected from results", "partly corrected from results" or "from the model"; the list's card says how many of its estimates are corrected. The specification says "volume"; the pages say "disk".

## Cost

The run's page reads five more statements (16 at 50,000 files in 6,500 movies and series, which is the limit the scale test sets), and two of them read the entries that settled of every run of the revision, not every entry: a partial index (`conversion_run_entry_results`, on entries done, failed, skipped or with a trial's result) serves them. The scale test keeps a second run of 50,000 files beside a first that settled 3,500: the page of the second takes about 0.16 seconds in a sanitizer build, against about 0.21 seconds without the index. Cancelled runs are never pruned, so the cost grows with the settled entries of the revision's history, not with all of them. The list job evaluates each file twice (with the model and with the priors) and reads the results once: one more statement, about a third more time.

## What was left out

- Reordering a run that has not started in place, and reordering a started run.
- Corrections for single conversions, and for audio.
- A blend between the model and the results below the floor.
- A per-disk read limit (Later in the 1.0 list).
- The order and the projection for a standing run (item 20) are not built; nothing here precludes them.
