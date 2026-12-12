/*
 * test-web-notify-matrix.c - the page Notices: a Matrix destination set up by
 * signing in to the homeserver
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Axis's own Webhook notifier, through the Plugins pages' module, with a
 * stand-in homeserver: a local server that answers each call of the
 * client-server API as a test tells it to, and keeps what it was sent.
 * Every account, room, password and token here is made up.
 */

#include <glib.h>
#include <htmx-glib.h>
#include <libsoup/soup.h>
#include <string.h>

#include "axis-test-case.h"
#include "axis-test-plugin.h"
#include "axis-test-web.h"
#include "core/axis-module.h"
#include "web/axis-web.h"
#include "web/axis-web-auth.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-plugins.h"

AXIS_TEST_PLUGIN_MAIN;

#define ID       "webhook"
#define CLIENT   "/_matrix/client/v3"
#define PASSWORD "lantern-pw-0001"
#define TOKEN    "syt_made_up_lantern_token_0001"
#define ACCOUNT  "@axis:example.com"

typedef struct
{
	AxisTestPlugins     p;
	AxisWebPlugins     *ui;
	AxisModuleRegistry *registry;
	HtmxServer         *server;
	AxisWebAuth        *auth;
	AxisWeb            *web;
	SoupSession        *session;
	guint16             port;
	gchar              *admin;
	gchar              *user;
	gchar              *requester;
} Fixture;

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	fx->p.own = TRUE;
	if (!axis_test_plugins_setup(&fx->p))
		return;
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "plugin *");
	axis_test_plugins_start(&fx->p);
	fx->registry = axis_module_registry_new();
	fx->ui = axis_web_plugins_new(fx->p.manager, fx->p.pool);
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_plugins_get_module(), fx->ui, &error));
	fx->server = htmx_server_new();
	g_assert_true(htmx_server_listen_on(fx->server, "127.0.0.1", 0, &error));
	fx->auth = axis_web_auth_new(NULL, "", AXIS_SECURE_COOKIES_AUTO, &error);
	fx->web = axis_web_new(fx->server, fx->registry, fx->auth);
	g_assert_true(htmx_server_start(fx->server, &error));
	g_assert_true(axis_module_registry_start_all(fx->registry, &error));
	g_assert_no_error(error);
	fx->admin = axis_web_auth_open_test_session(fx->auth, "root", AXIS_USER_ROLE_ADMIN);
	fx->user = axis_web_auth_open_test_session(fx->auth, "viewer", AXIS_USER_ROLE_USER);
	fx->requester = axis_web_auth_open_test_session(fx->auth, "asker", AXIS_USER_ROLE_REQUESTER);
	fx->port = axis_test_web_port(fx->server);
	fx->session = soup_session_new_with_options("timeout", 60, "idle-timeout", 60, NULL);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	if (fx->p.db == NULL)
		return;
	axis_web_stop(fx->web);
	htmx_server_stop(fx->server);
	g_assert_true(axis_web_plugins_stop(fx->ui));
	axis_module_registry_stop_all(fx->registry);
	g_object_unref(fx->session);
	axis_web_free(fx->web);
	axis_web_auth_free(fx->auth);
	g_object_unref(fx->server);
	axis_module_registry_free(fx->registry);
	axis_web_plugins_free(fx->ui);
	g_free(fx->admin);
	g_free(fx->user);
	g_free(fx->requester);
	axis_test_plugins_teardown(&fx->p);
	while (g_main_context_iteration(NULL, FALSE))
		;
}

AXIS_TEST_DB_CASES(Fixture, fx->p.db != NULL)

/* ── A stand-in homeserver ──────────────────────────────────────── */

typedef struct
{
	gchar *pattern;   /* "METHOD /path", the path decoded, with * and ? */
	guint  status;
	gchar *body;
} Answer;

typedef struct
{
	gchar *line;      /* "METHOD /path", the path decoded */
	gchar *query;     /* "" for none */
	gchar *auth;      /* the Authorization header, "-" for none */
	gchar *body;
} Call;

typedef struct
{
	SoupServer   *server;
	GMainContext *context;
	GMainLoop    *loop;
	GThread      *thread;
	guint         port;
	GMutex        lock;
	GPtrArray    *answers;
	GPtrArray    *calls;
} Home;

static void
answer_free(Answer *a)
{
	g_free(a->pattern);
	g_free(a->body);
	g_free(a);
}

static void
call_free(Call *c)
{
	g_free(c->line);
	g_free(c->query);
	g_free(c->auth);
	g_free(c->body);
	g_free(c);
}

static void
on_home(SoupServer *server, SoupServerMessage *message, const char *path, GHashTable *query, gpointer data)
{
	Home *h = data;
	SoupMessageBody *body = soup_server_message_get_request_body(message);
	const gchar *auth = soup_message_headers_get_one(soup_server_message_get_request_headers(message),
		"Authorization");
	const gchar *raw = g_uri_get_query(soup_server_message_get_uri(message));
	g_autofree gchar *decoded = g_uri_unescape_string(path, NULL);
	Call *call = g_new0(Call, 1);
	const Answer *found = NULL;
	guint i;

	call->line = g_strdup_printf("%s %s", soup_server_message_get_method(message), decoded != NULL ? decoded : path);
	call->query = g_strdup(raw != NULL ? raw : "");
	call->auth = g_strdup(auth != NULL ? auth : "-");
	call->body = body->data != NULL ? g_strndup(body->data, (gsize)body->length) : g_strdup("");
	g_mutex_lock(&h->lock);
	for (i = h->answers->len; i > 0 && found == NULL; i--) {
		const Answer *a = g_ptr_array_index(h->answers, i - 1);

		if (g_pattern_match_simple(a->pattern, call->line))
			found = a;
	}
	if (found != NULL) {
		soup_server_message_set_status(message, found->status, NULL);
		soup_server_message_set_response(message, "application/json", SOUP_MEMORY_COPY, found->body,
			strlen(found->body));
	} else {
		static const gchar unknown[] = "{\"errcode\":\"M_UNRECOGNIZED\",\"error\":\"Unrecognized request\"}";

		soup_server_message_set_status(message, 404, NULL);
		soup_server_message_set_response(message, "application/json", SOUP_MEMORY_STATIC, unknown, strlen(unknown));
	}
	g_ptr_array_add(h->calls, call);
	g_mutex_unlock(&h->lock);
}

static gpointer
home_thread(gpointer data)
{
	Home *h = data;

	g_main_context_push_thread_default(h->context);
	h->server = soup_server_new(NULL, NULL);
	soup_server_add_handler(h->server, NULL, on_home, h, NULL);
	g_assert_true(soup_server_listen_local(h->server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, NULL));
	{
		GSList *uris = soup_server_get_uris(h->server);

		g_atomic_int_set(&h->port, g_uri_get_port(uris->data));
		g_slist_free_full(uris, (GDestroyNotify)g_uri_unref);
	}
	g_main_loop_run(h->loop);
	soup_server_disconnect(h->server);
	g_object_unref(h->server);
	while (g_main_context_iteration(h->context, FALSE))
		;
	g_main_context_pop_thread_default(h->context);
	return NULL;
}

static void
home_answer(Home *h, const gchar *pattern, guint status, const gchar *body)
{
	Answer *a = g_new0(Answer, 1);

	a->pattern = g_strdup(pattern);
	a->status = status;
	a->body = g_strdup(body);
	g_mutex_lock(&h->lock);
	g_ptr_array_add(h->answers, a);
	g_mutex_unlock(&h->lock);
}

#define SYNC \
	"{\"next_batch\":\"s1\",\"rooms\":{\"join\":{" \
	"\"!lantern:example.com\":{\"state\":{\"events\":[{\"type\":\"m.room.name\",\"state_key\":\"\"," \
	"\"content\":{\"name\":\"The Lantern Keepers\"}}]},\"timeline\":{\"events\":[]}}," \
	"\"!harbour:example.com\":{\"state\":{\"events\":[{\"type\":\"m.room.canonical_alias\",\"state_key\":\"\"," \
	"\"content\":{\"alias\":\"#harbour:example.com\"}}]}}," \
	"\"!vault:example.com\":{\"state\":{\"events\":[{\"type\":\"m.room.name\",\"state_key\":\"\"," \
	"\"content\":{\"name\":\"Vault\"}}]},\"timeline\":{\"events\":[{\"type\":\"m.room.encryption\"," \
	"\"state_key\":\"\",\"content\":{\"algorithm\":\"m.megolm.v1.aes-sha2\"}}]}}," \
	"\"!quiet:example.com\":{}}," \
	"\"invite\":{\"!asked:example.com\":{\"invite_state\":{\"events\":[{\"type\":\"m.room.name\"," \
	"\"state_key\":\"\",\"content\":{\"name\":\"Night Shift\"}}]}}}}}"

/* A homeserver that takes a password, with the account @axis:example.com in
 * three rooms (one encrypted) and one without a name, and invited to one. */
