/*
 * axis-portal-view.c - the pages of axis-portal, as text
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "axis-portal-view.h"

#include <string.h>

#include "axis-portal-form.h"
#include "api/axis-portal-proto.h"

/* ── Writing markup ─────────────────────────────────────────────── */

void
axis_portal_view_escape(
	GString     *out,
	const gchar *text
){
	g_autofree gchar *valid = NULL;
	const gchar *p;

	if (text == NULL)
		return;
	if (!g_utf8_validate(text, -1, NULL)) {
		valid = g_utf8_make_valid(text, -1);
		text = valid;
	}
	for (p = text; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		switch (c) {
		case '&':
			g_string_append(out, "&amp;");
			break;
		case '<':
			g_string_append(out, "&lt;");
			break;
		case '>':
			g_string_append(out, "&gt;");
			break;
		case '"':
			g_string_append(out, "&quot;");
			break;
		case '\'':
			g_string_append(out, "&#39;");
			break;
		case '`':
			g_string_append(out, "&#96;");
			break;
		case '\n':
		case '\r':
		case '\t':
			g_string_append_c(out, ' ');
			break;
		default:
			if (c < 0x20 || c == 0x7f || g_unichar_iscntrl(c))
				break;
			g_string_append_unichar(out, c);
			break;
		}
	}
}

/* <@tag class="@klass">@text</@tag>; @tag and @klass are literals. */
static void
element(
	GString     *out,
	const gchar *tag,
	const gchar *klass,
	const gchar *text
){
	g_string_append_printf(out, "<%s", tag);
	if (klass != NULL)
		g_string_append_printf(out, " class=\"%s\"", klass);
	g_string_append_c(out, '>');
	axis_portal_view_escape(out, text);
	g_string_append_printf(out, "</%s>", tag);
}

/* <input type="hidden" name="@name" value="@value">; @name is a literal. */
static void
hidden(
	GString     *out,
	const gchar *name,
	const gchar *value
){
	g_string_append_printf(out, "<input type=\"hidden\" name=\"%s\" value=\"", name);
	axis_portal_view_escape(out, value);
	g_string_append(out, "\">");
}

/* A time as "2031-05-17 00:00 UTC". */
static gchar *
time_words(gint64 seconds)
{
	g_autoptr(GDateTime) when = g_date_time_new_from_unix_utc(seconds);
	gchar *text = when != NULL ? g_date_time_format(when, "%Y-%m-%d %H:%M UTC") : NULL;

	return text != NULL ? text : g_strdup("an unknown time");
}

static gchar *
day_words(gint64 seconds)
{
	g_autoptr(GDateTime) when = g_date_time_new_from_unix_utc(seconds);
	gchar *text = when != NULL ? g_date_time_format(when, "%Y-%m-%d") : NULL;

	return text != NULL ? text : g_strdup("");
}

/* "movie", "series", "book": as an address and a form say it. */
static const gchar *
kind_word(AxisPortalKind kind)
{
	return kind == AXIS_PORTAL_KIND_IS_SERIES ? "series" : kind == AXIS_PORTAL_KIND_IS_BOOK ? "book" : "movie";
}

static const gchar *
kind_label(AxisPortalKind kind)
{
	return kind == AXIS_PORTAL_KIND_IS_SERIES ? "TV" : kind == AXIS_PORTAL_KIND_IS_BOOK ? "Book" : "Movie";
}

/* What is left of @kind for @who. */
static const AxisPortalQuota *
quota_for(
	const AxisPortalWho *who,
	AxisPortalKind       kind
){
	return kind == AXIS_PORTAL_KIND_IS_SERIES ? &who->seasons : kind == AXIS_PORTAL_KIND_IS_BOOK ? &who->books :
		&who->movies;
}

/* "Several books in one", "Part of a book"; %NULL for a book that is itself. */
static const gchar *
holds_label(AxisPortalHolds holds)
{
	return holds == AXIS_PORTAL_HOLDS_SEVERAL ? "Several books in one" : holds == AXIS_PORTAL_HOLDS_PART ?
		"Part of a book" : NULL;
}

static const gchar *
title_state_label(AxisPortalTitleState state)
{
	switch (state) {
	case AXIS_PORTAL_TITLE_AVAILABLE:
		return "In the library";
	case AXIS_PORTAL_TITLE_PARTLY:
		return "Partly in the library";
	case AXIS_PORTAL_TITLE_DOWNLOADING:
		return "Downloading";
	case AXIS_PORTAL_TITLE_APPROVED:
		return "Approved";
	case AXIS_PORTAL_TITLE_REQUESTED:
		return "Requested";
	case AXIS_PORTAL_TITLE_DECLINED:
		return "Declined";
	case AXIS_PORTAL_TITLE_CLOSED:
		return "Closed to requests";
	case AXIS_PORTAL_TITLE_OPEN:
	default:
		return "Can be requested";
	}
}

/* The class of a state's badge: a literal of this file. */
static const gchar *
title_state_class(AxisPortalTitleState state)
{
	switch (state) {
	case AXIS_PORTAL_TITLE_AVAILABLE:
		return "badge good";
	case AXIS_PORTAL_TITLE_PARTLY:
	case AXIS_PORTAL_TITLE_DOWNLOADING:
	case AXIS_PORTAL_TITLE_APPROVED:
	case AXIS_PORTAL_TITLE_REQUESTED:
		return "badge busy";
	case AXIS_PORTAL_TITLE_DECLINED:
	case AXIS_PORTAL_TITLE_CLOSED:
		return "badge bad";
	case AXIS_PORTAL_TITLE_OPEN:
	default:
		return "badge";
	}
}

static const gchar *
request_state_label(AxisPortalRequestState state)
{
	switch (state) {
	case AXIS_PORTAL_REQUEST_APPROVED:
		return "Approved";
	case AXIS_PORTAL_REQUEST_DOWNLOADING:
		return "Downloading";
	case AXIS_PORTAL_REQUEST_PARTLY:
		return "Partly in the library";
	case AXIS_PORTAL_REQUEST_AVAILABLE:
		return "In the library";
	case AXIS_PORTAL_REQUEST_DECLINED:
		return "Declined";
	case AXIS_PORTAL_REQUEST_WITHDRAWN:
		return "Withdrawn";
	case AXIS_PORTAL_REQUEST_FAILED:
		return "Failed";
	case AXIS_PORTAL_REQUEST_WAITING:
	default:
		return "Waiting for approval";
	}
}

static const gchar *
request_state_class(AxisPortalRequestState state)
{
	switch (state) {
	case AXIS_PORTAL_REQUEST_AVAILABLE:
		return "badge good";
	case AXIS_PORTAL_REQUEST_DECLINED:
	case AXIS_PORTAL_REQUEST_FAILED:
		return "badge bad";
	case AXIS_PORTAL_REQUEST_WITHDRAWN:
		return "badge";
	default:
		return "badge busy";
	}
}

