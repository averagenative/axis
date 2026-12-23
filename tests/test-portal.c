/*
 * test-portal.c - axis-portal's pages, against a stand-in daemon
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-request-portal, slice P3; the `portal` specification.)  Two servers
 * run on the test's own main loop: the portal's own code (libaxis-portal.a,
 * what the program axis-portal is made of) on a port the system gave, and a
 * stand-in for the daemon's portal listener that writes down every request
 * it is sent, with its headers, and answers what the test told it to.  No
 * database, no daemon: the portal has neither.
 *
 * Every test here is an attack or a failure, and what is asserted is what
 * the stand-in was asked: mostly, that it was asked nothing.
 */

#define _GNU_SOURCE

#include <glib.h>
#include <glib/gstdio.h>
#include <htmx-glib.h>
#include <libsoup/soup.h>
#include <string.h>

#include "../clients/portal/axis-portal-app.h"
#include "../clients/portal/axis-portal-client.h"
#include "../clients/portal/axis-portal-config.h"
#include "../clients/portal/axis-portal-form.h"
#include "../clients/portal/axis-portal-log.h"
#include "../clients/portal/axis-portal-view.h"
#include "../clients/portal/axis-portal-wire.h"
#include "api/axis-portal-proto.h"
#include "axis-test-web.h"
#include "web/axis-web-headers.h"

#define ROBIN_PASSWORD "lantern-orchard-pass"
#define OUTSIDE        "203.0.113.5"

/* The fixture's modes. */
#define MODE_PROXY    0	/* behind a trusted proxy that reports https */
#define MODE_PLAIN    1	/* nobody is trusted, no override: plain http */
#define MODE_INSECURE 2	/* the test-only override: plain http is served */

typedef struct
{
	gchar *op;
	gchar *body;
	gchar *headers;		/* "Name: value\n" for each */
	gboolean valid;		/* the body is one the daemon's own reader takes */
} Call;

typedef struct
{
	guint  status;
	gchar *type;
	gchar *body;
	gsize  length;
} Answer;

typedef struct
{
	SoupServer       *daemon;
	guint16           daemon_port;
	HtmxServer       *server;
	guint16           port;
	AxisPortalApp    *app;
	AxisPortalConfig *config;
	SoupSession      *session;
	GPtrArray        *calls;	/* Call* */
	GHashTable       *script;	/* op -> Answer* */
	gint              mode;
	gchar            *token;
	gchar            *robin;	/* robin's proof */
	gchar            *sam;		/* sam's proof */
	gboolean          robin_ended;	/* the daemon no longer knows robin's proof */
	gboolean          before_books;	/* the daemon is one of before its portal API knew books */
} Fixture;

/* ── The log ────────────────────────────────────────────────────── */

static GString *log_text;

static void
capture(
	const gchar    *domain,
	GLogLevelFlags  level,
	const gchar    *message,
	gpointer        user_data
){
	g_string_append_printf(log_text, "%s\n", message);
}

/* A warning of the portal is part of what is tested (a daemon that is away
 * is one); a critical is a bug. */
static gboolean
fatal(
	const gchar    *domain,
	GLogLevelFlags  level,
	const gchar    *message,
	gpointer        user_data
){
	return !((level & G_LOG_LEVEL_WARNING) != 0 && g_strcmp0(domain, "axis-portal") == 0);
}

/* ── The stand-in daemon ────────────────────────────────────────── */

static void
call_free(gpointer data)
{
	Call *call = data;

	g_free(call->op);
	g_free(call->body);
	g_free(call->headers);
	g_free(call);
}

static void
answer_free(gpointer data)
{
	Answer *answer = data;

	g_free(answer->type);
	g_free(answer->body);
	g_free(answer);
}

/* From now on the stand-in answers @op with this. */
static void
script(
	Fixture     *fx,
	const gchar *op,
	guint        status,
	const gchar *body
){
	Answer *answer = g_new0(Answer, 1);

	answer->status = status;
	answer->type = g_strdup("application/json");
	answer->body = g_strdup(body);
	answer->length = strlen(body);
	g_hash_table_replace(fx->script, g_strdup(op), answer);
}

static gchar *
fill43(const gchar *prefix)
{
	GString *text = g_string_new(prefix);

	while (text->len < 43)
		g_string_append_c(text, 'A');
	return g_string_free(text, FALSE);
}

#define WHO_ROBIN "{\"name\":\"robin\",\"movies\":{\"limit\":5,\"left\":3,\"window_ends\":1900000000}," \
	"\"seasons\":{\"limit\":10,\"left\":7,\"window_ends\":1900000000}}"

#define TITLE_MOVIE "{\"id\":3,\"kind\":\"movie\",\"name\":\"The Lantern Orchard\",\"year\":2019," \
	"\"overview\":\"A made-up film about lanterns.\",\"has_poster\":true,\"state\":\"open\"}"

#define TITLE_SERIES "{\"id\":7,\"kind\":\"series\",\"name\":\"Harbour of Glass\",\"year\":2020," \
	"\"overview\":\"A made-up series.\",\"has_poster\":false,\"state\":\"partly_available\",\"asked_by\":\"sam\"," \
	"\"seasons\":[{\"number\":0,\"episodes\":2,\"aired\":2,\"state\":\"open\"}," \
	"{\"number\":1,\"episodes\":8,\"aired\":8,\"state\":\"available\"}," \
	"{\"number\":2,\"episodes\":8,\"aired\":8,\"state\":\"requested\"}," \
	"{\"number\":3,\"episodes\":8,\"aired\":5,\"state\":\"open\"}," \
	"{\"number\":4,\"episodes\":8,\"aired\":0,\"state\":\"declined\"}]}"

/* What a daemon of before answers to a member it does not know, to the byte. */
#define NOT_DEFINED "{\"error\":\"invalid\",\"message\":\"the body has a member its operation does not define, or one " \
	"twice\"}"

/* What the stand-in answers when the test scripted nothing: a small daemon
 * that knows robin and sam, one movie (3) and one series (7). */
static void
default_answer(
	Fixture      *fx,
	const gchar  *op,
	const gchar  *body,
	guint        *status,
	const gchar **json
){
	static gchar login[512];
	gboolean robin = strstr(body, fx->robin) != NULL && !fx->robin_ended;
	gboolean sam = strstr(body, fx->sam) != NULL;

	*status = 200;
	if (strcmp(op, "hello") == 0) {
		*json = "{\"protocol\":1,\"kinds\":[\"movie\",\"series\"],\"lists\":[\"popular\",\"trending\"],"
			"\"show_names\":true}";
	} else if (strcmp(op, "login") == 0) {
		/* What the daemon answers at once, with no password work: a username
		 * that a stranger has delayed, and every login while eight wait. */
		if (strstr(body, "\"username\":\"zz-delayed\"") != NULL) {
			*status = 429;
			*json = "{\"error\":\"throttled\",\"message\":\"too many failed logins; wait\",\"wait\":60}";
		} else if (strstr(body, "\"username\":\"zz-busy\"") != NULL) {
			*status = 503;
			*json = "{\"error\":\"busy\",\"message\":\"the daemon cannot do this now; try again\",\"wait\":5}";
		} else if (strstr(body, "\"username\":\"robin\"") != NULL && strstr(body, "\"" ROBIN_PASSWORD "\"") != NULL) {
			g_snprintf(login, sizeof(login), "{\"proof\":\"%s\",\"name\":\"robin\",\"expires_in\":2592000,"
				"\"device\":\"zzdev1.robin-device-value\"}", fx->robin);
			*json = login;
		} else {
			*status = 401;
			*json = "{\"error\":\"login\",\"message\":\"the username or password is incorrect\"}";
		}
	} else if (!robin && !sam) {
		*status = 401;
		*json = "{\"error\":\"proof\",\"message\":\"a valid session proof is required\"}";
	} else if (strcmp(op, "whoami") == 0) {
		*json = robin ? WHO_ROBIN : "{\"name\":\"sam\",\"movies\":{\"limit\":0,\"left\":0,\"window_ends\":1900000000},"
			"\"seasons\":{\"limit\":0,\"left\":0,\"window_ends\":1900000000}}";
	} else if (strcmp(op, "logout") == 0 || strcmp(op, "withdraw") == 0) {
		*json = "{}";
	} else if (strcmp(op, "search") == 0) {
		*json = "{\"titles\":[" TITLE_MOVIE "],\"page\":1,\"more\":false,\"stale\":false}";
	} else if (strcmp(op, "browse") == 0) {
		*json = "{\"titles\":[" TITLE_MOVIE "],\"page\":1,\"more\":false}";
	} else if (strcmp(op, "title") == 0) {
		if (strstr(body, "\"id\":7") != NULL) {
			*json = "{\"title\":" TITLE_SERIES "}";
		} else if (strstr(body, "\"id\":3") != NULL) {
			*json = "{\"title\":" TITLE_MOVIE "}";
		} else {
			*status = 404;
			*json = "{\"error\":\"not-found\",\"message\":\"there is no such thing\"}";
		}
	} else if (strcmp(op, "request") == 0) {
		*json = "{\"outcome\":\"made\",\"request\":{\"id\":\"reqAAAAAAAAAAAAAAAAAAA\",\"title\":3,\"kind\":\"movie\","
			"\"name\":\"The Lantern Orchard\",\"year\":2019,\"seasons\":[],\"state\":\"waiting\",\"mine\":\"made\","
			"\"asked_at\":1800000000,\"changed_at\":1800000000},\"left_out\":[],\"followed\":0,"
			"\"movies\":{\"limit\":5,\"left\":2,\"window_ends\":1900000000},"
			"\"seasons\":{\"limit\":10,\"left\":7,\"window_ends\":1900000000}}";
	} else if (strcmp(op, "requests") == 0) {
		*json = "{\"requests\":[{\"id\":\"reqAAAAAAAAAAAAAAAAAAA\",\"title\":3,\"kind\":\"movie\","
			"\"name\":\"The Lantern Orchard\",\"year\":2019,\"seasons\":[],\"state\":\"waiting\",\"mine\":\"made\","
			"\"asked_at\":1800000000,\"changed_at\":1800000000}],\"page\":1,\"more\":false}";
	} else {
		*status = 404;
		*json = "{\"error\":\"not-found\",\"message\":\"there is no such thing\"}";
	}
}

static void
on_daemon_request(
	SoupServer        *server,
	SoupServerMessage *message,
	const char        *path,
	GHashTable        *query,
	gpointer           user_data
){
	Fixture *fx = user_data;
	SoupMessageBody *request_body = soup_server_message_get_request_body(message);
	g_autoptr(GBytes) bytes = soup_message_body_flatten(request_body);
	SoupMessageHeadersIter iter;
	const gchar *name;
	const gchar *value;
	GString *headers = g_string_new(NULL);
	Call *call = g_new0(Call, 1);
	const Answer *answer;
	AxisPortalOp op;
	gsize length = 0;
	const gchar *data = g_bytes_get_data(bytes, &length);

	/* Everything of the request is kept: the method, the whole path with
	 * its query, every header. */
	call->op = g_str_has_prefix(path, AXIS_PORTAL_API_PREFIX) ? g_strdup(path + strlen(AXIS_PORTAL_API_PREFIX)) :
		g_strdup(path);
	call->body = g_strndup(data != NULL ? data : "", length);
	g_string_append_printf(headers, "%s %s%s%s\n", soup_server_message_get_method(message), path,
		g_uri_get_query(soup_server_message_get_uri(message)) != NULL ? "?" : "",
		g_uri_get_query(soup_server_message_get_uri(message)) != NULL ?
		g_uri_get_query(soup_server_message_get_uri(message)) : "");
	soup_message_headers_iter_init(&iter, soup_server_message_get_request_headers(message));
	while (soup_message_headers_iter_next(&iter, &name, &value))
		g_string_append_printf(headers, "%s: %s\n", name, value);
	call->headers = g_string_free(headers, FALSE);
	/* Is the body one the daemon's own reader of bodies takes whole? */
	if (axis_portal_op_from_name(call->op, &op)) {
		g_autoptr(AxisPortalRequest) parsed = axis_portal_request_parse(op, call->body, strlen(call->body), NULL);

		call->valid = parsed != NULL && parsed->valid;
	}
	g_ptr_array_add(fx->calls, call);

	/* No connection is kept: a stand-in that goes away is gone at once. */
	soup_message_headers_replace(soup_server_message_get_response_headers(message), "Connection", "close");
	answer = g_hash_table_lookup(fx->script, call->op);
	if (fx->before_books && strstr(call->body, "\"books\"") != NULL) {
		soup_server_message_set_status(message, 422, NULL);
		soup_server_message_set_response(message, "application/json", SOUP_MEMORY_COPY, NOT_DEFINED, strlen(NOT_DEFINED));
	} else if (answer != NULL) {
		soup_server_message_set_status(message, answer->status, NULL);
		soup_server_message_set_response(message, answer->type, SOUP_MEMORY_COPY, answer->body, answer->length);
	} else {
		const gchar *json = "{}";
		guint status = 200;

		default_answer(fx, call->op, call->body, &status, &json);
		soup_server_message_set_status(message, status, NULL);
		soup_server_message_set_response(message, "application/json", SOUP_MEMORY_COPY, json, strlen(json));
	}
}

static guint16
soup_port(SoupServer *server)
{
	GSList *uris = soup_server_get_uris(server);
	guint16 port = (guint16)g_uri_get_port(uris->data);

	g_slist_free_full(uris, (GDestroyNotify)g_uri_unref);
	return port;
}

/* How many times the stand-in was asked for @op (%NULL: for anything). */
static guint
asked(
	Fixture     *fx,
	const gchar *op
){
	guint n = 0;
	guint i;

	for (i = 0; i < fx->calls->len; i++) {
		const Call *call = g_ptr_array_index(fx->calls, i);

		if (op == NULL || strcmp(call->op, op) == 0)
			n++;
	}
	return n;
}

static const Call *
last_call(
	Fixture     *fx,
	const gchar *op
){
	guint i;

	for (i = fx->calls->len; i > 0; i--) {
		const Call *call = g_ptr_array_index(fx->calls, i - 1);

		if (strcmp(call->op, op) == 0)
			return call;
	}
	return NULL;
}

/* ── The fixture ────────────────────────────────────────────────── */

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	memset(fx, 0, sizeof(*fx));
	fx->mode = GPOINTER_TO_INT(data);
	if (log_text == NULL) {
		log_text = g_string_new(NULL);
		g_log_set_handler("axis-portal", G_LOG_LEVEL_MASK | G_LOG_FLAG_FATAL | G_LOG_FLAG_RECURSION, capture, NULL);
	}
	g_string_truncate(log_text, 0);
	g_test_log_set_fatal_handler(fatal, NULL);

	fx->token = fill43("zzPortalToken");
	fx->robin = fill43("zzProofRobin");
	fx->sam = fill43("zzProofSam");
	fx->calls = g_ptr_array_new_with_free_func(call_free);
	fx->script = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, answer_free);

	fx->daemon = soup_server_new(NULL, NULL);
	soup_server_add_handler(fx->daemon, NULL, on_daemon_request, fx, NULL);
	g_assert_true(soup_server_listen_local(fx->daemon, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, &error));
	g_assert_no_error(error);
	fx->daemon_port = soup_port(fx->daemon);

	fx->config = g_new0(AxisPortalConfig, 1);
	fx->config->url = g_strdup_printf("http://127.0.0.1:%u", (guint)fx->daemon_port);
	fx->config->host = g_strdup("127.0.0.1");
	fx->config->loopback = TRUE;
	fx->config->token = g_strdup(fx->token);
	fx->config->request_timeout_ms = 5000;
	fx->config->listen_host = g_strdup("127.0.0.1");
	fx->config->trusted_proxies = g_strdup(fx->mode == MODE_PROXY ? "127.0.0.1" : "");
	fx->config->insecure_browser_http = fx->mode == MODE_INSECURE;
	fx->config->max_connections = 256;
	fx->config->max_per_address = 64;

	fx->app = axis_portal_app_new(fx->config, &error);
	g_assert_no_error(error);
	g_assert_nonnull(fx->app);
	fx->server = htmx_server_new();
	axis_portal_app_install(fx->app, fx->server);
	g_assert_true(htmx_server_listen_on(fx->server, "127.0.0.1", 0, &error));
	g_assert_true(htmx_server_start(fx->server, &error));
	g_assert_no_error(error);
	fx->port = axis_test_web_port(fx->server);
	fx->session = soup_session_new_with_options("timeout", 30, "idle-timeout", 30, NULL);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	g_object_unref(fx->session);
	axis_portal_app_stop(fx->app);
	htmx_server_stop(fx->server);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_portal_app_free(fx->app);
	g_object_unref(fx->server);
	soup_server_disconnect(fx->daemon);
	g_object_unref(fx->daemon);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_portal_config_free(fx->config);
	g_ptr_array_unref(fx->calls);
	g_hash_table_unref(fx->script);
	g_free(fx->token);
	g_free(fx->robin);
	g_free(fx->sam);
}

/* ── Requests of the portal ─────────────────────────────────────── */

#define assert_status(reply, expected) G_STMT_START { \
	if ((reply)->status != (expected)) \
		g_error("%s:%d: expected %u, got %u:\n%s", __FILE__, __LINE__, (guint)(expected), (reply)->status, \
			(reply)->body); \
} G_STMT_END

#define assert_has(text, needle) G_STMT_START { \
	if (strstr((text), (needle)) == NULL) \
		g_error("%s:%d: \"%s\" is not in:\n%s", __FILE__, __LINE__, (needle), (text)); \
} G_STMT_END

#define assert_lacks(text, needle) G_STMT_START { \
	if (strstr((text), (needle)) != NULL) \
		g_error("%s:%d: \"%s\" is in:\n%s", __FILE__, __LINE__, (needle), (text)); \
} G_STMT_END

/* How many times @needle is in @text. */
static guint
count_of(
	const gchar *text,
	const gchar *needle
){
	guint n = 0;

	while ((text = strstr(text, needle)) != NULL) {
		n++;
		text += strlen(needle);
	}
	return n;
}

/* A request as a browser behind the fixture's proxy sends it (in the other
 * modes: as it is), from @from (%NULL: OUTSIDE), with @more headers. */
static AxisTestReply
send_from(
	Fixture            *fx,
	const gchar        *method,
	const gchar        *path,
	const gchar        *cookie,
	const gchar        *form,
	const gchar        *from,
	const gchar *const *more
){
	const gchar *extra[32];
	guint n = 0;
	guint i;

	if (fx->mode == MODE_PROXY) {
		extra[n++] = "X-Forwarded-Proto";
		extra[n++] = "https";
		extra[n++] = "X-Forwarded-For";
		extra[n++] = from != NULL ? from : OUTSIDE;
	}
	for (i = 0; more != NULL && more[i] != NULL && n + 2 < G_N_ELEMENTS(extra); i++)
		extra[n++] = more[i];
	extra[n] = NULL;
	return axis_test_web_request(fx->session, fx->port, method, path, cookie, extra, form);
}

static AxisTestReply
get(
	Fixture     *fx,
	const gchar *path,
	const gchar *cookie
){
	return send_from(fx, "GET", path, cookie, NULL, NULL, NULL);
}

static AxisTestReply
post(
	Fixture     *fx,
	const gchar *path,
	const gchar *cookie,
	const gchar *form
){
	return send_from(fx, "POST", path, cookie, form, NULL, NULL);
}

typedef struct
{
	GMainLoop *loop;
	GBytes    *bytes;
} Typed;

static void
on_typed(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	Typed *typed = user_data;

	typed->bytes = soup_session_send_and_read_finish(SOUP_SESSION(source), result, NULL);
	g_main_loop_quit(typed->loop);
}

static void assert_headers(AxisTestReply *reply);

/* A post whose body is declared @type; the status.  Whatever it is answered
 * with carries the security headers. */
static guint
post_typed(
	Fixture     *fx,
	const gchar *path,
	const gchar *cookie,
	const gchar *type,
	const gchar *body
){
	g_autofree gchar *url = g_strdup_printf("http://127.0.0.1:%u%s", (guint)fx->port, path);
	g_autoptr(SoupMessage) message = soup_message_new("POST", url);
	g_autoptr(GBytes) payload = g_bytes_new(body, strlen(body));
	SoupMessageHeaders *headers = soup_message_get_request_headers(message);
	Typed typed;

	soup_message_add_flags(message, SOUP_MESSAGE_NO_REDIRECT);
	soup_message_headers_append(headers, "Cookie", cookie);
	soup_message_headers_append(headers, "X-Forwarded-Proto", "https");
	soup_message_headers_append(headers, "X-Forwarded-For", OUTSIDE);
	soup_message_set_request_body_from_bytes(message, type, payload);
	typed.loop = g_main_loop_new(NULL, FALSE);
	typed.bytes = NULL;
	soup_session_send_and_read_async(fx->session, message, G_PRIORITY_DEFAULT, NULL, on_typed, &typed);
	g_main_loop_run(typed.loop);
	g_main_loop_unref(typed.loop);
	g_assert_nonnull(typed.bytes);
	g_bytes_unref(typed.bytes);
	{
		AxisTestReply view;

		memset(&view, 0, sizeof(view));
		view.message = message;
		assert_headers(&view);
	}
	return soup_message_get_status(message);
}

static const gchar *
session_name(Fixture *fx)
{
	return fx->mode == MODE_INSECURE ? AXIS_PORTAL_SESSION_COOKIE_PLAIN : AXIS_PORTAL_SESSION_COOKIE;
}

static const gchar *
form_name(Fixture *fx)
{
	return fx->mode == MODE_INSECURE ? AXIS_PORTAL_FORM_COOKIE_PLAIN : AXIS_PORTAL_FORM_COOKIE;
}

/* "name=value" of the session cookie that the portal sets for @proof: the
 * proof, sealed with the fixture's token. */
static gchar *
sealed(
	Fixture     *fx,
	const gchar *proof
){
	g_autofree gchar *value = axis_portal_session_cookie(fx->token, proof);

	return g_strdup_printf("%s=%s", session_name(fx), value);
}

/* The whole Set-Cookie header that sets @name, or %NULL. */
static gchar *
set_cookie_line(
	AxisTestReply *reply,
	const gchar   *name
){
	g_autofree gchar *prefix = g_strconcat(name, "=", NULL);
	SoupMessageHeadersIter iter;
	const gchar *header;
	const gchar *value;

	soup_message_headers_iter_init(&iter, soup_message_get_response_headers(reply->message));
	while (soup_message_headers_iter_next(&iter, &header, &value)) {
		if (g_ascii_strcasecmp(header, "Set-Cookie") == 0 && g_str_has_prefix(value, prefix))
			return g_strdup(value);
	}
	return NULL;
}

/* "name=value" of the cookie the reply sets, as a browser sends it back. */
static gchar *
set_cookie(
	AxisTestReply *reply,
	const gchar   *name
){
	g_autofree gchar *line = set_cookie_line(reply, name);

	return line != NULL ? g_strndup(line, strcspn(line, ";")) : NULL;
}

/* The value of the first hidden field called @name in @html. */
static gchar *
hidden_value(
	const gchar *html,
	const gchar *name
){
	g_autofree gchar *needle = g_strdup_printf("name=\"%s\" value=\"", name);
	const gchar *start = strstr(html, needle);

	if (start == NULL)
		return NULL;
	start += strlen(needle);
	return g_strndup(start, strcspn(start, "\""));
}

/* Posts a login as a browser does: the form first, then its fields.  The
 * reply (the caller clears it); @cookie_out: the session cookie, or %NULL. */
static AxisTestReply
login_from(
	Fixture      *fx,
	const gchar  *username,
	const gchar  *password,
	const gchar  *from,
	const gchar  *next,
	gchar       **cookie_out
){
	AxisTestReply page = send_from(fx, "GET", "/login", NULL, NULL, from, NULL);
	g_autofree gchar *form_cookie = NULL;
	g_autofree gchar *token = NULL;
	g_autofree gchar *user = g_uri_escape_string(username, NULL, FALSE);
	g_autofree gchar *pass = g_uri_escape_string(password, NULL, FALSE);
	g_autofree gchar *where = next != NULL ? g_uri_escape_string(next, NULL, FALSE) : NULL;
	g_autofree gchar *form = NULL;
	AxisTestReply reply;

	assert_status(&page, 200);
	form_cookie = set_cookie(&page, form_name(fx));
	token = hidden_value(page.body, "_csrf");
	g_assert_nonnull(form_cookie);
	g_assert_nonnull(token);
	axis_test_reply_clear(&page);
	form = g_strdup_printf("_csrf=%s&username=%s&password=%s%s%s", token, user, pass, where != NULL ? "&next=" : "",
		where != NULL ? where : "");
	reply = send_from(fx, "POST", "/login", form_cookie, form, from, NULL);
	if (cookie_out != NULL)
		*cookie_out = reply.status == 303 ? set_cookie(&reply, session_name(fx)) : NULL;
	return reply;
}

/* As login_from(), from a browser that sends @device ("name=value",
 * nullable) beside the form's cookie: a remembered one. */
static AxisTestReply
login_with_device(
	Fixture      *fx,
	const gchar  *username,
	const gchar  *password,
	const gchar  *from,
	const gchar  *device,
	gchar       **cookie_out
){
	AxisTestReply page = send_from(fx, "GET", "/login", NULL, NULL, from, NULL);
	g_autofree gchar *form_cookie = NULL;
	g_autofree gchar *cookies = NULL;
	g_autofree gchar *token = NULL;
	g_autofree gchar *user = g_uri_escape_string(username, NULL, FALSE);
	g_autofree gchar *pass = g_uri_escape_string(password, NULL, FALSE);
	g_autofree gchar *form = NULL;
	AxisTestReply reply;

	assert_status(&page, 200);
	form_cookie = set_cookie(&page, form_name(fx));
	token = hidden_value(page.body, "_csrf");
	g_assert_nonnull(form_cookie);
	g_assert_nonnull(token);
	axis_test_reply_clear(&page);
	cookies = device != NULL ? g_strdup_printf("%s; %s", form_cookie, device) : g_strdup(form_cookie);
	form = g_strdup_printf("_csrf=%s&username=%s&password=%s", token, user, pass);
	reply = send_from(fx, "POST", "/login", cookies, form, from, NULL);
	if (cookie_out != NULL)
		*cookie_out = reply.status == 303 ? set_cookie(&reply, session_name(fx)) : NULL;
	return reply;
}

/* The device cookie ("name=value") the portal sets for robin's device
 * value, which the stand-in gives with every login of robin. */
static gchar *
robin_device(Fixture *fx)
{
	g_autofree gchar *value = axis_portal_device_cookie(fx->token, "robin", "zzdev1.robin-device-value");

	return g_strdup_printf("%s=%s", AXIS_PORTAL_DEVICE_COOKIE, value);
}

/* Logs robin in; the session cookie. */
static gchar *
login_robin(Fixture *fx)
{
	gchar *cookie = NULL;
	AxisTestReply reply = login_from(fx, "robin", ROBIN_PASSWORD, NULL, NULL, &cookie);

	assert_status(&reply, 303);
	g_assert_nonnull(cookie);
	axis_test_reply_clear(&reply);
	return cookie;
}

/* The CSRF token of the session @cookie, from a page's form. */
static gchar *
csrf_of(
	Fixture     *fx,
	const gchar *cookie
){
	AxisTestReply reply = get(fx, "/requests", cookie);
	gchar *token;

	assert_status(&reply, 200);
	token = hidden_value(reply.body, "_csrf");
	g_assert_nonnull(token);
	axis_test_reply_clear(&reply);
	return token;
}

/* ── Configuration ──────────────────────────────────────────────── */

static AxisPortalConfig *
load(
	const gchar  *file_text,
	const gchar  *env_name,
	const gchar  *env_value,
	GError      **error
){
	g_autofree gchar *path = NULL;
	g_auto(GStrv) envp = g_new0(gchar *, 1);
	AxisPortalConfig *config;
	gint fd;

	if (env_name != NULL)
		envp = g_environ_setenv(envp, env_name, env_value, TRUE);
	if (file_text == NULL)
		return axis_portal_config_load(NULL, envp, TRUE, error);
	fd = g_file_open_tmp("axis-portal-test-XXXXXX.conf", &path, NULL);
	g_assert_cmpint(fd, >=, 0);
	g_close(fd, NULL);
	g_assert_true(g_file_set_contents(path, file_text, -1, NULL));
	config = axis_portal_config_load(path, envp, TRUE, error);
	g_unlink(path);
	return config;
}

/* 43 characters, as the daemon's tokens have. */
#define TOKEN_LINE "token = zzPortalToken" "AAAAAAAAAA" "AAAAAAAAAA" "AAAAAAAAAA" "\n"

/* A text and its length, for the readers. */
#define LIT(text) (text), strlen(text)

/* Spec (portal): An unknown key -- a configuration with database_url is
 * refused, and the key is named; so is every other key of the daemon's. */
static void
test_config_unknown_key(void)
{
	static const gchar *const keys[] = {
		"database_url", "data_dir", "media_path", "tmdb_api_key", "indexer", "download_client", "listen_port", NULL
	};
	g_autoptr(AxisPortalConfig) config = NULL;
	g_autoptr(GError) error = NULL;
	guint i;

	for (i = 0; keys[i] != NULL; i++) {
		g_autofree gchar *text = g_strdup_printf("[portal]\nurl = http://127.0.0.1:7801\n" TOKEN_LINE
			"%s = postgresql://axis@db/axis\n", keys[i]);

		g_clear_error(&error);
		g_assert_null(load(text, NULL, NULL, &error));
		g_assert_nonnull(error);
		assert_has(error->message, keys[i]);
		assert_has(error->message, "does not know");
		assert_lacks(error->message, "zzPortalToken");
	}
	/* A group that is not the portal's, and a variable that is not a key. */
	g_clear_error(&error);
	g_assert_null(load("[portal]\nurl = http://127.0.0.1:7801\n" TOKEN_LINE "[database]\nurl = x\n", NULL, NULL, &error));
	assert_has(error->message, "group other than [portal]");
	g_clear_error(&error);
	g_assert_null(load("[portal]\nurl = http://127.0.0.1:7801\n" TOKEN_LINE, "AXIS_PORTAL_DATABASE_URL", "x", &error));
	assert_has(error->message, "AXIS_PORTAL_DATABASE_URL");
	/* The daemon's own setting for its portal listener is not the portal's. */
	g_clear_error(&error);
	g_assert_null(load("[portal]\nurl = http://127.0.0.1:7801\n" TOKEN_LINE, "AXIS_PORTAL_LISTEN_PORT", "7801", &error));
	assert_has(error->message, "setting of the daemon");

	/* What it does know. */
	g_clear_error(&error);
	config = load("[portal]\nurl = http://127.0.0.1:7801/\n" TOKEN_LINE "web_listen_port = 7999\n"
		"trusted_proxies = traefik, 10.0.0.0/8\nlog_format = json\n", NULL, NULL, &error);
	g_assert_no_error(error);
	g_assert_cmpstr(config->url, ==, "http://127.0.0.1:7801");
	g_assert_cmpuint(config->listen_port, ==, 7999);
	g_assert_cmpstr(config->listen_host, ==, "127.0.0.1");
	g_assert_false(config->insecure_browser_http);
	{
		g_autofree gchar *described = axis_portal_config_describe(config);

		/* The settings are logged at start, without the token. */
		assert_has(described, "url=http://127.0.0.1:7801");
		assert_lacks(described, "zzPortalToken");
	}
}

/* An environment with the portal's own settings and @pairs (name, value,
 * %NULL-ended). */
static AxisPortalConfig *
load_env(
	const gchar *const  *pairs,
	GError             **error
){
	g_auto(GStrv) envp = g_new0(gchar *, 1);
	guint i;

	envp = g_environ_setenv(envp, "AXIS_PORTAL_URL", "http://127.0.0.1:7801", TRUE);
	envp = g_environ_setenv(envp, "AXIS_PORTAL_TOKEN", "zzPortalToken" "AAAAAAAAAA" "AAAAAAAAAA" "AAAAAAAAAA", TRUE);
	for (i = 0; pairs[i] != NULL; i += 2)
		envp = g_environ_setenv(envp, pairs[i], pairs[i + 1], TRUE);
	return axis_portal_config_load(NULL, envp, TRUE, error);
}

/* Spec (portal): The portal's log files -- no folder, no file (the default);
 * log_dir and the rotation keys as the daemon's log.* read them; a folder
 * that is not an absolute plain path, or a size or count out of range, is
 * refused by its key. */
static void
test_config_log_files(void)
{
	static const gchar *const bad[] = {
		"AXIS_PORTAL_LOG_DIR", "logs", "absolute path",
		"AXIS_PORTAL_LOG_DIR", "/var/log/../etc", "\"..\" part",
		"AXIS_PORTAL_LOG_DIR", "/var//log", "empty",
		"AXIS_PORTAL_LOG_DIR", "/", "absolute path",
		"AXIS_PORTAL_LOG_MAX_SIZE", "1KiB", "AXIS_PORTAL_LOG_MAX_SIZE is not a size",
		"AXIS_PORTAL_LOG_MAX_SIZE", "ten", "AXIS_PORTAL_LOG_MAX_SIZE is not a size",
		"AXIS_PORTAL_LOG_MAX_TOTAL", "2TiB", "AXIS_PORTAL_LOG_MAX_TOTAL is not a size",
		"AXIS_PORTAL_LOG_KEEP", "1001", "AXIS_PORTAL_LOG_KEEP is not a number of rotated files",
		"AXIS_PORTAL_LOG_ACCESS_ROUTINE", "sometimes", "AXIS_PORTAL_LOG_ACCESS_ROUTINE is not true or false",
		NULL
	};
	g_autoptr(AxisPortalConfig) config = NULL;
	g_autoptr(GError) error = NULL;
	guint i;

	/* The default: no folder, nothing written; the daemon's sizes. */
	config = load_env((const gchar *const[]){ NULL }, &error);
	g_assert_no_error(error);
	g_assert_null(config->log_dir);
	g_assert_cmpuint(config->log_max_size, ==, 10 * 1024 * 1024);
	g_assert_cmpuint(config->log_keep, ==, 10);
	g_assert_cmpuint(config->log_max_total, ==, G_GUINT64_CONSTANT(500) * 1024 * 1024);
	g_assert_false(config->log_access_routine);
	g_clear_pointer(&config, axis_portal_config_free);

	/* Every key, from the environment. */
	config = load_env((const gchar *const[]){ "AXIS_PORTAL_LOG_DIR", "/var/log/axis-portal/",
		"AXIS_PORTAL_LOG_MAX_SIZE", "5MiB", "AXIS_PORTAL_LOG_KEEP", "3", "AXIS_PORTAL_LOG_MAX_TOTAL", "64MiB",
		"AXIS_PORTAL_LOG_ACCESS_ROUTINE", "true", NULL }, &error);
	g_assert_no_error(error);
	g_assert_cmpstr(config->log_dir, ==, "/var/log/axis-portal");
	g_assert_cmpuint(config->log_max_size, ==, 5 * 1024 * 1024);
	g_assert_cmpuint(config->log_keep, ==, 3);
	g_assert_cmpuint(config->log_max_total, ==, 64 * 1024 * 1024);
	g_assert_true(config->log_access_routine);
	{
		g_autofree gchar *described = axis_portal_config_describe(config);

		assert_has(described, "log_dir=/var/log/axis-portal");
		assert_has(described, "log_access_routine=true");
	}
	g_clear_pointer(&config, axis_portal_config_free);

	/* And from the file. */
	config = load("[portal]\nurl = http://127.0.0.1:7801\n" TOKEN_LINE "log_dir = /srv/portal-logs\nlog_keep = 0\n",
		NULL, NULL, &error);
	g_assert_no_error(error);
	g_assert_cmpstr(config->log_dir, ==, "/srv/portal-logs");
	g_assert_cmpuint(config->log_keep, ==, 0);
	g_clear_pointer(&config, axis_portal_config_free);

	for (i = 0; bad[i] != NULL; i += 3) {
		g_clear_error(&error);
		config = load_env((const gchar *const[]){ bad[i], bad[i + 1], NULL }, &error);
		g_assert_null(config);
		g_assert_nonnull(error);
		assert_has(error->message, bad[i + 2]);
	}
}

