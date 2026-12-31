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
#include "api/axis-api-tokens.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-requests.h"
#include "axis-test-web.h"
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
	gchar            *token;	/* root's, read and act */
	gchar            *reader;	/* root's, read */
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
	fx->r = axis_test_requests_new();
	if (fx->r == NULL)
		return;
	axis_test_requests_declare(fx->r);
	axis_test_requests_ready(fx->r);
	fx->auth = axis_web_auth_new(NULL, "", AXIS_SECURE_COOKIES_AUTO, &error);
	g_assert_no_error(error);
	fx->tokens = axis_api_tokens_new();
	fx->token = make_token(fx, "seerr-bridge", AXIS_API_SCOPE_ACT);
	fx->reader = make_token(fx, "reader", AXIS_API_SCOPE_READ);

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
	axis_api_tokens_free(fx->tokens);
	axis_web_auth_free(fx->auth);
	axis_test_requests_free(fx->r);
	axis_test_log_reset();
}

AXIS_TEST_DB_CASES(Fixture, fx->r != NULL)

static AxisTestReply
post(
	Fixture     *fx,
	const gchar *path,
	const gchar *token,
	const gchar *body
){
	g_autofree gchar *url = g_strdup_printf("http://127.0.0.1:%u%s", (guint)fx->port, path);
	g_autofree gchar *bearer = g_strconcat("Bearer ", token, NULL);
	g_autoptr(GError) error = NULL;
	g_autoptr(GBytes) data = g_bytes_new(body, strlen(body));
	SoupMessage *message = soup_message_new("POST", url);
	AxisTestReply reply = { 0 };
	GBytes *bytes;

	soup_message_headers_append(soup_message_get_request_headers(message), "Authorization", bearer);
	soup_message_set_request_body_from_bytes(message, "application/json", data);
	bytes = axis_test_web_send(fx->session, message, &error);
	g_assert_no_error(error);
	reply.status = soup_message_get_status(message);
	reply.message = message;
	reply.body = g_strndup(g_bytes_get_data(bytes, NULL), g_bytes_get_size(bytes));
	reply.length = g_bytes_get_size(bytes);
	g_bytes_unref(bytes);
	return reply;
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
	return g_test_run();
}
