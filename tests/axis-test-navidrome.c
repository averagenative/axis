/*
 * axis-test-navidrome.c - test support: a stand-in for Navidrome
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "axis-test-navidrome.h"

#include <string.h>

/* The fields of a form or a query, as a browser writes them: "+" is a space,
 * and a name may come more than once (name -> GPtrArray of values). */
static GHashTable *
decode(const gchar *text)
{
	GHashTable *table = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_ptr_array_unref);
	g_auto(GStrv) parts = NULL;
	guint i;

	if (text == NULL || text[0] == '\0')
		return table;
	parts = g_strsplit(text, "&", -1);
	for (i = 0; parts[i] != NULL; i++) {
		gchar *eq = strchr(parts[i], '=');
		g_autofree gchar *name = NULL;
		g_autofree gchar *raw = NULL;
		gchar *value;
		GPtrArray *values;
		gchar *p;

		if (parts[i][0] == '\0')
			continue;
		name = eq != NULL ? g_strndup(parts[i], (gsize)(eq - parts[i])) : g_strdup(parts[i]);
		raw = g_strdup(eq != NULL ? eq + 1 : "");
		for (p = raw; *p != '\0'; p++) {
			if (*p == '+')
				*p = ' ';
		}
		value = g_uri_unescape_string(raw, NULL);
		if (value == NULL)
			continue;
		values = g_hash_table_lookup(table, name);
		if (values == NULL) {
			values = g_ptr_array_new_with_free_func(g_free);
			g_hash_table_insert(table, g_strdup(name), values);
		}
		g_ptr_array_add(values, value);
	}
	return table;
}

static const gchar *
field(
	GHashTable  *fields,
	const gchar *name
){
	GPtrArray *values = g_hash_table_lookup(fields, name);

	return values != NULL && values->len > 0 ? g_ptr_array_index(values, 0) : NULL;
}

static gchar *
head(
	AxisTestNavidrome *self,
	const gchar       *status
){
	return g_strdup_printf("{\"subsonic-response\":{\"status\":\"%s\",\"version\":\"1.16.1\",\"type\":\"%s\","
		"\"serverVersion\":\"%s\",\"openSubsonic\":true", status, self->server_type, self->server_version);
}

static void
answer_json(
	AxisTestPlexAnswer *answer,
	guint               status,
	const gchar        *json
){
	answer->status = status;
	answer->content_type = g_strdup("application/json");
	answer->body = g_bytes_new(json, strlen(json));
}

static void
answer_ok(
	AxisTestNavidrome  *self,
	AxisTestPlexAnswer *answer,
	const gchar        *members
){
	g_autofree gchar *start = head(self, "ok");
	g_autofree gchar *json = g_strdup_printf("%s%s}}", start, members);

	answer_json(answer, 200, json);
}

static void
answer_error(
	AxisTestNavidrome  *self,
	AxisTestPlexAnswer *answer,
	gint                code
){
	g_autofree gchar *start = head(self, "failed");
	g_autofree gchar *json = g_strdup_printf("%s,\"error\":{\"code\":%d,\"message\":\"the server's own words, which "
		"may hold %s and %s\"}}}", start, code, AXIS_TEST_NAVIDROME_KEY, AXIS_TEST_NAVIDROME_PASSWORD);

	answer_json(answer, 200, json);
}

/* Whether the credential in @fields is one the stand-in takes. */
static gboolean
credential_ok(
	AxisTestNavidrome *self,
	GHashTable        *fields
){
	const gchar *key = field(fields, "apiKey");
	const gchar *user = field(fields, "u");
	const gchar *token = field(fields, "t");
	const gchar *salt = field(fields, "s");

	/* Every salt is kept, so that a test can look for each token made of it. */
	if (salt != NULL) {
		g_mutex_lock(&self->lock);
		g_ptr_array_add(self->salts, g_strdup(salt));
		g_mutex_unlock(&self->lock);
	}
	if (self->refuse)
		return FALSE;
	if (key != NULL)
		return self->api_key && self->key != NULL && g_strcmp0(key, self->key) == 0;
	if (user != NULL && token != NULL && salt != NULL && self->user != NULL && self->password != NULL) {
		g_autofree gchar *joined = g_strconcat(self->password, salt, NULL);
		g_autofree gchar *want = g_compute_checksum_for_string(G_CHECKSUM_MD5, joined, -1);

		return g_strcmp0(user, self->user) == 0 && g_ascii_strcasecmp(token, want) == 0;
	}
	return FALSE;
}

static gboolean
scanning_now(AxisTestNavidrome *self)
{
	gboolean scanning;

	g_mutex_lock(&self->lock);
	scanning = g_get_monotonic_time() < self->scanning_until;
	g_mutex_unlock(&self->lock);
	return scanning;
}

