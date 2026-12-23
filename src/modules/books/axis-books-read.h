/*
 * axis-books-read.h - reading a book in the browser, and its Download
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * design.md, section 6d.  The routes:
 *
 *   GET /books/<id>/read                  the contents
 *   GET /books/<id>/read/<n>[?to=<id>]    the first page of the spine's
 *                                         item n, or 303 to the page that
 *                                         holds the id
 *   GET /books/<id>/read/<n>/<p>          page p of item n
 *   GET /books/<id>/read/<n>/last         303 to item n's last page
 *   GET /books/<id>/read/image/<f>/<m>    the manifest's item m of the
 *                                         book's file f, a checked image
 *   GET /books/<id>/file                  Download: the file, an attachment
 *
 * Who may: an administrator, a user whose switch "May read and send books"
 * is on (axis_web_request_may_handle_books()), never a requester.  A book is
 * read only from a present EPUB or KEPUB in a Books folder Axis keeps; a
 * PDF and the MOBI family are offered for Download only.  A chapter is
 * rebuilt from the allow-list of src/import/axis-book-chapter.c and placed
 * in the page as htmx-glib nodes whose text runs are fragments with their
 * text set: no raw markup call is made in this file (make
 * check-book-markup).
 */

#ifndef AXIS_BOOKS_READ_H
#define AXIS_BOOKS_READ_H

#include <glib.h>
#include <htmx-glib.h>

#include "import/axis-book-chapter.h"
#include "modules/books/axis-books.h"
#include "modules/books/axis-books-read-page.h"
#include "web/axis-web.h"
#include "web/axis-web-preview.h"

G_BEGIN_DECLS

/* The load of section 6d, "Load". */
#define AXIS_BOOKS_READ_RENDERS          2	/* pages made at once */
#define AXIS_BOOKS_READ_RENDERS_WAITING  8
#define AXIS_BOOKS_READ_IMAGES           4	/* images read at once */
#define AXIS_BOOKS_READ_IMAGES_WAITING   16
#define AXIS_BOOKS_READ_WAIT_S           10
#define AXIS_BOOKS_READ_BUSY_TEXT        "Axis is busy showing other pages. Try again in a moment."

typedef struct _AxisBooksReader AxisBooksReader;

AxisBooksReader *
axis_books_reader_new(void);

void
axis_books_reader_free(AxisBooksReader *self);

/* The preview's handler, which Download goes through (referenced); without
 * it Download answers as an address that does not exist. */
void
axis_books_set_preview(
	AxisBooks      *self,
	AxisWebPreview *preview
);

/* The routes above (the fixed ones are registered before /books/:id). */
void
axis_books_read_register(
	AxisBooks *self,
	AxisWeb   *web
);

/* Refuses what waits (503) and lets go of a test's hold. */
void
axis_books_read_stop(AxisBooks *self);

/* What the book's page offers a person who may read and download. */
typedef struct
{
	gboolean  has_file;	/* a present file in a folder Axis keeps */
	gchar    *format;	/* its format word ("epub"), or NULL */
	gboolean  readable;	/* EPUB or KEPUB, and its container read */
	gchar    *problem;	/* why an EPUB cannot be read, or NULL */
	gboolean  unopened;	/* and its file cannot be opened: no download either */
	gchar    *read_href;	/* Continue or Start reading */
	gboolean  continues;	/* the place kept, in this file */
	/* A file of the MOBI family (stage 2c): read through its EPUB copy. */
	gboolean  family;
	gint64    book_file_id;
	gboolean  copy;	/* the copy is used now: Read, and both downloads */
	gchar    *copy_text;	/* the copy's one sentence */
	gboolean  may_try_again;	/* its latest conversion failed */
	gboolean  may_make;	/* none, and books.convert is off */
} AxisBooksReadOffer;

void
axis_books_read_offer_clear(AxisBooksReadOffer *offer);

/* Reads the offer of @book_id for @user_id (any thread). */
gboolean
axis_books_read_offer(
	AxisBooks           *self,
	gint64               book_id,
	gint64               user_id,
	AxisBooksReadOffer  *offer,
	GError             **error
);

/* The card of the book's page: Read and Download, or why not; @actions
 * (nullable, taken), an administrator's form for the EPUB copy, last. */
HtmxNode *
axis_books_read_offer_card(
	gint64                    book_id,
	const AxisBooksReadOffer *offer,
	HtmxNode                 *actions
);

/* ── For tests ────────────────────────────────────────────────── */

/* While held, a page or an image that has begun waits before it is made. */
void
axis_books_read_set_test_hold(
	AxisBooks *self,
	gboolean   hold
);

/* Every request waiting now ends as one that waited its 10 seconds. */
void
axis_books_read_test_expire_waits(AxisBooks *self);

void
axis_books_read_get_test_counts(
	AxisBooks *self,
	guint     *renders,
	guint     *renders_waiting,
	guint     *images,
	guint     *images_waiting
);

/* How many image headers were read (inflated) to count pixels, in all. */
guint
axis_books_read_get_head_reads(AxisBooks *self);

/* How many containers were read from a file, not from memory. */
guint
axis_books_read_get_container_reads(AxisBooks *self);

G_END_DECLS

#endif /* AXIS_BOOKS_READ_H */
