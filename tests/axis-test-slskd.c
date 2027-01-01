/*
 * axis-test-slskd.c - test support: a stand-in for slskd's API v0, on loopback
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "axis-test-slskd.h"

#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>

#include "library/axis-library-name.h"
#include "probe/axis-probe-json.h"

#define API "/api/v0"

/* ── Answers ────────────────────────────────────────────────────── */

static void
answer_text(
	AxisTestPlexAnswer *answer,
	guint               status,
	const gchar        *type,
	const gchar        *text
){
	answer->status = status;
	answer->content_type = g_strdup(type);
	answer->body = g_bytes_new(text, strlen(text));
}

static void
answer_json(
	AxisTestPlexAnswer *answer,
	guint               status,
	GString            *json
){
	answer->status = status;
	answer->content_type = g_strdup("application/json; charset=utf-8");
	answer->body = g_string_free_to_bytes(json);
}

/* "name":"text", with a comma before all but the first of an object. */
static void
put_text(
	GString     *json,
	const gchar *name,
	const gchar *text
){
	if (text == NULL)
		return;	/* (slskd leaves out a member that is null) */
	if (json->str[json->len - 1] != '{')
		g_string_append_c(json, ',');
	g_string_append_printf(json, "\"%s\":", name);
	axis_library_json_append_string(json, text);
}

static void
put_raw(
	GString     *json,
	const gchar *name,
	const gchar *format,
	...
) G_GNUC_PRINTF(3, 4);

static void
put_raw(
	GString     *json,
	const gchar *name,
	const gchar *format,
	...
){
	va_list ap;

	if (json->str[json->len - 1] != '{')
		g_string_append_c(json, ',');
	g_string_append_printf(json, "\"%s\":", name);
	va_start(ap, format);
	g_string_append_vprintf(json, format, ap);
	va_end(ap);
}

static const gchar *
yes_no(gboolean on)
{
	return on ? "true" : "false";
}

static gboolean
has_ended(const AxisTestSlskdTransfer *transfer)
{
	return g_str_has_prefix(transfer->state, "Completed");
}

static gchar *
time_text(gint64 unix_s)
{
	g_autoptr(GDateTime) when = g_date_time_new_from_unix_utc(unix_s);
	g_autofree gchar *text = g_date_time_format(when, "%Y-%m-%dT%H:%M:%S");

	return g_strconcat(text, ".1234567Z", NULL);
}

static void
append_transfer(
	GString                     *json,
	const AxisTestSlskdTransfer *transfer
){
	g_autofree gchar *now = time_text(g_get_real_time() / G_USEC_PER_SEC);

	g_string_append_c(json, '{');
	put_text(json, "id", transfer->id);
	put_text(json, "batchId", transfer->batch);
	put_text(json, "username", transfer->user);
	put_text(json, "direction", "Download");
	put_text(json, "filename", transfer->name);
	put_raw(json, "size", "%" G_GINT64_FORMAT, transfer->size);
	put_raw(json, "startOffset", "0");
	put_text(json, "state", transfer->state);
	put_text(json, "requestedAt", now);
	put_text(json, "enqueuedAt", now);
	if (transfer->ended_s != 0) {
		g_autofree gchar *ended = time_text(transfer->ended_s);

		put_text(json, "endedAt", ended);
	}
	put_raw(json, "bytesTransferred", "%" G_GINT64_FORMAT, transfer->done);
	put_raw(json, "averageSpeed", "%s", g_str_has_prefix(transfer->state, "InProgress") ? "1024.5" : "0");
	put_text(json, "exception", transfer->exception);
	put_raw(json, "removed", "%s", yes_no(transfer->removed));
	g_string_append_c(json, '}');
}

static void
append_batch(
	AxisTestSlskd            *self,
	GString                  *json,
	const AxisTestSlskdBatch *batch
){
	gboolean first = TRUE;
	guint i;

	g_string_append_c(json, '{');
	put_text(json, "id", batch->id);
	put_text(json, "searchId", batch->search);
	put_text(json, "username", batch->user);
	put_text(json, "direction", "Download");
	put_raw(json, "options", "{");
	put_text(json, "destination", batch->destination);
	g_string_append_c(json, '}');
	put_raw(json, "transfers", "[");
	for (i = 0; i < self->transfers->len; i++) {
		const AxisTestSlskdTransfer *transfer = g_ptr_array_index(self->transfers, i);

		if (g_strcmp0(transfer->batch, batch->id) != 0)
			continue;
		if (!first)
			g_string_append_c(json, ',');
		first = FALSE;
		append_transfer(json, transfer);
	}
	g_string_append(json, "]}");
}

