/*
 * test-navidrome-live.c - the daemon's notification against a real Navidrome
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Not part of `make test`: run by `make check-navidrome`, which starts a
 * Navidrome server in a container (tests/navidrome/up.sh, the image pinned
 * there) and then runs this program with AXIS_TEST_NAVIDROME_URL and the
 * rest set in its environment.
 *
 * Axis reaches the server through a forwarder of this program (the stand-in
 * server of axis-test-plex.h, which keeps every request it is sent), so that
 * what Axis sent can be read as Navidrome received it.  The program's own
 * questions to the server go straight to it, as POSTs of a form.
 *
 * What it checks, with the assumption of the design (A22 to A26) that each
 * answers:
 *
 *   A22  the server lists nothing by itself: two albums added to its folder
 *        are not listed after more than the watcher's default wait (5 s)
 *   A23  the daemon's test of the connection passes with a user name and a
 *        password, and with an API key alone; and fails, saying why, with a
 *        user who is not an administrator
 *   A24  startScan with target=LIBRARY:FOLDER makes the server list the album
 *        added to that folder, and not the other album added beside it
 *   A25  every request the daemon sent with a credential was a POST, and no
 *        request line holds a credential (no key, no password, no token)
 *   A26  a MusicBrainz album id written into an album's files gives the album
 *        a new id after the scan of its folder, the old one is gone, and the
 *        star and the rating move to the new one
 *
 * And that the password, the key and every token Axis made are in no table
 * (but the setting that holds the credential) and no log line.
 */

#include <glib.h>
#include <glib/gstdio.h>
#include <libsoup/soup.h>
#include <stdlib.h>
#include <string.h>

#include "axis-test-compat.h"
#include "axis-test-jobs.h"
#include "axis-test-plex.h"
#include "compat/axis-compat-navidrome-map.h"
#include "compat/axis-compat-notify.h"
#include "core/axis-http.h"
#include "probe/axis-probe-json.h"

typedef struct
{
	const gchar  *url;
	const gchar  *user;
	const gchar  *password;
	const gchar  *key;
	const gchar  *listener;
	const gchar  *listener_password;
	const gchar  *media;
	AxisTestPlex *forwarder;
	SoupSession  *upstream;		/* the forwarder's thread only */
	SoupSession  *own;		/* this program's questions */
	GMutex        lock;
	GPtrArray    *tokens;		/* the "t" of every request forwarded */
} Live;

/* The fields of a form or a query ("+" is a space), name -> last value. */
static GHashTable *
decode(const gchar *text)
{
	GHashTable *table = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	g_auto(GStrv) parts = g_strsplit(text != NULL ? text : "", "&", -1);
	guint i;

	for (i = 0; parts[i] != NULL; i++) {
		gchar *eq = strchr(parts[i], '=');
		gchar *name;
		gchar *value;
		gchar *p;

		if (eq == NULL)
			continue;
		*eq = '\0';
		for (p = eq + 1; *p != '\0'; p++) {
			if (*p == '+')
				*p = ' ';
		}
		name = g_uri_unescape_string(parts[i], NULL);
		value = g_uri_unescape_string(eq + 1, NULL);
		if (name == NULL || value == NULL) {
			g_free(name);
			g_free(value);
			continue;
		}
		g_hash_table_insert(table, name, value);
	}
	return table;
}

static void
keep_token(
	Live        *live,
	const gchar *text
){
	g_autoptr(GHashTable) fields = decode(text);
	const gchar *token = g_hash_table_lookup(fields, "t");

	if (token != NULL && token[0] != '\0') {
		g_mutex_lock(&live->lock);
		g_ptr_array_add(live->tokens, g_strdup(token));
		g_mutex_unlock(&live->lock);
	}
}

/* The forwarder: each request as it came, to the real server, and its answer
 * back.  It runs on the stand-in's own thread. */
