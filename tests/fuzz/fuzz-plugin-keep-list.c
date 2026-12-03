/*
 * fuzz-plugin-keep-list.c - libFuzzer target for the plugin keep-list
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Any folders and titles: a file in a folder of the list is never let go.
 */

#include "../../plugins/keep-list.c"

#include "fuzz-plugin-host.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	AxisPluginCall call;
	AxisPluginHost host = fuzz_begin(data, size, &call);

	if (fuzz_activate(&host)) {
		gchar **lines = g_strsplit(fuzz_value("paths"), "\n", -1);
		AxisPluginVerdict verdict = decide(&host, &call, NULL);
		guint i;

		for (i = 0; lines[i] != NULL; i++) {
			gchar *below = g_strconcat(g_strstrip(lines[i]), "/x", NULL);

			if (*lines[i] != '\0' && strcmp(fuzz_value("file_path"), below) == 0 && verdict != AXIS_PLUGIN_DENY)
				FAIL("a kept file was let go");
			g_free(below);
		}
		g_strfreev(lines);
	}
	fuzz_end();
	return 0;
}