/* Found by the review of P3 (S4): Kubernetes puts variables into every pod
 * of a namespace for each Service there, so a Service called axis-portal
 * stopped the portal from starting, and for most of them the message did not
 * name the variable.  They are left aside, and named in one line; any other
 * unknown variable still stops it, by its name. */
static void
test_config_service_links(void)
{
	static const gchar *const links[] = {
		"AXIS_PORTAL_SERVICE_HOST", "10.0.0.7",
		"AXIS_PORTAL_SERVICE_PORT", "7802",
		"AXIS_PORTAL_SERVICE_PORT_HTTP", "7802",
		"AXIS_PORTAL_PORT", "tcp://10.0.0.7:7802",
		"AXIS_PORTAL_PORT_7802_TCP", "tcp://10.0.0.7:7802",
		"AXIS_PORTAL_PORT_7802_TCP_PROTO", "tcp",
		"AXIS_PORTAL_PORT_7802_TCP_PORT", "7802",
		"AXIS_PORTAL_PORT_7802_TCP_ADDR", "10.0.0.7",
		"AXIS_PORTAL_PORT_53_UDP", "udp://[fd00::7]:53",
		NULL
	};
	static const struct
	{
		const gchar *name;
		const gchar *value;
		const gchar *said;
	} refused[] = {
		/* A name of a link, with a value that is not one. */
		{ "AXIS_PORTAL_PORT", "7802", "AXIS_PORTAL_PORT, which axis-portal does not know" },
		{ "AXIS_PORTAL_PORT_7802_TCP", "8125", "AXIS_PORTAL_PORT_7802_TCP, which axis-portal does not know" },
		{ "AXIS_PORTAL_SERVICE_HOST", "portal.example.net", "AXIS_PORTAL_SERVICE_HOST, which" },
		{ "AXIS_PORTAL_PORT_7802_TCP_PROTO", "http", "AXIS_PORTAL_PORT_7802_TCP_PROTO, which" },
		{ "AXIS_PORTAL_PORT_99999_TCP_PORT", "7802", "AXIS_PORTAL_PORT_99999_TCP_PORT, which" },
		/* Another Service's links, and a setting that is not one. */
		{ "AXIS_PORTAL_API_SERVICE_HOST", "10.0.0.9", "enableServiceLinks: false" },
		{ "AXIS_PORTAL_DATABASE_URL", "postgresql://axis@db/axis", "the environment has AXIS_PORTAL_DATABASE_URL" },
		{ "AXIS_PORTAL_TIMEOUT_2", "zz-five", "the environment has AXIS_PORTAL_TIMEOUT_2" },
		/* A name that might be a token pasted by mistake is not printed. */
		{ "AXIS_PORTAL_zzSecretLooking-Value", "zz-its-value", "not printed in case it holds a secret" }
	};
	g_autoptr(AxisPortalConfig) config = NULL;
	guint i;

	{
		g_autoptr(GError) error = NULL;

		config = load_env(links, &error);
		g_assert_no_error(error);
		g_assert_nonnull(config);
		for (i = 0; links[i] != NULL; i += 2)
			assert_has(config->service_links, links[i]);
		/* None of them is taken for a setting. */
		g_assert_cmpuint(config->listen_port, ==, AXIS_PORTAL_DEFAULT_PORT);
	}
	for (i = 0; i < G_N_ELEMENTS(refused); i++) {
		g_autoptr(GError) error = NULL;
		const gchar *pairs[3];

		pairs[0] = refused[i].name;
		pairs[1] = refused[i].value;
		pairs[2] = NULL;
		g_assert_null(load_env(pairs, &error));
		g_assert_nonnull(error);
		assert_has(error->message, refused[i].said);
		assert_lacks(error->message, "zzSecretLooking");
		assert_lacks(error->message, refused[i].value);
	}
}

/* Spec (portal): Plain HTTP refused -- an unencrypted address that is not
 * loopback, without the override, stops the portal with the reason. */
static void
test_config_plain_http(void)
{
	g_autoptr(AxisPortalConfig) config = NULL;
	g_autoptr(GError) error = NULL;

	g_assert_null(load("[portal]\nurl = http://192.0.2.10:7801\n" TOKEN_LINE, NULL, NULL, &error));
	assert_has(error->message, "refusing to send the portal's token over plain http to 192.0.2.10");
	assert_has(error->message, "allow_insecure_http");
	g_clear_error(&error);
	g_assert_null(load("[portal]\nurl = http://axis:7801\n" TOKEN_LINE, NULL, NULL, &error));
	assert_has(error->message, "plain http");

	/* With the override; to this machine; over https. */
	g_clear_error(&error);
	config = load("[portal]\nurl = http://axis:7801\nallow_insecure_http = true\n" TOKEN_LINE, NULL, NULL, &error);
	g_assert_no_error(error);
	g_assert_nonnull(config);
	g_clear_pointer(&config, axis_portal_config_free);
	config = load("[portal]\nurl = http://localhost:7801\n" TOKEN_LINE, NULL, NULL, &error);
	g_assert_no_error(error);
	g_assert_nonnull(config);
	g_clear_pointer(&config, axis_portal_config_free);
	config = load("[portal]\nurl = https://axis.example.net\n" TOKEN_LINE, NULL, NULL, &error);
	g_assert_no_error(error);
	g_assert_nonnull(config);
	g_clear_pointer(&config, axis_portal_config_free);

	/* No token, a token that is not one, a token twice, an address with a
	 * password in it. */
	g_assert_null(load("[portal]\nurl = http://127.0.0.1:7801\n", NULL, NULL, &error));
	assert_has(error->message, "token is required");
	g_clear_error(&error);
	g_assert_null(load("[portal]\nurl = http://127.0.0.1:7801\ntoken = zz-short-secret\n", NULL, NULL, &error));
	assert_has(error->message, "not in the form");
	assert_lacks(error->message, "zz-short-secret");
	g_clear_error(&error);
	g_assert_null(load("[portal]\nurl = http://127.0.0.1:7801\n" TOKEN_LINE "token_file = /nonexistent\n", NULL, NULL,
		&error));
	assert_has(error->message, "given twice");
	g_clear_error(&error);
	g_assert_null(load("[portal]\nurl = http://zzuser:zzpass@127.0.0.1:7801\n" TOKEN_LINE, NULL, NULL, &error));
	assert_has(error->message, "no user name, password");

	/* Found by the review of P3 (M10): the test-only override, which turns
	 * the cookies' Secure off, is refused on a listener that anything but
	 * this machine can reach. */
	{
		static const gchar *const open[] = {
			"AXIS_PORTAL_INSECURE_BROWSER_HTTP", "true", "AXIS_PORTAL_WEB_LISTEN_HOST", "0.0.0.0", NULL
		};
		static const gchar *const here[] = {
			"AXIS_PORTAL_INSECURE_BROWSER_HTTP", "true", "AXIS_PORTAL_WEB_LISTEN_HOST", "::1", NULL
		};

		g_clear_error(&error);
		g_assert_null(load_env(open, &error));
		assert_has(error->message, "AXIS_PORTAL_INSECURE_BROWSER_HTTP is for tests only");
		assert_has(error->message, "0.0.0.0");
		g_clear_error(&error);
		config = load_env(here, &error);
		g_assert_no_error(error);
		g_assert_true(config->insecure_browser_http);
		g_clear_pointer(&config, axis_portal_config_free);
	}
	/* (M9) A token file that every user may read is said at start. */
	{
		g_autofree gchar *path = NULL;
		g_autofree gchar *text = NULL;
		gint fd = g_file_open_tmp("axis-portal-test-XXXXXX.token", &path, NULL);

		g_assert_cmpint(fd, >=, 0);
		g_close(fd, NULL);
		g_assert_true(g_file_set_contents(path, "zzPortalToken" "AAAAAAAAAA" "AAAAAAAAAA" "AAAAAAAAAA\n", -1, NULL));
		text = g_strdup_printf("[portal]\nurl = http://127.0.0.1:7801\ntoken_file = %s\n", path);
		g_assert_cmpint(g_chmod(path, 0644), ==, 0);
		config = load(text, NULL, NULL, &error);
		g_assert_no_error(error);
		g_assert_true(config->token_file_readable_by_all);
		g_clear_pointer(&config, axis_portal_config_free);
		g_assert_cmpint(g_chmod(path, 0600), ==, 0);
		config = load(text, NULL, NULL, &error);
		g_assert_no_error(error);
		g_assert_false(config->token_file_readable_by_all);
		g_clear_pointer(&config, axis_portal_config_free);
		g_unlink(path);
	}
}

/* ── The messages ───────────────────────────────────────────────── */

/* The operations' names are the daemon's own list, and every body the
 * portal's writer makes is one the daemon's reader takes whole. */
static void
test_wire_bodies(void)
{
	g_autofree gchar *proof = fill43("zzProofRobin");
	gint picked[3] = { 0, 2, 5 };
	gint twice[2] = { 1, 1 };
	struct
	{
		AxisPortalOp  op;
		gchar        *body;
	} bodies[12];
	guint n = 0;
	guint i;

	for (i = 0; i < AXIS_PORTAL_N_OPS; i++)
		g_assert_cmpstr(axis_portal_client_op_name((AxisPortalOp)i), ==, axis_portal_op_name((AxisPortalOp)i));
	g_assert_cmpstr(axis_portal_client_op_name((AxisPortalOp)AXIS_PORTAL_N_OPS), ==, "?");

	bodies[n].op = AXIS_PORTAL_LOGIN;
	bodies[n++].body = axis_portal_wire_login("robin", "a \"quoted\" pass\\word", "203.0.113.5", "a browser", NULL);
	bodies[n].op = AXIS_PORTAL_LOGIN;
	bodies[n++].body = axis_portal_wire_login("robin", "pass", "2001:db8::7", "a browser", "zzdev1.value");
	bodies[n].op = AXIS_PORTAL_WHOAMI;
	bodies[n++].body = axis_portal_wire_proof(proof);
	bodies[n].op = AXIS_PORTAL_LOGOUT;
	bodies[n++].body = axis_portal_wire_proof(proof);
	bodies[n].op = AXIS_PORTAL_SEARCH;
	bodies[n++].body = axis_portal_wire_search(proof, "lantern \"orchard\"", -1, 1);
	bodies[n].op = AXIS_PORTAL_SEARCH;
	bodies[n++].body = axis_portal_wire_search(proof, "harbour", 1, 2);
	bodies[n].op = AXIS_PORTAL_BROWSE;
	bodies[n++].body = axis_portal_wire_browse(proof, "top_rated", AXIS_PORTAL_KIND_IS_SERIES, 3, NULL);
	bodies[n].op = AXIS_PORTAL_TITLE;
	bodies[n++].body = axis_portal_wire_title(proof, 7, FALSE);
	bodies[n].op = AXIS_PORTAL_REQUEST;
	bodies[n++].body = axis_portal_wire_request(proof, 3, AXIS_PORTAL_KIND_IS_MOVIE, AXIS_PORTAL_ASK_ALL, NULL, 0);
	bodies[n].op = AXIS_PORTAL_REQUEST;
	bodies[n++].body = axis_portal_wire_request(proof, 7, AXIS_PORTAL_KIND_IS_SERIES, AXIS_PORTAL_ASK_PICKED, picked, 3);
	bodies[n].op = AXIS_PORTAL_REQUESTS;
	bodies[n++].body = axis_portal_wire_requests(proof, 2, FALSE);
	bodies[n].op = AXIS_PORTAL_WITHDRAW;
	bodies[n++].body = axis_portal_wire_withdraw(proof, "reqAAAAAAAAAAAAAAAAAAA");
	for (i = 0; i < n; i++) {
		g_autoptr(AxisPortalRequest) parsed = NULL;

		g_assert_nonnull(bodies[i].body);
		parsed = axis_portal_request_parse(bodies[i].op, bodies[i].body, strlen(bodies[i].body), NULL);
		if (parsed == NULL || !parsed->valid)
			g_error("the daemon's reader refuses the portal's body of %s: %s (%s)",
				axis_portal_op_name(bodies[i].op), bodies[i].body, parsed != NULL ? parsed->problem : "not JSON");
		axis_portal_wire_free(bodies[i].body);
	}

	/* What the writer does not write: nothing is sent then. */
	g_assert_null(axis_portal_wire_proof("short"));
	g_assert_null(axis_portal_wire_proof(NULL));
	g_assert_null(axis_portal_wire_title(proof, 0, FALSE));
	g_assert_null(axis_portal_wire_title(proof, -4, TRUE));
	g_assert_null(axis_portal_wire_title("zz\",\"id\":1,\"x\":\"", 7, FALSE));
	g_assert_null(axis_portal_wire_search(proof, "", -1, 1));
	g_assert_null(axis_portal_wire_search(proof, "a\nb", -1, 1));
	g_assert_null(axis_portal_wire_search(proof, "lantern", -1, 3));
	g_assert_null(axis_portal_wire_search(proof, "lantern", 3, 1));
	g_assert_null(axis_portal_wire_search(proof, "\xff\xfe", -1, 1));
	g_assert_null(axis_portal_wire_browse(proof, "Popular", AXIS_PORTAL_KIND_IS_MOVIE, 1, NULL));
	g_assert_null(axis_portal_wire_browse(proof, "popular\",\"kind\":\"x", AXIS_PORTAL_KIND_IS_MOVIE, 1, NULL));
	g_assert_null(axis_portal_wire_browse(proof, "popular", AXIS_PORTAL_KIND_IS_MOVIE, 0, NULL));
	{
		/* (discover-language) The languages go as a member the daemon's
		 * reader takes whole; anything that is not one to five codes of two
		 * or three lower-case letters, each once, is not sent. */
		const gchar *const good[] = { "en", "fil", NULL };
		const gchar *const upper[] = { "EN", NULL };
		const gchar *const four[] = { "engl", NULL };
		const gchar *const quote[] = { "e\"", NULL };
		const gchar *const twice[] = { "en", "en", NULL };
		const gchar *const six[] = { "aa", "bb", "cc", "dd", "ee", "ff", NULL };
		const gchar *const none[] = { NULL };
		g_autoptr(AxisPortalRequest) parsed = NULL;
		gchar *body = axis_portal_wire_browse(proof, "popular", AXIS_PORTAL_KIND_IS_MOVIE, 1, good);

		g_assert_nonnull(body);
		parsed = axis_portal_request_parse(AXIS_PORTAL_BROWSE, body, strlen(body), NULL);
		g_assert_nonnull(parsed);
		g_assert_true(parsed->valid);
		g_assert_cmpuint(g_strv_length(parsed->languages), ==, 2);
		g_assert_cmpstr(parsed->languages[1], ==, "fil");
		axis_portal_wire_free(body);
		g_assert_null(axis_portal_wire_browse(proof, "popular", AXIS_PORTAL_KIND_IS_MOVIE, 1, upper));
		g_assert_null(axis_portal_wire_browse(proof, "popular", AXIS_PORTAL_KIND_IS_MOVIE, 1, four));
		g_assert_null(axis_portal_wire_browse(proof, "popular", AXIS_PORTAL_KIND_IS_MOVIE, 1, quote));
		g_assert_null(axis_portal_wire_browse(proof, "popular", AXIS_PORTAL_KIND_IS_MOVIE, 1, twice));
		g_assert_null(axis_portal_wire_browse(proof, "popular", AXIS_PORTAL_KIND_IS_MOVIE, 1, six));
		g_assert_null(axis_portal_wire_browse(proof, "popular", AXIS_PORTAL_KIND_IS_MOVIE, 1, none));
	}
	g_assert_null(axis_portal_wire_request(proof, 7, AXIS_PORTAL_KIND_IS_SERIES, AXIS_PORTAL_ASK_PICKED, NULL, 0));
	g_assert_null(axis_portal_wire_request(proof, 7, AXIS_PORTAL_KIND_IS_SERIES, AXIS_PORTAL_ASK_PICKED, twice, 2));
	g_assert_null(axis_portal_wire_request(proof, 7, (AxisPortalKind)5, AXIS_PORTAL_ASK_ALL, NULL, 0));
	g_assert_null(axis_portal_wire_withdraw(proof, "not-an-identifier"));
	g_assert_null(axis_portal_wire_withdraw(proof, "req/../../../AAAAAAAAA"));
	g_assert_null(axis_portal_wire_login("", "pass", "203.0.113.5", "a browser", NULL));
	g_assert_null(axis_portal_wire_login("robin", "", "203.0.113.5", "a browser", NULL));
	g_assert_null(axis_portal_wire_login("robin", "pass", "not an address", "a browser", NULL));
	g_assert_null(axis_portal_wire_login("robin", "pass", "203.0.113.5", "a\nbrowser", NULL));
	g_assert_null(axis_portal_wire_login("robin", "pass", "203.0.113.5", "a browser", "a device; value"));
	g_assert_null(axis_portal_wire_login("robin", "\xff", "203.0.113.5", "a browser", NULL));
	{
		g_autofree gchar *long_name = g_strnfill(AXIS_PORTAL_USERNAME_MAX_BYTES + 1, 'a');
		g_autofree gchar *long_pass = g_strnfill(AXIS_PORTAL_PASSWORD_MAX_BYTES + 1, 'a');

		g_assert_null(axis_portal_wire_login(long_name, "pass", "203.0.113.5", "a browser", NULL));
		g_assert_null(axis_portal_wire_login("robin", long_pass, "203.0.113.5", "a browser", NULL));
	}
}

#define TITLE(extra) "{\"title\":{\"id\":7,\"kind\":\"series\",\"name\":\"Harbour of Glass\",\"year\":2020," \
	"\"overview\":\"x\",\"has_poster\":false,\"state\":\"open\"" extra "}}"

/* An answer is exactly what its operation answers, or it is refused whole. */
static void
test_wire_answers(void)
{
	static const gchar *const refused[] = {
		/* A member the operation does not define; one twice; one missing. */
		TITLE(",\"path\":\"/media/zz\""),
		TITLE(",\"id\":8"),
		"{\"title\":{\"id\":7,\"kind\":\"series\",\"name\":\"x\",\"year\":2020,\"overview\":\"x\",\"state\":\"open\"}}",
		/* A word that is not one of the fixed ones; a wrong type; a range. */
		"{\"title\":{\"id\":7,\"kind\":\"series\",\"name\":\"x\",\"year\":2020,\"overview\":\"x\",\"has_poster\":false,"
			"\"state\":\"<b>open</b>\"}}",
		"{\"title\":{\"id\":7,\"kind\":\"game\",\"name\":\"x\",\"year\":2020,\"overview\":\"x\",\"has_poster\":false,"
			"\"state\":\"open\"}}",
		"{\"title\":{\"id\":\"7\",\"kind\":\"series\",\"name\":\"x\",\"year\":2020,\"overview\":\"x\","
			"\"has_poster\":false,\"state\":\"open\"}}",
		"{\"title\":{\"id\":0,\"kind\":\"series\",\"name\":\"x\",\"year\":2020,\"overview\":\"x\",\"has_poster\":false,"
			"\"state\":\"open\"}}",
		"{\"title\":{\"id\":7,\"kind\":\"series\",\"name\":7,\"year\":2020,\"overview\":\"x\",\"has_poster\":false,"
			"\"state\":\"open\"}}",
		"{\"title\":{\"id\":7,\"kind\":\"series\",\"name\":\"x\",\"year\":2020,\"overview\":\"x\",\"has_poster\":1,"
			"\"state\":\"open\"}}",
		/* A name that is not an account's; seasons of a movie; a season twice. */
		TITLE(",\"asked_by\":\"<script>\""),
		TITLE(",\"asked_by\":\"Robin Of The Orchard\""),
		"{\"title\":{\"id\":3,\"kind\":\"movie\",\"name\":\"x\",\"year\":2020,\"overview\":\"x\",\"has_poster\":false,"
			"\"state\":\"open\",\"seasons\":[]}}",
		TITLE(",\"seasons\":[{\"number\":1,\"episodes\":1,\"aired\":1,\"state\":\"open\"},"
			"{\"number\":1,\"episodes\":1,\"aired\":1,\"state\":\"open\"}]"),
		TITLE(",\"seasons\":[{\"number\":1,\"episodes\":1,\"aired\":1,\"state\":\"open\",\"file\":\"zz\"}]"),
		/* Not one object; two; nothing. */
		"[]", "{\"title\":{}}", "{}", "", "{\"title\":" TITLE_MOVIE "}{}", "{\"title\":null}", NULL
	};
	g_autoptr(AxisPortalTitleInfo) title = NULL;
	g_autoptr(AxisPortalTitles) titles = NULL;
	g_autoptr(AxisPortalWho) who = NULL;
	g_autoptr(AxisPortalHello) hello = NULL;
	g_autoptr(AxisPortalLogin) login = NULL;
	g_autoptr(AxisPortalAsked) made = NULL;
	g_autoptr(AxisPortalRequests) requests = NULL;
	g_autofree gchar *proof = fill43("zzProofRobin");
	g_autofree gchar *text = NULL;
	AxisPortalRefusal refusal;
	guint i;

	for (i = 0; refused[i] != NULL; i++) {
		AxisPortalTitleInfo *read = axis_portal_wire_read_title(refused[i], strlen(refused[i]));

		if (read != NULL)
			g_error("this answer of title was read: %s", refused[i]);
	}
	title = axis_portal_wire_read_title("{\"title\":" TITLE_SERIES "}", strlen("{\"title\":" TITLE_SERIES "}"));
	g_assert_nonnull(title);
	g_assert_cmpint(title->id, ==, 7);
	g_assert_cmpint(title->kind, ==, AXIS_PORTAL_KIND_IS_SERIES);
	g_assert_cmpint(title->state, ==, AXIS_PORTAL_TITLE_PARTLY);
	g_assert_cmpstr(title->asked_by, ==, "sam");
	g_assert_cmpuint(title->seasons->len, ==, 5);
	g_clear_pointer(&title, axis_portal_title_info_free);

	/* A text of a provider is cut to its length, and a control character or
	 * one that turns the text around is a space. */
	text = g_strdup_printf("{\"title\":{\"id\":7,\"kind\":\"movie\",\"name\":\"a\\u0007b\\u202ec\\nd\",\"year\":0,"
		"\"overview\":\"%s\",\"has_poster\":true,\"state\":\"closed\"}}", "0123456789");
	title = axis_portal_wire_read_title(text, strlen(text));
	g_assert_nonnull(title);
	g_assert_cmpstr(title->name, ==, "a b c d");
	g_clear_pointer(&title, axis_portal_title_info_free);
	{
		g_autofree gchar *long_overview = g_strnfill(3000, 'o');
		g_autofree gchar *with = g_strdup_printf("{\"title\":{\"id\":7,\"kind\":\"movie\",\"name\":\"x\",\"year\":0,"
			"\"overview\":\"%s\",\"has_poster\":true,\"state\":\"closed\"}}", long_overview);

		title = axis_portal_wire_read_title(with, strlen(with));
		g_assert_nonnull(title);
		g_assert_cmpuint(strlen(title->overview), ==, AXIS_PORTAL_WIRE_OVERVIEW_MAX_CHARS);
	}

	/* A list of a search has "stale"; one of browse must not; a title of a
	 * list carries no seasons. */
#define LIST "{\"titles\":[" TITLE_MOVIE "],\"page\":1,\"more\":true"
	titles = axis_portal_wire_read_titles(LIST ",\"stale\":true}", strlen(LIST ",\"stale\":true}"), TRUE, 1);
	g_assert_nonnull(titles);
	g_assert_true(titles->stale && titles->more);
	g_assert_null(axis_portal_wire_read_titles(LIST "}", strlen(LIST "}"), TRUE, 1));
	g_assert_null(axis_portal_wire_read_titles(LIST ",\"stale\":true}", strlen(LIST ",\"stale\":true}"), FALSE, 1));
	g_assert_null(axis_portal_wire_read_titles("{\"titles\":[" TITLE_SERIES "],\"page\":1,\"more\":true}",
		strlen("{\"titles\":[" TITLE_SERIES "],\"page\":1,\"more\":true}"), FALSE, 1));
	g_assert_null(axis_portal_wire_read_titles(LIST ",\"total\":9}", strlen(LIST ",\"total\":9}"), FALSE, 1));
	/* Found by the review of P3 (M16): the answer for another page than the
	 * one asked for is refused, and no page links past the last page that
	 * its route takes. */
	g_assert_null(axis_portal_wire_read_titles(LIST ",\"stale\":true}", strlen(LIST ",\"stale\":true}"), TRUE, 2));
	{
#define LIST_2 "{\"titles\":[" TITLE_MOVIE "],\"page\":2,\"more\":true,\"stale\":false}"
		g_autoptr(AxisPortalTitles) second = axis_portal_wire_read_titles(LIST_2, strlen(LIST_2), TRUE, 2);
		g_autofree gchar *page = NULL;

		g_assert_nonnull(second);
		g_assert_true(second->more);
		page = axis_portal_view_search(NULL, "lantern", -1, second, NULL);
		assert_has(page, "The Lantern Orchard");
		assert_lacks(page, "page=3");
		assert_lacks(page, ">More<");
	}

	/* whoami, hello, login. */
	who = axis_portal_wire_read_whoami(WHO_ROBIN, strlen(WHO_ROBIN));
	g_assert_nonnull(who);
	g_assert_cmpuint(who->movies.left, ==, 3);
#define WHO_ROLE "{\"name\":\"robin\",\"role\":\"admin\",\"movies\":{\"limit\":5,\"left\":3,\"window_ends\":1}," \
	"\"seasons\":{\"limit\":1,\"left\":1,\"window_ends\":1}}"
	g_assert_null(axis_portal_wire_read_whoami(WHO_ROLE, strlen(WHO_ROLE)));
#define HELLO "{\"protocol\":1,\"kinds\":[\"movie\"],\"lists\":[\"popular\"],\"show_names\":false}"
	hello = axis_portal_wire_read_hello(HELLO, strlen(HELLO));
	g_assert_nonnull(hello);
	g_assert_true(hello->movies && !hello->series);
#define HELLO_2 "{\"protocol\":2,\"kinds\":[\"movie\"],\"lists\":[\"popular\"],\"show_names\":false}"
	g_assert_null(axis_portal_wire_read_hello(HELLO_2, strlen(HELLO_2)));
#define HELLO_LIST "{\"protocol\":1,\"kinds\":[\"movie\"],\"lists\":[\"<a href=x>\"],\"show_names\":false}"
	g_assert_null(axis_portal_wire_read_hello(HELLO_LIST, strlen(HELLO_LIST)));
#define HELLO_VERSION "{\"protocol\":1,\"kinds\":[],\"lists\":[],\"show_names\":false,\"version\":\"0.1.0\"}"
	g_assert_null(axis_portal_wire_read_hello(HELLO_VERSION, strlen(HELLO_VERSION)));
	g_clear_pointer(&text, g_free);
	text = g_strdup_printf("{\"proof\":\"%s\",\"name\":\"robin\",\"expires_in\":60,\"device\":\"\"}", proof);
	login = axis_portal_wire_read_login(text, strlen(text));
	g_assert_nonnull(login);
	g_assert_null(login->device);
	g_clear_pointer(&login, axis_portal_login_free);
	g_clear_pointer(&text, g_free);
	text = g_strdup_printf("{\"proof\":\"%s\",\"name\":\"robin\",\"expires_in\":60,\"device\":\"a; Path=/x\"}", proof);
	g_assert_null(axis_portal_wire_read_login(text, strlen(text)));
	g_clear_pointer(&text, g_free);
	text = g_strdup_printf("{\"proof\":\"%s\",\"name\":\"robin\",\"expires_in\":0,\"device\":\"\"}", proof);
	g_assert_null(axis_portal_wire_read_login(text, strlen(text)));
	g_clear_pointer(&text, g_free);
	text = g_strdup("{\"proof\":\"short; HttpOnly\",\"name\":\"robin\",\"expires_in\":60,\"device\":\"\"}");
	g_assert_null(axis_portal_wire_read_login(text, strlen(text)));

	/* A request that was made, and a list of requests. */
#define ASKED "{\"outcome\":\"followed\",\"left_out\":[{\"season\":1,\"why\":\"available\"}," \
	"{\"season\":2,\"why\":\"requested\"}],\"followed\":1," \
	"\"movies\":{\"limit\":5,\"left\":2,\"window_ends\":1},\"seasons\":{\"limit\":10,\"left\":7,\"window_ends\":1}}"
	made = axis_portal_wire_read_asked(ASKED, strlen(ASKED));
	g_assert_nonnull(made);
	g_assert_cmpint(made->outcome, ==, AXIS_PORTAL_OUTCOME_FOLLOWED);
	g_assert_cmpuint(made->left_available->len, ==, 1);
	g_assert_cmpuint(made->left_requested->len, ==, 1);
#define ASKED_BAD "{\"outcome\":\"approved\",\"left_out\":[],\"followed\":0," \
	"\"movies\":{\"limit\":5,\"left\":2,\"window_ends\":1},\"seasons\":{\"limit\":10,\"left\":7,\"window_ends\":1}}"
	g_assert_null(axis_portal_wire_read_asked(ASKED_BAD, strlen(ASKED_BAD)));
#define REQUESTS(extra) "{\"requests\":[{\"id\":\"reqAAAAAAAAAAAAAAAAAAA\",\"title\":3,\"kind\":\"movie\"," \
	"\"name\":\"x\",\"year\":2019,\"seasons\":[],\"state\":\"failed\",\"cause\":\"download_failed\",\"mine\":\"made\"," \
	"\"asked_at\":1,\"changed_at\":2" extra "}],\"page\":1,\"more\":false}"
	requests = axis_portal_wire_read_requests(REQUESTS(""), strlen(REQUESTS("")), 1);
	g_assert_nonnull(requests);
	g_assert_cmpint(((const AxisPortalRequestInfo *)g_ptr_array_index(requests->requests, 0))->cause, ==,
		AXIS_PORTAL_CAUSE_DOWNLOAD_FAILED);
	g_assert_null(axis_portal_wire_read_requests(REQUESTS(""), strlen(REQUESTS("")), 2));
	g_assert_null(axis_portal_wire_read_requests(REQUESTS(",\"profile\":\"zz\""), strlen(REQUESTS(",\"profile\":\"zz\"")),
		1));
	g_assert_null(axis_portal_wire_read_requests(REQUESTS(",\"have\":1"), strlen(REQUESTS(",\"have\":1")), 1));
	g_assert_null(axis_portal_wire_read_requests(REQUESTS(",\"asked_by\":\"sam\""),
		strlen(REQUESTS(",\"asked_by\":\"sam\"")), 1));

	/* A refusal: the word, never the sentence. */
#define REFUSAL "{\"error\":\"quota\",\"message\":\"<b>zz</b>\",\"wait\":90}"
	g_assert_true(axis_portal_wire_read_refusal(REFUSAL, strlen(REFUSAL), &refusal));
	g_assert_cmpint(refusal.why, ==, AXIS_PORTAL_REFUSED_QUOTA);
	g_assert_cmpint(refusal.wait_s, ==, 90);
	g_assert_true(axis_portal_wire_read_refusal(LIT("{\"error\":\"zz-new\",\"message\":\"x\"}"), &refusal));
	g_assert_cmpint(refusal.why, ==, AXIS_PORTAL_REFUSED_OTHER);
	g_assert_false(axis_portal_wire_read_refusal(LIT("<html>502 Bad Gateway</html>"), &refusal));
	g_assert_false(axis_portal_wire_read_refusal(LIT("{\"error\":\"quota\",\"message\":\"x\",\"wait\":-5}"), &refusal));
	g_assert_cmpint(refusal.wait_s, ==, 0);
	g_assert_true(axis_portal_wire_read_empty(LIT("{}")));
	g_assert_false(axis_portal_wire_read_empty(LIT("{\"ok\":true}")));
	g_assert_false(axis_portal_wire_read_empty(LIT("[]")));
}

/*
 * (home-release-date, issue 80.)  "looks_from" and "looks_by": both or
 * neither, a day of the calendar or "" with "none" alone, one of the fixed
 * words, only on a movie's own title answer and on an approved movie's
 * request; and the sentence each makes on the title's page and among the
 * requests.
 */
#define MOVIE_LOOKS(extra) "{\"title\":{\"id\":3,\"kind\":\"movie\",\"name\":\"The Lantern Orchard\",\"year\":2031," \
	"\"overview\":\"A made-up film about lanterns.\",\"has_poster\":false,\"state\":\"open\"" extra "}}"
#define REQUEST_LOOKS(state, kind, extra) "{\"requests\":[{\"id\":\"reqAAAAAAAAAAAAAAAAAAA\",\"title\":3," \
	"\"kind\":\"" kind "\",\"name\":\"The Lantern Orchard\",\"year\":2031,\"seasons\":[],\"state\":\"" state "\"," \
	"\"mine\":\"made\",\"asked_at\":1,\"changed_at\":2" extra "}],\"page\":1,\"more\":false}"

