/*
 * axis-web-titles.h - a list of titles at scale: its three views, its filter
 * line, its count and its pages, and each account's choice of view
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The Films and Series lists and the library's folder lists of identified
 * titles are drawn here from the same rows in one of three views:
 *
 *   posters   the poster cards, a grid (the default)
 *   overview  one dense line each: a small poster, the title and year, the
 *             state, a line of facts, and the reason when it needs attention
 *   table     a data table (title, year, state, quality, size, added) for
 *             scanning many at once
 *
 * A list's address carries everything that decides what it shows (state,
 * name, sort, view, the page), so a filtered list can be bookmarked; links
 * are plain links and the name filter a plain GET form: no script.  The view
 * and the order last chosen are kept per account and per list
 * (user_list_view, 0029_title_lists.sql and ..._list_sort.sql).
 */

#ifndef AXIS_WEB_TITLES_H
#define AXIS_WEB_TITLES_H

#include <glib.h>
#include <htmx-glib.h>

#include "db/axis-db-pool.h"
#include "meta/axis-meta-list.h"
#include "meta/axis-meta-model.h"
#include "web/axis-web-text.h"

G_BEGIN_DECLS

typedef enum
{
	AXIS_WEB_VIEW_POSTERS,
	AXIS_WEB_VIEW_OVERVIEW,
	AXIS_WEB_VIEW_TABLE
} AxisWebView;

#define AXIS_WEB_VIEW_N (AXIS_WEB_VIEW_TABLE + 1)

/* "posters", "overview", "table". */
const gchar *
axis_web_view_name(AxisWebView view);

gboolean
axis_web_view_from_name(
	const gchar *name,
	AxisWebView *view
);

/* Titles on a page of a list in @view: 60 as posters or an overview, 100 in
 * a table. */
guint
axis_web_view_page_size(AxisWebView view);

/**
 * axis_web_view_choose:
 * @pool: the database
 * @user_id: the account (0: none, nothing is kept)
 * @list: the list's name ("films", "series", "library-films",
 *   "library-series")
 * @asked: (nullable): the view in the address, if any
 * @view: (out): the view to show
 *
 * The view asked for (kept as the account's choice for @list when it is not
 * the one kept already), else the one kept, else posters.  A view that
 * cannot be kept is still shown.  Blocks: a worker thread.
 */
void
axis_web_view_choose(
	AxisDbPool  *pool,
	gint64       user_id,
	const gchar *list,
	const gchar *asked,
	AxisWebView *view
);

/**
 * AxisWebSort:
 * @name: its name in the address ("recent")
 * @label: its words ("Recently added")
 * @sort: the order
 *
 * An order a list offers.
 */
typedef struct
{
	const gchar      *name;
	const gchar      *label;
	AxisMetaListSort  sort;
} AxisWebSort;

/* The orders of the Movies and TV pages, of the Books page and of the Music
 * page: the first is the default; each ends with a %NULL name. */
extern const AxisWebSort axis_web_sorts_titles[];
extern const AxisWebSort axis_web_sorts_books[];
extern const AxisWebSort axis_web_sorts_music[];

/**
 * axis_web_sort_choose:
 * @pool: the database
 * @user_id: the account (0: none, nothing is kept)
 * @list: the list's name, as axis_web_view_choose() has it
 * @asked: (nullable): the order in the address, if any
 * @sorts: the orders the list offers
 *
 * The order to show, kept as axis_web_view_choose() keeps the view: the one
 * asked for (kept as the account's choice for @list), else the one kept,
 * else the first of @sorts.  A name the list does not offer is the first
 * too, and is not kept.  The names of older addresses and choices still
 * count: "added" is "recent", and "year" is "released".
 * Blocks: a worker thread.
 *
 * Returns: (transfer none): one of @sorts
 */
const AxisWebSort *
axis_web_sort_choose(
	AxisDbPool        *pool,
	gint64             user_id,
	const gchar       *list,
	const gchar       *asked,
	const AxisWebSort *sorts
);

/* ── The rows ───────────────────────────────────────────────────── */

/**
 * AxisWebTitleRow:
 * @href: the title's page
 * @title, @year, @kind, @provider, @poster_ref: what its poster is drawn from
 * @poster: (nullable): the kept poster's hash
 * @mark: (nullable) (transfer full): its state's mark
 * @state: (nullable): its state in words, for the table
 * @reason: (nullable): why it is in its state
 * @attention: it needs a person: the overview shows the reason
 * @reason_href: (nullable): with @attention, where what is wrong is put
 *   right: the reason and the state's mark link there
 * @facts: (nullable): one line for the overview ("Balanced, WEB-DL 1080p,
 *   12 GiB")
 * @quality: (nullable): the table's detail column: a film's quality, a
 *   series' episodes
 * @size: its size on disk, -1 for none known
 * @added_us: when it was added, 0 for none known
 * @line: (nullable): a poster card's words above the name, in place of the
 *   kind and year (a library folder that is no title yet: "Folder")
 * @extra: (nullable) (transfer full): drawn under a poster card's overview
 *
 * One title as a list shows it; every field is borrowed but the nodes.
 */
