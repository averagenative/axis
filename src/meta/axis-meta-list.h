/*
 * axis-meta-list.h - a page of a module's titles, cut by the database: the
 * orders of the collection pages, and where each letter begins
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The collection pages (Movies, TV, Books, Music) offer the same orders and
 * the same row of letters.  A module hands axis_meta_list_cut() a statement
 * that gives its entries with what they are sorted by; the counts by state,
 * the order, the letters and the page are worked out in one statement, and
 * only the page's entries come back.  (The movies' own statement, which
 * reads its orders from indexes, is axis-movies-list.c; it takes the letters
 * by the same rule.)
 */

#ifndef AXIS_META_LIST_H
#define AXIS_META_LIST_H

#include <glib.h>

#include "db/axis-db-conn.h"
#include "db/axis-db-pool.h"

G_BEGIN_DECLS

/**
 * AxisMetaListSort:
 * @AXIS_META_LIST_TITLE: by title, A to Z, then year
 * @AXIS_META_LIST_BY: by who made it (an album's artist, a book's author),
 *   then year, then title; without one last
 * @AXIS_META_LIST_RECENT: what came into the library last first; then what
 *   never came, the last added first
 * @AXIS_META_LIST_NEWEST: the last released first, no date last, then by
 *   title; one of which only the year is known counts from its first day
 * @AXIS_META_LIST_OLDEST: the first released first, no date last, then by
 *   title
 * @AXIS_META_LIST_SIZE: the largest on disk first, then by title
 */
typedef enum
{
	AXIS_META_LIST_TITLE,
	AXIS_META_LIST_BY,
	AXIS_META_LIST_RECENT,
	AXIS_META_LIST_NEWEST,
	AXIS_META_LIST_OLDEST,
	AXIS_META_LIST_SIZE
} AxisMetaListSort;

/* The letters of the row: '#' (what begins with no letter A to Z: a digit, a
 * sign, another alphabet), then A to Z. */
#define AXIS_META_LETTERS_N 27

/**
 * AxisMetaLetters:
 * @first: the place in the order, from 1, of the first entry of each letter;
 *   0 for a letter with none
 */
typedef struct
{
	guint first[AXIS_META_LETTERS_N];
} AxisMetaLetters;

/* The letter of the text @x in SQL: its first character without its accent,
 * a capital; '#' when that is not A to Z.  No leading article is passed over,
 * as the orders pass over none. */
#define AXIS_META_LETTER_SQL(x) \
	"CASE WHEN upper(left(normalize(left(" x ", 1), NFD), 1)) COLLATE \"C\" BETWEEN 'A' AND 'Z'" \
	" THEN upper(left(normalize(left(" x ", 1), NFD), 1)) ELSE '#' END"

/* The day a title came out in SQL, of its date and its year (both nullable):
 * the date, or where only the year is known its first day. */
#define AXIS_META_RELEASED_SQL(date, year) \
	"coalesce(" date ", make_date(nullif(" year ", 0), 1, 1))"

/* Notes that the first entry of @letter ("#", "A") has the place @first. */
void
axis_meta_letters_set(
	AxisMetaLetters *letters,
	const gchar     *letter,
	gint64           first
);

/**
 * AxisMetaListQuery:
 * @states: (nullable): a text[] of the states listed, or %NULL for all
 * @sort: the order
 * @skip: how many entries are passed before the page
 * @limit: the page's size
 * @after, @before: the id of the entry the page follows, or comes before,
 *   in place of @skip; 0 for none.  One that is not listed: the first page
 */
typedef struct
{
	const gchar      *states;
	AxisMetaListSort  sort;
	guint             skip;
	guint             limit;
	gint64            after;
	gint64            before;
} AxisMetaListQuery;

/**
 * AxisMetaListCut:
 * @ids, @sizes: (element-type gint64): the page's entries in order, and the
 *   size of each on disk
 * @start: the place of the page's first entry, from 1; 0 for an empty page
 * @matching: how many entries the list holds in the states asked for
 * @counts: a state's name -> how many entries are in it (GUINT_TO_POINTER),
 *   whatever states were asked for
 * @letters: with an order by title or by who made it, where each letter
 *   begins
 */
