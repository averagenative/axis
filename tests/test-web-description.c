/*
 * test-web-description.c - a provider's long description on a page
 * (axis-web-description.h): its marks of emphasis, the fold of a long one,
 * and a subtitle that the heading already holds
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios of web-shell, "A book's description is the first part of
 * its card":
 *   Marks of emphasis; A hostile description; A long description;
 *   A subtitle in the heading
 */

#include <glib.h>
#include <htmx-glib.h>
#include <string.h>

#include "web/axis-web-description.h"

static gchar *
rendered(HtmxNode *node)
{
	gchar *html = htmx_element_render(HTMX_ELEMENT(node));

	g_object_unref(node);
	return html;
}

/* @text as the inside of a <p>, without the spans that a text run beside an
 * element is drawn in. */
static gchar *
marked(const gchar *text)
{
	HtmxP *p = htmx_p_new();
	g_autofree gchar *html = NULL;
	g_auto(GStrv) opened = NULL;
	g_autofree gchar *joined = NULL;
	g_auto(GStrv) closed = NULL;
	g_autofree gchar *plain = NULL;

	axis_web_description_add_text(HTMX_NODE(p), text);
	html = rendered(HTMX_NODE(p));
	opened = g_strsplit(html, "<span>", -1);
	joined = g_strjoinv("", opened);
	closed = g_strsplit(joined, "</span>", -1);
	plain = g_strjoinv("", closed);
	g_assert_true(g_str_has_prefix(plain, "<p>"));
	g_assert_true(g_str_has_suffix(plain, "</p>"));
	return g_strndup(plain + 3, strlen(plain) - 7);
}

static void
test_marks(void)
{
	static const struct {
		const gchar *text;
		const gchar *html;
	} cases[] = {
		{ "Plain words.", "Plain words." },
		{ "**A ledger.** The rest.", "<strong>A ledger.</strong> The rest." },
		{ "__A ledger.__ The rest.", "<strong>A ledger.</strong> The rest." },
		{ "An *old* and _odd_ tale", "An <em>old</em> and <em>odd</em> tale" },
		{ "***Both*** here", "<strong><em>Both</em></strong> here" },
		{ "**Bold with *one* word**", "<strong>Bold with <em>one</em> word</strong>" },
		{ "_Of **two** kinds_", "<em>Of <strong>two</strong> kinds</em>" },
		/* No mark: alone, unbalanced, beside spaces, within a word. */
		{ "**Never closed", "**Never closed" },
		{ "Never opened**", "Never opened**" },
		{ "**Not the same*", "**Not the same*" },
		{ "2 * 3 * 4", "2 * 3 * 4" },
		{ "a snake_case_name", "a snake_case_name" },
		{ "* * *", "* * *" },
		{ "****", "****" },
		{ "****four****", "****four****" },
		/* Crossed: the first pair wins, the other is printed. */
		{ "**one _two** three_", "<strong>one _two</strong> three_" },
		/* Nothing else of Markdown. */
		{ "# No heading [no link](/x) `no code`", "# No heading [no link](/x) `no code`" },
		/* Letters of more than one byte beside the marks. */
		{ "\xc3\xa9*\xc3\xa9*\xc3\xa9", "\xc3\xa9<em>\xc3\xa9</em>\xc3\xa9" },
		{ "", "" },
	};
	gsize i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *html = marked(cases[i].text);

		g_test_message("%s", cases[i].text);
		g_assert_cmpstr(html, ==, cases[i].html);
	}
}

/* Tags and entities are text, inside a mark too; deep nesting, a very long
 * run of marks and bytes that are no UTF-8 end in time and do no harm. */
static void
test_hostile(void)
{
	g_autofree gchar *tags = marked("<script>alert(1)</script> **<b onclick=\"x\">&amp;</b>**");
	g_autofree gchar *run = g_strnfill(100000, '*');
	g_autofree gchar *ran = marked(run);
	g_autoptr(GString) many = g_string_new(NULL);
	g_autoptr(GString) nested = g_string_new(NULL);
	g_autofree gchar *many_html = NULL;
	g_autofree gchar *nested_html = NULL;
	g_autofree gchar *broken = NULL;
	guint i;

	g_assert_null(strstr(tags, "<script"));
	g_assert_null(strstr(tags, "<b "));
	g_assert_nonnull(strstr(tags, "&lt;script&gt;alert(1)&lt;/script&gt;"));
	g_assert_nonnull(strstr(tags, "<strong>&lt;b onclick="));
	g_assert_nonnull(strstr(tags, "&amp;amp;&lt;/b&gt;</strong>"));
	g_assert_cmpstr(ran, ==, run);

	/* As many openers as a stored description can hold, none closed. */
	for (i = 0; i < 1300; i++)
		g_string_append(many, " *a");
	many_html = marked(many->str);
	g_assert_cmpstr(many_html, ==, many->str);

	/* Marks in marks: four deep, and the rest as it is. */
	for (i = 0; i < 500; i++)
		g_string_append(nested, i % 2 == 0 ? "*a " : "**b ");
	for (i = 500; i > 0; i--)
		g_string_append(nested, i % 2 == 0 ? " b**" : " a*");
	nested_html = marked(nested->str);
	g_assert_cmpuint(strlen(nested_html), <, strlen(nested->str) + 200);

	broken = marked("*a\xff*");
	g_assert_true(g_utf8_validate(broken, -1, NULL));
}

static void
test_fold(void)
{
	g_autofree gchar *length = g_strnfill(AXIS_WEB_DESCRIPTION_FOLD_CHARS, 'a');
	g_autofree gchar *longer = g_strconcat(length, " **end**", NULL);
	g_autofree gchar *brief = rendered(axis_web_description_new(length));
	g_autofree gchar *folded = rendered(axis_web_description_new(longer));
	const gchar *control = strstr(folded, "<details class=\"description-fold\">");
	const gchar *text = strstr(folded, "<p class=\"description-text\">");

	g_assert_null(strstr(brief, "<details"));
	g_assert_nonnull(strstr(brief, "<p class=\"description-text\">"));
	/* The control is before the text, closed, and the text is all there. */
	g_assert_nonnull(control);
	g_assert_nonnull(text);
	g_assert_true(control < text);
	g_assert_nonnull(strstr(control, "Show all"));
	g_assert_nonnull(strstr(control, "Show less"));
	g_assert_nonnull(strstr(text, length));
	g_assert_nonnull(strstr(text, "<strong>end</strong>"));
}

static void
test_heading(void)
{
	g_assert_true(axis_web_description_heading_has("The Saltmere Ledger: A Novel", "A Novel"));
	g_assert_true(axis_web_description_heading_has("The Saltmere Ledger (a novel)", "A NOVEL."));
	g_assert_true(axis_web_description_heading_has("A Novel", "A Novel"));
	g_assert_false(axis_web_description_heading_has("The Saltmere Ledger", "A Novel"));
	/* Not at the end, and not a whole word of it. */
	g_assert_false(axis_web_description_heading_has("A Novel: The Saltmere Ledger", "A Novel"));
	g_assert_false(axis_web_description_heading_has("The Bookends", "ends"));
	g_assert_false(axis_web_description_heading_has("The Saltmere Ledger", "..."));
	g_assert_false(axis_web_description_heading_has("The Saltmere Ledger", NULL));
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/web/description/marks", test_marks);
	g_test_add_func("/web/description/hostile", test_hostile);
	g_test_add_func("/web/description/fold", test_fold);
	g_test_add_func("/web/description/heading", test_heading);
	return g_test_run();
}
