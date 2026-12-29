/*
 * axis-meta-book.h - the books part of a provider's answer: a work's
 * people, its editions and its own facts; ISBNs
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A book is a title of the kind book (AxisMetaTitle): one work, never an
 * edition (add-books-module).  What no title column holds is here, carried
 * by the title (AxisMetaTitle.book) and stored by the metadata layer in the
 * same transaction as the title (meta_book_* tables, books_catalogue): the
 * people in order with their roles, the editions as evidence (each with its
 * ISBNs, language and format family), the work's places in series
 * (books_hardcover), and the work's subtitle, the precision of its first
 * publication date and whether the provider marks it a compilation or a
 * part of a book.
 *
 * Provider data is untrusted: a provider builds this part with the cleaning
 * helpers of meta/axis-meta-model.h, and axis_meta_book_check() looks at it
 * whole before anything is stored.  GLib only, no I/O.
 */

#ifndef AXIS_META_BOOK_H
#define AXIS_META_BOOK_H

#include <glib.h>

#include "meta/axis-meta-model.h"

G_BEGIN_DECLS

/* Limits on one answer's books part. */
#define AXIS_META_BOOK_MAX_CREDITS   20
#define AXIS_META_BOOK_MAX_EDITIONS  200
#define AXIS_META_BOOK_MAX_KEYS      8
#define AXIS_META_BOOK_MAX_SERIES    10

/* The largest number a place in a series may have (meta_book_series_member). */
#define AXIS_META_BOOK_MAX_POSITION  99999

/* The identifier scheme of an edition's ISBN (AxisMetaExternalId, a lookup
 * by axis_meta_find()): ISBN-13 only, the form every ISBN-10 is made into. */
#define AXIS_META_ISBN_SCHEME "isbn"

/**
 * AxisMetaDatePrecision:
 * @AXIS_META_DATE_UNKNOWN: no date is known
 * @AXIS_META_DATE_DAY: the date is a day
 * @AXIS_META_DATE_MONTH: only the month is known; the date is its first day
 * @AXIS_META_DATE_YEAR: only the year is known; the date is its 1st of
 *   January
 *
 * How precise a book's first publication date is.  A work dated to a month
 * or a year is out from the first day of it.
 */
typedef enum
{
	AXIS_META_DATE_UNKNOWN = 0,
	AXIS_META_DATE_DAY,
	AXIS_META_DATE_MONTH,
	AXIS_META_DATE_YEAR
} AxisMetaDatePrecision;

/* "day", "month", "year"; %NULL for unknown. */
const gchar *
axis_meta_date_precision_to_string(AxisMetaDatePrecision precision);

/* Unknown for anything else. */
AxisMetaDatePrecision
axis_meta_date_precision_from_string(const gchar *text);

/**
 * AxisMetaBookCredit:
 * @key: the provider's own key of the person ("OL23A"; axis_meta_id_valid()
 *   in the provider's scheme), or %NULL when it gives none
 * @name: the name as the provider gives it, cleaned
 * @role: "author", "editor", "translator", "illustrator" or "contributor"
 *
 * One of a work's people.  The order of the list is the provider's: the
 * first author is the one a book is filed under.
 */
typedef struct
{
	gchar *key;
	gchar *name;
	gchar *role;
} AxisMetaBookCredit;

/**
 * AxisMetaBookEdition:
 * @key: the provider's own key of the edition ("OL7M"), or %NULL
 * @isbn13: its ISBN-13 (axis_meta_isbn13_valid()), the form of an ISBN-10
 *   too; %NULL when it has none
 * @isbn10: its ISBN-10 as the provider gives it, when it gives one
 * @asin: an Amazon identifier (ten letters and digits), or %NULL
 * @title: the title as printed, cleaned, or %NULL
 * @language: an ISO 639 code (two or three lower-case letters), or %NULL
 * @format: "ebook", "print" or "audio", or %NULL when the provider does not
 *   say
 * @publisher: cleaned, or %NULL
 * @date: "YYYY-MM-DD" at @precision's first day, or %NULL
 * @precision: of @date
 * @cover_ref: a cover of this edition as its provider refers to it, or
 *   %NULL: only in an answer about the one edition, and not stored with it
 *   (it is the work's when the work has none)
 *
 * One edition of a work: evidence for matching and identification only.
 * No edition is followed, searched for or chosen.  An edition needs @key or
 * @isbn13.
 */
