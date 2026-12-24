/*
 * test-web-notify.c - the page Notices: the Webhook notifier's destinations
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Axis's own Webhook notifier, through the Plugins pages' module, with a
 * local server for the tests it sends.  Every address and token here is
 * made up.
 */

#include <glib.h>
#include <glib/gstdio.h>
#include <htmx-glib.h>
#include <json-glib/json-glib.h>
#include <libsoup/soup.h>
#include <string.h>

#include "axis-test-case.h"
#include "axis-test-plugin.h"
#include "axis-test-web.h"
#include "core/axis-module.h"
#include "web/axis-web.h"
#include "web/axis-web-auth.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-notify.h"
#include "web/axis-web-plugins.h"

AXIS_TEST_PLUGIN_MAIN;

#define ID "webhook"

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

/* Axis's own Webhook notifier, into the administrator's folder. */
static void
copy_webhook(Fixture *fx)
{
	g_autofree gchar *from = g_build_filename(AXIS_BUILT_PLUGINS, ID ".so", NULL);
	g_autofree gchar *to = g_build_filename(fx->p.dir, ID ".so", NULL);
	g_autofree gchar *bytes = NULL;
	gsize length = 0;

	g_assert_true(g_file_get_contents(from, &bytes, &length, NULL));
	g_assert_true(g_file_set_contents(to, bytes, (gssize)length, NULL));
	g_assert_cmpint(g_chmod(to, 0644), ==, 0);
}

/* @data: NULL, Axis's own plugins; "off", plugins off; "held", off where
 * Axis runs, with a manager that holds what plugins guard; "safe",
 * --no-plugins; "none", no Webhook notifier; "copy", Axis's own Webhook
 * notifier in the administrator's folder, where its file can change. */
static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	const gchar *what = data;

	memset(fx, 0, sizeof(*fx));
	/* What each test counts in the log is its own. */
	axis_test_log_init();
	axis_test_log_reset();
	fx->p.own = what == NULL || strcmp(what, "safe") == 0 || strcmp(what, "held") == 0;
	fx->p.safe = what != NULL && (strcmp(what, "safe") == 0 || strcmp(what, "held") == 0);
	if (!axis_test_plugins_setup(&fx->p))
		return;
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "plugin *");
	if (g_strcmp0(what, "copy") == 0)
		copy_webhook(fx);
	if (g_strcmp0(what, "off") != 0)
		axis_test_plugins_start(&fx->p);
	fx->registry = axis_module_registry_new();
	fx->ui = axis_web_plugins_new(fx->p.manager, fx->p.pool);
	axis_web_plugins_set_plugins_off(fx->ui, g_strcmp0(what, "held") == 0);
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

/* ── A local server, for the tests the page sends ───────────────── */

typedef struct
{
	SoupServer   *server;
	GMainContext *context;
	GMainLoop    *loop;
	GThread      *thread;
	guint         port;
	gint          status;
	GMutex        lock;
	guint         requests;
	gchar        *last;      /* the last request's method, path and Authorization */
} Server;

static void
on_request(SoupServer *server, SoupServerMessage *message, const char *path, GHashTable *query, gpointer data)
{
	Server *s = data;

	const gchar *auth = soup_message_headers_get_one(soup_server_message_get_request_headers(message),
		"Authorization");

	g_mutex_lock(&s->lock);
	s->requests++;
	g_free(s->last);
	s->last = g_strdup_printf("%s %s %s", soup_server_message_get_method(message), path, auth != NULL ? auth : "-");
	g_mutex_unlock(&s->lock);
	soup_server_message_set_status(message, (guint)s->status, NULL);
}

static gpointer
server_thread(gpointer data)
{
	Server *s = data;

	g_main_context_push_thread_default(s->context);
	s->server = soup_server_new(NULL, NULL);
	soup_server_add_handler(s->server, NULL, on_request, s, NULL);
	g_assert_true(soup_server_listen_local(s->server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, NULL));
	{
		GSList *uris = soup_server_get_uris(s->server);

		g_atomic_int_set(&s->port, g_uri_get_port(uris->data));
		g_slist_free_full(uris, (GDestroyNotify)g_uri_unref);
	}
	g_main_loop_run(s->loop);
	soup_server_disconnect(s->server);
	g_object_unref(s->server);
	while (g_main_context_iteration(s->context, FALSE))
		;
	g_main_context_pop_thread_default(s->context);
	return NULL;
}

static Server *
server_new(void)
{
	Server *s = g_new0(Server, 1);

	s->status = 204;
	g_mutex_init(&s->lock);
	s->context = g_main_context_new();
	s->loop = g_main_loop_new(s->context, FALSE);
	s->thread = g_thread_new("server", server_thread, s);
	while (g_atomic_int_get(&s->port) == 0)
		g_usleep(1000);
	return s;
}

static void
server_free(Server *s)
{
	g_main_loop_quit(s->loop);
	g_thread_join(s->thread);
	g_main_loop_unref(s->loop);
	g_main_context_unref(s->context);
	g_mutex_clear(&s->lock);
	g_free(s->last);
	g_free(s);
}

static gchar *
last_of(Server *s)
{
	gchar *last;

	g_mutex_lock(&s->lock);
	last = g_strdup(s->last != NULL ? s->last : "");
	g_mutex_unlock(&s->lock);
	return last;
}

static guint
requests_of(Server *s)
{
	guint n;

	g_mutex_lock(&s->lock);
	n = s->requests;
	g_mutex_unlock(&s->lock);
	return n;
}

static gchar *
url_of(Server *s)
{
	return g_strdup_printf("http://127.0.0.1:%u/hook/topic", s->port);
}

/* ── Requests ───────────────────────────────────────────────────── */

static gchar *
get(Fixture *fx, const gchar *cookie, const gchar *path, guint status)
{
	AxisTestReply reply = axis_test_web_request(fx->session, fx->port, "GET", path, cookie, NULL, NULL);
	gchar *body;

	if (reply.status != status)
		g_error("GET %s: %u, not %u: %.400s", path, reply.status, status, reply.body);
	body = g_strdup(reply.body);
	axis_test_reply_clear(&reply);
	return body;
}

/* A post: its status, and its body and Location when asked for. */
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

/* An administrator's post, with the session's token. */
static guint
post(Fixture *fx, const gchar *path, const gchar *form, gchar **body)
{
	g_autofree gchar *token = token_of(fx, fx->admin);

	return post_with(fx, fx->admin, path, form, token, body, NULL);
}

/* The same, for where it sends the browser. */
static guint
post_to(Fixture *fx, const gchar *path, const gchar *form, gchar **location)
{
	g_autofree gchar *token = token_of(fx, fx->admin);

	return post_with(fx, fx->admin, path, form, token, NULL, location);
}

static void
assert_has(const gchar *text, const gchar *part)
{
	if (strstr(text, part) == NULL)
		g_error("expected \"%s\" in: %.3000s", part, text);
}

static void
assert_lacks(const gchar *text, const gchar *part)
{
	if (strstr(text, part) != NULL)
		g_error("did not expect \"%s\" in: %.3000s", part, strstr(text, part));
}

/* @html's text as it reads. */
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

static guint
count_of(const gchar *text, const gchar *part)
{
	guint n = 0;
	const gchar *p;

	for (p = strstr(text, part); p != NULL; p = strstr(p + 1, part))
		n++;
	return n;
}

/* ── The plugin ─────────────────────────────────────────────────── */

/* Everything the plugin keeps of its settings, as text. */
static gchar *
stored(Fixture *fx)
{
	gchar *text = axis_test_db_query(fx->p.db, "SELECT coalesce((SELECT settings::text FROM plugin WHERE id = '" ID
		"'), '')");

	return text != NULL ? text : g_strdup("");
}

static gchar *
stored_value(Fixture *fx, const gchar *key)
{
	g_autofree gchar *sql = g_strdup_printf("SELECT coalesce((SELECT settings->>'%s' FROM plugin WHERE id = '" ID "'),"
		" '')", key);
	gchar *text = axis_test_db_query(fx->p.db, sql);

	return text != NULL ? text : g_strdup("");
}

static void
webhook_on(Fixture *fx)
{
	g_assert_cmpint(axis_test_plugins_enable(&fx->p, ID), ==, AXIS_PLUGIN_ACTIVE);
	axis_test_plugins_set(&fx->p, ID, "timeout", "2");
}

static void
webhook_off(Fixture *fx)
{
	g_assert_true(axis_plugin_manager_disable(fx->p.manager, ID, NULL));
}

static AxisPluginState
webhook_state(Fixture *fx)
{
	return axis_test_plugins_state(&fx->p, ID);
}

/* Destination @n's setting @base. */
static void
set_of(Fixture *fx, guint n, const gchar *base, const gchar *value)
{
	g_autofree gchar *key = n == 1 ? g_strdup(base) : g_strdup_printf("%s_%u", base, n);

	axis_test_plugins_set(&fx->p, ID, key, value);
}

/* Destination @n's value of @base as the plugin has it ("" for a secret). */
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

/* Destination @n, set up on the plugin's own side. */
static void
destination(Fixture *fx, guint n, const gchar *name, const gchar *url, const gchar *events)
{
	set_of(fx, n, "url", url);
	set_of(fx, n, "kind", "ntfy");
	set_of(fx, n, "name", name);
	set_of(fx, n, "events", events);
}

static gchar *
answer_of(Fixture *fx, guint n)
{
	g_autofree gchar *key = g_strdup_printf("answer:%u", n);

	return axis_test_plugins_data(&fx->p, ID, key);
}

static void
put_answer(Fixture *fx, guint n, const gchar *value)
{
	g_autofree gchar *key = g_strdup_printf("answer:%u", n);
	const gchar *params[3] = { ID, key, value };

	g_assert_true(axis_db_pool_exec(fx->p.pool, "INSERT INTO plugin_data (plugin_id, key, value) VALUES ($1, $2, $3)"
		" ON CONFLICT (plugin_id, key) DO UPDATE SET value = EXCLUDED.value", 3, params, NULL, NULL));
}

/* The row of the destinations' table that names @name. */
static gchar *
row_of(const gchar *page, const gchar *name)
{
	g_autofree gchar *cell = g_strdup_printf(">%s</td>", name);
	const gchar *at = strstr(page, cell);
	const gchar *begin;
	const gchar *end;

	if (at == NULL)
		g_error("no row of %s in: %.3000s", name, page);
	begin = g_strrstr_len(page, at - page, "<tr");
	end = strstr(at, "</tr>");
	g_assert_nonnull(begin);
	g_assert_nonnull(end);
	return g_strndup(begin, (gsize)(end - begin));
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

/* The field "place" that a form carries, as a browser sends it: "place=" and
 * the id of the destination it was drawn for. */
static gchar *
place_in(const gchar *page)
{
	g_autofree gchar *tag = tag_with(page, "name", "place");
	const gchar *value = strstr(tag, "value=\"");

	if (value == NULL)
		return g_strdup("place=");
	value += strlen("value=\"");
	return g_strdup_printf("place=%.*s", (gint)(strchr(value, '"') - value), value);
}

/* The same, of destination @n's form as it is drawn now. */
static gchar *
place_of(Fixture *fx, guint n)
{
	g_autofree gchar *path = g_strdup_printf("/admin/notices/%u", n);
	g_autofree gchar *form = get(fx, fx->admin, path, 200);

	return place_in(form);
}

/* The text, as it reads, of the page's notice of @kind ("ok" or "error"), or
 * "" when it has none. */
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

/* The events a form offers ticked, as a form's fields. */
static gchar *
ticked(const gchar *page)
{
	g_autoptr(GString) fields = g_string_new("events%3Ashown=yes");
	const gchar *p;

	for (p = strstr(page, "<input"); p != NULL; p = strstr(p + 1, "<input")) {
		g_autofree gchar *tag = g_strndup(p, (gsize)(strchr(p, '>') - p));
		const gchar *name = strstr(tag, "name=\"events:");

		if (name != NULL && strstr(tag, "checked") != NULL && strstr(tag, "events:shown") == NULL) {
			g_autofree gchar *event = g_strndup(name + 13, (gsize)(strchr(name + 13, '"') - (name + 13)));

			g_string_append_printf(fields, "&events%%3A%s=yes", event);
		}
	}
	return g_string_free(g_steal_pointer(&fields), FALSE);
}

/* No element, attribute or address of the page is one of stored data: every
 * "<" and every quotation mark of it is text. */
static void
assert_unmarked(const gchar *body)
{
	gchar quote = '\0';
	gboolean tag = FALSE;
	const gchar *p;

	for (p = body; *p != '\0'; p++) {
		if (!tag && *p == '<') {
			if (g_str_has_prefix(p, "<script>alert") || g_str_has_prefix(p, "<img") || g_str_has_prefix(p, "<b>"))
				g_error("an element of stored data: %.200s", p);
			tag = g_ascii_isalpha(p[1]) || p[1] == '/';
		} else if (tag && quote != '\0') {
			if (*p == quote)
				quote = '\0';
		} else if (tag && (*p == '"' || *p == '\'')) {
			quote = *p;
		} else if (tag && *p == '>') {
			tag = FALSE;
		} else if (tag && (g_str_has_prefix(p, " onerror") || g_str_has_prefix(p, " onclick"))) {
			g_error("an attribute of stored data: %.200s", p);
		}
	}
	g_assert_true(g_utf8_validate(body, -1, NULL));
}

/* ── Who may use it ─────────────────────────────────────────────── */

static const struct
{
	const gchar *method;
	const gchar *path;
	const gchar *form;
} routes[] = {
	{ "GET", "/admin/notices", NULL },
	{ "GET", "/admin/notices/new", NULL },
	{ "GET", "/admin/notices/1", NULL },
	{ "GET", "/admin/notices/1/remove", NULL },
	{ "POST", "/admin/notices/new", "name=Phone&kind=ntfy&url=https%3A%2F%2Fntfy.example.com%2Faxis&events%3Ashown=yes" },
	{ "POST", "/admin/notices/1", "name=Phone&url=https%3A%2F%2Fntfy.example.com%2Fother" },
	{ "POST", "/admin/notices/1/remove", "confirm=yes" },
	{ "POST", "/admin/notices/1/test", "" },
	{ "POST", "/admin/notices/1/off", "" },
	{ "POST", "/admin/notices/1/on", "" },
	{ "POST", "/admin/notices/settings", "axis_address=https%3A%2F%2Faxis.example.com&timeout=9" }
};

/* Spec: Not an administrator. */
static void
test_not_admin(Fixture *fx, gconstpointer data)
{
	Server *s = server_new();
	g_autofree gchar *url = url_of(s);
	g_autofree gchar *token = token_of(fx, fx->user);
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	guint i;

	webhook_on(fx);
	destination(fx, 1, "Desk", url, "download.failed");
	before = stored(fx);
	{
		g_autofree gchar *home = get(fx, fx->user, "/", 200);

		/* Nothing on the way leads there. */
		assert_lacks(home, "/admin/notices");
	}
	for (i = 0; i < G_N_ELEMENTS(routes); i++) {
		gboolean reads = strcmp(routes[i].method, "GET") == 0;
		AxisTestReply reply;

		if (reads)
			g_free(get(fx, fx->user, routes[i].path, 403));
		else
			g_assert_cmpuint(post_with(fx, fx->user, routes[i].path, routes[i].form, token, NULL, NULL), ==, 403);
		/* One who may only ask for titles. */
		reply = axis_test_web_request(fx->session, fx->port, routes[i].method, routes[i].path, fx->requester, NULL,
			routes[i].form);
		g_assert_cmpuint(reply.status, >=, 300);
		g_assert_cmpuint(reply.status, <, 500);
		assert_lacks(reply.body, "Desk");
		axis_test_reply_clear(&reply);
		/* Nobody. */
		reply = axis_test_web_request(fx->session, fx->port, routes[i].method, routes[i].path, NULL, NULL,
			routes[i].form);
		g_assert_cmpuint(reply.status, >=, 300);
		g_assert_cmpuint(reply.status, <, 500);
		if (reads)
			assert_has(axis_test_reply_header(&reply, "Location"), "/login");
		axis_test_reply_clear(&reply);
	}
	after = stored(fx);
	g_assert_cmpstr(after, ==, before);
	g_assert_cmpuint(requests_of(s), ==, 0);
	server_free(s);
}

/* Spec: A forged form.  Without the session's token, or with another, every
 * post is refused and nothing changes. */
static void
test_forged_form(Fixture *fx, gconstpointer data)
{
	Server *s = server_new();
	g_autofree gchar *url = url_of(s);
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *answer = NULL;
	guint i;

	webhook_on(fx);
	destination(fx, 1, "Desk", url, "download.failed");
	put_answer(fx, 1, "{\"time\": 1964995200, \"event\": \"download.failed\", \"test\": false, \"text\": \"The server "
		"answered 204.\"}");
	before = stored(fx);
	for (i = 0; i < G_N_ELEMENTS(routes); i++) {
		if (strcmp(routes[i].method, "POST") != 0)
			continue;
		g_assert_cmpuint(post_with(fx, fx->admin, routes[i].path, routes[i].form, NULL, NULL, NULL), ==, 403);
		g_assert_cmpuint(post_with(fx, fx->admin, routes[i].path, routes[i].form,
			"bm90LXRoZS1zZXNzaW9ucy10b2tlbi1hdC1hbGwtMTIzNDU2Nzg5MA", NULL, NULL), ==, 403);
	}
	after = stored(fx);
	g_assert_cmpstr(after, ==, before);
	answer = answer_of(fx, 1);
	assert_has(answer, "1964995200");
	g_assert_cmpuint(requests_of(s), ==, 0);
	g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_ACTIVE);
	server_free(s);
}

