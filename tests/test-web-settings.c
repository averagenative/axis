/*
 * test-web-settings.c - the Settings and Modules pages
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Each test makes its own database, migrates it and runs the real shell,
 * the real Settings and Modules pages and a module registry with a few
 * test modules (one required, one that is switched on and off, one that
 * depends on it) on an ephemeral loopback port.  Sessions are opened in an
 * auth without a database.  Secrets are searched for in every page body and
 * in everything logged.
 */

#include <glib.h>
#include <htmx-glib.h>
#include <libsoup/soup.h>
#include <string.h>

#include "axis-test-db.h"
#include "axis-test-jobs.h"
#include "axis-test-relay.h"
#include "axis-test-web.h"
#include "core/axis-error.h"
#include "core/axis-module.h"
#include "core/axis-module-state.h"
#include "core/axis-outbound.h"
#include "core/axis-region.h"
#include "core/axis-settings.h"
#include "web/axis-session-store.h"
#include "web/axis-web.h"
#include "web/axis-web-auth.h"
#include "core/axis-log.h"
#include "db/axis-db-conn.h"
#include "db/axis-db-schema.h"
#include "web/axis-web-database.h"
#include "web/axis-web-schema.h"
#include "web/axis-web-settings.h"
#include "web/axis-web-theme.h"

#define SECRET "s3cr3t-provider-key-90210"

static const gchar *const qualities[] = { "sd", "hd", "uhd", NULL };
static const gchar *const scan_modes[] = { "fast", "slow", NULL };

static const AxisSettingInfo tv_settings[] = {
	{ "tv.title", AXIS_SETTING_STRING, "Display title", "Shown at the top of the TV pages.",
	  0, "My TV", 1, 40, 0, 0, NULL },
	{ "tv.api_key", AXIS_SETTING_STRING, "Provider API key", "Used to talk to the metadata provider.",
	  AXIS_SETTING_SECRET, NULL, 0, 64, 0, 0, NULL },
	{ "tv.retention", AXIS_SETTING_DURATION, "Retention", "How long finished downloads are kept.",
	  0, "7d", 3600, 365 * 86400, 0, 0, NULL },
	{ "tv.max_size", AXIS_SETTING_BYTE_SIZE, "Largest download", NULL,
	  0, "10GiB", 1 << 20, G_GINT64_CONSTANT(1) << 40, 0, 0, NULL },
	{ "tv.languages", AXIS_SETTING_STRING_LIST, "Languages", "One language code per line.",
	  0, NULL, 0, 5, 0, 0, NULL },
	{ "tv.dubs", AXIS_SETTING_STRING_LIST, "Dub languages", "Chosen by name.",
	  AXIS_SETTING_LANGUAGES, NULL, 0, 5, 0, 0, NULL },
	{ "tv.quality", AXIS_SETTING_CHOICE, "Quality", NULL, 0, "hd", 0, 0, 0, 0, qualities },
	{ "tv.strict", AXIS_SETTING_BOOLEAN, "Strict matching", NULL, AXIS_SETTING_DEPLOYMENT, "false", 0, 0, 0, 0,
	  NULL },
	{ "tv.ratio", AXIS_SETTING_DECIMAL, "Minimum ratio", NULL, 0, "0.5", 0, 0, 0.0, 1.0, NULL },
	{ "tv.threads", AXIS_SETTING_INTEGER, "Scan threads", NULL, 0, "2", 1, 16, 0, 0, NULL },
	{ "tv.mode", AXIS_SETTING_CHOICE, "Scan mode", "How the library is scanned.",
	  AXIS_SETTING_RESTART, "fast", 0, 0, 0, 0, scan_modes },
	{ NULL, 0, NULL, NULL, 0, NULL, 0, 0, 0, 0, NULL }
};

static const AxisSettingInfo subs_settings[] = {
	{ "subs.language", AXIS_SETTING_STRING, "Subtitle language", NULL, 0, "en", 1, 8, 0, 0, NULL },
	{ NULL, 0, NULL, NULL, 0, NULL, 0, 0, 0, 0, NULL }
};

static const AxisNavEntry tv_nav[] = {
	{ "TVShows", "/tv", 60, 0, FALSE, AXIS_NAV_SYSTEM_GENERAL, 0 },
	{ NULL, NULL, 0, 0, FALSE, NULL, 0 }
};
static const AxisNavEntry subs_nav[] = {
	{ "Subtitles", "/subs", 61, 0, FALSE, AXIS_NAV_SYSTEM_GENERAL, 0 },
	{ NULL, NULL, 0, 0, FALSE, NULL, 0 }
};
static const gchar *const subs_needs[] = { "tv", NULL };

typedef struct
{
	AxisTestDb         *db;
	AxisDbPool         *pool;
	AxisSettings       *settings;
	AxisWebSettings    *web_settings;
	AxisModuleRegistry *registry;
	HtmxServer         *server;
	AxisWebAuth        *auth;
	AxisWeb            *web;
	SoupSession        *session;
	GString            *events;	/* module hooks */
	guint16             port;
	gchar              *admin;
	gchar              *viewer;
	AxisTestRelay      *relay;	/* a test's way to the database, when it has one */
	AxisDbPool         *relayed;	/* a pool through @relay */
} Fixture;

static gboolean
module_start(gpointer user_data, GError **error)
{
	Fixture *fx = user_data;

	g_string_append(fx->events, "start;");
	return TRUE;
}

static void
module_stop(gpointer user_data)
{
	Fixture *fx = user_data;

	g_string_append(fx->events, "stop;");
}

static HtmxResponse *
handle_tv(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	g_autoptr(HtmxP) text = htmx_p_new();

	htmx_node_set_text_content(HTMX_NODE(text), "the tv page");
	return axis_web_page_respond(request, "TV", HTMX_NODE(text));
}

static void
tv_routes(AxisWeb *web, gpointer user_data)
{
	axis_web_get(web, "/tv", handle_tv, user_data);
}

static void
subs_routes(AxisWeb *web, gpointer user_data)
{
	axis_web_get(web, "/subs", handle_tv, user_data);
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisModuleInfo base;
	AxisModuleInfo tv;
	AxisModuleInfo subs;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	axis_session_store_set_idle_seconds(30 * 24 * 3600);
	axis_web_theme_set_default(NULL);
	axis_log_set_configured_level(AXIS_LOG_LEVEL_INFO);
	axis_log_set_level(AXIS_LOG_LEVEL_INFO);

	fx->db = axis_test_db_new();
	if (fx->db == NULL)
		return;
	fx->pool = axis_test_jobs_pool(fx->db, 8);
	fx->events = g_string_new(NULL);

	fx->settings = axis_settings_new();
	fx->web_settings = axis_web_settings_new(fx->settings, fx->pool);

	memset(&base, 0, sizeof(base));
	base.id = "base";
	base.name = "Base";
	base.description = "The part that cannot be switched off.";
	base.flags = AXIS_MODULE_REQUIRED;
	memset(&tv, 0, sizeof(tv));
	tv.id = "tv";
	tv.name = "TV shows";
	tv.description = "Follows series.";
	tv.start = module_start;
	tv.stop = module_stop;
	tv.register_routes = tv_routes;
	tv.nav_entries = tv_nav;
	tv.settings = tv_settings;
	memset(&subs, 0, sizeof(subs));
	subs.id = "subs";
	subs.name = "Subtitles";
	subs.description = "Fetches subtitles for TV shows.";
	subs.register_routes = subs_routes;
	subs.nav_entries = subs_nav;
	subs.settings = subs_settings;
	subs.depends_on = subs_needs;

	fx->registry = axis_module_registry_new();
	/* Region and language first, as the daemon has it, with the fake TV's
	 * languages following it (add-region-rule; test_follow() unregisters). */
	if (g_strcmp0(data, "region") == 0) {
		g_assert_true(axis_module_registry_register(fx->registry, axis_region_get_module(), NULL, &error));
		axis_settings_follow_register("tv.languages", axis_region_follow_languages, AXIS_REGION_SOURCE);
	}
	g_assert_true(axis_module_registry_register(fx->registry, &base, fx, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_settings_get_module(),
		fx->web_settings, &error));
	g_assert_true(axis_module_registry_register(fx->registry, &tv, fx, &error));
	g_assert_true(axis_module_registry_register(fx->registry, &subs, fx, &error));
	g_assert_no_error(error);

	g_assert_true(axis_settings_add_modules(fx->settings, fx->registry, &error));
	g_assert_true(axis_settings_load(fx->settings, fx->pool, &error));
	g_assert_true(axis_module_state_load(fx->registry, fx->pool, &error));
	g_assert_no_error(error);
	axis_web_settings_sync(fx->web_settings);

	fx->server = htmx_server_new();
	g_assert_true(htmx_server_listen_on(fx->server, "127.0.0.1", 0, &error));
	fx->auth = axis_web_auth_new(NULL, "", AXIS_SECURE_COOKIES_AUTO, &error);
	g_assert_no_error(error);
	fx->web = axis_web_new(fx->server, fx->registry, fx->auth);
	g_assert_true(htmx_server_start(fx->server, &error));
	g_assert_no_error(error);
	g_assert_true(axis_module_registry_start_all(fx->registry, &error));
	g_assert_no_error(error);

	fx->admin = axis_web_auth_open_test_session(fx->auth, "root", AXIS_USER_ROLE_ADMIN);
	fx->viewer = axis_web_auth_open_test_session(fx->auth, "viewer", AXIS_USER_ROLE_USER);
	fx->port = axis_test_web_port(fx->server);
	fx->session = soup_session_new_with_options("timeout", 20, "idle-timeout", 20, NULL);
	g_string_truncate(fx->events, 0);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	axis_log_set_configured_level(AXIS_LOG_LEVEL_INFO);
	axis_log_set_level(AXIS_LOG_LEVEL_INFO);
	axis_session_store_set_idle_seconds(30 * 24 * 3600);
	axis_web_theme_set_default(NULL);
	if (fx->db == NULL) {
		axis_test_log_reset();
		return;
	}

	g_object_unref(fx->session);
	htmx_server_stop(fx->server);
	axis_web_settings_stop(fx->web_settings);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_web_free(fx->web);
	if (fx->relayed != NULL)
		axis_db_pool_free(fx->relayed);
	if (fx->relay != NULL)
		axis_test_relay_free(fx->relay);
	axis_web_settings_free(fx->web_settings);
	axis_web_auth_free(fx->auth);
	g_object_unref(fx->server);
	axis_module_registry_free(fx->registry);
	axis_settings_unref(fx->settings);
	axis_db_pool_free(fx->pool);
	axis_test_db_free(fx->db);
	g_string_free(fx->events, TRUE);
	g_free(fx->admin);
	g_free(fx->viewer);
	axis_test_log_reset();
}

#define SKIP_WITHOUT_DB(fx) do { if ((fx)->db == NULL) return; } while (0)

/* ── Helpers ────────────────────────────────────────────────────── */

static AxisTestReply
get_as(Fixture *fx, const gchar *cookie, const gchar *path)
{
	return axis_test_web_request(fx->session, fx->port, "GET", path, cookie, NULL, NULL);
}

/* The CSRF token a page of this session carries. */
static gchar *
csrf_for(Fixture *fx, const gchar *cookie)
{
	AxisTestReply page = get_as(fx, cookie, "/");
	gchar *token = axis_test_web_csrf_token(page.body);

	g_assert_nonnull(token);
	axis_test_reply_clear(&page);

	return token;
}

