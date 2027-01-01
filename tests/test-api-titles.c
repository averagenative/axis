/*
 * test-api-titles.c - the API's add_movie and add_series (add-title-api),
 * against the request layers' fixture and its made-up titles
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Every database, directory and port is the test's own; the details
 * provider is the tests' fixture provider, which the API is told to use in
 * place of TMDb.
 */

#include <glib.h>
#include <htmx-glib.h>
#include <json-glib/json-glib.h>
#include <libsoup/soup.h>
#include <string.h>

#include "api/axis-api.h"
#include "api/axis-api-limits.h"
#include "api/axis-api-tokens.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-requests.h"
#include "axis-test-web.h"
#include "meta/axis-meta-tvdb.h"
#include "web/axis-secret.h"
#include "web/axis-web-auth.h"

typedef struct
{
	AxisTestRequests *r;
	AxisWebAuth      *auth;
	AxisApiTokens    *tokens;
	AxisApi          *api;
	HtmxServer       *server;
	SoupSession      *session;
	guint16           port;
	gchar            *token;	/* root's, read and add titles */
	gchar            *reader;	/* root's, read */
	gchar            *actor;	/* root's, read and act */
	gchar            *replacer;	/* root's, read, act and replace */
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

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	axis_test_log_allow(G_LOG_LEVEL_MESSAGE, "API: * could not be added: *");
	axis_test_log_allow(G_LOG_LEVEL_MESSAGE, "API: token seerr-bridge reached a ceiling *");
	fx->r = axis_test_requests_new();
	if (fx->r == NULL)
		return;
	/* ("tvdb": with TheTVDB's stand-in beside the record's provider.) */
	if (data != NULL)
		axis_test_requests_add_tvdb(fx->r);
	axis_test_requests_declare(fx->r);
	g_assert_true(axis_settings_add_table(fx->r->settings, AXIS_API_MODULE_ID, axis_api_get_module()->settings, &error));
	g_assert_no_error(error);
	axis_test_requests_ready(fx->r);
	fx->auth = axis_web_auth_new(NULL, "", AXIS_SECURE_COOKIES_AUTO, &error);
	g_assert_no_error(error);
	fx->tokens = axis_api_tokens_new();
	fx->token = make_token(fx, "seerr-bridge", AXIS_API_SCOPE_ADD);
	fx->reader = make_token(fx, "reader", AXIS_API_SCOPE_READ);
	fx->actor = make_token(fx, "actor", AXIS_API_SCOPE_ACT);
	fx->replacer = make_token(fx, "replacer", AXIS_API_SCOPE_REPLACE);

	memset(&engine, 0, sizeof(engine));
	engine.pool = fx->r->t->pool;
	engine.tokens = fx->tokens;
	engine.auth = fx->auth;
	engine.settings = fx->r->settings;
	engine.requests = fx->r->requests;
	engine.meta = fx->r->meta;
	engine.title_provider = "fixture";
	fx->api = axis_api_new(&engine);
	fx->server = htmx_server_new();
	axis_api_install(fx->api, fx->server, 0);
	g_assert_true(htmx_server_listen_on(fx->server, "127.0.0.1", 0, &error));
	g_assert_no_error(error);
	g_assert_true(htmx_server_start(fx->server, &error));
	g_assert_no_error(error);
	fx->port = axis_test_web_port(fx->server);
	fx->session = soup_session_new_with_options("proxy-resolver", (GProxyResolver *)NULL, "timeout", 20u, NULL);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	if (fx->r == NULL)
		return;
	g_object_unref(fx->session);
	htmx_server_stop(fx->server);
	axis_api_free(fx->api);
	g_object_unref(fx->server);
	axis_secret_free(fx->token);
	axis_secret_free(fx->reader);
	axis_secret_free(fx->actor);
	axis_secret_free(fx->replacer);
	axis_api_tokens_free(fx->tokens);
	axis_web_auth_free(fx->auth);
	axis_test_requests_free(fx->r);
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
post(
	Fixture     *fx,
	const gchar *path,
	const gchar *token,
	const gchar *body
){
	return ask(fx, "POST", path, token, body);
}

/* The bodies of the calls made most. */
#define ORCHARD "{\"tmdb_id\": " AXIS_TEST_REQUESTS_ORCHARD "}"
#define LEDGER  "{\"tmdb_id\": " AXIS_TEST_REQUESTS_LEDGER "}"
#define HARBOUR "{\"tmdb_id\": " AXIS_TEST_REQUESTS_HARBOUR "}"
#define HARBOUR_SEASONS(list) "{\"tmdb_id\": " AXIS_TEST_REQUESTS_HARBOUR ", \"seasons\": [" list "]}"

static AxisTestReply
add_movie(
	Fixture     *fx,
	const gchar *body
){
	return post(fx, "/api/v1/movies", fx->token, body);
}

static AxisTestReply
add_series(
	Fixture     *fx,
	const gchar *body
){
	return post(fx, "/api/v1/series", fx->token, body);
}

/* "0:false,1:true,...": the seasons of the one series. */
static gchar *
seasons_on(Fixture *fx)
{
	return Q("SELECT string_agg(number || ':' || monitored, ',' ORDER BY number) FROM series_season");
}

/* The answer's "title" object (owned by the returned parser). */
static JsonObject *
title_of(
	AxisTestReply  *reply,
	JsonParser    **parser
){
	*parser = json_parser_new();
	g_assert_true(json_parser_load_from_data(*parser, reply->body, -1, NULL));
	return json_object_get_object_member(json_node_get_object(json_parser_get_root(*parser)), "title");
}

static void
assert_error(
	AxisTestReply *reply,
	guint          status,
	const gchar   *word
){
	g_autoptr(JsonParser) parser = json_parser_new();

	g_assert_cmpuint(reply->status, ==, status);
	g_assert_true(json_parser_load_from_data(parser, reply->body, -1, NULL));
	g_assert_cmpstr(json_object_get_string_member(json_node_get_object(json_parser_get_root(parser)), "error"), ==,
		word);
}

/* The seconds the error says to wait, the same in Retry-After; 0: none. */
static gint64
wait_of(AxisTestReply *reply)
{
	g_autoptr(JsonParser) parser = json_parser_new();
	const gchar *header = soup_message_headers_get_one(soup_message_get_response_headers(reply->message), "Retry-After");
	JsonObject *error;
	gint64 wait;

	g_assert_true(json_parser_load_from_data(parser, reply->body, -1, NULL));
	error = json_node_get_object(json_parser_get_root(parser));
	if (json_object_get_null_member(error, "wait")) {
		g_assert_null(header);
		return 0;
	}
	wait = json_object_get_int_member(error, "wait");
	g_assert_nonnull(header);
	g_assert_cmpint(g_ascii_strtoll(header, NULL, 10), ==, wait);
	return wait;
}

/* Scenario: A movie is added with the defaults and searched for, once. */
static void
test_add_movie(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) first = { 0 };
	g_auto(AxisTestReply) again = { 0 };
	g_autoptr(JsonParser) parser = NULL;
	g_autoptr(JsonParser) parser2 = NULL;
	JsonObject *title;

	axis_test_requests_set_defaults(fx->r);
	first = post(fx, "/api/v1/movies", fx->token, "{\"tmdb_id\": " AXIS_TEST_REQUESTS_ORCHARD "}");
	g_assert_cmpuint(first.status, ==, 200);
	title = title_of(&first, &parser);
	g_assert_cmpstr(json_object_get_string_member(title, "kind"), ==, "movie");
	g_assert_true(json_object_get_boolean_member(title, "added"));
	g_assert_cmpint(json_object_get_int_member(title, "tmdb_id"), ==, 301);
	g_assert_cmpint(json_array_get_length(json_object_get_array_member(title, "seasons")), ==, 0);
	g_assert_cmpint(N("SELECT count(*) FROM movie WHERE root_id = %" G_GINT64_FORMAT " AND quality_profile_id = %"
		G_GINT64_FORMAT " AND monitored", fx->r->films_root, fx->r->profile_id), ==, 1);
	g_assert_cmpint(N("SELECT count(*) FROM job WHERE kind = 'movies.search'"), ==, 1);
	/* No request row: nobody in Axis asked for it. */
	g_assert_cmpint(N("SELECT count(*) FROM request"), ==, 0);

	/* Again: the same movie, nothing added, nothing searched for again. */
	again = post(fx, "/api/v1/movies", fx->token, "{\"tmdb_id\": " AXIS_TEST_REQUESTS_ORCHARD "}");
	g_assert_cmpuint(again.status, ==, 200);
	title = title_of(&again, &parser2);
	g_assert_false(json_object_get_boolean_member(title, "added"));
	g_assert_cmpint(N("SELECT count(*) FROM movie"), ==, 1);
	g_assert_cmpint(N("SELECT count(*) FROM job WHERE kind = 'movies.search'"), ==, 1);
}

