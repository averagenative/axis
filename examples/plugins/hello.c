/*
 * hello.c - the smallest plugin worth having
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * It writes a line to Axis's log when a download has finished, with a
 * greeting that is set on its page.
 */

#include "axis-plugin.h"

static gboolean
event(
	const AxisPluginHost  *host,
	const AxisPluginCall  *call,
	gchar                **reason
){
	g_autofree gchar *greeting = host->setting(host, "greeting");
	g_autofree gchar *line = g_strdup_printf("%s: %s", greeting, host->field(host, call, "release"));

	host->log(host, G_LOG_LEVEL_MESSAGE, line);
	return TRUE;
}

static const AxisPluginSetting settings[] = {
	{ "greeting", AXIS_PLUGIN_SETTING_TEXT, "Greeting", "What the line in the log begins with.", "Hello", 0, 0, NULL },
	{ NULL, 0, NULL, NULL, NULL, 0, 0, NULL }
};

static const gchar *const events[] = { "download.finished", NULL };

AXIS_PLUGIN_DEFINE({
	AXIS_PLUGIN_HEAD,
	"hello", "Hello", "1.0", "AGPL-3.0-or-later",
	"Greets every download that has finished, in the log.",
	settings, events, NULL, NULL, NULL, 0,
	NULL, NULL, event, NULL, NULL, NULL, 0, 0, 0, NULL
});