static Home *
home_new(void)
{
	Home *h = g_new0(Home, 1);

	g_mutex_init(&h->lock);
	h->answers = g_ptr_array_new_with_free_func((GDestroyNotify)answer_free);
	h->calls = g_ptr_array_new_with_free_func((GDestroyNotify)call_free);
	home_answer(h, "GET " CLIENT "/login", 200, "{\"flows\":[{\"type\":\"m.login.sso\"},{\"type\":"
		"\"m.login.password\"}]}");
	home_answer(h, "POST " CLIENT "/login", 200, "{\"user_id\":\"" ACCOUNT "\",\"access_token\":\"" TOKEN "\","
		"\"device_id\":\"AXISDEVICE\"}");
	home_answer(h, "GET " CLIENT "/account/whoami", 200, "{\"user_id\":\"" ACCOUNT "\"}");
	home_answer(h, "GET " CLIENT "/sync", 200, SYNC);
	home_answer(h, "GET " CLIENT "/joined_rooms", 200, "{\"joined_rooms\":[\"!lantern:example.com\","
		"\"!harbour:example.com\",\"!vault:example.com\",\"!quiet:example.com\"]}");
	home_answer(h, "POST " CLIENT "/join/*", 200, "{\"room_id\":\"!asked:example.com\"}");
	home_answer(h, "GET " CLIENT "/rooms/*/state/m.room.encryption/", 404, "{\"errcode\":\"M_NOT_FOUND\","
		"\"error\":\"Event not found.\"}");
	home_answer(h, "GET " CLIENT "/rooms/!vault:example.com/state/m.room.encryption/", 200,
		"{\"algorithm\":\"m.megolm.v1.aes-sha2\"}");
	home_answer(h, "POST " CLIENT "/createRoom", 200, "{\"room_id\":\"!made:example.com\"}");
	home_answer(h, "POST " CLIENT "/user_directory/search", 200, "{\"limited\":false,\"results\":["
		"{\"user_id\":\"@ann:example.com\",\"display_name\":\"Ann Example\"},"
		"{\"user_id\":\"@bo:example.com\"}]}");
	home_answer(h, "POST " CLIENT "/logout", 200, "{}");
	home_answer(h, "PUT " CLIENT "/rooms/*/send/m.room.message/*", 200, "{\"event_id\":\"$made-up\"}");
	h->context = g_main_context_new();
	h->loop = g_main_loop_new(h->context, FALSE);
	h->thread = g_thread_new("home", home_thread, h);
	while (g_atomic_int_get(&h->port) == 0)
		g_usleep(1000);
	return h;
}

static void
home_free(Home *h)
{
	g_main_loop_quit(h->loop);
	g_thread_join(h->thread);
	g_main_loop_unref(h->loop);
	g_main_context_unref(h->context);
	g_ptr_array_unref(h->answers);
	g_ptr_array_unref(h->calls);
	g_mutex_clear(&h->lock);
	g_free(h);
}

/* The calls whose line matches @pattern. */
static guint
calls_to(Home *h, const gchar *pattern)
{
	guint n = 0;
	guint i;

	g_mutex_lock(&h->lock);
	for (i = 0; i < h->calls->len; i++) {
		if (g_pattern_match_simple(pattern, ((Call *)g_ptr_array_index(h->calls, i))->line))
			n++;
	}
	g_mutex_unlock(&h->lock);
	return n;
}

static guint
calls_of(Home *h)
{
	guint n;

	g_mutex_lock(&h->lock);
	n = h->calls->len;
	g_mutex_unlock(&h->lock);
	return n;
}

/* The last call whose line matches @pattern, copied; fails without one. */
static Call *
last_call(Home *h, const gchar *pattern)
{
	Call *copy = NULL;
	guint i;

	g_mutex_lock(&h->lock);
	for (i = h->calls->len; i > 0 && copy == NULL; i--) {
		const Call *c = g_ptr_array_index(h->calls, i - 1);

		if (g_pattern_match_simple(pattern, c->line)) {
			copy = g_new0(Call, 1);
			copy->line = g_strdup(c->line);
			copy->query = g_strdup(c->query);
			copy->auth = g_strdup(c->auth);
			copy->body = g_strdup(c->body);
		}
	}
	g_mutex_unlock(&h->lock);
	if (copy == NULL)
		g_error("no call %s", pattern);
	return copy;
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Call, call_free)

/* Waits up to five seconds for a call matching @pattern: a logout runs on a
 * thread of its own, after the answer. */
static void
wait_for_call(Home *h, const gchar *pattern)
{
	gint64 until = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;

	while (calls_to(h, pattern) == 0 && g_get_monotonic_time() < until) {
		while (g_main_context_iteration(NULL, FALSE))
			;
		g_usleep(10000);
	}
	g_assert_cmpuint(calls_to(h, pattern), >, 0);
}

/* The homeserver's address, as a form sends it. */
static gchar *
address_of(Home *h)
{
	g_autofree gchar *address = g_strdup_printf("http://127.0.0.1:%u/", h->port);

	return g_uri_escape_string(address, NULL, TRUE);
}

/* ── Requests ───────────────────────────────────────────────────── */

static gchar *
get(Fixture *fx, const gchar *cookie, const gchar *path, guint status)
{
	AxisTestReply reply = axis_test_web_request(fx->session, fx->port, "GET", path, cookie, NULL, NULL);
	gchar *body;

	if (reply.status != status)
		g_error("GET %s: %u, not %u: %.600s", path, reply.status, status, reply.body);
	body = g_strdup(reply.body);
	axis_test_reply_clear(&reply);
	return body;
}

/* A GET that sends the browser on: where to. */
static gchar *
get_to(Fixture *fx, const gchar *path)
{
	AxisTestReply reply = axis_test_web_request(fx->session, fx->port, "GET", path, fx->admin, NULL, NULL);
	gchar *location;

	if (reply.status != 303 && reply.status != 302)
		g_error("GET %s: %u, not a redirect: %.600s", path, reply.status, reply.body);
	location = g_strdup(axis_test_reply_header(&reply, "Location"));
	axis_test_reply_clear(&reply);
	return location;
}

static guint
post_with(Fixture *fx, const gchar *cookie, const gchar *path, const gchar *form, const gchar *token, gchar **body,
	gchar **location)
{
	const gchar *headers[] = { "X-CSRF-Token", NULL, NULL };
	AxisTestReply reply;
	guint status;

	headers[1] = token;
	reply = axis_test_web_request(fx->session, fx->port, "POST", path, cookie, token != NULL ? headers : NULL,
		form != NULL ? form : "");
	status = reply.status;
	if (body != NULL)
		*body = g_strdup(reply.body);
	if (location != NULL)
		*location = g_strdup(axis_test_reply_header(&reply, "Location"));
	axis_test_reply_clear(&reply);
	return status;
}

static gchar *
token_of(Fixture *fx, const gchar *cookie)
{
	g_autofree gchar *page = get(fx, cookie, "/", 200);
	gchar *token = axis_test_web_csrf_token(page);

	g_assert_nonnull(token);
	return token;
}

/* An administrator's post: its status, its page and where it sends the
 * browser, each when asked for. */
static guint
post(Fixture *fx, const gchar *path, const gchar *form, gchar **body, gchar **location)
{
	g_autofree gchar *token = token_of(fx, fx->admin);

	return post_with(fx, fx->admin, path, form, token, body, location);
}

static void
assert_has(const gchar *text, const gchar *part)
{
	if (text == NULL || strstr(text, part) == NULL)
		g_error("expected \"%s\" in: %.4000s", part, text != NULL ? text : "(null)");
}

static void
assert_lacks(const gchar *text, const gchar *part)
{
	if (text != NULL && strstr(text, part) != NULL)
		g_error("did not expect \"%s\" in: %.3000s", part, strstr(text, part));
}

static gchar *
unescaped(const gchar *html)
{
	static const gchar *const from[] = { "&#39;", "&quot;", "&lt;", "&gt;", "&amp;", NULL };
	static const gchar to[] = { '\'', '"', '<', '>', '&' };
	GString *text = g_string_new(NULL);
	const gchar *p = html;

	while (*p != '\0') {
		guint i;

		for (i = 0; from[i] != NULL && !g_str_has_prefix(p, from[i]); i++)
			;
		if (from[i] != NULL) {
			g_string_append_c(text, to[i]);
			p += strlen(from[i]);
		} else {
			g_string_append_c(text, *p++);
		}
	}
	return g_string_free(text, FALSE);
}

/* The page's notice of @kind ("ok" or "error") as it reads, or "". */
static gchar *
notice_of(const gchar *page, const gchar *kind)
{
	g_autofree gchar *class = g_strdup_printf("class=\"notice notice-%s\"", kind);
	const gchar *at = strstr(page, class);
	const gchar *begin;
	const gchar *end;
	g_autofree gchar *html = NULL;

	if (at == NULL)
		return g_strdup("");
	begin = strchr(at, '>') + 1;
	end = strstr(begin, "</p>");
	g_assert_nonnull(end);
	html = g_strndup(begin, (gsize)(end - begin));
	return unescaped(html);
}

static guint
count_of(const gchar *text, const gchar *part)
{
	guint n = 0;
	const gchar *p;

	for (p = strstr(text, part); p != NULL; p = strstr(p + 1, part))
		n++;
	return n;
}