/* Scenario: Without defaults a title Axis lacks is not added. */
static void
test_needs_placement(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) reply = { 0 };

	reply = post(fx, "/api/v1/movies", fx->token, "{\"tmdb_id\": " AXIS_TEST_REQUESTS_ORCHARD "}");
	assert_error(&reply, 409, "needs-placement");
	g_assert_cmpint(N("SELECT count(*) FROM movie"), ==, 0);
}

/* Scenario: A number the provider does not have. */
static void
test_not_found(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) movie = { 0 };
	g_auto(AxisTestReply) series = { 0 };

	axis_test_requests_set_defaults(fx->r);
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	movie = post(fx, "/api/v1/movies", fx->token, "{\"tmdb_id\": 999999}");
	assert_error(&movie, 404, "not-found");
	/* A series' number is not a film's. */
	series = post(fx, "/api/v1/movies", fx->token, "{\"tmdb_id\": " AXIS_TEST_REQUESTS_HARBOUR "}");
	g_assert_cmpuint(series.status, ==, 404);
	g_assert_cmpint(N("SELECT count(*) FROM movie"), ==, 0);
}

/* Scenario: A series' given seasons are monitored, and only they. */
static void
test_add_series_seasons(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) reply = { 0 };
	g_auto(AxisTestReply) more = { 0 };
	g_autoptr(JsonParser) parser = NULL;
	g_autofree gchar *monitored = NULL;
	g_autofree gchar *widened = NULL;
	JsonObject *title;
	JsonArray *seasons;

	axis_test_requests_set_defaults(fx->r);
	reply = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": " AXIS_TEST_REQUESTS_HARBOUR ", \"seasons\": [3, 2, 2]}");
	g_assert_cmpuint(reply.status, ==, 200);
	title = title_of(&reply, &parser);
	g_assert_cmpstr(json_object_get_string_member(title, "kind"), ==, "series");
	g_assert_true(json_object_get_boolean_member(title, "added"));
	seasons = json_object_get_array_member(title, "seasons");
	g_assert_cmpint(json_array_get_length(seasons), ==, 2);
	g_assert_cmpint(json_array_get_int_element(seasons, 0), ==, 2);
	g_assert_cmpint(json_array_get_int_element(seasons, 1), ==, 3);
	monitored = Q("SELECT string_agg(ss.number || ':' || ss.monitored, ',' ORDER BY ss.number) FROM series s"
		" JOIN series_season ss ON ss.series_id = s.id");
	g_assert_cmpstr(monitored, ==, "0:false,1:false,2:true,3:true");
	g_assert_cmpint(N("SELECT count(*) FROM job WHERE kind = 'tv.search'"), >=, 1);

	/* Asked again with another season: it is switched on, none off. */
	more = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": " AXIS_TEST_REQUESTS_HARBOUR ", \"seasons\": [1]}");
	g_assert_cmpuint(more.status, ==, 200);
	widened = Q("SELECT string_agg(ss.number || ':' || ss.monitored, ',' ORDER BY ss.number) FROM series s"
		" JOIN series_season ss ON ss.series_id = s.id");
	g_assert_cmpstr(widened, ==, "0:false,1:true,2:true,3:true");
	g_assert_cmpint(N("SELECT count(*) FROM series"), ==, 1);
}

/* Scenario: Without seasons, every season but the specials. */
static void
test_add_series_whole(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) reply = { 0 };
	g_autofree gchar *monitored = NULL;

	axis_test_requests_set_defaults(fx->r);
	reply = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": " AXIS_TEST_REQUESTS_HARBOUR "}");
	g_assert_cmpuint(reply.status, ==, 200);
	monitored = Q("SELECT string_agg(ss.number || ':' || ss.monitored, ',' ORDER BY ss.number) FROM series s"
		" JOIN series_season ss ON ss.series_id = s.id");
	g_assert_cmpstr(monitored, ==, "0:false,1:true,2:true,3:true");
}

/* Scenario: A season the record does not have refuses the whole call. */
static void
test_unknown_season(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) reply = { 0 };

	axis_test_requests_set_defaults(fx->r);
	reply = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": " AXIS_TEST_REQUESTS_HARBOUR ", \"seasons\": [2, 7]}");
	assert_error(&reply, 400, "invalid");
	g_assert_cmpint(N("SELECT count(*) FROM series"), ==, 0);
}

/* Scenario: A read token cannot add. */
static void
test_read_token(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) reply = { 0 };

	axis_test_requests_set_defaults(fx->r);
	reply = post(fx, "/api/v1/movies", fx->reader, "{\"tmdb_id\": " AXIS_TEST_REQUESTS_ORCHARD "}");
	g_assert_cmpuint(reply.status, ==, 403);
	g_assert_cmpint(N("SELECT count(*) FROM movie"), ==, 0);
}

/* Scenario: An id as text is refused by the strict reader. */
static void
test_strict_input(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) text = { 0 };
	g_auto(AxisTestReply) extra = { 0 };

	axis_test_requests_set_defaults(fx->r);
	text = post(fx, "/api/v1/movies", fx->token, "{\"tmdb_id\": \"301\"}");
	assert_error(&text, 400, "invalid");
	extra = post(fx, "/api/v1/movies", fx->token, "{\"tmdb_id\": 301, \"root_id\": 1}");
	g_assert_cmpuint(extra.status, ==, 400);
	g_assert_cmpint(N("SELECT count(*) FROM movie"), ==, 0);
}

/* ── A repeat changes nothing, and nothing is half done ────────── */

/* Every search queued so far has run. */
static void
searches_done(Fixture *fx)
{
	g_autofree gchar *done = Q("WITH u AS (UPDATE job SET state = 'succeeded', finished_at = now() WHERE kind IN "
		"('tv.search', 'movies.search') AND state = 'queued' RETURNING 1) SELECT count(*)::text FROM u");

	g_assert_nonnull(done);
}

/* Scenario: The same call again searches for nothing again, also after the
 * first searches ran, and writes no line of history. */
static void
test_series_repeat(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) one = { 0 };
	g_auto(AxisTestReply) two = { 0 };
	g_autoptr(JsonParser) parser = NULL;
	JsonObject *title;
	gint64 events;

	axis_test_requests_set_defaults(fx->r);
	one = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": " AXIS_TEST_REQUESTS_HARBOUR ", \"seasons\": [1, 2]}");
	g_assert_cmpuint(one.status, ==, 200);
	g_assert_cmpint(N("SELECT count(*) FROM job WHERE kind = 'tv.search'"), ==, 2);
	searches_done(fx);
	events = N("SELECT count(*) FROM series_event");
	two = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": " AXIS_TEST_REQUESTS_HARBOUR ", \"seasons\": [1, 2]}");
	g_assert_cmpuint(two.status, ==, 200);
	title = title_of(&two, &parser);
	g_assert_false(json_object_get_boolean_member(title, "added"));
	g_assert_cmpuint(json_array_get_length(json_object_get_array_member(title, "seasons")), ==, 0);
	g_assert_cmpint(N("SELECT count(*) FROM series_event"), ==, events);
	g_assert_cmpint(N("SELECT count(*) FROM job WHERE kind = 'tv.search'"), ==, 2);
}

/* Scenario: What a person switched off after the first call stays off when
 * the call is sent again: an episode of one season, and the whole of another. */
static void
test_series_repeat_off(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) one = { 0 };
	g_auto(AxisTestReply) two = { 0 };
	g_autofree gchar *monitored = NULL;
	g_autoptr(GError) error = NULL;
	gint64 series;
	gint64 episode;

	axis_test_requests_set_defaults(fx->r);
	one = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": " AXIS_TEST_REQUESTS_HARBOUR ", \"seasons\": [1, 2]}");
	g_assert_cmpuint(one.status, ==, 200);
	series = N("SELECT id FROM series");
	episode = N("SELECT id FROM series_episode WHERE season_number = 1 AND number = 2");
	g_assert_true(axis_tv_set_episode_monitored(fx->r->tv, series, episode, FALSE, "root", &error));
	g_assert_no_error(error);
	g_assert_true(axis_tv_set_season_monitored(fx->r->tv, series, 2, FALSE, "root", &error));
	g_assert_no_error(error);
	searches_done(fx);
	two = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": " AXIS_TEST_REQUESTS_HARBOUR ", \"seasons\": [1, 2]}");
	g_assert_cmpuint(two.status, ==, 200);
	g_assert_cmpint(N("SELECT count(*) FROM series_episode WHERE id = %" G_GINT64_FORMAT " AND monitored", episode), ==,
		0);
	monitored = seasons_on(fx);
	g_assert_cmpstr(monitored, ==, "0:false,1:true,2:false,3:false");
	g_assert_cmpint(N("SELECT count(*) FROM job WHERE kind = 'tv.search' AND state = 'queued'"), ==, 0);
}