/* "name=value&..." from name and value pairs ended by NULL, values escaped. */
static gchar *
form_of(const gchar *first, ...)
{
	GString *form = g_string_new(NULL);
	const gchar *name = first;
	va_list ap;

	va_start(ap, first);
	while (name != NULL) {
		const gchar *value = va_arg(ap, const gchar *);
		g_autofree gchar *escaped = g_uri_escape_string(value, NULL, FALSE);

		g_string_append_printf(form, "%s%s=%s", form->len > 0 ? "&" : "", name, escaped);
		name = va_arg(ap, const gchar *);
	}
	va_end(ap);

	return g_string_free(form, FALSE);
}

static AxisTestReply
post_as(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *path,
	const gchar *csrf,
	const gchar *form
){
	const gchar *extra[4];
	guint n = 0;

	if (csrf != NULL) {
		extra[n++] = "X-CSRF-Token";
		extra[n++] = csrf;
	}
	extra[n] = NULL;

	return axis_test_web_request(fx->session, fx->port, "POST", path, cookie, extra, form);
}

static void
assert_contains(const gchar *haystack, const gchar *needle)
{
	if (strstr(haystack, needle) == NULL)
		g_error("expected to find '%s' in:\n%s", needle, haystack);
}

static void
assert_lacks(const gchar *haystack, const gchar *needle)
{
	if (strstr(haystack, needle) != NULL)
		g_error("did not expect '%s' in:\n%s", needle, haystack);
}

/* How many recorded log messages, at any level, contain @text. */
static guint
log_mentions(const gchar *text)
{
	g_autofree gchar *pattern = g_strdup_printf("*%s*", text);
	static const GLogLevelFlags levels[] = {
		G_LOG_LEVEL_DEBUG, G_LOG_LEVEL_INFO, G_LOG_LEVEL_MESSAGE, G_LOG_LEVEL_WARNING,
		G_LOG_LEVEL_CRITICAL, G_LOG_LEVEL_ERROR
	};
	guint count = 0;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(levels); i++)
		count += axis_test_log_count(levels[i], pattern);

	return count;
}

/* The address and word, then (as the pages come back to a place) the place. */
static void
assert_redirect(AxisTestReply *reply, const gchar *location)
{
	const gchar *got = axis_test_reply_header(reply, "Location");

	g_assert_cmpuint(reply->status, ==, 303);
	g_assert_nonnull(got);
	g_assert_true(g_str_has_prefix(got, location));
	g_assert_true(got[strlen(location)] == '\0' || g_str_has_prefix(got + strlen(location), "&at="));
}

/* The answer of a form that stays on its page: it names the place in "at"
 * and ends "#place", and that page shows the notice inside the element. */
static void
assert_place(
	Fixture       *fx,
	AxisTestReply *reply,
	const gchar   *place
){
	const gchar *location = axis_test_reply_header(reply, "Location");
	g_autofree gchar *at = g_strdup_printf("at=%s", place);
	g_autofree gchar *id = g_strdup_printf("id=\"%s\"", place);
	g_autofree gchar *tail = g_strdup_printf("#%s", place);
	g_autofree gchar *path = NULL;
	const gchar *element;
	const gchar *notice;
	AxisTestReply page;

	g_assert_cmpuint(reply->status, ==, 303);
	g_assert_nonnull(location);
	g_assert_nonnull(strstr(location, at));
	g_assert_true(g_str_has_suffix(location, tail));
	path = g_strndup(location, strrchr(location, '#') - location);
	page = get_as(fx, fx->admin, path);
	g_assert_cmpuint(page.status, ==, 200);
	element = strstr(page.body, id);
	notice = strstr(page.body, "notice-here");
	g_assert_nonnull(element);
	g_assert_nonnull(notice);
	g_assert_true(element < notice);
	axis_test_reply_clear(&page);
	axis_test_reply_clear(reply);
}

static void
assert_no_inline_code(const gchar *html)
{
	assert_lacks(html, "style=\"");
	assert_lacks(html, "<style");
	assert_lacks(html, "onclick");
	assert_lacks(html, "javascript:");
}

static gchar *
count_of_settings(Fixture *fx)
{
	return axis_test_db_query(fx->db, "SELECT count(*) FROM setting");
}

/* ── Settings page ──────────────────────────────────────────────── */

/* Spec: Settings page; Default when unset */
static void
test_page_lists_declared_settings(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	reply = get_as(fx, fx->admin, "/admin/settings");
	g_assert_cmpuint(reply.status, ==, 200);

	/* Grouped by module: a form and heading each, in registration order. */
	assert_contains(reply.body, "action=\"/admin/settings/web\"");
	assert_contains(reply.body, "action=\"/admin/settings/tv\"");
	assert_contains(reply.body, "action=\"/admin/settings/subs\"");
	assert_lacks(reply.body, "action=\"/admin/settings/base\"");
	g_assert_true(strstr(reply.body, "/admin/settings/web\"") < strstr(reply.body, "/admin/settings/tv\""));

	/* Label, help, a control named for the key, and the value in use. */
	assert_contains(reply.body, "Retention");
	assert_contains(reply.body, "How long finished downloads are kept.");
	assert_contains(reply.body, "name=\"tv.retention\"");
	assert_contains(reply.body, "value=\"7d\"");
	assert_contains(reply.body, "Default: 7d.");
	assert_contains(reply.body, "name=\"tv.max_size\"");
	assert_contains(reply.body, "value=\"10GiB\"");
	assert_contains(reply.body, "name=\"web.session_idle\"");
	assert_contains(reply.body, "value=\"30d\"");
	assert_contains(reply.body, "name=\"subs.language\"");
	assert_contains(reply.body, "value=\"en\"");

	/* Controls fit the types. */
	assert_contains(reply.body, "<select");
	assert_contains(reply.body, "<option selected=\"selected\" value=\"hd\">");
	assert_contains(reply.body, "<option selected=\"selected\" value=\"false\">");
	assert_contains(reply.body, "Default: Off.");
	assert_contains(reply.body, "<textarea");
	assert_contains(reply.body, "name=\"tv.languages\"");

	/* A restart setting says so. */
	assert_contains(reply.body, "A change takes effect after a restart.");

	/* Every form carries the token, and nothing is inline. */
	assert_contains(reply.body, "name=\"_csrf\"");
	assert_no_inline_code(reply.body);
	axis_test_reply_clear(&reply);
}

static void
test_markup_in_values_is_escaped(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	g_assert_true(axis_settings_set(fx->settings, "tv.title", "\"><script>alert(1)</script>", &error));
	g_assert_true(axis_settings_set(fx->settings, "tv.languages", "</textarea><b>x</b>\n\"q\" & 'z'", &error));
	g_assert_no_error(error);

	reply = get_as(fx, fx->admin, "/admin/settings");
	g_assert_cmpuint(reply.status, ==, 200);

	/* In an attribute, the quote is what could end it, and it is escaped. */
	assert_lacks(reply.body, "\"><script>");
	assert_contains(reply.body, "value=\"&quot;>");
	/* In the text of the textarea, every angle bracket is. */
	assert_lacks(reply.body, "<b>x</b>");
	assert_lacks(reply.body, "</textarea><b>");
	assert_contains(reply.body, "&lt;/textarea&gt;&lt;b&gt;x&lt;/b&gt;");
	assert_contains(reply.body, "&quot;q&quot; &amp; &#39;z&#39;");
	assert_no_inline_code(reply.body);
	axis_test_reply_clear(&reply);
}

/* Spec: Change recorded; Change visible */
static void
test_save_settings(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *token = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *title = NULL;
	g_auto(GStrv) languages = NULL;
	g_autofree gchar *line = NULL;
	AxisTestReply reply;
	AxisTestReply page;

	SKIP_WITHOUT_DB(fx);
	token = csrf_for(fx, fx->admin);
	form = form_of("tv.title", "Evening-Special", "tv.retention", "36h", "tv.max_size", "2GiB",
		"tv.languages", "en\r\nfr\r\n", "tv.quality", "uhd", "tv.strict", "true", "tv.ratio", "0.75",
		"tv.threads", "4", NULL);

	reply = post_as(fx, fx->admin, "/admin/settings/tv", token, form);
	assert_redirect(&reply, "/admin/settings?done=saved");
	axis_test_reply_clear(&reply);

	/* Visible to the next read, and in the table. */
	title = axis_settings_get_string(fx->settings, "tv.title");
	g_assert_cmpstr(title, ==, "Evening-Special");
	g_assert_cmpint(axis_settings_get_duration(fx->settings, "tv.retention"), ==, 36 * 3600);
	g_assert_cmpint(axis_settings_get_byte_size(fx->settings, "tv.max_size"), ==, G_GINT64_CONSTANT(2) << 30);
	languages = axis_settings_get_string_list(fx->settings, "tv.languages");
	g_assert_cmpuint(g_strv_length(languages), ==, 2);
	g_assert_true(axis_settings_get_boolean(fx->settings, "tv.strict"));
	g_assert_cmpint(axis_settings_get_integer(fx->settings, "tv.threads"), ==, 4);
	g_assert_true(axis_test_wait_query(fx->db, "SELECT count(*) FROM setting", "8", 2000));

	/* The page confirms and shows the new values, as typed back. */
	page = get_as(fx, fx->admin, "/admin/settings?done=saved");
	assert_contains(page.body, "The settings have been saved.");
	assert_contains(page.body, "value=\"1d 12h\"");
	assert_contains(page.body, "value=\"2GiB\"");
	assert_contains(page.body, "value=\"Evening-Special\"");
	axis_test_reply_clear(&page);

	/* Logged: who and which key, never the value. */
	line = axis_test_log_find(G_LOG_LEVEL_MESSAGE, "*setting changed: key=tv.retention by=root*");
	g_assert_nonnull(line);
	g_assert_nonnull(strstr(line, "audit:"));
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*setting changed: key=tv.*by=root*"), ==, 8);
	g_assert_cmpuint(log_mentions("Evening-Special"), ==, 0);

	/* The same values again change nothing and log nothing more. */
	axis_test_log_reset();
	reply = post_as(fx, fx->admin, "/admin/settings/tv", token, form);
	assert_redirect(&reply, "/admin/settings?done=unchanged");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*setting changed*"), ==, 0);
}

/* Spec: Field error */
static void
test_field_errors_keep_the_other_values(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *token = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *count = NULL;
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	token = csrf_for(fx, fx->admin);
	form = form_of("tv.title", "keep-this-title", "tv.retention", "soon", "tv.threads", "99",
		"tv.quality", "uhd", "tv.languages", "de\nnl", NULL);

	reply = post_as(fx, fx->admin, "/admin/settings/tv", token, form);
	g_assert_cmpuint(reply.status, ==, 400);

	/* An error beside each refused field, saying what is wrong. */
	assert_contains(reply.body, "id=\"setting-tv-retention-error\"");
	assert_contains(reply.body, "must be a length of time");
	assert_contains(reply.body, "id=\"setting-tv-threads-error\"");
	assert_contains(reply.body, "must be at most 16");
	assert_lacks(reply.body, "id=\"setting-tv-title-error\"");
	assert_contains(reply.body, "aria-describedby=\"setting-tv-retention-help setting-tv-retention-error\"");

	/* What else was typed is still there. */
	assert_contains(reply.body, "value=\"keep-this-title\"");
	assert_contains(reply.body, "value=\"soon\"");
	assert_contains(reply.body, "<option selected=\"selected\" value=\"uhd\">");
	assert_contains(reply.body, "de\nnl");
	assert_no_inline_code(reply.body);
	axis_test_reply_clear(&reply);

	/* Nothing from the submission was stored, not even the valid values. */
	count = count_of_settings(fx);
	g_assert_cmpstr(count, ==, "0");
	g_assert_false(axis_settings_is_set(fx->settings, "tv.title"));
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*setting changed*"), ==, 0);

	/* A field of another module is not touched by this form. */
	g_free(form);
	form = form_of("subs.language", "nederlands-vlaams", NULL);
	reply = post_as(fx, fx->admin, "/admin/settings/subs", token, form);
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "id=\"setting-subs-language-error\"");
	axis_test_reply_clear(&reply);
}