/* An address that names no destination. */
static void
test_not_there(Fixture *fx, gconstpointer data)
{
	static const gchar *const numbers[] = { "0", "6", "12", "x", "-1", "%31", "1%00" };
	guint i;

	webhook_on(fx);
	for (i = 0; i < G_N_ELEMENTS(numbers); i++) {
		g_autofree gchar *form = g_strdup_printf("/admin/notices/%s", numbers[i]);
		g_autofree gchar *ask = g_strdup_printf("/admin/notices/%s/remove", numbers[i]);
		AxisTestReply reply = axis_test_web_request(fx->session, fx->port, "GET", form, fx->admin, NULL, NULL);

		g_assert_cmpuint(reply.status, >=, 400);
		g_assert_cmpuint(reply.status, <, 500);
		axis_test_reply_clear(&reply);
		reply = axis_test_web_request(fx->session, fx->port, "GET", ask, fx->admin, NULL, NULL);
		g_assert_cmpuint(reply.status, >=, 400);
		g_assert_cmpuint(reply.status, <, 500);
		axis_test_reply_clear(&reply);
	}
	/* One that is not in use has no form of its own, and nothing to remove. */
	g_free(get(fx, fx->admin, "/admin/notices/2", 404));
	g_free(get(fx, fx->admin, "/admin/notices/2/remove", 404));
	g_assert_cmpuint(post(fx, "/admin/notices/2/test", "", NULL), ==, 404);
}

/* ── What the page says ─────────────────────────────────────────── */

/* Spec: Plugins off. */
static void
test_plugins_off(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = get(fx, fx->admin, "/admin/notices", 200);

	assert_has(page, "Plugins are off in this Axis");
	assert_has(page, "AXIS_PLUGINS_ENABLED=true");
	assert_has(page, "start Axis again");
	assert_lacks(page, "<table");
	assert_lacks(page, "action=\"/admin/notices");
	assert_lacks(page, "Add a destination");
	assert_lacks(page, "Webhook notifier is");
	g_free(get(fx, fx->admin, "/admin/notices/new", 404));
	g_free(get(fx, fx->admin, "/admin/notices/1", 404));
	g_assert_cmpuint(post(fx, "/admin/notices/new", routes[4].form, NULL), ==, 404);
	g_assert_cmpuint(post(fx, "/admin/notices/settings", routes[8].form, NULL), ==, 404);
	/* Every address but the page's own: a removal not confirmed too. */
	g_assert_cmpuint(post(fx, "/admin/notices/1/remove", "", NULL), ==, 404);
	g_assert_cmpuint(post(fx, "/admin/notices/1/remove", "confirm=yes", NULL), ==, 404);
	g_assert_cmpuint(post(fx, "/admin/notices/1/test", "", NULL), ==, 404);
}

/* What the page says in each state of the Webhook notifier, and that the
 * destinations are listed in each but the first three. */
static void
test_not_switched_on(Fixture *fx, gconstpointer data)
{
	Server *s = server_new();
	g_autofree gchar *url = url_of(s);
	g_autofree gchar *never = get(fx, fx->admin, "/admin/notices", 200);
	g_autofree gchar *page = NULL;
	g_autofree gchar *location = NULL;
	g_autofree gchar *added = NULL;

	/* Never switched on: Axis does not know its settings yet. */
	assert_has(never, "Webhook notifier is off. Nothing is sent until you switch it on.");
	assert_has(never, "href=\"/admin/plugins/webhook\"");
	assert_has(never, "Switch it on once");
	assert_lacks(never, "<table");
	g_free(get(fx, fx->admin, "/admin/notices/new", 409));
	/* Spec: Not switched on. */
	webhook_on(fx);
	destination(fx, 1, "Desk", url, "download.failed");
	webhook_off(fx);
	page = get(fx, fx->admin, "/admin/notices", 200);
	assert_has(page, "Webhook notifier is off. Nothing is sent until you switch it on.");
	assert_has(page, ">Open Webhook notifier</a>");
	assert_has(page, "href=\"/admin/plugins/webhook\"");
	assert_has(page, ">Desk</td>");
	axis_test_web_assert_tables(page);
	/* Nothing can be sent while it is off. */
	assert_lacks(page, "/admin/notices/1/test");
	assert_has(page, "You can send a test while Webhook notifier is on.");
	assert_has(page, "href=\"/admin/notices/new\"");
	/* It keeps its settings while it is off, and the page changes them. */
	g_assert_cmpuint(post_to(fx, "/admin/notices/new", routes[4].form, &location), ==, 303);
	assert_has(location, "/admin/notices?done=added");
	added = value_of(fx, 2, "name", NULL);
	g_assert_cmpstr(added, ==, "Phone");
	g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_OFF);
	g_assert_cmpuint(requests_of(s), ==, 0);
	server_free(s);
}

/* Its file changed, it did not start, and it is out of service: what the
 * page says, with the destinations listed in each. */
static void
test_states(Fixture *fx, gconstpointer data)
{
	Server *s = server_new();
	g_autofree gchar *url = url_of(s);
	g_autofree gchar *path = g_build_filename(fx->p.dir, ID ".so", NULL);
	g_autofree gchar *page = NULL;

	g_assert_cmpint(axis_test_plugins_enable(&fx->p, ID), ==, AXIS_PLUGIN_ACTIVE);
	destination(fx, 1, "Desk", url, "download.failed");
	page = get(fx, fx->admin, "/admin/notices", 200);
	assert_lacks(page, "Webhook notifier is");
	assert_lacks(page, "Webhook notifier did not start");
	assert_has(page, "/admin/notices/1/test");
	/* It did not start: the reason names the destination. */
	set_of(fx, 3, "url", "ntfy.example.com/axis");
	g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_NOT_STARTED);
	g_free(page);
	page = get(fx, fx->admin, "/admin/notices", 200);
	assert_has(page, "Webhook notifier did not start: Destination 3: The address must begin with https:// or http://.");
	assert_has(page, ">Desk</td>");
	assert_has(page, ">Destination 3</td>");
	assert_lacks(page, "/admin/notices/1/test");
	/* And the page mends it. */
	g_assert_cmpuint(post(fx, "/admin/notices/3", "url=https%3A%2F%2Fntfy.example.com%2Faxis", NULL), ==, 303);
	g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_ACTIVE);
	/* Its file is gone: out of service, in the Plugins page's words. */
	g_assert_cmpint(g_unlink(path), ==, 0);
	axis_plugin_manager_rescan(fx->p.manager);
	g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_MISSING);
	g_free(page);
	page = get(fx, fx->admin, "/admin/notices", 200);
	assert_has(page, "Webhook notifier is out of service: File gone.");
	assert_has(page, "href=\"/admin/plugins/webhook\"");
	assert_has(page, ">Desk</td>");
	assert_lacks(page, "/admin/notices/1/test");
	axis_test_web_assert_tables(page);
	/* Back, and on again. */
	copy_webhook(fx);
	axis_plugin_manager_rescan(fx->p.manager);
	g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_ACTIVE);
	/* Its file changed. */
	axis_test_plugins_write(&fx->p, ID ".so", "not a plugin any more", 0644);
	axis_plugin_manager_rescan(fx->p.manager);
	g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_CHANGED);
	g_free(page);
	page = get(fx, fx->admin, "/admin/notices", 200);
	assert_has(page, "Webhook notifier&#39;s file is not the one that was approved. Approve it again on its page.");
	assert_has(page, "href=\"/admin/plugins/webhook\"");
	assert_has(page, ">Desk</td>");
	assert_lacks(page, "/admin/notices/1/test");
	server_free(s);
}

/* Axis did not load plugins when it started: the manager's reason, and
 * nothing else. */
static void
test_not_loaded(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = get(fx, fx->admin, "/admin/notices", 200);

	assert_has(page, "Axis did not load plugins when it started: Axis was started with --no-plugins.");
	assert_lacks(page, "<table");
	assert_lacks(page, "action=\"/admin/notices");
	g_free(get(fx, fx->admin, "/admin/notices/new", 409));
	g_assert_cmpuint(post(fx, "/admin/notices/settings", routes[8].form, NULL), ==, 409);
	g_assert_cmpuint(post(fx, "/admin/notices/new", routes[4].form, NULL), ==, 409);
	{
		g_autofree gchar *kept = stored(fx);

		assert_lacks(kept, "ntfy.example.com");
	}
}

/* Plugins off where Axis runs, with a manager that only holds what a plugin
 * guards: the page says that plugins are off. */
static void
test_plugins_off_held(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = get(fx, fx->admin, "/admin/notices", 200);

	assert_has(page, "Plugins are off in this Axis");
	assert_lacks(page, "did not load plugins");
	g_free(get(fx, fx->admin, "/admin/notices/new", 404));
}

static void
test_no_notifier(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = get(fx, fx->admin, "/admin/notices", 200);

	assert_has(page, "This Axis has no Webhook notifier. It comes with Axis&#39;s image.");
	assert_lacks(page, "<table");
	assert_lacks(page, "action=\"/admin/notices");
	g_free(get(fx, fx->admin, "/admin/notices/new", 409));
}

/* ── Destinations ───────────────────────────────────────────────── */