/* The tag of the element whose attribute @attribute is @value. */
static gchar *
tag_with(const gchar *page, const gchar *attribute, const gchar *value)
{
	g_autofree gchar *needle = g_strdup_printf("%s=\"%s\"", attribute, value);
	const gchar *at = strstr(page, needle);
	const gchar *begin;
	const gchar *end;

	if (at == NULL)
		g_error("no %s in: %.3000s", needle, page);
	begin = g_strrstr_len(page, at - page, "<");
	end = strchr(at, '>');
	return g_strndup(begin, (gsize)(end - begin + 1));
}

/* The value of the field named @name, "" when it has none. */
static gchar *
field_value(const gchar *page, const gchar *name)
{
	g_autofree gchar *tag = tag_with(page, "name", name);
	const gchar *value = strstr(tag, "value=\"");

	if (value == NULL)
		return g_strdup("");
	value += strlen("value=\"");
	return g_strndup(value, (gsize)(strchr(value, '"') - value));
}

/* No element or attribute of the page is one of what the homeserver
 * answered. */
static void
assert_unmarked(const gchar *body)
{
	gchar quote = '\0';
	gboolean tag = FALSE;
	const gchar *p;

	for (p = body; *p != '\0'; p++) {
		if (!tag && *p == '<') {
			if (g_str_has_prefix(p, "<script>alert") || g_str_has_prefix(p, "<img") || g_str_has_prefix(p, "<b>"))
				g_error("an element of an answer: %.200s", p);
			tag = g_ascii_isalpha(p[1]) || p[1] == '/';
		} else if (tag && quote != '\0') {
			if (*p == quote)
				quote = '\0';
		} else if (tag && (*p == '"' || *p == '\'')) {
			quote = *p;
		} else if (tag && *p == '>') {
			tag = FALSE;
		} else if (tag && (g_str_has_prefix(p, " onerror") || g_str_has_prefix(p, " onclick"))) {
			g_error("an attribute of an answer: %.200s", p);
		}
	}
	g_assert_true(g_utf8_validate(body, -1, NULL));
}

/* ── The plugin ─────────────────────────────────────────────────── */

static void
webhook_on(Fixture *fx)
{
	g_assert_cmpint(axis_test_plugins_enable(&fx->p, ID), ==, AXIS_PLUGIN_ACTIVE);
	axis_test_plugins_set(&fx->p, ID, "timeout", "2");
}

static void
set_of(Fixture *fx, guint n, const gchar *base, const gchar *value)
{
	g_autofree gchar *key = n == 1 ? g_strdup(base) : g_strdup_printf("%s_%u", base, n);

	axis_test_plugins_set(&fx->p, ID, key, value);
}

static gchar *
value_of(Fixture *fx, guint n, const gchar *base, gboolean *set)
{
	g_autofree gchar *key = n == 1 ? g_strdup(base) : g_strdup_printf("%s_%u", base, n);
	g_autoptr(AxisPluginView) view = axis_plugin_manager_get(fx->p.manager, ID);
	guint i;

	for (i = 0; i < view->n_settings; i++) {
		if (strcmp(view->settings[i].key, key) == 0) {
			if (set != NULL)
				*set = view->is_set[i];
			return g_strdup(view->values[i] != NULL ? view->values[i] : "");
		}
	}
	g_error("the plugin has no setting %s", key);
	return NULL;
}

static gboolean
secret_set(Fixture *fx, guint n, const gchar *base)
{
	gboolean set = FALSE;

	g_free(value_of(fx, n, base, &set));
	return set;
}

static gchar *
stored(Fixture *fx)
{
	gchar *text = axis_test_db_query(fx->p.db, "SELECT coalesce((SELECT settings::text FROM plugin WHERE id = '" ID
		"'), '')");

	return text != NULL ? text : g_strdup("");
}

/* Destination @n, a Matrix one, set up on the plugin's own side. */
static void
matrix_destination(Fixture *fx, guint n, const gchar *name, Home *h, const gchar *room, const gchar *events)
{
	g_autofree gchar *url = g_strdup_printf("http://127.0.0.1:%u", h->port);

	set_of(fx, n, "url", url);
	set_of(fx, n, "kind", "Matrix");
	set_of(fx, n, "room", room);
	set_of(fx, n, "token", "syt_made_up_old_token");
	set_of(fx, n, "name", name);
	set_of(fx, n, "events", events);
}

/* Signs in with the password, for a new destination (@number NULL) or
 * destination @number with its form's @place: where it sends the browser. */
static void
sign_in(Fixture *fx, Home *h, const gchar *number, const gchar *place)
{
	g_autofree gchar *address = address_of(h);
	g_autofree gchar *fields = g_strdup_printf("homeserver=%s&user=axis&password=" PASSWORD "&for=%s%s%s", address,
		number != NULL ? number : "", place != NULL ? "&place=" : "", place != NULL ? place : "");
	g_autofree gchar *location = NULL;
	g_autofree gchar *page = NULL;
	guint status = post(fx, "/admin/notices/matrix/sign-in", fields, &page, &location);

	if (status != 303)
		g_error("sign-in: %u: %.3000s", status, page);
	g_assert_cmpstr(location, ==, "/admin/notices/matrix/rooms");
}

/* The id of the sign-in that waits, from the page that lists the rooms. */
static gchar *
setup_of(Fixture *fx)
{
	g_autofree gchar *page = get(fx, fx->admin, "/admin/notices/matrix/rooms", 200);

	return field_value(page, "setup");
}

/* ── Sign in, and choose a room ─────────────────────────────────── */

/* Spec: Sign in. */
static void
test_sign_in(Fixture *fx, gconstpointer data)
{
	Home *h = home_new();
	g_autofree gchar *notices = NULL;
	g_autofree gchar *start = NULL;
	g_autofree gchar *rooms = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autoptr(Call) login = NULL;
	g_autoptr(Call) sync = NULL;

	webhook_on(fx);
	before = stored(fx);
	/* The way there: from the list of destinations, and from the form of a
	 * new one. */
	notices = get(fx, fx->admin, "/admin/notices", 200);
	assert_has(notices, "href=\"/admin/notices/matrix\"");
	assert_has(notices, ">Add a Matrix room</a>");
	g_free(notices);
	notices = get(fx, fx->admin, "/admin/notices/new", 200);
	assert_has(notices, "href=\"/admin/notices/matrix\"");
	/* The page: a password, or a token, and the way by hand. */
	start = get(fx, fx->admin, "/admin/notices/matrix", 200);
	assert_has(start, "Add a Matrix room");
	/* The steps for someone with no account for Axis yet. */
	assert_has(start, "If Axis has no Matrix account yet");
	assert_has(start, "<li>Make an account for Axis on your homeserver");
	assert_has(start, "action=\"/admin/notices/matrix/sign-in\"");
	assert_has(start, "action=\"/admin/notices/matrix/token\"");
	assert_has(start, "name=\"homeserver\"");
	assert_has(start, "name=\"user\"");
	{
		g_autofree gchar *password = tag_with(start, "name", "password");
		g_autofree gchar *token = tag_with(start, "name", "token");

		assert_has(password, "type=\"password\"");
		assert_has(token, "type=\"password\"");
	}
	assert_has(start, "href=\"/admin/notices/new\"");
	g_assert_cmpuint(calls_of(h), ==, 0);

	sign_in(fx, h, NULL, NULL);
	/* What was asked: the ways to sign in, then the password, for a device
	 * named for Axis. */
	g_assert_cmpuint(calls_to(h, "GET " CLIENT "/login"), ==, 1);
	g_assert_cmpuint(calls_to(h, "POST " CLIENT "/login"), ==, 1);
	login = last_call(h, "POST " CLIENT "/login");
	assert_has(login->body, "\"type\":\"m.login.password\"");
	assert_has(login->body, "\"identifier\":{\"type\":\"m.id.user\",\"user\":\"axis\"}");
	assert_has(login->body, "\"password\":\"" PASSWORD "\"");
	assert_has(login->body, "\"initial_device_display_name\":\"Axis notices\"");
	g_assert_cmpstr(login->auth, ==, "-");
	/* The login named the account: no whoami. */
	g_assert_cmpuint(calls_to(h, "GET " CLIENT "/account/whoami"), ==, 0);

	/* The rooms, by name, the id under each; the encrypted one cannot be
	 * chosen; the invitation says what choosing it does. */
	rooms = get(fx, fx->admin, "/admin/notices/matrix/rooms", 200);
	assert_has(rooms, "Signed in to Matrix as " ACCOUNT);
	assert_has(rooms, ">The Lantern Keepers</label>");
	assert_has(rooms, "!lantern:example.com");
	assert_has(rooms, ">#harbour:example.com</label>");
	assert_has(rooms, ">!quiet:example.com</label>");
	assert_has(rooms, "No name or alias");
	assert_has(rooms, ">Night Shift</label>");
	assert_has(rooms, "An invitation: the account joins the room when you choose it.");
	{
		g_autofree gchar *vault = tag_with(rooms, "value", "!vault:example.com");

		assert_has(vault, "disabled");
		assert_has(rooms, "Encrypted: Axis sends plain text, so it cannot use this room.");
	}
	/* Named ones first, by name: Harbour, Lantern, Vault; then the id alone. */
	g_assert_true(strstr(rooms, "#harbour:example.com</label>") < strstr(rooms, "The Lantern Keepers</label>"));
	g_assert_true(strstr(rooms, "The Lantern Keepers</label>") < strstr(rooms, "Vault</label>"));
	g_assert_true(strstr(rooms, "Vault</label>") < strstr(rooms, "!quiet:example.com</label>"));
	/* A new destination's name and events, as on its form. */
	assert_has(rooms, "name=\"name\"");
	assert_has(rooms, "name=\"events:shown\"");
	assert_has(rooms, ">Add this destination</button>");
	assert_has(rooms, "href=\"/admin/notices/matrix/create\"");
	/* One sync, filtered, with the token, which is nowhere else. */
	g_assert_cmpuint(calls_to(h, "GET " CLIENT "/sync"), ==, 1);
	sync = last_call(h, "GET " CLIENT "/sync");
	g_assert_cmpstr(sync->auth, ==, "Bearer " TOKEN);
	assert_has(sync->query, "filter=");
	assert_has(sync->query, "set_presence=offline");
	assert_lacks(sync->query, TOKEN);
	assert_lacks(rooms, TOKEN);
	assert_lacks(rooms, PASSWORD);
	/* Nothing saved yet. */
	after = stored(fx);
	g_assert_cmpstr(after, ==, before);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices matrix signed in: destination=- by=root *"),
		==, 1);
	home_free(h);
}

