/*
 * run-scripts.c - runs a script when something happens, or to decide
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A rule is an event, what it must be about, and a script of the scripts
 * folder.  What the script is told comes in its environment (AXIS_...), never
 * in its command line.  docs/25-run-scripts-on-events.md shows how to use it.
 */

#include <string.h>

#include "axis-plugin.h"

#define RULES 4

/* What the rules of one event have together, in seconds. */
#ifndef RULES_S
#define RULES_S 3600
#endif

/* Whether @text is one of the lines of @list, without regard to case; an
 * empty list is everything. */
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
listed(
	const gchar *list,
	const gchar *text
){
	g_auto(GStrv) lines = g_strsplit(list, "\n", -1);
	gboolean any = FALSE;
	gboolean found = FALSE;
	guint i;

	for (i = 0; lines[i] != NULL; i++) {
		g_strstrip(lines[i]);
		if (*lines[i] == '\0')
			continue;
		any = TRUE;
		if (g_ascii_strcasecmp(lines[i], text) == 0)
			found = TRUE;
	}
	return found || !any;
}

static gboolean
has_line(
	const gchar *list,
	const gchar *text
){
	g_auto(GStrv) lines = g_strsplit(list, "\n", -1);
	gboolean found = FALSE;
	guint i;

	for (i = 0; lines[i] != NULL; i++)
		found = found || strcmp(g_strstrip(lines[i]), text) == 0;
	return found;
}

static gchar *
get(
	const AxisPluginHost *host,
	const gchar          *prefix,
	const gchar          *name
){
	g_autofree gchar *key = g_strconcat(prefix, "-", name, NULL);

	return host->setting(host, key);
}

static gboolean
fits(
	const AxisPluginHost *host,
	const AxisPluginCall *call,
	const gchar          *prefix
){
	static const gchar *const fields[] = { "library", "quality", "client" };
	g_autofree gchar *title = get(host, prefix, "title");
	gboolean ok = TRUE;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(fields) && ok; i++) {
		g_autofree gchar *list = get(host, prefix, fields[i]);

		/* A made-up event fits: what is tested is the script. */
		ok = call->test || listed(list, host->field(host, call, fields[i]));
	}
	if (ok && *title != '\0' && !call->test) {
		g_autofree gchar *want = g_utf8_casefold(title, -1);
		g_autofree gchar *have = g_utf8_casefold(host->field(host, call, "title"), -1);

		ok = strstr(have, want) != NULL;
	}
	return ok;
}

/* Runs the rule's script.  The arguments are the setting's words, each as it
 * stands: no shell reads them. */
static gboolean
run(
	const AxisPluginHost   *host,
	const AxisPluginCall   *call,
	const gchar            *prefix,
	gint64                  until,
	AxisPluginScriptResult *result
){
	g_autofree gchar *script = get(host, prefix, "script");
	g_autofree gchar *words = get(host, prefix, "arguments");
	g_autofree gchar *timeout = get(host, prefix, "timeout");
	g_auto(GStrv) arguments = NULL;
	gint64 left = (until - g_get_monotonic_time()) / G_USEC_PER_SEC;
	g_autofree gchar *sandbox = NULL;
	g_autofree gchar *folders = NULL;
	g_auto(GStrv) folder_list = NULL;
	AxisPluginScript spec;
	gboolean ok;

	if (*words != '\0' && !g_shell_parse_argv(words, NULL, &arguments, NULL))
		arguments = NULL;
	AXIS_PLUGIN_INIT(spec);
	spec.script = script;
	spec.arguments = (const gchar *const *)arguments;
	spec.timeout_s = (guint)g_ascii_strtoull(timeout, NULL, 10);
	/* All rules of an event together have the time one may have: Axis takes a
	 * plugin that does not come back for one that hangs. */
	if (left < 1) {
		result->problem = g_strdup("no time was left for it after the rules before it");
		result->exit_status = -1;
		return FALSE;
	}
	spec.timeout_s = (guint)MIN((gint64)spec.timeout_s, left);
	spec.call = call;
	sandbox = host->setting(host, "sandbox");
	spec.unconfined = strcmp(sandbox, "unconfined") == 0;
	folders = host->setting(host, "folders");
	folder_list = g_strsplit(folders, "\n", -1);
	spec.folders = (const gchar *const *)folder_list;
	ok = host->run_script(host, &spec, result);
	return ok;
}

static void
result_clear(AxisPluginScriptResult *result)
{
	g_free(result->output);
	g_free(result->first_line);
	g_free(result->problem);
	memset(result, 0, sizeof(*result));
}