static void
test_wire_looks(void)
{
	static const struct
	{
		const gchar       *extra;
		AxisPortalLooksBy  by;
		const gchar       *sentence;
	} read[] = {
		{ "", AXIS_PORTAL_LOOKS_NONE, NULL },
		{ ",\"looks_from\":\"2031-03-04\",\"looks_by\":\"home\"", AXIS_PORTAL_LOOKS_HOME,
		  "Not out to buy or stream yet. Axis looks for it from 2031-03-04, the day it comes out to buy or stream." },
		{ ",\"looks_by\":\"cinema\",\"looks_from\":\"2031-05-21\"", AXIS_PORTAL_LOOKS_CINEMA,
		  "Not out to buy or stream yet. Axis looks for it from 2031-05-21, a while after it was in cinemas." },
		{ ",\"looks_from\":\"2031-02-20\",\"looks_by\":\"release\"", AXIS_PORTAL_LOOKS_RELEASE,
		  "Not out yet. Axis looks for it from 2031-02-20, the day it is released." },
		{ ",\"looks_from\":\"\",\"looks_by\":\"none\"", AXIS_PORTAL_LOOKS_UNKNOWN,
		  "Not out yet, and no release date is known. Axis looks for it once there is one." },
	};
	static const gchar *const refused[] = {
		/* One without the other; a word not of the list; a day that is not
		 * one; a day with "none", none with another word. */
		MOVIE_LOOKS(",\"looks_by\":\"home\""),
		MOVIE_LOOKS(",\"looks_from\":\"2031-03-04\""),
		MOVIE_LOOKS(",\"looks_from\":\"2031-03-04\",\"looks_by\":\"soon\""),
		MOVIE_LOOKS(",\"looks_from\":\"2031-03-04\",\"looks_by\":\"\""),
		MOVIE_LOOKS(",\"looks_from\":\"2031-03-04\",\"looks_by\":3"),
		MOVIE_LOOKS(",\"looks_from\":\"2031-02-30\",\"looks_by\":\"home\""),
		MOVIE_LOOKS(",\"looks_from\":\"2031-3-04\",\"looks_by\":\"home\""),
		MOVIE_LOOKS(",\"looks_from\":\"2031-03-04T00:00\",\"looks_by\":\"home\""),
		MOVIE_LOOKS(",\"looks_from\":\"<b>2031</b>\",\"looks_by\":\"home\""),
		MOVIE_LOOKS(",\"looks_from\":\"0000-01-01\",\"looks_by\":\"home\""),
		MOVIE_LOOKS(",\"looks_from\":20310304,\"looks_by\":\"home\""),
		MOVIE_LOOKS(",\"looks_from\":\"2031-03-04\",\"looks_by\":\"none\""),
		MOVIE_LOOKS(",\"looks_from\":\"\",\"looks_by\":\"home\""),
		MOVIE_LOOKS(",\"looks_from\":\"2031-03-04\",\"looks_by\":\"home\",\"looks_by\":\"home\""),
		/* Of a series. */
		TITLE(",\"looks_from\":\"2031-03-04\",\"looks_by\":\"home\""),
		NULL
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(read); i++) {
		g_autofree gchar *text = g_strdup_printf(MOVIE_LOOKS("%s"), read[i].extra);
		g_autoptr(AxisPortalTitleInfo) title = axis_portal_wire_read_title(text, strlen(text));
		g_autofree gchar *page = NULL;

		if (title == NULL)
			g_error("this answer of title was refused: %s", text);
		g_assert_cmpint(title->looks_by, ==, read[i].by);
		page = axis_portal_view_title(NULL, title, NULL);
		if (read[i].sentence != NULL)
			assert_has(page, read[i].sentence);
		else
			assert_lacks(page, "Axis looks for it");
	}
	for (i = 0; refused[i] != NULL; i++) {
		AxisPortalTitleInfo *title = axis_portal_wire_read_title(refused[i], strlen(refused[i]));

		if (title != NULL)
			g_error("this answer of title was read: %s", refused[i]);
	}
	/* Never in a list. */
	{
		static const gchar list[] = "{\"titles\":[{\"id\":3,\"kind\":\"movie\",\"name\":\"x\",\"year\":2031,"
			"\"overview\":\"x\",\"has_poster\":false,\"state\":\"open\",\"looks_from\":\"\",\"looks_by\":\"none\"}],"
			"\"page\":1,\"more\":false}";

		g_assert_null(axis_portal_wire_read_titles(list, strlen(list), FALSE, 1));
	}

	/* A request: an approved movie's only. */
	{
		static const gchar home[] = REQUEST_LOOKS("approved", "movie",
			",\"looks_from\":\"2031-03-04\",\"looks_by\":\"home\"");
		static const gchar none[] = REQUEST_LOOKS("approved", "movie", ",\"looks_from\":\"\",\"looks_by\":\"none\"");
		static const gchar plain[] = REQUEST_LOOKS("approved", "movie", "");
		static const gchar *const not_read[] = {
			REQUEST_LOOKS("waiting", "movie", ",\"looks_from\":\"2031-03-04\",\"looks_by\":\"home\""),
			REQUEST_LOOKS("available", "movie", ",\"looks_from\":\"2031-03-04\",\"looks_by\":\"home\""),
			REQUEST_LOOKS("approved", "series", ",\"looks_from\":\"2031-03-04\",\"looks_by\":\"home\""),
			REQUEST_LOOKS("approved", "movie", ",\"looks_by\":\"home\""),
			REQUEST_LOOKS("approved", "movie", ",\"looks_from\":\"2031-13-01\",\"looks_by\":\"home\""),
			NULL
		};
		g_autoptr(AxisPortalRequests) with_home = axis_portal_wire_read_requests(home, strlen(home), 1);
		g_autoptr(AxisPortalRequests) with_none = axis_portal_wire_read_requests(none, strlen(none), 1);
		g_autoptr(AxisPortalRequests) without = axis_portal_wire_read_requests(plain, strlen(plain), 1);
		g_autofree gchar *page_home = NULL;
		g_autofree gchar *page_none = NULL;
		g_autofree gchar *page_plain = NULL;

		g_assert_nonnull(with_home);
		g_assert_nonnull(with_none);
		g_assert_nonnull(without);
		page_home = axis_portal_view_requests(NULL, with_home, NULL);
		page_none = axis_portal_view_requests(NULL, with_none, NULL);
		page_plain = axis_portal_view_requests(NULL, without, NULL);
		assert_has(page_home, "Axis looks for it when it is released, expected 2031-03-04.");
		assert_has(page_none, "Axis looks for it when it is released; no date is known yet.");
		assert_lacks(page_plain, "Axis looks for it");
		for (i = 0; not_read[i] != NULL; i++) {
			if (axis_portal_wire_read_requests(not_read[i], strlen(not_read[i]), 1) != NULL)
				g_error("this answer of requests was read: %s", not_read[i]);
		}
	}
}

/* A path is one of the portal's own, written exactly; a form is pairs
 * within the limits. */
/* The way back from a page that says something went wrong: the Referer's
 * path and query only when it names a page of this portal, by its own
 * scheme, host and port, without credentials. */
static void
test_form_came_from(void)
{
	static const struct
	{
		const gchar *referer;
		const gchar *host;
		gboolean     https;
		const gchar *expected;
	} cases[] = {
		/* A good one, its query kept. */
		{ "https://requests.example.com/search?q=tide&kind=movie", "requests.example.com", TRUE,
		  "/search?q=tide&kind=movie" },
		{ "https://requests.example.com/title/7", "requests.example.com", TRUE, "/title/7" },
		{ "https://requests.example.com/", "requests.example.com", TRUE, "/" },
		{ "https://requests.example.com/requests?page=2", "requests.example.com", TRUE, "/requests?page=2" },
		/* A default port on either side, and case, make no difference. */
		{ "https://requests.example.com:443/title/7", "requests.example.com", TRUE, "/title/7" },
		{ "https://Requests.Example.com/title/7", "requests.example.com:443", TRUE, "/title/7" },
		{ "HTTPS://requests.example.com/title/7", "requests.example.com", TRUE, "/title/7" },
		{ "http://127.0.0.1:7802/title/7", "127.0.0.1:7802", FALSE, "/title/7" },
		/* Missing. */
		{ NULL, "requests.example.com", TRUE, NULL },
		{ "", "requests.example.com", TRUE, NULL },
		{ "https://requests.example.com/title/7", NULL, TRUE, NULL },
		/* Foreign: another host, another port, another scheme. */
		{ "https://other.example.net/title/7", "requests.example.com", TRUE, NULL },
		{ "https://requests.example.com.other.example.net/title/7", "requests.example.com", TRUE, NULL },
		{ "https://requests.example.com:8443/title/7", "requests.example.com", TRUE, NULL },
		{ "https://requests.example.com/title/7", "requests.example.com:8443", TRUE, NULL },
		{ "http://requests.example.com/title/7", "requests.example.com", TRUE, NULL },
		{ "https://requests.example.com/title/7", "requests.example.com", FALSE, NULL },
		/* Credentials, either way round. */
		{ "https://robin:made-up@requests.example.com/title/7", "requests.example.com", TRUE, NULL },
		{ "https://requests.example.com@other.example.net/title/7", "requests.example.com", TRUE, NULL },
		{ "https://robin@requests.example.com/title/7", "requests.example.com", TRUE, NULL },
		/* Malformed. */
		{ "requests.example.com/title/7", "requests.example.com", TRUE, NULL },
		{ "/title/7", "requests.example.com", TRUE, NULL },
		{ "https://", "requests.example.com", TRUE, NULL },
		{ "https:///title/7", "requests.example.com", TRUE, NULL },
		{ "https://requests.example.com", "requests.example.com", TRUE, NULL },
		{ "https://requests.example.com?q=tide", "requests.example.com", TRUE, NULL },
		{ "https://requests.example.com#top", "requests.example.com", TRUE, NULL },
		{ "https://requests.example.com/title/7#top", "requests.example.com", TRUE, NULL },
		{ "https://requests.example.com//other.example.net/title/7", "requests.example.com", TRUE, NULL },
		{ "https://requests.example.com/\\other.example.net/title/7", "requests.example.com", TRUE, NULL },
		{ "https://requests.example.com/title/7 x", "requests.example.com", TRUE, NULL },
		{ "https://requests.example.com/title/7\tx", "requests.example.com", TRUE, NULL },
		{ "https://requests.example.com/search?q=t\xc3\xa9", "requests.example.com", TRUE, NULL },
		{ "javascript:alert(1)//requests.example.com/", "requests.example.com", TRUE, NULL },
		/* Not a page of the portal. */
		{ "https://requests.example.com/logout", "requests.example.com", TRUE, NULL },
		{ "https://requests.example.com/title/7/request", "requests.example.com", TRUE, NULL },
		{ "https://requests.example.com/static/portal.css", "requests.example.com", TRUE, NULL },
		{ "https://requests.example.com/art/7", "requests.example.com", TRUE, NULL },
		{ "https://requests.example.com/admin/users", "requests.example.com", TRUE, NULL },
		{ "https://requests.example.com/login", "requests.example.com", TRUE, NULL },
	};
	g_autofree gchar *long_path = NULL;
	g_autofree gchar *too_long = NULL;
	g_autofree gchar *got = NULL;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *came = axis_portal_form_came_from(cases[i].referer, cases[i].host, cases[i].https);

		if (g_strcmp0(came, cases[i].expected) != 0)
			g_error("Referer %s (host %s, https %d): %s, not %s", cases[i].referer, cases[i].host, cases[i].https,
				came != NULL ? came : "(none)", cases[i].expected != NULL ? cases[i].expected : "(none)");
	}
	/* Longer than is read. */
	long_path = g_strnfill(AXIS_PORTAL_REFERER_MAX, 'a');
	too_long = g_strconcat("https://requests.example.com/search?q=", long_path, NULL);
	g_assert_null(axis_portal_form_came_from(too_long, "requests.example.com", TRUE));

	/* The page says it as a link, escaped, beside the way to the main page. */
	{
		AxisPortalFrame frame;

		memset(&frame, 0, sizeof(frame));
		frame.came_from = "/search?q=tide&kind=movie";
		got = axis_portal_view_message(&frame, "Not found", "There is no page at this address.");
		assert_has(got, "<p><a class=\"go\" href=\"/search?q=tide&amp;kind=movie\">Back to the page you came "
			"from</a></p>");
		assert_has(got, "Go to the main page");
		g_free(got);
		got = axis_portal_view_message(NULL, "Not found", "There is no page at this address.");
		assert_lacks(got, "Back to the page you came from");
	}
}

static void
test_form_reader(void)
{
	static const struct
	{
		const gchar     *path;
		AxisPortalRoute  route;
	} paths[] = {
		{ "/", AXIS_PORTAL_ROUTE_HOME },
		{ "/login", AXIS_PORTAL_ROUTE_LOGIN },
		{ "/title/7", AXIS_PORTAL_ROUTE_TITLE },
		{ "/title/999999999999999", AXIS_PORTAL_ROUTE_TITLE },
		{ "/title/7/request", AXIS_PORTAL_ROUTE_ASK },
		{ "/art/12", AXIS_PORTAL_ROUTE_ART },
		{ "/requests/reqAAAAAAAAAAAAAAAAAAA/withdraw", AXIS_PORTAL_ROUTE_WITHDRAW },
		{ "/static/portal.css", AXIS_PORTAL_ROUTE_STYLE },
		{ "/healthz", AXIS_PORTAL_ROUTE_HEALTH },
		{ "", AXIS_PORTAL_ROUTE_NONE },
		{ "//", AXIS_PORTAL_ROUTE_NONE },
		{ "/login/", AXIS_PORTAL_ROUTE_NONE },
		{ "/LOGIN", AXIS_PORTAL_ROUTE_NONE },
		{ "/title/", AXIS_PORTAL_ROUTE_NONE },
		{ "/title/07", AXIS_PORTAL_ROUTE_NONE },
		{ "/title/0", AXIS_PORTAL_ROUTE_NONE },
		{ "/title/-7", AXIS_PORTAL_ROUTE_NONE },
		{ "/title/7a", AXIS_PORTAL_ROUTE_NONE },
		{ "/title/1000000000000000", AXIS_PORTAL_ROUTE_NONE },
		{ "/title/7/", AXIS_PORTAL_ROUTE_NONE },
		{ "/title/7/request/", AXIS_PORTAL_ROUTE_NONE },
		{ "/title/7/../../admin/users", AXIS_PORTAL_ROUTE_NONE },
		{ "/title/7%2frequest", AXIS_PORTAL_ROUTE_NONE },
		{ "/title/%37", AXIS_PORTAL_ROUTE_NONE },
		{ "/art/7.jpg", AXIS_PORTAL_ROUTE_NONE },
		{ "/requests/short/withdraw", AXIS_PORTAL_ROUTE_NONE },
		{ "/requests/reqAAAAAAAAAAAAAAAAAA./withdraw", AXIS_PORTAL_ROUTE_NONE },
		{ "/requests/reqAAAAAAAAAAAAAAAAAAA/approve", AXIS_PORTAL_ROUTE_NONE },
		{ "/static/axis.css", AXIS_PORTAL_ROUTE_NONE },
		{ "/static/../login", AXIS_PORTAL_ROUTE_NONE },
		{ "/admin/users", AXIS_PORTAL_ROUTE_NONE },
		{ "/api/v1/portal/requests", AXIS_PORTAL_ROUTE_NONE }
	};
	static const gchar *const bad_forms[] = {
		"a", "=1", "a=1&", "&a=1", "a=1&&b=2", "A=1", "a-b=1", "a=%", "a=%4", "a=%zz", "a=%00", "a=%ff", "a%3db=1",
		"a=1;b=2&", NULL
	};
	g_autoptr(AxisPortalForm) form = NULL;
	g_autofree gchar *long_value = g_strnfill(AXIS_PORTAL_FORM_VALUE_MAX + 1, 'v');
	g_autofree gchar *long_form = g_strconcat("a=", long_value, NULL);
	g_autofree gchar *no_request = NULL;
	gint picked[100];
	guint n_picked = 0;
	AxisPortalAsk ask;
	gint64 number = 0;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(paths); i++) {
		g_autofree gchar *request_id = NULL;
		gint64 id = 0;

		if (axis_portal_route_parse(paths[i].path, &id, &request_id) != paths[i].route)
			g_error("the path %s is read as another route", paths[i].path);
	}
	g_assert_cmpint(axis_portal_route_parse(NULL, &number, &no_request), ==, AXIS_PORTAL_ROUTE_NONE);

	for (i = 0; bad_forms[i] != NULL; i++) {
		AxisPortalForm *read = axis_portal_form_parse(bad_forms[i], strlen(bad_forms[i]), 4096);

		if (read != NULL)
			g_error("the form %s was read", bad_forms[i]);
	}
	g_assert_null(axis_portal_form_parse(long_form, strlen(long_form), AXIS_PORTAL_FORM_MAX_BYTES));
	g_assert_null(axis_portal_form_parse(LIT("a=1&b=2"), 5));

	form = axis_portal_form_parse(LIT("q=lantern+orchard%21&kind=movie&season=1&season=2&x="), 4096);
	g_assert_nonnull(form);
	g_assert_cmpstr(axis_portal_form_get(form, "q"), ==, "lantern orchard!");
	g_assert_cmpstr(axis_portal_form_get(form, "x"), ==, "");
	/* A field given twice has no value. */
	g_assert_null(axis_portal_form_get(form, "season"));
	g_assert_cmpuint(axis_portal_form_count(form, "season"), ==, 2);
	g_assert_null(axis_portal_form_get(form, "absent"));
	g_clear_pointer(&form, axis_portal_form_free);

	g_assert_true(axis_portal_form_number("7", 1, 9, &number));
	g_assert_false(axis_portal_form_number("07", 1, 9, &number));
	g_assert_false(axis_portal_form_number("+7", 1, 9, &number));
	g_assert_false(axis_portal_form_number(" 7", 1, 9, &number));
	g_assert_false(axis_portal_form_number("7 ", 1, 9, &number));
	g_assert_false(axis_portal_form_number("10", 1, 9, &number));
	g_assert_false(axis_portal_form_number("9999999999999999999999", 1, G_MAXINT64, &number));
	g_assert_false(axis_portal_form_number("", 1, 9, &number));

	form = axis_portal_form_parse(LIT("what=picked&season=3&season=0"), 4096);
	g_assert_true(axis_portal_form_seasons(form, &ask, picked, &n_picked));
	g_assert_cmpint(ask, ==, AXIS_PORTAL_ASK_PICKED);
	g_assert_cmpuint(n_picked, ==, 2);
	g_clear_pointer(&form, axis_portal_form_free);
	form = axis_portal_form_parse(LIT("what=picked"), 4096);
	g_assert_false(axis_portal_form_seasons(form, &ask, picked, &n_picked));
	g_clear_pointer(&form, axis_portal_form_free);
	form = axis_portal_form_parse(LIT("what=picked&season=3&season=3"), 4096);
	g_assert_false(axis_portal_form_seasons(form, &ask, picked, &n_picked));
	g_clear_pointer(&form, axis_portal_form_free);
	form = axis_portal_form_parse(LIT("what=picked&season=1e1"), 4096);
	g_assert_false(axis_portal_form_seasons(form, &ask, picked, &n_picked));
	g_clear_pointer(&form, axis_portal_form_free);
	form = axis_portal_form_parse(LIT("what=episode&season=3"), 4096);
	g_assert_false(axis_portal_form_seasons(form, &ask, picked, &n_picked));
	g_clear_pointer(&form, axis_portal_form_free);
	form = axis_portal_form_parse(LIT("what=latest&season=3"), 4096);
	g_assert_true(axis_portal_form_seasons(form, &ask, picked, &n_picked));
	g_assert_cmpint(ask, ==, AXIS_PORTAL_ASK_LATEST);
	g_assert_cmpuint(n_picked, ==, 0);
}

/* ── Pages ──────────────────────────────────────────────────────── */

/* Spec (portal): Without a session -- every route of the portal's table but
 * the login, the stylesheet and the probe sends a client without a session
 * to /login (an htmx request is answered 401), and the daemon is asked
 * nothing. */
static void
test_without_session(Fixture *fx, gconstpointer data)
{
	static const gchar *const hx[] = { "HX-Request", "true", NULL };
	const gchar *const *patterns = axis_portal_route_patterns();
	guint walked = 0;
	guint i;

	for (i = 0; patterns[i] != NULL; i++) {
		gboolean posted = g_str_has_suffix(patterns[i], "/request") || g_str_has_suffix(patterns[i], "/withdraw") ||
			strcmp(patterns[i], "/logout") == 0;
		g_autofree gchar *path = NULL;
		g_auto(GStrv) parts = g_strsplit(patterns[i], "<id>", 2);
		AxisTestReply reply;

		if (strcmp(patterns[i], "/login") == 0 || strcmp(patterns[i], AXIS_PORTAL_STYLE_PATH) == 0 ||
		    strcmp(patterns[i], "/healthz") == 0)
			continue;
		path = parts[1] == NULL ? g_strdup(patterns[i]) : g_strconcat(parts[0],
			g_str_has_prefix(patterns[i], "/requests/") ? "reqAAAAAAAAAAAAAAAAAAA" : "7", parts[1], NULL);
		reply = send_from(fx, posted ? "POST" : "GET", path, NULL, posted ? "_csrf=zz" : NULL, NULL, NULL);
		assert_status(&reply, 303);
		g_assert_true(g_str_has_prefix(axis_test_reply_header(&reply, "Location"), "/login"));
		g_assert_null(axis_test_reply_header(&reply, "Set-Cookie"));
		axis_test_reply_clear(&reply);

		/* A cookie that is not in the form of a session is none. */
		reply = send_from(fx, posted ? "POST" : "GET", path, AXIS_PORTAL_SESSION_COOKIE "=zz-not-a-proof",
			posted ? "_csrf=zz" : NULL, NULL, NULL);
		assert_status(&reply, 303);
		axis_test_reply_clear(&reply);

		reply = send_from(fx, posted ? "POST" : "GET", path, NULL, posted ? "_csrf=zz" : NULL, NULL, hx);
		assert_status(&reply, 401);
		g_assert_true(g_str_has_prefix(axis_test_reply_header(&reply, "HX-Redirect"), "/login"));
		axis_test_reply_clear(&reply);
		walked++;
	}
	g_assert_cmpuint(walked, ==, 8);
	g_assert_cmpuint(asked(fx, NULL), ==, 0);

	/* The page asked for is where the login goes back to, when it is one. */
	{
		AxisTestReply reply = get(fx, "/title/7", NULL);

		g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/login?next=%2Ftitle%2F7");
		axis_test_reply_clear(&reply);
		reply = get(fx, "/search?q=lantern", NULL);
		g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/login?next=%2Fsearch%3Fq%3Dlantern");
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpuint(asked(fx, NULL), ==, 0);
}

/* Spec (portal): a request with two session cookies is treated as no
 * session (another site on the same domain may have set one of them). */
static void
test_two_session_cookies(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *cookie = login_robin(fx);
	g_autofree gchar *sam = sealed(fx, fx->sam);
	g_autofree gchar *two = g_strdup_printf("%s; %s", cookie, sam);
	g_autofree gchar *twice = g_strdup_printf("%s; %s", cookie, cookie);
	AxisTestReply reply;
	guint before;

	reply = get(fx, "/requests", cookie);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	before = asked(fx, NULL);

	reply = get(fx, "/requests", two);
	assert_status(&reply, 303);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/login?next=%2Frequests");
	axis_test_reply_clear(&reply);
	reply = get(fx, "/requests", twice);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(asked(fx, NULL), ==, before);
}

/* Spec (portal): The probe -- answered only to this machine itself, asking
 * for nobody else, and it says nothing but that the program runs. */
static void
test_probe(Fixture *fx, gconstpointer data)
{
	static const gchar *const forwarded[] = { "X-Forwarded-For", OUTSIDE, NULL };
	AxisTestReply reply;

	reply = axis_test_web_request(fx->session, fx->port, "GET", "/healthz", NULL, NULL, NULL);
	assert_status(&reply, 200);
	g_assert_cmpstr(reply.body, ==, "ok\n");
	axis_test_reply_clear(&reply);
	/* Through the proxy, for someone else: there is no such page.  (A peer
	 * that is not loopback cannot be made here; what stands for it is a
	 * request that a proxy on this machine forwards.) */
	reply = axis_test_web_request(fx->session, fx->port, "GET", "/healthz", NULL, forwarded, NULL);
	assert_status(&reply, 404);
	assert_lacks(reply.body, "ok\n");
	axis_test_reply_clear(&reply);
	reply = axis_test_web_request(fx->session, fx->port, "POST", "/healthz", NULL, NULL, "a=1");
	assert_status(&reply, 405);
	axis_test_reply_clear(&reply);
	/* Found by the review of P3 (M7): a proxy on this machine that sends
	 * only some other header of its kind, or a Host that is not this
	 * machine's, is not this machine asking. */
	{
		static const gchar *const headers[] = {
			"X-Real-IP", "Via", "X-Forwarded-Proto", "X-Forwarded-Host", "Forwarded", NULL
		};
		static const gchar *const values[] = {
			OUTSIDE, "1.1 proxy", "https", "portal.example.net", "for=203.0.113.5", NULL
		};
		static const gchar *const other_host[] = { "Host", "portal.example.net", NULL };
		guint i;

		for (i = 0; headers[i] != NULL; i++) {
			const gchar *one[3];

			one[0] = headers[i];
			one[1] = values[i];
			one[2] = NULL;
			reply = axis_test_web_request(fx->session, fx->port, "GET", "/healthz", NULL, one, NULL);
			assert_status(&reply, 404);
			axis_test_reply_clear(&reply);
		}
		reply = axis_test_web_request(fx->session, fx->port, "GET", "/healthz", NULL, other_host, NULL);
		if (g_strcmp0(soup_message_headers_get_one(soup_message_get_request_headers(reply.message), "Host"),
			      "portal.example.net") == 0)
			assert_status(&reply, 404);
		else
			g_test_message("libsoup sent its own Host: the probe's Host check was not tried");
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpuint(asked(fx, NULL), ==, 0);
}

/* Found by the review of P3 (M3): a listed proxy that sends no usable
 * X-Forwarded-For made every visitor one client, the proxy itself: one
 * login throttle for all, and the proxy's address told to the daemon.  Such
 * a visit is refused, the daemon is not asked, and the log says why. */
static void
test_proxy_says_nobody(Fixture *fx, gconstpointer data)
{
	static const gchar *const only_proto[] = { "X-Forwarded-Proto", "https", NULL };
	static const gchar *const only_proxies[] = { "X-Forwarded-Proto", "https", "X-Forwarded-For", "127.0.0.1", NULL };
	static const gchar *const with_port[] = {
		"X-Forwarded-Proto", "https", "X-Forwarded-For", "203.0.113.5:4711", NULL
	};
	const gchar *const *cases[3];
	guint i;

	cases[0] = only_proto;
	cases[1] = only_proxies;
	cases[2] = with_port;
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		AxisTestReply reply = axis_test_web_request(fx->session, fx->port, "GET", "/login", NULL, cases[i], NULL);

		assert_status(&reply, 503);
		assert_lacks(reply.body, "<form");
		assert_headers(&reply);
		axis_test_reply_clear(&reply);
	}
	assert_has(log_text->str, "refused a visit: the trusted proxy 127.0.0.1 did not say who the client is");
	g_assert_cmpuint(asked(fx, NULL), ==, 0);
	/* The stylesheet and the probe are nobody's. */
	{
		AxisTestReply reply = axis_test_web_request(fx->session, fx->port, "GET", AXIS_PORTAL_STYLE_PATH, NULL,
			only_proto, NULL);

		assert_status(&reply, 200);
		axis_test_reply_clear(&reply);
	}
}

/* Every address a page refers to (href, src, action) is a path of the
 * portal's own: it begins with one '/', and holds none of @secrets. */
static void
assert_own_addresses(
	const gchar        *html,
	const gchar *const *secrets
){
	static const gchar *const attributes[] = { " href=\"", " src=\"", " action=\"", NULL };
	guint i;
	guint j;

	for (i = 0; attributes[i] != NULL; i++) {
		const gchar *at = html;

		while ((at = strstr(at, attributes[i])) != NULL) {
			g_autofree gchar *value = NULL;

			at += strlen(attributes[i]);
			value = g_strndup(at, strcspn(at, "\""));
			if (value[0] != '/' || value[1] == '/' || strstr(value, "://") != NULL)
				g_error("a page refers to an address that is not the portal's own: %s", value);
			for (j = 0; secrets != NULL && secrets[j] != NULL; j++) {
				if (strstr(value, secrets[j]) != NULL)
					g_error("an address of a page holds a secret: %s", value);
			}
		}
	}
	assert_lacks(html, "<script");
	assert_lacks(html, " style=");
	assert_lacks(html, "http://");
	assert_lacks(html, "https://");
}

/* The security headers of the engine's interface, with the portal's own
 * content security policy, on any answer. */
static void
assert_headers(AxisTestReply *reply)
{
	g_assert_cmpstr(axis_test_reply_header(reply, "Content-Security-Policy"), ==, AXIS_PORTAL_CSP);
	g_assert_cmpstr(axis_test_reply_header(reply, "X-Content-Type-Options"), ==, "nosniff");
	g_assert_cmpstr(axis_test_reply_header(reply, "X-Frame-Options"), ==, "DENY");
	g_assert_cmpstr(axis_test_reply_header(reply, "Referrer-Policy"), ==, "same-origin");
	g_assert_nonnull(axis_test_reply_header(reply, "Cache-Control"));
}

/* (released-list) A list the daemon offers is a tab with a plain name:
 * "released" is Released, in the daemon's order, and browsing it asks the
 * daemon for that list. */
static void
test_list_names(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *cookie = login_robin(fx);
	gboolean asked = FALSE;
	AxisTestReply reply;
	guint i;

	script(fx, "hello", 200, "{\"protocol\":1,\"kinds\":[\"movie\",\"series\"],\"lists\":[\"popular\","
		"\"trending\",\"released\",\"top_rated\"],\"show_names\":true}");
	reply = get(fx, "/?kind=movie&list=released", cookie);
	assert_status(&reply, 200);
	assert_has(reply.body, "<a href=\"/?kind=movie&amp;list=trending\">Trending</a>"
		"<a class=\"here\" href=\"/?kind=movie&amp;list=released\">Released</a>"
		"<a href=\"/?kind=movie&amp;list=top_rated\">Top rated</a>");
	axis_test_reply_clear(&reply);
	/* Under TV the lists of movies only have no tab. */
	reply = get(fx, "/?kind=series&list=trending", cookie);
	assert_status(&reply, 200);
	assert_has(reply.body, "<a class=\"here\" href=\"/?kind=series&amp;list=trending\">Trending</a>"
		"<a href=\"/?kind=series&amp;list=top_rated\">Top rated</a>");
	assert_lacks(reply.body, "list=released");
	axis_test_reply_clear(&reply);
	for (i = 0; i < fx->calls->len; i++) {
		const Call *call = g_ptr_array_index(fx->calls, i);

		asked = asked || (strcmp(call->op, "browse") == 0 && strstr(call->body, "\"list\":\"released\"") != NULL);
	}
	g_assert_true(asked);
}

/* The main page for a browser that sends @language (NULL: none). */
static AxisTestReply
home_in(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *language,
	const gchar *path
){
	const gchar *const more[] = { "Accept-Language", language, NULL };

	return send_from(fx, "GET", path, cookie, NULL, NULL, language != NULL ? more : NULL);
}

/* Spec (portal, discover-language): The lists are of the viewer's languages
 * -- the portal reads the browser's Accept-Language itself, bounded and
 * strictly, sends the daemon at most five codes, and offers a link to every
 * language and back; nothing of the header is logged or sent as it came. */
static void
test_languages(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *cookie = login_robin(fx);
	AxisTestReply reply;
	g_autoptr(GString) long_header = g_string_new("en");
	guint i;

	script(fx, "hello", 200, "{\"protocol\":1,\"kinds\":[\"movie\",\"series\"],\"lists\":[\"popular\","
		"\"top_rated\"],\"show_names\":true}");
	script(fx, "browse", 200, "{\"titles\":[" TITLE_MOVIE "],\"page\":1,\"more\":true}");

	/* No header: no member, no choice offered. */
	reply = home_in(fx, cookie, NULL, "/");
	assert_status(&reply, 200);
	assert_lacks(last_call(fx, "browse")->body, "languages");
	assert_lacks(reply.body, "Show every language");
	axis_test_reply_clear(&reply);

	/* The usual header: the primary parts, in order, and the way out. */
	reply = home_in(fx, cookie, "en-US,en;q=0.9,fr;q=0.8", "/");
	assert_status(&reply, 200);
	assert_has(last_call(fx, "browse")->body, "\"languages\":[\"en\",\"fr\"]");
	assert_has(reply.body, "These titles are in the languages your browser asks for.");
	assert_has(reply.body, "<a href=\"/?kind=movie&amp;list=popular&amp;language=all\">Show every language</a>");
	assert_has(reply.body, "href=\"/?kind=movie&amp;list=popular&amp;page=2\">More</a>");
	axis_test_reply_clear(&reply);

	/* Every language: no member, the choice is kept by the tabs and the
	 * paging, and there is a way back. */
	reply = home_in(fx, cookie, "en-US,en;q=0.9", "/?language=all");
	assert_status(&reply, 200);
	assert_lacks(last_call(fx, "browse")->body, "languages");
	assert_has(reply.body, "These titles are in every language.");
	assert_has(reply.body, "<a href=\"/?kind=movie&amp;list=popular\">Show only my languages</a>");
	assert_has(reply.body, "href=\"/?kind=movie&amp;list=top_rated&amp;language=all\"");
	assert_has(reply.body, "href=\"/?kind=series&amp;language=all\"");
	assert_has(reply.body, "href=\"/?kind=movie&amp;list=popular&amp;page=2&amp;language=all\">More</a>");
	axis_test_reply_clear(&reply);
	/* Anything but "all" is no choice. */
	reply = home_in(fx, cookie, "en", "/?language=fr");
	assert_status(&reply, 200);
	assert_has(last_call(fx, "browse")->body, "\"languages\":[\"en\"]");
	axis_test_reply_clear(&reply);

	/* Hostile headers send nothing: "*", junk, weights of nothing, a control
	 * character that a client could still send, an oversized value. */
	for (i = 0; i < 600; i++)
		g_string_append(long_header, ",en");
	{
		const gchar *const hostile[] = { "*", "*;q=0", "en;q=0", "123, a, abcdefghijkl", "en_US", "\xc3\xa9n",
			"zh-", long_header->str, NULL };

		for (i = 0; hostile[i] != NULL; i++) {
			reply = home_in(fx, cookie, hostile[i], "/");
			assert_status(&reply, 200);
			assert_lacks(last_call(fx, "browse")->body, "languages");
			assert_lacks(reply.body, "Show every language");
			axis_test_reply_clear(&reply);
		}
	}
	/* At most five, each of two or three lower-case letters, each once. */
	reply = home_in(fx, cookie, "EN-gb, fr-CA;q=0.9, de, es, it, pt, ru, EN;q=0.1, zh-Hant-TW", "/");
	assert_status(&reply, 200);
	assert_has(last_call(fx, "browse")->body, "\"languages\":[\"en\",\"de\",\"es\",\"it\",\"pt\"]");
	axis_test_reply_clear(&reply);
	reply = home_in(fx, cookie, "zh-Hant-TW", "/");
	assert_status(&reply, 200);
	assert_has(last_call(fx, "browse")->body, "\"languages\":[\"zh\"]");
	axis_test_reply_clear(&reply);

	/* A list that the filter leaves empty says so and offers every language. */
	script(fx, "browse", 200, "{\"titles\":[],\"page\":1,\"more\":false}");
	reply = home_in(fx, cookie, "en", "/");
	assert_status(&reply, 200);
	assert_has(reply.body, "This list holds no title in the languages your browser asks for.");
	assert_has(reply.body, "href=\"/?kind=movie&amp;list=popular&amp;language=all\">Show every language</a>");
	axis_test_reply_clear(&reply);
	reply = home_in(fx, cookie, NULL, "/");
	assert_has(reply.body, "This list holds nothing at the moment.");
	axis_test_reply_clear(&reply);

	/* Nothing of the header is logged, and no other call carries it. */
	reply = home_in(fx, cookie, "qz-Lanternorchard, en;q=0.4", "/");
	axis_test_reply_clear(&reply);
	assert_lacks(log_text->str, "Lanternorchard");
	for (i = 0; i < fx->calls->len; i++) {
		const Call *call = g_ptr_array_index(fx->calls, i);

		assert_lacks(call->body, "Lanternorchard");
		assert_lacks(call->headers, "Lanternorchard");
		assert_lacks(call->headers, "Accept-Language");
		if (strstr(call->body, "languages") != NULL)
			g_assert_cmpstr(call->op, ==, "browse");
	}
}

/* Spec (portal): Headers -- every answer carries the engine interface's
 * content security policy and security headers (the list both take from
 * web/axis-web-headers.c), and a page refers to no address but the portal's
 * own. */
static void
test_headers(Fixture *fx, gconstpointer data)
{
	static const gchar *const paths[] = {
		"/", "/search", "/search?q=lantern", "/title/7", "/title/3", "/requests", "/login", "/art/3", "/title/99",
		"/nothing-here", "/static/portal.css", "/admin/users", NULL
	};
	static const gchar png[] = "\x89PNG\r\n\x1a\nzz-a-made-up-picture";
	g_autofree gchar *cookie = login_robin(fx);
	g_autofree gchar *csrf = csrf_of(fx, cookie);
	g_autofree gchar *form = g_strdup_printf("_csrf=%s&kind=movie", csrf);
	const gchar *const *names = axis_web_security_header_names();
	Answer *poster = g_new0(Answer, 1);
	AxisTestReply reply;
	guint i;

	g_assert_cmpuint(g_strv_length((gchar **)names), ==, 4);
	poster->status = 200;
	poster->type = g_strdup("image/png");
	poster->body = g_memdup2(png, sizeof(png));
	poster->length = sizeof(png) - 1;
	g_hash_table_replace(fx->script, g_strdup("art"), poster);

	for (i = 0; paths[i] != NULL; i++) {
		reply = get(fx, paths[i], cookie);
		assert_headers(&reply);
		/* (M5) The visit came over HTTPS: the browser is told to keep to it. */
		if (g_strcmp0(axis_test_reply_header(&reply, "Strict-Transport-Security"), AXIS_PORTAL_HSTS) != 0)
			g_error("%s has no Strict-Transport-Security", paths[i]);
		if (g_str_has_prefix(reply.body, "<!DOCTYPE html>"))
			assert_own_addresses(reply.body, NULL);
		if (strcmp(paths[i], "/art/3") == 0) {
			assert_status(&reply, 200);
			g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Type"), ==, "image/png");
			g_assert_cmpstr(axis_test_reply_header(&reply, "Cache-Control"), ==, "private, max-age=600");
		} else if (strcmp(paths[i], "/static/portal.css") == 0) {
			assert_status(&reply, 200);
			g_assert_true(g_str_has_prefix(axis_test_reply_header(&reply, "Content-Type"), "text/css"));
		} else {
			g_assert_cmpstr(axis_test_reply_header(&reply, "Cache-Control"), ==, "no-store");
		}
		axis_test_reply_clear(&reply);
	}
	/* A redirect, a refusal, a post that was answered, a method that is
	 * not taken. */
	reply = get(fx, "/requests", NULL);
	assert_status(&reply, 303);
	assert_headers(&reply);
	axis_test_reply_clear(&reply);
	reply = post(fx, "/title/3/request", cookie, "kind=movie");
	assert_status(&reply, 403);
	assert_headers(&reply);
	axis_test_reply_clear(&reply);
	/* (A post that was answered is a redirect to a page, which has them
	 * too.) */
	reply = post(fx, "/title/3/request", cookie, form);
	assert_status(&reply, 303);
	assert_headers(&reply);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Strict-Transport-Security"), ==, AXIS_PORTAL_HSTS);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/title/3");
	axis_test_reply_clear(&reply);
	reply = get(fx, "/title/3", cookie);
	assert_status(&reply, 200);
	assert_headers(&reply);
	assert_has(reply.body, "Your request is made");
	assert_own_addresses(reply.body, NULL);
	axis_test_reply_clear(&reply);
	reply = send_from(fx, "DELETE", "/requests", cookie, NULL, NULL, NULL);
	assert_status(&reply, 405);
	assert_headers(&reply);
	axis_test_reply_clear(&reply);
	/* (M6) The portal's policy is its own, narrower than the engine's: no
	 * script from anywhere, nothing but its stylesheet and its pictures. */
	g_assert_cmpstr(AXIS_PORTAL_CSP, !=, AXIS_WEB_CSP);
	assert_has(AXIS_PORTAL_CSP, "default-src 'none'");
	assert_lacks(AXIS_PORTAL_CSP, "script-src");
	/* (M15) The refusals by the limits (a body too large) and the
	 * portal's own (a body that is not a form) carry them too; a refusal
	 * for too many searches, over plain HTTP and a daemon that is away are
	 * asserted where they are tried. */
	{
		g_autofree gchar *large = g_strnfill(65 * 1024, 'a');

		reply = post(fx, "/title/3/request", cookie, large);
		assert_status(&reply, 413);
		assert_headers(&reply);
		axis_test_reply_clear(&reply);
		g_assert_cmpuint(post_typed(fx, "/title/3/request", cookie, "application/json", "{}"), ==, 415);
	}

	/* What is served as a picture is one: an answer of the daemon that is
	 * not, is not served. */
	g_free(poster->body);
	poster->body = g_strdup("<html><script>zz</script></html>");
	poster->length = strlen(poster->body);
	reply = get(fx, "/art/4", cookie);
	assert_status(&reply, 404);
	assert_lacks(reply.body, "zz</script>");
	axis_test_reply_clear(&reply);
	/* The poster that was served is kept, up to the fixed size, and given
	 * again to the person the daemon knew a moment ago without asking. */
	g_assert_cmpuint(axis_portal_app_get_poster_bytes(fx->app), ==, sizeof(png) - 1);
	i = asked(fx, "art");
	reply = get(fx, "/art/3", cookie);
	assert_status(&reply, 200);
	g_assert_cmpuint(reply.length, ==, sizeof(png) - 1);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(asked(fx, "art"), ==, i);
	/* Not to someone the daemon does not know: it is asked who that is. */
	{
		g_autofree gchar *stranger = fill43("zzProofNobody");
		g_autofree gchar *other = sealed(fx, stranger);

		reply = get(fx, "/art/3", other);
		assert_status(&reply, 303);
		g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/login");
		axis_test_reply_clear(&reply);
	}
}

