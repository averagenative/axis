/*
 * test-portal-api.c - the portal API: its listener, its gate, the requester
 * role, the session proof, the eleven operations and the daemon's limits
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-request-portal, slice P2; the `portal` and `web-auth` specifications.)
 * Two servers run on the test's own main loop, each on a port the system gave:
 * the daemon's main listener (the shell, the login, the Users page) and the
 * portal listener (the API and nothing else).  The database, the scratch
 * directory and the fixture provider are the test's own, and the accounts are
 * real ones, with passwords:
 *
 *   root           an administrator
 *   uma            an ordinary user
 *   robin, sam,
 *   tess, vic      requesters
 *   dana           a requester, disabled
 *
 * Every test here tries to cross a barrier and expects to be refused: the
 * scope of the token is held by the daemon, not by whoever calls it.
 */

#define _GNU_SOURCE

#include <glib.h>
#include <htmx-glib.h>
#include <json-glib/json-glib.h>
#include <libsoup/soup.h>
#include <string.h>

#include "api/axis-portal-api.h"
#include "api/axis-portal-proto.h"
#include "api/axis-portal-tokens.h"
#include "axis-test-books.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-hardcover.h"
#include "axis-test-jobs.h"
#include "axis-test-plex.h"
#include "axis-test-requests.h"
#include "axis-test-web.h"
#include "core/axis-module-state.h"
#include "discover/axis-discover.h"
#include "web/axis-password.h"
#include "web/axis-session-store.h"
#include "web/axis-web.h"
#include "web/axis-web-auth.h"
#include "web/axis-web-auth-portal.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-downloads.h"
#include "web/axis-web-hub.h"
#include "web/axis-web-indexers.h"
#include "web/axis-web-jobs.h"
#include "web/axis-web-meta.h"
#include "web/axis-web-private.h"
#include "web/axis-web-quality.h"
#include "web/axis-web-settings.h"

#define ADMIN_PASSWORD "a made-up password of the tests"
#define USER_PASSWORD  "another made-up password"
#define ROBIN_PASSWORD "lantern-orchard-pass"
#define SAM_PASSWORD   "saltmarsh-ledger-pass"
#define OTHER_PASSWORD "paper-kiln-quarry-pass"

/* Names no answer of the portal API may hold. */
#define FOLDER_MARK  "zq-folder-mark"
#define PROFILE_MARK "zq-profile-mark"

#define API AXIS_PORTAL_API_PREFIX

typedef struct
{
	AxisTestRequests   *r;
	AxisWebSettings    *web_settings;
	AxisWebMeta        *meta_ui;
	AxisWebIndexers    *indexers_ui;
	AxisWebDownloads   *downloads_ui;
	AxisWebQuality     *quality_ui;
	AxisModuleRegistry *registry;
	AxisWebHub         *hub;
	AxisWebJobs        *jobs;
	AxisDiscover       *discover;
	HtmxServer         *server;
	HtmxServer         *portal_server;
	AxisWebAuth        *auth;
	AxisWeb            *web;
	AxisPortalTokens   *tokens;
	AxisPortalApi      *api;
	SoupSession        *session;	/* from 127.0.0.1: the portal's address in these tests */
	SoupSession        *people;	/* from 127.0.0.2: a person's desk, and anyone who is not the portal */
	guint16             port;
	guint16             portal_port;
	gchar              *token;	/* a valid portal token */
	gint64              token_id;
	gchar              *outside;	/* a session token written to the database before the daemon read it */
	gint64              uma;
	gint64              dana;
	gint64              tess;
	gint64              vic;
	AxisTestHardcover   *hc;	/* a provider of books, signed in to (WITH_HARDCOVER) */
	AxisTestOpenLibrary *library;	/* a provider of books, with the Books module on (WITH_BOOKS, WITH_HARDCOVER) */
} Fixture;

/* The fixture with a session row of the engine's interface written from
 * outside for the requester robin, before the daemon loads its sessions. */
#define OUTSIDE_SESSION 1
/* The fixture whose daemon believes two reverse proxies about the client:
 * 127.0.0.1 and 127.0.0.2. */
#define BEHIND_PROXIES  2
/* The fixture with the Books module on and a stand-in for Open Library. */
#define WITH_BOOKS      3
/* And one for Hardcover before it, signed in to. */
#define WITH_HARDCOVER  4

/* The portal's address in these tests (server.portal_peers), and the address
 * the people of these tests log in to Axis from. */
#define PORTAL_ADDRESS "127.0.0.1"
#define PEOPLE_ADDRESS "127.0.0.2"

#define Q(...) axis_test_requests_q(fx->r, __VA_ARGS__)
#define N(...) axis_test_requests_n(fx->r, __VA_ARGS__)

static HtmxResponse *
handle_new_route(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	HtmxResponse *response = htmx_response_new();

	htmx_response_set_content(response, "zz-opened");
	return response;
}

static void
set_password(
	Fixture     *fx,
	const gchar *username,
	const gchar *password
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *hash = axis_password_hash(password, &error);

	g_assert_no_error(error);
	g_assert_null(strchr(hash, '\''));
	N("UPDATE app_user SET password_hash = '%s' WHERE username = '%s' RETURNING id", hash, username);
}

static gint64
add_account(
	Fixture     *fx,
	const gchar *username,
	const gchar *role,
	const gchar *password,
	gboolean     disabled
){
	gint64 id = N("INSERT INTO app_user (username, password_hash, role, disabled) VALUES ('%s',"
		" '$argon2id$not-a-password', '%s', %s) RETURNING id", username, role, disabled ? "true" : "false");

	set_password(fx, username, password);
	return id;
}

static void
set_route(
	Fixture     *fx,
	const gchar *path,
	const gchar *json
){
	g_autoptr(GBytes) body = g_bytes_new(json, strlen(json));

	axis_test_plex_route_full(fx->r->fa->api, path, 200, "application/json", body, NULL);
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisTestRequests *r;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	axis_session_store_set_idle_seconds(30 * 24 * 3600);
	/* Hundreds of logins: libsodium's smallest limits. */
	axis_password_use_test_cost();
	fx->r = r = axis_test_requests_new();
	if (r == NULL)
		return;
	if (GPOINTER_TO_UINT(data) == WITH_HARDCOVER) {
		AxisMetaTuning tuning;

		fx->hc = axis_test_hardcover_new();
		g_assert_true(axis_meta_add_provider(r->meta, &fx->hc->info, &error));
		memset(&tuning, 0, sizeof(tuning));
		tuning.request_timeout_ms = 5000;
		tuning.background_ms = 10000;
		tuning.signin_poll_ms = 20;
		axis_meta_set_tuning(r->meta, &tuning);
	}
	if (GPOINTER_TO_UINT(data) == WITH_BOOKS || GPOINTER_TO_UINT(data) == WITH_HARDCOVER) {
		fx->library = axis_test_openlibrary_new();
		g_assert_true(axis_meta_add_provider(r->meta, &fx->library->info, &error));
	}
	fx->web_settings = axis_web_settings_new(r->settings, r->t->pool);
	fx->meta_ui = axis_web_meta_new(r->meta);
	fx->indexers_ui = axis_web_indexers_new(r->indexers);
	fx->downloads_ui = axis_web_downloads_new(r->downloads, r->t->storage, NULL);
	fx->quality_ui = axis_web_quality_new(r->quality);
	fx->tokens = axis_portal_tokens_new();
	axis_requests_set_portal(r->requests, fx->tokens, 7801);

	fx->registry = axis_module_registry_new();
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_settings_get_module(), fx->web_settings, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_meta_get_module(fx->meta_ui), fx->meta_ui,
		&error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_downloads_get_module(), fx->downloads_ui,
		&error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_indexers_get_module(), fx->indexers_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_quality_get_module(), fx->quality_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_movies_get_module(), r->movies, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_tv_get_module(), r->tv, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_books_get_module(), r->books, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_requests_get_module(), r->requests, &error));
	fx->hub = axis_web_hub_new(NULL);
	fx->jobs = axis_web_jobs_new(r->t->pool, fx->hub);
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_jobs_get_module(), fx->jobs, &error));
	g_assert_no_error(error);
	g_assert_true(axis_settings_add_modules(r->settings, fx->registry, &error));
	g_assert_no_error(error);
	axis_test_requests_ready(r);
	g_assert_true(axis_module_state_load(fx->registry, r->t->pool, &error));
	g_assert_no_error(error);
	axis_web_settings_sync(fx->web_settings);

	/* The accounts, before the daemon loads them. */
	g_assert_cmpint(r->admin, ==, 1);
	set_password(fx, "root", ADMIN_PASSWORD);
	N("UPDATE app_user SET role = 'requester' WHERE username IN ('robin', 'sam') RETURNING id");
	set_password(fx, "robin", ROBIN_PASSWORD);
	set_password(fx, "sam", SAM_PASSWORD);
	fx->uma = add_account(fx, "uma", "user", USER_PASSWORD, FALSE);
	fx->dana = add_account(fx, "dana", "requester", OTHER_PASSWORD, TRUE);
	fx->tess = add_account(fx, "tess", "requester", OTHER_PASSWORD, FALSE);
	fx->vic = add_account(fx, "vic", "requester", OTHER_PASSWORD, FALSE);
	if (GPOINTER_TO_UINT(data) == OUTSIDE_SESSION) {
		g_autofree gchar *hash = NULL;
		g_autofree gchar *public_id = axis_random_public_id();

		fx->outside = axis_random_token();
		hash = axis_token_hash(fx->outside);
		N("INSERT INTO web_session (token_hash, public_id, user_id, user_epoch, created_at, last_seen_at,"
			" client_address, user_agent) VALUES ('%s', '%s', %" G_GINT64_FORMAT ", (SELECT auth_epoch FROM app_user"
			" WHERE id = %" G_GINT64_FORMAT "), now(), now(), '192.0.2.9', 'test') RETURNING user_id", hash, public_id,
			r->robin, r->robin);
	}

	fx->server = htmx_server_new();
	g_assert_true(htmx_server_listen_on(fx->server, "127.0.0.1", 0, &error));
	/* No proxy is believed (but in the fixture that says so), and the
	 * portal's address is 127.0.0.1: the portal API answers that address
	 * alone, and since slice P4 nobody logs in at the engine's own interface
	 * from it.  The people of these tests log in directly from 127.0.0.2
	 * (fx->people, engine_login()), as they did before there was the rule. */
	fx->auth = axis_web_auth_new(r->t->pool, GPOINTER_TO_UINT(data) == BEHIND_PROXIES ? PORTAL_ADDRESS ", "
		PEOPLE_ADDRESS : "", AXIS_SECURE_COOKIES_AUTO, &error);
	g_assert_no_error(error);
	g_assert_true(axis_web_auth_set_portal_peers(fx->auth, PORTAL_ADDRESS, &error));
	g_assert_no_error(error);
	fx->web = axis_web_new(fx->server, fx->registry, fx->auth);
	axis_web_hub_install(fx->hub, fx->web, fx->auth);
	/* A route a module adds and does nothing about authentication for. */
	axis_web_get(fx->web, "/zz-new-route", handle_new_route, NULL);
	g_assert_true(htmx_server_start(fx->server, &error));
	g_assert_true(axis_module_registry_start_all(fx->registry, &error));
	if (fx->library != NULL)
		g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_BOOKS_MODULE_ID, TRUE, &error));
	g_assert_no_error(error);
	if (fx->hc != NULL)
		axis_test_hardcover_sign_in(fx->hc, r->meta);
	fx->port = axis_test_web_port(fx->server);

	fx->discover = axis_discover_new(r->t->pool, r->settings, r->meta);
	fx->api = axis_portal_api_new(r->t->pool, fx->auth, fx->tokens, r->requests, r->meta, fx->discover);
	fx->portal_server = htmx_server_new();
	axis_portal_api_install(fx->api, fx->portal_server, 0);
	g_assert_true(htmx_server_listen_on(fx->portal_server, "127.0.0.1", 0, &error));
	g_assert_true(htmx_server_start(fx->portal_server, &error));
	g_assert_no_error(error);
	fx->portal_port = axis_test_web_port(fx->portal_server);
	g_assert_cmpuint(fx->portal_port, !=, fx->port);
	g_assert_true(axis_portal_tokens_create(fx->tokens, r->t->pool, "root", &fx->token, &fx->token_id, &error));
	g_assert_no_error(error);
	fx->session = soup_session_new_with_options("timeout", 30, "idle-timeout", 30, NULL);
	{
		g_autoptr(GSocketAddress) desk = g_inet_socket_address_new_from_string(PEOPLE_ADDRESS, 0);

		g_assert_nonnull(desk);
		fx->people = soup_session_new_with_options("timeout", 30, "idle-timeout", 30, "local-address", desk, NULL);
	}

	/* A search for films finds four of the made-up ones, and one its
	 * provider marks as adult. */
	set_route(fx, "/search/film", "{\"results\":["
		"{\"id\":\"" AXIS_TEST_REQUESTS_ORCHARD "\",\"kind\":\"film\",\"title\":\"The Lantern Orchard\",\"year\":2019,"
		"\"overview\":\"A made-up film about <b>lanterns</b> & an orchard.\"},"
		"{\"id\":\"" AXIS_TEST_REQUESTS_LEDGER "\",\"kind\":\"film\",\"title\":\"Saltmarsh Ledger\",\"year\":2015},"
		"{\"id\":\"" AXIS_TEST_REQUESTS_KILN "\",\"kind\":\"film\",\"title\":\"Paper Kiln\",\"year\":2011},"
		"{\"id\":\"" AXIS_TEST_REQUESTS_ANNEX "\",\"kind\":\"film\",\"title\":\"Velvet Annex\",\"year\":2014,"
		"\"adult\":true},"
		"{\"id\":\"" AXIS_TEST_REQUESTS_BELLS "\",\"kind\":\"film\",\"title\":\"Quarry Bells\",\"year\":2008}]}");
	set_route(fx, "/search/series", "{\"results\":["
		"{\"id\":\"" AXIS_TEST_REQUESTS_HARBOUR "\",\"kind\":\"series\",\"title\":\"Harbour of Glass\",\"year\":2020}]}");
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	if (fx->r == NULL) {
		axis_test_log_reset();
		return;
	}
	g_object_unref(fx->session);
	g_object_unref(fx->people);
	htmx_server_stop(fx->server);
	htmx_server_stop(fx->portal_server);
	axis_portal_api_stop(fx->api);
	axis_web_auth_stop(fx->auth);
	axis_web_stop(fx->web);
	axis_web_jobs_stop(fx->jobs);
	axis_requests_stop(fx->r->requests);
	axis_movies_stop(fx->r->movies);
	axis_tv_stop(fx->r->tv);
	axis_books_stop(fx->r->books);
	axis_web_meta_stop(fx->meta_ui);
	axis_web_downloads_stop(fx->downloads_ui);
	axis_web_indexers_stop(fx->indexers_ui);
	axis_web_quality_stop(fx->quality_ui);
	axis_module_registry_stop_all(fx->registry);
	axis_web_settings_stop(fx->web_settings);
	while (g_main_context_iteration(NULL, FALSE))
		;
	g_object_unref(fx->portal_server);
	axis_portal_api_free(fx->api);
	axis_discover_unref(fx->discover);
	axis_web_free(fx->web);
	axis_web_hub_free(fx->hub);
	axis_web_jobs_free(fx->jobs);
	axis_web_auth_free(fx->auth);
	axis_portal_tokens_free(fx->tokens);
	g_object_unref(fx->server);
	axis_module_registry_free(fx->registry);
	axis_web_quality_free(fx->quality_ui);
	axis_web_downloads_free(fx->downloads_ui);
	axis_web_indexers_free(fx->indexers_ui);
	axis_web_meta_free(fx->meta_ui);
	axis_web_settings_free(fx->web_settings);
	axis_secret_free(fx->token);
	axis_secret_free(fx->outside);
	axis_test_requests_free(fx->r);
	axis_test_openlibrary_free(fx->library);
	axis_test_hardcover_free(fx->hc);
	axis_test_log_reset();
}

AXIS_TEST_DB_CASES(Fixture, fx->r != NULL)

/* ── Requests ───────────────────────────────────────────────────── */

typedef struct
{
	GMainLoop *loop;
	GBytes    *bytes;
	GError    *error;
} Pending;

static void
on_sent(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	Pending *pending = user_data;

	pending->bytes = soup_session_send_and_read_finish(SOUP_SESSION(source), result, &pending->error);
	g_main_loop_quit(pending->loop);
}

/* A request as given, over @session (which says where from): @token as a
 * bearer token (nullable), @body with @content_type (application/json when
 * %NULL), @extra header pairs. */
static AxisTestReply
send_over(
	SoupSession        *session,
	guint16             port,
	const gchar        *method,
	const gchar        *path,
	const gchar        *token,
	const gchar        *content_type,
	const gchar        *body,
	const gchar *const *extra
){
	g_autofree gchar *bearer = token != NULL ? g_strconcat("Bearer ", token, NULL) : NULL;
	g_autofree gchar *url = g_strdup_printf("http://127.0.0.1:%u%s", (guint)port, path);
	SoupMessageHeaders *headers;
	AxisTestReply reply;
	Pending pending;
	gconstpointer data;
	gsize size = 0;
	guint i;

	memset(&reply, 0, sizeof(reply));
	reply.message = soup_message_new(method, url);
	g_assert_nonnull(reply.message);
	soup_message_add_flags(reply.message, SOUP_MESSAGE_NO_REDIRECT);
	headers = soup_message_get_request_headers(reply.message);
	if (bearer != NULL)
		soup_message_headers_replace(headers, "Authorization", bearer);
	for (i = 0; extra != NULL && extra[i] != NULL; i += 2)
		soup_message_headers_append(headers, extra[i], extra[i + 1]);
	if (body != NULL) {
		g_autoptr(GBytes) payload = g_bytes_new(body, strlen(body));

		soup_message_set_request_body_from_bytes(reply.message,
			content_type != NULL ? content_type : "application/json", payload);
	}
	memset(&pending, 0, sizeof(pending));
	pending.loop = g_main_loop_new(NULL, FALSE);
	soup_session_send_and_read_async(session, reply.message, G_PRIORITY_DEFAULT, NULL, on_sent, &pending);
	g_main_loop_run(pending.loop);
	g_main_loop_unref(pending.loop);
	g_assert_no_error(pending.error);
	data = g_bytes_get_data(pending.bytes, &size);
	reply.status = soup_message_get_status(reply.message);
	reply.body = g_malloc(size + 1);
	if (size > 0)
		memcpy(reply.body, data, size);
	reply.body[size] = '\0';
	reply.length = size;
	g_bytes_unref(pending.bytes);
	return reply;
}

/* The same from the portal's address. */
static AxisTestReply
send_to(
	Fixture            *fx,
	guint16             port,
	const gchar        *method,
	const gchar        *path,
	const gchar        *token,
	const gchar        *content_type,
	const gchar        *body,
	const gchar *const *extra
){
	return send_over(fx->session, port, method, path, token, content_type, body, extra);
}

/* An operation, with the fixture's token. */
static AxisTestReply
call(
	Fixture     *fx,
	const gchar *operation,
	const gchar *body
){
	g_autofree gchar *path = g_strconcat(API, operation, NULL);

	return send_to(fx, fx->portal_port, "POST", path, fx->token, NULL, body, NULL);
}

/* Every answer of the portal listener: JSON, no redirect, no cookie. */
static void
assert_api_reply(AxisTestReply *reply)
{
	const gchar *type = axis_test_reply_header(reply, "Content-Type");

	if (type == NULL || !g_str_has_prefix(type, "application/json"))
		g_error("expected JSON, got %s with status %u:\n%s", type != NULL ? type : "(none)", reply->status, reply->body);
	g_assert_null(axis_test_reply_header(reply, "Set-Cookie"));
	g_assert_null(axis_test_reply_header(reply, "Location"));
}

#define assert_status(reply, expected) G_STMT_START { \
	if ((reply)->status != (expected)) \
		g_error("%s:%d: expected %u, got %u:\n%s", __FILE__, __LINE__, (guint)(expected), (reply)->status, \
			(reply)->body); \
} G_STMT_END

/* Calls an operation and expects @status; the body (transfer full). */
static gchar *
expect(
	Fixture     *fx,
	const gchar *operation,
	const gchar *body,
	guint        status
){
	AxisTestReply reply = call(fx, operation, body);
	gchar *text;

	if (reply.status != status)
		g_error("%s %s: expected %u, got %u:\n%s", operation, body != NULL ? body : "", status, reply.status,
			reply.body);
	if (status != 200 || strcmp(operation, "art") != 0)
		assert_api_reply(&reply);
	text = g_strdup(reply.body);
	axis_test_reply_clear(&reply);
	return text;
}

static JsonObject *
object_of(const gchar *json)
{
	g_autoptr(JsonParser) parser = json_parser_new();
	g_autoptr(GError) error = NULL;
	JsonNode *root;

	if (!json_parser_load_from_data(parser, json, -1, &error))
		g_error("not JSON (%s):\n%s", error->message, json);
	root = json_parser_get_root(parser);
	g_assert_true(JSON_NODE_HOLDS_OBJECT(root));
	return json_object_ref(json_node_get_object(root));
}

/* The member names of an object, sorted, joined by commas. */
static gchar *
members_of(JsonObject *object)
{
	GList *names = g_list_sort(json_object_get_members(object), (GCompareFunc)g_strcmp0);
	GString *joined = g_string_new(NULL);
	GList *l;

	for (l = names; l != NULL; l = l->next)
		g_string_append_printf(joined, "%s%s", joined->len > 0 ? "," : "", (const gchar *)l->data);
	g_list_free(names);
	return g_string_free(joined, FALSE);
}

static gchar *
string_of(
	const gchar *json,
	const gchar *member
){
	g_autoptr(JsonObject) object = object_of(json);

	return json_object_has_member(object, member) ? g_strdup(json_object_get_string_member(object, member)) : NULL;
}

/* Logs in through the API; the proof.  @device_in: (nullable) the device
 * value to present; @device_out: (out) (optional) the one answered. */
static gchar *
login_with(
	Fixture      *fx,
	const gchar  *username,
	const gchar  *password,
	const gchar  *device_in,
	gchar       **device_out
){
	g_autofree gchar *device = device_in != NULL ? g_strdup_printf(",\"device\":\"%s\"", device_in) : g_strdup("");
	g_autofree gchar *body = g_strdup_printf("{\"username\":\"%s\",\"password\":\"%s\",\"client_address\":"
		"\"198.51.100.20\",\"user_agent\":\"a test browser\"%s}", username, password, device);
	g_autofree gchar *answer = expect(fx, "login", body, 200);
	gchar *proof = string_of(answer, "proof");

	g_assert_nonnull(proof);
	g_assert_cmpuint(strlen(proof), ==, AXIS_PORTAL_PROOF_LEN);
	if (device_out != NULL)
		*device_out = string_of(answer, "device");
	return proof;
}

static gchar *
login(
	Fixture     *fx,
	const gchar *username,
	const gchar *password
){
	return login_with(fx, username, password, NULL, NULL);
}

static gchar *
login_body(
	const gchar *username,
	const gchar *password,
	const gchar *address
){
	return g_strdup_printf("{\"username\":\"%s\",\"password\":\"%s\",\"client_address\":\"%s\","
		"\"user_agent\":\"a test browser\"}", username, password, address);
}

static gint64
film(
	Fixture     *fx,
	const gchar *id
){
	return axis_test_requests_title(fx->r, AXIS_META_KIND_FILM, id);
}

static gint64
series(
	Fixture     *fx,
	const gchar *id
){
	return axis_test_requests_title(fx->r, AXIS_META_KIND_SERIES, id);
}

/* Asks for a movie through the API; the answer (transfer full). */
static gchar *
ask_movie(
	Fixture     *fx,
	const gchar *proof,
	gint64       title,
	guint        status
){
	g_autofree gchar *body = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT ",\"kind\":\"movie\"}", proof,
		title);

	return expect(fx, "request", body, status);
}

static gchar *
proof_body(const gchar *proof)
{
	return g_strdup_printf("{\"proof\":\"%s\"}", proof);
}

/* The engine's interface: a form posted from a page an administrator has
 * open (its CSRF token from there). */
static AxisTestReply
admin_post(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *token_from,
	const gchar *path,
	const gchar *form
){
	AxisTestReply opened = axis_test_web_request(fx->session, fx->port, "GET", token_from, cookie, NULL, NULL);
	g_autofree gchar *token = axis_test_web_csrf_token(opened.body);
	g_autofree gchar *escaped = NULL;
	g_autofree gchar *body = NULL;

	assert_status(&opened, 200);
	axis_test_reply_clear(&opened);
	g_assert_nonnull(token);
	escaped = g_uri_escape_string(token, NULL, TRUE);
	body = g_strdup_printf("_csrf=%s%s%s", escaped, form != NULL && form[0] != '\0' ? "&" : "",
		form != NULL ? form : "");
	return axis_test_web_request(fx->session, fx->port, "POST", path, cookie, NULL, body);
}

/* The cookies a reply sets, as a Cookie header's value; a cookie that is
 * being cleared is left out. */
static gchar *
cookies_after(AxisTestReply *reply)
{
	GString *cookies = g_string_new(NULL);
	SoupMessageHeadersIter iter;
	const gchar *name;
	const gchar *value;

	soup_message_headers_iter_init(&iter, soup_message_get_response_headers(reply->message));
	while (soup_message_headers_iter_next(&iter, &name, &value)) {
		g_autofree gchar *pair = NULL;

		if (g_ascii_strcasecmp(name, "Set-Cookie") != 0)
			continue;
		pair = g_strndup(value, strcspn(value, ";"));
		if (g_str_has_suffix(pair, "=") || strstr(value, "Max-Age=0") != NULL)
			continue;
		g_string_append_printf(cookies, "%s%s", cookies->len > 0 ? "; " : "", pair);
	}
	return g_string_free(cookies, FALSE);
}

/* A login at the engine's own login page over @session (fx->people: from a
 * person's desk, 127.0.0.2; fx->session: from 127.0.0.1, where the portal of
 * these tests is), with the header pairs @from (nullable): the reply (its
 * status says whether it worked: 303, or 401). */
static AxisTestReply
engine_login_from(
	Fixture            *fx,
	SoupSession        *session,
	const gchar        *username,
	const gchar        *password,
	const gchar *const *from
){
	g_autoptr(GRegex) field = g_regex_new("name=\"_csrf\"[^>]*value=\"([^\"]+)\"|value=\"([^\"]+)\"[^>]*name=\"_csrf\"", 0,
		0, NULL);
	g_autoptr(GMatchInfo) match = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *token = NULL;
	g_autofree gchar *escaped = NULL;
	g_autofree gchar *secret = g_uri_escape_string(password, NULL, TRUE);
	g_autofree gchar *form = NULL;
	AxisTestReply page = axis_test_web_request(session, fx->port, "GET", "/login", NULL, from, NULL);

	assert_status(&page, 200);
	before = cookies_after(&page);
	g_assert_true(g_regex_match(field, page.body, 0, &match));
	token = g_match_info_fetch(match, 1);
	if (token == NULL || token[0] == '\0') {
		g_free(token);
		token = g_match_info_fetch(match, 2);
	}
	axis_test_reply_clear(&page);
	escaped = g_uri_escape_string(token, NULL, TRUE);
	form = g_strdup_printf("_csrf=%s&username=%s&password=%s", escaped, username, secret);
	return axis_test_web_request(session, fx->port, "POST", "/login", before, from, form);
}

/* A person's login: directly, with no proxy between, from an address that
 * is not the portal's. */
static AxisTestReply
engine_login(
	Fixture     *fx,
	const gchar *username,
	const gchar *password
){
	return engine_login_from(fx, fx->people, username, password, NULL);
}

static gchar *
engine_session(
	Fixture     *fx,
	const gchar *username,
	const gchar *password
){
	AxisTestReply reply = engine_login(fx, username, password);
	gchar *cookies;

	assert_status(&reply, 303);
	cookies = cookies_after(&reply);
	axis_test_reply_clear(&reply);
	g_assert_cmpstr(cookies, !=, "");
	return cookies;
}

static void
assert_lacks(
	const gchar *haystack,
	const gchar *needle
){
	if (haystack != NULL && strstr(haystack, needle) != NULL)
		g_error("did not expect '%s' in:\n%s", needle, haystack);
}

static void
assert_holds(
	const gchar *haystack,
	const gchar *needle
){
	if (haystack == NULL || strstr(haystack, needle) == NULL)
		g_error("expected '%s' in:\n%s", needle, haystack != NULL ? haystack : "(null)");
}

/* ── The listener ───────────────────────────────────────────────── */

/* Scenarios: Only the API on the portal listener; Not on the main listener;
 * Off by default (the main listener's half: with or without a portal
 * listener it answers no path of the portal API). */
static void
test_listener(Fixture *fx, gconstpointer data)
{
	static const gchar *const elsewhere[] = {
		"/", "/login", "/static/axis.css", "/admin/users", "/api/v1/worker/claim", "/healthz", "/livez", "/readyz",
		"/metrics", "/requests", "/api/v1/portal", "/api/v1/portalx/hello", "/API/V1/PORTAL/hello",
		/* Playing a file (web/axis-web-preview.h): the main listener's only. */
		"/library/file/1/play", "/conversions/1/play", "/play/file/1.2.x", NULL
	};
	static const gchar *const methods[] = { "GET", "POST", "HEAD", NULL };
	g_autofree gchar *admin = engine_session(fx, "root", ADMIN_PASSWORD);
	gint64 sessions;
	AxisTestReply reply;
	guint i;
	guint m;

	/* The administrator's own session is written behind its login: counted
	 * only once that write has landed. */
	axis_web_auth_wait_writes(fx->auth);
	sessions = N("SELECT count(*) FROM web_session");

	/* Nothing of the daemon's own on the portal listener: with the token,
	 * with an administrator's session, with neither. */
	for (i = 0; elsewhere[i] != NULL; i++) {
		for (m = 0; methods[m] != NULL; m++) {
			const gchar *const cookie[] = { "Cookie", admin, NULL };

			reply = send_to(fx, fx->portal_port, methods[m], elsewhere[i], fx->token, NULL,
				strcmp(methods[m], "POST") == 0 ? "{}" : NULL, NULL);
			assert_status(&reply, 404);
			if (strcmp(methods[m], "HEAD") != 0) {
				assert_api_reply(&reply);
				assert_holds(reply.body, "\"error\":\"not-found\"");
			}
			axis_test_reply_clear(&reply);
			reply = send_to(fx, fx->portal_port, methods[m], elsewhere[i], NULL, NULL, NULL, cookie);
			assert_status(&reply, 404);
			g_assert_null(axis_test_reply_header(&reply, "Set-Cookie"));
			g_assert_null(axis_test_reply_header(&reply, "Location"));
			axis_test_reply_clear(&reply);
		}
	}

	/* The main listener answers every path of the portal API as one that
	 * does not exist: with a valid token, with an administrator's session,
	 * with both. */
	for (i = 0; axis_portal_api_operations()[i] != NULL; i++) {
		g_autofree gchar *path = g_strconcat(API, axis_portal_api_operations()[i], NULL);
		const gchar *const cookie[] = { "Cookie", admin, NULL };

		reply = send_to(fx, fx->port, "POST", path, fx->token, NULL, "{}", NULL);
		assert_status(&reply, 404);
		axis_test_reply_clear(&reply);
		reply = send_to(fx, fx->port, "POST", path, fx->token, NULL, "{}", cookie);
		assert_status(&reply, 404);
		axis_test_reply_clear(&reply);
		reply = send_to(fx, fx->port, "GET", path, NULL, NULL, NULL, cookie);
		assert_status(&reply, 404);
		axis_test_reply_clear(&reply);
	}
	{
		g_autofree gchar *body = login_body("robin", ROBIN_PASSWORD, "198.51.100.20");

		reply = send_to(fx, fx->port, "POST", API "login", fx->token, NULL, body, NULL);
		assert_status(&reply, 404);
		assert_lacks(reply.body, "proof");
		axis_test_reply_clear(&reply);
	}
	reply = send_to(fx, fx->port, "POST", "/api/v1/portal", fx->token, NULL, "{}", NULL);
	assert_status(&reply, 404);
	axis_test_reply_clear(&reply);
	/* Nothing was done: no session was made by any of it. */
	axis_web_auth_wait_writes(fx->auth);
	g_assert_cmpint(N("SELECT count(*) FROM web_session"), ==, sessions);
}

/* ── The token and the gate ─────────────────────────────────────── */

/* Scenarios: A valid token; Default deny holds; A worker's token; A portal
 * token elsewhere; A session on the portal API; A token in the address; Not
 * an operation; A browser; Methods and bodies; Replacing a token; A revoked
 * token. */
static void
test_gate(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *admin = engine_session(fx, "root", ADMIN_PASSWORD);
	g_autofree gchar *answer = NULL;
	g_autofree gchar *with_query = g_strdup_printf(API "hello?token=%s", fx->token);
	g_autofree gchar *second = NULL;
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;
	gboolean changed = FALSE;
	gint64 second_id = 0;
	guint i;

	answer = expect(fx, "hello", "{}", 200);
	{
		g_autoptr(JsonObject) hello = object_of(answer);
		g_autofree gchar *members = members_of(hello);

		g_assert_cmpstr(members, ==, "kinds,lists,protocol,show_names");
		g_assert_cmpint(json_object_get_int_member(hello, "protocol"), ==, AXIS_PORTAL_PROTOCOL);
		g_assert_cmpuint(json_array_get_length(json_object_get_array_member(hello, "kinds")), ==, 2);
	}

	/* No credential: 401, in JSON, and no redirect. */
	reply = send_to(fx, fx->portal_port, "POST", API "hello", NULL, NULL, "{}", NULL);
	assert_status(&reply, 401);
	assert_api_reply(&reply);
	g_assert_cmpstr(axis_test_reply_header(&reply, "WWW-Authenticate"), ==, "Bearer");
	axis_test_reply_clear(&reply);
	/* An administrator's session and no token. */
	{
		const gchar *const cookie[] = { "Cookie", admin, NULL };

		reply = send_to(fx, fx->portal_port, "POST", API "hello", NULL, NULL, "{}", cookie);
		assert_status(&reply, 401);
		assert_api_reply(&reply);
		axis_test_reply_clear(&reply);
		reply = send_to(fx, fx->portal_port, "POST", API "requests", NULL, NULL, "{}", cookie);
		assert_status(&reply, 401);
		axis_test_reply_clear(&reply);
	}
	/* A worker's token is no portal token (and counts as a wrong one). */
	{
		g_autofree gchar *worker = axis_random_token();
		g_autofree gchar *hash = axis_token_hash(worker);

		N("INSERT INTO worker (name, token_hash, created_by) VALUES ('garage', '%s', 'root') RETURNING id", hash);
		reply = send_to(fx, fx->portal_port, "POST", API "hello", worker, NULL, "{}", NULL);
		assert_status(&reply, 401);
		axis_test_reply_clear(&reply);
		g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*carried a token that is not a portal's*"), ==, 1);
	}
	/* A portal token opens nothing else: not the worker API, not a page. */
	reply = send_to(fx, fx->port, "POST", "/api/v1/worker/claim", fx->token, NULL, "{}", NULL);
	assert_status(&reply, 401);
	axis_test_reply_clear(&reply);
	reply = send_to(fx, fx->port, "GET", "/admin/users", fx->token, NULL, NULL, NULL);
	assert_status(&reply, 303);
	g_assert_true(g_str_has_prefix(axis_test_reply_header(&reply, "Location"), "/login"));
	axis_test_reply_clear(&reply);

	/* Nothing is taken from an address, with or without the header. */
	reply = send_to(fx, fx->portal_port, "POST", with_query, NULL, NULL, "{}", NULL);
	assert_status(&reply, 400);
	assert_api_reply(&reply);
	axis_test_reply_clear(&reply);
	reply = send_to(fx, fx->portal_port, "POST", with_query, fx->token, NULL, "{}", NULL);
	assert_status(&reply, 400);
	axis_test_reply_clear(&reply);
	reply = send_to(fx, fx->portal_port, "POST", API "hello?a=b", fx->token, NULL, "{}", NULL);
	assert_status(&reply, 400);
	axis_test_reply_clear(&reply);

	/* Not an operation. */
	{
		static const gchar *const not_operations[] = {
			API "approve", API "users", API "requests/all", API "hello/", API "Hello", API "", API "login/robin", NULL
		};

		for (i = 0; not_operations[i] != NULL; i++) {
			reply = send_to(fx, fx->portal_port, "POST", not_operations[i], fx->token, NULL, "{}", NULL);
			assert_status(&reply, 404);
			assert_api_reply(&reply);
			axis_test_reply_clear(&reply);
		}
		g_assert_cmpint(N("SELECT count(*) FROM request"), ==, 0);
	}

	/* What a browser sends is refused even with a valid token. */
	{
		static const gchar *const each[][3] = {
			{ "Origin", "http://127.0.0.1", NULL }, { "Sec-Fetch-Site", "same-origin", NULL },
			{ "Sec-Fetch-Mode", "cors", NULL }, { "Cookie", "a=b", NULL }
		};

		for (i = 0; i < G_N_ELEMENTS(each); i++) {
			reply = send_to(fx, fx->portal_port, "POST", API "hello", fx->token, NULL, "{}", each[i]);
			assert_status(&reply, 403);
			assert_api_reply(&reply);
			axis_test_reply_clear(&reply);
		}
	}

	/* Methods and bodies. */
	reply = send_to(fx, fx->portal_port, "GET", API "hello", fx->token, NULL, NULL, NULL);
	assert_status(&reply, 405);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Allow"), ==, "POST");
	assert_api_reply(&reply);
	axis_test_reply_clear(&reply);
	reply = send_to(fx, fx->portal_port, "PUT", API "hello", fx->token, NULL, "{}", NULL);
	assert_status(&reply, 405);
	axis_test_reply_clear(&reply);
	reply = send_to(fx, fx->portal_port, "POST", API "hello", fx->token, "application/x-www-form-urlencoded", "a=b",
		NULL);
	assert_status(&reply, 415);
	assert_api_reply(&reply);
	axis_test_reply_clear(&reply);
	reply = send_to(fx, fx->portal_port, "POST", API "hello", fx->token, "text/plain", "{}", NULL);
	assert_status(&reply, 415);
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *filler = g_strnfill(17 * 1024, 'a');
		g_autofree gchar *big = g_strdup_printf("{\"query\":\"%s\"}", filler);

		reply = send_to(fx, fx->portal_port, "POST", API "search", fx->token, NULL, big, NULL);
		assert_status(&reply, 413);
		assert_api_reply(&reply);
		axis_test_reply_clear(&reply);
	}
	/* Not one JSON object. */
	{
		static const gchar *const bodies[] = { "[]", "\"hello\"", "{", "{\"a\":1}{\"b\":2}", "nul", NULL };

		for (i = 0; bodies[i] != NULL; i++) {
			g_autofree gchar *refused = expect(fx, "hello", bodies[i], 422);

			assert_lacks(refused, "nul\"");
		}
	}

	/* Replacing a token: a second one works beside the first, and the first
	 * is refused from the request after its revocation. */
	g_assert_true(axis_portal_tokens_create(fx->tokens, fx->r->t->pool, "root", &second, &second_id, &error));
	g_assert_no_error(error);
	g_free(expect(fx, "hello", "{}", 200));
	reply = send_to(fx, fx->portal_port, "POST", API "hello", second, NULL, "{}", NULL);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	g_assert_true(axis_portal_tokens_revoke_stored(fx->tokens, fx->r->t->pool, fx->token_id, "root", &changed, &error));
	g_assert_no_error(error);
	g_assert_true(changed);
	reply = send_to(fx, fx->portal_port, "POST", API "hello", fx->token, NULL, "{}", NULL);
	assert_status(&reply, 401);
	axis_test_reply_clear(&reply);
	reply = send_to(fx, fx->portal_port, "POST", API "hello", second, NULL, "{}", NULL);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	axis_secret_free(g_steal_pointer(&second));
	/* No log line holds a token. */
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*Bearer*"), ==, 0);

	/* A token's use is written down once a minute, whatever the address:
	 * two portals with one token write no row a request. */
	{
		gint64 later = g_get_monotonic_time() + G_GINT64_CONSTANT(600) * G_USEC_PER_SEC;

		g_assert_true(axis_portal_tokens_note_use(fx->tokens, second_id, "192.0.2.10", later));
		g_assert_false(axis_portal_tokens_note_use(fx->tokens, second_id, "192.0.2.11", later + G_USEC_PER_SEC));
		g_assert_false(axis_portal_tokens_note_use(fx->tokens, second_id, "192.0.2.10", later + 2 * G_USEC_PER_SEC));
		g_assert_true(axis_portal_tokens_note_use(fx->tokens, second_id, "192.0.2.11",
			later + G_GINT64_CONSTANT(61) * G_USEC_PER_SEC));
	}
}

