/*
 * fuzz-plugin-release-rules.c - libFuzzer target for the plugin release-rules
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Any patterns and any name: it ends, in bounded time, and what it answers is
 * a verdict it may give.
 */

#include "../../plugins/release-rules.c"

#include "fuzz-plugin-host.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	AxisPluginCall call;
	AxisPluginHost host = fuzz_begin(data, size, &call);

	if (fuzz_activate(&host)) {
		AxisPluginVerdict verdict = decide(&host, &call, NULL);

		if (verdict != AXIS_PLUGIN_ABSTAIN && verdict != AXIS_PLUGIN_DENY)
			FAIL("a verdict it does not give");
	}
	fuzz_end();
	return 0;
}
