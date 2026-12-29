/*
 * axis-test-books.h - a stand-in Open Library for the Books module's tests,
 * and the modules the Books module depends on
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The stand-in answers from the made-up fixtures of
 * tests/fixtures/openlibrary: "The Saltmere Ledger" (OL9000001W) by Ann
 * Example, with its paperback (ISBN 9780000000019, OL9000101M), its ebook
 * (9780000000026, OL9000102M) and an audio edition; any search answers the
 * search fixture, but a search of the authors' names alone (author=), which
 * finds nothing, and a search with "gus" in it, which finds the works of
 * the made-up Gus Mockname over two pages of 20 (see axis-test-books.c).
 */

#ifndef AXIS_TEST_BOOKS_H
#define AXIS_TEST_BOOKS_H

#include <glib.h>

#include "axis-test-db.h"
#include "axis-test-plex.h"
#include "core/axis-module.h"
#include "meta/axis-meta.h"

G_BEGIN_DECLS

#define AXIS_TEST_BOOKS_PAPERBACK "9780000000019"
#define AXIS_TEST_BOOKS_EBOOK     "9780000000026"
#define AXIS_TEST_BOOKS_WORK      "OL9000001W"
#define AXIS_TEST_BOOKS_GUS_WORKS 25

typedef struct
{
	AxisTestPlex         *api;
	AxisTestPlex         *images;
	gchar                *api_origin;
	gchar                *image_origin;
	AxisMetaProviderInfo  info;	/* Open Library's, pointed at the stand-ins */
} AxisTestOpenLibrary;

AxisTestOpenLibrary *
axis_test_openlibrary_new(void);

void
axis_test_openlibrary_free(AxisTestOpenLibrary *self);

/* The work OL97<number>W, called @title, found by @isbn, with the cover
 * @work_cover of its own and @edition_cover of that edition (0: none).  Its
 * list of editions is empty and it names nobody. */
void
axis_test_openlibrary_add_work(
	AxisTestOpenLibrary *self,
	guint                number,
	const gchar         *title,
	const gchar         *isbn,
	guint                work_cover,
	guint                edition_cover
);

/* Makes the stored "The Saltmere Ledger" one whose record is Hardcover's
 * and has no cover, which Open Library was not asked for yet. */
void
axis_test_books_lose_cover(AxisTestDb *db);

/* Registers stand-ins of the modules the Books module depends on besides
 * the metadata layer's (indexers, downloads, quality): modules with no
 * pages, settings or jobs. */
void
axis_test_books_register_dependencies(AxisModuleRegistry *registry);

/* An EPUB (a ZIP of stored entries, "mimetype" first) whose package gives
 * @title (nullable), @author (nullable) and the ISBN @isbn (nullable), with
 * the entry @extra (nullable: a name such as META-INF/rights.xml, which
 * locks it) and notes of @pad bytes of @fill, which make it larger than the
 * 10 KiB of a book of an import folder and tell copies apart. */
GByteArray *
axis_test_books_epub(
	const gchar *title,
	const gchar *author,
	const gchar *isbn,
	const gchar *extra,
	gsize        pad,
	gchar        fill
);

G_END_DECLS

#endif /* AXIS_TEST_BOOKS_H */