/* Spec: Restart-required setting */
static void
test_restart_setting_says_so(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *token = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *mode = NULL;
	AxisTestReply reply;
	AxisTestReply page;

	SKIP_WITHOUT_DB(fx);
	token = csrf_for(fx, fx->admin);
	form = form_of("tv.mode", "slow", NULL);

	reply = post_as(fx, fx->admin, "/admin/settings/tv", token, form);
	assert_redirect(&reply, "/admin/settings?done=saved-restart");
	axis_test_reply_clear(&reply);

	page = get_as(fx, fx->admin, "/admin/settings?done=saved-restart");
	assert_contains(page.body, "takes effect after the next restart");
	assert_contains(page.body, "The stored value takes effect after the next restart.");
	assert_contains(page.body, "<option selected=\"selected\" value=\"slow\">");
	axis_test_reply_clear(&page);

	/* Still the old value in use. */
	mode = axis_settings_get_string(fx->settings, "tv.mode");
	g_assert_cmpstr(mode, ==, "fast");
}

/* A message key the page does not know shows nothing, and nothing from the
 * request is reflected. */
static void
test_messages_are_fixed_keys(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	reply = get_as(fx, fx->admin, "/admin/settings?done=%3Cscript%3Ealert(1)%3C/script%3E");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "<script>alert");
	assert_lacks(reply.body, "alert(1)");
	axis_test_reply_clear(&reply);
}

/* ── Secrets ────────────────────────────────────────────────────── */

/* Spec: Secret not shown; Secret not logged; Secret cleared */
static void
test_secret_settings(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *token = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *stored = NULL;
	g_autofree gchar *count = NULL;
	g_autofree gchar *too_long = g_strnfill(70, 'k');
	AxisTestReply reply;
	AxisTestReply page;

	SKIP_WITHOUT_DB(fx);
	token = csrf_for(fx, fx->admin);

	/* Not set yet. */
	page = get_as(fx, fx->admin, "/admin/settings");
	assert_contains(page.body, "No value is stored.");
	assert_lacks(page.body, "/admin/settings/tv/clear");
	axis_test_reply_clear(&page);

	/* Set it. */
	form = form_of("tv.title", "with-a-key", "tv.api_key", SECRET, NULL);
	reply = post_as(fx, fx->admin, "/admin/settings/tv", token, form);
	assert_redirect(&reply, "/admin/settings?done=saved");
	assert_lacks(reply.body, SECRET);
	axis_test_reply_clear(&reply);
	stored = axis_settings_get_string(fx->settings, "tv.api_key");
	g_assert_cmpstr(stored, ==, SECRET);

	/* The page shows that it is set, and the value appears nowhere. */
	page = get_as(fx, fx->admin, "/admin/settings");
	g_assert_cmpuint(page.status, ==, 200);
	assert_contains(page.body, "A value is stored.");
	assert_contains(page.body, "name=\"tv.api_key\"");
	assert_contains(page.body, "type=\"password\"");
	assert_contains(page.body, "action=\"/admin/settings/tv/clear\"");
	assert_lacks(page.body, SECRET);
	assert_lacks(page.body, "s3cr3t");
	axis_test_reply_clear(&page);

	/* Left empty in a later submission: kept. */
	g_free(form);
	form = form_of("tv.title", "second-title", "tv.api_key", "", NULL);
	reply = post_as(fx, fx->admin, "/admin/settings/tv", token, form);
	assert_redirect(&reply, "/admin/settings?done=saved");
	axis_test_reply_clear(&reply);
	g_free(stored);
	stored = axis_settings_get_string(fx->settings, "tv.api_key");
	g_assert_cmpstr(stored, ==, SECRET);

	/* A refused secret (too long) is not echoed back, and the old one stays. */
	g_free(form);
	form = form_of("tv.api_key", too_long, NULL);
	reply = post_as(fx, fx->admin, "/admin/settings/tv", token, form);
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "id=\"setting-tv-api_key-error\"");
	assert_lacks(reply.body, "kkkkkkkk");
	assert_lacks(reply.body, SECRET);
	axis_test_reply_clear(&reply);
	g_free(stored);
	stored = axis_settings_get_string(fx->settings, "tv.api_key");
	g_assert_cmpstr(stored, ==, SECRET);

	/* A replacement. */
	g_free(form);
	form = form_of("tv.api_key", "second-key-0987654321", NULL);
	reply = post_as(fx, fx->admin, "/admin/settings/tv", token, form);
	assert_redirect(&reply, "/admin/settings?done=saved");
	axis_test_reply_clear(&reply);

	/* Nothing ever logged it. */
	g_assert_cmpuint(log_mentions(SECRET), ==, 0);
	g_assert_cmpuint(log_mentions("second-key-0987654321"), ==, 0);
	g_assert_cmpuint(log_mentions("kkkkkkkk"), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*setting changed: key=tv.api_key by=root*"), ==, 2);

	/* Forged clears: not a secret, another module's, unknown, no key. */
	{
		g_autofree gchar *not_secret = form_of("key", "tv.title", NULL);
		g_autofree gchar *foreign = form_of("key", "subs.language", NULL);
		g_autofree gchar *unknown = form_of("key", "tv.nothing", NULL);
		g_autofree gchar *wrong_module = form_of("key", "tv.api_key", NULL);

		reply = post_as(fx, fx->admin, "/admin/settings/tv/clear", token, not_secret);
		g_assert_cmpuint(reply.status, ==, 404);
		axis_test_reply_clear(&reply);
		reply = post_as(fx, fx->admin, "/admin/settings/tv/clear", token, foreign);
		g_assert_cmpuint(reply.status, ==, 404);
		axis_test_reply_clear(&reply);
		reply = post_as(fx, fx->admin, "/admin/settings/tv/clear", token, unknown);
		g_assert_cmpuint(reply.status, ==, 404);
		axis_test_reply_clear(&reply);
		reply = post_as(fx, fx->admin, "/admin/settings/tv/clear", token, "");
		g_assert_cmpuint(reply.status, ==, 404);
		axis_test_reply_clear(&reply);
		reply = post_as(fx, fx->admin, "/admin/settings/subs/clear", token, wrong_module);
		g_assert_cmpuint(reply.status, ==, 404);
		axis_test_reply_clear(&reply);
		reply = post_as(fx, fx->admin, "/admin/settings/nothing/clear", token, wrong_module);
		g_assert_cmpuint(reply.status, ==, 404);
		axis_test_reply_clear(&reply);
	}
	g_assert_true(axis_settings_is_set(fx->settings, "tv.api_key"));
	g_assert_true(axis_settings_is_set(fx->settings, "tv.title"));

	/* Cleared: removed from the table, shown as not set. */
	g_free(form);
	form = form_of("key", "tv.api_key", NULL);
	reply = post_as(fx, fx->admin, "/admin/settings/tv/clear", token, form);
	assert_redirect(&reply, "/admin/settings?done=cleared");
	axis_test_reply_clear(&reply);
	g_assert_false(axis_settings_is_set(fx->settings, "tv.api_key"));
	count = axis_test_db_query(fx->db, "SELECT count(*) FROM setting WHERE key = 'tv.api_key'");
	g_assert_cmpstr(count, ==, "0");
	page = get_as(fx, fx->admin, "/admin/settings?done=cleared");
	assert_contains(page.body, "The stored value has been removed.");
	assert_contains(page.body, "No value is stored.");
	assert_lacks(page.body, "/admin/settings/tv/clear");
	axis_test_reply_clear(&page);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*setting cleared: key=tv.api_key by=root*"), ==, 1);
	g_assert_cmpuint(log_mentions("second-key"), ==, 0);
}

#define GIVEN "made-up-given-provider-key-0000"

/*
 * tvdb-keys-and-default-source: a key the environment gives is named on the
 * page by what gives it, never shown, and not offered to be changed: no
 * field for it, a submission of it is refused, and a value stored before
 * stays, said to be unused, with the way to remove it.
 */
static void
test_secret_given(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *token = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *stored = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *same = NULL;
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;
	AxisTestReply page;

	SKIP_WITHOUT_DB(fx);
	token = csrf_for(fx, fx->admin);
	g_assert_true(axis_settings_set(fx->settings, "tv.api_key", SECRET, &error));
	g_assert_true(axis_settings_give(fx->settings, "tv.api_key", GIVEN, "AXIS_MADE_UP_KEY_FILE", &error));
	g_assert_no_error(error);

	page = get_as(fx, fx->admin, "/admin/settings");
	g_assert_cmpuint(page.status, ==, 200);
	assert_contains(page.body, "Given by AXIS_MADE_UP_KEY_FILE, outside Axis, and used: it cannot be changed here.");
	assert_contains(page.body, "The value stored here is not used while it is given.");
	assert_lacks(page.body, "name=\"tv.api_key\"");
	assert_contains(page.body, "not used while AXIS_MADE_UP_KEY_FILE gives one.");
	assert_lacks(page.body, GIVEN);
	assert_lacks(page.body, SECRET);
	axis_test_reply_clear(&page);

	/* A forged submission of it: refused beside the field, with why, nothing
	 * echoed; the value stored before is still the one stored, and the
	 * given one is still the one used. */
	before = axis_test_db_query(fx->db, "SELECT value::text || ' ' || updated_at::text FROM setting WHERE key ="
		" 'tv.api_key'");
	form = form_of("tv.api_key", "made-up-other-key-0000", NULL);
	reply = post_as(fx, fx->admin, "/admin/settings/tv", token, form);
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "class=\"field-error\"");
	assert_contains(reply.body, "is given by AXIS_MADE_UP_KEY_FILE, so it cannot be changed here");
	assert_lacks(reply.body, "made-up-other-key");
	assert_lacks(reply.body, GIVEN);
	axis_test_reply_clear(&reply);
	after = axis_test_db_query(fx->db, "SELECT value::text || ' ' || updated_at::text FROM setting WHERE key ="
		" 'tv.api_key'");
	g_assert_cmpstr(after, ==, before);
	same = axis_test_db_query(fx->db, "SELECT (value #>> '{}' = '" SECRET "')::text FROM setting WHERE key ="
		" 'tv.api_key'");
	g_assert_cmpstr(same, ==, "true");
	stored = axis_settings_get_string(fx->settings, "tv.api_key");
	g_assert_cmpstr(stored, ==, GIVEN);
	g_assert_cmpuint(log_mentions(GIVEN), ==, 0);
	g_assert_cmpuint(log_mentions(SECRET), ==, 0);
	g_assert_cmpuint(log_mentions("made-up-other-key"), ==, 0);
}

/*
 * Spec (settings, built-in-worker): A setting the deployment gives.  One
 * that is no secret is shown with its value and what gives it, has no
 * field, and a submission of it is refused; a setting not declared so
 * cannot be given at all.
 */
