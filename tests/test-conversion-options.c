/*
 * test-conversion-options.c - what a conversion's plan is made with besides
 * the file and the profile: the order of encoder families as a setting (its
 * declaration and its check), and the plan made again for the checks with
 * the family the worker was given
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * No database and no ffmpeg: the settings store is loaded without one (its
 * values stay in memory), and the files are probe records built by hand.
 */

#include <glib.h>
#include <string.h>

#include "axis-test-convert.h"
#include "core/axis-settings.h"
#include "transcode/axis-conversion-private.h"
#include "transcode/axis-convert.h"
#include "transcode/axis-profile.h"

#define GB G_GINT64_CONSTANT(1000000000)

static AxisSettings *
conversion_settings(void)
{
	g_autoptr(GError) error = NULL;
	AxisSettings *settings = axis_settings_new();

	/* The declaration is accepted with its default: empty, no order. */
	g_assert_true(axis_settings_add_table(settings, AXIS_CONVERSION_MODULE_ID, axis_conversions_get_setting_table(),
		&error));
	g_assert_no_error(error);
	g_assert_true(axis_settings_load(settings, NULL, &error));
	g_assert_no_error(error);
	return settings;
}

/* Spec (conversion-arguments, The order of encoder families: An unknown
 * family): the setting is empty by default, takes the families in any order,
 * and refuses a word that is not a family, or a family named twice, with a
 * message that names the setting and the place of the word, never the
 * word. */
static void
test_order_setting(void)
{
	g_autoptr(AxisSettings) settings = conversion_settings();
	g_autoptr(GError) error = NULL;
	g_autofree gchar *now = NULL;
	AxisSettingProblem *problem = NULL;
	const AxisSettingInfo *info;

	info = axis_settings_lookup(settings, AXIS_CONVERSION_SETTING_ENCODER_ORDER, NULL);
	g_assert_nonnull(info);
	g_assert_cmpint(info->type, ==, AXIS_SETTING_STRING);
	g_assert_cmpstr(info->label, ==, "Order of encoder families");
	g_assert_true(info->default_value == NULL || info->default_value[0] == '\0');
	now = axis_settings_get_string(settings, AXIS_CONVERSION_SETTING_ENCODER_ORDER);
	g_assert_cmpstr(now, ==, "");

	g_assert_true(axis_settings_check(settings, AXIS_CONVERSION_SETTING_ENCODER_ORDER, "", NULL));
	g_assert_true(axis_settings_check(settings, AXIS_CONVERSION_SETTING_ENCODER_ORDER, "nvenc, vaapi, software", NULL));
	g_assert_true(axis_settings_check(settings, AXIS_CONVERSION_SETTING_ENCODER_ORDER, "VAAPI", NULL));

	g_assert_false(axis_settings_check(settings, AXIS_CONVERSION_SETTING_ENCODER_ORDER, "nvenc, quicksync", &problem));
	g_assert_nonnull(problem);
	g_assert_cmpstr(problem->message, ==, "Order of encoder families (convert.encoder_order) must name only the "
		"encoder families software, nvenc and vaapi, separated by commas: name 2 is none of them");
	g_assert_null(strstr(problem->message, "quicksync"));
	g_clear_pointer(&problem, axis_setting_problem_free);
	g_assert_false(axis_settings_check(settings, AXIS_CONVERSION_SETTING_ENCODER_ORDER, "nvenc, NVENC", &problem));
	g_assert_cmpstr(problem->message, ==, "Order of encoder families (convert.encoder_order) must name each encoder "
		"family at most once: name 2 repeats an earlier one");
	g_clear_pointer(&problem, axis_setting_problem_free);
	g_assert_false(axis_settings_check(settings, AXIS_CONVERSION_SETTING_ENCODER_ORDER,
		"software, software, software, software, software, software, software", NULL));

	/* A refused value is not stored: the order stays as it was. */
	g_assert_true(axis_settings_set(settings, AXIS_CONVERSION_SETTING_ENCODER_ORDER, "nvenc, software", &error));
	g_assert_no_error(error);
	g_assert_false(axis_settings_set(settings, AXIS_CONVERSION_SETTING_ENCODER_ORDER, "cuda", &error));
	g_assert_nonnull(error);
	g_assert_null(strstr(error->message, "cuda"));
	g_clear_pointer(&now, g_free);
	now = axis_settings_get_string(settings, AXIS_CONVERSION_SETTING_ENCODER_ORDER);
	g_assert_cmpstr(now, ==, "nvenc, software");
}

