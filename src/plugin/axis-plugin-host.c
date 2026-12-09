/*
 * axis-plugin-host.c - what a plugin can ask of Axis
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Each function has three parts.  What the plugin gave is copied first; then,
 * between host_enter and host_leave, Axis works on the copies alone; what goes
 * back is written last.  A fault in any of them ends the process: the copy is
 * made in GLib's frames (g_strdup()) or this file's, and the walk unwinds only
 * through the plugin's own (axis-fault-guard.c), so a bad pointer given to a
 * host function is not recovered.  A fault between host_enter and host_leave
 * is recorded as Axis's own, not the plugin's (axis-plugin-journal.h).
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "plugin/axis-plugin-private.h"

#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <json-glib/json-glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "core/axis-http.h"
#include "plugin/axis-plugin-trust.h"
#include "probe/axis-probe-run.h"

/* Time that the database takes is not the plugin's: see axis_plugin_invoke(). */
#define DB_BEGIN(host) axis_plugin_database_begin()
#define DB_END(host) axis_plugin_database_end()

#define ENTER axis_fault_guard_host_enter()
#define LEAVE axis_fault_guard_host_leave()

#define SCRIPT_OUTPUT 32768

static Plugin *
plugin_of(const AxisPluginHost *host)
{
	return (Plugin *)host;
}

/* A copy of a plugin's call, which is the plugin's memory. */
static void
call_free(AxisPluginCall *call)
{
	AxisPluginField *fields = (AxisPluginField *)call->fields;
	guint i;

	for (i = 0; i < call->n_fields; i++) {
		g_free((gchar *)fields[i].name);
		g_free((gchar *)fields[i].value);
	}
	g_free(fields);
	g_free((gchar *)call->name);
	g_free((gchar *)call->id);
	g_free(call);
}

typedef AxisPluginCall CallCopy;

G_DEFINE_AUTOPTR_CLEANUP_FUNC(CallCopy, call_free)

static CallCopy *
call_copy(const AxisPluginCall *from)
{
	g_autoptr(CallCopy) call = g_new0(CallCopy, 1);
	AxisPluginField *fields = g_new0(AxisPluginField, from->n_fields + 1);
	guint i;

	*call = *from;
	call->n_fields = 0;
	call->name = g_strdup(from->name != NULL ? from->name : "");
	call->id = g_strdup(from->id != NULL ? from->id : "");
	/* (One with no name or no value is left out.) */
	for (i = 0; i < from->n_fields; i++) {
		if (from->fields[i].name == NULL || from->fields[i].value == NULL)
			continue;
		fields[call->n_fields].name = g_strdup(from->fields[i].name);
		fields[call->n_fields].value = g_strdup(from->fields[i].value);
		call->n_fields++;
	}
	call->fields = g_steal_pointer(&fields);
	return g_steal_pointer(&call);
}

static void
host_log(
	const AxisPluginHost *host,
	GLogLevelFlags        level,
	const gchar          *text
){
	g_autofree gchar *copy = g_strndup(text, 4000);

	if (copy == NULL || host == NULL)
		return;
	ENTER;
	{
		g_autofree gchar *clean = axis_plugin_clean(copy, 1000, FALSE);

		/* Never fatal, whatever it asks for. */
		if ((level & (G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_ERROR)) != 0)
			g_message("plugin %s: warning: %s", plugin_of(host)->id, clean);
		else if ((level & G_LOG_LEVEL_MESSAGE) != 0)
			g_message("plugin %s: %s", plugin_of(host)->id, clean);
		else
			g_debug("plugin %s: %s", plugin_of(host)->id, clean);
	}
	LEAVE;
}

static void
host_reason(
	const AxisPluginHost *host,
	const gchar          *text
){
	g_autofree gchar *copy = g_strndup(text, 4000);

	if (copy == NULL || host == NULL)
		return;
	ENTER;
	axis_plugin_set_reason(copy);
	LEAVE;
}

static const gchar *
host_field(
	const AxisPluginHost *host,
	const AxisPluginCall *call,
	const gchar          *name
){
	guint i;

	if (call == NULL || name == NULL)
		return "";
	for (i = 0; i < call->n_fields; i++) {
		if (call->fields[i].name != NULL && call->fields[i].value != NULL && strcmp(call->fields[i].name, name) == 0)
			return call->fields[i].value;
	}
	return "";
}

gchar *
axis_plugin_call_to_json(const AxisPluginCall *call)
{
	g_autoptr(JsonBuilder) builder = json_builder_new();
	g_autoptr(JsonGenerator) generator = json_generator_new();
	g_autoptr(JsonNode) root = NULL;
	guint i;

	json_builder_begin_object(builder);
	json_builder_set_member_name(builder, "event");
	json_builder_add_string_value(builder, call->name);
	json_builder_set_member_name(builder, "id");
	json_builder_add_string_value(builder, call->id);
	json_builder_set_member_name(builder, "time");
	json_builder_add_int_value(builder, call->time);
	json_builder_set_member_name(builder, "attempt");
	json_builder_add_int_value(builder, call->attempt);
	json_builder_set_member_name(builder, "test");
	json_builder_add_boolean_value(builder, call->test);
	json_builder_set_member_name(builder, "fields");
	json_builder_begin_object(builder);
	for (i = 0; i < call->n_fields; i++) {
		g_autofree gchar *value = g_utf8_make_valid(call->fields[i].value, -1);

		json_builder_set_member_name(builder, call->fields[i].name);
		json_builder_add_string_value(builder, value);
	}
	json_builder_end_object(builder);
	json_builder_end_object(builder);
	root = json_builder_get_root(builder);
	json_generator_set_root(generator, root);
	return json_generator_to_data(generator, NULL);
}