static void
test_deployment_given(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *token = NULL;
	g_autofree gchar *form = NULL;
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;
	AxisTestReply page;

	SKIP_WITHOUT_DB(fx);
	token = csrf_for(fx, fx->admin);
	g_assert_false(axis_settings_give(fx->settings, "tv.title", "Given", "AXIS_MADE_UP_TITLE", &error));
	g_assert_nonnull(error);
	assert_contains(error->message, "is not a setting that can be given");
	g_clear_error(&error);
	g_assert_true(axis_settings_give(fx->settings, "tv.strict", "on", "AXIS_MADE_UP_STRICT", &error));
	g_assert_no_error(error);
	g_assert_true(axis_settings_get_boolean(fx->settings, "tv.strict"));

	page = get_as(fx, fx->admin, "/admin/settings");
	g_assert_cmpuint(page.status, ==, 200);
	assert_contains(page.body, "Given by AXIS_MADE_UP_STRICT, outside Axis, and used (On): it cannot be changed here.");
	assert_lacks(page.body, "name=\"tv.strict\"");
	axis_test_reply_clear(&page);

	form = form_of("tv.strict", "false", NULL);
	reply = post_as(fx, fx->admin, "/admin/settings/tv", token, form);
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "is given by AXIS_MADE_UP_STRICT, so it cannot be changed here");
	axis_test_reply_clear(&reply);
	g_assert_true(axis_settings_get_boolean(fx->settings, "tv.strict"));
}

/* ── Who may use them ───────────────────────────────────────────── */

/* Spec: Non-administrator refused (settings and modules) */
static void
test_non_administrator_is_refused(Fixture *fx, gconstpointer data)
{
	static const gchar *const gets[] = { "/admin/settings", "/admin/modules", "/admin/network", NULL };
	static const gchar *const posts[] = { "/admin/settings/tv", "/admin/settings/tv/clear",
		"/admin/modules/tv/disable", "/admin/modules/tv/enable", "/admin/modules/base/disable", NULL };
	g_autofree gchar *token = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *count = NULL;
	g_autofree gchar *states = NULL;
	AxisTestReply reply;
	guint i;

	SKIP_WITHOUT_DB(fx);
	token = csrf_for(fx, fx->viewer);
	form = form_of("tv.title", "by-a-viewer", "key", "tv.api_key", NULL);

	for (i = 0; gets[i] != NULL; i++) {
		reply = get_as(fx, fx->viewer, gets[i]);
		g_assert_cmpuint(reply.status, ==, 403);
		assert_lacks(reply.body, "name=\"tv.title\"");
		axis_test_reply_clear(&reply);
	}
	for (i = 0; posts[i] != NULL; i++) {
		/* With a perfectly good token: the role is what refuses. */
		reply = post_as(fx, fx->viewer, posts[i], token, form);
		g_assert_cmpuint(reply.status, ==, 403);
		axis_test_reply_clear(&reply);
	}

	count = count_of_settings(fx);
	g_assert_cmpstr(count, ==, "0");
	states = axis_test_db_query(fx->db, "SELECT count(*) FROM module_state");
	g_assert_cmpstr(states, ==, "0");
	g_assert_true(axis_module_registry_is_enabled(fx->registry, "tv"));

	/* Not in the navigation of an ordinary user, but in an administrator's:
	 * the System tab leads to Settings, and System, General has both;
	 * Outbound network is in System, Access and network. */
	reply = get_as(fx, fx->viewer, "/");
	assert_lacks(reply.body, "/admin/settings");
	assert_lacks(reply.body, "/admin/modules");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/");
	assert_contains(reply.body, "href=\"/admin/settings\"");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/admin/settings");
	assert_contains(reply.body, "<a class=\"current\" aria-current=\"true\" href=\"/admin/settings\">General</a>");
	assert_contains(reply.body, "<a class=\"current\" aria-current=\"page\" href=\"/admin/settings\">Settings</a>");
	assert_contains(reply.body, "href=\"/admin/modules\"");
	assert_lacks(reply.body, "href=\"/admin/network\"");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/admin/network");
	assert_contains(reply.body, "aria-current=\"true\" href=\"/admin/users\">Access and network</a>");
	assert_contains(reply.body, "href=\"/admin/network\"");
	axis_test_reply_clear(&reply);
}

/* ── The Outbound network page ──────────────────────────────────── */

/* Spec (database): what the schema check at start found is shown to an
 * administrator, on its page and as a notice, and to nobody else. */
static void
test_schema_page(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDbSchemaReport) report = NULL;
	g_autoptr(AxisDbSchemaReport) clean = NULL;
	g_autoptr(GPtrArray) facts = g_ptr_array_new_with_free_func(g_free);
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	/* A manifest with a film table and an index, a catalog without the
	 * index and with a table of the administrator's. */
	g_ptr_array_add(facts, g_strdup("table\tfilm"));
	g_ptr_array_add(facts, g_strdup("table\thousehold_notes"));
	report = axis_db_schema_compare("table\tfilm\nindex\tfilm.film_name\tunique=no\tvalid=yes\n", facts,
		AXIS_DB_SCHEMA_STRICT);
	g_assert_cmpuint(report->differences->len, ==, 1);
	axis_web_schema_register(fx->web, report, 1700000000);

	reply = get_as(fx, fx->admin, AXIS_WEB_SCHEMA_PATH);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<h1>Database schema</h1><p class=\"page-intro\">");
	assert_contains(reply.body, "1 object differs from what the migrations make");
	assert_contains(reply.body, "not ready: schema check");
	assert_contains(reply.body, "<li>The index film_name of table film is missing.</li>");
	assert_contains(reply.body, "What to do");
	assert_contains(reply.body, "AXIS_DATABASE_SCHEMA_CHECK=warn");
	assert_contains(reply.body, "Left alone");
	assert_contains(reply.body, "The table household_notes is not one the migrations make; it is left alone.");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, AXIS_WEB_SCHEMA_PATH);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);

	/* The notice, "Not working", leads to the page. */
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The database differs from what Axis&#39;s migrations make in 1 place, so Axis "
		"reports itself not ready to a container platform.");
	assert_contains(reply.body, "href=\"" AXIS_WEB_SCHEMA_PATH "\"");
	axis_test_reply_clear(&reply);

	/* Set to warn: the same differences, said as such. */
	report->mode = AXIS_DB_SCHEMA_WARN;
	reply = get_as(fx, fx->admin, AXIS_WEB_SCHEMA_PATH);
	assert_contains(reply.body, "The schema check is set to warn (database.schema_check), so Axis reports ready all "
		"the same.");
	assert_lacks(reply.body, "not ready: schema check");
	axis_test_reply_clear(&reply);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "and the schema check is set to warn.");
	axis_test_reply_clear(&reply);

	/* Nothing found: the page says so, and there is no notice. */
	clean = axis_db_schema_compare("table\tfilm\n", facts, AXIS_DB_SCHEMA_STRICT);
	g_assert_cmpuint(clean->differences->len, ==, 0);
	report->mode = AXIS_DB_SCHEMA_STRICT;
	g_ptr_array_set_size(report->differences, 0);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, AXIS_WEB_SCHEMA_PATH);
	assert_contains(reply.body, "The database has every object the migrations make, as they make it");
	assert_lacks(reply.body, "What to do");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/attention");
	assert_lacks(reply.body, "The database differs");
	axis_test_reply_clear(&reply);
}

/* ── The Database page ──────────────────────────────────────────── */

/* Waits until @conn's transaction is the oldest open one of the test's database,
 * and it stays that: whatever begins later is younger.  An older one is not the
 * test's: the server's own autovacuum looks at the tables that the fixture has
 * just made, in a session without a name. */
static void
wait_until_oldest(Fixture *fx, AxisDbConn *conn)
{
	const gint64 until = g_get_monotonic_time() + 60 * G_TIME_SPAN_SECOND;
	g_autoptr(AxisDbResult) own = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *older = NULL;

	g_assert_true(axis_db_conn_exec(conn, "SELECT pg_backend_pid()::text", 0, NULL, &own, &error));
	g_assert_no_error(error);
	older = g_strdup_printf("SELECT count(*) FROM pg_stat_activity a, pg_stat_activity own WHERE own.pid = %s AND"
		" a.pid <> own.pid AND a.datname = own.datname AND a.xact_start <= own.xact_start",
		axis_db_result_get_text(own, 0, 0));
	for (;;) {
		g_autofree gchar *n = axis_test_db_admin_query(fx->db, older);

		if (strcmp(n, "0") == 0)
			return;
		if (g_get_monotonic_time() > until)
			g_error("%s older transactions stay open in the test's database", n);
		g_usleep(20 * 1000);
	}
}

/* Spec (database): the page says how the database is doing: its health,
 * the server, the pool and the longest open transaction, to an
 * administrator only; System lists it. */
static void
test_database_page(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisDbSchemaReport) report = NULL;
	g_autoptr(GPtrArray) facts = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;
	AxisDbConn *conn;

	SKIP_WITHOUT_DB(fx);
	g_ptr_array_add(facts, g_strdup("table\tfilm"));
	report = axis_db_schema_compare("table\tfilm\n", facts, AXIS_DB_SCHEMA_STRICT);
	axis_web_database_register(fx->web, fx->pool, report);

	/* Another session's transaction, open while the page is read. */
	conn = axis_db_pool_acquire(fx->pool, &error);
	g_assert_no_error(error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	g_assert_true(axis_db_conn_exec(conn, "SELECT count(*) FROM setting", 0, NULL, NULL, &error));
	g_assert_no_error(error);
	wait_until_oldest(fx, conn);
	reply = get_as(fx, fx->admin, AXIS_WEB_DATABASE_PATH);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(fx->pool, conn);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<h1>Database</h1><p class=\"page-intro\">");
	assert_contains(reply.body, "id=\"database-health\" class=\"badge badge-succeeded\">Answering</span>");
	assert_contains(reply.body, "The database answered in");
	assert_contains(reply.body, "<dt>PostgreSQL</dt>");
	assert_contains(reply.body, "<dt>Data checksums</dt>");
	assert_contains(reply.body, "<dt>Schema version</dt>");
	assert_contains(reply.body, ", as this version of Axis expects</dd>");
	assert_contains(reply.body, "At this start the schema check found every object the migrations make (1).");
	assert_contains(reply.body, "href=\"" AXIS_WEB_SCHEMA_PATH "\">Open Database schema</a>");
	assert_contains(reply.body, "Axis&#39;s connections");
	assert_contains(reply.body, "<dt>In use</dt>");
	assert_contains(reply.body, "Longest open transaction");
	assert_contains(reply.body, "<dt>Program</dt><dd>Axis</dd>");
	axis_test_reply_clear(&reply);

	reply = get_as(fx, fx->viewer, AXIS_WEB_DATABASE_PATH);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	/* In the System row of an administrator's pages, not a viewer's. */
	reply = get_as(fx, fx->admin, "/admin/settings");
	assert_contains(reply.body, "href=\"" AXIS_WEB_DATABASE_PATH "\"");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/");
	assert_lacks(reply.body, AXIS_WEB_DATABASE_PATH);
	axis_test_reply_clear(&reply);
}

/* Spec (database): a refusal for a full disk is "Disk full", while the
 * server still answers reads. */