/* Scenario: A season that a person monitors, without one of its episodes, is
 * left so by the first call that names it, and is not searched for. */
static void
test_series_season_on(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) reply = { 0 };
	g_autoptr(GError) error = NULL;
	gint64 title = axis_test_requests_title(fx->r, AXIS_META_KIND_SERIES, AXIS_TEST_REQUESTS_HARBOUR);
	gint64 series = axis_test_requests_add_series(fx->r, title);
	gint64 episode = N("SELECT id FROM series_episode WHERE season_number = 1 AND number = 2");

	g_assert_true(axis_tv_set_season_monitored(fx->r->tv, series, 1, TRUE, "root", &error));
	g_assert_no_error(error);
	g_assert_true(axis_tv_set_episode_monitored(fx->r->tv, series, episode, FALSE, "root", &error));
	g_assert_no_error(error);
	reply = add_series(fx, HARBOUR_SEASONS("1"));
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpint(N("SELECT count(*) FROM series_episode WHERE id = %" G_GINT64_FORMAT " AND monitored", episode), ==,
		0);
	g_assert_cmpint(N("SELECT count(*) FROM job WHERE kind = 'tv.search'"), ==, 0);
}

/* Scenario: Seasons left out, for a series Axis has with one season on,
 * switches nothing on. */
static void
test_series_left_out(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) one = { 0 };
	g_auto(AxisTestReply) two = { 0 };
	g_autofree gchar *monitored = NULL;

	axis_test_requests_set_defaults(fx->r);
	one = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": " AXIS_TEST_REQUESTS_HARBOUR ", \"seasons\": [3]}");
	two = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": " AXIS_TEST_REQUESTS_HARBOUR "}");
	g_assert_cmpuint(two.status, ==, 200);
	g_assert_cmpuint(one.status, ==, 200);
	monitored = seasons_on(fx);
	g_assert_cmpstr(monitored, ==, "0:false,1:false,2:false,3:true");
}

/* Scenario: An empty list of seasons is refused. */
static void
test_series_empty_seasons(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) reply = { 0 };

	axis_test_requests_set_defaults(fx->r);
	reply = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": " AXIS_TEST_REQUESTS_HARBOUR ", \"seasons\": []}");
	assert_error(&reply, 400, "invalid");
	g_assert_cmpint(N("SELECT count(*) FROM series"), ==, 0);
}

/* Scenario: The provider fails: 503 with the seconds to wait, nothing added,
 * and the record of the call names the title. */
static void
test_provider_down(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) film = { 0 };
	g_auto(AxisTestReply) series = { 0 };
	g_autofree gchar *targets = NULL;

	axis_test_requests_set_defaults(fx->r);
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	axis_test_plex_clear_routes(fx->r->fa->api);
	axis_test_plex_route_full(fx->r->fa->api, "/title/film/" AXIS_TEST_REQUESTS_ORCHARD, 500, "text/plain", NULL, NULL);
	axis_test_plex_route_full(fx->r->fa->api, "/title/series/" AXIS_TEST_REQUESTS_HARBOUR, 500, "text/plain", NULL, NULL);
	film = post(fx, "/api/v1/movies", fx->token, "{\"tmdb_id\": " AXIS_TEST_REQUESTS_ORCHARD "}");
	series = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": " AXIS_TEST_REQUESTS_HARBOUR "}");
	g_assert_cmpint(N("SELECT (SELECT count(*) FROM movie) + (SELECT count(*) FROM series)"), ==, 0);
	assert_error(&film, 503, "busy");
	assert_error(&series, 503, "busy");
	g_assert_cmpint(wait_of(&film), >, 0);
	g_assert_cmpint(wait_of(&series), >, 0);
	targets = Q("SELECT string_agg(target || ' ' || titles_added || ' ' || searches, ', ' ORDER BY id) FROM api_token_use");
	g_assert_cmpstr(targets, ==, "movie tmdb:301 0 0, series tmdb:351 0 0");
}

/* Scenario: Without the provider's key the call is refused as a thing to set,
 * not as one to try again. */
static void
test_provider_no_key(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) reply = { 0 };
	g_autoptr(GError) error = NULL;

	axis_test_requests_set_defaults(fx->r);
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	g_assert_true(axis_settings_clear(fx->r->settings, "metadata.fixture_key", &error));
	g_assert_no_error(error);
	reply = add_movie(fx, ORCHARD);
	assert_error(&reply, 409, "needs-provider-key");
	g_assert_cmpint(wait_of(&reply), ==, 0);
	g_assert_cmpint(N("SELECT count(*) FROM movie"), ==, 0);
}

/* Scenario: A film Axis has, which a person switched off, is left alone, and
 * needs no defaults. */
static void
test_movie_existing(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) reply = { 0 };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	gint64 title = axis_test_requests_title(fx->r, AXIS_META_KIND_FILM, AXIS_TEST_REQUESTS_ORCHARD);
	gint64 movie = axis_test_requests_add_movie(fx->r, title);

	/* (No defaults set: a title Axis has needs none.) */
	g_assert_true(axis_movies_set_monitored(fx->r->movies, movie, FALSE, "root", NULL, &error));
	g_assert_no_error(error);
	before = Q("SELECT root_id || ':' || quality_profile_id || ':' || monitored FROM movie");
	reply = post(fx, "/api/v1/movies", fx->token, "{\"tmdb_id\": " AXIS_TEST_REQUESTS_ORCHARD "}");
	g_assert_cmpuint(reply.status, ==, 200);
	after = Q("SELECT root_id || ':' || quality_profile_id || ':' || monitored FROM movie");
	g_assert_cmpstr(before, ==, after);
	g_assert_cmpint(N("SELECT count(*) FROM job WHERE kind = 'movies.search'"), ==, 0);
}

typedef struct
{
	guint16      port;
	const gchar *token;
	const gchar *path;
	const gchar *body;
	guint        status;
	gboolean     added;
} Racer;

static gpointer
race(gpointer user_data)
{
	Racer *racer = user_data;
	g_autoptr(GMainContext) context = g_main_context_new();
	g_autoptr(SoupSession) session = NULL;
	g_autoptr(SoupMessage) message = NULL;
	g_autoptr(GBytes) body = g_bytes_new_static(racer->body, strlen(racer->body));
	g_autoptr(GBytes) answer = NULL;
	g_autofree gchar *url = g_strdup_printf("http://127.0.0.1:%u%s", (guint)racer->port, racer->path);
	g_autofree gchar *bearer = g_strconcat("Bearer ", racer->token, NULL);

	g_main_context_push_thread_default(context);
	session = soup_session_new_with_options("proxy-resolver", (GProxyResolver *)NULL, "timeout", 20u, NULL);
	message = soup_message_new("POST", url);
	soup_message_headers_append(soup_message_get_request_headers(message), "Authorization", bearer);
	soup_message_set_request_body_from_bytes(message, "application/json", body);
	answer = soup_session_send_and_read(session, message, NULL, NULL);
	racer->status = soup_message_get_status(message);
	racer->added = answer != NULL && g_strstr_len(g_bytes_get_data(answer, NULL), (gssize)g_bytes_get_size(answer),
		"\"added\":true") != NULL;
	g_clear_object(&message);
	g_clear_object(&session);
	g_main_context_pop_thread_default(context);
	return NULL;
}

/* The @n calls at once, until all are answered. */
static void
run_race(
	Fixture *fx,
	Racer   *racers,
	guint    n
){
	g_autoptr(GPtrArray) threads = g_ptr_array_new();
	gint64 until;
	guint i;

	for (i = 0; i < n; i++) {
		racers[i].port = fx->port;
		racers[i].token = fx->token;
		g_ptr_array_add(threads, g_thread_new("racer", race, &racers[i]));
	}
	until = g_get_monotonic_time() + 15 * G_USEC_PER_SEC;
	while (g_get_monotonic_time() < until && N("SELECT count(*) FROM api_token_use WHERE ended_at IS NOT NULL") < n)
		g_main_context_iteration(NULL, FALSE);
	until = g_get_monotonic_time() + G_USEC_PER_SEC;
	while (g_get_monotonic_time() < until)
		g_main_context_iteration(NULL, FALSE);
	for (i = 0; i < n; i++)
		g_thread_join(g_ptr_array_index(threads, i));
}

/* Scenario: Four calls at once for one series: one row, and one of them says
 * it added it. */
static void
test_series_at_once(Fixture *fx, gconstpointer data)
{
	Racer racers[4] = { { 0 } };
	guint i;
	guint added = 0;

	axis_test_requests_set_defaults(fx->r);
	for (i = 0; i < 4; i++) {
		racers[i].path = "/api/v1/series";
		racers[i].body = HARBOUR_SEASONS("1");
	}
	run_race(fx, racers, 4);
	for (i = 0; i < 4; i++) {
		g_assert_cmpuint(racers[i].status, ==, 200);
		added += racers[i].added ? 1 : 0;
	}
	g_assert_cmpuint(added, ==, 1);
	g_assert_cmpint(N("SELECT count(*) FROM series"), ==, 1);
	g_assert_cmpint(N("SELECT count(*) FROM job WHERE kind = 'tv.search'"), ==, 1);
}

