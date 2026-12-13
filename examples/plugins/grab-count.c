/*
 * grab-count.c - counts grabs, and shows the count on the dashboard
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Events are delivered at least once.  The id of the last one that was
 * counted is kept beside the count, so that one delivered again is not
 * counted again (one event at a time: "parallel" below is 1).
 */

#include <string.h>

#include "axis-plugin.h"

static gboolean
event(
	const AxisPluginHost  *host,
	const AxisPluginCall  *call,
	gchar                **reason
){
	g_autofree gchar *kept = host->data_get(host, "count");
	g_auto(GStrv) parts = g_strsplit(kept != NULL ? kept : "0 -", " ", 2);
	gboolean again = g_strcmp0(parts[1], call->id) == 0;
	gboolean ok = TRUE;

	if (!again && !call->test) {
		g_autofree gchar *next = g_strdup_printf("%" G_GINT64_FORMAT " %s", g_ascii_strtoll(parts[0], NULL, 10) + 1, call->id);

		ok = host->data_set(host, "count", next);
		if (!ok)
			host->reason(host, "the count could not be kept");
	}
	return ok;
}

static AxisPluginVerdict
decide(
	const AxisPluginHost *host,
	const AxisPluginCall *call,
	AxisPluginAnswer     *answer
){
	g_autofree gchar *kept = host->data_get(host, "count");

	if (kept != NULL && strchr(kept, ' ') != NULL)
		*strchr(kept, ' ') = '\0';
	host->answer_block(answer, "fact", "Releases grabbed", kept != NULL ? kept : "0");
	host->answer_block(answer, "link", "Downloads", "/downloads");
	return AXIS_PLUGIN_ABSTAIN;
}

static const gchar *const events[] = { "grab.sent", NULL };
static const gchar *const hooks[] = { "page.block", NULL };

AXIS_PLUGIN_DEFINE({
	AXIS_PLUGIN_HEAD,
	"grab-count", "Grab count", "1.0", "AGPL-3.0-or-later",
	"Counts the releases that were grabbed, on the dashboard.",
	NULL, events, hooks, NULL, NULL, 0,
	NULL, NULL, event, decide, NULL, NULL, 0, 0, 1, NULL
});