static void
test_database_disk_full(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;
	AxisDbConn *conn;

	SKIP_WITHOUT_DB(fx);
	axis_web_database_register(fx->web, fx->pool, NULL);
	/* What PostgreSQL answers when it cannot extend a table's file. */
	conn = axis_db_pool_acquire(fx->pool, &error);
	g_assert_no_error(error);
	axis_db_test_fault("INSERT INTO made_up_shelf", 0, 1, AXIS_DB_TEST_FAULT_REFUSE, "53100");
	g_assert_false(axis_db_conn_exec(conn, "INSERT INTO made_up_shelf VALUES (1)", 0, NULL, NULL, &error));
	g_assert_cmpint(axis_db_error_trouble(error), ==, AXIS_DB_TROUBLE_DISK_FULL);
	axis_db_test_fault(NULL, 0, 0, AXIS_DB_TEST_FAULT_REFUSE, NULL);
	axis_db_pool_release(fx->pool, conn);

	reply = get_as(fx, fx->admin, AXIS_WEB_DATABASE_PATH);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "id=\"database-health\" class=\"badge badge-failed\">Disk full</span>");
	assert_contains(reply.body, "The database could not write, its disk being full: ");
	assert_contains(reply.body, "1 refusal of this kind since Axis started");
	assert_contains(reply.body, "It still answers reads now");
	assert_contains(reply.body, "Give the database&#39;s volume more room.");
	/* The rest is read as usual. */
	assert_contains(reply.body, "<dt>PostgreSQL</dt>");
	axis_test_reply_clear(&reply);
}

/* A pool of the test's database through a relay (fx->relay). */
static AxisDbPool *
relayed_pool(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *url = NULL;

	fx->relay = axis_test_relay_new(axis_test_db_get_host(fx->db), axis_test_db_get_port(fx->db));
	url = axis_test_db_url_via(fx->db, axis_test_relay_get_port(fx->relay), "connect_timeout=2");
	fx->relayed = axis_db_pool_new(url, 2, &error);
	g_assert_no_error(error);
	return fx->relayed;
}

/* Spec (database): a server that turns the connection away is "Refused",
 * and the page answers at once. */
static void
test_database_refused(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	axis_web_database_register(fx->web, relayed_pool(fx), NULL);
	/* Nothing listens at the address any more. */
	axis_test_relay_free(fx->relay);
	fx->relay = NULL;
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*database connection*");

	reply = get_as(fx, fx->admin, AXIS_WEB_DATABASE_PATH);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "id=\"database-health\" class=\"badge badge-failed\">Refused</span>");
	assert_contains(reply.body, "The database turned the connection away: ");
	assert_contains(reply.body, "PostgreSQL is stopped or restarting");
	assert_contains(reply.body, "Not read: the database did not answer.");
	/* The pool is read without the database. */
	assert_contains(reply.body, "<dt>Connections at most</dt><dd>2</dd>");
	assert_lacks(reply.body, axis_test_db_get_password(fx->db));
	axis_test_reply_clear(&reply);
}

/* Spec (database): a server that says nothing is "No answer", within the
 * page's bound and not later. */
static void
test_database_no_answer(Fixture *fx, gconstpointer data)
{
	AxisWebDatabase *page;
	AxisTestReply reply;
	gint64 began;
	guint i;

	SKIP_WITHOUT_DB(fx);
	page = axis_web_database_register(fx->web, relayed_pool(fx), NULL);
	axis_web_database_set_read_timeout(page, 1500);
	/* Every connection made goes silent, and so does the one the pool has. */
	axis_test_relay_hold_new(fx->relay, TRUE);
	for (i = 1; i <= axis_test_relay_count(fx->relay); i++)
		axis_test_relay_stall(fx->relay, i, TRUE);
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*database*");

	began = g_get_monotonic_time();
	reply = get_as(fx, fx->admin, AXIS_WEB_DATABASE_PATH);
	g_assert_cmpint(g_get_monotonic_time() - began, <, 6 * G_USEC_PER_SEC);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "id=\"database-health\" class=\"badge badge-failed\">No answer</span>");
	assert_contains(reply.body, "Nothing came back from the database within ");
	assert_contains(reply.body, "The server is paused or too busy to answer");
	axis_test_reply_clear(&reply);
	for (i = 1; i <= axis_test_relay_count(fx->relay); i++)
		axis_test_relay_stall(fx->relay, i, FALSE);
}

/* Spec (outbound-binding): The state is shown, and what is not covered */
static void
test_outbound_page(Fixture *fx, gconstpointer data)
{
	AxisOutboundTarget target;
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "outbound connections: *");

	/* Off: how to turn it on, and what nothing covers. */
	axis_outbound_configure(NULL, AXIS_OUTBOUND_SCOPE_INTERNET);
	reply = get_as(fx, fx->admin, "/admin/network");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<h1>Outbound network and VPN</h1><p class=\"page-intro\">");
	assert_contains(reply.body, "Not set: Axis");
	assert_contains(reply.body, "AXIS_OUTBOUND_BIND");
	assert_contains(reply.body, "kind-outbound-traffic");
	assert_contains(reply.body, "Name lookups (DNS)");
	assert_contains(reply.body, "The database");
	assert_lacks(reply.body, ">Bound<");
	axis_test_reply_clear(&reply);

	/* Set to an interface that is not here: missing, refused, and which
	 * traffic that is. */
	g_assert_true(axis_outbound_target_parse("axis-absent0", &target, NULL));
	axis_outbound_configure(&target, AXIS_OUTBOUND_SCOPE_INTERNET);
	reply = get_as(fx, fx->admin, "/admin/network");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "axis-absent0 (an interface)");
	assert_contains(reply.body, "Connections to public addresses only: indexers and TMDb (AXIS_OUTBOUND_BIND_SCOPE=internet)");
	assert_contains(reply.body, ">Missing</span><span> The outbound interface axis-absent0 does not exist.</span>");
	assert_contains(reply.body, "role=\"alert\"");
	assert_contains(reply.body, "nothing is sent another way");
	assert_contains(reply.body, ">Indexer searches and release files</td><td class=\"col-state\" data-label=\"Bound now\"><span "
		"class=\"badge badge-succeeded\">Bound</span>");
	assert_contains(reply.body, ">Download clients</td><td class=\"col-state\" data-label=\"Bound now\"><span class=\"badge badge-note\">"
		"Not bound</span>");
	assert_contains(reply.body, "AXIS_OUTBOUND_BIND_SCOPE=all");
	assert_contains(reply.body, ">Name lookups (DNS)</td><td class=\"col-state\" data-label=\"Bound now\"><span class=\"badge badge-warn\">"
		"Never bound</span>");
	axis_test_reply_clear(&reply);

	/* The loopback device, scope all: up, its address, and the download
	 * clients covered too. */
	g_assert_true(axis_outbound_target_parse("lo", &target, NULL));
	axis_outbound_configure(&target, AXIS_OUTBOUND_SCOPE_ALL);
	reply = get_as(fx, fx->admin, "/admin/network");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, ">Up</span><span> lo is up.</span>");
	assert_contains(reply.body, "127.0.0.1");
	assert_contains(reply.body, ">Download clients</td><td class=\"col-state\" data-label=\"Bound now\"><span class=\"badge badge-succeeded\">"
		"Bound</span>");
	assert_lacks(reply.body, "role=\"alert\"");
	axis_test_reply_clear(&reply);

	axis_outbound_configure(NULL, AXIS_OUTBOUND_SCOPE_INTERNET);
}

static gboolean
sandbox_mode_is(gpointer data)
{
	return axis_sandbox_get_mode() == (AxisSandboxMode)GPOINTER_TO_INT(data);
}

/* The settings tell their subscribers on the main loop. */
static gboolean
axis_test_pump_until_mode_is(AxisSandboxMode mode)
{
	return axis_test_pump_until(sandbox_mode_is, GINT_TO_POINTER((gint)mode), AXIS_TEST_WAIT_MS);
}

/* Spec (helper-sandbox): What the sandbox applies is said.  The page shows
 * the mode, each layer applied or missing with its reason, and what each
 * helper may do; the setting changes the mode; a viewer is refused. */
static void
test_helpers_page(Fixture *fx, gconstpointer data)
{
	AxisSandboxSupport support;
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	axis_sandbox_get_support(&support);
	reply = get_as(fx, fx->viewer, "/admin/helpers");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);

	reply = get_as(fx, fx->admin, "/admin/helpers");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<h1>Helper programs</h1><p class=\"page-intro\">");
	assert_contains(reply.body, ">Best effort</span>");
	assert_contains(reply.body, "kind-sandbox-layers");
	assert_contains(reply.body, "kind-sandbox-profiles");
	assert_contains(reply.body, "ffmpeg when it converts");
	assert_contains(reply.body, "GPU&#39;s render nodes (not its card nodes)");
	assert_contains(reply.body, "Not /proc or /sys whole.");
	if (support.landlock_abi > 0) {
		g_autofree gchar *version = g_strdup_printf("Landlock version %d", support.landlock_abi);

		assert_contains(reply.body, version);
		assert_contains(reply.body, ">the file system rules (Landlock)</td><td class=\"col-state\" data-label=\"Now\">"
			"<span class=\"badge badge-succeeded\">Applied</span>");
	}
	axis_test_reply_clear(&reply);

	/* A machine without the file system rules: missing, required, and why;
	 * never shown applied. */
	axis_sandbox_test_hide(AXIS_SANDBOX_LAYER_FILES);
	reply = get_as(fx, fx->admin, "/admin/helpers");
	assert_contains(reply.body, "No Landlock: taken away by a test.");
	assert_contains(reply.body, ">the file system rules (Landlock)</td><td class=\"col-state\" data-label=\"Now\">"
		"<span class=\"badge badge-failed\">Missing (required)</span>");
	assert_contains(reply.body, "Missing here: taken away by a test.");
	assert_contains(reply.body, "but yt-dlp, which is not run without the file system rules");
	assert_lacks(reply.body, ">the file system rules (Landlock)</td><td class=\"col-state\" data-label=\"Now\">"
		"<span class=\"badge badge-succeeded\">");
	axis_test_reply_clear(&reply);
	axis_sandbox_test_hide(0);

	/* The setting: enforce, applied at once and shown. */
	g_assert_true(axis_settings_set(fx->settings, AXIS_WEB_SETTING_SANDBOX, "enforce", &error));
	g_assert_no_error(error);
	g_assert_true(axis_test_pump_until_mode_is(AXIS_SANDBOX_ENFORCE));
	reply = get_as(fx, fx->admin, "/admin/helpers");
	assert_contains(reply.body, ">Enforce</span>");
	axis_test_reply_clear(&reply);
	g_assert_true(axis_settings_set(fx->settings, AXIS_WEB_SETTING_SANDBOX, "best_effort", &error));
	g_assert_true(axis_test_pump_until_mode_is(AXIS_SANDBOX_BEST_EFFORT));
}

static void
test_forged_requests_are_refused(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *token = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *count = NULL;
	const gchar *foreign[] = { "X-CSRF-Token", NULL, "Origin", "http://evil.example", NULL };
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	token = csrf_for(fx, fx->admin);
	form = form_of("tv.title", "forged", NULL);

	/* An administrator's session, but no token, a wrong one, or another site. */
	reply = post_as(fx, fx->admin, "/admin/settings/tv", NULL, form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/admin/settings/tv", "not-the-token", form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	foreign[1] = token;
	reply = axis_test_web_request(fx->session, fx->port, "POST", "/admin/settings/tv", fx->admin,
		foreign, form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);

	reply = post_as(fx, fx->admin, "/admin/modules/subs/disable", NULL, "");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/admin/modules/subs/disable", "not-the-token", "");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/admin/modules/base/disable", NULL, "");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);

	count = count_of_settings(fx);
	g_assert_cmpstr(count, ==, "0");
	g_assert_true(axis_module_registry_is_enabled(fx->registry, "subs"));

	/* A GET changes nothing and these are not GET routes. */
	reply = get_as(fx, fx->admin, "/admin/modules/subs/disable");
	g_assert_cmpuint(reply.status, ==, 405);
	axis_test_reply_clear(&reply);
	g_assert_true(axis_module_registry_is_enabled(fx->registry, "subs"));

	/* Not logged in at all. */
	reply = post_as(fx, NULL, "/admin/settings/tv", token, form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
}