static gchar *
host_call_json(
	const AxisPluginHost *host,
	const AxisPluginCall *call
){
	g_autoptr(CallCopy) copy = call != NULL ? call_copy(call) : NULL;

	return copy != NULL ? axis_plugin_call_to_json(copy) : g_strdup("{}");
}

static gchar *
host_setting(
	const AxisPluginHost *host,
	const gchar          *key
){
	g_autofree gchar *copy = g_strdup(key);
	g_autofree gchar *value = NULL;

	if (copy == NULL || host == NULL)
		return g_strdup("");
	ENTER;
	value = axis_plugin_value(plugin_of(host), copy);
	LEAVE;
	return g_steal_pointer(&value);
}

static gboolean
host_setting_boolean(
	const AxisPluginHost *host,
	const gchar          *key
){
	g_autofree gchar *value = host_setting(host, key);
	gboolean on = strcmp(value, "true") == 0;

	return on;
}

static gint64
host_setting_integer(
	const AxisPluginHost *host,
	const gchar          *key
){
	g_autofree gchar *value = host_setting(host, key);
	gint64 n = g_ascii_strtoll(value, NULL, 10);

	return n;
}

static gchar *
host_data_get(
	const AxisPluginHost *host,
	const gchar          *key
){
	g_autofree gchar *copy = g_strdup(key);
	g_autofree gchar *value = NULL;

	if (copy == NULL || host == NULL || !axis_plugin_may_act("data_get"))
		return NULL;
	ENTER;
	DB_BEGIN(host);
	{
		g_autoptr(AxisDbResult) rows = NULL;
		const gchar *params[2];

		params[0] = plugin_of(host)->id;
		params[1] = copy;
		if (g_utf8_validate(copy, -1, NULL) && axis_db_pool_exec(plugin_of(host)->manager->pool,
		        "SELECT value FROM plugin_data WHERE plugin_id = $1 AND key = $2", 2, params, &rows, NULL) &&
		    axis_db_result_get_n_rows(rows) == 1)
			value = g_strdup(axis_db_result_get_text(rows, 0, 0));
	}
	DB_END(host);
	LEAVE;
	return g_steal_pointer(&value);
}

static gboolean
host_data_set(
	const AxisPluginHost *host,
	const gchar          *key,
	const gchar          *value
){
	g_autofree gchar *k = g_strdup(key);
	g_autofree gchar *v = g_strdup(value);
	gboolean ok = FALSE;

	if (k == NULL || host == NULL || !axis_plugin_may_act("data_set"))
		return FALSE;
	ENTER;
	DB_BEGIN(host);
	{
		const gchar *params[3];

		params[0] = plugin_of(host)->id;
		params[1] = k;
		params[2] = v;
		if (g_utf8_validate(k, -1, NULL) && (v == NULL || g_utf8_validate(v, -1, NULL)))
			ok = axis_db_pool_exec(plugin_of(host)->manager->pool, v == NULL ?
				"DELETE FROM plugin_data WHERE plugin_id = $1 AND key = $2 AND $3::text IS NULL" :
				"INSERT INTO plugin_data (plugin_id, key, value, written_at) SELECT $1, $2, $3, now() WHERE"
				" (EXISTS (SELECT 1 FROM plugin_data WHERE plugin_id = $1 AND key = $2) OR"
				" (SELECT count(*) FROM plugin_data WHERE plugin_id = $1) < 10000)"
				" ON CONFLICT (plugin_id, key) DO UPDATE SET value = EXCLUDED.value,"
				" written_at = EXCLUDED.written_at", 3, params, NULL, NULL);
	}
	DB_END(host);
	LEAVE;
	return ok;
}

/* ── HTTP ───────────────────────────────────────────────────────── */

