/*
 * test-slskd-live.c - Axis's download client against a real slskd
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Not part of `make test`: run by `make check-slskd`, which starts slskd in a
 * container that cannot reach the Soulseek network and has no account
 * (tests/slskd/up.sh), in turn of each pinned version, as it is, under a path
 * and as a relay agent, and runs this program with AXIS_TEST_SLSKD_URL and the
 * rest in its environment.
 *
 * It measures what the design assumes of slskd (add-music-module, design.md,
 * "Assumptions to verify"): A75, A76 for a search's state, A82, A83, A85 and
 * A91; the version's text, the key's header, what a read-only key may ask, a
 * base path, and a relay agent's 403.  What it finds is printed, and each
 * finding is asserted.  Every name here is made up.
 */

#include <glib.h>
#include <glib/gstdio.h>
#include <libsoup/soup.h>
#include <string.h>

#include "axis-test-db.h"
#include "axis-test-library.h"
#include "axis-test-storage.h"
#include "core/axis-settings.h"
#include "download/axis-download.h"
#include "download/axis-download-slskd.h"
#include "probe/axis-probe-json.h"
#include "storage/axis-storage.h"

#define BATCHES "/api/v0/transfers/downloads/batches"

typedef struct
{
	const gchar     *url;
	const gchar     *key;
	const gchar     *name;
	const gchar     *dir;
	const gchar     *version;
	const gchar     *mode;
	gboolean         based;		/* under /made-up */
	SoupSession     *session;
	AxisTestLibrary *t;
	AxisDownloads   *downloads;
	gint64           client_id;
	guint            status;	/* of the last ask() */
} Live;

static Live live;

/* One request of this program's own, past Axis: its body. */
static gchar *
ask_as(
	const gchar *key,
	const gchar *method,
	const gchar *path,
	const gchar *json
){
	g_autofree gchar *url = g_strconcat(live.url, live.based ? "/made-up" : "", path, NULL);
	g_autoptr(SoupMessage) message = soup_message_new(method, url);
	g_autoptr(GBytes) answer = NULL;
	g_autoptr(GError) error = NULL;
	gsize length = 0;
	const gchar *data;

	g_assert_nonnull(message);
	if (key != NULL)
		soup_message_headers_replace(soup_message_get_request_headers(message), "X-API-Key", key);
	if (json != NULL) {
		g_autoptr(GBytes) body = g_bytes_new(json, strlen(json));

		soup_message_set_request_body_from_bytes(message, "application/json", body);
	}
	answer = soup_session_send_and_read(live.session, message, NULL, &error);
	g_assert_no_error(error);
	live.status = soup_message_get_status(message);
	data = g_bytes_get_data(answer, &length);
	g_test_message("%s %s: %u %.*s", method, path, live.status, (int)MIN(length, 300), data != NULL ? data : "");
	return g_strndup(data != NULL ? data : "", length);
}

static gchar *
ask(
	const gchar *method,
	const gchar *path,
	const gchar *json
){
	return ask_as(live.key, method, path, json);
}

static AxisDownloadClientState
try_client(
	const gchar  *name,
	const gchar  *base_path,
	const gchar  *key,
	gchar       **note,
	gint64       *id_out
){
	AxisDownloadClientSpec spec;
	AxisDownloadTestResult result;
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) clients = NULL;
	AxisDownloadClientState state = AXIS_DOWNLOAD_CLIENT_UNCHECKED;
	gint64 volume = axis_test_library_n(live.t, "SELECT min(id) FROM volume");
	gint64 id = 0;
	guint i;

	memset(&spec, 0, sizeof(spec));
	spec.name = name;
	spec.kind = AXIS_DOWNLOAD_SLSKD_NAME;
	spec.address = live.url;
	spec.base_path = base_path;
	spec.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
	spec.enabled = TRUE;
	spec.secret = key;
	spec.downloads_folder = "/downloads";
	g_assert_true(axis_downloads_save_client(live.downloads, 0, &spec, &id, &error));
	g_assert_no_error(error);
	g_assert_true(axis_downloads_add_path_map(live.downloads, id, "/downloads", volume, "downloads", &error));
	g_assert_no_error(error);
	g_assert_true(axis_downloads_test_client(live.downloads, id, &result, &error));
	g_assert_no_error(error);
	g_test_message("%s: version %s, note: %s", name, result.version, result.note);
	g_assert_true(result.note == NULL || strstr(result.note, key) == NULL);
	if (note != NULL)
		*note = g_strdup(result.note);
	axis_download_test_result_clear(&result);
	g_assert_true(axis_downloads_list_clients(live.downloads, &clients, &error));
	for (i = 0; i < clients->len; i++) {
		const AxisDownloadClientInfo *client = g_ptr_array_index(clients, i);

		if (client->id == id)
			state = client->state;
	}
	if (id_out != NULL)
		*id_out = id;
	return state;
}

