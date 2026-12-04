/*
 * test-web-plugins.c - the Plugins pages: who may use them, and what they show
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include <glib.h>
#include <glib/gstdio.h>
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

#define ID     "test-plain"
#define SECRET "secret-value-5c21"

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
	if (!axis_test_plugins_setup(&fx->p))
		return;
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "plugin *");
	if (g_strcmp0(data, "off") != 0) {
		axis_test_plugins_put(&fx->p, ID);
		axis_test_plugins_put(&fx->p, "test-markup");
		axis_test_plugins_put(&fx->p, "test-ctor-crash");
		axis_test_plugins_start(&fx->p);
	}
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
	fx->session = soup_session_new_with_options("timeout", 30, "idle-timeout", 30, NULL);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	if (fx->p.db == NULL)
		return;
	axis_web_stop(fx->web);
	htmx_server_stop(fx->server);
	axis_web_plugins_stop(fx->ui);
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

/* The answer's body, its status checked. */
static gchar *
get(Fixture *fx, const gchar *cookie, const gchar *path, guint status)
{
	AxisTestReply reply = axis_test_web_request(fx->session, fx->port, "GET", path, cookie, NULL, NULL);
	gchar *body;

	if (reply.status != status)
		g_error("GET %s: %u, not %u: %.300s", path, reply.status, status, reply.body);
	body = g_strdup(reply.body);
	axis_test_reply_clear(&reply);
	return body;
}

static guint
post_with(Fixture *fx, const gchar *cookie, const gchar *path, const gchar *form, const gchar *token, gchar **body)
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
	axis_test_reply_clear(&reply);
	return status;
}

static guint
post(Fixture *fx, const gchar *path, const gchar *form)
{
	g_autofree gchar *page = get(fx, fx->admin, "/admin/plugins", 200);
	g_autofree gchar *token = axis_test_web_csrf_token(page);

	g_assert_nonnull(token);
	return post_with(fx, fx->admin, path, form, token, NULL);
}

static void
enable(Fixture *fx, const gchar *id)
{
	g_autoptr(AxisPluginView) view = axis_plugin_manager_get(fx->p.manager, id);
	g_autofree gchar *path = g_strdup_printf("/admin/plugins/%s/enable", id);
	g_autofree gchar *form = g_strdup_printf("sha256=%s", view->sha256);

	g_assert_cmpuint(post(fx, path, form), <, 400);
}

/* No element, attribute or address of the page is a plugin's own: every "<"
 * and every quotation mark that a plugin sent is text.  (Inside an attribute's
 * quotation marks a "<" is text as it is.) */
static void
assert_unmarked(const gchar *body)
{
	gchar quote = '\0';
	gboolean tag = FALSE;
	const gchar *p;

	for (p = body; *p != '\0'; p++) {
		if (!tag && *p == '<') {
			if (g_str_has_prefix(p, "<script>alert") || g_str_has_prefix(p, "<img"))
				g_error("a plugin's own element: %.200s", p);
			tag = g_ascii_isalpha(p[1]) || p[1] == '/';
		} else if (tag && quote != '\0') {
			if (*p == quote)
				quote = '\0';
		} else if (tag && (*p == '"' || *p == '\'')) {
			quote = *p;
		} else if (tag && *p == '>') {
			tag = FALSE;
		} else if (tag && (g_str_has_prefix(p, " onerror") || g_str_has_prefix(p, " onclick"))) {
			g_error("a plugin's own attribute: %.200s", p);
		}
	}
	g_assert_null(strstr(body, "href=\"javascript:"));
	g_assert_null(strstr(body, "href=\"//"));
	g_assert_null(strstr(body, "href=\"/a\""));
}

/* Every route there is. */
static const struct
{
	const gchar *method;
	const gchar *path;
} routes[] = {
	{ "GET", "/admin/plugins" },
	{ "GET", "/admin/plugins/" ID },
	{ "POST", "/admin/plugins/rescan" },
	{ "POST", "/admin/plugins/" ID "/enable" },
	{ "POST", "/admin/plugins/" ID "/disable" },
	{ "POST", "/admin/plugins/" ID "/retry" },
	{ "POST", "/admin/plugins/" ID "/recompile" },
	{ "POST", "/admin/plugins/" ID "/settings" },
	{ "POST", "/admin/plugins/" ID "/clear" },
	{ "POST", "/admin/plugins/" ID "/test" },
	{ "POST", "/admin/plugins/" ID "/deliveries/1" },
	{ "POST", "/admin/plugin-holds/1/release" }
};

