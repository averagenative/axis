/*
 * test-web-requests.c - the requests' pages: Request for an ordinary user,
 * My requests, the Requests page of an administrator, who may read and
 * change what, and the notices
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-request-portal, slice P1; the `requests` and `attention`
 * specifications.)  The daemon's pages run on the test's own main loop, on a
 * port the system gave; the database, the scratch directory and the fixture
 * provider are the test's own.  Three accounts: root (an administrator),
 * robin and sam (ordinary users), each with a session.
 */

#define _GNU_SOURCE

#include <glib.h>
#include <htmx-glib.h>
#include <libsoup/soup.h>
#include <string.h>

#include "axis-test-books.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-plex.h"
#include "axis-test-requests.h"
#include "axis-test-web.h"
#include "core/axis-module-state.h"
#include "meta/axis-meta-tvdb.h"
#include "web/axis-password.h"
#include "web/axis-session-store.h"
#include "web/axis-web.h"
#include "web/axis-web-attention.h"
#include "web/axis-web-auth.h"
#include "web/axis-web-downloads.h"
#include "web/axis-web-hub.h"
#include "web/axis-web-indexers.h"
#include "web/axis-web-jobs.h"
#include "modules/books/axis-books-follows.h"
#include "modules/music/axis-music.h"
#include "web/axis-web-meta.h"
#include "web/axis-web-quality.h"
#include "web/axis-web-settings.h"

/* A library folder whose name no page of a person who asks may show. */
#define FOLDER_MARK "zq-folder-mark"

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
	HtmxServer         *server;
	AxisWebAuth        *auth;
	AxisWeb            *web;
	SoupSession        *session;
	guint16             port;
	gchar              *admin;
	gchar              *robin;
	gchar              *sam;
	gint64              marked_root;
	AxisTestOpenLibrary *library;	/* (nullable) WITH_BOOKS */
	AxisMusic           *music;	/* (nullable) WITH_MUSIC */
	gboolean            real;
} Fixture;

/* The fixture with accounts in the database and a real login (the others
 * have sessions made for the test and no database behind the accounts'
 * pages). */
#define REAL_ACCOUNTS  1
/* The fixture with TheTVDB beside the fixture provider (a stand-in, without
 * its key until the test sets it). */
#define WITH_TVDB      2
/* The fixture with the Books module on, and a stand-in Open Library that
 * answers for books (tests/axis-test-books.h).  Without it the module is
 * there and off, as in a new installation. */
#define WITH_BOOKS     3
/* The fixture with a Music module, on (add-title-search-api: the Defaults
 * card's row for albums added through the API). */
#define WITH_MUSIC     4
#define ADMIN_PASSWORD "a made-up password of the tests"

/* The cookies a reply sets, as a Cookie header's value, added to @have
 * (nullable); a cookie that is being cleared is left out. */
static gchar *
cookies_after(
	AxisTestReply *reply,
	const gchar   *have
){
	GString *cookies = g_string_new(have != NULL ? have : "");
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

/* Logs in through the login page; the session's cookies. */
static gchar *
log_in(
	Fixture     *fx,
	const gchar *username,
	const gchar *password
){
	g_autoptr(GRegex) field = g_regex_new("name=\"_csrf\"[^>]*value=\"([^\"]+)\"|value=\"([^\"]+)\"[^>]*name=\"_csrf\"", 0,
		0, NULL);
	g_autoptr(GMatchInfo) match = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *token = NULL;
	g_autofree gchar *escaped = NULL;
	g_autofree gchar *secret = g_uri_escape_string(password, NULL, TRUE);
	g_autofree gchar *form = NULL;
	AxisTestReply page = axis_test_web_request(fx->session, fx->port, "GET", "/login", NULL, NULL, NULL);
	AxisTestReply reply;
	gchar *cookies;

	g_assert_cmpuint(page.status, ==, 200);
	before = cookies_after(&page, NULL);
	g_assert_true(g_regex_match(field, page.body, 0, &match));
	token = g_match_info_fetch(match, 1);
	if (token == NULL || token[0] == '\0') {
		g_free(token);
		token = g_match_info_fetch(match, 2);
	}
	axis_test_reply_clear(&page);
	escaped = g_uri_escape_string(token, NULL, TRUE);
	form = g_strdup_printf("_csrf=%s&username=%s&password=%s", escaped, username, secret);
	reply = axis_test_web_request(fx->session, fx->port, "POST", "/login", before, NULL, form);
	if (reply.status != 303)
		g_error("login as %s: expected 303, got %u:\n%s", username, reply.status, reply.body);
	cookies = cookies_after(&reply, NULL);
	axis_test_reply_clear(&reply);
	g_assert_cmpstr(cookies, !=, "");
	return cookies;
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
	fx->r = r = axis_test_requests_new();
	if (r == NULL)
		return;
	if (GPOINTER_TO_UINT(data) == WITH_TVDB)
		axis_test_requests_add_tvdb(r);
	if (GPOINTER_TO_UINT(data) == WITH_BOOKS) {
		fx->library = axis_test_openlibrary_new();
		g_assert_true(axis_meta_add_provider(r->meta, &fx->library->info, &error));
	}
	fx->web_settings = axis_web_settings_new(r->settings, r->t->pool);
	fx->meta_ui = axis_web_meta_new(r->meta);
	fx->indexers_ui = axis_web_indexers_new(r->indexers);
	fx->downloads_ui = axis_web_downloads_new(r->downloads, r->t->storage, NULL);
	fx->quality_ui = axis_web_quality_new(r->quality);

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
	if (GPOINTER_TO_UINT(data) == WITH_MUSIC) {
		fx->music = axis_music_new(r->t->pool, r->settings, r->meta, r->indexers, r->downloads, r->t->storage);
		g_assert_true(axis_module_registry_register(fx->registry, axis_music_get_module(), fx->music, &error));
		axis_requests_set_music(r->requests, fx->music);
	}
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

	/* With real accounts: the administrator has a password to log in with,
	 * and the Users page works on the database. */
	fx->real = GPOINTER_TO_UINT(data) == REAL_ACCOUNTS;
	if (fx->real) {
		g_autofree gchar *hash = axis_password_hash(ADMIN_PASSWORD, &error);

		g_assert_no_error(error);
		g_assert_null(strchr(hash, '\''));
		axis_test_requests_n(r, "UPDATE app_user SET password_hash = '%s' WHERE username = 'root' RETURNING id", hash);
	}

	fx->server = htmx_server_new();
	g_assert_true(htmx_server_listen_on(fx->server, "127.0.0.1", 0, &error));
	fx->auth = axis_web_auth_new(fx->real ? r->t->pool : NULL, "", AXIS_SECURE_COOKIES_AUTO, &error);
	g_assert_no_error(error);
	fx->web = axis_web_new(fx->server, fx->registry, fx->auth);
	axis_web_hub_install(fx->hub, fx->web, fx->auth);
	g_assert_true(htmx_server_start(fx->server, &error));
	g_assert_true(axis_module_registry_start_all(fx->registry, &error));
	if (fx->library != NULL)
		g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_BOOKS_MODULE_ID, TRUE, &error));
	if (fx->music != NULL)
		g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_MUSIC_MODULE_ID, TRUE, &error));
	g_assert_no_error(error);
	/* The sessions' accounts are the database's, by their ids: the first
	 * three accounts of each, made in the same order. */
	g_assert_cmpint(r->admin, ==, 1);
	g_assert_cmpint(r->robin, ==, 2);
	g_assert_cmpint(r->sam, ==, 3);
	fx->port = axis_test_web_port(fx->server);
	fx->session = soup_session_new_with_options("timeout", 30, "idle-timeout", 30, NULL);
	if (fx->real) {
		fx->admin = log_in(fx, "root", ADMIN_PASSWORD);
	} else {
		fx->admin = axis_web_auth_open_test_session(fx->auth, "root", AXIS_USER_ROLE_ADMIN);
		fx->robin = axis_web_auth_open_test_session(fx->auth, "robin", AXIS_USER_ROLE_USER);
		fx->sam = axis_web_auth_open_test_session(fx->auth, "sam", AXIS_USER_ROLE_USER);
	}
	fx->marked_root = axis_test_library_add_root(r->t, r->volume_id, r->disk, FOLDER_MARK, AXIS_MEDIA_MOVIES);

	/* A search for films finds five of the made-up ones. */
	set_route(fx, "/search/film", "{\"results\":["
		"{\"id\":\"" AXIS_TEST_REQUESTS_ORCHARD "\",\"kind\":\"film\",\"title\":\"The Lantern Orchard\",\"year\":2019},"
		"{\"id\":\"" AXIS_TEST_REQUESTS_LEDGER "\",\"kind\":\"film\",\"title\":\"Saltmarsh Ledger\",\"year\":2015},"
		"{\"id\":\"" AXIS_TEST_REQUESTS_KILN "\",\"kind\":\"film\",\"title\":\"Paper Kiln\",\"year\":2011},"
		"{\"id\":\"" AXIS_TEST_REQUESTS_BELLS "\",\"kind\":\"film\",\"title\":\"Quarry Bells\",\"year\":2008},"
		"{\"id\":\"" AXIS_TEST_REQUESTS_COMPASS "\",\"kind\":\"film\",\"title\":\"Tin Compass\",\"year\":2021}]}");
	set_route(fx, "/search/series", "{\"results\":[]}");
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	if (fx->r == NULL) {
		axis_test_log_reset();
		return;
	}
	g_object_unref(fx->session);
	htmx_server_stop(fx->server);
	if (fx->real)
		axis_web_auth_stop(fx->auth);
	axis_web_stop(fx->web);
	axis_web_jobs_stop(fx->jobs);
	axis_requests_stop(fx->r->requests);
	axis_movies_stop(fx->r->movies);
	axis_tv_stop(fx->r->tv);
	axis_books_stop(fx->r->books);
	if (fx->music != NULL)
		axis_music_stop(fx->music);
	axis_web_meta_stop(fx->meta_ui);
	axis_web_downloads_stop(fx->downloads_ui);
	axis_web_indexers_stop(fx->indexers_ui);
	axis_web_quality_stop(fx->quality_ui);
	axis_module_registry_stop_all(fx->registry);
	axis_web_settings_stop(fx->web_settings);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_web_free(fx->web);
	axis_web_hub_free(fx->hub);
	axis_web_jobs_free(fx->jobs);
	axis_web_auth_free(fx->auth);
	g_object_unref(fx->server);
	axis_module_registry_free(fx->registry);
	axis_web_quality_free(fx->quality_ui);
	axis_web_downloads_free(fx->downloads_ui);
	axis_web_indexers_free(fx->indexers_ui);
	axis_web_meta_free(fx->meta_ui);
	axis_web_settings_free(fx->web_settings);
	g_free(fx->admin);
	g_free(fx->robin);
	g_free(fx->sam);
	if (fx->music != NULL) {
		axis_requests_set_music(fx->r->requests, NULL);
		axis_music_unref(fx->music);
	}
	axis_test_requests_free(fx->r);
	axis_test_openlibrary_free(fx->library);
	axis_test_log_reset();
}

AXIS_TEST_DB_CASES(Fixture, fx->r != NULL)

/* ── Helpers ────────────────────────────────────────────────────── */

#define Q(...) axis_test_requests_q(fx->r, __VA_ARGS__)
#define N(...) axis_test_requests_n(fx->r, __VA_ARGS__)

static AxisTestReply
get_as(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *path
){
	return axis_test_web_request(fx->session, fx->port, "GET", path, cookie, NULL, NULL);
}

/* A form posted from a page the user has open: its CSRF token from there
 * (@token_from NULL: no token). */
static AxisTestReply
post_as(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *token_from,
	const gchar *path,
	const gchar *form
){
	g_autofree gchar *token = NULL;
	g_autofree gchar *escaped = NULL;
	g_autofree gchar *body = NULL;

	if (token_from != NULL) {
		AxisTestReply opened = get_as(fx, cookie, token_from);

		token = axis_test_web_csrf_token(opened.body);
		axis_test_reply_clear(&opened);
	}
	escaped = token != NULL ? g_uri_escape_string(token, NULL, TRUE) : g_strdup("");
	body = g_strdup_printf("_csrf=%s%s%s", escaped, form != NULL && form[0] != '\0' ? "&" : "",
		form != NULL ? form : "");
	return axis_test_web_request(fx->session, fx->port, "POST", path, cookie, NULL, body);
}

static void
assert_contains(
	const gchar *haystack,
	const gchar *needle
){
	g_autofree gchar *plain = haystack != NULL ? axis_test_web_unbroken(haystack) : NULL;

	if (plain == NULL || strstr(plain, needle) == NULL)
		g_error("expected to find '%s' in:\n%s\n(expected to find '%s')", needle, haystack != NULL ? haystack : "(null)",
			needle);
}

static void
assert_lacks(
	const gchar *haystack,
	const gchar *needle
){
	g_autofree gchar *plain = haystack != NULL ? axis_test_web_unbroken(haystack) : NULL;

	if (plain != NULL && strstr(plain, needle) != NULL)
		g_error("did not expect '%s' in:\n%s\n(did not expect '%s')", needle, haystack, needle);
}