/* ── As a person runs it ────────────────────────────────────────── */

static void
test_version(void)
{
	g_autofree gchar *text = ask("GET", "/api/v0/application/version", NULL);
	g_autofree gchar *read = axis_slskd_parse_version(text, strlen(text));
	g_autofree gchar *note = NULL;

	g_assert_cmpuint(live.status, ==, 200);
	g_assert_nonnull(read);
	g_assert_true(g_str_has_prefix(read, live.version));
	g_assert_cmpint(axis_slskd_version_check(read), ==, AXIS_SLSKD_VERSION_OK);
	/* The whole test of the client: the version, the relay's probe, the
	 * folder, and that it is not logged in. */
	g_assert_cmpint(try_client("slskd", NULL, live.key, &note, &live.client_id), ==, AXIS_DOWNLOAD_CLIENT_OK);
	g_assert_nonnull(note);
	g_assert_nonnull(strstr(note, "logged in"));
}

static void
test_key_header_only(void)
{
	g_autofree gchar *wrong = g_strdup(live.key);
	g_autofree gchar *query = g_strconcat("/api/v0/application?api_key=", live.key, NULL);

	g_free(ask_as(NULL, "GET", "/api/v0/application", NULL));
	g_assert_cmpuint(live.status, ==, 401);
	wrong[39] = wrong[39] == '0' ? '1' : '0';
	g_free(ask_as(wrong, "GET", "/api/v0/application", NULL));
	g_assert_cmpuint(live.status, ==, 401);
	g_free(ask("GET", "/api/v0/application", NULL));
	g_assert_cmpuint(live.status, ==, 200);
	/* (Found, not relied on: Axis sends it in the header alone.) */
	g_free(ask_as(NULL, "GET", query, NULL));
	g_message("the key in the address instead: %u", live.status);
}

static void
test_application_shape(void)
{
	g_autofree gchar *text = ask("GET", "/api/v0/application", NULL);
	g_autoptr(AxisSlskdState) state = NULL;
	g_autoptr(GError) error = NULL;

	g_assert_cmpuint(live.status, ==, 200);
	g_assert_nonnull(strstr(text, "\"server\""));
	g_assert_nonnull(strstr(text, "\"isLoggedIn\""));
	g_assert_nonnull(strstr(text, "\"connectionWatchdog\""));
	g_assert_null(strstr(text, "\"IsLoggedIn\""));
	g_assert_true(axis_slskd_get_state(live.downloads, live.client_id, NULL, &state, &error));
	g_assert_no_error(error);
	g_assert_false(state->logged_in);
	g_message("its state: server \"%s\", watchdog %d, shares %" G_GINT64_FORMAT " folders, %" G_GINT64_FORMAT " files",
		state->server, state->watchdog_enabled, (gint64)state->shared_folders, (gint64)state->shared_files);
	g_assert_nonnull(state->server);
	g_assert_null(strstr(state->server, "LoggedIn"));
}

/* The search that the next tests look at, made by the first of them. */
static gchar *left_id;

/* A read-only key may ask (no 403), and slskd, which is not logged in, says so. */
static void
test_readonly_key_search(void)
{
	g_autofree gchar *id = g_uuid_string_random();
	g_autofree gchar *json = g_strdup_printf("{\"id\":\"%s\",\"searchText\":\"made up words\"}", id);
	g_autofree gchar *path = g_strconcat("/api/v0/searches/", id, NULL);

	g_free(ask("POST", "/api/v0/searches", json));
	g_assert_cmpuint(live.status, ==, 409);
	g_free(ask("DELETE", path, NULL));
	g_assert_cmpuint(live.status, ==, 204);
}