static guint
do_http(
	const gchar  *method,
	const gchar  *url,
	const gchar  *content_type,
	const gchar  *body,
	const gchar  *auth_header,
	const gchar  *auth_value,
	guint         timeout_s,
	gchar       **reply,
	gchar       **problem
){
	g_autoptr(GUri) uri = NULL;
	g_autofree gchar *origin_text = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(GBytes) sent = NULL;
	g_autoptr(GBytes) got = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisHttpSession) session = NULL;
	AxisHttpOrigin origin;
	AxisHttpResponse response;
	AxisHttpConfig config;
	guint status;
	gboolean ok;

	memset(&origin, 0, sizeof(origin));
	memset(&response, 0, sizeof(response));
	memset(&config, 0, sizeof(config));
	uri = g_uri_parse(url, G_URI_FLAGS_ENCODED, NULL);
	if (uri == NULL || g_uri_get_host(uri) == NULL || g_uri_get_userinfo(uri) != NULL ||
	    (strcmp(g_uri_get_scheme(uri), "http") != 0 && strcmp(g_uri_get_scheme(uri), "https") != 0)) {
		*problem = g_strdup("The address is not an http or https address without a password in it.");
		return 0;
	}
	{
		const gchar *host = g_uri_get_host(uri);
		gboolean six = strchr(host, ':') != NULL;

		origin_text = g_uri_get_port(uri) > 0 ?
			g_strdup_printf("%s://%s%s%s:%d", g_uri_get_scheme(uri), six ? "[" : "", host, six ? "]" : "",
				g_uri_get_port(uri)) :
			g_strdup_printf("%s://%s%s%s", g_uri_get_scheme(uri), six ? "[" : "", host, six ? "]" : "");
	}
	if (!axis_http_origin_parse(origin_text, &origin, problem))
		return 0;
	path = g_strdup_printf("%s%s%s", *g_uri_get_path(uri) != '\0' ? g_uri_get_path(uri) : "/",
		g_uri_get_query(uri) != NULL ? "?" : "", g_uri_get_query(uri) != NULL ? g_uri_get_query(uri) : "");
	config.origin = &origin;
	config.auth_header = auth_header;
	config.auth_value = auth_value;
	config.token = auth_value != NULL && *auth_value != '\0' ? auth_value : NULL;
	config.timeout_ms = CLAMP(timeout_s, 1, 60) * 1000;
	config.max_bytes = 1024 * 1024;
	config.peer = "the server";
	config.accept = "*/*";
	config.traffic = AXIS_OUTBOUND_TRAFFIC_PLUGIN;
	session = axis_http_session_new(&config, AXIS_HTTP_PURPOSE_PLUGIN);
	if (strcmp(method, "POST") == 0 || strcmp(method, "PUT") == 0) {
		sent = g_bytes_new(body != NULL ? body : "", body != NULL ? strlen(body) : 0);
		if (strcmp(method, "PUT") == 0)
			ok = axis_http_session_put(session, path, content_type != NULL ? content_type : "application/json", sent,
				NULL, &got, &response, &error);
		else
			ok = axis_http_session_post(session, path, content_type != NULL ? content_type : "application/json",
				sent, NULL, &got, &response, &error);
	} else {
		ok = axis_http_session_get(session, path, NULL, &got, &response, &error);
	}
	status = response.status;
	if (!ok) {
		/* The path may be a secret (a Discord webhook's is). */
		g_autofree gchar *without_path = axis_http_scrub(error->message, path, 400);
		g_autofree gchar *scrubbed = axis_http_scrub(without_path, g_uri_get_host(uri), 400);

		*problem = axis_plugin_clean(scrubbed, 400, FALSE);
	} else if (reply != NULL) {
		gsize length = 0;
		const gchar *data = g_bytes_get_data(got, &length);

		*reply = g_utf8_make_valid(data != NULL ? data : "", (gssize)length);
	}
	axis_http_response_clear(&response);
	axis_http_origin_clear(&origin);
	return status;
}

static gboolean
is_token(const gchar *text)
{
	const gchar *p;

	for (p = text; *p != '\0'; p++) {
		if (!g_ascii_isalnum(*p) && strchr("!#$%&'*+-.^_`|~", *p) == NULL)
			return FALSE;
	}
	return p != text;
}

static gboolean
is_header_value(const gchar *text)
{
	const gchar *p;

	for (p = text; *p != '\0'; p++) {
		if ((guchar)*p < 0x20 || (guchar)*p >= 0x7f)
			return FALSE;
	}
	return TRUE;
}

/* A structure the plugin gave, as this Axis knows it: what its size does not
 * cover is zero.  FALSE when it is shorter than the first version had. */
static gboolean
take_struct(
	gpointer      into,
	gsize         size,
	gconstpointer from,
	gsize         first
){
	guint given;

	memset(into, 0, size);
	if (from == NULL)
		return FALSE;
	given = *(const guint *)from;
	if (given < first || given > 65536)
		return FALSE;
	memcpy(into, from, MIN((gsize)given, size));
	*(guint *)into = (guint)size;
	return TRUE;
}

#define REQUEST_SIZE_1 (G_STRUCT_OFFSET(AxisPluginRequest, timeout_s) + sizeof(guint))
#define SCRIPT_SIZE_1  (G_STRUCT_OFFSET(AxisPluginScript, call) + sizeof(gpointer))
#define RESULT_SIZE_1  (G_STRUCT_OFFSET(AxisPluginScriptResult, problem) + sizeof(gpointer))

/* The checks of a request, then the request: a plugin's (host_http()) and
 * the one Axis's own page makes for a plugin's destination
 * (axis_plugin_http_send()) alike.  @trouble: why it was not sent, or what
 * went wrong. */