static void
assert_csp_clean(const gchar *body)
{
	g_autoptr(GRegex) inline_script = g_regex_new("<script(?![^>]*\\ssrc=)", 0, 0, NULL);
	g_autoptr(GRegex) handler = g_regex_new("<[a-zA-Z][^>]*\\son[a-z]+=", 0, 0, NULL);

	assert_lacks(body, "style=\"");
	assert_lacks(body, "<style");
	g_assert_false(g_regex_match(inline_script, body, 0, NULL));
	g_assert_false(g_regex_match(handler, body, 0, NULL));
	assert_lacks(body, "javascript:");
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

static gchar *
title_path(gint64 title)
{
	return g_strdup_printf("/title/%" G_GINT64_FORMAT, title);
}

/* Asks for a movie through the model; the request's public identifier. */
static gchar *
ask_movie(
	Fixture *fx,
	gint64   user,
	gint64   title
){
	g_autoptr(GError) error = NULL;
	AxisRequestMade made;
	AxisRequestAsk ask;
	gchar *id;

	memset(&ask, 0, sizeof(ask));
	ask.user_id = user;
	ask.title_id = title;
	ask.kind = AXIS_REQUEST_MOVIE;
	g_assert_true(axis_requests_ask(fx->r->requests, &ask, &made, &error));
	g_assert_no_error(error);
	g_assert_cmpint(made.outcome, ==, AXIS_REQUEST_MADE);
	id = g_strdup(made.public_id);
	axis_request_made_clear(&made);
	return id;
}

/* The state a title's card on a list of results reads: the name in the class
 * of the first request mark after the link to the title. */
/* The card of @title on @page, from its <article> to its end. */
static gchar *
card_of(
	const gchar *page,
	gint64       title
){
	g_autofree gchar *link = g_strdup_printf("/title/%" G_GINT64_FORMAT, title);
	const gchar *at = strstr(page, link);
	const gchar *start = at;
	const gchar *end;

	g_assert_nonnull(at);
	while (start > page && strncmp(start, "<article", 8) != 0)
		start--;
	end = strstr(at, "</article>");
	g_assert_nonnull(end);
	return g_strndup(start, (gsize)(end - start));
}

/* How many state marks (the Movies or TV module's, the requests') a card has. */
static guint
card_marks(const gchar *card)
{
	const gchar *at = card;
	guint n = 0;

	while ((at = strstr(at, "-mark ")) != NULL) {
		n++;
		at++;
	}
	return n;
}

/* The request state a card shows (the end of its request-mark- class), or
 * %NULL when it shows none. */
static gchar *
card_state(
	const gchar *page,
	gint64       title
){
	g_autofree gchar *card = card_of(page, title);
	const gchar *mark = strstr(card, "request-mark-");
	const gchar *end;

	if (mark == NULL)
		return NULL;
	mark += strlen("request-mark-");
	end = mark;
	while (g_ascii_isalpha(*end))
		end++;
	return g_strndup(mark, end - mark);
}

/* ── Asking ─────────────────────────────────────────────────────── */

/*
 * Scenarios: An ordinary user asks (from a search result's card and from the
 * title's page; a Discover card draws the same piece); An ordinary user still
 * cannot add; A forged request post; A request cannot choose; No episodes and
 * nothing typed (the form's part).
 */
static void
test_user_asks(Fixture *fx, gconstpointer data)
{
	static const gchar *const extras[] = {
		"root=1", "profile=1", "quality_profile=1", "monitor=all", "monitored=yes", "episode=3", "note=please",
		"season-1x=yes", "user=1", "requested_by=1", "availability=announced", "search=yes"
	};
	gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);
	g_autofree gchar *page_path = title_path(orchard);
	g_autofree gchar *form = g_strdup_printf("title=%" G_GINT64_FORMAT "&kind=movie", orchard);
	g_autofree gchar *add = g_strdup_printf("title=%" G_GINT64_FORMAT "&profile=%" G_GINT64_FORMAT "&root=%"
		G_GINT64_FORMAT "&availability=released&monitored=yes&search=yes", orchard, fx->r->profile_id,
		fx->r->films_root);
	AxisTestReply reply;
	guint i;

	/* The title's page: its state, and Request where an administrator has
	 * Add. */
	reply = get_as(fx, fx->robin, page_path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Can be requested");
	assert_contains(reply.body, "action=\"/requests\"");
	assert_contains(reply.body, ">Request<");
	assert_lacks(reply.body, "Add to Movies");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, page_path);
	assert_contains(reply.body, "Can be requested");
	assert_lacks(reply.body, "action=\"/requests\"");
	axis_test_reply_clear(&reply);
	/* A card of the search results. */
	reply = get_as(fx, fx->robin, "/search?q=lantern");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The Lantern Orchard");
	assert_contains(reply.body, "action=\"/requests\"");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);

	/* An ordinary user still cannot add. */
	reply = post_as(fx, fx->robin, page_path, "/films", add);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM movie"), ==, 0);

	/* Without the session's CSRF token. */
	reply = post_as(fx, fx->robin, NULL, "/requests", form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	/* Without a session at all. */
	reply = axis_test_web_request(fx->session, fx->port, "POST", "/requests", NULL, NULL, form);
	g_assert_cmpuint(reply.status, !=, 200);
	g_assert_cmpuint(reply.status, <, 500);
	axis_test_reply_clear(&reply);
	/* With a field that is not a title, a kind or seasons: refused whole. */
	for (i = 0; i < G_N_ELEMENTS(extras); i++) {
		g_autofree gchar *with = g_strdup_printf("%s&%s", form, extras[i]);

		reply = post_as(fx, fx->robin, page_path, "/requests", with);
		g_assert_cmpuint(reply.status, ==, 400);
		axis_test_reply_clear(&reply);
	}
	/* Seasons for a movie, no kind, no title, a title that is no number. */
	reply = post_as(fx, fx->robin, page_path, "/requests", "title=1&kind=movie&seasons=all");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->robin, page_path, "/requests", "title=1");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->robin, page_path, "/requests", "kind=movie&title=1%20OR%201%3D1");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM request"), ==, 0);

	/* Asked: a waiting request in their name, and no movie was added. */
	reply = post_as(fx, fx->robin, page_path, "/requests", form);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=requested");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE requested_by = %" G_GINT64_FORMAT " AND title_id = %"
		G_GINT64_FORMAT " AND kind = 'movie' AND decision = 'waiting'", fx->r->robin, orchard), ==, 1);
	g_assert_cmpint(N("SELECT count(*) FROM movie"), ==, 0);
	g_assert_cmpint(N("SELECT count(*) FROM job"), ==, 0);
	reply = get_as(fx, fx->robin, page_path);
	assert_contains(reply.body, "Requested");
	assert_contains(reply.body, "You asked for it");
	assert_lacks(reply.body, "action=\"/requests\"");
	axis_test_reply_clear(&reply);
	/* Asked twice: one request. */
	reply = post_as(fx, fx->robin, page_path, "/requests", form);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=request_unchanged");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM request"), ==, 1);
}

/* Scenarios: What is left is shown; My requests; An ordinary user; Nothing of
 * the engine's inner workings; Another person's request by its identifier. */
static void
test_mine(Fixture *fx, gconstpointer data)
{
	gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);
	gint64 ledger = film(fx, AXIS_TEST_REQUESTS_LEDGER);
	gint64 kiln = film(fx, AXIS_TEST_REQUESTS_KILN);
	gint64 bells = film(fx, AXIS_TEST_REQUESTS_BELLS);
	g_autofree gchar *r1 = ask_movie(fx, fx->r->robin, orchard);
	g_autofree gchar *r2 = ask_movie(fx, fx->r->robin, ledger);
	g_autofree gchar *r3 = ask_movie(fx, fx->r->robin, kiln);
	g_autofree gchar *s1 = ask_movie(fx, fx->r->sam, bells);
	g_autofree gchar *s2 = ask_movie(fx, fx->r->sam, film(fx, AXIS_TEST_REQUESTS_COMPASS));
	g_autofree gchar *profile_name = Q("SELECT name FROM quality_profile WHERE id = %" G_GINT64_FORMAT,
		fx->r->profile_id);
	g_autofree gchar *own = g_strdup_printf("/requests/%s", r1);
	g_autofree gchar *others = g_strdup_printf("/requests/%s", s2);
	g_autofree gchar *withdraw_others = g_strdup_printf("/requests/%s/withdraw", s2);
	g_autofree gchar *unfollow_others = g_strdup_printf("/requests/%s/unfollow", s2);
	g_autofree gchar *follow = g_strdup_printf("title=%" G_GINT64_FORMAT "&kind=movie", bells);
	g_autofree gchar *unknown_body = NULL;
	g_autofree gchar *unknown_withdraw = NULL;
	g_autofree gchar *unknown_unfollow = NULL;
	g_autoptr(GError) error = NULL;
	gboolean added = FALSE;
	AxisTestReply reply;
	gint64 movie;
	gint64 grab;

	/* robin follows one of sam's. */
	reply = post_as(fx, fx->robin, "/requests", "/requests", follow);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=request_followed");
	axis_test_reply_clear(&reply);
	/* One of robin's is approved into a folder and with a profile whose
	 * names no page of robin's may show, downloads, fails and downloads. */
	g_assert_true(axis_requests_approve(fx->r->requests, r1, "root", fx->marked_root, fx->r->profile_id, &added, &error));
	g_assert_no_error(error);
	g_assert_true(added);
	movie = N("SELECT id FROM movie WHERE title_id = %" G_GINT64_FORMAT, orchard);
	axis_test_requests_movie_grab(fx->r, movie, "failed");
	grab = axis_test_requests_movie_grab(fx->r, movie, NULL);
	g_assert_cmpint(grab, >, 0);
	g_assert_true(axis_requests_decline(fx->r->requests, r2, "root", "Too <b>long</b> & \"loud\"", FALSE, &error));
	g_assert_no_error(error);

	reply = get_as(fx, fx->robin, "/requests");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "My requests");
	/* Three asked of five, and the ceiling that withdrawing does not give
	 * back. */
	assert_contains(reply.body, "Movies: 2 of 5 left this week.");
	assert_contains(reply.body, "Seasons of series: 5 of 5 left this week.");
	assert_contains(reply.body, "you can make at most 100 requests in 24 hours");
	/* Those three and the one followed; none of sam's others. */
	assert_contains(reply.body, "The Lantern Orchard");
	assert_contains(reply.body, "Saltmarsh Ledger");
	assert_contains(reply.body, "Paper Kiln");
	assert_contains(reply.body, "Quarry Bells");
	assert_contains(reply.body, "You follow it.");
	assert_lacks(reply.body, "Tin Compass");
	assert_lacks(reply.body, s2);
	assert_contains(reply.body, "Downloading");
	/* The reason, as text. */
	assert_contains(reply.body, "Reason: Too &lt;b&gt;long&lt;/b&gt; &amp; ");
	assert_lacks(reply.body, "<b>long</b>");
	/* No control to approve or decline, and nothing of the inner workings. */
	assert_lacks(reply.body, "/approve");
	assert_lacks(reply.body, "/decline");
	assert_lacks(reply.body, "/retry");
	assert_lacks(reply.body, "/requests/people");
	assert_lacks(reply.body, "/requests/defaults");
	assert_lacks(reply.body, FOLDER_MARK);
	assert_lacks(reply.body, profile_name);
	assert_lacks(reply.body, "Made.Up.Release");
	assert_lacks(reply.body, "MADEUP");
	assert_lacks(reply.body, ".mkv");
	assert_lacks(reply.body, "usenet");
	assert_contains(reply.body, "/withdraw");
	assert_contains(reply.body, "/unfollow");
	assert_csp_clean(reply.body);
	axis_test_web_assert_tables(reply.body);
	axis_test_reply_clear(&reply);
	/* The download failed for good and nothing is in flight. */
	N("UPDATE movie_grab SET closed_at = now(), close_reason = 'failed' WHERE id = %" G_GINT64_FORMAT " RETURNING id",
		grab);
	reply = get_as(fx, fx->robin, own);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Failed: A download failed. Axis is looking again.");
	assert_lacks(reply.body, FOLDER_MARK);
	assert_lacks(reply.body, profile_name);
	assert_lacks(reply.body, "Made.Up.Release");
	assert_lacks(reply.body, "/approve");
	axis_test_reply_clear(&reply);

	/* Another person's request by its identifier: the answer of one that was
	 * never issued, to read and to change. */
	reply = get_as(fx, fx->robin, "/requests/AAAAAAAAAAAAAAAAAAAAAA");
	g_assert_cmpuint(reply.status, ==, 404);
	unknown_body = g_strdup(reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->robin, others);
	g_assert_cmpuint(reply.status, ==, 404);
	g_assert_cmpstr(reply.body, ==, unknown_body);
	assert_lacks(reply.body, "Tin Compass");
	axis_test_reply_clear(&reply);
	/* To change: the same status and body as a change of one never issued. */
	reply = post_as(fx, fx->robin, "/requests", "/requests/AAAAAAAAAAAAAAAAAAAAAA/withdraw", "");
	g_assert_cmpuint(reply.status, ==, 404);
	unknown_withdraw = g_strdup(reply.body);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->robin, "/requests", withdraw_others, "");
	g_assert_cmpuint(reply.status, ==, 404);
	g_assert_cmpstr(reply.body, ==, unknown_withdraw);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->robin, "/requests", "/requests/AAAAAAAAAAAAAAAAAAAAAA/unfollow", "");
	g_assert_cmpuint(reply.status, ==, 404);
	unknown_unfollow = g_strdup(reply.body);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->robin, "/requests", unfollow_others, "");
	g_assert_cmpuint(reply.status, ==, 404);
	g_assert_cmpstr(reply.body, ==, unknown_unfollow);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE public_id = '%s' AND decision = 'waiting'", s2), ==, 1);
	/* An administrator reads any. */
	reply = get_as(fx, fx->admin, others);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Tin Compass");
	axis_test_reply_clear(&reply);

	/* Withdrawing their own, with the token; never without. */
	{
		g_autofree gchar *withdraw = g_strdup_printf("/requests/%s/withdraw", r3);

		reply = post_as(fx, fx->robin, NULL, withdraw, "");
		g_assert_cmpuint(reply.status, ==, 403);
		axis_test_reply_clear(&reply);
		g_assert_cmpint(N("SELECT count(*) FROM request WHERE public_id = '%s' AND decision = 'waiting'", r3), ==, 1);
		reply = post_as(fx, fx->robin, "/requests", withdraw, "");
		g_assert_cmpuint(reply.status, ==, 303);
		axis_test_reply_clear(&reply);
		g_assert_cmpint(N("SELECT count(*) FROM request WHERE public_id = '%s' AND decision = 'withdrawn'", r3), ==, 1);
		/* Not twice, and not one that was approved. */
		reply = post_as(fx, fx->robin, "/requests", withdraw, "");
		g_assert_cmpuint(reply.status, ==, 409);
		axis_test_reply_clear(&reply);
	}
	(void)s1;
}

/* ── Deciding ───────────────────────────────────────────────────── */

/* Scenarios: Not an administrator; No defaults yet; The waiting list; A
 * decline has a reason (through the page). */
