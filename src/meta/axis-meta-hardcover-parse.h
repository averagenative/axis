/*
 * axis-meta-hardcover-parse.h - Hardcover's GraphQL answers read into the
 * model: a work with its people, editions and series, a search's ids, brief
 * records, and the work of an ISBN
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, task 1.3.)  The answers are those of the documents in
 * axis-meta-hardcover.c, and they are read strictly: every field asked for
 * must be there with the type Axis reads (a string, a number, a boolean, an
 * object or a list, or null where the schema allows it).  An answer whose
 * frame is of another shape (not JSON, no data, no list where one must be,
 * the work asked for not of the shape Axis reads) fails whole with
 * %AXIS_META_ERROR_UNREADABLE, so that nothing of it is stored and the
 * stored work stands.  An entry of a list that is not of that shape, or
 * that axis_meta_title_check() refuses (a book of a list, an edition or a
 * place in a series of a work, an id of a search), is left out with its
 * reason (AxisMetaHardcoverLeftOut), and the rest of the answer is read; a
 * list of which every entry is left out is no list Axis can read, and fails
 * as above.  A book is read with its people whole or not at all: they are
 * what it is matched and filed by.  A value of the right type that is not
 * usable (an ISBN with a wrong check digit, a language that is not a code)
 * is left out, as a provider's untrusted data always is.  An answer with
 * GraphQL "errors" fails as axis_meta_json_graphql_refused() says (the
 * question no longer fits: unreadable; anything else: not answered), and
 * no text of the answer but the first error's cleaned message goes into a
 * message.  The reasons name the fields in Axis's own words.  The
 * assumptions are in axis-meta-hardcover-assumed.h ("design.md", "Reading
 * Hardcover's answers").
 *
 * GLib only, no I/O: tests/fuzz/fuzz-meta-hardcover.c reads every function
 * here.
 */

#ifndef AXIS_META_HARDCOVER_PARSE_H
#define AXIS_META_HARDCOVER_PARSE_H

#include <glib.h>

#include "meta/axis-meta-book.h"
#include "meta/axis-meta-model.h"

G_BEGIN_DECLS

/* The provider's name: its scheme, and its settings' part. */
#define AXIS_META_HARDCOVER_NAME  "hardcover"
#define AXIS_META_HARDCOVER_LABEL "Hardcover"

/* A Hardcover id as text: 1 to 12 digits, not starting with 0. */
gboolean
axis_meta_hardcover_id_valid(const gchar *id);

/**
 * AxisMetaHardcoverLeftOut:
 * @count: how many entries of the answer's lists were left out
 * @works: of them, how many were works of a list (a book of a search, of a
 *   series or of an author), not an edition, a place or an id: a list of
 *   works with one left out is not whole
 * @why: (nullable): why the first one was, in Axis's own words ("the
 *   compilation of a book is not true or false"), safe to log and show
 * @id: the first one's own Hardcover id, 0 when it has none Axis could read
 *
 * What a reader left out of an answer it read (each reader adds to it; a
 * caller clears it with axis_meta_hardcover_left_out_clear()).  Every
 * reader takes %NULL when the caller does not want to know.
 */
typedef struct
{
	guint   count;
	guint   works;
	gchar  *why;
	gint64  id;
} AxisMetaHardcoverLeftOut;

void
axis_meta_hardcover_left_out_clear(AxisMetaHardcoverLeftOut *left);

/**
 * axis_meta_hardcover_parse_work:
 * @id: the book's id that was asked for
 * @title: (out) (transfer full): the work as a full record
 * @canonical: (out): the id of the work this one was merged into (its
 *   canonical_id), or 0: the caller asks for that one instead, once
 * @left: (nullable): what of its editions and its places in series was
 *   left out
 *
 * The answer {"data": {"books_by_pk": {...}}}; a books_by_pk of null fails
 * with %AXIS_META_ERROR_NOT_FOUND.  The work itself, its people and its
 * lists are the frame: one of another shape fails the answer.  A place in a
 * series left out marks the work's places partial
 * (AxisMetaBook.series_partial), so that storing them takes none away.
 */