static void
append_state(
	AxisTestSlskd *self,
	GString       *json
){
	g_autofree gchar *version = g_strdup(self->version);

	g_strdelimit(version, "\"", ' ');
	g_strstrip(version);
	g_string_append(json, "{");
	put_raw(json, "version", "{\"full\":\"%s+abc\",\"current\":\"%s\",\"isUpdateAvailable\":false}", version, version);
	put_raw(json, "pendingReconnect", "false");
	put_raw(json, "server", "{\"address\":\"vps.slsknet.example\",\"ipEndPoint\":\"%s:2271\",\"state\":\"%s\","
		"\"isConnected\":%s,\"isConnecting\":%s,\"isLoggedIn\":%s,\"isLoggingIn\":false,\"isTransitioning\":false}",
		AXIS_TEST_SLSKD_VPN, self->logged_in ? "Connected, LoggedIn" : self->connecting ? "Connecting" : "Disconnected",
		yes_no(self->logged_in), yes_no(self->connecting), yes_no(self->logged_in));
	put_raw(json, "connectionWatchdog", "{\"isEnabled\":%s,\"isAttemptingConnection\":%s,\"isAwaitingVpn\":%s",
		yes_no(self->watchdog), yes_no(self->watchdog_trying), yes_no(self->watchdog_vpn));
	put_text(json, "nextAttemptAt", self->next_attempt);
	g_string_append_c(json, '}');
	put_raw(json, "vpn", "{\"isReady\":true,\"publicIPAddress\":\"%s\"}", AXIS_TEST_SLSKD_VPN);
	put_raw(json, "user", "{\"username\":\"%s\",\"statistics\":{}}", AXIS_TEST_SLSKD_ACCOUNT);
	put_raw(json, "shares", "{\"directories\":%d,\"files\":%d,\"ready\":true}", self->shared_folders, self->shared_files);
	put_raw(json, "rooms", "[\"a made-up room\"]");
	put_raw(json, "users", "[]");
	g_string_append_c(json, '}');
}

/* ── Its parts ──────────────────────────────────────────────────── */

static AxisTestSlskdSearch *
find_search(
	AxisTestSlskd *self,
	const gchar   *id
){
	guint i;

	for (i = 0; i < self->searches->len; i++) {
		AxisTestSlskdSearch *search = g_ptr_array_index(self->searches, i);

		if (g_ascii_strcasecmp(search->id, id) == 0)
			return search;
	}
	return NULL;
}

static AxisTestSlskdBatch *
find_batch(
	AxisTestSlskd *self,
	const gchar   *id
){
	guint i;

	for (i = 0; i < self->batches->len; i++) {
		AxisTestSlskdBatch *batch = g_ptr_array_index(self->batches, i);

		if (g_ascii_strcasecmp(batch->id, id) == 0)
			return batch;
	}
	return NULL;
}

static AxisTestSlskdTransfer *
add_transfer(
	AxisTestSlskd *self,
	const gchar   *batch,
	const gchar   *user,
	const gchar   *name,
	gint64         size,
	const gchar   *state
){
	AxisTestSlskdTransfer *transfer = g_new0(AxisTestSlskdTransfer, 1);
	guint i;

	for (i = 0; i < self->transfers->len; i++) {
		AxisTestSlskdTransfer *other = g_ptr_array_index(self->transfers, i);

		if (strcmp(other->user, user) == 0 && strcmp(other->name, name) == 0)
			other->removed = TRUE;
	}
	transfer->id = g_uuid_string_random();
	transfer->batch = g_strdup(batch);
	transfer->user = g_strdup(user);
	transfer->name = g_strdup(name);
	transfer->size = size;
	transfer->state = g_strdup(state);
	g_ptr_array_add(self->transfers, transfer);
	return transfer;
}

static gboolean
in_progress(
	AxisTestSlskd *self,
	const gchar   *user,
	const gchar   *name
){
	guint i;

	for (i = 0; i < self->transfers->len; i++) {
		const AxisTestSlskdTransfer *transfer = g_ptr_array_index(self->transfers, i);

		if (!has_ended(transfer) && strcmp(transfer->user, user) == 0 && strcmp(transfer->name, name) == 0)
			return TRUE;
	}
	return FALSE;
}

