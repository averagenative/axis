/*
 * axis-web-titles.c - a list of titles at scale: its three views, its filter
 * line, its count and its pages, and each account's choice of view
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "web/axis-web-titles.h"
#include "web/axis-web-meta-private.h"
#include "web/axis-web-table.h"

#include <string.h>

#include "core/axis-size.h"

static const gchar *const view_names[AXIS_WEB_VIEW_N] = { "posters", "overview", "table" };
static const gchar *const view_labels[AXIS_WEB_VIEW_N] = { "Posters", "List", "Table" };

/* Adds @child to @parent and drops the caller's reference. */
static void
add(
	gpointer parent,
	gpointer child
){
	htmx_node_add_child(HTMX_NODE(parent), HTMX_NODE(child));
	g_object_unref(child);
}

static HtmxNode *
text_node(
	gpointer     node,
	const gchar *css,
	const gchar *text
){
	if (css != NULL)
		htmx_element_add_class(HTMX_ELEMENT(node), css);
	if (text != NULL)
		htmx_node_set_text_content(HTMX_NODE(node), text);
	return HTMX_NODE(node);
}

const gchar *
axis_web_view_name(AxisWebView view)
{
	return (guint)view < AXIS_WEB_VIEW_N ? view_names[view] : view_names[0];
}

gboolean
axis_web_view_from_name(
	const gchar *name,
	AxisWebView *view
){
	guint i;

	for (i = 0; name != NULL && i < AXIS_WEB_VIEW_N; i++) {
		if (strcmp(view_names[i], name) == 0) {
			*view = (AxisWebView)i;
			return TRUE;
		}
	}
	return FALSE;
}

guint
axis_web_view_page_size(AxisWebView view)
{
	return view == AXIS_WEB_VIEW_TABLE ? 100 : 60;
}

void
axis_web_view_choose(
	AxisDbPool  *pool,
	gint64       user_id,
	const gchar *list,
	const gchar *asked,
	AxisWebView *view
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *user = g_strdup_printf("%" G_GINT64_FORMAT, user_id);
	AxisWebView wanted = AXIS_WEB_VIEW_POSTERS;
	AxisWebView kept = AXIS_WEB_VIEW_POSTERS;
	gboolean has_kept = FALSE;
	const gchar *params[3];

	*view = AXIS_WEB_VIEW_POSTERS;
	if (asked != NULL && axis_web_view_from_name(asked, &wanted))
		*view = wanted;
	if (pool == NULL || user_id <= 0)
		return;
	params[0] = user;
	params[1] = list;
	if (!axis_db_pool_exec(pool, "SELECT view FROM user_list_view WHERE user_id = $1::bigint AND list = $2", 2,
	        params, &result, &error)) {
		g_debug("lists: the view of %s could not be read: %s", list, error->message);
		return;
	}
	if (axis_db_result_get_n_rows(result) > 0)
		has_kept = axis_web_view_from_name(axis_db_result_get_text(result, 0, 0), &kept);
	if (asked == NULL || !axis_web_view_from_name(asked, &wanted)) {
		*view = has_kept ? kept : AXIS_WEB_VIEW_POSTERS;
		return;
	}
	/* Chosen now: kept, unless it is kept already. */
	if (has_kept && kept == wanted)
		return;
	params[2] = axis_web_view_name(wanted);
	if (!axis_db_pool_exec(pool, "INSERT INTO user_list_view (user_id, list, view) VALUES ($1::bigint, $2, $3)"
	        " ON CONFLICT (user_id, list) DO UPDATE SET view = EXCLUDED.view, updated_at = now()", 3, params, NULL,
	        &error))
		g_debug("lists: the view of %s could not be kept: %s", list, error->message);
}

#define SORT_TITLE    { "title", "Title", AXIS_META_LIST_TITLE }
#define SORT_RECENT   { "recent", "Recently added", AXIS_META_LIST_RECENT }
#define SORT_RELEASED { "released", "Release date", AXIS_META_LIST_NEWEST }
#define SORT_OLDEST   { "oldest", "Oldest release", AXIS_META_LIST_OLDEST }
#define SORT_SIZE     { "size", "Size", AXIS_META_LIST_SIZE }
#define SORT_END      { NULL, NULL, AXIS_META_LIST_TITLE }

const AxisWebSort axis_web_sorts_titles[] = {
	SORT_TITLE, SORT_RECENT, SORT_RELEASED, SORT_OLDEST, SORT_SIZE, SORT_END
};
const AxisWebSort axis_web_sorts_books[] = {
	SORT_TITLE, { "author", "Author", AXIS_META_LIST_BY }, SORT_RECENT, SORT_RELEASED, SORT_OLDEST, SORT_SIZE, SORT_END
};
const AxisWebSort axis_web_sorts_music[] = {
	SORT_TITLE, { "artist", "Artist", AXIS_META_LIST_BY }, SORT_RECENT, SORT_RELEASED, SORT_OLDEST, SORT_SIZE, SORT_END
};

/* The order of @name, by the name it has now or had in older addresses and
 * choices: "added" is "recent", and "year" is "released". */