static guint
checked_http(
	const gchar  *method,
	const gchar  *url,
	const gchar  *type,
	const gchar  *body,
	const gchar  *header,
	const gchar  *value,
	guint         timeout,
	gchar       **got,
	gchar       **trouble
){
	if (method == NULL || url == NULL || (strcmp(method, "GET") != 0 && strcmp(method, "POST") != 0 &&
		strcmp(method, "PUT") != 0))
		*trouble = g_strdup("The method is not GET, POST or PUT.");
	else if (!g_utf8_validate(url, -1, NULL) || (body != NULL && strlen(body) > 1024 * 1024))
		*trouble = g_strdup("The request is not one Axis sends.");
	else if (header != NULL && !is_token(header))
		*trouble = g_strdup("The header's name is not one a header can have.");
	else if (value != NULL && !is_header_value(value))
		*trouble = g_strdup("The header's value has a character that a header cannot have.");
	else
		return do_http(method, url, type, body, header, value, timeout, got, trouble);
	return 0;
}

guint
axis_plugin_http_send(
	const gchar  *method,
	const gchar  *url,
	const gchar  *content_type,
	const gchar  *body,
	const gchar  *auth_header,
	const gchar  *auth_value,
	guint         timeout_s,
	gchar       **reply,
	gchar       **problem
){
	g_autofree gchar *got = NULL;
	g_autofree gchar *trouble = NULL;
	guint status = checked_http(method, url, content_type, body, auth_header, auth_value, timeout_s,
		reply != NULL ? &got : NULL, &trouble);

	if (trouble != NULL && status >= 200 && status < 300)
		status = 0;
	if (reply != NULL)
		*reply = g_steal_pointer(&got);
	if (problem != NULL)
		*problem = g_steal_pointer(&trouble);
	return status;
}

static guint
host_http(
	const AxisPluginHost    *host,
	const AxisPluginRequest *given,
	gchar                  **reply,
	gchar                  **problem
){
	AxisPluginRequest copy;
	const AxisPluginRequest *request = take_struct(&copy, sizeof(copy), given, REQUEST_SIZE_1) ? &copy : NULL;
	g_autofree gchar *method = request != NULL ? g_strdup(request->method) : NULL;
	g_autofree gchar *url = request != NULL ? g_strdup(request->url) : NULL;
	g_autofree gchar *type = request != NULL ? g_strdup(request->content_type) : NULL;
	g_autofree gchar *body = request != NULL ? g_strdup(request->body) : NULL;
	g_autofree gchar *header = request != NULL ? g_strdup(request->auth_header) : NULL;
	g_autofree gchar *value = request != NULL ? g_strdup(request->auth_value) : NULL;
	guint timeout = request != NULL ? request->timeout_s : 0;
	gboolean want = reply != NULL;
	g_autofree gchar *got = NULL;
	g_autofree gchar *trouble = NULL;
	guint status = 0;

	if (!axis_plugin_may_act("http")) {
		if (problem != NULL)
			*problem = g_strdup("This call of the plugin may no longer act: it was given up, or the plugin was "
				"switched off.");
		if (reply != NULL)
			*reply = NULL;
		return 0;
	}
	ENTER;
	status = checked_http(method, url, type, body, header, value, timeout, want ? &got : NULL, &trouble);
	LEAVE;
	/* Looked at before it is handed over. */
	if (trouble != NULL && problem != NULL && status >= 200 && status < 300)
		status = 0;
	if (want)
		*reply = g_steal_pointer(&got);
	if (problem != NULL)
		*problem = g_steal_pointer(&trouble);
	return status;
}

/* ── Scripts ────────────────────────────────────────────────────── */

gchar **
axis_plugin_list_scripts(AxisPluginManager *self)
{
	g_auto(GStrv) names = NULL;
	g_autofree gchar *path = NULL;
	gint fd;

	if (self->plugin_dir != NULL) {
		path = g_build_filename(self->plugin_dir, "scripts", NULL);
		fd = axis_plugin_trust_open_scripts_dir(path, NULL);
		if (fd >= 0) {
			names = axis_plugin_trust_list(fd, NULL, NULL);
			close(fd);
		}
	}
	return names != NULL ? g_steal_pointer(&names) : g_new0(gchar *, 1);
}

static void
env_add(
	GPtrArray   *env,
	const gchar *name,
	const gchar *value
){
	g_autofree gchar *upper = g_ascii_strup(name, -1);

	g_ptr_array_add(env, g_strdup_printf("AXIS_%s=%s", upper, value));
}

/* The call's fields, as variables; each the catalogue knows is there, empty
 * when this call has none. */
static gchar **
make_environment(
	const AxisPluginCall *call,
	const gchar          *home,
	gint                  json_fd
){
	const gchar *const *names = axis_plugin_catalogue_fields();
	g_autoptr(GPtrArray) env = g_ptr_array_new();
	gchar number[32];
	guint i;
	guint k;

	env_add(env, "event", call->name);
	env_add(env, "event_id", call->id);
	g_snprintf(number, sizeof(number), "%" G_GINT64_FORMAT, call->time);
	env_add(env, "event_time", number);
	g_snprintf(number, sizeof(number), "%u", call->attempt);
	env_add(env, "attempt", number);
	env_add(env, "is_test", call->test ? "1" : "0");
	g_snprintf(number, sizeof(number), "/dev/fd/%d", json_fd);
	env_add(env, "json", number);
	/* A folder of this run's own: what others put in a shared one (modules of
	 * Python, files curl and git read) is not the script's. */
	g_ptr_array_add(env, g_strdup_printf("HOME=%s", home));
	g_ptr_array_add(env, g_strdup_printf("TMPDIR=%s", home));
	g_ptr_array_add(env, g_strdup("PYTHONSAFEPATH=1"));
	g_ptr_array_add(env, g_strdup("PYTHONNOUSERSITE=1"));
	for (k = 0; names[k] != NULL; k++) {
		const gchar *value = "";

		for (i = 0; i < call->n_fields; i++) {
			if (strcmp(call->fields[i].name, names[k]) == 0)
				value = call->fields[i].value;
		}
		env_add(env, names[k], value);
	}
	g_ptr_array_add(env, NULL);
	return (gchar **)g_ptr_array_steal(env, NULL);
}

