/*
 * axis-test-browse.c - the orders and the letters of the collection pages
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "axis-test-browse.h"

#include <string.h>

#define PAGE 60
#define OTHER AXIS_TEST_BROWSE_OTHER
#define ACCENT AXIS_TEST_BROWSE_ACCENT

void
axis_test_browse_make(
	AxisTestDb  *db,
	const gchar *title_kind,
	const gchar *file_kind,
	gint64       root_id
){
	g_autofree gchar *titles = NULL;
	g_autofree gchar *files = NULL;

	/* (The accounts of the test's sessions, for what is kept for each.) */
	axis_test_db_exec(db, "INSERT INTO app_user (id, username, password_hash, role) OVERRIDING SYSTEM VALUE VALUES"
		" (1, 'root', '$argon2id$made-up', 'admin'), (2, 'viewer', '$argon2id$made-up', 'user')"
		" ON CONFLICT DO NOTHING");
	axis_test_db_exec(db, "CREATE TEMP TABLE browse (n integer PRIMARY KEY, title_id bigint, title text, year integer,"
		" days integer, size bigint, made_by text, file_id bigint, released date)");
	axis_test_db_exec(db, "INSERT INTO browse (n, title, year, days, size, made_by) VALUES"
		" (1, 'The Amber Quay', 2000, 1, 900, 'Zora Example'), (2, '9 Lanterns', 1950, 5, 10, 'Ann Example'),"
		" (3, '" OTHER "', 2020, 9, 9000, '" OTHER "'), (4, '" ACCENT "', 2024, NULL, NULL, 'Bo Sample'),"
		" (5, 'Zinc Orchard', NULL, 30, 300, '9 Lamps')");
	axis_test_db_exec(db, "INSERT INTO browse (n, title, year, days, size, made_by) SELECT 10 + g,"
		" 'Marlow Field ' || lpad(g::text, 2, '0'), 1990, 110 + g, 110 + g, 'Marlow Sample' FROM generate_series(1, 70) g");
	axis_test_db_exec(db, "UPDATE browse SET released = CASE WHEN n > 10 THEN DATE '1990-02-01' + n"
		" ELSE make_date(year, 6, 1) END WHERE n NOT IN (2, 45)");
	titles = g_strdup_printf("WITH t AS (INSERT INTO meta_title (kind, title, year, %s, provider, provider_id) SELECT"
		" '%s', title, year, released, 'fixture', 'browse' || n FROM browse RETURNING id, provider_id)"
		" UPDATE browse SET title_id = t.id FROM t WHERE t.provider_id = 'browse' || browse.n",
		g_str_equal(title_kind, "series") ? "first_air_date" : "release_date", title_kind);
	axis_test_db_exec(db, titles);
	/* (The providers of books and of albums give no genres.) */
	if (g_str_equal(title_kind, "film") || g_str_equal(title_kind, "series"))
		axis_test_db_exec(db, "UPDATE meta_title t SET genres = CASE b.n WHEN 1 THEN ARRAY['Drama', 'Mystery']"
			" WHEN 5 THEN ARRAY['Drama'] WHEN 11 THEN ARRAY['Comedy', 'Drama'] ELSE ARRAY['Comedy'] END"
			" FROM browse b WHERE b.title_id = t.id");
	files = g_strdup_printf("WITH f AS (INSERT INTO library_file (root_id, volume_id, rel_path, kind, size, mtime_sec,"
		" mtime_nsec, ctime_sec, ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads,"
		" first_seen_generation, last_seen_generation, changed_generation) SELECT r.id, r.volume_id, 'browse/' || b.n,"
		" '%s', b.size, 1, 0, 1, 0, 5000000 + b.n, 1, false, false, false, 1, 1, 1 FROM browse b, library_root r"
		" WHERE r.id = %" G_GINT64_FORMAT " AND b.days IS NOT NULL RETURNING id, rel_path)"
		" UPDATE browse SET file_id = f.id FROM f WHERE f.rel_path = 'browse/' || browse.n", file_kind, root_id);
	axis_test_db_exec(db, files);
}