static void
forward(
	const AxisTestPlexRequest *request,
	AxisTestPlexAnswer        *answer,
	gpointer                   user_data
){
	Live *live = user_data;
	g_autofree gchar *uri = g_strdup_printf("%s%s%s%s", live->url, request->path, request->query != NULL ? "?" : "",
		request->query != NULL ? request->query : "");
	g_autoptr(SoupMessage) message = soup_message_new(request->method, uri);
	g_autoptr(GError) error = NULL;
	const gchar *type = NULL;
	gsize length = 0;
	GBytes *body;
	guint i;

	g_assert_nonnull(message);
	if (live->upstream == NULL)
		live->upstream = soup_session_new_with_options("timeout", 60, NULL);
	for (i = 0; request->headers != NULL && request->headers[i] != NULL && request->headers[i + 1] != NULL; i += 2) {
		if (g_ascii_strcasecmp(request->headers[i], "Content-Type") == 0)
			type = request->headers[i + 1];
	}
	if (request->body != NULL)
		length = g_bytes_get_size(request->body);
	if (length > 0) {
		g_autofree gchar *text = g_strndup(g_bytes_get_data(request->body, NULL), length);

		keep_token(live, text);
		soup_message_set_request_body_from_bytes(message, type, request->body);
	}
	keep_token(live, request->query);
	body = soup_session_send_and_read(live->upstream, message, NULL, &error);
	if (body == NULL) {
		answer->status = 502;
		return;
	}
	answer->status = soup_message_get_status(message);
	type = soup_message_headers_get_content_type(soup_message_get_response_headers(message), NULL);
	answer->content_type = g_strdup(type != NULL ? type : "application/json");
	answer->body = body;
}

/* A question of this program to the server: a POST of a form, signed in with
 * @user and @password (Subsonic's token), or with @key when @user is %NULL;
 * @fields are escaped already ("" for none).  Returns the whole answer; fails
 * the test when it is not "ok" and @must_be_ok. */
static AxisJsonDoc *
ask(
	Live        *live,
	const gchar *user,
	const gchar *password,
	const gchar *call,
	const gchar *fields,
	gboolean     must_be_ok
){
	g_autofree gchar *uri = g_strdup_printf("%s/rest/%s", live->url, call);
	g_autoptr(SoupMessage) message = soup_message_new("POST", uri);
	g_autoptr(GBytes) out = NULL;
	g_autoptr(GBytes) body = NULL;
	g_autoptr(GError) error = NULL;
	gchar *form;
	AxisJsonDoc *doc;
	const AxisJsonNode *response;
	gsize length = 0;
	const gchar *data;

	if (user == NULL) {
		form = g_strdup_printf("apiKey=%s&v=1.16.1&c=axis-test&f=json%s%s", password, fields[0] != '\0' ? "&" : "",
			fields);
	} else {
		g_autofree gchar *salt = g_strdup_printf("%08x%08x", g_random_int(), g_random_int());
		g_autofree gchar *joined = g_strconcat(password, salt, NULL);
		g_autofree gchar *token = g_compute_checksum_for_string(G_CHECKSUM_MD5, joined, -1);

		form = g_strdup_printf("u=%s&t=%s&s=%s&v=1.16.1&c=axis-test&f=json%s%s", user, token, salt,
			fields[0] != '\0' ? "&" : "", fields);
	}
	body = g_bytes_new_take(form, strlen(form));
	soup_message_set_request_body_from_bytes(message, "application/x-www-form-urlencoded", body);
	out = soup_session_send_and_read(live->own, message, NULL, &error);
	g_assert_no_error(error);
	g_assert_cmpuint(soup_message_get_status(message), ==, 200);
	data = g_bytes_get_data(out, &length);
	doc = axis_json_parse(data, length, NULL);
	g_assert_nonnull(doc);
	response = axis_json_member(axis_json_doc_get_root(doc), "subsonic-response");
	if (must_be_ok && g_strcmp0(axis_json_string(axis_json_member(response, "status")), "ok") != 0)
		g_error("Navidrome refused %s: %.300s", call, data);
	return doc;
}