/* Spec: Choose a room. */
static void
test_choose(Fixture *fx, gconstpointer data)
{
	Home *h = home_new();
	g_autofree gchar *rooms = NULL;
	g_autofree gchar *setup = NULL;
	g_autofree gchar *fields = NULL;
	g_autofree gchar *location = NULL;
	g_autofree gchar *done = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *tested = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *start = NULL;
	g_autofree gchar *place = NULL;
	g_autoptr(Call) sent = NULL;

	webhook_on(fx);
	sign_in(fx, h, NULL, NULL);
	rooms = get(fx, fx->admin, "/admin/notices/matrix/rooms", 200);
	setup = field_value(rooms, "setup");
	g_assert_cmpuint(strlen(setup), >, 10);
	fields = g_strdup_printf("setup=%s&room=%%21lantern%%3Aexample.com&name=Lantern&events%%3Ashown=yes&"
		"events%%3Adownload.failed=yes", setup);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/rooms", fields, NULL, &location), ==, 303);
	g_assert_cmpstr(location, ==, "/admin/notices?done=matrix-added");
	/* Already in the room: no join. */
	g_assert_cmpuint(calls_to(h, "GET " CLIENT "/joined_rooms"), ==, 1);
	g_assert_cmpuint(calls_to(h, "POST " CLIENT "/join/*"), ==, 0);
	/* Saved as a destination's form saves it, and the notifier runs. */
	{
		g_autofree gchar *kind = value_of(fx, 1, "kind", NULL);
		g_autofree gchar *room = value_of(fx, 1, "room", NULL);
		g_autofree gchar *name = value_of(fx, 1, "name", NULL);
		g_autofree gchar *events = value_of(fx, 1, "events", NULL);

		g_assert_cmpstr(kind, ==, "Matrix");
		g_assert_cmpstr(room, ==, "!lantern:example.com");
		g_assert_cmpstr(name, ==, "Lantern");
		g_assert_cmpstr(g_strstrip(events), ==, "download.failed");
	}
	g_assert_true(secret_set(fx, 1, "url"));
	g_assert_true(secret_set(fx, 1, "token"));
	g_assert_cmpint(axis_test_plugins_state(&fx->p, ID), ==, AXIS_PLUGIN_ACTIVE);
	done = get(fx, fx->admin, "/admin/notices?done=matrix-added", 200);
	{
		g_autofree gchar *said = notice_of(done, "ok");

		g_assert_cmpstr(said, ==, "The Matrix destination was added. Send a test to see that it arrives in the room.");
	}
	/* The token is the destination's: not logged out, and the sign-in is
	 * over. */
	after = get_to(fx, "/admin/notices/matrix/rooms");
	g_assert_cmpstr(after, ==, "/admin/notices/matrix");
	g_assert_cmpuint(calls_to(h, "POST " CLIENT "/logout"), ==, 0);
	/* A test goes to the homeserver and the room, with the token. */
	g_assert_cmpuint(post(fx, "/admin/notices/1/test", "", &tested, NULL), ==, 200);
	g_assert_cmpuint(calls_to(h, "PUT " CLIENT "/rooms/!lantern:example.com/send/m.room.message/*"), ==, 1);
	sent = last_call(h, "PUT " CLIENT "/rooms/*");
	g_assert_cmpstr(sent->auth, ==, "Bearer " TOKEN);
	/* Each step is a line of the log. */
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices matrix signed in: destination=- by=root *"),
		==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices added: destination=1 by=root *"), ==, 1);

	/* For a destination in use: its form leads to a sign-in that carries
	 * its id; its room and token are replaced, its name and events kept. */
	form = get(fx, fx->admin, "/admin/notices/1", 200);
	assert_has(form, "href=\"/admin/notices/matrix?for=1\"");
	start = get(fx, fx->admin, "/admin/notices/matrix?for=1", 200);
	assert_has(start, "Choose the room of Lantern");
	assert_has(start, "name=\"for\" value=\"1\"");
	place = field_value(start, "place");
	home_answer(h, "POST " CLIENT "/login", 200, "{\"user_id\":\"" ACCOUNT "\",\"access_token\":\"syt_second_0002\"}");
	sign_in(fx, h, "1", place);
	g_free(rooms);
	rooms = get(fx, fx->admin, "/admin/notices/matrix/rooms", 200);
	assert_lacks(rooms, "name=\"events:shown\"");
	assert_has(rooms, ">Use this room</button>");
	g_free(setup);
	setup = field_value(rooms, "setup");
	g_free(fields);
	g_free(location);
	fields = g_strdup_printf("setup=%s&room=%%21harbour%%3Aexample.com&name=Other", setup);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/rooms", fields, NULL, &location), ==, 303);
	g_assert_cmpstr(location, ==, "/admin/notices?done=matrix-saved");
	{
		g_autofree gchar *room = value_of(fx, 1, "room", NULL);
		g_autofree gchar *name = value_of(fx, 1, "name", NULL);
		g_autofree gchar *events = value_of(fx, 1, "events", NULL);

		g_assert_cmpstr(room, ==, "!harbour:example.com");
		g_assert_cmpstr(name, ==, "Lantern");
		g_assert_cmpstr(g_strstrip(events), ==, "download.failed");
	}
	g_assert_cmpint(axis_test_plugins_state(&fx->p, ID), ==, AXIS_PLUGIN_ACTIVE);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices changed: destination=1 by=root *"), ==, 1);
	g_clear_pointer(&tested, g_free);
	g_assert_cmpuint(post(fx, "/admin/notices/1/test", "", &tested, NULL), ==, 200);
	g_clear_pointer(&sent, call_free);
	sent = last_call(h, "PUT " CLIENT "/rooms/*");
	assert_has(sent->line, "/rooms/!harbour:example.com/send/");
	g_assert_cmpstr(sent->auth, ==, "Bearer syt_second_0002");
	home_free(h);
}

/* Spec: A wrong password. */
static void
test_wrong_password(Fixture *fx, gconstpointer data)
{
	Home *h = home_new();
	g_autofree gchar *address = address_of(h);
	g_autofree gchar *fields = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *field = NULL;

	webhook_on(fx);
	before = stored(fx);
	home_answer(h, "POST " CLIENT "/login", 403, "{\"errcode\":\"M_FORBIDDEN\",\"error\":\"<script>alert(1)</script>"
		"Invalid username or password\"}");
	fields = g_strdup_printf("homeserver=%s&user=axis&password=" PASSWORD "&for=", address);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/sign-in", fields, &page, NULL), ==, 409);
	said = notice_of(page, "error");
	g_assert_cmpstr(said, ==, "The homeserver refused the user name or the password (it answered 403).");
	/* The page again, with the address and the user name; never the
	 * password, nor the homeserver's own words. */
	field = field_value(page, "user");
	g_assert_cmpstr(field, ==, "axis");
	g_free(field);
	field = field_value(page, "homeserver");
	assert_has(field, "http://127.0.0.1:");
	assert_lacks(page, PASSWORD);
	assert_lacks(page, "Invalid username");
	assert_unmarked(page);
	/* Nothing waits, nothing is saved. */
	g_free(page);
	page = get_to(fx, "/admin/notices/matrix/rooms");
	g_assert_cmpstr(page, ==, "/admin/notices/matrix");
	after = stored(fx);
	g_assert_cmpstr(after, ==, before);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices matrix signed in refused: destination=- "
		"by=root *"), ==, 1);
	/* No password: not sent. */
	g_free(fields);
	g_free(page);
	fields = g_strdup_printf("homeserver=%s&user=axis&password=&for=", address);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/sign-in", fields, &page, NULL), ==, 409);
	g_free(said);
	said = notice_of(page, "error");
	g_assert_cmpstr(said, ==, "Enter the account's password.");
	g_assert_cmpuint(calls_to(h, "POST " CLIENT "/login"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "*" PASSWORD "*"), ==, 0);
	home_free(h);
}

