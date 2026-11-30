/*
 * test-conversion-run-estimate.c - a conversion run's estimates corrected
 * from results, and the share expected to save nothing, on made-up numbers;
 * and the kind of a video file the results are grouped by
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * No database: the functions are pure (src/transcode/axis-conversion-run-
 * estimate.c, axis_estimate_video_kind() in axis-estimate-model.c).
 */

#include <glib.h>
#include <string.h>

#include "axis-test-estimate.h"
#include "transcode/axis-conversion-run.h"
#include "transcode/axis-estimate.h"

static AxisConversionRunResults
results(
	gint64 files,
	gint64 prior,
	gint64 actual
){
	AxisConversionRunResults r;

	r.files = files;
	r.prior = prior;
	r.actual = actual;
	return r;
}

/*
 * Spec (conversion-runs, Estimates corrected from results): below the floor
 * of results an estimate stays the model's; at the floor it is the file's
 * uncalibrated middle times the ratio of the results' real sizes to their
 * uncalibrated middles.
 */
static void
test_floor(void)
{
	AxisConversionRunResults four = results(4, 10000, 12000);
	AxisConversionRunResults five = results(5, 10000, 12000);
	gint64 corrected = -7;

	g_assert_cmpint(AXIS_CONVERSION_RUN_CORRECTION_FLOOR, ==, 5);
	g_assert_false(axis_conversion_run_results_correct(NULL));
	g_assert_false(axis_conversion_run_results_correct(&four));
	g_assert_true(axis_conversion_run_results_correct(&five));

	/* From the model: nothing is written. */
	g_assert_false(axis_conversion_run_correct(5000, 1000, &four, &corrected));
	g_assert_cmpint(corrected, ==, -7);
	g_assert_false(axis_conversion_run_correct(5000, 1000, NULL, &corrected));
	g_assert_cmpint(corrected, ==, -7);

	/* Five results 1.2 times their priors: 1,000 becomes 1,200. */
	g_assert_true(axis_conversion_run_correct(5000, 1000, &five, &corrected));
	g_assert_cmpint(corrected, ==, 1200);
	/* Smaller than the priors said: 0.75. */
	five = results(7, 40000, 30000);
	g_assert_true(axis_conversion_run_correct(5000, 1000, &five, &corrected));
	g_assert_cmpint(corrected, ==, 750);
}

/* The figure the correction starts from must be known, and the results must
 * make a ratio. */
static void
test_not_corrected(void)
{
	AxisConversionRunResults r = results(9, 10000, 12000);
	AxisConversionRunResults none = results(9, 0, 12000);
	AxisConversionRunResults negative = results(9, 10000, -1);
	gint64 corrected = -7;

	/* No uncalibrated figure for the file. */
	g_assert_false(axis_conversion_run_correct(5000, -1, &r, &corrected));
	/* Results with no uncalibrated figure, or a broken sum. */
	g_assert_false(axis_conversion_run_results_correct(&none));
	g_assert_false(axis_conversion_run_correct(5000, 1000, &none, &corrected));
	g_assert_false(axis_conversion_run_correct(5000, 1000, &negative, &corrected));
	/* A size that is not one. */
	g_assert_false(axis_conversion_run_correct(-1, 1000, &r, &corrected));
	g_assert_cmpint(corrected, ==, -7);
}

/* A corrected size is never above the size now (a conversion that is not
 * smaller is discarded) nor below 0; it is rounded to whole bytes. */
static void
test_bounds_and_rounding(void)
{
	AxisConversionRunResults triple = results(5, 1000, 3000);
	AxisConversionRunResults third = results(5, 3000, 2000);
	AxisConversionRunResults zero = results(5, 1000, 0);
	gint64 corrected = 0;

	g_assert_true(axis_conversion_run_correct(5000, 2000, &triple, &corrected));
	g_assert_cmpint(corrected, ==, 5000);
	g_assert_true(axis_conversion_run_correct(5000, 1000, &third, &corrected));
	g_assert_cmpint(corrected, ==, 667);
	g_assert_true(axis_conversion_run_correct(5000, 1000, &zero, &corrected));
	g_assert_cmpint(corrected, ==, 0);
	/* Sums: three files of 4 GiB with priors of 1 GiB each, corrected
	 * together. */
	g_assert_true(axis_conversion_run_correct(G_GINT64_CONSTANT(12884901888), G_GINT64_CONSTANT(3221225472),
		&third, &corrected));
	g_assert_cmpint(corrected, ==, G_GINT64_CONSTANT(2147483648));
	/* More real bytes in the results never makes a smaller estimate. */
	{
		gint64 before = -1;
		gint64 actual;

		for (actual = 0; actual <= 40000; actual += 997) {
			AxisConversionRunResults r = results(6, 10000, actual);

			g_assert_true(axis_conversion_run_correct(20000, 3333, &r, &corrected));
			g_assert_cmpint(corrected, >=, before);
			g_assert_cmpint(corrected, <=, 20000);
			before = corrected;
		}
	}
}

/* The low and high figures follow the corrected middle by the same ratio,
 * in order, and within the size now. */