const gchar *
axis_portal_view_cause_words(AxisPortalCause cause)
{
	switch (cause) {
	case AXIS_PORTAL_CAUSE_NOT_ADDED:
		return "The title could not be added.";
	case AXIS_PORTAL_CAUSE_DOWNLOAD_FAILED:
		return "A download failed. Axis is looking again.";
	case AXIS_PORTAL_CAUSE_NEEDS_ADMIN:
		return "A download finished and needs the administrator.";
	case AXIS_PORTAL_CAUSE_REMOVED:
		return "The title was removed from Axis.";
	case AXIS_PORTAL_CAUSE_NONE:
	default:
		return "";
	}
}

/* "Popular" for "popular"; a name this file does not know is shown as it
 * is, with spaces for its underscores (the reader allows [a-z0-9_-] only). */
static gchar *
list_label(const gchar *list)
{
	static const gchar *const known[][2] = {
		{ "popular", "Popular" }, { "trending", "Trending" }, { "released", "Released" },
		{ "now", "In cinemas or on the air" }, { "upcoming", "Coming soon" },
		{ "top_rated", "Top rated" }
	};
	gchar *label;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(known); i++) {
		if (strcmp(list, known[i][0]) == 0)
			return g_strdup(known[i][1]);
	}
	label = g_strdup(list);
	g_strdelimit(label, "_", ' ');
	return label;
}

/* Whether @list has anything of @kind.  The daemon names its lists once,
 * for both kinds, and two of them are of movies only (a movie comes out and
 * is released to buy; a series is on the air or is not): under TV their
 * tabs would lead to a list that is always empty. */
static gboolean
list_is_for(
	const gchar    *list,
	AxisPortalKind  kind
){
	return kind != AXIS_PORTAL_KIND_IS_SERIES || (strcmp(list, "released") != 0 && strcmp(list, "upcoming") != 0);
}

/* "Season 2", or "Specials" for season 0. */
static void
season_name(
	GString *out,
	gint     number
){
	if (number == 0)
		g_string_append(out, "Specials");
	else
		g_string_append_printf(out, "Season %d", number);
}

/* "seasons 1, 2 and 5" of a list of numbers. */
static void
season_list(
	GString      *out,
	const GArray *seasons
){
	guint i;

	g_string_append(out, seasons->len == 1 ? "season " : "seasons ");
	for (i = 0; i < seasons->len; i++) {
		if (i > 0)
			g_string_append(out, i + 1 == seasons->len ? " and " : ", ");
		g_string_append_printf(out, "%d", g_array_index(seasons, gint, i));
	}
}

/* ── The frame of every page ────────────────────────────────────── */

/* What is left of one kind's quota. */
static void
quota_words(
	GString               *out,
	const gchar           *what,
	const AxisPortalQuota *quota
){
	if (quota->limit == 0)
		g_string_append_printf(out, "%s: none. ", what);
	else
		g_string_append_printf(out, "%s: %u of %u left. ", what, quota->left, quota->limit);
}

/* A number that changes when the stylesheet does.  A page names the
 * stylesheet with it, so that a browser that kept the old stylesheet for its
 * hour does not lay a new page out with it. */
static guint
style_version(void)
{
	static gsize version = 0;

	if (g_once_init_enter(&version)) {
		g_autofree gchar *sum = g_compute_checksum_for_string(G_CHECKSUM_SHA256, axis_portal_view_style(), -1);

		g_once_init_leave(&version, (gsize)(g_ascii_strtoull(sum + 56, NULL, 16) | 1u));
	}
	return (guint)version;
}

/* The Axis mark, with the geometry of data/web/icons/logo-mark.svg exactly;
 * the stylesheet colours it.  Inline, so that nothing more is served. */
#define MARK \
	"<svg class=\"mark\" width=\"34\" height=\"34\" viewBox=\"0 0 64 64\" aria-hidden=\"true\"><defs><mask id=\"hub\"><rect widt" \
	"h=\"64\" height=\"64\" fill=\"#fff\"/><circle cx=\"32\" cy=\"32\" r=\"3.6\" fill=\"#000\"/></mas" \
	"k></defs><g mask=\"url(#hub)\"><path class=\"s1\" d=\"M32 32 L32 3.3 A28.7 28.7 0 0 1 40.87 4.7 " \
	"Z\"/><path class=\"s2\" d=\"M32 32 L40.87 4.7 A28.7 28.7 0 0 1 48.87 8.78 Z\"/><path class=\"s3" \
	"\" d=\"M32 32 L48.87 8.78 A28.7 28.7 0 0 1 55.5 15.54 Z\"/><path class=\"s1\" d=\"M32 32 L32 60.7" \
	" A28.7 28.7 0 0 1 23.13 59.3 Z\"/><path class=\"s2\" d=\"M32 32 L23.13 59.3 A28.7 28.7 0 0 1 15." \
	"13 55.22 Z\"/><path class=\"s3\" d=\"M32 32 L15.13 55.22 A28.7 28.7 0 0 1 8.5 48.46 Z\"/><path c" \
	"lass=\"ln\" d=\"M6.6 49.8 L57.4 14.2\"/></g></svg>"

static void
page_begin(
	GString               *out,
	const gchar           *title,
	const AxisPortalFrame *frame
){
	g_string_append(out, "<!DOCTYPE html>\n<html lang=\"en\"><head><meta charset=\"utf-8\">"
		"<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
		"<meta name=\"referrer\" content=\"same-origin\"><title>");
	axis_portal_view_escape(out, title);
	g_string_append(out, " - Axis requests</title><link rel=\"stylesheet\" href=\"" AXIS_PORTAL_STYLE_PATH "?v=");
	g_string_append_printf(out, "%08x", style_version());
	g_string_append(out, "\"></head><body><header class=\"top\">");
	if (frame == NULL || frame->who == NULL) {
		/* The name leads to the main page for everybody: "/" sends a person who
		 * is not logged in to the login. */
		g_string_append(out, "<a class=\"brand\" href=\"/\">" MARK "Axis requests</a></header><main>");
		return;
	}
	g_string_append(out, "<a class=\"brand\" href=\"/\">" MARK "Axis requests</a><nav><a href=\"/\">Browse</a>"
		"<a href=\"/requests\">My requests</a></nav>"
		"<form class=\"find\" method=\"get\" action=\"/search\"><label><span class=\"sr\">Search</span>"
		"<input type=\"search\" name=\"q\" maxlength=\"100\" placeholder=\"Search movies and TV\" required></label>"
		"<button type=\"submit\">Search</button></form><div class=\"who\">");
	element(out, "span", "name", frame->who->name);
	g_string_append(out, "<form method=\"post\" action=\"/logout\">");
	hidden(out, AXIS_PORTAL_CSRF_FIELD, frame->csrf);
	g_string_append(out, "<button type=\"submit\">Log out</button></form></div></header><p class=\"quota\">");
	quota_words(out, "Movies", &frame->who->movies);
	quota_words(out, "Seasons", &frame->who->seasons);
	if (frame->who->has_books)
		quota_words(out, "Books", &frame->who->books);
	if (frame->who->movies.limit > 0 || frame->who->seasons.limit > 0 ||
	    (frame->who->has_books && frame->who->books.limit > 0)) {
		g_autofree gchar *ends = time_words(frame->who->movies.limit > 0 ? frame->who->movies.window_ends :
			frame->who->seasons.limit > 0 ? frame->who->seasons.window_ends : frame->who->books.window_ends);

		g_string_append(out, "The count starts again at ");
		axis_portal_view_escape(out, ends);
		g_string_append_c(out, '.');
	}
	g_string_append(out, "</p><main>");
}