static const AxisJsonNode *
response_of(AxisJsonDoc *doc)
{
	return axis_json_member(axis_json_doc_get_root(doc), "subsonic-response");
}

/* The id of the album called @album in search3's answer for it, or %NULL. */
static gchar *
album_id(
	Live        *live,
	const gchar *album
){
	g_autofree gchar *query = g_uri_escape_string(album, NULL, FALSE);
	g_autofree gchar *fields = g_strdup_printf("query=%s&albumCount=50&songCount=0&artistCount=0", query);
	g_autoptr(AxisJsonDoc) doc = ask(live, live->user, live->password, "search3", fields, TRUE);
	const AxisJsonNode *list = axis_json_member(axis_json_member(response_of(doc), "searchResult3"), "album");
	guint i;

	for (i = 0; i < axis_json_length(list); i++) {
		const AxisJsonNode *entry = axis_json_element(list, i);

		if (g_strcmp0(axis_json_string(axis_json_member(entry, "name")), album) == 0)
			return g_strdup(axis_json_scalar_text(axis_json_member(entry, "id")));
	}
	return NULL;
}

/* Waits up to two minutes for @done. */
static gboolean
wait_for(
	gboolean (*done)(Live *live, gconstpointer data),
	Live          *live,
	gconstpointer  data
){
	guint i;

	for (i = 0; i < 120; i++) {
		if (done(live, data))
			return TRUE;
		g_usleep(G_USEC_PER_SEC);
	}
	return done(live, data);
}

static gboolean
is_listed(
	Live          *live,
	gconstpointer  data
){
	g_autofree gchar *id = album_id(live, data);

	return id != NULL;
}

typedef struct
{
	const gchar *album;
	const gchar *old_id;
} Renamed;

static gboolean
has_new_id(
	Live          *live,
	gconstpointer  data
){
	const Renamed *r = data;
	g_autofree gchar *id = album_id(live, r->album);

	return id != NULL && g_strcmp0(id, r->old_id) != 0;
}

/* A copy of the first tone as a new album, written inside the folder that the
 * container mounts (see make-media.sh for why inside). */
static void
make_album(
	Live        *live,
	const gchar *artist,
	const gchar *album,
	const gchar *year
){
	g_autofree gchar *folder_name = g_strdup_printf("%s (%s)", album, year);
	g_autofree gchar *dir = g_build_filename(live->media, "music", artist, folder_name, NULL);
	g_autofree gchar *file = g_build_filename(dir, "01 Test Tone.flac", NULL);
	g_autofree gchar *source = g_build_filename(live->media, "music", "Test Artist", "Test Album (2024)",
		"01 Test Tone.flac", NULL);
	g_autofree gchar *artist_tag = g_strconcat("artist=", artist, NULL);
	g_autofree gchar *album_tag = g_strconcat("album=", album, NULL);
	g_autofree gchar *date_tag = g_strconcat("date=", year, NULL);
	const gchar *argv[] = { "ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-i", source, "-map_metadata", "-1",
		"-c", "copy", "-metadata", artist_tag, "-metadata", album_tag, "-metadata", "title=Test Tone", "-metadata",
		"track=1", "-metadata", date_tag, file, NULL };
	g_autoptr(GError) error = NULL;
	gint status = 0;

	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	g_assert_true(g_spawn_sync(NULL, (gchar **)argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, &status,
		&error));
	g_assert_no_error(error);
	g_assert_true(g_spawn_check_wait_status(status, NULL));
}

/* Writes a MusicBrainz album id into each file of the first album: a copy
 * in the same folder, renamed over the file. */