typedef struct
{
	GArray          *ids;
	GArray          *sizes;
	guint            start;
	guint            matching;
	GHashTable      *counts;
	AxisMetaLetters  letters;
} AxisMetaListCut;

void
axis_meta_list_cut_clear(AxisMetaListCut *cut);

/**
 * axis_meta_list_cut:
 * @entries: a SELECT that gives, for every entry the name filter keeps, the
 *   columns id (bigint, unique), st (text, its state), title (text), year
 *   (integer, nullable), released (date, nullable: the day it came out,
 *   AXIS_META_RELEASED_SQL()), came (timestamptz, nullable: when it came
 *   into the library), added (timestamptz), size (bigint) and made_by (text,
 *   nullable)
 * @params: (array length=n_params): the parameters of @entries
 * @cut: (out caller-allocates): the page; clear it
 *
 * One statement, whatever the number of entries.
 */
gboolean
axis_meta_list_cut(
	AxisDbConn               *conn,
	const gchar              *entries,
	const gchar *const       *params,
	guint                     n_params,
	const AxisMetaListQuery  *query,
	AxisMetaListCut          *cut,
	GError                  **error
);

/* "{1,2,3}" of @ids (gint64), for a bigint[] parameter. */
gchar *
axis_meta_list_ids(const GArray *ids);

/**
 * axis_meta_list_read_ids:
 * @sql: a statement whose first column is a stored title's id
 * @ids: (out) (transfer full) (element-type gint64): its ids, in order
 *
 * For a module's part of the search of the library
 * (axis_web_add_title_finder()).
 */
gboolean
axis_meta_list_read_ids(
	AxisDbPool          *pool,
	const gchar         *sql,
	guint                n_params,
	const gchar *const  *params,
	GArray             **ids,
	GError             **error
);

/* ── The filters ────────────────────────────────────────────────── */

/**
 * AxisMetaListFilter:
 * @genre: (nullable): only titles of this genre, as it is stored
 * @decade: only titles whose year is one of the ten from this on (1990);
 *   0 for any
 * @author: (nullable): only books with an author whose name contains this
 * @series: (nullable): only books of a series whose name contains this
 * @artist: (nullable): only albums credited to an artist whose name contains
 *   this
 *
 * What a collection page is narrowed to, each by a fact that is stored; the
 * title has to fit all of them.
 */
typedef struct
{
	gchar *genre;
	guint  decade;
	gchar *author;
	gchar *series;
	gchar *artist;
} AxisMetaListFilter;

/* Frees what @filter holds. */
void
axis_meta_list_filter_clear(AxisMetaListFilter *filter);

/* Whether @filter (nullable) keeps any title out. */
gboolean
axis_meta_list_filter_is_set(const AxisMetaListFilter *filter);

/**
 * axis_meta_list_filter_sql:
 * @filter: (nullable): the filters
 * @values: (element-type utf8): the statement's parameters so far, which
 *   the filters' are added to
 * @owned: (element-type utf8): takes what is made for them; it frees it
 *
 * The filters as conditions of a statement, on its title t (meta_title):
 * " AND ..." of those that are set, or "".  The words are this file's own;
 * what is asked for is a parameter, never a part of them.  The text can be
 * used more than once in the statement.
 */
gchar *
axis_meta_list_filter_sql(
	const AxisMetaListFilter *filter,
	GPtrArray                *values,
	GPtrArray                *owned
);

/**
 * AxisMetaListChoices:
 * @genres: (element-type utf8): the genres of a list's titles, A to Z; none
 *   where no provider of theirs gives any
 * @decades: (element-type guint): their decades (1990), the latest first
 */
typedef struct
{
	GPtrArray *genres;
	GArray    *decades;
} AxisMetaListChoices;

void
axis_meta_list_choices_clear(AxisMetaListChoices *choices);

/**
 * axis_meta_list_read_choices:
 * @titles: a SELECT of the ids of the list's titles, without parameters
 * @choices: (out caller-allocates): what they can be narrowed to; clear it
 *
 * One statement.
 */
gboolean
axis_meta_list_read_choices(
	AxisDbPool           *pool,
	const gchar          *titles,
	AxisMetaListChoices  *choices,
	GError              **error
);

G_END_DECLS

#endif /* AXIS_META_LIST_H */