static gchar *
page_end(GString *out)
{
	g_string_append(out, "</main></body></html>\n");
	return g_string_free(out, FALSE);
}

/* ── Pages ──────────────────────────────────────────────────────── */

gchar *
axis_portal_view_login(
	const gchar *form_token,
	const gchar *next,
	const gchar *message
){
	GString *out = g_string_new(NULL);

	page_begin(out, "Log in", NULL);
	g_string_append(out, "<h1>Log in</h1>");
	if (message != NULL)
		element(out, "p", "notice", message);
	if (form_token != NULL) {
		g_string_append(out, "<form class=\"login\" method=\"post\" action=\"/login\">");
		hidden(out, AXIS_PORTAL_CSRF_FIELD, form_token);
		if (next != NULL)
			hidden(out, "next", next);
		g_string_append(out, "<label>Username <input type=\"text\" name=\"username\" autocomplete=\"username\" "
			"maxlength=\"64\" required autofocus></label>"
			"<label>Password <input type=\"password\" name=\"password\" autocomplete=\"current-password\" "
			"maxlength=\"1024\" required></label><button type=\"submit\">Log in</button></form>"
			"<p class=\"hint\">The administrator of this Axis gives you your username and password.</p>"
			/* No link and no address: the portal must not say where Axis is. */
			"<p class=\"hint\">This page is for people who ask for titles. Administrators log in at Axis "
			"itself, never here.</p>");
	}
	return page_end(out);
}

gchar *
axis_portal_view_message(
	const AxisPortalFrame *frame,
	const gchar           *heading,
	const gchar           *text
){
	GString *out = g_string_new(NULL);

	page_begin(out, heading, frame);
	element(out, "h1", NULL, heading);
	element(out, "p", "notice", text);
	/* The page the browser came from, when it is one of this portal's
	 * (checked by the caller): a link, escaped, never a redirect. */
	if (frame != NULL && frame->came_from != NULL) {
		g_string_append(out, "<p><a class=\"go\" href=\"");
		axis_portal_view_escape(out, frame->came_from);
		g_string_append(out, "\">Back to the page you came from</a></p>");
	}
	/* Whoever it is for: a person who is logged in is not told to log in
	 * again, and "/" sends one who is not to the login. */
	if (frame == NULL || frame->who == NULL)
		g_string_append(out, "<p><a class=\"go\" href=\"/\">Go to the main page</a></p>");
	else
		g_string_append(out, "<p><a class=\"go\" href=\"/\">Back to the main page</a></p>");
	return page_end(out);
}

/* One title of a list: its poster, its name, its state. */
static void
card(
	GString               *out,
	const AxisPortalTitleInfo *title
){
	g_string_append_printf(out, "<li class=\"card\"><a href=\"/title/%" G_GINT64_FORMAT "\">", title->id);
	if (title->has_poster) {
		g_string_append_printf(out, "<img src=\"/art/%" G_GINT64_FORMAT "\" width=\"154\" height=\"231\" "
			"loading=\"lazy\" alt=\"", title->id);
		axis_portal_view_escape(out, title->name);
		g_string_append(out, "\">");
	} else {
		g_string_append(out, "<span class=\"noposter\">No picture</span>");
	}
	element(out, "span", "name", title->name);
	g_string_append(out, "</a>");
	if (title->authors != NULL && title->authors[0] != '\0')
		element(out, "span", "by", title->authors);
	g_string_append(out, "<span class=\"facts\">");
	g_string_append(out, kind_label(title->kind));
	if (title->year > 0)
		g_string_append_printf(out, ", %d", title->year);
	g_string_append(out, "</span>");
	if (holds_label(title->holds) != NULL)
		element(out, "span", "holds", holds_label(title->holds));
	element(out, "span", title_state_class(title->state), title_state_label(title->state));
	if (title->asked_by != NULL) {
		g_string_append(out, "<span class=\"asked\">Asked by ");
		axis_portal_view_escape(out, title->asked_by);
		g_string_append(out, "</span>");
	}
	g_string_append(out, "</li>");
}

static void
cards(
	GString                *out,
	const AxisPortalTitles *titles
){
	guint i;

	g_string_append(out, "<ul class=\"cards\">");
	for (i = 0; i < titles->titles->len; i++)
		card(out, g_ptr_array_index(titles->titles, i));
	g_string_append(out, "</ul>");
}

/* What to type to find a book. */
static void
books_hint(GString *out)
{
	element(out, "p", "hint", "Type a book's title, its author, or both, and press Search.");
}