static const AxisWebSort *
sort_named(
	const AxisWebSort *sorts,
	const gchar       *name
){
	guint i;

	if (g_strcmp0(name, "added") == 0)
		name = "recent";
	else if (g_strcmp0(name, "year") == 0)
		name = "released";
	for (i = 0; name != NULL && sorts[i].name != NULL; i++) {
		if (strcmp(sorts[i].name, name) == 0)
			return &sorts[i];
	}
	return NULL;
}

const AxisWebSort *
axis_web_sort_choose(
	AxisDbPool        *pool,
	gint64             user_id,
	const gchar       *list,
	const gchar       *asked,
	const AxisWebSort *sorts
){
	const AxisWebSort *wanted = sort_named(sorts, asked);
	const AxisWebSort *kept = NULL;
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *user = g_strdup_printf("%" G_GINT64_FORMAT, user_id);
	const gchar *params[4];

	/* An order the list does not offer: the default, and nothing is kept. */
	if (asked != NULL && wanted == NULL)
		return &sorts[0];
	if (pool == NULL || user_id <= 0)
		return wanted != NULL ? wanted : &sorts[0];
	params[0] = user;
	params[1] = list;
	if (!axis_db_pool_exec(pool, "SELECT sort FROM user_list_view WHERE user_id = $1::bigint AND list = $2", 2,
	        params, &result, &error)) {
		g_debug("lists: the order of %s could not be read: %s", list, error->message);
		return wanted != NULL ? wanted : &sorts[0];
	}
	if (axis_db_result_get_n_rows(result) > 0)
		kept = sort_named(sorts, axis_db_result_get_text(result, 0, 0));
	if (wanted == NULL)
		return kept != NULL ? kept : &sorts[0];
	/* Chosen now: kept, unless it is kept already (or is the default, and
	 * none is).  An account with no row for the list sees posters. */
	if (kept == wanted || (kept == NULL && wanted == &sorts[0]))
		return wanted;
	params[2] = wanted->name;
	params[3] = axis_web_view_name(AXIS_WEB_VIEW_POSTERS);
	if (!axis_db_pool_exec(pool, "INSERT INTO user_list_view (user_id, list, sort, view) VALUES ($1::bigint, $2, $3,"
	        " $4) ON CONFLICT (user_id, list) DO UPDATE SET sort = EXCLUDED.sort, updated_at = now()", 4, params, NULL,
	        &error))
		g_debug("lists: the order of %s could not be kept: %s", list, error->message);
	return wanted;
}

/* ── The rows ───────────────────────────────────────────────────── */

void
axis_web_title_row_clear(AxisWebTitleRow *row)
{
	if (row == NULL)
		return;
	g_clear_object(&row->mark);
	g_clear_object(&row->extra);
}

/* The parts of a meta title a poster is drawn from. */
static void
title_of(
	const AxisWebTitleRow *row,
	AxisMetaTitle         *title
){
	memset(title, 0, sizeof(*title));
	title->kind = row->kind;
	title->title = (gchar *)row->title;
	title->year = row->year;
	title->provider = (gchar *)row->provider;
	title->poster_ref = (gchar *)row->poster_ref;
	title->overview = (gchar *)row->reason;
}

/* The row's mark, taken; for a row that needs attention and says where it is
 * put right, a link there that says why. */
static HtmxNode *
take_mark(AxisWebTitleRow *row)
{
	HtmxA *link;

	if (row->mark == NULL)
		return NULL;
	if (!row->attention || row->reason_href == NULL)
		return g_steal_pointer(&row->mark);
	link = htmx_a_new_with_href(row->reason_href);
	htmx_element_add_class(HTMX_ELEMENT(link), "mark-link");
	if (row->reason != NULL)
		htmx_element_set_attribute(HTMX_ELEMENT(link), "title", row->reason);
	add(link, g_steal_pointer(&row->mark));
	return HTMX_NODE(link);
}

static HtmxNode *
posters_new(
	AxisWebTitleRow *rows,
	guint            n_rows
){
	HtmxDiv *grid = htmx_div_new();
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(grid), "title-grid");
	htmx_element_add_class(HTMX_ELEMENT(grid), "film-grid");
	for (i = 0; i < n_rows; i++) {
		AxisWebTitleRow *row = &rows[i];
		HtmxDiv *corner = NULL;
		AxisMetaTitle title;

		title_of(row, &title);
		if (row->mark != NULL) {
			corner = htmx_div_new();
			htmx_element_add_class(HTMX_ELEMENT(corner), "card-actions");
			htmx_element_add_class(HTMX_ELEMENT(corner), "film-corner");
			add(corner, take_mark(row));
		}
		/* The card takes the corner and the extra. */
		add(grid, axis_web_meta_card_new_full(&title, row->poster, corner != NULL ? HTMX_NODE(corner) : NULL,
			FALSE, row->href, row->line, g_steal_pointer(&row->extra)));
	}
	return HTMX_NODE(grid);
}

/* One dense line: a small poster, the title and year, the facts, the state,
 * and the reason when it needs attention. */