static void
test_access(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = get(fx, fx->user, "/plugins/" ID, 404);
	g_autofree gchar *token = NULL;
	guint i;

	{
		g_autofree gchar *home = get(fx, fx->user, "/", 200);

		token = axis_test_web_csrf_token(home);
		g_assert_nonnull(token);
		/* And nothing on the way leads there. */
		g_assert_null(strstr(home, "/admin/plugins"));
	}
	for (i = 0; i < G_N_ELEMENTS(routes); i++) {
		gboolean reads = strcmp(routes[i].method, "GET") == 0;
		AxisTestReply reply;

		/* A user who is not an administrator. */
		if (reads)
			g_free(get(fx, fx->user, routes[i].path, 403));
		else
			g_assert_cmpuint(post_with(fx, fx->user, routes[i].path, "", token, NULL), ==, 403);
		/* One who may only ask for titles. */
		reply = axis_test_web_request(fx->session, fx->port, routes[i].method, routes[i].path, fx->requester, NULL,
			reads ? NULL : "");
		g_assert_cmpuint(reply.status, >=, 300);
		g_assert_null(strstr(reply.body, ID));
		axis_test_reply_clear(&reply);
		/* Nobody. */
		reply = axis_test_web_request(fx->session, fx->port, routes[i].method, routes[i].path, NULL, NULL, reads ? NULL : "");
		if (reads) {
			g_assert_cmpuint(reply.status, >=, 300);
			g_assert_cmpuint(reply.status, <, 400);
			g_assert_nonnull(strstr(axis_test_reply_header(&reply, "Location"), "/login"));
		} else {
			g_assert_cmpuint(reply.status, >=, 300);
			g_assert_cmpuint(reply.status, <, 500);
		}
		axis_test_reply_clear(&reply);
		/* An administrator's browser, sent there by another site. */
		if (!reads)
			g_assert_cmpuint(post_with(fx, fx->admin, routes[i].path, "", NULL, NULL), ==, 403);
	}
	{
		g_autofree gchar *enabled = axis_test_db_query(fx->p.db, "SELECT count(*) FROM plugin WHERE enabled");

		g_assert_cmpstr(enabled, ==, "0");
	}
}

/* No verb takes a program. */
static void
test_no_code(Fixture *fx, gconstpointer data)
{
	static const gchar *const methods[] = { "PUT", "PATCH", "DELETE" };
	static const gchar *const paths[] = {
		"/admin/plugins", "/admin/plugins/" ID, "/admin/plugins/new.so", "/admin/plugins/" ID "/source",
		"/admin/plugins/" ID "/upload", "/admin/plugins/upload"
	};
	g_autofree gchar *page = get(fx, fx->admin, "/admin/plugins", 200);
	g_autofree gchar *show = get(fx, fx->admin, "/admin/plugins/" ID, 200);
	g_autofree gchar *token = axis_test_web_csrf_token(page);
	const gchar *headers[] = { "X-CSRF-Token", NULL, NULL };
	guint i;
	guint k;

	headers[1] = token;
	for (i = 0; i < G_N_ELEMENTS(paths); i++) {
		for (k = 0; k < G_N_ELEMENTS(methods); k++) {
			AxisTestReply reply = axis_test_web_request(fx->session, fx->port, methods[k], paths[i], fx->admin, headers,
				"code=int+x");

			g_assert_cmpuint(reply.status, >=, 400);
			axis_test_reply_clear(&reply);
		}
		g_assert_cmpuint(post_with(fx, fx->admin, paths[i], "code=int+x", token, NULL), >=, 400);
	}
	g_assert_null(strstr(page, "type=\"file\""));
	g_assert_null(strstr(show, "type=\"file\""));
	{
		GDir *dir = g_dir_open(fx->p.dir, 0, NULL);
		guint n = 0;

		while (g_dir_read_name(dir) != NULL)
			n++;
		g_dir_close(dir);
		g_assert_cmpuint(n, ==, 3);
	}
}