/* The names of a page in the view of rows, in order, added to @names. */
static void
read_names(
	const gchar *body,
	GPtrArray   *names
){
	g_autoptr(GRegex) row = g_regex_new("<a[^>]*title-row-name[^>]*>([^<]*)</a>", 0, 0, NULL);
	g_autoptr(GMatchInfo) match = NULL;

	g_regex_match(row, body, 0, &match);
	while (g_match_info_matches(match)) {
		g_ptr_array_add(names, g_match_info_fetch(match, 1));
		g_match_info_next(match, NULL);
	}
}

static GPtrArray *
names_at(
	AxisTestBrowseGet  get,
	gpointer           data,
	const gchar       *path
){
	GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
	AxisTestReply reply = get(data, FALSE, path);

	g_assert_cmpuint(reply.status, ==, 200);
	read_names(reply.body, names);
	if (names->len == 0)
		g_error("%s names no entry: %s", path, reply.body);
	axis_test_reply_clear(&reply);
	return names;
}

static const gchar *
first_of(const GPtrArray *names)
{
	g_assert_cmpuint(names->len, >, 0);
	return g_ptr_array_index(names, 0);
}

static gboolean
has_name(
	const GPtrArray *names,
	const gchar     *name
){
	return g_ptr_array_find_with_equal_func((GPtrArray *)names, name, g_str_equal, NULL);
}

/* The address of @letter in a page's row of letters, or %NULL for one that
 * cannot be pressed; the row holds every letter once. */
static gchar *
letter_href(
	const gchar *body,
	gchar        letter
){
	const gchar *row = strstr(body, "aria-label=\"Jump to a letter\"");
	g_autofree gchar *nav = NULL;
	g_autofree gchar *link = g_strdup_printf("<a[^>]*href=\"([^\"]*)\"[^>]*>%c</a>", letter);
	g_autofree gchar *inert = g_strdup_printf("<span[^>]*aria-disabled=\"true\"[^>]*>%c</span>", letter);
	g_autoptr(GRegex) regex = g_regex_new(link, 0, 0, NULL);
	g_autoptr(GMatchInfo) match = NULL;
	g_autofree gchar *href = NULL;
	g_auto(GStrv) parts = NULL;

	g_assert_nonnull(row);
	nav = g_strndup(row, (gsize)(strstr(row, "</nav>") - row));
	if (!g_regex_match(regex, nav, 0, &match)) {
		g_assert_true(g_regex_match_simple(inert, nav, 0, 0));
		return NULL;
	}
	g_assert_false(g_regex_match_simple(inert, nav, 0, 0));
	href = g_match_info_fetch(match, 1);
	parts = g_strsplit(href, "&amp;", -1);
	return g_strjoinv("&", parts);
}

/* The letters of @path that can be pressed are those of @letters, and each
 * leads to a page that holds its entry of @firsts. */
static void
check_letters(
	AxisTestBrowseGet    get,
	gpointer             data,
	const gchar         *path,
	const gchar         *letters,
	const gchar *const  *firsts
){
	AxisTestReply reply = get(data, FALSE, path);
	gchar letter;

	g_assert_cmpuint(reply.status, ==, 200);
	for (letter = '#'; letter <= 'Z'; letter = letter == '#' ? 'A' : (gchar)(letter + 1)) {
		g_autofree gchar *href = letter_href(reply.body, letter);
		const gchar *at = strchr(letters, letter);

		if ((href != NULL) != (at != NULL))
			g_error("%s: the letter %c %s", path, letter, href != NULL ? "can be pressed" : "cannot be pressed");
		if (href != NULL) {
			g_autoptr(GPtrArray) names = names_at(get, data, href);

			if (!has_name(names, firsts[at - letters]))
				g_error("%s: the letter %c leads to %s, without %s", path, letter, href, firsts[at - letters]);
		}
	}
	axis_test_reply_clear(&reply);
}

