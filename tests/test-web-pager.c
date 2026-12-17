/*
 * test-web-pager.c - the pager under a list: numbered pages with a window,
 * and the cursor form of the same row
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * No server: the nav is built and rendered, and its links and marks are read
 * from the markup.
 */

#include <glib.h>
#include <htmx-glib.h>
#include <string.h>

#include "web/axis-web-titles.h"

static gchar *
href(
	guint    page,
	gpointer data
){
	guint *asked = data;

	if (asked != NULL)
		*asked = MAX(*asked, page);
	return g_strdup_printf("/list?page=%u", page);
}

static gchar *
render(HtmxNode *nav)
{
	g_autoptr(HtmxNode) owned = nav;

	g_assert_nonnull(nav);
	return htmx_element_render(HTMX_ELEMENT(nav));
}

static guint
count_of(
	const gchar *html,
	const gchar *needle
){
	guint n = 0;
	const gchar *at = html;

	while ((at = strstr(at, needle)) != NULL) {
		n++;
		at += strlen(needle);
	}
	return n;
}

/* Whether page @n is written as a link. */
static gboolean
links_to(
	const gchar *html,
	guint        n
){
	g_autofree gchar *needle = g_strdup_printf("href=\"/list?page=%u\"", n);

	return strstr(html, needle) != NULL;
}

static void
test_one_page_has_no_pager(void)
{
	g_assert_null(axis_web_pager_new(1, 1, href, NULL));
	g_assert_null(axis_web_pager_new(1, 0, href, NULL));
	g_assert_null(axis_web_pager_cursor_new(NULL, NULL, NULL));
}

static void
test_first_page(void)
{
	g_autofree gchar *html = render(axis_web_pager_new(1, 22, href, NULL));

	g_assert_true(strstr(html, "<nav") != NULL);
	g_assert_nonnull(strstr(html, "aria-label=\"Pages\""));
	/* First and Previous are there and lead nowhere. */
	g_assert_nonnull(strstr(html, ">First<"));
	g_assert_null(strstr(html, "aria-label=\"First page\""));
	g_assert_null(strstr(html, "aria-label=\"Previous page\""));
	g_assert_nonnull(strstr(html, "aria-label=\"Next page\""));
	g_assert_nonnull(strstr(html, "aria-label=\"Last page\""));
	g_assert_true(links_to(html, 2));
	g_assert_true(links_to(html, 3));
	g_assert_false(links_to(html, 1));
	g_assert_true(links_to(html, 22));
	g_assert_false(links_to(html, 23));
	g_assert_nonnull(strstr(html, "Page 1 of 22"));
	g_assert_cmpuint(count_of(html, "aria-current=\"page\""), ==, 1);
}

static void
test_middle_page_window(void)
{
	g_autofree gchar *html = render(axis_web_pager_new(6, 22, href, NULL));
	guint n;

	/* 1 ... 4 5 [6] 7 8 ... 22 */
	g_assert_true(links_to(html, 1));
	g_assert_false(links_to(html, 2));
	g_assert_false(links_to(html, 3));
	for (n = 4; n <= 8; n++)
		g_assert_true(n == 6 ? !links_to(html, n) : links_to(html, n));
	g_assert_false(links_to(html, 9));
	g_assert_false(links_to(html, 21));
	g_assert_true(links_to(html, 22));
	g_assert_cmpuint(count_of(html, "pager-gap"), ==, 2);
	g_assert_nonnull(strstr(html, "aria-current=\"page\">6<"));
	g_assert_cmpuint(count_of(html, "aria-current=\"page\""), ==, 1);
	g_assert_nonnull(strstr(html, "Page 6 of 22"));
	/* First, Previous, Next and Last all lead somewhere. */
	g_assert_nonnull(strstr(html, "aria-label=\"First page\""));
	g_assert_nonnull(strstr(html, "aria-label=\"Previous page\""));
	g_assert_nonnull(strstr(html, "aria-label=\"Next page\""));
	g_assert_nonnull(strstr(html, "aria-label=\"Last page\""));
	/* The numbers beyond the neighbours are marked for a narrow screen. */
	g_assert_nonnull(strstr(html, "pager-far"));
}

static void
test_a_single_page_left_out_is_written(void)
{
	/* Page 5 of 22: 1 2 3 4 [5] 6 7 ... 22 (no gap for page 2 alone). */
	g_autofree gchar *five = render(axis_web_pager_new(5, 22, href, NULL));
	/* Page 18 of 22: 1 ... 16 17 [18] 19 20 21 22. */
	g_autofree gchar *eighteen = render(axis_web_pager_new(18, 22, href, NULL));

	g_assert_true(links_to(five, 2));
	g_assert_true(links_to(five, 3));
	g_assert_cmpuint(count_of(five, "pager-gap"), ==, 1);
	g_assert_true(links_to(eighteen, 21));
	g_assert_true(links_to(eighteen, 20));
	g_assert_false(links_to(eighteen, 4));
	g_assert_cmpuint(count_of(eighteen, "pager-gap"), ==, 1);
}