gchar *
axis_portal_view_home(
	const AxisPortalFrame  *frame,
	const AxisPortalHello  *hello,
	AxisPortalKind          kind,
	const gchar            *list,
	const AxisPortalTitles *titles,
	AxisPortalLanguages     languages
){
	GString *out = g_string_new(NULL);
	const gchar *every = languages == AXIS_PORTAL_LANGUAGES_EVERY ? "&amp;language=all" : "";
	guint i;

	page_begin(out, "Browse", frame);
	g_string_append(out, "<h1>Browse</h1>");
	if (!hello->movies && !hello->series && !hello->books) {
		element(out, "p", "notice", "Nothing can be requested at the moment.");
		return page_end(out);
	}
	g_string_append(out, "<nav class=\"tabs\">");
	if (hello->movies)
		g_string_append_printf(out, "<a%s href=\"/?kind=movie%s\">Movies</a>",
			kind == AXIS_PORTAL_KIND_IS_MOVIE ? " class=\"here\"" : "", every);
	if (hello->series)
		g_string_append_printf(out, "<a%s href=\"/?kind=series%s\">TV</a>",
			kind == AXIS_PORTAL_KIND_IS_SERIES ? " class=\"here\"" : "", every);
	if (hello->books)
		g_string_append_printf(out, "<a%s href=\"/?kind=book\">Books</a>",
			kind == AXIS_PORTAL_KIND_IS_BOOK ? " class=\"here\"" : "");
	g_string_append(out, "</nav>");
	/* No list of books to browse: a search, which is made when its button is
	 * pressed. */
	if (kind == AXIS_PORTAL_KIND_IS_BOOK) {
		books_hint(out);
		g_string_append(out, "<form class=\"search\" method=\"get\" action=\"/search\">");
		hidden(out, "kind", "book");
		g_string_append(out, "<label>Title or author <input type=\"search\" name=\"q\" maxlength=\"100\" required>"
			"</label><button type=\"submit\">Search</button></form>");
		return page_end(out);
	}
	if (hello->lists[0] == NULL || list == NULL) {
		element(out, "p", "notice", "There are no lists to browse yet. Search for a title by its name.");
		return page_end(out);
	}
	g_string_append(out, "<nav class=\"tabs lists\">");
	for (i = 0; hello->lists[i] != NULL; i++) {
		g_autofree gchar *label = NULL;

		if (!list_is_for(hello->lists[i], kind))
			continue;
		label = list_label(hello->lists[i]);
		/* A list's name is of [a-z0-9_-]: the reader refused any other. */
		g_string_append_printf(out, "<a%s href=\"/?kind=%s&amp;list=", strcmp(hello->lists[i], list) == 0 ?
			" class=\"here\"" : "", kind_word(kind));
		axis_portal_view_escape(out, hello->lists[i]);
		g_string_append_printf(out, "%s\">", every);
		axis_portal_view_escape(out, label);
		g_string_append(out, "</a>");
	}
	g_string_append(out, "</nav>");
	if (languages == AXIS_PORTAL_LANGUAGES_YOURS && (titles == NULL || titles->titles->len == 0)) {
		/* The filter may be why: say so, and offer the way out. */
		g_string_append(out, "<p class=\"notice\">This list holds no title in the languages your browser asks for. "
			"<a href=\"/?kind=");
		g_string_append(out, kind_word(kind));
		g_string_append(out, "&amp;list=");
		axis_portal_view_escape(out, list);
		g_string_append(out, "&amp;language=all\">Show every language</a></p>");
	} else if (titles == NULL || titles->titles->len == 0) {
		element(out, "p", "notice", "This list holds nothing at the moment.");
	} else {
		cards(out, titles);
		g_string_append(out, "<nav class=\"pages\">");
		if (titles->page > 1) {
			g_string_append_printf(out, "<a href=\"/?kind=%s&amp;list=", kind_word(kind));
			axis_portal_view_escape(out, list);
			g_string_append_printf(out, "&amp;page=%u%s\">Earlier</a>", titles->page - 1, every);
		}
		/* No link to a page that the portal would refuse. */
		if (titles->more && titles->page < AXIS_PORTAL_MAX_PAGE) {
			g_string_append_printf(out, "<a href=\"/?kind=%s&amp;list=", kind_word(kind));
			axis_portal_view_escape(out, list);
			g_string_append_printf(out, "&amp;page=%u%s\">More</a>", titles->page + 1, every);
		}
		g_string_append(out, "</nav>");
	}
	if (languages != AXIS_PORTAL_LANGUAGES_NONE &&
	    !(languages == AXIS_PORTAL_LANGUAGES_YOURS && (titles == NULL || titles->titles->len == 0))) {
		/* The choice, a link and no script: from the browser's languages to
		 * every language, and back. */
		g_string_append_printf(out, "<p class=\"language-choice\">%s <a href=\"/?kind=%s&amp;list=",
			languages == AXIS_PORTAL_LANGUAGES_YOURS ?
				"These titles are in the languages your browser asks for." : "These titles are in every language.",
			kind_word(kind));
		axis_portal_view_escape(out, list);
		g_string_append(out, languages == AXIS_PORTAL_LANGUAGES_YOURS ?
			"&amp;language=all\">Show every language</a></p>" : "\">Show only my languages</a></p>");
	}
	return page_end(out);
}

gchar *
axis_portal_view_search(
	const AxisPortalFrame  *frame,
	const gchar            *query,
	gint                    kind,
	const AxisPortalTitles *titles,
	const gchar            *refused
){
	GString *out = g_string_new(NULL);
	gboolean book = kind == (gint)AXIS_PORTAL_KIND_IS_BOOK;

	page_begin(out, "Search", frame);
	g_string_append(out, "<h1>Search</h1>");
	if (refused != NULL)
		element(out, "p", "notice", refused);
	else if (book && titles == NULL)
		books_hint(out);
	g_string_append_printf(out, "<form class=\"search\" method=\"get\" action=\"/search\"><label>%s <input type=\"search\" "
		"name=\"q\" maxlength=\"100\" required value=\"", book ? "Title or author" : "Name");
	axis_portal_view_escape(out, query);
	g_string_append(out, "\"></label><label>Kind <select name=\"kind\">");
	g_string_append_printf(out, "<option value=\"any\"%s>Movies and TV</option>", kind < 0 ? " selected" : "");
	g_string_append_printf(out, "<option value=\"movie\"%s>Movies</option>", kind == 0 ? " selected" : "");
	g_string_append_printf(out, "<option value=\"series\"%s>TV</option>", kind == 1 ? " selected" : "");
	if (book || (frame != NULL && frame->who != NULL && frame->who->has_books))
		g_string_append_printf(out, "<option value=\"book\"%s>Books</option>", book ? " selected" : "");
	g_string_append(out, "</select></label><button type=\"submit\">Search</button></form>");
	if (titles != NULL) {
		if (titles->stale)
			element(out, "p", "notice", "The details provider did not answer. These are results from before, and "
				"they may be incomplete.");
		if (titles->titles->len == 0) {
			element(out, "p", "notice", "Nothing was found.");
		} else {
			cards(out, titles);
			if (titles->more && query != NULL && titles->page < AXIS_PORTAL_SEARCH_MAX_PAGE) {
				g_autofree gchar *escaped = g_uri_escape_string(query, NULL, FALSE);

				g_string_append(out, "<nav class=\"pages\"><a href=\"/search?q=");
				axis_portal_view_escape(out, escaped);
				g_string_append_printf(out, "&amp;kind=%s&amp;page=%u\">More</a></nav>",
					kind < 0 ? "any" : kind_word((AxisPortalKind)kind), titles->page + 1);
			}
		}
	}
	return page_end(out);
}

/* Whether a title or a season in @state can be asked for. */
static gboolean
can_ask(AxisPortalTitleState state)
{
	return state == AXIS_PORTAL_TITLE_OPEN || state == AXIS_PORTAL_TITLE_DECLINED;
}

/* Whether an existing request for it can be followed. */
static gboolean
can_follow(AxisPortalTitleState state)
{
	return state == AXIS_PORTAL_TITLE_REQUESTED || state == AXIS_PORTAL_TITLE_APPROVED ||
		state == AXIS_PORTAL_TITLE_DOWNLOADING || state == AXIS_PORTAL_TITLE_PARTLY;
}