static void
test_range(void)
{
	gint64 low = 0;
	gint64 high = 0;

	axis_conversion_run_correct_range(5000, 800, 1000, 1300, 1200, &low, &high);
	g_assert_cmpint(low, ==, 960);
	g_assert_cmpint(high, ==, 1560);
	axis_conversion_run_correct_range(5000, 800, 1000, 1300, 5000, &low, &high);
	g_assert_cmpint(low, ==, 4000);
	g_assert_cmpint(high, ==, 5000);
	axis_conversion_run_correct_range(5000, 800, 1000, 1300, 0, &low, &high);
	g_assert_cmpint(low, ==, 0);
	g_assert_cmpint(high, ==, 0);
	axis_conversion_run_correct_range(5000, 0, 0, 0, 700, &low, &high);
	g_assert_cmpint(low, ==, 700);
	g_assert_cmpint(high, ==, 700);
	/* A low figure above the middle (never from the estimator) is held to it. */
	axis_conversion_run_correct_range(5000, 1100, 1000, 1300, 900, &low, &high);
	g_assert_cmpint(low, ==, 900);
	g_assert_cmpint(high, ==, 1170);
}

/*
 * Spec (conversion-runs, Estimates corrected from results): a file whose
 * conversion failed, or that was not smaller by the minimum saving, saved
 * nothing; the projection takes the share of such files among those that
 * ran to their end, once there are as many as the floor, as saving nothing
 * of the rest.
 */
static void
test_nothing_share(void)
{
	g_assert_cmpfloat(axis_conversion_run_nothing_share(0, 0), ==, 0.0);
	g_assert_cmpfloat(axis_conversion_run_nothing_share(4, 2), ==, 0.0);
	g_assert_cmpfloat(axis_conversion_run_nothing_share(10, 0), ==, 0.0);
	g_assert_cmpfloat_with_epsilon(axis_conversion_run_nothing_share(10, 2), 0.2, 1e-12);
	g_assert_cmpfloat(axis_conversion_run_nothing_share(5, 9), ==, 1.0);

	g_assert_cmpint(axis_conversion_run_expected(1000, 0.0), ==, 1000);
	g_assert_cmpint(axis_conversion_run_expected(1000, 0.2), ==, 800);
	g_assert_cmpint(axis_conversion_run_expected(999, 0.5), ==, 500);
	g_assert_cmpint(axis_conversion_run_expected(1000, 1.0), ==, 0);
	g_assert_cmpint(axis_conversion_run_expected(0, 0.3), ==, 0);
	g_assert_cmpint(axis_conversion_run_expected(G_GINT64_CONSTANT(10995116277760), 0.1), ==,
		G_GINT64_CONSTANT(9895604649984));
}

/* The kind of a video file: the model's version, its picture's codec, its
 * size class and its bitrate class. */
static void
test_kind(void)
{
	static const struct
	{
		const gchar *codec;
		gint         width;
		gint         height;
		gdouble      fps;
		gint64       bitrate;
		const gchar *kind;
	} cases[] = {
		/* 0.24 bits per pixel at 1080p, 1.6 times typical. */
		{ "h264", 1920, 1080, 24.0, 12000000, "/software/h264/1080p/high" },
		{ "h264", 1920, 1080, 24.0, 6000000, "/software/h264/1080p/typical" },
		{ "h264", 1920, 1080, 24.0, 2000000, "/software/h264/1080p/low" },
		/* HEVC counts 1.6 H.264 bits a bit. */
		{ "hevc", 1920, 1080, 24.0, 6000000, "/software/hevc/1080p/typical" },
		{ "hevc", 3840, 2160, 24.0, 20000000, "/software/hevc/2160p/high" },
		{ "mpeg2video", 720, 480, 30.0, 6000000, "/software/mpeg2video/sd/typical" },
		{ "h264", 1280, 720, 24.0, 3000000, "/software/h264/720p/typical" },
		/* A wide film is nearer 1080p than 720p. */
		{ "h264", 1920, 800, 24.0, 5000000, "/software/h264/1080p/typical" },
		{ NULL, 0, 0, 0, 0, NULL }
	};
	guint i;

	for (i = 0; cases[i].codec != NULL; i++) {
		g_autoptr(AxisMediaInfo) info = axis_test_video_info(cases[i].codec, cases[i].width, cases[i].height,
			cases[i].fps, cases[i].bitrate, 60.0, AXIS_HDR_SDR);
		g_autofree gchar *kind = axis_estimate_video_kind(info, AXIS_ENCODER_SOFTWARE);
		g_autofree gchar *expected = g_strdup_printf("%d%s", AXIS_ESTIMATE_MODEL_VERSION, cases[i].kind);

		g_assert_cmpstr(kind, ==, expected);
	}
	/* The encoder family is in the kind: the priors differ by family, so a
	 * result measured against one is another kind than the other's. */
	{
		g_autoptr(AxisMediaInfo) info = axis_test_video_info("h264", 1920, 1080, 24.0, 6000000, 60.0, AXIS_HDR_SDR);
		g_autofree gchar *software = axis_estimate_video_kind(info, AXIS_ENCODER_SOFTWARE);
		g_autofree gchar *nvenc = axis_estimate_video_kind(info, AXIS_ENCODER_NVENC);
		g_autofree gchar *vaapi = axis_estimate_video_kind(info, AXIS_ENCODER_VAAPI);
		g_autofree gchar *expected = g_strdup_printf("%d/nvenc/h264/1080p/typical", AXIS_ESTIMATE_MODEL_VERSION);

		g_assert_cmpstr(nvenc, ==, expected);
		g_assert_cmpstr(software, !=, nvenc);
		g_assert_cmpstr(vaapi, !=, nvenc);
		g_assert_cmpstr(vaapi, !=, software);
	}
	/* None without a picture's facts, or for a codec without a figure. */
	g_assert_null(axis_estimate_video_kind(NULL, AXIS_ENCODER_SOFTWARE));
	{
		g_autoptr(AxisMediaInfo) unknown = axis_test_video_info("cinepak", 640, 480, 24.0, 1000000, 60.0, AXIS_HDR_SDR);
		g_autoptr(AxisMediaInfo) no_rate = axis_test_video_info("h264", 1920, 1080, 24.0, 0, 60.0, AXIS_HDR_SDR);
		g_autoptr(AxisMediaInfo) audio = axis_test_audio_info("flac", 1, 900000, 200.0, 2, 44100, 16);
		gchar *kind;

		kind = axis_estimate_video_kind(unknown, AXIS_ENCODER_SOFTWARE);
		g_assert_null(kind);
		kind = axis_estimate_video_kind(no_rate, AXIS_ENCODER_SOFTWARE);
		g_assert_null(kind);
		kind = axis_estimate_video_kind(audio, AXIS_ENCODER_SOFTWARE);
		g_assert_null(kind);
	}
}