static void
write_album_mbid(
	Live        *live,
	const gchar *mbid
){
	static const gchar *const names[] = { "01 Test Tone.flac", "02 Test Tone Two.flac", NULL };
	g_autofree gchar *dir = g_build_filename(live->media, "music", "Test Artist", "Test Album (2024)", NULL);
	g_autofree gchar *tag = g_strconcat("MUSICBRAINZ_ALBUMID=", mbid, NULL);
	guint i;

	for (i = 0; names[i] != NULL; i++) {
		g_autofree gchar *file = g_build_filename(dir, names[i], NULL);
		g_autofree gchar *copy = g_strconcat(file, ".new", NULL);
		const gchar *argv[] = { "ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-i", file, "-map_metadata",
			"0", "-c", "copy", "-metadata", tag, "-f", "flac", copy, NULL };
		g_autoptr(GError) error = NULL;
		gint status = 0;

		g_assert_true(g_spawn_sync(NULL, (gchar **)argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, &status,
			&error));
		g_assert_no_error(error);
		g_assert_true(g_spawn_check_wait_status(status, NULL));
		g_assert_cmpint(g_rename(copy, file), ==, 0);
	}
}

/* Tells Navidrome of @folder (Axis's side) as an import does, and asserts
 * that it was sent. */
static void
tell(
	AxisTestCompat   *t,
	const gchar      *folder,
	AxisCompatChange  change
){
	g_autoptr(GError) error = NULL;
	AxisCompatNotifySummary summary;

	g_assert_true(g_mkdir_with_parents(folder, 0755) == 0);
	g_assert_true(axis_compat_notify_record(t->lib->pool, t->settings, folder, change, &error));
	g_assert_no_error(error);
	g_assert_true(axis_compat_notify_run(t->compat, TRUE, NULL, &summary, &error));
	g_assert_no_error(error);
	if (summary.sent != 1 || summary.failed != 0) {
		g_autofree gchar *note = axis_test_db_query(t->lib->db, "SELECT string_agg(coalesce(note, ''), ' | ') FROM "
			"compat_notify WHERE server_kind = 'navidrome' AND state <> 'sent'");

		g_error("the folder was not sent (sent %u, failed %u): %s", summary.sent, summary.failed, note);
	}
}

static void
test_connection(
	AxisTestCompat *t,
	gboolean        must_pass,
	const gchar    *must_say
){
	AxisCompatTestResult result;

	memset(&result, 0, sizeof(result));
	axis_compat_test_connection_kind(t->compat, AXIS_COMPAT_KIND_NAVIDROME, NULL, &result);
	if (must_pass && !result.ok)
		g_error("the connection test failed: %s", result.message);
	if (!must_pass) {
		g_assert_false(result.ok);
		if (strstr(result.message, must_say) == NULL)
			g_error("the connection test said: %s", result.message);
		g_message("live check: the connection test failed as it should: %s", result.message);
	} else {
		g_message("live check: %s, version %s", result.name, result.version);
	}
	axis_compat_test_result_clear(&result);
}

static void
set(
	AxisTestCompat *t,
	const gchar    *key,
	const gchar    *value
){
	g_autoptr(GError) error = NULL;

	if (value == NULL)
		g_assert_true(axis_settings_clear(t->settings, key, &error));
	else
		g_assert_true(axis_settings_set(t->settings, key, value, &error));
	g_assert_no_error(error);
}

/* @secret is in no table (but the setting that holds the credential) and in
 * no log line of any level. */
