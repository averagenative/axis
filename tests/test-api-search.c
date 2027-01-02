/*
 * test-api-search.c - the API's list_request_kinds, search_titles, get_title,
 * add_book and add_album, and "for" (add-title-search-api), against the
 * request layers' fixture and its made-up titles
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Every database, directory and port is the test's own.  Films and series
 * come from the tests' fixture provider, which the API is told to use in
 * place of TMDb; books from a stand-in Open Library; albums from a stand-in
 * MusicBrainz, with a Music module made from the fixture's parts.
 */

#include <glib.h>
#include <htmx-glib.h>
#include <json-glib/json-glib.h>
#include <libsoup/soup.h>
#include <string.h>

#include "api/axis-api.h"
#include "api/axis-api-limits.h"
#include "api/axis-api-tokens.h"
#include "axis-test-books.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-musicbrainz.h"
#include "axis-test-requests.h"
#include "axis-test-web.h"
#include "modules/music/axis-music.h"
#include "web/axis-secret.h"
#include "web/axis-web-auth.h"

typedef struct
{
	AxisTestRequests    *r;
	AxisTestOpenLibrary *library;
	AxisTestMusicBrainz *mb;
	AxisMusic           *music;
	gint64               music_root;
	gint64               music_profile;
	AxisWebAuth         *auth;
	AxisApiTokens       *tokens;
	AxisApi             *api;
	HtmxServer          *server;
	SoupSession         *session;
	guint16              port;
	gchar               *token;		/* root's, read and add titles */
	gchar               *reader;		/* root's, read */
} Fixture;

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(AxisTestReply, axis_test_reply_clear)

#define Q(...) axis_test_requests_q(fx->r, __VA_ARGS__)
#define N(...) axis_test_requests_n(fx->r, __VA_ARGS__)

static gchar *
make_token(
	Fixture      *fx,
	const gchar  *name,
	AxisApiScope  scope
){
	g_autoptr(GError) error = NULL;
	gchar *token = NULL;
	gint64 made = 0;

	g_assert_true(axis_api_tokens_create(fx->tokens, fx->r->t->pool, fx->r->admin, "root", name, scope, 90, &token,
		&made, &error));
	g_assert_no_error(error);
	return token;
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisApiEngine engine;

	(void)data;
	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	axis_test_log_allow(G_LOG_LEVEL_MESSAGE, "API: * could not be added: *");
	fx->r = axis_test_requests_new();
	if (fx->r == NULL)
		return;
	fx->library = axis_test_openlibrary_new();
	g_assert_true(axis_meta_add_provider(fx->r->meta, &fx->library->info, &error));
	fx->mb = axis_test_musicbrainz_new();
	g_assert_true(axis_meta_add_provider(fx->r->meta, &fx->mb->info, &error));
	g_assert_no_error(error);
	axis_test_requests_declare(fx->r);
	g_assert_true(axis_settings_add_table(fx->r->settings, AXIS_API_MODULE_ID, axis_api_get_module()->settings, &error));
	g_assert_true(axis_settings_add_table(fx->r->settings, AXIS_MUSIC_MODULE_ID, axis_music_get_module()->settings,
		&error));
	g_assert_no_error(error);
	axis_test_requests_ready(fx->r);
	fx->music = axis_music_new(fx->r->t->pool, fx->r->settings, fx->r->meta, fx->r->indexers, fx->r->downloads,
		fx->r->t->storage);
	axis_requests_set_music(fx->r->requests, fx->music);
	/* As the modules do when they are switched on: their providers are
	 * asked. */
	axis_meta_set_kind_enabled(fx->r->meta, AXIS_META_KIND_BOOK, TRUE);
	axis_meta_set_kind_enabled(fx->r->meta, AXIS_META_KIND_ALBUM, TRUE);
	fx->music_root = axis_test_library_add_root(fx->r->t, fx->r->volume_id, fx->r->disk, "music", AXIS_MEDIA_MUSIC);
	fx->music_profile = N("SELECT id FROM music_profile ORDER BY id LIMIT 1");
	fx->auth = axis_web_auth_new(NULL, "", AXIS_SECURE_COOKIES_AUTO, &error);
	g_assert_no_error(error);
	fx->tokens = axis_api_tokens_new();
	fx->token = make_token(fx, "lattice", AXIS_API_SCOPE_ADD);
	fx->reader = make_token(fx, "reader", AXIS_API_SCOPE_READ);

	memset(&engine, 0, sizeof(engine));
	engine.pool = fx->r->t->pool;
	engine.tokens = fx->tokens;
	engine.auth = fx->auth;
	engine.settings = fx->r->settings;
	engine.requests = fx->r->requests;
	engine.meta = fx->r->meta;
	engine.music = fx->music;
	engine.title_provider = "fixture";
	fx->api = axis_api_new(&engine);
	fx->server = htmx_server_new();
	axis_api_install(fx->api, fx->server, 0);
	g_assert_true(htmx_server_listen_on(fx->server, "127.0.0.1", 0, &error));
	g_assert_no_error(error);
	g_assert_true(htmx_server_start(fx->server, &error));
	g_assert_no_error(error);
	fx->port = axis_test_web_port(fx->server);
	fx->session = soup_session_new_with_options("proxy-resolver", (GProxyResolver *)NULL, "timeout", 30u, NULL);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (fx->r == NULL)
		return;
	g_object_unref(fx->session);
	htmx_server_stop(fx->server);
	axis_api_free(fx->api);
	g_object_unref(fx->server);
	axis_secret_free(fx->token);
	axis_secret_free(fx->reader);
	axis_api_tokens_free(fx->tokens);
	axis_web_auth_free(fx->auth);
	axis_requests_set_music(fx->r->requests, NULL);
	axis_music_stop(fx->music);
	axis_music_unref(fx->music);
	axis_test_requests_free(fx->r);
	axis_test_openlibrary_free(fx->library);
	axis_test_musicbrainz_free(fx->mb);
	axis_test_log_reset();
}

AXIS_TEST_DB_CASES(Fixture, fx->r != NULL)

static AxisTestReply
ask(
	Fixture     *fx,
	const gchar *method,
	const gchar *path,
	const gchar *token,
	const gchar *body
){
	g_autofree gchar *url = g_strdup_printf("http://127.0.0.1:%u%s", (guint)fx->port, path);
	g_autofree gchar *bearer = g_strconcat("Bearer ", token, NULL);
	g_autoptr(GError) error = NULL;
	SoupMessage *message = soup_message_new(method, url);
	AxisTestReply reply = { 0 };
	GBytes *bytes;

	g_assert_nonnull(message);
	soup_message_headers_append(soup_message_get_request_headers(message), "Authorization", bearer);
	if (body != NULL) {
		g_autoptr(GBytes) data = g_bytes_new(body, strlen(body));

		soup_message_set_request_body_from_bytes(message, "application/json", data);
	}
	bytes = axis_test_web_send(fx->session, message, &error);
	g_assert_no_error(error);
	reply.status = soup_message_get_status(message);
	reply.message = message;
	reply.body = g_strndup(g_bytes_get_data(bytes, NULL), g_bytes_get_size(bytes));
	reply.length = g_bytes_get_size(bytes);
	g_bytes_unref(bytes);
	return reply;
}

static AxisTestReply
get(
	Fixture     *fx,
	const gchar *path
){
	return ask(fx, "GET", path, fx->token, NULL);
}

static AxisTestReply
post(
	Fixture     *fx,
	const gchar *path,
	const gchar *body
){
	return ask(fx, "POST", path, fx->token, body);
}

static JsonObject *
root_of(
	AxisTestReply  *reply,
	JsonParser    **parser
){
	*parser = json_parser_new();
	g_assert_true(json_parser_load_from_data(*parser, reply->body, -1, NULL));
	return json_node_get_object(json_parser_get_root(*parser));
}

static void
assert_error(
	AxisTestReply *reply,
	guint          status,
	const gchar   *word
){
	g_autoptr(JsonParser) parser = NULL;
	JsonObject *root;

	if (reply->status != status)
		g_printerr("answer %u: %s\n", reply->status, reply->body);
	g_assert_cmpuint(reply->status, ==, status);
	root = root_of(reply, &parser);
	g_assert_cmpstr(json_object_get_string_member(root, "error"), ==, word);
}

/* The title of @titles whose name is @name, or %NULL. */
static JsonObject *
named(
	JsonArray   *titles,
	const gchar *name
){
	guint i;

	for (i = 0; i < json_array_get_length(titles); i++) {
		JsonObject *title = json_array_get_object_element(titles, i);

		if (g_strcmp0(json_object_get_string_member(title, "name"), name) == 0)
			return title;
	}
	return NULL;
}

/* The entry of list_request_kinds for @kind. */
static JsonObject *
kind_entry(
	JsonObject  *root,
	const gchar *kind
){
	JsonArray *kinds = json_object_get_array_member(root, "kinds");
	guint i;

	for (i = 0; i < json_array_get_length(kinds); i++) {
		JsonObject *entry = json_array_get_object_element(kinds, i);

		if (g_strcmp0(json_object_get_string_member(entry, "kind"), kind) == 0)
			return entry;
	}
	g_assert_not_reached();
}

