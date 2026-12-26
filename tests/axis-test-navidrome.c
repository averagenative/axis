/*
 * axis-test-navidrome.c - test support: a stand-in for Navidrome
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "axis-test-navidrome.h"

#include <string.h>

#define HEAD "{\"subsonic-response\":{\"status\":\"ok\",\"version\":\"1.16.1\",\"type\":\"navidrome\"," \
	"\"serverVersion\":\"0.99.0-test\",\"openSubsonic\":true"

static GHashTable *
decode(const gchar *text)
{
	g_autoptr(GError) error = NULL;
	GHashTable *table;

	if (text == NULL || text[0] == '\0')
		return g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	table = g_uri_parse_params(text, -1, "&", G_URI_PARAMS_NONE, &error);
	return table != NULL ? table : g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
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
answer_error(
	AxisTestPlexAnswer *answer,
	gint                code
){
	g_autofree gchar *json = g_strdup_printf("{\"subsonic-response\":{\"status\":\"failed\",\"version\":\"1.16.1\","
		"\"type\":\"navidrome\",\"serverVersion\":\"0.99.0-test\",\"openSubsonic\":true,"
		"\"error\":{\"code\":%d,\"message\":\"the server's own words, which may hold %s\"}}}", code,
		AXIS_TEST_NAVIDROME_KEY);

	answer_json(answer, 200, json);
}

/* Whether the credential in @fields is one the stand-in takes. */
static gboolean
credential_ok(
	AxisTestNavidrome *self,
	GHashTable        *fields
){
	const gchar *key = g_hash_table_lookup(fields, "apiKey");
	const gchar *user = g_hash_table_lookup(fields, "u");
	const gchar *token = g_hash_table_lookup(fields, "t");
	const gchar *salt = g_hash_table_lookup(fields, "s");

	if (self->refuse)
		return FALSE;
	if (key != NULL)
		return self->key != NULL && g_strcmp0(key, self->key) == 0;
	if (user != NULL && token != NULL && salt != NULL && self->user != NULL && self->password != NULL) {
		g_autofree gchar *joined = g_strconcat(self->password, salt, NULL);
		g_autofree gchar *want = g_compute_checksum_for_string(G_CHECKSUM_MD5, joined, -1);

		g_mutex_lock(&self->lock);
		g_ptr_array_add(self->salts, g_strdup(salt));
		g_mutex_unlock(&self->lock);
		return g_strcmp0(user, self->user) == 0 && g_ascii_strcasecmp(token, want) == 0;
	}
	return FALSE;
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
	    g_hash_table_contains(in_query, "u")) {
		g_mutex_lock(&self->lock);
		self->credential_in_address++;
		g_mutex_unlock(&self->lock);
	}
	if (g_strcmp0(request->path, "/rest/getOpenSubsonicExtensions") == 0) {
		g_autofree gchar *json = g_strdup_printf(HEAD ",\"openSubsonicExtensions\":[{\"name\":\"songLyrics\","
			"\"versions\":[1]}%s%s]}}", self->form_post ? ",{\"name\":\"formPost\",\"versions\":[1]}" : "",
			self->api_key ? ",{\"name\":\"apiKeyAuthentication\",\"versions\":[1]}" : "");

		answer_json(answer, 200, json);
		return;
	}
	if (!credential_ok(self, fields)) {
		answer_error(answer, 40);
		return;
	}
	if (g_strcmp0(request->path, "/rest/ping") == 0) {
		g_mutex_lock(&self->lock);
		self->pings++;
		g_mutex_unlock(&self->lock);
		answer_json(answer, 200, HEAD "}}");
	} else if (g_strcmp0(request->path, "/rest/getMusicFolders") == 0) {
		answer_json(answer, 200, HEAD ",\"musicFolders\":{\"musicFolder\":[{\"id\":1,\"name\":\"Music\"},"
			"{\"id\":\"2\",\"name\":\"Podcasts of Sample\"}]}}}");
	} else if (g_strcmp0(request->path, "/rest/startScan") == 0) {
		const gchar *target = g_hash_table_lookup(fields, "target");

		if (self->not_admin) {
			answer_error(answer, 50);
			return;
		}
		g_mutex_lock(&self->lock);
		g_ptr_array_add(self->scans, g_strdup(target != NULL ? target : ""));
		g_mutex_unlock(&self->lock);
		answer_json(answer, 200, HEAD ",\"scanStatus\":{\"scanning\":true,\"count\":0}}}");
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
	self->salts = g_ptr_array_new_with_free_func(g_free);
	self->form_post = TRUE;
	self->api_key = TRUE;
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
	g_ptr_array_unref(self->salts);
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
