/*
 * test-web-actions.c - a row of actions (axis-web-action-row.h) and the check
 * of the rule that every web test runs on the pages it fetches
 * (axis-test-actions.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios of web-shell, "A row of actions has one look and one
 * order":
 *   Notices (a link that opens a form is drawn as the buttons beside it;
 *     the destructive action is last, in the warning colour, apart)
 *   A list of releases (one main button at most in a card)
 * and the check itself: each break of the rule is found, and a row that
 * keeps it passes.
 */

#include <glib.h>
#include <htmx-glib.h>
#include <string.h>

#include "axis-test-actions.h"
#include "web/axis-web-action-row.h"

static gchar *
render(HtmxNode *node)
{
	gchar *html = htmx_element_render(HTMX_ELEMENT(node));

	g_object_unref(node);
	return html;
}

/* Where @needle starts in @html; fails when it is not there. */
static const gchar *
at(
	const gchar *html,
	const gchar *needle
){
	const gchar *found = strstr(html, needle);

	if (found == NULL)
		g_error("expected to find '%s' in:\n%s", needle, html);
	return found;
}

/*
 * The row keeps the order given, puts a dangerous action last whenever it
 * was added, marks the first dangerous one apart, and draws a link as a
 * button of its kind.
 */
static void
test_row_order(void)
{
	AxisWebActionRow *row = axis_web_action_row_new(NULL);
	g_autofree gchar *html = NULL;
	const gchar *change;
	const gchar *test;
	const gchar *off;
	const gchar *remove;

	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, "/admin/notices/1", "Change");
	/* Added before the others, it still comes last. */
	axis_web_action_row_link(row, AXIS_WEB_ACTION_DANGER, "/admin/notices/1/remove", "Remove");
	axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, "/admin/notices/1/test", "Send a test");
	axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, "/admin/notices/1/off", "Switch off");
	g_assert_false(axis_web_action_row_is_empty(row));
	html = render(axis_web_action_row_end(row));

	g_assert_true(g_str_has_prefix(html, "<div class=\"actions\">"));
	change = at(html, "<a class=\"button\" href=\"/admin/notices/1\">Change</a>");
	test = at(html, "action=\"/admin/notices/1/test\"");
	off = at(html, ">Switch off</button>");
	remove = at(html, "<a class=\"button button-danger actions-apart\" href=\"/admin/notices/1/remove\">Remove</a>");
	g_assert_true(change < test);
	g_assert_true(test < off);
	g_assert_true(off < remove);
	/* A post is a form with its own button. */
	at(html, "<form class=\"inline-form\" action=\"/admin/notices/1/test\" method=\"post\"><button type=\"submit\">"
		"Send a test</button></form>");
	g_assert_null(axis_test_actions_find(html));
}

/* The three looks, the small box, and a row of one dangerous action, which
 * stands apart from nothing. */
static void
test_row_looks(void)
{
	AxisWebActionRow *row = axis_web_action_row_new(NULL);
	g_autofree gchar *html = NULL;
	g_autofree gchar *alone = NULL;
	g_autofree gchar *link = NULL;

	axis_web_action_row_set_small(row);
	axis_web_action_row_post(row, AXIS_WEB_ACTION_MAIN, "/films/1/search", "Search for this movie");
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, "/films/1/links", "Files and links");
	html = render(axis_web_action_row_end(row));
	at(html, "<button class=\"button-primary button-small\" type=\"submit\">Search for this movie</button>");
	at(html, "<a class=\"button button-small\" href=\"/films/1/links\">Files and links</a>");

	row = axis_web_action_row_new(NULL);
	axis_web_action_row_link(row, AXIS_WEB_ACTION_DANGER, "/storage/roots/1/remove", "Remove");
	alone = render(axis_web_action_row_end(row));
	at(alone, "<a class=\"button button-danger\" href=\"/storage/roots/1/remove\">Remove</a>");
	g_assert_null(strstr(alone, "actions-apart"));

	g_assert_cmpstr(axis_web_action_class(AXIS_WEB_ACTION_MAIN), ==, "button-primary");
	g_assert_cmpstr(axis_web_action_class(AXIS_WEB_ACTION_DANGER), ==, "button-danger");
	g_assert_null(axis_web_action_class(AXIS_WEB_ACTION_PLAIN));
	link = render(axis_web_action_link_new(AXIS_WEB_ACTION_MAIN, "/workers/attach", "Attach a worker"));
	g_assert_cmpstr(link, ==, "<a class=\"button button-primary\" href=\"/workers/attach\">Attach a worker</a>");

	/* A row not wanted after all is freed with what it held. */
	row = axis_web_action_row_new(NULL);
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, "/a", "A");
	axis_web_action_row_free(row);
	row = axis_web_action_row_new(NULL);
	g_assert_true(axis_web_action_row_is_empty(row));
	axis_web_action_row_free(row);
}