static void
set_music_defaults(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	AxisRequestDefaults defaults;

	g_assert_true(axis_requests_get_defaults(fx->r->requests, &defaults, &error));
	g_assert_no_error(error);
	defaults.music_root = fx->music_root;
	defaults.music_profile = fx->music_profile;
	defaults.keep_books = TRUE;
	g_assert_true(axis_requests_set_defaults(fx->r->requests, &defaults, &error));
	g_assert_no_error(error);
}

/* Scenario: The kinds say what can be added, and why not. */
static void
test_kinds(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) reply = { 0 };
	g_auto(AxisTestReply) after = { 0 };
	g_autoptr(JsonParser) parser = NULL;
	g_autoptr(JsonParser) again = NULL;
	JsonObject *root;
	JsonObject *entry;

	reply = get(fx, "/api/v1/titles/kinds");
	g_assert_cmpuint(reply.status, ==, 200);
	root = root_of(&reply, &parser);
	g_assert_cmpuint(json_array_get_length(json_object_get_array_member(root, "kinds")), ==, 4);
	entry = kind_entry(root, "movie");
	g_assert_false(json_object_get_boolean_member(entry, "ready"));
	g_assert_cmpstr(json_object_get_string_member(entry, "reason"), ==, "needs-placement");
	g_assert_true(json_object_get_boolean_member(entry, "searchable"));
	g_assert_cmpstr(json_object_get_string_member(entry, "provider"), ==, "fixture");
	g_assert_cmpstr(json_object_get_string_member(entry, "add"), ==, "add_movie");
	entry = kind_entry(root, "album");
	g_assert_cmpstr(json_object_get_string_member(entry, "reason"), ==, "needs-placement");
	g_assert_cmpstr(json_object_get_string_member(entry, "provider"), ==, "musicbrainz");
	g_assert_cmpstr(json_object_get_string_member(entry, "add"), ==, "add_album");
	entry = kind_entry(root, "book");
	g_assert_cmpstr(json_object_get_string_member(entry, "provider"), ==, "openlibrary");

	axis_test_requests_set_defaults(fx->r);
	set_music_defaults(fx);
	axis_requests_set_music(fx->r->requests, NULL);
	after = get(fx, "/api/v1/titles/kinds");
	g_assert_cmpuint(after.status, ==, 200);
	root = root_of(&after, &again);
	entry = kind_entry(root, "movie");
	g_assert_true(json_object_get_boolean_member(entry, "ready"));
	g_assert_true(json_object_get_null_member(entry, "reason"));
	g_assert_true(json_object_get_boolean_member(kind_entry(root, "series"), "ready"));
	/* Music is not given: an album can be neither searched for nor added. */
	entry = kind_entry(root, "album");
	g_assert_false(json_object_get_boolean_member(entry, "ready"));
	g_assert_cmpstr(json_object_get_string_member(entry, "reason"), ==, "module-off");
	g_assert_false(json_object_get_boolean_member(entry, "searchable"));
	g_assert_true(json_object_get_null_member(entry, "provider"));
	axis_requests_set_music(fx->r->requests, fx->music);
}

/* Scenario: A movie found, added, and found again as wanted. */
static void
test_movie(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) found = { 0 };
	g_auto(AxisTestReply) added = { 0 };
	g_auto(AxisTestReply) again = { 0 };
	g_autoptr(JsonParser) parser = NULL;
	g_autoptr(JsonParser) parser_again = NULL;
	g_autofree gchar *body = NULL;
	g_autofree gchar *page = NULL;
	JsonObject *root;
	JsonObject *title;
	const gchar *poster;
	gint64 tmdb;

	axis_test_requests_set_defaults(fx->r);
	found = get(fx, "/api/v1/titles?kind=movie&query=mazework");
	g_assert_cmpuint(found.status, ==, 200);
	root = root_of(&found, &parser);
	g_assert_false(json_object_get_boolean_member(root, "stale"));
	g_assert_cmpint(json_object_get_int_member(root, "page"), ==, 1);
	title = named(json_object_get_array_member(root, "titles"), "The Mazework");
	g_assert_nonnull(title);
	g_assert_cmpstr(json_object_get_string_member(title, "kind"), ==, "movie");
	g_assert_cmpstr(json_object_get_string_member(title, "provider"), ==, "fixture");
	tmdb = json_object_get_int_member(title, "tmdb_id");
	g_assert_cmpint(tmdb, ==, 101);
	g_assert_cmpint(json_object_get_int_member(title, "year"), ==, 1999);
	g_assert_cmpstr(json_object_get_string_member(title, "state"), ==, "absent");
	g_assert_true(json_object_get_null_member(title, "page"));
	g_assert_true(json_object_get_null_member(title, "authors"));
	g_assert_true(json_object_get_null_member(title, "artist"));
	poster = json_object_get_string_member(title, "poster");
	g_assert_nonnull(poster);
	g_assert_true(g_str_has_prefix(poster, fx->r->fa->image_origin));
	g_assert_true(g_str_has_suffix(poster, "/p101.png"));

	body = g_strdup_printf("{\"tmdb_id\": %" G_GINT64_FORMAT "}", tmdb);
	added = post(fx, "/api/v1/movies", body);
	g_assert_cmpuint(added.status, ==, 200);
	again = get(fx, "/api/v1/titles?kind=movie&query=mazework");
	g_assert_cmpuint(again.status, ==, 200);
	title = named(json_object_get_array_member(root_of(&again, &parser_again), "titles"), "The Mazework");
	g_assert_cmpstr(json_object_get_string_member(title, "state"), ==, "wanted");
	page = g_strdup_printf("/films/%" G_GINT64_FORMAT, N("SELECT id FROM movie"));
	g_assert_cmpstr(json_object_get_string_member(title, "page"), ==, page);
}

/* Scenario: What a search refuses, and that a read token searches. */
static void
test_search_input(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *long_query = g_strnfill(101, 'a');
	g_autofree gchar *too_long = g_strdup_printf("/api/v1/titles?kind=movie&query=%s", long_query);
	g_auto(AxisTestReply) kind = { 0 };
	g_auto(AxisTestReply) missing = { 0 };
	g_auto(AxisTestReply) longer = { 0 };
	g_auto(AxisTestReply) year = { 0 };
	g_auto(AxisTestReply) page = { 0 };
	g_auto(AxisTestReply) reader = { 0 };

	kind = get(fx, "/api/v1/titles?kind=poem&query=mazework");
	assert_error(&kind, 400, "invalid");
	missing = get(fx, "/api/v1/titles?kind=movie");
	assert_error(&missing, 400, "invalid");
	longer = get(fx, too_long);
	assert_error(&longer, 400, "invalid");
	year = get(fx, "/api/v1/titles?kind=movie&query=mazework&year=1700");
	assert_error(&year, 400, "invalid");
	page = get(fx, "/api/v1/titles?kind=movie&query=mazework&page=3");
	assert_error(&page, 400, "invalid");
	reader = ask(fx, "GET", "/api/v1/titles?kind=movie&query=mazework", fx->reader, NULL);
	g_assert_cmpuint(reader.status, ==, 200);
}

/* Scenario: A series' seasons, and its latest season added alone. */
static void
test_series_seasons(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) found = { 0 };
	g_auto(AxisTestReply) read = { 0 };
	g_auto(AxisTestReply) added = { 0 };
	g_autoptr(JsonParser) parser = NULL;
	g_autoptr(JsonParser) parser_read = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *body = NULL;
	JsonObject *title;
	JsonArray *seasons;
	gint64 latest;
	guint i;

	axis_test_requests_set_defaults(fx->r);
	found = get(fx, "/api/v1/titles?kind=series&query=fixture+street");
	g_assert_cmpuint(found.status, ==, 200);
	title = named(json_object_get_array_member(root_of(&found, &parser), "titles"), "Fixture Street");
	g_assert_nonnull(title);
	path = g_strdup_printf("/api/v1/titles/%" G_GINT64_FORMAT, json_object_get_int_member(title, "title_id"));
	read = get(fx, path);
	g_assert_cmpuint(read.status, ==, 200);
	title = json_object_get_object_member(root_of(&read, &parser_read), "title");
	g_assert_cmpstr(json_object_get_string_member(title, "kind"), ==, "series");
	seasons = json_object_get_array_member(title, "seasons");
	g_assert_cmpuint(json_array_get_length(seasons), >, 0);
	latest = json_object_get_int_member(title, "latest_season");
	g_assert_cmpint(latest, >, 0);
	for (i = 0; i < json_array_get_length(seasons); i++) {
		JsonObject *season = json_array_get_object_element(seasons, i);

		g_assert_cmpint(json_object_get_int_member(season, "number"), <=, latest);
		g_assert_cmpstr(json_object_get_string_member(season, "state"), ==, "absent");
	}

	body = g_strdup_printf("{\"tmdb_id\": %" G_GINT64_FORMAT ", \"seasons\": [%" G_GINT64_FORMAT "]}",
		json_object_get_int_member(title, "tmdb_id"), latest);
	added = post(fx, "/api/v1/series", body);
	g_assert_cmpuint(added.status, ==, 200);
	g_assert_cmpint(N("SELECT count(*) FROM series_season WHERE monitored"), ==, 1);
	g_assert_cmpint(N("SELECT number FROM series_season WHERE monitored"), ==, latest);
}

