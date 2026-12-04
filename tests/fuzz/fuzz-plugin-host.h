/*
 * fuzz-plugin-host.h - a host for one of Axis's own plugins, made of the input
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input is "key=value" records ended by a NUL or by 0x1e.  A key that the
 * plugin has a setting of is that setting; any other is a field of the call;
 * "~call", "~status", "~said" and "~reply" are the call's name and what a
 * script and an address answer with.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define FAIL(why) do { fprintf(stderr, "fuzz-plugin: %s\n", why); abort(); } while (0)

static GHashTable *fuzz_values;
static GString *fuzz_sent;
static guint fuzz_delay;

static const gchar *
fuzz_value(const gchar *key)
{
	const gchar *value = g_hash_table_lookup(fuzz_values, key);

	return value != NULL ? value : "";
}

static const gchar *
fuzz_field(const AxisPluginHost *host, const AxisPluginCall *call, const gchar *name)
{
	return fuzz_value(name);
}

static const AxisPluginSetting *
fuzz_setting_info(const gchar *key)
{
	const AxisPluginSetting *s;

	for (s = axis_plugin.settings; s != NULL && s->key != NULL; s++) {
		if (strcmp(s->key, key) == 0)
			return s;
	}
	FAIL("a setting that is not declared was read");
	return NULL;
}

static gchar *
fuzz_setting(const AxisPluginHost *host, const gchar *key)
{
	const AxisPluginSetting *s = fuzz_setting_info(key);
	const gchar *value = g_hash_table_lookup(fuzz_values, key);

	return g_strdup(value != NULL ? value : s->default_value != NULL ? s->default_value : "");
}

static gboolean
fuzz_boolean(const AxisPluginHost *host, const gchar *key)
{
	(void)fuzz_setting_info(key);
	return strcmp(fuzz_value(key), "false") != 0;
}

/* Axis keeps a number within the setting's bounds. */
static gint64
fuzz_integer(const AxisPluginHost *host, const gchar *key)
{
	const AxisPluginSetting *s = fuzz_setting_info(key);
	gint64 n = g_ascii_strtoll(fuzz_value(key), NULL, 10);

	return s->maximum > s->minimum ? CLAMP(n, s->minimum, s->maximum) : n;
}

static gchar *
fuzz_json(const AxisPluginHost *host, const AxisPluginCall *call)
{
	return g_strdup("{}");
}

static void
fuzz_log(const AxisPluginHost *host, GLogLevelFlags level, const gchar *text)
{
	if (text == NULL)
		FAIL("no text to log");
}

static gchar *
fuzz_data_get(const AxisPluginHost *host, const gchar *key)
{
	return g_strdup(g_hash_table_lookup(fuzz_values, key));
}

static gboolean
fuzz_data_set(const AxisPluginHost *host, const gchar *key, const gchar *value)
{
	return TRUE;
}

static guint
fuzz_http(const AxisPluginHost *host, const AxisPluginRequest *request, gchar **reply, gchar **problem)
{
	guint status = (guint)g_ascii_strtoull(fuzz_value("~status"), NULL, 10) % 600;

	if (request->url == NULL || request->method == NULL)
		FAIL("a request without an address");
	g_string_assign(fuzz_sent, request->body != NULL ? request->body : "");
	if (reply != NULL)
		*reply = g_strdup(fuzz_value("~reply"));
	if (status == 0 && problem != NULL)
		*problem = g_strdup("no answer");
	return status;
}

/* The exit status of a script: "~status", from -255 to 255 (below 0, it did
 * not end by itself), for the host and a target's model of the answer alike.
 * The rest of the division is of the 64-bit number, and only then is it an
 * int: cut to an int first, 110767407115 became -245, an end by a signal,
 * where the model, of the 64-bit number, read 11, later. */
static gint
fuzz_exit_status(void)
{
	return (gint)(g_ascii_strtoll(fuzz_value("~status"), NULL, 10) % 256);
}

static gboolean
fuzz_run(const AxisPluginHost *host, const AxisPluginScript *script, AxisPluginScriptResult *result)
{
	const gchar *said = fuzz_value("~said");

	if (script->script == NULL || *script->script == '\0')
		FAIL("a script without a name");
	result->exit_status = fuzz_exit_status();
	result->output = g_strdup(said);
	result->first_line = g_strndup(said, strcspn(said, "\n"));
	result->problem = result->exit_status < 0 ? g_strdup("it was ended") : NULL;
	return result->problem == NULL;
}

static void
fuzz_reason(AxisPluginAnswer *answer, const gchar *text)
{
}

/* host->reason(): what a refusal says. */
static gboolean fuzz_said;

static void
fuzz_host_reason(const AxisPluginHost *host, const gchar *text)
{
	if (text == NULL)
		FAIL("a reason that is NULL");
	fuzz_said = TRUE;
}

static void
fuzz_set(AxisPluginAnswer *answer, const gchar *field, const gchar *value)
{
	if (field == NULL || value == NULL)
		FAIL("an answer without a field or a value");
}

static void
fuzz_set_delay(AxisPluginAnswer *answer, guint seconds)
{
	fuzz_delay = seconds;
}

static AxisPluginHost
fuzz_begin(const uint8_t *data, size_t size, AxisPluginCall *call)
{
	AxisPluginHost host;
	size_t at = 0;

	memset(&host, 0, sizeof(host));
	host.size = sizeof(host);
	host.abi = AXIS_PLUGIN_ABI;
	host.log = fuzz_log;
	host.field = fuzz_field;
	host.call_json = fuzz_json;
	host.setting = fuzz_setting;
	host.setting_boolean = fuzz_boolean;
	host.setting_integer = fuzz_integer;
	host.data_get = fuzz_data_get;
	host.data_set = fuzz_data_set;
	host.http = fuzz_http;
	host.run_script = fuzz_run;
	host.answer_reason = fuzz_reason;
	host.answer_set = fuzz_set;
	host.answer_delay = fuzz_set_delay;
	host.reason = fuzz_host_reason;
	fuzz_said = FALSE;
	fuzz_values = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	fuzz_sent = g_string_new(NULL);
	fuzz_delay = 0;
	while (at < size) {
		size_t end = at;
		gchar *record;
		gchar *equals;

		while (end < size && data[end] != 0 && data[end] != 0x1e)
			end++;
		record = g_utf8_make_valid((const gchar *)data + at, (gssize)(end - at));
		equals = strchr(record, '=');
		if (equals != NULL) {
			*equals = '\0';
			g_hash_table_replace(fuzz_values, g_strdup(record), g_strdup(equals + 1));
		}
		g_free(record);
		at = end + 1;
	}
	memset(call, 0, sizeof(*call));
	call->size = sizeof(*call);
	call->name = fuzz_value("~call");
	call->id = "1";
	call->attempt = (guint)(size % 3) + 1;
	return host;
}

static void
fuzz_end(void)
{
	g_hash_table_unref(fuzz_values);
	g_string_free(fuzz_sent, TRUE);
}

/* What Axis does: the settings are tried, and only a plugin that takes them
 * is asked anything. */
static gboolean
fuzz_activate(const AxisPluginHost *host)
{
	gchar *reason = NULL;
	gboolean ok = axis_plugin.activate == NULL || axis_plugin.activate(host, &reason);

	if (!ok && reason == NULL && !fuzz_said)
		FAIL("settings refused without a reason");
	g_free(reason);
	return ok;
}