/* Spec: Add a destination. */
static void
test_add(Fixture *fx, gconstpointer data)
{
	static const gchar *const five[] = {
		"attention.raised", "attention.ended", "download.failed", "import.needs-review", "import.finished", NULL
	};
	Server *s = server_new();
	g_autofree gchar *url = url_of(s);
	g_autofree gchar *form = NULL;
	g_autofree gchar *boxes = NULL;
	g_autofree gchar *fields = NULL;
	g_autofree gchar *location = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *row = NULL;
	g_autofree gchar *own = NULL;
	g_autofree gchar *tag = NULL;
	g_autofree gchar *events = NULL;
	g_auto(GStrv) lines = NULL;
	guint i;

	webhook_on(fx);
	destination(fx, 1, "Desk", url, "download.failed");
	form = get(fx, fx->admin, "/admin/notices/new", 200);
	axis_test_web_assert_tables(form);
	/* The two of Needs attention first, and five chosen. */
	g_assert_true(strstr(form, "name=\"events:attention.raised\"") < strstr(form, "name=\"events:attention.ended\""));
	g_assert_true(strstr(form, "name=\"events:attention.ended\"") < strstr(form, "name=\"events:client.failing\""));
	boxes = ticked(form);
	for (i = 0; five[i] != NULL; i++) {
		g_autofree gchar *field = g_strdup_printf("events%%3A%s=yes", five[i]);

		assert_has(boxes, field);
	}
	g_assert_cmpuint(count_of(boxes, "=yes"), ==, 6);
	/* No script: every field is there, each with what it is for. */
	assert_has(form, "name=\"name\"");
	assert_has(form, "name=\"kind\"");
	assert_has(form, "name=\"url\"");
	assert_has(form, "name=\"token\"");
	assert_has(form, "name=\"header\"");
	assert_has(form, ">ntfy</option>");
	assert_lacks(form, "Remove the token");
	fields = g_strdup_printf("name=Phone&kind=ntfy&url=https%%3A%%2F%%2Fntfy.example.com%%2Faxis&token=&header=&%s", boxes);
	g_assert_cmpuint(post_to(fx, "/admin/notices/new", fields, &location), ==, 303);
	assert_has(location, "/admin/notices?done=added");
	page = get(fx, fx->admin, location, 200);
	axis_test_web_assert_tables(page);
	assert_has(page, "The destination was added.");
	row = row_of(page, "Phone");
	assert_has(row, ">ntfy</td>");
	assert_has(row, "5 events");
	assert_has(row, "Something needs your attention, Something no longer needs your attention, A download failed");
	assert_has(row, "Nothing sent yet");
	/* The plugin's page shows it as destination 2. */
	own = get(fx, fx->admin, "/admin/plugins/" ID, 200);
	tag = tag_with(own, "name", "name_2");
	assert_has(tag, "value=\"Phone\"");
	g_free(tag);
	tag = tag_with(own, "id", "plugin-name");
	assert_has(tag, "value=\"Desk\"");
	g_assert_true(secret_set(fx, 2, "url"));
	events = value_of(fx, 2, "events", NULL);
	lines = g_strsplit(g_strstrip(events), "\n", -1);
	g_assert_cmpuint(g_strv_length(lines), ==, 5);
	for (i = 0; five[i] != NULL; i++)
		g_assert_true(g_strv_contains((const gchar *const *)lines, five[i]));
	g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_ACTIVE);
	/* A line in the log. */
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices added: destination=2 by=root *"), ==, 1);
	/* System, General: Notices is the page. */
	g_free(tag);
	tag = tag_with(page, "href", "/admin/notices");
	assert_has(tag, "aria-current=\"page\"");
	g_assert_cmpuint(requests_of(s), ==, 0);
	server_free(s);
}

/* Whether the option @label of @page is the one selected. */
static gboolean
option_selected(const gchar *page, const gchar *label)
{
	g_autofree gchar *close = g_strdup_printf(">%s</option>", label);
	const gchar *end = strstr(page, close);
	const gchar *begin;
	g_autofree gchar *option = NULL;

	if (end == NULL)
		g_error("no option %s in: %.3000s", label, page);
	begin = g_strrstr_len(page, end - page, "<option");
	g_assert_nonnull(begin);
	option = g_strndup(begin, (gsize)(end - begin));
	return strstr(option, "selected") != NULL;
}

/* Spec (plugins): Group repeated events, on the page: a new destination's
 * form offers By title with a quiet time of 5 minutes and a longest wait of
 * 30; what is chosen is saved, and shown in the destination's row; a value
 * out of bounds is refused in plain words, and nothing is saved. */
static void
test_grouping(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *fields;
		const gchar *said;
	} bad[] = {
		{ "group=Sometimes", "Group repeated events must be Off or By title." },
		{ "group_quiet=0", "The quiet time must be a whole number of minutes from 1 to 120." },
		{ "group_quiet=121", "The quiet time must be a whole number of minutes from 1 to 120." },
		{ "group_quiet=five", "The quiet time must be a whole number of minutes from 1 to 120." },
		{ "group_wait=0", "The longest wait must be a whole number of minutes from 1 to 1440." },
		{ "group_wait=1441", "The longest wait must be a whole number of minutes from 1 to 1440." },
		{ "group_wait=-3", "The longest wait must be a whole number of minutes from 1 to 1440." }
	};
	g_autofree gchar *form = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *desk = NULL;
	g_autofree gchar *phone = NULL;
	g_autofree gchar *before = NULL;
	guint i;

	webhook_on(fx);
	destination(fx, 1, "Desk", "https://ntfy.example.com/desk", "download.failed");
	form = get(fx, fx->admin, "/admin/notices/new", 200);
	assert_has(form, "Group repeated events");
	{
		g_autofree gchar *select = tag_with(form, "name", "group");

		g_assert_true(g_str_has_prefix(select, "<select"));
	}
	g_assert_true(option_selected(form, "By title"));
	g_assert_false(option_selected(form, "Off"));
	{
		g_autofree gchar *quiet = tag_with(form, "name", "group_quiet");
		g_autofree gchar *longest = tag_with(form, "name", "group_wait");

		assert_has(quiet, "value=\"5\"");
		assert_has(longest, "value=\"30\"");
	}
	g_assert_cmpuint(post(fx, "/admin/notices/new", "name=Phone&kind=ntfy&url=https%3A%2F%2Fntfy.example.com%2Fphone&"
		"group=Off&group_quiet=+10+&group_wait=60&events%3Ashown=yes&events%3Adownload.failed=yes", NULL), ==, 303);
	{
		g_autofree gchar *group = value_of(fx, 2, "group", NULL);
		g_autofree gchar *quiet = value_of(fx, 2, "group_quiet", NULL);
		g_autofree gchar *longest = value_of(fx, 2, "group_wait", NULL);

		g_assert_cmpstr(group, ==, "Off");
		g_assert_cmpstr(quiet, ==, "10");
		g_assert_cmpstr(longest, ==, "60");
	}
	page = get(fx, fx->admin, "/admin/notices", 200);
	desk = row_of(page, "Desk");
	assert_has(desk, "Repeated events are grouped by title: quiet time 5 minutes, longest wait 30 minutes.");
	phone = row_of(page, "Phone");
	assert_has(phone, "Each event is sent at once.");
	/* The change form shows what is saved. */
	g_free(form);
	form = get(fx, fx->admin, "/admin/notices/2", 200);
	g_assert_true(option_selected(form, "Off"));
	/* Mistakes: nothing saved. */
	before = stored(fx);
	for (i = 0; i < G_N_ELEMENTS(bad); i++) {
		g_autofree gchar *fields = g_strdup_printf("place=&%s", bad[i].fields);
		g_autofree gchar *body = NULL;
		g_autofree gchar *after = NULL;

		if (post(fx, "/admin/notices/1", fields, &body) != 409)
			g_error("the page took %s", bad[i].fields);
		assert_has(body, bad[i].said);
		after = stored(fx);
		g_assert_cmpstr(after, ==, before);
	}
	/* A change of one field leaves the others. */
	g_assert_cmpuint(post(fx, "/admin/notices/1", "place=&group=Off", NULL), ==, 303);
	{
		g_autofree gchar *group = value_of(fx, 1, "group", NULL);
		g_autofree gchar *quiet = value_of(fx, 1, "group_quiet", NULL);

		g_assert_cmpstr(group, ==, "Off");
		g_assert_cmpstr(quiet, ==, "5");
	}
	g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_ACTIVE);
}

/* Spec: A mistake.  And the page holds the same addresses wrong as the
 * plugin's activate(). */
static void
test_mistake(Fixture *fx, gconstpointer data)
{
	static const gchar *const links_bad[] = {
		"https://admin:hunter7@axis.example.com", "https://admin:hunter7@axis.example.com/?a=1",
		"https://admin:hunter7@axis.example.com/a b", "https://admin:hunter7@axis.example.com#top",
		"axis.example.com", "https://axis.example.com/?a=1",
		"https://axis.example.com/#top", "https://axis.example.com/a%20b", "https://axis.example.com:0",
		"https://axis.example.com/a(b)", "ftp://axis.example.com", "https://[2001:db8::1", "https://axis_example com",
		"https://%61xis.example.com", "https://axis.example.com:99999"
	};
	static const gchar *const links_good[] = {
		"https://axis.example.com", "http://192.0.2.10:8080/axis/", "https://[2001:db8::1]:8443", "  "
	};
	static const gchar *const addresses_bad[] = { "ntfy.example.com/axis", "ftp://ntfy.example.com/axis", "HTTPS://x" };
	Server *s = server_new();
	g_autofree gchar *url = url_of(s);
	g_autofree gchar *before = NULL;
	g_autofree gchar *body = NULL;
	guint i;

	webhook_on(fx);
	destination(fx, 1, "Desk", url, "download.failed");
	before = stored(fx);
	g_assert_cmpuint(post(fx, "/admin/notices/new", "name=Phone&kind=ntfy&url=ntfy.example.com%2Fhunter8&"
		"events%3Ashown=yes&events%3Adownload.failed=yes", &body), ==, 409);
	assert_has(body, "The address must begin with https:// or http://.");
	/* What was typed stays, but for the secret. */
	assert_has(body, "value=\"Phone\"");
	assert_lacks(body, "hunter8");
	{
		g_autofree gchar *after = stored(fx);

		g_assert_cmpstr(after, ==, before);
	}
	g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_ACTIVE);
	/* A change of one in use, the same. */
	g_free(body);
	g_assert_cmpuint(post(fx, "/admin/notices/1", "name=Other&url=ntfy.example.com%2Faxis", &body), ==, 409);
	assert_has(body, "The address must begin with https:// or http://.");
	{
		g_autofree gchar *after = stored(fx);

		g_assert_cmpstr(after, ==, before);
	}
	/* A new one needs an address. */
	g_free(body);
	g_assert_cmpuint(post(fx, "/admin/notices/new", "name=Phone&kind=ntfy&url=", &body), ==, 409);
	assert_has(body, "A destination needs an address");
	/* A service it does not have: the manager's check. */
	g_free(body);
	g_assert_cmpuint(post(fx, "/admin/notices/new", "name=Phone&kind=Telegraph&url=https%3A%2F%2Fntfy.example.com%2Fa",
		&body), ==, 409);
	assert_has(body, "is not one of the choices");
	{
		g_autofree gchar *after = stored(fx);

		g_assert_cmpstr(after, ==, before);
	}
	/* The page and the plugin agree on a destination's address. */
	for (i = 0; i < G_N_ELEMENTS(addresses_bad); i++) {
		g_autofree gchar *form = g_uri_escape_string(addresses_bad[i], NULL, TRUE);
		g_autofree gchar *fields = g_strdup_printf("url=%s", form);
		g_autofree gchar *text = NULL;

		g_free(body);
		g_assert_cmpuint(post(fx, "/admin/notices/1", fields, &body), ==, 409);
		assert_has(body, "The address must begin with https:// or http://.");
		set_of(fx, 1, "url", addresses_bad[i]);
		g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_NOT_STARTED);
		text = axis_test_plugins_text(&fx->p, ID);
		g_assert_cmpstr(text, ==, "Desk: The address must begin with https:// or http://.");
		set_of(fx, 1, "url", url);
		g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_ACTIVE);
	}
	/* And on the address of this Axis, for links: the same words. */
	for (i = 0; i < G_N_ELEMENTS(links_bad); i++) {
		g_autofree gchar *form = g_uri_escape_string(links_bad[i], NULL, TRUE);
		g_autofree gchar *fields = g_strdup_printf("axis_address=%s&timeout=2", form);
		g_autofree gchar *kept = NULL;
		g_autofree gchar *text = NULL;
		g_autofree gchar *said = NULL;
		const gchar *begin;
		const gchar *end;

		g_free(body);
		if (post(fx, "/admin/notices/settings", fields, &body) != 409)
			g_error("the page took %s", links_bad[i]);
		kept = stored_value(fx, "axis_address");
		g_assert_cmpstr(kept, ==, "");
		axis_test_plugins_set(&fx->p, ID, "axis_address", links_bad[i]);
		if (webhook_state(fx) != AXIS_PLUGIN_NOT_STARTED)
			g_error("the plugin took %s", links_bad[i]);
		text = axis_test_plugins_text(&fx->p, ID);
		begin = strstr(body, "The address of this Axis, for links, ");
		g_assert_nonnull(begin);
		end = strstr(begin, "</");
		{
			g_autofree gchar *html = g_strndup(begin, (gsize)(end - begin));

			said = unescaped(html);
		}
		g_assert_cmpstr(said, ==, text);
		axis_test_plugins_set(&fx->p, ID, "axis_address", "");
		g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_ACTIVE);
		assert_lacks(body, "hunter7");
		/* A refused address is not shown again, whatever refused it: the
		 * field shows what is saved. */
		{
			g_autofree gchar *field = tag_with(body, "name", "axis_address");

			assert_has(field, "value=\"\"");
		}
	}
	for (i = 0; i < G_N_ELEMENTS(links_good); i++) {
		g_autofree gchar *form = g_uri_escape_string(links_good[i], NULL, TRUE);
		g_autofree gchar *fields = g_strdup_printf("axis_address=%s&timeout=3", form);

		if (post(fx, "/admin/notices/settings", fields, NULL) != 303)
			g_error("the page refused %s", links_good[i]);
		g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_ACTIVE);
	}
	{
		g_autofree gchar *timeout = stored_value(fx, "timeout");

		g_assert_cmpstr(timeout, ==, "3");
	}
	/* A number of seconds out of bounds: the manager's check, nothing saved. */
	g_free(body);
	g_assert_cmpuint(post(fx, "/admin/notices/settings", "axis_address=https%3A%2F%2Faxis.example.com&timeout=99",
		&body), ==, 409);
	assert_has(body, "must be a number from 1 to 25");
	{
		g_autofree gchar *timeout = stored_value(fx, "timeout");

		g_assert_cmpstr(timeout, ==, "3");
	}
	g_assert_cmpuint(requests_of(s), ==, 0);
	server_free(s);
}

/* What the page checks of a Matrix destination is what the plugin's
 * matrix_problem() checks, in the same words, and nothing is saved. */