/* Scenario: A number no title has, and a title marked as adult. */
static void
test_not_found(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) none = { 0 };
	g_auto(AxisTestReply) adult = { 0 };
	g_autofree gchar *path = NULL;
	gint64 annex = axis_test_requests_title(fx->r, AXIS_META_KIND_FILM, AXIS_TEST_REQUESTS_ANNEX);

	none = get(fx, "/api/v1/titles/999999");
	assert_error(&none, 404, "not-found");
	path = g_strdup_printf("/api/v1/titles/%" G_GINT64_FORMAT, annex);
	adult = get(fx, path);
	assert_error(&adult, 404, "not-found");
}

/* Scenario: Books found by name, each with its authors. */
static void
test_book_search(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) found = { 0 };
	g_autoptr(JsonParser) parser = NULL;
	JsonObject *title;

	found = get(fx, "/api/v1/titles?kind=book&query=saltmere");
	if (found.status != 200)
		g_printerr("answer %u: %s\n", found.status, found.body);
	g_assert_cmpuint(found.status, ==, 200);
	title = named(json_object_get_array_member(root_of(&found, &parser), "titles"), "The Saltmere Ledger");
	g_assert_nonnull(title);
	g_assert_cmpstr(json_object_get_string_member(title, "kind"), ==, "book");
	g_assert_cmpstr(json_object_get_string_member(title, "provider"), ==, "openlibrary");
	g_assert_true(json_object_get_null_member(title, "tmdb_id"));
	g_assert_cmpstr(json_object_get_string_member(title, "authors"), ==, "Ann Example");
	g_assert_cmpstr(json_object_get_string_member(title, "state"), ==, "absent");
	/* Its cover at Open Library's own host, by that provider's rule. */
	g_assert_true(g_str_has_prefix(json_object_get_string_member(title, "poster"), fx->library->image_origin));
}

/* Scenario: A book added once, with the defaults for requested books. */
static void
test_book(Fixture *fx, gconstpointer data)
{
	gint64 book = axis_test_requests_book(fx->r, "The Copper Lantern", "Cy Placeholder", 2031);
	gint64 film = axis_test_requests_title(fx->r, AXIS_META_KIND_FILM, AXIS_TEST_REQUESTS_ORCHARD);
	g_autofree gchar *body = g_strdup_printf("{\"title_id\": %" G_GINT64_FORMAT "}", book);
	g_autofree gchar *film_body = g_strdup_printf("{\"title_id\": %" G_GINT64_FORMAT "}", film);
	g_autofree gchar *path = g_strdup_printf("/api/v1/titles/%" G_GINT64_FORMAT, book);
	g_autofree gchar *page = NULL;
	g_auto(AxisTestReply) unplaced = { 0 };
	g_auto(AxisTestReply) added = { 0 };
	g_auto(AxisTestReply) again = { 0 };
	g_auto(AxisTestReply) read = { 0 };
	g_auto(AxisTestReply) wrong = { 0 };
	g_auto(AxisTestReply) reader = { 0 };
	g_autoptr(JsonParser) parser = NULL;
	g_autoptr(JsonParser) parser_again = NULL;
	g_autoptr(JsonParser) parser_read = NULL;
	JsonObject *one;

	unplaced = post(fx, "/api/v1/books", body);
	assert_error(&unplaced, 409, "needs-placement");
	g_assert_cmpint(N("SELECT count(*) FROM book"), ==, 0);
	reader = ask(fx, "POST", "/api/v1/books", fx->reader, body);
	assert_error(&reader, 403, "scope");
	wrong = post(fx, "/api/v1/books", film_body);
	assert_error(&wrong, 409, "not-a-book");

	axis_test_requests_set_book_defaults(fx->r);
	added = post(fx, "/api/v1/books", body);
	g_assert_cmpuint(added.status, ==, 200);
	one = json_object_get_object_member(root_of(&added, &parser), "book");
	g_assert_cmpstr(json_object_get_string_member(one, "kind"), ==, "book");
	g_assert_true(json_object_get_boolean_member(one, "added"));
	g_assert_cmpint(json_object_get_int_member(one, "title_id"), ==, book);
	g_assert_cmpint(N("SELECT count(*) FROM book WHERE monitored"), ==, 1);
	page = g_strdup_printf("/books/%" G_GINT64_FORMAT, N("SELECT id FROM book"));
	g_assert_cmpstr(json_object_get_string_member(one, "page"), ==, page);

	again = post(fx, "/api/v1/books", body);
	g_assert_cmpuint(again.status, ==, 200);
	one = json_object_get_object_member(root_of(&again, &parser_again), "book");
	g_assert_false(json_object_get_boolean_member(one, "added"));
	g_assert_cmpint(N("SELECT count(*) FROM book"), ==, 1);

	read = get(fx, path);
	g_assert_cmpuint(read.status, ==, 200);
	one = json_object_get_object_member(root_of(&read, &parser_read), "title");
	g_assert_cmpstr(json_object_get_string_member(one, "authors"), ==, "Cy Placeholder");
	g_assert_cmpstr(json_object_get_string_member(one, "state"), ==, "wanted");
	g_assert_cmpstr(json_object_get_string_member(one, "page"), ==, page);
	g_assert_cmpuint(json_array_get_length(json_object_get_array_member(one, "seasons")), ==, 0);
	g_assert_true(json_object_get_null_member(one, "latest_season"));
}

/* Scenario: A book that looks like one Books has is refused, naming it. */
static void
test_book_alike(Fixture *fx, gconstpointer data)
{
	gint64 first = axis_test_requests_book(fx->r, "The Copper Lantern", "Cy Placeholder", 2031);
	gint64 second = axis_test_requests_book(fx->r, "The Copper Lantern", "Cy Placeholder", 2031);
	g_autofree gchar *first_body = g_strdup_printf("{\"title_id\": %" G_GINT64_FORMAT "}", first);
	g_autofree gchar *second_body = g_strdup_printf("{\"title_id\": %" G_GINT64_FORMAT "}", second);
	g_auto(AxisTestReply) added = { 0 };
	g_auto(AxisTestReply) alike = { 0 };
	g_autoptr(JsonParser) parser = NULL;

	axis_test_requests_set_book_defaults(fx->r);
	added = post(fx, "/api/v1/books", first_body);
	g_assert_cmpuint(added.status, ==, 200);
	alike = post(fx, "/api/v1/books", second_body);
	assert_error(&alike, 409, "looks-alike");
	g_assert_cmpint(json_object_get_int_member(root_of(&alike, &parser), "id"), ==, first);
	g_assert_cmpint(N("SELECT count(*) FROM book"), ==, 1);
}

/* Scenario: An album found through MusicBrainz, added once to Music. */
static void
test_album(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) found = { 0 };
	g_auto(AxisTestReply) unplaced = { 0 };
	g_auto(AxisTestReply) added = { 0 };
	g_auto(AxisTestReply) again = { 0 };
	g_auto(AxisTestReply) after = { 0 };
	g_autoptr(JsonParser) parser = NULL;
	g_autoptr(JsonParser) parser_added = NULL;
	g_autoptr(JsonParser) parser_again = NULL;
	g_autoptr(JsonParser) parser_after = NULL;
	g_autofree gchar *body = NULL;
	g_autofree gchar *page = NULL;
	JsonObject *title;
	JsonObject *one;
	guint tries;

	/* MusicBrainz is asked behind the call: it is stale until it answered. */
	for (tries = 0; ; tries++) {
		g_auto(AxisTestReply) reply = get(fx, "/api/v1/titles?kind=album&query=copperfen+nights");
		g_autoptr(JsonParser) round = NULL;
		JsonObject *root;

		g_assert_cmpuint(reply.status, ==, 200);
		root = root_of(&reply, &round);
		if (!json_object_get_boolean_member(root, "stale")) {
			found = reply;
			memset(&reply, 0, sizeof(reply));
			break;
		}
		g_assert_cmpuint(tries, <, 20);
		g_usleep(500000);
	}
	title = named(json_object_get_array_member(root_of(&found, &parser), "titles"), "Copperfen Nights");
	g_assert_nonnull(title);
	g_assert_cmpstr(json_object_get_string_member(title, "kind"), ==, "album");
	g_assert_cmpstr(json_object_get_string_member(title, "artist"), ==, "Bo Sample");
	g_assert_cmpstr(json_object_get_string_member(title, "state"), ==, "absent");
	g_assert_true(json_object_get_null_member(title, "tmdb_id"));
	body = g_strdup_printf("{\"title_id\": %" G_GINT64_FORMAT ", \"for\": \"@sam:matrix.example.com\"}",
		json_object_get_int_member(title, "title_id"));

	unplaced = post(fx, "/api/v1/albums", body);
	assert_error(&unplaced, 409, "needs-placement");
	g_assert_cmpint(N("SELECT count(*) FROM music_album"), ==, 0);

	set_music_defaults(fx);
	added = post(fx, "/api/v1/albums", body);
	g_assert_cmpuint(added.status, ==, 200);
	one = json_object_get_object_member(root_of(&added, &parser_added), "album");
	g_assert_cmpstr(json_object_get_string_member(one, "kind"), ==, "album");
	g_assert_true(json_object_get_boolean_member(one, "added"));
	g_assert_cmpint(N("SELECT count(*) FROM music_album WHERE get_missing AND added_how = 'request' AND root_id = %"
		G_GINT64_FORMAT " AND profile_id = %" G_GINT64_FORMAT, fx->music_root, fx->music_profile), ==, 1);
	page = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT, N("SELECT id FROM music_album"));
	g_assert_cmpstr(json_object_get_string_member(one, "page"), ==, page);

	again = post(fx, "/api/v1/albums", body);
	g_assert_cmpuint(again.status, ==, 200);
	one = json_object_get_object_member(root_of(&again, &parser_again), "album");
	g_assert_false(json_object_get_boolean_member(one, "added"));
	g_assert_cmpint(N("SELECT count(*) FROM music_album"), ==, 1);

	after = get(fx, "/api/v1/titles?kind=album&query=copperfen+nights");
	g_assert_cmpuint(after.status, ==, 200);
	title = named(json_object_get_array_member(root_of(&after, &parser_after), "titles"), "Copperfen Nights");
	g_assert_cmpstr(json_object_get_string_member(title, "state"), ==, "wanted");
	g_assert_cmpstr(json_object_get_string_member(title, "page"), ==, page);
}