static void
assert_current(
	const gchar *body,
	const gchar *label
){
	g_autofree gchar *pattern = g_strdup_printf("<a[^>]*aria-current=\"true\"[^>]*>%s</a>", label);

	if (!g_regex_match_simple(pattern, body, 0, 0))
		g_error("%s is not the current choice", label);
}

void
axis_test_browse_check(
	AxisTestBrowseGet  get,
	gpointer           data,
	AxisTestDb        *db,
	const gchar       *path,
	const gchar       *tab,
	const gchar       *by
){
	const struct
	{
		const gchar *sort;
		const gchar *first;
		const gchar *last;
	} orders[] = {
		{ "title", "9 Lanterns", OTHER },
		{ "recent", "The Amber Quay", ACCENT },
		{ "released", ACCENT, "Zinc Orchard" },
		{ "oldest", "9 Lanterns", "Zinc Orchard" },
		{ "size", OTHER, ACCENT },
		{ by, "Zinc Orchard", OTHER }
	};
	static const gchar *const by_title[] = { "9 Lanterns", ACCENT, "Marlow Field 01", "The Amber Quay", "Zinc Orchard" };
	static const gchar *const in_tab[] = { "9 Lanterns", "Marlow Field 01", "The Amber Quay", "Zinc Orchard" };
	static const gchar *const by_maker[] = { "Zinc Orchard", "9 Lanterns", ACCENT, "Marlow Field 01", "The Amber Quay" };
	static const gchar *const orchard[] = { "Zinc Orchard" };
	AxisTestReply reply;
	guint i;

	/* By title when nobody chose; a leading article is not passed over, as
	 * the lists never passed over one. */
	{
		g_autoptr(GPtrArray) names = NULL;
		g_autofree gchar *whole = g_strdup_printf("%s?view=overview", path);
		guint article;
		guint filler;

		reply = get(data, FALSE, whole);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_current(reply.body, "Title");
		axis_test_reply_clear(&reply);
		names = names_at(get, data, whole);
		g_assert_cmpuint(names->len, ==, PAGE);
		g_assert_cmpstr(first_of(names), ==, "9 Lanterns");
		{
			g_autofree gchar *second = g_strdup_printf("%s?view=overview&page=2", path);
			g_autoptr(GPtrArray) rest = names_at(get, data, second);

			g_assert_true(g_ptr_array_find_with_equal_func(rest, "The Amber Quay", g_str_equal, &article));
			g_assert_true(g_ptr_array_find_with_equal_func(rest, "Marlow Field 70", g_str_equal, &filler));
			g_assert_cmpuint(article, >, filler);
		}
	}

	/* Each order: every entry once, and the first and the last of them. */
	for (i = 0; i < G_N_ELEMENTS(orders); i++) {
		g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
		g_autoptr(GHashTable) once = g_hash_table_new(g_str_hash, g_str_equal);
		guint page;

		if (orders[i].sort == NULL)
			continue;
		for (page = 1; page <= 2; page++) {
			g_autofree gchar *href = g_strdup_printf("%s?sort=%s&view=overview&page=%u", path, orders[i].sort, page);

			reply = get(data, FALSE, href);
			g_assert_cmpuint(reply.status, ==, 200);
			read_names(reply.body, names);
			axis_test_reply_clear(&reply);
		}
		for (page = 0; page < names->len; page++)
			g_hash_table_add(once, g_ptr_array_index(names, page));
		g_assert_cmpuint(names->len, ==, AXIS_TEST_BROWSE_ALL);
		g_assert_cmpuint(g_hash_table_size(once), ==, AXIS_TEST_BROWSE_ALL);
		g_test_message("%s by %s: %s ... %s", path, orders[i].sort, first_of(names),
			(const gchar *)g_ptr_array_index(names, names->len - 1));
		g_assert_cmpstr(first_of(names), ==, orders[i].first);
		g_assert_cmpstr(g_ptr_array_index(names, names->len - 1), ==, orders[i].last);
		/* By the whole date, not the year alone: of the seventy of one year
		 * the last released comes first, and the one of which only the year
		 * is known counts from its first day. */
		if (g_str_equal(orders[i].sort, "released")) {
			g_assert_cmpstr(g_ptr_array_index(names, 1), ==, OTHER);
			g_assert_cmpstr(g_ptr_array_index(names, 2), ==, "The Amber Quay");
			g_assert_cmpstr(g_ptr_array_index(names, 3), ==, "Marlow Field 70");
			g_assert_cmpstr(g_ptr_array_index(names, 4), ==, "Marlow Field 69");
			g_assert_cmpstr(g_ptr_array_index(names, 71), ==, "Marlow Field 01");
			g_assert_cmpstr(g_ptr_array_index(names, 72), ==, "Marlow Field 35");
			g_assert_cmpstr(g_ptr_array_index(names, 73), ==, "9 Lanterns");
		} else if (g_str_equal(orders[i].sort, "oldest")) {
			g_assert_cmpstr(g_ptr_array_index(names, 1), ==, "Marlow Field 35");
			g_assert_cmpstr(g_ptr_array_index(names, 2), ==, "Marlow Field 01");
			g_assert_cmpstr(g_ptr_array_index(names, 71), ==, "The Amber Quay");
			g_assert_cmpstr(g_ptr_array_index(names, 73), ==, ACCENT);
		}
	}

	/* The letters: in the whole list, in a tab, and with a filter, whose
	 * one entry is on its first page and no longer on the second. */
	{
		g_autofree gchar *all = g_strdup_printf("%s?sort=title&view=overview", path);
		g_autofree gchar *state = g_strdup_printf("%s?state=%s&sort=title&view=overview", path, tab);
		g_autofree gchar *named = g_strdup_printf("%s?q=orchard&sort=title&view=overview", path);
		g_autofree gchar *both = g_strdup_printf("%s?state=%s&q=orchard&sort=title&view=overview", path, tab);
		g_autofree gchar *none = g_strdup_printf("%s?q=nothing+of+the+kind&sort=title&view=overview", path);
		g_autofree gchar *table = g_strdup_printf("%s?sort=title&view=table", path);
		g_autofree gchar *href = NULL;

		check_letters(get, data, all, "#EMTZ", by_title);
		check_letters(get, data, state, "#MTZ", in_tab);
		check_letters(get, data, named, "Z", orchard);
		check_letters(get, data, both, "Z", orchard);
		reply = get(data, FALSE, all);
		href = letter_href(reply.body, 'T');
		g_assert_true(g_str_has_suffix(href, "&page=2"));
		axis_test_reply_clear(&reply);
		/* A table may have more rows a page: the letter's page is its own. */
		reply = get(data, FALSE, table);
		g_free(href);
		href = letter_href(reply.body, 'T');
		g_assert_nonnull(href);
		axis_test_reply_clear(&reply);
		reply = get(data, FALSE, href);
		g_assert_nonnull(strstr(reply.body, "view=table"));
		g_assert_nonnull(strstr(reply.body, ">The Amber Quay<"));
		axis_test_reply_clear(&reply);
		reply = get(data, FALSE, both);
		g_free(href);
		href = letter_href(reply.body, 'Z');
		g_assert_nonnull(strstr(href, tab));
		g_assert_nonnull(strstr(href, "q=orchard"));
		g_assert_null(strstr(href, "page="));
		axis_test_reply_clear(&reply);
		reply = get(data, FALSE, none);
		g_assert_cmpuint(reply.status, ==, 200);
		g_assert_null(strstr(reply.body, "Jump to a letter"));
		axis_test_reply_clear(&reply);
	}
	if (by != NULL) {
		g_autofree gchar *all = g_strdup_printf("%s?sort=%s&view=overview", path, by);

		check_letters(get, data, all, "#ABMZ", by_maker);
	}

	/* The order goes along the tabs, the pages, the views and the filter;
	 * an order that is not by letter has no letters. */
	{
		g_autofree gchar *href = g_strdup_printf("%s?sort=recent&view=overview", path);
		g_autofree gchar *state = g_strdup_printf("href=\"%s?state=%s&amp;sort=recent&amp;view=overview\"", path, tab);
		g_autofree gchar *next = g_strdup_printf("href=\"%s?sort=recent&amp;view=overview&amp;page=2\"", path);
		g_autofree gchar *view = g_strdup_printf("href=\"%s?sort=recent&amp;view=table\"", path);

		reply = get(data, FALSE, href);
		assert_current(reply.body, "Recently added");
		g_assert_nonnull(strstr(reply.body, state));
		g_assert_nonnull(strstr(reply.body, next));
		g_assert_nonnull(strstr(reply.body, view));
		g_assert_true(g_regex_match_simple("<input[^>]*name=\"sort\"[^>]*value=\"recent\"", reply.body, 0, 0));
		g_assert_null(strstr(reply.body, "Jump to a letter"));
		axis_test_reply_clear(&reply);
	}

	/* It is kept for the account, and for no other; an order the page does
	 * not offer is the default, and is not kept. */
	{
		g_autofree gchar *bogus = g_strdup_printf("%s?sort=bogus", path);
		g_autoptr(GPtrArray) kept = names_at(get, data, path);
		g_autoptr(GPtrArray) unknown = names_at(get, data, bogus);
		g_autoptr(GPtrArray) again = names_at(get, data, path);

		g_assert_cmpstr(first_of(kept), ==, "The Amber Quay");
		g_assert_cmpstr(first_of(unknown), ==, "9 Lanterns");
		g_assert_cmpstr(first_of(again), ==, "The Amber Quay");
		reply = get(data, TRUE, path);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_current(reply.body, "Title");
		axis_test_reply_clear(&reply);
	}
	/* The names two orders had in older addresses, and in what an account
	 * chose then. */
	{
		g_autofree gchar *added = g_strdup_printf("%s?sort=added&view=overview", path);
		g_autofree gchar *year = g_strdup_printf("%s?sort=year&view=overview", path);

		reply = get(data, FALSE, added);
		assert_current(reply.body, "Recently added");
		axis_test_reply_clear(&reply);
		reply = get(data, FALSE, year);
		assert_current(reply.body, "Release date");
		axis_test_reply_clear(&reply);
	}
	axis_test_db_exec(db, "UPDATE user_list_view SET sort = 'year' WHERE sort IS NOT NULL");
	reply = get(data, FALSE, path);
	assert_current(reply.body, "Release date");
	axis_test_reply_clear(&reply);
}