static void
test_search_not_logged_in(void)
{
	g_autoptr(GError) error = NULL;
	AxisSlskdAnswer answer;

	left_id = g_uuid_string_random();
	g_assert_true(axis_slskd_search_start(live.downloads, live.client_id, NULL, left_id, "made up words", &answer,
		&error));
	g_assert_no_error(error);
	g_assert_cmpint(answer, ==, AXIS_SLSKD_ANSWER_NOT_READY);
}

/* A76, A83: its record is left behind, errored, its flags as names and ", ". */
static void
test_search_left_behind(void)
{
	g_autofree gchar *path = g_strconcat("/api/v0/searches/", left_id, NULL);
	g_autofree gchar *body = ask("GET", path, NULL);
	g_autoptr(AxisSlskdSearch) search = NULL;
	g_autoptr(GError) error = NULL;
	AxisSlskdAnswer answer;

	g_assert_cmpuint(live.status, ==, 200);
	g_assert_nonnull(strstr(body, "\"Completed, Errored\""));
	g_assert_nonnull(strstr(body, "\"isComplete\":true"));
	g_assert_true(axis_slskd_search_read(live.downloads, live.client_id, NULL, left_id, &answer, &search, &error));
	g_assert_no_error(error);
	g_assert_cmpint(answer, ==, AXIS_SLSKD_ANSWER_OK);
	g_assert_true(search->complete);
	g_assert_true(search->errored);
	g_assert_true(axis_slskd_search_delete(live.downloads, live.client_id, NULL, left_id, &answer, &error));
	g_assert_no_error(error);
	g_assert_cmpint(answer, ==, AXIS_SLSKD_ANSWER_OK);
	g_free(ask("GET", path, NULL));
	g_assert_cmpuint(live.status, ==, 404);
}

static void
test_search_unknown(void)
{
	g_autofree gchar *id = g_uuid_string_random();
	g_autofree gchar *path = g_strconcat("/api/v0/searches/", id, NULL);
	g_autofree gchar *answers = g_strconcat(path, "/responses", NULL);
	g_autoptr(AxisSlskdSearch) search = NULL;
	g_autoptr(GError) error = NULL;
	AxisSlskdAnswer answer;

	g_assert_true(axis_slskd_search_read(live.downloads, live.client_id, NULL, id, &answer, &search, &error));
	g_assert_no_error(error);
	g_assert_cmpint(answer, ==, AXIS_SLSKD_ANSWER_ABSENT);
	g_assert_true(axis_slskd_search_delete(live.downloads, live.client_id, NULL, id, &answer, &error));
	g_assert_no_error(error);
	g_assert_cmpint(answer, ==, AXIS_SLSKD_ANSWER_ABSENT);
	g_assert_true(axis_slskd_search_cancel(live.downloads, live.client_id, NULL, id, &answer, &error));
	g_assert_no_error(error);
	g_free(ask("GET", answers, NULL));
	g_message("the answers of a search it does not have: %u", live.status);
}

static gchar *
batch(
	const gchar *id,
	const gchar *files,
	const gchar *destination
){
	return g_strdup_printf("{\"id\":\"%s\",\"username\":\"made-up-peer\",\"files\":[%s],\"options\":"
		"{\"destination\":\"%s\"}}", id, files, destination);
}

#define ONE_FILE "{\"filename\":\"Made Up\\\\01.flac\",\"size\":1000}"

/* A82: 500, and no batch. */
static void
test_batch_not_logged_in(void)
{
	g_autofree gchar *id = g_uuid_string_random();
	g_autofree gchar *path = g_strconcat(BATCHES "/", id, NULL);
	g_autofree gchar *body = batch(id, ONE_FILE, "axis-slskd/made-up");

	g_free(ask("POST", BATCHES, body));
	g_assert_cmpuint(live.status, ==, 500);
	g_free(ask("GET", path, NULL));
	g_assert_cmpuint(live.status, ==, 404);
}

/* One with no file, and one whose destination is outside its downloads folder. */
static void
test_batch_validation(void)
{
	g_autofree gchar *id = g_uuid_string_random();
	g_autofree gchar *path = g_strconcat(BATCHES "/", id, NULL);
	g_autofree gchar *empty = batch(id, "", "axis-slskd/made-up");
	g_autofree gchar *outside = batch(id, ONE_FILE, "../outside");

	g_free(ask("POST", BATCHES, empty));
	g_assert_cmpuint(live.status, ==, 400);
	g_free(ask("POST", BATCHES, outside));
	g_message("a destination outside its downloads folder: %u", live.status);
	g_assert_cmpuint(live.status, >=, 400);
	g_free(ask("GET", path, NULL));
	g_assert_cmpuint(live.status, ==, 404);
}