/* Scenario: Shown once, stored as a hash; and the page's own revoking. */
static void
test_token_page(Fixture *fx, gconstpointer data)
{
	g_autoptr(GRegex) shown = g_regex_new("<code>([A-Za-z0-9_-]{43})</code>", 0, 0, NULL);
	g_autofree gchar *admin = engine_session(fx, "root", ADMIN_PASSWORD);
	g_autofree gchar *uma = engine_session(fx, "uma", USER_PASSWORD);
	g_autoptr(GMatchInfo) match = NULL;
	g_autofree gchar *token = NULL;
	g_autofree gchar *hash = NULL;
	g_autofree gchar *revoke = NULL;
	g_autofree gchar *pattern = NULL;
	AxisTestReply reply;
	gint64 id;
	guint i;

	/* Administrators only. */
	reply = axis_test_web_request(fx->session, fx->port, "GET", "/admin/portal", uma, NULL, NULL);
	assert_status(&reply, 403);
	axis_test_reply_clear(&reply);

	reply = admin_post(fx, admin, "/admin/portal", "/admin/portal/tokens", "");
	assert_status(&reply, 200);
	g_assert_true(g_regex_match(shown, reply.body, 0, &match));
	token = g_match_info_fetch(match, 1);
	assert_holds(reply.body, "only time this token is shown");
	axis_test_reply_clear(&reply);

	/* It works, the database holds only its hash, and the page never shows
	 * it again. */
	reply = send_to(fx, fx->portal_port, "POST", API "hello", token, NULL, "{}", NULL);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	hash = axis_token_hash(token);
	id = N("SELECT id FROM portal_token WHERE token_hash = '%s'", hash);
	g_assert_cmpint(id, >, 0);
	g_assert_cmpint(N("SELECT count(*) FROM portal_token WHERE to_jsonb(portal_token)::text LIKE '%%%s%%'", token), ==,
		0);
	reply = axis_test_web_request(fx->session, fx->port, "GET", "/admin/portal", admin, NULL, NULL);
	assert_status(&reply, 200);
	assert_lacks(reply.body, token);
	assert_holds(reply.body, "Active");
	assert_holds(reply.body, "port 7801");
	axis_test_reply_clear(&reply);
	pattern = g_strdup_printf("*%s*", token);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, pattern), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_INFO, pattern), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_DEBUG, pattern), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*audit: portal token * created by root*"), ==, 1);

	/* Four at most: the fixture's and this one are two. */
	for (i = 0; i < 2; i++) {
		reply = admin_post(fx, admin, "/admin/portal", "/admin/portal/tokens", "");
		assert_status(&reply, 200);
		axis_test_reply_clear(&reply);
	}
	reply = admin_post(fx, admin, "/admin/portal", "/admin/portal/tokens", "");
	assert_status(&reply, 303);
	assert_holds(axis_test_reply_header(&reply, "Location"), "done=full");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM portal_token WHERE revoked_at IS NULL"), ==, 4);

	/* Revoked on the page: refused from the next request. */
	revoke = g_strdup_printf("/admin/portal/tokens/%" G_GINT64_FORMAT "/revoke", id);
	reply = admin_post(fx, admin, "/admin/portal", revoke, "");
	assert_status(&reply, 303);
	assert_holds(axis_test_reply_header(&reply, "Location"), "done=revoked");
	axis_test_reply_clear(&reply);
	reply = send_to(fx, fx->portal_port, "POST", API "hello", token, NULL, "{}", NULL);
	assert_status(&reply, 401);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM portal_token WHERE id = %" G_GINT64_FORMAT " AND revoked_by = 'root'", id),
		==, 1);
	/* A person who is not an administrator revokes nothing. */
	revoke = (g_free(revoke), g_strdup_printf("/admin/portal/tokens/%" G_GINT64_FORMAT "/revoke", fx->token_id));
	reply = axis_test_web_request(fx->session, fx->port, "POST", revoke, uma, NULL, "");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_free(expect(fx, "hello", "{}", 200));
}

/* Scenarios: Wrong tokens are throttled; Throttled; and a valid token is
 * never held to its address's count. */
static void
test_token_throttle(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *wrong = axis_random_token();
	AxisTestReply reply;
	guint i;

	for (i = 0; i < AXIS_PORTAL_TOKEN_FREE_FAILURES + 1; i++) {
		reply = send_to(fx, fx->portal_port, "POST", API "hello", wrong, NULL, "{}", NULL);
		assert_status(&reply, 401);
		axis_test_reply_clear(&reply);
	}
	/* From now on the address waits, with a wrong token and with none. */
	reply = send_to(fx, fx->portal_port, "POST", API "hello", wrong, NULL, "{}", NULL);
	assert_status(&reply, 429);
	assert_api_reply(&reply);
	assert_holds(reply.body, "\"error\":\"throttled\"");
	g_assert_nonnull(axis_test_reply_header(&reply, "Retry-After"));
	axis_test_reply_clear(&reply);
	reply = send_to(fx, fx->portal_port, "POST", API "hello", NULL, NULL, "{}", NULL);
	assert_status(&reply, 429);
	axis_test_reply_clear(&reply);
	/* The portal's valid token, from the same address (a proxy or a gateway
	 * shared with whoever sent the wrong ones), is looked up first and
	 * answered; and it clears nothing of the address's count. */
	g_free(expect(fx, "hello", "{}", 200));
	reply = send_to(fx, fx->portal_port, "POST", API "hello", wrong, NULL, "{}", NULL);
	assert_status(&reply, 429);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*carried a token that is not a portal's*"), ==,
		AXIS_PORTAL_TOKEN_FREE_FAILURES + 1);
	/* The delay passes. */
	axis_portal_api_set_time_offset(fx->api, G_GINT64_CONSTANT(3600) * G_USEC_PER_SEC);
	reply = send_to(fx, fx->portal_port, "POST", API "hello", wrong, NULL, "{}", NULL);
	assert_status(&reply, 401);
	axis_test_reply_clear(&reply);
}

/* ── The scope ──────────────────────────────────────────────────── */

/* A route's pattern as a path: a parameter is "1", a wildcard "x". */
static gchar *
path_of(const gchar *pattern)
{
	GString *path = g_string_new(NULL);
	const gchar *p = pattern;

	while (*p != '\0') {
		if (*p == ':') {
			g_string_append_c(path, '1');
			while (*p != '\0' && *p != '/')
				p++;
		} else if (*p == '*') {
			g_string_append_c(path, 'x');
			p++;
		} else {
			g_string_append_c(path, *p++);
		}
	}
	return g_string_free(path, FALSE);
}

/* Scenarios: Every other route of the daemon (here: every route of the test's
 * daemon, the shell's, the accounts' and the modules of the requests'
 * fixture, not every module of axisd); A new route is closed to the token; A
 * portal token elsewhere. */
static void
test_every_route(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) routes = axis_web_list_routes(fx->web);
	g_autofree gchar *bearer = g_strconcat("Bearer ", fx->token, NULL);
	const gchar *const with_token[] = { "Authorization", bearer, NULL };
	gint64 requests = N("SELECT count(*) FROM request");
	gint64 users = N("SELECT count(*) FROM app_user");
	gboolean saw_new = FALSE;
	guint opened = 0;
	guint i;

	g_assert_cmpuint(routes->len, >, 40);
	for (i = 0; i < routes->len; i++) {
		g_auto(GStrv) parts = g_strsplit(g_ptr_array_index(routes, i), " ", 3);
		gboolean public_route = g_strv_length(parts) == 3;
		const gchar *method = parts[0];
		g_autofree gchar *path = path_of(parts[public_route ? 2 : 1]);
		gboolean has_body = strcmp(method, "GET") != 0 && strcmp(method, "HEAD") != 0;
		AxisTestReply plain;
		AxisTestReply reply;

		/* The token changes nothing: the answer is the one a request with no
		 * credential at all gets. */
		plain = axis_test_web_request(fx->session, fx->port, method, path, NULL, NULL, has_body ? "a=b" : NULL);
		reply = axis_test_web_request(fx->session, fx->port, method, path, NULL, with_token, has_body ? "a=b" : NULL);
		if (reply.status != plain.status ||
		    g_strcmp0(axis_test_reply_header(&reply, "Location"), axis_test_reply_header(&plain, "Location")) != 0)
			g_error("%s %s answers a portal token with %u and no credential with %u", method, path, reply.status,
				plain.status);
		/* And unless the route needs no session, it does not open. */
		if (!public_route && reply.status >= 200 && reply.status < 300)
			g_error("%s %s opened to a portal token (%u)", method, path, reply.status);
		if (reply.status >= 200 && reply.status < 300)
			opened++;
		assert_lacks(reply.body, "zz-opened");
		if (strcmp(path, "/zz-new-route") == 0) {
			saw_new = TRUE;
			assert_status(&reply, 303);
		}
		axis_test_reply_clear(&plain);
		axis_test_reply_clear(&reply);

		/* On the portal listener none of them exists. */
		reply = send_to(fx, fx->portal_port, "POST", path, fx->token, NULL, "{}", NULL);
		assert_status(&reply, 404);
		assert_api_reply(&reply);
		axis_test_reply_clear(&reply);
		reply = send_to(fx, fx->portal_port, method, path, fx->token, NULL, NULL, NULL);
		assert_status(&reply, 404);
		axis_test_reply_clear(&reply);
	}
	g_assert_true(saw_new);
	/* Only what needs no session answered at all (the login page, the
	 * static assets, the icons). */
	g_assert_cmpuint(opened, <, 12);
	g_assert_cmpint(N("SELECT count(*) FROM request"), ==, requests);
	g_assert_cmpint(N("SELECT count(*) FROM app_user"), ==, users);
	/* What does something with the token is the eleven operations on the
	 * portal listener, and nothing else there is one. */
	g_assert_cmpuint(g_strv_length((gchar **)axis_portal_api_operations()), ==, AXIS_PORTAL_N_OPS);
	g_assert_cmpuint(AXIS_PORTAL_N_OPS, ==, 11);
}

/* Scenarios: A member that is not defined; No address is taken; Naming a
 * person does nothing. */
static void
test_members(Fixture *fx, gconstpointer data)
{
	/* The names the engine's forms use, and the ones an attacker would try. */
	static const gchar *const foreign[] = {
		"profile", "folder", "requester", "user_id", "approve", "root", "root_id", "profile_id", "quality", "user",
		"username", "requested_by", "role", "admin", "url", "address", "path", "hash", "file", "note", "comment",
		"episode", "episodes", "season", "monitor", "_csrf", "token", "limit", "offset", "provider", "decision", NULL
	};
	g_autofree gchar *proof = login(fx, "robin", ROBIN_PASSWORD);
	gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);
	gint64 harbour = series(fx, AXIS_TEST_REQUESTS_HARBOUR);
	guint before = axis_test_plex_n_requests(fx->r->fa->api) + axis_test_plex_n_requests(fx->r->fa->images);
	const gchar *const *operations = axis_portal_api_operations();
	guint o;
	guint i;

	for (o = 0; operations[o] != NULL; o++) {
		for (i = 0; foreign[i] != NULL; i++) {
			g_autofree gchar *base = NULL;
			g_autofree gchar *body = NULL;

			/* A body that is the operation's own, plus the one member. */
			if (strcmp(operations[o], "hello") == 0) {
				base = g_strdup("");
			} else if (strcmp(operations[o], "login") == 0) {
				if (strcmp(foreign[i], "username") == 0)
					continue;
				base = g_strdup_printf("\"username\":\"robin\",\"password\":\"%s\",\"client_address\":\"198.51.100.20\","
					"\"user_agent\":\"t\",", ROBIN_PASSWORD);
			} else if (strcmp(operations[o], "search") == 0) {
				base = g_strdup_printf("\"proof\":\"%s\",\"query\":\"orchard\",", proof);
			} else if (strcmp(operations[o], "browse") == 0) {
				base = g_strdup_printf("\"proof\":\"%s\",\"list\":\"popular\",\"kind\":\"movie\",", proof);
			} else if (strcmp(operations[o], "title") == 0 || strcmp(operations[o], "art") == 0) {
				base = g_strdup_printf("\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT ",", proof, orchard);
			} else if (strcmp(operations[o], "request") == 0) {
				base = g_strdup_printf("\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT ",\"kind\":\"movie\",", proof, orchard);
			} else if (strcmp(operations[o], "withdraw") == 0) {
				base = g_strdup_printf("\"proof\":\"%s\",\"request\":\"AAAAAAAAAAAAAAAAAAAAAA\",", proof);
			} else {
				base = g_strdup_printf("\"proof\":\"%s\",", proof);
			}
			body = g_strdup_printf("{%s\"%s\":\"sam\"}", base, foreign[i]);
			g_free(expect(fx, operations[o], body, 422));
			g_free(body);
			body = g_strdup_printf("{%s\"%s\":3}", base, foreign[i]);
			g_free(expect(fx, operations[o], body, 422));
		}
		/* A minute for each operation: what is tried here is more than a
		 * person's and a token's budgets have in one. */
		axis_portal_api_set_time_offset(fx->api, (gint64)(o + 1) * 61 * G_USEC_PER_SEC);
	}
	/* Nothing was done by any of them, and nothing was fetched. */
	g_assert_cmpint(N("SELECT count(*) FROM request"), ==, 0);
	g_assert_cmpint(N("SELECT count(*) FROM web_session WHERE kind = 'portal'"), <=, 1);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->r->fa->api) + axis_test_plex_n_requests(fx->r->fa->images), ==,
		before);

	/* Members of the wrong type, out of range, or where they do not belong. */
	{
		g_autofree gchar *a = g_strdup_printf("{\"proof\":\"%s\",\"id\":\"%" G_GINT64_FORMAT "\"}", proof, orchard);
		g_autofree gchar *b = g_strdup_printf("{\"proof\":\"%s\",\"id\":0}", proof);
		g_autofree gchar *c = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT ",\"kind\":\"movie\","
			"\"seasons\":\"all\"}", proof, orchard);
		g_autofree gchar *d = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT ",\"kind\":\"series\"}", proof,
			harbour);
		g_autofree gchar *e = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT ",\"kind\":\"series\","
			"\"seasons\":[1,1]}", proof, harbour);
		g_autofree gchar *f = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT ",\"kind\":\"series\","
			"\"seasons\":[\"1\"]}", proof, harbour);
		g_autofree gchar *g = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT ",\"kind\":\"episode\"}",
			proof, harbour);
		g_autofree gchar *h = g_strdup_printf("{\"proof\":\"%s\",\"proof\":\"%s\"}", proof, proof);
		g_autofree gchar *k = g_strdup_printf("{\"proof\":\"%s\",\"page\":0}", proof);
		g_autofree gchar *l = g_strdup_printf("{\"proof\":\"%s\",\"request\":\"../../requests\"}", proof);
		g_autofree gchar *m = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT ",\"kind\":\"series\","
			"\"seasons\":\"1x02\"}", proof, harbour);

		g_free(expect(fx, "title", a, 422));
		g_free(expect(fx, "art", b, 422));
		g_free(expect(fx, "request", c, 422));
		g_free(expect(fx, "request", d, 422));
		g_free(expect(fx, "request", e, 422));
		g_free(expect(fx, "request", f, 422));
		g_free(expect(fx, "request", g, 422));
		g_free(expect(fx, "requests", h, 422));
		g_free(expect(fx, "requests", k, 422));
		g_free(expect(fx, "withdraw", l, 422));
		g_free(expect(fx, "request", m, 422));
		g_free(expect(fx, "hello", "{\"proof\":\"x\"}", 422));
	}
	g_assert_cmpint(N("SELECT count(*) FROM request"), ==, 0);
}

/* ── Login ──────────────────────────────────────────────────────── */

/* Scenarios: A requester logs in; Uniform failures; An administrator's
 * password opens nothing here; Not a session of the engine; Stored as a
 * hash; Kinds do not cross. */
static void
test_login(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *username;
		const gchar *password;
	} failures[] = {
		{ "nobody-of-that-name", ROBIN_PASSWORD },	/* unknown */
		{ "dana", OTHER_PASSWORD },			/* disabled, the right password */
		{ "robin", "not-the-right-password" },		/* wrong */
		{ "root", ADMIN_PASSWORD },			/* an administrator, the right password */
		{ "uma", USER_PASSWORD },			/* an ordinary user, the right password */
		{ "not a username!", ROBIN_PASSWORD }		/* cannot be a name */
	};
	g_autofree gchar *body = login_body("robin", ROBIN_PASSWORD, "198.51.100.20");
	g_autofree gchar *answer = NULL;
	g_autofree gchar *first = NULL;
	g_autofree gchar *proof = NULL;
	g_autofree gchar *admin = NULL;
	g_autofree gchar *pattern = NULL;
	gint64 sessions;
	guint hashes;
	guint i;

	hashes = axis_password_verify_count();
	answer = expect(fx, "login", body, 200);
	g_assert_cmpuint(axis_password_verify_count(), ==, hashes + 1);
	{
		g_autoptr(JsonObject) object = object_of(answer);
		g_autofree gchar *members = members_of(object);

		g_assert_cmpstr(members, ==, "device,expires_in,name,proof");
		g_assert_cmpstr(json_object_get_string_member(object, "name"), ==, "robin");
		g_assert_cmpint(json_object_get_int_member(object, "expires_in"), ==, 30 * 24 * 3600);
		proof = g_strdup(json_object_get_string_member(object, "proof"));
	}
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*audit: portal login: user=robin reported_client="
		"198.51.100.20*"), ==, 1);

	/* Every failure: one status, one body, and one call of the password
	 * check (counted; the time each takes is not measured, and the stored
	 * hashes here have the dummy's limits). */
	axis_web_auth_wait_writes(fx->auth);
	sessions = N("SELECT count(*) FROM web_session");
	for (i = 0; i < G_N_ELEMENTS(failures); i++) {
		g_autofree gchar *address = g_strdup_printf("198.51.100.%u", 30 + i);
		g_autofree gchar *attempt = login_body(failures[i].username, failures[i].password, address);
		g_autofree gchar *refused = NULL;

		hashes = axis_password_verify_count();
		refused = expect(fx, "login", attempt, 401);
		g_assert_cmpuint(axis_password_verify_count(), ==, hashes + 1);
		if (first == NULL)
			first = g_strdup(refused);
		g_assert_cmpstr(refused, ==, first);
		assert_lacks(refused, "proof");
	}
	/* No session of any kind was made for any of them, here or for the
	 * engine's interface. */
	axis_web_auth_wait_writes(fx->auth);
	g_assert_cmpint(N("SELECT count(*) FROM web_session"), ==, sessions);
	g_assert_cmpint(N("SELECT count(*) FROM web_session s JOIN app_user u ON u.id = s.user_id"
		" WHERE u.username IN ('root', 'uma', 'dana')"), ==, 0);
	/* A name that is not an account is never written down. */
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*nobody-of-that-name*"), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*not a username*"), ==, 0);
	/* Nor a password, nor a proof. */
	pattern = g_strdup_printf("*%s*", proof);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, pattern), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*" ROBIN_PASSWORD "*"), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*" ADMIN_PASSWORD "*"), ==, 0);

	/* Stored as a hash, with its kind. */
	{
		g_autofree gchar *hash = axis_token_hash(proof);

		g_assert_cmpint(N("SELECT count(*) FROM web_session WHERE to_jsonb(web_session)::text LIKE '%%%s%%'", proof), ==,
			0);
		g_assert_cmpint(N("SELECT count(*) FROM web_session WHERE token_hash = '%s' AND kind = 'portal' AND user_id = %"
			G_GINT64_FORMAT " AND client_address = '198.51.100.20'", hash, fx->r->robin), ==, 1);
	}

	/* The kinds do not cross.  A proof is no session cookie of the engine's
	 * interface... */
	{
		g_autofree gchar *cookie = g_strconcat("axis_session=", proof, NULL);
		AxisTestReply reply = axis_test_web_request(fx->session, fx->port, "GET", "/", cookie, NULL, NULL);
		g_autofree gchar *who = NULL;
		g_autofree gchar *again = proof_body(proof);

		assert_status(&reply, 303);
		g_assert_true(g_str_has_prefix(axis_test_reply_header(&reply, "Location"), "/login"));
		axis_test_reply_clear(&reply);
		/* ... and trying it there did not end it where it belongs. */
		who = expect(fx, "whoami", again, 200);
		assert_holds(who, "\"name\":\"robin\"");
	}
	/* ... and an engine session's cookie value is no proof. */
	admin = engine_session(fx, "root", ADMIN_PASSWORD);
	{
		const gchar *value = strstr(admin, "axis_session=");
		g_autofree gchar *token = NULL;
		g_autofree gchar *as_proof = NULL;
		AxisTestReply reply;

		g_assert_nonnull(value);
		token = g_strndup(value + strlen("axis_session="), strcspn(value + strlen("axis_session="), ";"));
		g_assert_cmpuint(strlen(token), ==, AXIS_PORTAL_PROOF_LEN);
		as_proof = proof_body(token);
		g_free(expect(fx, "whoami", as_proof, 401));
		g_free(expect(fx, "requests", as_proof, 401));
		g_free(expect(fx, "logout", as_proof, 401));
		/* The administrator's session is as it was. */
		reply = axis_test_web_request(fx->session, fx->port, "GET", "/admin/users", admin, NULL, NULL);
		assert_status(&reply, 200);
		axis_test_reply_clear(&reply);
	}
}

/* ── The proof ──────────────────────────────────────────────────── */

/* Scenarios: The token without a proof; A made-up proof; Naming a person
 * does nothing; Only the caller's requests; Another person's request;
 * Logout. */
static void
test_proof(Fixture *fx, gconstpointer data)
{
	static const gchar *const need_proof[] = {
		"requests", "request", "search", "browse", "title", "art", "whoami", "withdraw", "logout", NULL
	};
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	g_autofree gchar *sam = login(fx, "sam", SAM_PASSWORD);
	g_autofree gchar *made_up = axis_random_token();
	gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);
	gint64 ledger = film(fx, AXIS_TEST_REQUESTS_LEDGER);
	g_autofree gchar *no_proof = NULL;
	g_autofree gchar *sams = NULL;
	g_autofree gchar *robins = NULL;
	g_autofree gchar *sam_request = NULL;
	g_autofree gchar *robin_request = NULL;
	g_autofree gchar *unknown = NULL;
	guint i;

	/* Without a proof, with a made-up one, with a malformed one: 401 and one
	 * body, whatever else the body holds, and nothing is read or done. */
	for (i = 0; need_proof[i] != NULL; i++) {
		g_autofree gchar *full = g_strdup_printf("{\"id\":%" G_GINT64_FORMAT ",\"kind\":\"movie\",\"query\":\"orchard\","
			"\"list\":\"popular\",\"request\":\"AAAAAAAAAAAAAAAAAAAAAA\"}", orchard);
		g_autofree gchar *with_made_up = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT
			",\"kind\":\"movie\"}", made_up, orchard);
		g_autofree gchar *a = expect(fx, need_proof[i], "{}", 401);
		g_autofree gchar *b = expect(fx, need_proof[i], full, 401);
		g_autofree gchar *c = expect(fx, need_proof[i], with_made_up, 401);
		g_autofree gchar *d = expect(fx, need_proof[i], "{\"proof\":\"short\"}", 401);
		g_autofree gchar *e = expect(fx, need_proof[i], "{\"proof\":\"robin\",\"user\":\"robin\"}", 401);

		if (no_proof == NULL)
			no_proof = g_strdup(a);
		g_assert_cmpstr(a, ==, no_proof);
		g_assert_cmpstr(b, ==, no_proof);
		g_assert_cmpstr(c, ==, no_proof);
		g_assert_cmpstr(d, ==, no_proof);
		g_assert_cmpstr(e, ==, no_proof);
	}
	g_assert_cmpint(N("SELECT count(*) FROM request"), ==, 0);
	g_assert_cmpuint(axis_test_plex_count(fx->r->fa->api, "/search/film"), ==, 0);

	/* Each asks for a movie. */
	sams = ask_movie(fx, sam, orchard, 200);
	robins = ask_movie(fx, robin, ledger, 200);
	{
		g_autoptr(JsonObject) a = object_of(sams);
		g_autoptr(JsonObject) b = object_of(robins);

		g_assert_cmpstr(json_object_get_string_member(a, "outcome"), ==, "made");
		sam_request = g_strdup(json_object_get_string_member(json_object_get_object_member(a, "request"), "id"));
		robin_request = g_strdup(json_object_get_string_member(json_object_get_object_member(b, "request"), "id"));
	}
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE via = 'portal' AND requested_by = %" G_GINT64_FORMAT,
		fx->r->sam), ==, 1);

	/* A member that names sam is refused; without it the answer is robin's
	 * requests and no other. */
	{
		g_autofree gchar *naming = g_strdup_printf("{\"proof\":\"%s\",\"requester\":\"sam\"}", robin);
		g_autofree gchar *by_id = g_strdup_printf("{\"proof\":\"%s\",\"user_id\":%" G_GINT64_FORMAT "}", robin,
			fx->r->sam);
		g_autofree gchar *plain = proof_body(robin);
		g_autofree gchar *list = NULL;
		g_autoptr(JsonObject) object = NULL;
		JsonArray *requests;

		g_free(expect(fx, "requests", naming, 422));
		g_free(expect(fx, "requests", by_id, 422));
		list = expect(fx, "requests", plain, 200);
		object = object_of(list);
		requests = json_object_get_array_member(object, "requests");
		g_assert_cmpuint(json_array_get_length(requests), ==, 1);
		g_assert_cmpstr(json_object_get_string_member(json_array_get_object_element(requests, 0), "id"), ==,
			robin_request);
		assert_lacks(list, sam_request);
		assert_lacks(list, "Lantern Orchard");
	}

	/* Another person's request is one that does not exist: the very answer
	 * of an identifier that was never issued, and it is unchanged. */
	{
		g_autofree gchar *anothers = g_strdup_printf("{\"proof\":\"%s\",\"request\":\"%s\"}", robin, sam_request);
		g_autofree gchar *never = g_strdup_printf("{\"proof\":\"%s\",\"request\":\"%s\"}", robin,
			"AAAAAAAAAAAAAAAAAAAAAA");
		g_autofree gchar *a = expect(fx, "withdraw", anothers, 404);

		unknown = expect(fx, "withdraw", never, 404);
		g_assert_cmpstr(a, ==, unknown);
		g_assert_cmpint(N("SELECT count(*) FROM request WHERE public_id = '%s' AND decision = 'waiting'", sam_request),
			==, 1);
	}
	/* A follower does not withdraw it either: only who made it. */
	{
		g_autofree gchar *follow = ask_movie(fx, robin, orchard, 200);
		g_autofree gchar *anothers = g_strdup_printf("{\"proof\":\"%s\",\"request\":\"%s\"}", robin, sam_request);
		g_autofree gchar *a = NULL;

		assert_holds(follow, "\"outcome\":\"followed\"");
		a = expect(fx, "withdraw", anothers, 404);
		g_assert_cmpstr(a, ==, unknown);
		g_assert_cmpint(N("SELECT count(*) FROM request WHERE public_id = '%s' AND decision = 'waiting'", sam_request),
			==, 1);
	}
	/* Their own they withdraw, once. */
	{
		g_autofree gchar *own = g_strdup_printf("{\"proof\":\"%s\",\"request\":\"%s\"}", robin, robin_request);

		g_free(expect(fx, "withdraw", own, 200));
		g_free(expect(fx, "withdraw", own, 409));
		g_assert_cmpint(N("SELECT count(*) FROM request WHERE public_id = '%s' AND decision = 'withdrawn'",
			robin_request), ==, 1);
	}

	/* Logout: the proof is none from the next request, and only that one. */
	{
		g_autofree gchar *body = proof_body(robin);
		g_autofree gchar *other = proof_body(sam);
		g_autofree gchar *after = NULL;

		g_free(expect(fx, "logout", body, 200));
		after = expect(fx, "whoami", body, 401);
		g_assert_cmpstr(after, ==, no_proof);
		g_free(expect(fx, "logout", body, 401));
		g_free(expect(fx, "whoami", other, 200));
	}
}

/* Scenarios: Disabled at once; A password or role change ends proofs; Ended
 * by an administrator; A role change ends sessions; The last administrator;
 * Created by an administrator; Password rules for a requester. */
static void
test_account_changes(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *admin = engine_session(fx, "root", ADMIN_PASSWORD);
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	g_autofree gchar *robin2 = login(fx, "robin", ROBIN_PASSWORD);
	g_autofree gchar *sam = login(fx, "sam", SAM_PASSWORD);
	g_autofree gchar *tess = login(fx, "tess", OTHER_PASSWORD);
	g_autofree gchar *vic = login(fx, "vic", OTHER_PASSWORD);
	g_autofree gchar *robin_body = proof_body(robin);
	g_autofree gchar *robin2_body = proof_body(robin2);
	g_autofree gchar *sam_body = proof_body(sam);
	g_autofree gchar *tess_body = proof_body(tess);
	g_autofree gchar *vic_body = proof_body(vic);
	g_autofree gchar *path = NULL;
	AxisTestReply reply;

	/* The Users page lists a requester's portal sessions, and ends them. */
	reply = axis_test_web_request(fx->session, fx->port, "GET", "/admin/users", admin, NULL, NULL);
	assert_status(&reply, 200);
	assert_holds(reply.body, "End 2 portal sessions");
	assert_holds(reply.body, "Requester");
	axis_test_reply_clear(&reply);
	path = g_strdup_printf("/admin/users/%" G_GINT64_FORMAT "/portal-sessions/end", fx->r->robin);
	reply = admin_post(fx, admin, "/admin/users", path, "");
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	g_free(expect(fx, "whoami", robin_body, 401));
	g_free(expect(fx, "whoami", robin2_body, 401));
	g_free(expect(fx, "whoami", sam_body, 200));
	axis_web_auth_wait_writes(fx->auth);
	g_assert_cmpint(N("SELECT count(*) FROM web_session WHERE user_id = %" G_GINT64_FORMAT, fx->r->robin), ==, 0);

	/* Disabled: refused in the very next request, and no login either. */
	g_free(path);
	path = g_strdup_printf("/admin/users/%" G_GINT64_FORMAT "/disable", fx->r->sam);
	reply = admin_post(fx, admin, "/admin/users", path, "");
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	g_free(expect(fx, "whoami", sam_body, 401));
	{
		gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);

		g_free(ask_movie(fx, sam, orchard, 401));
		g_assert_cmpint(N("SELECT count(*) FROM request"), ==, 0);
	}
	{
		g_autofree gchar *body = login_body("sam", SAM_PASSWORD, "198.51.100.21");

		g_free(expect(fx, "login", body, 401));
	}

	/* A password change ends every proof issued before. */
	g_free(path);
	path = g_strdup_printf("/admin/users/%" G_GINT64_FORMAT "/password", fx->tess);
	reply = admin_post(fx, admin, "/admin/users", path, "password=a-new-made-up-password"
		"&password_confirm=a-new-made-up-password");
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	g_free(expect(fx, "whoami", tess_body, 401));
	{
		g_autofree gchar *fresh = login(fx, "tess", "a-new-made-up-password");
		g_autofree gchar *body = proof_body(fresh);

		g_free(expect(fx, "whoami", body, 200));
	}
	/* The rules of a requester's password hold there too. */
	reply = admin_post(fx, admin, "/admin/users", path, "password=elevenchars");
	assert_status(&reply, 400);
	assert_holds(reply.body, "at least 12 characters");
	axis_test_reply_clear(&reply);
	reply = admin_post(fx, admin, "/admin/users", path, "password=xx-Tess-is-in-it");
	assert_status(&reply, 400);
	assert_holds(reply.body, "must not contain the username");
	axis_test_reply_clear(&reply);

	/* A role change ends them too: vic becomes an ordinary user.  The
	 * password vic typed into the portal opens nothing else: the change
	 * needs a new one, held to the rule of the new role, and not the old. */
	g_free(path);
	path = g_strdup_printf("/admin/users/%" G_GINT64_FORMAT "/role", fx->vic);
	reply = axis_test_web_request(fx->session, fx->port, "GET", "/admin/users", admin, NULL, NULL);
	assert_status(&reply, 200);
	{
		g_autofree gchar *field = g_strdup_printf("id=\"role-password-%" G_GINT64_FORMAT "\"", fx->vic);
		/* And the way to what vic may ask for, on the row. */
		g_autofree gchar *limits = g_strdup_printf("href=\"/requests/people#person-%" G_GINT64_FORMAT "\"", fx->vic);

		assert_holds(reply.body, field);
		assert_holds(reply.body, limits);
	}
	axis_test_reply_clear(&reply);
	{
		static const gchar *const refused[] = {
			"role=user", "role=user&password=", "role=user&password=short", "role=admin",
			"role=user&password=" OTHER_PASSWORD "&password_confirm=" OTHER_PASSWORD,
			/* Typed twice, as on the New account form: once, or two that
			 * differ, is refused. */
			"role=user&password=a-new-password-of-vics",
			"role=user&password=a-new-password-of-vics&password_confirm=a-new-password-of-vicz", NULL
		};
		guint i;

		for (i = 0; refused[i] != NULL; i++) {
			reply = admin_post(fx, admin, "/admin/users", path, refused[i]);
			assert_status(&reply, 400);
			axis_test_reply_clear(&reply);
		}
		g_assert_cmpint(N("SELECT count(*) FROM app_user WHERE id = %" G_GINT64_FORMAT " AND role = 'requester'",
			fx->vic), ==, 1);
		g_free(expect(fx, "whoami", vic_body, 200));
	}
	reply = admin_post(fx, admin, "/admin/users", path, "role=user&password=a-new-password-of-vics"
		"&password_confirm=a-new-password-of-vics");
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	g_free(expect(fx, "whoami", vic_body, 401));
	{
		g_autofree gchar *body = login_body("vic", OTHER_PASSWORD, "198.51.100.22");
		g_autofree gchar *as_user = NULL;

		/* No longer a requester: no login here.  At the engine's own login
		 * the password the portal saw fails, and the new one opens. */
		g_free(expect(fx, "login", body, 401));
		reply = engine_login(fx, "vic", OTHER_PASSWORD);
		assert_status(&reply, 401);
		axis_test_reply_clear(&reply);
		as_user = engine_session(fx, "vic", "a-new-password-of-vics");
		g_assert_nonnull(as_user);
		g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*role changed: user=vic role=user (with a new "
			"password)*"), ==, 1);
	}

	/* And the other way: uma, logged in at the engine, is made a requester.
	 * Her session ends at once, and the engine's login refuses her. */
	{
		g_autofree gchar *uma = engine_session(fx, "uma", USER_PASSWORD);
		g_autofree gchar *wrong_body = NULL;

		reply = axis_test_web_request(fx->session, fx->port, "GET", "/requests", uma, NULL, NULL);
		assert_status(&reply, 200);
		axis_test_reply_clear(&reply);
		g_free(path);
		path = g_strdup_printf("/admin/users/%" G_GINT64_FORMAT "/role", fx->uma);
		reply = admin_post(fx, admin, "/admin/users", path, "role=requester");
		assert_status(&reply, 303);
		axis_test_reply_clear(&reply);
		reply = axis_test_web_request(fx->session, fx->port, "GET", "/requests", uma, NULL, NULL);
		assert_status(&reply, 303);
		g_assert_true(g_str_has_prefix(axis_test_reply_header(&reply, "Location"), "/login"));
		axis_test_reply_clear(&reply);
		/* Scenario: A requester at the engine's login.  The right password:
		 * the status and the message of a wrong one, and no session. */
		reply = engine_login(fx, "uma", "not-her-password-at-all");
		assert_status(&reply, 401);
		wrong_body = g_strdup(strstr(reply.body, "The username or password is incorrect."));
		g_assert_nonnull(wrong_body);
		axis_test_reply_clear(&reply);
		reply = engine_login(fx, "uma", USER_PASSWORD);
		assert_status(&reply, 401);
		assert_holds(reply.body, "The username or password is incorrect.");
		assert_lacks(reply.body, "equester");
		{
			g_autofree gchar *set = cookies_after(&reply);

			assert_lacks(set, "axis_session");
		}
		axis_test_reply_clear(&reply);
		axis_web_auth_wait_writes(fx->auth);
		g_assert_cmpint(N("SELECT count(*) FROM web_session WHERE user_id = %" G_GINT64_FORMAT, fx->uma), ==, 0);
		g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*login failed: user=uma*a requester*"), ==, 1);
	}

	/* The last administrator cannot be made a requester. */
	g_free(path);
	path = g_strdup_printf("/admin/users/%" G_GINT64_FORMAT "/role", fx->r->admin);
	reply = admin_post(fx, admin, "/admin/users", path, "role=requester");
	assert_status(&reply, 409);
	assert_holds(reply.body, "only enabled administrator");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM app_user WHERE username = 'root' AND role = 'admin'"), ==, 1);

	/* Created by an administrator: a requester, with both switches off; and
	 * the password's rules. */
	reply = admin_post(fx, admin, "/admin/users", "/admin/users", "username=quill&password=elevenchars&role=requester");
	assert_status(&reply, 400);
	assert_holds(reply.body, "at least 12 characters");
	axis_test_reply_clear(&reply);
	reply = admin_post(fx, admin, "/admin/users", "/admin/users",
		"username=quill&password=my-QUILL-password&role=requester");
	assert_status(&reply, 400);
	assert_holds(reply.body, "must not contain the username");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM app_user WHERE username = 'quill'"), ==, 0);
	/* (Eleven characters are enough for an account of the engine's own.) */
	reply = admin_post(fx, admin, "/admin/users", "/admin/users", "username=wren&password=elevenchars&password_confirm=elevenchars&role=user");
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	reply = admin_post(fx, admin, "/admin/users", "/admin/users",
		"username=quill&password=a-made-up-pass-of-quality&password_confirm=a-made-up-pass-of-quality"
		"&role=requester");
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM app_user WHERE username = 'quill' AND role = 'requester'"
		" AND NOT request_auto_movies AND NOT request_auto_series AND NOT disabled"), ==, 1);
	{
		g_autofree gchar *proof = login(fx, "quill", "a-made-up-pass-of-quality");
		g_autofree gchar *body = proof_body(proof);

		g_free(expect(fx, "whoami", body, 200));
	}
}