static void
assert_kept_nowhere(
	AxisTestCompat *t,
	const gchar    *secret
){
	g_autofree gchar *names = axis_test_db_query(t->lib->db, "SELECT string_agg(quote_ident(tablename), ',' ORDER BY "
		"tablename) FROM pg_tables WHERE schemaname = current_schema()");
	g_auto(GStrv) tables = g_strsplit(names != NULL ? names : "", ",", -1);
	g_autofree gchar *pattern = g_strconcat("*", secret, "*", NULL);
	g_autofree gchar *like = g_strdup_printf("to_jsonb(x)::text LIKE '%%%s%%'", secret);
	guint i;

	g_assert_cmpuint(g_strv_length(tables), >, 10);
	for (i = 0; tables[i] != NULL; i++) {
		g_autofree gchar *table = g_strconcat(tables[i], " x", NULL);
		g_autofree gchar *where = g_strcmp0(tables[i], "setting") == 0
			? g_strdup_printf("%s AND x.key <> '" AXIS_COMPAT_NAVIDROME_TOKEN "'", like) : g_strdup(like);

		if (axis_test_compat_count(t, table, where) != 0)
			g_error("a secret is in the table %s", tables[i]);
	}
	if (axis_test_log_count((GLogLevelFlags)G_LOG_LEVEL_MASK, pattern) != 0)
		g_error("a secret is in a log line");
}

/* What Navidrome received from Axis: every request with a credential was a
 * POST, and no request line holds a credential. */
static void
assert_requests_kept_the_secret(
	Live        *live,
	const gchar *secret
){
	g_autoptr(GPtrArray) requests = axis_test_plex_requests(live->forwarder);
	guint posts = 0;
	guint i;

	g_assert_cmpuint(requests->len, >, 0);
	for (i = 0; i < requests->len; i++) {
		const gchar *text = g_ptr_array_index(requests, i);
		const gchar *end = strchr(text, '\n');
		g_autofree gchar *line = g_strndup(text, end != NULL ? (gsize)(end - text) : strlen(text));
		guint n;

		if (strstr(line, secret) != NULL || strstr(line, "apiKey") != NULL || strstr(line, "&t=") != NULL ||
		    strstr(line, "?t=") != NULL || strstr(line, "&p=") != NULL || strstr(line, "?p=") != NULL)
			g_error("a credential in a request line: %s", line);
		g_mutex_lock(&live->lock);
		for (n = 0; n < live->tokens->len; n++) {
			if (strstr(line, g_ptr_array_index(live->tokens, n)) != NULL)
				g_error("a token in a request line: %s", line);
		}
		g_mutex_unlock(&live->lock);
		if (g_str_has_prefix(line, "POST "))
			posts++;
		else if (!g_str_has_prefix(line, "GET /rest/getOpenSubsonicExtensions?"))
			g_error("a request that is not a POST of a form: %s", line);
	}
	g_assert_cmpuint(posts, >, 0);
	g_message("live check: %u requests from Axis, %u of them POSTs, no credential in a request line", requests->len,
		posts);
}

