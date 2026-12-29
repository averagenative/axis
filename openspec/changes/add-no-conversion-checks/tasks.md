# Tasks

## 1. The setting

- [x] 1.1 `convert.no_checks` declared with the conversion settings, off by default, and page-only in the API (`axis_api_conversion_page_only`).
- [x] 1.2 `axis_convert_picture_hdr_any()`: what `axis_convert_picture_hdr()` leaves unclassified, by the transfer, else SDR.
- [x] 1.3 The eligibility: the picture rules and the estimate's refusals passed over; a file that cannot be sized counted at its own size; the pick-up's corrected saving not applied.
- [x] 1.4 The plan: HDR as 1.2 gives it, interlaced taken, HDR10 metadata not whole left out, unknown colour values not written.
- [x] 1.5 The setting read with the plan, the gates' plan made again, and the estimator's targets and cache key.
- [x] 1.6 Tests: `/estimate/no-checks`, `/convert/no-checks`.
- [x] 1.7 The guide: `docs/10-convert-a-whole-library.md`.

## 2. The event

- [x] 2.1 Migration `20261229192757_conversion_skipped_at_pickup`: `plugin_on_run_entry()` with `file_id`; `plugin_on_run_excluded()` on `conversion_run_excluded` for rows with `added_at`.
- [x] 2.2 The catalogue and `docs/PLUGIN-EVENTS.md`.
- [x] 2.3 Tests: `/plugin-events/run/left-out`, `/plugin-events/run/listed-out`.

## 3. Looked at again

- [x] 3.1 The pick-up's second pass takes the files left out at pick-up for a reason `convert.no_checks` lifts, while it is on.
- [x] 3.2 Test: `/conversion-runs/standing/no-checks-relook`.
