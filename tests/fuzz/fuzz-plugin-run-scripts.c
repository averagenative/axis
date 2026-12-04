/*
 * fuzz-plugin-run-scripts.c - libFuzzer target for the plugin run-scripts
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Any rules, arguments and answers: exit status 10 is a no, 11 a delay, 20 an
 * approval for request.decide alone, 0 no objection, and nothing else is
 * taken for an answer.
 */

#include "../../plugins/run-scripts.c"

#include "fuzz-plugin-host.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	AxisPluginCall call;
	AxisPluginHost host = fuzz_begin(data, size, &call);

	if (fuzz_activate(&host)) {
		gchar *reason = NULL;

		(void)event(&host, &call, &reason);
		g_free(reason);
		if (*fuzz_value("gate-script") != '\0' && has_line(fuzz_value("gate-hooks"), call.name)) {
			AxisPluginVerdict verdict = decide(&host, &call, NULL);
			/* The status the script was given, read the same way. */
			gint status = fuzz_exit_status();

			/* 0: no objection; 20: approve, for request.decide alone. */
			if (verdict != (status == 0 ? AXIS_PLUGIN_ABSTAIN : status == 10 ? AXIS_PLUGIN_DENY : status == 11 ?
			    AXIS_PLUGIN_DELAY : status == 20 ? (strcmp(call.name, "request.decide") == 0 ? AXIS_PLUGIN_APPROVE :
			    AXIS_PLUGIN_ABSTAIN) : AXIS_PLUGIN_CANNOT_SAY))
				FAIL("another answer than the script's");
		}
	}
	fuzz_end();
	return 0;
}
