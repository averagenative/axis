/*
 * axis-test-sources.h - test support: the Books module with a direct source,
 * "Public Shelf", which is a made-up definition and a stand-in server on
 * loopback with a certificate of the tests' own authority
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Nothing here asks a real site.  The stand-in answers "/search.json" with
 * the releases it is given, "/file/<ref>" with the address of a file, and
 * the file itself; a test changes any of them.
 */

#ifndef AXIS_TEST_SOURCES_H
#define AXIS_TEST_SOURCES_H

#include <gio/gio.h>
#include <glib.h>

#include "axis-test-books.h"
#include "axis-test-library.h"
#include "axis-test-plex.h"
#include "core/axis-data-dir.h"
#include "core/axis-module.h"
#include "core/axis-settings.h"
#include "download/axis-download.h"
#include "import/axis-import.h"
#include "indexer/axis-indexer.h"
#include "jobs/axis-job-queue.h"
#include "modules/books/axis-books.h"
#include "modules/books/axis-books-source.h"

G_BEGIN_DECLS

/* The stand-in's TLS server leaks the error of a handshake that fails, in
 * libsoup 3.6 (3.8 frees it): the library's leak, not Axis's, in the two
 * forms that tests/test-http.c describes at its own suppression.  A test
 * that refuses the stand-in's certificate provokes it.  Once in a test
 * program that uses this. */
#define AXIS_TEST_SOURCES_MAIN \
	extern const char *__lsan_default_suppressions(void); \
	const char * \
	__lsan_default_suppressions(void) \
	{ \
		return "leak:libgiognutls.so\nleak:drain_after_disconnect\n"; \
	}

typedef struct
{
	AxisTestLibrary      *t;	/* NULL: no database */
	AxisSettings         *settings;
	AxisDataDir          *data;
	AxisMeta             *meta;
	AxisTestOpenLibrary  *ol;
	AxisIndexers         *indexers;
	AxisDownloads        *downloads;
	AxisProbe            *probe;
	AxisImport           *import;
	AxisModuleRegistry   *registry;
	AxisBooks            *books;
	gchar                *disk;
	gint64                volume_id;
	gint64                downloads_root;
	gint64                books_root;
	AxisTestPlex         *site;	/* the stand-in */
	GTlsDatabase         *authority;
	gchar                *host;	/* "127.0.0.1:PORT" */
	AxisJobRegistry      *job_registry;
	AxisJobQueue         *queue;
} AxisTestSources;

/* The module switched on, a disk with a downloads folder and a folder for
 * Books, and the stand-in; no source is installed.  With @t %NULL when there
 * is no database (axis_test_library_new() has said that the test is
 * skipped). */
void
axis_test_sources_setup(AxisTestSources *fx);

void
axis_test_sources_teardown(AxisTestSources *fx);

/* The queue that runs the fetches, started. */
void
axis_test_sources_start_queue(AxisTestSources *fx);

/* The same, which also does the searches that a failure queues, as the
 * daemon does. */
void
axis_test_sources_start_queue_searching(AxisTestSources *fx);

void
axis_test_sources_stop_queue(AxisTestSources *fx);

/* The definition of "Public Shelf" at @host (NULL: "host: setting"), with
 * @more (nullable) after it, no wait between two requests, and @fetches files
 * a day. */
gchar *
axis_test_sources_definition(
	const gchar *host,
	guint        fetches,
	const gchar *more
);

/* Installs @definition and, with @on, switches it on; its id. */
gint64
axis_test_sources_install(
	AxisTestSources *fx,
	const gchar     *definition,
	gboolean         on
);

AxisBooksSourceInfo *
axis_test_sources_info(
	AxisTestSources *fx,
	gint64           id
);

/* "The Saltmere Ledger" by Ann Example, managed and monitored. */
gint64
axis_test_sources_book(AxisTestSources *fx);

AxisAcquireSearchReport
axis_test_sources_search(
	AxisTestSources *fx,
	gint64           book,
	const gchar     *cause
);

/* An EPUB of "The Saltmere Ledger" by Ann Example, larger than the smallest
 * a book can be. */
GBytes *
axis_test_sources_epub(void);

gchar *
axis_test_sources_md5(GBytes *file);

/* One release as the stand-in's search lists it: @ref names its file, and
 * @md5 may be NULL. */
gchar *
axis_test_sources_result(
	const gchar *title,
	const gchar *author,
	const gchar *ref,
	const gchar *format,
	gint64       size,
	const gchar *md5
);

/* The stand-in answers a search with @results (one JSON object, or several
 * with commas between them; "" for none). */
void
axis_test_sources_lists(
	AxisTestSources *fx,
	const gchar     *results
);

/* The stand-in gives @file for @ref, as @type. */
void
axis_test_sources_gives(
	AxisTestSources *fx,
	const gchar     *ref,
	GBytes          *file,
	const gchar     *type
);

/* The first column of the first row of an SQL query. */
gchar *
axis_test_sources_q(
	AxisTestSources *fx,
	const gchar     *format,
	...
) G_GNUC_PRINTF(2, 3);

/* @seconds go by for the sources: their rests, their uses, what their
 * searches found and how their fetches ended are that much older. */
void
axis_test_sources_later(
	AxisTestSources *fx,
	gint64           seconds
);

/* Waits until every fetch has ended, and has the downloads layer and the
 * module follow it. */
void
axis_test_sources_settle(AxisTestSources *fx);

G_END_DECLS

#endif /* AXIS_TEST_SOURCES_H */
