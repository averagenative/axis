/*
 * axis-books-private.h - what the Books module's files share
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_BOOKS_PRIVATE_H
#define AXIS_BOOKS_PRIVATE_H

#include <htmx-glib.h>

#include "core/axis-setting.h"
#include "db/axis-db-conn.h"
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
	AxisAcquire  *acquire;		/* owned, nullable: no indexers or download clients to search with */
	AxisImport   *import;		/* nullable: borrowed, set by axis_books_set_import() */
	struct _AxisWebPreview *preview;	/* nullable, owned: Download's handler (axis-books-read.c) */
	struct _AxisBooksReader *reader;	/* owned: the reader's cache and load (axis-books-read.c) */
	struct _AxisBooksConvert *convert;	/* owned: the EPUB copies (axis-books-convert.c) */
	guint         pending;		/* main loop: pages' work in flight */
	gboolean      stopping;		/* main loop */
	gint          import_folders;	/* atomic: import folders at the last count, -1 unknown (stage 3) */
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

/* The module's settings, with the words of their choices. */
const AxisSettingInfo *
axis_books_setting_table(void);

/* "The Saltmere Ledger by Ann Example", for the history; %NULL on error. */
gchar *
axis_books_label_of(
	AxisDbConn  *conn,
	gint64       title_id,
	GError     **error
);

/* One entry of a book's history, in the open transaction or alone. */
gboolean
axis_books_store_event(
	AxisDbConn   *conn,
	gint64        book_id,
	gint64        title_id,
	const gchar  *label,
	const gchar  *kind,
	const gchar  *text,
	const gchar  *user,
	gint64        search_id,
	gint64        grab_id,
	GError      **error
);

/* Queues a book's search (books.search); a manual search ("list") has a key
 * of its own, and a person's search is raised above the scheduler's. */
gboolean
axis_books_store_enqueue_search(
	AxisDbConn   *conn,
	gint64        book_id,
	const gchar  *cause,
	const gchar  *user,
	gboolean     *created,
	GError      **error
);

/* ── The matching rule (axis-books-search.c), which the import's check
 * of a file uses too (axis-books-import.c) ── */

/* Adds @text's title key to @keys (gchar *), once. */
void
axis_books_add_key(
	GPtrArray   *keys,
	const gchar *text
);

/* A title's keys: as it is, and without what follows a colon (its own
 * subtitle). */
void
axis_books_add_title_keys(
	GPtrArray   *keys,
	const gchar *title
);

gboolean
axis_books_has_key(
	const GPtrArray *keys,
	const gchar     *key
);

/* Adds the family name of the person @name, folded ("Ann Example" ->
 * "example"), to @families, once; nothing for a name that has none. */
void
axis_books_add_family(
	GPtrArray   *families,
	const gchar *name
);

/* Whether one of @families is a word of @text (folded). */
gboolean
axis_books_names_family(
	const GPtrArray *families,
	const gchar     *text
);

/* A language code (ISO 639, two or three letters) as two letters when it
 * has them. */
const gchar *
axis_books_language_two(const gchar *code);

/* The folders a book's file is filed under, as an import names them: its
 * first author's and its title's (with its year beside a twin), each made a
 * name (axis-books-import.c). */
gboolean
axis_books_file_place(
	AxisDbConn  *conn,
	gint64       book_id,
	gchar      **author_part,
	gchar      **title_part,
	GError     **error
);

/* The language a book's file gives as its ISO 639-1 code, or %NULL when
 * Axis does not know it (axis-books-import.c). */
gchar *
axis_books_language_of(const gchar *said);

/* The format profile's words and order, for the manual search's page. */
const AxisAcquireOwnJudge *
axis_books_judge(void);

/* The module's pages, its part of the dashboard and its title actions
 * (axis-books-web.c). */
void
axis_books_web_register(
	AxisBooks *self,
	AxisWeb   *web
);

G_END_DECLS

#endif /* AXIS_BOOKS_PRIVATE_H */
