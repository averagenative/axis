/*
 * crash.c - a plugin that goes wrong on purpose
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * For trying what Axis does with one: switch it on, choose how it goes
 * wrong, and press Test.  Axis disables it and goes on.  Not for an Axis
 * that matters to you.
 */

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "axis-plugin.h"

static gboolean
event(
	const AxisPluginHost  *host,
	const AxisPluginCall  *call,
	gchar                **reason
){
	g_autofree gchar *how = host->setting(host, "how");

	if (strcmp(how, "Address") == 0)
		*(volatile gint *)8 = 1;
	else if (strcmp(how, "Abort") == 0)
		abort();
	else if (strcmp(how, "Endless") == 0)
		for (;;)
			sleep(1);
	host->reason(host, "it was told to fail");
	return FALSE;
}

static const AxisPluginSetting settings[] = {
	{ "how", AXIS_PLUGIN_SETTING_CHOICE, "How it goes wrong", NULL, "Fail", 0, 0, "Fail|Address|Abort|Endless" },
	{ NULL, 0, NULL, NULL, NULL, 0, 0, NULL }
};

static const gchar *const events[] = { "download.finished", NULL };

AXIS_PLUGIN_DEFINE({
	AXIS_PLUGIN_HEAD,
	"crash", "Crash", "1.0", "AGPL-3.0-or-later",
	"Goes wrong on purpose, to show what Axis does with a plugin that does.",
	settings, events, NULL, NULL, NULL, 0,
	NULL, NULL, event, NULL, NULL, NULL, 5, 0, 0, NULL
});