static HtmxNode *
overview_new(
	AxisWebTitleRow *rows,
	guint            n_rows
){
	HtmxUl *list = htmx_ul_new();
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(list), "title-rows");
	for (i = 0; i < n_rows; i++) {
		AxisWebTitleRow *row = &rows[i];
		HtmxLi *item = htmx_li_new();
		HtmxA *thumb = htmx_a_new_with_href(row->href);
		HtmxDiv *main = htmx_div_new();
		HtmxP *head = htmx_p_new();
		HtmxA *link = htmx_a_new_with_href(row->href);
		HtmxDiv *side = htmx_div_new();
		AxisMetaTitle title;

		title_of(row, &title);
		htmx_element_add_class(HTMX_ELEMENT(item), "title-row");
		/* The poster repeats the link beside it: one stop for a keyboard. */
		htmx_element_add_class(HTMX_ELEMENT(thumb), "title-row-thumb");
		htmx_element_set_attribute(HTMX_ELEMENT(thumb), "tabindex", "-1");
		htmx_element_set_attribute(HTMX_ELEMENT(thumb), "aria-hidden", "true");
		add(thumb, axis_web_meta_poster_new(&title, row->poster, FALSE, 0));
		add(item, thumb);

		htmx_element_add_class(HTMX_ELEMENT(main), "title-row-main");
		htmx_element_add_class(HTMX_ELEMENT(head), "title-row-head");
		htmx_element_add_class(HTMX_ELEMENT(link), "title-row-name");
		htmx_node_set_text_content(HTMX_NODE(link), row->title);
		add(head, link);
		if (row->year > 0) {
			g_autofree gchar *year = g_strdup_printf("%d", row->year);

			add(head, text_node(htmx_span_new(), "title-row-year", year));
		}
		add(main, head);
		if (row->facts != NULL && row->facts[0] != '\0')
			add(main, text_node(htmx_p_new(), "title-row-facts", row->facts));
		if (row->reason != NULL && row->reason[0] != '\0' && row->attention && row->reason_href != NULL) {
			/* What is wrong, a link to where it is put right. */
			HtmxP *line = htmx_p_new();
			HtmxA *why = htmx_a_new_with_href(row->reason_href);

			htmx_element_add_class(HTMX_ELEMENT(line), "title-row-reason");
			htmx_element_add_class(HTMX_ELEMENT(line), "title-row-attention");
			htmx_node_set_text_content(HTMX_NODE(why), row->reason);
			add(line, why);
			add(main, line);
		} else if (row->reason != NULL && row->reason[0] != '\0') {
			add(main, text_node(htmx_p_new(), row->attention ? "title-row-reason title-row-attention" :
				"title-row-reason", row->reason));
		}
		add(item, main);

		htmx_element_add_class(HTMX_ELEMENT(side), "title-row-mark");
		if (row->mark != NULL)
			add(side, take_mark(row));
		add(item, side);
		add(list, item);
	}
	return HTMX_NODE(list);
}

static HtmxNode *
table_new(
	const gchar     *noun,
	const gchar     *detail,
	AxisWebTitleRow *rows,
	guint            n_rows
){
	const AxisWebColumn columns[] = {
		{ noun, AXIS_WEB_COL_NAME },
		{ "Year", AXIS_WEB_COL_COUNT },
		{ "State", AXIS_WEB_COL_STATE },
		{ detail, AXIS_WEB_COL_WIDE },
		{ "Size", AXIS_WEB_COL_SIZE },
		{ "Added", AXIS_WEB_COL_DATE },
		{ NULL, 0 }
	};
	HtmxNode *table = axis_web_table_new("titles", columns);
	HtmxTbody *body = htmx_tbody_new();
	guint i;

	for (i = 0; i < n_rows; i++) {
		AxisWebTitleRow *row = &rows[i];
		HtmxTr *tr = htmx_tr_new();
		HtmxTd *cell = htmx_td_new();
		HtmxA *link = htmx_a_new_with_href(row->href);
		HtmxBdi *name = htmx_bdi_new();
		g_autofree gchar *year = row->year > 0 ? g_strdup_printf("%d", row->year) : g_strdup("");
		g_autofree gchar *size = row->size >= 0 ? axis_size_format((guint64)row->size) : g_strdup("");
		g_autofree gchar *added = axis_web_format_time(row->added_us, "");

		htmx_node_set_text_content(HTMX_NODE(name), row->title);
		add(link, name);
		add(cell, link);
		add(tr, cell);
		add(tr, htmx_td_new_with_text(year));
		cell = htmx_td_new();
		if (row->mark != NULL)
			add(cell, take_mark(row));
		else if (row->state != NULL)
			htmx_node_set_text_content(HTMX_NODE(cell), row->state);
		add(tr, cell);
		add(tr, htmx_td_new_with_text(row->quality != NULL ? row->quality : ""));
		add(tr, htmx_td_new_with_text(size));
		add(tr, htmx_td_new_with_text(added));
		add(body, tr);
	}
	add(table, body);
	{
		HtmxDiv *card = htmx_div_new();

		htmx_element_add_class(HTMX_ELEMENT(card), "card");
		htmx_element_add_class(HTMX_ELEMENT(card), "title-table");
		add(card, table);
		return HTMX_NODE(card);
	}
}

HtmxNode *
axis_web_titles_new(
	AxisWebView      view,
	const gchar     *noun,
	const gchar     *detail,
	AxisWebTitleRow *rows,
	guint            n_rows
){
	switch (view) {
	case AXIS_WEB_VIEW_OVERVIEW:
		return overview_new(rows, n_rows);
	case AXIS_WEB_VIEW_TABLE:
		return table_new(noun, detail, rows, n_rows);
	default:
		return posters_new(rows, n_rows);
	}
}