/* ── The calls ──────────────────────────────────────────────────── */

static void
post_search(
	AxisTestSlskd       *self,
	const AxisJsonNode  *root,
	AxisTestPlexAnswer  *answer
){
	const gchar *id = axis_json_string(axis_json_member(root, "id"));
	const gchar *text = axis_json_string(axis_json_member(root, "searchText"));
	AxisTestSlskdSearch *search;
	GString *json;

	if (self->search_busy > 0) {
		self->search_busy--;
		answer_text(answer, 429, "application/json", "\"Only one concurrent operation is permitted.\"");
		return;
	}
	if (self->search_status != 0) {
		self->logged_in = self->logged_in && !self->search_logs_out;
		answer_text(answer, self->search_status, "application/json", "\"made up\"");
		return;
	}
	if (id == NULL || text == NULL || text[0] == '\0' || find_search(self, id) != NULL) {
		answer_text(answer, 400, "application/json", "\"The search is not one that can be made\"");
		return;
	}
	search = g_new0(AxisTestSlskdSearch, 1);
	search->id = g_strdup(id);
	search->text = g_strdup(text);
	search->state = g_strdup(self->logged_in ? "Requested" : "Completed, Errored");
	search->complete = !self->logged_in;
	search->polls = self->search_polls;
	search->answers = g_strdup(self->search_answers);
	search->responses = self->search_responses;
	g_ptr_array_add(self->searches, search);
	if (!self->logged_in) {
		answer_text(answer, 409, "application/json",
			"\"The server connection must be connected and logged in to perform a search\"");
		return;
	}
	json = g_string_new("{");
	put_text(json, "id", search->id);
	put_text(json, "searchText", search->text);
	put_text(json, "state", search->state);
	put_raw(json, "isComplete", "false");
	g_string_append_c(json, '}');
	answer_json(answer, 200, json);
}

static void
get_search(
	AxisTestSlskd        *self,
	AxisTestSlskdSearch  *search,
	AxisTestPlexAnswer   *answer
){
	GString *json;

	if (!search->complete) {
		if (search->cancelled && !self->search_stuck) {
			search->complete = TRUE;
			axis_test_slskd_set(&search->state, "Completed, Cancelled");
		} else if (search->polls == 0) {
			search->complete = TRUE;
			axis_test_slskd_set(&search->state, "Completed, TimedOut");
		} else {
			if (search->polls > 0)
				search->polls--;
			axis_test_slskd_set(&search->state, "InProgress");
		}
	}
	json = g_string_new("{");
	put_text(json, "id", search->id);
	put_text(json, "searchText", search->text);
	put_text(json, "state", search->state);
	put_raw(json, "isComplete", "%s", yes_no(search->complete));
	put_raw(json, "responseCount", "%u", search->responses);
	put_raw(json, "fileCount", "%u", search->responses * 10);
	put_raw(json, "lockedFileCount", "0");
	g_string_append_c(json, '}');
	answer_json(answer, 200, json);
}