static void
test_navidrome_is_told_of_one_folder(void)
{
	Live live;
	AxisTestCompat *t;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *forwarded = NULL;
	g_autofree gchar *problem = NULL;
	g_autofree gchar *music = NULL;
	g_autofree gchar *old_id = NULL;
	g_autofree gchar *new_id = NULL;
	g_autofree gchar *fields = NULL;
	guint i;

	memset(&live, 0, sizeof(live));
	live.url = g_getenv("AXIS_TEST_NAVIDROME_URL");
	live.user = g_getenv("AXIS_TEST_NAVIDROME_USER");
	live.password = g_getenv("AXIS_TEST_NAVIDROME_PASSWORD");
	live.key = g_getenv("AXIS_TEST_NAVIDROME_API_KEY");
	live.listener = g_getenv("AXIS_TEST_NAVIDROME_LISTENER");
	live.listener_password = g_getenv("AXIS_TEST_NAVIDROME_LISTENER_PASSWORD");
	live.media = g_getenv("AXIS_TEST_NAVIDROME_MEDIA");
	if (live.url == NULL || live.user == NULL || live.password == NULL || live.key == NULL || live.listener == NULL ||
	    live.listener_password == NULL || live.media == NULL)
		g_error("AXIS_TEST_NAVIDROME_URL and the rest are not set: run `make check-navidrome`");
	g_mutex_init(&live.lock);
	live.tokens = g_ptr_array_new_with_free_func(g_free);
	live.own = soup_session_new_with_options("timeout", 60, NULL);
	live.forwarder = axis_test_plex_new();
	g_assert_nonnull(live.forwarder);
	axis_test_plex_set_handler(live.forwarder, forward, &live);
	forwarded = axis_test_plex_base(live.forwarder);

	axis_test_log_init();
	axis_test_log_reset();
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*is offline at*");
	t = axis_test_compat_new(TRUE);
	if (t == NULL)
		return;
	music = g_build_filename(t->s.disk_a, "Music", NULL);
	set(t, AXIS_COMPAT_NAVIDROME_ADDRESS, forwarded);
	set(t, AXIS_COMPAT_NAVIDROME_USER, live.user);
	set(t, AXIS_COMPAT_NAVIDROME_TOKEN, live.password);

	/* A23 with a user name and a password; the libraries it reads. */
	test_connection(t, TRUE, NULL);
	g_assert_cmpint(axis_test_compat_count(t, "navidrome_library", NULL), >=, 1);
	{
		g_autofree gchar *library = axis_test_db_query(t->lib->db, "SELECT library_id FROM navidrome_library ORDER BY "
			"library_id LIMIT 1");

		/* The server sees its folder at /music; here it is the Music folder. */
		g_assert_true(axis_compat_navidrome_choose(t->compat, t->s.music_a, library, "/music", &problem, &error));
		g_assert_no_error(error);
	}

	/* A22: two albums added; after more than the watcher's default wait,
	 * the server lists neither by itself. */
	make_album(&live, "Other Artist", "Second Album", "2025");
	make_album(&live, "Other Artist", "Third Album", "2026");
	g_usleep(8 * G_USEC_PER_SEC);
	g_assert_false(is_listed(&live, "Second Album"));
	g_assert_false(is_listed(&live, "Third Album"));
	g_message("live check: nothing listed by itself after 8 s (the watcher is off)");

	/* A24: told of one of them, it lists that one, and not the other. */
	{
		g_autofree gchar *ours = g_build_filename(music, "Other Artist", "Second Album (2025)", NULL);

		tell(t, ours, AXIS_COMPAT_CHANGE_CREATED);
	}
	g_assert_cmpint(axis_test_compat_count(t, "compat_notify", "server_kind = 'navidrome' AND state = 'sent' AND "
		"sent_folder = '/music/Other Artist/Second Album (2025)'"), ==, 1);
	if (!wait_for(is_listed, &live, "Second Album"))
		g_error("Navidrome did not list the album of the folder it was told of within 2 minutes");
	g_assert_false(is_listed(&live, "Third Album"));
	g_message("live check: the folder told of was scanned, and the one beside it was not");

	/* A26: a MusicBrainz album id written into an album that had none. */
	old_id = album_id(&live, "Test Album");
	g_assert_nonnull(old_id);
	{
		g_autofree gchar *escaped = g_uri_escape_string(old_id, NULL, FALSE);
		g_autoptr(AxisJsonDoc) starred = NULL;
		g_autoptr(AxisJsonDoc) rated = NULL;

		fields = g_strdup_printf("albumId=%s", escaped);
		starred = ask(&live, live.user, live.password, "star", fields, TRUE);
		g_clear_pointer(&fields, g_free);
		fields = g_strdup_printf("id=%s&rating=4", escaped);
		rated = ask(&live, live.user, live.password, "setRating", fields, TRUE);
		g_clear_pointer(&fields, g_free);
	}
	write_album_mbid(&live, "0f6e4a2c-5b3d-4e8f-9a1b-7c2d3e4f5a6b");
	{
		g_autofree gchar *ours = g_build_filename(music, "Test Artist", "Test Album (2024)", NULL);
		Renamed r = { "Test Album", old_id };

		tell(t, ours, AXIS_COMPAT_CHANGE_MODIFIED);
		if (!wait_for(has_new_id, &live, &r))
			g_error("the album kept its id after a MusicBrainz album id was written into it, and its folder scanned");
	}
	new_id = album_id(&live, "Test Album");
	g_message("live check: A26: the album's id was %s and is %s after the MusicBrainz id", old_id, new_id);
	{
		g_autofree gchar *escaped = g_uri_escape_string(old_id, NULL, FALSE);
		g_autofree gchar *now = g_uri_escape_string(new_id, NULL, FALSE);
		g_autoptr(AxisJsonDoc) gone = NULL;
		g_autoptr(AxisJsonDoc) album = NULL;
		const AxisJsonNode *node;
		gint64 rating = 0;

		fields = g_strdup_printf("id=%s", escaped);
		gone = ask(&live, live.user, live.password, "getAlbum", fields, FALSE);
		g_assert_cmpstr(axis_json_string(axis_json_member(response_of(gone), "status")), ==, "failed");
		g_clear_pointer(&fields, g_free);
		fields = g_strdup_printf("id=%s", now);
		album = ask(&live, live.user, live.password, "getAlbum", fields, TRUE);
		g_clear_pointer(&fields, g_free);
		node = axis_json_member(response_of(album), "album");
		g_assert_nonnull(axis_json_member(node, "starred"));
		g_assert_true(axis_json_get_integer(axis_json_member(node, "userRating"), 0, 5, &rating));
		g_assert_cmpint(rating, ==, 4);
		g_message("live check: A26: the old id is gone; the star and the rating moved to the new id");
	}
	assert_requests_kept_the_secret(&live, live.password);

	/* A23 with an API key alone: the other album. */
	axis_test_plex_reset_requests(live.forwarder);
	set(t, AXIS_COMPAT_NAVIDROME_USER, NULL);
	set(t, AXIS_COMPAT_NAVIDROME_TOKEN, live.key);
	test_connection(t, TRUE, NULL);
	{
		g_autofree gchar *ours = g_build_filename(music, "Other Artist", "Third Album (2026)", NULL);

		tell(t, ours, AXIS_COMPAT_CHANGE_CREATED);
	}
	if (!wait_for(is_listed, &live, "Third Album"))
		g_error("Navidrome did not list the album told of with the API key within 2 minutes");
	g_message("live check: told with the API key, Navidrome listed the album");
	assert_requests_kept_the_secret(&live, live.key);

	/* A user who is not an administrator: the test says so. */
	axis_test_plex_reset_requests(live.forwarder);
	set(t, AXIS_COMPAT_NAVIDROME_USER, live.listener);
	set(t, AXIS_COMPAT_NAVIDROME_TOKEN, live.listener_password);
	test_connection(t, FALSE, "is not an administrator");
	assert_requests_kept_the_secret(&live, live.listener_password);

	/* No secret, and no token made of one, kept anywhere. */
	assert_kept_nowhere(t, live.password);
	assert_kept_nowhere(t, live.key);
	assert_kept_nowhere(t, live.listener_password);
	g_mutex_lock(&live.lock);
	g_assert_cmpuint(live.tokens->len, >, 0);
	for (i = 0; i < live.tokens->len; i++)
		assert_kept_nowhere(t, g_ptr_array_index(live.tokens, i));
	g_message("live check: no password, key or token (%u of them) in a table or a log line", live.tokens->len);
	g_mutex_unlock(&live.lock);

	axis_test_compat_free(t);
	axis_test_plex_free(live.forwarder);
	g_clear_object(&live.upstream);
	g_clear_object(&live.own);
	g_ptr_array_unref(live.tokens);
	g_mutex_clear(&live.lock);
	axis_test_log_reset();
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/navidrome-live/notify", test_navidrome_is_told_of_one_folder);
	return g_test_run();
}