/* A file that exists in memory only, holding @data, read from its start. */
static gint
memory_file(
	const gchar *name,
	const void  *data,
	gsize        length
){
	gint fd = memfd_create(name, MFD_CLOEXEC | MFD_ALLOW_SEALING);
	gsize done = 0;

	while (fd >= 0 && done < length) {
		gssize n = write(fd, (const gchar *)data + done, length - done);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0) {
			close(fd);
			return -1;
		}
		done += (gsize)n;
	}
	if (fd >= 0) {
		(void)fcntl(fd, F_ADD_SEALS, F_SEAL_WRITE | F_SEAL_SHRINK | F_SEAL_GROW);
		(void)lseek(fd, 0, SEEK_SET);
	}
	return fd;
}

typedef struct
{
	gint   exit_status;
	gchar *output;
	gchar *first_line;
	gchar *problem;
	gboolean cancelled;
	gboolean unconfined;
} ScriptOutcome;

static void
script_outcome_clear(ScriptOutcome *out)
{
	g_clear_pointer(&out->output, g_free);
	g_clear_pointer(&out->first_line, g_free);
	g_clear_pointer(&out->problem, g_free);
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(ScriptOutcome, script_outcome_clear)


static int
remove_entry(
	const char        *path,
	const struct stat *st,
	int                kind,
	struct FTW        *where
){
	(void)remove(path);
	return 0;
}

/* (Links are removed and not followed, and what is mounted there is left.) */
static void
remove_folder(const gchar *path)
{
	(void)nftw(path, remove_entry, 16, FTW_DEPTH | FTW_PHYS | FTW_MOUNT);
}

static void
run_script(
	AxisPluginManager    *manager,
	const gchar          *name,
	const gchar *const   *arguments,
	guint                 timeout_s,
	const AxisPluginCall *call,
	const gchar *const   *folders,
	gboolean              unconfined,
	GCancellable         *cancellable,
	ScriptOutcome        *out
){
	g_autofree gchar *dir = NULL;
	g_autofree gchar *home = NULL;
	g_autofree gchar *json = NULL;
	g_auto(GStrv) env = NULL;
	g_autoptr(GPtrArray) argv = g_ptr_array_new();
	g_autoptr(GPtrArray) folders_ok = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GBytes) text = NULL;
	g_autoptr(GError) error = NULL;
	AxisProbeRunSpec spec;
	AxisProbeRunResult result;
	gint dir_fd;
	gint script_fd;
	gint json_fd;
	guint i;

	out->exit_status = -1;
	out->output = NULL;
	out->first_line = NULL;
	out->problem = NULL;
	if (manager->plugin_dir == NULL) {
		out->problem = g_strdup("No plugin folder is set (AXIS_PLUGINS_DIR), so there are no scripts.");
		return;
	}
	/* Only folders that are absolute and there: a rule on anything else
	 * would refuse the run. */
	for (i = 0; folders != NULL && folders[i] != NULL; i++) {
		g_autofree gchar *one = g_strstrip(g_strdup(folders[i]));

		if (*one == '\0')
			continue;
		if (!g_path_is_absolute(one) || !g_file_test(one, G_FILE_TEST_IS_DIR)) {
			out->problem = g_strdup_printf("The folder %s that it may write is not an absolute path of a folder that "
				"exists.", one);
			return;
		}
		g_ptr_array_add(folders_ok, g_steal_pointer(&one));
	}
	g_ptr_array_add(folders_ok, NULL);
	dir = g_build_filename(manager->plugin_dir, "scripts", NULL);
	dir_fd = axis_plugin_trust_open_scripts_dir(dir, &error);
	if (dir_fd >= 0) {
		text = axis_plugin_trust_read_script(dir_fd, name, &error);
		close(dir_fd);
	}
	if (text == NULL) {
		out->problem = axis_plugin_clean(error->message, 300, FALSE);
		return;
	}
	json = axis_plugin_call_to_json(call);
	home = g_strdup("/tmp/axis-script-XXXXXX");
	if (g_mkdtemp_full(home, 0700) == NULL) {
		out->problem = g_strdup_printf("There is no folder to run the script in: %s.", g_strerror(errno));
		return;
	}
	/* The bytes that were checked are the bytes that run. */
	script_fd = memory_file("axis-script", g_bytes_get_data(text, NULL), g_bytes_get_size(text));
	json_fd = memory_file("axis-event", json, strlen(json));
	if (script_fd < 0 || json_fd < 0) {
		out->problem = g_strdup("The script could not be prepared.");
		if (script_fd >= 0)
			close(script_fd);
		if (json_fd >= 0)
			close(json_fd);
		remove_folder(home);
		return;
	}
	/* The runner gives the child @fd as 3 and @output_fd as 4. */
	env = make_environment(call, home, 4);
	g_ptr_array_add(argv, (gpointer)"/bin/bash");
	g_ptr_array_add(argv, (gpointer)"--noprofile");
	g_ptr_array_add(argv, (gpointer)"--norc");
	g_ptr_array_add(argv, (gpointer)"/dev/fd/3");
	for (i = 0; arguments != NULL && arguments[i] != NULL; i++)
		g_ptr_array_add(argv, (gpointer)arguments[i]);
	g_ptr_array_add(argv, NULL);
	memset(&spec, 0, sizeof(spec));
	spec.argv = (const gchar *const *)argv->pdata;
	spec.fd = script_fd;
	spec.output_fd = json_fd;
	spec.timeout_ms = CLAMP(timeout_s, 1, 3600) * 1000;
	spec.cpu_seconds = CLAMP(timeout_s, 1, 3600) + 10;
	spec.cancellable = cancellable;
	spec.output_cap = SCRIPT_OUTPUT;
	spec.error_cap = SCRIPT_OUTPUT;
	spec.working_directory = home;
	spec.supervised = TRUE;
	spec.keep_start = TRUE;
	spec.file_size_limit = G_GUINT64_CONSTANT(1) << 40;
	spec.environment = (const gchar *const *)env;
	/* What a script may touch (axis-sandbox.h): its home, the folders an
	 * administrator named, the network; or, when an administrator chose it,
	 * what Axis's user may. */
	spec.sandbox.profile = AXIS_SANDBOX_SCRIPT;
	spec.sandbox.write = (const gchar *const *)folders_ok->pdata;
	spec.sandbox.unconfined = unconfined;
	out->unconfined = unconfined;
	axis_probe_run(&spec, &result);
	close(script_fd);
	close(json_fd);
	remove_folder(home);
	out->cancelled = result.status == AXIS_PROBE_RUN_CANCELLED;
	{
		g_autofree gchar *raw_out = g_strndup(result.output->len > 0 ? (const gchar *)result.output->data : "", result.output->len);
		g_autofree gchar *raw_err = g_strndup(result.errors->len > 0 ? (const gchar *)result.errors->data : "", result.errors->len);
		g_autofree gchar *shown_out = axis_plugin_clean(raw_out, 8000, TRUE);
		g_autofree gchar *shown_err = axis_plugin_clean(raw_err, 8000, TRUE);
		gchar *end;

		out->output = g_strconcat(shown_out, *shown_out != '\0' && *shown_err != '\0' &&
			!g_str_has_suffix(shown_out, "\n") ? "\n" : "", shown_err, NULL);
		end = strchr(shown_out, '\n');
		out->first_line = end != NULL ? g_strndup(shown_out, (gsize)(end - shown_out)) : g_strdup(shown_out);
	}
	if (result.status == AXIS_PROBE_RUN_OK)
		out->exit_status = 0;
	else if (result.status == AXIS_PROBE_RUN_EXITED)
		out->exit_status = result.exit_status;
	else if (result.status == AXIS_PROBE_RUN_SIGNALLED)
		out->problem = g_strdup_printf("It was ended by SIG%s.", axis_probe_run_signal_name(result.exit_status));
	else
		out->problem = g_strdup_printf("The script was stopped: %s.", result.message != NULL ? result.message :
			axis_probe_run_status_describe(result.status));
	axis_probe_run_result_clear(&result);
}