/* Scenario: Hostile input: each refused, nothing added, nothing of it in the answer. */
static void
test_hostile_input(Fixture *fx, gconstpointer data)
{
	static const gchar *const bodies[] = {
		"{\"tmdb_id\": 0}", "{\"tmdb_id\": -5}", "{\"tmdb_id\": 2147483648}",
		"{\"tmdb_id\": 99999999999999999999999}", "{\"tmdb_id\": 351.5}", "{\"tmdb_id\": null}", "{}", "[]", "",
		"{\"tmdb_id\": 351, \"tmdb_id\": 352}", "{\"tmdb_id\": 351, \"seasons\": [-1]}",
		"{\"tmdb_id\": 351, \"seasons\": [4294967297]}", "{\"tmdb_id\": 351, \"seasons\": [\"1\"]}",
		"{\"tmdb_id\": 351, \"seasons\": 1}", "{\"tmdb_id\": 351, \"seasons\": null}",
		"{\"tmdb_id\": 351, \"<b>zz</b>\": 1}", NULL
	};
	g_autoptr(GString) many = g_string_new("{\"tmdb_id\": 351, \"seasons\": [1");
	guint i;

	axis_test_requests_set_defaults(fx->r);
	for (i = 0; bodies[i] != NULL; i++) {
		g_auto(AxisTestReply) reply = { 0 };

		reply = post(fx, "/api/v1/series", fx->token, bodies[i]);
		if (reply.status != 400)
			g_error("%s: %u %s", bodies[i], reply.status, reply.body);
		/* (An unknown member's name comes back as "field", as the reader gives
		 * it for every operation; no value does.) */
		g_assert_null(strstr(reply.body, "99999999"));
	}
	for (i = 0; i < 100; i++)
		g_string_append(many, ", 1");
	g_string_append(many, "]}");
	{
		g_auto(AxisTestReply) reply = { 0 };

		reply = post(fx, "/api/v1/series", fx->token, many->str);
		g_assert_cmpuint(reply.status, ==, 400);
	}
	g_assert_cmpint(N("SELECT count(*) FROM series"), ==, 0);
}

/* Scenario: A revoked token and no token add nothing. */
static void
test_revoked_token(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) none = { 0 };
	g_auto(AxisTestReply) revoked = { 0 };

	axis_test_requests_set_defaults(fx->r);
	none = post(fx, "/api/v1/movies", "axisapi_nothing", "{\"tmdb_id\": " AXIS_TEST_REQUESTS_ORCHARD "}");
	g_assert_cmpuint(none.status, ==, 401);
	axis_api_tokens_revoke(fx->tokens, N("SELECT id FROM api_token WHERE name = 'seerr-bridge'"));
	revoked = post(fx, "/api/v1/movies", fx->token, "{\"tmdb_id\": " AXIS_TEST_REQUESTS_ORCHARD "}");
	g_assert_cmpuint(revoked.status, ==, 401);
	g_assert_cmpint(N("SELECT count(*) FROM movie"), ==, 0);
}

/* ── What is refused ───────────────────────────────────────────── */

/* Scenario: A film closed to requests is not added. */
static void
test_movie_closed(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) reply = { 0 };
	g_autoptr(GError) error = NULL;
	gint64 title = axis_test_requests_title(fx->r, AXIS_META_KIND_FILM, AXIS_TEST_REQUESTS_ORCHARD);

	axis_test_requests_set_defaults(fx->r);
	g_assert_true(axis_requests_set_title_closed(fx->r->requests, title, TRUE, "root", &error));
	g_assert_no_error(error);
	reply = add_movie(fx, ORCHARD);
	assert_error(&reply, 409, "closed");
	g_assert_cmpint(N("SELECT count(*) FROM movie"), ==, 0);
	g_assert_cmpint(N("SELECT sum(titles_added + searches) FROM api_token_use"), ==, 0);
}

/* Scenario: A series closed to requests has no season switched on, also when
 * Axis has it. */
static void
test_series_closed(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) fresh = { 0 };
	g_auto(AxisTestReply) managed = { 0 };
	g_autofree gchar *monitored = NULL;
	g_autoptr(GError) error = NULL;
	gint64 title = axis_test_requests_title(fx->r, AXIS_META_KIND_SERIES, AXIS_TEST_REQUESTS_HARBOUR);

	axis_test_requests_set_defaults(fx->r);
	g_assert_true(axis_requests_set_title_closed(fx->r->requests, title, TRUE, "root", &error));
	g_assert_no_error(error);
	fresh = add_series(fx, HARBOUR);
	assert_error(&fresh, 409, "closed");
	g_assert_cmpint(N("SELECT count(*) FROM series"), ==, 0);
	axis_test_requests_add_series(fx->r, title);
	managed = add_series(fx, HARBOUR_SEASONS("1"));
	assert_error(&managed, 409, "closed");
	monitored = seasons_on(fx);
	g_assert_cmpstr(monitored, ==, "0:false,1:false,2:false,3:false");
}

/* Scenario: What the module refuses is answered so, adds nothing and does not
 * count for the ceiling. */
static void
test_refused(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) film = { 0 };
	g_auto(AxisTestReply) series = { 0 };

	axis_test_requests_set_defaults(fx->r);
	/* A disk that nothing can be written to. */
	axis_storage_force_volume_state(fx->r->t->storage, fx->r->volume_id, AXIS_VOLUME_READ_ONLY);
	film = add_movie(fx, ORCHARD);
	assert_error(&film, 409, "refused");
	g_assert_nonnull(strstr(film.body, "Axis's log says why"));
	series = add_series(fx, HARBOUR);
	assert_error(&series, 409, "refused");
	g_assert_cmpint(N("SELECT (SELECT count(*) FROM movie) + (SELECT count(*) FROM series)"), ==, 0);
	g_assert_cmpint(N("SELECT sum(titles_added + searches) FROM api_token_use"), ==, 0);
}

/* Scenario: With the Requests module, or the kind's, switched off, the call
 * is refused and says which. */
static void
test_module_off(Fixture *fx, gconstpointer data)
{
	static const gchar *const needed[] = { "metadata", "indexers", "downloads", "quality" };
	static AxisModuleInfo stand_ins[G_N_ELEMENTS(needed)];
	static const struct { const gchar *id; const gchar *path; const gchar *body; const gchar *says; } cases[] = {
		{ AXIS_REQUESTS_MODULE_ID, "/api/v1/movies", ORCHARD, "The Requests module is switched off" },
		{ AXIS_REQUESTS_MODULE_ID, "/api/v1/series", HARBOUR, "The Requests module is switched off" },
		{ AXIS_MOVIES_MODULE_ID, "/api/v1/movies", ORCHARD, "The Movies module is switched off" },
		{ AXIS_TV_MODULE_ID, "/api/v1/series", HARBOUR, "The TV module is switched off" }
	};
	AxisModuleRegistry *registry = axis_module_registry_new();
	g_autoptr(GError) error = NULL;
	guint i;

	axis_test_requests_set_defaults(fx->r);
	stand_ins[0].id = AXIS_META_MODULE_ID;
	stand_ins[1].id = AXIS_INDEXER_MODULE_ID;
	stand_ins[2].id = AXIS_DOWNLOAD_MODULE_ID;
	stand_ins[3].id = AXIS_QUALITY_MODULE_ID;
	for (i = 0; i < G_N_ELEMENTS(needed); i++) {
		stand_ins[i].name = needed[i];
		g_assert_true(axis_module_registry_register(registry, &stand_ins[i], NULL, &error));
	}
	g_assert_true(axis_module_registry_register(registry, axis_movies_get_module(), fx->r->movies, &error));
	g_assert_true(axis_module_registry_register(registry, axis_tv_get_module(), fx->r->tv, &error));
	g_assert_true(axis_module_registry_register(registry, axis_requests_get_module(), fx->r->requests, &error));
	g_assert_no_error(error);
	axis_requests_set_registry(fx->r->requests, registry);
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_auto(AxisTestReply) reply = { 0 };

		g_assert_true(axis_module_registry_set_enabled(registry, cases[i].id, FALSE, &error));
		g_assert_no_error(error);
		reply = post(fx, cases[i].path, fx->token, cases[i].body);
		assert_error(&reply, 409, "module-off");
		g_assert_nonnull(strstr(reply.body, cases[i].says));
		g_assert_true(axis_module_registry_set_enabled(registry, cases[i].id, TRUE, &error));
		g_assert_no_error(error);
	}
	g_assert_cmpint(N("SELECT (SELECT count(*) FROM movie) + (SELECT count(*) FROM series)"), ==, 0);
	axis_requests_set_registry(fx->r->requests, NULL);
	axis_module_registry_free(registry);
}