/* Spec (portal): A title's state and the form -- a series that is partly
 * available shows its state and each season's, offers only the seasons that
 * can be requested, and says what is left of the quota for seasons. */
static void
test_state_and_form(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *cookie = login_robin(fx);
	g_autofree gchar *sam = sealed(fx, fx->sam);
	g_autofree gchar *csrf = NULL;
	g_autofree gchar *form = NULL;
	AxisTestReply reply;
	const Call *call;

	reply = get(fx, "/title/7", cookie);
	assert_status(&reply, 200);
	assert_has(reply.body, "Harbour of Glass");
	assert_has(reply.body, "Partly in the library");
	assert_has(reply.body, "Asked by sam");
	assert_has(reply.body, "In the library");
	assert_has(reply.body, "Requested");
	assert_has(reply.body, "Declined");
	/* Boxes for the seasons that can be asked for (0, 3 and 4), and for no
	 * other. */
	assert_has(reply.body, "name=\"season\" value=\"0\"");
	assert_has(reply.body, "name=\"season\" value=\"3\"");
	assert_has(reply.body, "name=\"season\" value=\"4\"");
	assert_lacks(reply.body, "name=\"season\" value=\"1\"");
	assert_lacks(reply.body, "name=\"season\" value=\"2\"");
	assert_has(reply.body, "value=\"all\"");
	assert_has(reply.body, "value=\"first\"");
	assert_has(reply.body, "value=\"latest\"");
	assert_has(reply.body, "value=\"picked\"");
	assert_has(reply.body, "You can ask for 7 more of 10 seasons");
	assert_has(reply.body, "Seasons: 7 of 10 left");
	assert_has(reply.body, "action=\"/title/7/request\"");
	csrf = hidden_value(reply.body, "_csrf");
	axis_test_reply_clear(&reply);

	/* The picked seasons go to the daemon as a list of numbers, with the
	 * person's proof and nothing else of the form. */
	form = g_strdup_printf("_csrf=%s&kind=series&what=picked&season=3&season=0", csrf);
	script(fx, "request", 200, "{\"outcome\":\"made\",\"left_out\":[{\"season\":1,\"why\":\"available\"}],"
		"\"followed\":0,\"movies\":{\"limit\":5,\"left\":3,\"window_ends\":1900000000},"
		"\"seasons\":{\"limit\":10,\"left\":5,\"window_ends\":1900000000}}");
	reply = post(fx, "/title/7/request", cookie, form);
	assert_status(&reply, 303);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/title/7");
	axis_test_reply_clear(&reply);
	/* The title's page says what the daemon answered, and what is left is
	 * what that answer said. */
	reply = get(fx, "/title/7", cookie);
	assert_status(&reply, 200);
	assert_has(reply.body, "Your request is made");
	assert_has(reply.body, "Left out, because in the library already: season 1");
	assert_has(reply.body, "Seasons: 5 of 10 left");
	axis_test_reply_clear(&reply);
	call = last_call(fx, "request");
	g_assert_nonnull(call);
	g_assert_true(call->valid);
	assert_has(call->body, "\"id\":7,\"kind\":\"series\",\"seasons\":[3,0]");
	assert_lacks(call->body, "_csrf");
	assert_lacks(call->body, csrf);

	/* A form that chooses nothing, an episode, a folder: refused here. */
	{
		static const gchar *const refused[] = {
			"kind=series", "kind=series&what=picked", "kind=series&what=episode&season=1",
			"kind=series&what=picked&season=1&season=1", "kind=series&what=all&folder=%2Fmedia",
			"kind=series&what=all&profile=4", "kind=movie&what=all", "kind=game", "kind=series&what=all&user=sam",
			"kind=series&what=all&note=please", NULL
		};
		guint before = asked(fx, "request");
		guint i;

		for (i = 0; refused[i] != NULL; i++) {
			g_autofree gchar *bad = g_strdup_printf("_csrf=%s&%s", csrf, refused[i]);

			reply = post(fx, "/title/7/request", cookie, bad);
			assert_status(&reply, 400);
			axis_test_reply_clear(&reply);
		}
		g_assert_cmpuint(asked(fx, "request"), ==, before);
	}

	/* A person whose limit for a kind is none is offered nothing of it. */
	reply = get(fx, "/title/7", sam);
	assert_status(&reply, 200);
	assert_has(reply.body, "You cannot ask for series");
	assert_lacks(reply.body, "name=\"season\"");
	assert_lacks(reply.body, "<form class=\"ask\"");
	axis_test_reply_clear(&reply);

	/* A movie: one button, and what is left of movies. */
	reply = get(fx, "/title/3", cookie);
	assert_status(&reply, 200);
	assert_has(reply.body, "Request this movie");
	assert_has(reply.body, "<img class=\"poster\" src=\"/art/3\"");
	axis_test_reply_clear(&reply);
}

/* Spec (portal): Provider text -- an overview with markup and a quotation
 * mark is shown as text, wherever it is put. */
static void
test_provider_text(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *cookie = login_robin(fx);
	AxisTestReply reply;

#define EVIL_NAME "Harbour\\\" onmouseover=\\\"zz<img src=x onerror=zz>"
	script(fx, "title", 200, "{\"title\":{\"id\":7,\"kind\":\"movie\",\"name\":\"" EVIL_NAME "\",\"year\":2020,"
		"\"overview\":\"<script>alert('zz')</script> \\\"quoted\\\" & more\",\"has_poster\":true,\"state\":\"open\"}}");
	reply = get(fx, "/title/7", cookie);
	assert_status(&reply, 200);
	assert_lacks(reply.body, "<script>");
	assert_lacks(reply.body, "onerror=zz>");
	assert_lacks(reply.body, "\" onmouseover=\"");
	assert_has(reply.body, "&lt;script&gt;alert(&#39;zz&#39;)&lt;/script&gt; &quot;quoted&quot; &amp; more");
	/* In an attribute too (the picture's alternative text). */
	assert_has(reply.body, "alt=\"Harbour&quot; onmouseover=&quot;zz&lt;img src=x onerror=zz&gt;\"");
	axis_test_reply_clear(&reply);

	/* In a list, and what was typed into the search box. */
	script(fx, "search", 200, "{\"titles\":[{\"id\":7,\"kind\":\"movie\",\"name\":\"" EVIL_NAME "\",\"year\":2020,"
		"\"overview\":\"x\",\"has_poster\":false,\"state\":\"open\"}],\"page\":1,\"more\":true,\"stale\":false}");
	reply = get(fx, "/search?q=%22%3E%3Cscript%3Ezz%3C%2Fscript%3E", cookie);
	assert_status(&reply, 200);
	assert_lacks(reply.body, "<script>");
	assert_lacks(reply.body, "onerror=zz>");
	assert_has(reply.body, "value=\"&quot;&gt;&lt;script&gt;zz&lt;/script&gt;\"");
	/* The link to more results carries the query escaped twice over: for
	 * the address, then for the page. */
	assert_has(reply.body, "href=\"/search?q=%22%3E%3Cscript%3Ezz%3C%2Fscript%3E&amp;kind=any&amp;page=2\"");
	axis_test_reply_clear(&reply);

	/* A reason an administrator wrote, on My requests. */
	script(fx, "requests", 200, "{\"requests\":[{\"id\":\"reqAAAAAAAAAAAAAAAAAAA\",\"title\":3,\"kind\":\"movie\","
		"\"name\":\"<b>bold</b>\",\"year\":2019,\"seasons\":[],\"state\":\"declined\","
		"\"reason\":\"<a href=\\\"https://evil.example.net/\\\">no</a>\",\"mine\":\"followed\","
		"\"asked_at\":1800000000,\"changed_at\":1800000000}],\"page\":1,\"more\":false}");
	reply = get(fx, "/requests", cookie);
	assert_status(&reply, 200);
	assert_lacks(reply.body, "<b>bold</b>");
	assert_lacks(reply.body, "<a href=\"https://evil");
	assert_has(reply.body, "&lt;a href=&quot;https://evil.example.net/&quot;&gt;no&lt;/a&gt;");
	assert_has(reply.body, "you follow this request");
	/* A follower cannot withdraw: no form is offered. */
	assert_lacks(reply.body, "/withdraw");
	axis_test_reply_clear(&reply);

	/* A name that is not an account's is no answer at all: the page is the
	 * plain one. */
	script(fx, "title", 200, "{\"title\":{\"id\":7,\"kind\":\"movie\",\"name\":\"x\",\"year\":2020,\"overview\":\"x\","
		"\"has_poster\":true,\"state\":\"requested\",\"asked_by\":\"<script>zz</script>\"}}");
	reply = get(fx, "/title/7", cookie);
	assert_status(&reply, 503);
	assert_lacks(reply.body, "zz");
	axis_test_reply_clear(&reply);
	/* Nor is a title that is not the one asked for. */
	script(fx, "title", 200, "{\"title\":" TITLE_MOVIE "}");
	reply = get(fx, "/title/7", cookie);
	assert_status(&reply, 503);
	axis_test_reply_clear(&reply);
}

/* Spec (portal): A failure in plain words -- a request that failed because
 * a download failed says so on "My requests". */
static void
test_failure_words(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *cookie = login_robin(fx);
	AxisTestReply reply;

	script(fx, "requests", 200, "{\"requests\":["
		"{\"id\":\"reqAAAAAAAAAAAAAAAAAAA\",\"title\":3,\"kind\":\"movie\",\"name\":\"The Lantern Orchard\","
		"\"year\":2019,\"seasons\":[],\"state\":\"failed\",\"cause\":\"download_failed\",\"mine\":\"made\","
		"\"asked_at\":1800000000,\"changed_at\":1800000000},"
		"{\"id\":\"reqBBBBBBBBBBBBBBBBBBB\",\"title\":7,\"kind\":\"series\",\"name\":\"Harbour of Glass\","
		"\"year\":2020,\"seasons\":[1,2],\"state\":\"partly_available\",\"have\":5,\"of\":16,\"mine\":\"made\","
		"\"asked_at\":1800000000,\"changed_at\":1800000000},"
		"{\"id\":\"reqCCCCCCCCCCCCCCCCCCC\",\"title\":9,\"kind\":\"movie\",\"name\":\"Saltmarsh Ledger\","
		"\"year\":2015,\"seasons\":[],\"state\":\"waiting\",\"mine\":\"made\","
		"\"asked_at\":1800000000,\"changed_at\":1800000000}],\"page\":1,\"more\":true}");
	reply = get(fx, "/requests", cookie);
	assert_status(&reply, 200);
	assert_has(reply.body, "A download failed. Axis is looking again.");
	assert_has(reply.body, "5 of 16 episodes");
	assert_has(reply.body, "TV, seasons 1 and 2");
	assert_has(reply.body, "Waiting for approval");
	/* Only the waiting one can be withdrawn. */
	assert_has(reply.body, "action=\"/requests/reqCCCCCCCCCCCCCCCCCCC/withdraw\"");
	assert_lacks(reply.body, "action=\"/requests/reqAAAAAAAAAAAAAAAAAAA/withdraw\"");
	assert_has(reply.body, "href=\"/requests?page=2\"");
	axis_test_reply_clear(&reply);
	g_assert_cmpstr(axis_portal_view_cause_words(AXIS_PORTAL_CAUSE_DOWNLOAD_FAILED), ==,
		"A download failed. Axis is looking again.");
}

/* A page that says something went wrong links back to the page of the
 * portal the browser came from, and only to one: never a redirect. */
static void
test_way_back(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *cookie = login_robin(fx);
	g_autofree gchar *base = g_strdup_printf("https://127.0.0.1:%u", (guint)fx->port);
	g_autofree gchar *good = g_strconcat(base, "/search?q=tide&kind=movie", NULL);
	g_autofree gchar *angle = g_strconcat(base, "/search?q=\"><b>bold</b>", NULL);
	g_autofree gchar *to_itself = g_strconcat(base, "/title/99", NULL);
	g_autofree gchar *other_port = g_strdup_printf("https://127.0.0.1:%u/search?q=tide", (guint)fx->port + 1);
	g_autofree gchar *with_user = g_strdup_printf("https://robin@127.0.0.1:%u/search?q=tide", (guint)fx->port);
	g_autofree gchar *plain = g_strdup_printf("http://127.0.0.1:%u/search?q=tide", (guint)fx->port);
	const gchar *const refused[] = {
		"https://other.example.net/search?q=tide", other_port, with_user, plain, "not an address",
		"https://127.0.0.1", NULL
	};
	AxisTestReply reply;
	guint i;

	/* A good one: the link, escaped; the status is the page's own. */
	{
		const gchar *const more[] = { "Referer", good, NULL };

		reply = send_from(fx, "GET", "/no-such-page", cookie, NULL, NULL, more);
		assert_status(&reply, 404);
		assert_has(reply.body, "There is no page at this address.");
		assert_has(reply.body, "<a class=\"go\" href=\"/search?q=tide&amp;kind=movie\">Back to the page you came "
			"from</a>");
		g_assert_null(axis_test_reply_header(&reply, "Location"));
		axis_test_reply_clear(&reply);
		/* Without a session too. */
		reply = send_from(fx, "GET", "/no-such-page", NULL, NULL, NULL, more);
		assert_status(&reply, 404);
		assert_has(reply.body, "Back to the page you came from");
		axis_test_reply_clear(&reply);
	}
	/* A page answered once the daemon has answered has it too. */
	{
		const gchar *const more[] = { "Referer", good, NULL };

		script(fx, "title", 404, "{\"error\":\"not-found\",\"message\":\"there is no such thing\"}");
		reply = send_from(fx, "GET", "/title/99", cookie, NULL, NULL, more);
		assert_status(&reply, 404);
		assert_has(reply.body, "There is no such title or request.");
		assert_has(reply.body, "href=\"/search?q=tide&amp;kind=movie\">Back to the page you came from</a>");
		axis_test_reply_clear(&reply);
		g_hash_table_remove_all(fx->script);
	}
	/* What it holds is escaped, or it is not offered. */
	{
		const gchar *const more[] = { "Referer", angle, NULL };

		reply = send_from(fx, "GET", "/no-such-page", cookie, NULL, NULL, more);
		assert_status(&reply, 404);
		assert_lacks(reply.body, "<b>bold");
		axis_test_reply_clear(&reply);
	}
	/* Foreign, malformed, or the page asked for itself: no link. */
	for (i = 0; refused[i] != NULL; i++) {
		const gchar *const more[] = { "Referer", refused[i], NULL };

		reply = send_from(fx, "GET", "/no-such-page", cookie, NULL, NULL, more);
		assert_status(&reply, 404);
		if (strstr(reply.body, "Back to the page you came from") != NULL)
			g_error("Referer %s is offered as the way back", refused[i]);
		axis_test_reply_clear(&reply);
	}
	{
		const gchar *const more[] = { "Referer", to_itself, NULL };

		script(fx, "title", 404, "{\"error\":\"not-found\",\"message\":\"there is no such thing\"}");
		reply = send_from(fx, "GET", "/title/99", cookie, NULL, NULL, more);
		assert_status(&reply, 404);
		assert_lacks(reply.body, "Back to the page you came from");
		axis_test_reply_clear(&reply);
		g_hash_table_remove_all(fx->script);
	}
	/* None at all. */
	reply = get(fx, "/no-such-page", cookie);
	assert_status(&reply, 404);
	assert_lacks(reply.body, "Back to the page you came from");
	assert_has(reply.body, "Go to the main page");
	axis_test_reply_clear(&reply);
}

/* Spec (portal): The engine's paths -- the portal answers a path it does
 * not serve with its own 404 and passes nothing on. */
