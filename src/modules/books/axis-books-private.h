/*
 * axis-books-private.h - what the Books module's files share
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_BOOKS_PRIVATE_H
#define AXIS_BOOKS_PRIVATE_H

#include <htmx-glib.h>

#include "modules/books/axis-books.h"
#include "web/axis-web.h"

G_BEGIN_DECLS

/* Pages' work handed to threads at once, beyond which a page answers 503. */
#define AXIS_BOOKS_MAX_PENDING 32

struct _AxisBooks
{
	gint          refs;		/* atomic */
	AxisDbPool   *pool;
	AxisSettings *settings;		/* owned reference, nullable */
	AxisMeta     *meta;
	AxisStorage  *storage;
	guint         pending;		/* main loop: pages' work in flight */
	gboolean      stopping;		/* main loop */
};

/* Work of a page on a worker thread, and its answer on the main loop. */
typedef void (*AxisBooksWorkFunc)(AxisBooks *self, gpointer data);
typedef HtmxResponse *(*AxisBooksDoneFunc)(AxisBooks *self, HtmxRequest *request, gpointer data);

/* Runs @work on a thread and answers with what @done returns (main loop). */
HtmxResponse *
axis_books_web_dispatch(
	AxisBooks          *self,
	HtmxRequest        *request,
	AxisBooksWorkFunc   work,
	AxisBooksDoneFunc   done,
	gpointer            data,
	GDestroyNotify      free_data
);

/* The module's pages, its part of the dashboard and its title actions
 * (axis-books-web.c). */
void
axis_books_web_register(
	AxisBooks *self,
	AxisWeb   *web
);

G_END_DECLS

#endif /* AXIS_BOOKS_PRIVATE_H */
