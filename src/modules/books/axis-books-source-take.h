/*
 * axis-books-source-take.h - what Books takes of a direct source's result,
 * and the source's key blanked out of what it said
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * GLib only, no I/O and no database: linked into the fuzz target of the
 * definitions of direct sources (tests/fuzz/fuzz-book-source.c), which calls
 * these as the module does before it stores a result or a fault.
 */

#ifndef AXIS_BOOKS_SOURCE_TAKE_H
#define AXIS_BOOKS_SOURCE_TAKE_H

#include <glib.h>

#include "indexer/def/axis-def-source.h"

G_BEGIN_DECLS

/* Settles what a source said of @result in Axis's words: its format's name,
 * and its language's code when Axis knows it.  %FALSE for one that states a
 * format that is no ebook's Axis takes (a comic, an audio book, an archive):
 * it is left out, like an indexer's result of another category. */
gboolean
axis_books_source_take_result(AxisDefSourceResult *result);

/* @text (transfer full, nullable) with @key blanked out, in any case of
 * letters (a host that the source made of it is written small): what a
 * source said, or an address that it gave, may hold its key, and no text
 * that is kept or logged does (add-books-module, 12.5).  @text itself for a
 * %NULL @key. */
gchar *
axis_books_source_key_blanked(
	gchar       *text,
	const gchar *key
);

G_END_DECLS

#endif /* AXIS_BOOKS_SOURCE_TAKE_H */