static void
test_matrix_mistake(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *room;
		const gchar *token;
	} bad[] = {
		{ "#lantern:example.com", "tk" }, { "lantern:example.com", "tk" }, { "!lan tern:example.com", "tk" },
		{ "!lantern/example.com", "tk" }, { "!", "tk" }, { "", "tk" }, { "!lantern:example.com", "" }, { NULL, "tk" }
	};
	g_autofree gchar *long_room = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *body = NULL;
	guint i;

	webhook_on(fx);
	/* 256 bytes: one more than a room id may have. */
	long_room = g_strnfill(256, 'a');
	long_room[0] = '!';
	for (i = 0; i < G_N_ELEMENTS(bad); i++) {
		const gchar *room_id = bad[i].room != NULL ? bad[i].room : long_room;
		g_autofree gchar *room = g_uri_escape_string(room_id, NULL, TRUE);
		g_autofree gchar *fields = g_strdup_printf("name=Room&kind=Matrix&url=https%%3A%%2F%%2Fmatrix.example.com&"
			"room=%s&token=%s&events%%3Ashown=yes&events%%3Aattention.raised=yes", room, bad[i].token);
		g_autofree gchar *text = NULL;
		g_autofree gchar *read = NULL;

		before = stored(fx);
		g_clear_pointer(&body, g_free);
		g_assert_cmpuint(post(fx, "/admin/notices/new", fields, &body), ==, 409);
		{
			g_autofree gchar *after = stored(fx);

			g_assert_cmpstr(after, ==, before);
		}
		g_clear_pointer(&before, g_free);
		g_assert_false(secret_set(fx, 1, "url"));
		/* What the plugin says of the same destination. */
		set_of(fx, 1, "kind", "Matrix");
		set_of(fx, 1, "room", room_id);
		set_of(fx, 1, "token", *bad[i].token != '\0' ? bad[i].token : "x");
		if (*bad[i].token == '\0')
			g_assert_true(axis_plugin_manager_clear_secret(fx->p.manager, ID, "token", NULL));
		set_of(fx, 1, "url", "https://matrix.example.com");
		g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_NOT_STARTED);
		text = axis_test_plugins_text(&fx->p, ID);
		g_assert_true(g_str_has_prefix(text, "Destination 1: "));
		read = unescaped(body);
		assert_has(read, text + strlen("Destination 1: "));
		/* What was typed of the room stays; the room is no secret. */
		if (bad[i].room != NULL && *bad[i].room != '\0' && strchr(bad[i].room, ' ') == NULL) {
			g_autofree gchar *value = g_strdup_printf("value=\"%s\"", bad[i].room);

			assert_has(body, value);
		}
		g_assert_true(axis_plugin_manager_clear_secret(fx->p.manager, ID, "url", NULL));
		set_of(fx, 1, "kind", "JSON");
		set_of(fx, 1, "room", "");
		g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_ACTIVE);
	}
	/* A destination in use that becomes Matrix needs a room, and a token. */
	destination(fx, 2, "Desk", "https://ntfy.example.com/desk", "download.failed");
	before = stored(fx);
	g_clear_pointer(&body, g_free);
	g_assert_cmpuint(post(fx, "/admin/notices/2", "kind=Matrix", &body), ==, 409);
	assert_has(body, "The room must be a room id, which begins with !, such as !abc123:example.com.");
	g_clear_pointer(&body, g_free);
	g_assert_cmpuint(post(fx, "/admin/notices/2", "kind=Matrix&room=%21lantern%3Aexample.com", &body), ==, 409);
	assert_has(body, "A Matrix destination needs an access token.");
	{
		g_autofree gchar *after = stored(fx);

		g_assert_cmpstr(after, ==, before);
	}
	g_clear_pointer(&before, g_free);
	g_assert_cmpuint(post(fx, "/admin/notices/2", "kind=Matrix&room=%21lantern%3Aexample.com&token=tk-lantern", NULL),
		==, 303);
	g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_ACTIVE);
	/* Its token is all it has: removing it is a mistake, and keeps it. */
	before = stored(fx);
	g_clear_pointer(&body, g_free);
	g_assert_cmpuint(post(fx, "/admin/notices/2", "remove_token=yes", &body), ==, 409);
	assert_has(body, "A Matrix destination needs an access token.");
	assert_lacks(body, "tk-lantern");
	g_assert_true(secret_set(fx, 2, "token"));
	{
		g_autofree gchar *after = stored(fx);

		g_assert_cmpstr(after, ==, before);
	}
	g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_ACTIVE);
}

/* A Matrix destination, from the form to a test: its room shown and kept,
 * the header not used, its token kept when the field is left empty, and the
 * token sent after "Bearer ". */
static void
test_matrix(Fixture *fx, gconstpointer data)
{
	Server *s = server_new();
	g_autofree gchar *home = g_strdup_printf("http://127.0.0.1:%u/", s->port);
	g_autofree gchar *address = g_uri_escape_string(home, NULL, TRUE);
	g_autofree gchar *fields = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *field = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *row = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *tested = NULL;
	g_autofree gchar *last = NULL;
	g_autofree gchar *answer = NULL;

	webhook_on(fx);
	form = get(fx, fx->admin, "/admin/notices/new", 200);
	/* Every field, with what it is for: the room is for Matrix only, and the
	 * header is not used for it. */
	assert_has(form, ">Matrix</option>");
	field = tag_with(form, "name", "room");
	assert_has(field, "type=\"text\"");
	assert_has(form, "Matrix only: the room id, which begins with !");
	assert_has(form, "Not used for Matrix.");
	assert_has(form, "for Matrix, the account&#39;s access token");
	g_assert_true(strstr(form, "name=\"room\"") > strstr(form, "name=\"url\""));
	g_assert_true(strstr(form, "name=\"room\"") < strstr(form, "name=\"token\""));
	fields = g_strdup_printf("name=Lantern&kind=Matrix&url=%s&room=+%%21lantern%%3Aexample.com+&token=tk-lantern&"
		"header=X-Not-Used&events%%3Ashown=yes&events%%3Aattention.raised=yes", address);
	g_assert_cmpuint(post(fx, "/admin/notices/new", fields, NULL), ==, 303);
	g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_ACTIVE);
	{
		g_autofree gchar *kind = value_of(fx, 1, "kind", NULL);
		g_autofree gchar *room = value_of(fx, 1, "room", NULL);

		g_assert_cmpstr(kind, ==, "Matrix");
		/* Kept without the spaces, as the plugin reads it. */
		g_assert_cmpstr(room, ==, "!lantern:example.com");
	}
	/* The table: the service, and the room under it. */
	page = get(fx, fx->admin, "/admin/notices", 200);
	axis_test_web_assert_tables(page);
	row = row_of(page, "Lantern");
	assert_has(row, ">Matrix</div>");
	assert_has(row, ">!lantern:example.com</div>");
	assert_lacks(row, "tk-lantern");
	/* Its form: the room shown, the token set and not shown. */
	again = get(fx, fx->admin, "/admin/notices/1", 200);
	assert_has(again, "value=\"!lantern:example.com\"");
	{
		const gchar *end = strstr(again, ">Matrix</option>");
		g_autofree gchar *option = NULL;

		g_assert_nonnull(end);
		option = g_strndup(g_strrstr_len(again, end - again, "<option"), (gsize)(end - g_strrstr_len(again,
			end - again, "<option")));
		assert_has(option, "selected");
	}
	assert_has(again, "Set. Leave empty to keep it.");
	assert_has(again, "Remove the token");
	assert_lacks(again, "tk-lantern");
	/* Saved with the token left empty, it keeps it. */
	{
		g_autofree gchar *place = place_in(again);
		g_autofree gchar *change = g_strdup_printf("%s&name=Lantern+room&kind=Matrix&url=&room=%%21lantern%%3A"
			"example.com&token=&header=", place);

		g_assert_cmpuint(post(fx, "/admin/notices/1", change, NULL), ==, 303);
	}
	g_assert_true(secret_set(fx, 1, "token"));
	g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_ACTIVE);
	/* A test: a PUT to the room, with the token after "Bearer ". */
	g_assert_cmpuint(post(fx, "/admin/notices/1/test", "", &tested), ==, 200);
	assert_has(tested, "Lantern room: The server answered 204.");
	g_assert_cmpuint(requests_of(s), ==, 1);
	last = last_of(s);
	/* (The server reads the path decoded.) */
	if (!g_str_has_prefix(last, "PUT /_matrix/client/v3/rooms/!lantern:example.com/send/m.room.message/axis-test-"))
		g_error("not a Matrix test: %s", last);
	g_assert_true(g_str_has_suffix(last, " Bearer tk-lantern"));
	answer = answer_of(fx, 1);
	assert_has(answer, "\"test\": true");
	g_free(row);
	row = row_of(tested, "Lantern room");
	assert_has(row, "The server answered 204, ");
	assert_has(row, "ago, a test");
	server_free(s);
}

/* Spec: Secrets are not shown. */
static void
test_secrets_not_shown(Fixture *fx, gconstpointer data)
{
	static const gchar *const secrets[] = { "hunter5", "hunter6", "hunter9" };
	Server *s = server_new();
	g_autofree gchar *url = url_of(s);
	g_autofree gchar *location = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *own = NULL;
	g_autofree gchar *bad = NULL;
	g_autofree gchar *kept_url = NULL;
	g_autofree gchar *kept_token = NULL;
	g_autofree gchar *place = NULL;
	g_autofree gchar *fields = NULL;
	guint i;

	webhook_on(fx);
	destination(fx, 1, "Desk", url, "download.failed");
	g_assert_cmpuint(post_to(fx, "/admin/notices/new", "name=Phone&kind=ntfy&url=https%3A%2F%2F"
		"ntfy.example.com%2Fhunter5-topic&token=Bearer+tk-hunter6&events%3Ashown=yes&events%3Adownload.failed=yes",
		&location), ==, 303);
	assert_lacks(location, "hunter");
	g_assert_true(secret_set(fx, 2, "url"));
	g_assert_true(secret_set(fx, 2, "token"));
	page = get(fx, fx->admin, "/admin/notices", 200);
	form = get(fx, fx->admin, "/admin/notices/2", 200);
	own = get(fx, fx->admin, "/admin/plugins/" ID, 200);
	/* Each field says that it is set. */
	g_assert_cmpuint(count_of(form, "Set. Leave empty to keep it."), ==, 2);
	assert_has(form, "Remove the token");
	assert_has(form, "value=\"Phone\"");
	/* Saved again with both left empty, both stay. */
	kept_url = stored_value(fx, "url_2");
	kept_token = stored_value(fx, "token_2");
	place = place_in(form);
	g_clear_pointer(&location, g_free);
	fields = g_strdup_printf("%s&name=Phone+again&kind=ntfy&url=&token=&header=", place);
	g_assert_cmpuint(post_to(fx, "/admin/notices/2", fields, &location), ==, 303);
	{
		g_autofree gchar *now_url = stored_value(fx, "url_2");
		g_autofree gchar *now_token = stored_value(fx, "token_2");
		g_autofree gchar *name = value_of(fx, 2, "name", NULL);
		g_autofree gchar *events = value_of(fx, 2, "events", NULL);

		g_assert_cmpstr(now_url, ==, kept_url);
		g_assert_cmpstr(now_token, ==, kept_token);
		g_assert_cmpstr(name, ==, "Phone again");
		/* A form that has no events says nothing of them. */
		g_assert_cmpstr(events, ==, "download.failed\n");
	}
	/* A mistake answers without what was typed. */
	g_free(fields);
	fields = g_strdup_printf("%s&url=ntfy.example.com%%2Fhunter9&token=tk-hunter9", place);
	g_assert_cmpuint(post(fx, "/admin/notices/2", fields, &bad), ==, 409);
	assert_has(bad, "The address must begin with https:// or http://.");
	/* Both a new token and Remove the token: a mistake. */
	{
		g_autofree gchar *both = NULL;

		g_free(fields);
		fields = g_strdup_printf("%s&token=tk-hunter9&remove_token=yes", place);
		g_assert_cmpuint(post(fx, "/admin/notices/2", fields, &both), ==, 409);
		assert_has(both, "Type a new token, or tick Remove the token: not both.");
		assert_lacks(both, "hunter9");
	}
	for (i = 0; i < G_N_ELEMENTS(secrets); i++) {
		g_autofree gchar *pattern = g_strdup_printf("*%s*", secrets[i]);

		assert_lacks(page, secrets[i]);
		assert_lacks(form, secrets[i]);
		assert_lacks(own, secrets[i]);
		assert_lacks(bad, secrets[i]);
		assert_lacks(location, secrets[i]);
		g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, pattern), ==, 0);
	}
	/* Each change, and each refusal, is a line of the log. */
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices changed: destination=2 by=root *"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices changed refused: destination=2 *"), ==, 2);
	/* Remove the token: the address stays. */
	g_free(fields);
	fields = g_strdup_printf("%s&remove_token=yes", place);
	g_assert_cmpuint(post(fx, "/admin/notices/2", fields, NULL), ==, 303);
	g_assert_false(secret_set(fx, 2, "token"));
	g_assert_true(secret_set(fx, 2, "url"));
	{
		g_autofree gchar *again = get(fx, fx->admin, "/admin/notices/2", 200);

		g_assert_cmpuint(count_of(again, "Set. Leave empty to keep it."), ==, 1);
		assert_lacks(again, "Remove the token");
	}
	g_assert_cmpuint(requests_of(s), ==, 0);
	server_free(s);
}