/* @path?@query, with the names in the view of rows, lists @wanted: names
 * separated by '|', in order. */
static void
check_filtered(
	AxisTestBrowseGet  get,
	gpointer           data,
	const gchar       *path,
	const gchar       *query,
	const gchar       *wanted
){
	g_autofree gchar *href = g_strdup_printf("%s?view=overview&%s", path, query);
	g_autoptr(GPtrArray) names = names_at(get, data, href);
	g_autofree gchar *found = NULL;

	g_ptr_array_add(names, NULL);
	found = g_strjoinv("|", (gchar **)names->pdata);
	if (!g_str_equal(found, wanted))
		g_error("%s lists %s, not %s", href, found, wanted);
}

/* @path?@query lists nothing, says so with @words and offers one way back. */
static void
check_nothing(
	AxisTestBrowseGet  get,
	gpointer           data,
	const gchar       *path,
	const gchar       *query,
	const gchar       *words
){
	g_autofree gchar *href = g_strdup_printf("%s?view=overview&%s", path, query);
	AxisTestReply reply = get(data, FALSE, href);
	const gchar *clear;

	g_assert_cmpuint(reply.status, ==, 200);
	if (strstr(reply.body, "title-row-name") != NULL || strstr(reply.body, words) == NULL)
		g_error("%s does not say \"%s\": %s", href, words, reply.body);
	clear = strstr(reply.body, ">Clear filters</a>");
	g_assert_nonnull(clear);
	g_assert_null(strstr(clear + 1, ">Clear filters</a>"));
	axis_test_reply_clear(&reply);
}

