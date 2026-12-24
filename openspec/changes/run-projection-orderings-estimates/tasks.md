# Tasks

## 1. Stored

- [x] 1.1 Migration `0093_run_projection_orderings_estimates.sql`: `conversion_run.ordering` (`saving` for every run there was), `conversion_run_entry.kind`, `prior_mid`, `model_mid`, `corrected_from`, with their checks; `data/schema-manifest.txt`
- [x] 1.2 Test: 0093 on a database with a run in progress keeps its order by saving and each entry's estimate from the model, and its checks refuse what they should (`/db/migrate/run-orders-on-runs`)

## 2. The order of the list

- [x] 2.1 `AxisConversionRunOrder`, its stored forms and labels; `axis_conversion_runs_create_full()` takes it, stores it, and a run of the same selection in another order is another run
- [x] 2.2 `rank_units()`: the units ranked in the run's order when the list is made and when files are added to it, the unit's volume the one with most of its bytes, ties by the unit's key
- [x] 2.3 Tests: by saving and the fullest volume first over two volumes, a volume of unknown free space last, the same and another order on a second click, the order kept across a restart with the volumes' free space changed (`/conversion-runs/order/fullest-volume`); by size (`/conversion-runs/estimates/corrected`); the stored forms (`/conversion-runs/estimate/orders`)

## 3. Estimates corrected from results

- [x] 3.1 `axis_estimate_video_kind()`: model version, codec, picture size class, bitrate class
- [x] 3.2 `axis_conversion_run_correct()`, `axis_conversion_run_correct_range()`, `axis_conversion_run_nothing_share()`, `axis_conversion_run_expected()`, pure
- [x] 3.3 The list job: each file's kind and uncalibrated estimate (the decision with a model without samples), the results of the revision read in its transaction, the estimate corrected at five results with the model's figure kept
- [x] 3.4 Tests on made-up numbers: the floor, no reference, bounds and rounding, sums, monotonic, the range, the share and the expected saving, the kinds (`tests/test-conversion-run-estimate.c`)
- [x] 3.5 Tests against a database: five results of a kind correct a later run's estimate from the uncalibrated figure while the model is calibrated from samples, the model's figure kept, another kind the model's, the order following (`/conversion-runs/estimates/corrected`)

## 4. The space on each disk

- [x] 4.1 `axis_conversion_runs_projection()`: each volume's state and space, what was saved, the originals in the recycle folder and when they go, what is still to come corrected again from the results now, the share that saved nothing, the free space when done; four statements
- [x] 4.2 Tests: before the start, a replacement done with its original in the recycle folder, a volume away, a cancelled run (`/conversion-runs/projection`); the share (`/conversion-runs/projection/share`)

## 5. Pages

- [x] 5.1 Plan a conversion run: **Order of the list**, three choices, by saving by default; an order that is none refused
- [x] 5.2 A run's page: the order under **What this run converts, and how**; the list's sentence by order and how many estimates are corrected; each unit's and file's estimate with where it came from; **Plan the run again in this order** on a run that has not started
- [x] 5.3 **Space on each disk**: the table, and when the space comes back, trials, the work area and the floor
- [x] 5.4 Tests: the plan's orders and a refused one, the order said, planning again in another order, the table with figures, without them for a disk of unknown space or away, a started run's columns, a file's "from the model" (`/web/conversion-runs/order-and-space`); every page of a run at 50,000 files in the same few statements (`/web/conversion-runs/scale`)

## 6. Documents

- [x] 6.1 `docs/10-convert-a-whole-library.md`: the order, the table by disk, corrected estimates, what is not run
- [x] 6.2 `openspec/project.md`: row 17 of the 1.0 table, the roadmap, the known limits of conversion runs
- [x] 6.3 The spec delta for `conversion-runs`

## 7. Verification

- [x] 7.1 `test-conversion-run-estimate`; `test-conversion-runs`, `test-web-conversion-runs` and `test-db-migrate` against the database, under the sanitizers; `make check-made-up check-portal-review`
- [x] 7.4 The fix pass after review: see 8
- [ ] 7.2 Not done here: the four gates (the main session runs them)
- [ ] 7.3 Not done: a run on a real library in an order other than by saving, with corrected estimates, or with the table by disk looked at in a browser

## 8. Review findings