gboolean
axis_meta_hardcover_parse_work(
	const gchar               *text,
	gsize                      length,
	const gchar               *id,
	AxisMetaTitle            **title,
	gint64                    *canonical,
	AxisMetaHardcoverLeftOut  *left,
	GError                   **error
);

/* The answer {"data": {"search": {"ids": [...], "results": {"found": n,
 * ...}}}}: the books' ids in order (each once, at most
 * %AXIS_META_MAX_RESULTS), integers or strings of digits; and *@found, how
 * many books the whole search has (results.found; -1 when results is null
 * or has no whole number "found": the count is not needed to read the
 * page).  An id that is not one is left out (@left). */
gboolean
axis_meta_hardcover_parse_search(
	const gchar               *text,
	gsize                      length,
	GArray                   **ids,
	gint64                    *found,
	AxisMetaHardcoverLeftOut  *left,
	GError                   **error
);

/* A cover's address in an answer (image.url) as the image reference Axis
 * keeps: its path, when it is https on the image host of assumption 12, with
 * no user, port, query or fragment, and a path that
 * axis_meta_image_ref_valid() takes; else %NULL (the work has no cover of
 * Hardcover's). */
gchar *
axis_meta_hardcover_image_ref(const gchar *url);

/* The answer {"data": {"books": [...]}} to the brief records of @ids: the
 * works in the order of @ids (one not answered left out, a merged duplicate
 * too), as brief records (detail %FALSE).  Every book of the answer is
 * read, asked for or not: one of another shape, of no title, or one that
 * axis_meta_title_check() refuses is left out (@left), whichever list of
 * ids it is read for. */
gboolean
axis_meta_hardcover_parse_books(
	const gchar               *text,
	gsize                      length,
	GArray                    *ids,
	GPtrArray                **titles,
	AxisMetaHardcoverLeftOut  *left,
	GError                   **error
);

/* The answer {"data": {"editions": [{"book_id": N}, ...]}} to an ISBN's
 * lookup: the work of its first edition, or 0 when there is none.  An
 * edition of another shape is left out (@left). */
gboolean
axis_meta_hardcover_parse_isbn(
	const gchar               *text,
	gsize                      length,
	gint64                    *book_id,
	AxisMetaHardcoverLeftOut  *left,
	GError                   **error
);

/* (add-books-module, stage 4.)  The answer {"data": {"book_series": [...]}}
 * to the works of the series @key (assumption 13): each entry a place
 * (position, details, compilation), the series (id, name,
 * primary_books_count) and the book (a brief record).  Every entry must be
 * of the series @key.  A book merged into another is not listed; an entry
 * of another shape, or a book of no title, is left out (@left), and then
 * the list is marked cut (@list->cut), so that no work stored as a member
 * is taken out of the series by this answer; a book listed twice is read
 * once.  No entry at all, or none with a book that is kept, fails with
 * %AXIS_META_ERROR_NOT_FOUND, so that a series is never read as empty; but
 * when an entry was left out and none is kept, the answer is one Axis
 * cannot read (%AXIS_META_ERROR_UNREADABLE), not one that lists none. */
gboolean
axis_meta_hardcover_parse_series(
	const gchar               *text,
	gsize                      length,
	const gchar               *key,
	AxisMetaSeriesList       **list,
	AxisMetaHardcoverLeftOut  *left,
	GError                   **error
);

/* (Stage 5.)  The answer {"data": {"contributions": [...]}} to a page of an
 * author's books (assumption 14): each entry the contribution's role and
 * the book, a brief record with its editions' ids and languages.  The works
 * the author wrote (no role, or "Author"), each once, in the answer's order;
 * *@entries: how many entries the answer had, those left out too (a full
 * page has more after it).  An entry or a book of another shape, or a book
 * of no title, is left out (@left); an edition of another shape is left out
 * of its book's languages. */
gboolean
axis_meta_hardcover_parse_author_works(
	const gchar               *text,
	gsize                      length,
	GPtrArray                **titles,
	guint                     *entries,
	AxisMetaHardcoverLeftOut  *left,
	GError                   **error
);

G_END_DECLS

#endif /* AXIS_META_HARDCOVER_PARSE_H */
