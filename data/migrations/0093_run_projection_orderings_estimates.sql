-- 0093_run_projection_orderings_estimates.sql - the order of a conversion
-- run's list, and what each of its estimates was made from
-- (run-projection-orderings-estimates)
-- SPDX-License-Identifier: AGPL-3.0-or-later
--
--   conversion_run.ordering
--                    the order of the list, chosen when the run is planned:
--                    'saving' (the largest estimated saving first: every
--                    run's order before there was a choice, and the
--                    default), 'fullest_volume' (the volume with the least
--                    free space when the list is made first, and on each the
--                    largest saving first) or 'size' (the largest first).
--                    The list's places are stored (conversion_run_unit
--                    .position, conversion_run_entry.position), so the
--                    order holds across a restart; it is not changed
--                    afterwards.
--
--   conversion_run_entry
--                    kind: the file's kind when it was listed
--                    (axis_estimate_video_kind(): the model's version, the
--                    picture's codec, its size class and its bitrate class,
--                    "1/h264/1080p/typical"), which results are grouped by.
--                    prior_mid: the model's uncalibrated middle estimate of
--                    its size after (its priors), which a correction is
--                    measured against: it does not move when the model is
--                    calibrated.
--                    model_mid, corrected_from: set together when the entry's
--                    estimate (low, mid, high) was corrected from that many
--                    results of its kind: model_mid is the estimator's own
--                    middle then.  Both NULL: the estimate is the
--                    estimator's.
--
-- Safe on a live database with runs in progress: conversion_run gains a
-- column with a constant default (no rewrite) and a check over its few rows;
-- every run there was keeps 'saving', which is the order its list has.
-- conversion_run_entry gains four nullable columns (no rewrite) and a check
-- added NOT VALID, then validated: every row there was has the four NULL, so
-- each keeps the estimate it was listed with, from the estimator, and none
-- is a result a correction is made of (it has no uncalibrated figure to
-- compare with).  The migration runs in one transaction, so the two tables
-- are locked from the first ALTER until the commit; the validation is one
-- read of the entries.

ALTER TABLE conversion_run
	ADD COLUMN ordering text NOT NULL DEFAULT 'saving',
	ADD CONSTRAINT conversion_run_ordering CHECK (ordering IN ('saving', 'fullest_volume', 'size'));

ALTER TABLE conversion_run_entry
	ADD COLUMN kind           text,
	ADD COLUMN prior_mid      bigint,
	ADD COLUMN model_mid      bigint,
	ADD COLUMN corrected_from integer,
	ADD CONSTRAINT conversion_run_entry_estimate CHECK (
		(kind IS NULL OR kind ~ '^[0-9]{1,4}/[a-z0-9_.-]{1,64}/(sd|720p|1080p|2160p)/(low|typical|high)$')
		AND (prior_mid IS NULL OR prior_mid >= 0)
		AND (model_mid IS NULL) = (corrected_from IS NULL)
		AND (model_mid IS NULL OR model_mid >= 0)
		AND (corrected_from IS NULL OR corrected_from >= 1)) NOT VALID;

ALTER TABLE conversion_run_entry VALIDATE CONSTRAINT conversion_run_entry_estimate;