/* Scenario: "for" goes into the history with the actor, and a film is not an
 * album. */
static void
test_for(Fixture *fx, gconstpointer data)
{
	gint64 film = axis_test_requests_title(fx->r, AXIS_META_KIND_FILM, AXIS_TEST_REQUESTS_ORCHARD);
	g_autofree gchar *film_body = g_strdup_printf("{\"title_id\": %" G_GINT64_FORMAT "}", film);
	g_auto(AxisTestReply) added = { 0 };
	g_auto(AxisTestReply) wrong = { 0 };
	g_auto(AxisTestReply) control = { 0 };
	g_autofree gchar *by = NULL;

	axis_test_requests_set_defaults(fx->r);
	added = post(fx, "/api/v1/movies", "{\"tmdb_id\": " AXIS_TEST_REQUESTS_ORCHARD ", \"for\": \"@sam:matrix.example.com\"}");
	g_assert_cmpuint(added.status, ==, 200);
	by = Q("SELECT string_agg(DISTINCT by_user, ',') FROM movie_event");
	g_assert_cmpstr(by, ==, "root via API (lattice) for @sam:matrix.example.com");
	/* A control character is refused by the reader, with nothing added. */
	control = post(fx, "/api/v1/movies", "{\"tmdb_id\": " AXIS_TEST_REQUESTS_LEDGER ", \"for\": \"a\\u0007b\"}");
	assert_error(&control, 400, "invalid");
	g_assert_cmpint(N("SELECT count(*) FROM movie"), ==, 1);
	wrong = post(fx, "/api/v1/albums", film_body);
	assert_error(&wrong, 409, "not-an-album");
}

/* Scenario: A kind whose module is off is neither searched for nor added. */
static void
test_module_off(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) search = { 0 };
	g_auto(AxisTestReply) add = { 0 };
	g_auto(AxisTestReply) read = { 0 };
	gint64 book = axis_test_requests_book(fx->r, "The Copper Lantern", "Cy Placeholder", 2031);
	g_autofree gchar *body = g_strdup_printf("{\"title_id\": %" G_GINT64_FORMAT "}", book);

	set_music_defaults(fx);
	axis_requests_set_music(fx->r->requests, NULL);
	search = get(fx, "/api/v1/titles?kind=album&query=copperfen");
	assert_error(&search, 409, "module-off");
	add = post(fx, "/api/v1/albums", body);
	/* (The title is a book: it is refused before Music is asked.) */
	assert_error(&add, 409, "not-an-album");
	axis_requests_set_music(fx->r->requests, fx->music);
	read = get(fx, "/api/v1/titles/kinds");
	g_assert_cmpuint(read.status, ==, 200);
}

/* ── Several calls at once, and the edges ───────────────────────── */

typedef struct
{
	guint16      port;
	const gchar *token;
	const gchar *method;
	const gchar *path;
	const gchar *body;
	gint        *left;	/* atomic */
	guint        status;
	gint64       took_ms;
	gboolean     added;
} Racer;

static gpointer
race(gpointer user_data)
{
	Racer *racer = user_data;
	g_autoptr(GMainContext) context = g_main_context_new();
	g_autoptr(SoupSession) session = NULL;
	g_autoptr(SoupMessage) message = NULL;
	g_autoptr(GBytes) answer = NULL;
	g_autofree gchar *url = g_strdup_printf("http://127.0.0.1:%u%s", (guint)racer->port, racer->path);
	g_autofree gchar *bearer = g_strconcat("Bearer ", racer->token, NULL);
	gint64 began = g_get_monotonic_time();

	g_main_context_push_thread_default(context);
	session = soup_session_new_with_options("proxy-resolver", (GProxyResolver *)NULL, "timeout", 40u, NULL);
	message = soup_message_new(racer->method, url);
	soup_message_headers_append(soup_message_get_request_headers(message), "Authorization", bearer);
	if (racer->body != NULL) {
		g_autoptr(GBytes) body = g_bytes_new_static(racer->body, strlen(racer->body));

		soup_message_set_request_body_from_bytes(message, "application/json", body);
	}
	answer = soup_session_send_and_read(session, message, NULL, NULL);
	racer->took_ms = (g_get_monotonic_time() - began) / 1000;
	racer->status = soup_message_get_status(message);
	racer->added = answer != NULL && g_strstr_len(g_bytes_get_data(answer, NULL), (gssize)g_bytes_get_size(answer),
		"\"added\":true") != NULL;
	g_clear_object(&message);
	g_clear_object(&session);
	g_main_context_pop_thread_default(context);
	g_atomic_int_dec_and_test(racer->left);
	return NULL;
}

static void
run_race(
	Fixture *fx,
	Racer   *racers,
	guint    n,
	guint    apart_ms	/* before the last one */
){
	g_autoptr(GPtrArray) threads = g_ptr_array_new();
	gint left = (gint)n;
	guint i;

	for (i = 0; i < n; i++) {
		racers[i].port = fx->port;
		racers[i].left = &left;
		if (racers[i].token == NULL)
			racers[i].token = fx->token;
		if (apart_ms > 0 && i + 1 == n) {
			gint64 until = g_get_monotonic_time() + (gint64)apart_ms * 1000;

			while (g_get_monotonic_time() < until)
				g_main_context_iteration(NULL, FALSE);
		}
		g_ptr_array_add(threads, g_thread_new("racer", race, &racers[i]));
	}
	while (g_atomic_int_get(&left) > 0)
		g_main_context_iteration(NULL, FALSE);
	for (i = 0; i < n; i++)
		g_thread_join(g_ptr_array_index(threads, i));
}

static gint64
stored_album(
	Fixture     *fx,
	const gchar *name,
	const gchar *mbid
){
	return N("INSERT INTO meta_title (kind, title, year, release_date, date_precision, provider, provider_id, adult,"
		" overview) VALUES ('album', '%s', 2028, '2028-03-01', 'day', 'musicbrainz', '%s', false, '') RETURNING id",
		name, mbid);
}

#define MADE_ALBUM "b9000000-0000-4000-8000-000000000001"

/* 70 characters of three bytes each: within the 100 the parameter allows. */
static gchar *
wide_for(void)
{
	GString *text = g_string_new(NULL);
	guint i;

	for (i = 0; i < 70; i++)
		g_string_append_unichar(text, 0x6f22);
	return g_string_free(text, FALSE);
}

/* A "for" within its bounds must not remove the token from an album's
 * record. */
static void
test_for_album(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *wide = wide_for();
	gint64 album = stored_album(fx, "Lanterns Over Copperfen", MADE_ALBUM);
	g_autofree gchar *body = g_strdup_printf("{\"title_id\": %" G_GINT64_FORMAT ", \"for\": \"%s\"}", album, wide);
	g_auto(AxisTestReply) added = { 0 };
	g_autofree gchar *by = NULL;
	g_autofree gchar *owner = NULL;

	set_music_defaults(fx);
	added = post(fx, "/api/v1/albums", body);
	g_assert_cmpuint(added.status, ==, 200);
	by = Q("SELECT coalesce(by_user, '(nobody)') FROM music_event WHERE kind = 'added'");
	owner = Q("SELECT coalesce(added_by, '(nobody)') FROM music_album");
	g_test_message("history: %s; added_by: %s", by, owner);
	g_assert_true(g_str_has_prefix(by, "root via API (lattice)"));
	g_assert_true(g_str_has_prefix(owner, "root via API (lattice)"));
}