- [x] 8.1 Fullest first against the free-space gate: the gate is unchanged; each volume says it is too full to convert on (the next file's need and the floor, `axis_conversion_space_floor()`), under every order; the order's help and the guide say such a disk waits (`/conversion-runs/space/blocked`, `/web/conversion-runs/space-too-full`)
- [x] 8.2 The encoder family is in the kind (`axis_estimate_video_kind(info, family)`, 0093's check) (`/conversion-runs/estimates/encoder-family`, `/conversion-runs/estimate/kind`)
- [x] 8.3 The order and "Free now" use `available_bytes`, the gate's figure (`/conversion-runs/order/available-space`)
- [x] 8.4 A trial that is done counts at its real saving, outside the share (`/conversion-runs/projection/trials`, `/conversion-runs/projection/share`)
- [x] 8.5 `trial_size` and `trial_settled_at` keep a trial's result through the switch to replacing (`/conversion-runs/projection/trials`)
- [x] 8.6 The share and the results count the same files, each once by its latest outcome (`/conversion-runs/projection/counts-files`)
- [x] 8.7 While the list is being made, the space table says so and shows no "Free when done" (`/web/conversion-runs/space-too-full`)
- [x] 8.8 A corrected estimate below the minimum saving leaves the file out (`/conversion-runs/estimates/corrected-not-worth`, `/conversion-runs/estimate/saving-enough`)
- [x] 8.9 A partial index for the results and the share, and a second run in the scale test (`/web/conversion-runs/scale`)
- [x] 8.10 The wording: the units' "Saving (estimate)", the pre-0093 sentence, the results counted are those the corrections use

## 9. Not smaller (2026-12-24)

- [x] 9.1 Migration `20261224121610_conversion_not_smaller`: `conversion.not_smaller_read` and `not_smaller_written` with their check, the memory reason `not_smaller`, the partial index `conversion_run_entry_not_smaller`, `conversion_run_entry.alike_of` with its check; `data/schema-manifest.txt`
- [x] 9.2 The worker: an encode stopped by the size limit with output written is reported as not smaller with what was read and written, and its output removed; with nothing written it is a failure as before (`/conversion/not-smaller`). An earlier stop (a quarter read, output 1.1 times what was read) was built and dropped: such encodes reach the limit soon
- [x] 9.3 The protocol: the result `{"output", "not_smaller": {"read", "written"}}`, written only for such an encode, and refused when it is not of that form (`test-worker-proto`); the daemon refuses figures that do not hold: more written than the file, more read than written (`/conversion-runs/not-smaller/figures`)
- [x] 9.4 The daemon: rejected by check 9 with plain words, the figures kept, the file remembered for the revision, the job succeeded, no notice, a second request refused by gate 13 saying why (`/conversion/not-smaller`)
- [x] 9.5 A daemon of the earlier release: the worker reports the failure it reported before, once (`/conversion/not-smaller-earlier-daemon`)
- [x] 9.6 A run: skipped as `not_smaller` with the conversion's words and the file's size as its result, in neither row; real failures still pause it; a later list leaves the file out as remembered (`/conversion-runs/not-smaller/skipped`)
- [x] 9.7 Files alike: at least two results in the same unit and season, the same kind, a bitrate not more than 5% higher; skipped as `alike_not_smaller` with the evidence, not remembered; one result, a higher bitrate and another season not skipped (`/conversion-runs/not-smaller/alike`)
- [x] 9.8 The correction: a not-smaller file is a result of its kind at its own size, and five of them leave the rest of the kind out as would not shrink enough (`/conversion-runs/not-smaller/corrects`)
- [x] 9.9 The run's page: **Files skipped as the run went, and why**, by reason with count, size and meaning, each a link to a page of its files; read in the reasons' statement, so the page costs no more (`/web/conversion-runs/skipped`; the statement limit of `/web/conversion-runs/standing-held` found the first form one statement over)
- [x] 9.10 Documents: `docs/10-convert-a-whole-library.md` (When a file would not have been smaller), `docs/09-prove-a-profile-with-trials.md`, `docs/11-run-conversions-on-a-worker.md`, with their Verified notes; the design's "Not smaller"; the spec deltas for `conversion-runs`, `conversion-execution` and `worker-protocol`; `openspec/project.md`, the known limits of conversion runs and of the estimator
- [ ] 9.11 Not done: a real encode stopped this way, a run on a real library with files alike skipped, and the run page's card looked at in a browser
- [x] 9.12 A worker's report that an encode failed for good ends its conversion in the same transaction (`AxisWorkerConvertHooks.ended`, `axis_conversions_encode_ended()`), so a run asks for its next file within a minute rather than after the tidy job; a not-smaller result already ended its conversion in the same transaction (the `encoded` hook) and is settled at the next step (`/conversion/failure-ends-conversion`, and `/conversion/run-next-after-failure`: a run with a real worker, a failure and then a file not smaller)
- [x] 9.13 The page of one skip reason: each file's name, size, words and conversion; for a file skipped as alike, the conversions it was skipped on (`conversion_run_entry.alike_of`, in the same migration); **Convert it anyway** to the single conversion's page for a file that is not remembered, and the words for one that is (`/web/conversion-runs/skipped`, `/conversion-runs/not-smaller/alike`)