/* An unknown module is nothing to save */
static void
test_unknown_and_unsettable_modules(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *token = NULL;
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	token = csrf_for(fx, fx->admin);

	reply = post_as(fx, fx->admin, "/admin/settings/nothing", token, "x=1");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	/* Has no settings. */
	reply = post_as(fx, fx->admin, "/admin/settings/base", token, "x=1");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	/* A field of another module in this one's form is ignored. */
	reply = post_as(fx, fx->admin, "/admin/settings/subs", token, "tv.title=sneaky&subs.language=nl");
	assert_redirect(&reply, "/admin/settings?done=saved");
	axis_test_reply_clear(&reply);
	g_assert_false(axis_settings_is_set(fx->settings, "tv.title"));
	g_assert_true(axis_settings_is_set(fx->settings, "subs.language"));
}

/* ── Modules page ───────────────────────────────────────────────── */

/* Spec: Required module (no switch); Enable blocked / Disable blocked (shown) */
static void
test_modules_page(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	reply = get_as(fx, fx->admin, "/admin/modules");
	g_assert_cmpuint(reply.status, ==, 200);

	assert_contains(reply.body, "Base");
	assert_contains(reply.body, "The part that cannot be switched off.");
	assert_contains(reply.body, "Fetches subtitles for TV shows.");
	assert_contains(reply.body, "Web interface");

	/* Required modules have no switch. */
	assert_contains(reply.body, "Always on");
	assert_lacks(reply.body, "/admin/modules/base/");
	assert_lacks(reply.body, "/admin/modules/web/");

	/* Subtitles can be switched off; TV cannot, and the page says why. */
	assert_contains(reply.body, "action=\"/admin/modules/subs/disable\"");
	assert_lacks(reply.body, "action=\"/admin/modules/tv/disable\"");
	assert_contains(reply.body, "Subtitles is switched on and needs it");
	assert_contains(reply.body, "name=\"_csrf\"");
	assert_no_inline_code(reply.body);
	axis_test_reply_clear(&reply);
}

/* System, General's row (the entries of these modules state no tab). */
static void
assert_nav(Fixture *fx, gboolean tv, gboolean subs)
{
	AxisTestReply reply = get_as(fx, fx->admin, "/admin/modules");

	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpint(strstr(reply.body, "href=\"/tv\"") != NULL, ==, tv);
	g_assert_cmpint(strstr(reply.body, "href=\"/subs\"") != NULL, ==, subs);
	axis_test_reply_clear(&reply);
}

static void
assert_status(Fixture *fx, const gchar *path, guint status)
{
	AxisTestReply reply = get_as(fx, fx->admin, path);

	g_assert_cmpuint(reply.status, ==, status);
	axis_test_reply_clear(&reply);
}

/*
 * Spec: Routes and navigation; Dependencies; Disabling removes nothing;
 * Re-enable resumes; State persists; Required module (forged request)
 */
static void
test_switching_modules(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *token = NULL;
	g_autofree gchar *rows = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *retention = NULL;
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	token = csrf_for(fx, fx->admin);
	assert_nav(fx, TRUE, TRUE);
	assert_status(fx, "/tv", 200);
	assert_status(fx, "/subs", 200);

	/* Some settings of a module that will be switched off. */
	g_assert_true(axis_settings_set(fx->settings, "tv.retention", "3d", NULL));
	g_assert_true(axis_settings_set(fx->settings, "tv.api_key", SECRET, NULL));

	/* Disable blocked: TV is needed by Subtitles. The page names it. */
	reply = post_as(fx, fx->admin, "/admin/modules/tv/disable", token, "");
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Subtitles");
	assert_contains(reply.body, "cannot be switched off");
	axis_test_reply_clear(&reply);
	g_assert_true(axis_module_registry_is_enabled(fx->registry, "tv"));
	assert_status(fx, "/tv", 200);

	/* Required: refused, and nothing changes. */
	reply = post_as(fx, fx->admin, "/admin/modules/base/disable", token, "");
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "required");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/admin/modules/web/disable", token, "");
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	g_assert_true(axis_module_registry_is_enabled(fx->registry, "base"));
	g_assert_true(axis_module_registry_is_enabled(fx->registry, "web"));
	assert_status(fx, "/admin/settings", 200);

	/* Unknown. */
	reply = post_as(fx, fx->admin, "/admin/modules/nothing/disable", token, "");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);

	/* Subtitles off: navigation entry gone, routes 404, hook called. */
	reply = post_as(fx, fx->admin, "/admin/modules/subs/disable", token, "");
	assert_redirect(&reply, "/admin/modules?done=disabled");
	axis_test_reply_clear(&reply);
	g_assert_false(axis_module_registry_is_enabled(fx->registry, "subs"));
	assert_nav(fx, TRUE, FALSE);
	assert_status(fx, "/subs", 404);
	assert_status(fx, "/tv", 200);

	/* The wrong method on a hidden route is as much "not found" as any. */
	reply = post_as(fx, fx->admin, "/subs", token, "");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);

	/* Now TV can go too: hook, nav, routes, settings page, state stored. */
	reply = post_as(fx, fx->admin, "/admin/modules/tv/disable", token, "");
	assert_redirect(&reply, "/admin/modules?done=disabled");
	axis_test_reply_clear(&reply);
	assert_nav(fx, FALSE, FALSE);
	assert_status(fx, "/tv", 404);
	g_assert_cmpstr(fx->events->str, ==, "stop;");
	rows = axis_test_db_query(fx->db,
		"SELECT string_agg(module_id || '=' || enabled, ' ' ORDER BY module_id) FROM module_state");
	g_assert_cmpstr(rows, ==, "subs=false tv=false");

	reply = get_as(fx, fx->admin, "/admin/settings");
	assert_lacks(reply.body, "name=\"tv.retention\"");
	assert_lacks(reply.body, "name=\"subs.language\"");
	assert_contains(reply.body, "name=\"web.session_idle\"");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/admin/settings/tv", token, "tv.title=while-off");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	g_assert_false(axis_settings_is_set(fx->settings, "tv.title"));

	reply = get_as(fx, fx->admin, "/admin/modules");
	assert_contains(reply.body, "action=\"/admin/modules/tv/enable\"");
	axis_test_reply_clear(&reply);

	/* Enable blocked: Subtitles needs TV, which is off. */
	reply = post_as(fx, fx->admin, "/admin/modules/subs/enable", token, "");
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "needs TV shows");
	axis_test_reply_clear(&reply);
	g_assert_false(axis_module_registry_is_enabled(fx->registry, "subs"));

	/* Nothing was removed, not the settings nor the secret. */
	retention = axis_test_db_query(fx->db, "SELECT value::text FROM setting WHERE key = 'tv.retention'");
	g_assert_cmpstr(retention, ==, "259200");
	g_assert_true(axis_settings_is_set(fx->settings, "tv.api_key"));

	/* Back on, bottom up: resumes as it was. */
	g_string_truncate(fx->events, 0);
	reply = post_as(fx, fx->admin, "/admin/modules/tv/enable", token, "");
	assert_redirect(&reply, "/admin/modules?done=enabled");
	axis_test_reply_clear(&reply);
	g_assert_cmpstr(fx->events->str, ==, "start;");
	reply = post_as(fx, fx->admin, "/admin/modules/subs/enable", token, "");
	assert_redirect(&reply, "/admin/modules?done=enabled");
	axis_test_reply_clear(&reply);
	assert_nav(fx, TRUE, TRUE);
	assert_status(fx, "/tv", 200);
	assert_status(fx, "/subs", 200);
	g_assert_cmpint(axis_settings_get_duration(fx->settings, "tv.retention"), ==, 3 * 86400);
	reply = get_as(fx, fx->admin, "/admin/settings");
	assert_contains(reply.body, "value=\"3d\"");
	axis_test_reply_clear(&reply);

	/* Switching to the state it is in is not an error. */
	reply = post_as(fx, fx->admin, "/admin/modules/tv/enable", token, "");
	assert_redirect(&reply, "/admin/modules?done=enabled");
	axis_test_reply_clear(&reply);

	/* Logged with the user and the module. */
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*module disabled: module=tv by=root*"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*module enabled: module=subs by=root*"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*module change refused: module=base*"), ==, 1);
	g_assert_cmpuint(log_mentions(SECRET), ==, 0);
}

/* The state stored by the page is what a restart starts with */
static void
test_page_state_survives_restart(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *token = NULL;
	AxisTestReply reply;
	g_autoptr(AxisModuleRegistry) again = axis_module_registry_new();
	g_autoptr(GError) error = NULL;
	AxisModuleInfo info;

	SKIP_WITHOUT_DB(fx);
	token = csrf_for(fx, fx->admin);
	reply = post_as(fx, fx->admin, "/admin/modules/subs/disable", token, "");
	assert_redirect(&reply, "/admin/modules?done=disabled");
	axis_test_reply_clear(&reply);

	memset(&info, 0, sizeof(info));
	info.id = "subs";
	g_assert_true(axis_module_registry_register(again, &info, NULL, &error));
	g_assert_true(axis_module_state_load(again, fx->pool, &error));
	g_assert_false(axis_module_registry_is_enabled(again, "subs"));
}

/* ── The session idle setting ───────────────────────────────────── */

static void
test_session_idle_setting(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *token = NULL;
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	token = csrf_for(fx, fx->admin);
	g_assert_cmpuint(axis_session_store_get_idle_seconds(), ==, 30 * 24 * 3600);

	/* Limits are the declaration's. */
	reply = post_as(fx, fx->admin, "/admin/settings/web", token, "web.session_idle=30m");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/admin/settings/web", token, "web.session_idle=100d");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_session_store_get_idle_seconds(), ==, 30 * 24 * 3600);

	reply = post_as(fx, fx->admin, "/admin/settings/web", token, "web.session_idle=2h");
	assert_redirect(&reply, "/admin/settings?done=saved");
	axis_test_reply_clear(&reply);
	axis_test_pump_for(50);
	g_assert_cmpuint(axis_session_store_get_idle_seconds(), ==, 2 * 3600);

	/* An hour on, the session is fine; hours later, it has run out. */
	axis_web_auth_set_time_offset(fx->auth, G_GINT64_CONSTANT(3600) * G_USEC_PER_SEC);
	assert_status(fx, "/admin/settings", 200);
	axis_web_auth_set_time_offset(fx->auth, G_GINT64_CONSTANT(4 * 3600) * G_USEC_PER_SEC);
	reply = get_as(fx, fx->admin, "/admin/settings");
	g_assert_cmpuint(reply.status, ==, 303);
	g_assert_true(g_str_has_prefix(axis_test_reply_header(&reply, "Location"), "/login"));
	axis_test_reply_clear(&reply);
	axis_web_auth_set_time_offset(fx->auth, 0);
}

/* ── The default theme setting ──────────────────────────────────── */

