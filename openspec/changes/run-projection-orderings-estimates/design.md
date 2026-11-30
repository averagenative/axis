# Design

## Where an estimate comes from today

A run's list is made by the estimator's own loader and decision (`axis_estimate_eligibility()`), with the model the estimator holds (`axis_estimator_get_model()`). The model is a table of priors (bits per pixel for each output codec, encoder family, quality level and picture size, `axis-estimate-model.c`), corrected cell by cell from samples (`estimate_sample`): the measurement job's excerpts, and every verified conversion, which records the measured bitrate of its output picture (`record_sample()` in `axis-conversion-verify.c`, origin "converted"). A cell is blended with its samples below 20 and replaced by them at 20.

So the model already learns from conversions, but only the picture's bitrate, and only by output cell: an H.264 source and an MPEG-2 source of the same size land in the same cell. What a run needs is the whole file (picture, audio, subtitles, container) for the kind of file it is converting.

## The correction

### What a result is

A result is a file of a run, done (a trial or a replacement: the converted file is the same), with its real size after (`conversion_run_entry.result_size`), its kind, and its uncalibrated estimate. Each file counts once (its newest result), across every run of the same profile version. Single conversions asked for from a file's page are not results: they carry no kind, and recording one there would touch the request, which a separate review guards. Results from other versions of the profile are not used: another version is another encode.

### The kind

`axis_estimate_video_kind()`: `<model version>/<codec>/<size>/<bitrate>`, for example `1/h264/1080p/high`.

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
- **Bounds**: a corrected size is never below 0 nor above the size now (a conversion that is not smaller is discarded). The low and high figures are scaled by the same ratio and kept in order (`axis_conversion_run_correct_range()`).