/* The tab "All" counts @n entries. */
static void
assert_all_count(
	const gchar *body,
	guint        n
){
	g_autofree gchar *pattern = g_strdup_printf(">All</span>\\s*<span[^>]*tab-count[^>]*>%u</span>", n);

	if (!g_regex_match_simple(pattern, body, 0, 0))
		g_error("the tab All does not count %u: %s", n, body);
}

void
axis_test_browse_filter_check(
	AxisTestBrowseGet  get,
	gpointer           data,
	const gchar       *path,
	const gchar       *tab,
	gboolean           genres,
	const gchar       *by
){
	static const gchar *const ignored[] = { "decade=1995", "decade=abc", "decade=-1990", "decade=99990", "decade=" };
	static const gchar *const field[] = { "Marlow Field 01" };
	g_autofree gchar *decade = g_strdup_printf("%s?view=overview&decade=1990&sort=released", path);
	g_autofree gchar *back = g_strdup_printf("href=\"%s?sort=released&amp;view=overview\">Clear filters</a>", path);
	AxisTestReply reply;
	guint i;

	/* A decade, by its order: every control of the page keeps it, and one
	 * link leaves it behind, and nothing else. */
	reply = get(data, FALSE, decade);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_nonnull(strstr(reply.body, "Filtered by the 1990s."));
	/* The tabs count what is left: not the one of 2000. */
	assert_all_count(reply.body, 70);
	g_assert_nonnull(strstr(reply.body, back));
	g_assert_nonnull(strstr(reply.body, "decade=1990&amp;sort=released&amp;view=overview&amp;page=2"));
	g_assert_nonnull(strstr(reply.body, "decade=1990&amp;sort=oldest"));
	g_assert_nonnull(strstr(reply.body, "decade=1990&amp;sort=released&amp;view=table"));
	g_assert_true(g_regex_match_simple("<option[^>]*value=\"1990\"[^>]*selected", reply.body, 0, 0) ||
		g_regex_match_simple("<option[^>]*selected[^>]*value=\"1990\"", reply.body, 0, 0));
	g_assert_nonnull(strstr(reply.body, ">1950s</option>"));
	g_assert_null(strstr(reply.body, ">1960s</option>"));
	g_assert_true((strstr(reply.body, "Any genre") != NULL) == genres);
	{
		g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);

		read_names(reply.body, names);
		g_assert_cmpuint(names->len, ==, PAGE);
		g_assert_cmpstr(first_of(names), ==, "Marlow Field 70");
	}
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *second = g_strdup_printf("%s&page=2", decade);
		g_autoptr(GPtrArray) names = names_at(get, data, second);

		g_assert_cmpuint(names->len, ==, 10);
	}
	/* With the name, the order and the letters. */
	{
		g_autofree gchar *letters = g_strdup_printf("%s?view=overview&sort=title&decade=1990", path);

		check_letters(get, data, letters, "M", field);
	}
	check_filtered(get, data, path, "decade=2000", "The Amber Quay");
	check_filtered(get, data, path, "decade=1990&q=field+07", "Marlow Field 07");
	/* No decade: as if it was not there. */
	for (i = 0; i < G_N_ELEMENTS(ignored); i++) {
		g_autofree gchar *href = g_strdup_printf("%s?view=overview&sort=title&%s", path, ignored[i]);

		reply = get(data, FALSE, href);
		g_assert_cmpuint(reply.status, ==, 200);
		g_assert_nonnull(strstr(reply.body, "9 Lanterns"));
		g_assert_null(strstr(reply.body, "Clear filters"));
		axis_test_reply_clear(&reply);
	}
	check_nothing(get, data, path, "decade=2100", "match: the 2100s.");
	check_nothing(get, data, path, "decade=2000&q=marlow", "match: name &quot;marlow&quot;, the 2000s.");

	if (genres) {
		g_autofree gchar *in_tab = g_strdup_printf("genre=Drama&sort=title&state=%s", tab);
		g_autofree gchar *href = g_strdup_printf("%s?genre=Drama&decade=2000&view=overview", path);

		check_filtered(get, data, path, "genre=Drama&sort=title", "Marlow Field 01|The Amber Quay|Zinc Orchard");
		check_filtered(get, data, path, in_tab, "Marlow Field 01|The Amber Quay|Zinc Orchard");
		check_filtered(get, data, path, "genre=Drama&sort=released", "The Amber Quay|Marlow Field 01|Zinc Orchard");
		check_filtered(get, data, path, "genre=Drama&decade=2000", "The Amber Quay");
		check_nothing(get, data, path, "genre=Nothing+Of+It", "genre Nothing Of It.");
		check_nothing(get, data, path, "genre=%27%20OR%20true--", "Clear filters");
		/* The tabs count what is left, and keep the filters. */
		reply = get(data, FALSE, href);
		g_assert_nonnull(strstr(reply.body, "&amp;genre=Drama&amp;decade=2000"));
		g_assert_nonnull(strstr(reply.body, "Filtered by genre Drama, the 2000s."));
		assert_all_count(reply.body, 1);
		axis_test_reply_clear(&reply);
	} else {
		/* Not offered here: not read. */
		g_autofree gchar *href = g_strdup_printf("%s?genre=Drama", path);

		reply = get(data, FALSE, href);
		g_assert_cmpuint(reply.status, ==, 200);
		g_assert_null(strstr(reply.body, "Clear filters"));
		axis_test_reply_clear(&reply);
	}
	if (by != NULL) {
		g_autofree gchar *part = g_strdup_printf("%s=eXample&sort=title", by);
		g_autofree gchar *both = g_strdup_printf("%s=example&decade=2000&sort=title", by);
		g_autofree gchar *wild = g_strdup_printf("%s=%%25", by);
		g_autofree gchar *wild_words = g_strdup_printf("%s &quot;%%&quot;.", by);
		g_autofree gchar *input = g_strdup_printf("name=\"%s\"", by);
		g_autofree gchar *href = g_strdup_printf("%s?%s", path, part);

		check_filtered(get, data, path, part, "9 Lanterns|The Amber Quay");
		check_filtered(get, data, path, both, "The Amber Quay");
		check_nothing(get, data, path, wild, wild_words);
		reply = get(data, FALSE, href);
		g_assert_nonnull(strstr(reply.body, input));
		g_assert_nonnull(strstr(reply.body, "value=\"eXample\""));
		axis_test_reply_clear(&reply);
	}
}