typedef struct
{
	const gchar  *href;
	const gchar  *title;
	gint          year;
	AxisMetaKind  kind;
	const gchar  *provider;
	const gchar  *poster_ref;
	const gchar  *poster;
	HtmxNode     *mark;
	const gchar  *state;
	const gchar  *reason;
	gboolean      attention;
	const gchar  *reason_href;
	const gchar  *facts;
	const gchar  *quality;
	gint64        size;
	gint64        added_us;
	const gchar  *line;
	HtmxNode     *extra;
} AxisWebTitleRow;

/* Drops the row's nodes. */
void
axis_web_title_row_clear(AxisWebTitleRow *row);

/**
 * axis_web_titles_new:
 * @view: the view
 * @noun: the table's first heading ("Film", "Series")
 * @detail: the table's detail heading ("Quality", "Episodes")
 * @rows: (array length=n_rows): the titles, in order
 *
 * Returns: (transfer full): the titles in @view; their nodes are taken
 */
HtmxNode *
axis_web_titles_new(
	AxisWebView      view,
	const gchar     *noun,
	const gchar     *detail,
	AxisWebTitleRow *rows,
	guint            n_rows
);

/* ── The address and its controls ──────────────────────────────── */

/* The filters a list offers besides the name and the decade. */
#define AXIS_WEB_FILTER_GENRE  (1u << 0)
#define AXIS_WEB_FILTER_AUTHOR (1u << 1)
#define AXIS_WEB_FILTER_SERIES (1u << 2)
#define AXIS_WEB_FILTER_ARTIST (1u << 3)

/**
 * AxisWebListFilter:
 * @fields: the filters the list offers (AXIS_WEB_FILTER_...); a decade can
 *   always be chosen
 * @values: what each is set to
 * @choices: the genres and decades to choose from; the page's worker reads
 *   them (axis_meta_list_read_choices())
 */
typedef struct
{
	guint               fields;
	AxisMetaListFilter  values;
	AxisMetaListChoices choices;
} AxisWebListFilter;

/**
 * axis_web_list_filter_new:
 * @request: the request
 * @fields: the filters the list offers
 *
 * The filters of a list's address: genre=, decade=, author=, series= and
 * artist=, of those it offers.  What cannot be a decade, or is too long or
 * no text, is as if it was not there; a genre nothing has is kept, and
 * finds nothing.
 */
AxisWebListFilter *
axis_web_list_filter_new(
	HtmxRequest *request,
	guint        fields
);

void
axis_web_list_filter_free(AxisWebListFilter *filter);

/**
 * AxisWebListAddress:
 * @path: the list's page ("/films")
 * @state: (nullable): the state tab, by its name
 * @name: (nullable): what the name filter holds
 * @sort: (nullable): the order's name (written whenever there is one, as
 *   the view is: the order kept for the account may be another)
 * @view: the view (always written: a link keeps it)
 * @after, @before: (nullable): a page's cursor
 * @page: the page's number (1 for the first), or 0 when the address names a
 *   cursor, which has no number; written as "page=N" from the second page on
 * @per_page: how many titles a page holds (with @page, the pager's numbers)
 * @filter: (nullable): the filters the list offers besides the name, with
 *   what each is set to
 * @more: (nullable): a page's own filters, written after the state as they
 *   are ("reason=exhausted&series=12": names and values the page wrote,
 *   escaped)
 */
typedef struct
{
	const gchar *path;
	const gchar *state;
	const gchar *name;
	const gchar *sort;
	AxisWebView  view;
	const gchar *after;
	const gchar *before;
	const gchar *more;
	const AxisWebListFilter *filter;
	guint        page;
	guint        per_page;
} AxisWebListAddress;

/**
 * AxisWebPagerHref:
 * @page: a page's number, 1 to the number of pages
 * @data: the caller's data
 *
 * Returns: (transfer full): the address of that page
 */
typedef gchar *(*AxisWebPagerHref)(
	guint    page,
	gpointer data
);