static void
record_run(
	Plugin               *plugin,
	const gchar          *what,
	const AxisPluginCall *call,
	gint64                elapsed_ms,
	const ScriptOutcome  *out
){
	g_autofree gchar *elapsed = g_strdup_printf("%" G_GINT64_FORMAT, elapsed_ms);
	g_autofree gchar *status = g_strdup_printf("%d", out->exit_status);
	g_autofree gchar *said = out->problem != NULL ? axis_plugin_clean(out->problem, 300, FALSE) :
		g_strdup_printf("Exit status %d", out->exit_status);
	/* The history says when a script ran without the sandbox. */
	g_autofree gchar *result = out->unconfined ? g_strconcat(said, " (unconfined)", NULL) : g_strdup(said);
	g_autofree gchar *output = axis_plugin_clean(out->output, 15000, TRUE);
	g_autoptr(GError) error = NULL;
	const gchar *params[8];

	params[0] = plugin->id;
	params[1] = call->id;
	params[2] = call->name;
	params[3] = what;
	params[4] = elapsed;
	params[5] = result;
	params[6] = status;
	params[7] = output;
	if (!axis_db_pool_exec(plugin->manager->pool, "INSERT INTO plugin_run (plugin_id, event_id, event, what, elapsed_ms,"
	        " result, exit_status, output) VALUES ($1, $2, $3, $4, $5::bigint, $6, $7::integer, $8)", 8, params, NULL,
	        &error))
		g_warning("plugin %s: a script's run could not be recorded: %s", plugin->id, error->message);
}