/* Each break of the rule is found, named by its row. */
static void
test_check_finds(void)
{
	static const struct
	{
		const gchar *html;
		const gchar *found;
	} cases[] = {
		/* The page the owner sent: two links among two buttons. */
		{ "<div class=\"actions\"><a href=\"/c\">Change</a><form><button>Send a test</button></form>"
		  "<form><button>Switch off</button></form><a href=\"/r\">Remove</a></div>",
		  "a bare link among buttons: <div class=\"actions\"> [Change (link, bare) | Send a test (button) | "
		  "Switch off (button) | Remove (link, bare)]" },
		{ "<div class=\"actions\"><a class=\"button button-danger\" href=\"/r\">Remove</a>"
		  "<a class=\"button\" href=\"/c\">Change</a></div>",
		  "an action after the dangerous one" },
		{ "<table><tr><td class=\"col-actions\"><a href=\"/d\">Delete</a></td></tr></table>",
		  "a destructive action without the danger class: <td class=\"col-actions\"> [Delete (link, bare)]" },
		{ "<div class=\"film-actions\"><details class=\"film-confirm\"><summary>Give up on this download</summary>"
		  "<form><button class=\"button-danger\">Yes, give up</button></form></details>"
		  "<a class=\"button\" href=\"/l\">Files and links</a></div>",
		  "an action after the dangerous one" },
		{ "<section class=\"card\"><h2>Releases</h2><button class=\"button-primary\">Grab</button>"
		  "<button class=\"button-primary\">Grab</button></section>",
		  "2 main buttons in one card <section class=\"card\"> [Grab | Grab]" },
		{ "<section class=\"card\"><button class=\"button-primary\">Save</button><div class=\"quick-add\">"
		  "<button class=\"button-primary\">Add</button></div></section>",
		  "2 main buttons in one card" },
		/* The movie's page the owner sent: the way to its settings beside
		 * the mark, and, in the row, after another action. */
		{ "<div class=\"film-state-line\"><span class=\"film-mark\">Downloading</span>"
		  "<p class=\"film-state-profile\">Quality profile: Balanced, monitored</p>"
		  "<a href=\"#settings\">Settings for this movie</a></div>",
		  "a link to #settings in a title's state line" },
		{ "<div class=\"series-profile-line\"><span>Quality profile: Balanced. </span>"
		  "<a href=\"#settings\">Change the quality profile</a></div>",
		  "a link to #settings in a title's state line" },
		{ "<div class=\"actions film-actions\"><a class=\"button\" href=\"/l\">Files and links</a>"
		  "<a class=\"button\" href=\"#settings\">Change settings</a></div>",
		  "the edit action (the link to #settings) is not first: <div class=\"actions film-actions\"> "
		  "[Files and links (link) | Change settings (link)]" },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *found = axis_test_actions_find(cases[i].html);

		if (found == NULL || strstr(found, cases[i].found) == NULL)
			g_error("case %u: expected '%s', found '%s'", i, cases[i].found, found != NULL ? found : "(nothing)");
	}
}