static void
test_decide(Fixture *fx, gconstpointer data)
{
	gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);
	gint64 ledger = film(fx, AXIS_TEST_REQUESTS_LEDGER);
	gint64 kiln = film(fx, AXIS_TEST_REQUESTS_KILN);
	gint64 bells = film(fx, AXIS_TEST_REQUESTS_BELLS);
	g_autofree gchar *first = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *third = NULL;
	g_autofree gchar *decided = NULL;
	g_autofree gchar *approve = NULL;
	g_autofree gchar *decline = NULL;
	g_autofree gchar *one = NULL;
	g_autofree gchar *placed = g_strdup_printf("root=%" G_GINT64_FORMAT "&profile=%" G_GINT64_FORMAT, fx->r->films_root,
		fx->r->profile_id);
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;

	/* Three wait, made a minute apart; one was decided. */
	decided = ask_movie(fx, fx->r->robin, bells);
	g_assert_true(axis_requests_decline(fx->r->requests, decided, "root", "Not for this library", FALSE, &error));
	first = ask_movie(fx, fx->r->robin, orchard);
	axis_requests_set_clock(fx->r->requests, AXIS_TEST_REQUESTS_NOW_US + G_TIME_SPAN_MINUTE);
	second = ask_movie(fx, fx->r->sam, ledger);
	axis_requests_set_clock(fx->r->requests, AXIS_TEST_REQUESTS_NOW_US + 2 * G_TIME_SPAN_MINUTE);
	third = ask_movie(fx, fx->r->robin, kiln);
	approve = g_strdup_printf("/requests/%s/approve", first);
	decline = g_strdup_printf("/requests/%s/decline", second);
	one = g_strdup_printf("/requests/%s", first);

	/* Not an administrator: 403, and the request still waits. */
	reply = post_as(fx, fx->robin, "/requests", approve, placed);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->robin, "/requests", decline, "reason=No");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->robin, "/requests", "/requests/defaults", "movies_root=1");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->robin, "/requests/people");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE decision = 'waiting'"), ==, 3);
	g_assert_cmpint(N("SELECT count(*) FROM movie"), ==, 0);

	/* The Requests page of an administrator: the waiting ones first, the
	 * oldest at the top, each saying who asked and what an approval would
	 * look for. */
	reply = get_as(fx, fx->admin, "/requests");
	g_assert_cmpuint(reply.status, ==, 200);
	{
		g_autofree gchar *row1 = g_strdup_printf("id=\"request-%s\"", first);
		g_autofree gchar *row2 = g_strdup_printf("id=\"request-%s\"", second);
		g_autofree gchar *row3 = g_strdup_printf("id=\"request-%s\"", third);
		g_autofree gchar *row4 = g_strdup_printf("id=\"request-%s\"", decided);
		const gchar *p1 = strstr(reply.body, row1);
		const gchar *p2 = strstr(reply.body, row2);
		const gchar *p3 = strstr(reply.body, row3);
		const gchar *p4 = strstr(reply.body, row4);

		g_assert_nonnull(p1);
		g_assert_nonnull(p2);
		g_assert_nonnull(p3);
		g_assert_nonnull(p4);
		g_assert_true(p1 < p2 && p2 < p3 && p3 < p4);
	}
	assert_contains(reply.body, "Waiting for you");
	assert_contains(reply.body, "robin, ");
	assert_contains(reply.body, "sam, ");
	assert_contains(reply.body, "An approval looks for 1 movie.");
	/* Its state cell has sentences: on a phone it takes its own line. */
	assert_contains(reply.body, "state-detail");
	assert_contains(reply.body, "Not for this library");
	/* No defaults yet: the approval asks for the folder and the profile. */
	assert_contains(reply.body, "name=\"root\"");
	assert_contains(reply.body, "name=\"profile\"");
	assert_contains(reply.body, "Choose a folder");
	assert_contains(reply.body, "Choose a profile");
	assert_csp_clean(reply.body);
	axis_test_web_assert_tables(reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, one);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Choose a folder");
	assert_contains(reply.body, "The Lantern Orchard");
	axis_test_reply_clear(&reply);
	/* Nothing is approved until both are chosen. */
	reply = post_as(fx, fx->admin, "/requests", approve, "");
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "Choose a library folder and a quality profile");
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *only_root = g_strdup_printf("root=%" G_GINT64_FORMAT, fx->r->films_root);

		reply = post_as(fx, fx->admin, "/requests", approve, only_root);
		g_assert_cmpuint(reply.status, ==, 400);
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE decision = 'waiting'"), ==, 3);
	/* Without the CSRF token: refused. */
	reply = post_as(fx, fx->admin, NULL, approve, placed);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM movie"), ==, 0);

	/* Approved with both. */
	reply = post_as(fx, fx->admin, "/requests", approve, placed);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=approved");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM movie WHERE title_id = %" G_GINT64_FORMAT " AND root_id = %" G_GINT64_FORMAT,
		orchard, fx->r->films_root), ==, 1);
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE public_id = '%s' AND decision = 'approved'"
		" AND decided_by = 'root'", first), ==, 1);
	/* Decided once. */
	reply = post_as(fx, fx->admin, "/requests", approve, placed);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "already decided");
	axis_test_reply_clear(&reply);

	/* Declined: a reason is needed, at most 300 characters, and it may close
	 * the title. */
	reply = post_as(fx, fx->admin, "/requests", decline, "reason=");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *fill = g_strnfill(301, 'x');
		g_autofree gchar *too_long = g_strconcat("reason=", fill, NULL);

		reply = post_as(fx, fx->admin, "/requests", decline, too_long);
		g_assert_cmpuint(reply.status, ==, 400);
		/* What was typed is not sent back. */
		assert_lacks(reply.body, "xxxxxxxxxx");
		axis_test_reply_clear(&reply);
	}
	reply = post_as(fx, fx->admin, "/requests", decline, "reason=Not%20for%20this%20library&close=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE public_id = '%s' AND decision = 'declined'"
		" AND decline_reason = 'Not for this library'", second), ==, 1);
	g_assert_cmpint(N("SELECT count(*) FROM request_closed_title WHERE title_id = %" G_GINT64_FORMAT, ledger), ==, 1);
	/* Closed: the title's page says so, and a request is refused. */
	{
		g_autofree gchar *page_path = title_path(ledger);
		g_autofree gchar *form = g_strdup_printf("title=%" G_GINT64_FORMAT "&kind=movie", ledger);
		g_autofree gchar *open = g_strdup_printf("/requests/titles/%" G_GINT64_FORMAT "/open", ledger);

		reply = get_as(fx, fx->robin, page_path);
		assert_contains(reply.body, "Closed to requests");
		assert_lacks(reply.body, "action=\"/requests\"");
		axis_test_reply_clear(&reply);
		reply = post_as(fx, fx->robin, page_path, "/requests", form);
		g_assert_cmpuint(reply.status, ==, 409);
		assert_contains(reply.body, "closed to requests");
		axis_test_reply_clear(&reply);
		reply = post_as(fx, fx->robin, page_path, open, "");
		g_assert_cmpuint(reply.status, ==, 403);
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->admin, "/requests");
		assert_contains(reply.body, "Closed to requests");
		assert_contains(reply.body, open);
		axis_test_reply_clear(&reply);
		reply = post_as(fx, fx->admin, "/requests", open, "");
		g_assert_cmpuint(reply.status, ==, 303);
		axis_test_reply_clear(&reply);
		g_assert_cmpint(N("SELECT count(*) FROM request_closed_title"), ==, 0);
		reply = post_as(fx, fx->robin, page_path, "/requests", form);
		g_assert_cmpuint(reply.status, ==, 303);
		axis_test_reply_clear(&reply);
		/* Asked again: the Requests page says it was declined before. */
		reply = get_as(fx, fx->admin, "/requests");
		assert_contains(reply.body, "It was declined once before.");
		axis_test_reply_clear(&reply);
	}
}

/* Scenarios: The folder is gone; Tried again (through the pages). */
static void
test_try_again(Fixture *fx, gconstpointer data)
{
	gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);
	g_autofree gchar *id = ask_movie(fx, fx->r->robin, orchard);
	g_autofree gchar *approve = g_strdup_printf("/requests/%s/approve", id);
	g_autofree gchar *retry = g_strdup_printf("/requests/%s/retry", id);
	g_autofree gchar *own = g_strdup_printf("/requests/%s", id);
	g_autofree gchar *gone = g_strdup_printf("root=987654&profile=%" G_GINT64_FORMAT, fx->r->profile_id);
	g_autofree gchar *good = g_strdup_printf("root=%" G_GINT64_FORMAT, fx->r->films_root);
	AxisTestReply reply;

	reply = post_as(fx, fx->admin, "/requests", approve, gone);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=approved_not_added");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM movie"), ==, 0);
	reply = get_as(fx, fx->admin, "/requests");
	assert_contains(reply.body, "The library folder chosen for it no longer exists.");
	assert_contains(reply.body, "Try adding it again");
	assert_contains(reply.body, retry);
	axis_test_reply_clear(&reply);
	/* The person who asked sees that it could not be added, and not why. */
	reply = get_as(fx, fx->robin, own);
	assert_contains(reply.body, "Failed: The title could not be added.");
	assert_lacks(reply.body, "library folder");
	assert_lacks(reply.body, retry);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->robin, "/requests", retry, good);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);

	reply = post_as(fx, fx->admin, "/requests", retry, good);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=retried");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM movie WHERE title_id = %" G_GINT64_FORMAT, orchard), ==, 1);
	g_assert_cmpint(N("SELECT count(*) FROM job WHERE kind = 'movies.search'"), ==, 1);
	/* Added and in Axis: a crafted "Try adding it again" changes
	 * nothing. */
	reply = post_as(fx, fx->admin, "/requests", retry, good);
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM job WHERE kind = 'movies.search'"), ==, 1);

	/* Removed from Axis by an administrator: closed, and the person who
	 * asked is told so; the title can be requested again. */
	{
		g_autoptr(GError) error = NULL;
		g_autofree gchar *page_path = title_path(orchard);

		g_assert_true(axis_movies_remove(fx->r->movies, N("SELECT id FROM movie WHERE title_id = %" G_GINT64_FORMAT,
			orchard), "root", &error));
		g_assert_no_error(error);
		reply = get_as(fx, fx->robin, "/requests");
		assert_contains(reply.body, "Removed from Axis");
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->robin, page_path);
		assert_contains(reply.body, "Can be requested");
		assert_contains(reply.body, "action=\"/requests\"");
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->admin, "/requests");
		assert_contains(reply.body, "Removed from Axis");
		assert_lacks(reply.body, retry);
		axis_test_reply_clear(&reply);
	}
}

/* A made-up series of the fixture provider (@id) that names TheTVDB @tvdb:
 * one season of two aired episodes at both; its stored title. */
static gint64
series_at_both(
	Fixture     *fx,
	const gchar *id,
	const gchar *tvdb,
	const gchar *name
){
	g_autofree gchar *path = g_strdup_printf("/title/series/%s", id);
	g_autofree gchar *record = g_strdup_printf("{\"id\":\"%s\",\"kind\":\"series\",\"title\":\"%s\",\"year\":2022,"
		"\"status\":\"ended\",\"runtime\":24,\"overview\":\"A made-up series.\",\"ids\":{\"tvdb\":\"%s\"},"
		"\"seasons\":[{\"number\":1,\"name\":\"Season 1\",\"air_date\":\"2022-02-01\",\"episodes\":2}]}", id, name,
		tvdb);
	g_autofree gchar *season_path = g_strdup_printf("/title/series/%s/season/1", id);
	g_autofree gchar *season = g_strdup_printf("{\"number\":1,\"name\":\"Season 1\",\"episodes\":["
		"{\"number\":1,\"id\":\"%s01\",\"name\":\"Low Bollard\",\"air_date\":\"2022-02-01\",\"runtime\":24},"
		"{\"number\":2,\"id\":\"%s02\",\"name\":\"High Bollard\",\"air_date\":\"2022-02-08\",\"runtime\":24}]}",
		id, id);
	g_autofree gchar *order_path = g_strdup_printf("/v4/series/%s/episodes/official/eng", tvdb);
	g_autofree gchar *order = g_strdup_printf("{\"status\":\"success\",\"data\":{\"id\":%s,\"episodes\":["
		"{\"id\":%s001,\"seriesId\":%s,\"name\":\"Low Bollard\",\"aired\":\"2022-02-01\",\"runtime\":24,"
		"\"seasonNumber\":1,\"number\":1,\"absoluteNumber\":1},"
		"{\"id\":%s002,\"seriesId\":%s,\"name\":\"High Bollard\",\"aired\":\"2022-02-08\",\"runtime\":24,"
		"\"seasonNumber\":1,\"number\":2,\"absoluteNumber\":2}]},\"links\":{\"prev\":null,\"next\":null}}",
		tvdb, tvdb, tvdb, tvdb, tvdb);

	set_route(fx, path, record);
	set_route(fx, season_path, season);
	axis_test_tvdb_set_answer(fx->r->tvdb, order_path, "page=0", order);
	return series(fx, id);
}

/* Robin asks for every season of @title through the page; the request's
 * public identifier. */
static gchar *
ask_whole_series(
	Fixture *fx,
	gint64   title
){
	g_autofree gchar *form = g_strdup_printf("title=%" G_GINT64_FORMAT "&kind=series&seasons=all", title);
	g_autofree gchar *page = title_path(title);
	AxisTestReply reply = post_as(fx, fx->robin, page, "/requests", form);

	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	return Q("SELECT public_id FROM request WHERE title_id = %" G_GINT64_FORMAT, title);
}

/*
 * tvdb-keys-and-default-source: new series are to follow TheTVDB's aired
 * order, and TheTVDB refuses every request when a series request is
 * approved: the request is approved and its series not added, the Requests
 * page says why and offers the two ways out the Add form offers (try again;
 * add it with TMDb's numbering), and Needs attention counts it.  Tried again
 * once TheTVDB answers, the series follows TheTVDB; added with TMDb's
 * numbering, it follows TMDb's.
 */