static gboolean
host_run_script(
	const AxisPluginHost   *host,
	const AxisPluginScript *given,
	AxisPluginScriptResult *into
){
	AxisPluginScript copy;
	const AxisPluginScript *script = take_struct(&copy, sizeof(copy), given, SCRIPT_SIZE_1) ? &copy : NULL;
	g_autofree gchar *name = script != NULL ? g_strdup(script->script) : NULL;
	g_auto(GStrv) arguments = script != NULL ? g_strdupv((gchar **)script->arguments) : NULL;
	g_auto(GStrv) folders = script != NULL ? g_strdupv((gchar **)script->folders) : NULL;
	gboolean unconfined = script != NULL && script->unconfined;
	guint timeout = script != NULL ? script->timeout_s : 0;
	g_autoptr(CallCopy) call = script != NULL && script->call != NULL ? call_copy(script->call) : NULL;
	g_autoptr(GCancellable) cancellable = NULL;
	g_auto(ScriptOutcome) out = { -1, NULL, NULL, NULL, FALSE, FALSE };
	AxisPluginScriptResult local;
	AxisPluginScriptResult *result = &local;
	guint into_size = into != NULL ? into->size : 0;

	/* Written back only as far as the plugin's own structure goes. */
	if (into == NULL || into_size < RESULT_SIZE_1)
		return FALSE;
	memset(&local, 0, sizeof(local));
	result->exit_status = -1;
	if (call == NULL || host == NULL) {
		result->output = g_strdup("");
		result->first_line = g_strdup("");
		result->problem = g_strdup(script == NULL ? "The script's description is not one this Axis knows." :
			"The script was given no event.");
		goto give;
	}
	if (!axis_plugin_may_act("run_script")) {
		result->output = g_strdup("");
		result->first_line = g_strdup("");
		result->problem = g_strdup("This call of the plugin may no longer act: it was given up, or the plugin was "
			"switched off.");
		goto give;
	}
	ENTER;
	{
		Plugin *plugin = plugin_of(host);
		g_autofree gchar *what = axis_plugin_clean(name, 300, FALSE);
		gint64 start = g_get_monotonic_time();

		/* Its own: switched off, its scripts end and no others. */
		g_mutex_lock(&plugin->manager->lock);
		cancellable = plugin->cancellable != NULL ? g_object_ref(plugin->cancellable) : g_cancellable_new();
		if (plugin->cancellable == NULL && !plugin->activating)
			g_cancellable_cancel(cancellable);
		g_mutex_unlock(&plugin->manager->lock);
		if (name == NULL) {
			out.problem = g_strdup("No script was named.");
		} else if (unconfined && !plugin->manager->scripts_unconfined) {
			/* A plugin asks; the administrator allows it, or not. */
			out.problem = g_strdup("The script was to run unconfined, which this Axis does not allow: set "
				"AXIS_PLUGINS_SCRIPTS_UNCONFINED=true (or [plugins] scripts_unconfined) to allow it. It was not run.");
		} else {
			run_script(plugin_of(host)->manager, name, (const gchar *const *)arguments, timeout, call,
				(const gchar *const *)folders, unconfined, cancellable, &out);
		}
		DB_BEGIN(host);
		record_run(plugin, what, call, (g_get_monotonic_time() - start) / 1000, &out);
		DB_END(host);
	}
	if (out.cancelled)
		axis_plugin_mark_cut();
	LEAVE;
	result->exit_status = out.exit_status;
	result->output = out.output != NULL ? g_steal_pointer(&out.output) : g_strdup("");
	result->first_line = out.first_line != NULL ? g_steal_pointer(&out.first_line) : g_strdup("");
	result->problem = g_steal_pointer(&out.problem);
give:
	local.size = MIN(into_size, (guint)sizeof(local));
	memcpy(into, &local, local.size);
	return local.problem == NULL;
}

/* ── Asking Axis ────────────────────────────────────────────────── */

static gboolean
host_request(
	const AxisPluginHost *host,
	const gchar          *what,
	const gchar          *subject
){
	g_autofree gchar *w = g_strdup(what);
	g_autofree gchar *s = g_strdup(subject);
	AxisPluginManager *manager = plugin_of(host)->manager;
	gboolean ok = FALSE;

	if (!axis_plugin_may_act("request"))
		return FALSE;
	ENTER;
	if (w != NULL && s != NULL && g_utf8_validate(s, -1, NULL) && manager->request != NULL)
		ok = manager->request(w, s, manager->request_data);
	LEAVE;
	return ok;
}