static void
test_not_there(Fixture *fx, gconstpointer data)
{
	static const gchar *const ids[] = { "no-such", "..%2f..%2fetc%2fpasswd", "%00", "a%20b", "TEST-PLAIN",
		"%3Cscript%3E", "x%27%3B--" };
	guint i;

	for (i = 0; i < G_N_ELEMENTS(ids); i++) {
		g_autofree gchar *show = g_strdup_printf("/admin/plugins/%s", ids[i]);
		g_autofree gchar *act = g_strdup_printf("/admin/plugins/%s/enable", ids[i]);
		g_autofree gchar *of = g_strdup_printf("/plugins/%s", ids[i]);
		AxisTestReply reply = axis_test_web_request(fx->session, fx->port, "GET", show, fx->admin, NULL, NULL);

		g_assert_cmpuint(reply.status, >=, 400);
		g_assert_cmpuint(reply.status, <, 500);
		g_assert_null(strstr(reply.body, "<script>x"));
		axis_test_reply_clear(&reply);
		reply = axis_test_web_request(fx->session, fx->port, "GET", of, fx->admin, NULL, NULL);
		g_assert_cmpuint(reply.status, >=, 400);
		g_assert_cmpuint(reply.status, <, 500);
		axis_test_reply_clear(&reply);
		g_assert_cmpuint(post(fx, act, "sha256=x"), >=, 400);
	}
	g_assert_cmpuint(post(fx, "/admin/plugin-holds/0x1/release", ""), ==, 404);
	g_assert_cmpuint(post(fx, "/admin/plugin-holds/99999999999999999999999/release", ""), ==, 404);
	g_assert_cmpuint(post(fx, "/admin/plugins/" ID "/deliveries/-1", ""), ==, 404);
}

static void
test_enable(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = get(fx, fx->admin, "/admin/plugins/" ID, 200);
	g_autofree gchar *after = NULL;
	g_autoptr(AxisPluginView) view = axis_plugin_manager_get(fx->p.manager, ID);

	/* What is approved is shown, with what it means. */
	{
		g_autofree gchar *plain = axis_test_web_unbroken(before);

		g_assert_nonnull(strstr(plain, view->sha256));
	}
	axis_test_web_assert_tables(before);
	/* Not what is there: an old page. */
	(void)post(fx, "/admin/plugins/" ID "/enable", "sha256="
		"0000000000000000000000000000000000000000000000000000000000000000");
	g_assert_cmpint(axis_test_plugins_state(&fx->p, ID), ==, AXIS_PLUGIN_OFF);
	(void)post(fx, "/admin/plugins/" ID "/enable", "");
	g_assert_cmpint(axis_test_plugins_state(&fx->p, ID), ==, AXIS_PLUGIN_OFF);
	enable(fx, ID);
	g_assert_cmpint(axis_test_plugins_state(&fx->p, ID), ==, AXIS_PLUGIN_ACTIVE);
	after = get(fx, fx->admin, "/admin/plugins/" ID, 200);
	axis_test_web_assert_tables(after);
	{
		g_autofree gchar *by = axis_test_db_query(fx->p.db, "SELECT approved_by FROM plugin WHERE id = '" ID "'");

		g_assert_cmpstr(by, ==, "root");
	}
	g_assert_cmpuint(post(fx, "/admin/plugins/" ID "/disable", ""), <, 400);
	g_assert_cmpint(axis_test_plugins_state(&fx->p, ID), ==, AXIS_PLUGIN_OFF);
}