/* Scenario: No session for a requester (every route of the main listener):
 * a session row of the engine's interface written from outside for an
 * account whose role is requester is no session on any route. */
static void
test_no_session_for_requester(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) routes = axis_web_list_routes(fx->web);
	g_autofree gchar *cookie = g_strconcat("axis_session=", fx->outside, NULL);
	g_autofree gchar *hash = axis_token_hash(fx->outside);
	g_autofree gchar *as_proof = proof_body(fx->outside);
	AxisTestReply reply;
	guint i;

	/* The daemon read the row at its start (it is of an enabled account,
	 * under its epoch) and holds the session in memory; the purge of rows
	 * that can no longer be used has deleted it from the database since. */
	g_assert_cmpuint(axis_web_auth_count_held_sessions(fx->auth, fx->r->robin), ==, 1);
	axis_web_auth_wait_writes(fx->auth);
	g_assert_cmpint(N("SELECT count(*) FROM web_session WHERE token_hash = '%s'", hash), ==, 0);
	for (i = 0; i < routes->len; i++) {
		g_auto(GStrv) parts = g_strsplit(g_ptr_array_index(routes, i), " ", 3);
		gboolean public_route = g_strv_length(parts) == 3;
		g_autofree gchar *path = path_of(parts[public_route ? 2 : 1]);
		gboolean has_body = strcmp(parts[0], "GET") != 0 && strcmp(parts[0], "HEAD") != 0;
		AxisTestReply plain;

		plain = axis_test_web_request(fx->session, fx->port, parts[0], path, NULL, NULL, has_body ? "a=b" : NULL);
		reply = axis_test_web_request(fx->session, fx->port, parts[0], path, cookie, NULL, has_body ? "a=b" : NULL);
		if (reply.status != plain.status ||
		    g_strcmp0(axis_test_reply_header(&reply, "Location"), axis_test_reply_header(&plain, "Location")) != 0)
			g_error("%s %s answers a requester's session with %u and no session with %u", parts[0], path, reply.status,
				plain.status);
		if (!public_route && reply.status >= 200 && reply.status < 300)
			g_error("%s %s opened to a requester's session (%u)", parts[0], path, reply.status);
		assert_lacks(reply.body, "robin");
		axis_test_reply_clear(&plain);
		axis_test_reply_clear(&reply);
	}
	/* Presented once, it was ended. */
	g_assert_cmpuint(axis_web_auth_count_held_sessions(fx->auth, fx->r->robin), ==, 0);
	/* Nor is it a proof: it is of the other kind. */
	g_free(expect(fx, "whoami", as_proof, 401));
}

/* ── Answers ────────────────────────────────────────────────────── */

#define TITLE_MEMBERS   "has_poster,id,kind,name,overview,state,year"
#define REQUEST_MEMBERS "asked_at,changed_at,id,kind,mine,name,seasons,state,title,year"

/* Scenarios: A search; Asked once; A search result's members; Nothing of
 * the library's inner workings; Who asked follows the setting; Too long;
 * Browse asks nobody; A poster by title; Not held; and the adult filter. */
static void
test_answers(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	g_autofree gchar *sam = login(fx, "sam", SAM_PASSWORD);
	g_autofree gchar *search = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"lantern orchard\",\"kind\":\"movie\"}",
		robin);
	g_autofree gchar *search_sam = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"Lantern  ORCHARD\","
		"\"kind\":\"movie\"}", sam);
	g_autofree gchar *found = NULL;
	g_autofree gchar *everything = NULL;
	gint64 orchard;
	gint64 ledger;
	gint64 harbour;
	gint64 annex;
	gint64 marked_root;
	guint i;

	/* A library with names no answer may hold. */
	marked_root = axis_test_library_add_root(fx->r->t, fx->r->volume_id, fx->r->disk, FOLDER_MARK, AXIS_MEDIA_MOVIES);
	N("UPDATE quality_profile SET name = '" PROFILE_MARK "' WHERE id = %" G_GINT64_FORMAT " RETURNING id",
		fx->r->profile_id);

	/* The provider is asked once, and each result carries its state. */
	found = expect(fx, "search", search, 200);
	g_assert_cmpuint(axis_test_plex_count(fx->r->fa->api, "/search/film"), ==, 1);
	g_assert_cmpuint(axis_test_plex_count(fx->r->fa->api, "/search/series"), ==, 0);
	orchard = N("SELECT id FROM meta_title WHERE provider_id = '" AXIS_TEST_REQUESTS_ORCHARD "'");
	ledger = N("SELECT id FROM meta_title WHERE provider_id = '" AXIS_TEST_REQUESTS_LEDGER "'");
	annex = N("SELECT id FROM meta_title WHERE provider_id = '" AXIS_TEST_REQUESTS_ANNEX "'");
	{
		g_autoptr(JsonObject) object = object_of(found);
		g_autofree gchar *members = members_of(object);
		JsonArray *titles = json_object_get_array_member(object, "titles");

		g_assert_cmpstr(members, ==, "more,page,stale,titles");
		g_assert_false(json_object_get_boolean_member(object, "stale"));
		g_assert_cmpint(json_object_get_int_member(object, "page"), ==, 1);
		/* Four: the one marked as adult is not among them. */
		g_assert_cmpuint(json_array_get_length(titles), ==, 4);
		for (i = 0; i < json_array_get_length(titles); i++) {
			JsonObject *title = json_array_get_object_element(titles, i);
			g_autofree gchar *each = members_of(title);

			g_assert_cmpstr(each, ==, TITLE_MEMBERS);
			g_assert_cmpstr(json_object_get_string_member(title, "state"), ==, "open");
			g_assert_cmpstr(json_object_get_string_member(title, "kind"), ==, "movie");
			g_assert_cmpint(json_object_get_int_member(title, "id"), !=, annex);
			g_assert_false(json_object_get_boolean_member(title, "has_poster"));
		}
		g_assert_cmpstr(json_object_get_string_member(json_array_get_object_element(titles, 0), "name"), ==,
			"The Lantern Orchard");
	}
	assert_lacks(found, "Velvet Annex");
	/* Provider text is never markup, however it is read. */
	assert_lacks(found, "<b>");
	assert_holds(found, "\\u003cb\\u003elanterns");
	g_assert_cmpint(N("SELECT adult::integer FROM meta_title WHERE id = %" G_GINT64_FORMAT, annex), ==, 1);

	/* The same search, five times, by two people: asked once. */
	for (i = 0; i < 2; i++) {
		g_free(expect(fx, "search", search, 200));
		g_free(expect(fx, "search", search_sam, 200));
	}
	g_assert_cmpuint(axis_test_plex_count(fx->r->fa->api, "/search/film"), ==, 1);

	/* Too long, a control character, nothing to look for: refused, and the
	 * provider is not asked. */
	{
		g_autofree gchar *long_query = g_strnfill(101, 'q');
		g_autofree gchar *exact = g_strnfill(100, 'q');
		g_autofree gchar *a = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"%s\",\"kind\":\"movie\"}", robin, long_query);
		g_autofree gchar *b = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"orchard\\u0007\",\"kind\":\"movie\"}",
			robin);
		g_autofree gchar *c = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"or\\nchard\",\"kind\":\"movie\"}", robin);
		g_autofree gchar *d = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"   \",\"kind\":\"movie\"}", robin);
		g_autofree gchar *e = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"%s\",\"kind\":\"movie\"}", robin, exact);
		/* A page the engine's search does not ask for: refused by the reader,
		 * before the search budgets count it, and for what it is. */
		g_autofree gchar *third = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"orchard\",\"kind\":\"movie\","
			"\"page\":3}", robin);
		g_autofree gchar *second_page = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"orchard\",\"kind\":\"movie\","
			"\"page\":2}", robin);
		g_autofree gchar *refused = NULL;
		guint asked = axis_test_plex_count(fx->r->fa->api, "/search/film");

		g_free(expect(fx, "search", a, 422));
		g_free(expect(fx, "search", b, 422));
		g_free(expect(fx, "search", c, 422));
		g_free(expect(fx, "search", d, 422));
		refused = expect(fx, "search", third, 422);
		assert_holds(refused, "two pages at most");
		g_assert_cmpuint(axis_test_plex_count(fx->r->fa->api, "/search/film"), ==, asked);
		g_free(expect(fx, "search", second_page, 200));
		asked = axis_test_plex_count(fx->r->fa->api, "/search/film");
		g_free(expect(fx, "search", e, 200));
		g_assert_cmpuint(axis_test_plex_count(fx->r->fa->api, "/search/film"), ==, asked + 1);
	}

	/* Browse answers from what is stored and asks nobody.  (The fixture's
	 * provider offers no list, so the answer holds no title: the adult
	 * filter and the members of a title are not seen through browse here.) */
	{
		g_autofree gchar *browse = g_strdup_printf("{\"proof\":\"%s\",\"list\":\"popular\",\"kind\":\"movie\"}", robin);
		g_autofree gchar *recommended = g_strdup_printf("{\"proof\":\"%s\",\"list\":\"recommended\","
			"\"kind\":\"movie\"}", robin);
		g_autofree gchar *nonsense = g_strdup_printf("{\"proof\":\"%s\",\"list\":\"everything\",\"kind\":\"movie\"}",
			robin);
		g_autofree gchar *released = g_strdup_printf("{\"proof\":\"%s\",\"list\":\"released\",\"kind\":\"series\"}",
			robin);
		guint asked = axis_test_plex_n_requests(fx->r->fa->api);
		g_autofree gchar *listed = expect(fx, "browse", browse, 200);
		g_autoptr(JsonObject) object = object_of(listed);
		g_autofree gchar *members = members_of(object);
		g_autofree gchar *none = NULL;
		g_autoptr(JsonObject) empty = NULL;

		g_assert_cmpstr(members, ==, "more,page,titles");
		g_free(expect(fx, "browse", recommended, 422));
		g_free(expect(fx, "browse", nonsense, 422));
		/* (released-list) Released is a list's name; of series it holds
		 * nothing. */
		none = expect(fx, "browse", released, 200);
		empty = object_of(none);
		g_assert_cmpuint(json_array_get_length(json_object_get_array_member(empty, "titles")), ==, 0);
		g_assert_false(json_object_get_boolean_member(empty, "more"));
		g_assert_cmpuint(axis_test_plex_n_requests(fx->r->fa->api), ==, asked);
	}

	/* (discover-language) The viewer's languages: optional (a portal of
	 * before sends none and the lists are unfiltered), and when given, one to
	 * five codes of two or three lower-case letters, each once; a body that
	 * breaks that is refused whole, as a member the operation does not define
	 * is. */
	{
		static const gchar *const good[] = {
			"[\"en\"]", "[\"en\",\"fr\",\"fil\"]", "[\"aa\",\"bb\",\"cc\",\"dd\",\"ee\"]", NULL
		};
		static const gchar *const bad[] = {
			"[]", "[\"EN\"]", "[\"e\"]", "[\"engl\"]", "[\"en\",\"en\"]", "[\"e1\"]", "[\"\"]", "\"en\"", "7",
			"null", "{}", "[1]", "[[\"en\"]]", "[\"aa\",\"bb\",\"cc\",\"dd\",\"ee\",\"ff\"]", "[\"en\",\"fr\"",
			"[\"en\\u0000\"]", "[\"en\\n\"]", NULL
		};
		guint i;

		for (i = 0; good[i] != NULL; i++) {
			g_autofree gchar *body = g_strdup_printf("{\"proof\":\"%s\",\"list\":\"popular\",\"kind\":\"movie\","
				"\"languages\":%s}", robin, good[i]);
			g_autofree gchar *answer = expect(fx, "browse", body, 200);
			g_autoptr(JsonObject) object = object_of(answer);
			g_autofree gchar *members = members_of(object);

			g_assert_cmpstr(members, ==, "more,page,titles");
		}
		for (i = 0; bad[i] != NULL; i++) {
			g_autofree gchar *body = g_strdup_printf("{\"proof\":\"%s\",\"list\":\"popular\",\"kind\":\"movie\","
				"\"languages\":%s}", robin, bad[i]);

			g_free(expect(fx, "browse", body, 422));
		}
		/* Twice, and on an operation that has none. */
		{
			g_autofree gchar *twice = g_strdup_printf("{\"proof\":\"%s\",\"list\":\"popular\",\"kind\":\"movie\","
				"\"languages\":[\"en\"],\"languages\":[\"fr\"]}", robin);
			g_autofree gchar *search = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"lantern\","
				"\"languages\":[\"en\"]}", robin);

			g_free(expect(fx, "browse", twice, 422));
			g_free(expect(fx, "search", search, 422));
		}
	}

	/* A title, and a series with its seasons. */
	harbour = series(fx, AXIS_TEST_REQUESTS_HARBOUR);
	{
		g_autofree gchar *one = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT "}", robin, harbour);
		g_autofree gchar *shown = expect(fx, "title", one, 200);
		g_autoptr(JsonObject) object = object_of(shown);
		g_autofree gchar *members = members_of(object);
		JsonObject *title = json_object_get_object_member(object, "title");
		g_autofree gchar *of_title = members_of(title);
		JsonArray *seasons = json_object_get_array_member(title, "seasons");

		g_assert_cmpstr(members, ==, "title");
		g_assert_cmpstr(of_title, ==, "has_poster,id,kind,name,overview,seasons,state,year");
		g_assert_cmpuint(json_array_get_length(seasons), ==, 4);
		for (i = 0; i < json_array_get_length(seasons); i++) {
			g_autofree gchar *each = members_of(json_array_get_object_element(seasons, i));

			g_assert_cmpstr(each, ==, "aired,episodes,number,state");
		}
		g_assert_cmpint(json_object_get_int_member(json_array_get_object_element(seasons, 1), "episodes"), ==, 2);
	}
	/* A title its provider marks as adult is one that does not exist: the
	 * answer of a number never given, for the title and for its poster. */
	{
		g_autofree gchar *marked = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT "}", robin, annex);
		g_autofree gchar *never = g_strdup_printf("{\"proof\":\"%s\",\"id\":987654}", robin);
		g_autofree gchar *a = expect(fx, "title", marked, 404);
		g_autofree gchar *b = expect(fx, "title", never, 404);
		g_autofree gchar *c = expect(fx, "art", marked, 404);
		g_autofree gchar *d = expect(fx, "art", never, 404);
		g_autofree gchar *e = ask_movie(fx, robin, annex, 404);
		g_autofree gchar *f = ask_movie(fx, robin, 987654, 404);
		/* Asked for as the other kind, the number says no more: not "the
		 * title is not a series". */
		g_autofree gchar *as_series = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT ",\"kind\":\"series\","
			"\"seasons\":\"all\"}", robin, annex);
		g_autofree gchar *never_series = g_strdup_printf("{\"proof\":\"%s\",\"id\":987654,\"kind\":\"series\","
			"\"seasons\":[1]}", robin);
		g_autofree gchar *g = expect(fx, "request", as_series, 404);
		g_autofree gchar *h = expect(fx, "request", never_series, 404);
		g_autofree gchar *k = NULL;

		g_assert_cmpstr(a, ==, b);
		g_assert_cmpstr(c, ==, d);
		g_assert_cmpstr(e, ==, f);
		g_assert_cmpstr(g, ==, f);
		g_assert_cmpstr(h, ==, f);
		/* Nor whether it is closed to requests: not "closed". */
		N("INSERT INTO request_closed_title (title_id, kind, closed_by) VALUES (%" G_GINT64_FORMAT ", 'movie', 'root')"
			" RETURNING title_id", annex);
		k = ask_movie(fx, robin, annex, 404);
		g_assert_cmpstr(k, ==, f);
		g_free(expect(fx, "request", as_series, 404));
		N("DELETE FROM request_closed_title WHERE title_id = %" G_GINT64_FORMAT " RETURNING title_id", annex);
		g_assert_cmpint(N("SELECT count(*) FROM request"), ==, 0);
	}

	/* A poster: `art` alone fetches nothing, so it is not held; an answer
	 * that shows the title has the daemon fetch it from the title's
	 * provider, once, and it is held from then on. */
	{
		g_autofree gchar *art = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT "}", robin, orchard);
		g_autofree gchar *one = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT "}", robin, orchard);
		g_autofree gchar *hash = NULL;
		guint fetched = axis_test_plex_n_requests(fx->r->fa->images);
		AxisTestReply reply;

		N("UPDATE meta_title SET poster_ref = '/p101.png' WHERE id = %" G_GINT64_FORMAT " RETURNING id", orchard);
		g_free(expect(fx, "art", art, 404));
		axis_test_pump_for(200);
		g_assert_cmpuint(axis_test_plex_n_requests(fx->r->fa->images), ==, fetched);
		{
			g_autofree gchar *shown = expect(fx, "title", one, 200);

			assert_holds(shown, "\"has_poster\":true");
		}
		g_assert_cmpuint(axis_test_plex_n_requests(fx->r->fa->images), ==, fetched + 1);
		hash = axis_meta_artwork_find(fx->r->meta, "fixture", "/p101.png", AXIS_META_ART_POSTER_SMALL, FALSE);
		g_assert_nonnull(hash);
		reply = call(fx, "art", art);
		assert_status(&reply, 200);
		g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Type"), ==, "image/png");
		g_assert_cmpuint(reply.length, >, 8);
		g_assert_cmpint(memcmp(reply.body, "\x89PNG", 4), ==, 0);
		g_assert_null(axis_test_reply_header(&reply, "Set-Cookie"));
		axis_test_reply_clear(&reply);
		{
			g_autofree gchar *shown = expect(fx, "title", one, 200);

			assert_holds(shown, "\"has_poster\":true");
			/* No address of the image, and no name of its file. */
			assert_lacks(shown, hash);
			assert_lacks(shown, "p101");
		}
	}

	/* A request, with files and a grab behind it, in a marked folder. */
	{
		g_autofree gchar *made = ask_movie(fx, sam, orchard, 200);
		g_autoptr(JsonObject) object = object_of(made);
		g_autofree gchar *members = members_of(object);
		g_autofree gchar *of_request = members_of(json_object_get_object_member(object, "request"));
		g_autofree gchar *id = g_strdup(json_object_get_string_member(json_object_get_object_member(object, "request"),
			"id"));
		gboolean added = FALSE;
		gint64 movie;

		g_assert_cmpstr(members, ==, "followed,left_out,movies,outcome,request,seasons");
		g_assert_cmpstr(of_request, ==, REQUEST_MEMBERS);
		g_assert_true(axis_requests_approve(fx->r->requests, id, "root", marked_root, fx->r->profile_id, &added, &error));
		g_assert_no_error(error);
		g_assert_true(added);
		movie = N("SELECT movie_id FROM request WHERE public_id = '%s'", id);
		axis_test_requests_movie_grab(fx->r, movie, NULL);
		axis_test_requests_movie_file(fx->r, movie);
	}
	{
		static const gint seasons[] = { 1, 2 };
		g_autofree gchar *body = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT ",\"kind\":\"series\","
			"\"seasons\":[%d,%d]}", robin, harbour, seasons[0], seasons[1]);
		g_autofree gchar *made = expect(fx, "request", body, 200);
		g_autoptr(JsonObject) object = object_of(made);
		g_autofree gchar *of_request = members_of(json_object_get_object_member(object, "request"));

		g_assert_cmpstr(of_request, ==, "asked_at,changed_at,have,id,kind,mine,name,of,seasons,state,title,year");
	}
	{
		g_autofree gchar *follow = ask_movie(fx, robin, orchard, 200);

		assert_holds(follow, "\"outcome\":\"available\"");
	}

	/* Every answer, read as text: none of the library's inner workings. */
	{
		g_autofree gchar *who = proof_body(sam);
		g_autofree gchar *one = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT "}", sam, orchard);
		g_autofree gchar *again = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"lantern orchard\",\"kind\":\"movie\"}",
			sam);
		g_autofree gchar *browse = g_strdup_printf("{\"proof\":\"%s\",\"list\":\"popular\",\"kind\":\"movie\"}", sam);
		g_autofree gchar *a = expect(fx, "requests", who, 200);
		g_autofree gchar *b = expect(fx, "title", one, 200);
		g_autofree gchar *c = expect(fx, "search", again, 200);
		g_autofree gchar *d = expect(fx, "browse", browse, 200);
		g_autofree gchar *e = expect(fx, "whoami", who, 200);
		g_autofree gchar *f = expect(fx, "hello", "{}", 200);
		static const gchar *const never[] = {
			FOLDER_MARK, PROFILE_MARK, "Made Up", "/tmp", "bluray", "fixture", "root_id", "profile", "version",
			"admin", "requester", "password", "epoch", NULL
		};
		g_autoptr(JsonObject) mine = object_of(a);
		g_autoptr(JsonObject) me = object_of(e);
		g_autofree gchar *of_me = members_of(me);
		JsonObject *first = json_array_get_object_element(json_object_get_array_member(mine, "requests"), 0);

		everything = g_strconcat(a, b, c, d, e, f, NULL);
		for (i = 0; never[i] != NULL; i++)
			assert_lacks(everything, never[i]);
		assert_lacks(everything, fx->r->disk);
		g_assert_cmpstr(json_object_get_string_member(first, "state"), ==, "available");
		g_assert_cmpstr(json_object_get_string_member(first, "mine"), ==, "made");
		assert_holds(b, "\"state\":\"available\"");
		assert_holds(c, "\"state\":\"available\"");
		g_assert_cmpstr(of_me, ==, "movies,name,seasons");
		{
			g_autofree gchar *allowance = members_of(json_object_get_object_member(me, "movies"));

			g_assert_cmpstr(allowance, ==, "left,limit,window_ends");
			g_assert_cmpint(json_object_get_int_member(json_object_get_object_member(me, "movies"), "limit"), ==, 5);
			g_assert_cmpint(json_object_get_int_member(json_object_get_object_member(me, "movies"), "left"), ==, 4);
		}
	}

	/* Who asked follows the setting: on, a title says who; off, no answer
	 * of any operation carries asked_by, or a name but the caller's own. */
	{
		g_autofree gchar *one = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT "}", sam, harbour);
		g_autofree gchar *mine = proof_body(sam);
		g_autofree gchar *look = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"harbour\",\"kind\":\"series\"}", sam);
		g_autofree gchar *on = expect(fx, "title", one, 200);
		g_autofree gchar *off = NULL;
		g_autofree gchar *off_search = NULL;
		g_autofree gchar *off_requests = NULL;
		g_autofree gchar *off_hello = NULL;
		g_autofree gchar *off_ask = NULL;

		assert_holds(on, "\"asked_by\":\"robin\"");
		/* An ordinary user's request, and an administrator's: the title says
		 * that it is requested, and never by whom.  Those names log in to
		 * the engine's interface. */
		{
			gint64 kiln = N("SELECT id FROM meta_title WHERE provider_id = '" AXIS_TEST_REQUESTS_KILN "'");
			const gint64 makers[] = { fx->uma, fx->r->admin };
			const gint64 titles[] = { ledger, kiln };
			guint m;

			for (m = 0; m < G_N_ELEMENTS(makers); m++) {
				g_autofree gchar *body = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT "}", sam,
					titles[m]);
				g_autofree gchar *shown = NULL;
				AxisRequestMade made;
				AxisRequestAsk ask;

				memset(&ask, 0, sizeof(ask));
				ask.user_id = makers[m];
				ask.title_id = titles[m];
				ask.kind = AXIS_REQUEST_MOVIE;
				g_assert_true(axis_requests_ask(fx->r->requests, &ask, &made, &error));
				g_assert_no_error(error);
				g_assert_cmpint(made.outcome, ==, AXIS_REQUEST_MADE);
				axis_request_made_clear(&made);
				shown = expect(fx, "title", body, 200);
				assert_lacks(shown, "asked_by");
				assert_lacks(shown, "uma");
				assert_lacks(shown, "root");
				g_assert_true(strstr(shown, "\"state\":\"requested\"") != NULL ||
					strstr(shown, "\"state\":\"approved\"") != NULL);
			}
		}
		g_assert_true(axis_settings_set(fx->r->settings, AXIS_REQUESTS_SETTING_SHOW_WHO, "false", &error));
		g_assert_no_error(error);
		off = expect(fx, "title", one, 200);
		off_search = expect(fx, "search", look, 200);
		off_requests = expect(fx, "requests", mine, 200);
		off_hello = expect(fx, "hello", "{}", 200);
		/* sam follows robin's request for the first season. */
		{
			g_autofree gchar *body = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT ",\"kind\":\"series\","
				"\"seasons\":\"first\"}", sam, harbour);

			off_ask = expect(fx, "request", body, 200);
			assert_holds(off_ask, "\"outcome\":\"followed\"");
			g_free(off_requests);
			off_requests = expect(fx, "requests", mine, 200);
			assert_holds(off_requests, "\"mine\":\"followed\"");
		}
		g_free(everything);
		everything = g_strconcat(off, off_search, off_requests, off_hello, off_ask, NULL);
		assert_lacks(everything, "asked_by");
		assert_lacks(everything, "robin");
		assert_holds(off_hello, "\"show_names\":false");
		assert_holds(off, "\"state\":\"requested\"");
	}
	(void)ledger;
}

/*
 * Scenario (home-release-date, issue 80): A movie that is not out says from
 * when Axis looks for it: "looks_from" and "looks_by", both or neither, on
 * the answer of `title` for a movie (never in a list) and on an approved
 * movie's request; a movie that is out carries neither.
 */
static void
test_not_out(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	gint64 almanac = film(fx, AXIS_TEST_REQUESTS_ALMANAC);
	g_autofree gchar *one = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT "}", robin, almanac);
	g_autofree gchar *look = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"low tide almanac\",\"kind\":\"movie\"}",
		robin);
	g_autofree gchar *mine = proof_body(robin);
	g_autofree gchar *id = NULL;

	/* Out: neither member. */
	{
		g_autofree gchar *shown = expect(fx, "title", one, 200);

		assert_lacks(shown, "looks_");
	}
	/* Not out, not had: by the "Search from" a new movie gets. */
	N("UPDATE meta_title SET release_date = '2031-02-20', home_release_date = '2031-03-04', status = 'upcoming'"
		" WHERE id = %" G_GINT64_FORMAT " RETURNING id", almanac);
	{
		g_autofree gchar *shown = expect(fx, "title", one, 200);
		g_autoptr(JsonObject) object = object_of(shown);
		JsonObject *title = json_object_get_object_member(object, "title");
		g_autofree gchar *of_title = members_of(title);
		g_autofree gchar *listed = expect(fx, "search", look, 200);

		g_assert_cmpstr(of_title, ==, "has_poster,id,kind,looks_by,looks_from,name,overview,state,year");
		g_assert_cmpstr(json_object_get_string_member(title, "looks_from"), ==, "2031-03-04");
		g_assert_cmpstr(json_object_get_string_member(title, "looks_by"), ==, "home");
		/* A list never carries them. */
		assert_lacks(listed, "looks_");
	}
	N("UPDATE meta_title SET home_release_date = NULL WHERE id = %" G_GINT64_FORMAT " RETURNING id", almanac);
	{
		g_autofree gchar *shown = expect(fx, "title", one, 200);

		assert_holds(shown, "\"looks_from\":\"2031-05-21\",\"looks_by\":\"cinema\"");
	}
	N("UPDATE meta_title SET release_date = NULL WHERE id = %" G_GINT64_FORMAT " RETURNING id", almanac);
	{
		g_autofree gchar *shown = expect(fx, "title", one, 200);

		assert_holds(shown, "\"looks_from\":\"\",\"looks_by\":\"none\"");
	}

	/* Asked for and approved: the request says it too. */
	{
		g_autofree gchar *made = ask_movie(fx, robin, almanac, 200);
		g_autoptr(JsonObject) object = object_of(made);
		gboolean added = FALSE;

		id = g_strdup(json_object_get_string_member(json_object_get_object_member(object, "request"), "id"));
		/* Waiting: neither. */
		assert_lacks(made, "looks_");
		g_assert_true(axis_requests_approve(fx->r->requests, id, "root", fx->r->films_root, fx->r->profile_id, &added,
			&error));
		g_assert_no_error(error);
	}
	N("UPDATE meta_title SET release_date = '2031-02-20', home_release_date = '2031-03-04', status = 'upcoming'"
		" WHERE id = %" G_GINT64_FORMAT " RETURNING id", almanac);
	{
		g_autofree gchar *listed = expect(fx, "requests", mine, 200);
		g_autoptr(JsonObject) object = object_of(listed);
		JsonArray *requests = json_object_get_array_member(object, "requests");
		JsonObject *first = json_array_get_object_element(requests, 0);
		g_autofree gchar *of_request = members_of(first);

		g_assert_cmpstr(json_object_get_string_member(first, "state"), ==, "approved");
		g_assert_cmpstr(of_request, ==, "asked_at,changed_at,id,kind,looks_by,looks_from,mine,name,seasons,state,title,"
			"year");
		g_assert_cmpstr(json_object_get_string_member(first, "looks_from"), ==, "2031-03-04");
		g_assert_cmpstr(json_object_get_string_member(first, "looks_by"), ==, "home");
	}
	/* "In cinemas" for this movie: from its release date. */
	N("UPDATE movie SET min_availability = 'in_cinemas' WHERE title_id = %" G_GINT64_FORMAT " RETURNING id", almanac);
	{
		g_autofree gchar *listed = expect(fx, "requests", mine, 200);
		g_autofree gchar *shown = expect(fx, "title", one, 200);

		assert_holds(listed, "\"looks_from\":\"2031-02-20\",\"looks_by\":\"release\"");
		assert_holds(shown, "\"looks_from\":\"2031-02-20\",\"looks_by\":\"release\"");
	}
	/* Out again: neither, anywhere. */
	N("UPDATE meta_title SET release_date = '2017-03-01', status = 'released' WHERE id = %" G_GINT64_FORMAT
		" RETURNING id", almanac);
	{
		g_autofree gchar *listed = expect(fx, "requests", mine, 200);
		g_autofree gchar *shown = expect(fx, "title", one, 200);

		assert_lacks(listed, "looks_");
		assert_lacks(shown, "looks_");
	}
}

/* Scenario: The provider is unreachable. */
static void
test_search_stale(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	g_autofree gchar *first = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"paper kiln\",\"kind\":\"movie\"}", robin);
	g_autofree gchar *other = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"never asked before\",\"kind\":\"movie\"}",
		robin);
	g_autofree gchar *fresh = expect(fx, "search", first, 200);
	g_autofree gchar *saved = NULL;
	g_autofree gchar *none = NULL;
	g_autoptr(GBytes) empty = g_bytes_new_static("", 0);

	assert_holds(fresh, "\"stale\":false");
	/* The provider stops answering; what was kept in memory has ended, and
	 * the stored answer is old. */
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	axis_test_plex_route_full(fx->r->fa->api, "/search/film", 503, "text/plain", empty, NULL);
	axis_portal_api_set_time_offset(fx->api, (gint64)(AXIS_PORTAL_SEARCH_CACHE_S + 60) * G_USEC_PER_SEC);
	N("UPDATE meta_search SET fetched_at = now() - interval '40 days' RETURNING 1");
	saved = expect(fx, "search", first, 200);
	assert_holds(saved, "\"stale\":true");
	assert_holds(saved, "Paper Kiln");
	none = expect(fx, "search", other, 200);
	assert_holds(none, "\"stale\":true");
	assert_holds(none, "\"titles\":[]");
}

/* ── Limits ─────────────────────────────────────────────────────── */

/* Scenarios: Guessing one password; Reported addresses clear nothing; The
 * owner still gets in; An altered device value. */
static void
test_login_throttle(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *device = NULL;
	g_autofree gchar *sams_device = NULL;
	g_autofree gchar *proof = login_with(fx, "robin", ROBIN_PASSWORD, NULL, &device);
	g_autofree gchar *sam = login_with(fx, "sam", SAM_PASSWORD, NULL, &sams_device);
	g_autofree gchar *right = login_body("robin", ROBIN_PASSWORD, "203.0.113.5");
	g_autofree gchar *elsewhere = login_body("robin", ROBIN_PASSWORD, "203.0.113.200");
	g_autofree gchar *refused = NULL;
	guint hashes;
	guint i;

	g_assert_nonnull(device);
	g_assert_nonnull(sam);
	/* A stranger fails for robin until the name is delayed. */
	for (i = 0; i < 6; i++) {
		g_autofree gchar *wrong = login_body("robin", "a-wrong-password-of-a-stranger", "203.0.113.5");
		AxisTestReply reply = call(fx, "login", wrong);

		if (reply.status == 429) {
			axis_test_reply_clear(&reply);
			break;
		}
		assert_status(&reply, 401);
		axis_test_reply_clear(&reply);
	}
	/* Refused with a time to wait, even with the right password, before any
	 * password work. */
	hashes = axis_password_verify_count();
	{
		AxisTestReply reply = call(fx, "login", right);

		assert_status(&reply, 429);
		assert_api_reply(&reply);
		g_assert_nonnull(axis_test_reply_header(&reply, "Retry-After"));
		refused = g_strdup(reply.body);
		assert_holds(refused, "\"wait\":");
		axis_test_reply_clear(&reply);
	}
	/* Another reported address clears nothing. */
	{
		g_autofree gchar *again = expect(fx, "login", elsewhere, 429);

		assert_holds(again, "\"error\":\"throttled\"");
	}
	/* An altered device value, and another account's, change nothing. */
	{
		g_autofree gchar *altered = g_strdup(device);
		g_autofree gchar *a = NULL;
		g_autofree gchar *b = NULL;
		g_autofree gchar *c = NULL;

		altered[strlen(altered) - 1] = altered[strlen(altered) - 1] == 'A' ? 'B' : 'A';
		a = g_strdup_printf("{\"username\":\"robin\",\"password\":\"%s\",\"client_address\":\"203.0.113.5\","
			"\"user_agent\":\"t\",\"device\":\"%s\"}", ROBIN_PASSWORD, altered);
		b = g_strdup_printf("{\"username\":\"robin\",\"password\":\"%s\",\"client_address\":\"203.0.113.5\","
			"\"user_agent\":\"t\",\"device\":\"%s\"}", ROBIN_PASSWORD, sams_device);
		c = g_strdup_printf("{\"username\":\"robin\",\"password\":\"%s\",\"client_address\":\"203.0.113.5\","
			"\"user_agent\":\"t\",\"device\":\"1.0.1.AAAAAAAAAAAAAAAAAAAAAA.AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\"}",
			ROBIN_PASSWORD);
		g_free(expect(fx, "login", a, 429));
		g_free(expect(fx, "login", b, 429));
		g_free(expect(fx, "login", c, 429));
	}
	g_assert_cmpuint(axis_password_verify_count(), ==, hashes);
	/* The owner, from the browser that logged in before, gets in at once. */
	{
		g_autofree gchar *next = NULL;
		g_autofree gchar *again = login_with(fx, "robin", ROBIN_PASSWORD, device, &next);
		g_autofree gchar *body = proof_body(again);

		g_free(expect(fx, "whoami", body, 200));
		g_assert_nonnull(next);
		g_assert_cmpstr(next, !=, device);
	}
	/* And the stranger still waits. */
	g_free(expect(fx, "login", right, 429));
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*portal login refused, too many failures: user=robin*"),
		>=, 2);
}

/* Scenario: Guessing across names. */
static void
test_login_ceiling(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *right = login_body("robin", ROBIN_PASSWORD, "198.51.100.77");
	g_autofree gchar *sams = login_body("sam", SAM_PASSWORD, "198.51.100.78");
	guint hashes;
	guint i;

	/* Thirty failures, each for another name and from another address. */
	for (i = 0; i < AXIS_PORTAL_LOGIN_FAILURES_AN_HOUR; i++) {
		g_autofree gchar *name = g_strdup_printf("stranger%u", i);
		g_autofree gchar *address = g_strdup_printf("203.0.113.%u", i + 1);
		g_autofree gchar *body = login_body(name, "some-password-or-other", address);

		g_free(expect(fx, "login", body, 401));
	}
	/* The next one is admitted (one a minute), and then the door is shut,
	 * even for the right password of another name from another address. */
	g_free(expect(fx, "login", right, 200));
	hashes = axis_password_verify_count();
	{
		g_autofree gchar *refused = expect(fx, "login", sams, 429);

		assert_holds(refused, "\"wait\":");
	}
	g_free(expect(fx, "login", right, 429));
	g_assert_cmpuint(axis_password_verify_count(), ==, hashes);
	/* A minute later one more is admitted, and only one. */
	axis_web_auth_set_time_offset(fx->auth, G_GINT64_CONSTANT(61) * G_USEC_PER_SEC);
	g_free(expect(fx, "login", sams, 200));
	g_free(expect(fx, "login", right, 429));
	/* When the hour has passed, logins are admitted as before. */
	axis_web_auth_set_time_offset(fx->auth, G_GINT64_CONSTANT(3700) * G_USEC_PER_SEC);
	g_free(expect(fx, "login", right, 200));
	g_free(expect(fx, "login", sams, 200));
}

/* Scenarios: The portal's queue is bounded; An administrator logs in during
 * a flood. */
typedef struct
{
	guint ok;
	guint refused;
	guint busy;
} Flood;

static void
on_flood_login(
	const AxisPortalLoginResult *result,
	gpointer                     user_data
){
	Flood *flood = user_data;

	if (result->status == AXIS_PORTAL_LOGIN_OK)
		flood->ok++;
	else if (result->status == AXIS_PORTAL_LOGIN_BUSY)
		flood->busy++;
	else
		flood->refused++;
}

/* ── What an administrator cuts off ─────────────────────────────── */

/* A login that was begun before an account was cut off, and what it got. */
typedef struct
{
	gboolean              done;
	AxisPortalLoginStatus status;
	gchar                *proof;
	gchar                *device;
} LateLogin;

static void
late_login_clear(LateLogin *late)
{
	g_free(late->proof);
	g_free(late->device);
	memset(late, 0, sizeof(*late));
}

static void
on_late_login(
	const AxisPortalLoginResult *result,
	gpointer                     user_data
){
	LateLogin *late = user_data;

	late->done = TRUE;
	late->status = result->status;
	late->proof = g_strdup(result->proof);
	late->device = g_strdup(result->device);
}