/* ── The address ────────────────────────────────────────────────── */

static void
query_add(
	GString     *query,
	const gchar *name,
	const gchar *value
){
	g_autofree gchar *escaped = NULL;

	if (value == NULL || value[0] == '\0')
		return;
	escaped = g_uri_escape_string(value, NULL, FALSE);
	g_string_append_printf(query, "%c%s=%s", query->len > 0 ? '&' : '?', name, escaped);
}

guint
axis_web_list_page_asked(HtmxRequest *request)
{
	const gchar *text = htmx_request_get_query_param(request, "page");
	guint64 page = 0;

	if (text == NULL || !g_ascii_string_to_unsigned(text, 10, 1, AXIS_WEB_LIST_PAGE_MAX, &page, NULL))
		return 1;
	return (guint)page;
}

gchar *
axis_web_list_href(const AxisWebListAddress *address)
{
	g_autoptr(GString) query = g_string_new(NULL);

	query_add(query, "state", address->state);
	if (address->more != NULL && address->more[0] != '\0')
		g_string_append_printf(query, "%c%s", query->len > 0 ? '&' : '?', address->more);
	query_add(query, "q", address->name);
	if (address->filter != NULL) {
		const AxisMetaListFilter *values = &address->filter->values;
		g_autofree gchar *decade = values->decade != 0 ? g_strdup_printf("%u", values->decade) : NULL;

		query_add(query, "genre", values->genre);
		query_add(query, "decade", decade);
		query_add(query, "author", values->author);
		query_add(query, "series", values->series);
		query_add(query, "artist", values->artist);
	}
	query_add(query, "sort", address->sort);
	query_add(query, "view", axis_web_view_name(address->view));
	query_add(query, "after", address->after);
	query_add(query, "before", address->before);
	if (address->page > 1) {
		g_autofree gchar *number = g_strdup_printf("%u", address->page);

		query_add(query, "page", number);
	}
	return g_strconcat(address->path, query->str, NULL);
}

/* ── The pager ──────────────────────────────────────────────────── */

/* An item of the pager that is a link, with @text shown and @label read
 * out ("Next", "Next page"). */
static void
pager_link(
	HtmxNav     *nav,
	const gchar *address,
	const gchar *text,
	const gchar *label,
	const gchar *css
){
	HtmxA *link = htmx_a_new_with_href(address);

	htmx_element_add_class(HTMX_ELEMENT(link), "pager-item");
	if (css != NULL)
		htmx_element_add_class(HTMX_ELEMENT(link), css);
	htmx_element_set_attribute(HTMX_ELEMENT(link), "aria-label", label);
	htmx_node_set_text_content(HTMX_NODE(link), text);
	add(nav, link);
}

/* An item that cannot be followed: no link, and said so. */
static void
pager_inert(
	HtmxNav     *nav,
	const gchar *text,
	const gchar *css
){
	HtmxSpan *span = htmx_span_new();

	htmx_element_add_class(HTMX_ELEMENT(span), "pager-item");
	htmx_element_add_class(HTMX_ELEMENT(span), "pager-off");
	if (css != NULL)
		htmx_element_add_class(HTMX_ELEMENT(span), css);
	htmx_element_set_attribute(HTMX_ELEMENT(span), "aria-disabled", "true");
	htmx_node_set_text_content(HTMX_NODE(span), text);
	add(nav, span);
}

/* A link at an end of the pager's row to page @to of the list, or its inert
 * twin when @to is 0. */
static void
pager_end(
	HtmxNav          *nav,
	AxisWebPagerHref  href,
	gpointer          data,
	guint             to,
	const gchar      *text,
	const gchar      *label
){
	if (to > 0) {
		g_autofree gchar *address = href(to, data);

		pager_link(nav, address, text, label, "pager-end");
	} else {
		pager_inert(nav, text, "pager-end");
	}
}

static HtmxNav *
pager_nav_new(void)
{
	HtmxNav *nav = htmx_nav_new();

	htmx_element_add_class(HTMX_ELEMENT(nav), "pager");
	htmx_element_set_attribute(HTMX_ELEMENT(nav), "aria-label", "Pages");
	return nav;
}

/* The number of page @n: the current one is no link. */
static void
pager_number(
	HtmxNav          *nav,
	AxisWebPagerHref  href,
	gpointer          data,
	guint             n,
	guint             at,
	guint             shown
){
	g_autofree gchar *number = g_strdup_printf("%u", n);
	/* The numbers beyond the neighbours go on a narrow screen. */
	const gchar *css = n + 1 >= shown && n <= shown + 1 ? NULL : "pager-far";

	if (n == at) {
		HtmxSpan *current = htmx_span_new();

		htmx_element_add_class(HTMX_ELEMENT(current), "pager-item");
		htmx_element_add_class(HTMX_ELEMENT(current), "pager-current");
		htmx_element_set_attribute(HTMX_ELEMENT(current), "aria-current", "page");
		htmx_node_set_text_content(HTMX_NODE(current), number);
		add(nav, current);
	} else {
		g_autofree gchar *address = href(n, data);
		g_autofree gchar *label = g_strdup_printf("Page %u", n);

		pager_link(nav, address, number, label, css);
	}
}