static void
post_batch(
	AxisTestSlskd       *self,
	const AxisJsonNode  *root,
	AxisTestPlexAnswer  *answer
){
	AxisTestSlskdBatchPlan plan = { 201, -1, NULL };
	const gchar *id = axis_json_string(axis_json_member(root, "id"));
	const gchar *user = axis_json_string(axis_json_member(root, "username"));
	const AxisJsonNode *files = axis_json_member(root, "files");
	AxisTestSlskdBatch *batch;
	GString *failures;
	GString *json;
	guint made = 0;
	guint failed = 0;
	guint i;

	if (self->plans->len > 0) {
		plan = g_array_index(self->plans, AxisTestSlskdBatchPlan, 0);
		g_array_remove_index(self->plans, 0);
	}
	if (id == NULL || user == NULL || axis_json_type(files) != AXIS_JSON_ARRAY) {
		answer_text(answer, 400, "application/json", "\"The batch is not one that can be made\"");
		return;
	}
	if (find_batch(self, id) != NULL) {
		answer_text(answer, 409, "application/json", "\"A batch with that id exists\"");
		return;
	}
	if (!self->logged_in && plan.status == 201) {
		answer_text(answer, 500, "application/json",
			"\"The server connection must be connected and logged in to fetch user endpoint\"");
		return;
	}
	if (plan.make == -2) {
		if (plan.status == 0)
			answer->hang = TRUE;
		else
			answer_text(answer, plan.status, "application/json", plan.message != NULL ? plan.message : "\"made up\"");
		return;
	}
	batch = g_new0(AxisTestSlskdBatch, 1);
	batch->id = g_strdup(id);
	batch->user = g_strdup(user);
	batch->search = g_strdup(axis_json_string(axis_json_member(root, "searchId")));
	batch->destination = g_strdup(axis_json_string(axis_json_member(axis_json_member(root, "options"), "destination")));
	g_ptr_array_add(self->batches, batch);
	if (self->logout_after > 0 && --self->logout_after == 0)
		self->logged_in = FALSE;
	failures = g_string_new("[");
	for (i = 0; i < axis_json_length(files); i++) {
		const AxisJsonNode *file = axis_json_element(files, i);
		const gchar *name = axis_json_string(axis_json_member(file, "filename"));
		gboolean busy = in_progress(self, user, name);
		gint64 size = 0;

		axis_json_get_integer(axis_json_member(file, "size"), 0, G_MAXINT64 / 2, &size);
		if (!busy && (plan.make < 0 || made < (guint)plan.make)) {
			add_transfer(self, id, user, name, size, "Queued, Remotely");
			made++;
			continue;
		}
		g_string_append(failures, failed++ > 0 ? ",{" : "{");
		put_text(failures, "filename", name);
		put_text(failures, "message", busy ? "Skipped: Already in progress" : plan.message != NULL ? plan.message :
			"made up");
		g_string_append_c(failures, '}');
	}
	g_string_append_c(failures, ']');
	if (plan.status == 0) {
		answer->hang = TRUE;
	} else if (plan.status >= 400) {
		answer_text(answer, plan.status, "application/json", plan.message != NULL ? plan.message : "\"made up\"");
	} else {
		json = g_string_new("{\"batch\":");
		append_batch(self, json, batch);
		g_string_append_printf(json, ",\"failures\":%s}", failures->str);
		answer_json(answer, failed == 0 ? 201 : made > 0 ? 207 : 200, json);
	}
	g_string_free(failures, TRUE);
}

static void
get_batch(
	AxisTestSlskd       *self,
	const gchar         *id,
	AxisTestPlexAnswer  *answer
){
	AxisTestSlskdBatch *batch = find_batch(self, id);
	GString *json;
	guint i;

	if (self->batch_status != 0) {
		answer_text(answer, self->batch_status, "application/json", "\"made up\"");
		return;
	}
	if (batch == NULL) {
		answer_text(answer, 404, "application/json", "");
		return;
	}
	for (i = 0; i < self->transfers->len; i++) {
		AxisTestSlskdTransfer *transfer = g_ptr_array_index(self->transfers, i);

		if (transfer->cancelling > 0 && g_strcmp0(transfer->batch, batch->id) == 0 && --transfer->cancelling == 0) {
			axis_test_slskd_set(&transfer->state, "Completed, Cancelled");
			transfer->ended_s = g_get_real_time() / G_USEC_PER_SEC;
		}
	}
	json = g_string_new(NULL);
	append_batch(self, json, batch);
	answer_json(answer, 200, json);
}

static void
delete_transfer(
	AxisTestSlskd       *self,
	const gchar         *user,
	const gchar         *id,
	const gchar         *query,
	AxisTestPlexAnswer  *answer
){
	guint i;

	for (i = 0; i < self->transfers->len; i++) {
		AxisTestSlskdTransfer *transfer = g_ptr_array_index(self->transfers, i);

		if (strcmp(transfer->id, id) != 0 || strcmp(transfer->user, user) != 0)
			continue;
		if (has_ended(transfer)) {
			if (g_strcmp0(query, "remove=true") == 0)
				transfer->removed = TRUE;
		} else if (transfer->cancelling == 0) {
			transfer->cancelling = self->cancel_reads;
		}
	}
	answer_text(answer, 204, NULL, "");
}

