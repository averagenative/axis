/*
 * axis-meta-hardcover-parse.h - Hardcover's GraphQL answers read into the
 * model: a work with its people, editions and series, a search's ids, brief
 * records, and the work of an ISBN
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, task 1.3.)  The answers are those of the documents in
 * axis-meta-hardcover.c, and they are read strictly: every field asked for
 * must be there with the type Axis reads (a string, a number, a boolean, an
 * object or a list, or null where the schema allows it), and an answer of
 * another shape fails whole with %AXIS_META_ERROR_UNREADABLE, so that
 * nothing of it is stored and the stored work stands.  A value of the right
 * type that is not usable (an ISBN with a wrong check digit, a language that
 * is not a code) is left out, as a provider's untrusted data always is.  An
 * answer with GraphQL "errors" fails the same way, and no text of the
 * answer goes into a message.  The assumptions are in
 * axis-meta-hardcover-assumed.h.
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
 * axis_meta_hardcover_parse_work:
 * @id: the book's id that was asked for
 * @title: (out) (transfer full): the work as a full record
 * @canonical: (out): the id of the work this one was merged into (its
 *   canonical_id), or 0: the caller asks for that one instead, once
 *
 * The answer {"data": {"books_by_pk": {...}}}; a books_by_pk of null fails
 * with %AXIS_META_ERROR_NOT_FOUND.
 */
gboolean
axis_meta_hardcover_parse_work(
	const gchar    *text,
	gsize           length,
	const gchar    *id,
	AxisMetaTitle **title,
	gint64         *canonical,
	GError        **error
);

/* The answer {"data": {"search": {"ids": [...], "results": {"found": n,
 * ...}}}}: the books' ids in order (each once, at most
 * %AXIS_META_MAX_RESULTS), integers or strings of digits; and *@found, how
 * many books the whole search has (results.found; -1 when results is null
 * or has no whole number "found": the count is not needed to read the
 * page). */
gboolean
axis_meta_hardcover_parse_search(
	const gchar  *text,
	gsize         length,
	GArray      **ids,
	gint64       *found,
	GError      **error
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
 * too), as brief records (detail %FALSE). */
gboolean
axis_meta_hardcover_parse_books(
	const gchar  *text,
	gsize         length,
	GArray       *ids,
	GPtrArray   **titles,
	GError      **error
);

/* The answer {"data": {"editions": [{"book_id": N}, ...]}} to an ISBN's
 * lookup: the work of its first edition, or 0 when there is none. */
gboolean
axis_meta_hardcover_parse_isbn(
	const gchar  *text,
	gsize         length,
	gint64       *book_id,
	GError      **error
);

/* (add-books-module, stage 4.)  The answer {"data": {"book_series": [...]}}
 * to the works of the series @key (assumption 13): each entry a place
 * (position, details, compilation), the series (id, name,
 * primary_books_count) and the book (a brief record).  Every entry must be
 * of the series @key.  A book merged into another, or of no title, is left
 * out; a book listed twice is read once.  No entry at all, or none with a
 * book that is kept, fails with %AXIS_META_ERROR_NOT_FOUND, so that a
 * series is never read as empty. */
gboolean
axis_meta_hardcover_parse_series(
	const gchar          *text,
	gsize                 length,
	const gchar          *key,
	AxisMetaSeriesList  **list,
	GError              **error
);

/* (Stage 5.)  The answer {"data": {"contributions": [...]}} to a page of an
 * author's books (assumption 14): each entry the contribution's role and
 * the book, a brief record with its editions' ids and languages.  The works
 * the author wrote (no role, or "Author"), each once, in the answer's order;
 * *@entries: how many entries the answer had (a full page has more after
 * it). */
gboolean
axis_meta_hardcover_parse_author_works(
	const gchar  *text,
	gsize         length,
	GPtrArray   **titles,
	guint        *entries,
	GError      **error
);

G_END_DECLS

#endif /* AXIS_META_HARDCOVER_PARSE_H */