static void
test_tvdb_order_missing(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 quay = series_at_both(fx, "361", "81081", "Bellwether Quay");
	gint64 reach = series_at_both(fx, "362", "81082", "Bellwether Reach");
	g_autofree gchar *first = ask_whole_series(fx, quay);
	g_autofree gchar *second = ask_whole_series(fx, reach);
	g_autofree gchar *placement = g_strdup_printf("root=%" G_GINT64_FORMAT "&profile=%" G_GINT64_FORMAT,
		fx->r->series_root, fx->r->profile_id);
	g_autofree gchar *with_tmdb = g_strdup_printf("%s&numbering=tmdb", placement);
	g_autofree gchar *with_other = g_strdup_printf("%s&numbering=other", placement);
	const gchar *const ids[] = { first, second };
	AxisTestReply reply;
	guint i;

	g_assert_true(axis_settings_set(fx->r->settings, AXIS_META_TVDB_SETTING_KEY, AXIS_TEST_TVDB_KEY, &error));
	g_assert_true(axis_settings_set(fx->r->settings, AXIS_TV_SETTING_NEW_SOURCE, "tvdb", &error));
	g_assert_no_error(error);
	axis_test_tvdb_expire(fx->r->tvdb, 1000);
	for (i = 0; i < G_N_ELEMENTS(ids); i++) {
		g_autofree gchar *approve = g_strdup_printf("/requests/%s/approve", ids[i]);

		reply = post_as(fx, fx->admin, "/requests", approve, placement);
		g_assert_cmpuint(reply.status, ==, 303);
		assert_contains(axis_test_reply_header(&reply, "Location"), "done=approved_not_added");
		axis_test_reply_clear(&reply);
		g_assert_cmpint(N("SELECT count(*) FROM request WHERE public_id = '%s' AND decision = 'approved' AND add_error"
			" LIKE 'The series was not added: it was to follow TheTVDB''s aired order, and TheTVDB did not give its"
			" episodes just now (%%'", ids[i]), ==, 1);
	}
	g_assert_cmpint(N("SELECT count(*) FROM series"), ==, 0);

	/* Said, with both ways out, to an administrator. */
	reply = get_as(fx, fx->admin, "/requests");
	assert_contains(reply.body, "The series was not added: it was to follow TheTVDB&#39;s aired order");
	assert_contains(reply.body, ">Try adding it again</button>");
	assert_contains(reply.body, "name=\"numbering\" value=\"tmdb\"");
	assert_contains(reply.body, "Add it with TMDb");
	assert_contains(reply.body, "s numbering</button>");
	axis_test_reply_clear(&reply);
	axis_requests_set_clock(fx->r->requests, 0);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "2 approved requests could not be added.");
	axis_test_reply_clear(&reply);
	axis_requests_set_clock(fx->r->requests, AXIS_TEST_REQUESTS_NOW_US);

	/* A numbering the page does not offer is refused. */
	{
		g_autofree gchar *retry = g_strdup_printf("/requests/%s/retry", first);

		reply = post_as(fx, fx->admin, "/requests", retry, with_other);
		g_assert_cmpuint(reply.status, ==, 400);
		axis_test_reply_clear(&reply);
	}

	/* TheTVDB answers again: "Try adding it again" adds the first, under TheTVDB's
	 * numbering. */
	axis_test_tvdb_expire(fx->r->tvdb, 0);
	{
		g_autofree gchar *retry = g_strdup_printf("/requests/%s/retry", first);

		reply = post_as(fx, fx->admin, "/requests", retry, placement);
		g_assert_cmpuint(reply.status, ==, 303);
		assert_contains(axis_test_reply_header(&reply, "Location"), "done=retried");
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpint(N("SELECT count(*) FROM series WHERE title_id = %" G_GINT64_FORMAT " AND episode_source = 'tvdb'",
		quay), ==, 1);
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE public_id = '%s' AND add_error IS NULL AND series_id IS NOT"
		" NULL", first), ==, 1);

	/* "Add it with TMDb's numbering" adds the second under TMDb's. */
	{
		g_autofree gchar *retry = g_strdup_printf("/requests/%s/retry", second);

		reply = post_as(fx, fx->admin, "/requests", retry, with_tmdb);
		g_assert_cmpuint(reply.status, ==, 303);
		assert_contains(axis_test_reply_header(&reply, "Location"), "done=retried");
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpint(N("SELECT count(*) FROM series WHERE title_id = %" G_GINT64_FORMAT " AND episode_source ="
		" 'fixture'", reach), ==, 1);
	reply = get_as(fx, fx->admin, "/requests");
	assert_lacks(reply.body, "Add it with TMDb");
	axis_test_reply_clear(&reply);
}

/* ── States and who is told what ────────────────────────────────── */

/* Scenario: The states of a search, for an administrator and two users
 * alike. */
static void
test_states_of_a_search(Fixture *fx, gconstpointer data)
{
	gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);	/* in the library */
	gint64 ledger = film(fx, AXIS_TEST_REQUESTS_LEDGER);	/* being downloaded */
	gint64 kiln = film(fx, AXIS_TEST_REQUESTS_KILN);	/* waits for approval */
	gint64 bells = film(fx, AXIS_TEST_REQUESTS_BELLS);	/* declined */
	gint64 compass = film(fx, AXIS_TEST_REQUESTS_COMPASS);	/* nobody asked */
	const gchar *const viewers[] = { fx->admin, fx->robin, fx->sam };
	g_autofree gchar *waiting = NULL;
	g_autofree gchar *declined = NULL;
	g_autoptr(GError) error = NULL;
	guint i;

	axis_test_requests_movie_file(fx->r, axis_test_requests_add_movie(fx->r, orchard));
	axis_test_requests_movie_grab(fx->r, axis_test_requests_add_movie(fx->r, ledger), NULL);
	waiting = ask_movie(fx, fx->r->robin, kiln);
	declined = ask_movie(fx, fx->r->robin, bells);
	g_assert_true(axis_requests_decline(fx->r->requests, declined, "root", "Not for this library", FALSE, &error));

	for (i = 0; i < G_N_ELEMENTS(viewers); i++) {
		AxisTestReply reply = get_as(fx, viewers[i], "/search?q=made&kind=film");
		g_autofree gchar *s1 = NULL;
		g_autofree gchar *s2 = NULL;
		g_autofree gchar *s3 = NULL;
		g_autofree gchar *s4 = NULL;
		g_autofree gchar *s5 = NULL;

		g_assert_cmpuint(reply.status, ==, 200);
		s1 = card_state(reply.body, orchard);
		s2 = card_state(reply.body, ledger);
		s3 = card_state(reply.body, kiln);
		s4 = card_state(reply.body, bells);
		s5 = card_state(reply.body, compass);
		/* (approved-batch 8.)  In the library and being downloaded: the
		 * Movies module's mark says so, and the card has no second mark of
		 * the same meaning. */
		g_assert_null(s1);
		g_assert_null(s2);
		g_assert_cmpstr(s3, ==, "requested");
		g_assert_cmpstr(s4, ==, "declined");
		g_assert_cmpstr(s5, ==, "can");
		{
			g_autofree gchar *had = card_of(reply.body, orchard);
			g_autofree gchar *coming = card_of(reply.body, ledger);
			g_autofree gchar *asked = card_of(reply.body, kiln);

			assert_contains(had, ">In library<");
			assert_lacks(had, "Available");
			g_assert_cmpuint(card_marks(had), ==, 1);
			assert_contains(coming, ">Downloading<");
			g_assert_cmpuint(card_marks(coming), ==, 1);
			g_assert_cmpuint(card_marks(asked), ==, 1);
		}
		assert_contains(reply.body, "Downloading");
		assert_contains(reply.body, "Requested");
		assert_contains(reply.body, "Declined");
		assert_contains(reply.body, "Can be requested");
		assert_csp_clean(reply.body);
		axis_test_reply_clear(&reply);
	}
}

/* Scenarios: Who asked, shown; Who asked, hidden; A reason is not for
 * everyone. */
static void
test_who_asked(Fixture *fx, gconstpointer data)
{
	gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);
	gint64 ledger = film(fx, AXIS_TEST_REQUESTS_LEDGER);
	g_autofree gchar *waiting = ask_movie(fx, fx->r->robin, orchard);
	g_autofree gchar *declined = ask_movie(fx, fx->r->robin, ledger);
	g_autofree gchar *waiting_page = title_path(orchard);
	g_autofree gchar *declined_page = title_path(ledger);
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;

	g_assert_true(axis_requests_decline(fx->r->requests, declined, "root", "Kept for the winter list", FALSE, &error));
	/* Shown (the default). */
	reply = get_as(fx, fx->sam, waiting_page);
	assert_contains(reply.body, "Requested: robin asked for it");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->sam, "/search?q=made&kind=film");
	assert_contains(reply.body, "Requested: robin asked for it");
	axis_test_reply_clear(&reply);
	/* A reason is not for everyone: sam sees declined, and not why. */
	reply = get_as(fx, fx->sam, declined_page);
	assert_contains(reply.body, "Declined");
	assert_lacks(reply.body, "Kept for the winter list");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->sam, "/search?q=made&kind=film");
	assert_lacks(reply.body, "Kept for the winter list");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->robin, declined_page);
	assert_contains(reply.body, "Declined: Kept for the winter list");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, declined_page);
	assert_contains(reply.body, "Declined: Kept for the winter list");
	axis_test_reply_clear(&reply);

	/* Hidden: nothing sam is sent names robin. */
	g_assert_true(axis_settings_set(fx->r->settings, AXIS_REQUESTS_SETTING_SHOW_WHO, "false", &error));
	g_assert_no_error(error);
	reply = get_as(fx, fx->sam, waiting_page);
	assert_contains(reply.body, "Requested");
	assert_lacks(reply.body, "robin");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->sam, declined_page);
	assert_contains(reply.body, "Declined");
	assert_lacks(reply.body, "robin");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->sam, "/search?q=made&kind=film");
	assert_contains(reply.body, "Requested");
	assert_lacks(reply.body, "robin");
	axis_test_reply_clear(&reply);
	/* A follower's own list then says "someone else". */
	{
		g_autofree gchar *form = g_strdup_printf("title=%" G_GINT64_FORMAT "&kind=movie", orchard);

		reply = post_as(fx, fx->sam, waiting_page, "/requests", form);
		g_assert_cmpuint(reply.status, ==, 303);
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->sam, "/requests");
		assert_contains(reply.body, "The Lantern Orchard");
		assert_contains(reply.body, "Someone else");
		assert_lacks(reply.body, "robin");
		axis_test_reply_clear(&reply);
	}
	/* An administrator is shown the name always; robin their own. */
	reply = get_as(fx, fx->admin, waiting_page);
	assert_contains(reply.body, "Requested: robin asked for it");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->robin, waiting_page);
	assert_contains(reply.body, "Requested: robin asked for it");
	axis_test_reply_clear(&reply);
	(void)waiting;
}

/* Scenarios: Seasons of a series (its page); picked seasons through the
 * form; A limit of none (no series request is offered, and one posted anyway
 * is refused). */
static void
test_series_page(Fixture *fx, gconstpointer data)
{
	gint64 harbour = series(fx, AXIS_TEST_REQUESTS_HARBOUR);
	gint64 series_id = axis_test_requests_add_series(fx->r, harbour);
	g_autofree gchar *page_path = title_path(harbour);
	g_autofree gchar *picked = g_strdup_printf("title=%" G_GINT64_FORMAT "&kind=series&seasons=picked&season-3=yes",
		harbour);
	g_autofree gchar *whole = g_strdup_printf("title=%" G_GINT64_FORMAT "&kind=series&seasons=all", harbour);
	g_autofree gchar *listed = NULL;
	g_autoptr(GError) error = NULL;
	AxisRequestPerson person;
	AxisTestReply reply;

	/* Season 1 with every aired episode on disk, season 2 with half. */
	axis_test_requests_episode_files(fx->r, series_id, 1, 2);
	axis_test_requests_episode_files(fx->r, series_id, 2, 1);
	reply = post_as(fx, fx->robin, page_path, "/requests", picked);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	listed = Q("SELECT string_agg(season::text, ',') FROM request_season");
	g_assert_cmpstr(listed, ==, "3");

	reply = get_as(fx, fx->sam, page_path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Partly available");
	assert_contains(reply.body, "Season 1");
	assert_contains(reply.body, "Partly available, 1 of 2 episodes");
	assert_contains(reply.body, "Requested");
	assert_contains(reply.body, "Specials");
	/* What can still be asked for can be ticked: the specials and season 2. */
	assert_contains(reply.body, "name=\"season-0\"");
	assert_contains(reply.body, "name=\"season-2\"");
	assert_lacks(reply.body, "name=\"season-1\"");
	assert_lacks(reply.body, "name=\"season-3\"");
	axis_test_web_assert_tables(reply.body);
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);

	/* A limit of none for series: no request is offered, and one posted
	 * anyway is refused. */
	memset(&person, 0, sizeof(person));
	person.id = fx->r->sam;
	person.movies_limit = -1;
	person.seasons_limit = 0;
	g_assert_true(axis_requests_set_person(fx->r->requests, &person, &error));
	g_assert_no_error(error);
	reply = get_as(fx, fx->sam, page_path);
	assert_contains(reply.body, "Partly available");
	assert_lacks(reply.body, "action=\"/requests\"");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->sam, page_path, "/requests", whole);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "cannot ask for series");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE requested_by = %" G_GINT64_FORMAT, fx->r->sam), ==, 0);
	g_assert_cmpint(N("SELECT count(*) FROM request_follower"), ==, 0);
	reply = get_as(fx, fx->sam, "/requests");
	assert_contains(reply.body, "None: you cannot ask for series");
	axis_test_reply_clear(&reply);
}

/* Scenario: A module that is off. */
static void
test_module_off(Fixture *fx, gconstpointer data)
{
	gint64 harbour = series(fx, AXIS_TEST_REQUESTS_HARBOUR);
	gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);
	g_autofree gchar *page_path = title_path(harbour);
	g_autofree gchar *film_path = title_path(orchard);
	g_autofree gchar *whole = g_strdup_printf("title=%" G_GINT64_FORMAT "&kind=series&seasons=all", harbour);
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;

	reply = get_as(fx, fx->robin, page_path);
	assert_contains(reply.body, "action=\"/requests\"");
	axis_test_reply_clear(&reply);
	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_TV_MODULE_ID, FALSE, &error));
	g_assert_no_error(error);
	reply = get_as(fx, fx->robin, page_path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "action=\"/requests\"");
	assert_lacks(reply.body, "request-mark");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->robin, film_path, "/requests", whole);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Series cannot be requested here.");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM request"), ==, 0);
	/* Movies still can. */
	reply = get_as(fx, fx->robin, film_path);
	assert_contains(reply.body, "action=\"/requests\"");
	axis_test_reply_clear(&reply);
	/* With the requests' own module off, its pages are gone. */
	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_REQUESTS_MODULE_ID, FALSE, &error));
	g_assert_no_error(error);
	reply = get_as(fx, fx->robin, "/requests");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->robin, film_path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "action=\"/requests\"");
	axis_test_reply_clear(&reply);
}

/* Scenario: The two settings for new accounts are on the people page, with
 * their help, and an administrator saves them there. */
static void
test_new_account_switches(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	reply = get_as(fx, fx->admin, "/requests/people");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Approve movie requests automatically for new accounts");
	assert_contains(reply.body, "Approve series requests automatically for new accounts");
	assert_contains(reply.body, "changes nothing for accounts that exist");
	assert_contains(reply.body, "still needs the default library folder and quality profile");
	assert_contains(reply.body, "Most seasons approved automatically in one request");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	g_assert_false(axis_settings_get_boolean(fx->r->settings, "requests.new_auto_movies"));

	reply = post_as(fx, fx->robin, "/requests", "/requests/people/new-accounts", "new_auto_movies=yes");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/requests/people", "/requests/people/new-accounts", "new_auto_movies=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_true(axis_settings_get_boolean(fx->r->settings, "requests.new_auto_movies"));
	g_assert_false(axis_settings_get_boolean(fx->r->settings, "requests.new_auto_series"));
	reply = get_as(fx, fx->admin, "/requests/people");
	assert_contains(reply.body, "checked");
	/* (approved-batch 7.)  On, and without the defaults it needs: said at
	 * the form, naming them, with the way there. */
	{
		const gchar *card = strstr(reply.body, "id=\"new-accounts\"");
		const gchar *end = card != NULL ? strstr(card, "</form>") : NULL;
		g_autofree gchar *part = card != NULL && end != NULL ? g_strndup(card, (gsize)(end - card)) : NULL;

		g_assert_nonnull(part);
		assert_contains(part, "Automatic approval is on for new accounts, but the library folder for requested "
			"movies and the quality profile for requested movies are missing, so their movie requests wait for you.");
		assert_contains(part, "href=\"/requests#defaults\">Set the defaults</a>");
	}
	axis_test_reply_clear(&reply);
	axis_test_requests_set_defaults(fx->r);
	reply = get_as(fx, fx->admin, "/requests/people");
	assert_lacks(reply.body, "Automatic approval is on for");
	axis_test_reply_clear(&reply);
}