static void
test_engine_paths(Fixture *fx, gconstpointer data)
{
	static const gchar *const paths[] = {
		"/admin/users", "/films", "/attention", "/api/v1/worker/claim", "/api/v1/portal/requests",
		"/api/v1/portal/hello", "/setup", "/static/axis.css", "/events", "/metrics", "/livez", "//login", "/login/",
		"/LOGIN", "/title/07", "/title/7/request/x", "/art/7.jpg", "/requests/all",
		"/requests/reqAAAAAAAAAAAAAAAAAAA/approve", "/title/7;x", "/title/7%20", "/login%3Fx", NULL
	};
	/* Paths that libsoup may answer itself before the portal sees them (an
	 * encoded slash, dot segments): whoever answers, it is not a page, and
	 * the daemon is not asked. */
	static const gchar *const odd[] = {
		"/title/7/../../admin/users", "/title/7%2F..%2Fadmin", "/%2e%2e/admin", "/static/..%2f..%2fadmin",
		"/title/7%00", NULL
	};
	g_autofree gchar *cookie = login_robin(fx);
	g_autofree gchar *csrf = csrf_of(fx, cookie);
	g_autofree gchar *form = g_strdup_printf("_csrf=%s", csrf);
	guint before = asked(fx, NULL);
	AxisTestReply reply;
	guint i;

	for (i = 0; paths[i] != NULL; i++) {
		reply = get(fx, paths[i], cookie);
		if (reply.status != 404)
			g_error("GET %s is answered %u", paths[i], reply.status);
		assert_has(reply.body, "There is no page at this address.");
		axis_test_reply_clear(&reply);
		reply = post(fx, paths[i], cookie, form);
		if (reply.status != 404)
			g_error("POST %s is answered %u", paths[i], reply.status);
		axis_test_reply_clear(&reply);
		/* Without a session too: a path that is not one is not one. */
		reply = get(fx, paths[i], NULL);
		if (reply.status != 404)
			g_error("GET %s without a session is answered %u", paths[i], reply.status);
		axis_test_reply_clear(&reply);
	}
	for (i = 0; odd[i] != NULL; i++) {
		reply = get(fx, odd[i], cookie);
		if (reply.status != 404 && reply.status != 400)
			g_error("GET %s is answered %u", odd[i], reply.status);
		assert_lacks(reply.body, "Harbour of Glass");
		axis_test_reply_clear(&reply);
		reply = post(fx, odd[i], cookie, form);
		if (reply.status != 404 && reply.status != 400)
			g_error("POST %s is answered %u", odd[i], reply.status);
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpuint(asked(fx, NULL), ==, before);

	/* An escape in a path is undone by libsoup before the portal sees it (a
	 * known limit): the path is then the route it spells, with every check
	 * of that route, and not a way around one. */
	reply = get(fx, "/title/7%2Frequest", cookie);
	assert_status(&reply, 405);
	axis_test_reply_clear(&reply);
	reply = post(fx, "/title/7%2Frequest", cookie, "kind=movie");
	assert_status(&reply, 403);
	axis_test_reply_clear(&reply);
	reply = post(fx, "/title/7%2Frequest", NULL, form);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	reply = get(fx, "/log%69n", NULL);
	assert_status(&reply, 200);
	assert_has(reply.body, "name=\"password\"");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(asked(fx, NULL), ==, before);
}

/* Spec (portal): Headers are not passed on -- no request to the daemon
 * carries a browser's Authorization, forwarding, Host or Cookie values, and
 * the daemon's address is the configured one. */
static void
test_headers_not_passed_on(Fixture *fx, gconstpointer data)
{
	static const gchar *const evil[] = {
		"Authorization", "Bearer zz-browser-token", "X-Evil", "zz-evil-header", "X-Forwarded-Host", "zz-evil.example.net",
		"X-Real-IP", "198.51.100.77", "Forwarded", "for=198.51.100.78;host=zz-evil", "Accept-Language", "zz-language",
		"Referer", "https://zz-evil.example.net/", "X-Original-URL", "/admin/users", "X-Rewrite-URL", "/admin/users",
		NULL
	};
	static const gchar *const allowed[] = {
		"Host", "Authorization", "Accept", "Content-Type", "Content-Length", "User-Agent", "Connection",
		"Accept-Encoding", NULL
	};
	g_autofree gchar *cookie = login_robin(fx);
	g_autofree gchar *with = g_strdup_printf("%s; zz_other=zz-cookie-value", cookie);
	g_autofree gchar *csrf = csrf_of(fx, cookie);
	g_autofree gchar *form = g_strdup_printf("_csrf=%s&kind=movie", csrf);
	g_autofree gchar *host = g_strdup_printf("Host: 127.0.0.1:%u\n", (guint)fx->daemon_port);
	g_autofree gchar *bearer = g_strdup_printf("Authorization: Bearer %s\n", fx->token);
	AxisTestReply reply;
	guint i;
	guint j;

	reply = send_from(fx, "GET", "/title/7?zz_query=zz-in-the-address", with, NULL, NULL, evil);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	reply = send_from(fx, "GET", "/search?q=lantern&zz_field=zz-extra", with, NULL, NULL, evil);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	reply = send_from(fx, "GET", "/?kind=series&list=zz-list", with, NULL, NULL, evil);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	reply = send_from(fx, "POST", "/title/3/request", with, form, NULL, evil);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	/* And the page its redirect leads to. */
	reply = send_from(fx, "GET", "/title/3", with, NULL, NULL, evil);
	assert_status(&reply, 200);
	assert_has(reply.body, "Your request is made");
	axis_test_reply_clear(&reply);

	g_assert_cmpuint(fx->calls->len, >, 8);
	for (i = 0; i < fx->calls->len; i++) {
		const Call *call = g_ptr_array_index(fx->calls, i);
		g_autofree gchar *line = g_strdup_printf("POST " AXIS_PORTAL_API_PREFIX "%s\n", call->op);
		g_auto(GStrv) lines = g_strsplit(call->headers, "\n", -1);
		AxisPortalOp op;

		/* One of the eleven, by POST, with no query; the portal's own token
		 * and the configured host. */
		g_assert_true(axis_portal_op_from_name(call->op, &op));
		g_assert_true(g_str_has_prefix(call->headers, line));
		assert_has(call->headers, host);
		assert_has(call->headers, bearer);
		assert_has(call->headers, "Content-Type: application/json\n");
		assert_lacks(call->headers, "zz-");
		assert_lacks(call->headers, "zz_");
		assert_lacks(call->headers, "198.51.100.7");
		assert_lacks(call->headers, OUTSIDE);
		assert_lacks(call->headers, "Cookie");
		assert_lacks(call->headers, "admin");
		for (j = 1; lines[j] != NULL && lines[j][0] != '\0'; j++) {
			g_autofree gchar *name = g_strndup(lines[j], strcspn(lines[j], ":"));

			if (!g_strv_contains(allowed, name))
				g_error("the daemon was sent the header %s", lines[j]);
		}
		/* The body: what the daemon's own reader takes whole, with nothing
		 * of the browser's but through the operation's members. */
		g_assert_true(call->valid);
		assert_lacks(call->body, "zz-");
		assert_lacks(call->body, "zz_");
		assert_lacks(call->body, csrf);
		assert_lacks(call->body, fx->token);
	}
	/* The client's address is in the body of a login only, and it is the
	 * one the trusted proxy reported. */
	assert_has(last_call(fx, "login")->body, "\"client_address\":\"" OUTSIDE "\"");
	/* A list the daemon did not name is not sent: the first it offers is. */
	assert_has(last_call(fx, "browse")->body, "\"list\":\"popular\",\"kind\":\"series\"");
}

/* ── Sessions, cookies and forms ────────────────────────────────── */

/* Spec (portal): The cookie -- after a login the session cookie has the
 * __Host- prefix, HttpOnly, Secure, SameSite=Lax and Path=/. */
static void
test_cookie(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *cookie = NULL;
	g_autofree gchar *line = NULL;
	g_autofree gchar *device = NULL;
	g_autofree gchar *form_line = NULL;
	g_autofree gchar *value = axis_portal_session_cookie(fx->token, fx->robin);
	g_autofree gchar *expected = g_strdup_printf("%s=%s; Path=/; Max-Age=2592000; HttpOnly; SameSite=Lax; Secure",
		AXIS_PORTAL_SESSION_COOKIE, value);
	AxisTestReply reply = login_from(fx, "robin", ROBIN_PASSWORD, NULL, NULL, &cookie);

	assert_status(&reply, 303);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/");
	line = set_cookie_line(&reply, AXIS_PORTAL_SESSION_COOKIE);
	g_assert_cmpstr(line, ==, expected);
	g_assert_true(g_str_has_prefix(line, "__Host-"));
	/* The value is the proof and its seal: a keyed hash under a key that
	 * only the portal's token gives, which is not the token itself. */
	g_assert_cmpuint(strlen(value), ==, AXIS_PORTAL_WIRE_SESSION_COOKIE_LEN);
	g_assert_true(g_str_has_prefix(value, fx->robin));
	assert_lacks(value, fx->token);
	/* The device value: kept by the browser, never sent to another site,
	 * and sealed by the portal for the username it was given with (after
	 * the security review, F1). */
	device = set_cookie_line(&reply, AXIS_PORTAL_DEVICE_COOKIE);
	{
		g_autofree gchar *sealed_value = axis_portal_device_cookie(fx->token, "robin", "zzdev1.robin-device-value");
		g_autofree gchar *for_sam = axis_portal_device_cookie(fx->token, "sam", "zzdev1.robin-device-value");
		g_autofree gchar *wanted = g_strdup_printf("%s=%s; Path=/; Max-Age=7776000; HttpOnly; SameSite=Strict; Secure",
			AXIS_PORTAL_DEVICE_COOKIE, sealed_value);

		g_assert_cmpstr(device, ==, wanted);
		g_assert_true(g_str_has_prefix(sealed_value, "zzdev1.robin-device-value."));
		g_assert_cmpstr(sealed_value, !=, for_sam);
		assert_lacks(sealed_value, fx->token);
	}
	/* The pre-login form's cookie is spent. */
	form_line = set_cookie_line(&reply, AXIS_PORTAL_FORM_COOKIE);
	g_assert_cmpstr(form_line, ==, AXIS_PORTAL_FORM_COOKIE "=; Path=/; Max-Age=0; HttpOnly; SameSite=Strict; Secure");
	g_assert_cmpuint(reply.length, ==, 0);
	axis_test_reply_clear(&reply);

	/* The form's own cookie: short-lived, Strict. */
	reply = get(fx, "/login", NULL);
	g_clear_pointer(&line, g_free);
	line = set_cookie_line(&reply, AXIS_PORTAL_FORM_COOKIE);
	g_assert_true(g_str_has_suffix(line, "; Path=/; Max-Age=1800; HttpOnly; SameSite=Strict; Secure"));
	axis_test_reply_clear(&reply);

	/* A device cookie the browser kept goes back to the daemon with its
	 * next login, as the device value the daemon gave, when this portal
	 * sealed it for the username typed (as a login reads it: "Robin" is
	 * robin).  One that is not in the form of one, one the portal did not
	 * seal (the bare device value, as a portal before the review set it),
	 * and one sealed for another name are not sent at all. */
	{
		g_autofree gchar *robins = robin_device(fx);
		g_autofree gchar *sams_value = axis_portal_device_cookie(fx->token, "sam", "zzdev1.robin-device-value");
		g_autofree gchar *other_token = fill43("zzAnotherPortalToken");
		g_autofree gchar *other_value = axis_portal_device_cookie(other_token, "robin", "zzdev1.robin-device-value");
		gchar *refused[4];
		guint i;

		reply = login_with_device(fx, "robin", ROBIN_PASSWORD, NULL, robins, NULL);
		assert_status(&reply, 303);
		axis_test_reply_clear(&reply);
		assert_has(last_call(fx, "login")->body, "\"device\":\"zzdev1.robin-device-value\"");
		assert_lacks(last_call(fx, "login")->body, strrchr(robins, '.'));
		g_assert_true(last_call(fx, "login")->valid);
		reply = login_with_device(fx, "Robin", ROBIN_PASSWORD, NULL, robins, NULL);
		axis_test_reply_clear(&reply);
		assert_has(last_call(fx, "login")->body, "\"device\":\"zzdev1.robin-device-value\"");

		refused[0] = g_strdup_printf("%s=\"zz device\"", AXIS_PORTAL_DEVICE_COOKIE);
		refused[1] = g_strdup_printf("%s=zzdev1.robin-device-value", AXIS_PORTAL_DEVICE_COOKIE);
		refused[2] = g_strdup_printf("%s=%s", AXIS_PORTAL_DEVICE_COOKIE, sams_value);
		refused[3] = g_strdup_printf("%s=%s", AXIS_PORTAL_DEVICE_COOKIE, other_value);
		for (i = 0; i < G_N_ELEMENTS(refused); i++) {
			reply = login_with_device(fx, "robin", ROBIN_PASSWORD, NULL, refused[i], NULL);
			assert_status(&reply, 303);
			axis_test_reply_clear(&reply);
			assert_lacks(last_call(fx, "login")->body, "device");
			g_free(refused[i]);
		}
	}
}

/* Spec (portal): A post without the token -- a logged-in person's post
 * without the CSRF token, with another session's token, or with an Origin
 * of another site is answered 403, and the daemon is not asked to make a
 * request. */
static void
test_post_without_token(Fixture *fx, gconstpointer data)
{
	static const gchar *const other_origin[] = { "Origin", "https://evil.example.net", NULL };
	static const gchar *const cross_site[] = { "Sec-Fetch-Site", "cross-site", NULL };
	static const gchar *const same_site[] = { "Sec-Fetch-Site", "same-site", NULL };
	static const gchar *const own_origin[] = {
		"Origin", "https://portal.example.net", "X-Forwarded-Host", "portal.example.net", "Sec-Fetch-Site",
		"same-origin", NULL
	};
	static const gchar *const posts[] = {
		"/title/3/request", "/requests/reqAAAAAAAAAAAAAAAAAAA/withdraw", "/logout", NULL
	};
	g_autofree gchar *cookie = login_robin(fx);
	g_autofree gchar *sam_cookie = sealed(fx, fx->sam);
	g_autofree gchar *csrf = csrf_of(fx, cookie);
	g_autofree gchar *sam_csrf = csrf_of(fx, sam_cookie);
	g_autofree gchar *good = g_strdup_printf("_csrf=%s&kind=movie", csrf);
	g_autofree gchar *anothers = g_strdup_printf("_csrf=%s&kind=movie", sam_csrf);
	g_autofree gchar *the_proof = g_strdup_printf("_csrf=%s&kind=movie", fx->robin);
	g_autofree gchar *twice = g_strdup_printf("_csrf=%s&_csrf=%s&kind=movie", csrf, csrf);
	AxisTestReply reply;
	guint before;
	guint i;

	g_assert_cmpstr(csrf, !=, sam_csrf);
	g_assert_cmpuint(strlen(csrf), ==, 43);
	before = asked(fx, NULL);

	for (i = 0; posts[i] != NULL; i++) {
		reply = post(fx, posts[i], cookie, "kind=movie");
		assert_status(&reply, 403);
		axis_test_reply_clear(&reply);
		reply = post(fx, posts[i], cookie, anothers);
		assert_status(&reply, 403);
		axis_test_reply_clear(&reply);
		/* The cookie's own value is not the token; nor is the token twice. */
		reply = post(fx, posts[i], cookie, the_proof);
		assert_status(&reply, 403);
		axis_test_reply_clear(&reply);
		reply = post(fx, posts[i], cookie, twice);
		assert_status(&reply, 403);
		axis_test_reply_clear(&reply);
		/* The right token, from another site. */
		reply = send_from(fx, "POST", posts[i], cookie, good, NULL, other_origin);
		assert_status(&reply, 403);
		axis_test_reply_clear(&reply);
		reply = send_from(fx, "POST", posts[i], cookie, good, NULL, cross_site);
		assert_status(&reply, 403);
		axis_test_reply_clear(&reply);
		reply = send_from(fx, "POST", posts[i], cookie, good, NULL, same_site);
		assert_status(&reply, 403);
		axis_test_reply_clear(&reply);
	}
	/* Found by the review of P3 (M4): a proxy that rewrites Host made every
	 * post "from another site" and nothing said why.  The log says what was
	 * compared. */
	assert_has(log_text->str, "refused a post from " OUTSIDE " as from another site: its Origin is evil.example.net "
		"and the host is 127.0.0.1:");
	assert_has(log_text->str, "a proxy that rewrites Host must send X-Forwarded-Host");
	assert_has(log_text->str, "the browser says Sec-Fetch-Site: cross-site");
	assert_has(log_text->str, "refused a request for ?");
	assert_has(log_text->str, "the browser says Sec-Fetch-Site: same-site");
	/* The token in the address is not the token (and a post has no query). */
	{
		g_autofree gchar *path = g_strdup_printf("/title/3/request?_csrf=%s", csrf);

		reply = post(fx, path, cookie, "kind=movie");
		assert_status(&reply, 400);
		axis_test_reply_clear(&reply);
	}
	/* A body that is not an urlencoded form is not read as one, whatever it
	 * holds: the token in JSON, in a multipart form, in plain text. */
	{
		g_autofree gchar *json = g_strdup_printf("{\"_csrf\":\"%s\",\"kind\":\"movie\"}", csrf);
		g_autofree gchar *multipart = g_strdup_printf("--zz\r\nContent-Disposition: form-data; name=\"_csrf\"\r\n\r\n%s"
			"\r\n--zz\r\nContent-Disposition: form-data; name=\"kind\"\r\n\r\nmovie\r\n--zz--\r\n", csrf);

		g_assert_cmpuint(post_typed(fx, "/title/3/request", cookie, "application/json", json), ==, 415);
		g_assert_cmpuint(post_typed(fx, "/title/3/request", cookie, "multipart/form-data; boundary=zz", multipart), ==,
			415);
		g_assert_cmpuint(post_typed(fx, "/title/3/request", cookie, "text/plain", good), ==, 415);
		g_assert_cmpuint(post_typed(fx, "/title/3/request", cookie, "application/x-www-form-urlencoded-not", good), ==,
			415);
	}
	g_assert_cmpuint(asked(fx, NULL), ==, before);

	/* With the token, from the portal's own pages: made, and the browser is
	 * sent to the title's page. */
	reply = send_from(fx, "POST", "/title/3/request", cookie, good, NULL, own_origin);
	assert_status(&reply, 303);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/title/3");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(asked(fx, "request"), ==, 1);

	/* The login form: without its token, with the token of another cookie,
	 * without its cookie. */
	{
		g_autofree gchar *first_cookie = NULL;
		g_autofree gchar *first_token = NULL;
		g_autofree gchar *second_cookie = NULL;
		g_autofree gchar *second_token = NULL;
		g_autofree gchar *form = NULL;
		guint logins = asked(fx, "login");

		reply = get(fx, "/login", NULL);
		first_cookie = set_cookie(&reply, AXIS_PORTAL_FORM_COOKIE);
		first_token = hidden_value(reply.body, "_csrf");
		axis_test_reply_clear(&reply);
		reply = get(fx, "/login", NULL);
		second_cookie = set_cookie(&reply, AXIS_PORTAL_FORM_COOKIE);
		second_token = hidden_value(reply.body, "_csrf");
		axis_test_reply_clear(&reply);
		g_assert_cmpstr(first_cookie, !=, second_cookie);
		g_assert_cmpstr(first_token, !=, second_token);
		/* The form's token is not the cookie's value, nor made from it
		 * alone: it needs a key only the portal has. */
		assert_lacks(first_cookie, first_token);

		reply = post(fx, "/login", first_cookie, "username=robin&password=" ROBIN_PASSWORD);
		assert_status(&reply, 403);
		axis_test_reply_clear(&reply);
		form = g_strdup_printf("_csrf=%s&username=robin&password=" ROBIN_PASSWORD, second_token);
		reply = post(fx, "/login", first_cookie, form);
		assert_status(&reply, 403);
		axis_test_reply_clear(&reply);
		reply = post(fx, "/login", NULL, form);
		assert_status(&reply, 403);
		axis_test_reply_clear(&reply);
		reply = send_from(fx, "POST", "/login", second_cookie, form, NULL, other_origin);
		assert_status(&reply, 403);
		axis_test_reply_clear(&reply);
		g_assert_cmpuint(asked(fx, "login"), ==, logins);
		/* A form the same cookie asked for again does not end the earlier
		 * one: its token still holds.  (The two tokens are the same only
		 * within one second, because a token has the second it was given
		 * in; comparing them failed whenever the second turned between.) */
		reply = get(fx, "/login", second_cookie);
		g_clear_pointer(&first_token, g_free);
		first_token = hidden_value(reply.body, "_csrf");
		g_assert_nonnull(first_token);
		axis_test_reply_clear(&reply);
		reply = post(fx, "/login", second_cookie, form);
		assert_status(&reply, 303);
		axis_test_reply_clear(&reply);
	}
}

/* Spec (portal): Nothing secret in an address -- no link, form action or
 * redirect a person walks through holds the proof, the CSRF token or the
 * portal's token; and no page holds the proof, the token or a device value
 * at all. */
static void
test_nothing_secret(Fixture *fx, gconstpointer data)
{
	static const gchar *const pages[] = {
		"/", "/?kind=series&list=trending", "/search", "/search?q=lantern&kind=movie", "/title/7", "/title/3",
		"/requests", "/requests?page=2", "/login", "/title/99", NULL
	};
	g_autofree gchar *cookie = NULL;
	g_autofree gchar *csrf = NULL;
	g_autofree gchar *form = NULL;
	const gchar *secrets[5];
	AxisTestReply reply = login_from(fx, "robin", ROBIN_PASSWORD, NULL, "/requests", &cookie);
	guint i;

	assert_status(&reply, 303);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/requests");
	axis_test_reply_clear(&reply);
	csrf = csrf_of(fx, cookie);
	secrets[0] = fx->robin;
	secrets[1] = fx->token;
	secrets[2] = csrf;
	secrets[3] = "zzdev1";
	secrets[4] = NULL;

	for (i = 0; pages[i] != NULL; i++) {
		reply = get(fx, pages[i], cookie);
		assert_own_addresses(reply.body, secrets);
		assert_lacks(reply.body, fx->robin);
		assert_lacks(reply.body, fx->token);
		assert_lacks(reply.body, "zzdev1");
		assert_lacks(reply.body, ROBIN_PASSWORD);
		/* The CSRF token: in hidden fields of forms, and nowhere else. */
		{
			g_autofree gchar *field = g_strdup_printf("name=\"_csrf\" value=\"%s\"", csrf);
			g_auto(GStrv) around = g_strsplit(reply.body, field, -1);
			g_autofree gchar *rest = g_strjoinv("", around);

			assert_lacks(rest, csrf);
		}
		g_assert_null(axis_test_reply_header(&reply, "Location"));
		axis_test_reply_clear(&reply);
	}
	/* The answers to posts (a redirect to a page of the portal that holds
	 * nothing but the title's number, and that page), and the redirect of
	 * a logout. */
	form = g_strdup_printf("_csrf=%s&kind=movie", csrf);
	reply = post(fx, "/title/3/request", cookie, form);
	assert_status(&reply, 303);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/title/3");
	axis_test_reply_clear(&reply);
	reply = get(fx, "/title/3", cookie);
	assert_status(&reply, 200);
	assert_has(reply.body, "Your request is made");
	assert_own_addresses(reply.body, secrets);
	assert_lacks(reply.body, fx->robin);
	axis_test_reply_clear(&reply);
	g_clear_pointer(&form, g_free);
	form = g_strdup_printf("_csrf=%s", csrf);
	reply = post(fx, "/requests/reqAAAAAAAAAAAAAAAAAAA/withdraw", cookie, form);
	assert_status(&reply, 303);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/requests");
	axis_test_reply_clear(&reply);
	reply = get(fx, "/requests", cookie);
	assert_status(&reply, 200);
	assert_has(reply.body, "The request is withdrawn.");
	assert_own_addresses(reply.body, secrets);
	axis_test_reply_clear(&reply);
	assert_has(last_call(fx, "withdraw")->body, "\"request\":\"reqAAAAAAAAAAAAAAAAAAA\"");
	reply = post(fx, "/logout", cookie, form);
	assert_status(&reply, 303);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/login");
	{
		g_autofree gchar *gone = set_cookie_line(&reply, AXIS_PORTAL_SESSION_COOKIE);

		g_assert_cmpstr(gone, ==, AXIS_PORTAL_SESSION_COOKIE "=; Path=/; Max-Age=0; HttpOnly; SameSite=Lax; Secure");
	}
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(asked(fx, "logout"), ==, 1);
	assert_has(last_call(fx, "logout")->body, fx->robin);
}

/* Spec (portal): A reload after a request -- a request post that the daemon
 * made is answered 303 to the title's page, which says once what the daemon
 * answered; the page loaded again is the plain one and asks for no request,
 * and another session never sees it.  The same for a withdrawal and My
 * requests.  A refusal still answers the post with its page.  What is kept
 * goes when the session ends and after its five minutes.  (Found by the
 * owner: a phone that had discarded the tab of the answer posted the request
 * again when the tab was opened, and the portal refused that post as from
 * another site, "Request refused", on a title already asked for.) */
static void
test_answer_after_redirect(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *cookie = login_robin(fx);
	g_autofree gchar *sam = sealed(fx, fx->sam);
	g_autofree gchar *csrf = csrf_of(fx, cookie);
	g_autofree gchar *form = g_strdup_printf("_csrf=%s&kind=movie", csrf);
	g_autofree gchar *series = g_strdup_printf("_csrf=%s&kind=series&what=all", csrf);
	g_autofree gchar *withdraw = g_strdup_printf("_csrf=%s", csrf);
	AxisTestReply reply;
	guint i;

	/* The answer to the post is no page. */
	reply = post(fx, "/title/3/request", cookie, form);
	assert_status(&reply, 303);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/title/3");
	g_assert_cmpuint(reply.length, ==, 0);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(asked(fx, "request"), ==, 1);
	g_assert_cmpuint(axis_portal_app_get_told_kept(fx->app), ==, 1);

	/* Another session's page of the same title says nothing of it. */
	reply = get(fx, "/title/3", sam);
	assert_status(&reply, 200);
	assert_has(reply.body, "The Lantern Orchard");
	assert_lacks(reply.body, "Your request is made");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_portal_app_get_told_kept(fx->app), ==, 1);

	/* The page the redirect leads to says it, and what is left as the
	 * answer said (2 movies; `whoami` says 3), once. */
	reply = get(fx, "/title/3", cookie);
	assert_status(&reply, 200);
	assert_has(reply.body, "Your request is made. It waits for the administrator.");
	assert_has(reply.body, "<a href=\"/requests\">My requests</a>");
	assert_has(reply.body, "Movies: 2 of 5 left");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_portal_app_get_told_kept(fx->app), ==, 0);
	for (i = 0; i < 2; i++) {
		reply = get(fx, "/title/3", cookie);
		assert_status(&reply, 200);
		assert_has(reply.body, "Request this movie");
		assert_lacks(reply.body, "Your request is made");
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpuint(asked(fx, "request"), ==, 1);

	/* Two titles: each page says what its own request answered. */
	reply = post(fx, "/title/3/request", cookie, form);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	script(fx, "request", 200, "{\"outcome\":\"followed\",\"left_out\":[],\"followed\":1,"
		"\"movies\":{\"limit\":5,\"left\":2,\"window_ends\":1900000000},"
		"\"seasons\":{\"limit\":10,\"left\":7,\"window_ends\":1900000000}}");
	reply = post(fx, "/title/7/request", cookie, series);
	assert_status(&reply, 303);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/title/7");
	axis_test_reply_clear(&reply);
	g_hash_table_remove(fx->script, "request");
	g_assert_cmpuint(axis_portal_app_get_told_kept(fx->app), ==, 2);
	reply = get(fx, "/title/7", cookie);
	assert_status(&reply, 200);
	assert_has(reply.body, "Someone asked for this already. You now follow that request.");
	assert_lacks(reply.body, "Your request is made");
	axis_test_reply_clear(&reply);
	reply = get(fx, "/title/3", cookie);
	assert_status(&reply, 200);
	assert_has(reply.body, "Your request is made");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_portal_app_get_told_kept(fx->app), ==, 0);

	/* A refusal answers the post with its page, and keeps nothing. */
	script(fx, "request", 409, "{\"error\":\"closed\",\"message\":\"x\"}");
	reply = post(fx, "/title/3/request", cookie, form);
	assert_status(&reply, 409);
	assert_has(reply.body, "This title is closed to requests.");
	g_assert_null(axis_test_reply_header(&reply, "Location"));
	axis_test_reply_clear(&reply);
	g_hash_table_remove(fx->script, "request");
	g_assert_cmpuint(axis_portal_app_get_told_kept(fx->app), ==, 0);

	/* A withdrawal: My requests says it, once, to this session only.  An
	 * address that looks like a marker says nothing. */
	reply = post(fx, "/requests/reqAAAAAAAAAAAAAAAAAAA/withdraw", cookie, withdraw);
	assert_status(&reply, 303);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/requests");
	g_assert_cmpuint(reply.length, ==, 0);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(asked(fx, "withdraw"), ==, 1);
	reply = get(fx, "/requests", sam);
	assert_status(&reply, 200);
	assert_lacks(reply.body, "The request is withdrawn.");
	axis_test_reply_clear(&reply);
	reply = get(fx, "/requests", cookie);
	assert_status(&reply, 200);
	assert_has(reply.body, "The request is withdrawn.");
	axis_test_reply_clear(&reply);
	reply = get(fx, "/requests", cookie);
	assert_status(&reply, 200);
	assert_lacks(reply.body, "The request is withdrawn.");
	axis_test_reply_clear(&reply);
	reply = get(fx, "/requests?done=withdrawn", cookie);
	assert_status(&reply, 200);
	assert_lacks(reply.body, "The request is withdrawn.");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(asked(fx, "withdraw"), ==, 1);

	/* Five minutes later it is gone. */
	reply = post(fx, "/title/3/request", cookie, form);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	axis_portal_app_set_time_offset(fx->app, (gint64)(AXIS_PORTAL_TOLD_SECONDS + 1) * G_USEC_PER_SEC);
	reply = get(fx, "/title/3", cookie);
	assert_status(&reply, 200);
	assert_lacks(reply.body, "Your request is made");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_portal_app_get_told_kept(fx->app), ==, 0);

	/* A logout drops what the session's posts answered.  (The stand-in
	 * still knows the proof: the page after it is the plain one because
	 * nothing was kept.) */
	reply = post(fx, "/title/3/request", cookie, form);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	reply = post(fx, "/requests/reqAAAAAAAAAAAAAAAAAAA/withdraw", cookie, withdraw);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_portal_app_get_told_kept(fx->app), ==, 2);
	reply = post(fx, "/logout", cookie, withdraw);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_portal_app_get_told_kept(fx->app), ==, 0);
	reply = get(fx, "/title/3", cookie);
	assert_status(&reply, 200);
	assert_lacks(reply.body, "Your request is made");
	axis_test_reply_clear(&reply);

	/* So does a session the daemon no longer knows. */
	reply = post(fx, "/title/3/request", cookie, form);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_portal_app_get_told_kept(fx->app), ==, 1);
	fx->robin_ended = TRUE;
	reply = get(fx, "/title/3", cookie);
	assert_status(&reply, 303);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/login?next=%2Ftitle%2F3");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_portal_app_get_told_kept(fx->app), ==, 0);
}

/* Spec (portal): An open redirect -- a `next` that is not a path of the
 * portal is ignored. */
static void
test_open_redirect(Fixture *fx, gconstpointer data)
{
	static const gchar *const ignored[] = {
		"https://evil.example.net/", "//evil.example.net/", "/\\evil.example.net", "http:evil.example.net",
		"/admin/users", "/login", "/logout", "/art/7", "/title/7/request", "/title/7#x", "/api/v1/portal/hello",
		"/static/portal.css", " /requests", "/requests\r\nSet-Cookie: zz=1", "javascript:alert(1)", "", NULL
	};
	static const gchar *const kept[] = { "/requests", "/title/7", "/search?q=lantern&kind=movie", "/?kind=series", NULL };
	guint i;

	/* (Each from an address of its own: an address has ten logins a minute.) */
	for (i = 0; ignored[i] != NULL; i++) {
		g_autofree gchar *from = g_strdup_printf("198.51.100.%u", 130 + i);
		AxisTestReply reply = login_from(fx, "robin", ROBIN_PASSWORD, from, ignored[i], NULL);

		assert_status(&reply, 303);
		if (g_strcmp0(axis_test_reply_header(&reply, "Location"), "/") != 0)
			g_error("next=%s sends to %s", ignored[i], axis_test_reply_header(&reply, "Location"));
		axis_test_reply_clear(&reply);
	}
	for (i = 0; kept[i] != NULL; i++) {
		g_autofree gchar *from = g_strdup_printf("198.51.100.%u", 160 + i);
		AxisTestReply reply = login_from(fx, "robin", ROBIN_PASSWORD, from, kept[i], NULL);

		assert_status(&reply, 303);
		g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, kept[i]);
		axis_test_reply_clear(&reply);
	}
	/* In the login page's own address too: an unsafe one is not put into
	 * the form. */
	{
		AxisTestReply reply = get(fx, "/login?next=https%3A%2F%2Fevil.example.net%2F", NULL);

		assert_status(&reply, 200);
		assert_lacks(reply.body, "evil.example.net");
		assert_lacks(reply.body, "name=\"next\"");
		axis_test_reply_clear(&reply);
		reply = get(fx, "/login?next=%2Ftitle%2F7", NULL);
		assert_has(reply.body, "name=\"next\" value=\"/title/7\"");
		axis_test_reply_clear(&reply);
	}
}

/* Spec (portal): Plain HTTP -- without the override no form is served, the
 * page says that the portal needs HTTPS, and a posted login is refused
 * before the daemon is asked.  And: Forwarded headers from elsewhere -- a
 * request that does not come from a listed trusted proxy has its
 * X-Forwarded-Proto and X-Forwarded-For ignored. */
static void
test_plain_http(Fixture *fx, gconstpointer data)
{
	static const gchar *const forwarded[] = {
		"X-Forwarded-Proto", "https", "X-Forwarded-For", OUTSIDE, "X-Forwarded-Host", "portal.example.net", NULL
	};
	g_autofree gchar *value = axis_portal_session_cookie(fx->token, fx->robin);
	g_autofree gchar *cookie = g_strdup_printf("%s=%s; %s=%s", AXIS_PORTAL_SESSION_COOKIE, value,
		AXIS_PORTAL_SESSION_COOKIE_PLAIN, value);
	AxisTestReply reply;

	reply = get(fx, "/login", NULL);
	assert_status(&reply, 403);
	assert_has(reply.body, "This portal answers over HTTPS only");
	assert_lacks(reply.body, "<form");
	assert_lacks(reply.body, "name=\"password\"");
	g_assert_null(axis_test_reply_header(&reply, "Set-Cookie"));
	/* (M15) The headers; (M5) no HSTS over plain http; (M12) the page
	 * tells a stranger nothing of the program's settings. */
	assert_headers(&reply);
	g_assert_null(axis_test_reply_header(&reply, "Strict-Transport-Security"));
	assert_lacks(reply.body, "AXIS_PORTAL");
	assert_lacks(reply.body, "proxy");
	axis_test_reply_clear(&reply);
	reply = post(fx, "/login", NULL, "username=robin&password=" ROBIN_PASSWORD);
	assert_status(&reply, 403);
	g_assert_null(axis_test_reply_header(&reply, "Set-Cookie"));
	axis_test_reply_clear(&reply);
	/* Nobody is trusted to say that it was https. */
	reply = send_from(fx, "GET", "/login", NULL, NULL, NULL, forwarded);
	assert_status(&reply, 403);
	axis_test_reply_clear(&reply);
	reply = send_from(fx, "POST", "/login", NULL, "username=robin&password=" ROBIN_PASSWORD, NULL, forwarded);
	assert_status(&reply, 403);
	axis_test_reply_clear(&reply);
	/* Nor is a page served to a session cookie that came over plain http. */
	reply = send_from(fx, "GET", "/requests", cookie, NULL, NULL, forwarded);
	assert_status(&reply, 403);
	axis_test_reply_clear(&reply);
	/* The stylesheet is nobody's secret. */
	reply = get(fx, AXIS_PORTAL_STYLE_PATH, NULL);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(asked(fx, NULL), ==, 0);
	/* The administrator's sentence is in the log, once (and, since P4, once
	 * the one about forwarding headers from an address that is not listed:
	 * /portal/session/proxy-not-listed). */
	g_assert_cmpuint(count_of(log_text->str, "refused a visit over plain http"), ==, 1);
	g_assert_cmpuint(count_of(log_text->str, "AXIS_PORTAL_TRUSTED_PROXIES"), ==, 2);
}

/* Spec (deployment): The proxy is listed -- a login that arrives through the
 * listed proxy over HTTPS is accepted, and the client the proxy names is the
 * one the portal throttles and tells the daemon of. */
