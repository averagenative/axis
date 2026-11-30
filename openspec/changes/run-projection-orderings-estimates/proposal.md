# Conversion runs: the space on each disk, other orders, estimates corrected from results

## Why

A conversion run shows one total: the saving it estimates over its whole list. It does not say which disks that saving lands on, how full each disk is now, or how full it will be when the run is done. An administrator who converts to relieve a disk that is nearly full cannot see whether the run helps that disk, and cannot tell the run to work on it first: a run always takes the movies and series that would save the most first, wherever they are.

The estimates themselves come from the estimator's model, whose figures are priors until real results calibrate it. A run then converts files of the same kind one after another, and each one shows how far off the estimate was for that kind, but the run's list and totals keep the first figures to the end. Item 17 of the 1.0 list.

## What changes

- **The order of the list** is chosen when a run is planned and kept with the run:
  - **The largest estimated saving first** (the default, and the order every run had before).
  - **The fullest disk first**: the files on the disk with the least free space come first, the largest saving first on that disk, then the next fullest disk. A series counts as on the disk that holds most of it. A disk whose free space is not known comes last.
  - **The largest first**: the largest movies and series, by their size now.

  The order is applied when the list is made, ties broken by the unit's key, and the places are stored, so the same files give the same order and the order holds across a restart. It is not changed afterwards: a run that has not started offers to plan the same files and profile again in another order, which makes another run. Files added to a list later (the files Axis keeps) are ranked among themselves in the run's order, after the ones there are.
- **Estimates corrected from results.** Each file listed keeps its kind (codec, picture size class and bitrate class, with the model's version) and the model's uncalibrated estimate for it. Once a run of the same profile version has converted at least five files of a kind, a new list's estimate for a file of that kind is its uncalibrated estimate times the ratio of those files' real sizes to their uncalibrated estimates. The estimator's own figure is kept beside it. The list says, for each file, whether its estimate is corrected from N results or from the model, and how many of its estimates are corrected. The order follows the corrected figures.
- **The space on each disk.** A run's page shows a table by disk: its size, used and free space as its last check found them, the files to convert on it, their estimated saving, and its free space when the run is done; once the run has started, also what it saved there so far and the originals that wait in the recycle folder, with when they go. The estimate of what is still to come is corrected again from the results there are when the page is shown, and takes off the share of files of the version that saved nothing so far (rejected by a check, failed, or not smaller by the minimum saving). A disk that is away, or whose space is not known, shows no figure. The page says when the space of a replaced original comes back (at once, or after **Keep replaced originals for** and the next tidy-up).

Nothing changes in what a run converts, in what order a started run goes, in any gate or check, or in the estimator's model. Migration `0093` adds the order to the run (every run there was keeps "by saving") and the kind and figures to its entries (every entry there was keeps its estimate, from the model).

## Impact

- Capabilities: `conversion-runs`.
- Code: `src/transcode/axis-conversion-run.h`, `axis-conversion-run.c`, `axis-conversion-run-list.c`, `axis-conversion-run-read.c`, `axis-conversion-run-private.h`, `axis-conversion-run-estimate.c` (new), `axis-estimate.h`, `axis-estimate-model.c`; `src/web/axis-web-conversion-runs.c`.
- Database: `data/migrations/0093_run_projection_orderings_estimates.sql`, `data/schema-manifest.txt`.
- Tests: `tests/test-conversion-run-estimate.c` (new), `tests/test-conversion-runs.c`, `tests/test-web-conversion-runs.c`.
- Documents: `docs/10-convert-a-whole-library.md`, `openspec/project.md`.
- Not run: no run on a real library has used an order other than by saving, a corrected estimate, or the table by disk.