static void
test_settings(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = NULL;
	g_autofree gchar *bad = NULL;
	g_autofree gchar *token = NULL;

	enable(fx, ID);
	g_assert_cmpuint(post(fx, "/admin/plugins/" ID "/settings",
		"do=%22%27%3E%3Cscript%3Ealert(1)%3C%2Fscript%3E&lines=%3C%2Ftextarea%3E%3Cscript%3Ealert(1)%3C%2Fscript%3E&secret=" SECRET "&timeout=7&unknown=1"), <, 400);
	page = get(fx, fx->admin, "/admin/plugins/" ID, 200);
	assert_unmarked(page);
	/* A secret goes in and does not come out, anywhere. */
	g_assert_null(strstr(page, SECRET));
	{
		g_autofree gchar *list = get(fx, fx->admin, "/admin/plugins", 200);
		g_autofree gchar *said = axis_test_db_query(fx->p.db,
			"SELECT coalesce(string_agg(e::text, ' '), '') FROM plugin_event e");
		g_autofree gchar *runs = axis_test_db_query(fx->p.db, "SELECT coalesce(string_agg(r::text, ' '), '') FROM plugin_run r");

		g_assert_null(strstr(list, SECRET));
		g_assert_null(strstr(said, SECRET));
		g_assert_null(strstr(runs, SECRET));
	}
	/* Saved again with the box left empty, it stays. */
	g_assert_cmpuint(post(fx, "/admin/plugins/" ID "/settings", "secret=&timeout=8"), <, 400);
	{
		g_autofree gchar *kept = axis_test_db_query(fx->p.db, "SELECT settings->>'secret' || ' ' || (settings->>'timeout')"
			" FROM plugin WHERE id = '" ID "'");

		g_assert_cmpstr(kept, ==, SECRET " 8");
	}
	token = axis_test_web_csrf_token(page);
	(void)post_with(fx, fx->admin, "/admin/plugins/" ID "/settings", "timeout=9999&secret=other-" SECRET, token, &bad);
	g_assert_null(strstr(bad, SECRET));
	{
		g_autofree gchar *kept = axis_test_db_query(fx->p.db, "SELECT settings->>'timeout' FROM plugin WHERE id = '" ID "'");

		g_assert_cmpstr(kept, ==, "8");
	}
	g_assert_cmpuint(post(fx, "/admin/plugins/" ID "/clear", "key=secret"), <, 400);
	{
		g_autofree gchar *kept = axis_test_db_query(fx->p.db, "SELECT coalesce(settings->>'secret', '') FROM plugin"
			" WHERE id = '" ID "'");

		g_assert_cmpstr(kept, ==, "");
	}
}

/* A plugin whose every text is markup. */
static void
test_escaping(Fixture *fx, gconstpointer data)
{
	static const gchar *const paths[] = { "/admin/plugins", "/admin/plugins/test-markup", "/", "/plugins/test-markup" };
	guint i;

	enable(fx, "test-markup");
	axis_test_plugins_set(&fx->p, "test-markup", "do", "blocks");
	for (i = 0; i < G_N_ELEMENTS(paths); i++) {
		AxisTestReply reply = axis_test_web_request(fx->session, fx->port, "GET", paths[i], fx->admin, NULL, NULL);

		g_assert_cmpuint(reply.status, ==, 200);
		assert_unmarked(reply.body);
		g_assert_true(g_utf8_validate(reply.body, -1, NULL));
		axis_test_reply_clear(&reply);
	}
}

/* A plugin changes nothing of what a browser is told a page may do. */
static void
test_csp(Fixture *fx, gconstpointer data)
{
	AxisTestReply before = axis_test_web_request(fx->session, fx->port, "GET", "/", fx->admin, NULL, NULL);
	g_autofree gchar *csp = g_strdup(axis_test_reply_header(&before, "Content-Security-Policy"));
	AxisTestReply after;

	axis_test_reply_clear(&before);
	g_assert_nonnull(csp);
	enable(fx, ID);
	axis_test_plugins_set(&fx->p, ID, "do", "blocks");
	after = axis_test_web_request(fx->session, fx->port, "GET", "/plugins/" ID, fx->user, NULL, NULL);
	g_assert_cmpuint(after.status, ==, 200);
	g_assert_cmpstr(axis_test_reply_header(&after, "Content-Security-Policy"), ==, csp);
	g_assert_null(strstr(after.body, "style=\""));
	assert_unmarked(after.body);
	axis_test_reply_clear(&after);
}