/* Spec: Send a test. */
static void
test_test_to_one(Fixture *fx, gconstpointer data)
{
	Server *a = server_new();
	Server *b = server_new();
	g_autofree gchar *first = url_of(a);
	g_autofree gchar *second = url_of(b);
	g_autofree gchar *page = NULL;
	g_autofree gchar *row = NULL;
	g_autofree gchar *desk = NULL;
	g_autofree gchar *answer = NULL;
	g_autofree gchar *off = NULL;
	g_autofree gchar *refused = NULL;

	webhook_on(fx);
	destination(fx, 1, "Desk", first, "download.failed");
	destination(fx, 2, "Phone", second, "download.failed");
	g_assert_cmpuint(post(fx, "/admin/notices/2/test", "", &page), ==, 200);
	g_assert_cmpuint(requests_of(a), ==, 0);
	g_assert_cmpuint(requests_of(b), ==, 1);
	/* On the page, and on Phone's line, with when. */
	assert_has(page, "Phone: The server answered 204.");
	{
		g_autofree gchar *ok = notice_of(page, "ok");
		g_autofree gchar *error = notice_of(page, "error");

		g_assert_cmpstr(ok, ==, "Phone: The server answered 204.");
		g_assert_cmpstr(error, ==, "");
	}
	row = row_of(page, "Phone");
	assert_has(row, "The server answered 204, ");
	assert_has(row, "ago, a test");
	assert_has(row, "Something needs your attention");
	desk = row_of(page, "Desk");
	assert_has(desk, "Nothing sent yet");
	answer = answer_of(fx, 2);
	assert_has(answer, "\"test\": true");
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices tested: destination=2 by=root *"), ==, 1);
	/* A server that refuses it: what it answered is a problem, not a success. */
	b->status = 500;
	{
		g_autofree gchar *refusal = NULL;
		g_autofree gchar *ok = NULL;
		g_autofree gchar *error = NULL;

		g_assert_cmpuint(post(fx, "/admin/notices/2/test", "", &refusal), ==, 200);
		ok = notice_of(refusal, "ok");
		error = notice_of(refusal, "error");
		g_assert_cmpstr(error, ==, "Phone: The server answered 500.");
		g_assert_cmpstr(ok, ==, "");
	}
	g_assert_cmpuint(requests_of(b), ==, 2);
	/* Only while the plugin is on. */
	webhook_off(fx);
	off = get(fx, fx->admin, "/admin/notices", 200);
	assert_lacks(off, "/admin/notices/2/test");
	g_assert_cmpuint(post(fx, "/admin/notices/2/test", "", &refused), ==, 409);
	assert_has(refused, "Webhook notifier is not on, so nothing can be sent.");
	g_assert_cmpuint(requests_of(a) + requests_of(b), ==, 2);
	server_free(a);
	server_free(b);
}

/* Spec: Switch off.  A destination can be switched off and on again, by
 * an administrator and with the session's token, and nothing but that
 * changes. */
static void
test_switch_off(Fixture *fx, gconstpointer data)
{
	Server *a = server_new();
	Server *b = server_new();
	g_autofree gchar *first = url_of(a);
	g_autofree gchar *second = url_of(b);
	g_autofree gchar *before = NULL;
	g_autofree gchar *location = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *phone = NULL;
	g_autofree gchar *desk = NULL;
	g_autofree gchar *kept = NULL;
	g_autofree gchar *tested = NULL;
	g_autofree gchar *token = token_of(fx, fx->user);
	g_autofree gchar *on_page = NULL;
	webhook_on(fx);
	destination(fx, 1, "Desk", first, "download.failed");
	destination(fx, 2, "Phone", second, "download.failed");
	before = stored(fx);
	page = get(fx, fx->admin, "/admin/notices", 200);
	assert_has(page, "action=\"/admin/notices/2/off\"");
	assert_has(page, "Switch off");
	assert_lacks(page, "Switch on");
	assert_has(page, "it gets only what happens from then on");
	/* Not by one who is not an administrator, nor without the token. */
	g_assert_cmpuint(post_with(fx, fx->user, "/admin/notices/2/off", "", token, NULL, NULL), ==, 403);
	g_assert_cmpuint(post_with(fx, fx->admin, "/admin/notices/2/off", "", NULL, NULL, NULL), ==, 403);
	g_clear_pointer(&kept, g_free);
	kept = axis_test_plugins_data(&fx->p, ID, "off:2");
	g_assert_cmpstr(kept, ==, "");
	/* One that is not there. */
	g_assert_cmpuint(post(fx, "/admin/notices/3/off", "", NULL), ==, 404);
	g_assert_cmpuint(post_to(fx, "/admin/notices/2/off", "", &location), ==, 303);
	assert_has(location, "/admin/notices?done=off");
	g_clear_pointer(&page, g_free);
	page = get(fx, fx->admin, location, 200);
	assert_has(page, "The destination is switched off.");
	phone = row_of(page, "Phone");
	assert_has(phone, "Off since ");
	assert_has(phone, " UTC, by root");
	assert_lacks(phone, "Nothing sent yet");
	assert_has(phone, "action=\"/admin/notices/2/on\"");
	assert_has(phone, "Switch on");
	desk = row_of(page, "Desk");
	assert_has(desk, "Nothing sent yet");
	assert_has(desk, "action=\"/admin/notices/1/off\"");
	/* Its settings are as they were. */
	{
		g_autofree gchar *after = stored(fx);

		g_assert_cmpstr(after, ==, before);
	}
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices switched off: destination=2 by=root *"), ==, 1);
	/* A test still goes to it, and says that it is off. */
	g_assert_cmpuint(post(fx, "/admin/notices/2/test", "", &tested), ==, 200);
	g_assert_cmpuint(requests_of(b), ==, 1);
	assert_has(tested, "This destination is off, so only this test was sent.");
	/* Not switched on by one who may not, nor without the token. */
	g_assert_cmpuint(post_with(fx, fx->user, "/admin/notices/2/on", "", token, NULL, NULL), ==, 403);
	g_assert_cmpuint(post_with(fx, fx->admin, "/admin/notices/2/on", "", NULL, NULL, NULL), ==, 403);
	g_clear_pointer(&kept, g_free);
	kept = axis_test_plugins_data(&fx->p, ID, "off:2");
	assert_has(kept, "\"by\":\"root\"");
	/* Switched off twice keeps the first time. */
	{
		g_autofree gchar *again = NULL;
		g_autofree gchar *now = NULL;
		g_autofree gchar *row = NULL;

		put_answer(fx, 2, "{\"time\": 1964995200, \"event\": \"download.failed\", \"test\": false, \"text\": \"The server "
			"answered 204.\"}");
		g_assert_cmpuint(post(fx, "/admin/notices/2/off", "", NULL), ==, 303);
		now = axis_test_plugins_data(&fx->p, ID, "off:2");
		g_assert_cmpstr(now, ==, kept);
		again = get(fx, fx->admin, "/admin/notices", 200);
		row = row_of(again, "Phone");
		assert_lacks(row, "The server answered 204");
	}
	g_clear_pointer(&location, g_free);
	g_assert_cmpuint(post_to(fx, "/admin/notices/2/on", "", &location), ==, 303);
	assert_has(location, "/admin/notices?done=on");
	on_page = get(fx, fx->admin, location, 200);
	assert_has(on_page, "The destination is switched on.");
	g_clear_pointer(&phone, g_free);
	phone = row_of(on_page, "Phone");
	assert_lacks(phone, "Off since");
	assert_has(phone, "The server answered 204, ");
	assert_has(phone, "action=\"/admin/notices/2/off\"");
	g_clear_pointer(&kept, g_free);
	kept = axis_test_plugins_data(&fx->p, ID, "off:2");
	g_assert_cmpstr(kept, ==, "");
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices switched on: destination=2 by=root *"), ==, 1);
	/* Removed while off: the next destination in its place is on. */
	g_assert_cmpuint(post(fx, "/admin/notices/2/off", "", NULL), ==, 303);
	g_assert_cmpuint(post(fx, "/admin/notices/2/remove", "confirm=yes", NULL), ==, 303);
	g_clear_pointer(&kept, g_free);
	kept = axis_test_plugins_data(&fx->p, ID, "off:2");
	g_assert_cmpstr(kept, ==, "");
	g_assert_cmpuint(post(fx, "/admin/notices/2/off", "", NULL), ==, 404);
	/* A value left in an empty place, by the plugin's own page or a crash, is not the next one's. */
	{
		const gchar *params[3] = { ID, "off:2", "{}" };

		g_assert_true(axis_db_pool_exec(fx->p.pool, "INSERT INTO plugin_data (plugin_id, key, value) VALUES ($1, $2, $3)",
			3, params, NULL, NULL));
	}
	g_assert_cmpuint(post(fx, "/admin/notices/new", "name=Watch&kind=Gotify&url=https%3A%2F%2Fgotify.example.com%2F"
		"message&events%3Ashown=yes&events%3Aattention.raised=yes", NULL), ==, 303);
	g_clear_pointer(&kept, g_free);
	kept = axis_test_plugins_data(&fx->p, ID, "off:2");
	g_assert_cmpstr(kept, ==, "");
	g_assert_cmpuint(requests_of(a), ==, 0);
	server_free(a);
	server_free(b);
}

/* Spec: Remove.  The destination's settings are cleared in place, and no
 * other moves. */
static void
test_remove(Fixture *fx, gconstpointer data)
{
	Server *s = server_new();
	g_autofree gchar *url = url_of(s);
	g_autofree gchar *ask = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *location = NULL;
	g_autofree gchar *tablet_url = NULL;

	webhook_on(fx);
	destination(fx, 1, "Desk", url, "download.failed");
	destination(fx, 2, "Phone", "https://ntfy.example.com/phone", "attention.raised\nattention.ended");
	set_of(fx, 2, "token", "Bearer tk-phone");
	set_of(fx, 2, "header", "X-Example");
	destination(fx, 3, "Tablet", "https://ntfy.example.com/tablet", "import.finished");
	put_answer(fx, 2, "{\"time\": 1964995200, \"event\": \"attention.raised\", \"test\": false, \"text\": \"The server "
		"answered 200.\"}");
	put_answer(fx, 3, "{\"time\": 1964995200, \"event\": \"import.finished\", \"test\": false, \"text\": \"The server "
		"answered 200.\"}");
	tablet_url = stored_value(fx, "url_3");
	ask = get(fx, fx->admin, "/admin/notices/2/remove", 200);
	assert_has(ask, "Remove Phone");
	assert_has(ask, "action=\"/admin/notices/2/remove\"");
	assert_has(ask, "name=\"confirm\"");
	/* Not without the page that asks. */
	before = stored(fx);
	g_assert_cmpuint(post(fx, "/admin/notices/2/remove", "", NULL), ==, 400);
	{
		g_autofree gchar *after = stored(fx);

		g_assert_cmpstr(after, ==, before);
	}
	g_assert_cmpuint(post_to(fx, "/admin/notices/2/remove", "confirm=yes", &location), ==, 303);
	assert_has(location, "/admin/notices?done=removed");
	page = get(fx, fx->admin, location, 200);
	assert_has(page, "The destination was removed.");
	assert_lacks(page, ">Phone</td>");
	assert_has(page, ">Desk</td>");
	assert_has(page, ">Tablet</td>");
	/* Its address and token are cleared, and what it last answered is gone. */
	g_assert_false(secret_set(fx, 2, "url"));
	g_assert_false(secret_set(fx, 2, "token"));
	{
		g_autofree gchar *name = value_of(fx, 2, "name", NULL);
		g_autofree gchar *events = value_of(fx, 2, "events", NULL);
		g_autofree gchar *header = value_of(fx, 2, "header", NULL);
		g_autofree gchar *kind = value_of(fx, 2, "kind", NULL);
		g_autofree gchar *gone = answer_of(fx, 2);
		g_autofree gchar *kept = answer_of(fx, 3);
		g_autofree gchar *tablet = value_of(fx, 3, "name", NULL);
		g_autofree gchar *tablet_events = value_of(fx, 3, "events", NULL);
		g_autofree gchar *tablet_now = stored_value(fx, "url_3");
		g_autofree gchar *desk = value_of(fx, 1, "name", NULL);

		g_assert_cmpstr(name, ==, "");
		g_assert_cmpstr(events, ==, "");
		g_assert_cmpstr(header, ==, "");
		g_assert_cmpstr(kind, ==, "JSON");
		g_assert_cmpstr(gone, ==, "");
		/* Tablet is still destination 3, with all it had. */
		assert_has(kept, "import.finished");
		g_assert_cmpstr(tablet, ==, "Tablet");
		g_assert_cmpstr(tablet_events, ==, "import.finished");
		g_assert_cmpstr(tablet_now, ==, tablet_url);
		g_assert_cmpstr(desk, ==, "Desk");
	}
	g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_ACTIVE);
	g_free(get(fx, fx->admin, "/admin/notices/2", 404));
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices removed: destination=2 by=root *"), ==, 1);
	/* A new one takes the first place that is free, and nothing of Phone. */
	g_assert_cmpuint(post(fx, "/admin/notices/new", "name=Watch&kind=Gotify&url=https%3A%2F%2Fgotify.example.com%2F"
		"message&events%3Ashown=yes&events%3Aattention.raised=yes", NULL), ==, 303);
	{
		g_autofree gchar *name = value_of(fx, 2, "name", NULL);

		g_assert_cmpstr(name, ==, "Watch");
		g_assert_false(secret_set(fx, 2, "token"));
	}
	g_assert_cmpuint(requests_of(s), ==, 0);
	server_free(s);
}

/* A place that was used before: a new destination there has nothing of the
 * one before, its token and what it last answered included. */
static void
test_add_takes_nothing(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = NULL;
	g_autofree gchar *row = NULL;

	webhook_on(fx);
	/* As the plugin's own page leaves a destination whose address was
	 * removed there. */
	set_of(fx, 1, "name", "Old");
	set_of(fx, 1, "token", "Bearer tk-old");
	set_of(fx, 1, "header", "X-Old");
	set_of(fx, 1, "events", "download.finished");
	put_answer(fx, 1, "{\"time\": 1964995200, \"event\": \"download.finished\", \"test\": false, \"text\": \"The "
		"server answered 200.\"}");
	g_assert_cmpuint(post(fx, "/admin/notices/new", "name=New&kind=ntfy&url=https%3A%2F%2Fntfy.example.com%2Fnew&"
		"events%3Ashown=yes&events%3Aattention.raised=yes", NULL), ==, 303);
	g_assert_false(secret_set(fx, 1, "token"));
	{
		g_autofree gchar *header = value_of(fx, 1, "header", NULL);
		g_autofree gchar *events = value_of(fx, 1, "events", NULL);
		g_autofree gchar *answer = answer_of(fx, 1);

		g_assert_cmpstr(header, ==, "");
		g_assert_cmpstr(events, ==, "attention.raised\n");
		g_assert_cmpstr(answer, ==, "");
	}
	page = get(fx, fx->admin, "/admin/notices", 200);
	row = row_of(page, "New");
	assert_has(row, "Nothing sent yet");
}

