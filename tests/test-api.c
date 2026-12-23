/*
 * test-api.c - the API listener: its gate, its tokens, the maker's
 * account, and the record of acting calls
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-automation-api, slice A1; the `automation-api` and `web-auth`
 * specifications.)  The API listener runs on the test's own main loop, on a
 * port the system gave, with the test's own database and real accounts:
 *
 *   alice   an administrator who makes tokens
 *   bob     another administrator (so that alice may be disabled)
 *   uma     an ordinary user
 *
 * Every test tries to cross a barrier and expects to be refused.  The
 * conversions' operations are tested through the engine they call
 * (tests/test-compat-folder.c and the conversions' own tests); here they
 * appear for the scope, the record of acting calls and the strict input.
 */

#include <glib.h>
#include <htmx-glib.h>
#include <json-glib/json-glib.h>
#include <libsoup/soup.h>
#include <string.h>

#include "api/axis-api.h"
#include "api/axis-api-doc.h"
#include "api/axis-api-tokens.h"
#include "api/axis-api-write.h"
#include "axis-test-db.h"
#include "axis-test-jobs.h"
#include "axis-test-web.h"
#include "core/axis-settings.h"
#include "transcode/axis-conversion.h"
#include "web/axis-password.h"
#include "web/axis-secret.h"
#include "web/axis-user-store.h"
#include "web/axis-web-auth.h"
#include "web/axis-web-auth-portal.h"

typedef struct
{
	AxisTestDb    *db;
	AxisDbPool    *pool;
	AxisWebAuth   *auth;
	AxisApiTokens *tokens;
	AxisSettings  *settings;
	AxisApi       *api;
	HtmxServer    *server;
	SoupSession   *session;
	guint16        port;
	gint64         alice;
	gint64         bob;
	gint64         uma;
	gchar         *token;	/* alice's, read and act */
	gint64         token_id;
	gchar         *reader;	/* alice's, read */
} Fixture;

#define SKIP_WITHOUT_DB(fx) do { if ((fx)->db == NULL) return; } while (0)

static gboolean
revoke_maker(
	AxisDbConn      *conn,
	gint64           id,
	AxisUserRevoke   why,
	gpointer         user_data,
	GError         **error
){
	AxisApiRevokeReason reason = why == AXIS_USER_REVOKE_DISABLED ? AXIS_API_REVOKED_MAKER_DISABLED :
		why == AXIS_USER_REVOKE_DEMOTED ? AXIS_API_REVOKED_MAKER_DEMOTED : AXIS_API_REVOKED_MAKER_DELETED;

	return axis_api_tokens_revoke_maker(user_data, conn, id, "axis", reason, error);
}

static gint64
account(
	Fixture      *fx,
	const gchar  *name,
	AxisUserRole  role
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *hash = axis_password_hash("a made-up password of the tests", &error);
	AxisUser *user;
	gint64 id;

	g_assert_no_error(error);
	user = axis_user_store_create(fx->pool, name, hash, role, &error);
	g_assert_no_error(error);
	g_assert_nonnull(user);
	id = user->id;
	axis_user_free(user);
	return id;
}