/* Broken in each way, the pages are there, and say what to do. */
static void
test_broken(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisPluginView) view = axis_plugin_manager_get(fx->p.manager, "test-ctor-crash");
	g_autofree gchar *form = g_strdup_printf("sha256=%s", view->sha256);
	g_autofree gchar *page = NULL;

	(void)post(fx, "/admin/plugins/test-ctor-crash/enable", form);
	g_assert_cmpint(axis_test_plugins_state(&fx->p, "test-ctor-crash"), !=, AXIS_PLUGIN_ACTIVE);
	g_free(get(fx, fx->admin, "/admin/plugins/test-ctor-crash", 200));
	enable(fx, ID);
	axis_test_plugins_set(&fx->p, ID, "do", "segv");
	/* A fault while a page is drawn: the page is drawn without it. */
	g_free(get(fx, fx->admin, "/", 200));
	g_free(get(fx, fx->admin, "/plugins/" ID, 404));
	g_assert_cmpint(axis_test_plugins_state(&fx->p, ID), ==, AXIS_PLUGIN_FAULTED);
	page = get(fx, fx->admin, "/admin/plugins/" ID, 200);
	g_assert_nonnull(strstr(page, "/admin/plugins/" ID "/retry"));
	axis_test_plugins_set(&fx->p, ID, "do", "");
	g_assert_cmpuint(post(fx, "/admin/plugins/" ID "/retry", ""), <, 400);
	g_assert_cmpint(axis_test_plugins_state(&fx->p, ID), ==, AXIS_PLUGIN_ACTIVE);
	/* Its file changes: it goes on until the next look, and is then off
	 * until it is approved again. */
	axis_test_plugins_write(&fx->p, ID ".so", "not a plugin any more", 0644);
	g_assert_cmpuint(post(fx, "/admin/plugins/rescan", ""), <, 400);
	g_free(get(fx, fx->admin, "/admin/plugins/" ID, 200));
}

static void
test_hold(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = NULL;
	g_autofree gchar *id = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *reason = NULL;
	AxisPluginGuard guard;

	enable(fx, ID);
	axis_test_plugins_set(&fx->p, ID, "do", "segv");
	guard = axis_plugin_guard("purge.before", "recycle:1", "Films/<b>The Lantern Keepers</b>.mkv", &reason, "file_path", "/x", NULL);
	g_assert_cmpint(guard, ==, AXIS_PLUGIN_GUARD_HELD);
	page = get(fx, fx->admin, "/admin/plugins", 200);
	{
		g_autofree gchar *plain = axis_test_web_unbroken(page);

		g_assert_nonnull(strstr(plain, "The Lantern Keepers"));
		g_assert_null(strstr(plain, "<b>The Lantern"));
	}
	id = axis_test_db_query(fx->p.db, "SELECT id FROM plugin_hold");
	path = g_strdup_printf("/admin/plugin-holds/%s/release", id);
	g_assert_cmpuint(post(fx, path, ""), <, 400);
	{
		g_autofree gchar *by = axis_test_db_query(fx->p.db, "SELECT released_by FROM plugin_hold");

		g_assert_cmpstr(by, ==, "root");
	}
}

/* What waits or does not work is under the bell, for administrators. */
static void
test_attention(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *reason = NULL;
	g_autofree gchar *page = NULL;

	enable(fx, ID);
	axis_test_web_read_attention(fx->web);
	page = get(fx, fx->admin, "/attention", 200);
	g_assert_null(strstr(page, "does not run"));
	axis_test_plugins_set(&fx->p, ID, "do", "segv");
	(void)axis_plugin_guard("purge.before", "recycle:1", "x", &reason, "file_path", "/x", NULL);
	axis_test_db_exec(fx->p.db, "WITH e AS (INSERT INTO plugin_event (event, entity, fields) VALUES ('download.finished',"
		" 'download:1', '{}') RETURNING id) INSERT INTO plugin_delivery (plugin_id, event_id, entity, state, finished_at)"
		" SELECT '" ID "', id, 'download:1', 'parked', now() FROM e");
	axis_test_web_read_attention(fx->web);
	g_free(page);
	page = get(fx, fx->admin, "/attention", 200);
	g_assert_nonnull(strstr(page, "1 plugin that is switched on does not run."));
	g_assert_nonnull(strstr(page, "1 action is held, because a plugin that has a say in it could not answer."));
	g_assert_nonnull(strstr(page, "1 event could not be delivered to a plugin."));
	g_assert_nonnull(strstr(page, "Open Plugins"));
	/* (Switched off, it is nobody's business.) */
	g_assert_cmpuint(post(fx, "/admin/plugins/" ID "/disable", ""), <, 400);
	axis_test_web_read_attention(fx->web);
	g_free(page);
	page = get(fx, fx->admin, "/attention", 200);
	g_assert_null(strstr(page, "does not run"));
}

