/*
 * axis-books-calibre.h - a Calibre library that Axis only reads
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 3, design.md section 7, task 5.3.)  A Books
 * library folder of the kind "A Calibre library that Axis only reads"
 * (AXIS_ROOT_MODE_CALIBRE) is read by the job books.calibre-read, at most
 * once a day and when a person asks, a run at a time within
 * AXIS_BOOKS_CALIBRE_BUDGET_S:
 *
 *  - Its folders, two levels below its top (Author/Title (id)/), opened one
 *    at a time without following a link or crossing onto another
 *    filesystem, at most AXIS_BOOKS_CALIBRE_MAX_FOLDERS book folders; every
 *    name that begins with a dot is left out (.caltrash, .calnotes, Axis's
 *    own .axis- folders).
 *  - In a book folder, only metadata.opf (at most 1 MiB, read as an EPUB's
 *    package document: axis_book_file_read_opf()) is opened, or, without
 *    one, one book file (axis_book_file_read_fd()).  metadata.db, at the
 *    library's top, is never opened; nothing is written, moved, renamed or
 *    deleted in the library.
 *  - A book folder whose files did not change (their names, sizes and
 *    modification times) is not read again.
 *  - Each book is matched to a work by the shared matcher
 *    (axis-books-match.c) without folder names: an ISBN of the work that
 *    fits its title, another identifier the store knows, or a title and
 *    authors that only one work fits.
 *
 * A managed book matched there is In library ("in the Calibre library
 * Shelf, by ISBN"), not searched for and not handed over; a hand-over taken
 * by the application whose ingest folder names this library is confirmed.
 */

#ifndef AXIS_BOOKS_CALIBRE_H
#define AXIS_BOOKS_CALIBRE_H

#include <gio/gio.h>

#include "modules/books/axis-books.h"
#include "web/axis-web.h"

G_BEGIN_DECLS

#define AXIS_BOOKS_CALIBRE_KIND        "books.calibre-read"
#define AXIS_BOOKS_CALIBRE_SCHEDULE    "books.calibre-read"
#define AXIS_BOOKS_CALIBRE_INTERVAL_S  600
#define AXIS_BOOKS_CALIBRE_PATH        "/books/calibre"

/* The bounds of a read. */
#define AXIS_BOOKS_CALIBRE_BUDGET_S    60	/* a run's time */
#define AXIS_BOOKS_CALIBRE_MAX_FOLDERS 100000	/* book folders of a library */
#define AXIS_BOOKS_CALIBRE_MAX_ENTRIES 10000	/* entries of one folder read */
#define AXIS_BOOKS_CALIBRE_MAX_FILES   20	/* book files of a book folder kept */
#define AXIS_BOOKS_CALIBRE_MATCHES     200	/* books matched in a run, at most */

/* The SQL condition that the book @b (an alias of book) is in a Calibre
 * library: one of its book folders was matched to its work. */
#define AXIS_BOOKS_IN_CALIBRE_SQL(b) \
	"EXISTS (SELECT 1 FROM book_calibre_book cb WHERE cb.title_id = " b ".title_id AND cb.match_state = 'matched')"

typedef struct
{
	guint libraries;	/* read in this run, finished or not */
	guint read;		/* book folders read (new or changed) */
	guint unchanged;	/* book folders seen unchanged */
	guint gone;		/* book folders gone since the last read */
	guint matched;		/* books matched to a work in this run */
	guint confirmed;	/* hand-overs confirmed */
} AxisBooksCalibreReport;

/* The job's work: the libraries that are due, then the matches that wait. */
gboolean
axis_books_calibre_run(
	AxisBooks               *self,
	GCancellable            *cancellable,
	AxisBooksCalibreReport  *report,
	GError                 **error
);

/* A person asks for a read of @root_id now. */
gboolean
axis_books_calibre_ask(
	AxisBooks    *self,
	gint64        root_id,
	const gchar  *user,
	GError      **error
);

/* The book folders of every Calibre library that Axis did not match
 * ("none", "unsure") and that may be one of @title_ids (gint64, works just
 * added or managed): their title folded alike, or an ISBN of an edition of
 * the work.  They are matched again by the next run.  In @conn's
 * transaction when it has one. */
gboolean
axis_books_calibre_recheck(
	AxisDbConn    *conn,
	const GArray  *title_ids,
	GError       **error
);

/* A person's word: the book folder @book_row_id, which Axis did not match,
 * is the work @title_id.  Its managed book is In library there, and a
 * hand-over of it taken since the folder appeared or gained a book file is
 * confirmed.  AXIS_BOOKS_ERROR_NOT_FOUND for no such work, or a folder that
 * is matched already. */
gboolean
axis_books_calibre_choose(
	AxisBooks    *self,
	gint64        book_row_id,
	gint64        title_id,
	const gchar  *user,
	GError      **error
);

/* "by its ISBN", "as a person chose": how a book folder was matched, in
 * words (book_calibre_book.matched_how). */
const gchar *
axis_books_calibre_how_words(const gchar *how);

/* The Calibre library that the application of the ingest folder @ingest_id
 * fills (0: none). */
gboolean
axis_books_calibre_set_ingest(
	AxisBooks    *self,
	gint64        ingest_id,
	gint64        calibre_id,
	const gchar  *user,
	GError      **error
);

/* Whether a Calibre library exists (the page's entry in Books' row). */
gboolean
axis_books_calibre_listed(AxisBooks *self);

/* The page (axis-books-calibre-page.c). */
void
axis_books_calibre_register(
	AxisBooks *self,
	AxisWeb   *web
);

G_END_DECLS

#endif /* AXIS_BOOKS_CALIBRE_H */