/* The files directly in a folder of the downloads folder. */
static void
get_files(
	AxisTestSlskd       *self,
	const gchar         *coded,
	AxisTestPlexAnswer  *answer
){
	gsize length = 0;
	g_autofree guchar *bytes = g_base64_decode(coded, &length);
	g_autofree gchar *folder = g_strndup((const gchar *)bytes, length);
	g_autofree gchar *path = g_build_filename(self->downloads, folder, NULL);
	g_autoptr(GDir) dir = NULL;
	const gchar *name;
	GString *files;
	GString *folders;
	GString *json;

	if (strstr(folder, "..") != NULL) {
		answer_text(answer, 403, NULL, "");
		return;
	}
	dir = g_dir_open(path, 0, NULL);
	if (dir == NULL) {
		answer_text(answer, 404, NULL, "");
		return;
	}
	files = g_string_new("[");
	folders = g_string_new("[");
	while ((name = g_dir_read_name(dir)) != NULL) {
		g_autofree gchar *full = g_build_filename(path, name, NULL);
		struct stat st;
		GString *to;

		if (lstat(full, &st) != 0)
			continue;
		to = S_ISDIR(st.st_mode) ? folders : files;
		g_string_append(to, to->len > 1 ? ",{" : "{");
		put_text(to, "name", name);
		put_text(to, "fullName", name);
		put_text(to, "attributes", "Normal");
		if (!S_ISDIR(st.st_mode))
			put_raw(to, "length", "%" G_GINT64_FORMAT, (gint64)st.st_size);
		g_string_append_c(to, '}');
	}
	json = g_string_new("{");
	put_text(json, "name", folder);
	put_text(json, "fullName", "");
	put_raw(json, "files", "%s]", files->str);
	put_raw(json, "directories", "%s]", folders->str);
	g_string_append_c(json, '}');
	g_string_free(files, TRUE);
	g_string_free(folders, TRUE);
	answer_json(answer, 200, json);
}

/* ── The dispatch ───────────────────────────────────────────────── */

static void
note(
	AxisTestSlskd              *self,
	const AxisTestPlexRequest  *request,
	const gchar                *what
){
	gsize length = 0;
	const gchar *body = request->body != NULL ? g_bytes_get_data(request->body, &length) : NULL;

	g_ptr_array_add(self->calls, g_strdup_printf("%s " API "%s", request->method, what));
	g_ptr_array_add(self->bodies, g_strndup(body != NULL ? body : "", length));
}