static void
answer_scan_status(
	AxisTestNavidrome  *self,
	AxisTestPlexAnswer *answer
){
	g_autofree gchar *members = g_strdup_printf(",\"scanStatus\":{\"scanning\":%s,\"count\":3,\"folderCount\":2,"
		"\"lastScan\":\"2026-01-01T00:00:00Z\",\"scanType\":\"quick-selective\"}", scanning_now(self) ? "true" : "false");

	answer_ok(self, answer, members);
}

static void
start_scan(
	AxisTestNavidrome  *self,
	GHashTable         *fields,
	AxisTestPlexAnswer *answer
){
	GPtrArray *targets = g_hash_table_lookup(fields, "target");
	guint i;

	if (self->not_admin) {
		answer_error(self, answer, 50);
		return;
	}
	for (i = 0; targets != NULL && i < targets->len; i++) {
		const gchar *target = g_ptr_array_index(targets, i);

		/* Navidrome's libraries here are 1 and 2; any other refuses the whole
		 * request, as Navidrome does (error 70). */
		if (!g_str_has_prefix(target, "1:") && !g_str_has_prefix(target, "2:")) {
			answer_error(self, answer, 70);
			return;
		}
		if (self->fail_target != NULL && strstr(target, self->fail_target) != NULL) {
			answer->status = 500;
			return;
		}
		if (self->refuse_target != NULL && strstr(target, self->refuse_target) != NULL) {
			answer_error(self, answer, 0);
			return;
		}
	}
	g_mutex_lock(&self->lock);
	if (g_get_monotonic_time() < self->scanning_until) {
		/* Navidrome: "Scanner already running, ignoring request", and "ok". */
		for (i = 0; targets != NULL && i < targets->len; i++)
			g_ptr_array_add(self->dropped, g_strdup(g_ptr_array_index(targets, i)));
	} else {
		for (i = 0; targets != NULL && i < targets->len; i++)
			g_ptr_array_add(self->scans, g_strdup(g_ptr_array_index(targets, i)));
		if (targets == NULL)
			g_ptr_array_add(self->scans, g_strdup(""));
		self->scan_requests++;
		self->scanning_until = g_get_monotonic_time() + (gint64)self->scan_ms * 1000;
	}
	g_mutex_unlock(&self->lock);
	answer_ok(self, answer, ",\"scanStatus\":{\"scanning\":true,\"count\":0,\"folderCount\":0}");
}

static void
handle(
	const AxisTestPlexRequest *request,
	AxisTestPlexAnswer        *answer,
	gpointer                   user_data
){
	AxisTestNavidrome *self = user_data;
	gboolean post = g_strcmp0(request->method, "POST") == 0;
	g_autofree gchar *body_text = NULL;
	g_autoptr(GHashTable) fields = NULL;
	g_autoptr(GHashTable) in_query = decode(request->query);

	if (self->answer_ms > 0)
		g_usleep((gulong)self->answer_ms * 1000);
	if (post) {
		gsize length = 0;
		const gchar *data = request->body != NULL ? g_bytes_get_data(request->body, &length) : NULL;

		if (!self->form_post) {
			answer->status = 405;
			return;
		}
		body_text = g_strndup(data != NULL ? data : "", length);
		fields = decode(body_text);
	} else {
		fields = g_hash_table_ref(in_query);
	}
	/* A credential in the address is counted: with formPost there must be none. */
	if (g_hash_table_contains(in_query, "apiKey") || g_hash_table_contains(in_query, "t") ||
	    g_hash_table_contains(in_query, "u") || g_hash_table_contains(in_query, "p")) {
		g_mutex_lock(&self->lock);
		self->credential_in_address++;
		g_mutex_unlock(&self->lock);
	}
	if (g_strcmp0(request->path, "/rest/getOpenSubsonicExtensions") == 0) {
		g_autofree gchar *members = g_strdup_printf(",\"openSubsonicExtensions\":[{\"name\":\"songLyrics\","
			"\"versions\":[1]}%s%s]", self->form_post ? ",{\"name\":\"formPost\",\"versions\":[1]}" : "",
			self->api_key ? ",{\"name\":\"apiKeyAuthentication\",\"versions\":[1]}" : "");

		answer_ok(self, answer, members);
		return;
	}
	if (!credential_ok(self, fields)) {
		answer_error(self, answer, 40);
		return;
	}
	if (g_strcmp0(request->path, "/rest/ping") == 0) {
		g_mutex_lock(&self->lock);
		self->pings++;
		g_mutex_unlock(&self->lock);
		answer_ok(self, answer, "");
	} else if (g_strcmp0(request->path, "/rest/getMusicFolders") == 0) {
		if (self->folders_body != NULL)
			answer_json(answer, 200, self->folders_body);
		else
			answer_ok(self, answer, ",\"musicFolders\":{\"musicFolder\":[{\"id\":1,\"name\":\"Music\"},"
				"{\"id\":2,\"name\":\"Podcasts of Sample\"}]}");
	} else if (g_strcmp0(request->path, "/rest/tokenInfo") == 0) {
		if (field(fields, "apiKey") == NULL)
			answer_error(self, answer, 0);
		else
			answer_ok(self, answer, ",\"tokenInfo\":{\"username\":\"" AXIS_TEST_NAVIDROME_USER "\"}");
	} else if (g_strcmp0(request->path, "/rest/getUser") == 0) {
		g_autofree gchar *members = NULL;

		if (g_strcmp0(field(fields, "username"), self->user) != 0) {
			answer_error(self, answer, 70);
			return;
		}
		members = g_strdup_printf(",\"user\":{\"username\":\"%s\",\"adminRole\":%s,\"settingsRole\":false,"
			"\"streamRole\":true,\"folder\":[1,2]}", self->user, self->not_admin ? "false" : "true");
		answer_ok(self, answer, members);
	} else if (g_strcmp0(request->path, "/rest/getScanStatus") == 0) {
		g_mutex_lock(&self->lock);
		self->status_requests++;
		g_mutex_unlock(&self->lock);
		answer_scan_status(self, answer);
	} else if (g_strcmp0(request->path, "/rest/startScan") == 0) {
		start_scan(self, fields, answer);
	} else {
		answer->status = 404;
	}
}