static void
test_batch_unknown(void)
{
	g_autofree gchar *id = g_uuid_string_random();
	g_autofree gchar *path = g_strconcat(BATCHES "/", id, NULL);

	g_free(ask("GET", path, NULL));
	g_assert_cmpuint(live.status, ==, 404);
}

/* A85: a file that Axis wrote is listed by its name and size. */
static void
test_files_listing(void)
{
	g_autofree gchar *id = g_uuid_string_random();
	g_autofree gchar *rel = g_strconcat("axis-slskd/", id, NULL);
	g_autofree gchar *folder = g_build_filename(live.dir, "downloads", rel, NULL);
	g_autofree gchar *file = g_build_filename(folder, "01 - Made Up S\303\266ng.flac", NULL);
	g_autofree gchar *coded = g_base64_encode((const guchar *)rel, strlen(rel));
	g_autofree gchar *escaped = g_uri_escape_string(coded, NULL, FALSE);
	g_autofree gchar *path = g_strconcat("/api/v0/files/downloads/directories/", escaped, NULL);
	g_autofree gchar *text = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) files = NULL;

	g_assert_cmpint(g_mkdir_with_parents(folder, 0755), ==, 0);
	g_assert_true(g_file_set_contents(file, "twelve bytes", 12, &error));
	text = ask("GET", path, NULL);
	g_assert_cmpuint(live.status, ==, 200);
	files = axis_slskd_parse_files(text, strlen(text));
	g_assert_nonnull(files);
	g_assert_cmpuint(files->len, ==, 1);
	g_assert_cmpstr(((const AxisSlskdPlaced *)g_ptr_array_index(files, 0))->name, ==, "01 - Made Up S\303\266ng.flac");
	g_assert_cmpint(((const AxisSlskdPlaced *)g_ptr_array_index(files, 0))->size, ==, 12);
	g_clear_pointer(&text, g_free);
	g_clear_pointer(&path, g_free);
	path = g_strdup("/api/v0/files/downloads/directories/bm90LXRoZXJl");
	g_free(ask("GET", path, NULL));
	g_assert_cmpuint(live.status, ==, 404);
}

/* A91: what it logs of a key that it refused. */
static void
test_refused_key_log(void)
{
	static const gchar wrong[] = "wxyz5e1fb0a94c7d8e2f3a6b";
	const gchar *const argv[] = { "podman", "logs", live.name, NULL };
	g_autofree gchar *out = NULL;
	g_autofree gchar *err = NULL;
	g_autoptr(GError) error = NULL;

	g_free(ask_as(wrong, "GET", "/api/v0/application", NULL));
	g_assert_cmpuint(live.status, ==, 401);
	g_usleep(G_USEC_PER_SEC);
	g_assert_true(g_spawn_sync(NULL, (gchar **)argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, &out, &err, NULL, &error));
	g_assert_no_error(error);
	g_assert_true(strstr(out, "wxyz") != NULL || strstr(err, "wxyz") != NULL);
	g_assert_null(strstr(out, "wxyz5"));
	g_assert_null(strstr(err, "wxyz5"));
	g_assert_null(strstr(out, live.key));
	/* And that it never tried to connect to Soulseek. */
	g_assert_null(strstr(out, "Connected to the Soulseek server"));
	g_assert_null(strstr(out, "Logged in to the Soulseek server"));
}

/* ── Under a path, and as a relay agent ─────────────────────────── */

static void
test_base_path(void)
{
	g_free(ask("GET", "/api/v0/application/version", NULL));
	g_assert_cmpuint(live.status, ==, 200);
	g_assert_cmpint(try_client("under a path", "/made-up", live.key, NULL, NULL), ==, AXIS_DOWNLOAD_CLIENT_OK);
	/* (Found, not relied on: it answers without its path too.) */
	live.based = FALSE;
	g_free(ask("GET", "/api/v0/application/version", NULL));
	g_message("without its path: %u", live.status);
	live.based = TRUE;
}