/* Scenario: The switches and limits of a person; and the defaults. */
static void
test_people(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = g_strdup_printf("/requests/people/%" G_GINT64_FORMAT, fx->r->robin);
	g_autofree gchar *defaults = g_strdup_printf("movies_root=%" G_GINT64_FORMAT "&movies_profile=%" G_GINT64_FORMAT
		"&series_root=%" G_GINT64_FORMAT "&series_profile=%" G_GINT64_FORMAT, fx->r->films_root, fx->r->profile_id,
		fx->r->series_root, fx->r->profile_id);
	g_autofree gchar *wrong = g_strdup_printf("movies_root=%" G_GINT64_FORMAT "&movies_profile=%" G_GINT64_FORMAT,
		fx->r->series_root, fx->r->profile_id);
	g_autofree gchar *stored = NULL;
	AxisTestReply reply;

	reply = get_as(fx, fx->admin, "/requests/people");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "robin");
	/* A person is one row: each kind's limit, empty with what everyone may
	 * ask for shown in it, and its switch, all of the form in the row. */
	{
		g_autofree gchar *anchor = g_strdup_printf("id=\"person-%" G_GINT64_FORMAT "\"", fx->r->robin);
		g_autofree gchar *form = g_strdup_printf("form=\"person-%" G_GINT64_FORMAT "-form\"", fx->r->robin);
		g_autofree gchar *form_id = g_strdup_printf("id=\"person-%" G_GINT64_FORMAT "-form\"", fx->r->robin);
		const gchar *row = strstr(reply.body, anchor);
		const gchar *end = row != NULL ? strstr(row, "</tr>") : NULL;
		g_autofree gchar *part = row != NULL && end != NULL ? g_strndup(row, (gsize)(end - row)) : NULL;
		g_auto(GStrv) controls = NULL;

		g_assert_nonnull(part);
		controls = g_strsplit(part, form, -1);
		g_assert_cmpuint(g_strv_length(controls), ==, 5);
		assert_contains(part, form_id);
		assert_contains(part, "aria-label=\"Movies a week for robin\"");
		assert_contains(part, "aria-label=\"Seasons a week for robin\"");
		assert_contains(part, "aria-label=\"Approve robin's movie requests automatically\"");
		assert_contains(part, "placeholder=\"5\"");
	}
	/* An administrator has nothing to set: named under the table, no row. */
	assert_contains(reply.body, "Administrators add titles directly and are not limited: ");
	assert_lacks(reply.body, "checked");
	assert_lacks(reply.body, "Requester");
	/* No defaults yet: the page says that nothing is approved automatically. */
	assert_contains(reply.body, "is missing for requested movies and for requested series");
	assert_contains(reply.body, "href=\"/requests#defaults\"");
	assert_csp_clean(reply.body);
	axis_test_web_assert_tables(reply.body);
	axis_test_reply_clear(&reply);

	/* An account for the request portal only is named as one. */
	axis_test_requests_n(fx->r, "UPDATE app_user SET role = 'requester' WHERE id = %" G_GINT64_FORMAT " RETURNING id",
		fx->r->robin);
	reply = get_as(fx, fx->admin, "/requests/people");
	assert_contains(reply.body, "Requester");
	axis_test_reply_clear(&reply);
	axis_test_requests_n(fx->r, "UPDATE app_user SET role = 'user' WHERE id = %" G_GINT64_FORMAT " RETURNING id",
		fx->r->robin);

	/* A change without the CSRF token, and by someone else, is refused. */
	reply = post_as(fx, fx->admin, NULL, path, "auto_movies=yes&seasons_limit=2");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->robin, "/requests", path, "auto_movies=yes&seasons_limit=2");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/requests/people", path, "auto_movies=yes&seasons_limit=2000");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/requests/people", path, "auto_movies=yes&seasons_limit=two");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	stored = Q("SELECT request_auto_movies || ' ' || request_auto_series || ' ' || coalesce(request_movies_limit::text,"
		" '-') || ' ' || coalesce(request_seasons_limit::text, '-') FROM app_user WHERE username = 'robin'");
	g_assert_cmpstr(stored, ==, "false false - -");
	g_clear_pointer(&stored, g_free);

	/* The movies switch on and the series limit 2: stored and shown. */
	reply = post_as(fx, fx->admin, "/requests/people", path, "auto_movies=yes&movies_limit=&seasons_limit=2");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	stored = Q("SELECT request_auto_movies || ' ' || request_auto_series || ' ' || coalesce(request_movies_limit::text,"
		" '-') || ' ' || coalesce(request_seasons_limit::text, '-') FROM app_user WHERE username = 'robin'");
	g_assert_cmpstr(stored, ==, "true false - 2");
	reply = get_as(fx, fx->admin, "/requests/people");
	assert_contains(reply.body, "checked");
	assert_contains(reply.body, "value=\"2\"");
	/* (approved-batch 7.)  The switch is on and the defaults it needs are
	 * missing: said on robin's row, and on no other. */
	{
		g_autofree gchar *anchor = g_strdup_printf("id=\"person-%" G_GINT64_FORMAT "\"", fx->r->robin);
		const gchar *row = strstr(reply.body, anchor);
		const gchar *end = row != NULL ? strstr(row, "</tr>") : NULL;
		g_autofree gchar *part = row != NULL && end != NULL ? g_strndup(row, (gsize)(end - row)) : NULL;
		const gchar *said = strstr(reply.body, "Automatic approval is on for this person");

		g_assert_nonnull(part);
		assert_contains(part, "Automatic approval is on for this person, but the library folder for requested movies "
			"and the quality profile for requested movies are missing, so their movie requests wait for you.");
		assert_contains(part, "href=\"/requests#defaults\">Set the defaults</a>");
		g_assert_null(strstr(said + 1, "Automatic approval is on for this person"));
	}
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->robin, "/requests");
	assert_contains(reply.body, "Seasons of series: 2 of 2 left this week.");
	axis_test_reply_clear(&reply);

	/* The switch is on and no default is set: the request waits, and the
	 * Requests page says why. */
	{
		g_autofree gchar *waits = ask_movie(fx, fx->r->robin, film(fx, AXIS_TEST_REQUESTS_LEDGER));

		g_assert_cmpint(N("SELECT count(*) FROM request WHERE public_id = '%s' AND decision = 'waiting'"
			" AND wait_reason = 'no_defaults'", waits), ==, 1);
		reply = get_as(fx, fx->admin, "/requests");
		assert_contains(reply.body, "no default folder and profile are set");
		axis_test_reply_clear(&reply);
		/* The person who asked is not told the administrator's arrangements. */
		reply = get_as(fx, fx->robin, "/requests");
		assert_lacks(reply.body, "default folder");
		axis_test_reply_clear(&reply);
	}

	/* The defaults: a folder of the other kind is no folder for movies. */
	reply = post_as(fx, fx->admin, "/requests", "/requests/defaults", wrong);
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, NULL, "/requests/defaults", defaults);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/requests", "/requests/defaults", defaults);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(axis_settings_get_integer(fx->r->settings, AXIS_REQUESTS_SETTING_MOVIES_ROOT), ==,
		fx->r->films_root);
	g_assert_cmpint(axis_settings_get_integer(fx->r->settings, AXIS_REQUESTS_SETTING_SERIES_PROFILE), ==,
		fx->r->profile_id);
	reply = get_as(fx, fx->admin, "/requests/people");
	assert_lacks(reply.body, "Automatic approval is on for");
	axis_test_reply_clear(&reply);
	/* With them, robin's movie request is approved when it is made. */
	{
		gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);
		g_autofree gchar *page_path = title_path(orchard);
		g_autofree gchar *form = g_strdup_printf("title=%" G_GINT64_FORMAT "&kind=movie", orchard);

		reply = post_as(fx, fx->robin, page_path, "/requests", form);
		g_assert_cmpuint(reply.status, ==, 303);
		assert_contains(axis_test_reply_header(&reply, "Location"), "done=request_approved");
		axis_test_reply_clear(&reply);
		g_assert_cmpint(N("SELECT count(*) FROM movie WHERE title_id = %" G_GINT64_FORMAT, orchard), ==, 1);
		reply = get_as(fx, fx->admin, "/requests");
		assert_contains(reply.body, "Approved automatically");
		axis_test_reply_clear(&reply);
		/* (home-release-date, issue 80.)  Not out yet: when Axis looks for
		 * it, not that it does. */
		N("UPDATE meta_title SET release_date = '2031-02-20', home_release_date = '2031-03-04', status = 'upcoming'"
			" WHERE id = %" G_GINT64_FORMAT " RETURNING id", orchard);
		reply = get_as(fx, fx->admin, "/requests");
		assert_contains(reply.body, "Approved automatically: Axis looks for it when it is released, expected "
			"2031-03-04");
		assert_lacks(reply.body, "Axis is looking for it");
		axis_test_reply_clear(&reply);
	}
}

/* ── The notices ────────────────────────────────────────────────── */

/* Scenarios (attention): Requests wait; One request; Decided; Approved
 * automatically; Could not be added; Not an administrator. */
static void
test_attention(Fixture *fx, gconstpointer data)
{
	gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);
	gint64 ledger = film(fx, AXIS_TEST_REQUESTS_LEDGER);
	gint64 kiln = film(fx, AXIS_TEST_REQUESTS_KILN);
	g_autofree gchar *first = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *third = NULL;
	g_autoptr(GError) error = NULL;
	AxisRequestPerson person;
	AxisTestReply reply;
	gboolean added = TRUE;

	/* The readings judge by the real clock: so do these requests. */
	axis_requests_set_clock(fx->r->requests, 0);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "approval");
	/* People can ask and no defaults are set: said, with the way there. */
	assert_contains(reply.body, "The default library folder or quality profile is missing for requested movies and "
		"for requested series");
	assert_contains(reply.body, "href=\"/requests#defaults\"");
	axis_test_reply_clear(&reply);

	/* One request waits. */
	first = ask_movie(fx, fx->r->robin, orchard);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "1 request waits for approval");
	assert_contains(reply.body, "href=\"/requests\"");
	assert_contains(reply.body, "Waiting for you");
	axis_test_reply_clear(&reply);

	/* Three wait, and the oldest was made two hours ago. */
	second = ask_movie(fx, fx->r->robin, ledger);
	third = ask_movie(fx, fx->r->sam, kiln);
	N("UPDATE request SET created_at = now() - interval '2 hours 5 minutes' WHERE public_id = '%s' RETURNING id", first);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "3 requests wait for approval, the oldest for 2 hours.");
	assert_contains(reply.body, "href=\"/requests\"");
	/* It names no one and no title. */
	assert_lacks(reply.body, "The Lantern Orchard");
	axis_test_reply_clear(&reply);

	/* Not an administrator: no attention control and no count, on any page. */
	reply = get_as(fx, fx->robin, "/requests");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "/attention");
	assert_lacks(reply.body, "wait for approval");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->robin, "/");
	assert_lacks(reply.body, "/attention");
	assert_lacks(reply.body, "wait for approval");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->robin, "/attention");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);

	/* Decided, each of them: gone without anyone touching it.  One approval
	 * names a folder that is gone: that one could not be added. */
	g_assert_true(axis_requests_decline(fx->r->requests, first, "root", "Not for this library", FALSE, &error));
	g_assert_true(axis_requests_approve(fx->r->requests, second, "root", fx->r->films_root, fx->r->profile_id, &added,
		&error));
	g_assert_true(added);
	g_assert_true(axis_requests_approve(fx->r->requests, third, "root", 987654, fx->r->profile_id, &added, &error));
	g_assert_no_error(error);
	g_assert_false(added);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_lacks(reply.body, "for approval");
	assert_contains(reply.body, "1 approved request could not be added.");
	assert_contains(reply.body, "href=\"/requests\"");
	axis_test_reply_clear(&reply);
	g_assert_true(axis_requests_try_again(fx->r->requests, third, "root", fx->r->films_root, 0, &added, &error));
	g_assert_true(added);

	/* Approved automatically: it was never part of the notice. */
	axis_test_requests_set_defaults(fx->r);
	memset(&person, 0, sizeof(person));
	person.id = fx->r->sam;
	person.auto_movies = TRUE;
	person.movies_limit = -1;
	person.seasons_limit = -1;
	g_assert_true(axis_requests_set_person(fx->r->requests, &person, &error));
	{
		g_autofree gchar *made = ask_movie(fx, fx->r->sam, film(fx, AXIS_TEST_REQUESTS_BELLS));

		g_assert_cmpint(N("SELECT count(*) FROM request WHERE public_id = '%s' AND decision = 'approved'"
			" AND approved_how = 'auto'", made), ==, 1);
	}
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_lacks(reply.body, "for approval");
	assert_lacks(reply.body, "could not be added");
	/* The defaults are set now: nothing is said of them. */
	assert_lacks(reply.body, "is missing for requested");
	axis_test_reply_clear(&reply);
}

/*
 * Scenario: A disabled requester (an ordinary user in this slice), through
 * the Users page with accounts in the database: disabling an account
 * withdraws what it still waits for and leaves what was approved; deleting
 * one does the same and the request still says who asked.
 */