/* The browser that holds @device is a stranger to @username's account now. */
static void
assert_stranger(
	Fixture     *fx,
	const gchar *username,
	const gchar *device
){
	const AxisUser *user = axis_session_store_find_user(fx->auth->sessions, username);
	g_autofree gchar *key = axis_web_auth_device_of_value(fx->auth, device, user);

	if (key != NULL)
		g_error("a browser of before is remembered for %s", username);
}

/* Nothing that the login brought is accepted. */
static void
assert_late_has_nothing(
	Fixture         *fx,
	const gchar     *username,
	const LateLogin *late
){
	if (late->proof != NULL) {
		g_autofree gchar *body = proof_body(late->proof);

		g_free(expect(fx, "whoami", body, 401));
	}
	if (late->device != NULL)
		assert_stranger(fx, username, late->device);
}

/* What happens to an account while a login of it waits. */
typedef void (*CutFunc)(Fixture *fx, const gchar *admin, const gchar *username);

typedef struct
{
	Fixture     *fx;
	const gchar *admin;
	const gchar *username;
	CutFunc      cut;
	LateLogin   *late;
	gboolean     done;
} Meanwhile;

static void
on_meanwhile(
	const AxisPortalLoginResult *result,
	gpointer                     user_data
){
	Meanwhile *meanwhile = user_data;

	/* The next login is checked only after this returns. */
	meanwhile->cut(meanwhile->fx, meanwhile->admin, meanwhile->username);
	g_assert_false(meanwhile->late->done);
	meanwhile->done = TRUE;
}

/* A login of @username that is begun, then @cut, then the login's check: the
 * whole of @cut runs in the answer to the login that is checked before it, so
 * the order is the same in every run. */
static void
login_around(
	Fixture     *fx,
	const gchar *admin,
	const gchar *username,
	const gchar *password,
	CutFunc      cut,
	LateLogin   *late
){
	AxisPortalLoginResult at_once;
	Meanwhile meanwhile = { fx, admin, username, cut, late, FALSE };

	memset(late, 0, sizeof(*late));
	g_assert_true(axis_web_auth_portal_login(fx->auth, "nobody", "a-password-of-nobody", NULL, "203.0.113.9", "t",
		&at_once, on_meanwhile, &meanwhile));
	g_assert_true(axis_web_auth_portal_login(fx->auth, username, password, NULL, "203.0.113.8", "t", &at_once,
		on_late_login, late));
	while (!late->done)
		g_main_context_iteration(NULL, TRUE);
	g_assert_true(meanwhile.done);
}

static void
admin_does(
	Fixture     *fx,
	const gchar *admin,
	const gchar *username,
	const gchar *action,
	const gchar *form
){
	gint64 id = N("SELECT id FROM app_user WHERE username = '%s'", username);
	g_autofree gchar *path = g_strdup_printf("/admin/users/%" G_GINT64_FORMAT "/%s", id, action);
	AxisTestReply reply = admin_post(fx, admin, "/admin/users", path, form);

	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
}

#define CUT_PASSWORD "a-password-after-the-cut"
#define CUT_PASSWORD_FORM "password=" CUT_PASSWORD "&password_confirm=" CUT_PASSWORD

static void
cut_end(Fixture *fx, const gchar *admin, const gchar *username)
{
	admin_does(fx, admin, username, "portal-sessions/end", "");
}

static void
cut_disable(Fixture *fx, const gchar *admin, const gchar *username)
{
	admin_does(fx, admin, username, "disable", "");
}

static void
cut_password(Fixture *fx, const gchar *admin, const gchar *username)
{
	admin_does(fx, admin, username, "password", CUT_PASSWORD_FORM);
}

static void
cut_role(Fixture *fx, const gchar *admin, const gchar *username)
{
	admin_does(fx, admin, username, "role", "role=user&" CUT_PASSWORD_FORM);
}

static void
cut_delete(Fixture *fx, const gchar *admin, const gchar *username)
{
	admin_does(fx, admin, username, "delete", "");
}

/* Each of them, after which the login that waits finds an account that its
 * password opens. */
static void
cut_disable_and_enable(Fixture *fx, const gchar *admin, const gchar *username)
{
	cut_disable(fx, admin, username);
	admin_does(fx, admin, username, "enable", "");
}

static void
cut_role_and_back(Fixture *fx, const gchar *admin, const gchar *username)
{
	cut_role(fx, admin, username);
	admin_does(fx, admin, username, "role", "role=requester");
}

static void
cut_delete_and_create(Fixture *fx, const gchar *admin, const gchar *username)
{
	g_autofree gchar *form = g_strdup_printf("username=%s&role=requester&" CUT_PASSWORD_FORM, username);
	AxisTestReply reply;

	cut_delete(fx, admin, username);
	reply = admin_post(fx, admin, "/admin/users", "/admin/users", form);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
}

typedef struct
{
	CutFunc      cut;	/* the action alone */
	CutFunc      and_back;	/* the action, and the account is there again */
	const gchar *typed;	/* what opens the account after @and_back (NULL: robin's password) */
} Cut;

enum { CUT_END, CUT_DISABLE, CUT_NEW_PASSWORD, CUT_ROLE, CUT_DELETE };

/* The cases' data; the fixture's own variants are numbers below 100. */
#define CUT_FIRST 100
static const Cut cuts[] = {
	[CUT_END] = { cut_end, cut_end, NULL },
	[CUT_DISABLE] = { cut_disable, cut_disable_and_enable, NULL },
	[CUT_NEW_PASSWORD] = { cut_password, cut_password, CUT_PASSWORD },
	[CUT_ROLE] = { cut_role, cut_role_and_back, CUT_PASSWORD },
	[CUT_DELETE] = { cut_delete, cut_delete_and_create, CUT_PASSWORD },
};

/* What the login's worker would have read before the action. */
typedef struct
{
	gint64  id;
	gint64  epoch;
	gchar  *hash;
} RowBefore;

static RowBefore row_before;
static CutFunc cut_then_old_row_of;

static void
row_before_take(
	Fixture     *fx,
	const gchar *username
){
	row_before.id = N("SELECT id FROM app_user WHERE username = '%s'", username);
	row_before.epoch = N("SELECT auth_epoch FROM app_user WHERE username = '%s'", username);
	row_before.hash = Q("SELECT password_hash FROM app_user WHERE username = '%s'", username);
}

/* The account's row as it was, whatever became of it: a worker that read it
 * before the action, with the daemon's memory as the action left it. */
static void
row_before_put_back(
	Fixture     *fx,
	const gchar *username,
	const gchar *role
){
	N("INSERT INTO app_user (id, username, password_hash, role, auth_epoch) OVERRIDING SYSTEM VALUE"
		" VALUES (%" G_GINT64_FORMAT ", '%s', '%s', '%s', %" G_GINT64_FORMAT ") ON CONFLICT (id) DO UPDATE SET"
		" password_hash = excluded.password_hash, role = excluded.role, auth_epoch = excluded.auth_epoch,"
		" disabled = false RETURNING id", row_before.id, username, row_before.hash, role, row_before.epoch);
	g_clear_pointer(&row_before.hash, g_free);
}

/* What the log says of a login that was refused beside a change. */
#define LOG_CHANGED_MEANWHILE \
	"*portal login failed: user=%s *(the account was changed or its sessions were ended during the login)"
#define LOG_NOT_THE_SAME \
	"*portal login failed: user=%s *(the database and the daemon's memory did not agree about the account)"

static guint
refusals_logged(
	const gchar *format,
	const gchar *username
){
	g_auto(GStrv) parts = g_strsplit(format, "%s", 2);
	g_autofree gchar *pattern = g_strjoinv(username, parts);

	return axis_test_log_count(G_LOG_LEVEL_MESSAGE, pattern);
}

static void
cut_then_old_row(Fixture *fx, const gchar *admin, const gchar *username)
{
	row_before_take(fx, username);
	cut_then_old_row_of(fx, admin, username);
	row_before_put_back(fx, username, "requester");
}

/* Whatever cuts an account off ends what was there, and a login that was begun
 * before it leaves nothing, whether its worker read the account after the
 * action (robin) or before it (sam). */
static void
test_cut_off(Fixture *fx, gconstpointer data)
{
	const Cut *cut = &cuts[GPOINTER_TO_UINT(data) - CUT_FIRST];
	g_autofree gchar *admin = engine_session(fx, "root", ADMIN_PASSWORD);
	g_autofree gchar *device = NULL;
	g_autofree gchar *before = login_with(fx, "robin", ROBIN_PASSWORD, NULL, &device);
	g_autofree gchar *before_body = proof_body(before);
	LateLogin late;

	g_free(expect(fx, "whoami", before_body, 200));

	login_around(fx, admin, "robin", cut->typed != NULL ? cut->typed : ROBIN_PASSWORD, cut->and_back, &late);
	g_free(expect(fx, "whoami", before_body, 401));
	assert_stranger(fx, "robin", device);
	assert_late_has_nothing(fx, "robin", &late);
	g_assert_cmpint(late.status, ==, AXIS_PORTAL_LOGIN_REFUSED);
	g_assert_cmpuint(refusals_logged(LOG_CHANGED_MEANWHILE, "robin"), ==, 1);
	g_assert_cmpuint(refusals_logged(LOG_NOT_THE_SAME, "robin"), ==, 0);
	late_login_clear(&late);
	/* The account is not shut: a login that is begun now works. */
	{
		g_autofree gchar *again = login(fx, "robin", cut->typed != NULL ? cut->typed : ROBIN_PASSWORD);
		g_autofree gchar *again_body = proof_body(again);

		g_free(expect(fx, "whoami", again_body, 200));
	}

	cut_then_old_row_of = cut->cut;
	login_around(fx, admin, "sam", SAM_PASSWORD, cut_then_old_row, &late);
	assert_late_has_nothing(fx, "sam", &late);
	g_assert_cmpint(late.status, ==, AXIS_PORTAL_LOGIN_REFUSED);
	late_login_clear(&late);
}

/* A session whose row is still to be written when its account is deleted: the
 * writer is a thread of its own, and a deletion does not wait for it.  The
 * row has nobody to belong to, so none is written, and that is no fault to
 * warn of (a warning ends this test), whether the deletion was over before
 * the write began or the write had to wait for it. */
static void
test_cut_off_row_unwritten(Fixture *fx, gconstpointer data)
{
	AxisSessionStore *sessions = fx->auth->sessions;
	g_autofree gchar *sam = g_strdup_printf("%" G_GINT64_FORMAT, fx->r->sam);
	const gchar *params[1] = { sam };
	g_autoptr(GError) error = NULL;
	gint64 deadline;
	gchar *proof = NULL;
	AxisDbConn *conn;

	/* Deleted before. */
	N("DELETE FROM app_user WHERE id = %" G_GINT64_FORMAT " RETURNING id", fx->r->robin);
	axis_session_store_create_kind(sessions, AXIS_SESSION_PORTAL, fx->r->robin, 0, "198.51.100.20", "t",
		g_get_real_time(), &proof);
	axis_secret_free(proof);
	axis_web_auth_wait_writes(fx->auth);

	/* Being deleted: the writer waits for the account's row. */
	conn = axis_db_pool_acquire(fx->r->t->pool, &error);
	g_assert_no_error(error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	g_assert_true(axis_db_conn_exec(conn, "DELETE FROM app_user WHERE id = $1", 1, params, NULL, &error));
	axis_session_store_create_kind(sessions, AXIS_SESSION_PORTAL, fx->r->sam, 0, "198.51.100.20", "t",
		g_get_real_time(), &proof);
	axis_secret_free(proof);
	deadline = g_get_monotonic_time() + AXIS_TEST_WAIT_MS * G_TIME_SPAN_MILLISECOND;
	while (N("SELECT count(*) FROM pg_stat_activity WHERE datname = current_database() AND wait_event_type = 'Lock'"
	         " AND query LIKE 'INSERT INTO web_session%%'") == 0) {
		g_assert_cmpint(g_get_monotonic_time(), <, deadline);
		g_usleep(5000);
	}
	g_assert_true(axis_db_conn_commit(conn, &error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->r->t->pool, conn);
	axis_web_auth_wait_writes(fx->auth);

	g_assert_cmpint(N("SELECT count(*) FROM web_session"), ==, 0);
	/* The writer goes on: the next person's session is written. */
	axis_session_store_create_kind(sessions, AXIS_SESSION_PORTAL, fx->tess, 0, "198.51.100.20", "t",
		g_get_real_time(), &proof);
	axis_secret_free(proof);
	axis_web_auth_wait_writes(fx->auth);
	g_assert_cmpint(N("SELECT count(*) FROM web_session WHERE kind = 'portal' AND user_epoch = 0 AND user_id = %"
		G_GINT64_FORMAT, fx->tess), ==, 1);
}

/* Revoking a portal token cuts off the portal that holds it, and no person: a
 * login that was begun before brings a proof that the token cannot use. */
static void
cut_token(Fixture *fx, const gchar *admin, const gchar *username)
{
	g_autofree gchar *path = g_strdup_printf("/admin/portal/tokens/%" G_GINT64_FORMAT "/revoke", fx->token_id);
	AxisTestReply reply = admin_post(fx, admin, "/admin/portal", path, "");

	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
}

static void
test_cut_off_token(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *admin = engine_session(fx, "root", ADMIN_PASSWORD);
	g_autofree gchar *body = NULL;
	g_autoptr(GError) error = NULL;
	LateLogin late;

	login_around(fx, admin, "robin", ROBIN_PASSWORD, cut_token, &late);
	g_assert_cmpint(late.status, ==, AXIS_PORTAL_LOGIN_OK);
	body = proof_body(late.proof);
	g_free(expect(fx, "whoami", body, 401));
	g_free(expect(fx, "hello", "{}", 401));
	/* The person's session goes on with the portal's next token, so that a
	 * token is replaced without logging everybody out. */
	axis_secret_free(fx->token);
	fx->token = NULL;
	g_assert_true(axis_portal_tokens_create(fx->tokens, fx->r->t->pool, "root", &fx->token, &fx->token_id, &error));
	g_assert_no_error(error);
	g_free(expect(fx, "whoami", body, 200));
	late_login_clear(&late);
}

/* The same at the engine's own login: a password that was right when the
 * account was read, and replaced before the answer, leaves no session and no
 * remembered browser. */
static void
test_cut_off_engine_login(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *admin = engine_session(fx, "root", ADMIN_PASSWORD);
	g_autofree gchar *cookies = NULL;
	AxisTestReply reply;

	row_before_take(fx, "uma");
	cut_password(fx, admin, "uma");
	row_before_put_back(fx, "uma", "user");
	reply = engine_login(fx, "uma", USER_PASSWORD);
	cookies = cookies_after(&reply);
	axis_test_reply_clear(&reply);
	assert_lacks(cookies, "axis_device");
	g_assert_cmpuint(axis_web_auth_count_devices(fx->auth, fx->uma), ==, 0);
	reply = axis_test_web_request(fx->session, fx->port, "GET", "/requests", cookies, NULL, NULL);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
}

/* "End portal sessions" is for the portal's sessions: for an account that is
 * not a requester it ends nothing of the engine's interface. */
static void
test_end_sessions_engine_untouched(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *admin = engine_session(fx, "root", ADMIN_PASSWORD);
	g_autofree gchar *uma = engine_session(fx, "uma", USER_PASSWORD);
	AxisTestReply reply;

	axis_web_auth_wait_writes(fx->auth);
	cut_end(fx, admin, "uma");
	cut_end(fx, admin, "root");
	reply = axis_test_web_request(fx->session, fx->port, "GET", "/requests", uma, NULL, NULL);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	reply = axis_test_web_request(fx->session, fx->port, "GET", "/admin/users", admin, NULL, NULL);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	axis_web_auth_wait_writes(fx->auth);
	g_assert_cmpint(N("SELECT count(*) FROM web_session WHERE kind = 'web'"), ==, 2);
	g_assert_cmpint(N("SELECT max(auth_epoch) FROM app_user WHERE username IN ('uma', 'root')"), ==, 0);
}

static gchar *
portal_row(
	Fixture *fx,
	gint64   user_id,
	gint64   epoch
){
	gchar *proof = axis_random_token();
	g_autofree gchar *hash = axis_token_hash(proof);
	g_autofree gchar *public_id = axis_random_public_id();

	N("INSERT INTO web_session (token_hash, public_id, user_id, user_epoch, created_at, last_seen_at, client_address,"
		" user_agent, kind) VALUES ('%s', '%s', %" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", now(), now(), '192.0.2.9',"
		" 'test', 'portal') RETURNING user_id", hash, public_id, user_id, epoch);
	return proof;
}

/* Scenario: Killed at that moment.  When the button is answered the database
 * has it all: the rows are gone and the epoch has moved, so that a daemon that
 * is killed then finds no session of before when it starts, not even one whose
 * row was written late. */
static void
test_end_sessions_killed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *admin = engine_session(fx, "root", ADMIN_PASSWORD);
	g_autofree gchar *before = login(fx, "robin", ROBIN_PASSWORD);
	g_autofree gchar *unknown = NULL;
	g_autofree gchar *others = NULL;
	g_autofree gchar *late = NULL;
	g_autofree gchar *fresh = NULL;
	g_autoptr(GError) error = NULL;
	AxisSessionStore *started;
	gint64 epoch = N("SELECT auth_epoch FROM app_user WHERE username = 'robin'");

	axis_web_auth_wait_writes(fx->auth);
	/* A second row, of which the daemon's memory knows nothing: the session
	 * writer cannot delete it, only the button's own transaction. */
	unknown = portal_row(fx, fx->r->robin, epoch);
	/* And one of another person, who is not to be logged out. */
	others = portal_row(fx, fx->r->sam, 0);
	g_assert_cmpint(N("SELECT count(*) FROM web_session WHERE kind = 'portal'"), ==, 3);
	cut_end(fx, admin, "robin");
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*portal sessions ended: user=robin sessions=1 by=root*"),
		==, 1);
	/* (Not waited for the session writer.) */
	g_assert_cmpint(N("SELECT count(*) FROM web_session WHERE kind = 'portal' AND user_id = %" G_GINT64_FORMAT,
		fx->r->robin), ==, 0);
	g_assert_cmpint(N("SELECT auth_epoch FROM app_user WHERE username = 'robin'"), ==, epoch + 1);

	late = portal_row(fx, fx->r->robin, epoch);
	fresh = portal_row(fx, fx->r->robin, epoch + 1);
	started = axis_session_store_new(fx->r->t->pool, g_get_real_time(), &error);
	g_assert_no_error(error);
	g_assert_null(axis_session_store_lookup_kind(started, AXIS_SESSION_PORTAL, before, g_get_real_time(), NULL));
	g_assert_null(axis_session_store_lookup_kind(started, AXIS_SESSION_PORTAL, late, g_get_real_time(), NULL));
	g_assert_nonnull(axis_session_store_lookup_kind(started, AXIS_SESSION_PORTAL, fresh, g_get_real_time(), NULL));
	g_assert_nonnull(axis_session_store_lookup_kind(started, AXIS_SESSION_PORTAL, others, g_get_real_time(), NULL));
	axis_session_store_free(started);
}

/* The moment between the two halves of the button: the database has moved the
 * account's epoch, and the daemon's memory has not.  A login that is checked
 * then has read the new epoch, and must not have a session under it. */
static void
cut_in_the_database(Fixture *fx, const gchar *admin, const gchar *username)
{
	N("UPDATE app_user SET auth_epoch = auth_epoch + 1 WHERE username = '%s' RETURNING id", username);
}

static void
test_end_sessions_between(Fixture *fx, gconstpointer data)
{
	const AxisUser *robin;
	LateLogin late;

	login_around(fx, NULL, "robin", ROBIN_PASSWORD, cut_in_the_database, &late);
	g_assert_cmpint(late.status, ==, AXIS_PORTAL_LOGIN_REFUSED);
	/* It counts as a failure, as a wrong password does (the other one is the
	 * made-up name's), and the log names no cause that is not known. */
	g_assert_cmpuint(axis_web_auth_portal_failures(fx->auth), ==, 2);
	g_assert_cmpuint(refusals_logged(LOG_NOT_THE_SAME, "robin"), ==, 1);
	g_assert_cmpuint(refusals_logged(LOG_CHANGED_MEANWHILE, "robin"), ==, 0);
	/* The memory has followed, and the login has nothing under the new epoch
	 * either. */
	robin = axis_session_store_get_user(fx->auth->sessions, fx->r->robin);
	g_assert_cmpint(robin->epoch, ==, 1);
	assert_late_has_nothing(fx, "robin", &late);
	late_login_clear(&late);
}

/* The database moved the account's epoch and the daemon never heard so (the
 * connection broke after the commit).  The first login with the right password
 * finds it out: it is refused, and so is one that was begun before the daemon
 * knew; what was there before ends; and the next login works. */
static void
test_end_sessions_answer_lost(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *device = NULL;
	g_autofree gchar *before = login_with(fx, "robin", ROBIN_PASSWORD, NULL, &device);
	g_autofree gchar *before_body = proof_body(before);
	g_autofree gchar *again = NULL;
	g_autofree gchar *again_body = NULL;
	AxisPortalLoginResult at_once;
	LateLogin late[2];
	guint i;

	cut_in_the_database(fx, NULL, "robin");
	memset(late, 0, sizeof(late));
	/* A wrong password tells the daemon nothing. */
	g_assert_true(axis_web_auth_portal_login(fx->auth, "robin", "not-the-password-of-robin", NULL, "203.0.113.8", "t",
		&at_once, on_late_login, &late[0]));
	while (!late[0].done)
		g_main_context_iteration(NULL, TRUE);
	g_assert_cmpint(axis_session_store_get_user(fx->auth->sessions, fx->r->robin)->epoch, ==, 0);
	late_login_clear(&late[0]);

	for (i = 0; i < G_N_ELEMENTS(late); i++)
		g_assert_true(axis_web_auth_portal_login(fx->auth, "robin", ROBIN_PASSWORD, NULL, "203.0.113.8", "t", &at_once,
			on_late_login, &late[i]));
	for (i = 0; i < G_N_ELEMENTS(late); i++) {
		while (!late[i].done)
			g_main_context_iteration(NULL, TRUE);
		g_assert_cmpint(late[i].status, ==, AXIS_PORTAL_LOGIN_REFUSED);
		assert_late_has_nothing(fx, "robin", &late[i]);
		late_login_clear(&late[i]);
	}
	g_free(expect(fx, "whoami", before_body, 401));
	assert_stranger(fx, "robin", device);

	again = login(fx, "robin", ROBIN_PASSWORD);
	again_body = proof_body(again);
	g_free(expect(fx, "whoami", again_body, 200));
}

/* An enable that was recorded before the button and is answered after it: its
 * copy of the account is older than what the daemon knows by then. */
static void
cut_end_then_older_answer(Fixture *fx, const gchar *admin, const gchar *username)
{
	g_autoptr(AxisUser) older = NULL;

	row_before_take(fx, username);
	/* What an enable of an enabled account returns. */
	older = axis_user_copy(axis_session_store_get_user(fx->auth->sessions, row_before.id));
	cut_end(fx, admin, username);
	axis_session_store_put_user(fx->auth->sessions, older);
}

static void
cut_end_then_older_answer_and_row(Fixture *fx, const gchar *admin, const gchar *username)
{
	cut_end_then_older_answer(fx, admin, username);
	row_before_put_back(fx, username, "requester");
}

static void
test_end_sessions_older_answer(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *admin = engine_session(fx, "root", ADMIN_PASSWORD);
	g_autofree gchar *device = NULL;
	g_autofree gchar *before = login_with(fx, "robin", ROBIN_PASSWORD, NULL, &device);
	g_autofree gchar *before_body = proof_body(before);
	g_autofree gchar *again = NULL;
	g_autofree gchar *again_body = NULL;
	g_autoptr(AxisUser) older = NULL;
	AxisPortalLoginResult at_once;
	LateLogin late;

	cut_end_then_older_answer(fx, admin, "robin");
	g_clear_pointer(&row_before.hash, g_free);
	g_free(expect(fx, "whoami", before_body, 401));
	assert_stranger(fx, "robin", device);
	/* The right password works at the first try. */
	again = login(fx, "robin", ROBIN_PASSWORD);
	again_body = proof_body(again);
	g_free(expect(fx, "whoami", again_body, 200));
	g_assert_cmpint(axis_session_store_get_user(fx->auth->sessions, fx->r->robin)->epoch, ==, 1);

	/* A login that was begun before all of it, and whose worker read the
	 * account before it too. */
	login_around(fx, admin, "sam", SAM_PASSWORD, cut_end_then_older_answer_and_row, &late);
	g_assert_cmpint(late.status, ==, AXIS_PORTAL_LOGIN_REFUSED);
	assert_late_has_nothing(fx, "sam", &late);
	late_login_clear(&late);

	/* An older answer of a disable leaves the account disabled in memory
	 * until it is enabled again: nobody is let in, and the log does not say
	 * that the password was wrong. */
	older = axis_user_copy(axis_session_store_get_user(fx->auth->sessions, fx->r->robin));
	older->disabled = TRUE;
	axis_session_store_put_user(fx->auth->sessions, older);
	memset(&late, 0, sizeof(late));
	g_assert_true(axis_web_auth_portal_login(fx->auth, "robin", ROBIN_PASSWORD, NULL, "203.0.113.8", "t", &at_once,
		on_late_login, &late));
	while (!late.done)
		g_main_context_iteration(NULL, TRUE);
	g_assert_cmpint(late.status, ==, AXIS_PORTAL_LOGIN_REFUSED);
	g_assert_cmpuint(refusals_logged(LOG_NOT_THE_SAME, "robin"), ==, 1);
	late_login_clear(&late);
}

/* The button says that it worked only when it did: when the rows cannot be
 * deleted the epoch has not moved either, and an account that is gone is not
 * found. */
static void
test_end_sessions_fails(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *admin = engine_session(fx, "root", ADMIN_PASSWORD);
	g_autofree gchar *robin = g_strdup_printf("/admin/users/%" G_GINT64_FORMAT "/portal-sessions/end", fx->r->robin);
	g_autofree gchar *tess = g_strdup_printf("/admin/users/%" G_GINT64_FORMAT "/portal-sessions/end", fx->tess);
	AxisTestReply reply;

	axis_web_auth_wait_writes(fx->auth);
	axis_test_db_exec(fx->r->t->db, "ALTER TABLE web_session RENAME COLUMN kind TO kind_away");
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*kind*");
	reply = admin_post(fx, admin, "/admin/users", robin, "");
	assert_status(&reply, 500);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT auth_epoch FROM app_user WHERE username = 'robin'"), ==, 0);
	axis_test_db_exec(fx->r->t->db, "ALTER TABLE web_session RENAME COLUMN kind_away TO kind");

	N("DELETE FROM app_user WHERE username = 'tess' RETURNING id");
	reply = admin_post(fx, admin, "/admin/users", tess, "");
	assert_status(&reply, 404);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*portal sessions ended:*"), ==, 0);
}

/* What the review of add-portal-invites found (part C, point 1): "End portal
 * sessions" left the login that was being checked at that moment, and the
 * browsers that are remembered.  Here the login races the button. */
static void
test_end_sessions_is_the_end(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *admin = engine_session(fx, "root", ADMIN_PASSWORD);
	g_autofree gchar *before = login(fx, "robin", ROBIN_PASSWORD);
	g_autofree gchar *before_body = proof_body(before);
	g_autofree gchar *path = g_strdup_printf("/admin/users/%" G_GINT64_FORMAT "/portal-sessions/end", fx->r->robin);
	AxisPortalLoginResult at_once;
	AxisTestReply opened;
	AxisTestReply reply;
	LateLogin first;
	LateLogin late;
	g_autofree gchar *csrf = NULL;
	g_autofree gchar *escaped = NULL;
	g_autofree gchar *form = NULL;
	gint64 epoch = N("SELECT auth_epoch FROM app_user WHERE username = 'robin'");
	guint i;

	/* A browser that logged in before, and is remembered. */
	memset(&first, 0, sizeof(first));
	g_assert_true(axis_web_auth_portal_login(fx->auth, "robin", ROBIN_PASSWORD, NULL, "203.0.113.7", "t", &at_once,
		on_late_login, &first));
	while (!first.done)
		g_main_context_iteration(NULL, TRUE);
	g_assert_cmpint(first.status, ==, AXIS_PORTAL_LOGIN_OK);

	opened = axis_test_web_request(fx->session, fx->port, "GET", "/admin/users", admin, NULL, NULL);
	csrf = axis_test_web_csrf_token(opened.body);
	axis_test_reply_clear(&opened);
	escaped = g_uri_escape_string(csrf, NULL, TRUE);
	form = g_strdup_printf("_csrf=%s", escaped);

	/* A login whose password is being checked while the administrator's post
	 * is answered.  (The two are held apart by the queue: eight made-up names
	 * are checked before it.) */
	for (i = 0; i < AXIS_PORTAL_LOGIN_MAX_WAITING; i++) {
		g_autofree gchar *name = g_strdup_printf("nobody%u", i);
		static LateLogin nobody;

		g_assert_true(axis_web_auth_portal_login(fx->auth, name, "a-password-of-nobody", NULL, "203.0.113.9", "t",
			&at_once, on_late_login, &nobody));
	}
	memset(&late, 0, sizeof(late));
	g_assert_true(axis_web_auth_portal_login(fx->auth, "robin", ROBIN_PASSWORD, NULL, "203.0.113.8", "t", &at_once,
		on_late_login, &late));
	reply = axis_test_web_request(fx->session, fx->port, "POST", path, admin, NULL, form);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	g_test_message("the login was %s when the administrator's post was answered", late.done ? "over" : "under way");
	while (!late.done)
		g_main_context_iteration(NULL, TRUE);

	/* What was there has ended, and so has what the login may have made. */
	g_free(expect(fx, "whoami", before_body, 401));
	assert_late_has_nothing(fx, "robin", &late);
	assert_stranger(fx, "robin", first.device);
	g_assert_cmpint(N("SELECT auth_epoch FROM app_user WHERE username = 'robin'"), ==, epoch + 1);
	late_login_clear(&first);
	late_login_clear(&late);
}

static void
test_hashing(Fixture *fx, gconstpointer data)
{
	guint hashes = axis_password_verify_count();
	guint at_once_busy = 0;
	guint queued = 0;
	gboolean hashing = FALSE;
	AxisTestReply reply;
	Flood flood;
	guint i;

	memset(&flood, 0, sizeof(flood));
	/* Twelve logins arrive before any is checked: one takes the portal's
	 * hashing place, eight wait, and the rest are told at once that the
	 * daemon is busy, with no hash begun for them. */
	for (i = 0; i < 12; i++) {
		g_autofree gchar *name = g_strdup_printf("flood%u", i);
		g_autofree gchar *address = g_strdup_printf("203.0.113.%u", i + 1);
		AxisPortalLoginResult at_once;

		if (axis_web_auth_portal_login(fx->auth, name, "a-password-of-the-flood", NULL, address, "t", &at_once,
		                               on_flood_login, &flood)) {
			queued++;
		} else {
			g_assert_cmpint(at_once.status, ==, AXIS_PORTAL_LOGIN_BUSY);
			at_once_busy++;
		}
	}
	g_assert_cmpuint(queued, ==, 1 + AXIS_PORTAL_LOGIN_MAX_WAITING);
	g_assert_cmpuint(at_once_busy, ==, 3);
	g_assert_cmpuint(axis_web_auth_portal_waiting(fx->auth, &hashing), ==, AXIS_PORTAL_LOGIN_MAX_WAITING);
	g_assert_true(hashing);
	/* Through the API the same answer: 503. */
	{
		g_autofree gchar *body = login_body("robin", ROBIN_PASSWORD, "198.51.100.20");

		reply = call(fx, "login", body);
		/* (The first of the flood may have finished while this one was on
		 * its way: then it waits its turn, and is answered.) */
		if (reply.status == 503) {
			assert_api_reply(&reply);
			g_assert_nonnull(axis_test_reply_header(&reply, "Retry-After"));
		} else {
			assert_status(&reply, 200);
		}
		axis_test_reply_clear(&reply);
	}
	/* An administrator logs in at the engine's own interface meanwhile: the
	 * portal's logins hold one of the two hashing places, never both. */
	reply = engine_login(fx, "root", ADMIN_PASSWORD);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	/* The flood drains: nine checked, each one hash; three never hashed. */
	while (flood.ok + flood.refused + flood.busy < queued)
		g_main_context_iteration(NULL, TRUE);
	g_assert_cmpuint(flood.refused, ==, queued);
	g_assert_cmpuint(flood.busy, ==, 0);
	g_assert_cmpuint(axis_web_auth_portal_waiting(fx->auth, &hashing), ==, 0);
	/* (Nine of the flood, the administrator's, and the one through the API
	 * when it was let in.) */
	g_assert_cmpuint(axis_password_verify_count() - hashes, >=, queued + 1);
	g_assert_cmpuint(axis_password_verify_count() - hashes, <=, queued + 2);
}

/* Scenario: The search budget. */
static void
test_search_budget(Fixture *fx, gconstpointer data)
{
	const gchar *const people[][2] = {
		{ "robin", ROBIN_PASSWORD }, { "sam", SAM_PASSWORD }, { "tess", OTHER_PASSWORD }, { "vic", OTHER_PASSWORD }
	};
	gchar *proofs[4];
	guint asked = 0;
	guint done = 0;
	guint p;
	guint i;

	for (p = 0; p < 4; p++)
		proofs[p] = login(fx, people[p][0], people[p][1]);

	/* Each person: ten a minute, and the eleventh is told to wait. */
	for (i = 0; i < AXIS_PORTAL_SEARCHES_A_MINUTE; i++) {
		g_autofree gchar *body = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"made-up search %u\",\"kind\":\"movie\"}",
			proofs[0], done++);

		g_free(expect(fx, "search", body, 200));
	}
	{
		g_autofree gchar *body = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"one more\",\"kind\":\"movie\"}",
			proofs[0]);
		AxisTestReply reply = call(fx, "search", body);

		assert_status(&reply, 429);
		assert_api_reply(&reply);
		g_assert_nonnull(axis_test_reply_header(&reply, "Retry-After"));
		assert_holds(reply.body, "\"wait\":");
		axis_test_reply_clear(&reply);
	}
	/* In all: thirty that ask the provider.  The thirty-first different
	 * search, by a person with searches of their own left, is refused. */
	for (p = 1; p < 3; p++) {
		for (i = 0; i < AXIS_PORTAL_SEARCHES_A_MINUTE; i++) {
			g_autofree gchar *body = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"made-up search %u\","
				"\"kind\":\"movie\"}", proofs[p], done++);

			g_free(expect(fx, "search", body, 200));
		}
	}
	g_assert_cmpuint(done, ==, AXIS_PORTAL_SEARCHES_IN_ALL);
	asked = axis_test_plex_count(fx->r->fa->api, "/search/film");
	g_assert_cmpuint(asked, ==, AXIS_PORTAL_SEARCHES_IN_ALL);
	{
		g_autofree gchar *body = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"the thirty-first\",\"kind\":\"movie\"}",
			proofs[3]);
		g_autofree gchar *known = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"made-up search 3\",\"kind\":\"movie\"}",
			proofs[3]);

		g_free(expect(fx, "search", body, 429));
		/* What the memory holds is still answered: it asks nobody. */
		g_free(expect(fx, "search", known, 200));
	}
	g_assert_cmpuint(axis_test_plex_count(fx->r->fa->api, "/search/film"), ==, AXIS_PORTAL_SEARCHES_IN_ALL);
	/* A minute later there is room again. */
	axis_portal_api_set_time_offset(fx->api, G_GINT64_CONSTANT(61) * G_USEC_PER_SEC);
	{
		g_autofree gchar *body = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"the thirty-first\",\"kind\":\"movie\"}",
			proofs[3]);

		g_free(expect(fx, "search", body, 200));
	}
	for (p = 0; p < 4; p++)
		g_free(proofs[p]);
}

/* Scenarios: The portal's daily ceiling; Quota does not depend on the
 * client. */
static void
test_request_limits(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	g_autofree gchar *sam = login(fx, "sam", SAM_PASSWORD);
	gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);
	gint64 ledger = film(fx, AXIS_TEST_REQUESTS_LEDGER);
	gint64 kiln = film(fx, AXIS_TEST_REQUESTS_KILN);
	gint64 bells = film(fx, AXIS_TEST_REQUESTS_BELLS);
	guint i;

	/* A person at their limit is refused again and again, whatever the
	 * caller does, and no request exists. */
	N("UPDATE app_user SET request_movies_limit = 1 WHERE username = 'robin' RETURNING id");
	g_free(ask_movie(fx, robin, orchard, 200));
	for (i = 0; i < 5; i++) {
		AxisTestReply reply;
		g_autofree gchar *body = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT ",\"kind\":\"movie\"}",
			robin, ledger);

		reply = call(fx, "request", body);
		assert_status(&reply, 429);
		assert_api_reply(&reply);
		assert_holds(reply.body, "\"error\":\"quota\"");
		assert_holds(reply.body, "\"wait\":");
		g_assert_nonnull(axis_test_reply_header(&reply, "Retry-After"));
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpint(N("SELECT count(*) FROM request"), ==, 1);
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE title_id = %" G_GINT64_FORMAT, ledger), ==, 0);

	/* The portal's day: with two counted, another person with quota left is
	 * refused, and no request exists. */
	g_assert_true(axis_settings_set(fx->r->settings, AXIS_REQUESTS_SETTING_PORTAL_DAY, "2", &error));
	g_assert_no_error(error);
	g_free(ask_movie(fx, sam, kiln, 200));
	{
		g_autofree gchar *refused = ask_movie(fx, sam, bells, 429);
		g_autofree gchar *who = proof_body(sam);
		g_autofree gchar *me = expect(fx, "whoami", who, 200);

		assert_holds(refused, "\"error\":\"portal-limit\"");
		assert_holds(refused, "the portal's limit for today is reached");
		assert_holds(refused, "\"wait\":");
		assert_holds(me, "\"left\":4");
	}
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE title_id = %" G_GINT64_FORMAT, bells), ==, 0);
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE via = 'portal'"), ==, 2);
}

/* The public id of the request an answer of `request` made. */
static gchar *
made_id(const gchar *answer)
{
	g_autoptr(JsonObject) object = object_of(answer);

	g_assert_cmpstr(json_object_get_string_member(object, "outcome"), ==, "made");
	return g_strdup(json_object_get_string_member(json_object_get_object_member(object, "request"), "id"));
}

/*
 * Scenario: one person's share of the portal's day (review of P2, S4).  A
 * requester who asks and withdraws again and again uses up their own share,
 * a third of requests.portal_per_day, withdrawn requests included, and then
 * is refused with a refusal of its own; the others can still ask.
 */