static void
test_for_book(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *wide = wide_for();
	gint64 book = axis_test_requests_book(fx->r, "The Copper Lantern", "Cy Placeholder", 2031);
	g_autofree gchar *body = g_strdup_printf("{\"title_id\": %" G_GINT64_FORMAT ", \"for\": \"%s\"}", book, wide);
	g_auto(AxisTestReply) added = { 0 };
	g_autofree gchar *by = NULL;
	g_autofree gchar *owner = NULL;

	axis_test_requests_set_book_defaults(fx->r);
	added = post(fx, "/api/v1/books", body);
	g_assert_cmpuint(added.status, ==, 200);
	by = Q("SELECT coalesce(by_user, '(nobody)') FROM book_event WHERE kind = 'added'");
	owner = Q("SELECT coalesce(added_by, '(nobody)') FROM book");
	g_test_message("history: %s; added_by: %s", by, owner);
	g_assert_true(g_str_has_prefix(by, "root via API (lattice)"));
	g_assert_true(g_str_has_prefix(owner, "root via API (lattice)"));
}

/* "Calling it again is safe": with the day's room used up, a repeat too. */
static void
test_repeat_at_limit(Fixture *fx, gconstpointer data)
{
	gint64 book = axis_test_requests_book(fx->r, "The Copper Lantern", "Cy Placeholder", 2031);
	g_autofree gchar *body = g_strdup_printf("{\"title_id\": %" G_GINT64_FORMAT "}", book);
	g_autoptr(GError) error = NULL;
	g_auto(AxisTestReply) film = { 0 };
	g_auto(AxisTestReply) film_again = { 0 };
	g_auto(AxisTestReply) added = { 0 };
	g_auto(AxisTestReply) again = { 0 };
	g_auto(AxisTestReply) over = { 0 };
	g_auto(AxisTestReply) album_again = { 0 };
	gint64 album = stored_album(fx, "Lanterns Over Copperfen", MADE_ALBUM);
	g_autofree gchar *album_body = g_strdup_printf("{\"title_id\": %" G_GINT64_FORMAT "}", album);

	axis_test_requests_set_defaults(fx->r);
	axis_test_requests_set_book_defaults(fx->r);
	g_assert_true(axis_settings_set(fx->r->settings, AXIS_API_SETTING_ADDS_A_DAY, "2", &error));
	film = post(fx, "/api/v1/movies", "{\"tmdb_id\": " AXIS_TEST_REQUESTS_ORCHARD "}");
	g_assert_cmpuint(film.status, ==, 200);
	added = post(fx, "/api/v1/books", body);
	g_assert_cmpuint(added.status, ==, 200);
	film_again = post(fx, "/api/v1/movies", "{\"tmdb_id\": " AXIS_TEST_REQUESTS_ORCHARD "}");
	g_assert_cmpuint(film_again.status, ==, 200);
	again = post(fx, "/api/v1/books", body);
	g_test_message("the book again: %u %s", again.status, again.body);
	g_assert_cmpuint(again.status, ==, 200);
	g_assert_nonnull(strstr(again.body, "\"added\":false"));
	/* An album as well; a new one is refused. */
	set_music_defaults(fx);
	over = post(fx, "/api/v1/albums", album_body);
	assert_error(&over, 429, "daily-limit");
	N("INSERT INTO music_album (title_id, profile_id, root_id, get_missing) VALUES (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ", NULL, false) RETURNING id", album, fx->music_profile);
	album_again = post(fx, "/api/v1/albums", album_body);
	g_assert_cmpuint(album_again.status, ==, 200);
	g_assert_nonnull(strstr(album_again.body, "\"added\":false"));
}

/* A failed or refused add and a repeat count nothing. */
static void
test_counts(Fixture *fx, gconstpointer data)
{
	gint64 album = stored_album(fx, "Lanterns Over Copperfen", MADE_ALBUM);
	g_autofree gchar *body = g_strdup_printf("{\"title_id\": %" G_GINT64_FORMAT "}", album);
	g_auto(AxisTestReply) unplaced = { 0 };
	g_auto(AxisTestReply) none = { 0 };
	g_auto(AxisTestReply) added = { 0 };
	g_auto(AxisTestReply) again = { 0 };

	unplaced = post(fx, "/api/v1/albums", body);
	assert_error(&unplaced, 409, "needs-placement");
	none = post(fx, "/api/v1/albums", "{\"title_id\": 999999}");
	assert_error(&none, 404, "not-found");
	g_assert_cmpint(N("SELECT coalesce(sum(titles_added + searches), 0) FROM api_token_use"), ==, 0);
	set_music_defaults(fx);
	added = post(fx, "/api/v1/albums", body);
	g_assert_cmpuint(added.status, ==, 200);
	again = post(fx, "/api/v1/albums", body);
	g_assert_cmpuint(again.status, ==, 200);
	g_assert_cmpint(N("SELECT sum(titles_added) FROM api_token_use"), ==, 1);
	g_assert_cmpint(N("SELECT sum(searches) FROM api_token_use"), ==, 1);
}

/* An import folder of Music is no place for an album: the card must not take
 * it, or the kinds must not say ready. */
static void
test_import_folder(Fixture *fx, gconstpointer data)
{
	gint64 album = stored_album(fx, "Lanterns Over Copperfen", MADE_ALBUM);
	g_autofree gchar *body = g_strdup_printf("{\"title_id\": %" G_GINT64_FORMAT "}", album);
	g_auto(AxisTestReply) kinds = { 0 };
	g_auto(AxisTestReply) added = { 0 };
	g_autoptr(JsonParser) parser = NULL;
	g_autoptr(GError) error = NULL;
	AxisRequestDefaults defaults;
	gboolean ready;

	set_music_defaults(fx);
	N("UPDATE library_root SET mode = 'import' WHERE id = %" G_GINT64_FORMAT " RETURNING id", fx->music_root);
	g_assert_true(axis_requests_get_defaults(fx->r->requests, &defaults, &error));
	g_assert_no_error(error);
	g_assert_cmpint(defaults.music_root, ==, fx->music_root);
	g_assert_false(axis_requests_set_defaults(fx->r->requests, &defaults, &error));
	g_assert_error(error, AXIS_REQUESTS_ERROR, AXIS_REQUESTS_ERROR_INVALID);
	kinds = get(fx, "/api/v1/titles/kinds");
	ready = json_object_get_boolean_member(kind_entry(root_of(&kinds, &parser), "album"), "ready");
	added = post(fx, "/api/v1/albums", body);
	g_test_message("ready %d, add %u %s", ready, added.status, added.body);
	g_assert_false(ready);
	assert_error(&added, 409, "needs-placement");
}

/* An album Music has, its switch off: left as it is, to the last column. */
static void
test_album_kept(Fixture *fx, gconstpointer data)
{
	gint64 album = stored_album(fx, "Lanterns Over Copperfen", MADE_ALBUM);
	g_autofree gchar *body = g_strdup_printf("{\"title_id\": %" G_GINT64_FORMAT "}", album);
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_auto(AxisTestReply) added = { 0 };
	gint64 jobs;
	gint64 events;

	set_music_defaults(fx);
	N("INSERT INTO music_album (title_id, profile_id, root_id, get_missing, added_how) VALUES (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ", NULL, false, 'on_disk') RETURNING id", album, fx->music_profile);
	before = Q("SELECT a::text FROM music_album a");
	jobs = N("SELECT count(*) FROM job");
	events = N("SELECT count(*) FROM music_event");
	added = post(fx, "/api/v1/albums", body);
	g_assert_cmpuint(added.status, ==, 200);
	g_assert_nonnull(strstr(added.body, "\"added\":false"));
	after = Q("SELECT a::text FROM music_album a");
	g_assert_cmpstr(before, ==, after);
	g_assert_cmpint(N("SELECT count(*) FROM job"), ==, jobs);
	g_assert_cmpint(N("SELECT count(*) FROM music_event"), ==, events);
}

/* What a new album starts by itself: the fetch of its releases, no more. */
static void
test_album_starts(Fixture *fx, gconstpointer data)
{
	gint64 album = stored_album(fx, "Lanterns Over Copperfen", MADE_ALBUM);
	g_autofree gchar *body = g_strdup_printf("{\"title_id\": %" G_GINT64_FORMAT "}", album);
	g_auto(AxisTestReply) added = { 0 };
	g_autofree gchar *kinds = NULL;
	g_autofree gchar *said = NULL;

	set_music_defaults(fx);
	added = post(fx, "/api/v1/albums", body);
	g_assert_cmpuint(added.status, ==, 200);
	kinds = Q("SELECT coalesce(string_agg(kind, ',' ORDER BY kind), '') FROM job");
	said = Q("SELECT text FROM music_event WHERE kind = 'added'");
	g_test_message("jobs: %s; history: %s", kinds, said);
	g_assert_cmpstr(kinds, ==, "music.releases");
	g_assert_cmpstr(said, ==, "Added through the API, to get the whole album.");
	g_assert_cmpint(N("SELECT count(*) FROM music_soulseek_search"), ==, 0);
}