static void
test_account_goes(Fixture *fx, gconstpointer data)
{
	gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);
	gint64 ledger = film(fx, AXIS_TEST_REQUESTS_LEDGER);
	g_autofree gchar *waiting = ask_movie(fx, fx->r->robin, orchard);
	g_autofree gchar *approved = ask_movie(fx, fx->r->robin, ledger);
	g_autofree gchar *sams = ask_movie(fx, fx->r->sam, film(fx, AXIS_TEST_REQUESTS_KILN));
	g_autofree gchar *disable = g_strdup_printf("/admin/users/%" G_GINT64_FORMAT "/disable", fx->r->robin);
	g_autofree gchar *remove = g_strdup_printf("/admin/users/%" G_GINT64_FORMAT "/delete", fx->r->sam);
	g_autoptr(GError) error = NULL;
	gboolean added = FALSE;
	AxisTestReply reply;

	g_assert_true(axis_requests_approve(fx->r->requests, approved, "root", fx->r->films_root, fx->r->profile_id, &added,
		&error));
	g_assert_no_error(error);
	g_assert_true(added);
	/* The Users page leads to the people's switches and limits. */
	reply = get_as(fx, fx->admin, "/admin/users");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "href=\"/requests/people\"");
	axis_test_reply_clear(&reply);

	reply = post_as(fx, fx->admin, "/admin/users", disable, "");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM app_user WHERE username = 'robin' AND disabled"), ==, 1);
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE public_id = '%s' AND decision = 'withdrawn'", waiting), ==, 1);
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE public_id = '%s' AND decision = 'approved'", approved), ==, 1);
	g_assert_cmpint(N("SELECT count(*) FROM movie WHERE title_id = %" G_GINT64_FORMAT, ledger), ==, 1);
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE public_id = '%s' AND decision = 'waiting'", sams), ==, 1);

	reply = post_as(fx, fx->admin, "/admin/users", remove, "");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM app_user WHERE username = 'sam'"), ==, 0);
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE public_id = '%s' AND decision = 'withdrawn'"
		" AND requested_by IS NULL AND requested_name = 'sam'", sams), ==, 1);
}

/*
 * (approved-batch 7.)  The Users page warns while automatic approval is on
 * for someone who can ask and a default it needs is missing, naming each one
 * and linking to the defaults; not for an administrator's or a disabled
 * account, and not once the defaults are set.
 */
static void
test_users_warning(Fixture *fx, gconstpointer data)
{
	AxisRequestDefaults defaults;
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;

	reply = get_as(fx, fx->admin, "/admin/users");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "Automatic approval is on for");
	axis_test_reply_clear(&reply);

	/* An administrator's switch is not one that waits. */
	N("UPDATE app_user SET request_auto_movies = true WHERE id = %" G_GINT64_FORMAT " RETURNING id", fx->r->admin);
	reply = get_as(fx, fx->admin, "/admin/users");
	assert_lacks(reply.body, "Automatic approval is on for");
	axis_test_reply_clear(&reply);

	N("UPDATE app_user SET request_auto_movies = true WHERE id = %" G_GINT64_FORMAT " RETURNING id", fx->r->robin);
	N("UPDATE app_user SET request_auto_series = true WHERE id = %" G_GINT64_FORMAT " RETURNING id", fx->r->sam);
	reply = get_as(fx, fx->admin, "/admin/users");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Automatic approval is on for 2 people, but the library folder for requested movies, "
		"the quality profile for requested movies, the library folder for requested series, and the quality profile "
		"for requested series are missing, so their movie and series requests wait for you.");
	assert_contains(reply.body, "href=\"/requests#defaults\">Set the defaults</a>");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);

	/* The movies' defaults set, and the series' folder only. */
	memset(&defaults, 0, sizeof(defaults));
	defaults.movies_root = fx->r->films_root;
	defaults.movies_profile = fx->r->profile_id;
	defaults.series_root = fx->r->series_root;
	g_assert_true(axis_requests_set_defaults(fx->r->requests, &defaults, &error));
	g_assert_no_error(error);
	reply = get_as(fx, fx->admin, "/admin/users");
	assert_contains(reply.body, "Automatic approval is on for 1 person, but the quality profile for requested series "
		"is missing, so their series requests wait for you.");
	assert_lacks(reply.body, "for requested movies");
	axis_test_reply_clear(&reply);

	/* A disabled account cannot ask. */
	N("UPDATE app_user SET disabled = true WHERE id = %" G_GINT64_FORMAT " RETURNING id", fx->r->sam);
	reply = get_as(fx, fx->admin, "/admin/users");
	assert_lacks(reply.body, "Automatic approval is on for");
	axis_test_reply_clear(&reply);
	N("UPDATE app_user SET disabled = false WHERE id = %" G_GINT64_FORMAT " RETURNING id", fx->r->sam);

	axis_test_requests_set_defaults(fx->r);
	reply = get_as(fx, fx->admin, "/admin/users");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "Automatic approval is on for");
	axis_test_reply_clear(&reply);
}

/* What a person typed is not written to the log above the debug level. */
static void
test_nothing_typed_is_logged(Fixture *fx, gconstpointer data)
{
	gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);
	g_autofree gchar *id = ask_movie(fx, fx->r->robin, orchard);
	g_autofree gchar *decline = g_strdup_printf("/requests/%s/decline", id);
	g_autofree gchar *page_path = title_path(orchard);
	AxisTestReply reply;

	reply = post_as(fx, fx->robin, page_path, "/requests", "title=1&kind=movie&note=zq-typed-mark");
	g_assert_cmpuint(reply.status, ==, 400);
	assert_lacks(reply.body, "zq-typed-mark");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->robin, page_path, "/requests", "title=1&kind=zq-typed-mark");
	g_assert_cmpuint(reply.status, ==, 400);
	assert_lacks(reply.body, "zq-typed-mark");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/requests", decline, "reason=zq-typed-mark");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*zq-typed-mark*"), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_INFO, "*zq-typed-mark*"), ==, 0);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "*zq-typed-mark*"), ==, 0);
	/* The decision itself is in the audit trail, without the reason. */
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*audit: request * declined by=root*"), ==, 1);
}

/*
 * A title its provider marks as adult, stored by a lookup that no search's
 * filter saw: an ordinary user's Request post for it by its number is answered
 * as one for a title that does not exist, and makes nothing.
 */
static void
test_adult_title(Fixture *fx, gconstpointer data)
{
	gint64 annex = film(fx, AXIS_TEST_REQUESTS_ANNEX);
	gint64 orchard = film(fx, AXIS_TEST_REQUESTS_ORCHARD);
	g_autofree gchar *page_path = title_path(orchard);
	g_autofree gchar *marked = g_strdup_printf("title=%" G_GINT64_FORMAT "&kind=movie", annex);
	AxisTestReply reply;
	AxisTestReply unknown;

	g_assert_cmpint(N("SELECT adult::integer FROM meta_title WHERE id = %" G_GINT64_FORMAT, annex), ==, 1);
	reply = post_as(fx, fx->robin, page_path, "/requests", marked);
	unknown = post_as(fx, fx->robin, page_path, "/requests", "title=987654&kind=movie");
	g_assert_cmpuint(reply.status, ==, 404);
	g_assert_cmpuint(unknown.status, ==, 404);
	g_assert_cmpuint(reply.length, ==, unknown.length);
	assert_lacks(reply.body, "Velvet Annex");
	axis_test_reply_clear(&reply);
	axis_test_reply_clear(&unknown);
	g_assert_cmpint(N("SELECT count(*) FROM request"), ==, 0);
	g_assert_cmpint(N("SELECT count(*) FROM request_follower"), ==, 0);
}

/* ── Books (add-books-module, stage 7, tasks 9.23 and 9.24) ─────── */

static gint64
ledger(Fixture *fx)
{
	return axis_test_requests_book(fx->r, "The Saltmere Ledger", "Ann Example", 1931);
}

static gchar *
ask_form(gint64 title)
{
	return g_strdup_printf("title=%" G_GINT64_FORMAT "&kind=book", title);
}

/* Asks for a book through the model; the request's public identifier. */
static gchar *
ask_book(
	Fixture *fx,
	gint64   user,
	gint64   title
){
	g_autoptr(GError) error = NULL;
	AxisRequestMade made;
	AxisRequestAsk ask;
	gchar *id;

	memset(&ask, 0, sizeof(ask));
	ask.user_id = user;
	ask.title_id = title;
	ask.kind = AXIS_REQUEST_BOOK;
	g_assert_true(axis_requests_ask(fx->r->requests, &ask, &made, &error));
	g_assert_no_error(error);
	g_assert_cmpint(made.outcome, ==, AXIS_REQUEST_MADE);
	id = g_strdup(made.public_id);
	axis_request_made_clear(&made);
	return id;
}

/* A person asks from a search result, from the title's page and from the
 * book's own page; an administrator is offered Add, not Request. */
static void
test_book_asked(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply = get_as(fx, fx->robin, "/search?q=saltmere&kind=book");
	g_autofree gchar *card = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *own = NULL;
	g_autofree gchar *form = NULL;
	gint64 title = N("SELECT id FROM meta_title WHERE title = 'The Saltmere Ledger'");
	gint64 managed;

	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpint(title, >, 0);
	card = card_of(reply.body, title);
	assert_contains(card, "by Ann Example");
	assert_contains(card, "Can be requested");
	assert_contains(card, "name=\"kind\" value=\"book\"");
	assert_contains(card, ">Request<");
	assert_lacks(card, "Add to Books");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/search?q=saltmere&kind=book");
	assert_contains(reply.body, "Add to Books");
	assert_lacks(reply.body, ">Request<");
	axis_test_reply_clear(&reply);

	/* The title's page says what it is, and whose. */
	page = title_path(title);
	reply = get_as(fx, fx->robin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<li>Book</li>");
	assert_lacks(reply.body, "<li>Movie</li>");
	assert_contains(reply.body, "Details of this book");
	assert_contains(reply.body, "by Ann Example");
	assert_contains(reply.body, ">Request<");
	axis_test_reply_clear(&reply);

	/* Nothing else of the form is taken, and seasons are no book's. */
	form = ask_form(title);
	{
		static const gchar *const extras[] = { "root=1", "profile=1", "seasons=all", "season-1=yes", "format=epub",
			"isbn=9780000000019", "note=please" };
		guint i;

		for (i = 0; i < G_N_ELEMENTS(extras); i++) {
			g_autofree gchar *with = g_strdup_printf("%s&%s", form, extras[i]);

			reply = post_as(fx, fx->robin, page, "/requests", with);
			g_assert_cmpuint(reply.status, ==, 400);
			axis_test_reply_clear(&reply);
		}
	}
	reply = post_as(fx, fx->robin, NULL, "/requests", form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM request"), ==, 0);
	reply = post_as(fx, fx->robin, page, "/requests", form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE kind = 'book' AND decision = 'waiting'"), ==, 1);
	reply = get_as(fx, fx->robin, page);
	assert_contains(reply.body, "Requested: robin asked for it");
	assert_contains(reply.body, "You asked for it.");
	assert_lacks(reply.body, "action=\"/requests\"");
	axis_test_reply_clear(&reply);

	/* A book that Books has with no file: its own page has Request, for a
	 * person, and comes back there. */
	managed = axis_test_requests_add_book(fx->r, axis_test_requests_book(fx->r, "Grey Harbor", "Bo Sample", 1960));
	own = g_strdup_printf("/books/%" G_GINT64_FORMAT, managed);
	reply = get_as(fx, fx->robin, own);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, ">Request<");
	{
		g_autofree gchar *back = g_strdup_printf("name=\"back\" value=\"%s\"", own);

		assert_contains(reply.body, back);
	}
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, own);
	assert_lacks(reply.body, "action=\"/requests\"");
	assert_lacks(reply.body, "Can be requested");
	axis_test_reply_clear(&reply);
	axis_test_requests_book_file(fx->r, managed);
	reply = get_as(fx, fx->robin, own);
	assert_contains(reply.body, "In library");
	assert_lacks(reply.body, "action=\"/requests\"");
	axis_test_reply_clear(&reply);
}

/* Two marks on a card tell a requester what the work is. */
static void
test_book_odd_on_card(Fixture *fx, gconstpointer data)
{
	gint64 title = ledger(fx);
	g_autofree gchar *page = title_path(title);
	AxisTestReply reply;

	N("UPDATE meta_title SET compilation = true, subtitle = 'Three Tales' WHERE id = %" G_GINT64_FORMAT " RETURNING id",
		title);
	reply = get_as(fx, fx->robin, page);
	assert_contains(reply.body, "Several books in one.");
	assert_contains(reply.body, "Three Tales");
	axis_test_reply_clear(&reply);
	N("UPDATE meta_title SET compilation = false, partial_book = true WHERE id = %" G_GINT64_FORMAT " RETURNING id", title);
	reply = get_as(fx, fx->robin, page);
	assert_contains(reply.body, "A part of a book.");
	/* They may ask for it, and are not told that it always waits. */
	assert_contains(reply.body, ">Request<");
	axis_test_reply_clear(&reply);
}

/* Scenario: A series is not offered.  Each book of a followed series and of a
 * followed author has its own. */
static void
test_book_follows(Fixture *fx, gconstpointer data)
{
	static const gchar *const paths[] = { AXIS_BOOKS_SERIES_PATH, AXIS_BOOKS_AUTHORS_PATH };
	gint64 one = ledger(fx);
	gint64 two = axis_test_requests_book(fx->r, "Saltmere Tides", "Ann Example", 1933);
	gint64 series_id = N("INSERT INTO meta_book_series (name, works) VALUES ('Saltmere Cycle', 2) RETURNING id");
	gint64 author = N("SELECT id FROM meta_book_author WHERE name = 'Ann Example'");
	gint64 profile = fx->r->book_profile;
	gint64 follow;
	gint64 other;
	AxisTestReply reply;
	guint i;

	N("INSERT INTO meta_book_series_member (series_id, title_id, position, sort_key, main) VALUES (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ", '1', 1, true), (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", '2', 2, true) RETURNING title_id",
		series_id, one, series_id, two);
	follow = N("INSERT INTO book_follow (kind, series_id, name, profile_id, started_at) VALUES ('series', %" G_GINT64_FORMAT
		", 'Saltmere Cycle', %" G_GINT64_FORMAT ", now()) RETURNING id", series_id, profile);
	other = N("INSERT INTO book_follow (kind, author_id, name, mode, profile_id, started_at) VALUES ('author', %"
		G_GINT64_FORMAT ", 'Ann Example', 'all', %" G_GINT64_FORMAT ", now()) RETURNING id", author, profile);
	N("INSERT INTO book_follow_work (follow_id, title_id, state, reason) SELECT f, t, 'skipped', 'A made-up reason.' FROM"
		" unnest(ARRAY[%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT "]::bigint[]) f, unnest(ARRAY[%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT "]::bigint[]) t RETURNING title_id", follow, other, one, two);
	for (i = 0; i < G_N_ELEMENTS(paths); i++) {
		g_autofree gchar *first = g_strdup_printf("name=\"title\" value=\"%" G_GINT64_FORMAT "\"", one);
		g_autofree gchar *second = g_strdup_printf("name=\"title\" value=\"%" G_GINT64_FORMAT "\"", two);
		g_auto(GStrv) forms = NULL;

		reply = get_as(fx, fx->robin, paths[i]);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, first);
		assert_contains(reply.body, second);
		assert_contains(reply.body, "aria-label=\"Request The Saltmere Ledger\"");
		/* One for each book, and none for the series or the author. */
		forms = g_strsplit(reply.body, "action=\"/requests\"", -1);
		g_assert_cmpuint(g_strv_length(forms), ==, 3);
		assert_csp_clean(reply.body);
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->admin, paths[i]);
		assert_lacks(reply.body, "action=\"/requests\"");
		axis_test_reply_clear(&reply);
	}
	/* Posted from the list: back in the list, at the book. */
	{
		g_autofree gchar *place = g_strdup_printf("title-%" G_GINT64_FORMAT, one);
		g_autofree gchar *form = g_strdup_printf("title=%" G_GINT64_FORMAT "&kind=book&back=%%2Fbooks%%2Fseries&at=%s", one,
			place);
		g_autofree gchar *want = g_strdup_printf("/books/series?done=requested&at=%s#%s", place, place);
		const gchar *location;

		reply = post_as(fx, fx->robin, AXIS_BOOKS_SERIES_PATH, "/requests", form);
		g_assert_cmpuint(reply.status, ==, 303);
		location = soup_message_headers_get_one(soup_message_get_response_headers(reply.message), "Location");
		g_assert_cmpstr(location, ==, want);
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->robin, want);
		assert_contains(reply.body, "Requested. It waits for an administrator.");
		assert_contains(reply.body, "Requested: robin asked for it");
		axis_test_reply_clear(&reply);
	}
	/* The follow's own page has the same. */
	{
		g_autofree gchar *page = g_strdup_printf("/books/follows/%" G_GINT64_FORMAT, follow);

		reply = get_as(fx, fx->sam, page);
		assert_contains(reply.body, "action=\"/requests\"");
		axis_test_reply_clear(&reply);
	}
	/* A person whose limit is none is offered none, and the table has no
	 * empty column for it. */
	N("UPDATE app_user SET request_books_limit = 0 WHERE username = 'sam' RETURNING id");
	N("DELETE FROM request RETURNING id");
	reply = get_as(fx, fx->sam, AXIS_BOOKS_SERIES_PATH);
	assert_lacks(reply.body, "action=\"/requests\"");
	assert_lacks(reply.body, "data-label=\"Request\"");
	axis_test_reply_clear(&reply);
}

