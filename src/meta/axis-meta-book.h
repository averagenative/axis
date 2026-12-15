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
 * ISBNs, language and format family), and the work's subtitle, the precision
 * of its first publication date and whether the provider marks it a
 * compilation or a part of a book.
 *
 * Provider data is untrusted: a provider builds this part with the cleaning
 * helpers of meta/axis-meta-model.h, and axis_meta_book_check() looks at it
 * whole before anything is stored.  GLib only, no I/O.
 */

#ifndef AXIS_META_BOOK_H
#define AXIS_META_BOOK_H

#include <glib.h>

G_BEGIN_DECLS

/* Limits on one answer's books part. */
#define AXIS_META_BOOK_MAX_CREDITS   20
#define AXIS_META_BOOK_MAX_EDITIONS  200
#define AXIS_META_BOOK_MAX_KEYS      8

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
} AxisMetaBookEdition;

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
 */
typedef struct _AxisMetaBook
{
	GPtrArray             *credits;
	GPtrArray             *editions;
	gchar                 *subtitle;
	AxisMetaDatePrecision  precision;
	gboolean               compilation;
	gboolean               partial;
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
 * clean subtitle.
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

G_END_DECLS

#endif /* AXIS_META_BOOK_H */