/* What a request that was just made answered. */
static void
asked_notice(
	GString               *out,
	const AxisPortalAsked *asked
){
	g_string_append(out, "<div class=\"notice\"><p>");
	switch (asked->outcome) {
	case AXIS_PORTAL_OUTCOME_MADE:
		g_string_append(out, asked->request != NULL && asked->request->state != AXIS_PORTAL_REQUEST_WAITING ?
			"Your request is made and approved." : "Your request is made. It waits for the administrator.");
		break;
	case AXIS_PORTAL_OUTCOME_FOLLOWED:
		g_string_append(out, "Someone asked for this already. You now follow that request.");
		break;
	case AXIS_PORTAL_OUTCOME_AVAILABLE:
		g_string_append(out, "This is in the library already.");
		break;
	case AXIS_PORTAL_OUTCOME_UNCHANGED:
	default:
		g_string_append(out, "You asked for this already.");
		break;
	}
	g_string_append(out, "</p>");
	if (asked->left_available->len > 0) {
		g_string_append(out, "<p>Left out, because in the library already: ");
		season_list(out, asked->left_available);
		g_string_append(out, ".</p>");
	}
	if (asked->left_requested->len > 0) {
		g_string_append(out, "<p>Left out, because requested already: ");
		season_list(out, asked->left_requested);
		g_string_append(out, ".</p>");
	}
	g_string_append(out, "<p><a href=\"/requests\">My requests</a></p></div>");
}

/* What is left for @kind, in a sentence under the form. */
static void
left_words(
	GString               *out,
	const AxisPortalFrame *frame,
	AxisPortalKind         kind
){
	const AxisPortalQuota *quota;
	g_autofree gchar *ends = NULL;

	if (frame == NULL || frame->who == NULL)
		return;
	quota = quota_for(frame->who, kind);
	ends = time_words(quota->window_ends);
	g_string_append_printf(out, "<p class=\"left\">You can ask for %u more of %u %s until ", quota->left, quota->limit,
		kind == AXIS_PORTAL_KIND_IS_SERIES ? "seasons" : kind == AXIS_PORTAL_KIND_IS_BOOK ? "books" : "movies");
	axis_portal_view_escape(out, ends);
	g_string_append(out, ". Following a request that exists does not count.</p>");
}

/* (home-release-date.)  A movie that is not out yet: from when Axis looks
 * for it, in one sentence; %NULL when nothing is to be said.  Transfer
 * full. */
static gchar *
looks_words(
	AxisPortalLooksBy  by,
	const gchar       *from
){
	switch (by) {
	case AXIS_PORTAL_LOOKS_HOME:
		return g_strdup_printf("Not out to buy or stream yet. Axis looks for it from %s, the day it comes out to "
			"buy or stream.", from);
	case AXIS_PORTAL_LOOKS_CINEMA:
		return g_strdup_printf("Not out to buy or stream yet. Axis looks for it from %s, a while after it was in "
			"cinemas.", from);
	case AXIS_PORTAL_LOOKS_RELEASE:
		return g_strdup_printf("Not out yet. Axis looks for it from %s, the day it is released.", from);
	case AXIS_PORTAL_LOOKS_UNKNOWN:
		return g_strdup("Not out yet, and no release date is known. Axis looks for it once there is one.");
	case AXIS_PORTAL_LOOKS_NONE:
	default:
		return NULL;
	}
}

/* An approved movie that is not out yet, as its request reads; %NULL when
 * nothing is to be said.  Transfer full. */
static gchar *
looks_request_words(
	AxisPortalLooksBy  by,
	const gchar       *from
){
	if (by == AXIS_PORTAL_LOOKS_NONE)
		return NULL;
	if (by == AXIS_PORTAL_LOOKS_UNKNOWN)
		return g_strdup("Axis looks for it when it is released; no date is known yet.");
	return g_strdup_printf("Axis looks for it when it is released, expected %s.", from);
}

/* When a book is expected, no nearer than its provider says: "on 2031-03-09",
 * "in March 2031", "in 2031".  @from: as the reader gave it.  Transfer full. */
static gchar *
expected_words(const gchar *from)
{
	static const gchar *const months[] = {
		"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November",
		"December"
	};
	gsize length = strlen(from);
	guint month = length == 7 ? (guint)g_ascii_strtoull(from + 5, NULL, 10) : 0;

	if (month >= 1 && month <= G_N_ELEMENTS(months))
		return g_strdup_printf("in %s %.4s", months[month - 1], from);
	return g_strdup_printf("%s %s", length == 4 ? "in" : "on", from);
}

/* A book that is not out yet, on its own page and as its request reads;
 * %NULL when nothing is to be said.  Transfer full. */
static gchar *
looks_book_words(
	AxisPortalLooksBy  by,
	const gchar       *from,
	gboolean           of_request
){
	g_autofree gchar *expected = by == AXIS_PORTAL_LOOKS_RELEASE ? expected_words(from) : NULL;

	if (expected == NULL)
		return of_request ? looks_request_words(by, from) : looks_words(by, from);
	return of_request ? g_strdup_printf("Axis looks for it when it is out, expected %s.", expected) :
		g_strdup_printf("Not out yet. It is expected %s, and Axis looks for it from then on.", expected);
}

static void
form_begin(
	GString               *out,
	const AxisPortalFrame *frame,
	const AxisPortalTitleInfo *title
){
	g_string_append_printf(out, "<form class=\"ask\" method=\"post\" action=\"/title/%" G_GINT64_FORMAT "/request\">",
		title->id);
	hidden(out, AXIS_PORTAL_CSRF_FIELD, frame != NULL ? frame->csrf : NULL);
	g_string_append_printf(out, "<input type=\"hidden\" name=\"kind\" value=\"%s\">", kind_word(title->kind));
}

