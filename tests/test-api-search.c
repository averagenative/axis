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
	return g_test_run();
}
