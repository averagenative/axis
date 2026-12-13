/*
 * keep-list.c - files that are never replaced, converted or deleted
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include <string.h>

#include "axis-plugin.h"

/* Whether @path is @folder or lies in it: /media/film does not hold
 * /media/films. */
/* Why it cannot go on, for Axis to show (host->reason() copies it). */
static void G_GNUC_PRINTF(2, 3)
say(
	const AxisPluginHost *host,
	const gchar          *format,
	...
){
	g_autofree gchar *text = NULL;
	va_list args;

	va_start(args, format);
	text = g_strdup_vprintf(format, args);
	va_end(args);
	host->reason(host, text);
}

static gboolean
lies_in(
	const gchar *path,
	const gchar *folder
){
	gsize length = strlen(folder);

	while (length > 1 && folder[length - 1] == '/')
		length--;
	if (strncmp(path, folder, length) != 0)
		return FALSE;
	return path[length] == '\0' || path[length] == '/' || (length == 1 && folder[0] == '/');
}

/* Without regard to case, and to how an accent is written. */
static gchar *
folded(const gchar *text)
{
	g_autofree gchar *valid = g_utf8_make_valid(text, -1);
	g_autofree gchar *whole = g_utf8_normalize(valid, -1, G_NORMALIZE_NFC);

	return g_utf8_casefold(whole != NULL ? whole : valid, -1);
}

static gchar *
kept_by(
	const AxisPluginHost *host,
	const AxisPluginCall *call
){
	g_autofree gchar *paths = host->setting(host, "paths");
	g_autofree gchar *titles = host->setting(host, "titles");
	g_auto(GStrv) lines = g_strsplit(paths, "\n", -1);
	g_auto(GStrv) wanted = g_strsplit(titles, "\n", -1);
	const gchar *path = host->field(host, call, "file_path");
	g_autofree gchar *found = NULL;
	guint i;

	for (i = 0; lines[i] != NULL && found == NULL; i++) {
		g_strstrip(lines[i]);
		if (*lines[i] != '\0' && lies_in(path, lines[i]))
			found = g_strdup(lines[i]);
	}
	for (i = 0; wanted[i] != NULL && found == NULL; i++) {
		g_autofree gchar *want = NULL;
		g_autofree gchar *title = NULL;
		g_autofree gchar *file = NULL;

		g_strstrip(wanted[i]);
		if (*wanted[i] == '\0')
			continue;
		want = folded(wanted[i]);
		title = folded(host->field(host, call, "title"));
		file = folded(path);
		/* By its path too: not everything that is deleted has a title. */
		if (strstr(title, want) != NULL || strstr(file, want) != NULL)
			found = g_strdup(wanted[i]);
	}
	return g_steal_pointer(&found);
}

static gboolean
activate(
	const AxisPluginHost  *host,
	gchar                **reason
){
	g_autofree gchar *paths = host->setting(host, "paths");
	g_auto(GStrv) lines = g_strsplit(paths, "\n", -1);
	guint i;

	for (i = 0; lines[i] != NULL; i++) {
		g_strstrip(lines[i]);
		if (*lines[i] != '\0' && lines[i][0] != '/') {
			say(host, "Line %u of the folders is not a path that begins with /.", i + 1);
			return FALSE;
		}
	}
	return TRUE;
}

static AxisPluginVerdict
decide(
	const AxisPluginHost *host,
	const AxisPluginCall *call,
	AxisPluginAnswer     *answer
){
	g_autofree gchar *line = NULL;
	g_autofree gchar *text = NULL;

	if (!host->setting_boolean(host, strcmp(call->name, "convert.before") == 0 ? "convert" :
	        strcmp(call->name, "purge.before") == 0 ? "purge" : "replace"))
		return AXIS_PLUGIN_ABSTAIN;
	line = kept_by(host, call);
	if (line == NULL)
		return AXIS_PLUGIN_ABSTAIN;
	text = g_strdup_printf("It is on the keep list (%s).", line);
	host->answer_reason(answer, text);
	return AXIS_PLUGIN_DENY;
}

static const AxisPluginSetting settings[] = {
	{ "paths", AXIS_PLUGIN_SETTING_LINES, "Files and folders to keep", "One full path a line, as Axis sees it.", "", 0, 0, NULL },
	{ "titles", AXIS_PLUGIN_SETTING_LINES, "Titles to keep", "One a line: a part of the title or of the file's path.", "", 0, 0,
	  NULL },
	{ "replace", AXIS_PLUGIN_SETTING_BOOLEAN, "Never replaced by another file", NULL, "true", 0, 0, NULL },
	{ "convert", AXIS_PLUGIN_SETTING_BOOLEAN, "Never converted", NULL, "true", 0, 0, NULL },
	{ "purge", AXIS_PLUGIN_SETTING_BOOLEAN, "Never deleted from the recycle folder", NULL, "true", 0, 0, NULL },
	{ NULL, 0, NULL, NULL, NULL, 0, 0, NULL }
};

static const gchar *const hooks[] = { "convert.before", "purge.before", "replace.before", NULL };

AXIS_PLUGIN_DEFINE({
	AXIS_PLUGIN_HEAD, "keep-list", "Keep list", "1.0", "AGPL-3.0-or-later",
	"Keeps files and titles from being replaced, converted, or deleted from the recycle folder.",
	settings, NULL, hooks, NULL, NULL, -10, activate, NULL, NULL, decide, NULL, NULL, 0, 0, 0, NULL
});