static AxisMediaInfo *
film(void)
{
	AxisMediaInfo *info = axis_test_convert_info("matroska,webm");

	axis_test_convert_video(info, 0, "h264", 1920, 1080, "yuv420p", 8, "bt709", "bt709", "bt709", "tv", AXIS_HDR_SDR);
	axis_test_convert_audio(info, 1, "eac3", 6, "eng", TRUE);
	axis_test_convert_finish(info);
	return info;
}

static AxisConvertPlan *
chosen(
	const AxisProfileDefinition   *def,
	const AxisMediaInfo           *info,
	const AxisEncoderCapabilities *caps,
	const AxisConvertOptions      *options
){
	AxisConvertPlan *plan = NULL;
	AxisConvertRefusal refusal = AXIS_CONVERT_OK;

	if (!axis_convert_plan_choose(def, info, 8 * GB, caps, options, &plan, &refusal, NULL))
		g_error("no choice: %s", axis_convert_refusal_to_string(refusal));
	return plan;
}

/* Spec (conversion-execution, A plan judged by what it was made from: The
 * order of encoder families changed during a trial): the plan made again
 * for check 3 tries first the family of the encoder the worker was given,
 * whatever the order of families says now, so it is the plan given. */
static void
test_recorded_family(void)
{
	g_autoptr(AxisEncoderCapabilities) caps = axis_test_convert_caps_all();
	g_autoptr(AxisMediaInfo) info = film();
	AxisProfileDefinition def;
	AxisConvertOptions given;
	AxisConvertOptions now;

	g_assert_true(axis_profile_definition_parse(axis_profile_builtin("space_saver")->definition, -1, &def, NULL));

	/* Handed out with no order (software first), the order changed to
	 * hardware first before the checks. */
	memset(&given, 0, sizeof(given));
	given.software_preset = "medium";
	{
		g_autoptr(AxisConvertPlan) handed = chosen(&def, info, caps, &given);
		g_autoptr(AxisConvertPlan) again = NULL;
		g_autoptr(AxisConvertPlan) current = NULL;

		g_assert_cmpstr(handed->encoder->name, ==, "libx265");
		memset(&now, 0, sizeof(now));
		now.software_preset = "medium";
		g_assert_true(axis_convert_family_order_parse("nvenc, vaapi", now.family_order, &now.n_family_order, NULL));
		current = chosen(&def, info, caps, &now);
		g_assert_cmpstr(current->encoder->name, ==, "hevc_nvenc");
		axis_conversion_options_recorded("medium", 0, handed->encoder->name, &now);
		again = chosen(&def, info, caps, &now);
		g_assert_true(g_strv_equal((const gchar *const *)again->args, (const gchar *const *)handed->args));
	}
	/* Handed out hardware first, the order emptied since. */
	g_assert_true(axis_convert_family_order_parse("vaapi, nvenc", given.family_order, &given.n_family_order, NULL));
	{
		g_autoptr(AxisConvertPlan) handed = chosen(&def, info, caps, &given);
		g_autoptr(AxisConvertPlan) again = NULL;

		g_assert_cmpstr(handed->encoder->name, ==, "hevc_vaapi");
		axis_conversion_options_recorded("medium", 0, handed->encoder->name, &now);
		g_assert_cmpuint(now.n_family_order, ==, 1);
		g_assert_cmpint(now.family_order[0], ==, AXIS_ENCODER_VAAPI);
		again = chosen(&def, info, caps, &now);
		g_assert_true(g_strv_equal((const gchar *const *)again->args, (const gchar *const *)handed->args));
	}
	/* No encoder recorded, or one Axis does not know: the profile's order,
	 * as before the order was a setting. */
	axis_conversion_options_recorded("medium", 0, NULL, &now);
	g_assert_cmpuint(now.n_family_order, ==, 0);
	axis_conversion_options_recorded("medium", 0, "libaom-av1", &now);
	g_assert_cmpuint(now.n_family_order, ==, 0);
	{
		g_autoptr(AxisConvertPlan) again = chosen(&def, info, caps, &now);

		g_assert_cmpstr(again->encoder->name, ==, "libx265");
	}
	/* The rest of what was recorded is kept as before. */
	axis_conversion_options_recorded("slow", 3, "libx265", &now);
	g_assert_cmpstr(now.software_preset, ==, "slow");
	g_assert_cmpuint(now.threads, ==, 3);
	g_assert_cmpint(now.family_order[0], ==, AXIS_ENCODER_SOFTWARE);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/conversion/options/order-setting", test_order_setting);
	g_test_add_func("/conversion/options/recorded-family", test_recorded_family);
	return g_test_run();
}
