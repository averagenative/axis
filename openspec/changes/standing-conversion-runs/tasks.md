# Tasks

## 1. Stored

- [x] 1.1 Migration `0095_standing_conversion_runs.sql`: `conversion_run.standing`, `standing_media`, `standing_off_by`, `standing_off_at`, `standing_after`, `looked_at`, `looked_added`, `looked_quiet`, `looked_held`, `quiet_until`; the state `idle`; the check `conversion_run_standing` (a standing run claims one to three kinds, replaces once it runs, only a standing run is idle, switched off means not standing); one live standing run for each kind (three partial unique indexes); `conversion_run_entry.added_at`; `data/schema-manifest.txt`
- [x] 1.2 Test: 0095 over a run in progress and a finished one (neither stands, states and entries kept), and what the checks and indexes refuse and allow (`/db/migrate/standing-on-runs`)

## 2. Planning, switching off, the rules

- [x] 2.1 `axis_conversion_runs_plan()` with `standing`: refused with a revision not proven or not current; the kinds of library folder of its scope stored; refused while a live standing run claims one of them (a sentence naming that run; a unique violation refused the same way); a second click is the same run only with the same choice
- [x] 2.2 `axis_conversion_runs_start()`: a standing run starts replacing only
- [x] 2.3 `axis_conversion_runs_stop_standing()`: any live standing run; an idle one finishes, saying who switched it off; never switched on
- [x] 2.4 Pause from idle, cancel, the limits and taking files out allowed while idle
- [x] 2.5 Setting `convert.run_quiet`, **Before a standing run takes a new file, wait**, a day
- [x] 2.6 Tests: refused with a locked version, no trials (and the database's check), paused and resumed, its version unproven pauses it with its words, switched off while idle finishes (`/conversion-runs/standing/rules`); overlapping runs refused, another kind and an ordinary run made, the database's index, switched off or cancelled claims nothing (`/conversion-runs/standing/overlap`)

## 3. The step

- [x] 3.1 A standing run done with its list is idle (finished when a cap is reached)
- [x] 3.2 `load_running()`: with no running run, an idle run with files waiting within its caps is made running, in the same statement's condition (no statement more when idle); a run started meanwhile wins on the index
- [x] 3.3 Tests: the step with an idle standing run reads what it reads with no run (8 statements), and the look one statement (`/conversion-runs/standing/idle-cost`); held after a restart: the idle run counts as held work, a file taken makes it running, and it asks for nothing until resumed (`/conversion-runs/standing/held`)

## 4. The pick-up

- [x] 4.1 `axis_conversion_runs_pick_up()`: one statement for every live standing run (files past its mark, its version, its budget and caps); an idle run whose version cannot replace pauses, whose budget is used up or caps reached finishes; a run with files past its mark is read in one transaction, its row locked
- [x] 4.2 The list's code in pick-up mode (`read_scope()`, `decide()`): the files past the mark in neither the list nor the left-outs; what each waits for (its import, an import replacing it, a replaced file in the recycle folder, a rename by hand, identification for TV, a conversion in flight, its probe, the quiet period); the choice about kept files off; results read when a file is decided
- [x] 4.3 New entries by `add_units()` with `added_at`; reasons added to; `scope_files`; caps worked out again; the mark below the first file that waits and never past the margin; the step queued when files were added
- [x] 4.4 The job `convert.run.pickup` every 15 minutes; `axis_import_set_on_imported()` and the daemon's nudge after an import (`axis_conversion_runs_nudge()`)
- [x] 4.5 Tests: a movie found after the start waits its quiet period and is taken after it, after every file, converted, and taken once (`/conversion-runs/standing/quiet`); an open import, a replaced file in the recycle folder, a rename by hand and an import that would replace it each hold a file until over (`/conversion-runs/standing/settling`); remembered as converted, taken out by a person and kept by hand each decided once (`/conversion-runs/standing/decided-once`); a TV file waits for identification and then joins its series (`/conversion-runs/standing/series`)
- [x] 4.6 With the quiet period's check off, `/conversion-runs/standing/quiet` fails (the file is taken at once); with the open import's check off, `/conversion-runs/standing/settling` fails (two files taken)

## 5. Pages

- [x] 5.1 Plan a conversion run: **Files that arrive later**, the tick and its help
- [x] 5.2 A run's page: **Files that arrive later** under what the run converts; a standing run ready offers replacing only and **Switch standing off**; idle: **Waiting for new files** and why, **New files** (the last look) and **Taken in later**; a file's row says when it was added; the list of runs marks standing runs
- [x] 5.3 Needs attention: held work counts idle standing runs; a run paused for its version says a new run takes over
- [x] 5.4 The run's scope folded into its row: the page at 50,000 files takes 15 statements (limit 16 kept)
- [x] 5.5 Test: the plan's tick, a locked version refused, the ready page, trials refused, idle, a file waiting and then taken, a file's row, the notice, switching off (`/web/conversion-runs/standing`)

## 6. Documents

- [x] 6.1 `docs/10-convert-a-whole-library.md`: the step on the plan page, **Keep a run standing for new files**, one run at a time, what can go wrong, what is verified
- [x] 6.2 `openspec/project.md`: row 20 of the 1.0 table, the roadmap's conversion runs, the known limits of conversion runs
- [x] 6.3 The spec delta for `conversion-runs`

## 7. Verification

- [x] 7.1 `test-conversion-runs`, `test-web-conversion-runs`, `test-db-migrate` and `test-db-schema` against the database, under the sanitizers; `make check-made-up check-portal-review`
- [ ] 7.2 Not done here: the four gates (the main session runs them)
- [ ] 7.3 Not done: a standing run taking a real import on a real library, its page looked at in a browser