static void
test_last_page(void)
{
	g_autofree gchar *html = render(axis_web_pager_new(22, 22, href, NULL));

	g_assert_nonnull(strstr(html, "aria-label=\"First page\""));
	g_assert_nonnull(strstr(html, "aria-label=\"Previous page\""));
	g_assert_null(strstr(html, "aria-label=\"Next page\""));
	g_assert_null(strstr(html, "aria-label=\"Last page\""));
	g_assert_nonnull(strstr(html, ">Next<"));
	g_assert_nonnull(strstr(html, ">Last<"));
	g_assert_true(links_to(html, 21));
	g_assert_false(links_to(html, 22));
	g_assert_false(links_to(html, 23));
	g_assert_nonnull(strstr(html, "Page 22 of 22"));
}

static void
test_two_pages(void)
{
	g_autofree gchar *one = render(axis_web_pager_new(1, 2, href, NULL));
	g_autofree gchar *two = render(axis_web_pager_new(2, 2, href, NULL));

	g_assert_false(links_to(one, 1));
	g_assert_true(links_to(one, 2));
	g_assert_cmpuint(count_of(one, "pager-gap"), ==, 0);
	g_assert_true(links_to(two, 1));
	g_assert_false(links_to(two, 2));
	g_assert_nonnull(strstr(two, "Page 2 of 2"));
}

static void
test_five_hundred_pages(void)
{
	guint asked = 0;
	g_autofree gchar *html = render(axis_web_pager_new(250, 500, href, &asked));

	g_assert_true(links_to(html, 1));
	g_assert_true(links_to(html, 500));
	g_assert_true(links_to(html, 248));
	g_assert_true(links_to(html, 252));
	g_assert_false(links_to(html, 247));
	g_assert_false(links_to(html, 253));
	g_assert_cmpuint(asked, ==, 500);
	/* However many pages, the row is a few items. */
	g_assert_cmpuint(count_of(html, "pager-item"), <=, 14);
	g_assert_nonnull(strstr(html, "Page 250 of 500"));
}

static void
test_page_past_the_end(void)
{
	guint asked = 0;
	g_autofree gchar *html = render(axis_web_pager_new(30, 22, href, &asked));

	/* No link past the end, and none marked as the current page. */
	g_assert_cmpuint(asked, ==, 22);
	g_assert_null(strstr(html, "aria-current"));
	g_assert_null(strstr(html, "aria-label=\"Next page\""));
	g_assert_null(strstr(html, "aria-label=\"Last page\""));
	g_assert_true(links_to(html, 22));
	g_assert_nonnull(strstr(html, "aria-label=\"Previous page\""));
	g_assert_nonnull(strstr(html, "Page 22 of 22"));
}

static void
test_every_link_is_a_plain_link(void)
{
	g_autofree gchar *html = render(axis_web_pager_new(6, 22, href, NULL));

	g_assert_null(strstr(html, "hx-"));
	g_assert_null(strstr(html, "onclick"));
	g_assert_null(strstr(html, "style="));
}

static void
test_cursor_pager(void)
{
	g_autofree gchar *first_page = render(axis_web_pager_cursor_new(NULL, NULL, "/l?after=9"));
	g_autofree gchar *later = render(axis_web_pager_cursor_new("/l", "/l?before=3", "/l?after=9"));
	g_autofree gchar *end = render(axis_web_pager_cursor_new("/l", NULL, NULL));

	/* No numbers, no Last, no "Page N of M". */
	g_assert_null(strstr(later, "Last"));
	g_assert_null(strstr(later, "Page "));
	g_assert_null(strstr(later, "aria-current"));
	g_assert_nonnull(strstr(later, "href=\"/l?after=9\""));
	g_assert_nonnull(strstr(later, "href=\"/l?before=3\""));
	g_assert_nonnull(strstr(later, "aria-label=\"First page\""));
	g_assert_null(strstr(first_page, "aria-label=\"First page\""));
	g_assert_null(strstr(first_page, "aria-label=\"Previous page\""));
	g_assert_nonnull(strstr(first_page, "aria-label=\"Next page\""));
	g_assert_null(strstr(end, "aria-label=\"Next page\""));
	g_assert_nonnull(strstr(end, ">Next<"));
}

int
main(
	int    argc,
	char **argv
){
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/web/pager/one-page", test_one_page_has_no_pager);
	g_test_add_func("/web/pager/first-page", test_first_page);
	g_test_add_func("/web/pager/middle-page", test_middle_page_window);
	g_test_add_func("/web/pager/single-page-left-out", test_a_single_page_left_out_is_written);
	g_test_add_func("/web/pager/last-page", test_last_page);
	g_test_add_func("/web/pager/two-pages", test_two_pages);
	g_test_add_func("/web/pager/five-hundred-pages", test_five_hundred_pages);
	g_test_add_func("/web/pager/past-the-end", test_page_past_the_end);
	g_test_add_func("/web/pager/plain-links", test_every_link_is_a_plain_link);
	g_test_add_func("/web/pager/cursor", test_cursor_pager);
	return g_test_run();
}