AxisTestNavidrome *
axis_test_navidrome_new(void)
{
	AxisTestNavidrome *self = g_new0(AxisTestNavidrome, 1);

	g_mutex_init(&self->lock);
	self->scans = g_ptr_array_new_with_free_func(g_free);
	self->dropped = g_ptr_array_new_with_free_func(g_free);
	self->salts = g_ptr_array_new_with_free_func(g_free);
	self->form_post = TRUE;
	self->api_key = TRUE;
	self->server_type = g_strdup("navidrome");
	self->server_version = g_strdup("0.66.0 (test)");
	self->key = g_strdup(AXIS_TEST_NAVIDROME_KEY);
	self->user = g_strdup(AXIS_TEST_NAVIDROME_USER);
	self->password = g_strdup(AXIS_TEST_NAVIDROME_PASSWORD);
	self->server = axis_test_plex_new();
	g_assert_nonnull(self->server);
	axis_test_plex_set_handler(self->server, handle, self);
	return self;
}

void
axis_test_navidrome_free(AxisTestNavidrome *self)
{
	if (self == NULL)
		return;
	axis_test_plex_free(self->server);
	g_ptr_array_unref(self->scans);
	g_ptr_array_unref(self->dropped);
	g_ptr_array_unref(self->salts);
	g_free(self->server_type);
	g_free(self->server_version);
	g_free(self->folders_body);
	g_free(self->refuse_target);
	g_free(self->fail_target);
	g_free(self->key);
	g_free(self->user);
	g_free(self->password);
	g_mutex_clear(&self->lock);
	g_free(self);
}

gchar *
axis_test_navidrome_base(AxisTestNavidrome *self)
{
	return axis_test_plex_base(self->server);
}

guint
axis_test_navidrome_n_scans(AxisTestNavidrome *self)
{
	guint n;

	g_mutex_lock(&self->lock);
	n = self->scans->len;
	g_mutex_unlock(&self->lock);
	return n;
}

gchar *
axis_test_navidrome_scan(
	AxisTestNavidrome *self,
	guint              index
){
	gchar *text;

	g_mutex_lock(&self->lock);
	text = index < self->scans->len ? g_strdup(g_ptr_array_index(self->scans, index)) : NULL;
	g_mutex_unlock(&self->lock);
	return text;
}

guint
axis_test_navidrome_n_dropped(AxisTestNavidrome *self)
{
	guint n;

	g_mutex_lock(&self->lock);
	n = self->dropped->len;
	g_mutex_unlock(&self->lock);
	return n;
}

void
axis_test_navidrome_scan_for(
	AxisTestNavidrome *self,
	guint              ms
){
	g_mutex_lock(&self->lock);
	self->scanning_until = g_get_monotonic_time() + (gint64)ms * 1000;
	g_mutex_unlock(&self->lock);
}

gchar *
axis_test_navidrome_request_lines(AxisTestNavidrome *self)
{
	g_autoptr(GPtrArray) requests = axis_test_plex_requests(self->server);
	GString *out = g_string_new(NULL);
	guint i;

	for (i = 0; i < requests->len; i++) {
		const gchar *text = g_ptr_array_index(requests, i);
		const gchar *end = strchr(text, '\n');

		g_string_append_len(out, text, end != NULL ? (gssize)(end - text) : (gssize)strlen(text));
		g_string_append_c(out, '\n');
	}
	return g_string_free(out, FALSE);
}