static guint
requests_of(
	AxisTestPlex *const  *providers,
	guint                 n_providers
){
	guint n = 0;
	guint i;

	for (i = 0; i < n_providers; i++)
		n += axis_test_plex_n_requests(providers[i]);
	return n;
}

static void
assert_found(
	const gchar *href,
	const gchar *body,
	const gchar *text,
	gboolean     found
){
	if ((strstr(body, text) != NULL) != found)
		g_error("%s: \"%s\" is %s: %s", href, text, found ? "missing" : "there", body);
}

void
axis_test_browse_library_check(
	AxisTestBrowseGet     get,
	gpointer              data,
	AxisTestPlex *const  *providers,
	guint                 n_providers,
	const gchar          *path,
	const gchar          *kind
){
	guint before = requests_of(providers, n_providers);
	g_autofree gchar *many = g_strdup_printf("/search?q=marlow+field&kind=%s&library=1", kind);
	g_autofree gchar *more = g_strdup_printf("&amp;kind=%s&amp;library=1&amp;page=2\"", kind);
	g_autofree gchar *list = g_strdup_printf("href=\"%s?q=marlow%%20field\"", path);
	g_autofree gchar *one = g_strdup_printf("/search?q=orchard&kind=%s&library=1", kind);
	g_autofree gchar *other = g_strdup_printf("/search?q=" OTHER "&kind=%s&library=1", kind);
	g_autofree gchar *none = g_strdup_printf("/search?q=clair+harbour&kind=%s&library=1", kind);
	g_autofree gchar *all = g_strdup("/search?q=orchard&library=1");
	AxisTestReply reply;

	reply = get(data, FALSE, many);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_found(many, reply.body, "Marlow Field 01", TRUE);
	assert_found(many, reply.body, "Marlow Field 21", FALSE);
	assert_found(many, reply.body, "(20 of 60 shown)", TRUE);
	assert_found(many, reply.body, "than the 60 listed here", TRUE);
	assert_found(many, reply.body, more, TRUE);
	assert_found(many, reply.body, list, TRUE);
	axis_test_reply_clear(&reply);

	reply = get(data, FALSE, one);
	assert_found(one, reply.body, "Zinc Orchard", TRUE);
	assert_found(one, reply.body, "listed here", FALSE);
	axis_test_reply_clear(&reply);
	/* In "All" too. */
	reply = get(data, FALSE, all);
	assert_found(all, reply.body, "Zinc Orchard", TRUE);
	axis_test_reply_clear(&reply);
	/* The one of another alphabet: a film or a series nobody manages. */
	reply = get(data, FALSE, other);
	assert_found(other, reply.body, "title-card", TRUE);
	axis_test_reply_clear(&reply);
	/* In the list, without a file: not in the library. */
	reply = get(data, FALSE, none);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_found(none, reply.body, "title-card", FALSE);
	assert_found(none, reply.body, "in your library match", TRUE);
	axis_test_reply_clear(&reply);

	g_assert_cmpuint(requests_of(providers, n_providers), ==, before);
}