HtmxNode *
axis_web_pager_new(
	guint             page,
	guint             pages,
	AxisWebPagerHref  href,
	gpointer          data
){
	HtmxNav *nav;
	g_autofree gchar *where = NULL;
	guint shown;
	guint at;
	guint low;
	guint high;
	guint n;

	g_return_val_if_fail(href != NULL, NULL);
	if (pages <= 1)
		return NULL;
	/* A page asked for past the end is no page of the list: the pager
	 * stands at the last (none marked) and links nowhere past it. */
	page = MAX(page, 1);
	shown = MIN(page, pages);
	at = page <= pages ? page : 0;
	nav = pager_nav_new();
	pager_end(nav, href, data, shown > 1 ? 1 : 0, "First", "First page");
	pager_end(nav, href, data, page > 1 ? MIN(page - 1, pages) : 0, "Previous", "Previous page");
	/* The window is two pages either side of the page, with the first and
	 * the last; a gap stands for two pages or more, and a single page left
	 * out is written. */
	low = shown > 3 ? shown - 2 : 2;
	high = MIN(shown + 2, pages - 1);
	pager_number(nav, href, data, 1, at, shown);
	if (low > 3) {
		HtmxSpan *gap = htmx_span_new();

		htmx_element_add_class(HTMX_ELEMENT(gap), "pager-gap");
		htmx_element_set_attribute(HTMX_ELEMENT(gap), "aria-hidden", "true");
		htmx_node_set_text_content(HTMX_NODE(gap), "...");
		add(nav, gap);
	} else {
		low = 2;
	}
	for (n = low; n <= high; n++)
		pager_number(nav, href, data, n, at, shown);
	if (high + 2 < pages) {
		HtmxSpan *gap = htmx_span_new();

		htmx_element_add_class(HTMX_ELEMENT(gap), "pager-gap");
		htmx_element_set_attribute(HTMX_ELEMENT(gap), "aria-hidden", "true");
		htmx_node_set_text_content(HTMX_NODE(gap), "...");
		add(nav, gap);
	} else {
		for (n = high + 1; n < pages; n++)
			pager_number(nav, href, data, n, at, shown);
	}
	pager_number(nav, href, data, pages, at, shown);
	pager_end(nav, href, data, at != 0 && at < pages ? at + 1 : 0, "Next", "Next page");
	pager_end(nav, href, data, at != 0 && at < pages ? pages : 0, "Last", "Last page");
	where = g_strdup_printf("Page %u of %u", shown, pages);
	add(nav, text_node(htmx_span_new(), "pager-where", where));
	return HTMX_NODE(nav);
}

HtmxNode *
axis_web_pager_cursor_new(
	const gchar *first_href,
	const gchar *previous_href,
	const gchar *next_href
){
	HtmxNav *nav;

	if (first_href == NULL && previous_href == NULL && next_href == NULL)
		return NULL;
	nav = pager_nav_new();
	if (first_href != NULL)
		pager_link(nav, first_href, "First", "First page", "pager-end");
	else
		pager_inert(nav, "First", "pager-end");
	if (previous_href != NULL)
		pager_link(nav, previous_href, "Previous", "Previous page", "pager-end");
	else
		pager_inert(nav, "Previous", "pager-end");
	if (next_href != NULL)
		pager_link(nav, next_href, "Next", "Next page", "pager-end");
	else
		pager_inert(nav, "Next", "pager-end");
	return HTMX_NODE(nav);
}

/* A link of a row of choices; the current one marked as a tab is. */
static HtmxNode *
choice_link(
	const AxisWebListAddress *address,
	const gchar              *label,
	gboolean                  current
){
	g_autofree gchar *href = axis_web_list_href(address);
	HtmxA *link = htmx_a_new_with_href(href);

	htmx_node_set_text_content(HTMX_NODE(link), label);
	if (current) {
		htmx_element_add_class(HTMX_ELEMENT(link), "current");
		htmx_element_set_attribute(HTMX_ELEMENT(link), "aria-current", "true");
	}
	return HTMX_NODE(link);
}

static void
hidden(
	HtmxForm    *form,
	const gchar *name,
	const gchar *value
){
	HtmxInput *input;

	if (value == NULL || value[0] == '\0')
		return;
	input = htmx_input_new(HTMX_INPUT_HIDDEN);
	htmx_input_set_name(input, name);
	htmx_input_set_value(input, value);
	add(form, input);
}

/* ── The filters ────────────────────────────────────────────────── */

/* The longest text a filter takes, in bytes. */
#define FILTER_MAX 300

/* The text of the parameter @name, trimmed; %NULL for none, or for what is
 * no text. */
static gchar *
filter_text(
	HtmxRequest *request,
	const gchar *name
){
	const gchar *value = htmx_request_get_query_param(request, name);
	g_autofree gchar *text = NULL;

	if (value == NULL || strlen(value) > FILTER_MAX || !g_utf8_validate(value, -1, NULL))
		return NULL;
	text = g_strstrip(g_strdup(value));
	return text[0] != '\0' ? g_steal_pointer(&text) : NULL;
}