static void
test_proxy_listed(Fixture *fx, gconstpointer data)
{
	gchar *cookie = NULL;
	AxisTestReply reply;
	guint refused = 0;
	guint i;

	reply = get(fx, "/login", NULL);
	assert_status(&reply, 200);
	assert_has(reply.body, "<form");
	assert_has(reply.body, "name=\"password\"");
	/* Whom the page is for, said where the password is typed; and no link
	 * out of the portal: it does not say where Axis is. */
	/* The stylesheet is named with a version, so that a browser that kept
	 * an older stylesheet does not use it for this page; and the mark has a
	 * size of its own without the stylesheet. */
	assert_has(reply.body, "href=\"" AXIS_PORTAL_STYLE_PATH "?v=");
	assert_has(reply.body, "<svg class=\"mark\" width=\"34\" height=\"34\"");
	/* The name leads to the main page before a login too. */
	assert_has(reply.body, "<a class=\"brand\" href=\"/\">");
	assert_has(reply.body, "This page is for people who ask for titles. Administrators log in at Axis itself, never "
		"here.");
	assert_lacks(reply.body, "href=\"http");
	assert_lacks(reply.body, "//");
	axis_test_reply_clear(&reply);
	reply = login_from(fx, "robin", ROBIN_PASSWORD, "198.51.100.30", NULL, &cookie);
	assert_status(&reply, 303);
	g_assert_nonnull(cookie);
	g_free(cookie);
	axis_test_reply_clear(&reply);
	assert_has(last_call(fx, "login")->body, "\"client_address\":\"198.51.100.30\"");
	assert_has(log_text->str, "login: robin from 198.51.100.30");

	/* The throttle is the forwarded client's, not the proxy's: one address
	 * that fails again and again is refused, and the next one is not. */
	for (i = 0; i < AXIS_PORTAL_LOGIN_FREE_FAILURES + 5; i++) {
		reply = login_from(fx, "robin", "a wrong password", "198.51.100.31", NULL, NULL);
		if (reply.status == 429)
			refused++;
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpuint(refused, >=, 4);
	cookie = NULL;
	reply = login_from(fx, "robin", ROBIN_PASSWORD, "198.51.100.32", NULL, &cookie);
	assert_status(&reply, 303);
	g_free(cookie);
	axis_test_reply_clear(&reply);
	assert_has(last_call(fx, "login")->body, "\"client_address\":\"198.51.100.32\"");
	assert_lacks(log_text->str, "an address that is not trusted");
	assert_lacks(log_text->str, "refused a visit over plain http");
}

/* Spec (deployment): The proxy is not listed -- the portal serves no login
 * form, says that it needs HTTPS, asks the daemon nothing, and its log says
 * once that forwarded headers came from an address that is not trusted,
 * with the address, which is what must be listed. */
static void
test_proxy_not_listed(Fixture *fx, gconstpointer data)
{
	static const gchar *const forwarded[] = {
		"X-Forwarded-Proto", "https", "X-Forwarded-For", OUTSIDE, "X-Forwarded-Host", "portal.example.org", NULL
	};
	AxisTestReply reply;
	guint i;

	/* A visit without such headers says nothing of them. */
	reply = get(fx, "/login", NULL);
	assert_status(&reply, 403);
	axis_test_reply_clear(&reply);
	assert_lacks(log_text->str, "an address that is not trusted");

	for (i = 0; i < 3; i++) {
		reply = send_from(fx, "GET", "/login", NULL, NULL, NULL, forwarded);
		assert_status(&reply, 403);
		assert_has(reply.body, "This portal answers over HTTPS only");
		assert_lacks(reply.body, "<form");
		assert_lacks(reply.body, "name=\"password\"");
		g_assert_null(axis_test_reply_header(&reply, "Set-Cookie"));
		axis_test_reply_clear(&reply);
		reply = send_from(fx, "POST", "/login", NULL, "username=robin&password=" ROBIN_PASSWORD, NULL, forwarded);
		assert_status(&reply, 403);
		g_assert_null(axis_test_reply_header(&reply, "Set-Cookie"));
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpuint(asked(fx, NULL), ==, 0);
	g_assert_cmpuint(count_of(log_text->str, "came from 127.0.0.1, an address that is not trusted, and were ignored"),
		==, 1);
	g_assert_cmpuint(count_of(log_text->str, "refused a visit over plain http"), ==, 1);
	/* Nothing a stranger sent is in the line: not the client it named, not
	 * the host. */
	assert_lacks(log_text->str, OUTSIDE);
	assert_lacks(log_text->str, "portal.example.org");
}

/* The test-only override: plain http is served, with cookies that are
 * neither Secure nor prefixed; and forwarding headers from someone who is
 * not a trusted proxy change nothing of who the client is. */
static void
test_insecure_override(Fixture *fx, gconstpointer data)
{
	static const gchar *const forwarded[] = {
		"X-Forwarded-Proto", "https", "X-Forwarded-For", OUTSIDE, "X-Forwarded-Host", "portal.example.net", NULL
	};
	g_autofree gchar *form_cookie = NULL;
	g_autofree gchar *token = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *line = NULL;
	g_autofree gchar *value = axis_portal_session_cookie(fx->token, fx->robin);
	g_autofree gchar *expected = g_strdup_printf("%s=%s; Path=/; Max-Age=2592000; HttpOnly; SameSite=Lax",
		AXIS_PORTAL_SESSION_COOKIE_PLAIN, value);
	AxisTestReply reply;

	reply = send_from(fx, "GET", "/login", NULL, NULL, NULL, forwarded);
	assert_status(&reply, 200);
	form_cookie = set_cookie(&reply, AXIS_PORTAL_FORM_COOKIE_PLAIN);
	token = hidden_value(reply.body, "_csrf");
	g_assert_nonnull(form_cookie);
	/* The secure names are not used: a browser would refuse them here. */
	g_assert_null(set_cookie_line(&reply, AXIS_PORTAL_FORM_COOKIE));
	axis_test_reply_clear(&reply);
	form = g_strdup_printf("_csrf=%s&username=robin&password=" ROBIN_PASSWORD, token);
	reply = send_from(fx, "POST", "/login", form_cookie, form, NULL, forwarded);
	assert_status(&reply, 303);
	line = set_cookie_line(&reply, AXIS_PORTAL_SESSION_COOKIE_PLAIN);
	g_assert_cmpstr(line, ==, expected);
	/* Plain http: no HSTS. */
	g_assert_null(axis_test_reply_header(&reply, "Strict-Transport-Security"));
	axis_test_reply_clear(&reply);
	/* The address the daemon is told is the peer's own, not the header's. */
	assert_has(last_call(fx, "login")->body, "\"client_address\":\"127.0.0.1\"");
	assert_lacks(last_call(fx, "login")->body, OUTSIDE);
	assert_has(log_text->str, "login: robin from 127.0.0.1");
}

/* ── Failures of the daemon ─────────────────────────────────────── */

/* Spec (portal): The daemon is away -- the pages say that requests are not
 * available now, with 503, and the portal keeps running.  A failure of the
 * daemon is a plain page, never its message. */
static void
test_daemon_away(Fixture *fx, gconstpointer data)
{
	static const gchar *const pages[] = { "/", "/search?q=lantern", "/title/7", "/requests", "/art/3", NULL };
	static const struct
	{
		guint        status;
		const gchar *body;
	} failures[] = {
		{ 500, "{\"error\":\"internal\",\"message\":\"zz-detail: relation meta_title does not exist\"}" },
		{ 503, "{\"error\":\"busy\",\"message\":\"zz-detail: the pool is exhausted\",\"wait\":5}" },
		{ 502, "<html><body>zz-detail: bad gateway from nginx</body></html>" },
		{ 200, "zz-detail: not json at all" },
		{ 200, "{\"zz-detail\":\"an answer of another shape\"}" },
		{ 200, "" },
		{ 401, "{\"error\":\"unauthorized\",\"message\":\"zz-detail: a portal token is required\"}" },
		{ 404, "{\"error\":\"not-found\",\"message\":\"zz-detail: there is no such operation\"}" },
		{ 422, "{\"error\":\"invalid\",\"message\":\"zz-detail: the body has a member twice\"}" },
		{ 409, "{\"error\":\"closed\",\"message\":\"zz-detail: closed by root\"}" },
		{ 429, "{\"error\":\"quota\",\"message\":\"zz-detail: 5 of 5 used by robin\",\"wait\":3600}" },
		{ 302, "{}" }
	};
	static const gchar *const ops[] = { "whoami", "hello", "browse", "search", "title", "requests", "request", NULL };
	g_autofree gchar *cookie = login_robin(fx);
	g_autofree gchar *csrf = csrf_of(fx, cookie);
	g_autofree gchar *form = g_strdup_printf("_csrf=%s&kind=movie", csrf);
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;
	guint i;
	guint j;
	guint k;

	/* Whatever the daemon says when it fails, the page says none of it. */
	for (i = 0; i < G_N_ELEMENTS(failures); i++) {
		for (j = 0; ops[j] != NULL; j++) {
			g_hash_table_remove_all(fx->script);
			script(fx, ops[j], failures[i].status, failures[i].body);
			/* What `whoami` said a moment ago is not what is asked about,
			 * and the session's own limits are not what is tested. */
			axis_portal_app_set_time_offset(fx->app, (gint64)(i * 100 + j + 1) * 70 * G_USEC_PER_SEC);
			for (k = 0; pages[k] != NULL; k++) {
				reply = get(fx, pages[k], cookie);
				assert_lacks(reply.body, "zz-detail");
				assert_lacks(reply.body, "meta_title");
				assert_lacks(reply.body, "nginx");
				g_assert_cmpuint(reply.status, !=, 500);
				axis_test_reply_clear(&reply);
			}
			reply = post(fx, "/title/3/request", cookie, form);
			assert_lacks(reply.body, "zz-detail");
			g_assert_cmpuint(reply.status, !=, 500);
			axis_test_reply_clear(&reply);
		}
	}
	g_hash_table_remove_all(fx->script);
	axis_portal_app_set_time_offset(fx->app, G_GINT64_CONSTANT(200000) * G_USEC_PER_SEC);

	/* A status and a plain page for each: not found, a limit with its time,
	 * a title that is closed. */
	script(fx, "title", 404, "{\"error\":\"not-found\",\"message\":\"there is no such thing\"}");
	reply = get(fx, "/title/99", cookie);
	assert_status(&reply, 404);
	assert_has(reply.body, "There is no such title or request.");
	axis_test_reply_clear(&reply);
	g_hash_table_remove_all(fx->script);
	script(fx, "request", 429, "{\"error\":\"portal-limit\",\"message\":\"x\",\"wait\":7200}");
	reply = post(fx, "/title/3/request", cookie, form);
	assert_status(&reply, 429);
	assert_has(reply.body, "The limit of requests for today is reached for everyone. Try again in 2 hours.");
	g_assert_cmpstr(axis_test_reply_header(&reply, "Retry-After"), ==, "7200");
	axis_test_reply_clear(&reply);
	script(fx, "request", 409, "{\"error\":\"closed\",\"message\":\"x\"}");
	reply = post(fx, "/title/3/request", cookie, form);
	assert_status(&reply, 409);
	assert_has(reply.body, "This title is closed to requests.");
	axis_test_reply_clear(&reply);
	g_hash_table_remove_all(fx->script);

	/* The daemon does not answer at all. */
	soup_server_disconnect(fx->daemon);
	axis_portal_app_set_time_offset(fx->app, G_GINT64_CONSTANT(300000) * G_USEC_PER_SEC);
	for (k = 0; pages[k] != NULL; k++) {
		reply = get(fx, pages[k], cookie);
		assert_status(&reply, 503);
		assert_has(reply.body, "Requests are not available at the moment.");
		g_assert_cmpstr(axis_test_reply_header(&reply, "Retry-After"), ==, "30");
		assert_headers(&reply);
		axis_test_reply_clear(&reply);
	}
	reply = post(fx, "/title/3/request", cookie, form);
	assert_status(&reply, 503);
	axis_test_reply_clear(&reply);
	{
		gchar *none = NULL;

		reply = login_from(fx, "robin", ROBIN_PASSWORD, NULL, NULL, &none);
		assert_status(&reply, 503);
		g_assert_null(none);
		g_assert_null(set_cookie_line(&reply, AXIS_PORTAL_SESSION_COOKIE));
		axis_test_reply_clear(&reply);
	}
	/* A logout that the daemon did not hear keeps the cookie: the person
	 * can try again, and is not told that the session has ended. */
	g_clear_pointer(&form, g_free);
	form = g_strdup_printf("_csrf=%s", csrf);
	reply = post(fx, "/logout", cookie, form);
	assert_status(&reply, 503);
	g_assert_null(axis_test_reply_header(&reply, "Set-Cookie"));
	axis_test_reply_clear(&reply);
	/* Each failure is in the log, without the token. */
	assert_has(log_text->str, "the daemon: it could not be reached");
	assert_lacks(log_text->str, fx->token);

	/* The portal kept running: its own pages are served, and when the
	 * daemon is back, so are the others. */
	reply = get(fx, "/login", NULL);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	if (!soup_server_listen_local(fx->daemon, fx->daemon_port, SOUP_SERVER_LISTEN_IPV4_ONLY, &error)) {
		/* (Another program took the port in the meantime: the test programs
		 * run side by side.  The rest needs the stand-in back on it.) */
		g_test_message("the stand-in could not listen on its port again: %s", error->message);
		return;
	}
	reply = get(fx, "/requests", cookie);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
}

/* A change at the daemon takes effect at once: a proof the daemon no longer
 * knows sends the person to /login at the next request, page or post, and
 * what `whoami` said is dropped. */
static void
test_session_ended(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *cookie = login_robin(fx);
	g_autofree gchar *csrf = csrf_of(fx, cookie);
	g_autofree gchar *form = g_strdup_printf("_csrf=%s&kind=movie", csrf);
	AxisTestReply reply;
	guint whoamis;

	reply = get(fx, "/title/7", cookie);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	/* `whoami` is kept for the header, and for 30 seconds only. */
	g_assert_cmpuint(axis_portal_app_get_who_kept(fx->app), ==, 1);
	whoamis = asked(fx, "whoami");
	reply = get(fx, "/title/3", cookie);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(asked(fx, "whoami"), ==, whoamis);
	axis_portal_app_set_time_offset(fx->app, G_GINT64_CONSTANT(31) * G_USEC_PER_SEC);
	reply = get(fx, "/title/3", cookie);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(asked(fx, "whoami"), ==, whoamis + 1);

	/* Disabled (or its password or role changed): the daemon answers 401
	 * for the proof.  The post that was open makes no request. */
	fx->robin_ended = TRUE;
	reply = post(fx, "/title/3/request", cookie, form);
	assert_status(&reply, 303);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/login");
	{
		g_autofree gchar *gone = set_cookie_line(&reply, AXIS_PORTAL_SESSION_COOKIE);

		g_assert_true(g_str_has_prefix(gone, AXIS_PORTAL_SESSION_COOKIE "=; Path=/; Max-Age=0;"));
	}
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_portal_app_get_who_kept(fx->app), ==, 0);
	reply = get(fx, "/title/3", cookie);
	assert_status(&reply, 303);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/login?next=%2Ftitle%2F3");
	axis_test_reply_clear(&reply);
	reply = get(fx, "/art/3", cookie);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	/* (The stand-in answered `request` with 401 as the daemon does: what is
	 * asserted of the portal is that it showed no page and kept nothing.) */
}

/* ── Limits ─────────────────────────────────────────────────────── */

/* Spec (portal): A flood of logins from one address -- of a hundred wrong
 * logins the daemon is asked for at most the free failures and one more,
 * and the others are answered 429 by the portal. */
static void
test_login_flood(Fixture *fx, gconstpointer data)
{
	guint refused = 0;
	guint failed = 0;
	guint minute;
	guint i;

	/* At once from one address: its share of the calls that logins share
	 * (after the security review, F1), and nothing more. */
	for (i = 0; i < 100; i++) {
		AxisTestReply reply = login_from(fx, "robin", "a wrong password", "198.51.100.20", NULL, NULL);

		if (reply.status == 429) {
			g_assert_nonnull(axis_test_reply_header(&reply, "Retry-After"));
			assert_has(reply.body, "There were too many logins from your address.");
			refused++;
		} else {
			assert_status(&reply, 401);
			assert_has(reply.body, "The username or password is incorrect.");
			failed++;
		}
		axis_test_reply_clear(&reply);
	}
	/* (The clock runs: a call of the share comes back after six seconds,
	 * far longer than the loop takes, but it may.) */
	g_assert_cmpuint(asked(fx, "login"), >=, AXIS_PORTAL_LOGINS_A_MINUTE_FROM_ADDRESS);
	g_assert_cmpuint(asked(fx, "login"), <=, AXIS_PORTAL_LOGINS_A_MINUTE_FROM_ADDRESS + 1);
	g_assert_cmpuint(failed, ==, asked(fx, "login"));
	g_assert_cmpuint(refused, ==, 100 - failed);
	assert_has(log_text->str, "login: refused 198.51.100.20, which sent 10 logins in a minute");

	/* Minute after minute: the free failures of the address and one more
	 * are asked about; then the address is in its delay, and refused
	 * before the daemon is asked, whatever its share. */
	for (minute = 1; minute <= 3 && asked(fx, "login") <= AXIS_PORTAL_LOGIN_FREE_FAILURES; minute++) {
		axis_portal_app_set_time_offset(fx->app, (gint64)minute * 61 * G_USEC_PER_SEC);
		for (i = 0; i < AXIS_PORTAL_LOGINS_A_MINUTE_FROM_ADDRESS && asked(fx, "login") <= AXIS_PORTAL_LOGIN_FREE_FAILURES;
		     i++) {
			AxisTestReply reply = login_from(fx, "robin", "a wrong password", "198.51.100.20", NULL, NULL);

			assert_status(&reply, 401);
			axis_test_reply_clear(&reply);
		}
	}
	g_assert_cmpuint(asked(fx, "login"), ==, AXIS_PORTAL_LOGIN_FREE_FAILURES + 1);
	for (i = 0; i < 5; i++) {
		AxisTestReply reply = login_from(fx, "robin", "a wrong password", "198.51.100.20", NULL, NULL);

		assert_status(&reply, 429);
		assert_has(reply.body, "There were too many failed logins.");
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpuint(asked(fx, "login"), ==, AXIS_PORTAL_LOGIN_FREE_FAILURES + 1);
	assert_has(log_text->str, "login: refused 198.51.100.20, which has too many failed logins");

	/* Even the right password, from that address; another address, and
	 * another /64, is asked about as before. */
	{
		gchar *cookie = NULL;
		guint before = asked(fx, "login");
		AxisTestReply reply = login_from(fx, "robin", ROBIN_PASSWORD, "198.51.100.20", NULL, &cookie);

		assert_status(&reply, 429);
		g_assert_null(cookie);
		axis_test_reply_clear(&reply);
		g_assert_cmpuint(asked(fx, "login"), ==, before);
		reply = login_from(fx, "robin", ROBIN_PASSWORD, "198.51.100.21", NULL, &cookie);
		assert_status(&reply, 303);
		g_free(cookie);
		axis_test_reply_clear(&reply);
	}
	/* An IPv6 address counts by its /64, for its share as for its failed
	 * logins. */
	for (i = 0; i < 40; i++) {
		g_autofree gchar *from = g_strdup_printf("2001:db8:7:7::%x", i + 1);
		AxisTestReply reply = login_from(fx, "robin", "a wrong password", from, NULL, NULL);

		axis_test_reply_clear(&reply);
	}
	{
		AxisTestReply reply = login_from(fx, "robin", ROBIN_PASSWORD, "2001:db8:7:7::ffff", NULL, NULL);

		assert_status(&reply, 429);
		axis_test_reply_clear(&reply);
		reply = login_from(fx, "robin", ROBIN_PASSWORD, "2001:db8:7:8::1", NULL, NULL);
		assert_status(&reply, 303);
		axis_test_reply_clear(&reply);
	}
	/* The delay ends. */
	axis_portal_app_set_time_offset(fx->app, 4 * 61 * G_USEC_PER_SEC + AXIS_PORTAL_THROTTLE_MAX_US + G_USEC_PER_SEC);
	{
		AxisTestReply reply = login_from(fx, "robin", ROBIN_PASSWORD, "198.51.100.20", NULL, NULL);

		assert_status(&reply, 303);
		axis_test_reply_clear(&reply);
	}
	/* Found by the review of P3 (M2): a login that worked forgets the
	 * address's failed ones, so that a mistake afterwards is not one more
	 * on top of a hundred. */
	for (i = 0; i < 2; i++) {
		AxisTestReply reply = login_from(fx, "robin", "a wrong password", "198.51.100.20", NULL, NULL);

		assert_status(&reply, 401);
		axis_test_reply_clear(&reply);
	}
	/* And the daemon's own limit (for a username that a stranger spent) is
	 * not a failure of the address: once the address's share comes back,
	 * the daemon is asked again, as often as the share allows, minute after
	 * minute.  Each of its answers took one of the share. */
	{
		guint before = asked(fx, "login");

		for (minute = 0; minute < 3; minute++) {
			axis_portal_app_set_time_offset(fx->app, (gint64)(minute + 5) * 61 * G_USEC_PER_SEC +
				AXIS_PORTAL_THROTTLE_MAX_US);
			for (i = 0; i < AXIS_PORTAL_LOGINS_A_MINUTE_FROM_ADDRESS + 5; i++) {
				AxisTestReply reply = login_from(fx, "zz-delayed", ROBIN_PASSWORD, "198.51.100.40", NULL, NULL);

				assert_status(&reply, 429);
				assert_has(reply.body, i < AXIS_PORTAL_LOGINS_A_MINUTE_FROM_ADDRESS ?
					"There were too many failed logins." : "There were too many logins from your address.");
				axis_test_reply_clear(&reply);
			}
		}
		g_assert_cmpuint(asked(fx, "login") - before, ==, 3 * AXIS_PORTAL_LOGINS_A_MINUTE_FROM_ADDRESS);
	}

	/* A stranger who presents session cookies that the portal sealed and
	 * the daemon does not know (a session that was logged out, say) is
	 * refused here too, after as many, and the daemon is no longer asked. */
	{
		guint before = asked(fx, NULL);
		guint sent = 0;

		for (i = 0; i < 60; i++) {
			g_autofree gchar *made_up = g_strdup_printf("zzNobody%02u", i);
			g_autofree gchar *proof = fill43(made_up);
			g_autofree gchar *cookie = sealed(fx, proof);
			AxisTestReply reply = send_from(fx, "GET", "/requests", cookie, NULL, "198.51.100.90", NULL);

			if (reply.status == 303)
				sent++;
			else
				assert_status(&reply, 429);
			axis_test_reply_clear(&reply);
		}
		g_assert_cmpuint(sent, <=, AXIS_PORTAL_PROOF_FREE_FAILURES + 1);
		g_assert_cmpuint(asked(fx, NULL) - before, <=, AXIS_PORTAL_PROOF_FREE_FAILURES + 1);
	}
}

/* Found by the review of P3 (S1): every cookie in the form of a session
 * cost one call to the daemon, so that strangers at many addresses could
 * spend the token's calls for everyone.  A cookie the portal did not seal is
 * none: it is sent to /login, goes, costs the daemon nothing and is counted
 * against nobody.  A cookie sealed under another token (the portal's token
 * was changed) is none either. */
static void
test_made_up_cookies(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *other_token = fill43("zzAnotherPortalToken");
	g_autofree gchar *under_other = axis_portal_session_cookie(other_token, fx->robin);
	g_autofree gchar *robin_value = axis_portal_session_cookie(fx->token, fx->robin);
	g_autofree gchar *wrong_seal = g_strdup(robin_value);
	g_autofree gchar *bare = g_strdup_printf("%s=%s", AXIS_PORTAL_SESSION_COOKIE, fx->robin);
	gchar *cookies[4];
	guint i;
	guint j;

	wrong_seal[strlen(wrong_seal) - 1] = wrong_seal[strlen(wrong_seal) - 1] == 'A' ? 'B' : 'A';
	cookies[0] = g_strdup(bare);
	cookies[1] = g_strdup_printf("%s=%s", AXIS_PORTAL_SESSION_COOKIE, under_other);
	cookies[2] = g_strdup_printf("%s=%s", AXIS_PORTAL_SESSION_COOKIE, wrong_seal);
	cookies[3] = g_strdup_printf("%s=%s.%s", AXIS_PORTAL_SESSION_COOKIE, fx->robin, fx->robin);
	g_assert_cmpstr(under_other, !=, robin_value);

	/* From one address, far more than the free failures of an address:
	 * none of them reaches the daemon, and the address is not delayed. */
	for (i = 0; i < 40; i++) {
		for (j = 0; j < G_N_ELEMENTS(cookies); j++) {
			AxisTestReply reply = send_from(fx, "GET", "/requests", cookies[j], NULL, "198.51.100.70", NULL);

			assert_status(&reply, 303);
			g_assert_true(g_str_has_prefix(axis_test_reply_header(&reply, "Location"), "/login"));
			/* The browser is told to drop it. */
			{
				g_autofree gchar *gone = set_cookie_line(&reply, AXIS_PORTAL_SESSION_COOKIE);

				g_assert_nonnull(gone);
				g_assert_true(g_str_has_prefix(gone, AXIS_PORTAL_SESSION_COOKIE "=; Path=/; Max-Age=0;"));
			}
			axis_test_reply_clear(&reply);
		}
	}
	g_assert_cmpuint(asked(fx, NULL), ==, 0);
	/* Nor does a logout with such a cookie end anything at the daemon. */
	{
		AxisTestReply reply = post(fx, "/logout", cookies[2], "_csrf=zz");

		assert_status(&reply, 303);
		axis_test_reply_clear(&reply);
		g_assert_cmpuint(asked(fx, NULL), ==, 0);
	}
	/* The same proof, sealed with this portal's token, is robin's session:
	 * the address was not delayed. */
	{
		g_autofree gchar *good = sealed(fx, fx->robin);
		AxisTestReply reply = send_from(fx, "GET", "/requests", good, NULL, "198.51.100.70", NULL);

		assert_status(&reply, 200);
		axis_test_reply_clear(&reply);
	}
	for (j = 0; j < G_N_ELEMENTS(cookies); j++)
		g_free(cookies[j]);
}

/* Found by the review of P3 (S2): the address throttle of unknown cookies
 * refused every cookie from the address, so one device behind a home's
 * address locked everyone there out.  A session the daemon confirmed lately
 * is not held to it; one it has not confirmed is. */
static void
test_one_device_misbehaves(Fixture *fx, gconstpointer data)
{
	static const gchar *home = "198.51.100.80";
	g_autofree gchar *robin = NULL;
	g_autofree gchar *sam = sealed(fx, fx->sam);
	AxisTestReply reply;
	guint i;

	reply = login_from(fx, "robin", ROBIN_PASSWORD, home, NULL, &robin);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_portal_app_get_confirmed_kept(fx->app), ==, 1);

	/* A device at the same address presents cookies the daemon does not
	 * know until the address is delayed. */
	for (i = 0; i < 40; i++) {
		g_autofree gchar *made_up = g_strdup_printf("zzGuest%02u", i);
		g_autofree gchar *proof = fill43(made_up);
		g_autofree gchar *cookie = sealed(fx, proof);

		reply = send_from(fx, "GET", "/", cookie, NULL, home, NULL);
		axis_test_reply_clear(&reply);
	}
	reply = send_from(fx, "GET", "/", sam, NULL, home, NULL);
	assert_status(&reply, 429);
	axis_test_reply_clear(&reply);

	/* robin, at the same address, is not locked out: a page, a search, a
	 * post, again and again. */
	for (i = 0; i < 5; i++) {
		reply = send_from(fx, "GET", "/requests", robin, NULL, home, NULL);
		assert_status(&reply, 200);
		axis_test_reply_clear(&reply);
		/* (Past `whoami`'s 30 seconds: the confirmation lasts longer.) */
		axis_portal_app_set_time_offset(fx->app, (gint64)(i + 1) * 40 * G_USEC_PER_SEC);
	}
	/* Once the daemon no longer knows robin's proof, the confirmation is
	 * gone with it. */
	fx->robin_ended = TRUE;
	axis_portal_app_set_time_offset(fx->app, G_GINT64_CONSTANT(300) * G_USEC_PER_SEC);
	reply = send_from(fx, "GET", "/requests", robin, NULL, home, NULL);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_portal_app_get_confirmed_kept(fx->app), ==, 0);
	/* And a confirmation runs out: sam, confirmed elsewhere, is served at
	 * the address while it lasts, and is held to the address's count once
	 * it has run out. */
	reply = get(fx, "/requests", sam);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	reply = send_from(fx, "GET", "/requests", sam, NULL, home, NULL);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	axis_portal_app_set_time_offset(fx->app, G_GINT64_CONSTANT(300 + AXIS_PORTAL_CONFIRMED_SECONDS + 1) *
		G_USEC_PER_SEC);
	{
		g_autofree gchar *proof = fill43("zzGuestAgain");
		g_autofree gchar *cookie = sealed(fx, proof);

		/* (The device misbehaves again: the address is in a delay.) */
		reply = send_from(fx, "GET", "/", cookie, NULL, home, NULL);
		assert_status(&reply, 303);
		axis_test_reply_clear(&reply);
	}
	reply = send_from(fx, "GET", "/requests", sam, NULL, home, NULL);
	assert_status(&reply, 429);
	axis_test_reply_clear(&reply);
}

/* Found by the review of P3 (S1): calls for sessions the daemon has not
 * confirmed, from every address together, are a part of the daemon's calls;
 * a flood of them from many addresses leaves the rest to the sessions it has
 * confirmed.  Since the security review (F1) they are a part of their own:
 * their cookies are sealed, so whoever sends them logged in once (a
 * requester's sessions that were logged out, say), and logins do not spend
 * them, nor they the logins'. */