/* The id of a new destination is kept by the rules of the plugin's store: a
 * new key is not kept while the plugin keeps 10,000 values, and then the
 * destination is not added. */
static void
test_add_store_full(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *body = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *count = NULL;

	webhook_on(fx);
	g_assert_true(axis_db_pool_exec(fx->p.pool, "INSERT INTO plugin_data (plugin_id, key, value) SELECT '" ID "',"
		" 'tmp:filler:' || n, 'x' FROM generate_series(1, 10000) AS n", 0, NULL, NULL, NULL));
	before = stored(fx);
	g_assert_cmpuint(post(fx, "/admin/notices/new", routes[4].form, &body), ==, 409);
	said = notice_of(body, "error");
	g_assert_cmpstr(said, ==, "Webhook notifier already keeps as many values as a plugin may (10,000), so Axis did "
		"not add the destination.");
	{
		g_autofree gchar *after = stored(fx);

		g_assert_cmpstr(after, ==, before);
	}
	g_assert_false(secret_set(fx, 1, "url"));
	count = axis_test_db_query(fx->p.db, "SELECT count(*) FROM plugin_data WHERE plugin_id = '" ID "'");
	g_assert_cmpstr(count, ==, "10000");
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices added refused: destination=1 *"), ==, 1);
}

/* Spec: Five at most. */
static void
test_five_at_most(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *refused = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *again = NULL;
	guint n;

	webhook_on(fx);
	for (n = 1; n <= AXIS_WEB_NOTIFY_MOST; n++) {
		g_autofree gchar *name = g_strdup_printf("Place %u", n);
		g_autofree gchar *url = g_strdup_printf("https://ntfy.example.com/place-%u", n);

		destination(fx, n, name, url, "download.failed");
	}
	page = get(fx, fx->admin, "/admin/notices", 200);
	assert_has(page, "Five destinations is the most.");
	assert_lacks(page, "href=\"/admin/notices/new\"");
	assert_lacks(page, "Add a destination");
	form = get(fx, fx->admin, "/admin/notices/new", 409);
	assert_has(form, "Five destinations is the most.");
	assert_lacks(form, "action=\"/admin/notices/new\"");
	before = stored(fx);
	g_assert_cmpuint(post(fx, "/admin/notices/new", routes[4].form, &refused), ==, 409);
	assert_has(refused, "Five destinations is the most.");
	{
		g_autofree gchar *after = stored(fx);

		g_assert_cmpstr(after, ==, before);
	}
	g_assert_cmpuint(post(fx, "/admin/notices/4/remove", "confirm=yes", NULL), ==, 303);
	again = get(fx, fx->admin, "/admin/notices", 200);
	assert_has(again, "href=\"/admin/notices/new\"");
	assert_lacks(again, "Five destinations is the most.");
}

/* What a destination last answered is stored data: whatever it holds, the
 * page shows it as text, and what it cannot read it says so. */
static void
test_stored_answers(Fixture *fx, gconstpointer data)
{
	static const gchar *const answers[] = {
		"{\"time\": 1964995200, \"event\": \"<b>x</b>\", \"test\": false, \"text\": \"<img src=x onerror=alert(1)>\"}",
		"{not json",
		"{\"time\": 99999999999999999, \"event\": \"download.failed\", \"test\": true, \"text\": \"The server "
			"answered 204.\"}",
		"{\"time\": -5, \"event\": \"download.failed\", \"test\": false, \"text\": \"\\\"><script>alert(1)</script>\"}",
		"{\"time\": \"1964995200\", \"event\": 3, \"test\": \"no\", \"text\": [\"x\"]}"
	};
	g_autofree gchar *page = NULL;
	g_autofree gchar *form = NULL;
	guint n;

	webhook_on(fx);
	for (n = 1; n <= AXIS_WEB_NOTIFY_MOST; n++) {
		g_autofree gchar *url = g_strdup_printf("https://ntfy.example.com/place-%u", n);

		destination(fx, n, n == 1 ? "<script>alert(1)</script>" : "\"><img src=x onerror=alert(1)>", url,
			"download.failed");
		put_answer(fx, n, answers[n - 1]);
	}
	put_answer(fx, 4, answers[3]);
	page = get(fx, fx->admin, "/admin/notices", 200);
	assert_unmarked(page);
	axis_test_web_assert_tables(page);
	assert_has(page, "What it last answered cannot be read.");
	assert_has(page, "at a time that is not known");
	assert_has(page, "&lt;img src=x onerror=alert(1)&gt;");
	form = get(fx, fx->admin, "/admin/notices/1", 200);
	assert_unmarked(form);
	g_free(form);
	form = get(fx, fx->admin, "/admin/notices/2/remove", 200);
	assert_unmarked(form);
}

/* ── The events in groups (notice-event-groups) ─────────────────── */

static const gchar *const group_titles[] = {
	"Needs attention", "Downloads", "Imports", "Library and files", "Conversions", "Indexers", "Disks", "Requests",
	"YouTube", "Axis itself", NULL
};

/* The value of @attribute in the tag @tag, or %NULL. */
static gchar *
attribute_of(const gchar *tag, const gchar *attribute)
{
	g_autofree gchar *needle = g_strdup_printf(" %s=\"", attribute);
	const gchar *at = strstr(tag, needle);

	if (at == NULL)
		return NULL;
	at += strlen(needle);
	return g_strndup(at, (gsize)(strchr(at, '"') - at));
}

/* The fields of the events of @page as a browser sends them (each event's
 * box, each group's box, and how each group's box was drawn), after a person
 * changed the boxes named in @toggle, such as "group:downloads" or
 * "events:grab.sent". */
static gchar *
events_form(const gchar *page, const gchar *const *toggle)
{
	g_autoptr(GString) fields = g_string_new(NULL);
	const gchar *p;

	for (p = strstr(page, "<input"); p != NULL; p = strstr(p + 1, "<input")) {
		g_autofree gchar *tag = g_strndup(p, (gsize)(strchr(p, '>') - p));
		g_autofree gchar *name = attribute_of(tag, "name");
		g_autofree gchar *value = attribute_of(tag, "value");
		g_autofree gchar *escaped = NULL;
		gboolean box = strstr(tag, "type=\"checkbox\"") != NULL;

		if (name == NULL || !(g_str_has_prefix(name, "events:") || g_str_has_prefix(name, "group:") ||
		    g_str_has_prefix(name, "group-was:")))
			continue;
		if (box && (strstr(tag, " checked") != NULL) == (toggle != NULL && g_strv_contains(toggle, name)))
			continue;
		escaped = g_uri_escape_string(name, NULL, TRUE);
		g_string_append_printf(fields, "%s%s=%s", fields->len > 0 ? "&" : "", escaped, value != NULL ? value : "");
	}
	return g_string_free(g_steal_pointer(&fields), FALSE);
}

/* The events of the catalogue that begin with one of @prefixes or are named
 * in @names, as the page writes them: in the catalogue's order, a line each. */
static gchar *
events_of(const gchar *const *prefixes, const gchar *const *names)
{
	g_autoptr(GString) value = g_string_new(NULL);
	const AxisPluginEventInfo *events;
	guint n;
	guint i;
	guint k;

	events = axis_plugin_catalogue_events(&n);
	for (i = 0; i < n; i++) {
		gboolean in = names != NULL && g_strv_contains(names, events[i].name);

		for (k = 0; !in && prefixes != NULL && prefixes[k] != NULL; k++)
			in = g_str_has_prefix(events[i].name, prefixes[k]);
		if (in)
			g_string_append_printf(value, "%s\n", events[i].name);
	}
	return g_string_free(g_steal_pointer(&value), FALSE);
}

/* Saves destination 1's form @form with the boxes of @toggle changed. */
static void
save_events(Fixture *fx, const gchar *form, const gchar *const *toggle)
{
	g_autofree gchar *place = place_in(form);
	g_autofree gchar *events = events_form(form, toggle);
	g_autofree gchar *fields = g_strdup_printf("%s&%s", place, events);

	g_assert_cmpuint(post(fx, "/admin/notices/1", fields, NULL), ==, 303);
}

static void
assert_events(Fixture *fx, const gchar *expected)
{
	g_autofree gchar *events = value_of(fx, 1, "events", NULL);

	g_assert_cmpstr(events, ==, expected);
}

/* Spec: The groups and their order; an event of no group.  No database. */
static void
test_event_groups(void)
{
	static const AxisPluginEventInfo made_up[] = {
		{ "attention.raised", "Something needs your attention", "" },
		{ "client.failing", "A download client stopped working", "" },
		{ "podcast.fetched", "An episode of a podcast was fetched", "" },
		{ "download.failed", "A download failed", "" },
		{ "job.failed", "A job failed", "" },
		{ "grabbed", "Not of grab.", "" },
		{ "attention.ended", "Something no longer needs your attention", "" },
		{ "grab.sent", "A release was sent to a download client", "" },
		{ "system.started", "Axis started", "" }
	};
	static const struct
	{
		const gchar *key;
		const gchar *title;
		const gchar *events;
	} expected[] = {
		{ "attention", "Needs attention", "attention.raised attention.ended" },
		{ "downloads", "Downloads", "grab.sent download.failed client.failing" },
		{ "axis", "Axis itself", "system.started job.failed" },
		{ "other", "Other", "podcast.fetched grabbed" }
	};
	g_autoptr(GPtrArray) list = g_ptr_array_new();
	g_autoptr(GPtrArray) groups = NULL;
	g_autoptr(GPtrArray) all = g_ptr_array_new();
	g_autoptr(GHashTable) seen = g_hash_table_new(g_str_hash, g_str_equal);
	const AxisPluginEventInfo *events;
	guint n;
	guint g;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(made_up); i++)
		g_ptr_array_add(list, (gpointer)&made_up[i]);
	groups = axis_web_notify_event_groups(list);
	/* The groups that have events, in their order, and Other last with what
	 * is in none ("grabbed" is not of "grab."); in a group, by the order of
	 * its prefixes, then as listed. */
	g_assert_cmpuint(groups->len, ==, G_N_ELEMENTS(expected));
	for (g = 0; g < groups->len; g++) {
		const AxisWebNotifyGroup *group = g_ptr_array_index(groups, g);
		g_autoptr(GString) names = g_string_new(NULL);

		for (i = 0; i < group->events->len; i++) {
			const AxisPluginEventInfo *info = g_ptr_array_index(group->events, i);

			g_string_append_printf(names, "%s%s", i > 0 ? " " : "", info->name);
		}
		g_assert_cmpstr(group->key, ==, expected[g].key);
		g_assert_cmpstr(group->title, ==, expected[g].title);
		g_assert_cmpstr(names->str, ==, expected[g].events);
	}
	g_clear_pointer(&groups, g_ptr_array_unref);
	/* Axis's own events: each in one named group, none left to Other (a new
	 * kind of event is offered under Other until it is given a group). */
	events = axis_plugin_catalogue_events(&n);
	for (i = 0; i < n; i++)
		g_ptr_array_add(all, (gpointer)&events[i]);
	groups = axis_web_notify_event_groups(all);
	g_assert_cmpuint(groups->len, ==, g_strv_length((gchar **)group_titles));
	for (g = 0; g < groups->len; g++) {
		const AxisWebNotifyGroup *group = g_ptr_array_index(groups, g);

		g_assert_cmpstr(group->title, ==, group_titles[g]);
		for (i = 0; i < group->events->len; i++) {
			const AxisPluginEventInfo *info = g_ptr_array_index(group->events, i);

			g_assert_false(g_hash_table_contains(seen, info->name));
			g_hash_table_add(seen, (gpointer)info->name);
		}
	}
	g_assert_cmpuint(g_hash_table_size(seen), ==, n);
}

/* Spec: The groups on a destination's form; how many of each are chosen; the
 * box for a whole group. */