static gboolean
activate(
	const AxisPluginHost  *host,
	gchar                **reason
){
	gchar prefix[16];
	guint i;

	for (i = 1; i <= RULES + 1; i++) {
		g_autofree gchar *words = NULL;
		g_auto(GStrv) arguments = NULL;
		g_autoptr(GError) error = NULL;

		if (i <= RULES)
			g_snprintf(prefix, sizeof(prefix), "rule%u", i);
		else
			g_strlcpy(prefix, "gate", sizeof(prefix));
		words = get(host, prefix, "arguments");
		/* The decision script's, only when it decides something. */
		if (i > RULES) {
			g_autofree gchar *script = host->setting(host, "gate-script");
			g_autofree gchar *hooks = host->setting(host, "gate-hooks");

			if (*g_strstrip(hooks) != '\0' && *script == '\0') {
				say(host, "Decisions are named for a script, and no decision script is chosen.");
				return FALSE;
			}
			if (*script == '\0')
				continue;
		}
		if (*words != '\0' && !g_shell_parse_argv(words, NULL, &arguments, &error)) {
			say(host, "The arguments of %s are not complete: a quotation mark is open.",
				i <= RULES ? prefix : "the decision script");
			return FALSE;
		}
	}
	return TRUE;
}

static gboolean
event(
	const AxisPluginHost  *host,
	const AxisPluginCall  *call,
	gchar                **reason
){
	gint64 until = g_get_monotonic_time() + (gint64)RULES_S * G_USEC_PER_SEC;
	g_autoptr(GString) said = g_string_new(NULL);
	gboolean ok = TRUE;
	guint ran = 0;
	guint i;

	for (i = 1; i <= RULES; i++) {
		gchar prefix[16];
		g_autofree gchar *events = NULL;
		g_autofree gchar *script = NULL;
		g_autofree gchar *again = NULL;
		g_autofree gchar *done_key = NULL;
		g_autofree gchar *done = NULL;

		g_snprintf(prefix, sizeof(prefix), "rule%u", i);
		events = get(host, prefix, "events");
		script = get(host, prefix, "script");
		again = get(host, prefix, "retry");
		done_key = g_strdup_printf("done-%u-%s", i, call->id);
		/* At a second try, the rules that were done are not done again.  A
		 * key for each: events are told side by side. */
		if (!call->test && call->attempt > 1)
			done = host->data_get(host, done_key);
		if (*script != '\0' && has_line(events, call->name) && fits(host, call, prefix) &&
		    done == NULL) {
			AxisPluginScriptResult result;
			gboolean rule_ok;

			AXIS_PLUGIN_INIT(result);
			rule_ok = run(host, call, prefix, until, &result) && result.exit_status == 0;
			if (said->len > 0)
				g_string_append(said, "; ");
			if (result.problem != NULL)
				g_string_append_printf(said, "%s: %s", script, result.problem);
			else
				g_string_append_printf(said, "%s: exit status %d%s%s", script, result.exit_status,
					result.first_line != NULL && *result.first_line != '\0' ? ", " : "",
					result.first_line != NULL ? result.first_line : "");
			ran++;
			if (!rule_ok && strcmp(again, "true") == 0) {
				ok = FALSE;
			} else if (!call->test) {
				host->data_set(host, done_key, "yes");
			}
			result_clear(&result);
		}
	}
	/* It is not told again. */
	for (i = 1; i <= RULES && !call->test && (ok || call->attempt >= 6); i++) {
		g_autofree gchar *done_key = g_strdup_printf("done-%u-%s", i, call->id);

		host->data_set(host, done_key, NULL);
	}
	if (ran == 0 && call->test)
		g_string_append(said, "No rule is for this event, or the rule has no script.");
	if (said->len > 0)
		host->reason(host, said->str);
	return ok;
}

/* Exit status 0: no objection.  10: no, and why is the first line it wrote.
 * 11: later, and the first line is in how many seconds.  20: approve, for
 * request.decide alone.  Anything else is no answer, which faults nothing:
 * Axis does what it does when a plugin cannot answer. */
static AxisPluginVerdict
decide(
	const AxisPluginHost *host,
	const AxisPluginCall *call,
	AxisPluginAnswer     *answer
){
	g_autofree gchar *script = host->setting(host, "gate-script");
	g_autofree gchar *hooks = host->setting(host, "gate-hooks");
	AxisPluginVerdict verdict = AXIS_PLUGIN_ABSTAIN;

	if (*script != '\0' && has_line(hooks, call->name)) {
		AxisPluginScriptResult result;

		AXIS_PLUGIN_INIT(result);
		if (!run(host, call, "gate", g_get_monotonic_time() + 20 * G_USEC_PER_SEC + G_USEC_PER_SEC, &result)) {
			verdict = AXIS_PLUGIN_CANNOT_SAY;
		} else if (result.exit_status == 10) {
			host->answer_reason(answer, result.first_line);
			verdict = AXIS_PLUGIN_DENY;
		} else if (result.exit_status == 11) {
			host->answer_delay(answer, (guint)g_ascii_strtoull(result.first_line, NULL, 10));
			host->answer_reason(answer, "The decision script says later.");
			verdict = AXIS_PLUGIN_DELAY;
		} else if (result.exit_status == 0) {
			/* No opinion: what Axis would do anyway. */
			verdict = AXIS_PLUGIN_ABSTAIN;
		} else if (result.exit_status == 20) {
			/* Approve: only request.decide takes it; elsewhere no objection. */
			verdict = strcmp(call->name, "request.decide") == 0 ? AXIS_PLUGIN_APPROVE : AXIS_PLUGIN_ABSTAIN;
		} else {
			verdict = AXIS_PLUGIN_CANNOT_SAY;
		}
		result_clear(&result);
	}
	return verdict;
}