/* The administrator's list, an approval with folder and profile, a decline,
 * and what the person reads. */
static void
test_book_decided(Fixture *fx, gconstpointer data)
{
	gint64 title = ledger(fx);
	gint64 twin = axis_test_requests_book(fx->r, "The Saltmere Ledger", "Ann Example", 1932);
	gint64 folder = axis_test_requests_books_folder(fx->r);
	gint64 drop = axis_test_library_add_root(fx->r->t, fx->r->volume_id, fx->r->disk, "zq-drop", AXIS_MEDIA_BOOKS);
	g_autofree gchar *first = ask_book(fx, fx->r->robin, title);
	g_autofree gchar *second = ask_book(fx, fx->r->sam, twin);
	g_autofree gchar *approve = g_strdup_printf("/requests/%s/approve", first);
	g_autofree gchar *decline = g_strdup_printf("/requests/%s/decline", second);
	g_autofree gchar *one = g_strdup_printf("/requests/%s", first);
	g_autofree gchar *form = g_strdup_printf("root=%" G_GINT64_FORMAT "&profile=%" G_GINT64_FORMAT, folder,
		fx->r->book_profile);
	g_autofree gchar *again = g_strdup_printf("%s&seen=%" G_GINT64_FORMAT, form, twin);
	g_autofree gchar *seen = g_strdup_printf("name=\"seen\" value=\"%" G_GINT64_FORMAT "\"", twin);
	g_autofree gchar *twin_link = g_strdup_printf("href=\"/title/%" G_GINT64_FORMAT "\"", twin);
	g_autofree gchar *chosen = g_strdup_printf("<option selected=\"selected\" value=\"%" G_GINT64_FORMAT "\"", folder);
	g_autofree gchar *wrong = g_strdup_printf("root=%" G_GINT64_FORMAT "&profile=%" G_GINT64_FORMAT "&seen=%"
		G_GINT64_FORMAT, drop, fx->r->book_profile, twin);
	g_autofree gchar *book_link = NULL;
	AxisTestReply reply;

	N("UPDATE library_root SET mode = 'import' WHERE id = %" G_GINT64_FORMAT " RETURNING id", drop);
	reply = get_as(fx, fx->admin, "/requests");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The Saltmere Ledger (1931) by Ann Example");
	assert_contains(reply.body, ">Book</td>");
	assert_contains(reply.body, "An approval adds the book to Books, and Axis looks for it.");
	assert_contains(reply.body, "It looks like the same book as ");
	assert_contains(reply.body, seen);
	assert_contains(reply.body, "Format profile");
	assert_contains(reply.body, "Ebook, EPUB first");
	/* An import folder is no place for it. */
	assert_lacks(reply.body, "zq-drop");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);

	/* Only an administrator decides. */
	reply = post_as(fx, fx->sam, "/requests", approve, form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	/* Refused with nothing decided, and why. */
	reply = post_as(fx, fx->admin, "/requests", approve, wrong);
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "That is not a library folder for Books.");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/requests", approve, "");
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "Choose a library folder and a format profile for it.");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE decision = 'waiting'"), ==, 2);
	g_assert_cmpint(N("SELECT count(*) FROM book"), ==, 0);
	/* The person reads neither the folder nor that it looks like another. */
	reply = get_as(fx, fx->sam, "/requests");
	assert_contains(reply.body, "The Saltmere Ledger (1932) by Ann Example");
	assert_contains(reply.body, "Books: 4 of 5 left this week.");
	assert_lacks(reply.body, "looks like the same book");
	assert_lacks(reply.body, "Format profile");
	axis_test_reply_clear(&reply);

	/* A press that does not say that the other work was seen adds nothing:
	 * the page comes again with the sentence and with what was chosen, and a
	 * second press approves. */
	reply = post_as(fx, fx->admin, "/requests", approve, form);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Not approved yet: it looks like the same book as another, which this page now names.");
	assert_contains(reply.body, "It looks like the same book as ");
	assert_contains(reply.body, twin_link);
	assert_contains(reply.body, seen);
	assert_contains(reply.body, chosen);
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE decision = 'waiting'"), ==, 2);
	g_assert_cmpint(N("SELECT count(*) FROM book"), ==, 0);
	reply = post_as(fx, fx->admin, "/requests", approve, again);
	g_assert_cmpuint(reply.status, ==, 303);
	g_assert_nonnull(strstr(soup_message_headers_get_one(soup_message_get_response_headers(reply.message), "Location"),
		"done=approved_book"));
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM book WHERE added_how = 'request' AND added_by = 'root'"), ==, 1);
	reply = post_as(fx, fx->admin, "/requests", decline, "reason=We+have+it&close=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->sam, "/requests");
	assert_contains(reply.body, "Reason: We have it");
	axis_test_reply_clear(&reply);
	/* The request leads to the book's own page. */
	book_link = Q("SELECT 'href=\"/books/' || id || '\"' FROM book");
	reply = get_as(fx, fx->robin, "/requests");
	assert_contains(reply.body, book_link);
	assert_contains(reply.body, "Approved: Axis is looking for it");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->robin, one);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The Saltmere Ledger (1931) by Ann Example");
	axis_test_reply_clear(&reply);
	/* One that is a stranger's. */
	reply = get_as(fx, fx->sam, one);
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
}

static void
wait_asked(
	Fixture     *fx,
	const gchar *path,
	guint        n
){
	guint tries;

	for (tries = 0; tries < 500 && axis_test_plex_count(fx->library->api, path) < n; tries++)
		g_usleep(10 * 1000);
	g_assert_cmpuint(axis_test_plex_count(fx->library->api, path), ==, n);
}

/* An administrator's look at the Requests page, and at the request's own,
 * starts reading the details that are missing; a person's does not. */
static void
test_book_read(Fixture *fx, gconstpointer data)
{
	gint64 title = ledger(fx);
	g_autofree gchar *id = ask_book(fx, fx->r->robin, title);
	g_autofree gchar *one = g_strdup_printf("/requests/%s", id);
	g_autofree gchar *path = Q("SELECT '/works/' || provider_id || '.json' FROM meta_title WHERE id = %" G_GINT64_FORMAT,
		title);
	AxisTestReply reply;

	/* (The stand-in has no such work, so the details stay missing.) */
	N("UPDATE meta_title SET detail_fetched_at = NULL WHERE id = %" G_GINT64_FORMAT " RETURNING id", title);
	reply = get_as(fx, fx->robin, "/requests");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->robin, one);
	axis_test_reply_clear(&reply);
	g_usleep(200 * 1000);
	g_assert_cmpuint(axis_test_plex_count(fx->library->api, path), ==, 0);
	reply = get_as(fx, fx->admin, "/requests");
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	wait_asked(fx, path, 1);
	g_usleep(200 * 1000);
	reply = get_as(fx, fx->admin, one);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	wait_asked(fx, path, 2);
}

/* What the row says of a book whose details were not read, of one that
 * another closed record is like, and of one that Books has: its own folder and
 * profile, and no field for either. */
static void
test_book_rows(Fixture *fx, gconstpointer data)
{
	gint64 unread = axis_test_requests_book(fx->r, "Grey Harbor", "Bo Sample", 1960);
	gint64 closed = axis_test_requests_book(fx->r, "The Copperfen Gate", "Cy Placeholder", 1961);
	gint64 managed = ledger(fx);
	g_autofree gchar *id = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *third = NULL;
	g_autofree gchar *one = NULL;
	g_autofree gchar *two = NULL;
	g_autofree gchar *three = NULL;
	g_autofree gchar *approve = NULL;
	g_autofree gchar *link = g_strdup_printf("href=\"/title/%" G_GINT64_FORMAT "\"", closed);
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;

	/* (Of a provider that is not here, so that the look cannot read it.) */
	N("UPDATE meta_title SET detail_fetched_at = NULL, provider = 'madeup' WHERE id = %" G_GINT64_FORMAT " RETURNING id",
		unread);
	id = ask_book(fx, fx->r->robin, unread);
	one = g_strdup_printf("/requests/%s", id);
	reply = get_as(fx, fx->admin, one);
	assert_contains(reply.body, "Axis could not read its details, so it cannot tell whether Books has it already.");
	axis_test_reply_clear(&reply);
	N("UPDATE request SET wait_reason = 'no_record' RETURNING id");
	reply = get_as(fx, fx->admin, one);
	assert_contains(reply.body, "Axis could not read its details, so it cannot tell whether Books has it already.");
	assert_contains(reply.body, "but a book with a possible issue needs your approval.");
	axis_test_reply_clear(&reply);
	/* Read since: what it says is of then. */
	N("UPDATE meta_title SET detail_fetched_at = now() WHERE id = %" G_GINT64_FORMAT " RETURNING id", unread);
	reply = get_as(fx, fx->admin, one);
	assert_lacks(reply.body, "so it cannot tell whether Books has it already.");
	assert_contains(reply.body, "but Axis could not read its details when it was asked for.");
	axis_test_reply_clear(&reply);

	/* Another record of a title that is closed to requests. */
	g_assert_true(axis_requests_set_title_closed(fx->r->requests, closed, TRUE, "root", &error));
	g_assert_no_error(error);
	second = ask_book(fx, fx->r->robin, axis_test_requests_book(fx->r, "The Copperfen Gate", "Cy Placeholder", 1962));
	two = g_strdup_printf("/requests/%s", second);
	reply = get_as(fx, fx->admin, two);
	assert_contains(reply.body, link);
	assert_contains(reply.body, ", which was closed to requests.");
	axis_test_reply_clear(&reply);

	/* A book that Books has, stopped. */
	axis_test_requests_add_book(fx->r, managed);
	N("UPDATE book SET monitored = false RETURNING id");
	third = ask_book(fx, fx->r->robin, managed);
	three = g_strdup_printf("/requests/%s", third);
	approve = g_strdup_printf("%s/approve", three);
	reply = get_as(fx, fx->admin, three);
	assert_contains(reply.body, "Books has it already. It keeps its library folder, books, and its format profile, Ebook, "
		"EPUB first.");
	assert_lacks(reply.body, "name=\"root\"");
	assert_lacks(reply.body, "name=\"profile\"");
	axis_test_reply_clear(&reply);
	/* With no default set, nothing else is needed. */
	reply = post_as(fx, fx->admin, three, approve, "");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N("SELECT count(*) FROM book WHERE monitored"), ==, 1);
	/* One with no folder is given one. */
	N("UPDATE book SET monitored = false, root_id = NULL RETURNING id");
	N("DELETE FROM request WHERE kind = 'book' AND book_id IS NOT NULL RETURNING id");
	g_clear_pointer(&third, g_free);
	g_clear_pointer(&three, g_free);
	third = ask_book(fx, fx->r->robin, managed);
	three = g_strdup_printf("/requests/%s", third);
	reply = get_as(fx, fx->admin, three);
	assert_contains(reply.body, "Books has it already, with no library folder. It keeps its format profile, Ebook, EPUB "
		"first.");
	assert_contains(reply.body, "name=\"root\"");
	assert_lacks(reply.body, "name=\"profile\"");
	axis_test_reply_clear(&reply);
}

/* The defaults, the people and the new accounts; and that a form drawn while
 * Books is off changes nothing of books. */
static void
test_book_settings(Fixture *fx, gconstpointer data)
{
	gint64 folder = axis_test_requests_books_folder(fx->r);
	g_autofree gchar *defaults = g_strdup_printf("books_root=%" G_GINT64_FORMAT "&books_profile=%" G_GINT64_FORMAT, folder,
		fx->r->book_profile);
	g_autofree gchar *person = g_strdup_printf("/requests/people/%" G_GINT64_FORMAT, fx->r->robin);
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;

	reply = get_as(fx, fx->admin, "/requests");
	assert_contains(reply.body, "Library folder for requested books");
	assert_contains(reply.body, "Format profile for requested books");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/requests", "/requests/defaults", defaults);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *stored = Q("SELECT value::text FROM setting WHERE key = 'requests.books_root'");
		g_autofree gchar *want = g_strdup_printf("%" G_GINT64_FORMAT, folder);

		g_assert_cmpstr(stored, ==, want);
	}
	reply = get_as(fx, fx->admin, "/requests/people");
	assert_contains(reply.body, "Books a week");
	assert_contains(reply.body, "Books with a possible issue always need your approval, for example a duplicate, a box set, "
		"an unknown author, or a book that was removed before. The request tells you why.");
	assert_contains(reply.body, "5 movies, 5 seasons and 5 books a week");
	assert_contains(reply.body, "Approve robin's book requests automatically");
	assert_contains(reply.body, "name=\"new_auto_books\"");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/requests/people", person, "with_books=yes&auto_books=yes&books_limit=2");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/requests/people", person, "with_books=yes&auto_books=yes&books_limit=1001");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/requests/people", "/requests/people/new-accounts", "with_books=yes&new_auto_books=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_true(axis_settings_get_boolean(fx->r->settings, AXIS_REQUESTS_SETTING_NEW_AUTO_BOOKS));

	/* Off: none of it is shown, and forms without it keep it. */
	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_BOOKS_MODULE_ID, FALSE, &error));
	g_assert_no_error(error);
	reply = get_as(fx, fx->admin, "/requests");
	assert_lacks(reply.body, "for requested books");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/requests/people");
	assert_lacks(reply.body, "Books a week");
	assert_lacks(reply.body, "new_auto_books");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/requests", "/requests/defaults", "movies_root=");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/requests/people", person, "movies_limit=3");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/requests/people", "/requests/people/new-accounts", "new_auto_movies=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *kept = Q("SELECT request_movies_limit || '|' || request_books_limit || '|' || request_auto_books"
			" FROM app_user WHERE username = 'robin'");
		AxisRequestDefaults read;

		g_assert_cmpstr(kept, ==, "3|2|true");
		g_assert_true(axis_requests_get_defaults(fx->r->requests, &read, &error));
		g_assert_true(read.books_ok);
		g_assert_true(axis_settings_get_boolean(fx->r->settings, AXIS_REQUESTS_SETTING_NEW_AUTO_BOOKS));
	}
}