static void
test_event_groups_form(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *form = NULL;
	g_autofree gchar *added = NULL;
	g_autofree gchar *tag = NULL;
	const gchar *last = NULL;
	const gchar *downloads;
	const gchar *imports;
	guint i;

	webhook_on(fx);
	destination(fx, 1, "Desk", "https://ntfy.example.com/desk", "attention.raised\nattention.ended\ndownload.failed\n"
		"grab.sent\n");
	form = get(fx, fx->admin, "/admin/notices/1", 200);
	axis_test_web_assert_tables(form);
	/* Each group a fieldset of its own, in their order, and no Other. */
	for (i = 0; group_titles[i] != NULL; i++) {
		g_autofree gchar *legend = g_strdup_printf("<legend>%s <span class=\"event-count\">", group_titles[i]);
		const gchar *at = strstr(form, legend);

		if (at == NULL)
			g_error("no group %s in: %.3000s", group_titles[i], form);
		g_assert_true(last == NULL || at > last);
		last = at;
	}
	assert_lacks(form, "<legend>Other ");
	g_assert_cmpuint(count_of(form, "<fieldset class=\"event-group\">"), ==, 10);
	/* How many of each group's events are chosen. */
	assert_has(form, "<legend>Needs attention <span class=\"event-count\">2 of 2 chosen</span></legend>");
	assert_has(form, "<legend>Downloads <span class=\"event-count\">2 of 13 chosen</span></legend>");
	assert_has(form, "<legend>Imports <span class=\"event-count\">0 of 7 chosen</span></legend>");
	assert_has(form, "<legend>Axis itself <span class=\"event-count\">0 of 6 chosen</span></legend>");
	/* An event in its group, with its own box and label as before. */
	downloads = strstr(form, "<legend>Downloads ");
	imports = strstr(form, "<legend>Imports ");
	for (i = 0; i < 3; i++) {
		static const gchar *const names[] = { "events:grab.sent", "events:download.failed", "events:client.failing" };
		g_autofree gchar *field = g_strdup_printf("name=\"%s\"", names[i]);
		const gchar *at = strstr(form, field);

		g_assert_true(at > downloads && at < imports);
	}
	assert_has(form, "A download failed (download.failed)</label>");
	tag = tag_with(form, "name", "events:download.failed");
	assert_has(tag, "checked");
	g_free(tag);
	tag = tag_with(form, "name", "events:download.finished");
	assert_lacks(tag, "checked");
	g_free(tag);
	/* The box of a whole group: labelled with the group's name, described by
	 * what it does, and ticked when every event of the group is chosen. */
	assert_has(form, "<label for=\"notice-group-downloads\">Every event in Downloads</label>");
	assert_has(form, "<label for=\"notice-group-attention\">Every event in Needs attention</label>");
	assert_has(form, "id=\"notice-event-groups-help\"");
	assert_has(form, "first box to choose all of its events, or clear it to choose none of them.");
	tag = tag_with(form, "name", "group:attention");
	assert_has(tag, "type=\"checkbox\"");
	assert_has(tag, "checked");
	assert_has(tag, "aria-describedby=\"notice-event-groups-help\"");
	g_free(tag);
	tag = tag_with(form, "name", "group:downloads");
	assert_lacks(tag, "checked");
	g_free(tag);
	tag = tag_with(form, "name", "group-was:attention");
	assert_has(tag, "value=\"yes\"");
	g_free(tag);
	tag = tag_with(form, "name", "group-was:downloads");
	assert_has(tag, "value=\"no\"");
	/* What saving does to a changed group's box, there for the style sheet,
	 * hidden without it. */
	assert_has(form, "<p class=\"event-group-note event-group-note-all\" hidden=\"hidden\">When you save, all 13 are "
		"chosen.</p>");
	assert_has(form, "When you save, none of them is chosen.");
	/* A new destination's form: the five offered, counted. */
	added = get(fx, fx->admin, "/admin/notices/new", 200);
	assert_has(added, "<legend>Needs attention <span class=\"event-count\">2 of 2 chosen</span></legend>");
	assert_has(added, "<legend>Downloads <span class=\"event-count\">1 of 13 chosen</span></legend>");
	assert_has(added, "<legend>Imports <span class=\"event-count\">2 of 7 chosen</span></legend>");
}

/* Spec: A whole group ticked or cleared; its box left as it was drawn. */
static void
test_event_groups_whole(Fixture *fx, gconstpointer data)
{
	static const gchar *const downloads[] = { "grab.", "download.", "client.", NULL };
	static const gchar *const others[] = { "attention.raised", "import.finished", NULL };
	static const gchar *const tick_downloads[] = { "group:downloads", NULL };
	static const gchar *const clear_one[] = { "events:grab.sent", NULL };
	static const gchar *const tick_and_clear[] = { "group:downloads", "events:download.failed", NULL };
	g_autofree gchar *all = events_of(downloads, others);
	g_autofree gchar *some = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *tag = NULL;
	g_autofree gchar *imports = NULL;

	webhook_on(fx);
	destination(fx, 1, "Desk", "https://ntfy.example.com/desk", "attention.raised\nimport.finished\n");
	/* Downloads ticked as a whole: its 13 events, and the others as they
	 * were. */
	form = get(fx, fx->admin, "/admin/notices/1", 200);
	save_events(fx, form, tick_downloads);
	assert_events(fx, all);
	g_free(form);
	form = get(fx, fx->admin, "/admin/notices/1", 200);
	assert_has(form, "<legend>Downloads <span class=\"event-count\">13 of 13 chosen</span></legend>");
	tag = tag_with(form, "name", "group:downloads");
	assert_has(tag, "checked");
	g_free(tag);
	tag = tag_with(form, "name", "group-was:downloads");
	assert_has(tag, "value=\"yes\"");
	/* Cleared as a whole: none of them, and the others kept. */
	save_events(fx, form, tick_downloads);
	assert_events(fx, "attention.raised\nimport.finished\n");
	/* Its box left as drawn: each event's own box counts, so one event of a
	 * whole group can be cleared. */
	g_free(form);
	form = get(fx, fx->admin, "/admin/notices/1", 200);
	save_events(fx, form, tick_downloads);
	g_free(form);
	form = get(fx, fx->admin, "/admin/notices/1", 200);
	save_events(fx, form, clear_one);
	{
		static const gchar *const rest[] = { "attention.raised", "import.finished", "grab.decided", "grab.failed",
			"grab.replaced", NULL };
		static const gchar *const but_grab[] = { "download.", "client.", NULL };

		some = events_of(but_grab, rest);
	}
	assert_events(fx, some);
	g_free(form);
	form = get(fx, fx->admin, "/admin/notices/1", 200);
	assert_has(form, "<legend>Downloads <span class=\"event-count\">12 of 13 chosen</span></legend>");
	g_free(tag);
	tag = tag_with(form, "name", "group:downloads");
	assert_lacks(tag, "checked");
	/* A group's box that was changed wins over its events' own: ticked while
	 * one of its events was cleared, all 13. */
	save_events(fx, form, tick_and_clear);
	assert_events(fx, all);
	/* A whole group on a new destination's form. */
	g_assert_cmpuint(post(fx, "/admin/notices/new", "name=Phone&kind=ntfy&url=https%3A%2F%2Fntfy.example.com%2Fphone&"
		"events%3Ashown=yes&events%3Aattention.raised=yes&group%3Aimports=yes&group-was%3Aimports=no", NULL), ==, 303);
	imports = value_of(fx, 2, "events", NULL);
	{
		static const gchar *const import[] = { "import.", NULL };
		static const gchar *const raised[] = { "attention.raised", NULL };
		g_autofree gchar *expected = events_of(import, raised);

		g_assert_cmpstr(imports, ==, expected);
	}
	/* A form without its events changes none, whatever the groups say. */
	g_assert_cmpuint(post(fx, "/admin/notices/1", "place=&name=Desk&group%3Aimports=yes&group-was%3Aimports=no", NULL),
		==, 303);
	assert_events(fx, all);
}

/* Spec: The events one by one, as before the groups. */
static void
test_event_groups_same_value(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *form = NULL;

	webhook_on(fx);
	destination(fx, 1, "Desk", "https://ntfy.example.com/desk", "attention.raised\ndownload.failed\n");
	/* The fields of the form before the groups, and nothing else: the same
	 * value as then, in the catalogue's order. */
	g_assert_cmpuint(post(fx, "/admin/notices/1", "place=&events%3Ashown=yes&events%3Aimport.finished=yes&"
		"events%3Aattention.raised=yes&events%3Adisk.offline=yes", NULL), ==, 303);
	assert_events(fx, "attention.raised\ndisk.offline\nimport.finished\n");
	/* The form saved as it is drawn keeps what is stored. */
	form = get(fx, fx->admin, "/admin/notices/1", 200);
	save_events(fx, form, NULL);
	assert_events(fx, "attention.raised\ndisk.offline\nimport.finished\n");
	/* None at all. */
	g_assert_cmpuint(post(fx, "/admin/notices/1", "place=&events%3Ashown=yes", NULL), ==, 303);
	assert_events(fx, "");
}

/* ── A form drawn for another destination ───────────────────────── */

/* Phone, added on the page, in place 2, with a token. */
static void
add_phone(Fixture *fx)
{
	g_assert_cmpuint(post(fx, "/admin/notices/new", "name=Phone&kind=ntfy&url=https%3A%2F%2Fntfy.example.com%2Fphone&"
		"token=Bearer+tk-phone&events%3Ashown=yes&events%3Aattention.raised=yes", NULL), ==, 303);
}

/* Another tab removes Phone from place 2 and adds Watch, which takes it, with
 * a token of its own and the address @url. */
static void
replace_phone(Fixture *fx, const gchar *url)
{
	g_autofree gchar *ask = get(fx, fx->admin, "/admin/notices/2/remove", 200);
	g_autofree gchar *place = place_in(ask);
	g_autofree gchar *confirm = g_strdup_printf("confirm=yes&%s", place);
	g_autofree gchar *address = g_uri_escape_string(url, NULL, TRUE);
	g_autofree gchar *watch = g_strdup_printf("name=Watch&kind=Gotify&url=%s&token=tk-watch-secret&header=&"
		"events%%3Ashown=yes&events%%3Aattention.raised=yes", address);
	g_autofree gchar *name = NULL;

	g_assert_cmpuint(post(fx, "/admin/notices/2/remove", confirm, NULL), ==, 303);
	g_assert_cmpuint(post(fx, "/admin/notices/new", watch, NULL), ==, 303);
	name = value_of(fx, 2, "name", NULL);
	g_assert_cmpstr(name, ==, "Watch");
}

/* The change form of a destination that was removed since, while another
 * holds its place: it changes nothing, and the other's token never goes to
 * the address it has. */
static void
test_stale_form(Fixture *fx, gconstpointer data)
{
	Server *typed = server_new();
	Server *watch = server_new();
	g_autofree gchar *typed_url = url_of(typed);
	g_autofree gchar *watch_url = url_of(watch);
	g_autofree gchar *address = g_uri_escape_string(typed_url, NULL, TRUE);
	g_autofree gchar *phone_form = NULL;
	g_autofree gchar *place = NULL;
	g_autofree gchar *fields = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *body = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *tested = NULL;
	g_autofree gchar *last = NULL;

	webhook_on(fx);
	destination(fx, 1, "Desk", "https://ntfy.example.com/desk", "download.failed");
	add_phone(fx);
	/* Tab A opens Change Phone. */
	phone_form = get(fx, fx->admin, "/admin/notices/2", 200);
	place = place_in(phone_form);
	g_assert_cmpstr(place, !=, "place=");
	/* Tab B removes Phone and adds Watch. */
	replace_phone(fx, watch_url);
	before = stored(fx);
	/* Tab A saves Phone with a new address, the token left empty, as "Set.
	 * Leave empty to keep it." says. */
	fields = g_strdup_printf("%s&name=Phone&kind=ntfy&url=%s&token=&header=&events%%3Ashown=yes&"
		"events%%3Aattention.raised=yes", place, address);
	g_assert_cmpuint(post(fx, "/admin/notices/2", fields, &body), ==, 409);
	said = notice_of(body, "error");
	g_assert_cmpstr(said, ==, "This destination was changed or removed in the meantime, so Axis saved nothing. Open "
		"it again from the list.");
	/* The list as it is now, not a form of Watch with Phone's values. */
	assert_has(body, ">Watch</td>");
	assert_lacks(body, "action=\"/admin/notices/2\"");
	{
		g_autofree gchar *after = stored(fx);
		g_autofree gchar *name = value_of(fx, 2, "name", NULL);
		g_autofree gchar *kind = value_of(fx, 2, "kind", NULL);

		g_assert_cmpstr(after, ==, before);
		g_assert_cmpstr(name, ==, "Watch");
		g_assert_cmpstr(kind, ==, "Gotify");
		g_assert_true(secret_set(fx, 2, "token"));
	}
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices changed refused: destination=2 by=root *"),
		==, 1);
	/* Watch's token goes to Watch's server, and never to the address typed
	 * in the form drawn for Phone. */
	g_assert_cmpuint(post(fx, "/admin/notices/2/test", "", &tested), ==, 200);
	assert_has(tested, "Watch: The server answered 204.");
	last = last_of(watch);
	g_assert_cmpstr(last, ==, "POST /hook/topic tk-watch-secret");
	g_assert_cmpuint(requests_of(typed), ==, 0);
	/* A post that carries no id was drawn for no destination of the page's. */
	g_assert_cmpuint(post(fx, "/admin/notices/2", "name=Nobody", NULL), ==, 409);
	/* Watch's own form saves. */
	{
		g_autofree gchar *own = place_of(fx, 2);
		g_autofree gchar *change = g_strdup_printf("%s&name=Watch+again", own);
		g_autofree gchar *name = NULL;

		g_assert_cmpstr(own, !=, place);
		g_assert_cmpuint(post(fx, "/admin/notices/2", change, NULL), ==, 303);
		name = value_of(fx, 2, "name", NULL);
		g_assert_cmpstr(name, ==, "Watch again");
	}
	/* A place set up on the plugin's own page has no id: its form carries
	 * none, and saves. */
	destination(fx, 3, "Tablet", "https://ntfy.example.com/tablet", "import.finished");
	{
		g_autofree gchar *tablet = get(fx, fx->admin, "/admin/notices/3", 200);
		g_autofree gchar *none = place_in(tablet);
		g_autofree gchar *change = g_strdup_printf("%s&name=Tablet+again", none);
		g_autofree gchar *refused = NULL;

		g_assert_cmpstr(none, ==, "place=");
		g_assert_cmpuint(post(fx, "/admin/notices/3", change, NULL), ==, 303);
		/* Once the page has removed it and added another in its place, that
		 * form is refused too. */
		g_assert_cmpuint(post(fx, "/admin/notices/3/remove", "confirm=yes&place=", NULL), ==, 303);
		g_assert_cmpuint(post(fx, "/admin/notices/new", "name=Clock&kind=ntfy&url=https%3A%2F%2Fntfy.example.com%2F"
			"clock&events%3Ashown=yes&events%3Aattention.raised=yes", NULL), ==, 303);
		g_assert_cmpuint(post(fx, "/admin/notices/3", change, &refused), ==, 409);
		assert_has(refused, "changed or removed in the meantime");
		g_free(tablet);
		tablet = value_of(fx, 3, "name", NULL);
		g_assert_cmpstr(tablet, ==, "Clock");
	}
	server_free(typed);
	server_free(watch);
}

/* The page that asks before a removal, left open while the destination was
 * removed and another took its place: confirming it removes nothing. */