/* A folder that cannot be trusted is not read, and the page says why. */
static void
test_folder(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = get(fx, fx->admin, "/admin/plugins", 200);
	g_autofree gchar *during = NULL;
	g_autofree gchar *after = NULL;

	g_assert_null(strstr(before, "was not read"));
	g_assert_cmpint(g_chmod(fx->p.dir, 0777), ==, 0);
	g_assert_cmpuint(post(fx, "/admin/plugins/rescan", ""), <, 400);
	during = get(fx, fx->admin, "/admin/plugins", 200);
	g_assert_nonnull(strstr(during, "The plugin folder was not read"));
	g_assert_cmpint(g_chmod(fx->p.dir, 0755), ==, 0);
	g_assert_cmpuint(post(fx, "/admin/plugins/rescan", ""), <, 400);
	after = get(fx, fx->admin, "/admin/plugins", 200);
	g_assert_null(strstr(after, "was not read"));
}

/* Plugins are off: the page says how they are turned on, and no more. */
static void
test_off(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = get(fx, fx->admin, "/admin/plugins", 200);

	g_assert_nonnull(strstr(page, "AXIS_PLUGINS_ENABLED"));
	g_free(get(fx, fx->admin, "/admin/plugins/" ID, 404));
	g_free(get(fx, fx->admin, "/plugins/" ID, 404));
	g_assert_cmpuint(post(fx, "/admin/plugins/" ID "/enable", "sha256=x"), >=, 400);
	g_free(get(fx, fx->admin, "/", 200));
}

/* ── What the review found ──────────────────────────────────────── */

typedef struct
{
	const gchar *cookie;
	const gchar *path;
	guint16      port;
	guint        status;
	gint        *done;
} Asker;

static gpointer
ask_thread(gpointer data)
{
	Asker *asker = data;
	g_autoptr(GMainContext) context = g_main_context_new();
	g_autoptr(SoupSession) session = NULL;
	g_autoptr(SoupMessage) message = NULL;
	g_autoptr(GBytes) body = NULL;
	g_autofree gchar *url = g_strdup_printf("http://127.0.0.1:%u%s", asker->port, asker->path);

	g_main_context_push_thread_default(context);
	session = soup_session_new();
	message = soup_message_new("GET", url);
	soup_message_headers_append(soup_message_get_request_headers(message), "Cookie", asker->cookie);
	body = soup_session_send_and_read(session, message, NULL, NULL);
	asker->status = soup_message_get_status(message);
	g_main_context_pop_thread_default(context);
	g_atomic_int_inc(asker->done);
	return NULL;
}

/* Somebody who is no administrator, asking for a plugin's page again and
 * again, does not keep the administrator from the pages that stop it. */
static void
test_not_locked_out(Fixture *fx, gconstpointer data)
{
	Asker askers[16];
	GThread *threads[16];
	gint done = 0;
	guint i;
	guint refused = 0;

	enable(fx, ID);
	axis_test_plugins_set(&fx->p, ID, "do", "slow-ok");
	for (i = 0; i < G_N_ELEMENTS(askers); i++) {
		askers[i].cookie = fx->user;
		askers[i].path = "/plugins/" ID;
		askers[i].port = fx->port;
		askers[i].status = 0;
		askers[i].done = &done;
		threads[i] = g_thread_new("ask", ask_thread, &askers[i]);
	}
	for (i = 0; i < 300 && fx->p.manager != NULL && g_atomic_int_get(&done) < 10; i++) {
		g_main_context_iteration(NULL, FALSE);
		g_usleep(1000);
	}
	g_free(get(fx, fx->admin, "/admin/plugins", 200));
	g_assert_cmpuint(post(fx, "/admin/plugins/" ID "/disable", ""), <, 400);
	while (g_atomic_int_get(&done) < (gint)G_N_ELEMENTS(askers))
		g_main_context_iteration(NULL, FALSE);
	for (i = 0; i < G_N_ELEMENTS(askers); i++) {
		g_thread_join(threads[i]);
		refused += askers[i].status == 503;
	}
	/* It was crowded, or the test shows nothing. */
	g_assert_cmpuint(refused, >, 0);
}