/* ── The scope ─────────────────────────────────────────────────── */

/* Scenario: A token that may act, or replace originals, may not add. */
static void
test_other_tokens(Fixture *fx, gconstpointer data)
{
	const gchar *tokens[] = { fx->reader, fx->actor, fx->replacer };
	guint i;

	axis_test_requests_set_defaults(fx->r);
	for (i = 0; i < G_N_ELEMENTS(tokens); i++) {
		g_auto(AxisTestReply) film = { 0 };
		g_auto(AxisTestReply) series = { 0 };

		film = post(fx, "/api/v1/movies", tokens[i], ORCHARD);
		assert_error(&film, 403, "scope");
		g_assert_nonnull(strstr(film.body, "Read and add titles"));
		series = post(fx, "/api/v1/series", tokens[i], HARBOUR);
		assert_error(&series, 403, "scope");
	}
	g_assert_cmpint(N("SELECT (SELECT count(*) FROM movie) + (SELECT count(*) FROM series)"), ==, 0);
}

/* Scenario: A token that may add titles reads, and does nothing else. */
static void
test_add_token(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) self = { 0 };
	guint n = 0;
	guint i;
	const AxisApiOperation *ops = axis_api_operations(&n);

	self = ask(fx, "GET", "/api/v1/token", fx->token, NULL);
	g_assert_cmpuint(self.status, ==, 200);
	g_assert_nonnull(strstr(self.body, "\"scope\":\"add\""));
	for (i = 0; i < n; i++) {
		gboolean adds = g_str_equal(ops[i].id, "add_movie") || g_str_equal(ops[i].id, "add_series") ||
			g_str_equal(ops[i].id, "add_book") || g_str_equal(ops[i].id, "add_album");

		g_assert_cmpint(axis_api_scope_allows(AXIS_API_SCOPE_ADD, ops[i].scope), ==,
			ops[i].method == AXIS_API_GET || adds);
		g_assert_cmpint(ops[i].scope == AXIS_API_SCOPE_ADD, ==, adds);
		if (ops[i].method == AXIS_API_POST && !adds) {
			g_auto(AxisTestReply) reply = { 0 };
			g_auto(GStrv) parts = g_strsplit(ops[i].path, "{", 2);
			g_autofree gchar *path = NULL;

			/* One number in the path at most, and what follows it. */
			path = parts[1] == NULL ? g_strdup(ops[i].path) : g_strconcat(parts[0], "1", strchr(parts[1], '}') + 1, NULL);
			if (strchr(path, '{') != NULL)
				continue;
			reply = post(fx, path, fx->token, "{}");
			assert_error(&reply, 403, "scope");
		}
	}
}

/* ── The ceilings for 24 hours ─────────────────────────────────── */

/* Earlier calls of the token: @n of them, each of which added @titles and
 * searched @searches times, one every minute, the newest @hours ago. */
static void
used(
	Fixture *fx,
	guint    n,
	guint    titles,
	guint    searches,
	guint    hours
){
	g_autofree gchar *rows = Q("WITH i AS (INSERT INTO api_token_use (token_id, operation, target, started_at, ended_at,"
		" outcome, titles_added, searches) SELECT (SELECT id FROM api_token WHERE name = 'seerr-bridge'), 'add_movie',"
		" 'movie tmdb:' || 9000 + n, now() - interval '%u hours' - n * interval '1 minute', now(), 'ok', %u, %u"
		" FROM generate_series(0, %d) n RETURNING 1) SELECT count(*)::text FROM i", hours, titles, searches, (gint)n - 1);

	g_assert_cmpint(g_ascii_strtoll(rows, NULL, 10), ==, n);
}

static void
set(
	Fixture     *fx,
	const gchar *key,
	const gchar *value
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->r->settings, key, value, &error));
	g_assert_no_error(error);
}

/* Scenario: With the default of 100 titles reached, another is refused with
 * the time until the oldest is a day old; a title Axis has is not. */
static void
test_ceiling_titles(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) last = { 0 };
	g_auto(AxisTestReply) over = { 0 };
	g_auto(AxisTestReply) again = { 0 };
	g_auto(AxisTestReply) later = { 0 };
	g_autofree gchar *aged = NULL;

	axis_test_requests_set_defaults(fx->r);
	/* Older than a day: not counted. */
	used(fx, 50, 1, 1, 25);
	used(fx, 99, 1, 1, 2);
	last = add_movie(fx, ORCHARD);
	g_assert_cmpuint(last.status, ==, 200);
	over = add_movie(fx, LEDGER);
	assert_error(&over, 429, "daily-limit");
	g_assert_nonnull(strstr(over.body, "Titles one API token may add in 24 hours"));
	/* The oldest was 2 hours and 98 minutes ago. */
	g_assert_cmpint(wait_of(&over), <=, 22 * 3600 - 98 * 60);
	g_assert_cmpint(wait_of(&over), >, 22 * 3600 - 98 * 60 - 120);
	g_assert_cmpint(N("SELECT count(*) FROM movie"), ==, 1);
	again = add_movie(fx, ORCHARD);
	g_assert_cmpuint(again.status, ==, 200);
	aged = Q("WITH u AS (UPDATE api_token_use SET started_at = started_at - interval '20 hours 30 minutes' WHERE id IN"
		" (SELECT id FROM api_token_use WHERE started_at > now() - interval '24 hours' ORDER BY started_at LIMIT 1)"
		" RETURNING 1) SELECT count(*)::text FROM u");
	g_assert_cmpstr(aged, ==, "1");
	later = add_movie(fx, LEDGER);
	g_assert_cmpuint(later.status, ==, 200);
}

/* Scenario: The ceiling of searches counts one for each season, and the call
 * that would pass it adds nothing; the row says what was done. */
static void
test_ceiling_searches(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) over = { 0 };
	g_auto(AxisTestReply) left_out = { 0 };
	g_auto(AxisTestReply) fits = { 0 };
	g_auto(AxisTestReply) more = { 0 };
	g_auto(AxisTestReply) never = { 0 };
	g_autofree gchar *counts = NULL;

	axis_test_requests_set_defaults(fx->r);
	set(fx, AXIS_API_SETTING_SEARCHES_A_DAY, "4");
	used(fx, 2, 0, 1, 1);
	over = add_series(fx, HARBOUR_SEASONS("1, 2, 3"));
	assert_error(&over, 429, "daily-limit");
	g_assert_nonnull(strstr(over.body, "Searches one API token may start in 24 hours"));
	/* Every season but the specials is three too. */
	left_out = add_series(fx, HARBOUR);
	assert_error(&left_out, 429, "daily-limit");
	g_assert_cmpint(N("SELECT count(*) FROM series"), ==, 0);
	fits = add_series(fx, HARBOUR_SEASONS("1, 2"));
	g_assert_cmpuint(fits.status, ==, 200);
	counts = Q("SELECT titles_added || ' ' || searches FROM api_token_use ORDER BY id DESC LIMIT 1");
	g_assert_cmpstr(counts, ==, "1 2");
	/* Of a series Axis has, only the season that is new counts. */
	more = add_series(fx, HARBOUR_SEASONS("1, 2, 3"));
	assert_error(&more, 429, "daily-limit");
	g_assert_cmpint(N("SELECT count(*) FROM series_season WHERE monitored"), ==, 2);
	/* More than the ceiling itself: waiting does not help, and it says so. */
	set(fx, AXIS_API_SETTING_SEARCHES_A_DAY, "2");
	never = add_series(fx, "{\"tmdb_id\": " AXIS_TEST_REQUESTS_WINTERS ", \"seasons\": [1, 2, 3]}");
	assert_error(&never, 429, "daily-limit");
	g_assert_nonnull(strstr(never.body, "Name fewer seasons"));
	g_assert_cmpint(wait_of(&never), ==, 0);
}

/* Scenario: 0 lets nothing be added; the default of another token's count
 * is its own. */
static void
test_ceiling_zero(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) none = { 0 };
	g_auto(AxisTestReply) other = { 0 };
	g_autofree gchar *second = make_token(fx, "second", AXIS_API_SCOPE_ADD);

	axis_test_requests_set_defaults(fx->r);
	set(fx, AXIS_API_SETTING_ADDS_A_DAY, "0");
	none = add_movie(fx, ORCHARD);
	assert_error(&none, 429, "daily-limit");
	g_assert_nonnull(strstr(none.body, "is 0"));
	g_assert_cmpint(wait_of(&none), ==, 0);
	set(fx, AXIS_API_SETTING_ADDS_A_DAY, "1");
	used(fx, 1, 1, 1, 1);
	other = post(fx, "/api/v1/movies", second, ORCHARD);
	g_assert_cmpuint(other.status, ==, 200);
}

/* ── The numbering a series follows ────────────────────────────── */