AxisWebListFilter *
axis_web_list_filter_new(
	HtmxRequest *request,
	guint        fields
){
	AxisWebListFilter *filter = g_new0(AxisWebListFilter, 1);
	const gchar *decade = htmx_request_get_query_param(request, "decade");
	guint64 year = 0;

	filter->fields = fields;
	if (decade != NULL && g_ascii_string_to_unsigned(decade, 10, 1000, 9990, &year, NULL) && year % 10 == 0)
		filter->values.decade = (guint)year;
	if ((fields & AXIS_WEB_FILTER_GENRE) != 0)
		filter->values.genre = filter_text(request, "genre");
	if ((fields & AXIS_WEB_FILTER_AUTHOR) != 0)
		filter->values.author = filter_text(request, "author");
	if ((fields & AXIS_WEB_FILTER_SERIES) != 0)
		filter->values.series = filter_text(request, "series");
	if ((fields & AXIS_WEB_FILTER_ARTIST) != 0)
		filter->values.artist = filter_text(request, "artist");
	return filter;
}

void
axis_web_list_filter_free(AxisWebListFilter *filter)
{
	if (filter == NULL)
		return;
	axis_meta_list_filter_clear(&filter->values);
	axis_meta_list_choices_clear(&filter->choices);
	g_free(filter);
}

gboolean
axis_web_list_is_filtered(const AxisWebListAddress *address)
{
	return (address->name != NULL && address->name[0] != '\0') ||
		(address->filter != NULL && axis_meta_list_filter_is_set(&address->filter->values));
}

/* A text field of the filter form; its label is read out, and is what the
 * empty field shows. */
static void
filter_field(
	HtmxForm    *form,
	const gchar *name,
	const gchar *label,
	const gchar *value
){
	HtmxInput *input = htmx_input_new(HTMX_INPUT_TEXT);

	htmx_input_set_name(input, name);
	htmx_input_set_placeholder(input, label);
	htmx_element_set_attribute(HTMX_ELEMENT(input), "aria-label", label);
	htmx_element_set_attribute(HTMX_ELEMENT(input), "maxlength", "100");
	htmx_element_set_attribute(HTMX_ELEMENT(input), "autocomplete", "off");
	if (value != NULL)
		htmx_input_set_value(input, value);
	add(form, input);
}

static void
filter_option(
	HtmxSelect  *select,
	const gchar *value,
	const gchar *label,
	gboolean     chosen
){
	HtmxOption *option = htmx_option_new_with_value(value, label);

	if (chosen)
		htmx_option_set_selected(option, TRUE);
	add(select, option);
}

/* A select of the filter form: @any, then the choices.  A choice that is
 * set and that nothing has is there too, so that the form says what the list
 * is filtered by. */
static HtmxSelect *
filter_select(
	HtmxForm    *form,
	const gchar *name,
	const gchar *label,
	const gchar *any
){
	HtmxSelect *select = htmx_select_new_with_name(name);

	htmx_element_set_attribute(HTMX_ELEMENT(select), "aria-label", label);
	filter_option(select, "", any, FALSE);
	add(form, select);
	return select;
}

static void
genre_select(
	HtmxForm                *form,
	const AxisWebListFilter *filter
){
	const GPtrArray *genres = filter->choices.genres;
	const gchar *chosen = filter->values.genre;
	gboolean met = FALSE;
	HtmxSelect *select;
	guint i;

	if (chosen == NULL && (genres == NULL || genres->len == 0))
		return;
	select = filter_select(form, "genre", "Genre", "Any genre");
	for (i = 0; genres != NULL && i < genres->len; i++) {
		const gchar *genre = g_ptr_array_index(genres, i);
		gboolean this_one = g_strcmp0(genre, chosen) == 0;

		met = met || this_one;
		filter_option(select, genre, genre, this_one);
	}
	if (chosen != NULL && !met)
		filter_option(select, chosen, chosen, TRUE);
}

static void
decade_select(
	HtmxForm                *form,
	const AxisWebListFilter *filter
){
	const GArray *decades = filter->choices.decades;
	guint chosen = filter->values.decade;
	gboolean met = chosen == 0;
	HtmxSelect *select;
	guint i;

	if (chosen == 0 && (decades == NULL || decades->len == 0))
		return;
	select = filter_select(form, "decade", "Decade", "Any decade");
	for (i = 0; i <= (decades != NULL ? decades->len : 0); i++) {
		gboolean last = decades == NULL || i == decades->len;
		guint decade = last ? chosen : g_array_index(decades, guint, i);
		g_autofree gchar *value = g_strdup_printf("%u", decade);
		g_autofree gchar *label = g_strdup_printf("%us", decade);

		if (last && met)
			break;
		met = met || decade == chosen;
		filter_option(select, value, label, decade == chosen);
	}
}

/* "name "quay", genre Drama, 1990s" */
static gchar *
filtered_words(const AxisWebListAddress *address)
{
	g_autoptr(GPtrArray) parts = g_ptr_array_new_with_free_func(g_free);
	const AxisMetaListFilter *values = address->filter != NULL ? &address->filter->values : NULL;

	if (address->name != NULL && address->name[0] != '\0')
		g_ptr_array_add(parts, g_strdup_printf("name \"%s\"", address->name));
	if (values != NULL) {
		if (values->genre != NULL)
			g_ptr_array_add(parts, g_strdup_printf("genre %s", values->genre));
		if (values->author != NULL)
			g_ptr_array_add(parts, g_strdup_printf("author \"%s\"", values->author));
		if (values->series != NULL)
			g_ptr_array_add(parts, g_strdup_printf("series \"%s\"", values->series));
		if (values->artist != NULL)
			g_ptr_array_add(parts, g_strdup_printf("artist \"%s\"", values->artist));
		if (values->decade != 0)
			g_ptr_array_add(parts, g_strdup_printf("the %us", values->decade));
	}
	g_ptr_array_add(parts, NULL);
	return g_strjoinv(", ", (gchar **)parts->pdata);
}