static void
dispatch(
	AxisTestSlskd              *self,
	const AxisTestPlexRequest  *request,
	AxisTestPlexAnswer         *answer
){
	g_autofree gchar *root = g_strconcat(self->prefix, API "/", NULL);
	g_autoptr(AxisJsonDoc) doc = NULL;
	g_auto(GStrv) part = NULL;
	const AxisJsonNode *body = NULL;
	const gchar *method = request->method;
	gsize length = 0;
	const gchar *data = request->body != NULL ? g_bytes_get_data(request->body, &length) : NULL;
	guint n;

#define IS(verb, count) (strcmp(method, verb) == 0 && n == (count))
#define AT(i, text)     (strcmp(part[i], text) == 0)

	if (self->down) {
		note(self, request, "?");
		answer->hang = TRUE;
		return;
	}
	if (!g_str_has_prefix(request->path, root)) {
		self->unknown++;
		note(self, request, request->path);
		answer_text(answer, 404, NULL, "");
		return;
	}
	part = g_strsplit(request->path + strlen(root), "/", -1);
	n = g_strv_length(part);
	if (IS("GET", 2) && AT(0, "session") && AT(1, "enabled")) {
		note(self, request, "/session/enabled");
		answer_text(answer, 200, "application/json", yes_no(!self->auth_off));
		return;
	}
	if (!self->auth_off && g_strcmp0(axis_test_plex_request_header(request, "X-API-Key"), self->key) != 0) {
		self->without_key++;
		note(self, request, "/refused");
		answer_text(answer, 401, NULL, "");
		return;
	}
	if (IS("GET", 2) && AT(0, "application") && AT(1, "version")) {
		note(self, request, "/application/version");
		answer_text(answer, 200, "application/json", self->version);
		return;
	}
	if (IS("GET", 1) && AT(0, "application")) {
		note(self, request, "/application");
		if (self->fail_state != 0) {
			answer_text(answer, self->fail_state, NULL, "");
		} else {
			GString *json = g_string_new(NULL);

			append_state(self, json);
			answer_json(answer, 200, json);
		}
		return;
	}
	if (length > 0) {
		doc = axis_json_parse(data, length, NULL);
		body = doc != NULL ? axis_json_doc_get_root(doc) : NULL;
	}
	if (n >= 1 && AT(0, "searches") && n <= 3) {
		AxisTestSlskdSearch *search = n > 1 ? find_search(self, part[1]) : NULL;

		note(self, request, n == 1 ? "/searches" : n == 2 ? "/searches/{id}" : "/searches/{id}/responses");
		if (self->relay_agent) {
			answer_text(answer, 403, NULL, "");
		} else if (IS("POST", 1)) {
			post_search(self, body, answer);
		} else if (n == 1 || (n == 3 && (!AT(2, "responses") || strcmp(method, "GET") != 0))) {
			self->unknown++;
			answer_text(answer, 405, NULL, "");
		} else if (search == NULL) {
			answer_text(answer, strcmp(method, "DELETE") == 0 && self->delete_status != 0 ? self->delete_status : 404, NULL,
				"");
		} else if (n == 3) {
			/* (Saved only when it has completed.) */
			answer_text(answer, 200, "application/json", search->complete && search->answers != NULL ? search->answers :
				"[]");
		} else if (strcmp(method, "GET") == 0) {
			get_search(self, search, answer);
		} else if (strcmp(method, "PUT") == 0) {
			search->cancelled = TRUE;
			answer_text(answer, 200, NULL, "");
		} else if (strcmp(method, "DELETE") == 0 && self->delete_status != 0) {
			answer_text(answer, self->delete_status, NULL, "");
		} else if (strcmp(method, "DELETE") == 0) {
			g_ptr_array_remove(self->searches, search);
			answer_text(answer, 204, NULL, "");
		} else {
			self->unknown++;
			answer_text(answer, 405, NULL, "");
		}
		return;
	}
	if (IS("POST", 3) && AT(0, "users") && AT(2, "directory")) {
		note(self, request, "/users/{user}/directory");
		if (self->relay_agent)
			answer_text(answer, 403, NULL, "");
		else if (self->folder_status == G_MAXUINT)
			answer->hang = TRUE;
		else if (self->folder_status != 0)
			answer_text(answer, self->folder_status, NULL, "");
		else if (self->folder_answer == NULL)
			answer_text(answer, 404, NULL, "");
		else
			answer_text(answer, 200, "application/json", self->folder_answer);
		return;
	}
	if (n >= 3 && AT(0, "transfers") && AT(1, "downloads")) {
		if (IS("POST", 3) && AT(2, "batches")) {
			note(self, request, "/transfers/downloads/batches");
			if (self->relay_agent)
				answer_text(answer, 403, NULL, "");
			else
				post_batch(self, body, answer);
			return;
		}
		if (IS("GET", 4) && AT(2, "batches")) {
			note(self, request, "/transfers/downloads/batches/{id}");
			get_batch(self, part[3], answer);
			return;
		}
		if (IS("DELETE", 4) && !AT(2, "batches")) {
			g_autofree gchar *user = g_uri_unescape_string(part[2], NULL);

			note(self, request, "/transfers/downloads/{user}/{id}");
			delete_transfer(self, user != NULL ? user : "", part[3], request->query, answer);
			return;
		}
	}
	if (IS("GET", 4) && AT(0, "files") && AT(1, "downloads") && AT(2, "directories")) {
		g_autofree gchar *coded = g_uri_unescape_string(part[3], NULL);

		note(self, request, "/files/downloads/directories/{folder}");
		get_files(self, coded != NULL ? coded : "", answer);
		return;
	}
	self->unknown++;
	note(self, request, request->path + strlen(root) - 1);
	answer_text(answer, 404, NULL, "");
#undef IS
#undef AT
}

static void
handle(
	const AxisTestPlexRequest *request,
	AxisTestPlexAnswer        *answer,
	gpointer                   user_data
){
	AxisTestSlskd *self = user_data;

	g_mutex_lock(&self->lock);
	dispatch(self, request, answer);
	g_mutex_unlock(&self->lock);
}

/* ── For the tests ──────────────────────────────────────────────── */

static void
search_free(gpointer data)
{
	AxisTestSlskdSearch *search = data;

	g_free(search->id);
	g_free(search->text);
	g_free(search->state);
	g_free(search->answers);
	g_free(search);
}

static void
batch_free(gpointer data)
{
	AxisTestSlskdBatch *batch = data;

	g_free(batch->id);
	g_free(batch->user);
	g_free(batch->search);
	g_free(batch->destination);
	g_free(batch);
}