/* A changed file's page says that what it shows is the file approved before:
 * the new one's code has not run. */
static void
test_changed_says_old(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = NULL;
	g_autofree gchar *from = g_strdup_printf("%s/test-second.so", AXIS_TEST_PLUGINS);
	g_autofree gchar *to = g_build_filename(fx->p.dir, ID ".so", NULL);
	g_autofree gchar *bytes = NULL;
	gsize length = 0;

	enable(fx, ID);
	g_assert_true(g_file_get_contents(from, &bytes, &length, NULL));
	g_assert_true(g_file_set_contents(to, bytes, (gssize)length, NULL));
	axis_plugin_manager_rescan(fx->p.manager);
	page = get(fx, fx->admin, "/admin/plugins/" ID, 200);
	g_assert_nonnull(strstr(page, "those of the file approved before"));
	g_assert_nonnull(strstr(page, "Approve the changed file"));
}

/* A plugin's page has what that plugin shows, and asks no other. */
static void
test_own_page(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = NULL;

	enable(fx, ID);
	axis_test_plugins_set(&fx->p, ID, "do", "blocks");
	page = get(fx, fx->user, "/plugins/" ID, 200);
	g_assert_nonnull(strstr(page, "Test " ID));
	g_free(get(fx, fx->user, "/plugins/anything", 404));
	axis_test_plugins_put(&fx->p, "test-second");
	axis_plugin_manager_rescan(fx->p.manager);
	enable(fx, "test-second");
	g_free(get(fx, fx->user, "/plugins/test-second", 404));
}

/* What stands in an address is not written into the log as it stands. */
static void
test_audit(Fixture *fx, gconstpointer data)
{
	(void)post(fx, "/admin/plugins/zz%0Aaudit:%20plugin%20enabled:%20plugin=evil%20by=root/retry", "");
	(void)post(fx, "/admin/plugins/x%20by=evil/retry", "");
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "*evil*"), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MASK, "audit: plugin*plugin=- *"), >=, 1);
}

/* A form that does not have a setting says nothing of it. */
static void
test_stale_form(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisPluginView) view = NULL;
	guint i;

	enable(fx, ID);
	axis_test_plugins_set(&fx->p, ID, "events", "download.finished\n");
	g_assert_cmpuint(post(fx, "/admin/plugins/" ID "/settings", "timeout=8"), <, 400);
	view = axis_plugin_manager_get(fx->p.manager, ID);
	for (i = 0; i < view->n_settings; i++) {
		if (strcmp(view->settings[i].key, "events") == 0)
			g_assert_cmpstr(view->values[i], ==, "download.finished\n");
	}
	axis_plugin_view_free(g_steal_pointer(&view));
	/* One that has it, with nothing ticked, empties it. */
	g_assert_cmpuint(post(fx, "/admin/plugins/" ID "/settings", "events%3Ashown=yes"), <, 400);
	view = axis_plugin_manager_get(fx->p.manager, ID);
	for (i = 0; i < view->n_settings; i++) {
		if (strcmp(view->settings[i].key, "events") == 0)
			g_assert_cmpstr(view->values[i], ==, "");
	}
}

/* The text of the page's notice of @kind ("ok" or "error"), or "" when it
 * has none. */
static gchar *
notice_of(const gchar *page, const gchar *kind)
{
	g_autofree gchar *class = g_strdup_printf("class=\"notice notice-%s\"", kind);
	const gchar *at = strstr(page, class);
	const gchar *begin;
	const gchar *end;

	if (at == NULL)
		return g_strdup("");
	begin = strchr(at, '>') + 1;
	end = strstr(begin, "</p>");
	g_assert_nonnull(end);
	return g_strndup(begin, (gsize)(end - begin));
}

/* A test event that the plugin did not take is told as a problem, in the
 * plugin's words, and one that it took as a success. */