/* The theme id written on the root element of @html. */
static gchar *
html_theme(const gchar *html)
{
	const gchar *start = strstr(html, "<html");
	const gchar *end;
	const gchar *attr;
	const gchar *quote;

	g_assert_nonnull(start);
	end = strchr(start, '>');
	g_assert_nonnull(end);
	attr = strstr(start, " data-theme=\"");
	g_assert_true(attr != NULL && attr < end);
	attr += strlen(" data-theme=\"");
	quote = strchr(attr, '"');
	g_assert_nonnull(quote);

	return g_strndup(attr, quote - attr);
}

static void
assert_theme(Fixture *fx, const gchar *cookie, const gchar *path, const gchar *expected)
{
	AxisTestReply page = get_as(fx, cookie, path);
	g_autofree gchar *id = NULL;

	g_assert_cmpuint(page.status, ==, 200);
	id = html_theme(page.body);
	g_assert_cmpstr(id, ==, expected);
	axis_test_reply_clear(&page);
}

/* Spec: Changing the default */
static void
test_default_theme_setting(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *token = NULL;
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	token = csrf_for(fx, fx->admin);

	/* It is a choice among the built-in themes, dark unless changed. */
	reply = get_as(fx, fx->admin, "/admin/settings");
	assert_contains(reply.body, "name=\"web.default_theme\"");
	assert_contains(reply.body, "<option selected=\"selected\" value=\"midnight\">");
	assert_contains(reply.body, "value=\"paper\">");
	assert_contains(reply.body, "value=\"auto\">");
	/* (tidy-labels) Each choice shows its label; the stored value stays the id. */
	assert_contains(reply.body, "value=\"midnight\">Midnight</option>");
	assert_contains(reply.body, "value=\"contrast\">High contrast</option>");
	assert_contains(reply.body, "value=\"auto\">Match my device</option>");
	assert_lacks(reply.body, ">contrast</option>");
	axis_test_reply_clear(&reply);
	assert_theme(fx, NULL, "/login", "midnight");
	assert_theme(fx, fx->viewer, "/", "midnight");

	/* A name that is not a theme is refused and changes nothing. */
	reply = post_as(fx, fx->admin, "/admin/settings/web", token, "web.default_theme=neon");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	assert_theme(fx, NULL, "/login", "midnight");

	/* The viewer has chosen "forest"; then the default is changed. */
	axis_web_auth_set_test_theme(fx->auth, "viewer", "forest");
	reply = post_as(fx, fx->admin, "/admin/settings/web", token, "web.default_theme=paper");
	assert_redirect(&reply, "/admin/settings?done=saved");
	axis_test_reply_clear(&reply);
	axis_test_pump_for(50);

	/* The login page and users with no choice use it; a user who chose
	 * a theme keeps theirs. */
	assert_theme(fx, NULL, "/login", "paper");
	assert_theme(fx, fx->admin, "/", "paper");
	assert_theme(fx, fx->viewer, "/", "forest");
	g_assert_cmpstr(axis_web_theme_get_default()->id, ==, "paper");

	/* And back. */
	reply = post_as(fx, fx->admin, "/admin/settings/web", token, "web.default_theme=midnight");
	assert_redirect(&reply, "/admin/settings?done=saved");
	axis_test_reply_clear(&reply);
	axis_test_pump_for(50);
	assert_theme(fx, NULL, "/login", "midnight");
}

/* ── The log level setting ──────────────────────────────────────── */

static void
test_log_level_setting(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *token = NULL;
	g_autofree gchar *stored = NULL;
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	token = csrf_for(fx, fx->admin);

	/* The configuration says warning; the setting says nothing yet. */
	axis_log_set_configured_level(AXIS_LOG_LEVEL_WARNING);
	axis_log_set_level(AXIS_LOG_LEVEL_WARNING);
	axis_web_settings_sync(fx->web_settings);
	g_assert_cmpint(axis_log_get_level(), ==, AXIS_LOG_LEVEL_WARNING);
	stored = axis_settings_get_string(fx->settings, "web.log_level");
	g_assert_cmpstr(stored, ==, "config");

	/* It is a choice with the labels, "as the configuration says" first and selected. */
	reply = get_as(fx, fx->admin, "/admin/settings");
	assert_contains(reply.body, "name=\"web.log_level\"");
	assert_contains(reply.body, "<option selected=\"selected\" value=\"config\">As the configuration says</option>");
	assert_contains(reply.body, "value=\"debug\">Debug</option>");
	assert_contains(reply.body, "value=\"info\">Info</option>");
	assert_contains(reply.body, "value=\"warning\">Warning</option>");
	assert_contains(reply.body, "value=\"error\">Error</option>");
	axis_test_reply_clear(&reply);

	/* A level that is not one is refused and changes nothing. */
	reply = post_as(fx, fx->admin, "/admin/settings/web", token, "web.log_level=trace");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	axis_test_pump_for(50);
	g_assert_cmpint(axis_log_get_level(), ==, AXIS_LOG_LEVEL_WARNING);

	/* Debug applies at once, and one line says so. */
	reply = post_as(fx, fx->admin, "/admin/settings/web", token, "web.log_level=debug");
	assert_redirect(&reply, "/admin/settings?done=saved");
	axis_test_reply_clear(&reply);
	axis_test_pump_for(50);
	g_assert_cmpint(axis_log_get_level(), ==, AXIS_LOG_LEVEL_DEBUG);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE,
		"log level: now debug (set in Settings); the configuration says warning"), ==, 1);

	/* A higher level applies too (the line is written before it does). */
	reply = post_as(fx, fx->admin, "/admin/settings/web", token, "web.log_level=error");
	assert_redirect(&reply, "/admin/settings?done=saved");
	axis_test_reply_clear(&reply);
	axis_test_pump_for(50);
	g_assert_cmpint(axis_log_get_level(), ==, AXIS_LOG_LEVEL_ERROR);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "log level: now error (set in Settings)*"), ==, 1);

	/* The stored level is applied again by the sync the daemon runs after
	 * it loads the settings (a new process starts at the configured level). */
	axis_log_set_level(AXIS_LOG_LEVEL_WARNING);
	axis_web_settings_sync(fx->web_settings);
	g_assert_cmpint(axis_log_get_level(), ==, AXIS_LOG_LEVEL_ERROR);

	/* "As the configuration says" goes back to the configuration's level. */
	reply = post_as(fx, fx->admin, "/admin/settings/web", token, "web.log_level=config");
	assert_redirect(&reply, "/admin/settings?done=saved");
	axis_test_reply_clear(&reply);
	axis_test_pump_for(50);
	g_assert_cmpint(axis_log_get_level(), ==, AXIS_LOG_LEVEL_WARNING);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE,
		"log level: now warning (set in Settings); the configuration says warning"), ==, 1);
}

/* The forms of Settings and Modules come back to the module's card or row. */
static void
test_back_to_place(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *token = NULL;
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	token = csrf_for(fx, fx->admin);

	reply = post_as(fx, fx->admin, "/admin/settings/tv", token, "tv.title=Spot&tv.api_key=a-made-up-key-12345");
	assert_place(fx, &reply, "module-tv");
	reply = post_as(fx, fx->admin, "/admin/settings/tv/clear", token, "key=tv.api_key");
	assert_place(fx, &reply, "module-tv");

	reply = post_as(fx, fx->admin, "/admin/modules/subs/disable", token, "");
	assert_place(fx, &reply, "module-subs");
	reply = post_as(fx, fx->admin, "/admin/modules/subs/enable", token, "");
	assert_place(fx, &reply, "module-subs");
}

/* Spec (settings, add-region-rule): a follower says that it follows, with
 * what and the value; saved as it is, it still follows; set, it says so and
 * offers "Follow Region and language again", which removes its value; the
 * route removes nothing else than a secret or a follower. */
static void
test_follow(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *token = NULL;
	g_autofree gchar *form = NULL;
	g_auto(GStrv) languages = NULL;
	AxisTestReply reply;
	AxisTestReply page;

	SKIP_WITHOUT_DB(fx);
	token = csrf_for(fx, fx->admin);

	page = get_as(fx, fx->admin, "/admin/settings");
	g_assert_cmpuint(page.status, ==, 200);
	/* The choice's card comes first. */
	g_assert_nonnull(strstr(page.body, "id=\"module-region\""));
	g_assert_true(strstr(page.body, "id=\"module-region\"") < strstr(page.body, "id=\"module-base\"") ||
		strstr(page.body, "id=\"module-base\"") == NULL);
	g_assert_true(strstr(page.body, "id=\"module-region\"") < strstr(page.body, "id=\"module-tv\""));
	assert_contains(page.body, "<h2>Region and language settings</h2>");
	assert_contains(page.body, "name=\"tv.languages\" rows=\"5\" aria-describedby=\"setting-tv-languages-help\">en"
		"</textarea>");
	assert_contains(page.body, "Follows Region and language: English. A value you type here is kept for this setting "
		"alone.");
	assert_lacks(page.body, "Follow Region and language again");
	axis_test_reply_clear(&page);

	/* Saved as it is: nothing stored, still following. */
	form = form_of("tv.languages", "en", NULL);
	reply = post_as(fx, fx->admin, "/admin/settings/tv", token, form);
	assert_redirect(&reply, "/admin/settings?done=unchanged");
	axis_test_reply_clear(&reply);
	g_assert_true(axis_settings_is_following(fx->settings, "tv.languages"));

	/* Set here: it says so, and offers to follow again. */
	g_free(form);
	form = form_of("tv.languages", "fr", NULL);
	reply = post_as(fx, fx->admin, "/admin/settings/tv", token, form);
	assert_redirect(&reply, "/admin/settings?done=saved");
	axis_test_reply_clear(&reply);
	g_assert_false(axis_settings_is_following(fx->settings, "tv.languages"));
	/* A change of the choice does not change it. */
	g_free(form);
	form = form_of("region.languages", "de", NULL);
	reply = post_as(fx, fx->admin, "/admin/settings/region", token, form);
	assert_redirect(&reply, "/admin/settings?done=saved");
	axis_test_reply_clear(&reply);
	languages = axis_settings_get_string_list(fx->settings, "tv.languages");
	g_assert_cmpstr(languages[0], ==, "fr");
	g_clear_pointer(&languages, g_strfreev);
	page = get_as(fx, fx->admin, "/admin/settings");
	assert_contains(page.body, "Set here, so Region and language does not change it. Following it would give: German. "
		"To follow it again, use &quot;Follow Region and language again&quot; below.");
	assert_contains(page.body, "Languages is set here; Region and language does not change it.");
	assert_contains(page.body, "<input type=\"hidden\" name=\"key\" value=\"tv.languages\" />");
	assert_contains(page.body, ">Follow Region and language again</button>");
	axis_test_reply_clear(&page);

	/* Followed again. */
	g_free(form);
	form = form_of("key", "tv.languages", NULL);
	reply = post_as(fx, fx->admin, "/admin/settings/tv/clear", token, form);
	g_assert_cmpuint(reply.status, ==, 303);
	g_assert_nonnull(strstr(axis_test_reply_header(&reply, "Location"), "done=followed"));
	assert_place(fx, &reply, "module-tv");
	g_assert_true(axis_settings_is_following(fx->settings, "tv.languages"));
	languages = axis_settings_get_string_list(fx->settings, "tv.languages");
	g_assert_cmpstr(languages[0], ==, "de");
	page = get_as(fx, fx->admin, "/admin/settings?done=followed");
	assert_contains(page.body, "The value set here has been removed: the setting follows again.");
	assert_contains(page.body, "Follows Region and language: German.");
	axis_test_reply_clear(&page);

	/* A setting that is neither a secret nor a follower is not removed so. */
	g_free(form);
	form = form_of("key", "tv.title", NULL);
	reply = post_as(fx, fx->admin, "/admin/settings/tv/clear", token, form);
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);

	/* A code that is not a language is refused, with the reason. */
	g_free(form);
	form = form_of("region.languages", "en\nxq", NULL);
	reply = post_as(fx, fx->admin, "/admin/settings/region", token, form);
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "must be a two-letter language code on each line, such as en, de or fr");
	axis_test_reply_clear(&reply);

	axis_settings_follow_register("tv.languages", NULL, NULL);
}