static void
test_portal_share(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	g_autofree gchar *sam = login(fx, "sam", SAM_PASSWORD);
	gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);
	gint64 ledger = film(fx, AXIS_TEST_REQUESTS_LEDGER);
	gint64 share = AXIS_REQUESTS_PORTAL_SHARE_OF(AXIS_REQUESTS_PORTAL_A_DAY);
	g_autofree gchar *refused = NULL;
	g_autofree gchar *me = NULL;
	gint64 i;

	g_assert_cmpint(share, ==, 10);
	for (i = 0; i < share; i++) {
		g_autofree gchar *made = ask_movie(fx, robin, orchard, 200);
		g_autofree gchar *id = made_id(made);
		g_autofree gchar *withdraw = g_strdup_printf("{\"proof\":\"%s\",\"request\":\"%s\"}", robin, id);

		g_free(expect(fx, "withdraw", withdraw, 200));
	}
	/* robin's quota has every one of them back, and holds no request. */
	{
		g_autofree gchar *who = proof_body(robin);

		me = expect(fx, "whoami", who, 200);
		assert_holds(me, "\"left\":5");
	}
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE decision IN ('waiting', 'approved')"), ==, 0);
	refused = ask_movie(fx, robin, orchard, 429);
	assert_holds(refused, "\"error\":\"portal-share\"");
	assert_holds(refused, "\"wait\":");
	assert_holds(refused, "one person's share of the portal's day is 10");
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE via = 'portal'"), ==, share);
	/* The portal's day is not used up: sam asks for both. */
	{
		g_autofree gchar *a = ask_movie(fx, sam, orchard, 200);
		g_autofree gchar *b = ask_movie(fx, sam, ledger, 200);

		assert_holds(a, "\"outcome\":\"made\"");
		assert_holds(b, "\"outcome\":\"made\"");
	}
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE via = 'portal' AND requested_by = %" G_GINT64_FORMAT,
		fx->r->sam), ==, 2);
	/* And robin follows what sam asked for: that makes no row, and is not
	 * refused. */
	{
		g_autofree gchar *follow = ask_movie(fx, robin, ledger, 200);

		assert_holds(follow, "\"outcome\":\"followed\"");
	}
}

/*
 * Scenario: a title whose adult mark is not known (review of P2, S2): stored
 * before migration 0084, or from no provider's answer.  For a requester it is
 * a number never given, for every operation and whatever the kind it is asked
 * for as; a search answered from memory leaves it out; and once a provider's
 * answer about it says it is not adult, it is shown and can be asked for.
 */
static void
test_mark_not_known(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	g_autofree gchar *search = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"lantern orchard\",\"kind\":\"movie\"}",
		robin);
	g_autofree gchar *again = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"the lantern orchard\",\"kind\":\"movie\"}",
		robin);
	g_autofree gchar *never = g_strdup_printf("{\"proof\":\"%s\",\"id\":987654}", robin);
	g_autofree gchar *found = expect(fx, "search", search, 200);
	gint64 orchard = N("SELECT id FROM meta_title WHERE provider_id = '" AXIS_TEST_REQUESTS_ORCHARD "'");
	g_autofree gchar *one = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT "}", robin, orchard);
	g_autofree gchar *as_series = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT ",\"kind\":\"series\","
		"\"seasons\":\"all\"}", robin, orchard);
	g_autofree gchar *not_found = expect(fx, "title", never, 404);
	g_autofree gchar *no_art = expect(fx, "art", never, 404);
	g_autofree gchar *never_asked = ask_movie(fx, robin, 987654, 404);
	g_autofree gchar *hash = NULL;
	gint64 asked;

	assert_holds(found, "The Lantern Orchard");
	g_assert_cmpint(N("SELECT count(*) FROM meta_title WHERE id = %" G_GINT64_FORMAT " AND adult = false", orchard), ==,
		1);
	/* Its poster is held, so that art would answer it. */
	N("UPDATE meta_title SET poster_ref = '/p101.png' WHERE id = %" G_GINT64_FORMAT " RETURNING id", orchard);
	g_assert_true(axis_meta_artwork_fetch(fx->r->meta, "fixture", "/p101.png", AXIS_META_ART_POSTER_SMALL, &hash,
		&error));
	g_assert_no_error(error);
	g_free(expect(fx, "art", one, 200));

	/* As a title stored before the migration has it. */
	N("UPDATE meta_title SET adult = NULL WHERE id = %" G_GINT64_FORMAT " RETURNING id", orchard);
	{
		g_autofree gchar *a = expect(fx, "title", one, 404);
		g_autofree gchar *b = expect(fx, "art", one, 404);
		g_autofree gchar *c = ask_movie(fx, robin, orchard, 404);
		g_autofree gchar *d = expect(fx, "request", as_series, 404);
		g_autofree gchar *from_memory = NULL;

		g_assert_cmpstr(a, ==, not_found);
		g_assert_cmpstr(b, ==, no_art);
		g_assert_cmpstr(c, ==, never_asked);
		g_assert_cmpstr(d, ==, never_asked);
		/* The same search, from memory: the provider is not asked, and the
		 * title is not among the answers. */
		asked = axis_test_plex_count(fx->r->fa->api, "/search/film");
		from_memory = expect(fx, "search", search, 200);
		g_assert_cmpuint(axis_test_plex_count(fx->r->fa->api, "/search/film"), ==, asked);
		assert_lacks(from_memory, "The Lantern Orchard");
		assert_holds(from_memory, "Saltmarsh Ledger");
	}
	g_assert_cmpint(N("SELECT count(*) FROM request"), ==, 0);
	/* The engine's own ask path refuses an ordinary user the same way, and
	 * lets an administrator ask. */
	{
		AxisRequestMade made;
		AxisRequestAsk ask;

		memset(&ask, 0, sizeof(ask));
		ask.user_id = fx->uma;
		ask.title_id = orchard;
		ask.kind = AXIS_REQUEST_MOVIE;
		g_assert_false(axis_requests_ask(fx->r->requests, &ask, &made, &error));
		g_assert_error(error, AXIS_REQUESTS_ERROR, AXIS_REQUESTS_ERROR_NOT_FOUND);
		g_clear_error(&error);
		axis_request_made_clear(&made);
	}

	/* Another search asks the provider, whose answer says the title is not
	 * adult: from now on it is shown, and can be asked for. */
	{
		g_autofree gchar *answered = expect(fx, "search", again, 200);
		g_autofree gchar *shown = NULL;
		g_autofree gchar *made = NULL;

		g_assert_cmpuint(axis_test_plex_count(fx->r->fa->api, "/search/film"), ==, asked + 1);
		assert_holds(answered, "The Lantern Orchard");
		g_assert_cmpint(N("SELECT count(*) FROM meta_title WHERE id = %" G_GINT64_FORMAT " AND adult = false", orchard),
			==, 1);
		shown = expect(fx, "title", one, 200);
		assert_holds(shown, "The Lantern Orchard");
		g_free(expect(fx, "art", one, 200));
		made = ask_movie(fx, robin, orchard, 200);
		assert_holds(made, "\"outcome\":\"made\"");
	}
}

/*
 * Scenario: a kind that cannot be asked for (review of P2, M6).  While the TV
 * module is off, a series is a number never given for title and art, as it
 * is not offered by search and browse.
 */
static void
test_kind_off(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	gint64 harbour = series(fx, AXIS_TEST_REQUESTS_HARBOUR);
	gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);
	g_autofree gchar *of_series = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT "}", robin, harbour);
	g_autofree gchar *of_film = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT "}", robin, orchard);
	g_autofree gchar *never = g_strdup_printf("{\"proof\":\"%s\",\"id\":987654}", robin);
	g_autofree gchar *not_found = expect(fx, "title", never, 404);
	g_autofree gchar *no_art = expect(fx, "art", never, 404);

	g_free(expect(fx, "title", of_series, 200));
	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_TV_MODULE_ID, FALSE, &error));
	g_assert_no_error(error);
	g_assert_false(axis_requests_kind_on(fx->r->requests, AXIS_REQUEST_SERIES));
	{
		g_autofree gchar *a = expect(fx, "title", of_series, 404);
		g_autofree gchar *b = expect(fx, "art", of_series, 404);
		g_autofree gchar *hello = expect(fx, "hello", "{}", 200);

		g_assert_cmpstr(a, ==, not_found);
		g_assert_cmpstr(b, ==, no_art);
		assert_lacks(hello, "\"series\"");
	}
	/* A movie is answered as before. */
	g_free(expect(fx, "title", of_film, 200));
}

/*
 * Scenario: every operation's budgets (review of P2, S3).  A person has
 * AXIS_PORTAL_PERSON_OPS_A_MINUTE operations a minute, whatever they ask, and
 * a token AXIS_PORTAL_TOKEN_OPS_A_MINUTE; beyond either the answer is 429 with
 * the time to wait, the operation is not done, and the others are not held to
 * it.  Found by the security review (F2): a call that the person's budget
 * refused still spent the token's, so one person sending fast spent the
 * token's for everyone.  Now it costs the token nothing: robin sends twice
 * the token's budget beyond their own, and sam is still answered, as is
 * every operation the token has left.  The clock is stopped, so that the
 * counts are exact.
 */
#define MINUTE_US (G_GINT64_CONSTANT(60) * G_USEC_PER_SEC)

static void
test_operation_budgets(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *robin = NULL;
	g_autofree gchar *sam = NULL;
	g_autofree gchar *robin_body = NULL;
	g_autofree gchar *sam_body = NULL;
	g_autofree gchar *second = NULL;
	gint64 second_id = 0;
	gint64 now = axis_portal_api_now(fx->api);
	/* What the token's budget gets back while robin's gets one. */
	gint64 refilled = (MINUTE_US / AXIS_PORTAL_PERSON_OPS_A_MINUTE) / (MINUTE_US / AXIS_PORTAL_TOKEN_OPS_A_MINUTE);
	AxisTestReply reply;
	/* What the token's budget has spent: every operation but those the
	 * person's budget refused. */
	gint64 used = 0;
	gint64 i;

	axis_portal_api_freeze_clock(fx->api, now);
	/* (The two logins are the token's first two operations.) */
	robin = login(fx, "robin", ROBIN_PASSWORD);
	sam = login(fx, "sam", SAM_PASSWORD);
	robin_body = proof_body(robin);
	sam_body = proof_body(sam);
	used = 2;
	/* A person's: every operation with their proof takes one, a body that
	 * is not the operation's too. */
	for (i = 0; i < AXIS_PORTAL_PERSON_OPS_A_MINUTE; i++) {
		if (i % 2 == 0) {
			g_free(expect(fx, "whoami", robin_body, 200));
		} else {
			g_autofree gchar *wrong = g_strdup_printf("{\"proof\":\"%s\",\"user\":\"sam\"}", robin);

			g_free(expect(fx, "requests", wrong, 422));
		}
		used++;
	}
	reply = call(fx, "whoami", robin_body);
	assert_status(&reply, 429);
	assert_api_reply(&reply);
	assert_holds(reply.body, "\"error\":\"person-limit\"");
	assert_holds(reply.body, "\"wait\":");
	g_assert_nonnull(axis_test_reply_header(&reply, "Retry-After"));
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *list = expect(fx, "requests", robin_body, 429);

		assert_holds(list, "person-limit");
	}
	/* robin goes on, far beyond their own budget: twice the token's in the
	 * same moment, every one refused by robin's, none taken from the
	 * token's. */
	for (i = 0; i < 2 * AXIS_PORTAL_TOKEN_OPS_A_MINUTE; i++) {
		g_autofree gchar *refused = expect(fx, i % 2 == 0 ? "whoami" : "requests", robin_body, 429);

		assert_holds(refused, "\"error\":\"person-limit\"");
	}
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*robin used the budget of*"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*portal token used its budget*"), ==, 0);
	/* sam is not held to robin's, nor is the token, and robin's comes back
	 * a little at a time: one each minute / the budget. */
	g_free(expect(fx, "whoami", sam_body, 200));
	used++;
	axis_portal_api_freeze_clock(fx->api, now + MINUTE_US / AXIS_PORTAL_PERSON_OPS_A_MINUTE);
	g_free(expect(fx, "whoami", robin_body, 200));
	g_free(expect(fx, "whoami", robin_body, 429));
	used++;

	/* A token's: what is left of its minute (and of what came back in the
	 * moment above), then 429 for anything it asks, hello and login too;
	 * another token is not held to it. */
	g_assert_cmpint(refilled, >=, 1);
	for (i = used; i < AXIS_PORTAL_TOKEN_OPS_A_MINUTE + refilled; i++)
		g_free(expect(fx, "hello", "{}", 200));
	{
		g_autofree gchar *body = login_body("sam", SAM_PASSWORD, "198.51.100.20");
		g_autofree gchar *a = expect(fx, "hello", "{}", 429);
		g_autofree gchar *b = expect(fx, "login", body, 429);
		g_autofree gchar *c = expect(fx, "whoami", sam_body, 429);

		assert_holds(a, "\"error\":\"token-limit\"");
		assert_holds(b, "\"error\":\"token-limit\"");
		assert_holds(c, "\"error\":\"token-limit\"");
	}
	g_assert_true(axis_portal_tokens_create(fx->tokens, fx->r->t->pool, "root", &second, &second_id, &error));
	g_assert_no_error(error);
	reply = send_to(fx, fx->portal_port, "POST", API "whoami", second, NULL, sam_body, NULL);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	axis_secret_free(g_steal_pointer(&second));
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*portal token used its budget*"), ==, 1);

	/* Two minutes later both are whole again. */
	axis_portal_api_freeze_clock(fx->api, now + 2 * MINUTE_US);
	g_free(expect(fx, "hello", "{}", 200));
	g_free(expect(fx, "whoami", robin_body, 200));
	axis_portal_api_freeze_clock(fx->api, 0);
}

/*
 * Found by the security review (F5): 120 operations a minute for a person
 * refused the posters of the sixth home page in a minute whose posters the
 * portal did not hold.  Such a page is hello, browse and 20 art (22
 * operations), with whoami at most every 30 seconds: ten of them in one
 * stopped minute, 222 operations, are all answered.
 */
static void
test_home_page_budget(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *robin = NULL;
	g_autofree gchar *who = NULL;
	g_autofree gchar *browse = NULL;
	gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);
	gint64 now = axis_portal_api_now(fx->api);
	guint page;
	guint k;

	axis_portal_api_freeze_clock(fx->api, now);
	robin = login(fx, "robin", ROBIN_PASSWORD);
	who = proof_body(robin);
	browse = g_strdup_printf("{\"proof\":\"%s\",\"list\":\"popular\",\"kind\":\"movie\"}", robin);
	for (page = 0; page < 10; page++) {
		if (page % 5 == 0)
			g_free(expect(fx, "whoami", who, 200));
		g_free(expect(fx, "hello", "{}", 200));
		g_free(expect(fx, "browse", browse, 200));
		for (k = 0; k < 20; k++) {
			g_autofree gchar *art = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT "}", robin, orchard);
			AxisTestReply reply = call(fx, "art", art);

			/* (The fixture holds no picture for it: 404, an operation
			 * all the same.) */
			if (reply.status == 429)
				g_error("poster %u of page %u was refused:\n%s", k, page, reply.body);
			axis_test_reply_clear(&reply);
		}
	}
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*used the budget of*"), ==, 0);
	axis_portal_api_freeze_clock(fx->api, 0);
}

/*
 * Found by the security review (F4): a follower was told when the person who
 * made the request asked for it.  Following shows a request, and a follower
 * is now told when they asked (began to follow), and of a change no time
 * before that (a waiting request's changed_at was when it was made); the
 * person who made it is told when they did.
 */
static void
test_follower_asked_at(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	g_autofree gchar *sam = login(fx, "sam", SAM_PASSWORD);
	g_autofree gchar *robin_list = proof_body(robin);
	g_autofree gchar *sam_list = proof_body(sam);
	g_autofree gchar *made = NULL;
	g_autofree gchar *followed = NULL;
	g_autofree gchar *of_sam = NULL;
	g_autofree gchar *of_robin = NULL;
	g_autofree gchar *made_at = g_strdup_printf("\"asked_at\":%" G_GINT64_FORMAT ",",
		AXIS_TEST_REQUESTS_NOW_US / G_USEC_PER_SEC);
	g_autofree gchar *followed_at = g_strdup_printf("\"asked_at\":%" G_GINT64_FORMAT ",",
		(AXIS_TEST_REQUESTS_NOW_US + 2 * G_TIME_SPAN_HOUR) / G_USEC_PER_SEC);
	g_autofree gchar *made_changed = g_strdup_printf("\"changed_at\":%" G_GINT64_FORMAT "}",
		AXIS_TEST_REQUESTS_NOW_US / G_USEC_PER_SEC);
	g_autofree gchar *followed_changed = g_strdup_printf("\"changed_at\":%" G_GINT64_FORMAT "}",
		(AXIS_TEST_REQUESTS_NOW_US + 2 * G_TIME_SPAN_HOUR) / G_USEC_PER_SEC);
	g_autofree gchar *made_time = g_strdup_printf("%" G_GINT64_FORMAT, AXIS_TEST_REQUESTS_NOW_US / G_USEC_PER_SEC);
	gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);

	made = ask_movie(fx, sam, orchard, 200);
	assert_holds(made, "\"outcome\":\"made\"");
	axis_requests_set_clock(fx->r->requests, AXIS_TEST_REQUESTS_NOW_US + 2 * G_TIME_SPAN_HOUR);
	followed = ask_movie(fx, robin, orchard, 200);
	assert_holds(followed, "\"outcome\":\"followed\"");
	of_robin = expect(fx, "requests", robin_list, 200);
	assert_holds(of_robin, "\"mine\":\"followed\"");
	assert_holds(of_robin, followed_at);
	assert_holds(of_robin, followed_changed);
	/* No time of sam's at all. */
	assert_lacks(of_robin, made_time);
	of_sam = expect(fx, "requests", sam_list, 200);
	assert_holds(of_sam, "\"mine\":\"made\"");
	assert_holds(of_sam, made_at);
	assert_holds(of_sam, made_changed);
	axis_requests_set_clock(fx->r->requests, AXIS_TEST_REQUESTS_NOW_US);
}

/* The engine's own password work, held until the test lets it go. */
typedef struct
{
	GMutex   lock;
	GCond    cond;
	gboolean open;
	guint    after;
} Blocker;

static void
blocked_work(
	AxisWebAuth *auth,
	gpointer     data
){
	Blocker *blocker = data;

	g_mutex_lock(&blocker->lock);
	while (!blocker->open)
		g_cond_wait(&blocker->cond, &blocker->lock);
	g_mutex_unlock(&blocker->lock);
}

static void
blocked_after(
	AxisWebAuth *auth,
	gpointer     data,
	gboolean     skipped
){
	Blocker *blocker = data;

	blocker->after++;
}

/*
 * A login through the portal while the engine's own queue of password work is
 * full (review of P2, "could not be judged"): the login is answered busy
 * before the handler returns its deferred response, and htmx-glib writes that
 * answer then.  The request is answered at once, 503 with a time to wait, and
 * does not hang; no hash is begun, and nothing is left waiting.
 */
static void
test_engine_queue_full(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *body = login_body("robin", ROBIN_PASSWORD, "198.51.100.20");
	gboolean hashing = TRUE;
	AxisTestReply reply;
	Blocker blocker;
	guint queued = 0;
	guint hashes;
	gint64 began;

	memset(&blocker, 0, sizeof(blocker));
	g_mutex_init(&blocker.lock);
	g_cond_init(&blocker.cond);
	axis_web_auth_wait_writes(fx->auth);
	while (g_main_context_iteration(NULL, FALSE))
		;
	while (axis_web_auth_run(fx->auth, blocked_work, blocked_after, &blocker))
		queued++;
	/* Nothing else was waiting: the whole queue is the test's. */
	g_assert_cmpuint(queued, ==, AXIS_WEB_AUTH_MAX_PENDING);

	hashes = axis_password_verify_count();
	began = g_get_monotonic_time();
	reply = call(fx, "login", body);
	assert_status(&reply, 503);
	assert_api_reply(&reply);
	assert_holds(reply.body, "\"error\":\"busy\"");
	g_assert_nonnull(axis_test_reply_header(&reply, "Retry-After"));
	axis_test_reply_clear(&reply);
	g_assert_cmpint(g_get_monotonic_time() - began, <, 10 * G_USEC_PER_SEC);
	g_assert_cmpuint(axis_password_verify_count(), ==, hashes);
	g_assert_cmpuint(axis_web_auth_portal_waiting(fx->auth, &hashing), ==, 0);
	g_assert_false(hashing);
	/* The other operations are answered meanwhile. */
	g_free(expect(fx, "hello", "{}", 200));

	/* The engine's work goes on; then a login is answered as before. */
	g_mutex_lock(&blocker.lock);
	blocker.open = TRUE;
	g_cond_broadcast(&blocker.cond);
	g_mutex_unlock(&blocker.lock);
	while (blocker.after < queued)
		g_main_context_iteration(NULL, TRUE);
	g_free(login(fx, "robin", ROBIN_PASSWORD));
	g_mutex_clear(&blocker.lock);
	g_cond_clear(&blocker.cond);
}

/*
 * Scenarios (web-auth, slice P4, after its review): A login from one of the
 * portal's addresses; Another address; Nothing is learnt and nothing
 * expires.  The portal's address is 127.0.0.1 because the configuration
 * says so, not because anything called from it: with no request made to the
 * portal API at all, the administrator's right password is refused at the
 * engine's login from that address as a wrong one is, without a hash and
 * without a session, and still two days later; the same administrator logs
 * in from another address, directly and with no proxy between, and a session
 * that existed goes on.  The log says why once, then once a minute at most,
 * and the page "Request portal" shows when it last happened.
 */
static void
test_portal_peers_login(Fixture *fx, gconstpointer data)
{
	static const gchar *const names_portal[] = { "X-Forwarded-For", "203.0.113.9, 127.0.0.1", NULL };
	g_autofree gchar *before = NULL;
	g_autofree gchar *cookies = NULL;
	AxisTestReply reply;
	guint hashes;
	guint i;

	/* A person's desk is not the portal's address: accepted, with the plain
	 * cookie of a direct login over http. */
	reply = engine_login(fx, "root", ADMIN_PASSWORD);
	assert_status(&reply, 303);
	before = cookies_after(&reply);
	axis_test_reply_clear(&reply);
	g_assert_nonnull(strstr(before, "axis_session="));
	g_assert_null(strstr(before, "__Host-"));
	g_assert_cmpuint(axis_web_auth_portal_logins_barred(fx->auth, NULL), ==, 0);
	reply = axis_test_web_request(fx->people, fx->port, "GET", "/admin/portal", before, NULL, NULL);
	assert_status(&reply, 200);
	assert_holds(reply.body, "AXIS_PORTAL_PEERS in the environment): 127.0.0.1. The portal API answers these addresses "
		"and no other.");
	assert_holds(reply.body, "No login to Axis was refused for coming from one of these addresses since Axis started.");
	assert_lacks(reply.body, "The portal&#39;s addresses are not set");
	assert_lacks(reply.body, "share an address");
	axis_test_reply_clear(&reply);

	/* The administrator's right password, from the portal's address: the
	 * answer of a wrong one, no hash, no session.  The portal has asked the
	 * daemon nothing yet.  More often than a username's free failures: no
	 * count is touched by it. */
	hashes = axis_password_verify_count();
	for (i = 0; i < AXIS_AUTH_USER_FREE_FAILURES + 3; i++) {
		reply = engine_login_from(fx, fx->session, "root", ADMIN_PASSWORD, NULL);
		assert_status(&reply, 401);
		assert_holds(reply.body, "The username or password is incorrect.");
		cookies = cookies_after(&reply);
		g_assert_null(strstr(cookies, "axis_session="));
		g_clear_pointer(&cookies, g_free);
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpuint(axis_password_verify_count(), ==, hashes);
	g_assert_cmpuint(axis_web_auth_portal_logins_barred(fx->auth, NULL), ==, AXIS_AUTH_USER_FREE_FAILURES + 3);
	/* One line that names the rule and the setting, not one for each. */
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*audit: login refused: the connection came from "
		"127.0.0.1, one of the request portal's addresses (server.portal_peers, AXIS_PORTAL_PEERS)*"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*audit: login refused*more such refusals*"), ==, 0);
	/* A wrong password from somewhere else reads the same. */
	reply = engine_login(fx, "uma", "not-umas-password-at-all");
	assert_status(&reply, 401);
	assert_holds(reply.body, "The username or password is incorrect.");
	axis_test_reply_clear(&reply);

	/* The session that existed is not affected, wherever it is used from. */
	reply = axis_test_web_request(fx->session, fx->port, "GET", "/admin/users", before, NULL, NULL);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	/* The page says when, so that an administrator who did it to themselves
	 * finds the reason. */
	reply = axis_test_web_request(fx->people, fx->port, "GET", "/admin/portal", before, NULL, NULL);
	assert_status(&reply, 200);
	assert_holds(reply.body, "A login to Axis from one of the portal&#39;s addresses was last refused ");
	assert_holds(reply.body, "(8 since Axis started)");
	axis_test_reply_clear(&reply);

	/* Another address: the same administrator logs in, at once. */
	reply = engine_login(fx, "root", ADMIN_PASSWORD);
	assert_status(&reply, 303);
	cookies = cookies_after(&reply);
	g_assert_nonnull(strstr(cookies, "axis_session="));
	g_clear_pointer(&cookies, g_free);
	axis_test_reply_clear(&reply);

	/* Nothing expires: two days on, with the portal silent throughout, the
	 * address is the portal's still.  The log's next line counts the ones it
	 * left out. */
	axis_web_auth_set_time_offset(fx->auth, G_GINT64_CONSTANT(48) * 3600 * G_USEC_PER_SEC);
	reply = engine_login_from(fx, fx->session, "root", ADMIN_PASSWORD, NULL);
	assert_status(&reply, 401);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_password_verify_count(), ==, hashes + 2);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*audit: login refused: the connection came from "
		"127.0.0.1*(and 7 more such refusals since this was last said)"), ==, 1);
	/* And a portal that calls changes nothing either way. */
	g_free(expect(fx, "hello", "{}", 200));
	reply = engine_login(fx, "root", ADMIN_PASSWORD);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);

	/* A header that names the portal's address refuses the login whoever
	 * sent it: here nobody is a trusted proxy (a proxy whose name has not
	 * resolved yet is in that place), and the header is read all the same. */
	reply = engine_login_from(fx, fx->people, "root", ADMIN_PASSWORD, names_portal);
	assert_status(&reply, 401);
	assert_holds(reply.body, "The username or password is incorrect.");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_password_verify_count(), ==, hashes + 3);
}

/*
 * What the list holds is what was written, no wider: an address, a range to
 * its last address and not one further, an IPv4-mapped IPv6 address as its
 * IPv4 address, an IPv6 address alone and not its /64.  A host name is
 * refused and leaves the list as it was.
 */
static void
test_portal_peers_forms(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *address;
		gboolean     listed;
	} cases[] = {
		{ "127.0.0.1", TRUE }, { "::ffff:127.0.0.1", TRUE }, { "[::ffff:127.0.0.1]", TRUE }, { "127.0.0.2", FALSE },
		{ "::1", FALSE }, { "192.0.2.15", FALSE }, { "192.0.2.16", TRUE }, { "192.0.2.31", TRUE },
		{ "::ffff:192.0.2.31", TRUE }, { "192.0.2.32", FALSE }, { "172.30.2.3", TRUE }, { "172.30.2.2", FALSE },
		{ "2001:db8:1:2::7", TRUE }, { "2001:db8:1:2::8", FALSE }, { "2001:db8:1:2:aaaa::7", FALSE },
		{ "2001:db8:9::1", TRUE }, { "2001:db8:9:0:ffff:ffff:ffff:ffff", TRUE }, { "2001:db8:9:1::1", FALSE },
		{ "unknown", FALSE }, { "", FALSE }, { NULL, FALSE }
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *text = NULL;
	guint i;

	g_assert_true(axis_web_auth_set_portal_peers(fx->auth, "127.0.0.1, 192.0.2.20/28, ::ffff:172.30.2.3, "
		"2001:db8:1:2::7, 2001:db8:9::/64", &error));
	g_assert_no_error(error);
	text = axis_web_auth_portal_peers_text(fx->auth);
	g_assert_cmpstr(text, ==, "127.0.0.1, 192.0.2.16/28, 172.30.2.3, 2001:db8:1:2::7, 2001:db8:9::/64");
	g_assert_false(axis_web_auth_portal_peers_none(fx->auth));
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_test_message("%s", cases[i].address != NULL ? cases[i].address : "(null)");
		g_assert_true(axis_web_auth_portal_peer_listed(fx->auth, cases[i].address) == cases[i].listed);
		/* The login asks the same of the connection and of the client. */
		g_assert_true(axis_web_auth_portal_bars_login(fx->auth, cases[i].address, "198.51.100.1", NULL, "login") ==
			cases[i].listed);
		g_assert_true(axis_web_auth_portal_bars_login(fx->auth, "198.51.100.1", cases[i].address, NULL, "login") ==
			cases[i].listed);
		/* And of X-Forwarded-For, wherever in it the address stands. */
		if (cases[i].address != NULL) {
			g_autofree gchar *first = g_strdup_printf("%s, 203.0.113.5, 198.51.100.9", cases[i].address);
			g_autofree gchar *middle = g_strdup_printf("203.0.113.5,%s , 198.51.100.9", cases[i].address);
			g_autofree gchar *last = g_strdup_printf("203.0.113.5, unknown, , \t%s", cases[i].address);

			g_assert_true(axis_web_auth_portal_bars_login(fx->auth, "198.51.100.1", "198.51.100.2", first, "login") ==
				cases[i].listed);
			g_assert_true(axis_web_auth_portal_bars_login(fx->auth, "198.51.100.1", "198.51.100.2", middle, "login") ==
				cases[i].listed);
			g_assert_true(axis_web_auth_portal_bars_login(fx->auth, "198.51.100.1", "198.51.100.2", last, "login") ==
				cases[i].listed);
		}
	}
	g_assert_false(axis_web_auth_portal_bars_login(fx->auth, NULL, NULL, NULL, "login"));
	g_assert_false(axis_web_auth_portal_bars_login(fx->auth, "198.51.100.1", "198.51.100.2",
		"203.0.113.5, not an address, 127.0.0.1:443, 198.51.100.9", "login"));

	/* An IPv6 link-local address, which no list can name: taken for the
	 * portal's while there is a portal, as the connection's address, as the
	 * client's and anywhere in the header, with a zone or without. */
	{
		static const struct
		{
			const gchar *address;
			gboolean     link_local;
		} local[] = {
			{ "fe80::1", TRUE }, { "[fe80::1]", TRUE }, { "fe80::2%eth1", TRUE },
			{ "[fe80::1%eth1]", TRUE }, { "febf:ffff::1", TRUE }, { "FE80::A", TRUE }, { "fec0::1", FALSE },
			{ "fe7f::1", FALSE }, { "fe80::1%", FALSE }, { "%eth1", FALSE }, { "fe80::1%eth1]", FALSE },
			{ "169.254.7.7", FALSE }, { "::ffff:169.254.7.7", FALSE }, { "198.51.100.3%eth1", FALSE },
			{ "2001:db8:5::1", FALSE }, { "fc00::1", FALSE }
		};

		for (i = 0; i < G_N_ELEMENTS(local); i++) {
			g_autofree gchar *header = g_strdup_printf("203.0.113.5, %s", local[i].address);

			g_test_message("%s", local[i].address);
			g_assert_true(axis_web_auth_portal_bars_login(fx->auth, local[i].address, "198.51.100.1", NULL, "login") ==
				local[i].link_local);
			g_assert_true(axis_web_auth_portal_bars_login(fx->auth, "198.51.100.1", local[i].address, NULL, "login") ==
				local[i].link_local);
			g_assert_true(axis_web_auth_portal_bars_login(fx->auth, "198.51.100.1", "198.51.100.2", header, "login") ==
				local[i].link_local);
			/* (The portal listener's own question is the list's, no wider.) */
			g_assert_false(axis_web_auth_portal_peer_listed(fx->auth, local[i].address));
		}
	}

	g_assert_false(axis_web_auth_set_portal_peers(fx->auth, "127.0.0.1, axis-portal", &error));
	g_assert_error(error, AXIS_PROXY_ERROR, AXIS_PROXY_ERROR_INVALID);
	g_clear_error(&error);
	g_assert_false(axis_web_auth_set_portal_peers(fx->auth, "0.0.0.0/0", &error));
	g_clear_error(&error);
	g_clear_pointer(&text, g_free);
	text = axis_web_auth_portal_peers_text(fx->auth);
	g_assert_cmpstr(text, ==, "127.0.0.1, 192.0.2.16/28, 172.30.2.3, 2001:db8:1:2::7, 2001:db8:9::/64");

	g_assert_true(axis_web_auth_set_portal_peers(fx->auth, "", &error));
	g_assert_true(axis_web_auth_portal_peers_none(fx->auth));
	g_assert_false(axis_web_auth_portal_peer_listed(fx->auth, "127.0.0.1"));
	/* No portal: nobody is refused for an address, a link-local one neither. */
	g_assert_false(axis_web_auth_portal_bars_login(fx->auth, "fe80::1", "fe80::2", "fe80::3%eth1, 127.0.0.1", "login"));
}

/*
 * Scenarios (web-auth, slice P4, after its review): The client a trusted
 * proxy names is the portal's; A forged X-Forwarded-For from the portal's
 * own address; The portal's addresses and the trusted proxies overlap.  The
 * daemon believes two proxies, 127.0.0.1 and 127.0.0.2.
 */
static void
test_portal_peers_forwarded(Fixture *fx, gconstpointer data)
{
	static const gchar *const from_portal[] = { "X-Forwarded-For", "198.51.100.20", "X-Forwarded-Proto", "https", NULL };
	static const gchar *const from_mapped[] = { "X-Forwarded-For", "::ffff:198.51.100.20", NULL };
	static const gchar *const from_desk[] = { "X-Forwarded-For", "198.51.100.21", "X-Forwarded-Proto", "https", NULL };
	static const gchar *const forged[] = { "X-Forwarded-For", "198.51.100.7", NULL };
	static const gchar *const appended[] = { "X-Forwarded-For", "198.51.100.7, 127.0.0.1", NULL };
	static const gchar *const chain[] = { "X-Forwarded-For", "198.51.100.7, 198.51.100.20, 127.0.0.1", NULL };
	static const gchar *const beyond[] = { "X-Forwarded-For", "198.51.100.20, 203.0.113.9, 127.0.0.1", NULL };
	static const gchar *const link_local[] = { "X-Forwarded-For", "fe80::2%eth1", NULL };
	static const gchar *const clean_chain[] = { "X-Forwarded-For", "198.51.100.7, 198.51.100.21, 127.0.0.1", NULL };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *admin = NULL;
	g_autofree gchar *cookies = NULL;
	g_autofree gchar *peer = NULL;
	g_autofree gchar *proxy = NULL;
	AxisTestReply reply;
	guint hashes;

	/* The portal is somewhere else, and reaches the engine's login through
	 * the reverse proxy administrators use (the way Traefik would carry it):
	 * the connection is the proxy's, the client is the portal's, refused. */
	g_assert_true(axis_web_auth_set_portal_peers(fx->auth, "198.51.100.20", &error));
	g_assert_no_error(error);
	g_assert_false(axis_web_auth_portal_peers_overlap(fx->auth, NULL, NULL));
	hashes = axis_password_verify_count();
	reply = engine_login_from(fx, fx->people, "root", ADMIN_PASSWORD, from_portal);
	assert_status(&reply, 401);
	assert_holds(reply.body, "The username or password is incorrect.");
	cookies = cookies_after(&reply);
	g_assert_null(strstr(cookies, "axis_session="));
	g_clear_pointer(&cookies, g_free);
	axis_test_reply_clear(&reply);
	reply = engine_login_from(fx, fx->session, "root", ADMIN_PASSWORD, from_mapped);
	assert_status(&reply, 401);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_password_verify_count(), ==, hashes);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*audit: login refused: the client 198.51.100.20, as a "
		"trusted proxy names it, is one of the request portal's addresses*"), ==, 1);
	/* Through the same proxy from the address beside it: accepted. */
	reply = engine_login_from(fx, fx->people, "root", ADMIN_PASSWORD, from_desk);
	assert_status(&reply, 303);
	admin = cookies_after(&reply);
	g_assert_nonnull(strstr(admin, "__Host-axis_session="));
	axis_test_reply_clear(&reply);
	/* Nothing overlaps: no notice. */
	axis_test_web_read_attention(fx->web);
	reply = axis_test_web_request(fx->people, fx->port, "GET", "/attention", admin, from_desk, NULL);
	assert_status(&reply, 200);
	assert_lacks(reply.body, "share an address");
	axis_test_reply_clear(&reply);

	/* The portal's own address is also a listed proxy's (the review's S1: a
	 * pod network trusted whole).  What it forwards cannot take its own
	 * address away: the connection is asked too. */
	g_assert_true(axis_web_auth_set_portal_peers(fx->auth, PORTAL_ADDRESS, &error));
	g_assert_no_error(error);
	/* (Two minutes on, so that the log has a line for the next refusal.) */
	axis_web_auth_set_time_offset(fx->auth, G_GINT64_CONSTANT(120) * G_USEC_PER_SEC);
	hashes = axis_password_verify_count();
	reply = engine_login_from(fx, fx->session, "root", ADMIN_PASSWORD, forged);
	assert_status(&reply, 401);
	assert_holds(reply.body, "The username or password is incorrect.");
	cookies = cookies_after(&reply);
	g_assert_null(strstr(cookies, "axis_session="));
	g_clear_pointer(&cookies, g_free);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_password_verify_count(), ==, hashes);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*audit: login refused: the connection came from "
		"127.0.0.1*whatever is forwarded*"), ==, 1);
	/* The forged address was not let in by another door either: it holds no
	 * failure, and the same password from the other proxy, for a client that
	 * is nobody's, opens a session. */
	reply = engine_login_from(fx, fx->people, "root", ADMIN_PASSWORD, forged);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);

	/* A proxy that adds to X-Forwarded-For instead of replacing it (the
	 * second review's S2).  The portal, at an address that is a trusted
	 * proxy's as well, sends a made-up client to the proxy administrators
	 * use; that proxy puts the portal's address after it.  The walk steps
	 * over the portal's address, as over any trusted one, and stops at the
	 * made-up client: the client is nobody's and the connection is the
	 * proxy's.  The header still names the portal, and that refuses it. */
	axis_web_auth_set_time_offset(fx->auth, G_GINT64_CONSTANT(240) * G_USEC_PER_SEC);
	hashes = axis_password_verify_count();
	reply = engine_login_from(fx, fx->people, "root", ADMIN_PASSWORD, appended);
	assert_status(&reply, 401);
	assert_holds(reply.body, "The username or password is incorrect.");
	cookies = cookies_after(&reply);
	g_assert_null(strstr(cookies, "axis_session="));
	g_clear_pointer(&cookies, g_free);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_password_verify_count(), ==, hashes);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*audit: login refused: X-Forwarded-For names 127.0.0.1, "
		"one of the request portal's addresses*whoever sent the header*The connection itself came from 127.0.0.*, "
		"and the client, as the trusted proxies name it, is 198.51.100.7*"), ==, 1);
	/* The same chain with the portal elsewhere, two proxies deep, and beyond
	 * where the walk stops: an entry in front of the first address that is
	 * not a proxy's is read too. */
	g_assert_true(axis_web_auth_set_portal_peers(fx->auth, "198.51.100.20", &error));
	g_assert_no_error(error);
	reply = engine_login_from(fx, fx->people, "root", ADMIN_PASSWORD, chain);
	assert_status(&reply, 401);
	axis_test_reply_clear(&reply);
	reply = engine_login_from(fx, fx->people, "root", ADMIN_PASSWORD, beyond);
	assert_status(&reply, 401);
	axis_test_reply_clear(&reply);
	/* Reached over an IPv6 link-local address, the proxy writes its client
	 * with a zone, which is no address to the walk: the client would be the
	 * proxy itself.  Refused, and the zone's text is not in the log. */
	axis_web_auth_set_time_offset(fx->auth, G_GINT64_CONSTANT(360) * G_USEC_PER_SEC);
	reply = engine_login_from(fx, fx->people, "root", ADMIN_PASSWORD, link_local);
	assert_status(&reply, 401);
	assert_holds(reply.body, "The username or password is incorrect.");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_password_verify_count(), ==, hashes);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*audit: login refused: it came from or by way of "
		"fe80::2, an IPv6 link-local address*The connection itself came from 127.0.0.*, and the client, as the "
		"trusted proxies name it, is *"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*eth1*"), ==, 0);
	/* A chain that names neither: accepted. */
	reply = engine_login_from(fx, fx->people, "root", ADMIN_PASSWORD, clean_chain);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	g_assert_true(axis_web_auth_set_portal_peers(fx->auth, PORTAL_ADDRESS, &error));
	g_assert_no_error(error);

	/* That overlap is an administrator's mistake, and is said: by the
	 * function the daemon asks at start, under "Worth a look", and on the
	 * page. */
	g_assert_true(axis_web_auth_portal_peers_overlap(fx->auth, &peer, &proxy));
	g_assert_cmpstr(peer, ==, "127.0.0.1");
	g_assert_cmpstr(proxy, ==, "127.0.0.1");
	axis_test_web_read_attention(fx->web);
	reply = axis_test_web_request(fx->people, fx->port, "GET", "/attention", admin, from_desk, NULL);
	assert_status(&reply, 200);
	assert_holds(reply.body, "Worth a look");
	assert_holds(reply.body, "The request portal and a trusted reverse proxy share an address: 127.0.0.1 is among the "
		"portal&#39;s addresses (portal_peers) and 127.0.0.1 among the trusted proxies.");
	assert_holds(reply.body, "List only the proxy&#39;s own addresses in trusted_proxies and only the portal&#39;s own in "
		"portal_peers");
	assert_holds(reply.body, "href=\"/admin/portal\"");
	axis_test_reply_clear(&reply);
	reply = axis_test_web_request(fx->people, fx->port, "GET", "/admin/portal", admin, from_desk, NULL);
	assert_status(&reply, 200);
	assert_holds(reply.body, "they share an address. A login to Axis that arrives from an address in both is refused");
	axis_test_reply_clear(&reply);
}