static void
test_test_refused(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = get(fx, fx->admin, "/admin/plugins", 200);
	g_autofree gchar *token = axis_test_web_csrf_token(page);
	g_autofree gchar *body = NULL;
	g_autofree gchar *ok = NULL;
	g_autofree gchar *error = NULL;

	enable(fx, ID);
	axis_test_plugins_set(&fx->p, ID, "do-event", "retry");
	g_assert_cmpuint(post_with(fx, fx->admin, "/admin/plugins/" ID "/test", "event=download.finished", token, &body), ==,
		200);
	ok = notice_of(body, "ok");
	error = notice_of(body, "error");
	g_assert_cmpstr(error, ==, "Not now.");
	g_assert_cmpstr(ok, ==, "");
	g_clear_pointer(&body, g_free);
	g_clear_pointer(&ok, g_free);
	g_clear_pointer(&error, g_free);
	axis_test_plugins_set(&fx->p, ID, "do-event", "slow");
	g_assert_cmpuint(post_with(fx, fx->admin, "/admin/plugins/" ID "/test", "event=download.finished", token, &body), ==,
		200);
	ok = notice_of(body, "ok");
	error = notice_of(body, "error");
	g_assert_cmpstr(ok, ==, "The plugin took the event.");
	g_assert_cmpstr(error, ==, "");
}

/* A test that takes long, and a stop: the stop does not wait for it. */
static void
test_stop_is_short(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = get(fx, fx->admin, "/admin/plugins", 200);
	g_autofree gchar *token = axis_test_web_csrf_token(page);
	g_autoptr(SoupMessage) message = NULL;
	g_autoptr(GBytes) body = g_bytes_new_static("event=download.finished", 23);
	g_autofree gchar *url = g_strdup_printf("http://127.0.0.1:%u/admin/plugins/" ID "/test", fx->port);
	gint64 start;
	guint i;

	enable(fx, ID);
	axis_test_plugins_set(&fx->p, ID, "do", "late-segv");
	message = soup_message_new("POST", url);
	soup_message_headers_append(soup_message_get_request_headers(message), "Cookie", fx->admin);
	soup_message_headers_append(soup_message_get_request_headers(message), "X-CSRF-Token", token);
	soup_message_set_request_body_from_bytes(message, "application/x-www-form-urlencoded", body);
	soup_session_send_and_read_async(fx->session, message, G_PRIORITY_DEFAULT, NULL, NULL, NULL);
	for (i = 0; i < 500; i++) {
		g_main_context_iteration(NULL, FALSE);
		g_usleep(1000);
	}
	start = g_get_monotonic_time();
	g_assert_false(axis_web_plugins_stop(fx->ui));
	g_assert_cmpint(g_get_monotonic_time() - start, <, 7 * G_USEC_PER_SEC);
	/* (What was left is waited for here, so that the fixture can end.) */
	g_usleep(5 * G_USEC_PER_SEC);
	for (i = 0; i < 1000; i++)
		g_main_context_iteration(NULL, FALSE);
}

#define ADD(path, data, func) AXIS_TEST_ADD_DB_CASE("/web-plugins/" path, Fixture, data, func)

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	ADD("access", NULL, test_access);
	ADD("no-code", NULL, test_no_code);
	ADD("not-there", NULL, test_not_there);
	ADD("enable", NULL, test_enable);
	ADD("settings", NULL, test_settings);
	ADD("escaping", NULL, test_escaping);
	ADD("csp", NULL, test_csp);
	ADD("broken", NULL, test_broken);
	ADD("hold", NULL, test_hold);
	ADD("attention", NULL, test_attention);
	ADD("folder", NULL, test_folder);
	ADD("off", "off", test_off);
	ADD("review/not-locked-out", NULL, test_not_locked_out);
	ADD("review/changed-says-old", NULL, test_changed_says_old);
	ADD("review/own-page", NULL, test_own_page);
	ADD("review/audit", NULL, test_audit);
	ADD("review/stale-form", NULL, test_stale_form);
	ADD("review/stop-is-short", NULL, test_stop_is_short);
	ADD("review/test-refused", NULL, test_test_refused);
	return g_test_run();
}
