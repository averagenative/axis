/*
 * axis-test-browse.h - the orders and the letters of the collection pages
 * (Movies, TV, Books, Music): one made-up collection and one set of checks
 * for the four of them, and the states a list works out in the database held
 * against the ones a page derives
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_TEST_BROWSE_H
#define AXIS_TEST_BROWSE_H

#include <glib.h>

#include "axis-test-db.h"
#include "axis-test-plex.h"
#include "axis-test-web.h"
#include "modules/books/axis-books.h"
#include "modules/music/axis-music.h"

G_BEGIN_DECLS

/*
 * axis_test_browse_make() makes the collection's titles and files, and a
 * temporary table of them for the caller to make its films, series, books or
 * albums of:
 *
 *   browse (n, title_id, title, year, days, size, made_by, file_id)
 *
 *   n  title            year  released  came (days ago)  bytes  by
 *   1  The Amber Quay   2001  June 1          1            900  Zora Example
 *   2  9 Lanterns       1950  not known       5             10  Ann Example
 *   3  a Cyrillic name  2020  June 1          9           9000  a Cyrillic name
 *   4  Eclair Harbour   2024  June 1       never (no file)      Bo Sample
 *      (with an accent)
 *   5  Zinc Orchard     none  not known      30            300  9 Lamps
 *   11 to 80  Marlow Field 01 to 70
 *                       1990  n days after 100 + n        100 + n  Marlow Sample
 *                             February 1
 *
 * n 4 was added last, and has no file.  Of n 45 (Marlow Field 35) only the
 * year is known.
 */
#define AXIS_TEST_BROWSE_ALL 75

/* The titles whose name is not of plain letters. */
#define AXIS_TEST_BROWSE_OTHER "\320\226\321\221\320\273\321\202\321\213\320\271 \320\244\320\276\320\275\320\260\321\200\321\214"
#define AXIS_TEST_BROWSE_ACCENT "\303\211clair Harbour"

void
axis_test_browse_make(
	AxisTestDb  *db,
	const gchar *title_kind,
	const gchar *file_kind,
	gint64       root_id
);

typedef AxisTestReply (*AxisTestBrowseGet)(
	gpointer     data,
	gboolean     admin,
	const gchar *path
);

/**
 * axis_test_browse_check:
 * @path: the page ("/films")
 * @tab: a state's name: every entry but n 4 is in it
 * @by: (nullable): the name of its order by who made it ("artist")
 *
 * The page, sixty entries at a time: each order's first and last entry, the
 * letters and where they lead (in the whole list, in a tab, with a filter),
 * and that the order is kept by the links and for the account.
 */
void
axis_test_browse_check(
	AxisTestBrowseGet  get,
	gpointer           data,
	AxisTestDb        *db,
	const gchar       *path,
	const gchar       *tab,
	const gchar       *by
);

/**
 * axis_test_browse_filter_check:
 * @path: the page of the collection ("/films")
 * @tab: the state of what has a file, for the address
 * @genres: the page offers genres
 * @by: (nullable): the parameter of who made it ("author", "artist")
 *
 * The filters over the same collection: each alone, two together, with an
 * order, a page, a letter and a state; what is no value; nothing found, and
 * the way back.
 */
void
axis_test_browse_filter_check(
	AxisTestBrowseGet  get,
	gpointer           data,
	const gchar       *path,
	const gchar       *tab,
	gboolean           genres,
	const gchar       *by
);

/**
 * axis_test_browse_library_check:
 * @providers: (array length=n_providers): the stand-ins of every provider
 *   the pages could ask
 * @path: the page of the collection ("/films")
 * @kind: its kind in the search ("film")
 *
 * The search "In your library only" over the same collection: what has a
 * file is found, n 4 is not, more than are listed are said to be there, and
 * none of @providers receives a request.
 */
void
axis_test_browse_library_check(
	AxisTestBrowseGet     get,
	gpointer              data,
	AxisTestPlex *const  *providers,
	guint                 n_providers,
	const gchar          *path,
	const gchar          *kind
);

/* The list of books (of albums) has the one @id in @state, and in no other:
 * the state worked out in the database is the one derived. */
void
axis_test_browse_book_listed(
	AxisBooks     *books,
	gint64         id,
	AxisBookState  state
);

void
axis_test_browse_album_listed(
	AxisMusic      *music,
	gint64          id,
	AxisAlbumState  state
);

G_END_DECLS

#endif /* AXIS_TEST_BROWSE_H */