static gchar *
host_query(
	const AxisPluginHost *host,
	const gchar          *what,
	gint64                id
){
	static const struct
	{
		const gchar *what;
		const gchar *sql;
	} queries[] = {
		{ "title", "SELECT jsonb_build_object('id', id, 'kind', kind, 'title', title, 'original_title', original_title,"
		  " 'year', year, 'status', status, 'genres', genres, 'overview', overview, 'runtime_minutes', runtime_minutes)"
		  "::text FROM meta_title WHERE id = $1::bigint" },
		{ "download", "SELECT jsonb_build_object('id', id, 'release', release_name, 'client', client_name, 'state', state,"
		  " 'size_bytes', size_bytes, 'done_bytes', done_bytes, 'title_id', title_id, 'message', message)::text"
		  " FROM download WHERE id = $1::bigint" },
		{ "conversion", "SELECT jsonb_build_object('id', id, 'state', state, 'outcome', outcome, 'file_id', file_id,"
		  " 'size_before', src_size, 'size_after', output_size, 'encoder', encoder, 'text', result_text)::text"
		  " FROM conversion WHERE id = $1::bigint" },
		{ "file", "SELECT jsonb_build_object('id', id, 'path', plugin_root_path(root_id, rel_path), 'size', size,"
		  " 'kind', kind, 'state', state, 'root_id', root_id)::text FROM library_file WHERE id = $1::bigint" }
	};
	g_autofree gchar *copy = g_strdup(what);
	g_autofree gchar *text = NULL;
	guint i;

	if (!axis_plugin_may_act("query"))
		return NULL;
	ENTER;
	DB_BEGIN(host);
	for (i = 0; i < G_N_ELEMENTS(queries); i++) {
		if (g_strcmp0(queries[i].what, copy) == 0) {
			g_autoptr(AxisDbResult) rows = NULL;
			g_autofree gchar *number = g_strdup_printf("%" G_GINT64_FORMAT, id);
			const gchar *params[1];

			params[0] = number;
			if (axis_db_pool_exec(plugin_of(host)->manager->pool, queries[i].sql, 1, params, &rows, NULL) &&
			    axis_db_result_get_n_rows(rows) == 1)
				text = g_strdup(axis_db_result_get_text(rows, 0, 0));
		}
	}
	DB_END(host);
	LEAVE;
	return g_steal_pointer(&text);
}

/* ── Answers ────────────────────────────────────────────────────── */

static void
answer_reason(
	AxisPluginAnswer *answer,
	const gchar      *text
){
	g_autofree gchar *copy = g_strdup(text);

	if (answer == NULL || answer->rows == NULL)
		return;
	ENTER;
	g_free(answer->reason);
	answer->reason = axis_plugin_clean(copy, AXIS_PLUGIN_MAX_REASON, FALSE);
	LEAVE;
}

static void
answer_row(AxisPluginAnswer *answer)
{
	if (answer == NULL || answer->rows == NULL)
		return;
	ENTER;
	if (answer->rows->len < AXIS_PLUGIN_MAX_ROWS + 1)
		g_ptr_array_add(answer->rows, g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free));
	LEAVE;
}

static void
answer_set(
	AxisPluginAnswer *answer,
	const gchar      *field,
	const gchar      *value
){
	g_autofree gchar *f = g_strndup(field, 64);
	g_autofree gchar *v = g_strdup(value);

	if (f == NULL || v == NULL || answer == NULL || answer->rows == NULL)
		return;
	ENTER;
	if (*f != '\0' && v != NULL &&
	    strlen(v) <= (strcmp(f, "file") == 0 ? AXIS_PLUGIN_MAX_FILE : AXIS_PLUGIN_MAX_FIELD)) {
		GHashTable *row = g_ptr_array_index(answer->rows, answer->rows->len - 1);

		if (g_hash_table_size(row) < 64)
			g_hash_table_replace(row, g_steal_pointer(&f), g_utf8_make_valid(v, -1));
	}
	LEAVE;
}

static void
answer_delay(
	AxisPluginAnswer *answer,
	guint             seconds
){
	if (answer == NULL || answer->rows == NULL)
		return;
	ENTER;
	answer->delay_s = CLAMP(seconds, 60, 7 * 86400);
	LEAVE;
}

static void
answer_block(
	AxisPluginAnswer *answer,
	const gchar      *kind,
	const gchar      *a,
	const gchar      *b
){
	g_autofree gchar *k = g_strdup(kind);
	g_autofree gchar *x = g_strdup(a);
	g_autofree gchar *y = g_strdup(b);

	if (answer == NULL || answer->rows == NULL || k == NULL)
		return;
	ENTER;
	if (answer->blocks->len < AXIS_PLUGIN_MAX_BLOCKS && k != NULL) {
		AxisPluginBlock *block = g_new0(AxisPluginBlock, 1);

		block->kind = axis_plugin_clean(k, 16, FALSE);
		block->a = axis_plugin_clean(x, 500, FALSE);
		block->b = axis_plugin_clean(y, 500, FALSE);
		g_ptr_array_add(answer->blocks, block);
	}
	LEAVE;
}

void
axis_plugin_host_fill(AxisPluginHost *host)
{
	host->size = sizeof(AxisPluginHost);
	host->abi = AXIS_PLUGIN_ABI;
	host->log = host_log;
	host->field = host_field;
	host->call_json = host_call_json;
	host->setting = host_setting;
	host->setting_boolean = host_setting_boolean;
	host->setting_integer = host_setting_integer;
	host->data_get = host_data_get;
	host->data_set = host_data_set;
	host->http = host_http;
	host->run_script = host_run_script;
	host->request = host_request;
	host->query = host_query;
	host->answer_reason = answer_reason;
	host->answer_set = answer_set;
	host->answer_row = answer_row;
	host->answer_delay = answer_delay;
	host->answer_block = answer_block;
	host->reason = host_reason;
}