static void
test_races(Fixture *fx, gconstpointer data)
{
	gint64 book = axis_test_requests_book(fx->r, "The Copper Lantern", "Cy Placeholder", 2031);
	gint64 album = stored_album(fx, "Lanterns Over Copperfen", MADE_ALBUM);
	g_autofree gchar *book_body = g_strdup_printf("{\"title_id\": %" G_GINT64_FORMAT "}", book);
	g_autofree gchar *album_body = g_strdup_printf("{\"title_id\": %" G_GINT64_FORMAT "}", album);
	Racer books[4] = { { 0 } };
	Racer albums[4] = { { 0 } };
	guint added = 0;
	guint i;

	axis_test_requests_set_book_defaults(fx->r);
	set_music_defaults(fx);
	for (i = 0; i < 4; i++) {
		books[i].method = albums[i].method = "POST";
		books[i].path = "/api/v1/books";
		books[i].body = book_body;
		albums[i].path = "/api/v1/albums";
		albums[i].body = album_body;
	}
	run_race(fx, books, 4, 0);
	for (i = 0; i < 4; i++) {
		g_assert_cmpuint(books[i].status, ==, 200);
		added += books[i].added ? 1 : 0;
	}
	g_assert_cmpuint(added, ==, 1);
	g_assert_cmpint(N("SELECT count(*) FROM book"), ==, 1);
	run_race(fx, albums, 4, 0);
	for (added = 0, i = 0; i < 4; i++) {
		g_assert_cmpuint(albums[i].status, ==, 200);
		added += albums[i].added ? 1 : 0;
	}
	g_assert_cmpuint(added, ==, 1);
	g_assert_cmpint(N("SELECT count(*) FROM music_album"), ==, 1);
	g_assert_cmpint(N("SELECT sum(titles_added) FROM api_token_use"), ==, 2);
}

/* Two books that look alike, added at the same moment: one is refused. */
static void
test_race_alike(Fixture *fx, gconstpointer data)
{
	Racer racers[2] = { { 0 } };
	gchar *bodies[2] = { NULL, NULL };
	guint round;
	guint both = 0;

	axis_test_requests_set_book_defaults(fx->r);
	for (round = 0; round < 10; round++) {
		g_autofree gchar *name = g_strdup_printf("The Copper Lantern %c", 'A' + (gint)round);
		guint i;

		for (i = 0; i < 2; i++) {
			g_free(bodies[i]);
			bodies[i] = g_strdup_printf("{\"title_id\": %" G_GINT64_FORMAT "}",
				axis_test_requests_book(fx->r, name, "Cy Placeholder", 2031));
			memset(&racers[i], 0, sizeof(racers[i]));
			racers[i].method = "POST";
			racers[i].path = "/api/v1/books";
			racers[i].body = bodies[i];
		}
		run_race(fx, racers, 2, 0);
		if (racers[0].added && racers[1].added)
			both++;
	}
	g_free(bodies[0]);
	g_free(bodies[1]);
	g_test_message("both of two look-alikes were added in %u of 10 rounds", both);
	g_assert_cmpuint(both, ==, 0);
}

/* A series that the store's search result does not mark as adult, and its
 * provider's full record does. */
static void
test_adult_late(Fixture *fx, gconstpointer data)
{
	static const gchar record[] = "{\"id\":\"201\",\"kind\":\"series\",\"title\":\"Fixture Street\",\"year\":2021,"
		"\"status\":\"ended\",\"overview\":\"A made-up series.\",\"adult\":true,\"seasons\":[{\"number\":1,"
		"\"name\":\"Season 1\",\"air_date\":\"2021-02-01\",\"episodes\":2}]}";
	g_autoptr(GBytes) bytes = g_bytes_new_static(record, strlen(record));
	g_auto(AxisTestReply) found = { 0 };
	g_auto(AxisTestReply) first = { 0 };
	g_auto(AxisTestReply) second = { 0 };
	g_autoptr(JsonParser) parser = NULL;
	g_autofree gchar *path = NULL;
	JsonObject *title;

	found = get(fx, "/api/v1/titles?kind=series&query=fixture+street");
	title = named(json_object_get_array_member(root_of(&found, &parser), "titles"), "Fixture Street");
	g_assert_nonnull(title);
	g_assert_cmpstr(json_object_get_string_member(title, "provider_id"), ==, "201");
	path = g_strdup_printf("/api/v1/titles/%" G_GINT64_FORMAT, json_object_get_int_member(title, "title_id"));
	axis_test_plex_route_full(fx->r->fa->api, "/title/series/201", 200, "application/json", bytes, NULL);
	first = get(fx, path);
	second = get(fx, path);
	g_test_message("first %u, second %u", first.status, second.status);
	assert_error(&second, 404, "not-found");
	assert_error(&first, 404, "not-found");
}

/* A series read long ago, which has a new season at its provider now. */
static void
test_season_old(Fixture *fx, gconstpointer data)
{
	static const gchar record[] = "{\"id\":\"351\",\"kind\":\"series\",\"title\":\"Harbour of Glass\",\"year\":2020,"
		"\"status\":\"returning\",\"overview\":\"A made-up series.\",\"seasons\":["
		"{\"number\":1,\"name\":\"Season 1\",\"air_date\":\"2021-02-01\",\"episodes\":2},"
		"{\"number\":2,\"name\":\"Season 2\",\"air_date\":\"2022-02-01\",\"episodes\":2},"
		"{\"number\":3,\"name\":\"Season 3\",\"air_date\":\"2023-02-01\",\"episodes\":2},"
		"{\"number\":4,\"name\":\"Season 4\",\"air_date\":\"2024-02-01\",\"episodes\":2}]}";
	g_autoptr(GBytes) bytes = g_bytes_new_static(record, strlen(record));
	gint64 series = axis_test_requests_title(fx->r, AXIS_META_KIND_SERIES, AXIS_TEST_REQUESTS_HARBOUR);
	g_autofree gchar *path = g_strdup_printf("/api/v1/titles/%" G_GINT64_FORMAT, series);
	g_auto(AxisTestReply) read = { 0 };
	g_autoptr(JsonParser) parser = NULL;
	AxisMetaTitleAnswer page;
	g_autoptr(GError) error = NULL;

	N("UPDATE meta_title SET fetched_at = now() - interval '400 days', detail_fetched_at = now() - interval '400 days'"
		" WHERE id = %" G_GINT64_FORMAT " RETURNING id", series);
	axis_test_plex_route_full(fx->r->fa->api, "/title/series/351", 200, "application/json", bytes, NULL);
	read = get(fx, path);
	g_assert_cmpuint(read.status, ==, 200);
	g_test_message("%s", read.body);
	g_test_message("latest_season: %" G_GINT64_FORMAT, json_object_get_int_member(
		json_object_get_object_member(root_of(&read, &parser), "title"), "latest_season"));
	/* What the title's page in Axis reads at this moment. */
	memset(&page, 0, sizeof(page));
	g_assert_true(axis_meta_get_title(fx->r->meta, series, AXIS_META_DEFAULT_WAIT_MS, &page, &error));
	g_assert_no_error(error);
	axis_meta_title_answer_clear(&page);
	g_assert_cmpint(N("SELECT max(number) FROM meta_season WHERE title_id = %" G_GINT64_FORMAT, series), ==, 4);
	g_assert_cmpint(json_object_get_int_member(json_object_get_object_member(json_node_get_object(
		json_parser_get_root(parser)), "title"), "latest_season"), ==, 4);
}

/* Callers of the same words join one ask. */
static void
test_join(Fixture *fx, gconstpointer data)
{
	Racer racers[4] = { { 0 } };
	guint before = axis_test_musicbrainz_requests(fx->mb);
	guint i;

	axis_test_musicbrainz_slow(fx->mb, 1, 1500);
	for (i = 0; i < 4; i++) {
		racers[i].method = "GET";
		racers[i].path = i % 2 == 0 ? "/api/v1/titles?kind=album&query=copperfen+nights" :
			"/api/v1/titles?kind=album&query=Copperfen++NIGHTS";
		racers[i].token = fx->reader;
	}
	run_race(fx, racers, 4, 0);
	for (i = 0; i < 4; i++)
		g_assert_cmpuint(racers[i].status, ==, 200);
	g_test_message("MusicBrainz was asked %u times", axis_test_musicbrainz_requests(fx->mb) - before);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb) - before, ==, 1);
}

/* The longest account name and token name, and a "for" of 100: on every kind
 * the maker, the token's name and the beginning of "for" are kept. */
