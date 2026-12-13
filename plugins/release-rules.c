/*
 * release-rules.c - refuses or prefers releases by rules of a person's own
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include <string.h>

#include "axis-plugin.h"

/* A name is searched for a pattern in at most so many steps: one like
 * (a+)+$ would otherwise never end. */
#define MATCH_LIMIT "(*LIMIT_MATCH=20000)"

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
matches(
	const gchar *pattern,
	const gchar *text
){
	g_autofree gchar *limited = g_strconcat(MATCH_LIMIT, pattern, NULL);
	g_autoptr(GRegex) regex = g_regex_new(limited, G_REGEX_CASELESS, 0, NULL);

	return regex != NULL && g_regex_match(regex, text, 0, NULL);
}

/* The first line of setting @key that fits @text, or NULL; g_free() it. */
static gchar *
first_match(
	const AxisPluginHost *host,
	const gchar          *key,
	const gchar          *text,
	gboolean              patterns
){
	g_autofree gchar *list = host->setting(host, key);
	g_auto(GStrv) lines = g_strsplit(list, "\n", -1);
	g_autofree gchar *found = NULL;
	guint i;

	for (i = 0; lines[i] != NULL && found == NULL; i++) {
		g_strstrip(lines[i]);
		if (*lines[i] == '\0')
			continue;
		if (patterns ? matches(lines[i], text) : g_ascii_strcasecmp(lines[i], text) == 0)
			found = g_strdup(lines[i]);
	}
	return g_steal_pointer(&found);
}

static gboolean
activate(
	const AxisPluginHost  *host,
	gchar                **reason
){
	static const gchar *const keys[] = { "refuse", "require", "prefer" };
	guint k;
	guint i;

	for (k = 0; k < G_N_ELEMENTS(keys); k++) {
		g_autofree gchar *list = host->setting(host, keys[k]);
		g_auto(GStrv) lines = g_strsplit(list, "\n", -1);

		for (i = 0; lines[i] != NULL; i++) {
			g_autoptr(GError) error = NULL;
			g_autoptr(GRegex) regex = NULL;

			g_strstrip(lines[i]);
			regex = g_regex_new(lines[i], G_REGEX_CASELESS, 0, &error);
			if (regex == NULL) {
				say(host, "\"%s\", line %u, is not a pattern: %s", keys[k], i + 1, error->message);
				return FALSE;
			}
		}
	}
	return TRUE;
}

static AxisPluginVerdict
deny(
	const AxisPluginHost *host,
	AxisPluginAnswer     *answer,
	const gchar          *before,
	const gchar          *what,
	const gchar          *after
){
	g_autofree gchar *text = g_strconcat(before, what, after, NULL);

	host->answer_reason(answer, text);
	return AXIS_PLUGIN_DENY;
}

static AxisPluginVerdict
decide(
	const AxisPluginHost *host,
	const AxisPluginCall *call,
	AxisPluginAnswer     *answer
){
	const gchar *name = host->field(host, call, "release");
	gint64 size = g_ascii_strtoll(host->field(host, call, "size_bytes"), NULL, 10);
	const gchar *age = host->field(host, call, "age_days");
	const gchar *seeders = host->field(host, call, "seeders");
	g_autofree gchar *refused = first_match(host, "refuse", name, TRUE);
	g_autofree gchar *group = NULL;
	g_autofree gchar *indexer = NULL;
	g_autofree gchar *require = NULL;
	g_autofree gchar *preferred = NULL;
	gint64 limit;

	if (refused != NULL)
		return deny(host, answer, "Its name fits \"", refused, "\", which the rules refuse.");
	group = first_match(host, "groups", host->field(host, call, "group"), FALSE);
	if (group != NULL)
		return deny(host, answer, "The rules refuse the group ", group, ".");
	indexer = first_match(host, "indexers", host->field(host, call, "indexer"), FALSE);
	if (indexer != NULL)
		return deny(host, answer, "The rules refuse the indexer ", indexer, ".");
	require = host->setting(host, "require");
	g_strstrip(require);
	if (*require != '\0') {
		g_autofree gchar *fits = first_match(host, "require", name, TRUE);

		if (fits == NULL)
			return deny(host, answer, "Its name has nothing that the rules require.", "", "");
	}
	/* What an indexer does not say is no reason to refuse. */
	limit = host->setting_integer(host, "max-mb");
	if (limit > 0 && size > limit * 1024 * 1024)
		return deny(host, answer, "It is larger than the rules allow.", "", "");
	limit = host->setting_integer(host, "min-mb");
	if (limit > 0 && size > 0 && size < limit * 1024 * 1024)
		return deny(host, answer, "It is smaller than the rules allow.", "", "");
	limit = host->setting_integer(host, "max-days");
	if (limit > 0 && *age != '\0' && g_ascii_strtoll(age, NULL, 10) > limit)
		return deny(host, answer, "It is older than the rules allow.", "", "");
	limit = host->setting_integer(host, "min-seeders");
	if (limit > 0 && *seeders != '\0' && g_ascii_strtoll(seeders, NULL, 10) < limit)
		return deny(host, answer, "It has fewer seeders than the rules ask for.", "", "");
	preferred = first_match(host, "prefer", name, TRUE);
	if (preferred != NULL)
		host->answer_set(answer, "rank", "1");
	return AXIS_PLUGIN_ABSTAIN;
}

static const AxisPluginSetting settings[] = {
	{ "refuse", AXIS_PLUGIN_SETTING_LINES, "Refuse names with", "One pattern (a regular expression) a line, without regard to "
	  "case.", "", 0, 0, NULL },
	{ "require", AXIS_PLUGIN_SETTING_LINES, "Take only names with", "A name must fit one of these patterns. Empty: any.", "", 0,
	  0, NULL },
	{ "prefer", AXIS_PLUGIN_SETTING_LINES, "Prefer names with", "Between two releases of the same quality, the one that fits "
	  "one of these patterns is taken.", "", 0, 0, NULL },
	{ "groups", AXIS_PLUGIN_SETTING_LINES, "Refuse release groups", "One a line.", "", 0, 0, NULL },
	{ "indexers", AXIS_PLUGIN_SETTING_LINES, "Refuse what these indexers find", "One name a line.", "", 0, 0, NULL },
	{ "min-mb", AXIS_PLUGIN_SETTING_INTEGER, "Smallest size (MiB)", "0: none.", "0", 0, 10000000, NULL },
	{ "max-mb", AXIS_PLUGIN_SETTING_INTEGER, "Largest size (MiB)", "0: none.", "0", 0, 10000000, NULL },
	{ "max-days", AXIS_PLUGIN_SETTING_INTEGER, "Oldest (days)", "0: any age.", "0", 0, 100000, NULL },
	{ "min-seeders", AXIS_PLUGIN_SETTING_INTEGER, "Fewest seeders", "Of torrents whose indexer says. 0: any.", "0", 0, 100000,
	  NULL },
	{ NULL, 0, NULL, NULL, NULL, 0, 0, NULL }
};

static const gchar *const hooks[] = { "release.judge", NULL };

AXIS_PLUGIN_DEFINE({
	AXIS_PLUGIN_HEAD, "release-rules", "Release rules", "1.0", "AGPL-3.0-or-later",
	"Refuses or prefers releases by words in their name, group, indexer, size, age and seeders. It never takes what Axis "
	"itself refuses.",
	settings, NULL, hooks, NULL, NULL, 0, activate, NULL, NULL, decide, NULL, NULL, 0, 0, 0, NULL
});