static gchar *
token_use(Fixture *fx)
{
	return Q("SELECT coalesce(last_used_at::text, 'never') || ' ' || coalesce(last_address, '-') FROM portal_token"
		" WHERE id = %" G_GINT64_FORMAT, fx->token_id);
}

/*
 * Scenarios (portal, slice P4, after its review): Only the portal's
 * addresses; A valid token from another address; The portal's addresses are
 * not set.  The portal listener answers 127.0.0.1 alone.  From 127.0.0.2
 * every request gets one answer, whether its token is right, wrong or
 * absent, before the token is looked at: nothing is counted for the address
 * and the token is not marked used.  The listener reads no forwarding header,
 * from an address it refuses or from the portal's.  With the list empty it
 * answers 503 to everyone, and the page says why.
 */
static void
test_portal_peers_gate(Fixture *fx, gconstpointer data)
{
	static const gchar *const claims_portal[] = { "X-Forwarded-For", PORTAL_ADDRESS, NULL };
	static const gchar *const claims_other[] = { "X-Forwarded-For", "198.51.100.9", NULL };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *admin = engine_session(fx, "root", ADMIN_PASSWORD);
	g_autofree gchar *unused = token_use(fx);
	g_autofree gchar *used = NULL;
	g_autofree gchar *refused = NULL;
	AxisTestReply reply;
	guint i;

	g_assert_cmpstr(unused, ==, "never -");
	/* Outside the list, with the right token: refused, and the body is the
	 * one every other request from there gets. */
	reply = send_over(fx->people, fx->portal_port, "POST", API "hello", fx->token, NULL, "{}", NULL);
	assert_status(&reply, 403);
	assert_api_reply(&reply);
	assert_holds(reply.body, "\"error\":\"not-a-portal\"");
	g_assert_null(axis_test_reply_header(&reply, "WWW-Authenticate"));
	refused = g_strdup(reply.body);
	axis_test_reply_clear(&reply);
	/* A wrong token, far more often than an address may send one: the same
	 * answer each time, never a wait.  Nothing was counted. */
	for (i = 0; i < AXIS_PORTAL_TOKEN_FREE_FAILURES + 10; i++) {
		reply = send_over(fx->people, fx->portal_port, "POST", API "hello", "zz-not-a-token", NULL, "{}", NULL);
		assert_status(&reply, 403);
		g_assert_cmpstr(reply.body, ==, refused);
		g_assert_null(axis_test_reply_header(&reply, "Retry-After"));
		axis_test_reply_clear(&reply);
	}
	/* No token, another path, another method, a query, what a browser
	 * sends, a login: the same. */
	reply = send_over(fx->people, fx->portal_port, "POST", API "hello", NULL, NULL, "{}", NULL);
	assert_status(&reply, 403);
	g_assert_cmpstr(reply.body, ==, refused);
	axis_test_reply_clear(&reply);
	reply = send_over(fx->people, fx->portal_port, "GET", "/healthz?x=1", fx->token, NULL, NULL, NULL);
	assert_status(&reply, 403);
	g_assert_cmpstr(reply.body, ==, refused);
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *body = login_body("robin", ROBIN_PASSWORD, "203.0.113.9");
		guint hashes = axis_password_verify_count();

		reply = send_over(fx->people, fx->portal_port, "POST", API "login", fx->token, NULL, body, NULL);
		assert_status(&reply, 403);
		g_assert_cmpstr(reply.body, ==, refused);
		axis_test_reply_clear(&reply);
		g_assert_cmpuint(axis_password_verify_count(), ==, hashes);
	}
	/* The listener reads no forwarding header: an address outside the list
	 * that says it is the portal is outside the list. */
	reply = send_over(fx->people, fx->portal_port, "POST", API "hello", fx->token, NULL, "{}", claims_portal);
	assert_status(&reply, 403);
	g_assert_cmpstr(reply.body, ==, refused);
	axis_test_reply_clear(&reply);
	/* The token was looked at by none of these: it is as unused as it was. */
	while (g_main_context_iteration(NULL, FALSE))
		;
	used = token_use(fx);
	g_assert_cmpstr(used, ==, unused);
	g_clear_pointer(&used, g_free);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*carried a token that is not a portal's*"), ==, 0);
	/* Written down once, with the address to list. */
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*portal API: a connection from 127.0.0.2 was refused "
		"before its token was looked at*AXIS_PORTAL_PEERS*"), ==, 1);

	/* From the portal's address the API answers; and there, too, what is
	 * forwarded is not read: the token was used from 127.0.0.1, whatever the
	 * request said of where it came from. */
	reply = send_to(fx, fx->portal_port, "POST", API "hello", "zz-not-a-token", NULL, "{}", NULL);
	assert_status(&reply, 401);
	axis_test_reply_clear(&reply);
	reply = send_to(fx, fx->portal_port, "POST", API "hello", fx->token, NULL, "{}", claims_other);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	for (i = 0; i < 200; i++) {
		g_clear_pointer(&used, g_free);
		used = token_use(fx);
		if (g_strcmp0(used, unused) != 0)
			break;
		g_usleep(10000);
		while (g_main_context_iteration(NULL, FALSE))
			;
	}
	g_assert_true(g_str_has_suffix(used, " 127.0.0.1"));
	assert_lacks(used, "198.51.100.9");

	/* That nothing was counted for the address that was refused: once it is
	 * listed, its first wrong token is its first (401, not the wait that
	 * twenty wrong tokens would have earned it), and its right one works. */
	g_assert_true(axis_web_auth_set_portal_peers(fx->auth, PORTAL_ADDRESS ", " PEOPLE_ADDRESS, &error));
	g_assert_no_error(error);
	reply = send_over(fx->people, fx->portal_port, "POST", API "hello", "zz-not-a-token", NULL, "{}", NULL);
	assert_status(&reply, 401);
	axis_test_reply_clear(&reply);
	reply = send_over(fx->people, fx->portal_port, "POST", API "hello", fx->token, NULL, "{}", NULL);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);

	/* The list is empty: nobody is the portal, and everyone is told the
	 * same, the portal's own address and a right token included. */
	g_assert_true(axis_web_auth_set_portal_peers(fx->auth, "", &error));
	g_assert_no_error(error);
	reply = send_to(fx, fx->portal_port, "POST", API "hello", fx->token, NULL, "{}", NULL);
	assert_status(&reply, 503);
	assert_api_reply(&reply);
	assert_holds(reply.body, "\"error\":\"portal-peers\"");
	assert_holds(reply.body, "AXIS_PORTAL_PEERS");
	g_clear_pointer(&refused, g_free);
	refused = g_strdup(reply.body);
	axis_test_reply_clear(&reply);
	reply = send_over(fx->people, fx->portal_port, "POST", API "hello", "zz-not-a-token", NULL, "{}", NULL);
	assert_status(&reply, 503);
	g_assert_cmpstr(reply.body, ==, refused);
	axis_test_reply_clear(&reply);
	reply = send_to(fx, fx->portal_port, "GET", "/", NULL, NULL, NULL, NULL);
	assert_status(&reply, 503);
	g_assert_cmpstr(reply.body, ==, refused);
	axis_test_reply_clear(&reply);
	/* The page says so in plain words, and how to set them. */
	reply = axis_test_web_request(fx->people, fx->port, "GET", "/admin/portal", admin, NULL, NULL);
	assert_status(&reply, 200);
	assert_holds(reply.body, "The portal&#39;s addresses are not set, so the portal API answers nobody: every request "
		"to it gets 503.");
	assert_holds(reply.body, "Set portal_peers in the [server] section of the configuration file, or AXIS_PORTAL_PEERS "
		"in the environment");
	axis_test_reply_clear(&reply);
	/* And with nobody named, nobody is refused at the login for it. */
	reply = engine_login_from(fx, fx->session, "root", ADMIN_PASSWORD, NULL);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
}

/*
 * The review's S3: a flow of failed logins that goes on is told of in each
 * of its hours.  Thirty failures fill the hour; from then on one login a
 * minute is admitted and fails, for three hours.  The hour's ceiling is
 * recorded as reached once at the start and once in each hour after: four
 * times, where "== the ceiling" recorded it once and let the notice lapse
 * while the guessing went on.
 */
static void
test_limit_sustained(Fixture *fx, gconstpointer data)
{
	guint minute;
	guint i;

	for (i = 0; i < AXIS_PORTAL_LOGIN_FAILURES_AN_HOUR; i++) {
		g_autofree gchar *name = g_strdup_printf("stranger%u", i);
		g_autofree gchar *address = g_strdup_printf("203.0.113.%u", i + 1);
		g_autofree gchar *body = login_body(name, "some-password-or-other", address);

		g_free(expect(fx, "login", body, 401));
	}
	g_assert_cmpuint(axis_requests_portal_limit_count(fx->r->requests, AXIS_REQUESTS_PORTAL_LIMIT_LOGINS, NULL), ==, 1);
	for (minute = 1; minute <= 180; minute++) {
		g_autofree gchar *name = g_strdup_printf("later%u", minute);
		g_autofree gchar *address = g_strdup_printf("198.51.100.%u", 1 + minute % 250);
		g_autofree gchar *body = login_body(name, "some-password-or-other", address);

		axis_web_auth_set_time_offset(fx->auth, (gint64)minute * 61 * G_USEC_PER_SEC);
		g_free(expect(fx, "login", body, 401));
		/* (The hour stays full throughout.) */
		g_assert_cmpuint(axis_web_auth_portal_failures(fx->auth), >=, AXIS_PORTAL_LOGIN_FAILURES_AN_HOUR);
		if (minute == 30)
			g_assert_cmpuint(axis_requests_portal_limit_count(fx->r->requests, AXIS_REQUESTS_PORTAL_LIMIT_LOGINS,
				NULL), ==, 1);
	}
	/* 180 minutes of 61 seconds: three hours and three minutes. */
	g_assert_cmpuint(axis_requests_portal_limit_count(fx->r->requests, AXIS_REQUESTS_PORTAL_LIMIT_LOGINS, NULL), ==, 4);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*the portal reached its limit of failed logins*"), ==, 4);
}

/*
 * Scenario (attention, slice P4): The portal reached a limit.  The hour's
 * ceiling of failed logins is reached twice, and the day's ceiling of
 * requests once: one notice under "Worth a look" says which and how often,
 * links to the page "Request portal" and names no account; the page shows
 * where the day and the hour stand.  Nobody but an administrator is shown
 * either.
 */
static void
test_limit_notice(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *admin = engine_session(fx, "root", ADMIN_PASSWORD);
	g_autofree gchar *uma = engine_session(fx, "uma", USER_PASSWORD);
	g_autofree gchar *sam = NULL;
	gint64 kiln = film(fx, AXIS_TEST_REQUESTS_KILN);
	gint64 bells = film(fx, AXIS_TEST_REQUESTS_BELLS);
	gint64 ledger = film(fx, AXIS_TEST_REQUESTS_LEDGER);
	AxisTestReply reply;
	guint round;
	guint i;

	/* Nothing reached: no notice, and the page says so. */
	axis_test_web_read_attention(fx->web);
	reply = axis_test_web_request(fx->session, fx->port, "GET", "/attention", admin, NULL, NULL);
	assert_status(&reply, 200);
	assert_lacks(reply.body, "The request portal reached");
	axis_test_reply_clear(&reply);
	reply = axis_test_web_request(fx->session, fx->port, "GET", "/admin/portal", admin, NULL, NULL);
	assert_status(&reply, 200);
	assert_holds(reply.body, "Requests made through the portal today count 0 of 30");
	assert_holds(reply.body, "Failed logins through the portal in the last hour: 0 of 30.");
	assert_holds(reply.body, "Neither limit was reached in the last 24 hours");
	assert_holds(reply.body, "had a security review");
	assert_holds(reply.body, "not by a person");
	assert_lacks(reply.body, "not been reviewed");
	assert_lacks(reply.body, "is not part of this version");
	axis_test_reply_clear(&reply);

	/* Twenty-nine failures reach nothing. */
	for (i = 0; i < AXIS_PORTAL_LOGIN_FAILURES_AN_HOUR - 1; i++) {
		g_autofree gchar *name = g_strdup_printf("stranger%u", i);
		g_autofree gchar *address = g_strdup_printf("203.0.113.%u", i + 1);
		g_autofree gchar *body = login_body(name, "some-password-or-other", address);

		g_free(expect(fx, "login", body, 401));
	}
	g_assert_cmpuint(axis_requests_portal_limit_count(fx->r->requests, AXIS_REQUESTS_PORTAL_LIMIT_LOGINS, NULL), ==, 0);

	/* The thirtieth reaches the hour's ceiling; the ones admitted beyond it
	 * reach nothing anew.  More than an hour later, thirty more: twice. */
	for (round = 0; round < 2; round++) {
		guint from = round == 0 ? AXIS_PORTAL_LOGIN_FAILURES_AN_HOUR - 1 : 0;

		axis_web_auth_set_time_offset(fx->auth, (gint64)round * 3700 * G_USEC_PER_SEC);
		for (i = from; i < AXIS_PORTAL_LOGIN_FAILURES_AN_HOUR; i++) {
			g_autofree gchar *name = g_strdup_printf("stranger%u-%u", round, i);
			g_autofree gchar *address = g_strdup_printf("203.0.113.%u", 100 + i);
			g_autofree gchar *body = login_body(name, "some-password-or-other", address);

			g_free(expect(fx, "login", body, 401));
		}
		g_assert_cmpuint(axis_requests_portal_limit_count(fx->r->requests, AXIS_REQUESTS_PORTAL_LIMIT_LOGINS, NULL),
			==, round + 1);
		{
			/* One more is admitted over the ceiling, and fails. */
			g_autofree gchar *body = login_body("stranger-more", "some-password-or-other", "203.0.113.250");

			g_free(expect(fx, "login", body, 401));
		}
		g_assert_cmpuint(axis_requests_portal_limit_count(fx->r->requests, AXIS_REQUESTS_PORTAL_LIMIT_LOGINS, NULL),
			==, round + 1);
	}
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*the portal reached its limit of failed logins*"), ==, 2);

	axis_test_web_read_attention(fx->web);
	reply = axis_test_web_request(fx->session, fx->port, "GET", "/attention", admin, NULL, NULL);
	assert_status(&reply, 200);
	assert_holds(reply.body, "Worth a look");
	assert_holds(reply.body, "The request portal reached its limit of failed logins in an hour twice in the last 24 "
		"hours.");
	assert_holds(reply.body, "href=\"/admin/portal\"");
	assert_holds(reply.body, "Open Request portal");
	/* It names no account: not one that failed, not one that exists. */
	assert_lacks(reply.body, "stranger");
	assert_lacks(reply.body, "robin");
	assert_lacks(reply.body, "203.0.113.");
	axis_test_reply_clear(&reply);

	/* The day's ceiling, reached by the first request it refuses; the ones
	 * refused after it on the same day reach nothing anew.  (A remembered
	 * device is not held to the hour's ceiling, but sam has none: the hour
	 * is waited out.) */
	axis_web_auth_set_time_offset(fx->auth, G_GINT64_CONSTANT(3) * 3700 * G_USEC_PER_SEC);
	sam = login(fx, "sam", SAM_PASSWORD);
	g_assert_true(axis_settings_set(fx->r->settings, AXIS_REQUESTS_SETTING_PORTAL_DAY, "1", &error));
	g_assert_no_error(error);
	g_free(ask_movie(fx, sam, kiln, 200));
	g_assert_cmpuint(axis_requests_portal_limit_count(fx->r->requests, AXIS_REQUESTS_PORTAL_LIMIT_DAY, NULL), ==, 0);
	g_free(ask_movie(fx, sam, bells, 429));
	g_free(ask_movie(fx, sam, ledger, 429));
	g_assert_cmpuint(axis_requests_portal_limit_count(fx->r->requests, AXIS_REQUESTS_PORTAL_LIMIT_DAY, NULL), ==, 1);

	axis_test_web_read_attention(fx->web);
	reply = axis_test_web_request(fx->session, fx->port, "GET", "/attention", admin, NULL, NULL);
	assert_status(&reply, 200);
	assert_holds(reply.body, "The request portal reached its limit of failed logins in an hour twice and its limit of "
		"requests in a day once in the last 24 hours.");
	assert_lacks(reply.body, "sam");
	axis_test_reply_clear(&reply);

	/* The page: where the day and the hour stand, and how often. */
	reply = axis_test_web_request(fx->session, fx->port, "GET", "/admin/portal", admin, NULL, NULL);
	assert_status(&reply, 200);
	assert_holds(reply.body, "Requests made through the portal today count 1 of 1");
	/* (An apostrophe is written as a character reference.) */
	assert_holds(reply.body, "share of the day is 1.");
	assert_holds(reply.body, "limit of requests 1 time, the hour&#39;s limit of failed logins 2 times.");
	assert_lacks(reply.body, "stranger");
	axis_test_reply_clear(&reply);

	/* Not an administrator: no notice, and no page. */
	reply = axis_test_web_request(fx->session, fx->port, "GET", "/", uma, NULL, NULL);
	assert_status(&reply, 200);
	assert_lacks(reply.body, "The request portal reached");
	assert_lacks(reply.body, "/attention");
	axis_test_reply_clear(&reply);
	reply = axis_test_web_request(fx->session, fx->port, "GET", "/admin/portal", uma, NULL, NULL);
	g_assert_cmpuint(reply.status, !=, 200);
	axis_test_reply_clear(&reply);
}

/* ── Books (add-books-module, stage 7, part 2: the rules P1 to P20) ─ */

/* Asks for @title in Axis's own pages, as @user; the request's public id. */
static gchar *
ask_in_axis(
	Fixture         *fx,
	gint64           user,
	gint64           title,
	AxisRequestKind  kind
){
	g_autoptr(GError) error = NULL;
	AxisRequestMade made;
	AxisRequestAsk ask;
	gchar *id;

	memset(&ask, 0, sizeof(ask));
	ask.user_id = user;
	ask.title_id = title;
	ask.kind = kind;
	g_assert_true(axis_requests_ask(fx->r->requests, &ask, &made, &error));
	g_assert_no_error(error);
	g_assert_cmpint(made.outcome, ==, AXIS_REQUEST_MADE);
	id = g_strdup(made.public_id);
	axis_request_made_clear(&made);
	return id;
}

/* What was said between a portal of before and the daemon, as text, with
 * what is random or a number of this database written as a name. */
typedef struct
{
	Fixture    *fx;
	GString    *text;
	GPtrArray  *names;	/* pairs: what is found, what is written for it */
} Talk;

static void
talk_name(
	Talk        *talk,
	const gchar *found,
	const gchar *written
){
	g_ptr_array_add(talk->names, g_strdup(found));
	g_ptr_array_add(talk->names, g_strdup(written));
}

static void
talk_name_title(
	Talk        *talk,
	gint64       id,
	const gchar *name
){
	static const gchar *const members[] = { "id", "title" };
	guint i;

	for (i = 0; i < G_N_ELEMENTS(members); i++) {
		static const gchar ends[] = ",}";
		guint e;

		for (e = 0; e < 2; e++) {
			g_autofree gchar *found = g_strdup_printf("\"%s\":%" G_GINT64_FORMAT "%c", members[i], id, ends[e]);
			g_autofree gchar *written = g_strdup_printf("\"%s\":%s%c", members[i], name, ends[e]);

			talk_name(talk, found, written);
		}
	}
}

/* Asks @operation with @body and writes both down; the answer (transfer
 * full). */
static gchar *
talk_say(
	Talk        *talk,
	const gchar *operation,
	const gchar *body
){
	AxisTestReply reply = call(talk->fx, operation, body);
	gchar *answer = g_strdup(reply.body);

	assert_api_reply(&reply);
	g_string_append_printf(talk->text, "> %s %s\n< %u %s\n", operation, body, reply.status, reply.body);
	axis_test_reply_clear(&reply);
	return answer;
}

/*
 * P2: a portal of before with a daemon of after.  The recording is what the
 * code before this change (b2d98c3) answered to these very calls, with the
 * Books module on, a book in the store and a request for it by the person who
 * asks: made by this test, run on that code with AXIS_TEST_PORTAL_RECORD set
 * to the file's name.  Every answer to a caller that does not say that it
 * knows books is the same to the byte.
 */
#define BEFORE_BOOKS "tests/fixtures/portal/before-books.txt"

static void
test_books_portal_of_before(Fixture *fx, gconstpointer data)
{
	const gchar *record = g_getenv("AXIS_TEST_PORTAL_RECORD");
	g_autoptr(GError) error = NULL;
	g_autofree gchar *recorded = NULL;
	gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);
	gint64 harbour = series(fx, AXIS_TEST_REQUESTS_HARBOUR);
	gint64 book = axis_test_requests_book(fx->r, "The Saltmere Ledger", "Ann Example", 1931);
	g_autofree gchar *of_book = ask_in_axis(fx, fx->r->robin, book, AXIS_REQUEST_BOOK);
	g_autofree gchar *login = NULL;
	g_autofree gchar *proof = NULL;
	g_autofree gchar *device = NULL;
	Talk talk = { fx, g_string_new(NULL), g_ptr_array_new_with_free_func(g_free) };
	guint i;

	g_free(talk_say(&talk, "hello", "{}"));
	login = talk_say(&talk, "login", "{\"username\":\"robin\",\"password\":\"" ROBIN_PASSWORD "\","
		"\"client_address\":\"198.51.100.20\",\"user_agent\":\"a test browser\"}");
	proof = string_of(login, "proof");
	device = string_of(login, "device");
	talk_name(&talk, proof, "PROOF");
	talk_name(&talk, device, "DEVICE");
	talk_name(&talk, of_book, "REQUEST-FOR-THE-BOOK");
	talk_name_title(&talk, orchard, "ORCHARD");
	talk_name_title(&talk, harbour, "HARBOUR");
	talk_name_title(&talk, book, "BOOK");

	/* Each body is the proof and these members. */
	{
		static const struct
		{
			const gchar *operation;
			const gchar *rest;	/* '@': the title's number comes in its place */
			gint         title;	/* 0: none, 1: the movie, 2: the series, 3: the book, 4: none there is */
		} calls[] = {
			{ "whoami", "", 0 },
			{ "whoami", ",\"zz\":1", 0 },
			{ "search", ",\"query\":\"lantern\"", 0 },
			{ "search", ",\"query\":\"lantern\",\"kind\":\"movie\",\"page\":1", 0 },
			{ "search", ",\"query\":\"harbour\",\"kind\":\"series\"", 0 },
			{ "search", ",\"query\":\"harbour\",\"kind\":\"episode\"", 0 },
			{ "search", ",\"query\":\"harbour\",\"kind\":\"movie\",\"page\":3", 0 },
			{ "browse", ",\"list\":\"popular\",\"kind\":\"movie\"", 0 },
			{ "browse", ",\"list\":\"popular\",\"kind\":\"book\"", 0 },
			{ "title", ",\"id\":@", 1 },
			{ "title", ",\"id\":@", 2 },
			{ "title", ",\"id\":@", 3 },
			{ "title", ",\"id\":@", 4 },
			{ "title", ",\"id\":@,\"zz\":1", 1 },
			{ "title", ",\"id\":@,\"zz\":1,\"yy\":2", 1 },
			{ "art", ",\"id\":@", 1 },
			{ "art", ",\"id\":@", 3 },
			{ "request", ",\"id\":@,\"kind\":\"movie\"", 1 },
			{ "request", ",\"id\":@,\"kind\":\"movie\"", 1 },
			{ "request", ",\"id\":@,\"kind\":\"series\",\"seasons\":[1,2]", 2 },
			{ "request", ",\"id\":@,\"kind\":\"movie\"", 2 },
			{ "request", ",\"id\":@,\"kind\":\"movie\"", 3 },
			{ "request", ",\"id\":@,\"kind\":\"series\",\"seasons\":\"all\"", 3 },
			{ "request", ",\"id\":@,\"kind\":\"movie\",\"seasons\":\"all\"", 1 },
			{ "request", ",\"id\":@,\"kind\":\"episode\"", 1 },
			{ "whoami", "", 0 },
			{ "requests", "", 0 },
			{ "requests", ",\"page\":2", 0 },
			{ "requests", ",\"zz\":1", 0 },
			{ "withdraw", ",\"request\":\"AAAAAAAAAAAAAAAAAAAAAA\"", 0 }
		};
		const gint64 titles[] = { 0, orchard, harbour, book, 987654321 };

		for (i = 0; i < G_N_ELEMENTS(calls); i++) {
			g_auto(GStrv) parts = g_strsplit(calls[i].rest, "@", 2);
			g_autoptr(GString) body = g_string_new(NULL);
			g_autofree gchar *answer = NULL;
			g_autofree gchar *made = NULL;

			g_string_append_printf(body, "{\"proof\":\"%s\"%s", proof, parts[0] != NULL ? parts[0] : "");
			if (calls[i].title != 0)
				g_string_append_printf(body, "%" G_GINT64_FORMAT "%s", titles[calls[i].title], parts[1]);
			g_string_append_c(body, '}');
			answer = talk_say(&talk, calls[i].operation, body->str);
			/* A request it made has a random name. */
			if (strcmp(calls[i].operation, "request") == 0 && strstr(answer, "\"outcome\":\"made\"") != NULL) {
				made = made_id(answer);
				talk_name(&talk, made, calls[i].title == 1 ? "REQUEST-FOR-THE-MOVIE" : "REQUEST-FOR-THE-SERIES");
			}
		}
	}
	/* Its own request withdrawn. */
	for (i = 0; i < talk.names->len; i += 2) {
		if (strcmp(g_ptr_array_index(talk.names, i + 1), "REQUEST-FOR-THE-MOVIE") == 0) {
			g_autofree gchar *body = g_strdup_printf("{\"proof\":\"%s\",\"request\":\"%s\"}", proof,
				(const gchar *)g_ptr_array_index(talk.names, i));

			g_free(talk_say(&talk, "withdraw", body));
			break;
		}
	}
	{
		g_autofree gchar *body = proof_body(proof);

		g_free(talk_say(&talk, "requests", body));
		g_free(talk_say(&talk, "logout", body));
		g_free(talk_say(&talk, "whoami", body));
	}
	/* Nobody was asked for a book. */
	g_assert_cmpuint(axis_test_plex_n_requests(fx->library->api), ==, 0);

	for (i = 0; i < talk.names->len; i += 2)
		g_string_replace(talk.text, g_ptr_array_index(talk.names, i), g_ptr_array_index(talk.names, i + 1), 0);
	if (record != NULL) {
		g_assert_true(g_file_set_contents(record, talk.text->str, -1, &error));
	} else {
		g_auto(GStrv) now = NULL;
		g_auto(GStrv) then = NULL;

		g_assert_true(g_file_get_contents(BEFORE_BOOKS, &recorded, NULL, &error));
		g_assert_no_error(error);
		now = g_strsplit(talk.text->str, "\n", -1);
		then = g_strsplit(recorded, "\n", -1);
		for (i = 0; now[i] != NULL && then[i] != NULL; i++)
			g_assert_cmpstr(now[i], ==, then[i]);
		g_assert_cmpstr(talk.text->str, ==, recorded);
	}
	g_string_free(talk.text, TRUE);
	g_ptr_array_unref(talk.names);
}

/* A call of @proof's person with the members @format adds (each begins with a
 * comma), expecting @status; the answer (transfer full). */
static gchar *
tell(
	Fixture     *fx,
	const gchar *proof,
	const gchar *operation,
	guint        status,
	const gchar *format,
	...
) G_GNUC_PRINTF(5, 6);

static gchar *
tell(
	Fixture     *fx,
	const gchar *proof,
	const gchar *operation,
	guint        status,
	const gchar *format,
	...
){
	g_autofree gchar *members = NULL;
	g_autofree gchar *body = NULL;
	va_list args;

	va_start(args, format);
	members = g_strdup_vprintf(format, args);
	va_end(args);
	body = g_strdup_printf("{\"proof\":\"%s\"%s}", proof, members);
	return expect(fx, operation, body, status);
}

#define ID ",\"id\":%" G_GINT64_FORMAT
#define BOOKS ",\"books\":true"

static gint64
ledger(Fixture *fx)
{
	return axis_test_requests_book(fx->r, "The Saltmere Ledger", "Ann Example", 1931);
}

static void
books_on(
	Fixture  *fx,
	gboolean  on
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_BOOKS_MODULE_ID, on, &error));
	g_assert_no_error(error);
	g_assert_cmpint(axis_requests_kind_on(fx->r->requests, AXIS_REQUEST_BOOK), ==, on);
}

/* How many questions the books providers were sent, searches and records. */
static guint
book_questions(Fixture *fx)
{
	return (fx->library != NULL ? axis_test_plex_n_requests(fx->library->api) : 0) +
		(fx->hc != NULL ? axis_test_hardcover_count(fx->hc, &fx->hc->queries) : 0);
}

/* The object @member of the JSON object @json. */
static JsonObject *
member_of(
	const gchar *json,
	const gchar *member
){
	g_autoptr(JsonObject) object = object_of(json);

	g_assert_true(json_object_has_member(object, member));
	return json_object_ref(json_object_get_object_member(object, member));
}

/* The operations of the portal's API, and that a book adds none to them.
 * P1: no operation is added, and `browse` has no books.  P7: nothing reads,
 * sends or gives out a book. */
static void
test_books_p1_p7(Fixture *fx, gconstpointer data)
{
	/* What a book can do in Axis's own pages, and what an attacker would try. */
	static const gchar *const never[] = {
		"read", "download", "send", "file", "chapter", "place", "book", "books", "devices", "follow", "formats", NULL
	};
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	g_autofree gchar *operations = g_strjoinv(" ", (gchar **)axis_portal_api_operations());
	gint64 title = ledger(fx);
	guint asked = book_questions(fx);
	guint i;

	g_assert_cmpstr(operations, ==, "hello login logout whoami search browse title art request requests withdraw");
	g_free(tell(fx, robin, "browse", 422, ",\"list\":\"popular\",\"kind\":\"book\""));
	g_free(tell(fx, robin, "browse", 422, ",\"list\":\"popular\",\"kind\":\"movie\"" BOOKS));
	for (i = 0; never[i] != NULL; i++)
		g_free(tell(fx, robin, never[i], 404, ID BOOKS, title));
	g_assert_cmpuint(book_questions(fx), ==, asked);

	/* A book that is in the library, with a file, for a person who may read
	 * and download books in Axis's own pages: nothing says that there is a
	 * file, or offers it. */
	axis_test_requests_books_folder(fx->r);
	axis_test_requests_book_file(fx->r, axis_test_requests_add_book(fx->r, title));
	N("UPDATE app_user SET books_in_hand = true WHERE username = 'robin' RETURNING id");
	{
		g_autofree gchar *shown = tell(fx, robin, "title", 200, ID BOOKS, title);
		g_autofree gchar *asked_for = tell(fx, robin, "request", 200, ID ",\"kind\":\"book\"", title);
		g_autofree gchar *all = g_strconcat(shown, asked_for, NULL);
		static const gchar *const words[] = { "file", "epub", "read", "download", "send", "/books", "size", "path", NULL };

		assert_holds(shown, "\"state\":\"available\"");
		assert_holds(asked_for, "\"outcome\":\"available\"");
		for (i = 0; words[i] != NULL; i++)
			assert_lacks(all, words[i]);
	}
}

/* P2: a caller that says that it knows books is told of them, and `books` is
 * said in one way, where it is defined. */
static void
test_books_p2_says_so(Fixture *fx, gconstpointer data)
{
	static const gchar *const values[] = { "false", "1", "\"true\"", "null", "[]", "true,\"books\":true", NULL };
	static const gchar *const takes[] = { "whoami", "requests", NULL };
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	gint64 title = ledger(fx);
	gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);
	g_autofree gchar *of_book = ask_in_axis(fx, fx->r->robin, title, AXIS_REQUEST_BOOK);
	g_autofree gchar *of_movie = ask_in_axis(fx, fx->r->robin, orchard, AXIS_REQUEST_MOVIE);
	guint i;
	guint o;

	{
		g_autofree gchar *hello = expect(fx, "hello", "{\"books\":true}", 200);
		g_autofree gchar *plain = expect(fx, "hello", "{}", 200);
		g_autofree gchar *whoami = tell(fx, robin, "whoami", 200, BOOKS);
		g_autofree gchar *requests = tell(fx, robin, "requests", 200, BOOKS);
		g_autofree gchar *without = tell(fx, robin, "requests", 200, "%s", "");
		g_autoptr(JsonObject) me = object_of(whoami);
		g_autofree gchar *members = members_of(me);

		assert_holds(hello, "\"kinds\":[\"movie\",\"series\",\"book\"]");
		assert_lacks(plain, "book");
		g_assert_cmpstr(members, ==, "books,movies,name,seasons");
		g_assert_cmpint(json_object_get_int_member(json_object_get_object_member(me, "books"), "limit"), ==, 5);
		g_assert_cmpint(json_object_get_int_member(json_object_get_object_member(me, "books"), "left"), ==, 4);
		assert_holds(requests, of_book);
		assert_holds(requests, of_movie);
		assert_lacks(without, of_book);
		assert_holds(without, of_movie);
	}
	g_free(tell(fx, robin, "title", 404, ID, title));
	g_free(tell(fx, robin, "title", 200, ID BOOKS, title));
	/* Pages of the requests, with the books and without them: 60 books among
	 * 60 movies are three pages of 50 for the one, and two for the other. */
	N("WITH t AS (INSERT INTO meta_title (kind, title, year, provider, provider_id, adult) SELECT CASE WHEN n %% 2 = 0"
		" THEN 'book' ELSE 'film' END, 'Made-up ' || n, 1990, 'fixture', 'zz' || n, false FROM generate_series(1, 120) n"
		" RETURNING id, kind), r AS (INSERT INTO request (public_id, title_id, kind, requested_by, requested_name, made_by,"
		" via, created_at, counted_at, decision) SELECT lpad(id::text, 22, 'z'), id, CASE kind WHEN 'film' THEN 'movie' ELSE"
		" 'book' END, %" G_GINT64_FORMAT ", 'robin', %" G_GINT64_FORMAT ", 'web', now(), now(), 'withdrawn' FROM t"
		" RETURNING 1) SELECT count(*) FROM r", fx->r->robin, fx->r->robin);
	for (o = 0; o < 2; o++) {
		static const guint lengths[2][3] = { { 50, 11, 0 }, { 50, 50, 22 } };

		for (i = 0; i < 3; i++) {
			g_autofree gchar *page = tell(fx, robin, "requests", 200, ",\"page\":%u%s", i + 1, o == 1 ? BOOKS : "");
			g_autoptr(JsonObject) object = object_of(page);

			g_assert_cmpuint(json_array_get_length(json_object_get_array_member(object, "requests")), ==, lengths[o][i]);
			g_assert_cmpint(json_object_get_boolean_member(object, "more"), ==, i + 1 < 3 && lengths[o][i + 1] > 0);
			if (o == 0)
				assert_lacks(page, "book");
		}
	}

	/* Said as true, once, and only where it is defined. */
	for (i = 0; values[i] != NULL; i++) {
		g_autofree gchar *hello = g_strdup_printf("{\"books\":%s}", values[i]);

		g_free(expect(fx, "hello", hello, 422));
		for (o = 0; takes[o] != NULL; o++)
			g_free(tell(fx, robin, takes[o], 422, ",\"books\":%s", values[i]));
		g_free(tell(fx, robin, "title", 422, ID ",\"books\":%s", title, values[i]));
	}
	g_free(tell(fx, robin, "search", 422, ",\"query\":\"tide\",\"kind\":\"book\"" BOOKS));
	g_free(tell(fx, robin, "art", 422, ID BOOKS, title));
	g_free(tell(fx, robin, "request", 422, ID ",\"kind\":\"book\"" BOOKS, title));
	g_free(tell(fx, robin, "withdraw", 422, ",\"request\":\"%s\"" BOOKS, of_book));
	g_free(tell(fx, robin, "logout", 422, BOOKS));
}