/* The value chosen in the select @name of a page ("" for None, %NULL when
 * the page has no such select). */
static gchar *
chosen_in(
	const gchar *body,
	const gchar *name
){
	g_autofree gchar *needle = g_strdup_printf("name=\"%s\"", name);
	const gchar *start = strstr(body, needle);
	const gchar *end;
	const gchar *mark;
	const gchar *quote;

	if (start == NULL)
		return NULL;
	end = strstr(start, "</select>");
	g_assert_nonnull(end);
	mark = strstr(start, "selected=\"selected\" value=\"");
	if (mark == NULL || mark > end)
		return g_strdup("(nothing)");
	mark += strlen("selected=\"selected\" value=\"");
	quote = strchr(mark, '"');
	return g_strndup(mark, (gsize)(quote - mark));
}

static void
assert_chosen(
	const gchar *body,
	const gchar *name,
	const gchar *code
){
	g_autofree gchar *got = chosen_in(body, name);

	if (g_strcmp0(got, code) != 0)
		g_error("%s: chosen '%s', expected '%s'", name, got != NULL ? got : "(no select)", code);
}

static gchar *
stored_list(
	Fixture     *fx,
	const gchar *key
){
	g_auto(GStrv) items = axis_settings_get_string_list(fx->settings, key);

	return items != NULL ? g_strjoinv(",", items) : g_strdup("");
}

/* Spec (settings, region-language-names): the languages are chosen by name,
 * a row for each, the stored choice selected in order, one empty row more
 * (four at least), no text box of codes; the names are alphabetical. */
static void
test_language_rows(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisTestReply page;

	SKIP_WITHOUT_DB(fx);
	g_assert_true(axis_settings_set(fx->settings, "region.languages", "de\nen\nfr", &error));
	g_assert_no_error(error);

	page = get_as(fx, fx->admin, "/admin/settings");
	g_assert_cmpuint(page.status, ==, 200);
	assert_chosen(page.body, "region.languages.1", "de");
	assert_chosen(page.body, "region.languages.2", "en");
	assert_chosen(page.body, "region.languages.3", "fr");
	assert_chosen(page.body, "region.languages.4", "");
	g_assert_null(strstr(page.body, "name=\"region.languages.5\""));
	assert_lacks(page.body, "name=\"region.languages\"");
	assert_contains(page.body, ">First language</label>");
	assert_contains(page.body, ">Second language</label>");
	assert_contains(page.body, "<option value=\"\">None</option>");
	/* Alphabetical by name, not by code. */
	g_assert_true(strstr(page.body, ">English</option>") < strstr(page.body, ">French</option>"));
	g_assert_true(strstr(page.body, ">French</option>") < strstr(page.body, ">German</option>"));
	assert_lacks(page.body, "Two-letter codes");
	/* The first row is asked for while the audio check is on. */
	assert_contains(page.body, "required=\"required\"");
	axis_test_reply_clear(&page);

	/* Four set: one empty row more. */
	g_assert_true(axis_settings_set(fx->settings, "region.languages", "de\nen\nfr\nes", &error));
	page = get_as(fx, fx->admin, "/admin/settings");
	assert_chosen(page.body, "region.languages.4", "es");
	assert_chosen(page.body, "region.languages.5", "");
	g_assert_null(strstr(page.body, "name=\"region.languages.6\""));
	axis_test_reply_clear(&page);

	/* Eight set: eight rows, no ninth. */
	g_assert_true(axis_settings_set(fx->settings, "region.languages", "en\nde\nfr\nes\nit\nnl\npl\nsv", &error));
	page = get_as(fx, fx->admin, "/admin/settings");
	assert_chosen(page.body, "region.languages.8", "sv");
	g_assert_null(strstr(page.body, "name=\"region.languages.9\""));
	axis_test_reply_clear(&page);
}

/* Spec (settings, region-language-names): two chosen languages are stored
 * as codes in order; a row left at None is left out; a language chosen
 * twice counts once; a code that is not in the list, posted by hand, is
 * refused and nothing is saved; the first row is needed while the audio
 * check is on. */
static void
test_language_save(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *token = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *stored = NULL;
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	token = csrf_for(fx, fx->admin);

	form = form_of("region.languages.1", "fr", "region.languages.2", "", "region.languages.3", "de",
		"region.languages.4", "", NULL);
	reply = post_as(fx, fx->admin, "/admin/settings/region", token, form);
	assert_redirect(&reply, "/admin/settings?done=saved");
	axis_test_reply_clear(&reply);
	stored = stored_list(fx, "region.languages");
	g_assert_cmpstr(stored, ==, "fr,de");

	g_free(form);
	g_free(stored);
	form = form_of("region.languages.1", "en", "region.languages.2", "en", "region.languages.3", "de", NULL);
	reply = post_as(fx, fx->admin, "/admin/settings/region", token, form);
	assert_redirect(&reply, "/admin/settings?done=saved");
	axis_test_reply_clear(&reply);
	stored = stored_list(fx, "region.languages");
	g_assert_cmpstr(stored, ==, "en,de");

	/* A code that is not in the list. */
	g_free(form);
	g_free(stored);
	form = form_of("region.languages.1", "xq", "region.languages.2", "de", NULL);
	reply = post_as(fx, fx->admin, "/admin/settings/region", token, form);
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "holds a language that is not in the list; choose a language from it");
	axis_test_reply_clear(&reply);
	stored = stored_list(fx, "region.languages");
	g_assert_cmpstr(stored, ==, "en,de");

	/* Nothing chosen with the check on: refused; with it off: saved. */
	g_free(form);
	g_free(stored);
	form = form_of("region.languages.1", "", "region.languages.2", "", "region.audio_check", "true", NULL);
	reply = post_as(fx, fx->admin, "/admin/settings/region", token, form);
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "needs a language while the audio check is on");
	axis_test_reply_clear(&reply);
	stored = stored_list(fx, "region.languages");
	g_assert_cmpstr(stored, ==, "en,de");
	g_free(form);
	g_free(stored);
	form = form_of("region.languages.1", "", "region.audio_check", "false", NULL);
	reply = post_as(fx, fx->admin, "/admin/settings/region", token, form);
	assert_redirect(&reply, "/admin/settings?done=saved");
	axis_test_reply_clear(&reply);
	stored = stored_list(fx, "region.languages");
	g_assert_cmpstr(stored, ==, "");
}

/* Spec (settings, region-language-names): a stored code that Axis has no
 * name for is shown as its code and survives a save that does not touch it,
 * also one that changes another row; a code that was not stored is refused. */
static void
test_language_unknown_stored(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *token = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *stored = NULL;
	AxisTestReply reply;
	AxisTestReply page;

	SKIP_WITHOUT_DB(fx);
	token = csrf_for(fx, fx->admin);
	g_assert_true(axis_settings_set(fx->settings, "tv.dubs", "xx\nen", &error));
	g_assert_no_error(error);

	page = get_as(fx, fx->admin, "/admin/settings");
	assert_chosen(page.body, "tv.dubs.1", "xx");
	assert_chosen(page.body, "tv.dubs.2", "en");
	assert_contains(page.body, "<option selected=\"selected\" value=\"xx\">xx</option>");
	axis_test_reply_clear(&page);

	/* Posted back as it is. */
	form = form_of("tv.dubs.1", "xx", "tv.dubs.2", "en", "tv.dubs.3", "", NULL);
	reply = post_as(fx, fx->admin, "/admin/settings/tv", token, form);
	assert_redirect(&reply, "/admin/settings?done=unchanged");
	axis_test_reply_clear(&reply);
	stored = stored_list(fx, "tv.dubs");
	g_assert_cmpstr(stored, ==, "xx,en");

	/* Another row changed. */
	g_free(form);
	g_free(stored);
	form = form_of("tv.dubs.1", "xx", "tv.dubs.2", "de", NULL);
	reply = post_as(fx, fx->admin, "/admin/settings/tv", token, form);
	assert_redirect(&reply, "/admin/settings?done=saved");
	axis_test_reply_clear(&reply);
	stored = stored_list(fx, "tv.dubs");
	g_assert_cmpstr(stored, ==, "xx,de");

	/* A code that was never stored. */
	g_free(form);
	g_free(stored);
	form = form_of("tv.dubs.1", "xx", "tv.dubs.2", "zz", NULL);
	reply = post_as(fx, fx->admin, "/admin/settings/tv", token, form);
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	stored = stored_list(fx, "tv.dubs");
	g_assert_cmpstr(stored, ==, "xx,de");
}

#define ADD(name, func) \
	g_test_add("/web-settings/" name, Fixture, NULL, fixture_setup, func, fixture_teardown)

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	ADD("settings/lists-declared-settings", test_page_lists_declared_settings);
	ADD("settings/markup-in-values-is-escaped", test_markup_in_values_is_escaped);
	ADD("settings/save", test_save_settings);
	ADD("settings/field-errors", test_field_errors_keep_the_other_values);
	ADD("settings/restart-setting", test_restart_setting_says_so);
	ADD("settings/messages-are-fixed", test_messages_are_fixed_keys);
	ADD("settings/secrets", test_secret_settings);
	ADD("settings/secrets-given", test_secret_given);
	ADD("settings/deployment-given", test_deployment_given);
	ADD("settings/unknown-modules", test_unknown_and_unsettable_modules);
	ADD("settings/session-idle", test_session_idle_setting);
	ADD("settings/default-theme", test_default_theme_setting);
	ADD("settings/log-level", test_log_level_setting);
	g_test_add("/web-settings/settings/follow", Fixture, "region", fixture_setup, test_follow, fixture_teardown);
	g_test_add("/web-settings/settings/language-rows", Fixture, "region", fixture_setup, test_language_rows,
		fixture_teardown);
	g_test_add("/web-settings/settings/language-save", Fixture, "region", fixture_setup, test_language_save,
		fixture_teardown);
	g_test_add("/web-settings/settings/language-unknown-stored", Fixture, "region", fixture_setup,
		test_language_unknown_stored, fixture_teardown);

	ADD("access/non-administrator", test_non_administrator_is_refused);
	ADD("access/forged-requests", test_forged_requests_are_refused);

	ADD("modules/page", test_modules_page);
	ADD("modules/switching", test_switching_modules);
	ADD("modules/state-survives-restart", test_page_state_survives_restart);

	ADD("outbound/page", test_outbound_page);
	ADD("schema/page", test_schema_page);
	ADD("database/page", test_database_page);
	ADD("database/disk-full", test_database_disk_full);
	ADD("database/refused", test_database_refused);
	ADD("database/no-answer", test_database_no_answer);
	ADD("helpers/page", test_helpers_page);

	g_test_add("/web/settings/back-to-place", Fixture, NULL, fixture_setup, test_back_to_place, fixture_teardown);

	return g_test_run();
}