/* Spec: No password login; and no homeserver at the address. */
static void
test_no_password_login(Fixture *fx, gconstpointer data)
{
	Home *h = home_new();
	g_autofree gchar *address = address_of(h);
	g_autofree gchar *fields = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *said = NULL;

	webhook_on(fx);
	home_answer(h, "GET " CLIENT "/login", 200, "{\"flows\":[{\"type\":\"m.login.sso\"},{\"type\":\"m.login.token\"}]}");
	fields = g_strdup_printf("homeserver=%s&user=axis&password=" PASSWORD "&for=", address);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/sign-in", fields, &page, NULL), ==, 409);
	said = notice_of(page, "error");
	g_assert_cmpstr(said, ==, "This homeserver does not take a password from Axis: it signs in another way, such as "
		"single sign-on. Get an access token from your Matrix client, and use it below instead.");
	/* The token's form is on the same page. */
	assert_has(page, "action=\"/admin/notices/matrix/token\"");
	/* The password was never sent. */
	g_assert_cmpuint(calls_to(h, "POST " CLIENT "/login"), ==, 0);
	assert_lacks(page, PASSWORD);

	/* An address where no homeserver answers as one. */
	home_answer(h, "GET " CLIENT "/login", 404, "<html>Not here</html>");
	g_free(page);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/sign-in", fields, &page, NULL), ==, 409);
	g_free(said);
	said = notice_of(page, "error");
	assert_has(said, "Axis found no Matrix homeserver at this address (it answered 404).");
	home_answer(h, "GET " CLIENT "/login", 200, "<html>A web page</html>");
	g_free(page);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/sign-in", fields, &page, NULL), ==, 409);
	g_free(said);
	said = notice_of(page, "error");
	assert_has(said, "Axis found no Matrix homeserver at this address: its answer is not a homeserver's.");
	g_assert_cmpuint(calls_to(h, "POST " CLIENT "/login"), ==, 0);

	/* An address with a password in it: refused, and not shown again. */
	g_free(fields);
	g_free(page);
	fields = g_strdup_printf("homeserver=http%%3A%%2F%%2Fann%%3Ahunter2%%40127.0.0.1%%3A%u&user=axis&password=x&for=",
		h->port);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/sign-in", fields, &page, NULL), ==, 409);
	g_free(said);
	said = notice_of(page, "error");
	g_assert_cmpstr(said, ==, "The homeserver's address must not hold a user name or a password.");
	assert_lacks(page, "hunter2");
	g_assert_cmpuint(calls_to(h, "GET " CLIENT "/login"), ==, 3);

	/* A ".." step does not take what it steps over out of the check: the
	 * address is kept as it was typed. */
	g_free(fields);
	g_free(page);
	fields = g_strdup_printf("homeserver=http%%3A%%2F%%2F127.0.0.1%%3A%u%%2F%%40ann%%2F..%%2Fx&user=axis&password=x&for=",
		h->port);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/sign-in", fields, &page, NULL), ==, 409);
	g_free(said);
	said = notice_of(page, "error");
	g_assert_cmpstr(said, ==, "The homeserver's address may have only letters, digits, -, ., _, ~ and / after its "
		"host.");
	g_assert_cmpuint(calls_to(h, "GET " CLIENT "/login"), ==, 3);
	home_free(h);
}