/* TheTVDB lists @n_seasons of the made-up series 361 from now on, one
 * episode each. */
static void
order_of(
	Fixture *fx,
	gint     n_seasons
){
	g_autoptr(GString) order = g_string_new("{\"status\":\"success\",\"data\":{\"id\":81081,\"episodes\":[");
	gint i;

	for (i = 1; i <= n_seasons; i++)
		g_string_append_printf(order, "%s{\"id\":81081%03d,\"seriesId\":81081,\"name\":\"Part %d\",\"aired\":"
			"\"2022-02-%02d\",\"runtime\":24,\"seasonNumber\":%d,\"number\":1,\"absoluteNumber\":%d}", i > 1 ? "," : "", i,
			i, i, i, i);
	g_string_append(order, "]},\"links\":{\"prev\":null,\"next\":null}}");
	axis_test_tvdb_set_answer(fx->r->tvdb, "/v4/series/81081/episodes/official/eng", "page=0", order->str);
}

/* The series 361 with @n_record seasons at the record's provider and
 * @n_seasons in TheTVDB's order, which new series follow. */
static void
series_of_tvdb(
	Fixture *fx,
	gint     n_record,
	gint     n_seasons
){
	g_autoptr(GString) record = g_string_new("{\"id\":\"361\",\"kind\":\"series\",\"title\":\"Bellwether Quay\","
		"\"year\":2022,\"status\":\"ended\",\"runtime\":24,\"overview\":\"A made-up series.\",\"ids\":{\"tvdb\":"
		"\"81081\"},\"seasons\":[");
	g_autoptr(GBytes) body = NULL;
	gint i;

	for (i = 1; i <= n_record; i++) {
		g_autofree gchar *path = g_strdup_printf("/title/series/361/season/%d", i);
		g_autofree gchar *json = g_strdup_printf("{\"number\":%d,\"name\":\"Season %d\",\"episodes\":[{\"number\":1,"
			"\"id\":\"3610%d\",\"name\":\"Part %d\",\"air_date\":\"2022-02-%02d\",\"runtime\":24}]}", i, i, i, i, i);
		g_autoptr(GBytes) season = g_bytes_new(json, strlen(json));

		axis_test_plex_route_full(fx->r->fa->api, path, 200, "application/json", season, NULL);
		g_string_append_printf(record, "%s{\"number\":%d,\"name\":\"Season %d\",\"air_date\":\"2022-02-%02d\","
			"\"episodes\":1}", i > 1 ? "," : "", i, i, i);
	}
	g_string_append(record, "]}");
	body = g_bytes_new(record->str, record->len);
	axis_test_plex_route_full(fx->r->fa->api, "/title/series/361", 200, "application/json", body, NULL);
	order_of(fx, n_seasons);
	set(fx, AXIS_META_TVDB_SETTING_KEY, AXIS_TEST_TVDB_KEY);
	set(fx, AXIS_TV_SETTING_NEW_SOURCE, "tvdb");
}

/* The numbers of the answer's "seasons", "1,2". */
static gchar *
taken_of(AxisTestReply *reply)
{
	g_autoptr(JsonParser) parser = NULL;
	JsonArray *seasons = json_object_get_array_member(title_of(reply, &parser), "seasons");
	GString *text = g_string_new(NULL);
	guint i;

	for (i = 0; i < json_array_get_length(seasons); i++)
		g_string_append_printf(text, "%s%d", i > 0 ? "," : "", (gint)json_array_get_int_element(seasons, i));
	return g_string_free(text, FALSE);
}

/* Scenario: With the seasons left out, the ceiling of searches is asked about
 * those of the numbering the new series follows, where it has more of them
 * than the details provider's record. */
static void
test_ceiling_own_numbering(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) over = { 0 };
	g_auto(AxisTestReply) fits = { 0 };
	g_autofree gchar *counts = NULL;

	axis_test_requests_set_defaults(fx->r);
	series_of_tvdb(fx, 1, 6);
	set(fx, AXIS_API_SETTING_SEARCHES_A_DAY, "5");
	over = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": 361}");
	g_assert_cmpint(N("SELECT count(*) FROM job WHERE kind = 'tv.search'"), ==, 0);
	assert_error(&over, 429, "daily-limit");
	g_assert_cmpint(N("SELECT count(*) FROM series"), ==, 0);
	g_assert_cmpint(N("SELECT sum(titles_added + searches) FROM api_token_use"), ==, 0);
	set(fx, AXIS_API_SETTING_SEARCHES_A_DAY, "6");
	fits = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": 361}");
	g_assert_cmpuint(fits.status, ==, 200);
	g_assert_cmpint(N("SELECT count(*) FROM job WHERE kind = 'tv.search'"), ==, 6);
	g_assert_cmpint(N("SELECT count(*) FROM series WHERE episode_source = 'tvdb'"), ==, 1);
	counts = Q("SELECT titles_added || ' ' || searches FROM api_token_use ORDER BY id DESC LIMIT 1");
	g_assert_cmpstr(counts, ==, "1 6");
}

/* Scenario: The same where it has fewer: the record's do not count. */
static void
test_ceiling_own_numbering_fewer(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) reply = { 0 };

	axis_test_requests_set_defaults(fx->r);
	series_of_tvdb(fx, 3, 1);
	set(fx, AXIS_API_SETTING_SEARCHES_A_DAY, "1");
	reply = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": 361}");
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpint(N("SELECT count(*) FROM job WHERE kind = 'tv.search'"), ==, 1);
}

/* Scenario: TheTVDB, whose numbering a new series follows, does not answer
 * for the moment: the answer says to call again, and that call works. */
static void
test_numbering_down(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) down = { 0 };
	g_auto(AxisTestReply) up = { 0 };

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	axis_test_requests_set_defaults(fx->r);
	series_of_tvdb(fx, 1, 1);
	axis_test_tvdb_expire(fx->r->tvdb, 1000);
	down = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": 361, \"seasons\": [1]}");
	g_assert_cmpint(N("SELECT count(*) FROM series"), ==, 0);
	assert_error(&down, 503, "busy");
	g_assert_cmpint(wait_of(&down), >, 0);
	g_assert_cmpint(N("SELECT sum(titles_added + searches) FROM api_token_use"), ==, 0);
	axis_test_tvdb_expire(fx->r->tvdb, 0);
	up = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": 361, \"seasons\": [1]}");
	g_assert_cmpuint(up.status, ==, 200);
}

/* Scenario: TheTVDB refuses its key, or lists no episode of the series:
 * asking again does not help, and the answer does not say so. */
static void
test_numbering_refused(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) empty = { 0 };
	g_auto(AxisTestReply) refused = { 0 };

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	axis_test_requests_set_defaults(fx->r);
	series_of_tvdb(fx, 1, 0);
	empty = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": 361, \"seasons\": [1]}");
	assert_error(&empty, 409, "refused");
	g_assert_cmpint(wait_of(&empty), ==, 0);
	/* (The key set again, so that Axis logs in again.) */
	axis_test_tvdb_refuse(fx->r->tvdb, TRUE);
	set(fx, AXIS_META_TVDB_SETTING_KEY, "another-made-up-key");
	refused = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": 361, \"seasons\": [1]}");
	assert_error(&refused, 409, "refused");
	g_assert_cmpint(wait_of(&refused), ==, 0);
	g_assert_cmpint(N("SELECT count(*) FROM series"), ==, 0);
}

/* Scenario: A series that follows TheTVDB gains a season there: while
 * TheTVDB does not answer the call is to be made again, and then the season
 * is taken. */
static void
test_new_season_tvdb(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) one = { 0 };
	g_auto(AxisTestReply) down = { 0 };
	g_auto(AxisTestReply) up = { 0 };
	g_auto(AxisTestReply) never = { 0 };
	g_autofree gchar *taken = NULL;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	axis_test_requests_set_defaults(fx->r);
	series_of_tvdb(fx, 1, 1);
	one = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": 361, \"seasons\": [1]}");
	g_assert_cmpuint(one.status, ==, 200);
	order_of(fx, 2);
	axis_test_tvdb_expire(fx->r->tvdb, 1000);
	down = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": 361, \"seasons\": [2]}");
	assert_error(&down, 503, "busy");
	g_assert_cmpint(wait_of(&down), >, 0);
	axis_test_tvdb_expire(fx->r->tvdb, 0);
	up = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": 361, \"seasons\": [2]}");
	g_assert_cmpuint(up.status, ==, 200);
	taken = taken_of(&up);
	g_assert_cmpstr(taken, ==, "2");
	never = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": 361, \"seasons\": [3]}");
	assert_error(&never, 400, "invalid");
}

/* Scenario: A season that the details provider's record has and the numbering
 * of a series Axis has lacks refuses the whole call: the other season is not
 * switched on. */