static gchar *
make_token(
	Fixture     *fx,
	gint64       maker,
	const gchar *maker_name,
	const gchar *name,
	AxisApiScope scope,
	gint64      *id
){
	g_autoptr(GError) error = NULL;
	gchar *token = NULL;
	gint64 made = 0;

	g_assert_true(axis_api_tokens_create(fx->tokens, fx->pool, maker, maker_name, name, scope, 90, &token, &made,
		&error));
	g_assert_no_error(error);
	if (id != NULL)
		*id = made;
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
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "API: * could not be answered*");
	fx->db = axis_test_db_new();
	if (fx->db == NULL)
		return;
	g_assert_true(axis_password_init());
	axis_password_use_test_cost();
	fx->pool = axis_test_jobs_pool(fx->db, 4);
	fx->auth = axis_web_auth_new(NULL, "", AXIS_SECURE_COOKIES_AUTO, &error);
	g_assert_no_error(error);
	fx->tokens = axis_api_tokens_new();
	axis_user_store_set_revoke_func(revoke_maker, fx->tokens);
	fx->alice = account(fx, "alice", AXIS_USER_ROLE_ADMIN);
	fx->bob = account(fx, "bob", AXIS_USER_ROLE_ADMIN);
	fx->uma = account(fx, "uma", AXIS_USER_ROLE_USER);
	fx->token = make_token(fx, fx->alice, "alice", "home-agent", AXIS_API_SCOPE_ACT, &fx->token_id);
	fx->reader = make_token(fx, fx->alice, "alice", "home-reader", AXIS_API_SCOPE_READ, NULL);

	fx->settings = axis_settings_new();
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_CONVERSION_MODULE_ID, axis_conversions_get_setting_table(),
		&error));
	g_assert_no_error(error);
	g_assert_true(axis_settings_load(fx->settings, fx->pool, &error));
	g_assert_no_error(error);

	memset(&engine, 0, sizeof(engine));
	engine.pool = fx->pool;
	engine.tokens = fx->tokens;
	engine.auth = fx->auth;
	engine.settings = fx->settings;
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
	if (fx->db == NULL)
		return;
	g_object_unref(fx->session);
	htmx_server_stop(fx->server);
	axis_api_free(fx->api);
	g_object_unref(fx->server);
	axis_user_store_set_revoke_func(NULL, NULL);
	axis_secret_free(fx->token);
	axis_secret_free(fx->reader);
	axis_api_tokens_free(fx->tokens);
	axis_settings_unref(fx->settings);
	axis_web_auth_free(fx->auth);
	axis_db_pool_free(fx->pool);
	axis_test_db_free(fx->db);
}