typedef struct
{
	gchar                 *key;
	gchar                 *isbn13;
	gchar                 *isbn10;
	gchar                 *asin;
	gchar                 *title;
	gchar                 *language;
	gchar                 *format;
	gchar                 *publisher;
	gchar                 *date;
	AxisMetaDatePrecision  precision;
	gchar                 *cover_ref;
} AxisMetaBookEdition;

/**
 * AxisMetaBookSeries:
 * @key: the provider's own key of the series (axis_meta_id_valid() in its
 *   scheme), or %NULL when it gives none
 * @name: the series' name, cleaned
 * @works: how many works the provider counts in the series (its main
 *   books), or -1 when it does not say
 * @position: (nullable): the work's place as the provider writes it,
 *   normalised (axis_meta_book_position_valid()): "3", "2.5", "0", "1-3" for
 *   a compilation; %NULL when it is not numbered
 * @main: a main book of the series: a whole-number place, and the work is
 *   neither a compilation nor a part of a book
 *
 * A work's place in a series (meta_book_series_member).
 */
typedef struct
{
	gchar    *key;
	gchar    *name;
	gint      works;
	gchar    *position;
	gboolean  main;
} AxisMetaBookSeries;

/**
 * AxisMetaBook:
 * @credits: (element-type AxisMetaBookCredit) (nullable): the work's people
 *   in the provider's order; %NULL when the answer did not include them, so
 *   that the stored ones are kept
 * @editions: (element-type AxisMetaBookEdition) (nullable): editions the
 *   answer names; %NULL for none.  Stored editions are added to, never
 *   removed by an answer
 * @subtitle: (nullable): the work's subtitle, apart from its title
 * @precision: of the title's release_date (its first publication); YEAR
 *   with no date when only the year is known
 * @compilation: the provider marks it a compilation (an omnibus, a box set)
 * @partial: the provider marks it a part of a book (a serial's part)
 * @series: (element-type AxisMetaBookSeries) (nullable): the work's places
 *   in series, each series once; %NULL when the answer did not say, so that
 *   the stored ones are kept (an empty list: in none)
 * @series_partial: the answer gave places that are not in @series (of a
 *   shape Axis does not read, or past the most it keeps): the places stored
 *   are added to and updated by @series, and none is taken away, as
 *   editions are
 */
typedef struct _AxisMetaBook
{
	GPtrArray             *credits;
	GPtrArray             *editions;
	gchar                 *subtitle;
	AxisMetaDatePrecision  precision;
	gboolean               compilation;
	gboolean               partial;
	GPtrArray             *series;
	gboolean               series_partial;
} AxisMetaBook;

AxisMetaBook *
axis_meta_book_new(void);

void
axis_meta_book_free(AxisMetaBook *book);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMetaBook, axis_meta_book_free)

void
axis_meta_book_credit_free(AxisMetaBookCredit *credit);

void
axis_meta_book_edition_free(AxisMetaBookEdition *edition);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMetaBookEdition, axis_meta_book_edition_free)

void
axis_meta_book_series_free(AxisMetaBookSeries *series);

/**
 * AxisMetaSeriesList:
 * @series: the series itself: its key, name and count of works (@position
 *   and @main unused)
 * @titles: (element-type AxisMetaTitle): the works the provider lists in
 *   it, brief records, each once, in its order (by place, the most read
 *   first at a place)
 * @places: (element-type AxisMetaBookSeries): parallel to @titles, each
 *   work's place: its @position and whether it is a main book (@main); a
 *   whole-number place given to a work before it is not a main one
 * @cut: the provider's answer stopped at the most Axis asks for, so that a
 *   work stored as a member and not listed now may still be one
 *
 * (add-books-module, stage 4.)  A series with its works, as the follow of
 * a series reads it.
 */
typedef struct
{
	AxisMetaBookSeries *series;
	GPtrArray          *titles;
	GPtrArray          *places;
	gboolean            cut;
} AxisMetaSeriesList;

AxisMetaSeriesList *
axis_meta_series_list_new(void);

void
axis_meta_series_list_free(AxisMetaSeriesList *list);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMetaSeriesList, axis_meta_series_list_free)

/**
 * axis_meta_book_position_of:
 * @number: a place as a number (a provider's float), at least 0 and at most
 *   %AXIS_META_BOOK_MAX_POSITION
 *
 * Returns: (transfer full) (nullable): its text: a whole number without a
 *   fraction ("3"), else with at most three decimals and no trailing zero
 *   ("2.5"); %NULL when it is out of range or not a number
 */
gchar *
axis_meta_book_position_of(gdouble number);

/* Whether @position is a place as stored: a number of 1 to 5 digits with an
 * optional fraction of 1 to 3, or two such joined by '-' ("1-3"), the second
 * not below the first. */
