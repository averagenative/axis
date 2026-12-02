/*
 * webhook.c - tells an address when something happens
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The request is made by Axis, so that its outbound binding holds.  The
 * address and the token are secrets: a Discord address is a password.
 */

#include <string.h>

#include "axis-plugin.h"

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

/* @text as a JSON string, with its quotation marks. */
static void
append_json(
	GString     *out,
	const gchar *text
){
	const gchar *p;

	g_string_append_c(out, '"');
	for (p = text; *p != '\0'; p++) {
		if (*p == '"' || *p == '\\')
			g_string_append_printf(out, "\\%c", *p);
		else if (*p == '\n')
			g_string_append(out, "\\n");
		else if ((guchar)*p < 0x20)
			g_string_append_printf(out, "\\u%04x", (guint)(guchar)*p);
		else
			g_string_append_c(out, *p);
	}
	g_string_append_c(out, '"');
}

/* "Download finished: The Lantern Keepers (2031)" and the like. */
static gchar *
sentence(
	const AxisPluginHost *host,
	const AxisPluginCall *call
){
	static const gchar *const subjects[] = {
		"title", "release", "file_path", "disk", "indexer", "client", "library", "worker", "job", "setting", "user", NULL
	};
	g_autoptr(GString) text = g_string_new(call->test ? "Test: " : "");
	const gchar *subject = "";
	const gchar *error = host->field(host, call, "error");
	g_autofree gchar *name = g_strdup(call->name);
	guint i;

	g_strdelimit(name, ".-", ' ');
	if (name[0] != '\0')
		name[0] = g_ascii_toupper(name[0]);
	g_string_append(text, name);
	for (i = 0; subjects[i] != NULL && *subject == '\0'; i++)
		subject = host->field(host, call, subjects[i]);
	if (*subject != '\0')
		g_string_append_printf(text, ": %s", subject);
	if (*host->field(host, call, "year") != '\0')
		g_string_append_printf(text, " (%s)", host->field(host, call, "year"));
	if (*error != '\0')
		g_string_append_printf(text, ". %s", error);
	/* One line, whatever a name from outside has in it. */
	{
		g_autoptr(GString) line = g_string_new(NULL);
		const gchar *p;

		for (p = text->str; *p != '\0'; p = g_utf8_next_char(p)) {
			gunichar c = g_utf8_get_char(p);
			GUnicodeType type = g_unichar_type(c);

			if (type == G_UNICODE_CONTROL || type == G_UNICODE_FORMAT || type == G_UNICODE_LINE_SEPARATOR ||
			    type == G_UNICODE_PARAGRAPH_SEPARATOR)
				g_string_append_c(line, ' ');
			else
				g_string_append_unichar(line, c);
		}
		g_string_assign(text, line->str);
	}
	if (text->len > 1500) {
		g_autofree gchar *cut = g_utf8_substring(text->str, 0, MIN(g_utf8_strlen(text->str, -1), 700));

		g_string_assign(text, cut);
	}
	return g_string_free(g_steal_pointer(&text), FALSE);
}

/* A name from outside makes no link and no heading in Axis's own message. */
static gchar *
no_markdown(const gchar *text)
{
	g_autoptr(GString) out = g_string_new(NULL);
	const gchar *p;

	for (p = text; *p != '\0'; p++) {
		if (strchr("\\*_~`|[]<>", *p) != NULL)
			g_string_append_c(out, '\\');
		g_string_append_c(out, *p);
	}
	return g_string_free(g_steal_pointer(&out), FALSE);
}

static gchar *
body_for(
	const AxisPluginHost *host,
	const AxisPluginCall *call,
	const gchar          *kind
){
	g_autofree gchar *text = sentence(host, call);
	g_autoptr(GString) out = g_string_new(NULL);

	if (strcmp(kind, "Discord") == 0) {
		g_autofree gchar *plain = no_markdown(text);


		g_string_append(out, "{\"content\":");
		append_json(out, plain);
		/* A title that says @everyone calls nobody. */
		g_string_append(out, ",\"allowed_mentions\":{\"parse\":[]},\"flags\":4}");
	} else if (strcmp(kind, "ntfy") == 0) {
		g_string_append(out, text);
	} else if (strcmp(kind, "Gotify") == 0) {
		g_string_append(out, "{\"title\":\"Axis\",\"message\":");
		append_json(out, text);
		g_string_append_c(out, '}');
	} else {
		g_autofree gchar *json = host->call_json(host, call);

		g_string_append(out, json);
	}
	return g_string_free(g_steal_pointer(&out), FALSE);
}