gchar *
axis_portal_view_title(
	const AxisPortalFrame *frame,
	const AxisPortalTitleInfo *title,
	const AxisPortalAsked *asked
){
	GString *out = g_string_new(NULL);
	gboolean book = title->kind == AXIS_PORTAL_KIND_IS_BOOK;
	gboolean allowed = frame != NULL && frame->who != NULL && quota_for(frame->who, title->kind)->limit > 0;
	guint askable = 0;
	guint i;

	page_begin(out, title->name, frame);
	if (asked != NULL)
		asked_notice(out, asked);
	g_string_append(out, "<article class=\"title\">");
	if (title->has_poster) {
		g_string_append_printf(out, "<img class=\"poster\" src=\"/art/%" G_GINT64_FORMAT "\" width=\"154\" "
			"height=\"231\" alt=\"", title->id);
		axis_portal_view_escape(out, title->name);
		g_string_append(out, "\">");
	}
	g_string_append(out, "<div class=\"about\">");
	element(out, "h1", NULL, title->name);
	if (title->subtitle != NULL && title->subtitle[0] != '\0')
		element(out, "p", "subtitle", title->subtitle);
	if (title->authors != NULL && title->authors[0] != '\0') {
		g_string_append(out, "<p class=\"by\">By ");
		axis_portal_view_escape(out, title->authors);
		g_string_append(out, "</p>");
	}
	g_string_append(out, "<p class=\"facts\">");
	g_string_append(out, kind_label(title->kind));
	if (title->year > 0)
		g_string_append_printf(out, ", %d", title->year);
	g_string_append(out, " ");
	element(out, "span", title_state_class(title->state), title_state_label(title->state));
	if (title->asked_by != NULL) {
		g_string_append(out, " <span class=\"asked\">Asked by ");
		axis_portal_view_escape(out, title->asked_by);
		g_string_append(out, "</span>");
	}
	g_string_append(out, "</p>");
	if (title->series != NULL && title->series[0] != '\0')
		element(out, "p", "facts", title->series);
	if (holds_label(title->holds) != NULL)
		element(out, "p", "holds", holds_label(title->holds));
	element(out, "p", "overview", title->overview);

	if (title->kind != AXIS_PORTAL_KIND_IS_SERIES) {
		g_autofree gchar *looks = book ? looks_book_words(title->looks_by, title->looks_from, FALSE) :
			looks_words(title->looks_by, title->looks_from);

		/* Said before anyone asks: when Axis would look for it. */
		if (looks != NULL)
			element(out, "p", "looks", looks);
		if (!allowed) {
			element(out, "p", "left", book ? "You cannot ask for books." : "You cannot ask for movies.");
		} else if (can_ask(title->state) || can_follow(title->state)) {
			form_begin(out, frame, title);
			g_string_append_printf(out, "<button type=\"submit\">%s</button></form>", !can_ask(title->state) ?
				"Follow this request" : book ? "Request this book" : "Request this movie");
			left_words(out, frame, title->kind);
		}
		g_string_append(out, "</div></article>");
		return page_end(out);
	}

	for (i = 0; title->seasons != NULL && i < title->seasons->len; i++) {
		if (can_ask(g_array_index(title->seasons, AxisPortalSeasonInfo, i).state))
			askable++;
	}
	if (!allowed) {
		element(out, "p", "left", "You cannot ask for series.");
	} else if (askable > 0 || ((title->seasons == NULL || title->seasons->len == 0) && can_ask(title->state))) {
		form_begin(out, frame, title);
		g_string_append(out, "<fieldset><legend>Which seasons?</legend>"
			"<label><input type=\"radio\" name=\"what\" value=\"all\" checked> The whole series</label>"
			"<label><input type=\"radio\" name=\"what\" value=\"first\"> The first season</label>"
			"<label><input type=\"radio\" name=\"what\" value=\"latest\"> The latest season</label>");
		if (askable > 0)
			g_string_append(out, "<label><input type=\"radio\" name=\"what\" value=\"picked\"> The seasons ticked "
				"below</label>");
		g_string_append(out, "</fieldset>");
	}
	if (title->seasons != NULL && title->seasons->len > 0) {
		g_string_append(out, "<table class=\"seasons\"><thead><tr><th>Season</th><th>Episodes aired</th>"
			"<th>State</th><th>Ask</th></tr></thead><tbody>");
		for (i = 0; i < title->seasons->len; i++) {
			const AxisPortalSeasonInfo *season = &g_array_index(title->seasons, AxisPortalSeasonInfo, i);

			g_string_append(out, "<tr><td>");
			season_name(out, season->number);
			g_string_append_printf(out, "</td><td>%d of %d</td><td>", season->aired, season->episodes);
			element(out, "span", title_state_class(season->state), title_state_label(season->state));
			g_string_append(out, "</td><td>");
			/* Only a season that can be requested has a box. */
			if (allowed && can_ask(season->state)) {
				g_string_append_printf(out, "<label><input type=\"checkbox\" name=\"season\" value=\"%d\"> ",
					season->number);
				season_name(out, season->number);
				g_string_append(out, "</label>");
			}
			g_string_append(out, "</td></tr>");
		}
		g_string_append(out, "</tbody></table>");
	}
	if (allowed && (askable > 0 || ((title->seasons == NULL || title->seasons->len == 0) && can_ask(title->state)))) {
		g_string_append(out, "<button type=\"submit\">Request</button></form>");
		left_words(out, frame, title->kind);
	}
	g_string_append(out, "</div></article>");
	return page_end(out);
}

gchar *
axis_portal_view_requests(
	const AxisPortalFrame    *frame,
	const AxisPortalRequests *requests,
	const gchar              *notice
){
	GString *out = g_string_new(NULL);
	guint i;

	page_begin(out, "My requests", frame);
	g_string_append(out, "<h1>My requests</h1>");
	if (notice != NULL)
		element(out, "p", "notice", notice);
	if (requests->requests->len == 0) {
		element(out, "p", "notice", requests->page > 1 ? "There are no more requests." :
			"You have asked for nothing yet. Browse or search for a title, then ask for it on its page.");
	} else {
		g_string_append(out, "<table class=\"requests\"><thead><tr><th>Title</th><th>What</th><th>State</th>"
			"<th>Asked</th><th></th></tr></thead><tbody>");
	}
	for (i = 0; i < requests->requests->len; i++) {
		const AxisPortalRequestInfo *request = g_ptr_array_index(requests->requests, i);
		g_autofree gchar *day = day_words(request->asked_at);

		g_string_append_printf(out, "<tr><td><a href=\"/title/%" G_GINT64_FORMAT "\">", request->title);
		axis_portal_view_escape(out, request->name);
		g_string_append(out, "</a>");
		if (request->year > 0)
			g_string_append_printf(out, " (%d)", request->year);
		if (request->authors != NULL && request->authors[0] != '\0') {
			g_string_append_c(out, ' ');
			element(out, "span", "by", request->authors);
		}
		g_string_append(out, "</td><td>");
		if (request->kind == AXIS_PORTAL_KIND_IS_SERIES && request->seasons->len > 0) {
			g_string_append(out, "TV, ");
			season_list(out, request->seasons);
		} else {
			g_string_append(out, kind_label(request->kind));
		}
		if (!request->made)
			g_string_append(out, " <span class=\"followed\">(you follow this request)</span>");
		g_string_append(out, "</td><td>");
		element(out, "span", request_state_class(request->state), request_state_label(request->state));
		if (request->counts && request->of > 0)
			g_string_append_printf(out, " <span class=\"have\">%u of %u episodes</span>", request->have, request->of);
		if (request->state == AXIS_PORTAL_REQUEST_FAILED && request->cause != AXIS_PORTAL_CAUSE_NONE) {
			g_string_append_c(out, ' ');
			element(out, "span", "cause", axis_portal_view_cause_words(request->cause));
		}
		if (request->state == AXIS_PORTAL_REQUEST_APPROVED) {
			g_autofree gchar *looks = request->kind == AXIS_PORTAL_KIND_IS_BOOK ?
				looks_book_words(request->looks_by, request->looks_from, TRUE) :
				looks_request_words(request->looks_by, request->looks_from);

			if (looks != NULL) {
				g_string_append_c(out, ' ');
				element(out, "span", "looks", looks);
			}
		}
		if (request->state == AXIS_PORTAL_REQUEST_DECLINED && request->reason != NULL) {
			g_string_append(out, " <span class=\"reason\">The administrator wrote: ");
			axis_portal_view_escape(out, request->reason);
			g_string_append(out, "</span>");
		}
		g_string_append(out, "</td><td>");
		axis_portal_view_escape(out, day);
		g_string_append(out, "</td><td>");
		/* Only who made a request can withdraw it, and only while it waits. */
		if (request->made && request->state == AXIS_PORTAL_REQUEST_WAITING) {
			g_string_append(out, "<form method=\"post\" action=\"/requests/");
			axis_portal_view_escape(out, request->id);
			g_string_append(out, "/withdraw\">");
			hidden(out, AXIS_PORTAL_CSRF_FIELD, frame != NULL ? frame->csrf : NULL);
			g_string_append(out, "<button type=\"submit\">Withdraw</button></form>");
		}
		g_string_append(out, "</td></tr>");
	}
	if (requests->requests->len > 0)
		g_string_append(out, "</tbody></table>");
	g_string_append(out, "<nav class=\"pages\">");
	if (requests->page > 1)
		g_string_append_printf(out, "<a href=\"/requests?page=%u\">Later</a>", requests->page - 1);
	if (requests->more && requests->page < AXIS_PORTAL_MAX_PAGE)
		g_string_append_printf(out, "<a href=\"/requests?page=%u\">Earlier</a>", requests->page + 1);
	g_string_append(out, "</nav>");
	return page_end(out);
}