/* @text, and the way back to the list without a filter: the state, the
 * order and the view stay. */
static HtmxNode *
filtered_line(
	const AxisWebListAddress *address,
	const gchar              *css,
	const gchar              *text
){
	AxisWebListAddress all = *address;
	HtmxP *line = HTMX_P(text_node(htmx_p_new(), css, text));

	all.name = NULL;
	all.filter = NULL;
	all.after = all.before = NULL;
	all.page = 0;
	add(line, choice_link(&all, "Clear filters", FALSE));
	return HTMX_NODE(line);
}

HtmxNode *
axis_web_list_nothing_new(
	const AxisWebListAddress *address,
	const gchar              *what
){
	g_autofree gchar *words = filtered_words(address);
	g_autofree gchar *text = g_strdup_printf("No %s here match: %s. ", what, words);

	return filtered_line(address, "no-results", text);
}

HtmxNode *
axis_web_list_bar_new(
	const AxisWebListAddress *address,
	const gchar              *what,
	const AxisWebSort        *sorts,
	gboolean                  found
){
	HtmxDiv *bar = htmx_div_new();
	HtmxForm *form = htmx_form_new();
	HtmxLabel *label = htmx_label_new_for("list-name");
	HtmxInput *input = htmx_input_new(HTMX_INPUT_TEXT);
	HtmxButton *button = htmx_button_new_submit();
	HtmxDiv *choices = htmx_div_new();
	HtmxDiv *views = htmx_div_new();
	g_autofree gchar *label_text = g_strdup_printf("Filter %s by name", what);
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(bar), "list-bar");

	htmx_element_set_attribute(HTMX_ELEMENT(form), "action", address->path);
	htmx_element_set_attribute(HTMX_ELEMENT(form), "method", "get");
	htmx_element_set_attribute(HTMX_ELEMENT(form), "role", "search");
	htmx_element_add_class(HTMX_ELEMENT(form), "list-filter");
	htmx_element_add_class(HTMX_ELEMENT(label), "visually-hidden");
	htmx_node_set_text_content(HTMX_NODE(label), label_text);
	add(form, label);
	htmx_element_set_id(HTMX_ELEMENT(input), "list-name");
	htmx_input_set_name(input, "q");
	htmx_input_set_placeholder(input, "Filter by name");
	htmx_element_set_attribute(HTMX_ELEMENT(input), "maxlength", "100");
	htmx_element_set_attribute(HTMX_ELEMENT(input), "autocomplete", "off");
	if (address->name != NULL)
		htmx_input_set_value(input, address->name);
	add(form, input);
	if (address->filter != NULL) {
		const AxisWebListFilter *filter = address->filter;

		htmx_element_add_class(HTMX_ELEMENT(form), "list-filters");
		if ((filter->fields & AXIS_WEB_FILTER_AUTHOR) != 0)
			filter_field(form, "author", "Author", filter->values.author);
		if ((filter->fields & AXIS_WEB_FILTER_SERIES) != 0)
			filter_field(form, "series", "Series", filter->values.series);
		if ((filter->fields & AXIS_WEB_FILTER_ARTIST) != 0)
			filter_field(form, "artist", "Artist", filter->values.artist);
		if ((filter->fields & AXIS_WEB_FILTER_GENRE) != 0)
			genre_select(form, filter);
		decade_select(form, filter);
	}
	/* The state, the order and the view stay as they are; a new name starts
	 * again from the first page. */
	hidden(form, "state", address->state);
	hidden(form, "sort", address->sort);
	hidden(form, "view", axis_web_view_name(address->view));
	htmx_element_add_class(HTMX_ELEMENT(button), "button-small");
	htmx_node_set_text_content(HTMX_NODE(button), "Filter");
	add(form, button);
	add(bar, form);
	if (found && axis_web_list_is_filtered(address)) {
		g_autofree gchar *words = filtered_words(address);
		g_autofree gchar *text = g_strdup_printf("Filtered by %s. ", words);

		add(bar, filtered_line(address, "list-filtered", text));
	}

	htmx_element_add_class(HTMX_ELEMENT(choices), "list-choices");
	if (sorts != NULL) {
		HtmxDiv *order = htmx_div_new();

		htmx_element_add_class(HTMX_ELEMENT(order), "list-links");
		htmx_element_set_attribute(HTMX_ELEMENT(order), "role", "group");
		htmx_element_set_attribute(HTMX_ELEMENT(order), "aria-label", "Sort by");
		add(order, text_node(htmx_span_new(), "list-links-label", "Sort"));
		for (i = 0; sorts[i].name != NULL; i++) {
			AxisWebListAddress sorted = *address;

			sorted.sort = sorts[i].name;
			sorted.after = sorted.before = NULL;
			sorted.page = 0;
			add(order, choice_link(&sorted, sorts[i].label, g_strcmp0(address->sort, sorts[i].name) == 0));
		}
		add(choices, order);
	}

	htmx_element_add_class(HTMX_ELEMENT(views), "list-links");
	htmx_element_set_attribute(HTMX_ELEMENT(views), "role", "group");
	htmx_element_set_attribute(HTMX_ELEMENT(views), "aria-label", "View");
	add(views, text_node(htmx_span_new(), "list-links-label", "View"));
	for (i = 0; i < AXIS_WEB_VIEW_N; i++) {
		AxisWebListAddress viewed = *address;

		/* The same titles, so the same page. */
		viewed.view = (AxisWebView)i;
		viewed.page = 0;
		add(views, choice_link(&viewed, view_labels[i], address->view == (AxisWebView)i));
	}
	add(choices, views);
	add(bar, choices);
	return HTMX_NODE(bar);
}