/* One request; @extra: header name and value pairs, ended by NULL. */
static AxisTestReply
call(
	Fixture            *fx,
	const gchar        *method,
	const gchar        *path,
	const gchar        *token,
	const gchar        *body,
	const gchar *const *extra
){
	g_autofree gchar *url = g_strdup_printf("http://127.0.0.1:%u%s", (guint)fx->port, path);
	g_autoptr(GError) error = NULL;
	SoupMessage *message = soup_message_new(method, url);
	AxisTestReply reply = { 0 };
	GBytes *bytes;
	guint i;

	g_assert_nonnull(message);
	if (token != NULL) {
		g_autofree gchar *value = g_strconcat("Bearer ", token, NULL);

		soup_message_headers_append(soup_message_get_request_headers(message), "Authorization", value);
	}
	for (i = 0; extra != NULL && extra[i] != NULL && extra[i + 1] != NULL; i += 2)
		soup_message_headers_append(soup_message_get_request_headers(message), extra[i], extra[i + 1]);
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

static JsonNode *
json_of(const gchar *text)
{
	g_autoptr(JsonParser) parser = json_parser_new();

	g_assert_true(json_parser_load_from_data(parser, text, -1, NULL));
	return json_node_copy(json_parser_get_root(parser));
}

/* The answer is an error of the API's one shape, with that word. */
static void
assert_error(
	AxisTestReply *reply,
	guint          status,
	const gchar   *word
){
	g_autoptr(JsonNode) node = json_of(reply->body);
	g_autofree gchar *problem = NULL;

	g_assert_cmpuint(reply->status, ==, status);
	if (!axis_api_check_answer(axis_api_error_schema(), node, &problem))
		g_error("not an error of the API's shape: %s (%s)", problem, reply->body);
	g_assert_cmpstr(json_object_get_string_member(json_node_get_object(node), "error"), ==, word);
	g_assert_null(axis_test_reply_header(reply, "Access-Control-Allow-Origin"));
	g_assert_null(axis_test_reply_header(reply, "Set-Cookie"));
}

/* How many recorded log lines, of any level, match @pattern. */
static guint
logged(const gchar *text)
{
	g_autofree gchar *pattern = g_strdup_printf("*%s*", text);

	return axis_test_log_count(G_LOG_LEVEL_MESSAGE, pattern) + axis_test_log_count(G_LOG_LEVEL_INFO, pattern) +
		axis_test_log_count(G_LOG_LEVEL_WARNING, pattern) + axis_test_log_count(G_LOG_LEVEL_DEBUG, pattern);
}

static gchar *
query(
	Fixture     *fx,
	const gchar *sql
){
	return axis_test_db_query(fx->db, sql);
}

/* ── The listener ─────────────────────────────────────────────── */

static void
test_only_the_api(Fixture *fx, gconstpointer data)
{
	static const gchar *const paths[] = {
		"/", "/login", "/healthz", "/static/axis.css", "/api/v1/worker/claim", "/api/v1/portal/hello", NULL
	};
	guint i;

	SKIP_WITHOUT_DB(fx);
	for (i = 0; paths[i] != NULL; i++) {
		AxisTestReply reply = call(fx, "GET", paths[i], fx->token, NULL, NULL);

		assert_error(&reply, 404, "not-found");
		g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Type"), ==, "application/json; charset=utf-8");
		axis_test_reply_clear(&reply);
	}
}

static void
test_get_token(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autoptr(JsonNode) node = NULL;
	g_autofree gchar *problem = NULL;
	JsonObject *token;

	SKIP_WITHOUT_DB(fx);
	reply = call(fx, "GET", "/api/v1/token", fx->token, NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	node = json_of(reply.body);
	g_assert_true(axis_api_check_answer(axis_api_operation_by_id("get_token")->answer, node, &problem));
	token = json_object_get_object_member(json_node_get_object(node), "token");
	g_assert_cmpstr(json_object_get_string_member(token, "actor"), ==, "alice via API (home-agent)");
	g_assert_cmpstr(json_object_get_string_member(token, "scope"), ==, "act");
	g_assert_cmpstr(axis_test_reply_header(&reply, "Cache-Control"), ==, "no-store");
	axis_test_reply_clear(&reply);
}

/* ── Tokens ───────────────────────────────────────────────────── */

static void
test_hash_only(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *hash = NULL;
	g_autofree gchar *sql = NULL;
	g_autofree gchar *found = NULL;
	g_autofree gchar *rows = NULL;

	SKIP_WITHOUT_DB(fx);
	hash = axis_token_hash(fx->token);
	sql = g_strdup_printf("SELECT count(*) FROM api_token WHERE token_hash = '%s'", hash);
	found = query(fx, sql);
	g_assert_cmpstr(found, ==, "1");
	/* No column holds the token itself, nor the log. */
	g_free(sql);
	sql = g_strdup_printf("SELECT count(*) FROM api_token t WHERE t::text LIKE '%%%s%%'", fx->token + 8);
	rows = query(fx, sql);
	g_assert_cmpstr(rows, ==, "0");
	g_assert_cmpuint(logged(fx->token + 8), ==, 0);
}

static void
test_revoked(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *why = NULL;
	AxisTestReply reply;
	gboolean changed = FALSE;

	SKIP_WITHOUT_DB(fx);
	g_assert_true(axis_api_tokens_revoke_stored(fx->tokens, fx->pool, fx->token_id, "bob", AXIS_API_REVOKED_BY_HAND,
		&changed, &error));
	g_assert_no_error(error);
	g_assert_true(changed);
	reply = call(fx, "GET", "/api/v1/token", fx->token, NULL, NULL);
	assert_error(&reply, 401, "unauthorized");
	axis_test_reply_clear(&reply);
	why = query(fx, "SELECT revoked_by || ' ' || revoked_reason FROM api_token WHERE name = 'home-agent'");
	g_assert_cmpstr(why, ==, "bob by-hand");
}

static void
test_expired(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *hash = NULL;
	AxisTestReply reply;
	guint i;

	SKIP_WITHOUT_DB(fx);
	hash = axis_token_hash(fx->token);
	/* Its time passed a second ago. */
	axis_api_tokens_put(fx->tokens, fx->token_id, hash, "home-agent", AXIS_API_SCOPE_ACT, fx->alice, "alice",
		g_get_real_time() - G_USEC_PER_SEC, FALSE);
	/* More than the free wrong tokens: an expired token is not counted. */
	for (i = 0; i < AXIS_API_TOKEN_FREE_FAILURES + 2; i++) {
		reply = call(fx, "GET", "/api/v1/token", fx->token, NULL, NULL);
		assert_error(&reply, 401, "token-expired");
		axis_test_reply_clear(&reply);
	}
	reply = call(fx, "GET", "/api/v1/token", "axisapi_" "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", NULL, NULL);
	assert_error(&reply, 401, "unauthorized");
	axis_test_reply_clear(&reply);
}

static void
test_sixteen(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gchar *token = NULL;
	gint64 id = 0;
	guint i;

	SKIP_WITHOUT_DB(fx);
	/* Two are active already. */
	for (i = 2; i < AXIS_API_TOKENS_MAX_ACTIVE; i++) {
		g_autofree gchar *name = g_strdup_printf("agent-%u", i);

		axis_secret_free(make_token(fx, fx->bob, "bob", name, AXIS_API_SCOPE_READ, NULL));
	}
	g_assert_false(axis_api_tokens_create(fx->tokens, fx->pool, fx->bob, "bob", "one-more", AXIS_API_SCOPE_READ, 90, &token, &id,
		&error));
	g_assert_error(error, AXIS_API_TOKENS_ERROR, AXIS_API_TOKENS_ERROR_FULL);
	g_assert_null(token);
	g_clear_error(&error);
	/* A name of the narrow alphabet, unique among the active. */
	g_assert_false(axis_api_tokens_create(fx->tokens, fx->pool, fx->bob, "bob", "Home Agent!", AXIS_API_SCOPE_READ, 90, &token, &id,
		&error));
	g_assert_error(error, AXIS_API_TOKENS_ERROR, AXIS_API_TOKENS_ERROR_NAME);
}

static void
test_name_taken(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gchar *token = NULL;
	gint64 id = 0;

	SKIP_WITHOUT_DB(fx);
	g_assert_false(axis_api_tokens_create(fx->tokens, fx->pool, fx->bob, "bob", "home-agent", AXIS_API_SCOPE_READ, 90, &token, &id,
		&error));
	g_assert_error(error, AXIS_API_TOKENS_ERROR, AXIS_API_TOKENS_ERROR_NAME_TAKEN);
}

/* ── The maker ────────────────────────────────────────────────── */

static void
test_maker_disabled(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *reasons = NULL;
	AxisTestReply reply;
	AxisUser *user;

	SKIP_WITHOUT_DB(fx);
	user = axis_user_store_set_disabled(fx->pool, fx->alice, TRUE, &error);
	g_assert_no_error(error);
	axis_user_free(user);
	reply = call(fx, "GET", "/api/v1/token", fx->token, NULL, NULL);
	assert_error(&reply, 401, "unauthorized");
	axis_test_reply_clear(&reply);
	reasons = query(fx, "SELECT string_agg(revoked_reason, ',' ORDER BY id) FROM api_token WHERE made_by = "
		"(SELECT id FROM app_user WHERE username = 'alice')");
	g_assert_cmpstr(reasons, ==, "maker-disabled,maker-disabled");
	/* Enabled again: the tokens stay revoked. */
	user = axis_user_store_set_disabled(fx->pool, fx->alice, FALSE, &error);
	g_assert_no_error(error);
	axis_user_free(user);
	reply = call(fx, "GET", "/api/v1/token", fx->token, NULL, NULL);
	assert_error(&reply, 401, "unauthorized");
	axis_test_reply_clear(&reply);
}

static void
test_maker_demoted(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *reasons = NULL;
	AxisTestReply reply;
	AxisUser *user;

	SKIP_WITHOUT_DB(fx);
	user = axis_user_store_set_role(fx->pool, fx->alice, AXIS_USER_ROLE_USER, NULL, &error);
	g_assert_no_error(error);
	axis_user_free(user);
	reply = call(fx, "GET", "/api/v1/token", fx->token, NULL, NULL);
	assert_error(&reply, 401, "unauthorized");
	axis_test_reply_clear(&reply);
	reasons = query(fx, "SELECT string_agg(DISTINCT revoked_reason, ',') FROM api_token WHERE made_by = "
		"(SELECT id FROM app_user WHERE username = 'alice')");
	g_assert_cmpstr(reasons, ==, "maker-demoted");
}

/* The second barrier: a maker who is not an administrator any more is
 * refused even while a token of theirs is still in memory. */
static void
test_maker_checked(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	/* Behind the store's back: the account changes, the tokens do not. */
	axis_test_db_exec(fx->db, "UPDATE app_user SET role = 'user' WHERE username = 'alice'");
	reply = call(fx, "GET", "/api/v1/token", fx->token, NULL, NULL);
	assert_error(&reply, 401, "unauthorized");
	axis_test_reply_clear(&reply);
}

static void
test_maker_deleted(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *rows = NULL;

	SKIP_WITHOUT_DB(fx);
	g_assert_true(axis_user_store_delete(fx->pool, fx->alice, &error));
	g_assert_no_error(error);
	rows = query(fx, "SELECT count(*) || ' ' || bool_and(made_by IS NULL) || ' ' || "
		"string_agg(DISTINCT revoked_reason, ',') FROM api_token WHERE made_by_name = 'alice'");
	g_assert_cmpstr(rows, ==, "2 true maker-deleted");
}

/* ── The gate ─────────────────────────────────────────────────── */

static void
test_token_in_query(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;
	g_autofree gchar *why = NULL;
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	path = g_strdup_printf("/api/v1/token?access_token=%s", fx->token);
	reply = call(fx, "GET", path, NULL, NULL, NULL);
	assert_error(&reply, 400, "token-in-address");
	axis_test_reply_clear(&reply);
	/* Revoked at once: the very next request with it in the header. */
	reply = call(fx, "GET", "/api/v1/token", fx->token, NULL, NULL);
	assert_error(&reply, 401, "unauthorized");
	axis_test_reply_clear(&reply);
	why = query(fx, "SELECT coalesce(revoked_reason, 'none') FROM api_token WHERE name = 'home-agent'");
	g_assert_cmpstr(why, ==, "seen-in-address");
	g_assert_cmpuint(logged(fx->token + 8), ==, 0);
	g_assert_cmpuint(logged("access_token"), ==, 0);
}

static void
test_other_classes(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *bare = NULL;
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	bare = g_strdup(fx->token + 8);
	/* A token without the prefix (as a worker's or a portal's looks), and
	 * a scheme other than Bearer. */
	reply = call(fx, "GET", "/api/v1/token", bare, NULL, NULL);
	assert_error(&reply, 401, "unauthorized");
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *basic = g_strconcat("Basic ", fx->token, NULL);
		const gchar *const extra[] = { "Authorization", basic, NULL };

		reply = call(fx, "GET", "/api/v1/token", NULL, NULL, extra);
		assert_error(&reply, 401, "unauthorized");
		axis_test_reply_clear(&reply);
	}
}

static void
test_two_headers(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *value = NULL;
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	value = g_strconcat("Bearer ", fx->token, NULL);
	{
	const gchar *const extra[] = { "Authorization", value, NULL };

	reply = call(fx, "GET", "/api/v1/token", fx->token, NULL, extra);
	assert_error(&reply, 401, "unauthorized");
	axis_test_reply_clear(&reply);
	}
}

static void
test_browser(Fixture *fx, gconstpointer data)
{
	const gchar *const cookie[] = { "Cookie", "axis_session=whatever", NULL };
	const gchar *const cross[] = { "Origin", "https://news.example.com", "Sec-Fetch-Site", "cross-site", NULL };
	const gchar *const fetch[] = { "Sec-Fetch-Mode", "cors", NULL };
	const gchar *const preflight[] = { "Access-Control-Request-Method", "POST", NULL };
	g_autofree gchar *uses = NULL;
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	/* A session cookie grants nothing: the acting call is refused before
	 * anything is recorded. */
	reply = call(fx, "POST", "/api/v1/conversion-work/resume", fx->token, "{}", cookie);
	assert_error(&reply, 403, "browser");
	axis_test_reply_clear(&reply);
	uses = query(fx, "SELECT count(*) FROM api_token_use");
	g_assert_cmpstr(uses, ==, "0");
	reply = call(fx, "GET", "/api/v1/token", fx->token, NULL, cross);
	assert_error(&reply, 403, "browser");
	axis_test_reply_clear(&reply);
	reply = call(fx, "OPTIONS", "/api/v1/token", fx->token, NULL, preflight);
	assert_error(&reply, 405, "method");
	axis_test_reply_clear(&reply);
	/* A script's fetch is answered as any request. */
	reply = call(fx, "GET", "/api/v1/token", fx->token, NULL, fetch);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
}

static void
test_portal_address(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *used = NULL;
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	g_assert_true(axis_web_auth_set_portal_peers(fx->auth, "127.0.0.1", &error));
	g_assert_no_error(error);
	reply = call(fx, "GET", "/api/v1/token", fx->token, NULL, NULL);
	assert_error(&reply, 403, "portal-address");
	axis_test_reply_clear(&reply);
	used = query(fx, "SELECT coalesce(last_used_at::text, 'never') FROM api_token WHERE name = 'home-agent'");
	g_assert_cmpstr(used, ==, "never");
}

static void
test_throttled(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	guint i;

	SKIP_WITHOUT_DB(fx);
	for (i = 0; i <= AXIS_API_TOKEN_FREE_FAILURES; i++) {
		reply = call(fx, "GET", "/api/v1/token", "axisapi_" "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB", NULL, NULL);
		axis_test_reply_clear(&reply);
	}
	reply = call(fx, "GET", "/api/v1/token", NULL, NULL, NULL);
	assert_error(&reply, 429, "throttled");
	g_assert_nonnull(axis_test_reply_header(&reply, "Retry-After"));
	axis_test_reply_clear(&reply);
	/* A valid token from the throttled address is answered. */
	reply = call(fx, "GET", "/api/v1/token", fx->token, NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
}

static void
test_scope(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *uses = NULL;
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	reply = call(fx, "POST", "/api/v1/profiles/1/copy", fx->reader, "{\"name\": \"Copy\"}", NULL);
	assert_error(&reply, 403, "scope");
	axis_test_reply_clear(&reply);
	uses = query(fx, "SELECT count(*) FROM api_token_use");
	g_assert_cmpstr(uses, ==, "0");
	/* It may read. */
	reply = call(fx, "GET", "/api/v1/token", fx->reader, NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
}

static void
test_strict_input(Fixture *fx, gconstpointer data)
{
	const gchar *const form[] = { "Content-Type", "application/x-www-form-urlencoded", NULL };
	AxisTestReply reply;
	JsonNode *node;

	SKIP_WITHOUT_DB(fx);
	reply = call(fx, "POST", "/api/v1/profiles/1/copy", fx->token, "{\"name\": \"Copy\", \"path\": \"/srv\"}", NULL);
	assert_error(&reply, 400, "unknown-member");
	node = json_of(reply.body);
	g_assert_cmpstr(json_object_get_string_member(json_node_get_object(node), "field"), ==, "path");
	json_node_unref(node);
	axis_test_reply_clear(&reply);
	reply = call(fx, "GET", "/api/v1/profiles/abc", fx->token, NULL, NULL);
	assert_error(&reply, 404, "not-found");
	axis_test_reply_clear(&reply);
	reply = call(fx, "GET", "/api/v1/token?x=1", fx->token, NULL, NULL);
	assert_error(&reply, 400, "unknown-member");
	axis_test_reply_clear(&reply);
	/* A POST whose body is not JSON. */
	{
		g_autofree gchar *url = g_strdup_printf("http://127.0.0.1:%u/api/v1/conversion-work/resume", (guint)fx->port);
		g_autofree gchar *auth = g_strconcat("Bearer ", fx->token, NULL);
		g_autoptr(GError) error = NULL;
		g_autoptr(GBytes) form_body = g_bytes_new_static("a=b", 3);
		SoupMessage *message = soup_message_new("POST", url);
		GBytes *bytes;

		soup_message_headers_append(soup_message_get_request_headers(message), "Authorization", auth);
		soup_message_set_request_body_from_bytes(message, form[1], form_body);
		bytes = axis_test_web_send(fx->session, message, &error);
		g_assert_no_error(error);
		g_assert_cmpuint(soup_message_get_status(message), ==, 415);
		g_bytes_unref(bytes);
		g_object_unref(message);
	}
}

/* An acting call is recorded before the engine is called, and finished with
 * its outcome; the audit log says who. */
static void
test_act_recorded(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *row = NULL;
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	/* This test's API has no conversions: the call is busy, and still
	 * recorded. */
	reply = call(fx, "POST", "/api/v1/conversion-work/resume", fx->token, "{}", NULL);
	assert_error(&reply, 503, "busy");
	axis_test_reply_clear(&reply);
	row = query(fx, "SELECT operation || ' ' || outcome || ' ' || (ended_at IS NOT NULL) FROM api_token_use");
	g_assert_cmpstr(row, ==, "resume_conversion_work busy true");
	g_assert_cmpuint(logged("audit: API resume_conversion_work by alice via API (home-agent)"), >=, 1);
}

/* An acting call takes from a budget of its own, 30 a minute, whatever it
 * answers; reading is not held to it.  The token's rows older than 90 days
 * go with a new one. */
static void
test_act_budget(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *old = NULL;
	g_autofree gchar *rows = NULL;
	g_autofree gchar *sql = NULL;
	AxisTestReply reply;
	guint i;

	SKIP_WITHOUT_DB(fx);
	sql = g_strdup_printf("INSERT INTO api_token_use (token_id, operation, started_at, ended_at, outcome) VALUES "
		"(%" G_GINT64_FORMAT ", 'copy_profile', now() - interval '91 days', now() - interval '91 days', 'ok')",
		fx->token_id);
	axis_test_db_exec(fx->db, sql);
	for (i = 0; i < AXIS_API_TOKEN_ACTS_A_MINUTE; i++) {
		reply = call(fx, "POST", "/api/v1/conversion-work/resume", fx->token, "{}", NULL);
		assert_error(&reply, 503, "busy");
		axis_test_reply_clear(&reply);
	}
	reply = call(fx, "POST", "/api/v1/conversion-work/resume", fx->token, "{}", NULL);
	assert_error(&reply, 429, "act-limit");
	axis_test_reply_clear(&reply);
	/* Reading goes on. */
	reply = call(fx, "GET", "/api/v1/token", fx->token, NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	rows = query(fx, "SELECT count(*) FROM api_token_use");
	g_assert_cmpstr(rows, ==, G_STRINGIFY(AXIS_API_TOKEN_ACTS_A_MINUTE));
	old = query(fx, "SELECT count(*) FROM api_token_use WHERE started_at < now() - interval '90 days'");
	g_assert_cmpstr(old, ==, "0");
}

static void
test_served(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *expected = axis_api_openapi();
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	reply = call(fx, "GET", "/api/v1/openapi.json", fx->reader, NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpstr(reply.body, ==, expected);
	axis_test_reply_clear(&reply);
}

/* The conversion settings: listed, changed by their own rules, and no
 * other setting reachable. */
static void
test_conversion_settings(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autoptr(JsonNode) node = NULL;
	g_autofree gchar *problem = NULL;

	SKIP_WITHOUT_DB(fx);
	reply = call(fx, "GET", "/api/v1/conversion-settings", fx->reader, NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	node = json_of(reply.body);
	g_assert_true(axis_api_check_answer(axis_api_operation_by_id("list_conversion_settings")->answer, node, &problem));
	g_assert_nonnull(strstr(reply.body, "\"convert.any_picture\""));
	g_assert_nonnull(strstr(reply.body, "\"settable\""));
	axis_test_reply_clear(&reply);

	/* A tuning setting. */
	reply = call(fx, "POST", "/api/v1/conversion-settings", fx->token,
		"{\"key\": \"convert.software_preset\", \"value\": \"slow\"}", NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *preset = axis_settings_format(fx->settings, "convert.software_preset");

		g_assert_cmpstr(preset, ==, "slow");
	}
	/* Outside its choices: refused by the setting's own rules. */
	reply = call(fx, "POST", "/api/v1/conversion-settings", fx->token,
		"{\"key\": \"convert.software_preset\", \"value\": \"warp\"}", NULL);
	assert_error(&reply, 400, "invalid");
	axis_test_reply_clear(&reply);
	/* The programs' paths and every safeguard: the Settings page only, and
	 * nothing is changed. */
	{
		static const gchar *const refused[][2] = {
			{ "convert.ffmpeg_path", "/bin/true" }, { "convert.ffprobe_path", "/usr/bin/env" },
			{ "convert.quick_checks", "true" }, { "convert.any_picture", "true" },
			{ "convert.min_similarity", "0.5" }, { "convert.allow_network_fs", "true" },
			{ "convert.allow_other_owner", "true" }, { "convert.wait_after_start", "false" },
			{ "convert.prove_trials", "1" }, { "convert.keep_original", "0" },
			{ "convert.run_pickup_limit", "0" }, { "convert.drop_covers", "true" },
		};
		guint i;

		for (i = 0; i < G_N_ELEMENTS(refused); i++) {
			g_autofree gchar *body = g_strdup_printf("{\"key\": \"%s\", \"value\": \"%s\"}", refused[i][0],
				refused[i][1]);

			reply = call(fx, "POST", "/api/v1/conversion-settings", fx->token, body, NULL);
			assert_error(&reply, 403, "page-only");
			axis_test_reply_clear(&reply);
			g_assert_false(axis_settings_is_set(fx->settings, refused[i][0]));
		}
	}
	/* No setting outside the conversions'. */
	reply = call(fx, "POST", "/api/v1/conversion-settings", fx->token,
		"{\"key\": \"server.trusted_proxies\", \"value\": \"0.0.0.0/0\"}", NULL);
	assert_error(&reply, 404, "not-found");
	axis_test_reply_clear(&reply);
	/* A read token may not change one. */
	reply = call(fx, "POST", "/api/v1/conversion-settings", fx->reader,
		"{\"key\": \"convert.prove_trials\", \"value\": \"2\"}", NULL);
	assert_error(&reply, 403, "scope");
	axis_test_reply_clear(&reply);
}

/* Proving, accepting a folder's verdict and replacing need the scope
 * replace, which act never implies; with it, each still needs its person's
 * word, refused when false. */
static void
test_replace_scope(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *replacer = NULL;
	AxisTestReply reply;
	JsonNode *node;

	SKIP_WITHOUT_DB(fx);
	replacer = make_token(fx, fx->alice, "alice", "home-replacer", AXIS_API_SCOPE_REPLACE, NULL);

	/* An act token. */
	reply = call(fx, "POST", "/api/v1/profiles/8/prove", fx->token,
		"{\"version\": 1, \"trial_ids\": [1], \"played_them\": true}", NULL);
	assert_error(&reply, 403, "scope");
	axis_test_reply_clear(&reply);
	reply = call(fx, "POST", "/api/v1/library-folders/1/accept-verdict", fx->token,
		"{\"profile_id\": 8, \"version\": 1, \"accept_unknown\": true}", NULL);
	assert_error(&reply, 403, "scope");
	axis_test_reply_clear(&reply);
	reply = call(fx, "POST", "/api/v1/conversion-runs/5/start", fx->token,
		"{\"outcome\": \"replace\", \"confirm_replace\": true}", NULL);
	assert_error(&reply, 403, "scope");
	axis_test_reply_clear(&reply);

	/* A replace token, with each person's word false. */
	reply = call(fx, "POST", "/api/v1/profiles/8/prove", replacer,
		"{\"version\": 1, \"trial_ids\": [1], \"played_them\": false}", NULL);
	assert_error(&reply, 400, "invalid");
	node = json_of(reply.body);
	g_assert_cmpstr(json_object_get_string_member(json_node_get_object(node), "field"), ==, "played_them");
	json_node_unref(node);
	axis_test_reply_clear(&reply);
	reply = call(fx, "POST", "/api/v1/library-folders/1/accept-verdict", replacer,
		"{\"profile_id\": 8, \"version\": 1, \"accept_unknown\": false}", NULL);
	assert_error(&reply, 400, "invalid");
	node = json_of(reply.body);
	g_assert_cmpstr(json_object_get_string_member(json_node_get_object(node), "field"), ==, "accept_unknown");
	json_node_unref(node);
	axis_test_reply_clear(&reply);
	reply = call(fx, "POST", "/api/v1/conversion-runs/5/start", replacer, "{\"outcome\": \"replace\"}", NULL);
	assert_error(&reply, 400, "invalid");
	node = json_of(reply.body);
	g_assert_cmpstr(json_object_get_string_member(json_node_get_object(node), "field"), ==, "confirm_replace");
	json_node_unref(node);
	axis_test_reply_clear(&reply);

	/* whoami says the scope. */
	reply = call(fx, "GET", "/api/v1/token", replacer, NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_nonnull(strstr(reply.body, "\"replace\""));
	axis_test_reply_clear(&reply);
}

int
main(
	int   argc,
	char *argv[]
){
	g_test_init(&argc, &argv, NULL);

#define ADD(path, fn) g_test_add(path, Fixture, NULL, fixture_setup, fn, fixture_teardown)
	ADD("/api/gate/only-the-api", test_only_the_api);
	ADD("/api/token/get", test_get_token);
	ADD("/api/tokens/hash-only", test_hash_only);
	ADD("/api/tokens/revoked", test_revoked);
	ADD("/api/tokens/expired", test_expired);
	ADD("/api/tokens/sixteen-at-most", test_sixteen);
	ADD("/api/tokens/name-taken", test_name_taken);
	ADD("/api/maker/disabled", test_maker_disabled);
	ADD("/api/maker/demoted", test_maker_demoted);
	ADD("/api/maker/checked", test_maker_checked);
	ADD("/api/maker/deleted", test_maker_deleted);
	ADD("/api/gate/token-in-query", test_token_in_query);
	ADD("/api/gate/other-classes", test_other_classes);
	ADD("/api/gate/two-headers", test_two_headers);
	ADD("/api/gate/browser", test_browser);
	ADD("/api/gate/portal-address", test_portal_address);
	ADD("/api/gate/throttled", test_throttled);
	ADD("/api/gate/scope", test_scope);
	ADD("/api/gate/strict-input", test_strict_input);
	ADD("/api/act/recorded", test_act_recorded);
	ADD("/api/act/budget", test_act_budget);
	ADD("/api/describe/served", test_served);
	ADD("/api/conversions/settings", test_conversion_settings);
	ADD("/api/gate/replace-scope", test_replace_scope);
#undef ADD

	return g_test_run();
}
