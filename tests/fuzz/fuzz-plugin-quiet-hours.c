/*
 * fuzz-plugin-quiet-hours.c - libFuzzer target for the plugin quiet-hours
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Any hours, zone and moment: what is held back is held back for between a
 * second and a day, and what a person asked for never is.
 */

#include "../../plugins/quiet-hours.c"

#include "fuzz-plugin-host.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	AxisPluginCall call;
	AxisPluginHost host = fuzz_begin(data, size, &call);

	if (fuzz_activate(&host)) {
		AxisPluginVerdict verdict;

		call.name = size % 2 == 0 ? "grab.before" : "convert.before";
		verdict = decide(&host, &call, NULL);
		if (verdict == AXIS_PLUGIN_DELAY && (fuzz_delay < 1 || fuzz_delay > 24 * 3600))
			FAIL("held back for no time, or for more than a day");
		if (verdict == AXIS_PLUGIN_DELAY && strcmp(call.name, "grab.before") == 0 && strcmp(fuzz_value("manual"), "true") == 0)
			FAIL("a grab by hand was held back");
	}
	fuzz_end();
	return 0;
}