/**
 * axis_web_pager_new:
 * @page: the current page, from 1
 * @pages: how many pages the list has
 * @href: the address of a page
 * @data: for @href
 *
 * The pager of a list whose pages are numbered: a <nav> of First, Previous,
 * the numbers (the current page and two either side, the first and the last,
 * and a gap between), Next, Last, and "Page 6 of 22".  Every item that goes
 * somewhere is a plain link; the current page and the ends that lead
 * nowhere are not links.  A page past @pages is asked for by hand: the
 * pager stands at the last page and links to nothing beyond it.
 *
 * Returns: (transfer full) (nullable): the <nav>, or %NULL when there is one
 *   page or none
 */
HtmxNode *
axis_web_pager_new(
	guint             page,
	guint             pages,
	AxisWebPagerHref  href,
	gpointer          data
);

/**
 * axis_web_pager_cursor_new:
 * @first_href, @previous_href, @next_href: (nullable): the addresses, where
 *   the list can go there
 *
 * The same pager for a list that pages by a cursor, or over more rows than
 * are counted: First, Previous and Next, with no numbers and no Last.
 *
 * Returns: (transfer full) (nullable): the <nav>, or %NULL when there is
 *   nowhere to go
 */
HtmxNode *
axis_web_pager_cursor_new(
	const gchar *first_href,
	const gchar *previous_href,
	const gchar *next_href
);

/* The most pages a list's address may ask for by number. */
#define AXIS_WEB_LIST_PAGE_MAX 100000

/**
 * axis_web_list_page_asked:
 * @request: the request
 *
 * The page a list's address asks for ("page=3"): the number, 1 to
 * %AXIS_WEB_LIST_PAGE_MAX.  What is not a number, is 0 or is larger is the
 * first page, as a list answers an address it does not read.
 *
 * Returns: the page, from 1
 */
guint
axis_web_list_page_asked(HtmxRequest *request);

/* The address as a link: the path and its query, escaped. */
gchar *
axis_web_list_href(const AxisWebListAddress *address);

/**
 * axis_web_list_bar_new:
 * @address: the list's address now
 * @what: what is filtered, for the box's label ("films")
 * @sorts: (nullable): the orders the list offers, or %NULL for a list of
 *   one order
 * @found: the page has an entry
 *
 * The filter line: the name box, the list's other filters and one button (a
 * GET form that keeps the state, the order and the view), and the orders and
 * the views, each a link, the current one marked as a tab is.  With a filter
 * set and something found, a line says what the list is filtered by, with
 * "Clear filters"; axis_web_list_nothing_new() says it when nothing is.
 */
HtmxNode *
axis_web_list_bar_new(
	const AxisWebListAddress *address,
	const gchar              *what,
	const AxisWebSort        *sorts,
	gboolean                  found
);

/* Whether the name or another filter narrows the list. */
gboolean
axis_web_list_is_filtered(const AxisWebListAddress *address);

/* The empty state of a list that is filtered: that no @what ("movies") fit,
 * by what it is filtered, and "Clear filters". */
HtmxNode *
axis_web_list_nothing_new(
	const AxisWebListAddress *address,
	const gchar              *what
);

/**
 * axis_web_list_letters_new:
 * @address: the list's address now, with its @per_page
 * @letters: where each letter begins in the list as it is filtered
 *
 * The row of letters, '#' and A to Z: each a plain link to the page its
 * first entry is on, in the same state, filter, order and view; one with no
 * entry is shown and is no link.  One line, which scrolls sideways where it
 * does not fit.
 *
 * Returns: (transfer full) (nullable): a <nav>, or %NULL when no letter has
 *   an entry (an empty list, or an order that is not by letter)
 */
HtmxNode *
axis_web_list_letters_new(
	const AxisWebListAddress *address,
	const AxisMetaLetters    *letters
);

/**
 * axis_web_list_tab_new:
 *
 * One state tab: its words and its count, linking to the list in that state
 * (@state %NULL: every state), the page and cursor left behind.
 *
 * Returns: (transfer full): an <li>
 */
HtmxNode *
axis_web_list_tab_new(
	const AxisWebListAddress *address,
	const gchar              *state,
	const gchar              *label,
	guint                     count
);

/**
 * axis_web_list_foot_new:
 * @matching: how many titles the list holds with its filters
 * @shown: how many are on this page
 * @noun: one title ("film"), @nouns: several ("films")
 * @next, @previous: (nullable): the cursors of the neighbouring pages
 *
 * The count ("5,000 films") and the pager.  With @address's @page and
 * @per_page set, the pages are numbered (the number of pages is @matching
 * over @per_page); without, the pager is First, Previous and Next by the
 * cursors @next and @previous.
 */
HtmxNode *
axis_web_list_foot_new(
	const AxisWebListAddress *address,
	guint                     matching,
	guint                     shown,
	const gchar              *noun,
	const gchar              *nouns,
	const gchar              *next,
	const gchar              *previous
);

G_END_DECLS

#endif /* AXIS_WEB_TITLES_H */
