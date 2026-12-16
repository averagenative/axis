/*
 * axis-meta-openlibrary-parse.h - Open Library's answers, read into the
 * metadata model
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Pure functions over the bytes of an answer (no I/O), so that they can be
 * fuzzed (tests/fuzz/fuzz-meta-openlibrary.c).  The shapes read are those
 * of Open Library's public API as documented and as answered on 2026-12-15
 * (tests/fixtures/openlibrary/README.md): a search (/search.json), a work
 * (/works/OL...W.json), a work's editions (/works/OL...W/editions.json) and
 * an edition (/books/OL...M.json, where /isbn/<ISBN>.json redirects).  Every
 * reader is strict about what it uses and ignores the rest: an answer whose
 * top is not an object, or that does not name what was asked for, is
 * refused with %AXIS_META_ERROR_UNREADABLE; a member of an unexpected type
 * is left out.  Every text is cleaned and cut to its limit.
 */

#ifndef AXIS_META_OPENLIBRARY_PARSE_H
#define AXIS_META_OPENLIBRARY_PARSE_H

#include <glib.h>

#include "meta/axis-meta-book.h"
#include "meta/axis-meta-model.h"

G_BEGIN_DECLS

/* The provider's name, and the scheme of its keys. */
#define AXIS_META_OPENLIBRARY_NAME "openlibrary"

/* How many editions of a work are asked for and read. */
#define AXIS_META_OPENLIBRARY_EDITIONS 50

/* How many results of a search are read. */
#define AXIS_META_OPENLIBRARY_RESULTS 20

/**
 * axis_meta_openlibrary_key_valid:
 * @key: "OL" and 1 to 12 digits and @kind ('W' a work, 'M' an edition,
 *   'A' an author)
 *
 * Returns: whether it is one of Open Library's keys of that kind
 */
gboolean
axis_meta_openlibrary_key_valid(
	const gchar *key,
	gchar        kind
);

/* The key in a path such as "/works/OL1W" (@prefix "/works/"), when it is
 * a valid key of @kind; %NULL otherwise. */
gchar *
axis_meta_openlibrary_key_of(
	const gchar *path,
	const gchar *prefix,
	gchar        kind
);

/* Whether @ref is a cover reference this provider makes ("/b/id/" and 1 to
 * 12 digits). */
gboolean
axis_meta_openlibrary_cover_ref_valid(const gchar *ref);

/**
 * axis_meta_openlibrary_date:
 * @text: a date as Open Library's records give it, free text: "2005",
 *   "March 2005", "March 3, 2005", "3 March 2005", "2005-03-03"; a text
 *   with one year in it and nothing that reads as a date is that year
 * @date: (out) (transfer full): "YYYY-MM-DD" at the first day of its
 *   precision
 * @precision: (out): day, month or year
 *
 * Returns: %FALSE (and nothing set) when no date can be read
 */
gboolean
axis_meta_openlibrary_date(
	const gchar            *text,
	gchar                 **date,
	AxisMetaDatePrecision  *precision
);

/* The format family of a physical_format text: "ebook", "audio" or
 * "print"; %NULL for an empty one. */
const gchar *
axis_meta_openlibrary_format_of(const gchar *physical_format);

/**
 * axis_meta_openlibrary_parse_search:
 * @titles: (out) (transfer full) (element-type AxisMetaTitle): the works
 *   found, as brief records with their people, at most
 *   %AXIS_META_OPENLIBRARY_RESULTS, each once
 * @found: (out): how many works the whole search has (numFound), or -1
 *   when the answer does not say
 */
gboolean
axis_meta_openlibrary_parse_search(
	const gchar  *data,
	gsize         length,
	GPtrArray   **titles,
	gint64       *found,
	GError      **error
);

/**
 * axis_meta_openlibrary_parse_work:
 * @id: the work's key that was asked for ("OL1W"); the answer must name it
 * @title: (out) (transfer full): the work's full record, without its people
 *   (axis_meta_openlibrary_parse_people()) and editions
 */
gboolean
axis_meta_openlibrary_parse_work(
	const gchar     *data,
	gsize            length,
	const gchar     *id,
	AxisMetaTitle  **title,
	GError         **error
);

/**
 * axis_meta_openlibrary_parse_people:
 * @id: the work's key; the search's first result must be it
 * @title: the work's record: gains its people in order, and its first
 *   publication's year when it has no date
 *
 * Reads a search by the work's key (q=key:/works/OL1W), which names the
 * work's authors with their keys.  A search that does not find the work
 * leaves @title as it is.
 */
gboolean
axis_meta_openlibrary_parse_people(
	const gchar    *data,
	gsize           length,
	const gchar    *id,
	AxisMetaTitle  *title,
	GError        **error
);

/**
 * axis_meta_openlibrary_parse_editions:
 * @editions: (out) (transfer full) (element-type AxisMetaBookEdition): the
 *   editions of the answer that have a key or an ISBN, each once, at most
 *   %AXIS_META_OPENLIBRARY_EDITIONS
 */
gboolean
axis_meta_openlibrary_parse_editions(
	const gchar  *data,
	gsize         length,
	GPtrArray   **editions,
	GError      **error
);

/**
 * axis_meta_openlibrary_parse_edition:
 * @edition: (out) (transfer full): the edition
 * @work: (out) (transfer full): the key of the work it belongs to
 *
 * Returns: %FALSE when the answer is no edition with a key and a work
 */
gboolean
axis_meta_openlibrary_parse_edition(
	const gchar           *data,
	gsize                  length,
	AxisMetaBookEdition  **edition,
	gchar                **work,
	GError               **error
);

G_END_DECLS

#endif /* AXIS_META_OPENLIBRARY_PARSE_H */