static void
transfer_free(gpointer data)
{
	AxisTestSlskdTransfer *transfer = data;

	g_free(transfer->id);
	g_free(transfer->batch);
	g_free(transfer->user);
	g_free(transfer->name);
	g_free(transfer->state);
	g_free(transfer->exception);
	g_free(transfer);
}

AxisTestSlskd *
axis_test_slskd_new(
	const gchar *key,
	const gchar *downloads
){
	AxisTestSlskd *self = g_new0(AxisTestSlskd, 1);

	g_mutex_init(&self->lock);
	self->key = g_strdup(key);
	self->downloads = g_strdup(downloads);
	self->prefix = g_strdup("");
	self->version = g_strdup("\"0.26.2\"");
	self->logged_in = TRUE;
	self->watchdog = TRUE;
	self->shared_folders = 3;
	self->shared_files = 41;
	self->search_polls = 1;
	self->search_answers = g_strdup("[]");
	self->cancel_reads = 2;
	self->searches = g_ptr_array_new_with_free_func(search_free);
	self->batches = g_ptr_array_new_with_free_func(batch_free);
	self->transfers = g_ptr_array_new_with_free_func(transfer_free);
	self->plans = g_array_new(FALSE, TRUE, sizeof(AxisTestSlskdBatchPlan));
	self->calls = g_ptr_array_new_with_free_func(g_free);
	self->bodies = g_ptr_array_new_with_free_func(g_free);
	self->server = axis_test_plex_new();
	g_assert_nonnull(self->server);
	self->base = axis_test_plex_base(self->server);
	axis_test_plex_set_handler(self->server, handle, self);
	return self;
}

void
axis_test_slskd_free(AxisTestSlskd *self)
{
	if (self == NULL)
		return;
	axis_test_plex_free(self->server);
	g_ptr_array_unref(self->searches);
	g_ptr_array_unref(self->batches);
	g_ptr_array_unref(self->transfers);
	g_array_unref(self->plans);
	g_ptr_array_unref(self->calls);
	g_ptr_array_unref(self->bodies);
	g_free(self->base);
	g_free(self->prefix);
	g_free(self->key);
	g_free(self->version);
	g_free(self->downloads);
	g_free(self->next_attempt);
	g_free(self->search_answers);
	g_free(self->folder_answer);
	g_mutex_clear(&self->lock);
	g_free(self);
}

void
axis_test_slskd_lock(AxisTestSlskd *self)
{
	g_mutex_lock(&self->lock);
}

void
axis_test_slskd_unlock(AxisTestSlskd *self)
{
	g_mutex_unlock(&self->lock);
}

void
axis_test_slskd_set(
	gchar       **field,
	const gchar  *text
){
	gchar *old = *field;

	*field = g_strdup(text);
	g_free(old);
}

void
axis_test_slskd_plan(
	AxisTestSlskd *self,
	guint          status,
	gint           make,
	const gchar   *message
){
	AxisTestSlskdBatchPlan plan = { status, make, message };

	g_mutex_lock(&self->lock);
	g_array_append_val(self->plans, plan);
	g_mutex_unlock(&self->lock);
}

static gboolean
is_call(
	const gchar *made,
	const gchar *call
){
	gsize n = strlen(call);

	return n > 0 && call[n - 1] == '*' ? strncmp(made, call, n - 1) == 0 : strcmp(made, call) == 0;
}

guint
axis_test_slskd_count(
	AxisTestSlskd *self,
	const gchar   *call
){
	guint n = 0;
	guint i;

	g_mutex_lock(&self->lock);
	for (i = 0; i < self->calls->len; i++) {
		if (is_call(g_ptr_array_index(self->calls, i), call))
			n++;
	}
	g_mutex_unlock(&self->lock);
	return n;
}

const gchar *
axis_test_slskd_last_body(
	AxisTestSlskd *self,
	const gchar   *call
){
	const gchar *body = "";
	guint i;

	g_mutex_lock(&self->lock);
	for (i = 0; i < self->calls->len; i++) {
		if (is_call(g_ptr_array_index(self->calls, i), call))
			body = g_ptr_array_index(self->bodies, i);
	}
	g_mutex_unlock(&self->lock);
	return body;
}

void
axis_test_slskd_forget_calls(AxisTestSlskd *self)
{
	g_mutex_lock(&self->lock);
	g_ptr_array_set_size(self->calls, 0);
	g_ptr_array_set_size(self->bodies, 0);
	g_mutex_unlock(&self->lock);
}

