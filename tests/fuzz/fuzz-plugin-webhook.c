/*
 * fuzz-plugin-webhook.c - libFuzzer target for the plugin webhook
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Any event: what is sent as JSON is one JSON value.
 */

#include "../../plugins/webhook.c"

#include <json-glib/json-glib.h>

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
		if (fuzz_sent->len > 0 && strcmp(fuzz_value("kind"), "ntfy") != 0) {
			JsonParser *parser = json_parser_new();

			if (!json_parser_load_from_data(parser, fuzz_sent->str, -1, NULL))
				FAIL("what was sent is not JSON");
			g_object_unref(parser);
		}
	}
	fuzz_end();
	return 0;
}