HtmxNode *
axis_web_list_letters_new(
	const AxisWebListAddress *address,
	const AxisMetaLetters    *letters
){
	HtmxNav *nav;
	gboolean any = FALSE;
	guint i;

	g_return_val_if_fail(address->per_page > 0, NULL);
	for (i = 0; i < AXIS_META_LETTERS_N; i++)
		any = any || letters->first[i] > 0;
	if (!any)
		return NULL;
	nav = htmx_nav_new();
	htmx_element_add_class(HTMX_ELEMENT(nav), "letter-row");
	htmx_element_set_attribute(HTMX_ELEMENT(nav), "aria-label", "Jump to a letter");
	for (i = 0; i < AXIS_META_LETTERS_N; i++) {
		const gchar text[2] = { i == 0 ? '#' : (gchar)('A' + i - 1), '\0' };

		if (letters->first[i] > 0) {
			AxisWebListAddress there = *address;
			g_autofree gchar *href = NULL;
			g_autofree gchar *label = i == 0 ? g_strdup("Digits, signs and other alphabets") :
				g_strdup_printf("Letter %s", text);

			there.after = there.before = NULL;
			there.page = (letters->first[i] - 1) / address->per_page + 1;
			href = axis_web_list_href(&there);
			pager_link(nav, href, text, label, NULL);
		} else {
			pager_inert(nav, text, NULL);
		}
	}
	return HTMX_NODE(nav);
}

HtmxNode *
axis_web_list_tab_new(
	const AxisWebListAddress *address,
	const gchar              *state,
	const gchar              *label,
	guint                     count
){
	AxisWebListAddress tab = *address;
	HtmxLi *item = htmx_li_new();
	g_autofree gchar *href = NULL;
	g_autofree gchar *number = axis_web_format_count(count);
	HtmxA *link;

	tab.state = state;
	tab.after = tab.before = NULL;
	tab.page = 0;
	href = axis_web_list_href(&tab);
	link = htmx_a_new_with_href(href);
	if (g_strcmp0(state, address->state) == 0) {
		htmx_element_add_class(HTMX_ELEMENT(link), "current");
		htmx_element_set_attribute(HTMX_ELEMENT(link), "aria-current", "page");
	}
	add(link, text_node(htmx_span_new(), NULL, label));
	add(link, text_node(htmx_span_new(), "tab-count", number));
	add(item, link);
	return HTMX_NODE(item);
}

typedef struct
{
	AxisWebListAddress address;
} PageAddress;

static gchar *
page_address(
	guint    page,
	gpointer data
){
	PageAddress *pages = data;

	pages->address.page = page;
	return axis_web_list_href(&pages->address);
}

HtmxNode *
axis_web_list_foot_new(
	const AxisWebListAddress *address,
	guint                     matching,
	guint                     shown,
	const gchar              *noun,
	const gchar              *nouns,
	const gchar              *next,
	const gchar              *previous
){
	HtmxDiv *foot = htmx_div_new();
	g_autofree gchar *number = axis_web_format_count(matching);
	g_autofree gchar *count = NULL;

	htmx_element_add_class(HTMX_ELEMENT(foot), "list-foot");
	if (matching > shown)
		count = g_strdup_printf("%u of %s %s on this page", shown, number, nouns);
	else
		count = g_strdup_printf("%s %s", number, matching == 1 ? noun : nouns);
	add(foot, text_node(htmx_p_new(), "list-count", count));
	if (address->page > 0 && address->per_page > 0) {
		PageAddress pages = { *address };
		HtmxNode *pager;

		pages.address.before = pages.address.after = NULL;
		pager = axis_web_pager_new(address->page, (matching + address->per_page - 1) / address->per_page,
			page_address, &pages);
		if (pager != NULL)
			add(foot, pager);
	} else {
		AxisWebListAddress page = *address;
		g_autofree gchar *first = NULL;
		g_autofree gchar *back = NULL;
		g_autofree gchar *forward = NULL;
		HtmxNode *pager;

		page.after = page.before = NULL;
		page.page = 0;
		if (previous != NULL) {
			first = axis_web_list_href(&page);
			page.before = previous;
			back = axis_web_list_href(&page);
			page.before = NULL;
		}
		if (next != NULL) {
			page.after = next;
			forward = axis_web_list_href(&page);
		}
		pager = axis_web_pager_cursor_new(first, back, forward);
		if (pager != NULL)
			add(foot, pager);
	}
	return HTMX_NODE(foot);
}