static void
test_stale_remove(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *ask = NULL;
	g_autofree gchar *place = NULL;
	g_autofree gchar *confirm = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *body = NULL;
	g_autofree gchar *said = NULL;

	webhook_on(fx);
	destination(fx, 1, "Desk", "https://ntfy.example.com/desk", "download.failed");
	add_phone(fx);
	/* Tab A opens "Remove Phone". */
	ask = get(fx, fx->admin, "/admin/notices/2/remove", 200);
	assert_has(ask, "Remove Phone");
	place = place_in(ask);
	/* Tab B removes Phone and adds Watch. */
	replace_phone(fx, "https://gotify.example.com/message");
	before = stored(fx);
	confirm = g_strdup_printf("confirm=yes&%s", place);
	g_assert_cmpuint(post(fx, "/admin/notices/2/remove", confirm, &body), ==, 409);
	/* And one that carries no id. */
	g_assert_cmpuint(post(fx, "/admin/notices/2/remove", "confirm=yes", NULL), ==, 409);
	said = notice_of(body, "error");
	g_assert_cmpstr(said, ==, "This destination was changed or removed in the meantime, so Axis removed nothing. "
		"Open it again from the list.");
	assert_has(body, ">Watch</td>");
	{
		g_autofree gchar *after = stored(fx);
		g_autofree gchar *name = value_of(fx, 2, "name", NULL);

		g_assert_cmpstr(after, ==, before);
		g_assert_cmpstr(name, ==, "Watch");
		g_assert_true(secret_set(fx, 2, "url"));
		g_assert_true(secret_set(fx, 2, "token"));
	}
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices removed refused: destination=2 by=root *"),
		==, 2);
}

/* "Remove the token" with a new address: the token is removed before the
 * address is saved, so that it is never sent there.  When the rest is then
 * refused, the token is gone, as asked, and the page and the log say what
 * was done and what was not. */
static void
test_remove_token_first(Fixture *fx, gconstpointer data)
{
	Server *old = server_new();
	Server *moved = server_new();
	g_autofree gchar *old_url = url_of(old);
	g_autofree gchar *moved_url = url_of(moved);
	g_autofree gchar *address = g_uri_escape_string(moved_url, NULL, TRUE);
	g_autofree gchar *kept_url = NULL;
	g_autofree gchar *fields = NULL;
	g_autofree gchar *body = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *tested = NULL;
	g_autofree gchar *last = NULL;

	webhook_on(fx);
	destination(fx, 1, "Desk", old_url, "download.failed");
	set_of(fx, 1, "token", "Bearer tk-old-server");
	kept_url = stored_value(fx, "url");
	/* A service the plugin does not have: the page's checks pass it, and the
	 * manager refuses the save that comes after the token. */
	fields = g_strdup_printf("url=%s&kind=Telegraph&remove_token=yes", address);
	g_assert_cmpuint(post(fx, "/admin/notices/1", fields, &body), ==, 409);
	said = notice_of(body, "error");
	if (!g_str_has_prefix(said, "Axis removed the token, but saved nothing else: ") ||
	    strstr(said, "is not one of the choices") == NULL)
		g_error("not what was done: %s", said);
	g_assert_false(secret_set(fx, 1, "token"));
	{
		g_autofree gchar *now_url = stored_value(fx, "url");
		g_autofree gchar *kind = value_of(fx, 1, "kind", NULL);

		g_assert_cmpstr(now_url, ==, kept_url);
		g_assert_cmpstr(kind, ==, "ntfy");
	}
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices changed in part: destination=1 by=root *"),
		==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: notices changed refused: *"), ==, 0);
	/* The whole of it: the new address, and no token sent there. */
	set_of(fx, 1, "token", "Bearer tk-old-server");
	g_free(fields);
	fields = g_strdup_printf("url=%s&remove_token=yes", address);
	g_assert_cmpuint(post(fx, "/admin/notices/1", fields, NULL), ==, 303);
	g_assert_false(secret_set(fx, 1, "token"));
	g_assert_cmpuint(post(fx, "/admin/notices/1/test", "", &tested), ==, 200);
	last = last_of(moved);
	g_assert_cmpstr(last, ==, "POST /hook/topic -");
	g_assert_cmpuint(requests_of(old), ==, 0);
	server_free(old);
	server_free(moved);
}

/* ── The page's checks are activate()'s ─────────────────────────── */

/* The plugin's verdict on what was just set: NULL when it started, else its
 * reason without "<name>: " before it. */
static gchar *
plugin_says(Fixture *fx, const gchar *name)
{
	g_autofree gchar *text = NULL;
	g_autofree gchar *prefix = name != NULL ? g_strdup_printf("%s: ", name) : g_strdup("");

	if (webhook_state(fx) == AXIS_PLUGIN_ACTIVE)
		return NULL;
	g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_NOT_STARTED);
	text = axis_test_plugins_text(&fx->p, ID);
	if (!g_str_has_prefix(text, prefix))
		g_error("not a reason of %s: %s", prefix, text);
	return g_strdup(text + strlen(prefix));
}

/* The page's verdict on a post: NULL when it saved, else what it said. */
static gchar *
page_says(Fixture *fx, const gchar *path, const gchar *fields)
{
	g_autofree gchar *body = NULL;
	guint status = post(fx, path, fields, &body);

	if (status == 303)
		return NULL;
	g_assert_cmpuint(status, ==, 409);
	return notice_of(body, "error");
}

static void
assert_agree(const gchar *what, const gchar *value, const gchar *page, const gchar *plugin)
{
	if (g_strcmp0(page, plugin) != 0)
		g_error("%s \"%s\": the page says %s, activate() says %s", what, value, page != NULL ? page : "(saved)",
			plugin != NULL ? plugin : "(started)");
}

/* The page makes activate()'s checks from a copy of its own (a plugin links
 * nothing of Axis).  For each value of these tables, good and bad, both are
 * run: the page saves exactly what activate() starts with, and refuses the
 * rest in activate()'s words.  A check added to the plugin, with a value here
 * that it refuses, fails this until the page has it too. */
static void
test_checks_agree(Fixture *fx, gconstpointer data)
{
	static const gchar *const links[] = {
		"https://admin:hunter7@axis.example.com", "https://admin:hunter7@axis.example.com/?a=1",
		"https://admin:hunter7@axis.example.com/a b", "https://admin:hunter7@axis.example.com#top",
		"https://admin:hunter7@axis.example.com/a(b)", "https://admin@axis.example.com", "axis.example.com",
		"https://axis.example.com/?a=1", "https://axis.example.com/#top", "https://axis.example.com/a%20b",
		"https://axis.example.com:0", "https://axis.example.com/a(b)", "https://axis.example.com/a<b",
		"https://axis.example.com/a]b", "ftp://axis.example.com", "javascript:alert(1)", "https://[2001:db8::1",
		"https://axis_example com", "https://%61xis.example.com", "https://axis.example.com:99999", "https://",
		"http://:8080", "https://axis.example.com:x",
		"https://axis.example.com", "http://192.0.2.10:8080/axis/", "https://[2001:db8::1]:8443",
		"https://axis.example.com/a-b_c~d/", "http://axis.example.com:65535", "https://axis-1.example.com/axis",
		"HTTPS://axis.example.com", "  https://axis.example.com  ", ""
	};
	static const gchar *const addresses[] = {
		"ntfy.example.com/axis", "ftp://ntfy.example.com/axis", "HTTPS://ntfy.example.com", "https:/ntfy.example.com",
		"http:ntfy.example.com", "mailto:ntfy@example.com", "//ntfy.example.com",
		"https://ntfy.example.com/axis", "http://192.0.2.10:8080/hook", "https://[2001:db8::1]/a?b=c#d", "http://x",
		"https://"
	};
	static const struct
	{
		const gchar *room;
		guint        length; /* or "!" and as many a's to make this many bytes */
		const gchar *token;
	} rooms[] = {
		{ "#lantern:example.com", 0, "tk" }, { "lantern:example.com", 0, "tk" }, { "!lan tern:example.com", 0, "tk" },
		{ "!lantern/example.com", 0, "tk" }, { "!lan\x7ftern:example.com", 0, "tk" }, { "!", 0, "tk" },
		{ "", 0, "tk" }, { "  ", 0, "tk" }, { "!lantern:example.com", 0, "" }, { NULL, 256, "tk" },
		{ "!lantern:example.com", 0, "tk" }, { "!Uu7DMnHq3eYbhXmnGCtFtbXQjJaJZ1g0VjqhbNTJQyM", 0, "tk" },
		{ "  !lantern:example.com  ", 0, "tk" }, { "!salle-\xc3\xa9t\xc3\xa9:example.com", 0, "tk" },
		{ NULL, 255, "tk" }
	};
	guint i;

	webhook_on(fx);
	destination(fx, 1, "Desk", "https://ntfy.example.com/desk", "download.failed");
	/* The address of this Axis, for links. */
	for (i = 0; i < G_N_ELEMENTS(links); i++) {
		g_autofree gchar *escaped = g_uri_escape_string(links[i], NULL, TRUE);
		g_autofree gchar *fields = g_strdup_printf("axis_address=%s&timeout=2", escaped);
		g_autofree gchar *page = page_says(fx, "/admin/notices/settings", fields);
		g_autofree gchar *plugin = NULL;

		axis_test_plugins_set(&fx->p, ID, "axis_address", "");
		g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_ACTIVE);
		axis_test_plugins_set(&fx->p, ID, "axis_address", links[i]);
		plugin = plugin_says(fx, NULL);
		axis_test_plugins_set(&fx->p, ID, "axis_address", "");
		assert_agree("The address of this Axis", links[i], page, plugin);
	}
	/* A destination's address. */
	for (i = 0; i < G_N_ELEMENTS(addresses); i++) {
		g_autofree gchar *escaped = g_uri_escape_string(addresses[i], NULL, TRUE);
		g_autofree gchar *fields = g_strdup_printf("url=%s", escaped);
		g_autofree gchar *page = page_says(fx, "/admin/notices/1", fields);
		g_autofree gchar *plugin = NULL;

		set_of(fx, 1, "url", "https://ntfy.example.com/desk");
		g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_ACTIVE);
		set_of(fx, 1, "url", addresses[i]);
		plugin = plugin_says(fx, "Desk");
		set_of(fx, 1, "url", "https://ntfy.example.com/desk");
		assert_agree("A destination's address", addresses[i], page, plugin);
	}
	/* A Matrix destination's room and token: added on the page, in place 2;
	 * set on the plugin's side, in place 3. */
	for (i = 0; i < G_N_ELEMENTS(rooms); i++) {
		g_autofree gchar *room = rooms[i].room != NULL ? g_strdup(rooms[i].room) : g_strnfill(rooms[i].length, 'a');
		g_autofree gchar *escaped = NULL;
		g_autofree gchar *fields = NULL;
		g_autofree gchar *page = NULL;
		g_autofree gchar *plugin = NULL;

		room[0] = rooms[i].room != NULL ? room[0] : '!';
		escaped = g_uri_escape_string(room, NULL, TRUE);
		fields = g_strdup_printf("name=Room&kind=Matrix&url=https%%3A%%2F%%2Fmatrix.example.com&room=%s&token=%s&"
			"events%%3Ashown=yes&events%%3Aattention.raised=yes", escaped, rooms[i].token);
		page = page_says(fx, "/admin/notices/new", fields);
		if (page == NULL) {
			g_assert_true(axis_plugin_manager_clear_secret(fx->p.manager, ID, "url_2", NULL));
			set_of(fx, 2, "kind", "JSON");
			set_of(fx, 2, "room", "");
		}
		g_assert_false(secret_set(fx, 2, "url"));
		g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_ACTIVE);
		set_of(fx, 3, "kind", "Matrix");
		set_of(fx, 3, "room", room);
		if (*rooms[i].token != '\0')
			set_of(fx, 3, "token", rooms[i].token);
		else
			g_assert_true(axis_plugin_manager_clear_secret(fx->p.manager, ID, "token_3", NULL));
		set_of(fx, 3, "url", "https://matrix.example.com");
		plugin = plugin_says(fx, "Destination 3");
		g_assert_true(axis_plugin_manager_clear_secret(fx->p.manager, ID, "url_3", NULL));
		set_of(fx, 3, "kind", "JSON");
		set_of(fx, 3, "room", "");
		g_assert_cmpint(webhook_state(fx), ==, AXIS_PLUGIN_ACTIVE);
		assert_agree("A Matrix room", room, page, plugin);
	}
}

#define ADD(path, data, func) AXIS_TEST_ADD_DB_CASE("/web-notify/" path, Fixture, data, func)

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	ADD("not-admin", NULL, test_not_admin);
	ADD("plugins-off", "off", test_plugins_off);
	ADD("plugins-off/held", "held", test_plugins_off_held);
	ADD("not-switched-on", NULL, test_not_switched_on);
	ADD("states", "copy", test_states);
	ADD("states/not-loaded", "safe", test_not_loaded);
	ADD("states/no-notifier", "none", test_no_notifier);
	ADD("add", NULL, test_add);
	ADD("add/takes-nothing", NULL, test_add_takes_nothing);
	ADD("add/store-full", NULL, test_add_store_full);
	ADD("mistake", NULL, test_mistake);
	ADD("grouping", NULL, test_grouping);
	ADD("mistake/matrix", NULL, test_matrix_mistake);
	ADD("matrix", NULL, test_matrix);
	ADD("secrets-not-shown", NULL, test_secrets_not_shown);
	ADD("test-to-one", NULL, test_test_to_one);
	ADD("switch-off", NULL, test_switch_off);
	ADD("remove", NULL, test_remove);
	ADD("five-at-most", NULL, test_five_at_most);
	ADD("forged-form", NULL, test_forged_form);
	ADD("stale-form", NULL, test_stale_form);
	ADD("stale-form/remove", NULL, test_stale_remove);
	ADD("remove-token-first", NULL, test_remove_token_first);
	ADD("checks-agree", NULL, test_checks_agree);
	ADD("not-there", NULL, test_not_there);
	ADD("stored-answers", NULL, test_stored_answers);
	g_test_add_func("/web-notify/event-groups", test_event_groups);
	ADD("event-groups/form", NULL, test_event_groups_form);
	ADD("event-groups/whole", NULL, test_event_groups_whole);
	ADD("event-groups/same-value", NULL, test_event_groups_same_value);
	return g_test_run();
}