static void
test_shared_calls(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *robin = login_robin(fx);
	guint before = asked(fx, NULL);
	gint64 start = g_get_monotonic_time();
	guint refused = 0;
	guint i;

	/* (The portal's clock stands still at @start, so that no call comes
	 * back while the test runs.) */
	for (i = 0; i < AXIS_PORTAL_UNCONFIRMED_A_MINUTE + 60; i++) {
		g_autofree gchar *made_up = g_strdup_printf("zzStranger%03u", i);
		g_autofree gchar *proof = fill43(made_up);
		g_autofree gchar *cookie = sealed(fx, proof);
		g_autofree gchar *from = g_strdup_printf("2001:db8:%x::1", i + 1);
		AxisTestReply reply;

		axis_portal_app_set_time_offset(fx->app, start - g_get_monotonic_time());
		reply = send_from(fx, "GET", "/requests", cookie, NULL, from, NULL);

		if (reply.status == 429) {
			assert_has(reply.body, "There are too many requests at the moment.");
			g_assert_nonnull(axis_test_reply_header(&reply, "Retry-After"));
			refused++;
		} else {
			assert_status(&reply, 303);
		}
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpuint(asked(fx, NULL) - before, <=, AXIS_PORTAL_UNCONFIRMED_A_MINUTE);
	g_assert_cmpuint(refused, >=, 60);
	assert_has(log_text->str, "that the daemon has not confirmed lately");

	/* robin, whom the daemon confirmed, is served throughout. */
	{
		AxisTestReply reply;

		axis_portal_app_set_time_offset(fx->app, start - g_get_monotonic_time());
		reply = get(fx, "/requests", robin);
		assert_status(&reply, 200);
		axis_test_reply_clear(&reply);
	}
	/* A login does not spend these calls, so it is asked about. */
	{
		guint logins = asked(fx, "login");
		AxisTestReply reply;

		axis_portal_app_set_time_offset(fx->app, start - g_get_monotonic_time());
		reply = login_from(fx, "robin", ROBIN_PASSWORD, "198.51.100.30", NULL, NULL);
		assert_status(&reply, 303);
		axis_test_reply_clear(&reply);
		g_assert_cmpuint(asked(fx, "login"), ==, logins + 1);
	}
	/* A minute later there are calls again for a session nobody confirmed
	 * lately. */
	axis_portal_app_set_time_offset(fx->app, start - g_get_monotonic_time() + G_GINT64_CONSTANT(61) * G_USEC_PER_SEC);
	{
		g_autofree gchar *sam = sealed(fx, fx->sam);
		AxisTestReply reply = send_from(fx, "GET", "/requests", sam, NULL, "198.51.100.31", NULL);

		assert_status(&reply, 200);
		axis_test_reply_clear(&reply);
	}
}

/* Spec (portal): Strangers at many addresses -- after the security review
 * (F1, F6), with a stranger that can be one: logins, from one address and
 * then from many, each of them answered at once by the daemon with 429 (the
 * username is delayed) or 503 (eight logins wait).  One address spends its
 * own share only; many spend the calls that logins share, and then a login
 * is refused with the time to wait before the daemon is asked.  Throughout,
 * another address's login is served while there are calls, and a remembered
 * browser, a session the daemon confirmed and one it has not confirmed
 * lately are served. */
static void
test_strangers(Fixture *fx, gconstpointer data)
{
	static const gchar *const names[] = { "zz-delayed", "zz-busy" };
	g_autofree gchar *device = NULL;
	g_autofree gchar *robin = NULL;
	g_autofree gchar *sam = sealed(fx, fx->sam);
	gint64 start;
	AxisTestReply reply;
	guint before;
	guint n;
	guint i;

	reply = login_from(fx, "robin", ROBIN_PASSWORD, "198.51.100.10", NULL, &robin);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	device = robin_device(fx);

	/* One address, at the stand-in's two answers in turn: its share, and
	 * nothing more.  (The clock runs: a call of a share comes back after
	 * six seconds, far longer than the loop takes.) */
	for (n = 0; n < G_N_ELEMENTS(names); n++) {
		g_autofree gchar *from = g_strdup_printf("198.51.100.%u", 50 + n);
		guint refused = 0;

		before = asked(fx, "login");
		for (i = 0; i < 200; i++) {
			reply = login_from(fx, names[n], "whatever-it-is", from, NULL, NULL);
			if (strstr(reply.body, "too many logins from your address") != NULL) {
				assert_status(&reply, 429);
				g_assert_nonnull(axis_test_reply_header(&reply, "Retry-After"));
				refused++;
			} else {
				assert_status(&reply, n == 0 ? 429 : 503);
			}
			axis_test_reply_clear(&reply);
		}
		g_assert_cmpuint(asked(fx, "login") - before, >=, AXIS_PORTAL_LOGINS_A_MINUTE_FROM_ADDRESS);
		g_assert_cmpuint(asked(fx, "login") - before, <=, AXIS_PORTAL_LOGINS_A_MINUTE_FROM_ADDRESS + 1);
		g_assert_cmpuint(refused, ==, 200 - (asked(fx, "login") - before));
		/* Another address's login is asked about, and served. */
		before = asked(fx, "login");
		reply = login_from(fx, "robin", ROBIN_PASSWORD, "203.0.113.201", NULL, NULL);
		assert_status(&reply, 303);
		axis_test_reply_clear(&reply);
		g_assert_cmpuint(asked(fx, "login"), ==, before + 1);
	}
	assert_has(log_text->str, "login: refused 198.51.100.50, which sent 10 logins in a minute");

	/* Many addresses, each at its share, until the calls that logins share
	 * are spent: a login from yet another address is then refused with the
	 * time to wait, and the daemon is not asked.  (From here the portal's
	 * clock stands still at @start, so that no call comes back.) */
	start = g_get_monotonic_time();
	before = asked(fx, "login");
	for (i = 0; i < 2 * AXIS_PORTAL_LOGINS_A_MINUTE; i++) {
		g_autofree gchar *from = g_strdup_printf("2001:db8:%x::1", 0x100 + i / AXIS_PORTAL_LOGINS_A_MINUTE_FROM_ADDRESS);

		axis_portal_app_set_time_offset(fx->app, start - g_get_monotonic_time());
		reply = login_from(fx, names[i % 2], "whatever-it-is", from, NULL, NULL);
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpuint(asked(fx, "login") - before, <=, AXIS_PORTAL_LOGINS_A_MINUTE);
	before = asked(fx, "login");
	axis_portal_app_set_time_offset(fx->app, start - g_get_monotonic_time());
	reply = login_from(fx, "robin", ROBIN_PASSWORD, "203.0.113.202", NULL, NULL);
	assert_status(&reply, 429);
	assert_has(reply.body, "There are too many logins at the moment.");
	g_assert_nonnull(axis_test_reply_header(&reply, "Retry-After"));
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(asked(fx, "login"), ==, before);

	/* The owner still gets in: robin's remembered browser, from yet another
	 * address, is asked about and served. */
	axis_portal_app_set_time_offset(fx->app, start - g_get_monotonic_time());
	reply = login_with_device(fx, "robin", ROBIN_PASSWORD, "203.0.113.203", device, NULL);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(asked(fx, "login"), ==, before + 1);
	assert_has(last_call(fx, "login")->body, "\"device\":\"zzdev1.robin-device-value\"");
	/* robin's session, which the daemon confirmed, and sam's, which it has
	 * not: both served. */
	axis_portal_app_set_time_offset(fx->app, start - g_get_monotonic_time());
	reply = send_from(fx, "GET", "/requests", robin, NULL, "198.51.100.10", NULL);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	reply = send_from(fx, "GET", "/requests", sam, NULL, "203.0.113.204", NULL);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	/* A minute later there are calls again. */
	axis_portal_app_set_time_offset(fx->app, start - g_get_monotonic_time() + G_GINT64_CONSTANT(61) * G_USEC_PER_SEC);
	reply = login_from(fx, "robin", ROBIN_PASSWORD, "203.0.113.202", NULL, NULL);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
}

/* Found by the security review (F3): a login post with the form's token
 * and no username or password (or one that cannot be one) was counted as a
 * failed login of its address, without asking the daemon, so that one form
 * posted from 10,000 addresses filled the address table for nothing.  It is
 * answered 400 with the form again, the daemon is not asked, and nothing is
 * counted for the address. */
static void
test_login_not_a_login(Fixture *fx, gconstpointer data)
{
	static const gchar *const from = "198.51.100.120";
	AxisTestReply page = send_from(fx, "GET", "/login", NULL, NULL, from, NULL);
	g_autofree gchar *form_cookie = set_cookie(&page, form_name(fx));
	g_autofree gchar *token = hidden_value(page.body, "_csrf");
	g_autofree gchar *long_name = g_strnfill(AXIS_PORTAL_USERNAME_MAX_BYTES + 1, 'r');
	gchar *forms[4];
	AxisTestReply reply;
	guint i;
	guint j;

	axis_test_reply_clear(&page);
	forms[0] = g_strdup_printf("_csrf=%s", token);
	forms[1] = g_strdup_printf("_csrf=%s&username=robin", token);
	forms[2] = g_strdup_printf("_csrf=%s&username=robin&password=", token);
	forms[3] = g_strdup_printf("_csrf=%s&username=%s&password=x", token, long_name);
	for (i = 0; i < 2 * AXIS_PORTAL_LOGIN_FREE_FAILURES; i++) {
		for (j = 0; j < G_N_ELEMENTS(forms); j++) {
			reply = send_from(fx, "POST", "/login", form_cookie, forms[j], from, NULL);
			assert_status(&reply, 400);
			assert_has(reply.body, "Enter your username and your password.");
			assert_has(reply.body, "name=\"password\"");
			axis_test_reply_clear(&reply);
		}
	}
	g_assert_cmpuint(asked(fx, NULL), ==, 0);
	assert_lacks(log_text->str, "login: failed");
	assert_lacks(log_text->str, "login: refused");
	/* Nothing was counted for the address: a wrong password from it is its
	 * first failure, and the right one is asked about and served. */
	reply = login_from(fx, "robin", "a wrong password", from, NULL, NULL);
	assert_status(&reply, 401);
	axis_test_reply_clear(&reply);
	reply = login_from(fx, "robin", ROBIN_PASSWORD, from, NULL, NULL);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(asked(fx, "login"), ==, 2);
	for (j = 0; j < G_N_ELEMENTS(forms); j++)
		g_free(forms[j]);
}

/* Found by the security review (F3): the login form's token was a keyed
 * hash of its cookie alone, so one GET /login gave a cookie and a token that
 * worked from every address until the portal restarted (the cookie's
 * Max-Age is only the browser's).  The token carries the time it was given
 * inside its hash, and is refused once it is older than the form's cookie
 * lives; a time written over is refused too. */
static void
test_login_form_expires(Fixture *fx, gconstpointer data)
{
	gint64 minute = G_GINT64_CONSTANT(60) * G_USEC_PER_SEC;
	AxisTestReply reply;
	guint before;
	guint i;

	for (i = 0; i < 2; i++) {
		g_autofree gchar *form_cookie = NULL;
		g_autofree gchar *token = NULL;
		g_autofree gchar *form = NULL;
		gint64 opened = (gint64)i * 61 * minute;

		axis_portal_app_set_time_offset(fx->app, opened);
		reply = get(fx, "/login", NULL);
		form_cookie = set_cookie(&reply, form_name(fx));
		token = hidden_value(reply.body, "_csrf");
		axis_test_reply_clear(&reply);
		form = g_strdup_printf("_csrf=%s&username=robin&password=" ROBIN_PASSWORD, token);
		before = asked(fx, NULL);
		axis_portal_app_set_time_offset(fx->app, opened + (i == 0 ? 29 : 31) * minute);
		reply = post(fx, "/login", form_cookie, form);
		if (i == 0) {
			/* 29 minutes after the form was given: a login. */
			assert_status(&reply, 303);
			g_assert_cmpuint(asked(fx, "login"), ==, before + 1);
		} else {
			/* 31: refused as a post that cannot be verified, and the daemon
			 * is not asked. */
			assert_status(&reply, 403);
			assert_has(reply.body, "Load the page again");
			g_assert_cmpuint(asked(fx, NULL), ==, before);
		}
		axis_test_reply_clear(&reply);

		if (i == 1) {
			/* The same hash with a later time, and the hash alone, as the
			 * token was before: refused. */
			g_autofree gchar *later = g_strdup_printf("%" G_GINT64_FORMAT "%s",
				g_ascii_strtoll(token, NULL, 10) + 31 * 60, strchr(token, '.'));
			g_autofree gchar *moved = g_strdup_printf("_csrf=%s&username=robin&password=" ROBIN_PASSWORD, later);
			g_autofree gchar *bare = g_strdup_printf("_csrf=%s&username=robin&password=" ROBIN_PASSWORD,
				strchr(token, '.') + 1);

			g_assert_nonnull(strchr(token, '.'));
			reply = post(fx, "/login", form_cookie, moved);
			assert_status(&reply, 403);
			axis_test_reply_clear(&reply);
			reply = post(fx, "/login", form_cookie, bare);
			assert_status(&reply, 403);
			axis_test_reply_clear(&reply);
			g_assert_cmpuint(asked(fx, NULL), ==, before);
			/* The form loaded again, with the cookie the browser kept: a new
			 * token, and a login. */
			reply = send_from(fx, "GET", "/login", form_cookie, NULL, NULL, NULL);
			g_clear_pointer(&token, g_free);
			token = hidden_value(reply.body, "_csrf");
			axis_test_reply_clear(&reply);
			g_clear_pointer(&form, g_free);
			form = g_strdup_printf("_csrf=%s&username=robin&password=" ROBIN_PASSWORD, token);
			reply = post(fx, "/login", form_cookie, form);
			assert_status(&reply, 303);
			axis_test_reply_clear(&reply);
		}
	}
}

/* Drops a debug line (GIO's, of each of the 10,000 connections below). */
static void
quiet(
	const gchar    *domain,
	GLogLevelFlags  level,
	const gchar    *message,
	gpointer        user_data
){
}

/* Found by the security review (F3, with F1): once the portal's table of
 * failed logins holds 10,000 addresses, every address it has no room for
 * counts on one shared count, which a stranger can keep in its delay; the
 * address throttle came first, so a remembered browser was refused with
 * everyone else.  A login with a device cookie this portal sealed for the
 * username is held to no address's count, and is served.  (The table is
 * filled as a stranger now must fill it: with logins the daemon answers,
 * one from each IPv6 /64, at the pace the portal allows.) */
static void
test_full_table(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *device = NULL;
	g_autofree gchar *form_cookie = NULL;
	g_autofree gchar *token = NULL;
	gint64 offset = 0;
	guint statuses[2] = { 0, 0 };
	AxisTestReply reply;
	guint quieted;
	guint before;
	guint i;

	reply = login_from(fx, "robin", ROBIN_PASSWORD, NULL, NULL, NULL);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	device = robin_device(fx);
	before = asked(fx, "login");
	quieted = g_log_set_handler("GLib-GIO", G_LOG_LEVEL_DEBUG, quiet, NULL);
	for (i = 0; i < AXIS_PORTAL_THROTTLE_MAX_KEYS; i++) {
		g_autofree gchar *from = g_strdup_printf("2001:db8:%x:%x::1", (i >> 16) & 0xffff, i & 0xffff);
		g_autofree gchar *form = NULL;

		/* A minute for each of the logins' minutes, and a form for each
		 * twenty-five of them. */
		if (i % AXIS_PORTAL_LOGINS_A_MINUTE == 0) {
			offset += G_GINT64_CONSTANT(61) * G_USEC_PER_SEC;
			axis_portal_app_set_time_offset(fx->app, offset);
		}
		if (i % (25 * AXIS_PORTAL_LOGINS_A_MINUTE) == 0) {
			g_clear_pointer(&form_cookie, g_free);
			g_clear_pointer(&token, g_free);
			reply = get(fx, "/login", NULL);
			form_cookie = set_cookie(&reply, form_name(fx));
			token = hidden_value(reply.body, "_csrf");
			axis_test_reply_clear(&reply);
		}
		form = g_strdup_printf("_csrf=%s&username=zz-stranger&password=zz-a-guess", token);
		reply = send_from(fx, "POST", "/login", form_cookie, form, from, NULL);
		assert_status(&reply, 401);
		axis_test_reply_clear(&reply);
	}
	g_log_remove_handler("GLib-GIO", quieted);
	g_assert_cmpuint(asked(fx, "login") - before, ==, AXIS_PORTAL_THROTTLE_MAX_KEYS);
	/* From /64s the table has no room for: one shared count, which the
	 * stranger's failures put in its delay. */
	for (i = 0; i < AXIS_PORTAL_LOGIN_FREE_FAILURES + 5; i++) {
		g_autofree gchar *from = g_strdup_printf("2001:db8:ffff:%x::1", i + 1);

		reply = login_from(fx, "zz-stranger", "zz-a-guess", from, NULL, NULL);
		g_assert_true(reply.status == 401 || reply.status == 429);
		statuses[reply.status == 429]++;
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpuint(statuses[0], ==, AXIS_PORTAL_LOGIN_FREE_FAILURES + 1);
	g_assert_cmpuint(statuses[1], ==, 4);
	/* robin, with the right password, from an address never seen: on that
	 * count, refused, and the daemon is not asked. */
	before = asked(fx, "login");
	reply = login_from(fx, "robin", ROBIN_PASSWORD, "198.51.100.77", NULL, NULL);
	assert_status(&reply, 429);
	assert_has(reply.body, "There were too many failed logins.");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(asked(fx, "login"), ==, before);
	/* So is a browser whose device cookie this portal sealed for another
	 * name: it is not robin's remembered browser. */
	{
		g_autofree gchar *for_sam = axis_portal_device_cookie(fx->token, "sam", "zzdev1.robin-device-value");
		g_autofree gchar *sams = g_strdup_printf("%s=%s", AXIS_PORTAL_DEVICE_COOKIE, for_sam);

		reply = login_with_device(fx, "robin", ROBIN_PASSWORD, "198.51.100.78", sams, NULL);
		assert_status(&reply, 429);
		assert_has(reply.body, "There were too many failed logins.");
		axis_test_reply_clear(&reply);
		g_assert_cmpuint(asked(fx, "login"), ==, before);
	}
	/* robin's remembered browser, from another address never seen: asked
	 * about, with the device value, and served. */
	reply = login_with_device(fx, "robin", ROBIN_PASSWORD, "2001:db8:aaaa:1::5", device, NULL);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(asked(fx, "login"), ==, before + 1);
	assert_has(last_call(fx, "login")->body, "\"device\":\"zzdev1.robin-device-value\"");
}

/* A poster as the stand-in daemon answers art, for any title. */
static void
script_poster(Fixture *fx)
{
	static const gchar png[] = "\x89PNG\r\n\x1a\nzz-a-made-up-picture";
	Answer *poster = g_new0(Answer, 1);

	poster->status = 200;
	poster->type = g_strdup("image/png");
	poster->body = g_memdup2(png, sizeof(png));
	poster->length = sizeof(png) - 1;
	g_hash_table_replace(fx->script, g_strdup("art"), poster);
}

/* Found by the security review (F2): a confirmed session's pages had no
 * limit of their own at the portal, so one requester loading pages fast
 * spent the token's operations at the daemon for everyone.  Each session
 * has AXIS_PORTAL_SESSION_CALLS_A_MINUTE calls a minute; a poster the
 * portal holds is none; a session the daemon refused by the person's
 * budget asks nothing more for the time the daemon said; another session is
 * not held to either. */
static void
test_session_calls(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *robin = login_robin(fx);
	g_autofree gchar *sam = sealed(fx, fx->sam);
	gint64 start;
	AxisTestReply reply;
	guint refused = 0;
	guint before;
	guint i;

	script_poster(fx);
	reply = get(fx, "/art/3", robin);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);

	/* (The portal's clock stands still at @start.) */
	start = g_get_monotonic_time();
	before = asked(fx, NULL);
	for (i = 0; i < AXIS_PORTAL_SESSION_CALLS_A_MINUTE + 60; i++) {
		axis_portal_app_set_time_offset(fx->app, start - g_get_monotonic_time());
		reply = get(fx, "/title/3", robin);
		if (reply.status == 429) {
			assert_has(reply.body, "There were too many requests.");
			g_assert_nonnull(axis_test_reply_header(&reply, "Retry-After"));
			assert_has(reply.body, "<a class=\"go\" href=\"/\">Back to the main page</a>");
			refused++;
		} else {
			assert_status(&reply, 200);
		}
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpuint(asked(fx, NULL) - before, <=, AXIS_PORTAL_SESSION_CALLS_A_MINUTE);
	g_assert_cmpuint(refused, >=, 60);
	assert_has(log_text->str, "which asked the daemon more than 240 times in a minute");
	/* The poster the portal holds is no call: served. */
	before = asked(fx, NULL);
	axis_portal_app_set_time_offset(fx->app, start - g_get_monotonic_time());
	reply = get(fx, "/art/3", robin);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(asked(fx, NULL), ==, before);
	/* sam's session has its own. */
	reply = get(fx, "/title/3", sam);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	/* A minute later robin's are whole again. */
	axis_portal_app_set_time_offset(fx->app, start - g_get_monotonic_time() + G_GINT64_CONSTANT(61) * G_USEC_PER_SEC);
	reply = get(fx, "/title/3", robin);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);

	/* The daemon refuses robin by the person's budget: robin's session asks
	 * nothing for the seven seconds it said, sam's is served, and then robin's
	 * is again. */
	script(fx, "title", 429, "{\"error\":\"person-limit\",\"message\":\"too many requests for this person; wait\","
		"\"wait\":7}");
	reply = get(fx, "/title/3", robin);
	assert_status(&reply, 429);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Retry-After"), ==, "7");
	axis_test_reply_clear(&reply);
	g_hash_table_remove(fx->script, "title");
	before = asked(fx, NULL);
	for (i = 0; i < 5; i++) {
		reply = get(fx, "/title/3", robin);
		assert_status(&reply, 429);
		assert_has(reply.body, "There were too many requests.");
		axis_test_reply_clear(&reply);
		reply = get(fx, "/requests", robin);
		assert_status(&reply, 429);
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpuint(asked(fx, NULL), ==, before);
	reply = get(fx, "/title/3", sam);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	axis_portal_app_set_time_offset(fx->app, start - g_get_monotonic_time() + G_GINT64_CONSTANT(69) * G_USEC_PER_SEC);
	reply = get(fx, "/title/3", robin);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
}

/* Found by the security review (F5): a home page whose 20 posters were not
 * held cost 22 calls, and the daemon's 120 operations a minute for a person
 * refused the posters of the sixth such page in a minute.  Ten of them in a
 * minute, each with 20 posters the portal does not hold, are served whole
 * by the portal's budget for a session (the daemon's for a person is tested
 * in test-portal-api). */
static void
test_home_posters(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *robin = login_robin(fx);
	guint round;
	guint k;

	script_poster(fx);
	for (round = 0; round < 10; round++) {
		AxisTestReply reply;

		axis_portal_app_set_time_offset(fx->app, (gint64)round * 6 * G_USEC_PER_SEC);
		reply = get(fx, "/", robin);
		assert_status(&reply, 200);
		axis_test_reply_clear(&reply);
		for (k = 0; k < 20; k++) {
			g_autofree gchar *path = g_strdup_printf("/art/%u", 1 + 20 * round + k);

			reply = get(fx, path, robin);
			assert_status(&reply, 200);
			g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Type"), ==, "image/png");
			axis_test_reply_clear(&reply);
		}
	}
	g_assert_cmpuint(asked(fx, "art"), ==, 200);
	g_assert_cmpuint(asked(fx, "browse"), ==, 10);
}

/* Spec (portal): A flood of searches -- of 50 searches a session sends
 * within a minute the daemon is asked for at most 10.  The same for request
 * posts. */
static void
test_search_flood(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *cookie = login_robin(fx);
	g_autofree gchar *sam = sealed(fx, fx->sam);
	g_autofree gchar *csrf = csrf_of(fx, cookie);
	g_autofree gchar *form = g_strdup_printf("_csrf=%s&kind=movie", csrf);
	AxisTestReply reply;
	guint refused = 0;
	guint i;

	/* Found by the review of P3 (M1): a session is counted once the daemon
	 * has said it is one, so that cookies nobody vouched for take no room in
	 * the counts. */
	{
		g_autofree gchar *proof = fill43("zzNobodySearches");
		g_autofree gchar *nobody = sealed(fx, proof);

		for (i = 0; i < 3; i++) {
			reply = get(fx, "/search?q=lantern", nobody);
			assert_status(&reply, 303);
			axis_test_reply_clear(&reply);
		}
		g_assert_cmpuint(axis_portal_app_get_counted_sessions(fx->app), ==, 0);
		g_assert_cmpuint(asked(fx, "search"), ==, 0);
	}

	for (i = 0; i < 50; i++) {
		g_autofree gchar *path = g_strdup_printf("/search?q=lantern+%u", i);

		reply = get(fx, path, cookie);
		if (reply.status == 429) {
			g_assert_nonnull(axis_test_reply_header(&reply, "Retry-After"));
			assert_headers(&reply);
			/* (M17) A refusal for a person who is logged in does not tell
			 * them to log in. */
			assert_has(reply.body, "Log out");
			assert_lacks(reply.body, "href=\"/login\"");
			/* It keeps what was typed, and says when to try again. */
			assert_has(reply.body, "value=\"lantern ");
			assert_has(reply.body, "There were too many searches. Try again in ");
			refused++;
		} else {
			assert_status(&reply, 200);
		}
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpuint(axis_portal_app_get_counted_sessions(fx->app), ==, 1);
	g_assert_cmpuint(asked(fx, "search"), ==, AXIS_PORTAL_SEARCHES_A_MINUTE_HERE);
	g_assert_cmpuint(refused, ==, 40);
	assert_has(log_text->str, "search: refused a session");
	/* The page without a search asks for none and is not counted; another
	 * session has its own count; and a minute later there is room again. */
	reply = get(fx, "/search", cookie);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	reply = get(fx, "/search?q=lantern", sam);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	axis_portal_app_set_time_offset(fx->app, G_GINT64_CONSTANT(61) * G_USEC_PER_SEC);
	reply = get(fx, "/search?q=lantern", cookie);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);

	/* Found by the review of P3 (M13): a search is a GET and the cookie is
	 * Lax, so a link on another site could spend the person's searches.  One
	 * the browser says another site sent is refused; one from a bookmark or
	 * the portal's own pages is not. */
	{
		static const gchar *const cross_site[] = { "Sec-Fetch-Site", "cross-site", NULL };
		static const gchar *const same_site[] = { "Sec-Fetch-Site", "same-site", NULL };
		static const gchar *const typed[] = { "Sec-Fetch-Site", "none", NULL };
		static const gchar *const own[] = { "Sec-Fetch-Site", "same-origin", NULL };
		guint before = asked(fx, "search");

		reply = send_from(fx, "GET", "/search?q=lantern", cookie, NULL, NULL, cross_site);
		assert_status(&reply, 403);
		axis_test_reply_clear(&reply);
		reply = send_from(fx, "GET", "/search?q=lantern", cookie, NULL, NULL, same_site);
		assert_status(&reply, 403);
		axis_test_reply_clear(&reply);
		g_assert_cmpuint(asked(fx, "search"), ==, before);
		/* The search page itself, without a query, may be linked to. */
		reply = send_from(fx, "GET", "/search", cookie, NULL, NULL, cross_site);
		assert_status(&reply, 200);
		axis_test_reply_clear(&reply);
		reply = send_from(fx, "GET", "/search?q=lantern", cookie, NULL, NULL, typed);
		assert_status(&reply, 200);
		axis_test_reply_clear(&reply);
		reply = send_from(fx, "GET", "/search?q=lantern", cookie, NULL, NULL, own);
		assert_status(&reply, 200);
		axis_test_reply_clear(&reply);
		g_assert_cmpuint(asked(fx, "search"), ==, before + 2);
	}

	/* A search that cannot be one is refused before it is counted or sent. */
	{
		g_autofree gchar *long_query = g_strnfill(101, 'q');
		g_autofree gchar *path = g_strconcat("/search?q=", long_query, NULL);
		guint before = asked(fx, "search");

		reply = get(fx, path, cookie);
		assert_status(&reply, 400);
		axis_test_reply_clear(&reply);
		reply = get(fx, "/search?q=a%0Ab", cookie);
		assert_status(&reply, 400);
		axis_test_reply_clear(&reply);
		reply = get(fx, "/search?q=lantern&page=3", cookie);
		assert_status(&reply, 400);
		axis_test_reply_clear(&reply);
		reply = get(fx, "/search?q=lantern&kind=episode", cookie);
		assert_status(&reply, 400);
		axis_test_reply_clear(&reply);
		g_assert_cmpuint(asked(fx, "search"), ==, before);
	}

	refused = 0;
	for (i = 0; i < 50; i++) {
		reply = post(fx, "/title/3/request", cookie, form);
		if (reply.status == 429)
			refused++;
		else
			assert_status(&reply, 303);
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpuint(asked(fx, "request"), ==, AXIS_PORTAL_ASKS_A_MINUTE_HERE);
	g_assert_cmpuint(refused, ==, 40);
}

/* Spec (portal): A large body -- a post of 65 KiB is answered 413 and not
 * read. */
static void
test_large_body(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *cookie = login_robin(fx);
	g_autofree gchar *csrf = csrf_of(fx, cookie);
	g_autofree gchar *padding = g_strnfill(65 * 1024, 'a');
	g_autofree gchar *form = g_strdup_printf("_csrf=%s&kind=movie&what=%s", csrf, padding);
	g_autofree gchar *fits = g_strnfill(60 * 1024, 'a');
	g_autofree gchar *long_form = g_strdup_printf("_csrf=%s&kind=movie&what=%s", csrf, fits);
	guint before = asked(fx, NULL);
	AxisTestReply reply;

	reply = post(fx, "/title/3/request", cookie, form);
	assert_status(&reply, 413);
	axis_test_reply_clear(&reply);
	reply = post(fx, "/login", NULL, form);
	assert_status(&reply, 413);
	axis_test_reply_clear(&reply);
	/* One that fits the limit and not a field: refused as a form. */
	reply = post(fx, "/title/3/request", cookie, long_form);
	assert_status(&reply, 400);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(asked(fx, NULL), ==, before);
}

/* ── The log ────────────────────────────────────────────────────── */

/* Spec (portal): Secrets absent from the log -- people log in, fail to log
 * in, search and ask, and no line holds a submitted password, the token, a
 * proof, a device value, a cookie value or a CSRF token.  And: A password
 * typed as a username -- the line for it holds the client address and not
 * that text. */
static void
test_log(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *cookie = login_robin(fx);
	g_autofree gchar *csrf = csrf_of(fx, cookie);
	g_autofree gchar *form = g_strdup_printf("_csrf=%s&kind=movie", csrf);
	g_autofree gchar *withdraw = g_strdup_printf("_csrf=%s", csrf);
	AxisTestReply reply;

	reply = login_from(fx, "zz-hunter2-typed-as-a-name", "zz-a-wrong-password", "198.51.100.44", NULL, NULL);
	assert_status(&reply, 401);
	/* The page does not say the name back either. */
	assert_lacks(reply.body, "zz-hunter2");
	axis_test_reply_clear(&reply);
	reply = login_from(fx, "robin", "zz-another-wrong-password", "198.51.100.45", NULL, NULL);
	assert_status(&reply, 401);
	axis_test_reply_clear(&reply);
	reply = get(fx, "/search?q=zz-what-was-searched", cookie);
	assert_status(&reply, 200);
	axis_test_reply_clear(&reply);
	reply = post(fx, "/title/3/request", cookie, form);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	reply = post(fx, "/requests/reqAAAAAAAAAAAAAAAAAAA/withdraw", cookie, withdraw);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	reply = post(fx, "/title/3/request", cookie, "kind=movie");
	assert_status(&reply, 403);
	axis_test_reply_clear(&reply);
	script(fx, "title", 500, "{\"error\":\"internal\",\"message\":\"x\"}");
	reply = get(fx, "/title/7", cookie);
	assert_status(&reply, 503);
	axis_test_reply_clear(&reply);
	reply = post(fx, "/logout", cookie, withdraw);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);

	/* What is logged. */
	assert_has(log_text->str, "login: robin from " OUTSIDE "\n");
	assert_has(log_text->str, "login: failed from 198.51.100.44\n");
	assert_has(log_text->str, "login: failed from 198.51.100.45\n");
	assert_has(log_text->str, "request: robin asked for title 3: made\n");
	assert_has(log_text->str, "request: robin withdrew a request\n");
	assert_has(log_text->str, "logout: a session was ended from " OUTSIDE "\n");
	/* And what is not, at any level. */
	assert_lacks(log_text->str, "zz-hunter2");
	assert_lacks(log_text->str, "wrong-password");
	assert_lacks(log_text->str, ROBIN_PASSWORD);
	assert_lacks(log_text->str, fx->token);
	assert_lacks(log_text->str, fx->robin);
	assert_lacks(log_text->str, "zzProof");
	assert_lacks(log_text->str, "zzdev1");
	assert_lacks(log_text->str, csrf);
	assert_lacks(log_text->str, "zz-what-was-searched");
	assert_lacks(log_text->str, "__Host-");
}

/* Found by the review of P3 (S3): each refusal was a line of the log, so a
 * stranger refused a thousand times a second wrote that many lines.  Of one
 * kind, AXIS_PORTAL_LOG_LINES_A_MINUTE are written in a minute; then one line
 * says how many more there were, when the minute has ended, or when the
 * portal stops. */
static void
test_log_budget(Fixture *fx, gconstpointer data)
{
	static const gchar *const line = "refused 198.51.100.91, which presented too many session cookies";
	g_autofree gchar *summary = NULL;
	guint refused = 0;
	guint i;

	for (i = 0; i < 80; i++) {
		g_autofree gchar *made_up = g_strdup_printf("zzLogFlood%02u", i);
		g_autofree gchar *proof = fill43(made_up);
		g_autofree gchar *cookie = sealed(fx, proof);
		AxisTestReply reply = send_from(fx, "GET", "/requests", cookie, NULL, "198.51.100.91", NULL);

		if (reply.status == 429)
			refused++;
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpuint(refused, >, AXIS_PORTAL_LOG_LINES_A_MINUTE + 10);
	g_assert_cmpuint(count_of(log_text->str, line), ==, AXIS_PORTAL_LOG_LINES_A_MINUTE);
	summary = g_strdup_printf("log: %u more lines of the kind \"refused an address with too many session cookies the "
		"daemon did not know\" were not written in the last minute", refused - AXIS_PORTAL_LOG_LINES_A_MINUTE);
	assert_lacks(log_text->str, "more lines of the kind");

	/* The minute ends: the next line of any kind says how many there were
	 * first. */
	axis_portal_app_set_time_offset(fx->app, G_GINT64_CONSTANT(61) * G_USEC_PER_SEC);
	{
		AxisTestReply reply = login_from(fx, "robin", "a wrong password", "198.51.100.92", NULL, NULL);

		assert_status(&reply, 401);
		axis_test_reply_clear(&reply);
	}
	assert_has(log_text->str, summary);
	g_assert_cmpuint(count_of(log_text->str, "more lines of the kind"), ==, 1);
	assert_has(log_text->str, "login: failed from 198.51.100.92");

	/* A new minute has its own lines; what is left out when the portal stops
	 * is said then. */
	for (i = 0; i < 30; i++) {
		AxisTestReply reply = login_from(fx, "robin", "a wrong password", "198.51.100.93", NULL, NULL);

		axis_test_reply_clear(&reply);
	}
	g_assert_cmpuint(count_of(log_text->str, "login: failed from"), ==, AXIS_PORTAL_LOG_LINES_A_MINUTE);
	assert_lacks(log_text->str, "more lines of the kind \"login: failed\"");
	axis_portal_app_stop(fx->app);
	assert_has(log_text->str, "more lines of the kind \"login: failed\" were not written in the last minute");
}

/* ── Books (add-books-module, stage 7, part 2: the rules P1 to P20) ─ */

#define WHO_BOOKS(limit, left) "{\"name\":\"robin\",\"movies\":{\"limit\":5,\"left\":3,\"window_ends\":1900000000}," \
	"\"seasons\":{\"limit\":10,\"left\":7,\"window_ends\":1900000000}," \
	"\"books\":{\"limit\":" limit ",\"left\":" left ",\"window_ends\":1900000000}}"

#define HELLO_BOOKS "{\"protocol\":1,\"kinds\":[\"movie\",\"series\",\"book\"],\"lists\":[\"popular\"]," \
	"\"show_names\":true}"

#define BOOK(name, state, extra) "{\"id\":11,\"kind\":\"book\",\"name\":\"" name "\",\"year\":1931," \
	"\"overview\":\"Two sisters keep a ledger.\",\"has_poster\":true,\"state\":\"" state "\"" extra "}"
#define BOOK_FACTS ",\"subtitle\":\"A Novel of the Tide\",\"authors\":\"Ann Example, Bo Sample\"," \
	"\"series\":\"Saltmere Cycle, book 3\""
#define TITLE_BOOK "{\"title\":" BOOK("The Saltmere Ledger", "open", BOOK_FACTS ",\"holds\":\"several\"") "}"
#define SEARCH_BOOKS(more, stale) "{\"titles\":[" BOOK("The Saltmere Ledger", "open", BOOK_FACTS) "," \
	"{\"id\":12,\"kind\":\"book\",\"name\":\"Grey Harbor\",\"year\":0,\"overview\":\"\",\"has_poster\":false," \
	"\"state\":\"available\",\"subtitle\":\"\",\"authors\":\"\",\"series\":\"\",\"holds\":\"part\"}]," \
	"\"page\":1,\"more\":" more ",\"stale\":" stale "}"
#define REQUEST_BOOK(name, state, extra) "{\"id\":\"reqBBBBBBBBBBBBBBBBBBB\",\"title\":11,\"kind\":\"book\"," \
	"\"name\":\"" name "\",\"year\":1931,\"seasons\":[],\"state\":\"" state "\",\"mine\":\"made\"," \
	"\"asked_at\":1800000000,\"changed_at\":1800000000" extra "}"
#define REQUESTS_BOOK(state, extra) "{\"requests\":[" REQUEST_BOOK("The Saltmere Ledger", state, extra) "]," \
	"\"page\":1,\"more\":false}"

/* The bodies: each one that may speak of books is one the daemon's reader
 * takes, with and without the word that says so, and says nothing else (P3,
 * P15); what is no body is not written. */
static void
test_wire_books_bodies(void)
{
	g_autofree gchar *proof = fill43("zzProofRobin");
	guint with;

	for (with = 0; with < 2; with++) {
		struct
		{
			AxisPortalOp  op;
			gchar        *body;
		} bodies[] = {
			{ AXIS_PORTAL_HELLO, axis_portal_wire_hello(with == 1) },
			{ AXIS_PORTAL_WHOAMI, axis_portal_wire_whoami(proof, with == 1) },
			{ AXIS_PORTAL_TITLE, axis_portal_wire_title(proof, 11, with == 1) },
			{ AXIS_PORTAL_REQUESTS, axis_portal_wire_requests(proof, 2, with == 1) }
		};
		guint i;

		for (i = 0; i < G_N_ELEMENTS(bodies); i++) {
			g_autoptr(AxisPortalRequest) parsed = axis_portal_request_parse(bodies[i].op, bodies[i].body,
				strlen(bodies[i].body), NULL);

			g_assert_nonnull(parsed);
			g_assert_true(parsed->valid);
			g_assert_cmpint(parsed->books, ==, with);
			g_assert_cmpint(strstr(bodies[i].body, "book") != NULL, ==, with);
			axis_portal_wire_free(bodies[i].body);
		}
	}
	{
		gchar *art = axis_portal_wire_art(proof, 11);
		gchar *search = axis_portal_wire_search(proof, "saltmere", AXIS_PORTAL_KIND_IS_BOOK, 2);
		gchar *request = axis_portal_wire_request(proof, 11, AXIS_PORTAL_KIND_IS_BOOK, AXIS_PORTAL_ASK_ALL, NULL, 0);
		g_autofree gchar *only = g_strdup_printf("{\"proof\":\"%s\",\"id\":11}", proof);
		g_autofree gchar *asks = g_strdup_printf("{\"proof\":\"%s\",\"id\":11,\"kind\":\"book\"}", proof);
		g_autoptr(AxisPortalRequest) parsed = axis_portal_request_parse(AXIS_PORTAL_SEARCH, search, strlen(search), NULL);

		g_assert_cmpstr(art, ==, only);
		g_assert_cmpstr(request, ==, asks);
		g_assert_true(parsed->valid);
		g_assert_cmpint(parsed->kind, ==, AXIS_PORTAL_KIND_BOOK);
		axis_portal_wire_free(art);
		axis_portal_wire_free(search);
		axis_portal_wire_free(request);
	}
	/* There is no list of books. */
	g_assert_null(axis_portal_wire_browse(proof, "popular", AXIS_PORTAL_KIND_IS_BOOK, 1, NULL));
	g_assert_null(axis_portal_wire_search(proof, "saltmere", 3, 1));
	g_assert_null(axis_portal_wire_search(proof, "saltmere", AXIS_PORTAL_KIND_IS_BOOK, 3));
}

/* A title's answer of a book with these texts. */
static AxisPortalTitleInfo *
book_with(
	guint name,
	guint subtitle,
	guint authors,
	guint series,
	guint overview
){
	g_autofree gchar *texts[5] = { NULL };
	g_autofree gchar *json = NULL;
	const guint lengths[5] = { name, subtitle, authors, series, overview };
	AxisPortalTitleInfo *title;
	guint i;

	for (i = 0; i < 5; i++) {
		GString *text = g_string_new(NULL);
		guint k;

		/* (Two bytes each: a length is of characters.) */
		for (k = 0; k < lengths[i]; k++)
			g_string_append(text, "\303\251");
		texts[i] = g_string_free(text, FALSE);
	}
	json = g_strdup_printf("{\"title\":{\"id\":11,\"kind\":\"book\",\"name\":\"%s\",\"year\":0,\"overview\":\"%s\","
		"\"has_poster\":false,\"state\":\"open\",\"subtitle\":\"%s\",\"authors\":\"%s\",\"series\":\"%s\"}}", texts[0],
		texts[4], texts[1], texts[2], texts[3]);
	title = axis_portal_wire_read_title(json, strlen(json));
	for (i = 1; i < 5; i++)
		g_free(g_steal_pointer(&texts[i]));
	return title;
}

/* P8, P12: what is read of a book, and that anything else is refused whole: a
 * text that is longer than the daemon cuts it to, a member that is not a
 * book's or not of a book, and a word that is not one of the fixed ones. */
static void
test_wire_books_answers(void)
{
#define T(extra) "{\"title\":" BOOK("x", "open", extra) "}"
#define THREE ",\"subtitle\":\"a\",\"authors\":\"b\",\"series\":\"c\""
	static const gchar *const refused[] = {
		/* One of the three missing, or of another type; `holds` of no word. */
		T(""), T(",\"subtitle\":\"a\",\"authors\":\"b\""), T(",\"subtitle\":\"a\",\"series\":\"c\""),
		T(",\"authors\":\"b\",\"series\":\"c\""), T(",\"subtitle\":\"a\",\"authors\":[\"b\"],\"series\":\"c\""),
		T(",\"subtitle\":null,\"authors\":\"b\",\"series\":\"c\""), T(THREE ",\"holds\":\"\""),
		T(THREE ",\"holds\":\"two\""), T(THREE ",\"holds\":true"),
		/* What no answer says of a book (P9), and seasons of one. */
		T(THREE ",\"isbn\":\"9780000000019\""), T(THREE ",\"format\":\"epub\""), T(THREE ",\"language\":\"fr\""),
		T(THREE ",\"file\":\"zz\""), T(THREE ",\"seasons\":[]"), T(THREE ",\"authors\":\"b\""),
		"{\"title\":" BOOK("x", "partly_available", THREE) "}",
		/* Of a movie. */
		"{\"title\":{\"id\":3,\"kind\":\"movie\",\"name\":\"x\",\"year\":0,\"overview\":\"\",\"has_poster\":false,"
			"\"state\":\"open\",\"authors\":\"b\"}}",
		"{\"title\":{\"id\":3,\"kind\":\"movie\",\"name\":\"x\",\"year\":0,\"overview\":\"\",\"has_poster\":false,"
			"\"state\":\"open\",\"holds\":\"part\"}}",
		/* A book is looked for from its release, on a day, in a month or in a
		 * year (P11); a movie from a day alone. */
		T(THREE ",\"looks_from\":\"2031-03-09\",\"looks_by\":\"home\""),
		T(THREE ",\"looks_from\":\"2031-03-09\",\"looks_by\":\"cinema\""),
		T(THREE ",\"looks_from\":\"2031-13\",\"looks_by\":\"release\""),
		T(THREE ",\"looks_from\":\"2031-00\",\"looks_by\":\"release\""),
		T(THREE ",\"looks_from\":\"2031-3\",\"looks_by\":\"release\""),
		T(THREE ",\"looks_from\":\"20313\",\"looks_by\":\"release\""),
		T(THREE ",\"looks_from\":\"31\",\"looks_by\":\"release\""),
		T(THREE ",\"looks_from\":\"0000\",\"looks_by\":\"release\""),
		T(THREE ",\"looks_from\":\"2031-02-30\",\"looks_by\":\"release\""),
		T(THREE ",\"looks_from\":\"2031\""),
		MOVIE_LOOKS(",\"looks_from\":\"2031\",\"looks_by\":\"release\""),
		MOVIE_LOOKS(",\"looks_from\":\"2031-03\",\"looks_by\":\"release\""), NULL
	};
	static const gchar *const requests[] = {
		REQUESTS_BOOK("waiting", ""), REQUESTS_BOOK("waiting", ",\"authors\":7"),
		REQUESTS_BOOK("waiting", ",\"authors\":\"b\",\"have\":1,\"of\":2"),
		REQUESTS_BOOK("partly_available", ",\"authors\":\"b\""),
		REQUESTS_BOOK("waiting", ",\"authors\":\"b\",\"looks_from\":\"2031\",\"looks_by\":\"release\""),
		REQUESTS_BOOK("approved", ",\"authors\":\"b\",\"looks_from\":\"2031-03-09\",\"looks_by\":\"home\""),
		REQUESTS_BOOK("waiting", ",\"authors\":\"b\",\"wait_reason\":\"same_book\""),
		REQUESTS_BOOK("waiting", ",\"authors\":\"b\",\"subtitle\":\"a\""), REQUESTS(",\"authors\":\"b\""), NULL
	};
	static const gchar *const bad_whos[] = {
		"{\"name\":\"robin\",\"movies\":{\"limit\":5,\"left\":3,\"window_ends\":1},\"seasons\":{\"limit\":1,\"left\":1,"
			"\"window_ends\":1},\"books\":5}",
		"{\"name\":\"robin\",\"movies\":{\"limit\":5,\"left\":3,\"window_ends\":1},\"seasons\":{\"limit\":1,\"left\":1,"
			"\"window_ends\":1},\"books\":{\"limit\":1,\"left\":1}}", NULL
	};
	g_autoptr(AxisPortalTitleInfo) title = axis_portal_wire_read_title(LIT(TITLE_BOOK));
	g_autoptr(AxisPortalTitles) titles = axis_portal_wire_read_titles(LIT(SEARCH_BOOKS("true", "false")), TRUE, 1);
	g_autoptr(AxisPortalWho) who = axis_portal_wire_read_whoami(LIT(WHO_BOOKS("5", "4")));
	g_autoptr(AxisPortalWho) before = axis_portal_wire_read_whoami(LIT(WHO_ROBIN));
	g_autoptr(AxisPortalWho) copy = NULL;
	g_autoptr(AxisPortalHello) hello = axis_portal_wire_read_hello(LIT(HELLO_BOOKS));
	AxisPortalRefusal refusal;
	guint i;

	g_assert_nonnull(title);
	g_assert_cmpint(title->kind, ==, AXIS_PORTAL_KIND_IS_BOOK);
	g_assert_cmpstr(title->subtitle, ==, "A Novel of the Tide");
	g_assert_cmpstr(title->authors, ==, "Ann Example, Bo Sample");
	g_assert_cmpstr(title->series, ==, "Saltmere Cycle, book 3");
	g_assert_cmpint(title->holds, ==, AXIS_PORTAL_HOLDS_SEVERAL);
	g_assert_nonnull(titles);
	g_assert_cmpuint(titles->titles->len, ==, 2);
	g_assert_nonnull(who);
	g_assert_true(who->has_books);
	g_assert_cmpuint(who->books.left, ==, 4);
	copy = axis_portal_who_copy(who);
	g_assert_true(copy->has_books && copy->books.limit == 5);
	g_assert_nonnull(before);
	g_assert_false(before->has_books);
	g_assert_nonnull(hello);
	g_assert_true(hello->movies && hello->series && hello->books);
	g_assert_null(axis_portal_wire_read_hello(LIT("{\"protocol\":1,\"kinds\":[\"book\",\"book\"],\"lists\":[],"
		"\"show_names\":true}")));

	for (i = 0; refused[i] != NULL; i++) {
		AxisPortalTitleInfo *read = axis_portal_wire_read_title(refused[i], strlen(refused[i]));

		if (read != NULL)
			g_error("this answer of title was read: %s", refused[i]);
	}
	for (i = 0; requests[i] != NULL; i++) {
		AxisPortalRequests *read = axis_portal_wire_read_requests(requests[i], strlen(requests[i]), 1);

		if (read != NULL)
			g_error("this answer of requests was read: %s", requests[i]);
	}
	for (i = 0; bad_whos[i] != NULL; i++)
		g_assert_null(axis_portal_wire_read_whoami(bad_whos[i], strlen(bad_whos[i])));

	/* P12: each text as long as it may be, and each one character longer. */
	{
		const guint most[5] = { 300, 200, 200, 200, 600 };

		for (i = 0; i <= 5; i++) {
			g_autoptr(AxisPortalTitleInfo) read = book_with(most[0] + (i == 0 ? 1 : 0), most[1] + (i == 1 ? 1 : 0),
				most[2] + (i == 2 ? 1 : 0), most[3] + (i == 3 ? 1 : 0), most[4] + (i == 4 ? 1 : 0));

			g_assert_cmpint(read != NULL, ==, i == 5);
		}
	}
	g_assert_true(axis_portal_wire_read_refusal(LIT("{\"error\":\"books-limit\",\"message\":\"x\",\"wait\":20}"),
		&refusal));
	g_assert_cmpint(refusal.why, ==, AXIS_PORTAL_REFUSED_BOOKS_LIMIT);
#undef T
#undef THREE
}

/* P20: the seeds of the two fuzz targets that speak of books are bodies and
 * answers that are taken, so that the fuzzer starts from every member a book
 * adds; and every such member is in one of them. */
static void
test_wire_books_seeds(void)
{
	static const gchar *const bodies[] = {
		"hello-books", "whoami-books", "search-book", "title-books", "request-book", "requests-books", NULL
	};
	static const gchar *const answers[] = {
		"hello-books", "whoami-books", "search-books", "title-book", "title-book-year", "asked-book", "requests-books",
		"refusal-books", NULL
	};
	static const gchar *const members[] = {
		"\"books\":", "\"subtitle\":", "\"authors\":", "\"series\":", "\"holds\":\"several\"", "\"holds\":\"part\"",
		"\"looks_from\":\"2031\"", "\"looks_from\":\"2031-03\"", "\"looks_from\":\"2031-03-09\"", "\"kind\":\"book\"", NULL
	};
	g_autoptr(GString) all = g_string_new(NULL);
	guint i;

	for (i = 0; bodies[i] != NULL; i++) {
		g_autofree gchar *path = g_strconcat("tests/fuzz/corpus/fuzz-portal-body/", bodies[i], NULL);
		g_autofree gchar *text = NULL;
		g_autoptr(AxisPortalRequest) parsed = NULL;

		g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
		parsed = axis_portal_request_parse((AxisPortalOp)(text[0] - '0'), text + 1, strlen(text + 1), NULL);
		if (parsed == NULL || !parsed->valid)
			g_error("the seed %s is not a body that is taken", bodies[i]);
	}
	for (i = 0; answers[i] != NULL; i++) {
		g_autofree gchar *path = g_strconcat("tests/fuzz/corpus/fuzz-portal-answer/", answers[i], NULL);
		g_autofree gchar *text = NULL;
		g_autoptr(AxisPortalHello) hello = NULL;
		g_autoptr(AxisPortalWho) who = NULL;
		g_autoptr(AxisPortalTitles) titles = NULL;
		g_autoptr(AxisPortalTitleInfo) title = NULL;
		g_autoptr(AxisPortalAsked) made = NULL;
		g_autoptr(AxisPortalRequests) requests = NULL;
		AxisPortalRefusal refusal;
		gboolean taken = FALSE;
		gsize length;

		g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
		length = strlen(text + 1);
		switch (text[0]) {
		case '0':
			taken = (hello = axis_portal_wire_read_hello(text + 1, length)) != NULL && hello->books;
			break;
		case '2':
			taken = (who = axis_portal_wire_read_whoami(text + 1, length)) != NULL && who->has_books;
			break;
		case '3':
			taken = (titles = axis_portal_wire_read_titles(text + 1, length, TRUE, 1)) != NULL;
			break;
		case '5':
			taken = (title = axis_portal_wire_read_title(text + 1, length)) != NULL;
			break;
		case '6':
			taken = (made = axis_portal_wire_read_asked(text + 1, length)) != NULL && made->has_books;
			break;
		case '7':
			taken = (requests = axis_portal_wire_read_requests(text + 1, length, 1)) != NULL;
			break;
		default:
			taken = axis_portal_wire_read_refusal(text + 1, length, &refusal) &&
				refusal.why == AXIS_PORTAL_REFUSED_BOOKS_LIMIT;
			break;
		}
		if (!taken)
			g_error("the seed %s is not an answer that is read", answers[i]);
		g_string_append(all, text);
	}
	for (i = 0; members[i] != NULL; i++)
		assert_has(all->str, members[i]);
}

/* The stand-in is a daemon that knows books, for robin. */
static void
knows_books(Fixture *fx)
{
	script(fx, "hello", 200, HELLO_BOOKS);
	script(fx, "whoami", 200, WHO_BOOKS("5", "4"));
	script(fx, "title", 200, TITLE_BOOK);
	script(fx, "search", 200, SEARCH_BOOKS("true", "false"));
	script(fx, "requests", 200, REQUESTS_BOOK("waiting", ",\"authors\":\"Ann Example, Bo Sample\""));
	script(fx, "request", 200, "{\"outcome\":\"made\",\"request\":" REQUEST_BOOK("The Saltmere Ledger", "waiting",
		",\"authors\":\"Ann Example, Bo Sample\"") ",\"left_out\":[],\"followed\":0,"
		"\"movies\":{\"limit\":5,\"left\":3,\"window_ends\":1900000000},"
		"\"seasons\":{\"limit\":10,\"left\":7,\"window_ends\":1900000000},"
		"\"books\":{\"limit\":5,\"left\":3,\"window_ends\":1900000000}}");
}

/* What the last call of @op was asked with, which the daemon's own reader
 * takes. */
static const gchar *
body_of(
	Fixture     *fx,
	const gchar *op
){
	const Call *call = last_call(fx, op);

	g_assert_nonnull(call);
	if (!call->valid)
		g_error("the daemon's reader refuses the body of %s: %s", op, call->body);
	return call->body;
}

/* P1, P5: the Books tab beside Movies and TV while `hello` lists the kind, a
 * search box and no list; and none of it while it does not. */
static void
test_books_tab(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *cookie = login_robin(fx);
	AxisTestReply reply;
	guint browsed;

	knows_books(fx);
	reply = get(fx, "/", cookie);
	assert_status(&reply, 200);
	assert_has(reply.body, ">Movies</a><a href=\"/?kind=series\">TV</a><a href=\"/?kind=book\">Books</a></nav>");
	assert_has(reply.body, "Books: 4 of 5 left.");
	axis_test_reply_clear(&reply);
	assert_has(body_of(fx, "hello"), "{\"books\":true}");
	browsed = asked(fx, "browse");
	reply = get(fx, "/?kind=book", cookie);
	assert_status(&reply, 200);
	assert_headers(&reply);
	assert_has(reply.body, "<a class=\"here\" href=\"/?kind=book\">Books</a>");
	assert_has(reply.body, "Type a book&#39;s title, its author, or both, and press Search.");
	assert_has(reply.body, "<form class=\"search\" method=\"get\" action=\"/search\"><input type=\"hidden\" name=\"kind\" "
		"value=\"book\">");
	/* No list, no title, no script; the search is made by the button. */
	assert_lacks(reply.body, "tabs lists");
	assert_lacks(reply.body, "class=\"cards\"");
	assert_lacks(reply.body, "<script");
	assert_lacks(reply.body, " onchange");
	assert_lacks(reply.body, " hx-");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(asked(fx, "browse"), ==, browsed);
	g_assert_cmpuint(asked(fx, "search"), ==, 0);
	/* The search page offers the kind. */
	reply = get(fx, "/search", cookie);
	assert_has(reply.body, "<option value=\"book\">Books</option>");
	axis_test_reply_clear(&reply);
	/* Books alone can be asked for. */
	script(fx, "hello", 200, "{\"protocol\":1,\"kinds\":[\"book\"],\"lists\":[],\"show_names\":true}");
	reply = get(fx, "/", cookie);
	assert_status(&reply, 200);
	assert_has(reply.body, "press Search.");
	assert_lacks(reply.body, ">Movies</a>");
	axis_test_reply_clear(&reply);

	/* Books is off: no tab, no kind to choose, no quota; an address that was
	 * kept is answered here, and the daemon is asked for no book. */
	script(fx, "hello", 200, "{\"protocol\":1,\"kinds\":[\"movie\",\"series\"],\"lists\":[\"popular\"],"
		"\"show_names\":true}");
	script(fx, "whoami", 200, WHO_ROBIN);
	axis_portal_app_set_time_offset(fx->app, (gint64)(AXIS_PORTAL_WHO_SECONDS + 1) * G_USEC_PER_SEC);
	{
		static const gchar *const pages[] = { "/", "/?kind=book", "/search", NULL };
		g_autofree gchar *csrf = NULL;
		g_autofree gchar *form = NULL;
		guint i;

		for (i = 0; pages[i] != NULL; i++) {
			reply = get(fx, pages[i], cookie);
			assert_status(&reply, 200);
			assert_lacks(reply.body, "Books");
			assert_lacks(reply.body, "book");
			csrf = csrf != NULL ? csrf : hidden_value(reply.body, "_csrf");
			axis_test_reply_clear(&reply);
		}
		reply = get(fx, "/search?q=saltmere&kind=book", cookie);
		assert_status(&reply, 409);
		assert_has(reply.body, "Books cannot be requested at the moment.");
		axis_test_reply_clear(&reply);
		form = g_strdup_printf("_csrf=%s&kind=book", csrf);
		reply = post(fx, "/title/11/request", cookie, form);
		assert_status(&reply, 409);
		axis_test_reply_clear(&reply);
		g_assert_cmpuint(asked(fx, "search"), ==, 0);
		g_assert_cmpuint(asked(fx, "request"), ==, 0);
	}
	/* Switched off within the half minute that `whoami` is kept: the daemon
	 * says so, and the page says it plainly. */
	knows_books(fx);
	axis_portal_app_set_time_offset(fx->app, 2 * (gint64)(AXIS_PORTAL_WHO_SECONDS + 1) * G_USEC_PER_SEC);
	reply = get(fx, "/search", cookie);
	axis_test_reply_clear(&reply);
	script(fx, "search", 409, "{\"error\":\"kind-off\",\"message\":\"books cannot be requested here\"}");
	reply = get(fx, "/search?q=saltmere&kind=book", cookie);
	assert_status(&reply, 409);
	assert_has(reply.body, "That cannot be requested at the moment.");
	axis_test_reply_clear(&reply);
}

/* Every address a page links to or posts to is one the portal had before. */
static void
assert_links(const gchar *html)
{
	static const gchar *const known[] = {
		"/\"", "/?", "/search", "/requests", "/title/11\"", "/title/12\"", "/title/11/request\"", "/logout\"",
		"/static/", "/art/11\"", "/requests/reqBBBBBBBBBBBBBBBBBBB/withdraw\"", NULL
	};
	static const gchar *const attributes[] = { "href=\"", "src=\"", "action=\"", NULL };
	guint a;

	for (a = 0; attributes[a] != NULL; a++) {
		const gchar *at = html;

		while ((at = strstr(at, attributes[a])) != NULL) {
			gboolean found = FALSE;
			guint i;

			at += strlen(attributes[a]);
			for (i = 0; known[i] != NULL; i++)
				found = found || g_str_has_prefix(at, known[i]);
			if (!found)
				g_error("a page leads to %.60s", at);
		}
	}
}

/* A person searches for a book, opens it, asks for it, and finds it in My
 * requests.  P3: what is sent.  P7: nothing to read, open or download.  P8,
 * P13, P14: what the pages say. */
static void
test_books_pages(Fixture *fx, gconstpointer data)
{
	static const gchar *const never[] = { "Read", "Download<", "download=", "/file", "/books", "epub", "Send", NULL };
	g_autofree gchar *cookie = login_robin(fx);
	g_autofree gchar *csrf = NULL;
	g_autofree gchar *form = NULL;
	g_autoptr(GString) all = g_string_new(NULL);
	AxisTestReply reply;
	guint i;

	knows_books(fx);
	reply = get(fx, "/search?kind=book&q=saltmere+ledger", cookie);
	assert_status(&reply, 200);
	assert_has(body_of(fx, "search"), ",\"query\":\"saltmere ledger\",\"kind\":\"book\",\"page\":1}");
	assert_has(reply.body, "<option value=\"book\" selected>Books</option>");
	assert_has(reply.body, "value=\"saltmere ledger\"");
	assert_has(reply.body, "<span class=\"name\">The Saltmere Ledger</span></a><span class=\"by\">Ann Example, Bo Sample"
		"</span><span class=\"facts\">Book, 1931</span>");
	assert_has(reply.body, "<span class=\"holds\">Part of a book</span>");
	assert_has(reply.body, "/search?q=saltmere%20ledger&amp;kind=book&amp;page=2\">More</a>");
	assert_lacks(reply.body, "did not answer");
	g_string_append(all, reply.body);
	axis_test_reply_clear(&reply);
	/* P14: said when the provider was not asked, or gave nothing. */
	script(fx, "search", 200, SEARCH_BOOKS("false", "true"));
	reply = get(fx, "/search?kind=book&q=saltmere", cookie);
	assert_has(reply.body, "The details provider did not answer.");
	axis_test_reply_clear(&reply);

	reply = get(fx, "/title/11", cookie);
	assert_status(&reply, 200);
	assert_has(body_of(fx, "title"), ",\"id\":11,\"books\":true}");
	assert_has(reply.body, "<h1>The Saltmere Ledger</h1><p class=\"subtitle\">A Novel of the Tide</p>"
		"<p class=\"by\">By Ann Example, Bo Sample</p><p class=\"facts\">Book, 1931 ");
	assert_has(reply.body, "<p class=\"facts\">Saltmere Cycle, book 3</p><p class=\"holds\">Several books in one</p>");
	assert_has(reply.body, "Request this book");
	assert_has(reply.body, "You can ask for 4 more of 5 books until ");
	csrf = hidden_value(reply.body, "_csrf");
	g_string_append(all, reply.body);
	axis_test_reply_clear(&reply);

	/* The number and the kind, and nothing else a form could hold. */
	{
		static const gchar *const refused[] = {
			"&what=all", "&season=1", "&format=epub", "&profile=1", "&folder=1", "&isbn=9780000000019", "&user=sam",
			"&note=please", "&kind=book", NULL
		};

		for (i = 0; refused[i] != NULL; i++) {
			g_autofree gchar *bad = g_strdup_printf("_csrf=%s&kind=book%s", csrf, refused[i]);

			reply = post(fx, "/title/11/request", cookie, bad);
			assert_status(&reply, 400);
			axis_test_reply_clear(&reply);
		}
		g_assert_cmpuint(asked(fx, "request"), ==, 0);
	}
	form = g_strdup_printf("_csrf=%s&kind=book", csrf);
	reply = post(fx, "/title/11/request", cookie, form);
	assert_status(&reply, 303);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/title/11");
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *only = g_strdup_printf("{\"proof\":\"%s\",\"id\":11,\"kind\":\"book\"}", fx->robin);

		g_assert_cmpstr(body_of(fx, "request"), ==, only);
	}
	script(fx, "title", 200, "{\"title\":" BOOK("The Saltmere Ledger", "requested", BOOK_FACTS ",\"asked_by\":\"robin\"")
		"}");
	reply = get(fx, "/title/11", cookie);
	assert_has(reply.body, "Your request is made. It waits for the administrator.");
	assert_has(reply.body, "Asked by robin");
	/* What is left is what that answer said. */
	assert_has(reply.body, "Books: 3 of 5 left.");
	assert_has(reply.body, "Follow this request");
	g_string_append(all, reply.body);
	axis_test_reply_clear(&reply);

	reply = get(fx, "/requests", cookie);
	assert_status(&reply, 200);
	assert_has(body_of(fx, "requests"), ",\"page\":1,\"books\":true}");
	assert_has(reply.body, "The Saltmere Ledger</a> (1931) <span class=\"by\">Ann Example, Bo Sample</span></td><td>Book"
		"</td>");
	assert_has(reply.body, "/requests/reqBBBBBBBBBBBBBBBBBBB/withdraw");
	g_string_append(all, reply.body);
	axis_test_reply_clear(&reply);

	/* A book that is in the library says so, and offers nothing. */
	script(fx, "title", 200, "{\"title\":" BOOK("The Saltmere Ledger", "available", BOOK_FACTS) "}");
	reply = get(fx, "/title/11", cookie);
	assert_has(reply.body, "In the library");
	assert_lacks(reply.body, "<form class=\"ask\"");
	g_string_append(all, reply.body);
	axis_test_reply_clear(&reply);
	for (i = 0; never[i] != NULL; i++)
		assert_lacks(all->str, never[i]);
	assert_links(all->str);

	/* A person whose limit for books is none. */
	script(fx, "title", 200, TITLE_BOOK);
	script(fx, "whoami", 200, WHO_BOOKS("0", "0"));
	axis_portal_app_set_time_offset(fx->app, (gint64)(AXIS_PORTAL_WHO_SECONDS + 1) * G_USEC_PER_SEC);
	reply = get(fx, "/title/11", cookie);
	assert_has(reply.body, "You cannot ask for books.");
	assert_has(reply.body, "Books: none.");
	assert_lacks(reply.body, "<form class=\"ask\"");
	axis_test_reply_clear(&reply);
}

/* P11: a book that is not out, no nearer than the provider says. */
static void
test_books_not_out(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *looks;
		const gchar *page;
		const gchar *request;
	} dates[] = {
		{ ",\"looks_from\":\"2031\",\"looks_by\":\"release\"", "Not out yet. It is expected in 2031, and Axis looks for it "
		  "from then on.", "Axis looks for it when it is out, expected in 2031." },
		{ ",\"looks_from\":\"2031-03\",\"looks_by\":\"release\"", "Not out yet. It is expected in March 2031, and Axis "
		  "looks for it from then on.", "Axis looks for it when it is out, expected in March 2031." },
		{ ",\"looks_from\":\"2031-03-09\",\"looks_by\":\"release\"", "Not out yet. It is expected on 2031-03-09, and Axis "
		  "looks for it from then on.", "Axis looks for it when it is out, expected on 2031-03-09." },
		{ ",\"looks_from\":\"\",\"looks_by\":\"none\"", "Not out yet, and no release date is known.",
		  "no date is known yet." }
	};
	g_autofree gchar *cookie = login_robin(fx);
	AxisTestReply reply;
	guint i;

	knows_books(fx);
	for (i = 0; i < G_N_ELEMENTS(dates); i++) {
		g_autofree gchar *title = g_strdup_printf("{\"title\":" BOOK("The Saltmere Ledger", "open", BOOK_FACTS "%s") "}",
			dates[i].looks);
		g_autofree gchar *requests = g_strdup_printf(REQUESTS_BOOK("approved", ",\"authors\":\"\"%s"), dates[i].looks);

		script(fx, "title", 200, title);
		script(fx, "requests", 200, requests);
		reply = get(fx, "/title/11", cookie);
		assert_status(&reply, 200);
		assert_has(reply.body, dates[i].page);
		axis_test_reply_clear(&reply);
		reply = get(fx, "/requests", cookie);
		assert_status(&reply, 200);
		assert_has(reply.body, dates[i].request);
		axis_test_reply_clear(&reply);
	}
}

/* P12: no text of a book becomes markup, a link or a header. */
static void
test_books_text(Fixture *fx, gconstpointer data)
{
#define EVIL "zz\\\"><a href=//evil.example.net>&\\r\\nSet-Cookie: zz=1<script>"
#define EVIL_FACTS ",\"subtitle\":\"" EVIL "\",\"authors\":\"" EVIL "\",\"series\":\"" EVIL "\""
	g_autofree gchar *cookie = login_robin(fx);
	static const gchar *const pages[] = { "/title/11", "/search?q=zz&kind=book", "/requests", NULL };
	AxisTestReply reply;
	guint i;

	knows_books(fx);
	script(fx, "title", 200, "{\"title\":" BOOK(EVIL, "open", EVIL_FACTS) "}");
	script(fx, "search", 200, "{\"titles\":[" BOOK(EVIL, "open", EVIL_FACTS) "],\"page\":1,\"more\":false,\"stale\":false}");
	script(fx, "requests", 200, "{\"requests\":[" REQUEST_BOOK(EVIL, "waiting", ",\"authors\":\"" EVIL "\"") "],"
		"\"page\":1,\"more\":false}");
	for (i = 0; pages[i] != NULL; i++) {
		reply = get(fx, pages[i], cookie);
		assert_status(&reply, 200);
		assert_headers(&reply);
		assert_lacks(reply.body, "<script");
		assert_lacks(reply.body, "<a href=//evil");
		assert_has(reply.body, "zz&quot;&gt;&lt;a href=//evil.example.net&gt;&amp;  Set-Cookie: zz=1&lt;script&gt;");
		g_assert_null(axis_test_reply_header(&reply, "Set-Cookie"));
		axis_test_reply_clear(&reply);
	}
}

/* P18: a search that a limit refuses is the search page again, with what was
 * typed and when to try again. */
static void
test_books_limit(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *cookie = login_robin(fx);
	AxisTestReply reply;
	guint i;

	knows_books(fx);
	script(fx, "search", 429, "{\"error\":\"books-limit\",\"message\":\"zz\",\"wait\":20}");
	reply = get(fx, "/search?kind=book&q=saltmere+%22ledger%22", cookie);
	assert_status(&reply, 429);
	assert_headers(&reply);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Retry-After"), ==, "20");
	assert_has(reply.body, "<p class=\"notice\">Axis cannot look up more books for you right now. Try again in 20 seconds."
		"</p>");
	assert_has(reply.body, "value=\"saltmere &quot;ledger&quot;\"");
	assert_has(reply.body, "<option value=\"book\" selected>Books</option>");
	assert_lacks(reply.body, "zz");
	assert_lacks(reply.body, "Nothing was found");
	axis_test_reply_clear(&reply);
	/* The rest of the day is hours. */
	script(fx, "search", 429, "{\"error\":\"books-limit\",\"message\":\"zz\",\"wait\":25000}");
	reply = get(fx, "/search?kind=book&q=saltmere", cookie);
	assert_status(&reply, 429);
	assert_has(reply.body, "right now. Try again in 7 hours.");
	axis_test_reply_clear(&reply);
	/* The portal's own count of the session's searches: the same page. */
	script(fx, "search", 200, SEARCH_BOOKS("false", "false"));
	for (i = 2; i < AXIS_PORTAL_SEARCHES_A_MINUTE_HERE; i++) {
		reply = get(fx, "/search?kind=book&q=saltmere", cookie);
		assert_status(&reply, 200);
		axis_test_reply_clear(&reply);
	}
	reply = get(fx, "/search?kind=book&q=saltmere", cookie);
	assert_status(&reply, 429);
	assert_has(reply.body, "There were too many searches. Try again in ");
	assert_has(reply.body, "value=\"saltmere\"");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(asked(fx, "search"), ==, AXIS_PORTAL_SEARCHES_A_MINUTE_HERE);
	/* P19: a request refused by a limit, in plain words. */
	{
		g_autofree gchar *csrf = csrf_of(fx, cookie);
		g_autofree gchar *form = g_strdup_printf("_csrf=%s&kind=book", csrf);

		script(fx, "request", 429, "{\"error\":\"quota\",\"message\":\"zz\",\"wait\":3600}");
		reply = post(fx, "/title/11/request", cookie, form);
		assert_status(&reply, 429);
		assert_has(reply.body, "You have reached your limit for now. Try again in 60 minutes.");
		axis_test_reply_clear(&reply);
	}
}

/* Found by the review of books in the portal: a session that waits (the
 * daemon refused it by the person's limit a moment ago) while the portal does
 * not know whose it is answered a search with the plain page and lost what was
 * typed; it is the search page again, as every other refusal of a search. */
static void
test_books_waiting_search(Fixture *fx, gconstpointer data)
{
	static const gchar path[] = "/search?q=zq-typed&kind=book";
	g_autofree gchar *cookie = login_robin(fx);
	AxisTestReply reply;

	/* whoami itself is refused: the person is not known here. */
	script(fx, "whoami", 429, "{\"error\":\"person-limit\",\"message\":\"x\",\"wait\":7}");
	reply = get(fx, path, cookie);
	assert_status(&reply, 429);
	axis_test_reply_clear(&reply);
	/* The session waits now, and still nobody is known: the same page, with
	 * what was typed, and the time to wait. */
	reply = get(fx, path, cookie);
	assert_status(&reply, 429);
	g_assert_nonnull(axis_test_reply_header(&reply, "Retry-After"));
	assert_has(reply.body, "There were too many requests. Try again in ");
	assert_has(reply.body, "value=\"zq-typed\"");
	axis_test_reply_clear(&reply);
	/* Another page of the same session is still the plain refusal. */
	reply = get(fx, "/requests", cookie);
	assert_status(&reply, 429);
	assert_lacks(reply.body, "zq-typed");
	axis_test_reply_clear(&reply);
}

/* P2: a portal of after with a daemon of before.  The stand-in refuses a body
 * with a member it does not define, in that daemon's own words
 * (tests/fixtures/portal/before-books.txt), and answers the others as it did.
 * Every page is what it was; no page speaks of books; and the second call is
 * not spent on every page. */
static void
test_books_daemon_of_before(Fixture *fx, gconstpointer data)
{
	static const gchar *const pages[] = { "/", "/title/3", "/title/7", "/requests", "/search?q=lantern", NULL };
	g_autofree gchar *cookie = NULL;
	g_autofree gchar *csrf = NULL;
	g_autofree gchar *form = NULL;
	AxisTestReply reply;
	guint before;
	guint i;

	{
		g_autofree gchar *recorded = NULL;

		g_assert_true(g_file_get_contents("tests/fixtures/portal/before-books.txt", &recorded, NULL, NULL));
		assert_has(recorded, "\n< 422 " NOT_DEFINED "\n");
	}
	fx->before_books = TRUE;
	cookie = login_robin(fx);
	for (i = 0; pages[i] != NULL; i++) {
		before = asked(fx, NULL);
		reply = get(fx, pages[i], cookie);
		assert_status(&reply, 200);
		assert_lacks(reply.body, "Books");
		assert_lacks(reply.body, "book");
		csrf = csrf != NULL ? csrf : hidden_value(reply.body, "_csrf");
		axis_test_reply_clear(&reply);
		/* The first page finds it out, with its first call. */
		if (i == 0) {
			g_assert_cmpuint(asked(fx, "whoami"), ==, 2);
			g_assert_cmpuint(asked(fx, "hello"), ==, 1);
		} else {
			g_assert_cmpuint(asked(fx, NULL), ==, before + 1);
		}
	}
	form = g_strdup_printf("_csrf=%s&kind=movie", csrf);
	reply = post(fx, "/title/3/request", cookie, form);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *withdraw = g_strdup_printf("_csrf=%s", csrf);

		reply = post(fx, "/requests/reqAAAAAAAAAAAAAAAAAAA/withdraw", cookie, withdraw);
		assert_status(&reply, 303);
		axis_test_reply_clear(&reply);
	}
	reply = get(fx, "/search?q=saltmere&kind=book", cookie);
	assert_status(&reply, 409);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(count_of(log_text->str, "the daemon is of a version whose portal API has no books"), ==, 1);
	assert_lacks(log_text->str, "could not be read");

	/* Each of the operations finds it out by itself, and asks twice then:
	 * who it is was asked just before the time passed, and is kept. */
	{
		static const gchar *const firsts[] = { "/requests", "/title/3", "/", "/title/4" };
		static const gchar *const ops[] = { "requests", "title", "hello", "title" };
		gint64 found_us = 0;

		for (i = 0; i < G_N_ELEMENTS(firsts); i++) {
			axis_portal_app_set_time_offset(fx->app, found_us + (AXIS_PORTAL_NO_BOOKS_SECONDS - 10) * G_USEC_PER_SEC);
			reply = get(fx, "/search", cookie);
			assert_status(&reply, 200);
			axis_test_reply_clear(&reply);
			before = asked(fx, ops[i]);
			found_us += (AXIS_PORTAL_NO_BOOKS_SECONDS + 10) * G_USEC_PER_SEC;
			axis_portal_app_set_time_offset(fx->app, found_us);
			reply = get(fx, firsts[i], cookie);
			assert_status(&reply, i == 3 ? 404 : 200);
			axis_test_reply_clear(&reply);
			g_assert_cmpuint(asked(fx, ops[i]), ==, before + 2);
		}
	}

	/* The daemon is updated: its books are offered once the time has passed,
	 * with no restart of the portal. */
	fx->before_books = FALSE;
	knows_books(fx);
	reply = get(fx, "/", cookie);
	axis_test_reply_clear(&reply);
	g_assert_cmpstr(body_of(fx, "hello"), ==, "{}");
	axis_portal_app_set_time_offset(fx->app, 10 * (gint64)(AXIS_PORTAL_NO_BOOKS_SECONDS + AXIS_PORTAL_WHO_SECONDS) *
		G_USEC_PER_SEC);
	reply = get(fx, "/", cookie);
	assert_status(&reply, 200);
	assert_has(reply.body, "<a href=\"/?kind=book\">Books</a>");
	axis_test_reply_clear(&reply);
	g_assert_cmpstr(body_of(fx, "hello"), ==, "{\"books\":true}");

	/* A 422 that is not about the member is no daemon of before: it is asked
	 * once more, and the answer is what it is. */
	script(fx, "title", 422, "{\"error\":\"invalid\",\"message\":\"zz\"}");
	before = asked(fx, "title");
	reply = get(fx, "/title/11", cookie);
	assert_status(&reply, 400);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(asked(fx, "title"), ==, before + 2);
	reply = get(fx, "/", cookie);
	assert_has(reply.body, "<a href=\"/?kind=book\">Books</a>");
	axis_test_reply_clear(&reply);
}

/* P20: no line of the portal's log carries what was typed, a book's title or
 * an author; a line names the title's number. */
static void
test_books_log(Fixture *fx, gconstpointer data)
{
	static const gchar *const paths[] = {
		"/?kind=book", "/search?kind=book&q=zz-typed-words", "/title/11", "/requests", NULL
	};
	g_autofree gchar *cookie = login_robin(fx);
	g_autofree gchar *csrf = NULL;
	g_autofree gchar *form = NULL;
	AxisTestReply reply;
	guint i;

	knows_books(fx);
	for (i = 0; paths[i] != NULL; i++) {
		reply = get(fx, paths[i], cookie);
		assert_status(&reply, 200);
		csrf = csrf != NULL ? csrf : hidden_value(reply.body, "_csrf");
		axis_test_reply_clear(&reply);
	}
	form = g_strdup_printf("_csrf=%s&kind=book", csrf);
	reply = post(fx, "/title/11/request", cookie, form);
	assert_status(&reply, 303);
	axis_test_reply_clear(&reply);
	/* Refused, not read, and from another site: lines of their own. */
	script(fx, "search", 429, "{\"error\":\"books-limit\",\"message\":\"zz-daemon-words\",\"wait\":20}");
	reply = get(fx, "/search?kind=book&q=zz-typed-words", cookie);
	axis_test_reply_clear(&reply);
	script(fx, "search", 200, "{\"titles\":[{\"id\":11,\"name\":\"The Saltmere Ledger\"}]}");
	reply = get(fx, "/search?kind=book&q=zz-typed-words", cookie);
	assert_status(&reply, 503);
	axis_test_reply_clear(&reply);
	{
		static const gchar *const cross_site[] = { "Sec-Fetch-Site", "cross-site", NULL };

		reply = send_from(fx, "GET", "/search?kind=book&q=zz-typed-words", cookie, NULL, NULL, cross_site);
		assert_status(&reply, 403);
		axis_test_reply_clear(&reply);
	}
	assert_has(log_text->str, "request: robin asked for title 11: made\n");
	assert_lacks(log_text->str, "zz-typed");
	assert_lacks(log_text->str, "zz-daemon");
	assert_lacks(log_text->str, "Saltmere");
	assert_lacks(log_text->str, "Ann Example");
	assert_lacks(log_text->str, "Novel of the Tide");
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/portal/config/unknown-key", test_config_unknown_key);
	g_test_add_func("/portal/config/plain-http-refused", test_config_plain_http);
	g_test_add_func("/portal/config/service-links", test_config_service_links);
	g_test_add_func("/portal/config/log-files", test_config_log_files);
	g_test_add_func("/portal/wire/bodies", test_wire_bodies);
	g_test_add_func("/portal/wire/answers", test_wire_answers);
	g_test_add_func("/portal/wire/looks", test_wire_looks);
	g_test_add_func("/portal/wire/books/bodies", test_wire_books_bodies);
	g_test_add_func("/portal/wire/books/p8-p12-answers", test_wire_books_answers);
	g_test_add_func("/portal/wire/books/p20-seeds", test_wire_books_seeds);
	g_test_add_func("/portal/form/reader", test_form_reader);
	g_test_add_func("/portal/form/came-from", test_form_came_from);

#define ADD(path, mode, func) \
	g_test_add(path, Fixture, GINT_TO_POINTER(mode), fixture_setup, func, fixture_teardown)

	ADD("/portal/pages/daemon-away", MODE_PROXY, test_daemon_away);
	ADD("/portal/pages/without-session", MODE_PROXY, test_without_session);
	ADD("/portal/pages/two-session-cookies", MODE_PROXY, test_two_session_cookies);
	ADD("/portal/pages/probe-loopback-only", MODE_PROXY, test_probe);
	ADD("/portal/pages/proxy-says-nobody", MODE_PROXY, test_proxy_says_nobody);
	ADD("/portal/pages/headers", MODE_PROXY, test_headers);
	ADD("/portal/pages/state-and-form", MODE_PROXY, test_state_and_form);
	ADD("/portal/pages/provider-text", MODE_PROXY, test_provider_text);
	ADD("/portal/pages/list-names", MODE_PROXY, test_list_names);
	ADD("/portal/pages/languages", MODE_PROXY, test_languages);
	ADD("/portal/pages/failure-plain-words", MODE_PROXY, test_failure_words);
	ADD("/portal/pages/engine-paths", MODE_PROXY, test_engine_paths);
	ADD("/portal/pages/way-back", MODE_PROXY, test_way_back);
	ADD("/portal/pages/headers-not-passed-on", MODE_PROXY, test_headers_not_passed_on);
	ADD("/portal/pages/session-ended", MODE_PROXY, test_session_ended);
	ADD("/portal/pages/answer-after-redirect", MODE_PROXY, test_answer_after_redirect);
	ADD("/portal/session/cookie", MODE_PROXY, test_cookie);
	ADD("/portal/session/post-without-token", MODE_PROXY, test_post_without_token);
	ADD("/portal/session/nothing-secret-in-an-address", MODE_PROXY, test_nothing_secret);
	ADD("/portal/session/open-redirect", MODE_PROXY, test_open_redirect);
	ADD("/portal/session/plain-http", MODE_PLAIN, test_plain_http);
	ADD("/portal/session/forwarded-from-elsewhere", MODE_INSECURE, test_insecure_override);
	ADD("/portal/session/proxy-listed", MODE_PROXY, test_proxy_listed);
	ADD("/portal/session/proxy-not-listed", MODE_PLAIN, test_proxy_not_listed);
	ADD("/portal/limits/login-flood", MODE_PROXY, test_login_flood);
	ADD("/portal/limits/made-up-cookies", MODE_PROXY, test_made_up_cookies);
	ADD("/portal/limits/one-device-misbehaves", MODE_PROXY, test_one_device_misbehaves);
	ADD("/portal/limits/shared-calls", MODE_PROXY, test_shared_calls);
	ADD("/portal/limits/strangers-at-many-addresses", MODE_PROXY, test_strangers);
	ADD("/portal/limits/login-form-not-a-login", MODE_PROXY, test_login_not_a_login);
	ADD("/portal/limits/full-table-remembered-browser", MODE_PROXY, test_full_table);
	ADD("/portal/limits/session-calls", MODE_PROXY, test_session_calls);
	ADD("/portal/limits/home-page-posters", MODE_PROXY, test_home_posters);
	ADD("/portal/session/login-form-expires", MODE_PROXY, test_login_form_expires);
	ADD("/portal/limits/search-flood", MODE_PROXY, test_search_flood);
	ADD("/portal/limits/large-body", MODE_PROXY, test_large_body);
	ADD("/portal/log/secrets-absent", MODE_PROXY, test_log);
	ADD("/portal/log/lines-a-minute", MODE_PROXY, test_log_budget);
	ADD("/portal/books/p1-p5-tab", MODE_PROXY, test_books_tab);
	ADD("/portal/books/p2-daemon-of-before", MODE_PROXY, test_books_daemon_of_before);
	ADD("/portal/books/p3-p7-p13-p14-pages", MODE_PROXY, test_books_pages);
	ADD("/portal/books/p11-not-out", MODE_PROXY, test_books_not_out);
	ADD("/portal/books/p12-text", MODE_PROXY, test_books_text);
	ADD("/portal/books/p18-p19-limits", MODE_PROXY, test_books_limit);
	ADD("/portal/books/waiting-search-keeps-text", MODE_PROXY, test_books_waiting_search);
	ADD("/portal/books/p20-log", MODE_PROXY, test_books_log);

	return g_test_run();
}