`axis_conversion_run_correct()` is pure and works on one file or on sums (the projection corrects each kind's sums on a volume).

### When it is applied

- **When the list is made**: each file's estimate is corrected from the results then, read in the list's own REPEATABLE READ transaction, so the list still describes one moment. The entry's `low`, `mid` and `high` are the corrected figures, so everything that reads them (the order, the units' totals, a cap by saving, "estimated" beside a done file's real size) uses them. `corrected_from` says from how many results.
- **On the run's page**: the projection's "still to come" is corrected again from the results there are when the page is shown, including the run's own. A long run's projection improves as it goes; its list's figures, places and caps do not move.

Not done: correcting a list again while it runs. The places are the run's promise of what comes next, a cap is decided on the figures it was set on, and a person reviewed the list as it was.

### Entries listed before 0093

They have no kind and no uncalibrated figure. They keep their estimate, from the model; none is a result, so the first corrections come from runs listed after this change. Their uncalibrated figure cannot be worked out afterwards: a replaced file's probe describes the new file.

### Files that save nothing

A file whose conversion failed, or was rejected by a check of the converted file, or was not smaller by the profile's minimum saving (check 9), saves nothing. Rather than mixing them into each kind's ratio (which would mix "how large is a converted file" with "how often does a conversion fail"), the projection takes one share for the run: of the files of the version that ran to their end in runs (done, failed, or check 9), the share that saved nothing, once there are at least five (`axis_conversion_run_nothing_share()`). The estimate of what is still to come is multiplied by one less that share (`axis_conversion_run_expected()`). A file skipped for its own matter (refused when asked, the source changed, a gate before placement, cancelled, taken out) did not run to its end and does not count. The share is shown with its numbers. The list's figures per file are "if it converts": they do not take the share off.

## Orders

`conversion_run.ordering`, chosen when the run is planned, `saving` by default; every run there was keeps `saving`, which is the order its list has. The order is applied by `rank_units()` when the units are made, in SQL, with the unit's key as the last tie-break (unique in a run), so the same files always give the same order. The places are stored (`conversion_run_unit.position`, `conversion_run_entry.position`), which is how the step has always worked, so the order holds across a restart with nothing more.

| Order | Key |
| --- | --- |
| `saving` | the unit's estimated saving, largest first |
| `fullest_volume` | the free space of the unit's volume, least first (unknown last), then the volume, then the saving |
| `size` | the unit's size now, largest first |

- **A unit's volume** is the one that holds most of its bytes (the lowest volume id on a tie). A series split over two disks is converted whole, as always; it goes with the disk that holds most of it.
- **Free space** is `volume.free_bytes` as the volume's last check stored it, read in the list's transaction: the order describes the disks as they were when the list was made. It is not worked out again as the run frees space: a disk relieved first stays first until its files are done. "Least free space" is in bytes, not as a share of the disk, because what runs out is bytes. The same figure is shown as **Free now** on the page and on the Savings page.
- **The largest first** fell out of the data (the unit's size is stored). Others that fall out (the fewest bytes first, by title) were left out: none frees space sooner.

Each order is a fixed SQL text chosen by the enum; nothing a person sends reaches the statement.

### A started run cannot be reordered

A started run's places are what it asks for next, which series it is finishing, and where its caps end; changing them would change what a person reviewed. A run that has not started could be reordered in place, but that is more code for little: the run's page offers to plan the same files, profile and choice about kept files again in another order, which makes another run beside it (the same selection in another order is another run, as with the other choice about kept files). The person cancels the one not wanted.

### A list that grows

Files added to a list later (the files Axis keeps, `convert-kept-files`) make new units after the ones there are, ranked among themselves in the run's order, and the places there are do not move. A standing run (item 20) that adds newly imported files can do the same; for the fullest disk first, its new units would be ranked by the disks' free space when they are added. The projection reads whatever entries the run has, so it covers a list that grows.

## The space on each disk

`axis_conversion_runs_projection()`, four statements whatever the size of the list:

1. Each volume of the run's entries (taken out aside), with its state, size and free space from the `volume` row, the replacements done on it and what they saved (`size - result_size`), and the originals of those still in the recycle folder (`conversion.recycle_state = 'kept'`, their `recycle_size`, the latest `recycle_remove_after`).
2. The results of the run's version by kind.
3. The files of the version that ran to their end, and those of them that saved nothing.
4. What is still to come, by volume and kind: the entries that wait, are in flight, or were converted as trials (they are asked for again as replacements when the run switches), within the caps, while the run is ready, running or paused. Each kind's sums are corrected again from the results now, else the list's figures are used.

**Free when done** is free now, plus the originals still in the recycle folder (they are counted in what was saved, but their space is not back yet), plus what is still to come less the share that saves nothing. A disk that is not online or read-only, or whose space its checks have not read, shows "Not known" in every figure of space: an offline disk's last figures are not a guess Axis makes.

### When the space comes back

A replaced original is moved to the recycle folder at the top of its disk (`.axis-recycle`). With **Keep replaced originals for** (`convert.keep_original`) at 0, the default for conversions, it is deleted as soon as the converted file is in place, checked and recorded, and its space comes back with each file. With a time, it stays that long and the conversions' tidy-up (every 15 minutes, at start-up, and when a disk comes online) deletes it: until then the disk holds both files, so its free space first goes down by the size of the new file. The page says which, shows the originals waiting on each disk with when the last goes, and counts them as removed in **Free when done**. An original the tidy-up finds changed is left there (`recycle_state = 'changed'`) and is counted as saved; that is rare and the conversion's page says it.

Also on the page: a run of trials frees nothing until it is switched to replacing, and each trial's file takes space in the work area for **Keep trial files for**; a file being converted holds its output in the work area until it is in place; and a conversion that would leave less than the free-space floor waits.

## Words

The table is "Space on each disk". Every figure that is estimated says "(estimate)" in its heading. A file's estimate says "corrected from N results (the model said X)" or "from the model"; a movie or series says "corrected from results", "partly corrected from results" or "from the model"; the list's card says how many of its estimates are corrected. The specification says "volume"; the pages say "disk".

## Cost

The run's page reads four more statements (15 at 50,000 files in 6,500 movies and series, against a limit of 16), and two of them read every entry of the run once: about 0.1 seconds more at that size in a sanitizer build. The list job evaluates each file twice (with the model and with the priors) and reads the results once: one more statement, about a third more time.

## What was left out

- Reordering a run that has not started in place, and reordering a started run.
- Corrections for single conversions, and for audio.
- A blend between the model and the results below the floor.
- A per-disk read limit (Later in the 1.0 list).
- The order and the projection for a standing run (item 20) are not built; nothing here precludes them.