/* (add-title-search-api.)  The Defaults card's row for albums added through
 * the API: shown and saved while Music is on, and kept by a form drawn while
 * it is off. */
static void
test_music_defaults(Fixture *fx, gconstpointer data)
{
	gint64 folder = axis_test_library_add_root(fx->r->t, fx->r->volume_id, fx->r->disk, "music", AXIS_MEDIA_MUSIC);
	gint64 profile = N("SELECT id FROM music_profile ORDER BY id LIMIT 1");
	g_autofree gchar *defaults = g_strdup_printf("movies_root=&music_root=%" G_GINT64_FORMAT "&music_profile=%"
		G_GINT64_FORMAT, folder, profile);
	gint64 incoming = axis_test_library_add_root(fx->r->t, fx->r->volume_id, fx->r->disk, "music-incoming",
		AXIS_MEDIA_MUSIC);
	g_autofree gchar *import = g_strdup_printf("music_root=%" G_GINT64_FORMAT "&music_profile=%" G_GINT64_FORMAT, incoming,
		profile);
	g_autofree gchar *wrong = g_strdup_printf("music_root=%" G_GINT64_FORMAT "&music_profile=%" G_GINT64_FORMAT,
		fx->r->films_root, profile);
	g_autoptr(GError) error = NULL;
	AxisRequestDefaults read;
	AxisTestReply reply;

	N("UPDATE library_root SET mode = 'import' WHERE id = %" G_GINT64_FORMAT " RETURNING id", incoming);
	reply = get_as(fx, fx->admin, "/requests");
	assert_contains(reply.body, "Music folder for albums added through the API");
	assert_contains(reply.body, "Format profile for albums added through the API");
	axis_test_reply_clear(&reply);
	/* A folder of films is no place for an album. */
	reply = post_as(fx, fx->admin, "/requests", "/requests/defaults", wrong);
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/requests", "/requests/defaults", defaults);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_true(axis_requests_get_defaults(fx->r->requests, &read, &error));
	g_assert_no_error(error);
	g_assert_cmpint(read.music_root, ==, folder);
	g_assert_cmpint(read.music_profile, ==, profile);
	g_assert_true(read.music_ok);

	/* An import folder is no place for an album: not listed, and not saved.
	 * (The listed one says its disk.) */
	reply = get_as(fx, fx->admin, "/requests");
	assert_contains(reply.body, ">music, on ");
	assert_lacks(reply.body, "music-incoming");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/requests", "/requests/defaults", import);
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);

	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_MUSIC_MODULE_ID, FALSE, &error));
	g_assert_no_error(error);
	reply = get_as(fx, fx->admin, "/requests");
	assert_lacks(reply.body, "albums added through the API");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/requests", "/requests/defaults", "movies_root=");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_true(axis_requests_get_defaults(fx->r->requests, &read, &error));
	g_assert_cmpint(read.music_root, ==, folder);
	g_assert_true(read.music_ok);
}

/* Scenarios: The module is off; On again; Declined meanwhile, on the pages. */
static void
test_book_off(Fixture *fx, gconstpointer data)
{
	gint64 title = ledger(fx);
	g_autofree gchar *id = ask_book(fx, fx->r->robin, title);
	g_autofree gchar *page = title_path(title);
	g_autofree gchar *one = g_strdup_printf("/requests/%s", id);
	g_autofree gchar *approve = g_strdup_printf("/requests/%s/approve", id);
	g_autofree gchar *form = ask_form(title);
	g_autofree gchar *placement = g_strdup_printf("root=%" G_GINT64_FORMAT "&profile=%" G_GINT64_FORMAT,
		axis_test_requests_books_folder(fx->r), fx->r->book_profile);
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;

	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_BOOKS_MODULE_ID, FALSE, &error));
	g_assert_no_error(error);
	reply = get_as(fx, fx->sam, page);
	assert_lacks(reply.body, "action=\"/requests\"");
	assert_lacks(reply.body, "request-mark");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->sam, "/requests", "/requests", form);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Books cannot be requested here.");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->robin, "/requests");
	assert_lacks(reply.body, "The Saltmere Ledger");
	assert_lacks(reply.body, "Books:");
	assert_lacks(reply.body, "a book");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->robin, one);
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);

	reply = get_as(fx, fx->admin, "/requests");
	assert_contains(reply.body, "The Saltmere Ledger (1931) by Ann Example");
	assert_contains(reply.body, "The Books module is switched off");
	assert_contains(reply.body, "href=\"/admin/modules\"");
	assert_lacks(reply.body, approve);
	assert_contains(reply.body, ">Decline<");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/requests", approve, placement);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "switch it on to approve the request, or decline it.");
	axis_test_reply_clear(&reply);

	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_BOOKS_MODULE_ID, TRUE, &error));
	reply = get_as(fx, fx->robin, "/requests");
	assert_contains(reply.body, "The Saltmere Ledger");
	assert_contains(reply.body, ">Withdraw<");
	axis_test_reply_clear(&reply);
}

/* Scenario: One book waits; more than five are one notice; none while Books
 * is off. */
static void
test_book_attention(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *id = NULL;
	g_autofree gchar *link = NULL;
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;
	guint i;

	axis_requests_set_clock(fx->r->requests, 0);
	N("UPDATE app_user SET request_books_limit = 50 WHERE username = 'robin' RETURNING id");
	id = ask_book(fx, fx->r->robin, ledger(fx));
	link = g_strdup_printf("href=\"/requests/%s\"", id);
	N("UPDATE request SET created_at = now() - interval '2 hours 5 minutes' RETURNING id");
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "The book ");
	assert_contains(reply.body, "The Saltmere Ledger by Ann Example");
	assert_contains(reply.body, ", asked for by robin, waits for approval, for 2 hours.");
	assert_contains(reply.body, link);
	/* It is no part of the number that movies and series have. */
	assert_lacks(reply.body, "1 request waits");
	/* The three kinds lack their defaults. */
	assert_contains(reply.body, "The default library folder or profile is missing for requested movies, for requested "
		"series, and for requested books, so every request waits for you");
	axis_test_reply_clear(&reply);

	for (i = 0; i < 5; i++) {
		g_autofree gchar *name = g_strdup_printf("Made Up Volume %c", 'A' + i);
		g_autofree gchar *author = g_strdup_printf("Person %cson", 'A' + i);

		g_free(ask_book(fx, fx->r->robin, axis_test_requests_book(fx->r, name, author, 1950)));
	}
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "6 requests for books wait for approval, the oldest for 2 hours.");
	assert_lacks(reply.body, "The Saltmere Ledger");
	axis_test_reply_clear(&reply);

	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_BOOKS_MODULE_ID, FALSE, &error));
	g_assert_no_error(error);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_lacks(reply.body, "wait for approval");
	assert_lacks(reply.body, "for requested books");
	axis_test_reply_clear(&reply);
}

/* Scenarios: One person searches without pause; Movies are not held up.  What
 * the stand-in is asked is counted: beyond a person's share nothing is. */
static void
test_book_share(Fixture *fx, gconstpointer data)
{
	guint before;
	guint i;
	AxisTestReply reply;

	/* (The stand-in is asked at Open Library's pace: the share's clock
	 * stands, so that no question comes back meanwhile.) */
	axis_meta_share_set_clock(fx->r->meta, AXIS_TEST_REQUESTS_NOW_US);
	/* Behind the tab of movies no books are asked for, at a person's
	 * expense; at an administrator's they are. */
	reply = get_as(fx, fx->robin, "/search?q=lantern&kind=film");
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	g_usleep(200 * 1000);
	g_assert_cmpuint(axis_test_plex_count(fx->library->api, "/search.json"), ==, 0);
	for (i = 0; i < 3; i++) {
		g_autofree gchar *path = g_strdup_printf("/search?q=tide+%c&kind=book", 'a' + i);

		reply = get_as(fx, fx->robin, path);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_lacks(reply.body, "cannot look up more books");
		axis_test_reply_clear(&reply);
	}
	before = axis_test_plex_count(fx->library->api, "/search.json");
	g_assert_cmpuint(before, >, 0);
	reply = get_as(fx, fx->robin, "/search?q=tide+z&kind=book");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Axis cannot look up more books for you right now. Try again in ");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_plex_count(fx->library->api, "/search.json"), ==, before);
	/* What the store holds is still theirs, and so are the movies. */
	reply = get_as(fx, fx->robin, "/search?q=tide+a&kind=book");
	assert_contains(reply.body, "The Saltmere Ledger");
	assert_lacks(reply.body, "cannot look up more books");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->robin, "/search?q=lantern");
	assert_contains(reply.body, "The Lantern Orchard");
	assert_contains(reply.body, "cannot look up more books");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_plex_count(fx->library->api, "/search.json"), ==, before);
	/* An administrator is not held to it. */
	reply = get_as(fx, fx->admin, "/search?q=tide+z&kind=book");
	assert_contains(reply.body, "The Saltmere Ledger");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_test_plex_count(fx->library->api, "/search.json"), >, before);
	/* And a minute later the person may go on. */
	axis_meta_share_set_clock(fx->r->meta, AXIS_TEST_REQUESTS_NOW_US + G_TIME_SPAN_MINUTE);
	reply = get_as(fx, fx->robin, "/search?q=tide+y&kind=book");
	assert_lacks(reply.body, "cannot look up more books");
	axis_test_reply_clear(&reply);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	AXIS_TEST_ADD_DB_CASE("/web/requests/adult-title", Fixture, NULL, test_adult_title);
	AXIS_TEST_ADD_DB_CASE("/web/requests/user-asks", Fixture, NULL, test_user_asks);
	AXIS_TEST_ADD_DB_CASE("/web/requests/mine", Fixture, NULL, test_mine);
	AXIS_TEST_ADD_DB_CASE("/web/requests/decide", Fixture, NULL, test_decide);
	AXIS_TEST_ADD_DB_CASE("/web/requests/try-again", Fixture, NULL, test_try_again);
	AXIS_TEST_ADD_DB_CASE("/web/requests/tvdb-order-missing", Fixture, GUINT_TO_POINTER(WITH_TVDB),
		test_tvdb_order_missing);
	AXIS_TEST_ADD_DB_CASE("/web/requests/states-of-a-search", Fixture, NULL, test_states_of_a_search);
	AXIS_TEST_ADD_DB_CASE("/web/requests/who-asked", Fixture, NULL, test_who_asked);
	AXIS_TEST_ADD_DB_CASE("/web/requests/series-page", Fixture, NULL, test_series_page);
	AXIS_TEST_ADD_DB_CASE("/web/requests/module-off", Fixture, NULL, test_module_off);
	AXIS_TEST_ADD_DB_CASE("/web/requests/new-account-switches", Fixture, NULL, test_new_account_switches);
	AXIS_TEST_ADD_DB_CASE("/web/requests/switches-and-limits", Fixture, NULL, test_people);
	AXIS_TEST_ADD_DB_CASE("/web/attention/requests", Fixture, NULL, test_attention);
	AXIS_TEST_ADD_DB_CASE("/web/requests/nothing-typed-is-logged", Fixture, NULL, test_nothing_typed_is_logged);
	AXIS_TEST_ADD_DB_CASE("/web/requests/account-goes", Fixture, GUINT_TO_POINTER(REAL_ACCOUNTS), test_account_goes);
	AXIS_TEST_ADD_DB_CASE("/web/requests/book/asked", Fixture, GUINT_TO_POINTER(WITH_BOOKS), test_book_asked);
	AXIS_TEST_ADD_DB_CASE("/web/requests/book/odd", Fixture, GUINT_TO_POINTER(WITH_BOOKS), test_book_odd_on_card);
	AXIS_TEST_ADD_DB_CASE("/web/requests/book/follows", Fixture, GUINT_TO_POINTER(WITH_BOOKS), test_book_follows);
	AXIS_TEST_ADD_DB_CASE("/web/requests/book/decided", Fixture, GUINT_TO_POINTER(WITH_BOOKS), test_book_decided);
	AXIS_TEST_ADD_DB_CASE("/web/requests/book/rows", Fixture, GUINT_TO_POINTER(WITH_BOOKS), test_book_rows);
	AXIS_TEST_ADD_DB_CASE("/web/requests/book/read", Fixture, GUINT_TO_POINTER(WITH_BOOKS), test_book_read);
	AXIS_TEST_ADD_DB_CASE("/web/requests/book/settings", Fixture, GUINT_TO_POINTER(WITH_BOOKS), test_book_settings);
	AXIS_TEST_ADD_DB_CASE("/web/requests/music/defaults", Fixture, GUINT_TO_POINTER(WITH_MUSIC), test_music_defaults);
	AXIS_TEST_ADD_DB_CASE("/web/requests/book/off", Fixture, GUINT_TO_POINTER(WITH_BOOKS), test_book_off);
	AXIS_TEST_ADD_DB_CASE("/web/requests/book/attention", Fixture, GUINT_TO_POINTER(WITH_BOOKS), test_book_attention);
	AXIS_TEST_ADD_DB_CASE("/web/requests/book/share", Fixture, GUINT_TO_POINTER(WITH_BOOKS), test_book_share);
	AXIS_TEST_ADD_DB_CASE("/web/requests/users-warning", Fixture, GUINT_TO_POINTER(REAL_ACCOUNTS),
		test_users_warning);

	return g_test_run();
}