/* The test a corrected estimate is held to, as the model's is. */
static void
test_saving_enough(void)
{
	AxisEstimateTarget target;

	memset(&target, 0, sizeof(target));
	target.min_saving = 0.2;
	g_assert_true(axis_estimate_saving_enough(&target, 1000, 700));
	g_assert_true(axis_estimate_saving_enough(&target, 1000, 800));
	g_assert_false(axis_estimate_saving_enough(&target, 1000, 850));
	g_assert_false(axis_estimate_saving_enough(&target, 1000, 1000));
	g_assert_false(axis_estimate_saving_enough(&target, 1000, 1200));
	/* Never below the floor, whatever the target asks. */
	target.min_saving = 0.0;
	g_assert_false(axis_estimate_saving_enough(&target, 1000, 1000));
	g_assert_true(axis_estimate_saving_enough(&target, 1000, 500));
	/* The floor in bytes. */
	target.min_saving = 0.2;
	target.min_saving_bytes = 400;
	g_assert_false(axis_estimate_saving_enough(&target, 1000, 700));
	g_assert_true(axis_estimate_saving_enough(&target, 1000, 500));
}

/* The words of the orders, and the stored forms read back. */
static void
test_orders(void)
{
	static const AxisConversionRunOrder orders[] = {
		AXIS_CONVERSION_RUN_BY_SAVING, AXIS_CONVERSION_RUN_FULLEST_VOLUME, AXIS_CONVERSION_RUN_BY_SIZE
	};
	AxisConversionRunOrder back;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(orders); i++) {
		g_assert_true(axis_conversion_run_order_from_string(axis_conversion_run_order_to_string(orders[i]), &back));
		g_assert_cmpint(back, ==, orders[i]);
		g_assert_nonnull(axis_conversion_run_order_label(orders[i]));
	}
	g_assert_cmpstr(axis_conversion_run_order_to_string(AXIS_CONVERSION_RUN_BY_SAVING), ==, "saving");
	g_assert_cmpstr(axis_conversion_run_order_to_string(AXIS_CONVERSION_RUN_FULLEST_VOLUME), ==, "fullest_volume");
	g_assert_cmpstr(axis_conversion_run_order_to_string(AXIS_CONVERSION_RUN_BY_SIZE), ==, "size");
	g_assert_false(axis_conversion_run_order_from_string("fullest", &back));
	g_assert_false(axis_conversion_run_order_from_string("", &back));
	g_assert_false(axis_conversion_run_order_from_string(NULL, &back));
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/conversion-runs/estimate/saving-enough", test_saving_enough);
	g_test_add_func("/conversion-runs/estimate/floor", test_floor);
	g_test_add_func("/conversion-runs/estimate/not-corrected", test_not_corrected);
	g_test_add_func("/conversion-runs/estimate/bounds", test_bounds_and_rounding);
	g_test_add_func("/conversion-runs/estimate/range", test_range);
	g_test_add_func("/conversion-runs/estimate/nothing-share", test_nothing_share);
	g_test_add_func("/conversion-runs/estimate/kind", test_kind);
	g_test_add_func("/conversion-runs/estimate/orders", test_orders);
	return g_test_run();
}