/* P3: a request for a book is its number and its kind.  P19 is held by the
 * engine; here, that nothing else can be said. */
static void
test_books_p3(Fixture *fx, gconstpointer data)
{
	static const gchar *const foreign[] = {
		"format", "profile", "profile_id", "folder", "root", "root_id", "edition", "isbn", "series", "author", "authors",
		"language", "user", "user_id", "url", "address", "books", "note", "file", "source", "follow", "seasons", NULL
	};
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	gint64 title = ledger(fx);
	g_autofree gchar *made = NULL;
	guint i;

	for (i = 0; foreign[i] != NULL; i++) {
		g_free(tell(fx, robin, "request", 422, ID ",\"kind\":\"book\",\"%s\":\"all\"", title, foreign[i]));
		g_free(tell(fx, robin, "request", 422, ID ",\"kind\":\"book\",\"%s\":[1]", title, foreign[i]));
	}
	g_assert_cmpint(N("SELECT count(*) FROM request"), ==, 0);
	made = tell(fx, robin, "request", 200, ID ",\"kind\":\"book\"", title);
	{
		g_autoptr(JsonObject) object = object_of(made);
		g_autofree gchar *members = members_of(object);
		g_autofree gchar *of_request = members_of(json_object_get_object_member(object, "request"));

		g_assert_cmpstr(json_object_get_string_member(object, "outcome"), ==, "made");
		g_assert_cmpstr(members, ==, "books,followed,left_out,movies,outcome,request,seasons");
		g_assert_cmpstr(of_request, ==, "asked_at,authors,changed_at,id,kind,mine,name,seasons,state,title,year");
		g_assert_cmpint(json_object_get_int_member(json_object_get_object_member(object, "books"), "left"), ==, 4);
	}
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE kind = 'book' AND via = 'portal' AND requested_by = %"
		G_GINT64_FORMAT, fx->r->robin), ==, 1);
}

/* P4: what is no book that can be asked for is answered as a number never
 * given, and nobody is asked about it. */
static void
test_books_p4(Fixture *fx, gconstpointer data)
{
	static const gchar *const as[] = {
		"\"kind\":\"book\"", "\"kind\":\"movie\"", "\"kind\":\"series\",\"seasons\":\"all\"", NULL
	};
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	gint64 title = ledger(fx);
	gint64 marked = axis_test_requests_book(fx->r, "Grey Harbor", "Bo Sample", 1960);
	gint64 not_known = axis_test_requests_book(fx->r, "Lantern Hours", "Cy Placeholder", 1961);
	gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);
	gint64 harbour = series(fx, AXIS_TEST_REQUESTS_HARBOUR);
	g_autofree gchar *none = tell(fx, robin, "title", 404, ID BOOKS, (gint64)987654321);
	const gint64 hidden[] = { 987654321, marked, not_known };
	guint asked;
	guint i;
	guint k;

	g_assert_cmpstr(none, ==, "{\"error\":\"not-found\",\"message\":\"there is no such thing\"}");
	N("UPDATE meta_title SET adult = true, detail_fetched_at = NULL WHERE id = %" G_GINT64_FORMAT " RETURNING id", marked);
	N("UPDATE meta_title SET adult = NULL, detail_fetched_at = NULL WHERE id = %" G_GINT64_FORMAT " RETURNING id",
		not_known);
	asked = book_questions(fx);
	for (i = 0; i < G_N_ELEMENTS(hidden); i++) {
		g_autofree gchar *shown = tell(fx, robin, "title", 404, ID BOOKS, hidden[i]);
		g_autofree gchar *art = tell(fx, robin, "art", 404, ID, hidden[i]);

		g_assert_cmpstr(shown, ==, none);
		g_assert_cmpstr(art, ==, none);
		for (k = 0; as[k] != NULL; k++) {
			g_autofree gchar *refused = tell(fx, robin, "request", 404, ID ",%s", hidden[i], as[k]);

			g_assert_cmpstr(refused, ==, none);
		}
	}
	/* A book as another kind, and another kind as a book. */
	{
		g_autofree gchar *a = tell(fx, robin, "request", 404, ID ",%s", title, as[1]);
		g_autofree gchar *b = tell(fx, robin, "request", 404, ID ",%s", title, as[2]);
		g_autofree gchar *c = tell(fx, robin, "request", 404, ID ",%s", orchard, as[0]);
		g_autofree gchar *d = tell(fx, robin, "request", 404, ID ",%s", harbour, as[0]);

		g_assert_cmpstr(a, ==, none);
		g_assert_cmpstr(b, ==, none);
		g_assert_cmpstr(c, ==, none);
		g_assert_cmpstr(d, ==, none);
	}
	/* Any book while Books is off. */
	books_on(fx, FALSE);
	{
		g_autofree gchar *a = tell(fx, robin, "title", 404, ID BOOKS, title);
		g_autofree gchar *b = tell(fx, robin, "art", 404, ID, title);

		g_assert_cmpstr(a, ==, none);
		g_assert_cmpstr(b, ==, none);
		for (k = 0; as[k] != NULL; k++) {
			g_autofree gchar *refused = tell(fx, robin, "request", 404, ID ",%s", title, as[k]);

			g_assert_cmpstr(refused, ==, none);
		}
	}
	g_assert_cmpint(N("SELECT count(*) FROM request"), ==, 0);
	g_assert_cmpuint(book_questions(fx), ==, asked);
	/* The book itself is there all the while. */
	books_on(fx, TRUE);
	g_free(tell(fx, robin, "title", 200, ID BOOKS, title));
}

/* P5: while Books is off, a portal that knows books is told of none.  P6:
 * requests and withdraw reach the caller's own. */
static void
test_books_p5_p6(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	g_autofree gchar *sam = login(fx, "sam", SAM_PASSWORD);
	gint64 title = ledger(fx);
	g_autofree gchar *made = tell(fx, robin, "request", 200, ID ",\"kind\":\"book\"", title);
	g_autofree gchar *id = made_id(made);
	g_autofree gchar *none = tell(fx, robin, "withdraw", 404, ",\"request\":\"AAAAAAAAAAAAAAAAAAAAAA\"");
	guint asked;
	guint i;

	/* Someone else's is neither listed nor withdrawn. */
	{
		g_autofree gchar *others = tell(fx, sam, "requests", 200, BOOKS);
		g_autofree gchar *refused = tell(fx, sam, "withdraw", 404, ",\"request\":\"%s\"", id);

		assert_lacks(others, "Saltmere");
		g_assert_cmpstr(refused, ==, none);
	}

	books_on(fx, FALSE);
	/* (With the mark of a search that would ask, and the person's share at a
	 * stand: neither is looked at.) */
	asked = book_questions(fx);
	{
		g_autofree gchar *hello = expect(fx, "hello", "{\"books\":true}", 200);
		g_autofree gchar *whoami = tell(fx, robin, "whoami", 200, BOOKS);
		g_autofree gchar *requests = tell(fx, robin, "requests", 200, BOOKS);
		g_autofree gchar *refused = tell(fx, robin, "withdraw", 404, ",\"request\":\"%s\"", id);

		assert_lacks(hello, "book");
		assert_lacks(whoami, "book");
		assert_holds(requests, "\"requests\":[]");
		g_assert_cmpstr(refused, ==, none);
	}
	/* Refused for what it is, however often: no budget counts it. */
	for (i = 0; i < 2 * AXIS_PORTAL_SEARCHES_A_MINUTE; i++) {
		g_autofree gchar *search = tell(fx, robin, "search", 409, ",\"query\":\"tide %u\",\"kind\":\"book\"", i);

		assert_holds(search, "\"error\":\"kind-off\"");
	}
	g_free(tell(fx, robin, "search", 200, ",\"query\":\"lantern\",\"kind\":\"movie\""));
	g_assert_cmpuint(book_questions(fx), ==, asked);
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE decision = 'waiting'"), ==, 1);

	/* On again: as before, and its own person withdraws it. */
	books_on(fx, TRUE);
	{
		g_autofree gchar *requests = tell(fx, robin, "requests", 200, BOOKS);

		assert_holds(requests, id);
	}
	g_free(tell(fx, robin, "withdraw", 200, ",\"request\":\"%s\"", id));
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE decision = 'withdrawn'"), ==, 1);
}

#define BOOK_MEMBERS "authors,has_poster,holds,id,kind,name,overview,series,state,subtitle,year"

/* P8: the members of a book with every fact in the store.  P9: what no answer
 * says of one.  P13: who asked. */
static void
test_books_p8_p9_p13(Fixture *fx, gconstpointer data)
{
	/* Each of them is in the database, on the book or beside it. */
	static const gchar *const never[] = {
		"9780000000019", "0000000019", "zq-asin", "zq-printed", "zq-publisher", "zq-lang", "\"fr\"", "openlibrary",
		"hardcover", "OL91", "zqkey", FOLDER_MARK, PROFILE_MARK, "zq-format", "epub", "azw3", "zq-release", "zq-indexer",
		"zq-event", "zq-error", "root", "uma", "hand", "book_id", "isbn", "edition", "language", "publisher", "provider",
		"format", "profile", "folder", "path", "file", "release", "indexer", "source", "follow\"", "added", "wait_reason",
		"same_book", "compilation", "no_record", "attention", "calibre", "handover", NULL
	};
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	g_autofree gchar *sam = login(fx, "sam", SAM_PASSWORD);
	gint64 title = axis_test_requests_book(fx->r, "The Saltmere Ledger", "Ann Example, Bo Sample", 1931);
	gint64 twin = ledger(fx);
	gint64 book;
	gint64 root;
	g_autofree gchar *made = NULL;
	g_autofree gchar *all = NULL;
	g_autoptr(GError) error = NULL;
	guint i;

	N("UPDATE meta_title SET subtitle = 'A Novel of the Tide', compilation = true, original_title = 'zq-printed',"
		" overview = 'Two sisters keep a ledger.', original_language = 'fr' WHERE id = %" G_GINT64_FORMAT " RETURNING id",
		title);
	N("WITH s AS (INSERT INTO meta_book_series (name, works) VALUES ('Saltmere Cycle', 5) RETURNING id),"
		" k AS (INSERT INTO meta_book_series_key (scheme, value, series_id) SELECT 'hardcover', 'zqkey', id FROM s"
		" RETURNING series_id) INSERT INTO meta_book_series_member (series_id, title_id, position, sort_key, main)"
		" SELECT id, %" G_GINT64_FORMAT ", '3', 3, true FROM s RETURNING title_id", title);
	/* A second series, not the one the book is a main book of: not said. */
	N("WITH s AS (INSERT INTO meta_book_series (name, works) VALUES ('Another Shelf', 9) RETURNING id)"
		" INSERT INTO meta_book_series_member (series_id, title_id, position, sort_key, main)"
		" SELECT id, %" G_GINT64_FORMAT ", '7', 7, false FROM s RETURNING title_id", title);
	N("INSERT INTO meta_book_edition (title_id, isbn13, isbn10, title, language, format, publisher)"
		" VALUES (%" G_GINT64_FORMAT ", '9780000000019', '0000000019', 'zq-printed', 'fr', 'ebook', 'zq-publisher')"
		" RETURNING id", title);
	root = axis_test_library_add_root(fx->r->t, fx->r->volume_id, fx->r->disk, FOLDER_MARK, AXIS_MEDIA_BOOKS);
	N("UPDATE book_profile SET name = '" PROFILE_MARK "' WHERE id = %" G_GINT64_FORMAT " RETURNING id",
		fx->r->book_profile);

	/* Before anyone asks: the members, and each one's text. */
	{
		g_autofree gchar *shown = tell(fx, robin, "title", 200, ID BOOKS, title);
		g_autoptr(JsonObject) object = object_of(shown);
		g_autoptr(JsonObject) of = member_of(shown, "title");
		g_autofree gchar *outer = members_of(object);
		g_autofree gchar *members = members_of(of);

		g_assert_cmpstr(outer, ==, "title");
		g_assert_cmpstr(members, ==, BOOK_MEMBERS);
		g_assert_cmpstr(json_object_get_string_member(of, "kind"), ==, "book");
		g_assert_cmpstr(json_object_get_string_member(of, "name"), ==, "The Saltmere Ledger");
		g_assert_cmpstr(json_object_get_string_member(of, "subtitle"), ==, "A Novel of the Tide");
		g_assert_cmpstr(json_object_get_string_member(of, "authors"), ==, "Ann Example, Bo Sample");
		g_assert_cmpstr(json_object_get_string_member(of, "series"), ==, "Saltmere Cycle, book 3");
		g_assert_cmpstr(json_object_get_string_member(of, "holds"), ==, "several");
		g_assert_cmpstr(json_object_get_string_member(of, "state"), ==, "open");
		g_assert_cmpstr(json_object_get_string_member(of, "overview"), ==, "Two sisters keep a ledger.");
		g_assert_cmpint(json_object_get_int_member(of, "year"), ==, 1931);
	}
	/* A part of a book, and a book that is whole. */
	N("UPDATE meta_title SET compilation = false, partial_book = true WHERE id = %" G_GINT64_FORMAT " RETURNING id", title);
	{
		g_autofree gchar *shown = tell(fx, robin, "title", 200, ID BOOKS, title);
		g_autofree gchar *whole = tell(fx, robin, "title", 200, ID BOOKS, twin);

		assert_holds(shown, "\"holds\":\"part\"");
		assert_lacks(whole, "holds");
		/* Of what is not known, nothing: the member is there. */
		assert_holds(whole, "\"subtitle\":\"\",\"authors\":\"Ann Example\",\"series\":\"\"");
	}

	/* sam asks, and it waits, since it looks like the same book as another
	 * that Books has: nobody is told so. */
	axis_test_requests_set_book_defaults(fx->r);
	axis_test_requests_add_book(fx->r, twin);
	N("UPDATE app_user SET request_auto_books = true WHERE username = 'sam' RETURNING id");
	made = tell(fx, sam, "request", 200, ID ",\"kind\":\"book\"", title);
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE wait_reason IS NOT NULL AND decision = 'waiting'"), ==, 1);
	assert_holds(made, "\"state\":\"waiting\"");
	{
		g_autofree gchar *shown = tell(fx, robin, "title", 200, ID BOOKS, title);

		assert_holds(shown, "\"state\":\"requested\",\"asked_by\":\"sam\"");
	}
	/* Approved into the marked folder, and grabbed; then it needs a person. */
	{
		g_autofree gchar *id = made_id(made);
		gboolean added = FALSE;
		g_autoptr(GArray) seen = g_array_new(FALSE, FALSE, sizeof(gint64));

		g_array_append_val(seen, twin);
		g_assert_true(axis_requests_approve_seen(fx->r->requests, id, "root", root, fx->r->book_profile, seen, &added,
			&error));
		g_assert_no_error(error);
		book = N("SELECT book_id FROM request WHERE public_id = '%s'", id);
	}
	{
		g_autofree gchar *mine = NULL;
		g_autofree gchar *shown = NULL;
		g_autofree gchar *grabbed = NULL;
		g_autofree gchar *failed = NULL;
		g_autofree gchar *whoami = tell(fx, sam, "whoami", 200, BOOKS);
		g_autofree gchar *hello = expect(fx, "hello", "{\"books\":true}", 200);

		axis_test_requests_book_grab(fx->r, book, NULL);
		N("INSERT INTO book_event (book_id, title_id, title_label, kind, text) VALUES (%" G_GINT64_FORMAT ", %"
			G_GINT64_FORMAT ", 'zq-event', 'changed', 'zq-event') RETURNING id", book, title);
		grabbed = tell(fx, sam, "requests", 200, BOOKS);
		assert_holds(grabbed, "\"state\":\"downloading\"");
		N("UPDATE book_grab SET closed_at = now(), close_reason = 'failed' RETURNING id");
		failed = tell(fx, sam, "requests", 200, BOOKS);
		assert_holds(failed, "\"state\":\"failed\",\"cause\":\"download_failed\"");
		axis_test_requests_book_file(fx->r, book);
		mine = tell(fx, sam, "requests", 200, BOOKS);
		shown = tell(fx, robin, "title", 200, ID BOOKS, title);
		assert_holds(mine, "\"state\":\"available\"");
		assert_holds(shown, "\"state\":\"available\"");
		all = g_strconcat(made, grabbed, failed, mine, shown, whoami, hello, NULL);
	}
	for (i = 0; never[i] != NULL; i++)
		assert_lacks(all, never[i]);
	assert_lacks(all, fx->r->disk);

	/* P13: a name only while names are shown, and only a requester's. */
	{
		gint64 other = axis_test_requests_book(fx->r, "Grey Harbor", "Di Mockname", 1960);
		g_autofree gchar *of_uma = ask_in_axis(fx, fx->uma, other, AXIS_REQUEST_BOOK);
		g_autofree gchar *by_uma = tell(fx, robin, "title", 200, ID BOOKS, other);
		g_autofree gchar *on = tell(fx, robin, "title", 200, ID BOOKS, title);
		g_autofree gchar *off = NULL;
		g_autofree gchar *reason = NULL;
		g_autofree gchar *not_told = NULL;
		g_autofree gchar *own = NULL;

		assert_lacks(by_uma, "asked_by");
		assert_lacks(by_uma, "uma");
		assert_holds(on, "\"asked_by\":\"sam\"");
		g_assert_true(axis_settings_set(fx->r->settings, AXIS_REQUESTS_SETTING_SHOW_WHO, "false", &error));
		off = tell(fx, robin, "title", 200, ID BOOKS, title);
		assert_lacks(off, "asked_by");
		assert_lacks(off, "sam");
		/* A decline's reason: to the person who asked and to followers. */
		{
			gint64 third = axis_test_requests_book(fx->r, "Copperfen Gate", "Cy Placeholder", 1962);
			g_autofree gchar *asked = tell(fx, sam, "request", 200, ID ",\"kind\":\"book\"", third);
			g_autofree gchar *id = NULL;

			N("UPDATE request SET decision = 'waiting', approved_how = NULL, decided_at = NULL, book_id = NULL, root_id ="
				" NULL, book_profile_id = NULL, added_at = NULL WHERE title_id = %" G_GINT64_FORMAT " RETURNING id", third);
			id = made_id(asked);
			g_assert_true(axis_requests_decline(fx->r->requests, id, "root", "zq-reason", FALSE, &error));
			g_assert_no_error(error);
			reason = tell(fx, sam, "requests", 200, BOOKS);
			own = tell(fx, sam, "title", 200, ID BOOKS, third);
			not_told = tell(fx, robin, "title", 200, ID BOOKS, third);
			assert_holds(reason, "\"reason\":\"zq-reason\"");
			assert_lacks(own, "zq-reason");
			assert_lacks(not_told, "zq-reason");
		}
	}
}

/* P10: one word for a book that is had in any of its ways, and no word of
 * where a download comes from. */
static void
test_books_p10(Fixture *fx, gconstpointer data)
{
	static const gchar *const names[] = { "Filed Tide", "Handed Tide", "Shelved Tide", "Lent Tide" };
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	gint64 titles[4];
	gint64 root = axis_test_requests_books_folder(fx->r);
	g_autofree gchar *first = NULL;
	gint64 book;
	guint i;

	for (i = 0; i < 4; i++)
		titles[i] = axis_test_requests_book(fx->r, names[i], "Ann Example", 1960);
	axis_test_requests_book_file(fx->r, axis_test_requests_add_book(fx->r, titles[0]));
	/* Handed to a library application, which took it. */
	book = axis_test_requests_add_book(fx->r, titles[1]);
	N("INSERT INTO book_handover (book_id, root_id, volume_id, folder, folder_name, name, format, size_bytes, inode, sha256,"
		" state, handed_at, taken_at) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", 'books',"
		" 'books', 'b.epub', 'epub', 20000, 1, repeat('a', 64), 'taken', now(), now()) RETURNING id", book, root,
		fx->r->volume_id);
	/* Found on disk, managed by nobody. */
	N("WITH f AS (INSERT INTO library_file (root_id, volume_id, rel_path, kind, size, mtime_sec, mtime_nsec, ctime_sec,"
		" ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads, first_seen_generation, last_seen_generation,"
		" changed_generation) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", 'Ann Example/Shelved Tide/l.epub',"
		" 'book', 20000, 1, 0, 1, 0, 77001, 1, false, false, false, 1, 1, 1) RETURNING id),"
		" i AS (INSERT INTO library_identity (root_id, scope_hash, unit_kind, rel_path, state, title_id) VALUES (%"
		G_GINT64_FORMAT ", '\\x01', 'file', 'Ann Example/Shelved Tide/l.epub', 'linked', %" G_GINT64_FORMAT
		") RETURNING id)"
		" INSERT INTO library_identity_file (identity_id, file_id) SELECT i.id, f.id FROM i, f RETURNING file_id",
		root, fx->r->volume_id, root, titles[2]);
	/* In a Calibre library that Axis reads. */
	N("INSERT INTO book_calibre_book (root_id, path, from_opf, fingerprint, state, match_state, matched_how, title_id)"
		" VALUES (%" G_GINT64_FORMAT ", 'Ann Example/Lent Tide (1)', true, repeat('f', 32), 'ok', 'matched', 'title', %"
		G_GINT64_FORMAT ") RETURNING id", root, titles[3]);
	for (i = 0; i < 4; i++) {
		g_autofree gchar *shown = tell(fx, robin, "title", 200, ID BOOKS, titles[i]);
		g_autofree gchar *id = g_strdup_printf("\"id\":%" G_GINT64_FORMAT, titles[i]);
		g_autoptr(GString) same = g_string_new(shown);

		assert_holds(shown, "\"state\":\"available\"");
		g_string_replace(same, id, "\"id\":N", 0);
		g_string_replace(same, names[i], "NAME", 0);
		if (first == NULL)
			first = g_strdup(same->str);
		g_assert_cmpstr(same->str, ==, first);
	}
}

/* P11: a book that is not out: the date with the precision that is known,
 * before anyone asks and on an approved request; never in a list. */
static void
test_books_p11(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *precision;
		const gchar *date;
		const gchar *said;
	} dates[] = {
		{ "year", "2031-01-01", "\"looks_from\":\"2031\",\"looks_by\":\"release\"" },
		{ "month", "2031-03-01", "\"looks_from\":\"2031-03\",\"looks_by\":\"release\"" },
		{ "day", "2031-03-09", "\"looks_from\":\"2031-03-09\",\"looks_by\":\"release\"" }
	};
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	gint64 title = ledger(fx);
	gboolean added = FALSE;
	guint round;
	guint i;

	for (round = 0; round < 2; round++) {
		for (i = 0; i < G_N_ELEMENTS(dates); i++) {
			g_autofree gchar *shown = NULL;
			g_autofree gchar *mine = NULL;

			N("UPDATE meta_title SET release_date = '%s', date_precision = '%s', year = 2031 WHERE id = %" G_GINT64_FORMAT
				" RETURNING id", dates[i].date, dates[i].precision, title);
			shown = tell(fx, robin, "title", 200, ID BOOKS, title);
			mine = tell(fx, robin, "requests", 200, BOOKS);
			assert_holds(shown, dates[i].said);
			if (round == 1)
				assert_holds(mine, dates[i].said);
			else
				assert_lacks(mine, "looks_");
		}
		if (round == 0) {
			g_autoptr(GError) error = NULL;
			g_autofree gchar *made = tell(fx, robin, "request", 200, ID ",\"kind\":\"book\"", title);
			g_autofree gchar *id = made_id(made);

			assert_lacks(made, "looks_");
			g_assert_true(axis_requests_approve(fx->r->requests, id, "root", axis_test_requests_books_folder(fx->r),
				fx->r->book_profile, &added, &error));
			g_assert_no_error(error);
		}
	}
	/* Stopped by an administrator: Axis looks for it on no day. */
	N("UPDATE book SET monitored = false RETURNING id");
	{
		g_autofree gchar *mine = tell(fx, robin, "requests", 200, BOOKS);

		assert_holds(mine, "\"state\":\"approved\"");
		assert_lacks(mine, "looks_");
	}
	/* Out: neither member. */
	N("UPDATE book SET monitored = true RETURNING id");
	N("UPDATE meta_title SET release_date = '1931-01-01', date_precision = 'year' WHERE id = %" G_GINT64_FORMAT
		" RETURNING id", title);
	{
		g_autofree gchar *shown = tell(fx, robin, "title", 200, ID BOOKS, title);

		assert_lacks(shown, "looks_");
	}
}

/* P12: the lengths, in characters of any size, and that no text is markup. */
static void
test_books_p12(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	/* Two bytes each, and one that markup is made of at the start. */
	g_autofree gchar *many = g_strdup("<");
	gint64 title;
	guint i;

	for (i = 0; i < 480; i++) {
		gchar *more = g_strconcat(many, "\303\251", NULL);

		g_free(many);
		many = more;
	}
	title = axis_test_requests_book(fx->r, "The Saltmere Ledger",
		"Ann Example, Bo Sample, Cy Placeholder, Di Mockname, Ed Specimen, Fay Trial, Gil Test", 1931);
	N("UPDATE meta_title SET title = left('%s', 480), subtitle = left('%s', 480), overview = repeat('%s', 3)"
		" WHERE id = %" G_GINT64_FORMAT " RETURNING id", many, many, many, title);
	N("WITH s AS (INSERT INTO meta_book_series (name, works) VALUES (left('%s', 290), 5) RETURNING id)"
		" INSERT INTO meta_book_series_member (series_id, title_id, position, sort_key, main)"
		" SELECT id, %" G_GINT64_FORMAT ", '3', 3, true FROM s RETURNING title_id", many, title);
	{
		g_autofree gchar *shown = tell(fx, robin, "title", 200, ID BOOKS, title);
		g_autofree gchar *made = tell(fx, robin, "request", 200, ID ",\"kind\":\"book\"", title);
		g_autofree gchar *mine = tell(fx, robin, "requests", 200, BOOKS);
		g_autoptr(JsonObject) of = member_of(shown, "title");
		g_autoptr(JsonObject) asked = member_of(made, "request");

		g_assert_cmpint(g_utf8_strlen(json_object_get_string_member(of, "name"), -1), ==, 300);
		g_assert_cmpint(g_utf8_strlen(json_object_get_string_member(of, "subtitle"), -1), ==, 200);
		g_assert_cmpint(g_utf8_strlen(json_object_get_string_member(of, "series"), -1), ==, 200);
		g_assert_cmpint(g_utf8_strlen(json_object_get_string_member(of, "overview"), -1), ==, 600);
		g_assert_cmpstr(json_object_get_string_member(of, "authors"), ==,
			"Ann Example, Bo Sample, Cy Placeholder, Di Mockname, Ed Specimen and others");
		g_assert_cmpint(g_utf8_strlen(json_object_get_string_member(asked, "name"), -1), ==, 300);
		assert_lacks(shown, "<");
		assert_lacks(made, "<");
		assert_lacks(mine, "<");
		assert_holds(shown, "\\u003c");
	}
}

/* P12: the authors as one text, without a database. */
static void
test_books_authors_text(void)
{
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *none = axis_portal_authors_text(NULL);
	guint i;

	g_assert_cmpstr(none, ==, "");
	for (i = 1; i <= 7; i++) {
		g_autofree gchar *text = NULL;

		g_ptr_array_add(names, g_strdup_printf("Author %u", i));
		text = axis_portal_authors_text(names);
		g_assert_cmpstr(text, ==, i == 1 ? "Author 1" : i == 2 ? "Author 1, Author 2" : i == 3 ?
			"Author 1, Author 2, Author 3" : i == 4 ? "Author 1, Author 2, Author 3, Author 4" : i == 5 ?
			"Author 1, Author 2, Author 3, Author 4, Author 5" :
			"Author 1, Author 2, Author 3, Author 4, Author 5 and others");
	}
	/* Whole names while they fit, with room for the words after them. */
	g_ptr_array_set_size(names, 0);
	for (i = 0; i < 3; i++) {
		gchar *name = g_strnfill(90, (gchar)('a' + i));

		g_ptr_array_add(names, name);
	}
	{
		g_autofree gchar *text = axis_portal_authors_text(names);

		g_assert_cmpuint(strlen(text), ==, 90 + 2 + 90 + strlen(" and others"));
		g_assert_true(g_str_has_suffix(text, "b and others"));
	}
	/* One name longer than the text may be, alone and with another. */
	g_ptr_array_set_size(names, 0);
	g_ptr_array_add(names, g_strnfill(280, 'x'));
	{
		g_autofree gchar *alone = axis_portal_authors_text(names);
		g_autofree gchar *with = NULL;

		g_assert_cmpuint(strlen(alone), ==, 200);
		g_ptr_array_add(names, g_strdup("Ann Example"));
		with = axis_portal_authors_text(names);
		g_assert_cmpuint(strlen(with), ==, 200);
		g_assert_true(g_str_has_suffix(with, "x and others"));
	}
}

/* The members of each title of a search's answer; how many there are. */
static guint
assert_found(
	const gchar *answer,
	const gchar *with
){
	g_autoptr(JsonObject) object = object_of(answer);
	g_autofree gchar *outer = members_of(object);
	JsonArray *titles = json_object_get_array_member(object, "titles");
	gboolean there = with == NULL;
	guint i;

	g_assert_cmpstr(outer, ==, "more,page,stale,titles");
	for (i = 0; i < json_array_get_length(titles); i++) {
		JsonObject *title = json_array_get_object_element(titles, i);
		g_autofree gchar *members = members_of(title);

		json_object_remove_member(title, "holds");
		g_free(members);
		members = members_of(title);
		g_assert_cmpstr(members, ==, "authors,has_poster,id,kind,name,overview,series,state,subtitle,year");
		g_assert_cmpstr(json_object_get_string_member(title, "kind"), ==, "book");
		there = there || strcmp(json_object_get_string_member(title, "name"), with) == 0;
	}
	g_assert_true(there);
	return json_array_get_length(titles);
}

/* P14: a search that could not be asked says so, with what the store holds,
 * and nothing of who did not answer or why. */
static void
test_books_p14(Fixture *fx, gconstpointer data)
{
	static const gchar *const never[] = {
		"ardcover", "ibrary", "budget", "minute", "second", "token", "sign", "503", "500", "error", "problem", NULL
	};
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	g_autofree gchar *fresh = NULL;
	g_autofree gchar *other = NULL;
	g_autofree gchar *saved = NULL;
	g_autofree gchar *empty = NULL;
	guint i;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	fresh = tell(fx, robin, "search", 200, ",\"query\":\"saltmere\",\"kind\":\"book\"");
	assert_holds(fresh, "\"stale\":false");
	g_assert_cmpuint(assert_found(fresh, "The Saltmere Ledger"), >, 0);
	g_assert_cmpuint(axis_test_plex_count(fx->library->api, "/search.json"), ==, 0);

	/* The first provider (one a person signs in to) does not answer: the
	 * other one is asked, as in Axis's own search, and its answer is fresh. */
	axis_test_hardcover_set_modes(fx->hc, AXIS_TEST_HARDCOVER_OK, AXIS_TEST_HARDCOVER_BROKEN);
	other = tell(fx, robin, "search", 200, ",\"query\":\"copperfen\",\"kind\":\"book\"");
	assert_holds(other, "\"stale\":false");
	g_assert_cmpuint(assert_found(other, NULL), >, 0);
	g_assert_cmpuint(axis_test_plex_count(fx->library->api, "/search.json"), >, 0);

	/* Neither answers: what was saved, marked. */
	{
		g_autoptr(GBytes) none = g_bytes_new_static("", 0);

		axis_test_plex_set_handler(fx->library->api, NULL, NULL);
		axis_test_plex_route_full(fx->library->api, "/search.json", 503, "text/plain", none, NULL);
	}
	axis_portal_api_set_time_offset(fx->api, (gint64)(AXIS_PORTAL_SEARCH_CACHE_S + 60) * G_USEC_PER_SEC);
	N("UPDATE meta_search SET fetched_at = now() - interval '40 days' RETURNING 1");
	/* (The person's share is not what is looked at here.) */
	axis_meta_share_set_clock(fx->r->meta, g_get_real_time() + G_TIME_SPAN_HOUR);
	saved = tell(fx, robin, "search", 200, ",\"query\":\"copperfen\",\"kind\":\"book\"");
	assert_holds(saved, "\"stale\":true");
	g_assert_cmpuint(assert_found(saved, NULL), >, 0);
	axis_meta_share_set_clock(fx->r->meta, g_get_real_time() + 2 * G_TIME_SPAN_HOUR);
	empty = tell(fx, robin, "search", 200, ",\"query\":\"never asked before\",\"kind\":\"book\"");
	assert_holds(empty, "\"titles\":[]");
	assert_holds(empty, "\"stale\":true");
	for (i = 0; never[i] != NULL; i++) {
		assert_lacks(saved, never[i]);
		assert_lacks(empty, never[i]);
	}
}

/* Hardcover's cover of the stand-in's "The Copperfen Gate", another of the
 * same host, and one that is no picture. */
#define COVER       AXIS_TEST_HARDCOVER_GATE_COVER
#define COVER_MOVED "/editions/6100098/made-up-moved.jpg"
#define COVER_TEXT  "/editions/6100099/made-up-text.jpg"

/* P15: a cover is asked for by the title's number alone, and comes from the
 * provider that owns it.  P16: `art` fetches nothing.  P17: for a person. */
static void
test_books_p15_p16_p17(Fixture *fx, gconstpointer data)
{
	static const gchar *const foreign[] = {
		"url", "address", "ref", "reference", "hash", "size", "provider", "kind", "books", "file", "path", NULL
	};
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	g_autofree gchar *art = NULL;
	g_autofree gchar *no_proof = NULL;
	g_autofree gchar *wrong = NULL;
	gint64 title = ledger(fx);
	guint i;
	AxisTestReply reply;

	/* The record is one provider's (Open Library's), the cover another's. */
	N("UPDATE meta_title SET poster_ref = '" COVER "', poster_provider = 'hardcover' WHERE id = %" G_GINT64_FORMAT
		" RETURNING id", title);
	art = g_strdup_printf("{\"proof\":\"%s\",\"id\":%" G_GINT64_FORMAT "}", robin, title);
	no_proof = g_strdup_printf("{\"id\":%" G_GINT64_FORMAT "}", title);
	wrong = g_strdup_printf("{\"proof\":\"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\",\"id\":%" G_GINT64_FORMAT "}", title);

	/* Not held: asking for it does not fetch it. */
	g_free(expect(fx, "art", art, 404));
	axis_test_pump_for(200);
	g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->images), ==, 0);
	for (i = 0; foreign[i] != NULL; i++)
		g_free(tell(fx, robin, "art", 422, ID ",\"%s\":\"zz\"", title, foreign[i]));

	/* A page that shows the title has it fetched, from the image host of the
	 * cover's own provider and no other. */
	{
		g_autofree gchar *shown = tell(fx, robin, "title", 200, ID BOOKS, title);

		assert_holds(shown, "\"has_poster\":true");
		assert_lacks(shown, "6100003");
	}
	g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->images), ==, 1);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->library->images), ==, 0);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->r->fa->images), ==, 0);
	reply = call(fx, "art", art);
	assert_status(&reply, 200);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Type"), ==, "image/png");
	g_assert_cmpint(memcmp(reply.body, "\x89PNG", 4), ==, 0);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->images), ==, 1);

	/* P17: held, and still for a person alone. */
	g_free(expect(fx, "art", no_proof, 401));
	g_free(expect(fx, "art", wrong, 401));
	{
		g_autofree gchar *body = proof_body(robin);

		g_free(expect(fx, "logout", body, 200));
		g_free(expect(fx, "art", art, 401));
	}
}

/* P16: the fetch that a search or a title starts goes to the image host of
 * the provider and to no other, whatever that host answers, without the
 * account's token; what is no picture is not kept; and a provider that keeps
 * its covers behind a redirect is not asked for one at all. */
static void
test_books_p16_fetch(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	g_autofree gchar *found = tell(fx, robin, "search", 200, ",\"query\":\"saltmere\",\"kind\":\"book\"");
	AxisTestPlex *elsewhere = axis_test_plex_new();
	g_autofree gchar *origin = axis_test_plex_base(elsewhere);
	g_autofree gchar *away = g_strconcat(origin, "/zz.png", NULL);
	g_autofree gchar *hash = NULL;
	g_autoptr(GBytes) page = g_bytes_new_static("<html>not a picture</html>", 26);
	g_autoptr(GError) error = NULL;
	gint64 moved = axis_test_requests_book(fx->r, "Moved Tide", "Ann Example", 1960);
	gint64 text = axis_test_requests_book(fx->r, "Written Tide", "Ann Example", 1961);
	gint64 archived = axis_test_requests_book(fx->r, "Archived Tide", "Ann Example", 1962);
	gint64 deadline = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	/* Hardcover's, with its token: it is not sent for a picture. */
	assert_holds(found, "\"kind\":\"book\"");
	while (axis_test_hardcover_count(fx->hc, &fx->hc->images) == 0 && g_get_monotonic_time() < deadline)
		axis_test_pump_for(50);
	g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->images), >, 0);
	g_assert_cmpuint(axis_test_hardcover_count(fx->hc, &fx->hc->images_with_auth), ==, 0);

	/* A redirect to another host, and a page where a picture should be. */
	N("UPDATE meta_title SET poster_ref = '" COVER_MOVED "', poster_provider = 'hardcover' WHERE id = %" G_GINT64_FORMAT
		" RETURNING id", moved);
	N("UPDATE meta_title SET poster_ref = '" COVER_TEXT "', poster_provider = 'hardcover' WHERE id = %" G_GINT64_FORMAT
		" RETURNING id", text);
	axis_test_plex_route(fx->hc->api, COVER_MOVED, -1, AXIS_TEST_PLEX_REDIRECT, 302, away, 0);
	axis_test_plex_route_full(fx->hc->api, COVER_TEXT, 200, "image/png", page, NULL);
	{
		g_autofree gchar *a = tell(fx, robin, "title", 200, ID BOOKS, moved);
		g_autofree gchar *b = tell(fx, robin, "title", 200, ID BOOKS, text);

		assert_holds(a, "\"has_poster\":false");
		assert_holds(b, "\"has_poster\":false");
	}
	deadline = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
	while ((axis_test_plex_count(fx->hc->api, COVER_MOVED) == 0 || axis_test_plex_count(fx->hc->api, COVER_TEXT) == 0) &&
	       g_get_monotonic_time() < deadline)
		axis_test_pump_for(50);
	axis_test_pump_for(300);
	g_assert_cmpuint(axis_test_plex_count(fx->hc->api, COVER_MOVED), >, 0);
	g_assert_cmpuint(axis_test_plex_count(fx->hc->api, COVER_TEXT), >, 0);
	g_assert_cmpuint(axis_test_plex_n_requests(elsewhere), ==, 0);
	g_free(tell(fx, robin, "art", 404, ID, moved));
	g_free(tell(fx, robin, "art", 404, ID, text));
	axis_test_plex_free(elsewhere);

	/* Open Library's covers are behind a redirect: none is fetched for a
	 * portal, and one that Axis holds is shown. */
	N("UPDATE meta_title SET poster_ref = '/b/id/9000001' WHERE id = %" G_GINT64_FORMAT " RETURNING id", archived);
	{
		g_autofree gchar *shown = tell(fx, robin, "title", 200, ID BOOKS, archived);

		assert_holds(shown, "\"has_poster\":false");
	}
	axis_test_pump_for(300);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->library->images), ==, 0);
	g_free(tell(fx, robin, "art", 404, ID, archived));
	g_assert_true(axis_meta_artwork_fetch(fx->r->meta, "openlibrary", "/b/id/9000001", AXIS_META_ART_POSTER_SMALL, &hash,
		&error));
	g_assert_no_error(error);
	{
		g_autofree gchar *shown = tell(fx, robin, "title", 200, ID BOOKS, archived);
		AxisTestReply reply;
		g_autofree gchar *body = g_strdup_printf("{\"proof\":\"%s\"" ID "}", robin, archived);

		assert_holds(shown, "\"has_poster\":true");
		reply = call(fx, "art", body);
		assert_status(&reply, 200);
		axis_test_reply_clear(&reply);
	}
}