static void
test_for_longest(Fixture *fx, gconstpointer data)
{
	static const gchar *const paths[] = { "/api/v1/movies", "/api/v1/series", "/api/v1/books", "/api/v1/albums" };
	static const gchar *const tables[] = { "movie", "series", "book", "music_album" };
	static const gchar *const events[] = { "movie_event", "series_event", "book_event", "music_event" };
	g_autofree gchar *maker = g_strnfill(64, 'm');
	g_autofree gchar *name = g_strnfill(32, 't');
	g_autofree gchar *whom = g_strnfill(100, 'w');
	g_autofree gchar *kept = g_strnfill(88, 'w');
	g_autofree gchar *expected = g_strdup_printf("%s via API (%s) for %s", maker, name, kept);
	g_autoptr(GError) error = NULL;
	gchar *token = NULL;
	gint64 made = 0;
	guint i;

	axis_test_requests_set_defaults(fx->r);
	axis_test_requests_set_book_defaults(fx->r);
	set_music_defaults(fx);
	g_assert_true(axis_api_tokens_create(fx->tokens, fx->r->t->pool, fx->r->admin, maker, name, AXIS_API_SCOPE_ADD, 90,
		&token, &made, &error));
	g_assert_no_error(error);
	for (i = 0; i < G_N_ELEMENTS(paths); i++) {
		g_autofree gchar *body = NULL;
		g_autofree gchar *owner = NULL;
		g_autofree gchar *by = NULL;
		g_auto(AxisTestReply) added = { 0 };

		if (i < 2)
			body = g_strdup_printf("{\"tmdb_id\": %s, \"for\": \"%s\"}", i == 0 ? AXIS_TEST_REQUESTS_ORCHARD :
				AXIS_TEST_REQUESTS_HARBOUR, whom);
		else
			body = g_strdup_printf("{\"title_id\": %" G_GINT64_FORMAT ", \"for\": \"%s\"}", i == 2 ?
				axis_test_requests_book(fx->r, "The Copper Lantern", "Cy Placeholder", 2031) :
				stored_album(fx, "Lanterns Over Copperfen", MADE_ALBUM), whom);
		added = ask(fx, "POST", paths[i], token, body);
		if (added.status != 200)
			g_printerr("%s: answer %u: %s\n", paths[i], added.status, added.body);
		g_assert_cmpuint(added.status, ==, 200);
		owner = Q("SELECT coalesce(added_by, '(nobody)') FROM %s", tables[i]);
		g_assert_cmpstr(owner, ==, expected);
		by = Q("SELECT coalesce(by_user, '(nobody)') FROM %s WHERE kind = 'added' ORDER BY id LIMIT 1", events[i]);
		g_assert_cmpstr(by, ==, expected);
	}
	axis_secret_free(token);
}

/* A character that turns the direction of text around, so that a reader of
 * the history sees another order than the one stored: refused, on every add. */
static void
test_for_bidi(Fixture *fx, gconstpointer data)
{
	static const gchar *const turns[] = { "\\u202e", "\\u202a", "\\u2066", "\\u2069", "\\u200f", "\\u061c" };
	gint64 album = stored_album(fx, "Lanterns Over Copperfen", MADE_ALBUM);
	g_autofree gchar *album_body = g_strdup_printf("{\"title_id\": %" G_GINT64_FORMAT ", \"for\": \"a\\u202eb\"}", album);
	g_auto(AxisTestReply) refused_album = { 0 };
	guint i;

	axis_test_requests_set_defaults(fx->r);
	set_music_defaults(fx);
	for (i = 0; i < G_N_ELEMENTS(turns); i++) {
		g_autofree gchar *body = g_strdup_printf("{\"tmdb_id\": " AXIS_TEST_REQUESTS_ORCHARD ", \"for\": \"a%sb\"}",
			turns[i]);
		g_auto(AxisTestReply) refused = { 0 };
		g_autoptr(JsonParser) parser = NULL;

		refused = post(fx, "/api/v1/movies", body);
		assert_error(&refused, 400, "invalid");
		g_assert_cmpstr(json_object_get_string_member(root_of(&refused, &parser), "field"), ==, "for");
	}
	refused_album = post(fx, "/api/v1/albums", album_body);
	assert_error(&refused_album, 400, "invalid");
	g_assert_cmpint(N("SELECT (SELECT count(*) FROM movie) + (SELECT count(*) FROM music_album)"), ==, 0);
}

/* No album can be closed to requests, so add_album has no such refusal. */
static void
test_album_closed(Fixture *fx, gconstpointer data)
{
	gint64 album = stored_album(fx, "Lanterns Over Copperfen", MADE_ALBUM);
	g_autoptr(GError) error = NULL;

	g_assert_false(axis_requests_set_title_closed(fx->r->requests, album, TRUE, "root", &error));
	g_assert_nonnull(error);
}

/* A film search for the @n-th made-up words. */
static guint
search_film(
	Fixture      *fx,
	const gchar  *token,
	guint         n,
	gint64       *wait
){
	g_autofree gchar *path = g_strdup_printf("/api/v1/titles?kind=movie&query=saltmere+%u", n);
	g_auto(AxisTestReply) reply = ask(fx, "GET", path, token, NULL);

	if (reply.status != 200) {
		g_autoptr(JsonParser) parser = NULL;

		assert_error(&reply, 429, "token-limit");
		*wait = json_object_get_int_member(root_of(&reply, &parser), "wait");
	}
	return reply.status;
}

/* Scenarios: The thirty-first search of a minute; A search answered from what
 * Axis holds.  (The API's clock stands still, so that the minute does not
 * pass.) */
static void
test_search_budget(Fixture *fx, gconstpointer data)
{
	const gint64 start = g_get_monotonic_time();
	gchar *third = make_token(fx, "third", AXIS_API_SCOPE_READ);
	g_auto(AxisTestReply) kinds = { 0 };
	gint64 wait = 0;
	guint asked;
	guint i;

	axis_api_freeze_clock(fx->api, start);
	for (i = 0; i < 30; i++)
		g_assert_cmpuint(search_film(fx, fx->reader, i, &wait), ==, 200);
	asked = axis_test_plex_n_requests(fx->r->fa->api);
	g_assert_cmpuint(search_film(fx, fx->reader, 30, &wait), ==, 429);
	g_assert_cmpint(wait, ==, 60);
	/* What the budget refuses asks nobody and costs the token's 300 calls
	 * nothing. */
	for (i = 0; i < 280; i++)
		g_assert_cmpuint(search_film(fx, fx->reader, 30, &wait), ==, 429);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->r->fa->api), ==, asked);
	kinds = ask(fx, "GET", "/api/v1/titles/kinds", fx->reader, NULL);
	g_assert_cmpuint(kinds.status, ==, 200);
	/* Another token's own budget; what Axis saved is answered from there, and
	 * counts nothing. */
	for (i = 0; i < 5; i++)
		g_assert_cmpuint(search_film(fx, fx->token, 0, &wait), ==, 200);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->r->fa->api), ==, asked);
	for (i = 0; i < 30; i++)
		g_assert_cmpuint(search_film(fx, fx->token, 100 + i, &wait), ==, 200);
	/* All tokens together have asked 60 times. */
	g_assert_cmpuint(search_film(fx, third, 200, &wait), ==, 429);
	/* The minute is over. */
	axis_api_freeze_clock(fx->api, start + 60 * G_USEC_PER_SEC);
	g_assert_cmpuint(search_film(fx, third, 200, &wait), ==, 200);
	g_assert_cmpuint(search_film(fx, fx->reader, 30, &wait), ==, 200);
	axis_secret_free(third);
}

/* A search of albums that joins one under way is not counted, and one that
 * asks MusicBrainz is. */
static void
test_search_budget_album(Fixture *fx, gconstpointer data)
{
	Racer racers[2] = { { 0 } };
	gint64 wait = 0;
	guint i;

	for (i = 0; i < 2; i++) {
		racers[i].method = "GET";
		racers[i].path = "/api/v1/titles?kind=album&query=saltmere";
		racers[i].token = fx->reader;
	}
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	axis_api_freeze_clock(fx->api, g_get_monotonic_time());
	for (i = 0; i < 28; i++)
		g_assert_cmpuint(search_film(fx, fx->reader, i, &wait), ==, 200);
	axis_test_musicbrainz_hanging(fx->mb, 20);
	run_race(fx, racers, 2, 0);
	for (i = 0; i < 2; i++)
		g_assert_cmpuint(racers[i].status, ==, 200);
	/* 28 films and one album: one is left. */
	g_assert_cmpuint(search_film(fx, fx->reader, 28, &wait), ==, 200);
	g_assert_cmpuint(search_film(fx, fx->reader, 29, &wait), ==, 429);
}

/* Scenario: Album searches wait for MusicBrainz.  Four of them while it does
 * not answer, and another call of another token: two are told stale at once,
 * so that the API's other two threads answer. */
static void
test_threads(Fixture *fx, gconstpointer data)
{
	Racer racers[5] = { { 0 } };
	static const gchar *const paths[] = {
		"/api/v1/titles?kind=album&query=saltmere+one", "/api/v1/titles?kind=album&query=saltmere+two",
		"/api/v1/titles?kind=album&query=saltmere+three", "/api/v1/titles?kind=album&query=saltmere+four",
		"/api/v1/titles/kinds"
	};
	guint at_once = 0;
	guint i;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	axis_test_musicbrainz_hanging(fx->mb, 20);
	for (i = 0; i < 5; i++) {
		racers[i].method = "GET";
		racers[i].path = paths[i];
		racers[i].token = i < 4 ? fx->reader : fx->token;
	}
	run_race(fx, racers, 5, 500);
	for (i = 0; i < 4; i++) {
		g_assert_cmpuint(racers[i].status, ==, 200);
		/* (One that waits does so for a second and a half.) */
		if (racers[i].took_ms < 1500)
			at_once++;
	}
	g_test_message("%u of 4 were answered at once; the other token's call took %" G_GINT64_FORMAT " ms", at_once,
		racers[4].took_ms);
	g_assert_cmpuint(at_once, ==, 2);
	g_assert_cmpuint(racers[4].status, ==, 200);
	g_assert_cmpint(racers[4].took_ms, <, 1000);
}