AxisTestSlskdTransfer *
axis_test_slskd_transfer(
	AxisTestSlskd *self,
	guint          index
){
	g_assert_cmpuint(index, <, self->transfers->len);
	return g_ptr_array_index(self->transfers, index);
}

AxisTestSlskdTransfer *
axis_test_slskd_add_persons(
	AxisTestSlskd *self,
	const gchar   *user,
	const gchar   *name,
	const gchar   *state
){
	AxisTestSlskdTransfer *transfer;

	g_mutex_lock(&self->lock);
	transfer = add_transfer(self, NULL, user, name, 1000, state);
	g_mutex_unlock(&self->lock);
	return transfer;
}

void
axis_test_slskd_move(
	AxisTestSlskd         *self,
	AxisTestSlskdTransfer *transfer,
	const gchar           *state,
	const gchar           *exception
){
	g_mutex_lock(&self->lock);
	axis_test_slskd_set(&transfer->state, state);
	axis_test_slskd_set(&transfer->exception, exception);
	transfer->ended_s = has_ended(transfer) ? g_get_real_time() / G_USEC_PER_SEC : 0;
	g_mutex_unlock(&self->lock);
}

void
axis_test_slskd_succeed(
	AxisTestSlskd         *self,
	AxisTestSlskdTransfer *transfer,
	gboolean               placed
){
	g_mutex_lock(&self->lock);
	axis_test_slskd_set(&transfer->state, "Completed, Succeeded");
	transfer->done = transfer->size;
	transfer->ended_s = g_get_real_time() / G_USEC_PER_SEC;
	if (placed) {
		const AxisTestSlskdBatch *batch = transfer->batch != NULL ? find_batch(self, transfer->batch) : NULL;
		const gchar *name = strrchr(transfer->name, '\\');
		g_autofree gchar *folder = g_build_filename(self->downloads, batch != NULL ? batch->destination : "elsewhere", NULL);
		g_autofree gchar *path = g_build_filename(folder, name != NULL ? name + 1 : transfer->name, NULL);
		g_autofree gchar *bytes = g_malloc0((gsize)transfer->size + 1);

		g_assert_cmpint(g_mkdir_with_parents(folder, 0755), ==, 0);
		g_assert_true(g_file_set_contents(path, bytes, (gssize)transfer->size, NULL));
	}
	g_mutex_unlock(&self->lock);
}

void
axis_test_slskd_succeed_all(
	AxisTestSlskd *self,
	gboolean       placed
){
	guint i;

	for (i = 0; i < self->transfers->len; i++) {
		AxisTestSlskdTransfer *transfer = g_ptr_array_index(self->transfers, i);

		if (transfer->batch != NULL && !has_ended(transfer))
			axis_test_slskd_succeed(self, transfer, placed);
	}
}

void
axis_test_slskd_restart(AxisTestSlskd *self)
{
	guint i;

	g_mutex_lock(&self->lock);
	self->logged_in = FALSE;
	for (i = 0; i < self->transfers->len; i++) {
		AxisTestSlskdTransfer *transfer = g_ptr_array_index(self->transfers, i);

		if (has_ended(transfer))
			continue;
		axis_test_slskd_set(&transfer->state, "Completed, Errored");
		axis_test_slskd_set(&transfer->exception, "Application shut down");
		transfer->ended_s = g_get_real_time() / G_USEC_PER_SEC;
		transfer->cancelling = 0;
		transfer->again = TRUE;
	}
	for (i = 0; i < self->searches->len; i++) {
		AxisTestSlskdSearch *search = g_ptr_array_index(self->searches, i);

		if (search->complete)
			continue;
		search->complete = TRUE;
		search->responses = 0;
		axis_test_slskd_set(&search->state, "Completed, TimedOut");
		axis_test_slskd_set(&search->answers, "[]");
	}
	g_mutex_unlock(&self->lock);
}

void
axis_test_slskd_login(AxisTestSlskd *self)
{
	guint n;
	guint i;

	g_mutex_lock(&self->lock);
	self->logged_in = TRUE;
	n = self->transfers->len;
	for (i = 0; i < n; i++) {
		AxisTestSlskdTransfer *transfer = g_ptr_array_index(self->transfers, i);

		if (transfer->again && !transfer->removed)
			add_transfer(self, NULL, transfer->user, transfer->name, transfer->size, "Queued, Remotely");
		transfer->again = FALSE;
	}
	g_mutex_unlock(&self->lock);
}