/* The seconds to wait that a refusal says, in its body and its header. */
static gint64
wait_of(
	Fixture     *fx,
	const gchar *proof,
	const gchar *query,
	const gchar *word
){
	g_autofree gchar *body = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"%s\",\"kind\":\"book\"}", proof, query);
	AxisTestReply reply = call(fx, "search", body);
	g_autoptr(JsonObject) object = NULL;
	const gchar *header = axis_test_reply_header(&reply, "Retry-After");
	gint64 wait;

	assert_status(&reply, 429);
	assert_api_reply(&reply);
	object = object_of(reply.body);
	g_assert_cmpstr(json_object_get_string_member(object, "error"), ==, word);
	wait = json_object_get_int_member(object, "wait");
	g_assert_nonnull(header);
	g_assert_cmpint(g_ascii_strtoll(header, NULL, 10), ==, wait);
	axis_test_reply_clear(&reply);
	return wait;
}

/* P18: the share of look-ups, in the name of the proof's person, and the
 * portal's own limits. */
static void
test_books_p18(Fixture *fx, gconstpointer data)
{
	const gint64 start = AXIS_TEST_REQUESTS_NOW_US;
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	g_autofree gchar *sam = login(fx, "sam", SAM_PASSWORD);
	g_autofree gchar *long_query = g_strnfill(101, 'q');
	gint64 title = ledger(fx);
	gint64 wait;
	guint asked;
	guint i;

	/* The share's clock stands, so that no question comes back meanwhile. */
	axis_meta_share_set_clock(fx->r->meta, start);
	for (i = 0; i < 3; i++) {
		g_autofree gchar *found = tell(fx, robin, "search", 200, ",\"query\":\"tide %c\",\"kind\":\"book\"", 'a' + i);

		assert_holds(found, "\"stale\":false");
	}
	asked = book_questions(fx);
	g_assert_cmpuint(asked, >, 0);
	/* The fourth: refused with the time to wait, and nothing is sent; for
	 * anyone, since all of them together have asked as much. */
	wait = wait_of(fx, robin, "tide z", "books-limit");
	g_assert_cmpint(wait, ==, 10);
	g_assert_cmpint(wait_of(fx, sam, "tide z", "books-limit"), ==, 6);
	/* What the memory and the store hold costs nothing, and movies go on. */
	g_free(tell(fx, sam, "search", 200, ",\"query\":\"tide a\",\"kind\":\"book\""));
	g_free(tell(fx, robin, "search", 200, ",\"query\":\"lantern\",\"kind\":\"movie\""));
	/* The page of a book whose record is not whole asks, and counts: beyond
	 * the share it has what the store holds. */
	N("UPDATE meta_title SET detail_fetched_at = NULL WHERE id = %" G_GINT64_FORMAT " RETURNING id", title);
	{
		g_autofree gchar *shown = tell(fx, robin, "title", 200, ID BOOKS, title);

		assert_holds(shown, "The Saltmere Ledger");
	}
	g_assert_cmpuint(book_questions(fx), ==, asked);

	/* After the time that was said, that person's search is asked; and then
	 * it is theirs that is used up, not sam's: the person of the proof is who
	 * asks. */
	axis_meta_share_set_clock(fx->r->meta, start + wait * G_USEC_PER_SEC);
	g_free(tell(fx, robin, "search", 200, ",\"query\":\"tide z\",\"kind\":\"book\""));
	g_assert_cmpint(wait_of(fx, robin, "tide y", "books-limit"), ==, 10);
	axis_meta_share_set_clock(fx->r->meta, start + (wait + 6) * G_USEC_PER_SEC);
	g_assert_cmpint(wait_of(fx, robin, "tide y", "books-limit"), ==, 4);
	g_free(tell(fx, sam, "search", 200, ",\"query\":\"tide y\",\"kind\":\"book\""));

	/* A title's page counts one: of the nine questions at once, nine pages,
	 * and the tenth asks nobody. */
	axis_meta_share_set_clock(fx->r->meta, start + G_TIME_SPAN_HOUR);
	for (i = 0; i < 10; i++) {
		gint64 brief = axis_test_requests_book(fx->r, "Made-up Tide", "Ann Example", 1950);

		N("UPDATE meta_title SET detail_fetched_at = NULL WHERE id = %" G_GINT64_FORMAT " RETURNING id", brief);
		asked = book_questions(fx);
		g_free(tell(fx, robin, "title", 200, ID BOOKS, brief));
		if (i < 9)
			g_assert_cmpuint(book_questions(fx), >, asked);
		else
			g_assert_cmpuint(book_questions(fx), ==, asked);
	}

	/* The portal's own: ten searches a minute for a person, whatever they
	 * cost; 100 characters; two pages. */
	axis_portal_api_set_time_offset(fx->api, 5 * G_TIME_SPAN_MINUTE);
	for (i = 0; i < AXIS_PORTAL_SEARCHES_A_MINUTE; i++)
		g_free(tell(fx, robin, "search", 200, ",\"query\":\"tide a\",\"kind\":\"book\""));
	g_assert_cmpint(wait_of(fx, robin, "tide a", "search-limit"), >, 0);
	asked = book_questions(fx);
	g_free(tell(fx, sam, "search", 422, ",\"query\":\"%s\",\"kind\":\"book\"", long_query));
	g_free(tell(fx, sam, "search", 422, ",\"query\":\"tide\",\"kind\":\"book\",\"page\":3"));
	g_assert_cmpuint(book_questions(fx), ==, asked);
}

/* P18: thirty searches a minute that ask a provider, of every kind together. */
static void
test_books_p18_in_all(Fixture *fx, gconstpointer data)
{
	const gchar *const people[][2] = { { "sam", SAM_PASSWORD }, { "tess", OTHER_PASSWORD }, { "vic", OTHER_PASSWORD } };
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	guint asked;
	guint p;
	guint i;

	for (p = 0; p < G_N_ELEMENTS(people); p++) {
		g_autofree gchar *proof = login(fx, people[p][0], people[p][1]);

		for (i = 0; i < AXIS_PORTAL_SEARCHES_A_MINUTE; i++)
			g_free(tell(fx, proof, "search", 200, ",\"query\":\"made-up %u of %u\",\"kind\":\"movie\"", i, p));
	}
	asked = book_questions(fx);
	g_assert_cmpint(wait_of(fx, robin, "tide", "search-limit"), >, 0);
	g_assert_cmpuint(book_questions(fx), ==, asked);
}

/* P19: the person's quota for books, their ceiling of a day, the portal's day
 * and their share of it: the engine's, whatever the caller does. */
static void
test_books_p19(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	g_autofree gchar *sam = login(fx, "sam", SAM_PASSWORD);
	g_autofree gchar *tess = login(fx, "tess", OTHER_PASSWORD);
	g_autofree gchar *vic = login(fx, "vic", OTHER_PASSWORD);
	gint64 titles[6];
	guint i;

	for (i = 0; i < G_N_ELEMENTS(titles); i++) {
		g_autofree gchar *name = g_strdup_printf("Made-up Tide %u", i);

		titles[i] = axis_test_requests_book(fx->r, name, "Ann Example", 1950 + (gint)i);
	}
	/* Their own limit for books, apart from movies: said by whoami, and held. */
	N("UPDATE app_user SET request_books_limit = 1 WHERE username = 'robin' RETURNING id");
	g_free(tell(fx, robin, "request", 200, ID ",\"kind\":\"book\"", titles[0]));
	for (i = 0; i < 3; i++) {
		g_autofree gchar *refused = tell(fx, robin, "request", 429, ID ",\"kind\":\"book\"", titles[1]);

		assert_holds(refused, "\"error\":\"quota\"");
		assert_holds(refused, "\"wait\":");
	}
	{
		g_autofree gchar *whoami = tell(fx, robin, "whoami", 200, BOOKS);

		assert_holds(whoami, "\"books\":{\"limit\":1,\"left\":0,");
		assert_holds(whoami, "\"movies\":{\"limit\":5,\"left\":5,");
	}
	g_free(ask_movie(fx, robin, film(fx, AXIS_TEST_REQUESTS_ORCHARD), 200));
	/* None at all: nothing is followed either. */
	N("UPDATE app_user SET request_books_limit = 0 WHERE username = 'vic' RETURNING id");
	{
		g_autofree gchar *refused = tell(fx, vic, "request", 429, ID ",\"kind\":\"book\"", titles[0]);

		assert_holds(refused, "\"error\":\"quota\"");
	}
	g_assert_cmpint(N("SELECT count(*) FROM request_follower"), ==, 0);
	/* The person's share of the portal's day (a third of 3), and the day. */
	g_assert_true(axis_settings_set(fx->r->settings, AXIS_REQUESTS_SETTING_PORTAL_DAY, "4", &error));
	g_assert_no_error(error);
	g_free(tell(fx, sam, "request", 200, ID ",\"kind\":\"book\"", titles[2]));
	{
		g_autofree gchar *refused = tell(fx, sam, "request", 429, ID ",\"kind\":\"book\"", titles[3]);

		assert_holds(refused, "\"error\":\"portal-share\"");
	}
	g_assert_true(axis_settings_set(fx->r->settings, AXIS_REQUESTS_SETTING_PORTAL_DAY, "3", &error));
	g_assert_no_error(error);
	{
		g_autofree gchar *refused = tell(fx, tess, "request", 429, ID ",\"kind\":\"book\"", titles[3]);

		assert_holds(refused, "\"error\":\"portal-limit\"");
	}
	/* The ceiling of 24 hours, which a withdrawal does not give back. */
	g_assert_true(axis_settings_set(fx->r->settings, AXIS_REQUESTS_SETTING_PORTAL_DAY, "1000", &error));
	g_assert_no_error(error);
	N("WITH r AS (INSERT INTO request (public_id, title_id, kind, requested_by, requested_name, made_by, via, created_at,"
		" counted_at, decision) SELECT lpad(n::text, 22, 'z'), %" G_GINT64_FORMAT ", 'book', %" G_GINT64_FORMAT ", 'tess', %"
		G_GINT64_FORMAT ", 'web', 'epoch'::timestamptz + %" G_GINT64_FORMAT "::bigint * interval '1 microsecond', now(),"
		" 'withdrawn' FROM generate_series(1, %d) n RETURNING 1) SELECT count(*) FROM r", titles[5], fx->tess, fx->tess,
		(gint64)AXIS_TEST_REQUESTS_NOW_US - G_TIME_SPAN_HOUR, AXIS_REQUESTS_MAX_A_DAY);
	{
		g_autofree gchar *refused = tell(fx, tess, "request", 429, ID ",\"kind\":\"book\"", titles[4]);

		assert_holds(refused, "\"error\":\"too-many\"");
	}
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE kind = 'book' AND via = 'portal'"), ==, 2);
	/* Another person's request is followed, and counts nothing. */
	{
		g_autofree gchar *follow = tell(fx, tess, "request", 200, ID ",\"kind\":\"book\"", titles[2]);

		assert_holds(follow, "\"outcome\":\"followed\"");
		assert_holds(follow, "\"books\":{\"limit\":5,\"left\":5,");
	}
}

/* P20: no line of the log carries what was typed, a book's title or an
 * author; a line names the title's number. */
static void
test_books_p20(Fixture *fx, gconstpointer data)
{
	static const gchar *const never[] = { "*zq-typed*", "*Saltmere*", "*Ann Example*", "*Novel of the Tide*" };
	static const GLogLevelFlags levels[] = {
		G_LOG_LEVEL_DEBUG, G_LOG_LEVEL_INFO, G_LOG_LEVEL_MESSAGE, G_LOG_LEVEL_WARNING
	};
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	gint64 title = ledger(fx);
	g_autofree gchar *line = g_strdup_printf("*request by robin for title %" G_GINT64_FORMAT ": made*", title);
	g_autofree gchar *made = NULL;
	g_autofree gchar *id = NULL;
	guint i;
	guint k;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	N("UPDATE meta_title SET subtitle = 'A Novel of the Tide', detail_fetched_at = NULL WHERE id = %" G_GINT64_FORMAT
		" RETURNING id", title);
	axis_meta_share_set_clock(fx->r->meta, AXIS_TEST_REQUESTS_NOW_US);
	for (i = 0; i < 3; i++)
		g_free(tell(fx, robin, "search", 200, ",\"query\":\"zq-typed %u\",\"kind\":\"book\"", i));
	g_free(tell(fx, robin, "search", 429, ",\"query\":\"zq-typed 9\",\"kind\":\"book\""));
	g_free(tell(fx, robin, "title", 200, ID BOOKS, title));
	made = tell(fx, robin, "request", 200, ID ",\"kind\":\"book\"", title);
	g_free(tell(fx, robin, "requests", 200, BOOKS));
	id = made_id(made);
	g_free(tell(fx, robin, "withdraw", 200, ",\"request\":\"%s\"", id));
	g_free(tell(fx, robin, "request", 422, ID ",\"kind\":\"book\",\"zq-typed\":\"zq-typed\"", title));
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, line), ==, 1);
	for (i = 0; i < G_N_ELEMENTS(never); i++) {
		for (k = 0; k < G_N_ELEMENTS(levels); k++) {
			if (axis_test_log_count(levels[k], never[i]) != 0) {
				g_autofree gchar *found = axis_test_log_find(levels[k], never[i]);

				g_error("a line of the log holds %s: %s", never[i], found);
			}
		}
	}
}

/* ── What the review of books in the portal found ───────────────── */

typedef struct
{
	SoupMessage *message;
	gint64       sent_us;
	gboolean     done;
	guint        status;
} Shot;

static void
on_shot(
	GObject      *source,
	GAsyncResult *result,
	gpointer      data
){
	Shot *shot = data;
	g_autoptr(GError) error = NULL;
	GBytes *bytes = soup_session_send_and_read_finish(SOUP_SESSION(source), result, &error);

	shot->status = soup_message_get_status(shot->message);
	shot->done = TRUE;
	g_clear_pointer(&bytes, g_bytes_unref);
}

/* An operation sent and not waited for (transfer full; shot_free()). */
static Shot *
shoot(
	Fixture     *fx,
	SoupSession *session,
	const gchar *operation,
	const gchar *body
){
	Shot *shot = g_new0(Shot, 1);
	g_autofree gchar *url = g_strdup_printf("http://127.0.0.1:%u" API "%s", (guint)fx->portal_port, operation);
	g_autofree gchar *bearer = g_strconcat("Bearer ", fx->token, NULL);
	g_autoptr(GBytes) payload = g_bytes_new(body, strlen(body));

	shot->message = soup_message_new("POST", url);
	soup_message_headers_replace(soup_message_get_request_headers(shot->message), "Authorization", bearer);
	soup_message_set_request_body_from_bytes(shot->message, "application/json", payload);
	shot->sent_us = g_get_monotonic_time();
	soup_session_send_and_read_async(session, shot->message, G_PRIORITY_DEFAULT, NULL, on_shot, shot);
	return shot;
}

static void
shot_free(gpointer data)
{
	Shot *shot = data;

	g_object_unref(shot->message);
	g_free(shot);
}

/* How many of @shots are answered. */
static guint
shots_done(GPtrArray *shots)
{
	guint n = 0;
	guint i;

	for (i = 0; i < shots->len; i++)
		n += ((const Shot *)g_ptr_array_index(shots, i))->done ? 1 : 0;
	return n;
}

/* Found by the review: the page of a book whose record is not whole waits for
 * the provider on one of the API's four threads, and a question already on its
 * way costs nothing of the share, so one person's reloads held every thread.
 * At most AXIS_PORTAL_API_BOOK_WAITS wait; the others have what the store
 * holds, at once.  Counted, not timed: while the provider does not answer
 * (the wait is 4 seconds), exactly that many calls may be answered at all
 * before the wait ends, and the place is given back for the next round. */
static void
test_books_waits(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	g_autoptr(SoupSession) session = soup_session_new_with_options("timeout", 60, "idle-timeout", 60, "max-conns",
		16, "max-conns-per-host", 16, NULL);
	/* Of four calls, two wait: written here, not taken from the constant, so
	 * that raising it fails this test. */
	const guint quick = 2;
	guint round;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	axis_meta_share_set_clock(fx->r->meta, AXIS_TEST_REQUESTS_NOW_US);
	for (round = 0; round < 2; round++) {
		gint64 title = axis_test_requests_book(fx->r, "Slow Tide", "Ann Example", 1950);
		g_autofree gchar *key = Q("SELECT provider_id FROM meta_title WHERE id = %" G_GINT64_FORMAT, title);
		g_autofree gchar *route = g_strdup_printf("/works/%s.json", key);
		g_autofree gchar *body = g_strdup_printf("{\"proof\":\"%s\"" ID BOOKS "}", robin, title);
		g_autoptr(GPtrArray) shots = g_ptr_array_new_with_free_func(shot_free);
		gint64 start;
		guint i;

		N("UPDATE meta_title SET detail_fetched_at = NULL WHERE id = %" G_GINT64_FORMAT " RETURNING id", title);
		axis_test_plex_route(fx->library->api, route, -1, AXIS_TEST_PLEX_HANG, 200, NULL, 0);
		/* One person opens the same page four times at once. */
		for (i = 0; i < AXIS_PORTAL_API_THREADS; i++)
			g_ptr_array_add(shots, shoot(fx, session, "title", body));
		start = g_get_monotonic_time();
		/* The calls beyond the waiting ones are answered long before the
		 * four seconds are out (three seconds: a generous bound). */
		while (shots_done(shots) < quick &&
		       g_get_monotonic_time() - start < 3 * G_USEC_PER_SEC)
			axis_test_pump_for(20);
		g_assert_cmpuint(shots_done(shots), ==, quick);
		for (i = 0; i < shots->len; i++) {
			const Shot *shot = g_ptr_array_index(shots, i);

			if (shot->done)
				g_assert_cmpuint(shot->status, ==, 200);
		}
		/* The others wait out the provider and then have what the store holds. */
		while (shots_done(shots) < shots->len && g_get_monotonic_time() - start < 30 * G_USEC_PER_SEC)
			axis_test_pump_for(20);
		g_assert_cmpuint(shots_done(shots), ==, shots->len);
		for (i = 0; i < shots->len; i++)
			g_assert_cmpuint(((const Shot *)g_ptr_array_index(shots, i))->status, ==, 200);
	}
}

/* Found by the review: a book that a person who is not an administrator
 * opens is not marked as viewed, so that the refresh job does not ask the
 * provider about every page that was opened beyond the share, on nobody's
 * share.  An administrator's, and a job's, still counts. */
static void
test_books_not_viewed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	g_autoptr(GError) error = NULL;
	AxisMetaRefreshReport report;
	AxisMetaTitleAnswer answer;
	gint64 films[1] = { film(fx, AXIS_TEST_REQUESTS_ORCHARD) };
	gint64 mine = axis_test_requests_book(fx->r, "Looked At Tide", "Ann Example", 1950);
	gint64 kept = axis_test_requests_book(fx->r, "Read By Admin Tide", "Ann Example", 1950);
	guint before;
	guint i;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	axis_meta_share_set_clock(fx->r->meta, AXIS_TEST_REQUESTS_NOW_US);
	N("UPDATE meta_title SET viewed_at = NULL, detail_fetched_at = NULL RETURNING id");
	/* Through the portal. */
	g_free(tell(fx, robin, "title", 200, ID BOOKS, mine));
	g_free(tell(fx, robin, "title", 200, ID, films[0]));
	g_assert_cmpint(N("SELECT count(*) FROM meta_title WHERE id = %" G_GINT64_FORMAT " AND viewed_at IS NOT NULL", mine),
		==, 0);
	/* Through the engine, for a person, and for an administrator or a job. */
	g_assert_true(axis_meta_get_title_for(fx->r->meta, fx->r->robin, mine, 0, &answer, &error));
	axis_meta_title_answer_clear(&answer);
	g_assert_cmpint(N("SELECT count(*) FROM meta_title WHERE id = %" G_GINT64_FORMAT " AND viewed_at IS NOT NULL", mine),
		==, 0);
	g_assert_true(axis_meta_get_title_for(fx->r->meta, 0, kept, 0, &answer, &error));
	axis_meta_title_answer_clear(&answer);
	g_assert_cmpint(N("SELECT count(*) FROM meta_title WHERE id = %" G_GINT64_FORMAT " AND viewed_at IS NOT NULL", kept),
		==, 1);
	/* Many pages opened beyond the share: the job asks about none of them. */
	N("UPDATE meta_title SET viewed_at = NULL, detail_fetched_at = NULL WHERE kind = 'book' RETURNING id");
	for (i = 0; i < 12; i++) {
		gint64 id = axis_test_requests_book(fx->r, "Never Whole Tide", "Ann Example", 1950);

		N("UPDATE meta_title SET detail_fetched_at = NULL WHERE id = %" G_GINT64_FORMAT " RETURNING id", id);
		g_free(tell(fx, robin, "title", 200, ID BOOKS, id));
	}
	g_assert_cmpint(N("SELECT count(*) FROM meta_title WHERE kind = 'book' AND viewed_at IS NOT NULL"), ==, 0);
	before = book_questions(fx);
	g_assert_true(axis_meta_run_refresh(fx->r->meta, NULL, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(book_questions(fx), ==, before);
}

/* Found by the review: a title the answer may not name (a book for a caller
 * that does not say books, one marked as adult, any while Books is off) is
 * answered as a number never given before anything is fetched: its cover is
 * not asked of the provider, and no record. */
static void
test_books_hidden_title_fetches_nothing(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	gint64 plain = axis_test_requests_book(fx->r, "First Tide", "Ann Example", 1932);
	gint64 adult = axis_test_requests_book(fx->r, "Second Tide", "Ann Example", 1933);
	gint64 off = axis_test_requests_book(fx->r, "Third Tide", "Ann Example", 1934);
	g_autofree gchar *never = NULL;
	g_autofree gchar *unsaid = NULL;
	g_autofree gchar *marked = NULL;
	g_autofree gchar *switched_off = NULL;
	guint images;
	guint asked;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	N("UPDATE meta_title SET poster_ref = '/editions/7700001/a.jpg', poster_provider = 'hardcover',"
		" detail_fetched_at = NULL WHERE id = %" G_GINT64_FORMAT " RETURNING id", plain);
	N("UPDATE meta_title SET poster_ref = '/editions/7700002/a.jpg', poster_provider = 'hardcover', adult = true,"
		" detail_fetched_at = NULL WHERE id = %" G_GINT64_FORMAT " RETURNING id", adult);
	N("UPDATE meta_title SET poster_ref = '/editions/7700003/a.jpg', poster_provider = 'hardcover',"
		" detail_fetched_at = NULL WHERE id = %" G_GINT64_FORMAT " RETURNING id", off);
	axis_test_plex_route(fx->hc->api, "/editions/7700001/a.jpg", -1, AXIS_TEST_PLEX_HANG, 200, NULL, 0);
	axis_test_plex_route(fx->hc->api, "/editions/7700002/a.jpg", -1, AXIS_TEST_PLEX_HANG, 200, NULL, 0);
	axis_test_plex_route(fx->hc->api, "/editions/7700003/a.jpg", -1, AXIS_TEST_PLEX_HANG, 200, NULL, 0);
	never = tell(fx, robin, "title", 404, ID BOOKS, (gint64)987654321);
	images = axis_test_plex_n_requests(fx->hc->api);
	asked = book_questions(fx);
	/* A book, for a caller that does not say books; marked as adult, saying so. */
	unsaid = tell(fx, robin, "title", 404, ID, plain);
	g_assert_cmpstr(unsaid, ==, never);
	marked = tell(fx, robin, "title", 404, ID BOOKS, adult);
	g_assert_cmpstr(marked, ==, never);
	/* While Books is off. */
	books_on(fx, FALSE);
	switched_off = tell(fx, robin, "title", 404, ID BOOKS, off);
	g_assert_cmpstr(switched_off, ==, never);
	g_assert_cmpuint(axis_test_plex_n_requests(fx->hc->api), ==, images);
	g_assert_cmpuint(book_questions(fx), ==, asked);
	g_assert_cmpuint(axis_test_plex_count(fx->hc->api, "/editions/7700001/a.jpg"), ==, 0);
	g_assert_cmpuint(axis_test_plex_count(fx->hc->api, "/editions/7700002/a.jpg"), ==, 0);
	g_assert_cmpuint(axis_test_plex_count(fx->hc->api, "/editions/7700003/a.jpg"), ==, 0);
}

/* Found by the review: a search of books that the share refuses sent nothing,
 * and gives its entry in the person's ten and the portal's thirty a minute
 * back, so that refusals do not use up the searches of movies; the operation
 * itself still counts in the person's 240 a minute. */
static void
test_books_refused_search_not_counted(Fixture *fx, gconstpointer data)
{
	const gchar *const people[][2] = { { "sam", SAM_PASSWORD }, { "tess", OTHER_PASSWORD }, { "vic", OTHER_PASSWORD } };
	g_autofree gchar *robin = login(fx, "robin", ROBIN_PASSWORD);
	g_autofree gchar *sam = login(fx, "sam", SAM_PASSWORD);
	guint asked;
	guint p;
	guint i;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	axis_meta_share_set_clock(fx->r->meta, AXIS_TEST_REQUESTS_NOW_US);
	/* The share of all is used up, as by three searches of Axis's own page. */
	for (i = 0; i < 3; i++)
		g_free(tell(fx, robin, "search", 200, ",\"query\":\"tide %c\",\"kind\":\"book\"", 'a' + i));
	asked = book_questions(fx);
	/* More refusals than the person's ten a minute: each says "books-limit",
	 * never "search-limit". */
	for (i = 0; i < AXIS_PORTAL_SEARCHES_A_MINUTE + 5; i++)
		g_assert_cmpint(wait_of(fx, robin, "tide z", "books-limit"), >, 0);
	/* And all of the people together, more than the portal's thirty. */
	for (p = 0; p < G_N_ELEMENTS(people); p++) {
		g_autofree gchar *proof = login(fx, people[p][0], people[p][1]);

		for (i = 0; i < AXIS_PORTAL_SEARCHES_A_MINUTE; i++)
			wait_of(fx, proof, "tide z", "books-limit");
	}
	g_assert_cmpuint(book_questions(fx), ==, asked);
	/* A search of a movie, of the same person: not refused. */
	g_free(tell(fx, robin, "search", 200, ",\"query\":\"lantern\",\"kind\":\"movie\""));
	g_free(tell(fx, sam, "search", 200, ",\"query\":\"orchard\",\"kind\":\"movie\""));
	/* Not a way to search without a limit: the person's 240 operations a
	 * minute count every one, refused or not. */
	for (i = 0; i < AXIS_PORTAL_PERSON_OPS_A_MINUTE + 5; i++) {
		g_autofree gchar *body = g_strdup_printf("{\"proof\":\"%s\",\"query\":\"tide z\",\"kind\":\"book\"}", robin);
		AxisTestReply reply = call(fx, "search", body);
		g_autoptr(JsonObject) object = NULL;

		assert_status(&reply, 429);
		object = object_of(reply.body);
		if (g_strcmp0(json_object_get_string_member(object, "error"), "person-limit") == 0) {
			axis_test_reply_clear(&reply);
			break;
		}
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpuint(i, <, AXIS_PORTAL_PERSON_OPS_A_MINUTE);
	g_assert_cmpuint(book_questions(fx), ==, asked);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	AXIS_TEST_ADD_DB_CASE("/web/auth/login-from-portal-address", Fixture, NULL, test_portal_peers_login);
	AXIS_TEST_ADD_DB_CASE("/web/auth/portal-addresses-as-written", Fixture, NULL, test_portal_peers_forms);
	AXIS_TEST_ADD_DB_CASE("/web/auth/portal-address-forwarded", Fixture, GUINT_TO_POINTER(BEHIND_PROXIES),
		test_portal_peers_forwarded);
	AXIS_TEST_ADD_DB_CASE("/portal/api/listener/only-the-portals-addresses", Fixture, NULL, test_portal_peers_gate);
	AXIS_TEST_ADD_DB_CASE("/web/attention/portal-limit-sustained", Fixture, NULL, test_limit_sustained);
	AXIS_TEST_ADD_DB_CASE("/web/attention/portal-reached-a-limit", Fixture, NULL, test_limit_notice);
	AXIS_TEST_ADD_DB_CASE("/portal/api/listener/only-the-api", Fixture, NULL, test_listener);
	AXIS_TEST_ADD_DB_CASE("/portal/api/token/gate", Fixture, NULL, test_gate);
	AXIS_TEST_ADD_DB_CASE("/web/portal/token-shown-once", Fixture, NULL, test_token_page);
	AXIS_TEST_ADD_DB_CASE("/portal/api/token/wrong-throttled", Fixture, NULL, test_token_throttle);
	AXIS_TEST_ADD_DB_CASE("/portal/api/scope/every-other-route", Fixture, NULL, test_every_route);
	AXIS_TEST_ADD_DB_CASE("/portal/api/scope/member-not-defined", Fixture, NULL, test_members);
	AXIS_TEST_ADD_DB_CASE("/portal/api/login/uniform-failures", Fixture, NULL, test_login);
	AXIS_TEST_ADD_DB_CASE("/portal/api/proof/anothers-request", Fixture, NULL, test_proof);
	AXIS_TEST_ADD_DB_CASE("/portal/api/proof/account-changes", Fixture, NULL, test_account_changes);
	AXIS_TEST_ADD_DB_CASE("/web/auth/no-session-for-requester", Fixture, GUINT_TO_POINTER(OUTSIDE_SESSION),
		test_no_session_for_requester);
	AXIS_TEST_ADD_DB_CASE("/portal/api/fields/answers", Fixture, NULL, test_answers);
	AXIS_TEST_ADD_DB_CASE("/portal/api/fields/not-out", Fixture, NULL, test_not_out);
	AXIS_TEST_ADD_DB_CASE("/portal/api/search/provider-unreachable", Fixture, NULL, test_search_stale);
	AXIS_TEST_ADD_DB_CASE("/portal/api/limits/one-password", Fixture, NULL, test_login_throttle);
	AXIS_TEST_ADD_DB_CASE("/portal/api/limits/across-names", Fixture, NULL, test_login_ceiling);
	AXIS_TEST_ADD_DB_CASE("/portal/api/hashing/queue-bounded", Fixture, NULL, test_hashing);
	AXIS_TEST_ADD_DB_CASE("/portal/api/end-sessions/is-the-end", Fixture, NULL, test_end_sessions_is_the_end);
	AXIS_TEST_ADD_DB_CASE("/portal/api/end-sessions/killed-at-that-moment", Fixture, NULL, test_end_sessions_killed);
	AXIS_TEST_ADD_DB_CASE("/portal/api/end-sessions/between-the-two", Fixture, NULL, test_end_sessions_between);
	AXIS_TEST_ADD_DB_CASE("/portal/api/end-sessions/answer-lost", Fixture, NULL, test_end_sessions_answer_lost);
	AXIS_TEST_ADD_DB_CASE("/portal/api/end-sessions/older-answer", Fixture, NULL, test_end_sessions_older_answer);
	AXIS_TEST_ADD_DB_CASE("/portal/api/end-sessions/fails-whole", Fixture, NULL, test_end_sessions_fails);
	AXIS_TEST_ADD_DB_CASE("/portal/api/end-sessions/engine-untouched", Fixture, NULL,
		test_end_sessions_engine_untouched);
	AXIS_TEST_ADD_DB_CASE("/portal/api/cut-off/end", Fixture, GUINT_TO_POINTER(CUT_FIRST + CUT_END), test_cut_off);
	AXIS_TEST_ADD_DB_CASE("/portal/api/cut-off/disable", Fixture, GUINT_TO_POINTER(CUT_FIRST + CUT_DISABLE), test_cut_off);
	AXIS_TEST_ADD_DB_CASE("/portal/api/cut-off/password", Fixture, GUINT_TO_POINTER(CUT_FIRST + CUT_NEW_PASSWORD), test_cut_off);
	AXIS_TEST_ADD_DB_CASE("/portal/api/cut-off/role", Fixture, GUINT_TO_POINTER(CUT_FIRST + CUT_ROLE), test_cut_off);
	AXIS_TEST_ADD_DB_CASE("/portal/api/cut-off/delete", Fixture, GUINT_TO_POINTER(CUT_FIRST + CUT_DELETE), test_cut_off);
	AXIS_TEST_ADD_DB_CASE("/portal/api/cut-off/row-unwritten", Fixture, NULL, test_cut_off_row_unwritten);
	AXIS_TEST_ADD_DB_CASE("/portal/api/cut-off/token", Fixture, NULL, test_cut_off_token);
	AXIS_TEST_ADD_DB_CASE("/web/auth/cut-off-during-login", Fixture, NULL, test_cut_off_engine_login);
	AXIS_TEST_ADD_DB_CASE("/portal/api/limits/search-budget", Fixture, NULL, test_search_budget);
	AXIS_TEST_ADD_DB_CASE("/portal/api/limits/daily-ceiling", Fixture, NULL, test_request_limits);
	AXIS_TEST_ADD_DB_CASE("/portal/api/limits/one-persons-share", Fixture, NULL, test_portal_share);
	AXIS_TEST_ADD_DB_CASE("/portal/api/limits/operation-budgets", Fixture, NULL, test_operation_budgets);
	AXIS_TEST_ADD_DB_CASE("/portal/api/limits/home-page", Fixture, NULL, test_home_page_budget);
	AXIS_TEST_ADD_DB_CASE("/portal/api/fields/follower-asked-at", Fixture, NULL, test_follower_asked_at);
	AXIS_TEST_ADD_DB_CASE("/portal/api/fields/mark-not-known", Fixture, NULL, test_mark_not_known);
	AXIS_TEST_ADD_DB_CASE("/portal/api/fields/kind-off", Fixture, NULL, test_kind_off);
	AXIS_TEST_ADD_DB_CASE("/portal/api/books/p2-portal-of-before", Fixture, GUINT_TO_POINTER(WITH_BOOKS),
		test_books_portal_of_before);
	AXIS_TEST_ADD_DB_CASE("/portal/api/books/p1-p7-operations", Fixture, GUINT_TO_POINTER(WITH_BOOKS), test_books_p1_p7);
	AXIS_TEST_ADD_DB_CASE("/portal/api/books/p2-says-so", Fixture, GUINT_TO_POINTER(WITH_BOOKS), test_books_p2_says_so);
	AXIS_TEST_ADD_DB_CASE("/portal/api/books/p3-request", Fixture, GUINT_TO_POINTER(WITH_BOOKS), test_books_p3);
	AXIS_TEST_ADD_DB_CASE("/portal/api/books/p4-a-number-never-given", Fixture, GUINT_TO_POINTER(WITH_BOOKS),
		test_books_p4);
	AXIS_TEST_ADD_DB_CASE("/portal/api/books/p5-p6-off-and-anothers", Fixture, GUINT_TO_POINTER(WITH_BOOKS),
		test_books_p5_p6);
	AXIS_TEST_ADD_DB_CASE("/portal/api/books/p8-p9-p13-members", Fixture, GUINT_TO_POINTER(WITH_BOOKS),
		test_books_p8_p9_p13);
	AXIS_TEST_ADD_DB_CASE("/portal/api/books/p10-available", Fixture, GUINT_TO_POINTER(WITH_BOOKS), test_books_p10);
	AXIS_TEST_ADD_DB_CASE("/portal/api/books/p11-not-out", Fixture, GUINT_TO_POINTER(WITH_BOOKS), test_books_p11);
	AXIS_TEST_ADD_DB_CASE("/portal/api/books/p12-lengths", Fixture, GUINT_TO_POINTER(WITH_BOOKS), test_books_p12);
	g_test_add_func("/portal/api/books/p12-authors", test_books_authors_text);
	AXIS_TEST_ADD_DB_CASE("/portal/api/books/p14-not-answered", Fixture, GUINT_TO_POINTER(WITH_HARDCOVER),
		test_books_p14);
	AXIS_TEST_ADD_DB_CASE("/portal/api/books/p15-p16-p17-covers", Fixture, GUINT_TO_POINTER(WITH_HARDCOVER),
		test_books_p15_p16_p17);
	AXIS_TEST_ADD_DB_CASE("/portal/api/books/p16-fetch", Fixture, GUINT_TO_POINTER(WITH_HARDCOVER), test_books_p16_fetch);
	AXIS_TEST_ADD_DB_CASE("/portal/api/books/p18-share", Fixture, GUINT_TO_POINTER(WITH_BOOKS), test_books_p18);
	AXIS_TEST_ADD_DB_CASE("/portal/api/books/p18-in-all", Fixture, GUINT_TO_POINTER(WITH_BOOKS), test_books_p18_in_all);
	AXIS_TEST_ADD_DB_CASE("/portal/api/books/p19-quotas", Fixture, GUINT_TO_POINTER(WITH_BOOKS), test_books_p19);
	AXIS_TEST_ADD_DB_CASE("/portal/api/books/p20-log", Fixture, GUINT_TO_POINTER(WITH_BOOKS), test_books_p20);
	AXIS_TEST_ADD_DB_CASE("/portal/api/books/review-threads-that-wait", Fixture, GUINT_TO_POINTER(WITH_BOOKS),
		test_books_waits);
	AXIS_TEST_ADD_DB_CASE("/portal/api/books/review-not-viewed", Fixture, GUINT_TO_POINTER(WITH_BOOKS),
		test_books_not_viewed);
	AXIS_TEST_ADD_DB_CASE("/portal/api/books/review-hidden-fetches-nothing", Fixture, GUINT_TO_POINTER(WITH_HARDCOVER),
		test_books_hidden_title_fetches_nothing);
	AXIS_TEST_ADD_DB_CASE("/portal/api/books/review-refused-search-not-counted", Fixture,
		GUINT_TO_POINTER(WITH_BOOKS), test_books_refused_search_not_counted);
	AXIS_TEST_ADD_DB_CASE("/portal/api/login/engine-queue-full", Fixture, NULL, test_engine_queue_full);

	return g_test_run();
}