/* Spec: A token by hand. */
static void
test_token(Fixture *fx, gconstpointer data)
{
	Home *h = home_new();
	g_autofree gchar *address = address_of(h);
	g_autofree gchar *fields = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *location = NULL;
	g_autofree gchar *setup = NULL;
	g_autoptr(Call) whoami = NULL;

	webhook_on(fx);
	/* Not in the form of a token: not sent. */
	fields = g_strdup_printf("homeserver=%s&token=has+a+space&for=", address);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/token", fields, &page, NULL), ==, 409);
	said = notice_of(page, "error");
	assert_has(said, "An access token has only letters, digits and signs of ASCII, without spaces.");
	g_assert_cmpuint(calls_of(h), ==, 0);
	/* One the homeserver does not take. */
	home_answer(h, "GET " CLIENT "/account/whoami", 401, "{\"errcode\":\"M_UNKNOWN_TOKEN\"}");
	g_free(fields);
	g_free(page);
	fields = g_strdup_printf("homeserver=%s&token=syt_typed_token_0002&for=", address);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/token", fields, &page, NULL), ==, 409);
	g_free(said);
	said = notice_of(page, "error");
	g_assert_cmpstr(said, ==, "The homeserver did not take the access token (it answered 401).");
	assert_lacks(page, "syt_typed_token_0002");
	/* One it takes: its account named, and the rooms. */
	home_answer(h, "GET " CLIENT "/account/whoami", 200, "{\"user_id\":\"@notices:example.com\"}");
	g_free(page);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/token", fields, &page, &location), ==, 303);
	g_assert_cmpstr(location, ==, "/admin/notices/matrix/rooms");
	whoami = last_call(h, "GET " CLIENT "/account/whoami");
	g_assert_cmpstr(whoami->auth, ==, "Bearer syt_typed_token_0002");
	g_free(page);
	page = get(fx, fx->admin, "/admin/notices/matrix/rooms", 200);
	assert_has(page, "Signed in to Matrix as @notices:example.com");
	assert_lacks(page, "syt_typed_token_0002");
	g_assert_cmpuint(calls_to(h, "POST " CLIENT "/login"), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices matrix token taken: destination=- by=root *"),
		==, 1);
	/* Start again: a token the person gave is theirs, and stays valid. */
	setup = field_value(page, "setup");
	g_free(fields);
	g_free(location);
	fields = g_strdup_printf("setup=%s", setup);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/cancel", fields, NULL, &location), ==, 303);
	g_assert_cmpstr(location, ==, "/admin/notices?done=matrix-ended");
	while (g_main_context_iteration(NULL, FALSE))
		;
	g_assert_cmpuint(calls_to(h, "POST " CLIENT "/logout"), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices matrix sign-in ended: by=root *"), ==, 1);
	home_free(h);
}

/* Spec: An invitation; and an encrypted room sent anyway. */
static void
test_invitation(Fixture *fx, gconstpointer data)
{
	Home *h = home_new();
	g_autofree gchar *setup = NULL;
	g_autofree gchar *fields = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *location = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;

	webhook_on(fx);
	before = stored(fx);
	sign_in(fx, h, NULL, NULL);
	setup = setup_of(fx);
	/* The encrypted one, sent anyway: the homeserver says it is, and nothing
	 * is saved. */
	fields = g_strdup_printf("setup=%s&room=%%21vault%%3Aexample.com&name=Vault", setup);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/rooms", fields, &page, NULL), ==, 409);
	said = notice_of(page, "error");
	assert_has(said, "The room is encrypted, and Axis sends plain text.");
	/* The rooms again, to choose another. */
	assert_has(page, ">The Lantern Keepers</label>");
	after = stored(fx);
	g_assert_cmpstr(after, ==, before);
	/* An invitation the homeserver no longer has. */
	home_answer(h, "POST " CLIENT "/join/*", 403, "{\"errcode\":\"M_FORBIDDEN\",\"error\":\"You are not invited\"}");
	g_free(fields);
	g_free(page);
	fields = g_strdup_printf("setup=%s&room=%%21asked%%3Aexample.com&name=Night", setup);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/rooms", fields, &page, NULL), ==, 409);
	g_free(said);
	said = notice_of(page, "error");
	g_assert_cmpstr(said, ==, "The account could not join the room (the homeserver answered 403): the invitation may "
		"have been withdrawn. Choose another room.");
	assert_lacks(page, "You are not invited");
	/* One it has: joined, checked, saved. */
	home_answer(h, "POST " CLIENT "/join/*", 200, "{\"room_id\":\"!asked:example.com\"}");
	g_free(page);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/rooms", fields, &page, &location), ==, 303);
	g_assert_cmpstr(location, ==, "/admin/notices?done=matrix-added");
	g_assert_cmpuint(calls_to(h, "POST " CLIENT "/join/!asked:example.com"), ==, 2);
	g_assert_cmpuint(calls_to(h, "GET " CLIENT "/rooms/!asked:example.com/state/m.room.encryption/"), ==, 1);
	{
		g_autofree gchar *room = value_of(fx, 1, "room", NULL);
		g_autofree gchar *name = value_of(fx, 1, "name", NULL);

		g_assert_cmpstr(room, ==, "!asked:example.com");
		g_assert_cmpstr(name, ==, "Night");
	}
	g_assert_cmpint(axis_test_plugins_state(&fx->p, ID), ==, AXIS_PLUGIN_ACTIVE);
	home_free(h);
}

/* Spec: More rooms than are listed. */
static void
test_more_rooms(Fixture *fx, gconstpointer data)
{
	Home *h = home_new();
	g_autoptr(GString) sync = g_string_new("{\"rooms\":{\"join\":{");
	g_autofree gchar *page = NULL;
	guint i;

	webhook_on(fx);
	for (i = 0; i < 130; i++)
		g_string_append_printf(sync, "%s\"!room%03u:example.com\":{\"state\":{\"events\":[{\"type\":\"m.room.name\","
			"\"state_key\":\"\",\"content\":{\"name\":\"Room %03u\"}}]}}", i > 0 ? "," : "", i, i);
	g_string_append(sync, "},\"invite\":{");
	for (i = 0; i < 25; i++)
		g_string_append_printf(sync, "%s\"!asked%02u:example.com\":{}", i > 0 ? "," : "", i);
	g_string_append(sync, "}}}");
	home_answer(h, "GET " CLIENT "/sync", 200, sync->str);
	sign_in(fx, h, NULL, NULL);
	page = get(fx, fx->admin, "/admin/notices/matrix/rooms", 200);
	/* The first hundred by name, then the first twenty invitations. */
	g_assert_cmpuint(count_of(page, "type=\"radio\""), ==, 120);
	assert_has(page, ">Room 000</label>");
	assert_has(page, ">Room 099</label>");
	assert_lacks(page, ">Room 100</label>");
	assert_has(page, "30 more rooms are not listed. Axis lists 100 rooms at the most. For another room, type its id "
		"on the destination&#39;s form.");
	assert_has(page, "5 more invitations are not listed.");
	g_assert_cmpuint(calls_to(h, "GET " CLIENT "/sync"), ==, 1);
	home_free(h);
}

/* ── Create a room ──────────────────────────────────────────────── */

/* Spec: Create a room and invite a person. */
static void
test_create(Fixture *fx, gconstpointer data)
{
	Home *h = home_new();
	g_autofree gchar *setup = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *fields = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *location = NULL;
	g_autofree gchar *field = NULL;
	g_autoptr(Call) create = NULL;

	webhook_on(fx);
	sign_in(fx, h, NULL, NULL);
	setup = setup_of(fx);
	page = get(fx, fx->admin, "/admin/notices/matrix/create", 200);
	assert_has(page, "action=\"/admin/notices/matrix/create\"");
	field = field_value(page, "room_name");
	g_assert_cmpstr(field, ==, "Axis notices");
	/* A person picked from a search fills the field. */
	g_free(page);
	page = get(fx, fx->admin, "/admin/notices/matrix/create?invite=%40ann%3Aexample.com", 200);
	g_free(field);
	field = field_value(page, "invite");
	g_assert_cmpstr(field, ==, "@ann:example.com");
	/* Not an id: not filled. */
	g_free(page);
	page = get(fx, fx->admin, "/admin/notices/matrix/create?invite=%22%3E%3Cb%3E", 200);
	g_free(field);
	field = field_value(page, "invite");
	g_assert_cmpstr(field, ==, "");
	assert_unmarked(page);
	/* Inviting the account itself. */
	fields = g_strdup_printf("setup=%s&room_name=Axis+notices&invite=%%40axis%%3Aexample.com&name=Desk", setup);
	g_free(page);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/create", fields, &page, NULL), ==, 409);
	said = notice_of(page, "error");
	assert_has(said, "That is the account you signed in with");
	/* Not an id. */
	g_free(fields);
	g_free(page);
	fields = g_strdup_printf("setup=%s&room_name=Axis+notices&invite=ann&name=Desk", setup);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/create", fields, &page, NULL), ==, 409);
	g_free(said);
	said = notice_of(page, "error");
	g_assert_cmpstr(said, ==, "The person to invite must be a Matrix id, such as @ann:example.com.");
	g_assert_cmpuint(calls_to(h, "POST " CLIENT "/createRoom"), ==, 0);
	/* Made encrypted by the homeserver's own setting: not used. */
	home_answer(h, "GET " CLIENT "/rooms/!made:example.com/state/m.room.encryption/", 200,
		"{\"algorithm\":\"m.megolm.v1.aes-sha2\"}");
	g_free(fields);
	g_free(page);
	fields = g_strdup_printf("setup=%s&room_name=Axis+notices&invite=%%40ann%%3Aexample.com&name=Desk&"
		"events%%3Ashown=yes&events%%3Aattention.raised=yes", setup);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/create", fields, &page, NULL), ==, 409);
	g_free(said);
	said = notice_of(page, "error");
	assert_has(said, "Axis created the room !made:example.com, but the homeserver made it encrypted by its own "
		"setting");
	g_assert_false(secret_set(fx, 1, "url"));
	/* Created as asked, invited, and saved. */
	home_answer(h, "GET " CLIENT "/rooms/!made:example.com/state/m.room.encryption/", 404, "{\"errcode\":"
		"\"M_NOT_FOUND\"}");
	g_free(page);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/create", fields, &page, &location), ==, 303);
	g_assert_cmpstr(location, ==, "/admin/notices?done=matrix-added");
	create = last_call(h, "POST " CLIENT "/createRoom");
	g_assert_cmpstr(create->auth, ==, "Bearer " TOKEN);
	assert_has(create->body, "\"name\":\"Axis notices\"");
	assert_has(create->body, "\"preset\":\"trusted_private_chat\"");
	assert_has(create->body, "\"visibility\":\"private\"");
	assert_has(create->body, "\"invite\":[\"@ann:example.com\"]");
	assert_lacks(create->body, "m.room.encryption");
	{
		g_autofree gchar *room = value_of(fx, 1, "room", NULL);
		g_autofree gchar *name = value_of(fx, 1, "name", NULL);
		g_autofree gchar *events = value_of(fx, 1, "events", NULL);

		g_assert_cmpstr(room, ==, "!made:example.com");
		g_assert_cmpstr(name, ==, "Desk");
		g_assert_cmpstr(g_strstrip(events), ==, "attention.raised");
	}
	g_assert_cmpint(axis_test_plugins_state(&fx->p, ID), ==, AXIS_PLUGIN_ACTIVE);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices matrix room created: *by=root *"), ==, 1);
	/* Each refusal too: the account itself, not an id, encrypted. */
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices matrix room created refused: *"), ==, 3);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices added: destination=1 by=root *"), ==, 1);
	/* Nobody to invite: the room alone. */
	sign_in(fx, h, NULL, NULL);
	g_free(setup);
	setup = setup_of(fx);
	g_free(fields);
	g_free(location);
	fields = g_strdup_printf("setup=%s&room_name=Second&invite=&name=Phone", setup);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/create", fields, NULL, &location), ==, 303);
	g_clear_pointer(&create, call_free);
	create = last_call(h, "POST " CLIENT "/createRoom");
	assert_lacks(create->body, "invite");
	{
		g_autofree gchar *room = value_of(fx, 2, "room", NULL);

		g_assert_cmpstr(room, ==, "!made:example.com");
	}
	home_free(h);
}

/* Spec: Find the person to invite. */
static void
test_find(Fixture *fx, gconstpointer data)
{
	Home *h = home_new();
	g_autofree gchar *page = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(Call) search = NULL;

	webhook_on(fx);
	sign_in(fx, h, NULL, NULL);
	/* Found: each with the display name, the id, and a link that fills the
	 * field. */
	page = get(fx, fx->admin, "/admin/notices/matrix/create?find=ann", 200);
	search = last_call(h, "POST " CLIENT "/user_directory/search");
	g_assert_cmpstr(search->auth, ==, "Bearer " TOKEN);
	assert_has(search->body, "\"search_term\":\"ann\"");
	assert_has(search->body, "\"limit\":10");
	assert_has(page, "Ann Example");
	assert_has(page, "@ann:example.com");
	assert_has(page, "href=\"/admin/notices/matrix/create?invite=%40ann%3Aexample.com\"");
	/* One without a display name shows the id. */
	assert_has(page, "href=\"/admin/notices/matrix/create?invite=%40bo%3Aexample.com\"");
	/* Nobody. */
	home_answer(h, "POST " CLIENT "/user_directory/search", 200, "{\"limited\":false,\"results\":[]}");
	g_free(page);
	page = get(fx, fx->admin, "/admin/notices/matrix/create?find=zed", 200);
	assert_has(page, "Nobody was found. Type the person&#39;s Matrix id below, such as @ann:example.com.");
	/* Refused: say so, and how to go on. */
	home_answer(h, "POST " CLIENT "/user_directory/search", 403, "{\"errcode\":\"M_FORBIDDEN\",\"error\":\"<b>no</b>\"}");
	g_free(page);
	page = get(fx, fx->admin, "/admin/notices/matrix/create?find=zed", 200);
	said = notice_of(page, "error");
	g_assert_cmpstr(said, ==, "The homeserver did not search its user directory (it answered 403). Type the person's "
		"Matrix id instead, such as @ann:example.com.");
	assert_unmarked(page);
	/* Too long: not sent. */
	path = g_strdup_printf("/admin/notices/matrix/create?find=%0101d", 0);
	g_free(page);
	page = get(fx, fx->admin, path, 200);
	g_free(said);
	said = notice_of(page, "error");
	g_assert_cmpstr(said, ==, "Search for at most 100 characters.");
	g_assert_cmpuint(calls_to(h, "POST " CLIENT "/user_directory/search"), ==, 3);
	/* An empty search: nothing sent. */
	g_free(page);
	page = get(fx, fx->admin, "/admin/notices/matrix/create?find=", 200);
	g_assert_cmpuint(calls_to(h, "POST " CLIENT "/user_directory/search"), ==, 3);
	home_free(h);
}