/* ── The stylesheet ─────────────────────────────────────────────── */

const gchar *
axis_portal_view_style(void)
{
	/* Dark by default; light when the browser asks for it.  Styles only: the
	 * content security policy allows no script, no font and no picture from
	 * elsewhere.  On a narrow screen the header is three rows: the name and
	 * the account, the search, the two pages. */
	return
		":root{--bg:#0d1016;--panel:#161b23;--raised:#1e2530;--line:#2a323e;--text:#e9edf3;--dim:#95a1b2;--li"
		"nk:#9db4ff;--a1:#6d8dff;--a2:#b07cff;--on:#fff;--good:#1f5a3a;--goodt:#b9f0cf;--busy:#5c4a12;--busyt"
		":#f6e2a0;--bad:#6b262d;--badt:#ffc9cd;--a3:#ff5d6c;--m1:#7a0f14;--m2:#b0161c;--m3:#dc2a2a;--m4:#ff4d"
		"4d;--markglow:rgba(227,0,0,.45);--tint1:rgba(109,141,255,.20);--tint2:rgba(176,124,255,.16);--glow:r"
		"gba(109,141,255,.16);--shade:rgba(0,0,0,.45)}\n"
		"@media (prefers-color-scheme: light){:root{--bg:#f4f6fa;--panel:#fff;--raised:#eef1f6;--line:#d6dbe4"
		";--text:#181c22;--dim:#5a6575;--link:#2f55c8;--a1:#3f63e0;--a2:#8a4fe0;--good:#c8efd6;--goodt:#124a2"
		"a;--busy:#f6e7b0;--busyt:#574300;--bad:#f8cdd0;--badt:#6b1a21;--a3:#d8323f;--m1:#4a0000;--m2:#7d0000"
		";--m3:#b00000;--m4:#e30000;--markglow:rgba(227,0,0,.18);--tint1:rgba(63,99,224,.10);--tint2:rgba(138"
		",79,224,.09);--glow:rgba(63,99,224,.10);--shade:rgba(20,30,50,.18)}}\n"
		"*{box-sizing:border-box}\n"
		"html{-webkit-text-size-adjust:100%}\n"
		"body{margin:0;min-height:100vh;color:var(--text);font:16px/1.5 system-ui,-apple-system,\"Segoe UI\","
		"Roboto,sans-serif;background:var(--bg) radial-gradient(60rem 26rem at 50% -8rem,var(--glow),transpar"
		"ent 70%) no-repeat}\n"
		"a{color:var(--link)}\n"
		":focus-visible{outline:2px solid var(--a1);outline-offset:2px}\n"
		".sr{position:absolute;width:1px;height:1px;overflow:hidden;clip-path:inset(50%);white-space:nowrap}\n"
		".top{position:sticky;top:0;z-index:5;display:grid;grid-template-columns:auto auto minmax(0,1fr) auto"
		";grid-template-areas:\"brand nav find who\";gap:.6rem 1.25rem;align-items:center;padding:.7rem max(1"
		"rem,calc((100% - 72rem)/2 + 1rem));background:var(--panel) linear-gradient(100deg,var(--tint1),trans"
		"parent 45%,var(--tint2));border-bottom:0;box-shadow:0 .25rem 1.2rem var(--shade)}\n"
		".top::after{content:\"\";position:absolute;left:0;right:0;bottom:0;height:2px;background:linear-grad"
		"ient(90deg,var(--a1),var(--a2),var(--a3))}\n"
		".brand{grid-area:brand;display:flex;align-items:center;gap:.6rem;font-weight:800;font-size:1.3rem;le"
		"tter-spacing:-.02em;text-decoration:none;color:var(--text);white-space:nowrap}\n"
		".mark{flex:none;width:2.1rem;height:2.1rem;filter:drop-shadow(0 0 .5rem var(--markglow))}\n"
		".mark .s1{fill:var(--m1)}.mark .s2{fill:var(--m2)}.mark .s3{fill:var(--m3)}.mark .ln{fill:none;strok"
		"e:var(--m4);stroke-width:3.4}\n"
		".top nav{grid-area:nav;display:flex;gap:.35rem}\n"
		".top nav a{padding:.35rem .8rem;border-radius:2rem;text-decoration:none;color:var(--text);font-weigh"
		"t:600}\n"
		".top nav a:hover{background:var(--raised);box-shadow:inset 0 -2px 0 var(--a2)}\n"
		".top form{display:flex;gap:.5rem;align-items:center;margin:0}\n"
		".find{grid-area:find;justify-self:end;width:100%;max-width:28rem}\n"
		".find label{flex:1;display:flex;min-width:0}\n"
		".find input{width:100%;min-width:0;border-radius:2rem;padding:.5rem 1.1rem;background:var(--bg)}\n"
		".who{grid-area:who;display:flex;gap:.6rem;align-items:center;justify-self:end}\n"
		".who .name{color:var(--dim);font-weight:600;max-width:10rem;overflow:hidden;text-overflow:ellipsis;w"
		"hite-space:nowrap}\n"
		".quota{margin:0;padding:.45rem max(1rem,calc((100% - 72rem)/2 + 1rem));color:var(--dim);font-size:.8"
		"5rem;border-bottom:1px solid var(--line)}\n"
		"main{max-width:72rem;margin:0 auto;padding:1.25rem 1rem 3rem}\n"
		"h1{margin:.25rem 0 1rem;font-size:clamp(1.6rem,5vw,2.2rem);line-height:1.15;letter-spacing:-.02em}\n"
		"h2{margin:1.5rem 0 .5rem;font-size:1.2rem}\n"
		"input,select,button{font:inherit;color:inherit;background:var(--bg);border:1px solid var(--line);bor"
		"der-radius:.5rem;padding:.45rem .8rem}\n"
		"input:focus,select:focus{border-color:var(--a1);outline:none;box-shadow:0 0 0 3px var(--glow)}\n"
		"button{background:var(--raised);cursor:pointer;font-weight:600;white-space:nowrap}\n"
		"button:hover{border-color:var(--a1)}\n"
		"a.go{display:inline-block;padding:.55rem 1.1rem;border-radius:999px;font-weight:700;text-decoration:none}\n"
		".find button,.search button,.login button,.ask button,a.go{border:0;color:var(--on);background:linear-gra"
		"dient(90deg,var(--a1),var(--a2));border-radius:2rem;padding:.5rem 1.1rem}\n"
		".find button:hover,.search button:hover,.login button:hover,.ask button:hover{filter:brightness(1.1)"
		"}\n"
		".login{display:grid;gap:.9rem;max-width:24rem;padding:1.25rem;background:var(--panel);border:1px sol"
		"id var(--line);border-radius:.9rem;box-shadow:0 .5rem 1.5rem var(--shade)}\n"
		".login label,.search label{display:grid;gap:.25rem;font-weight:600}\n"
		".search{display:flex;flex-wrap:wrap;gap:.75rem;align-items:end;margin-bottom:1rem}\n"
		".search label{flex:1 1 12rem}\n"
		".notice{background:var(--panel);border:1px solid var(--line);border-left:4px solid var(--a1);border-"
		"radius:.6rem;padding:.7rem .9rem;margin:.75rem 0}\n"
		"div.notice p{margin:.2rem 0}\n"
		".hint,.left,.facts,.asked,.have,.followed,.by,.holds{color:var(--dim)}\n"
		".subtitle{margin:-.6rem 0 .6rem;font-size:1.15rem;font-weight:600}\n"
		"td .by{display:block}\n"
		".hint{font-size:.9rem}\n"
		".tabs{display:flex;flex-wrap:wrap;gap:.5rem;margin:.6rem 0}\n"
		".tabs a{padding:.35rem .95rem;border:1px solid var(--line);border-radius:2rem;text-decoration:none;c"
		"olor:var(--text);background:var(--panel);font-weight:600;font-size:.95rem}\n"
		".tabs a:hover{border-color:var(--a1)}\n"
		".tabs a.here{border-color:transparent;color:var(--on);background:linear-gradient(90deg,var(--a1),var"
		"(--a2))}\n"
		".cards{list-style:none;margin:1.25rem 0;padding:0;display:grid;gap:1rem;grid-template-columns:repeat"
		"(auto-fill,minmax(9.5rem,1fr))}\n"
		".card{display:flex;flex-direction:column;gap:.2rem;overflow:hidden;padding-bottom:.7rem;background:v"
		"ar(--panel);border:1px solid var(--line);border-radius:.8rem;box-shadow:0 .2rem .6rem var(--shade);t"
		"ransition:transform .15s ease,box-shadow .15s ease,border-color .15s ease}\n"
		".card:hover,.card:focus-within{transform:translateY(-3px);border-color:var(--a1);box-shadow:0 .7rem "
		"1.6rem var(--shade)}\n"
		".card a{display:block;text-decoration:none;color:var(--text)}\n"
		".card img,.noposter{display:block;width:100%;height:auto;aspect-ratio:2/3;object-fit:cover;backgroun"
		"d:var(--raised)}\n"
		".noposter{display:grid;place-items:center;color:var(--dim);font-size:.9rem}\n"
		".card .name{display:block;padding:.6rem .7rem 0;font-weight:700;line-height:1.25}\n"
		".card>span{margin:0 .7rem;font-size:.9rem}\n"
		".card>.badge{align-self:flex-start;margin-top:.25rem}\n"
		".badge{display:inline-block;white-space:nowrap;padding:.1rem .6rem;border-radius:2rem;border:1px sol"
		"id var(--line);background:var(--raised);font-size:.8rem;font-weight:600}\n"
		".badge.good{background:var(--good);color:var(--goodt);border-color:transparent}\n"
		".badge.busy{background:var(--busy);color:var(--busyt);border-color:transparent}\n"
		".badge.bad{background:var(--bad);color:var(--badt);border-color:transparent}\n"
		".title{display:flex;flex-wrap:wrap;gap:1.5rem;align-items:flex-start}\n"
		".poster{width:min(14rem,45vw);height:auto;border-radius:.8rem;box-shadow:0 .7rem 1.8rem var(--shade)"
		"}\n"
		".about{flex:1 1 20rem;min-width:0}\n"
		".ask{margin-top:1rem}\n"
		".ask fieldset{display:grid;gap:.3rem;border:1px solid var(--line);border-radius:.6rem;margin:0 0 .75"
		"rem;padding:.6rem .9rem}\n"
		"table{border-collapse:collapse;width:100%;margin:.75rem 0;background:var(--panel);border:1px solid v"
		"ar(--line);border-radius:.6rem;overflow:hidden}\n"
		"th,td{text-align:left;padding:.55rem .7rem;border-bottom:1px solid var(--line);vertical-align:top}\n"
		"th{color:var(--dim);font-size:.8rem;text-transform:uppercase;letter-spacing:.05em;background:var(--r"
		"aised)}\n"
		"tr:last-child td{border-bottom:0}\n"
		"td form{margin:0}\n"
		".cause,.reason,span.looks{display:block;color:var(--dim)}\n"
		".pages{display:flex;gap:.75rem;margin:1.25rem 0}\n"
		".pages a{padding:.4rem 1rem;border:1px solid var(--line);border-radius:2rem;text-decoration:none;bac"
		"kground:var(--panel);font-weight:600}\n"
		"@media (max-width:46rem){.top{position:relative;grid-template-columns:minmax(0,1fr) auto;grid-templa"
		"te-areas:\"brand who\" \"find find\" \"nav nav\"}.find{max-width:none}.top nav a{flex:1;text-align:c"
		"enter;background:var(--raised)}.who button{padding:.3rem .7rem;font-size:.9rem}.cards{gap:.75rem;gri"
		"d-template-columns:repeat(auto-fill,minmax(8.5rem,1fr))}table{font-size:.92rem}th,td{padding:.5rem ."
		"45rem}td button{padding:.3rem .6rem}}\n"
		/* My requests on a phone: each request a block, not a row wider than
		 * the screen with its button out of sight. */
		"@media (max-width:46rem){.requests thead{display:none}.requests tbody,.requests tr,.requests td{display:b"
		"lock}.requests tr{padding:.6rem .7rem;border-bottom:1px solid var(--line)}.requests tr:last-child{border-bo"
		"ttom:0}.requests td{border:0;padding:.12rem 0}.requests td:empty{display:none}.requests td:nth-child(4)::be"
		"fore{content:\"Asked \"}}\n"
		"@media (prefers-reduced-motion:reduce){.card{transition:none}.card:hover,.card:focus-within{transfor"
		"m:none}}\n";
}