#define RULE(n) \
	{ "rule" #n "-events", AXIS_PLUGIN_SETTING_EVENTS, "Rule " #n ": when", NULL, "", 0, 0, NULL }, \
	{ "rule" #n "-script", AXIS_PLUGIN_SETTING_SCRIPT, "Rule " #n ": script", "A file of the folder \"scripts\" in the " \
	  "plugin folder. It is run by bash.", "", 0, 0, NULL }, \
	{ "rule" #n "-arguments", AXIS_PLUGIN_SETTING_TEXT, "Rule " #n ": arguments", "Words given to the script. Quotation " \
	  "marks keep words together; nothing else in them is special.", "", 0, 0, NULL }, \
	{ "rule" #n "-library", AXIS_PLUGIN_SETTING_LINES, "Rule " #n ": only these library folders", "One name a line. Empty: " \
	  "all.", "", 0, 0, NULL }, \
	{ "rule" #n "-title", AXIS_PLUGIN_SETTING_TEXT, "Rule " #n ": only titles with", "A part of the title. Empty: all.", "", \
	  0, 0, NULL }, \
	{ "rule" #n "-quality", AXIS_PLUGIN_SETTING_LINES, "Rule " #n ": only these qualities", "As web_2160p or bluray_1080p, " \
	  "one a line. Empty: all.", "", 0, 0, NULL }, \
	{ "rule" #n "-client", AXIS_PLUGIN_SETTING_LINES, "Rule " #n ": only these download clients", "One name a line. Empty: " \
	  "all.", "", 0, 0, NULL }, \
	{ "rule" #n "-timeout", AXIS_PLUGIN_SETTING_INTEGER, "Rule " #n ": seconds it may take", "It is killed after that.", \
	  "300", 1, 3600, NULL }, \
	{ "rule" #n "-retry", AXIS_PLUGIN_SETTING_BOOLEAN, "Rule " #n ": run it again when it fails", "Up to six times, with " \
	  "longer and longer waits. The event's id (AXIS_EVENT_ID) stays the same.", "false", 0, 0, NULL }

static const AxisPluginSetting settings[] = {
	RULE(1), RULE(2), RULE(3), RULE(4),
	{ "gate-hooks", AXIS_PLUGIN_SETTING_HOOKS, "Decisions to ask a script for", "One a line, such as purge.before. "
	  "docs/PLUGIN-EVENTS.md lists them. Axis asks this plugin at these alone, and holds these alone when it cannot "
	  "answer. Empty: none.", "", 0, 0, NULL },
	{ "gate-script", AXIS_PLUGIN_SETTING_SCRIPT, "Decision script", "Exit status 0: no objection. 10: no, and the first line it "
	  "writes says why. 11: later, and the first line is in how many seconds. 20, for request.decide only: approve "
	  "(when the requests' settings let plugins approve). Anything else: it could not say.", "", 0, 0, NULL },
	{ "gate-arguments", AXIS_PLUGIN_SETTING_TEXT, "Decision script: arguments", NULL, "", 0, 0, NULL },
	{ "gate-timeout", AXIS_PLUGIN_SETTING_INTEGER, "Decision script: seconds it may take", "Axis waits for it.", "5", 1, 20,
	  NULL },
	{ "sandbox", AXIS_PLUGIN_SETTING_CHOICE, "Sandbox", "confined: a script writes its own home folder and the folders "
	  "below, reads the system's files, and uses the network; it cannot read the media, Axis's data or its keys, "
	  "where the kernel has Landlock (System, Health, Helper programs says; without it a script reads and writes "
	  "what Axis's user may). unconfined: it may do whatever Axis's user may, the media and Axis's data among them; "
	  "only where AXIS_PLUGINS_SCRIPTS_UNCONFINED is true.", "confined", 0, 0,
	  "confined|unconfined" },
	{ "folders", AXIS_PLUGIN_SETTING_LINES, "Folders scripts may write", "Absolute paths, one a line, as Axis sees "
	  "them. Only when confined.", "", 0, 0, NULL },
	{ NULL, 0, NULL, NULL, NULL, 0, 0, NULL }
};

static const gchar *const events[] = { "*", "download.progress", NULL };
static const gchar *const hooks[] = {
	"convert.before", "grab.before", "import.decide", "purge.before", "release.judge", "replace.before", "request.decide",
	"search.sources", NULL
};

AXIS_PLUGIN_DEFINE({
	AXIS_PLUGIN_HEAD, "run-scripts", "Run scripts", "1.0", "AGPL-3.0-or-later",
	"Runs a script of yours when something happens (a download finished, a conversion failed and the like), or to decide "
	"whether something may.",
	settings, events, hooks, NULL, NULL, 0, activate, NULL, event, decide, NULL, NULL, 3700, 25, 4, NULL
});