static void
test_series_whole_or_not(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) one = { 0 };
	g_auto(AxisTestReply) reply = { 0 };
	g_autofree gchar *monitored = NULL;

	axis_test_requests_set_defaults(fx->r);
	series_of_tvdb(fx, 3, 2);
	one = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": 361, \"seasons\": [1]}");
	g_assert_cmpuint(one.status, ==, 200);
	searches_done(fx);
	reply = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": 361, \"seasons\": [2, 3]}");
	assert_error(&reply, 400, "invalid");
	g_assert_cmpint(N("SELECT count(*) FROM job WHERE kind = 'tv.search' AND state = 'queued'"), ==, 0);
	g_assert_cmpint(N("SELECT count(*) FROM series_season WHERE asked_at IS NOT NULL"), ==, 1);
	g_assert_cmpint(N("SELECT sum(titles_added + searches) FROM api_token_use"), ==, 2);
	monitored = seasons_on(fx);
	g_assert_cmpstr(monitored, ==, "1:true,2:false");
}

/* Scenario: After a change of numbering, a season that only the one before
 * had is not the series' own. */
static void
test_season_of_old_numbering(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) one = { 0 };
	g_auto(AxisTestReply) old = { 0 };
	g_auto(AxisTestReply) own = { 0 };
	g_autoptr(AxisTvRenumberPlan) plan = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *taken = NULL;
	gboolean changed = FALSE;
	gint64 series;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	axis_test_requests_set_defaults(fx->r);
	series_of_tvdb(fx, 2, 3);
	one = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": 361, \"seasons\": [1]}");
	g_assert_cmpuint(one.status, ==, 200);
	searches_done(fx);
	series = N("SELECT id FROM series WHERE episode_source = 'tvdb'");
	g_assert_true(axis_tv_plan_numbering(fx->r->tv, series, "fixture", TRUE, &plan, &error));
	g_assert_no_error(error);
	g_assert_null(plan->problem);
	g_assert_true(axis_tv_change_numbering(fx->r->tv, series, "fixture", plan->digest, FALSE, "root", NULL, &changed,
		&error));
	g_assert_no_error(error);
	g_assert_cmpint(N("SELECT count(*) FROM series WHERE episode_source = 'fixture'"), ==, 1);
	g_assert_cmpint(N("SELECT count(*) FROM series_season WHERE number = 3"), ==, 1);
	old = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": 361, \"seasons\": [3]}");
	assert_error(&old, 400, "invalid");
	g_assert_cmpint(N("SELECT count(*) FROM series_season WHERE number = 3 AND monitored"), ==, 0);
	g_assert_cmpint(N("SELECT count(*) FROM job WHERE kind = 'tv.search' AND state = 'queued'"), ==, 0);
	own = post(fx, "/api/v1/series", fx->token, "{\"tmdb_id\": 361, \"seasons\": [2]}");
	g_assert_cmpuint(own.status, ==, 200);
	taken = taken_of(&own);
	g_assert_cmpstr(taken, ==, "2");
}

/* The record of the series Axis has is old enough to be asked for again. */
static void
age_record(Fixture *fx)
{
	g_autofree gchar *aged = Q("WITH u AS (UPDATE meta_title SET detail_fetched_at = now() - interval '400 days',"
		" fetched_at = now() - interval '400 days' WHERE provider_id = '" AXIS_TEST_REQUESTS_HARBOUR "' RETURNING 1)"
		" SELECT count(*)::text FROM u");

	g_assert_cmpstr(aged, ==, "1");
}

/* Scenario: A series Axis has gains a season at the details provider, and the
 * call comes before Axis's own refresh: the season that the record read by
 * the call lists is taken at once. */
static void
test_new_season(Fixture *fx, gconstpointer data)
{
	static const gchar json[] = "{\"id\":\"351\",\"kind\":\"series\",\"title\":\"Harbour of Glass\",\"year\":2020,"
		"\"status\":\"returning\",\"overview\":\"A made-up series.\",\"seasons\":["
		"{\"number\":1,\"name\":\"Season 1\",\"air_date\":\"2021-02-01\",\"episodes\":2},"
		"{\"number\":4,\"name\":\"Season 4\",\"air_date\":\"2024-02-01\",\"episodes\":1}]}";
	static const gchar season_json[] = "{\"number\":4,\"name\":\"Season 4\",\"episodes\":[{\"number\":1,\"id\":"
		"\"35141\",\"name\":\"Part 1\",\"air_date\":\"2024-02-01\"}]}";
	g_auto(AxisTestReply) one = { 0 };
	g_auto(AxisTestReply) four = { 0 };
	g_auto(AxisTestReply) nine = { 0 };
	g_autoptr(GBytes) body = g_bytes_new_static(json, strlen(json));
	g_autoptr(GBytes) season = g_bytes_new_static(season_json, strlen(season_json));
	g_autofree gchar *taken = NULL;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	axis_test_requests_set_defaults(fx->r);
	one = add_series(fx, HARBOUR_SEASONS("1"));
	g_assert_cmpuint(one.status, ==, 200);
	axis_test_plex_route_full(fx->r->fa->api, "/title/series/351", 200, "application/json", body, NULL);
	axis_test_plex_route_full(fx->r->fa->api, "/title/series/351/season/4", 200, "application/json", season, NULL);
	age_record(fx);
	four = add_series(fx, HARBOUR_SEASONS("4"));
	g_assert_cmpuint(four.status, ==, 200);
	taken = taken_of(&four);
	g_assert_cmpstr(taken, ==, "4");
	g_assert_cmpint(N("SELECT count(*) FROM series_episode WHERE season_number = 4 AND monitored"), ==, 1);
	nine = add_series(fx, HARBOUR_SEASONS("9"));
	assert_error(&nine, 400, "invalid");
}

/* Scenario: The details provider does not answer while Axis's record of the
 * series is old: a season the old record lacks may be a new one, so the
 * answer says to call again. */
static void
test_new_season_down(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) one = { 0 };
	g_auto(AxisTestReply) four = { 0 };
	g_auto(AxisTestReply) two = { 0 };

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	axis_test_requests_set_defaults(fx->r);
	one = add_series(fx, HARBOUR_SEASONS("1"));
	g_assert_cmpuint(one.status, ==, 200);
	axis_test_plex_route_full(fx->r->fa->api, "/title/series/351", 500, "text/plain", NULL, NULL);
	age_record(fx);
	four = add_series(fx, HARBOUR_SEASONS("4"));
	assert_error(&four, 503, "busy");
	g_assert_cmpint(wait_of(&four), >, 0);
	/* One that the old record has needs no answer. */
	two = add_series(fx, HARBOUR_SEASONS("2"));
	g_assert_cmpuint(two.status, ==, 200);
}

/* ── The lock of the token's row ───────────────────────────────── */

typedef struct
{
	Fixture     *fx;
	gint64       token;
	gint64       use;
	AxisApiRoom  room;
	gboolean     ok;
} Taker;

static gpointer
take_in_thread(gpointer data)
{
	Taker *t = data;
	g_autoptr(GError) error = NULL;

	t->ok = axis_api_limits_take(t->fx->r->t->pool, t->fx->r->settings, t->token, t->use, 1, 1, TRUE, &t->room, &error);
	return NULL;
}

static gint64
new_use(Fixture *fx)
{
	return N("INSERT INTO api_token_use (token_id, operation) SELECT id, 'add_movie' FROM api_token WHERE name ="
		" 'seerr-bridge' RETURNING id");
}

/* Scenario: One call has the token's row and has not counted itself yet: the
 * other waits for it, and then counts it. */