/* ── What a homeserver answers is data ──────────────────────────── */

/* Spec: What the homeserver says is text. */
static void
test_hostile(Fixture *fx, gconstpointer data)
{
	Home *h = home_new();
	g_autofree gchar *page = NULL;
	g_autofree gchar *found = NULL;
	g_autofree gchar *long_name = NULL;
	g_autofree gchar *sync = NULL;

	webhook_on(fx);
	/* A name of a thousand characters. */
	long_name = g_strnfill(1000, 'A');
	sync = g_strdup_printf("{\"rooms\":{\"join\":{"
		"\"!one:example.com\":{\"state\":{\"events\":[{\"type\":\"m.room.name\",\"state_key\":\"\","
		"\"content\":{\"name\":\"<script>alert(1)</script>\\u202eevil\\nline\"}}]}},"
		"\"!two:example.com\":{\"state\":{\"events\":[{\"type\":\"m.room.name\",\"state_key\":\"\","
		"\"content\":{\"name\":\"\\\"><img src=x onerror=alert(1)>\"}}]}},"
		"\"!three:example.com\":{\"state\":{\"events\":[{\"type\":\"m.room.name\",\"state_key\":\"not-empty\","
		"\"content\":{\"name\":\"Not the room's\"}}]}},"
		"\"!four:example.com\":{\"state\":{\"events\":[{\"type\":\"m.room.name\",\"state_key\":\"\","
		"\"content\":{\"name\":\"%s\"}}]}},"
		"\"!bad/room:example.com\":{},"
		"\"not a room\":{},"
		"\"!one:example.com\":{}},"
		"\"invite\":{\"!one:example.com\":{}}}}", long_name);
	home_answer(h, "GET " CLIENT "/sync", 200, sync);
	home_answer(h, "POST " CLIENT "/user_directory/search", 200, "{\"results\":["
		"{\"user_id\":\"@x:example.com\",\"display_name\":\"<b>bold</b>\"},"
		"{\"user_id\":\"\\\"><img src=x>\",\"display_name\":\"Forged\"},"
		"{\"user_id\":\"@x:example.com\",\"display_name\":\"Twice\"}]}");
	sign_in(fx, h, NULL, NULL);
	page = get(fx, fx->admin, "/admin/notices/matrix/rooms", 200);
	assert_unmarked(page);
	assert_has(page, "&lt;script&gt;alert(1)&lt;/script&gt; evil line</label>");
	assert_lacks(page, "\xe2\x80\xae");
	/* A name cut to 80 characters. */
	assert_has(page, ">AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA</label>");
	/* A state event of another key names nothing. */
	assert_lacks(page, "Not the room");
	/* An id out of form is left out; a room is listed once. */
	assert_lacks(page, "bad/room");
	assert_lacks(page, "not a room");
	g_assert_cmpuint(count_of(page, "value=\"!one:example.com\""), ==, 1);
	g_assert_cmpuint(count_of(page, "type=\"radio\""), ==, 4);
	found = get(fx, fx->admin, "/admin/notices/matrix/create?find=x", 200);
	assert_unmarked(found);
	assert_has(found, "&lt;b&gt;bold&lt;/b&gt;");
	assert_lacks(found, "Forged");
	assert_lacks(found, "Twice");
	/* A room id from the homeserver is taken only in form. */
	{
		g_autofree gchar *setup = setup_of(fx);
		g_autofree gchar *fields = g_strdup_printf("setup=%s&room_name=Notices&invite=&name=Desk", setup);
		g_autofree gchar *said = NULL;
		g_autofree gchar *created = NULL;

		home_answer(h, "POST " CLIENT "/createRoom", 200, "{\"room_id\":\"!evil/../x\"}");
		g_assert_cmpuint(post(fx, "/admin/notices/matrix/create", fields, &created, NULL), ==, 409);
		said = notice_of(created, "error");
		g_assert_cmpstr(said, ==, "The homeserver's answer did not hold the new room's id in a form Axis takes.");
		g_assert_false(secret_set(fx, 1, "url"));
	}
	home_free(h);
}

/* Spec: The password and the token are not shown. */
static void
test_secrets(Fixture *fx, gconstpointer data)
{
	Home *h = home_new();
	g_autofree gchar *address = address_of(h);
	g_autoptr(GPtrArray) seen = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *setup = NULL;
	g_autofree gchar *fields = NULL;
	const gchar *const paths[] = { "/admin/notices", "/admin/notices/1", "/admin/notices/matrix",
		"/admin/notices/matrix?for=1", "/admin/notices/" "../plugins/" ID, NULL };
	gchar *body = NULL;
	gchar *location = NULL;
	guint i;

	webhook_on(fx);
	/* A failed sign-in, a sign-in, each page, a save. */
	home_answer(h, "POST " CLIENT "/login", 403, "{}");
	fields = g_strdup_printf("homeserver=%s&user=axis&password=" PASSWORD "&for=", address);
	post(fx, "/admin/notices/matrix/sign-in", fields, &body, &location);
	g_ptr_array_add(seen, body);
	g_ptr_array_add(seen, location);
	home_answer(h, "POST " CLIENT "/login", 200, "{\"user_id\":\"" ACCOUNT "\",\"access_token\":\"" TOKEN "\"}");
	post(fx, "/admin/notices/matrix/sign-in", fields, &body, &location);
	g_ptr_array_add(seen, body);
	g_ptr_array_add(seen, location);
	g_ptr_array_add(seen, get(fx, fx->admin, "/admin/notices/matrix/rooms", 200));
	g_ptr_array_add(seen, get(fx, fx->admin, "/admin/notices/matrix", 200));
	g_ptr_array_add(seen, get(fx, fx->admin, "/admin/notices/matrix/create?find=ann", 200));
	setup = setup_of(fx);
	g_free(fields);
	fields = g_strdup_printf("setup=%s&room=%%21lantern%%3Aexample.com&name=Lantern", setup);
	post(fx, "/admin/notices/matrix/rooms", fields, &body, &location);
	g_ptr_array_add(seen, body);
	g_ptr_array_add(seen, location);
	for (i = 0; paths[i] != NULL; i++) {
		AxisTestReply reply = axis_test_web_request(fx->session, fx->port, "GET", paths[i], fx->admin, NULL, NULL);

		g_ptr_array_add(seen, g_strdup(reply.body));
		axis_test_reply_clear(&reply);
	}
	for (i = 0; i < seen->len; i++) {
		const gchar *text = g_ptr_array_index(seen, i);

		assert_lacks(text, PASSWORD);
		assert_lacks(text, TOKEN);
	}
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "*" PASSWORD "*"), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "*" TOKEN "*"), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "*" "lantern-pw" "*"), ==, 0);
	/* What the homeserver was sent: the password only in the body of a
	 * login, the token only in the Authorization header. */
	g_mutex_lock(&h->lock);
	for (i = 0; i < h->calls->len; i++) {
		const Call *c = g_ptr_array_index(h->calls, i);

		assert_lacks(c->line, PASSWORD);
		assert_lacks(c->query, PASSWORD);
		assert_lacks(c->line, TOKEN);
		assert_lacks(c->query, TOKEN);
		assert_lacks(c->body, TOKEN);
		if (strcmp(c->line, "POST " CLIENT "/login") != 0)
			assert_lacks(c->body, PASSWORD);
		assert_lacks(c->auth, PASSWORD);
	}
	g_mutex_unlock(&h->lock);
	/* Kept as the destination's token, a secret of the plugin's like one
	 * typed on its form; the password nowhere. */
	g_assert_true(secret_set(fx, 1, "token"));
	{
		g_autofree gchar *settings = stored(fx);

		assert_lacks(settings, PASSWORD);
	}
	home_free(h);
}

/* ── A sign-in that ended, and a form drawn before a change ─────── */

