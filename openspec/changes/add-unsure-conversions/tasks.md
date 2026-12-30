# Tasks

## 1. The setting

- [x] 1.1 `convert.unsure` declared with the conversion settings, off by default, and page-only in the API (`axis_api_conversion_page_only`).
- [x] 1.2 `axis_convert_picture_hdr_taken()`: a picture's HDR by the three settings, for the eligibility and the plan; Dolby Vision, HDR10+ and dynamic metadata of a kind not known are refused.
- [x] 1.3 The eligibility: the doubts passed over; a file whose facts are missing or do not add up counted at its own size, unless it is known to be in a better codec or already efficient.
- [x] 1.4 The plan: HDR as 1.2 gives it, HDR10 metadata not whole left out, unknown colour values not written.
- [x] 1.5 The setting read with the plan, the gates' plan made again, and the estimator's targets and cache key.
- [x] 1.6 A file counted at its own size is not corrected from a run's results, and does not correct others.
- [x] 1.7 Tests: `/estimate/unsure`, `/estimate/unsure-stays`, `/convert/unsure`, `/conversion-runs/list/unsure-own-size`; both settings on compared with `convert.no_checks` alone in each case of the first three.
- [x] 1.8 The guide and the plugin events: `docs/10-convert-a-whole-library.md`, `docs/PLUGIN-EVENTS.md`.

## 2. Looked at again

- [x] 2.1 The pick-up's second pass takes the files left out at pick-up for a reason `convert.unsure` lifts, while it is on.
- [x] 2.2 Test: `/conversion-runs/standing/unsure-relook`.