static void
test_relay_agent(void)
{
	g_autofree gchar *note = NULL;
	g_autofree gchar *id = g_uuid_string_random();
	g_autofree gchar *path = g_strconcat("/api/v0/searches/", id, NULL);

	g_free(ask("GET", "/api/v0/application", NULL));
	g_assert_cmpuint(live.status, ==, 200);
	g_free(ask("GET", path, NULL));
	g_assert_cmpuint(live.status, ==, 403);
	g_assert_cmpint(try_client("an agent", NULL, live.key, &note, NULL), ==, AXIS_DOWNLOAD_CLIENT_REFUSED);
	g_assert_nonnull(strstr(note, AXIS_DOWNLOAD_SETUP_FAULT));
}

/* Whether what it is pointed at is a container of up.sh: this program posts a
 * search, which a person's own slskd would send to the Soulseek network. */
static gboolean
is_throwaway(void)
{
	static const gchar own[] = "http://127.0.0.1:";
	const gchar *port;

	if (!g_str_has_prefix(live.url, own) || !g_str_has_prefix(live.name, "axis-slskd-test-"))
		return FALSE;
	port = live.url + strlen(own);
	return port[0] != '\0' && strspn(port, "0123456789") == strlen(port);
}

int
main(int argc, char **argv)
{
	g_autoptr(GError) error = NULL;
	int status;

	g_test_init(&argc, &argv, NULL);
	live.url = g_getenv("AXIS_TEST_SLSKD_URL");
	live.key = g_getenv("AXIS_TEST_SLSKD_KEY");
	live.name = g_getenv("AXIS_TEST_SLSKD_NAME");
	live.dir = g_getenv("AXIS_TEST_SLSKD_DIR");
	live.version = g_getenv("AXIS_TEST_SLSKD_VERSION");
	live.mode = g_getenv("AXIS_TEST_SLSKD_MODE");
	if (live.url == NULL || live.key == NULL || live.name == NULL || live.dir == NULL || live.version == NULL ||
	    live.mode == NULL)
		g_error("AXIS_TEST_SLSKD_URL and the rest are not set: run `make check-slskd`");
	if (!is_throwaway()) {
		g_printerr("AXIS_TEST_SLSKD_URL and AXIS_TEST_SLSKD_NAME do not name a container of tests/slskd/up.sh: this "
			"program searches Soulseek through the slskd that it is given. Run `make check-slskd`.\n");
		return 2;
	}
	live.session = soup_session_new_with_options("timeout", 60, NULL);
	live.t = axis_test_library_new(4);
	if (live.t == NULL)
		g_error("a database is needed: run `make check-slskd`");
	g_assert_true(axis_settings_set(live.t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	(void)axis_test_library_add_volume(live.t, live.dir, "slskd");
	live.downloads = axis_downloads_new(live.t->pool, live.t->storage, NULL);
	g_assert_true(axis_downloads_add_kind(live.downloads, axis_download_slskd_kind(), &error));
	g_assert_no_error(error);
	g_message("slskd %s, %s", live.version, live.mode);

	if (strcmp(live.mode, "base-path") == 0) {
		live.based = TRUE;
		g_test_add_func("/slskd-live/base-path", test_base_path);
	} else if (strcmp(live.mode, "relay-agent") == 0) {
		g_test_add_func("/slskd-live/relay-agent", test_relay_agent);
	} else {
		/* (In this order: the first adds the client that the others use.) */
		g_test_add_func("/slskd-live/version", test_version);
		g_test_add_func("/slskd-live/key-header-only", test_key_header_only);
		g_test_add_func("/slskd-live/application-shape", test_application_shape);
		g_test_add_func("/slskd-live/readonly-key-search", test_readonly_key_search);
		g_test_add_func("/slskd-live/search-not-logged-in", test_search_not_logged_in);
		g_test_add_func("/slskd-live/search-left-behind", test_search_left_behind);
		g_test_add_func("/slskd-live/search-unknown", test_search_unknown);
		g_test_add_func("/slskd-live/batch-not-logged-in", test_batch_not_logged_in);
		g_test_add_func("/slskd-live/batch-validation", test_batch_validation);
		g_test_add_func("/slskd-live/batch-unknown", test_batch_unknown);
		g_test_add_func("/slskd-live/files-listing", test_files_listing);
		g_test_add_func("/slskd-live/refused-key-log", test_refused_key_log);
	}
	status = g_test_run();
	g_free(left_id);
	axis_downloads_unref(live.downloads);
	axis_test_library_free(live.t);
	g_object_unref(live.session);
	return status;
}