gboolean
axis_meta_book_position_valid(const gchar *position);

/* Whether @position is a whole number ("3", not "2.5" or "1-3"). */
gboolean
axis_meta_book_position_whole(const gchar *position);

/* Adds a credit (copies), when @name is not empty after cleaning and @role
 * is one of the five; returns whether it was added. */
gboolean
axis_meta_book_add_credit(
	AxisMetaBook *book,
	const gchar  *key,
	const gchar  *name,
	const gchar  *role
);

/* Whether @role is one of the five a credit may have. */
gboolean
axis_meta_book_role_valid(const gchar *role);

/* "ebook", "print" or "audio". */
gboolean
axis_meta_book_format_valid(const gchar *format);

/**
 * axis_meta_book_check:
 * @book: the books part of an answer
 * @provider: the provider's name (the scheme of its keys)
 * @problem: (out) (optional) (transfer full): why not
 *
 * Within its limits: at most %AXIS_META_BOOK_MAX_CREDITS people, each with
 * a clean name, a role and a valid key or none; at most
 * %AXIS_META_BOOK_MAX_EDITIONS editions, each with a key or an ISBN-13,
 * valid ISBNs, dates, codes and clean texts, and no ISBN-13 or key twice; a
 * clean subtitle; at most %AXIS_META_BOOK_MAX_SERIES series, each with a
 * clean name, a valid key or none, a valid place or none, and no key twice.
 *
 * Returns: %TRUE if it may be stored
 */
gboolean
axis_meta_book_check(
	const AxisMetaBook  *book,
	const gchar         *provider,
	gchar              **problem
);

/* ── ISBNs ──────────────────────────────────────────────────────── */

/* Thirteen digits, starting 978 or 979, with the right check digit. */
gboolean
axis_meta_isbn13_valid(const gchar *isbn);

/* Nine digits and a check digit (a digit or 'X'), the right one. */
gboolean
axis_meta_isbn10_valid(const gchar *isbn);

/**
 * axis_meta_isbn13_of:
 * @text: (nullable): what was typed or given: an ISBN-10 or an ISBN-13,
 *   with or without hyphens and spaces, an "ISBN" in front allowed
 *
 * Returns: (transfer full) (nullable): its ISBN-13 (an ISBN-10 made into
 *   one), or %NULL when it is not a valid ISBN; at most 40 bytes are looked
 *   at
 */
gchar *
axis_meta_isbn13_of(const gchar *text);

/* The ISBN-10 of an ISBN-13 that starts 978, or %NULL. */
gchar *
axis_meta_isbn10_of(const gchar *isbn13);

/* ── A search by words ──────────────────────────────────────────── */

/**
 * axis_meta_book_words:
 * @text: (nullable): a title, a name, or what was typed
 *
 * @text folded for comparing: lower case, accents taken off, every run of
 * characters that are neither letters nor digits one space, no space at
 * either end.  At most 1024 bytes of @text are looked at.
 *
 * Returns: (transfer full) (nullable): the words, or %NULL when there are
 *   none
 */
gchar *
axis_meta_book_words(const gchar *text);

/**
 * axis_meta_book_by_author:
 * @title: a book
 * @words: what was searched for, folded (axis_meta_book_words())
 *
 * Whether one of @title's authors (credits of the role "author") has a name
 * with every word of @words in it: "example" and "ann example" are words of
 * Ann Example's name, "ann other" are not.
 */
gboolean
axis_meta_book_by_author(
	const AxisMetaTitle *title,
	const gchar         *words
);

/**
 * axis_meta_book_merge_search:
 * @text: what was searched for
 * @by_title: (transfer full): one page of the provider's search by every
 *   field (titles, authors, series), in its order
 * @by_author: (transfer full) (nullable): the same page of its search of
 *   the authors' names alone, most read first
 *
 * One page of a search of books, as Axis shows it: the works whose title is
 * @text, then the works of an author whose name has every word of @text
 * (from @by_author, most read first), then the rest of @by_title, leaving
 * out the works of such an author (they are on a page of @by_author: so a
 * work is on one page only, and an author's works are all there, most read
 * first, across the pages).  A work is once on the page.  At most
 * %AXIS_META_MAX_RESULTS titles.
 *
 * Returns: (transfer full) (element-type AxisMetaTitle): the page
 */
GPtrArray *
axis_meta_book_merge_search(
	const gchar *text,
	GPtrArray   *by_title,
	GPtrArray   *by_author
);

G_END_DECLS

#endif /* AXIS_META_BOOK_H */