static gboolean
activate(
	const AxisPluginHost  *host,
	gchar                **reason
){
	g_autofree gchar *url = host->setting(host, "url");
	gboolean ok = g_str_has_prefix(url, "https://") || g_str_has_prefix(url, "http://") || *url == '\0';

	if (!ok)
		host->reason(host, "The address must begin with https:// or http://.");
	return ok;
}

static gboolean
event(
	const AxisPluginHost  *host,
	const AxisPluginCall  *call,
	gchar                **reason
){
	g_autofree gchar *url = host->setting(host, "url");
	g_autofree gchar *events = host->setting(host, "events");
	g_autofree gchar *kind = host->setting(host, "kind");
	g_autofree gchar *token = host->setting(host, "token");
	g_autofree gchar *header = host->setting(host, "header");
	gboolean ok = TRUE;

	if (*url == '\0') {
		if (call->test)
			host->reason(host, "No address is set.");
	} else if (call->test || has_line(events, call->name)) {
		g_autofree gchar *body = body_for(host, call, kind);
		g_autofree gchar *problem = NULL;
		AxisPluginRequest request;
		guint status;

		AXIS_PLUGIN_INIT(request);
		request.method = "POST";
		request.url = url;
		request.content_type = strcmp(kind, "ntfy") == 0 ? "text/plain" : "application/json";
		request.body = body;
		if (*token != '\0') {
			request.auth_header = *header != '\0' ? header : "Authorization";
			request.auth_value = token;
		}
		request.timeout_s = (guint)host->setting_integer(host, "timeout");
		status = host->http(host, &request, NULL, &problem);
		ok = status >= 200 && status < 300;
		if (problem != NULL)
			host->reason(host, problem);
		else
			say(host, "The server answered %u.", status);
		/* It will not take it later either: not worth an hour of trying. */
		if (!ok && (status == 400 || status == 401 || status == 403 || status == 404 || status == 410))
			ok = !call->test;
	}
	return ok;
}

static const AxisPluginSetting settings[] = {
	{ "kind", AXIS_PLUGIN_SETTING_CHOICE, "What is at the address", "JSON sends the whole event, as docs/PLUGIN-EVENTS.md "
	  "describes it.", "JSON", 0, 0, "JSON|Discord|ntfy|Gotify" },
	{ "url", AXIS_PLUGIN_SETTING_SECRET, "Address", "Kept like a password, because a Discord address is one. For ntfy, the "
	  "address of the topic; for Gotify, the one that ends in /message.", NULL, 0, 0, NULL },
	{ "token", AXIS_PLUGIN_SETTING_SECRET, "Token", "Sent in a header, when there is one. For ntfy, \"Bearer \" and the token; "
	  "for Gotify, the application's token.", NULL, 0, 0, NULL },
	{ "header", AXIS_PLUGIN_SETTING_TEXT, "Header the token is sent in", "Empty: Authorization. For Gotify: X-Gotify-Key.", "",
	  0, 0, NULL },
	{ "timeout", AXIS_PLUGIN_SETTING_INTEGER, "Seconds it may take", NULL, "15", 1, 25, NULL },
	{ "events", AXIS_PLUGIN_SETTING_EVENTS, "Events", NULL, "", 0, 0, NULL },
	{ NULL, 0, NULL, NULL, NULL, 0, 0, NULL }
};

static const gchar *const events[] = { "*", "download.progress", NULL };

AXIS_PLUGIN_DEFINE({
	AXIS_PLUGIN_HEAD, "webhook", "Webhook notifier", "1.0", "AGPL-3.0-or-later",
	"Tells an address when something happens: Discord, ntfy, Gotify, or a server of yours that takes JSON.",
	settings, events, NULL, NULL, NULL, 0, activate, NULL, event, NULL, NULL, NULL, 40, 0, 2
});