/* Spec: A sign-in that ended. */
static void
test_ended(Fixture *fx, gconstpointer data)
{
	Home *h = home_new();
	g_autofree gchar *setup = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *fields = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *location = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autoptr(Call) logout = NULL;

	webhook_on(fx);
	before = stored(fx);
	/* Not used for fifteen minutes: forgotten, and its token logged out. */
	sign_in(fx, h, NULL, NULL);
	setup = setup_of(fx);
	axis_web_plugins_age_matrix_sign_ins(fx->ui, 16 * G_TIME_SPAN_MINUTE);
	location = get_to(fx, "/admin/notices/matrix/rooms");
	g_assert_cmpstr(location, ==, "/admin/notices/matrix");
	wait_for_call(h, "POST " CLIENT "/logout");
	logout = last_call(h, "POST " CLIENT "/logout");
	g_assert_cmpstr(logout->auth, ==, "Bearer " TOKEN);
	/* A form of it: said so, nothing saved. */
	fields = g_strdup_printf("setup=%s&room=%%21lantern%%3Aexample.com&name=Lantern", setup);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/rooms", fields, &page, NULL), ==, 409);
	said = notice_of(page, "error");
	assert_has(said, "Your sign-in to Matrix has ended");
	after = stored(fx);
	g_assert_cmpstr(after, ==, before);
	/* Signed in again: the sign-in before ends, its forms with it. */
	sign_in(fx, h, NULL, NULL);
	g_free(setup);
	setup = setup_of(fx);
	sign_in(fx, h, NULL, NULL);
	second = setup_of(fx);
	g_assert_cmpstr(second, !=, setup);
	wait_for_call(h, "POST " CLIENT "/logout");
	g_free(fields);
	g_free(page);
	fields = g_strdup_printf("setup=%s&room=%%21lantern%%3Aexample.com&name=Lantern", setup);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/rooms", fields, &page, NULL), ==, 409);
	g_free(said);
	said = notice_of(page, "error");
	assert_has(said, "Your sign-in to Matrix has ended");
	/* No form id at all: the same. */
	g_free(page);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/create", "room_name=X&invite=", &page, NULL), ==, 409);
	assert_has(page, "Your sign-in to Matrix has ended");
	/* Start again: forgotten, logged out. */
	g_free(fields);
	g_free(location);
	fields = g_strdup_printf("setup=%s", second);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/cancel", fields, NULL, &location), ==, 303);
	g_assert_cmpstr(location, ==, "/admin/notices?done=matrix-ended");
	{
		gint64 until = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;

		while (calls_to(h, "POST " CLIENT "/logout") < 3 && g_get_monotonic_time() < until) {
			while (g_main_context_iteration(NULL, FALSE))
				;
			g_usleep(10000);
		}
	}
	g_assert_cmpuint(calls_to(h, "POST " CLIENT "/logout"), ==, 3);
	g_free(location);
	location = get_to(fx, "/admin/notices/matrix/rooms");
	g_assert_cmpstr(location, ==, "/admin/notices/matrix");
	g_free(page);
	page = get(fx, fx->admin, "/admin/notices?done=matrix-ended", 200);
	g_free(said);
	said = notice_of(page, "ok");
	g_assert_cmpstr(said, ==, "Axis forgot your sign-in to Matrix, and saved nothing.");
	after = (g_free(after), stored(fx));
	g_assert_cmpstr(after, ==, before);
	home_free(h);
}

/* Spec: A destination changed meanwhile. */
static void
test_stale(Fixture *fx, gconstpointer data)
{
	Home *h = home_new();
	g_autofree gchar *place = NULL;
	g_autofree gchar *start = NULL;
	g_autofree gchar *setup = NULL;
	g_autofree gchar *fields = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *location = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *address = address_of(h);

	webhook_on(fx);
	matrix_destination(fx, 1, "Desk", h, "!old:example.com", "download.failed\nattention.raised");
	start = get(fx, fx->admin, "/admin/notices/matrix?for=1", 200);
	assert_has(start, "Choose the room of Desk");
	place = field_value(start, "place");
	/* Removed and added again while the room was chosen: refused, nothing
	 * of the new one changed. */
	sign_in(fx, h, "1", place);
	g_free(setup);
	setup = setup_of(fx);
	{
		g_autofree gchar *remove = g_strdup_printf("place=%s&confirm=yes", place);
		g_autofree gchar *add = g_strdup_printf("name=Phone&kind=ntfy&url=https%%3A%%2F%%2Fntfy.example.com%%2Faxis&"
			"events%%3Ashown=yes&events%%3Adownload.failed=yes");

		g_assert_cmpuint(post(fx, "/admin/notices/1/remove", remove, NULL, NULL), ==, 303);
		g_assert_cmpuint(post(fx, "/admin/notices/new", add, NULL, NULL), ==, 303);
	}
	before = stored(fx);
	g_free(fields);
	g_free(page);
	fields = g_strdup_printf("setup=%s&room=%%21lantern%%3Aexample.com", setup);
	g_assert_cmpuint(post(fx, "/admin/notices/matrix/rooms", fields, &page, NULL), ==, 409);
	said = notice_of(page, "error");
	g_assert_cmpstr(said, ==, "This destination was changed or removed in the meantime, so Axis saved nothing. Open "
		"it again from the list.");
	after = stored(fx);
	g_assert_cmpstr(after, ==, before);
	{
		g_autofree gchar *kind = value_of(fx, 1, "kind", NULL);

		g_assert_cmpstr(kind, ==, "ntfy");
	}
	/* A sign-in from a form drawn before that: refused before anything is
	 * sent. */
	{
		guint calls = calls_of(h);
		g_autofree gchar *stale = g_strdup_printf("homeserver=%s&user=axis&password=" PASSWORD "&for=1&place=%s",
			address, place);

		g_free(page);
		g_assert_cmpuint(post(fx, "/admin/notices/matrix/sign-in", stale, &page, NULL), ==, 409);
		g_free(said);
		said = notice_of(page, "error");
		assert_has(said, "This destination was changed or removed in the meantime");
		g_assert_cmpuint(calls_of(h), ==, calls);
	}
	/* No such destination. */
	g_free(page);
	page = get(fx, fx->admin, "/admin/notices/matrix?for=4", 404);
	g_free(page);
	page = get(fx, fx->admin, "/admin/notices/matrix?for=9", 404);
	home_free(h);
}

/* ── Who may ────────────────────────────────────────────────────── */

static const struct
{
	const gchar *method;
	const gchar *path;
	const gchar *form;
} routes[] = {
	{ "GET", "/admin/notices/matrix", NULL },
	{ "GET", "/admin/notices/matrix/rooms", NULL },
	{ "GET", "/admin/notices/matrix/create", NULL },
	{ "POST", "/admin/notices/matrix/sign-in", "homeserver=http%3A%2F%2F127.0.0.1%3A1&user=axis&password=x&for=" },
	{ "POST", "/admin/notices/matrix/token", "homeserver=http%3A%2F%2F127.0.0.1%3A1&token=abc&for=" },
	{ "POST", "/admin/notices/matrix/rooms", "setup=x&room=%21a%3Aexample.com" },
	{ "POST", "/admin/notices/matrix/create", "setup=x&room_name=X&invite=" },
	{ "POST", "/admin/notices/matrix/cancel", "setup=x" }
};

/* Spec: Not an administrator; and a forged form. */
static void
test_not_admin(Fixture *fx, gconstpointer data)
{
	Home *h = home_new();
	g_autofree gchar *token = token_of(fx, fx->user);
	g_autofree gchar *address = address_of(h);
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	guint i;

	webhook_on(fx);
	before = stored(fx);
	for (i = 0; i < G_N_ELEMENTS(routes); i++) {
		g_autofree gchar *form = routes[i].form != NULL ? g_strdup(routes[i].form) : NULL;
		gboolean reads = strcmp(routes[i].method, "GET") == 0;
		AxisTestReply reply;

		/* The stand-in's address, so that a call would be seen. */
		if (form != NULL && strstr(form, "127.0.0.1%3A1&") != NULL) {
			g_autofree gchar *rest = g_strdup(strstr(form, "&"));

			g_free(form);
			form = g_strdup_printf("homeserver=%s%s", address, rest);
		}
		if (reads)
			g_free(get(fx, fx->user, routes[i].path, 403));
		else
			g_assert_cmpuint(post_with(fx, fx->user, routes[i].path, form, token, NULL, NULL), ==, 403);
		reply = axis_test_web_request(fx->session, fx->port, routes[i].method, routes[i].path, fx->requester, NULL,
			form);
		g_assert_cmpuint(reply.status, >=, 300);
		g_assert_cmpuint(reply.status, <, 500);
		axis_test_reply_clear(&reply);
		reply = axis_test_web_request(fx->session, fx->port, routes[i].method, routes[i].path, NULL, NULL, form);
		g_assert_cmpuint(reply.status, >=, 300);
		g_assert_cmpuint(reply.status, <, 500);
		if (reads)
			assert_has(axis_test_reply_header(&reply, "Location"), "/login");
		axis_test_reply_clear(&reply);
		/* An administrator's session without its token. */
		if (!reads) {
			g_assert_cmpuint(post_with(fx, fx->admin, routes[i].path, form, NULL, NULL, NULL), ==, 403);
			g_assert_cmpuint(post_with(fx, fx->admin, routes[i].path, form, "forged-token", NULL, NULL), ==, 403);
		}
	}
	after = stored(fx);
	g_assert_cmpstr(after, ==, before);
	g_assert_cmpuint(calls_of(h), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices matrix *"), ==, 0);
	home_free(h);
}

#define ADD(path, data, func) AXIS_TEST_ADD_DB_CASE("/web-notify-matrix/" path, Fixture, data, func)

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	ADD("sign-in", NULL, test_sign_in);
	ADD("wrong-password", NULL, test_wrong_password);
	ADD("no-password-login", NULL, test_no_password_login);
	ADD("token", NULL, test_token);
	ADD("choose", NULL, test_choose);
	ADD("invitation", NULL, test_invitation);
	ADD("more-rooms", NULL, test_more_rooms);
	ADD("create", NULL, test_create);
	ADD("find", NULL, test_find);
	ADD("hostile", NULL, test_hostile);
	ADD("secrets", NULL, test_secrets);
	ADD("ended", NULL, test_ended);
	ADD("stale", NULL, test_stale);
	ADD("not-admin", NULL, test_not_admin);
	return g_test_run();
}