void
axis_test_browse_book_listed(
	AxisBooks     *books,
	gint64         id,
	AxisBookState  state
){
	guint s;

	for (s = 0; s < AXIS_BOOK_N_STATES; s++) {
		g_autoptr(GError) error = NULL;
		AxisBooksListPage page;
		gboolean found = FALSE;
		guint i;

		g_assert_true(axis_books_list_page(books, NULL, NULL, 1u << s, AXIS_META_LIST_TITLE, 0, 10000, &page, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(page.facts->len, ==, page.counts[s]);
		for (i = 0; i < page.facts->len; i++)
			found = found || ((const AxisBookFacts *)g_ptr_array_index(page.facts, i))->id == id;
		axis_books_list_page_clear(&page);
		if (found != (s == state))
			g_error("book %" G_GINT64_FORMAT " is %s and is%s listed as %s", id, axis_book_state_name(state),
				found ? "" : " not", axis_book_state_name((AxisBookState)s));
	}
}

void
axis_test_browse_album_listed(
	AxisMusic      *music,
	gint64          id,
	AxisAlbumState  state
){
	guint s;

	for (s = 0; s < AXIS_ALBUM_N_STATES; s++) {
		g_autoptr(GError) error = NULL;
		AxisMusicListPage page;
		gboolean found = FALSE;
		guint i;

		g_assert_true(axis_music_list_page(music, NULL, NULL, 1u << s, AXIS_META_LIST_TITLE, 0, 10000, &page, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(page.facts->len, ==, page.counts[s]);
		for (i = 0; i < page.facts->len; i++)
			found = found || ((const AxisAlbumFacts *)g_ptr_array_index(page.facts, i))->id == id;
		axis_music_list_page_clear(&page);
		if (found != (s == state))
			g_error("album %" G_GINT64_FORMAT " is %s and is%s listed as %s", id, axis_album_state_name(state),
				found ? "" : " not", axis_album_state_name((AxisAlbumState)s));
	}
}