typedef struct
{
	Fixture     *fx;
	const gchar *words;
	guint        after_ms;	/* it begins so much later */
} Background;

/* A look-up of the Music module's own, in the background. */
static gpointer
look_up(gpointer user_data)
{
	Background *work = user_data;
	g_autoptr(GPtrArray) artists = NULL;
	g_autoptr(GError) error = NULL;

	g_usleep(work->after_ms * 1000);
	g_assert_true(axis_meta_music_find_artists(work->fx->r->meta, work->words, FALSE, NULL, &artists, NULL, &error));
	g_assert_no_error(error);
	return NULL;
}

/* Scenario: Music works in the background.  One look-up of Music is out, a
 * client searches for an album, and only then a second look-up of Music
 * comes: it is sent before the client's all the same. */
static void
test_album_last(Fixture *fx, gconstpointer data)
{
	Background first = { fx, "Bo Sample", 0 };
	Background second = { fx, "Ann Example", 500 };
	g_auto(AxisTestReply) found = { 0 };
	const guint before = axis_test_musicbrainz_requests(fx->mb);
	const gint64 until = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;
	g_autofree gchar *asked = NULL;
	const gchar *music;
	const gchar *client;
	GThread *one;
	GThread *two;

	axis_test_musicbrainz_slow(fx->mb, 1, 1500);
	one = g_thread_new("first", look_up, &first);
	while (axis_test_musicbrainz_requests(fx->mb) == before) {
		g_assert_cmpint(g_get_monotonic_time(), <, until);
		g_usleep(10000);
	}
	two = g_thread_new("second", look_up, &second);
	found = ask(fx, "GET", "/api/v1/titles?kind=album&query=copperfen+nights", fx->reader, NULL);
	g_assert_cmpuint(found.status, ==, 200);
	g_thread_join(one);
	g_thread_join(two);
	while (axis_test_musicbrainz_requests(fx->mb) < before + 3) {
		g_assert_cmpint(g_get_monotonic_time(), <, until);
		g_usleep(10000);
	}
	asked = axis_test_plex_transcript(fx->mb->api);
	music = strstr(asked, "Example");
	client = strstr(asked, "ights");
	g_assert_nonnull(music);
	g_assert_nonnull(client);
	g_assert_true(music < client);
}

/* Scenario: A provider that does not answer: no error, no titles, stale. */
static void
test_provider_down(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) reply = { 0 };
	g_autoptr(GBytes) bytes = g_bytes_new_static("{}", 2);
	g_autoptr(JsonParser) parser = NULL;
	JsonObject *root;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	axis_test_plex_route_full(fx->r->fa->api, "/search/film", 500, "application/json", bytes, NULL);
	reply = get(fx, "/api/v1/titles?kind=movie&query=nothing+stored");
	g_assert_cmpuint(reply.status, ==, 200);
	root = root_of(&reply, &parser);
	g_assert_cmpuint(json_array_get_length(json_object_get_array_member(root, "titles")), ==, 0);
	g_assert_true(json_object_get_boolean_member(root, "stale"));
}

/* A series read long ago whose provider does not answer: what is stored, and
 * the answer says so. */
static void
test_season_unanswered(Fixture *fx, gconstpointer data)
{
	gint64 series = axis_test_requests_title(fx->r, AXIS_META_KIND_SERIES, AXIS_TEST_REQUESTS_HARBOUR);
	g_autofree gchar *path = g_strdup_printf("/api/v1/titles/%" G_GINT64_FORMAT, series);
	g_autoptr(GBytes) bytes = g_bytes_new_static("{}", 2);
	g_auto(AxisTestReply) fresh = { 0 };
	g_auto(AxisTestReply) old = { 0 };
	g_autoptr(JsonParser) parser = NULL;
	g_autoptr(JsonParser) parser_old = NULL;
	JsonObject *root;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	fresh = get(fx, path);
	g_assert_cmpuint(fresh.status, ==, 200);
	g_assert_false(json_object_get_boolean_member(root_of(&fresh, &parser), "stale"));
	N("UPDATE meta_title SET fetched_at = now() - interval '400 days', detail_fetched_at = now() - interval '400 days'"
		" WHERE id = %" G_GINT64_FORMAT " RETURNING id", series);
	axis_test_plex_route_full(fx->r->fa->api, "/title/series/" AXIS_TEST_REQUESTS_HARBOUR, 500, "application/json", bytes,
		NULL);
	old = get(fx, path);
	g_assert_cmpuint(old.status, ==, 200);
	root = root_of(&old, &parser_old);
	g_assert_true(json_object_get_boolean_member(root, "stale"));
	g_assert_cmpint(json_object_get_int_member(json_object_get_object_member(root, "title"), "latest_season"), >, 0);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	AXIS_TEST_ADD_DB_CASE("/api-search/kinds", Fixture, NULL, test_kinds);
	AXIS_TEST_ADD_DB_CASE("/api-search/movie", Fixture, NULL, test_movie);
	AXIS_TEST_ADD_DB_CASE("/api-search/input", Fixture, NULL, test_search_input);
	AXIS_TEST_ADD_DB_CASE("/api-search/series-seasons", Fixture, NULL, test_series_seasons);
	AXIS_TEST_ADD_DB_CASE("/api-search/not-found", Fixture, NULL, test_not_found);
	AXIS_TEST_ADD_DB_CASE("/api-search/book-search", Fixture, NULL, test_book_search);
	AXIS_TEST_ADD_DB_CASE("/api-search/book", Fixture, NULL, test_book);
	AXIS_TEST_ADD_DB_CASE("/api-search/book-alike", Fixture, NULL, test_book_alike);
	AXIS_TEST_ADD_DB_CASE("/api-search/album", Fixture, NULL, test_album);
	AXIS_TEST_ADD_DB_CASE("/api-search/for", Fixture, NULL, test_for);
	AXIS_TEST_ADD_DB_CASE("/api-search/module-off", Fixture, NULL, test_module_off);
	AXIS_TEST_ADD_DB_CASE("/api-search/for-album", Fixture, NULL, test_for_album);
	AXIS_TEST_ADD_DB_CASE("/api-search/for-book", Fixture, NULL, test_for_book);
	AXIS_TEST_ADD_DB_CASE("/api-search/for-longest", Fixture, NULL, test_for_longest);
	AXIS_TEST_ADD_DB_CASE("/api-search/for-bidi", Fixture, NULL, test_for_bidi);
	AXIS_TEST_ADD_DB_CASE("/api-search/repeat-at-limit", Fixture, NULL, test_repeat_at_limit);
	AXIS_TEST_ADD_DB_CASE("/api-search/counts", Fixture, NULL, test_counts);
	AXIS_TEST_ADD_DB_CASE("/api-search/import-folder", Fixture, NULL, test_import_folder);
	AXIS_TEST_ADD_DB_CASE("/api-search/album-kept", Fixture, NULL, test_album_kept);
	AXIS_TEST_ADD_DB_CASE("/api-search/album-starts", Fixture, NULL, test_album_starts);
	AXIS_TEST_ADD_DB_CASE("/api-search/album-closed", Fixture, NULL, test_album_closed);
	AXIS_TEST_ADD_DB_CASE("/api-search/races", Fixture, NULL, test_races);
	AXIS_TEST_ADD_DB_CASE("/api-search/race-alike", Fixture, NULL, test_race_alike);
	AXIS_TEST_ADD_DB_CASE("/api-search/adult-late", Fixture, NULL, test_adult_late);
	AXIS_TEST_ADD_DB_CASE("/api-search/season-old", Fixture, NULL, test_season_old);
	AXIS_TEST_ADD_DB_CASE("/api-search/search-budget", Fixture, NULL, test_search_budget);
	AXIS_TEST_ADD_DB_CASE("/api-search/season-unanswered", Fixture, NULL, test_season_unanswered);
	AXIS_TEST_ADD_DB_CASE("/api-search/search-budget-album", Fixture, NULL, test_search_budget_album);
	AXIS_TEST_ADD_DB_CASE("/api-search/album-last", Fixture, NULL, test_album_last);
	AXIS_TEST_ADD_DB_CASE("/api-search/threads", Fixture, NULL, test_threads);
	AXIS_TEST_ADD_DB_CASE("/api-search/join", Fixture, NULL, test_join);
	AXIS_TEST_ADD_DB_CASE("/api-search/provider-down", Fixture, NULL, test_provider_down);
	return g_test_run();
}