/* What keeps the rule passes. */
static void
test_check_passes(void)
{
	static const gchar *const pages[] = {
		/* Links only: navigation, or a row with no button. */
		"<div class=\"film-actions\"><a href=\"/p?page=1\">First</a><a href=\"/p?page=2\">Next</a></div>",
		/* A disclosure that confirms, last and dangerous. */
		"<div class=\"film-actions\"><a class=\"button\" href=\"/l\">Files and links</a>"
		"<details class=\"film-confirm film-confirm-danger\"><summary>Give up on this download</summary>"
		"<form><button class=\"button-danger\">Yes, give up on this download</button></form></details></div>",
		/* The area of a title's page is not a row: a link in its text stands
		 * beside its rows. */
		"<div class=\"title-actions\"><p>Wanted <a href=\"#settings\">Settings for this movie</a></p>"
		"<div class=\"film-actions\"><button>Manual search</button></div></div>",
		/* A movie's page as the rule has it: the mark and its words, then
		 * the row, what edits first and what removes last. */
		"<div class=\"film-state-line\"><span class=\"film-mark\">Downloading</span>"
		"<p class=\"film-state-profile\">Quality profile: Balanced, monitored</p></div>"
		"<div class=\"actions film-actions\"><a class=\"button button-small\" href=\"#settings\">Change settings</a>"
		"<a class=\"button button-small\" href=\"/l\">Files and links</a>"
		"<a class=\"button button-small button-danger actions-apart\" href=\"/r\">Remove</a></div>",
		/* A title's name in a state line opens its thing: not an action. */
		"<div class=\"film-state-line\"><span class=\"badge\">Linked</span><a href=\"/title/1\">Wren Crossing</a></div>",
		/* A state's mark that is a link is not an action. */
		"<div class=\"card-actions\"><a class=\"mark-link\" href=\"/imports/1\">Needs attention</a>"
		"<button>Request</button></div>",
		/* One main button in each title's card of a list. */
		"<section class=\"card\"><div class=\"title-card\"><button class=\"button-primary\">Add to Movies</button></div>"
		"<div class=\"title-card\"><button class=\"button-primary\">Add to Movies</button></div></section>",
		/* A '>' in an attribute value, and a void element. */
		"<div class=\"actions\" title=\"a > b\"><input type=\"hidden\" name=\"x\" value=\"y\" />"
		"<a class=\"button\" href=\"/k\">Keep it</a><button class=\"button-danger\">Remove, and keep its files</button>"
		"</div>",
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(pages); i++) {
		g_autofree gchar *found = axis_test_actions_find(pages[i]);

		if (found != NULL)
			g_error("page %u: expected nothing, found '%s'", i, found);
	}
}

static void
test_destructive_words(void)
{
	g_assert_true(axis_test_actions_label_is_destructive("Remove"));
	g_assert_true(axis_test_actions_label_is_destructive(" Delete this file"));
	g_assert_true(axis_test_actions_label_is_destructive("Block and delete its files"));
	g_assert_true(axis_test_actions_label_is_destructive("Cancel the run"));
	g_assert_false(axis_test_actions_label_is_destructive("Cancel"));
	g_assert_false(axis_test_actions_label_is_destructive("Removed"));
	g_assert_false(axis_test_actions_label_is_destructive("Switch off"));
	g_assert_false(axis_test_actions_label_is_destructive("Keep it"));
}

gint
main(
	gint   argc,
	gchar *argv[]
){
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/web-actions/row/order", test_row_order);
	g_test_add_func("/web-actions/row/looks", test_row_looks);
	g_test_add_func("/web-actions/check/finds", test_check_finds);
	g_test_add_func("/web-actions/check/passes", test_check_passes);
	g_test_add_func("/web-actions/check/destructive-words", test_destructive_words);

	return g_test_run();
}
