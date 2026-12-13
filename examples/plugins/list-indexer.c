/*
 * list-indexer.c - an indexer whose releases are a list on its page
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Each line of the setting is a name and a magnet link with a space between
 * them.  A real one would ask a site with host->http() instead.
 */

#include <string.h>

#include "axis-plugin.h"

/* Whether every word of @query is in @name. */
static gboolean
matches(
	const gchar *name,
	const gchar *query
){
	g_autofree gchar *folded = g_utf8_casefold(name, -1);
	g_autofree gchar *wanted = g_utf8_casefold(query, -1);
	g_auto(GStrv) words = g_strsplit(wanted, " ", -1);
	gboolean all = TRUE;
	guint i;

	for (i = 0; words[i] != NULL && all; i++)
		all = strstr(folded, words[i]) != NULL;
	return all;
}

static gboolean
provide(
	const AxisPluginHost *host,
	const AxisPluginCall *call,
	AxisPluginAnswer     *answer
){
	g_autofree gchar *list = NULL;
	g_auto(GStrv) lines = NULL;
	guint i;

	if (strcmp(call->name, "test") == 0) {
		host->answer_set(answer, "version", "1.0");
		return TRUE;
	}
	/* A magnet link needs no fetching: search is all there is. */
	if (strcmp(call->name, "search") != 0) {
		host->answer_reason(answer, "this indexer has no files");
		return FALSE;
	}
	list = host->setting(host, "releases");
	lines = g_strsplit(list, "\n", -1);
	for (i = 0; lines[i] != NULL; i++) {
		g_auto(GStrv) parts = g_strsplit(g_strstrip(lines[i]), " ", 2);

		if (parts[0] != NULL && parts[1] != NULL && matches(parts[0], host->field(host, call, "query"))) {
			host->answer_row(answer);
			host->answer_set(answer, "name", parts[0]);
			host->answer_set(answer, "link", parts[1]);
		}
	}
	return TRUE;
}

static const AxisPluginSetting settings[] = {
	{ "releases", AXIS_PLUGIN_SETTING_LINES, "Releases", "One a line: a name, a space, and a magnet link.", "", 0, 0, NULL },
	{ NULL, 0, NULL, NULL, NULL, 0, 0, NULL }
};

static const AxisPluginProvider providers[] = {
	{ "indexer", "listindexer", "A list", "torrent", "Any address: nothing is sent to it.", "Key (not used)" },
	{ NULL, NULL, NULL, NULL, NULL, NULL }
};

AXIS_PLUGIN_DEFINE({
	AXIS_PLUGIN_HEAD,
	"list-indexer", "List indexer", "1.0", "AGPL-3.0-or-later",
	"An indexer whose releases are a list that you write.",
	settings, NULL, NULL, NULL, NULL, 0,
	NULL, NULL, NULL, NULL, providers, provide, 0, 0, 0, NULL
});