static void
test_ceiling_lock(Fixture *fx, gconstpointer data)
{
	Taker t = { 0 };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *token = NULL;
	g_autofree gchar *use = NULL;
	const gchar *params[1];
	AxisDbConn *conn;
	GThread *thread;

	set(fx, AXIS_API_SETTING_ADDS_A_DAY, "1");
	t.fx = fx;
	t.token = N("SELECT id FROM api_token WHERE name = 'seerr-bridge'");
	token = g_strdup_printf("%" G_GINT64_FORMAT, t.token);
	use = g_strdup_printf("%" G_GINT64_FORMAT, new_use(fx));
	t.use = new_use(fx);
	conn = axis_db_pool_acquire(fx->r->t->pool, &error);
	g_assert_no_error(error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	params[0] = token;
	g_assert_true(axis_db_conn_exec(conn, "SELECT 1 FROM api_token WHERE id = $1::bigint FOR NO KEY UPDATE", 1, params,
		NULL, &error));
	thread = g_thread_new("taker", take_in_thread, &t);
	g_usleep(500000);
	params[0] = use;
	g_assert_true(axis_db_conn_exec(conn, "UPDATE api_token_use SET titles_added = 1, searches = 1 WHERE id = $1::bigint",
		1, params, NULL, &error));
	g_assert_true(axis_db_conn_commit(conn, &error));
	axis_db_pool_release(fx->r->t->pool, conn);
	g_thread_join(thread);
	g_assert_true(t.ok);
	g_assert_cmpint(t.room.limit, ==, AXIS_API_LIMIT_ADDS);
}

/* Scenario: Eight calls at once with room for one, forty times over: never
 * more than one. */
static void
test_ceiling_at_once(Fixture *fx, gconstpointer data)
{
	guint round;
	guint passed = 0;

	set(fx, AXIS_API_SETTING_ADDS_A_DAY, "1");
	for (round = 0; round < 40; round++) {
		Taker t[8];
		GThread *threads[8];
		g_autofree gchar *cleared = Q("WITH u AS (UPDATE api_token_use SET titles_added = 0, searches = 0 RETURNING 1)"
			" SELECT count(*)::text FROM u");
		guint i;

		memset(t, 0, sizeof(t));
		for (i = 0; i < 8; i++) {
			t[i].fx = fx;
			t[i].token = N("SELECT id FROM api_token WHERE name = 'seerr-bridge'");
			t[i].use = new_use(fx);
		}
		for (i = 0; i < 8; i++)
			threads[i] = g_thread_new("taker", take_in_thread, &t[i]);
		for (i = 0; i < 8; i++)
			g_thread_join(threads[i]);
		if (N("SELECT sum(titles_added) FROM api_token_use") > 1)
			passed++;
	}
	g_test_message("rounds in which the ceiling was passed: %u of 40", passed);
	g_assert_cmpuint(passed, ==, 0);
}

/* Scenario: What the settings refuse. */
static void
test_ceiling_setting_bounds(Fixture *fx, gconstpointer data)
{
	static const gchar *const bad[] = { "-1", "10001", "99999999999999999999", "1.5", "", NULL };
	guint i;

	for (i = 0; bad[i] != NULL; i++) {
		g_autoptr(GError) error = NULL;

		g_assert_false(axis_settings_set(fx->r->settings, AXIS_API_SETTING_ADDS_A_DAY, bad[i], &error));
		g_assert_nonnull(error);
	}
	g_assert_cmpint(axis_settings_get_integer(fx->r->settings, AXIS_API_SETTING_ADDS_A_DAY), ==, 100);
}

/* Scenario: The time given by wait is enough: a call made then has room. */
static void
test_ceiling_wait_is_enough(Fixture *fx, gconstpointer data)
{
	g_auto(AxisTestReply) over = { 0 };
	g_auto(AxisTestReply) then = { 0 };
	g_autofree gchar *rows = NULL;
	gint64 wait;

	axis_test_requests_set_defaults(fx->r);
	set(fx, AXIS_API_SETTING_ADDS_A_DAY, "1");
	rows = Q("WITH i AS (INSERT INTO api_token_use (token_id, operation, started_at, ended_at, outcome, titles_added,"
		" searches) SELECT id, 'add_movie', now() - interval '24 hours' + interval '3 seconds', now(), 'ok', 1, 1 FROM"
		" api_token WHERE name = 'seerr-bridge' RETURNING 1) SELECT count(*)::text FROM i");
	over = add_movie(fx, ORCHARD);
	assert_error(&over, 429, "daily-limit");
	wait = wait_of(&over);
	g_assert_cmpint(wait, <=, 3);
	g_usleep((gulong)wait * G_USEC_PER_SEC);
	then = add_movie(fx, ORCHARD);
	g_assert_cmpuint(then.status, ==, 200);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	AXIS_TEST_ADD_DB_CASE("/api-titles/movie/added-once", Fixture, NULL, test_add_movie);
	AXIS_TEST_ADD_DB_CASE("/api-titles/movie/needs-placement", Fixture, NULL, test_needs_placement);
	AXIS_TEST_ADD_DB_CASE("/api-titles/movie/not-found", Fixture, NULL, test_not_found);
	AXIS_TEST_ADD_DB_CASE("/api-titles/series/seasons", Fixture, NULL, test_add_series_seasons);
	AXIS_TEST_ADD_DB_CASE("/api-titles/series/whole", Fixture, NULL, test_add_series_whole);
	AXIS_TEST_ADD_DB_CASE("/api-titles/series/unknown-season", Fixture, NULL, test_unknown_season);
	AXIS_TEST_ADD_DB_CASE("/api-titles/scope/read-token", Fixture, NULL, test_read_token);
	AXIS_TEST_ADD_DB_CASE("/api-titles/input/strict", Fixture, NULL, test_strict_input);
	AXIS_TEST_ADD_DB_CASE("/api-titles/series/repeat", Fixture, NULL, test_series_repeat);
	AXIS_TEST_ADD_DB_CASE("/api-titles/series/repeat-keeps-off", Fixture, NULL, test_series_repeat_off);
	AXIS_TEST_ADD_DB_CASE("/api-titles/series/season-on-already", Fixture, NULL, test_series_season_on);
	AXIS_TEST_ADD_DB_CASE("/api-titles/series/left-out-existing", Fixture, NULL, test_series_left_out);
	AXIS_TEST_ADD_DB_CASE("/api-titles/series/all-or-nothing", Fixture, "tvdb", test_series_whole_or_not);
	AXIS_TEST_ADD_DB_CASE("/api-titles/series/empty-seasons", Fixture, NULL, test_series_empty_seasons);
	AXIS_TEST_ADD_DB_CASE("/api-titles/provider/down", Fixture, NULL, test_provider_down);
	AXIS_TEST_ADD_DB_CASE("/api-titles/movie/existing", Fixture, NULL, test_movie_existing);
	AXIS_TEST_ADD_DB_CASE("/api-titles/input/hostile", Fixture, NULL, test_hostile_input);
	AXIS_TEST_ADD_DB_CASE("/api-titles/scope/revoked-token", Fixture, NULL, test_revoked_token);
	AXIS_TEST_ADD_DB_CASE("/api-titles/series/at-once", Fixture, NULL, test_series_at_once);
	AXIS_TEST_ADD_DB_CASE("/api-titles/provider/no-key", Fixture, NULL, test_provider_no_key);
	AXIS_TEST_ADD_DB_CASE("/api-titles/movie/closed", Fixture, NULL, test_movie_closed);
	AXIS_TEST_ADD_DB_CASE("/api-titles/series/closed", Fixture, NULL, test_series_closed);
	AXIS_TEST_ADD_DB_CASE("/api-titles/module/refused", Fixture, NULL, test_refused);
	AXIS_TEST_ADD_DB_CASE("/api-titles/module/off", Fixture, NULL, test_module_off);
	AXIS_TEST_ADD_DB_CASE("/api-titles/scope/other-tokens", Fixture, NULL, test_other_tokens);
	AXIS_TEST_ADD_DB_CASE("/api-titles/scope/add-token", Fixture, NULL, test_add_token);
	AXIS_TEST_ADD_DB_CASE("/api-titles/ceiling/titles", Fixture, NULL, test_ceiling_titles);
	AXIS_TEST_ADD_DB_CASE("/api-titles/ceiling/searches", Fixture, NULL, test_ceiling_searches);
	AXIS_TEST_ADD_DB_CASE("/api-titles/ceiling/zero", Fixture, NULL, test_ceiling_zero);
	AXIS_TEST_ADD_DB_CASE("/api-titles/ceiling/at-once", Fixture, NULL, test_ceiling_at_once);
	AXIS_TEST_ADD_DB_CASE("/api-titles/ceiling/lock", Fixture, NULL, test_ceiling_lock);
	AXIS_TEST_ADD_DB_CASE("/api-titles/ceiling/setting-bounds", Fixture, NULL, test_ceiling_setting_bounds);
	AXIS_TEST_ADD_DB_CASE("/api-titles/ceiling/wait-is-enough", Fixture, NULL, test_ceiling_wait_is_enough);
	AXIS_TEST_ADD_DB_CASE("/api-titles/ceiling/own-numbering", Fixture, "tvdb", test_ceiling_own_numbering);
	AXIS_TEST_ADD_DB_CASE("/api-titles/ceiling/fewer-in-own-numbering", Fixture, "tvdb", test_ceiling_own_numbering_fewer);
	AXIS_TEST_ADD_DB_CASE("/api-titles/numbering/down", Fixture, "tvdb", test_numbering_down);
	AXIS_TEST_ADD_DB_CASE("/api-titles/numbering/refused", Fixture, "tvdb", test_numbering_refused);
	AXIS_TEST_ADD_DB_CASE("/api-titles/numbering/new-season", Fixture, "tvdb", test_new_season_tvdb);
	AXIS_TEST_ADD_DB_CASE("/api-titles/numbering/changed", Fixture, "tvdb", test_season_of_old_numbering);
	AXIS_TEST_ADD_DB_CASE("/api-titles/series/new-season", Fixture, NULL, test_new_season);
	AXIS_TEST_ADD_DB_CASE("/api-titles/provider/down-new-season", Fixture, NULL, test_new_season_down);
	return g_test_run();
}
